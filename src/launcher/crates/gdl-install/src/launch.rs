//! Starting an installation's game as Play does: its executable by its absolute path, never
//! through a shell, in the installation's folder, with no arguments, the environment it is given
//! and the marker that tells the game the launcher started it, out of the launcher's process
//! group and, where the system lets it, its job, and on Windows free to bring its window to the
//! front; with its output in a log of its own under the state folder, of which the newest
//! [`GAME_LOGS_KEPT`] are kept.

use std::ffi::{OsStr, OsString};
use std::fs::{self, File, OpenOptions};
use std::io;
use std::path::{Path, PathBuf};
use std::process::{Child, Command, ExitStatus, Stdio};
use std::thread;
#[cfg(any(windows, test))]
use std::time::Duration;
use std::time::{Instant, SystemTime};

use gdl_files::{RETRY_INTERVAL, RETRY_WINDOW, no_links};
use gdl_release::Version;

use crate::compat::Access;
use crate::folder::InstallFolder;
use crate::inspect::FolderState;
#[cfg(any(windows, target_os = "linux"))]
use crate::platform;
use crate::probe::is_text_busy;
use crate::receipt::ReceiptError;
use crate::utc::{is_utc_text, utc_text};

/// The variable every start of the game carries, set to the launcher's version, by which the game
/// knows that the launcher started it and so never hands that start back to the launcher.
pub const STARTED_BY_LAUNCHER: &str = "GDL_STARTED_BY_LAUNCHER";

/// The folder in an installation's state folder that holds the launcher's logs and the game's.
pub const LOGS_DIR: &str = "logs";

/// What a game log's name begins with, before the time it was begun.
pub const GAME_LOG_PREFIX: &str = "game-";

/// What a game log's name ends with.
pub const GAME_LOG_SUFFIX: &str = ".log";

/// How many game logs are kept, the newest.
pub const GAME_LOGS_KEPT: usize = 10;

/// How many game logs can be begun within one second: the first is named by its time alone, each
/// after it by its time and its count among them.
const MAX_LOGS_PER_SECOND: u32 = 100;

/// What stands between a game log's time and its count, in the name of each but the first begun
/// in a second.
const COUNT_SEPARATOR: char = '-';

/// The characters of a time as [`utc_text`] writes it that a log's name leaves out, as ISO 8601's
/// basic form does: Windows takes no colon in a file's name.
const LEFT_OUT_OF_NAMES: [char; 2] = ['-', ':'];

/// Where a time in a log's name takes back what the name leaves out, to read as [`utc_text`]
/// writes it: after how many of its characters, and which.
const PUT_BACK: [(usize, char); 4] = [(4, '-'), (6, '-'), (11, ':'), (13, ':')];

/// How long a grant of the foreground for a game just started waits for Windows to know the
/// game, which it does only once the game has begun to run.
#[cfg(windows)]
const FOREGROUND_KNOWN_WAIT: Duration = Duration::from_secs(1);

/// How often the grant is asked for again meanwhile.
#[cfg(windows)]
const FOREGROUND_ASK_INTERVAL: Duration = Duration::from_millis(5);

/// What the system answers when asked to let a program this process started take the foreground.
#[cfg(any(windows, test))]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum ForegroundGrant {
    /// The program may bring a window of its own to the front.
    Granted,
    /// Refused because the system does not know the program yet: until a program has begun to
    /// run, it is no program that may have windows.
    NotYetKnown,
    /// Refused for another reason, as when this process may not set the foreground itself.
    Refused,
}

/// What Windows refuses a start with when the job the launcher runs in forbids its programs to
/// break away from it.
#[cfg(windows)]
const ERROR_ACCESS_DENIED: i32 = windows_sys::Win32::Foundation::ERROR_ACCESS_DENIED.cast_signed();

/// How the game is started.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct LaunchOptions {
    /// Whether the game's output goes to a log of its own. Otherwise it goes where the launcher's
    /// own output goes, and on Windows to a console window of the game's own when the launcher has
    /// none.
    pub capture: bool,
}

/// A game started from an installation.
#[derive(Debug)]
pub struct GameProcess {
    /// The game's process.
    child: Child,
    /// When it started.
    pub started: SystemTime,
    /// The log its output goes to: `None` when its output was not captured, or no log could be
    /// made, in which case its output goes nowhere.
    pub log: Option<PathBuf>,
    /// Whether the game runs in the job object the launcher runs in, because that job forbids its
    /// programs to break away from it, so that whatever ends the job ends the game too: Windows
    /// alone has such jobs. The caller logs it.
    pub kept_in_job: bool,
}

impl GameProcess {
    /// The game's process id.
    pub fn id(&self) -> u32 {
        self.child.id()
    }

    /// Waits for the game to end, and gives how it ended.
    pub fn wait(mut self) -> io::Result<ExitStatus> {
        self.child.wait()
    }
}

/// Starts the game of the installation `folder`, read as a launcher of version `running` reads it,
/// as Play does: `<folder>/<executable>`, which the installation's release record names, by its
/// absolute path, never through a shell, in `folder`, with no arguments and `env`, each variable a
/// name and its value, as its whole environment, but with [`STARTED_BY_LAUNCHER`] set to
/// `running`'s version in place of any value `env` gives it. It is never in the launcher's process
/// group, nor in the launcher's job object where the system lets it leave it; on Windows it starts
/// in the system's default error mode, not the launcher's, which fails critical errors, and once
/// started it may bring its window to the front as the launcher may, as [`with_foreground`] lets
/// it.
///
/// With `options.capture`, nothing to read, and both its output streams going to a new log,
/// `.gdl-launcher/logs/game-<time>.log`, the time being UTC as ISO 8601's basic form writes it,
/// such as `20261202T153045Z`, and a count after it for each later log begun in the same second;
/// on Windows without a console window. Once the game has started, the oldest game logs past the
/// newest [`GAME_LOGS_KEPT`] are removed, never the one just begun. A log that cannot be made, as
/// where a link or a file has the logs folder's name, leaves the game started without one, its
/// output going nowhere. A receipt or journal that closes the installation to changes, or a
/// pending job, likewise leaves the game without a log. Without capture, its streams are the
/// launcher's own.
///
/// An installation that cannot be read is refused before anything is made or started, and one
/// whose executable is not there as a file, reached through no link, is [`LaunchError::Missing`].
/// A start Linux refuses because the file is open to write, as for a moment after it was written,
/// is tried again for the time the launcher retries a refused file operation for.
pub fn launch(
    folder: &InstallFolder,
    running: &Version,
    options: &LaunchOptions,
    env: &[(OsString, OsString)],
) -> Result<GameProcess, LaunchError> {
    let game = launch_with(folder, running, options, env, &start_game)?;
    #[cfg(windows)]
    let game = with_foreground(game);
    Ok(game)
}

/// `game`, once it is let bring its window to the front as the launcher may: a game started by a
/// launcher that is not itself in front, as an automatic run's is not, is not given that right by
/// being started. The grant is asked for as [`grant_foreground`] asks; a refusal leaves a game
/// that has started anyway, only perhaps behind.
#[cfg(windows)]
fn with_foreground(mut game: GameProcess) -> GameProcess {
    let pid = game.id();
    grant_foreground(
        || platform::allow_foreground(pid),
        || !matches!(game.child.try_wait(), Ok(None)),
        FOREGROUND_KNOWN_WAIT,
        FOREGROUND_ASK_INTERVAL,
    );
    game
}

/// Asks `ask` to let a program just started take the foreground, again every `interval` while
/// the system does not know the program yet, until the program has `ended` or `wait` has passed:
/// the answer last given.
#[cfg(any(windows, test))]
fn grant_foreground(
    mut ask: impl FnMut() -> ForegroundGrant,
    mut ended: impl FnMut() -> bool,
    wait: Duration,
    interval: Duration,
) -> ForegroundGrant {
    let begun = Instant::now();
    loop {
        let answer = ask();
        if answer != ForegroundGrant::NotYetKnown || ended() || begun.elapsed() >= wait {
            return answer;
        }
        thread::sleep(interval);
    }
}

/// Starts a game through `start`, after preparing its command and output, so that cleanup after
/// a failed start follows the same path as a real system refusal.
fn launch_with<F>(
    folder: &InstallFolder,
    running: &Version,
    options: &LaunchOptions,
    env: &[(OsString, OsString)],
    start: &F,
) -> Result<GameProcess, LaunchError>
where
    F: Fn(&mut Command, bool) -> io::Result<(Child, bool)>,
{
    let game = folder.installed(running).map_err(|error| match error {
        ReceiptError::GameMissing { executable } => LaunchError::Missing { executable },
        other => LaunchError::Receipt(other),
    })?;
    let root = folder.root();
    let executable = root.join(&game.build_info.executable);
    let mut command = Command::new(&executable);
    command.current_dir(root).stdin(Stdio::null());
    let log = if options.capture
        && game.access == Access::Writable
        && InstallFolder::inspect(root, running).state == FolderState::Installed
    {
        begin_log(folder, SystemTime::now())
    } else {
        None
    };
    let log_path = match log {
        Some(GameLog {
            path,
            output,
            errors,
        }) => {
            command.stdout(output).stderr(errors);
            Some(path)
        }
        None if options.capture => {
            command.stdout(Stdio::null()).stderr(Stdio::null());
            None
        }
        None => {
            command.stdout(Stdio::inherit()).stderr(Stdio::inherit());
            None
        }
    };
    #[cfg(unix)]
    {
        use std::os::unix::process::CommandExt;

        command.process_group(0);
    }
    let env = marked(env, running);
    #[cfg(target_os = "linux")]
    let prepared = platform::exec_directly_with_env(&mut command, &env);
    #[cfg(not(target_os = "linux"))]
    let prepared: io::Result<()> = {
        command
            .env_clear()
            .envs(env.iter().map(|(name, value)| (name, value)));
        Ok(())
    };
    let started = prepared.and_then(|()| start(&mut command, options.capture));
    // The command holds the log open until it goes; the game holds its own handles on it.
    drop(command);
    let (child, kept_in_job) = match started {
        Ok(started) => started,
        Err(error) => {
            if let Some(path) = &log_path {
                // The log of a game that never started holds nothing to keep.
                remove_log(path);
            }
            return Err(LaunchError::Start(error));
        }
    };
    let started = SystemTime::now();
    if let Some(path) = &log_path {
        prune_logs(path);
    }
    Ok(GameProcess {
        child,
        started,
        log: log_path,
        kept_in_job,
    })
}

/// `env` with [`STARTED_BY_LAUNCHER`] set to `running`'s version in place of any value it gives
/// the variable, so that no start of the game lacks the marker or carries another launcher's.
fn marked(env: &[(OsString, OsString)], running: &Version) -> Vec<(OsString, OsString)> {
    env.iter()
        .filter(|(name, _)| !names_the_marker(name))
        .cloned()
        .chain([(
            OsString::from(STARTED_BY_LAUNCHER),
            OsString::from(running.to_string()),
        )])
        .collect()
}

/// Whether the variable `name` is [`STARTED_BY_LAUNCHER`] as the system tells names apart: on
/// Windows without regard to ASCII letter case, elsewhere byte for byte.
fn names_the_marker(name: &OsStr) -> bool {
    if cfg!(windows) {
        name.eq_ignore_ascii_case(STARTED_BY_LAUNCHER)
    } else {
        name == STARTED_BY_LAUNCHER
    }
}

/// Starts the prepared command with the platform's process isolation.
fn start_game(command: &mut Command, capture: bool) -> io::Result<(Child, bool)> {
    #[cfg(windows)]
    {
        platform::keep_standard_streams_from_children();
        start_out_of_job(command, capture)
    }
    #[cfg(not(windows))]
    {
        let _ = capture;
        spawn(command).map(|child| (child, false))
    }
}

/// Starts `command`, and gives the game and whether it was kept in the launcher's job: first out
/// of that job, and once more in it when the system answers that the job forbids its programs to
/// break away.
#[cfg(windows)]
fn start_out_of_job(command: &mut Command, capture: bool) -> io::Result<(Child, bool)> {
    use std::os::windows::process::CommandExt;

    command.creation_flags(game_flags(capture, true));
    match spawn(command) {
        Err(error) if error.raw_os_error() == Some(ERROR_ACCESS_DENIED) => {
            command.creation_flags(game_flags(capture, false));
            spawn(command).map(|child| (child, true))
        }
        started => started.map(|child| (child, false)),
    }
}

/// The creation flags the game starts with on Windows: in a process group of its own, in the
/// system's default error mode rather than the launcher's, out of the launcher's job when
/// `break_away`, and without a console window when its output is captured, since it then writes
/// nothing to one.
#[cfg(windows)]
fn game_flags(capture: bool, break_away: bool) -> u32 {
    use windows_sys::Win32::System::Threading::{
        CREATE_BREAKAWAY_FROM_JOB, CREATE_DEFAULT_ERROR_MODE, CREATE_NEW_PROCESS_GROUP,
        CREATE_NO_WINDOW,
    };

    let mut flags = CREATE_NEW_PROCESS_GROUP | CREATE_DEFAULT_ERROR_MODE;
    if capture {
        flags |= CREATE_NO_WINDOW;
    }
    if break_away {
        flags |= CREATE_BREAKAWAY_FROM_JOB;
    }
    flags
}

/// Starts `command`, tried again every [`RETRY_INTERVAL`] for up to [`RETRY_WINDOW`] while the
/// system refuses the program for [`is_text_busy`].
fn spawn(command: &mut Command) -> io::Result<Child> {
    let begun = Instant::now();
    loop {
        match command.spawn() {
            Err(error) if is_text_busy(&error) && begun.elapsed() < RETRY_WINDOW => {
                thread::sleep(RETRY_INTERVAL);
            }
            started => return started,
        }
    }
}

/// A game log just begun: its path, and the handles the game's output and errors are written
/// through.
struct GameLog {
    /// The log.
    path: PathBuf,
    /// The handle the game's standard output is written through.
    output: File,
    /// The handle its standard error is written through: the same file's.
    errors: File,
}

/// Begins a new game log in `folder`'s logs folder for a game started at `now`, making the folder
/// when it is missing: `None` when the folder or one above it is a link, something that is not a
/// folder has its name, or the system refuses to make either. The log is made new, never
/// following a link at its name, so one begun in the same second takes the next count.
fn begin_log(folder: &InstallFolder, now: SystemTime) -> Option<GameLog> {
    let logs = folder.state_dir().join(LOGS_DIR);
    no_links(&logs).ok()?;
    match fs::create_dir(&logs) {
        Ok(()) => {}
        Err(error) if error.kind() == io::ErrorKind::AlreadyExists => {}
        Err(_) => return None,
    }
    // Looked at without following a link, so one that took the name since the check is refused
    // rather than followed.
    if !fs::symlink_metadata(&logs).is_ok_and(|metadata| metadata.is_dir()) {
        return None;
    }
    let stamp = log_stamp(now);
    for count in 0..MAX_LOGS_PER_SECOND {
        let path = logs.join(game_log_name(&stamp, count));
        no_links(&path).ok()?;
        match OpenOptions::new().write(true).create_new(true).open(&path) {
            Ok(output) => {
                let Ok(errors) = output.try_clone() else {
                    drop(output);
                    remove_log(&path);
                    return None;
                };
                return Some(GameLog {
                    path,
                    output,
                    errors,
                });
            }
            Err(error) if error.kind() == io::ErrorKind::AlreadyExists => {}
            Err(_) => return None,
        }
    }
    None
}

/// Removes the oldest game logs beside `kept`, the log just begun, past the newest
/// [`GAME_LOGS_KEPT`] counting `kept`, which is never removed whatever its time. Only regular
/// files named as game logs are counted or removed; one the system will not remove, as Windows
/// will not while a game still writes it, is left.
fn prune_logs(kept: &Path) {
    prune_logs_with(kept, &|| {});
}

/// Prunes logs, calling `listed` after the candidates are collected. Every removal checks its
/// path again because another process may have replaced a folder since the listing.
fn prune_logs_with(kept: &Path, listed: &dyn Fn()) {
    let (Some(logs), Some(kept_name)) = (kept.parent(), kept.file_name()) else {
        return;
    };
    if no_links(logs).is_err() {
        return;
    }
    let Ok(entries) = fs::read_dir(logs) else {
        return;
    };
    let mut others: Vec<((String, u32), PathBuf)> = entries
        .filter_map(Result::ok)
        .filter(|entry| entry.file_name() != kept_name)
        .filter_map(|entry| {
            let order = game_log_order(&entry.file_name())?;
            let path = entry.path();
            fs::symlink_metadata(&path)
                .is_ok_and(|metadata| metadata.is_file())
                .then_some((order, path))
        })
        .collect();
    // Newest first.
    others.sort_unstable_by(|one, other| other.0.cmp(&one.0));
    listed();
    for (_, path) in others.into_iter().skip(GAME_LOGS_KEPT - 1) {
        remove_log(&path);
    }
}

/// Removes a regular log only while its whole path is still free of links. A link that took a
/// folder's name after the log was made must never redirect cleanup into another tree.
fn remove_log(path: &Path) {
    if no_links(path).is_ok() && fs::symlink_metadata(path).is_ok_and(|metadata| metadata.is_file())
    {
        let _ = fs::remove_file(path);
    }
}

/// `time` as a game log's name gives it: UTC to the second as [`utc_text`] writes it, without what
/// [`LEFT_OUT_OF_NAMES`] leaves out, such as `20261202T153045Z`.
fn log_stamp(time: SystemTime) -> String {
    utc_text(time).replace(LEFT_OUT_OF_NAMES, "")
}

/// The time `stamp` gives as [`utc_text`] writes it, when it is a time as [`log_stamp`] writes one,
/// of a date the calendar has.
fn utc_text_of_stamp(stamp: &str) -> Option<String> {
    if !stamp.is_ascii() {
        return None;
    }
    let mut text = String::with_capacity(stamp.len() + PUT_BACK.len());
    let mut from = 0;
    for (at, separator) in PUT_BACK {
        text.push_str(stamp.get(from..at)?);
        text.push(separator);
        from = at;
    }
    text.push_str(stamp.get(from..)?);
    is_utc_text(&text).then_some(text)
}

/// The name of the game log begun at `stamp` that is `count`th among those begun in that second,
/// from 0.
fn game_log_name(stamp: &str, count: u32) -> String {
    if count == 0 {
        format!("{GAME_LOG_PREFIX}{stamp}{GAME_LOG_SUFFIX}")
    } else {
        format!("{GAME_LOG_PREFIX}{stamp}{COUNT_SEPARATOR}{count}{GAME_LOG_SUFFIX}")
    }
}

/// Where the game log named `name` stands among the others: its time as its name gives it, then
/// its count among those begun in that second; `None` for a name no game log is given.
fn game_log_order(name: &OsStr) -> Option<(String, u32)> {
    let rest = name
        .to_str()?
        .strip_prefix(GAME_LOG_PREFIX)?
        .strip_suffix(GAME_LOG_SUFFIX)?;
    let (stamp, count) = match rest.split_once(COUNT_SEPARATOR) {
        None => (rest, 0),
        Some((stamp, count)) => {
            // Written as a count is written: digits without a leading nought.
            let plain = count.bytes().all(|byte| byte.is_ascii_digit()) && !count.starts_with('0');
            (stamp, count.parse().ok().filter(|_| plain)?)
        }
    };
    utc_text_of_stamp(stamp)?;
    (count < MAX_LOGS_PER_SECOND).then(|| (stamp.to_owned(), count))
}

/// Whether `name` is one [`launch`] gives a game log: `game-<time>.log` or `game-<time>-<count>.log`
/// for a time as it writes one, of a date the calendar has, and a count from 1.
pub fn is_game_log(name: &OsStr) -> bool {
    game_log_order(name).is_some()
}

/// Why the game was not started, as technical detail for logs. What a player reads is chosen from
/// it elsewhere.
#[derive(Debug, thiserror::Error)]
pub enum LaunchError {
    /// The installation cannot be read through its receipt.
    #[error(transparent)]
    Receipt(ReceiptError),
    /// The game's executable is not there as a file.
    #[error("The game's program is missing: {}", .executable.display())]
    Missing {
        /// Where the executable belongs.
        executable: PathBuf,
    },
    /// The system did not start the game.
    #[error("The game did not start: {0}")]
    Start(#[source] io::Error),
}

impl LaunchError {
    /// Why the game was not started, as a stable machine name in camelCase, for reports and logs:
    /// the receipt's own for an installation that cannot be read.
    pub fn rule(&self) -> &'static str {
        match self {
            LaunchError::Receipt(error) => error.rule(),
            LaunchError::Missing { .. } => "missing",
            LaunchError::Start(_) => "start",
        }
    }
}

#[cfg(test)]
mod tests {
    use std::collections::BTreeMap;
    use std::env;
    use std::error::Error;
    use std::ffi::{OsStr, OsString};
    use std::fs;
    use std::io;
    use std::path::{Path, PathBuf};
    use std::process::{ExitStatus, Stdio};
    use std::time::{Duration, SystemTime, UNIX_EPOCH};

    use gdl_files::retry_locked;
    use gdl_fixtures::{
        InstallFixture, RuntimeFiles, STAND_IN_ERRORS, STAND_IN_OUTPUT, StandInAsk, StandInRecord,
        TestChild, folder_names, link_folder, place_stand_in, snapshot,
    };
    use gdl_release::Version;
    use serde_json::json;
    use tempfile::TempDir;

    use super::{
        GAME_LOG_PREFIX, GAME_LOGS_KEPT, GameProcess, LOGS_DIR, LaunchError, LaunchOptions,
        MAX_LOGS_PER_SECOND, STARTED_BY_LAUNCHER, game_log_name, game_log_order, is_game_log,
        launch, launch_with, log_stamp, marked, prune_logs_with, utc_text_of_stamp,
    };
    use crate::compat::MIN_LAUNCHER;
    use crate::folder::{InstallFolder, JOURNAL_DIR, RECEIPT_FILE};
    use crate::inspect::FolderState;
    use crate::receipt::ReceiptError;
    use crate::test_platform::this_platform;
    use crate::utc::utc_text;

    /// A variable a test gives the game, which nothing else sets.
    const GIVEN: &str = "GDL_LAUNCH_TEST_GIVEN";

    /// The code a test asks the stand-in to end with.
    const EXIT: i32 = 3;

    /// The most bytes an error may take, so that returning one by value stays cheap.
    const MOST_ERROR_BYTES: usize = 128;

    /// The names the launcher and the game both spell, the marker's among them.
    const VECTORS: &str = include_str!(concat!(
        env!("CARGO_MANIFEST_DIR"),
        "/../../../../tests/scripts/data/launcher/launch-ini-vectors.json"
    ));

    /// The variable that makes a run of this test program play its part in
    /// `the_error_mode_is_the_system_default`. Unset, as in a run of the tests, that part does
    /// nothing.
    #[cfg(windows)]
    const ERROR_MODE_CHILD: &str = "GDL_LAUNCH_ERROR_MODE_CHILD";

    /// The test that a child run of this program, started in the default error mode, runs alone.
    #[cfg(windows)]
    const LAUNCHING_TEST: &str = "launch::tests::launching_from_the_default_error_mode";

    /// The version the tests run the launcher as: the first launcher's.
    fn running() -> Version {
        Version::parse(MIN_LAUNCHER).unwrap()
    }

    /// The launch of a game whose output is captured.
    const CAPTURED: LaunchOptions = LaunchOptions { capture: true };

    /// A game owned by a test: every wait has a deadline, and unwinding ends and reaps only this
    /// child. The production process remains free to outlive its launcher.
    #[derive(Debug)]
    struct TestGame {
        /// The held child, supervised until it has ended.
        child: TestChild,
        /// When the game started.
        started: SystemTime,
        /// Where the captured output goes, when a log could be made.
        log: Option<PathBuf>,
    }

    impl From<GameProcess> for TestGame {
        fn from(game: GameProcess) -> Self {
            TestGame {
                child: TestChild::new(game.child),
                started: game.started,
                log: game.log,
            }
        }
    }

    impl TestGame {
        /// The process held by the test, never looked up again by its id for cleanup.
        #[cfg(target_os = "linux")]
        fn id(&self) -> u32 {
            self.child.id()
        }

        /// Waits up to the fixture's deadline, killing and reaping the held child on timeout.
        fn wait(mut self) -> io::Result<ExitStatus> {
            self.child.wait()
        }
    }

    /// An installation of the test's own, its executable the game's stand-in.
    struct Installed {
        /// The folder the installation and the stand-in's record lie in.
        dir: TempDir,
        /// The installation.
        folder: InstallFolder,
        /// The game's executable: the standalone fixture program.
        executable: PathBuf,
        /// Where the stand-in records what it found.
        record: PathBuf,
    }

    impl Installed {
        /// An installation of the standard runtime for this platform with the stand-in in the
        /// executable's place.
        fn new() -> Installed {
            let dir = tempfile::tempdir().unwrap();
            let root = dir.path().join("install");
            let runtime = RuntimeFiles::standard(this_platform().as_str(), MIN_LAUNCHER);
            InstallFixture::write(&root, runtime).unwrap();
            let folder = InstallFolder::at(&root).unwrap();
            let executable = folder.root().join(this_platform().executable());
            place_stand_in(&executable).unwrap();
            let record = dir.path().join("record.json");
            Installed {
                dir,
                folder,
                executable,
                record,
            }
        }

        /// The installation's logs folder.
        fn logs(&self) -> PathBuf {
            self.folder.state_dir().join(LOGS_DIR)
        }

        /// Starts the game with `environment`, as Play does.
        fn launch(&self, environment: &[(OsString, OsString)]) -> TestGame {
            launch(&self.folder, &running(), &CAPTURED, environment)
                .map(TestGame::from)
                .unwrap()
        }

        /// Starts the game asked to record what it finds and end at once, with this process's
        /// environment, supervised until the test waits for it or drops it.
        fn play(&self) -> TestGame {
            let environment = StandInAsk::recording(&self.record).environment(env::vars_os());
            self.launch(&environment)
        }

        /// What the stand-in recorded, once it ended.
        fn recorded(&self) -> StandInRecord {
            StandInRecord::read(&self.record).unwrap()
        }
    }

    impl Drop for Installed {
        /// Removes the stand-in after its supervised child has ended, waiting out a moment in
        /// which Windows, or a scanner, still holds the program's file.
        fn drop(&mut self) {
            let _ = retry_locked(|| fs::remove_file(&self.executable));
        }
    }

    /// Waits for `game` to end, which it must do well.
    #[track_caller]
    fn ended_well(game: TestGame) {
        let status = game.wait().unwrap();
        assert!(status.success(), "{status}");
    }

    /// This process's environment without the variables named in `left_out`, told apart without
    /// regard to letter case, as Windows tells them.
    fn own_environment_without(left_out: &[&str]) -> Vec<(OsString, OsString)> {
        env::vars_os()
            .filter(|(name, _)| {
                !left_out.iter().any(|left| {
                    name.to_str()
                        .is_some_and(|name| name.eq_ignore_ascii_case(left))
                })
            })
            .collect()
    }

    /// `environment` as a stand-in records it: each text as its lossy UTF-8.
    fn as_recorded(environment: &[(OsString, OsString)]) -> BTreeMap<String, String> {
        environment
            .iter()
            .map(|(name, value)| {
                (
                    name.to_string_lossy().into_owned(),
                    value.to_string_lossy().into_owned(),
                )
            })
            .collect()
    }

    /// The game logs in `logs`, by name: regular files named as game logs.
    fn game_logs(logs: &Path) -> Vec<String> {
        folder_names(logs)
            .unwrap()
            .into_iter()
            .filter(|name| is_game_log(OsStr::new(name)))
            .filter(|name| fs::symlink_metadata(logs.join(name)).unwrap().is_file())
            .collect()
    }

    #[test]
    fn the_game_starts_in_its_folder_without_arguments() {
        let installed = Installed::new();
        let ask = StandInAsk {
            exit: EXIT,
            ..StandInAsk::recording(&installed.record)
        };
        let game = installed.launch(&ask.environment(env::vars_os()));
        assert!(game.started <= SystemTime::now());
        let status = game.wait().unwrap();
        // How it ended is the game's own.
        assert_eq!(status.code(), Some(EXIT), "{status}");
        let found = installed.recorded();
        assert_eq!(
            fs::canonicalize(&found.folder).unwrap(),
            fs::canonicalize(installed.folder.root()).unwrap()
        );
        // Its own name alone: no argument, and the executable by its path.
        assert_eq!(found.args.len(), 1, "{:?}", found.args);
        assert!(Path::new(&found.args[0]).is_absolute(), "{:?}", found.args);
        assert_eq!(
            fs::canonicalize(&found.args[0]).unwrap(),
            fs::canonicalize(&installed.executable).unwrap()
        );
    }

    #[test]
    fn its_output_is_captured() {
        let installed = Installed::new();
        let game = installed.play();
        let log = game.log.clone().expect("a captured game has a log");
        ended_well(game);
        // A log of its own, under the state folder's logs, named for when it was begun.
        assert_eq!(log.parent(), Some(installed.logs().as_path()));
        assert!(is_game_log(log.file_name().unwrap()), "{}", log.display());
        // Both its streams went to it.
        let text = fs::read_to_string(&log).unwrap();
        for line in [STAND_IN_OUTPUT, STAND_IN_ERRORS] {
            assert!(text.lines().any(|written| written == line), "{text}");
        }
        assert_eq!(game_logs(&installed.logs()), [log_name(&log)]);

        // Without capture, nothing is made and its streams are this process's own; on Windows the
        // game would open a console window of its own, so only Linux shows it.
        #[cfg(target_os = "linux")]
        {
            let environment = StandInAsk::recording(&installed.record).environment(env::vars_os());
            let options = LaunchOptions { capture: false };
            let game = launch(&installed.folder, &running(), &options, &environment)
                .map(TestGame::from)
                .unwrap();
            assert_eq!(game.log, None);
            ended_well(game);
            assert_eq!(game_logs(&installed.logs()), [log_name(&log)]);
        }
    }

    /// The name of the file at `path`.
    fn log_name(path: &Path) -> String {
        path.file_name().unwrap().to_str().unwrap().to_owned()
    }

    #[test]
    fn ten_logs_are_kept() {
        assert_eq!(GAME_LOGS_KEPT, 10);
        let installed = Installed::new();
        let logs = installed.logs();
        fs::create_dir(&logs).unwrap();
        // Nine logs of games played before, and one of a later time than now, as a clock set
        // back since leaves.
        let past: Vec<String> = (1..=9)
            .map(|day| format!("{GAME_LOG_PREFIX}202001{day:02}T000000Z.log"))
            .collect();
        let later = "game-29991231T235959Z.log";
        for name in past.iter().map(String::as_str).chain([later]) {
            fs::write(logs.join(name), name).unwrap();
        }
        // Names no game log is given, among them the launcher's own logs, and a folder of a game
        // log's name: none is counted or removed.
        let others = [
            "launcher-2020-01-01.log",
            "game-notatime.log",
            "game-20201301T000000Z.log",
            "game-20200101T000000Z-0.log",
            "game-20200101T000000Z-01.log",
            "notes.txt",
        ];
        for name in others {
            fs::write(logs.join(name), name).unwrap();
        }
        let folder = "game-20200101T000000Z-1.log";
        fs::create_dir(logs.join(folder)).unwrap();

        // Each waited for at once, as nothing here waits for another.
        let first_game = installed.play();
        let first = first_game.log.clone().unwrap();
        ended_well(first_game);
        let second_game = installed.play();
        let second = second_game.log.clone().unwrap();
        ended_well(second_game);
        assert_ne!(first, second);
        let mut expected: Vec<String> = past[2..].to_vec();
        expected.extend([later.to_owned(), log_name(&first), log_name(&second)]);
        expected.sort();
        let mut kept = game_logs(&logs);
        kept.sort();
        assert_eq!(kept.len(), GAME_LOGS_KEPT, "{kept:?}");
        assert_eq!(kept, expected);
        // The two oldest went; the rest stand as they were.
        for name in &past[..2] {
            assert!(!logs.join(name).exists(), "{name}");
        }
        for name in others {
            assert_eq!(fs::read_to_string(logs.join(name)).unwrap(), name);
        }
        assert!(logs.join(folder).is_dir());
    }

    #[test]
    fn a_read_only_installation_plays_without_changing_its_files() {
        for (name, state, receipt, journal) in [
            (
                "later receipt schema",
                FolderState::NewerLauncher,
                Some(json!({"schema": 2, "minLauncher": MIN_LAUNCHER})),
                None,
            ),
            (
                "later receipt launcher",
                FolderState::NewerLauncher,
                Some(json!({"schema": 1, "minLauncher": "9.0.0"})),
                None,
            ),
            (
                "later journal schema",
                FolderState::NewerLauncher,
                None,
                Some(("install.json", r#"{"schema":2,"minLauncher":"1.0.0-beta"}"#)),
            ),
            (
                "later journal launcher",
                FolderState::NewerLauncher,
                None,
                Some(("install.json", r#"{"schema":1,"minLauncher":"9.0.0"}"#)),
            ),
            (
                "unknown journal",
                FolderState::NewerLauncher,
                None,
                Some(("another-job.json", "left for its launcher")),
            ),
            (
                "unreadable journal",
                FolderState::JournalUnreadable,
                None,
                Some(("install.json", "not JSON")),
            ),
            (
                "unfinished job",
                FolderState::Pending,
                None,
                Some(("install.json", r#"{"schema":1,"minLauncher":"1.0.0-beta"}"#)),
            ),
        ] {
            let installed = Installed::new();
            if let Some(receipt) = receipt {
                fs::write(
                    installed.folder.state_dir().join(RECEIPT_FILE),
                    serde_json::to_vec(&receipt).unwrap(),
                )
                .unwrap();
            }
            if let Some((file, contents)) = journal {
                let journals = installed.folder.state_dir().join(JOURNAL_DIR);
                fs::create_dir_all(&journals).unwrap();
                fs::write(journals.join(file), contents).unwrap();
            }
            assert_eq!(
                InstallFolder::inspect(installed.folder.root(), &running()).state,
                state,
                "{name}"
            );
            // Both making a logs folder and pruning one that is full are changes. Neither is
            // permitted, even though the game's own executable remains playable.
            for with_logs in [false, true] {
                if with_logs {
                    fs::create_dir(installed.logs()).unwrap();
                    for day in 1..=GAME_LOGS_KEPT {
                        let file = format!("game-202001{day:02}T000000Z.log");
                        fs::write(installed.logs().join(&file), &file).unwrap();
                    }
                }
                let before = snapshot(installed.folder.root()).unwrap();
                let game = installed.play();
                let log = game.log.clone();
                ended_well(game);
                assert_eq!(log, None, "{name}, with logs: {with_logs}");
                assert_eq!(installed.recorded().args.len(), 1, "{name}");
                assert_eq!(
                    snapshot(installed.folder.root()).unwrap(),
                    before,
                    "{name}, with logs: {with_logs}"
                );
            }
        }
    }

    #[test]
    fn the_environment_is_the_one_given() {
        let installed = Installed::new();
        // This process's own, less a variable it has and with one it lacks.
        let mut base = own_environment_without(&["PATH", STARTED_BY_LAUNCHER]);
        assert!(env::var_os("PATH").is_some());
        base.push((OsString::from(GIVEN), OsString::from("given value")));
        let environment = StandInAsk::recording(&installed.record).environment(base);
        ended_well(installed.launch(&environment));
        let found = installed.recorded();
        // Nothing but the launcher's marker is added.
        let mut expected = as_recorded(&environment);
        expected.insert(STARTED_BY_LAUNCHER.to_owned(), running().to_string());
        assert_eq!(found.variables, expected);
        assert_eq!(found.variables[GIVEN], "given value");
        assert!(
            !found
                .variables
                .keys()
                .any(|name| name.eq_ignore_ascii_case("PATH"))
        );
    }

    #[test]
    fn every_start_carries_the_marker() {
        let version = running().to_string();
        // From an installation this launcher may change, and from one a later launcher has closed
        // to it, which plays without a log.
        for later in [false, true] {
            let installed = Installed::new();
            if later {
                let receipt = json!({"schema": 2, "minLauncher": MIN_LAUNCHER});
                fs::write(
                    installed.folder.state_dir().join(RECEIPT_FILE),
                    serde_json::to_vec(&receipt).unwrap(),
                )
                .unwrap();
            }
            // Given this process's environment, and given only what the stand-in is asked.
            for base in [own_environment_without(&[STARTED_BY_LAUNCHER]), Vec::new()] {
                let given = base.len();
                let environment = StandInAsk::recording(&installed.record).environment(base);
                let game = installed.launch(&environment);
                assert_eq!(game.log.is_none(), later, "later: {later}");
                ended_well(game);
                assert_eq!(
                    installed.recorded().values_named(STARTED_BY_LAUNCHER),
                    [version.as_str()],
                    "later: {later}, given {given} variables"
                );
            }
        }

        // Without capture too; on Windows the game would open a console window of its own, so
        // only Linux shows it.
        #[cfg(target_os = "linux")]
        {
            let installed = Installed::new();
            let environment = StandInAsk::recording(&installed.record).environment(Vec::new());
            let options = LaunchOptions { capture: false };
            let game = launch(&installed.folder, &running(), &options, &environment)
                .map(TestGame::from)
                .unwrap();
            ended_well(game);
            assert_eq!(
                installed.recorded().values_named(STARTED_BY_LAUNCHER),
                [version.as_str()]
            );
        }
    }

    #[test]
    fn a_given_marker_is_replaced_by_this_launchers_version() {
        let installed = Installed::new();
        // Another launcher's marker, the same name in other letter case, and a variable of the
        // caller's own.
        let other_case = STARTED_BY_LAUNCHER.to_ascii_lowercase();
        let mut base = own_environment_without(&[STARTED_BY_LAUNCHER]);
        base.extend([
            (OsString::from(STARTED_BY_LAUNCHER), OsString::from("0.9.0")),
            (OsString::from(&other_case), OsString::from("9.9.9")),
            (OsString::from(GIVEN), OsString::from("given value")),
        ]);
        let environment = StandInAsk::recording(&installed.record).environment(base);
        ended_well(installed.launch(&environment));
        let found = installed.recorded();
        let version = running().to_string();
        // One marker, this launcher's, under the name the game reads.
        assert_eq!(found.values_named(STARTED_BY_LAUNCHER), [version.as_str()]);
        assert_eq!(found.variables[STARTED_BY_LAUNCHER], version);
        assert_eq!(found.variables[GIVEN], "given value");
        // On Windows the other spelling names the marker too, and goes; elsewhere it is another
        // variable, which the game never reads, and stays as it was given.
        if cfg!(windows) {
            assert!(!found.variables.contains_key(&other_case));
        } else {
            assert_eq!(found.variables[&other_case], "9.9.9");
        }
    }

    #[test]
    fn the_environment_started_with_holds_one_marker_this_launchers() {
        // What reaches the start, where a program on Linux would read the first of names given
        // twice: every marker given goes, an empty one too, and this launcher's comes last.
        let other_case = STARTED_BY_LAUNCHER.to_ascii_lowercase();
        let given: Vec<(OsString, OsString)> = [
            (STARTED_BY_LAUNCHER, "0.9.0"),
            (GIVEN, "given value"),
            (other_case.as_str(), "9.9.9"),
            (STARTED_BY_LAUNCHER, ""),
        ]
        .into_iter()
        .map(|(name, value)| (OsString::from(name), OsString::from(value)))
        .collect();
        let passed = marked(&given, &running());
        let version = OsString::from(running().to_string());
        let markers: Vec<&OsString> = passed
            .iter()
            .filter(|(name, _)| name == STARTED_BY_LAUNCHER)
            .map(|(_, value)| value)
            .collect();
        assert_eq!(markers, [&version]);
        assert_eq!(
            passed.last(),
            Some(&(OsString::from(STARTED_BY_LAUNCHER), version.clone()))
        );
        assert!(passed.contains(&(OsString::from(GIVEN), OsString::from("given value"))));
        // The other spelling is the marker on Windows, and another variable elsewhere.
        assert_eq!(
            passed.iter().any(|(name, _)| name == other_case.as_str()),
            !cfg!(windows)
        );
        assert_eq!(passed.len(), if cfg!(windows) { 2 } else { 3 });
    }

    #[test]
    fn the_marker_is_the_shared_vectors_name() {
        let vectors: serde_json::Value = serde_json::from_str(VECTORS).unwrap();
        assert_eq!(vectors["names"]["startedByVariable"], STARTED_BY_LAUNCHER);
    }

    /// The body of the function that `head` begins in `source`, without comments or whitespace:
    /// what lies between the brace that opens it and the one that closes it.
    fn body_of(source: &str, head: &str) -> String {
        let flat: String = source
            .lines()
            .map(|line| line.split_once("//").map_or(line, |(code, _)| code))
            .flat_map(str::split_whitespace)
            .collect();
        let head: String = head.split_whitespace().collect();
        let at = flat
            .find(&head)
            .unwrap_or_else(|| panic!("no function begins {head}"));
        let open = at + flat[at..].find('{').expect("the function's body") + 1;
        let mut depth = 1_usize;
        for (offset, character) in flat[open..].char_indices() {
            match character {
                '{' => depth += 1,
                '}' if depth == 1 => return flat[open..open + offset].to_owned(),
                '}' => depth -= 1,
                _ => {}
            }
        }
        panic!("{head} has no end")
    }

    /// Whether the started game is let take the foreground: [`launch`], the one start of a real
    /// game, hands the game to [`with_foreground`] once the start has succeeded and before it
    /// gives the game back; that asks the platform's call for the game's own id alone, and the
    /// platform's call asks the system for that id.
    fn lets_the_started_game_forward(
        launch_body: &str,
        grant_body: &str,
        platform_body: &str,
    ) -> bool {
        let start = "letgame=launch_with(folder,running,options,env,&start_game)?;";
        let grant = "#[cfg(windows)]letgame=with_foreground(game);";
        let (Some(started), Some(granted), Some(returned)) = (
            launch_body.find(start),
            launch_body.find(grant),
            launch_body.find("Ok(game)"),
        ) else {
            return false;
        };
        started < granted
            && granted < returned
            && launch_body.matches("with_foreground(").count() == 1
            && grant_body.starts_with("letpid=game.id();")
            && grant_body.matches("allow_foreground(").count() == 1
            && grant_body.contains("||platform::allow_foreground(pid),")
            && platform_body.starts_with("ifunsafe{AllowSetForegroundWindow(pid)}")
    }

    #[test]
    fn the_started_game_may_take_the_foreground() {
        let launch_body = body_of(include_str!("launch.rs"), "pub fn launch(");
        let grant_body = body_of(
            include_str!("launch.rs"),
            "fn with_foreground(mut game: GameProcess) -> GameProcess",
        );
        let platform_body = body_of(
            include_str!("platform/windows.rs"),
            "pub(crate) fn allow_foreground(pid: u32) -> ForegroundGrant",
        );
        assert!(
            lets_the_started_game_forward(&launch_body, &grant_body, &platform_body),
            "{launch_body}
{grant_body}
{platform_body}"
        );
        // Each of these would leave the game behind, or hand the right to another process.
        let grant = "#[cfg(windows)]letgame=with_foreground(game);";
        for (launch_changed, grant_changed, platform_changed) in [
            (
                launch_body.replacen(grant, "", 1),
                grant_body.clone(),
                platform_body.clone(),
            ),
            (
                format!("{grant}{}", launch_body.replacen(grant, "", 1)),
                grant_body.clone(),
                platform_body.clone(),
            ),
            (
                launch_body.replacen(grant, &format!("{grant}{grant}"), 1),
                grant_body.clone(),
                platform_body.clone(),
            ),
            (
                launch_body.clone(),
                grant_body.replacen("game.id()", "std::process::id()", 1),
                platform_body.clone(),
            ),
            (
                launch_body.clone(),
                grant_body.replacen("allow_foreground(pid)", "allow_foreground(0)", 1),
                platform_body.clone(),
            ),
            (
                launch_body.clone(),
                grant_body.clone(),
                platform_body.replacen("(pid)", "(ASFW_ANY)", 1),
            ),
            (launch_body.clone(), grant_body.clone(), String::new()),
        ] {
            assert!(
                !lets_the_started_game_forward(&launch_changed, &grant_changed, &platform_changed),
                "accepted: {launch_changed}
{grant_changed}
{platform_changed}"
            );
        }
    }

    #[test]
    fn the_foreground_is_asked_for_until_the_system_knows_the_game() {
        use std::cell::Cell;
        use std::collections::VecDeque;
        use std::time::Instant;

        use super::{ForegroundGrant, grant_foreground};

        // The answers given in turn, then "not yet known" for good; whether the game has ended
        // from which ask on; the answer the grant ends with; and how many times it asked.
        let long = Duration::from_secs(60);
        let cases = [
            (
                vec![
                    ForegroundGrant::NotYetKnown,
                    ForegroundGrant::NotYetKnown,
                    ForegroundGrant::Granted,
                ],
                None,
                ForegroundGrant::Granted,
                3,
            ),
            (
                vec![ForegroundGrant::NotYetKnown, ForegroundGrant::Refused],
                None,
                ForegroundGrant::Refused,
                2,
            ),
            (
                vec![ForegroundGrant::Granted],
                Some(1),
                ForegroundGrant::Granted,
                1,
            ),
            (
                vec![ForegroundGrant::Refused],
                None,
                ForegroundGrant::Refused,
                1,
            ),
            (vec![], Some(2), ForegroundGrant::NotYetKnown, 2),
        ];
        for (answers, ended_from, expected, asks) in cases {
            let what = format!("{answers:?}, ended from {ended_from:?}");
            let mut answers = VecDeque::from(answers);
            let asked = Cell::new(0_usize);
            let answer = grant_foreground(
                || {
                    asked.set(asked.get() + 1);
                    answers.pop_front().unwrap_or(ForegroundGrant::NotYetKnown)
                },
                || ended_from.is_some_and(|from| asked.get() >= from),
                long,
                Duration::ZERO,
            );
            assert_eq!(answer, expected, "{what}");
            assert_eq!(asked.get(), asks, "{what}");
        }

        // A game the system never comes to know is asked about until the wait has passed, and no
        // longer.
        let wait = Duration::from_millis(50);
        let asked = Cell::new(0_usize);
        let begun = Instant::now();
        let answer = grant_foreground(
            || {
                asked.set(asked.get() + 1);
                ForegroundGrant::NotYetKnown
            },
            || false,
            wait,
            Duration::from_millis(1),
        );
        let waited = begun.elapsed();
        assert_eq!(answer, ForegroundGrant::NotYetKnown);
        assert!(asked.get() > 1, "{}", asked.get());
        assert!(waited >= wait && waited < wait * 20, "{waited:?}");
    }

    #[test]
    fn a_missing_program_is_refused_before_anything_starts() {
        let installed = Installed::new();
        // A folder in the executable's place, then nothing there.
        retry_locked(|| fs::remove_file(&installed.executable)).unwrap();
        fs::create_dir(&installed.executable).unwrap();
        for what in ["a folder", "nothing"] {
            match launch(&installed.folder, &running(), &CAPTURED, &[]).map(TestGame::from) {
                Err(LaunchError::Missing { executable }) => {
                    assert_eq!(executable, installed.executable, "{what}");
                }
                other => panic!("{what}: {other:?}"),
            }
            fs::remove_dir(&installed.executable).ok();
        }
        // An installation that cannot be read: its receipt gone.
        fs::remove_file(installed.folder.state_dir().join(RECEIPT_FILE)).unwrap();
        match launch(&installed.folder, &running(), &CAPTURED, &[]).map(TestGame::from) {
            Err(error @ LaunchError::Receipt(ReceiptError::Unreadable { .. })) => {
                assert_eq!(error.rule(), "unreadable");
            }
            other => panic!("{other:?}"),
        }
        // Nothing was made: no log, nor a folder for one.
        assert!(!installed.logs().exists());
        assert!(!installed.record.exists());
    }

    #[test]
    fn a_log_that_cannot_be_made_leaves_the_game_without_one() {
        // A file with the logs folder's name, and a link there to a folder elsewhere, which is
        // never written through.
        let file = Installed::new();
        fs::write(file.logs(), b"not a folder").unwrap();
        let game = file.play();
        assert_eq!(game.log, None);
        ended_well(game);
        assert_eq!(file.recorded().args.len(), 1);
        assert_eq!(fs::read(file.logs()).unwrap(), b"not a folder");

        let linked = Installed::new();
        let elsewhere = linked.dir.path().join("elsewhere");
        fs::create_dir(&elsewhere).unwrap();
        link_folder(&linked.logs(), &elsewhere).unwrap();
        let game = linked.play();
        assert_eq!(game.log, None);
        ended_well(game);
        assert!(linked.record.exists());
        assert!(folder_names(&elsewhere).unwrap().is_empty());
    }

    /// Fills `logs` with enough old game logs that another log would prune one.
    fn old_logs(logs: &Path) {
        fs::create_dir_all(logs).unwrap();
        for day in 1..=GAME_LOGS_KEPT {
            let name = format!("game-202001{day:02}T000000Z.log");
            fs::write(logs.join(&name), name).unwrap();
        }
    }

    #[test]
    fn pruning_never_follows_a_replaced_folder() {
        for ancestor in [false, true] {
            for after_listing in [false, true] {
                let dir = tempfile::tempdir().unwrap();
                let state = dir.path().join("state");
                let logs = state.join(LOGS_DIR);
                old_logs(&logs);
                let kept = logs.join("game-20261202T153045Z.log");
                fs::write(&kept, b"kept").unwrap();
                let elsewhere = dir.path().join("elsewhere");
                let outside_logs = if ancestor {
                    elsewhere.join(LOGS_DIR)
                } else {
                    elsewhere.clone()
                };
                old_logs(&outside_logs);
                let before = snapshot(&elsewhere).unwrap();
                let replace = || {
                    let replaced = if ancestor { &state } else { &logs };
                    fs::rename(replaced, dir.path().join("moved")).unwrap();
                    link_folder(replaced, &elsewhere).unwrap();
                };
                if after_listing {
                    prune_logs_with(&kept, &replace);
                } else {
                    replace();
                    prune_logs_with(&kept, &|| panic!("a linked logs path was listed"));
                }
                assert_eq!(
                    snapshot(&elsewhere).unwrap(),
                    before,
                    "ancestor: {ancestor}, after listing: {after_listing}"
                );
            }
        }
    }

    #[test]
    fn a_failed_start_never_removes_a_log_through_a_replaced_folder() {
        for ancestor in [false, true] {
            let installed = Installed::new();
            let elsewhere = installed.dir.path().join("elsewhere");
            let outside_logs = if ancestor {
                elsewhere.join(LOGS_DIR)
            } else {
                elsewhere.clone()
            };
            fs::create_dir_all(&outside_logs).unwrap();
            let failed = launch_with(
                &installed.folder,
                &running(),
                &CAPTURED,
                &[],
                &|command, _| {
                    let names = folder_names(&installed.logs()).unwrap();
                    assert_eq!(names.len(), 1);
                    let name = &names[0];
                    assert!(is_game_log(OsStr::new(name)));
                    fs::write(outside_logs.join(name), b"belongs elsewhere").unwrap();
                    // Release the prepared stream handles before moving the folder on Windows.
                    command.stdout(Stdio::null()).stderr(Stdio::null());
                    let replaced = if ancestor {
                        installed.folder.state_dir()
                    } else {
                        installed.logs()
                    };
                    fs::rename(&replaced, installed.dir.path().join("moved")).unwrap();
                    link_folder(&replaced, &elsewhere).unwrap();
                    Err(io::Error::other("synthetic start refusal"))
                },
            )
            .map(TestGame::from);
            assert!(matches!(failed, Err(LaunchError::Start(_))));
            let names = folder_names(&outside_logs).unwrap();
            assert_eq!(names.len(), 1, "ancestor: {ancestor}");
            assert_eq!(
                fs::read(outside_logs.join(&names[0])).unwrap(),
                b"belongs elsewhere",
                "ancestor: {ancestor}"
            );
            assert!(!installed.record.exists());
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn no_descriptor_past_the_streams_reaches_the_game() {
        let installed = Installed::new();
        // A descriptor without close-on-exec, as a library that opens a file without the flag
        // leaves one, which every program std starts inherits.
        let held = fs::File::create(installed.dir.path().join("held.txt")).unwrap();
        let leaked = crate::platform::leak_descriptor(&held).unwrap();
        ended_well(installed.play());
        drop(leaked);
        assert_eq!(installed.recorded().descriptors, Some(vec![0, 1, 2]));
    }

    /// The process group of the process whose `stat` file, under `/proc`, is at `stat`: its fifth
    /// field, the third after the name, which ends at the last parenthesis and may hold spaces.
    #[cfg(target_os = "linux")]
    fn process_group(stat: &Path) -> u32 {
        let text = fs::read_to_string(stat).unwrap();
        let after_name = &text[text.rfind(')').unwrap() + 1..];
        after_name
            .split_whitespace()
            .nth(2)
            .unwrap()
            .parse()
            .unwrap()
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn the_game_has_its_own_process_group() {
        let installed = Installed::new();
        let game = installed.play();
        let pid = game.id();
        // Read before the game is waited for, so that its process stays to be looked at even
        // once it has ended.
        let group = process_group(&Path::new("/proc").join(pid.to_string()).join("stat"));
        let own = process_group(Path::new("/proc/self/stat"));
        ended_well(game);
        assert_eq!(group, pid);
        assert_ne!(group, own);
    }

    /// The game starts in a child of this program started in the system's default error mode,
    /// as a launcher started from Explorer is.
    #[cfg(windows)]
    #[test]
    fn the_error_mode_is_the_system_default() {
        crate::default_error_mode::run_in_default_error_mode(LAUNCHING_TEST, ERROR_MODE_CHILD);
    }

    /// The child's part of `the_error_mode_is_the_system_default`.
    #[cfg(windows)]
    #[test]
    fn launching_from_the_default_error_mode() {
        use std::os::windows::process::CommandExt;
        use std::process::{Command, Stdio};

        use windows_sys::Win32::System::Diagnostics::Debug::{
            SEM_FAILCRITICALERRORS, SEM_NOGPFAULTERRORBOX,
        };
        use windows_sys::Win32::System::Threading::CREATE_NO_WINDOW;

        use crate::default_error_mode::{ERROR_MODE_CHECKED, started_in_default_error_mode};
        use crate::platform::{error_mode, fail_critical_errors};

        let Some(started) = started_in_default_error_mode(ERROR_MODE_CHILD) else {
            return;
        };
        // The launcher fails critical errors once it has probed a game.
        fail_critical_errors();
        let launcher = error_mode();
        assert_ne!(launcher & SEM_FAILCRITICALERRORS, 0);
        let installed = Installed::new();
        let environment = StandInAsk::recording(&installed.record)
            .environment(own_environment_without(&[ERROR_MODE_CHILD]));
        let recorded_mode = |installed: &Installed| {
            installed.recorded().extra[crate::STAND_IN_ERROR_MODE]
                .as_u64()
                .unwrap()
        };
        // A program started as std starts one takes the launcher's mode.
        let plain = TestChild::spawn(
            Command::new(&installed.executable)
                .current_dir(installed.folder.root())
                .env_clear()
                .envs(environment.iter().map(|(name, value)| (name, value)))
                .creation_flags(CREATE_NO_WINDOW)
                .stdin(Stdio::null())
                .stdout(Stdio::null())
                .stderr(Stdio::null()),
        )
        .unwrap()
        .wait()
        .unwrap();
        assert!(plain.success(), "{plain}");
        assert_eq!(recorded_mode(&installed), u64::from(launcher));
        // The game takes the system's default, which this program started in before it refused
        // fault dialogs for itself: nothing of the launcher's mode.
        fs::remove_file(&installed.record).unwrap();
        ended_well(installed.launch(&environment));
        let default = started & !SEM_NOGPFAULTERRORBOX;
        assert_eq!(recorded_mode(&installed), u64::from(default));
        drop(installed);
        std::process::exit(ERROR_MODE_CHECKED);
    }

    #[cfg(windows)]
    #[test]
    fn the_game_starts_out_of_the_launchers_groups() {
        use windows_sys::Win32::System::Threading::{
            CREATE_BREAKAWAY_FROM_JOB, CREATE_DEFAULT_ERROR_MODE, CREATE_NEW_PROCESS_GROUP,
            CREATE_NO_WINDOW,
        };

        use super::game_flags;

        let always = CREATE_NEW_PROCESS_GROUP | CREATE_DEFAULT_ERROR_MODE;
        // Its own process group and the default error mode always; no console window while its
        // output is captured; out of the launcher's job unless the job forbids it.
        assert_eq!(
            game_flags(true, true),
            always | CREATE_NO_WINDOW | CREATE_BREAKAWAY_FROM_JOB
        );
        assert_eq!(game_flags(true, false), always | CREATE_NO_WINDOW);
        assert_eq!(game_flags(false, true), always | CREATE_BREAKAWAY_FROM_JOB);
        assert_eq!(game_flags(false, false), always);
    }

    #[test]
    fn log_names_tell_their_time_and_count() {
        // 2026-12-02T15:30:45Z.
        let time = UNIX_EPOCH + Duration::from_secs(1_796_225_445);
        assert_eq!(utc_text(time), "2026-12-02T15:30:45Z");
        let stamp = log_stamp(time);
        assert_eq!(stamp, "20261202T153045Z");
        assert_eq!(
            utc_text_of_stamp(&stamp).as_deref(),
            Some("2026-12-02T15:30:45Z")
        );
        assert_eq!(game_log_name(&stamp, 0), "game-20261202T153045Z.log");
        assert_eq!(game_log_name(&stamp, 12), "game-20261202T153045Z-12.log");
        // A later time, or a later count in the same second, stands after.
        let order = |name: &str| game_log_order(OsStr::new(name)).unwrap();
        let mut names = [
            "game-20261202T153046Z.log",
            "game-20261202T153045Z-10.log",
            "game-20261202T153045Z-2.log",
            "game-20261202T153045Z.log",
            "game-20251231T235959Z-99.log",
        ];
        names.sort_by_key(|name| order(name));
        assert_eq!(
            names,
            [
                "game-20251231T235959Z-99.log",
                "game-20261202T153045Z.log",
                "game-20261202T153045Z-2.log",
                "game-20261202T153045Z-10.log",
                "game-20261202T153046Z.log",
            ]
        );
        let last = game_log_name(&stamp, MAX_LOGS_PER_SECOND - 1);
        assert!(is_game_log(OsStr::new(&last)), "{last}");
        // What no game log is named.
        for name in [
            "",
            "game-.log",
            "game-20261202T153045Z",
            "game-20261202T153045Z.txt",
            "Game-20261202T153045Z.log",
            "launcher-2026-12-02.log",
            "game-2026-12-02T15:30:45Z.log",
            "game-20261202t153045z.log",
            "game-20261202T153045Z-0.log",
            "game-20261202T153045Z-01.log",
            "game-20261202T153045Z-.log",
            "game-20261202T153045Z-+1.log",
            game_log_name(&stamp, MAX_LOGS_PER_SECOND).as_str(),
            "game-20261202T153045Z-1-1.log",
            "game-20260230T000000Z.log",
            "game-20261202T246000Z.log",
            "game-20261202T153045Z\u{e9}.log",
            "game-2026120\u{e9}T15304Z.log",
        ] {
            assert!(!is_game_log(OsStr::new(name)), "{name:?}");
        }
    }

    #[test]
    fn launch_errors_say_what_failed() {
        let executable = Path::new("install").join(this_platform().executable());
        let shown = executable.display();
        let denied = || io::Error::new(io::ErrorKind::PermissionDenied, "denied");
        for (error, text, rule) in [
            (
                LaunchError::Missing {
                    executable: executable.clone(),
                },
                format!("The game's program is missing: {shown}"),
                "missing",
            ),
            (
                LaunchError::Start(denied()),
                "The game did not start: denied".to_owned(),
                "start",
            ),
            (
                LaunchError::Receipt(ReceiptError::Disagrees { field: "version" }),
                ReceiptError::Disagrees { field: "version" }.to_string(),
                "disagrees",
            ),
        ] {
            assert_eq!(error.to_string(), text);
            assert_eq!(error.rule(), rule, "{text}");
            match &error {
                LaunchError::Start(_) => {
                    assert_eq!(error.source().unwrap().to_string(), "denied");
                }
                _ => assert!(error.source().is_none(), "{text}"),
            }
        }
        assert!(size_of::<LaunchError>() <= MOST_ERROR_BYTES);
    }
}
