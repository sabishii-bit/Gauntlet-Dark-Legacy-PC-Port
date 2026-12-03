//! The launcher's own files in a per-user folder, such as its preferences and their lock. Links
//! are refused from that folder down, at the folder itself and at each file in it, and followed
//! above it, where the system or the player put them, as a dotfile manager links a user's whole
//! configuration folder. An installation's files are held to every folder above them instead, as
//! [`no_links`](crate::no_links) holds them.

use std::fs::{self, File, OpenOptions, TryLockError};
use std::io;
use std::path::{Path, PathBuf};
use std::thread;
use std::time::{Duration, Instant};

use serde::Serialize;
use serde_json::Value;
#[cfg(windows)]
use windows_sys::Win32::Storage::FileSystem::FILE_FLAG_OPEN_REPARSE_POINT;

use crate::json::{read_unlinked, write_replacing_with_sync};
use crate::{
    FilesError, MAX_COMPONENT_CHARS, NameRules, check_component, is_absent, rename_noreplace,
    retry_locked, state_json,
};

/// How often a lock on a per-user file is tried again while another process holds it.
pub const USER_LOCK_POLL: Duration = Duration::from_millis(50);

/// What the name of a file in a per-user folder is held to: one plain name of the launcher's own,
/// in ASCII, which can neither leave the folder nor name a Windows device or a file's stream.
const USER_FILE_NAMES: NameRules = NameRules {
    max_path_chars: MAX_COMPONENT_CHARS,
    ascii_only: true,
    reserved_first: &[],
};

/// A per-user folder the launcher keeps its own files in, such as `prefs.json`: links are refused
/// at the folder itself and at each file in it, and followed above it, where the system or the
/// player put them.
#[derive(Clone, Debug)]
pub struct UserFolder {
    /// The folder, absolute, with parent components left for the filesystem to resolve.
    root: PathBuf,
}

impl UserFolder {
    /// The folder at `root`, an absolute path, made when absent, with any folder above it that is
    /// missing. Refused when `root` itself is a link, a link to nothing included, or no folder.
    pub fn at(root: &Path) -> Result<UserFolder, FilesError> {
        if !root.is_absolute() {
            let relative = io::Error::new(
                io::ErrorKind::InvalidInput,
                "a per-user folder is named by an absolute path",
            );
            return Err(FilesError::io(root, relative));
        }
        // A terminal dot or separator would look through a link at the folder's own name.
        // Parent components stay: above this folder, a link is followed before its `..`.
        let mut root = root.components().as_path().to_path_buf();
        // Verbatim Windows paths retain dots as ordinary components.
        while root.file_name().is_some_and(|name| name == ".") {
            root.pop();
        }
        if !is_folder(&root)? {
            fs::create_dir_all(&root).map_err(|source| FilesError::io(&root, source))?;
            // Looked at again, so that a link that took the name meanwhile is refused.
            if !is_folder(&root)? {
                return Err(FilesError::io(&root, io::ErrorKind::NotFound.into()));
            }
        }
        Ok(UserFolder { root })
    }

    /// The folder itself.
    pub fn path(&self) -> &Path {
        &self.root
    }

    /// The JSON value in the file `name` (one plain name), `None` when absent; refused past
    /// `limit` bytes, at a link, when it is no regular file, or when it is not JSON. The read
    /// never waits for a writer.
    pub fn read_value(&self, name: &str, limit: u64) -> Result<Option<Value>, FilesError> {
        let path = self.entry(name)?;
        let bytes = match read_unlinked(&path, limit) {
            Ok(bytes) => bytes,
            Err(FilesError::Io { source, .. }) if is_absent(&source) => return Ok(None),
            Err(error) => {
                // Unix refuses to open a link that took the name since it was looked at, which is
                // told as the link it is.
                refuse_link(&path)?;
                return Err(error);
            }
        };
        serde_json::from_slice(&bytes)
            .map(Some)
            .map_err(|source| FilesError::Json { path, source })
    }

    /// Writes `value` to `name` as [`state_json`] renders it: `<name>.pending` written new, synced,
    /// then [`replace`](crate::replace)d over `name`, so that a reader finds the old file or the new
    /// one whole. Refused at a link, at a folder, and past `limit` bytes, each before anything is
    /// written.
    pub fn write_json(
        &self,
        name: &str,
        value: &impl Serialize,
        limit: u64,
    ) -> Result<(), FilesError> {
        self.write_json_with_sync(name, value, limit, &File::sync_all)
    }

    /// Writes a per-user file with `sync` as its durability step, before its pending file is
    /// published; a refused sync must keep the old contents.
    fn write_json_with_sync(
        &self,
        name: &str,
        value: &impl Serialize,
        limit: u64,
        sync: &dyn Fn(&File) -> io::Result<()>,
    ) -> Result<(), FilesError> {
        let path = self.entry(name)?;
        refuse_folder(&path)?;
        let json = state_json(value, limit, &path)?;
        write_replacing_with_sync(&path, &json, sync)
    }

    /// Renames `name` to `aside` within the folder, never over what is at `aside`: a link there is
    /// refused as one, and anything else as [`io::ErrorKind::AlreadyExists`].
    pub fn rename_aside(&self, name: &str, aside: &str) -> Result<(), FilesError> {
        let from = self.entry(name)?;
        let to = self.entry(aside)?;
        rename_noreplace(&from, &to).map_err(|source| {
            let at = if source.kind() == io::ErrorKind::AlreadyExists {
                &to
            } else {
                &from
            };
            FilesError::io(at, source)
        })
    }

    /// Holds the lock file `name`, made when absent and never emptied, trying again every
    /// [`USER_LOCK_POLL`] up to `wait`; `None` when another holds it still then, in another
    /// process or through another [`UserFolder`] in this one. The lock is the system's own on the
    /// file, so a launcher that ends never leaves it held.
    pub fn lock(&self, name: &str, wait: Duration) -> Result<Option<UserLock>, FilesError> {
        let path = self.entry(name)?;
        refuse_folder(&path)?;
        let file = open_lock_file(&path)?;
        let started = Instant::now();
        loop {
            match file.try_lock() {
                Ok(()) => break,
                Err(TryLockError::WouldBlock) => {}
                Err(TryLockError::Error(source)) => return Err(FilesError::io(&path, source)),
            }
            let waited = started.elapsed();
            if waited >= wait {
                return Ok(None);
            }
            thread::sleep(USER_LOCK_POLL.min(wait - waited));
        }
        // Let go again, when dropped, if a link took the name while the lock was taken.
        let lock = UserLock { file };
        refuse_link(&path)?;
        Ok(Some(lock))
    }

    /// The file `name` in the folder, refused when `name` is not one plain name, when a link or
    /// something other than a folder has taken the folder's name, and when a link is at `name`.
    fn entry(&self, name: &str) -> Result<PathBuf, FilesError> {
        check_component(name, &USER_FILE_NAMES).map_err(|refused| {
            let refused = io::Error::new(io::ErrorKind::InvalidInput, refused);
            FilesError::io(&self.root, refused)
        })?;
        // Looked at again for every file, since a link may have taken the folder's name after it
        // was opened. A folder gone meanwhile is left to the operation, which finds nothing there.
        let _ = is_folder(&self.root)?;
        let path = self.root.join(name);
        refuse_link(&path)?;
        Ok(path)
    }
}

/// A held lock on a per-user lock file, let go when dropped.
#[derive(Debug)]
pub struct UserLock {
    /// The lock file, open, its lock held.
    file: File,
}

impl Drop for UserLock {
    fn drop(&mut self) {
        // Closing the file lets the lock go as well, so an unlock the system refuses is left to
        // the close.
        let _ = self.file.unlock();
    }
}

/// Whether a folder is at `root`: `true` for a real folder and `false` for nothing; refused when a
/// link is there, a link to nothing included, and when something other than a folder is.
fn is_folder(root: &Path) -> Result<bool, FilesError> {
    match fs::symlink_metadata(root) {
        Ok(metadata) if metadata.file_type().is_symlink() => Err(FilesError::Link {
            path: root.to_path_buf(),
        }),
        Ok(metadata) if metadata.is_dir() => Ok(true),
        Ok(_) => Err(FilesError::io(root, io::ErrorKind::NotADirectory.into())),
        Err(error) if is_absent(&error) => Ok(false),
        Err(source) => Err(FilesError::io(root, source)),
    }
}

/// Refuses `path` when a link is at its name, a link to nothing included.
fn refuse_link(path: &Path) -> Result<(), FilesError> {
    match fs::symlink_metadata(path) {
        Ok(metadata) if metadata.file_type().is_symlink() => Err(FilesError::Link {
            path: path.to_path_buf(),
        }),
        Ok(_) => Ok(()),
        Err(error) if is_absent(&error) => Ok(()),
        Err(source) => Err(FilesError::io(path, source)),
    }
}

/// Refuses `path` when a folder is at its name, which no file is written or locked as. It is
/// looked at first, so that Windows' refusal to open or replace a folder, which is also what a
/// scanner's passing hold gives, is never waited out.
fn refuse_folder(path: &Path) -> Result<(), FilesError> {
    if fs::symlink_metadata(path).is_ok_and(|metadata| metadata.is_dir()) {
        Err(FilesError::io(path, io::ErrorKind::IsADirectory.into()))
    } else {
        Ok(())
    }
}

/// Opens the lock file at `path` to read and to write, since whether a file open only to read can
/// be locked differs between systems, making it when it is missing and keeping what it holds. The
/// open never follows a link at the name, nor waits for a FIFO's other end; one the system refuses
/// for a moment, as while a scanner holds the file, is tried again as [`retry_locked`] tries it.
/// Anything there but a regular file is refused.
fn open_lock_file(path: &Path) -> Result<File, FilesError> {
    let mut options = OpenOptions::new();
    options.read(true).write(true).create(true).truncate(false);
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        options.custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK);
    }
    #[cfg(windows)]
    {
        use std::os::windows::fs::OpenOptionsExt;
        options.custom_flags(FILE_FLAG_OPEN_REPARSE_POINT);
    }
    let file = retry_locked(|| options.open(path)).map_err(|source| {
        // A link that Unix refused to open is told from any other refusal by what is at the name.
        let linked = fs::symlink_metadata(path).is_ok_and(|metadata| metadata.is_symlink());
        if linked {
            FilesError::Link {
                path: path.to_path_buf(),
            }
        } else {
            FilesError::io(path, source)
        }
    })?;
    let metadata = file
        .metadata()
        .map_err(|source| FilesError::io(path, source))?;
    if metadata.is_symlink() {
        Err(FilesError::Link {
            path: path.to_path_buf(),
        })
    } else if metadata.is_file() {
        Ok(file)
    } else {
        let irregular = io::Error::new(io::ErrorKind::InvalidInput, "not a regular file");
        Err(FilesError::io(path, irregular))
    }
}

#[cfg(test)]
mod tests {
    use std::cell::Cell;
    use std::collections::BTreeMap;
    use std::fmt::Debug;
    use std::fs;
    use std::io;
    use std::path::{MAIN_SEPARATOR_STR, Path};
    use std::thread;
    use std::time::{Duration, Instant};

    use gdl_fixtures::{folder_names, link_folder, symlink_file_where_allowed};
    use serde_json::json;

    use super::UserFolder;
    use crate::error::{assert_io, assert_link};
    use crate::{FilesError, MAX_JSON_LEN, PENDING_SUFFIX, RETRY_WINDOW, no_links, state_json};

    /// The launcher's preferences, as it names them in its per-user folder.
    const PREFS: &str = "prefs.json";

    /// The lock its preferences are written under.
    const PREFS_LOCK: &str = "prefs.lock";

    /// A name a damaged file is set aside under.
    const ASIDE: &str = "prefs-unreadable.json";

    /// How long a lock waits for one held all the while: a few tries.
    const SHORT_WAIT: Duration = Duration::from_millis(200);

    /// How long another thread holds a lock before it lets it go.
    const HELD_FOR: Duration = Duration::from_millis(150);

    /// How long a lock waits for one that is let go meanwhile: far longer than it is held.
    const LONG_WAIT: Duration = Duration::from_secs(10);

    /// The per-user folder `config` under `dir`.
    fn config(dir: &Path) -> UserFolder {
        UserFolder::at(&dir.join("config")).unwrap()
    }

    /// Checks that every operation on `folder` refuses the link at its file [`PREFS`], and leaves
    /// that link, the folder `outside` and the file `kept` in it as they were.
    fn refused_everywhere(folder: &UserFolder, outside: &Path, kept: &Path) {
        let at = folder.path().join(PREFS);
        let kept_bytes = fs::read(kept).unwrap();
        assert_link(folder.read_value(PREFS, MAX_JSON_LEN), &at);
        assert_link(
            folder.write_json(PREFS, &json!({"round": 1}), MAX_JSON_LEN),
            &at,
        );
        assert_link(folder.rename_aside(PREFS, ASIDE), &at);
        assert_link(folder.lock(PREFS, Duration::ZERO), &at);
        // Nothing is set aside over the link either.
        let other = folder.path().join("other.json");
        fs::write(&other, b"{}").unwrap();
        assert_link(folder.rename_aside("other.json", PREFS), &at);
        fs::remove_file(&other).unwrap();

        assert!(fs::symlink_metadata(&at).unwrap().is_symlink());
        assert_eq!(folder_names(folder.path()).unwrap(), [PREFS]);
        assert_eq!(folder_names(outside).unwrap(), [PREFS]);
        assert_eq!(fs::read(kept).unwrap(), kept_bytes);
    }

    #[test]
    fn a_link_at_the_file_is_refused() {
        let dir = tempfile::tempdir().unwrap();
        let outside = dir.path().join("outside");
        fs::create_dir(&outside).unwrap();
        let kept = outside.join(PREFS);
        fs::write(&kept, b"{\"kept\": true}").unwrap();

        // A link to a folder: a junction on Windows, which any account may make.
        let first = UserFolder::at(&dir.path().join("first")).unwrap();
        link_folder(&first.path().join(PREFS), &outside).unwrap();
        refused_everywhere(&first, &outside, &kept);

        // A link to a file, and one to nothing, which is never made through the link.
        let nowhere = dir.path().join("nowhere.json");
        for (name, target) in [("second", &kept), ("third", &nowhere)] {
            let folder = UserFolder::at(&dir.path().join(name)).unwrap();
            if !symlink_file_where_allowed(&folder.path().join(PREFS), target) {
                eprintln!("skipped the file links: this account may not make them");
                break;
            }
            refused_everywhere(&folder, &outside, &kept);
            assert!(fs::symlink_metadata(&nowhere).is_err());
        }

        // What the links lead to is read as any file is, reached as itself.
        let reached = UserFolder::at(&outside).unwrap();
        assert_eq!(
            reached.read_value(PREFS, MAX_JSON_LEN).unwrap(),
            Some(json!({"kept": true}))
        );
    }

    #[test]
    fn a_linked_ancestor_is_followed() {
        let dir = tempfile::tempdir().unwrap();
        let real = dir.path().join("real");
        fs::create_dir(&real).unwrap();
        // A configuration folder that a dotfile manager linked: a junction on Windows.
        let linked = dir.path().join("linked");
        link_folder(&linked, &real).unwrap();

        // The per-user folder is made through the link, and every file in it is reached so.
        let folder = UserFolder::at(&linked.join("gdl")).unwrap();
        assert_eq!(folder.path(), linked.join("gdl"));
        assert_eq!(folder_names(&real).unwrap(), ["gdl"]);
        let value = json!({"schema": 1, "textSize": 1.25});
        folder.write_json(PREFS, &value, MAX_JSON_LEN).unwrap();
        assert_eq!(folder.read_value(PREFS, MAX_JSON_LEN).unwrap(), Some(value));
        let lock = folder.lock(PREFS_LOCK, Duration::ZERO).unwrap();
        assert!(lock.is_some());
        drop(lock);
        folder.rename_aside(PREFS, ASIDE).unwrap();
        assert_eq!(
            folder_names(&real.join("gdl")).unwrap(),
            [ASIDE, PREFS_LOCK]
        );
        // Opened again by its path through the link, it is the same folder.
        let again = UserFolder::at(folder.path()).unwrap();
        assert_eq!(again.path(), folder.path());

        // An installation's rule, held to every folder above a file, refuses the same file.
        assert_link(no_links(&folder.path().join(ASIDE)), &linked);
    }

    #[cfg(unix)]
    #[test]
    fn a_parent_after_a_link_uses_the_targets_parent() {
        let dir = tempfile::tempdir().unwrap();
        let real = dir.path().join("real");
        let child = real.join("child");
        fs::create_dir_all(&child).unwrap();
        let alias = dir.path().join("alias");
        link_folder(&alias, &child).unwrap();

        let alternative = dir.path().join("gdl");
        fs::create_dir(&alternative).unwrap();
        let kept = alternative.join(PREFS);
        let kept_bytes = b"{\"kept\": true}";
        fs::write(&kept, kept_bytes).unwrap();

        let given = alias.join("..").join("gdl");
        let folder = UserFolder::at(&given).unwrap();
        assert_eq!(folder.path(), given);
        let intended = real.join("gdl");
        assert!(fs::symlink_metadata(&intended).unwrap().is_dir());
        assert_eq!(folder.read_value(PREFS, MAX_JSON_LEN).unwrap(), None);
        let value = json!({"schema": 1, "textSize": 1.25});
        folder.write_json(PREFS, &value, MAX_JSON_LEN).unwrap();
        assert_eq!(folder.read_value(PREFS, MAX_JSON_LEN).unwrap(), Some(value));
        let lock = folder.lock(PREFS_LOCK, Duration::ZERO).unwrap().unwrap();
        drop(lock);
        folder.rename_aside(PREFS, ASIDE).unwrap();
        assert_eq!(folder_names(&intended).unwrap(), [ASIDE, PREFS_LOCK]);
        assert_eq!(folder_names(&alternative).unwrap(), [PREFS]);
        assert_eq!(fs::read(&kept).unwrap(), kept_bytes);
    }

    #[cfg(unix)]
    #[test]
    fn a_parent_after_a_link_still_refuses_a_link_at_the_root() {
        let dir = tempfile::tempdir().unwrap();
        let real = dir.path().join("real");
        let child = real.join("child");
        fs::create_dir_all(&child).unwrap();
        let alias = dir.path().join("alias");
        link_folder(&alias, &child).unwrap();
        let outside = dir.path().join("outside");
        fs::create_dir(&outside).unwrap();
        link_folder(&real.join("gdl"), &outside).unwrap();

        let given = alias.join("..").join("gdl");
        assert_link(UserFolder::at(&given), &given);
        assert!(fs::symlink_metadata(dir.path().join("gdl")).is_err());
        assert!(folder_names(&outside).unwrap().is_empty());
    }

    #[test]
    fn the_root_itself_may_not_be_a_link() {
        let dir = tempfile::tempdir().unwrap();
        let real = dir.path().join("real");
        fs::create_dir(&real).unwrap();
        let link = dir.path().join("link");
        link_folder(&link, &real).unwrap();
        assert_link(UserFolder::at(&link), &link);
        // Named with a separator or a dot after it, it is still the link itself that is looked at.
        let mut trailing = link.as_os_str().to_owned();
        trailing.push(MAIN_SEPARATOR_STR);
        assert_link(UserFolder::at(Path::new(&trailing)), &link);
        assert_link(UserFolder::at(&link.join(".")), &link);
        assert!(folder_names(&real).unwrap().is_empty());

        // A link to nothing is refused, and nothing is made where it leads.
        let gone = dir.path().join("gone");
        fs::create_dir(&gone).unwrap();
        let dangling = dir.path().join("dangling");
        link_folder(&dangling, &gone).unwrap();
        fs::remove_dir(&gone).unwrap();
        assert_link(UserFolder::at(&dangling), &dangling);
        assert!(fs::symlink_metadata(&gone).is_err());

        // A file is no folder, and a relative path names none.
        let file = dir.path().join("file");
        fs::write(&file, b"").unwrap();
        let error = assert_io(UserFolder::at(&file), &file);
        assert_eq!(error.kind(), io::ErrorKind::NotADirectory);
        let relative = Path::new("gdl-user-folder");
        let error = assert_io(UserFolder::at(relative), relative);
        assert_eq!(error.kind(), io::ErrorKind::InvalidInput);

        // A folder that is not there is made, with the folders above it.
        let made = dir.path().join("made").join("gdl");
        let folder = UserFolder::at(&made).unwrap();
        assert_eq!(folder.path(), made);
        assert!(fs::symlink_metadata(&made).unwrap().is_dir());

        // A link that takes the folder's name after it was opened is refused by every operation,
        // and nothing reaches what it leads to.
        fs::remove_dir(&made).unwrap();
        link_folder(&made, &real).unwrap();
        assert_link(folder.read_value(PREFS, MAX_JSON_LEN), &made);
        assert_link(folder.write_json(PREFS, &json!({}), MAX_JSON_LEN), &made);
        assert_link(folder.rename_aside(PREFS, ASIDE), &made);
        assert_link(folder.lock(PREFS_LOCK, Duration::ZERO), &made);
        assert!(folder_names(&real).unwrap().is_empty());
    }

    #[test]
    fn a_pending_file_never_replaces_until_synced() {
        let dir = tempfile::tempdir().unwrap();
        let folder = config(dir.path());
        let path = folder.path().join(PREFS);
        let pending = folder.path().join(format!("{PREFS}{PENDING_SUFFIX}"));
        let first = json!({"schema": 1, "textSize": 1.25});
        let second = json!({"schema": 1, "textSize": 2.0});
        let before = state_json(&first, MAX_JSON_LEN, &path).unwrap();
        let after = state_json(&second, MAX_JSON_LEN, &path).unwrap();

        for succeeds in [false, true] {
            folder.write_json(PREFS, &first, MAX_JSON_LEN).unwrap();
            let synced = Cell::new(0);
            let result = folder.write_json_with_sync(PREFS, &second, MAX_JSON_LEN, &|file| {
                synced.set(synced.get() + 1);
                assert_eq!(fs::read(&path).unwrap(), before);
                assert_eq!(fs::read(&pending).unwrap(), after);
                if succeeds {
                    file.sync_all()
                } else {
                    Err(io::Error::other("the pending file could not be synced"))
                }
            });
            assert_eq!(synced.get(), 1);
            if succeeds {
                result.unwrap();
                assert_eq!(fs::read(&path).unwrap(), after);
            } else {
                let error = assert_io(result, &pending);
                assert_eq!(error.kind(), io::ErrorKind::Other);
                assert_eq!(fs::read(&path).unwrap(), before);
            }
            assert_eq!(folder_names(folder.path()).unwrap(), [PREFS]);
        }
    }

    #[test]
    fn an_interrupted_or_refused_write_keeps_the_last_whole_file() {
        let dir = tempfile::tempdir().unwrap();
        let folder = config(dir.path());
        let path = folder.path().join(PREFS);
        let pending = folder.path().join(format!("{PREFS}{PENDING_SUFFIX}"));

        let first = json!({"schema": 1, "textSize": 1.25});
        folder.write_json(PREFS, &first, MAX_JSON_LEN).unwrap();
        assert_eq!(
            fs::read(&path).unwrap(),
            state_json(&first, MAX_JSON_LEN, &path).unwrap()
        );
        assert_eq!(folder_names(folder.path()).unwrap(), [PREFS]);

        // A write cut short leaves its pending file, which never takes the name: what is read is
        // the last file written whole.
        fs::write(&pending, b"{\"schema\": ").unwrap();
        assert_eq!(folder.read_value(PREFS, MAX_JSON_LEN).unwrap(), Some(first));

        // The next write removes it, and replaces the file whole.
        let second = json!({"schema": 1, "textSize": 2.0});
        folder.write_json(PREFS, &second, MAX_JSON_LEN).unwrap();
        assert_eq!(
            folder.read_value(PREFS, MAX_JSON_LEN).unwrap(),
            Some(second)
        );
        assert_eq!(folder_names(folder.path()).unwrap(), [PREFS]);
        let before = fs::read(&path).unwrap();

        // A value refused before it is whole, past its bound or with no JSON form, makes no
        // pending file and leaves the file as it was.
        let bound = u64::try_from(before.len()).unwrap();
        let longer = json!({"schema": 1, "textSize": 2.0, "showExpansions": true});
        match folder.write_json(PREFS, &longer, bound) {
            Err(FilesError::TooLarge { path: at, limit }) => {
                assert_eq!(at, path);
                assert_eq!(limit, bound);
            }
            other => panic!("{other:?}"),
        }
        let keyed_by_pairs: BTreeMap<(u8, u8), u8> = [((1, 2), 3)].into();
        match folder.write_json(PREFS, &keyed_by_pairs, MAX_JSON_LEN) {
            Err(FilesError::Json { path: at, .. }) => assert_eq!(at, path),
            other => panic!("{other:?}"),
        }
        assert_eq!(fs::read(&path).unwrap(), before);
        assert_eq!(folder_names(folder.path()).unwrap(), [PREFS]);

        // A folder in the pending file's place is not the launcher's to empty: the write is
        // refused, and the file kept.
        fs::create_dir(&pending).unwrap();
        fs::write(pending.join("inside.json"), b"inside").unwrap();
        assert_io(folder.write_json(PREFS, &json!({}), MAX_JSON_LEN), &pending);
        assert_eq!(fs::read(&path).unwrap(), before);
        assert_eq!(fs::read(pending.join("inside.json")).unwrap(), b"inside");
    }

    #[test]
    fn a_second_lock_waits_then_gives_none() {
        let dir = tempfile::tempdir().unwrap();
        let folder = config(dir.path());
        let held = folder.lock(PREFS_LOCK, Duration::ZERO).unwrap();
        let held = held.expect("a lock nobody holds is had at once");
        assert_eq!(folder_names(folder.path()).unwrap(), [PREFS_LOCK]);

        // Another store's lock, here in the same process, waits its time out and gets nothing.
        let other = UserFolder::at(folder.path()).unwrap();
        let started = Instant::now();
        assert!(other.lock(PREFS_LOCK, SHORT_WAIT).unwrap().is_none());
        assert!(started.elapsed() >= SHORT_WAIT);
        assert!(other.lock(PREFS_LOCK, Duration::ZERO).unwrap().is_none());

        // Let go while it waits, the lock is had.
        let started = Instant::now();
        let letting_go = thread::spawn(move || {
            thread::sleep(HELD_FOR);
            drop(held);
        });
        let taken = other.lock(PREFS_LOCK, LONG_WAIT).unwrap();
        let waited = started.elapsed();
        letting_go.join().unwrap();
        assert!(taken.is_some());
        assert!((HELD_FOR..LONG_WAIT).contains(&waited), "{waited:?}");

        // Dropped, it is free again, and the lock file stays, holding nothing.
        drop(taken);
        assert!(folder.lock(PREFS_LOCK, Duration::ZERO).unwrap().is_some());
        assert_eq!(fs::read(folder.path().join(PREFS_LOCK)).unwrap(), b"");
        assert_eq!(folder_names(folder.path()).unwrap(), [PREFS_LOCK]);
    }

    #[test]
    fn rename_aside_never_overwrites() {
        let dir = tempfile::tempdir().unwrap();
        let folder = config(dir.path());
        let path = folder.path().join(PREFS);
        let aside = folder.path().join(ASIDE);
        fs::write(&path, b"not json").unwrap();
        fs::write(&aside, b"set aside before").unwrap();

        // A file already set aside under the name is kept, and so is the file.
        let error = assert_io(folder.rename_aside(PREFS, ASIDE), &aside);
        assert_eq!(error.kind(), io::ErrorKind::AlreadyExists);
        assert_eq!(fs::read(&path).unwrap(), b"not json");
        assert_eq!(fs::read(&aside).unwrap(), b"set aside before");

        // So is a folder there.
        let taken = "prefs-unreadable-2.json";
        fs::create_dir(folder.path().join(taken)).unwrap();
        let error = assert_io(
            folder.rename_aside(PREFS, taken),
            &folder.path().join(taken),
        );
        assert_eq!(error.kind(), io::ErrorKind::AlreadyExists);
        assert_eq!(fs::read(&path).unwrap(), b"not json");

        // A free name takes the file, whose own name is then free.
        let free = "prefs-unreadable-3.json";
        folder.rename_aside(PREFS, free).unwrap();
        assert_eq!(fs::read(folder.path().join(free)).unwrap(), b"not json");
        assert_eq!(folder_names(folder.path()).unwrap(), [taken, free, ASIDE]);

        // Nothing at the name is nothing to set aside.
        let error = assert_io(folder.rename_aside(PREFS, "prefs-unreadable-4.json"), &path);
        assert_eq!(error.kind(), io::ErrorKind::NotFound);
        assert_eq!(folder_names(folder.path()).unwrap(), [taken, free, ASIDE]);
    }

    /// Checks that `result` refused `name` as no plain name, at the folder `root`.
    #[track_caller]
    fn assert_name_refused<T: Debug>(result: Result<T, FilesError>, root: &Path, name: &str) {
        let error = assert_io(result, root);
        assert_eq!(error.kind(), io::ErrorKind::InvalidInput, "{name:?}");
    }

    #[test]
    fn a_name_is_one_plain_name() {
        let dir = tempfile::tempdir().unwrap();
        let folder = config(dir.path());
        let root = folder.path();
        for name in [
            "",
            ".",
            "..",
            "../prefs.json",
            "sub/prefs.json",
            r"sub\prefs.json",
            "C:prefs.json",
            "prefs.json:hidden",
            "prefs.json.",
            "CON",
            "nul.json",
            "pr\u{e9}fs.json",
            "prefs\n.json",
        ] {
            assert_name_refused(folder.read_value(name, MAX_JSON_LEN), root, name);
            assert_name_refused(
                folder.write_json(name, &json!({}), MAX_JSON_LEN),
                root,
                name,
            );
            assert_name_refused(folder.rename_aside(name, ASIDE), root, name);
            assert_name_refused(folder.rename_aside(PREFS, name), root, name);
            assert_name_refused(folder.lock(name, Duration::ZERO), root, name);
        }
        assert!(folder_names(root).unwrap().is_empty());
        assert_eq!(folder_names(dir.path()).unwrap(), ["config"]);
    }

    #[test]
    fn a_value_is_read_to_its_bound_and_only_as_json() {
        let dir = tempfile::tempdir().unwrap();
        let folder = config(dir.path());
        let path = folder.path().join(PREFS);
        assert_eq!(folder.read_value(PREFS, MAX_JSON_LEN).unwrap(), None);

        // Any JSON value, read whole: a file of exactly its bound is read, one byte past refused.
        fs::write(&path, b"[1, 2]").unwrap();
        assert_eq!(folder.read_value(PREFS, 6).unwrap(), Some(json!([1, 2])));
        match folder.read_value(PREFS, 5) {
            Err(FilesError::TooLarge { path: at, limit }) => {
                assert_eq!(at, path);
                assert_eq!(limit, 5);
            }
            other => panic!("{other:?}"),
        }
        fs::write(&path, b"{\"schema\": ").unwrap();
        match folder.read_value(PREFS, MAX_JSON_LEN) {
            Err(FilesError::Json { path: at, .. }) => assert_eq!(at, path),
            other => panic!("{other:?}"),
        }

        // A folder at the name is no file to read, write or lock, and is refused at once, without
        // the wait that a scanner's hold on a file is given.
        fs::remove_file(&path).unwrap();
        fs::create_dir(&path).unwrap();
        let started = Instant::now();
        assert_io(folder.read_value(PREFS, MAX_JSON_LEN), &path);
        let error = assert_io(folder.write_json(PREFS, &json!({}), MAX_JSON_LEN), &path);
        assert_eq!(error.kind(), io::ErrorKind::IsADirectory);
        let error = assert_io(folder.lock(PREFS, LONG_WAIT), &path);
        assert_eq!(error.kind(), io::ErrorKind::IsADirectory);
        assert!(started.elapsed() < RETRY_WINDOW);
        assert_eq!(folder_names(folder.path()).unwrap(), [PREFS]);

        // A folder gone since it was opened holds nothing to read.
        let gone = UserFolder::at(&dir.path().join("gone")).unwrap();
        fs::remove_dir(gone.path()).unwrap();
        assert_eq!(gone.read_value(PREFS, MAX_JSON_LEN).unwrap(), None);
        assert!(fs::symlink_metadata(gone.path()).is_err());
    }
}
