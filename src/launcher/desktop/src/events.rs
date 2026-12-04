//! Delivers job events to the page and reflects their progress in the window.

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};

use gdl_session::job::{JobEvent, JobSink, Unit};
use gdl_session::log::{LauncherLog, Level};
use tauri::window::{ProgressBarState, ProgressBarStatus};
use tauri::{AppHandle, Emitter, Manager, Runtime};

pub(crate) const INSTALL_CHANGED: &str = "install-changed";
pub(crate) const UPDATE_STATUS: &str = "update-status";
const WINDOW_LABEL: &str = "main";
/// Tauri's taskbar count is a percentage, independent of the job's byte units.
const TASKBAR_TOTAL: f64 = 100.0;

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
}

/// Uses the current main window even when the page that began the job has been recreated.
pub(crate) struct WindowJob<R: Runtime> {
    app: AppHandle<R>,
    log: Arc<LauncherLog>,
    close_if_asked: Box<dyn Fn() + Send + Sync>,
}

impl<R: Runtime> WindowJob<R> {
    pub(crate) fn new(
        app: AppHandle<R>,
        log: Arc<LauncherLog>,
        close_if_asked: impl Fn() + Send + Sync + 'static,
    ) -> Self {
        Self {
            app,
            log,
            close_if_asked: Box::new(close_if_asked),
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
            .emit(INSTALL_CHANGED, serde_json::json!({"path": path}))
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
    log: Arc<LauncherLog>,
    folder: String,
    state: Mutex<DeliveryState>,
}

struct DeliveryState {
    finished: bool,
    held: bool,
    progress: Taskbar,
    job: Option<String>,
}

impl ChannelSink {
    /// Pins the plan's folder even when a failed job has no result naming it.
    pub(crate) fn new(
        channel: impl Fn(&JobEvent) -> bool + Send + Sync + 'static,
        window: Arc<dyn JobWindow>,
        log: Arc<LauncherLog>,
        folder: String,
    ) -> Self {
        Self {
            channel: Box::new(channel),
            failed: AtomicBool::new(false),
            shared: Arc::new(Shared {
                window,
                log,
                folder,
                state: Mutex::new(DeliveryState {
                    finished: false,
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
}

impl JobSink for ChannelSink {
    fn send(&self, event: &JobEvent) {
        let (taskbar, finished, job) = {
            let mut state = lock(&self.shared.state);
            if state.finished {
                return;
            }
            let taskbar = state.observe(event);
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
            self.shared.window.close_if_asked();
        }
    }
}

impl DeliveryState {
    fn observe(&mut self, event: &JobEvent) -> Option<Taskbar> {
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
                log(folder.path()),
                "plan-folder".into(),
            );
            let replacement = sink.reattach(|_| true);
            sink.send(&finished(outcome));
            replacement.send(&finished(outcome));
            replacement.send(&progress(1, 2, Unit::Bytes, None));
            assert_eq!(*lock(&window.changed), ["plan-folder"]);
            assert_eq!(*lock(&window.closes), 1);
            assert_eq!(*lock(&window.taskbar), [Taskbar::None]);
        }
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
            log.clone(),
            "install".into(),
        );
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
}
