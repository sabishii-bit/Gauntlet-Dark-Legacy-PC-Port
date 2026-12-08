/** Holds session views without giving a page authority beyond native commands. */

import * as ipc from "./ipc.js";
import { el, say } from "./dom.js";
import { tech } from "./components/tech.js";

/** A refused or unanswered clipboard falls back to selected, copyable text. */
const COPY_WAIT = 1_000;

/** The current views; nested views are replaced together so readers can compare them. */
export let state = initial();
const listeners = new Set();
const jobListeners = new Set();
let queued = false;
let folderRead = 0;
let gameLaunch = 0;
let copyRead = 0;

function initial() {
  return {
    session: null, folder: null,
    install: { folder: null, status: null, source: null, plan: null, dragging: false,
      dumps: {}, dumpReading: {}, automatic: true, follow: null },
    job: null, update: null, updatePlan: null, notes: null, game: null, cards: null,
    cardsFolder: null, resultFolder: null, recovered: null, licences: null, confirm: null,
    expansion: { expansion: null, change: null, source: null, plan: null }, result: null,
    ui: { dialog: null, locate: null }, history: [],
  };
}

/** Merges a view change, notifying readers once at the next microtask. */
export function set(patch) {
  const folder = Object.hasOwn(patch, "folder") ? patch.folder?.path : state.folder?.path;
  // A different installation cannot inherit another folder's cards, results or consent.
  const bound = folder !== state.folder?.path
    ? { cards: null, cardsFolder: null, result: null, resultFolder: null,
      expansion: initial().expansion, confirm: null } : {};
  if (Object.hasOwn(patch, "cards")) bound.cardsFolder = patch.cards ? (patch.cardsFolder ?? folder ?? null) : null;
  if (Object.hasOwn(patch, "result")) bound.resultFolder = patch.result ? (patch.resultFolder ?? folder ?? null) : null;
  state = { ...state, ...bound, ...patch };
  if (queued) return;
  queued = true;
  queueMicrotask(() => {
    queued = false;
    for (const listener of [...listeners]) listener(state);
  });
}

/** Subscribes to batched changes and returns an idempotent unsubscribe function. */
export function subscribe(listener) {
  listeners.add(listener);
  return () => listeners.delete(listener);
}

/** Lets a progress page update existing nodes before the batched view notification. */
export function subscribeJobs(listener) {
  jobListeners.add(listener);
  return () => jobListeners.delete(listener);
}

function publishJob(job, event) {
  const previous = state;
  set({ job });
  for (const listener of [...jobListeners]) listener(event, previous);
}

/** Normalizes a running job snapshot; its channel supplies the count replay. */
export function jobFrom(view, from = null) {
  if (!view) return null;
  return {
    jobId: view.jobId, kind: view.kind, from, scope: view.progress,
    phases: view.phases, phase: view.phases.find(phase => phase.id === view.phase) ?? null,
    progress: null, hold: view.held, notices: [], finished: null, closing: false,
  };
}

/** Replaces the session snapshot before the queued global events are replayed. */
export function seed(session) {
  folderRead += 1;
  gameLaunch += 1;
  set({ ...initial(), session, folder: session.start, game: session.game,
    job: jobFrom(session.job), install: { ...initial().install, folder: session.start.path } });
}

/** Applies channel events in order, rejecting events for a different active job. */
export function jobEvent(event, jobId = null) {
  if (event.kind === "started") {
    if (jobId !== null && event.jobId !== jobId) return;
    if (state.job && !state.job.finished && state.job.jobId !== event.jobId) return;
    const previous = state.job?.jobId === event.jobId ? state.job : null;
    publishJob({ jobId: event.jobId, kind: event.job, from: previous?.from ?? null, folder: previous?.folder ?? null,
      scope: event.progress, phases: event.phases, phase: null, progress: null,
      hold: null, notices: [], finished: null, closing: previous?.closing ?? false }, event);
    return;
  }
  if (!state.job || (jobId !== null && state.job.jobId !== jobId) || state.job.finished) return;
  const job = { ...state.job };
  switch (event.kind) {
    case "phase": job.phase = event; job.progress = null; break;
    case "progress": job.progress = event; break;
    case "notice": job.notices = [...job.notices, event.notice]; break;
    case "hold": job.hold = { error: event.error, resumesWhen: event.resumesWhen }; break;
    case "resumed": job.hold = null; break;
    case "finished": job.finished = event; job.hold = null; job.closing = false; job.controlError = null; break;
    default: return;
  }
  publishJob(job, event);
}

function sameGame(left, right) {
  return left && right && left.folder === right.folder && left.pid === right.pid
    && left.startedAt === right.startedAt;
}

/** An immediate exit can precede the command's running reply for the same child. */
export function gameReply(game) {
  if (state.game?.state === "exited" && game?.state === "running" && sameGame(state.game, game)) return;
  set({ game });
}

/** Reconciles global events with the last snapshot, retaining each forwarded path. */
export function event(name, payload) {
  switch (name) {
    case "game-state": gameReply(payload); break;
    case "update-status": set({ update: payload }); break;
    case "open-paths":
      set({ session: { ...state.session, paths: [...(state.session?.paths ?? []), ...payload.paths] } });
      break;
    case "newer-launcher": set({ session: { ...state.session, offered: payload } }); break;
    case "closing":
      if (state.job?.jobId === payload.jobId && !state.job.finished) set({ job: { ...state.job, closing: true } });
      break;
    case "tauri://drag-enter":
    case "tauri://drag-over": set({ install: { ...state.install, dragging: true } }); break;
    case "tauri://drag-leave": set({ install: { ...state.install, dragging: false } }); break;
    case "tauri://drag-drop":
      set({ install: { ...state.install, dragging: false },
        session: { ...state.session, paths: [...(state.session?.paths ?? []), ...(payload.paths ?? [])] } });
      break;
  }
}

/** Refreshes only the folder still being shown, discarding older concurrent reads. */
export async function refreshFolder(onlyProblem = false, bridge = ipc) {
  const path = state.folder?.path;
  if (!path) return null;
  const request = ++folderRead;
  const folder = await bridge.call("folder_open", { path, purpose: "installation" });
  if (request !== folderRead || state.folder?.path !== path || !folder) return null;
  if (onlyProblem && folder.mode === state.folder.mode
      && JSON.stringify(folder.problem) === JSON.stringify(state.folder.problem)) return state.folder;
  set({ folder });
  return folder;
}

/** Executes an offered action or a page-owned continuation without interpreting error text. */
export async function act(action, context = {}) {
  if (context.error && !context.error.actions.includes(action)) return null;
  if (context.actions?.[action]) return context.actions[action]();
  const folder = Object.hasOwn(context, "folder") ? context.folder : state.folder?.path ?? null;
  switch (action) {
    case "copyDetails": return copyDetails(folder, context);
    case "retry": return context.retry ? context.retry() : refreshFolder(true);
    case "openInstalledLauncher": return ipc.call("open_installed_launcher", { folder });
    case "openReleases": return ipc.call("open_link", { id: "releases" });
    case "openLog": return ipc.call("open_location", { kind: "gameLog", folder });
    case "play": {
      const request = ++gameLaunch;
      const game = await ipc.call("game_launch", { folder });
      if (game && request === gameLaunch) gameReply(game);
      return game;
    }
    default: throw new TypeError("An action needs its page continuation");
  }
}

async function copyDetails(folder, context) {
  const request = ++copyRead;
  const container = context.container ?? document.querySelector("#gdl-root .gdl-scroller");
  const current = () => request === copyRead && container?.isConnected && (context.isCurrent?.() ?? true);
  if (!current()) return null;
  const details = await (context.bridge ?? ipc).call("diagnostics_copy", { folder, lastError: context.error ?? null });
  if (!current() || !details) return null;
  let copied = false;
  let timer;
  try {
    const clipboard = context.clipboard ?? navigator.clipboard;
    await Promise.race([clipboard.writeText(details.text), new Promise((_, reject) => {
      timer = setTimeout(() => reject(new Error("The clipboard did not answer")), COPY_WAIT);
    })]);
    copied = true;
  } catch {
    // A denied clipboard must leave the same text reachable by the keyboard.
  } finally { clearTimeout(timer); }
  if (!current()) return null;
  const page = container.closest("main") ?? container;
  for (const previous of page.querySelectorAll("[data-copy-details]")) previous.remove();
  const result = el("div", { "data-copy-details": true });
  result.append(say(el("p", { class: "gdl-ink gdl-small gdl-floor", role: "status" }),
    copied ? "common.copied" : "common.copyManually"));
  container.append(result);
  if (!copied) {
    const frame = tech(details.text, "common.copyText", { focus: "copy-details-text", scroll: true });
    result.append(frame);
    const region = frame.firstElementChild;
    region.focus();
    window.getSelection()?.selectAllChildren(region);
  }
  return details;
}
