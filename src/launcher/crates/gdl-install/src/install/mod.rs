//! A fresh install of the game into a folder of the player's: the `Gauntlet` and `carddemo` trees
//! of the player's GameCube disc, the runtime the launcher file carries, a copy of the launcher
//! file and the two folders the game keeps the player's saves and settings in. An install is
//! planned before anything is written: the plan reads the disc's image, judged whole when it was
//! opened, its files held by their names to the fingerprints of the disc's pressings, the
//! runtime's central directory and release record, and the folder, and lists what refuses an
//! install there, so that a disc, a runtime or a folder an install would fail on is refused before
//! a file is made. The install then makes everything in a staging folder of its own inside the
//! launcher's state folder, under a journal that records how far it has come, each of the disc's
//! files held to its fingerprint as it is copied, and puts each finished root in place by a
//! rename; its receipt, written once every root is in place, is the point from which the
//! installation stands. A failure or a cancel before it takes back what the install made, and the
//! next start finishes or takes back what a crash or a power cut left of one.

mod disc_files;
mod fingerprints;
mod journal;
#[cfg(test)]
mod kill;
mod recover;
mod rollback;
mod settings;
mod stage;

use std::collections::BTreeSet;
use std::io::{self, Read, Seek};
use std::path::{Path, PathBuf};

use gdl_extract::FingerprintRule;
use gdl_files::{DISC_NAMES, FilesError, Job, NameRules, PAYLOAD_NAMES, PhaseId, RelPath};
#[cfg(windows)]
use gdl_media::DiscEntry;
use gdl_media::{Container, DiscEntryKind, GameCubeImage, MediaError};
#[cfg(windows)]
use gdl_media::{MAX_TPL_LEN, first_frame};
use gdl_release::Platform;

pub use disc_files::{CopiedFile, DISC_FILES, DISC_FILES_SCHEMA, DiscFiles};
pub use fingerprints::{
    Candidates, DiscTrust, DiscTrustError, GAMECUBE_FINGERPRINTS_FORMAT,
    GAMECUBE_FINGERPRINTS_VERSION, MAX_FINGERPRINT_SETS,
};
pub use journal::{INSTALL_JOURNAL, InstallPhase};
pub(crate) use journal::{InstallJournal, remove_if_there};
pub(crate) use recover::{Found, judge_stamps, recover_install_held};
pub use recover::{RECOVER_INSTALL, RecoveryError, RecoveryOutcome, recover_install};
pub(crate) use rollback::remove_staging;
#[cfg(unix)]
pub(crate) use stage::{FILE_MODE, PROGRAM_MODE, set_mode};

use self::settings::InstallSettings;
use self::stage::Install;
use crate::awake::keep_awake;
use crate::catalog::GAME_ASSETS;
use crate::destination::{
    Blocker, DestinationError, DestinationReport, FolderChecks, Warning, judge_with,
};
use crate::folder::{InstallFolder, LockError, STATE_DIR};
use crate::host::{Unsupported, host_supported};
use crate::icon::IconError;
#[cfg(windows)]
use crate::icon::{DISC_ICON, icon_resources};
use crate::payload::{
    LIB_FOLDER, LIBRARY_SUFFIX, PayloadError, ROOT_FILES, ROOT_FOLDERS, ends_with_ignoring_case,
};
use crate::receipt::{Receipt, installed_launcher_name};
use crate::sections::{Sections, SectionsError};

/// The phase in which an install judges its folder again before it makes anything.
pub const CHECK_DISC: PhaseId = PhaseId("checkDisc");

/// The phase in which an install makes its folder, its state folder, lock, staging and journal.
pub const PREPARE: PhaseId = PhaseId("prepare");

/// The phase in which an install reads the launcher file's sections and stages the runtime.
pub const GET_RUNTIME: PhaseId = PhaseId("getRuntime");

/// The phase in which an install stages the disc's trees.
pub const COPY_DISC_FILES: PhaseId = PhaseId("copyDiscFiles");

/// The phase in which an install sets the disc's icon into the game's Windows executable.
pub const PERSONALISE: PhaseId = PhaseId("personalise");

/// The phase in which an install stages its copy of the launcher file.
pub const COPY_LAUNCHER: PhaseId = PhaseId("copyLauncher");

/// The phase in which an install asks the staged game for its version.
pub const CHECK_GAME: PhaseId = PhaseId("checkGame");

/// The phase in which an install puts its roots in place and writes its receipt.
pub const PUBLISH: PhaseId = PhaseId("publish");

/// The prefix of a fresh install's staging folder in the state folder, which a random part
/// follows.
pub const INSTALL_STAGING_PREFIX: &str = "install-";

/// The folder an install makes at a folder's top for the game to keep the player's saves in.
pub const SAVES_FOLDER: &str = "saves";

/// The folder an install makes at a folder's top for the game to keep the player's settings in.
pub const CONFIG_FOLDER: &str = "config";

/// The room an install keeps free on its volume beyond what it writes, as the release scripts'
/// installer keeps it.
pub const SPACE_MARGIN: u64 = 64 << 20;

/// The folders at the top of the disc's tree that an install copies, spelled as the game's disc
/// spells them: the names a folder is held to when no disc is at hand to give its own spelling.
const DISC_ROOTS: [&str; 2] = [GAME_ASSETS, "carddemo"];

/// What a plan found of the disc it copies: the disc's `Gauntlet` and `carddemo` trees.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct DiscSummary {
    /// The container the image keeps the disc in.
    pub container: Container,
    /// The disc's revision.
    pub revision: u8,
    /// How many folders the two trees hold, the two included.
    pub folders: usize,
    /// How many files they hold.
    pub files: usize,
    /// How many bytes those files hold together.
    pub bytes: u64,
}

/// What a plan found of the runtime it installs, as the runtime's release record names it.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct RuntimeSummary {
    /// The release's version, which is the launcher's.
    pub version: String,
    /// The commit the release was built from.
    pub commit: String,
    /// The platform the release was built for, which is this program's.
    pub platform: Platform,
    /// How many files the runtime holds, its release record included.
    pub files: usize,
    /// How many bytes they declare uncompressed: what installing them writes.
    pub bytes: u64,
}

/// A fresh install planned, with nothing yet written: what it copies from where, the names it
/// puts at the folder's top, the room it needs, and what refuses it or calls for a warning.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct InstallPlan {
    /// The folder to install into, made absolute and folded by name as the judging made it.
    pub destination: PathBuf,
    /// The version of the launcher that planned the install, which the runtime is of.
    pub launcher_version: String,
    /// The names the install puts at the folder's top, in byte order and each once: the first
    /// names of the disc's entries, spelled as the disc spells them, and of the runtime's files,
    /// the folders for the player's saves and settings, and the launcher's copy. The launcher's
    /// state folder is made beside them and is not among them.
    pub roots: Vec<RelPath>,
    /// What the install copies of the disc.
    pub disc: DiscSummary,
    /// What it installs of the runtime.
    pub runtime: RuntimeSummary,
    /// How many bytes the launcher file holds, which the install copies whole as the launcher's
    /// copy.
    pub launcher_bytes: u64,
    /// The room the install needs on the folder's volume: the runtime's declared bytes, the disc
    /// files', the launcher file's and [`SPACE_MARGIN`].
    pub needed_bytes: u64,
    /// What refuses the install, in the order found: a system that runs the game only by emulating
    /// it, then the folder's findings.
    pub blockers: Vec<Blocker>,
    /// What the player should be warned of: the folder's warnings.
    pub warnings: Vec<Warning>,
    /// What judging the folder found, its findings among it.
    pub destination_report: DestinationReport,
    /// The fingerprints the plan held the disc's files to by their names, which the install holds
    /// each file's bytes to as it copies them.
    pub disc_trust: DiscTrust,
}

impl InstallPlan {
    /// Whether nothing refuses the install.
    pub fn is_ready(&self) -> bool {
        self.blockers.is_empty()
    }
}

/// Why an install could not be planned or made, as technical detail for logs. What a player reads
/// is chosen from it elsewhere.
#[derive(Debug, thiserror::Error)]
pub enum InstallError {
    /// A finding refuses an install into the folder.
    #[error("{0}")]
    Blocked(Blocker),
    /// The folder could not be judged.
    #[error(transparent)]
    Destination(DestinationError),
    /// The disc's image could not be read.
    #[error(transparent)]
    Image(MediaError),
    /// A file of the disc does not match the fingerprints the install is held to, or they hold
    /// one for a file the disc lacks.
    #[error("{path}: {}", .rule.as_str())]
    Fingerprint {
        /// The file's disc path, or, for a fingerprint of no file of the disc, the digest of the
        /// path it is kept under, in lowercase hexadecimal.
        path: Box<str>,
        /// The rule the disc breaks.
        rule: FingerprintRule,
    },
    /// The disc's icon cannot be made into the icon of the game's Windows executable.
    #[error(transparent)]
    Icon(IconError),
    /// The runtime the launcher file carries is refused, or is not the one this launcher installs.
    #[error(transparent)]
    Runtime(PayloadError),
    /// The launcher file's sections do not hold what their table says, or its copy could not be
    /// made.
    #[error(transparent)]
    Launcher(SectionsError),
    /// The installation's lock was not taken.
    #[error(transparent)]
    Lock(LockError),
    /// A file operation in the folder failed: in the staging, the state folder or the publish.
    #[error(transparent)]
    Files(FilesError),
    /// The system refused an operation on `path`.
    #[error("{}: {source}", .path.display())]
    Io {
        /// What the operation was on.
        path: PathBuf,
        /// What the system answered.
        #[source]
        source: io::Error,
    },
    /// The record of installations would not take the folder.
    #[error("the record of installations refused the destination: {source}")]
    Record {
        /// What the record answered.
        #[source]
        source: io::Error,
    },
    /// The job was asked to stop.
    #[error("Installation cancelled; no game files were installed.")]
    Cancelled,
}

impl InstallError {
    /// The failure's stable machine name, in camelCase, for reports and logs: the finding's that
    /// refuses the install, the rule the inner error gives, the fingerprint rule the disc breaks,
    /// `io`, `record` or `cancelled`.
    pub fn rule(&self) -> &'static str {
        match self {
            InstallError::Blocked(blocker) => blocker.rule(),
            InstallError::Destination(error) => error.rule(),
            InstallError::Image(error) => error.rule(),
            InstallError::Fingerprint { rule, .. } => rule.as_str(),
            InstallError::Icon(error) => error.rule(),
            InstallError::Runtime(error) => error.rule(),
            InstallError::Launcher(error) => error.rule(),
            InstallError::Lock(error) => error.rule(),
            InstallError::Files(error) => error.rule(),
            InstallError::Io { .. } => "io",
            InstallError::Record { .. } => "record",
            InstallError::Cancelled => "cancelled",
        }
    }
}

/// The per-user record of the folders the launcher installed into, which an install tells as it
/// goes: of a folder it begins to install into, so that a start after a crash finds it; of the
/// installation once it stands; and of a folder it leaves as it was, which the record then forgets.
pub trait FolderRecord {
    /// An install begins in `destination`. A refusal refuses the install before anything is made.
    fn pending(&mut self, destination: &Path) -> io::Result<()>;
    /// The installation in `destination` stands. A refusal is only a notice.
    fn installed(&mut self, destination: &Path) -> io::Result<()>;
    /// The install in `destination` left nothing of its own there. A refusal is passed over.
    fn forget(&mut self, destination: &Path) -> io::Result<()>;
}

/// A record that keeps nothing, for an install no list of installations follows.
#[derive(Clone, Copy, Debug, Default)]
pub struct Unrecorded;

impl FolderRecord for Unrecorded {
    fn pending(&mut self, _: &Path) -> io::Result<()> {
        Ok(())
    }

    fn installed(&mut self, _: &Path) -> io::Result<()> {
        Ok(())
    }

    fn forget(&mut self, _: &Path) -> io::Result<()> {
        Ok(())
    }
}

/// A fresh install that stands: its folder, the receipt it wrote, and what the player should be
/// told of it.
#[derive(Clone, Debug)]
pub struct Installed {
    /// The installation's folder.
    pub folder: InstallFolder,
    /// The receipt the install wrote.
    pub receipt: Receipt,
    /// What went wrong without undoing the install, in the order it happened.
    pub notices: Vec<InstallNotice>,
}

/// What went wrong in an install that stands, as technical detail for logs. What a player reads is
/// chosen from it elsewhere.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum InstallNotice {
    /// The staged game did not answer when it was asked for its version: it ended with another
    /// status than 0, did not start or did not end in time.
    ProbeFailed {
        /// The game's exit code, when it started and ended with one.
        status: Option<i32>,
        /// The first line it wrote to its standard output.
        first_line: Option<String>,
        /// The end of what it wrote to its standard error.
        stderr_tail: String,
        /// Why the probe got no status from the game, when it did not: the game did not start,
        /// such as when a library it loads is missing, did not end in time, or could not be
        /// followed. `None` when the game ran and ended.
        start_error: Option<Box<str>>,
    },
    /// The record of installations would not take the installation.
    NotRecorded {
        /// What the record answered.
        detail: Box<str>,
    },
    /// Cleaning up after the receipt was written stopped part-way: the journal it leaves has the
    /// next start finish it.
    CleanupLeft {
        /// What stopped it.
        detail: Box<str>,
    },
}

impl InstallNotice {
    /// The notice's stable machine name, in camelCase, for reports and logs.
    pub fn rule(&self) -> &'static str {
        match self {
            InstallNotice::ProbeFailed { .. } => "probeFailed",
            InstallNotice::NotRecorded { .. } => "notRecorded",
            InstallNotice::CleanupLeft { .. } => "cleanupLeft",
        }
    }
}

/// What an install that failed left in the folder.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Changes {
    /// Nothing: the install failed before it made anything.
    None,
    /// What it made was taken back, and the folder is as it was.
    RolledBack,
    /// Some of what it made is left, with what the next start needs to finish or take it back; or,
    /// before it made anything else, an entry the folder's probe made and could not remove, which
    /// the error names and which a probe of that folder a minute or more later removes, when it
    /// can.
    Kept,
}

/// Why an install failed, and what it left.
#[derive(Debug, thiserror::Error)]
#[error("{error}")]
pub struct InstallFailure {
    /// Why it failed.
    pub error: InstallError,
    /// What it left in the folder.
    pub changes: Changes,
}

impl InstallFailure {
    /// The failure's stable machine name, its error's.
    pub fn rule(&self) -> &'static str {
        self.error.rule()
    }
}

/// Plans a fresh install into `destination` of the disc in `image`, which was judged whole when it
/// was opened, and of the runtime the launcher file `launcher` carries, for a launcher of
/// `launcher_version`, the disc's files held to the fingerprints `trust` holds.
///
/// In order: the system, which refuses the install when it runs the game only by emulating it,
/// the first of the plan's blockers; the runtime, held to the one this launcher installs, of its
/// platform and version, its files read no further than its release record; the disc's files,
/// held by their names to the sets of `trust`, as [`DiscTrust::candidates`] holds them, so that a
/// disc of other files is refused before any is read, on every system alike, their bytes being
/// held as the install copies them; on Windows the disc's icon, read no further than
/// [`MAX_TPL_LEN`](gdl_media::MAX_TPL_LEN) and one byte and made into the game's icon, so that an
/// icon the install could not set refuses it now; then the folder, judged for the names the install puts at its top and its state folder,
/// and for the room it needs. A runtime refused, an icon that cannot be made, a disc of files no
/// set holds, an image that cannot be read or a folder that cannot be judged is an error; what
/// the judging finds is listed in the plan, which keeps `trust` for the install.
///
/// Nothing is written but the entries the folder's probe makes and removes at once, and the
/// removal of those an earlier probe left in the folder it probes.
pub fn plan_install<R: Read + Seek>(
    image: &mut GameCubeImage,
    launcher: &mut Sections<R>,
    destination: &Path,
    launcher_version: &str,
    trust: &DiscTrust,
) -> Result<InstallPlan, InstallError> {
    plan_with(
        image,
        launcher,
        destination,
        launcher_version,
        trust,
        host_supported(),
        &FolderChecks::SHIPPED,
    )
}

/// Plans an install as [`plan_install`] does, for a system that `host` judged, asking the system
/// of the folder through `checks`.
pub(crate) fn plan_with<R: Read + Seek>(
    image: &mut GameCubeImage,
    launcher: &mut Sections<R>,
    destination: &Path,
    launcher_version: &str,
    trust: &DiscTrust,
    host: Result<(), Unsupported>,
    checks: &FolderChecks<'_>,
) -> Result<InstallPlan, InstallError> {
    let (runtime, runtime_roots) = runtime_of(launcher, launcher_version)?;
    trust.candidates(disc_files_of(image))?;
    #[cfg(windows)]
    check_icon(image)?;
    let disc = disc_of(image);
    let roots = roots_of(image, runtime_roots, runtime.platform);
    let mut names = roots.clone();
    names.push(install_name(STATE_DIR));
    let needed_bytes = runtime
        .bytes
        .saturating_add(disc.bytes)
        .saturating_add(launcher.file_len())
        .saturating_add(SPACE_MARGIN);
    let report =
        judge_with(destination, &names, needed_bytes, checks).map_err(InstallError::Destination)?;
    let mut blockers: Vec<Blocker> = host.err().map(Blocker::from).into_iter().collect();
    blockers.extend(report.blockers.iter().cloned());
    Ok(InstallPlan {
        destination: report.path.clone(),
        launcher_version: launcher_version.to_owned(),
        roots,
        disc,
        runtime,
        launcher_bytes: launcher.file_len(),
        needed_bytes,
        blockers,
        warnings: report.warnings.clone(),
        destination_report: report,
        disc_trust: trust.clone(),
    })
}

/// Installs the game as `plan` planned it, from the disc in `image` and the launcher file
/// `launcher` the plan was made of, telling `record` of the folder as the install goes, its
/// progress and cancel taken from `job`. The system is kept out of idle sleep while it runs.
///
/// In phases, each told before it begins: [`CHECK_DISC`], the disc's files held by their names
/// again to the fingerprints the plan was made against, which refuse a disc of other files as
/// [`InstallError::Fingerprint`], then the folder judged again, its first finding refusing the
/// install as [`InstallError::Blocked`]; [`PREPARE`], the record told, the folder and the missing
/// folders above it made, then the launcher's state folder, which no other launcher may have made
/// meanwhile, the lock taken, the folder judged again under it, the staging made and the journal
/// written; [`GET_RUNTIME`], every section of the launcher file read against its table and the
/// runtime staged, each file against its release record; [`COPY_DISC_FILES`], the disc's trees
/// staged and listed with their digests, and the launch settings the game reads written with
/// automatic updates on, each file's digest held to the fingerprints as it is copied, a file that
/// matches none refusing the install as [`InstallError::Fingerprint`]; on
/// Windows [`PERSONALISE`], the disc's icon set into the staged executable; [`COPY_LAUNCHER`], the
/// launcher file copied whole beside the folders for saves and settings; [`CHECK_GAME`], the staged
/// game asked for its version, whose failure is only a notice; and [`PUBLISH`], every root put in
/// place by a rename that never replaces anything, then the receipt written. The progress counts
/// the bytes of every part together, the sections read and the runtime, the disc and the launcher's
/// copy written, and ends at its total. The cancel is looked at as each phase but the publish
/// begins, and before every block and every entry within one.
///
/// The receipt in place is the point from which the installation stands: a write of it that
/// succeeded, or one that failed and left it there. What fails after it, in cleaning up, is a
/// notice for the next start to finish, and nothing takes back an install whose receipt stands:
/// a failure found beside one keeps everything, with the journal of the publish for the next start
/// to finish the install from ([`Changes::Kept`]). A failure or a cancel before it is the
/// install's, and takes back what the install made, under its lock: what the publish put in
/// place goes back into the staging, then the staging goes with the install's state files, its
/// journal and its state folder, then the folders it made, while they hold nothing, and the record
/// forgets the folder. A published `saves` or `config` folder that holds anything stays, and so
/// does a state folder that holds a name not the launcher's. The failure says what is left:
/// nothing made ([`Changes::None`]), all of it taken back ([`Changes::RolledBack`]), or some of it
/// kept, with the journal while it names anything, for the next start to take back
/// ([`Changes::Kept`]), the record still holding the folder. An entry that the folder's probe made
/// as the job judged the folder again, and could not remove, is kept too, before the record is
/// told of the folder: the error names it, and a probe of that folder a minute or more later
/// removes it, when it can; until then it stays, whatever an install made there meanwhile puts
/// beside it.
pub fn install_game<R: Read + Seek>(
    plan: &InstallPlan,
    image: &mut GameCubeImage,
    launcher: &mut Sections<R>,
    record: &mut dyn FolderRecord,
    job: &Job<'_>,
) -> Result<Installed, InstallFailure> {
    install_game_with(
        plan,
        image,
        launcher,
        record,
        job,
        &InstallSettings::shipped(),
    )
}

/// Installs the game as [`install_game`] does, asking the world beyond the folder through
/// `settings`.
pub(crate) fn install_game_with<R: Read + Seek>(
    plan: &InstallPlan,
    image: &mut GameCubeImage,
    launcher: &mut Sections<R>,
    record: &mut dyn FolderRecord,
    job: &Job<'_>,
    settings: &InstallSettings<'_>,
) -> Result<Installed, InstallFailure> {
    let _awake = keep_awake();
    Install::new(plan, *job, settings).run(image, launcher, record)
}

/// The names an install for `platform` may make at a folder's top, whatever disc and runtime it
/// installs, for judging a folder when neither is at hand: the disc's two folders as the game's
/// disc spells them, the folders for the player's saves and settings, the launcher's state folder,
/// for a platform a release is built for the launcher's copy and the game's executable, then the
/// files and folders a runtime may have at its top, Linux's libraries only for Linux. The
/// libraries a Windows runtime keeps at its top are left out, since only the runtime names them.
pub fn install_names(platform: Option<Platform>) -> Vec<RelPath> {
    let mut names = DISC_ROOTS.to_vec();
    names.extend([SAVES_FOLDER, CONFIG_FOLDER, STATE_DIR]);
    if let Some(platform) = platform {
        names.extend([installed_launcher_name(platform), platform.executable()]);
    }
    names.extend(ROOT_FILES);
    names.extend(
        ROOT_FOLDERS
            .into_iter()
            .filter(|&folder| folder != LIB_FOLDER || platform == Some(Platform::LinuxX64)),
    );
    names.into_iter().map(install_name).collect()
}

/// Whether `name` is one an install of any disc and runtime may put at a folder's top: one of the
/// disc's two folders, in any ASCII letter case as a disc may spell them, the folders for the
/// player's saves and settings, either platform's launcher copy or executable, a file or folder a
/// runtime may have at its top, or a library a Windows runtime keeps there.
fn is_install_root(name: &str) -> bool {
    DISC_ROOTS
        .iter()
        .any(|root| root.eq_ignore_ascii_case(name))
        || [SAVES_FOLDER, CONFIG_FOLDER].contains(&name)
        || Platform::ALL.into_iter().any(|platform| {
            installed_launcher_name(platform) == name || platform.executable() == name
        })
        || ROOT_FILES.contains(&name)
        || ROOT_FOLDERS.contains(&name)
        || ends_with_ignoring_case(name, LIBRARY_SUFFIX)
}

/// The runtime `launcher` carries, held to the one a launcher of `launcher_version` installs, as a
/// plan records it, with the first names of its files. The runtime is let go of before anything
/// else is read.
fn runtime_of<R: Read + Seek>(
    launcher: &mut Sections<R>,
    launcher_version: &str,
) -> Result<(RuntimeSummary, Vec<RelPath>), InstallError> {
    let payload = launcher.runtime().map_err(InstallError::Runtime)?;
    payload
        .for_launcher(launcher_version)
        .map_err(InstallError::Runtime)?;
    let info = payload.build_info();
    let summary = RuntimeSummary {
        version: info.version.clone(),
        commit: info.commit.clone(),
        platform: info.platform,
        files: payload.entries().len(),
        bytes: payload.declared_size(),
    };
    let roots = payload
        .entries()
        .iter()
        .map(|entry| first_of(&entry.name, &PAYLOAD_NAMES))
        .collect();
    Ok((summary, roots))
}

/// Makes the disc's icon into the icon the install sets into the game's Windows executable, and
/// refuses the install when it cannot be: the icon is read no further than one byte past the most
/// a TPL may hold, as the install reads the copy it makes. A judged disc always holds its icon; one
/// without it would be refused as an icon of no bytes.
#[cfg(windows)]
fn check_icon(image: &mut GameCubeImage) -> Result<(), InstallError> {
    let icon = icon_entry(image.entries()).cloned();
    let tpl = match icon {
        Some(entry) => image
            .read_entry(&entry, MAX_TPL_LEN)
            .map_err(InstallError::Image)?,
        None => Vec::new(),
    };
    let frame = first_frame(&tpl).map_err(|error| InstallError::Icon(IconError::Tpl(error)))?;
    icon_resources(&frame).map_err(InstallError::Icon)?;
    Ok(())
}

/// The disc's icon among `entries`, the disc's own spelling of [`DISC_ICON`] in any ASCII letter
/// case, as the disc's names are compared.
#[cfg(windows)]
fn icon_entry(entries: &[DiscEntry]) -> Option<&DiscEntry> {
    entries
        .iter()
        .find(|entry| entry.path.as_str().eq_ignore_ascii_case(DISC_ICON))
}

/// The disc paths of the files of the disc in `image`, as the disc spells them, in its file
/// table's order: those an install copies, and its fingerprints are held by.
fn disc_files_of(image: &GameCubeImage) -> impl Iterator<Item = &str> {
    image
        .entries()
        .iter()
        .filter(|entry| matches!(entry.kind, DiscEntryKind::File { .. }))
        .map(|entry| entry.path.as_str())
}

/// What a plan records of the disc in `image`.
fn disc_of(image: &GameCubeImage) -> DiscSummary {
    let folders = image
        .entries()
        .iter()
        .filter(|entry| entry.kind == DiscEntryKind::Folder)
        .count();
    DiscSummary {
        container: image.container(),
        revision: image.revision(),
        folders,
        files: image.entries().len() - folders,
        bytes: image.files_len(),
    }
}

/// The names an install of the disc in `image` and of a runtime whose files' first names are
/// `runtime` puts at a folder's top for `platform`, in byte order and each once.
fn roots_of(image: &GameCubeImage, runtime: Vec<RelPath>, platform: Platform) -> Vec<RelPath> {
    let disc = image
        .entries()
        .iter()
        .map(|entry| first_of(&entry.path, &DISC_NAMES));
    let own = [
        SAVES_FOLDER,
        CONFIG_FOLDER,
        installed_launcher_name(platform),
    ]
    .map(install_name);
    let roots: BTreeSet<RelPath> = disc.chain(runtime).chain(own).collect();
    roots.into_iter().collect()
}

/// The first name of `name`, which was read under `rules`: one of its components, and so a name
/// those rules take alone.
fn first_of(name: &RelPath, rules: &NameRules) -> RelPath {
    RelPath::parse(name.first(), rules).expect("a checked name's first component keeps its rules")
}

/// `name`, one of the names an install makes of its own at a folder's top.
fn install_name(name: &str) -> RelPath {
    RelPath::parse(name, &PAYLOAD_NAMES).expect("an install's names keep the payload's rules")
}

#[cfg(test)]
pub(crate) mod tests {
    use std::cell::{Cell, RefCell};
    use std::collections::{BTreeMap, BTreeSet};
    use std::fs;
    use std::io::{self, Cursor, Read, Seek};
    use std::panic::{AssertUnwindSafe, catch_unwind};
    use std::path::{Path, PathBuf};
    use std::process::ExitStatus;
    use std::slice;
    use std::sync::atomic::{AtomicBool, Ordering};
    use std::sync::{Arc, Mutex};
    use std::time::{Duration, Instant};

    use gdl_extract::{DigestTable, FingerprintRule};
    use gdl_files::{
        ALPHA_NAMES, BLOCK_LEN, Cancel, FilesError, FolderProbe, Job, NoProgress, PAYLOAD_NAMES,
        PENDING_SUFFIX, PROBE_PREFIX, PhaseId, ProbedFolder, Progress, RelPath, Volume, fill_from,
        retry_locked,
    };
    #[cfg(windows)]
    use gdl_files::{MAX_INSTALL_ROOT_UTF16, root_utf16_len};
    use gdl_fixtures::{
        EntryState, FstEntry, GAMECUBE_FIXTURE_FINGERPRINTS, ICON_DATA_AT, ICON_DISC_FILES,
        PLAYERS_GAMECUBE_TREE_VARIABLE, RawEntry, RawZip, RuntimeFiles, SYNTHETIC_ISO_LEN,
        WritesDenied, append_sections, backdate, deny_writes, folder_names, fst, icon_disc_receipt,
        icon_iso, iso_of, players_gamecube_image, players_gamecube_tree, repository_root,
        sha256_hex, snapshot, snapshot_outside, symlink_file, symlink_file_where_allowed,
        synthetic_ciso, synthetic_iso, tiny_elf, tiny_pe, tree_entries,
    };
    #[cfg(windows)]
    use gdl_fixtures::{deny_writes_below, fake_sign, long_root};
    use gdl_media::{Container, DiscEntryKind, GameCubeImage, MediaError, Sha256Digest};
    use gdl_release::{Platform, Version};
    use serde_json::{Value, json};
    use sha2::{Digest, Sha256};
    use tempfile::TempDir;

    use super::recover::recover_install_with;
    use super::settings::{InstallSettings, ProbeFn};
    use super::{
        CHECK_DISC, CHECK_GAME, CONFIG_FOLDER, COPY_DISC_FILES, COPY_LAUNCHER, Changes, CopiedFile,
        DISC_FILES, DISC_ROOTS, DiscFiles, DiscSummary, DiscTrust, FolderRecord, GET_RUNTIME,
        INSTALL_JOURNAL, INSTALL_STAGING_PREFIX, InstallError, InstallFailure, InstallNotice,
        InstallPlan, Installed, PREPARE, PUBLISH, RecoveryError, RecoveryOutcome, RuntimeSummary,
        SAVES_FOLDER, SPACE_MARGIN, Unrecorded, install_game_with, install_names, is_install_root,
        plan_install, plan_with,
    };
    use crate::catalog::LegendsCopy;
    use crate::compat::{Access, FIXED_NAMES, JOURNAL_NAMES, RANDOM_PREFIXES, RETIRED_PREFIX};
    use crate::destination::{
        Blocker, DestinationError, FolderChecks, alpha_name_in, no_legends_copies,
    };
    use crate::faults::{
        FailAt, FaultPoint, FaultPoints, Faults, INJECTED, NoFaults, OnPass, PanicAt,
    };
    use crate::folder::{
        InstallFolder, JOURNAL_DIR, LOCK_FILE, LockError, RECEIPT_FILE, STATE_DIR,
    };
    use crate::host::Unsupported;
    use crate::icon::IconError;
    #[cfg(windows)]
    use crate::icon::tests::assert_carries_the_golden_icon;
    use crate::icon::tests::built;
    #[cfg(windows)]
    use crate::icon::{DISC_ICON, personalise};
    use crate::inspect::FolderState;
    use crate::launch_settings::{LAUNCH_SETTINGS, read_launch_settings, set_automatic_updates};
    use crate::payload::{
        BUILD_INFO, DEFAULT_CONFIG, LIB_FOLDER, PayloadError, ROOT_FILES, ROOT_FOLDERS,
    };
    use crate::probe::{GameStartError, VersionProbe, probe_game_version_with};
    use crate::receipt::installed_launcher_name;
    use crate::sections::{RUNTIME_SECTION, Sections, SectionsError, WINDOW_SECTION};
    use crate::test_platform::{other_platform, this_platform};

    /// The version the tests' launcher and runtimes are of.
    const VERSION: &str = "1.0.0-beta";

    /// The commit the tests' runtimes say they were built from.
    const COMMIT: &str = "test-commit";

    /// The most bytes an error may take, so that returning one by value stays cheap.
    const MOST_ERROR_BYTES: usize = 128;

    /// The bytes the icon disc's files hold: `WAR.WAD`'s 32, `TOWER.WAD`'s 5 and its icon's 192.
    const ICON_DISC_BYTES: u64 = 32 + 5 + 192;

    /// The icon tests' name, in the icon vectors, of the icon disc's TPL.
    const ICON_DISC_TPL: &str = "rgb5a3";

    /// The machine Windows on ARM64 names itself by, which runs x64 programs only by emulating
    /// them.
    const ARM64_MACHINE: u16 = 0xAA64;

    /// What a probe finds in a folder of the tests' own, which takes anything: Windows' file
    /// systems ignore letter case, and the Linux tests' do not.
    const WRITABLE: FolderProbe = FolderProbe {
        writable: true,
        ignores_case: cfg!(windows),
    };

    /// The names an install of the icon disc and the standard runtime puts at a folder's top on
    /// Windows and on Linux, in byte order.
    const WINDOWS_ROOTS: [&str; 11] = [
        "Gauntlet",
        "GauntletDarkLegacy-Launcher.exe",
        "VERSION",
        "build-info.json",
        "carddemo",
        "config",
        "data",
        "gauntlet.exe",
        "portable.flag",
        "saves",
        "shaders",
    ];
    const LINUX_ROOTS: [&str; 11] = [
        "Gauntlet",
        "GauntletDarkLegacy-Launcher",
        "VERSION",
        "build-info.json",
        "carddemo",
        "config",
        "data",
        "gauntlet",
        "portable.flag",
        "saves",
        "shaders",
    ];

    /// The runtime of the installer's own tests, for `platform`, of the launcher's version.
    fn standard_runtime(platform: Platform) -> RuntimeFiles {
        RuntimeFiles::standard(platform.as_str(), VERSION)
    }

    /// A launcher file of this system's kind carrying `sections`, signed on Windows, as a release
    /// is, so that the file runs on past its table and trailer.
    fn launcher_file(sections: &[(&str, &[u8])]) -> Vec<u8> {
        let mut file = if cfg!(windows) { tiny_pe() } else { tiny_elf() };
        append_sections(&mut file, sections, 0);
        #[cfg(windows)]
        fake_sign(&mut file);
        file
    }

    /// The sections of the launcher file `file`, found and their table checked.
    fn launcher_of(file: Vec<u8>) -> Sections<Cursor<Vec<u8>>> {
        Sections::find(Cursor::new(file))
            .expect("the tests' launcher files keep the sections' rules")
            .expect("the tests' launcher files carry sections")
    }

    /// A launcher file carrying `runtime` as its runtime zip, with the sections found.
    fn launcher_carrying(runtime: &RuntimeFiles) -> Sections<Cursor<Vec<u8>>> {
        launcher_of(launcher_file(&[(RUNTIME_SECTION, &runtime.zip())]))
    }

    /// The image `bytes`, written into `dir` and opened as the player's image is.
    fn opened(dir: &Path, bytes: &[u8]) -> GameCubeImage {
        let path = dir.join("game.iso");
        fs::write(&path, bytes).unwrap();
        GameCubeImage::open(&path).unwrap()
    }

    /// How many bytes `runtime`'s files declare, its release record included.
    fn declared(runtime: &RuntimeFiles) -> u64 {
        let files: usize = runtime.files.iter().map(|(_, data)| data.len()).sum();
        (files + runtime.build_info_bytes().len()) as u64
    }

    /// `names`, each as text.
    fn texts(names: &[RelPath]) -> Vec<&str> {
        names.iter().map(RelPath::as_str).collect()
    }

    /// Plans the install of the disc `disc` and of `runtime` into `destination`, the disc held to
    /// its own fingerprints, on a system that `host` judged, with a folder probe that finds the
    /// folder `probe` and a volume of `available` bytes that runs programs.
    fn plan_standing_in(
        disc: &[u8],
        runtime: &RuntimeFiles,
        destination: &Path,
        host: Result<(), Unsupported>,
        probe: FolderProbe,
        available: u64,
    ) -> Result<InstallPlan, InstallError> {
        let source = tempfile::tempdir().unwrap();
        let mut image = opened(source.path(), disc);
        let trust = DiscTrust::of_image(&mut image);
        let mut launcher = launcher_carrying(runtime);
        let probe =
            move |_: &Path, _: ProbedFolder| -> Result<FolderProbe, FilesError> { Ok(probe) };
        let volume = move |_: &Path| -> io::Result<Volume> {
            Ok(Volume {
                available,
                noexec: false,
            })
        };
        let checks = FolderChecks {
            probe: &probe,
            volume: &volume,
            legends_copies: &no_legends_copies,
            ..FolderChecks::SHIPPED
        };
        plan_with(
            &mut image,
            &mut launcher,
            destination,
            VERSION,
            &trust,
            host,
            &checks,
        )
    }

    #[test]
    fn a_plan_reads_the_disc_and_the_runtime_and_judges_the_folder() {
        let source = tempfile::tempdir().unwrap();
        let top = tempfile::tempdir().unwrap();
        let mut image = opened(source.path(), &icon_iso());
        let platform = this_platform();
        let runtime = standard_runtime(platform);
        let file = launcher_file(&[(RUNTIME_SECTION, &runtime.zip())]);
        let file_len = file.len() as u64;
        let mut launcher = launcher_of(file);
        let destination = top.path().join("Games").join("Gauntlet Dark Legacy");

        let plan = plan_install(
            &mut image,
            &mut launcher,
            &destination,
            VERSION,
            &fixtures_trust(),
        )
        .unwrap();
        assert!(plan.is_ready(), "{plan:?}");
        assert!(plan.blockers.is_empty(), "{plan:?}");
        assert_eq!(plan.destination, destination);
        // The plan keeps the fingerprints it held the disc's files to, for the install.
        assert_eq!(plan.disc_trust, fixtures_trust());
        assert_eq!(plan.launcher_version, VERSION);
        let expected = match platform {
            Platform::WindowsX64 => WINDOWS_ROOTS,
            Platform::LinuxX64 => LINUX_ROOTS,
        };
        assert_eq!(texts(&plan.roots), expected);
        assert_eq!(
            plan.disc,
            DiscSummary {
                container: Container::GameCubeIso,
                revision: 1,
                folders: 5,
                files: 3,
                bytes: ICON_DISC_BYTES,
            }
        );
        assert_eq!(
            plan.runtime,
            RuntimeSummary {
                version: VERSION.to_owned(),
                commit: COMMIT.to_owned(),
                platform,
                files: runtime.files.len() + 1,
                bytes: declared(&runtime),
            }
        );
        // The launcher's copy is the whole file, its signature and all where it has one.
        assert_eq!(plan.launcher_bytes, file_len);
        assert_eq!(
            plan.needed_bytes,
            declared(&runtime) + ICON_DISC_BYTES + file_len + SPACE_MARGIN
        );

        // The folder was judged for the plan's names, the state folder's among them, and the
        // plan carries what the judging found.
        let report = &plan.destination_report;
        assert_eq!(report.path, destination);
        assert_eq!(report.exists, Some(false));
        assert_eq!(report.nearest_existing.as_deref(), Some(top.path()));
        assert_eq!(report.probe, Some(WRITABLE));
        assert!(report.available_bytes.is_some_and(|bytes| bytes > 0));
        assert_eq!(plan.warnings, report.warnings);
        assert_eq!(plan.blockers, report.blockers);
        // Nothing was made, in the folder or in the image's.
        assert!(folder_names(top.path()).unwrap().is_empty());
        assert_eq!(folder_names(source.path()).unwrap(), ["game.iso"]);
    }

    #[test]
    fn a_ciso_plans_as_its_iso() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let runtime = standard_runtime(this_platform());
        let plan_of = |disc: &[u8]| {
            plan_standing_in(disc, &runtime, &destination, Ok(()), WRITABLE, u64::MAX).unwrap()
        };
        let iso = plan_of(&icon_iso());
        let ciso = plan_of(&synthetic_ciso(&icon_iso()));
        assert_eq!(iso.disc.container, Container::GameCubeIso);
        assert_eq!(ciso.disc.container, Container::GameCubeCiso);
        assert_eq!(
            ciso,
            InstallPlan {
                disc: DiscSummary {
                    container: Container::GameCubeCiso,
                    ..iso.disc.clone()
                },
                ..iso
            }
        );
    }

    #[test]
    fn the_host_comes_first_and_the_folders_findings_follow() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let runtime = standard_runtime(this_platform());
        let unsupported = Unsupported {
            native_machine: ARM64_MACHINE,
        };
        let not_writable = FolderProbe {
            writable: false,
            ignores_case: false,
        };
        let plan = plan_standing_in(
            &icon_iso(),
            &runtime,
            &destination,
            Err(unsupported),
            not_writable,
            0,
        )
        .unwrap();
        assert!(!plan.is_ready());
        let folders = vec![
            Blocker::NotWritable {
                path: top.path().to_path_buf(),
            },
            Blocker::Space {
                needed: plan.needed_bytes,
                available: 0,
            },
        ];
        assert_eq!(plan.destination_report.blockers, folders);
        let mut expected = vec![Blocker::Unsupported {
            native_machine: ARM64_MACHINE,
        }];
        expected.extend(folders);
        assert_eq!(plan.blockers, expected);

        // A system that runs the game as it is built refuses nothing of its own.
        let plan =
            plan_standing_in(&icon_iso(), &runtime, &destination, Ok(()), WRITABLE, 0).unwrap();
        assert_eq!(plan.blockers, plan.destination_report.blockers);
        assert!(
            matches!(plan.blockers[..], [Blocker::Space { .. }]),
            "{plan:?}"
        );
    }

    #[test]
    fn the_room_needed_counts_the_runtime_the_disc_and_the_launcher_file() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let runtime = standard_runtime(this_platform());
        let needed = plan_standing_in(&icon_iso(), &runtime, &destination, Ok(()), WRITABLE, 0)
            .unwrap()
            .needed_bytes;
        // Exactly the room needed is room enough, and a byte less is not.
        let plan = plan_standing_in(
            &icon_iso(),
            &runtime,
            &destination,
            Ok(()),
            WRITABLE,
            needed,
        )
        .unwrap();
        assert!(plan.is_ready(), "{plan:?}");
        assert_eq!(plan.destination_report.available_bytes, Some(needed));
        let plan = plan_standing_in(
            &icon_iso(),
            &runtime,
            &destination,
            Ok(()),
            WRITABLE,
            needed - 1,
        )
        .unwrap();
        assert_eq!(
            plan.blockers,
            [Blocker::Space {
                needed,
                available: needed - 1,
            }]
        );
    }

    #[test]
    fn a_runtime_of_another_platform_is_refused_before_anything_is_made() {
        let source = tempfile::tempdir().unwrap();
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let other = other_platform();
        let mut image = opened(source.path(), &icon_iso());
        let mut launcher = launcher_carrying(&standard_runtime(other));
        let refused = plan_install(
            &mut image,
            &mut launcher,
            &destination,
            VERSION,
            &fixtures_trust(),
        )
        .unwrap_err();
        assert!(
            matches!(
                refused,
                InstallError::Runtime(PayloadError::OtherPlatform { platform }) if platform == other
            ),
            "{refused:?}"
        );
        assert_eq!(refused.rule(), "otherPlatform");
        assert_eq!(
            refused.to_string(),
            format!(
                "This installer was built for a different operating system: the runtime is for {}",
                other.as_str()
            )
        );
        assert!(folder_names(top.path()).unwrap().is_empty());
    }

    #[test]
    fn a_runtime_the_launcher_does_not_install_is_refused() {
        let source = tempfile::tempdir().unwrap();
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let mut image = opened(source.path(), &icon_iso());
        let newer = RuntimeFiles::standard(this_platform().as_str(), "1.0.1");
        let cases: [(Vec<u8>, &str); 3] = [
            // A runtime of another version.
            (
                launcher_file(&[(RUNTIME_SECTION, &newer.zip())]),
                "otherVersion",
            ),
            // A launcher file that carries no runtime.
            (
                launcher_file(&[(WINDOW_SECTION, b"the window program")]),
                "missingSection",
            ),
            // A runtime section that holds no zip.
            (launcher_file(&[(RUNTIME_SECTION, b"not a zip")]), "archive"),
        ];
        for (file, rule) in cases {
            let mut launcher = launcher_of(file);
            let refused = plan_install(
                &mut image,
                &mut launcher,
                &destination,
                VERSION,
                &fixtures_trust(),
            )
            .unwrap_err();
            assert!(matches!(refused, InstallError::Runtime(_)), "{refused:?}");
            assert_eq!(refused.rule(), rule, "{refused:?}");
            assert!(folder_names(top.path()).unwrap().is_empty(), "{rule}");
        }
    }

    #[cfg(windows)]
    #[test]
    fn a_damaged_icon_is_refused_while_planning() {
        use gdl_fixtures::{iso_with_icon, tpl};
        use gdl_media::{MAX_TPL_LEN, TplRule};

        let source = tempfile::tempdir().unwrap();
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let runtime = standard_runtime(this_platform());
        let too_long = vec![0; usize::try_from(MAX_TPL_LEN).unwrap() + 1];
        let cases = [
            // The installer tests' disc, whose icon is four bytes of text.
            (synthetic_iso(), TplRule::Size),
            // An icon of an encoding the installer does not decode.
            (iso_with_icon(&tpl(9, 8, 8)), TplRule::Format),
            // An icon longer than a TPL may be.
            (iso_with_icon(&too_long), TplRule::Size),
        ];
        for (disc, expected) in cases {
            let mut image = opened(source.path(), &disc);
            let mut launcher = launcher_carrying(&runtime);
            let refused = plan_install(
                &mut image,
                &mut launcher,
                &destination,
                VERSION,
                &fixtures_trust(),
            )
            .unwrap_err();
            assert!(
                matches!(
                    refused,
                    InstallError::Icon(IconError::Tpl(MediaError::Tpl { rule, .. }))
                        if rule == expected
                ),
                "{refused:?}"
            );
            assert_eq!(refused.rule(), expected.as_str());
            drop(image);
            assert!(folder_names(top.path()).unwrap().is_empty());
        }
    }

    #[cfg(unix)]
    #[test]
    fn a_linux_plan_does_not_read_the_icon() {
        // The installer tests' disc, whose icon is four bytes of text, which Windows refuses
        // while planning.
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let runtime = standard_runtime(this_platform());
        let plan = plan_standing_in(
            &synthetic_iso(),
            &runtime,
            &destination,
            Ok(()),
            WRITABLE,
            u64::MAX,
        )
        .unwrap();
        assert!(plan.is_ready(), "{plan:?}");
        assert_eq!(plan.disc.bytes, 32 + 5 + 4);
        assert_eq!(texts(&plan.roots), LINUX_ROOTS);
    }

    #[test]
    fn a_plan_names_the_roots_the_folder_holds_already() {
        let source = tempfile::tempdir().unwrap();
        let top = tempfile::tempdir().unwrap();
        let destination = top.path();
        for folder in ["Gauntlet", SAVES_FOLDER, CONFIG_FOLDER] {
            fs::create_dir(destination.join(folder)).unwrap();
        }
        fs::write(destination.join("DATA"), b"the player's own").unwrap();
        let before = folder_names(destination).unwrap();
        let mut image = opened(source.path(), &icon_iso());
        let mut launcher = launcher_carrying(&standard_runtime(this_platform()));
        let plan = plan_install(
            &mut image,
            &mut launcher,
            destination,
            VERSION,
            &fixtures_trust(),
        )
        .unwrap();
        assert!(!plan.is_ready());
        // Each named as the install spells it, in byte order. Names are compared in upper case on
        // every system, so on Linux the game's executable, `gauntlet`, is taken by the disc's
        // folder too.
        let mut taken = vec!["Gauntlet", "config", "data", "saves"];
        if this_platform() == Platform::LinuxX64 {
            taken.insert(3, "gauntlet");
        }
        assert_eq!(
            plan.blockers,
            [Blocker::Collision {
                names: taken.into_iter().map(str::to_owned).collect(),
            }]
        );
        assert_eq!(folder_names(destination).unwrap(), before);
        assert_eq!(
            fs::read(destination.join("DATA")).unwrap(),
            b"the player's own"
        );
    }

    #[test]
    fn a_folder_that_cannot_be_judged_is_refused() {
        let source = tempfile::tempdir().unwrap();
        let mut image = opened(source.path(), &icon_iso());
        let mut launcher = launcher_carrying(&standard_runtime(this_platform()));
        // An empty path names no folder, and cannot be made absolute.
        let refused = plan_install(
            &mut image,
            &mut launcher,
            Path::new(""),
            VERSION,
            &fixtures_trust(),
        )
        .unwrap_err();
        assert!(
            matches!(
                refused,
                InstallError::Destination(DestinationError::Io { .. })
            ),
            "{refused:?}"
        );
        assert_eq!(refused.rule(), "io");
    }

    #[test]
    fn an_invalid_image_is_refused_before_anything_is_made() {
        // The disc is judged whole as its image is opened, so a plan is never made of one that is
        // refused, and nothing is made for it.
        let source = tempfile::tempdir().unwrap();
        for (bytes, rule) in [
            (Vec::new(), "outsideImage"),
            (b"not a game".to_vec(), "outsideImage"),
        ] {
            let path = source.path().join("game.iso");
            fs::write(&path, &bytes).unwrap();
            let before = snapshot(source.path()).unwrap();
            let refused = GameCubeImage::open(&path).unwrap_err();
            assert_eq!(refused.rule(), rule, "{refused:?}");
            // The image is only read: its folder holds what it held, the image as it was.
            assert_eq!(snapshot(source.path()).unwrap(), before, "{rule}");
            assert_eq!(fs::read(&path).unwrap(), bytes, "{rule}");
        }
    }

    #[test]
    fn a_plans_names_are_among_those_a_folder_is_checked_against() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let platform = this_platform();
        let plan = plan_standing_in(
            &icon_iso(),
            &standard_runtime(platform),
            &destination,
            Ok(()),
            WRITABLE,
            u64::MAX,
        )
        .unwrap();
        let checked = install_names(Some(platform));
        for root in &plan.roots {
            assert!(checked.contains(root), "{root:?} of {checked:?}");
            assert!(is_install_root(root.as_str()), "{root:?}");
        }
        let state = RelPath::parse(STATE_DIR, &PAYLOAD_NAMES).unwrap();
        assert!(checked.contains(&state));
        assert!(!plan.roots.contains(&state));
    }

    #[test]
    fn an_install_root_is_a_name_an_install_puts_at_a_folders_top() {
        let mut roots = vec![
            "Gauntlet", "GAUNTLET", "carddemo", "CardDemo", "saves", "config",
        ];
        for platform in Platform::ALL {
            roots.extend([installed_launcher_name(platform), platform.executable()]);
        }
        roots.extend(ROOT_FILES);
        roots.extend(ROOT_FOLDERS);
        roots.extend(["SDL2.dll", "zlib1.DLL"]);
        for root in roots {
            assert!(is_install_root(root), "{root}");
        }
        // The player's own names, the launcher's state folder, and the install's own names in
        // another letter case, which no install writes.
        for name in [
            "user.txt",
            "setup.exe",
            STATE_DIR,
            "Saves",
            "CONFIG",
            "Data",
            "VERSION.txt",
            "dll",
        ] {
            assert!(!is_install_root(name), "{name}");
        }
    }

    #[test]
    fn a_folder_is_checked_against_every_name_an_install_makes() {
        let common_files = ["VERSION", "build-info.json", "portable.flag"];
        let common_folders = ["shaders", "data", "licenses"];
        let mut windows = vec!["Gauntlet", "carddemo", "saves", "config", STATE_DIR];
        windows.extend(["GauntletDarkLegacy-Launcher.exe", "gauntlet.exe"]);
        windows.extend(common_files);
        windows.extend(common_folders);
        let mut linux = vec!["Gauntlet", "carddemo", "saves", "config", STATE_DIR];
        linux.extend(["GauntletDarkLegacy-Launcher", "gauntlet"]);
        linux.extend(common_files);
        linux.extend(common_folders);
        linux.push("lib");
        let mut unknown = vec!["Gauntlet", "carddemo", "saves", "config", STATE_DIR];
        unknown.extend(common_files);
        unknown.extend(common_folders);
        for (platform, expected) in [
            (Some(Platform::WindowsX64), windows),
            (Some(Platform::LinuxX64), linux),
            (None, unknown),
        ] {
            assert_eq!(texts(&install_names(platform)), expected, "{platform:?}");
        }
        assert!(ROOT_FOLDERS.contains(&LIB_FOLDER));
        // The room an install keeps free, as the release scripts' installer keeps it.
        assert_eq!(SPACE_MARGIN, 64 << 20);
    }

    #[test]
    fn install_notices_name_their_rules() {
        let cases = [
            (
                InstallNotice::ProbeFailed {
                    status: Some(2),
                    first_line: None,
                    stderr_tail: String::new(),
                    start_error: None,
                },
                "probeFailed",
            ),
            (
                InstallNotice::NotRecorded {
                    detail: "the record is full".into(),
                },
                "notRecorded",
            ),
            (
                InstallNotice::CleanupLeft {
                    detail: "install-AbC123xy: in use".into(),
                },
                "cleanupLeft",
            ),
        ];
        for (notice, rule) in cases {
            assert_eq!(notice.rule(), rule, "{notice:?}");
        }
    }

    #[test]
    fn install_errors_name_their_rules_and_stay_small() {
        let path = PathBuf::from("game");
        let cases = [
            (
                InstallError::Blocked(Blocker::Space {
                    needed: 2,
                    available: 1,
                }),
                "space",
                "Not enough free disk space for the installation".to_owned(),
            ),
            (
                InstallError::Destination(DestinationError::Io {
                    path: path.clone(),
                    source: io::Error::other("refused"),
                }),
                "io",
                format!("{}: refused", path.display()),
            ),
            (
                InstallError::Image(MediaError::Cancelled),
                "cancelled",
                "cancelled".to_owned(),
            ),
            (
                InstallError::Fingerprint {
                    path: "Gauntlet/PDATA/WAR.WAD".into(),
                    rule: FingerprintRule::Digest,
                },
                "fingerprintDigest",
                "Gauntlet/PDATA/WAR.WAD: fingerprintDigest".to_owned(),
            ),
            (
                InstallError::Fingerprint {
                    path: "ab".repeat(32).into(),
                    rule: FingerprintRule::Unexpected,
                },
                "fingerprintUnexpected",
                format!("{}: fingerprintUnexpected", "ab".repeat(32)),
            ),
            (
                InstallError::Icon(IconError::Decoded),
                "decoded",
                "Invalid decoded icon".to_owned(),
            ),
            (
                InstallError::Runtime(PayloadError::Sections(SectionsError::NoSections)),
                "noSections",
                SectionsError::NoSections.to_string(),
            ),
            (
                InstallError::Launcher(SectionsError::TableHash),
                "tableHash",
                SectionsError::TableHash.to_string(),
            ),
            (
                InstallError::Lock(LockError::Busy),
                "busy",
                "Another job is using this installation".to_owned(),
            ),
            (
                InstallError::Files(FilesError::Exists { path: path.clone() }),
                "exists",
                format!(
                    "Destination changed during installation: {}",
                    path.display()
                ),
            ),
            (
                InstallError::Io {
                    path: path.clone(),
                    source: io::Error::other("refused"),
                },
                "io",
                format!("{}: refused", path.display()),
            ),
            (
                InstallError::Record {
                    source: io::Error::other("refused"),
                },
                "record",
                "the record of installations refused the destination: refused".to_owned(),
            ),
            (
                InstallError::Cancelled,
                "cancelled",
                "Installation cancelled; no game files were installed.".to_owned(),
            ),
        ];
        for (error, rule, text) in cases {
            assert_eq!(error.rule(), rule, "{error:?}");
            assert_eq!(error.to_string(), text, "{error:?}");
            let failure = InstallFailure {
                error,
                changes: Changes::Kept,
            };
            assert_eq!(failure.rule(), rule);
            assert_eq!(failure.to_string(), text);
        }
        assert!(size_of::<InstallError>() <= MOST_ERROR_BYTES);
        assert!(size_of::<InstallFailure>() <= MOST_ERROR_BYTES);
        assert!(size_of::<DestinationError>() <= MOST_ERROR_BYTES);
        assert!(size_of::<IconError>() <= MOST_ERROR_BYTES);
        assert!(size_of::<RecoveryError>() <= MOST_ERROR_BYTES);
        assert!(size_of::<super::rollback::RollbackError>() <= MOST_ERROR_BYTES);
    }

    /// The fingerprints of the tests' own discs: the synthetic disc's set, then the icon disc's.
    pub(super) fn fixtures_trust() -> DiscTrust {
        DiscTrust::parse(GAMECUBE_FIXTURE_FINGERPRINTS).unwrap()
    }

    /// The SHA-256 digest of no bytes.
    const EMPTY_SHA256: &str = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";

    /// What the stand-in personaliser appends to the executable it is given.
    #[cfg(windows)]
    const ICON_MARK: &[u8] = b" with the disc's icon";

    /// The longest a probe of a program that cannot load may take before the install goes on.
    const PROBE_FAILS_WITHIN: Duration = Duration::from_secs(5);

    /// The disc and the launcher file an install test installs from: the disc written as the
    /// player's image is, and a launcher file of this system's kind carrying the standard runtime.
    pub(super) struct Inputs {
        /// The folder the image is written into.
        source: TempDir,
        /// The runtime the launcher file carries.
        runtime: RuntimeFiles,
        /// The launcher file.
        pub(super) launcher: Vec<u8>,
    }

    impl Inputs {
        pub(super) fn of(disc: &[u8]) -> Inputs {
            let runtime = standard_runtime(this_platform());
            let zip = runtime.zip();
            Inputs::carrying(disc, runtime, &zip)
        }

        /// The disc `disc` and a launcher file carrying `zip`, the archive of `runtime`.
        fn carrying(disc: &[u8], runtime: RuntimeFiles, zip: &[u8]) -> Inputs {
            let source = tempfile::tempdir().unwrap();
            fs::write(source.path().join("game.iso"), disc).unwrap();
            let launcher = launcher_file(&[(RUNTIME_SECTION, zip)]);
            Inputs {
                source,
                runtime,
                launcher,
            }
        }

        fn image(&self) -> GameCubeImage {
            GameCubeImage::open(&self.source.path().join("game.iso")).unwrap()
        }

        fn sections(&self) -> Sections<Cursor<Vec<u8>>> {
            launcher_of(self.launcher.clone())
        }

        /// The install of the inputs into `destination`, planned, the disc held to its own
        /// fingerprints, so that any disc a test builds installs.
        fn plan(&self, destination: &Path) -> InstallPlan {
            let mut image = self.image();
            let trust = DiscTrust::of_image(&mut image);
            self.plan_held(destination, &trust).unwrap()
        }

        /// The install of the inputs into `destination`, planned, the disc held to `trust`.
        fn plan_held(
            &self,
            destination: &Path,
            trust: &DiscTrust,
        ) -> Result<InstallPlan, InstallError> {
            plan_install(
                &mut self.image(),
                &mut self.sections(),
                destination,
                VERSION,
                trust,
            )
        }

        /// Installs the inputs as `plan` planned, telling `record`, with `job`'s cancel and
        /// progress and the world beyond the folder as `settings` gives it.
        fn install(
            &self,
            plan: &InstallPlan,
            record: &mut dyn FolderRecord,
            job: &Job<'_>,
            settings: &InstallSettings<'_>,
        ) -> Result<Installed, InstallFailure> {
            install_game_with(
                plan,
                &mut self.image(),
                &mut self.sections(),
                record,
                job,
                settings,
            )
        }

        /// Plans and installs the inputs into `destination` with the stand-ins, nothing recorded
        /// and no progress followed.
        fn install_into(&self, destination: &Path) -> Result<Installed, InstallFailure> {
            let plan = self.plan(destination);
            let cancel = Cancel::default();
            let job = Job {
                cancel: &cancel,
                progress: &NoProgress,
            };
            self.install(
                &plan,
                &mut Unrecorded,
                &job,
                &standing_in(&NoFaults, &answering),
            )
        }
    }

    /// The world beyond the folder as the install tests give it: `faults`, the folder judged as the
    /// launcher judges it, the probe `probe`, on Windows a personaliser that marks the executable
    /// rather than edit it, and a shell nobody tells.
    pub(super) fn standing_in<'a>(
        faults: &'a dyn FaultPoints,
        probe: &'a ProbeFn,
    ) -> InstallSettings<'a> {
        InstallSettings {
            faults,
            folders: &FolderChecks {
                legends_copies: &no_legends_copies,
                ..FolderChecks::SHIPPED
            },
            probe,
            #[cfg(windows)]
            personalise: &marking,
            notify_shell: &unheard,
        }
    }

    /// A shell that is told nothing it keeps.
    fn unheard(_: &Path) {}

    /// The status a program that ended with exit code `code` has.
    #[cfg(unix)]
    fn exit_status(code: u8) -> ExitStatus {
        use std::os::unix::process::ExitStatusExt;
        ExitStatus::from_raw(i32::from(code) << 8)
    }

    /// The status a program that ended with exit code `code` has.
    #[cfg(windows)]
    fn exit_status(code: u8) -> ExitStatus {
        use std::os::windows::process::ExitStatusExt;
        ExitStatus::from_raw(u32::from(code))
    }

    /// A probe that finds the game answering with the launcher's version.
    pub(super) fn answering(_: &Path, _: &Cancel) -> Result<VersionProbe, GameStartError> {
        Ok(VersionProbe {
            status: exit_status(0),
            first_line: Some(VERSION.to_owned()),
            stderr_tail: String::new(),
        })
    }

    /// A probe that finds the game ending with exit code 3, saying why on its standard error.
    fn failing(_: &Path, _: &Cancel) -> Result<VersionProbe, GameStartError> {
        Ok(VersionProbe {
            status: exit_status(3),
            first_line: Some("no".to_owned()),
            stderr_tail: "the game is broken".to_owned(),
        })
    }

    /// A personaliser that appends [`ICON_MARK`] to the executable rather than set an icon into it,
    /// as no executable the tests stage is a program the system edits.
    #[cfg(windows)]
    fn marking(
        executable: &Path,
        tpl: &[u8],
    ) -> Result<crate::icon::Personalised, crate::icon::IconError> {
        let mut bytes = fs::read(executable).unwrap();
        bytes.extend_from_slice(ICON_MARK);
        fs::write(executable, &bytes).unwrap();
        Ok(crate::icon::Personalised {
            executable_sha256: gdl_media::Sha256Digest::of(&bytes),
            icon_sha256: gdl_media::Sha256Digest::of(tpl),
        })
    }

    /// A record of installations that keeps what it is told, and refuses a pending folder when
    /// asked to; a stand-in for another launcher may act as the pending folder is told.
    #[derive(Default)]
    pub(super) struct Heard {
        /// What it was told, by the call's name, in order.
        pub(super) calls: Vec<(&'static str, PathBuf)>,
        /// Whether it refuses a pending folder.
        refuse_pending: bool,
        /// What happens as it is told of a pending folder.
        on_pending: Option<fn(&Path)>,
    }

    impl FolderRecord for Heard {
        fn pending(&mut self, destination: &Path) -> io::Result<()> {
            self.calls.push(("pending", destination.to_path_buf()));
            if let Some(act) = self.on_pending {
                act(destination);
            }
            if self.refuse_pending {
                return Err(io::Error::other("the record is full"));
            }
            Ok(())
        }

        fn installed(&mut self, destination: &Path) -> io::Result<()> {
            self.calls.push(("installed", destination.to_path_buf()));
            Ok(())
        }

        fn forget(&mut self, destination: &Path) -> io::Result<()> {
            self.calls.push(("forget", destination.to_path_buf()));
            Ok(())
        }
    }

    /// What an install told its progress.
    #[derive(Clone, Debug, PartialEq, Eq)]
    enum Said {
        /// A phase began.
        Phase(&'static str),
        /// This much of the total was done, of what file.
        Advance(u64, u64, Option<String>),
    }

    /// A progress that keeps what it is told, and asks the job to stop once an advance names the
    /// file it waits for.
    #[derive(Default)]
    struct Told {
        said: Mutex<Vec<Said>>,
        cancel_at: Option<(Cancel, String)>,
    }

    impl Told {
        fn said(&self) -> Vec<Said> {
            self.said.lock().unwrap().clone()
        }

        fn phases(&self) -> Vec<&'static str> {
            self.said()
                .into_iter()
                .filter_map(|said| match said {
                    Said::Phase(phase) => Some(phase),
                    Said::Advance(..) => None,
                })
                .collect()
        }

        fn advances(&self) -> Vec<(u64, u64, Option<String>)> {
            self.said()
                .into_iter()
                .filter_map(|said| match said {
                    Said::Advance(done, total, item) => Some((done, total, item)),
                    Said::Phase(_) => None,
                })
                .collect()
        }
    }

    impl Progress for Told {
        fn phase(&self, phase: PhaseId) {
            self.said.lock().unwrap().push(Said::Phase(phase.0));
        }

        fn advance(&self, done: u64, total: u64, item: Option<&RelPath>) {
            let item = item.map(|item| item.as_str().to_owned());
            if let Some((cancel, at)) = &self.cancel_at
                && item.as_deref() == Some(at.as_str())
            {
                cancel.cancel();
            }
            self.said
                .lock()
                .unwrap()
                .push(Said::Advance(done, total, item));
        }
    }

    /// Every entry under `top`, at any depth, by its path below `top`, with the alpha installer's
    /// name that the path holds, when it holds one, as the judging finds one on a destination's
    /// path: in any ASCII letter case and in the form Windows would make of each name. A link is
    /// listed and never followed.
    fn alpha_names_below(top: &Path) -> Vec<(PathBuf, Option<&'static str>)> {
        let mut entries = Vec::new();
        let mut folders = vec![top.to_path_buf()];
        while let Some(folder) = folders.pop() {
            for entry in fs::read_dir(&folder).unwrap() {
                let entry = entry.unwrap();
                let path = entry.path();
                let below = path.strip_prefix(top).unwrap().to_path_buf();
                if entry.file_type().unwrap().is_dir() {
                    folders.push(path);
                }
                let name = alpha_name_in(&below);
                entries.push((below, name));
            }
        }
        entries
    }

    /// Asserts that no entry under `top`, at any depth, has one of the alpha installer's names, as
    /// [`alpha_names_below`] finds them, and gives every entry's path below `top`.
    #[track_caller]
    pub(crate) fn assert_no_alpha_name(top: &Path, context: &str) -> Vec<PathBuf> {
        let entries = alpha_names_below(top);
        let named: Vec<&(PathBuf, Option<&str>)> =
            entries.iter().filter(|(_, name)| name.is_some()).collect();
        assert!(named.is_empty(), "{context}: {named:?}");
        entries.into_iter().map(|(path, _)| path).collect()
    }

    /// The names at the top of `folder` that the launcher's state or its probes take.
    fn launcher_names(folder: &Path) -> Vec<String> {
        folder_names(folder)
            .unwrap()
            .into_iter()
            .filter(|name| name.starts_with(STATE_DIR))
            .collect()
    }

    /// The icon disc with an empty file, `Gauntlet/PDATA/NONE.WAD`, right after `WAR.WAD`.
    fn disc_with_an_empty_file() -> Vec<u8> {
        disc_with_an_empty_file_and_icon(&built(ICON_DISC_TPL))
    }

    /// The disc of [`disc_with_an_empty_file`], with `icon` as its icon's bytes.
    fn disc_with_an_empty_file_and_icon(icon: &[u8]) -> Vec<u8> {
        const WAR_AT: usize = 0x2000;
        const TOWER_AT: usize = 0x2800;
        let war = [b'A'; 16];
        let table = fst(&[
            FstEntry::folder("Gauntlet", 0, 7),
            FstEntry::folder("PDATA", 1, 5),
            FstEntry::file("WAR.WAD", WAR_AT as u32, war.len() as u32),
            FstEntry::file("NONE.WAD", WAR_AT as u32, 0),
            FstEntry::folder("WDATA", 1, 7),
            FstEntry::file("TOWER.WAD", TOWER_AT as u32, 5),
            FstEntry::folder("carddemo", 0, 9),
            FstEntry::file("icon.tpl", ICON_DATA_AT as u32, icon.len() as u32),
        ]);
        iso_of(
            &table,
            &[
                (WAR_AT, &war[..]),
                (TOWER_AT, b"tower"),
                (ICON_DATA_AT, icon),
            ],
            SYNTHETIC_ISO_LEN,
        )
    }

    /// Installs the launcher file at `file` on disk, with the icon disc, into `destination`.
    fn install_from_file(inputs: &Inputs, file: &Path, destination: &Path) -> Installed {
        let mut launcher = Sections::of_path(file).unwrap().unwrap();
        let mut image = inputs.image();
        let plan = plan_install(
            &mut image,
            &mut launcher,
            destination,
            VERSION,
            &fixtures_trust(),
        )
        .unwrap();
        install_with(&plan, &mut image, &mut launcher).unwrap()
    }

    /// Installs as `plan` planned from `image` and `launcher`, with the stand-ins, nothing
    /// recorded and no progress followed.
    fn install_with<R: Read + Seek>(
        plan: &InstallPlan,
        image: &mut GameCubeImage,
        launcher: &mut Sections<R>,
    ) -> Result<Installed, InstallFailure> {
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        install_game_with(
            plan,
            image,
            launcher,
            &mut Unrecorded,
            &job,
            &standing_in(&NoFaults, &answering),
        )
    }

    #[test]
    fn an_install_keeps_what_the_folder_held_and_copies_the_disc_as_it_is() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        fs::create_dir(&destination).unwrap();
        fs::write(destination.join("setup.exe"), b"the player's setup").unwrap();
        let inputs = Inputs::of(&icon_iso());
        let plan = inputs.plan(&destination);
        let cancel = Cancel::default();
        let told = Told::default();
        let job = Job {
            cancel: &cancel,
            progress: &told,
        };
        let installed = inputs
            .install(
                &plan,
                &mut Unrecorded,
                &job,
                &standing_in(&NoFaults, &answering),
            )
            .unwrap();
        assert!(installed.notices.is_empty(), "{:?}", installed.notices);
        assert_eq!(installed.folder.root(), destination);
        assert_eq!(
            fs::read(destination.join("setup.exe")).unwrap(),
            b"the player's setup"
        );
        let mut war = vec![b'A'; 16];
        war.extend([0; 16]);
        assert_eq!(
            fs::read(destination.join("Gauntlet/PDATA/WAR.WAD")).unwrap(),
            war
        );
        for folder in ["Gauntlet/EMPTY", "carddemo", CONFIG_FOLDER, SAVES_FOLDER] {
            let metadata = fs::symlink_metadata(destination.join(folder)).unwrap();
            assert!(metadata.is_dir(), "{folder}");
        }
        assert_eq!(installed.receipt.disc_revision, 1);
        assert_eq!(installed.receipt.version, VERSION);
        let advances = told.advances();
        let (done, total, item) = advances.last().unwrap().clone();
        assert_eq!((done, item), (total, None));
        // The lock's file stays, free for the next job.
        let state = destination.join(STATE_DIR);
        assert!(
            fs::symlink_metadata(state.join(LOCK_FILE))
                .unwrap()
                .is_file()
        );
        drop(InstallFolder::at(&destination).unwrap().lock().unwrap());
    }

    #[test]
    fn a_ciso_installs_the_same_tree() {
        let top = tempfile::tempdir().unwrap();
        let from_iso = top.path().join("iso");
        let from_ciso = top.path().join("ciso");
        Inputs::of(&icon_iso()).install_into(&from_iso).unwrap();
        Inputs::of(&synthetic_ciso(&icon_iso()))
            .install_into(&from_ciso)
            .unwrap();
        assert_eq!(
            fs::read(from_ciso.join("Gauntlet/WDATA/TOWER.WAD")).unwrap(),
            b"tower"
        );
        assert_eq!(tree_entries(&from_ciso), tree_entries(&from_iso));
    }

    /// The icon disc's files laid out elsewhere on a disc of the same tree: the icon first, then
    /// the tower's WAD, then the war's, each at another offset than the icon disc gives it.
    fn relaid_icon_disc() -> Vec<u8> {
        const ICON_AT: usize = 0x1000;
        const TOWER_AT: usize = 0x2000;
        const WAR_AT: usize = 0x3000;
        let icon = built(ICON_DISC_TPL);
        let table = fst(&[
            FstEntry::folder("Gauntlet", 0, 7),
            FstEntry::folder("PDATA", 1, 4),
            FstEntry::file("WAR.WAD", WAR_AT as u32, gdl_fixtures::WAR_WAD_LEN),
            FstEntry::folder("WDATA", 1, 6),
            FstEntry::file("TOWER.WAD", TOWER_AT as u32, 5),
            FstEntry::folder("EMPTY", 1, 7),
            FstEntry::folder("carddemo", 0, 9),
            FstEntry::file("icon.tpl", ICON_AT as u32, icon.len() as u32),
        ]);
        iso_of(
            &table,
            &[
                (ICON_AT, &icon[..]),
                (TOWER_AT, &b"tower"[..]),
                (WAR_AT, gdl_fixtures::WAR_WAD_DATA),
            ],
            SYNTHETIC_ISO_LEN,
        )
    }

    #[test]
    fn an_iso_its_ciso_a_trimmed_copy_and_a_relaid_copy_all_install() {
        // The icon disc as a player may keep it: as an ISO, as the ISO's sparse CISO, as the ISO
        // cut short after its last file's last byte, as a trimmer leaves it, and as the same files
        // laid out elsewhere. Each is held to the tests' fingerprints, not to its own, and each
        // installs the same tree.
        let iso = icon_iso();
        let icon = built(ICON_DISC_TPL);
        let icon_end = ICON_DATA_AT + icon.len();
        assert_eq!(
            &iso[ICON_DATA_AT..icon_end],
            icon,
            "the icon is the disc's last file"
        );
        assert!(iso[icon_end..].iter().all(|&byte| byte == 0));
        let discs = [
            ("iso", iso.clone()),
            ("ciso", synthetic_ciso(&iso)),
            ("trimmed", iso[..icon_end].to_vec()),
            ("relaid", relaid_icon_disc()),
        ];
        let top = tempfile::tempdir().unwrap();
        let trust = fixtures_trust();
        let mut trees = Vec::new();
        for (name, disc) in discs {
            let destination = top.path().join(name);
            let inputs = Inputs::of(&disc);
            let plan = inputs
                .plan_held(&destination, &trust)
                .unwrap_or_else(|error| panic!("{name}: {error:?}"));
            assert!(plan.is_ready(), "{name}: {:?}", plan.blockers);
            assert_eq!(plan.disc_trust, trust, "{name}");
            let cancel = Cancel::default();
            let job = Job {
                cancel: &cancel,
                progress: &NoProgress,
            };
            inputs
                .install(
                    &plan,
                    &mut Unrecorded,
                    &job,
                    &standing_in(&NoFaults, &answering),
                )
                .unwrap_or_else(|failure| panic!("{name}: {failure:?}"));
            trees.push((name, tree_entries(&destination)));
        }
        let (_, first) = &trees[0];
        for (name, tree) in &trees[1..] {
            assert_eq!(tree, first, "{name}");
        }
    }

    #[test]
    fn one_changed_byte_is_refused_naming_the_file_and_rolled_back() {
        // The icon disc with one byte of its war's WAD changed: it holds the files the tests'
        // fingerprints name, so the plan stands, and the copy refuses the file whose bytes no set
        // holds, taking back everything the install made.
        let mut disc = icon_iso();
        assert_eq!(
            &disc[gdl_fixtures::WAR_WAD_AT
                ..gdl_fixtures::WAR_WAD_AT + gdl_fixtures::WAR_WAD_DATA.len()],
            gdl_fixtures::WAR_WAD_DATA
        );
        disc[gdl_fixtures::WAR_WAD_AT] = b'B';
        let inputs = Inputs::of(&disc);
        let top = tempfile::tempdir().unwrap();
        let destination = destination_in(top.path(), true);
        let as_it_was = AsItWas::of(top.path(), &destination);
        let plan = inputs.plan_held(&destination, &fixtures_trust()).unwrap();
        assert!(plan.is_ready(), "{:?}", plan.blockers);
        let mut record = Heard::default();
        let cancel = Cancel::default();
        let told = Told::default();
        let job = Job {
            cancel: &cancel,
            progress: &told,
        };
        let failure = inputs
            .install(
                &plan,
                &mut record,
                &job,
                &standing_in(&NoFaults, &answering),
            )
            .unwrap_err();
        assert!(
            matches!(
                &failure.error,
                InstallError::Fingerprint { path, rule: FingerprintRule::Digest }
                    if &**path == "Gauntlet/PDATA/WAR.WAD"
            ),
            "{failure:?}"
        );
        assert_eq!(failure.rule(), "fingerprintDigest");
        assert_eq!(
            failure.to_string(),
            "Gauntlet/PDATA/WAR.WAD: fingerprintDigest"
        );
        assert_eq!(failure.changes, Changes::RolledBack);
        as_it_was.holds("a changed byte");
        assert_eq!(record.calls, heard_of(&destination, &["pending", "forget"]));
        // The copy stopped at the file, the first it copies: no phase came after it, and no file
        // after it was copied.
        assert_eq!(told.phases().last(), Some(&COPY_DISC_FILES.0));
        assert!(
            told.advances()
                .iter()
                .all(|(_, _, item)| item.as_deref() != Some("Gauntlet/WDATA/TOWER.WAD")),
            "{:?}",
            told.advances()
        );

        // Held to its own fingerprints, the same disc installs: what refused it was the trust.
        let elsewhere = top.path().join("elsewhere");
        inputs.install_into(&elsewhere).unwrap();
        assert_eq!(
            fs::read(elsewhere.join("Gauntlet/PDATA/WAR.WAD")).unwrap()[0],
            b'B'
        );
    }

    #[test]
    fn an_extra_file_is_refused_at_plan_naming_it() {
        // A disc with a file the tests' fingerprints hold in no set is refused by its name before
        // any file is read, naming the file, and nothing is made.
        const EXTRA: &str = "Gauntlet/PDATA/NONE.WAD";
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&disc_with_an_empty_file());
        let refused = inputs
            .plan_held(&destination, &fixtures_trust())
            .unwrap_err();
        assert!(
            matches!(
                &refused,
                InstallError::Fingerprint { path, rule: FingerprintRule::Missing }
                    if &**path == EXTRA
            ),
            "{refused:?}"
        );
        assert_eq!(refused.rule(), "fingerprintMissing");
        assert_eq!(refused.to_string(), format!("{EXTRA}: fingerprintMissing"));
        assert!(folder_names(top.path()).unwrap().is_empty());

        // Its names are held before its icon is read, so a disc of other files whose icon does
        // not decode is refused for its names, on every system alike.
        let damaged = Inputs::of(&disc_with_an_empty_file_and_icon(&gdl_fixtures::tpl(
            9, 8, 8,
        )));
        let refused = damaged
            .plan_held(&destination, &fixtures_trust())
            .unwrap_err();
        assert_eq!(refused.to_string(), format!("{EXTRA}: fingerprintMissing"));
        assert!(folder_names(top.path()).unwrap().is_empty());

        // The install holds the disc it is given to the plan's fingerprints again: a plan made of
        // the icon disc refuses the disc with the extra file, before anything is made.
        let plan = Inputs::of(&icon_iso())
            .plan_held(&destination, &fixtures_trust())
            .unwrap();
        let mut record = Heard::default();
        let cancel = Cancel::default();
        let told = Told::default();
        let job = Job {
            cancel: &cancel,
            progress: &told,
        };
        let failure = inputs
            .install(
                &plan,
                &mut record,
                &job,
                &standing_in(&NoFaults, &answering),
            )
            .unwrap_err();
        assert!(
            matches!(
                &failure.error,
                InstallError::Fingerprint { path, rule: FingerprintRule::Missing }
                    if &**path == EXTRA
            ),
            "{failure:?}"
        );
        assert_eq!(failure.changes, Changes::None);
        assert_eq!(told.phases(), [CHECK_DISC.0]);
        assert!(record.calls.is_empty(), "{:?}", record.calls);
        assert!(folder_names(top.path()).unwrap().is_empty());
    }

    #[test]
    fn a_missing_file_is_refused_at_plan_by_its_digest() {
        // The icon disc held to the fingerprints of the disc with an empty file, whose files are
        // the icon disc's by their names and one more: the disc lacks that one, and is refused
        // before any file is read, by the digest of the missing file's path, the fingerprints'
        // own key, and nothing is made. A disc lacking a file the reader needs is refused as its
        // image is opened, before any fingerprint is looked at.
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let trust = DiscTrust::of_image(&mut Inputs::of(&disc_with_an_empty_file()).image());
        let inputs = Inputs::of(&icon_iso());
        let refused = inputs.plan_held(&destination, &trust).unwrap_err();
        let key = DigestTable::path_key("Gauntlet/PDATA/NONE.WAD").hex();
        assert!(
            matches!(
                &refused,
                InstallError::Fingerprint { path, rule: FingerprintRule::Unexpected }
                    if **path == *key
            ),
            "{refused:?}"
        );
        assert_eq!(refused.rule(), "fingerprintUnexpected");
        assert_eq!(refused.to_string(), format!("{key}: fingerprintUnexpected"));
        assert!(folder_names(top.path()).unwrap().is_empty());
        // Held to the tests' fingerprints, the disc plans: what refused it was the trust.
        assert!(
            inputs
                .plan_held(&destination, &fixtures_trust())
                .unwrap()
                .is_ready()
        );
    }

    #[test]
    fn an_existing_root_is_a_collision_and_stays_as_it_was() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path();
        for folder in ["Gauntlet", SAVES_FOLDER, CONFIG_FOLDER] {
            fs::create_dir(destination.join(folder)).unwrap();
        }
        fs::write(destination.join("DATA"), b"the player's own").unwrap();
        let inputs = Inputs::of(&icon_iso());
        let plan = inputs.plan(destination);
        assert!(!plan.is_ready());
        let before = snapshot_outside(destination, STATE_DIR).unwrap();
        let mut record = Heard::default();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        let failure = inputs
            .install(
                &plan,
                &mut record,
                &job,
                &standing_in(&NoFaults, &answering),
            )
            .unwrap_err();
        // Names are compared in upper case on every system, so on Linux the game's executable,
        // `gauntlet`, is taken by the disc's folder too.
        let mut taken = vec!["Gauntlet", "config", "data", "saves"];
        if this_platform() == Platform::LinuxX64 {
            taken.insert(3, "gauntlet");
        }
        assert!(
            matches!(
                &failure.error,
                InstallError::Blocked(Blocker::Collision { names }) if *names == taken
            ),
            "{failure:?}"
        );
        assert_eq!(failure.changes, Changes::None);
        assert!(record.calls.is_empty(), "{:?}", record.calls);
        assert_eq!(snapshot_outside(destination, STATE_DIR).unwrap(), before);
        assert!(launcher_names(destination).is_empty());
        assert_eq!(
            fs::read(destination.join("DATA")).unwrap(),
            b"the player's own"
        );
    }

    /// What installing `inputs` into `destination` fails with when the job, judging the folder
    /// again, probes it with `probe`, the plan judged as the launcher judges it; the record must
    /// have been told nothing.
    #[track_caller]
    fn judged_again_with(
        inputs: &Inputs,
        destination: &Path,
        probe: &dyn Fn(&Path, ProbedFolder) -> Result<FolderProbe, FilesError>,
    ) -> InstallFailure {
        let folders = FolderChecks {
            probe,
            legends_copies: &no_legends_copies,
            ..FolderChecks::SHIPPED
        };
        let settings = InstallSettings {
            folders: &folders,
            ..standing_in(&NoFaults, &answering)
        };
        let (result, heard) = install_heard(inputs, destination, &settings);
        assert!(heard.is_empty(), "{heard:?}");
        result.unwrap_err()
    }

    #[test]
    fn the_job_judging_the_folder_again_makes_no_search_for_legends_copies() {
        // The plan warned of the Legends copies the game would find. The job reads only what
        // refuses the folder, before it makes anything and again under its lock, so a search
        // that fails the test when asked is never asked, and the install goes through.
        let inputs = Inputs::of(&icon_iso());
        let unasked = |folder: &Path| -> Vec<LegendsCopy> {
            panic!("the search was asked of {}", folder.display())
        };
        let folders = FolderChecks {
            legends_copies: &unasked,
            ..FolderChecks::SHIPPED
        };
        let settings = InstallSettings {
            folders: &folders,
            ..standing_in(&NoFaults, &answering)
        };
        let top = tempfile::tempdir().unwrap();
        let (result, _) = install_heard(&inputs, &top.path().join("game"), &settings);
        result.unwrap();
    }

    /// A folder probe that could not remove what it made, as the job judged the folder again
    /// before it made anything, leaves that entry, and the failure says that some is left: in the
    /// destination when it is there, else in the folder above it, nothing else made. A probe that
    /// failed before it made anything leaves nothing, and so does an error that names an entry no
    /// probe of the folder made: one there by another name, such as the name in upper case that
    /// the probe looks for its own entry by, one by a probe's name elsewhere, or a folder on the
    /// destination's path.
    #[test]
    fn a_probe_entry_the_job_could_not_remove_is_kept() {
        let inputs = Inputs::of(&icon_iso());
        let left_name = format!("{PROBE_PREFIX}Ab12Cd34");
        // As a scanner holding the file past the retry window would leave it.
        let leaving = |folder: &Path, _: ProbedFolder| -> Result<FolderProbe, FilesError> {
            let path = folder.join(&left_name);
            fs::write(&path, b"").unwrap();
            Err(FilesError::Io {
                path,
                source: io::Error::other("held"),
            })
        };
        let there = tempfile::tempdir().unwrap();
        let above = tempfile::tempdir().unwrap();
        let missing = above.path().join("game");
        for (destination, probed) in [
            (there.path(), there.path()),
            (missing.as_path(), above.path()),
        ] {
            let failure = judged_again_with(&inputs, destination, &leaving);
            assert!(
                matches!(
                    &failure.error,
                    InstallError::Destination(DestinationError::Files(FilesError::Io {
                        path, ..
                    })) if *path == probed.join(&left_name)
                ),
                "{failure:?}"
            );
            assert_eq!(failure.changes, Changes::Kept, "{}", destination.display());
            assert_eq!(folder_names(probed).unwrap(), [left_name.as_str()]);
        }

        let elsewhere = tempfile::tempdir().unwrap();
        let on_the_path = tempfile::tempdir().unwrap();
        let probe_named = on_the_path.path().join(&left_name);
        fs::create_dir(&probe_named).unwrap();
        let refusing = |at: PathBuf| {
            move |_: &Path, _: ProbedFolder| -> Result<FolderProbe, FilesError> {
                Err(FilesError::Io {
                    path: at.clone(),
                    source: io::Error::other("refused"),
                })
            }
        };
        let fresh = tempfile::tempdir().unwrap();
        let fresh_above = tempfile::tempdir().unwrap();
        let cases = [
            (fresh.path().to_path_buf(), fresh.path().to_path_buf()),
            (
                fresh.path().to_path_buf(),
                fresh.path().join(left_name.to_ascii_uppercase()),
            ),
            (
                fresh_above.path().join("game"),
                fresh_above.path().join("notes.txt"),
            ),
            (
                fresh.path().to_path_buf(),
                elsewhere.path().join(&left_name),
            ),
            (probe_named.join("game"), probe_named.clone()),
        ];
        for (destination, named) in cases {
            let failure = judged_again_with(&inputs, &destination, &refusing(named.clone()));
            assert_eq!(failure.changes, Changes::None, "{}", named.display());
        }
        assert!(folder_names(fresh.path()).unwrap().is_empty());
        assert!(folder_names(fresh_above.path()).unwrap().is_empty());
        assert!(folder_names(elsewhere.path()).unwrap().is_empty());
        assert!(folder_names(&probe_named).unwrap().is_empty());
    }

    #[test]
    fn another_launchers_state_folder_is_a_collision_left_as_it_was() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path();
        let state = destination.join(STATE_DIR);
        fs::create_dir(&state).unwrap();
        fs::write(state.join(LOCK_FILE), b"other process").unwrap();
        let inputs = Inputs::of(&icon_iso());
        let plan = inputs.plan(destination);
        let before = snapshot(destination).unwrap();
        let mut record = Heard::default();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        let failure = inputs
            .install(
                &plan,
                &mut record,
                &job,
                &standing_in(&NoFaults, &answering),
            )
            .unwrap_err();
        assert!(
            matches!(
                &failure.error,
                InstallError::Blocked(Blocker::Collision { names }) if *names == [STATE_DIR]
            ),
            "{failure:?}"
        );
        assert_eq!(failure.changes, Changes::None);
        assert!(record.calls.is_empty(), "{:?}", record.calls);
        // Nothing was made, opened or probed there.
        assert_eq!(snapshot(destination).unwrap(), before);
        assert_eq!(fs::read(state.join(LOCK_FILE)).unwrap(), b"other process");
    }

    #[test]
    fn a_state_folder_made_meanwhile_is_a_collision() {
        /// Another launcher, which makes its state folder as this install is recorded.
        fn another_launcher(destination: &Path) {
            let state = destination.join(STATE_DIR);
            fs::create_dir(&state).unwrap();
            fs::write(state.join(LOCK_FILE), b"other process").unwrap();
        }

        let top = tempfile::tempdir().unwrap();
        let destination = top.path();
        let inputs = Inputs::of(&icon_iso());
        let plan = inputs.plan(destination);
        assert!(plan.is_ready(), "{plan:?}");
        let mut record = Heard {
            on_pending: Some(another_launcher),
            ..Heard::default()
        };
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        let failure = inputs
            .install(
                &plan,
                &mut record,
                &job,
                &standing_in(&NoFaults, &answering),
            )
            .unwrap_err();
        assert!(
            matches!(
                &failure.error,
                InstallError::Blocked(Blocker::Collision { names }) if *names == [STATE_DIR]
            ),
            "{failure:?}"
        );
        // The install made nothing, and the record keeps the folder, whose entry is the other
        // launcher's now: forgetting it would hide that launcher's install from the next start.
        assert_eq!(failure.changes, Changes::None);
        let destination = destination.to_path_buf();
        assert_eq!(record.calls, [("pending", destination.clone())]);
        assert_eq!(folder_names(&destination).unwrap(), [STATE_DIR]);
        let state = destination.join(STATE_DIR);
        assert_eq!(folder_names(&state).unwrap(), [LOCK_FILE]);
        assert_eq!(fs::read(state.join(LOCK_FILE)).unwrap(), b"other process");
    }

    #[test]
    fn the_destination_is_judged_again_when_the_job_starts() {
        let inputs = Inputs::of(&icon_iso());
        // A root taken in a folder the plan found missing, and a state folder made in one the
        // plan found empty.
        for (made, taken) in [(SAVES_FOLDER, SAVES_FOLDER), (STATE_DIR, STATE_DIR)] {
            let top = tempfile::tempdir().unwrap();
            let destination = top.path().join("game");
            if made == STATE_DIR {
                fs::create_dir(&destination).unwrap();
            }
            let plan = inputs.plan(&destination);
            assert!(plan.is_ready(), "{plan:?}");
            fs::create_dir_all(destination.join(made)).unwrap();
            let mut record = Heard::default();
            let cancel = Cancel::default();
            let job = Job {
                cancel: &cancel,
                progress: &NoProgress,
            };
            let failure = inputs
                .install(
                    &plan,
                    &mut record,
                    &job,
                    &standing_in(&NoFaults, &answering),
                )
                .unwrap_err();
            assert!(
                matches!(
                    &failure.error,
                    InstallError::Blocked(Blocker::Collision { names }) if *names == [taken]
                ),
                "{failure:?}"
            );
            assert_eq!(failure.changes, Changes::None);
            assert!(record.calls.is_empty(), "{:?}", record.calls);
            assert_eq!(folder_names(&destination).unwrap(), [made]);
        }
    }

    #[test]
    fn a_plan_refused_for_its_system_stops_the_job_before_anything_is_made() {
        // Judging the folder again never asks of the system, so the job holds the plan's finding
        // of it, before the folder's.
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&icon_iso());
        let unsupported = Blocker::Unsupported {
            native_machine: ARM64_MACHINE,
        };
        let plan = plan_standing_in(
            &icon_iso(),
            &inputs.runtime,
            &destination,
            Err(Unsupported {
                native_machine: ARM64_MACHINE,
            }),
            WRITABLE,
            u64::MAX,
        )
        .unwrap();
        assert_eq!(plan.blockers, std::slice::from_ref(&unsupported));
        let mut record = Heard::default();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        let failure = inputs
            .install(
                &plan,
                &mut record,
                &job,
                &standing_in(&NoFaults, &answering),
            )
            .unwrap_err();
        assert!(
            matches!(&failure.error, InstallError::Blocked(blocker) if *blocker == unsupported),
            "{failure:?}"
        );
        assert_eq!(failure.rule(), "unsupported");
        assert_eq!(failure.changes, Changes::None);
        assert!(record.calls.is_empty(), "{:?}", record.calls);
        assert!(folder_names(top.path()).unwrap().is_empty());
    }

    /// A record of installations that, as it is told of the pending folder, after the folder was
    /// judged again, has `deny` keep `at` from taking new entries until it is dropped, and keeps
    /// what it hears.
    struct Denying {
        at: PathBuf,
        deny: fn(&Path) -> io::Result<WritesDenied>,
        denied: Option<WritesDenied>,
        calls: Vec<(&'static str, PathBuf)>,
    }

    impl Denying {
        fn new(at: &Path, deny: fn(&Path) -> io::Result<WritesDenied>) -> Denying {
            Denying {
                at: at.to_path_buf(),
                deny,
                denied: None,
                calls: Vec::new(),
            }
        }
    }

    impl FolderRecord for Denying {
        fn pending(&mut self, destination: &Path) -> io::Result<()> {
            self.calls.push(("pending", destination.to_path_buf()));
            self.denied = Some((self.deny)(&self.at)?);
            Ok(())
        }

        fn installed(&mut self, destination: &Path) -> io::Result<()> {
            self.calls.push(("installed", destination.to_path_buf()));
            Ok(())
        }

        fn forget(&mut self, destination: &Path) -> io::Result<()> {
            self.calls.push(("forget", destination.to_path_buf()));
            Ok(())
        }
    }

    #[test]
    fn a_folder_that_takes_no_new_folder_once_judged_is_not_writable() {
        // Whether this process is refused a new folder in a folder denied writes: root makes one
        // in any, and on Windows so does a process whose restore privilege is enabled.
        let looked = tempfile::tempdir().unwrap();
        let denied = deny_writes(looked.path()).unwrap();
        if !denied.proven() || !denied.refuses_folders() {
            eprintln!("skipped: this process makes a folder in a folder denied writes");
            return;
        }
        drop(denied);

        let inputs = Inputs::of(&icon_iso());
        // A missing folder to make under one that takes nothing new, and a state folder to make in
        // a folder that is there and takes nothing new.
        for holds_a_file in [false, true] {
            let top = tempfile::tempdir().unwrap();
            let destination = destination_in(top.path(), holds_a_file);
            let plan = inputs.plan(&destination);
            assert!(plan.is_ready(), "{plan:?}");
            let refusing = if holds_a_file {
                plan.destination.clone()
            } else {
                // The folder above the first the install makes, `Games`.
                plan.destination.ancestors().nth(2).unwrap().to_path_buf()
            };
            let mut record = Denying::new(&refusing, deny_writes);
            let cancel = Cancel::default();
            let job = Job {
                cancel: &cancel,
                progress: &NoProgress,
            };
            let failure = inputs
                .install(
                    &plan,
                    &mut record,
                    &job,
                    &standing_in(&NoFaults, &answering),
                )
                .unwrap_err();
            let denied = record.denied.take();
            assert!(denied.is_some(), "the folder was denied writes");
            drop(denied);
            assert!(
                matches!(
                    &failure.error,
                    InstallError::Blocked(Blocker::NotWritable { path }) if *path == refusing
                ),
                "{failure:?}"
            );
            assert_eq!(failure.rule(), "notWritable");
            assert_eq!(failure.changes, Changes::None);
            assert_eq!(
                record.calls,
                heard_of(&plan.destination, &["pending", "forget"])
            );
            if holds_a_file {
                assert_eq!(folder_names(&destination).unwrap(), [USER_FILE]);
                assert_eq!(fs::read(destination.join(USER_FILE)).unwrap(), USER_BYTES);
            } else {
                assert!(folder_names(top.path()).unwrap().is_empty());
            }
        }
    }

    #[cfg(windows)]
    #[test]
    fn a_path_refused_part_way_takes_back_the_folders_made_on_it() {
        // Whether this process is refused a new folder in a folder made in one denied writes
        // below it: a process whose restore privilege is enabled makes one.
        let looked = tempfile::tempdir().unwrap();
        let denied = deny_writes_below(looked.path()).unwrap();
        if !denied.refuses_folders() {
            eprintln!("skipped: this process makes a folder in a folder denied writes");
            return;
        }
        drop(denied);

        let inputs = Inputs::of(&icon_iso());
        let top = tempfile::tempdir().unwrap();
        // Two folders to make, once the folder was judged: `Games` in a folder whose new folders
        // take nothing new, which it makes, then the destination in it, which it cannot.
        let destination = destination_in(top.path(), false);
        let plan = inputs.plan(&destination);
        assert!(plan.is_ready(), "{plan:?}");
        let games = plan.destination.parent().unwrap().to_path_buf();
        let mut record = Denying::new(top.path(), deny_writes_below);
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        let failure = inputs
            .install(
                &plan,
                &mut record,
                &job,
                &standing_in(&NoFaults, &answering),
            )
            .unwrap_err();
        let denied = record.denied.take();
        assert!(denied.is_some(), "the folders below were denied writes");
        drop(denied);
        assert!(
            matches!(
                &failure.error,
                InstallError::Blocked(Blocker::NotWritable { path }) if *path == games
            ),
            "{failure:?}"
        );
        // The folder it made went, as the failure says, and the record forgets the destination.
        assert_eq!(failure.changes, Changes::RolledBack);
        assert!(folder_names(top.path()).unwrap().is_empty());
        assert_eq!(
            record.calls,
            heard_of(&plan.destination, &["pending", "forget"])
        );
    }

    #[test]
    fn the_record_hears_pending_then_installed() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&icon_iso());
        let plan = inputs.plan(&destination);
        let mut record = Heard::default();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        inputs
            .install(
                &plan,
                &mut record,
                &job,
                &standing_in(&NoFaults, &answering),
            )
            .unwrap();
        assert_eq!(
            record.calls,
            [
                ("pending", destination.clone()),
                ("installed", destination.clone())
            ]
        );
    }

    #[test]
    fn the_shell_is_told_of_the_installed_executable_once_it_stands() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&icon_iso());
        let plan = inputs.plan(&destination);
        let receipt = destination.join(STATE_DIR).join(RECEIPT_FILE);
        let heard = RefCell::new(Vec::new());
        let notify = |executable: &Path| {
            heard
                .borrow_mut()
                .push((executable.to_path_buf(), receipt.is_file()));
        };
        let settings = InstallSettings {
            notify_shell: &notify,
            ..standing_in(&NoFaults, &answering)
        };
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        inputs
            .install(&plan, &mut Unrecorded, &job, &settings)
            .unwrap();
        let executable = destination.join(this_platform().executable());
        assert_eq!(heard.into_inner(), [(executable, true)]);
    }

    #[test]
    fn a_refused_pending_record_makes_nothing() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&icon_iso());
        let plan = inputs.plan(&destination);
        let mut record = Heard {
            refuse_pending: true,
            ..Heard::default()
        };
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        let failure = inputs
            .install(
                &plan,
                &mut record,
                &job,
                &standing_in(&NoFaults, &answering),
            )
            .unwrap_err();
        assert!(
            matches!(failure.error, InstallError::Record { .. }),
            "{failure:?}"
        );
        assert_eq!(failure.rule(), "record");
        assert_eq!(failure.changes, Changes::None);
        assert_eq!(record.calls, [("pending", destination.clone())]);
        assert!(folder_names(top.path()).unwrap().is_empty());
    }

    #[test]
    fn the_launcher_copy_holds_the_launcher_files_bytes() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&icon_iso());
        let file = inputs.source.path().join("launcher");
        fs::write(&file, &inputs.launcher).unwrap();
        let installed = install_from_file(&inputs, &file, &destination);
        let name = installed_launcher_name(this_platform());
        assert_eq!(fs::read(destination.join(name)).unwrap(), inputs.launcher);
        assert_eq!(fs::read(&file).unwrap(), inputs.launcher);
        assert_eq!(installed.receipt.launcher.name, name);
        assert_eq!(
            installed.receipt.launcher.sha256,
            sha256_hex(&inputs.launcher)
        );
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            let mode = fs::metadata(destination.join(name)).unwrap().permissions();
            assert_eq!(mode.mode() & 0o777, 0o755);
        }
    }

    #[cfg(windows)]
    #[test]
    fn a_zone_identifier_does_not_follow_the_launcher_copy() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&icon_iso());
        let file = inputs.source.path().join("launcher.exe");
        fs::write(&file, &inputs.launcher).unwrap();
        let stream = |path: &Path| PathBuf::from(format!("{}:Zone.Identifier", path.display()));
        fs::write(stream(&file), b"[ZoneTransfer]\r\nZoneId=3\r\n").unwrap();
        assert!(fs::metadata(stream(&file)).is_ok());
        install_from_file(&inputs, &file, &destination);
        let copy = destination.join(installed_launcher_name(Platform::WindowsX64));
        assert_eq!(fs::read(&copy).unwrap(), inputs.launcher);
        let refused = fs::metadata(stream(&copy)).unwrap_err();
        assert_eq!(refused.kind(), io::ErrorKind::NotFound, "{refused}");
    }

    #[test]
    fn the_receipt_is_what_the_install_wrote() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&icon_iso());
        let installed = inputs.install_into(&destination).unwrap();
        // The executable as the install leaves it: on Windows, where the stand-in personaliser
        // marks it, with the mark after the runtime's bytes.
        let shipped = b"not a real executable";
        #[cfg(windows)]
        let executable = [shipped.as_slice(), ICON_MARK].concat();
        #[cfg(not(windows))]
        let executable = shipped.to_vec();
        let expected = icon_disc_receipt(&inputs.runtime, &inputs.launcher, &executable);
        let receipt = destination.join(STATE_DIR).join(RECEIPT_FILE);
        assert_eq!(fs::read_to_string(&receipt).unwrap(), expected);
        // The receipt the job gives back is the one it wrote, and reads back as the installation.
        let read: Value = serde_json::from_str(&expected).unwrap();
        assert_eq!(serde_json::to_value(&installed.receipt).unwrap(), read);
        let version = Version::parse(VERSION).unwrap();
        let game = installed.folder.installed(&version).unwrap();
        assert_eq!(game.receipt.as_ref(), Some(&installed.receipt));
    }

    #[test]
    fn disc_files_list_the_disc_in_its_order() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        Inputs::of(&icon_iso()).install_into(&destination).unwrap();
        let listed = destination.join(STATE_DIR).join(DISC_FILES);
        assert_eq!(fs::read_to_string(listed).unwrap(), ICON_DISC_FILES);
    }

    #[test]
    fn a_fresh_install_writes_launch_settings_with_automatic_updates_on() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let installed = Inputs::of(&icon_iso()).install_into(&destination).unwrap();

        // The text a new installation's settings hold, naming as the program the launcher copy
        // the install put in place, the one its receipt names.
        #[cfg(windows)]
        const PROGRAM: &str = "GauntletDarkLegacy-Launcher.exe";
        #[cfg(not(windows))]
        const PROGRAM: &str = "GauntletDarkLegacy-Launcher";
        let path = destination.join(STATE_DIR).join(LAUNCH_SETTINGS);
        assert_eq!(
            fs::read_to_string(&path).unwrap(),
            format!(
                "[launcher]\nschema = 1\nminLauncher = 1.0.0-beta\nprogram = {PROGRAM}\n\n\
                 [updates]\nautomatic = true\n"
            )
        );
        assert_eq!(installed.receipt.launcher.name, PROGRAM);
        assert!(destination.join(PROGRAM).is_file());

        // Read back, automatic updates are on and the file is this launcher's to change, which
        // it may then do.
        let version = Version::parse(VERSION).unwrap();
        let settings = read_launch_settings(&installed.folder).unwrap().unwrap();
        assert!(settings.automatic_updates());
        assert_eq!(settings.access(&version), Access::Writable);
        set_automatic_updates(&installed.folder, &version, false).unwrap();
        let changed = read_launch_settings(&installed.folder).unwrap().unwrap();
        assert!(!changed.automatic_updates());
    }

    #[test]
    fn the_journal_is_gone_and_the_state_folder_holds_what_an_installation_keeps() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        Inputs::of(&icon_iso()).install_into(&destination).unwrap();
        let state = destination.join(STATE_DIR);
        assert_eq!(
            folder_names(&state).unwrap(),
            [
                DISC_FILES,
                JOURNAL_DIR,
                LAUNCH_SETTINGS,
                LOCK_FILE,
                RECEIPT_FILE
            ]
        );
        assert!(folder_names(&state.join(JOURNAL_DIR)).unwrap().is_empty());
        let version = Version::parse(VERSION).unwrap();
        let inspection = InstallFolder::inspect(&destination, &version);
        assert_eq!(inspection.state, FolderState::Installed, "{inspection:?}");
        assert!(inspection.journals.is_empty());
    }

    #[test]
    fn phases_come_in_order_and_progress_reaches_the_total() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&icon_iso());
        let plan = inputs.plan(&destination);
        let cancel = Cancel::default();
        let told = Told::default();
        let job = Job {
            cancel: &cancel,
            progress: &told,
        };
        inputs
            .install(
                &plan,
                &mut Unrecorded,
                &job,
                &standing_in(&NoFaults, &answering),
            )
            .unwrap();
        let mut phases = vec![CHECK_DISC, PREPARE, GET_RUNTIME, COPY_DISC_FILES];
        #[cfg(windows)]
        phases.push(super::PERSONALISE);
        phases.extend([COPY_LAUNCHER, CHECK_GAME, PUBLISH]);
        let expected: Vec<&str> = phases.iter().map(|phase| phase.0).collect();
        assert_eq!(told.phases(), expected);

        // One total over the sections read, the runtime, the disc and the launcher's copy written,
        // never passed, which the launcher's copy reaches and the end tells again.
        let sections: u64 = inputs
            .sections()
            .sections()
            .iter()
            .map(|section| section.size)
            .sum();
        let total = sections + plan.runtime.bytes + plan.disc.bytes + plan.launcher_bytes;
        let advances = told.advances();
        assert!(
            advances
                .iter()
                .all(|&(done, of, _)| of == total && done <= total),
            "{advances:?}"
        );
        assert!(
            advances.windows(2).all(|pair| pair[0].0 <= pair[1].0),
            "{advances:?}"
        );
        assert_eq!(advances.last(), Some(&(total, total, None)));
        let before_publish = told
            .said()
            .into_iter()
            .take_while(|said| *said != Said::Phase(PUBLISH.0));
        assert!(
            before_publish
                .filter_map(|said| match said {
                    Said::Advance(done, ..) => Some(done),
                    Said::Phase(_) => None,
                })
                .any(|done| done == total),
            "{advances:?}"
        );
        // The disc's files are named as they are copied, in the file table's order.
        let named: Vec<String> = advances
            .iter()
            .filter_map(|(_, _, item)| item.clone())
            .filter(|item| item.starts_with("Gauntlet/") || item.starts_with("carddemo/"))
            .collect();
        let mut once = named.clone();
        once.dedup();
        assert_eq!(
            once,
            [
                "Gauntlet/PDATA/WAR.WAD",
                "Gauntlet/WDATA/TOWER.WAD",
                "carddemo/icon.tpl"
            ]
        );
    }

    #[test]
    fn a_probe_failure_is_a_notice_and_the_install_completes() {
        let inputs = Inputs::of(&icon_iso());
        // A game that answers with another status than 0, and the runtime's executable, which is
        // no program, probed as the launcher probes it: the system does not start it, and the
        // notice keeps what it answered after the probe's own words, which alone are the same on
        // every system.
        let probes: [(&'static ProbeFn, InstallNotice); 2] = [
            (
                &failing,
                InstallNotice::ProbeFailed {
                    status: Some(3),
                    first_line: Some("no".to_owned()),
                    stderr_tail: "the game is broken".to_owned(),
                    start_error: None,
                },
            ),
            (
                &probe_game_version_with,
                InstallNotice::ProbeFailed {
                    status: None,
                    first_line: None,
                    stderr_tail: String::new(),
                    start_error: Some("The game did not start: ".into()),
                },
            ),
        ];
        for (probe, notice) in probes {
            let top = tempfile::tempdir().unwrap();
            let destination = top.path().join("game");
            let plan = inputs.plan(&destination);
            let cancel = Cancel::default();
            let job = Job {
                cancel: &cancel,
                progress: &NoProgress,
            };
            // The probe alone is timed, not the install around it, whose copies and syncs a busy
            // machine may slow. A probe owns what it keeps, as the settings hold probes that
            // borrow nothing.
            let took = Arc::new(Mutex::new(None));
            let seen = Arc::clone(&took);
            let timed = move |executable: &Path, cancel: &Cancel| {
                let started = Instant::now();
                let probed = probe(executable, cancel);
                *seen.lock().unwrap() = Some(started.elapsed());
                probed
            };
            let installed = inputs
                .install(
                    &plan,
                    &mut Unrecorded,
                    &job,
                    &standing_in(&NoFaults, &timed),
                )
                .unwrap();
            let took = took.lock().unwrap().expect("the staged game was probed");
            assert!(took < PROBE_FAILS_WITHIN, "{took:?}");
            assert_eq!(cut_to_probe_words(installed.notices), [notice]);
            let receipt = destination.join(STATE_DIR).join(RECEIPT_FILE);
            assert!(fs::symlink_metadata(receipt).unwrap().is_file());
        }
    }

    /// `notices` with each start error cut to the probe's own words, up to and with the `": "`
    /// before what the system answered, which differs by system; a start error with nothing after
    /// those words fails.
    fn cut_to_probe_words(notices: Vec<InstallNotice>) -> Vec<InstallNotice> {
        const BEFORE_THE_SYSTEM: &str = ": ";
        notices
            .into_iter()
            .map(|notice| match notice {
                InstallNotice::ProbeFailed {
                    status,
                    first_line,
                    stderr_tail,
                    start_error: Some(why),
                } => {
                    let (words, answer) = why.split_once(BEFORE_THE_SYSTEM).unwrap();
                    assert!(!answer.is_empty(), "{why}");
                    InstallNotice::ProbeFailed {
                        status,
                        first_line,
                        stderr_tail,
                        start_error: Some(format!("{words}{BEFORE_THE_SYSTEM}").into()),
                    }
                }
                other => other,
            })
            .collect()
    }

    /// A way a probe ends with no status from the game, made anew for each probe as an
    /// [`io::Error`] cannot be cloned, and the text a notice keeps of it.
    pub(crate) type StartRefusal = (fn() -> GameStartError, &'static str);

    /// Every way a probe ends with no status from the game, the system's answer where it gives
    /// one, with the text a notice keeps of each. A cancel is not among them: it stops the job.
    pub(crate) fn start_refusals() -> [StartRefusal; 4] {
        [
            (
                || GameStartError::Start(io::Error::new(io::ErrorKind::NotFound, "no library")),
                "The game did not start: no library",
            ),
            (
                || GameStartError::TimedOut,
                "The game did not answer in time and was stopped",
            ),
            (
                || GameStartError::Io(io::Error::other("the wait failed")),
                "The game's run could not be followed: the wait failed",
            ),
            (
                || GameStartError::NotAbsolute,
                "The game's executable path is not absolute",
            ),
        ]
    }

    #[test]
    fn a_probe_that_did_not_start_keeps_why() {
        let inputs = Inputs::of(&icon_iso());
        for (refusal, why) in start_refusals() {
            let top = tempfile::tempdir().unwrap();
            let destination = top.path().join("game");
            let plan = inputs.plan(&destination);
            let cancel = Cancel::default();
            let job = Job {
                cancel: &cancel,
                progress: &NoProgress,
            };
            let probe = move |_: &Path, _: &Cancel| Err(refusal());
            let installed = inputs
                .install(
                    &plan,
                    &mut Unrecorded,
                    &job,
                    &standing_in(&NoFaults, &probe),
                )
                .unwrap();
            assert_eq!(
                installed.notices,
                [InstallNotice::ProbeFailed {
                    status: None,
                    first_line: None,
                    stderr_tail: String::new(),
                    start_error: Some(why.into()),
                }]
            );
            let receipt = destination.join(STATE_DIR).join(RECEIPT_FILE);
            assert!(fs::symlink_metadata(receipt).unwrap().is_file());
        }
    }

    /// What [`Watch`] finds as a point is passed: the point, what the journal holds then, and the
    /// names in the state folder.
    type Passed = (FaultPoint, Option<Value>, Vec<String>);

    /// Fault points that look at the install's folder as each is passed.
    struct Watch {
        state: PathBuf,
        seen: RefCell<Vec<Passed>>,
    }

    impl FaultPoints for Watch {
        fn pass(&self, point: FaultPoint) -> io::Result<()> {
            let journal = self.state.join(JOURNAL_DIR).join(INSTALL_JOURNAL);
            let journal = fs::read(journal)
                .ok()
                .map(|bytes| serde_json::from_slice(&bytes).unwrap());
            let names = folder_names(&self.state).unwrap();
            self.seen.borrow_mut().push((point, journal, names));
            Ok(())
        }
    }

    #[test]
    fn each_step_is_passed_once_it_is_made_and_recorded() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&icon_iso());
        let plan = inputs.plan(&destination);
        let watch = Watch {
            state: destination.join(STATE_DIR),
            seen: RefCell::new(Vec::new()),
        };
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        inputs
            .install(
                &plan,
                &mut Unrecorded,
                &job,
                &standing_in(&watch, &answering),
            )
            .unwrap();
        let seen = watch.seen.into_inner();
        let roots: Vec<&str> = plan.roots.iter().map(RelPath::as_str).collect();
        let staged = if cfg!(windows) { 5 } else { 4 };
        let mut points = vec![FaultPoint::Prepare; 3];
        points.extend(vec![FaultPoint::Stage; staged]);
        points.extend(vec![FaultPoint::Publish; roots.len() + 3]);
        points.extend([FaultPoint::Cleanup; 2]);
        assert_eq!(
            seen.iter().map(|(point, ..)| *point).collect::<Vec<_>>(),
            points
        );

        // The state folder made, then the lock, then the journal naming the staging.
        assert_eq!(seen[0].1, None);
        assert!(seen[0].2.is_empty(), "{:?}", seen[0].2);
        assert_eq!(seen[1].2, [LOCK_FILE]);
        let (_, journal, names) = &seen[2];
        let journal = journal.as_ref().unwrap();
        assert_eq!(journal["phase"], "staging");
        assert_eq!(journal["madeFolders"], 1);
        let staging = journal["staging"].as_str().unwrap();
        assert!(staging.starts_with(INSTALL_STAGING_PREFIX), "{staging}");
        assert_eq!(*names, [staging, JOURNAL_DIR, LOCK_FILE]);
        // Staging under that journal, the disc's list and the launch settings written once the
        // disc is copied.
        for (at, (_, journal, names)) in seen[3..3 + staged].iter().enumerate() {
            assert_eq!(journal.as_ref().unwrap()["phase"], "staging");
            assert_eq!(names.contains(&DISC_FILES.to_owned()), at >= 1, "{names:?}");
            assert_eq!(
                names.contains(&LAUNCH_SETTINGS.to_owned()),
                at >= 1,
                "{names:?}"
            );
        }
        // The publish: every root and the receipt in the journal before anything moves, then each
        // root recorded once it has moved, in byte order, and the receipt written last.
        let publish = &seen[3 + staged..3 + staged + roots.len() + 3];
        for (moved, (_, journal, names)) in publish.iter().enumerate() {
            let journal = journal.as_ref().unwrap();
            assert_eq!(journal["phase"], "publishing");
            assert_eq!(journal["roots"], json!(roots));
            let receipt = &journal["receipt"];
            assert_eq!(receipt["launcher"]["sha256"], sha256_hex(&inputs.launcher));
            let recorded = moved.saturating_sub(1).min(roots.len());
            assert_eq!(journal["published"], json!(roots[..recorded]), "{moved}");
            if (1..=roots.len()).contains(&moved) {
                assert!(destination.join(roots[moved - 1]).exists(), "{moved}");
            }
            let receipted = moved == roots.len() + 2;
            assert_eq!(
                names.contains(&RECEIPT_FILE.to_owned()),
                receipted,
                "{moved}"
            );
        }
        // Clean-up: committed with the staging there, then the staging gone and the journal left.
        let cleanup = &seen[seen.len() - 2..];
        assert_eq!(cleanup[0].1.as_ref().unwrap()["phase"], "committed");
        assert!(cleanup[0].2.contains(&staging.to_owned()));
        assert_eq!(cleanup[1].1.as_ref().unwrap()["phase"], "committed");
        assert!(!cleanup[1].2.contains(&staging.to_owned()));
    }

    /// Fault points that remove the staging the journal names as the clean-up begins, as a
    /// clean-up a crash cut short after the staging went leaves the folder.
    struct StagingGone {
        state: PathBuf,
    }

    impl FaultPoints for StagingGone {
        fn pass(&self, point: FaultPoint) -> io::Result<()> {
            if point == FaultPoint::Cleanup {
                let journal = self.state.join(JOURNAL_DIR).join(INSTALL_JOURNAL);
                let journal: Value = serde_json::from_slice(&fs::read(journal)?)?;
                let staging = self.state.join(journal["staging"].as_str().unwrap());
                if staging.exists() {
                    fs::remove_dir_all(staging)?;
                }
            }
            Ok(())
        }
    }

    #[test]
    fn a_staging_already_gone_counts_as_removed() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&icon_iso());
        let plan = inputs.plan(&destination);
        let gone = StagingGone {
            state: destination.join(STATE_DIR),
        };
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        let installed = inputs
            .install(
                &plan,
                &mut Unrecorded,
                &job,
                &standing_in(&gone, &answering),
            )
            .unwrap();
        assert!(installed.notices.is_empty(), "{:?}", installed.notices);
        let state = destination.join(STATE_DIR);
        assert_eq!(
            folder_names(&state).unwrap(),
            [
                DISC_FILES,
                JOURNAL_DIR,
                LAUNCH_SETTINGS,
                LOCK_FILE,
                RECEIPT_FILE
            ]
        );
        assert!(folder_names(&state.join(JOURNAL_DIR)).unwrap().is_empty());
    }

    #[test]
    fn an_empty_disc_file_is_made_told_and_a_cancel_is_heeded_before_it() {
        const EMPTY: &str = "Gauntlet/PDATA/NONE.WAD";
        const BEFORE_IT: &str = "Gauntlet/PDATA/WAR.WAD";
        let inputs = Inputs::of(&disc_with_an_empty_file());

        // Made as an empty file, listed with the digest of no bytes, and told once, adding nothing
        // to what was done.
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let plan = inputs.plan(&destination);
        let cancel = Cancel::default();
        let told = Told::default();
        let job = Job {
            cancel: &cancel,
            progress: &told,
        };
        inputs
            .install(
                &plan,
                &mut Unrecorded,
                &job,
                &standing_in(&NoFaults, &answering),
            )
            .unwrap();
        assert_eq!(fs::metadata(destination.join(EMPTY)).unwrap().len(), 0);
        let listed: Value = serde_json::from_slice(
            &fs::read(destination.join(STATE_DIR).join(DISC_FILES)).unwrap(),
        )
        .unwrap();
        assert_eq!(
            listed["files"][1],
            json!({"path": EMPTY, "size": 0, "sha256": EMPTY_SHA256})
        );
        let advances = told.advances();
        let at = advances
            .iter()
            .position(|(_, _, item)| item.as_deref() == Some(EMPTY))
            .unwrap();
        assert_eq!(advances[at - 1].2.as_deref(), Some(BEFORE_IT));
        assert_eq!(advances[at].0, advances[at - 1].0);
        let empty_told = advances
            .iter()
            .filter(|(_, _, item)| item.as_deref() == Some(EMPTY))
            .count();
        assert_eq!(empty_told, 1);

        // A cancel asked as the file before it is copied stops the install before it.
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let plan = inputs.plan(&destination);
        let cancel = Cancel::default();
        let told = Told {
            cancel_at: Some((cancel.clone(), BEFORE_IT.to_owned())),
            ..Told::default()
        };
        let job = Job {
            cancel: &cancel,
            progress: &told,
        };
        let failure = inputs
            .install(
                &plan,
                &mut Unrecorded,
                &job,
                &standing_in(&NoFaults, &answering),
            )
            .unwrap_err();
        assert!(
            matches!(failure.error, InstallError::Cancelled),
            "{failure:?}"
        );
        // What the install made was taken back.
        assert_eq!(failure.changes, Changes::RolledBack);
        assert!(!destination.exists());
        let said = told.said();
        assert_eq!(
            said.last(),
            Some(&Said::Advance(
                advances[at - 1].0,
                advances[at - 1].1,
                Some(BEFORE_IT.to_owned())
            ))
        );
    }

    #[cfg(unix)]
    #[test]
    fn a_linux_install_does_not_read_the_icon() {
        use gdl_fixtures::ICON_STAND_IN;

        // The installer tests' disc, whose icon is four bytes of text, which no Linux install
        // decodes.
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        Inputs::of(&synthetic_iso())
            .install_into(&destination)
            .unwrap();
        assert_eq!(
            fs::read(destination.join("carddemo/icon.tpl")).unwrap(),
            ICON_STAND_IN
        );
        let listed: Value = serde_json::from_slice(
            &fs::read(destination.join(STATE_DIR).join(DISC_FILES)).unwrap(),
        )
        .unwrap();
        assert_eq!(
            listed["files"][2],
            json!({
                "path": "carddemo/icon.tpl",
                "size": ICON_STAND_IN.len(),
                "sha256": sha256_hex(ICON_STAND_IN),
            })
        );
    }

    #[cfg(unix)]
    #[test]
    fn a_linux_install_keeps_the_shipped_executable() {
        use std::os::unix::fs::PermissionsExt;

        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&icon_iso());
        let installed = inputs.install_into(&destination).unwrap();
        assert_eq!(
            fs::read(destination.join("gauntlet")).unwrap(),
            b"not a real executable"
        );
        assert_eq!(installed.receipt.disc_icon, None);
        assert!(installed.receipt.installed_digests.is_empty());
        let mode = |name: &str| {
            fs::metadata(destination.join(name))
                .unwrap()
                .permissions()
                .mode()
                & 0o777
        };
        assert_eq!(mode("gauntlet"), 0o755);
        for name in [
            "VERSION",
            "build-info.json",
            "data/config.json",
            "shaders/test.spv",
        ] {
            assert_eq!(mode(name), 0o644, "{name}");
        }
    }

    #[cfg(windows)]
    #[test]
    fn the_system_is_kept_awake_while_installing() {
        use windows_sys::Win32::System::Power::{ES_CONTINUOUS, ES_SYSTEM_REQUIRED};

        use crate::platform;

        /// A progress that reads the thread's requests at the first advance of the disc's copy.
        #[derive(Default)]
        struct Awake {
            copying: AtomicBool,
            state: Mutex<Option<u32>>,
        }

        impl Progress for Awake {
            fn phase(&self, phase: PhaseId) {
                self.copying
                    .store(phase == COPY_DISC_FILES, Ordering::SeqCst);
            }

            fn advance(&self, _: u64, _: u64, _: Option<&RelPath>) {
                let mut state = self.state.lock().unwrap();
                if self.copying.load(Ordering::SeqCst) && state.is_none() {
                    *state = Some(platform::execution_state());
                }
            }
        }

        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&icon_iso());
        let plan = inputs.plan(&destination);
        let before = platform::execution_state();
        let awake = Awake::default();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &awake,
        };
        inputs
            .install(
                &plan,
                &mut Unrecorded,
                &job,
                &standing_in(&NoFaults, &answering),
            )
            .unwrap();
        assert_eq!(
            *awake.state.lock().unwrap(),
            Some(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)
        );
        assert_eq!(platform::execution_state(), before);
    }

    /// The icon disc and a launcher file whose runtime's executable is a copy of the program
    /// running these tests, a real linker's output with no signature, which the runtime holds as
    /// it is rather than deflated, so that its megabytes build fast; and the program's bytes.
    #[cfg(windows)]
    fn carrying_this_program() -> (Inputs, Vec<u8>) {
        let program = fs::read(std::env::current_exe().unwrap()).unwrap();
        let mut runtime = standard_runtime(Platform::WindowsX64);
        let zip = runtime.zip_with_program(&program);
        (Inputs::carrying(&icon_iso(), runtime, &zip), program)
    }

    /// Installs the icon disc into `destination` from a launcher file on disk whose runtime's
    /// executable is a copy of this program, with the system's own personaliser, the probe
    /// `probe` and a shell that keeps what it is told; asserts what the install made of the
    /// executable, the disc's icon and the launcher file, and gives what it gave.
    #[cfg(windows)]
    fn install_this_program(destination: &Path, probe: &ProbeFn) -> Installed {
        let (inputs, shipped) = carrying_this_program();
        let file = inputs.source.path().join("launcher.exe");
        fs::write(&file, &inputs.launcher).unwrap();
        let mut launcher = Sections::of_path(&file).unwrap().unwrap();
        let mut image = inputs.image();
        let plan = plan_install(
            &mut image,
            &mut launcher,
            destination,
            VERSION,
            &fixtures_trust(),
        )
        .unwrap();
        assert!(plan.is_ready(), "{:?}", plan.blockers);
        let receipt = destination.join(STATE_DIR).join(RECEIPT_FILE);
        let told = RefCell::new(Vec::new());
        let notify = |executable: &Path| {
            told.borrow_mut()
                .push((executable.to_path_buf(), receipt.is_file()));
        };
        let settings = InstallSettings {
            personalise: &personalise,
            notify_shell: &notify,
            ..standing_in(&NoFaults, probe)
        };
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        let installed = install_game_with(
            &plan,
            &mut image,
            &mut launcher,
            &mut Unrecorded,
            &job,
            &settings,
        )
        .unwrap_or_else(|failure| panic!("{failure:?}"));
        drop(launcher);

        // The installed executable is the shipped program with the disc's icon set into it, which
        // the receipt records by its digest beside the shipped one's.
        let name = Platform::WindowsX64.executable();
        let executable = destination.join(name);
        let personalised = fs::read(&executable).unwrap();
        assert!(
            personalised != shipped,
            "the executable is as it was shipped"
        );
        assert_carries_the_golden_icon(&executable, ICON_DISC_TPL);
        assert_eq!(
            installed.receipt.installed_digests,
            BTreeMap::from([(name.to_owned(), sha256_hex(&personalised))])
        );
        let icon = built(ICON_DISC_TPL);
        let recorded = installed
            .receipt
            .disc_icon
            .as_ref()
            .expect("the receipt records the disc's icon");
        assert_eq!(recorded.path, DISC_ICON);
        assert_eq!(recorded.sha256, sha256_hex(&icon));
        assert_eq!(recorded.release_executable_sha256, sha256_hex(&shipped));
        assert!(recorded.other.is_empty(), "{:?}", recorded.other);
        assert_eq!(fs::read(destination.join(DISC_ICON)).unwrap(), icon);

        // The receipt on disk is the one the job gave back.
        let version = Version::parse(VERSION).unwrap();
        let game = installed.folder.installed(&version).unwrap();
        assert_eq!(game.receipt.as_ref(), Some(&installed.receipt));

        // The launcher file is as it was, and the shell was told of the installed executable
        // once, with the installation standing.
        assert!(
            fs::read(&file).unwrap() == inputs.launcher,
            "the launcher file changed"
        );
        assert_eq!(told.into_inner(), [(executable, true)]);
        installed
    }

    #[cfg(windows)]
    #[test]
    fn a_windows_install_records_its_personalised_executable() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let installed = install_this_program(&destination, &answering);
        assert!(installed.notices.is_empty(), "{:?}", installed.notices);
    }

    #[cfg(windows)]
    #[test]
    fn a_long_root_install_sets_the_icon_and_runs_the_probe() {
        // The longest folder an install takes, so that the icon's edit and the probe's start both
        // run on paths under it.
        let base = tempfile::tempdir().unwrap();
        let destination = long_root(base.path(), MAX_INSTALL_ROOT_UTF16).unwrap();
        assert_eq!(
            root_utf16_len(&destination).unwrap(),
            MAX_INSTALL_ROOT_UTF16
        );
        let installed = install_this_program(&destination, &probe_game_version_with);
        // The copy of this program started and ended: its test harness takes no `--version`,
        // and ends with a status of its own.
        match installed.notices.as_slice() {
            [
                InstallNotice::ProbeFailed {
                    status: Some(status),
                    ..
                },
            ] => assert_ne!(*status, 0),
            other => panic!("{other:?}"),
        }
    }

    /// Where in the repository the install of the player's disc is made, and taken away once it
    /// is checked.
    const PLAYERS_INSTALL: &str = "build/launcher-disc-install";

    /// How many files the player's disc keeps in its `Gauntlet` and `carddemo` trees.
    pub(super) const PLAYERS_DISC_FILES: usize = 2_483;

    /// How many folders it keeps in them, the two at their top, `Gauntlet` and `carddemo`,
    /// included, as the image lists its entries.
    const PLAYERS_DISC_FOLDERS: usize = 766;

    /// The player's extracted disc: the folder [`PLAYERS_GAMECUBE_TREE_VARIABLE`] names, else the
    /// one in the repository's assets. Fails, naming the variable, when it is no folder.
    fn players_tree() -> PathBuf {
        let tree = players_gamecube_tree();
        assert!(
            tree.is_dir(),
            "no extracted disc at {}: set {PLAYERS_GAMECUBE_TREE_VARIABLE} to the player's \
             extracted GameCube disc",
            tree.display()
        );
        tree
    }

    /// The player's disc image, opened and judged whole as an install opens it. A refusal names
    /// only the rule the image breaks.
    pub(super) fn players_disc() -> GameCubeImage {
        GameCubeImage::open(&players_gamecube_image())
            .unwrap_or_else(|error| panic!("the image is refused: {}", error.rule()))
    }

    /// What the extracted disc `tree` holds under the folders `roots` at its top: every folder,
    /// the roots among them, and every file with its size, each by its path under the tree with
    /// `/` between its names, as the disc spells them. Anything but a folder or a file is refused,
    /// and a folder that cannot be read fails naming its path.
    fn extracted(tree: &Path, roots: &[&str]) -> (BTreeSet<String>, BTreeMap<String, u64>) {
        let mut folders = BTreeSet::new();
        let mut files = BTreeMap::new();
        let mut walking: Vec<(PathBuf, String)> = roots
            .iter()
            .map(|&root| (tree.join(root), root.to_owned()))
            .collect();
        while let Some((folder, path)) = walking.pop() {
            let listed = fs::read_dir(&folder)
                .unwrap_or_else(|error| panic!("{}: {}", folder.display(), error.kind()));
            for entry in listed {
                let entry =
                    entry.unwrap_or_else(|error| panic!("{}: {}", folder.display(), error.kind()));
                let name = entry.file_name().into_string().unwrap_or_else(|name| {
                    panic!("{path}/{}: a name the disc cannot spell", name.display())
                });
                let below = format!("{path}/{name}");
                let metadata = fs::symlink_metadata(entry.path())
                    .unwrap_or_else(|error| panic!("{below}: {}", error.kind()));
                if metadata.is_dir() {
                    walking.push((entry.path(), below));
                } else {
                    assert!(metadata.is_file(), "{below} is neither a folder nor a file");
                    files.insert(below, metadata.len());
                }
            }
            folders.insert(path);
        }
        (folders, files)
    }

    /// The folders at the top of the disc's kept trees, as the disc spells them.
    fn kept_roots(image: &GameCubeImage) -> Vec<&str> {
        image
            .entries()
            .iter()
            .map(|entry| entry.path.as_str())
            .filter(|path| !path.contains('/'))
            .collect()
    }

    /// The SHA-256 digest of the file at `path`, read a block at a time, in lower-case
    /// hexadecimal.
    fn file_sha256(path: &Path) -> String {
        let read = || -> io::Result<Sha256Digest> {
            let mut file = fs::File::open(path)?;
            let mut block = vec![0; BLOCK_LEN];
            let mut hasher = Sha256::new();
            loop {
                let filled = fill_from(&mut file, &mut block)?;
                hasher.update(&block[..filled]);
                if filled < block.len() {
                    return Ok(Sha256Digest(hasher.finalize().into()));
                }
            }
        };
        read()
            .unwrap_or_else(|error| panic!("{}: {}", path.display(), error.kind()))
            .hex()
    }

    #[test]
    #[ignore = "needs the player's disc image"]
    fn the_players_disc_matches_its_extracted_tree() {
        // The player's disc opens, of a revision the launcher installs, and its kept trees are
        // the extracted tree's, folder for folder and file for file, each file of its size. A
        // failure names paths and counts, never what a file holds.
        let image = players_disc();
        assert!(image.revision() <= 1, "revision {}", image.revision());
        let mut folders = BTreeSet::new();
        let mut files = BTreeMap::new();
        for entry in image.entries() {
            let path = entry.path.as_str().to_owned();
            match entry.kind {
                DiscEntryKind::Folder => assert!(folders.insert(path), "a folder listed twice"),
                DiscEntryKind::File { size, .. } => {
                    assert!(files.insert(path, size).is_none(), "a file listed twice");
                }
            }
        }
        let (tree_folders, tree_files) = extracted(&players_tree(), &kept_roots(&image));
        for (path, size) in &files {
            match tree_files.get(path) {
                Some(found) if found == size => {}
                Some(_) => panic!("{path}: another size in the extracted tree"),
                None => panic!("{path}: not in the extracted tree"),
            }
        }
        let unlisted: Vec<&String> = tree_files
            .keys()
            .filter(|path| !files.contains_key(*path))
            .collect();
        assert!(
            unlisted.is_empty(),
            "the extracted tree holds files the disc does not: {unlisted:?}"
        );
        let missing: Vec<&String> = folders.symmetric_difference(&tree_folders).collect();
        assert!(
            missing.is_empty(),
            "folders the disc and its extracted tree do not share: {missing:?}"
        );
        assert_eq!(files.len(), PLAYERS_DISC_FILES);
        assert_eq!(files.len() + folders.len(), image.entries().len());
        assert_eq!(
            folders.len(),
            PLAYERS_DISC_FOLDERS,
            "the disc and its extracted tree agree on {} folders, the two at the top among them",
            folders.len()
        );
    }

    #[test]
    #[ignore = "needs the player's disc image"]
    fn the_players_disc_installs() {
        // A whole install of the player's disc into a folder of the repository's build folder,
        // with the tests' launcher file and stand-ins: the disc's list of what it copied names
        // every file of the extracted tree, of its size and digest, and every folder. The folder
        // is taken away afterwards, as it is first when an earlier run left it.
        let destination = repository_root().join(PLAYERS_INSTALL);
        remove_folder(&destination);
        let removed = RemovedAfter(destination.clone());
        let mut image = players_disc();
        let tree = players_tree();
        let (tree_folders, tree_files) = extracted(&tree, &kept_roots(&image));
        let mut launcher = launcher_carrying(&standard_runtime(this_platform()));
        let plan = plan_install(
            &mut image,
            &mut launcher,
            &destination,
            VERSION,
            &DiscTrust::committed(),
        )
        .unwrap_or_else(|error| panic!("the install is refused: {}", error.rule()));
        assert!(plan.is_ready(), "{:?}", plan.blockers);
        let installed = install_with(&plan, &mut image, &mut launcher)
            .unwrap_or_else(|failure| panic!("the install failed: {}", failure.rule()));
        assert!(installed.notices.is_empty(), "{:?}", installed.notices);
        assert_eq!(installed.receipt.disc_revision, image.revision());

        let listed = destination.join(STATE_DIR).join(DISC_FILES);
        let listed: DiscFiles = serde_json::from_slice(&fs::read(listed).unwrap()).unwrap();
        assert_eq!(listed.files.len(), PLAYERS_DISC_FILES);
        let rows: BTreeMap<&str, &CopiedFile> = listed
            .files
            .iter()
            .map(|row| (row.path.as_str(), row))
            .collect();
        assert_eq!(rows.len(), listed.files.len(), "a file listed twice");
        for (path, size) in &tree_files {
            let row = rows
                .get(path.as_str())
                .unwrap_or_else(|| panic!("{path}: not listed"));
            assert_eq!(row.size, *size, "{path}");
            assert!(
                row.sha256 == file_sha256(&tree.join(path)),
                "{path}: another digest"
            );
        }
        assert_eq!(
            rows.len(),
            tree_files.len(),
            "files listed that the extracted tree lacks"
        );
        let listed_folders: BTreeSet<String> = listed.folders.iter().cloned().collect();
        assert!(
            listed_folders == tree_folders,
            "the folders listed are not the extracted tree's"
        );

        remove_folder(&destination);
        drop(removed);
        assert!(fs::symlink_metadata(&destination).is_err());
    }

    /// Takes the folder at `path` away with everything in it, when it is there, trying again
    /// while something such as a scanner holds a file just written in it, as the launcher's own
    /// removals do; fails naming the folder and the error's kind when it cannot.
    pub(super) fn remove_folder(path: &Path) {
        if fs::symlink_metadata(path).is_ok() {
            retry_locked(|| fs::remove_dir_all(path))
                .unwrap_or_else(|error| panic!("{}: {}", path.display(), error.kind()));
        }
    }

    /// A folder the test made, taken away with everything in it when this goes, so that a test
    /// that fails leaves nothing in the repository's build folder.
    pub(super) struct RemovedAfter(pub(super) PathBuf);

    impl Drop for RemovedAfter {
        fn drop(&mut self) {
            // Its error is dropped: it comes after the failure that matters, or after the
            // folder's removal was checked.
            let _ = retry_locked(|| fs::remove_dir_all(&self.0));
        }
    }

    /// The file of the player's that a folder an install test installs into may hold.
    pub(super) const USER_FILE: &str = "user.txt";

    /// What that file holds.
    pub(super) const USER_BYTES: &[u8] = b"the player's own";

    /// The names an install of the icon disc and the standard runtime puts at a folder's top on
    /// this system, in byte order: the order the publish moves them in.
    pub(super) fn roots() -> [&'static str; 11] {
        match this_platform() {
            Platform::WindowsX64 => WINDOWS_ROOTS,
            Platform::LinuxX64 => LINUX_ROOTS,
        }
    }

    /// The pass of [`FaultPoint::Publish`] once the root `name` has moved, before its move is
    /// recorded: the first pass is the journal's move to publishing.
    fn moved_pass(name: &str) -> u32 {
        let at = roots().iter().position(|&root| root == name).unwrap();
        u32::try_from(at).unwrap() + 2
    }

    /// Where an install test installs under `top`: a folder two below `top`, which the install
    /// makes with the folder above it, or, when `holds_a_file`, a folder that is there and holds
    /// a file of the player's.
    pub(super) fn destination_in(top: &Path, holds_a_file: bool) -> PathBuf {
        if !holds_a_file {
            return top.join("Games").join("game");
        }
        let destination = top.join("game");
        fs::create_dir(&destination).unwrap();
        fs::write(destination.join(USER_FILE), USER_BYTES).unwrap();
        destination
    }

    /// What a folder an install test installs into held before the install, outside the
    /// launcher's names: the destination's entries when it was there, else those of the folder
    /// under which the install makes it, so that the folders the install made are seen to go too.
    pub(super) struct AsItWas {
        /// The folder looked at.
        at: PathBuf,
        /// What it held.
        held: BTreeMap<PathBuf, EntryState>,
    }

    impl AsItWas {
        pub(super) fn of(top: &Path, destination: &Path) -> AsItWas {
            let at = if destination.exists() {
                destination
            } else {
                top
            };
            AsItWas {
                at: at.to_path_buf(),
                held: snapshot_outside(at, STATE_DIR).unwrap(),
            }
        }

        /// Asserts that the folder holds what it held, and none of the launcher's names.
        #[track_caller]
        pub(super) fn holds(&self, context: &str) {
            assert_eq!(
                snapshot_outside(&self.at, STATE_DIR).unwrap(),
                self.held,
                "{context}"
            );
            let left = launcher_names(&self.at);
            assert!(left.is_empty(), "{context}: {left:?}");
        }
    }

    /// What a record told of `destination` by the calls `calls`, in order, heard.
    pub(super) fn heard_of(
        destination: &Path,
        calls: &[&'static str],
    ) -> Vec<(&'static str, PathBuf)> {
        calls
            .iter()
            .map(|&call| (call, destination.to_path_buf()))
            .collect()
    }

    /// Plans and installs the inputs into `destination` as `settings` gives the world beyond the
    /// folder, telling a record that keeps what it hears, and gives what the install gave and
    /// what the record heard.
    fn install_heard(
        inputs: &Inputs,
        destination: &Path,
        settings: &InstallSettings<'_>,
    ) -> (
        Result<Installed, InstallFailure>,
        Vec<(&'static str, PathBuf)>,
    ) {
        let plan = inputs.plan(destination);
        let mut record = Heard::default();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        let result = inputs.install(&plan, &mut record, &job, settings);
        (result, record.calls)
    }

    /// Recovers the install in `destination` as the next start does, with the stand-ins, the shell
    /// told through `notify_shell`, telling `record`.
    fn recover_heard(
        destination: &Path,
        record: &mut Heard,
        notify_shell: &dyn Fn(&Path),
    ) -> Result<RecoveryOutcome, RecoveryError> {
        let running = Version::parse(VERSION).unwrap();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        let settings = InstallSettings {
            notify_shell,
            ..standing_in(&NoFaults, &answering)
        };
        recover_install_with(destination, &running, record, &job, &settings)
    }

    /// The tree an install of `inputs` that nothing stops leaves in a folder it makes.
    pub(super) fn uninterrupted(inputs: &Inputs) -> BTreeMap<String, Option<String>> {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        inputs.install_into(&destination).unwrap();
        tree_entries(&destination)
    }

    /// The journal of the install in `destination`, when there is one.
    pub(super) fn journal_of(destination: &Path) -> Option<Value> {
        let journal = destination
            .join(STATE_DIR)
            .join(JOURNAL_DIR)
            .join(INSTALL_JOURNAL);
        let bytes = fs::read(journal).ok()?;
        Some(serde_json::from_slice(&bytes).unwrap())
    }

    /// The staging the journal of the install in `destination` names.
    fn staging_of(destination: &Path) -> PathBuf {
        let journal = journal_of(destination).expect("the install has a journal");
        let name = journal["staging"]
            .as_str()
            .expect("a journal names its staging");
        destination.join(STATE_DIR).join(name)
    }

    #[test]
    fn a_cancel_at_the_first_advance_leaves_only_what_was_there() {
        /// A progress that asks the job to stop at its first advance, the launcher file's first
        /// block read, and keeps what the state folder held then.
        struct FirstAdvance {
            cancel: Cancel,
            state: PathBuf,
            held: Mutex<Option<Vec<String>>>,
        }

        impl Progress for FirstAdvance {
            fn phase(&self, _: PhaseId) {}

            fn advance(&self, _: u64, _: u64, _: Option<&RelPath>) {
                let mut held = self.held.lock().unwrap();
                if held.is_none() {
                    *held = Some(folder_names(&self.state).unwrap());
                    self.cancel.cancel();
                }
            }
        }

        let top = tempfile::tempdir().unwrap();
        let destination = destination_in(top.path(), true);
        let inputs = Inputs::of(&icon_iso());
        let plan = inputs.plan(&destination);
        let cancel = Cancel::default();
        let progress = FirstAdvance {
            cancel: cancel.clone(),
            state: destination.join(STATE_DIR),
            held: Mutex::new(None),
        };
        let job = Job {
            cancel: &cancel,
            progress: &progress,
        };
        let failure = inputs
            .install(
                &plan,
                &mut Unrecorded,
                &job,
                &standing_in(&NoFaults, &answering),
            )
            .unwrap_err();
        assert!(
            matches!(failure.error, InstallError::Cancelled),
            "{failure:?}"
        );
        assert_eq!(failure.changes, Changes::RolledBack);
        // The lock and the staging were there when the job was asked to stop, and only what the
        // folder held before is left.
        let held = progress.held.into_inner().unwrap().unwrap();
        assert!(held.iter().any(|name| name == LOCK_FILE), "{held:?}");
        assert!(
            held.iter()
                .any(|name| name.starts_with(INSTALL_STAGING_PREFIX)),
            "{held:?}"
        );
        assert_eq!(folder_names(&destination).unwrap(), [USER_FILE]);
        assert_eq!(fs::read(destination.join(USER_FILE)).unwrap(), USER_BYTES);
    }

    #[test]
    fn a_failure_at_the_second_move_takes_everything_back() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&icon_iso());
        // The second root moved, its move not yet recorded; the first moved and recorded.
        let second = moved_pass(roots()[1]);
        let both_moved = Cell::new(false);
        let look = || {
            let moved = roots()[..2]
                .iter()
                .all(|root| destination.join(root).exists());
            both_moved.set(moved);
            Ok(())
        };
        let on = OnPass::new(FaultPoint::Publish, second, &look);
        let fail = FailAt::new(FaultPoint::Publish, second);
        let faults = Faults(&[&on, &fail]);
        let (result, heard) =
            install_heard(&inputs, &destination, &standing_in(&faults, &answering));
        let failure = result.unwrap_err();
        assert!(both_moved.get());
        assert_eq!(failure.rule(), "io", "{failure:?}");
        assert!(failure.to_string().contains(INJECTED), "{failure}");
        assert_eq!(failure.changes, Changes::RolledBack);
        // The folder the install made went too.
        assert!(folder_names(top.path()).unwrap().is_empty());
        assert_eq!(heard, heard_of(&destination, &["pending", "forget"]));
    }

    #[test]
    fn a_damaged_runtime_file_takes_everything_back() {
        // The runtime's files held as they are, but data/config.json's bytes changed under the
        // release record that lists the old ones, in a launcher file whose sections are whole.
        let runtime = standard_runtime(this_platform());
        let mut files = runtime.files.clone();
        files.sort();
        let mut entries: Vec<RawEntry> = files
            .iter()
            .map(|(name, data)| match name.as_str() {
                DEFAULT_CONFIG => RawEntry::stored(name, b"damaged"),
                _ => RawEntry::stored(name, data),
            })
            .collect();
        entries.push(RawEntry::stored(BUILD_INFO, &runtime.build_info_bytes()));
        let zip = RawZip {
            entries,
            ..RawZip::default()
        }
        .to_bytes();
        let inputs = Inputs {
            launcher: launcher_file(&[(RUNTIME_SECTION, &zip)]),
            ..Inputs::of(&icon_iso())
        };
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let (result, heard) =
            install_heard(&inputs, &destination, &standing_in(&NoFaults, &answering));
        let failure = result.unwrap_err();
        assert!(
            matches!(
                &failure.error,
                InstallError::Runtime(PayloadError::Damaged { name, .. }) if &**name == DEFAULT_CONFIG
            ),
            "{failure:?}"
        );
        assert_eq!(failure.rule(), "damaged");
        assert_eq!(failure.changes, Changes::RolledBack);
        assert!(folder_names(top.path()).unwrap().is_empty());
        assert_eq!(heard, heard_of(&destination, &["pending", "forget"]));
    }

    #[cfg(windows)]
    #[test]
    fn an_icon_failure_takes_everything_back() {
        /// A personaliser whose resource update the system refuses.
        fn refusing(executable: &Path, _: &[u8]) -> Result<crate::icon::Personalised, IconError> {
            Err(IconError::Embed {
                path: executable.to_path_buf(),
                source: io::Error::other("the resources refuse"),
            })
        }

        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&icon_iso());
        let settings = InstallSettings {
            personalise: &refusing,
            ..standing_in(&NoFaults, &answering)
        };
        let (result, heard) = install_heard(&inputs, &destination, &settings);
        let failure = result.unwrap_err();
        assert!(
            matches!(failure.error, InstallError::Icon(IconError::Embed { .. })),
            "{failure:?}"
        );
        assert_eq!(failure.rule(), "embed");
        assert_eq!(failure.changes, Changes::RolledBack);
        assert!(folder_names(top.path()).unwrap().is_empty());
        assert_eq!(heard, heard_of(&destination, &["pending", "forget"]));
    }

    #[test]
    fn a_cancel_during_the_probe_takes_everything_back() {
        /// A game the player stops waiting for, stopped as the launcher's probe stops one.
        fn cancelled_while_running(
            _: &Path,
            cancel: &Cancel,
        ) -> Result<VersionProbe, GameStartError> {
            cancel.cancel();
            Err(GameStartError::Cancelled)
        }

        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&icon_iso());
        let (result, heard) = install_heard(
            &inputs,
            &destination,
            &standing_in(&NoFaults, &cancelled_while_running),
        );
        let failure = result.unwrap_err();
        assert!(
            matches!(failure.error, InstallError::Cancelled),
            "{failure:?}"
        );
        assert_eq!(failure.changes, Changes::RolledBack);
        assert!(folder_names(top.path()).unwrap().is_empty());
        assert_eq!(heard, heard_of(&destination, &["pending", "forget"]));
    }

    #[test]
    fn a_link_at_the_staged_executable_is_refused_unrun() {
        // The file a link would have the probe run instead of the game.
        let elsewhere = tempfile::tempdir().unwrap();
        let target = elsewhere.path().join("elsewhere");
        fs::write(&target, b"not the game").unwrap();
        if !symlink_file_where_allowed(&elsewhere.path().join("link"), &target) {
            eprintln!("skipped: this account may not make symbolic links");
            return;
        }
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&icon_iso());
        let plant = || {
            let executable = staging_of(&destination).join(this_platform().executable());
            fs::remove_file(&executable)?;
            symlink_file(&executable, &target)
        };
        // The pass once the launcher's copy is staged, the last before the probe.
        let copied = if cfg!(windows) { 4 } else { 3 };
        let on = OnPass::new(FaultPoint::Stage, copied, &plant);
        // A probe owns what it keeps, as the settings hold probes that borrow nothing.
        let probed = Arc::new(AtomicBool::new(false));
        let seen = Arc::clone(&probed);
        let probe = move |executable: &Path, cancel: &Cancel| {
            seen.store(true, Ordering::SeqCst);
            answering(executable, cancel)
        };
        let (result, heard) = install_heard(&inputs, &destination, &standing_in(&on, &probe));
        let failure = result.unwrap_err();
        assert!(
            matches!(
                &failure.error,
                InstallError::Files(FilesError::Link { path })
                    if path.ends_with(this_platform().executable())
            ),
            "{failure:?}"
        );
        assert_eq!(failure.changes, Changes::RolledBack);
        assert!(!probed.load(Ordering::SeqCst));
        assert!(folder_names(top.path()).unwrap().is_empty());
        // The link went as a link: what it led to is as it was.
        assert_eq!(fs::read(&target).unwrap(), b"not the game");
        assert_eq!(heard, heard_of(&destination, &["pending", "forget"]));
    }

    #[test]
    fn a_rollback_forgets_the_pending_destination() {
        let top = tempfile::tempdir().unwrap();
        let destination = destination_in(top.path(), true);
        let inputs = Inputs::of(&icon_iso());
        let plan = inputs.plan(&destination);
        // Asked to stop as the disc's last file is copied, which the next phase heeds.
        let cancel = Cancel::default();
        let told = Told {
            cancel_at: Some((cancel.clone(), "carddemo/icon.tpl".to_owned())),
            ..Told::default()
        };
        let job = Job {
            cancel: &cancel,
            progress: &told,
        };
        let mut record = Heard::default();
        let failure = inputs
            .install(
                &plan,
                &mut record,
                &job,
                &standing_in(&NoFaults, &answering),
            )
            .unwrap_err();
        assert!(
            matches!(failure.error, InstallError::Cancelled),
            "{failure:?}"
        );
        assert_eq!(failure.changes, Changes::RolledBack);
        let next = if cfg!(windows) {
            super::PERSONALISE
        } else {
            COPY_LAUNCHER
        };
        assert_eq!(told.phases().last(), Some(&next.0));
        assert_eq!(record.calls, heard_of(&destination, &["pending", "forget"]));
        assert_eq!(folder_names(&destination).unwrap(), [USER_FILE]);
    }

    #[test]
    fn made_ancestors_go_with_a_rollback() {
        let top = tempfile::tempdir().unwrap();
        let destination = destination_in(top.path(), false);
        let inputs = Inputs::of(&icon_iso());
        let plan = inputs.plan(&destination);
        // The journal counts the destination and the folder above it as made.
        let made = Cell::new(None);
        let look = || {
            let journal = journal_of(&destination).unwrap();
            made.set(journal["madeFolders"].as_u64());
            Ok(())
        };
        let on = OnPass::new(FaultPoint::Prepare, 3, &look);
        let cancel = Cancel::default();
        let told = Told {
            cancel_at: Some((cancel.clone(), "Gauntlet/PDATA/WAR.WAD".to_owned())),
            ..Told::default()
        };
        let job = Job {
            cancel: &cancel,
            progress: &told,
        };
        let failure = inputs
            .install(&plan, &mut Unrecorded, &job, &standing_in(&on, &answering))
            .unwrap_err();
        assert!(
            matches!(failure.error, InstallError::Cancelled),
            "{failure:?}"
        );
        assert_eq!(made.get(), Some(2));
        assert_eq!(failure.changes, Changes::RolledBack);
        assert!(folder_names(top.path()).unwrap().is_empty());
    }

    #[test]
    fn a_failure_at_every_prepare_and_stage_pass_leaves_the_folder_as_it_was() {
        let inputs = Inputs::of(&icon_iso());
        let staged = if cfg!(windows) { 5 } else { 4 };
        let points = (1..=3)
            .map(|at| (FaultPoint::Prepare, at))
            .chain((1..=staged).map(|at| (FaultPoint::Stage, at)));
        for (point, at) in points {
            for holds_a_file in [false, true] {
                let context = format!("{point:?} {at}, the folder holding a file: {holds_a_file}");
                let top = tempfile::tempdir().unwrap();
                let destination = destination_in(top.path(), holds_a_file);
                let as_it_was = AsItWas::of(top.path(), &destination);
                let fail = FailAt::new(point, at);
                let (result, heard) =
                    install_heard(&inputs, &destination, &standing_in(&fail, &answering));
                let failure = result.unwrap_err();
                assert!(
                    failure.to_string().contains(INJECTED),
                    "{context}: {failure:?}"
                );
                assert_eq!(failure.changes, Changes::RolledBack, "{context}");
                as_it_was.holds(&context);
                assert_eq!(
                    heard,
                    heard_of(&destination, &["pending", "forget"]),
                    "{context}"
                );
            }
        }
    }

    #[test]
    fn a_refused_lock_keeps_the_state_folder_for_recovery() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&icon_iso());
        // Another job takes the lock once the state folder is made, before this one can.
        let held = RefCell::new(None);
        let take = || {
            let folder = InstallFolder::at(&destination).map_err(io::Error::other)?;
            *held.borrow_mut() = Some(folder.lock().map_err(io::Error::other)?);
            Ok(())
        };
        let on = OnPass::new(FaultPoint::Prepare, 1, &take);
        let (result, heard) = install_heard(&inputs, &destination, &standing_in(&on, &answering));
        let failure = result.unwrap_err();
        assert!(
            matches!(failure.error, InstallError::Lock(LockError::Busy)),
            "{failure:?}"
        );
        // The lock file is no job's to remove without its lock: the state folder stays for the
        // next start, whose recovery gives it up, and the record keeps the folder.
        assert_eq!(failure.changes, Changes::Kept);
        assert_eq!(heard, heard_of(&destination, &["pending"]));
        drop(held.into_inner());
        assert_eq!(folder_names(&destination).unwrap(), [STATE_DIR]);
        assert_eq!(
            folder_names(&destination.join(STATE_DIR)).unwrap(),
            [LOCK_FILE]
        );

        // The next start gives the state folder up under its lock, and the record forgets the
        // folder. The folder the install made is left, empty: nothing says who made it.
        let mut record = Heard::default();
        let outcome = recover_heard(&destination, &mut record, &unheard).unwrap();
        assert_eq!(outcome, RecoveryOutcome::AbandonedRemoved);
        assert_eq!(record.calls, heard_of(&destination, &["forget"]));
        assert!(folder_names(&destination).unwrap().is_empty());
        assert_eq!(folder_names(top.path()).unwrap(), ["game"]);
    }

    #[test]
    fn a_collision_found_under_the_lock_takes_back_what_was_made() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&icon_iso());
        // A root taken once the lock is held, which the judging under the lock finds.
        let take = || fs::create_dir(destination.join(SAVES_FOLDER));
        let on = OnPass::new(FaultPoint::Prepare, 2, &take);
        let (result, heard) = install_heard(&inputs, &destination, &standing_in(&on, &answering));
        let failure = result.unwrap_err();
        assert!(
            matches!(
                &failure.error,
                InstallError::Blocked(Blocker::Collision { names }) if *names == [SAVES_FOLDER]
            ),
            "{failure:?}"
        );
        // Everything of the install's went; the folder it made holds what another made there.
        assert_eq!(failure.changes, Changes::RolledBack);
        assert_eq!(folder_names(&destination).unwrap(), [SAVES_FOLDER]);
        assert_eq!(heard, heard_of(&destination, &["pending", "forget"]));
    }

    #[test]
    fn a_panic_while_staging_or_publishing_keeps_the_staging_for_recovery() {
        let inputs = Inputs::of(&icon_iso());
        let whole = uninterrupted(&inputs);
        for (point, at, phase) in [
            (FaultPoint::Stage, 1, "staging"),
            (FaultPoint::Publish, moved_pass(roots()[0]), "publishing"),
        ] {
            let top = tempfile::tempdir().unwrap();
            let destination = top.path().join("game");
            let panic = PanicAt::new(point, at);
            let unwound = catch_unwind(AssertUnwindSafe(|| {
                install_heard(&inputs, &destination, &standing_in(&panic, &answering))
            }));
            assert!(unwound.is_err(), "{point:?} {at}");
            // The journal and the staging it names are left for the next start.
            let journal = journal_of(&destination).unwrap();
            assert_eq!(journal["phase"], phase, "{point:?} {at}");
            assert!(staging_of(&destination).is_dir(), "{point:?} {at}");
            if point == FaultPoint::Publish {
                // The first root is in place, its move not yet recorded.
                assert!(destination.join(roots()[0]).exists());
                assert_eq!(journal["published"], json!([]));
            }
            // The lock was let go as the job unwound.
            drop(InstallFolder::at(&destination).unwrap().lock().unwrap());

            // The next start takes back what was staged, and finishes what was being published.
            let mut record = Heard::default();
            let outcome = recover_heard(&destination, &mut record, &unheard).unwrap();
            if point == FaultPoint::Stage {
                assert_eq!(outcome, RecoveryOutcome::RolledBack { kept: Vec::new() });
                assert!(folder_names(top.path()).unwrap().is_empty());
                assert_eq!(record.calls, heard_of(&destination, &["forget"]));
            } else {
                assert!(
                    matches!(outcome, RecoveryOutcome::Finished { .. }),
                    "{outcome:?}"
                );
                assert_eq!(tree_entries(&destination), whole);
                assert_eq!(record.calls, heard_of(&destination, &["installed"]));
            }
        }
    }

    #[test]
    fn a_published_saves_folder_that_holds_a_file_stays() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&icon_iso());
        // The player saves into the folder once it is in place, and the move after it fails.
        let saved = moved_pass(SAVES_FOLDER);
        assert!(saved < moved_pass(roots()[roots().len() - 1]));
        let save = || fs::write(destination.join(SAVES_FOLDER).join("slot1.json"), b"{}");
        let on = OnPass::new(FaultPoint::Publish, saved, &save);
        let fail = FailAt::new(FaultPoint::Publish, saved + 1);
        let faults = Faults(&[&on, &fail]);
        let (result, heard) =
            install_heard(&inputs, &destination, &standing_in(&faults, &answering));
        let failure = result.unwrap_err();
        assert!(failure.to_string().contains(INJECTED), "{failure:?}");
        // The saves stay where the player put them; everything else of the install's went.
        assert_eq!(failure.changes, Changes::Kept);
        assert_eq!(folder_names(&destination).unwrap(), [SAVES_FOLDER]);
        assert_eq!(
            fs::read(destination.join(SAVES_FOLDER).join("slot1.json")).unwrap(),
            b"{}"
        );
        assert_eq!(heard, heard_of(&destination, &["pending"]));
    }

    #[test]
    fn a_target_that_appears_during_publish_takes_everything_back() {
        const SHADERS: &str = "shaders";
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&icon_iso());
        // A stranger's folder takes the root's name before the root moves.
        let before_it = moved_pass(SHADERS) - 1;
        let intrude = || {
            fs::create_dir(destination.join(SHADERS))?;
            fs::write(
                destination.join(SHADERS).join("theirs.txt"),
                b"a stranger's",
            )
        };
        let on = OnPass::new(FaultPoint::Publish, before_it, &intrude);
        let (result, heard) = install_heard(&inputs, &destination, &standing_in(&on, &answering));
        let failure = result.unwrap_err();
        assert!(
            matches!(
                &failure.error,
                InstallError::Files(FilesError::Exists { path }) if *path == destination.join(SHADERS)
            ),
            "{failure:?}"
        );
        assert_eq!(failure.changes, Changes::RolledBack);
        // The stranger's folder is as they left it, and nothing of the install's is left.
        assert_eq!(folder_names(&destination).unwrap(), [SHADERS]);
        assert_eq!(
            folder_names(&destination.join(SHADERS)).unwrap(),
            ["theirs.txt"]
        );
        assert_eq!(
            fs::read(destination.join(SHADERS).join("theirs.txt")).unwrap(),
            b"a stranger's"
        );
        assert_eq!(heard, heard_of(&destination, &["pending", "forget"]));
    }

    #[test]
    fn a_failure_after_the_receipt_leaves_the_installation_standing() {
        let inputs = Inputs::of(&icon_iso());
        let whole = uninterrupted(&inputs);
        let receipted = moved_pass(roots()[roots().len() - 1]) + 2;
        // The receipt in place; the journal committed; the staging gone.
        for (point, at, phase, staging_left) in [
            (FaultPoint::Publish, receipted, "publishing", true),
            (FaultPoint::Cleanup, 1, "committed", true),
            (FaultPoint::Cleanup, 2, "committed", false),
        ] {
            let context = format!("{point:?} {at}");
            let top = tempfile::tempdir().unwrap();
            let destination = top.path().join("game");
            let fail = FailAt::new(point, at);
            let told = Cell::new(0);
            let notify = |_: &Path| told.set(told.get() + 1);
            let settings = InstallSettings {
                notify_shell: &notify,
                ..standing_in(&fail, &answering)
            };
            let (result, heard) = install_heard(&inputs, &destination, &settings);
            let installed = result.unwrap();
            assert!(
                matches!(
                    &installed.notices[..],
                    [InstallNotice::CleanupLeft { detail }] if detail.contains(INJECTED)
                ),
                "{context}: {:?}",
                installed.notices
            );
            let state = destination.join(STATE_DIR);
            let written: Value =
                serde_json::from_slice(&fs::read(state.join(RECEIPT_FILE)).unwrap()).unwrap();
            assert_eq!(
                written,
                serde_json::to_value(&installed.receipt).unwrap(),
                "{context}"
            );
            assert_eq!(
                heard,
                heard_of(&destination, &["pending", "installed"]),
                "{context}"
            );
            assert_eq!(told.get(), 1, "{context}");
            for root in roots() {
                assert!(destination.join(root).exists(), "{context}: {root}");
            }
            // The journal is left for the next start to finish the cleanup from, with the staging
            // while the cleanup had not removed it.
            assert_eq!(
                journal_of(&destination).unwrap()["phase"],
                phase,
                "{context}"
            );
            let staging = folder_names(&state)
                .unwrap()
                .into_iter()
                .any(|name| name.starts_with(INSTALL_STAGING_PREFIX));
            assert_eq!(staging, staging_left, "{context}");

            // The next start finishes what is left: the receipt is written again from the
            // journal of the publish, or only the cleanup is left; the record and the shell are
            // told again.
            let mut record = Heard::default();
            let told = Cell::new(0);
            let notify = |_: &Path| told.set(told.get() + 1);
            let outcome = recover_heard(&destination, &mut record, &notify).unwrap();
            let expected = if point == FaultPoint::Publish {
                RecoveryOutcome::Finished {
                    receipt: Box::new(installed.receipt.clone()),
                }
            } else {
                RecoveryOutcome::CleanedUp
            };
            assert_eq!(outcome, expected, "{context}");
            assert_eq!(tree_entries(&destination), whole, "{context}");
            assert_eq!(
                record.calls,
                heard_of(&destination, &["installed"]),
                "{context}"
            );
            assert_eq!(told.get(), 1, "{context}");
        }
    }

    #[test]
    fn nothing_takes_back_an_install_whose_receipt_stands() {
        let inputs = Inputs::of(&icon_iso());
        let whole = uninterrupted(&inputs);
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        // Every root in place and recorded, then the receipt in place and a failure that the job
        // takes for one before it, as a write that put the receipt there and was then read as
        // having put none would be.
        let before_receipt = moved_pass(roots()[roots().len() - 1]) + 1;
        let receipt = destination.join(STATE_DIR).join(RECEIPT_FILE);
        let stand = || {
            fs::write(&receipt, b"{}\n")?;
            Err(io::Error::other(INJECTED))
        };
        let on = OnPass::new(FaultPoint::Publish, before_receipt, &stand);
        let (result, heard) = install_heard(&inputs, &destination, &standing_in(&on, &answering));
        let failure = result.unwrap_err();
        assert!(failure.to_string().contains(INJECTED), "{failure:?}");
        // Nothing is taken back: every root stays in place with the staging, the journal of the
        // publish is left for the next start, and the record keeps the folder.
        assert_eq!(failure.changes, Changes::Kept);
        assert_eq!(heard, heard_of(&destination, &["pending"]));
        for root in roots() {
            assert!(destination.join(root).exists(), "{root}");
        }
        let journal = journal_of(&destination).unwrap();
        assert_eq!(journal["phase"], "publishing");
        assert_eq!(journal["published"], json!(roots()));
        assert!(staging_of(&destination).is_dir());

        // The next start finishes the install from its journal.
        let mut record = Heard::default();
        let outcome = recover_heard(&destination, &mut record, &unheard).unwrap();
        assert!(
            matches!(outcome, RecoveryOutcome::Finished { .. }),
            "{outcome:?}"
        );
        assert_eq!(tree_entries(&destination), whole);
        assert_eq!(record.calls, heard_of(&destination, &["installed"]));
    }

    #[test]
    fn a_rollback_cut_short_keeps_its_journal_and_the_pending_record() {
        let inputs = Inputs::of(&icon_iso());

        // While staging: the staging goes, then the rollback stops before the journal does.
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let fail = FailAt::new(FaultPoint::Stage, 2);
        let stop = FailAt::new(FaultPoint::Rollback, 1);
        let faults = Faults(&[&fail, &stop]);
        let (result, heard) =
            install_heard(&inputs, &destination, &standing_in(&faults, &answering));
        let failure = result.unwrap_err();
        assert!(failure.to_string().contains(INJECTED), "{failure:?}");
        assert_eq!(failure.changes, Changes::Kept);
        assert_eq!(heard, heard_of(&destination, &["pending"]));
        let journal = journal_of(&destination).unwrap();
        assert_eq!(journal["phase"], "staging");
        let state = destination.join(STATE_DIR);
        assert_eq!(
            folder_names(&state).unwrap(),
            [DISC_FILES, JOURNAL_DIR, LAUNCH_SETTINGS, LOCK_FILE]
        );

        // While publishing: the second root goes back into the staging, then the rollback stops
        // with the first still in place, under a journal that says the publish is taken back.
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let fail = FailAt::new(FaultPoint::Publish, moved_pass(roots()[1]));
        let stop = FailAt::new(FaultPoint::Rollback, 1);
        let faults = Faults(&[&fail, &stop]);
        let (result, heard) =
            install_heard(&inputs, &destination, &standing_in(&faults, &answering));
        let failure = result.unwrap_err();
        assert_eq!(failure.changes, Changes::Kept, "{failure:?}");
        assert_eq!(heard, heard_of(&destination, &["pending"]));
        let journal = journal_of(&destination).unwrap();
        assert_eq!(journal["phase"], "rollingBack");
        assert_eq!(journal["roots"], json!(roots()));
        let staging = staging_of(&destination);
        assert!(destination.join(roots()[0]).exists());
        assert!(!staging.join(roots()[0]).exists());
        assert!(!destination.join(roots()[1]).exists());
        assert!(staging.join(roots()[1]).exists());
    }

    #[test]
    fn a_state_folder_holding_another_name_is_kept() {
        let top = tempfile::tempdir().unwrap();
        let destination = top.path().join("game");
        let inputs = Inputs::of(&icon_iso());
        // A name the launcher does not know joins the state folder while the install stages.
        let note = || fs::write(destination.join(STATE_DIR).join("notes.txt"), b"not ours");
        let on = OnPass::new(FaultPoint::Stage, 1, &note);
        let fail = FailAt::new(FaultPoint::Stage, 2);
        let faults = Faults(&[&on, &fail]);
        let (result, heard) =
            install_heard(&inputs, &destination, &standing_in(&faults, &answering));
        let failure = result.unwrap_err();
        // Everything the install made in it went, but the state folder stays with its lock and
        // the name, and the record keeps the folder.
        assert_eq!(failure.changes, Changes::Kept, "{failure:?}");
        assert_eq!(heard, heard_of(&destination, &["pending"]));
        assert_eq!(folder_names(&destination).unwrap(), [STATE_DIR]);
        let state = destination.join(STATE_DIR);
        assert_eq!(
            folder_names(&state).unwrap(),
            [JOURNAL_DIR, LOCK_FILE, "notes.txt"]
        );
        assert!(folder_names(&state.join(JOURNAL_DIR)).unwrap().is_empty());
    }

    /// What [`CancelAt`] has been told: how many calls, the phase last begun, and the phase in
    /// which the call it cancels at came.
    #[derive(Default)]
    struct Calls {
        count: usize,
        phase: Option<&'static str>,
        cancelled_in: Option<&'static str>,
    }

    /// A progress that asks the job to stop at its `at`-th call, phases and advances counted
    /// together.
    struct CancelAt {
        cancel: Cancel,
        at: usize,
        calls: Mutex<Calls>,
    }

    impl CancelAt {
        fn call(&self, phase: Option<&'static str>) {
            let mut calls = self.calls.lock().unwrap();
            if phase.is_some() {
                calls.phase = phase;
            }
            calls.count += 1;
            if calls.count == self.at {
                calls.cancelled_in = calls.phase;
                self.cancel.cancel();
            }
        }
    }

    impl Progress for CancelAt {
        fn phase(&self, phase: PhaseId) {
            self.call(Some(phase.0));
        }

        fn advance(&self, _: u64, _: u64, _: Option<&RelPath>) {
            self.call(None);
        }
    }

    #[test]
    fn a_cancel_at_any_step_leaves_nothing() {
        let inputs = Inputs::of(&icon_iso());
        for holds_a_file in [false, true] {
            // What an install that nothing stops leaves.
            let whole = {
                let top = tempfile::tempdir().unwrap();
                let destination = destination_in(top.path(), holds_a_file);
                inputs.install_into(&destination).unwrap();
                tree_entries(&destination)
            };
            let mut reached = BTreeSet::new();
            for at in 1.. {
                let context = format!("call {at}, the folder holding a file: {holds_a_file}");
                let top = tempfile::tempdir().unwrap();
                let destination = destination_in(top.path(), holds_a_file);
                let plan = inputs.plan(&destination);
                let untouched = snapshot(top.path()).unwrap();
                let as_it_was = AsItWas::of(top.path(), &destination);
                let cancel = Cancel::default();
                let progress = CancelAt {
                    cancel: cancel.clone(),
                    at,
                    calls: Mutex::default(),
                };
                let job = Job {
                    cancel: &cancel,
                    progress: &progress,
                };
                let mut record = Heard::default();
                let result = inputs.install(
                    &plan,
                    &mut record,
                    &job,
                    &standing_in(&NoFaults, &answering),
                );
                let calls = progress.calls.into_inner().unwrap();
                let Some(phase) = calls.cancelled_in else {
                    // The install told fewer calls than that, so nothing asked it to stop.
                    assert_eq!(calls.count, at - 1, "{context}");
                    result.unwrap();
                    break;
                };
                if phase == CHECK_DISC.0 || phase == PREPARE.0 {
                    // Before the install made anything: nothing to take back, nothing recorded.
                    let failure = result.unwrap_err();
                    assert!(
                        matches!(failure.error, InstallError::Cancelled),
                        "{context}: {failure:?}"
                    );
                    assert_eq!(failure.changes, Changes::None, "{context}");
                    assert!(record.calls.is_empty(), "{context}: {:?}", record.calls);
                    if phase == CHECK_DISC.0 {
                        // Asked before the folder was judged again, whose probe makes a file in
                        // it and removes it: nothing at all was touched.
                        assert_eq!(snapshot(top.path()).unwrap(), untouched, "{context}");
                    }
                    as_it_was.holds(&context);
                    reached.insert(PREPARE.0);
                } else if phase == PUBLISH.0 {
                    // The publish never looks at the cancel.
                    let installed = result.unwrap();
                    assert!(installed.notices.is_empty(), "{context}");
                    assert_eq!(tree_entries(&destination), whole, "{context}");
                    reached.insert(PUBLISH.0);
                } else {
                    // Once the install has made something, until the publish: all of it taken
                    // back, and the record forgets the folder.
                    let failure = result.unwrap_err();
                    assert!(
                        matches!(failure.error, InstallError::Cancelled),
                        "{context}: {failure:?}"
                    );
                    assert_eq!(failure.changes, Changes::RolledBack, "{context}");
                    as_it_was.holds(&context);
                    assert_eq!(
                        record.calls,
                        heard_of(&destination, &["pending", "forget"]),
                        "{context}"
                    );
                    reached.insert(GET_RUNTIME.0);
                }
            }
            assert_eq!(
                reached,
                BTreeSet::from([PREPARE.0, GET_RUNTIME.0, PUBLISH.0]),
                "{holds_a_file}"
            );
        }
    }

    /// Fault points that hold every entry under a folder to having none of the alpha installer's
    /// names as each is passed, and keep the points passed and every name met.
    pub(crate) struct AlphaWatch {
        top: PathBuf,
        pub(crate) passed: RefCell<Vec<FaultPoint>>,
        pub(crate) met: RefCell<BTreeSet<String>>,
    }

    impl AlphaWatch {
        pub(crate) fn of(top: &Path) -> AlphaWatch {
            AlphaWatch {
                top: top.to_path_buf(),
                passed: RefCell::new(Vec::new()),
                met: RefCell::new(BTreeSet::new()),
            }
        }
    }

    impl FaultPoints for AlphaWatch {
        fn pass(&self, point: FaultPoint) -> io::Result<()> {
            let mut passed = self.passed.borrow_mut();
            passed.push(point);
            let context = format!("pass {} of the job, at {point:?}", passed.len());
            let walked = assert_no_alpha_name(&self.top, &context);
            let names = walked
                .iter()
                .filter_map(|path| path.file_name())
                .map(|name| name.to_string_lossy().into_owned());
            self.met.borrow_mut().extend(names);
            Ok(())
        }
    }

    /// `path` with the suffix after it that a state file's next contents are written under.
    fn pending_of(path: &Path) -> PathBuf {
        let mut pending = path.as_os_str().to_owned();
        pending.push(PENDING_SUFFIX);
        PathBuf::from(pending)
    }

    #[test]
    fn no_path_made_holds_an_alpha_name() {
        let platform = this_platform();

        // Every name the launcher writes by its own rules, with its path below the folder it
        // installs into, compared as the judging compares a destination's names; and each with
        // the suffix that writing a state file in place puts after it.
        let state = Path::new(STATE_DIR);
        let mut written: Vec<PathBuf> = [STATE_DIR, SAVES_FOLDER, CONFIG_FOLDER, DEFAULT_CONFIG]
            .into_iter()
            .chain([crate::icon::DISC_ICON])
            .chain(DISC_ROOTS)
            .chain(ROOT_FILES)
            .chain(ROOT_FOLDERS)
            .map(PathBuf::from)
            .collect();
        for platform in Platform::ALL {
            written.push(PathBuf::from(installed_launcher_name(platform)));
            written.push(PathBuf::from(platform.executable()));
        }
        let platforms = Platform::ALL.map(Some);
        for platform in platforms.into_iter().chain([None]) {
            written.extend(
                install_names(platform)
                    .iter()
                    .map(|name| PathBuf::from(name.as_str())),
            );
        }
        written.extend(
            [LOCK_FILE, RECEIPT_FILE, JOURNAL_DIR, DISC_FILES]
                .into_iter()
                .chain(FIXED_NAMES.map(|(name, _)| name))
                .map(|name| state.join(name)),
        );
        written.extend(
            JOURNAL_NAMES
                .into_iter()
                .map(|name| state.join(JOURNAL_DIR).join(name)),
        );
        let pending: Vec<PathBuf> = written.iter().map(|path| pending_of(path)).collect();
        for path in written.iter().chain(&pending) {
            assert_eq!(alpha_name_in(path), None, "{}", path.display());
        }

        // A name the launcher makes of a prefix and more after it keeps the whole prefix in the
        // form Windows would make of it, since no prefix holds a colon or ends in a dot or a
        // space; so it is one of the alpha installer's only where that one begins with the
        // prefix in some letter case, and none does.
        let prefixes = RANDOM_PREFIXES
            .map(|(prefix, _)| prefix)
            .into_iter()
            .chain([INSTALL_STAGING_PREFIX, PROBE_PREFIX, RETIRED_PREFIX]);
        for prefix in prefixes {
            assert!(
                !prefix.contains(':') && !prefix.ends_with(['.', ' ']),
                "{prefix:?}"
            );
            for alpha in ALPHA_NAMES {
                let begins = alpha
                    .get(..prefix.len())
                    .is_some_and(|head| head.eq_ignore_ascii_case(prefix));
                assert!(!begins, "{prefix:?} begins {alpha:?}");
            }
        }

        // The walk below finds an alpha installer's name at any depth, in any letter case.
        let walked = tempfile::tempdir().unwrap();
        let deeper = Path::new("a").join("b");
        fs::create_dir_all(walked.path().join(&deeper)).unwrap();
        fs::create_dir(walked.path().join("a").join(".GDL-UPDATE")).unwrap();
        fs::write(walked.path().join(deeper.join("Installation.Json")), b"").unwrap();
        fs::write(walked.path().join(deeper.join("kept")), b"").unwrap();
        let found: BTreeMap<PathBuf, Option<&str>> =
            alpha_names_below(walked.path()).into_iter().collect();
        assert_eq!(
            found,
            BTreeMap::from([
                (PathBuf::from("a"), None),
                (Path::new("a").join(".GDL-UPDATE"), Some(".gdl-update")),
                (deeper.clone(), None),
                (deeper.join("Installation.Json"), Some("installation.json")),
                (deeper.join("kept"), None),
            ])
        );

        // Every entry an install makes, as it passes each point and once it stands, in a folder
        // it makes and in one that holds a file of the player's; and the walks met the launcher's
        // own names, its staging's among them.
        let inputs = Inputs::of(&icon_iso());
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        for holds_a_file in [false, true] {
            let context = format!("the folder holding a file: {holds_a_file}");
            let top = tempfile::tempdir().unwrap();
            let destination = destination_in(top.path(), holds_a_file);
            let plan = inputs.plan(&destination);
            let watch = AlphaWatch::of(top.path());
            inputs
                .install(
                    &plan,
                    &mut Unrecorded,
                    &job,
                    &standing_in(&watch, &answering),
                )
                .unwrap();
            assert_no_alpha_name(top.path(), &context);
            let met = watch.met.into_inner();
            for name in [
                STATE_DIR,
                LOCK_FILE,
                JOURNAL_DIR,
                INSTALL_JOURNAL,
                DISC_FILES,
                LAUNCH_SETTINGS,
                RECEIPT_FILE,
                SAVES_FOLDER,
                CONFIG_FOLDER,
                installed_launcher_name(platform),
                platform.executable(),
            ] {
                assert!(met.contains(name), "{context}: {name}");
            }
            assert!(
                met.iter()
                    .any(|name| name.starts_with(INSTALL_STAGING_PREFIX)),
                "{context}: {met:?}"
            );
        }

        // Every entry a job that fails with four roots in place leaves as it takes itself back,
        // and once it has.
        let top = tempfile::tempdir().unwrap();
        let destination = destination_in(top.path(), false);
        let plan = inputs.plan(&destination);
        let watch = AlphaWatch::of(top.path());
        let fail = FailAt::new(FaultPoint::Publish, moved_pass(roots()[3]));
        let faults = Faults(&[&watch, &fail]);
        let failure = inputs
            .install(
                &plan,
                &mut Unrecorded,
                &job,
                &standing_in(&faults, &answering),
            )
            .unwrap_err();
        assert_eq!(failure.changes, Changes::RolledBack, "{failure:?}");
        assert!(watch.passed.borrow().contains(&FaultPoint::Rollback));
        assert_no_alpha_name(top.path(), "the job taken back");

        // A folder whose path holds one of the alpha installer's names, which making the folders
        // down to it would write, is refused before anything is made there or told of it.
        let top = tempfile::tempdir().unwrap();
        backdate(top.path()).unwrap();
        let before = snapshot(top.path()).unwrap();
        for (destination, name) in [
            (top.path().join(".gdl-update"), ".gdl-update"),
            (
                top.path().join("Installation.JSON. ").join("game"),
                "installation.json",
            ),
            (
                top.path()
                    .join("Games")
                    .join(".GDL-INSTALL.LOCK::$INDEX_ALLOCATION")
                    .join("game"),
                ".gdl-install.lock",
            ),
            (
                top.path()
                    .join("Games")
                    .join("gauntletdarklegacy-update.exe"),
                "GauntletDarkLegacy-Update.exe",
            ),
        ] {
            let context = destination.display().to_string();
            let blocker = Blocker::ReservedName { name };
            let plan = inputs.plan(&destination);
            assert_eq!(plan.blockers, slice::from_ref(&blocker), "{context}");
            let mut record = Heard::default();
            let failure = inputs
                .install(
                    &plan,
                    &mut record,
                    &job,
                    &standing_in(&NoFaults, &answering),
                )
                .unwrap_err();
            assert_eq!(failure.changes, Changes::None, "{context}");
            assert!(
                matches!(&failure.error, InstallError::Blocked(found) if *found == blocker),
                "{context}: {failure:?}"
            );
            assert!(record.calls.is_empty(), "{context}: {:?}", record.calls);
            assert_eq!(snapshot(top.path()).unwrap(), before, "{context}");
        }
    }
}
