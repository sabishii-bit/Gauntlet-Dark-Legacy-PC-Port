use std::ffi::{OsStr, OsString};
use std::fs::{self, File, Permissions};
use std::io;
use std::os::unix::fs::PermissionsExt;
use std::path::{Path, PathBuf};

use super::{
    BUNDLE_FOLDER, COPIES_KEPT, COPY_FOLDER, CopyError, CopyEvent, CopyFailure, PRIVATE_MODE,
    Placement, PrivateFolder, SkipReason, WindowSource, changed_after_writing, copy_window,
};
use crate::LAUNCHER_IDENTIFIER;
use crate::folder::STATE_DIR;
use crate::probe::PROCESSES;
use crate::sections::Sections;

const XDG_CACHE_HOME: &str = "XDG_CACHE_HOME";
const XDG_RUNTIME_DIR: &str = "XDG_RUNTIME_DIR";
const HOME: &str = "HOME";
const CACHE_FOLDER: &str = ".cache";
const PARTIAL_SUFFIX: &str = ".partial";
const COPY_NAME_LEN: usize = 64;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PlaceKind {
    Installation,
    Cache,
    Runtime,
}

impl PlaceKind {
    pub fn rule(&self) -> &'static str {
        match self {
            PlaceKind::Installation => "installation",
            PlaceKind::Cache => "cache",
            PlaceKind::Runtime => "runtime",
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct CopyPlace {
    pub kind: PlaceKind,
    pub base: PathBuf,
    pub owned: Vec<OsString>,
    pub make_base: bool,
}

impl CopyPlace {
    pub fn folder(&self) -> PathBuf {
        self.owned
            .iter()
            .fold(self.base.clone(), |folder, name| folder.join(name))
    }
}

pub fn copy_places(installation: Option<&Path>, env: &[(OsString, OsString)]) -> Vec<CopyPlace> {
    let mut places = Vec::new();
    if let Some(installation) = installation {
        places.push(CopyPlace {
            kind: PlaceKind::Installation,
            base: installation.join(STATE_DIR),
            owned: vec![OsString::from(COPY_FOLDER)],
            make_base: false,
        });
    }
    let cache = absolute(env, XDG_CACHE_HOME)
        .or_else(|| absolute(env, HOME).map(|home| home.join(CACHE_FOLDER)));
    if let Some(base) = cache {
        places.push(CopyPlace {
            kind: PlaceKind::Cache,
            base,
            owned: vec![
                OsString::from(LAUNCHER_IDENTIFIER),
                OsString::from(COPY_FOLDER),
            ],
            make_base: true,
        });
    }
    if let Some(base) = absolute(env, XDG_RUNTIME_DIR) {
        places.push(CopyPlace {
            kind: PlaceKind::Runtime,
            base,
            owned: vec![OsString::from(LAUNCHER_IDENTIFIER)],
            make_base: false,
        });
    }
    places
}

pub fn bundle_places(installation: Option<&Path>, env: &[(OsString, OsString)]) -> Vec<CopyPlace> {
    let mut places = Vec::new();
    let cache = absolute(env, XDG_CACHE_HOME)
        .or_else(|| absolute(env, HOME).map(|home| home.join(CACHE_FOLDER)));
    if let Some(base) = cache {
        places.push(CopyPlace {
            kind: PlaceKind::Cache,
            base,
            owned: [LAUNCHER_IDENTIFIER, COPY_FOLDER, BUNDLE_FOLDER]
                .map(OsString::from)
                .to_vec(),
            make_base: true,
        });
    }
    if let Some(installation) = installation {
        places.push(CopyPlace {
            kind: PlaceKind::Installation,
            base: installation.join(STATE_DIR),
            owned: [COPY_FOLDER, BUNDLE_FOLDER].map(OsString::from).to_vec(),
            make_base: false,
        });
    }
    if let Some(base) = absolute(env, XDG_RUNTIME_DIR) {
        places.push(CopyPlace {
            kind: PlaceKind::Runtime,
            base,
            owned: [LAUNCHER_IDENTIFIER, BUNDLE_FOLDER]
                .map(OsString::from)
                .to_vec(),
            make_base: false,
        });
    }
    places
}

fn absolute(env: &[(OsString, OsString)], name: &str) -> Option<PathBuf> {
    env.iter()
        .find(|(variable, _)| variable == name)
        .map(|(_, value)| PathBuf::from(value))
        .filter(|path| path.is_absolute())
}

#[cfg(test)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(super) enum Stage {
    LeafOpened,
    Renamed,
}

#[cfg(test)]
type StageHook = Box<dyn FnMut(Stage, &Path)>;

#[cfg(test)]
thread_local! {
    pub(super) static STAGE_HOOK: std::cell::RefCell<Option<StageHook>> =
        const { std::cell::RefCell::new(None) };
}

#[cfg(test)]
fn reached(stage: Stage, path: &Path) {
    STAGE_HOOK.with_borrow_mut(|hook| {
        if let Some(hook) = hook {
            hook(stage, path);
        }
    });
}

enum PlaceFailure {
    Skip(SkipReason),
    Stop(CopyError),
}

pub(super) struct CopyPlaceChain<'a> {
    places: &'a [CopyPlace],
    euid: u32,
}

impl<'a> CopyPlaceChain<'a> {
    pub(super) fn new(places: &'a [CopyPlace], euid: u32) -> CopyPlaceChain<'a> {
        CopyPlaceChain { places, euid }
    }

    pub(super) fn place(
        &self,
        launcher: &mut Sections<File>,
        window: &WindowSource,
        events: &mut dyn FnMut(CopyEvent),
    ) -> Result<Option<(usize, File, Placement)>, CopyError> {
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
                    events(CopyEvent::Skipped {
                        folder: place.folder(),
                        why,
                    });
                    continue;
                }
            };
            #[cfg(test)]
            reached(Stage::LeafOpened, folder.path());
            match write_or_reuse(&folder, launcher, window, self.euid) {
                Ok((copy, placement)) => {
                    prune(&folder, window, events);
                    return Ok(Some((index, copy, placement)));
                }
                Err(PlaceFailure::Stop(error)) => return Err(error),
                Err(PlaceFailure::Skip(why)) => events(CopyEvent::Skipped {
                    folder: folder.path().to_path_buf(),
                    why,
                }),
            }
        }
        Ok(None)
    }
}

fn write_or_reuse(
    folder: &PrivateFolder,
    launcher: &mut Sections<File>,
    window: &WindowSource,
    euid: u32,
) -> Result<(File, Placement), PlaceFailure> {
    let path = folder.path().join(&window.name);
    let existed = match folder.open_existing(&window.name) {
        Ok(existing) if window.is_private_copy(&existing, euid) => {
            return Ok((existing, Placement::Reused(path)));
        }
        Ok(_) => true,
        Err(error) => error.kind() != io::ErrorKind::NotFound,
    };
    let partial = partial_name(window, std::process::id());
    write_partial(folder, launcher, window, &partial)?;
    if let Err(error) = folder.rename(&partial, &window.name) {
        let _ = folder.remove(&partial);
        return Err(PlaceFailure::Skip(SkipReason::Io(error)));
    }
    folder
        .sync()
        .map_err(|error| PlaceFailure::Skip(SkipReason::Io(error)))?;
    #[cfg(test)]
    reached(Stage::Renamed, &path);
    let unchanged = |copy: &File| window.is_private_copy(copy, euid);
    let copy = folder
        .open_existing(&window.name)
        .ok()
        .filter(unchanged)
        .ok_or_else(|| PlaceFailure::Skip(SkipReason::Io(changed_after_writing())))?;
    Ok((
        copy,
        if existed {
            Placement::Replaced(path)
        } else {
            Placement::Written(path)
        },
    ))
}

fn write_partial(
    folder: &PrivateFolder,
    launcher: &mut Sections<File>,
    window: &WindowSource,
    partial: &OsStr,
) -> Result<(), PlaceFailure> {
    let skip = |error| PlaceFailure::Skip(SkipReason::Io(error));
    let mut writer = create_partial(folder, partial).map_err(skip)?;
    let written = writer
        .set_permissions(Permissions::from_mode(PRIVATE_MODE))
        .map_err(skip)
        .and_then(|()| {
            copy_window(launcher, window, &mut writer).map_err(|failure| match failure {
                CopyFailure::Read(error) => {
                    PlaceFailure::Stop(CopyError::LauncherUnreadable(error))
                }
                CopyFailure::Write(error) => skip(error),
                CopyFailure::Damaged(found) => PlaceFailure::Stop(CopyError::WindowDamaged {
                    expected: window.sha256,
                    found,
                }),
            })
        })
        .and_then(|()| writer.sync_all().map_err(skip));
    drop(writer);
    if written.is_err() {
        let _ = folder.remove(partial);
    }
    written
}

fn create_partial(folder: &PrivateFolder, partial: &OsStr) -> io::Result<File> {
    match folder.create_new(partial) {
        Err(error) if error.kind() == io::ErrorKind::AlreadyExists => {
            folder.remove(partial)?;
            folder.create_new(partial)
        }
        created => created,
    }
}

fn partial_name(window: &WindowSource, pid: u32) -> OsString {
    OsString::from(format!(".{}.{pid}{PARTIAL_SUFFIX}", window.hex()))
}

pub(crate) fn is_copy_name(name: &str) -> bool {
    name.len() == COPY_NAME_LEN
        && name
            .bytes()
            .all(|byte| byte.is_ascii_digit() || (b'a'..=b'f').contains(&byte))
}

fn partial_pid(name: &str) -> Option<u32> {
    let (copy, pid) = name
        .strip_prefix('.')?
        .strip_suffix(PARTIAL_SUFFIX)?
        .split_once('.')?;
    if !is_copy_name(copy) || pid.is_empty() || !pid.bytes().all(|byte| byte.is_ascii_digit()) {
        return None;
    }
    pid.parse().ok()
}

fn process_exists(pid: u32) -> bool {
    fs::symlink_metadata(Path::new(PROCESSES).join(pid.to_string())).is_ok()
}

fn prune(folder: &PrivateFolder, window: &WindowSource, events: &mut dyn FnMut(CopyEvent)) {
    let Ok(names) = folder.names() else {
        return;
    };
    let mut removed = Vec::new();
    let mut others = Vec::new();
    for name in names {
        let Some(text) = name.to_str() else {
            continue;
        };
        if text == window.hex() {
            continue;
        }
        if is_copy_name(text) {
            if let Ok(stat) = folder.stat(&name) {
                others.push((stat.modified, name));
            }
        } else if partial_pid(text).is_some_and(|pid| !process_exists(pid)) {
            removed.push(name);
        }
    }
    others.sort_by(|(left_time, left), (right_time, right)| {
        right_time.cmp(left_time).then_with(|| left.cmp(right))
    });
    removed.extend(
        others
            .into_iter()
            .skip(COPIES_KEPT.saturating_sub(1))
            .map(|(_, name)| name),
    );
    for name in removed {
        if folder.remove(&name).is_ok() {
            events(CopyEvent::Pruned(folder.path().join(&name)));
        }
    }
}
