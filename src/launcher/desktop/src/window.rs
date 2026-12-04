//! Builds the guarded window and releases its temporary profile before process exit.

use std::fs;
use std::io;
use std::path::Path;
use std::sync::{Arc, Condvar, Mutex, MutexGuard};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use gdl_release::Version;
use gdl_session::error::LauncherError;
use gdl_session::handing_over;
use gdl_session::log::{LauncherLog, Level};
use gdl_session::session::Session;
use gdl_session::view::input::PrefsPatch;
use gdl_session::window_args::WindowArgs;
use gdl_session::window_start::StartRefusal;
use serde_json::Value;
use tauri::webview::NewWindowResponse;
use tauri::window::Color;
use tauri::{AppHandle, Emitter, LogicalSize, Manager, Runtime, Url, WebviewUrl, WebviewWindow};

use crate::events::{CopyStart, HandOver};
use crate::strings::Strings;

const BACKDROP: Color = Color(0x0c, 0x08, 0x05, 0xff);
pub(crate) const WINDOW_LABEL: &str = "main";
const DEFAULT_SIZE: LogicalSize<f64> = LogicalSize {
    width: 1080.0,
    height: 700.0,
};
const MIN_SIZE: LogicalSize<f64> = LogicalSize {
    width: 720.0,
    height: 480.0,
};
/// The largest share of the monitor's logical work area used at startup.
const MAX_WORK_AREA_SHARE: f64 = 0.9;
/// A page that never answers must not leave its window hidden indefinitely.
const UI_READY_WAIT: Duration = Duration::from_secs(5);
/// A blocked native build must still leave a diagnostic before it returns.
const BUILD_WATCH: Duration = Duration::from_secs(5);
/// The replacement page should arrive within the hand-over's startup budget.
const HAND_OVER_PAGE_FLAG: Duration = Duration::from_secs(5);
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
            CopyStart::Installed => self.session.start_installed_launcher(root),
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

fn window_size(work_area: Option<(tauri::PhysicalSize<u32>, f64)>) -> LogicalSize<f64> {
    let Some((physical, scale)) = work_area.filter(|(_, scale)| scale.is_finite() && *scale > 0.0)
    else {
        return DEFAULT_SIZE;
    };
    let work: LogicalSize<f64> = physical.to_logical(scale);
    // The readable minimum takes precedence when a monitor cannot fit both constraints.
    LogicalSize {
        width: (work.width * MAX_WORK_AREA_SHARE).clamp(MIN_SIZE.width, DEFAULT_SIZE.width),
        height: (work.height * MAX_WORK_AREA_SHARE).clamp(MIN_SIZE.height, DEFAULT_SIZE.height),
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

/// A failed version profile gets exactly one new, exclusive temporary directory.
fn build_with_retry<T>(
    profile: &Path,
    temporary_parent: &Path,
    log: &LauncherLog,
    mut build: impl FnMut(&Path) -> Result<T, StartRefusal>,
) -> Result<(T, Option<tempfile::TempDir>), StartRefusal> {
    match prepare_profile(profile)
        .map_err(failed)
        .and_then(|()| build(profile))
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
            let window = build(temporary.path())?;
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
}

impl WindowSlot {
    fn current(&self) -> Option<Arc<WindowState>> {
        lock(&self.0).current.clone()
    }

    fn replace(&self, state: Arc<WindowState>) {
        let previous = {
            let mut slot = lock(&self.0);
            slot.page_ready = false;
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

    /// Retains second starts until the current page has installed its event listeners.
    pub(crate) fn forwarded(&self, events: Vec<(String, Value)>) -> Vec<(String, Value)> {
        let mut slot = lock(&self.0);
        slot.pending.extend(events);
        if slot.page_ready {
            std::mem::take(&mut slot.pending)
        } else {
            Vec::new()
        }
    }

    fn ready_events(&self) -> Vec<(String, Value)> {
        let mut slot = lock(&self.0);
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
                                    && let Err(error) = show(&window)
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
        if let Some(profile) = lock(&self.temporary).take()
            && let Err(error) = profile.close()
        {
            self.log.line(
                Level::Warn,
                &format!("Temporary web-view profile cleanup failed: {error}"),
            );
        }
    }
}

fn show<R: Runtime>(window: &WebviewWindow<R>) -> tauri::Result<()> {
    window.show()?;
    window.unminimize()?;
    window.set_focus()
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
    if !window_mode(args) {
        return Err(failed("isolated window modes are not available"));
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
    let work_area = app
        .primary_monitor()
        .map_err(failed)?
        .map(|monitor| (monitor.work_area().size, monitor.scale_factor()));
    let size = window_size(work_area);
    let zoom = session
        .prefs_set(PrefsPatch { text_size: None })
        .map_err(|error| failed(error.detail))?
        .text_size;
    let state = WindowState::start(app, args, log.clone())?;
    app.state::<Arc<WindowSlot>>().replace(state.clone());
    let built = build_with_retry(&profile, &std::env::temp_dir(), &log, |profile| {
        tauri::WebviewWindowBuilder::new(app, WINDOW_LABEL, WebviewUrl::App("index.html".into()))
            .title(strings.window_title())
            .inner_size(size.width, size.height)
            .min_inner_size(MIN_SIZE.width, MIN_SIZE.height)
            .visible(false)
            .background_color(BACKDROP)
            .zoom_hotkeys_enabled(false)
            .data_directory(profile.to_path_buf())
            .on_navigation(only_own_origin)
            .on_new_window(|url, _| deny_new_window(url))
            .build()
            .map_err(failed)
    });
    match built {
        Ok((window, temporary)) => {
            *lock(&state.temporary) = temporary;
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
            let result = build_with_retry(&profile, root.path(), &log, |path| {
                calls.push(path.to_path_buf());
                real_directory(path).unwrap();
                if calls.len() == 2 && second_succeeds {
                    Ok(42)
                } else {
                    Err(failed("synthetic build refusal"))
                }
            });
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
        let (value, temporary) = build_with_retry(&profile, &unavailable, &log, |path| {
            calls += 1;
            assert_eq!(path, profile);
            real_directory(path).unwrap();
            Ok(42)
        })
        .unwrap();
        assert_eq!(value, 42);
        assert_eq!(calls, 1);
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
            let (_, temporary) = build_with_retry(&profile, root.path(), &log, |path| {
                calls.push(path.to_path_buf());
                Ok(())
            })
            .unwrap();
            let temporary = temporary.unwrap();
            assert_eq!(calls, [temporary.path()]);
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
    fn the_size_is_clamped_to_the_work_area() {
        let size = |width, height, scale| {
            window_size(Some((tauri::PhysicalSize::new(width, height), scale)))
        };
        assert_eq!(window_size(None), DEFAULT_SIZE);
        assert_eq!(size(1920, 1080, 1.0), DEFAULT_SIZE);
        assert_eq!(size(1000, 700, 1.0), LogicalSize::new(900.0, 630.0));
        assert_eq!(size(2000, 1400, 2.0), LogicalSize::new(900.0, 630.0));
        assert_eq!(size(800, 600, 1.0), LogicalSize::new(720.0, 540.0));
        assert_eq!(size(600, 400, 1.0), MIN_SIZE);
        assert_eq!(size(1000, 700, 0.0), DEFAULT_SIZE);
        assert_eq!(size(1000, 700, f64::NAN), DEFAULT_SIZE);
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

    fn production_window_source() -> String {
        include_str!("window.rs")
            .split_once("#[cfg(test)]")
            .unwrap()
            .0
            .split_whitespace()
            .collect()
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
    fn the_backdrop_is_the_tokens_colour() {
        let token = include_str!("../../ui/styles/tokens.css")
            .lines()
            .find_map(|line| line.trim().strip_prefix("--backdrop:"))
            .unwrap()
            .trim()
            .trim_end_matches(';');
        assert_eq!(
            token,
            format!("#{:02x}{:02x}{:02x}", BACKDROP.0, BACKDROP.1, BACKDROP.2)
        );
        assert_eq!(BACKDROP.3, 0xff);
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
