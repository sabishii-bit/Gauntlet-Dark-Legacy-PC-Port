//! The hand-over after an update that replaced the installed launcher. The launcher that ran the
//! update tells, by the file it runs and not by its name, whether it was the installed copy, and
//! whether to hand over: then it starts the copy now installed and leaves it the rest, never
//! waiting for it. The new copy, before anything else, waits for the launcher process the update
//! replaced to exit, so that it never takes that process for a running launcher of its own, ending
//! it at the limit only when it is a launcher; and it removes the installation's retired launcher
//! copies that no journal names, which a launcher still running from one keeps on Windows. An
//! update the launcher made by itself hands over the same way, to a copy that plays once it has
//! finished the hand-over. An installation's launcher copy is also started on its own, with
//! nothing to wait for, when a player opens the launcher an installation holds rather than the one
//! running. A launcher the game handed a plain start to waits for the game in the same bounded
//! way, but never ends it, whatever file it runs.

use std::collections::BTreeSet;
use std::ffi::{OsStr, OsString};
use std::fs::{self, File};
use std::io;
use std::path::{Component, Path, PathBuf};
use std::process::{self, Command, Stdio};
use std::thread;
use std::time::{Duration, Instant};

use gdl_extract::Expansion;
use gdl_files::{
    FilesError, MAX_JSON_LEN, PENDING_SUFFIX, absolute_lexical, is_absent, no_links,
    read_json_bounded, strip_verbatim,
};
use gdl_release::{Platform, Version, launcher_asset, linux_member};
use serde_json::{Map, Value};

#[cfg(target_os = "linux")]
use crate::LAUNCHER_IDENTIFIER;
use crate::compat::{JOURNAL_SCHEMA, stamp_of};
use crate::expansions::{ExpansionJournal, journal_name};
use crate::folder::{InstallFolder, JOURNAL_DIR, LockError, STATE_DIR, names_in};
use crate::install::INSTALL_JOURNAL;
#[cfg(any(windows, target_os = "linux"))]
use crate::platform;
#[cfg(target_os = "linux")]
use crate::probe::{PROCESS_EXECUTABLE, PROCESSES};
use crate::receipt::installed_launcher_name;
use crate::recover::{RecoverError, jobs_left};
use crate::update::{UPDATE_JOURNAL, UpdateJournal, is_retired_launcher_name, retired_name};
#[cfg(target_os = "linux")]
use crate::window_copy::{COPY_FOLDER, MEMFD_NAME, is_copy_name};

/// How long the new copy waits for the launcher an update replaced to exit before it ends it, and
/// a launcher the game handed a plain start to waits for the game before it leaves it running.
pub const PREVIOUS_WAIT_LIMIT: Duration = Duration::from_secs(30);

/// How long a launcher ended at the limit is given to be gone.
pub const ENDED_WAIT_LIMIT: Duration = Duration::from_secs(5);

/// How long the new copy tries to remove each retired launcher copy before it leaves one still
/// held to the next start's sweep.
pub const RETIRED_DELETE_WINDOW: Duration = Duration::from_secs(2);

/// How often, within [`RETIRED_DELETE_WINDOW`], a retired copy that could not be removed is tried
/// again.
pub const RETIRED_DELETE_INTERVAL: Duration = Duration::from_millis(50);

/// The option that starts a launcher as the new copy of a hand-over, followed by the id of the
/// process it waits for.
pub const AFTER_UPDATE_OPTION: &str = "--after-update";

/// Waits for the launcher opening this copy, without treating the start as an update.
pub const AFTER_LAUNCHER_OPTION: &str = "--after-launcher";

/// The option a plain start of the game hands to the launcher, followed by the id of the game's
/// process, which the launcher waits for before it checks for an update and plays.
pub const AFTER_GAME_OPTION: &str = "--after-game";

/// The option that starts a launcher as the new copy of an automatic update's hand-over, followed
/// by the id of the process it waits for; the copy then plays.
pub const PLAY_AFTER_UPDATE_OPTION: &str = "--play-after-update";

/// The exit code a launcher ended at the limit is given on Windows.
#[cfg(windows)]
const ENDED_EXIT_CODE: u32 = 1;

/// What Linux puts after the path of the file a process runs once that file was removed.
#[cfg(target_os = "linux")]
const DELETED_SUFFIX: &str = " (deleted)";

#[cfg(target_os = "linux")]
const MEMFD_IMAGE_PREFIX: &str = "/memfd:";

/// The folder in [`PROCESSES`] of the process that looks into it.
#[cfg(target_os = "linux")]
const OWN_PROCESS: &str = "self";

/// The file in a process's folder that holds its status line.
#[cfg(target_os = "linux")]
const PROCESS_STAT: &str = "stat";

/// The field of the status line that holds when the process started, in clock ticks since the
/// system started, counted from 1 as proc_pid_stat(5) counts them.
#[cfg(target_os = "linux")]
const START_TIME_FIELD: usize = 22;

/// The first field of the status line after the command's name, which is the second.
#[cfg(target_os = "linux")]
const FIRST_FIELD_AFTER_NAME: usize = 3;

/// What became of the process a launcher waited for: the launcher an update replaced, or the game
/// that handed its start over.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Previous {
    /// No process has its id: it exited, and nothing holds it any longer.
    Gone,
    /// It is not known to have started before this one, and still runs: it may have taken the id
    /// after the process waited for exited, so it was not waited for.
    Newer,
    /// It had exited when it was looked at, or exited within the limit.
    Exited {
        /// How long it was waited for.
        waited: Duration,
    },
    /// It still ran at the limit, was a launcher, and was ended.
    Ended,
    /// It still ran at the limit, and was left running.
    Lingering(Linger),
    /// Whether it runs cannot be told on this system, and it was not waited for.
    Unknown,
}

/// Why a process still running at the limit was left running.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Linger {
    /// The file it runs is not known to be a launcher's, or was not asked about, as a wait for the
    /// game never asks: a program of the player's is never ended.
    NotALauncher,
    /// The system would not let it be ended.
    NoRight,
}

pub fn wait_for_previous(pid: u32, limit: Duration, root: &Path) -> io::Result<Previous> {
    previous(pid, limit, OwnStart::ThisProcess, Ending::LauncherOf(root))
}

/// Waits up to [`PREVIOUS_WAIT_LIMIT`] for process `pid`, the game a plain start was handed over
/// by, to exit, as [`wait_for_previous`] waits, with the same checks that it started before this
/// one, but for one: a process created in this one's own clock tick counts as started before it,
/// since the game starts the launcher first thing, and the two may share a tick; this process
/// itself never does. It ends nothing: a process still running at the limit is left running,
/// whatever file it runs, and is [`Previous::Lingering`] with [`Linger::NotALauncher`], since what
/// it runs is never asked: the game is a program of the player's.
pub fn wait_game(pid: u32) -> io::Result<Previous> {
    wait_for_game(pid, PREVIOUS_WAIT_LIMIT)
}

/// [`wait_game`], up to `limit`.
fn wait_for_game(pid: u32, limit: Duration) -> io::Result<Previous> {
    previous(pid, limit, OwnStart::ThisProcess, Ending::Never)
}

/// What a wait does with a process that still runs at its limit.
#[derive(Clone, Copy, Debug)]
enum Ending<'a> {
    LauncherOf(&'a Path),
    /// Leaves it running, whatever file it runs, as a launcher leaves the game it waits for.
    Never,
}

impl Ending<'_> {
    /// Whether a wait that does this with the process `pid` counts one created in the waiter's
    /// own clock tick as started before the waiter: only a wait that never ends what it waits
    /// for, the game's, for a process that is not the waiter itself.
    fn counts_ties(self, pid: u32) -> bool {
        matches!(self, Ending::Never) && pid != std::process::id()
    }
}

/// The start time a wait compares its target's with.
#[derive(Clone, Copy, Debug)]
enum OwnStart {
    /// This process's own, as every launcher's wait compares it.
    ThisProcess,
    /// The target's own, for a test of a waiter started within its target's clock tick.
    #[cfg(test)]
    TargetsTick,
}

/// [`wait_for_previous`] and [`wait_game`] on Windows: OpenProcess, GetProcessTimes,
/// WaitForSingleObject, and at the limit, when `ending` may end a launcher,
/// QueryFullProcessImageNameW and TerminateProcess.
#[cfg(windows)]
fn previous(
    pid: u32,
    limit: Duration,
    own_start: OwnStart,
    ending: Ending<'_>,
) -> io::Result<Previous> {
    // A wait that never ends what it waits for asks no right to end it.
    let to_end = matches!(ending, Ending::LauncherOf(_));
    let process = match platform::open_process(pid, to_end)? {
        platform::OpenedProcess::Open(process) => process,
        platform::OpenedProcess::Gone => return Ok(Previous::Gone),
    };
    let target = platform::process_created(&process)?;
    let own = match own_start {
        OwnStart::ThisProcess => platform::own_process_created()?,
        #[cfg(test)]
        OwnStart::TargetsTick => target,
    };
    let precedes = counts_before(target, own, ending.counts_ties(pid));
    let exited = !precedes && platform::wait_process(&process, Duration::ZERO)?;
    if let Some(answer) = unwaited(precedes, exited) {
        return Ok(answer);
    }
    let begun = Instant::now();
    if platform::wait_process(&process, limit)? {
        return Ok(Previous::Exited {
            waited: begun.elapsed(),
        });
    }
    let Ending::LauncherOf(root) = ending else {
        return Ok(Previous::Lingering(Linger::NotALauncher));
    };
    // An image the system will not name is not known to be a launcher's.
    let is_launcher = platform::process_image(&process).is_ok_and(|image| {
        Platform::of_this_build().is_some_and(|platform| {
            is_launcher_image(&image_in_full(&image), &in_full(root), platform)
        })
    });
    if let Err(why) = at_the_limit(is_launcher, process.can_end()) {
        return Ok(Previous::Lingering(why));
    }
    if let Err(refused) = platform::end_process(&process, ENDED_EXIT_CODE) {
        // A process that exited just as the limit came can no longer be ended.
        return if platform::wait_process(&process, Duration::ZERO)? {
            Ok(Previous::Exited {
                waited: begun.elapsed(),
            })
        } else {
            Err(refused)
        };
    }
    if platform::wait_process(&process, ENDED_WAIT_LIMIT)? {
        Ok(Previous::Ended)
    } else {
        Err(not_ended())
    }
}

/// [`wait_for_previous`] and [`wait_game`] on Linux: pidfd_open, whether the process is this one's
/// parent and otherwise the start times in `/proc`, poll, and at the limit, when `ending` may end
/// a launcher, the file `/proc` names and pidfd_send_signal.
#[cfg(target_os = "linux")]
fn previous(
    pid: u32,
    limit: Duration,
    own_start: OwnStart,
    ending: Ending<'_>,
) -> io::Result<Previous> {
    let pidfd = match platform::pidfd_open(pid)? {
        platform::OpenedPid::Open(pidfd) => pidfd,
        platform::OpenedPid::Gone => return Ok(Previous::Gone),
        platform::OpenedPid::Unsupported => return Ok(Previous::Unknown),
    };
    // A current parent has held its id since before this process started, so the pidfd names it.
    let is_parent = std::os::unix::process::parent_id() == pid;
    let process = Path::new(PROCESSES).join(pid.to_string());
    let times = if is_parent {
        None
    } else {
        let target = match start_time_at(&process) {
            Ok(target) => target,
            // Reaped since it was opened.
            Err(error) if is_absent(&error) || error.raw_os_error() == Some(libc::ESRCH) => {
                return Ok(Previous::Gone);
            }
            Err(error) => return Err(error),
        };
        let own = match own_start {
            OwnStart::ThisProcess => start_time_at(&Path::new(PROCESSES).join(OWN_PROCESS))?,
            #[cfg(test)]
            OwnStart::TargetsTick => target,
        };
        Some((target, own))
    };
    let precedes = precedes_waiter(is_parent, times, ending.counts_ties(pid));
    // Asked only after the parent check, which a launcher fails only once it has begun to exit, so
    // that one which exited unreaped before this process looked, in this process's own tick, is
    // told as exited, not as newer.
    let exited = !precedes && platform::pidfd_wait(&pidfd, Duration::ZERO)?;
    if let Some(answer) = unwaited(precedes, exited) {
        return Ok(answer);
    }
    let begun = Instant::now();
    if platform::pidfd_wait(&pidfd, limit)? {
        return Ok(Previous::Exited {
            waited: begun.elapsed(),
        });
    }
    let Ending::LauncherOf(root) = ending else {
        return Ok(Previous::Lingering(Linger::NotALauncher));
    };
    // Still running, so the id is still this process's. A file Linux will not name, as it will not
    // for another account's process, is not known to be a launcher's.
    let is_launcher = fs::read_link(process.join(PROCESS_EXECUTABLE)).is_ok_and(|image| {
        Platform::of_this_build().is_some_and(|platform| is_launcher_image(&image, root, platform))
    });
    if let Err(why) = at_the_limit(is_launcher, true) {
        return Ok(Previous::Lingering(why));
    }
    if let Err(refused) = platform::pidfd_kill(&pidfd) {
        return match refused.raw_os_error() {
            Some(libc::EPERM) => Ok(Previous::Lingering(Linger::NoRight)),
            // A process that exited just as the limit came can no longer be signalled.
            Some(libc::ESRCH) => Ok(Previous::Exited {
                waited: begun.elapsed(),
            }),
            _ => Err(refused),
        };
    }
    if platform::pidfd_wait(&pidfd, ENDED_WAIT_LIMIT)? {
        Ok(Previous::Ended)
    } else {
        Err(not_ended())
    }
}

/// [`wait_for_previous`] and [`wait_game`] on a system that cannot be asked whether a process
/// runs.
#[cfg(not(any(windows, target_os = "linux")))]
fn previous(_: u32, _: Duration, _: OwnStart, _: Ending<'_>) -> io::Result<Previous> {
    Ok(Previous::Unknown)
}

/// The error of a launcher that was ended but was not gone within [`ENDED_WAIT_LIMIT`].
#[cfg(any(windows, target_os = "linux"))]
fn not_ended() -> io::Error {
    io::Error::new(
        io::ErrorKind::TimedOut,
        "the previous launcher was ended but did not exit",
    )
}

/// `path` with its names given in full, as the system holds them, so that a short alias compares as
/// the name it stands for; as it is when the system cannot look at it.
#[cfg(windows)]
fn in_full(path: &Path) -> PathBuf {
    platform::long_path(path).unwrap_or_else(|_| path.to_path_buf())
}

/// The file a process runs, `image`, with its folder's names given in full: the file itself may
/// have been renamed since the process started, and the name the system gives may be the old one.
#[cfg(windows)]
fn image_in_full(image: &Path) -> PathBuf {
    match (image.parent(), image.file_name()) {
        (Some(folder), Some(name)) => in_full(folder).join(name),
        _ => image.to_path_buf(),
    }
}

/// When the process whose folder in `/proc` is `process` started, in clock ticks since the system
/// started, from its status line.
#[cfg(target_os = "linux")]
fn start_time_at(process: &Path) -> io::Result<u64> {
    let stat = fs::read_to_string(process.join(PROCESS_STAT))?;
    start_time(&stat).ok_or_else(|| {
        io::Error::new(
            io::ErrorKind::InvalidData,
            format!("{} holds no start time", process.display()),
        )
    })
}

/// The start time a process's status line `stat` holds, as its [`START_TIME_FIELD`]: the fields are
/// counted from the last `)`, which ends the command's name, since the name may hold spaces and
/// brackets of its own.
#[cfg(target_os = "linux")]
fn start_time(stat: &str) -> Option<u64> {
    let (_, after_name) = stat.rsplit_once(')')?;
    after_name
        .split_ascii_whitespace()
        .nth(START_TIME_FIELD - FIRST_FIELD_AFTER_NAME)?
        .parse()
        .ok()
}

/// Whether a process created at `target` was started strictly before one created at `own`.
pub(crate) fn started_before(target: u64, own: u64) -> bool {
    target < own
}

/// Whether a process created at `target` counts as started before the waiter, created at `own`:
/// strictly before it, or in the same clock tick when `ties` count.
#[cfg(any(windows, target_os = "linux"))]
fn counts_before(target: u64, own: u64, ties: bool) -> bool {
    started_before(target, own) || (ties && target == own)
}

/// Whether the target is known to precede the waiter, from parenthood or their start times, a
/// target in the waiter's own tick counting when `ties` do.
#[cfg(target_os = "linux")]
fn precedes_waiter(is_parent: bool, times: Option<(u64, u64)>, ties: bool) -> bool {
    is_parent || times.is_some_and(|(target, own)| counts_before(target, own, ties))
}

/// What a wait answers at once for a target it opened, from whether the target is known to have
/// started before the waiter and whether it has already exited: nothing when it is to be waited
/// for. One not known to precede the waiter may hold an id the launcher left, and is never waited
/// for or ended: [`Previous::Exited`] when it has exited, whichever process it was, since the
/// launcher then has too, and [`Previous::Newer`] while it runs.
#[cfg(any(windows, target_os = "linux"))]
fn unwaited(precedes: bool, exited: bool) -> Option<Previous> {
    match (precedes, exited) {
        (true, _) => None,
        (false, true) => Some(Previous::Exited {
            waited: Duration::ZERO,
        }),
        (false, false) => Some(Previous::Newer),
    }
}

/// What the wait does at its limit: end the process, when it is a launcher and may be ended, or
/// leave it and say why.
pub(crate) fn at_the_limit(is_launcher: bool, can_end: bool) -> Result<(), Linger> {
    if !is_launcher {
        Err(Linger::NotALauncher)
    } else if !can_end {
        Err(Linger::NoRight)
    } else {
        Ok(())
    }
}

pub(crate) fn is_launcher_image(image: &Path, root: &Path, platform: Platform) -> bool {
    let image = strip_verbatim(image);
    #[cfg(target_os = "linux")]
    let image = drop_deleted(image);
    let root = strip_verbatim(root);
    #[cfg(target_os = "linux")]
    if platform == Platform::LinuxX64 && is_window_copy(&image, &root) {
        return true;
    }
    let (Some(folder), Some(name)) = (image.parent(), image.file_name()) else {
        return false;
    };
    let Some(name) = name.to_str() else {
        return false;
    };
    (same_path(folder, &root) && same_name(name, installed_launcher_name(platform)))
        || (same_path(folder, &root.join(STATE_DIR)) && is_retired_copy(name, platform))
        || is_release_launcher(name, platform)
}

/// `image` without the suffix Linux puts after a removed file's path.
#[cfg(target_os = "linux")]
fn drop_deleted(image: PathBuf) -> PathBuf {
    use std::ffi::OsString;
    use std::os::unix::ffi::{OsStrExt, OsStringExt};

    match image
        .as_os_str()
        .as_bytes()
        .strip_suffix(DELETED_SUFFIX.as_bytes())
    {
        Some(kept) => PathBuf::from(OsString::from_vec(kept.to_vec())),
        None => image,
    }
}

#[cfg(target_os = "linux")]
fn is_window_copy(image: &Path, root: &Path) -> bool {
    let memfd = image
        .to_str()
        .and_then(|text| text.strip_prefix(MEMFD_IMAGE_PREFIX));
    if memfd == Some(MEMFD_NAME) {
        return true;
    }
    let (Some(folder), Some(name)) = (image.parent(), image.file_name().and_then(OsStr::to_str))
    else {
        return false;
    };
    let identifier = Some(OsStr::new(LAUNCHER_IDENTIFIER));
    is_copy_name(name)
        && (same_path(folder, &root.join(STATE_DIR).join(COPY_FOLDER))
            || folder.file_name() == identifier
            || (folder.file_name() == Some(OsStr::new(COPY_FOLDER))
                && folder.parent().and_then(Path::file_name) == identifier))
}

/// Whether the paths `a` and `b` name the same entry by their names: the same components, each the
/// same name as [`same_name`] compares them.
fn same_path(a: &Path, b: &Path) -> bool {
    let (mut a, mut b) = (a.components(), b.components());
    loop {
        match (a.next(), b.next()) {
            (None, None) => return true,
            (Some(a), Some(b)) if same_component(a, b) => {}
            _ => return false,
        }
    }
}

/// Whether two components of a path are the same, as [`same_name`] compares names.
fn same_component(a: Component<'_>, b: Component<'_>) -> bool {
    same_name(a.as_os_str(), b.as_os_str())
}

/// Whether `a` and `b` are the same name: on Windows without regard to ASCII letter case, as its
/// file systems compare the names the launcher gives; elsewhere byte for byte.
fn same_name(a: impl AsRef<OsStr>, b: impl AsRef<OsStr>) -> bool {
    let (a, b) = (a.as_ref(), b.as_ref());
    if cfg!(windows) {
        a.eq_ignore_ascii_case(b)
    } else {
        a == b
    }
}

/// `name` as a name is compared: in ASCII lower case on Windows, whose file systems ignore it.
fn folded(name: &str) -> String {
    if cfg!(windows) {
        name.to_ascii_lowercase()
    } else {
        name.to_owned()
    }
}

/// Whether `name`, directly in the state folder, is a retired launcher copy for `platform`, as an
/// update names one.
fn is_retired_copy(name: &str, platform: Platform) -> bool {
    is_retired_launcher_name(&folded(name), platform)
}

/// Whether `name` is the name of a release's launcher asset for `platform`, or of the Linux
/// archive's member, for a version that parses. The version follows the asset stem's dash, which
/// is the name's first, and ends at one of the dashes after it; each is tried, since a version may
/// hold dashes itself, and the name must then be the one the release's names give that version.
fn is_release_launcher(name: &str, platform: Platform) -> bool {
    let name = folded(name);
    let Some((_, versioned)) = name.split_once('-') else {
        return false;
    };
    versioned.match_indices('-').any(|(end, _)| {
        Version::parse(&versioned[..end]).is_ok_and(|version| {
            folded(&launcher_asset(&version, platform)) == name
                || folded(&linux_member(&version)) == name
        })
    })
}

/// What a sweep of the retired launcher copies did.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct RetiredSweep {
    /// The retired copies removed, in byte order.
    pub removed: Vec<String>,
    /// The retired copies left in place, in byte order: those a journal names, or may name when it
    /// cannot be read, and those still held when the window ended, as a launcher still running
    /// from one holds it on Windows.
    pub kept: Vec<String>,
    /// Whether another job held the installation's lock, so that nothing was looked at or removed.
    pub lock_busy: bool,
}

/// Removes the installation's retired launcher copies that no journal names, for the launcher of
/// version `running`, trying each for `window` every `interval`, under the lock when it is free
/// (`lock_busy` and nothing removed when it is not). A copy is removed only when it is a file
/// directly in the state folder whose name is one an update gives a launcher copy it moves aside,
/// for the platform this launcher is built for: anything else there, another job's retired file
/// among it, stays and is not told. An update's journal names its two retired copies, the installed
/// copy's and, were it taken back, the new one's; a fresh install's names none, nor does an
/// expansion's that reads as one, since an expansion's change moves only that expansion's names;
/// any other journal, or one that cannot be read, may name any, so then every copy stays. An
/// installation whose state a later launcher stamped, or whose receipt records a later release
/// than `running`, is refused as its recovery refuses it, with nothing removed. An installation
/// without a state folder has nothing to sweep.
pub fn sweep_retired(
    folder: &InstallFolder,
    running: &Version,
    window: Duration,
    interval: Duration,
) -> Result<RetiredSweep, RecoverError> {
    let mut sweep = RetiredSweep {
        removed: Vec::new(),
        kept: Vec::new(),
        lock_busy: false,
    };
    let Some(platform) = Platform::of_this_build() else {
        return Ok(sweep);
    };
    let _lock = match folder.lock() {
        Ok(lock) => lock,
        Err(LockError::Busy) => {
            sweep.lock_busy = true;
            return Ok(sweep);
        }
        Err(LockError::NoStateFolder { .. }) => return Ok(sweep),
        Err(error) => return Err(RecoverError::Lock(error)),
    };
    // A later launcher's state, and a receipt of a later release, close the installation to every
    // change, as the recovery's first look refuses them; the journals that look reads are judged
    // again below, by the copies they name.
    if let Err(refused @ (RecoverError::NewerLauncher | RecoverError::OlderLauncher { .. })) =
        jobs_left(folder, running)
    {
        return Err(refused);
    }
    let state = folder.state_dir();
    let claimed = Claimed::by_journals(&state, platform);
    let names = names_in(&state).map_err(|source| RecoverError::Io {
        path: state.clone(),
        source,
    })?;
    let mut kept = BTreeSet::new();
    let mut pending = BTreeSet::new();
    for name in names.into_iter().filter_map(|name| name.into_string().ok()) {
        if !is_retired_launcher_name(&name, platform)
            || !fs::symlink_metadata(state.join(&name)).is_ok_and(|entry| entry.is_file())
        {
            continue;
        }
        if claimed.claims(&name) {
            kept.insert(name);
        } else {
            pending.insert(name);
        }
    }
    let mut removed = BTreeSet::new();
    let begun = Instant::now();
    loop {
        pending.retain(|name| match fs::remove_file(state.join(name)) {
            Ok(()) => {
                removed.insert(name.clone());
                false
            }
            // Gone meanwhile, by another hand than this sweep's.
            Err(error) if is_absent(&error) => false,
            Err(_) => true,
        });
        let elapsed = begun.elapsed();
        if pending.is_empty() || elapsed >= window {
            break;
        }
        thread::sleep(interval.min(window - elapsed));
    }
    kept.extend(pending);
    sweep.removed = removed.into_iter().collect();
    sweep.kept = kept.into_iter().collect();
    Ok(sweep)
}

/// The retired launcher copies the journals in a state folder name.
enum Claimed {
    /// These names, and no other.
    Names(BTreeSet<String>),
    /// Any: a journal stands that cannot be read, or that this launcher cannot tell the names of.
    All,
}

impl Claimed {
    /// The retired launcher copies for `platform` that the journals in the state folder `state`
    /// name. A fresh install's journal names none, nor does an expansion's that reads as one, and
    /// a journal's pending file is no journal.
    fn by_journals(state: &Path, platform: Platform) -> Claimed {
        let journals = state.join(JOURNAL_DIR);
        let names = match fs::symlink_metadata(&journals) {
            Err(error) if is_absent(&error) => return Claimed::Names(BTreeSet::new()),
            Ok(entry) if entry.is_dir() => match names_in(&journals) {
                Ok(names) => names,
                Err(_) => return Claimed::All,
            },
            _ => return Claimed::All,
        };
        let mut claimed = BTreeSet::new();
        for name in names {
            let Some(name) = name.to_str() else {
                return Claimed::All;
            };
            if name.ends_with(PENDING_SUFFIX) || name == INSTALL_JOURNAL {
                continue;
            }
            let expansion = Expansion::ALL
                .into_iter()
                .find(|&expansion| journal_name(expansion) == name);
            if let Some(expansion) = expansion {
                if reads_as_expansion_journal(&journals.join(name), expansion) {
                    continue;
                }
                return Claimed::All;
            }
            if name != UPDATE_JOURNAL {
                return Claimed::All;
            }
            match update_claims(&journals.join(name), platform) {
                Some(names) => claimed.extend(names),
                None => return Claimed::All,
            }
        }
        Claimed::Names(claimed)
    }

    /// Whether `name` is claimed.
    fn claims(&self, name: &str) -> bool {
        match self {
            Claimed::Names(names) => names.contains(name),
            Claimed::All => true,
        }
    }
}

/// The retired launcher copies for `platform` that the update journal at `path` names: the
/// installed copy's, and the name the new copy is moved aside to when the update is taken back.
/// `None` when the journal cannot be read as one of this launcher's schema.
fn update_claims(path: &Path, platform: Platform) -> Option<[String; 2]> {
    let object: Map<String, Value> = read_json_bounded(path, MAX_JSON_LEN).ok()?;
    if stamp_of(&object).ok()?.schema > JOURNAL_SCHEMA {
        return None;
    }
    let journal = UpdateJournal::from_object(&object).ok()?;
    let new_copy = retired_name(&journal.to, &journal.staging, platform)?;
    Some([journal.retired, new_copy])
}

/// Whether the journal at `path` reads as one of this launcher's schema that holds to what a
/// change to `expansion` writes, as that expansion's recovery holds it: such a change moves only
/// the launcher's own names in the expansion's folder, through stagings and retired folders of
/// that expansion's, so it names no retired launcher copy.
fn reads_as_expansion_journal(path: &Path, expansion: Expansion) -> bool {
    let Ok(object) = read_json_bounded::<Map<String, Value>>(path, MAX_JSON_LEN) else {
        return false;
    };
    stamp_of(&object).is_ok_and(|stamp| stamp.schema <= JOURNAL_SCHEMA)
        && ExpansionJournal::from_object(&object, expansion).is_ok()
}

/// Whether `own`, the running launcher's file, is the installation's launcher copy at `root`, for
/// a launcher built for `platform`: told by the file, not its name, so that a file opened as the
/// launcher started is still told apart once an update has put another at that name. The entry
/// at the copy's name is looked at itself, never through a link there; an installation without a
/// launcher copy has none for the file to be.
pub fn is_installed_copy(own: &File, root: &Path, platform: Platform) -> io::Result<bool> {
    let copy = root.join(installed_launcher_name(platform));
    match is_same_file(own, &copy) {
        Err(error) if is_absent(&error) => Ok(false),
        answer => answer,
    }
}

/// Whether the entry at `path`, itself and not what a link there leads to, is the file `file` has
/// open, by the volume and file ids Windows gives.
#[cfg(windows)]
fn is_same_file(file: &File, path: &Path) -> io::Result<bool> {
    platform::is_same_file(file, path)
}

/// Whether the entry at `path`, itself and not what a link there leads to, is the file `file` has
/// open, by device and inode.
#[cfg(unix)]
fn is_same_file(file: &File, path: &Path) -> io::Result<bool> {
    use std::os::unix::fs::MetadataExt;

    let held = file.metadata()?;
    let entry = fs::symlink_metadata(path)?;
    Ok((held.dev(), held.ino()) == (entry.dev(), entry.ino()))
}

/// Whether a run that updated the installation to `installed` hands over to the launcher copy now
/// installed: when the running launcher was that copy before the update, since the copy at its
/// name is now another file, whatever its version; or when the running launcher is older than
/// what it installed, as a downloaded file that updated the installation from a newer release is.
pub fn hand_over_needed(was_installed_copy: bool, running: &Version, installed: &Version) -> bool {
    was_installed_copy || running < installed
}

/// Starts the launcher copy installed in the installation at `root`, for a launcher built for
/// `platform`, as the new copy of a hand-over: `<root>/<installed launcher> --after-update <the id
/// of this process>`, in `root`, with `env` as its whole environment when given and this
/// process's own otherwise, as [`handover_command`] starts it; and gives the id of the process it
/// started. It is never waited for: the caller goes on to exit, and the new copy waits for it.
pub fn hand_over(
    root: &Path,
    platform: Platform,
    env: Option<&[(OsString, OsString)]>,
) -> io::Result<u32> {
    start_waiting_copy(root, platform, AFTER_UPDATE_OPTION, env)
}

/// Starts the launcher copy installed in the installation at `root`, for a launcher built for
/// `platform`, as the new copy of an automatic update's hand-over, which plays once it has finished
/// it: `<root>/<installed launcher> --play-after-update <the id of this process>`, started as
/// [`hand_over`] starts its copy; and gives the id of the process it started, which is never
/// waited for.
pub fn hand_over_and_play(
    root: &Path,
    platform: Platform,
    env: Option<&[(OsString, OsString)]>,
) -> io::Result<u32> {
    start_waiting_copy(root, platform, PLAY_AFTER_UPDATE_OPTION, env)
}

/// Starts the launcher copy at the top of the installation at `root`, for a launcher built for
/// `platform`, with `option` and the id of this process after it, in `root` and with `env` as
/// [`handover_command`] starts it; and gives the id of the process it started.
fn start_waiting_copy(
    root: &Path,
    platform: Platform,
    option: &str,
    env: Option<&[(OsString, OsString)]>,
) -> io::Result<u32> {
    let root = absolute_lexical(root)?;
    let program = root.join(installed_launcher_name(platform));
    let args = [
        OsString::from(option),
        OsString::from(process::id().to_string()),
    ];
    let command = handover_command(&program, &root, &args, env)?;
    start_handover(command)
}

/// Starts a prepared hand-over command; tests retain the child through a thread-local starter.
fn start_handover(mut command: Command) -> io::Result<u32> {
    #[cfg(any(test, feature = "test-hooks"))]
    if let Some(start) = handover_start::take() {
        return start?(command);
    }
    let started = command.spawn()?;
    Ok(started.id())
}

/// Runs a test operation with one thread-local replacement for the actual hand-over spawn.
/// The replacement is cleared on return or unwinding; nested scopes are refused.
#[cfg(any(test, feature = "test-hooks"))]
pub fn with_handover_starter<T>(
    start: impl FnOnce(Command) -> io::Result<u32> + 'static,
    run: impl FnOnce() -> T,
) -> T {
    handover_start::with(start, run)
}

#[cfg(any(test, feature = "test-hooks"))]
mod handover_start {
    use std::cell::RefCell;
    use std::io;
    use std::process::Command;

    type Starter = Box<dyn FnOnce(Command) -> io::Result<u32>>;

    struct Slot {
        active: bool,
        start: Option<Starter>,
    }

    thread_local! {
        static STARTER: RefCell<Slot> = const { RefCell::new(Slot {
            active: false,
            start: None,
        }) };
    }

    /// Clears a starter even when the operation refuses or panics before using it.
    struct Scope;

    impl Drop for Scope {
        fn drop(&mut self) {
            let start = STARTER.with(|slot| {
                let mut slot = slot.borrow_mut();
                slot.active = false;
                slot.start.take()
            });
            drop(start);
        }
    }

    pub(super) fn with<T>(
        start: impl FnOnce(Command) -> io::Result<u32> + 'static,
        run: impl FnOnce() -> T,
    ) -> T {
        STARTER.with(|slot| {
            let mut slot = slot.borrow_mut();
            assert!(!slot.active, "a hand-over starter is already active");
            slot.active = true;
            slot.start = Some(Box::new(start));
        });
        let _scope = Scope;
        run()
    }

    pub(super) fn take() -> Option<io::Result<Starter>> {
        STARTER.with(|slot| {
            let mut slot = slot.borrow_mut();
            slot.active.then(|| {
                slot.start
                    .take()
                    .ok_or_else(|| io::Error::other("the hand-over starter was already used"))
            })
        })
    }
}

/// Starts the launcher copy installed in the installation at `root`, for a launcher built for
/// `platform`, on its own: `<root>/<installed launcher>` with no arguments, so that it waits for
/// nothing and opens as a launcher the player started, in `root`, with `env` as its whole
/// environment when given and this process's own otherwise, as [`handover_command`] starts it;
/// and gives the id of the process it started, which is never waited for. The copy must be a
/// regular file reached through no link, a link at any folder above it included: anything else is
/// refused before anything starts.
pub fn start_installed_launcher(
    root: &Path,
    platform: Platform,
    env: Option<&[(OsString, OsString)]>,
) -> io::Result<u32> {
    let started = installed_launcher_command(root, platform, &[], env)?.spawn()?;
    Ok(started.id())
}

/// Starts an offered installation's launcher while the caller still owns its single instance.
/// The copy waits for this process before opening normally, without an update's retired sweep.
pub fn hand_over_installed_launcher(
    root: &Path,
    platform: Platform,
    env: Option<&[(OsString, OsString)]>,
) -> io::Result<u32> {
    let args = [
        OsString::from(AFTER_LAUNCHER_OPTION),
        OsString::from(process::id().to_string()),
    ];
    start_handover(installed_launcher_command(root, platform, &args, env)?)
}

/// The command [`start_installed_launcher`] runs, once the copy it starts was found to be a regular
/// file reached through no link: refused with [`io::ErrorKind::InvalidInput`] at a link or at
/// anything but a regular file, and as the system answered where nothing is there or it could not
/// look.
fn installed_launcher_command(
    root: &Path,
    platform: Platform,
    args: &[OsString],
    env: Option<&[(OsString, OsString)]>,
) -> io::Result<Command> {
    let root = absolute_lexical(root)?;
    let program = root.join(installed_launcher_name(platform));
    no_links(&program).map_err(refused_copy)?;
    // Looked at itself, never through a link, which the check above has refused.
    let entry = fs::symlink_metadata(&program)
        .map_err(|error| io::Error::new(error.kind(), format!("{}: {error}", program.display())))?;
    if !entry.is_file() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            format!(
                "{}: a launcher copy is started only from a regular file",
                program.display()
            ),
        ));
    }
    handover_command(&program, &root, args, env)
}

/// The refusal of a launcher copy whose path the links check refused: a link is refused as an input
/// that is not taken, and a path the system would not let the check look at as the system answered.
fn refused_copy(error: FilesError) -> io::Error {
    let kind = match &error {
        FilesError::Io { source, .. } => source.kind(),
        _ => io::ErrorKind::InvalidInput,
    };
    io::Error::new(kind, error)
}

/// The command [`hand_over`], [`hand_over_and_play`] and [`start_installed_launcher`] run, for
/// `program` and `args`: by the program's absolute path, never through a shell, in `root`, with
/// nothing to read and both output streams this process's own, and with `env`, each variable a
/// name and its value, as its whole environment when given, else this process's environment as it
/// is; on Linux with no descriptor past the standard three, and on Windows with no console window
/// made, as [`handover_flags`] says. A program given by a relative path is refused, since which
/// folder it would be found from is not certain.
pub(crate) fn handover_command(
    program: &Path,
    root: &Path,
    args: &[OsString],
    env: Option<&[(OsString, OsString)]>,
) -> io::Result<Command> {
    if !program.is_absolute() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "a launcher handed over to is started by its absolute path",
        ));
    }
    let mut command = Command::new(program);
    command
        .args(args)
        .current_dir(root)
        .stdin(Stdio::null())
        .stdout(Stdio::inherit())
        .stderr(Stdio::inherit());
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;

        command.creation_flags(handover_flags(platform::has_console()));
    }
    #[cfg(target_os = "linux")]
    match env {
        Some(env) => platform::exec_directly_with_env(&mut command, env)?,
        None => platform::exec_directly(&mut command)?,
    }
    #[cfg(not(target_os = "linux"))]
    if let Some(env) = env {
        command
            .env_clear()
            .envs(env.iter().map(|(name, value)| (name, value)));
    }
    Ok(command)
}

/// The creation flags of a hand-over's child, when this process `has_console` or not: none when it
/// has one, which the child, a console program, then shares; CREATE_NO_WINDOW when it has none, as
/// a test's child or a window program has none, so that the child makes no console window.
#[cfg(windows)]
pub(crate) fn handover_flags(has_console: bool) -> u32 {
    use windows_sys::Win32::System::Threading::CREATE_NO_WINDOW;

    if has_console { 0 } else { CREATE_NO_WINDOW }
}

#[cfg(test)]
mod tests {
    use std::cell::RefCell;
    use std::collections::BTreeMap;
    use std::env;
    use std::ffi::OsString;
    use std::fs::{self, File};
    use std::io::{self, BufRead, BufReader, Read, Write};
    use std::path::{Path, PathBuf};
    use std::process::{Child, Command, ExitStatus, Stdio};
    use std::rc::Rc;
    use std::sync::mpsc::{self, Receiver, RecvTimeoutError};
    use std::thread;
    use std::time::{Duration, Instant};

    #[cfg(windows)]
    use gdl_files::strip_verbatim;
    use gdl_files::{FilesError, RETRY_INTERVAL, RETRY_WINDOW, retry_locked};
    use gdl_fixtures::{
        InstallFixture, RuntimeFiles, StandInAsk, StandInRecord, append_sections, link_folder,
        place_stand_in, pretty_json, symlink_file_where_allowed, tiny_elf, tiny_pe,
    };
    use gdl_release::{Platform, Version, launcher_asset, linux_member};
    use serde_json::{Value, json};
    use tempfile::TempDir;

    use super::{
        AFTER_LAUNCHER_OPTION, AFTER_UPDATE_OPTION, Linger, PLAY_AFTER_UPDATE_OPTION, Previous,
        RetiredSweep, at_the_limit, hand_over, hand_over_and_play, hand_over_installed_launcher,
        hand_over_needed, handover_command, installed_launcher_command, is_installed_copy,
        is_launcher_image, start_installed_launcher, started_before, sweep_retired, wait_for_game,
        wait_for_previous, wait_game, with_handover_starter,
    };
    use crate::LAUNCHER_IDENTIFIER;
    use crate::compat::{JOURNAL_SCHEMA, MIN_LAUNCHER};
    use crate::folder::{InstallFolder, JOURNAL_DIR, RECEIPT_FILE, STATE_DIR};
    use crate::probe::is_text_busy;
    use crate::receipt::installed_launcher_name;
    use crate::recover::RecoverError;
    use crate::sections::{RUNTIME_SECTION, Sections};
    use crate::test_platform::{other_platform, this_platform};
    use crate::update::{UPDATE_JOURNAL, UPDATE_STAGING_PREFIX};
    #[cfg(target_os = "linux")]
    use crate::window_copy::copy_places;

    /// The variable that makes a child of this test program print [`READY`] and then sleep for the
    /// milliseconds it holds. Unset, as in a run of the tests, [`handover_sleeper`] does nothing.
    const SLEEP: &str = "GDL_HANDOVER_SLEEP";

    /// The variable that makes a child of this test program wait for a previous launcher, as
    /// `<pid>:<limit in milliseconds>:<installation folder>`, and print what became of it after
    /// [`ANSWER`]. Unset, as in a run of the tests, [`handover_waiter`] does nothing.
    const WAIT: &str = "GDL_HANDOVER_WAIT";

    /// The test a sleeping child runs alone.
    const SLEEPER: &str = "handover::tests::handover_sleeper";

    /// The test a waiting child runs alone.
    const WAITER: &str = "handover::tests::handover_waiter";

    /// The variable that makes a child of this test program wait for a game, as `<pid>:<limit in
    /// milliseconds>`, and print what became of it after [`ANSWER`]. Unset, as in a run of the
    /// tests, [`handover_game_waiter`] does nothing.
    const GAME_WAIT: &str = "GDL_HANDOVER_GAME_WAIT";

    /// The test a child waiting for a game runs alone.
    const GAME_WAITER: &str = "handover::tests::handover_game_waiter";

    /// The variable that gives a waiting child's parent its installation folder.
    #[cfg(target_os = "linux")]
    const PARENT: &str = "GDL_HANDOVER_PARENT";

    /// The test that starts a waiter for itself and stays until its input releases it.
    #[cfg(target_os = "linux")]
    const PARENT_RUN: &str = "handover::tests::handover_parent";

    /// The variable that makes a child of this test program start a late waiter for itself and
    /// exit at once, as a recovery that hands over does, and gives the waiter's installation
    /// folder. Unset, as in a run of the tests, [`handover_quick_parent`] does nothing.
    #[cfg(any(windows, target_os = "linux"))]
    const QUICK_PARENT: &str = "GDL_HANDOVER_QUICK_PARENT";

    /// The test that starts a late waiter for itself and exits at once.
    #[cfg(any(windows, target_os = "linux"))]
    const QUICK_PARENT_RUN: &str = "handover::tests::handover_quick_parent";

    /// The variable that makes a child of this test program wait, as [`WAIT`] gives the wait, only
    /// once the process it names has exited, and compare that process's start time with its own
    /// as though both had started in one clock tick. Unset, as in a run of the tests,
    /// [`handover_late_waiter`] does nothing.
    #[cfg(any(windows, target_os = "linux"))]
    const LATE_WAIT: &str = "GDL_HANDOVER_LATE_WAIT";

    /// The test a late waiting child runs alone.
    #[cfg(any(windows, target_os = "linux"))]
    const LATE_WAITER: &str = "handover::tests::handover_late_waiter";

    /// The line a sleeping child prints once it runs.
    const READY: &str = "ready";

    /// What starts the line a waiting child prints its answer on.
    const ANSWER: &str = "previous: ";

    /// What a game's waiter is given after its limit to compare start times as though it had
    /// started in its target's clock tick.
    const IN_ITS_TICK: &str = "tick";

    /// The test a reporting child runs alone, whose name among the child's arguments is also what
    /// makes it report: a hand-over's command runs its program with this process's environment as
    /// it is, so no variable can be set for that child alone. Run without it, as in a run of the
    /// tests, [`handover_reporter`] does nothing.
    #[cfg(target_os = "linux")]
    const REPORTER: &str = "handover::tests::handover_reporter";

    /// What starts the line a reporting child lists its open descriptors on.
    #[cfg(target_os = "linux")]
    const DESCRIPTORS: &str = "descriptors: ";

    /// What starts the line a reporting child names what its standard input reads on.
    #[cfg(target_os = "linux")]
    const INPUT: &str = "input: ";

    /// What starts the line a reporting child names the folder it runs in on.
    #[cfg(target_os = "linux")]
    const FOLDER: &str = "folder: ";

    /// Where Linux lists the descriptors a process has open, as links to what each is open on.
    #[cfg(target_os = "linux")]
    const OWN_DESCRIPTORS: &str = "/proc/self/fd";

    /// What a standard input that reads nothing is open on.
    #[cfg(target_os = "linux")]
    const NOTHING_TO_READ: &str = "/dev/null";

    /// The descriptor of standard input.
    #[cfg(target_os = "linux")]
    const STANDARD_INPUT: u32 = 0;

    /// The descriptors a program a hand-over started may hold: standard input, output and error.
    #[cfg(target_os = "linux")]
    const STANDARD_DESCRIPTORS: &str = "0 1 2";

    /// The variable that makes a copy of this test program, started at an installation's launcher
    /// name under a filtered token, hand over as an updated launcher does: it renames its own
    /// running file to the retired name the variable holds, and the new copy it starts, which
    /// inherits the variable, waits for it. Unset, as in a run of the tests, [`filtered_old_copy`]
    /// and [`filtered_new_copy`] do nothing.
    #[cfg(windows)]
    const FILTERED: &str = "GDL_HANDOVER_FILTERED";

    /// The variable that names the log both copies of the filtered-token hand-over write to, which
    /// the old copy reads to learn that the new one waits for it.
    #[cfg(windows)]
    const FILTERED_LOG: &str = "GDL_HANDOVER_FILTERED_LOG";

    /// The test the old copy under a filtered token runs alone.
    #[cfg(windows)]
    const FILTERED_OLD_COPY: &str = "handover::tests::filtered_old_copy";

    /// The test the new copy the old one starts runs alone.
    #[cfg(windows)]
    const FILTERED_NEW_COPY: &str = "handover::tests::filtered_new_copy";

    /// What starts each line the old copy under a filtered token prints.
    #[cfg(windows)]
    const OLD_COPY: &str = "old copy ";

    /// What starts each line the new copy it starts prints.
    #[cfg(windows)]
    const NEW_COPY: &str = "new copy ";

    /// What follows a copy's start on the line that says whether its token holds the
    /// Administrators group to grant.
    #[cfg(windows)]
    const ADMINISTRATORS: &str = "administrators: ";

    /// What follows a copy's start on the line that gives its token's integrity level.
    #[cfg(windows)]
    const INTEGRITY: &str = "integrity: ";

    /// What follows the old copy's start on the line that gives the id of the new copy it started.
    #[cfg(windows)]
    const HANDED_OVER: &str = "handedOver: ";

    /// What follows the new copy's start on the line it prints just before it waits for the old
    /// copy, which the line ends with the id of.
    #[cfg(windows)]
    const WAITING: &str = "waiting for ";

    /// What follows the new copy's start on the line that says whether the old copy, opened as its
    /// wait opens it, may be ended through that handle.
    #[cfg(windows)]
    const CAN_END: &str = "canEnd: ";

    /// What follows the old copy's start on the line that tells how the new copy ended, when it
    /// ended before it said that it waits.
    #[cfg(windows)]
    const NEW_COPY_ENDED: &str = "newCopyEnded: ";

    /// How often the old copy of the filtered-token hand-over reads the log again for the new
    /// copy's line that it waits.
    #[cfg(windows)]
    const LOG_POLL: Duration = Duration::from_millis(50);

    /// What follows the new copy's start on the line that tells what its sweep of the retired
    /// copies did.
    #[cfg(windows)]
    const SWEPT: &str = "retired: ";

    /// How a waiter's answer begins when the process it waited for exited within the limit.
    const EXITED: &str = "exited ";

    /// The name of the log both copies of a filtered hand-over write their output to.
    #[cfg(windows)]
    const HANDOVER_LOG: &str = "handover.log";

    /// How long the new copy of a filtered hand-over is given to end once the test is done with
    /// it, and then to be gone once ended.
    #[cfg(windows)]
    const NEW_COPY_END: Duration = Duration::from_secs(5);

    /// How long a waiter is started after the process it waits for printed that it runs: more than
    /// two clock ticks of either system, so that the two never share a creation time.
    const START_TICK_GAP: Duration = Duration::from_millis(50);

    /// How long a child is given to say what it is to say, or to end, before the test ends it and
    /// fails: long enough for a scanner's first look at a new copy of the test program.
    const CHILD_DEADLINE: Duration = Duration::from_secs(60);

    /// How long a sleeper that a waiter is to find exited sleeps.
    const BRIEF_SLEEP: Duration = Duration::from_secs(2);

    /// The least a waiter for a [`BRIEF_SLEEP`] is to have waited.
    const LEAST_WAITED: Duration = Duration::from_secs(1);

    /// How long a sleeper that is to be found still running at a waiter's limit sleeps.
    const LONG_SLEEP: Duration = Duration::from_secs(30);

    /// The limit of a waiter that is to find its sleeper still running.
    const SHORT_LIMIT: Duration = Duration::from_millis(500);

    /// How long an exited child's id is asked after until the system no longer knows it.
    const GONE_WITHIN: Duration = Duration::from_secs(10);

    /// How long a retired copy held open is tried, in a test.
    const HELD_WINDOW: Duration = Duration::from_millis(200);

    /// The launcher's version, which the installations the tests sweep are of.
    const INSTALLED: &str = "1.0.0-beta";

    /// The version the hand-written update journals update to.
    const NEXT: &str = "1.0.0-beta.1";

    /// A launcher version later than any the tests run as.
    const LATER_LAUNCHER: &str = "9.0.0";

    /// The staging the hand-written update journals name.
    const STAGING: &str = "stage-AbC123xy";

    /// The file the game's stand-in, started as an installation's launcher copy, records what it
    /// found in.
    const RECORD: &str = "record.json";

    /// A variable a test gives a launcher copy, which nothing else sets.
    const GIVEN: &str = "GDL_HANDOVER_GIVEN";

    /// The value a test gives [`GIVEN`].
    const GIVEN_VALUE: &str = "given value";

    /// A variable this process holds, which the environment a test gives a launcher copy leaves
    /// out, as the environment taken at a launcher's start leaves out one set after it.
    const SET_LATER: &str = "PATH";

    /// Writes `line` on a line of its own, past the test harness's capture of what a test prints
    /// and after the test's name the harness has begun a line with.
    fn write_line(line: &str) {
        let mut out = io::stdout().lock();
        writeln!(out, "\n{line}")
            .and_then(|()| out.flush())
            .expect("a child's line is written");
    }

    /// A sleeping child's part of the hand-over tests, which does nothing unless [`SLEEP`] is set:
    /// prints [`READY`], then sleeps as long as it says, standing for a launcher that has yet to
    /// exit.
    #[test]
    fn handover_sleeper() {
        let Ok(millis) = env::var(SLEEP) else {
            return;
        };
        let millis: u64 = millis.parse().expect("a sleep is in milliseconds");
        write_line(READY);
        thread::sleep(Duration::from_millis(millis));
    }

    /// A waiting child's part of the hand-over tests, which does nothing unless [`WAIT`] is set:
    /// waits for the process it names as a new launcher copy waits for the one it replaced, and
    /// prints what became of it.
    #[test]
    fn handover_waiter() {
        let Some((pid, limit, root)) = wait_given(WAIT) else {
            return;
        };
        write_line(READY);
        let answer = wait_for_previous(pid, limit, &root);
        write_line(&format!("{ANSWER}{}", answer_text(&answer)));
    }

    /// A child's part of the hand-over tests that waits for a game, which does nothing unless
    /// [`GAME_WAIT`] is set: waits for the process it names as a launcher the game handed a plain
    /// start to waits for the game, and prints what became of it. Given `<pid>`, it waits as the
    /// launcher does; given `<pid>:<limit in milliseconds>`, up to that limit; and given
    /// `<pid>:<limit>:`[`IN_ITS_TICK`], with its start time compared as though both had started in
    /// one clock tick.
    #[test]
    fn handover_game_waiter() {
        let Ok(given) = env::var(GAME_WAIT) else {
            return;
        };
        let mut parts = given.split(':');
        let pid = parts
            .next()
            .and_then(|pid| pid.parse().ok())
            .expect("a wait for a game names a pid");
        let limit = parts
            .next()
            .map(|limit| Duration::from_millis(limit.parse().expect("a limit is in milliseconds")));
        let in_its_tick = parts.next().map(|tick| {
            assert_eq!(tick, IN_ITS_TICK, "{given}");
        });
        write_line(READY);
        let answer = match (limit, in_its_tick) {
            (None, _) => wait_game(pid),
            (Some(limit), None) => wait_for_game(pid, limit),
            (Some(limit), Some(())) => super::previous(
                pid,
                limit,
                super::OwnStart::TargetsTick,
                super::Ending::Never,
            ),
        };
        write_line(&format!("{ANSWER}{}", answer_text(&answer)));
    }

    /// The wait the variable `variable` gives as `<pid>:<limit in milliseconds>:<installation
    /// folder>`, when it is set.
    fn wait_given(variable: &str) -> Option<(u32, Duration, PathBuf)> {
        let given = env::var(variable).ok()?;
        let mut parts = given.splitn(3, ':');
        let mut next = || {
            parts
                .next()
                .expect("a wait names a pid, a limit and a folder")
        };
        let pid = next().parse().expect("a pid is a number");
        let limit = Duration::from_millis(next().parse().expect("a limit is in milliseconds"));
        let root = PathBuf::from(next());
        Some((pid, limit, root))
    }

    /// Starts a late waiter for this process, then exits at once, as a recovery that hands over
    /// exits as soon as it has started the new copy, never waiting for it.
    #[cfg(any(windows, target_os = "linux"))]
    #[test]
    fn handover_quick_parent() {
        let Ok(root) = env::var(QUICK_PARENT) else {
            return;
        };
        let given = format!(
            "{}:{}:{root}",
            std::process::id(),
            super::PREVIOUS_WAIT_LIMIT.as_millis()
        );
        // The waiter inherits the output pipe and outlives this process, as a new copy does.
        let _waiter =
            Started::command(&env::current_exe().unwrap(), LATE_WAITER, LATE_WAIT, &given)
                .spawn()
                .unwrap();
        std::process::exit(0);
    }

    /// A late waiting child's part of the hand-over tests, which does nothing unless [`LATE_WAIT`]
    /// is set: once the process it names, which started it, has exited, waits for that process as
    /// a new launcher copy waits for the one it replaced, its start time compared as though both
    /// had started in one clock tick, and prints what became of it. That process is to be held
    /// unreaped until then, as a runner that reads the new copy's output holds the old copy.
    #[cfg(any(windows, target_os = "linux"))]
    #[test]
    fn handover_late_waiter() {
        let Some((pid, limit, root)) = wait_given(LATE_WAIT) else {
            return;
        };
        exited_unreaped(pid);
        let answer = super::previous(
            pid,
            limit,
            super::OwnStart::TargetsTick,
            super::Ending::LauncherOf(&root),
        );
        write_line(&format!("{ANSWER}{}", answer_text(&answer)));
    }

    /// Waits up to [`CHILD_DEADLINE`] for the process `pid` to exit, and fails when it still runs
    /// then, or when the system no longer knows it, as it knows no process that was reaped.
    #[cfg(any(windows, target_os = "linux"))]
    #[track_caller]
    fn exited_unreaped(pid: u32) {
        #[cfg(target_os = "linux")]
        let exited = match crate::platform::pidfd_open(pid).unwrap() {
            crate::platform::OpenedPid::Open(pidfd) => {
                crate::platform::pidfd_wait(&pidfd, CHILD_DEADLINE).unwrap()
            }
            crate::platform::OpenedPid::Gone => panic!("process {pid} was reaped"),
            crate::platform::OpenedPid::Unsupported => panic!("this kernel has no pidfd_open"),
        };
        #[cfg(windows)]
        let exited = match crate::platform::open_process(pid, false).unwrap() {
            crate::platform::OpenedProcess::Open(process) => {
                crate::platform::wait_process(&process, CHILD_DEADLINE).unwrap()
            }
            crate::platform::OpenedProcess::Gone => panic!("process {pid} was reaped"),
        };
        assert!(exited, "process {pid} still runs");
    }

    /// Starts a waiter for this process, then exits when its own parent releases its input.
    #[cfg(target_os = "linux")]
    #[test]
    fn handover_parent() {
        let Ok(root) = env::var(PARENT) else {
            return;
        };
        let given = format!(
            "{}:{}:{root}",
            std::process::id(),
            super::PREVIOUS_WAIT_LIMIT.as_millis()
        );
        // The waiter inherits the output pipe and outlives this process, as a new copy does.
        let _waiter = Started::command(&env::current_exe().unwrap(), WAITER, WAIT, &given)
            .spawn()
            .unwrap();
        io::stdin().read_exact(&mut [0]).unwrap();
        std::process::exit(0);
    }

    /// What a waiting child prints of `answer`.
    fn answer_text(answer: &io::Result<Previous>) -> String {
        match answer {
            Ok(Previous::Gone) => "gone".to_owned(),
            Ok(Previous::Newer) => "newer".to_owned(),
            Ok(Previous::Exited { waited }) => format!("{EXITED}{}", waited.as_millis()),
            Ok(Previous::Ended) => "ended".to_owned(),
            Ok(Previous::Lingering(Linger::NotALauncher)) => "lingering notALauncher".to_owned(),
            Ok(Previous::Lingering(Linger::NoRight)) => "lingering noRight".to_owned(),
            Ok(Previous::Unknown) => "unknown".to_owned(),
            Err(error) => format!("error {error}"),
        }
    }

    /// A reporting child's part of the hand-over tests, which does nothing unless the child was
    /// started to run it alone, by its name as [`REPORTER`] gives it: prints the descriptors the
    /// child has open, the listing's own left out, what its standard input reads, and the folder
    /// it runs in, as a launcher a hand-over started finds them.
    #[cfg(target_os = "linux")]
    #[test]
    fn handover_reporter() {
        if !env::args().skip(1).any(|argument| argument == REPORTER) {
            return;
        }
        let listing = Path::new(OWN_DESCRIPTORS);
        // The descriptor the listing reads through is open on the listed folder itself.
        let listed = fs::canonicalize(listing).unwrap();
        let mut descriptors = Vec::new();
        for entry in fs::read_dir(listing).unwrap() {
            let name = entry.unwrap().file_name();
            if fs::read_link(listing.join(&name)).is_ok_and(|target| target == listed) {
                continue;
            }
            let descriptor: u32 = name.to_str().unwrap().parse().unwrap();
            descriptors.push(descriptor);
        }
        descriptors.sort_unstable();
        let descriptors: Vec<String> = descriptors.iter().map(u32::to_string).collect();
        write_line(&format!("{DESCRIPTORS}{}", descriptors.join(" ")));
        let input = fs::read_link(listing.join(STANDARD_INPUT.to_string())).unwrap();
        write_line(&format!("{INPUT}{}", input.display()));
        let folder = env::current_dir().unwrap();
        write_line(&format!("{FOLDER}{}", folder.display()));
    }

    /// The old copy's part of the filtered-token hand-over, which does nothing unless [`FILTERED`]
    /// is set: run at an installation's launcher name under a filtered token, it says what its
    /// token holds, renames its own running file aside to the retired name [`FILTERED`] holds,
    /// places a new copy at its name, starts that copy by the hand-over's command, to wait for this
    /// process, and ends a while after the log [`FILTERED_LOG`] names says the new copy waits, so
    /// that the new copy waits for a process that still runs. Should the new copy end before it
    /// says so, as one the system fails to start does, it says how the new copy ended and fails at
    /// once.
    #[cfg(windows)]
    #[test]
    fn filtered_old_copy() {
        let Ok(retired_name) = env::var(FILTERED) else {
            return;
        };
        let log = PathBuf::from(env::var_os(FILTERED_LOG).expect("the log is named"));
        let own = env::current_exe().unwrap();
        // Only a copy at an installation's launcher name renames itself.
        assert_eq!(
            own.file_name().and_then(|name| name.to_str()),
            Some(installed_launcher_name(this_platform())),
            "{}",
            own.display()
        );
        let root = own.parent().unwrap();
        report_token(OLD_COPY);
        let retired_copy = root.join(STATE_DIR).join(retired_name);
        fs::rename(&own, &retired_copy).unwrap();
        fs::copy(&retired_copy, &own).unwrap();
        let args = [
            "--exact".to_owned(),
            FILTERED_NEW_COPY.to_owned(),
            "--test-threads".to_owned(),
            "1".to_owned(),
            std::process::id().to_string(),
        ]
        .map(OsString::from);
        // Never waited for, as a hand-over leaves the copy it starts; only asked whether it ended.
        let mut new_copy = handover_command(&own, root, &args, None)
            .unwrap()
            .spawn()
            .unwrap();
        write_line(&format!("{OLD_COPY}{HANDED_OVER}{}", new_copy.id()));
        // A launcher takes a moment to end after it hands over, as a window takes to close: here
        // from when the new copy waits, so that it waits for a process still running.
        let waiting = format!("{NEW_COPY}{WAITING}{}", std::process::id());
        let begun = Instant::now();
        loop {
            // Asked before the log is read, since a copy that ended has written all it will.
            let ended = new_copy.try_wait().unwrap();
            if log_lines(&log).contains(&waiting) {
                break;
            }
            if let Some(status) = ended {
                write_line(&format!("{OLD_COPY}{NEW_COPY_ENDED}{status}"));
                panic!("the new copy ended before it waited: {status}");
            }
            assert!(
                begun.elapsed() < CHILD_DEADLINE,
                "no line {waiting:?}: {:#?}",
                log_lines(&log)
            );
            thread::sleep(LOG_POLL);
        }
        thread::sleep(BRIEF_SLEEP);
    }

    /// The new copy's part of the filtered-token hand-over, which does nothing unless [`FILTERED`]
    /// is set: started by the old copy, with the old copy's id as its last argument, it says what
    /// its token holds, whether it may end the old copy, and that it waits, waits for the old copy
    /// as a new launcher copy waits for the one an update replaced, sweeps the installation's
    /// retired copies, and says what each did.
    #[cfg(windows)]
    #[test]
    fn filtered_new_copy() {
        if env::var_os(FILTERED).is_none() {
            return;
        }
        let previous: u32 = env::args()
            .next_back()
            .and_then(|pid| pid.parse().ok())
            .expect("the old copy's id is the last argument");
        let own = env::current_exe().unwrap();
        let root = own.parent().unwrap();
        report_token(NEW_COPY);
        // The old copy runs until this copy says that it waits.
        write_line(&format!("{NEW_COPY}{CAN_END}{}", may_end(previous)));
        write_line(&format!("{NEW_COPY}{WAITING}{previous}"));
        let answer = wait_for_previous(previous, super::PREVIOUS_WAIT_LIMIT, root);
        write_line(&format!("{NEW_COPY}{ANSWER}{}", answer_text(&answer)));
        let folder = InstallFolder::at(root).unwrap();
        let sweep = sweep_within(&folder, super::RETIRED_DELETE_WINDOW).unwrap();
        write_line(&format!(
            "{NEW_COPY}{SWEPT}removed {:?}, kept {:?}, lockBusy {}",
            sweep.removed, sweep.kept, sweep.lock_busy
        ));
    }

    /// Whether the process `pid`, opened as a wait for a launcher opens it, may be ended through
    /// that handle.
    #[cfg(windows)]
    fn may_end(pid: u32) -> bool {
        match crate::platform::open_process(pid, true).unwrap() {
            crate::platform::OpenedProcess::Open(process) => process.can_end(),
            crate::platform::OpenedProcess::Gone => panic!("process {pid} is gone"),
        }
    }

    /// Prints, after `role`, whether this process's token holds the Administrators group to
    /// grant, and its integrity level.
    #[cfg(windows)]
    fn report_token(role: &str) {
        let administrator = crate::platform::token_is_administrator().unwrap();
        write_line(&format!("{role}{ADMINISTRATORS}{administrator}"));
        let integrity = crate::platform::token_integrity().unwrap();
        write_line(&format!("{role}{INTEGRITY}{integrity}"));
    }

    /// A child of this test program, or of a copy of it, whose output is read as it comes; ended
    /// when dropped, unless it has ended by itself, so that none outlives its test.
    struct Started {
        /// The child.
        child: Child,
        /// The lines it prints, on either stream, as they come.
        lines: Receiver<String>,
        /// What it printed so far, for a failure's message.
        seen: Vec<String>,
    }

    impl Started {
        /// Starts `program` running the test `test` alone, with the variable `variable` set to
        /// `value` and the other child's unset, nothing to read and on Windows without a window,
        /// as [`spawn`](Self::spawn) starts it.
        fn start(program: &Path, test: &str, variable: &str, value: &str) -> Started {
            Started::spawn(Started::command(program, test, variable, value))
        }

        /// The command [`start`](Self::start) runs, for a test that adds to it.
        fn command(program: &Path, test: &str, variable: &str, value: &str) -> Command {
            let mut command = Command::new(program);
            command
                .args(["--exact", test, "--test-threads", "1"])
                .env_remove(SLEEP)
                .env_remove(WAIT)
                .env_remove(GAME_WAIT)
                .env(variable, value)
                .stdin(Stdio::null());
            #[cfg(windows)]
            {
                use std::os::windows::process::CommandExt;
                use windows_sys::Win32::System::Threading::CREATE_NO_WINDOW;

                command.creation_flags(CREATE_NO_WINDOW);
            }
            command
        }

        /// Starts `command` with both its output streams read as they come; tried again while
        /// Linux refuses a copy just written for [`is_text_busy`].
        fn spawn(mut command: Command) -> Started {
            command.stdout(Stdio::piped()).stderr(Stdio::piped());
            let begun = Instant::now();
            let mut child = loop {
                match command.spawn() {
                    Ok(child) => break child,
                    Err(error) if is_text_busy(&error) && begun.elapsed() < RETRY_WINDOW => {
                        thread::sleep(RETRY_INTERVAL);
                    }
                    Err(error) => {
                        panic!("{}: {error}", Path::new(command.get_program()).display())
                    }
                }
            };
            let (sender, lines) = mpsc::channel();
            let stdout = child.stdout.take().expect("the child's output is piped");
            let stderr = child.stderr.take().expect("the child's errors are piped");
            for stream in [Box::new(stdout) as Box<dyn Read + Send>, Box::new(stderr)] {
                let sender = sender.clone();
                thread::spawn(move || {
                    for line in BufReader::new(stream).lines() {
                        let Ok(line) = line else { break };
                        if sender.send(line).is_err() {
                            break;
                        }
                    }
                });
            }
            Started {
                child,
                lines,
                seen: Vec::new(),
            }
        }

        /// Starts this test program as a sleeper of `sleep`, and gives it once it printed that it
        /// runs.
        fn sleeper(sleep: Duration) -> Started {
            Started::sleeper_at(&env::current_exe().unwrap(), sleep)
        }

        /// Starts `program`, a copy of this test program, as a sleeper of `sleep`, and gives it
        /// once it printed that it runs.
        fn sleeper_at(program: &Path, sleep: Duration) -> Started {
            let millis = sleep.as_millis().to_string();
            let mut sleeper = Started::start(program, SLEEPER, SLEEP, &millis);
            sleeper.line_starting(READY);
            sleeper
        }

        /// Starts this test program as a waiter for `previous` up to `limit` in the installation
        /// at `root`, once [`START_TICK_GAP`] has passed, and gives what it printed of it.
        fn wait_for(previous: &Started, limit: Duration, root: &Path) -> String {
            thread::sleep(START_TICK_GAP);
            let given = format!(
                "{}:{}:{}",
                previous.child.id(),
                limit.as_millis(),
                root.display()
            );
            Started::answer_of(WAITER, WAIT, &given)
        }

        /// Starts this test program as a waiter for `game` up to `limit`, as a launcher the game
        /// handed a plain start to waits for it, once [`START_TICK_GAP`] has passed, and gives
        /// what it printed of it.
        fn wait_for_game(game: &Started, limit: Duration) -> String {
            thread::sleep(START_TICK_GAP);
            let given = format!("{}:{}", game.child.id(), limit.as_millis());
            Started::answer_of(GAME_WAITER, GAME_WAIT, &given)
        }

        /// [`Started::wait_for_game`] through the launcher's own wait, [`wait_game`], with its
        /// limit.
        fn wait_game(game: &Started) -> String {
            thread::sleep(START_TICK_GAP);
            Started::answer_of(GAME_WAITER, GAME_WAIT, &game.child.id().to_string())
        }

        /// [`Started::wait_for_game`] with the waiter's start time compared as though it had
        /// started in the game's own clock tick, as a launcher the game starts at once may.
        fn wait_for_game_in_its_tick(game: &Started, limit: Duration) -> String {
            let given = format!("{}:{}:{IN_ITS_TICK}", game.child.id(), limit.as_millis());
            Started::answer_of(GAME_WAITER, GAME_WAIT, &given)
        }

        /// Starts this test program running the waiter `test` alone, with the variable `variable`
        /// set to `given`, and gives what it printed after [`ANSWER`] once it has ended well.
        fn answer_of(test: &str, variable: &str, given: &str) -> String {
            let mut waiter = Started::start(&env::current_exe().unwrap(), test, variable, given);
            let answer = waiter.line_starting(ANSWER);
            let status = waiter.ended();
            assert!(status.success(), "{status}: {:?}", waiter.seen);
            answer[ANSWER.len()..].to_owned()
        }

        /// The id of the child.
        fn pid(&self) -> u32 {
            self.child.id()
        }

        /// The first line from here on that starts with `start`, within [`CHILD_DEADLINE`].
        fn line_starting(&mut self, start: &str) -> String {
            let deadline = Instant::now() + CHILD_DEADLINE;
            loop {
                let left = deadline.saturating_duration_since(Instant::now());
                match self.lines.recv_timeout(left) {
                    Ok(line) => {
                        self.seen.push(line.clone());
                        if line.starts_with(start) {
                            return line;
                        }
                    }
                    Err(RecvTimeoutError::Timeout) => {
                        panic!("no line {start:?} within the deadline: {:?}", self.seen)
                    }
                    Err(RecvTimeoutError::Disconnected) => {
                        panic!("the child ended without a line {start:?}: {:?}", self.seen)
                    }
                }
            }
        }

        /// How the child ended, waited for up to [`CHILD_DEADLINE`].
        fn ended(&mut self) -> ExitStatus {
            self.ended_within(CHILD_DEADLINE)
                .unwrap_or_else(|| panic!("the child did not end: {:?}", self.seen))
        }

        /// How the child ended, when it ends within `within`.
        fn ended_within(&mut self, within: Duration) -> Option<ExitStatus> {
            let deadline = Instant::now() + within;
            loop {
                if let Some(status) = self.child.try_wait().unwrap() {
                    return Some(status);
                }
                if Instant::now() >= deadline {
                    return None;
                }
                thread::sleep(RETRY_INTERVAL);
            }
        }
    }

    impl Drop for Started {
        fn drop(&mut self) {
            if matches!(self.child.try_wait(), Ok(None)) {
                let _ = self.child.kill();
            }
            let _ = self.child.wait();
        }
    }

    /// An installation's folder of the test's own, with its state folder.
    fn installation() -> TempDir {
        let dir = tempfile::tempdir().unwrap();
        fs::create_dir(dir.path().join(STATE_DIR)).unwrap();
        dir
    }

    /// A copy of this test program as the installed launcher copy at the top of the installation
    /// at `root`.
    fn launcher_copy_in(root: &Path) -> PathBuf {
        let copy = root.join(installed_launcher_name(this_platform()));
        fs::copy(env::current_exe().unwrap(), &copy).unwrap();
        copy
    }

    /// Removes the copy of this test program at `path` once the child that ran it has ended,
    /// waiting out a moment in which Windows, or a scanner, still holds the file of a program that
    /// ended, so that no copy outlives its test.
    fn remove_copy(path: &Path) {
        retry_locked(|| fs::remove_file(path))
            .unwrap_or_else(|error| panic!("{}: {error}", path.display()));
    }

    /// Checks that `sleeper` was ended by the waiter: gone, with the code a launcher ended at the
    /// limit is given, or by SIGKILL on Linux.
    #[track_caller]
    fn assert_ended(sleeper: &mut Started) {
        let status = sleeper
            .ended_within(Duration::from_secs(5))
            .expect("the ended launcher is gone");
        #[cfg(windows)]
        assert_eq!(
            status.code(),
            Some(i32::try_from(super::ENDED_EXIT_CODE).unwrap()),
            "{status}"
        );
        #[cfg(unix)]
        {
            use std::os::unix::process::ExitStatusExt;
            assert_eq!(status.signal(), Some(libc::SIGKILL), "{status}");
        }
    }

    #[test]
    fn a_predecessor_of_the_same_tick_is_not_waited_for() {
        // Without parent proof, equal times do not establish which process started first.
        let tick = 133_000_000_000_000_000;
        assert!(!started_before(tick, tick));
        assert!(started_before(tick, tick + 1));
        assert!(!started_before(tick + 1, tick));
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn a_parent_started_in_the_same_tick_is_waited_for() {
        let tick = 123_456;
        assert!(super::precedes_waiter(true, Some((tick, tick)), false));
        assert!(super::precedes_waiter(true, None, false));
        assert!(!super::precedes_waiter(false, Some((tick, tick)), false));
        assert!(super::precedes_waiter(false, Some((tick, tick + 1)), false));
        assert!(!super::precedes_waiter(
            false,
            Some((tick + 1, tick)),
            false
        ));
        // A wait that counts ties takes a target of its own tick, and still no later one.
        assert!(super::precedes_waiter(false, Some((tick, tick)), true));
        assert!(!super::precedes_waiter(false, Some((tick + 1, tick)), true));
    }

    #[cfg(any(windows, target_os = "linux"))]
    #[test]
    fn a_target_not_known_to_precede_is_told_as_exited_or_newer() {
        let exited = Some(Previous::Exited {
            waited: Duration::ZERO,
        });
        let tick = 133_000_000_000_000_000;
        // Started in the waiter's tick, or after it: never waited for, and told by whether it has
        // exited.
        for target in [tick, tick + 1] {
            let precedes = started_before(target, tick);
            assert_eq!(super::unwaited(precedes, true), exited, "{target}");
            assert_eq!(
                super::unwaited(precedes, false),
                Some(Previous::Newer),
                "{target}"
            );
        }
        // Started before it: waited for, whether or not it has exited yet.
        for has_exited in [true, false] {
            assert_eq!(
                super::unwaited(started_before(tick - 1, tick), has_exited),
                None
            );
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn a_launcher_of_the_same_tick_is_waited_for_as_the_parent_and_told_as_exited_once_gone() {
        // The launcher that started the waiter in its own tick: waited for while it is the
        // waiter's parent, and, once it has exited and is the parent no longer, told as exited.
        let tie = Some((123_456, 123_456));
        let parent = super::precedes_waiter(true, None, false);
        assert_eq!(super::unwaited(parent, false), None);
        assert_eq!(super::unwaited(parent, true), None);
        let gone_from_parent = super::precedes_waiter(false, tie, false);
        assert_eq!(
            super::unwaited(gone_from_parent, true),
            Some(Previous::Exited {
                waited: Duration::ZERO
            })
        );
        // Still running, it is no launcher that started the waiter, but a process that took an id.
        assert_eq!(
            super::unwaited(gone_from_parent, false),
            Some(Previous::Newer)
        );
    }

    #[test]
    fn the_limit_without_the_right_to_end_leaves_it() {
        assert_eq!(at_the_limit(true, true), Ok(()));
        assert_eq!(at_the_limit(true, false), Err(Linger::NoRight));
        assert_eq!(at_the_limit(false, true), Err(Linger::NotALauncher));
        assert_eq!(at_the_limit(false, false), Err(Linger::NotALauncher));
    }

    #[test]
    fn launcher_images_are_known_by_their_names() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path().join("Gauntlet Dark Legacy");
        let state = root.join(STATE_DIR);
        let elsewhere = dir.path().join("Downloads");
        let version = Version::parse(INSTALLED).unwrap();
        for platform in Platform::ALL {
            let launchers = [
                root.join(installed_launcher_name(platform)),
                state.join(retired(platform, "1.0.0-beta", "AbC123xy")),
                state.join(retired(platform, "0.9.0+build.7", "Zz9Yy8Xx")),
                elsewhere.join(launcher_asset(&version, platform)),
                elsewhere.join(launcher_asset(
                    &Version::parse("1.2.3-rc.1-x+meta").unwrap(),
                    platform,
                )),
                elsewhere.join(linux_member(&version)),
                root.join(linux_member(&version)),
            ];
            for image in &launchers {
                assert!(
                    is_launcher_image(image, &root, platform),
                    "{}: {}",
                    platform.as_str(),
                    image.display()
                );
            }
            let other_root = dir.path().join("Another");
            let others = [
                elsewhere.join("notepad.exe"),
                root.join("gauntlet.exe"),
                root.join(platform.executable()),
                state.join("retired-launcher-x"),
                state.join(format!(
                    "retired-launcher-1.0.0-beta-AbC123x{}",
                    suffix(platform)
                )),
                state.join(retired(
                    other_platform_of(platform),
                    "1.0.0-beta",
                    "AbC123xy",
                )),
                state.join(retired_n64()),
                root.join(retired(platform, "1.0.0-beta", "AbC123xy")),
                state
                    .join("journal")
                    .join(retired(platform, "1.0.0-beta", "AbC123xy")),
                other_root.join(installed_launcher_name(platform)),
                other_root
                    .join(STATE_DIR)
                    .join(retired(platform, "1.0.0-beta", "AbC123xy")),
                root.join(STATE_DIR).join(installed_launcher_name(platform)),
                elsewhere.join("GauntletDarkLegacy-1.0.0-beta-launcher"),
                elsewhere.join("GauntletDarkLegacy-1.0-windows-x64-launcher.exe"),
                elsewhere.join("GauntletDarkLegacy--windows-x64-launcher.exe"),
                elsewhere.join("GauntletDarkLegacy-1.0.0-beta-windows-x64-setup.exe"),
                elsewhere.join("GauntletDarkLegacy-4.0.0-alpha.3-linux-x64-setup.tar.gz"),
                elsewhere.join("launcher (1).exe"),
            ];
            for image in &others {
                assert!(
                    !is_launcher_image(image, &root, platform),
                    "{}: {}",
                    platform.as_str(),
                    image.display()
                );
            }
        }
        let platform = this_platform();
        let copy = root.join(installed_launcher_name(platform));
        assert!(is_launcher_image(&copy, &root, platform));
        #[cfg(windows)]
        {
            // The installed copy through other spellings of the same names: a verbatim prefix on
            // either side.
            let verbatim = PathBuf::from(format!(r"\\?\{}", copy.display()));
            assert!(is_launcher_image(&verbatim, &root, platform));
            let verbatim_root = PathBuf::from(format!(r"\\?\{}", root.display()));
            assert!(is_launcher_image(&copy, &verbatim_root, platform));
            // Windows' file systems ignore letter case, so any spelling names the same file.
            let upper = |path: &Path| PathBuf::from(path.to_string_lossy().to_uppercase());
            assert!(is_launcher_image(&upper(&copy), &root, platform));
            assert!(is_launcher_image(&copy, &upper(&root), platform));
            let retired_copy = state.join(retired(platform, "1.0.0-beta", "AbC123xy"));
            assert!(is_launcher_image(&upper(&retired_copy), &root, platform));
            let asset = elsewhere.join(launcher_asset(&version, platform));
            assert!(is_launcher_image(&upper(&asset), &root, platform));
        }
        #[cfg(target_os = "linux")]
        {
            // Linux keeps letter case apart, and names a removed file with a suffix after it.
            let upper = root.join(installed_launcher_name(platform).to_uppercase());
            assert!(!is_launcher_image(&upper, &root, platform));
            let removed = state.join(format!(
                "{}{}",
                retired(platform, "1.0.0-beta", "AbC123xy"),
                super::DELETED_SUFFIX
            ));
            assert!(is_launcher_image(&removed, &root, platform));
            let removed_member = elsewhere.join(format!(
                "{}{}",
                linux_member(&version),
                super::DELETED_SUFFIX
            ));
            assert!(is_launcher_image(&removed_member, &root, platform));
        }
    }

    fn window_copy_name() -> String {
        "0123456789abcdef".repeat(4)
    }

    #[test]
    fn window_copies_are_launcher_images_on_linux_alone() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path().join("Gauntlet Dark Legacy");
        let name = window_copy_name();
        let cache_copy = dir
            .path()
            .join(".cache")
            .join(LAUNCHER_IDENTIFIER)
            .join("bin")
            .join(&name);
        let copies = [
            root.join(STATE_DIR).join("bin").join(&name),
            cache_copy.clone(),
            PathBuf::from(format!("{} (deleted)", cache_copy.display())),
            dir.path().join("run").join(LAUNCHER_IDENTIFIER).join(&name),
            PathBuf::from("/memfd:gdl-launcher"),
            PathBuf::from("/memfd:gdl-launcher (deleted)"),
        ];
        for copy in &copies {
            assert_eq!(
                is_launcher_image(copy, &root, Platform::LinuxX64),
                cfg!(target_os = "linux"),
                "{}",
                copy.display()
            );
            assert!(
                !is_launcher_image(copy, &root, Platform::WindowsX64),
                "{}",
                copy.display()
            );
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn only_the_window_copy_forms_are_launcher_images() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path().join("Gauntlet Dark Legacy");
        let other_root = dir.path().join("Another");
        let name = window_copy_name();
        let cache = dir.path().join(".cache").join(LAUNCHER_IDENTIFIER);
        let others = [
            root.join(STATE_DIR).join("bin").join(&name[1..]),
            cache.join("bin").join(&name[1..]),
            cache.join("bin").join(format!("{name}0")),
            cache.join("bin").join(name.to_uppercase()),
            cache.join(name.to_uppercase()),
            cache.join("bin").join(format!(".{name}.4242.partial")),
            cache.join(format!(".{name}.4242.partial")),
            cache.join("logs").join(&name),
            dir.path().join("Downloads").join("bin").join(&name),
            dir.path().join(&name),
            root.join(STATE_DIR).join(&name),
            root.join(&name),
            other_root.join(STATE_DIR).join("bin").join(&name),
            PathBuf::from("/memfd:other"),
            PathBuf::from("/memfd:other (deleted)"),
            PathBuf::from("/memfd:gdl-launcher-x"),
            PathBuf::from("/memfd:gdl-launcher/"),
            dir.path().join("memfd:gdl-launcher"),
        ];
        for image in &others {
            assert!(
                !is_launcher_image(image, &root, Platform::LinuxX64),
                "{}",
                image.display()
            );
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn every_place_a_window_copy_is_written_to_holds_launcher_images() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path().join("Gauntlet Dark Legacy");
        let name = window_copy_name();
        let variable = |name: &str, path: PathBuf| (OsString::from(name), path.into_os_string());
        let environments = [
            vec![
                variable("XDG_CACHE_HOME", dir.path().join("cache")),
                variable("XDG_RUNTIME_DIR", dir.path().join("run")),
            ],
            vec![
                variable("HOME", dir.path().join("home")),
                variable("XDG_RUNTIME_DIR", dir.path().join("run")),
            ],
        ];
        for env in &environments {
            let places = copy_places(Some(&root), env);
            assert_eq!(places.len(), 3, "{places:?}");
            for place in &places {
                let copy = place.folder().join(&name);
                assert!(
                    is_launcher_image(&copy, &root, Platform::LinuxX64),
                    "{}",
                    copy.display()
                );
            }
        }
    }

    /// The suffix a launcher program for `platform` carries.
    fn suffix(platform: Platform) -> &'static str {
        match platform {
            Platform::WindowsX64 => ".exe",
            Platform::LinuxX64 => "",
        }
    }

    /// The platform a release is built for that is not `platform`.
    fn other_platform_of(platform: Platform) -> Platform {
        Platform::ALL
            .into_iter()
            .find(|&other| other != platform)
            .unwrap()
    }

    /// The name an update gives the launcher copy of `version` for `platform` that it moves aside,
    /// with the random part `random`.
    fn retired(platform: Platform, version: &str, random: &str) -> String {
        format!("retired-launcher-{version}-{random}{}", suffix(platform))
    }

    /// A name an expansion's change gives what it puts aside.
    fn retired_n64() -> String {
        "retired-n64-AbC123xy".to_owned()
    }

    /// The journal of a removal of the N64 expansion part-way through its moves, putting the
    /// expansion's tree and receipt aside into [`retired_n64`].
    fn n64_removal() -> Value {
        json!({
            "schema": 1,
            "minLauncher": MIN_LAUNCHER,
            "phase": "swapping",
            "change": "remove",
            "platform": "n64",
            "retired": retired_n64(),
            "retire": ["extracted", "expansion.json"],
            "publish": [],
            "madeFolder": false,
        })
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn a_start_time_is_read_past_the_command_name() {
        // The command's name may hold spaces and brackets of its own; the fields count from the
        // last bracket that closes it.
        let fields_after = "S 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 123456 19 20";
        let stat = format!("4242 (a) (name) {fields_after}");
        assert_eq!(super::start_time(&stat), Some(123_456));
        assert_eq!(
            super::start_time(&format!("1 (sh) {fields_after}")),
            Some(123_456)
        );
        assert_eq!(super::start_time("4242 (cut short) S 1 2"), None);
        assert_eq!(super::start_time("no name at all"), None);
        // This process's own line is read.
        let own = fs::read_to_string("/proc/self/stat").unwrap();
        assert!(super::start_time(&own).is_some(), "{own}");
    }

    #[test]
    fn the_previous_launcher_is_waited_for() {
        let _one = crate::one_test_child();
        let dir = installation();
        let mut sleeper = Started::sleeper(BRIEF_SLEEP);
        let answer = Started::wait_for(&sleeper, super::PREVIOUS_WAIT_LIMIT, dir.path());
        let waited = answer
            .strip_prefix(EXITED)
            .unwrap_or_else(|| panic!("{answer}"))
            .parse()
            .unwrap();
        assert!(
            Duration::from_millis(waited) >= LEAST_WAITED,
            "waited {waited} ms"
        );
        assert!(sleeper.ended().success());
    }

    #[test]
    fn a_process_started_after_the_waiter_is_not_waited_for() {
        // The test process waits for a child of its own, which started after it, as a process
        // that took the id of a launcher that exited would have: it is not waited for.
        let _one = crate::one_test_child();
        let dir = installation();
        let mut sleeper = Started::sleeper(LONG_SLEEP);
        let begun = Instant::now();
        let answer = wait_for_previous(sleeper.pid(), LONG_SLEEP, dir.path()).unwrap();
        assert_eq!(answer, Previous::Newer);
        assert!(
            begun.elapsed() < Duration::from_secs(5),
            "{:?}",
            begun.elapsed()
        );
        assert!(sleeper.ended_within(Duration::ZERO).is_none());
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn a_parent_is_waited_for_until_it_exits() {
        let _one = crate::one_test_child();
        let dir = installation();
        let mut command = Started::command(
            &env::current_exe().unwrap(),
            PARENT_RUN,
            PARENT,
            dir.path().to_str().unwrap(),
        );
        command.stdin(Stdio::piped());
        let mut parent = Started::spawn(command);
        parent.line_starting(READY);
        thread::sleep(BRIEF_SLEEP);
        parent.child.stdin.take().unwrap().write_all(&[0]).unwrap();
        let answer = parent.line_starting(ANSWER);
        let waited = answer
            .strip_prefix(&format!("{ANSWER}{EXITED}"))
            .unwrap_or_else(|| panic!("{answer}"))
            .parse()
            .unwrap();
        assert!(
            Duration::from_millis(waited) >= LEAST_WAITED,
            "waited {waited} ms"
        );
        assert!(parent.ended().success());
    }

    #[cfg(any(windows, target_os = "linux"))]
    #[test]
    fn a_launcher_that_exited_in_the_new_copys_tick_is_told_as_exited() {
        // A recovery that hands over may start the new copy within its own clock tick and exit
        // before the copy looks. Held unreaped, as a runner that reads the copy's output holds it,
        // it is opened all the same, is no longer the copy's parent, and started in the copy's
        // tick: not known to precede the copy, it is not waited for, and it is told as exited.
        let _one = crate::one_test_child();
        let dir = installation();
        let mut parent = Started::start(
            &env::current_exe().unwrap(),
            QUICK_PARENT_RUN,
            QUICK_PARENT,
            dir.path().to_str().unwrap(),
        );
        let answer = parent.line_starting(ANSWER);
        assert_eq!(answer, format!("{ANSWER}{EXITED}0"), "{:?}", parent.seen);
        // Reaped only now, once the waiter has looked.
        assert!(parent.ended().success());
    }

    #[test]
    fn a_gone_process_is_gone() {
        let _one = crate::one_test_child();
        let dir = installation();
        let mut child = Started::sleeper(Duration::ZERO);
        let pid = child.pid();
        assert!(child.ended().success());
        drop(child);
        // Reaped, and its handle dropped. On Windows another program may hold the process that
        // ended for a moment, a scanner among them, and the system knows its id until it lets go;
        // a process known so is this test's child, which started after the test and has exited, or
        // one started since that took its id.
        let begun = Instant::now();
        loop {
            match wait_for_previous(pid, Duration::ZERO, dir.path()).unwrap() {
                Previous::Gone => break,
                Previous::Exited { .. } | Previous::Newer if begun.elapsed() < GONE_WITHIN => {
                    thread::sleep(RETRY_INTERVAL);
                }
                other => panic!("{other:?} after {:?}", begun.elapsed()),
            }
        }
    }

    /// A launcher that led a process group of its own, as one a job-control shell starts does,
    /// and that was reaped while another process of its group still runs, as the copy it handed
    /// over to does, is gone: its id then names only the group, and Linux refuses to open it as a
    /// process with EINVAL rather than ESRCH.
    #[cfg(target_os = "linux")]
    #[test]
    fn a_reaped_group_leader_is_gone_while_its_group_runs() {
        use std::os::unix::process::CommandExt;

        let _one = crate::one_test_child();
        let dir = installation();
        let program = env::current_exe().unwrap();
        let sleep = LONG_SLEEP.as_millis().to_string();
        let mut leading = Started::command(&program, SLEEPER, SLEEP, &sleep);
        leading.process_group(0);
        let mut leader = Started::spawn(leading);
        leader.line_starting(READY);
        let pid = leader.pid();
        let mut joining = Started::command(&program, SLEEPER, SLEEP, &sleep);
        joining.process_group(libc::pid_t::try_from(pid).unwrap());
        let mut member = Started::spawn(joining);
        member.line_starting(READY);
        // Ended and reaped at once, as a shell reaps a job; the member keeps the group.
        leader.child.kill().unwrap();
        leader.child.wait().unwrap();
        let answer = wait_for_previous(pid, Duration::ZERO, dir.path());
        assert!(matches!(answer, Ok(Previous::Gone)), "{answer:?}");
        assert!(
            member.child.try_wait().unwrap().is_none(),
            "{:?}",
            member.seen
        );
    }

    #[test]
    fn a_lingering_previous_launcher_is_ended_at_the_limit() {
        let _one = crate::one_test_child();
        let dir = installation();
        let copy = launcher_copy_in(dir.path());
        let mut sleeper = Started::sleeper_at(&copy, LONG_SLEEP);
        let answer = Started::wait_for(&sleeper, SHORT_LIMIT, dir.path());
        assert_eq!(answer, "ended", "{:?}", sleeper.seen);
        assert_ended(&mut sleeper);
        remove_copy(&copy);
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn a_lingering_window_copy_is_ended_at_the_limit() {
        let _one = crate::one_test_child();
        let dir = installation();
        let cache = tempfile::tempdir().unwrap();
        let folder = cache.path().join(LAUNCHER_IDENTIFIER).join("bin");
        fs::create_dir_all(&folder).unwrap();
        let copy = folder.join(window_copy_name());
        fs::copy(env::current_exe().unwrap(), &copy).unwrap();
        let mut sleeper = Started::sleeper_at(&copy, LONG_SLEEP);
        let answer = Started::wait_for(&sleeper, SHORT_LIMIT, dir.path());
        assert_eq!(answer, "ended", "{:?}", sleeper.seen);
        assert_ended(&mut sleeper);
        remove_copy(&copy);
    }

    #[test]
    fn a_renamed_previous_launcher_is_still_a_launcher() {
        // An update renames the running copy aside; whichever name the system gives, the one it
        // started from or the one the rename left, the process is a launcher.
        let _one = crate::one_test_child();
        let dir = installation();
        let copy = launcher_copy_in(dir.path());
        let mut sleeper = Started::sleeper_at(&copy, LONG_SLEEP);
        let retired_copy =
            dir.path()
                .join(STATE_DIR)
                .join(retired(this_platform(), "0.9.0", "AbC123xy"));
        fs::rename(&copy, &retired_copy).unwrap();
        let answer = Started::wait_for(&sleeper, SHORT_LIMIT, dir.path());
        assert_eq!(answer, "ended", "{:?}", sleeper.seen);
        assert_ended(&mut sleeper);
        remove_copy(&retired_copy);
    }

    #[test]
    fn a_lingering_process_of_another_image_is_left_running() {
        // The test program under its own name is no launcher: a stray wait never ends a program of
        // the player's.
        let _one = crate::one_test_child();
        let dir = installation();
        let mut sleeper = Started::sleeper(LONG_SLEEP);
        let answer = Started::wait_for(&sleeper, SHORT_LIMIT, dir.path());
        assert_eq!(answer, "lingering notALauncher", "{:?}", sleeper.seen);
        assert!(sleeper.ended_within(Duration::ZERO).is_none());
    }

    #[test]
    fn after_game_never_ends_a_launcher_it_waits_for() {
        // A launcher the game handed its start to waits for the game, and leaves whatever still
        // runs at the limit running: even the installation's launcher copy, which the wait for a
        // launcher an update replaced ends.
        let _one = crate::one_test_child();
        let dir = installation();
        let copy = launcher_copy_in(dir.path());
        let mut sleeper = Started::sleeper_at(&copy, LONG_SLEEP);
        let answer = Started::wait_for_game(&sleeper, SHORT_LIMIT);
        assert_eq!(answer, "lingering notALauncher", "{:?}", sleeper.seen);
        assert!(
            sleeper.ended_within(Duration::ZERO).is_none(),
            "{:?}",
            sleeper.seen
        );
        // The same process, waited for as the launcher an update replaced, is ended.
        let answer = Started::wait_for(&sleeper, SHORT_LIMIT, dir.path());
        assert_eq!(answer, "ended", "{:?}", sleeper.seen);
        assert_ended(&mut sleeper);
        remove_copy(&copy);
    }

    #[test]
    fn the_game_is_waited_for_until_it_exits() {
        // Through the launcher's own wait and its limit, as an automatic start waits.
        let _one = crate::one_test_child();
        let mut sleeper = Started::sleeper(BRIEF_SLEEP);
        let answer = Started::wait_game(&sleeper);
        let waited = answer
            .strip_prefix(EXITED)
            .unwrap_or_else(|| panic!("{answer}"))
            .parse()
            .unwrap();
        assert!(
            Duration::from_millis(waited) >= LEAST_WAITED,
            "waited {waited} ms"
        );
        assert!(sleeper.ended().success());
    }

    #[test]
    fn a_game_that_started_the_launcher_in_its_own_tick_is_waited_for() {
        // The game starts its launcher first thing, so both may share a clock tick: the game is
        // still waited for, and left running at the limit, never taken for a newer process.
        let _one = crate::one_test_child();
        let sleeper = Started::sleeper(LONG_SLEEP);
        let answer = Started::wait_for_game_in_its_tick(&sleeper, SHORT_LIMIT);
        assert_eq!(answer, "lingering notALauncher", "{:?}", sleeper.seen);
    }

    #[cfg(windows)]
    #[test]
    fn only_a_wait_that_may_end_a_launcher_asks_for_the_right() {
        // This process, which the system would let itself end: opened to be ended, and opened to
        // be waited for alone, as the game's wait opens the game.
        for (to_end, can_end) in [(true, true), (false, false)] {
            match crate::platform::open_process(std::process::id(), to_end).unwrap() {
                crate::platform::OpenedProcess::Open(process) => {
                    assert_eq!(process.can_end(), can_end, "to end: {to_end}");
                }
                crate::platform::OpenedProcess::Gone => panic!("this process is gone"),
            }
        }
    }

    #[test]
    fn the_game_s_wait_keeps_the_identity_checks() {
        // This process cannot have started before itself: it is not waited for, and nothing is
        // ended.
        let begun = Instant::now();
        let answer = wait_game(std::process::id()).unwrap();
        assert!(
            matches!(answer, Previous::Newer | Previous::Unknown),
            "{answer:?}"
        );
        assert!(
            begun.elapsed() < Duration::from_secs(5),
            "{:?}",
            begun.elapsed()
        );
    }

    /// An installation of the launcher's first release for this platform in a folder of the test's
    /// own, with its receipt.
    fn installed() -> (TempDir, InstallFixture, InstallFolder) {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path().join("install");
        let runtime = RuntimeFiles::standard(this_platform().as_str(), INSTALLED);
        let fixture = InstallFixture::write(&root, runtime).unwrap();
        let folder = InstallFolder::at(&root).unwrap();
        (dir, fixture, folder)
    }

    /// The launcher the tests sweep installations as: of the installations' own release.
    fn this_launcher() -> Version {
        Version::parse(INSTALLED).unwrap()
    }

    /// Sweeps the retired copies of the installation `folder` as [`this_launcher`] does, trying
    /// each for `window` at the hand-over's interval.
    fn sweep_within(
        folder: &InstallFolder,
        window: Duration,
    ) -> Result<RetiredSweep, RecoverError> {
        sweep_retired(
            folder,
            &this_launcher(),
            window,
            super::RETIRED_DELETE_INTERVAL,
        )
    }

    /// Writes a retired file `name` directly in the state folder of the installation at `root`, and
    /// gives its path.
    fn put_aside(root: &Path, name: &str) -> PathBuf {
        let path = root.join(STATE_DIR).join(name);
        fs::write(&path, b"a launcher copy put aside").unwrap();
        path
    }

    /// The journal, at `phase`, of an update of `fixture`'s installation to [`NEXT`], as the update
    /// writes one for this platform.
    fn update_journal(fixture: &InstallFixture, phase: &str) -> Value {
        let platform = this_platform();
        let random = STAGING.strip_prefix(UPDATE_STAGING_PREFIX).unwrap();
        let mut receipt = fixture.receipt();
        receipt["version"] = json!(NEXT);
        json!({
            "schema": 1,
            "minLauncher": MIN_LAUNCHER,
            "phase": phase,
            "from": INSTALLED,
            "to": NEXT,
            "staging": STAGING,
            "backup": ["VERSION"],
            "publish": ["VERSION"],
            "madeFolders": [],
            "launcher": installed_launcher_name(platform),
            "retired": retired(platform, INSTALLED, random),
            "receipt": receipt,
        })
    }

    /// Writes `journal` as the journal `name` of the installation at `root`.
    fn write_journal(root: &Path, name: &str, journal: &[u8]) {
        let folder = root.join(STATE_DIR).join(JOURNAL_DIR);
        fs::create_dir_all(&folder).unwrap();
        fs::write(folder.join(name), journal).unwrap();
    }

    /// A sweep that removed `removed` and kept `kept`, the lock free.
    fn swept(removed: &[&str], kept: &[&str]) -> RetiredSweep {
        let names = |names: &[&str]| names.iter().map(|&name| name.to_owned()).collect();
        RetiredSweep {
            removed: names(removed),
            kept: names(kept),
            lock_busy: false,
        }
    }

    #[test]
    fn retired_copies_no_journal_names_are_removed() {
        let (_dir, fixture, folder) = installed();
        let platform = this_platform();
        let first = retired(platform, "0.9.0", "Zz9Yy8Xx");
        let second = retired(platform, INSTALLED, "AbC123xy");
        put_aside(&fixture.root, &first);
        put_aside(&fixture.root, &second);
        let mut both = [first.as_str(), second.as_str()];
        both.sort_unstable();
        let sweep = sweep_within(&folder, Duration::ZERO).unwrap();
        assert_eq!(sweep, swept(&both, &[]));
        for name in both {
            assert!(!fixture.root.join(STATE_DIR).join(name).exists(), "{name}");
        }
        // Nothing is left to sweep.
        let sweep = sweep_within(&folder, Duration::ZERO).unwrap();
        assert_eq!(sweep, swept(&[], &[]));
    }

    #[test]
    fn a_held_retired_copy_is_left_then_removed() {
        let (_dir, fixture, folder) = installed();
        let name = retired(this_platform(), INSTALLED, "AbC123xy");
        let path = put_aside(&fixture.root, &name);
        let held = hold_from_removal(&path);
        let begun = Instant::now();
        let sweep = sweep_within(&folder, HELD_WINDOW).unwrap();
        if cfg!(windows) {
            // A handle that shares no deletion keeps the file, as a running launcher's image does,
            // through the whole window.
            assert_eq!(sweep, swept(&[], &[&name]));
            assert!(begun.elapsed() >= HELD_WINDOW, "{:?}", begun.elapsed());
            assert!(path.exists());
            drop(held);
            let sweep = sweep_within(&folder, HELD_WINDOW).unwrap();
            assert_eq!(sweep, swept(&[&name], &[]));
        } else {
            // Linux removes a file that is open, as it removes a running program's file.
            assert_eq!(sweep, swept(&[&name], &[]));
            drop(held);
        }
        assert!(!path.exists());
    }

    #[cfg(windows)]
    #[test]
    fn a_retired_copy_let_go_within_the_window_is_removed_by_the_same_sweep() {
        /// How long into the sweep's window the copy is held, as an old launcher still ending
        /// holds its image: a few of the sweep's tries.
        const HELD_FOR: Duration = Duration::from_millis(300);

        // The new copy sweeps as soon as the old one exited, and Windows may still hold the old
        // one's image a moment: the sweep tries again through its window rather than once.
        let (_dir, fixture, folder) = installed();
        let name = retired(this_platform(), INSTALLED, "AbC123xy");
        let path = put_aside(&fixture.root, &name);
        let held = hold_from_removal(&path);
        let letting_go = thread::spawn(move || {
            thread::sleep(HELD_FOR);
            drop(held);
        });
        let begun = Instant::now();
        let sweep = sweep_within(&folder, super::RETIRED_DELETE_WINDOW).unwrap();
        let took = begun.elapsed();
        letting_go.join().unwrap();
        assert_eq!(sweep, swept(&[&name], &[]));
        assert!(!path.exists());
        // It ended once the copy went, not with its window.
        assert!(took < super::RETIRED_DELETE_WINDOW, "{took:?}");
    }

    /// Opens the file at `path` to read it: on Windows sharing reading alone, so that the file
    /// cannot be removed while the handle is open, as a running launcher's image keeps its file
    /// from removal; on Linux as any program holds a file, which does not keep it.
    fn hold_from_removal(path: &Path) -> fs::File {
        let mut options = fs::OpenOptions::new();
        options.read(true);
        #[cfg(windows)]
        {
            use std::os::windows::fs::OpenOptionsExt;

            use crate::test_platform::SHARE_READ;

            options.share_mode(SHARE_READ);
        }
        options.open(path).unwrap()
    }

    #[test]
    fn the_sweep_leaves_what_a_journal_names_and_names_not_its_own() {
        let (_dir, fixture, folder) = installed();
        let platform = this_platform();
        let random = STAGING.strip_prefix(UPDATE_STAGING_PREFIX).unwrap();
        // The two copies an update's journal names: the installed copy's retired name, and the one
        // the new copy goes to were the update taken back.
        let named = retired(platform, INSTALLED, random);
        let new_copy = retired(platform, NEXT, random);
        let unnamed = retired(platform, "0.9.0", "Zz9Yy8Xx");
        // Names that are not this launcher's retired copies for this platform, and a folder at a
        // retired copy's name.
        let not_its_own = [
            retired_n64(),
            "retired-launcher-x".to_owned(),
            retired(other_platform(), "0.9.0", "Qw3rTy12"),
            format!("{}.txt", retired(platform, "0.9.0", "Qw3rTy12")),
        ];
        let folder_named = retired(platform, "0.9.1", "Pp0Oo9Ii");
        for name in [&named, &new_copy, &unnamed]
            .into_iter()
            .chain(&not_its_own)
        {
            put_aside(&fixture.root, name);
        }
        fs::create_dir(fixture.root.join(STATE_DIR).join(&folder_named)).unwrap();
        write_journal(
            &fixture.root,
            UPDATE_JOURNAL,
            &pretty_json(&update_journal(&fixture, "committed")),
        );
        let sweep = sweep_within(&folder, Duration::ZERO).unwrap();
        let mut kept = [named.as_str(), new_copy.as_str()];
        kept.sort_unstable();
        assert_eq!(sweep, swept(&[&unnamed], &kept));
        let state = fixture.root.join(STATE_DIR);
        for name in kept
            .iter()
            .copied()
            .chain(not_its_own.iter().map(String::as_str))
        {
            assert!(state.join(name).is_file(), "{name}");
        }
        assert!(state.join(&folder_named).is_dir());
        assert!(!state.join(&unnamed).exists());

        // A journal that cannot be read as an update's, or as a change to the expansion it is
        // named for, may name any copy, and every one stays.
        put_aside(&fixture.root, &unnamed);
        let removal = pretty_json(&n64_removal());
        let unreadable: [(&str, &[u8]); 3] = [
            (UPDATE_JOURNAL, b"{ not json"),
            ("expansion-n64.json", b"{}"),
            ("expansion-dreamcast.json", removal.as_slice()),
        ];
        for (name, journal) in unreadable {
            fs::remove_dir_all(state.join(JOURNAL_DIR)).unwrap();
            write_journal(&fixture.root, name, journal);
            let sweep = sweep_within(&folder, Duration::ZERO).unwrap();
            let mut all = [named.as_str(), new_copy.as_str(), unnamed.as_str()];
            all.sort_unstable();
            assert_eq!(sweep, swept(&[], &all), "{name}");
        }

        // A fresh install's journal names none, nor does a change to an expansion, which moves
        // only that expansion's names; and a journal's pending file is no journal.
        fs::remove_dir_all(state.join(JOURNAL_DIR)).unwrap();
        write_journal(&fixture.root, "install.json", b"{}");
        write_journal(&fixture.root, "expansion-n64.json", &removal);
        write_journal(&fixture.root, "update.json.pending", b"{ cut sho");
        let sweep = sweep_within(&folder, Duration::ZERO).unwrap();
        let mut all = [named.as_str(), new_copy.as_str(), unnamed.as_str()];
        all.sort_unstable();
        assert_eq!(sweep, swept(&all, &[]));
        for name in not_its_own.iter() {
            assert!(state.join(name).is_file(), "{name}");
        }
    }

    #[test]
    fn a_later_launchers_installation_keeps_its_retired_copies() {
        // State a later launcher stamped, and an installation of a later release than the
        // launcher that sweeps, are changed by nothing it does, as its recovery refuses them.
        let (_dir, fixture, folder) = installed();
        let name = retired(this_platform(), "0.9.0", "Zz9Yy8Xx");
        let path = put_aside(&fixture.root, &name);
        let state = fixture.root.join(STATE_DIR);
        let receipt = state.join(RECEIPT_FILE);
        let installed_receipt = fs::read(&receipt).unwrap();
        let sweep = || sweep_within(&folder, Duration::ZERO);

        let mut stamped = serde_json::from_slice::<Value>(&installed_receipt).unwrap();
        stamped["minLauncher"] = json!(LATER_LAUNCHER);
        let mut later_release = serde_json::from_slice::<Value>(&installed_receipt).unwrap();
        later_release["version"] = json!(NEXT);
        for (what, written) in [("stamped", stamped), ("of a later release", later_release)] {
            fs::write(&receipt, pretty_json(&written)).unwrap();
            let refused = sweep();
            match (what, &refused) {
                ("stamped", Err(RecoverError::NewerLauncher))
                | ("of a later release", Err(RecoverError::OlderLauncher { .. })) => {}
                _ => panic!("a receipt {what}: {refused:?}"),
            }
            assert!(path.is_file(), "a receipt {what}");
        }
        fs::write(&receipt, &installed_receipt).unwrap();

        // An update's journal a later launcher stamped, or of a later schema, as well.
        let mut stamped = update_journal(&fixture, "staged");
        stamped["minLauncher"] = json!(LATER_LAUNCHER);
        let mut later_schema = update_journal(&fixture, "staged");
        later_schema["schema"] = json!(JOURNAL_SCHEMA + 1);
        for (what, journal) in [("stamped", stamped), ("of a later schema", later_schema)] {
            write_journal(&fixture.root, UPDATE_JOURNAL, &pretty_json(&journal));
            let refused = sweep();
            assert!(
                matches!(refused, Err(RecoverError::NewerLauncher)),
                "a journal {what}: {refused:?}"
            );
            assert!(path.is_file(), "a journal {what}");
        }

        // Its own state again, the copy goes.
        fs::remove_dir_all(state.join(JOURNAL_DIR)).unwrap();
        assert_eq!(sweep().unwrap(), swept(&[&name], &[]));
        assert!(!path.exists());
    }

    #[test]
    fn a_busy_lock_defers_the_sweep() {
        let (_dir, fixture, folder) = installed();
        let name = retired(this_platform(), INSTALLED, "AbC123xy");
        let path = put_aside(&fixture.root, &name);
        let lock = folder.lock().unwrap();
        let sweep = sweep_within(&folder, HELD_WINDOW).unwrap();
        assert_eq!(
            sweep,
            RetiredSweep {
                removed: Vec::new(),
                kept: Vec::new(),
                lock_busy: true,
            }
        );
        assert!(path.is_file());
        drop(lock);
        let sweep = sweep_within(&folder, HELD_WINDOW).unwrap();
        assert_eq!(sweep, swept(&[&name], &[]));
    }

    #[test]
    fn an_installation_without_a_state_folder_has_nothing_to_sweep() {
        let dir = tempfile::tempdir().unwrap();
        let folder = InstallFolder::at(dir.path()).unwrap();
        let sweep = sweep_within(&folder, HELD_WINDOW).unwrap();
        assert_eq!(sweep, swept(&[], &[]));
        assert!(!dir.path().join(STATE_DIR).exists());
    }

    /// A launcher file for this platform: a tiny program of its kind, carrying a runtime.
    fn launcher_file() -> Vec<u8> {
        let platform = this_platform();
        let mut file = match platform {
            Platform::WindowsX64 => tiny_pe(),
            Platform::LinuxX64 => tiny_elf(),
        };
        let runtime = RuntimeFiles::standard(platform.as_str(), INSTALLED).zip();
        append_sections(&mut file, &[(RUNTIME_SECTION, &runtime)], 0);
        file
    }

    #[test]
    fn the_installed_copy_is_known_by_its_file_not_its_name() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path().join("Gauntlet Dark Legacy");
        let elsewhere = dir.path().join("Downloads");
        fs::create_dir(&root).unwrap();
        fs::create_dir(&elsewhere).unwrap();
        let platform = this_platform();
        let copy = root.join(installed_launcher_name(platform));
        fs::write(&copy, launcher_file()).unwrap();

        // The installed copy, its sections found as a launcher finds its own as it starts.
        let sections = Sections::of_path(&copy).unwrap().unwrap();
        assert!(is_installed_copy(sections.file(), &root, platform).unwrap());
        // The same file asked about through another spelling of its path: in upper case, which
        // Windows' file systems take for the same names; through a hard link's path on Linux.
        #[cfg(windows)]
        {
            let upper = PathBuf::from(root.to_string_lossy().to_uppercase());
            assert!(is_installed_copy(sections.file(), &upper, platform).unwrap());
        }
        #[cfg(unix)]
        {
            let linked = elsewhere.join("linked");
            fs::hard_link(&copy, &linked).unwrap();
            let own = File::open(&linked).unwrap();
            assert!(is_installed_copy(&own, &root, platform).unwrap());
        }
        // A copy of the same bytes elsewhere, as a downloaded launcher is, is another file.
        let version = Version::parse(INSTALLED).unwrap();
        let downloaded = elsewhere.join(launcher_asset(&version, platform));
        fs::copy(&copy, &downloaded).unwrap();
        let own = File::open(&downloaded).unwrap();
        assert!(!is_installed_copy(&own, &root, platform).unwrap());
        // An installation without a launcher copy has none for the file to be.
        assert!(!is_installed_copy(sections.file(), &elsewhere, platform).unwrap());
        // Once an update has put another file at the copy's name, the file opened before is no
        // longer the installed copy, though it is still the same file.
        let retired_copy = dir.path().join("retired");
        fs::rename(&copy, &retired_copy).unwrap();
        fs::copy(&downloaded, &copy).unwrap();
        assert!(!is_installed_copy(sections.file(), &root, platform).unwrap());
        drop(sections);

        // A link at the copy's name is not the file it leads to.
        let linked_root = dir.path().join("Linked");
        fs::create_dir(&linked_root).unwrap();
        let link = linked_root.join(installed_launcher_name(platform));
        if !symlink_file_where_allowed(&link, &retired_copy) {
            eprintln!("skipped: this account may not make a symbolic link to a file");
            return;
        }
        let own = File::open(&retired_copy).unwrap();
        assert!(!is_installed_copy(&own, &linked_root, platform).unwrap());
    }

    #[test]
    fn a_hand_over_is_needed_by_the_installed_copy_or_an_older_file() {
        let older = Version::parse(INSTALLED).unwrap();
        let installed = Version::parse(NEXT).unwrap();
        // The installed copy hands over, older or not: the copy at its name is another file now.
        assert!(hand_over_needed(true, &installed, &installed));
        assert!(hand_over_needed(true, &older, &installed));
        // Another file hands over when it is older than what it installed, and not otherwise.
        assert!(hand_over_needed(false, &older, &installed));
        assert!(!hand_over_needed(false, &installed, &installed));
    }

    #[test]
    fn the_hand_over_command_starts_its_program_by_its_path_in_the_root() {
        let dir = installation();
        let root = dir.path();
        let program = root.join(installed_launcher_name(this_platform()));
        let args = [OsString::from(AFTER_UPDATE_OPTION), OsString::from("4242")];
        let command = handover_command(&program, root, &args, None).unwrap();
        assert_eq!(command.get_program(), program.as_os_str());
        let given: Vec<_> = command.get_args().collect();
        assert_eq!(
            given,
            args.iter().map(OsString::as_os_str).collect::<Vec<_>>()
        );
        assert_eq!(command.get_current_dir(), Some(root));
        // Given no environment, it leaves this process's as it is.
        assert_eq!(command.get_envs().count(), 0);
        // Which folder a relative path would be found from is not certain.
        let relative = Path::new(installed_launcher_name(this_platform()));
        let error = handover_command(relative, root, &args, None).unwrap_err();
        assert_eq!(error.kind(), io::ErrorKind::InvalidInput, "{error}");
    }

    /// Starts the launcher copy of the installation at `root` by the command
    /// [`start_installed_launcher`] runs, given `env`, its output read as it comes and on Windows
    /// without a window, so that the test holds the copy and none outlives it.
    fn start_copy(root: &Path, env: &[(OsString, OsString)]) -> Started {
        let command = installed_launcher_command(root, this_platform(), &[], Some(env)).unwrap();
        #[cfg(windows)]
        let command = {
            use std::os::windows::process::CommandExt;
            use windows_sys::Win32::System::Threading::CREATE_NO_WINDOW;

            let mut command = command;
            command.creation_flags(CREATE_NO_WINDOW);
            command
        };
        Started::spawn(command)
    }

    /// Waits for `copy`, a stand-in started as an installation's launcher copy, to end well, and
    /// gives what it recorded in `record`.
    #[track_caller]
    fn recorded_by(mut copy: Started, record: &Path) -> StandInRecord {
        let status = copy.ended();
        assert!(status.success(), "{status}: {:?}", copy.seen);
        StandInRecord::read(record).unwrap()
    }

    #[test]
    fn the_installed_launcher_starts_with_nothing_to_wait_for() {
        let _one = crate::one_test_child();
        let dir = installation();
        let root = dir.path();
        let copy = root.join(installed_launcher_name(this_platform()));
        place_stand_in(&copy).unwrap();
        let records = tempfile::tempdir().unwrap();
        let record = records.path().join(RECORD);
        let environment = StandInAsk::recording(&record).environment(env::vars_os());
        let found = recorded_by(start_copy(root, &environment), &record);
        // Its own name alone, by its path, and so no launcher to wait for and no option to heed:
        // it opens as a launcher the player started.
        assert_eq!(found.args.len(), 1, "{:?}", found.args);
        assert!(Path::new(&found.args[0]).is_absolute(), "{:?}", found.args);
        assert_eq!(
            fs::canonicalize(&found.args[0]).unwrap(),
            fs::canonicalize(&copy).unwrap()
        );
        assert_eq!(
            fs::canonicalize(&found.folder).unwrap(),
            fs::canonicalize(root).unwrap()
        );
        #[cfg(target_os = "linux")]
        assert_eq!(found.descriptors, Some(vec![0, 1, 2]));
        remove_copy(&copy);
    }

    #[test]
    fn the_new_copy_gets_the_environment_given() {
        let _one = crate::one_test_child();
        let dir = installation();
        let root = dir.path();
        let copy = root.join(installed_launcher_name(this_platform()));
        place_stand_in(&copy).unwrap();
        let records = tempfile::tempdir().unwrap();
        let record = records.path().join(RECORD);
        // The environment the launcher was started with: this process's without a variable it
        // holds now, as one set after the start is missing from it, and with one it lacks.
        assert!(env::var_os(SET_LATER).is_some());
        assert!(env::var_os(GIVEN).is_none());
        let mut snapshot: Vec<(OsString, OsString)> = env::vars_os()
            .filter(|(name, _)| {
                !name
                    .to_str()
                    .is_some_and(|name| name.eq_ignore_ascii_case(SET_LATER))
            })
            .collect();
        snapshot.push((OsString::from(GIVEN), OsString::from(GIVEN_VALUE)));
        let environment = StandInAsk::recording(&record).environment(snapshot);
        let found = recorded_by(start_copy(root, &environment), &record);
        // Exactly what it was given, and nothing of this process's own besides.
        let given: BTreeMap<String, String> = environment
            .iter()
            .map(|(name, value)| {
                (
                    name.to_string_lossy().into_owned(),
                    value.to_string_lossy().into_owned(),
                )
            })
            .collect();
        assert_eq!(found.variables, given);
        assert_eq!(found.variables[GIVEN], GIVEN_VALUE);
        assert!(
            !found
                .variables
                .keys()
                .any(|name| name.eq_ignore_ascii_case(SET_LATER))
        );
        remove_copy(&copy);
    }

    #[test]
    fn a_hand_over_starter_refuses_nesting_and_a_second_start() {
        const STARTED_PID: u32 = 123;
        const NEXT_PID: u32 = 456;
        let dir = tempfile::tempdir().unwrap();
        let start = || hand_over(dir.path(), this_platform(), Some(&[]));
        with_handover_starter(
            |_| Ok(STARTED_PID),
            || {
                assert_eq!(start().unwrap(), STARTED_PID);
                let nested = std::panic::catch_unwind(|| {
                    with_handover_starter(|_| panic!("nested starter ran"), || ());
                });
                assert!(nested.is_err());
                assert_eq!(start().unwrap_err().kind(), io::ErrorKind::Other);
            },
        );
        assert_eq!(
            with_handover_starter(|_| Ok(NEXT_PID), start).unwrap(),
            NEXT_PID
        );
    }

    #[test]
    fn a_hand_over_starter_is_cleared_after_unwinding_before_use() {
        const STARTED_PID: u32 = 123;
        let unwound = std::panic::catch_unwind(|| {
            with_handover_starter(
                |_| panic!("unused starter ran"),
                || panic!("operation ended before starting"),
            );
        });
        assert!(unwound.is_err());
        let dir = tempfile::tempdir().unwrap();
        let pid = with_handover_starter(
            |_| Ok(STARTED_PID),
            || hand_over(dir.path(), this_platform(), Some(&[])),
        )
        .unwrap();
        assert_eq!(pid, STARTED_PID);
    }

    #[test]
    fn a_hand_over_forwards_the_snapshot_to_its_new_copy() {
        assert_waiting_copy(hand_over, AFTER_UPDATE_OPTION);
    }

    #[test]
    fn an_installed_hand_over_waits_for_its_caller_with_the_captured_environment() {
        assert_waiting_copy(hand_over_installed_launcher, AFTER_LAUNCHER_OPTION);
    }

    #[test]
    fn hand_over_and_play_starts_the_copy_with_the_play_option() {
        assert_waiting_copy(hand_over_and_play, PLAY_AFTER_UPDATE_OPTION);
    }

    type CopyStarter = fn(&Path, Platform, Option<&[(OsString, OsString)]>) -> io::Result<u32>;

    fn assert_waiting_copy(start: CopyStarter, option: &str) {
        let _one = crate::one_test_child();
        let dir = installation();
        let root = dir.path();
        let program = root.join(installed_launcher_name(this_platform()));
        place_stand_in(&program).unwrap();
        let records = tempfile::tempdir().unwrap();
        let record = records.path().join(RECORD);
        let mut snapshot: Vec<_> = env::vars_os()
            .filter(|(name, _)| {
                !name
                    .to_str()
                    .is_some_and(|name| name.eq_ignore_ascii_case(SET_LATER))
            })
            .collect();
        snapshot.push((OsString::from(GIVEN), OsString::from(GIVEN_VALUE)));
        let environment = StandInAsk::recording(&record).environment(snapshot);
        let held = Rc::new(RefCell::new(None));
        let child_slot = Rc::clone(&held);
        let pid = with_handover_starter(
            move |command| {
                #[cfg(windows)]
                let command = {
                    use std::os::windows::process::CommandExt;
                    use windows_sys::Win32::System::Threading::CREATE_NO_WINDOW;
                    let mut command = command;
                    command.creation_flags(CREATE_NO_WINDOW);
                    command
                };
                let child = Started::spawn(command);
                let pid = child.pid();
                *child_slot.borrow_mut() = Some(child);
                Ok(pid)
            },
            || start(root, this_platform(), Some(&environment)).unwrap(),
        );
        let child = held
            .borrow_mut()
            .take()
            .expect("the hand-over starts its copy");
        assert_eq!(pid, child.pid());
        let found = recorded_by(child, &record);
        assert_eq!(
            fs::canonicalize(&found.args[0]).unwrap(),
            fs::canonicalize(&program).unwrap()
        );
        assert_eq!(
            &found.args[1..],
            &[option.to_owned(), std::process::id().to_string()]
        );
        assert_eq!(
            fs::canonicalize(&found.folder).unwrap(),
            fs::canonicalize(root).unwrap()
        );
        let expected: BTreeMap<_, _> = environment
            .iter()
            .map(|(key, value)| {
                (
                    key.to_string_lossy().into_owned(),
                    value.to_string_lossy().into_owned(),
                )
            })
            .collect();
        assert_eq!(found.variables, expected);
        assert!(
            found
                .variables
                .keys()
                .all(|name| !name.eq_ignore_ascii_case(SET_LATER))
        );
        remove_copy(&program);
    }

    /// Checks that `refused` refused a launcher copy reached through the link at `link`, before
    /// anything started.
    #[track_caller]
    fn assert_refused_link(refused: io::Error, link: &Path) {
        assert_eq!(refused.kind(), io::ErrorKind::InvalidInput, "{refused}");
        match refused
            .get_ref()
            .and_then(|inner| inner.downcast_ref::<FilesError>())
        {
            Some(FilesError::Link { path }) => assert_eq!(path, link),
            other => panic!("{other:?}"),
        }
    }

    #[test]
    fn an_installed_hand_over_keeps_the_path_guards() {
        let dir = tempfile::tempdir().unwrap();
        let platform = this_platform();
        let root = dir.path().join("install");
        fs::create_dir(&root).unwrap();
        let copy = root.join(installed_launcher_name(platform));
        let target = dir.path().join("kept");
        fs::create_dir(&target).unwrap();
        fs::write(target.join("data"), b"unchanged").unwrap();
        with_handover_starter(
            |_| panic!("an invalid copy reached spawn"),
            || {
                let start = || hand_over_installed_launcher(&root, platform, Some(&[]));
                assert_eq!(start().unwrap_err().kind(), io::ErrorKind::NotFound);
                fs::create_dir(&copy).unwrap();
                assert_eq!(start().unwrap_err().kind(), io::ErrorKind::InvalidInput);
                fs::remove_dir(&copy).unwrap();
                link_folder(&copy, &target).unwrap();
                assert_refused_link(start().unwrap_err(), &copy);
                let regular = dir.path().join("regular");
                fs::create_dir(&regular).unwrap();
                fs::write(
                    regular.join(installed_launcher_name(platform)),
                    b"synthetic copy",
                )
                .unwrap();
                let linked = dir.path().join("linked");
                link_folder(&linked, &regular).unwrap();
                assert_refused_link(
                    hand_over_installed_launcher(&linked, platform, Some(&[])).unwrap_err(),
                    &linked,
                );
            },
        );
        assert_eq!(fs::read(target.join("data")).unwrap(), b"unchanged");
    }

    #[test]
    fn a_linked_copy_is_not_started() {
        let platform = this_platform();
        let dir = tempfile::tempdir().unwrap();
        let records = tempfile::tempdir().unwrap();
        let record = records.path().join(RECORD);
        let environment = StandInAsk::recording(&record).environment(env::vars_os());
        let start = |root: &Path| start_installed_launcher(root, platform, Some(&environment));

        // A copy that is a file, in an installation reached through a link to its folder.
        let installed = dir.path().join("Installed");
        fs::create_dir_all(installed.join(STATE_DIR)).unwrap();
        let copy = launcher_copy_in(&installed);
        let linked = dir.path().join("Linked");
        link_folder(&linked, &installed).unwrap();
        assert_refused_link(start(&linked).unwrap_err(), &linked);

        // A folder at the copy's name, and then nothing there.
        let other = dir.path().join("Other");
        fs::create_dir_all(other.join(STATE_DIR)).unwrap();
        let name = other.join(installed_launcher_name(platform));
        fs::create_dir(&name).unwrap();
        let refused = start(&other).unwrap_err();
        assert_eq!(refused.kind(), io::ErrorKind::InvalidInput, "{refused}");
        fs::remove_dir(&name).unwrap();
        let refused = start(&other).unwrap_err();
        assert_eq!(refused.kind(), io::ErrorKind::NotFound, "{refused}");

        // A link at the copy's name, to a copy that is a file, where this account may make one.
        if symlink_file_where_allowed(&name, &copy) {
            assert_refused_link(start(&other).unwrap_err(), &name);
        } else {
            eprintln!("skipped: this account may not make a symbolic link to a file");
        }
        // None of them started.
        assert!(!record.exists());
        remove_copy(&copy);
    }

    #[cfg(windows)]
    #[test]
    fn a_hand_over_without_a_console_makes_no_window() {
        use windows_sys::Win32::System::Threading::CREATE_NO_WINDOW;

        // The command takes `handover_flags(platform::has_console())`; std's command gives no way
        // to read its flags back, so the rule is held here.
        assert_eq!(
            super::handover_flags(false) & CREATE_NO_WINDOW,
            CREATE_NO_WINDOW
        );
        assert_eq!(super::handover_flags(true) & CREATE_NO_WINDOW, 0);
    }

    #[cfg(windows)]
    #[test]
    fn a_hand_over_under_a_filtered_token_renames_waits_and_removes() {
        use windows_sys::Win32::Foundation::ERROR_PRIVILEGE_NOT_HELD;

        // As a standard user's session runs it: the old copy, and the new one it starts, which
        // inherits its token, hold the Administrators group only to deny and run at Medium
        // integrity, as UAC filters an administrator's token; the running copy's rename, the wait
        // for it with the right to end it, and the removal of its retired file go through all the
        // same. Their token's default DACL grants its user, as a standard user's does, whatever
        // this test's own grants. They run on a window station and desktop made for them that
        // grant their token's user, as a standard user's desktop grants that user's logon, since
        // the ones this test runs on need not.
        let _one = crate::one_test_child();
        let dir = installation();
        let root = dir.path();
        let copy = launcher_copy_in(root);
        let retired_name = retired(this_platform(), "0.9.0", "AbC123xy");
        let logs = tempfile::tempdir().unwrap();
        let log = logs.path().join(HANDOVER_LOG);
        let output = fs::OpenOptions::new()
            .append(true)
            .create_new(true)
            .open(&log)
            .unwrap();
        let args = ["--exact", FILTERED_OLD_COPY, "--test-threads", "1"].map(OsString::from);
        let env = [
            (OsString::from(FILTERED), OsString::from(&retired_name)),
            (OsString::from(FILTERED_LOG), log.clone().into_os_string()),
        ];
        let old_copy = match crate::platform::spawn_filtered(&copy, &args, &env, &output) {
            Ok(old_copy) => old_copy,
            Err(error) if error.raw_os_error() == Some(ERROR_PRIVILEGE_NOT_HELD.cast_signed()) => {
                eprintln!("skipped: this account may not start a program under another token");
                remove_copy(&copy);
                return;
            }
            Err(error) => panic!("{}: {error}", copy.display()),
        };
        drop(output);
        let place = old_copy.place().to_owned();
        eprintln!("started {place}");
        let ended = old_copy.wait(CHILD_DEADLINE);
        // Held from here on, so that a failure below still ends the new copy.
        let new_copy = NewCopy::named_in(&log_lines(&log), &copy);
        let code = ended.unwrap_or_else(|error| panic!("{error}; {place}: {:#?}", log_lines(&log)));
        assert_eq!(
            code,
            0,
            "exit code {code:#010x}; {place}: {:#?}",
            log_lines(&log)
        );
        assert!(
            new_copy.ended_within(CHILD_DEADLINE),
            "{place}: {:#?}",
            log_lines(&log)
        );
        drop(new_copy);

        let lines = log_lines(&log);
        for role in [OLD_COPY, NEW_COPY] {
            assert_eq!(
                line_after(&lines, &format!("{role}{ADMINISTRATORS}")),
                "false"
            );
            assert_eq!(
                line_after(&lines, &format!("{role}{INTEGRITY}")),
                crate::platform::MEDIUM_INTEGRITY.to_string()
            );
        }
        // The wait's open of the old copy carries the right to end it, which a launcher still
        // running at the limit is ended by, though this one exits in time.
        assert_eq!(line_after(&lines, &format!("{NEW_COPY}{CAN_END}")), "true");
        // The new copy waited for the old one while it still ran, not for one already gone.
        let waited: u64 = line_after(&lines, &format!("{NEW_COPY}{ANSWER}"))
            .strip_prefix(EXITED)
            .and_then(|millis| millis.parse().ok())
            .unwrap_or_else(|| panic!("{lines:#?}"));
        assert!(
            Duration::from_millis(waited) >= LEAST_WAITED,
            "waited {waited} ms: {lines:#?}"
        );
        assert_eq!(
            line_after(&lines, &format!("{NEW_COPY}{SWEPT}")),
            format!("removed [{retired_name:?}], kept [], lockBusy false")
        );
        // The new copy stands at the launcher's name, and no retired copy is left.
        assert_eq!(
            fs::read(&copy).unwrap(),
            fs::read(env::current_exe().unwrap()).unwrap()
        );
        let state = root.join(STATE_DIR);
        let left: Vec<_> = fs::read_dir(&state)
            .unwrap()
            .map(|entry| entry.unwrap().file_name())
            .filter(|name| name.to_string_lossy().starts_with("retired-"))
            .collect();
        assert!(left.is_empty(), "{left:?}");
        remove_copy(&copy);
    }

    /// The lines of the log at `log` so far, blank ones left out.
    #[cfg(windows)]
    fn log_lines(log: &Path) -> Vec<String> {
        String::from_utf8_lossy(&fs::read(log).unwrap_or_default())
            .lines()
            .filter(|line| !line.is_empty())
            .map(str::to_owned)
            .collect()
    }

    /// What follows `start` on the first of `lines` that starts with it.
    #[cfg(windows)]
    #[track_caller]
    fn line_after<'a>(lines: &'a [String], start: &str) -> &'a str {
        lines
            .iter()
            .find_map(|line| line.strip_prefix(start))
            .unwrap_or_else(|| panic!("no line {start:?}: {lines:#?}"))
    }

    /// The new copy of a filtered hand-over, opened by the id the old copy gave, while it runs
    /// from the installation's launcher copy: given a moment to end and ended otherwise when
    /// dropped, so that none outlives its test.
    #[cfg(windows)]
    struct NewCopy(Option<crate::platform::ProcessHandle>);

    #[cfg(windows)]
    impl NewCopy {
        /// The new copy the old copy named among `lines` as the one it started, when it still runs
        /// from `copy`: none when the old copy named none, when no process has the id, or when the
        /// one that has it runs another file, as a process that took the id after the copy ended
        /// does.
        fn named_in(lines: &[String], copy: &Path) -> NewCopy {
            use crate::platform::{OpenedProcess, open_process, process_image};

            let started = format!("{OLD_COPY}{HANDED_OVER}");
            let pid = lines
                .iter()
                .find_map(|line| line.strip_prefix(&started)?.parse().ok());
            let Some(Ok(OpenedProcess::Open(process))) = pid.map(|pid| open_process(pid, false))
            else {
                return NewCopy(None);
            };
            let runs_the_copy = process_image(&process).is_ok_and(|image| {
                super::same_path(
                    &strip_verbatim(&super::image_in_full(&image)),
                    &strip_verbatim(&super::in_full(copy)),
                )
            });
            NewCopy(runs_the_copy.then_some(process))
        }

        /// Whether it has ended within `within`, or was not running.
        fn ended_within(&self, within: Duration) -> bool {
            self.0.as_ref().is_none_or(|process| {
                crate::platform::wait_process(process, within).unwrap_or(false)
            })
        }
    }

    #[cfg(windows)]
    impl Drop for NewCopy {
        fn drop(&mut self) {
            if let Some(process) = &self.0
                && !self.ended_within(NEW_COPY_END)
            {
                let _ = crate::platform::end_process(process, super::ENDED_EXIT_CODE);
                let _ = crate::platform::wait_process(process, NEW_COPY_END);
            }
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn a_handed_over_child_sees_only_its_standard_descriptors_and_runs_in_the_root() {
        let _one = crate::one_test_child();
        let dir = installation();
        let root = dir.path();
        // A descriptor this process holds without close-on-exec, as a library may leave one, which
        // a program started from here would otherwise inherit.
        let held = tempfile::tempfile().unwrap();
        let leaked = crate::platform::leak_descriptor(&held).unwrap();
        let args = ["--exact", REPORTER, "--test-threads", "1"].map(OsString::from);
        let command = handover_command(&env::current_exe().unwrap(), root, &args, None).unwrap();
        let mut child = Started::spawn(command);
        let descriptors = child.line_starting(DESCRIPTORS);
        assert_eq!(
            &descriptors[DESCRIPTORS.len()..],
            STANDARD_DESCRIPTORS,
            "{:?}",
            child.seen
        );
        let input = child.line_starting(INPUT);
        assert_eq!(&input[INPUT.len()..], NOTHING_TO_READ);
        let folder = child.line_starting(FOLDER);
        assert_eq!(
            Path::new(&folder[FOLDER.len()..]),
            fs::canonicalize(root).unwrap()
        );
        let status = child.ended();
        assert!(status.success(), "{status}: {:?}", child.seen);
        drop(leaked);
    }
}
