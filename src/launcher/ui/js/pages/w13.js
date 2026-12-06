/** Keeps interrupted work and its report together until the player continues. */

import * as ipc from "../ipc.js";
import * as store from "../store.js";
import * as router from "../router.js";
import { A, el, say } from "../dom.js";
import { SHEET } from "../art.js";
import { word } from "../components/word.js";
import { item } from "../components/item.js";
import { stack } from "../components/stack.js";
import { tech } from "../components/tech.js";
import { errorBlock, typedArguments } from "../components/error.js";
import { notice, runIn } from "../components/notice.js";
import { phases, updatePhases } from "../components/phases.js";
import { progress, updateProgress } from "../components/progress.js";
import { dialog, showDialog } from "../components/dialog.js";

let owner = null;
let ownerBridge = null;
let ownerChecking = null;
let mounted = null;
let terminalFocus = null;

function jobFor(state) {
  const job = state.job;
  const path = job?.finished?.result?.folder ?? job?.folder;
  return job?.kind === "recover" && (path == null || path === state.folder?.path) ? job : null;
}
function stoppable(job) { return Boolean(job && !job.finished && (job.hold || job.phase?.cancellable)); }
function line(key, args = {}, small = false) {
  return say(el("p", { class: `gdl-ink ${small ? "gdl-small" : "gdl-body"} gdl-floor` }), key, args);
}

/** A channel outlives the page, while its reads and navigation belong to this visit. */
export function createController({ bridge = ipc, navigate = router.go, announce = router.announce,
  checking = Boolean(window.__GDL_CHECK__ || window.__GDL_PREVIEW__) } = {}) {
  let active = true;
  let begun = false;
  let path = store.state.folder?.path;
  let jobId = jobFor(store.state)?.jobId ?? null;
  let cancelling = null;
  let seenPhase = null;
  let seenHold = null;
  let seenFinish = null;
  let retry = null;
  // A chosen folder without an installation is answered here, never handed to another page.
  let view = { pending: false, error: null, located: null };
  const disclosures = new Map();
  const current = () => active && store.state.folder?.path === path
    && (jobId === null || store.state.job?.jobId === jobId);
  const change = patch => {
    if (!current()) return;
    view = { ...view, ...patch };
    store.set({});
  };
  const fail = (error, again) => { retry = again; change({ error }); };
  async function perform(work, again) {
    if (!current() || view.pending) return;
    change({ pending: true });
    try { await work(); }
    catch (error) { if (current()) fail(error, again); }
    finally { change({ pending: false }); }
  }
  const controller = {
    current, snapshot: () => view,
    details: key => disclosures.get(key) ?? false,
    remember(key, open) { disclosures.set(key, open); },
    dispose() { active = false; },
    async recover() {
      if (!current() || view.pending || store.state.job?.finished?.result?.handOver
          || (store.state.job && !store.state.job.finished)) return;
      await perform(async () => {
        change({ error: null });
        const plan = await bridge.call("plan_recover", { folder: path });
        if (!current() || !plan) return;
        const queued = [];
        let accepted = null;
        const events = bridge.channel(event => {
          if (accepted) store.jobEvent(event, accepted);
          else queued.push(event);
        });
        const started = await bridge.call("job_start", { planId: plan.planId, events });
        if (!started) return;
        accepted = started.jobId;
        jobId = accepted;
        store.set({ job: { jobId, kind: "recover", from: "w13", folder: plan.folder, scope: null,
          phases: plan.phases, phase: null, progress: null, hold: null, notices: [], finished: null, closing: false },
        result: null, recovered: null });
        for (const event of queued) store.jobEvent(event, accepted);
        // The accepted channel keeps its result even if About opened during the command.
        if (current()) controller.sync(jobFor(store.state));
      }, () => controller.recover());
    },
    async cancel(expected = jobId) {
      const job = jobFor(store.state);
      if (!current() || expected !== jobId || cancelling === expected || !job || job.finished) return;
      if (!stoppable(job)) { announce("page.w3.cannotStop"); return; }
      cancelling = expected;
      try {
        const reply = await bridge.call("job_cancel", { jobId: expected });
        if (current() && jobId === expected && !store.state.job.finished) {
          if (reply?.accepted === false) announce("page.w3.cannotStop");
          else if (reply?.accepted) change({ error: null });
        }
      } catch (error) {
        if (current() && jobId === expected && !store.state.job.finished) fail(error, () => controller.cancel(expected));
      } finally { if (cancelling === expected) cancelling = null; }
    },
    async continue(update = false) {
      const end = jobFor(store.state)?.finished;
      if (!current() || end?.outcome !== "succeeded" || end.result?.handOver) return;
      const recovered = end?.result?.recovered;
      await perform(async () => {
        const folder = await bridge.call("folder_open", { path, purpose: "installation" });
        if (!current() || !folder) return;
        path = folder.path;
        store.set({ folder, job: null, recovered: null, result: null, updatePlan: null,
          ...(update ? { update: null } : {}) });
        jobId = null;
        if (folder.mode === "install" && recovered?.install.kind === "rolledBack") {
          store.set({ install: { ...store.state.install, folder: folder.path, status: null, plan: null } });
          controller.dispose();
          navigate("w2");
        } else {
          controller.dispose();
          navigate(update && ["launch", "update"].includes(folder.mode) ? "w8"
            : router.route({ start: folder, job: null, hint: null }));
        }
      }, () => controller.continue(update));
    },
    play() {
      if (!store.state.folder?.canPlay || store.state.game?.state === "running"
          || jobFor(store.state)?.finished?.result?.handOver) return Promise.resolve();
      return perform(async () => {
        const game = await bridge.call("game_launch", { folder: path });
        if (current() && game) { store.gameReply(game); change({ error: null }); }
      }, () => controller.play());
    },
    async action(action, error, container) {
      if (!current() || !error.actions?.includes(action)) return;
      if (action === "retry") return error === view.error && retry ? retry() : controller.recover();
      if (action === "stop") return controller.cancel();
      if (action === "play") return controller.play();
      if (action === "copyDetails") {
        // The diagnostic reply needs the connected node that requested it.
        try { return await store.act(action, { error, bridge, folder: path, container, isCurrent: current }); }
        catch (failure) {
          if (current()) fail(failure, () => controller.action(action, error,
            document.querySelector("#gdl-root .gdl-w13-problems")));
        }
        return;
      }
      return perform(async () => {
        if (action === "chooseFolder") {
          const located = await bridge.call("install_locate");
          if (!current() || !located?.chosen) return;
          if (located.found) {
            store.set({ folder: located.found, job: null, recovered: null, result: null });
            controller.dispose();
            navigate(router.route({ start: located.found, job: null, hint: null }));
          } else change({ located });
        } else if (action === "useDefaultFolder" || action === "useSuggestedFolder") {
          const chosen = action === "useSuggestedFolder" ? (await bridge.call("install_inspect", { path }))?.suggested
            : (await bridge.call("install_default"))?.path;
          if (current() && chosen) {
            store.set({ install: { ...store.state.install, folder: chosen, status: null, plan: null } });
            controller.dispose();
            navigate("w2");
          }
        } else if (action === "openReleases") await bridge.call("open_link", { id: "releases" });
        else if (action === "openInstalledLauncher") await bridge.call("open_installed_launcher", { folder: path });
        else if (action === "openLog") await bridge.call("open_location", { kind: "gameLog", folder: path });
        else await store.act(action, { error, bridge, folder: path, container, isCurrent: current });
      }, () => controller.action(action, error, container));
    },
    installThere() {
      const chosen = view.located?.chosen;
      if (!current() || view.pending || !chosen) return;
      store.set({ install: { ...store.state.install, folder: chosen, status: null, plan: null } });
      controller.dispose();
      navigate("w2");
    },
    sync(job) {
      if (!current() || !job) return;
      jobId ??= job.jobId;
      if (job.jobId !== jobId) return;
      if (job.phase && job.phase !== seenPhase) {
        seenPhase = job.phase;
        announce([`phase.recover.${job.phase.id}`, `phase.${job.phase.id}`]);
      }
      const held = job.hold?.resumesWhen ?? null;
      if (held && held !== seenHold) announce(`hold.${held}.title`);
      seenHold = held;
      if (!job.finished || job.finished === seenFinish) return;
      seenFinish = job.finished;
      const end = job.finished;
      change({ error: null });
      if (end.result) store.set({ result: end.result, recovered: end.result.recovered ?? null });
      if (end.result?.handOver) announce("common.handOver");
      else if (end.outcome === "cancelled") announce("page.w13.stopped");
      else if (end.outcome === "succeeded") {
        if (end.result?.recovered?.worthTelling) announce("page.w13.lede");
        else setTimeout(() => {
          if (current() && store.state.job?.finished === end && !checking) void controller.continue();
        }, 0);
      }
    },
    start(params = {}) {
      if (!current() || begun) return;
      begun = true;
      const job = jobFor(store.state);
      if (job) controller.sync(job);
      if (checking) return;
      if (params.action && params.error) {
        // History preserves this choice; returning from About must not repeat it.
        if (store.state.ui.recoveryIntent !== params) {
          store.set({ ui: { ...store.state.ui, recoveryIntent: params } });
          void controller.action(params.action, params.error);
        }
        return;
      }
      if (!job && store.state.folder?.mode === "recover") void controller.recover();
    },
  };
  return controller;
}

/** A terminal result stays visible even when the global folder refresh has already arrived. */
export function reads(state) {
  return [state.folder, state.job, state.game, state.recovered, state.session?.launcher.platform,
    state.ui.dialog, state.confirm, owner?.snapshot()];
}

/** Holds keep their controls; a removed Stop gives focus to the terminal heading. */
export function update(event, state) {
  if (!mounted || mounted.jobId !== jobFor(state)?.jobId || event.kind === "started") return false;
  if (event.kind === "finished") {
    const focused = document.activeElement;
    terminalFocus = focused?.dataset?.focus === "w13-stop" || focused?.closest("#w13-stop-dialog")
      ? mounted.controller : null;
    return false;
  }
  mounted.paint(jobFor(state));
  mounted.controller.sync(jobFor(state));
  return true;
}

function report(recovered, controller, platform) {
  const root = el("div", { class: "gdl-recovery-report" }, line("page.w13.lede"));
  const kept = [];
  const details = { kept: {}, swept: recovered.swept, left: recovered.left, details: {} };
  for (const part of ["install", "update", "n64", "dreamcast"]) {
    const value = recovered[part];
    if (value.kind === "nothing") continue;
    const expansion = part === "n64" || part === "dreamcast";
    const kind = part === "update" && value.kind === "rolledBack" && value.launcherRestored
      ? "rolledBackLauncher" : value.kind;
    root.append(line(`recovery.${expansion ? "expansion" : part}.${kind}`,
      { version: A.version(value.version ?? ""), expansion: A.value("expansion", part) }));
    if (value.kept?.length) { kept.push(...value.kept); details.kept[part] = value.kept; }
    if (value.detail) details.details[part] = value.detail;
    if (value.error) {
      const error = value.error;
      const args = typedArguments(error, platform);
      root.append(line([`error.${error.code}.${error.rule}.title`, `error.${error.code}.title`], args, true),
        line([`error.${error.code}.${error.rule}.body`, `error.${error.code}.body`], args, true));
      details.details[part] = `${error.code} (${error.rule})${error.detail ? `\n${error.detail}` : ""}`;
    }
  }
  if (kept.length) root.append(line("recovery.kept", { n: A.count(kept.length) }, true));
  if (recovered.left.length) root.append(line("recovery.left", { n: A.count(recovered.left.length) }, true));
  const technical = tech(JSON.stringify(details, null, 2), "common.technicalDetails",
    { id: "w13-technical", focus: "w13-technical" });
  technical.hidden = !controller.details("report");
  const disclosure = item("common.details", { focus: "w13-details", controls: technical.id,
    expanded: !technical.hidden, onActivate: () => {
      technical.hidden = !technical.hidden;
      disclosure.setAttribute("aria-expanded", String(!technical.hidden));
      controller.remember("report", !technical.hidden);
    } });
  root.append(stack([disclosure]), technical);
  return root;
}

/** Renders native recovery outcomes without deciding which player files may be changed. */
export function render({ session, folder, game, ui = {}, confirm, params = {}, bridge = ipc, navigate = router.go,
  announce = router.announce, checking = Boolean(window.__GDL_CHECK__ || window.__GDL_PREVIEW__) }) {
  if (owner && (!owner.current() || ownerBridge !== bridge || ownerChecking !== checking)) { owner.dispose(); owner = null; }
  owner ??= createController({ bridge, navigate, announce, checking });
  ownerBridge = bridge;
  ownerChecking = checking;
  const controller = owner;
  const job = jobFor(store.state);
  const end = job?.finished;
  const recovered = end?.result?.recovered ?? (checking ? store.state.recovered : null);
  const handOver = Boolean(end?.result?.handOver);
  const platform = session?.launcher.platform;
  const body = el("section", { class: "gdl-w13" });
  const title = word("page.w13.title", { tag: "h1", id: "w13-title", className: "gdl-title", size: 42 });
  body.append(title);
  const problems = el("div", { class: "gdl-w13-problems" });
  const addError = (error, id) => {
    if (!error) return;
    const block = errorBlock(error, { id, platform, detailsOpen: controller.details(id),
      onDetails: open => controller.remember(id, open),
      context: { actions: Object.fromEntries((error.actions ?? []).map(action =>
        [action, () => controller.action(action, error, problems)])) } });
    for (const action of block.querySelectorAll(".gdl-item")) {
      action.setAttribute("aria-describedby", `${id}-message`);
    }
    if (problems.querySelector(".is-sel")) {
      for (const selected of block.querySelectorAll(".is-sel")) selected.classList.remove("is-sel");
    }
    problems.append(block);
  };
  if (!handOver) addError(controller.snapshot().error, "w13-control-error");
  let modal = null;
  let paint = () => {};
  let requestStop = () => {};
  if (handOver) body.append(line("common.handOver"));
  else if (end?.outcome === "succeeded" || (!end && recovered)) {
    if (recovered?.worthTelling) {
      body.append(report(recovered, controller, platform));
      const controls = [item("action.continue", { focus: "w13-continue", selected: !problems.querySelector(".is-sel"),
        onActivate: () => controller.continue() })];
      if (recovered.update.kind === "rolledBack") controls.push(item("page.w13.tryUpdate", {
        focus: "w13-update", onActivate: () => controller.continue(true) }));
      body.append(problems, stack(controls));
    } else body.append(line("page.w13.working"), problems);
  } else if (end?.outcome === "cancelled") {
    const stopped = line("page.w13.stopped");
    stopped.id = "w13-stopped";
    body.append(stopped, problems);
    const controls = [item("action.retry", { focus: "w13-retry", selected: !problems.querySelector(".is-sel"),
      describedBy: stopped.id, onActivate: () => controller.recover() })];
    const running = game?.state === "running";
    if (folder?.canPlay) controls.push(item("common.play", { focus: "w13-play", waiting: running,
      describedBy: running ? "w13-running" : null, onActivate: () => controller.play() }));
    body.append(stack(controls));
    if (running) {
      const reason = line("page.w5.gameRunning", {}, true);
      reason.id = "w13-running";
      body.append(reason);
    }
  } else if (end?.outcome === "failed") {
    addError({ ...end.error, changes: end.changes }, "w13-error");
    body.append(problems);
  } else {
    body.append(line("page.w13.working"));
    const list = phases("recover", job?.phases ?? [], job?.phase?.id);
    const phase = el("p", { id: "w13-phase", class: "gdl-ink gdl-body gdl-floor" });
    const meter = progress({ labelledBy: "w13-phase", platform });
    const notices = el("div");
    const hold = el("div", { class: "gdl-w13-hold gdl-floor" });
    const noStop = line("page.w3.noStop", {}, true);
    noStop.id = "w13-no-stop";
    const closing = line("page.w3.closing", {}, true);
    const stop = item("action.stop", { focus: "w13-stop", onActivate: () => requestStop() });
    let noticeCount = 0;
    let shownHold = null;
    requestStop = () => {
      if (!controller.current() || !stoppable(jobFor(store.state))) return;
      modal?.remove();
      const expected = store.state.job.jobId;
      const clear = () => {
        if (controller.current() && (store.state.ui.dialog === "stop" || store.state.confirm === "stop")) {
          store.set({ confirm: null, ui: { ...store.state.ui, dialog: null } });
        }
      };
      modal = dialog({ id: "w13-stop-dialog", title: "dialog.stop.title", body: { key: "dialog.stop.recover.body" },
        safe: "dialog.stop.keep", other: "dialog.stop.confirm", onSafe: clear,
        onOther: () => { clear(); return controller.cancel(expected); } });
      body.closest(".gdl").append(modal);
      showDialog(modal, stop);
    };
    paint = view => {
      phase.hidden = !view?.phase;
      if (view?.phase) say(phase, [`phase.recover.${view.phase.id}`, `phase.${view.phase.id}`]);
      list.hidden = !view;
      meter.hidden = !view;
      updatePhases(list, view?.phase?.id);
      updateProgress(meter, view?.phase, view?.progress);
      for (const value of (view?.notices ?? []).slice(noticeCount)) {
        notices.append(notice(value, { id: `w13-notice-${noticeCount++}`, platform }));
      }
      const reason = view?.hold?.resumesWhen ?? null;
      hold.hidden = !reason;
      if (reason !== shownHold) {
        hold.replaceChildren();
        if (reason) hold.append(el("p", { class: "gdl-ink gdl-body" }, [
          runIn(`hold.${reason}.title`), " ", say(el("span"), `hold.${reason}.body`),
        ]));
        shownHold = reason;
      }
      const waiting = !stoppable(view);
      stop.setAttribute("aria-disabled", String(waiting));
      if (waiting) stop.setAttribute("aria-describedby", noStop.id);
      else stop.removeAttribute("aria-describedby");
      noStop.hidden = !waiting;
      closing.hidden = !view?.closing;
    };
    paint(job);
    body.append(list, phase, meter, notices, hold, problems, noStop, stack([stop]), closing);
  }
  const located = controller.snapshot().located;
  if (!handOver && located) problems.append(line("common.locate.none", { folder: A.path(located.chosen) }),
    stack([item("common.locate.installThere", { focus: "w13-install-there", onActivate: () => controller.installThere() })]));
  const binding = { jobId: job?.jobId, controller, paint };
  return { id: "w13", name: "page.w13.name", head: "none", sheet: SHEET.reading, body, focus: title,
    mount() {
      mounted = binding;
      controller.start(params);
      controller.sync(job);
      if (terminalFocus === controller) {
        terminalFocus = null;
        title.focus({ preventScroll: true });
      }
      if (!end && (confirm === "stop" || ui.dialog === "stop") && stoppable(job)) requestStop();
      return () => {
        if (mounted === binding) mounted = null;
        if (modal?.open) modal.close();
        modal?.remove();
      };
    },
    leave() {
      controller.dispose();
      if (terminalFocus === controller) terminalFocus = null;
      if (owner === controller) owner = null;
    },
  };
}
