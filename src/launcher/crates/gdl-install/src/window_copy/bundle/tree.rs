use std::collections::HashMap;
use std::ffi::{OsStr, OsString};
use std::fs::{self, File, Permissions};
use std::io;
use std::os::fd::AsRawFd;
use std::os::unix::fs::PermissionsExt;
use std::path::Path;

use crate::platform::{self, EntryStat};

use super::super::PRIVATE_MODE;

const OWN_DESCRIPTORS: &str = "/proc/self/fd";
const SEPARATOR: char = '/';

pub(super) fn names(folder: &File) -> io::Result<Vec<OsString>> {
    let listing = Path::new(OWN_DESCRIPTORS).join(folder.as_raw_fd().to_string());
    fs::read_dir(listing)?
        .map(|entry| entry.map(|entry| entry.file_name()))
        .collect()
}

pub(super) fn remove_tree(parent: &File, name: &OsStr) -> io::Result<()> {
    let stat = platform::stat_at_no_follow(parent, name)?;
    if !is_folder(&stat) {
        return platform::unlink_at(parent, name);
    }
    let folder = platform::open_dir_at(parent, name)?;
    for entry in names(&folder)? {
        remove_tree(&folder, &entry)?;
    }
    drop(folder);
    platform::remove_folder_at(parent, name)
}

pub(super) fn is_folder(stat: &EntryStat) -> bool {
    stat.mode & libc::S_IFMT == libc::S_IFDIR
}

fn split(path: &str) -> (Option<&str>, &str) {
    match path.rsplit_once(SEPARATOR) {
        Some((folder, name)) => (Some(folder), name),
        None => (None, path),
    }
}

pub(super) struct BundleTree<'a> {
    root: &'a File,
    folders: HashMap<String, File>,
    make: bool,
}

impl<'a> BundleTree<'a> {
    pub(super) fn reading(root: &'a File) -> BundleTree<'a> {
        BundleTree {
            root,
            folders: HashMap::new(),
            make: false,
        }
    }

    pub(super) fn writing(root: &'a File) -> BundleTree<'a> {
        BundleTree {
            root,
            folders: HashMap::new(),
            make: true,
        }
    }

    fn folder(&mut self, path: Option<&str>) -> io::Result<&File> {
        let Some(path) = path else {
            return Ok(self.root);
        };
        if !self.folders.contains_key(path) {
            let (parent, name) = split(path);
            let make = self.make;
            let opened = {
                let parent = self.folder(parent)?;
                if make {
                    match platform::mkdir_at(parent, OsStr::new(name), PRIVATE_MODE) {
                        Ok(()) => {}
                        Err(error) if error.kind() == io::ErrorKind::AlreadyExists => {}
                        Err(error) => return Err(error),
                    }
                }
                let opened = platform::open_dir_at(parent, OsStr::new(name))?;
                if make {
                    opened.set_permissions(Permissions::from_mode(PRIVATE_MODE))?;
                }
                opened
            };
            self.folders.insert(path.to_owned(), opened);
        }
        Ok(&self.folders[path])
    }

    pub(super) fn stat(&mut self, path: &str) -> io::Result<EntryStat> {
        let (folder, name) = split(path);
        platform::stat_at_no_follow(self.folder(folder)?, OsStr::new(name))
    }

    pub(super) fn open(&mut self, path: &str) -> io::Result<File> {
        let (folder, name) = split(path);
        platform::open_file_at(
            self.folder(folder)?,
            OsStr::new(name),
            libc::O_RDONLY | libc::O_NOFOLLOW | libc::O_NONBLOCK,
            0,
        )
    }

    pub(super) fn create(&mut self, path: &str, mode: u32) -> io::Result<File> {
        let (folder, name) = split(path);
        let created = platform::open_file_at(
            self.folder(folder)?,
            OsStr::new(name),
            libc::O_WRONLY | libc::O_CREAT | libc::O_EXCL | libc::O_NOFOLLOW,
            mode,
        )?;
        created.set_permissions(Permissions::from_mode(mode))?;
        Ok(created)
    }

    pub(super) fn sync_folders(&self) -> io::Result<()> {
        for folder in self.folders.values() {
            folder.sync_all()?;
        }
        self.root.sync_all()
    }
}
