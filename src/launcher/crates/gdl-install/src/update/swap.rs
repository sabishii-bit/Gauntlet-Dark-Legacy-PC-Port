//! An update's moves, its commit and its cleanup, under the installation's lock and never
//! cancelled: every move's folders checked for links again, the journal moved to swapping with
//! the folders the moves make, then, every folder a move leaves or lands in on disk first, each
//! installed name that changes or goes moved aside into the backup, each new one moved into
//! place, the installed launcher copy retired and the new one put in its place, each by a rename
//! that never replaces anything; then the receipt written, the commit point, judged by what it
//! left when its write fails; then the journal moved to committed, and what was staged and moved
//! aside removed, the journal last.
//!
//! Before the swap an update is taken back by removing what it staged, since nothing has moved.
//! From the swap on, until the receipt stands, it is taken back from its journal alone, from
//! wherever it stopped: the journal moved to rolling back, every move undone in the reverse order,
//! each name's place telling whether its move was made, then what the update left in the state
//! folder removed, the journal last. The next start's recovery takes an update back, and cleans
//! one up, the same way.

use std::cmp::Reverse;
use std::collections::BTreeSet;
use std::fs::{self, File};
use std::io;
use std::iter;
use std::path::{Path, PathBuf};

use gdl_files::{
    BLOCK_LEN, FilesError, PAYLOAD_NAMES, RelPath, Staging, fill_from, is_absent, no_links,
    pending_path, read_json_bounded, rename_noreplace, retry_locked,
};
use gdl_media::Sha256Digest;
use gdl_release::Platform;
use sha2::{Digest, Sha256};

use super::journal::{
    DOWNLOAD_PREFIX, JournalFile, UPDATE_BACKUP, UPDATE_STAGING_PREFIX, UpdateJournal, UpdatePhase,
    retired_name,
};
use super::settings::WriteReceiptFn;
use super::stage::Staged;
use super::{
    CLEANUP, RetiredCopy, SWAP, Update, UpdateError, UpdateFailure, UpdateNotice, UpdateOutcome,
    Updated, files_error,
};
use crate::faults::{FaultPoint, FaultPoints};
use crate::folder::{InstallFolder, InstallLock, RECEIPT_FILE};
use crate::install::{Changes, remove_if_there, remove_staging};
use crate::receipt::{MAX_RECEIPT_LEN, Receipt, installed_launcher_name};
use crate::recover::Recovered;

impl Update<'_> {
    /// Swaps the staged release in, writes its receipt and cleans up, as the module says, and
    /// gives what the update did, with what its recovery did first, `recovered`. A failure before
    /// the journal records the swap takes back what was staged; from then on until the receipt
    /// stands, every move made is taken back from the journal, but for a receipt write that failed
    /// without the installed receipt read back in its place, which leaves the update to the next
    /// start; and past the receipt a failure is a notice.
    pub(super) fn swap(
        &self,
        staged: Staged,
        lock: InstallLock,
        recovered: Recovered,
    ) -> Result<UpdateOutcome, UpdateFailure> {
        let Staged {
            staging,
            mut journal,
            changes,
            to,
            receipt,
            moves_executable,
            launcher_missing,
            probed,
            mut notices,
            tally,
        } = staged;
        // The last look at the cancel, before the swap is told: from then on the update goes
        // through.
        if let Err(cancelled) = self.job.cancel.check() {
            return Err(self.taken_back(cancelled.into(), staging, Some(journal)));
        }
        self.job.progress.phase(SWAP);
        let backup = changes.backup();
        let publish = changes.publish();
        let made = self
            .links_again(&backup, &publish)
            .and_then(|()| folders_to_make(self.folder.root(), &publish));
        let made = match made {
            Ok(made) => made,
            Err(error) => return Err(self.taken_back(error, staging, Some(journal))),
        };
        // A swap the journal could not record has moved nothing, so what was staged goes as it
        // would have before the swap.
        if let Err(error) = journal.swapping(made.clone()) {
            return Err(self.taken_back(error, staging, Some(journal)));
        }
        let moved = self
            .pass(FaultPoint::UpdateCommit, journal.path())
            .and_then(|()| self.moves(&staging, &journal, &backup, &publish, &made));
        if let Err(error) = moved {
            // The staging is kept, and the rollback takes it back by the name the journal gives.
            return Err(self.rolled_back(error, &mut journal));
        }
        self.commit(&receipt, &mut journal)?;
        let retired_name = journal.journal().retired.clone();
        let committed = self
            .pass(FaultPoint::UpdateCommit, journal.path())
            .and_then(|()| journal.committed())
            .and_then(|()| self.pass(FaultPoint::UpdateCommit, journal.path()));
        // Kept: the cleanup removes it by the name the journal gives.
        drop(staging);
        let retired = match committed {
            Ok(()) => {
                self.job.progress.phase(CLEANUP);
                let (retired, cleaned) = clean_up(&self.folder, &journal, self.settings.faults);
                if let Err(error) = cleaned {
                    notices.push(cleanup_left(&error));
                }
                retired
            }
            Err(error) => {
                notices.push(cleanup_left(&error));
                left_retired(launcher_missing, retired_name)
            }
        };
        if moves_executable {
            (self.settings.notify_shell)(&self.folder.root().join(&self.installed.executable));
        }
        self.job.progress.advance(tally.total, tally.total, None);
        drop(lock);
        Ok(UpdateOutcome::Updated(Box::new(Updated {
            folder: self.folder.clone(),
            from: self.installed.version(),
            to,
            receipt,
            changes,
            recovered,
            retired,
            probed,
            notices,
        })))
    }

    /// Checks again, just before the swap, that no link is on the way to a name it moves: every
    /// installed name moved aside, every new name's place up to the installation's top, and the
    /// launcher copy's.
    fn links_again(&self, backup: &[RelPath], publish: &[RelPath]) -> Result<(), UpdateError> {
        let root = self.folder.root();
        let launcher = root.join(installed_launcher_name(self.platform));
        let places = backup
            .iter()
            .chain(publish)
            .map(|name| name.path_under(root))
            .chain([launcher]);
        for place in places {
            no_links(&place).map_err(files_error)?;
        }
        Ok(())
    }

    /// Moves, in order and each passed as it is made: each installed name of `backup` aside into
    /// the backup; each new name of `publish` from the staging into place; the installed launcher
    /// copy aside under its retired name, when there is one; and the new copy into its place.
    ///
    /// A rename puts on disk only the folders it changes, and a folder's own name is on disk only
    /// once the folder above it is synced. So, before the first move, the staging's folders that
    /// hold a new name are synced, then the backup's folders are made and the folders above them
    /// synced, the state folder among them; and before the first new name goes in place, the
    /// folders `made`, which the new names need, are made and those above them synced. Otherwise
    /// a crash on a file system that keeps no order among its changes could lose the way to a
    /// name moved aside or staged, which nothing could then put back.
    fn moves(
        &self,
        staging: &Staging,
        journal: &JournalFile,
        backup: &[RelPath],
        publish: &[RelPath],
        made: &[String],
    ) -> Result<(), UpdateError> {
        let root = self.folder.root();
        let state = self.folder.state_dir();
        let aside = state.join(UPDATE_BACKUP);
        self.sync_staged(staging.path(), publish)?;
        let backup_folders: Vec<String> = iter::once(UPDATE_BACKUP.to_owned())
            .chain(
                folders_of(backup)
                    .into_iter()
                    .map(|folder| format!("{UPDATE_BACKUP}/{folder}")),
            )
            .collect();
        self.make_synced(&state, &backup_folders)?;
        for name in backup {
            let to = name.path_under(&aside);
            moved_aside(&name.path_under(root), &to, name.as_str())?;
            self.pass(FaultPoint::UpdateMove, &to)?;
        }
        self.make_synced(root, made)?;
        for name in publish {
            let to = name.path_under(root);
            checked_move(&name.path_under(staging.path()), &to).map_err(|error| match error {
                UpdateError::Io { source, .. }
                    if source.kind() == std::io::ErrorKind::AlreadyExists =>
                {
                    UpdateError::Changed {
                        name: name.as_str().into(),
                    }
                }
                other => other,
            })?;
            self.pass(FaultPoint::UpdateMove, &to)?;
        }
        let launcher = installed_launcher_name(self.platform);
        let installed = root.join(launcher);
        let retired = state.join(&journal.journal().retired);
        if !journal.journal().launcher_missing {
            moved_aside(&installed, &retired, launcher)?;
        }
        self.pass(FaultPoint::LauncherReplace, &retired)?;
        checked_move(&staging.path().join(launcher), &installed)?;
        self.pass(FaultPoint::LauncherReplace, &installed)
    }

    /// Syncs the folders of the staging at `staging` that hold the new names `publish`, deepest
    /// first, then the staging itself, which holds the new launcher copy.
    fn sync_staged(&self, staging: &Path, publish: &[RelPath]) -> Result<(), UpdateError> {
        for folder in folders_of(publish).iter().rev() {
            self.synced(&under(staging, folder))?;
        }
        self.synced(staging)
    }

    /// Makes each folder of `folders`, paths of names under `top` joined by `/` and listed
    /// outermost first, that is not there, never through a link, which would lead it outside
    /// `top`; then syncs, deepest first, each folder that holds one of them, `top` included.
    fn make_synced(&self, top: &Path, folders: &[String]) -> Result<(), UpdateError> {
        for folder in folders {
            let path = under(top, folder);
            no_links(&path).map_err(files_error)?;
            make_folder(&path)?;
        }
        for above in folders_above(folders) {
            self.synced(&under(top, &above))?;
        }
        Ok(())
    }

    /// Syncs the folder `folder`, as the update's settings sync one.
    fn synced(&self, folder: &Path) -> Result<(), UpdateError> {
        (self.settings.sync_folder)(folder).map_err(files_error)
    }

    /// Writes `receipt` as the installation's own, once every move is made: the commit point, as
    /// [`commit_receipt`] writes it. A write that failed is the update's failure: taken back from
    /// `journal` when it left the installed receipt in place, since its rename was then not made;
    /// and otherwise left as it stands, journal and all, since a write can fail after its rename,
    /// and the installed files taken back under the new receipt would be neither release. The
    /// next start's recovery then finishes the update from its moves, every one of which is made,
    /// whichever receipt it finds.
    fn commit(&self, receipt: &Receipt, journal: &mut JournalFile) -> Result<(), UpdateFailure> {
        let Err(uncommitted) = commit_receipt(receipt, &self.folder, self.settings.write_receipt)
        else {
            return Ok(());
        };
        if uncommitted.found.as_deref() == Some(&self.receipt) {
            return Err(self.rolled_back(uncommitted.error, journal));
        }
        Err(UpdateFailure {
            error: uncommitted.error,
            changes: Changes::Kept,
            recovered: None,
        })
    }

    /// The update's failure for `error` once the journal recorded the swap and before the
    /// receipt stood: every move made is taken back from `journal`, and the installation is as it
    /// was. A rollback that stops, or that keeps a folder the swap made because something was put
    /// in it since, leaves what it has not taken back, its journal among it while that names
    /// anything, for the next start; the failure reported is the update's own.
    fn rolled_back(&self, error: UpdateError, journal: &mut JournalFile) -> UpdateFailure {
        let changes = match roll_back(&self.folder, journal, self.platform, self.settings.faults) {
            Ok(taken) if taken.kept.is_empty() => Changes::RolledBack,
            Ok(_) | Err(_) => Changes::Kept,
        };
        UpdateFailure {
            error,
            changes,
            recovered: None,
        }
    }
}

/// Cleans up the update of the installation `folder` whose journal `journal` records it
/// committed, passing [`FaultPoint::UpdateCleanup`] at `faults` after each step: the staging the
/// journal names goes, then the backup, then the download folder when it names one, then the
/// retired launcher copy is tried once, outside the retries a scanner's hold gets, since on
/// Windows a launcher still running from it holds it; then the journal, its pending file and the
/// receipt's. A failure among the first three stops the cleanup with the journal kept for the
/// next start; a retired copy that stays is only told. Gives what became of the retired copy, and
/// how the cleanup ended.
pub(super) fn clean_up(
    folder: &InstallFolder,
    journal: &JournalFile,
    faults: &dyn FaultPoints,
) -> (RetiredCopy, Result<(), UpdateError>) {
    let written = journal.journal();
    let state = folder.state_dir();
    let aside = state.join(UPDATE_BACKUP);
    let pass = |at: &Path| pass_cleanup(faults, at);
    let mut removed = remove_named(&state, UPDATE_STAGING_PREFIX, &written.staging)
        .map_err(files_error)
        .and_then(|()| pass(&state.join(&written.staging)))
        .and_then(|()| remove_folder(&aside).map_err(files_error))
        .and_then(|()| pass(&aside));
    if let Some(download) = &written.download {
        removed = removed
            .and_then(|()| remove_named(&state, DOWNLOAD_PREFIX, download).map_err(files_error))
            .and_then(|()| pass(&state.join(download)));
    }
    if let Err(error) = removed {
        return (
            left_retired(written.launcher_missing, written.retired.clone()),
            Err(error),
        );
    }
    let retired_path = state.join(&written.retired);
    let retired = if written.launcher_missing {
        RetiredCopy::NotMoved
    } else {
        match fs::remove_file(&retired_path) {
            Ok(()) => RetiredCopy::Removed,
            Err(error) if is_absent(&error) => RetiredCopy::Removed,
            Err(_) => RetiredCopy::Left {
                name: written.retired.clone(),
            },
        }
    };
    let finished = pass(&retired_path).and_then(|()| {
        journal
            .remove()
            .and_then(|()| remove_if_there(&pending_path(journal.path())))
            .and_then(|_| remove_if_there(&pending_path(&state.join(RECEIPT_FILE))))
            .map(drop)
            .map_err(files_error)
    });
    (retired, finished)
}

/// Writes `receipt` as the installation `folder`'s own, by `write`: the commit point. A write
/// that failed is the commit too when it left the new receipt in place, as one can after its
/// rename, in putting the rename on disk; otherwise it is the update's failure, with what was
/// read back in the receipt's place.
pub(super) fn commit_receipt(
    receipt: &Receipt,
    folder: &InstallFolder,
    write: &WriteReceiptFn<'_>,
) -> Result<(), Uncommitted> {
    let Err(error) = write(receipt, folder) else {
        return Ok(());
    };
    match receipt_in_place(folder) {
        Some(found) if found == *receipt => Ok(()),
        found => Err(Uncommitted {
            error: files_error(error),
            found: found.map(Box::new),
        }),
    }
}

/// A receipt write that failed without leaving the new receipt in place.
#[derive(Debug)]
pub(super) struct Uncommitted {
    /// Why the write failed.
    pub(super) error: UpdateError,
    /// The receipt read back in its place, as the installation's receipt is read; `None` when
    /// nothing could be read there as one, which does not tell whether the write's rename was
    /// made.
    pub(super) found: Option<Box<Receipt>>,
}

/// Passes [`FaultPoint::UpdateCleanup`] at `faults`, a failure there reported as one at `at`, what
/// the step before it removed.
fn pass_cleanup(faults: &dyn FaultPoints, at: &Path) -> Result<(), UpdateError> {
    faults
        .pass(FaultPoint::UpdateCleanup)
        .map_err(|source| UpdateError::Io {
            path: at.to_path_buf(),
            source,
        })
}

/// Takes back an update whose journal, when it was written, still records it staged: nothing has
/// moved, so the staging goes with what it holds, then the download folder the journal names in
/// the state folder `state`, then the journal's pending file and the journal itself, last,
/// passing [`FaultPoint::UpdateRollback`] after each step once the journal was written. A
/// staging, a download folder or a journal already gone counts as removed.
pub(super) fn discard(
    staging: Staging,
    journal: Option<&JournalFile>,
    state: &Path,
    faults: &dyn FaultPoints,
) -> Result<(), FilesError> {
    let path = staging.path().to_path_buf();
    remove_staging(staging)?;
    let Some(journal) = journal else {
        return Ok(());
    };
    pass_rollback(faults, &path)?;
    if let Some(download) = &journal.journal().download {
        remove_named(state, DOWNLOAD_PREFIX, download)?;
        pass_rollback(faults, &state.join(download))?;
    }
    remove_if_there(&pending_path(journal.path()))?;
    journal.remove()?;
    pass_rollback(faults, journal.path())
}

/// What taking an update back did, and left of it in the installation.
#[derive(Debug)]
pub(super) struct TakenBack {
    /// The folders the swap made for new names that stay where they are, as something was put in
    /// them since, or something other than a folder stands in their place.
    pub(super) kept: Vec<String>,
    /// Whether the installed launcher copy was put back in place from its retired name, so that
    /// the file at the installation's top is another than before the rollback.
    pub(super) launcher_restored: bool,
    /// The new launcher copy's retired name, in the state folder, when it was moved aside and its
    /// one removal failed, as a launcher running from it holds it on Windows.
    pub(super) left: Option<String>,
}

/// Takes back the update whose journal is `journal`, in the installation `folder` for
/// `platform`, from wherever it stopped, under the installation's lock: the journal is moved to
/// rolling back, or left as it is when the disk refuses that write and the receipt in place is
/// not the journal's, as [`goes_on_unrecorded`] tells; then, each move made only once neither its
/// source, nor a folder above it, nor a folder above its target is a link, and every step
/// counting a name already where it belongs as done:
///
/// 1. the launcher copy: a new one in place, the staging's copy gone, goes aside under a retired
///    name of its own, its version's, so that the staging never holds a program that may run;
///    then the installed one comes back from its retired name. When none was installed, or the
///    installed one has gone from its retired name since it was moved aside, the new one goes
///    aside alone while the staging stands, and nothing comes back; an installed one gone before
///    it was moved aside leaves nothing to put back either;
/// 2. each new name the swap put in place, last first, back into the staging: one in place and
///    gone from the staging, and, for one that replaced an installed name, only while the backup
///    holds that one, since otherwise what is in place is the installed file;
/// 3. each folder the swap made, innermost first, while it is a folder that holds nothing;
/// 4. each installed name moved aside, last first, back into place;
/// 5. the staging, with what it holds; the backup, while it holds nothing but folders; the
///    download folder, when there is one; the new copy's retired file, tried once, outside the
///    retries a scanner's hold gets, since a launcher running from it holds it on Windows, which
///    leaves it for the next start; the pending files of the journal and of the receipt; and the
///    journal, last.
///
/// [`FaultPoint::UpdateRollback`] is passed after each move, once after the folders, and after
/// each of the last step's removals but the pending files'. A name in neither of its places, or
/// in both where only one may be, a file or a link left in the backup, or a link on a move's way
/// stops it as [`UpdateError::Inconsistent`]; whatever stops it, what is left, its journal among
/// it, is the next start's to take back. The receipt is never touched: the installed one stands.
pub(super) fn roll_back(
    folder: &InstallFolder,
    journal: &mut JournalFile,
    platform: Platform,
    faults: &dyn FaultPoints,
) -> Result<TakenBack, UpdateError> {
    if journal.journal().phase != UpdatePhase::RollingBack
        && let Err(error) = journal.rolling_back()
        && !goes_on_unrecorded(&error, folder, journal.journal())
    {
        return Err(error);
    }
    let taking = TakingBack::of(folder, journal, platform, faults)?;
    let launcher_restored = taking.launcher()?;
    taking.published()?;
    let kept = taking.made_folders()?;
    taking.backed_up()?;
    let left = taking.leftovers()?;
    Ok(TakenBack {
        kept,
        launcher_restored,
        left,
    })
}

/// Whether a rollback whose journal could not be moved to rolling back, for `error`, goes on from
/// the journal `written` as it stands: only when the disk refused the write, as a full disk
/// refuses the file it makes, and the receipt read back in the installation `folder` is one, and
/// not `written`'s.
///
/// A start that finds the journal staged takes the update back, and one that finds it swapping
/// does too unless the journal's receipt is in place or every move is found made; and no tree a
/// rollback leaves on its way has every move made, since its first move takes the new launcher
/// copy from its place, or else the staging still holds that copy. So such a start goes on taking
/// the update back from wherever this one stops, while the moves back take no new space and the
/// staging's removal frees some. Beside the journal's receipt, a start would finish the update
/// instead, from a tree half taken back; and a receipt that cannot be read does not tell which
/// receipt it is.
fn goes_on_unrecorded(
    error: &UpdateError,
    folder: &InstallFolder,
    written: &UpdateJournal,
) -> bool {
    matches!(error, UpdateError::Files(FilesError::Io { .. }))
        && receipt_in_place(folder).is_some_and(|found| found != written.receipt)
}

/// What a rollback works from: where the installation, its state, the update's staging and its
/// backup are, the journal that names every move, the retired name a new launcher copy in place
/// takes, and where the rollback passes its fault points.
struct TakingBack<'a> {
    /// The installation's top.
    root: &'a Path,
    /// The installation's state folder.
    state: PathBuf,
    /// The update's staging, which the journal names.
    staging: PathBuf,
    /// The update's backup of the installed names it moved aside.
    aside: PathBuf,
    /// The update's journal.
    journal: &'a JournalFile,
    /// Where a new launcher copy in place goes aside to.
    new_copy: PathBuf,
    /// Where the rollback passes its fault points.
    faults: &'a dyn FaultPoints,
}

impl<'a> TakingBack<'a> {
    /// The rollback of the update whose journal is `journal` in `folder`, for `platform`.
    fn of(
        folder: &'a InstallFolder,
        journal: &'a JournalFile,
        platform: Platform,
        faults: &'a dyn FaultPoints,
    ) -> Result<TakingBack<'a>, UpdateError> {
        let written = journal.journal();
        let state = folder.state_dir();
        let new_copy = retired_name(&written.to, &written.staging, platform)
            .ok_or_else(|| inconsistent(format!("{:?} is no update's staging", written.staging)))?;
        Ok(TakingBack {
            root: folder.root(),
            staging: state.join(&written.staging),
            aside: state.join(UPDATE_BACKUP),
            new_copy: state.join(new_copy),
            state,
            journal,
            faults,
        })
    }

    /// Puts the installed launcher copy back in its place, as [`roll_back`]'s first step says, and
    /// says whether it moved it there from its retired name.
    fn launcher(&self) -> Result<bool, UpdateError> {
        let written = self.journal.journal();
        let installed = self.root.join(&written.launcher);
        let in_place = is_there(&installed)?;
        let staged = is_there(&self.staging.join(&written.launcher))?;
        if written.launcher_missing {
            // The copy in place is the update's own only while the staging it came from stands:
            // once the staging is gone, one there was put back by hand, and stays.
            if in_place && !staged && is_there(&self.staging)? {
                self.move_back(&installed, &self.new_copy)?;
            }
            return Ok(false);
        }
        let retired = self.state.join(&written.retired);
        if !is_there(&retired)? {
            // Never moved aside, or back already; or gone, from its place before the swap could
            // move it aside or from its retired name since, as a scanner may quarantine a
            // program. That leaves nothing to put back, and the next update puts a copy in place
            // as it does for any installation without one. A new copy the swap put in place
            // meanwhile goes aside alone, as it does when none was installed: the receipt that
            // stands does not record it. One in place with other bytes is the installed copy put
            // back; and once the staging is gone, one there was put back by hand.
            if in_place
                && !staged
                && is_there(&self.staging)?
                && holds_digest(&installed, &written.receipt.launcher.sha256).map_err(|source| {
                    UpdateError::Io {
                        path: installed.clone(),
                        source,
                    }
                })?
            {
                self.move_back(&installed, &self.new_copy)?;
            }
            return Ok(false);
        }
        if in_place {
            if staged {
                return Err(inconsistent(format!(
                    "{} stands in place while the installed copy is retired and the new one \
                     staged",
                    written.launcher
                )));
            }
            self.move_back(&installed, &self.new_copy)?;
        }
        self.move_back(&retired, &installed)?;
        Ok(true)
    }

    /// Moves each new name the swap put in place back into the staging, as [`roll_back`]'s
    /// second step says.
    fn published(&self) -> Result<(), UpdateError> {
        let written = self.journal.journal();
        let replaced: BTreeSet<&str> = written.backup.iter().map(String::as_str).collect();
        for text in written.publish.iter().rev() {
            let name = journal_name(text)?;
            let target = name.path_under(self.root);
            let staged = name.path_under(&self.staging);
            if !is_there(&target)? || is_there(&staged)? {
                continue;
            }
            if replaced.contains(text.as_str()) && !is_there(&name.path_under(&self.aside))? {
                continue;
            }
            if !is_there(&self.staging)? {
                return Err(inconsistent(format!(
                    "{text} stands in place, and the staging it came from is gone"
                )));
            }
            make_folders_above(&staged)?;
            self.move_back(&target, &staged)?;
        }
        Ok(())
    }

    /// Removes each folder the swap made, innermost first, while it is a folder, reached through
    /// no link, that holds nothing; gives those that stay.
    fn made_folders(&self) -> Result<Vec<String>, UpdateError> {
        let mut kept = Vec::new();
        for text in self.journal.journal().made_folders.iter().rev() {
            let path = journal_name(text)?.path_under(self.root);
            match no_links(&path) {
                Ok(()) => {}
                Err(FilesError::Link { .. }) => {
                    kept.push(text.clone());
                    continue;
                }
                Err(error) => return Err(files_error(error)),
            }
            let io = |source: io::Error| UpdateError::Io {
                path: path.clone(),
                source,
            };
            match fs::symlink_metadata(&path) {
                Ok(entry) if entry.is_dir() => {}
                Ok(_) => {
                    kept.push(text.clone());
                    continue;
                }
                Err(error) if is_absent(&error) => continue,
                Err(source) => return Err(io(source)),
            }
            if fs::read_dir(&path).map_err(io)?.next().is_some() {
                kept.push(text.clone());
                continue;
            }
            retry_locked(|| fs::remove_dir(&path)).map_err(io)?;
        }
        self.pass(self.root)?;
        Ok(kept)
    }

    /// Moves each installed name the swap moved aside back into place, last first: one in the
    /// backup and not in place.
    fn backed_up(&self) -> Result<(), UpdateError> {
        for text in self.journal.journal().backup.iter().rev() {
            let name = journal_name(text)?;
            let aside = name.path_under(&self.aside);
            let target = name.path_under(self.root);
            match (is_there(&aside)?, is_there(&target)?) {
                (true, false) => {
                    make_folders_above(&target)?;
                    self.move_back(&aside, &target)?;
                }
                (true, true) => {
                    return Err(inconsistent(format!(
                        "{text} stands both in place and in the backup"
                    )));
                }
                (false, true) => {}
                (false, false) => {
                    return Err(inconsistent(format!(
                        "{text} is neither in place nor in the backup"
                    )));
                }
            }
        }
        Ok(())
    }

    /// Removes what the update left in the state folder, as [`roll_back`]'s last step says, and
    /// gives the new launcher copy's retired name when it stays.
    fn leftovers(&self) -> Result<Option<String>, UpdateError> {
        let written = self.journal.journal();
        remove_made_by_update(&self.state, UPDATE_STAGING_PREFIX, &written.staging)?;
        self.pass(&self.staging)?;
        remove_backup(&self.aside)?;
        self.pass(&self.aside)?;
        if let Some(download) = &written.download {
            remove_made_by_update(&self.state, DOWNLOAD_PREFIX, download)?;
            self.pass(&self.state.join(download))?;
        }
        // Tried once: a copy that stays, as a launcher running from it holds it, is left for the
        // next start, and no journal needs to name it.
        let left = match fs::remove_file(&self.new_copy) {
            Err(error) if !is_absent(&error) => self
                .new_copy
                .file_name()
                .and_then(|name| name.to_str())
                .map(str::to_owned),
            _ => None,
        };
        self.pass(&self.new_copy)?;
        remove_if_there(&pending_path(self.journal.path())).map_err(rollback_files)?;
        remove_if_there(&pending_path(&self.state.join(RECEIPT_FILE))).map_err(rollback_files)?;
        self.journal.remove().map_err(rollback_files)?;
        self.pass(self.journal.path())?;
        Ok(left)
    }

    /// Moves `from` back to `to`, by a rename that never replaces anything, once neither `from`,
    /// nor a folder above it, nor a folder above `to` is a link; then passes. A link, or anything
    /// at `to`, is [`UpdateError::Inconsistent`].
    fn move_back(&self, from: &Path, to: &Path) -> Result<(), UpdateError> {
        match checked_move(from, to) {
            Ok(()) => self.pass(to),
            Err(UpdateError::Links { path }) => {
                Err(inconsistent(format!("a link stands at {}", path.display())))
            }
            Err(UpdateError::Io { source, .. })
                if source.kind() == io::ErrorKind::AlreadyExists =>
            {
                Err(inconsistent(format!("{} stands already", to.display())))
            }
            Err(other) => Err(other),
        }
    }

    /// Passes [`FaultPoint::UpdateRollback`], a failure there reported as one at `at`, what the
    /// step before it took back.
    fn pass(&self, at: &Path) -> Result<(), UpdateError> {
        pass_rollback(self.faults, at).map_err(files_error)
    }
}

/// The name `text` an update's journal lists, as a name under the installation's top: one the
/// journal's reading held to the payload's rules.
pub(super) fn journal_name(text: &str) -> Result<RelPath, UpdateError> {
    RelPath::parse(text, &PAYLOAD_NAMES)
        .map_err(|refused| inconsistent(format!("the journal names {text:?}: {refused}")))
}

/// The refusal to go on taking an update back, for what was found.
fn inconsistent(detail: String) -> UpdateError {
    UpdateError::Inconsistent {
        detail: detail.into(),
    }
}

/// The rollback's failure for what a file operation reported: a link on its way is
/// [`UpdateError::Inconsistent`], since a rollback never goes through one.
fn rollback_files(error: FilesError) -> UpdateError {
    match error {
        FilesError::Link { path } => inconsistent(format!("a link stands at {}", path.display())),
        other => UpdateError::Files(other),
    }
}

/// Whether a regular file is at `path`, not a link, and holds the bytes whose SHA-256 digest is
/// `expected`, in lower-case hexadecimal.
pub(super) fn holds_digest(path: &Path, expected: &str) -> io::Result<bool> {
    match fs::symlink_metadata(path) {
        Ok(entry) if entry.is_file() => {}
        Ok(_) => return Ok(false),
        Err(error) if is_absent(&error) => return Ok(false),
        Err(error) => return Err(error),
    }
    let mut file = File::open(path)?;
    let mut hasher = Sha256::new();
    let mut block = vec![0; BLOCK_LEN];
    loop {
        let read = fill_from(&mut file, &mut block)?;
        hasher.update(&block[..read]);
        if read < block.len() {
            break;
        }
    }
    Ok(Sha256Digest::from_hex(expected) == Some(Sha256Digest(hasher.finalize().into())))
}

/// Whether anything is at `path`, looked at without following a link.
pub(super) fn is_there(path: &Path) -> Result<bool, UpdateError> {
    match fs::symlink_metadata(path) {
        Ok(_) => Ok(true),
        Err(error) if is_absent(&error) => Ok(false),
        Err(source) => Err(UpdateError::Io {
            path: path.to_path_buf(),
            source,
        }),
    }
}

/// Makes the folders above `path` that are not there, once none of them is a link.
fn make_folders_above(path: &Path) -> Result<(), UpdateError> {
    let Some(folder) = path.parent() else {
        return Ok(());
    };
    no_links(folder).map_err(rollback_files)?;
    fs::create_dir_all(folder).map_err(|source| UpdateError::Io {
        path: folder.to_path_buf(),
        source,
    })
}

/// Removes the folder `name` that an update made in the state folder `state` with `prefix`, with
/// whatever it holds, counting one already gone as removed; a link on the way is a rollback's
/// [`UpdateError::Inconsistent`].
fn remove_made_by_update(state: &Path, prefix: &str, name: &str) -> Result<(), UpdateError> {
    remove_named(state, prefix, name).map_err(rollback_files)
}

/// Removes the folder `name` that a job made in the state folder `state` with `prefix`, with
/// whatever it holds, once neither it nor a folder above it is a link, counting one already gone
/// as removed.
pub(crate) fn remove_named(state: &Path, prefix: &str, name: &str) -> Result<(), FilesError> {
    match Staging::reopen(state, prefix, name) {
        Ok(staging) => remove_staging(staging),
        Err(FilesError::Io { source, .. }) if is_absent(&source) => Ok(()),
        Err(error) => Err(error),
    }
}

/// Removes the backup folder `aside` while it holds nothing but folders, counting one already
/// gone as removed. A file or a link left in it is the installation's and stays, kept for whoever
/// looks: it stops the rollback as [`UpdateError::Inconsistent`].
fn remove_backup(aside: &Path) -> Result<(), UpdateError> {
    no_links(aside).map_err(rollback_files)?;
    let mut folders = vec![aside.to_path_buf()];
    while let Some(folder) = folders.pop() {
        let io = |source: io::Error| UpdateError::Io {
            path: folder.clone(),
            source,
        };
        let entries = match fs::read_dir(&folder) {
            Ok(entries) => entries,
            Err(error) if is_absent(&error) && folder == aside => return Ok(()),
            Err(source) => return Err(io(source)),
        };
        for entry in entries {
            let entry = entry.map_err(io)?;
            if entry.file_type().map_err(io)?.is_dir() {
                folders.push(entry.path());
            } else {
                return Err(inconsistent(format!(
                    "the backup still holds {}",
                    entry.path().display()
                )));
            }
        }
    }
    remove_folder(aside).map_err(rollback_files)
}

/// Passes [`FaultPoint::UpdateRollback`], a failure there reported as one at `at`.
fn pass_rollback(faults: &dyn FaultPoints, at: &Path) -> Result<(), FilesError> {
    faults
        .pass(FaultPoint::UpdateRollback)
        .map_err(|source| FilesError::Io {
            path: at.to_path_buf(),
            source,
        })
}

/// Removes the folder `path` with whatever it holds, a link in it as the link alone, counting one
/// already gone as removed. A removal a scanner's hold refuses for a moment is tried again.
pub(crate) fn remove_folder(path: &Path) -> Result<(), FilesError> {
    match retry_locked(|| fs::remove_dir_all(path)) {
        Ok(()) => Ok(()),
        Err(error) if is_absent(&error) => Ok(()),
        Err(source) => Err(FilesError::Io {
            path: path.to_path_buf(),
            source,
        }),
    }
}

/// Makes the folder `path`, which a move needs: a new name, or an installed one moved aside into
/// the backup. A folder found there is taken as it is.
fn make_folder(path: &Path) -> Result<(), UpdateError> {
    match fs::create_dir(path) {
        Ok(()) => Ok(()),
        Err(_) if fs::symlink_metadata(path).is_ok_and(|entry| entry.is_dir()) => Ok(()),
        Err(source) => Err(UpdateError::Io {
            path: path.to_path_buf(),
            source,
        }),
    }
}

/// Renames `from` to `to` by a rename that never replaces what is at `to`, once neither `from`,
/// nor a folder above it, nor a folder above `to`, is a link.
fn checked_move(from: &Path, to: &Path) -> Result<(), UpdateError> {
    no_links(from).map_err(files_error)?;
    if let Some(folder) = to.parent() {
        no_links(folder).map_err(files_error)?;
    }
    rename_noreplace(from, to).map_err(|source| UpdateError::Io {
        path: to.to_path_buf(),
        source,
    })
}

/// Moves the installed file `name`, at `from`, aside to `to`, as [`checked_move`] moves it. One
/// gone from its place since it was hashed again, as a scanner may quarantine a file, is
/// [`UpdateError::OwnedFileChanged`].
fn moved_aside(from: &Path, to: &Path, name: &str) -> Result<(), UpdateError> {
    checked_move(from, to).map_err(|error| match error {
        UpdateError::Io { source, .. } if source.kind() == io::ErrorKind::NotFound => {
            UpdateError::OwnedFileChanged { name: name.into() }
        }
        other => other,
    })
}

/// The folders under the installation's top `root` that the names of `publish` need and that are
/// not there, each once, outermost first.
pub(super) fn folders_to_make(
    root: &Path,
    publish: &[RelPath],
) -> Result<Vec<String>, UpdateError> {
    let mut made = Vec::new();
    for folder in folders_of(publish) {
        let path = under(root, &folder);
        match fs::symlink_metadata(&path) {
            Ok(_) => {}
            Err(error) if is_absent(&error) => made.push(folder),
            Err(source) => return Err(UpdateError::Io { path, source }),
        }
    }
    Ok(made)
}

/// The folders the names `names` lie in, every folder above each of them, each once and outermost
/// first, as paths of names joined by `/`.
fn folders_of(names: &[RelPath]) -> Vec<String> {
    let mut folders: Vec<String> = Vec::new();
    for name in names {
        let components: Vec<&str> = name.components().collect();
        let mut folder = String::new();
        for component in &components[..components.len() - 1] {
            if !folder.is_empty() {
                folder.push('/');
            }
            folder.push_str(component);
            if !folders.contains(&folder) {
                folders.push(folder.clone());
            }
        }
    }
    folders
}

/// The folders that hold the folders `folders`, paths of names joined by `/` under a top that is
/// the empty path, each once, deepest first.
fn folders_above(folders: &[String]) -> Vec<String> {
    let mut above: Vec<String> = Vec::new();
    for folder in folders {
        let holder = folder.rsplit_once('/').map_or("", |(holder, _)| holder);
        if !above.iter().any(|known| known == holder) {
            above.push(holder.to_owned());
        }
    }
    above.sort_by_key(|folder| Reverse(folder.split('/').filter(|part| !part.is_empty()).count()));
    above
}

/// The folder `folder`, a path of names joined by `/`, under `top`; `top` itself for the empty
/// path.
fn under(top: &Path, folder: &str) -> PathBuf {
    folder
        .split('/')
        .filter(|part| !part.is_empty())
        .fold(top.to_path_buf(), |path, part| path.join(part))
}

/// What became of a retired launcher copy that no cleanup tried to remove: none was moved aside
/// when none was there, and otherwise it stays under `name`.
fn left_retired(launcher_missing: bool, name: String) -> RetiredCopy {
    if launcher_missing {
        RetiredCopy::NotMoved
    } else {
        RetiredCopy::Left { name }
    }
}

/// The notice of a cleanup that `error` stopped.
fn cleanup_left(error: &UpdateError) -> UpdateNotice {
    UpdateNotice::CleanupLeft {
        detail: error.to_string().into(),
    }
}

/// Whether the receipt `new` is in place as `folder`'s receipt, as after a write of it that
/// failed: read back as [`receipt_in_place`] reads it, and the same receipt.
pub(super) fn receipt_committed(new: &Receipt, folder: &InstallFolder) -> bool {
    receipt_in_place(folder).as_ref() == Some(new)
}

/// The receipt in `folder`'s receipt place, read back once a file is seen at its name, as the
/// installation's receipt is read; `None` for no file there, or one that cannot be read as a
/// receipt.
fn receipt_in_place(folder: &InstallFolder) -> Option<Receipt> {
    let path = folder.state_dir().join(RECEIPT_FILE);
    if !fs::symlink_metadata(&path).is_ok_and(|entry| entry.is_file()) {
        return None;
    }
    read_json_bounded(&path, MAX_RECEIPT_LEN).ok()
}

#[cfg(test)]
mod tests {
    use std::fs;
    use std::io;

    use gdl_files::{FilesError, PAYLOAD_NAMES, RelPath, retry_locked};
    use gdl_fixtures::{InstallFixture, RuntimeFiles};

    use super::{commit_receipt, folders_to_make, receipt_committed};
    use crate::folder::{InstallFolder, RECEIPT_FILE, STATE_DIR};
    use crate::receipt::Receipt;
    use crate::test_platform::this_platform;
    use crate::update::UpdateError;

    /// An installation of the standard runtime, with its receipt as the launcher reads it.
    fn installation() -> (tempfile::TempDir, InstallFixture, Receipt) {
        let dir = tempfile::tempdir().unwrap();
        let runtime = RuntimeFiles::standard(this_platform().as_str(), "1.0.0-beta");
        let fixture = InstallFixture::write(&dir.path().join("install"), runtime).unwrap();
        let receipt = serde_json::from_value(fixture.receipt()).unwrap();
        (dir, fixture, receipt)
    }

    /// A receipt write's failure, for the receipt in `folder`.
    fn write_failed(folder: &InstallFolder) -> FilesError {
        FilesError::Io {
            path: folder.state_dir().join(RECEIPT_FILE),
            source: io::Error::other("the write failed"),
        }
    }

    #[test]
    fn a_failed_write_is_judged_by_what_it_left() {
        let (_dir, fixture, old) = installation();
        let mut new = old.clone();
        new.version = "1.0.0-beta.1".to_owned();
        let path = fixture.root.join(STATE_DIR).join(RECEIPT_FILE);
        let folder = InstallFolder::at(&fixture.root).unwrap();

        // Refused before its rename: the installed receipt is read back.
        let refused = |_: &Receipt, folder: &InstallFolder| Err(write_failed(folder));
        match commit_receipt(&new, &folder, &refused) {
            Err(uncommitted) => {
                assert!(matches!(uncommitted.error, UpdateError::Files(_)));
                assert_eq!(uncommitted.found.as_deref(), Some(&old));
            }
            other => panic!("{other:?}"),
        }
        assert!(!receipt_committed(&new, &folder));
        assert!(receipt_committed(&old, &folder));

        // Failed after its rename: the new receipt is read back, and that is the commit.
        let renamed = |receipt: &Receipt, folder: &InstallFolder| {
            receipt.write(folder)?;
            Err(write_failed(folder))
        };
        assert!(commit_receipt(&new, &folder, &renamed).is_ok());
        assert!(receipt_committed(&new, &folder));
        assert!(!receipt_committed(&old, &folder));

        // Nothing in its place, what cannot be read, and a folder: none of them tells whether
        // the rename was made.
        let unreadable: [&dyn Fn(); 3] = [
            &|| retry_locked(|| fs::remove_file(&path)).unwrap(),
            &|| fs::write(&path, b"{").unwrap(),
            &|| {
                retry_locked(|| fs::remove_file(&path)).unwrap();
                fs::create_dir(&path).unwrap();
            },
        ];
        for (index, leave) in unreadable.into_iter().enumerate() {
            new.write(&folder).unwrap();
            let left = |_: &Receipt, folder: &InstallFolder| {
                leave();
                Err(write_failed(folder))
            };
            match commit_receipt(&new, &folder, &left) {
                Err(uncommitted) => assert!(uncommitted.found.is_none(), "{index}"),
                other => panic!("{index}: {other:?}"),
            }
            assert!(!receipt_committed(&new, &folder), "{index}");
        }
    }

    #[test]
    fn the_folders_a_publish_needs_are_measured_outermost_first() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path();
        fs::create_dir_all(root.join("shaders")).unwrap();
        let publish: Vec<RelPath> = [
            "VERSION",
            "data/text/de.json",
            "data/text/en.json",
            "licenses/a/b.txt",
            "shaders/new.spv",
        ]
        .iter()
        .map(|text| RelPath::parse(text, &PAYLOAD_NAMES).unwrap())
        .collect();
        assert_eq!(
            folders_to_make(root, &publish).unwrap(),
            ["data", "data/text", "licenses", "licenses/a"]
        );
        // Nothing is made in measuring.
        assert!(!root.join("data").exists());
    }
}
