//! Recovering a change to an expansion that a crash, a power cut or a kill stopped, from its
//! journal alone, under the installation's lock, for that expansion apart from the base game, its
//! updates and the other expansion: whatever stops it is its outcome, never the recovery's.
//!
//! Before anything moves, each name the journal moves is looked for in its places: what stood
//! under the name before the change, in the expansion's folder or in the retired folder it is put
//! aside into, and what the change puts in place, in the staging or in the expansion's folder. A
//! name found in both of its places, or in neither, leaves everything as it stands, but one that a
//! rollback took back into the staging and then removed with it, whether that removal finished or
//! stopped part-way, and the new receipt of an adoption, a check or a forget whose staging is gone
//! or holds nothing.
//! So do a name the change put in place that still stands in the expansion's folder once that
//! removal began, which is not the change's, and a receipt in the expansion's folder that is
//! neither the one the change put aside nor the journal's. Then:
//!
//! - an install or a repair staged is taken back: nothing moved, so its stagings and its journal
//!   go;
//! - one swapping whose receipt stands, or whose every move but the receipt's is made, is
//!   finished, the receipt moved into place where it was not; any other is taken back as the job
//!   takes a failure back, and so is one rolling back;
//! - a removal or a discard swapping is finished, each name still in the expansion's folder put
//!   aside; one rolling back is taken back;
//! - a switch is finished when only the name it renames to stands, and was never made when only
//!   the name it renames from does;
//! - a change of the receipt was never made while its staging holds the new receipt, and is
//!   finished once the expansion's folder holds it; one whose staging is gone, or stands holding
//!   nothing, is settled by the receipt the expansion's folder holds;
//! - a change committed is cleaned up after.
//!
//! A journal this launcher may change is completed whatever the layout of the receipt it
//! publishes: the moves it lists are of the launcher's own names, which its stamp lets this
//! launcher move, and a receipt of a later layout put in place is then read as a later launcher's,
//! closing that expansion alone.

use std::fs;
use std::io;
use std::path::{Path, PathBuf};

use gdl_extract::Expansion;
use gdl_files::{FilesError, is_absent, no_links, retry_locked};

use super::journal::{ExpansionChange, ExpansionJournal, ExpansionPhase, JournalFile};
use super::names::{EXPANSION_RECEIPT, OWNED_NAMES, retired_prefix, staging_prefix};
#[cfg(windows)]
use super::swap::IN_USE_ERRORS;
use super::swap::{Swap, holds_receipt, inconsistent, is_there};
use super::{ExpansionError, ExpansionRefusal};
use crate::faults::{FaultPoint, FaultPoints};
use crate::folder::InstallFolder;
use crate::recover::ExpansionRecovery;
use crate::update::remove_named;

/// Recovers the change to `expansion` that `journal`, read from the installation `folder`'s
/// journal folder and held to what a change to the expansion writes, records, passing the fault
/// points at `faults`, as the module says. What stops it is its outcome: a cleanup that stops once
/// the journal records the change committed, [`ExpansionRecovery::CleanupLeft`]; anything that
/// stops it before, the move to committed and its pass among it, [`ExpansionRecovery::Refused`],
/// with the journal left as far as the recovery got, whether the change stands yet or not, for the
/// next start to finish or take back.
pub(crate) fn recover_expansion(
    folder: &InstallFolder,
    expansion: Expansion,
    journal: ExpansionJournal,
    faults: &dyn FaultPoints,
) -> ExpansionRecovery {
    let root = folder.root();
    let state = folder.state_dir();
    let mut file = JournalFile::resume(&state, expansion, journal);
    let recovery = Recovery {
        swap: Swap::recovering(root, expansion, faults),
        folder: root.join(expansion.as_str()),
        state,
        expansion,
    };
    let recovered = recovery.recover(&mut file);
    recovered.unwrap_or_else(|error| refused(&file, error))
}

/// Where what stood under a name before a change stands, for a name the change puts aside.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Old {
    /// In the expansion's folder: not put aside yet, or put back.
    InFolder,
    /// In the change's retired folder.
    Aside,
}

/// Where what a change puts in place under a name stands, for a name the change publishes.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum New {
    /// In the change's staging: not put in place yet, or put back.
    Staged,
    /// In the expansion's folder.
    InFolder,
    /// Nowhere, once the change rolls back: its rollback took it back into the staging and then
    /// removed it with the staging, or with the part of the staging it removed before it stopped.
    Removed,
}

/// Where a name a change moves stands, as its recovery finds it before it moves anything.
#[derive(Debug)]
struct Placed {
    /// The name, one the launcher owns in the expansion's folder.
    name: &'static str,
    /// Where what stood under it before the change stands, when the change puts it aside.
    old: Option<Old>,
    /// Where what the change puts in place under it stands, when the change publishes it.
    new: Option<New>,
}

/// The recovery of one expansion's change in an installation, under its lock.
struct Recovery<'a> {
    /// The moves the recovery makes, through a swap of its own.
    swap: Swap<'a>,
    /// The expansion's folder.
    folder: PathBuf,
    /// The launcher's state folder.
    state: PathBuf,
    /// The expansion.
    expansion: Expansion,
}

impl Recovery<'_> {
    /// Finishes or takes back the change the journal `file` holds, as the module says.
    fn recover(&self, file: &mut JournalFile) -> Result<ExpansionRecovery, ExpansionError> {
        use ExpansionChange::{Adopt, Check, Discard, Forget, Install, Remove, Repair, Toggle};

        let (change, phase) = (file.journal().change, file.journal().phase);
        match (change, phase) {
            (_, ExpansionPhase::Committed) => Ok(self.cleaned(file, ExpansionRecovery::CleanedUp)),
            (Install | Repair, ExpansionPhase::Staged) => self.taken_back(file),
            (Install | Repair, ExpansionPhase::Swapping) => self.swapping(file),
            (Install | Repair | Remove | Discard, ExpansionPhase::RollingBack) => {
                no_links(&self.folder).map_err(ExpansionError::files)?;
                let placed = self.placed(file.journal())?;
                self.ready_to_take_back(file.journal(), &placed)?;
                self.taken_back(file)
            }
            (Remove | Discard, ExpansionPhase::Swapping) => self.retiring(file),
            (Toggle, ExpansionPhase::Swapping) => self.switched(file),
            (Adopt | Check | Forget, ExpansionPhase::Swapping) => self.receipt_changed(file),
            // A journal is read only at a phase its change reaches, so none comes here.
            (change, phase) => Err(inconsistent(format!(
                "a change of the kind {} never stands at {}",
                change.as_str(),
                phase.as_str()
            ))),
        }
    }

    /// Finishes the install or repair swapping that `file` records when its receipt stands, or
    /// when every move but the receipt's is made, by moving the receipt into place, followed by
    /// [`FaultPoint::ExpansionPublish`]; takes it back otherwise.
    fn swapping(&self, file: &mut JournalFile) -> Result<ExpansionRecovery, ExpansionError> {
        if self.swap.receipt_landed(file.journal()) {
            return self.committed(file);
        }
        no_links(&self.folder).map_err(ExpansionError::files)?;
        let journal = file.journal().clone();
        let placed = self.placed(&journal)?;
        // The receipt did not land, so a receipt in its place with none in the staging is
        // another's.
        let receipt = placed
            .iter()
            .find(|place| place.name == EXPANSION_RECEIPT && place.new == Some(New::InFolder));
        if receipt.is_some() {
            return Err(inconsistent(format!(
                "the {EXPANSION_RECEIPT} in the expansion's folder is not the journal's, which the \
                 staging no longer holds"
            )));
        }
        if self.every_move_but_the_receipts(&journal, &placed)
            && let Some(staging) = &journal.staging
        {
            self.swap.checked_move(
                &self.state.join(staging).join(EXPANSION_RECEIPT),
                &self.folder.join(EXPANSION_RECEIPT),
            )?;
            self.swap.pass(FaultPoint::ExpansionPublish)?;
            return self.committed(file);
        }
        self.ready_to_take_back(&journal, &placed)?;
        self.taken_back(file)
    }

    /// Whether every move the swapping install or repair of `journal` lists but its receipt's is
    /// made, as `placed` found its names: every name put aside in the retired folder, the
    /// expansion's folder there when the change made it, every name put in place but the receipt
    /// in the expansion's folder, and the receipt still in the staging.
    fn every_move_but_the_receipts(&self, journal: &ExpansionJournal, placed: &[Placed]) -> bool {
        let moved = placed.iter().all(|place| {
            let published = if place.name == EXPANSION_RECEIPT {
                New::Staged
            } else {
                New::InFolder
            };
            place.old.is_none_or(|old| old == Old::Aside)
                && place.new.is_none_or(|new| new == published)
        });
        moved && (!journal.made_folder || is_folder(&self.folder))
    }

    /// Finishes the removal or discard that `file` records: each name it puts aside that still
    /// stands in the expansion's folder moved into its retired folder, in the order the journal
    /// lists them, each followed by [`FaultPoint::ExpansionRetire`]; then the journal committed and
    /// the cleanup.
    fn retiring(&self, file: &mut JournalFile) -> Result<ExpansionRecovery, ExpansionError> {
        no_links(&self.folder).map_err(ExpansionError::files)?;
        let journal = file.journal().clone();
        let placed = self.placed(&journal)?;
        let standing: Vec<&str> = journal
            .retire
            .iter()
            .map(String::as_str)
            .filter(|name| {
                placed
                    .iter()
                    .any(|place| place.name == *name && place.old == Some(Old::InFolder))
            })
            .collect();
        if !standing.is_empty() {
            let retired = journal
                .retired
                .as_ref()
                .map(|name| self.state.join(name))
                .filter(|retired| is_folder(retired));
            let Some(retired) = retired else {
                return Err(inconsistent(format!(
                    "{} stands in the expansion's folder, and the retired folder it goes into is \
                     gone",
                    standing.join(", ")
                )));
            };
            for name in standing {
                self.swap
                    .checked_move(&self.folder.join(name), &retired.join(name))?;
                self.swap.pass(FaultPoint::ExpansionRetire)?;
            }
        }
        self.committed(file)
    }

    /// Settles the switch that `file` records by which of its two names stands: the name it
    /// renames to alone, a switch made, [`ExpansionRecovery::Finished`]; the name it renames from
    /// alone, one never made, [`ExpansionRecovery::RolledBack`]. Either way only its journal goes,
    /// followed by [`FaultPoint::ExpansionCleanup`] or [`FaultPoint::ExpansionRollback`].
    fn switched(&self, file: &JournalFile) -> Result<ExpansionRecovery, ExpansionError> {
        no_links(&self.folder).map_err(ExpansionError::files)?;
        let journal = file.journal();
        let ([from], [to]) = (journal.retire.as_slice(), journal.publish.as_slice()) else {
            return Err(inconsistent(
                "a switch renames one name to one other".to_owned(),
            ));
        };
        let made = match (
            is_there(&self.folder.join(from))?,
            is_there(&self.folder.join(to))?,
        ) {
            (true, false) => false,
            (false, true) => true,
            (true, true) => {
                return Err(inconsistent(format!(
                    "both {from} and {to} stand in the expansion's folder"
                )));
            }
            (false, false) => {
                return Err(inconsistent(format!(
                    "neither {from} nor {to} stands in the expansion's folder"
                )));
            }
        };
        file.remove().map_err(ExpansionError::files)?;
        self.settled(made, &self.state)
    }

    /// Settles the change of the receipt that `file` records: one whose staging still holds the
    /// new receipt was never made, [`ExpansionRecovery::RolledBack`]; one whose receipt the
    /// expansion's folder holds is made, [`ExpansionRecovery::Finished`]. One whose staging is
    /// gone whole, or stands holding nothing, was settled up to its journal, since its staging
    /// goes only once the receipt's one move was made or given up, and its receipt, all it held,
    /// goes before the folder: the receipt the expansion's folder holds tells which. A staging
    /// that holds anything else, while the expansion's folder does not hold the journal's
    /// receipt, is not the change's to settle. Either way its staging and then its journal go,
    /// each followed by [`FaultPoint::ExpansionRollback`] or [`FaultPoint::ExpansionCleanup`].
    fn receipt_changed(&self, file: &JournalFile) -> Result<ExpansionRecovery, ExpansionError> {
        let journal = file.journal();
        let Some(name) = journal.staging.as_deref() else {
            return Err(inconsistent(
                "a change of the receipt names the staging it publishes from".to_owned(),
            ));
        };
        let staging = self.state.join(name);
        let staged = is_there(&staging.join(EXPANSION_RECEIPT))?;
        let receipt = self.folder.join(EXPANSION_RECEIPT);
        let made = !staged && holds_receipt(&receipt, journal.receipt.as_ref());
        if !staged && !made && holds_anything(&staging)? {
            return Err(inconsistent(format!(
                "{EXPANSION_RECEIPT} stands neither in the staging, which holds what the change \
                 never staged, nor, as the journal's, in the expansion's folder"
            )));
        }
        remove_named(&self.state, staging_prefix(self.expansion), name)
            .map_err(ExpansionError::files)?;
        self.settled(made, &staging)?;
        file.remove().map_err(ExpansionError::files)?;
        self.settled(made, &self.state)
    }

    /// Passes the point of a step of settling a change of one move once `at` changed: the
    /// cleanup's when the change was `made`, [`ExpansionRecovery::Finished`]; the rollback's when
    /// it was not, [`ExpansionRecovery::RolledBack`].
    fn settled(&self, made: bool, at: &Path) -> Result<ExpansionRecovery, ExpansionError> {
        if made {
            self.swap.pass(FaultPoint::ExpansionCleanup)?;
            Ok(ExpansionRecovery::Finished)
        } else {
            self.swap.rolled_back(at)?;
            Ok(ExpansionRecovery::RolledBack { kept: Vec::new() })
        }
    }

    /// Moves the journal `file` holds to committed, followed by [`FaultPoint::ExpansionCommit`],
    /// and cleans up after the change it records, which stands: [`ExpansionRecovery::Finished`].
    fn committed(&self, file: &mut JournalFile) -> Result<ExpansionRecovery, ExpansionError> {
        file.committed()?;
        self.swap.pass(FaultPoint::ExpansionCommit)?;
        Ok(self.cleaned(file, ExpansionRecovery::Finished))
    }

    /// Takes back the change the journal `file` holds as the job takes a failure back, from
    /// wherever it stopped.
    fn taken_back(&self, file: &mut JournalFile) -> Result<ExpansionRecovery, ExpansionError> {
        let taken = self.swap.roll_back(file)?;
        Ok(ExpansionRecovery::RolledBack { kept: taken.kept })
    }

    /// `done` once the cleanup after the change the journal `file` holds, which stands, finished;
    /// [`ExpansionRecovery::CleanupLeft`] when it stopped, its journal kept for the next start.
    fn cleaned(&self, file: &JournalFile, done: ExpansionRecovery) -> ExpansionRecovery {
        match self.clean_up(file) {
            Ok(()) => done,
            Err(error) => ExpansionRecovery::CleanupLeft {
                detail: error.to_string().into(),
            },
        }
    }

    /// Cleans up after the change the journal `file` holds, which stands: its retired folder
    /// removed with what it holds, then its staging, then for a removal the expansion's folder
    /// while it holds nothing, then the journal with its pending file, each followed by
    /// [`FaultPoint::ExpansionCleanup`]. The first failure stops it, what is left kept with the
    /// journal for the next start.
    fn clean_up(&self, file: &JournalFile) -> Result<(), ExpansionError> {
        let journal = file.journal();
        let named = [
            (journal.retired.as_deref(), retired_prefix(self.expansion)),
            (journal.staging.as_deref(), staging_prefix(self.expansion)),
        ];
        for (name, prefix) in named {
            if let Some(name) = name {
                remove_named(&self.state, prefix, name).map_err(ExpansionError::files)?;
                self.swap.pass(FaultPoint::ExpansionCleanup)?;
            }
        }
        if journal.change == ExpansionChange::Remove {
            remove_emptied_folder(&self.folder)?;
            self.swap.pass(FaultPoint::ExpansionCleanup)?;
        }
        file.remove().map_err(ExpansionError::files)?;
        self.swap.pass(FaultPoint::ExpansionCleanup)
    }

    /// Refuses to take back the change of `journal`, its names placed as `placed` says, when a name
    /// it put in place stands in the expansion's folder and the staging it is to go back into is
    /// gone, or is being removed, before anything is moved. A rollback takes every such name back
    /// into the staging before it removes the staging, so one that stands there once that removal
    /// began is not the change's to take.
    fn ready_to_take_back(
        &self,
        journal: &ExpansionJournal,
        placed: &[Placed],
    ) -> Result<(), ExpansionError> {
        let Some(place) = placed.iter().find(|place| place.new == Some(New::InFolder)) else {
            return Ok(());
        };
        let staging = journal.staging.as_ref().map(|name| self.state.join(name));
        let removing = placed.iter().any(|place| place.new == Some(New::Removed));
        if !removing && staging.is_some_and(|staging| is_folder(&staging)) {
            Ok(())
        } else {
            Err(inconsistent(format!(
                "{} stands in the expansion's folder, and the staging it came from is gone or \
                 being removed",
                place.name
            )))
        }
    }

    /// Where each name the install, repair, removal or discard of `journal` moves stands, in the
    /// order of the launcher's names, each looked at without following a link. Under a name in
    /// the expansion's folder stands what stood there before the change until it is put aside,
    /// and what the change puts in place once it is. A name found in both of its places, or in
    /// neither, is [`ExpansionError::Inconsistent`], but for a name the change puts in place once
    /// it rolls back, [`New::Removed`]: the rollback moves every such name back into the staging
    /// before it removes the staging, so one that stands nowhere went with it, whether that
    /// removal finished or stopped part-way, as one that a held file or a crash stops leaves it.
    fn placed(&self, journal: &ExpansionJournal) -> Result<Vec<Placed>, ExpansionError> {
        let staging = journal.staging.as_ref().map(|name| self.state.join(name));
        let retired = journal.retired.as_ref().map(|name| self.state.join(name));
        let rolling_back = journal.phase == ExpansionPhase::RollingBack;
        let mut placed = Vec::new();
        for name in OWNED_NAMES {
            let retires = journal.retire.iter().any(|listed| listed == name);
            let publishes = journal.publish.iter().any(|listed| listed == name);
            if !retires && !publishes {
                continue;
            }
            let in_folder = is_there(&self.folder.join(name))?;
            let aside = match &retired {
                Some(retired) if retires => is_there(&retired.join(name))?,
                _ => false,
            };
            let staged = match &staging {
                Some(staging) if publishes => is_there(&staging.join(name))?,
                _ => false,
            };
            let old = match (retires, aside, in_folder) {
                (false, _, _) => None,
                (true, true, true) if !publishes => return Err(both(name, "retired folder")),
                (true, true, _) => Some(Old::Aside),
                (true, false, true) => Some(Old::InFolder),
                (true, false, false) => return Err(neither(name, "retired folder")),
            };
            let new_in_folder = in_folder && (!retires || aside);
            let new = match (publishes, staged, new_in_folder) {
                (false, _, _) => None,
                (true, true, false) => Some(New::Staged),
                (true, false, true) => Some(New::InFolder),
                (true, true, true) => return Err(both(name, "staging")),
                (true, false, false) if rolling_back => Some(New::Removed),
                (true, false, false) => return Err(neither(name, "staging")),
            };
            placed.push(Placed { name, old, new });
        }
        Ok(placed)
    }
}

/// The recovery's outcome for `error`, which stopped it before the change of the journal `file`
/// stood: the journal left as far as the recovery got, for the expansion alone, as a journal that
/// does not match what the folder holds, a place a move of the recovery's found taken among it,
/// since the name then stands in both its places; as Windows' refusal of a move or a removal for
/// another program's hold or the folder's permissions; or as any other refusal or a link met.
fn refused(file: &JournalFile, error: ExpansionError) -> ExpansionRecovery {
    let refusal = match &error {
        ExpansionError::Inconsistent { .. } | ExpansionError::Taken { .. } => {
            ExpansionRefusal::Inconsistent
        }
        error if in_use(error) => ExpansionRefusal::InUse,
        _ => ExpansionRefusal::Failed,
    };
    let what = match error {
        ExpansionError::Inconsistent { detail } => detail.into_string(),
        other => other.to_string(),
    };
    ExpansionRecovery::Refused {
        refusal,
        detail: format!("{}: {what}", file.path().display()).into(),
    }
}

/// Whether `error` is Windows' refusal of a move or a removal for another program's hold on a
/// file, or for the folder's permissions, once [`retry_locked`] has waited.
fn in_use(error: &ExpansionError) -> bool {
    match error {
        ExpansionError::InUse { .. } => true,
        ExpansionError::Io { source, .. }
        | ExpansionError::Files(FilesError::Io { source, .. }) => held(source),
        _ => false,
    }
}

/// Whether the system answered `source` for another program's hold on a file, or for the
/// folder's permissions: on Windows, access denied or a sharing violation.
#[cfg(windows)]
fn held(source: &io::Error) -> bool {
    source
        .raw_os_error()
        .is_some_and(|code| IN_USE_ERRORS.contains(&code))
}

/// Whether the system answered `source` for another program's hold on a file: never on a system
/// whose renames and removals no such hold refuses.
#[cfg(not(windows))]
fn held(_: &io::Error) -> bool {
    false
}

/// Removes the expansion's folder at `folder` once a removal took the launcher's names out of it,
/// while it is a folder that holds nothing, counting one already gone as removed. One that holds
/// anything, the player's names, stays, as does anything at its name that is no folder.
pub(super) fn remove_emptied_folder(folder: &Path) -> Result<(), ExpansionError> {
    let io = |source| ExpansionError::io(folder, source);
    match fs::symlink_metadata(folder) {
        Ok(entry) if entry.is_dir() => {
            if fs::read_dir(folder).map_err(io)?.next().is_some() {
                return Ok(());
            }
            match retry_locked(|| fs::remove_dir(folder)) {
                Ok(()) => Ok(()),
                Err(error) if is_absent(&error) => Ok(()),
                Err(source) => Err(io(source)),
            }
        }
        Ok(_) => Ok(()),
        Err(error) if is_absent(&error) => Ok(()),
        Err(source) => Err(io(source)),
    }
}

/// Whether a folder, and no link, is at `path`.
fn is_folder(path: &Path) -> bool {
    fs::symlink_metadata(path).is_ok_and(|entry| entry.is_dir())
}

/// Whether anything stands at `path` but a folder that holds nothing, looked at without following
/// a link: an entry in such a folder, or anything else at its name.
fn holds_anything(path: &Path) -> Result<bool, ExpansionError> {
    let io = |source| ExpansionError::io(path, source);
    match fs::symlink_metadata(path) {
        Ok(entry) if entry.is_dir() => Ok(fs::read_dir(path).map_err(io)?.next().is_some()),
        Ok(_) => Ok(true),
        Err(error) if is_absent(&error) => Ok(false),
        Err(source) => Err(io(source)),
    }
}

/// The refusal to go on for `name`, found both in the expansion's folder and in the `other` place
/// it moves to or from.
fn both(name: &str, other: &str) -> ExpansionError {
    inconsistent(format!(
        "{name} stands both in the expansion's folder and in the {other}"
    ))
}

/// The refusal to go on for `name`, found neither in the expansion's folder nor in the `other`
/// place it moves to or from.
fn neither(name: &str, other: &str) -> ExpansionError {
    inconsistent(format!(
        "{name} stands neither in the expansion's folder nor in the {other}"
    ))
}

#[cfg(test)]
mod tests {
    use std::collections::BTreeMap;
    use std::fs;
    use std::io;
    use std::path::{Path, PathBuf};

    use gdl_extract::Expansion;
    use gdl_files::{Cancel, FilesError, Job, NoProgress};
    use gdl_fixtures::{link_folder, tree_entries};

    use super::refused;
    use crate::expansions::install::install_with;
    use crate::expansions::install::tests::{Dumps, FOLDERS, receipt_bytes, standing_in};
    use crate::expansions::journal::tests::{journal_bytes, running, shaped, write_journal};
    use crate::expansions::journal::{ExpansionJournal, JournalFile};
    use crate::expansions::settings::ExpansionSettings;
    use crate::expansions::status::tests::{install as lay_out, installation, receipt_at};
    use crate::expansions::tests::staged_install_left;
    use crate::expansions::{
        EXPANSION_RECEIPT, EXTRACTED, EXTRACTED_OFF, ExpansionChange, ExpansionError,
        ExpansionPhase, ExpansionReceipt, ExpansionRefusal, ExpansionState, StatusReason, TreeName,
        journal_name, status,
    };
    use crate::faults::{FailAt, FaultPoint, FaultPoints, NoFaults};
    use crate::folder::{JOURNAL_DIR, LOCK_FILE, STATE_DIR};
    use crate::install::{Changes, Unrecorded};
    use crate::recover::{ExpansionRecovery, Recovered, recover_with};
    use crate::update::UpdateSettings;

    /// The expansion most of the tests recover a change to.
    const N64: Expansion = Expansion::N64;

    /// What the tests put in place under a tree's name: a file of their own.
    const NEW_FILE: &str = "new.bin";

    /// What a test does to the installation at the root it is given, beside the change whose
    /// journal it is given.
    type LaidOut<'a> = &'a dyn Fn(&Path, &ExpansionJournal);

    /// What a test makes of the receipt a journal publishes.
    type Made<'a> = &'a dyn Fn(&mut ExpansionReceipt);

    /// What was taken back.
    fn rolled_back() -> ExpansionRecovery {
        ExpansionRecovery::RolledBack { kept: Vec::new() }
    }

    /// Recovers the installation at `root` as the next start does, the game closed, passing the
    /// fault points at `faults`.
    fn recovered_with(root: &Path, faults: &dyn FaultPoints) -> Recovered {
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        let settings = UpdateSettings {
            faults,
            ..standing_in(&NoFaults, &FOLDERS).recovery
        };
        recover_with(root, &running(), &mut Unrecorded, &job, &settings).unwrap()
    }

    /// What recovering the installation at `root` as the next start does made of the change to
    /// `expansion` left there.
    fn recovered(root: &Path, expansion: Expansion) -> ExpansionRecovery {
        recovered_with(root, &NoFaults).of(expansion).clone()
    }

    /// The journal of the change of the kind `change` to `expansion`, as its tests' journals are
    /// shaped, at `phase`.
    fn journal_at(
        change: ExpansionChange,
        expansion: Expansion,
        phase: ExpansionPhase,
    ) -> ExpansionJournal {
        ExpansionJournal {
            phase,
            ..shaped(change, expansion)
        }
    }

    /// Writes `journal` as `expansion`'s journal in the installation at `root`.
    fn write(root: &Path, expansion: Expansion, journal: &ExpansionJournal) {
        write_journal(root, expansion, &journal_bytes(journal));
    }

    /// The path of `expansion`'s journal in the installation at `root`.
    fn journal_path(root: &Path, expansion: Expansion) -> PathBuf {
        root.join(STATE_DIR)
            .join(JOURNAL_DIR)
            .join(journal_name(expansion))
    }

    /// The staging `journal` names in the installation at `root`.
    fn staging_of(root: &Path, journal: &ExpansionJournal) -> PathBuf {
        root.join(STATE_DIR)
            .join(journal.staging.as_deref().unwrap())
    }

    /// The retired folder `journal` names in the installation at `root`.
    fn retired_of(root: &Path, journal: &ExpansionJournal) -> PathBuf {
        root.join(STATE_DIR)
            .join(journal.retired.as_deref().unwrap())
    }

    /// The folder of `expansion` in the installation at `root`.
    fn folder_of(root: &Path, expansion: Expansion) -> PathBuf {
        root.join(expansion.as_str())
    }

    /// Stages in the staging `journal` names in the installation at `root` what its change puts in
    /// place: a tree under the name it publishes, holding a file of the test's own, then its
    /// receipt.
    fn stage(root: &Path, journal: &ExpansionJournal) {
        let staging = staging_of(root, journal);
        let tree = journal
            .publish
            .iter()
            .find(|name| *name != EXPANSION_RECEIPT);
        if let Some(tree) = tree {
            fs::create_dir_all(staging.join(tree)).unwrap();
            fs::write(staging.join(tree).join(NEW_FILE), b"new").unwrap();
        }
        fs::create_dir_all(&staging).unwrap();
        let receipt = journal.receipt.as_ref().unwrap();
        fs::write(staging.join(EXPANSION_RECEIPT), receipt_bytes(receipt)).unwrap();
    }

    /// Moves `name` from `from` to `to`, as a change's move does.
    fn moved(from: &Path, to: &Path, name: &str) {
        fs::rename(from.join(name), to.join(name)).unwrap();
    }

    /// Every entry under `folder`, or nothing when it is not there.
    fn entries(folder: &Path) -> BTreeMap<String, Option<String>> {
        if folder.exists() {
            tree_entries(folder)
        } else {
            BTreeMap::new()
        }
    }

    /// Every entry of the installation at `root` but the lock, which a change makes where it is
    /// not there.
    fn whole(root: &Path) -> BTreeMap<String, Option<String>> {
        let mut entries = tree_entries(root);
        entries.remove(&format!("{STATE_DIR}/{LOCK_FILE}"));
        entries
    }

    /// The names in the launcher's state folder of the installation at `root` that a change to an
    /// expansion makes: its stagings, its retired folders and its journals.
    fn leftovers(root: &Path) -> Vec<String> {
        let state = root.join(STATE_DIR);
        let mut names: Vec<String> = fs::read_dir(&state)
            .unwrap()
            .map(|entry| entry.unwrap().file_name().into_string().unwrap())
            .filter(|name| name.starts_with("stage-") || name.starts_with("retired-"))
            .collect();
        if let Ok(journals) = fs::read_dir(state.join(JOURNAL_DIR)) {
            names.extend(journals.map(|entry| {
                let name = entry.unwrap().file_name().into_string().unwrap();
                format!("{JOURNAL_DIR}/{name}")
            }));
        }
        names.sort();
        names
    }

    /// Holds `recovery` to have left the N64 change whose journal in the installation at `root`
    /// held `journal` as inconsistent, with the journal as it was.
    #[track_caller]
    fn left_inconsistent(recovery: &ExpansionRecovery, root: &Path, journal: &ExpansionJournal) {
        match recovery {
            ExpansionRecovery::Refused { refusal, detail } => {
                assert_eq!(*refusal, ExpansionRefusal::Inconsistent, "{detail}");
                assert!(detail.contains(journal_name(N64)), "{detail}");
            }
            other => panic!("{other:?}"),
        }
        assert_eq!(
            fs::read(journal_path(root, N64)).unwrap(),
            journal_bytes(journal)
        );
    }

    #[test]
    fn an_install_is_taken_back_until_every_move_but_its_receipts_is_made() {
        // Nothing moved, and the expansion's folder made alone: taken back, the folder with it.
        for made_folder in [false, true] {
            let (_dir, root) = installation();
            let journal = journal_at(ExpansionChange::Install, N64, ExpansionPhase::Swapping);
            stage(&root, &journal);
            if made_folder {
                fs::create_dir(folder_of(&root, N64)).unwrap();
            }
            write(&root, N64, &journal);
            assert_eq!(recovered(&root, N64), rolled_back(), "{made_folder}");
            assert!(!folder_of(&root, N64).exists(), "{made_folder}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{made_folder}");
        }
        // The tree moved, or the receipt too: finished, the receipt moved where it was not.
        for receipt_moved in [false, true] {
            let (_dir, root) = installation();
            let journal = journal_at(ExpansionChange::Install, N64, ExpansionPhase::Swapping);
            stage(&root, &journal);
            let staging = staging_of(&root, &journal);
            let folder = folder_of(&root, N64);
            fs::create_dir(&folder).unwrap();
            moved(&staging, &folder, EXTRACTED);
            if receipt_moved {
                moved(&staging, &folder, EXPANSION_RECEIPT);
            }
            write(&root, N64, &journal);
            let recovery = recovered(&root, N64);
            assert_eq!(recovery, ExpansionRecovery::Finished, "{receipt_moved}");
            assert_eq!(
                fs::read(folder.join(EXTRACTED).join(NEW_FILE)).unwrap(),
                b"new"
            );
            assert_eq!(
                fs::read(folder.join(EXPANSION_RECEIPT)).unwrap(),
                receipt_bytes(journal.receipt.as_ref().unwrap())
            );
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{receipt_moved}");
        }
    }

    #[test]
    fn a_name_in_both_places_or_neither_leaves_the_journal() {
        // The tree in the staging and in the expansion's folder; in neither; and a receipt in the
        // expansion's folder that is not the journal's, with none in the staging.
        let both = |root: &Path, _: &ExpansionJournal| {
            let tree = folder_of(root, N64).join(EXTRACTED);
            fs::create_dir_all(&tree).unwrap();
            fs::write(tree.join("other.bin"), b"another's").unwrap();
        };
        let neither = |root: &Path, journal: &ExpansionJournal| {
            fs::create_dir(folder_of(root, N64)).unwrap();
            fs::remove_dir_all(staging_of(root, journal).join(EXTRACTED)).unwrap();
        };
        let another_receipt = |root: &Path, journal: &ExpansionJournal| {
            let staging = staging_of(root, journal);
            let folder = folder_of(root, N64);
            fs::create_dir(&folder).unwrap();
            moved(&staging, &folder, EXTRACTED);
            fs::remove_file(staging.join(EXPANSION_RECEIPT)).unwrap();
            fs::write(folder.join(EXPANSION_RECEIPT), b"{}").unwrap();
        };
        let cases: [(&str, LaidOut<'_>); 3] = [
            ("both", &both),
            ("neither", &neither),
            ("another receipt", &another_receipt),
        ];
        for (what, lay) in cases {
            let (_dir, root) = installation();
            let journal = journal_at(ExpansionChange::Install, N64, ExpansionPhase::Swapping);
            stage(&root, &journal);
            lay(&root, &journal);
            write(&root, N64, &journal);
            let staging = entries(&staging_of(&root, &journal));
            let folder = entries(&folder_of(&root, N64));
            let recovery = recovered(&root, N64);
            left_inconsistent(&recovery, &root, &journal);
            assert_eq!(entries(&staging_of(&root, &journal)), staging, "{what}");
            assert_eq!(entries(&folder_of(&root, N64)), folder, "{what}");
        }
    }

    #[test]
    fn a_repair_is_taken_back_or_finished_from_where_it_stopped() {
        // Each step a repair of a tree that is on and its receipt reaches before its receipt's
        // move, and the rollback's step back from the last of them.
        let steps: [(&str, ExpansionPhase, usize, bool); 5] = [
            ("nothing moved", ExpansionPhase::Swapping, 0, false),
            ("the old tree aside", ExpansionPhase::Swapping, 1, false),
            ("both aside", ExpansionPhase::Swapping, 2, false),
            ("the new tree in place", ExpansionPhase::Swapping, 2, true),
            ("the new tree back", ExpansionPhase::RollingBack, 2, false),
        ];
        for (what, phase, aside, new_in_place) in steps {
            let (_dir, root) = installation();
            lay_out(&root, N64, TreeName::On);
            let folder = folder_of(&root, N64);
            let before = entries(&folder);
            let journal = journal_at(ExpansionChange::Repair, N64, phase);
            stage(&root, &journal);
            let retired = retired_of(&root, &journal);
            fs::create_dir(&retired).unwrap();
            for name in journal.retire.iter().take(aside) {
                moved(&folder, &retired, name);
            }
            if new_in_place {
                moved(&staging_of(&root, &journal), &folder, EXTRACTED);
            }
            write(&root, N64, &journal);
            let recovery = recovered(&root, N64);
            if new_in_place {
                assert_eq!(recovery, ExpansionRecovery::Finished, "{what}");
                assert_eq!(
                    fs::read(folder.join(EXTRACTED).join(NEW_FILE)).unwrap(),
                    b"new",
                    "{what}"
                );
                assert_eq!(
                    fs::read(receipt_at(&root, N64)).unwrap(),
                    receipt_bytes(journal.receipt.as_ref().unwrap()),
                    "{what}"
                );
            } else {
                assert_eq!(recovery, rolled_back(), "{what}");
                assert_eq!(entries(&folder), before, "{what}");
            }
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{what}");
        }
    }

    #[test]
    fn a_removal_or_a_discard_is_finished_and_a_put_back_continued() {
        // A removal from before its first move, and from after it beside a file of the player's,
        // which stays with the expansion's folder.
        for (aside, notes) in [(0, false), (1, true)] {
            let (_dir, root) = installation();
            lay_out(&root, N64, TreeName::On);
            let folder = folder_of(&root, N64);
            if notes {
                fs::write(folder.join("notes.txt"), b"the player's").unwrap();
            }
            let journal = journal_at(ExpansionChange::Remove, N64, ExpansionPhase::Swapping);
            let retired = retired_of(&root, &journal);
            fs::create_dir(&retired).unwrap();
            for name in journal.retire.iter().take(aside) {
                moved(&folder, &retired, name);
            }
            write(&root, N64, &journal);
            assert_eq!(recovered(&root, N64), ExpansionRecovery::Finished);
            if notes {
                assert_eq!(
                    entries(&folder).into_keys().collect::<Vec<_>>(),
                    ["notes.txt"]
                );
            } else {
                assert!(!folder.exists());
            }
            assert_eq!(leftovers(&root), Vec::<String>::new());
        }
        // A removal whose put-back stopped once the receipt went back: the tree follows it.
        let (_dir, root) = installation();
        lay_out(&root, N64, TreeName::On);
        let folder = folder_of(&root, N64);
        let before = entries(&folder);
        let journal = journal_at(ExpansionChange::Remove, N64, ExpansionPhase::RollingBack);
        let retired = retired_of(&root, &journal);
        fs::create_dir(&retired).unwrap();
        moved(&folder, &retired, EXTRACTED);
        write(&root, N64, &journal);
        assert_eq!(recovered(&root, N64), rolled_back());
        assert_eq!(entries(&folder), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
        // A discard of the tree that is off leaves the one that is on and its receipt.
        let (_dir, root) = installation();
        lay_out(&root, N64, TreeName::On);
        let folder = folder_of(&root, N64);
        let kept = entries(&folder);
        fs::create_dir(folder.join(EXTRACTED_OFF)).unwrap();
        fs::write(folder.join(EXTRACTED_OFF).join("old.bin"), b"old").unwrap();
        let journal = journal_at(ExpansionChange::Discard, N64, ExpansionPhase::Swapping);
        fs::create_dir(retired_of(&root, &journal)).unwrap();
        write(&root, N64, &journal);
        assert_eq!(recovered(&root, N64), ExpansionRecovery::Finished);
        assert_eq!(entries(&folder), kept);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_recovery_stopped_part_way_is_finished_by_the_next() {
        // A removal's recovery stops once it has put the tree aside: the journal stays where it
        // was, naming every move, and the next start finishes the removal.
        let (_dir, root) = installation();
        lay_out(&root, N64, TreeName::On);
        let folder = folder_of(&root, N64);
        let journal = journal_at(ExpansionChange::Remove, N64, ExpansionPhase::Swapping);
        let retired = retired_of(&root, &journal);
        fs::create_dir(&retired).unwrap();
        write(&root, N64, &journal);
        let stop = FailAt::new(FaultPoint::ExpansionRetire, 1);
        match recovered_with(&root, &stop).n64 {
            ExpansionRecovery::Refused { refusal, detail } => {
                assert_eq!(refusal, ExpansionRefusal::Failed, "{detail}");
            }
            other => panic!("{other:?}"),
        }
        assert_eq!(
            fs::read(journal_path(&root, N64)).unwrap(),
            journal_bytes(&journal)
        );
        assert!(retired.join(EXTRACTED).is_dir());
        assert!(folder.join(EXPANSION_RECEIPT).is_file());
        assert_eq!(recovered(&root, N64), ExpansionRecovery::Finished);
        assert!(!folder.exists());
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_rollback_stopped_once_its_staging_went_is_finished_by_the_next() {
        // A repair's rollback put the old tree back and removed the staging, with the new tree
        // and receipt it had taken back into it, and stopped there, its retired folder still
        // there or gone too: the next start finishes taking it back.
        for retired_left in [true, false] {
            let (_dir, root) = installation();
            lay_out(&root, N64, TreeName::On);
            let folder = folder_of(&root, N64);
            let before = entries(&folder);
            let journal = journal_at(ExpansionChange::Repair, N64, ExpansionPhase::RollingBack);
            if retired_left {
                fs::create_dir(retired_of(&root, &journal)).unwrap();
            }
            write(&root, N64, &journal);
            assert_eq!(recovered(&root, N64), rolled_back(), "{retired_left}");
            assert_eq!(entries(&folder), before, "{retired_left}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{retired_left}");
        }
        // An install's, once it removed the expansion's folder it made, too.
        let (_dir, root) = installation();
        let journal = journal_at(ExpansionChange::Install, N64, ExpansionPhase::RollingBack);
        write(&root, N64, &journal);
        assert_eq!(recovered(&root, N64), rolled_back());
        assert!(!folder_of(&root, N64).exists());
        assert_eq!(leftovers(&root), Vec::<String>::new());
        // A tree standing where the install put it, its staging gone, has nowhere to go back to.
        let (_dir, root) = installation();
        let tree = folder_of(&root, N64).join(EXTRACTED);
        fs::create_dir_all(&tree).unwrap();
        fs::write(tree.join(NEW_FILE), b"new").unwrap();
        write(&root, N64, &journal);
        let folder = entries(&folder_of(&root, N64));
        let recovery = recovered(&root, N64);
        left_inconsistent(&recovery, &root, &journal);
        assert_eq!(entries(&folder_of(&root, N64)), folder);
    }

    /// What a rollback that stopped part-way through removing its staging left in it.
    #[derive(Clone, Copy, Debug)]
    enum PartLeft {
        /// The tree, the receipt gone before it.
        Tree,
        /// The receipt, the tree gone before it.
        Receipt,
        /// Nothing but the staging folder itself.
        Nothing,
    }

    /// Removes from the staging `journal` names in the installation at `root`, as [`stage`] filled
    /// it, all but what `left` says, as a removal of it that stopped part-way leaves it.
    fn partly_removed(root: &Path, journal: &ExpansionJournal, left: PartLeft) {
        let staging = staging_of(root, journal);
        if !matches!(left, PartLeft::Tree) {
            fs::remove_dir_all(staging.join(EXTRACTED)).unwrap();
        }
        if !matches!(left, PartLeft::Receipt) {
            fs::remove_file(staging.join(EXPANSION_RECEIPT)).unwrap();
        }
    }

    #[test]
    fn a_rollback_stopped_while_removing_its_staging_is_finished_by_the_next() {
        // A rollback took the new tree and receipt back into the staging and stopped part-way
        // through removing it, as a file held past the wait or a crash leaves it: whatever of the
        // staging it left, the next start finishes taking the change back.
        for left in [PartLeft::Tree, PartLeft::Receipt, PartLeft::Nothing] {
            // A repair's, the old tree and its receipt back in the expansion's folder.
            let (_dir, root) = installation();
            lay_out(&root, N64, TreeName::On);
            let folder = folder_of(&root, N64);
            let before = entries(&folder);
            let journal = journal_at(ExpansionChange::Repair, N64, ExpansionPhase::RollingBack);
            stage(&root, &journal);
            partly_removed(&root, &journal, left);
            fs::create_dir(retired_of(&root, &journal)).unwrap();
            write(&root, N64, &journal);
            assert_eq!(recovered(&root, N64), rolled_back(), "a repair, {left:?}");
            assert_eq!(entries(&folder), before, "a repair, {left:?}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "a repair, {left:?}");
            // An install's, once it removed the expansion's folder it made.
            let (_dir, root) = installation();
            let journal = journal_at(ExpansionChange::Install, N64, ExpansionPhase::RollingBack);
            stage(&root, &journal);
            partly_removed(&root, &journal, left);
            write(&root, N64, &journal);
            assert_eq!(recovered(&root, N64), rolled_back(), "an install, {left:?}");
            assert!(!folder_of(&root, N64).exists(), "an install, {left:?}");
            assert_eq!(
                leftovers(&root),
                Vec::<String>::new(),
                "an install, {left:?}"
            );
        }
        // A tree standing where the install puts it once that removal began is not the change's,
        // which the rollback took back before: it is left as it is, with the journal.
        let (_dir, root) = installation();
        let journal = journal_at(ExpansionChange::Install, N64, ExpansionPhase::RollingBack);
        stage(&root, &journal);
        partly_removed(&root, &journal, PartLeft::Nothing);
        let tree = folder_of(&root, N64).join(EXTRACTED);
        fs::create_dir_all(&tree).unwrap();
        fs::write(tree.join("other.bin"), b"another's").unwrap();
        write(&root, N64, &journal);
        let staging = entries(&staging_of(&root, &journal));
        let folder = entries(&folder_of(&root, N64));
        left_inconsistent(&recovered(&root, N64), &root, &journal);
        assert_eq!(entries(&staging_of(&root, &journal)), staging);
        assert_eq!(entries(&folder_of(&root, N64)), folder);
    }

    #[test]
    fn a_switch_is_found_made_or_not_made() {
        for (what, renamed, both) in [
            ("not renamed", false, false),
            ("renamed", true, false),
            ("both trees", false, true),
        ] {
            let (_dir, root) = installation();
            lay_out(&root, N64, TreeName::On);
            let folder = folder_of(&root, N64);
            if renamed {
                fs::rename(folder.join(EXTRACTED), folder.join(EXTRACTED_OFF)).unwrap();
            }
            if both {
                fs::create_dir(folder.join(EXTRACTED_OFF)).unwrap();
            }
            let before = entries(&folder);
            let journal = journal_at(ExpansionChange::Toggle, N64, ExpansionPhase::Swapping);
            write(&root, N64, &journal);
            let recovery = recovered(&root, N64);
            match (renamed, both) {
                (false, false) => assert_eq!(recovery, rolled_back(), "{what}"),
                (true, _) => assert_eq!(recovery, ExpansionRecovery::Finished, "{what}"),
                (false, true) => left_inconsistent(&recovery, &root, &journal),
            }
            assert_eq!(entries(&folder), before, "{what}");
            if !both {
                assert_eq!(leftovers(&root), Vec::<String>::new(), "{what}");
            }
        }
    }

    /// What is left of the staging of a change of the receipt.
    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    enum StagingLeft {
        /// The staging, with what the change's move left in it.
        Whole,
        /// The staging, holding nothing: its receipt removed before the folder, as a removal of
        /// the staging that stopped part-way leaves it.
        Emptied,
        /// The staging, its receipt gone and a file the change never staged in it.
        Other,
        /// Nothing: the staging was removed.
        Gone,
    }

    /// The changes of the receipt alone.
    const RECEIPT_CHANGES: [ExpansionChange; 3] = [
        ExpansionChange::Adopt,
        ExpansionChange::Check,
        ExpansionChange::Forget,
    ];

    /// Lays out in the installation at `root` the N64 tree that is on, with its receipt but for an
    /// adoption, and the staging of `change` to its receipt; moves the new receipt into the
    /// expansion's folder when `moved_in`, as the change's one move does. Gives the change's
    /// journal, not yet written, the receipt's path and what the expansion's folder held before.
    fn receipt_change_left(
        root: &Path,
        change: ExpansionChange,
        moved_in: bool,
    ) -> (ExpansionJournal, PathBuf, BTreeMap<String, Option<String>>) {
        lay_out(root, N64, TreeName::On);
        let receipt = receipt_at(root, N64);
        if change == ExpansionChange::Adopt {
            fs::remove_file(&receipt).unwrap();
        }
        let before = entries(&folder_of(root, N64));
        let journal = journal_at(change, N64, ExpansionPhase::Swapping);
        stage(root, &journal);
        if moved_in {
            // Replaced, as a check's and a forget's receipt is, or moved where none stood, as an
            // adoption's is.
            if receipt.exists() {
                fs::remove_file(&receipt).unwrap();
            }
            fs::rename(staging_of(root, &journal).join(EXPANSION_RECEIPT), &receipt).unwrap();
        }
        (journal, receipt, before)
    }

    #[test]
    fn a_change_of_the_receipt_is_found_made_or_not_made() {
        // A staging that holds nothing, its receipt removed or moved in, is settled as one that is
        // gone: by the receipt in the expansion's folder. One that holds anything else is left,
        // unless the expansion's folder holds the journal's receipt, which makes the change.
        for change in RECEIPT_CHANGES {
            for (moved_in, left) in [
                (false, StagingLeft::Whole),
                (true, StagingLeft::Whole),
                (false, StagingLeft::Emptied),
                (false, StagingLeft::Other),
                (true, StagingLeft::Other),
                (false, StagingLeft::Gone),
                (true, StagingLeft::Gone),
            ] {
                let case = format!("{change:?}, moved in: {moved_in}, {left:?}");
                let (_dir, root) = installation();
                let (journal, receipt, before) = receipt_change_left(&root, change, moved_in);
                let staging = staging_of(&root, &journal);
                let staged = staging.join(EXPANSION_RECEIPT);
                match left {
                    StagingLeft::Whole => {}
                    StagingLeft::Emptied => fs::remove_file(&staged).unwrap(),
                    StagingLeft::Other => {
                        if staged.exists() {
                            fs::remove_file(&staged).unwrap();
                        }
                        fs::write(staging.join("other.bin"), b"another's").unwrap();
                    }
                    StagingLeft::Gone => fs::remove_dir_all(&staging).unwrap(),
                }
                write(&root, N64, &journal);
                let laid = entries(&staging);
                let recovery = recovered(&root, N64);
                if left == StagingLeft::Other && !moved_in {
                    left_inconsistent(&recovery, &root, &journal);
                    assert_eq!(entries(&folder_of(&root, N64)), before, "{case}");
                    assert_eq!(entries(&staging), laid, "{case}");
                    continue;
                }
                if moved_in {
                    assert_eq!(recovery, ExpansionRecovery::Finished, "{case}");
                    assert_eq!(
                        fs::read(&receipt).unwrap(),
                        receipt_bytes(journal.receipt.as_ref().unwrap()),
                        "{case}"
                    );
                } else {
                    assert_eq!(recovery, rolled_back(), "{case}");
                    assert_eq!(entries(&folder_of(&root, N64)), before, "{case}");
                }
                assert_eq!(leftovers(&root), Vec::<String>::new(), "{case}");
            }
        }
    }

    #[test]
    fn a_change_of_the_receipt_whose_recovery_stopped_at_its_journal_is_settled_by_the_next() {
        // A recovery stopped once it removed the staging, before the journal: the next start
        // settles the change by the receipt in the expansion's folder, made or never made.
        for change in RECEIPT_CHANGES {
            for (moved_in, stop) in [
                (false, FaultPoint::ExpansionRollback),
                (true, FaultPoint::ExpansionCleanup),
            ] {
                let case = format!("{change:?}, moved in: {moved_in}");
                let (_dir, root) = installation();
                let (journal, _, _) = receipt_change_left(&root, change, moved_in);
                write(&root, N64, &journal);
                let laid = entries(&folder_of(&root, N64));
                match recovered_with(&root, &FailAt::new(stop, 1)).n64 {
                    ExpansionRecovery::Refused { refusal, detail } => {
                        assert_eq!(refusal, ExpansionRefusal::Failed, "{case}: {detail}");
                    }
                    other => panic!("{case}: {other:?}"),
                }
                assert!(!staging_of(&root, &journal).exists(), "{case}");
                assert_eq!(
                    fs::read(journal_path(&root, N64)).unwrap(),
                    journal_bytes(&journal),
                    "{case}"
                );
                let settled = if moved_in {
                    ExpansionRecovery::Finished
                } else {
                    rolled_back()
                };
                assert_eq!(recovered(&root, N64), settled, "{case}");
                assert_eq!(entries(&folder_of(&root, N64)), laid, "{case}");
                assert_eq!(leftovers(&root), Vec::<String>::new(), "{case}");
            }
        }
    }

    #[test]
    fn a_recovery_stopped_at_its_commit_is_refused_and_cleaned_up_by_the_next() {
        // An install whose tree and receipt stand, its journal still swapping: a recovery stopped
        // once it moved the journal to committed refuses the expansion for that start, the change
        // standing, and the next start cleans up after it.
        let (_dir, root) = installation();
        let journal = journal_at(ExpansionChange::Install, N64, ExpansionPhase::Swapping);
        stage(&root, &journal);
        let staging = staging_of(&root, &journal);
        let folder = folder_of(&root, N64);
        fs::create_dir(&folder).unwrap();
        moved(&staging, &folder, EXTRACTED);
        moved(&staging, &folder, EXPANSION_RECEIPT);
        write(&root, N64, &journal);
        let installed = entries(&folder);
        let stop = FailAt::new(FaultPoint::ExpansionCommit, 1);
        match recovered_with(&root, &stop).n64 {
            ExpansionRecovery::Refused { refusal, detail } => {
                assert_eq!(refusal, ExpansionRefusal::Failed, "{detail}");
            }
            other => panic!("{other:?}"),
        }
        let written: serde_json::Value =
            serde_json::from_slice(&fs::read(journal_path(&root, N64)).unwrap()).unwrap();
        assert_eq!(written["phase"], "committed");
        assert_eq!(entries(&folder), installed);
        assert_eq!(recovered(&root, N64), ExpansionRecovery::CleanedUp);
        assert_eq!(entries(&folder), installed);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_committed_change_is_cleaned_up_after() {
        // An install whose staging is left, then a cleanup that stops once, then the next start.
        let (_dir, root) = installation();
        lay_out(&root, N64, TreeName::On);
        let folder = folder_of(&root, N64);
        let before = entries(&folder);
        let journal = journal_at(ExpansionChange::Install, N64, ExpansionPhase::Committed);
        fs::create_dir(staging_of(&root, &journal)).unwrap();
        write(&root, N64, &journal);
        let stop = FailAt::new(FaultPoint::ExpansionCleanup, 1);
        match recovered_with(&root, &stop).n64 {
            ExpansionRecovery::CleanupLeft { detail } => assert!(!detail.is_empty()),
            other => panic!("{other:?}"),
        }
        assert_eq!(
            fs::read(journal_path(&root, N64)).unwrap(),
            journal_bytes(&journal)
        );
        assert_eq!(recovered(&root, N64), ExpansionRecovery::CleanedUp);
        assert_eq!(entries(&folder), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
        // A removal whose retired folder still holds what it put aside: the folder goes, and so
        // does the expansion's folder it emptied.
        let (_dir, root) = installation();
        lay_out(&root, N64, TreeName::On);
        let folder = folder_of(&root, N64);
        let journal = journal_at(ExpansionChange::Remove, N64, ExpansionPhase::Committed);
        let retired = retired_of(&root, &journal);
        fs::create_dir(&retired).unwrap();
        for name in &journal.retire {
            moved(&folder, &retired, name);
        }
        write(&root, N64, &journal);
        assert_eq!(recovered(&root, N64), ExpansionRecovery::CleanedUp);
        assert!(!folder.exists());
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_journal_of_a_later_layout_is_completed() {
        // The journal's stamp lets this launcher change it, so the moves it lists are finished
        // whatever the receipt it publishes is: one of a later layout, or a later launcher's
        // stamp. That receipt then closes the expansion alone, as a later launcher's.
        let later_layout = |receipt: &mut ExpansionReceipt| receipt.layout += 1;
        let later_stamp = |receipt: &mut ExpansionReceipt| receipt.min_launcher = "9.0.0".into();
        let cases: [(&str, Made<'_>, StatusReason); 2] = [
            ("a later layout", &later_layout, StatusReason::LayoutNewer),
            ("a later stamp", &later_stamp, StatusReason::ReceiptNewer),
        ];
        for (what, later, reason) in cases {
            for receipt_moved in [false, true] {
                let case = format!("{what}, the receipt moved: {receipt_moved}");
                let (_dir, root) = installation();
                let mut journal =
                    journal_at(ExpansionChange::Install, N64, ExpansionPhase::Swapping);
                later(journal.receipt.as_mut().unwrap());
                stage(&root, &journal);
                let staging = staging_of(&root, &journal);
                let folder = folder_of(&root, N64);
                fs::create_dir(&folder).unwrap();
                moved(&staging, &folder, EXTRACTED);
                if receipt_moved {
                    moved(&staging, &folder, EXPANSION_RECEIPT);
                }
                write(&root, N64, &journal);
                assert_eq!(recovered(&root, N64), ExpansionRecovery::Finished, "{case}");
                assert_eq!(
                    fs::read(receipt_at(&root, N64)).unwrap(),
                    receipt_bytes(journal.receipt.as_ref().unwrap()),
                    "{case}"
                );
                let status = status(&root, N64, &running());
                assert_eq!(
                    (status.state, status.reason),
                    (ExpansionState::Newer, Some(reason)),
                    "{case}"
                );
                assert_eq!(leftovers(&root), Vec::<String>::new(), "{case}");
            }
        }
    }

    #[test]
    fn a_link_at_the_expansions_folder_leaves_the_change() {
        // The expansion's folder is a link to a folder elsewhere: nothing is moved through it, and
        // the removal is left for the expansion alone.
        let (dir, root) = installation();
        lay_out(&root, N64, TreeName::On);
        let folder = folder_of(&root, N64);
        let elsewhere = dir.path().join("elsewhere");
        fs::rename(&folder, &elsewhere).unwrap();
        link_folder(&folder, &elsewhere).unwrap();
        let before = entries(&elsewhere);
        let journal = journal_at(ExpansionChange::Remove, N64, ExpansionPhase::Swapping);
        fs::create_dir(retired_of(&root, &journal)).unwrap();
        write(&root, N64, &journal);
        match recovered(&root, N64) {
            ExpansionRecovery::Refused { refusal, detail } => {
                assert_eq!(refusal, ExpansionRefusal::Failed, "{detail}");
            }
            other => panic!("{other:?}"),
        }
        assert_eq!(entries(&elsewhere), before);
        assert_eq!(
            fs::read(journal_path(&root, N64)).unwrap(),
            journal_bytes(&journal)
        );
    }

    #[test]
    fn each_refusal_names_its_journal_and_its_kind() {
        let (_dir, root) = installation();
        let journal = journal_at(ExpansionChange::Install, N64, ExpansionPhase::Swapping);
        let file = JournalFile::resume(&root.join(STATE_DIR), N64, journal);
        let path = PathBuf::from("n64");
        let refusal = |error| match refused(&file, error) {
            ExpansionRecovery::Refused { refusal, detail } => {
                assert!(
                    detail.starts_with(&file.path().display().to_string()),
                    "{detail}"
                );
                refusal
            }
            other => panic!("{other:?}"),
        };
        assert_eq!(
            refusal(ExpansionError::Inconsistent {
                detail: "a name in both places".into()
            }),
            ExpansionRefusal::Inconsistent
        );
        // A place a move of the recovery's found taken: the name then stands in both its places.
        assert_eq!(
            refusal(ExpansionError::Taken { path: path.clone() }),
            ExpansionRefusal::Inconsistent
        );
        assert_eq!(
            refusal(ExpansionError::InUse { path: path.clone() }),
            ExpansionRefusal::InUse
        );
        assert_eq!(
            refusal(ExpansionError::Links { path: path.clone() }),
            ExpansionRefusal::Failed
        );
        let denied = || io::Error::from(io::ErrorKind::PermissionDenied);
        assert_eq!(
            refusal(ExpansionError::io(&path, denied())),
            ExpansionRefusal::Failed
        );
        // Windows' answers to another program's hold, or to the folder's permissions, once a
        // move or a removal has waited, whether the swap or a file operation met them.
        #[cfg(windows)]
        for code in [5, 32] {
            let held = || io::Error::from_raw_os_error(code);
            assert_eq!(
                refusal(ExpansionError::io(&path, held())),
                ExpansionRefusal::InUse,
                "{code}"
            );
            let files = FilesError::Io {
                path: path.clone(),
                source: held(),
            };
            assert_eq!(
                refusal(ExpansionError::Files(files)),
                ExpansionRefusal::InUse,
                "{code}"
            );
        }
        #[cfg(not(windows))]
        {
            let files = FilesError::Io {
                path: path.clone(),
                source: io::Error::from_raw_os_error(32),
            };
            assert_eq!(
                refusal(ExpansionError::Files(files)),
                ExpansionRefusal::Failed
            );
        }
    }

    /// Lays out in the installation at `root` an N64 install stopped while it swapped, its tree
    /// standing both in its staging and in the expansion's folder, which its recovery leaves as
    /// inconsistent; gives its journal.
    fn inconsistent_n64(root: &Path) -> ExpansionJournal {
        let journal = journal_at(ExpansionChange::Install, N64, ExpansionPhase::Swapping);
        stage(root, &journal);
        let tree = folder_of(root, N64).join(EXTRACTED);
        fs::create_dir_all(&tree).unwrap();
        fs::write(tree.join("other.bin"), b"another's").unwrap();
        write(root, N64, &journal);
        journal
    }

    #[test]
    fn an_inconsistent_expansion_journal_is_its_part_alone() {
        let (_dir, root) = installation();
        let journal = inconsistent_n64(&root);
        let staging = entries(&staging_of(&root, &journal));
        let folder = entries(&folder_of(&root, N64));
        let dreamcast = staged_install_left(&root, Expansion::Dreamcast);
        let recovered = recovered_with(&root, &NoFaults);
        assert_eq!(recovered.dreamcast, rolled_back());
        left_inconsistent(&recovered.n64, &root, &journal);
        assert!(!dreamcast.exists());
        assert_eq!(entries(&staging_of(&root, &journal)), staging);
        assert_eq!(entries(&folder_of(&root, N64)), folder);
    }

    #[test]
    fn a_refused_expansion_journal_refuses_that_expansions_changes_alone() {
        let dumps = Dumps::new();
        let (_dir, root) = installation();
        let journal = inconsistent_n64(&root);
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        // A change to the N64 expansion is refused by what its recovery left, and changes nothing.
        let (rom, trust) = dumps.of(N64);
        let settings = ExpansionSettings {
            trust,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let before = whole(&root);
        let staging = entries(&staging_of(&root, &journal));
        let folder = entries(&folder_of(&root, N64));
        let failure = install_with(&root, N64, rom, &running(), &job, &settings).unwrap_err();
        match &failure.error {
            ExpansionError::Left { refusal, .. } => {
                assert_eq!(*refusal, ExpansionRefusal::Inconsistent);
            }
            other => panic!("{other:?}"),
        }
        assert_eq!(failure.error.rule(), "inconsistent");
        assert_eq!(failure.changes, Changes::None);
        assert_eq!(whole(&root), before);
        // One to the Dreamcast expansion stands beside it, and leaves the N64 change's places as
        // they were.
        let (sheet, trust) = dumps.of(Expansion::Dreamcast);
        let settings = ExpansionSettings {
            trust,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let done = install_with(
            &root,
            Expansion::Dreamcast,
            sheet,
            &running(),
            &job,
            &settings,
        )
        .unwrap();
        assert_eq!(done.tree, TreeName::On);
        assert_eq!(
            status(&root, Expansion::Dreamcast, &running()).state,
            ExpansionState::On
        );
        assert_eq!(
            fs::read(journal_path(&root, N64)).unwrap(),
            journal_bytes(&journal)
        );
        assert_eq!(entries(&staging_of(&root, &journal)), staging);
        assert_eq!(entries(&folder_of(&root, N64)), folder);
    }
}
