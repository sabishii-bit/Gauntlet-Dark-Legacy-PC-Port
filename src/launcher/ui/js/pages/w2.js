/** Chooses inputs for a native install plan without judging or changing their files. */

import { A, el, say, setText, pathSpan } from "../dom.js";
import * as ipc from "../ipc.js";
import * as store from "../store.js";
import * as router from "../router.js";
import { sheetFor } from "../art.js";
import { word } from "../components/word.js";
import { item } from "../components/item.js";
import { inkLink } from "../components/bar.js";
import { stack } from "../components/stack.js";
import { steps } from "../components/steps.js";
import { folder } from "../components/folder.js";
import { dragLine, takePaths } from "../components/drop.js";
import { mark } from "../components/marks.js";
import { facts } from "../components/facts.js";
import { runIn, notice, noticeDetails } from "../components/notice.js";
import { typedArguments } from "../components/error.js";
import { tech } from "../components/tech.js";
import { dialog, showDialog } from "../components/dialog.js";

/** Rapid destination changes share one read, before any plan is requested. */
const INSPECT_DELAY = 400;
const WHICH_FILES = new Set(["source.unrecognized", "source.unsupportedContainer", "source.archive"]);
let owner = null;
let ownerBridge = null;
let ownerChecking = null;
let ownerNavigate = null;

const errorKey = (error, part) => [`error.${error.code}.${error.rule}.${part}`, `error.${error.code}.${part}`];
const findings = install => install.plan ?? install.status;
const blocked = install => Boolean(install.error || findings(install)?.blockers?.length);
const busy = install => Boolean(install.sourceReading || install.folderReading || install.planning || install.starting);

/** Findings omit actions on the wire; these are the native destination continuations. */
export function destinationActions(finding) {
  if (finding.actions) return finding.actions;
  const { code, rule } = finding;
  if (code === "folder.notWritable" && rule === "executableNotWritable") return ["retry", "copyDetails"];
  if (code === "state.newerLauncher" && rule === "newerReceipt") return ["openReleases"];
  if (code === "launcher.older" && rule === "recoverUpdate") return ["openReleases", "chooseFolder", "copyDetails"];
  if (["space.insufficient", "space.ranOut"].includes(code)) return ["chooseFolder", "retry"];
  if (["folder.links", "folder.notDirectory", "folder.notWritable", "folder.ignoresCase", "folder.noexec",
    "folder.insideInstallation", "path.tooLong"].includes(code)) return ["chooseFolder", "useDefaultFolder"];
  if (code === "folder.alphaInstall") return ["useDefaultFolder", "chooseFolder"];
  if (code === "folder.collision") return ["useSuggestedFolder", "useDefaultFolder", "chooseFolder"];
  if (["game.missing", "install.receiptInvalid", "install.otherPlatform", "journal.unreadable"].includes(code)) return ["chooseFolder", "copyDetails"];
  if (["payload.damaged", "release.incomplete", "release.signatureInvalid", "download.corrupt"].includes(code)) return ["retry", "openReleases", "copyDetails"];
  if (["io.failed", "recover.failed"].includes(code)) return ["retry", "copyDetails"];
  if (code === "state.newerLauncher") return ["play", "openInstalledLauncher", "openReleases"];
  if (code === "launcher.older") return ["openInstalledLauncher", "play"];
  if (code === "internal") return ["copyDetails"];
  return [];
}

/** Owns pending choices across redraws; leaving or a newer choice invalidates replies. */
export function createController({ bridge = ipc, checking = Boolean(window.__GDL_CHECK__ || window.__GDL_PREVIEW__),
  navigate = router.go, announce = router.announce, alert: announceRefusal = router.alert } = {}) {
  let active = true;
  let mounted = false;
  let unsubscribe = null;
  let sourceRead = 0;
  let folderRead = 0;
  let planRead = 0;
  let timer = null;
  let cancelDelay = null;
  let retry = null;
  let starting = false;
  let pickingSource = null;
  let pickingFolder = null;
  const patch = change => { if (active) store.set({ install: { ...store.state.install, ...change } }); };
  const announceError = error => {
    const args = typedArguments(error, store.state.session?.launcher.platform);
    // One live update carries both sentences, avoiding two competing alert tasks.
    const line = el("span", {}, [say(el("span"), errorKey(error, "title"), args), " ",
      say(el("span"), errorKey(error, "body"), args)]);
    announceRefusal(null, {}, line.textContent);
  };
  function failed(error, again) {
    retry = again;
    patch({ error, plan: null, planning: false });
    announceError(error);
  }
  async function plan() {
    const input = store.state.install;
    if (!active || busy(input) || input.error || input.source?.verdict !== "supported"
        || !input.status || input.status.blockers.length || input.status.path !== input.folder) return;
    const request = ++planRead;
    retry = null;
    const source = input.source.path;
    const destination = input.folder;
    patch({ planning: true, plan: null });
    try {
      const view = await bridge.call("plan_install", { source, folder: destination });
      if (!active || request !== planRead) return;
      patch({ plan: view, planning: false });
      if (view?.blockers.length) announceError(view.blockers[0]);
    } catch (error) { if (active && request === planRead) failed(error, plan); }
  }
  async function readSource(path, picker = false) {
    if (!active || starting || store.state.install.starting) return;
    if (picker && (pickingSource !== null || pickingFolder !== null)) return;
    retry = null;
    const request = ++sourceRead;
    if (picker) pickingSource = request;
    ++planRead;
    patch({ sourceReading: true, planning: false, error: null });
    try {
      const source = picker ? await bridge.call("pick_source", { slot: "gamecube" })
        : await bridge.call("source_identify", { path, slot: "gamecube" });
      if (picker && pickingSource === request) pickingSource = null;
      if (!active || request !== sourceRead) return;
      patch({ sourceReading: false, ...(source ? { source, plan: null } : {}) });
      if (source?.verdict === "supported") announce("page.w2.live.recognised",
        { title: A.text(source.title ?? say(el("span"), "page.w2.disc.untitled").textContent) });
      else if (source?.problem) announceError(source.problem);
      if (source || !store.state.install.plan) await plan();
    } catch (error) {
      if (active && request === sourceRead) { patch({ sourceReading: false }); failed(error, () => readSource(path, picker)); }
    } finally { if (picker && pickingSource === request) pickingSource = null; }
  }
  function stopDelay() {
    clearTimeout(timer);
    cancelDelay?.();
    cancelDelay = null;
  }
  async function readFolder(kind, path) {
    if (!active || starting || store.state.install.starting) return;
    if (kind === "pick" && (pickingSource !== null || pickingFolder !== null)) return;
    retry = null;
    const request = ++folderRead;
    if (kind === "pick") pickingFolder = request;
    ++planRead;
    stopDelay();
    patch({ folderReading: true, planning: false, error: null,
      ...(kind === "inspect" ? { folder: path, status: null, plan: null } : {}) });
    try {
      let status;
      if (kind === "pick") status = await bridge.call("pick_folder");
      else {
        if (kind === "default") path = (await bridge.call("install_default"))?.path;
        if (kind === "suggested") {
          const parent = await bridge.call("install_inspect", { path });
          if (!active || request !== folderRead) return;
          // Only the native inspection can grant the fixed child of this destination.
          path = parent?.suggested;
          if (!path) { patch({ status: parent, plan: null }); }
        }
        if (!active || request !== folderRead) return;
        if (path) {
          await new Promise(resolve => { cancelDelay = resolve; timer = setTimeout(resolve, INSPECT_DELAY); });
          if (!active || request !== folderRead) return;
          cancelDelay = null;
          status = await bridge.call("install_inspect", { path });
        }
      }
      if (kind === "pick" && pickingFolder === request) pickingFolder = null;
      if (!active || request !== folderRead) return;
      patch({ folderReading: false, ...(status ? { folder: status.path, status, plan: null } : {}) });
      if (status?.blockers.length) announceError(status.blockers[0]);
      if (status || !store.state.install.plan) await plan();
    } catch (error) {
      if (active && request === folderRead) { patch({ folderReading: false }); failed(error, () => readFolder(kind, path)); }
    } finally { if (kind === "pick" && pickingFolder === request) pickingFolder = null; }
  }
  const controller = {
    mount(params = {}) {
      if (mounted || !active) return;
      mounted = true;
      if (checking) return;
      const { action = null, error = null } = params;
      patch({ sourceReading: false, folderReading: false, planning: false });
      const consume = () => { if (active && !starting) takePaths(controller.source); };
      unsubscribe = store.subscribe(consume);
      consume();
      const input = store.state.install;
      // A job's plan is consumed; returning actions use the same guarded reads as these controls.
      const continued = {
        retry: async () => {
          const sourceRequest = sourceRead;
          const folderRequest = folderRead + 1;
          await controller.inspect(input.folder);
          // A changed choice needs its own Install, even if its newer plan became ready first.
          if (active && sourceRead === sourceRequest && folderRead === folderRequest) await controller.start();
        },
        chooseSource: controller.chooseSource, chooseFolder: controller.chooseFolder,
        useDefaultFolder: controller.useDefault, useSuggestedFolder: controller.useSuggested,
        useInOtherSlot: () => controller.otherSlot(error),
      };
      if (Object.hasOwn(continued, action) && input.handledIntent !== params) {
        // History keeps this params object; returning from About must not repeat its choice.
        patch({ handledIntent: params });
        void continued[action]();
        return;
      }
      if (!input.status) void (input.folder ? controller.inspect(input.folder) : controller.useDefault());
      else if (!input.plan) void plan();
    },
    dispose() {
      active = false;
      unsubscribe?.();
      stopDelay();
    },
    source: path => readSource(path),
    chooseSource: () => readSource(null, true),
    inspect: path => readFolder("inspect", path),
    chooseFolder: () => readFolder("pick"),
    useDefault: () => readFolder("default"),
    useSuggested: () => readFolder("suggested", store.state.install.folder),
    retry: () => { patch({ error: null }); return retry ? retry() : controller.inspect(store.state.install.folder); },
    otherSlot(error = null) {
      const source = store.state.install.source;
      const problem = error ?? source?.problem;
      const slot = problem?.args?.found;
      if (!active || busy(store.state.install) || !source || !store.state.session?.expansionsShown || problem?.code !== "source.wrongSlot"
          || !["n64", "dreamcast"].includes(slot)) return;
      store.set({ expansion: { ...store.state.expansion, expansion: slot, source: null, plan: null } });
      navigate("w7", { slot, path: source.path });
    },
    async start() {
      const input = store.state.install;
      if (!active || starting || busy(input) || blocked(input) || !input.plan?.ready
          || input.source?.verdict !== "supported") return;
      starting = true;
      patch({ starting: true });
      const queued = [];
      let jobId = null;
      const events = bridge.channel(event => {
        if (jobId) store.jobEvent(event, jobId);
        else queued.push(event);
      });
      try {
        const started = await bridge.call("job_start", { planId: input.plan.planId, events });
        if (!started) {
          starting = false;
          store.set({ install: { ...store.state.install, starting: false } });
          return;
        }
        jobId = started.jobId;
        store.set({ job: { jobId, kind: "install", from: "w2", folder: input.folder, scope: null, phases: input.plan.phases,
          phase: null, progress: null, hold: null, notices: [], finished: null, closing: false } });
        for (const event of queued) store.jobEvent(event, jobId);
        store.set({ install: { ...store.state.install, starting: false } });
        // Accepted work owns its channel even if the player opened another page meanwhile.
        navigate("w3");
      } catch (error) {
        starting = false;
        store.set({ install: { ...store.state.install, starting: false } });
        if (active) { patch({ starting: false }); failed(error, plan); }
      }
    },
    async action(action, error, container) {
      const own = { chooseFolder: controller.chooseFolder, useDefaultFolder: controller.useDefault,
        useSuggestedFolder: controller.useSuggested, chooseSource: controller.chooseSource, retry: controller.retry };
      try {
        if (own[action]) await own[action]();
        else await store.act(action, { error: { changes: null, detail: null, ...error, actions: destinationActions(error) }, bridge,
          folder: store.state.install.folder, container, isCurrent: () => active });
      } catch (failure) { if (active) failed(failure, () => controller.action(action, error, container)); }
    },
  };
  return controller;
}

/** Install redraws only for its choices, disclosures and expansion permission. */
export function reads(state) {
  return [state.install, state.session?.expansionsShown, state.ui.detailsOpen, state.ui.dialog, state.confirm];
}

function space(install, platform) {
  const view = findings(install);
  const root = el("span", { class: "gdl-space" });
  if (install.plan) root.append(say(el("span", { class: "gdl-need" }), "page.w2.space.needs",
    { needed: A.bytes(install.plan.neededBytes, platform) }), el("span", { class: "gdl-sep" }, " · "));
  root.append(say(el("span", { class: "gdl-free" }), view?.availableBytes == null ? "page.w2.space.unknown"
    : view.volume == null ? "page.w2.space.freeHere" : "page.w2.space.free",
  { free: A.bytes(view?.availableBytes ?? 0, platform), volume: A.path(view?.volume ?? "") }));
  return root;
}

function waits(install) {
  if (!install.source) return "page.w2.waits.disc";
  if (install.source.verdict === "refused") return "page.w2.waits.discRefused";
  const blockers = findings(install)?.blockers ?? [];
  if (blockers.some(block => block.code === "folder.notWritable")) return "page.w2.waits.folder";
  if (blockers.some(block => block.code !== "space.insufficient") || install.error) return "page.w2.waits.folderOther";
  if (blockers.length) return "page.w2.waits.space";
  return "page.w2.waits.checking";
}

function sourceTitle(source, tag = "span") {
  const title = el(tag, { class: "gdl-disc-title gdl-ink" });
  return source?.title == null ? say(title, "page.w2.disc.untitled") : setText(title, source.title);
}

/** Renders native findings as choices, keeping installation disabled until its plan is ready. */
export function render({ install, session, ui, confirm, params = {}, bridge = ipc,
  navigate = router.go, checking = Boolean(window.__GDL_CHECK__ || window.__GDL_PREVIEW__) }) {
  if (owner && (ownerBridge !== bridge || ownerChecking !== checking || ownerNavigate !== navigate)) { owner.dispose(); owner = null; }
  owner ??= createController({ bridge, checking, navigate });
  ownerBridge = bridge;
  ownerChecking = checking;
  ownerNavigate = navigate;
  const controller = owner;
  const platform = session?.launcher.platform;
  const view = findings(install);
  const blockers = install.error ? [install.error] : view?.blockers ?? [];
  const warnings = view?.warnings ?? [];
  const source = install.source;
  const refused = Boolean(blockers.length || source?.verdict === "refused");
  const ready = Boolean(install.plan?.ready && source?.verdict === "supported" && !busy(install) && !refused);
  const body = el("section", { class: `gdl-w2${refused ? " gdl-w2-refused" : ""}${ui.detailsOpen ? " gdl-w2-details-open" : ""}` });
  const title = word("page.w2.title", { tag: "h1", id: "w2-title", className: "gdl-title", size: 42 });
  const titleRow = el("div", { class: "gdl-w2-title-row" }, [title,
    el("div", { class: "gdl-w2-intro gdl-sr-responsive" },
      say(el("p", { id: "w2-intro", class: "gdl-ink gdl-step-text gdl-floor" }), "page.w2.intro"))]);
  if (blockers.length) {
    const first = blockers[0];
    const row = el("div", { id: "w2-refused", class: "gdl-w2-refusal gdl-floor" },
      el("p", { class: "gdl-ink gdl-step-text" }, [runIn("page.w2.refusal", { className: "gdl-refusal" }), " ",
        say(el("span"), errorKey(first, "title"), typedArguments(first, platform))]));
    const action = destinationActions(first)[0];
    if (action) row.append(item(`action.${action}`, { selected: true, focus: `w2-${action}`,
      onActivate: () => controller.action(action, first, body) }));
    for (const block of blockers.slice(1)) row.append(say(el("p", { class: "gdl-ink gdl-small gdl-other-blocker" }),
      errorKey(block, "title"), typedArguments(block, platform)));
    titleRow.append(row);
  }
  body.append(titleRow);
  let which = null;
  const said = el("div", { id: "w2-said", class: "gdl-w2-said" });
  if (ui.detailsOpen) {
    const details = el("div", { class: "gdl-w2-details gdl-floor" });
    if (source) {
      details.append(sourceTitle(source, "h2"));
      const rows = [];
      if ([source.console, source.region, source.serial, source.revision].every(value => value != null)) {
        rows.push({ label: "page.w2.details.disc", key: "page.w2.details.discValue", args: {
          console: A.value("console", source.console), region: A.value("region", source.region),
          serial: A.text(source.serial), revision: A.text(source.revision),
        } });
      }
      rows.push({ label: "page.w2.details.file", value: pathSpan(source.path) });
      if (source.sizeBytes != null) rows.push({ label: "page.w2.details.size", key: "page.w2.details.sizeValue",
        args: { size: A.bytes(source.sizeBytes, platform), container: A.value("container", source.container) } });
      if (refused) rows.push({ label: "page.w2.details.space", value: space(install, platform) });
      details.append(facts(rows));
    } else if (refused) details.append(facts([{ label: "page.w2.details.space", value: space(install, platform) }]));
    details.append(say(el("p", { class: "gdl-ink gdl-small" }), "page.w2.details.read"));
    for (const warning of warnings) details.append(noticeDetails(warning));
    for (const [index, error] of [...blockers, ...(source?.problem ? [source.problem] : [])].entries()) {
      details.append(say(el("p", { class: "gdl-ink gdl-small" }), errorKey(error, "body"), typedArguments(error, platform)),
        tech(`${error.code} (${error.rule})${error.detail ? `\n${error.detail}` : ""}`, "common.technicalDetails",
          { focus: `w2-error-${index}-technical` }));
    }
    said.append(details);
  } else {
    const disc = el("div", { class: "gdl-disc gdl-floor" });
    if (install.dragging) disc.append(dragLine("page.w2.disc.dragOver"));
    else {
      if (install.sourceReading || source?.verdict === "unchecked") disc.append(say(el("p", { class: "gdl-ink gdl-step-text" }), "page.w2.disc.reading"));
      else if (source?.verdict === "supported") disc.append(el("p", { class: "gdl-disc-line" }, [sourceTitle(source), " ",
        el("span", { class: "gdl-recognised gdl-ink gdl-small" }, [mark("tick"), " ", say(el("span"), "common.recognised")])]));
      else if (source?.problem) {
        disc.append(el("p", { id: "w2-source-refused", class: "gdl-ink gdl-step-text" }, [runIn("page.w2.discRefusal"), " ",
          say(el("span"), errorKey(source.problem, "title"), typedArguments(source.problem, platform)), " ",
          say(el("span"), errorKey(source.problem, "body"), typedArguments(source.problem, platform))]));
      } else disc.append(say(el("p", { class: "gdl-ink gdl-step-text" }), "page.w2.disc.empty"));
      const choices = el("div", { class: "gdl-source-choices" }, item(source ? "page.w2.disc.chooseAnother" : "page.w2.disc.choose", {
        className: "gdl-step-item", size: 29, focus: "choose-source", onActivate: controller.chooseSource,
      }));
      if (WHICH_FILES.has(source?.problem?.code)) {
        which = inkLink("common.whichFiles", { className: "gdl-ink gdl-small", focus: "which-files",
          onActivate: () => store.set({ confirm: "which" }) });
        choices.append(which);
      }
      if (session?.expansionsShown && source?.problem?.code === "source.wrongSlot"
          && ["n64", "dreamcast"].includes(source.problem.args.found)) choices.append(item("action.useInOtherSlot", {
        className: "gdl-step-item", size: 29, focus: "use-other-slot", onActivate: () => controller.otherSlot(),
      }));
      disc.append(choices);
    }
    const destination = el("div", { class: "gdl-destination" });
    for (const [index, warning] of warnings.entries()) destination.append(notice(warning, { id: `w2-notice-${index}`, details: false }));
    destination.append(folder(install.folder, { id: "w2-folder", labelKey: "page.w2.folder.label",
      changeKey: "page.w2.folder.change", checkingKey: "page.w2.folder.checking",
      checking: Boolean(install.folderReading || install.planning), onChange: controller.chooseFolder }));
    said.append(steps([{ key: "page.w2.step1", id: "w2-step1", body: disc },
      { key: "page.w2.step2", id: "w2-step2", body: destination }], source?.verdict === "supported" ? 1 : 0));
  }
  body.append(said);
  const details = item("common.details", { className: "gdl-details", focus: "details", expanded: ui.detailsOpen,
    controls: said.id, onActivate: () => store.set({ ui: { ...store.state.ui, detailsOpen: !store.state.ui.detailsOpen } }) });
  const spaceLine = el("p", { id: "w2-space", class: "gdl-w2-space gdl-ink gdl-small" });
  if (refused) say(spaceLine, waits(install));
  else {
    spaceLine.append(space(install, platform));
    if (!ready) spaceLine.append(" ", say(el("span", { class: "gdl-sr" }), waits(install)));
  }
  const installButton = item("page.w2.install", { className: "gdl-w2-install", selected: !refused,
    focus: "install", size: 38, waiting: !ready,
    describedBy: `${blockers.length ? "w2-refused " : ""}w2-space`, onActivate: controller.start });
  const acts = stack([details, spaceLine, installButton], { className: "gdl-w2-acts" });
  let modal = null;
  return { id: "w2", name: "page.w2.name", head: "back", back: () => router.go("w1"),
    sheet: sheetFor("w2", { install, ui }), body, acts, focus: title,
    leave() { controller.dispose(); if (owner === controller) owner = null; },
    mount() {
      controller.mount(params);
      if (confirm === "which" || ui.dialog === "which") {
        const lines = ["dialog.which.gamecube"];
        if (session.expansionsShown) lines.push("dialog.which.n64", "dialog.which.dreamcast");
        lines.push("dialog.which.never", "dialog.which.read");
        modal = dialog({ id: "which-files-dialog", title: "dialog.which.title", body: lines, safe: "common.close",
          onSafe: () => store.set({ confirm: null, ui: { ...store.state.ui, dialog: null } }) });
        body.closest(".gdl").append(modal);
        showDialog(modal, which ?? details);
      }
      return () => { if (modal?.open) modal.close(); modal?.remove(); };
    },
  };
}
