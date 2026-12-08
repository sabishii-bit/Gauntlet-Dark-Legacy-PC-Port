//! Recovering a fresh install that a crash, a power cut or a kill stopped before it finished. The
//! next start finds the install's journal, or a state folder holding only what an install makes
//! before its first journal, and under the installation's lock finishes or takes back what is
//! there: a publish cut short is finished, every root put in place and the receipt written; a
//! staging, or a rollback cut short, is taken back as the job takes a failure back; once the
//! journal records the receipt in place, only the cleanup is left; and a state folder left before
//! the first journal is given up with its lock. Every removal counts a name already gone as
//! removed, so that a recovery a second crash cuts short is finished by the next.
//!
//! The install's journal is judged on its own: another job's journal that cannot be read is that
//! job's recovery's to refuse, and stops nothing here, while a journal of any kind that a later
//! launcher stamped still leaves the whole installation to that launcher.

use std::ffi::OsString;
use std::fs;
use std::io;
use std::path::{Path, PathBuf};

use gdl_files::{
    FilesError, Job, Journal, MAX_JSON_LEN, PAYLOAD_NAMES, PENDING_SUFFIX, PhaseId, RelPath,
    Staging, is_absent, is_staging_name, read_json_bounded,
};
use gdl_release::{Platform, Version};
use serde_json::{Map, Value};

use super::journal::{INSTALL_JOURNAL, InstallJournal, InstallPhase, JournalFile, remove_if_there};
use super::rollback::{
    Begun, Rollback, RollbackError, clean_up, commit_receipt, is_there, stranded_roots,
};
use super::settings::InstallSettings;
use super::{FolderRecord, INSTALL_STAGING_PREFIX, is_install_root};
use crate::awake::keep_awake;
use crate::compat::{
    Access, JOURNAL_NAMES, JOURNAL_SCHEMA, abandoned_install, access, install_leftover_files,
    is_install_journal_leftover, is_install_leftover, stamp_of,
};
use crate::expansions::{DREAMCAST_JOURNAL, N64_JOURNAL};
use crate::faults::FaultPoints;
use crate::folder::{
    FolderError, InstallFolder, InstallLock, JOURNAL_DIR, LockError, RECEIPT_FILE, STATE_DIR,
    names_in,
};
#[cfg(windows)]
use crate::platform;
use crate::receipt::{MAX_RECEIPT_LEN, RECEIPT_SCHEMA, Receipt};
use crate::update::UPDATE_JOURNAL;

/// The phase in which the launcher recovers a fresh install that was stopped before it finished.
pub const RECOVER_INSTALL: PhaseId = PhaseId("recoverInstall");

/// The journals of the jobs that run only in an installation: an update's and a change to either
/// expansion's. While one stands, the folder was an installation when its job began.
const INSTALLATION_JOURNALS: [&str; 3] = [UPDATE_JOURNAL, N64_JOURNAL, DREAMCAST_JOURNAL];

/// What recovering a folder did.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum RecoveryOutcome {
    /// Nothing: no fresh install was left unfinished there.
    Nothing,
    /// The install was taken back: the folder is as it was before the install began, but for
    /// what `kept` names.
    RolledBack {
        /// What stays of the install's: a `saves` or `config` folder the publish put in place
        /// that the player has put files in since, and the state folder when it holds a name not
        /// the launcher's to remove.
        kept: Vec<String>,
    },
    /// The publish was finished: every root is in place, the receipt is written, and the
    /// installation stands.
    Finished {
        /// The receipt written, the one the install would have written.
        receipt: Box<Receipt>,
    },
    /// The installation stood already, and what was left of its install, or what a job left
    /// beside it, was cleaned up.
    CleanedUp,
    /// A state folder an install left before its first journal was given up with its lock. The
    /// folder itself is left, empty when the install made it: nothing says who made it.
    AbandonedRemoved,
}

/// Why a fresh install could not be recovered, as technical detail for logs. What a player reads
/// is chosen from it elsewhere. Whatever stopped the recovery, the journal is left for the next.
#[derive(Debug, thiserror::Error)]
pub enum RecoveryError {
    /// The installation's lock was not taken, or would be refused: a link that the recovery's look
    /// finds before it changes anything, on the folder's path or in the state the lock guards, the
    /// state folder, its journal folder, a journal or the receipt, is [`LockError::Links`] before
    /// the lock is tried or under it, as the lock and an inspection refuse one there.
    /// [`LockError::Busy`], another job holding it, is a reason to wait rather than a failure.
    #[error(transparent)]
    Lock(LockError),
    /// A later launcher's receipt or journal stands in the installation.
    #[error("A later launcher's state stands in this installation; this launcher changes nothing")]
    NewerLauncher,
    /// The install's journal, or another job's, cannot be read as one.
    #[error("Unreadable install journal: {detail}")]
    JournalUnreadable {
        /// Why, with the journal's path.
        detail: Box<str>,
    },
    /// What the journal records does not match what the folder holds.
    #[error("The interrupted install cannot be finished or taken back: {detail}")]
    Inconsistent {
        /// What does not match.
        detail: Box<str>,
    },
    /// A file operation in the folder failed.
    #[error(transparent)]
    Files(FilesError),
    /// The system refused to look at `path`.
    #[error("{}: {source}", .path.display())]
    Io {
        /// What was looked at.
        path: PathBuf,
        /// What the system answered.
        #[source]
        source: io::Error,
    },
}

impl RecoveryError {
    /// The failure's stable machine name, in camelCase, for reports and logs: the lock's rule,
    /// `newerLauncher`, `journalUnreadable`, `inconsistent`, the file operation's rule or `io`.
    pub fn rule(&self) -> &'static str {
        match self {
            RecoveryError::Lock(error) => error.rule(),
            RecoveryError::NewerLauncher => "newerLauncher",
            RecoveryError::JournalUnreadable { .. } => "journalUnreadable",
            RecoveryError::Inconsistent { .. } => "inconsistent",
            RecoveryError::Files(error) => error.rule(),
            RecoveryError::Io { .. } => "io",
        }
    }

    /// The refusal of a journal whose record `detail` tells why it cannot be read.
    fn unreadable(detail: impl std::fmt::Display) -> RecoveryError {
        RecoveryError::JournalUnreadable {
            detail: detail.to_string().into(),
        }
    }

    /// The refusal of what the folder holds against its journal, as `detail` tells it.
    fn inconsistent(detail: impl std::fmt::Display) -> RecoveryError {
        RecoveryError::Inconsistent {
            detail: detail.to_string().into(),
        }
    }
}

/// Recovers the fresh install that was stopped in the folder at `root`, for the launcher of
/// version `running`, telling `record` of the folder as [`install_game`](super::install_game)
/// tells it, in the phase [`RECOVER_INSTALL`], which `job`'s progress is told. The recovery is
/// never cancelled, and the system is kept out of idle sleep while it runs. Before anything on the
/// path is looked at, the system is set to fail a call that meets a critical error, as on a drive
/// that holds no medium, rather than show a dialog: a recorded folder may lie on a card or a disk
/// taken out since.
///
/// Nothing is done, and the lock is not taken, when the folder holds no state folder, or holds
/// nothing of a fresh install's to finish or remove. A link on the folder's path, at its state
/// folder or at its journal folder refuses the recovery before the lock is tried, as
/// [`LockError::Links`]. Otherwise, under the installation's lock, of which another job's hold is
/// [`RecoveryError::Lock`]: a link at a journal or at the receipt refuses the recovery as one, a
/// receipt or a journal a later launcher stamped refuses it, as does an install journal that
/// cannot be read; another job's journal that cannot be read is that job's recovery's to judge,
/// and is left as it is; then
///
/// - without the install's journal, the install's stagings and its pending files go, and the list
///   of the disc's files and the launch settings when neither a receipt nor the journal of an
///   update or of a change to an expansion stands beside them; a state folder that then holds
///   only what an install makes before its first journal is given up with its lock, and the
///   record forgets the folder;
/// - a journal of a staging install, or of a rollback, takes the install back as the job takes
///   a failure back, but never beside a receipt that stands;
/// - a journal of a publish puts every root left in the staging in place and writes the receipt
///   the journal carries, then cleans up; a root whose target something else took meanwhile
///   takes the install back instead, unless the receipt stands, which nothing takes back; beside
///   a receipt that stands, a root the journal records in place that has gone since is left for a
///   repair, as in an installation whose install ended;
/// - a journal of a committed install cleans up.
///
/// Once the installation stands, the record is told of it and the shell of its executable. What
/// the journal records and the folder holds must agree; when they do not, nothing more is done
/// and [`RecoveryError::Inconsistent`] says why.
///
/// This recovers the install alone. [`recover`](fn@crate::recover) recovers every job a folder
/// was left with, this one among them, and holds while the game runs from the installation.
pub fn recover_install(
    root: &Path,
    running: &Version,
    record: &mut dyn FolderRecord,
    job: &Job<'_>,
) -> Result<RecoveryOutcome, RecoveryError> {
    recover_install_with(root, running, record, job, &InstallSettings::shipped())
}

/// Recovers a fresh install as [`recover_install`] does, asking the world beyond the folder
/// through `settings`.
pub(crate) fn recover_install_with(
    root: &Path,
    running: &Version,
    record: &mut dyn FolderRecord,
    job: &Job<'_>,
    settings: &InstallSettings<'_>,
) -> Result<RecoveryOutcome, RecoveryError> {
    #[cfg(windows)]
    platform::fail_critical_errors();
    let _awake = keep_awake();
    job.progress.phase(RECOVER_INSTALL);
    let folder = match InstallFolder::at(root) {
        Ok(folder) => folder,
        // No folder, or a file, holds no state folder.
        Err(FolderError::Absent { .. } | FolderError::NotDirectory { .. }) => {
            return Ok(RecoveryOutcome::Nothing);
        }
        Err(FolderError::Links { path }) => return Err(linked(path)),
        Err(FolderError::Io { path, source }) => return Err(RecoveryError::Io { path, source }),
    };
    let state = folder.state_dir();
    // Looked at first without the lock, so that a folder with nothing to recover is left as it is,
    // its lock file included, and a job that holds the lock does not keep it waiting.
    if !Found::at(&state)?.is_some_and(|found| found.calls_for_work()) {
        return Ok(RecoveryOutcome::Nothing);
    }
    let lock = match folder.lock() {
        Ok(lock) => lock,
        // Given up since it was looked at.
        Err(LockError::NoStateFolder { .. }) => return Ok(RecoveryOutcome::Nothing),
        Err(error) => return Err(RecoveryError::Lock(error)),
    };
    // Looked at again under the lock, which no job can change from now on.
    let Some(found) = Found::at(&state)?.filter(Found::calls_for_work) else {
        return Ok(RecoveryOutcome::Nothing);
    };
    let journal = judge_stamps(&folder, &found, running)?
        .install
        .transpose()?;
    let (outcome, _lock) = recover_install_held(
        &folder,
        lock,
        &found,
        journal,
        record,
        settings.faults,
        settings.notify_shell,
    )?;
    Ok(outcome)
}

/// Recovers the fresh install of the installation's folder `folder`, whose state `found` lists,
/// under its `lock`, from its `journal`, or from what it left without one, once the stamps are
/// judged: as [`recover_install`] does past its lock, passing `faults` and telling `notify_shell`
/// of an installation that stands. Gives what was done, and the lock while it is still held: a
/// rollback, and a state folder given up, let it go with the state folder.
pub(crate) fn recover_install_held(
    folder: &InstallFolder,
    lock: InstallLock,
    found: &Found,
    journal: Option<InstallJournal>,
    record: &mut dyn FolderRecord,
    faults: &dyn FaultPoints,
    notify_shell: &dyn Fn(&Path),
) -> Result<(RecoveryOutcome, Option<InstallLock>), RecoveryError> {
    let state = folder.state_dir();
    let recovery = Recovery {
        folder,
        state: &state,
        faults,
        notify_shell,
    };
    match journal {
        None => recovery.without_journal(lock, found, record),
        Some(journal) => recovery.with_journal(lock, found, journal, record),
    }
}

/// What a state folder holds, listed without opening any entry.
pub(crate) struct Found {
    /// The names directly in it.
    pub(crate) names: Vec<OsString>,
    /// The names in its journal folder; `None` when it has none.
    pub(crate) journals: Option<Vec<OsString>>,
}

impl Found {
    /// Lists the state folder `state` and its journal folder; `None` when no state folder is
    /// there. A link at either is refused, and a journal folder that is no folder is a journal
    /// this launcher cannot read.
    pub(crate) fn at(state: &Path) -> Result<Option<Found>, RecoveryError> {
        let Some(names) = listing(state)? else {
            return Ok(None);
        };
        let journals = if names.iter().any(|name| name == JOURNAL_DIR) {
            let folder = state.join(JOURNAL_DIR);
            match listing(&folder)? {
                Some(journals) => Some(journals),
                None if is_there(&folder).map_err(RecoveryError::Files)? => {
                    let not_folder = io::Error::from(io::ErrorKind::NotADirectory);
                    return Err(RecoveryError::unreadable(format_args!(
                        "{}: {not_folder}",
                        folder.display()
                    )));
                }
                None => None,
            }
        } else {
            None
        };
        Ok(Some(Found { names, journals }))
    }

    /// Whether the state folder holds the install's journal.
    fn has_install_journal(&self) -> bool {
        self.journals
            .iter()
            .flatten()
            .any(|name| name == INSTALL_JOURNAL)
    }

    /// Whether the state folder holds a name of the receipt's.
    fn has_receipt(&self) -> bool {
        self.names.iter().any(|name| name == RECEIPT_FILE)
    }

    /// Whether the state files an install writes before its receipt, the list of the disc's files
    /// and the launch settings, are the installation's: while a name of the receipt's stands
    /// beside them, or the journal of a job that runs only in an installation, an update's or a
    /// change to an expansion's, which says the folder was an installation when that job began,
    /// whatever has become of its receipt since.
    pub(crate) fn claims_install_state(&self) -> bool {
        self.has_receipt()
            || self
                .journals
                .iter()
                .flatten()
                .any(|name| INSTALLATION_JOURNALS.iter().any(|&journal| name == journal))
    }

    /// Whether a recovery of the install has anything to finish or remove: the install's journal,
    /// anything an install leaves that no job goes on with, the list of the disc's files and the
    /// launch settings among it while nothing [claims them](Found::claims_install_state) for the
    /// installation, or a state folder an install left before its first journal.
    pub(crate) fn calls_for_work(&self) -> bool {
        let claimed = self.claims_install_state();
        let left = self.names.iter().any(|name| {
            name.to_str()
                .is_some_and(|name| is_install_leftover(name, claimed))
        });
        let left_in_journal = self
            .journals
            .iter()
            .flatten()
            .any(|name| name.to_str().is_some_and(is_install_journal_leftover));
        self.has_install_journal()
            || left
            || left_in_journal
            || abandoned_install(&self.names, self.journals.as_deref())
    }
}

/// The refusal of a link at `path`, which the recovery's look found on the installation's folder's
/// path or in the state the lock guards, before anything was changed: refused as taking the lock
/// refuses a link on the folder's path or at the state folder, and as an inspection refuses one at
/// any of them, so that the same link reports the same wherever it is met.
fn linked(path: PathBuf) -> RecoveryError {
    RecoveryError::Lock(LockError::Links { path })
}

/// The names the folder of the launcher's state at `path` holds; `None` when nothing, or no
/// folder, is there. A link there is refused.
fn listing(path: &Path) -> Result<Option<Vec<OsString>>, RecoveryError> {
    match fs::symlink_metadata(path) {
        Ok(metadata) if metadata.file_type().is_symlink() => {
            return Err(linked(path.to_path_buf()));
        }
        Ok(metadata) if !metadata.is_dir() => return Ok(None),
        Ok(_) => {}
        Err(error) if is_absent(&error) => return Ok(None),
        Err(source) => {
            return Err(RecoveryError::Io {
                path: path.to_path_buf(),
                source,
            });
        }
    }
    match names_in(path) {
        Ok(names) => Ok(Some(names)),
        Err(error) if is_absent(&error) => Ok(None),
        Err(source) => Err(RecoveryError::Io {
            path: path.to_path_buf(),
            source,
        }),
    }
}

/// What the stamps of an installation's state let its recovery do, each job's journal judged on
/// its own: the install's journal as read, and each other journal of this launcher's kinds whose
/// stamp lets it change it, as read, for that job's own recovery to judge.
pub(crate) struct Stamps {
    /// The install's journal: `None` when there is none; otherwise the journal, or why it cannot
    /// be read.
    pub(crate) install: Option<Result<InstallJournal, RecoveryError>>,
    /// Each other journal of this launcher's kinds, by name, in the order its folder lists them,
    /// as read.
    pub(crate) others: Vec<(&'static str, ReadJournal)>,
}

/// A journal as read: its top-level object, or why it cannot be read as a journal, its path in
/// the detail.
pub(crate) type ReadJournal = Result<Map<String, Value>, Box<str>>;

/// Judges the stamps of the journals in the state folder of the installation's folder `folder`
/// that `found` lists, and of its receipt, for the launcher of version `running`, and reads each
/// journal of this launcher's kinds. A link at a journal, or a journal the system will not let be
/// read, refuses the recovery first; then a journal of a kind this launcher does not know, or one
/// a later launcher stamped, and a link at the receipt or a receipt a later launcher stamped. A
/// journal that otherwise cannot be read refuses nothing here: it is given as such, for its own
/// job's recovery to refuse. An install journal that does not hold what an install's does, or
/// names what an install never makes, cannot be read either.
pub(crate) fn judge_stamps(
    folder: &InstallFolder,
    found: &Found,
    running: &Version,
) -> Result<Stamps, RecoveryError> {
    let state = folder.state_dir();
    let root = folder.root();
    let folder = state.join(JOURNAL_DIR);
    let mut refusal = None;
    let mut later = false;
    let mut stamps = Stamps {
        install: None,
        others: Vec::new(),
    };
    let journals = found.journals.iter().flatten();
    for name in
        journals.filter(|name| !name.as_encoded_bytes().ends_with(PENDING_SUFFIX.as_bytes()))
    {
        let Some(name) = JOURNAL_NAMES.into_iter().find(|known| name == *known) else {
            later = true;
            continue;
        };
        let path = folder.join(name);
        let read = match read_json_bounded::<Map<String, Value>>(&path, MAX_JSON_LEN) {
            Ok(object) => match stamp_of(&object) {
                Ok(stamp) if access(&stamp, JOURNAL_SCHEMA, running) == Access::ReadOnly => {
                    later = true;
                    continue;
                }
                Ok(_) => Ok(object),
                Err(error) => Err(format!("{}: {error}", path.display()).into()),
            },
            Err(error) => match unread(error, &path) {
                Unread::Gone => continue,
                Unread::Unreadable(detail) => Err(detail),
                Unread::Refused(refused) => {
                    refusal.get_or_insert(refused);
                    continue;
                }
            },
        };
        if name == INSTALL_JOURNAL {
            let journal = read
                .map_err(RecoveryError::unreadable)
                .and_then(|object| install_journal(&path, root, object));
            stamps.install = Some(journal);
        } else {
            stamps.others.push((name, read));
        }
    }
    if let Some(refused) = refusal {
        return Err(refused);
    }
    if later || later_receipt(&state, running)? {
        return Err(RecoveryError::NewerLauncher);
    }
    Ok(stamps)
}

/// Whether the receipt in the state folder `state` carries a stamp that leaves the installation
/// closed to the launcher of version `running`. A link at the receipt, or on its path, is refused
/// as one. A receipt that cannot be read otherwise, or carries no stamp, closes nothing: the
/// recovery never reads it for anything else.
fn later_receipt(state: &Path, running: &Version) -> Result<bool, RecoveryError> {
    let receipt = state.join(RECEIPT_FILE);
    let object = match read_json_bounded::<Map<String, Value>>(&receipt, MAX_RECEIPT_LEN) {
        Ok(object) => object,
        Err(FilesError::Link { path }) => return Err(linked(path)),
        Err(_) => return Ok(false),
    };
    Ok(stamp_of(&object)
        .is_ok_and(|stamp| access(&stamp, RECEIPT_SCHEMA, running) == Access::ReadOnly))
}

/// What a journal that could not be read is to the recovery.
enum Unread {
    /// It is gone since its folder was listed, as a job that ends removes its journal.
    Gone,
    /// It is no journal this launcher can read, for the reason given.
    Unreadable(Box<str>),
    /// It refuses the recovery: a link, or the system's refusal to read it.
    Refused(RecoveryError),
}

/// What a journal at `path` that could not be read for `error` is to the recovery. A link at the
/// journal, or on its path, is refused as one; something there that is no regular file and what
/// holds no stamped JSON object are journals this launcher cannot read, and a refusal to read a
/// file that is there is the system's.
fn unread(error: FilesError, path: &Path) -> Unread {
    match error {
        FilesError::Link { path } => Unread::Refused(linked(path)),
        error @ (FilesError::TooLarge { .. } | FilesError::Json { .. }) => {
            Unread::Unreadable(error.to_string().into())
        }
        error @ FilesError::Io { .. } => match fs::symlink_metadata(path) {
            Err(looked) if is_absent(&looked) => Unread::Gone,
            Ok(metadata) if !metadata.is_file() => Unread::Unreadable(error.to_string().into()),
            _ => Unread::Refused(RecoveryError::Files(error)),
        },
        error => Unread::Refused(RecoveryError::Files(error)),
    }
}

/// The install's journal at `path`, in the installation's folder `folder`, whose stamp lets this
/// launcher change it, read from `object`: it must hold what an install's journal holds, name a
/// staging by an install's staging name, count no more folders made than lie on `folder`'s path
/// below its top, which no install makes, and list as roots, each once, names an install puts at
/// a folder's top, with every root it records in place among them. So a journal a hand or a fault
/// changed never has a recovery move or remove anything an install never makes.
fn install_journal(
    path: &Path,
    folder: &Path,
    object: Map<String, Value>,
) -> Result<InstallJournal, RecoveryError> {
    let refused =
        |what: String| RecoveryError::unreadable(format_args!("{}: {what}", path.display()));
    let journal: InstallJournal = serde_json::from_value(Value::Object(object))
        .map_err(|error| refused(error.to_string()))?;
    if !is_staging_name(INSTALL_STAGING_PREFIX, &journal.staging) {
        return Err(refused(format!(
            "its staging {:?} is no install's staging",
            journal.staging
        )));
    }
    let most_made = folder.ancestors().count().saturating_sub(1);
    if !usize::try_from(journal.made_folders).is_ok_and(|made| made <= most_made) {
        return Err(refused(format!(
            "it counts {} folders made, more than lie on the folder's path",
            journal.made_folders
        )));
    }
    for (at, root) in journal.roots.iter().enumerate() {
        let single = RelPath::parse(root, &PAYLOAD_NAMES).is_ok_and(|name| name.depth() == 1);
        if !single || !is_install_root(root) || journal.roots[..at].contains(root) {
            return Err(refused(format!(
                "its root {root:?} is no root an install puts in place"
            )));
        }
    }
    if let Some(root) = journal
        .published
        .iter()
        .find(|root| !journal.roots.contains(root))
    {
        return Err(refused(format!(
            "it records {root:?} in place, which is none of its roots"
        )));
    }
    Ok(journal)
}

/// What a recovery did, and the installation's lock while it still holds it.
type Done = (RecoveryOutcome, Option<InstallLock>);

/// A recovery under way in an installation's folder, its lock held.
struct Recovery<'r> {
    /// The installation's folder.
    folder: &'r InstallFolder,
    /// Its state folder.
    state: &'r Path,
    /// Where the recovery passes its fault points.
    faults: &'r dyn FaultPoints,
    /// How the shell is told of an installation's executable once the installation stands.
    notify_shell: &'r dyn Fn(&Path),
}

impl<'r> Recovery<'r> {
    /// Recovers a state folder that holds no install journal: removes the install's stagings and
    /// pending files, and the list of the disc's files and the launch settings unless something
    /// [claims them](Found::claims_install_state) for the installation, then gives the state
    /// folder up under `lock` when it holds only what an install makes before its first journal,
    /// the record told to forget the folder.
    fn without_journal(
        &self,
        lock: InstallLock,
        found: &Found,
        record: &mut dyn FolderRecord,
    ) -> Result<Done, RecoveryError> {
        let state = self.state;
        let mut went = remove_stagings(state, &found.names, None)?;
        for file in install_leftover_files(state, found.claims_install_state()) {
            went |= remove_if_there(&file).map_err(RecoveryError::Files)?;
        }
        let left = Found::at(state)?;
        let abandoned =
            left.is_some_and(|left| abandoned_install(&left.names, left.journals.as_deref()));
        let outcome = if went {
            RecoveryOutcome::CleanedUp
        } else {
            RecoveryOutcome::Nothing
        };
        if !abandoned {
            return Ok((outcome, Some(lock)));
        }
        // Giving the state folder up lets the lock go, whether or not the folder goes.
        if lock.give_up().map_err(RecoveryError::Files)? {
            let _ = record.forget(self.folder.root());
            return Ok((RecoveryOutcome::AbandonedRemoved, None));
        }
        Ok((outcome, None))
    }

    /// Recovers the install `journal` records, under `lock`: the stagings it does not name go
    /// first, then the phase it records decides.
    fn with_journal(
        &self,
        lock: InstallLock,
        found: &Found,
        journal: InstallJournal,
        record: &mut dyn FolderRecord,
    ) -> Result<Done, RecoveryError> {
        let state = self.state;
        let faults = self.faults;
        let journal = JournalFile::resume(&state.join(JOURNAL_DIR), journal, faults);
        remove_stagings(state, &found.names, Some(journal.staging_name()))?;
        let staging = reopen_staging(state, journal.staging_name())?;
        let receipted = is_there(&state.join(RECEIPT_FILE)).map_err(RecoveryError::Files)?;
        match journal.phase() {
            InstallPhase::Committed => {
                remove_state_pending(state)?;
                clean_up(staging, &journal, faults).map_err(RecoveryError::Files)?;
                self.tell_installed(journal.receipt(), record);
                Ok((RecoveryOutcome::CleanedUp, Some(lock)))
            }
            InstallPhase::Publishing => self.finish(lock, staging, journal, receipted, record),
            // Beside a receipt that stands, the rollback refuses before it changes anything.
            InstallPhase::Staging => self.roll_back(lock, staging, journal, record),
            InstallPhase::RollingBack => {
                if staging.is_none() {
                    let stranded = stranded_roots(self.folder.root(), journal.roots())
                        .map_err(RecoveryError::Files)?;
                    if let Some(root) = stranded.first() {
                        return Err(RecoveryError::inconsistent(format_args!(
                            "{root} is in place, and the staging to take it back into is gone"
                        )));
                    }
                }
                self.roll_back(lock, staging, journal, record)
            }
        }
    }

    /// Finishes the publish `journal` records: each root it lists that is not recorded in place
    /// yet is recorded when it moved, or put in place from `staging` and recorded; then the receipt
    /// the journal carries is written, the journal committed and the install cleaned up. A root in
    /// the staging whose target something else took meanwhile takes the install back instead,
    /// unless `receipted`, the receipt standing already, which nothing takes back. Nothing is
    /// changed when a root not recorded in place is in neither place, or one recorded in place is
    /// not there while no receipt stands, or is back in the staging, which the cleanup would
    /// remove. Beside a receipt that stands, a root recorded in place that has gone since is the
    /// installation's to repair, as it is once the journal is committed.
    fn finish(
        &self,
        lock: InstallLock,
        staging: Option<Staging>,
        mut journal: JournalFile<'r>,
        receipted: bool,
        record: &mut dyn FolderRecord,
    ) -> Result<Done, RecoveryError> {
        let root = self.folder.root();
        let in_staging = |name: &str| match &staging {
            Some(staging) => is_there(&staging.path().join(name)).map_err(RecoveryError::Files),
            None => Ok(false),
        };
        let mut moved = Vec::new();
        let mut staged = Vec::new();
        let mut taken = None;
        for name in journal.roots() {
            let in_place = is_there(&root.join(name)).map_err(RecoveryError::Files)?;
            if journal.published_roots().contains(name) {
                // The receipt is written only once every root is in place and recorded, so beside
                // one that stands the installation passed its commit point with this root.
                if !in_place && (!receipted || in_staging(name)?) {
                    return Err(RecoveryError::inconsistent(format_args!(
                        "{name} is recorded in place and is not there"
                    )));
                }
                continue;
            }
            match (in_place, in_staging(name)?) {
                (true, false) => moved.push(root_name(name)),
                (false, true) => staged.push(root_name(name)),
                (true, true) => {
                    taken.get_or_insert(name.clone());
                }
                (false, false) => {
                    return Err(RecoveryError::inconsistent(format_args!(
                        "{name} is neither in place nor in the staging"
                    )));
                }
            }
        }
        if let Some(name) = taken {
            if receipted {
                return Err(RecoveryError::inconsistent(format_args!(
                    "something else took {name}'s place beside a receipt that stands"
                )));
            }
            return self.roll_back(lock, staging, journal, record);
        }
        let Some(receipt) = journal.receipt().cloned() else {
            return Err(RecoveryError::inconsistent(
                "the journal of the publish carries no receipt",
            ));
        };
        remove_state_pending(self.state)?;
        for name in &moved {
            journal.published(name).map_err(RecoveryError::Files)?;
        }
        // A root is staged only while the staging is there.
        let published = match &staging {
            Some(staging) if !staged.is_empty() => staging.publish_new(&staged, root, &mut journal),
            _ => Ok(()),
        };
        match published {
            Ok(()) => {}
            Err(FilesError::Exists { .. }) if !receipted => {
                return self.roll_back(lock, staging, journal, record);
            }
            Err(error) => return Err(RecoveryError::Files(error)),
        }
        commit_receipt(&receipt, self.folder).map_err(RecoveryError::Files)?;
        journal.committed().map_err(RecoveryError::Files)?;
        clean_up(staging, &journal, self.faults).map_err(RecoveryError::Files)?;
        self.tell_installed(Some(&receipt), record);
        let finished = RecoveryOutcome::Finished {
            receipt: Box::new(receipt),
        };
        Ok((finished, Some(lock)))
    }

    /// Takes the install `journal` records back under `lock`, as the job takes a failure back,
    /// with the staging when it is still there, and lets the lock go with the state folder, which
    /// goes too when it holds nothing else. Beside a receipt that stands nothing is taken back,
    /// and nothing changed.
    fn roll_back(
        &self,
        lock: InstallLock,
        staging: Option<Staging>,
        journal: JournalFile<'_>,
        record: &mut dyn FolderRecord,
    ) -> Result<Done, RecoveryError> {
        let rollback = Rollback {
            folder: self.folder.root(),
            made_folders: journal.made_folders(),
            lock,
            begun: Some(Begun {
                staging,
                journal: Some(journal),
            }),
            faults: self.faults,
        };
        let taken = rollback.run(record).map_err(|error| match error {
            RollbackError::Receipted => RecoveryError::inconsistent(
                "the journal says the install is taken back, beside a receipt that stands",
            ),
            RollbackError::Files(error) => RecoveryError::Files(error),
        })?;
        let mut kept = taken.kept;
        if !taken.given_up {
            kept.push(STATE_DIR.to_owned());
        }
        Ok((RecoveryOutcome::RolledBack { kept }, None))
    }

    /// Tells the record that the installation stands, a refusal passed over, as the start that
    /// follows records a known installation again; and tells the shell of the executable of the
    /// platform `receipt` names, or this program's.
    fn tell_installed(&self, receipt: Option<&Receipt>, record: &mut dyn FolderRecord) {
        let root = self.folder.root();
        let _ = record.installed(root);
        let platform = receipt
            .and_then(|receipt| Platform::parse(&receipt.platform))
            .or_else(Platform::of_this_build);
        if let Some(platform) = platform {
            (self.notify_shell)(&root.join(platform.executable()));
        }
    }
}

/// The root `name`, which the journal's reading held to a single name of the payload's rules.
fn root_name(name: &str) -> RelPath {
    RelPath::parse(name, &PAYLOAD_NAMES).expect("a journal's roots were read as single names")
}

/// The install's staging `name` in the state folder `state`, kept; `None` when nothing is there,
/// as a rollback or a cleanup a crash cut short leaves it.
fn reopen_staging(state: &Path, name: &str) -> Result<Option<Staging>, RecoveryError> {
    match Staging::reopen(state, INSTALL_STAGING_PREFIX, name) {
        Ok(staging) => Ok(Some(staging)),
        Err(FilesError::Io { source, .. }) if source.kind() == io::ErrorKind::NotFound => Ok(None),
        Err(error) => Err(RecoveryError::Files(error)),
    }
}

/// Removes every staging of an install's among `names`, the names in the state folder `state`,
/// but the one named `kept`, and says whether any went.
fn remove_stagings(
    state: &Path,
    names: &[OsString],
    kept: Option<&str>,
) -> Result<bool, RecoveryError> {
    let mut went = false;
    for name in names.iter().filter_map(|name| name.to_str()) {
        if !is_staging_name(INSTALL_STAGING_PREFIX, name) || kept == Some(name) {
            continue;
        }
        let removed =
            Staging::reopen(state, INSTALL_STAGING_PREFIX, name).and_then(Staging::remove);
        match removed {
            Ok(()) => went = true,
            Err(FilesError::Io { source, .. }) if is_absent(&source) => {}
            Err(error) => return Err(RecoveryError::Files(error)),
        }
    }
    Ok(went)
}

/// Removes the pending files that interrupted writes of the install's state files and of its
/// journal left in the state folder `state`, each counted removed when it is already gone, beside
/// the journal of a publish or of a committed install, whose installation the list of the disc's
/// files and the launch settings are: those stay.
fn remove_state_pending(state: &Path) -> Result<(), RecoveryError> {
    for file in install_leftover_files(state, true) {
        remove_if_there(&file).map_err(RecoveryError::Files)?;
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use std::cell::RefCell;
    use std::collections::BTreeMap;
    use std::fs;
    use std::io;
    use std::path::{Path, PathBuf};

    use gdl_extract::Expansion;
    use gdl_files::{Cancel, FilesError, Job, NoProgress, pending_path, retry_locked, sync_folder};
    use gdl_fixtures::{
        folder_names, link_folder, pretty_json, sha256_hex, snapshot, tree_entries,
    };
    use gdl_release::Version;
    use serde_json::{Map, Value, json};
    use tempfile::TempDir;

    use super::{RecoveryError, RecoveryOutcome, recover_install_with};
    use crate::compat::tests::{journal_names, state_names};
    use crate::compat::{StateName, abandoned_install, launcher_state_name};
    use crate::expansions::tests::staged_install_left;
    use crate::faults::NoFaults;
    use crate::folder::{
        InstallFolder, JOURNAL_DIR, LOCK_FILE, LockError, RECEIPT_FILE, STATE_DIR, names_in,
    };
    use crate::hold::HOLD_POLL;
    use crate::install::disc_files::DISC_FILES;
    use crate::install::journal::INSTALL_JOURNAL;
    use crate::install::settings::InstallSettings;
    use crate::install::tests::{
        AsItWas, Heard, USER_BYTES, USER_FILE, answering, destination_in, heard_of, standing_in,
    };
    use crate::probe::GameUseError;
    use crate::receipt::{InstalledLauncher, Receipt, installed_launcher_name};
    use crate::recover::{self, ExpansionRecovery, RecoverError, UpdateRecovery, recover_with};
    use crate::test_platform::this_platform;
    use crate::update::{UPDATE_JOURNAL, UpdateSettings, retired_name};

    /// The launcher's version, which the tests recover as and the hand-written state carries.
    const VERSION: &str = "1.0.0-beta";

    /// The staging every hand-written journal names.
    const STAGING: &str = "install-AbC123xy";

    /// Another staging of an install's, which no journal names.
    const OTHER_STAGING: &str = "install-XyZ987ab";

    /// The roots the hand-built install puts in place, in byte order: a folder holding a file, a
    /// file, and the two folders the game keeps the player's files in.
    const ROOTS: [&str; 4] = ["Gauntlet", "VERSION", "config", "saves"];

    /// What the hand-built install's one disc file holds.
    const WAR: &[u8] = b"war";

    /// What its `VERSION` file holds.
    const VERSION_TEXT: &[u8] = b"1.0.0-beta\n";

    /// What its list of the disc's files holds, which no recovery reads.
    const DISC_LIST: &[u8] = b"{}\n";

    /// The most bytes an error may take, so that returning one by value stays cheap.
    const MOST_ERROR_BYTES: usize = 128;

    /// The release the hand-written update journal updates the installation to.
    const NEXT: &str = "1.0.0-beta.1";

    /// The staging the hand-written update journal names.
    const UPDATE_STAGING: &str = "stage-AbC123xy";

    /// The receipt the hand-written journals of a publish carry, for this platform.
    fn receipt() -> Receipt {
        let platform = this_platform();
        Receipt {
            schema: 1,
            min_launcher: VERSION.to_owned(),
            version: VERSION.to_owned(),
            commit: "test-commit".to_owned(),
            platform: platform.as_str().to_owned(),
            disc: "GUNE5D".to_owned(),
            disc_revision: 1,
            build_info_sha256: "a".repeat(64),
            installed_digests: BTreeMap::new(),
            disc_icon: None,
            launcher: InstalledLauncher {
                name: installed_launcher_name(platform).to_owned(),
                sha256: "b".repeat(64),
                other: Map::new(),
            },
            other: Map::new(),
        }
    }

    /// The receipt's bytes as the launcher writes a state file.
    fn receipt_bytes() -> Vec<u8> {
        let mut json = serde_json::to_vec_pretty(&receipt()).unwrap();
        json.push(b'\n');
        json
    }

    /// The outcome of a rollback that kept what `kept` names.
    fn rolled_back(kept: &[&str]) -> RecoveryOutcome {
        RecoveryOutcome::RolledBack {
            kept: kept.iter().map(|&name| name.to_owned()).collect(),
        }
    }

    /// A fresh install's folder as a crash left it, built by hand: its folder, made under a folder
    /// of the test's own or holding a file of the player's, with the state folder, the lock, the
    /// journal folder, the staging holding every root and the list of the disc's files.
    struct Left {
        /// The folder of the test's own.
        top: TempDir,
        /// The installation's folder.
        root: PathBuf,
        /// Whether it held a file of the player's before the install.
        holds_a_file: bool,
        /// What was there before the install.
        as_it_was: AsItWas,
    }

    impl Left {
        /// Everything staged, no journal written yet.
        fn staged(holds_a_file: bool) -> Left {
            let top = tempfile::tempdir().unwrap();
            let root = destination_in(top.path(), holds_a_file);
            let as_it_was = AsItWas::of(top.path(), &root);
            let state = root.join(STATE_DIR);
            fs::create_dir_all(state.join(JOURNAL_DIR)).unwrap();
            fs::write(state.join(LOCK_FILE), b"").unwrap();
            let staging = state.join(STAGING);
            fs::create_dir_all(staging.join("Gauntlet").join("PDATA")).unwrap();
            fs::write(staging.join("Gauntlet").join("PDATA").join("WAR.WAD"), WAR).unwrap();
            fs::write(staging.join("VERSION"), VERSION_TEXT).unwrap();
            fs::create_dir(staging.join("config")).unwrap();
            fs::create_dir(staging.join("saves")).unwrap();
            fs::write(state.join(DISC_FILES), DISC_LIST).unwrap();
            Left {
                top,
                root,
                holds_a_file,
                as_it_was,
            }
        }

        /// The folder as an install leaves it part-way through `phase`: in staging everything
        /// staged; publishing or rolling back, the first root in place and recorded; committed,
        /// every root in place and the receipt written.
        fn in_phase(phase: &str, holds_a_file: bool) -> Left {
            let left = Left::staged(holds_a_file);
            match phase {
                "staging" => left.journal(phase, &[]),
                "publishing" | "rollingBack" => {
                    left.put_in_place(ROOTS[0]);
                    left.journal(phase, &ROOTS[..1]);
                }
                "committed" => {
                    for root in ROOTS {
                        left.put_in_place(root);
                    }
                    left.write_receipt();
                    left.journal(phase, &ROOTS);
                }
                other => panic!("{other} is no install's phase"),
            }
            left
        }

        fn state(&self) -> PathBuf {
            self.root.join(STATE_DIR)
        }

        fn staging(&self) -> PathBuf {
            self.state().join(STAGING)
        }

        fn journals(&self) -> PathBuf {
            self.state().join(JOURNAL_DIR)
        }

        /// The journal in `phase` with `published` recorded in place: before the publish no
        /// roots, from it on every root and the receipt.
        fn journal_value(&self, phase: &str, published: &[&str]) -> Value {
            let roots: &[&str] = if phase == "staging" { &[] } else { &ROOTS };
            let mut journal = json!({
                "schema": 1,
                "minLauncher": VERSION,
                "phase": phase,
                "madeFolders": if self.holds_a_file { 0 } else { 2 },
                "staging": STAGING,
                "roots": roots,
                "published": published,
            });
            if phase != "staging" {
                journal["receipt"] = serde_json::to_value(receipt()).unwrap();
            }
            journal
        }

        /// Writes the journal of [`journal_value`](Left::journal_value).
        fn journal(&self, phase: &str, published: &[&str]) {
            self.write_journal(&self.journal_value(phase, published));
        }

        fn write_journal(&self, journal: &Value) {
            fs::write(self.journals().join(INSTALL_JOURNAL), pretty_json(journal)).unwrap();
        }

        /// Moves the root `name` from the staging into place.
        fn put_in_place(&self, name: &str) {
            retry_locked(|| fs::rename(self.staging().join(name), self.root.join(name))).unwrap();
        }

        fn write_receipt(&self) {
            fs::write(self.state().join(RECEIPT_FILE), receipt_bytes()).unwrap();
        }

        fn remove_staging(&self) {
            retry_locked(|| fs::remove_dir_all(self.staging())).unwrap();
        }

        fn recover(&self) -> Recovered {
            recover_at(&self.root)
        }

        /// What the folder holds once the install stands, by [`tree_entries`]'s paths.
        fn installed_tree(&self) -> BTreeMap<String, Option<String>> {
            let file = |bytes: &[u8]| Some(sha256_hex(bytes));
            let mut entries = vec![
                ("Gauntlet", None),
                ("Gauntlet/PDATA", None),
                ("Gauntlet/PDATA/WAR.WAD", file(WAR)),
                ("VERSION", file(VERSION_TEXT)),
                ("config", None),
                ("saves", None),
                (".gdl-launcher", None),
                (".gdl-launcher/lock", file(b"")),
                (".gdl-launcher/journal", None),
                (".gdl-launcher/disc-files.json", file(DISC_LIST)),
                (".gdl-launcher/receipt.json", file(&receipt_bytes())),
            ];
            if self.holds_a_file {
                entries.push((USER_FILE, file(USER_BYTES)));
            }
            entries
                .into_iter()
                .map(|(path, digest)| (path.to_owned(), digest))
                .collect()
        }

        #[track_caller]
        fn assert_installed(&self, context: &str) {
            assert_eq!(tree_entries(&self.root), self.installed_tree(), "{context}");
        }

        /// The names the folder holds once everything of the install's but `kept` went.
        fn holding(&self, kept: &[&str]) -> Vec<String> {
            let mut names: Vec<String> = kept.iter().map(|&name| name.to_owned()).collect();
            if self.holds_a_file {
                names.push(USER_FILE.to_owned());
            }
            names.sort();
            names
        }

        /// The shell told of the installed executable, once.
        fn shell_told(&self) -> Vec<PathBuf> {
            vec![self.root.join(this_platform().executable())]
        }
    }

    /// A case of a test: what it is, and what it makes of a folder left with everything staged.
    type Case = (&'static str, fn(&Left));

    /// What a recovery gave, what the record of installations heard and what the shell was told.
    struct Recovered {
        outcome: Result<RecoveryOutcome, RecoveryError>,
        heard: Vec<(&'static str, PathBuf)>,
        shell: Vec<PathBuf>,
    }

    /// Recovers the folder at `root` as the first launcher does, with the install tests' stand-ins
    /// and a record and a shell that keep what they are told.
    fn recover_at(root: &Path) -> Recovered {
        let running = Version::parse(VERSION).unwrap();
        let mut record = Heard::default();
        let shell = RefCell::new(Vec::new());
        let notify = |path: &Path| shell.borrow_mut().push(path.to_path_buf());
        let settings = InstallSettings {
            notify_shell: &notify,
            ..standing_in(&NoFaults, &answering)
        };
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        let outcome = recover_install_with(root, &running, &mut record, &job, &settings);
        Recovered {
            outcome,
            heard: record.calls,
            shell: shell.into_inner(),
        }
    }

    /// Checks that a recovery of `left` refuses with `rule` and leaves the folder of the test's
    /// own exactly as it was, telling nobody anything.
    #[track_caller]
    fn assert_left_alone(left: &Left, rule: &str, context: &str) -> RecoveryError {
        let before = snapshot(left.top.path()).unwrap();
        let recovered = left.recover();
        let error = recovered.outcome.unwrap_err();
        assert_eq!(error.rule(), rule, "{context}: {error:?}");
        assert_eq!(snapshot(left.top.path()).unwrap(), before, "{context}");
        assert!(recovered.heard.is_empty(), "{context}");
        assert!(recovered.shell.is_empty(), "{context}");
        error
    }

    /// An installation a fresh install left standing, whose receipt was removed since from outside
    /// the launcher: every root in place, and a state folder holding its lock, its journal folder
    /// and the list of the disc's files, and nothing else.
    fn installed_without_receipt() -> Left {
        let left = Left::staged(false);
        for root in ROOTS {
            left.put_in_place(root);
        }
        left.remove_staging();
        left
    }

    /// What `left`, an installation whose receipt went, holds once its jobs are recovered, by
    /// [`tree_entries`]'s paths: what its install left standing, but the receipt.
    fn installed_but_the_receipt(left: &Left) -> BTreeMap<String, Option<String>> {
        let mut entries = left.installed_tree();
        entries.remove(&format!("{STATE_DIR}/{RECEIPT_FILE}"));
        entries
    }

    /// Lays out in the state of `left` what an update to [`NEXT`] leaves once its journal recorded
    /// it staged: its staging, holding what it staged, and the journal, which lists no installed
    /// name to move aside and found no launcher copy at the installation's top. Gives the
    /// staging's path.
    fn update_staged(left: &Left) -> PathBuf {
        let platform = this_platform();
        let staging = left.state().join(UPDATE_STAGING);
        fs::create_dir(&staging).unwrap();
        fs::write(staging.join("VERSION"), format!("{NEXT}\n")).unwrap();
        let mut next = receipt();
        next.version = NEXT.to_owned();
        let journal = json!({
            "schema": 1,
            "minLauncher": VERSION,
            "phase": "staged",
            "from": VERSION,
            "to": NEXT,
            "staging": UPDATE_STAGING,
            "backup": [],
            "publish": [],
            "madeFolders": [],
            "launcher": installed_launcher_name(platform),
            "launcherMissing": true,
            "retired": retired_name(VERSION, UPDATE_STAGING, platform).unwrap(),
            "receipt": next,
        });
        fs::write(left.journals().join(UPDATE_JOURNAL), pretty_json(&journal)).unwrap();
        staging
    }

    /// A closed-game probe that finds the game closed.
    fn closed(_: &Path) -> Result<(), GameUseError> {
        Ok(())
    }

    /// What a recovery of every job gives when it found nothing to do.
    fn nothing_recovered() -> recover::Recovered {
        recover::Recovered {
            install: RecoveryOutcome::Nothing,
            update: UpdateRecovery::Nothing,
            n64: ExpansionRecovery::Nothing,
            dreamcast: ExpansionRecovery::Nothing,
            swept: Vec::new(),
            left: Vec::new(),
        }
    }

    /// Recovers every job left in the folder at `root`, the install's, an update's and each
    /// expansion's, as the launcher's start does, with the install tests' stand-ins and a game
    /// that is closed; gives what it gave and what the record of installations heard.
    fn recover_every_job(
        root: &Path,
    ) -> (
        Result<recover::Recovered, RecoverError>,
        Vec<(&'static str, PathBuf)>,
    ) {
        let install = standing_in(&NoFaults, &answering);
        let settings = UpdateSettings {
            faults: install.faults,
            folders: install.folders,
            probe: install.probe,
            game_closed: &closed,
            #[cfg(windows)]
            personalise: install.personalise,
            notify_shell: install.notify_shell,
            write_receipt: &Receipt::write,
            sync_folder: &sync_folder,
            hold_poll: HOLD_POLL,
        };
        let running = Version::parse(VERSION).unwrap();
        let mut record = Heard::default();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        let recovered = recover_with(root, &running, &mut record, &job, &settings);
        (recovered, record.calls)
    }

    #[test]
    fn each_phase_recovers_from_a_journal_written_by_hand() {
        for holds_a_file in [false, true] {
            let context = |what: &str| format!("{what}, the folder holding a file: {holds_a_file}");

            // Staging: everything staged is taken back, the folders the install made with it.
            let left = Left::in_phase("staging", holds_a_file);
            let recovered = left.recover();
            assert_eq!(recovered.outcome.unwrap(), rolled_back(&[]));
            left.as_it_was.holds(&context("staging"));
            assert_eq!(recovered.heard, heard_of(&left.root, &["forget"]));
            assert!(recovered.shell.is_empty());

            // Publishing: a root recorded in place, one in place whose move was not recorded, and
            // two still staged. Every root is put in place and the receipt written.
            let left = Left::staged(holds_a_file);
            left.put_in_place("Gauntlet");
            left.put_in_place("VERSION");
            left.journal("publishing", &["Gauntlet"]);
            let recovered = left.recover();
            assert_eq!(
                recovered.outcome.unwrap(),
                RecoveryOutcome::Finished {
                    receipt: Box::new(receipt())
                }
            );
            left.assert_installed(&context("publishing"));
            assert_eq!(recovered.heard, heard_of(&left.root, &["installed"]));
            assert_eq!(recovered.shell, left.shell_told());

            // Publishing, something else in a staged root's place: everything of the install's is
            // taken back, and what took the place stays as it was.
            let left = Left::staged(holds_a_file);
            left.put_in_place("Gauntlet");
            left.journal("publishing", &["Gauntlet"]);
            fs::create_dir(left.root.join("config")).unwrap();
            fs::write(left.root.join("config").join("theirs.txt"), b"a stranger's").unwrap();
            let recovered = left.recover();
            assert_eq!(recovered.outcome.unwrap(), rolled_back(&[]));
            assert_eq!(folder_names(&left.root).unwrap(), left.holding(&["config"]));
            assert_eq!(
                fs::read(left.root.join("config").join("theirs.txt")).unwrap(),
                b"a stranger's"
            );
            assert_eq!(recovered.heard, heard_of(&left.root, &["forget"]));

            // Publishing, a root in neither place: nothing is done, and the journal stays.
            let left = Left::staged(holds_a_file);
            left.put_in_place("Gauntlet");
            left.journal("publishing", &["Gauntlet"]);
            fs::remove_file(left.staging().join("VERSION")).unwrap();
            let error = assert_left_alone(&left, "inconsistent", &context("a root nowhere"));
            assert!(error.to_string().contains("VERSION"), "{error}");

            // Publishing, a root recorded in place that is not there, still in the staging:
            // nothing is done, so no receipt stands for an installation without it.
            let left = Left::staged(holds_a_file);
            left.put_in_place("Gauntlet");
            left.journal("publishing", &["Gauntlet", "VERSION"]);
            let error = assert_left_alone(&left, "inconsistent", &context("a recorded root gone"));
            assert!(
                error
                    .to_string()
                    .contains("VERSION is recorded in place and is not there"),
                "{error}"
            );

            // Publishing, a journal that carries no receipt to write: nothing is moved.
            let left = Left::staged(holds_a_file);
            let mut journal = left.journal_value("publishing", &[]);
            journal.as_object_mut().unwrap().remove("receipt");
            left.write_journal(&journal);
            let error = assert_left_alone(&left, "inconsistent", &context("no receipt"));
            assert!(error.to_string().contains("carries no receipt"), "{error}");

            // Rolling back: what the publish put in place goes back, then everything goes.
            let left = Left::staged(holds_a_file);
            left.put_in_place("Gauntlet");
            left.put_in_place("VERSION");
            left.journal("rollingBack", &["Gauntlet"]);
            let recovered = left.recover();
            assert_eq!(recovered.outcome.unwrap(), rolled_back(&[]));
            left.as_it_was.holds(&context("rolling back"));
            assert_eq!(recovered.heard, heard_of(&left.root, &["forget"]));

            // Rolling back, a published saves folder the player has saved into since: it stays,
            // and the record keeps the folder.
            let left = Left::staged(holds_a_file);
            for root in ROOTS {
                left.put_in_place(root);
            }
            fs::write(left.root.join("saves").join("slot1.json"), b"{}").unwrap();
            left.journal("rollingBack", &ROOTS);
            let recovered = left.recover();
            assert_eq!(recovered.outcome.unwrap(), rolled_back(&["saves"]));
            assert_eq!(folder_names(&left.root).unwrap(), left.holding(&["saves"]));
            assert_eq!(
                fs::read(left.root.join("saves").join("slot1.json")).unwrap(),
                b"{}"
            );
            assert!(recovered.heard.is_empty(), "{:?}", recovered.heard);

            // Committed: only the cleanup is left.
            let left = Left::in_phase("committed", holds_a_file);
            let recovered = left.recover();
            assert_eq!(recovered.outcome.unwrap(), RecoveryOutcome::CleanedUp);
            left.assert_installed(&context("committed"));
            assert_eq!(recovered.heard, heard_of(&left.root, &["installed"]));
            assert_eq!(recovered.shell, left.shell_told());
        }
    }

    #[test]
    fn each_phase_recovers_with_its_staging_gone() {
        for holds_a_file in [false, true] {
            let context = |what: &str| format!("{what}, the folder holding a file: {holds_a_file}");

            // Staging, the staging removed by a rollback a crash cut short.
            let left = Left::in_phase("staging", holds_a_file);
            left.remove_staging();
            assert_eq!(left.recover().outcome.unwrap(), rolled_back(&[]));
            left.as_it_was.holds(&context("staging"));

            // Publishing, every root in place.
            let left = Left::staged(holds_a_file);
            for root in ROOTS {
                left.put_in_place(root);
            }
            left.journal("publishing", &ROOTS[..2]);
            left.remove_staging();
            let recovered = left.recover();
            assert!(
                matches!(recovered.outcome, Ok(RecoveryOutcome::Finished { .. })),
                "{:?}",
                recovered.outcome
            );
            left.assert_installed(&context("publishing"));

            // Publishing, a root neither in place nor in the staging, which is gone.
            let left = Left::staged(holds_a_file);
            for root in &ROOTS[..3] {
                left.put_in_place(root);
            }
            left.journal("publishing", &ROOTS[..3]);
            left.remove_staging();
            let error = assert_left_alone(&left, "inconsistent", &context("a root nowhere"));
            assert!(error.to_string().contains("saves"), "{error}");

            // Rolling back, nothing left in place.
            let left = Left::staged(holds_a_file);
            left.journal("rollingBack", &["Gauntlet"]);
            left.remove_staging();
            assert_eq!(left.recover().outcome.unwrap(), rolled_back(&[]));
            left.as_it_was.holds(&context("rolling back"));

            // Rolling back, a root in place that nothing can take back into a staging.
            let left = Left::staged(holds_a_file);
            left.put_in_place("Gauntlet");
            left.journal("rollingBack", &["Gauntlet"]);
            left.remove_staging();
            let error = assert_left_alone(&left, "inconsistent", &context("a root stranded"));
            assert!(error.to_string().contains("Gauntlet"), "{error}");

            // Rolling back, the saves the player put in place: they stay, and so does the folder.
            let left = Left::staged(holds_a_file);
            left.put_in_place("saves");
            fs::write(left.root.join("saves").join("slot1.json"), b"{}").unwrap();
            left.journal("rollingBack", &["saves"]);
            left.remove_staging();
            assert_eq!(left.recover().outcome.unwrap(), rolled_back(&["saves"]));
            assert_eq!(folder_names(&left.root).unwrap(), left.holding(&["saves"]));

            // Committed.
            let left = Left::in_phase("committed", holds_a_file);
            left.remove_staging();
            assert_eq!(left.recover().outcome.unwrap(), RecoveryOutcome::CleanedUp);
            left.assert_installed(&context("committed"));
        }
    }

    #[test]
    fn one_recovery_leaves_no_pending_file() {
        for phase in ["staging", "publishing", "rollingBack", "committed"] {
            for at in 0..3 {
                let left = Left::in_phase(phase, false);
                let planted = match at {
                    0 => left.journals().join("install.json.pending"),
                    1 => left.state().join("disc-files.json.pending"),
                    _ => left.state().join("receipt.json.pending"),
                };
                fs::write(&planted, b"{").unwrap();
                let context = format!("{phase}, {}", planted.display());
                let outcome = left.recover().outcome.unwrap();
                if phase == "staging" || phase == "rollingBack" {
                    assert_eq!(outcome, rolled_back(&[]), "{context}");
                    assert!(!left.state().exists(), "{context}");
                    left.as_it_was.holds(&context);
                } else {
                    // The installed tree holds no pending file.
                    left.assert_installed(&context);
                }
            }
        }
    }

    #[test]
    fn an_unjournaled_staging_and_its_lock_go_in_one_recovery() {
        for holds_a_file in [false, true] {
            // Stopped between the staging and its journal: the journal folder holds nothing yet.
            let left = Left::staged(holds_a_file);
            fs::remove_file(left.state().join(DISC_FILES)).unwrap();
            assert_eq!(
                folder_names(&left.state()).unwrap(),
                [STAGING, JOURNAL_DIR, LOCK_FILE]
            );
            let recovered = left.recover();
            assert_eq!(
                recovered.outcome.unwrap(),
                RecoveryOutcome::AbandonedRemoved
            );
            assert!(!left.state().exists());
            // Nothing says who made the folder, so it stays.
            assert_eq!(folder_names(&left.root).unwrap(), left.holding(&[]));
            assert_eq!(recovered.heard, heard_of(&left.root, &["forget"]));
        }
    }

    #[test]
    fn an_abandoned_state_folder_is_removed() {
        for names in [&[][..], &[LOCK_FILE], &[LOCK_FILE, JOURNAL_DIR]] {
            let top = tempfile::tempdir().unwrap();
            let root = top.path().join("game");
            let state = root.join(STATE_DIR);
            fs::create_dir_all(&state).unwrap();
            for &name in names {
                if name == JOURNAL_DIR {
                    fs::create_dir(state.join(name)).unwrap();
                } else {
                    fs::write(state.join(name), b"").unwrap();
                }
            }
            let recovered = recover_at(&root);
            assert_eq!(
                recovered.outcome.unwrap(),
                RecoveryOutcome::AbandonedRemoved,
                "{names:?}"
            );
            assert!(folder_names(&root).unwrap().is_empty(), "{names:?}");
            assert_eq!(recovered.heard, heard_of(&root, &["forget"]), "{names:?}");
        }
    }

    #[test]
    fn whatever_an_install_leaves_before_its_journal_goes_with_the_state_folder() {
        // Each name the launcher's rules make, beside the lock, in the state folder or in its
        // journal folder: one recovery gives the state folder up exactly when it holds only what
        // an install leaves before its first journal, and a name an install does not leave stays.
        let in_state = state_names()
            .into_iter()
            .filter(|name| name != LOCK_FILE)
            .map(|name| (name, false));
        let in_journals = journal_names().into_iter().map(|name| (name, true));
        for (name, in_journal) in in_state.chain(in_journals) {
            let top = tempfile::tempdir().unwrap();
            let root = top.path().join("game");
            let state = root.join(STATE_DIR);
            let journals = state.join(JOURNAL_DIR);
            fs::create_dir_all(&state).unwrap();
            fs::write(state.join(LOCK_FILE), b"").unwrap();
            let path = if in_journal {
                fs::create_dir(&journals).unwrap();
                journals.join(&name)
            } else {
                state.join(&name)
            };
            // A folder where the launcher makes one, and a file anywhere else.
            let kind = (!in_journal).then(|| launcher_state_name(&name)).flatten();
            if matches!(
                kind,
                Some(
                    StateName::Journal
                        | StateName::Staging
                        | StateName::Download
                        | StateName::UpdateBackup
                        | StateName::Retired
                        | StateName::Bin
                        | StateName::Logs
                )
            ) {
                fs::create_dir(&path).unwrap();
            } else {
                fs::write(&path, b"").unwrap();
            }
            let names = names_in(&state).unwrap();
            let journal_names = journals.is_dir().then(|| names_in(&journals).unwrap());
            let abandoned = abandoned_install(&names, journal_names.as_deref());

            let recovered = recover_at(&root);
            if abandoned {
                assert_eq!(
                    recovered.outcome.unwrap(),
                    RecoveryOutcome::AbandonedRemoved,
                    "{name}"
                );
                assert!(folder_names(&root).unwrap().is_empty(), "{name}");
                assert_eq!(recovered.heard, heard_of(&root, &["forget"]), "{name}");
            } else {
                assert!(
                    fs::symlink_metadata(&path).is_ok(),
                    "{name}: {:?}",
                    recovered.outcome
                );
                assert!(recovered.heard.is_empty(), "{name}");
            }
        }
    }

    #[test]
    fn a_committed_recovery_records_and_tells_the_shell() {
        let left = Left::in_phase("committed", true);
        let recovered = left.recover();
        assert_eq!(recovered.outcome.unwrap(), RecoveryOutcome::CleanedUp);
        assert_eq!(recovered.heard, heard_of(&left.root, &["installed"]));
        assert_eq!(recovered.shell, left.shell_told());
        // A journal that carries no receipt has the shell told of this program's executable.
        let left = Left::in_phase("committed", true);
        let mut journal = left.journal_value("committed", &ROOTS);
        journal.as_object_mut().unwrap().remove("receipt");
        left.write_journal(&journal);
        let recovered = left.recover();
        assert_eq!(recovered.outcome.unwrap(), RecoveryOutcome::CleanedUp);
        assert_eq!(recovered.shell, left.shell_told());
    }

    #[cfg(windows)]
    #[test]
    fn the_system_is_kept_awake_while_recovering() {
        use std::sync::Mutex;

        use gdl_files::{PhaseId, Progress, RelPath};
        use windows_sys::Win32::System::Power::{ES_CONTINUOUS, ES_SYSTEM_REQUIRED};

        use super::RECOVER_INSTALL;
        use crate::platform;

        /// A progress that reads the thread's requests as the recovery's phase begins.
        #[derive(Default)]
        struct Awake {
            state: Mutex<Option<u32>>,
        }

        impl Progress for Awake {
            fn phase(&self, phase: PhaseId) {
                if phase == RECOVER_INSTALL {
                    *self.state.lock().unwrap() = Some(platform::execution_state());
                }
            }

            fn advance(&self, _: u64, _: u64, _: Option<&RelPath>) {}
        }

        let left = Left::in_phase("staging", false);
        let before = platform::execution_state();
        let awake = Awake::default();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &awake,
        };
        let running = Version::parse(VERSION).unwrap();
        let outcome = recover_install_with(
            &left.root,
            &running,
            &mut Heard::default(),
            &job,
            &standing_in(&NoFaults, &answering),
        )
        .unwrap();
        assert_eq!(outcome, rolled_back(&[]));
        assert_eq!(
            *awake.state.lock().unwrap(),
            Some(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)
        );
        assert_eq!(platform::execution_state(), before);
    }

    /// The variable that makes a run of this test program recover a folder from the system's
    /// default error mode, in `a_recovery_fails_critical_errors_rather_than_showing_them`. Unset,
    /// as in a run of the tests, that part does nothing.
    #[cfg(windows)]
    const ERROR_MODE_CHILD: &str = "GDL_RECOVERY_ERROR_MODE_CHILD";

    /// The test that a child run of this program, started in the default error mode, runs alone.
    #[cfg(windows)]
    const RECOVERING_TEST: &str = "install::recover::tests::recovering_from_the_default_error_mode";

    /// The recovery is made in a child started in the system's default error mode, which shows
    /// critical errors, as a launcher started from Explorer is.
    #[cfg(windows)]
    #[test]
    fn a_recovery_fails_critical_errors_rather_than_showing_them() {
        crate::default_error_mode::run_in_default_error_mode(RECOVERING_TEST, ERROR_MODE_CHILD);
    }

    /// The child's part of `a_recovery_fails_critical_errors_rather_than_showing_them`.
    #[cfg(windows)]
    #[test]
    fn recovering_from_the_default_error_mode() {
        use std::sync::Mutex;

        use gdl_files::{PhaseId, Progress, RelPath};
        use windows_sys::Win32::System::Diagnostics::Debug::SEM_FAILCRITICALERRORS;

        use super::RECOVER_INSTALL;
        use crate::default_error_mode::{ERROR_MODE_CHECKED, started_in_default_error_mode};
        use crate::platform::error_mode;

        /// A progress that reads the process's error mode as the recovery's phase begins, before
        /// the recovery looks at the folder.
        #[derive(Default)]
        struct Mode {
            at_phase: Mutex<Option<u32>>,
        }

        impl Progress for Mode {
            fn phase(&self, phase: PhaseId) {
                if phase == RECOVER_INSTALL {
                    *self.at_phase.lock().unwrap() = Some(error_mode());
                }
            }

            fn advance(&self, _: u64, _: u64, _: Option<&RelPath>) {}
        }

        let Some(started) = started_in_default_error_mode(ERROR_MODE_CHILD) else {
            return;
        };
        let left = Left::in_phase("staging", false);
        let mode = Mode::default();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &mode,
        };
        let running = Version::parse(VERSION).unwrap();
        let outcome = recover_install_with(
            &left.root,
            &running,
            &mut Heard::default(),
            &job,
            &standing_in(&NoFaults, &answering),
        )
        .unwrap();
        assert_eq!(outcome, rolled_back(&[]));
        // Critical errors fail calls from before the recovery's first look on, and the rest of the
        // mode is as it was.
        let failing = started | SEM_FAILCRITICALERRORS;
        assert_eq!(*mode.at_phase.lock().unwrap(), Some(failing));
        assert_eq!(error_mode(), failing);
        // Removed before the exit, which runs no destructor.
        left.top.close().unwrap();
        std::process::exit(ERROR_MODE_CHECKED);
    }

    #[test]
    fn a_busy_lock_is_a_hold() {
        let left = Left::in_phase("staging", false);
        let before = snapshot(left.top.path()).unwrap();
        let held = InstallFolder::at(&left.root).unwrap().lock().unwrap();
        let recovered = left.recover();
        drop(held);
        let error = recovered.outcome.unwrap_err();
        assert!(
            matches!(error, RecoveryError::Lock(LockError::Busy)),
            "{error:?}"
        );
        assert_eq!(error.rule(), "busy");
        assert!(recovered.heard.is_empty());
        assert_eq!(snapshot(left.top.path()).unwrap(), before);
        // Once the other job lets go, the recovery goes on.
        assert_eq!(left.recover().outcome.unwrap(), rolled_back(&[]));
    }

    #[test]
    fn a_later_launchers_journal_is_left() {
        let cases: [Case; 5] = [
            ("an install journal for a later launcher", |left| {
                let mut journal = left.journal_value("staging", &[]);
                journal["minLauncher"] = json!("9.0.0");
                left.write_journal(&journal);
            }),
            ("an install journal of a later schema", |left| {
                let mut journal = left.journal_value("staging", &[]);
                journal["schema"] = json!(2);
                left.write_journal(&journal);
            }),
            ("another job's journal of a later schema", |left| {
                let journal = json!({"schema": 2, "minLauncher": VERSION});
                fs::write(left.journals().join("update.json"), pretty_json(&journal)).unwrap();
            }),
            ("a journal of a kind this launcher does not know", |left| {
                let journal = json!({"schema": 1, "minLauncher": VERSION});
                fs::write(left.journals().join("future.json"), pretty_json(&journal)).unwrap();
            }),
            ("a receipt for a later launcher", |left| {
                let receipt = json!({"schema": 1, "minLauncher": "9.0.0"});
                fs::write(left.state().join(RECEIPT_FILE), pretty_json(&receipt)).unwrap();
                fs::write(left.state().join("receipt.json.pending"), b"{").unwrap();
            }),
        ];
        for (what, made) in cases {
            // Beside each, a staging no journal names, which this launcher would otherwise
            // remove.
            let left = Left::staged(false);
            made(&left);
            assert_left_alone(&left, "newerLauncher", what);
        }
    }

    #[test]
    fn an_unreadable_journal_is_left() {
        let cases: [Case; 11] = [
            ("a journal that is not JSON", |left| {
                fs::write(left.journals().join(INSTALL_JOURNAL), b"not JSON\n").unwrap();
            }),
            ("a folder in the journal's place", |left| {
                fs::create_dir(left.journals().join(INSTALL_JOURNAL)).unwrap();
            }),
            ("a journal of no phase", |left| {
                let journal = json!({"schema": 1, "minLauncher": VERSION});
                left.write_journal(&journal);
            }),
            ("a journal naming no staging of an install's", |left| {
                let mut journal = left.journal_value("staging", &[]);
                journal["staging"] = json!("elsewhere");
                left.write_journal(&journal);
            }),
            ("a root that leaves the folder", |left| {
                let mut journal = left.journal_value("publishing", &[]);
                journal["roots"] = json!(["../elsewhere"]);
                left.write_journal(&journal);
            }),
            ("the state folder as a root", |left| {
                let mut journal = left.journal_value("publishing", &[]);
                journal["roots"] = json!([".GDL-LAUNCHER"]);
                left.write_journal(&journal);
            }),
            ("a root below the folder's top", |left| {
                let mut journal = left.journal_value("publishing", &[]);
                journal["roots"] = json!(["Gauntlet/PDATA"]);
                left.write_journal(&journal);
            }),
            ("a root no install puts in place", |left| {
                let mut journal = left.journal_value("publishing", &[]);
                journal["roots"] = json!(["Gauntlet", "notes.txt"]);
                left.write_journal(&journal);
            }),
            ("more folders made than lie on the folder's path", |left| {
                let mut journal = left.journal_value("staging", &[]);
                journal["madeFolders"] = json!(1000);
                left.write_journal(&journal);
            }),
            ("a root named twice", |left| {
                let mut journal = left.journal_value("publishing", &[]);
                journal["roots"] = json!(["Gauntlet", "Gauntlet"]);
                left.write_journal(&journal);
            }),
            (
                "a root recorded in place that is none of its roots",
                |left| {
                    let mut journal = left.journal_value("publishing", &[]);
                    journal["published"] = json!(["data"]);
                    left.write_journal(&journal);
                },
            ),
        ];
        for (what, made) in cases {
            let left = Left::staged(false);
            made(&left);
            assert_left_alone(&left, "journalUnreadable", what);
        }
        // Another job's journal that cannot be read is that job's recovery's to refuse: the
        // install is taken back beside it, and it stays as it was, keeping the state folder.
        for unreadable in [
            &b"not JSON\n"[..],
            b"{\"schema\": 1, \"minLauncher\": \"1.0.0-beta\"}",
        ] {
            let left = Left::in_phase("staging", false);
            let other = left.journals().join("update.json");
            fs::write(&other, unreadable).unwrap();
            assert_eq!(left.recover().outcome.unwrap(), rolled_back(&[STATE_DIR]));
            assert_eq!(fs::read(&other).unwrap(), unreadable);
            assert_eq!(folder_names(&left.journals()).unwrap(), ["update.json"]);
            assert!(!left.staging().exists());
        }
        // A journal taking back the player's own file as though the publish had put it in place:
        // the file stays where it is.
        let left = Left::staged(true);
        let mut journal = left.journal_value("rollingBack", &[]);
        journal["roots"] = json!([USER_FILE]);
        left.write_journal(&journal);
        assert_left_alone(&left, "journalUnreadable", "the player's file as a root");
        assert_eq!(fs::read(left.root.join(USER_FILE)).unwrap(), USER_BYTES);
        // A file in the journal folder's place.
        let left = Left::staged(false);
        retry_locked(|| fs::remove_dir(left.journals())).unwrap();
        fs::write(left.journals(), b"").unwrap();
        assert_left_alone(&left, "journalUnreadable", "a file of journals");
    }

    #[test]
    fn stale_stagings_and_pending_files_go_and_unknown_names_stay() {
        // Beside an installation that stands: every staging and pending file of the install's
        // goes, and nothing else.
        let left = Left::staged(false);
        for root in ROOTS {
            left.put_in_place(root);
        }
        left.write_receipt();
        let state = left.state();
        fs::create_dir(state.join(OTHER_STAGING)).unwrap();
        fs::write(state.join(OTHER_STAGING).join("left.bin"), b"left").unwrap();
        for pending in ["receipt.json.pending", "disc-files.json.pending"] {
            fs::write(state.join(pending), b"{").unwrap();
        }
        fs::write(left.journals().join("install.json.pending"), b"{").unwrap();
        fs::write(state.join("notes.txt"), b"not ours").unwrap();
        fs::create_dir(state.join("update-backup")).unwrap();
        fs::write(state.join("update-backup").join("kept.bin"), b"kept").unwrap();
        let recovered = left.recover();
        assert_eq!(recovered.outcome.unwrap(), RecoveryOutcome::CleanedUp);
        assert_eq!(
            folder_names(&state).unwrap(),
            [
                DISC_FILES,
                JOURNAL_DIR,
                LOCK_FILE,
                "notes.txt",
                RECEIPT_FILE,
                "update-backup"
            ]
        );
        assert!(folder_names(&left.journals()).unwrap().is_empty());
        assert_eq!(fs::read(state.join("notes.txt")).unwrap(), b"not ours");
        assert_eq!(
            fs::read(state.join("update-backup").join("kept.bin")).unwrap(),
            b"kept"
        );
        assert!(recovered.heard.is_empty(), "{:?}", recovered.heard);

        // Beside a journal: the stagings it does not name go too, and a name not the
        // launcher's keeps the state folder, which the rollback says it kept.
        let left = Left::in_phase("staging", false);
        let state = left.state();
        fs::create_dir(state.join(OTHER_STAGING)).unwrap();
        fs::write(state.join("notes.txt"), b"not ours").unwrap();
        let recovered = left.recover();
        assert_eq!(recovered.outcome.unwrap(), rolled_back(&[STATE_DIR]));
        assert_eq!(
            folder_names(&state).unwrap(),
            [JOURNAL_DIR, LOCK_FILE, "notes.txt"]
        );
        assert!(recovered.heard.is_empty(), "{:?}", recovered.heard);

        // With no receipt and no journal: the staging and the list of the disc's files go, and
        // the name not the launcher's keeps the state folder with its lock.
        let left = Left::staged(false);
        let state = left.state();
        fs::write(state.join("notes.txt"), b"not ours").unwrap();
        let recovered = left.recover();
        assert_eq!(recovered.outcome.unwrap(), RecoveryOutcome::CleanedUp);
        assert_eq!(
            folder_names(&state).unwrap(),
            [JOURNAL_DIR, LOCK_FILE, "notes.txt"]
        );
        assert!(recovered.heard.is_empty(), "{:?}", recovered.heard);
    }

    #[test]
    fn a_disc_list_beside_an_update_journal_is_kept_without_the_receipt() {
        // The receipt removed from outside while an update stood staged: the update's journal says
        // the folder was an installation, so the install's part finds the list of the disc's files
        // the installation's and removes nothing, and the update is taken back beside it.
        let left = installed_without_receipt();
        let staging = update_staged(&left);
        let before = snapshot(left.top.path()).unwrap();
        let alone = left.recover();
        assert_eq!(alone.outcome.unwrap(), RecoveryOutcome::Nothing);
        assert!(alone.heard.is_empty(), "{:?}", alone.heard);
        assert_eq!(snapshot(left.top.path()).unwrap(), before);

        let (recovered, heard) = recover_every_job(&left.root);
        assert_eq!(
            recovered.unwrap(),
            recover::Recovered {
                update: UpdateRecovery::RolledBack {
                    kept: Vec::new(),
                    launcher_restored: false
                },
                ..nothing_recovered()
            }
        );
        assert!(heard.is_empty(), "{heard:?}");
        assert!(!staging.exists());
        assert_eq!(tree_entries(&left.root), installed_but_the_receipt(&left));
        assert_eq!(fs::read(left.state().join(DISC_FILES)).unwrap(), DISC_LIST);
    }

    #[test]
    fn a_disc_list_beside_an_expansion_journal_is_kept_without_the_receipt() {
        // The receipt removed from outside while an install of either expansion stood staged: its
        // journal claims the list of the disc's files for the installation as an update's does,
        // and the change is taken back beside it.
        for expansion in Expansion::ALL {
            let context = expansion.as_str();
            let left = installed_without_receipt();
            let staging = staged_install_left(&left.root, expansion);
            let before = snapshot(left.top.path()).unwrap();
            let alone = left.recover();
            assert_eq!(
                alone.outcome.unwrap(),
                RecoveryOutcome::Nothing,
                "{context}"
            );
            assert_eq!(snapshot(left.top.path()).unwrap(), before, "{context}");

            let (recovered, heard) = recover_every_job(&left.root);
            let rolled_back = ExpansionRecovery::RolledBack { kept: Vec::new() };
            let expected = match expansion {
                Expansion::N64 => recover::Recovered {
                    n64: rolled_back,
                    ..nothing_recovered()
                },
                Expansion::Dreamcast => recover::Recovered {
                    dreamcast: rolled_back,
                    ..nothing_recovered()
                },
            };
            assert_eq!(recovered.unwrap(), expected, "{context}");
            assert!(heard.is_empty(), "{context}: {heard:?}");
            assert!(!staging.exists(), "{context}");
            assert_eq!(
                tree_entries(&left.root),
                installed_but_the_receipt(&left),
                "{context}"
            );
        }
    }

    #[test]
    fn an_abandoned_install_still_loses_its_disc_list() {
        // No receipt and no journal beside the list of the disc's files: nothing says the folder
        // is an installation, so the list goes as an install's leftover, as it always has, and the
        // state folder with it when it then holds only what an install makes before its journal;
        // first for an install stopped before its first journal.
        let left = Left::staged(false);
        let recovered = left.recover();
        assert_eq!(
            recovered.outcome.unwrap(),
            RecoveryOutcome::AbandonedRemoved
        );
        assert!(!left.state().exists());
        assert_eq!(folder_names(&left.root).unwrap(), left.holding(&[]));
        assert_eq!(recovered.heard, heard_of(&left.root, &["forget"]));

        // An installation whose receipt went from outside, with no job left in it.
        let left = installed_without_receipt();
        let recovered = left.recover();
        assert_eq!(
            recovered.outcome.unwrap(),
            RecoveryOutcome::AbandonedRemoved
        );
        assert!(!left.state().exists());
        assert_eq!(folder_names(&left.root).unwrap(), left.holding(&ROOTS));
        assert_eq!(recovered.heard, heard_of(&left.root, &["forget"]));

        // The same beside an update journal's pending file alone, which is no journal: the list
        // goes, and the name the install's part does not remove keeps the state folder.
        let left = installed_without_receipt();
        let pending = pending_path(&left.journals().join(UPDATE_JOURNAL));
        fs::write(&pending, b"{").unwrap();
        let recovered = left.recover();
        assert_eq!(recovered.outcome.unwrap(), RecoveryOutcome::CleanedUp);
        assert_eq!(
            folder_names(&left.state()).unwrap(),
            [JOURNAL_DIR, LOCK_FILE]
        );
        assert_eq!(fs::read(&pending).unwrap(), b"{");
        assert!(recovered.heard.is_empty(), "{:?}", recovered.heard);
    }

    #[test]
    fn nothing_is_taken_back_once_the_receipt_stands() {
        for phase in ["staging", "rollingBack"] {
            let left = Left::in_phase(phase, false);
            left.write_receipt();
            assert_left_alone(&left, "inconsistent", phase);
        }
        // Something else in a staged root's place, beside the receipt.
        let left = Left::in_phase("publishing", false);
        left.write_receipt();
        fs::create_dir(left.root.join("config")).unwrap();
        assert_left_alone(&left, "inconsistent", "a target taken");
        // Stopped once the receipt was written, before the journal recorded it: the receipt is
        // written again, the same bytes, and the cleanup done.
        let left = Left::staged(false);
        for root in ROOTS {
            left.put_in_place(root);
        }
        left.journal("publishing", &ROOTS);
        left.write_receipt();
        let recovered = left.recover();
        assert!(
            matches!(recovered.outcome, Ok(RecoveryOutcome::Finished { .. })),
            "{:?}",
            recovered.outcome
        );
        left.assert_installed("the receipt there");
    }

    #[test]
    fn a_publish_past_its_receipt_finishes_without_a_root_gone_since() {
        // Stopped once the receipt was written and before the journal recorded it, every root in
        // place and recorded, as a failed write of the committed journal leaves it too; the empty
        // config folder has gone since. The installation passed its commit point, so the recovery
        // finishes it, with its staging still there or gone, and leaves the root to a repair.
        for (holds_a_file, staging_gone) in [(false, false), (false, true), (true, false)] {
            let context = format!(
                "the folder holding a file: {holds_a_file}, the staging gone: {staging_gone}"
            );
            let left = Left::staged(holds_a_file);
            for root in ROOTS {
                left.put_in_place(root);
            }
            left.journal("publishing", &ROOTS);
            left.write_receipt();
            if staging_gone {
                left.remove_staging();
            }
            retry_locked(|| fs::remove_dir(left.root.join("config"))).unwrap();
            let recovered = left.recover();
            assert_eq!(
                recovered.outcome.unwrap(),
                RecoveryOutcome::Finished {
                    receipt: Box::new(receipt())
                },
                "{context}"
            );
            let mut installed = left.installed_tree();
            installed.remove("config");
            assert_eq!(tree_entries(&left.root), installed, "{context}");
            assert_eq!(recovered.heard, heard_of(&left.root, &["installed"]));
            assert_eq!(recovered.shell, left.shell_told());
        }

        // A root recorded in place that is back in the staging beside the receipt: nothing is
        // done, so the cleanup never removes it with the staging.
        let left = Left::staged(false);
        for root in ROOTS {
            left.put_in_place(root);
        }
        left.journal("publishing", &ROOTS);
        left.write_receipt();
        retry_locked(|| fs::rename(left.root.join("config"), left.staging().join("config")))
            .unwrap();
        let error = assert_left_alone(&left, "inconsistent", "a recorded root staged again");
        assert!(
            error
                .to_string()
                .contains("config is recorded in place and is not there"),
            "{error}"
        );
    }

    #[test]
    fn a_folder_with_nothing_to_recover_is_left_unlocked() {
        let top = tempfile::tempdir().unwrap();
        let missing = top.path().join("missing");
        let file = top.path().join("file.txt");
        fs::write(&file, b"not a folder").unwrap();
        let bare = top.path().join("bare");
        fs::create_dir(&bare).unwrap();
        // An installation whose state holds no lock file, nor anything of an install's to finish.
        let installed = top.path().join("installed");
        let state = installed.join(STATE_DIR);
        fs::create_dir_all(state.join(JOURNAL_DIR)).unwrap();
        fs::write(state.join(RECEIPT_FILE), receipt_bytes()).unwrap();
        fs::write(state.join(DISC_FILES), DISC_LIST).unwrap();
        let before = snapshot(top.path()).unwrap();
        for root in [&missing, &file, &bare, &installed] {
            let recovered = recover_at(root);
            assert_eq!(
                recovered.outcome.unwrap(),
                RecoveryOutcome::Nothing,
                "{}",
                root.display()
            );
            assert!(recovered.heard.is_empty());
        }
        assert_eq!(snapshot(top.path()).unwrap(), before);

        // A folder reached through a link is refused as the link, as taking its lock refuses it.
        let link = top.path().join("link");
        link_folder(&link, &installed).unwrap();
        let error = recover_at(&link).outcome.unwrap_err();
        assert!(
            matches!(&error, RecoveryError::Lock(LockError::Links { path }) if *path == link),
            "{error:?}"
        );
        assert_eq!(error.rule(), "links");
    }

    #[test]
    fn a_link_in_the_state_is_refused_as_the_lock_refuses_one() {
        // A link at the state folder or at its journal folder, to a folder of the test's own that
        // holds what was there, is refused by the first look, before the lock is tried, so that
        // another job's hold of the lock it leads to changes nothing.
        for at in [STATE_DIR, JOURNAL_DIR] {
            let left = Left::in_phase("staging", false);
            let elsewhere = left.top.path().join("elsewhere");
            fs::create_dir(&elsewhere).unwrap();
            let (link, locked) = if at == STATE_DIR {
                (left.state(), elsewhere.clone())
            } else {
                (left.journals(), left.root.clone())
            };
            let moved = elsewhere.join(at);
            retry_locked(|| fs::rename(&link, &moved)).unwrap();
            link_folder(&link, &moved).unwrap();
            let before = snapshot(left.top.path()).unwrap();
            let held = InstallFolder::at(&locked).unwrap().lock().unwrap();
            let recovered = left.recover();
            drop(held);
            let error = recovered.outcome.unwrap_err();
            assert!(
                matches!(&error, RecoveryError::Lock(LockError::Links { path }) if *path == link),
                "{at}: {error:?}"
            );
            assert_eq!(error.rule(), "links", "{at}");
            assert!(recovered.heard.is_empty(), "{at}");
            assert!(recovered.shell.is_empty(), "{at}");
            assert_eq!(snapshot(left.top.path()).unwrap(), before, "{at}");
        }

        // The install's journal, a link to a folder holding it: refused under the lock, as an
        // inspection refuses it, before anything is changed.
        let left = Left::in_phase("staging", false);
        let elsewhere = left.top.path().join("elsewhere");
        fs::create_dir(&elsewhere).unwrap();
        let journal = left.journals().join(INSTALL_JOURNAL);
        retry_locked(|| fs::rename(&journal, elsewhere.join(INSTALL_JOURNAL))).unwrap();
        link_folder(&journal, &elsewhere).unwrap();
        let error = assert_left_alone(&left, "links", "a linked journal");
        assert!(
            matches!(&error, RecoveryError::Lock(LockError::Links { path }) if *path == journal),
            "{error:?}"
        );

        // The receipt, a link to a folder holding one, beside the journal of a publish whose
        // recovery would otherwise put the staged roots in place first.
        let left = Left::in_phase("publishing", false);
        let elsewhere = left.top.path().join("elsewhere");
        fs::create_dir(&elsewhere).unwrap();
        fs::write(elsewhere.join(RECEIPT_FILE), receipt_bytes()).unwrap();
        let receipt = left.state().join(RECEIPT_FILE);
        link_folder(&receipt, &elsewhere).unwrap();
        let error = assert_left_alone(&left, "links", "a linked receipt");
        assert!(
            matches!(&error, RecoveryError::Lock(LockError::Links { path }) if *path == receipt),
            "{error:?}"
        );
    }

    #[test]
    fn recovering_twice_does_nothing_more() {
        let abandoned = || {
            let left = Left::staged(false);
            fs::remove_file(left.state().join(DISC_FILES)).unwrap();
            left
        };
        let stale = || {
            let left = Left::in_phase("committed", false);
            retry_locked(|| fs::remove_file(left.journals().join(INSTALL_JOURNAL))).unwrap();
            fs::write(left.state().join("receipt.json.pending"), b"{").unwrap();
            left
        };
        let lefts = [
            ("staging", Left::in_phase("staging", true)),
            ("publishing", Left::in_phase("publishing", false)),
            ("committed", Left::in_phase("committed", false)),
            ("abandoned", abandoned()),
            ("stale", stale()),
        ];
        for (what, left) in lefts {
            let first = left.recover().outcome.unwrap();
            assert_ne!(first, RecoveryOutcome::Nothing, "{what}");
            let before = snapshot(left.top.path()).unwrap();
            let again = left.recover();
            assert_eq!(again.outcome.unwrap(), RecoveryOutcome::Nothing, "{what}");
            assert!(again.heard.is_empty(), "{what}");
            assert!(again.shell.is_empty(), "{what}");
            assert_eq!(snapshot(left.top.path()).unwrap(), before, "{what}");
        }
    }

    #[test]
    fn recovery_errors_name_their_rules_and_stay_small() {
        let path = PathBuf::from("game");
        for (error, rule, text) in [
            (
                RecoveryError::Lock(LockError::Busy),
                "busy",
                "Another job is using this installation".to_owned(),
            ),
            (
                RecoveryError::NewerLauncher,
                "newerLauncher",
                "A later launcher's state stands in this installation; this launcher changes \
                 nothing"
                    .to_owned(),
            ),
            (
                RecoveryError::JournalUnreadable {
                    detail: "the reason".into(),
                },
                "journalUnreadable",
                "Unreadable install journal: the reason".to_owned(),
            ),
            (
                RecoveryError::Inconsistent {
                    detail: "the reason".into(),
                },
                "inconsistent",
                "The interrupted install cannot be finished or taken back: the reason".to_owned(),
            ),
            (
                RecoveryError::Files(FilesError::Link { path: path.clone() }),
                "link",
                format!(
                    "Choose a directory without links or junctions: {}",
                    path.display()
                ),
            ),
            (
                RecoveryError::Io {
                    path: path.clone(),
                    source: io::Error::other("refused"),
                },
                "io",
                format!("{}: refused", path.display()),
            ),
        ] {
            assert_eq!(error.rule(), rule, "{error:?}");
            assert_eq!(error.to_string(), text, "{error:?}");
        }
        assert!(size_of::<RecoveryError>() <= MOST_ERROR_BYTES);
    }
}
