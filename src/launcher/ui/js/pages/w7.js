/** Reads an expansion dump and confirms the native plan before starting its job. */

import * as ipc from "../ipc.js";
import * as store from "../store.js";
import * as router from "../router.js";
import { A, el, say, setText } from "../dom.js";
import { SHEET } from "../art.js";
import { word } from "../components/word.js";
import { item } from "../components/item.js";
import { stack } from "../components/stack.js";
import { steps } from "../components/steps.js";
import { mark } from "../components/marks.js";
import { runIn } from "../components/notice.js";
import { errorBlock, typedArguments } from "../components/error.js";
import { tech } from "../components/tech.js";
import { dragLine, takePaths } from "../components/drop.js";
import { dialog, showDialog } from "../components/dialog.js";

const EXPANSIONS = new Set(["n64", "dreamcast"]);
const CHANGES = new Set(["add", "repair", "refresh", "replace"]);
let owner = null;
let ownerBridge = null;
let ownerChecking = null;
const busy = input => Boolean(input.sourceReading || input.planning || input.starting);
const errorKey = (error, part) => [`error.${error.code}.${error.rule}.${part}`, `error.${error.code}.${part}`];

function otherSlot(error, input) {
  const found = error?.args?.found;
  return error?.code === "source.wrongSlot" && error.actions?.includes("useInOtherSlot")
    && EXPANSIONS.has(found) && found !== input.expansion && input.source?.path ? found : null;
}

/** Space is a native judgment; the page supplies only its corresponding words and choices. */
export function spaceError(plan) {
  if (!["removeFirst", "short"].includes(plan?.space)) return null;
  const removal = plan.space === "removeFirst";
  return { code: removal ? "expansion.spaceForRepair" : "space.insufficient", rule: "space",
    args: { needed: plan.neededBytes, available: plan.availableBytes,
      ...(removal ? { freed: plan.oldBytes } : {}) },
    actions: removal ? ["removeThenAdd", "copyDetails"] : ["retry", "copyDetails"], detail: null };
}

/** Invalidates late reads and binds every confirmation to the dump and plan it displayed. */
export function createController({ bridge = ipc, navigate = router.go, alert: announceError = router.alert,
  path = store.state.folder?.path, checking = Boolean(window.__GDL_CHECK__ || window.__GDL_PREVIEW__) } = {}) {
  let active = true;
  let mounted = false;
  let sourceRead = 0;
  let planRead = 0;
  let picking = false;
  let starting = false;
  let unsubscribe = null;
  let retry = null;
  let approval = null;
  // A chosen folder without an installation belongs to this visit, not to the shared selection.
  let located = null;
  const disclosures = new Map();
  const current = () => active && store.state.folder?.path === path;
  const allowed = () => current() && store.state.session?.expansionsShown && store.state.folder?.canChange
    && EXPANSIONS.has(store.state.expansion.expansion);
  const patch = changes => { if (current()) store.set({ expansion: { ...store.state.expansion, ...changes } }); };
  function fail(error, again) {
    if (!current()) return;
    retry = again;
    const value = error?.code ? error : { code: "internal", rule: "refused", args: {}, actions: ["copyDetails"], detail: String(error) };
    patch({ error: value, planning: false });
    const args = typedArguments(value, store.state.session?.launcher.platform);
    const line = el("span", {}, [say(el("span"), errorKey(value, "title"), args), " ",
      say(el("span"), errorKey(value, "body"), args)]);
    announceError(null, {}, line.textContent);
  }
  function clearConfirmation() {
    approval = null;
    if (current()) store.set({ confirm: null });
  }
  async function plan() {
    const input = store.state.expansion;
    if (!allowed() || starting || busy(input) || input.source?.verdict !== "supported"
        || input.source.slot !== input.expansion) return;
    const request = ++planRead;
    const source = input.source;
    const expansion = input.expansion;
    retry = null;
    clearConfirmation();
    patch({ planning: true, plan: null, error: null });
    try {
      const view = await bridge.call("plan_expansion", { folder: path, platform: expansion, source: source.path });
      if (!allowed() || request !== planRead || store.state.expansion.source !== source
          || store.state.expansion.expansion !== expansion) return;
      patch({ plan: view?.expansion === expansion ? view : null, planning: false });
    } catch (error) { if (current() && request === planRead) fail(error, plan); }
  }
  async function readSource(pathname, picker = false) {
    if (!allowed() || starting || (picker && picking)) return;
    const previous = store.state.expansion;
    const expansion = previous.expansion;
    const request = ++sourceRead;
    ++planRead;
    if (picker) picking = true;
    clearConfirmation();
    patch({ sourceReading: true, planning: false, error: null });
    try {
      const source = picker ? await bridge.call("pick_source", { slot: expansion })
        : await bridge.call("source_identify", { path: pathname, slot: expansion });
      if (!allowed() || request !== sourceRead || store.state.expansion.expansion !== expansion) return;
      if (source) retry = null;
      patch({ sourceReading: false, ...(source ? { source, plan: null } : { error: previous.error }) });
      if (source || !store.state.expansion.plan) await plan();
    } catch (error) {
      if (current() && request === sourceRead) {
        patch({ sourceReading: false, plan: null });
        fail(error, () => readSource(pathname, picker));
      }
    } finally { if (picker) picking = false; }
  }
  async function begin(planView, removeFirst = false) {
    if (!allowed() || starting || busy(store.state.expansion) || (store.state.job && !store.state.job.finished)) return;
    const input = store.state.expansion;
    const source = input.source;
    starting = true;
    patch({ starting: true, error: null });
    const queued = [];
    let jobId = null;
    const events = bridge.channel(event => {
      if (jobId) store.jobEvent(event, jobId);
      else queued.push(event);
    });
    try {
      const started = await bridge.call("job_start", { planId: planView.planId, events });
      if (!started) { starting = false; patch({ starting: false }); return; }
      jobId = started.jobId;
      store.set({ result: null, job: { jobId, kind: removeFirst ? "expansionRemove" : "expansionInstall", from: "w7", folder: path,
        scope: null, phases: planView.phases, phase: null, progress: null, hold: null, notices: [], finished: null, closing: false },
      expansion: { ...input, starting: false, plan: null,
        continuation: removeFirst ? { folder: path, source, expansion: input.expansion, jobId } : null } });
      for (const event of queued) store.jobEvent(event, jobId);
      // Once accepted, the job and its channel must remain visible even after a page change.
      navigate("w3");
    } catch (error) {
      starting = false;
      if (current()) { patch({ starting: false, plan: null }); fail(error, plan); }
    }
  }
  const controller = {
    path, current, snapshot: () => store.state.expansion,
    details: key => disclosures.get(key) ?? false,
    remember(key, open) { disclosures.set(key, open); },
    dispose() { active = false; unsubscribe?.(); },
    plan, source: path => readSource(path), chooseSource: () => readSource(null, true),
    cancel: clearConfirmation,
    async otherSlot(error) {
      const input = store.state.expansion;
      const found = otherSlot(error, input);
      if (!allowed() || starting || busy(input) || !found
          || (error !== input.error && error !== input.source?.problem)) return;
      const pathname = input.source.path;
      clearConfirmation();
      retry = null;
      patch({ expansion: found, change: "add", source: null, plan: null, error: null, continuation: null });
      await readSource(pathname);
    },
    back() { clearConfirmation(); navigate("w6"); },
    located: () => located,
    installThere() {
      const chosen = located?.chosen;
      if (!current() || starting || !chosen) return;
      store.set({ install: { ...store.state.install, folder: chosen, status: null, plan: null } });
      navigate("w2");
    },
    async start() {
      const input = store.state.expansion;
      if (!allowed() || starting || busy(input) || input.error || input.source?.verdict !== "supported"
          || input.source.slot !== input.expansion || input.plan?.expansion !== input.expansion || input.plan?.space !== "fits") return;
      if (input.plan.change === "replace") {
        approval = { plan: input.plan, source: input.source };
        store.set({ confirm: "replace" });
      } else await begin(input.plan);
    },
    removeThenAdd() {
      const input = store.state.expansion;
      if (!allowed() || starting || busy(input) || input.plan?.expansion !== input.expansion || input.plan?.space !== "removeFirst") return;
      approval = { plan: input.plan, source: input.source };
      store.set({ confirm: "removeThenAdd" });
    },
    confirm: async () => {
      const input = store.state.expansion;
      const kind = store.state.confirm;
      if (!allowed() || starting || busy(input) || !["replace", "removeThenAdd"].includes(kind)) return;
      const accepted = approval ?? (checking ? { plan: input.plan, source: input.source } : null);
      if (!accepted || accepted.plan !== input.plan || accepted.source !== input.source) { clearConfirmation(); return; }
      clearConfirmation();
      if (kind === "replace" && input.plan?.space === "fits" && input.plan.change === "replace") await begin(input.plan);
      else if (kind === "removeThenAdd" && input.plan?.space === "removeFirst") {
        const request = ++planRead;
        patch({ planning: true });
        try {
          const removal = await bridge.call("plan_expansion_change", { folder: path, platform: input.expansion, request: { kind: "remove" } });
          if (!allowed() || request !== planRead || store.state.expansion.source !== accepted.source) return;
          patch({ planning: false });
          if (removal?.expansion !== input.expansion || removal.request?.kind !== "remove") return;
          await begin(removal, true);
        } catch (error) { if (current() && request === planRead) fail(error, plan); }
      }
    },
    async action(name, error, container) {
      if (!current() || !error?.actions?.includes(name)) return;
      try {
        if (name === "chooseSource") await controller.chooseSource();
        else if (name === "useInOtherSlot") await controller.otherSlot(error);
        else if (name === "retry") { patch({ error: null }); await (retry ? retry() : plan()); }
        else if (name === "removeThenAdd") controller.removeThenAdd();
        else if (name === "stop") controller.back();
        else if (name === "openReleases") await bridge.call("open_link", { id: "releases" });
        else if (name === "openInstalledLauncher") await bridge.call("open_installed_launcher", { folder: path });
        else if (name === "openLog") await bridge.call("open_location", { kind: "gameLog", folder: path });
        else if (name === "play") {
          const game = await bridge.call("game_launch", { folder: path });
          if (current() && game) store.gameReply(game);
        } else if (name === "chooseFolder") {
          const answer = await bridge.call("install_locate");
          if (!current() || !answer?.chosen) return;
          if (answer.found) {
            store.set({ folder: answer.found });
            navigate(router.route({ start: answer.found, job: null, hint: "none" }));
          } else {
            located = answer;
            store.set({});
          }
        } else if (["useDefaultFolder", "useSuggestedFolder"].includes(name)) {
          const answer = name === "useSuggestedFolder" ? await bridge.call("install_inspect", { path })
            : await bridge.call("install_default");
          const folder = name === "useSuggestedFolder" ? answer?.suggested : answer?.path;
          if (current() && folder) {
            store.set({ install: { ...store.state.install, folder, status: null, plan: null } });
            navigate("w2");
          }
        } else await store.act(name, { error, bridge, folder: path, container, isCurrent: current });
      } catch (failure) { if (current()) fail(failure, () => controller.action(name, error, container)); }
    },
    mount(params = {}) {
      if (mounted || !current()) return;
      mounted = true;
      if (!store.state.session?.expansionsShown) { navigate("w5"); return; }
      if (checking) return;
      if (!store.state.folder?.canChange) { navigate("w6"); return; }
      patch({ sourceReading: false, planning: false, starting: false });
      const input = store.state.expansion;
      const job = store.state.job;
      if (input.continuation && job?.jobId === input.continuation.jobId && job.finished) patch({ continuation: null });
      const returnedError = job?.from === "w7" && job.folder === path && job.finished?.error
        && input.handledJob !== job.jobId ? job.finished.error : null;
      if (returnedError) { patch({ error: returnedError, handledJob: job.jobId }); retry = plan; }
      if (params.removed) patch({ change: "add", plan: null });
      const consume = () => { if (allowed() && !starting) takePaths(controller.source); };
      unsubscribe = store.subscribe(consume);
      if (params.slot && EXPANSIONS.has(params.slot) && input.handledIntent !== params) {
        patch({ expansion: params.slot, change: "add", source: null, plan: null, handledIntent: params });
        void controller.source(params.path);
      } else if (params.action && input.handledIntent !== params) {
        patch({ handledIntent: params });
        if (params.action === "chooseSource") void controller.chooseSource();
        else if (params.action === "retry") {
          const expected = sourceRead;
          void plan().then(() => { if (current() && expected === sourceRead) return controller.start(); });
        } else if (params.action === "removeThenAdd") void plan().then(() => controller.removeThenAdd());
        else if (params.error?.actions?.includes(params.action)) {
          // The task page adds its outcome to a copy; continue from this job's retained refusal.
          const error = params.action === "useInOtherSlot" && returnedError ? returnedError : params.error;
          void controller.action(params.action, error);
        } else if (!store.state.expansion.plan && !returnedError) void plan();
      } else if (!store.state.expansion.plan && !returnedError) void plan();
      consume();
    },
  };
  return controller;
}

/** Includes the shared native drop state and retained confirmation in redraw decisions. */
export function reads(state) {
  return [state.folder, state.expansion, state.install.dragging, state.confirm, state.ui.detailsOpen,
    state.session?.expansionsShown, state.session?.launcher.platform, owner?.located()];
}

/** Shows native dump facts and keeps Go waiting until a fitting plan has been read. */
export function render({ expansion: input, folder, install, session, ui, confirm, params = {}, bridge = ipc,
  navigate = router.go, alert = router.alert, checking = Boolean(window.__GDL_CHECK__ || window.__GDL_PREVIEW__) }) {
  if (!owner?.current() || ownerBridge !== bridge || ownerChecking !== checking) {
    owner?.dispose();
    owner = createController({ bridge, navigate, alert, checking, path: folder?.path });
    ownerBridge = bridge;
    ownerChecking = checking;
  }
  const controller = owner;
  const expansion = EXPANSIONS.has(input.expansion) ? input.expansion : "n64";
  const change = CHANGES.has(input.change) ? input.change : "add";
  const platform = session?.launcher.platform;
  const source = input.source;
  const plan = input.plan;
  const error = input.error ?? spaceError(plan);
  const permitted = Boolean(session?.expansionsShown && folder?.canChange && EXPANSIONS.has(input.expansion));
  const ready = permitted && !busy(input) && !error && source?.verdict === "supported"
    && source.slot === expansion && plan?.expansion === expansion && plan?.space === "fits";
  const body = el("section", { class: "gdl-w7" });
  const title = word(`page.w7.title.${change}`, { args: { expansion: A.value("expansion", expansion) },
    tag: "h1", id: "w7-title", className: "gdl-title", size: 42 });
  body.append(title, say(el("p", { class: "gdl-ink gdl-body gdl-floor" }), "page.w7.intro"));
  const disc = el("div", { class: "gdl-disc gdl-floor" });
  if (install.dragging) disc.append(dragLine("page.w7.dragOver"));
  else {
    if (input.sourceReading || source?.verdict === "unchecked") disc.append(say(el("p", { class: "gdl-ink gdl-body" }), "page.w7.reading"));
    else if (source?.verdict === "supported") {
      const nativeTitle = el("span", { class: "gdl-disc-title gdl-ink" });
      if (source.title != null) setText(nativeTitle, source.title);
      disc.append(el("p", { class: "gdl-disc-line" }, [nativeTitle, " ",
        el("span", { class: "gdl-recognised gdl-ink gdl-small" }, [mark("tick"), " ", say(el("span"), "common.recognised")])]),
      say(el("p", { class: "gdl-ink gdl-small" }), "page.w7.files", { n: A.count(source.files.length) }));
    } else if (source?.problem) disc.append(el("p", { class: "gdl-ink gdl-body", id: "w7-source-refused" },
      [runIn("page.w2.discRefusal"), " ", say(el("span"), errorKey(source.problem, "title"), typedArguments(source.problem, platform)),
        " ", say(el("span"), errorKey(source.problem, "body"), typedArguments(source.problem, platform))]));
    else disc.append(say(el("p", { class: "gdl-ink gdl-body" }), `page.w7.empty.${expansion}`));
    if (permitted) {
      const choices = el("div", { class: "gdl-source-choices" }, item(source ? "page.w7.chooseAnother" : "page.w7.choose",
        { focus: "choose-source", onActivate: controller.chooseSource }));
      if (otherSlot(source?.problem, input)) choices.append(item("action.useInOtherSlot", {
        focus: "use-other-slot", onActivate: () => controller.otherSlot(source.problem),
      }));
      disc.append(choices);
    }
  }
  body.append(steps([{ key: "page.w7.step", id: "w7-step", body: disc }]));
  if (plan?.verified) body.append(say(el("p", { class: "gdl-ink gdl-body gdl-floor" }), "page.w7.verified",
    { verified: A.value("verified", plan.verified) }));
  if (error) {
    const actions = error.actions.filter(name => name !== "useInOtherSlot" || (permitted && otherSlot(error, input)));
    body.append(errorBlock({ ...error, actions }, { id: "w7-error", platform,
      detailsOpen: controller.details("error"), onDetails: open => controller.remember("error", open),
      context: { actions: Object.fromEntries(actions.map(name => [name, () => controller.action(name, error, body)])) } }));
  }
  const located = controller.located();
  if (located) body.append(say(el("p", { class: "gdl-ink gdl-body gdl-floor" }), "common.locate.none",
    { folder: A.path(located.chosen) }), stack([item("common.locate.installThere", { focus: "w7-install-there",
    onActivate: () => controller.installThere() })]));
  const detailsBody = el("div", { id: "w7-details", class: "gdl-w7-details" });
  detailsBody.hidden = !ui.detailsOpen;
  if (source) detailsBody.append(tech(source.files.join("\n"), "page.w7.step", { focus: "w7-files" }));
  if (source?.problem) detailsBody.append(tech(`${source.problem.code} (${source.problem.rule})${source.problem.detail ? `\n${source.problem.detail}` : ""}`,
    "common.technicalDetails", { focus: "w7-source-technical" }));
  body.append(detailsBody);
  const details = item("common.details", { focus: "details", expanded: ui.detailsOpen, controls: detailsBody.id,
    onActivate: () => store.set({ ui: { ...store.state.ui, detailsOpen: !store.state.ui.detailsOpen } }) });
  const room = el("p", { id: "w7-space", class: "gdl-w2-space gdl-ink gdl-small" });
  if (plan?.space === "fits") {
    room.append(say(el("span"), "page.w2.space.needs", { needed: A.bytes(plan.neededBytes, platform) }), " · ",
      say(el("span"), plan.volume == null ? "page.w2.space.freeHere" : "page.w2.space.free",
        { free: A.bytes(plan.availableBytes, platform), volume: A.path(plan.volume ?? "") }));
  } else say(room, !source ? "page.w7.waits.dump" : error?.code === "space.insufficient" || plan?.space === "removeFirst"
    ? "page.w7.waits.space" : "page.w7.waits.other");
  const go = permitted ? item(`page.w7.go.${change}`, { focus: "w7-go", selected: !error?.actions?.length,
    waiting: !ready, describedBy: "w7-space", onActivate: controller.start }) : null;
  let modal = null;
  return { id: "w7", name: "page.w7.name", head: "back", back: controller.back, sheet: SHEET.reading,
    body, acts: stack([details, room, go], { className: "gdl-w7-acts" }), focus: title,
    leave() { controller.dispose(); if (owner === controller) owner = null; },
    mount() {
      controller.mount(params);
      if (["replace", "removeThenAdd"].includes(confirm) && permitted) modal = dialog({ id: `w7-${confirm}`,
        title: `dialog.${confirm}.title`, body: [`dialog.${confirm}.body`], safe: `dialog.${confirm}.back`,
        other: `dialog.${confirm}.confirm`, onSafe: controller.cancel, onOther: controller.confirm });
      if (modal) { body.closest(".gdl").append(modal); showDialog(modal, go ?? details); }
      const keydown = event => {
        if (event.key !== "Escape" || event.defaultPrevented || document.querySelector("dialog[open]")) return;
        event.preventDefault();
        controller.back();
      };
      window.addEventListener("keydown", keydown);
      return () => { window.removeEventListener("keydown", keydown); if (modal?.open) modal.close(); modal?.remove(); };
    } };
}
