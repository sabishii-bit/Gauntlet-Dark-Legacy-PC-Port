/** Reads an offered release before starting its freshly judged native update plan. */

import * as ipc from "../ipc.js";
import * as store from "../store.js";
import * as router from "../router.js";
import { A, el, say } from "../dom.js";
import { SHEET } from "../art.js";
import { word } from "../components/word.js";
import { item } from "../components/item.js";
import { stack } from "../components/stack.js";
import { notes } from "../components/notes.js";
import { errorBlock, typedArguments } from "../components/error.js";
import { offerFor } from "../components/status.js";

const UPDATE_SOURCES = new Set(["release", "bundled", "offered"]);
let owner = null;
let ownerBridge = null;
let ownerChecking = null;

function available(offer) { return UPDATE_SOURCES.has(offer?.kind); }
function displayOffer(state, checking) {
  const offered = offerFor(state.folder, state.update);
  if (available(offered)) return offered;
  const plan = state.updatePlan;
  // Check vectors describe their confirmation through a plan; live pages need the native offer.
  if (checking && plan?.folder === state.folder?.path) return { ...plan.source, version: plan.to };
  return null;
}
function offerKey(offer) { return JSON.stringify(offer); }
function matchingPlan(plan, offer, path) {
  return plan?.folder === path && plan.to === offer.version && plan.source.kind === offer.kind
    && (offer.kind !== "offered" || plan.source.path === offer.path)
    && (offer.kind !== "release" || (plan.source.tag === offer.tag && plan.source.downloadBytes === offer.downloadBytes));
}
/** Plans `offer` afresh for the installation at `path` and starts its job for the page `from`.
 *  Answers "started"; "changed" when the plan is another offer's, which needs its own reading
 *  first; or "stale" when the page moved on or nothing was started. */
export async function beginUpdate({ bridge, path, offer, from, isCurrent }) {
  const plan = await bridge.call("plan_update", { folder: path, from: offer.kind === "offered" ? "offered" : "auto" });
  if (!isCurrent() || !plan) return "stale";
  if (!matchingPlan(plan, offer, path)) return "changed";
  store.set({ updatePlan: plan });
  const queued = [];
  let jobId = null;
  const events = bridge.channel(event => {
    if (jobId) store.jobEvent(event, jobId);
    else queued.push(event);
  });
  const started = await bridge.call("job_start", { planId: plan.planId, events });
  if (!started) return "stale";
  jobId = started.jobId;
  store.set({ job: { jobId, kind: "update", from, folder: plan.folder, scope: null,
    phases: plan.phases, phase: null, progress: null, hold: null, notices: [], finished: null, closing: false } });
  for (const event of queued) store.jobEvent(event, jobId);
  return "started";
}
function problem(error) {
  return error?.code ? error : { code: "internal", rule: "refused", args: {}, actions: ["copyDetails"], detail: String(error) };
}
function line(key, args = {}, small = false) {
  return say(el("p", { class: `gdl-ink ${small ? "gdl-small" : "gdl-body"} gdl-floor` }), key, args);
}

/** Keeps late reads on their original folder and buffers job events until its id arrives. */
export function createController({ bridge = ipc, navigate = router.go, alert: announceError = router.alert,
  path = store.state.folder?.path, checking = Boolean(window.__GDL_CHECK__ || window.__GDL_PREVIEW__) } = {}) {
  let active = true;
  let mounted = false;
  let starting = false;
  let reading = 0;
  let checkingUpdate = 0;
  let retry = null;
  let unsubscribe = null;
  let observed = null;
  // A chosen folder without an installation is answered here, never handed to another page.
  let view = { error: null, pending: false, notesStatus: "ready", located: null };
  const disclosures = new Map();
  const current = () => active && store.state.folder?.path === path;
  const offer = () => displayOffer(store.state, checking);
  const change = patch => {
    if (!current()) return;
    view = { ...view, ...patch };
    store.set({});
  };
  function fail(error, again) {
    if (!current()) return;
    retry = again;
    const value = problem(error);
    change({ error: value });
    const args = typedArguments(value, store.state.session?.launcher.platform);
    const message = el("span", {}, [
      say(el("span"), [`error.${value.code}.${value.rule}.title`, `error.${value.code}.title`], args), " ",
      say(el("span"), [`error.${value.code}.${value.rule}.body`, `error.${value.code}.body`], args),
    ]);
    announceError(null, {}, message.textContent);
  }
  async function perform(work, again, keepError = false) {
    if (!current()) return;
    const previous = view.error;
    try {
      const answer = await work();
      if (current() && !keepError && view.error === previous) change({ error: null });
      return answer;
    } catch (error) { if (current()) fail(error, again); }
  }
  const controller = {
    path, current,
    snapshot: () => view,
    details: key => disclosures.get(key) ?? false,
    remember(key, open) { disclosures.set(key, open); },
    dispose() { active = false; unsubscribe?.(); },
    later() { if (current()) navigate("w5"); },
    async readNotes() {
      const expected = offer();
      const request = ++reading;
      if (!current() || !expected) { change({ notesStatus: "ready" }); return; }
      if (store.state.notes?.version === expected.version) { change({ notesStatus: "ready" }); return; }
      if (checking) { change({ notesStatus: "ready" }); return; }
      const cachedOnly = expected.kind !== "release";
      const key = offerKey(expected);
      change({ notesStatus: "reading" });
      try {
        const answer = await bridge.call("release_notes", { version: expected.version, cachedOnly });
        if (!current() || request !== reading || offerKey(offer()) !== key) return;
        if (answer === null && cachedOnly) { change({ notesStatus: "ready" }); return; }
        if (!answer || answer.version !== expected.version) { change({ notesStatus: "failed" }); return; }
        store.set({ notes: answer });
        change({ notesStatus: "ready" });
      } catch { if (current() && request === reading && offerKey(offer()) === key) change({ notesStatus: "failed" }); }
    },
    async check() {
      if (!current() || checking) return;
      const request = ++checkingUpdate;
      const previous = store.state.update;
      const previousError = view.error;
      try {
        const answer = await bridge.call("update_check", { folder: path, force: false });
        if (!current() || request !== checkingUpdate || store.state.update !== previous) return;
        if (answer?.folder !== path) return;
        observed = offerKey(displayOffer({ ...store.state, update: answer }, checking));
        store.set({ update: answer });
        if (answer.error && !available(answer.offer)) fail(answer.error, () => controller.check());
        else if (view.error === previousError) change({ error: null });
        await controller.readNotes();
      } catch (error) {
        if (current() && request === checkingUpdate && store.state.update === previous) fail(error, () => controller.check());
      }
    },
    async start() {
      const expected = offer();
      if (!current() || starting || !expected || (store.state.job && !store.state.job.finished)) return;
      starting = true;
      const key = offerKey(expected);
      change({ pending: true, error: null });
      try {
        const outcome = await beginUpdate({ bridge, path, offer: expected, from: "w8",
          isCurrent: () => current() && offerKey(offer()) === key });
        // A newer answer needs its own confirmation before its plan can be consumed.
        if (outcome === "changed") await controller.check();
        // Accepted work owns its channel even if another page was opened while starting it.
        else if (outcome === "started") navigate("w3");
      } catch (error) { if (current()) fail(error, () => controller.start()); }
      finally { starting = false; if (current()) change({ pending: false }); }
    },
    async chooseFolder() {
      // A folder choice keeps its refusal in view beside its answer, as Home does.
      return perform(async () => {
        const located = await bridge.call("install_locate");
        if (!current() || !located?.chosen) return;
        if (located.found) {
          store.set({ folder: located.found });
          navigate(router.route({ start: located.found, job: null, hint: "none" }));
        } else change({ located });
      }, () => controller.chooseFolder(), true);
    },
    installThere() {
      const chosen = view.located?.chosen;
      if (!current() || !chosen) return;
      store.set({ install: { ...store.state.install, folder: chosen, status: null, plan: null } });
      navigate("w2");
    },
    async useFolder(suggested = false) {
      return perform(async () => {
        const answer = suggested ? await bridge.call("install_inspect", { path }) : await bridge.call("install_default");
        if (!current()) return;
        const folder = suggested ? answer?.suggested : answer?.path;
        if (!folder) return;
        store.set({ install: { ...store.state.install, folder, status: null, plan: null } });
        navigate("w2");
      }, () => controller.useFolder(suggested));
    },
    action(name, error, container) {
      if (!current() || !error.actions?.includes(name)) return Promise.resolve();
      if (name === "retry") return retry?.();
      if (name === "chooseFolder") return controller.chooseFolder();
      if (name === "useDefaultFolder") return controller.useFolder();
      if (name === "useSuggestedFolder") return controller.useFolder(true);
      return perform(async () => {
        if (name === "play") {
          const game = await bridge.call("game_launch", { folder: path });
          if (current() && game) store.gameReply(game);
        } else if (name === "openInstalledLauncher") await bridge.call("open_installed_launcher", { folder: path });
        else if (name === "openReleases") await bridge.call("open_link", { id: "releases" });
        else if (name === "openLog") await bridge.call("open_location", { kind: "gameLog", folder: path });
        else await store.act(name, { error, bridge, folder: path, container, isCurrent: current });
      }, () => controller.action(name, error, container), name === "copyDetails");
    },
    mount(params = {}) {
      if (mounted || !current()) return;
      mounted = true;
      if (checking) return;
      const sync = () => {
        if (!current()) return;
        const key = offerKey(offer());
        if (key === observed) return;
        observed = key;
        void controller.readNotes();
      };
      unsubscribe = store.subscribe(sync);
      sync();
      if (!offer()) void controller.check();
      const continued = { retry: () => controller.start(), chooseFolder: () => controller.chooseFolder(),
        useDefaultFolder: () => controller.useFolder(), useSuggestedFolder: () => controller.useFolder(true) };
      if (Object.hasOwn(continued, params.action) && store.state.ui.updateIntent !== params) {
        // History keeps this params object, so returning from About cannot repeat its choice.
        store.set({ ui: { ...store.state.ui, updateIntent: params } });
        void continued[params.action]();
      }
    },
  };
  return controller;
}

/** Only the folder's offer, notes and this confirmation's pending work affect its page. */
export function reads(state) {
  return [state.folder, state.update, state.notes, state.updatePlan, state.session?.launcher.platform,
    owner?.snapshot()];
}

/** Builds the confirmation from supplied views; preview plans are never live authority. */
export function render({ folder, update, notes: releaseNotes, updatePlan, session, params = {}, bridge = ipc,
  navigate = router.go, alert = router.alert, checking = Boolean(window.__GDL_CHECK__ || window.__GDL_PREVIEW__) }) {
  if (!owner?.current() || owner.path !== folder?.path || ownerBridge !== bridge || ownerChecking !== checking) {
    owner?.dispose();
    owner = createController({ bridge, navigate, alert, checking, path: folder?.path });
    ownerBridge = bridge;
    ownerChecking = checking;
  }
  const controller = owner;
  const local = controller.snapshot();
  const offered = displayOffer({ folder, update, updatePlan }, checking);
  const shownNotes = offered && releaseNotes?.version === offered.version ? releaseNotes : null;
  const body = el("section", { class: "gdl-w8" });
  const title = word("page.w8.title", { tag: "h1", id: "w8-title", className: "gdl-title", size: 42 });
  body.append(title);
  if (offered) {
    body.append(line("page.w8.version", { version: A.version(offered.version) }));
    const date = shownNotes?.date ?? offered.date;
    if (date) body.append(line("page.w8.date", { date: A.date(date) }, true));
    body.append(offered.kind === "release" ? line("page.w8.download", {
      size: A.bytes(offered.downloadBytes, session.launcher.platform),
    }) : line(offered.kind === "offered" ? "page.w8.fromOffered" : "page.w8.fromFile"));
  }
  if (offered) body.append(line("page.w8.kept"), notes(shownNotes, { status: local.notesStatus }));
  else {
    const answer = offerFor(folder, update);
    const key = local.error || update?.folder === folder?.path && update.error ? "page.w5.status.couldNotCheck"
      : answer?.kind === "none" ? "page.w5.status.upToDate"
        : answer?.kind === "olderLauncher" ? "page.w5.status.newer" : "page.w5.status.checking";
    body.append(line(key));
  }
  if (local.error) body.append(errorBlock(local.error, { id: "w8-error", platform: session.launcher.platform,
    detailsOpen: controller.details("w8-error"), onDetails: open => controller.remember("w8-error", open),
    context: { actions: Object.fromEntries(local.error.actions.map(name =>
      [name, () => controller.action(name, local.error, body)])) } }));
  if (local.located) body.append(line("common.locate.none", { folder: A.path(local.located.chosen) }),
    stack([item("common.locate.installThere", { focus: "w8-install-there", onActivate: () => controller.installThere() })]));
  const later = item("page.w8.later", { focus: "w8-later", onActivate: () => controller.later() });
  const updateButton = offered ? item("page.w8.update", { focus: "w8-update",
    selected: !local.error?.actions?.length, onActivate: () => controller.start() }) : null;
  updateButton?.setAttribute("aria-busy", String(local.pending));
  return { id: "w8", name: "page.w8.name", head: "back", back: () => controller.later(),
    sheet: SHEET.reading, body, acts: stack([later, updateButton], { className: "gdl-w8-acts" }), focus: title,
    mount() {
      controller.mount(params);
      const keydown = event => {
        if (event.key !== "Escape" || event.defaultPrevented || document.querySelector("dialog[open]")) return;
        event.preventDefault();
        controller.later();
      };
      window.addEventListener("keydown", keydown);
      return () => window.removeEventListener("keydown", keydown);
    }, leave() { controller.dispose(); } };
}
