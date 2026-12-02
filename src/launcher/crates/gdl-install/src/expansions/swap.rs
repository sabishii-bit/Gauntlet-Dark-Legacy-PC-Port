//! How a change to an expansion moves the launcher's names in the installation, one at a time,
//! each on disk before the next is made and passed as a fault point once made. An install or a
//! repair moves what it staged into the expansion's folder, never over what is there: the names it
//! puts aside into its retired folder, the expansion's folder made when none stood, the tree, and
//! last the receipt, the point from which the change stands; and it cleans up after it. A removal
//! or a discard puts names aside into its retired folder, a switch renames its tree, and a check,
//! a forget or an adoption moves a receipt into place, over the one that stands or where none does.
//!
//! Until it stands, an install, a repair, a removal or a discard is taken back from its journal,
//! from wherever it stopped: the journal moved to rolling back once it records the swap, every
//! move undone in the reverse order, each name's place telling whether its move was made, then
//! what the change made in the state folder removed, the journal last. A change whose journal
//! never recorded the swap moved nothing, and only what it made in the state folder goes. The next
//! start's recovery takes a change back the same way, through a swap of its own that never found a
//! name taken. A switch and a change of the receipt alone are settled apart.

use std::cell::RefCell;
use std::fs;
use std::io;
use std::path::{Path, PathBuf};

use gdl_extract::Expansion;
use gdl_files::{
    FilesError, Job, Staging, is_absent, no_links, read_json_bounded, rename_noreplace,
    retry_locked, sync_folder,
};
use serde_json::{Map, Value};

use super::journal::{ExpansionJournal, ExpansionPhase, JournalFile};
use super::names::{EXPANSION_RECEIPT, retired_prefix, staging_prefix};
use super::receipt::{ExpansionReceipt, MAX_EXPANSION_RECEIPT_LEN};
use super::settings::{ExpansionSettings, MoveFn};
use super::stage::Staged;
use super::{ExpansionError, ExpansionFailure};
use crate::faults::{FaultPoint, FaultPoints};
use crate::folder::STATE_DIR;
use crate::install::{Changes, remove_staging};
use crate::update::{SyncFolderFn, remove_named};

/// What Windows answers a rename or a removal of a folder that another program holds a file in,
/// or that its permissions keep from being changed, once [`gdl_files::retry_locked`] has waited:
/// access denied and a sharing violation.
#[cfg(windows)]
pub(crate) const IN_USE_ERRORS: [i32; 2] = [5, 32];

/// What taking a change to an expansion back left of it in the installation.
#[derive(Debug)]
pub(crate) struct TakenBack {
    /// The names the change made that stay where they are: the expansion's folder, which it made,
    /// when something was put in it since or something other than a folder stands in its place.
    pub(crate) kept: Vec<String>,
}

/// A change's moves of the launcher's names in an installation, under its lock, with the fault
/// points it passes.
pub(crate) struct Swap<'a> {
    /// The installation's folder, absolute.
    root: &'a Path,
    /// The expansion's folder in it.
    folder: PathBuf,
    /// The launcher's state folder in it.
    state: PathBuf,
    /// The expansion.
    expansion: Expansion,
    /// Where the moves pass their fault points.
    faults: &'a dyn FaultPoints,
    /// How each name is moved.
    rename: &'a MoveFn<'a>,
    /// How the folder above one the swap made is put on disk with the names it holds.
    sync_folder: &'a SyncFolderFn<'a>,
    /// The name the swap was to put in place that it found taken in the expansion's folder, by
    /// something put there during the change: its move was never made, so what stands there is
    /// another's, which the rollback leaves.
    taken: RefCell<Option<String>>,
}

impl<'a> Swap<'a> {
    /// The moves of a change to `expansion` in the installation at `root`, which is absolute,
    /// passing the fault points, moving each name and syncing a folder as `settings` say.
    pub(crate) fn new(
        root: &'a Path,
        expansion: Expansion,
        settings: &'a ExpansionSettings<'a>,
    ) -> Swap<'a> {
        Swap::moving(
            root,
            expansion,
            settings.faults,
            settings.rename,
            settings.recovery.sync_folder,
        )
    }

    /// The moves of a change to `expansion`'s receipt in the installation at `root`, which is
    /// absolute: the receipt moved over the one that stands, as `settings` replace one, and the
    /// fault points passed as they say.
    pub(crate) fn replacing(
        root: &'a Path,
        expansion: Expansion,
        settings: &'a ExpansionSettings<'a>,
    ) -> Swap<'a> {
        Swap::moving(
            root,
            expansion,
            settings.faults,
            settings.replace,
            settings.recovery.sync_folder,
        )
    }

    /// The moves with which the next start's recovery finishes or takes back a change to
    /// `expansion` in the installation at `root`, which is absolute: each name moved by a rename
    /// that never replaces what is there, and the fault points passed at `faults`. Such a swap
    /// never found a name taken, so a name in both places stops its rollback.
    pub(crate) fn recovering(
        root: &'a Path,
        expansion: Expansion,
        faults: &'a dyn FaultPoints,
    ) -> Swap<'a> {
        Swap::moving(root, expansion, faults, &rename_noreplace, &sync_folder)
    }

    /// The moves of a change to `expansion` in the installation at `root`, passing the fault
    /// points at `faults`, moving each name with `rename` and syncing a folder with
    /// `sync_folder`.
    fn moving(
        root: &'a Path,
        expansion: Expansion,
        faults: &'a dyn FaultPoints,
        rename: &'a MoveFn<'a>,
        sync_folder: &'a SyncFolderFn<'a>,
    ) -> Swap<'a> {
        Swap {
            root,
            folder: root.join(expansion.as_str()),
            state: root.join(STATE_DIR),
            expansion,
            faults,
            rename,
            sync_folder,
            taken: RefCell::new(None),
        }
    }

    /// Readies the swap of what `staged` holds: the job's cancel looked at for the last time, the
    /// places held to have no link on their paths as [`hold_places`](Self::hold_places) holds
    /// them, and the journal moved to swapping, then [`FaultPoint::ExpansionCommit`] passed.
    /// Nothing has moved yet.
    pub(crate) fn begin(&self, staged: &mut Staged, job: &Job<'_>) -> Result<(), ExpansionError> {
        job.cancel.check().map_err(|_| ExpansionError::Cancelled)?;
        self.hold_places()?;
        staged.journal.swapping()?;
        self.pass(FaultPoint::ExpansionCommit)
    }

    /// Holds the installation's folder, the expansion's and the state folder to have no link on
    /// their paths, as every change does before its journal names a move: an expansion's folder
    /// that does not stand yet, which an install makes, passes as no link.
    pub(crate) fn hold_places(&self) -> Result<(), ExpansionError> {
        for place in [self.root, &self.folder, &self.state] {
            no_links(place).map_err(ExpansionError::files)?;
        }
        Ok(())
    }

    /// Moves what `staged` holds into the expansion's folder up to the receipt, as its journal
    /// lists the moves, each followed by [`FaultPoint::ExpansionPublish`]: each name put aside
    /// into the retired folder, the expansion's folder made when the journal says the change
    /// makes it, which a folder found there already satisfies, and the installation's folder
    /// synced so that the expansion's folder's own name is on disk before anything is moved into
    /// it; and then the tree.
    pub(crate) fn publish(&self, staged: &Staged) -> Result<(), ExpansionError> {
        let journal = staged.journal.journal();
        if let Some(retired) = &staged.retired {
            for name in &journal.retire {
                self.checked_move(&self.folder.join(name), &retired.path().join(name))?;
                self.pass(FaultPoint::ExpansionPublish)?;
            }
        }
        if journal.made_folder {
            make_folder(&self.folder)?;
            (self.sync_folder)(self.root).map_err(ExpansionError::files)?;
            self.pass(FaultPoint::ExpansionPublish)?;
        }
        for name in journal
            .publish
            .iter()
            .filter(|name| *name != EXPANSION_RECEIPT)
        {
            self.put_in_place(staged, name)?;
            self.pass(FaultPoint::ExpansionPublish)?;
        }
        Ok(())
    }

    /// Moves the receipt `staged` holds into the expansion's folder: the commit point, from which
    /// the change stands. A move that answers a failure stands all the same when the staging no
    /// longer holds the receipt and the one in the expansion's folder reads as the journal's,
    /// as a move made and then refused its sync leaves it. The pass after it is the caller's.
    pub(crate) fn commit(&self, staged: &Staged) -> Result<(), ExpansionError> {
        match self.put_in_place(staged, EXPANSION_RECEIPT) {
            Ok(()) => Ok(()),
            Err(_) if self.receipt_landed(staged.journal.journal()) => Ok(()),
            Err(error) => Err(error),
        }
    }

    /// Moves `name` from the staging `staged` holds into the expansion's folder. A name found
    /// taken there, [`ExpansionError::Taken`], was never moved, and the swap remembers it for its
    /// rollback.
    fn put_in_place(&self, staged: &Staged, name: &str) -> Result<(), ExpansionError> {
        let moved = self.checked_move(&staged.staging.path().join(name), &self.folder.join(name));
        if matches!(moved, Err(ExpansionError::Taken { .. })) {
            *self.taken.borrow_mut() = Some(name.to_owned());
        }
        moved
    }

    /// Cleans up after a change that stands, as `staged` left it: its retired folder removed with
    /// what it holds, then its staging, then its journal with the journal's pending file, each
    /// followed by [`FaultPoint::ExpansionCleanup`]. The first failure stops it, what is left kept
    /// with the journal for the next start.
    pub(crate) fn clean_up(&self, staged: Staged) -> Result<(), ExpansionError> {
        let Staged {
            staging,
            retired,
            journal,
            ..
        } = staged;
        if let Some(retired) = retired {
            let name = retired.name().to_owned();
            // Kept: removed below by its name, as the journal names it.
            drop(retired);
            remove_named(&self.state, retired_prefix(self.expansion), &name)
                .map_err(ExpansionError::files)?;
            self.pass(FaultPoint::ExpansionCleanup)?;
        }
        remove_staging(staging).map_err(ExpansionError::files)?;
        self.pass(FaultPoint::ExpansionCleanup)?;
        journal.remove().map_err(ExpansionError::files)?;
        self.pass(FaultPoint::ExpansionCleanup)
    }

    /// The change's failure for `error`, once its journal was written and before its receipt
    /// stood: what it made is taken back from the journal `staged` holds, and the installation is
    /// as it was, [`Changes::RolledBack`]. A rollback that stops leaves what it has not taken back,
    /// its journal among it, for the next start, and one that leaves the expansion's folder the
    /// change made leaves that: [`Changes::Kept`]. The failure reported is the change's own.
    pub(crate) fn taken_back(&self, error: ExpansionError, staged: Staged) -> ExpansionFailure {
        // The staging and the retired folder are kept: the rollback removes them by the names
        // the journal gives.
        let Staged { mut journal, .. } = staged;
        let changes = match self.roll_back(&mut journal) {
            Ok(taken) if taken.kept.is_empty() => Changes::RolledBack,
            Ok(_) | Err(_) => Changes::Kept,
        };
        ExpansionFailure {
            error,
            changes,
            checked: None,
        }
    }

    /// Takes back the install, repair, removal or discard whose journal is `journal`, from
    /// wherever it stopped, under the installation's lock: the journal is moved to rolling back
    /// when it records the swap, and a write that fails stops the rollback there; then, every move
    /// made with the swap's move once neither its source nor the folder of its target holds a link
    /// on its path, and every step counting a name already where it belongs as done:
    ///
    /// 1. each name the swap puts in place, last first, that stands in the expansion's folder,
    ///    back into the staging; a name the change also puts aside only while the retired folder
    ///    holds the one it replaces, since until then what stands is that one; and not the name
    ///    the swap found taken, whose move was never made;
    /// 2. the expansion's folder, when the change made it, removed while it holds nothing, and
    ///    kept otherwise;
    /// 3. each name the change puts aside, last first, that the retired folder holds, back into
    ///    the expansion's folder;
    /// 4. the staging, with what it holds;
    /// 5. the retired folder, while it holds nothing;
    /// 6. the journal, with its pending file.
    ///
    /// A journal still at staged never recorded the swap, so nothing moved: the first three steps
    /// have nothing to take back, and are not taken, whatever was put in the expansion's folder or
    /// taken from it meanwhile. A switch is no such change: it moves no name through a staging or a
    /// retired folder, and its recovery settles it alone.
    ///
    /// [`FaultPoint::ExpansionRollback`] is passed after each move and after each of the last four
    /// steps that has something to remove. A name the swap put in place that stands both there and
    /// in the staging, but the one it found taken, or with its staging gone; a name put aside that
    /// stands both in the expansion's folder and in the retired folder, or in neither; and anything
    /// left in the retired folder stop it as [`ExpansionError::Inconsistent`], and a move back that
    /// finds its place taken meanwhile as [`ExpansionError::Taken`]. Whatever stops it, what is
    /// left, its journal among it, is the next start's to take back.
    pub(crate) fn roll_back(&self, journal: &mut JournalFile) -> Result<TakenBack, ExpansionError> {
        let moved = journal.journal().phase != ExpansionPhase::Staged;
        if journal.journal().phase == ExpansionPhase::Swapping {
            journal.rolling_back()?;
        }
        let written = journal.journal();
        let staging = written.staging.as_ref().map(|name| self.state.join(name));
        let retired = written.retired.as_ref().map(|name| self.state.join(name));
        let kept = if moved {
            self.published_back(written, staging.as_deref(), retired.as_deref())?;
            let kept = self.made_folder_back(written)?;
            self.retired_back(written, retired.as_deref())?;
            kept
        } else {
            Vec::new()
        };
        if let Some(name) = &written.staging {
            remove_named(&self.state, staging_prefix(self.expansion), name)
                .map_err(ExpansionError::files)?;
            self.rolled_back(&self.state.join(name))?;
        }
        if let Some(name) = &written.retired {
            remove_emptied(&self.state, retired_prefix(self.expansion), name)?;
            self.rolled_back(&self.state.join(name))?;
        }
        journal.remove().map_err(ExpansionError::files)?;
        self.rolled_back(&self.state)?;
        Ok(TakenBack { kept })
    }

    /// Moves each name `written` puts in place back into the `staging` it came from, as
    /// [`roll_back`](Self::roll_back)'s first step says, `retired` being the folder the names
    /// `written` puts aside go into.
    fn published_back(
        &self,
        written: &ExpansionJournal,
        staging: Option<&Path>,
        retired: Option<&Path>,
    ) -> Result<(), ExpansionError> {
        for name in written.publish.iter().rev() {
            let target = self.folder.join(name);
            if !is_there(&target)? {
                continue;
            }
            if written.retire.contains(name) {
                let aside = match retired {
                    Some(retired) => is_there(&retired.join(name))?,
                    None => false,
                };
                if !aside {
                    continue;
                }
            }
            let staging = match staging {
                Some(staging) if is_there(staging)? => staging,
                _ => {
                    return Err(inconsistent(format!(
                        "{name} stands in the expansion's folder, and the staging it came from is \
                         gone"
                    )));
                }
            };
            let staged = staging.join(name);
            if is_there(&staged)? {
                if self.taken.borrow().as_deref() == Some(name.as_str()) {
                    continue;
                }
                return Err(inconsistent(format!(
                    "{name} stands both in the expansion's folder and in the staging"
                )));
            }
            self.checked_move(&target, &staged)?;
            self.rolled_back(&staged)?;
        }
        Ok(())
    }

    /// Removes the expansion's folder when `written` says the change made it, as
    /// [`roll_back`](Self::roll_back)'s second step says, and gives its name when it stays.
    fn made_folder_back(&self, written: &ExpansionJournal) -> Result<Vec<String>, ExpansionError> {
        if !written.made_folder {
            return Ok(Vec::new());
        }
        let io = |source| ExpansionError::io(&self.folder, source);
        let stays = match fs::symlink_metadata(&self.folder) {
            Ok(entry) if entry.is_dir() => {
                if fs::read_dir(&self.folder).map_err(io)?.next().is_some() {
                    true
                } else {
                    match retry_locked(|| fs::remove_dir(&self.folder)) {
                        Ok(()) => false,
                        Err(error) if is_absent(&error) => false,
                        Err(source) => return Err(io(source)),
                    }
                }
            }
            // Something other than a folder took its place: not the change's to remove.
            Ok(_) => true,
            Err(error) if is_absent(&error) => false,
            Err(source) => return Err(io(source)),
        };
        self.rolled_back(&self.folder)?;
        Ok(if stays {
            vec![self.expansion.as_str().to_owned()]
        } else {
            Vec::new()
        })
    }

    /// Moves each name `written` puts aside back from the `retired` folder into the expansion's
    /// folder, as [`roll_back`](Self::roll_back)'s third step says.
    fn retired_back(
        &self,
        written: &ExpansionJournal,
        retired: Option<&Path>,
    ) -> Result<(), ExpansionError> {
        for name in written.retire.iter().rev() {
            let target = self.folder.join(name);
            let aside = match retired {
                Some(retired) => {
                    let aside = retired.join(name);
                    is_there(&aside)?.then_some(aside)
                }
                None => None,
            };
            match (aside, is_there(&target)?) {
                (Some(aside), false) => {
                    self.checked_move(&aside, &target)?;
                    self.rolled_back(&target)?;
                }
                (Some(_), true) => {
                    return Err(inconsistent(format!(
                        "{name} stands both in the expansion's folder and in the retired folder"
                    )));
                }
                (None, true) => {}
                (None, false) => {
                    return Err(inconsistent(format!(
                        "{name} stands neither in the expansion's folder nor in the retired \
                         folder"
                    )));
                }
            }
        }
        Ok(())
    }

    /// Passes [`FaultPoint::ExpansionRollback`], a failure there reported as one at `at`, what the
    /// step before it took back.
    pub(crate) fn rolled_back(&self, at: &Path) -> Result<(), ExpansionError> {
        self.pass_at(FaultPoint::ExpansionRollback, at)
    }

    /// Passes `point`, a failure there reported as one in the expansion's folder.
    pub(crate) fn pass(&self, point: FaultPoint) -> Result<(), ExpansionError> {
        self.pass_at(point, &self.folder)
    }

    /// Passes `point`, a failure there reported as one at `at`, what the step before it made or
    /// changed.
    fn pass_at(&self, point: FaultPoint, at: &Path) -> Result<(), ExpansionError> {
        self.faults
            .pass(point)
            .map_err(|source| ExpansionError::io(at, source))
    }

    /// Moves `from` to `to` with the swap's move, once neither `from` nor the folder `to` lies in
    /// has a link on its path. A name already at `to` is [`ExpansionError::Taken`], a move
    /// across devices [`ExpansionError::OtherVolume`], and on Windows one that another program's
    /// hold or the folder's permissions refuse [`ExpansionError::InUse`], told at the name it would
    /// replace where one stands at `to`, as a receipt's replace finds one, which is what another
    /// program holds in the expansion's folder, and otherwise at the name moved.
    pub(crate) fn checked_move(&self, from: &Path, to: &Path) -> Result<(), ExpansionError> {
        no_links(from).map_err(ExpansionError::files)?;
        no_links(to.parent().unwrap_or(to)).map_err(ExpansionError::files)?;
        (self.rename)(from, to).map_err(|source| self.move_failure(from, to, source))
    }

    /// What a move of `from` to `to` that the system answered with `source` is.
    fn move_failure(&self, from: &Path, to: &Path, source: io::Error) -> ExpansionError {
        match source.kind() {
            io::ErrorKind::AlreadyExists => ExpansionError::Taken {
                path: to.to_path_buf(),
            },
            io::ErrorKind::CrossesDevices => ExpansionError::OtherVolume {
                path: self.folder.clone(),
            },
            #[cfg(windows)]
            _ if source
                .raw_os_error()
                .is_some_and(|code| IN_USE_ERRORS.contains(&code)) =>
            {
                // A move that never replaces found nothing at `to`, or it would have been refused
                // as taken; one that replaces is held where the name it replaces is.
                let held = if fs::symlink_metadata(to).is_ok() {
                    to
                } else {
                    from
                };
                ExpansionError::InUse {
                    path: held.to_path_buf(),
                }
            }
            _ => ExpansionError::io(from, source),
        }
    }

    /// Whether the receipt the change of `journal` publishes stands in the expansion's folder,
    /// whatever its move answered: the staging the journal names no longer holds a receipt, and
    /// the expansion's folder holds the journal's own, as [`holds_receipt`] tells. The change
    /// stands from that point on.
    pub(crate) fn receipt_landed(&self, journal: &ExpansionJournal) -> bool {
        let gone = journal.staging.as_ref().is_none_or(|name| {
            let staged = self.state.join(name).join(EXPANSION_RECEIPT);
            matches!(fs::symlink_metadata(staged), Err(error) if is_absent(&error))
        });
        gone && holds_receipt(
            &self.folder.join(EXPANSION_RECEIPT),
            journal.receipt.as_ref(),
        )
    }
}

/// Whether the file at `path` holds the receipt `expected`, read as the launcher reads its state
/// files, whatever stamp or layout the receipt carries: a journal this launcher may change can
/// publish a later launcher's receipt, and this asks only whether the file holds the journal's
/// own.
pub(crate) fn holds_receipt(path: &Path, expected: Option<&ExpansionReceipt>) -> bool {
    let Some(expected) = expected else {
        return false;
    };
    read_json_bounded::<Map<String, Value>>(path, MAX_EXPANSION_RECEIPT_LEN)
        .ok()
        .and_then(|object| serde_json::from_value::<ExpansionReceipt>(Value::Object(object)).ok())
        .is_some_and(|read| read == *expected)
}

/// Makes the expansion's folder at `folder`; one found there already is taken as it is.
fn make_folder(folder: &Path) -> Result<(), ExpansionError> {
    match fs::create_dir(folder) {
        Ok(()) => Ok(()),
        Err(_) if fs::symlink_metadata(folder).is_ok_and(|entry| entry.is_dir()) => Ok(()),
        Err(source) => Err(ExpansionError::io(folder, source)),
    }
}

/// Removes the folder `name` that a change made in the state folder `state` with `prefix` to put
/// names aside into, while it holds nothing, once neither it nor a folder above it is a link; one
/// already gone counts as removed. Anything left in it stays, kept for whoever looks, as
/// [`ExpansionError::Inconsistent`].
fn remove_emptied(state: &Path, prefix: &str, name: &str) -> Result<(), ExpansionError> {
    let folder = match Staging::reopen(state, prefix, name) {
        Ok(folder) => folder,
        Err(FilesError::Io { source, .. }) if is_absent(&source) => return Ok(()),
        Err(error) => return Err(ExpansionError::files(error)),
    };
    let path = folder.path();
    let io = |source| ExpansionError::io(path, source);
    if fs::read_dir(path).map_err(io)?.next().is_some() {
        return Err(inconsistent(format!(
            "{} still holds what the change put aside",
            path.display()
        )));
    }
    match retry_locked(|| fs::remove_dir(path)) {
        Ok(()) => Ok(()),
        Err(error) if is_absent(&error) => Ok(()),
        Err(source) => Err(io(source)),
    }
}

/// Whether anything is at `path`, looked at without following a link.
pub(crate) fn is_there(path: &Path) -> Result<bool, ExpansionError> {
    match fs::symlink_metadata(path) {
        Ok(_) => Ok(true),
        Err(error) if is_absent(&error) => Ok(false),
        Err(source) => Err(ExpansionError::io(path, source)),
    }
}

/// The refusal to go on finishing or taking a change back, for what was found.
pub(crate) fn inconsistent(detail: String) -> ExpansionError {
    ExpansionError::Inconsistent {
        detail: detail.into(),
    }
}
