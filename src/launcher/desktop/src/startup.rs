//! Dispatches console work before checking whether the process may open a window.

use std::ffi::OsString;
use std::fs;
use std::io::{self, Write};
use std::panic::{AssertUnwindSafe, catch_unwind, resume_unwind};
use std::path::{Path, PathBuf};
use std::process::ExitCode;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Instant, SystemTime};

use gdl_files::FilesError;
use gdl_install::{
    DiscTrust, InstallFolder, Previous, RetiredSweep, Sections, SectionsError, Unsupported,
};
use gdl_native::{NativeAnswer, NativeMessage, Presentation, TerminalStrategy};
use gdl_release::{FeedConfig, Platform, Version};
use gdl_session::entry_route::EntryHandOff;
use gdl_session::handing_over::{self, AfterUpdate};
use gdl_session::headless::{self, OwnFile};
use gdl_session::log::{LauncherLog, Level, MAX_LOG_LINE_BYTES};
use gdl_session::privilege::{self, Privilege, StartMode};
use gdl_session::session::{Session, SessionEnv, StartHint};
use gdl_session::window_args::{self, WindowArgs, WindowArgsError};
use gdl_session::window_start::{StartRefusal, WebviewVerdict, judge_webview};
use tauri::Manager;

use crate::native_message::{self, Audience, EXIT_PANICKED};

const FEATURES: &[&str] = &[];
/// An exact marker distinguishes a reusable scratch root from the player's other folders.
const USER_FOLDERS_MARKER: &str = ".gdl-user-folders-v1";
/// The rule a `--user-folders` path that cannot be used is refused under, as misuse.
const USER_FOLDERS_RULE: &str = "userFolders";
/// This environment override takes precedence over an explicit WebView2 profile directory.
const WEBVIEW_PROFILE_OVERRIDE: &str = "WEBVIEW2_USER_DATA_FOLDER";
/// Bounds warnings retained before the session supplies a safe per-user log destination.
const MAX_STARTUP_RECORDS: usize = 64;
const LAUNCHER_FD_RULE: &str = "launcherFd";

static SHOWN_START: AtomicBool = AtomicBool::new(false);

type Environment = Vec<(OsString, OsString)>;
type PanicLog = Arc<Mutex<StartupLog>>;

/// Early diagnostics stay in their explicit file; otherwise they wait for the session log.
struct StartupLog {
    target: Arc<LauncherLog>,
    pending: Option<Vec<(Level, String)>>,
}

impl StartupLog {
    fn new() -> Self {
        Self {
            target: Arc::new(LauncherLog::new(Path::new(""))),
            pending: Some(Vec::new()),
        }
    }

    fn record(&mut self, level: Level, text: &str) -> Arc<LauncherLog> {
        if let Some(pending) = &mut self.pending {
            if pending.len() == MAX_STARTUP_RECORDS {
                pending.remove(0);
            }
            let mut end = text.len().min(MAX_LOG_LINE_BYTES);
            while !text.is_char_boundary(end) {
                end -= 1;
            }
            pending.push((level, text[..end].to_owned()));
        }
        self.target.clone()
    }
}

/// Switches routing once, replaying only records without an earlier explicit destination.
fn install_session_log(route: &PanicLog, target: Arc<LauncherLog>) {
    let pending = {
        let mut route = route.lock().unwrap_or_else(|error| error.into_inner());
        route.target = target.clone();
        route.pending.take().unwrap_or_default()
    };
    for (level, text) in pending {
        target.line(level, &text);
    }
}

/// The handle and environment survive dispatch and belong to the eventual session.
struct Start {
    args: Vec<OsString>,
    own: OwnFile,
    environment: Environment,
    predecessor: Option<Predecessor>,
    hand_off_error: Option<String>,
}

/// A successful spawn releases ownership only after the new copy is waiting for its caller.
#[derive(Clone, Copy, Debug)]
enum Predecessor {
    Updated(u32),
    Installed(u32),
    /// The game, handing over a plain start of its own.
    Game(u32),
    /// The launcher an automatic update replaced, which handed over for this copy to play.
    PlayAfterUpdate(u32),
}

impl Predecessor {
    fn pid(&self) -> u32 {
        match self {
            Self::Updated(pid)
            | Self::Installed(pid)
            | Self::Game(pid)
            | Self::PlayAfterUpdate(pid) => *pid,
        }
    }

    /// Whether the start is an automatic one, which plays the game whatever refuses its window.
    fn automatic(&self) -> bool {
        matches!(self, Self::Game(_) | Self::PlayAfterUpdate(_))
    }
}

/// What an automatic start needs to play its game without a window, whatever refuses the window:
/// the installation, the process it still has to wait for, and the startup environment.
struct Fallback {
    root: PathBuf,
    wait: Option<Predecessor>,
    environment: Environment,
}

struct WindowStart {
    args: WindowArgs,
    own: OwnFile,
    environment: Environment,
    hint: StartHint,
    web_engine: Option<String>,
    folders: Option<UserFolders>,
    own_path: Option<PathBuf>,
    /// An automatic start's course so far, shared with its run.
    settled: Option<Arc<crate::automatic::Settled>>,
}

/// The context and session retain one folder choice across Tauri's setup boundary.
struct PreparedWindow {
    context: tauri::Context<tauri::Wry>,
    session: WindowStart,
    check: Option<Arc<crate::check::CheckRun>>,
}

struct SessionFolders {
    home: PathBuf,
    config: PathBuf,
    local: PathBuf,
}

fn prepare_window(
    mut start: WindowStart,
    context: impl FnOnce() -> tauri::Context<tauri::Wry>,
) -> Result<PreparedWindow, StartRefusal> {
    let check =
        if crate::commands::RunMode::from_args(&start.args) != crate::commands::RunMode::Window {
            if start.environment.iter().any(|(key, value)| {
                key.to_string_lossy()
                    .eq_ignore_ascii_case(WEBVIEW_PROFILE_OVERRIDE)
                    && !value.is_empty()
            }) {
                return Err(failed(
                    "an isolated start cannot use WEBVIEW2_USER_DATA_FOLDER",
                ));
            }
            let check = Arc::new(crate::check::CheckRun::new(&start.args).map_err(failed)?);
            start.folders = Some(scratch_folders(check.root())?);
            start.own_path = None;
            Some(check)
        } else {
            None
        };
    let mut context = context();
    if let Some(folders) = &start.folders {
        folders.apply(&mut context);
    }
    Ok(PreparedWindow {
        context,
        session: start,
        check,
    })
}

impl WindowStart {
    /// Native paths are resolved only when no explicit scratch folders were selected.
    fn into_session(
        self,
        fallback: impl FnOnce() -> tauri::Result<SessionFolders>,
        feed: FeedConfig,
        log: &PanicLog,
    ) -> tauri::Result<Session> {
        let folders = match self.folders {
            Some(folders) => SessionFolders {
                home: folders.home,
                config: folders.config,
                local: folders.local,
            },
            None => fallback()?,
        };
        let session = Session::new(
            SessionEnv {
                running: running(),
                commit: option_env!("GDL_COMMIT"),
                features: FEATURES,
                platform: Platform::of_this_build(),
                web_engine: self.web_engine,
                own: self.own,
                own_path: self.own_path,
                home: folders.home,
                config_dir: folders.config,
                local_data_dir: folders.local,
                environment: self.environment,
                feed,
                now: SystemTime::now,
                disc_trust: DiscTrust::shipped(),
            },
            &self.args,
            self.hint,
        );
        install_session_log(log, session.log().clone());
        Ok(session)
    }
}

/// Only these operations depend on this process or its window runtime. The dispatcher and
/// refusals stay the same when tests supply answers without touching the desktop.
trait System {
    fn panic_hook(&mut self);
    fn open_own_file(&mut self, hand_off: Option<EntryHandOff>) -> (OwnFile, Option<String>);
    fn environment(&mut self) -> Environment;
    fn args(&mut self) -> Vec<OsString>;
    fn diagnostic(&mut self, path: Option<&Path>);
    fn log(&mut self, level: Level, text: &str);
    fn output(&mut self, text: &str, error: bool);
    fn attach_console(&mut self);
    fn headless(&mut self, args: &[OsString], own: &mut OwnFile) -> u8;
    fn privilege(&mut self) -> io::Result<Privilege>;
    fn host(&mut self) -> Result<(), Unsupported>;
    fn web_engine(&mut self) -> (bool, Result<String, String>);
    fn own_folder(&mut self) -> Result<PathBuf, String>;
    fn own_path(&mut self) -> Option<PathBuf>;
    fn wait_previous(&mut self, pid: u32, root: &Path) -> io::Result<Previous>;
    /// Waits for the game a plain start was handed over by, ending nothing.
    fn wait_game(&mut self, pid: u32) -> io::Result<Previous>;
    fn sweep_retired(&mut self, root: &Path) -> Result<RetiredSweep, String>;
    /// Stays until the game that handed this process its start has taken the start as accepted:
    /// [`handing_over::PAST_GAME_ACCEPT_WAIT`] after this process began.
    fn outlast_accept_wait(&mut self);
    fn window(&mut self, start: WindowStart) -> Result<u8, StartRefusal>;
    /// Starts the game of the installation at `root` without a window, as an automatic start
    /// plays, giving its process id.
    fn play(&mut self, root: &Path, environment: &Environment) -> Result<u32, String>;
    fn mark_shown_start(&mut self);
    fn shown_start(&mut self) -> bool;
    fn last_panic(&mut self) -> Option<String>;
    fn installation(&mut self) -> Option<PathBuf>;
    fn native_message(
        &mut self,
        message: &NativeMessage,
        environment: &Environment,
    ) -> NativeAnswer;
}

pub(crate) fn run() -> ExitCode {
    ExitCode::from(shown_dispatch(&mut Native::new()))
}

fn shown_dispatch(system: &mut impl System) -> u8 {
    let panic = match catch_unwind(AssertUnwindSafe(|| dispatch(system))) {
        Ok(code) => return code,
        Err(panic) => panic,
    };
    if !system.shown_start() {
        resume_unwind(panic);
    }
    let environment = system.environment();
    let text = system.last_panic().unwrap_or_default();
    let message = native_message::panic_message(&text, &environment);
    system.native_message(&message, &environment);
    EXIT_PANICKED
}

fn dispatch(system: &mut impl System) -> u8 {
    system.panic_hook();
    let args = system.args();
    // Even a malformed window invocation can name the file that should explain its failure.
    let diagnostic = diagnostic_path(&args);
    system.diagnostic(diagnostic.as_deref());
    let (hand_off, args) = match split_hand_off(args) {
        Ok(split) => split,
        Err(error) => return misuse(system, error.rule(), error),
    };
    let (mut own, hand_off_error) = system.open_own_file(hand_off);
    let environment = system.environment();
    let predecessor = handing_over::after_update_args(&args)
        .map(Predecessor::Updated)
        .or_else(|| handing_over::after_launcher_args(&args).map(Predecessor::Installed))
        .or_else(|| handing_over::after_game_args(&args).map(Predecessor::Game))
        .or_else(|| handing_over::play_after_update_args(&args).map(Predecessor::PlayAfterUpdate));
    if predecessor.is_none() && headless::is_headless(&args) {
        system.attach_console();
        if let Some(error) = &hand_off_error {
            return refuse(system, failed(error), &Audience::quiet());
        }
        return system.headless(&args, &mut own);
    }
    window(
        system,
        Start {
            args: if predecessor.is_some() {
                Vec::new()
            } else {
                args
            },
            own,
            environment,
            predecessor,
            hand_off_error,
        },
    )
}

#[cfg(target_os = "linux")]
fn split_hand_off(
    args: Vec<OsString>,
) -> Result<(Option<EntryHandOff>, Vec<OsString>), WindowArgsError> {
    gdl_session::entry_route::split_hand_off(&args)
}

#[cfg(not(target_os = "linux"))]
fn split_hand_off(
    args: Vec<OsString>,
) -> Result<(Option<EntryHandOff>, Vec<OsString>), WindowArgsError> {
    Ok((None, args))
}

#[cfg(target_os = "linux")]
fn inherited_sections(fd: i32) -> Result<Sections<fs::File>, SectionsError> {
    Sections::of_file(gdl_install::inherited_launcher_file(fd)?)
}

#[cfg(not(target_os = "linux"))]
fn inherited_sections(_: i32) -> Result<Sections<fs::File>, SectionsError> {
    Err(io::Error::from(io::ErrorKind::Unsupported).into())
}

fn handed_own_file(opened: Result<Sections<fs::File>, SectionsError>) -> (OwnFile, Option<String>) {
    match opened {
        Ok(sections) => (Ok(Some(sections)), None),
        Err(error) => (Ok(None), Some(format!("{LAUNCHER_FD_RULE}: {error}"))),
    }
}

fn diagnostic_path(args: &[OsString]) -> Option<PathBuf> {
    args.windows(2)
        .find(|pair| pair[0] == window_args::DIAGNOSTIC_LOG_OPTION)
        .filter(|pair| !pair[1].is_empty() && !pair[1].to_string_lossy().starts_with("--"))
        .and_then(|pair| std::path::absolute(Path::new(&pair[1])).ok())
}

fn window(system: &mut impl System, start: Start) -> u8 {
    let mut args = match window_args::parse_window_args(&start.args, cfg!(debug_assertions)) {
        Ok(args) => args,
        Err(error) => return misuse(system, error.rule(), error),
    };
    args.diagnostic_log = diagnostic_path(&start.args);
    let automatic = start
        .predecessor
        .is_some_and(|predecessor| predecessor.automatic());
    let mut audience = Audience::of_start(&args, automatic, start.environment.clone());
    if audience.shown() {
        system.mark_shown_start();
    }
    if args.list_states {
        system.attach_console();
        if let Some(error) = &start.hand_off_error {
            return refuse(system, failed(error), &audience);
        }
        for state in gdl_session::check_states::page_states() {
            system.output(&state.id, false);
        }
        return headless::EXIT_OK;
    }
    if args.check_window || args.measure.is_some() {
        system.attach_console();
    }
    // An automatic start finds its installation before anything else, so that whatever refuses
    // its window after this plays the game it was handed. Without it there is nothing to play: the
    // refusal ends this process at once, within the game's own wait for an after-game start, which
    // then plays; the play an update's new copy was started for is lost, as the log says.
    let mut fallback = match start.predecessor {
        Some(predecessor) if predecessor.automatic() => match system.own_folder() {
            Ok(root) => Some(Fallback {
                root,
                wait: Some(predecessor),
                environment: start.environment.clone(),
            }),
            Err(error) => {
                if matches!(predecessor, Predecessor::PlayAfterUpdate(_)) {
                    system.log(
                        Level::Error,
                        "The play after the automatic update is lost: no installation of this \
                         launcher's own was found",
                    );
                }
                return refuse(system, failed(error), &audience);
            }
        },
        _ => None,
    };
    if fallback.is_none() {
        return checked_start(system, start, args, &mut fallback, &mut None, &mut audience);
    }
    // From here on a panic plays the game as a refusal does, unless the run has settled the
    // start: after waiting for the process that handed it over, when that wait has not returned.
    let mut settled = None;
    let ran = catch_unwind(AssertUnwindSafe(|| {
        checked_start(
            system,
            start,
            args,
            &mut fallback,
            &mut settled,
            &mut audience,
        )
    }));
    match ran {
        Ok(code) => code,
        Err(panic) => {
            let unsettled = settled
                .as_ref()
                .is_none_or(|settled: &Arc<crate::automatic::Settled>| settled.take_over());
            match fallback {
                Some(fallback) if unsettled => {
                    system.log(Level::Error, "The automatic start panicked");
                    play_without_window(system, &fallback, "the start panicked")
                }
                _ => resume_unwind(panic),
            }
        }
    }
}

/// The rest of a window's start once an automatic start has found its installation: the checks
/// that refuse the window, the wait for the process handing over, and the window itself. For an
/// automatic start `fallback` is its way to play without the window, which the wait updates, and
/// `run` holds the record its run settles, made as the window begins.
fn checked_start(
    system: &mut impl System,
    start: Start,
    args: WindowArgs,
    fallback: &mut Option<Fallback>,
    run: &mut Option<Arc<crate::automatic::Settled>>,
    audience: &mut Audience,
) -> u8 {
    if let Some(error) = &start.hand_off_error {
        return refuse_or_play(system, fallback.as_ref(), failed(error), audience);
    }
    if !args.check_window && args.preview.is_none() {
        match system.privilege() {
            Ok(privilege) => {
                let refused = privilege::refusal(privilege, StartMode::Window, args.allow_root);
                audience.unprivileged = Some(refused.is_none());
                if let Some(reason) = refused {
                    return refuse_or_play(
                        system,
                        fallback.as_ref(),
                        StartRefusal::Privilege(reason),
                        audience,
                    );
                }
            }
            Err(error) => {
                audience.unprivileged = Some(false);
                system.log(Level::Warn, &format!("Privilege query failed: {error}"));
            }
        }
    }
    if let Err(host) = system.host() {
        return refuse_or_play(
            system,
            fallback.as_ref(),
            StartRefusal::Unsupported(host),
            audience,
        );
    }
    let (windows, answer) = system.web_engine();
    if windows {
        match judge_webview(answer.as_deref().map_err(String::as_str)) {
            WebviewVerdict::Missing => {
                let detail = answer
                    .err()
                    .unwrap_or_else(|| "the loader returned no version".into());
                return refuse_or_play(
                    system,
                    fallback.as_ref(),
                    StartRefusal::WebviewMissing {
                        detail: detail.into(),
                    },
                    audience,
                );
            }
            WebviewVerdict::TooOld(found) => {
                return refuse_or_play(
                    system,
                    fallback.as_ref(),
                    StartRefusal::WebviewTooOld { found },
                    audience,
                );
            }
            WebviewVerdict::Unknown(text) => {
                system.log(Level::Warn, &format!("Unknown WebView2 version: {text}"));
            }
            WebviewVerdict::Fits(_) => {}
        }
    } else if let Err(error) = &answer {
        system.log(
            Level::Warn,
            &format!("WebKitGTK version unavailable: {error}"),
        );
    }
    if args.user_folders.is_some()
        && start.environment.iter().any(|(key, value)| {
            key.to_string_lossy()
                .eq_ignore_ascii_case(WEBVIEW_PROFILE_OVERRIDE)
                && !value.is_empty()
        })
    {
        return refuse(
            system,
            failed("a user-folders start cannot use WEBVIEW2_USER_DATA_FOLDER"),
            audience,
        );
    }
    // A privilege refusal must happen before creating even the scratch folders.
    let folders = match args
        .user_folders
        .as_deref()
        .map(UserFolders::prepare)
        .transpose()
    {
        Ok(folders) => folders,
        Err(error) => {
            let named = format!("{}: {error}", window_args::USER_FOLDERS_OPTION);
            return misuse(system, USER_FOLDERS_RULE, named);
        }
    };
    let own_path = system.own_path();
    let hint = if let Some(predecessor) = start.predecessor {
        let root = match fallback.as_ref() {
            Some(fallback) => fallback.root.clone(),
            None => match system.own_folder() {
                Ok(root) => root,
                Err(error) => return refuse(system, failed(error), audience),
            },
        };
        let waited_from = Instant::now();
        let waited = match predecessor {
            Predecessor::Game(pid) => system.wait_game(pid),
            _ => system.wait_previous(predecessor.pid(), &root),
        };
        let previous = match (waited, fallback.as_mut()) {
            (Ok(previous), Some(fallback)) => {
                fallback.wait = None;
                previous
            }
            (Ok(previous), None) => previous,
            // The wait was tried once; playing does not wait again, but outlasts the game's own
            // wait for this process first.
            (Err(error), Some(fallback)) => {
                fallback.wait = None;
                let why = format!("waiting for process {} failed: {error}", predecessor.pid());
                outlast_the_game(system, predecessor);
                return play_without_window(system, fallback, &why);
            }
            (Err(error), None) => return refuse(system, failed(error), audience),
        };
        match predecessor {
            Predecessor::Game(_) => {
                system.log(Level::Info, &format!("Game handing over: {previous:?}"));
                if matches!(previous, Previous::Lingering(_)) {
                    // A second game beside the first is never started.
                    system.log(
                        Level::Warn,
                        "The game that handed over its start still runs; starting nothing",
                    );
                    return headless::EXIT_OK;
                }
                StartHint::AutomaticRun
            }
            Predecessor::Updated(_) | Predecessor::PlayAfterUpdate(_) => {
                system.log(Level::Info, &format!("Previous launcher: {previous:?}"));
                let swept = match system.sweep_retired(&root) {
                    Ok(swept) => Some(swept),
                    Err(error) => {
                        system.log(
                            Level::Warn,
                            &format!("Retired launcher sweep refused: {error}"),
                        );
                        None
                    }
                };
                let after = AfterUpdate {
                    previous,
                    swept,
                    waited_from,
                };
                if matches!(predecessor, Predecessor::PlayAfterUpdate(_)) {
                    StartHint::PlayAfterUpdate(after)
                } else {
                    StartHint::AfterUpdate(after)
                }
            }
            Predecessor::Installed(_) => {
                system.log(Level::Info, &format!("Previous launcher: {previous:?}"));
                if !matches!(
                    previous,
                    Previous::Gone | Previous::Exited { .. } | Previous::Ended
                ) {
                    return refuse(
                        system,
                        failed(format!(
                            "The launcher opening this installation has not exited: {previous:?}"
                        )),
                        audience,
                    );
                }
                StartHint::None
            }
        }
    } else {
        StartHint::None
    };
    if matches!(&hint, StartHint::AfterUpdate(after) if matches!(after.previous, Previous::Lingering(_)))
    {
        system.log(
            Level::Warn,
            "Previous launcher is lingering; skipping single instance and profile sweep",
        );
    }
    if fallback.is_some() {
        system.log(
            Level::Info,
            "Automatic start; skipping single instance and profile sweep",
        );
    }
    *run = fallback
        .as_ref()
        .map(|_| Arc::new(crate::automatic::Settled::default()));
    let settled = run.clone();
    let window_start = WindowStart {
        args,
        own: start.own,
        environment: start.environment,
        hint,
        web_engine: answer.ok(),
        folders,
        own_path,
        settled: settled.clone(),
    };
    let (Some(fallback), Some(settled)) = (fallback.as_ref(), settled) else {
        return match system.window(window_start) {
            Ok(code) => code,
            Err(error) => refuse(system, error, audience),
        };
    };
    // Tauri's loop failing before the run played or opened its window, a refused window, and a
    // panic anywhere in it all play here instead, once this path has taken the start over from a
    // run that may still be deciding.
    let opened = catch_unwind(AssertUnwindSafe(|| system.window(window_start)));
    if settled.take_over() {
        let why = match &opened {
            Ok(Ok(code)) => format!("the run ended with {code} before it played or opened"),
            Ok(Err(error)) => error.to_string(),
            Err(_) => "the window panicked".into(),
        };
        return play_without_window(system, fallback, &why);
    }
    match opened {
        Ok(Ok(code)) => code,
        Ok(Err(error)) => refuse(system, error, audience),
        Err(panic) => resume_unwind(panic),
    }
}

/// Refuses the start, or, for an automatic start, plays its game without a window instead.
fn refuse_or_play(
    system: &mut impl System,
    fallback: Option<&Fallback>,
    reason: StartRefusal,
    audience: &Audience,
) -> u8 {
    match fallback {
        Some(fallback) => {
            let why = format!(
                "{} ({}): {reason}",
                gdl_session::codes::start_refusal(&reason),
                reason.rule()
            );
            play_without_window(system, fallback, &why)
        }
        None => refuse(system, reason, audience),
    }
}

/// Plays an automatic start's game without the window `why` refused: after the process it was
/// handed over by has gone, when it has yet to be waited for, the game is started once, as the
/// run itself plays. A game that handed over and still runs is left alone, never doubled.
fn play_without_window(system: &mut impl System, fallback: &Fallback, why: &str) -> u8 {
    system.log(
        Level::Warn,
        &format!("Automatic start plays without the window: {why}"),
    );
    if let Some(predecessor) = fallback.wait {
        match system.wait_game(predecessor.pid()) {
            Ok(Previous::Lingering(_)) if matches!(predecessor, Predecessor::Game(_)) => {
                system.log(
                    Level::Warn,
                    "The game that handed over its start still runs; starting nothing",
                );
                return headless::EXIT_OK;
            }
            Ok(previous) => system.log(Level::Info, &format!("Handed over by: {previous:?}")),
            Err(error) => {
                system.log(
                    Level::Warn,
                    &format!("Waiting before playing failed: {error}"),
                );
                outlast_the_game(system, predecessor);
            }
        }
    }
    match system.play(&fallback.root, &fallback.environment) {
        Ok(pid) => {
            system.log(
                Level::Info,
                &format!("Automatic start played without the window: game {pid}"),
            );
            headless::EXIT_OK
        }
        Err(error) => {
            system.log(
                Level::Error,
                &format!("Automatic start could not start the game: {error}"),
            );
            headless::EXIT_REFUSED
        }
    }
}

/// After a wait for the game that handed its start over has failed, stays past the game's own wait
/// for this process: the game, still waiting, then takes the start as accepted and goes, rather
/// than playing beside the game this process plays. Another predecessor waits for nobody.
fn outlast_the_game(system: &mut impl System, predecessor: Predecessor) {
    if matches!(predecessor, Predecessor::Game(_)) {
        system.log(
            Level::Info,
            "Staying past the game's own wait before playing it",
        );
        system.outlast_accept_wait();
    }
}

/// An isolated run's result is its report's: a folder the system still held after the wait is
/// logged as left behind, never reported as a window that failed to start.
fn left_behind(root: &Path, finished: io::Result<()>, log: &mut impl FnMut(Level, &str)) {
    if let Err(error) = finished {
        log(
            Level::Warn,
            &format!("The check's folder was left behind: {error} at path {root:?}"),
        );
    }
}

fn failed(detail: impl std::fmt::Display) -> StartRefusal {
    StartRefusal::WindowFailed {
        detail: detail.to_string().into_boxed_str(),
    }
}

fn refuse(system: &mut impl System, reason: StartRefusal, audience: &Audience) -> u8 {
    let text = format!(
        "start refused: {} ({}): {reason}",
        gdl_session::codes::start_refusal(&reason),
        reason.rule()
    );
    system.log(Level::Error, &text);
    system.output(&text, true);
    if audience.shown() {
        tell_refusal(system, &reason, audience);
    }
    headless::EXIT_REFUSED
}

fn tell_refusal(system: &mut impl System, reason: &StartRefusal, audience: &Audience) {
    let root = playable_installation(system, reason, audience);
    let environment = &audience.environment;
    let message = native_message::refusal_message(reason, environment, root.is_some());
    let answer = system.native_message(&message, environment);
    let (true, NativeAnswer::Play, Some(root)) = (message.play, answer, root) else {
        return;
    };
    match system.play(&root, environment) {
        Ok(pid) => system.log(
            Level::Info,
            &format!("Played from the native message: game {pid}"),
        ),
        Err(error) => system.log(
            Level::Error,
            &format!("The native message's play failed: {error}"),
        ),
    }
}

fn playable_installation(
    system: &mut impl System,
    reason: &StartRefusal,
    audience: &Audience,
) -> Option<PathBuf> {
    if matches!(reason, StartRefusal::Privilege(_)) {
        return None;
    }
    let root = system.installation()?;
    let unprivileged = audience.unprivileged.unwrap_or_else(|| {
        system.privilege().is_ok_and(|privilege| {
            privilege::refusal(privilege, StartMode::Window, audience.allow_root).is_none()
        })
    });
    unprivileged.then_some(root)
}

/// An argument the caller got wrong is usage, under its rule, whatever the system answered.
fn misuse(system: &mut impl System, rule: &str, error: impl std::fmt::Display) -> u8 {
    let text = format!("start refused: {rule}: {error}");
    system.log(Level::Error, &text);
    system.output(&text, true);
    headless::EXIT_USAGE
}

/// An isolated start's own scratch root, refused in words that name no option, since none gave it.
fn scratch_folders(root: &Path) -> Result<UserFolders, StartRefusal> {
    UserFolders::prepare(root)
        .map_err(|error| failed(format!("the isolated start's scratch root: {error}")))
}

/// Why a scratch root could not be used, each naming the path; the caller names whose root it is.
#[derive(Debug)]
enum UserFoldersError {
    /// The folder is missing, and so is the folder it would be made in.
    Missing(PathBuf),
    /// Something other than a folder stands at the path.
    NotFolder(PathBuf),
    /// The path is a link, or a folder above it is.
    Linked(PathBuf),
    /// The folder holds something, but not the marker a scratch root carries.
    Foreign(PathBuf),
    /// The system refused to make or look at the path.
    Io(PathBuf, io::Error),
}

impl std::fmt::Display for UserFoldersError {
    fn fmt(&self, formatter: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::Missing(path) => write!(
                formatter,
                "the folder {} is missing, and so is the folder it would be made in",
                path.display()
            ),
            Self::NotFolder(path) => {
                write!(formatter, "the path {} is not a folder", path.display())
            }
            Self::Linked(path) => write!(
                formatter,
                "the path {} is or passes through a link",
                path.display()
            ),
            Self::Foreign(path) => write!(
                formatter,
                "the folder {} holds files but no {USER_FOLDERS_MARKER}",
                path.display()
            ),
            Self::Io(path, error) => write!(
                formatter,
                "the folder {} could not be made or prepared: {error}",
                path.display()
            ),
        }
    }
}

impl std::error::Error for UserFoldersError {}

/// Explicit paths avoid changing process-wide environment after threads can exist.
#[derive(Debug)]
struct UserFolders {
    home: PathBuf,
    config: PathBuf,
    local: PathBuf,
    data: PathBuf,
    cache: PathBuf,
    log: PathBuf,
}

impl UserFolders {
    /// Makes a missing root only inside a folder that stands, so a mistyped path never grows a
    /// chain of folders, and marks a root it finds empty as its own.
    fn prepare(root: &Path) -> Result<Self, UserFoldersError> {
        let root = std::path::absolute(root)
            .map_err(|error| UserFoldersError::Io(root.to_path_buf(), error))?;
        match standing(&root)? {
            Standing::Folder => {}
            Standing::Other => return Err(UserFoldersError::NotFolder(root)),
            Standing::Nothing => {
                let parent = match root.parent() {
                    Some(parent) => standing(parent)?,
                    None => Standing::Nothing,
                };
                if !matches!(parent, Standing::Folder) {
                    return Err(UserFoldersError::Missing(root));
                }
                fs::create_dir(&root).map_err(|error| UserFoldersError::Io(root.clone(), error))?;
            }
        }
        check_directory(&root)?;
        let marker = root.join(USER_FOLDERS_MARKER);
        let empty = fs::read_dir(&root)
            .and_then(|mut entries| entries.next().transpose())
            .map_err(|error| UserFoldersError::Io(root.clone(), error))?
            .is_none();
        if empty {
            check_directory(&root)?;
            fs::create_dir(&marker).map_err(|error| UserFoldersError::Io(marker.clone(), error))?;
        } else if !matches!(standing(&marker)?, Standing::Folder) {
            // A directory marker needs no content read, so a substituted pipe cannot stall
            // startup and a substituted link cannot make it read another folder's files.
            return Err(UserFoldersError::Foreign(root));
        }
        let folders = Self {
            home: root.join("home"),
            config: root.join("config"),
            local: root.join("local-data"),
            data: root.join("data"),
            cache: root.join("cache"),
            log: root.join("logs"),
        };
        for path in [
            &folders.home,
            &folders.config,
            &folders.local,
            &folders.data,
            &folders.cache,
            &folders.log,
        ] {
            check_directory(&root)?;
            no_links(path)?;
            match fs::create_dir(path) {
                Ok(()) => {}
                Err(error) if error.kind() == io::ErrorKind::AlreadyExists => {}
                Err(error) => return Err(UserFoldersError::Io(path.to_path_buf(), error)),
            }
            check_directory(path)?;
        }
        Ok(folders)
    }

    fn apply(&self, context: &mut tauri::Context<tauri::Wry>) {
        use tauri::utils::config::{AppDirectoriesOverride, AppDirectoryOverrides};
        context.config_mut().app.app_directories_override =
            Some(AppDirectoriesOverride::Directories(AppDirectoryOverrides {
                config: Some(self.config.clone()),
                data: Some(self.data.clone()),
                local_data: Some(self.local.clone()),
                cache: Some(self.cache.clone()),
                log: Some(self.log.clone()),
            }));
        // An explicit configuration override must not escape a scratch start's profile root.
        for window in &mut context.config_mut().app.windows {
            window.data_directory = None;
        }
    }
}

/// What stands at a path that no link leads through.
enum Standing {
    Folder,
    Nothing,
    Other,
}

/// Refuses a path that is a link or lies under one.
fn no_links(path: &Path) -> Result<(), UserFoldersError> {
    gdl_install::check_links(path).map_err(|error| match error {
        FilesError::Link { path: link } => UserFoldersError::Linked(link),
        FilesError::Io { path: at, source } => UserFoldersError::Io(at, source),
        error => UserFoldersError::Io(path.to_path_buf(), io::Error::other(error)),
    })
}

/// What stands at `path`, looked at without following a link.
fn standing(path: &Path) -> Result<Standing, UserFoldersError> {
    no_links(path)?;
    match fs::symlink_metadata(path) {
        Ok(metadata) if metadata.is_dir() => Ok(Standing::Folder),
        Ok(_) => Ok(Standing::Other),
        Err(error) if gdl_files::is_absent(&error) => Ok(Standing::Nothing),
        Err(error) => Err(UserFoldersError::Io(path.to_path_buf(), error)),
    }
}

/// Holds `path` to a real folder that no link leads through.
fn check_directory(path: &Path) -> Result<(), UserFoldersError> {
    match standing(path)? {
        Standing::Folder => Ok(()),
        Standing::Other => Err(UserFoldersError::NotFolder(path.to_path_buf())),
        Standing::Nothing => Err(UserFoldersError::Io(
            path.to_path_buf(),
            io::ErrorKind::NotFound.into(),
        )),
    }
}

struct Native {
    log: PanicLog,
    /// When this process began its start.
    started: Instant,
    launcher_path: Option<PathBuf>,
    panicked: Arc<Mutex<Option<String>>>,
}

impl Native {
    fn new() -> Self {
        Self {
            log: Arc::new(Mutex::new(StartupLog::new())),
            started: Instant::now(),
            launcher_path: None,
            panicked: Arc::default(),
        }
    }
}

impl System for Native {
    fn panic_hook(&mut self) {
        let diagnostic = diagnostic_path(&std::env::args_os().skip(1).collect::<Vec<_>>());
        self.diagnostic(diagnostic.as_deref());
        let log = self.log.clone();
        let panicked = self.panicked.clone();
        let default = std::panic::take_hook();
        std::panic::set_hook(Box::new(move |info| {
            let text = info.to_string();
            report_panic(&log, &text);
            keep_panic(&panicked, text);
            default(info);
        }));
    }

    fn open_own_file(&mut self, hand_off: Option<EntryHandOff>) -> (OwnFile, Option<String>) {
        let Some(hand_off) = hand_off else {
            return (headless::open_own_file(), None);
        };
        self.launcher_path = Some(hand_off.launcher_file);
        handed_own_file(inherited_sections(hand_off.fd))
    }
    fn environment(&mut self) -> Environment {
        std::env::vars_os().collect()
    }
    fn args(&mut self) -> Vec<OsString> {
        std::env::args_os().skip(1).collect()
    }
    fn diagnostic(&mut self, path: Option<&Path>) {
        if let Some(path) = path {
            let pending = {
                let mut route = self.log.lock().unwrap_or_else(|error| error.into_inner());
                route.target.also_to(path);
                (
                    route.target.clone(),
                    route.pending.take().unwrap_or_default(),
                )
            };
            for (level, text) in pending.1 {
                pending.0.line(level, &text);
            }
        }
    }
    fn log(&mut self, level: Level, text: &str) {
        let log = self
            .log
            .lock()
            .unwrap_or_else(|error| error.into_inner())
            .record(level, text);
        log.line(level, text);
    }
    fn output(&mut self, text: &str, error: bool) {
        if error {
            let _ = writeln!(io::stderr().lock(), "{text}");
        } else {
            let _ = writeln!(io::stdout().lock(), "{text}");
        }
    }
    fn attach_console(&mut self) {
        crate::platform::attach_parent_console();
    }
    fn headless(&mut self, args: &[OsString], own: &mut OwnFile) -> u8 {
        let (mut out, mut err) = (io::stdout().lock(), io::stderr().lock());
        console_run(args, own, &mut out, &mut err)
    }
    fn privilege(&mut self) -> io::Result<Privilege> {
        gdl_native::privilege::current_privilege()
    }
    fn host(&mut self) -> Result<(), Unsupported> {
        gdl_install::host_supported()
    }
    fn web_engine(&mut self) -> (bool, Result<String, String>) {
        (
            cfg!(windows),
            tauri::webview_version().map_err(|error| error.to_string()),
        )
    }
    fn own_folder(&mut self) -> Result<PathBuf, String> {
        match &self.launcher_path {
            Some(path) => path
                .parent()
                .map(Path::to_path_buf)
                .ok_or_else(|| format!("the launcher file {} has no folder", path.display())),
            None => handing_over::own_folder().map_err(|error| error.to_string()),
        }
    }
    fn own_path(&mut self) -> Option<PathBuf> {
        self.launcher_path
            .clone()
            .or_else(|| std::env::current_exe().ok())
    }
    fn wait_previous(&mut self, pid: u32, root: &Path) -> io::Result<Previous> {
        handing_over::wait_previous(pid, root)
    }
    fn wait_game(&mut self, pid: u32) -> io::Result<Previous> {
        gdl_install::wait_game(pid)
    }
    fn sweep_retired(&mut self, root: &Path) -> Result<RetiredSweep, String> {
        handing_over::sweep_retired(root, &running()).map_err(|error| error.to_string())
    }
    fn play(&mut self, root: &Path, environment: &Environment) -> Result<u32, String> {
        let folder = gdl_install::InstallFolder::at(root).map_err(|error| error.to_string())?;
        gdl_install::launch(
            &folder,
            &running(),
            &gdl_install::LaunchOptions { capture: true },
            environment,
        )
        .map(|game| game.id())
        .map_err(|error| error.to_string())
    }
    fn outlast_accept_wait(&mut self) {
        let past = self.started + handing_over::PAST_GAME_ACCEPT_WAIT;
        thread::sleep(past.saturating_duration_since(Instant::now()));
    }
    fn mark_shown_start(&mut self) {
        SHOWN_START.store(true, Ordering::SeqCst);
    }
    fn shown_start(&mut self) -> bool {
        SHOWN_START.load(Ordering::SeqCst)
    }
    fn last_panic(&mut self) -> Option<String> {
        self.panicked
            .lock()
            .unwrap_or_else(|error| error.into_inner())
            .take()
    }
    fn installation(&mut self) -> Option<PathBuf> {
        let root = self.own_folder().ok()?;
        let folder = InstallFolder::at(&root).ok()?;
        folder.installed(&running()).is_ok().then_some(root)
    }
    fn native_message(
        &mut self,
        message: &NativeMessage,
        environment: &Environment,
    ) -> NativeAnswer {
        let shown = gdl_native::show(
            message,
            Presentation::Shown,
            native_message::display(environment),
        );
        self.log(Level::Info, &TerminalStrategy::dialog_line(&shown));
        shown.answer
    }
    fn window(&mut self, start: WindowStart) -> Result<u8, StartRefusal> {
        let PreparedWindow {
            context,
            session,
            check,
        } = prepare_window(start, crate::context)?;
        let args = session.args.clone();
        // An automatic start's run decides in setup, in place of building the window.
        let automatic =
            crate::automatic::AutomaticStart::of(&session.hint).zip(session.settled.clone());
        let single_instance = crate::single_instance::enabled(&args, &session.hint);
        let hand_over_page = crate::window::HandOverPage::new(match &session.hint {
            StartHint::AfterUpdate(after) => Some(after.waited_from),
            _ => None,
        });
        if session.environment.iter().any(|(key, value)| {
            key.to_string_lossy()
                .eq_ignore_ascii_case(WEBVIEW_PROFILE_OVERRIDE)
                && !value.is_empty()
        }) {
            self.log(
                Level::Warn,
                "WEBVIEW2_USER_DATA_FOLDER overrides both window profile choices",
            );
        }
        let panic_log = self.log.clone();
        let refusal = Arc::new(Mutex::new(None));
        let setup_refusal = refusal.clone();
        let window_state = Arc::new(crate::window::WindowSlot::default());
        let forwarding = Arc::new(crate::single_instance::Forwarding::new());
        let setup_forwarding = forwarding.clone();
        let mut builder = tauri::Builder::default();
        if let Some(check) = &check {
            builder = builder.manage(check.clone());
        }
        if single_instance {
            builder = builder.plugin(forwarding.plugin());
        }
        let app = crate::commands::register(builder)
            .manage(window_state.clone())
            .manage(hand_over_page)
            .plugin(tauri_plugin_dialog::init())
            .setup(move |app| {
                let session = session.into_session(
                    || {
                        Ok(SessionFolders {
                            home: app.path().home_dir()?,
                            config: app.path().app_config_dir()?,
                            local: app.path().app_local_data_dir()?,
                        })
                    },
                    FeedConfig::github(
                        env!("GDL_VERSION"),
                        if crate::commands::RunMode::from_args(&args)
                            == crate::commands::RunMode::Window
                        {
                            gdl_session::updating::system_proxies()
                        } else {
                            gdl_release::ProxySettings::default()
                        },
                    ),
                    &panic_log,
                );
                let built = match session {
                    Ok(session) => {
                        let session = Arc::new(session);
                        let services = crate::commands::Services::new(
                            crate::commands::RunMode::from_args(&args),
                            session.clone(),
                            Arc::new(crate::dialogs::PluginDialogs::new(
                                app.handle().clone(),
                                crate::strings::Strings::load(session.log()),
                            )),
                            Arc::new(crate::opening::SystemOpening),
                        );
                        app.manage(session.clone());
                        app.manage(services);
                        let started = app
                            .try_state::<Arc<crate::check::CheckRun>>()
                            .map_or(Ok(()), |check| check.start(app.handle()).map_err(failed));
                        started.and_then(|()| match &automatic {
                            Some((start, settled)) => {
                                crate::automatic::begin(
                                    app.handle(),
                                    &app.state::<crate::commands::Services>(),
                                    *start,
                                    args.clone(),
                                    settled.clone(),
                                );
                                Ok(())
                            }
                            None => crate::window::build_window(
                                app.handle(),
                                &args,
                                &session,
                                single_instance,
                            )
                            .map(|_| ()),
                        })
                    }
                    Err(error) => Err(failed(error)),
                };
                match built {
                    Ok(_) => {
                        if single_instance
                            && let Err(error) = setup_forwarding.start(app.handle().clone(), args)
                        {
                            *setup_refusal
                                .lock()
                                .unwrap_or_else(|error| error.into_inner()) = Some(failed(error));
                            app.handle().exit(i32::from(headless::EXIT_REFUSED));
                        }
                    }
                    Err(error) => {
                        *setup_refusal
                            .lock()
                            .unwrap_or_else(|error| error.into_inner()) = Some(error);
                        app.handle().exit(i32::from(headless::EXIT_REFUSED));
                    }
                }
                Ok(())
            })
            .build(context);
        let app = match app {
            Ok(app) => app,
            Err(error) => {
                forwarding.finish();
                window_state.finish();
                if let Some(check) = &check {
                    left_behind(check.root(), check.finish(), &mut |level, text| {
                        self.log(level, text);
                    });
                }
                return Err(failed(error));
            }
        };
        // The folders the web view used are removed after the loop, once its window is gone and
        // its processes let go of them.
        let code =
            u8::try_from(app.run_return(crate::window::on_event)).unwrap_or(headless::EXIT_REFUSED);
        forwarding.finish();
        window_state.finish();
        if let Some(check) = &check {
            left_behind(check.root(), check.finish(), &mut |level, text| {
                self.log(level, text);
            });
        }
        match refusal
            .lock()
            .unwrap_or_else(|error| error.into_inner())
            .take()
        {
            Some(error) => Err(error),
            None => Ok(check.as_ref().map_or(code, |check| check.final_code(code))),
        }
    }
}

fn keep_panic(kept: &Mutex<Option<String>>, text: String) {
    if let Ok(mut kept) = kept.try_lock() {
        *kept = Some(text);
    }
}

fn report_panic(log: &PanicLog, text: &str) {
    // Do not hold the routing lock while writing the log or calling the old hook.
    let text = format!("Panic: {text}");
    let target = log
        .try_lock()
        .ok()
        .map(|mut route| route.record(Level::Error, &text));
    if let Some(target) = target {
        target.line(Level::Error, &text);
    }
}

fn console_run(
    args: &[OsString],
    own: &mut OwnFile,
    out: &mut dyn Write,
    err: &mut dyn Write,
) -> u8 {
    headless::run(
        args,
        &headless::Build {
            version: env!("GDL_VERSION"),
            features: FEATURES,
        },
        own,
        out,
        err,
    )
    .unwrap_or_else(|| headless::usage(err))
}

fn running() -> Version {
    Version::parse(env!("GDL_VERSION")).expect("the build validated the launcher version")
}

#[cfg(test)]
mod tests {
    use gdl_session::entry_route::{LAUNCHER_FD_OPTION, LAUNCHER_FILE_OPTION};
    use gdl_session::privilege::TokenKind;

    use super::*;

    const HANDED_FILE: &str = "/opt/gdl/GauntletDarkLegacy-Launcher";
    const INSTALLATION: &str = "synthetic-installation";
    const RECORDED_PANIC: &str = "panicked at synthetic window panic";

    type Refuse = fn(&mut Recorded);

    struct Recorded {
        args: Vec<OsString>,
        environment: Environment,
        steps: Vec<&'static str>,
        privilege: io::Result<Privilege>,
        host: Result<(), Unsupported>,
        windows: bool,
        engine: Result<String, String>,
        wait: io::Result<Previous>,
        game_wait: io::Result<Previous>,
        own_folder: Result<PathBuf, String>,
        sweep: Result<RetiredSweep, String>,
        logs: Vec<String>,
        diagnostic: Option<PathBuf>,
        out: Vec<u8>,
        err: Vec<u8>,
        opened: Option<WindowStart>,
        window_error: bool,
        window_code: u8,
        /// Whether the window's automatic run settles, as a real run does once it plays or opens.
        window_settles: bool,
        window_panics: bool,
        wait_panics: bool,
        sweep_panics: bool,
        played: Vec<(PathBuf, Environment)>,
        play_refused: bool,
        handed: Option<EntryHandOff>,
        descriptor_refused: bool,
        installation: Option<PathBuf>,
        answer: NativeAnswer,
        messages: Vec<(NativeMessage, Environment)>,
        shown_start: bool,
    }

    impl Recorded {
        fn new(args: &[&str]) -> Self {
            Self {
                args: args.iter().map(OsString::from).collect(),
                environment: vec![("startup-capture".into(), "unchanged".into())],
                steps: Vec::new(),
                privilege: Ok(Privilege::Windows(TokenKind::Limited)),
                host: Ok(()),
                windows: true,
                engine: Ok("145.0.3800.47".into()),
                wait: Ok(Previous::Gone),
                game_wait: Ok(Previous::Exited {
                    waited: std::time::Duration::ZERO,
                }),
                own_folder: Ok(PathBuf::from("synthetic-installation")),
                sweep: Ok(RetiredSweep {
                    removed: Vec::new(),
                    kept: Vec::new(),
                    lock_busy: false,
                }),
                logs: Vec::new(),
                diagnostic: None,
                out: Vec::new(),
                err: Vec::new(),
                opened: None,
                window_error: false,
                window_code: 0,
                window_settles: true,
                window_panics: false,
                wait_panics: false,
                sweep_panics: false,
                played: Vec::new(),
                play_refused: false,
                handed: None,
                descriptor_refused: false,
                installation: None,
                answer: NativeAnswer::Close,
                messages: Vec::new(),
                shown_start: false,
            }
        }

        fn behind_hand_off(args: &[&str]) -> Self {
            let mut system = Self::new(args);
            system.args.splice(0..0, hand_off_prefix());
            system
        }

        fn count(&self, step: &str) -> usize {
            self.steps.iter().filter(|found| **found == step).count()
        }
    }

    impl System for Recorded {
        fn panic_hook(&mut self) {
            self.steps.push("panic");
        }
        fn open_own_file(&mut self, hand_off: Option<EntryHandOff>) -> (OwnFile, Option<String>) {
            self.steps.push("own");
            let refused = hand_off.is_some() && self.descriptor_refused;
            self.handed = hand_off;
            if refused {
                handed_own_file(Err(io::Error::other("synthetic descriptor refusal").into()))
            } else {
                (Ok(None), None)
            }
        }
        fn environment(&mut self) -> Environment {
            self.steps.push("environment");
            self.environment.clone()
        }
        fn args(&mut self) -> Vec<OsString> {
            self.steps.push("args");
            self.args.clone()
        }
        fn diagnostic(&mut self, path: Option<&Path>) {
            self.diagnostic = path.map(Path::to_path_buf);
        }
        fn log(&mut self, _: Level, text: &str) {
            self.logs.push(text.into());
        }
        fn output(&mut self, text: &str, error: bool) {
            writeln!(if error { &mut self.err } else { &mut self.out }, "{text}").unwrap();
        }
        fn attach_console(&mut self) {
            self.steps.push("console");
        }
        fn headless(&mut self, args: &[OsString], own: &mut OwnFile) -> u8 {
            self.steps.push("headless");
            console_run(args, own, &mut self.out, &mut self.err)
        }
        fn privilege(&mut self) -> io::Result<Privilege> {
            self.steps.push("privilege");
            std::mem::replace(
                &mut self.privilege,
                Err(io::Error::other("unexpected second query")),
            )
        }
        fn host(&mut self) -> Result<(), Unsupported> {
            self.steps.push("host");
            self.host
        }
        fn web_engine(&mut self) -> (bool, Result<String, String>) {
            self.steps.push("webview");
            (self.windows, self.engine.clone())
        }
        fn own_folder(&mut self) -> Result<PathBuf, String> {
            self.steps.push("own-folder");
            self.own_folder.clone()
        }
        fn own_path(&mut self) -> Option<PathBuf> {
            self.steps.push("own-path");
            Some(PathBuf::from("synthetic-launcher"))
        }
        fn wait_previous(&mut self, pid: u32, root: &Path) -> io::Result<Previous> {
            assert_eq!(pid, predecessor());
            assert_eq!(root, Path::new("synthetic-installation"));
            self.steps.push("wait");
            std::mem::replace(
                &mut self.wait,
                Err(io::Error::other("unexpected second wait")),
            )
        }
        fn wait_game(&mut self, pid: u32) -> io::Result<Previous> {
            assert_eq!(pid, predecessor());
            self.steps.push("wait-game");
            // Once: the wait a panic cut short is made again before the game is played.
            assert!(
                !std::mem::take(&mut self.wait_panics),
                "synthetic wait panic"
            );
            std::mem::replace(
                &mut self.game_wait,
                Err(io::Error::other("unexpected second wait for the game")),
            )
        }
        fn sweep_retired(&mut self, root: &Path) -> Result<RetiredSweep, String> {
            assert_eq!(root, Path::new("synthetic-installation"));
            self.steps.push("sweep");
            assert!(!self.sweep_panics, "synthetic sweep panic");
            std::mem::replace(&mut self.sweep, Err("unexpected second sweep".into()))
        }
        fn outlast_accept_wait(&mut self) {
            self.steps.push("outlast");
        }
        fn window(&mut self, start: WindowStart) -> Result<u8, StartRefusal> {
            self.steps.push("window");
            if self.window_settles
                && !self.window_error
                && let Some(settled) = &start.settled
            {
                assert!(settled.claim());
                settled.commit();
            }
            assert!(!self.window_panics, "synthetic window panic");
            self.opened = Some(start);
            if self.window_error {
                Err(failed("synthetic build refusal"))
            } else {
                Ok(self.window_code)
            }
        }
        fn play(&mut self, root: &Path, environment: &Environment) -> Result<u32, String> {
            self.steps.push("play");
            self.played.push((root.to_owned(), environment.clone()));
            if self.play_refused {
                Err("synthetic launch refusal".into())
            } else {
                Ok(4242)
            }
        }
        fn mark_shown_start(&mut self) {
            self.shown_start = true;
        }
        fn shown_start(&mut self) -> bool {
            self.shown_start
        }
        fn last_panic(&mut self) -> Option<String> {
            Some(RECORDED_PANIC.into())
        }
        fn installation(&mut self) -> Option<PathBuf> {
            self.installation.clone()
        }
        fn native_message(
            &mut self,
            message: &NativeMessage,
            environment: &Environment,
        ) -> NativeAnswer {
            self.messages.push((message.clone(), environment.clone()));
            self.answer
        }
    }

    fn predecessor() -> u32 {
        std::process::id().checked_add(1).unwrap_or(1)
    }

    fn hand_off_prefix() -> [OsString; 4] {
        [LAUNCHER_FILE_OPTION, HANDED_FILE, LAUNCHER_FD_OPTION, "4"].map(OsString::from)
    }

    #[test]
    fn the_start_order_is_kept() {
        let mut system = Recorded::new(&[]);
        assert_eq!(dispatch(&mut system), 0);
        assert_eq!(
            system.steps,
            [
                "panic",
                "args",
                "own",
                "environment",
                "privilege",
                "host",
                "webview",
                "own-path",
                "window"
            ]
        );
        let start = system.opened.unwrap();
        assert!(matches!(start.own, Ok(None)));
        assert_eq!(start.environment, system.environment);
        assert_eq!(start.web_engine.as_deref(), Some("145.0.3800.47"));
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn a_hand_off_start_reads_the_rest_as_the_windows_arguments() {
        let mut system = Recorded::behind_hand_off(&["--allow-root", "game.iso"]);
        system.privilege = Ok(Privilege::Unix { effective_uid: 0 });
        assert_eq!(dispatch(&mut system), 0);
        assert_eq!(system.steps[..4], ["panic", "args", "own", "environment"]);
        assert_eq!(
            system.handed,
            Some(EntryHandOff {
                launcher_file: HANDED_FILE.into(),
                fd: 4
            })
        );
        let start = system.opened.unwrap();
        assert!(start.args.allow_root);
        assert_eq!(start.args.paths, [PathBuf::from("game.iso")]);
        let mut system = Recorded::behind_hand_off(&["--check-window"]);
        assert_eq!(dispatch(&mut system), 0);
        assert!(!system.steps.contains(&"privilege"));
        assert!(system.opened.unwrap().args.check_window);
    }

    #[test]
    fn a_malformed_hand_off_is_misuse() {
        let (file, fd) = (LAUNCHER_FILE_OPTION, LAUNCHER_FD_OPTION);
        let forms = [
            &[file, "relative/launcher", fd, "4"][..],
            &[file, HANDED_FILE, fd, "2"][..],
            &[file, HANDED_FILE, fd, "four"][..],
            &[file, HANDED_FILE][..],
            &[fd, "4"][..],
            &["--check-window", file, HANDED_FILE, fd, "4"][..],
            &[file, HANDED_FILE, fd, "4", fd, "5"][..],
        ];
        let split = cfg!(target_os = "linux");
        for form in forms {
            let mut system = Recorded::new(form);
            assert_eq!(dispatch(&mut system), headless::EXIT_USAGE, "{form:?}");
            let steps: &[&str] = if split {
                &["panic", "args"]
            } else {
                &["panic", "args", "own", "environment"]
            };
            assert_eq!(system.steps, steps, "{form:?}");
            assert!(system.handed.is_none() && system.opened.is_none());
            assert_eq!(system.logs.len(), 1, "{form:?}");
            assert!(system.logs[0].starts_with("start refused: windowArgs: "));
            assert_eq!(
                String::from_utf8(system.err).unwrap(),
                format!("{}\n", system.logs[0])
            );
        }
    }

    #[test]
    fn only_linux_takes_the_entry_programs_hand_off() {
        let mut system = Recorded::behind_hand_off(&[]);
        let code = dispatch(&mut system);
        if cfg!(target_os = "linux") {
            assert_eq!(code, 0);
            assert!(system.handed.is_some() && system.opened.is_some());
        } else {
            assert_eq!(code, headless::EXIT_USAGE);
            assert!(system.handed.is_none() && system.opened.is_none());
            assert!(system.logs[0].starts_with("start refused: windowArgs: "));
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn an_unreadable_descriptor_refuses_the_start_before_any_window() {
        for args in [&[][..], &["--check-window"][..], &["--allow-root"][..]] {
            let mut system = Recorded::behind_hand_off(args);
            system.descriptor_refused = true;
            system.privilege = Ok(Privilege::Unix { effective_uid: 0 });
            assert_eq!(dispatch(&mut system), headless::EXIT_REFUSED, "{args:?}");
            assert!(!system.steps.contains(&"privilege"), "{:?}", system.steps);
            assert!(system.opened.is_none() && system.played.is_empty());
            assert_eq!(system.logs.len(), 1);
            assert!(
                system.logs[0].starts_with(
                    "start refused: window.failedToStart (windowFailed): The window could not be \
                     built: launcherFd: "
                ),
                "{}",
                system.logs[0]
            );
            assert!(system.logs[0].contains("synthetic descriptor refusal"));
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn an_unreadable_descriptor_refuses_a_headless_mode_and_the_state_list() {
        for args in [
            &["--check-payload"][..],
            &["--version"][..],
            &["--list-states"][..],
        ] {
            let mut system = Recorded::behind_hand_off(args);
            system.descriptor_refused = true;
            assert_eq!(dispatch(&mut system), headless::EXIT_REFUSED, "{args:?}");
            assert!(!system.steps.contains(&"headless"), "{:?}", system.steps);
            assert!(system.out.is_empty() && system.opened.is_none(), "{args:?}");
            assert_eq!(system.logs.len(), 1, "{args:?}");
            assert!(
                system.logs[0].starts_with(
                    "start refused: window.failedToStart (windowFailed): The window could not be \
                     built: launcherFd: "
                ) && system.logs[0].contains("synthetic descriptor refusal"),
                "{}",
                system.logs[0]
            );
        }
        let mut system = Recorded::behind_hand_off(&["--version"]);
        assert_eq!(dispatch(&mut system), headless::EXIT_OK);
        assert_eq!(system.steps.last(), Some(&"headless"));
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn after_update_behind_the_hand_off_waits_for_the_updated_launcher() {
        let mut system = Recorded::behind_hand_off(&["--after-update", &predecessor().to_string()]);
        assert_eq!(dispatch(&mut system), 0);
        assert_eq!(
            system.steps,
            [
                "panic",
                "args",
                "own",
                "environment",
                "privilege",
                "host",
                "webview",
                "own-path",
                "own-folder",
                "wait",
                "sweep",
                "window"
            ]
        );
        let start = system.opened.unwrap();
        assert_eq!(start.args, WindowArgs::default());
        assert!(
            matches!(start.hint, StartHint::AfterUpdate(after) if after.previous == Previous::Gone)
        );
    }

    #[test]
    fn a_hand_off_names_the_own_path_and_folder() {
        let launcher = std::path::absolute("handed").unwrap().join("Launcher");
        let mut native = Native::new();
        let (own, error) = native.open_own_file(Some(EntryHandOff {
            launcher_file: launcher.clone(),
            fd: i32::MAX,
        }));
        assert!(matches!(own, Ok(None)));
        assert!(error.unwrap().starts_with("launcherFd: "));
        assert_eq!(native.own_path(), Some(launcher.clone()));
        assert_eq!(
            native.own_folder(),
            Ok(launcher.parent().unwrap().to_path_buf())
        );
        native.launcher_path = Some(launcher.ancestors().last().unwrap().to_path_buf());
        assert!(native.own_folder().is_err());
        let mut native = Native::new();
        assert!(native.launcher_path.is_none());
        assert_eq!(native.own_path(), std::env::current_exe().ok());
    }

    #[cfg(target_os = "linux")]
    const INHERITED_LAUNCHER: &str = "GDL_TEST_INHERITED_LAUNCHER";
    #[cfg(target_os = "linux")]
    const INHERITED_FD: i32 = 4;
    #[cfg(target_os = "linux")]
    const OPEN_CLOSE_ON_EXEC: u32 = 0o2_000_000;
    #[cfg(target_os = "linux")]
    const INHERITED_TEST: &str = "the_window_reads_its_launcher_file_from_the_inherited_descriptor";

    #[cfg(target_os = "linux")]
    #[test]
    fn the_window_reads_its_launcher_file_from_the_inherited_descriptor() {
        use gdl_install::{RUNTIME_SECTION, WINDOW_SECTION};

        if let Some(named) = std::env::var_os(INHERITED_LAUNCHER) {
            let launcher_file = PathBuf::from(named);
            let mut native = Native::new();
            let (own, error) = native.open_own_file(Some(EntryHandOff {
                launcher_file: launcher_file.clone(),
                fd: INHERITED_FD,
            }));
            assert_eq!(error, None);
            let sections = own.unwrap().unwrap();
            let names: Vec<&str> = sections
                .sections()
                .iter()
                .map(|section| section.name.as_str())
                .collect();
            assert_eq!(names, [WINDOW_SECTION, RUNTIME_SECTION]);
            assert_eq!(
                native.own_folder(),
                Ok(launcher_file.parent().unwrap().to_path_buf())
            );
            let info = fs::read_to_string(format!("/proc/self/fdinfo/{INHERITED_FD}")).unwrap();
            let flags = info
                .lines()
                .find_map(|line| line.strip_prefix("flags:"))
                .unwrap();
            let flags = u32::from_str_radix(flags.trim(), 8).unwrap();
            assert_ne!(flags & OPEN_CLOSE_ON_EXEC, 0, "{info}");
            return;
        }
        let dir = tempfile::tempdir().unwrap();
        let assembled = dir.path().join("assembled");
        let mut bytes = gdl_fixtures::tiny_elf();
        gdl_fixtures::append_sections(
            &mut bytes,
            &[(WINDOW_SECTION, b"window"), (RUNTIME_SECTION, b"runtime")],
            0,
        );
        fs::write(&assembled, &bytes).unwrap();
        let module = module_path!().split_once("::").unwrap().1;
        let output = std::process::Command::new("sh")
            .arg("-c")
            .arg(format!(
                "exec \"$0\" --exact {module}::{INHERITED_TEST} --nocapture {INHERITED_FD}<\"$1\""
            ))
            .arg(std::env::current_exe().unwrap())
            .arg(&assembled)
            .env(
                INHERITED_LAUNCHER,
                dir.path().join("GauntletDarkLegacy-Launcher"),
            )
            .stdin(std::process::Stdio::null())
            .output()
            .unwrap();
        let shown = String::from_utf8_lossy(&output.stdout);
        assert!(output.status.success(), "{output:?}");
        assert!(shown.contains("1 passed"), "{shown}");
    }

    #[test]
    fn check_window_and_preview_skip_the_privilege_refusal() {
        use tauri::utils::config::AppDirectoriesOverride;

        for args in [vec!["--check-window"], vec!["--preview", "w1"]] {
            let mut system = Recorded::new(&args);
            system.privilege = Ok(Privilege::Windows(TokenKind::Full));
            assert_eq!(dispatch(&mut system), 0);
            assert!(!system.steps.contains(&"privilege"));
            assert!(system.steps.contains(&"host"));
            assert!(system.steps.contains(&"webview"));
            let start = system.opened.unwrap();
            let PreparedWindow {
                context,
                session,
                check,
            } = prepare_window(start, crate::context).unwrap();
            let check = check.unwrap();
            let folders = session.folders.unwrap();
            for path in [&folders.home, &folders.config, &folders.local] {
                assert!(path.starts_with(check.root()));
            }
            assert!(session.own_path.is_none());
            let Some(AppDirectoriesOverride::Directories(overrides)) =
                &context.config().app.app_directories_override
            else {
                panic!("isolated directories were not applied");
            };
            assert!(
                overrides
                    .local_data
                    .as_ref()
                    .unwrap()
                    .starts_with(check.root())
            );
            check.finish().unwrap();
            assert!(!check.root().exists());
        }
    }

    #[test]
    fn a_check_folder_left_behind_is_a_warning_not_a_window_refusal() {
        let root = Path::new("check-folder");
        let mut lines = Vec::new();
        left_behind(root, Ok(()), &mut |level, text: &str| {
            lines.push((level, text.to_owned()));
        });
        assert!(lines.is_empty());
        left_behind(
            root,
            Err(io::Error::from_raw_os_error(32)),
            &mut |level, text: &str| lines.push((level, text.to_owned())),
        );
        assert_eq!(lines.len(), 1);
        assert!(matches!(lines[0].0, Level::Warn));
        assert!(lines[0].1.contains("check-folder"));
        assert!(
            lines[0]
                .1
                .contains(&io::Error::from_raw_os_error(32).to_string())
        );
    }

    #[test]
    fn window_check_exit_codes_reach_the_process() {
        for code in [0, 1, 2] {
            let mut system = Recorded::new(&["--check-window"]);
            system.window_code = code;
            assert_eq!(dispatch(&mut system), code);
        }
    }

    #[test]
    fn isolated_modes_refuse_an_external_profile_override_before_context_preparation() {
        for args in [vec!["--check-window"], vec!["--preview", "w1"]] {
            let mut system = Recorded::new(&args);
            system
                .environment
                .push((WEBVIEW_PROFILE_OVERRIDE.into(), "outside".into()));
            assert_eq!(dispatch(&mut system), 0);
            assert!(
                prepare_window(system.opened.unwrap(), || panic!(
                    "profile override must be refused first"
                ))
                .is_err()
            );
        }
    }

    #[test]
    fn a_full_token_and_root_are_refused_and_logged() {
        for (privilege, rule, code) in [
            (
                Privilege::Windows(TokenKind::Full),
                "elevated",
                "elevated.refused",
            ),
            (Privilege::Unix { effective_uid: 0 }, "root", "root.refused"),
        ] {
            let mut system = Recorded::new(&[]);
            system.privilege = Ok(privilege);
            assert_eq!(dispatch(&mut system), 1);
            assert_eq!(system.steps.last(), Some(&"privilege"));
            assert_eq!(system.logs.len(), 1);
            assert!(system.logs[0].contains(&format!("({rule})")));
            assert!(system.logs[0].contains(code), "{}", system.logs[0]);
            assert_eq!(
                String::from_utf8(system.err).unwrap(),
                format!("{}\n", system.logs[0])
            );
        }
    }

    #[test]
    fn allow_root_never_allows_an_elevated_windows_token() {
        let mut system = Recorded::new(&["--allow-root"]);
        system.privilege = Ok(Privilege::Windows(TokenKind::Full));
        assert_eq!(dispatch(&mut system), 1);
        system.privilege = Ok(Privilege::Unix { effective_uid: 0 });
        assert_eq!(dispatch(&mut system), 0);
    }

    #[test]
    fn a_privilege_query_failure_is_logged_and_the_window_continues() {
        let mut system = Recorded::new(&[]);
        system.privilege = Err(io::Error::other("synthetic token failure"));
        assert_eq!(dispatch(&mut system), 0);
        assert!(system.logs[0].contains("synthetic token failure"));
        assert!(system.opened.is_some());
    }

    #[test]
    fn an_unsupported_host_is_refused_before_the_webview_query() {
        let mut system = Recorded::new(&[]);
        system.host = Err(Unsupported {
            native_machine: 0xaa64,
        });
        assert_eq!(dispatch(&mut system), 1);
        assert_eq!(system.steps.last(), Some(&"host"));
        assert!(system.logs[0].contains("system.unsupported (unsupported)"));
    }

    #[test]
    fn a_webview2_below_the_floor_is_refused_and_one_unreadable_starts() {
        for (answer, expected, word) in [
            (Ok("145.0.3800.46"), 1, "webviewTooOld"),
            (Ok(""), 1, "webviewMissing"),
            (Err("synthetic loader error"), 1, "synthetic loader error"),
            (Ok("not a four-part version"), 0, "Unknown WebView2"),
        ] {
            let mut system = Recorded::new(&[]);
            system.engine = answer.map(str::to_owned).map_err(str::to_owned);
            assert_eq!(dispatch(&mut system), expected);
            assert!(
                system.logs.iter().any(|line| line.contains(word)),
                "{:?}",
                system.logs
            );
            assert_eq!(system.opened.is_some(), expected == 0);
        }
    }

    #[test]
    fn webkit_is_recorded_without_applying_the_windows_floor() {
        for answer in [Ok("2.48.1".to_owned()), Err("unreadable".to_owned())] {
            let mut system = Recorded::new(&[]);
            system.windows = false;
            system.engine = answer.clone();
            assert_eq!(dispatch(&mut system), 0);
            assert_eq!(system.opened.unwrap().web_engine, answer.ok());
        }
    }

    #[test]
    fn a_window_misuse_exits_two() {
        let root = tempfile::tempdir().unwrap();
        let diagnostic = root.path().join("refusal.log");
        let mut system = Recorded::new(&["--unknown", "--diagnostic-log"]);
        system.args.push(diagnostic.clone().into());
        assert_eq!(dispatch(&mut system), 2);
        assert_eq!(system.steps, ["panic", "args", "own", "environment"]);
        assert_eq!(system.diagnostic, Some(diagnostic));
        assert!(system.logs[0].contains("windowArgs"));
    }

    #[test]
    fn a_headless_mode_runs_without_tauri() {
        for (args, expected) in [
            (vec!["--version"], 0),
            (vec!["--check-payload"], 1),
            (vec!["--version", "--bad"], 2),
        ] {
            let mut system = Recorded::new(&args);
            system.privilege = Ok(Privilege::Windows(TokenKind::Full));
            assert_eq!(dispatch(&mut system), expected);
            assert_eq!(
                system.steps,
                ["panic", "args", "own", "environment", "console", "headless"]
            );
            assert!(system.opened.is_none());
            if expected == 0 {
                assert!(
                    String::from_utf8(system.out)
                        .unwrap()
                        .contains(env!("GDL_VERSION"))
                );
            }
        }
    }

    #[test]
    fn opening_an_installed_launcher_waits_then_opens_normally_without_a_sweep() {
        for previous in [
            Previous::Gone,
            Previous::Exited {
                waited: std::time::Duration::ZERO,
            },
            Previous::Ended,
        ] {
            let mut system = Recorded::new(&[
                gdl_install::AFTER_LAUNCHER_OPTION,
                &predecessor().to_string(),
            ]);
            system.wait = Ok(previous);
            assert_eq!(dispatch(&mut system), 0);
            assert_eq!(
                system.steps,
                [
                    "panic",
                    "args",
                    "own",
                    "environment",
                    "privilege",
                    "host",
                    "webview",
                    "own-path",
                    "own-folder",
                    "wait",
                    "window",
                ]
            );
            let start = system.opened.unwrap();
            assert!(matches!(start.hint, StartHint::None));
            assert!(crate::single_instance::enabled(&start.args, &start.hint));
            assert_eq!(start.environment, system.environment);
            assert_eq!(start.args, WindowArgs::default());
        }
    }

    #[test]
    fn an_installed_opening_refuses_an_unfinished_or_failed_wait() {
        for wait in [
            Ok(Previous::Lingering(gdl_install::Linger::NotALauncher)),
            Ok(Previous::Lingering(gdl_install::Linger::NoRight)),
            Ok(Previous::Newer),
            Ok(Previous::Unknown),
            Err(io::Error::other("synthetic wait refusal")),
        ] {
            let mut system = Recorded::new(&[
                gdl_install::AFTER_LAUNCHER_OPTION,
                &predecessor().to_string(),
            ]);
            system.wait = wait;
            assert_eq!(dispatch(&mut system), headless::EXIT_REFUSED);
            assert_eq!(system.steps.last(), Some(&"wait"));
            assert!(!system.steps.contains(&"sweep"));
            assert!(system.opened.is_none());
            assert!(
                system
                    .logs
                    .iter()
                    .any(|line| line.contains("start refused:"))
            );
        }
    }

    #[test]
    fn an_installed_opening_rejects_extra_arguments_before_any_system_query() {
        let mut system = Recorded::new(&[
            gdl_install::AFTER_LAUNCHER_OPTION,
            &predecessor().to_string(),
            "--bad",
        ]);
        assert_eq!(dispatch(&mut system), headless::EXIT_USAGE);
        assert_eq!(system.steps, ["panic", "args", "own", "environment"]);
        assert!(system.opened.is_none());
    }

    #[test]
    fn after_update_goes_on_to_the_window() {
        let mut system = Recorded::new(&["--after-update", &predecessor().to_string()]);
        assert_eq!(dispatch(&mut system), 0);
        assert_eq!(
            system.steps,
            [
                "panic",
                "args",
                "own",
                "environment",
                "privilege",
                "host",
                "webview",
                "own-path",
                "own-folder",
                "wait",
                "sweep",
                "window"
            ]
        );
        let start = system.opened.unwrap();
        assert!(crate::single_instance::enabled(&start.args, &start.hint));
        let StartHint::AfterUpdate(after) = start.hint else {
            panic!("hand-over hint lost")
        };
        assert_eq!(after.previous, Previous::Gone);
        assert!(after.swept.is_some());
        assert!(after.waited_from <= Instant::now());
    }

    #[test]
    fn a_lingering_predecessor_still_gets_a_window() {
        for reason in [
            gdl_install::Linger::NotALauncher,
            gdl_install::Linger::NoRight,
        ] {
            let mut system = Recorded::new(&["--after-update", &predecessor().to_string()]);
            system.wait = Ok(Previous::Lingering(reason));
            assert_eq!(dispatch(&mut system), 0);
            let start = system.opened.unwrap();
            assert!(!crate::single_instance::enabled(&start.args, &start.hint));
            assert!(
                matches!(start.hint, StartHint::AfterUpdate(after) if after.previous == Previous::Lingering(reason))
            );
            assert!(
                system
                    .logs
                    .iter()
                    .any(|line| line.contains("skipping single instance and profile sweep"))
            );
            assert!(
                system
                    .steps
                    .iter()
                    .position(|step| *step == "wait")
                    .unwrap()
                    < system
                        .steps
                        .iter()
                        .position(|step| *step == "window")
                        .unwrap()
            );
        }
    }

    #[test]
    fn a_failed_wait_stops_but_a_failed_sweep_keeps_the_hand_over() {
        let mut system = Recorded::new(&["--after-update", &predecessor().to_string()]);
        system.wait = Err(io::Error::other("synthetic wait failure"));
        assert_eq!(dispatch(&mut system), 1);
        assert!(!system.steps.contains(&"sweep"));
        assert!(system.opened.is_none());
        system.wait = Ok(Previous::Gone);
        system.sweep = Err("synthetic sweep failure".into());
        assert_eq!(dispatch(&mut system), 0);
        let StartHint::AfterUpdate(after) = system.opened.unwrap().hint else {
            panic!("hand-over hint lost")
        };
        assert_eq!(after.previous, Previous::Gone);
        assert!(after.swept.is_none());
        assert!(
            system
                .logs
                .iter()
                .any(|line| line.contains("synthetic sweep failure"))
        );
    }

    #[test]
    fn extra_after_update_arguments_stay_headless_usage() {
        let mut system = Recorded::new(&["--after-update", &predecessor().to_string(), "--bad"]);
        assert_eq!(dispatch(&mut system), 2);
        assert_eq!(system.steps.last(), Some(&"headless"));
        assert!(system.opened.is_none());
    }

    /// The two automatic starts, each handed over by the process `predecessor()` names.
    fn automatic_starts() -> [[String; 2]; 2] {
        [
            gdl_install::AFTER_GAME_OPTION,
            gdl_install::PLAY_AFTER_UPDATE_OPTION,
        ]
        .map(|option| [option.to_owned(), predecessor().to_string()])
    }

    fn automatic(start: &[String; 2]) -> Recorded {
        Recorded::new(&[start[0].as_str(), start[1].as_str()])
    }

    #[test]
    fn an_after_game_start_waits_and_goes_on_without_single_instance() {
        let mut system = automatic(&automatic_starts()[0]);
        assert_eq!(dispatch(&mut system), 0);
        assert_eq!(
            system.steps,
            [
                "panic",
                "args",
                "own",
                "environment",
                "own-folder",
                "privilege",
                "host",
                "webview",
                "own-path",
                "wait-game",
                "window"
            ]
        );
        let start = system.opened.unwrap();
        assert!(matches!(start.hint, StartHint::AutomaticRun));
        assert!(!crate::single_instance::enabled(&start.args, &start.hint));
        assert_eq!(start.args, WindowArgs::default());
        assert_eq!(start.environment, system.environment);
        assert!(start.settled.is_some_and(|settled| !settled.is_pending()));
        assert!(system.played.is_empty());
        assert!(
            system
                .logs
                .iter()
                .any(|line| line.contains("skipping single instance and profile sweep"))
        );
    }

    #[test]
    fn a_lingering_game_starts_nothing() {
        let mut system = automatic(&automatic_starts()[0]);
        system.game_wait = Ok(Previous::Lingering(gdl_install::Linger::NotALauncher));
        assert_eq!(dispatch(&mut system), 0);
        assert_eq!(system.steps.last(), Some(&"wait-game"));
        assert!(system.opened.is_none() && system.played.is_empty());
        // Nor does a refused window, when the game it would wait for still runs.
        let mut system = automatic(&automatic_starts()[0]);
        system.game_wait = Ok(Previous::Lingering(gdl_install::Linger::NotALauncher));
        system.host = Err(Unsupported {
            native_machine: 0xaa64,
        });
        assert_eq!(dispatch(&mut system), 0);
        assert_eq!(system.steps.last(), Some(&"wait-game"));
        assert!(system.opened.is_none() && system.played.is_empty());
    }

    #[test]
    fn every_refusal_of_an_automatic_start_plays_once() {
        let launcher_fd: (&str, Refuse) = ("launcherFd", |system| {
            system.args.splice(0..0, hand_off_prefix());
            system.descriptor_refused = true;
        });
        let mut refusals: Vec<(&str, Refuse)> = vec![
            ("privilege", |system| {
                system.privilege = Ok(Privilege::Windows(TokenKind::Full));
            }),
            ("host", |system| {
                system.host = Err(Unsupported {
                    native_machine: 0xaa64,
                });
            }),
            ("webview missing", |system| {
                system.engine = Err("synthetic loader error".into());
            }),
            ("webview too old", |system| {
                system.engine = Ok("145.0.3800.46".into());
            }),
            ("wait", |system| {
                system.wait = Err(io::Error::other("synthetic wait failure"));
                system.game_wait = Err(io::Error::other("synthetic wait failure"));
            }),
            // A refused window preparation or build, and Tauri's own build failing, all come back
            // from the window as its refusal.
            ("window", |system| {
                system.window_error = true;
            }),
            ("run", |system| {
                system.window_settles = false;
            }),
            ("run with its own code", |system| {
                system.window_settles = false;
                system.window_code = 1;
            }),
            ("panic", |system| {
                system.window_settles = false;
                system.window_panics = true;
            }),
        ];
        refusals.extend(cfg!(target_os = "linux").then_some(launcher_fd));
        for start in automatic_starts() {
            for &(name, refuse) in &refusals {
                let mut system = automatic(&start);
                system.installation = Some(PathBuf::from(INSTALLATION));
                system.answer = NativeAnswer::Play;
                refuse(&mut system);
                assert_eq!(shown_dispatch(&mut system), 0, "{name} {start:?}");
                assert!(system.messages.is_empty() && !system.shown_start, "{name}");
                assert_eq!(
                    system.count("play"),
                    1,
                    "{name} {start:?}: {:?}",
                    system.steps
                );
                // The process handing over was waited for exactly once, before the game started.
                assert_eq!(
                    system.count("wait") + system.count("wait-game"),
                    1,
                    "{name} {start:?}: {:?}",
                    system.steps
                );
                assert_eq!(system.steps.last(), Some(&"play"), "{name} {start:?}");
                assert_eq!(
                    system.played,
                    [(
                        PathBuf::from("synthetic-installation"),
                        system.environment.clone()
                    )]
                );
                assert!(
                    system
                        .logs
                        .iter()
                        .any(|line| line.contains("plays without the window")),
                    "{name} {start:?}: {:?}",
                    system.logs
                );
                assert!(system.err.is_empty(), "{name} {start:?}");
                assert_eq!(
                    system.logs.iter().any(|line| line.contains("launcherFd: ")),
                    name == "launcherFd",
                    "{name} {start:?}: {:?}",
                    system.logs
                );
                // A failed wait for the game outlasts the game's own wait before playing, so
                // that the game goes rather than playing too; a launcher's wait waits for nobody.
                let outlasted = name == "wait" && start[0] == gdl_install::AFTER_GAME_OPTION;
                assert_eq!(
                    system.count("outlast"),
                    usize::from(outlasted),
                    "{name} {start:?}: {:?}",
                    system.steps
                );
                if outlasted {
                    let at = |step| system.steps.iter().position(|found| *found == step);
                    assert!(at("outlast") < at("play"), "{:?}", system.steps);
                }
            }
        }
        // A panic outside the window plays as well: in the wait, which is then made again before
        // the game starts, and in the sweep of an update's new copy.
        for start in automatic_starts() {
            let mut system = automatic(&start);
            if start[0] == gdl_install::AFTER_GAME_OPTION {
                system.wait_panics = true;
            } else {
                system.sweep_panics = true;
            }
            assert_eq!(shown_dispatch(&mut system), 0, "{start:?}");
            assert!(system.messages.is_empty(), "{start:?}");
            assert_eq!(system.count("play"), 1, "{start:?}: {:?}", system.steps);
            assert!(system.opened.is_none(), "{start:?}");
            if start[0] == gdl_install::AFTER_GAME_OPTION {
                assert_eq!(system.count("wait-game"), 2, "{:?}", system.steps);
            } else {
                assert_eq!(system.count("wait"), 1, "{:?}", system.steps);
                assert_eq!(system.count("sweep"), 1, "{:?}", system.steps);
            }
            assert_eq!(system.steps.last(), Some(&"play"), "{start:?}");
        }
        // A start the game cannot make is logged as refused.
        let mut system = automatic(&automatic_starts()[0]);
        system.host = Err(Unsupported {
            native_machine: 0xaa64,
        });
        system.play_refused = true;
        assert_eq!(dispatch(&mut system), headless::EXIT_REFUSED);
        assert_eq!(system.count("play"), 1);
        // With no installation found there is nothing to play: the process leaves at once, before
        // any wait. The game handing over an after-game start then plays by its own wait for this
        // process; the play an update's new copy was started for is lost, as the log says.
        for start in automatic_starts() {
            let mut system = automatic(&start);
            system.own_folder = Err("synthetic own folder refusal".into());
            assert_eq!(shown_dispatch(&mut system), headless::EXIT_REFUSED);
            assert_eq!(system.steps.last(), Some(&"own-folder"));
            assert_eq!(system.count("play"), 0);
            assert!(system.opened.is_none() && system.messages.is_empty());
        }
    }

    #[test]
    fn a_panic_after_the_run_settled_is_never_played_over() {
        // The run has a window or a job when the window panics: the start-up path starts nothing,
        // since the game could then start over an installation an update is changing.
        for start in automatic_starts() {
            let mut system = automatic(&start);
            system.window_panics = true;
            let ran = catch_unwind(AssertUnwindSafe(|| shown_dispatch(&mut system)));
            assert!(ran.is_err(), "{start:?}");
            assert!(system.played.is_empty(), "{start:?}");
            assert!(system.messages.is_empty(), "{start:?}");
        }
    }

    #[test]
    fn play_after_update_sweeps_then_plays() {
        let mut system = automatic(&automatic_starts()[1]);
        assert_eq!(dispatch(&mut system), 0);
        assert_eq!(
            system.steps,
            [
                "panic",
                "args",
                "own",
                "environment",
                "own-folder",
                "privilege",
                "host",
                "webview",
                "own-path",
                "wait",
                "sweep",
                "window"
            ]
        );
        let start = system.opened.unwrap();
        assert!(!crate::single_instance::enabled(&start.args, &start.hint));
        let StartHint::PlayAfterUpdate(after) = start.hint else {
            panic!("the play hint was lost")
        };
        assert_eq!(after.previous, Previous::Gone);
        assert!(after.swept.is_some());
        // The run the window begins plays; the start-up path does not.
        assert!(system.played.is_empty());
    }

    #[test]
    fn after_game_is_never_headless() {
        for start in automatic_starts() {
            let mut system = automatic(&start);
            assert_eq!(dispatch(&mut system), 0);
            assert!(!system.steps.contains(&"headless") && !system.steps.contains(&"console"));
            assert!(!gdl_session::headless::is_headless(
                &start.clone().map(OsString::from)
            ));
            // With anything more it is no automatic start, and the window refuses it as usage
            // before asking the system anything.
            let mut system = Recorded::new(&[start[0].as_str(), start[1].as_str(), "--bad"]);
            assert_eq!(dispatch(&mut system), headless::EXIT_USAGE);
            assert_eq!(system.steps, ["panic", "args", "own", "environment"]);
            assert!(system.opened.is_none() && system.played.is_empty());
        }
    }

    #[test]
    fn list_states_prints_the_shared_ids_without_system_queries() {
        let mut system = Recorded::new(&["--list-states"]);
        assert_eq!(dispatch(&mut system), 0);
        assert_eq!(
            system.steps,
            ["panic", "args", "own", "environment", "console"]
        );
        let expected: Vec<_> = gdl_session::check_states::page_states()
            .into_iter()
            .map(|state| state.id)
            .collect();
        assert_eq!(
            String::from_utf8(system.out)
                .unwrap()
                .lines()
                .collect::<Vec<_>>(),
            expected
        );
    }

    #[test]
    fn user_folders_root_every_per_user_path() {
        use std::cell::Cell;

        use tauri::utils::config::{AppDirectoriesOverride, AppDirectoryOverrides};

        let temp = tempfile::tempdir().unwrap();
        let root = temp.path().join("scratch");
        let fallback = temp.path().join("fallback");
        fs::create_dir(&root).unwrap();
        fs::create_dir(&fallback).unwrap();
        let mut system = Recorded::new(&["--user-folders"]);
        system.args.push(root.clone().into());
        assert_eq!(dispatch(&mut system), 0);

        // A configured profile or app directory cannot displace the explicit scratch root.
        let mut context = crate::context::<tauri::Wry>();
        context.config_mut().app.app_directories_override =
            Some(AppDirectoriesOverride::Directories(AppDirectoryOverrides {
                config: Some(fallback.clone()),
                data: Some(fallback.clone()),
                local_data: Some(fallback.clone()),
                cache: Some(fallback.clone()),
                log: Some(fallback.clone()),
            }));
        for window in &mut context.config_mut().app.windows {
            window.data_directory = Some("other-profile".into());
        }
        let PreparedWindow {
            context, session, ..
        } = prepare_window(system.opened.unwrap(), || context).unwrap();
        let Some(AppDirectoriesOverride::Directories(overrides)) =
            &context.config().app.app_directories_override
        else {
            panic!("app folders not overridden")
        };
        let folders = session.folders.as_ref().unwrap();
        for (path, name) in [
            (&folders.home, "home"),
            (&folders.config, "config"),
            (&folders.local, "local-data"),
            (overrides.config.as_ref().unwrap(), "config"),
            (overrides.data.as_ref().unwrap(), "data"),
            (overrides.local_data.as_ref().unwrap(), "local-data"),
            (overrides.cache.as_ref().unwrap(), "cache"),
            (overrides.log.as_ref().unwrap(), "logs"),
        ] {
            assert_eq!(path, &root.join(name));
            assert!(path.is_dir());
        }
        // With no per-window override, Tauri uses the app local-data directory for its profile.
        for window in &context.config().app.windows {
            assert_eq!(window.data_directory, None);
        }
        fs::write(folders.home.join("kept.txt"), "keep").unwrap();

        let mut native = Native::new();
        native.log(Level::Warn, "before isolated session");
        let used_fallback = Cell::new(false);
        let session = session
            .into_session(
                || {
                    used_fallback.set(true);
                    Ok(SessionFolders {
                        home: fallback.join("home"),
                        config: fallback.join("config"),
                        local: fallback.join("local-data"),
                    })
                },
                FeedConfig::github(env!("GDL_VERSION"), gdl_release::ProxySettings::default()),
                &native.log,
            )
            .unwrap();
        assert!(!used_fallback.get());
        assert!(
            session
                .prefs_set(gdl_session::view::input::PrefsPatch {
                    text_size: Some(1.5),
                })
                .unwrap()
                .writable
        );
        let prefs: serde_json::Value = serde_json::from_slice(
            &fs::read(root.join("config").join(gdl_session::prefs::PREFS_FILE)).unwrap(),
        )
        .unwrap();
        assert_eq!(prefs["textSize"], 1.5);
        native.log(Level::Info, "after isolated session");
        let logs: Vec<_> = fs::read_dir(root.join("local-data").join("logs"))
            .unwrap()
            .map(|entry| entry.unwrap().path())
            .collect();
        assert_eq!(logs.len(), 1);
        let text = fs::read_to_string(&logs[0]).unwrap();
        for message in ["before isolated session", "after isolated session"] {
            assert_eq!(text.matches(message).count(), 1, "{text}");
        }
        assert_eq!(fs::read_dir(&fallback).unwrap().count(), 0);

        let again = UserFolders::prepare(&root).unwrap();
        assert_eq!(again.home, root.join("home"));
        assert_eq!(
            fs::read_to_string(again.home.join("kept.txt")).unwrap(),
            "keep"
        );
    }

    #[test]
    fn an_ordinary_start_uses_the_supplied_fallback_folders() {
        let root = tempfile::tempdir().unwrap();
        let home = root.path().join("home");
        let config = root.path().join("config");
        let local = root.path().join("local");
        for path in [&home, &config, &local] {
            fs::create_dir(path).unwrap();
        }
        let mut system = Recorded::new(&[]);
        assert_eq!(dispatch(&mut system), 0);
        let context = crate::context::<tauri::Wry>();
        let before = serde_json::to_value(context.config()).unwrap();
        let PreparedWindow {
            context, session, ..
        } = prepare_window(system.opened.unwrap(), || context).unwrap();
        assert_eq!(serde_json::to_value(context.config()).unwrap(), before);
        let log = Arc::new(Mutex::new(StartupLog::new()));
        let session = session
            .into_session(
                || {
                    Ok(SessionFolders {
                        home,
                        config: config.clone(),
                        local: local.clone(),
                    })
                },
                FeedConfig::github(env!("GDL_VERSION"), gdl_release::ProxySettings::default()),
                &log,
            )
            .unwrap();
        session
            .prefs_set(gdl_session::view::input::PrefsPatch {
                text_size: Some(1.25),
            })
            .unwrap();
        session.log().line(Level::Info, "ordinary session");
        assert!(config.join(gdl_session::prefs::PREFS_FILE).is_file());
        assert_eq!(fs::read_dir(local.join("logs")).unwrap().count(), 1);
    }

    #[test]
    fn a_refused_privilege_does_not_create_scratch_files() {
        let root = tempfile::tempdir().unwrap();
        for folder in [root.path().to_path_buf(), root.path().join("missing")] {
            let mut system = Recorded::new(&["--user-folders"]);
            system.args.push(folder.into());
            system.privilege = Ok(Privilege::Windows(TokenKind::Full));
            assert_eq!(dispatch(&mut system), 1);
            assert!(system.opened.is_none());
            assert_eq!(fs::read_dir(root.path()).unwrap().count(), 0);
        }
    }

    #[test]
    fn a_missing_user_folders_folder_is_made_when_its_parent_stands() {
        let parent = tempfile::tempdir().unwrap();
        let root = parent.path().join("scratch");
        let mut system = Recorded::new(&["--user-folders"]);
        system.args.push(root.clone().into());
        assert_eq!(dispatch(&mut system), 0);
        assert_eq!(system.steps.last(), Some(&"window"));
        let folders = system.opened.unwrap().folders.unwrap();
        assert!(root.join(USER_FOLDERS_MARKER).is_dir());
        for (path, name) in [
            (&folders.home, "home"),
            (&folders.config, "config"),
            (&folders.local, "local-data"),
            (&folders.data, "data"),
            (&folders.cache, "cache"),
            (&folders.log, "logs"),
        ] {
            assert_eq!(path, &root.join(name));
            assert!(path.is_dir());
        }
        assert_eq!(fs::read_dir(&root).unwrap().count(), 7);
        assert_eq!(fs::read_dir(parent.path()).unwrap().count(), 1);
    }

    #[test]
    fn a_missing_user_folders_parent_is_misuse_that_names_the_path() {
        let parent = tempfile::tempdir().unwrap();
        let root = parent.path().join("absent").join("scratch");
        let mut system = Recorded::new(&["--user-folders"]);
        system.args.push(root.clone().into());
        assert_eq!(dispatch(&mut system), headless::EXIT_USAGE);
        assert!(system.opened.is_none());
        assert!(!system.steps.contains(&"window"));
        let err = String::from_utf8(system.err).unwrap();
        assert!(err.starts_with(&format!(
            "start refused: {USER_FOLDERS_RULE}: {}: ",
            window_args::USER_FOLDERS_OPTION
        )));
        assert!(err.contains(&root.display().to_string()), "{err}");
        assert_eq!(system.logs, [err.trim_end()]);
        assert_eq!(fs::read_dir(parent.path()).unwrap().count(), 0);
        assert!(matches!(
            UserFolders::prepare(&root),
            Err(UserFoldersError::Missing(path)) if path == root
        ));
        assert_eq!(fs::read_dir(parent.path()).unwrap().count(), 0);
    }

    #[test]
    fn an_isolated_starts_scratch_root_is_refused_without_naming_the_option() {
        let parent = tempfile::tempdir().unwrap();
        let root = parent.path().join("scratch");
        fs::write(&root, "not a folder").unwrap();
        let Err(StartRefusal::WindowFailed { detail }) = scratch_folders(&root) else {
            panic!("a file was taken as an isolated start's scratch root");
        };
        assert!(
            detail.starts_with("the isolated start's scratch root: "),
            "{detail}"
        );
        assert!(detail.contains(&root.display().to_string()), "{detail}");
        assert!(
            !detail.contains(window_args::USER_FOLDERS_OPTION),
            "{detail}"
        );
        assert_eq!(fs::read(&root).unwrap(), b"not a folder");
    }

    #[test]
    fn user_folders_refuses_foreign_and_replaced_paths() {
        let root = tempfile::tempdir().unwrap();
        fs::write(root.path().join("players-file"), "keep").unwrap();
        let refused = UserFolders::prepare(root.path()).unwrap_err();
        assert!(matches!(&refused, UserFoldersError::Foreign(path) if path == root.path()));
        assert!(
            refused
                .to_string()
                .contains(&root.path().display().to_string())
        );
        assert_eq!(fs::read_dir(root.path()).unwrap().count(), 1);
        let players = root.path().join("players-file");
        assert!(matches!(
            UserFolders::prepare(&players),
            Err(UserFoldersError::NotFolder(path)) if path == players
        ));
        let root = tempfile::tempdir().unwrap();
        let folders = UserFolders::prepare(root.path()).unwrap();
        fs::remove_dir(root.path().join(USER_FOLDERS_MARKER)).unwrap();
        fs::write(root.path().join(USER_FOLDERS_MARKER), "not the marker").unwrap();
        assert!(matches!(
            UserFolders::prepare(root.path()),
            Err(UserFoldersError::Foreign(_))
        ));
        fs::remove_file(root.path().join(USER_FOLDERS_MARKER)).unwrap();
        fs::create_dir(root.path().join(USER_FOLDERS_MARKER)).unwrap();
        fs::remove_dir(&folders.config).unwrap();
        fs::write(&folders.config, "keep").unwrap();
        assert!(matches!(
            UserFolders::prepare(root.path()),
            Err(UserFoldersError::NotFolder(path)) if path == folders.config
        ));
        assert_eq!(fs::read_to_string(&folders.config).unwrap(), "keep");
    }

    #[test]
    fn linked_user_folders_are_refused() {
        let root = tempfile::tempdir().unwrap();
        let outside = root.path().join("outside");
        fs::create_dir(&outside).unwrap();
        let link = root.path().join("link");
        #[cfg(unix)]
        std::os::unix::fs::symlink(&outside, &link).unwrap();
        #[cfg(windows)]
        if let Err(error) = std::os::windows::fs::symlink_dir(&outside, &link) {
            if error.raw_os_error() == Some(1314) {
                eprintln!("directory symlink case unavailable: {error}");
                return;
            }
            panic!("cannot make directory symlink: {error}");
        }
        assert!(matches!(
            UserFolders::prepare(&link),
            Err(UserFoldersError::Linked(path)) if path == link
        ));
        assert!(matches!(
            UserFolders::prepare(&link.join("missing")),
            Err(UserFoldersError::Linked(path)) if path == link
        ));
        assert_eq!(fs::read_dir(&outside).unwrap().count(), 0);
        let scratch = root.path().join("scratch");
        fs::create_dir(&scratch).unwrap();
        let folders = UserFolders::prepare(&scratch).unwrap();
        fs::remove_dir(&folders.config).unwrap();
        fs::rename(&link, &folders.config).unwrap();
        assert!(matches!(
            UserFolders::prepare(&scratch),
            Err(UserFoldersError::Linked(path)) if path == folders.config
        ));
        assert_eq!(fs::read_dir(&outside).unwrap().count(), 0);
        fs::remove_dir(scratch.join(USER_FOLDERS_MARKER)).unwrap();
        fs::rename(&folders.config, scratch.join(USER_FOLDERS_MARKER)).unwrap();
        assert!(matches!(
            UserFolders::prepare(&scratch),
            Err(UserFoldersError::Linked(path)) if path == scratch.join(USER_FOLDERS_MARKER)
        ));
        assert!(!folders.config.exists());
        assert_eq!(fs::read_dir(&outside).unwrap().count(), 0);
    }

    #[test]
    fn a_profile_environment_override_cannot_escape_user_folders() {
        let root = tempfile::tempdir().unwrap();
        let mut system = Recorded::new(&["--user-folders"]);
        system.args.push(root.path().into());
        system.environment.push((
            WEBVIEW_PROFILE_OVERRIDE.into(),
            root.path().join("elsewhere").into(),
        ));
        assert_eq!(dispatch(&mut system), 1);
        assert!(system.opened.is_none());
        assert!(system.logs[0].contains(WEBVIEW_PROFILE_OVERRIDE));
        assert_eq!(fs::read_dir(root.path()).unwrap().count(), 0);
    }

    #[test]
    fn window_build_errors_use_the_same_refusal_log() {
        let mut system = Recorded::new(&[]);
        system.window_error = true;
        assert_eq!(dispatch(&mut system), 1);
        assert!(system.logs[0].contains("windowFailed"));
        assert!(system.logs[0].contains("synthetic build refusal"));
    }

    fn refused_plain_starts() -> [(&'static str, Refuse); 6] {
        [
            ("elevated.refused", |system| {
                system.privilege = Ok(Privilege::Windows(TokenKind::Full));
            }),
            ("root.refused", |system| {
                system.privilege = Ok(Privilege::Unix { effective_uid: 0 });
            }),
            ("system.unsupported", |system| {
                system.host = Err(Unsupported {
                    native_machine: 0xaa64,
                });
            }),
            ("webview.missing", |system| {
                system.engine = Err("synthetic loader error".into());
            }),
            ("webview.tooOld", |system| {
                system.engine = Ok("145.0.3800.46".into());
            }),
            ("window.failedToStart", |system| system.window_error = true),
        ]
    }

    fn words(key: &str) -> String {
        gdl_native::Words::embedded().text(key).to_owned()
    }

    #[test]
    fn each_refusal_of_a_plain_start_shows_one_message() {
        for installed in [false, true] {
            for (code, refuse) in refused_plain_starts() {
                let mut system = Recorded::new(&[]);
                system.installation = installed.then(|| PathBuf::from(INSTALLATION));
                refuse(&mut system);
                assert_eq!(shown_dispatch(&mut system), headless::EXIT_REFUSED);
                assert!(system.shown_start, "{code}");
                assert_eq!(system.messages.len(), 1, "{code}");
                let (message, environment) = &system.messages[0];
                assert_eq!(environment, &system.environment);
                assert_eq!(message.title, words(&format!("error.{code}.title")));
                assert_eq!(message.body, words(&format!("error.{code}.body")));
                let links: Vec<&str> = message.links.iter().map(|(id, _)| *id).collect();
                let webview: &[&str] = if code.starts_with("webview.") {
                    &["webview2", "webview2Standalone"]
                } else {
                    &[]
                };
                assert_eq!(links, webview, "{code}");
                let privilege = code.ends_with(".refused");
                assert_eq!(message.play, installed && !privilege, "{code}");
                let details = message.details.as_deref().unwrap();
                assert!(details.contains(&format!("\ncode={code}\n")), "{details}");
                assert_eq!(system.logs.len(), 1, "{code}: {:?}", system.logs);
                assert!(system.played.is_empty());
                assert!(!system.steps.contains(&"window") || code == "window.failedToStart");
            }
        }
    }

    #[test]
    fn a_refusal_reaches_the_native_message_without_a_display() {
        let mut system = Recorded::new(&[]);
        system.privilege = Ok(Privilege::Windows(TokenKind::Full));
        assert!(!native_message::display(&system.environment));
        assert_eq!(shown_dispatch(&mut system), headless::EXIT_REFUSED);
        assert_eq!(system.messages.len(), 1);
        assert_eq!(system.messages[0].0.rule, "elevated");
        assert!(!native_message::display(&system.messages[0].1));
    }

    #[test]
    fn play_answered_plays_once_and_only_when_offered() {
        let [(_, elevated), _, (_, unsupported), ..] = refused_plain_starts();
        let mut system = Recorded::new(&[]);
        unsupported(&mut system);
        system.installation = Some(PathBuf::from(INSTALLATION));
        system.answer = NativeAnswer::Play;
        assert_eq!(shown_dispatch(&mut system), headless::EXIT_REFUSED);
        assert_eq!(
            system.played,
            [(PathBuf::from(INSTALLATION), system.environment.clone())]
        );
        assert_eq!(system.steps.last(), Some(&"play"));
        assert!(system.logs[1].contains("game 4242"), "{:?}", system.logs);
        system.played.clear();
        system.host = Ok(());
        system.privilege = Ok(Privilege::Windows(TokenKind::Limited));
        system.window_error = true;
        system.play_refused = true;
        system.logs.clear();
        assert_eq!(shown_dispatch(&mut system), headless::EXIT_REFUSED);
        assert_eq!(system.count("play"), 2);
        assert!(system.logs[1].contains("synthetic launch refusal"));
        for (refuse, installed) in [(unsupported, false), (elevated, true)] {
            let mut system = Recorded::new(&[]);
            refuse(&mut system);
            system.installation = installed.then(|| PathBuf::from(INSTALLATION));
            system.answer = NativeAnswer::Play;
            assert_eq!(shown_dispatch(&mut system), headless::EXIT_REFUSED);
            assert_eq!(system.messages.len(), 1);
            assert!(!system.messages[0].0.play);
            assert!(system.played.is_empty() && !system.steps.contains(&"play"));
        }
    }

    #[test]
    fn a_privilege_left_unknown_offers_no_play() {
        let mut system = Recorded::new(&[]);
        system.privilege = Err(io::Error::other("synthetic token failure"));
        system.window_error = true;
        system.installation = Some(PathBuf::from(INSTALLATION));
        system.answer = NativeAnswer::Play;
        assert_eq!(shown_dispatch(&mut system), headless::EXIT_REFUSED);
        assert_eq!(system.count("privilege"), 1);
        assert!(!system.messages[0].0.play && system.played.is_empty());
    }

    #[test]
    fn check_runs_misuse_and_headless_refusals_show_no_message() {
        for args in [&["--check-window"][..], &["--preview", "w1"][..]] {
            for (code, refuse) in refused_plain_starts().into_iter().skip(2) {
                let mut system = Recorded::new(args);
                system.installation = Some(PathBuf::from(INSTALLATION));
                refuse(&mut system);
                assert_eq!(
                    shown_dispatch(&mut system),
                    headless::EXIT_REFUSED,
                    "{code}"
                );
                assert!(system.messages.is_empty() && !system.shown_start, "{code}");
            }
        }
        for args in [
            &["--bogus"][..],
            &["--check-window", "game.iso"][..],
            &["--version", "--bad"][..],
        ] {
            let mut system = Recorded::new(args);
            assert_eq!(
                shown_dispatch(&mut system),
                headless::EXIT_USAGE,
                "{args:?}"
            );
            assert!(
                system.messages.is_empty() && !system.shown_start,
                "{args:?}"
            );
        }
        let parent = tempfile::tempdir().unwrap();
        let mut system = Recorded::new(&["--user-folders"]);
        system
            .args
            .push(parent.path().join("absent").join("scratch").into());
        assert_eq!(shown_dispatch(&mut system), headless::EXIT_USAGE);
        assert!(system.messages.is_empty());
    }

    #[test]
    fn a_hand_over_starts_refusal_is_shown() {
        let mut system = Recorded::new(&[
            gdl_install::AFTER_LAUNCHER_OPTION,
            &predecessor().to_string(),
        ]);
        system.wait = Ok(Previous::Newer);
        assert_eq!(shown_dispatch(&mut system), headless::EXIT_REFUSED);
        assert_eq!(system.messages.len(), 1);
        assert_eq!(system.messages[0].0.rule, "windowFailed");
        let mut system = Recorded::new(&["--after-update", &predecessor().to_string()]);
        system.wait = Err(io::Error::other("synthetic wait failure"));
        assert_eq!(shown_dispatch(&mut system), headless::EXIT_REFUSED);
        assert_eq!(system.messages.len(), 1);
        assert!(
            system.messages[0]
                .0
                .details
                .as_deref()
                .unwrap()
                .contains("synthetic wait failure")
        );
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn an_unreadable_descriptor_is_told_and_offers_play_only_to_a_permitted_user() {
        for (args, uid, offered) in [
            (&[][..], 1000, true),
            (&[][..], 0, false),
            (&["--allow-root"][..], 0, true),
        ] {
            let mut system = Recorded::behind_hand_off(args);
            system.descriptor_refused = true;
            system.privilege = Ok(Privilege::Unix { effective_uid: uid });
            system.installation = Some(PathBuf::from(INSTALLATION));
            assert_eq!(shown_dispatch(&mut system), headless::EXIT_REFUSED);
            assert_eq!(system.count("privilege"), 1, "{args:?} {uid}");
            assert_eq!(system.messages.len(), 1);
            let message = &system.messages[0].0;
            assert_eq!(message.rule, "windowFailed");
            assert!(message.details.as_deref().unwrap().contains("launcherFd: "));
            assert_eq!(message.play, offered, "{args:?} {uid}");
        }
        let mut system = Recorded::behind_hand_off(&["--check-window"]);
        system.descriptor_refused = true;
        system.installation = Some(PathBuf::from(INSTALLATION));
        assert_eq!(shown_dispatch(&mut system), headless::EXIT_REFUSED);
        assert!(system.messages.is_empty() && !system.steps.contains(&"privilege"));
    }

    #[test]
    fn a_panic_in_a_shown_start_shows_the_panic_message_once() {
        let mut system = Recorded::new(&[]);
        system.window_panics = true;
        system.installation = Some(PathBuf::from(INSTALLATION));
        system.answer = NativeAnswer::Play;
        assert_eq!(shown_dispatch(&mut system), EXIT_PANICKED);
        assert_eq!(system.messages.len(), 1);
        let (message, environment) = &system.messages[0];
        assert_eq!(message.rule, "panicked");
        assert_eq!(message.title, words("error.internal.title"));
        assert_eq!(message.details.as_deref(), Some(RECORDED_PANIC));
        assert_eq!(environment, &system.environment);
        assert!(!message.play && system.played.is_empty());
        let mut system = Recorded::new(&["--after-update", &predecessor().to_string()]);
        system.sweep_panics = true;
        assert_eq!(shown_dispatch(&mut system), EXIT_PANICKED);
        assert_eq!(system.messages.len(), 1);
        for args in [&["--check-window"][..], &["--preview", "w1"][..]] {
            let mut system = Recorded::new(args);
            system.window_panics = true;
            let ran = catch_unwind(AssertUnwindSafe(|| shown_dispatch(&mut system)));
            assert!(ran.is_err(), "{args:?}");
            assert!(system.messages.is_empty(), "{args:?}");
        }
    }

    #[test]
    fn the_native_system_keeps_the_last_panic_and_the_shown_start() {
        let mut native = Native::new();
        assert_eq!(native.last_panic(), None);
        keep_panic(&native.panicked, "first".into());
        keep_panic(&native.panicked, "second".into());
        assert_eq!(native.last_panic().as_deref(), Some("second"));
        assert_eq!(native.last_panic(), None);
        native.mark_shown_start();
        assert!(native.shown_start());
        let folder = tempfile::tempdir().unwrap();
        native.launcher_path = Some(folder.path().join("GauntletDarkLegacy-Launcher"));
        assert_eq!(native.installation(), None);
    }

    #[test]
    fn early_diagnostics_and_panics_follow_the_session_log() {
        let root = tempfile::tempdir().unwrap();
        let diagnostic = root.path().join("diagnostic.log");
        let mut native = Native::new();
        native.diagnostic(Some(&diagnostic));
        native.log(Level::Warn, "before session");
        report_panic(&native.log, "early panic");
        assert_eq!(fs::read_dir(root.path()).unwrap().count(), 1);
        let local = root.path().join("local");
        fs::create_dir(&local).unwrap();
        let log = Arc::new(LauncherLog::new(&local));
        log.also_to(&diagnostic);
        install_session_log(&native.log, log);
        report_panic(&native.log, "session panic");
        let text = fs::read_to_string(&diagnostic).unwrap();
        for line in ["before session", "early panic", "session panic"] {
            assert_eq!(text.matches(line).count(), 1, "{text}");
        }
        let files: Vec<_> = fs::read_dir(local.join("logs"))
            .unwrap()
            .map(|entry| entry.unwrap().path())
            .collect();
        assert_eq!(files.len(), 1);
        assert!(
            fs::read_to_string(&files[0])
                .unwrap()
                .contains("session panic")
        );
    }

    #[test]
    fn early_warnings_without_a_diagnostic_file_reach_the_session_log() {
        let root = tempfile::tempdir().unwrap();
        let mut native = Native::new();
        native.diagnostic(None);
        native.log(Level::Warn, "Unknown WebView2 version: synthetic");
        report_panic(&native.log, "before session");
        assert_eq!(fs::read_dir(root.path()).unwrap().count(), 0);
        let log = Arc::new(LauncherLog::new(root.path()));
        install_session_log(&native.log, log.clone());
        install_session_log(&native.log, log.clone());
        native.log(Level::Info, "session ready");
        let lines = log.tail(MAX_STARTUP_RECORDS);
        assert_eq!(lines.len(), 3);
        assert!(lines[0].contains("warn Unknown WebView2 version: synthetic"));
        assert!(lines[1].contains("error Panic: before session"));
        assert!(lines[2].contains("info session ready"));
    }

    #[test]
    fn early_records_have_count_and_utf8_byte_bounds() {
        let mut route = StartupLog::new();
        route.record(Level::Info, "oldest");
        let long = "界".repeat(MAX_LOG_LINE_BYTES);
        for _ in 0..MAX_STARTUP_RECORDS {
            route.record(Level::Warn, &long);
        }
        let pending = route.pending.as_ref().unwrap();
        assert_eq!(pending.len(), MAX_STARTUP_RECORDS);
        for (level, text) in pending {
            assert_eq!(*level, Level::Warn);
            assert!(!text.is_empty());
            assert!(text.len() <= MAX_LOG_LINE_BYTES);
            assert!(long.starts_with(text));
        }
    }

    #[test]
    fn no_start_path_names_the_running_binary() {
        fn check(folder: &Path, banned: &[String]) {
            for entry in fs::read_dir(folder).unwrap() {
                let entry = entry.unwrap();
                let path = entry.path();
                if entry.file_type().unwrap().is_dir() {
                    check(&path, banned);
                } else if path.extension().is_some_and(|extension| extension == "rs") {
                    let source = fs::read_to_string(&path).unwrap();
                    for text in banned {
                        assert!(!source.contains(text), "{} contains {text}", path.display());
                    }
                }
            }
        }
        let banned = [
            ["current_", "binary("],
            ["resource_", "dir("],
            [".re", "start("],
        ]
        .map(|parts| parts.concat());
        check(&Path::new(env!("CARGO_MANIFEST_DIR")).join("src"), &banned);
    }
}
