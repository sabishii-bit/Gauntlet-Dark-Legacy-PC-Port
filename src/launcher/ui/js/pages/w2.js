/** Chooses inputs for a native install plan without judging or changing their files. */

import { A, el, say, setText } from "../dom.js";
import * as ipc from "../ipc.js";
import * as store from "../store.js";
import * as router from "../router.js";
import { sheetFor } from "../art.js";
import { word } from "../components/word.js";
import { item } from "../components/item.js";
import { stack } from "../components/stack.js";
import { steps } from "../components/steps.js";
import { folder } from "../components/folder.js";
import { dragLine, takePaths } from "../components/drop.js";
import { mark } from "../components/marks.js";
import { runIn, notice } from "../components/notice.js";
import { typedArguments } from "../components/error.js";
import { toggle } from "../components/toggle.js";

/** The design size of a line's name and controls, which stand smaller now that there are more lines. */
const STEP_SIZE = 25;
/** Rapid destination changes share one read, before any plan is requested. */
const INSPECT_DELAY = 400;
let owner = null;
let ownerBridge = null;
let ownerChecking = null;
let ownerNavigate = null;

const errorKey = (error, part) => [`error.${error.code}.${error.rule}.${part}`, `error.${error.code}.${part}`];
const findings = install => install.plan ?? install.status;
const blocked = install => Boolean(install.error || findings(install)?.blockers?.length);
const busy = install => Boolean(install.modReading || install.sourceReading || install.folderReading || install.planning || install.starting);
/** The expansions Install can add after the game, each from its own dump, in the order it adds them. */
export const DUMP_SLOTS = Object.freeze(["n64", "dreamcast"]);
const DUMP_NAMES = Object.freeze({ n64: "page.w2.step.n64", dreamcast: "page.w2.step.dreamcast" });
const dumpsReading = install => DUMP_SLOTS.some(slot => install.dumpReading?.[slot]);
function problem(error) {
  return error?.code ? error : { code: "internal", rule: "refused", args: {}, actions: [], detail: String(error) };
}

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
  if (code === "folder.otherInstaller") return ["useDefaultFolder", "chooseFolder"];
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
  let pickingDump = null;
  const dumpRead = { n64: 0, dreamcast: 0 };
  const shown = () => Boolean(store.state.session?.expansionsShown);
  const picking = () => store.state.install.modReading || pickingSource !== null || pickingFolder !== null || pickingDump !== null;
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
  /** Reads one expansion's dump into its line; a refusal stays on that line and stops nothing else. */
  async function readDump(slot, path, picker = false, moved = false) {
    if (!active || starting || store.state.install.starting || !shown() || !DUMP_SLOTS.includes(slot)) return;
    if (picker && picking()) return;
    const request = ++dumpRead[slot];
    if (picker) pickingDump = request;
    const read = on => patch({ dumpReading: { ...store.state.install.dumpReading, [slot]: on } });
    const keep = dump => patch({ dumpReading: { ...store.state.install.dumpReading, [slot]: false },
      dumps: { ...store.state.install.dumps, [slot]: dump } });
    read(true);
    try {
      const dump = picker ? await bridge.call("pick_source", { slot }) : await bridge.call("source_identify", { path, slot });
      if (!active || request !== dumpRead[slot]) return;
      const found = dump?.problem?.code === "source.wrongSlot" ? dump.problem.args.found : null;
      if (found && found !== slot && !moved && (found === "gamecube" || DUMP_SLOTS.includes(found))) {
        read(false);
        if (found === "gamecube") await readSource(dump.path, false, true);
        else await readDump(found, dump.path, false, true);
        return;
      }
      if (!dump) { read(false); return; }
      keep(dump);
      if (dump.verdict === "supported") announce("page.w2.live.recognised",
        { title: A.text(dump.title ?? say(el("span"), DUMP_NAMES[slot]).textContent) });
      else if (dump.problem) announceError(dump.problem);
    } catch (error) {
      if (!active || request !== dumpRead[slot]) return;
      const refusal = problem(error);
      keep({ path: path ?? "", slot, verdict: "refused", title: null, problem: refusal, files: [] });
      announceError(refusal);
    } finally { if (picker && pickingDump === request) pickingDump = null; }
  }
  async function readSource(path, picker = false, moved = false) {
    if (!active || starting || store.state.install.starting) return;
    if (picker && picking()) return;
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
      const found = source?.problem?.code === "source.wrongSlot" ? source.problem.args.found : null;
      if (shown() && DUMP_SLOTS.includes(found) && !moved) {
        // An expansion's dump goes to its own line and leaves the disc image as it was.
        patch({ sourceReading: false });
        await readDump(found, source.path, false, true);
        if (!store.state.install.plan) await plan();
        return;
      }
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
    if (kind === "pick" && picking()) return;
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
      patch({ sourceReading: false, folderReading: false, modReading: false, planning: false });
      const consume = () => { if (active && !starting) takePaths(controller.dropped, { all: true }); };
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
    /** Reads every dropped file in turn: each finds its own line, the disc image's or an expansion's. */
    async dropped(paths) {
      for (const path of paths) {
        if (!active) return;
        await readSource(path);
      }
    },
    chooseSource: () => readSource(null, true),
    dump: (slot, path) => readDump(slot, path),
    chooseDump: slot => readDump(slot, null, true),
    clearDump(slot) {
      if (!active || starting || store.state.install.starting || !DUMP_SLOTS.includes(slot)) return;
      dumpRead[slot] += 1;
      patch({ dumpReading: { ...store.state.install.dumpReading, [slot]: false },
        dumps: { ...store.state.install.dumps, [slot]: null } });
    },
    automatic(on) { if (active && !starting && !store.state.install.starting) patch({ automatic: Boolean(on) }); },
    inspect: path => readFolder("inspect", path),
    chooseFolder: () => readFolder("pick"),
    async chooseMods() {
      if (!active || starting || picking() || checking) return;
      if (retry === controller.chooseMods) {
        retry = null;
        patch({ error: null });
      }
      patch({ modReading: true });
      try {
        const path = await bridge.call("pick_mod_folder");
        if (active && path) patch({ modFolder: path });
      } catch (error) {
        if (active) failed(error, controller.chooseMods);
      } finally { patch({ modReading: false }); }
      if (active && !store.state.install.plan) await plan();
    },
    useDefault: () => readFolder("default"),
    useSuggested: () => readFolder("suggested", store.state.install.folder),
    retry: () => { patch({ error: null }); return retry ? retry() : controller.inspect(store.state.install.folder); },
    /** Moves a disc image's line's expansion dump to that expansion's own line. */
    otherSlot(error = null) {
      const source = store.state.install.source;
      const refusal = error ?? source?.problem;
      const slot = refusal?.args?.found;
      if (!active || busy(store.state.install) || !source || !shown() || refusal?.code !== "source.wrongSlot"
          || !DUMP_SLOTS.includes(slot)) return;
      patch({ source: null, plan: null });
      return readDump(slot, source.path, false, true);
    },
    async start() {
      const input = store.state.install;
      if (!active || starting || busy(input) || dumpsReading(input) || blocked(input) || !input.plan?.ready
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
        // Apply the library and update preferences once the game is installed, then each dump.
        const queue = shown() ? DUMP_SLOTS.filter(slot => input.dumps?.[slot]?.verdict === "supported")
          .map(slot => ({ slot, path: input.dumps[slot].path })) : [];
        const off = store.state.session?.launcher.automaticUpdates && input.automatic === false;
        store.set({ job: { jobId, kind: "install", from: "w2", folder: input.folder, scope: null, phases: input.plan.phases,
          phase: null, progress: null, hold: null, notices: [], finished: null, closing: false },
        install: { ...store.state.install, follow: { jobId, folder: input.folder, modFolder: input.modFolder ?? null, automatic: off ? false : null,
          queue, failures: {}, result: null, reading: null } } });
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
  return [state.install, state.session?.expansionsShown, state.session?.launcher.automaticUpdates];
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

/** Whether another folder is among what a refusal offers: only then does a folder answer it. */
const folderAnswers = error => destinationActions(error).some(action => ["chooseFolder", "useDefaultFolder"].includes(action));

function waits(install) {
  if (dumpsReading(install)) return "page.w2.waits.dump";
  if (!install.source) return "page.w2.waits.disc";
  if (install.source.verdict === "refused") return "page.w2.waits.discRefused";
  const blockers = install.error ? [install.error] : findings(install)?.blockers ?? [];
  if (blockers.some(block => block.code === "folder.notWritable")) return "page.w2.waits.folder";
  if (blockers.some(block => block.code !== "space.insufficient")) {
    return blockers.some(folderAnswers) ? "page.w2.waits.folderOther" : "page.w2.refusal";
  }
  if (blockers.length) return "page.w2.waits.space";
  return "page.w2.waits.checking";
}

function sourceTitle(source, untitled = "page.w2.disc.untitled") {
  const title = el("span", { class: "gdl-disc-title gdl-ink" });
  return source?.title == null ? say(title, untitled) : setText(title, source.title);
}

/** Renders native findings as choices, keeping installation disabled until its plan is ready. */
export function render({ install, session, params = {}, bridge = ipc,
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
  const ready = Boolean(install.plan?.ready && source?.verdict === "supported" && !busy(install)
    && !dumpsReading(install) && !refused);
  const expansions = Boolean(session?.expansionsShown);
  const body = el("section", { class: `gdl-w2${refused ? " gdl-w2-refused" : ""}` });
  const title = word("page.w2.title", { tag: "h1", id: "w2-title", className: "gdl-title", size: 42 });
  const titleRow = el("div", { class: "gdl-w2-title-row" }, [title]);
  if (blockers.length) {
    const first = blockers[0];
    const row = el("div", { id: "w2-refused", class: "gdl-w2-refusal gdl-floor" },
      el("p", { class: "gdl-ink gdl-step-text" }, [runIn("page.w2.refusal", { className: "gdl-refusal" }), " ",
        say(el("span"), errorKey(first, "title"), typedArguments(first, platform)), " ",
        say(el("span"), errorKey(first, "body"), typedArguments(first, platform))]));
    // The first continuation it offers, and its technical reason to copy when it carries one.
    const offered = destinationActions(first);
    const actions = [offered[0], first.detail && offered[0] !== "copyDetails" ? "copyDetails" : null].filter(Boolean);
    for (const [index, action] of actions.entries()) row.append(item(`action.${action}`, { selected: index === 0,
      className: index ? "gdl-step-item" : "", focus: `w2-${action}`, onActivate: () => controller.action(action, first, body) }));
    for (const block of blockers.slice(1)) row.append(say(el("p", { class: "gdl-ink gdl-small gdl-other-blocker" }),
      errorKey(block, "title"), typedArguments(block, platform)));
    titleRow.append(row);
  }
  body.append(titleRow);
  const said = el("div", { id: "w2-said", class: "gdl-w2-said" });
  const disc = el("div", { class: "gdl-disc gdl-floor" });
  if (install.dragging) disc.append(dragLine("page.w2.disc.dragOver"));
  else {
    if (install.sourceReading || source?.verdict === "unchecked") disc.append(say(el("p", { class: "gdl-ink gdl-step-text" }), "page.w2.disc.reading"));
    else if (source?.verdict === "supported") disc.append(el("p", { class: "gdl-disc-line" }, [sourceTitle(source), " ",
      el("span", { class: "gdl-recognised gdl-ink gdl-small" }, [mark("tick"), " ", say(el("span"), "common.recognised")])]));
    else if (source?.problem) {
      disc.append(el("p", { id: "w2-source-refused", class: "gdl-ink gdl-step-text" }, [
        say(el("span"), errorKey(source.problem, "title"), typedArguments(source.problem, platform)), " ",
        say(el("span"), errorKey(source.problem, "body"), typedArguments(source.problem, platform))]));
    } else disc.append(say(el("p", { class: "gdl-ink gdl-step-text" }), "page.w2.disc.empty"));
    const choices = el("div", { class: "gdl-source-choices" }, item(source ? "page.w2.disc.chooseAnother" : "page.w2.disc.choose", {
      className: "gdl-step-item", size: STEP_SIZE, focus: "choose-source", onActivate: controller.chooseSource,
    }));
    if (expansions && source?.problem?.code === "source.wrongSlot"
        && DUMP_SLOTS.includes(source.problem.args.found)) choices.append(item("action.useInOtherSlot", {
      className: "gdl-step-item", size: STEP_SIZE, focus: "use-other-slot", onActivate: () => controller.otherSlot(),
    }));
    disc.append(choices);
  }
  /** One expansion's line: what its dump is, or that it is optional, and the controls that change it. */
  const dumpLine = slot => {
    const dump = install.dumps?.[slot] ?? null;
    const line = el("div", { class: "gdl-disc gdl-dump gdl-floor" });
    if (install.dumpReading?.[slot] || dump?.verdict === "unchecked") line.append(say(el("p", { class: "gdl-ink gdl-step-text" }), "page.w7.reading"));
    else if (dump?.verdict === "supported") line.append(el("p", { class: "gdl-disc-line" }, [sourceTitle(dump, DUMP_NAMES[slot]), " ",
      el("span", { class: "gdl-recognised gdl-ink gdl-small" }, [mark("tick"), " ", say(el("span"), "common.recognised")])]));
    else if (dump?.problem) line.append(el("p", { id: `w2-${slot}-refused`, class: "gdl-ink gdl-step-text" }, [
      say(el("span"), errorKey(dump.problem, "title"), typedArguments(dump.problem, platform)), " ",
      say(el("span"), "page.w2.dump.skipped")]));
    else line.append(say(el("p", { class: "gdl-ink gdl-step-text" }), "page.w2.dump.empty"));
    const choices = el("div", { class: "gdl-source-choices" }, item(dump ? "page.w2.disc.chooseAnother" : "page.w2.disc.choose", {
      className: "gdl-step-item", size: STEP_SIZE, focus: `choose-${slot}`, onActivate: () => controller.chooseDump(slot),
    }));
    if (dump) choices.append(item("page.w2.dump.clear", { className: "gdl-step-item", size: STEP_SIZE,
      focus: `clear-${slot}`, onActivate: () => controller.clearDump(slot) }));
    line.append(choices);
    return line;
  };
  const destination = el("div", { class: "gdl-destination" });
  destination.append(folder(install.folder, { id: "w2-folder", labelledBy: "w2-step2",
    changeKey: "page.w2.folder.change", checkingKey: "page.w2.folder.checking",
    checking: Boolean(install.folderReading || install.planning), size: STEP_SIZE, onChange: controller.chooseFolder }));
  for (const [index, warning] of warnings.entries()) destination.append(notice(warning, { id: `w2-notice-${index}`,
    details: false, factsKey: `notice.${warning.rule}.body` }));
  const lines = [{ key: "page.w2.step1", id: "w2-step1", body: disc }];
  if (expansions) for (const slot of DUMP_SLOTS) lines.push({ key: DUMP_NAMES[slot], id: `w2-step-${slot}`, body: dumpLine(slot) });
  lines.push({ key: "page.w2.step2", id: "w2-step2", body: destination });
  const mods = el("div", { class: "gdl-destination" });
  mods.append(folder(install.modFolder ?? install.folder, { id: "w2-mod-folder", labelledBy: "w2-mod-label",
    changeKey: "page.w2.folder.change", checkingKey: "page.w2.folder.checking",
    checking: Boolean(install.modReading), size: STEP_SIZE, onChange: controller.chooseMods }));
  lines.push({ key: "page.w2.modFolder", id: "w2-mod-label", body: mods });
  said.append(steps(lines, source?.verdict === "supported" ? lines.length - 1 : 0, STEP_SIZE));
  // The choice is kept with the installation once it stands; until then it is this page's alone.
  if (session?.launcher.automaticUpdates) said.append(toggle("page.w5.automatic", { checked: install.automatic !== false,
    focus: "w2-automatic", onChange: on => controller.automatic(on) }));
  body.append(said);
  const spaceLine = el("p", { id: "w2-space", class: "gdl-w2-space gdl-ink gdl-small" });
  if (refused) say(spaceLine, waits(install));
  else {
    spaceLine.append(space(install, platform));
    if (!ready) spaceLine.append(" ", say(el("span", { class: "gdl-sr" }), waits(install)));
  }
  const installButton = item("page.w2.install", { className: "gdl-w2-install", selected: !refused,
    focus: "install", size: 38, waiting: !ready,
    describedBy: `${blockers.length ? "w2-refused " : ""}w2-space`, onActivate: controller.start });
  const acts = stack([spaceLine, installButton], { className: "gdl-w2-acts" });
  return { id: "w2", name: "page.w2.name", head: "back", back: () => router.go("w1"),
    sheet: sheetFor("w2", { install }), body, acts, focus: title,
    leave() { controller.dispose(); if (owner === controller) owner = null; },
    mount() { controller.mount(params); },
  };
}
