use std::ffi::{OsStr, OsString};
use std::fs::{File, Permissions, TryLockError};
use std::io::{self, Read};
use std::os::unix::fs::{MetadataExt, PermissionsExt};

use crate::platform;
use crate::sections::Sections;
use crate::window_copy::{
    CopyError, CopyEvent, CopyPlace, OTHERS_WRITE, OWNER_EXECUTE, PRIVATE_MODE, Placement,
    PrivateFolder, SkipReason,
};

use super::manifest::BundleManifest;
use super::pruning::prune;
use super::tree::{BundleTree, is_folder, remove_tree};
use super::unpacking::{BundleSource, BundleUnpacking};
use super::{BUNDLE_MANIFEST, MAX_MANIFEST_LEN, SPACE_MARGIN};

const PARTIAL_SUFFIX: &str = ".partial";
const GROUP_OR_OTHERS_WRITE: u32 = 0o022;
const PERMISSION_BITS: u32 = 0o7777;

pub(super) struct PlacedBundle {
    pub(super) index: usize,
    pub(super) program: File,
    pub(super) placement: Placement,
    pub(super) hold: File,
}

enum PlaceFailure {
    Skip(SkipReason),
    Stop(CopyError),
}

pub(super) enum Fitness {
    Fit { program: File, hold: File },
    Unfit,
    Absent,
}

pub(super) fn partial_name(source: &BundleSource, pid: u32) -> OsString {
    OsString::from(format!(".{}.{pid}{PARTIAL_SUFFIX}", source.hex()))
}

pub(super) fn partial_pid(name: &str) -> Option<u32> {
    let (copy, pid) = name
        .strip_prefix('.')?
        .strip_suffix(PARTIAL_SUFFIX)?
        .split_once('.')?;
    if !crate::window_copy::is_copy_name(copy)
        || pid.is_empty()
        || !pid.bytes().all(|byte| byte.is_ascii_digit())
    {
        return None;
    }
    pid.parse().ok()
}

pub(super) fn open_manifest(folder: &File, name: &OsStr) -> io::Result<File> {
    let bundle = platform::open_dir_at(folder, name)?;
    platform::open_file_at(
        &bundle,
        OsStr::new(BUNDLE_MANIFEST),
        libc::O_RDONLY | libc::O_NOFOLLOW | libc::O_NONBLOCK,
        0,
    )
}

pub(super) enum Discard {
    Removed,
    Busy,
}

pub(super) fn discard(folder: &File, name: &OsStr) -> io::Result<Discard> {
    let lock = match open_manifest(folder, name) {
        Ok(manifest) => match manifest.try_lock() {
            Ok(()) => Some(manifest),
            Err(TryLockError::WouldBlock) => return Ok(Discard::Busy),
            Err(TryLockError::Error(error)) => return Err(error),
        },
        Err(_) => None,
    };
    remove_tree(folder, name)?;
    drop(lock);
    Ok(Discard::Removed)
}

pub(super) fn fitness(folder: &File, name: &OsStr, euid: u32) -> Fitness {
    let stat = match platform::stat_at_no_follow(folder, name) {
        Ok(stat) => stat,
        Err(error) if error.kind() == io::ErrorKind::NotFound => return Fitness::Absent,
        Err(_) => return Fitness::Unfit,
    };
    if !is_folder(&stat) || stat.uid != euid || stat.mode & PERMISSION_BITS != PRIVATE_MODE {
        return Fitness::Unfit;
    }
    let Ok(hold) = open_manifest(folder, name) else {
        return Fitness::Unfit;
    };
    if hold.lock_shared().is_err() {
        return Fitness::Unfit;
    }
    match fit_program(folder, name, &hold, euid) {
        Some(program) => Fitness::Fit { program, hold },
        None => Fitness::Unfit,
    }
}

fn fit_program(folder: &File, name: &OsStr, hold: &File, euid: u32) -> Option<File> {
    let held = hold.metadata().ok()?;
    if !held.is_file() || held.uid() != euid || held.mode() & GROUP_OR_OTHERS_WRITE != 0 {
        return None;
    }
    let mut bytes = Vec::new();
    hold.take(MAX_MANIFEST_LEN + 1)
        .read_to_end(&mut bytes)
        .ok()?;
    let manifest = BundleManifest::parse(&bytes).ok()?;
    let bundle = platform::open_dir_at(folder, name).ok()?;
    let mut tree = BundleTree::reading(&bundle);
    for file in &manifest.files {
        let stat = tree.stat(&file.path).ok()?;
        let executable = stat.mode & OWNER_EXECUTE != 0;
        if !stat.is_regular()
            || stat.uid != euid
            || stat.mode & GROUP_OR_OTHERS_WRITE != 0
            || stat.size != file.size
            || executable != file.program
        {
            return None;
        }
    }
    let program = tree.open(&manifest.program).ok()?;
    let opened = program.metadata().ok()?;
    (opened.is_file() && opened.mode() & OTHERS_WRITE == 0).then_some(program)
}

pub(super) struct BundlePlaceChain<'a> {
    places: &'a [CopyPlace],
    euid: u32,
}

impl<'a> BundlePlaceChain<'a> {
    pub(super) fn new(places: &'a [CopyPlace], euid: u32) -> BundlePlaceChain<'a> {
        BundlePlaceChain { places, euid }
    }

    pub(super) fn place(
        &self,
        launcher: &mut Sections<File>,
        source: &BundleSource,
        events: &mut dyn FnMut(CopyEvent),
    ) -> Result<PlacedBundle, CopyError> {
        let mut short_of_space = !self.places.is_empty();
        for (index, place) in self.places.iter().enumerate() {
            let folder = match PrivateFolder::open(
                &place.base,
                &place.owned,
                self.euid,
                place.make_base,
                true,
            ) {
                Ok(folder) => folder,
                Err(why) => {
                    short_of_space &= why.is_space_shortage();
                    events(CopyEvent::Skipped {
                        folder: place.folder(),
                        why,
                    });
                    continue;
                }
            };
            match self.place_in(&folder, launcher, source) {
                Ok((program, placement, hold)) => {
                    prune(&folder, source, events);
                    return Ok(PlacedBundle {
                        index,
                        program,
                        placement,
                        hold,
                    });
                }
                Err(PlaceFailure::Stop(error)) => return Err(error),
                Err(PlaceFailure::Skip(why)) => {
                    short_of_space &= why.is_space_shortage();
                    events(CopyEvent::Skipped {
                        folder: folder.path().to_path_buf(),
                        why,
                    });
                }
            }
        }
        if short_of_space {
            return Err(CopyError::NoSpace(io::Error::from_raw_os_error(
                libc::ENOSPC,
            )));
        }
        Err(CopyError::NoRunnablePlace(io::Error::other(
            "no place may hold the window bundle",
        )))
    }

    fn place_in(
        &self,
        folder: &PrivateFolder,
        launcher: &mut Sections<File>,
        source: &BundleSource,
    ) -> Result<(File, Placement, File), PlaceFailure> {
        let leaf = folder.handle();
        let path = folder.path().join(&source.name);
        let existed = match fitness(leaf, &source.name, self.euid) {
            Fitness::Fit { program, hold } => {
                return Ok((program, Placement::Reused(path), hold));
            }
            Fitness::Absent => false,
            Fitness::Unfit => match discard(leaf, &source.name) {
                Ok(Discard::Removed) => true,
                Ok(Discard::Busy) => return Err(PlaceFailure::Skip(SkipReason::Busy)),
                Err(error) => return Err(PlaceFailure::Skip(SkipReason::Io(error))),
            },
        };
        let mut unpacking =
            BundleUnpacking::open(launcher, source).map_err(|failure| {
                match failure.into_copy_error(source) {
                    Ok(error) => PlaceFailure::Skip(SkipReason::Io(error)),
                    Err(error) => PlaceFailure::Stop(error),
                }
            })?;
        let needed = unpacking
            .manifest()
            .total_len()
            .saturating_add(SPACE_MARGIN);
        let available = platform::available_bytes(leaf)
            .map_err(|error| PlaceFailure::Skip(SkipReason::Io(error)))?;
        if available < needed {
            return Err(PlaceFailure::Skip(SkipReason::Io(
                io::Error::from_raw_os_error(libc::ENOSPC),
            )));
        }
        let partial = partial_name(source, std::process::id());
        if platform::stat_at_no_follow(leaf, &partial).is_ok() {
            remove_tree(leaf, &partial)
                .map_err(|error| PlaceFailure::Skip(SkipReason::Io(error)))?;
        }
        let unpacked = platform::mkdir_at(leaf, &partial, PRIVATE_MODE)
            .and_then(|()| platform::open_dir_at(leaf, &partial))
            .and_then(|root| {
                root.set_permissions(Permissions::from_mode(PRIVATE_MODE))
                    .map(|()| root)
            })
            .map_err(|error| PlaceFailure::Skip(SkipReason::Io(error)))
            .and_then(|root| {
                unpacking.unpack_into(&root).map_err(|failure| {
                    match failure.into_copy_error(source) {
                        Ok(error) => PlaceFailure::Skip(SkipReason::Io(error)),
                        Err(error) => PlaceFailure::Stop(error),
                    }
                })
            });
        if let Err(failure) = unpacked {
            let _ = remove_tree(leaf, &partial);
            return Err(failure);
        }
        if let Err(error) = platform::rename_at(leaf, &partial, &source.name) {
            let _ = remove_tree(leaf, &partial);
            let raced = matches!(error.raw_os_error(), Some(libc::EEXIST | libc::ENOTEMPTY));
            if !raced {
                return Err(PlaceFailure::Skip(SkipReason::Io(error)));
            }
            return match fitness(leaf, &source.name, self.euid) {
                Fitness::Fit { program, hold } => Ok((program, Placement::Reused(path), hold)),
                _ => Err(PlaceFailure::Skip(SkipReason::Io(error))),
            };
        }
        leaf.sync_all()
            .map_err(|error| PlaceFailure::Skip(SkipReason::Io(error)))?;
        match fitness(leaf, &source.name, self.euid) {
            Fitness::Fit { program, hold } => Ok((
                program,
                if existed {
                    Placement::Replaced(path)
                } else {
                    Placement::Written(path)
                },
                hold,
            )),
            _ => Err(PlaceFailure::Skip(SkipReason::Io(io::Error::other(
                "changed after writing",
            )))),
        }
    }
}
