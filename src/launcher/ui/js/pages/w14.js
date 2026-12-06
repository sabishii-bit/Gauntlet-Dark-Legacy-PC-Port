/** Explains a refused installation and waits for a missing folder to return. */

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

let owner = null;
let ownerBridge = null;
let ownerChecking = null;

function line(key, args = {}, small = false) {
  return say(el("p", { class: `gdl-ink ${small ? "gdl-small" : "gdl-body"} gdl-floor` }), key, args);
}

/** Polling belongs to this visit and never publishes an unchanged inspection. */
export function createController({ bridge = ipc, navigate = router.go, path = store.state.folder?.path,
  checking = Boolean(window.__GDL_CHECK__ || window.__GDL_PREVIEW__),
  schedule = setTimeout, cancel = clearTimeout } = {}) {
  let active = true;
  let started = false;
  let timer = null;
  let unsubscribe = null;
  let request = 0;
  let retry = null;
  let refreshFailure = null;
  let view = { error: null, pending: false };
  const disclosures = new Map();
  const current = () => active && store.state.folder?.path === path;
  const change = patch => {
    if (!current()) return;
    view = { ...view, ...patch };
    store.set({});
  };
  const fail = (error, again) => { retry = again; change({ error }); };
  const route = folder => {
    if (!checking && !["invalid", "otherInstallerFolder"].includes(folder.mode)) {
      controller.dispose();
      navigate(router.route({ start: folder, job: null, hint: null }));
    }
  };
  const arm = () => {
    if (!current() || checking || timer !== null || !store.state.folder?.retryAfterMs) return;
    timer = schedule(async () => {
      timer = null;
      await controller.refresh();
      arm();
    }, store.state.folder.retryAfterMs);
  };
  async function perform(work, again) {
    if (!current() || view.pending) return;
    const previous = view.error;
    change({ pending: true });
    try {
      await work();
      if (current() && view.error === previous && previous) change({ error: null });
    } catch (error) { if (current()) fail(error, again); }
    finally { change({ pending: false }); }
  }
  const controller = {
    path, current, snapshot: () => view,
    details: key => disclosures.get(key) ?? false,
    remember(key, open) { disclosures.set(key, open); },
    dispose() { active = false; unsubscribe?.(); if (timer !== null) cancel(timer); timer = null; },
    async refresh() {
      if (!current()) return;
      const read = ++request;
      const before = store.state.folder;
      const previous = view.error;
      try {
        const folder = await bridge.call("folder_open", { path, purpose: "installation" });
        // A focus refresh or a folder choice can supersede this timer's answer.
        if (!current() || read !== request || store.state.folder !== before || !folder) return;
        if (folder.mode !== before.mode || JSON.stringify(folder.problem) !== JSON.stringify(before.problem)) {
          store.set({ folder });
          route(folder);
        }
        if (previous && previous === refreshFailure && current() && view.error === previous) {
          refreshFailure = null;
          change({ error: null });
        }
      } catch (error) {
        if (current() && read === request && store.state.folder === before) {
          refreshFailure = error;
          fail(error, () => controller.refresh());
        }
      }
    },
    locate() {
      return perform(async () => {
        const located = await bridge.call("install_locate");
        if (!current() || !located?.chosen) return;
        if (located.found) {
          store.set({ folder: located.found, ui: { ...store.state.ui, locate: null } });
          controller.dispose();
          navigate(router.route({ start: located.found, job: null, hint: null }));
        } else store.set({ ui: { ...store.state.ui, locate: located } });
      }, () => controller.locate());
    },
    install(chosen = null) {
      return perform(async () => {
        const destination = chosen ?? (await bridge.call("install_default"))?.path;
        if (!current() || !destination) return;
        store.set({ install: { ...store.state.install, folder: destination, status: null, plan: null },
          ui: { ...store.state.ui, locate: null } });
        controller.dispose();
        navigate("w2");
      }, () => controller.install(chosen));
    },
    async action(name, error, container) {
      if (!current() || !error.actions?.includes(name)) return;
      if (name === "retry") return error === view.error && retry ? retry() : controller.refresh();
      if (name === "chooseFolder") return controller.locate();
      if (name === "useDefaultFolder") return controller.install();
      if (name === "copyDetails") {
        // Clipboard fallback must keep the connected node that requested it.
        try { await store.act(name, { error, bridge, folder: path, container, isCurrent: current }); }
        catch (failure) {
          if (current()) fail(failure, () => controller.action(name, error,
            document.querySelector("#gdl-root .gdl-w14")));
        }
        return;
      }
      if (name === "play" && (!store.state.folder?.canPlay || store.state.game?.state === "running")) return;
      if (name === "openInstalledLauncher" && !store.state.folder?.installedLauncher) return;
      return perform(async () => {
        if (name === "play") {
          const game = await bridge.call("game_launch", { folder: path });
          if (current() && game) store.gameReply(game);
        } else if (name === "openInstalledLauncher") await bridge.call("open_installed_launcher", { folder: path });
        else if (name === "openReleases") await bridge.call("open_link", { id: "releases" });
        else if (name === "openLog") await bridge.call("open_location", { kind: "gameLog", folder: path });
        else await store.act(name, { error, bridge, folder: path, container, isCurrent: current });
      }, () => controller.action(name, error, container));
    },
    start() {
      if (started || !current()) return;
      started = true;
      if (checking) return;
      unsubscribe = store.subscribe(state => {
        if (!current()) { controller.dispose(); return; }
        route(state.folder);
        if (!state.folder.retryAfterMs && timer !== null) { cancel(timer); timer = null; }
        arm();
      });
      route(store.state.folder);
      arm();
    },
  };
  return controller;
}

/** Unchanged retries leave technical selection, focus and scrolling untouched. */
export function reads(state) {
  return [state.folder, state.game, state.ui.locate, state.session?.launcher.platform, owner?.snapshot()];
}

/** Uses native action lists even when Play is still possible in a refused folder. */
export function render({ folder, session, game, ui = {}, bridge = ipc, navigate = router.go,
  checking = Boolean(window.__GDL_CHECK__ || window.__GDL_PREVIEW__) }) {
  if (!owner?.current() || owner.path !== folder?.path || ownerBridge !== bridge || ownerChecking !== checking) {
    owner?.dispose();
    owner = createController({ bridge, navigate, checking, path: folder?.path });
    ownerBridge = bridge;
    ownerChecking = checking;
  }
  const controller = owner;
  const running = game?.state === "running";
  const body = el("section", { class: "gdl-w14" });
  const title = word("page.w14.title", { tag: "h1", id: "w14-title", className: "gdl-title", size: 42 });
  body.append(title);
  const addError = (error, id, inspection = false) => {
    if (!error) return;
    const block = errorBlock({ ...error, changes: null }, { id, platform: session?.launcher.platform,
      detailsOpen: controller.details(id), onDetails: open => controller.remember(id, open),
      context: { actions: Object.fromEntries((error.actions ?? []).map(name =>
        [name, () => controller.action(name, error, body)])) } });
    if (inspection) {
      if (folder.canPlay) block.firstElementChild.after(line("page.w14.playStillWorks"));
      block.querySelector(`#${id}-technical`).append(tech(JSON.stringify(folder.inspection, null, 2),
        "page.w14.inspection", { focus: "w14-inspection" }));
    }
    if (body.querySelector(".is-sel")) {
      for (const selected of block.querySelectorAll(".is-sel")) selected.classList.remove("is-sel");
    }
    for (const action of block.querySelectorAll(".gdl-item")) {
      action.setAttribute("aria-busy", String(controller.snapshot().pending));
      const waiting = running && action.dataset.focus === `${id}-play`;
      if (waiting) action.setAttribute("aria-disabled", "true");
      action.setAttribute("aria-describedby", `${id}-message${waiting ? " w14-running" : ""}`);
    }
    body.append(block);
  };
  addError(controller.snapshot().error, "w14-control-error");
  addError(folder?.problem, "w14-error", true);
  if (running) {
    const reason = line("page.w5.gameRunning", {}, true);
    reason.id = "w14-running";
    body.append(reason);
  }
  body.append(line("page.w14.folder", { folder: A.path(folder?.path) }, true));
  if (folder?.retryAfterMs) body.append(line("page.w14.retrying", {}, true));
  if (ui.locate?.chosen && !ui.locate.found) {
    body.append(line("common.locate.none", { folder: A.path(ui.locate.chosen) }),
      stack([item("page.w14.installThere", { focus: "w14-install-there",
        onActivate: () => controller.install(ui.locate.chosen) })]));
  }
  return { id: "w14", name: "page.w14.name", head: "none", sheet: SHEET.reading, body, focus: title,
    mount() { controller.start(); }, leave() { controller.dispose(); } };
}
