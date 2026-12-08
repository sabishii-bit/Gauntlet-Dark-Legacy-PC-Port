//! Isolated window checks keep their files, timeout and report independent of a normal session.

use std::fs;
use std::io::{self, Write};
use std::path::{Path, PathBuf};
use std::sync::{Arc, Condvar, Mutex, MutexGuard, OnceLock};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use gdl_session::error::{LauncherError, SessionError};
use gdl_session::window_args::WindowArgs;
use serde::{Deserialize, Serialize};
use tauri::{AppHandle, LogicalSize, Manager, Runtime, State, WebviewWindow};

use crate::commands::{RunMode, Services};
use crate::window::{BuildStep, MIN_SIZE};

const CHECK_REPORT_WAIT: Duration = Duration::from_secs(90);
const CHECK_PASSED: u8 = 0;
const CHECK_FAILED: u8 = 2;
const CHECK_SILENT: u8 = 1;
const CHECK_FOLDER_PREFIX: &str = "gdl-launcher-check-ä-";
const SELFCHECK: &str = include_str!("../selfcheck/selfcheck.js");
const PAGE_TESTS: &str = include_str!("../selfcheck/page-tests.js");
const MAX_CHECK_SIZE: LogicalSize<f64> = LogicalSize {
    width: 1920.0,
    height: 1200.0,
};
const MIN_CHECK_ZOOM: f64 = 1.0;
const MAX_CHECK_ZOOM: f64 = 3.0;
/// Leave time for the page's two-second check deadline if the native dispatcher stops replying.
const LAYOUT_APPLY_WAIT: Duration = Duration::from_secs(1);
#[cfg(unix)]
const PRIVATE_DIRECTORY_MODE: u32 = 0o700;

fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(|error| error.into_inner())
}

#[derive(Debug, Deserialize, Serialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
pub(crate) struct SelfCheckReport {
    checks: Vec<Check>,
    origin: String,
    media: Media,
    elapsed_ms: f64,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    measure: Option<Vec<Measure>>,
}

#[derive(Debug, Deserialize, Serialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
struct Check {
    id: String,
    passed: bool,
    detail: String,
}

#[derive(Debug, Deserialize, Serialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
struct Media {
    forced_colors: bool,
    prefers_contrast: String,
    reduced_motion: bool,
    color_scheme: String,
}

#[derive(Debug, Deserialize, Serialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
struct Measure {
    state: String,
    seconds: f64,
    frames: u64,
    p50_ms: f64,
    p95_ms: f64,
    longest_ms: f64,
    over50_ms: u64,
    long_frames: Option<u64>,
    /// How many glows were lit as the sampling ended: none unless the pointer rested on a control,
    /// so a run measured without it shows that it never painted the glow or its pulse.
    lit_glows: u64,
}

/// An empty or invalid report cannot certify a page that never ran its checks.
pub(crate) fn exit_code(report: Option<&SelfCheckReport>) -> u8 {
    match report {
        None => CHECK_SILENT,
        Some(report)
            if !report.checks.is_empty()
                && report
                    .checks
                    .iter()
                    .all(|check| check.passed && !check.id.is_empty())
                && report.elapsed_ms.is_finite()
                && report.elapsed_ms >= 0.0 =>
        {
            CHECK_PASSED
        }
        Some(_) => CHECK_FAILED,
    }
}

#[derive(Default, Serialize)]
#[serde(rename_all = "camelCase")]
struct UnwritableProfile {
    first_build_failed: bool,
    retried_with_temporary_profile: bool,
    page_reported: bool,
    skipped: bool,
}

/// Elapsed time is supplied by the caller, so the deadline needs no sleeping test.
struct ReportClock {
    wait: Option<Duration>,
    /// When the page's window was last built, from the run's start. The page's wait counts from
    /// there; until a window is built it counts from the start, which bounds a build that never
    /// returns.
    built: Option<Duration>,
    terminal: Option<u8>,
    stopped: bool,
}

impl ReportClock {
    fn new(args: &WindowArgs) -> Self {
        Self {
            wait: if args.check_window {
                Some(CHECK_REPORT_WAIT)
            } else {
                args.measure
                    .map(|seconds| CHECK_REPORT_WAIT + Duration::from_secs(seconds.into()))
            },
            built: None,
            terminal: None,
            stopped: false,
        }
    }

    /// The time from the run's start by which the page must report.
    fn deadline(&self) -> Option<Duration> {
        self.wait
            .map(|wait| self.built.unwrap_or_default().saturating_add(wait))
    }

    fn expired(&self, elapsed: Duration) -> bool {
        !self.stopped
            && self.terminal.is_none()
            && self.deadline().is_some_and(|deadline| elapsed >= deadline)
    }

    /// A window built while the run still waits gives its page the whole wait again, so the time a
    /// refused or slow build took never counts against the page. One built after the wait ran out
    /// is too late to change it.
    fn built(&mut self, elapsed: Duration) {
        if self.deadline().is_some_and(|deadline| elapsed < deadline) {
            self.built = Some(elapsed);
        }
    }
}

/// Retained through native teardown; permissions are restored before the private tree is removed.
pub(crate) struct CheckRun {
    args: WindowArgs,
    path: PathBuf,
    folder: Mutex<Option<tempfile::TempDir>>,
    denied: Mutex<Option<crate::platform::DeniedWrites>>,
    profile: Mutex<Option<UnwritableProfile>>,
    clock: (Mutex<ReportClock>, Condvar),
    /// When the report's wait began; a built window's restart is measured from it.
    began: OnceLock<Instant>,
    worker: Mutex<Option<JoinHandle<()>>>,
}

impl CheckRun {
    pub(crate) fn new(args: &WindowArgs) -> io::Result<Self> {
        if args.check_window == args.preview.is_some() {
            return Err(io::Error::other(
                "an isolated run needs exactly one check or preview mode",
            ));
        }
        if let Some(id) = &args.preview
            && !gdl_session::check_states::page_states()
                .iter()
                .any(|state| &state.id == id)
        {
            return Err(io::Error::other(format!("unknown preview state: {id}")));
        }
        let mut builder = tempfile::Builder::new();
        builder.prefix(CHECK_FOLDER_PREFIX);
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            builder.permissions(fs::Permissions::from_mode(PRIVATE_DIRECTORY_MODE));
        }
        let folder = builder.tempdir()?;
        Ok(Self {
            args: args.clone(),
            path: folder.path().to_owned(),
            folder: Mutex::new(Some(folder)),
            denied: Mutex::new(None),
            profile: Mutex::new(args.profile_unwritable.then(UnwritableProfile::default)),
            clock: (Mutex::new(ReportClock::new(args)), Condvar::new()),
            began: OnceLock::new(),
            worker: Mutex::new(None),
        })
    }

    pub(crate) fn root(&self) -> &Path {
        &self.path
    }

    pub(crate) fn matches(&self, args: &WindowArgs) -> bool {
        self.args == *args
    }

    pub(crate) fn scripts(&self) -> Vec<String> {
        let mut scripts = Vec::new();
        if let Some(id) = &self.args.preview {
            scripts.push(format!(
                "window.__GDL_PREVIEW__ = {}; window.__GDL_MEASURE__ = {};",
                serde_json::to_string(id).expect("a state id is JSON"),
                self.args
                    .measure
                    .map_or_else(|| "undefined".into(), |seconds| seconds.to_string())
            ));
        }
        scripts.push(SELFCHECK.into());
        if self.args.check_window {
            scripts.push(PAGE_TESTS.into());
        }
        scripts
    }

    pub(crate) fn deny_profile(&self, profile: &Path) -> io::Result<()> {
        if self.args.profile_unwritable {
            if !profile.starts_with(self.root()) {
                return Err(io::Error::other(
                    "the check profile escaped its temporary folder",
                ));
            }
            let denied = crate::platform::deny_writes(profile)?;
            lock(&self.profile)
                .as_mut()
                .expect("unwritable check")
                .skipped = denied.skipped();
            *lock(&self.denied) = Some(denied);
        }
        Ok(())
    }

    /// Hears the page's window come up. The profile facts are recorded as a build begins, so a
    /// report written while it is still under way already says a retry is building; the page's
    /// whole wait starts again once the window is built.
    pub(crate) fn observe(&self, step: BuildStep) {
        match step {
            BuildStep::Building { retried } => {
                if let Some(profile) = lock(&self.profile).as_mut() {
                    profile.first_build_failed = retried;
                    profile.retried_with_temporary_profile = retried;
                }
            }
            BuildStep::Built => self.built_after(self.began.get().map(Instant::elapsed)),
        }
    }

    /// The time since the wait began is supplied, so the restart needs no sleeping test.
    fn built_after(&self, elapsed: Option<Duration>) {
        if let Some(elapsed) = elapsed {
            lock(&self.clock.0).built(elapsed);
            self.clock.1.notify_all();
        }
    }

    pub(crate) fn start<R: Runtime>(self: &Arc<Self>, app: &AppHandle<R>) -> io::Result<()> {
        if lock(&self.clock.0).wait.is_none() {
            return Ok(());
        }
        let began = *self.began.get_or_init(Instant::now);
        let run = self.clone();
        let app = app.clone();
        let worker = thread::Builder::new()
            .name("window-check".into())
            .spawn(move || {
                loop {
                    if run.timeout(
                        began.elapsed(),
                        |report| run.complete(report),
                        |code| end_run(&app, code),
                    ) {
                        return;
                    }
                    let clock = lock(&run.clock.0);
                    if clock.stopped || clock.terminal.is_some() {
                        return;
                    }
                    // A window built meanwhile moves the deadline and wakes this wait.
                    let Some(deadline) = clock.deadline() else {
                        return;
                    };
                    drop(
                        run.clock
                            .1
                            .wait_timeout(clock, deadline.saturating_sub(began.elapsed()))
                            .unwrap_or_else(|error| error.into_inner()),
                    );
                }
            })?;
        *lock(&self.worker) = Some(worker);
        Ok(())
    }

    /// Report and exit actions share the worker's deadline without requiring a native loop.
    fn timeout(
        &self,
        elapsed: Duration,
        report: impl FnOnce(Option<SelfCheckReport>) -> Result<u8, LauncherError>,
        exit: impl FnOnce(u8),
    ) -> bool {
        if !lock(&self.clock.0).expired(elapsed) {
            return false;
        }
        // Completion checks the clock again, so a report or teardown can win this race.
        if let Ok(code) = report(None) {
            exit(code);
        }
        true
    }

    fn accepts_report(&self, mode: RunMode) -> bool {
        mode == RunMode::from_args(&self.args)
            && (mode == RunMode::Check || mode == RunMode::Preview && self.args.measure.is_some())
    }

    fn complete(&self, report: Option<SelfCheckReport>) -> Result<u8, LauncherError> {
        self.complete_to(
            report,
            tauri::webview_version().ok(),
            &mut io::stdout().lock(),
            &mut io::stderr().lock(),
        )
    }

    /// The output streams are supplied so failures can be checked without a native runtime.
    fn complete_to(
        &self,
        report: Option<SelfCheckReport>,
        web_engine: Option<String>,
        output: &mut impl Write,
        errors: &mut impl Write,
    ) -> Result<u8, LauncherError> {
        let mut clock = lock(&self.clock.0);
        if clock.stopped || clock.terminal.is_some() {
            return Err(not_checking());
        }
        let mut code = exit_code(report.as_ref());
        if let (Some(report), Some(seconds)) = (&report, self.args.measure) {
            let valid = report.measure.as_ref().is_some_and(|measures| {
                measures.len() == 1
                    && measures.iter().all(|measure| {
                        Some(&measure.state) == self.args.preview.as_ref()
                            && measure.seconds == f64::from(seconds)
                            && measure.frames > 0
                            && [measure.p50_ms, measure.p95_ms, measure.longest_ms]
                                .iter()
                                .all(|value| value.is_finite() && *value >= 0.0)
                    })
            });
            if !valid {
                code = CHECK_FAILED;
            }
        }
        let mut profile = lock(&self.profile);
        if let Some(profile) = profile.as_mut() {
            profile.page_reported = report.is_some();
        }
        let mut result =
            serde_json::json!({ "report": report, "webEngine": web_engine, "exitCode": code });
        if let Some(profile) = profile.as_ref() {
            result["unwritableProfile"] =
                serde_json::to_value(profile).expect("profile facts are JSON");
        }
        if let Some(path) = &self.args.diagnostic_log
            && let Err(error) = append_diagnostic(
                path,
                &serde_json::to_string(&result).expect("a check report is JSON"),
            )
        {
            let _ = writeln!(errors, "Writing the window check report failed: {error}");
            code = CHECK_FAILED;
            result["exitCode"] = code.into();
        }
        let line = serde_json::to_string(&result).expect("a check report is JSON");
        // A GUI start may have no stdout. The diagnostic remains useful without a console.
        let _ = writeln!(output, "{line}").and_then(|()| output.flush());
        let _ = errors.flush();
        clock.terminal = Some(code);
        self.clock.1.notify_all();
        Ok(code)
    }

    /// Closing the native loop cannot certify a timed run that never supplied its report.
    pub(crate) fn final_code(&self, native: u8) -> u8 {
        let clock = lock(&self.clock.0);
        if clock.wait.is_some() {
            clock.terminal.unwrap_or(CHECK_SILENT)
        } else {
            native
        }
    }

    pub(crate) fn finish(&self) -> io::Result<()> {
        lock(&self.clock.0).stopped = true;
        self.clock.1.notify_all();
        if let Some(worker) = lock(&self.worker).take()
            && worker.thread().id() != thread::current().id()
        {
            let _ = worker.join();
        }
        if let Some(mut denied) = lock(&self.denied).take() {
            denied.allow_writes()?;
        }
        if let Some(folder) = lock(&self.folder).take() {
            crate::window::remove_web_view_folder(&folder.keep())?;
        }
        Ok(())
    }
}

/// Ends an isolated run with its window destroyed first: the web view lives as long as its window,
/// which the event loop's end alone leaves standing, and its processes hold the temporary profile
/// until it is gone.
fn end_run<R: Runtime>(app: &AppHandle<R>, code: u8) {
    if let Some(window) = app.get_webview_window(crate::window::WINDOW_LABEL) {
        // A window that cannot be destroyed ends with the process; its folder is then logged as
        // left behind.
        let _ = window.destroy();
    }
    app.exit(code.into());
}

impl Drop for CheckRun {
    fn drop(&mut self) {
        let _ = self.finish();
    }
}

/// Appending the complete report keeps every check, while retaining diagnostic path guards.
fn append_diagnostic(path: &Path, line: &str) -> io::Result<()> {
    append_diagnostic_with(path, line, || Ok(()), || Ok(()))
}

fn diagnostic_path(path: &Path) -> io::Result<()> {
    if !path.is_absolute() {
        return Err(io::ErrorKind::InvalidInput.into());
    }
    gdl_install::check_links(path).map_err(io::Error::other)
}

/// The hooks let tests replace a checked name at either boundary of the file open.
fn append_diagnostic_with(
    path: &Path,
    line: &str,
    before_open: impl FnOnce() -> io::Result<()>,
    before_write: impl FnOnce() -> io::Result<()>,
) -> io::Result<()> {
    diagnostic_path(path)?;
    let create = match fs::symlink_metadata(path) {
        Ok(metadata) if metadata.is_file() && !metadata.is_symlink() => false,
        Err(error) if error.kind() == io::ErrorKind::NotFound => true,
        _ => return Err(io::ErrorKind::InvalidInput.into()),
    };
    before_open()?;
    diagnostic_path(path)?;
    let mut file = crate::platform::open_diagnostic(path, create)?;
    before_write()?;
    diagnostic_path(path)?;
    let metadata = fs::symlink_metadata(path)?;
    if !metadata.is_file() || metadata.is_symlink() || !file.metadata()?.is_file() {
        return Err(io::ErrorKind::PermissionDenied.into());
    }
    file.write_all(line.as_bytes())?;
    file.write_all(b"\n")?;
    file.flush()
}

fn not_checking() -> LauncherError {
    LauncherError::session(&SessionError::NotChecking)
}

fn layout(mode: RunMode, width: f64, height: f64, zoom: f64) -> Result<(), LauncherError> {
    if mode != RunMode::Check {
        return Err(not_checking());
    }
    if !width.is_finite()
        || !height.is_finite()
        || !zoom.is_finite()
        || !(MIN_SIZE.width..=MAX_CHECK_SIZE.width).contains(&width)
        || !(MIN_SIZE.height..=MAX_CHECK_SIZE.height).contains(&height)
        || !(MIN_CHECK_ZOOM..=MAX_CHECK_ZOOM).contains(&zoom)
    {
        return Err(LauncherError::io(&io::Error::other(
            "the check layout is outside its bounds",
        )));
    }
    Ok(())
}

/// Native setters apply immediately on their own thread; their reply must follow both setters.
fn apply_layout_on_main_thread(
    wait: Duration,
    dispatch: impl FnOnce(Box<dyn FnOnce() + Send>) -> Result<(), LauncherError>,
    apply: impl FnOnce() -> Result<(), LauncherError> + Send + 'static,
) -> Result<(), LauncherError> {
    let (sent, received) = std::sync::mpsc::sync_channel(1);
    dispatch(Box::new(move || {
        // Return a panic to the worker's existing reporting boundary instead of unwinding the
        // native event loop and leaving the page's invocation unanswered.
        let result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(apply));
        let _ = sent.send(result);
    }))?;
    match received.recv_timeout(wait) {
        Ok(Ok(result)) => result,
        Ok(Err(panic)) => std::panic::resume_unwind(panic),
        Err(error) => Err(LauncherError::io(&io::Error::other(format!(
            "the check layout was not applied: {error}"
        )))),
    }
}

#[tauri::command]
pub(crate) async fn selfcheck_layout<R: Runtime>(
    window: WebviewWindow<R>,
    s: State<'_, Services>,
    width: f64,
    height: f64,
    zoom: f64,
) -> Result<(), LauncherError> {
    layout(s.mode, width, height, zoom)?;
    crate::commands::off_thread(&s.session, move |_| {
        let target = window.clone();
        apply_layout_on_main_thread(
            LAYOUT_APPLY_WAIT,
            |apply| {
                window
                    .run_on_main_thread(apply)
                    .map_err(|error| LauncherError::io(&io::Error::other(error)))
            },
            move || {
                target
                    .set_size(LogicalSize::new(width, height))
                    .map_err(|error| LauncherError::io(&io::Error::other(error)))?;
                target
                    .set_zoom(zoom)
                    .map_err(|error| LauncherError::io(&io::Error::other(error)))
            },
        )
    })
    .await?
}

#[tauri::command]
pub(crate) async fn selfcheck_report<R: Runtime>(
    app: AppHandle<R>,
    s: State<'_, Services>,
    report: SelfCheckReport,
) -> Result<(), LauncherError> {
    let run = app
        .try_state::<Arc<CheckRun>>()
        .ok_or_else(not_checking)?
        .inner()
        .clone();
    if !run.accepts_report(s.mode) {
        return Err(not_checking());
    }
    crate::commands::off_thread(&s.session, move |_| {
        let code = run.complete(Some(report))?;
        end_run(&app, code);
        Ok(())
    })
    .await?
}

#[cfg(test)]
mod tests {
    use super::*;

    #[derive(Default)]
    struct Captured {
        bytes: Vec<u8>,
        flushes: usize,
    }

    impl Write for Captured {
        fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
            self.bytes.write(bytes)
        }

        fn flush(&mut self) -> io::Result<()> {
            self.flushes += 1;
            Ok(())
        }
    }

    fn report() -> SelfCheckReport {
        let golden: serde_json::Value = serde_json::from_str(include_str!(
            "../../crates/gdl-session/tests/data/ipc-shapes.json"
        ))
        .unwrap();
        let report = &golden["arguments"]
            .as_array()
            .unwrap()
            .iter()
            .find(|call| call["command"] == "selfcheck_report")
            .unwrap()["args"]["report"];
        serde_json::from_value(report.clone()).unwrap()
    }

    #[test]
    fn every_check_passed_exits_zero_and_one_failed_two() {
        let mut report = report();
        assert_eq!(exit_code(Some(&report)), CHECK_PASSED);
        report.checks[0].passed = false;
        assert_eq!(exit_code(Some(&report)), CHECK_FAILED);
        report.checks.clear();
        assert_eq!(exit_code(Some(&report)), CHECK_FAILED);
    }

    #[test]
    fn completion_writes_the_full_report_once_and_flushes_its_exit_code() {
        for expected in [CHECK_PASSED, CHECK_FAILED, CHECK_SILENT] {
            let root = tempfile::tempdir().unwrap();
            let path = root.path().join("diagnostic.log");
            fs::write(&path, b"earlier diagnostic\n").unwrap();
            let run = CheckRun::new(&WindowArgs {
                check_window: true,
                diagnostic_log: Some(path.clone()),
                ..Default::default()
            })
            .unwrap();
            let mut page = report();
            page.checks[0].detail = "synthetic detail ".repeat(512);
            page.checks[0].passed = expected != CHECK_FAILED;
            let report = (expected != CHECK_SILENT).then_some(page);
            let mut output = Captured::default();
            let mut errors = Captured::default();
            assert_eq!(
                run.complete_to(
                    report,
                    Some("synthetic-engine".into()),
                    &mut output,
                    &mut errors
                )
                .unwrap(),
                expected
            );
            let printed: serde_json::Value = serde_json::from_slice(&output.bytes).unwrap();
            assert_eq!(printed["exitCode"], expected);
            assert_eq!(printed["webEngine"], "synthetic-engine");
            assert_eq!(output.flushes, 1);
            assert!(errors.bytes.is_empty());
            if expected != CHECK_SILENT {
                assert_eq!(
                    printed["report"]["checks"][0]["detail"],
                    "synthetic detail ".repeat(512)
                );
            } else {
                assert!(printed["report"].is_null());
            }
            let written = fs::read(&path).unwrap();
            assert_eq!(
                written,
                [b"earlier diagnostic\n".as_slice(), output.bytes.as_slice()].concat()
            );
            let length = output.bytes.len();
            assert_eq!(
                run.complete_to(None, None, &mut output, &mut errors)
                    .unwrap_err()
                    .rule,
                "notChecking"
            );
            assert_eq!(output.bytes.len(), length);
            assert_eq!(fs::read(&path).unwrap(), written);
        }
    }

    #[test]
    fn a_refused_diagnostic_reports_the_failed_exit_on_stdout() {
        let root = tempfile::tempdir().unwrap();
        let path = root.path().join("missing").join("diagnostic.log");
        let run = CheckRun::new(&WindowArgs {
            check_window: true,
            diagnostic_log: Some(path.clone()),
            ..Default::default()
        })
        .unwrap();
        let mut output = Captured::default();
        let mut errors = Captured::default();
        let code = run
            .complete_to(Some(report()), None, &mut output, &mut errors)
            .unwrap();
        assert_eq!(code, CHECK_FAILED);
        let printed: serde_json::Value = serde_json::from_slice(&output.bytes).unwrap();
        assert_eq!(printed["exitCode"], code);
        assert!(
            String::from_utf8(errors.bytes)
                .unwrap()
                .contains("Writing the window check report failed")
        );
        assert_eq!(output.flushes, 1);
        assert_eq!(errors.flushes, 1);
        assert!(!path.exists());
    }

    #[test]
    fn unwritable_profile_facts_survive_the_report_and_permissions_are_restored_for_cleanup() {
        for retried in [false, true] {
            let run = CheckRun::new(&WindowArgs {
                check_window: true,
                profile_unwritable: true,
                ..Default::default()
            })
            .unwrap();
            let profile = run.root().join("version-profile");
            fs::create_dir(&profile).unwrap();
            run.deny_profile(&profile).unwrap();
            let skipped = lock(&run.profile).as_ref().unwrap().skipped;
            if !skipped {
                assert_eq!(
                    fs::write(profile.join("blocked"), b"no")
                        .unwrap_err()
                        .kind(),
                    io::ErrorKind::PermissionDenied
                );
            }
            run.observe(BuildStep::Building { retried });
            run.observe(BuildStep::Built);
            let mut output = Captured::default();
            let mut errors = Captured::default();
            assert_eq!(
                run.complete_to(Some(report()), None, &mut output, &mut errors)
                    .unwrap(),
                CHECK_PASSED
            );
            let result: serde_json::Value = serde_json::from_slice(&output.bytes).unwrap();
            assert_eq!(
                result["unwritableProfile"],
                serde_json::json!({
                    "firstBuildFailed": retried,
                    "retriedWithTemporaryProfile": retried,
                    "pageReported": true,
                    "skipped": skipped,
                })
            );
            run.finish().unwrap();
            assert!(!run.root().exists());
        }
    }

    #[test]
    fn a_report_written_while_a_build_is_under_way_names_the_build() {
        // The wait from the start runs out while the version profile's build hangs, or while the
        // temporary profile's retry is still building after a slow refusal.
        for retried in [false, true] {
            let run = CheckRun::new(&WindowArgs {
                check_window: true,
                profile_unwritable: true,
                ..Default::default()
            })
            .unwrap();
            run.observe(BuildStep::Building { retried: false });
            if retried {
                run.observe(BuildStep::Building { retried: true });
            }
            let mut output = Captured::default();
            let mut exits = Vec::new();
            assert!(run.timeout(
                CHECK_REPORT_WAIT,
                |report| run.complete_to(report, None, &mut output, &mut Vec::new()),
                |code| exits.push(code),
            ));
            assert_eq!(exits, [CHECK_SILENT]);
            let result: serde_json::Value = serde_json::from_slice(&output.bytes).unwrap();
            assert_eq!(
                result["unwritableProfile"],
                serde_json::json!({
                    "firstBuildFailed": retried,
                    "retriedWithTemporaryProfile": retried,
                    "pageReported": false,
                    "skipped": false,
                })
            );
            // The window built after the report changes neither the report nor its exit.
            run.observe(BuildStep::Built);
            assert_eq!(timed_out(&run, Duration::MAX), None);
            assert_eq!(run.final_code(CHECK_PASSED), CHECK_SILENT);
            run.finish().unwrap();
        }
    }

    #[test]
    fn diagnostic_ancestors_are_rechecked_without_changing_their_targets() {
        let root = tempfile::tempdir().unwrap();
        let outside = root.path().join("outside");
        fs::create_dir(&outside).unwrap();
        let sentinel = outside.join("diagnostic.log");
        fs::write(&sentinel, b"kept\n").unwrap();
        let alias = root.path().join("alias");
        gdl_fixtures::link_folder(&alias, &outside).unwrap();
        assert!(append_diagnostic(&alias.join("diagnostic.log"), "refused").is_err());
        assert!(append_diagnostic(&alias.join("new.log"), "refused").is_err());
        assert_eq!(fs::read(&sentinel).unwrap(), b"kept\n");
        assert!(!outside.join("new.log").exists());

        let before_open = root.path().join("before-open");
        fs::create_dir(&before_open).unwrap();
        let before_path = before_open.join("diagnostic.log");
        fs::write(&before_path, b"before open\n").unwrap();
        let before_saved = root.path().join("before-saved");
        assert!(
            append_diagnostic_with(
                &before_path,
                "refused",
                || {
                    fs::rename(&before_open, &before_saved)?;
                    gdl_fixtures::link_folder(&before_open, &outside)
                },
                || Ok(())
            )
            .is_err()
        );
        assert!(fs::symlink_metadata(&before_open).unwrap().is_symlink());
        assert_eq!(
            fs::read(before_saved.join("diagnostic.log")).unwrap(),
            b"before open\n"
        );
        assert_eq!(fs::read(&sentinel).unwrap(), b"kept\n");

        let checked = root.path().join("checked");
        fs::create_dir(&checked).unwrap();
        let path = checked.join("diagnostic.log");
        fs::write(&path, b"original\n").unwrap();
        let saved = root.path().join("saved");
        let mut renamed = false;
        let mut rename_refusal = None;
        assert!(
            append_diagnostic_with(
                &path,
                "refused",
                || Ok(()),
                || {
                    if let Err(error) = fs::rename(&checked, &saved) {
                        rename_refusal =
                            Some((error.kind(), error.raw_os_error(), error.to_string()));
                        return Err(error);
                    }
                    renamed = true;
                    gdl_fixtures::link_folder(&checked, &outside)
                }
            )
            .is_err()
        );
        assert_eq!(fs::read(&sentinel).unwrap(), b"kept\n");
        if renamed {
            assert!(fs::symlink_metadata(&checked).unwrap().is_symlink());
            assert_eq!(
                fs::read(saved.join("diagnostic.log")).unwrap(),
                b"original\n"
            );
            assert!(rename_refusal.is_none());
        } else {
            let refusal =
                rename_refusal.expect("the ancestor was either renamed or refused by the OS");
            #[cfg(windows)]
            {
                // Windows can keep the ancestor in place while its child handle is open.
                assert!(
                    matches!(refusal.1, Some(5 | 32)),
                    "unexpected rename refusal: {refusal:?}"
                );
                assert_eq!(fs::read(&path).unwrap(), b"original\n");
                assert!(!saved.exists());
            }
            #[cfg(not(windows))]
            panic!("the open ancestor must be replaceable on this system: {refusal:?}");
        }
    }

    #[test]
    fn diagnostic_file_links_and_names_taken_before_creation_are_refused() {
        let root = tempfile::tempdir().unwrap();
        let absent = root.path().join("absent.log");
        assert!(
            append_diagnostic_with(
                &absent,
                "refused",
                || fs::write(&absent, b"taken\n"),
                || Ok(())
            )
            .is_err()
        );
        assert_eq!(fs::read(&absent).unwrap(), b"taken\n");
        assert!(append_diagnostic(Path::new("relative.log"), "refused").is_err());
        let sentinel = root.path().join("sentinel.log");
        fs::write(&sentinel, b"kept\n").unwrap();
        let link = root.path().join("linked.log");
        if !gdl_fixtures::symlink_file_where_allowed(&link, &sentinel) {
            return;
        }
        assert!(append_diagnostic(&link, "refused").is_err());
        assert!(crate::platform::open_diagnostic(&link, false).is_err());
        assert_eq!(fs::read(&sentinel).unwrap(), b"kept\n");
    }

    #[test]
    fn a_timer_thread_can_finish_without_joining_itself() {
        let run = Arc::new(
            CheckRun::new(&WindowArgs {
                check_window: true,
                ..Default::default()
            })
            .unwrap(),
        );
        let (start, ready) = std::sync::mpsc::channel();
        let (finished, done) = std::sync::mpsc::channel();
        let owned = run.clone();
        *lock(&run.worker) = Some(thread::spawn(move || {
            ready.recv().unwrap();
            owned.finish().unwrap();
            finished.send(()).unwrap();
        }));
        start.send(()).unwrap();
        done.recv_timeout(Duration::from_secs(5)).unwrap();
        assert!(!run.root().exists());
    }

    #[test]
    fn closing_a_timed_run_without_a_report_never_returns_success() {
        for args in [
            WindowArgs {
                check_window: true,
                ..Default::default()
            },
            WindowArgs {
                preview: Some("w1".into()),
                measure: Some(1),
                ..Default::default()
            },
        ] {
            let run = CheckRun::new(&args).unwrap();
            assert_eq!(run.final_code(0), CHECK_SILENT);
            run.finish().unwrap();
            assert_eq!(run.final_code(0), CHECK_SILENT);
        }
    }

    #[test]
    fn a_completed_check_keeps_its_recorded_result_after_native_teardown() {
        for expected in [CHECK_PASSED, CHECK_FAILED] {
            let run = CheckRun::new(&WindowArgs {
                check_window: true,
                ..Default::default()
            })
            .unwrap();
            let mut page = report();
            page.checks[0].passed = expected == CHECK_PASSED;
            let mut output = Captured::default();
            let mut errors = Captured::default();
            assert_eq!(
                run.complete_to(Some(page), None, &mut output, &mut errors)
                    .unwrap(),
                expected
            );
            for native in [0, 1, 2] {
                assert_eq!(run.final_code(native), expected);
            }
            run.finish().unwrap();
            assert_eq!(run.final_code(0), expected);
        }
    }

    #[test]
    fn an_unmeasured_preview_keeps_the_native_exit_code() {
        let run = CheckRun::new(&WindowArgs {
            preview: Some("w1".into()),
            ..Default::default()
        })
        .unwrap();
        for native in [0, 1, 2] {
            assert_eq!(run.final_code(native), native);
        }
        run.finish().unwrap();
        assert_eq!(run.final_code(0), 0);
    }

    #[test]
    fn no_report_within_the_wait_exits_one() {
        let run = CheckRun::new(&WindowArgs {
            check_window: true,
            ..Default::default()
        })
        .unwrap();
        let mut output = Captured::default();
        let mut errors = Captured::default();
        let mut reports = 0;
        let mut exits = Vec::new();
        for (elapsed, expired) in [
            (Duration::ZERO, false),
            (CHECK_REPORT_WAIT - Duration::from_nanos(1), false),
            (CHECK_REPORT_WAIT, true),
            (CHECK_REPORT_WAIT + Duration::from_nanos(1), false),
            (Duration::MAX, false),
        ] {
            assert_eq!(
                run.timeout(
                    elapsed,
                    |report| {
                        assert!(report.is_none());
                        reports += 1;
                        run.complete_to(report, None, &mut output, &mut errors)
                    },
                    |code| exits.push(code),
                ),
                expired,
            );
            let completed = usize::from(elapsed >= CHECK_REPORT_WAIT);
            assert_eq!(reports, completed);
            assert_eq!(exits.len(), completed);
            assert_eq!(output.flushes, completed);
        }
        assert_eq!(exits, [CHECK_SILENT]);
        let printed: serde_json::Value = serde_json::from_slice(&output.bytes).unwrap();
        assert!(printed["report"].is_null());
        assert_eq!(printed["exitCode"], CHECK_SILENT);
        assert!(errors.bytes.is_empty());
        assert_eq!(run.final_code(0), CHECK_SILENT);
    }

    #[test]
    fn a_report_or_teardown_prevents_the_timeout_actions() {
        for completed in [false, true] {
            let run = CheckRun::new(&WindowArgs {
                check_window: true,
                ..Default::default()
            })
            .unwrap();
            if completed {
                run.complete_to(Some(report()), None, &mut Vec::new(), &mut Vec::new())
                    .unwrap();
            } else {
                run.finish().unwrap();
            }
            for elapsed in [CHECK_REPORT_WAIT, Duration::MAX] {
                assert!(!run.timeout(
                    elapsed,
                    |_| panic!("a finished check cannot report a timeout"),
                    |_| panic!("a finished check cannot request another exit"),
                ));
            }
        }
    }

    #[test]
    fn a_report_or_teardown_racing_the_timeout_keeps_its_result() {
        for completed in [false, true] {
            let run = CheckRun::new(&WindowArgs {
                check_window: true,
                ..Default::default()
            })
            .unwrap();
            let mut output = Vec::new();
            let mut errors = Vec::new();
            assert!(run.timeout(
                CHECK_REPORT_WAIT,
                |timeout| {
                    if completed {
                        run.complete_to(Some(report()), None, &mut output, &mut errors)
                            .unwrap();
                    } else {
                        run.finish().unwrap();
                    }
                    run.complete_to(timeout, None, &mut output, &mut errors)
                },
                |_| panic!("a refused timeout cannot request an exit"),
            ));
            if completed {
                let printed: serde_json::Value = serde_json::from_slice(&output).unwrap();
                assert!(!printed["report"].is_null());
                assert_eq!(printed["exitCode"], CHECK_PASSED);
                assert_eq!(run.final_code(CHECK_SILENT), CHECK_PASSED);
            } else {
                assert!(output.is_empty());
            }
            assert!(errors.is_empty());
        }
    }

    #[test]
    fn only_a_measured_preview_has_a_report_deadline() {
        let preview = WindowArgs {
            preview: Some("w1".into()),
            ..Default::default()
        };
        let run = CheckRun::new(&preview).unwrap();
        assert!(!run.timeout(
            Duration::MAX,
            |_| panic!("an unmeasured preview cannot time out"),
            |_| panic!("an unmeasured preview cannot request an exit"),
        ));
        let measured = WindowArgs {
            measure: Some(120),
            ..preview
        };
        let run = CheckRun::new(&measured).unwrap();
        let deadline = CHECK_REPORT_WAIT + Duration::from_secs(120);
        assert!(!run.timeout(
            deadline - Duration::from_nanos(1),
            |_| panic!("a measured preview still has time to report"),
            |_| panic!("a measured preview still has time to report"),
        ));
        let mut exits = Vec::new();
        assert!(run.timeout(
            deadline,
            |report| run.complete_to(report, None, &mut Vec::new(), &mut Vec::new()),
            |code| exits.push(code),
        ));
        assert_eq!(exits, [CHECK_SILENT]);
    }

    fn timed_runs() -> [(WindowArgs, Duration); 2] {
        [
            (
                WindowArgs {
                    check_window: true,
                    ..Default::default()
                },
                CHECK_REPORT_WAIT,
            ),
            (
                WindowArgs {
                    preview: Some("w1".into()),
                    measure: Some(120),
                    ..Default::default()
                },
                CHECK_REPORT_WAIT + Duration::from_secs(120),
            ),
        ]
    }

    /// Whether the run's timeout fires at `elapsed`, and with which exit code.
    fn timed_out(run: &CheckRun, elapsed: Duration) -> Option<u8> {
        let mut exits = Vec::new();
        let fired = run.timeout(
            elapsed,
            |report| run.complete_to(report, None, &mut Vec::new(), &mut Vec::new()),
            |code| exits.push(code),
        );
        assert_eq!(usize::from(fired), exits.len());
        exits.pop()
    }

    #[test]
    fn the_wait_restarts_when_the_pages_window_is_built() {
        // The version profile's window built at once, or refused after 65 s and its temporary
        // profile's retry built two seconds later, as on a slow web engine.
        for built in [Duration::from_secs(2), Duration::from_secs(67)] {
            for (args, wait) in timed_runs() {
                let run = CheckRun::new(&args).unwrap();
                run.built_after(Some(built));
                // The time the build took is not the page's.
                assert_eq!(timed_out(&run, wait), None);
                assert_eq!(
                    timed_out(&run, built + wait - Duration::from_nanos(1)),
                    None
                );
                assert_eq!(timed_out(&run, built + wait), Some(CHECK_SILENT));
                assert_eq!(timed_out(&run, Duration::MAX), None);
            }
        }
    }

    #[test]
    fn each_built_window_restarts_the_wait_from_its_own_build() {
        for (args, wait) in timed_runs() {
            let run = CheckRun::new(&args).unwrap();
            let first = Duration::from_secs(2);
            let retry = Duration::from_secs(67);
            run.built_after(Some(first));
            run.built_after(Some(retry));
            assert_eq!(timed_out(&run, first + wait), None);
            assert_eq!(
                timed_out(&run, retry + wait - Duration::from_nanos(1)),
                None
            );
            assert_eq!(timed_out(&run, retry + wait), Some(CHECK_SILENT));
        }
    }

    #[test]
    fn a_window_never_built_or_built_too_late_ends_at_the_original_wait() {
        for (args, wait) in timed_runs() {
            // No window: a build that never returns is still bounded by the wait from the start.
            let run = CheckRun::new(&args).unwrap();
            assert_eq!(timed_out(&run, wait - Duration::from_nanos(1)), None);
            assert_eq!(timed_out(&run, wait), Some(CHECK_SILENT));
            // A window built once the wait ran out cannot give the page another.
            for late in [wait, wait + Duration::from_secs(1)] {
                let run = CheckRun::new(&args).unwrap();
                run.built_after(Some(late));
                assert_eq!(timed_out(&run, late), Some(CHECK_SILENT));
            }
            // A run whose wait never began has nothing to restart.
            let run = CheckRun::new(&args).unwrap();
            run.observe(BuildStep::Built);
            assert_eq!(timed_out(&run, wait), Some(CHECK_SILENT));
        }
    }

    #[test]
    fn a_started_run_measures_its_windows_build_from_its_start() {
        let app = tauri::test::mock_app();
        for (args, wait) in timed_runs() {
            // Starting the run starts the wait a built window's restart is measured from.
            let run = Arc::new(CheckRun::new(&args).unwrap());
            run.start(app.handle()).unwrap();
            assert!(run.began.get().is_some());
            run.observe(BuildStep::Built);
            assert!(lock(&run.clock.0).built.is_some());
            run.finish().unwrap();
            // A window built 67 s into the run gives the page its whole wait from then.
            let run = CheckRun::new(&args).unwrap();
            let slow = Duration::from_secs(67);
            run.began
                .set(
                    Instant::now()
                        .checked_sub(slow)
                        .expect("the monotonic clock has run past a slow build"),
                )
                .unwrap();
            run.observe(BuildStep::Built);
            let deadline = lock(&run.clock.0).deadline().unwrap();
            assert!(deadline >= slow + wait);
            assert_eq!(timed_out(&run, slow + wait - Duration::from_secs(1)), None);
        }
    }

    #[test]
    fn a_built_window_never_revives_a_finished_run_or_gives_a_preview_a_deadline() {
        for completed in [false, true] {
            let run = CheckRun::new(&WindowArgs {
                check_window: true,
                ..Default::default()
            })
            .unwrap();
            if completed {
                run.complete_to(Some(report()), None, &mut Vec::new(), &mut Vec::new())
                    .unwrap();
            } else {
                run.finish().unwrap();
            }
            run.built_after(Some(Duration::from_secs(1)));
            assert_eq!(timed_out(&run, Duration::MAX), None);
        }
        let preview = CheckRun::new(&WindowArgs {
            preview: Some("w1".into()),
            ..Default::default()
        })
        .unwrap();
        preview.built_after(Some(Duration::from_secs(1)));
        assert_eq!(timed_out(&preview, Duration::MAX), None);
        assert_eq!(lock(&preview.clock.0).deadline(), None);
    }

    #[test]
    fn a_report_with_unknown_keys_is_refused() {
        let original = serde_json::to_value(report()).unwrap();
        for pointer in ["", "/media", "/checks/0"] {
            let mut value = original.clone();
            value.pointer_mut(pointer).unwrap()["unknown"] = true.into();
            assert!(serde_json::from_value::<SelfCheckReport>(value).is_err());
        }
    }

    #[test]
    fn layout_reply_waits_until_the_native_callback_has_applied_both_changes() {
        let (posted, callbacks) = std::sync::mpsc::sync_channel::<Box<dyn FnOnce() + Send>>(1);
        let (completed, replies) = std::sync::mpsc::sync_channel(1);
        let order = Arc::new(Mutex::new(Vec::new()));
        let changes = order.clone();
        thread::scope(|scope| {
            scope.spawn(move || {
                let result = apply_layout_on_main_thread(
                    LAYOUT_APPLY_WAIT,
                    |callback| {
                        posted.send(callback).unwrap();
                        Ok(())
                    },
                    move || {
                        lock(&changes).extend(["size", "zoom"]);
                        Ok(())
                    },
                );
                completed.send(result).unwrap();
            });
            let callback = callbacks.recv_timeout(LAYOUT_APPLY_WAIT).unwrap();
            assert!(matches!(
                replies.try_recv(),
                Err(std::sync::mpsc::TryRecvError::Empty)
            ));
            assert!(lock(&order).is_empty());
            callback();
            replies.recv_timeout(LAYOUT_APPLY_WAIT).unwrap().unwrap();
        });
        assert_eq!(*lock(&order), ["size", "zoom"]);
    }

    #[test]
    fn a_missing_native_layout_acknowledgement_is_a_bounded_io_refusal() {
        let mut pending = None;
        let timed_out = apply_layout_on_main_thread(
            Duration::ZERO,
            |callback| {
                pending = Some(callback);
                Ok(())
            },
            || Ok(()),
        )
        .unwrap_err();
        assert_eq!((timed_out.code, timed_out.rule), ("io.failed", "io"));
        assert!(timed_out.detail.contains("timed out"));
        drop(pending);
        let disconnected = apply_layout_on_main_thread(
            LAYOUT_APPLY_WAIT,
            |callback| {
                drop(callback);
                Ok(())
            },
            || Ok(()),
        )
        .unwrap_err();
        assert_eq!((disconnected.code, disconnected.rule), ("io.failed", "io"));
        let refused = apply_layout_on_main_thread(
            LAYOUT_APPLY_WAIT,
            |_| {
                Err(LauncherError::io(&io::Error::other(
                    "synthetic dispatcher refusal",
                )))
            },
            || panic!("a refused dispatch cannot apply the layout"),
        )
        .unwrap_err();
        assert!(refused.detail.contains("synthetic dispatcher refusal"));
    }

    #[test]
    fn native_layout_failures_return_through_the_worker_boundary() {
        let refused = apply_layout_on_main_thread(
            LAYOUT_APPLY_WAIT,
            |callback| {
                callback();
                Ok(())
            },
            || {
                Err(LauncherError::io(&io::Error::other(
                    "synthetic setter refusal",
                )))
            },
        )
        .unwrap_err();
        assert!(refused.detail.contains("synthetic setter refusal"));
        let panic = std::panic::catch_unwind(|| {
            apply_layout_on_main_thread(
                LAYOUT_APPLY_WAIT,
                |callback| {
                    callback();
                    Ok(())
                },
                || panic!("synthetic setter panic"),
            )
        });
        assert!(panic.is_err());
    }

    #[test]
    fn layout_is_bounded_and_check_only() {
        for mode in [RunMode::Window, RunMode::Preview] {
            assert_eq!(
                layout(mode, 1080.0, 700.0, 1.0).unwrap_err().rule,
                "notChecking"
            );
        }
        for values in [
            (MIN_SIZE.width, MIN_SIZE.height, 1.0),
            (1920.0, 1200.0, 3.0),
            (MIN_SIZE.width, MIN_SIZE.height, 2.25),
        ] {
            assert!(layout(RunMode::Check, values.0, values.1, values.2).is_ok());
        }
        for values in [
            (MIN_SIZE.width - 1.0, MIN_SIZE.height, 1.0),
            (MIN_SIZE.width, MIN_SIZE.height - 1.0, 1.0),
            (1921.0, 700.0, 1.0),
            (1080.0, 1201.0, 1.0),
            (1080.0, 700.0, 0.0),
            (1080.0, 700.0, 3.1),
            (f64::NAN, 700.0, 1.0),
            (1080.0, f64::INFINITY, 1.0),
        ] {
            assert!(layout(RunMode::Check, values.0, values.1, values.2).is_err());
        }
    }

    /// The mock runtime cannot exit, so the order of an isolated run's ending is checked at its
    /// source.
    #[test]
    fn every_exit_of_an_isolated_run_destroys_its_window_first() {
        let source: String = include_str!("check.rs")
            .split_once("\nmod tests {")
            .unwrap()
            .0
            .split_whitespace()
            .collect();
        assert_eq!(source.matches(".exit(").count(), 1);
        assert_eq!(source.matches("end_run(&app,code)").count(), 2);
        let ending = source
            .split("fnend_run<R:Runtime>")
            .nth(1)
            .unwrap()
            .split("implDropforCheckRun")
            .next()
            .unwrap();
        let destroyed = ending.find("window.destroy()").unwrap();
        assert!(ending.contains("get_webview_window(crate::window::WINDOW_LABEL)"));
        assert!(destroyed < ending.find("app.exit(code.into())").unwrap());
    }

    #[cfg(windows)]
    #[test]
    fn removal_waits_for_a_file_the_web_view_still_holds() {
        use std::os::windows::fs::OpenOptionsExt;

        let run = CheckRun::new(&WindowArgs {
            check_window: true,
            ..Default::default()
        })
        .unwrap();
        let held = run.root().join("profile").join("held");
        fs::create_dir_all(held.parent().unwrap()).unwrap();
        // No sharing at all, as a web view process holds its profile's files.
        let file = fs::OpenOptions::new()
            .write(true)
            .create_new(true)
            .share_mode(0)
            .open(&held)
            .unwrap();
        let holder = thread::spawn(move || {
            thread::sleep(gdl_files::RETRY_INTERVAL * 2);
            drop(file);
        });
        run.finish().unwrap();
        holder.join().unwrap();
        assert!(!run.root().exists());
    }

    #[test]
    fn check_folders_are_private_new_and_removed_and_preview_reports_need_measure() {
        let args = WindowArgs {
            check_window: true,
            ..Default::default()
        };
        let first = CheckRun::new(&args).unwrap();
        let second = CheckRun::new(&args).unwrap();
        assert_ne!(first.root(), second.root());
        assert!(
            first
                .root()
                .file_name()
                .unwrap()
                .to_str()
                .unwrap()
                .starts_with(CHECK_FOLDER_PREFIX)
        );
        assert!(first.accepts_report(RunMode::Check));
        assert!(!first.accepts_report(RunMode::Window));
        assert!(!first.accepts_report(RunMode::Preview));
        assert_eq!(
            first.scripts(),
            vec![SELFCHECK.to_owned(), PAGE_TESTS.to_owned()]
        );
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            assert_eq!(
                fs::metadata(first.root()).unwrap().permissions().mode() & 0o777,
                PRIVATE_DIRECTORY_MODE
            );
        }
        first.finish().unwrap();
        assert!(!first.root().exists());
        let args = WindowArgs {
            preview: Some("w1".into()),
            ..Default::default()
        };
        let preview = CheckRun::new(&args).unwrap();
        assert!(!preview.accepts_report(RunMode::Preview));
        assert_eq!(preview.scripts().len(), 2);
        assert!(preview.scripts()[0].contains("__GDL_MEASURE__ = undefined;"));
        assert!(!preview.scripts().iter().any(|script| script == PAGE_TESTS));
        let measured = CheckRun::new(&WindowArgs {
            measure: Some(1),
            ..args
        })
        .unwrap();
        assert!(measured.accepts_report(RunMode::Preview));
        assert!(measured.scripts()[0].contains("__GDL_MEASURE__ = 1;"));
        assert!(!measured.accepts_report(RunMode::Check));
    }
}
