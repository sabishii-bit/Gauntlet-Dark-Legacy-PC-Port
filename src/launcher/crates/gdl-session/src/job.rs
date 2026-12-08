//! One worker at a time, with ordered, replayable events and progress across its planned phases.

use std::any::Any;
use std::collections::{BTreeMap, BTreeSet, VecDeque};
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Condvar, Mutex, MutexGuard, PoisonError};
use std::thread;
use std::time::{Duration, Instant};

use gdl_files::{Cancel, Hold, Job, PhaseId, Progress, RelPath};
use serde::Serialize;

use crate::error::{ArgValue, ChangesView, LauncherError, SessionError};
use crate::log::{LauncherLog, Level};

/// The shortest interval between ordinary progress events; phase boundaries flush immediately.
pub const PROGRESS_INTERVAL: Duration = Duration::from_millis(100);
/// The span of bytes used to report a transfer rate.
const RATE_WINDOW: Duration = Duration::from_secs(5);
/// A phase must run this long before its transfer rate is useful to show.
const RATE_WAIT: Duration = Duration::from_secs(3);
/// Identifiers are unique across slots in this process, including after a slot is replaced.
static NEXT_JOB_ID: AtomicU64 = AtomicU64::new(1);

/// A job's process-local identifier, kept as text on the wire.
pub type JobId = String;

/// The work whose phases the page follows.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub enum JobKind {
    Install,
    Recover,
    Update,
    ExpansionInstall,
    ExpansionRemove,
    ExpansionToggle,
    ExpansionAdopt,
    Verify,
    ExpansionForget,
}

impl JobKind {
    fn thread_name(self) -> &'static str {
        match self {
            Self::Install => "job-install",
            Self::Recover => "job-recover",
            Self::Update => "job-update",
            Self::ExpansionInstall => "job-expansion-install",
            Self::ExpansionRemove => "job-expansion-remove",
            Self::ExpansionToggle => "job-expansion-toggle",
            Self::ExpansionAdopt => "job-expansion-adopt",
            Self::Verify => "job-verify",
            Self::ExpansionForget => "job-expansion-forget",
        }
    }
}

/// What a phase counts, or whether it has no measurable progress.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub enum Unit {
    Bytes,
    Files,
    None,
}

/// Whether the library reports a running total or each phase's own count.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub enum ProgressScope {
    Job,
    Phase,
}

/// A planned phase, including its cancellation boundary and optional weight in the whole job.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct PhaseSpec {
    pub id: &'static str,
    pub unit: Unit,
    pub cancellable: bool,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub bytes: Option<u64>,
}

/// The source of information that did not fail a job.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub enum NoticeSource {
    Install,
    Update,
    Expansion,
    Folder,
}

/// A notice's wording arguments and optional technical detail, separate from error actions.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Notice {
    pub source: NoticeSource,
    pub rule: &'static str,
    pub code: &'static str,
    pub args: BTreeMap<&'static str, ArgValue>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub detail: Option<String>,
}

/// The planned byte share of the whole job, independently of the current phase's unit.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Overall {
    pub done: u64,
    pub total: u64,
}

/// An ordered message to the page. Counts always belong to the most recent phase.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(
    tag = "kind",
    rename_all = "camelCase",
    rename_all_fields = "camelCase"
)]
pub enum JobEvent {
    Started {
        job_id: JobId,
        job: JobKind,
        progress: ProgressScope,
        phases: Vec<PhaseSpec>,
    },
    Phase {
        id: &'static str,
        cancellable: bool,
        unit: Unit,
    },
    Progress {
        done: u64,
        total: u64,
        unit: Unit,
        #[serde(skip_serializing_if = "Option::is_none")]
        item: Option<String>,
        #[serde(skip_serializing_if = "Option::is_none")]
        bytes_per_second: Option<u64>,
        #[serde(skip_serializing_if = "Option::is_none")]
        overall: Option<Overall>,
    },
    Notice {
        notice: Notice,
    },
    Hold {
        error: LauncherError,
        resumes_when: &'static str,
    },
    Resumed,
    Finished {
        outcome: Outcome,
        changes: ChangesView,
        #[serde(skip_serializing_if = "Option::is_none")]
        result: Option<JobResult>,
        #[serde(skip_serializing_if = "Option::is_none")]
        error: Option<LauncherError>,
    },
}

/// Where a job's events go. Calls are ordered and made without holding the slot's mutex.
pub trait JobSink: Send + Sync {
    fn send(&self, event: &JobEvent);
}

/// A job to run on a named worker, using the same cancellation and progress as library jobs.
pub struct JobStart {
    pub kind: JobKind,
    pub phases: Vec<PhaseSpec>,
    pub progress: ProgressScope,
    pub work: Box<dyn FnOnce(&Job<'_>) -> JobEnd + Send>,
}

/// How work ended and what it left. Cancelled work never presents an error to the page.
pub struct JobEnd {
    pub outcome: Outcome,
    pub changes: ChangesView,
    pub result: Option<JobResult>,
    pub error: Option<LauncherError>,
}

/// A completed job's public result, copied without exposing its stored receipt or plan.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(
    tag = "kind",
    rename_all = "camelCase",
    rename_all_fields = "camelCase"
)]
pub enum JobResult {
    Installed {
        folder: String,
        version: String,
        notices: Vec<Notice>,
    },
    Recovered {
        folder: String,
        recovered: Box<crate::view::recovery::RecoveredView>,
        hand_over: bool,
    },
    Updated {
        folder: String,
        from: String,
        to: String,
        changes: crate::view::update::FileChangesView,
        retired: crate::view::update::RetiredCopyView,
        probed: bool,
        recovered: Box<crate::view::recovery::RecoveredView>,
        notices: Vec<Notice>,
        hand_over: bool,
    },
    AlreadyCurrent {
        folder: String,
        version: String,
        recovered: Box<crate::view::recovery::RecoveredView>,
        hand_over: bool,
    },
    ExpansionInstalled {
        expansion: crate::view::input::ExpansionId,
        change: &'static str,
        tree: crate::view::input::TreeNameView,
        card: Box<crate::view::expansion::ExpansionCard>,
        notices: Vec<Notice>,
    },
    ExpansionRemoved {
        expansion: crate::view::input::ExpansionId,
        retired: Vec<String>,
        kept: Vec<String>,
        checked: Option<crate::view::expansion::ExpansionCheckedView>,
        card: Box<crate::view::expansion::ExpansionCard>,
        notices: Vec<Notice>,
    },
    ExpansionSwitched {
        expansion: crate::view::input::ExpansionId,
        tree: crate::view::input::TreeNameView,
        renamed: bool,
        card: Box<crate::view::expansion::ExpansionCard>,
        notices: Vec<Notice>,
    },
    ExpansionChecked {
        expansion: crate::view::input::ExpansionId,
        checked: crate::view::expansion::ExpansionCheckedView,
        card: Box<crate::view::expansion::ExpansionCard>,
        notices: Vec<Notice>,
    },
    ExpansionRecorded {
        expansion: crate::view::input::ExpansionId,
        card: Box<crate::view::expansion::ExpansionCard>,
        notices: Vec<Notice>,
    },
}

/// The terminal state of a worker.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub enum Outcome {
    Succeeded,
    Cancelled,
    Failed,
}

/// What the job currently waits for, replayed when a page reconnects.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct HeldView {
    pub error: LauncherError,
    pub resumes_when: &'static str,
}

/// Enough state for a newly opened page to attach to the running job.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct JobView {
    pub job_id: JobId,
    pub kind: JobKind,
    pub progress: ProgressScope,
    pub phases: Vec<PhaseSpec>,
    pub phase: Option<&'static str>,
    pub held: Option<HeldView>,
}

/// The one running worker and the queue that serializes its event delivery.
#[derive(Default)]
pub struct JobSlot {
    shared: Arc<Shared>,
}

#[derive(Default)]
struct Shared {
    state: Mutex<SlotState>,
    idle: Condvar,
}

#[derive(Default)]
struct SlotState {
    running: Option<Running>,
    queue: VecDeque<Delivery>,
    delivering: bool,
}

struct Sink {
    to: Arc<dyn JobSink>,
    failed: AtomicBool,
}

struct Delivery {
    job_id: JobId,
    event: JobEvent,
    sink: Arc<Sink>,
    log: Arc<LauncherLog>,
    replay: bool,
}

struct Running {
    view: JobView,
    cancel: Cancel,
    /// A request to stop kept until the work reaches a cancellable phase or a hold.
    stop_kept: bool,
    sink: Arc<Sink>,
    log: Arc<LauncherLog>,
    finished: bool,
    current: Option<PhaseSpec>,
    last_progress: Option<JobEvent>,
    pending: Option<JobEvent>,
    last_sent: Option<Instant>,
    last_done: u64,
    rate: Rate,
    completed: BTreeSet<&'static str>,
    overall_total: Option<u64>,
}

impl JobSlot {
    /// Reserves the slot before starting work, refusing a second worker until delivery ends.
    pub fn start(
        &self,
        start: JobStart,
        sink: Arc<dyn JobSink>,
        log: Arc<LauncherLog>,
    ) -> Result<JobId, SessionError> {
        let mut state = self.shared.lock();
        if state.running.is_some() {
            return Err(SessionError::JobRunning);
        }
        let number = NEXT_JOB_ID
            .fetch_update(Ordering::Relaxed, Ordering::Relaxed, |id| id.checked_add(1))
            .expect("job identifiers exhausted");
        let id = format!("j-{number}");
        let cancel = Cancel::default();
        let running = Running::new(&id, &start, cancel.clone(), sink, log);
        let started = running.delivery(running.started(), false);
        state.running = Some(running);
        let shared = self.shared.clone();
        let worker_id = id.clone();
        // The reservation stays locked until the worker exists, so a fast worker cannot finish
        // before Started is queued. Thread creation panics take the same refusal path as work.
        let spawned = catch_unwind(AssertUnwindSafe(|| {
            thread::Builder::new()
                .name(start.kind.thread_name().into())
                .spawn(move || {
                    shared.drain();
                    let progress = EventProgress {
                        shared: shared.clone(),
                        id: worker_id,
                    };
                    let end = catch_unwind(AssertUnwindSafe(|| {
                        (start.work)(&Job {
                            cancel: &cancel,
                            progress: &progress,
                        })
                    }))
                    .unwrap_or_else(|payload| {
                        let mut error = LauncherError::session(&panicked(payload));
                        error.changes = Some(ChangesView::Kept);
                        JobEnd {
                            outcome: Outcome::Failed,
                            changes: ChangesView::Kept,
                            result: None,
                            error: Some(error),
                        }
                    });
                    progress.finish(end);
                })
                .expect("job thread could not start")
        }));
        match spawned {
            Ok(_worker) => {
                state.queue.push_back(started);
                Ok(id)
            }
            Err(payload) => {
                state.running = None;
                self.shared.idle.notify_all();
                Err(panicked(payload))
            }
        }
    }

    /// Asks work to stop when its phase is cancellable, or while a hold stands.
    pub fn cancel(&self, job: &str) -> Result<bool, SessionError> {
        let state = self.shared.lock();
        let running = state.find(job)?;
        let accepted = running.may_stop();
        if accepted {
            running.cancel.cancel();
        }
        Ok(accepted)
    }

    /// Asks work to stop at the first point that permits it: at once where [`cancel`](Self::cancel)
    /// would be taken, else as soon as the work tells a cancellable phase or a hold. The request is
    /// kept rather than refused, for work nobody is left to ask again, such as a job started before
    /// the window that was to show it, which may not have told anything yet. Work that reaches its
    /// end first ends as it would have.
    pub fn cancel_when_permitted(&self, job: &str) -> Result<(), SessionError> {
        let mut state = self.shared.lock();
        let running = state.find_mut(job)?;
        running.stop_kept = true;
        running.stop_if_kept();
        Ok(())
    }

    /// Replaces the channel, replaying Started, the phase, its latest count and any hold first.
    pub fn attach(&self, job: &str, sink: Arc<dyn JobSink>) -> Result<bool, SessionError> {
        {
            let mut state = self.shared.lock();
            let running = state.find_mut(job)?;
            if running.finished {
                return Ok(false);
            }
            running.sink = Arc::new(Sink {
                to: sink,
                failed: AtomicBool::new(false),
            });
            let mut events = vec![running.started()];
            if let Some(phase) = &running.current {
                events.push(phase_event(phase));
            }
            if let Some(progress) = &running.last_progress {
                events.push(progress.clone());
            }
            if let Some(held) = &running.view.held {
                events.push(JobEvent::Hold {
                    error: held.error.clone(),
                    resumes_when: held.resumes_when,
                });
            }
            let replay: Vec<_> = events
                .into_iter()
                .map(|event| running.delivery(event, true))
                .collect();
            state.queue.extend(replay);
        }
        self.shared.drain();
        Ok(true)
    }

    /// The worker remains visible until its terminal event has been delivered.
    pub fn running(&self) -> Option<JobView> {
        self.shared
            .lock()
            .running
            .as_ref()
            .map(|run| run.view.clone())
    }

    /// Waits at most `limit` for all work and its terminal event to finish.
    pub fn wait_idle(&self, limit: Duration) -> bool {
        let (state, _) = self
            .shared
            .idle
            .wait_timeout_while(self.shared.lock(), limit, |state| state.running.is_some())
            .unwrap_or_else(PoisonError::into_inner);
        state.running.is_none()
    }
}

impl SlotState {
    fn find(&self, job: &str) -> Result<&Running, SessionError> {
        self.running
            .as_ref()
            .filter(|run| run.view.job_id == job)
            .ok_or_else(|| SessionError::JobUnknown { job: job.into() })
    }

    fn find_mut(&mut self, job: &str) -> Result<&mut Running, SessionError> {
        self.running
            .as_mut()
            .filter(|run| run.view.job_id == job)
            .ok_or_else(|| SessionError::JobUnknown { job: job.into() })
    }
}

impl Shared {
    fn lock(&self) -> MutexGuard<'_, SlotState> {
        self.state.lock().unwrap_or_else(PoisonError::into_inner)
    }

    /// A single drainer preserves order while callbacks can read, cancel or reattach without
    /// locking themselves out. Each queued event keeps the sink it was assigned to.
    fn drain(&self) {
        {
            let mut state = self.lock();
            if state.delivering {
                return;
            }
            state.delivering = true;
        }
        loop {
            let next = {
                let mut state = self.lock();
                match state.queue.pop_front() {
                    Some(next) => next,
                    None => {
                        state.delivering = false;
                        return;
                    }
                }
            };
            next.log.event(&next.job_id, &next.event);
            if !next.sink.failed.load(Ordering::Acquire)
                && catch_unwind(AssertUnwindSafe(|| next.sink.to.send(&next.event))).is_err()
            {
                next.sink.failed.store(true, Ordering::Release);
                next.log.line(
                    Level::Error,
                    &format!("{} event sink panicked", next.job_id),
                );
            }
            if matches!(next.event, JobEvent::Finished { .. }) && !next.replay {
                let mut state = self.lock();
                if state
                    .running
                    .as_ref()
                    .is_some_and(|run| run.view.job_id == next.job_id)
                {
                    state.running = None;
                    self.idle.notify_all();
                }
            }
        }
    }
}

impl Running {
    fn new(
        id: &str,
        start: &JobStart,
        cancel: Cancel,
        sink: Arc<dyn JobSink>,
        log: Arc<LauncherLog>,
    ) -> Self {
        let byte_phases: Vec<_> = start
            .phases
            .iter()
            .filter(|phase| phase.unit == Unit::Bytes)
            .collect();
        let overall_total = (start.progress == ProgressScope::Phase && !byte_phases.is_empty())
            .then(|| {
                byte_phases
                    .iter()
                    .try_fold(0u64, |sum, phase| sum.checked_add(phase.bytes?))
            })
            .flatten();
        Self {
            view: JobView {
                job_id: id.into(),
                kind: start.kind,
                progress: start.progress,
                phases: start.phases.clone(),
                phase: None,
                held: None,
            },
            cancel,
            stop_kept: false,
            sink: Arc::new(Sink {
                to: sink,
                failed: AtomicBool::new(false),
            }),
            log,
            finished: false,
            current: None,
            last_progress: None,
            pending: None,
            last_sent: None,
            last_done: 0,
            rate: Rate::new(Instant::now(), 0),
            completed: BTreeSet::new(),
            overall_total,
        }
    }

    /// Whether the work may be asked to stop now: unfinished, in a cancellable phase or a hold.
    fn may_stop(&self) -> bool {
        !self.finished
            && (self.view.held.is_some()
                || self.current.as_ref().is_some_and(|phase| phase.cancellable))
    }

    /// Asks the work to stop once a kept request meets a point that permits it.
    fn stop_if_kept(&self) {
        if self.stop_kept && self.may_stop() {
            self.cancel.cancel();
        }
    }

    fn started(&self) -> JobEvent {
        JobEvent::Started {
            job_id: self.view.job_id.clone(),
            job: self.view.kind,
            progress: self.view.progress,
            phases: self.view.phases.clone(),
        }
    }

    fn delivery(&self, event: JobEvent, replay: bool) -> Delivery {
        Delivery {
            job_id: self.view.job_id.clone(),
            event,
            sink: self.sink.clone(),
            log: self.log.clone(),
            replay,
        }
    }

    fn flush(&mut self, events: &mut Vec<Delivery>) {
        if let Some(event) = self.pending.take() {
            events.push(self.delivery(event, false));
        }
    }

    fn overall(&self, done: u64) -> Option<Overall> {
        let total = self.overall_total?;
        let current = self.current.as_ref()?;
        // An unrecognised phase makes the remaining weights unknowable.
        if !self.view.phases.iter().any(|phase| phase.id == current.id) {
            return None;
        }
        let before: u64 = self
            .view
            .phases
            .iter()
            .filter(|phase| phase.unit == Unit::Bytes && self.completed.contains(phase.id))
            .map(|phase| phase.bytes.unwrap_or(0))
            .sum();
        let current = if current.unit == Unit::Bytes {
            done.min(current.bytes?)
        } else {
            0
        };
        Some(Overall {
            done: before + current,
            total,
        })
    }
}

struct EventProgress {
    shared: Arc<Shared>,
    id: JobId,
}

impl EventProgress {
    fn change(&self, change: impl FnOnce(&mut Running, &mut Vec<Delivery>)) {
        {
            let mut state = self.shared.lock();
            let Ok(run) = state.find_mut(&self.id) else {
                return;
            };
            if run.finished {
                return;
            }
            let mut events = Vec::new();
            change(run, &mut events);
            state.queue.extend(events);
        }
        self.shared.drain();
    }

    fn phase_at(&self, phase: PhaseId, now: Instant) {
        self.change(|run, events| {
            run.flush(events);
            if let Some(previous) = &run.current
                && previous.unit == Unit::Bytes
            {
                run.completed.insert(previous.id);
            }
            run.completed.remove(phase.0);
            let spec = run
                .view
                .phases
                .iter()
                .find(|spec| spec.id == phase.0)
                .cloned()
                .unwrap_or_else(|| {
                    run.log.line(
                        Level::Warn,
                        &format!("{} unplanned phase {}", run.view.job_id, phase.0),
                    );
                    PhaseSpec {
                        id: phase.0,
                        unit: Unit::None,
                        cancellable: false,
                        bytes: None,
                    }
                });
            run.view.phase = Some(phase.0);
            run.last_progress = None;
            run.last_sent = None;
            run.rate = Rate::new(
                now,
                if run.view.progress == ProgressScope::Job {
                    run.last_done
                } else {
                    0
                },
            );
            run.current = Some(spec.clone());
            run.stop_if_kept();
            events.push(run.delivery(phase_event(&spec), false));
        });
    }

    fn advance_at(&self, done: u64, total: u64, item: Option<&RelPath>, now: Instant) {
        self.change(|run, events| {
            let Some(phase) = &run.current else { return };
            if phase.unit == Unit::None {
                return;
            }
            let send = run
                .last_sent
                .is_none_or(|last| now.saturating_duration_since(last) >= PROGRESS_INTERVAL);
            run.last_done = done;
            let bytes_per_second = if phase.unit == Unit::Bytes {
                run.rate.observe(now, done, send)
            } else {
                None
            };
            let event = JobEvent::Progress {
                done,
                total,
                unit: phase.unit,
                item: item.map(|path| path.as_str().into()),
                bytes_per_second,
                overall: run.overall(done),
            };
            run.last_progress = Some(event.clone());
            if send {
                run.last_sent = Some(now);
                run.pending = None;
                events.push(run.delivery(event, false));
            } else {
                run.pending = Some(event);
            }
        });
    }

    fn finish(&self, end: JobEnd) {
        self.change(|run, events| {
            run.flush(events);
            run.finished = true;
            if let Some(
                JobResult::Installed { notices, .. }
                | JobResult::Updated { notices, .. }
                | JobResult::ExpansionInstalled { notices, .. }
                | JobResult::ExpansionRemoved { notices, .. }
                | JobResult::ExpansionSwitched { notices, .. }
                | JobResult::ExpansionChecked { notices, .. }
                | JobResult::ExpansionRecorded { notices, .. },
            ) = &end.result
            {
                for notice in notices {
                    events.push(run.delivery(
                        JobEvent::Notice {
                            notice: notice.clone(),
                        },
                        false,
                    ));
                }
            }
            events.push(run.delivery(
                JobEvent::Finished {
                    outcome: end.outcome,
                    changes: end.changes,
                    result: end.result,
                    error: if end.outcome == Outcome::Cancelled {
                        None
                    } else {
                        end.error
                    },
                },
                false,
            ));
        });
    }
}

impl Progress for EventProgress {
    fn phase(&self, phase: PhaseId) {
        self.phase_at(phase, Instant::now());
    }

    fn advance(&self, done: u64, total: u64, item: Option<&RelPath>) {
        self.advance_at(done, total, item, Instant::now());
    }

    fn hold(&self, hold: Hold) {
        self.change(|run, events| {
            let error = LauncherError::hold(hold);
            let resumes_when = hold.resumes_when();
            run.view.held = Some(HeldView {
                error: error.clone(),
                resumes_when,
            });
            run.stop_if_kept();
            events.push(run.delivery(
                JobEvent::Hold {
                    error,
                    resumes_when,
                },
                false,
            ));
        });
    }

    fn resumed(&self) {
        self.change(|run, events| {
            run.view.held = None;
            events.push(run.delivery(JobEvent::Resumed, false));
        });
    }
}

fn phase_event(spec: &PhaseSpec) -> JobEvent {
    JobEvent::Phase {
        id: spec.id,
        cancellable: spec.cancellable,
        unit: spec.unit,
    }
}

fn panicked(payload: Box<dyn Any + Send>) -> SessionError {
    let detail = payload
        .downcast_ref::<String>()
        .map(String::as_str)
        .or_else(|| payload.downcast_ref::<&str>().copied())
        .unwrap_or("job panicked with a non-text payload");
    SessionError::Panicked {
        detail: detail.into(),
    }
}

/// Rate samples are bounded by emitted progress, not the number of blocks read. A restarted
/// download resets its baseline so a count going backwards cannot wrap or invent throughput.
struct Rate {
    began: Instant,
    baseline: u64,
    previous: u64,
    samples: VecDeque<(Instant, u64)>,
}

impl Rate {
    fn new(now: Instant, baseline: u64) -> Self {
        Self {
            began: now,
            baseline,
            previous: baseline,
            samples: VecDeque::new(),
        }
    }

    fn observe(&mut self, now: Instant, done: u64, sample: bool) -> Option<u64> {
        if done < self.previous {
            self.baseline = done;
            self.samples.clear();
        }
        self.previous = done;
        while self
            .samples
            .front()
            .is_some_and(|(at, _)| now.saturating_duration_since(*at) >= RATE_WINDOW)
        {
            self.baseline = self.samples.pop_front().expect("sample exists").1;
        }
        if sample {
            self.samples.push_back((now, done));
        }
        (now.saturating_duration_since(self.began) >= RATE_WAIT)
            .then(|| done.saturating_sub(self.baseline) / RATE_WINDOW.as_secs())
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use std::sync::mpsc::{self, Receiver, Sender};

    use gdl_files::PAYLOAD_NAMES;
    use serde_json::{Value, json};
    use tempfile::TempDir;

    use super::*;

    /// Bounds every rendezvous, including a worker left waiting by a failed assertion.
    const WAIT: Duration = Duration::from_secs(5);
    /// Gives a failed assertion's worker time to leave its bounded rendezvous before cleanup.
    const CLEANUP_WAIT: Duration = Duration::from_secs(10);

    #[derive(Default)]
    struct Recorded(Mutex<Vec<JobEvent>>);

    impl JobSink for Recorded {
        fn send(&self, event: &JobEvent) {
            self.0.lock().unwrap().push(event.clone());
        }
    }

    impl Recorded {
        fn events(&self) -> Vec<JobEvent> {
            self.0.lock().unwrap().clone()
        }
    }

    struct Fixture {
        slot: Arc<JobSlot>,
        sink: Arc<Recorded>,
        log: Arc<LauncherLog>,
        _root: TempDir,
    }

    impl Fixture {
        fn new() -> Self {
            let root = tempfile::tempdir().unwrap();
            Self {
                slot: Arc::new(JobSlot::default()),
                sink: Arc::new(Recorded::default()),
                log: Arc::new(LauncherLog::new(root.path())),
                _root: root,
            }
        }

        fn start(&self, work: impl FnOnce(&Job<'_>) -> JobEnd + Send + 'static) -> JobId {
            self.slot
                .start(start(work), self.sink.clone(), self.log.clone())
                .unwrap()
        }

        /// A worker-free seam for exact timing checks: all production event handling is shared.
        fn progress(&self, phases: Vec<PhaseSpec>, scope: ProgressScope) -> EventProgress {
            let mut start = start(|_| succeeded());
            start.phases = phases;
            start.progress = scope;
            let run = Running::new(
                "j-1",
                &start,
                Cancel::default(),
                self.sink.clone(),
                self.log.clone(),
            );
            let started = run.delivery(run.started(), false);
            {
                let mut state = self.slot.shared.lock();
                state.running = Some(run);
                state.queue.push_back(started);
            }
            self.slot.shared.drain();
            EventProgress {
                shared: self.slot.shared.clone(),
                id: "j-1".into(),
            }
        }

        fn end(&self) -> Vec<JobEvent> {
            assert!(self.slot.wait_idle(WAIT));
            assert!(self.slot.running().is_none());
            self.sink.events()
        }

        /// The running work's request to stop, as the work looks at it.
        fn running_cancel(&self) -> Cancel {
            self.slot
                .shared
                .lock()
                .running
                .as_ref()
                .unwrap()
                .cancel
                .clone()
        }
    }

    impl Drop for Fixture {
        fn drop(&mut self) {
            if let Some(run) = self.slot.shared.lock().running.as_ref() {
                run.cancel.cancel();
            }
            // A fake progress seam has no waiting worker. Real workers use bounded receives.
            let _ = self.slot.wait_idle(CLEANUP_WAIT);
        }
    }

    fn phase(id: &'static str, unit: Unit, cancellable: bool, bytes: Option<u64>) -> PhaseSpec {
        PhaseSpec {
            id,
            unit,
            cancellable,
            bytes,
        }
    }

    fn phases() -> Vec<PhaseSpec> {
        vec![
            phase("download", Unit::Bytes, true, Some(100)),
            phase("stage", Unit::Bytes, true, Some(300)),
            phase("swap", Unit::None, false, None),
        ]
    }

    fn start(work: impl FnOnce(&Job<'_>) -> JobEnd + Send + 'static) -> JobStart {
        JobStart {
            kind: JobKind::Update,
            phases: phases(),
            progress: ProgressScope::Phase,
            work: Box::new(work),
        }
    }

    fn succeeded() -> JobEnd {
        JobEnd {
            outcome: Outcome::Succeeded,
            changes: ChangesView::None,
            result: None,
            error: None,
        }
    }

    fn installed() -> JobResult {
        JobResult::Installed {
            folder: r"C:\Games\Gauntlet".into(),
            version: "0.1.0".into(),
            notices: vec![
                Notice {
                    source: NoticeSource::Install,
                    rule: "notRecorded",
                    code: "io.failed",
                    args: BTreeMap::new(),
                    detail: Some("synthetic preference write refused".into()),
                },
                Notice {
                    source: NoticeSource::Install,
                    rule: "cleanupLeft",
                    code: "io.failed",
                    args: BTreeMap::new(),
                    detail: Some("synthetic cleanup refused".into()),
                },
            ],
        }
    }

    fn recovered() -> JobResult {
        use crate::view::recovery::{
            ExpansionRecoveryView, InstallRecoveryView, RecoveredView, UpdateRecoveryView,
        };

        JobResult::Recovered {
            folder: r"C:\Games\Gauntlet".into(),
            recovered: Box::new(RecoveredView {
                install: InstallRecoveryView::Nothing,
                update: UpdateRecoveryView::RolledBack {
                    kept: vec!["user-notes.txt".into()],
                    launcher_restored: true,
                },
                n64: ExpansionRecoveryView::Nothing,
                dreamcast: ExpansionRecoveryView::Nothing,
                swept: vec![".gdl-update-old".into()],
                left: vec![".gdl-update-left".into()],
                worth_telling: true,
            }),
            hand_over: true,
        }
    }

    fn counts(events: &[JobEvent]) -> Vec<(u64, u64, Option<Overall>)> {
        events
            .iter()
            .filter_map(|event| match event {
                JobEvent::Progress {
                    done,
                    total,
                    overall,
                    ..
                } => Some((*done, *total, *overall)),
                _ => None,
            })
            .collect()
    }

    fn receive<T>(from: &Receiver<T>) -> T {
        from.recv_timeout(WAIT).expect("worker rendezvous")
    }

    #[test]
    fn progress_is_throttled_and_the_phase_s_last_count_is_sent() {
        let fixture = Fixture::new();
        let progress = fixture.progress(phases(), ProgressScope::Phase);
        let began = Instant::now();
        progress.phase_at(PhaseId("download"), began);
        let item = RelPath::parse("data/settings.json", &PAYLOAD_NAMES).unwrap();
        progress.advance_at(10, 100, Some(&item), began);
        progress.advance_at(20, 100, None, began + PROGRESS_INTERVAL / 2);
        assert_eq!(counts(&fixture.sink.events()).len(), 1);
        progress.advance_at(30, 100, None, began + PROGRESS_INTERVAL);
        progress.advance_at(40, 100, Some(&item), began + PROGRESS_INTERVAL);
        progress.phase_at(PhaseId("stage"), began + PROGRESS_INTERVAL);
        let events = fixture.sink.events();
        assert!(
            matches!(&events[2], JobEvent::Progress { item: Some(value), .. } if value == item.as_str())
        );
        assert!(matches!(events[4], JobEvent::Progress { done: 40, .. }));
        assert!(matches!(events[5], JobEvent::Phase { id: "stage", .. }));
        assert_eq!(
            counts(&events)
                .iter()
                .map(|value| value.0)
                .collect::<Vec<_>>(),
            [10, 30, 40]
        );
        progress.advance_at(1, 300, None, began + PROGRESS_INTERVAL);
        progress.advance_at(2, 300, None, began + PROGRESS_INTERVAL);
        progress.finish(succeeded());
        let events = fixture.end();
        assert!(matches!(
            events[events.len() - 2],
            JobEvent::Progress { done: 2, .. }
        ));
        assert!(matches!(events.last(), Some(JobEvent::Finished { .. })));
    }

    #[test]
    fn successful_install_flushes_progress_then_notices_then_its_result() {
        let fixture = Fixture::new();
        let progress = fixture.progress(
            vec![phase("copyDiscFiles", Unit::Bytes, true, Some(100))],
            ProgressScope::Job,
        );
        let began = Instant::now();
        progress.phase_at(PhaseId("copyDiscFiles"), began);
        progress.advance_at(50, 100, None, began);
        progress.advance_at(100, 100, None, began);
        assert_eq!(counts(&fixture.sink.events()), [(50, 100, None)]);
        let result = installed();
        let JobResult::Installed { notices, .. } = &result else {
            unreachable!()
        };
        progress.finish(JobEnd {
            outcome: Outcome::Succeeded,
            changes: ChangesView::Committed,
            result: Some(result.clone()),
            error: None,
        });
        let events = fixture.end();
        assert!(matches!(
            events[events.len() - 4],
            JobEvent::Progress {
                done: 100,
                total: 100,
                ..
            }
        ));
        assert_eq!(
            &events[events.len() - 3..],
            &[
                JobEvent::Notice {
                    notice: notices[0].clone()
                },
                JobEvent::Notice {
                    notice: notices[1].clone()
                },
                JobEvent::Finished {
                    outcome: Outcome::Succeeded,
                    changes: ChangesView::Committed,
                    result: Some(result),
                    error: None
                }
            ]
        );
        let lines = fixture.log.tail(100);
        assert_eq!(lines.len(), events.len());
        for (line, event) in lines.iter().zip(&events) {
            assert!(line.ends_with(&serde_json::to_string(event).unwrap()));
        }
        progress.advance_at(101, 100, None, began + PROGRESS_INTERVAL);
        progress.finish(succeeded());
        assert_eq!(fixture.sink.events(), events);
    }

    #[test]
    fn an_update_sends_its_notices_before_its_terminal_result() {
        let fixture = Fixture::new();
        let result = crate::view::update::tests::updated();
        let JobResult::Updated { notices, .. } = &result else {
            unreachable!()
        };
        let notices = notices.clone();
        let expected = result.clone();
        fixture.start(move |job| {
            job.progress.phase(PhaseId("swap"));
            JobEnd {
                outcome: Outcome::Succeeded,
                changes: ChangesView::Committed,
                result: Some(result),
                error: None,
            }
        });
        let events = fixture.end();
        assert_eq!(
            &events[events.len() - 3..],
            &[
                JobEvent::Notice {
                    notice: notices[0].clone()
                },
                JobEvent::Notice {
                    notice: notices[1].clone()
                },
                JobEvent::Finished {
                    outcome: Outcome::Succeeded,
                    changes: ChangesView::Committed,
                    result: Some(expected),
                    error: None,
                },
            ],
        );
    }

    #[test]
    fn every_expansion_result_flushes_progress_then_notices_then_finished() {
        let results = crate::view::expansion::tests::results();
        assert_eq!(results.len(), 5);
        for result in results {
            let notices = match &result {
                JobResult::ExpansionInstalled { notices, .. }
                | JobResult::ExpansionRemoved { notices, .. }
                | JobResult::ExpansionSwitched { notices, .. }
                | JobResult::ExpansionChecked { notices, .. }
                | JobResult::ExpansionRecorded { notices, .. } => notices.clone(),
                _ => panic!("expected an expansion result"),
            };
            assert_eq!(notices.len(), 2);
            let fixture = Fixture::new();
            let progress = fixture.progress(
                vec![phase("verify", Unit::Bytes, true, None)],
                ProgressScope::Phase,
            );
            let now = Instant::now();
            progress.phase_at(PhaseId("verify"), now);
            progress.advance_at(50, 100, None, now);
            progress.advance_at(100, 100, None, now);
            assert_eq!(counts(&fixture.sink.events()), [(50, 100, None)]);
            progress.finish(JobEnd {
                outcome: Outcome::Succeeded,
                changes: ChangesView::Committed,
                result: Some(result.clone()),
                error: None,
            });
            let events = fixture.end();
            assert_eq!(
                &events[events.len() - 4..],
                &[
                    JobEvent::Progress {
                        done: 100,
                        total: 100,
                        unit: Unit::Bytes,
                        item: None,
                        bytes_per_second: None,
                        overall: None,
                    },
                    JobEvent::Notice {
                        notice: notices[0].clone()
                    },
                    JobEvent::Notice {
                        notice: notices[1].clone()
                    },
                    JobEvent::Finished {
                        outcome: Outcome::Succeeded,
                        changes: ChangesView::Committed,
                        result: Some(result),
                        error: None,
                    },
                ],
            );
            let lines = fixture.log.tail(100);
            assert_eq!(lines.len(), events.len());
            for (line, event) in lines.iter().zip(&events) {
                assert!(line.ends_with(&serde_json::to_string(event).unwrap()));
            }
            progress.finish(succeeded());
            assert_eq!(fixture.sink.events(), events);
        }
    }

    #[test]
    fn a_refused_keep_still_sends_the_recorded_check_s_notices() {
        use gdl_extract::Expansion;
        use gdl_install::Changes;
        use gdl_install::expansions::{ExpansionError, ExpansionFailure};

        let result = crate::view::expansion::tests::results()
            .into_iter()
            .find(|result| matches!(result, JobResult::ExpansionChecked { .. }))
            .unwrap();
        let JobResult::ExpansionChecked {
            notices, checked, ..
        } = &result
        else {
            unreachable!()
        };
        assert!(checked.recorded);
        let notices = notices.clone();
        let failure = ExpansionFailure {
            error: ExpansionError::Taken {
                path: "/synthetic/retired/tree".into(),
            },
            changes: Changes::RolledBack,
            checked: None,
        };
        let error = LauncherError::expansion(&failure, Expansion::N64);
        let fixture = Fixture::new();
        let expected_result = result.clone();
        let expected_error = error.clone();
        fixture.start(move |_| JobEnd {
            outcome: Outcome::Failed,
            changes: ChangesView::RolledBack,
            result: Some(result),
            error: Some(error),
        });
        let events = fixture.end();
        assert_eq!(
            &events[1..],
            &[
                JobEvent::Notice {
                    notice: notices[0].clone()
                },
                JobEvent::Notice {
                    notice: notices[1].clone()
                },
                JobEvent::Finished {
                    outcome: Outcome::Failed,
                    changes: ChangesView::RolledBack,
                    result: Some(expected_result),
                    error: Some(expected_error),
                },
            ],
        );
    }

    #[test]
    fn recovery_result_keeps_the_handover_and_recovery_outcomes() {
        let fixture = Fixture::new();
        fixture.start(|_| JobEnd {
            outcome: Outcome::Succeeded,
            changes: ChangesView::Committed,
            result: Some(recovered()),
            error: None,
        });
        let events = fixture.end();
        assert_eq!(events.len(), 2);
        let finished = serde_json::to_value(events.last().unwrap()).unwrap();
        assert_eq!(
            finished,
            json!({
                "kind": "finished",
                "outcome": "succeeded",
                "changes": "committed",
                "result": {
                    "kind": "recovered",
                    "folder": r"C:\Games\Gauntlet",
                    "recovered": {
                        "install": {"kind": "nothing"},
                        "update": {
                            "kind": "rolledBack",
                            "kept": ["user-notes.txt"],
                            "launcherRestored": true
                        },
                        "n64": {"kind": "nothing"},
                        "dreamcast": {"kind": "nothing"},
                        "swept": [".gdl-update-old"],
                        "left": [".gdl-update-left"],
                        "worthTelling": true
                    },
                    "handOver": true
                }
            })
        );
    }

    #[test]
    fn the_overall_share_weighs_each_phase_by_its_bytes() {
        let fixture = Fixture::new();
        let mut specs = phases();
        specs.insert(1, phase("verify", Unit::Files, true, None));
        let progress = fixture.progress(specs, ProgressScope::Phase);
        let now = Instant::now();
        progress.phase_at(PhaseId("download"), now);
        progress.advance_at(150, 200, None, now);
        progress.phase_at(PhaseId("verify"), now);
        progress.advance_at(1, 2, None, now);
        progress.phase_at(PhaseId("stage"), now);
        progress.advance_at(150, 300, None, now);
        progress.advance_at(500, 600, None, now + PROGRESS_INTERVAL);
        progress.phase_at(PhaseId("swap"), now);
        progress.advance_at(1, 1, None, now);
        progress.finish(succeeded());
        let counts = counts(&fixture.end());
        assert_eq!(
            counts
                .iter()
                .map(|value| value.2.unwrap())
                .collect::<Vec<_>>(),
            [
                Overall {
                    done: 100,
                    total: 400
                },
                Overall {
                    done: 100,
                    total: 400
                },
                Overall {
                    done: 250,
                    total: 400
                },
                Overall {
                    done: 400,
                    total: 400
                },
            ]
        );
        assert_eq!((counts[0].0, counts[0].1), (150, 200));
    }

    #[test]
    fn no_overall_share_when_a_byte_phase_names_no_bytes() {
        let mut unknown = phases();
        unknown[1].bytes = None;
        let overflow = vec![
            phase("download", Unit::Bytes, true, Some(u64::MAX)),
            phase("stage", Unit::Bytes, true, Some(1)),
        ];
        for (specs, scope) in [
            (unknown, ProgressScope::Phase),
            (phases(), ProgressScope::Job),
            (overflow, ProgressScope::Phase),
        ] {
            let fixture = Fixture::new();
            let progress = fixture.progress(specs, scope);
            progress.phase(PhaseId("download"));
            progress.advance(1, 10, None);
            progress.finish(succeeded());
            assert_eq!(counts(&fixture.end()), [(1, 10, None)]);
        }
    }

    #[test]
    fn retry_counts_and_zero_byte_plans_are_kept_without_double_counting() {
        let fixture = Fixture::new();
        let progress = fixture.progress(
            vec![
                phase("download", Unit::Bytes, true, Some(0)),
                phase("stage", Unit::Bytes, true, Some(20)),
            ],
            ProgressScope::Phase,
        );
        let now = Instant::now();
        progress.phase_at(PhaseId("download"), now);
        progress.advance_at(0, 0, None, now);
        progress.phase_at(PhaseId("stage"), now);
        progress.advance_at(15, 20, None, now);
        progress.advance_at(2, 20, None, now + PROGRESS_INTERVAL);
        progress.phase_at(PhaseId("stage"), now + PROGRESS_INTERVAL);
        progress.advance_at(1, 20, None, now + PROGRESS_INTERVAL);
        progress.finish(succeeded());
        assert_eq!(
            counts(&fixture.end())
                .iter()
                .map(|value| value.2.unwrap().done)
                .collect::<Vec<_>>(),
            [0, 15, 2, 1]
        );
    }

    #[test]
    fn a_byte_rate_waits_three_seconds_and_uses_five_seconds_of_counts() {
        let now = Instant::now();
        let mut rate = Rate::new(now, 100);
        assert_eq!(rate.observe(now, 100, true), None);
        assert_eq!(
            rate.observe(now + RATE_WAIT - Duration::from_nanos(1), 200, true),
            None
        );
        assert_eq!(rate.observe(now + RATE_WAIT, 300, true), Some(40));
        assert_eq!(rate.observe(now + RATE_WINDOW, 600, true), Some(100));
        assert_eq!(
            rate.observe(now + RATE_WINDOW + RATE_WAIT, 900, true),
            Some(120)
        );
        assert_eq!(
            rate.observe(now + RATE_WINDOW + RATE_WAIT, 10, true),
            Some(0)
        );
        assert_eq!(
            rate.observe(now + RATE_WINDOW + RATE_WAIT + PROGRESS_INTERVAL, 20, true),
            Some(2)
        );
        // Per-block reports in one interval cannot make the sampling queue grow without bound.
        for done in 20..10_000 {
            rate.observe(
                now + RATE_WINDOW + RATE_WAIT + PROGRESS_INTERVAL,
                done,
                false,
            );
        }
        assert_eq!(rate.samples.len(), 2);
    }

    #[test]
    fn rates_are_bytes_only_and_a_job_total_does_not_count_earlier_phases_again() {
        for scope in [ProgressScope::Job, ProgressScope::Phase] {
            let fixture = Fixture::new();
            let mut specs = phases();
            specs.push(phase("verify", Unit::Files, true, None));
            let progress = fixture.progress(specs, scope);
            let now = Instant::now();
            progress.phase_at(PhaseId("download"), now);
            progress.advance_at(100, 400, None, now);
            progress.phase_at(PhaseId("stage"), now);
            progress.advance_at(150, 400, None, now + RATE_WAIT);
            progress.phase_at(PhaseId("verify"), now);
            progress.advance_at(50, 100, None, now + RATE_WAIT);
            progress.finish(succeeded());
            let events = fixture.end();
            let rates: Vec<_> = events
                .iter()
                .filter_map(|event| match event {
                    JobEvent::Progress {
                        bytes_per_second, ..
                    } => Some(*bytes_per_second),
                    _ => None,
                })
                .collect();
            assert_eq!(
                rates,
                [
                    None,
                    Some(if scope == ProgressScope::Job { 10 } else { 30 }),
                    None
                ]
            );
        }
    }

    #[test]
    fn a_hold_and_resume_are_sent_at_once_with_resumes_when() {
        let fixture = Fixture::new();
        let progress = fixture.progress(phases(), ProgressScope::Phase);
        progress.phase(PhaseId("download"));
        progress.advance(1, 100, None);
        for (hold, code, resumes_when) in [
            (Hold::GameRunning, "game.running", "gameClosed"),
            (Hold::LockBusy, "lock.busy", "lockFree"),
        ] {
            progress.hold(hold);
            assert!(
                matches!(fixture.sink.events().last(), Some(JobEvent::Hold { error, resumes_when: actual }) if error.code == code && *actual == resumes_when)
            );
            assert_eq!(
                fixture.slot.running().unwrap().held.unwrap().resumes_when,
                resumes_when
            );
            progress.resumed();
            assert_eq!(fixture.sink.events().last(), Some(&JobEvent::Resumed));
            assert!(fixture.slot.running().unwrap().held.is_none());
        }
        progress.hold(Hold::LockBusy);
        progress.finish(JobEnd {
            outcome: Outcome::Cancelled,
            changes: ChangesView::Kept,
            result: None,
            error: Some(LauncherError::session(&SessionError::JobRunning)),
        });
        assert!(matches!(
            fixture.end().last(),
            Some(JobEvent::Finished {
                outcome: Outcome::Cancelled,
                error: None,
                ..
            })
        ));
    }

    #[test]
    fn a_cancel_is_refused_past_the_commit_point_and_taken_during_a_hold() {
        for hold in [Hold::GameRunning, Hold::LockBusy] {
            let fixture = Fixture::new();
            let (sent, received) = mpsc::channel();
            let (resume, continue_work) = mpsc::channel();
            let id = fixture.start(move |job| {
                job.progress.phase(PhaseId("swap"));
                sent.send(0).unwrap();
                receive(&continue_work);
                assert!(!job.cancel.is_cancelled());
                job.progress.hold(hold);
                sent.send(1).unwrap();
                receive(&continue_work);
                assert!(job.cancel.is_cancelled());
                JobEnd {
                    outcome: Outcome::Cancelled,
                    changes: ChangesView::Kept,
                    result: None,
                    error: None,
                }
            });
            assert_eq!(receive(&received), 0);
            assert!(!fixture.slot.cancel(&id).unwrap());
            resume.send(()).unwrap();
            assert_eq!(receive(&received), 1);
            assert!(fixture.slot.cancel(&id).unwrap());
            resume.send(()).unwrap();
            assert!(matches!(
                fixture.end().last(),
                Some(JobEvent::Finished {
                    outcome: Outcome::Cancelled,
                    ..
                })
            ));
        }
    }

    #[test]
    fn a_cancel_kept_until_permitted_reaches_the_first_cancellable_phase_or_hold() {
        use crate::plans::update_phases;

        for by_hold in [false, true] {
            let fixture = Fixture::new();
            let progress = fixture.progress(update_phases(true), ProgressScope::Phase);
            let cancel = fixture.running_cancel();
            // Before the work tells a phase or a hold, a cancel is refused; one that waits is kept.
            assert!(!fixture.slot.cancel("j-1").unwrap());
            fixture.slot.cancel_when_permitted("j-1").unwrap();
            assert!(!cancel.is_cancelled(), "{by_hold}");
            // A phase that may not be cancelled keeps it waiting.
            progress.phase(gdl_install::RECOVER_UPDATE);
            assert!(!cancel.is_cancelled(), "{by_hold}");
            if by_hold {
                progress.hold(Hold::LockBusy);
            } else {
                progress.phase(gdl_install::DOWNLOAD);
            }
            assert!(cancel.is_cancelled(), "{by_hold}");
            progress.finish(JobEnd {
                outcome: Outcome::Cancelled,
                changes: ChangesView::Kept,
                result: None,
                error: None,
            });
            assert!(matches!(
                fixture.end().last(),
                Some(JobEvent::Finished {
                    outcome: Outcome::Cancelled,
                    ..
                })
            ));
        }
    }

    #[test]
    fn a_cancel_kept_until_permitted_stops_at_once_where_permitted_and_never_past_the_commit() {
        for held in [false, true] {
            let fixture = Fixture::new();
            let progress = fixture.progress(phases(), ProgressScope::Phase);
            let cancel = fixture.running_cancel();
            if held {
                progress.phase(PhaseId("swap"));
                progress.hold(Hold::GameRunning);
            } else {
                progress.phase(PhaseId("download"));
            }
            fixture.slot.cancel_when_permitted("j-1").unwrap();
            assert!(cancel.is_cancelled(), "{held}");
            progress.finish(succeeded());
            fixture.end();
        }
        // Past the commit point the request stays kept and the work goes through.
        let fixture = Fixture::new();
        let progress = fixture.progress(phases(), ProgressScope::Phase);
        let cancel = fixture.running_cancel();
        progress.phase(PhaseId("swap"));
        fixture.slot.cancel_when_permitted("j-1").unwrap();
        assert!(!cancel.is_cancelled());
        progress.finish(succeeded());
        assert!(matches!(
            fixture.end().last(),
            Some(JobEvent::Finished {
                outcome: Outcome::Succeeded,
                ..
            })
        ));
        assert!(matches!(
            fixture.slot.cancel_when_permitted("j-1"),
            Err(SessionError::JobUnknown { .. })
        ));
    }

    #[test]
    fn expansion_cancel_gates_follow_the_read_and_commit_boundaries() {
        use crate::plans::{expansion_change_phases, expansion_phases};
        use gdl_extract::Expansion;
        use gdl_install::expansions::{ChangeRequest, TreeName};

        let mut cases: Vec<_> = Expansion::ALL.into_iter().map(expansion_phases).collect();
        cases.extend(
            [
                ChangeRequest::Remove,
                ChangeRequest::Keep(TreeName::On),
                ChangeRequest::Enable(false),
                ChangeRequest::Check(None),
                ChangeRequest::Adopt,
                ChangeRequest::Forget,
            ]
            .into_iter()
            .map(expansion_change_phases),
        );
        for phases in cases {
            for phase in &phases {
                let fixture = Fixture::new();
                let progress = fixture.progress(phases.clone(), ProgressScope::Phase);
                assert!(!fixture.slot.cancel("j-1").unwrap());
                progress.phase(PhaseId(phase.id));
                assert_eq!(
                    fixture.slot.cancel("j-1").unwrap(),
                    phase.cancellable,
                    "{}",
                    phase.id
                );
                if !phase.cancellable {
                    let cancel = fixture
                        .slot
                        .shared
                        .lock()
                        .running
                        .as_ref()
                        .unwrap()
                        .cancel
                        .clone();
                    assert!(!cancel.is_cancelled());
                    progress.hold(Hold::LockBusy);
                    assert!(fixture.slot.cancel("j-1").unwrap());
                    assert!(cancel.is_cancelled());
                    progress.resumed();
                    assert!(!fixture.slot.cancel("j-1").unwrap());
                }
                progress.finish(succeeded());
                fixture.end();
                assert!(
                    fixture
                        .log
                        .tail(100)
                        .iter()
                        .all(|line| !line.contains("unplanned phase"))
                );
            }
        }
    }

    #[test]
    fn a_keep_that_finds_one_tree_finishes_before_its_cancellable_read() {
        use crate::plans::expansion_change_phases;
        use gdl_install::expansions::{ChangeRequest, TreeName};

        let fixture = Fixture::new();
        let progress = fixture.progress(
            expansion_change_phases(ChangeRequest::Keep(TreeName::On)),
            ProgressScope::Phase,
        );
        assert!(!fixture.slot.cancel("j-1").unwrap());
        progress.phase(PhaseId("checkInstalled"));
        assert!(!fixture.slot.cancel("j-1").unwrap());
        progress.finish(succeeded());
        let events = fixture.end();
        assert!(matches!(
            events.as_slice(),
            [
                JobEvent::Started { .. },
                JobEvent::Phase {
                    id: "checkInstalled",
                    cancellable: false,
                    unit: Unit::None
                },
                JobEvent::Finished {
                    outcome: Outcome::Succeeded,
                    changes: ChangesView::None,
                    ..
                },
            ]
        ));
        assert!(
            fixture
                .log
                .tail(100)
                .iter()
                .all(|line| !line.contains("unplanned phase"))
        );
    }

    #[test]
    fn cancellation_reaches_the_worker_and_a_new_worker_has_its_own_token() {
        let fixture = Fixture::new();
        let (sent, ready) = mpsc::channel();
        let (resume, continue_work) = mpsc::channel();
        let id = fixture.start(move |job| {
            job.progress.phase(PhaseId("download"));
            sent.send(()).unwrap();
            receive(&continue_work);
            assert!(job.cancel.check().is_err());
            JobEnd {
                outcome: Outcome::Cancelled,
                changes: ChangesView::RolledBack,
                result: None,
                error: None,
            }
        });
        receive(&ready);
        assert!(fixture.slot.cancel(&id).unwrap());
        resume.send(()).unwrap();
        assert!(matches!(
            fixture.end().last(),
            Some(JobEvent::Finished {
                outcome: Outcome::Cancelled,
                ..
            })
        ));
        let next = fixture.start(|job| {
            assert!(!job.cancel.is_cancelled());
            succeeded()
        });
        assert_ne!(id, next);
        assert!(matches!(
            fixture.end().last(),
            Some(JobEvent::Finished {
                outcome: Outcome::Succeeded,
                error: None,
                ..
            })
        ));
    }

    #[test]
    fn a_panic_ends_the_job_failed_as_internal() {
        let fixture = Fixture::new();
        let id = fixture.start(|job| {
            job.progress.phase(PhaseId("download"));
            job.progress.advance(1, 100, None);
            job.progress.advance(2, 100, None);
            panic!("synthetic worker panic");
        });
        let events = fixture.end();
        assert!(matches!(events.first(), Some(JobEvent::Started { job_id, .. }) if job_id == &id));
        assert_eq!(
            events
                .iter()
                .filter(|event| matches!(event, JobEvent::Finished { .. }))
                .count(),
            1
        );
        assert!(
            matches!(events.last(), Some(JobEvent::Finished { outcome: Outcome::Failed, changes: ChangesView::Kept, error: Some(error), .. }) if error.code == "internal" && error.rule == "panicked" && error.changes == Some(ChangesView::Kept) && error.detail.contains("synthetic worker panic"))
        );
        assert!(matches!(
            events[events.len() - 2],
            JobEvent::Progress { done: 2, .. }
        ));
        fixture.start(|_| std::panic::panic_any(42u8));
        let events = fixture.end();
        assert!(
            matches!(events.last(), Some(JobEvent::Finished { error: Some(error), .. }) if error.detail.contains("non-text payload"))
        );
    }

    #[test]
    fn a_second_job_is_refused_while_one_runs() {
        let fixture = Fixture::new();
        let (resume, continue_work) = mpsc::channel();
        let id = fixture.start(move |_| {
            receive(&continue_work);
            succeeded()
        });
        assert!(!fixture.slot.wait_idle(Duration::ZERO));
        assert!(matches!(
            fixture.slot.start(
                start(|_| panic!("second worker ran")),
                fixture.sink.clone(),
                fixture.log.clone()
            ),
            Err(SessionError::JobRunning)
        ));
        for unknown in ["", "j-0", "other"] {
            assert!(
                matches!(fixture.slot.cancel(unknown), Err(SessionError::JobUnknown { job }) if job == unknown)
            );
            assert!(
                matches!(fixture.slot.attach(unknown, fixture.sink.clone()), Err(SessionError::JobUnknown { job }) if job == unknown)
            );
        }
        resume.send(()).unwrap();
        fixture.end();
        assert!(matches!(
            fixture.slot.cancel(&id),
            Err(SessionError::JobUnknown { .. })
        ));
        fixture.start(|_| succeeded());
        fixture.end();
    }

    #[test]
    fn a_reattached_sink_gets_the_job_so_far() {
        let fixture = Fixture::new();
        let progress = fixture.progress(phases(), ProgressScope::Phase);
        let now = Instant::now();
        progress.phase_at(PhaseId("download"), now);
        progress.advance_at(1, 100, None, now);
        progress.advance_at(2, 100, None, now);
        progress.hold(Hold::LockBusy);
        let old = fixture.sink.events();
        let next = Arc::new(Recorded::default());
        assert!(fixture.slot.attach("j-1", next.clone()).unwrap());
        let events = next.events();
        assert!(matches!(
            events.as_slice(),
            [
                JobEvent::Started { .. },
                JobEvent::Phase { id: "download", .. },
                JobEvent::Progress { done: 2, .. },
                JobEvent::Hold {
                    resumes_when: "lockFree",
                    ..
                }
            ]
        ));
        progress.resumed();
        progress.phase_at(PhaseId("stage"), now);
        assert_eq!(fixture.sink.events(), old);
        let newest = Arc::new(Recorded::default());
        fixture.slot.attach("j-1", newest.clone()).unwrap();
        assert!(matches!(
            newest.events().as_slice(),
            [
                JobEvent::Started { .. },
                JobEvent::Phase { id: "stage", .. }
            ]
        ));
        progress.advance_at(3, 300, None, now);
        progress.finish(succeeded());
        fixture.end();
        assert!(matches!(
            newest.events().last(),
            Some(JobEvent::Finished { .. })
        ));
        // Replayed events are logged too, so the log records what every attached page received.
        let lines = fixture.log.tail(100);
        assert_eq!(
            lines
                .iter()
                .filter(|line| line.contains("\"kind\":\"started\""))
                .count(),
            3
        );
    }

    #[test]
    fn an_unplanned_phase_is_logged_and_can_only_be_cancelled_while_held() {
        let fixture = Fixture::new();
        let progress = fixture.progress(phases(), ProgressScope::Phase);
        progress.phase(PhaseId("unknown"));
        progress.advance(1, 10, None);
        assert!(!fixture.slot.cancel("j-1").unwrap());
        assert!(matches!(
            fixture.sink.events().last(),
            Some(JobEvent::Phase {
                id: "unknown",
                cancellable: false,
                unit: Unit::None
            })
        ));
        assert!(
            fixture
                .log
                .tail(100)
                .iter()
                .any(|line| line.contains("unplanned phase unknown"))
        );
        progress.hold(Hold::GameRunning);
        assert!(fixture.slot.cancel("j-1").unwrap());
        progress.finish(succeeded());
        fixture.end();
    }

    #[test]
    fn the_thread_is_named_by_its_kind() {
        for (kind, name) in [
            (JobKind::Install, "job-install"),
            (JobKind::Recover, "job-recover"),
            (JobKind::Update, "job-update"),
            (JobKind::ExpansionInstall, "job-expansion-install"),
            (JobKind::ExpansionRemove, "job-expansion-remove"),
            (JobKind::ExpansionToggle, "job-expansion-toggle"),
            (JobKind::ExpansionAdopt, "job-expansion-adopt"),
            (JobKind::Verify, "job-verify"),
            (JobKind::ExpansionForget, "job-expansion-forget"),
        ] {
            let fixture = Fixture::new();
            let (sent, received) = mpsc::channel();
            let mut start = start(move |_| {
                sent.send((
                    thread::current().id(),
                    thread::current().name().map(str::to_owned),
                ))
                .unwrap();
                succeeded()
            });
            start.kind = kind;
            fixture
                .slot
                .start(start, fixture.sink.clone(), fixture.log.clone())
                .unwrap();
            let (worker, named) = receive(&received);
            assert_ne!(worker, thread::current().id());
            assert_eq!(named.as_deref(), Some(name));
            fixture.end();
        }
    }

    struct FinishingSink {
        slot: Arc<JobSlot>,
        observed: Sender<(bool, bool, bool)>,
        proceed: Mutex<Receiver<()>>,
    }

    impl JobSink for FinishingSink {
        fn send(&self, event: &JobEvent) {
            if matches!(event, JobEvent::Finished { .. }) {
                let view = self.slot.running().unwrap();
                let cancelled = self.slot.cancel(&view.job_id).unwrap();
                let attached = self
                    .slot
                    .attach(&view.job_id, Arc::new(Recorded::default()))
                    .unwrap();
                self.observed
                    .send((cancelled, attached, self.slot.wait_idle(Duration::ZERO)))
                    .unwrap();
                receive(&self.proceed.lock().unwrap());
            }
        }
    }

    #[test]
    fn callbacks_can_read_the_slot_and_idle_waits_for_finished_delivery() {
        let fixture = Fixture::new();
        let (observed, ready) = mpsc::channel();
        let (resume, proceed) = mpsc::channel();
        let sink = Arc::new(FinishingSink {
            slot: fixture.slot.clone(),
            observed,
            proceed: Mutex::new(proceed),
        });
        fixture
            .slot
            .start(start(|_| succeeded()), sink, fixture.log.clone())
            .unwrap();
        assert_eq!(receive(&ready), (false, false, false));
        assert!(!fixture.slot.wait_idle(Duration::ZERO));
        assert!(matches!(
            fixture.slot.start(
                start(|_| succeeded()),
                fixture.sink.clone(),
                fixture.log.clone()
            ),
            Err(SessionError::JobRunning)
        ));
        resume.send(()).unwrap();
        fixture.end();
    }

    struct ReattachingSink {
        slot: Arc<JobSlot>,
        next: Arc<Recorded>,
    }

    impl JobSink for ReattachingSink {
        fn send(&self, event: &JobEvent) {
            if let JobEvent::Started { job_id, .. } = event {
                assert!(self.slot.attach(job_id, self.next.clone()).unwrap());
            }
        }
    }

    #[test]
    fn an_attach_from_a_callback_is_ordered_before_later_work() {
        let fixture = Fixture::new();
        let next = Arc::new(Recorded::default());
        let sink = Arc::new(ReattachingSink {
            slot: fixture.slot.clone(),
            next: next.clone(),
        });
        fixture
            .slot
            .start(
                start(|job| {
                    job.progress.phase(PhaseId("download"));
                    succeeded()
                }),
                sink,
                fixture.log.clone(),
            )
            .unwrap();
        fixture.end();
        assert!(matches!(
            next.events().as_slice(),
            [
                JobEvent::Started { .. },
                JobEvent::Phase { .. },
                JobEvent::Finished { .. }
            ]
        ));
    }

    struct PanickingSink;

    impl JobSink for PanickingSink {
        fn send(&self, _: &JobEvent) {
            panic!("synthetic channel failure");
        }
    }

    #[test]
    fn a_panicking_sink_is_logged_once_and_cannot_strand_the_worker() {
        let fixture = Fixture::new();
        fixture
            .slot
            .start(
                start(|job| {
                    job.progress.phase(PhaseId("download"));
                    succeeded()
                }),
                Arc::new(PanickingSink),
                fixture.log.clone(),
            )
            .unwrap();
        fixture.end();
        let lines = fixture.log.tail(100);
        assert_eq!(
            lines
                .iter()
                .filter(|line| line.contains("event sink panicked"))
                .count(),
            1
        );
        assert!(
            lines
                .iter()
                .any(|line| line.contains("\"outcome\":\"succeeded\""))
        );
    }

    #[test]
    fn every_event_is_logged() {
        let fixture = Fixture::new();
        fixture.start(|job| {
            job.progress.phase(PhaseId("download"));
            job.progress.advance(10, 100, None);
            job.progress.hold(Hold::LockBusy);
            job.progress.resumed();
            succeeded()
        });
        let events = fixture.end();
        let lines = fixture.log.tail(100);
        assert_eq!(lines.len(), events.len());
        for (line, event) in lines.iter().zip(events) {
            assert!(
                line.ends_with(&serde_json::to_string(&event).unwrap()),
                "{line}"
            );
        }
    }

    /// The event examples shared by the complete IPC golden and the event-specific shape test.
    pub(crate) fn event_shapes() -> Value {
        let hold = LauncherError::hold(Hold::LockBusy);
        let mut failure = LauncherError::session(&SessionError::Panicked {
            detail: "synthetic panic".into(),
        });
        failure.changes = Some(ChangesView::Kept);
        let notice = Notice {
            source: NoticeSource::Install,
            rule: "cleanupLeft",
            code: "io.failed",
            args: BTreeMap::new(),
            detail: Some("synthetic cleanup refused".into()),
        };
        json!({
            "started": JobEvent::Started { job_id: "j-1".into(), job: JobKind::Update, progress: ProgressScope::Phase, phases: phases() },
            "phase": JobEvent::Phase { id: "download", cancellable: true, unit: Unit::Bytes },
            "progress": JobEvent::Progress { done: 50, total: 100, unit: Unit::Bytes, item: Some("data/settings.json".into()), bytes_per_second: Some(10), overall: Some(Overall { done: 50, total: 400 }) },
            "notice": JobEvent::Notice { notice },
            "hold": JobEvent::Hold { error: hold, resumes_when: "lockFree" },
            "resumed": JobEvent::Resumed,
            "finished": JobEvent::Finished { outcome: Outcome::Failed, changes: ChangesView::Kept, result: None, error: Some(failure) },
            "finishedInstalled": JobEvent::Finished { outcome: Outcome::Succeeded, changes: ChangesView::Committed, result: Some(installed()), error: None },
            "finishedRecovered": JobEvent::Finished { outcome: Outcome::Succeeded, changes: ChangesView::Committed, result: Some(recovered()), error: None },
            "finishedUpdated": JobEvent::Finished { outcome: Outcome::Succeeded, changes: ChangesView::Committed, result: Some(crate::view::update::tests::updated()), error: None },
            "finishedAlreadyCurrent": JobEvent::Finished { outcome: Outcome::Succeeded, changes: ChangesView::None, result: Some(crate::view::update::tests::already_current()), error: None },
        })
    }

    #[test]
    fn job_events_serialise_to_the_documented_shape() {
        let golden: Value =
            serde_json::from_str(include_str!("../tests/data/ipc-shapes.json")).unwrap();
        assert_eq!(event_shapes(), golden["JobEvent"]);
        let progress = JobEvent::Progress {
            done: 1,
            total: 2,
            unit: Unit::Files,
            item: None,
            bytes_per_second: None,
            overall: None,
        };
        assert_eq!(
            serde_json::to_value(progress).unwrap(),
            json!({"kind": "progress", "done": 1, "total": 2, "unit": "files"})
        );
        let end = JobEvent::Finished {
            outcome: Outcome::Cancelled,
            changes: ChangesView::RolledBack,
            result: None,
            error: None,
        };
        assert_eq!(
            serde_json::to_value(end).unwrap(),
            json!({"kind": "finished", "outcome": "cancelled", "changes": "rolledBack"})
        );
        let fixture = Fixture::new();
        let progress = fixture.progress(phases(), ProgressScope::Phase);
        let view = serde_json::to_value(fixture.slot.running().unwrap()).unwrap();
        assert_eq!(
            view,
            json!({"jobId":"j-1", "kind":"update", "progress":"phase", "phases":phases(), "phase":null, "held":null})
        );
        progress.finish(succeeded());
        fixture.end();
    }
}
