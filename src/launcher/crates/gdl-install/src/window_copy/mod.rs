pub mod bundle;
mod entry_log;
mod folder;
mod image;
mod places;
mod probe;
#[cfg(test)]
mod tests;

use std::ffi::OsString;
use std::fs::{File, Metadata};
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::os::fd::AsRawFd;
use std::os::unix::fs::MetadataExt;
use std::path::{Path, PathBuf};
use std::thread;
use std::time::{Duration, Instant};

use gdl_files::{BLOCK_LEN, RETRY_INTERVAL, RETRY_WINDOW};
use gdl_media::Sha256Digest;
use sha2::{Digest, Sha256};

use crate::platform;
use crate::probe::is_text_busy;
use crate::sections::{Sections, WINDOW_SECTION};

pub use bundle::{BUNDLE_FOLDER, BUNDLE_MANIFEST, BundleManifest, WINDOW_BUNDLE_SECTION};
pub use entry_log::EntryLog;
pub use folder::PrivateFolder;
pub(crate) use image::is_window_image;
pub use places::{CopyPlace, PlaceKind, bundle_places, copy_places};
pub use probe::{ProbeRun, ProbeStatus, probe_window};

use places::CopyPlaceChain;
pub(crate) use places::is_copy_name;

pub const COPY_FOLDER: &str = "bin";
pub const MEMFD_NAME: &str = "gdl-launcher";
pub const COPIES_KEPT: usize = 2;
pub const PROBE_LIMIT: Duration = Duration::from_secs(10);
pub const LOGS_FOLDER: &str = "logs";
pub const ENTRY_LOG: &str = "entry.log";
pub const MAX_ENTRY_LOG: u64 = 256 << 10;

const PRIVATE_MODE: u32 = 0o700;
const OTHERS_WRITE: u32 = 0o022;
const OWNER_EXECUTE: u32 = 0o100;
const FIRST_INHERITABLE: i32 = 3;

#[derive(Debug)]
pub enum SkipReason {
    Link,
    NotFolder,
    NotOwned,
    Writable,
    NoExec,
    Busy,
    Io(io::Error),
}

impl SkipReason {
    pub fn rule(&self) -> &'static str {
        match self {
            SkipReason::Link => "link",
            SkipReason::NotFolder => "notFolder",
            SkipReason::NotOwned => "notOwned",
            SkipReason::Writable => "writable",
            SkipReason::NoExec => "noexec",
            SkipReason::Busy => "busy",
            SkipReason::Io(_) => "io",
        }
    }

    pub fn is_space_shortage(&self) -> bool {
        matches!(self, SkipReason::Io(error) if matches!(
            error.kind(),
            io::ErrorKind::StorageFull | io::ErrorKind::QuotaExceeded
        ))
    }

    fn into_io(self) -> io::Error {
        match self {
            SkipReason::Io(error) => error,
            refused => io::Error::new(io::ErrorKind::PermissionDenied, refused.rule()),
        }
    }
}

#[derive(Debug)]
pub enum CopyEvent {
    Skipped { folder: PathBuf, why: SkipReason },
    Pruned(PathBuf),
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Placement {
    Written(PathBuf),
    Reused(PathBuf),
    Replaced(PathBuf),
    Memfd { exec_flag_refused: bool },
}

#[derive(Debug)]
pub struct PlacedWindow {
    pub copy: File,
    pub placement: Placement,
    pub place: Option<usize>,
    pub elapsed: Duration,
    pub hold: Option<File>,
}

#[derive(Debug, thiserror::Error)]
pub enum CopyError {
    #[error("the launcher file carries no window program")]
    NoWindowSection,
    #[error("the window program's digest is {found}, not the table's {expected}")]
    WindowDamaged {
        expected: Sha256Digest,
        found: Sha256Digest,
    },
    #[error("the launcher file could not be read: {0}")]
    LauncherUnreadable(#[source] io::Error),
    #[error("no place may run the window program: {0}")]
    NoRunnablePlace(#[source] io::Error),
    #[error("no place has room for the window bundle: {0}")]
    NoSpace(#[source] io::Error),
    #[error("the window bundle is refused: {detail}")]
    BundleRefused { detail: String },
}

impl CopyError {
    pub fn rule(&self) -> &'static str {
        match self {
            CopyError::NoWindowSection => "noWindowSection",
            CopyError::WindowDamaged { .. } => "windowDamaged",
            CopyError::LauncherUnreadable(_) => "launcherUnreadable",
            CopyError::NoRunnablePlace(_) => "noRunnablePlace",
            CopyError::NoSpace(_) => "noSpace",
            CopyError::BundleRefused { .. } => "windowDamaged",
        }
    }
}

struct WindowSource {
    size: u64,
    sha256: Sha256Digest,
    name: OsString,
}

impl WindowSource {
    fn of(launcher: &Sections<File>) -> Result<WindowSource, CopyError> {
        let section = launcher
            .sections()
            .iter()
            .find(|section| section.name == WINDOW_SECTION)
            .ok_or(CopyError::NoWindowSection)?;
        Ok(WindowSource {
            size: section.size,
            sha256: section.sha256,
            name: OsString::from(section.sha256.hex()),
        })
    }

    fn hex(&self) -> &str {
        self.name.to_str().unwrap_or_default()
    }

    fn is_private_copy(&self, copy: &File, euid: u32) -> bool {
        copy.metadata()
            .is_ok_and(|metadata| self.is_private_program(&metadata, euid))
            && digest_of(copy).is_ok_and(|digest| digest == self.sha256)
    }

    fn is_private_program(&self, metadata: &Metadata, euid: u32) -> bool {
        metadata.is_file()
            && metadata.uid() == euid
            && metadata.mode() & OTHERS_WRITE == 0
            && metadata.mode() & OWNER_EXECUTE != 0
            && metadata.len() == self.size
    }
}

enum CopyFailure {
    Read(io::Error),
    Write(io::Error),
    Damaged(Sha256Digest),
}

fn copy_window(
    launcher: &mut Sections<File>,
    window: &WindowSource,
    to: &mut File,
) -> Result<(), CopyFailure> {
    let mut view = launcher
        .section(WINDOW_SECTION)
        .map_err(|error| CopyFailure::Read(io::Error::other(error)))?;
    let mut block =
        vec![0; usize::try_from(window.size).map_or(BLOCK_LEN, |size| size.min(BLOCK_LEN))];
    let mut hasher = Sha256::new();
    let mut left = window.size;
    while left > 0 {
        let wanted = block.len().min(usize::try_from(left).unwrap_or(usize::MAX));
        let read = match view.read(&mut block[..wanted]) {
            Ok(0) => {
                return Err(CopyFailure::Read(io::Error::from(
                    io::ErrorKind::UnexpectedEof,
                )));
            }
            Ok(read) => read,
            Err(error) if error.kind() == io::ErrorKind::Interrupted => continue,
            Err(error) => return Err(CopyFailure::Read(error)),
        };
        hasher.update(&block[..read]);
        to.write_all(&block[..read]).map_err(CopyFailure::Write)?;
        left -= read as u64;
    }
    let found = Sha256Digest(hasher.finalize().into());
    if found == window.sha256 {
        Ok(())
    } else {
        Err(CopyFailure::Damaged(found))
    }
}

fn digest_of(mut file: &File) -> io::Result<Sha256Digest> {
    file.seek(SeekFrom::Start(0))?;
    let mut block = vec![0; BLOCK_LEN];
    let mut hasher = Sha256::new();
    loop {
        match file.read(&mut block) {
            Ok(0) => return Ok(Sha256Digest(hasher.finalize().into())),
            Ok(read) => hasher.update(&block[..read]),
            Err(error) if error.kind() == io::ErrorKind::Interrupted => {}
            Err(error) => return Err(error),
        }
    }
}

fn changed_after_writing() -> io::Error {
    io::Error::other("changed after writing")
}

fn into_memfd(
    launcher: &mut Sections<File>,
    window: &WindowSource,
) -> Result<(File, bool), CopyError> {
    let (mut memfd, exec_flag_refused) =
        platform::memfd_create(MEMFD_NAME).map_err(CopyError::NoRunnablePlace)?;
    match copy_window(launcher, window, &mut memfd) {
        Ok(()) => {}
        Err(CopyFailure::Read(error)) => return Err(CopyError::LauncherUnreadable(error)),
        Err(CopyFailure::Write(error)) => return Err(CopyError::NoRunnablePlace(error)),
        Err(CopyFailure::Damaged(found)) => {
            return Err(CopyError::WindowDamaged {
                expected: window.sha256,
                found,
            });
        }
    }
    platform::add_seals(&memfd).map_err(CopyError::NoRunnablePlace)?;
    if digest_of(&memfd).map_err(CopyError::NoRunnablePlace)? != window.sha256 {
        return Err(CopyError::NoRunnablePlace(changed_after_writing()));
    }
    Ok((memfd, exec_flag_refused))
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum WindowPlacementStrategy {
    ProgramPlacement,
    BundlePlacement,
}

impl WindowPlacementStrategy {
    pub fn of<R>(launcher: &Sections<R>) -> Option<WindowPlacementStrategy> {
        let carries = |name: &str| {
            launcher
                .sections()
                .iter()
                .any(|section| section.name == name)
        };
        if carries(WINDOW_BUNDLE_SECTION) {
            Some(WindowPlacementStrategy::BundlePlacement)
        } else if carries(WINDOW_SECTION) {
            Some(WindowPlacementStrategy::ProgramPlacement)
        } else {
            None
        }
    }
}

pub fn places_for(
    strategy: WindowPlacementStrategy,
    installation: Option<&Path>,
    env: &[(OsString, OsString)],
) -> Vec<CopyPlace> {
    match strategy {
        WindowPlacementStrategy::ProgramPlacement => copy_places(installation, env),
        WindowPlacementStrategy::BundlePlacement => bundle_places(installation, env),
    }
}

pub fn place_window(
    launcher: &mut Sections<File>,
    places: &[CopyPlace],
    euid: u32,
    events: &mut dyn FnMut(CopyEvent),
) -> Result<PlacedWindow, CopyError> {
    if WindowPlacementStrategy::of(launcher) == Some(WindowPlacementStrategy::BundlePlacement) {
        return bundle::place_bundle(launcher, places, euid, events);
    }
    let begun = Instant::now();
    let window = WindowSource::of(launcher)?;
    if let Some((place, copy, placement)) =
        CopyPlaceChain::new(places, euid).place(launcher, &window, events)?
    {
        return Ok(PlacedWindow {
            copy,
            placement,
            place: Some(place),
            elapsed: begun.elapsed(),
            hold: None,
        });
    }
    let (copy, exec_flag_refused) = into_memfd(launcher, &window)?;
    Ok(PlacedWindow {
        copy,
        placement: Placement::Memfd { exec_flag_refused },
        place: None,
        elapsed: begun.elapsed(),
        hold: None,
    })
}

pub fn exec_window(
    copy: &File,
    launcher: &File,
    argv: &dyn Fn(i32) -> Vec<OsString>,
    env: &[(OsString, OsString)],
) -> io::Error {
    let duplicate = match platform::inheritable_duplicate(launcher) {
        Ok(duplicate) => duplicate,
        Err(error) => return error,
    };
    let args = argv(duplicate.as_raw_fd());
    let begun = Instant::now();
    loop {
        let error = platform::fexecve(copy, &args, env);
        if is_text_busy(&error) && begun.elapsed() < RETRY_WINDOW {
            thread::sleep(RETRY_INTERVAL);
            continue;
        }
        drop(duplicate);
        return error;
    }
}

pub fn inherited_launcher_file(fd: i32) -> io::Result<File> {
    if fd < FIRST_INHERITABLE {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "a launcher file's descriptor comes after the standard streams",
        ));
    }
    platform::adopt_descriptor(fd)
}
