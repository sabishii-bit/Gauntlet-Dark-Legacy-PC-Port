/** Follows one job without moving its controls as progress arrives. */

import * as ipc from "../ipc.js";
import * as store from "../store.js";
import * as router from "../router.js";
import { A, el, say } from "../dom.js";
import { percent } from "../format.js";
import { SHEET } from "../art.js";
import { word } from "../components/word.js";
import { item } from "../components/item.js";
import { stack } from "../components/stack.js";
import { notice, runIn } from "../components/notice.js";
import { errorBlock, typedArguments } from "../components/error.js";
import { dialog, showDialog } from "../components/dialog.js";
import { progress, updateProgress } from "../components/progress.js";
import { phases, updatePhases } from "../components/phases.js";
import { spaceError } from "./w7.js";

/** Speech waits for both a meaningful increase and a quiet interval. */
export const PROGRESS_LIVE_STEP = 10;
export const PROGRESS_LIVE_GAP = 15_000;
const ORIGINS = Object.freeze({ install: "w2", update: "w8", recover: "w13", expansionInstall: "w7" });
/** The results that bring their expansion's card as it then stands; the card is all Expansions says of them. */
const CARD_RESULTS = new Set(["expansionInstalled", "expansionRemoved", "expansionSwitched", "expansionChecked",
  "expansionRecorded"]);
const RETURN_ACTIONS = new Set(["retry", "chooseFolder", "chooseSource", "useDefaultFolder",
  "useSuggestedFolder", "useInOtherSlot", "removeThenAdd"]);
/** A job that ended a moment ago still holds the window's one place for a job; a start then is tried again. */
const START_TRIES = 20;
const START_WAIT = 150;
let owner = null;
let ownerBridge = null;
let ownerChecking = null;
let mounted = null;
/** The job whose follow-on steps are under way, whichever visit to this page began them. */
let advancing = null;

function problem(error) {
  return error?.code ? error : { code: "internal", rule: "refused", args: {}, actions: ["copyDetails"], detail: String(error) };
}
/** What an install set out to do once its game stands, while `job` is the one it is waiting on. */
function followOf(job) {
  const follow = store.state.install.follow;
  return follow && job && follow.jobId === job.jobId ? follow : null;
}

function stoppable(job) { return Boolean(job && !job.finished && (job.hold || job.phase?.cancellable)); }
function phaseKey(job) { return [`phase.${job.kind}.${job.phase.id}`, `phase.${job.phase.id}`]; }
function origin(job) { return job.from ?? ORIGINS[job.kind] ?? "w6"; }
function line(key, args = {}, small = true) {
  return say(el("p", { class: `gdl-ink ${small ? "gdl-small" : "gdl-body"} gdl-floor` }), key, args);
}

/** Owns cancellation and completion so late replies cannot affect a replacement job. */
export function createController({ bridge = ipc, navigate = router.go, announce = router.announce,
  alert: announceError = router.alert, now = () => performance.now(),
  checking = Boolean(window.__GDL_CHECK__ || window.__GDL_PREVIEW__) } = {}) {
  let active = true;
  let jobId = store.state.job?.jobId ?? null;
  let pendingCancel = false;
  let retryControl = null;
  let seenPhase = null;
  let seenHold = null;
  let seenFinish = null;
  let lastPercent = 0;
  let lastTime = now();
  const current = () => active && store.state.job?.jobId === jobId;
  const failed = (error, retry = null) => {
    if (!current()) return;
    retryControl = retry;
    store.set({ job: { ...store.state.job, controlError: error } });
    const args = typedArguments(error, store.state.session?.launcher.platform);
    const text = el("span", {}, [
      say(el("span"), [`error.${error.code}.${error.rule}.title`, `error.${error.code}.title`], args), " ",
      say(el("span"), [`error.${error.code}.${error.rule}.body`, `error.${error.code}.body`], args),
    ]);
    announceError(null, {}, text.textContent);
  };
  let arrived = false;
  // What follows an install outlives a visit to another page: it is the job's, not this page's.
  const follow = () => (store.state.job?.jobId === jobId ? followOf(store.state.job) : null);
  const setFollow = patch => {
    const held = follow();
    if (held) store.set({ install: { ...store.state.install, follow: { ...held, ...patch } } });
  };
  async function startJob(plan) {
    const queued = [];
    let started = null;
    const events = bridge.channel(event => {
      if (started) store.jobEvent(event, started.jobId);
      else queued.push(event);
    });
    for (let attempt = 1; ; attempt += 1) {
      try {
        started = await bridge.call("job_start", { planId: plan.planId, events });
        if (!started) throw problem("The expansion's job was not started");
        return { jobId: started.jobId, queued };
      } catch (error) {
        // The plan is kept while the place is taken, so the same start can be asked again.
        if (error?.rule !== "jobRunning" || attempt >= START_TRIES || !follow()) throw error;
        await new Promise(resolve => { setTimeout(resolve, START_WAIT); });
      }
    }
  }
  /** Does what the install left to follow it: the automatic updates choice, then each expansion's
   *  own job in turn. A step that is refused is kept for Ready to say and stops no other; an
   *  expansion leaves the queue only once its job is started or its refusal is kept. */
  async function advance() {
    if (advancing === jobId || !follow() || follow().done) return;
    advancing = jobId;
    try {
      // A job's end can be replayed before the page is mounted; go on once its render has settled.
      await Promise.resolve();
      if (!follow()) return;
      const folder = follow().folder;
      if (follow().modFolder !== undefined) {
        const chosen = follow().modFolder;
        setFollow({ modFolder: undefined });
        try { await bridge.call("set_mod_folder", { folder, chosen }); }
        catch (error) { setFollow({ failures: { ...follow()?.failures, mods: problem(error) } }); }
        if (!follow()) return;
      }
      if (follow().automatic === false) {
        setFollow({ automatic: null });
        try { await bridge.call("launch_settings_set", { folder, automaticUpdates: false }); }
        catch (error) { setFollow({ failures: { ...follow()?.failures, automatic: problem(error) } }); }
      }
      for (;;) {
        const held = follow();
        if (!held) return;
        const [next, ...rest] = held.queue;
        if (!next) break;
        setFollow({ reading: next.slot });
        try {
          const plan = await bridge.call("plan_expansion", { folder, platform: next.slot, source: next.path });
          if (!follow()) return;
          if (plan?.expansion !== next.slot || plan.space !== "fits") throw spaceError(plan) ?? problem("The plan was not this expansion's");
          const started = await startJob(plan);
          if (!follow()) return;
          store.set({ job: { jobId: started.jobId, kind: "expansionInstall", from: "w4", folder, scope: null,
            phases: plan.phases, phase: null, progress: null, hold: null, notices: [], finished: null, closing: false },
          install: { ...store.state.install, follow: { ...follow(), jobId: started.jobId, queue: rest,
            active: next.slot, reading: null } } });
          for (const event of started.queued) store.jobEvent(event, started.jobId);
          return;
        } catch (error) {
          if (!follow()) return;
          setFollow({ reading: null, queue: rest, failures: { ...follow().failures, [next.slot]: problem(error) } });
        }
      }
      // The page showing this job goes on to Ready: this one now, or the one a return to it draws.
      setFollow({ reading: null, active: null, done: true });
      if (active) controller.sync(store.state.job);
    } finally { if (advancing === jobId) advancing = null; }
  }
  const controller = {
    current,
    dispose() { active = false; },
    async cancel(expected = jobId) {
      if (!current() || expected !== jobId || pendingCancel || store.state.job.finished) return;
      if (!stoppable(store.state.job)) { announce("page.w3.cannotStop"); return; }
      pendingCancel = true;
      try {
        const answer = await bridge.call("job_cancel", { jobId });
        if (current() && !store.state.job.finished && answer?.accepted === false) announce("page.w3.cannotStop");
        if (current() && !store.state.job.finished && answer?.accepted === true && store.state.job.controlError) {
          store.set({ job: { ...store.state.job, controlError: null } });
        }
      } catch (error) { if (current() && !store.state.job.finished) failed(error, () => controller.cancel()); }
      finally { pendingCancel = false; }
    },
    continue(action = null, error = null) {
      if (!current() || !store.state.job.finished) return;
      const job = store.state.job;
      // What an install left to follow it goes on past an expansion that failed or was stopped.
      if (follow() && job.kind === "expansionInstall") { void advance(); return; }
      if (follow()) store.set({ install: { ...store.state.install, follow: null } });
      // A consumed plan must be read again on the page that offered the work.
      if (job.kind === "install") store.set({ install: { ...store.state.install, plan: null, starting: false } });
      if (job.kind === "update") store.set({ updatePlan: null });
      if (job.kind.startsWith("expansion") || job.kind === "verify") {
        store.set({ expansion: { ...store.state.expansion, plan: null } });
      }
      navigate(origin(job), action ? { action, error } : {});
    },
    async action(action, error, container) {
      if (!current() || !error.actions?.includes(action)) return;
      try {
        if (action === "retry" && error === store.state.job.controlError && retryControl) {
          const retry = retryControl;
          await retry();
          if (current() && retryControl === retry && store.state.job.controlError === error) {
            store.set({ job: { ...store.state.job, controlError: null } });
          }
        } else if (RETURN_ACTIONS.has(action)) {
          if (store.state.job.finished) controller.continue(action, error);
          else if (action === "retry") await controller.cancel();
        } else if (action === "stop") await controller.cancel();
        else await store.act(action, { error, bridge, folder: store.state.job.folder ?? null,
          container, isCurrent: current });
      } catch (failure) { failed(failure, () => controller.action(action, error, container)); }
    },
    sync(job) {
      if (!active || !job) return;
      if (jobId === null) jobId = job.jobId;
      if (!current() || job.jobId !== jobId) return;
      if (job.phase && job.phase !== seenPhase) {
        seenPhase = job.phase;
        lastPercent = 0;
        lastTime = now();
        announce(phaseKey(job));
      }
      const held = job.hold?.resumesWhen ?? null;
      if (held && held !== seenHold) announce(`hold.${held}.title`);
      seenHold = held;
      if (!held && job.phase?.unit !== "none" && job.progress && !job.finished) {
        const share = job.progress.overall ?? job.progress;
        const value = percent(share.done, share.total);
        const time = now();
        if (value < lastPercent) { lastPercent = value; lastTime = time; }
        if (value - lastPercent >= PROGRESS_LIVE_STEP && time - lastTime >= PROGRESS_LIVE_GAP) {
          announce("page.w3.live.progress", { percent: A.count(value) });
          lastPercent = value;
          lastTime = time;
        }
      }
      if (!checking && follow()?.done) {
        if (!arrived) {
          arrived = true;
          queueMicrotask(() => { if (current() && follow()?.done) navigate("w4"); });
        }
        return;
      }
      if (!job.finished || seenFinish === job.finished) return;
      seenFinish = job.finished;
      const end = job.finished;
      const result = end.result;
      const resultFolder = job.folder ?? store.state.folder?.path;
      if (result && resultFolder === store.state.folder?.path) {
        let cards = store.state.cardsFolder === resultFolder ? store.state.cards : null;
        if (CARD_RESULTS.has(result.kind) && result.card) {
          cards = [...(cards ?? [])];
          const index = cards.findIndex(card => card.expansion === result.card.expansion);
          if (index < 0) cards.push(result.card);
          else cards[index] = result.card;
        }
        // A stopped or refused change may already have recorded its check.
        store.set({ result, resultFolder, cards, cardsFolder: resultFolder,
          ...(result.recovered ? { recovered: result.recovered } : {}) });
      }
      const chain = checking ? null : follow();
      if (chain && end.outcome === "succeeded" && ["installed", "expansionInstalled"].includes(result?.kind)) {
        if (result.kind === "installed") setFollow({ result });
        void advance();
        return;
      }
      if (chain && job.kind === "expansionInstall") setFollow({ queue: end.outcome === "cancelled" ? [] : chain.queue,
        failures: { ...chain.failures, [chain.active]: end.error ?? problem("The expansion was stopped") } });
      if (end.outcome === "cancelled") announce("page.w3.stopped");
      else if (end.outcome === "failed") {
        const args = typedArguments(end.error, store.state.session?.launcher.platform);
        const text = el("span", {}, [
          say(el("span"), [`error.${end.error.code}.${end.error.rule}.title`, `error.${end.error.code}.title`], args), " ",
          say(el("span"), [`error.${end.error.code}.${end.error.rule}.body`, `error.${end.error.code}.body`], args),
        ]);
        announceError(null, {}, text.textContent);
      } else if (end.result?.handOver) announce("common.handOver");
      else {
        const destination = result?.kind === "recovered" ? "w13"
          : ["installed", "updated", "alreadyCurrent"].includes(result?.kind) ? "w4" : "w6";
        announce(destination === "w4" ? "page.w4.title" : `page.${destination}.name`);
        // Completion can be replayed before W3 is mounted; navigate after the render settles.
        queueMicrotask(() => {
          if (!current() || store.state.job.finished !== end || checking) return;
          navigate(destination);
        });
      }
    },
  };
  return controller;
}

/** Redraws structural outcomes while progress uses the existing nodes. */
export function reads(state) {
  const follow = followOf(state.job);
  return [state.job, state.session?.launcher.platform, state.ui.dialog, state.confirm,
    Boolean(follow), follow?.reading, follow?.done];
}

/** Updates a live job without replacing its Stop button, dialog or disclosures. */
export function update(event, state) {
  if (!mounted || mounted.jobId !== state.job?.jobId || event.kind === "started" || event.kind === "finished") return false;
  mounted.paint(state.job);
  mounted.controller.sync(state.job);
  return true;
}

/** Builds the task scroll from reported phases, holds and the final disposition. */
export function render({ job, session, ui = {}, confirm, bridge = ipc, navigate = router.go,
  announce = router.announce, alert = router.alert, now = () => performance.now(),
  checking = Boolean(window.__GDL_CHECK__ || window.__GDL_PREVIEW__) }) {
  if (owner && (!owner.current() || ownerBridge !== bridge || ownerChecking !== checking)) { owner.dispose(); owner = null; }
  owner ??= createController({ bridge, checking, navigate, announce, alert, now });
  ownerBridge = bridge;
  ownerChecking = checking;
  const controller = owner;
  const platform = session?.launcher.platform;
  const body = el("section", { class: "gdl-w3" });
  const title = word(job ? `page.w3.title.${job.kind}` : "page.w3.name",
    { tag: "h1", id: "w3-title", className: "gdl-title", size: 42 });
  body.append(title);
  // While the update an automatic run started is under way, the game follows it; its end says what came of it.
  if (session?.hint === "automaticUpdate" && job && !job.finished && session.job?.jobId === job.jobId) {
    const automatic = line("page.w3.automatic", {}, false);
    automatic.id = "w3-automatic";
    body.append(automatic);
  }
  if (job?.folder != null) body.append(line("page.w3.folder", { folder: A.path(job.folder) }));
  const list = phases(job?.kind, job?.phases ?? [], job?.phase?.id);
  const phase = el("p", { id: "w3-phase", class: "gdl-ink gdl-body gdl-floor" });
  const meter = progress({ platform });
  const notices = el("div", { class: "gdl-w3-notices" });
  const hold = el("div", { class: "gdl-w3-hold gdl-floor" });
  const noStop = line("page.w3.noStop");
  noStop.id = "w3-no-stop";
  const closing = line("page.w3.closing");
  const problems = el("div", { class: "gdl-w3-problems" });
  let modal = null;
  let noticeCount = 0;
  let shownHold = null;
  function requestStop() {
    if (!controller.current() || !stoppable(store.state.job)) return;
    modal?.remove();
    const expected = store.state.job.jobId;
    const clearDialog = () => {
      if (controller.current() && (store.state.ui.dialog === "stop" || store.state.confirm === "stop")) {
        store.set({ confirm: null, ui: { ...store.state.ui, dialog: null } });
      }
    };
    modal = dialog({ id: "w3-stop-dialog", title: "dialog.stop.title",
      body: { key: [`dialog.stop.${store.state.job.kind}.body`, "dialog.stop.body"] },
      safe: "dialog.stop.keep", other: "dialog.stop.confirm", onSafe: clearDialog,
      onOther: () => { clearDialog(); return controller.cancel(expected); } });
    body.closest(".gdl").append(modal);
    showDialog(modal, stop);
  }
  const stop = item("action.stop", { focus: "w3-stop", onActivate: requestStop });
  function paint(view) {
    if (!view) return;
    phase.hidden = !view.phase;
    if (view.phase) say(phase, phaseKey(view));
    updatePhases(list, view.phase?.id, view.finished?.outcome === "succeeded");
    updateProgress(meter, view.phase, view.progress);
    for (const value of view.notices.slice(noticeCount)) {
      notices.append(notice(value, { id: `w3-notice-${noticeCount++}`, platform }));
    }
    const reason = view.hold?.resumesWhen ?? null;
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
    noStop.hidden = !waiting || Boolean(view.finished);
    closing.hidden = !view.closing;
  }
  body.append(list, phase, meter, notices, hold, problems);
  const addError = (error, id) => {
    const block = errorBlock(error, { id, platform,
      context: { actions: Object.fromEntries(error.actions.map(action =>
        [action, () => controller.action(action, error, problems)])) } });
    if (problems.querySelector(".is-sel")) {
      for (const selected of block.querySelectorAll(".is-sel")) selected.classList.remove("is-sel");
    }
    problems.append(block);
  };
  if (job?.controlError) addError(job.controlError, "w3-control-error");
  const end = job?.finished;
  let focus = title;
  if (end) {
    if (end.outcome === "cancelled") body.append(line("page.w3.stopped", {}, false), line(`changes.${end.changes}`));
    // An expansion that followed an install goes on from here; the page that chose its dump is behind it.
    if (end.outcome === "failed") addError({ ...end.error, changes: end.changes,
      actions: followOf(job) ? end.error.actions.filter(action => !RETURN_ACTIONS.has(action)) : end.error.actions }, "w3-error");
    if (end.outcome === "succeeded" && end.result?.handOver) body.append(line("common.handOver", {}, false));
    if (end.outcome === "succeeded" && followOf(job)?.reading) {
      const reading = line("page.w7.reading", {}, false);
      reading.id = "w3-reading";
      reading.setAttribute("role", "status");
      body.append(reading);
    }
    if (end.outcome !== "succeeded") {
      const next = item("action.continue", { focus: "w3-continue", selected: !problems.querySelector(".is-sel"),
        onActivate: () => controller.continue() });
      body.append(stack([next]));
      focus = problems.querySelector("button") ?? next;
    }
  } else body.append(noStop, stack([stop]), closing);
  paint(job);
  const binding = { jobId: job?.jobId, paint, controller };
  return { id: "w3", name: "page.w3.name", head: end ? "back" : "none", back: () => controller.continue(),
    sheet: SHEET.reading, body, focus,
    mount() {
      mounted = binding;
      if (end && focus !== title) focus.focus({ preventScroll: true });
      controller.sync(job);
      if (!end && (confirm === "stop" || ui.dialog === "stop") && stoppable(job)) requestStop();
      return () => {
        if (mounted === binding) mounted = null;
        if (modal?.open) modal.close();
        modal?.remove();
      };
    },
    leave() { controller.dispose(); if (owner === controller) owner = null; },
  };
}
