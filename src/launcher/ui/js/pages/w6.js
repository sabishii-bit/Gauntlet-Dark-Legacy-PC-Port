/** Shows the two native expansion judgments and confirms changes to their files. */

import * as ipc from "../ipc.js";
import * as store from "../store.js";
import * as router from "../router.js";
import { A, el, say } from "../dom.js";
import { SHEET } from "../art.js";
import { word } from "../components/word.js";
import { item } from "../components/item.js";
import { stack } from "../components/stack.js";
import { nav } from "../components/bar.js";
import { card } from "../components/card.js";
import { status, offerFor } from "../components/status.js";
import { notice } from "../components/notice.js";
import { errorBlock, typedArguments } from "../components/error.js";
import { dialog, showDialog } from "../components/dialog.js";

const SOURCE_ACTIONS = new Set(["add", "repair", "refresh", "replace"]);
const REQUESTS = Object.freeze({
  remove: { kind: "remove" }, keepOn: { kind: "keep", tree: "extracted" },
  keepOff: { kind: "keep", tree: "extracted.off" }, on: { kind: "enable", enabled: true },
  off: { kind: "enable", enabled: false }, check: { kind: "check", tree: null },
  forget: { kind: "forget" }, adopt: { kind: "adopt" },
});
const JOBS = Object.freeze({ remove: "expansionRemove", keep: "expansionRemove", enable: "expansionToggle",
  check: "verify", forget: "expansionForget", adopt: "expansionAdopt" });
let owner = null;
let ownerBridge = null;
let ownerChecking = null;

function problem(error) {
  return error?.code ? error : { code: "internal", rule: "refused", args: {}, actions: ["copyDetails"], detail: String(error) };
}
function confirmation(plan) {
  return !plan?.nothingToDo && ["remove", "keep", "forget"].includes(plan?.request?.kind) ? plan.request.kind : null;
}
function line(key, args = {}) { return say(el("p", { class: "gdl-body gdl-ink gdl-floor" }), key, args); }
function mergeCard(cards, returned) {
  if (!returned) return cards;
  return ["n64", "dreamcast"].map(expansion => expansion === returned.expansion ? returned
    : cards?.find(value => value.expansion === expansion)).filter(Boolean);
}

/** Keeps each plan and asynchronous reply bound to the folder and action that requested it. */
export function createController({ bridge = ipc, navigate = router.go, alert: announceError = router.alert,
  path = store.state.folder?.path, checking = Boolean(window.__GDL_CHECK__ || window.__GDL_PREVIEW__) } = {}) {
  let active = true;
  let mounted = false;
  let starting = false;
  let reading = 0;
  let planning = 0;
  let iconRead = 0;
  let updateRead = 0;
  let retry = null;
  let unsubscribe = null;
  let observedFolder = store.state.folder;
  let observedOffer = JSON.stringify(store.state.session?.offered);
  let heldPlan = null;
  // A chosen folder without an installation is answered here, never handed to another page.
  let view = { error: null, errorExpansion: null, pending: false, icon: null, located: null };
  const disclosures = new Map();
  const current = () => active && store.state.folder?.path === path;
  const permitted = () => current() && Boolean(store.state.session?.expansionsShown);
  const offered = (expansion, action) => permitted() && store.state.cardsFolder === path
    && store.state.cards?.find(value => value.expansion === expansion)?.actions.includes(action);
  const idle = () => !starting && !view.pending && !(store.state.job && !store.state.job.finished);
  const change = patch => { if (current()) { view = { ...view, ...patch }; store.set({}); } };
  function fail(error, again, expansion = null) {
    if (!current()) return;
    retry = again;
    const value = problem(error);
    change({ error: value, errorExpansion: expansion });
    const args = typedArguments(value, store.state.session?.launcher.platform);
    const text = el("span", {}, [
      say(el("span"), [`error.${value.code}.${value.rule}.title`, `error.${value.code}.title`], args), " ",
      say(el("span"), [`error.${value.code}.${value.rule}.body`, `error.${value.code}.body`], args),
    ]);
    announceError(null, {}, text.textContent);
  }
  async function perform(work, again, expansion = null, keepError = false) {
    if (!current()) return;
    const previous = view.error;
    try {
      await work();
      if (current() && !keepError && previous === view.error) change({ error: null, errorExpansion: null });
    } catch (error) { if (current()) fail(error, again, expansion); }
  }
  async function start(plan) {
    if (!permitted() || !store.state.folder?.canChange || starting || store.state.expansion.plan !== plan || heldPlan !== plan
        || (store.state.job && !store.state.job.finished)) return;
    const selection = store.state.expansion;
    starting = true;
    store.set({ confirm: null });
    change({ pending: true, error: null, errorExpansion: null });
    try {
      const queued = [];
      let jobId = null;
      const events = bridge.channel(event => {
        if (jobId) store.jobEvent(event, jobId);
        else queued.push(event);
      });
      const started = await bridge.call("job_start", { planId: plan.planId, events });
      if (!started) return;
      jobId = started.jobId;
      heldPlan = null;
      store.set({ confirm: null, result: null, expansion: { ...selection, plan: null },
        job: { jobId, kind: JOBS[plan.request.kind], from: "w6", folder: path, scope: null,
          phases: plan.phases, phase: null, progress: null, hold: null, notices: [], finished: null, closing: false } });
      for (const event of queued) store.jobEvent(event, jobId);
      // Accepted work keeps its event channel even when navigation overtook the reply.
      navigate("w3");
    } catch (error) {
      heldPlan = null;
      if (current()) {
        store.set({ confirm: null, expansion: { ...store.state.expansion, plan: null } });
        fail(error, () => controller.cardAction(plan.expansion, selection.cardAction), plan.expansion);
      }
    } finally { starting = false; change({ pending: false }); }
  }
  const controller = {
    path, current, snapshot: () => view,
    details: key => disclosures.get(key) ?? false,
    remember(key, open) { disclosures.set(key, open); },
    dispose() { active = false; unsubscribe?.(); },
    async read({ preserveResult = false } = {}) {
      if (!permitted()) return;
      const request = ++reading;
      const folder = store.state.folder;
      const previous = store.state.cards;
      const returned = preserveResult && store.state.resultFolder === path
        ? store.state.result?.card : null;
      try {
        const cards = await bridge.call("expansions_status", { folder: path });
        if (!permitted() || request !== reading || store.state.folder !== folder || store.state.cards !== previous || !cards) return;
        store.set({ cards: mergeCard(cards, returned), cardsFolder: path });
      } catch (error) {
        if (current() && request === reading && store.state.folder === folder && store.state.cards === previous) fail(error, () => controller.read());
      }
    },
    async icon() {
      if (!current()) return;
      const request = ++iconRead;
      try {
        const icon = await bridge.call("disc_icon", { folder: path });
        if (current() && request === iconRead) change({ icon });
      } catch (error) { if (current() && request === iconRead) fail(error, () => controller.icon()); }
    },
    async check(force = false) {
      if (!current() || store.state.folder?.mode === "olderLauncher") return;
      const request = ++updateRead;
      const previous = store.state.update;
      try {
        const answer = await bridge.call("update_check", { folder: path, force });
        if (current() && request === updateRead && store.state.update === previous && answer?.folder === path
            && store.state.folder?.mode !== "olderLauncher") store.set({ update: answer });
      } catch (error) { if (current() && request === updateRead) fail(error, () => controller.check(force)); }
    },
    async attach(expansion = null) {
      if (!permitted() || view.pending) return;
      const job = store.state.job;
      if (!job || job.finished) { navigate("w13"); return; }
      change({ pending: true });
      try {
        const events = bridge.channel(event => store.jobEvent(event, job.jobId));
        const answer = await bridge.call("job_attach", { jobId: job.jobId, events });
        if (!current() || store.state.job?.jobId !== job.jobId) return;
        navigate(answer?.attached ? "w3" : "w13");
      } catch (error) {
        if (current() && store.state.job?.jobId === job.jobId) {
          if (error?.code === "internal" && error.rule === "jobUnknown") navigate("w13");
          else fail(error, () => controller.attach(expansion), expansion);
        }
      }
      finally { change({ pending: false }); }
    },
    async cardAction(expansion, action) {
      if (!offered(expansion, action) || view.pending || starting || action === "leave") return;
      if (action === "openTask") return controller.attach(expansion);
      if (action === "updateLauncher") return perform(() => bridge.call("open_link", { id: "releases" }),
        () => controller.cardAction(expansion, action), expansion);
      if (action === "openInstalledLauncher") return perform(() => bridge.call("open_installed_launcher", { folder: path }),
        () => controller.cardAction(expansion, action), expansion);
      if (!idle() || !store.state.folder?.canChange) return;
      if (SOURCE_ACTIONS.has(action)) {
        store.set({ confirm: null, expansion: { expansion, change: action, source: null, plan: null, folder: path } });
        navigate("w7", { expansion, change: action });
        return;
      }
      const request = REQUESTS[action];
      if (!request) return;
      const token = ++planning;
      const folder = store.state.folder;
      heldPlan = null;
      change({ pending: true, error: null, errorExpansion: null });
      store.set({ confirm: null, expansion: { ...store.state.expansion, expansion, cardAction: action, plan: null, folder: path } });
      try {
        const plan = await bridge.call("plan_expansion_change", { folder: path, platform: expansion, request });
        if (!permitted() || token !== planning || folder !== store.state.folder || !offered(expansion, action)
            || !plan || plan.expansion !== expansion || JSON.stringify(plan.request) !== JSON.stringify(request)) return;
        heldPlan = plan;
        store.set({ expansion: { ...store.state.expansion, plan }, confirm: confirmation(plan) });
        if (!confirmation(plan)) await start(plan);
      } catch (error) { if (current() && token === planning) fail(error, () => controller.cardAction(expansion, action), expansion); }
      finally { if (token === planning) change({ pending: false }); }
    },
    confirm: (expected = store.state.expansion.plan) => {
      if (!permitted() || expected !== store.state.expansion.plan || expected !== heldPlan
          || !confirmation(expected) || store.state.confirm !== confirmation(expected)) return Promise.resolve();
      return start(expected);
    },
    cancel(expected = store.state.expansion.plan) {
      if (!current() || starting || store.state.expansion.plan !== expected) return;
      ++planning;
      heldPlan = null;
      store.set({ confirm: null, expansion: { ...store.state.expansion, plan: null } });
    },
    async action(name, error, container) {
      if (!current() || !error.actions?.includes(name)) return;
      if (name === "retry") return retry?.();
      if (name === "stop") { controller.cancel(); change({ error: null, errorExpansion: null }); return; }
      // A folder choice keeps its refusal in view beside its answer, as Home does.
      const keepError = ["copyDetails", "chooseFolder"].includes(name);
      return perform(async () => {
        if (name === "openReleases") await bridge.call("open_link", { id: "releases" });
        else if (name === "openInstalledLauncher") await bridge.call("open_installed_launcher", { folder: path });
        else if (name === "play") {
          const game = await bridge.call("game_launch", { folder: path });
          if (current() && game) store.gameReply(game);
        } else if (name === "openLog") await bridge.call("open_location", { kind: "gameLog", folder: path });
        else if (name === "chooseFolder") {
          const located = await bridge.call("install_locate");
          if (!current() || !located?.chosen) return;
          if (located.found) { store.set({ folder: located.found }); navigate(router.route({ start: located.found, job: null, hint: "none" })); }
          else change({ located });
        } else if (["useDefaultFolder", "useSuggestedFolder"].includes(name)) {
          const suggested = name === "useSuggestedFolder";
          const answer = suggested ? await bridge.call("install_inspect", { path }) : await bridge.call("install_default");
          const folder = suggested ? answer?.suggested : answer?.path;
          if (current() && folder) { store.set({ install: { ...store.state.install, folder, status: null, plan: null } }); navigate("w2"); }
        } else await store.act(name, { error, bridge, folder: path, container, isCurrent: current });
      }, () => controller.action(name, error, container), view.errorExpansion, keepError);
    },
    installThere() {
      const chosen = view.located?.chosen;
      if (!current() || view.pending || !chosen) return;
      store.set({ install: { ...store.state.install, folder: chosen, status: null, plan: null } });
      navigate("w2");
    },
    mount(params = {}) {
      if (mounted || !current()) return;
      mounted = true;
      if (!permitted()) { navigate("w5"); return; }
      if (checking) return;
      const continuation = store.state.expansion?.continuation;
      const job = store.state.job;
      if (continuation?.folder === path && continuation.jobId === job?.jobId
          && job.finished?.outcome === "succeeded" && job.finished.result?.kind === "expansionRemoved"
          && job.finished.result.expansion === continuation.expansion) {
        store.set({ expansion: { ...store.state.expansion, expansion: continuation.expansion, change: "add",
          source: continuation.source, plan: null, continuation: null } });
        navigate("w7", { removed: true });
        return;
      }
      if (job?.from === "w6" && job.folder === path && job.finished?.outcome === "failed") {
        retry = () => controller.cardAction(store.state.expansion.expansion, store.state.expansion.cardAction);
        change({ error: job.finished.error, errorExpansion: store.state.expansion.expansion });
      }
      unsubscribe = store.subscribe(state => {
        if (!current()) return;
        if (!state.session?.expansionsShown) { navigate("w5"); return; }
        if (state.folder !== observedFolder) {
          observedFolder = state.folder;
          heldPlan = null;
          if (state.confirm) controller.cancel();
          void controller.read();
        }
        const next = JSON.stringify(state.session?.offered);
        if (next !== observedOffer) { observedOffer = next; void controller.check(); }
      });
      // Preserve the lock's returned judgment once; later visits must see external changes.
      const preserveResult = store.state.ui.expansionResult !== store.state.result;
      store.set({ ui: { ...store.state.ui, expansionResult: store.state.result } });
      void controller.read({ preserveResult });
      void controller.icon();
      const awaitingStartup = store.state.update === null && path === store.state.session?.start.path;
      if (!offerFor(store.state.folder, store.state.update) && !awaitingStartup) void controller.check();
      if (params.action && store.state.ui.expansionIntent !== params) {
        store.set({ ui: { ...store.state.ui, expansionIntent: params } });
        if (params.action === "retry") void controller.cardAction(store.state.expansion.expansion, store.state.expansion.cardAction);
        else if (params.error?.actions?.includes(params.action)) void controller.action(params.action, params.error);
      }
    },
  };
  return controller;
}

/** Only expansion views, the ribbon and the local asynchronous state redraw this page. */
export function reads(state) {
  return [state.folder, state.cards, state.cardsFolder, state.result, state.resultFolder, state.job?.kind, state.job?.finished, state.update,
    state.session?.expansionsShown, state.session?.offered, state.confirm, state.expansion, owner?.snapshot()];
}

/** Keeps a refusal beside the card whose operation failed. */
export function errors(controller, body, id, platform) {
  const error = controller.snapshot().error;
  if (!error) return null;
  return errorBlock(error, { id, platform, detailsOpen: controller.details(id),
    onDetails: open => controller.remember(id, open),
    context: { actions: Object.fromEntries((error.actions ?? []).map(name =>
      [name, () => controller.action(name, error, body)])) } });
}

function resultNotice(result, job) {
  if (!result?.expansion) return null;
  const args = { expansion: A.value("expansion", result.expansion) };
  let key = null;
  if (result.kind === "expansionInstalled") key = { add: "added", repair: "repaired", replace: "replaced" }[result.change];
  else if (result.kind === "expansionRemoved") {
    if (result.retired?.length) {
      key = result.checked ? "kept" : "removed";
      if (result.checked) args.tree = A.value("tree", result.checked.tree);
    } else if (result.checked) {
      key = result.checked.intact ? "checkedWhole" : "checkedDamaged";
      args.n = A.count(result.checked.damageCount);
    }
  } else if (result.kind === "expansionSwitched" && result.renamed) key = result.tree === "extracted" ? "switchedOn" : "switchedOff";
  else if (result.kind === "expansionChecked") {
    key = result.checked.intact ? "checkedWhole" : "checkedDamaged";
    args.n = A.count(result.checked.damageCount);
  } else if (result.kind === "expansionRecorded") {
    key = job?.kind === "expansionAdopt" ? "adopted" : job?.kind === "expansionForget" ? "forgotten" : null;
  }
  return key ? notice({}, { id: "w6-result", titleKey: `page.w6.result.${key}`, args, details: false }) : null;
}
function iconCanvas(icon) {
  if (!icon || !Number.isInteger(icon.width) || !Number.isInteger(icon.height) || icon.width <= 0 || icon.height <= 0
      || icon.rgba.length !== icon.width * icon.height * 4) return null;
  const canvas = el("canvas", { class: "gdl-disc-icon", width: icon.width, height: icon.height, "aria-hidden": "true" });
  canvas.getContext("2d").putImageData(new ImageData(new Uint8ClampedArray(icon.rgba), icon.width, icon.height), 0, 0);
  return canvas;
}

/** Builds both cards from native views; check vectors can show a confirmation without consuming it. */
export function render({ folder, cards = [], cardsFolder, result, resultFolder, job, update, session, confirm, expansion, params = {},
  bridge = ipc, navigate = router.go, alert = router.alert,
  checking = Boolean(window.__GDL_CHECK__ || window.__GDL_PREVIEW__) }) {
  if (!owner?.current() || owner.path !== folder?.path || ownerBridge !== bridge || ownerChecking !== checking) {
    owner?.dispose();
    owner = createController({ bridge, navigate, alert, checking, path: folder?.path });
    ownerBridge = bridge;
    ownerChecking = checking;
  }
  const controller = owner;
  const local = controller.snapshot();
  const platform = session.launcher.platform;
  const body = el("section", { class: "gdl-w6" });
  const title = word("page.w6.title", { tag: "h1", id: "w6-title", className: "gdl-title", size: 42 });
  body.append(title, line("page.w6.lede"));
  if (!folder.canChange) body.append(line("page.w6.olderLauncher"));
  const shownResult = resultFolder === folder.path ? result : null;
  const resultLine = resultNotice(shownResult, job);
  if (resultLine) body.append(resultLine);
  for (const [index, value] of (shownResult?.notices ?? []).entries()) {
    const id = `w6-notice-${index}`;
    body.append(notice(value, { id, detailsOpen: controller.details(id), onDetails: open => controller.remember(id, open) }));
  }
  if (local.error && !local.errorExpansion) body.append(errors(controller, body, "w6-error", platform));
  if (local.located) body.append(line("common.locate.none", { folder: A.path(local.located.chosen) }),
    stack([item("common.locate.installThere", { focus: "w6-install-there", onActivate: () => controller.installThere() })]));
  const grid = el("div", { class: "gdl-cards" });
  let selected = false;
  for (const expansionId of session.expansionsShown ? ["n64", "dreamcast"] : []) {
    const view = cardsFolder === folder.path ? cards?.find(value => value.expansion === expansionId) : null;
    if (!view) continue;
    const failure = local.errorExpansion === expansionId ? errors(controller, body, `card-${expansionId}-error`, platform) : null;
    const choose = !selected && !local.error?.actions?.length && view.actions.some(action => action !== "leave");
    grid.append(card(view, { platform, onAction: (id, action) => controller.cardAction(id, action),
      error: failure, pending: local.pending, selected: choose,
      detailsOpen: controller.details(`card-${expansionId}`), onDetails: open => controller.remember(`card-${expansionId}`, open) }));
    selected ||= choose;
  }
  body.append(grid);
  let modal = null;
  return { id: "w6", name: "page.w6.name", head: "home", sheet: SHEET.reading, body, focus: title,
    header() {
      const brand = el("div", { class: "gdl-home-brand" }, [iconCanvas(local.icon),
        say(el("span", { class: "gdl-wordmark" }), "common.wordmark")]);
      if (session.expansionsShown) brand.append(nav([
        { id: "w5", key: "common.play", focus: "nav-play" },
        { id: "w6", key: "common.expansions", focus: "nav-expansions" },
      ], "w6", { onSelect: id => navigate(id) }));
      return el("header", { class: "gdl-head gdl-tight gdl-home-head" }, [brand,
        status(folder, update, { onOffer: () => navigate("w8"), onCheck: () => controller.check(true) })]);
    },
    mount() {
      controller.mount(params);
      const plan = expansion?.plan;
      if (confirm && confirm === confirmation(plan)) {
        const args = confirm === "remove" ? { expansion: A.value("expansion", plan.expansion) }
          : confirm === "keep" ? { tree: A.value("tree", plan.tree) } : {};
        const dialogBody = confirm === "keep" ? { key: plan.size ? "dialog.keep.body" : "dialog.keep.bodyNoSize",
          args: plan.size ? { size: A.bytes(plan.size.bytes, platform) } : {} } : `dialog.${confirm}.body`;
        modal = dialog({ id: `w6-${confirm}-dialog`, title: `dialog.${confirm}.title`, args, body: dialogBody,
          safe: confirm === "remove" ? "dialog.remove.keep" : `dialog.${confirm}.back`, other: `dialog.${confirm}.confirm`,
          onSafe: () => controller.cancel(plan), onOther: () => controller.confirm(plan) });
        body.closest(".gdl").append(modal);
        showDialog(modal);
      }
      return () => { if (modal?.open) modal.close(); modal?.remove(); };
    },
    leave() { controller.dispose(); },
  };
}
