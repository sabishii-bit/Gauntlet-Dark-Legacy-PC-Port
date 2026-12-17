//! A start the game handed over, or the play that follows an automatic update: decided off the
//! event loop, then carried out as a window-less play, an update shown on the scroll, or an
//! ordinary window.

use std::io;
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU8, Ordering};
use std::sync::{Arc, Mutex, MutexGuard};
use std::thread::{self, JoinHandle};

use gdl_install::InstallFolder;
use gdl_release::Version;
use gdl_session::automatic::{
    AUTO_CHECK_FINISH, AUTO_CHECK_WAIT, AfterAutomaticJob, AutomaticCourse, AutomaticInputs,
    CheckAnswer, JobFinished, PendingCheck, after_job, bounded_check, course,
};
use gdl_session::error::LauncherError;
use gdl_session::headless::{EXIT_OK, EXIT_REFUSED};
use gdl_session::job::JobEvent;
use gdl_session::log::{LauncherLog, Level};
use gdl_session::mode::Mode;
use gdl_session::session::{Session, StartHint};
use gdl_session::startup::StartedBy;
use gdl_session::view::input::UpdateFrom;
use gdl_session::window_args::WindowArgs;
use tauri::{AppHandle, Manager, Runtime};

use crate::commands::Services;
use crate::events::HandOver;
use crate::window::{WINDOW_LABEL, WindowSlot};

/// The name of the thread an automatic run decides on.
const RUN_THREAD: &str = "automatic";

/// Nothing has settled the run yet.
const PENDING: u8 = 0;
/// The run has claimed the start: it alone plays, updates or opens a window from now on.
const CLAIMED: u8 = 1;
/// The run started the game.
const PLAYED: u8 = 2;
/// The run has a window, an update's job, or a refused start that starting again would repeat.
const COMMITTED: u8 = 3;
/// The start-up path took the start over, to play it without a window.
const TAKEN_OVER: u8 = 4;

/// What the run was started as.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum AutomaticStart {
    /// A plain start of the game, handed over: check for an update, then play or update.
    AfterGame,
    /// The copy an automatic update put in place: play.
    PlayAfterUpdate,
}

impl AutomaticStart {
    /// The automatic run that a start's hint names, if it names one.
    pub(crate) fn of(hint: &StartHint) -> Option<Self> {
        match hint {
            StartHint::AutomaticRun => Some(Self::AfterGame),
            StartHint::PlayAfterUpdate(_) => Some(Self::PlayAfterUpdate),
            _ => None,
        }
    }
}

/// What an automatic run has come to: nothing yet, a start it has claimed, the game started, or a
/// course the start-up path must not follow with a start of its own. A run that ends, or panics,
/// while nothing has settled it plays from the start-up path instead, so that a missing window
/// never costs the game. Whichever of the run and the start-up path claims the start first is the
/// one that starts anything: each claims it before it acts, so that the game is never started by
/// both.
#[derive(Debug, Default)]
pub(crate) struct Settled(AtomicU8);

impl Settled {
    /// Claims the start for the run before it plays, updates or opens a window: false when the
    /// start-up path has taken it over, and the run then starts nothing.
    pub(crate) fn claim(&self) -> bool {
        match self
            .0
            .compare_exchange(PENDING, CLAIMED, Ordering::AcqRel, Ordering::Acquire)
        {
            Ok(_) => true,
            Err(found) => found == CLAIMED,
        }
    }

    /// The game the run claimed the start for has started.
    pub(crate) fn played(&self) {
        self.after_claim(PLAYED);
    }

    /// A window, an update's job, or a refused start now decides what follows the claimed start.
    pub(crate) fn commit(&self) {
        self.after_claim(COMMITTED);
    }

    /// Takes the start over for the start-up path, to play it without a window: only while nothing
    /// has settled the run. Whether it did.
    pub(crate) fn take_over(&self) -> bool {
        self.0
            .compare_exchange(PENDING, TAKEN_OVER, Ordering::AcqRel, Ordering::Acquire)
            .is_ok()
    }

    /// Whether nothing has settled the run yet.
    pub(crate) fn is_pending(&self) -> bool {
        self.0.load(Ordering::Acquire) == PENDING
    }

    fn has_played(&self) -> bool {
        self.0.load(Ordering::Acquire) == PLAYED
    }

    /// The course a claimed start settles on; the first stands.
    fn after_claim(&self, how: u8) {
        let _ = self
            .0
            .compare_exchange(CLAIMED, how, Ordering::AcqRel, Ordering::Acquire);
    }
}

/// What an automatic run asks of the outside: the bounded check's answer and the end of a check
/// that answered late, an update's start on the scroll, a game start without a window, an ordinary
/// window, whether one stands, and the end of the event loop. The tests give a recording one.
pub(crate) trait AutomaticEffects: Send + Sync {
    /// The update check for the installation at `folder`, answered within AUTO_CHECK_WAIT.
    fn check(&self, folder: &Path) -> CheckAnswer;
    /// Waits, up to AUTO_CHECK_FINISH, for a check that answered late to end and keep its answer
    /// for the next start, which it would not once the process has gone.
    fn finish_check(&self);
    /// Plans the update of the installation at `folder` to `release`, starts its job, and builds
    /// the scroll that shows it.
    fn start_update(&self, folder: &Path, release: &Version) -> Result<(), LauncherError>;
    /// Starts the game of the installation at `folder` without a window, giving its process id.
    fn play(&self, folder: &Path) -> Result<u32, LauncherError>;
    /// Builds the window as an ordinary start does, opening as the session's hint says; a window
    /// already standing stays as it is.
    fn open_window(&self) -> Result<(), LauncherError>;
    /// Whether the window stands.
    fn window_stands(&self) -> bool;
    /// Ends the event loop, and so the process, with `code`.
    fn exit(&self, code: u8);
}

/// The running program's effects.
pub(crate) struct NativeEffects<R: Runtime> {
    app: AppHandle<R>,
    args: WindowArgs,
    /// The check that answered late, until it is waited for.
    pending: Mutex<Option<PendingCheck>>,
}

impl<R: Runtime> NativeEffects<R> {
    pub(crate) fn new(app: AppHandle<R>, args: WindowArgs) -> Self {
        Self {
            app,
            args,
            pending: Mutex::new(None),
        }
    }

    fn session(&self) -> Arc<Session> {
        self.app.state::<Services>().session.clone()
    }
}

impl<R: Runtime> AutomaticEffects for NativeEffects<R> {
    fn check(&self, folder: &Path) -> CheckAnswer {
        let checked = bounded_check(self.session(), folder.to_owned(), AUTO_CHECK_WAIT);
        *lock(&self.pending) = checked.pending;
        checked.answer
    }

    fn finish_check(&self) {
        let Some(pending) = lock(&self.pending).take() else {
            return;
        };
        let ended = pending.finish_within(AUTO_CHECK_FINISH);
        self.session().log().line(
            Level::Info,
            &if ended {
                "The late update check ended and kept its answer".to_owned()
            } else {
                format!("The late update check had not ended within {AUTO_CHECK_FINISH:?}")
            },
        );
    }

    fn start_update(&self, folder: &Path, release: &Version) -> Result<(), LauncherError> {
        let session = self.session();
        let plan = session.plan_update(folder, UpdateFrom::Auto)?;
        let job = Arc::new(AutomaticJob::new(
            release.clone(),
            session.clone(),
            Arc::new(Self::new(self.app.clone(), self.args.clone())),
        ));
        update_on_the_scroll(&self.app, &plan.plan_id, &plan.folder, job, || {
            crate::window::build_window(&self.app, &self.args, &session, false)
                .map(|_| ())
                .map_err(|error| error.to_string())
        })
    }

    fn play(&self, folder: &Path) -> Result<u32, LauncherError> {
        self.session().play(folder).map(|game| game.id())
    }

    fn open_window(&self) -> Result<(), LauncherError> {
        if self.window_stands() {
            return Ok(());
        }
        crate::window::build_window(&self.app, &self.args, &self.session(), false)
            .map(|_| ())
            .map_err(|error| LauncherError::io(&io::Error::other(error)))
    }

    fn window_stands(&self) -> bool {
        self.app.get_webview_window(WINDOW_LABEL).is_some()
    }

    fn exit(&self, code: u8) {
        self.app.exit(i32::from(code));
    }
}

fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(|error| error.into_inner())
}

/// Starts the job of the update the plan `plan_id` for `folder` names, as an automatic run's,
/// before the scroll that shows it, then builds the scroll with `build`, once the session's hint
/// names the update for it. An update nobody sees is no update on the scroll: when the scroll
/// cannot be built the job is stopped, so that, taken back, it holds its release back and plays,
/// as a refused update does. The job may not yet have told a phase or a hold, where a cancel is
/// refused, and nobody is left to ask again: the stop is kept until the job reaches one.
pub(crate) fn update_on_the_scroll<R: Runtime>(
    app: &AppHandle<R>,
    plan_id: &str,
    folder: &str,
    job: Arc<AutomaticJob>,
    build: impl FnOnce() -> Result<(), String>,
) -> Result<(), LauncherError> {
    let services = app.state::<Services>();
    let session = services.session.clone();
    let job_id = services.start_automatic_update(app, plan_id, folder, job)?;
    session.set_start_hint(StartHint::AutomaticUpdate);
    if let Err(error) = build() {
        session.log().line(
            Level::Error,
            &format!("The automatic update's window could not be built: {error}; stopping it"),
        );
        if let Err(refused) = session.cancel_when_permitted(&job_id) {
            session.log().line(
                Level::Error,
                &format!("Stopping the automatic update failed: {}", refused.detail),
            );
        }
    }
    Ok(())
}

/// An automatic update's job as its sink ends it: the release the run set out to apply, and the
/// session and effects that hold that release back and play.
pub(crate) struct AutomaticJob {
    release: Version,
    session: Arc<Session>,
    effects: Arc<dyn AutomaticEffects>,
}

impl AutomaticJob {
    pub(crate) fn new(
        release: Version,
        session: Arc<Session>,
        effects: Arc<dyn AutomaticEffects>,
    ) -> Self {
        Self {
            release,
            session,
            effects,
        }
    }

    /// What follows the job's end, when `event` is its last.
    pub(crate) fn after(&self, event: &JobEvent) -> Option<AfterAutomaticJob> {
        JobFinished::of(&self.release, event).map(|finished| after_job(&finished))
    }
}

/// Ends an automatic update's job by playing from this process, as a hand-over ends one: holds the
/// release `hold` back first when given, starts the game of the installation at `root`, then lets
/// the process go. A refused start is logged and keeps the process while its window shows the
/// job's end, where Continue leads to Play; with no window standing, the process leaves instead.
pub(crate) fn job_ended(
    steps: &dyn HandOver,
    job: &AutomaticJob,
    log: &LauncherLog,
    root: &Path,
    hold: Option<&Version>,
) -> Result<(), LauncherError> {
    if let Some(version) = hold
        && let Err(error) = job.session.hold_automatic_update(root, version)
    {
        log.line(
            Level::Warn,
            &format!("Holding back the automatic update failed: {}", error.detail),
        );
    }
    let pid = job.effects.play(root).inspect_err(|error| {
        log.line(
            Level::Error,
            &format!(
                "Playing after the automatic update was refused: {}",
                error.detail
            ),
        );
    })?;
    steps.destroy_single_instance();
    log.line(Level::Info, &format!("automaticPlay {pid}"));
    steps.flush_log();
    steps.exit();
    Ok(())
}

/// Begins the run in `setup` instead of building the window, on a thread of its own, so that the
/// event loop never waits for it. Gives the thread, which the program lets go.
pub(crate) fn begin<R: Runtime>(
    app: &AppHandle<R>,
    services: &Services,
    start: AutomaticStart,
    args: WindowArgs,
    settled: Arc<Settled>,
) -> Option<JoinHandle<()>> {
    let effects = services.automatic(app, args);
    let session = services.session.clone();
    let slot = app.state::<Arc<WindowSlot>>().inner().clone();
    slot.set_deciding(true);
    let deciding = Deciding(slot);
    let (run_effects, run_session) = (effects.clone(), session.clone());
    let spawned = thread::Builder::new()
        .name(RUN_THREAD.into())
        .spawn(move || {
            let _deciding = deciding;
            carry_out(&run_session, run_effects.as_ref(), start, &settled);
        });
    match spawned {
        Ok(run) => Some(run),
        Err(error) => {
            session.log().line(
                Level::Error,
                &format!("The automatic run could not start: {error}"),
            );
            // Nothing settled the run: the start-up path plays once the loop has ended.
            effects.exit(EXIT_REFUSED);
            None
        }
    }
}

/// Ends the slot's deciding mark however the run ends.
struct Deciding(Arc<WindowSlot>);

impl Drop for Deciding {
    fn drop(&mut self) {
        self.0.set_deciding(false);
    }
}

/// Decides and carries out the run, then asks for the end of the event loop it leads to. A panic
/// is logged: a run it stopped before anything settled leaves for the start-up path to play, one
/// that had played leaves as it would have, and one with a window keeps it; one that claimed the
/// start but has no window to keep leaves as refused, never to play twice, its job, if any, ending
/// the process itself.
fn carry_out(
    session: &Session,
    effects: &dyn AutomaticEffects,
    start: AutomaticStart,
    settled: &Settled,
) {
    let code = match catch_unwind(AssertUnwindSafe(|| run(session, effects, start, settled))) {
        Ok(code) => code,
        Err(_) => {
            session
                .log()
                .line(Level::Error, "The automatic run panicked");
            if settled.is_pending() {
                Some(EXIT_REFUSED)
            } else if settled.has_played() {
                Some(EXIT_OK)
            } else if effects.window_stands() {
                None
            } else {
                Some(EXIT_REFUSED)
            }
        }
    };
    if let Some(code) = code {
        effects.exit(code);
    }
}

/// The run's course, carried out: the end of the event loop it asks for, with the code a refusal
/// leaves for the start-up path to play after, or none while a window or an update's job keeps
/// the process.
fn run(
    session: &Session,
    effects: &dyn AutomaticEffects,
    start: AutomaticStart,
    settled: &Settled,
) -> Option<u8> {
    let log = session.log();
    let view = match session.open() {
        Ok(view) => view,
        Err(error) => {
            log.line(
                Level::Warn,
                &format!(
                    "The automatic run could not open its installation: {}",
                    error.detail
                ),
            );
            return Some(EXIT_REFUSED);
        }
    };
    // The game handed its start to the launcher copy in its own folder: no other folder is the
    // run's to play or change.
    if view.started_by != StartedBy::OwnFolder {
        log.line(
            Level::Warn,
            &format!(
                "The automatic run's own folder holds no installation; it found {}",
                view.start.path
            ),
        );
        return Some(EXIT_REFUSED);
    }
    let folder = PathBuf::from(&view.start.path);
    if start == AutomaticStart::PlayAfterUpdate {
        return play(effects, log, &folder, settled);
    }
    let mode = view.start.mode;
    let automatic_updates = automatic_updates(&folder, log);
    // A check can change nothing for a folder the run would not update anyway.
    let answer = if matches!(mode, Mode::Launch | Mode::Update) && automatic_updates {
        effects.check(&folder)
    } else {
        CheckAnswer::Nothing
    };
    let held = session.automatic_update_held(&folder);
    let decided = course(&AutomaticInputs {
        mode,
        automatic_updates,
        answer: answer.clone(),
        held: held.as_ref(),
        now: session.now(),
    });
    log.line(
        Level::Info,
        &format!(
            "Automatic run: mode {mode:?}; automatic updates {automatic_updates}; check \
             {answer:?}; held {held:?}; course {decided:?}"
        ),
    );
    // Past a play, the run claims the start before anything it starts: should the start-up path
    // have taken it over meanwhile, that plays, and the run starts nothing.
    if decided != AutomaticCourse::Play && !settled.claim() {
        return taken_over(log);
    }
    match decided {
        AutomaticCourse::Play => {
            let code = play(effects, log, &folder, settled);
            // A check that answered late keeps its answer only if the process outlives it.
            if answer == CheckAnswer::Late && settled.has_played() {
                effects.finish_check();
            }
            code
        }
        AutomaticCourse::Update { version } => match effects.start_update(&folder, &version) {
            Ok(()) => {
                settled.commit();
                None
            }
            Err(error) => {
                log.line(
                    Level::Warn,
                    &format!(
                        "The automatic update to {version} was refused: {} ({}): {}",
                        error.code, error.rule, error.detail
                    ),
                );
                if let Err(error) = session.hold_automatic_update(&folder, &version) {
                    log.line(
                        Level::Warn,
                        &format!("Holding back the automatic update failed: {}", error.detail),
                    );
                }
                play(effects, log, &folder, settled)
            }
        },
        AutomaticCourse::OpenWindow => {
            // Unfinished work or a problem is the window's to show; the game never starts here.
            settled.commit();
            opened(effects, log)
        }
    }
}

/// Starts nothing, the start-up path having taken the start over: it plays.
fn taken_over(log: &LauncherLog) -> Option<u8> {
    log.line(
        Level::Info,
        "The start-up path took the automatic start over; the run starts nothing",
    );
    None
}

/// Plays from this process: started, the game leaves the process free to go; refused, the window
/// opens as an ordinary start, where Play shows why, since a start from the start-up path would
/// only be refused again.
fn play(
    effects: &dyn AutomaticEffects,
    log: &LauncherLog,
    folder: &Path,
    settled: &Settled,
) -> Option<u8> {
    if !settled.claim() {
        return taken_over(log);
    }
    match effects.play(folder) {
        Ok(pid) => {
            settled.played();
            log.line(Level::Info, &format!("Automatic run played: game {pid}"));
            Some(EXIT_OK)
        }
        Err(error) => {
            settled.commit();
            log.line(
                Level::Warn,
                &format!(
                    "The automatic run could not start the game: {} ({}): {}",
                    error.code, error.rule, error.detail
                ),
            );
            opened(effects, log)
        }
    }
}

/// Opens the window, or, when even that fails, asks to end the event loop as refused.
fn opened(effects: &dyn AutomaticEffects, log: &LauncherLog) -> Option<u8> {
    match effects.open_window() {
        Ok(()) => None,
        Err(error) => {
            log.line(
                Level::Error,
                &format!("The automatic run's window failed: {}", error.detail),
            );
            Some(EXIT_REFUSED)
        }
    }
}

/// Whether the installation's launch settings, read again, say to update. As the game reads them,
/// a file that is absent or cannot be read says no.
fn automatic_updates(folder: &Path, log: &LauncherLog) -> bool {
    let read = InstallFolder::at(folder)
        .map_err(|error| error.to_string())
        .and_then(|installation| {
            gdl_install::read_launch_settings(&installation).map_err(|error| error.to_string())
        });
    match read {
        Ok(settings) => settings.is_some_and(|settings| settings.automatic_updates()),
        Err(error) => {
            log.line(Level::Warn, &format!("Reading launch settings: {error}"));
            false
        }
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use std::fs;
    use std::sync::atomic::AtomicBool;
    use std::sync::{Condvar, Mutex, MutexGuard};
    use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

    use gdl_fixtures::{InstallFixture, RuntimeFiles, pretty_json};
    use gdl_install::{
        DiscTrust, JOURNAL_DIR, JOURNAL_SCHEMA, LAUNCH_SETTINGS, LaunchSettings, MIN_LAUNCHER,
        Previous, STATE_DIR, installed_launcher_name,
    };
    use gdl_release::{FeedConfig, Platform, ProxySettings};
    use gdl_session::error::ChangesView;
    use gdl_session::handing_over::AfterUpdate;
    use gdl_session::job::{JobResult, JobSink, Outcome};
    use gdl_session::session::SessionEnv;
    use serde_json::json;
    use tauri::test::MockRuntime;

    use super::*;
    use crate::events::{ChannelSink, CopyStart, JobWindow, Taskbar};

    const VERSION: &str = "1.0.0-beta";
    /// The release the checks in these tests offer.
    const RELEASE: &str = "1.0.1";
    /// What the recorded game start answers.
    const GAME_PID: u32 = 4242;
    /// A run on another thread reports within this wait.
    const WAIT: Duration = Duration::from_secs(10);

    fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
        mutex.lock().unwrap_or_else(|error| error.into_inner())
    }

    fn now() -> SystemTime {
        UNIX_EPOCH + Duration::from_secs(1_700_000_000)
    }

    fn release() -> Version {
        Version::parse(RELEASE).unwrap()
    }

    fn platform() -> Platform {
        Platform::of_this_build().expect("the launcher checks run on supported platforms")
    }

    fn refusal(what: &str) -> LauncherError {
        LauncherError::io(&io::Error::other(format!("synthetic {what} refusal")))
    }

    /// Records what a run asked of the outside, answering as each test tells it to.
    #[derive(Default)]
    pub(crate) struct Recorded {
        calls: Mutex<Vec<String>>,
        folders: Mutex<Vec<PathBuf>>,
        changed: Condvar,
        answer: Mutex<Option<CheckAnswer>>,
        refuse_update: AtomicBool,
        refuse_play: AtomicBool,
        refuse_window: AtomicBool,
        panic_check: AtomicBool,
        panic_window: AtomicBool,
        window_standing: AtomicBool,
        /// Whether a check waits, as one at the feed does, until the test lets it answer.
        check_held: Mutex<bool>,
    }

    impl Recorded {
        fn answering(answer: CheckAnswer) -> Arc<Self> {
            let recorded = Arc::new(Self::default());
            *lock(&recorded.answer) = Some(answer);
            recorded
        }

        fn record(&self, call: String, folder: Option<&Path>) {
            lock(&self.calls).push(call);
            if let Some(folder) = folder {
                lock(&self.folders).push(folder.to_owned());
            }
            self.changed.notify_all();
        }

        pub(crate) fn calls(&self) -> Vec<String> {
            lock(&self.calls).clone()
        }

        /// Lets a held check answer.
        fn release_check(&self) {
            *lock(&self.check_held) = false;
            self.changed.notify_all();
        }

        fn wait_for(&self, call: &str) -> Vec<String> {
            let (calls, _) = self
                .changed
                .wait_timeout_while(lock(&self.calls), WAIT, |calls| {
                    !calls.iter().any(|found| found == call)
                })
                .unwrap_or_else(|error| error.into_inner());
            calls.clone()
        }
    }

    impl AutomaticEffects for Recorded {
        fn check(&self, folder: &Path) -> CheckAnswer {
            self.record("check".into(), Some(folder));
            assert!(
                !self.panic_check.load(Ordering::Acquire),
                "synthetic check panic"
            );
            let _held = self
                .changed
                .wait_timeout_while(lock(&self.check_held), WAIT, |held| *held)
                .unwrap_or_else(|error| error.into_inner());
            lock(&self.answer).clone().unwrap_or(CheckAnswer::Nothing)
        }

        fn finish_check(&self) {
            self.record("finishCheck".into(), None);
        }

        fn start_update(&self, folder: &Path, release: &Version) -> Result<(), LauncherError> {
            self.record(format!("startUpdate {release}"), Some(folder));
            if self.refuse_update.load(Ordering::Acquire) {
                Err(refusal("plan"))
            } else {
                Ok(())
            }
        }

        fn play(&self, folder: &Path) -> Result<u32, LauncherError> {
            self.record("play".into(), Some(folder));
            if self.refuse_play.load(Ordering::Acquire) {
                Err(refusal("launch"))
            } else {
                Ok(GAME_PID)
            }
        }

        fn open_window(&self) -> Result<(), LauncherError> {
            self.record("openWindow".into(), None);
            assert!(
                !self.panic_window.load(Ordering::Acquire),
                "synthetic window panic"
            );
            if self.refuse_window.load(Ordering::Acquire) {
                Err(refusal("window"))
            } else {
                Ok(())
            }
        }

        fn window_stands(&self) -> bool {
            self.window_standing.load(Ordering::Acquire)
        }

        fn exit(&self, code: u8) {
            self.record(format!("exit {code}"), None);
        }
    }

    /// Records the process steps a job's end takes, without starting or ending anything.
    #[derive(Default)]
    struct Steps(Mutex<Vec<String>>);

    impl Steps {
        fn calls(&self) -> Vec<String> {
            lock(&self.0).clone()
        }
    }

    impl HandOver for Steps {
        fn dispatch(&self, work: Box<dyn FnOnce() + Send>) -> Result<(), LauncherError> {
            lock(&self.0).push("dispatch".into());
            work();
            Ok(())
        }

        fn destroy_single_instance(&self) {
            lock(&self.0).push("destroy".into());
        }

        fn start_copy(&self, _: &Path, kind: CopyStart) -> Result<u32, LauncherError> {
            lock(&self.0).push(format!("start {kind:?}"));
            Ok(77)
        }

        fn flush_log(&self) {
            lock(&self.0).push("flush".into());
        }

        fn exit(&self) {
            lock(&self.0).push("exit".into());
        }
    }

    /// Records a job's window effects; a window built for the job stands unless told otherwise.
    struct Window {
        present: bool,
        calls: Mutex<Vec<String>>,
    }

    impl Window {
        fn new(present: bool) -> Arc<Self> {
            Arc::new(Self {
                present,
                calls: Mutex::new(Vec::new()),
            })
        }

        fn calls(&self) -> Vec<String> {
            lock(&self.calls).clone()
        }
    }

    impl JobWindow for Window {
        fn taskbar(&self, _: Taskbar) {}

        fn install_changed(&self, _: &str) {}

        fn close_if_asked(&self) {
            lock(&self.calls).push("close".into());
        }

        fn keep_open(&self) {
            lock(&self.calls).push("keepOpen".into());
        }

        fn finished(&self, hand_over: bool) {
            lock(&self.calls).push(format!("finished {hand_over}"));
        }

        fn handed_over(&self) {
            lock(&self.calls).push("handedOver".into());
        }

        fn present(&self) -> bool {
            self.present
        }
    }

    /// An installation whose own launcher copy runs the automatic start, with its launch settings
    /// written as `automatic` says, or none.
    struct Case {
        _root: tempfile::TempDir,
        folder: PathBuf,
        session: Arc<Session>,
    }

    impl Case {
        fn new(automatic: Option<bool>, hint: StartHint) -> Self {
            let root = tempfile::tempdir().unwrap();
            let folder = root.path().join("Gauntlet Dark Legacy");
            InstallFixture::write(
                &folder,
                RuntimeFiles::standard(platform().as_str(), VERSION),
            )
            .unwrap();
            if let Some(on) = automatic {
                fs::write(
                    folder.join(STATE_DIR).join(LAUNCH_SETTINGS),
                    LaunchSettings::fresh(installed_launcher_name(platform()), on),
                )
                .unwrap();
            }
            let session = Arc::new(Session::new(
                SessionEnv {
                    running: Version::parse(VERSION).unwrap(),
                    commit: None,
                    features: &[],
                    platform: Some(platform()),
                    web_engine: None,
                    web_engine_defaults: Vec::new(),
                    own: Ok(None),
                    own_path: Some(folder.join(installed_launcher_name(platform()))),
                    home: root.path().join("home"),
                    config_dir: root.path().join("config"),
                    local_data_dir: root.path().join("local"),
                    environment: Vec::new(),
                    feed: FeedConfig::github(VERSION, ProxySettings::none()),
                    now,
                    disc_trust: DiscTrust::shipped(),
                },
                &WindowArgs::default(),
                hint,
            ));
            Self {
                _root: root,
                folder,
                session,
            }
        }

        fn automatic(on: bool) -> Self {
            Self::new(Some(on), StartHint::AutomaticRun)
        }

        fn run(&self, effects: &Recorded) -> (Option<u8>, Settled) {
            let settled = Settled::default();
            let code = run(&self.session, effects, AutomaticStart::AfterGame, &settled);
            (code, settled)
        }

        fn held(&self) -> Option<String> {
            self.session
                .automatic_update_held(&self.folder)
                .map(|held| held.version)
        }

        /// An automatic update's sink for this installation's job, its effects and window recorded.
        fn sink(
            &self,
            effects: Arc<Recorded>,
            window: Arc<Window>,
            steps: Arc<Steps>,
        ) -> ChannelSink {
            // The run opened its own folder before it planned the job.
            self.session.open().unwrap();
            ChannelSink::automatic(
                |_| true,
                window,
                steps,
                self.session.log().clone(),
                self.folder.to_str().unwrap().into(),
                Arc::new(AutomaticJob::new(release(), self.session.clone(), effects)),
            )
        }
    }

    fn finished(
        outcome: Outcome,
        changes: ChangesView,
        result: Option<JobResult>,
        error: Option<LauncherError>,
    ) -> JobEvent {
        JobEvent::Finished {
            outcome,
            changes,
            result,
            error,
        }
    }

    /// The updated page's result, handing over as `hand_over` says.
    fn updated(hand_over: bool) -> JobResult {
        let mut result = gdl_session::check_states::page_states()
            .into_iter()
            .find(|state| state.id == "w4-updated")
            .and_then(|state| state.events)
            .into_iter()
            .flatten()
            .find_map(|event| match event {
                JobEvent::Finished {
                    result: Some(result @ JobResult::Updated { .. }),
                    ..
                } => Some(result),
                _ => None,
            })
            .expect("the updated page keeps its result");
        if let JobResult::Updated {
            hand_over: handed, ..
        } = &mut result
        {
            *handed = hand_over;
        }
        result
    }

    #[test]
    fn an_automatic_run_with_no_offer_plays_once_without_a_window() {
        let case = Case::automatic(true);
        let effects = Recorded::answering(CheckAnswer::Nothing);
        let (code, settled) = case.run(&effects);
        assert_eq!(code, Some(EXIT_OK));
        assert_eq!(effects.calls(), ["check", "play"]);
        assert_eq!(*lock(&effects.folders), vec![case.folder.clone(); 2]);
        assert!(!settled.is_pending() && settled.has_played());
        assert_eq!(case.held(), None);
    }

    #[test]
    fn settings_that_say_no_play_without_a_check() {
        for automatic in [Some(false), None] {
            let case = Case::new(automatic, StartHint::AutomaticRun);
            let effects = Recorded::answering(CheckAnswer::Release { version: release() });
            assert_eq!(case.run(&effects).0, Some(EXIT_OK));
            assert_eq!(effects.calls(), ["play"]);
        }
    }

    #[test]
    fn an_automatic_run_with_an_offer_starts_the_update_and_hands_over_to_play() {
        let case = Case::automatic(true);
        let effects = Recorded::answering(CheckAnswer::Release { version: release() });
        let (code, settled) = case.run(&effects);
        // The update's job and its scroll keep the process; nothing plays yet.
        assert_eq!(code, None);
        assert_eq!(
            effects.calls(),
            ["check", format!("startUpdate {RELEASE}").as_str()]
        );
        assert!(!settled.is_pending() && !settled.has_played());
        // The applied update hands over to the new copy, which plays, and this one never does.
        let (window, steps) = (Window::new(true), Arc::new(Steps::default()));
        let sink = case.sink(effects.clone(), window.clone(), steps.clone());
        sink.send(&finished(
            Outcome::Succeeded,
            ChangesView::Committed,
            Some(updated(true)),
            None,
        ));
        assert_eq!(
            steps.calls(),
            [
                "dispatch",
                "start PlayAfterUpdate",
                "destroy",
                "flush",
                "exit"
            ]
        );
        assert_eq!(window.calls(), ["finished true", "handedOver"]);
        assert_eq!(effects.calls().len(), 2, "{:?}", effects.calls());
        assert_eq!(case.held(), None);
    }

    #[test]
    fn an_applied_update_without_a_hand_over_plays_here() {
        let case = Case::automatic(true);
        let effects = Arc::new(Recorded::default());
        let (window, steps) = (Window::new(true), Arc::new(Steps::default()));
        let sink = case.sink(effects.clone(), window.clone(), steps.clone());
        sink.send(&finished(
            Outcome::Succeeded,
            ChangesView::Committed,
            Some(updated(false)),
            None,
        ));
        assert_eq!(effects.calls(), ["play"]);
        assert_eq!(steps.calls(), ["dispatch", "destroy", "flush", "exit"]);
        assert_eq!(window.calls(), ["finished true", "handedOver"]);
        assert_eq!(case.held(), None);
    }

    #[test]
    fn a_held_offer_plays_without_updating() {
        let case = Case::automatic(true);
        case.session.open().unwrap();
        case.session
            .hold_automatic_update(&case.folder, &release())
            .unwrap();
        let effects = Recorded::answering(CheckAnswer::Release { version: release() });
        assert_eq!(case.run(&effects).0, Some(EXIT_OK));
        assert_eq!(effects.calls(), ["check", "play"]);
        // Another release is not the one held back.
        let next = Version::parse("1.0.2").unwrap();
        let effects = Recorded::answering(CheckAnswer::Release {
            version: next.clone(),
        });
        assert_eq!(case.run(&effects).0, None);
        assert_eq!(
            effects.calls(),
            ["check", format!("startUpdate {next}").as_str()]
        );
    }

    #[test]
    fn a_late_answer_plays() {
        for answer in [CheckAnswer::Late, CheckAnswer::Failed] {
            let case = Case::automatic(true);
            let effects = Recorded::answering(answer.clone());
            assert_eq!(case.run(&effects).0, Some(EXIT_OK));
            // A late check is waited for once the game has started, so that it keeps its answer.
            if answer == CheckAnswer::Late {
                assert_eq!(effects.calls(), ["check", "play", "finishCheck"]);
            } else {
                assert_eq!(effects.calls(), ["check", "play"]);
            }
            assert_eq!(case.held(), None);
        }
        // The process leaves only once the late check has ended.
        let case = Case::automatic(true);
        let effects = Recorded::answering(CheckAnswer::Late);
        carry_out(
            &case.session,
            effects.as_ref(),
            AutomaticStart::AfterGame,
            &Settled::default(),
        );
        assert_eq!(effects.calls(), ["check", "play", "finishCheck", "exit 0"]);
        // A late check before a refused play leaves its window open and is not waited for.
        let effects = Recorded::answering(CheckAnswer::Late);
        effects.refuse_play.store(true, Ordering::Release);
        assert_eq!(case.run(&effects).0, None);
        assert_eq!(effects.calls(), ["check", "play", "openWindow"]);
    }

    #[test]
    fn a_start_the_start_up_path_took_over_is_never_started_by_the_run() {
        // The start-up path plays once it has taken the start over: the run then plays, updates
        // and opens nothing, whatever it decided.
        for answer in [
            CheckAnswer::Nothing,
            CheckAnswer::Release { version: release() },
        ] {
            let case = Case::automatic(true);
            let effects = Recorded::answering(answer);
            let settled = Settled::default();
            assert!(settled.take_over());
            let code = run(
                &case.session,
                effects.as_ref(),
                AutomaticStart::AfterGame,
                &settled,
            );
            assert_eq!(code, None);
            assert_eq!(effects.calls(), ["check"]);
            assert!(!settled.has_played() && !settled.is_pending());
        }
        // Nor does a run open a window for a folder it would recover.
        let case = Case::automatic(true);
        let journal = case
            .folder
            .join(STATE_DIR)
            .join(JOURNAL_DIR)
            .join(gdl_install::expansions::N64_JOURNAL);
        fs::create_dir_all(journal.parent().unwrap()).unwrap();
        fs::write(
            &journal,
            pretty_json(&json!({"schema": JOURNAL_SCHEMA, "minLauncher": MIN_LAUNCHER})),
        )
        .unwrap();
        let effects = Recorded::answering(CheckAnswer::Nothing);
        let settled = Settled::default();
        assert!(settled.take_over());
        assert_eq!(
            run(
                &case.session,
                effects.as_ref(),
                AutomaticStart::AfterGame,
                &settled
            ),
            None
        );
        assert!(effects.calls().is_empty());
        // And a run that has claimed the start keeps the start-up path from taking it over.
        let settled = Settled::default();
        assert!(settled.claim() && settled.claim());
        assert!(!settled.take_over());
    }

    #[test]
    fn a_window_that_panicked_as_it_opened_leaves_unless_one_stands() {
        for standing in [false, true] {
            let case = Case::automatic(true);
            let journal = case
                .folder
                .join(STATE_DIR)
                .join(JOURNAL_DIR)
                .join(gdl_install::expansions::N64_JOURNAL);
            fs::create_dir_all(journal.parent().unwrap()).unwrap();
            fs::write(
                &journal,
                pretty_json(&json!({"schema": JOURNAL_SCHEMA, "minLauncher": MIN_LAUNCHER})),
            )
            .unwrap();
            let effects = Recorded::answering(CheckAnswer::Nothing);
            effects.panic_window.store(true, Ordering::Release);
            effects.window_standing.store(standing, Ordering::Release);
            let settled = Settled::default();
            carry_out(
                &case.session,
                effects.as_ref(),
                AutomaticStart::AfterGame,
                &settled,
            );
            // The run claimed the start, so the start-up path never plays it after the panic.
            assert!(!settled.is_pending() && !settled.has_played());
            if standing {
                assert_eq!(effects.calls(), ["openWindow"]);
            } else {
                assert_eq!(effects.calls(), ["openWindow", "exit 1"]);
            }
        }
    }

    #[test]
    fn a_deciding_run_keeps_the_process_until_it_has_decided() {
        let case = Case::automatic(true);
        let effects = Recorded::answering(CheckAnswer::Nothing);
        *lock(&effects.check_held) = true;
        let services = Services::new(
            crate::commands::RunMode::Window,
            case.session.clone(),
            Arc::new(crate::dialogs::RefusingDialogs),
            Arc::new(crate::opening::RefusingOpening),
        )
        .with_automatic(effects.clone());
        let slot = Arc::new(WindowSlot::default());
        let app = tauri::test::mock_builder()
            .manage(services)
            .manage(slot.clone())
            .build(crate::context::<MockRuntime>())
            .unwrap();
        assert!(!slot.prevent_exit(None, false));
        let run = begin(
            app.handle(),
            &app.state::<Services>(),
            AutomaticStart::AfterGame,
            WindowArgs::default(),
            Arc::new(Settled::default()),
        )
        .unwrap();
        // Held at the feed, the run keeps an exit nobody asked for from ending the process.
        effects.wait_for("check");
        assert!(slot.prevent_exit(None, false));
        effects.release_check();
        run.join().unwrap();
        assert_eq!(effects.calls(), ["check", "play", "exit 0"]);
        assert!(!slot.prevent_exit(None, false));
        // A run that panics lets the mark go all the same.
        let effects = Recorded::answering(CheckAnswer::Nothing);
        effects.panic_check.store(true, Ordering::Release);
        let services = Services::new(
            crate::commands::RunMode::Window,
            case.session.clone(),
            Arc::new(crate::dialogs::RefusingDialogs),
            Arc::new(crate::opening::RefusingOpening),
        )
        .with_automatic(effects.clone());
        let slot = Arc::new(WindowSlot::default());
        let app = tauri::test::mock_builder()
            .manage(services)
            .manage(slot.clone())
            .build(crate::context::<MockRuntime>())
            .unwrap();
        let run = begin(
            app.handle(),
            &app.state::<Services>(),
            AutomaticStart::AfterGame,
            WindowArgs::default(),
            Arc::new(Settled::default()),
        )
        .unwrap();
        run.join().unwrap();
        assert!(!slot.prevent_exit(None, false));
    }

    #[test]
    fn a_refused_update_plan_is_held_then_plays() {
        let case = Case::automatic(true);
        let effects = Recorded::answering(CheckAnswer::Release { version: release() });
        effects.refuse_update.store(true, Ordering::Release);
        let (code, settled) = case.run(&effects);
        assert_eq!(code, Some(EXIT_OK));
        assert_eq!(
            effects.calls(),
            ["check", format!("startUpdate {RELEASE}").as_str(), "play"]
        );
        assert!(settled.has_played());
        assert_eq!(case.held(), Some(RELEASE.to_owned()));
        // The next start plays at once, without trying the refused release again.
        let effects = Recorded::answering(CheckAnswer::Release { version: release() });
        assert_eq!(case.run(&effects).0, Some(EXIT_OK));
        assert_eq!(effects.calls(), ["check", "play"]);
    }

    #[test]
    fn a_recover_folder_opens_w13_and_does_not_play() {
        let case = Case::automatic(true);
        let journal = case
            .folder
            .join(STATE_DIR)
            .join(JOURNAL_DIR)
            .join(gdl_install::expansions::N64_JOURNAL);
        fs::create_dir_all(journal.parent().unwrap()).unwrap();
        fs::write(
            &journal,
            pretty_json(&json!({"schema": JOURNAL_SCHEMA, "minLauncher": MIN_LAUNCHER})),
        )
        .unwrap();
        let effects = Recorded::answering(CheckAnswer::Release { version: release() });
        let (code, settled) = case.run(&effects);
        assert_eq!(code, None);
        assert_eq!(effects.calls(), ["openWindow"]);
        assert!(!settled.is_pending() && !settled.has_played());
        // The window it opened routes to the recovery page, as an ordinary start would.
        let view = case.session.open().unwrap();
        assert_eq!((view.start.mode, view.hint), (Mode::Recover, "none"));
        // A window that cannot be built leaves, and never for the start-up path to play.
        let effects = Recorded::answering(CheckAnswer::Nothing);
        effects.refuse_window.store(true, Ordering::Release);
        let (code, settled) = case.run(&effects);
        assert_eq!(code, Some(EXIT_REFUSED));
        assert!(!settled.is_pending());
    }

    #[test]
    fn a_cancelled_automatic_update_is_held_then_plays() {
        for (outcome, changes) in [
            (Outcome::Cancelled, ChangesView::None),
            (Outcome::Cancelled, ChangesView::RolledBack),
            (Outcome::Failed, ChangesView::RolledBack),
        ] {
            let case = Case::automatic(true);
            let effects = Arc::new(Recorded::default());
            let (window, steps) = (Window::new(true), Arc::new(Steps::default()));
            let sink = case.sink(effects.clone(), window.clone(), steps.clone());
            let error = (outcome == Outcome::Failed).then(|| refusal("update"));
            sink.send(&finished(outcome, changes, None, error));
            assert_eq!(effects.calls(), ["play"]);
            assert_eq!(*lock(&effects.folders), std::slice::from_ref(&case.folder));
            assert_eq!(steps.calls(), ["dispatch", "destroy", "flush", "exit"]);
            assert_eq!(window.calls(), ["finished true", "handedOver"]);
            assert_eq!(case.held(), Some(RELEASE.to_owned()));
        }
    }

    #[test]
    fn a_refused_play_after_the_job_keeps_its_window() {
        let case = Case::automatic(true);
        let effects = Arc::new(Recorded::default());
        effects.refuse_play.store(true, Ordering::Release);
        let (window, steps) = (Window::new(true), Arc::new(Steps::default()));
        let sink = case.sink(effects.clone(), window.clone(), steps.clone());
        sink.send(&finished(Outcome::Cancelled, ChangesView::None, None, None));
        assert_eq!(effects.calls(), ["play"]);
        assert_eq!(steps.calls(), ["dispatch"]);
        assert_eq!(window.calls(), ["finished true", "keepOpen"]);
        assert_eq!(case.held(), Some(RELEASE.to_owned()));
        // With no window to keep, the process leaves rather than stay where no one can see it.
        let effects = Arc::new(Recorded::default());
        effects.refuse_play.store(true, Ordering::Release);
        let (window, steps) = (Window::new(false), Arc::new(Steps::default()));
        let sink = case.sink(effects.clone(), window.clone(), steps.clone());
        sink.send(&finished(Outcome::Cancelled, ChangesView::None, None, None));
        assert_eq!(steps.calls(), ["dispatch", "dispatch", "flush", "exit"]);
    }

    #[test]
    fn a_kept_change_keeps_the_window_and_does_not_play() {
        for outcome in [Outcome::Failed, Outcome::Cancelled] {
            let case = Case::automatic(true);
            let effects = Arc::new(Recorded::default());
            let (window, steps) = (Window::new(true), Arc::new(Steps::default()));
            let sink = case.sink(effects.clone(), window.clone(), steps.clone());
            let error = (outcome == Outcome::Failed).then(|| refusal("update"));
            sink.send(&finished(outcome, ChangesView::Kept, None, error.clone()));
            assert!(effects.calls().is_empty());
            assert!(steps.calls().is_empty());
            assert_eq!(window.calls(), ["finished false"]);
            assert_eq!(case.held(), None);
            // The same end with no window standing leaves, so the next start can recover it.
            let (window, steps) = (Window::new(false), Arc::new(Steps::default()));
            let sink = case.sink(effects.clone(), window.clone(), steps.clone());
            sink.send(&finished(outcome, ChangesView::Kept, None, error));
            assert!(effects.calls().is_empty());
            assert_eq!(steps.calls(), ["dispatch", "flush", "exit"]);
            assert_eq!(window.calls(), ["finished false"]);
        }
    }

    #[test]
    fn closing_the_scroll_during_an_automatic_update_plays_after_the_stop() {
        let case = Case::automatic(true);
        let effects = Arc::new(Recorded::default());
        let (window, steps) = (Window::new(true), Arc::new(Steps::default()));
        let sink = case.sink(effects.clone(), window.clone(), steps.clone());
        let stopped = AtomicBool::new(false);
        assert!(sink.close_when_finished(|| stopped.store(true, Ordering::Release)));
        assert!(stopped.load(Ordering::Acquire));
        assert!(effects.calls().is_empty());
        sink.send(&finished(Outcome::Cancelled, ChangesView::None, None, None));
        assert_eq!(effects.calls(), ["play"]);
        assert_eq!(steps.calls(), ["dispatch", "destroy", "flush", "exit"]);
        // The window is never closed under the game's start: the process leaves instead.
        assert_eq!(window.calls(), ["finished true", "handedOver"]);
        assert_eq!(case.held(), Some(RELEASE.to_owned()));
    }

    #[test]
    fn play_after_update_plays_once_and_opens_w4_when_play_is_refused() {
        let after = || AfterUpdate {
            previous: Previous::Gone,
            swept: None,
            waited_from: Instant::now(),
        };
        for refused in [false, true] {
            let case = Case::new(Some(true), StartHint::PlayAfterUpdate(after()));
            let effects = Recorded::answering(CheckAnswer::Release { version: release() });
            effects.refuse_play.store(refused, Ordering::Release);
            let settled = Settled::default();
            let code = run(
                &case.session,
                effects.as_ref(),
                AutomaticStart::PlayAfterUpdate,
                &settled,
            );
            assert!(!settled.is_pending());
            if refused {
                assert_eq!(code, None);
                assert_eq!(effects.calls(), ["play", "openWindow"]);
                assert_eq!(case.session.open().unwrap().hint, "afterUpdate");
            } else {
                assert_eq!(code, Some(EXIT_OK));
                assert_eq!(effects.calls(), ["play"]);
            }
        }
    }

    #[test]
    fn a_run_whose_own_folder_is_not_its_installation_leaves_for_the_start_up_path() {
        let case = Case::automatic(true);
        fs::remove_dir_all(case.folder.join(STATE_DIR)).unwrap();
        let effects = Recorded::answering(CheckAnswer::Nothing);
        let (code, settled) = case.run(&effects);
        assert_eq!(code, Some(EXIT_REFUSED));
        assert!(effects.calls().is_empty());
        assert!(settled.is_pending());
    }

    #[test]
    fn a_refused_play_opens_the_window_once_and_is_not_tried_again() {
        let case = Case::automatic(true);
        let effects = Recorded::answering(CheckAnswer::Nothing);
        effects.refuse_play.store(true, Ordering::Release);
        let (code, settled) = case.run(&effects);
        assert_eq!(code, None);
        assert_eq!(effects.calls(), ["check", "play", "openWindow"]);
        assert!(!settled.is_pending() && !settled.has_played());
    }

    #[test]
    fn a_panicking_run_still_plays() {
        let case = Case::automatic(true);
        let effects = Arc::new(Recorded::default());
        effects.panic_check.store(true, Ordering::Release);
        let settled = Arc::new(Settled::default());
        let mut services = Services::new(
            crate::commands::RunMode::Window,
            case.session.clone(),
            Arc::new(crate::dialogs::RefusingDialogs),
            Arc::new(crate::opening::RefusingOpening),
        );
        services = services.with_automatic(effects.clone());
        let app = tauri::test::mock_builder()
            .manage(services)
            .manage(Arc::new(WindowSlot::default()))
            .build(crate::context::<MockRuntime>())
            .unwrap();
        let run = begin(
            app.handle(),
            &app.state::<Services>(),
            AutomaticStart::AfterGame,
            WindowArgs::default(),
            settled.clone(),
        )
        .unwrap();
        assert_eq!(run.thread().name(), Some(RUN_THREAD));
        run.join().unwrap();
        // Nothing settled: the event loop ends as refused, and the start-up path plays.
        assert_eq!(effects.wait_for("exit 1"), ["check", "exit 1"]);
        assert!(settled.is_pending());
        // A run that had played leaves as it would have; one with a window keeps it; one that
        // claimed the start but has no window leaves as refused, for nobody to play again.
        let played = |settled: &Settled| {
            assert!(settled.claim());
            settled.played();
        };
        let committed = |settled: &Settled| {
            assert!(settled.claim());
            settled.commit();
        };
        for (settle, standing, expected) in [
            (&played as &dyn Fn(&Settled), false, vec!["check", "exit 0"]),
            (&committed, true, vec!["check"]),
            (&committed, false, vec!["check", "exit 1"]),
        ] {
            let effects = Recorded::default();
            effects.panic_check.store(true, Ordering::Release);
            effects.window_standing.store(standing, Ordering::Release);
            let settled = Settled::default();
            settle(&settled);
            carry_out(&case.session, &effects, AutomaticStart::AfterGame, &settled);
            assert_eq!(effects.calls(), expected);
        }
    }

    #[test]
    fn an_automatic_start_is_named_by_its_hint_alone() {
        assert_eq!(
            AutomaticStart::of(&StartHint::AutomaticRun),
            Some(AutomaticStart::AfterGame)
        );
        assert_eq!(
            AutomaticStart::of(&StartHint::PlayAfterUpdate(AfterUpdate {
                previous: Previous::Gone,
                swept: None,
                waited_from: Instant::now(),
            })),
            Some(AutomaticStart::PlayAfterUpdate)
        );
        for hint in [
            StartHint::None,
            StartHint::GameStopped,
            StartHint::AutomaticUpdate,
        ] {
            assert_eq!(AutomaticStart::of(&hint), None);
        }
        // The first course a run settles on stands, and only once it has claimed the start.
        let settled = Settled::default();
        assert!(settled.is_pending());
        settled.played();
        assert!(settled.is_pending() && !settled.has_played());
        assert!(settled.claim());
        assert!(!settled.is_pending());
        settled.played();
        settled.commit();
        assert!(settled.has_played());
        // The start-up path takes over only what nothing has settled, and then the run claims
        // nothing.
        assert!(!settled.take_over());
        let settled = Settled::default();
        assert!(settled.take_over());
        assert!(!settled.claim() && !settled.is_pending());
    }
}
