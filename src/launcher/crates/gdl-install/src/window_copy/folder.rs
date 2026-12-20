use std::ffi::{OsStr, OsString};
use std::fs::{self, DirBuilder, File, OpenOptions};
use std::io;
use std::os::fd::AsRawFd;
use std::os::unix::fs::{DirBuilderExt, MetadataExt, OpenOptionsExt};
use std::path::{Path, PathBuf};

use super::{OTHERS_WRITE, PRIVATE_MODE, SkipReason};
use crate::platform::{self, EntryStat};

const OWN_DESCRIPTORS: &str = "/proc/self/fd";
const LOG_MODE: u32 = 0o600;

#[derive(Debug)]
pub struct PrivateFolder {
    leaf: File,
    path: PathBuf,
}

impl PrivateFolder {
    pub fn open(
        base: &Path,
        owned: &[OsString],
        euid: u32,
        make_base: bool,
        need_exec: bool,
    ) -> Result<PrivateFolder, SkipReason> {
        if make_base {
            make_missing_base(base, euid)?;
        }
        let mut folder = open_base(base)?;
        let mut path = base.to_path_buf();
        for name in owned {
            folder = open_owned(&folder, name, euid)?;
            path.push(name);
        }
        if need_exec && platform::fstatvfs_noexec(&folder).map_err(SkipReason::Io)? {
            return Err(SkipReason::NoExec);
        }
        Ok(PrivateFolder { leaf: folder, path })
    }

    pub fn path(&self) -> &Path {
        &self.path
    }

    pub(super) fn handle(&self) -> &File {
        &self.leaf
    }

    pub(super) fn open_existing(&self, name: &OsStr) -> io::Result<File> {
        platform::open_file_at(
            &self.leaf,
            name,
            libc::O_RDONLY | libc::O_NOFOLLOW | libc::O_NONBLOCK,
            0,
        )
    }

    pub(super) fn create_new(&self, name: &OsStr) -> io::Result<File> {
        platform::open_file_at(
            &self.leaf,
            name,
            libc::O_WRONLY | libc::O_CREAT | libc::O_EXCL | libc::O_NOFOLLOW,
            PRIVATE_MODE,
        )
    }

    pub(super) fn open_log(&self, name: &OsStr) -> io::Result<File> {
        platform::open_file_at(
            &self.leaf,
            name,
            libc::O_WRONLY | libc::O_APPEND | libc::O_CREAT | libc::O_NOFOLLOW | libc::O_NONBLOCK,
            LOG_MODE,
        )
    }

    pub(super) fn rename(&self, from: &OsStr, to: &OsStr) -> io::Result<()> {
        platform::rename_at(&self.leaf, from, to)
    }

    pub(super) fn remove(&self, name: &OsStr) -> io::Result<()> {
        platform::unlink_at(&self.leaf, name)
    }

    pub(super) fn stat(&self, name: &OsStr) -> io::Result<EntryStat> {
        platform::stat_at_no_follow(&self.leaf, name)
    }

    pub(super) fn sync(&self) -> io::Result<()> {
        self.leaf.sync_all()
    }

    pub(super) fn names(&self) -> io::Result<Vec<OsString>> {
        let listing = Path::new(OWN_DESCRIPTORS).join(self.leaf.as_raw_fd().to_string());
        fs::read_dir(listing)?
            .map(|entry| entry.map(|entry| entry.file_name()))
            .collect()
    }
}

fn make_missing_base(base: &Path, euid: u32) -> Result<(), SkipReason> {
    match fs::metadata(base) {
        Ok(_) => return Ok(()),
        Err(error) if error.kind() == io::ErrorKind::NotFound => {}
        Err(error) => return Err(SkipReason::Io(error)),
    }
    let mut ancestor = base.parent();
    while let Some(folder) = ancestor {
        match fs::metadata(folder) {
            Ok(metadata) if metadata.uid() == euid => break,
            Ok(_) => return Err(SkipReason::NotOwned),
            Err(error) if error.kind() == io::ErrorKind::NotFound => ancestor = folder.parent(),
            Err(error) => return Err(SkipReason::Io(error)),
        }
    }
    DirBuilder::new()
        .recursive(true)
        .mode(PRIVATE_MODE)
        .create(base)
        .map_err(SkipReason::Io)
}

fn open_base(base: &Path) -> Result<File, SkipReason> {
    OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_DIRECTORY)
        .open(base)
        .map_err(|error| {
            if error.kind() == io::ErrorKind::NotFound
                || error.raw_os_error() == Some(libc::ENOTDIR)
            {
                SkipReason::NotFolder
            } else {
                SkipReason::Io(error)
            }
        })
}

fn open_owned(parent: &File, name: &OsStr, euid: u32) -> Result<File, SkipReason> {
    let parent_owned = parent.metadata().map_err(SkipReason::Io)?.uid() == euid;
    if parent_owned {
        match platform::mkdir_at(parent, name, PRIVATE_MODE) {
            Ok(()) => {}
            Err(error) if error.kind() == io::ErrorKind::AlreadyExists => {}
            Err(error) => return Err(SkipReason::Io(error)),
        }
    }
    let folder =
        platform::open_dir_at(parent, name).map_err(|error| match error.raw_os_error() {
            Some(libc::ELOOP) => SkipReason::Link,
            Some(libc::ENOTDIR) if is_link(parent, name) => SkipReason::Link,
            Some(libc::ENOTDIR) => SkipReason::NotFolder,
            Some(libc::ENOENT) if !parent_owned => SkipReason::NotOwned,
            _ => SkipReason::Io(error),
        })?;
    let metadata = folder.metadata().map_err(SkipReason::Io)?;
    if metadata.uid() != euid {
        return Err(SkipReason::NotOwned);
    }
    if metadata.mode() & OTHERS_WRITE != 0 {
        return Err(SkipReason::Writable);
    }
    Ok(folder)
}

fn is_link(parent: &File, name: &OsStr) -> bool {
    platform::stat_at_no_follow(parent, name).is_ok_and(|stat| stat.is_link())
}
