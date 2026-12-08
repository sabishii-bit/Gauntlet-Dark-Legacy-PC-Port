//! The shared rules for finishing a launcher hand-over, reading the starts a launcher is handed by
//! another launcher or by the game, deciding when a recovery hands over, and sweeping the web-view
//! profiles of other launcher versions.

use std::ffi::{OsStr, OsString};
use std::fs::{self, Metadata};
use std::io;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};
use std::{env, process};

use gdl_files::{FilesError, UserFolder};
use gdl_install::{
    AFTER_GAME_OPTION, AFTER_LAUNCHER_OPTION, AFTER_UPDATE_OPTION, FolderError, InstallFolder,
    LockError, PLAY_AFTER_UPDATE_OPTION, PREVIOUS_WAIT_LIMIT, Previous, RETIRED_DELETE_INTERVAL,
    RETIRED_DELETE_WINDOW, RecoverError, Recovered, RetiredSweep, UpdateRecovery,
    installed_launcher_name, is_installed_copy, wait_for_previous,
};
use gdl_release::{Platform, Version};

use crate::headless::OwnFile;

/// How a refusal names a process, which has no path of its own.
const PROCESS: &str = "process";

/// How long the game waits for a launcher it handed a plain start to: one that has ended by then
/// is taken as refusing the start, and the game plays it itself.
pub const GAME_ACCEPT_WAIT: Duration = Duration::from_millis(1500);

/// How long after its own start a launcher the game handed its start to stays before it plays the
/// game itself, when it could not wait for the game: past the game's own wait, so that the game
/// has taken the start as accepted and gone, never playing beside it.
pub const PAST_GAME_ACCEPT_WAIT: Duration = Duration::from_millis(2500);

/// Windows marks every reparse point, not only symbolic links and junctions, with this attribute.
#[cfg(windows)]
const FILE_ATTRIBUTE_REPARSE_POINT: u32 = 0x400;

/// What a window's hand-over found, keeping the predecessor's outcome even if the sweep refused.
#[derive(Debug)]
pub struct AfterUpdate {
    /// What became of the previous launcher.
    pub previous: Previous,
    /// What the retired-copy sweep did, absent when it refused.
    pub swept: Option<RetiredSweep>,
    /// When the wait began, for measuring how long the hand-over took to show its page.
    pub waited_from: Instant,
}

/// The predecessor's id when `args` is exactly `--after-update <pid>` and names another process.
pub fn after_update_args(args: &[OsString]) -> Option<u32> {
    predecessor_args(args, AFTER_UPDATE_OPTION)
}

/// The predecessor for a normal installation opening that waits for the current launcher.
pub fn after_launcher_args(args: &[OsString]) -> Option<u32> {
    predecessor_args(args, AFTER_LAUNCHER_OPTION)
}

/// The game's id when `args` is exactly `--after-game <pid>` and names another process: a plain
/// start of the game, handed to the launcher to check for an update and then play.
pub fn after_game_args(args: &[OsString]) -> Option<u32> {
    predecessor_args(args, AFTER_GAME_OPTION)
}

/// The predecessor's id when `args` is exactly `--play-after-update <pid>` and names another
/// process: the copy an automatic update put in place, which plays once it has finished the
/// hand-over.
pub fn play_after_update_args(args: &[OsString]) -> Option<u32> {
    predecessor_args(args, PLAY_AFTER_UPDATE_OPTION)
}

fn predecessor_args(args: &[OsString], expected: &str) -> Option<u32> {
    let [option, pid] = args else {
        return None;
    };
    if option != expected {
        return None;
    }
    process_id(pid).filter(|&pid| pid != process::id())
}

/// A nonzero process id written in decimal ASCII, without a sign or surrounding whitespace.
pub(crate) fn process_id(value: &OsStr) -> Option<u32> {
    value
        .to_str()
        .filter(|digits| digits.bytes().all(|byte| byte.is_ascii_digit()))
        .and_then(|digits| digits.parse().ok())
        .filter(|&pid| pid != 0)
}

/// Waits for the predecessor as both programs do, with the launcher's bounded wait and identity
/// checks before a process that remains at the limit may be ended.
pub fn wait_previous(pid: u32, root: &Path) -> io::Result<Previous> {
    wait_for_previous(pid, PREVIOUS_WAIT_LIMIT, root)
}

/// What the profile sweep did with one entry, whose name is kept for the launcher's log.
#[derive(Debug, PartialEq, Eq)]
pub enum ProfileSwept {
    /// A real folder named by another launcher version was removed.
    Removed(String),
    /// The running version, an unrecognised name, a link or something other than a folder stays.
    Kept(String),
    /// An entry could not be inspected or removed; a later start can try again.
    Left {
        /// The entry's name, rendered lossily only for the log.
        name: String,
        /// What the filesystem refused.
        why: Box<str>,
    },
}

/// Removes real folders under `profiles` named by versions other than `running`. Links and
/// reparse points stay, as do names that are not versions. The folder itself must be real;
/// ancestors above it may be linked, as for the launcher's other per-user files.
pub fn sweep_profiles(profiles: &Path, running: &Version) -> Result<Vec<ProfileSwept>, FilesError> {
    let folder = UserFolder::at(profiles)?;
    let root = folder.path();
    check_profiles(root)?;
    let entries = fs::read_dir(root).map_err(|source| profile_error(root, source))?;
    let mut names = entries
        .map(|entry| entry.map(|entry| entry.file_name()))
        .collect::<io::Result<Vec<_>>>()
        .map_err(|source| profile_error(root, source))?;
    names.sort();
    names
        .into_iter()
        .map(|name| sweep_profile(root, &name, running))
        .collect()
}

/// Refuses a link or file that has replaced the profiles folder since it was opened.
fn check_profiles(root: &Path) -> Result<(), FilesError> {
    let metadata = fs::symlink_metadata(root).map_err(|source| profile_error(root, source))?;
    if is_link(&metadata) {
        return Err(FilesError::Link {
            path: root.to_path_buf(),
        });
    }
    if !metadata.is_dir() {
        return Err(profile_error(root, io::ErrorKind::NotADirectory.into()));
    }
    Ok(())
}

/// Sweeps an entry by its filesystem name; lossy text is used only to report what happened.
fn sweep_profile(root: &Path, name: &OsStr, running: &Version) -> Result<ProfileSwept, FilesError> {
    check_profiles(root)?;
    let shown = name.to_string_lossy().into_owned();
    let Some(version) = name.to_str().and_then(|name| Version::parse(name).ok()) else {
        return Ok(ProfileSwept::Kept(shown));
    };
    // Versions differing only in build metadata compare equal: keep those profiles too.
    if version == *running {
        return Ok(ProfileSwept::Kept(shown));
    }
    let path = root.join(name);
    let result = fs::symlink_metadata(&path).and_then(|metadata| {
        if is_link(&metadata) || !metadata.is_dir() {
            return Ok(ProfileSwept::Kept(shown.clone()));
        }
        // remove_dir_all does not follow links inside the tree.
        fs::remove_dir_all(&path).map(|()| ProfileSwept::Removed(shown.clone()))
    });
    Ok(result.unwrap_or_else(|error| ProfileSwept::Left {
        name: shown,
        why: error.to_string().into_boxed_str(),
    }))
}

/// Whether metadata describes a link, including any Windows reparse point.
fn is_link(metadata: &Metadata) -> bool {
    #[cfg(windows)]
    {
        use std::os::windows::fs::MetadataExt;

        metadata.file_attributes() & FILE_ATTRIBUTE_REPARSE_POINT != 0
    }
    #[cfg(not(windows))]
    {
        metadata.is_symlink()
    }
}

/// A filesystem refusal naming the profiles folder that was being inspected.
fn profile_error(path: &Path, source: io::Error) -> FilesError {
    FilesError::Io {
        path: path.to_path_buf(),
        source,
    }
}

/// Whether the program's own file, `own` as it was opened when the program started, is the
/// launcher copy of the installation at `root`, for a launcher built for `platform`: told by the
/// file and not its name, so that it can be told before a job moves the copy aside. A file whose
/// sections could not be found is none, since an install copies the launcher file whole with its
/// sections and nothing else is ever put at the copy's name; and so is every file on a system no
/// release is built for. What the system answers a look at the copy is refused as `refused` makes
/// a refusal of the copy's path and that answer.
pub fn was_installed_copy<E>(
    own: &OwnFile,
    root: &Path,
    platform: Option<Platform>,
    refused: impl FnOnce(PathBuf, io::Error) -> E,
) -> Result<bool, E> {
    let (Ok(Some(sections)), Some(platform)) = (own, platform) else {
        return Ok(false);
    };
    is_installed_copy(sections.file(), root, platform)
        .map_err(|source| refused(root.join(installed_launcher_name(platform)), source))
}

/// Whether a program whose own file `was_installed_copy` of an installation hands over to that
/// installation's launcher copy once a recovery of it did `recovered`: when the recovery took an
/// update back and put the installed copy back in its place from its retired name, which leaves
/// this program running from a retired name of its own. A copy put back stands at the
/// installation's top to hand over to; an update that found no copy there to move aside put none
/// back, and then nothing is handed over to.
pub fn hands_over(was_installed_copy: bool, recovered: &Recovered) -> bool {
    was_installed_copy
        && matches!(
            recovered.update,
            UpdateRecovery::RolledBack {
                launcher_restored: true,
                ..
            }
        )
}

/// The folder of the program's own file, by the path the system gives for this process's program:
/// a hand-over starts the installation's launcher copy at the installation's top, so this is the
/// installation the copy belongs to. A path the system will not give is refused as what it
/// answered when asked about this process.
pub fn own_folder() -> Result<PathBuf, RecoverError> {
    let program = env::current_exe().map_err(|source| process_refusal(process::id(), source))?;
    program.parent().map(Path::to_path_buf).ok_or_else(|| {
        let source = io::Error::new(
            io::ErrorKind::InvalidData,
            "the program's own file has no folder",
        );
        process_refusal(process::id(), source)
    })
}

/// A refusal of what the system answered when asked about the process whose id is `pid`, which has
/// no path of its own: it is named by that id, as `process <pid>`.
pub(crate) fn process_refusal(pid: u32, source: io::Error) -> RecoverError {
    RecoverError::Io {
        path: PathBuf::from(format!("{PROCESS} {pid}")),
        source,
    }
}

/// Removes the retired launcher copies of the installation at `root` that no journal names, for
/// the launcher of version `running`, as [`gdl_install::sweep_retired`] removes them. A folder
/// that is not there, or is no folder, holds no state folder and so nothing to sweep, as a
/// recovery finds it; one with a link on its path is refused as a recovery refuses it.
pub fn sweep_retired(root: &Path, running: &Version) -> Result<RetiredSweep, RecoverError> {
    let folder = match InstallFolder::at(root) {
        Ok(folder) => folder,
        Err(FolderError::Absent { .. } | FolderError::NotDirectory { .. }) => {
            return Ok(RetiredSweep {
                removed: Vec::new(),
                kept: Vec::new(),
                lock_busy: false,
            });
        }
        Err(FolderError::Links { path }) => {
            return Err(RecoverError::Lock(LockError::Links { path }));
        }
        Err(FolderError::Io { path, source }) => return Err(RecoverError::Io { path, source }),
    };
    gdl_install::sweep_retired(
        &folder,
        running,
        RETIRED_DELETE_WINDOW,
        RETIRED_DELETE_INTERVAL,
    )
}

#[cfg(test)]
mod tests {
    use std::ffi::{OsStr, OsString};
    use std::fs;
    use std::path::Path;
    use std::time::{Duration, Instant};

    use gdl_files::{FilesError, UserFolder};
    use gdl_fixtures::{InstallFixture, RuntimeFiles, link_folder, snapshot};
    use gdl_install::{PREVIOUS_WAIT_LIMIT, Previous, RecoverError, wait_for_previous};
    use gdl_release::{Platform, Version};

    use super::{
        AfterUpdate, GAME_ACCEPT_WAIT, PAST_GAME_ACCEPT_WAIT, ProfileSwept, after_game_args,
        after_launcher_args, after_update_args, play_after_update_args, sweep_profile,
        sweep_profiles, sweep_retired, wait_previous,
    };
    use crate::extraction::vectors::not_unicode;

    /// The launcher version whose profile the tests keep.
    const RUNNING: &str = "1.0.0-beta";

    /// The names the launcher and the game both spell, the option the game hands its start over
    /// with among them.
    const VECTORS: &str = include_str!(concat!(
        env!("CARGO_MANIFEST_DIR"),
        "/../../../../tests/scripts/data/launcher/launch-ini-vectors.json"
    ));

    /// A reader of the arguments a launcher may be started with to wait for another process.
    type StartArgs = fn(&[OsString]) -> Option<u32>;

    /// Every such start: its option and the reader that takes it.
    const STARTS: [(&str, StartArgs); 4] = [
        (gdl_install::AFTER_UPDATE_OPTION, after_update_args),
        (gdl_install::AFTER_LAUNCHER_OPTION, after_launcher_args),
        (gdl_install::AFTER_GAME_OPTION, after_game_args),
        (
            gdl_install::PLAY_AFTER_UPDATE_OPTION,
            play_after_update_args,
        ),
    ];

    fn running() -> Version {
        Version::parse(RUNNING).unwrap()
    }

    /// Makes a profile holding a nested file, so a successful sweep must remove its whole tree.
    fn profile(root: &Path, name: impl AsRef<Path>) {
        let cache = root.join(name).join("cache");
        fs::create_dir_all(&cache).unwrap();
        fs::write(cache.join("data"), b"synthetic profile").unwrap();
    }

    #[test]
    fn after_update_args_takes_exactly_one_pid_and_not_its_own() {
        assert_predecessor_args(gdl_install::AFTER_UPDATE_OPTION, after_update_args);
    }

    #[test]
    fn after_launcher_args_takes_exactly_one_pid_and_not_its_own() {
        assert_predecessor_args(gdl_install::AFTER_LAUNCHER_OPTION, after_launcher_args);
        assert_only_its_own(gdl_install::AFTER_LAUNCHER_OPTION, after_launcher_args);
    }

    #[test]
    fn after_game_args_take_exactly_the_option_and_another_pid() {
        assert_predecessor_args(gdl_install::AFTER_GAME_OPTION, after_game_args);
        assert_only_its_own(gdl_install::AFTER_GAME_OPTION, after_game_args);
    }

    #[test]
    fn play_after_update_args_likewise() {
        assert_predecessor_args(
            gdl_install::PLAY_AFTER_UPDATE_OPTION,
            play_after_update_args,
        );
        assert_only_its_own(
            gdl_install::PLAY_AFTER_UPDATE_OPTION,
            play_after_update_args,
        );
    }

    #[test]
    fn the_game_s_accept_wait_is_the_shared_vectors_wait() {
        let vectors: serde_json::Value = serde_json::from_str(VECTORS).unwrap();
        let wait = vectors["limits"]["launcherAcceptWaitMs"]
            .as_u64()
            .expect("the shared vectors give the game's wait");
        assert_eq!(GAME_ACCEPT_WAIT, Duration::from_millis(wait));
        // A launcher that stays this long has outlasted it, with a margin for its own start.
        assert!(PAST_GAME_ACCEPT_WAIT >= GAME_ACCEPT_WAIT + Duration::from_millis(500));
    }

    #[test]
    fn the_after_game_option_is_the_shared_vectors_name() {
        let vectors: serde_json::Value = serde_json::from_str(VECTORS).unwrap();
        let named = vectors["names"]["afterGameOption"]
            .as_str()
            .expect("the shared vectors name the option");
        assert_eq!(named, gdl_install::AFTER_GAME_OPTION);
        // The game's own spelling, with its id after it, is the start the launcher takes.
        let pid = another_pid();
        assert_eq!(
            after_game_args(&[named.into(), pid.to_string().into()]),
            Some(pid)
        );
    }

    /// A process id that is not this process's own.
    fn another_pid() -> u32 {
        std::process::id().checked_add(1).unwrap_or(1)
    }

    /// Checks that `parse` takes no other start's option, and that no other start's reader takes
    /// `option`, its own.
    #[track_caller]
    fn assert_only_its_own(option: &str, parse: StartArgs) {
        let pid = OsString::from(another_pid().to_string());
        for (other, other_parse) in STARTS {
            let own = other == option;
            assert_eq!(
                parse(&[other.into(), pid.clone()]).is_some(),
                own,
                "{option}'s reader given {other}"
            );
            assert_eq!(
                other_parse(&[option.into(), pid.clone()]).is_some(),
                own,
                "{other}'s reader given {option}"
            );
        }
    }

    fn assert_predecessor_args(option: &str, parse: fn(&[OsString]) -> Option<u32>) {
        for (text, pid) in [("1", 1), ("007", 7), ("4294967295", u32::MAX)] {
            let args = [option.into(), text.into()];
            assert_eq!(parse(&args), (pid != std::process::id()).then_some(pid));
        }
        let own = std::process::id().to_string();
        for text in [
            "",
            "0",
            "00",
            "+1",
            "-1",
            " 1",
            "1 ",
            "1.0",
            "1e3",
            "0x10",
            "\u{0661}",
            "4294967296",
            "99999999999999999999",
            &own,
        ] {
            let args = [option.into(), text.into()];
            assert_eq!(parse(&args), None, "{text:?}");
        }
        for args in [
            vec![],
            vec![option.into()],
            vec!["--version".into(), "7".into()],
            vec!["7".into(), option.into()],
            vec![option.into(), "7".into(), "--json".into()],
            vec![option.into(), "7".into(), "8".into()],
            vec![option.into(), not_unicode()],
        ] {
            assert_eq!(parse(&args), None, "{args:?}");
        }
    }

    #[test]
    fn the_window_s_wait_is_the_headless_one() {
        let dir = tempfile::tempdir().unwrap();
        // This process cannot precede itself, so neither call waits or ends another process.
        let pid = std::process::id();
        let waited_from = Instant::now();
        let previous = wait_previous(pid, dir.path()).unwrap();
        assert_eq!(
            previous,
            wait_for_previous(pid, PREVIOUS_WAIT_LIMIT, dir.path()).unwrap()
        );
        assert!(matches!(previous, Previous::Newer | Previous::Unknown));
        let after = AfterUpdate {
            previous,
            swept: Some(sweep_retired(dir.path(), &running()).unwrap()),
            waited_from,
        };
        assert_eq!(after.previous, previous);
        let swept = after.swept.unwrap();
        assert!(swept.removed.is_empty() && swept.kept.is_empty() && !swept.lock_busy);
        assert_eq!(after.waited_from, waited_from);
        assert!(fs::read_dir(dir.path()).unwrap().next().is_none());
    }

    #[test]
    fn a_refused_sweep_keeps_the_previous_outcome() {
        let Some(platform) = Platform::of_this_build() else {
            eprintln!("no release platform for this build");
            return;
        };
        let dir = tempfile::tempdir().unwrap();
        let fixture = InstallFixture::write(
            &dir.path().join("install"),
            RuntimeFiles::standard(platform.as_str(), "1.0.1"),
        )
        .unwrap();
        let waited_from = Instant::now();
        let previous = wait_previous(std::process::id(), &fixture.root).unwrap();
        let swept = sweep_retired(&fixture.root, &running());
        assert!(matches!(swept, Err(RecoverError::OlderLauncher { .. })));
        let after = AfterUpdate {
            previous,
            swept: swept.ok(),
            waited_from,
        };
        assert_eq!(after.previous, previous);
        assert!(after.swept.is_none());
        assert_eq!(after.waited_from, waited_from);
    }

    #[test]
    fn the_sweep_keeps_this_version_and_removes_others() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path().join("webview");
        for name in [RUNNING, "0.9.0", "1.0.0", "2.0.0", "1.0.0-beta+another"] {
            profile(&root, name);
        }
        let current = snapshot(&root.join(RUNNING)).unwrap();
        assert_eq!(
            sweep_profiles(&root, &running()).unwrap(),
            vec![
                ProfileSwept::Removed("0.9.0".into()),
                ProfileSwept::Removed("1.0.0".into()),
                ProfileSwept::Kept(RUNNING.into()),
                ProfileSwept::Kept("1.0.0-beta+another".into()),
                ProfileSwept::Removed("2.0.0".into()),
            ]
        );
        assert_eq!(snapshot(&root.join(RUNNING)).unwrap(), current);
        assert_eq!(
            sweep_profiles(&root, &running()).unwrap(),
            vec![
                ProfileSwept::Kept(RUNNING.into()),
                ProfileSwept::Kept("1.0.0-beta+another".into()),
            ]
        );
    }

    #[test]
    fn only_version_named_folders_are_removed() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path().join("webview");
        let mut names: Vec<OsString> = ["notes", "v1.0.0", "1.0", "01.0.0", "1.0.0.0"]
            .into_iter()
            .map(Into::into)
            .collect();
        #[cfg(unix)]
        names.push("1.0.0 ".into());
        names.push(not_unicode());
        for name in &names {
            profile(&root, name);
        }
        let outside = dir.path().join("outside");
        profile(&outside, "kept");
        link_folder(&root.join("0.7.0"), &outside).unwrap();
        fs::write(root.join("0.8.0"), b"not a profile").unwrap();
        names.extend(["0.7.0".into(), "0.8.0".into()]);
        names.sort();
        let before = snapshot(dir.path()).unwrap();
        let expected: Vec<_> = names
            .iter()
            .map(|name| ProfileSwept::Kept(name.to_string_lossy().into_owned()))
            .collect();
        assert_eq!(sweep_profiles(&root, &running()).unwrap(), expected);
        assert_eq!(snapshot(dir.path()).unwrap(), before);
    }

    #[test]
    fn a_linked_profiles_folder_is_not_swept() {
        let dir = tempfile::tempdir().unwrap();
        let target = dir.path().join("target");
        profile(&target, "0.9.0");
        let root = dir.path().join("webview");
        link_folder(&root, &target).unwrap();
        let before = snapshot(&target).unwrap();
        for path in [&root, &root.join("."), &root.join("")] {
            assert!(
                matches!(sweep_profiles(path, &running()), Err(FilesError::Link { path }) if path == root)
            );
        }
        assert_eq!(snapshot(&target).unwrap(), before);
    }

    #[test]
    fn linked_ancestors_are_followed_but_links_inside_a_profile_are_not() {
        let dir = tempfile::tempdir().unwrap();
        let real = dir.path().join("real");
        profile(&real.join("webview"), "0.9.0");
        let ancestor = dir.path().join("ancestor");
        link_folder(&ancestor, &real).unwrap();
        let outside = dir.path().join("outside");
        profile(&outside, "kept");
        link_folder(&real.join("webview/0.9.0/linked"), &outside).unwrap();
        let before = snapshot(&outside).unwrap();
        assert_eq!(
            sweep_profiles(&ancestor.join("webview"), &running()).unwrap(),
            vec![ProfileSwept::Removed("0.9.0".into())]
        );
        assert_eq!(snapshot(&outside).unwrap(), before);
        assert!(!real.join("webview/0.9.0").exists());
    }

    #[test]
    fn a_profiles_folder_replaced_by_a_link_is_refused_before_an_entry() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path().join("webview");
        profile(&root, "0.9.0");
        let opened = UserFolder::at(&root).unwrap();
        let moved = dir.path().join("moved");
        fs::rename(&root, &moved).unwrap();
        link_folder(&root, &moved).unwrap();
        let before = snapshot(&moved).unwrap();
        assert!(
            matches!(sweep_profile(opened.path(), OsStr::new("0.9.0"), &running()), Err(FilesError::Link { path }) if path == root)
        );
        assert_eq!(snapshot(&moved).unwrap(), before);
    }

    #[test]
    fn an_absent_profiles_folder_is_created_and_a_file_is_refused() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path().join("webview");
        assert!(sweep_profiles(&root, &running()).unwrap().is_empty());
        fs::remove_dir(&root).unwrap();
        fs::write(&root, b"keep").unwrap();
        assert!(
            matches!(sweep_profiles(&root, &running()), Err(FilesError::Io { path, .. }) if path == root)
        );
        assert_eq!(fs::read(&root).unwrap(), b"keep");
    }

    #[test]
    fn a_profile_that_cannot_be_removed_is_left_for_the_next_sweep() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path().join("webview");
        profile(&root, "0.9.0");
        profile(&root, "0.8.0");
        #[cfg(windows)]
        let swept = {
            use std::os::windows::fs::OpenOptionsExt;

            let held = fs::OpenOptions::new()
                .read(true)
                .share_mode(0)
                .open(root.join("0.9.0/cache/data"))
                .unwrap();
            let swept = sweep_profiles(&root, &running());
            drop(held);
            swept.unwrap()
        };
        #[cfg(unix)]
        let swept = {
            use std::os::unix::fs::PermissionsExt;

            let held = root.join("0.9.0/cache");
            let probe = held.join("deletion-probe");
            fs::write(&probe, b"permission check").unwrap();
            let original = fs::metadata(&held).unwrap().permissions();
            let mut blocked = original.clone();
            blocked.set_mode(0o500);
            fs::set_permissions(&held, blocked.clone()).unwrap();
            let denied = fs::remove_file(&probe);
            fs::set_permissions(&held, original.clone()).unwrap();
            if denied.is_ok() {
                eprintln!("permission fixture cannot refuse deletion for this account");
                return;
            }
            assert_eq!(
                denied.unwrap_err().kind(),
                std::io::ErrorKind::PermissionDenied
            );
            fs::remove_file(&probe).unwrap();
            fs::set_permissions(&held, blocked).unwrap();
            let swept = sweep_profiles(&root, &running());
            // Restore before any assertion, so an unexpected result cannot strand the fixture.
            let restored = fs::set_permissions(&held, original);
            restored.unwrap();
            swept.unwrap()
        };
        assert!(
            matches!(swept.as_slice(), [ProfileSwept::Removed(name), ProfileSwept::Left { name: left, why }]
            if name == "0.8.0" && left == "0.9.0" && !why.is_empty())
        );
        assert_eq!(
            fs::read(root.join("0.9.0/cache/data")).unwrap(),
            b"synthetic profile"
        );
        assert_eq!(
            sweep_profiles(&root, &running()).unwrap(),
            vec![ProfileSwept::Removed("0.9.0".into())]
        );
    }
}
