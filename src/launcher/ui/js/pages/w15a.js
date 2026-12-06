/** Reports an unexpected game exit and keeps its actions tied to that game. */

import * as ipc from "../ipc.js";
import * as store from "../store.js";
import * as router from "../router.js";
import { A, el, say } from "../dom.js";
import { SHEET } from "../art.js";
import { word } from "../components/word.js";
import { item } from "../components/item.js";
import { stack } from "../components/stack.js";
import { tech } from "../components/tech.js";
import { errorBlock } from "../components/error.js";

/** A short run merits a separate explanation; partial seconds count as a second. */
const QUICK_EXIT_MS = 10_000;
const MILLISECONDS_PER_SECOND = 1_000;
let owner = null;
let ownerBridge = null;

function gameFolder() { return store.state.game?.folder ?? store.state.folder?.path; }
function line(key, args = {}) { return say(el("p", { class: "gdl-ink gdl-body gdl-floor" }), key, args); }
function startFailed(error) { return error?.code === "game.startFailed"; }

/** Starting twice is excluded while the first command or its game is still running. */
export function createController({ bridge = ipc, navigate = router.go, path = gameFolder() } = {}) {
  let active = true;
  let retry = null;
  // A chosen folder without an installation is answered here, never handed to another page.
  let view = { error: null, pending: false, located: null };
  const disclosures = new Map();
  const current = () => active && gameFolder() === path;
  const change = patch => {
    if (!current()) return;
    view = { ...view, ...patch };
    store.set({});
  };
  const fail = (error, again) => { retry = again; change({ error }); };
  async function perform(work, again, keepError = false) {
    if (!current() || view.pending) return;
    const previous = view.error;
    change({ pending: true });
    try {
      await work();
      if (current() && !keepError && view.error === previous) change({ error: null });
    } catch (error) { if (current()) fail(error, again); }
    finally { change({ pending: false }); }
  }
  const controller = {
    path, current, snapshot: () => view,
    details: key => disclosures.get(key) ?? false,
    remember(key, open) { disclosures.set(key, open); },
    dispose() { active = false; },
    play() {
      if (store.state.game?.state === "running") return Promise.resolve();
      return perform(async () => {
        const game = await bridge.call("game_launch", { folder: path });
        if (current() && game) store.gameReply(game);
      }, () => controller.play());
    },
    openLog() {
      if (!store.state.game?.log || startFailed(view.error)) return Promise.resolve();
      return perform(() => bridge.call("open_location", { kind: "gameLog", folder: path }), () => controller.openLog());
    },
    async action(name, error, container) {
      if (!current() || !error?.actions?.includes(name)) return;
      if (name === "retry") return error === view.error && retry ? retry() : controller.play();
      if (name === "play") return controller.play();
      if (name === "openLog") return controller.openLog();
      if (name === "copyDetails") {
        // Clipboard fallback must keep the connected node that requested it.
        try { await store.act(name, { error, bridge, folder: path, container, isCurrent: current }); }
        catch (failure) {
          if (current()) fail(failure, () => controller.action(name, error,
            document.querySelector("#gdl-root .gdl-w15a")));
        }
        return;
      }
      // A folder choice keeps its refusal in view beside its answer, as Home does.
      return perform(async () => {
        if (name === "chooseFolder") {
          const located = await bridge.call("install_locate");
          if (!current() || !located?.chosen) return;
          if (located.found) {
            store.set({ folder: located.found, ui: { ...store.state.ui, locate: null } });
            controller.dispose();
            navigate(router.route({ start: located.found, job: null, hint: null }));
          } else change({ located });
        } else if (name === "useDefaultFolder") {
          const chosen = await bridge.call("install_default");
          if (!current() || !chosen?.path) return;
          store.set({ install: { ...store.state.install, folder: chosen.path, status: null, plan: null } });
          controller.dispose();
          navigate("w2");
        } else if (name === "openInstalledLauncher") await bridge.call("open_installed_launcher", { folder: path });
        else if (name === "openReleases") await bridge.call("open_link", { id: "releases" });
        else await store.act(name, { error, bridge, folder: path, container, isCurrent: current });
      }, () => controller.action(name, error, container), name === "chooseFolder");
    },
    installThere() {
      const chosen = view.located?.chosen;
      if (!current() || view.pending || !chosen) return;
      store.set({ install: { ...store.state.install, folder: chosen, status: null, plan: null } });
      controller.dispose();
      navigate("w2");
    },
  };
  return controller;
}

/** Only this game's view and a failed control command can change the report. */
export function reads(state) {
  return [state.game, state.folder?.path, state.session?.launcher.platform, owner?.snapshot()];
}

/** Log output stays selectable plain text, including when it resembles markup. */
export function render({ game, session, bridge = ipc, navigate = router.go }) {
  if (!owner?.current() || owner.path !== gameFolder() || ownerBridge !== bridge) {
    owner?.dispose();
    owner = createController({ bridge, navigate });
    ownerBridge = bridge;
  }
  const controller = owner;
  const local = controller.snapshot();
  const failure = startFailed(local.error) ? local.error : startFailed(game?.exit?.error) ? game.exit.error : null;
  const controlError = local.error && local.error !== failure ? local.error : null;
  // A failed new start has no new exit or log; the session still holds the previous run.
  const exit = failure ? null : game?.exit;
  const log = failure ? null : game?.log;
  const lastError = failure ?? exit?.error;
  const body = el("section", { class: "gdl-w15a" });
  const title = word(failure ? "error.game.startFailed.title" : "page.w15a.title",
    { tag: "h1", id: "w15a-title", className: "gdl-title", size: 42 });
  body.append(title);
  if (controlError) {
    const actions = controlError.actions.filter(name => name !== "openLog" || log);
    body.append(errorBlock({ ...controlError, actions }, { id: "w15a-control-error", platform: session?.launcher.platform,
      detailsOpen: controller.details("control"), onDetails: open => controller.remember("control", open),
      context: { actions: Object.fromEntries(actions.map(name =>
        [name, () => controller.action(name, controlError, body)])) } }));
  }
  if (local.located) body.append(line("common.locate.none", { folder: A.path(local.located.chosen) }),
    stack([item("common.locate.installThere", { focus: "w15a-install-there", onActivate: () => controller.installThere() })]));
  let failureBlock = null;
  if (failure) {
    failureBlock = errorBlock({ ...failure, actions: [] }, { id: "w15a-error", platform: session?.launcher.platform,
      detailsOpen: controller.details("exit"), onDetails: open => controller.remember("exit", open) });
    body.append(failureBlock);
  } else if (exit) {
    body.append(line("error.game.exitedUnexpectedly.body"));
    if (exit.code !== null && exit.code !== undefined) body.append(line("page.w15a.code", { code: A.count(exit.code) }));
    else if (exit.signal !== null && exit.signal !== undefined) body.append(line("page.w15a.signal", { signal: A.count(exit.signal) }));
    if (exit.durationMs < QUICK_EXIT_MS) body.append(line("page.w15a.quick",
      { n: A.count(Math.ceil(exit.durationMs / MILLISECONDS_PER_SECOND)) }));
  }
  const report = [];
  if (exit && (log || exit.tail?.length)) report.push(word("page.w15a.log"),
    tech((exit.tail ?? []).join("\n"), "page.w15a.log", { focus: "w15a-log", scroll: true }));
  else if (failure || exit) report.push(line("page.w15a.noLog"));
  const running = game?.state === "running";
  const play = item("page.w15a.playAgain", { focus: "w15a-play", selected: !body.querySelector(".is-sel"),
    waiting: running, describedBy: running ? "w15a-running" : null, onActivate: () => controller.play() });
  play.setAttribute("aria-busy", String(local.pending));
  const controls = [play];
  if (log && !controlError?.actions.includes("openLog")) controls.push(item("action.openLog", {
    focus: "w15a-open-log", onActivate: () => controller.openLog() }));
  if (lastError?.actions?.includes("copyDetails") && !controlError?.actions.includes("copyDetails")) controls.push(item("action.copyDetails", {
    focus: "w15a-copy-details", onActivate: () => controller.action("copyDetails", lastError, body) }));
  report.unshift(stack(controls));
  // The primary action precedes the failed start's technical disclosure in reading order.
  if (failureBlock) failureBlock.firstElementChild.after(...report);
  else body.append(...report);
  if (running) {
    const waiting = line("page.w5.gameRunning");
    waiting.id = "w15a-running";
    body.append(waiting);
  }
  return { id: "w15a", name: "page.w15a.name", head: "none", sheet: SHEET.reading, body, focus: title,
    leave() { controller.dispose(); } };
}
