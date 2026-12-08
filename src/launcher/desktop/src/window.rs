//! Builds the guarded window and releases its temporary profile before process exit.

use std::fs;
use std::io;
use std::path::Path;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Condvar, Mutex, MutexGuard};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use gdl_release::Version;
use gdl_session::error::{LauncherError, SessionError};
use gdl_session::handing_over;
use gdl_session::log::{LauncherLog, Level};
use gdl_session::session::{GameWatcher, Session};
use gdl_session::view::game::GameState;
use gdl_session::view::input::PrefsPatch;
use gdl_session::window_args::WindowArgs;
use gdl_session::window_start::StartRefusal;
use serde_json::Value;
use tauri::webview::NewWindowResponse;
use tauri::{AppHandle, Emitter, LogicalSize, Manager, Runtime, Url, WebviewUrl, WebviewWindow};

use crate::events::{CopyStart, HandOver};
use crate::strings::Strings;

pub(crate) const WINDOW_LABEL: &str = "main";
/// The window's opening size on a work area that has room for it, and the scroll's shape, which the
/// window keeps at every size.
const DEFAULT_SIZE: LogicalSize<f64> = LogicalSize {
    width: 1080.0,
    height: 700.0,
};
/// The smallest layout the isolated check proves; the window opens smaller only on a smaller work
/// area.
pub(crate) const MIN_SIZE: LogicalSize<f64> = LogicalSize {
    width: 720.0,
    height: 467.0,
};
/// The largest share of the monitor's logical work area used at startup.
const MAX_WORK_AREA_SHARE: f64 = 0.9;
/// A page that never answers must not leave its window hidden indefinitely.
const UI_READY_WAIT: Duration = Duration::from_secs(5);
/// The ground a window is shown on when its page never reported ready: the scroll is transparent and
/// frameless, so a page that never drew it would leave a window no one sees and no one can close.
const STALLED_BACKGROUND: tauri::window::Color = tauri::window::Color(0x0c, 0x08, 0x05, 0xff);
/// A blocked native build must still leave a diagnostic before it returns.
const BUILD_WATCH: Duration = Duration::from_secs(5);
/// The replacement page should arrive within the hand-over's startup budget.
const HAND_OVER_PAGE_FLAG: Duration = Duration::from_secs(5);
/// Leave enough time for the page to acknowledge Play before releasing the web view.
const GAME_WINDOW_LINGER: Duration = Duration::from_millis(300);
const PROFILES_FOLDER: &str = "webview";
const TEMPORARY_PROFILE_PREFIX: &str = "gdl-launcher-webview-";
#[cfg(windows)]
const OWN_ORIGIN: (&str, &str) = ("http", "tauri.localhost");
#[cfg(not(windows))]
const OWN_ORIGIN: (&str, &str) = ("tauri", "localhost");
#[cfg(windows)]
const FILE_ATTRIBUTE_REPARSE_POINT: u32 = 0x400;
#[cfg(unix)]
const PRIVATE_DIRECTORY_MODE: u32 = 0o700;

fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(|error| error.into_inner())
}

/// One measurement per process, including the wait for the previous launcher to end.
pub(crate) struct HandOverPage(Mutex<Option<Instant>>);

impl HandOverPage {
    pub(crate) fn new(began: Option<Instant>) -> Self {
        Self(Mutex::new(began))
    }

    fn ready(&self, log: &LauncherLog, now: Instant) {
        if let Some(began) = lock(&self.0).take() {
            let elapsed = now.saturating_duration_since(began);
            log.line(
                Level::Info,
                &format!("handOverPage {}", elapsed.as_millis()),
            );
            if elapsed > HAND_OVER_PAGE_FLAG {
                log.line(Level::Warn, "The hand-over page exceeded its startup wait");
            }
        }
    }
}

/// The process hand-over uses the same session guards as every other installation command.
pub(crate) struct WindowHandOver<R: Runtime> {
    app: AppHandle<R>,
    session: Arc<Session>,
}

impl<R: Runtime> WindowHandOver<R> {
    pub(crate) fn new(app: AppHandle<R>, session: Arc<Session>) -> Self {
        Self { app, session }
    }
}

impl<R: Runtime> HandOver for WindowHandOver<R> {
    fn dispatch(&self, work: Box<dyn FnOnce() + Send>) -> Result<(), LauncherError> {
        self.app
            .run_on_main_thread(work)
            .map_err(|error| LauncherError::io(&io::Error::other(error)))
    }

    fn destroy_single_instance(&self) {
        tauri_plugin_single_instance::destroy(&self.app);
    }

    fn start_copy(&self, root: &Path, kind: CopyStart) -> Result<u32, LauncherError> {
        match kind {
            CopyStart::AfterUpdate => self.session.hand_over(root),
            CopyStart::Installed => self.session.hand_over_installed_launcher(root),
            CopyStart::PlayAfterUpdate => self.session.hand_over_and_play(root),
        }
    }

    fn flush_log(&self) {
        // LauncherLog writes directly to a File and closes it before each line returns.
    }

    fn exit(&self) {
        exit_after_cleanup(&self.app.state::<Arc<WindowSlot>>(), || {
            std::process::exit(0)
        });
    }
}

/// Direct exit skips destructors and the event-loop cleanup, so release the profile explicitly.
fn exit_after_cleanup(slot: &WindowSlot, exit: impl FnOnce()) {
    slot.finish();
    exit();
}

fn failed(detail: impl std::fmt::Display) -> StartRefusal {
    StartRefusal::WindowFailed {
        detail: detail.to_string().into_boxed_str(),
    }
}

fn window_mode(args: &WindowArgs) -> bool {
    !args.check_window && args.preview.is_none()
}

/// The only navigation authority is the parsed origin, never a textual prefix.
fn only_own_origin(url: &Url) -> bool {
    url.scheme() == OWN_ORIGIN.0
        && url.host_str() == Some(OWN_ORIGIN.1)
        && url.port().is_none()
        && url.username().is_empty()
        && url.password().is_none()
}

fn deny_new_window<R: Runtime>(_: Url) -> NewWindowResponse<R> {
    NewWindowResponse::Deny
}

/// The scroll's size: its default, scaled down at its own shape to fit the work area's share, in
/// whole logical pixels. It has no floor: a centred window taller than the work area would put its
/// top fold, the only handle that moves it, above the screen.
fn window_size(work_area: Option<(tauri::PhysicalSize<u32>, f64)>) -> LogicalSize<f64> {
    let Some((physical, scale)) = work_area.filter(|(physical, scale)| {
        scale.is_finite() && *scale > 0.0 && physical.width > 0 && physical.height > 0
    }) else {
        return DEFAULT_SIZE;
    };
    let work: LogicalSize<f64> = physical.to_logical(scale);
    let width = DEFAULT_SIZE
        .width
        .min(MAX_WORK_AREA_SHARE * work.width)
        .min(MAX_WORK_AREA_SHARE * work.height * DEFAULT_SIZE.width / DEFAULT_SIZE.height)
        .floor();
    LogicalSize {
        width,
        height: (width * DEFAULT_SIZE.height / DEFAULT_SIZE.width).floor(),
    }
}

/// The size a window opens at: the scroll fitted to the work area, or, for the hidden check, the
/// scroll's own size. The check is never shown, its layouts set their own sizes, and it returns to
/// its opening size at the end, which must lie within the bounds those layouts are proved in on any
/// monitor, a small one too.
fn opening_size(
    work_area: Option<(tauri::PhysicalSize<u32>, f64)>,
    checking: bool,
) -> LogicalSize<f64> {
    if checking {
        DEFAULT_SIZE
    } else {
        window_size(work_area)
    }
}

/// Leaves the system menu without the entries a fixed scroll cannot honour. The window goes on
/// without it when the menu cannot be changed.
#[cfg(windows)]
fn trim_system_menu<R: Runtime>(window: &WebviewWindow<R>, log: &LauncherLog) {
    let trimmed = window
        .hwnd()
        .map_err(io::Error::other)
        .and_then(|hwnd| crate::platform::trim_system_menu(hwnd.0 as isize));
    if let Err(error) = trimmed {
        log.line(
            Level::Warn,
            &format!("Trimming the system menu failed: {error}"),
        );
    }
}

/// Each profile boundary is checked without rejecting system-owned links above it.
fn real_directory(path: &Path) -> io::Result<()> {
    let metadata = fs::symlink_metadata(path)?;
    #[cfg(windows)]
    let linked = {
        use std::os::windows::fs::MetadataExt;
        metadata.file_attributes() & FILE_ATTRIBUTE_REPARSE_POINT != 0
    };
    #[cfg(not(windows))]
    let linked = metadata.is_symlink();
    if linked || !metadata.is_dir() {
        return Err(io::Error::other(
            "the web-view profile path is not a real directory",
        ));
    }
    Ok(())
}

fn prepare_profile(profile: &Path) -> io::Result<()> {
    let root = profile
        .parent()
        .ok_or_else(|| io::Error::other("profile has no parent"))?;
    match fs::symlink_metadata(root) {
        Err(error) if error.kind() == io::ErrorKind::NotFound => fs::create_dir_all(root)?,
        Err(error) => return Err(error),
        Ok(_) => {}
    }
    real_directory(root)?;
    match fs::create_dir(profile) {
        Ok(()) => {}
        Err(error) if error.kind() == io::ErrorKind::AlreadyExists => {}
        Err(error) => return Err(error),
    }
    real_directory(root)?;
    real_directory(profile)
}

/// Removes a folder a web view used. Its processes outlive its window for a moment and hold the
/// profile's files until they leave, so the removal waits for them as for any held file.
pub(crate) fn remove_web_view_folder(path: &Path) -> io::Result<()> {
    gdl_files::retry_locked(|| match fs::remove_dir_all(path) {
        Err(error) if error.kind() == io::ErrorKind::NotFound => Ok(()),
        removed => removed,
    })
}

fn temporary_profile(parent: &Path) -> io::Result<tempfile::TempDir> {
    let mut builder = tempfile::Builder::new();
    builder.prefix(TEMPORARY_PROFILE_PREFIX);
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        builder.permissions(fs::Permissions::from_mode(PRIVATE_DIRECTORY_MODE));
    }
    builder.tempdir_in(parent)
}

/// What the window's builder tells a watcher as the window comes up.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum BuildStep {
    /// A build begins; `retried` when it is the temporary profile's, after the version profile
    /// failed.
    Building { retried: bool },
    /// The build under way returned its window.
    Built,
}

/// A failed version profile gets exactly one new, exclusive temporary directory. `step` hears of
/// each build before it begins and of its window once it returns, so a watcher knows what led to
/// a build still under way.
fn build_with_retry<T>(
    profile: &Path,
    temporary_parent: &Path,
    log: &LauncherLog,
    mut step: impl FnMut(BuildStep),
    mut build: impl FnMut(&Path) -> Result<T, StartRefusal>,
) -> Result<(T, Option<tempfile::TempDir>), StartRefusal> {
    let mut attempt = |path: &Path, retried: bool| -> Result<T, StartRefusal> {
        step(BuildStep::Building { retried });
        let window = build(path)?;
        step(BuildStep::Built);
        Ok(window)
    };
    match prepare_profile(profile)
        .map_err(failed)
        .and_then(|()| attempt(profile, false))
    {
        Ok(window) => Ok((window, None)),
        Err(error) => {
            log.line(
                Level::Warn,
                &format!("Version profile build refused: {error}"),
            );
            let temporary = temporary_profile(temporary_parent).map_err(failed)?;
            log.line(
                Level::Info,
                "Retrying the window with a new temporary profile",
            );
            let window = attempt(temporary.path(), true)?;
            Ok((window, Some(temporary)))
        }
    }
}

fn sweep(
    args: &WindowArgs,
    exclusive_instance: bool,
    profiles: &Path,
    running: &Version,
    log: &LauncherLog,
) {
    if !window_mode(args) || !exclusive_instance {
        return;
    }
    match handing_over::sweep_profiles(profiles, running) {
        Ok(entries) => {
            for entry in entries {
                log.line(Level::Info, &format!("Web-view profile: {entry:?}"));
            }
        }
        Err(error) => log.line(
            Level::Warn,
            &format!("Web-view profile sweep refused: {error}"),
        ),
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum WatchAction {
    None,
    SlowBuild,
    Show,
}

/// Elapsed durations keep timeout decisions testable without sleeping or opening a window.
struct StartWatch {
    enabled: bool,
    built_at: Option<Duration>,
    page_ready: bool,
    shown: bool,
    slow_logged: bool,
    stopped: bool,
}

impl StartWatch {
    fn new(args: &WindowArgs) -> Self {
        Self {
            enabled: window_mode(args),
            built_at: None,
            page_ready: false,
            shown: false,
            slow_logged: false,
            stopped: false,
        }
    }

    fn built(&mut self, now: Duration) -> bool {
        self.built_at = Some(now);
        self.page_ready && self.ready()
    }

    fn ready(&mut self) -> bool {
        self.page_ready = true;
        if self.enabled && self.built_at.is_some() && !self.shown && !self.stopped {
            self.shown = true;
            true
        } else {
            false
        }
    }

    fn tick(&mut self, now: Duration) -> WatchAction {
        if !self.enabled || self.shown || self.stopped {
            return WatchAction::None;
        }
        match self.built_at {
            Some(at) if now.saturating_sub(at) >= UI_READY_WAIT => {
                self.shown = true;
                WatchAction::Show
            }
            None if !self.slow_logged && now >= BUILD_WATCH => {
                self.slow_logged = true;
                WatchAction::SlowBuild
            }
            _ => WatchAction::None,
        }
    }

    fn deadline(&self) -> Option<Duration> {
        self.built_at
            .map(|at| at + UI_READY_WAIT)
            .or_else(|| (!self.slow_logged).then_some(BUILD_WATCH))
    }
}

/// The watchdog and temporary profile are stopped and released explicitly before process exit.
pub(crate) struct WindowState {
    began: Instant,
    watch: Arc<(Mutex<StartWatch>, Condvar)>,
    worker: Mutex<Option<JoinHandle<()>>>,
    temporary: Mutex<Option<tempfile::TempDir>>,
    log: Arc<LauncherLog>,
}

/// Managed once, so a recreated page always reaches its own watchdog and profile.
#[derive(Default)]
pub(crate) struct WindowSlot(Mutex<SlotData>);

#[derive(Default)]
struct SlotData {
    current: Option<Arc<WindowState>>,
    page_ready: bool,
    pending: Vec<(String, Value)>,
    args: Option<WindowArgs>,
    life: WindowLife,
}

#[derive(Default)]
struct WindowLife {
    generation: u64,
    game: Option<WatchedGame>,
    destroying: bool,
    closing: bool,
    close_ready: bool,
    launching: bool,
    reopen_after_destroy: bool,
    present: bool,
    exiting: bool,
    /// An automatic run is deciding whether to play, update or open a window, with no window yet.
    deciding: bool,
    work: Option<Work>,
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub(crate) enum WorkKind {
    Job,
    HandOver,
}

struct Work {
    token: Arc<()>,
    kind: WorkKind,
}

/// A pending start rolls back on refusal or panic, without releasing a later operation's hold.
pub(crate) struct WorkReservation {
    slot: Arc<WindowSlot>,
    token: Arc<()>,
    window: Arc<dyn GameWindow>,
    log: Arc<LauncherLog>,
    retained: AtomicBool,
}

impl WorkReservation {
    /// The finished job transfers its hold directly to a queued hand-over, without an idle gap.
    pub(crate) fn finished(&self, hand_over: bool) {
        if hand_over {
            let mut slot = lock(&self.slot.0);
            if let Some(work) = &mut slot.life.work
                && Arc::ptr_eq(&work.token, &self.token)
                && work.kind == WorkKind::Job
            {
                work.kind = WorkKind::HandOver;
            }
        } else {
            self.release();
        }
    }

    pub(crate) fn retain_until_exit(&self) {
        self.retained.store(true, Ordering::Release);
    }

    pub(crate) fn release(&self) {
        let released = {
            let mut slot = lock(&self.slot.0);
            if slot
                .life
                .work
                .as_ref()
                .is_some_and(|work| Arc::ptr_eq(&work.token, &self.token))
            {
                slot.life.work = None;
                true
            } else {
                false
            }
        };
        if released {
            let slot = self.slot.clone();
            let window = self.window.clone();
            let log = self.log.clone();
            if let Err(error) = self.window.dispatch(Box::new(move || {
                close_if_idle(&slot, window.as_ref(), &log);
                settle_game(&slot, window.as_ref(), &log);
            })) {
                self.log.line(Level::Error, &error.detail);
            }
        }
    }
}

impl Drop for WorkReservation {
    fn drop(&mut self) {
        if !self.retained.load(Ordering::Acquire) {
            self.release();
        }
    }
}

struct WatchedGame {
    token: Arc<()>,
    generation: u64,
    ended: Option<GameState>,
    announced: bool,
}

impl WindowSlot {
    fn current(&self) -> Option<Arc<WindowState>> {
        lock(&self.0).current.clone()
    }

    fn replace(&self, state: Arc<WindowState>) {
        let previous = {
            let mut slot = lock(&self.0);
            slot.page_ready = false;
            slot.life.generation += 1;
            slot.life.closing = false;
            slot.life.close_ready = false;
            slot.life.present = true;
            slot.current.replace(state)
        };
        if let Some(previous) = previous {
            previous.finish();
        }
    }

    /// A destroyed page has no listeners, even while its old startup state remains.
    pub(crate) fn hold_events(&self) {
        lock(&self.0).page_ready = false;
    }

    #[cfg(test)]
    pub(crate) fn is_closing(&self) -> bool {
        let slot = lock(&self.0);
        slot.life.closing || slot.life.destroying || slot.life.exiting
    }

    /// Admission shares the mutex that decides teardown, so a job cannot enter after that decision.
    pub(crate) fn reserve(
        self: &Arc<Self>,
        kind: WorkKind,
        window: Arc<dyn GameWindow>,
        log: Arc<LauncherLog>,
    ) -> Result<Arc<WorkReservation>, LauncherError> {
        self.admit(kind, window, log, true)
    }

    /// Admits an automatic run's update before the window that shows it is built, so that the
    /// page finds the job running when it first reads the session. A process that is closing or
    /// exiting still admits nothing.
    pub(crate) fn reserve_before_window(
        self: &Arc<Self>,
        kind: WorkKind,
        window: Arc<dyn GameWindow>,
        log: Arc<LauncherLog>,
    ) -> Result<Arc<WorkReservation>, LauncherError> {
        self.admit(kind, window, log, false)
    }

    fn admit(
        self: &Arc<Self>,
        kind: WorkKind,
        window: Arc<dyn GameWindow>,
        log: Arc<LauncherLog>,
        shown: bool,
    ) -> Result<Arc<WorkReservation>, LauncherError> {
        let token = Arc::new(());
        {
            let mut slot = lock(&self.0);
            slot.life.accepting_work(shown)?;
            slot.life.work = Some(Work {
                token: token.clone(),
                kind,
            });
            // A job admitted during Play keeps its page even after that job has finished.
            slot.life.generation += 1;
        }
        Ok(Arc::new(WorkReservation {
            slot: self.clone(),
            token,
            window,
            log,
            retained: AtomicBool::new(false),
        }))
    }

    /// Routing and exit admission use the same lock as work, before any native callback runs.
    fn lifecycle_actions(
        &self,
        event: crate::lifecycle::Event<'_>,
        enabled: bool,
        window_present: bool,
    ) -> crate::lifecycle::Actions {
        let mut slot = lock(&self.0);
        let life = &slot.life;
        let mut actions = crate::lifecycle::Actions::default();
        crate::lifecycle::dispatch(
            event,
            crate::lifecycle::State {
                enabled,
                window_present,
                job_active: life
                    .work
                    .as_ref()
                    .is_some_and(|work| work.kind == WorkKind::Job),
                hand_over_active: life
                    .work
                    .as_ref()
                    .is_some_and(|work| work.kind == WorkKind::HandOver),
                game_active: life.game.is_some(),
                // A run deciding to play keeps the process as a launch under way does.
                launching: life.launching || life.deciding,
            },
            &mut actions,
        );
        if enabled
            && matches!(event, crate::lifecycle::Event::ExitRequested { .. })
            && !actions.prevented_exit()
        {
            slot.life.exiting = true;
        }
        actions
    }

    #[cfg(test)]
    pub(crate) fn prevent_exit(&self, code: Option<i32>, window_present: bool) -> bool {
        self.lifecycle_actions(
            crate::lifecycle::Event::ExitRequested { code },
            true,
            window_present,
        )
        .prevented_exit()
    }

    /// Marks an automatic run as deciding, or as done deciding: meanwhile the process has no window
    /// yet, and an exit nobody asked for is kept from ending it.
    pub(crate) fn set_deciding(&self, deciding: bool) {
        lock(&self.0).life.deciding = deciding;
    }

    /// Repeated native close requests share one cancellation and completion continuation.
    pub(crate) fn ask_close(&self) -> bool {
        let mut slot = lock(&self.0);
        if slot.life.closing {
            return false;
        }
        slot.life.closing = true;
        true
    }

    pub(crate) fn cancel_close(&self) {
        let mut slot = lock(&self.0);
        slot.life.closing = false;
        slot.life.close_ready = false;
    }

    fn destroyed(&self) -> bool {
        let (previous, reopen) = {
            let mut slot = lock(&self.0);
            slot.page_ready = false;
            slot.life.destroying = false;
            slot.life.present = false;
            (
                slot.current.take(),
                std::mem::take(&mut slot.life.reopen_after_destroy),
            )
        };
        if let Some(previous) = previous {
            previous.finish();
        }
        reopen
    }

    /// Retains second starts until the current page has installed its event listeners.
    pub(crate) fn forwarded(&self, events: Vec<(String, Value)>) -> Vec<(String, Value)> {
        let mut slot = lock(&self.0);
        // A second start asks to keep a window, including while native teardown is queued.
        slot.life.generation += 1;
        if slot.life.destroying {
            slot.life.reopen_after_destroy = true;
            slot.page_ready = false;
        }
        slot.pending.extend(events);
        if slot.page_ready {
            std::mem::take(&mut slot.pending)
        } else {
            Vec::new()
        }
    }

    fn ready_events(&self) -> Vec<(String, Value)> {
        let mut slot = lock(&self.0);
        if slot.life.destroying {
            return Vec::new();
        }
        slot.page_ready = true;
        std::mem::take(&mut slot.pending)
    }

    /// Runs after the event loop ends or immediately before a direct hand-over exit.
    pub(crate) fn finish(&self) {
        let previous = {
            let mut slot = lock(&self.0);
            slot.page_ready = false;
            slot.pending.clear();
            slot.current.take()
        };
        if let Some(previous) = previous {
            previous.finish();
        }
    }
}

/// Native effects are recorded in tests without a web view, profile or process exit.
pub(crate) trait GameWindow: Send + Sync {
    fn dispatch(&self, work: Box<dyn FnOnce() + Send>) -> Result<(), LauncherError>;
    fn linger(&self, work: Box<dyn FnOnce() + Send>) -> Result<(), LauncherError>;
    fn exists(&self) -> bool;
    fn emit(&self, game: &GameState);
    fn destroy(&self) -> Result<(), LauncherError>;
    fn reopen(&self) -> Result<(), LauncherError>;
    fn exit(&self);
}

pub(crate) struct WindowGame<R: Runtime> {
    app: AppHandle<R>,
    session: Arc<Session>,
}

impl<R: Runtime> WindowGame<R> {
    pub(crate) fn new(app: AppHandle<R>, session: Arc<Session>) -> Self {
        Self { app, session }
    }
}

impl<R: Runtime> GameWindow for WindowGame<R> {
    fn dispatch(&self, work: Box<dyn FnOnce() + Send>) -> Result<(), LauncherError> {
        self.app.run_on_main_thread(work).map_err(native_error)
    }

    fn linger(&self, work: Box<dyn FnOnce() + Send>) -> Result<(), LauncherError> {
        let app = self.app.clone();
        let log = self.session.log().clone();
        thread::Builder::new()
            .name("game-window".into())
            .spawn(move || {
                thread::sleep(GAME_WINDOW_LINGER);
                if let Err(error) = app.run_on_main_thread(work) {
                    log.line(
                        Level::Error,
                        &format!("Queueing game window teardown failed: {error}"),
                    );
                }
            })
            .map(|_| ())
            .map_err(|error| LauncherError::io(&error))
    }

    fn exists(&self) -> bool {
        self.app.get_webview_window(WINDOW_LABEL).is_some()
    }

    fn emit(&self, game: &GameState) {
        if let Err(error) = self.app.emit(crate::events::GAME_STATE, game) {
            self.session
                .log()
                .line(Level::Warn, &format!("Sending game-state failed: {error}"));
        }
    }

    fn destroy(&self) -> Result<(), LauncherError> {
        if let Some(window) = self.app.get_webview_window(WINDOW_LABEL) {
            window.destroy().map_err(native_error)?;
        }
        Ok(())
    }

    fn reopen(&self) -> Result<(), LauncherError> {
        let args = lock(&self.app.state::<Arc<WindowSlot>>().0)
            .args
            .clone()
            .ok_or_else(|| {
                LauncherError::io(&io::Error::other("the window has no startup arguments"))
            })?;
        build_window(&self.app, &args, &self.session, false)
            .map(|_| ())
            .map_err(|error| LauncherError::io(&io::Error::other(error)))
    }

    fn exit(&self) {
        self.app.exit(0);
    }
}

fn native_error(error: tauri::Error) -> LauncherError {
    LauncherError::io(&io::Error::other(error))
}

/// A token distinguishes a new Play from a late watcher or timer belonging to an older game.
pub(crate) struct WindowWatcher {
    slot: Arc<WindowSlot>,
    window: Arc<dyn GameWindow>,
    token: Arc<()>,
    generation: u64,
    log: Arc<LauncherLog>,
    observation: Mutex<Observation>,
}

#[derive(Default)]
struct Observation {
    released: bool,
    active: bool,
    ended: Option<GameState>,
}

/// An unused observer is dropped by Session when Play returns its already running game.
struct Observer(Arc<WindowWatcher>);

/// A panic must release the process hold just as a refused launch does.
struct PendingLaunch(Arc<WindowWatcher>);

impl Drop for PendingLaunch {
    fn drop(&mut self) {
        let pending = std::mem::take(&mut lock(&self.0.slot.0).life.launching);
        if pending {
            self.0.reconcile();
        }
    }
}

impl Drop for Observer {
    fn drop(&mut self) {
        lock(&self.0.observation).released = true;
    }
}

impl GameWatcher for Observer {
    fn ended(&self, game: &GameState) {
        let mut observation = lock(&self.0.observation);
        observation.ended = Some(game.clone());
        if !observation.active {
            return;
        }
        drop(observation);
        self.0.ended(game);
    }
}

impl WindowWatcher {
    fn begin(
        slot: Arc<WindowSlot>,
        window: Arc<dyn GameWindow>,
        log: Arc<LauncherLog>,
    ) -> Result<Arc<Self>, LauncherError> {
        let token = Arc::new(());
        let generation = {
            let mut state = lock(&slot.0);
            state.life.accepting_work(true)?;
            state.life.launching = true;
            state.life.generation
        };
        Ok(Arc::new(Self {
            slot,
            window,
            token,
            generation,
            log,
            observation: Mutex::new(Observation::default()),
        }))
    }

    pub(crate) fn launch(
        session: &Session,
        folder: &Path,
        slot: Arc<WindowSlot>,
        window: Arc<dyn GameWindow>,
    ) -> Result<GameState, LauncherError> {
        let watcher = Self::begin(slot, window, session.log().clone())?;
        let _pending = PendingLaunch(watcher.clone());
        let result = session.game_launch(folder, Arc::new(Observer(watcher.clone())));
        watcher.answer(&result);
        result
    }

    fn answer(self: &Arc<Self>, result: &Result<GameState, LauncherError>) {
        let activated = {
            let mut observation = lock(&self.observation);
            let mut state = lock(&self.slot.0);
            state.life.launching = false;
            let used = !observation.released || observation.ended.is_some();
            if result.is_ok() && used {
                state.life.game = Some(WatchedGame {
                    token: self.token.clone(),
                    generation: self.generation,
                    ended: observation.ended.clone(),
                    announced: false,
                });
                observation.active = true;
                true
            } else {
                false
            }
        };
        if activated && let Ok(game) = result {
            self.started(game.clone());
        }
        self.reconcile();
    }

    fn reconcile(&self) {
        let slot = self.slot.clone();
        let window = self.window.clone();
        let log = self.log.clone();
        if let Err(error) = self
            .window
            .dispatch(Box::new(move || settle_game(&slot, window.as_ref(), &log)))
        {
            self.log.line(Level::Error, &error.detail);
        }
    }

    /// The session can deliver an immediate exit before its launch call returns.
    pub(crate) fn started(self: &Arc<Self>, game: GameState) {
        let this = self.clone();
        let queued = self.window.dispatch(Box::new(move || {
            let running = {
                let slot = lock(&this.slot.0);
                slot.life.matches(&this.token)
                    && slot
                        .life
                        .game
                        .as_ref()
                        .is_some_and(|game| game.ended.is_none())
            };
            if !running {
                return;
            }
            this.window.emit(&game);
            let delayed = this.clone();
            if let Err(error) = this.window.linger(Box::new(move || delayed.after_linger())) {
                this.log.line(Level::Error, &error.detail);
            }
        }));
        if let Err(error) = queued {
            self.log.line(Level::Error, &error.detail);
        }
    }

    fn after_linger(&self) {
        if !self.window.exists() {
            return;
        }
        let destroy = {
            let mut slot = lock(&self.slot.0);
            let life = &mut slot.life;
            let eligible = life.matches(&self.token)
                && life
                    .game
                    .as_ref()
                    .is_some_and(|game| game.ended.is_none() && game.generation == life.generation)
                && !life.destroying
                && !life.closing
                && life.work.is_none();
            if eligible {
                life.destroying = true;
            }
            eligible
        };
        if destroy && let Err(error) = self.window.destroy() {
            lock(&self.slot.0).life.destroying = false;
            self.log.line(Level::Error, &error.detail);
            settle_game(&self.slot, self.window.as_ref(), &self.log);
        }
    }
}

impl WindowLife {
    /// Whether work may begin: none under way and no teardown decided, and, when `shown`, a window
    /// standing to show it.
    fn accepting_work(&self, shown: bool) -> Result<(), LauncherError> {
        if self.work.is_some() {
            return Err(LauncherError::session(&SessionError::JobRunning));
        }
        if self.closing || self.destroying || self.exiting || (shown && !self.present) {
            return Err(LauncherError::io(&io::Error::other(
                "the launcher window is closing or absent",
            )));
        }
        Ok(())
    }

    #[cfg(test)]
    fn keeps_process(&self) -> bool {
        self.game.is_some() || self.launching || self.work.is_some()
    }

    fn matches(&self, token: &Arc<()>) -> bool {
        self.game
            .as_ref()
            .is_some_and(|game| Arc::ptr_eq(&game.token, token))
    }
}

impl GameWatcher for WindowWatcher {
    fn ended(&self, game: &GameState) {
        {
            let mut slot = lock(&self.slot.0);
            if !slot.life.matches(&self.token) {
                return;
            }
            slot.life
                .game
                .as_mut()
                .expect("the token was matched")
                .ended = Some(game.clone());
        }
        let slot = self.slot.clone();
        let window = self.window.clone();
        let log = self.log.clone();
        if let Err(error) = self
            .window
            .dispatch(Box::new(move || settle_game(&slot, window.as_ref(), &log)))
        {
            self.log.line(Level::Error, &error.detail);
        }
    }
}

/// Destruction is asynchronous. A terminal watcher waits for Destroyed before deciding to rebuild.
fn settle_game(slot: &WindowSlot, window: &dyn GameWindow, log: &LauncherLog) {
    let (game, token, announce, waiting) = {
        let mut slot = lock(&slot.0);
        let waiting = slot.life.destroying || slot.life.launching || slot.life.work.is_some();
        let Some(watched) = &mut slot.life.game else {
            return;
        };
        let Some(game) = watched.ended.clone() else {
            return;
        };
        let announce = !watched.announced;
        watched.announced = true;
        (game, watched.token.clone(), announce, waiting)
    };
    if announce {
        window.emit(&game);
    }
    if waiting {
        return;
    }
    let present = window.exists();
    {
        let mut state = lock(&slot.0);
        let life = &mut state.life;
        if !life.matches(&token) || life.destroying || life.launching || life.work.is_some() {
            return;
        }
        life.game = None;
        if !present && !game.exit.as_ref().is_some_and(|exit| exit.unexpected) {
            life.exiting = true;
        }
    }
    if present {
        return;
    }
    if game.exit.as_ref().is_some_and(|exit| exit.unexpected) {
        if let Err(error) = window.reopen() {
            log.line(
                Level::Error,
                &format!("Reopening after the game failed: {}", error.detail),
            );
            lock(&slot.0).life.exiting = true;
            window.exit();
        } else {
            lock(&slot.0).life.present = true;
        }
    } else {
        window.exit();
    }
}

fn after_destroy(slot: &WindowSlot, window: &dyn GameWindow, log: &LauncherLog) {
    if slot.destroyed() {
        match window.reopen() {
            Ok(()) => lock(&slot.0).life.present = true,
            Err(error) => log.line(
                Level::Error,
                &format!("Reopening after a second start failed: {}", error.detail),
            ),
        }
    }
    settle_game(slot, window, log);
}

/// Called after plugins have released their locks, so rebuilding can safely register a web view.
pub(crate) fn on_event<R: Runtime>(app: &AppHandle<R>, event: tauri::RunEvent) {
    route_event(
        app,
        crate::lifecycle::Event::from_native(&event),
        || {
            if let tauri::RunEvent::WindowEvent {
                event: tauri::WindowEvent::CloseRequested { api, .. },
                ..
            } = &event
            {
                api.prevent_close();
            }
        },
        || {
            if let tauri::RunEvent::ExitRequested { api, .. } = &event {
                api.prevent_exit();
            }
        },
    );
}

/// Mock callers record native prevention while sharing the real close and destruction effects.
pub(crate) fn route_event<R: Runtime>(
    app: &AppHandle<R>,
    event: crate::lifecycle::Event<'_>,
    prevent_close: impl FnMut(),
    prevent_exit: impl FnMut(),
) {
    let Some(services) = app.try_state::<crate::commands::Services>() else {
        return;
    };
    let slot = app.state::<Arc<WindowSlot>>();
    let actions = slot.lifecycle_actions(
        event,
        services.mode == crate::commands::RunMode::Window,
        app.get_webview_window(WINDOW_LABEL).is_some(),
    );
    actions.apply(&mut LifecycleEffects {
        app,
        slot: slot.inner().as_ref(),
        services: &services,
        prevent_close,
        prevent_exit,
    });
}

struct LifecycleEffects<'a, R: Runtime, C, E> {
    app: &'a AppHandle<R>,
    slot: &'a WindowSlot,
    services: &'a crate::commands::Services,
    prevent_close: C,
    prevent_exit: E,
}

impl<R: Runtime, C: FnMut(), E: FnMut()> crate::lifecycle::Effects
    for LifecycleEffects<'_, R, C, E>
{
    fn prevent_close(&mut self) {
        (self.prevent_close)();
    }

    fn request_close(&mut self) {
        crate::commands::close_requested(self.app.clone());
    }

    fn after_destroyed(&mut self) {
        after_destroy(
            self.slot,
            self.services.game_window(self.app).as_ref(),
            self.services.session.log(),
        );
    }

    fn prevent_exit(&mut self) {
        (self.prevent_exit)();
    }
}

/// The job sink calls this only after its terminal channel delivery and close notification.
pub(crate) fn close_after_job<R: Runtime>(app: &AppHandle<R>) {
    lock(&app.state::<Arc<WindowSlot>>().0).life.close_ready = true;
    let closing_app = app.clone();
    let log = app.state::<Arc<Session>>().log().clone();
    let closing_log = log.clone();
    if let Err(error) = app.run_on_main_thread(move || {
        let slot = closing_app.state::<Arc<WindowSlot>>();
        let services = closing_app.state::<crate::commands::Services>();
        close_if_idle(
            &slot,
            services.game_window(&closing_app).as_ref(),
            &closing_log,
        );
    }) {
        log.line(
            Level::Error,
            &format!("Queueing window close failed: {error}"),
        );
    }
}

/// Completion can race a close continuation, so either side may finish its admitted close once.
fn close_if_idle(slot: &WindowSlot, window: &dyn GameWindow, log: &LauncherLog) {
    {
        let mut state = lock(&slot.0);
        let life = &mut state.life;
        if !life.closing || !life.close_ready || life.destroying || life.work.is_some() {
            return;
        }
        life.destroying = true;
    }
    if let Err(error) = window.destroy() {
        let mut state = lock(&slot.0);
        state.life.destroying = false;
        state.life.closing = false;
        state.life.close_ready = false;
        log.line(
            Level::Error,
            &format!("Closing the window failed: {}", error.detail),
        );
    }
}

impl WindowState {
    fn start<R: Runtime>(
        app: &AppHandle<R>,
        args: &WindowArgs,
        log: Arc<LauncherLog>,
    ) -> Result<Arc<Self>, StartRefusal> {
        let state = Arc::new(Self {
            began: Instant::now(),
            watch: Arc::new((Mutex::new(StartWatch::new(args)), Condvar::new())),
            worker: Mutex::new(None),
            temporary: Mutex::new(None),
            log,
        });
        let watch = state.watch.clone();
        let log = state.log.clone();
        let app = app.clone();
        let began = state.began;
        let worker = thread::Builder::new()
            .name("window-start".into())
            .spawn(move || {
                loop {
                    let (mutex, wake) = &*watch;
                    let mut clock = lock(mutex);
                    if clock.stopped || clock.shown || !clock.enabled {
                        break;
                    }
                    match clock.tick(began.elapsed()) {
                        WatchAction::SlowBuild => {
                            drop(clock);
                            log.line(Level::Warn, "Window build exceeded its startup wait");
                        }
                        WatchAction::Show => {
                            drop(clock);
                            log.line(
                                Level::Warn,
                                "The page did not report ready before its startup wait",
                            );
                            let shown_app = app.clone();
                            let shown_log = log.clone();
                            if let Err(error) = app.run_on_main_thread(move || {
                                if let Some(window) = shown_app.get_webview_window(WINDOW_LABEL)
                                    && let Err(error) = show_stalled(&window)
                                {
                                    shown_log.line(
                                        Level::Error,
                                        &format!("Showing the window failed: {error}"),
                                    );
                                }
                            }) {
                                log.line(
                                    Level::Error,
                                    &format!("Queueing the ready watchdog failed: {error}"),
                                );
                            }
                            break;
                        }
                        WatchAction::None => {
                            if let Some(deadline) = clock.deadline() {
                                let _wait = wake
                                    .wait_timeout(clock, deadline.saturating_sub(began.elapsed()))
                                    .unwrap_or_else(|error| error.into_inner());
                            } else {
                                let _wait =
                                    wake.wait(clock).unwrap_or_else(|error| error.into_inner());
                            }
                        }
                    }
                }
            })
            .map_err(failed)?;
        *lock(&state.worker) = Some(worker);
        Ok(state)
    }

    /// Joins the watchdog and explicitly removes its temporary profile before exit.
    pub(crate) fn finish(&self) {
        let (mutex, wake) = &*self.watch;
        lock(mutex).stopped = true;
        wake.notify_all();
        if let Some(worker) = lock(&self.worker).take() {
            let _ = worker.join();
        }
        if let Some(profile) = lock(&self.temporary).take() {
            let path = profile.keep();
            if let Err(error) = remove_web_view_folder(&path) {
                self.log.line(
                    Level::Warn,
                    &format!("Temporary web-view profile cleanup failed: {error} at path {path:?}"),
                );
            }
        }
    }
}

fn show<R: Runtime>(window: &WebviewWindow<R>) -> tauri::Result<()> {
    window.show()?;
    window.unminimize()?;
    window.set_focus()
}

/// Shows a window whose page never reported ready, on a dark ground of its own and with the
/// system's frame, so that the player sees it and can close it.
fn show_stalled<R: Runtime>(window: &WebviewWindow<R>) -> tauri::Result<()> {
    window.set_background_color(Some(STALLED_BACKGROUND))?;
    window.set_decorations(true)?;
    show(window)
}

/// Called after page listeners are installed; repeated readiness never replays second starts.
pub(crate) fn ui_ready<R: Runtime>(window: WebviewWindow<R>) -> Result<(), LauncherError> {
    let result = (|| {
        if window.label() != WINDOW_LABEL {
            return Err(failed("readiness is only accepted from the main window"));
        }
        let state = window
            .state::<Arc<WindowSlot>>()
            .current()
            .ok_or_else(|| failed("the main window has no startup state"))?;
        let (mutex, wake) = &*state.watch;
        let reveal = lock(mutex).ready();
        wake.notify_all();
        if reveal {
            show(&window).map_err(failed)?;
        }
        if let Some(measurement) = window.try_state::<HandOverPage>() {
            measurement.ready(&state.log, Instant::now());
        }
        for (event, payload) in window.state::<Arc<WindowSlot>>().ready_events() {
            if let Err(error) = window.app_handle().emit(&event, payload) {
                window
                    .state::<Arc<Session>>()
                    .log()
                    .line(Level::Warn, &format!("Sending {event} failed: {error}"));
            }
        }
        Ok(())
    })();
    result.map_err(|reason| {
        let code = gdl_session::codes::start_refusal(&reason);
        let rule = reason.rule();
        window
            .state::<Arc<Session>>()
            .log()
            .line(Level::Error, &reason.to_string());
        LauncherError {
            code,
            rule,
            args: Default::default(),
            changes: None,
            actions: gdl_session::codes::actions(
                code,
                rule,
                gdl_session::codes::ActionContext::Installation,
            )
            .to_vec(),
            detail: reason.to_string(),
        }
    })
}

/// Builds the guarded window, sweeping profiles only on an exclusive first start.
pub(crate) fn build_window<R: Runtime>(
    app: &AppHandle<R>,
    args: &WindowArgs,
    session: &Session,
    exclusive_instance: bool,
) -> Result<Arc<WindowState>, StartRefusal> {
    let check = app.try_state::<Arc<crate::check::CheckRun>>();
    if !window_mode(args) && !check.as_ref().is_some_and(|run| run.matches(args)) {
        return Err(failed("isolated window modes require a private session"));
    }
    let log = session.log().clone();
    let strings = Strings::load(&log);
    let profiles = app
        .path()
        .app_local_data_dir()
        .map_err(failed)?
        .join(PROFILES_FOLDER);
    let running = Version::parse(env!("GDL_VERSION")).expect("the build validated the version");
    sweep(args, exclusive_instance, &profiles, &running, &log);
    let profile = profiles.join(running.to_string());
    if let Some(check) = &check {
        if !profile.starts_with(check.root()) {
            return Err(failed("the check profile escaped its temporary folder"));
        }
        prepare_profile(&profile).map_err(failed)?;
        check.deny_profile(&profile).map_err(failed)?;
    }
    let work_area = app
        .primary_monitor()
        .map_err(failed)?
        .map(|monitor| (monitor.work_area().size, monitor.scale_factor()));
    let size = opening_size(work_area, check.is_some());
    let zoom = session
        .prefs_set(PrefsPatch { text_size: None })
        .map_err(|error| failed(error.detail))?
        .text_size;
    let state = WindowState::start(app, args, log.clone())?;
    lock(&app.state::<Arc<WindowSlot>>().0).args = Some(args.clone());
    app.state::<Arc<WindowSlot>>().replace(state.clone());
    let temporary_parent = check
        .as_ref()
        .map_or_else(std::env::temp_dir, |run| run.root().to_owned());
    // The hidden check hears each build: the profile facts its report carries are recorded as a
    // build begins, and the page's report wait starts again once its window is built, so a refused
    // or slow build is never the page's time.
    let built = build_with_retry(
        &profile,
        &temporary_parent,
        &log,
        |step| {
            if let Some(check) = &check {
                check.observe(step);
            }
        },
        |attempt| {
            let mut builder = tauri::WebviewWindowBuilder::new(
                app,
                WINDOW_LABEL,
                WebviewUrl::App("index.html".into()),
            )
            .title(strings.window_title())
            .inner_size(size.width, size.height)
            .decorations(false)
            .transparent(true)
            .shadow(false)
            .resizable(false)
            .maximizable(false)
            .center()
            .visible(args.preview.is_some())
            .zoom_hotkeys_enabled(false)
            .data_directory(attempt.to_path_buf());
            if let Some(check) = &check {
                for script in check.scripts() {
                    builder = builder.initialization_script(script);
                }
            }
            #[cfg(windows)]
            if args.gpu_off {
                // Supplying browser arguments replaces Tauri's defaults, which must stay disabled.
                builder = builder.additional_browser_args(
                    "--disable-gpu --disable-features=msWebOOUI,msPdfOOUI,msSmartScreenProtection",
                );
            }
            builder
                .on_navigation(only_own_origin)
                .on_new_window(|url, _| deny_new_window(url))
                .build()
                .map_err(failed)
        },
    );
    match built {
        Ok((window, temporary)) => {
            *lock(&state.temporary) = temporary;
            #[cfg(windows)]
            trim_system_menu(&window, &log);
            if let Err(error) = window.set_zoom(zoom) {
                log.line(
                    Level::Warn,
                    &format!("Applying the saved text size failed: {error}"),
                );
            }
            let (mutex, wake) = &*state.watch;
            let reveal = lock(mutex).built(state.began.elapsed());
            wake.notify_all();
            if reveal && let Err(error) = show(&window) {
                log.line(
                    Level::Error,
                    &format!("Showing the ready page failed: {error}"),
                );
            }
            Ok(state)
        }
        Err(error) => {
            state.finish();
            Err(error)
        }
    }
}

#[cfg(test)]
impl WindowSlot {
    /// Installs the same built readiness state without a watchdog, profile or native window.
    pub(crate) fn install_for_test(&self, log: Arc<LauncherLog>) {
        let mut watch = StartWatch::new(&WindowArgs::default());
        assert!(!watch.built(Duration::ZERO));
        self.replace(Arc::new(WindowState {
            began: Instant::now(),
            watch: Arc::new((Mutex::new(watch), Condvar::new())),
            worker: Mutex::new(None),
            temporary: Mutex::new(None),
            log,
        }));
    }
}

#[cfg(test)]
mod tests {
    use std::cell::RefCell;

    use super::*;
    use gdl_fixtures::link_folder;

    fn special_modes() -> [WindowArgs; 2] {
        [
            WindowArgs {
                check_window: true,
                ..Default::default()
            },
            WindowArgs {
                preview: Some("welcome.empty".into()),
                ..Default::default()
            },
        ]
    }

    #[test]
    fn the_watchdog_shows_after_five_seconds_once() {
        let mut watch = StartWatch::new(&WindowArgs::default());
        assert!(!watch.built(Duration::from_secs(2)));
        assert_eq!(watch.deadline(), Some(Duration::from_secs(7)));
        assert_eq!(watch.tick(Duration::from_millis(6999)), WatchAction::None);
        assert_eq!(watch.tick(Duration::from_secs(7)), WatchAction::Show);
        assert_eq!(watch.tick(Duration::from_secs(90)), WatchAction::None);
    }

    #[test]
    fn a_slow_build_is_reported_before_it_returns_and_only_once() {
        let mut watch = StartWatch::new(&WindowArgs::default());
        assert_eq!(watch.deadline(), Some(Duration::from_secs(5)));
        assert_eq!(watch.tick(Duration::from_millis(4999)), WatchAction::None);
        assert_eq!(watch.tick(Duration::from_secs(5)), WatchAction::SlowBuild);
        assert_eq!(watch.deadline(), None);
        assert_eq!(watch.tick(Duration::from_secs(10)), WatchAction::None);
        assert!(!watch.built(Duration::from_secs(10)));
        assert_eq!(watch.tick(Duration::from_secs(14)), WatchAction::None);
        assert_eq!(watch.tick(Duration::from_secs(15)), WatchAction::Show);
    }

    #[test]
    fn the_watchdog_stays_off_in_check_and_preview() {
        for args in special_modes() {
            let mut watch = StartWatch::new(&args);
            assert_eq!(watch.tick(Duration::from_secs(90)), WatchAction::None);
            assert!(!watch.built(Duration::from_secs(90)));
            assert_eq!(watch.tick(Duration::from_secs(180)), WatchAction::None);
            assert!(!watch.ready());
        }
    }

    #[test]
    fn ui_ready_after_the_watchdog_changes_nothing() {
        let mut watch = StartWatch::new(&WindowArgs::default());
        watch.built(Duration::ZERO);
        assert_eq!(watch.tick(Duration::from_secs(5)), WatchAction::Show);
        assert!(!watch.ready());
        assert!(!watch.ready());
    }

    #[test]
    fn ui_ready_shows_once_even_when_it_arrives_before_the_build_returns() {
        for early in [false, true] {
            let mut watch = StartWatch::new(&WindowArgs::default());
            if early {
                assert!(!watch.ready());
                assert!(watch.built(Duration::from_secs(1)));
            } else {
                assert!(!watch.built(Duration::from_secs(1)));
                assert!(watch.ready());
            }
            assert!(!watch.ready());
            assert_eq!(watch.tick(Duration::from_secs(90)), WatchAction::None);
        }
    }

    #[test]
    fn a_stopped_watch_never_shows_or_logs() {
        for built in [false, true] {
            let mut watch = StartWatch::new(&WindowArgs::default());
            if built {
                watch.built(Duration::ZERO);
            }
            watch.stopped = true;
            assert!(!watch.ready());
            assert_eq!(watch.tick(Duration::from_secs(90)), WatchAction::None);
        }
    }

    fn held_window(profile: tempfile::TempDir, log: Arc<LauncherLog>) -> Arc<WindowState> {
        let mut watch = StartWatch::new(&WindowArgs::default());
        assert!(!watch.built(Duration::ZERO));
        Arc::new(WindowState {
            began: Instant::now(),
            watch: Arc::new((Mutex::new(watch), Condvar::new())),
            worker: Mutex::new(None),
            temporary: Mutex::new(Some(profile)),
            log,
        })
    }

    #[cfg(windows)]
    #[test]
    fn a_temporary_profile_is_removed_once_the_web_view_lets_go() {
        use std::os::windows::fs::OpenOptionsExt;

        let root = tempfile::tempdir().unwrap();
        let log = Arc::new(LauncherLog::new(root.path()));
        let profile = temporary_profile(root.path()).unwrap();
        let path = profile.path().to_path_buf();
        // No sharing at all, as a web view process holds its profile's files.
        let file = fs::OpenOptions::new()
            .write(true)
            .create_new(true)
            .share_mode(0)
            .open(path.join("held"))
            .unwrap();
        let holder = thread::spawn(move || {
            thread::sleep(gdl_files::RETRY_INTERVAL * 2);
            drop(file);
        });
        held_window(profile, log.clone()).finish();
        holder.join().unwrap();
        assert!(!path.exists());
        assert!(
            !log.tail(usize::MAX)
                .iter()
                .any(|line| line.contains("profile cleanup failed"))
        );
    }

    #[test]
    fn a_hand_over_removes_its_temporary_profile_before_direct_exit() {
        let root = tempfile::tempdir().unwrap();
        let log = Arc::new(LauncherLog::new(root.path()));
        let profile = temporary_profile(root.path()).unwrap();
        let path = profile.path().to_path_buf();
        fs::write(path.join("profile-file"), b"temporary").unwrap();
        let state = held_window(profile, log);
        let slot = WindowSlot::default();
        slot.replace(state.clone());
        let mut exited = false;
        exit_after_cleanup(&slot, || {
            assert!(!path.exists());
            assert!(slot.current().is_none());
            assert!(lock(&state.watch.0).stopped);
            assert!(lock(&state.temporary).is_none());
            exited = true;
        });
        assert!(exited);
    }

    #[test]
    fn the_hand_over_page_time_is_logged_once_and_flags_only_a_slow_page() {
        for elapsed in [
            Duration::ZERO,
            HAND_OVER_PAGE_FLAG,
            HAND_OVER_PAGE_FLAG + Duration::from_millis(1),
        ] {
            let root = tempfile::tempdir().unwrap();
            let log = LauncherLog::new(root.path());
            let began = Instant::now();
            let measurement = HandOverPage::new(Some(began));
            measurement.ready(&log, began + elapsed);
            measurement.ready(&log, began + Duration::from_secs(90));
            let text = log.tail(10).join("\n");
            assert_eq!(text.matches("handOverPage ").count(), 1);
            assert!(text.contains(&format!("handOverPage {}", elapsed.as_millis())));
            assert_eq!(
                text.contains("exceeded its startup wait"),
                elapsed > HAND_OVER_PAGE_FLAG
            );
        }
        let root = tempfile::tempdir().unwrap();
        let log = LauncherLog::new(root.path());
        HandOverPage::new(None).ready(&log, Instant::now());
        assert!(!log.tail(10).join("\n").contains("handOverPage"));
    }

    #[test]
    fn a_recreated_window_reaches_its_own_readiness_watch() {
        let root = tempfile::tempdir().unwrap();
        let log = Arc::new(LauncherLog::new(root.path()));
        let first = held_window(temporary_profile(root.path()).unwrap(), log.clone());
        let second = held_window(temporary_profile(root.path()).unwrap(), log);
        let slot = WindowSlot::default();
        assert!(slot.current().is_none());
        slot.replace(first.clone());
        let current = slot.current().unwrap();
        assert!(Arc::ptr_eq(&current, &first));
        assert!(lock(&current.watch.0).ready());

        slot.replace(second.clone());
        let current = slot.current().unwrap();
        assert!(Arc::ptr_eq(&current, &second));
        assert!(lock(&first.watch.0).stopped);
        assert!(!lock(&first.watch.0).ready());
        assert!(lock(&current.watch.0).ready());
        assert!(!lock(&current.watch.0).ready());
        slot.finish();
        assert!(slot.current().is_none());
        assert!(lock(&second.watch.0).stopped);
    }

    #[test]
    fn replacing_a_closed_window_releases_only_its_temporary_profile() {
        let root = tempfile::tempdir().unwrap();
        let log = Arc::new(LauncherLog::new(root.path()));
        let old_profile = temporary_profile(root.path()).unwrap();
        let old_path = old_profile.path().to_path_buf();
        let new_profile = temporary_profile(root.path()).unwrap();
        let new_path = new_profile.path().to_path_buf();
        fs::write(old_path.join("old"), b"closed profile").unwrap();
        fs::write(new_path.join("new"), b"current profile").unwrap();
        let old = held_window(old_profile, log.clone());
        let new = held_window(new_profile, log);
        let slot = WindowSlot::default();
        slot.replace(old.clone());
        assert!(old_path.is_dir());
        assert!(new_path.is_dir());

        slot.replace(new.clone());
        assert!(!old_path.exists());
        assert!(lock(&old.temporary).is_none());
        assert_eq!(fs::read(new_path.join("new")).unwrap(), b"current profile");
        assert!(lock(&new.temporary).is_some());

        slot.finish();
        assert!(!new_path.exists());
        assert!(lock(&new.temporary).is_none());
        slot.finish();
        old.finish();
        new.finish();
        assert!(slot.current().is_none());
    }

    fn forwarded_events(id: u32) -> Vec<(String, Value)> {
        vec![
            (
                "open-paths".into(),
                serde_json::json!({"paths": [format!("disc-{id}.iso")], "from": "secondStart"}),
            ),
            (
                "newer-launcher".into(),
                serde_json::json!({"path": format!("launcher-{id}.exe"), "version": "1.2.3"}),
            ),
        ]
    }

    #[test]
    fn starts_before_setup_wait_for_the_pages_listeners_in_order() {
        let root = tempfile::tempdir().unwrap();
        let log = Arc::new(LauncherLog::new(root.path()));
        let slot = WindowSlot::default();
        let first = forwarded_events(1);
        let second = forwarded_events(2);
        assert!(slot.forwarded(first.clone()).is_empty());
        slot.replace(held_window(temporary_profile(root.path()).unwrap(), log));
        assert!(slot.forwarded(second.clone()).is_empty());
        assert_eq!(slot.ready_events(), [first, second].concat());
        assert!(slot.ready_events().is_empty());
        assert!(slot.forwarded(Vec::new()).is_empty());

        let later = forwarded_events(3);
        assert_eq!(slot.forwarded(later.clone()), later);
        assert!(slot.ready_events().is_empty());
        slot.finish();
    }

    #[test]
    fn a_missing_window_keeps_forwarded_events_for_its_replacement_once() {
        let root = tempfile::tempdir().unwrap();
        let log = Arc::new(LauncherLog::new(root.path()));
        let slot = WindowSlot::default();
        slot.replace(held_window(
            temporary_profile(root.path()).unwrap(),
            log.clone(),
        ));
        assert!(slot.ready_events().is_empty());
        let before = forwarded_events(1);
        assert_eq!(slot.forwarded(before.clone()), before);

        slot.hold_events();
        let missing = forwarded_events(2);
        assert!(slot.forwarded(missing.clone()).is_empty());
        slot.replace(held_window(
            temporary_profile(root.path()).unwrap(),
            log.clone(),
        ));
        let building = forwarded_events(3);
        assert!(slot.forwarded(building.clone()).is_empty());
        assert_eq!(slot.ready_events(), [missing, building].concat());
        assert!(slot.ready_events().is_empty());

        // Replacement itself also closes readiness, even without an earlier forwarding call.
        slot.replace(held_window(temporary_profile(root.path()).unwrap(), log));
        let next = forwarded_events(4);
        assert!(slot.forwarded(next.clone()).is_empty());
        assert_eq!(slot.ready_events(), next);
        assert!(slot.ready_events().is_empty());
        slot.finish();
    }

    #[test]
    fn a_failed_build_retries_once_with_a_temporary_profile() {
        let root = tempfile::tempdir().unwrap();
        let log = LauncherLog::new(root.path());
        let profile = root.path().join("webview/1.2.3");
        fs::create_dir_all(&profile).unwrap();
        fs::write(profile.join("keep"), b"old profile").unwrap();
        for second_succeeds in [false, true] {
            let mut calls = Vec::new();
            // Each build is heard of before it begins, and only a returned window as built.
            let heard = RefCell::new(Vec::new());
            let result = build_with_retry(
                &profile,
                root.path(),
                &log,
                |step| heard.borrow_mut().push(Some(step)),
                |path| {
                    heard.borrow_mut().push(None);
                    calls.push(path.to_path_buf());
                    real_directory(path).unwrap();
                    if calls.len() == 2 && second_succeeds {
                        Ok(42)
                    } else {
                        Err(failed("synthetic build refusal"))
                    }
                },
            );
            let mut expected = vec![
                Some(BuildStep::Building { retried: false }),
                None,
                Some(BuildStep::Building { retried: true }),
                None,
            ];
            if second_succeeds {
                expected.push(Some(BuildStep::Built));
            }
            assert_eq!(heard.into_inner(), expected);
            assert_eq!(calls.len(), 2);
            assert_eq!(calls[0], profile);
            assert_ne!(calls[1], profile);
            assert_eq!(calls[1].parent(), Some(root.path()));
            assert!(
                calls[1]
                    .file_name()
                    .unwrap()
                    .to_str()
                    .unwrap()
                    .starts_with(TEMPORARY_PROFILE_PREFIX)
            );
            if second_succeeds {
                let (value, temporary) = result.unwrap();
                assert_eq!(value, 42);
                let temporary = temporary.unwrap();
                assert_eq!(temporary.path(), calls[1]);
                assert!(calls[1].is_dir());
                temporary.close().unwrap();
            } else {
                assert!(matches!(result, Err(StartRefusal::WindowFailed { .. })));
            }
            assert!(!calls[1].exists());
            assert_eq!(fs::read(profile.join("keep")).unwrap(), b"old profile");
        }
        let lines = log.tail(20);
        assert_eq!(
            lines
                .iter()
                .filter(|line| line.contains("Version profile build refused"))
                .count(),
            2
        );
        assert_eq!(
            lines
                .iter()
                .filter(|line| line.contains("Retrying the window"))
                .count(),
            2
        );
    }

    #[test]
    fn a_successful_version_profile_build_needs_no_temporary_folder() {
        let root = tempfile::tempdir().unwrap();
        let log = LauncherLog::new(root.path());
        let profile = root.path().join("webview/1.2.3");
        let unavailable = root.path().join("no-temporary-parent");
        let mut calls = 0;
        let heard = RefCell::new(Vec::new());
        let (value, temporary) = build_with_retry(
            &profile,
            &unavailable,
            &log,
            |step| heard.borrow_mut().push(Some(step)),
            |path| {
                heard.borrow_mut().push(None);
                calls += 1;
                assert_eq!(path, profile);
                real_directory(path).unwrap();
                Ok(42)
            },
        )
        .unwrap();
        assert_eq!(value, 42);
        assert_eq!(calls, 1);
        assert_eq!(
            heard.into_inner(),
            [
                Some(BuildStep::Building { retried: false }),
                None,
                Some(BuildStep::Built),
            ]
        );
        assert!(temporary.is_none());
        assert!(!unavailable.exists());
    }

    #[test]
    fn a_temporary_profile_is_never_an_existing_folder_or_link() {
        let root = tempfile::tempdir().unwrap();
        let existing = root
            .path()
            .join(format!("{TEMPORARY_PROFILE_PREFIX}existing"));
        fs::create_dir(&existing).unwrap();
        fs::write(existing.join("keep"), b"existing contents").unwrap();
        let file = root.path().join(format!("{TEMPORARY_PROFILE_PREFIX}file"));
        fs::write(&file, b"existing file").unwrap();
        let first = temporary_profile(root.path()).unwrap();
        let second = temporary_profile(root.path()).unwrap();
        assert_ne!(first.path(), second.path());
        assert_ne!(first.path(), existing);
        real_directory(first.path()).unwrap();
        real_directory(second.path()).unwrap();
        let link = root.path().join(format!("{TEMPORARY_PROFILE_PREFIX}link"));
        link_folder(&link, &existing).unwrap();
        let third = temporary_profile(root.path()).unwrap();
        assert_ne!(third.path(), link);
        real_directory(third.path()).unwrap();
        third.close().unwrap();
        assert!(real_directory(&link).is_err());
        assert!(link.is_dir());
        first.close().unwrap();
        second.close().unwrap();
        assert_eq!(
            fs::read(existing.join("keep")).unwrap(),
            b"existing contents"
        );
        assert_eq!(fs::read(file).unwrap(), b"existing file");
    }

    #[cfg(unix)]
    #[test]
    fn its_mode_is_0700() {
        use std::os::unix::fs::PermissionsExt;
        let root = tempfile::tempdir().unwrap();
        let temporary = temporary_profile(root.path()).unwrap();
        assert_eq!(
            fs::metadata(temporary.path()).unwrap().permissions().mode() & 0o777,
            0o700
        );
    }

    #[test]
    fn a_file_at_either_profile_boundary_is_preserved_and_uses_the_retry() {
        for blocked_root in [false, true] {
            let root = tempfile::tempdir().unwrap();
            let log = LauncherLog::new(root.path());
            let profiles = root.path().join("webview");
            let profile = profiles.join("1.2.3");
            let blocked = if blocked_root {
                &profiles
            } else {
                fs::create_dir(&profiles).unwrap();
                &profile
            };
            fs::write(blocked, b"keep this file").unwrap();
            let mut calls = Vec::new();
            let mut heard = Vec::new();
            let (_, temporary) = build_with_retry(
                &profile,
                root.path(),
                &log,
                |step| heard.push(step),
                |path| {
                    calls.push(path.to_path_buf());
                    Ok(())
                },
            )
            .unwrap();
            let temporary = temporary.unwrap();
            assert_eq!(calls, [temporary.path()]);
            // A version profile that could not be prepared is a first build that failed.
            assert_eq!(
                heard,
                [BuildStep::Building { retried: true }, BuildStep::Built]
            );
            temporary.close().unwrap();
            assert_eq!(fs::read(blocked).unwrap(), b"keep this file");
        }
    }

    #[test]
    fn linked_profile_boundaries_are_refused_but_ancestors_are_resolved() {
        let root = tempfile::tempdir().unwrap();
        let target = root.path().join("target");
        fs::create_dir(&target).unwrap();
        fs::write(target.join("keep"), b"untouched").unwrap();
        let linked_root = root.path().join("linked-root");
        link_folder(&linked_root, &target).unwrap();
        assert!(prepare_profile(&linked_root.join("1.2.3")).is_err());
        assert!(!target.join("1.2.3").exists());
        assert!(real_directory(&linked_root).is_err());
        assert_eq!(fs::read(target.join("keep")).unwrap(), b"untouched");
        let profiles = root.path().join("webview");
        fs::create_dir(&profiles).unwrap();
        let linked_profile = profiles.join("1.2.3");
        link_folder(&linked_profile, &target).unwrap();
        assert!(prepare_profile(&linked_profile).is_err());
        assert!(real_directory(&linked_profile).is_err());
        assert_eq!(fs::read(target.join("keep")).unwrap(), b"untouched");
        prepare_profile(&linked_root.join("webview/1.2.3")).unwrap();
        assert!(target.join("webview/1.2.3").is_dir());
        assert_eq!(fs::read(target.join("keep")).unwrap(), b"untouched");
    }

    #[test]
    fn the_size_keeps_the_scrolls_shape_within_the_work_area() {
        let size = |width, height, scale| {
            window_size(Some((tauri::PhysicalSize::new(width, height), scale)))
        };
        assert_eq!(window_size(None), DEFAULT_SIZE);
        for (width, height, scale) in [(1000, 700, 0.0), (1000, 700, f64::NAN), (0, 0, 1.0)] {
            assert_eq!(size(width, height, scale), DEFAULT_SIZE);
        }
        // A 1366x768 screen at 200% with a 40px taskbar has a 683x364 logical work area: the
        // scroll is smaller than the check's layouts, and a centred window's top stays on it.
        for (work, scale, expected) in [
            ((1920, 1080), 1.0, DEFAULT_SIZE),
            ((1366, 728), 1.0, LogicalSize::new(1010.0, 654.0)),
            ((1366, 728), 2.0, LogicalSize::new(505.0, 327.0)),
            ((2732, 1456), 2.0, LogicalSize::new(1010.0, 654.0)),
            ((1000, 700), 1.0, LogicalSize::new(900.0, 583.0)),
        ] {
            let fitted = size(work.0, work.1, scale);
            assert_eq!(fitted, expected, "{work:?} at {scale}");
            let logical: LogicalSize<f64> =
                tauri::PhysicalSize::new(work.0, work.1).to_logical(scale);
            assert!(
                fitted.width <= MAX_WORK_AREA_SHARE * logical.width,
                "{work:?}"
            );
            assert!(
                fitted.height <= MAX_WORK_AREA_SHARE * logical.height,
                "{work:?}"
            );
            assert!(
                (fitted.height - fitted.width * DEFAULT_SIZE.height / DEFAULT_SIZE.width).abs()
                    <= 1.0,
                "{work:?} lost the scroll's shape"
            );
            assert!(fitted.width <= DEFAULT_SIZE.width && fitted.height <= DEFAULT_SIZE.height);
        }
        assert!(size(1366, 728, 2.0).height < MIN_SIZE.height);
    }

    #[test]
    fn the_hidden_check_opens_at_a_size_its_layouts_return_to() {
        // A 1366x768 screen at 200%, and a 1920x1080 one at 200% with its taskbar: the scroll fits
        // them below the check's smallest layout, which the check could not return to.
        for (width, height, scale) in [(1366, 728, 2.0), (1920, 1000, 2.0), (1920, 1040, 1.0)] {
            let work = Some((tauri::PhysicalSize::new(width, height), scale));
            let checked = opening_size(work, true);
            assert_eq!(checked, DEFAULT_SIZE);
            assert!(checked.width >= MIN_SIZE.width && checked.height >= MIN_SIZE.height);
            assert_eq!(opening_size(work, false), window_size(work));
        }
        assert_eq!(opening_size(None, true), DEFAULT_SIZE);
        let small = Some((tauri::PhysicalSize::new(1920, 1000), 2.0));
        assert!(window_size(small).height < MIN_SIZE.height);
        // Every mode but the check opens at the fitted size.
        let source = production_window_source();
        assert_eq!(
            source
                .matches("opening_size(work_area,check.is_some())")
                .count(),
            1
        );
        assert_eq!(source.matches("window_size(").count(), 2);
    }

    /// The production builder's first statement, whitespace removed: the builder every window takes
    /// whatever its mode, before a check's scripts or the GPU's switch are added to it.
    fn production_builder_chain(source: &str) -> &str {
        let start = source
            .find("letmutbuilder=tauri::WebviewWindowBuilder::new(")
            .expect("the production builder");
        let end = source[start..].find(';').expect("the builder's statement") + start;
        &source[start..end]
    }

    /// The window's frame calls, each made once on the builder every window takes.
    const FRAME_CALLS: [&str; 6] = [
        ".decorations(false)",
        ".transparent(true)",
        ".shadow(false)",
        ".resizable(false)",
        ".maximizable(false)",
        ".center()",
    ];

    /// The window is the scroll: frameless, transparent, unshadowed, fixed and centred, with no
    /// colour of its own, and its system menu trimmed once it is built.
    fn the_scroll_is_built(source: &str) -> bool {
        let chain = production_builder_chain(source);
        let built = source
            .find(concat!(
                ".on_navigation(only_own_origin)",
                ".on_new_window(|url,_|deny_new_window(url))",
                ".build()"
            ))
            .unwrap_or(usize::MAX);
        let trimmed = source.find("trim_system_menu(&window,&log);");
        FRAME_CALLS
            .iter()
            .all(|call| chain.matches(call).count() == 1)
            // No other place sets them again, before the build or after it.
            && FRAME_CALLS
                .iter()
                .map(|call| &call[..=call.find('(').expect("a call")])
                .all(|name| source.matches(name).count() == 1)
            && [
                ".set_resizable(",
                ".set_maximizable(",
                ".set_shadow(",
                ".set_min_size(",
                ".set_size(",
                ".set_fullscreen(",
                ".maximize(",
                ".set_always_on_top(",
            ]
            .iter()
            .all(|call| !source.contains(call))
            && [
                ".background_color(",
                ".min_inner_size(",
                ".decorations(true)",
                ".transparent(false)",
                ".shadow(true)",
                ".resizable(true)",
                ".maximizable(true)",
                ".maximized(",
            ]
            .iter()
            .all(|call| !source.contains(call))
            && source.matches("trim_system_menu(&window,&log);").count() == 1
            && trimmed.is_some_and(|at| at > built)
            && source.contains("crate::platform::trim_system_menu(hwnd.0asisize)")
    }

    #[test]
    fn a_page_that_never_draws_is_shown_framed_on_a_dark_ground() {
        // The ready page is shown as the scroll, with no frame and no colour of its own; only the
        // watchdog's reveal, of a page that never reported ready, gives the window both.
        let source = production_window_source();
        let watchdog = |source: &str| {
            let start = source
                .find("WatchAction::Show=>{")
                .expect("the watchdog's reveal");
            let end = source[start..]
                .find("WatchAction::None=>{")
                .expect("the watchdog's wait")
                + start;
            source[start..end].to_owned()
        };
        let framed = |source: &str| {
            watchdog(source).contains("letErr(error)=show_stalled(&window)")
                && source.contains(concat!(
                    "fnshow_stalled<R:Runtime>(window:&WebviewWindow<R>)->tauri::Result<()>{",
                    "window.set_background_color(Some(STALLED_BACKGROUND))?;",
                    "window.set_decorations(true)?;",
                    "show(window)}"
                ))
                && source.matches("show_stalled(").count() == 1
                && source.matches("set_decorations(").count() == 1
                && source.matches("set_background_color(").count() == 1
        };
        assert!(framed(&source));
        assert_eq!(
            STALLED_BACKGROUND.3,
            u8::MAX,
            "the stalled ground is opaque"
        );
        for (kept, changed) in [
            (
                "letErr(error)=show_stalled(&window)",
                "letErr(error)=show(&window)",
            ),
            ("window.set_decorations(true)?;", ""),
            (
                "window.set_background_color(Some(STALLED_BACKGROUND))?;",
                "",
            ),
            (
                "if reveal && let Err(error) = show(&window)",
                "if reveal && let Err(error) = show_stalled(&window)",
            ),
        ] {
            let changed_source =
                source.replacen(&kept.replace(' ', ""), &changed.replace(' ', ""), 1);
            assert_ne!(changed_source, source, "fixture did not change {kept}");
            assert!(
                !framed(&changed_source),
                "accepted a changed reveal: {changed}"
            );
        }
    }

    #[test]
    fn the_window_is_the_scroll() {
        let source = production_window_source();
        assert!(the_scroll_is_built(&source));
        for (kept, changed) in [
            (".decorations(false)", ""),
            (".decorations(false)", ".decorations(true)"),
            (".transparent(true)", ""),
            (".shadow(false)", ".shadow(true)"),
            (
                ".resizable(false)",
                ".resizable(false).min_inner_size(720.0,467.0)",
            ),
            (".maximizable(false)", ""),
            (".center()", ""),
            (
                ".zoom_hotkeys_enabled(false)",
                ".background_color(Color(0,0,0,255)).zoom_hotkeys_enabled(false)",
            ),
            ("trim_system_menu(&window,&log);", ""),
            (
                "letErr(error)=window.set_zoom(zoom)",
                "let_=window.set_resizable(true);ifletErr(error)=window.set_zoom(zoom)",
            ),
            (
                "letErr(error)=window.set_zoom(zoom)",
                "let_=window.maximize();ifletErr(error)=window.set_zoom(zoom)",
            ),
            (
                "letErr(error)=window.set_zoom(zoom)",
                "let_=window.set_shadow(true);ifletErr(error)=window.set_zoom(zoom)",
            ),
            (
                "letErr(error)=window.set_zoom(zoom)",
                "let_=window.set_size(size);ifletErr(error)=window.set_zoom(zoom)",
            ),
        ] {
            let changed_source = source.replacen(kept, changed, 1);
            assert_ne!(changed_source, source, "fixture did not change {kept}");
            assert!(
                !the_scroll_is_built(&changed_source),
                "accepted a changed window: {changed}"
            );
        }
        // A frame call made only in a mode's branch, after the builder every window takes.
        let moved = source.replacen(".transparent(true)", "", 1).replacen(
            "builder=builder.additional_browser_args(",
            "builder=builder.transparent(true).additional_browser_args(",
            1,
        );
        assert!(moved.contains("builder=builder.transparent(true).additional_browser_args("));
        assert!(!the_scroll_is_built(&moved));
        // A trim before the build has no window to trim.
        let builder = "letmutbuilder=tauri::WebviewWindowBuilder::new(";
        let early = source
            .replacen("trim_system_menu(&window,&log);", "", 1)
            .replacen(
                builder,
                &format!("trim_system_menu(&window,&log);{builder}"),
                1,
            );
        assert!(early.contains(&format!("trim_system_menu(&window,&log);{builder}")));
        assert!(!the_scroll_is_built(&early));
    }

    #[test]
    fn only_the_own_origin_is_navigated_to() {
        let own = format!("{}://{}", OWN_ORIGIN.0, OWN_ORIGIN.1);
        for suffix in ["/", "/index.html", "/other?query=1#anchor"] {
            assert!(only_own_origin(
                &Url::parse(&format!("{own}{suffix}")).unwrap()
            ));
        }
        for denied in [
            format!("{own}:1234/"),
            format!("{own}.example/"),
            format!("{}://person@{}/", OWN_ORIGIN.0, OWN_ORIGIN.1),
            format!("{}://person:secret@{}/", OWN_ORIGIN.0, OWN_ORIGIN.1),
            "http://tauri.localhost@example.com/".into(),
            "https://tauri.localhost/".into(),
            "file:///index.html".into(),
            "data:text/html,hello".into(),
            "about:blank".into(),
        ] {
            assert!(!only_own_origin(&Url::parse(&denied).unwrap()), "{denied}");
        }
        for candidate in [
            "http://tauri.localhost/",
            "tauri://localhost/",
            "https://localhost/",
        ] {
            let url = Url::parse(candidate).unwrap();
            assert_eq!(
                only_own_origin(&url),
                (url.scheme(), url.host_str().unwrap()) == OWN_ORIGIN,
                "{candidate}"
            );
        }
    }

    #[cfg(windows)]
    #[test]
    fn the_url_parser_normalises_the_default_http_port() {
        // The navigation callback cannot distinguish these two spellings of one origin.
        let explicit = Url::parse("http://tauri.localhost:80/").unwrap();
        assert_eq!(explicit, Url::parse("http://tauri.localhost/").unwrap());
        assert_eq!(explicit.port(), None);
        assert!(only_own_origin(&explicit));
    }

    #[test]
    fn new_windows_are_denied() {
        for url in [
            format!("{}://{}/", OWN_ORIGIN.0, OWN_ORIGIN.1),
            "https://example.com/".into(),
        ] {
            assert!(matches!(
                deny_new_window::<tauri::Wry>(Url::parse(&url).unwrap()),
                NewWindowResponse::Deny
            ));
        }
    }

    /// Method-level test seams precede production code; only the test module ends this scan.
    pub(super) fn production_source(source: &str) -> &str {
        source.split_once("\nmod tests {").unwrap().0
    }

    fn production_window_source() -> String {
        production_source(include_str!("window.rs"))
            .split_whitespace()
            .collect()
    }

    #[test]
    fn production_source_keeps_code_after_test_helpers_and_excludes_the_test_module() {
        for newline in ["\n", "\r\n"] {
            let source = [
                "fn before() {}",
                "impl WindowSlot {",
                "    #[cfg(test)]",
                "    fn helper() {}",
                "}",
                "fn production_builder() {}",
                "#[cfg(test)]",
                "mod tests {",
                "    fn test_only_builder() {}",
                "}",
            ]
            .join(newline);
            let production = production_source(&source);
            assert!(production.contains("fn before() {}"));
            assert!(production.contains("fn production_builder() {}"));
            assert!(!production.contains("fn test_only_builder() {}"));
        }
    }

    /// The mock runtime discards callbacks, so their registration is checked at its source.
    fn production_guards_are_wired(source: &str) -> bool {
        source.matches("tauri::WebviewWindowBuilder::new(").count() == 1
            && source.matches(".on_navigation(").count() == 1
            && source.matches(".on_new_window(").count() == 1
            && source.contains(concat!(
                ".on_navigation(only_own_origin)",
                ".on_new_window(|url,_|deny_new_window(url))",
                ".build()"
            ))
    }

    #[test]
    fn the_production_builder_registers_the_tested_security_callbacks() {
        assert!(production_guards_are_wired(&production_window_source()));
    }

    #[test]
    fn the_builder_guard_detects_missing_changed_and_overridden_callbacks() {
        let source = production_window_source();
        for (registered, changed) in [
            (".on_navigation(only_own_origin)", ""),
            (
                ".on_navigation(only_own_origin)",
                ".on_navigation(|url|!only_own_origin(url))",
            ),
            (".on_new_window(|url,_|deny_new_window(url))", ""),
            (
                ".on_new_window(|url,_|deny_new_window(url))",
                ".on_new_window(|url,_|ifonly_own_origin(&url){NewWindowResponse::Allow}else{deny_new_window(url)})",
            ),
            (
                ".on_new_window(|url,_|deny_new_window(url)).build()",
                ".on_new_window(|url,_|deny_new_window(url)).on_navigation(|_|true).build()",
            ),
            (
                ".on_new_window(|url,_|deny_new_window(url)).build()",
                ".on_new_window(|url,_|deny_new_window(url)).on_new_window(|_,_|NewWindowResponse::Allow).build()",
            ),
        ] {
            let changed_source = source.replace(registered, changed);
            assert_ne!(
                changed_source, source,
                "fixture did not change {registered}"
            );
            assert!(
                !production_guards_are_wired(&changed_source),
                "accepted changed registration: {changed}"
            );
        }
    }

    /// When each step is heard is `build_with_retry`'s tested behaviour; the mock runtime cannot
    /// build the production window, so only the hidden check's hearing every step is checked at
    /// its source.
    fn the_check_hears_every_build_step(source: &str) -> bool {
        source.matches("build_with_retry(").count() == 1
            && source.matches(".observe(").count() == 1
            && source.contains(concat!(
                "build_with_retry(&profile,&temporary_parent,&log,",
                "|step|{ifletSome(check)=&check{check.observe(step);}},",
                "|attempt|{letmutbuilder=tauri::WebviewWindowBuilder::new("
            ))
    }

    #[test]
    fn the_hidden_check_hears_every_step_of_its_windows_build() {
        let source = production_window_source();
        assert!(the_check_hears_every_build_step(&source));
        let heard = "ifletSome(check)=&check{check.observe(step);}";
        for (label, changed) in [
            ("unheard", ""),
            (
                "only a built window",
                "ifletSome(check)=&check&&step==BuildStep::Built{check.observe(step);}",
            ),
            (
                "only the version profile",
                "ifletSome(check)=&check{ifstep!=(BuildStep::Building{retried:true}){check.observe(step);}}",
            ),
        ] {
            let changed_source = source.replacen(heard, changed, 1);
            assert_ne!(changed_source, source, "fixture did not change: {label}");
            assert!(
                !the_check_hears_every_build_step(&changed_source),
                "accepted a changed hearing: {label}"
            );
        }
    }

    #[test]
    fn check_and_preview_never_sweep() {
        let root = tempfile::tempdir().unwrap();
        let profiles = root.path().join("webview");
        let log = LauncherLog::new(root.path());
        let running = Version::parse("1.2.3").unwrap();
        for args in special_modes() {
            sweep(&args, true, &profiles, &running, &log);
            assert!(!profiles.exists());
        }
        let old = profiles.join("0.1.0");
        let current = profiles.join("1.2.3");
        fs::create_dir_all(&old).unwrap();
        fs::create_dir(&current).unwrap();
        fs::write(old.join("keep"), b"old profile").unwrap();
        for args in special_modes() {
            sweep(&args, true, &profiles, &running, &log);
            assert_eq!(fs::read(old.join("keep")).unwrap(), b"old profile");
            assert!(current.is_dir());
        }
        assert!(log.tail(20).is_empty());
        sweep(&WindowArgs::default(), true, &profiles, &running, &log);
        assert!(!old.exists());
        assert!(current.is_dir());
        let lines = log.tail(20).join("\n");
        assert!(lines.contains("Removed(\"0.1.0\")"));
        assert!(lines.contains("Kept(\"1.2.3\")"));
    }

    #[test]
    fn a_start_without_the_instance_keeps_the_predecessors_profile() {
        let root = tempfile::tempdir().unwrap();
        let profiles = root.path().join("webview");
        let log = LauncherLog::new(root.path());
        let running = Version::parse("1.2.3").unwrap();
        sweep(&WindowArgs::default(), false, &profiles, &running, &log);
        assert!(!profiles.exists());

        let old = profiles.join("0.1.0");
        let current = profiles.join("1.2.3");
        fs::create_dir_all(&old).unwrap();
        fs::create_dir(&current).unwrap();
        fs::write(old.join("keep"), b"predecessor still running").unwrap();
        fs::write(current.join("keep"), b"current profile").unwrap();
        sweep(&WindowArgs::default(), false, &profiles, &running, &log);
        assert_eq!(
            fs::read(old.join("keep")).unwrap(),
            b"predecessor still running"
        );
        assert_eq!(fs::read(current.join("keep")).unwrap(), b"current profile");
        assert!(log.tail(20).is_empty());
    }

    #[test]
    fn configuration_cannot_create_an_unguarded_window() {
        let file: serde_json::Value =
            serde_json::from_str(include_str!("../tauri.conf.json")).unwrap();
        assert_eq!(file["app"]["windows"], serde_json::json!([]));
        assert!(
            crate::context::<tauri::Wry>()
                .config()
                .app
                .windows
                .is_empty()
        );
    }
}

#[cfg(test)]
pub(crate) mod game_tests {
    use std::collections::VecDeque;

    use gdl_session::view::game::GameExitView;

    use super::*;

    /// A missing watcher event fails within the same finite wait as the synthetic game tests.
    const EVENT_WAIT: Duration = Duration::from_secs(10);

    struct RecordedState {
        exists: bool,
        calls: Vec<&'static str>,
        states: Vec<GameState>,
        linger: VecDeque<Box<dyn FnOnce() + Send>>,
        dispatching: bool,
        refuse_destroy: bool,
        refuse_reopen: bool,
    }

    /// Serializes the native thread's work while keeping every window effect in memory.
    pub(crate) struct RecordedGameWindow {
        state: Mutex<RecordedState>,
        dispatch: Mutex<()>,
        changed: Condvar,
    }

    impl RecordedGameWindow {
        pub(crate) fn new(exists: bool) -> Self {
            Self {
                state: Mutex::new(RecordedState {
                    exists,
                    calls: Vec::new(),
                    states: Vec::new(),
                    linger: VecDeque::new(),
                    dispatching: false,
                    refuse_destroy: false,
                    refuse_reopen: false,
                }),
                dispatch: Mutex::new(()),
                changed: Condvar::new(),
            }
        }

        pub(crate) fn set_exists(&self, exists: bool) {
            lock(&self.state).exists = exists;
        }

        pub(crate) fn calls(&self) -> Vec<&'static str> {
            lock(&self.state).calls.clone()
        }

        pub(crate) fn states(&self) -> Vec<GameState> {
            lock(&self.state).states.clone()
        }

        pub(crate) fn linger_count(&self) -> usize {
            lock(&self.state).linger.len()
        }

        pub(crate) fn discard_lingers(&self) {
            let pending = std::mem::take(&mut lock(&self.state).linger);
            drop(pending);
        }

        pub(crate) fn run_linger(&self) {
            let work = lock(&self.state)
                .linger
                .pop_front()
                .expect("no linger queued");
            self.dispatch(work).unwrap();
        }

        pub(crate) fn complete_destroy(&self, slot: &WindowSlot, log: &LauncherLog) {
            self.set_exists(false);
            after_destroy(slot, self, log);
        }

        pub(crate) fn wait_for_exit(&self, count: usize) -> GameState {
            self.wait_for_exit_if_any(count)
                .expect("game watcher did not finish reporting its exit")
        }

        pub(crate) fn wait_for_exit_if_any(&self, count: usize) -> Option<GameState> {
            if count == 0 {
                return None;
            }
            let (state, _) = self
                .changed
                .wait_timeout_while(lock(&self.state), EVENT_WAIT, |state| {
                    state.dispatching
                        || state
                            .states
                            .iter()
                            .filter(|game| game.state == "exited")
                            .count()
                            < count
                })
                .unwrap_or_else(|error| error.into_inner());
            if state.dispatching {
                return None;
            }
            state
                .states
                .iter()
                .filter(|game| game.state == "exited")
                .nth(count - 1)
                .cloned()
        }
    }

    impl GameWindow for RecordedGameWindow {
        fn dispatch(&self, work: Box<dyn FnOnce() + Send>) -> Result<(), LauncherError> {
            let _dispatch = lock(&self.dispatch);
            lock(&self.state).dispatching = true;
            work();
            lock(&self.state).dispatching = false;
            self.changed.notify_all();
            Ok(())
        }

        fn linger(&self, work: Box<dyn FnOnce() + Send>) -> Result<(), LauncherError> {
            lock(&self.state).linger.push_back(work);
            Ok(())
        }

        fn exists(&self) -> bool {
            lock(&self.state).exists
        }

        fn emit(&self, game: &GameState) {
            lock(&self.state).states.push(game.clone());
        }

        fn destroy(&self) -> Result<(), LauncherError> {
            let mut state = lock(&self.state);
            state.calls.push("destroy");
            if state.refuse_destroy {
                Err(LauncherError::io(&io::Error::other("destroy refused")))
            } else {
                Ok(())
            }
        }

        fn reopen(&self) -> Result<(), LauncherError> {
            let mut state = lock(&self.state);
            state.calls.push("reopen");
            if state.refuse_reopen {
                Err(LauncherError::io(&io::Error::other("reopen refused")))
            } else {
                state.exists = true;
                Ok(())
            }
        }

        fn exit(&self) {
            lock(&self.state).calls.push("exit");
        }
    }

    struct Case {
        _folder: tempfile::TempDir,
        log: Arc<LauncherLog>,
        slot: Arc<WindowSlot>,
        window: Arc<RecordedGameWindow>,
    }

    impl Case {
        fn new(exists: bool) -> Self {
            let folder = tempfile::tempdir().unwrap();
            let log = Arc::new(LauncherLog::new(&folder.path().canonicalize().unwrap()));
            let slot = Arc::new(WindowSlot::default());
            slot.install_for_test(log.clone());
            Self {
                _folder: folder,
                log,
                slot,
                window: Arc::new(RecordedGameWindow::new(exists)),
            }
        }

        fn begin(&self) -> (Arc<WindowWatcher>, Observer) {
            let watcher =
                WindowWatcher::begin(self.slot.clone(), self.window.clone(), self.log.clone())
                    .unwrap();
            let observer = Observer(watcher.clone());
            assert!(lock(&self.slot.0).life.keeps_process());
            (watcher, observer)
        }

        fn start(&self) -> (Arc<WindowWatcher>, Observer) {
            let (watcher, observer) = self.begin();
            watcher.answer(&Ok(running()));
            assert!(lock(&self.slot.0).life.keeps_process());
            (watcher, observer)
        }

        fn destroyed(&self) {
            self.window.complete_destroy(&self.slot, &self.log);
        }
    }

    impl Drop for Case {
        fn drop(&mut self) {
            self.window.discard_lingers();
        }
    }

    fn running() -> GameState {
        gdl_session::check_states::page_states()
            .into_iter()
            .find(|page| page.id == "w5-game-running")
            .unwrap()
            .game
            .unwrap()
    }

    fn ended(unexpected: bool) -> GameState {
        GameState {
            state: "exited",
            exit: Some(GameExitView {
                code: Some(if unexpected { 3 } else { 0 }),
                signal: None,
                duration_ms: 12_345,
                unexpected,
                error: None,
                tail: vec!["synthetic final line".into()],
            }),
            ..running()
        }
    }

    #[test]
    fn the_game_s_end_exits_or_reopens() {
        for unexpected in [false, true] {
            let case = Case::new(false);
            let (_watcher, observer) = case.start();
            let game = ended(unexpected);
            observer.ended(&game);
            assert_eq!(case.window.wait_for_exit(1), game);
            assert_eq!(
                case.window.calls(),
                [if unexpected { "reopen" } else { "exit" }]
            );
            assert!(lock(&case.slot.0).life.game.is_none());
            assert!(!lock(&case.slot.0).life.keeps_process());
        }
    }

    #[test]
    fn a_job_after_play_keeps_the_page_and_defers_a_normal_game_exit() {
        for present in [false, true] {
            let case = Case::new(true);
            let (_watcher, observer) = case.start();
            let work = case
                .slot
                .reserve(WorkKind::Job, case.window.clone(), case.log.clone())
                .unwrap();
            case.window.run_linger();
            assert!(case.window.calls().is_empty());
            case.window.set_exists(present);
            observer.ended(&ended(false));
            assert_eq!(case.window.states(), [running(), ended(false)]);
            assert!(case.window.calls().is_empty());
            assert!(lock(&case.slot.0).life.game.is_some());
            assert!(case.slot.prevent_exit(Some(0), present));
            work.finished(false);
            assert!(lock(&case.slot.0).life.game.is_none());
            assert_eq!(
                case.window.calls(),
                if present { vec![] } else { vec!["exit"] }
            );
            if !present {
                assert!(
                    case.slot
                        .reserve(WorkKind::Job, case.window.clone(), case.log.clone())
                        .is_err()
                );
            }
        }
    }

    #[test]
    fn work_rolls_back_transfers_and_cannot_release_a_later_reservation() {
        let case = Case::new(true);
        let reserve = |kind| {
            case.slot
                .reserve(kind, case.window.clone(), case.log.clone())
        };
        let failed = reserve(WorkKind::Job).unwrap();
        drop(failed);
        let job = reserve(WorkKind::Job).unwrap();
        job.finished(true);
        assert!(matches!(
            lock(&case.slot.0).life.work.as_ref().unwrap().kind,
            WorkKind::HandOver
        ));
        assert_eq!(reserve(WorkKind::Job).err().unwrap().rule, "jobRunning");
        assert!(case.slot.prevent_exit(None, false));
        assert!(case.slot.prevent_exit(Some(0), false));
        job.release();
        let next = reserve(WorkKind::Job).unwrap();
        drop(job);
        assert_eq!(
            reserve(WorkKind::HandOver).err().unwrap().rule,
            "jobRunning"
        );
        drop(next);
        assert!(!case.slot.prevent_exit(Some(0), true));
        assert!(
            reserve(WorkKind::Job).is_err(),
            "accepted exit closes admission atomically"
        );
    }

    #[test]
    fn work_requires_a_live_page_and_cannot_enter_native_destruction() {
        let case = Case::new(true);
        let reserve = || {
            case.slot
                .reserve(WorkKind::Job, case.window.clone(), case.log.clone())
        };
        let (_watcher, _observer) = case.start();
        case.window.run_linger();
        assert!(reserve().is_err());
        case.destroyed();
        assert!(reserve().is_err());
        case.slot.install_for_test(case.log.clone());
        assert!(reserve().is_ok());
    }

    #[test]
    fn an_automatic_update_is_admitted_before_its_window_but_never_while_leaving() {
        let case = Case::new(false);
        let slot = Arc::new(WindowSlot::default());
        let before_window =
            || slot.reserve_before_window(WorkKind::Job, case.window.clone(), case.log.clone());
        // No window has been built yet: an ordinary job waits for one, the automatic update not.
        assert!(
            slot.reserve(WorkKind::Job, case.window.clone(), case.log.clone())
                .is_err()
        );
        let work = before_window().unwrap();
        assert_eq!(before_window().err().unwrap().rule, "jobRunning");
        // Its job keeps the process, an explicit exit included, until it ends.
        assert!(slot.prevent_exit(None, false));
        assert!(slot.prevent_exit(Some(0), false));
        // The window built for it shows the same work.
        slot.install_for_test(case.log.clone());
        assert!(lock(&slot.0).life.work.is_some());
        drop(work);
        assert!(lock(&slot.0).life.work.is_none());
        assert!(slot.ask_close());
        assert!(before_window().is_err(), "a closing window admits nothing");
        slot.cancel_close();
        assert!(!slot.prevent_exit(Some(0), true));
        assert!(before_window().is_err(), "an accepted exit admits nothing");
    }

    #[test]
    fn a_deciding_run_keeps_an_unasked_exit_but_not_its_own() {
        let slot = WindowSlot::default();
        assert!(!slot.prevent_exit(None, false));
        slot.set_deciding(true);
        assert!(slot.prevent_exit(None, false));
        assert!(!slot.prevent_exit(Some(0), false));
        let slot = WindowSlot::default();
        slot.set_deciding(true);
        slot.set_deciding(false);
        assert!(!slot.prevent_exit(None, false));
    }

    #[test]
    fn release_obeys_close_notification_and_reconciles_a_racing_close_once() {
        for armed_before_release in [false, true] {
            let case = Case::new(true);
            let work = case
                .slot
                .reserve(WorkKind::Job, case.window.clone(), case.log.clone())
                .unwrap();
            assert!(case.slot.ask_close());
            lock(&case.slot.0).life.close_ready = armed_before_release;
            close_if_idle(&case.slot, case.window.as_ref(), &case.log);
            assert!(case.window.calls().is_empty());
            work.finished(false);
            if !armed_before_release {
                assert!(
                    case.window.calls().is_empty(),
                    "the closing notice is still pending"
                );
                lock(&case.slot.0).life.close_ready = true;
            }
            close_if_idle(&case.slot, case.window.as_ref(), &case.log);
            close_if_idle(&case.slot, case.window.as_ref(), &case.log);
            assert_eq!(case.window.calls(), ["destroy"]);
        }
    }

    #[test]
    fn a_game_ending_before_its_answer_never_announces_running_or_lingers() {
        let case = Case::new(true);
        let (watcher, observer) = case.begin();
        let game = ended(true);
        observer.ended(&game);
        drop(observer);
        assert!(case.window.states().is_empty());
        watcher.answer(&Ok(running()));
        assert_eq!(case.window.states(), [game]);
        assert_eq!(case.window.linger_count(), 0);
        assert!(case.window.calls().is_empty());
        assert!(lock(&case.slot.0).life.game.is_none());
    }

    #[test]
    fn a_game_ending_during_destruction_waits_for_destroyed() {
        for unexpected in [false, true] {
            let case = Case::new(true);
            let (_watcher, observer) = case.start();
            case.window.run_linger();
            assert_eq!(case.window.calls(), ["destroy"]);
            assert!(case.slot.is_closing());
            observer.ended(&ended(unexpected));
            assert_eq!(case.window.calls(), ["destroy"]);
            assert!(lock(&case.slot.0).life.game.is_some());
            case.destroyed();
            assert_eq!(
                case.window.calls(),
                ["destroy", if unexpected { "reopen" } else { "exit" }]
            );
            assert_eq!(case.window.states(), [running(), ended(unexpected)]);
            assert!(lock(&case.slot.0).life.game.is_none());
        }
    }

    #[test]
    fn an_unused_observer_keeps_the_running_games_watcher() {
        let case = Case::new(true);
        let (first, observer) = case.start();
        let (second, unused) = case.begin();
        drop(unused);
        second.answer(&Ok(running()));
        assert!(lock(&case.slot.0).life.matches(&first.token));
        assert_eq!(case.window.states(), [running()]);
        assert_eq!(case.window.linger_count(), 1);
        observer.ended(&ended(true));
        assert_eq!(case.window.states(), [running(), ended(true)]);
        case.window.run_linger();
        assert!(case.window.calls().is_empty());
    }

    #[test]
    fn an_unused_observer_preserves_an_end_during_the_repeated_call() {
        let case = Case::new(false);
        let (_first, observer) = case.start();
        let (second, unused) = case.begin();
        observer.ended(&ended(true));
        assert!(case.window.calls().is_empty());
        drop(unused);
        second.answer(&Ok(running()));
        assert_eq!(case.window.calls(), ["reopen"]);
        assert_eq!(case.window.states(), [running(), ended(true)]);
    }

    #[test]
    fn a_linger_cannot_destroy_a_recreated_window_or_a_new_games_window() {
        let replaced = Case::new(true);
        let (_first, _observer) = replaced.start();
        replaced.slot.install_for_test(replaced.log.clone());
        replaced.window.run_linger();
        assert!(replaced.window.calls().is_empty());

        let new_game = Case::new(true);
        let (_first, old_observer) = new_game.start();
        old_observer.ended(&ended(true));
        let (_second, new_observer) = new_game.start();
        old_observer.ended(&ended(true));
        new_game.window.run_linger();
        assert!(new_game.window.calls().is_empty());
        assert_eq!(
            new_game.window.states(),
            [running(), ended(true), running()]
        );
        new_game.window.run_linger();
        assert_eq!(new_game.window.calls(), ["destroy"]);
        new_observer.ended(&ended(false));
        new_game.destroyed();
        assert_eq!(new_game.window.calls(), ["destroy", "exit"]);
    }

    #[test]
    fn a_linger_without_a_window_never_waits_for_another_destroyed_event() {
        let case = Case::new(false);
        let (_watcher, observer) = case.start();
        case.window.run_linger();
        assert!(!case.slot.is_closing());
        assert!(case.window.calls().is_empty());
        observer.ended(&ended(true));
        assert_eq!(case.window.calls(), ["reopen"]);
    }

    #[test]
    fn a_second_start_keeps_the_window_before_linger_and_during_launch() {
        for during_launch in [false, true] {
            let case = Case::new(true);
            let (watcher, observer) = case.begin();
            if !during_launch {
                watcher.answer(&Ok(running()));
            }
            assert!(case.slot.forwarded(Vec::new()).is_empty());
            if during_launch {
                watcher.answer(&Ok(running()));
            }
            case.window.run_linger();
            assert!(case.window.calls().is_empty());
            assert!(!case.slot.is_closing());
            observer.ended(&ended(false));
            assert!(case.window.calls().is_empty());
            assert_eq!(case.window.states(), [running(), ended(false)]);
        }
    }

    #[test]
    fn a_second_start_during_destruction_reopens_and_replays_paths_once() {
        for game_end in [None, Some(false), Some(true)] {
            for has_paths in [false, true] {
                let case = Case::new(true);
                assert!(case.slot.ready_events().is_empty());
                let (_watcher, observer) = case.start();
                case.window.run_linger();
                let events = if has_paths {
                    vec![(
                        "open-paths".to_owned(),
                        serde_json::json!({"paths": ["synthetic-forwarded"], "from": "secondStart"}),
                    )]
                } else {
                    Vec::new()
                };
                assert!(case.slot.forwarded(events.clone()).is_empty());
                assert!(case.slot.ready_events().is_empty());
                if let Some(unexpected) = game_end {
                    observer.ended(&ended(unexpected));
                }
                assert_eq!(case.window.calls(), ["destroy"]);
                case.destroyed();
                assert_eq!(case.window.calls(), ["destroy", "reopen"]);
                assert_eq!(case.slot.ready_events(), events);
                assert!(case.slot.ready_events().is_empty());
                if game_end.is_none() {
                    assert!(lock(&case.slot.0).life.keeps_process());
                    observer.ended(&ended(false));
                }
                assert!(!lock(&case.slot.0).life.keeps_process());
                assert_eq!(case.window.calls(), ["destroy", "reopen"]);
            }
        }
    }

    #[test]
    fn a_failed_launch_leaves_no_linger_or_exit_prevention() {
        let case = Case::new(true);
        let (watcher, observer) = case.begin();
        drop(observer);
        watcher.answer(&Err(LauncherError::io(&io::Error::other("start refused"))));
        let slot = lock(&case.slot.0);
        assert!(!slot.life.launching);
        assert!(slot.life.game.is_none());
        assert!(!slot.life.keeps_process());
        assert_eq!(case.window.linger_count(), 0);
        assert!(case.window.states().is_empty());
        assert!(case.window.calls().is_empty());
    }

    #[test]
    fn a_panicking_launch_releases_its_process_hold() {
        let case = Case::new(true);
        let result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
            let (watcher, _observer) = case.begin();
            let _pending = PendingLaunch(watcher);
            assert!(lock(&case.slot.0).life.keeps_process());
            panic!("synthetic launch panic");
        }));
        assert!(result.is_err());
        assert!(!lock(&case.slot.0).life.keeps_process());
        assert!(case.window.states().is_empty());
        assert!(case.window.calls().is_empty());
        assert_eq!(case.window.linger_count(), 0);
    }

    #[test]
    fn failed_native_effects_do_not_leave_an_invisible_launcher_waiting() {
        let refused_destroy = Case::new(true);
        lock(&refused_destroy.window.state).refuse_destroy = true;
        let (_watcher, observer) = refused_destroy.start();
        refused_destroy.window.run_linger();
        assert!(!refused_destroy.slot.is_closing());
        observer.ended(&ended(true));
        assert_eq!(refused_destroy.window.calls(), ["destroy"]);
        assert!(
            refused_destroy
                .log
                .tail(10)
                .iter()
                .any(|line| line.contains("destroy refused"))
        );

        let refused_reopen = Case::new(false);
        lock(&refused_reopen.window.state).refuse_reopen = true;
        let (_watcher, observer) = refused_reopen.start();
        observer.ended(&ended(true));
        assert_eq!(refused_reopen.window.calls(), ["reopen", "exit"]);
        assert!(
            refused_reopen
                .log
                .tail(10)
                .iter()
                .any(|line| line.contains("reopen refused"))
        );
    }

    #[test]
    fn the_runtime_and_game_teardown_use_the_guarded_lifecycle() {
        let startup = include_str!("startup.rs");
        assert!(startup.contains("app.run_return(crate::window::on_event)"));
        assert_eq!(GAME_WINDOW_LINGER, Duration::from_millis(300));
        let source = super::tests::production_source(include_str!("window.rs"));
        assert!(source.contains("thread::sleep(GAME_WINDOW_LINGER)"));
        assert!(source.contains("window.destroy()"));
        assert!(!source.contains("window.close()"));
        let adapter = source
            .split("pub(crate) fn on_event")
            .nth(1)
            .unwrap()
            .split("/// Mock callers")
            .next()
            .unwrap()
            .split_whitespace()
            .collect::<Vec<_>>()
            .join(" ");
        assert!(
            adapter.contains(concat!(
                "route_event( app, crate::lifecycle::Event::from_native(&event), || { ",
                "if let tauri::RunEvent::WindowEvent { ",
                "event: tauri::WindowEvent::CloseRequested { api, .. }, .. } = &event { ",
                "api.prevent_close(); } }, || { ",
                "if let tauri::RunEvent::ExitRequested { api, .. } = &event { ",
                "api.prevent_exit(); } }, );"
            )),
            "native request APIs must remain bound to their recorded prevention callbacks"
        );
    }
}
