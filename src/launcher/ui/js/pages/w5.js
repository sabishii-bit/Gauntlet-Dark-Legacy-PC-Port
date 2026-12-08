/** Offers Play and native folder actions alongside the session's update decision. */

import * as ipc from "../ipc.js";
import * as store from "../store.js";
import * as router from "../router.js";
import { A, el, say } from "../dom.js";
import { SHEET } from "../art.js";
import { item } from "../components/item.js";
import { word } from "../components/word.js";
import { stack } from "../components/stack.js";
import { nav } from "../components/bar.js";
import { notice } from "../components/notice.js";
import { errorBlock } from "../components/error.js";
import { rows } from "../components/rows.js";
import { status, offerFor } from "../components/status.js";
import { toggle } from "../components/toggle.js";
import { beginUpdate } from "./w8.js";

const ICON_CHANNELS = 4;
const UPDATE_SOURCES = new Set(["release", "bundled", "offered"]);
let owner = null;
let ownerBridge = null;
let ownerChecking = null;

function running(game) { return game?.state === "running"; }
function problem(error) {
  return error?.code ? error : { code: "internal", rule: "refused", args: {}, actions: [], detail: String(error) };
}

/** Shares installed-folder actions with Ready, keeping late replies within their original page. */
export function createController({ bridge = ipc, navigate = router.go, ready = false,
  path = store.state.folder?.path,
  checking = Boolean(window.__GDL_CHECK__ || window.__GDL_PREVIEW__) } = {}) {
  let active = true;
  let started = false;
  let watchedPath = store.state.folder?.path;
  let updateRequest = 0;
  let folderRequest = 0;
  let iconRequest = 0;
  let choosing = false;
  let retry = null;
  let unsubscribe = null;
  let offered = JSON.stringify(store.state.session?.offered);
  let version = store.state.folder?.inspection.installation?.version;
  let view = { error: null, icon: null, pending: false, settings: false, ready: !ready || checking };
  const disclosures = new Map();
  const current = () => active && store.state.folder?.path === watchedPath;
  const change = patch => {
    if (!current()) return;
    view = { ...view, ...patch };
    store.set({});
  };
  const fail = (error, again) => { retry = again; change({ error: problem(error) }); };
  const routeFolder = folder => {
    if (!checking && !["launch", "update", "olderLauncher"].includes(folder.mode)) {
      controller.dispose();
      navigate(router.route({ ...store.state.session, job: null, hint: "none", start: folder }));
    }
  };
  async function action(work, again, { play = false, keepError = false } = {}) {
    if (!current() || (play && (view.pending || !view.ready || !store.state.folder?.canPlay
        || running(store.state.game)))) return;
    const previous = view.error;
    if (play) change({ pending: true });
    try {
      const answer = await work();
      if (!current()) return;
      if (play && answer) store.gameReply(answer);
      if (!keepError && view.error === previous) change({ error: null });
    } catch (error) {
      if (current()) fail(error, again);
    } finally {
      if (play && current()) change({ pending: false });
    }
  }
  const controller = {
    path, current,
    snapshot: () => view,
    details: key => disclosures.get(key) ?? false,
    remember(key, open) { disclosures.set(key, open); },
    dispose() { active = false; unsubscribe?.(); },
    play() { return action(() => bridge.call("game_launch", { folder: path }), () => controller.play(), { play: true }); },
    /** Turns automatic updates on or off, one change at a time, and shows the folder as it then stands. */
    async automatic(on) {
      if (!current() || view.settings || !store.state.folder?.automaticUpdates?.canChange) return;
      change({ settings: true });
      try {
        await action(async () => {
          const folder = await bridge.call("launch_settings_set", { folder: path, automaticUpdates: on });
          if (!current() || !folder) return;
          // The folder's own subscription routes it should it no longer be an installation's.
          watchedPath = folder.path;
          store.set({ folder });
        }, () => controller.automatic(on));
      } finally { if (current()) change({ settings: false }); }
    },
    openLocation(kind) { return action(() => bridge.call("open_location", { kind, folder: path }), () => controller.openLocation(kind)); },
    openInstalled() {
      if (!store.state.folder?.installedLauncher) return Promise.resolve();
      return action(() => bridge.call("open_installed_launcher", { folder: path }), () => controller.openInstalled());
    },
    async locate() {
      if (!current() || choosing) return;
      choosing = true;
      // A choice supersedes an inspection started before the chooser opened.
      folderRequest += 1;
      try {
        await action(async () => {
          const located = await bridge.call("install_locate");
          if (!current() || !located?.chosen) return;
          if (located.found) {
            store.set({ folder: located.found, ui: { ...store.state.ui, locate: null } });
            controller.dispose();
            navigate(router.route({ start: located.found, job: null, hint: null }));
          } else store.set({ ui: { ...store.state.ui, locate: located } });
        }, () => controller.locate(), { keepError: true });
      } finally { choosing = false; }
    },
    async install(chosen = null) {
      if (!current() || choosing) return;
      choosing = true;
      folderRequest += 1;
      try {
        await action(async () => {
          const destination = chosen ?? (await bridge.call("install_default"))?.path;
          if (!current() || !destination) return;
          store.set({ install: { ...store.state.install, folder: destination, status: null, plan: null },
            ui: { ...store.state.ui, locate: null } });
          controller.dispose();
          navigate("w2");
        }, () => controller.install(chosen), { keepError: true });
      } finally { choosing = false; }
    },
    async check(force = false) {
      if (!current() || store.state.folder?.mode === "olderLauncher") return;
      const request = ++updateRequest;
      const previous = store.state.update;
      const previousError = view.error;
      try {
        const answer = await bridge.call("update_check", { folder: path, force });
        // A forwarded event can arrive before this command's reply; keep that newer view.
        if (current() && request === updateRequest && store.state.update === previous
            && answer?.folder === path && store.state.folder?.mode !== "olderLauncher") {
          store.set({ update: answer });
          if (view.error === previousError) change({ error: null });
        }
      } catch (error) {
        if (current() && request === updateRequest) fail(error, () => controller.check(force));
      }
    },
    async refresh() {
      if (!current()) return;
      const request = ++folderRequest;
      const previous = view.error;
      try {
        const folder = await bridge.call("folder_open", { path, purpose: "installation" });
        if (!current() || request !== folderRequest) return;
        watchedPath = folder.path;
        store.set({ folder });
        change({ ready: true, ...(view.error === previous ? { error: null } : {}) });
        routeFolder(folder);
      } catch (error) { if (current() && request === folderRequest) fail(error, () => controller.refresh()); }
    },
    /** Applies the update Home would offer, once for each offer, where the installation is set to keep
     *  itself up to date: the launcher's start then does what the game's start does. An update that
     *  fails says why on its scroll and is left to What's new. */
    async automaticUpdate() {
      const state = store.state;
      const offer = offerFor(state.folder, state.update);
      if (checking || ready || !current() || !state.folder?.automaticUpdates?.on || !state.folder.canChange
          || !UPDATE_SOURCES.has(offer?.kind) || (state.job && !state.job.finished) || running(state.game)) return;
      const key = JSON.stringify([path, offer]);
      if (state.ui.automaticTried === key) return;
      store.set({ ui: { ...state.ui, automaticTried: key } });
      await action(async () => {
        // What's new is the page behind the job: it holds the same update for a start that fails.
        const outcome = await beginUpdate({ bridge, path, offer, from: "w8", isCurrent: current });
        if (outcome !== "started" || !current()) return;
        controller.dispose();
        navigate("w3");
      }, () => {
        store.set({ ui: { ...store.state.ui, automaticTried: null } });
        return controller.automaticUpdate();
      }, { keepError: true });
    },
    /** Reads what stands of each expansion for Ready's lines; Expansions reports a read that fails. */
    async expansions() {
      if (!current() || !store.state.session?.expansionsShown) return;
      try {
        const cards = await bridge.call("expansions_status", { folder: path });
        if (current() && cards) store.set({ cards, cardsFolder: path });
      } catch { /* The lines then name the game alone. */ }
    },
    async icon() {
      if (!current()) return;
      const request = ++iconRequest;
      const previous = view.error;
      try {
        const icon = await bridge.call("disc_icon", { folder: path });
        if (current() && request === iconRequest) change({ icon, ...(view.error === previous ? { error: null } : {}) });
      } catch (error) { if (current() && request === iconRequest) fail(error, () => controller.icon()); }
    },
    action(name, error, container) {
      if (!current() || !error.actions?.includes(name)) return Promise.resolve();
      if (name === "retry") return retry?.();
      if (name === "play") return controller.play();
      if (name === "chooseFolder") return controller.locate();
      if (name === "useDefaultFolder") return controller.install();
      if (name === "openLog") return controller.openLocation("gameLog");
      if (name === "openInstalledLauncher") return controller.openInstalled();
      if (name === "openReleases") return action(() => bridge.call("open_link", { id: "releases" }),
        () => controller.action(name, error, container));
      return action(() => store.act(name, { error, bridge, folder: path, container, isCurrent: current }),
        () => controller.action(name, error, container), { keepError: true });
    },
    async start() {
      if (started || !current()) return;
      started = true;
      if (checking) return;
      if (ready) { await controller.refresh(); await controller.expansions(); return; }
      routeFolder(store.state.folder);
      if (!current()) return;
      unsubscribe = store.subscribe(state => {
        if (!current()) return;
        routeFolder(state.folder);
        const nextOffer = JSON.stringify(state.session?.offered);
        const nextVersion = state.folder?.inspection.installation?.version;
        if (nextOffer !== offered || nextVersion !== version) {
          offered = nextOffer;
          version = nextVersion;
          void controller.check(false);
        }
        void controller.automaticUpdate();
      });
      const state = store.state;
      const offer = offerFor(state.folder, state.update);
      const forwarded = state.session?.offered;
      const unseenOffer = forwarded && (offer?.kind !== "offered"
        || offer.path !== forwarded.path || offer.version !== forwarded.version);
      // ui_ready owns the first feed request for the startup folder.
      const awaitingStartup = state.update === null && path === state.session?.start.path
        && version === state.session?.start.inspection.installation?.version;
      await Promise.all([controller.icon(), (!offer && !awaitingStartup) || (unseenOffer && !awaitingStartup)
        ? controller.check(false) : Promise.resolve()]);
      await controller.automaticUpdate();
    },
  };
  return controller;
}

/** The rendered page reads no unrelated job progress or expansion selection. */
export function reads(state) {
  return [state.folder, state.update, state.game, state.session?.expansionsShown,
    state.session?.offered, state.ui?.textSizeNotKept, state.ui.locate, owner?.snapshot()];
}

/** The reusable error block keeps Retry bound to the operation that actually failed. */
export function errors(controller, body, id, platform) {
  const error = controller.snapshot().error;
  if (!error) return null;
  const block = errorBlock(error, { id, platform, detailsOpen: controller.details(id),
    onDetails: open => controller.remember(id, open),
    context: { actions: Object.fromEntries((error.actions ?? []).map(name =>
      [name, () => controller.action(name, error, body)])) } });
  const located = store.state.ui.locate;
  if (located?.chosen && !located.found) block.append(
    say(el("p", { class: "gdl-ink gdl-small gdl-floor" }), "common.locate.none", { folder: A.path(located.chosen) }),
    stack([item("common.locate.installThere", { focus: `${id}-install-there`,
      onActivate: () => controller.install(located.chosen) })]));
  return block;
}

function iconCanvas(icon) {
  if (!icon || !Number.isInteger(icon.width) || !Number.isInteger(icon.height)
      || icon.width <= 0 || icon.height <= 0 || icon.rgba.length !== icon.width * icon.height * ICON_CHANNELS) return null;
  // Native frames retain their dimensions; CSS gives each frame the same footprint on the bar.
  const canvas = el("canvas", { class: "gdl-disc-icon", width: icon.width, height: icon.height, "aria-hidden": "true" });
  canvas.getContext("2d").putImageData(new ImageData(new Uint8ClampedArray(icon.rgba), icon.width, icon.height), 0, 0);
  return canvas;
}

/** Builds Home from supplied views; check and preview never start native reads. */
export function render({ folder, update, game, session, ui, bridge = ipc, navigate = router.go,
  checking = Boolean(window.__GDL_CHECK__ || window.__GDL_PREVIEW__) }) {
  if (!owner?.current() || owner.path !== folder?.path || ownerBridge !== bridge || ownerChecking !== checking) {
    owner?.dispose();
    owner = createController({ bridge, navigate, checking, path: folder?.path });
    ownerBridge = bridge;
    ownerChecking = checking;
  }
  const controller = owner;
  const local = controller.snapshot();
  const body = el("div", { class: "gdl-w5" });
  const heading = el("h1", { id: "w5-title", class: "gdl-sr" },
    say(el("span", { class: "gdl-floor" }), "page.w5.title"));
  const offer = offerFor(folder, update);
  const older = offer?.kind === "olderLauncher";
  const available = ["release", "bundled", "offered"].includes(offer?.kind);
  const seeNew = () => navigate("w8");
  body.append(heading, el("div", { class: "gdl-home-space", "aria-hidden": "true" }));
  if (older || available) {
    const args = { version: A.version(older ? folder.inspection.installation.version : offer.version) };
    if (offer?.kind === "release") args.size = A.bytes(offer.downloadBytes, session.launcher.platform);
    body.append(notice({}, { id: older ? "w5-older" : "w5-update", note: false, details: false, args,
      titleKey: older ? "page.w5.older.title" : "page.w5.update.title",
      factsKey: older ? "page.w5.older.facts" : `page.w5.update.${offer.kind}`,
      action: older ? (folder.installedLauncher ? item("page.w5.older.open", {
        focus: "w5-open-installed", onActivate: () => controller.openInstalled() }) : null)
        : item("page.w5.update.seeNew", { focus: "w5-see-new", onActivate: seeNew }),
    }), el("div", { class: "gdl-home-gap gdl-home-gap-notice", "aria-hidden": "true" }));
  }
  const failure = errors(controller, body, "w5-error", session.launcher.platform);
  if (failure) body.append(failure);
  const isRunning = running(game);
  const play = item("common.play", { className: "gdl-play", focus: "w5-play",
    selected: !local.error?.actions?.length, waiting: isRunning,
    describedBy: isRunning ? "w5-running" : null, onActivate: () => controller.play(), size: 84 });
  play.setAttribute("aria-busy", String(local.pending));
  const choices = stack([play]);
  if (isRunning) choices.append(say(el("p", { id: "w5-running", class: "gdl-ink gdl-small" }), "page.w5.gameRunning"));
  body.append(choices, el("div", { class: "gdl-home-gap gdl-home-gap-game", "aria-hidden": "true" }));
  const locations = folder.folders;
  const gameSection = el("section", { class: "gdl-game-folders", "aria-labelledby": "w5-game" }, [
    word("page.w5.yourGame", { id: "w5-game", className: "gdl-heading-big", size: 46 }),
    rows([
      { key: "page.w5.folder", labelKey: "page.w5.openFolder", kind: "gameFolder", path: locations?.game, focus: "w5-open-folder" },
      { key: "page.w5.saves", labelKey: "page.w5.openSaves", kind: "saves", path: locations?.saves, focus: "w5-open-saves" },
    ], { onOpen: kind => controller.openLocation(kind) }),
  ]);
  const automatic = folder.automaticUpdates;
  if (automatic) {
    const note = say(el("p", { id: "w5-automatic-note", class: "gdl-ink gdl-small gdl-floor" }), "page.w5.automatic.note");
    gameSection.append(toggle("page.w5.automatic", { checked: automatic.on, waiting: !automatic.canChange,
      busy: local.settings, describedBy: note.id, reasonKey: "page.w5.automatic.locked", focus: "w5-automatic",
      onChange: on => controller.automatic(on) }), note);
  }
  if (folder.cleanupPending) gameSection.append(say(el("p", { class: "gdl-small gdl-ink gdl-floor" }), "page.w5.cleanupPending"));
  body.append(gameSection);
  if (ui?.textSizeNotKept) body.append(say(el("p", { class: "gdl-small gdl-ink gdl-floor", role: "status" }), "common.textSizeNotKept"));
  body.append(el("div", { class: "gdl-home-space gdl-home-bottom", "aria-hidden": "true" }));
  return { id: "w5", name: "page.w5.name", head: "home", sheet: SHEET.w5, body, focus: play,
    bar() {
      const brand = el("div", { class: "gdl-home-brand" }, iconCanvas(local.icon));
      if (session.expansionsShown) brand.append(nav([
        { id: "w5", key: "common.play", focus: "nav-play" },
        { id: "w6", key: "common.expansions", focus: "nav-expansions" },
      ], "w5", { onSelect: id => navigate(id) }));
      return brand;
    },
    barEnd() { return status(folder, update, { onOffer: seeNew, onCheck: () => controller.check(true) }); },
    mount() { void controller.start(); },
    leave() { controller.dispose(); },
  };
}
