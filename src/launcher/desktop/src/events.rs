//! Delivers job events to the page and reflects their progress in the window.

use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};

use gdl_release::Version;
use gdl_session::automatic::AfterAutomaticJob;
use gdl_session::error::LauncherError;
use gdl_session::job::{JobEvent, JobResult, JobSink, Unit};
use gdl_session::log::{LauncherLog, Level};
use gdl_session::view::message::InstallChanged;
use tauri::window::{ProgressBarState, ProgressBarStatus};
use tauri::{AppHandle, Emitter, Manager, Runtime};

use crate::automatic::AutomaticJob;
use crate::window::WINDOW_LABEL;

pub(crate) const INSTALL_CHANGED: &str = "install-changed";
pub(crate) const UPDATE_STATUS: &str = "update-status";
pub(crate) const GAME_STATE: &str = "game-state";
pub(crate) const CLOSING: &str = "closing";
/// Tauri's taskbar count is a percentage, independent of the job's byte units.
const TASKBAR_TOTAL: f64 = 100.0;

/// Every copy waits for this process; only an update's replacement performs its recovery sweep,
/// and the replacement an automatic update put in place then plays.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum CopyStart {
    AfterUpdate,
    Installed,
    PlayAfterUpdate,
}

/// Process effects run on the window thread and can be recorded without starting a program.
pub(crate) trait HandOver: Send + Sync {
    fn dispatch(&self, work: Box<dyn FnOnce() + Send>) -> Result<(), LauncherError>;
    fn destroy_single_instance(&self);
    fn start_copy(&self, root: &Path, kind: CopyStart) -> Result<u32, LauncherError>;
    fn flush_log(&self);
    /// Removes the temporary profile before exiting directly; tests return from this step.
    fn exit(&self);
}

/// A refused start leaves the window and its profile intact, with the typed refusal retained.
fn hand_over(
    steps: &dyn HandOver,
    log: &LauncherLog,
    root: &Path,
    kind: CopyStart,
) -> Result<(), LauncherError> {
    let pid = steps.start_copy(root, kind).inspect_err(|error| {
        log.line(
            Level::Error,
            &format!("Hand-over refused: {}", error.detail),
        );
    })?;
    // Both entry paths wait before registering their instance, so a failed spawn keeps ours.
    steps.destroy_single_instance();
    log.line(Level::Info, &format!("handOver {pid}"));
    steps.flush_log();
    steps.exit();
    Ok(())
}

/// Queues all ownership and process steps together, after the finished event was delivered.
pub(crate) fn queue_hand_over(
    steps: Arc<dyn HandOver>,
    log: Arc<LauncherLog>,
    root: PathBuf,
    kind: CopyStart,
    completed: impl FnOnce(Result<(), LauncherError>) + Send + 'static,
) -> Result<(), LauncherError> {
    let scheduled = steps.clone();
    steps.dispatch(Box::new(move || {
        completed(hand_over(scheduled.as_ref(), &log, &root, kind));
    }))
}

/// Queues an automatic update's end that plays from this process, after the finished event was
/// delivered, as a hand-over is queued.
fn queue_play(
    steps: Arc<dyn HandOver>,
    log: Arc<LauncherLog>,
    job: Arc<AutomaticJob>,
    root: PathBuf,
    hold: Option<Version>,
    completed: impl FnOnce(Result<(), LauncherError>) + Send + 'static,
) -> Result<(), LauncherError> {
    let scheduled = steps.clone();
    steps.dispatch(Box::new(move || {
        completed(crate::automatic::job_ended(
            scheduled.as_ref(),
            &job,
            &log,
            &root,
            hold.as_ref(),
        ));
    }))
}

/// What a finished job leaves this process to do.
enum Ending {
    /// Nothing more: the window stays on the job's end.
    Stay,
    /// Starts the installation's launcher copy, then leaves.
    HandOver(CopyStart),
    /// Starts the game for an automatic update's job, holding the release back first when given,
    /// then leaves.
    Play {
        job: Arc<AutomaticJob>,
        hold: Option<Version>,
    },
    /// Keeps an automatic update's half-changed installation without playing: the window stays,
    /// or, with none to stay, the process leaves.
    Keep,
}

impl Ending {
    /// Whether the process leaves once the ending is carried out, so the window is neither closed
    /// nor kept open for it in the meantime.
    fn leaves(&self) -> bool {
        matches!(self, Self::HandOver(_) | Self::Play { .. })
    }
}

fn needs_hand_over(event: &JobEvent) -> bool {
    matches!(
        event,
        JobEvent::Finished {
            result: Some(
                JobResult::Updated {
                    hand_over: true,
                    ..
                } | JobResult::Recovered {
                    hand_over: true,
                    ..
                } | JobResult::AlreadyCurrent {
                    hand_over: true,
                    ..
                }
            ),
            ..
        }
    )
}

/// The taskbar's measurable share, unknown duration, hold or idle state.
#[derive(Clone, Copy, Debug, PartialEq)]
pub(crate) enum Taskbar {
    Normal(f64),
    Indeterminate,
    Paused,
    None,
}

/// A job's window effects, separated from its channel so tests need no native window.
pub(crate) trait JobWindow: Send + Sync {
    fn taskbar(&self, state: Taskbar);
    fn install_changed(&self, path: &str);
    fn close_if_asked(&self);
    fn keep_open(&self);
    fn finished(&self, hand_over: bool);
    fn handed_over(&self);
    /// Whether a window stands to show the job's end.
    fn present(&self) -> bool;
}

/// Uses the current main window even when the page that began the job has been recreated.
pub(crate) struct WindowJob<R: Runtime> {
    app: AppHandle<R>,
    log: Arc<LauncherLog>,
    close_if_asked: Box<dyn Fn() + Send + Sync>,
    keep_open: Box<dyn Fn() + Send + Sync>,
    work: Arc<crate::window::WorkReservation>,
}

impl<R: Runtime> WindowJob<R> {
    pub(crate) fn new(
        app: AppHandle<R>,
        log: Arc<LauncherLog>,
        work: Arc<crate::window::WorkReservation>,
        close_if_asked: impl Fn() + Send + Sync + 'static,
        keep_open: impl Fn() + Send + Sync + 'static,
    ) -> Self {
        Self {
            app,
            log,
            work,
            close_if_asked: Box::new(close_if_asked),
            keep_open: Box::new(keep_open),
        }
    }
}

impl<R: Runtime> JobWindow for WindowJob<R> {
    fn taskbar(&self, state: Taskbar) {
        if let Some(window) = self.app.get_webview_window(WINDOW_LABEL)
            && let Err(error) = window.set_progress_bar(progress_bar(state))
        {
            self.log.line(
                Level::Warn,
                &format!("Setting the job's taskbar progress failed: {error}"),
            );
        }
    }

    fn install_changed(&self, path: &str) {
        if let Err(error) = self
            .app
            .emit(INSTALL_CHANGED, InstallChanged::new(Path::new(path)))
        {
            self.log.line(
                Level::Warn,
                &format!("Sending {INSTALL_CHANGED} failed: {error}"),
            );
        }
    }

    fn close_if_asked(&self) {
        (self.close_if_asked)();
    }

    fn keep_open(&self) {
        (self.keep_open)();
        self.work.release();
    }

    fn finished(&self, hand_over: bool) {
        self.work.finished(hand_over);
    }

    fn handed_over(&self) {
        self.work.retain_until_exit();
    }

    fn present(&self) -> bool {
        self.app.get_webview_window(WINDOW_LABEL).is_some()
    }
}

fn progress_bar(state: Taskbar) -> ProgressBarState {
    let (status, progress) = match state {
        Taskbar::Normal(share) => (
            ProgressBarStatus::Normal,
            Some((share.clamp(0.0, 1.0) * TASKBAR_TOTAL).round() as u64),
        ),
        Taskbar::Indeterminate => (ProgressBarStatus::Indeterminate, None),
        Taskbar::Paused => (ProgressBarStatus::Paused, None),
        Taskbar::None => (ProgressBarStatus::None, None),
    };
    ProgressBarState {
        status: Some(status),
        progress,
    }
}

/// A page channel's delivery and the job's effects, retained independently across reattachment.
pub(crate) struct ChannelSink {
    channel: Box<dyn Fn(&JobEvent) -> bool + Send + Sync>,
    failed: AtomicBool,
    shared: Arc<Shared>,
}

struct Shared {
    window: Arc<dyn JobWindow>,
    hand_over: Arc<dyn HandOver>,
    log: Arc<LauncherLog>,
    folder: String,
    /// An automatic run's update, whose end plays the game or hands over to play.
    automatic: Option<Arc<AutomaticJob>>,
    state: Mutex<DeliveryState>,
}

struct DeliveryState {
    finished: bool,
    delivered: bool,
    hand_over: bool,
    hand_over_failed: bool,
    kept_open: bool,
    close_requested: bool,
    close_armed: bool,
    closed: bool,
    held: bool,
    progress: Taskbar,
    job: Option<String>,
}

impl ChannelSink {
    /// Whether the sink ends an automatic run's update.
    #[cfg(test)]
    pub(crate) fn is_automatic(&self) -> bool {
        self.shared.automatic.is_some()
    }

    /// Pins the plan's folder even when a failed job has no result naming it.
    pub(crate) fn new(
        channel: impl Fn(&JobEvent) -> bool + Send + Sync + 'static,
        window: Arc<dyn JobWindow>,
        hand_over: Arc<dyn HandOver>,
        log: Arc<LauncherLog>,
        folder: String,
    ) -> Self {
        Self::with_ending(channel, window, hand_over, log, folder, None)
    }

    /// The sink of an automatic run's update, whose end plays the game from this process, hands
    /// over to the new copy to play, or keeps the window, as `job` decides.
    pub(crate) fn automatic(
        channel: impl Fn(&JobEvent) -> bool + Send + Sync + 'static,
        window: Arc<dyn JobWindow>,
        hand_over: Arc<dyn HandOver>,
        log: Arc<LauncherLog>,
        folder: String,
        job: Arc<AutomaticJob>,
    ) -> Self {
        Self::with_ending(channel, window, hand_over, log, folder, Some(job))
    }

    fn with_ending(
        channel: impl Fn(&JobEvent) -> bool + Send + Sync + 'static,
        window: Arc<dyn JobWindow>,
        hand_over: Arc<dyn HandOver>,
        log: Arc<LauncherLog>,
        folder: String,
        automatic: Option<Arc<AutomaticJob>>,
    ) -> Self {
        Self {
            channel: Box::new(channel),
            failed: AtomicBool::new(false),
            shared: Arc::new(Shared {
                window,
                hand_over,
                log,
                folder,
                automatic,
                state: Mutex::new(DeliveryState {
                    finished: false,
                    delivered: false,
                    hand_over: false,
                    hand_over_failed: false,
                    kept_open: false,
                    close_requested: false,
                    close_armed: false,
                    closed: false,
                    held: false,
                    progress: Taskbar::Indeterminate,
                    job: None,
                }),
            }),
        }
    }

    /// Queued events retain their old channel; replay and subsequent events use the new one.
    pub(crate) fn reattach(
        &self,
        channel: impl Fn(&JobEvent) -> bool + Send + Sync + 'static,
    ) -> Self {
        Self {
            channel: Box::new(channel),
            failed: AtomicBool::new(false),
            shared: self.shared.clone(),
        }
    }

    /// A retained sink no longer represents current work after all terminal effects are sent.
    pub(crate) fn completed(&self) -> bool {
        lock(&self.shared.state).delivered
    }

    /// Cancellation and its notice precede closing, even if they finish the job themselves.
    pub(crate) fn close_when_finished(&self, before_close: impl FnOnce()) -> bool {
        {
            let mut state = lock(&self.shared.state);
            if state.close_requested {
                return false;
            }
            state.close_requested = true;
        }
        before_close();
        let close = {
            let mut state = lock(&self.shared.state);
            state.close_armed = true;
            state.take_close()
        };
        if close {
            self.shared.window.close_if_asked();
        }
        true
    }
}

impl JobSink for ChannelSink {
    fn send(&self, event: &JobEvent) {
        let ending = self.shared.ending(event);
        let (taskbar, finished, job) = {
            let mut state = lock(&self.shared.state);
            if state.finished {
                return;
            }
            let taskbar = state.observe(event, ending.leaves());
            (taskbar, state.finished, state.job.clone())
        };
        if !self.failed.load(Ordering::Acquire)
            && !(self.channel)(event)
            && !self.failed.swap(true, Ordering::AcqRel)
        {
            self.shared.log.line(
                Level::Warn,
                &format!(
                    "{} page channel stopped accepting job events",
                    job.as_deref().unwrap_or("launcher job")
                ),
            );
        }
        if let Some(taskbar) = taskbar {
            self.shared.window.taskbar(taskbar);
        }
        if finished {
            self.shared.window.install_changed(&self.shared.folder);
            let (close, keep) = {
                let mut state = lock(&self.shared.state);
                state.delivered = true;
                (state.take_close(), state.take_keep_open())
            };
            self.shared.window.finished(ending.leaves());
            let shared = self.shared.clone();
            let completed = move |result: Result<(), LauncherError>| {
                if result.is_err() {
                    shared.keep_open_when_finished();
                } else {
                    shared.window.handed_over();
                }
            };
            let queued = match ending {
                Ending::HandOver(kind) => queue_hand_over(
                    self.shared.hand_over.clone(),
                    self.shared.log.clone(),
                    PathBuf::from(&self.shared.folder),
                    kind,
                    completed,
                )
                .map_err(|error| ("hand-over", error)),
                Ending::Play { job, hold } => queue_play(
                    self.shared.hand_over.clone(),
                    self.shared.log.clone(),
                    job,
                    PathBuf::from(&self.shared.folder),
                    hold,
                    completed,
                )
                .map_err(|error| ("automatic play", error)),
                Ending::Keep => {
                    self.shared.leave_if_windowless();
                    Ok(())
                }
                Ending::Stay => Ok(()),
            };
            if let Err((what, error)) = queued {
                self.shared.log.line(
                    Level::Error,
                    &format!("Queueing the {what} failed: {}", error.detail),
                );
                self.shared.keep_open_when_finished();
            }
            if close {
                self.shared.window.close_if_asked();
            }
            if keep {
                self.shared.window.keep_open();
            }
        }
    }
}

impl Shared {
    /// What `event` leaves this process to do when it is the job's last: an ordinary job hands
    /// over when its result says so; an automatic update's does as its run decides.
    fn ending(&self, event: &JobEvent) -> Ending {
        match &self.automatic {
            None if needs_hand_over(event) => Ending::HandOver(CopyStart::AfterUpdate),
            None => Ending::Stay,
            Some(job) => match job.after(event) {
                Some(AfterAutomaticJob::HandOver) => Ending::HandOver(CopyStart::PlayAfterUpdate),
                Some(AfterAutomaticJob::Play { hold }) => Ending::Play {
                    job: job.clone(),
                    hold,
                },
                Some(AfterAutomaticJob::Keep) => Ending::Keep,
                None => Ending::Stay,
            },
        }
    }

    /// A failed hand-over cannot re-enable closing while its old job still looks unfinished.
    fn keep_open_when_finished(&self) {
        let keep = {
            let mut state = lock(&self.state);
            state.hand_over_failed = true;
            state.take_keep_open()
        };
        if keep {
            self.window.keep_open();
        }
        self.leave_if_windowless();
    }

    /// An automatic update whose window could not be built, and whose end leaves nothing to start,
    /// would otherwise keep a process no one can see or close: it leaves, as a hand-over does.
    fn leave_if_windowless(&self) {
        if self.automatic.is_some() && !self.window.present() {
            self.log.line(
                Level::Warn,
                "The automatic update's end has no window to show it; leaving",
            );
            let steps = self.hand_over.clone();
            let queued = self.hand_over.dispatch(Box::new(move || {
                steps.flush_log();
                steps.exit();
            }));
            if let Err(error) = queued {
                self.log.line(
                    Level::Error,
                    &format!("Queueing the exit failed: {}", error.detail),
                );
            }
        }
    }
}

impl DeliveryState {
    fn take_keep_open(&mut self) -> bool {
        if self.delivered && self.hand_over_failed && !self.kept_open {
            self.kept_open = true;
            true
        } else {
            false
        }
    }

    fn take_close(&mut self) -> bool {
        if self.delivered && self.close_armed && !self.hand_over && !self.closed {
            self.closed = true;
            true
        } else {
            false
        }
    }

    /// Follows `event`; `leaves` tells whether a last event's ending leaves the process.
    fn observe(&mut self, event: &JobEvent, leaves: bool) -> Option<Taskbar> {
        match event {
            JobEvent::Started { job_id, .. } => {
                self.job = Some(job_id.clone());
                self.held = false;
                self.progress = Taskbar::Indeterminate;
            }
            JobEvent::Phase { .. } => {
                // Counts start with the first progress event; a phase alone names no total.
                self.progress = Taskbar::Indeterminate;
            }
            JobEvent::Progress {
                done,
                total,
                unit,
                overall,
                ..
            } => {
                self.progress = if let Some(overall) = overall {
                    share(overall.done, overall.total)
                } else if *unit == Unit::Bytes {
                    share(*done, *total)
                } else {
                    Taskbar::Indeterminate
                };
            }
            JobEvent::Hold { .. } => self.held = true,
            JobEvent::Resumed => self.held = false,
            JobEvent::Finished { .. } => {
                self.finished = true;
                self.hand_over = leaves;
                self.held = false;
                self.progress = Taskbar::None;
            }
            JobEvent::Notice { .. } => return None,
        }
        Some(if self.held {
            Taskbar::Paused
        } else {
            self.progress
        })
    }
}

fn share(done: u64, total: u64) -> Taskbar {
    if total == 0 {
        Taskbar::Indeterminate
    } else {
        Taskbar::Normal(done.min(total) as f64 / total as f64)
    }
}

fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(PoisonError::into_inner)
}

#[cfg(test)]
mod tests {
    use gdl_session::error::{ChangesView, LauncherError, SessionError};
    use gdl_session::job::{JobEnd, JobKind, JobSlot, JobStart, Outcome, Overall, ProgressScope};

    use super::*;

    /// A failed assertion never leaves an event worker waiting indefinitely.
    const JOB_WAIT: std::time::Duration = std::time::Duration::from_secs(10);

    #[derive(Default)]
    struct Recorded {
        taskbar: Mutex<Vec<Taskbar>>,
        changed: Mutex<Vec<String>>,
        closes: Mutex<usize>,
        kept: Mutex<usize>,
        delivery: Mutex<Option<std::sync::Weak<ChannelSink>>>,
        finishes: Mutex<Vec<bool>>,
    }

    #[derive(Default)]
    struct RecordedHandOver {
        calls: Mutex<Vec<&'static str>>,
        roots: Mutex<Vec<(PathBuf, CopyStart)>>,
        released: AtomicBool,
        start_error: Option<LauncherError>,
        dispatch_error: bool,
        defer_dispatch: bool,
        pending: Mutex<Option<Box<dyn FnOnce() + Send>>>,
        log: Option<Arc<LauncherLog>>,
    }

    impl RecordedHandOver {
        fn second_start(&self) -> bool {
            let forwards = !self.released.load(Ordering::Acquire);
            lock(&self.calls).push(if forwards {
                "forward"
            } else {
                "second-primary"
            });
            forwards
        }
    }

    impl HandOver for RecordedHandOver {
        fn dispatch(&self, work: Box<dyn FnOnce() + Send>) -> Result<(), LauncherError> {
            lock(&self.calls).push("dispatch");
            if self.dispatch_error {
                return Err(LauncherError::io(&std::io::Error::other(
                    "queue unavailable",
                )));
            }
            if self.defer_dispatch {
                assert!(lock(&self.pending).replace(work).is_none());
            } else {
                work();
            }
            Ok(())
        }

        fn destroy_single_instance(&self) {
            assert!(!self.released.swap(true, Ordering::AcqRel));
            lock(&self.calls).push("destroy");
        }

        fn start_copy(&self, root: &Path, kind: CopyStart) -> Result<u32, LauncherError> {
            assert!(
                !self.released.load(Ordering::Acquire),
                "ownership must cover every refusal"
            );
            lock(&self.calls).push("start");
            lock(&self.roots).push((root.into(), kind));
            self.start_error.clone().map_or(Ok(123), Err)
        }

        fn flush_log(&self) {
            lock(&self.calls).push("flush");
            if let Some(log) = &self.log {
                assert!(
                    log.tail(10)
                        .iter()
                        .any(|line| line.ends_with("handOver 123"))
                );
            }
        }

        fn exit(&self) {
            lock(&self.calls).push("exit");
        }
    }

    impl JobWindow for Recorded {
        fn taskbar(&self, state: Taskbar) {
            lock(&self.taskbar).push(state);
        }

        fn install_changed(&self, path: &str) {
            lock(&self.changed).push(path.into());
        }

        fn close_if_asked(&self) {
            *lock(&self.closes) += 1;
        }

        fn keep_open(&self) {
            if let Some(delivery) = lock(&self.delivery).as_ref() {
                let sink = delivery.upgrade().unwrap();
                assert!(
                    sink.completed(),
                    "the old job must be complete before another close"
                );
                assert!(!sink.close_when_finished(|| panic!("close requested twice")));
            }
            *lock(&self.kept) += 1;
        }

        fn finished(&self, hand_over: bool) {
            lock(&self.finishes).push(hand_over);
        }

        fn handed_over(&self) {}

        fn present(&self) -> bool {
            true
        }
    }

    fn started() -> JobEvent {
        JobEvent::Started {
            job_id: "j-1".into(),
            job: JobKind::Recover,
            progress: ProgressScope::Phase,
            phases: Vec::new(),
        }
    }

    fn progress(done: u64, total: u64, unit: Unit, overall: Option<Overall>) -> JobEvent {
        JobEvent::Progress {
            done,
            total,
            unit,
            item: None,
            bytes_per_second: None,
            overall,
        }
    }

    fn finished(outcome: Outcome) -> JobEvent {
        JobEvent::Finished {
            outcome,
            changes: ChangesView::None,
            result: None,
            error: None,
        }
    }

    fn log(folder: &std::path::Path) -> Arc<LauncherLog> {
        Arc::new(LauncherLog::new(&folder.canonicalize().unwrap()))
    }

    #[test]
    fn the_taskbar_follows_bytes_units_holds_and_the_end() {
        let folder = tempfile::tempdir().unwrap();
        let window = Arc::new(Recorded::default());
        let sink = ChannelSink::new(
            |_| true,
            window.clone(),
            Arc::new(RecordedHandOver::default()),
            log(folder.path()),
            "install".into(),
        );
        for event in [
            started(),
            JobEvent::Phase {
                id: "copy",
                cancellable: true,
                unit: Unit::Bytes,
            },
            progress(25, 100, Unit::Bytes, None),
            JobEvent::Hold {
                error: LauncherError::session(&SessionError::JobRunning),
                resumes_when: "lockFree",
            },
            JobEvent::Resumed,
            JobEvent::Phase {
                id: "cleanup",
                cancellable: false,
                unit: Unit::None,
            },
            progress(1, 4, Unit::Files, None),
            finished(Outcome::Succeeded),
        ] {
            sink.send(&event);
        }
        assert_eq!(
            *lock(&window.taskbar),
            [
                Taskbar::Indeterminate,
                Taskbar::Indeterminate,
                Taskbar::Normal(0.25),
                Taskbar::Paused,
                Taskbar::Normal(0.25),
                Taskbar::Indeterminate,
                Taskbar::Indeterminate,
                Taskbar::None,
            ],
        );
        for (state, expected, count) in [
            (Taskbar::Normal(0.25), "Normal", Some(25)),
            (Taskbar::Indeterminate, "Indeterminate", None),
            (Taskbar::Paused, "Paused", None),
            (Taskbar::None, "None", None),
        ] {
            let converted = progress_bar(state);
            assert_eq!(format!("{:?}", converted.status.unwrap()), expected);
            assert_eq!(converted.progress, count);
        }
    }

    #[test]
    fn the_taskbar_takes_the_overall_share_when_sent() {
        let folder = tempfile::tempdir().unwrap();
        let window = Arc::new(Recorded::default());
        let sink = ChannelSink::new(
            |_| true,
            window.clone(),
            Arc::new(RecordedHandOver::default()),
            log(folder.path()),
            "install".into(),
        );
        sink.send(&progress(
            1,
            2,
            Unit::Bytes,
            Some(Overall { done: 3, total: 4 }),
        ));
        sink.send(&progress(
            1,
            2,
            Unit::Files,
            Some(Overall { done: 4, total: 5 }),
        ));
        sink.send(&progress(1, 0, Unit::Bytes, None));
        sink.send(&progress(u64::MAX, 1, Unit::Bytes, None));
        assert_eq!(
            *lock(&window.taskbar),
            [
                Taskbar::Normal(0.75),
                Taskbar::Normal(0.8),
                Taskbar::Indeterminate,
                Taskbar::Normal(1.0)
            ],
        );
    }

    #[test]
    fn finished_tells_install_changed_once() {
        for outcome in [Outcome::Succeeded, Outcome::Cancelled, Outcome::Failed] {
            let folder = tempfile::tempdir().unwrap();
            let window = Arc::new(Recorded::default());
            let sink = ChannelSink::new(
                |_| true,
                window.clone(),
                Arc::new(RecordedHandOver::default()),
                log(folder.path()),
                "plan-folder".into(),
            );
            let replacement = sink.reattach(|_| true);
            sink.send(&finished(outcome));
            replacement.send(&finished(outcome));
            replacement.send(&progress(1, 2, Unit::Bytes, None));
            assert_eq!(*lock(&window.changed), ["plan-folder"]);
            assert_eq!(*lock(&window.closes), 0);
            assert_eq!(*lock(&window.taskbar), [Taskbar::None]);
            assert_eq!(*lock(&window.finishes), [false]);
        }
    }

    #[test]
    fn a_close_during_a_job_waits_for_its_end() {
        let folder = tempfile::tempdir().unwrap();
        let window = Arc::new(Recorded::default());
        let delivery_window = window.clone();
        let sink = ChannelSink::new(
            move |_| {
                assert_eq!(*lock(&delivery_window.closes), 0);
                true
            },
            window.clone(),
            Arc::new(RecordedHandOver::default()),
            log(folder.path()),
            "install".into(),
        );
        sink.send(&started());
        assert!(!sink.completed());
        assert!(sink.close_when_finished(|| {
            assert_eq!(*lock(&window.closes), 0);
        }));
        let replacement = sink.reattach(|_| true);
        assert!(!replacement.close_when_finished(|| panic!("close requested twice")));
        sink.send(&progress(1, 2, Unit::Bytes, None));
        assert_eq!(*lock(&window.closes), 0);
        sink.send(&finished(Outcome::Cancelled));
        assert!(sink.completed());
        assert!(replacement.completed());
        replacement.send(&finished(Outcome::Cancelled));
        assert_eq!(*lock(&window.closes), 1);
        assert_eq!(*lock(&window.changed), ["install"]);
    }

    #[test]
    fn a_close_during_finished_delivery_waits_until_the_channel_returns() {
        let folder = tempfile::tempdir().unwrap();
        let window = Arc::new(Recorded::default());
        let sink: Arc<ChannelSink> = Arc::new_cyclic(|weak: &std::sync::Weak<ChannelSink>| {
            let during_delivery = weak.clone();
            let delivery_window = window.clone();
            ChannelSink::new(
                move |event| {
                    if matches!(event, JobEvent::Finished { .. }) {
                        let sink = during_delivery.upgrade().unwrap();
                        assert!(!sink.completed());
                        assert!(sink.close_when_finished(|| {}));
                        assert_eq!(*lock(&delivery_window.closes), 0);
                    }
                    true
                },
                window.clone(),
                Arc::new(RecordedHandOver::default()),
                log(folder.path()),
                "install".into(),
            )
        });
        sink.send(&finished(Outcome::Succeeded));
        assert_eq!(*lock(&window.closes), 1);
    }

    #[test]
    fn a_close_that_finishes_the_job_waits_for_its_notice() {
        let folder = tempfile::tempdir().unwrap();
        let window = Arc::new(Recorded::default());
        let sink = ChannelSink::new(
            |_| true,
            window.clone(),
            Arc::new(RecordedHandOver::default()),
            log(folder.path()),
            "install".into(),
        );
        assert!(sink.close_when_finished(|| {
            sink.send(&finished(Outcome::Cancelled));
            assert_eq!(*lock(&window.closes), 0);
        }));
        assert_eq!(*lock(&window.closes), 1);
    }

    #[test]
    fn a_close_after_finished_delivery_survives_reattachment() {
        let folder = tempfile::tempdir().unwrap();
        let window = Arc::new(Recorded::default());
        let sink = ChannelSink::new(
            |_| true,
            window.clone(),
            Arc::new(RecordedHandOver::default()),
            log(folder.path()),
            "install".into(),
        );
        sink.send(&finished(Outcome::Succeeded));
        assert_eq!(*lock(&window.closes), 0);
        let replacement = sink.reattach(|_| panic!("finished must not replay"));
        assert!(replacement.close_when_finished(|| {
            assert_eq!(*lock(&window.closes), 0);
        }));
        assert_eq!(*lock(&window.closes), 1);
        assert!(!sink.close_when_finished(|| panic!("close requested twice")));
    }

    #[test]
    fn a_failed_send_is_logged_once_and_the_job_goes_on() {
        let folder = tempfile::tempdir().unwrap();
        let log = log(folder.path());
        let window = Arc::new(Recorded::default());
        let calls = Arc::new(Mutex::new(0));
        let heard = calls.clone();
        let sink = ChannelSink::new(
            move |_| {
                *lock(&heard) += 1;
                false
            },
            window.clone(),
            Arc::new(RecordedHandOver::default()),
            log.clone(),
            "install".into(),
        );
        assert!(sink.close_when_finished(|| {}));
        let slot = JobSlot::default();
        let id = slot
            .start(
                JobStart {
                    kind: JobKind::Recover,
                    phases: Vec::new(),
                    progress: ProgressScope::Phase,
                    work: Box::new(|_| JobEnd {
                        outcome: Outcome::Succeeded,
                        changes: ChangesView::None,
                        result: None,
                        error: None,
                    }),
                },
                Arc::new(sink),
                log.clone(),
            )
            .unwrap();
        assert!(slot.wait_idle(JOB_WAIT));
        assert_eq!(*lock(&calls), 1);
        assert_eq!(*lock(&window.changed), ["install"]);
        assert_eq!(*lock(&window.closes), 1);
        assert_eq!(lock(&window.taskbar).last(), Some(&Taskbar::None));
        let lines = log.tail(20);
        let failures: Vec<_> = lines
            .iter()
            .filter(|line| line.contains("page channel stopped accepting job events"))
            .collect();
        assert_eq!(failures.len(), 1, "{lines:?}");
        assert!(failures[0].contains(&id));
        for kind in ["started", "finished"] {
            assert_eq!(
                lines
                    .iter()
                    .filter(|line| line.contains(&format!(r#""kind":"{kind}""#)))
                    .count(),
                1
            );
        }
    }

    #[test]
    fn reattachment_preserves_queued_channels_and_recovers_after_a_send_failure() {
        let folder = tempfile::tempdir().unwrap();
        let window = Arc::new(Recorded::default());
        let old_events = Arc::new(Mutex::new(Vec::new()));
        let new_events = Arc::new(Mutex::new(Vec::new()));
        let old_heard = old_events.clone();
        let sink = ChannelSink::new(
            move |event| {
                lock(&old_heard).push(event.clone());
                false
            },
            window.clone(),
            Arc::new(RecordedHandOver::default()),
            log(folder.path()),
            "install".into(),
        );
        let new_heard = new_events.clone();
        let replacement = sink.reattach(move |event| {
            lock(&new_heard).push(event.clone());
            true
        });
        sink.send(&started());
        sink.send(&progress(1, 2, Unit::Bytes, None));
        replacement.send(&started());
        replacement.send(&progress(1, 2, Unit::Bytes, None));
        replacement.send(&finished(Outcome::Succeeded));
        assert_eq!(lock(&old_events).len(), 1);
        assert_eq!(lock(&new_events).len(), 3);
        assert_eq!(lock(&new_events)[0], started());
        assert!(matches!(lock(&new_events)[2], JobEvent::Finished { .. }));
        assert_eq!(*lock(&window.changed), ["install"]);
    }

    fn page_finished(id: &str) -> JobEvent {
        gdl_session::check_states::page_states()
            .into_iter()
            .find(|state| state.id == id)
            .unwrap()
            .events
            .unwrap()
            .into_iter()
            .find(|event| matches!(event, JobEvent::Finished { .. }))
            .unwrap()
    }

    #[test]
    fn a_hand_over_starts_the_waiting_copy_before_releasing_ownership() {
        let folder = tempfile::tempdir().unwrap();
        let log = log(folder.path());
        for kind in [CopyStart::AfterUpdate, CopyStart::Installed] {
            let steps = RecordedHandOver {
                log: Some(log.clone()),
                ..Default::default()
            };
            hand_over(&steps, &log, folder.path(), kind).unwrap();
            assert_eq!(
                std::mem::take(&mut *lock(&steps.calls)),
                ["start", "destroy", "flush", "exit"]
            );
            assert!(steps.released.load(Ordering::Acquire));
            assert_eq!(
                std::mem::take(&mut *lock(&steps.roots)),
                [(folder.path().into(), kind)]
            );
        }
    }

    #[test]
    fn a_refused_hand_over_keeps_ownership_and_second_starts_forwarding() {
        let folder = tempfile::tempdir().unwrap();
        let log = log(folder.path());
        for kind in [CopyStart::AfterUpdate, CopyStart::Installed] {
            for error in [
                LauncherError::session(&SessionError::NotOffered),
                LauncherError::session(&SessionError::PathNotGiven {
                    path: folder.path().into(),
                }),
                LauncherError::io(&std::io::Error::new(
                    std::io::ErrorKind::PermissionDenied,
                    "spawn refused",
                )),
            ] {
                let steps = RecordedHandOver {
                    start_error: Some(error.clone()),
                    ..Default::default()
                };
                assert_eq!(hand_over(&steps, &log, folder.path(), kind), Err(error));
                assert!(
                    steps.second_start(),
                    "a second start must still find the original owner"
                );
                assert_eq!(*lock(&steps.calls), ["start", "forward"]);
            }
        }
        assert!(
            log.tail(10)
                .iter()
                .any(|line| line.contains("Hand-over refused:"))
        );
        assert!(
            !log.tail(10)
                .iter()
                .any(|line| line.contains("handOver 123"))
        );
    }

    #[test]
    fn a_recovery_s_hand_over_runs_the_same_steps() {
        let recovered = page_finished("w13-hand-over");
        assert!(matches!(&recovered, JobEvent::Finished {
            result: Some(JobResult::Recovered { recovered, hand_over: true, .. }), ..
        } if matches!(recovered.update,
            gdl_session::view::recovery::UpdateRecoveryView::RolledBack { launcher_restored: true, .. })));
        let mut updated = page_finished("w4-updated");
        if let JobEvent::Finished {
            result: Some(JobResult::Updated { hand_over, .. }),
            ..
        } = &mut updated
        {
            *hand_over = true;
        } else {
            panic!("updated page lost its result");
        }
        let JobEvent::Finished {
            result:
                Some(JobResult::Recovered {
                    recovered: summary, ..
                }),
            ..
        } = &recovered
        else {
            unreachable!()
        };
        let already_current = JobEvent::Finished {
            outcome: Outcome::Succeeded,
            changes: ChangesView::None,
            result: Some(JobResult::AlreadyCurrent {
                folder: "result-folder".into(),
                version: "1.0.1".into(),
                recovered: summary.clone(),
                hand_over: true,
            }),
            error: None,
        };
        for mut event in [updated, recovered, already_current] {
            for outcome in [Outcome::Succeeded, Outcome::Failed, Outcome::Cancelled] {
                if let JobEvent::Finished {
                    outcome: actual, ..
                } = &mut event
                {
                    *actual = outcome;
                }
                let folder = tempfile::tempdir().unwrap();
                let window = Arc::new(Recorded::default());
                let steps = Arc::new(RecordedHandOver::default());
                let delivered = steps.clone();
                let sink = ChannelSink::new(
                    move |_| {
                        lock(&delivered.calls).push("finished");
                        false
                    },
                    window.clone(),
                    steps.clone(),
                    log(folder.path()),
                    folder.path().to_str().unwrap().into(),
                );
                let replacement = sink.reattach(|_| panic!("finished must not replay"));
                assert!(sink.close_when_finished(|| {}));
                sink.send(&event);
                replacement.send(&event);
                assert_eq!(
                    *lock(&steps.calls),
                    ["finished", "dispatch", "start", "destroy", "flush", "exit"]
                );
                assert_eq!(
                    *lock(&steps.roots),
                    [(folder.path().into(), CopyStart::AfterUpdate)]
                );
                assert_eq!(lock(&window.changed).len(), 1);
                assert_eq!(*lock(&window.closes), 0);
                assert_eq!(*lock(&window.kept), 0);
                assert_eq!(*lock(&window.finishes), [true]);
            }
        }
    }

    #[test]
    fn a_refused_or_unqueued_hand_over_does_not_close_a_waiting_window() {
        for (dispatch_error, close_first) in
            [(false, false), (false, true), (true, false), (true, true)]
        {
            let folder = tempfile::tempdir().unwrap();
            let log = log(folder.path());
            let window = Arc::new(Recorded::default());
            let steps = Arc::new(RecordedHandOver {
                start_error: Some(LauncherError::session(&SessionError::NotOffered)),
                dispatch_error,
                ..Default::default()
            });
            let sink = ChannelSink::new(
                |_| true,
                window.clone(),
                steps.clone(),
                log.clone(),
                folder.path().to_str().unwrap().into(),
            );
            if close_first {
                assert!(sink.close_when_finished(|| {}));
            }
            sink.send(&page_finished("w13-hand-over"));
            if !close_first {
                assert!(sink.reattach(|_| true).close_when_finished(|| {}));
            }
            assert_eq!(*lock(&window.closes), 0);
            assert_eq!(*lock(&window.kept), 1);
            assert!(!lock(&steps.calls).contains(&"exit"));
            assert!(
                log.tail(10)
                    .iter()
                    .any(|line| line.contains(if dispatch_error {
                        "Queueing the hand-over failed:"
                    } else {
                        "Hand-over refused:"
                    }))
            );
        }
    }

    #[test]
    fn a_finished_job_without_hand_over_only_closes_if_asked() {
        let folder = tempfile::tempdir().unwrap();
        for (event, asked) in [
            page_finished("w4-updated"),
            page_finished("w4-installed"),
            finished(Outcome::Failed),
        ]
        .into_iter()
        .flat_map(|event| [(event.clone(), false), (event, true)])
        {
            let window = Arc::new(Recorded::default());
            let steps = Arc::new(RecordedHandOver::default());
            let sink = ChannelSink::new(
                |_| true,
                window.clone(),
                steps.clone(),
                log(folder.path()),
                "install".into(),
            );
            if asked {
                assert!(sink.close_when_finished(|| {}));
            }
            sink.send(&event);
            assert!(lock(&steps.calls).is_empty());
            assert_eq!(*lock(&window.closes), usize::from(asked));
        }
    }

    #[test]
    fn a_refused_hand_over_keeps_open_only_after_terminal_delivery_finishes() {
        for (dispatch_error, defer_dispatch) in [(true, false), (false, false), (false, true)] {
            let folder = tempfile::tempdir().unwrap();
            let window = Arc::new(Recorded::default());
            let steps = Arc::new(RecordedHandOver {
                start_error: Some(LauncherError::session(&SessionError::NotOffered)),
                dispatch_error,
                defer_dispatch,
                ..Default::default()
            });
            let sink = Arc::new(ChannelSink::new(
                |_| true,
                window.clone(),
                steps.clone(),
                log(folder.path()),
                folder.path().to_str().unwrap().into(),
            ));
            *lock(&window.delivery) = Some(Arc::downgrade(&sink));
            assert!(sink.close_when_finished(|| {}));
            let terminal = page_finished("w13-hand-over");
            sink.send(&terminal);
            assert!(sink.completed());
            if defer_dispatch {
                assert_eq!(*lock(&window.kept), 0);
                let complete = lock(&steps.pending).take().unwrap();
                complete();
            }
            assert_eq!(*lock(&window.kept), 1);
            assert_eq!(*lock(&window.closes), 0);
            sink.reattach(|_| panic!("finished must not replay"))
                .send(&terminal);
            assert_eq!(*lock(&window.kept), 1);
        }
    }
}
