//! Checking an expansion's tree against its manifests, and a Dreamcast tree against the trust's
//! fingerprints too, and recording the check in the receipt beside it; and forgetting the path of
//! the dump the receipt remembers. Each is judged under the installation's lock once whatever jobs
//! were left in it are recovered, and each writes at most one name: a receipt made new in a
//! staging of the launcher's state and moved over the one that stands, under a journal that lists
//! that one move. Neither waits for the game, which never reads the receipt, and neither changes
//! the tree or any other name in the expansion's folder.

use std::collections::BTreeMap;
use std::path::Path;

use gdl_extract::{Expansion, VerifyError, VerifyReport, verify_tree};
use gdl_files::{Job, Staging};
use gdl_release::Version;

use super::install::{changes_left, judged_under_lock, unchanged};
use super::journal::{ExpansionChange, ExpansionJournal, ExpansionPhase, JournalFile};
use super::judge::{Judged, Judging};
use super::names::{EXPANSION_RECEIPT, TreeName, staging_prefix};
use super::plan::ChangeRequest;
use super::receipt::{ExpansionReceipt, ExpansionSource};
use super::settings::ExpansionSettings;
use super::stage::pass;
use super::swap::Swap;
use super::{
    ExpansionChecked, ExpansionError, ExpansionFailure, ExpansionNotice, ExpansionRecorded, FORGET,
    VERIFY,
};
use crate::awake::keep_awake;
use crate::faults::FaultPoint;
use crate::folder::STATE_DIR;
use crate::install::{Changes, remove_staging};
#[cfg(windows)]
use crate::platform;
use crate::update::{CHECK_INSTALLED, remove_named};
use crate::utc::utc_text;

/// Checks `expansion`'s tree `tree`, or where none is named the one tree that stands, in the
/// installation at `root`, for the launcher of version `running`, its progress and cancel taken
/// from `job`, and records the check in the receipt beside it. The system is kept out of idle
/// sleep while it runs, and on Windows set to fail a call that meets a critical error rather than
/// show a dialog. Each phase is told once, as it begins:
///
/// 1. `checkInstalled`: the installation's lock taken, held for while another job has it; under
///    it, whatever jobs were left in the folder recovered first, held for while the game runs
///    where a journal stands, an interrupted change to this expansion that the recovery left as
///    it stood refusing the check as [`ExpansionError::Left`], one to the other expansion refusing
///    nothing; then the folder judged as [`plan_change`](fn@super::plan_change) judges a check: an
///    installation the launcher made and may change, the expansion's own journal readable, the
///    launcher's names in the expansion's folder as the change can take them, the tree named
///    standing, or where none is named one tree, [`ExpansionError::Absent`] where none does and
///    [`ExpansionError::Conflict`] where both do; and on Unix the expansion's folder on the device
///    of the launcher's state.
/// 2. `verify`: the tree read against its manifests, and a Dreamcast tree against the trust's
///    fingerprints too, as [`verify_tree`] reads one, a tree it cannot read refused as
///    [`ExpansionError::Verify`]. Where a receipt of this launcher's stands beside it, the receipt
///    is written anew recording when the check was made and whether it found the tree whole with
///    each manifest of the digest the receipt pins it to, everything else in it as it was; beside a
///    tree the launcher wrote no receipt for, a receipt a later launcher wrote or one that cannot
///    be read, nothing is written, nor where both trees stand, since the receipt cannot tell which
///    of them it was written for.
///
/// The game is never waited for: it never reads the receipt. The check can be cancelled while it
/// holds for the lock, while it reads the tree and once it has read it, until it begins to write
/// the receipt, a cancel changing nothing: [`ExpansionError::Cancelled`], with [`Changes::None`].
/// How the receipt is written, and what a failure while it is leaves, is as a forget writes its
/// own, as [`forget_dump`] says.
pub fn check(
    root: &Path,
    expansion: Expansion,
    tree: Option<TreeName>,
    running: &Version,
    job: &Job<'_>,
) -> Result<ExpansionChecked, ExpansionFailure> {
    check_with(
        root,
        expansion,
        tree,
        running,
        job,
        &ExpansionSettings::shipped(),
    )
}

/// Checks the tree as [`check`] does, asking the world beyond the folder through `settings`.
pub(crate) fn check_with(
    root: &Path,
    expansion: Expansion,
    tree: Option<TreeName>,
    running: &Version,
    job: &Job<'_>,
    settings: &ExpansionSettings<'_>,
) -> Result<ExpansionChecked, ExpansionFailure> {
    #[cfg(windows)]
    platform::fail_critical_errors();
    let _awake = keep_awake();
    job.progress.phase(CHECK_INSTALLED);
    let judging = Judging::Request(ChangeRequest::Check(tree));
    let (_lock, judged) =
        judged_under_lock(root, expansion, judging, running, job, settings).map_err(unchanged)?;
    job.progress.phase(VERIFY);
    let report = read_tree(&judged, expansion, job, settings).map_err(unchanged)?;
    if judged.receipt.is_some() {
        // Looked at once more, so that a cancel made once the tree was read writes nothing.
        job.cancel
            .check()
            .map_err(|_| unchanged(ExpansionError::Cancelled))?;
    }
    record_check(&judged, expansion, report, settings)
}

/// Reads `expansion`'s tree that `judged` names, `judged.tree`, against its manifests, and a
/// Dreamcast tree against the fingerprints of the trust in `settings` too, as [`verify_tree`] reads
/// one, its progress and cancel taken from `job`: a tree it cannot read is
/// [`ExpansionError::Verify`], and a cancel [`ExpansionError::Cancelled`]. Nothing is written.
pub(super) fn read_tree(
    judged: &Judged,
    expansion: Expansion,
    job: &Job<'_>,
    settings: &ExpansionSettings<'_>,
) -> Result<VerifyReport, ExpansionError> {
    let top = judged
        .root
        .join(expansion.as_str())
        .join(judged.tree.as_str());
    // An N64 tree holds no disc's files, so fingerprints given for it would all be damage.
    let fingerprints = match expansion {
        Expansion::N64 => None,
        Expansion::Dreamcast => settings.trust.fingerprints.as_ref(),
    };
    verify_tree(&top, expansion, fingerprints, job).map_err(verify_failure)
}

/// Records what reading `expansion`'s tree `judged.tree` found, `report`, in the receipt of this
/// launcher's that `judged` found beside it, asking the world through `settings`: the receipt
/// written anew, as [`write_receipt`] writes one for a check, recording when the read was made and
/// whether it found the tree whole with each manifest of the digest the receipt pins it to,
/// everything else in it as it was. Where `judged` found no such receipt, nothing is written, and
/// the check pins nothing.
pub(super) fn record_check(
    judged: &Judged,
    expansion: Expansion,
    report: VerifyReport,
    settings: &ExpansionSettings<'_>,
) -> Result<ExpansionChecked, ExpansionFailure> {
    let Some(old) = &judged.receipt else {
        return Ok(ExpansionChecked {
            tree: judged.tree,
            report,
            pins_hold: None,
            receipt: None,
            notices: Vec::new(),
        });
    };
    let pins_hold = holds_its_pins(old, &report);
    let receipt = ExpansionReceipt {
        checked: utc_text((settings.clock)()),
        intact: report.is_intact() && pins_hold,
        ..old.clone()
    };
    let notices = write_receipt(
        judged,
        expansion,
        ExpansionChange::Check,
        &receipt,
        settings,
        &Swap::replacing(&judged.root, expansion, settings),
    )?;
    Ok(ExpansionChecked {
        tree: judged.tree,
        report,
        pins_hold: Some(pins_hold),
        receipt: Some(receipt),
        notices,
    })
}

/// Forgets the path of the dump that `expansion`'s receipt in the installation at `root`
/// remembers, for the launcher of version `running`, its progress and cancel taken from `job`,
/// and gives the receipt as it then stands. The system is kept out of idle sleep while it runs,
/// and on Windows set to fail a call that meets a critical error rather than show a dialog. Each
/// phase is told once, as it begins:
///
/// 1. `checkInstalled`: the installation's lock taken, held for while another job has it; under
///    it, whatever jobs were left in the folder recovered first, as [`check`] says; then the folder
///    judged as [`plan_change`](fn@super::plan_change) judges a forget: an installation the
///    launcher made and may change, the expansion's own journal readable, the launcher's names in
///    the expansion's folder as the change can take them, its receipt standing,
///    [`ExpansionError::Absent`] otherwise, that reads, [`ExpansionError::ReceiptUnreadable`]
///    otherwise, as this launcher's, [`ExpansionError::NewerReceipt`] otherwise; and on Unix the
///    expansion's folder on the device of the launcher's state. Where the receipt remembers no
///    dump's path nothing is to be done, and the job ends at once, changing nothing.
/// 2. `forget`: the receipt written anew without the dump's path, everything else in it as it
///    was.
///
/// The game is never waited for: it never reads the receipt. The forget can be cancelled only
/// while it holds for the lock, before it changes anything: [`ExpansionError::Cancelled`], with
/// [`Changes::None`]. The receipt is made new in a staging of the launcher's state, which a
/// failure before the journal is written removes: [`Changes::None`], or [`Changes::Kept`] where
/// the system keeps it, which the next start sweeps. A failure from the journal on, before the
/// receipt is moved over the one that stands, takes the change back, the staging removed and then
/// the journal, and the installation is as it was: [`Changes::RolledBack`]; one that stops while it
/// does leaves the journal for the next start, which settles the change by the receipt in the
/// expansion's folder: [`Changes::Kept`]. A move that answers a failure stands all the same when
/// the staging no longer holds the receipt and the expansion's folder holds the new one. Past the
/// move nothing fails the change: what stops the staging's or the journal's removal is a notice,
/// [`ExpansionNotice::CleanupLeft`], with the journal left for the next start, which finds the
/// change made.
pub fn forget_dump(
    root: &Path,
    expansion: Expansion,
    running: &Version,
    job: &Job<'_>,
) -> Result<ExpansionRecorded, ExpansionFailure> {
    forget_dump_with(root, expansion, running, job, &ExpansionSettings::shipped())
}

/// Forgets the dump's path as [`forget_dump`] does, asking the world beyond the folder through
/// `settings`.
pub(crate) fn forget_dump_with(
    root: &Path,
    expansion: Expansion,
    running: &Version,
    job: &Job<'_>,
    settings: &ExpansionSettings<'_>,
) -> Result<ExpansionRecorded, ExpansionFailure> {
    #[cfg(windows)]
    platform::fail_critical_errors();
    let _awake = keep_awake();
    job.progress.phase(CHECK_INSTALLED);
    let judging = Judging::Request(ChangeRequest::Forget);
    let (_lock, judged) =
        judged_under_lock(root, expansion, judging, running, job, settings).map_err(unchanged)?;
    // Judging a forget refuses every receipt but one of this launcher's.
    let Some(old) = &judged.receipt else {
        return Err(unchanged(ExpansionError::Absent {
            path: judged.root.join(expansion.as_str()).join(EXPANSION_RECEIPT),
        }));
    };
    // A receipt that remembers no dump's path is as the player asked.
    let Some(receipt) = forgotten(old) else {
        return Ok(ExpansionRecorded {
            receipt: old.clone(),
            notices: Vec::new(),
        });
    };
    job.progress.phase(FORGET);
    let notices = write_receipt(
        &judged,
        expansion,
        ExpansionChange::Forget,
        &receipt,
        settings,
        &Swap::replacing(&judged.root, expansion, settings),
    )?;
    Ok(ExpansionRecorded { receipt, notices })
}

/// `receipt` without the path of the dump it remembers, everything else in it as it is; none
/// where it remembers none.
fn forgotten(receipt: &ExpansionReceipt) -> Option<ExpansionReceipt> {
    receipt.remembered_path()?;
    let mut forgotten = receipt.clone();
    match &mut forgotten.source {
        Some(ExpansionSource::Cartridge(cartridge)) => cartridge.path = None,
        Some(ExpansionSource::Disc(disc)) => disc.path = None,
        None => {}
    }
    Some(forgotten)
}

/// Whether each manifest the check `report` read has the digest `receipt` pins it to, and the
/// receipt pins no other.
fn holds_its_pins(receipt: &ExpansionReceipt, report: &VerifyReport) -> bool {
    let read: BTreeMap<&str, String> = report
        .manifests
        .iter()
        .map(|(name, digest)| (name.as_str(), digest.hex()))
        .collect();
    receipt.manifests.len() == read.len()
        && receipt
            .manifests
            .iter()
            .all(|(name, pinned)| read.get(name.as_str()) == Some(pinned))
}

/// What a failure to read the tree a check or an adoption reads is: its own, but for a stop the
/// job asked for, which is the change's.
pub(super) fn verify_failure(error: VerifyError) -> ExpansionError {
    match error {
        VerifyError::Cancelled => ExpansionError::Cancelled,
        error => ExpansionError::Verify(error),
    }
}

/// Puts `receipt` in `expansion`'s folder that `judged` found, for the change `change`, asking the
/// world through `settings` and moving it with `swap`'s move: over the receipt that stands for a
/// check or a forget, and where none stands for an adoption, by a move that never replaces what
/// is there.
///
/// 1. a staging made in the launcher's state with the expansion's prefix, the receipt written into
///    it and the staging synced; then [`FaultPoint::ExpansionStage`] passed;
/// 2. the installation's folder, the expansion's and the state folder held to have no link on their
///    paths, and the journal written as swapping, listing the receipt's one move; then
///    [`FaultPoint::ExpansionCommit`] passed;
/// 3. the receipt moved into the expansion's folder, the move from which the change stands; then
///    [`FaultPoint::ExpansionPublish`] passed;
/// 4. the staging removed and then the journal, each followed by [`FaultPoint::ExpansionCleanup`].
///
/// What a failure leaves is as [`forget_dump`] says. A move that finds a name already where the
/// receipt goes is the swap's [`ExpansionError::Taken`], taken back as any failed move is.
/// Gives what the player should be told of the change that stands: what stopped its cleanup, as
/// [`ExpansionNotice::CleanupLeft`], or nothing.
pub(super) fn write_receipt(
    judged: &Judged,
    expansion: Expansion,
    change: ExpansionChange,
    receipt: &ExpansionReceipt,
    settings: &ExpansionSettings<'_>,
    swap: &Swap<'_>,
) -> Result<Vec<ExpansionNotice>, ExpansionFailure> {
    let state = judged.root.join(STATE_DIR);
    let folder = judged.root.join(expansion.as_str());
    let prefix = staging_prefix(expansion);
    let mut staging = Staging::create_in(&state, prefix)
        .map_err(|error| unchanged(ExpansionError::files(error)))?;
    // Kept from the start, so that whatever stops the change removes it by its name, where a
    // removal the system refuses for a moment is tried again and one it keeps refusing is told.
    staging.keep();
    let staged = receipt
        .stage(&staging)
        .and_then(|()| staging.sync_folders())
        .map_err(ExpansionError::files)
        .and_then(|()| pass(settings, FaultPoint::ExpansionStage, staging.path()))
        .and_then(|()| swap.hold_places());
    if let Err(error) = staged {
        return Err(dropped(error, staging));
    }
    let name = staging.name().to_owned();
    let written = ExpansionJournal {
        staging: Some(name.clone()),
        receipt: Some(receipt.clone()),
        ..ExpansionJournal::new(
            change,
            expansion,
            ExpansionPhase::Swapping,
            Vec::new(),
            vec![EXPANSION_RECEIPT.to_owned()],
        )
    };
    let journal = match JournalFile::begin(&state, expansion, written) {
        Ok(journal) => journal,
        Err(error) => {
            // The staging first, then whatever the write left of the journal, as a take-back
            // removes them.
            let removed =
                remove_staging(staging).and_then(|()| JournalFile::remove_left(&state, expansion));
            let changes = changes_left(removed, Changes::None);
            return Err(ExpansionFailure {
                error,
                changes,
                checked: None,
            });
        }
    };
    // Removed by its name, as the journal names it, from here on.
    drop(staging);
    let staged_receipt = state.join(&name).join(EXPANSION_RECEIPT);
    let moved = swap
        .pass(FaultPoint::ExpansionCommit)
        .and_then(|()| swap.checked_move(&staged_receipt, &folder.join(EXPANSION_RECEIPT)));
    if let Err(error) = moved
        && !swap.receipt_landed(journal.journal())
    {
        return Err(taken_back(swap, error, &state, expansion, &name, &journal));
    }
    // The change stands from here on, its one move made: what stops what follows leaves the
    // journal for the next start, which finds the receipt in place.
    let cleaned = swap
        .pass(FaultPoint::ExpansionPublish)
        .and_then(|()| remove_named(&state, prefix, &name).map_err(ExpansionError::files))
        .and_then(|()| swap.pass(FaultPoint::ExpansionCleanup))
        .and_then(|()| journal.remove().map_err(ExpansionError::files))
        .and_then(|()| swap.pass(FaultPoint::ExpansionCleanup));
    Ok(cleanup_notices(cleaned))
}

/// What the player should be told of a change that stands once its cleanup `cleaned` ran: what
/// stopped it, as [`ExpansionNotice::CleanupLeft`], or nothing.
pub(super) fn cleanup_notices(cleaned: Result<(), ExpansionError>) -> Vec<ExpansionNotice> {
    match cleaned {
        Ok(()) => Vec::new(),
        Err(error) => vec![ExpansionNotice::CleanupLeft {
            detail: error.to_string().into(),
        }],
    }
}

/// The change's failure for `error`, before its journal was written: `staging` removed,
/// [`Changes::None`], or [`Changes::Kept`] when the system keeps it.
fn dropped(error: ExpansionError, staging: Staging) -> ExpansionFailure {
    ExpansionFailure {
        error,
        changes: changes_left(remove_staging(staging), Changes::None),
        checked: None,
    }
}

/// The change's failure for `error`, once its journal `journal` was written and before its move
/// was made: its staging `name` in the state folder `state` removed and then the journal, each
/// followed by [`FaultPoint::ExpansionRollback`] through `swap`, and the installation is as it
/// was, [`Changes::RolledBack`]. What stops it leaves the journal for the next start, which
/// settles the change by the receipt in the expansion's folder, whatever is left of the staging:
/// [`Changes::Kept`].
fn taken_back(
    swap: &Swap<'_>,
    error: ExpansionError,
    state: &Path,
    expansion: Expansion,
    name: &str,
    journal: &JournalFile,
) -> ExpansionFailure {
    let taken = remove_named(state, staging_prefix(expansion), name)
        .map_err(ExpansionError::files)
        .and_then(|()| swap.rolled_back(&state.join(name)))
        .and_then(|()| journal.remove().map_err(ExpansionError::files))
        .and_then(|()| swap.rolled_back(state));
    ExpansionFailure {
        error,
        changes: changes_left(taken, Changes::RolledBack),
        checked: None,
    }
}

#[cfg(test)]
pub(super) mod tests {
    use std::fmt::Debug;
    use std::fs;
    use std::io;
    use std::path::Path;
    use std::sync::Mutex;
    use std::sync::atomic::{AtomicBool, Ordering};
    use std::time::{Duration, SystemTime, UNIX_EPOCH};

    use gdl_extract::{DamageKind, Expansion, N64_MANIFEST, VerifyLevel};
    use gdl_files::{Cancel, Hold, Job, PhaseId, Progress, RelPath, replace};
    use gdl_fixtures::{link_folder, pretty_json, tree_entries};
    use serde_json::{Value, json};

    use super::{check_with, forget_dump_with, forgotten};
    use crate::expansions::install::tests::{
        Dumps, FOLDERS, Heard, Told, UNREADABLE_JOURNAL, as_it_is, contents, installed,
        installed_with, journal_at, leftovers, n64_dump, quiet, receipt_bytes, recovered_at,
        refused, standing_in, tree_at,
    };
    use crate::expansions::journal::tests::{
        LEFT_BY_OTHER_JOBS, journal_bytes, running, shaped, write_journal,
    };
    use crate::expansions::plan::plan_change_with;
    use crate::expansions::remove::tests::{
        Laid, copy_tree, link_at, newer_receipt, no_installation,
    };
    use crate::expansions::settings::ExpansionSettings;
    use crate::expansions::status::tests::{
        install as lay_out, installation, installation_of, receipt_at,
    };
    use crate::expansions::{
        ChangeRequest, EXPANSION_RECEIPT, EXTRACTED, EXTRACTED_OFF, ExpansionChange,
        ExpansionChecked, ExpansionError, ExpansionFailure, ExpansionNotice, ExpansionReceipt,
        ExpansionRecorded, ExpansionState, FORGET, N64_JOURNAL, StatusReason, TreeName, VERIFY,
        staging_prefix, status,
    };
    use crate::faults::{FailAt, FaultPoint, FaultPoints, Faults, NoFaults, OnPass};
    use crate::folder::{InstallFolder, JOURNAL_DIR, STATE_DIR};
    use crate::install::Changes;
    use crate::probe::GameUseError;
    use crate::recover::ExpansionRecovery;
    use crate::update::{CHECK_INSTALLED, UpdateSettings};

    /// The expansion most of the tests check, or forget the dump of.
    const N64: Expansion = Expansion::N64;

    /// What lays out a folder for a refusal.
    type LaidBy<'a> = &'a dyn Fn() -> Laid;

    /// What a test does to the expansion's folder at the path it is given.
    type Spoil<'a> = &'a dyn Fn(&Path);

    /// When the tests check a tree: a day after their receipts are written.
    const CHECKED_AT: u64 = 1_796_119_384 + 86_400;

    /// [`CHECKED_AT`] as a receipt records it.
    pub(in crate::expansions) const CHECKED_TEXT: &str = "2026-12-02T10:03:04Z";

    /// The tests' clock as a check reads it: always [`CHECKED_AT`].
    pub(in crate::expansions) fn checked_at() -> SystemTime {
        UNIX_EPOCH + Duration::from_secs(CHECKED_AT)
    }

    /// The world beyond the folder as the tests give it, `faults` passed and the clock
    /// [`checked_at`]'s.
    pub(in crate::expansions) fn a_day_on(faults: &dyn FaultPoints) -> ExpansionSettings<'_> {
        ExpansionSettings {
            clock: &checked_at,
            ..standing_in(faults, &FOLDERS)
        }
    }

    /// A progress that remembers the last file a read of a tree tells it of and, when asked to,
    /// cancels the job at the read's last advance, once every byte its manifests expect was read
    /// or passed over.
    pub(in crate::expansions) struct LastAdvance<'a> {
        /// The job's cancel, asked to stop at the last advance; none to leave the job be.
        pub(in crate::expansions) cancel: Option<&'a Cancel>,
        /// The file the last advance told of.
        pub(in crate::expansions) last: Mutex<Option<String>>,
    }

    impl Progress for LastAdvance<'_> {
        fn phase(&self, _: PhaseId) {}

        fn advance(&self, done: u64, total: u64, item: Option<&RelPath>) {
            *self.last.lock().unwrap() = item.map(|item| item.as_str().to_owned());
            if let Some(cancel) = self.cancel.filter(|_| done == total) {
                cancel.cancel();
            }
        }
    }

    /// Changes a byte of a file the manifest of the N64 tree at `tree` lists, keeping its size, so
    /// that a read of the tree finds its digest wrong; gives the file's path in the tree.
    pub(in crate::expansions) fn damage_a_listed_file(tree: &Path) -> String {
        let manifest: Value =
            serde_json::from_slice(&fs::read(tree.join(N64_MANIFEST)).unwrap()).unwrap();
        let listed = manifest["files"]
            .as_array()
            .unwrap()
            .iter()
            .find(|row| row["size"].as_u64() > Some(0))
            .unwrap()["path"]
            .as_str()
            .unwrap()
            .to_owned();
        let file = tree.join(&listed);
        let mut bytes = fs::read(&file).unwrap();
        bytes[0] ^= 0xFF;
        fs::write(&file, &bytes).unwrap();
        listed
    }

    /// Checks `expansion`'s tree `tree` in the installation at `root`, asking the world through
    /// `settings`, with a job nothing cancels and nobody follows.
    fn checked_with(
        root: &Path,
        expansion: Expansion,
        tree: Option<TreeName>,
        settings: &ExpansionSettings<'_>,
    ) -> Result<ExpansionChecked, ExpansionFailure> {
        let cancel = Cancel::default();
        check_with(root, expansion, tree, &running(), &quiet(&cancel), settings)
    }

    /// Checks as [`checked_with`] does, with the world a day on.
    fn checked(
        root: &Path,
        expansion: Expansion,
        tree: Option<TreeName>,
    ) -> Result<ExpansionChecked, ExpansionFailure> {
        checked_with(root, expansion, tree, &a_day_on(&NoFaults))
    }

    /// Forgets the path of the dump `expansion`'s receipt in the installation at `root` remembers,
    /// asking the world through `settings`, with a job nothing cancels and nobody follows.
    fn forgot_with(
        root: &Path,
        expansion: Expansion,
        settings: &ExpansionSettings<'_>,
    ) -> Result<ExpansionRecorded, ExpansionFailure> {
        let cancel = Cancel::default();
        forget_dump_with(root, expansion, &running(), &quiet(&cancel), settings)
    }

    /// Installs the N64 expansion into the installation at `root` from the fixture ROM beside it,
    /// as the job does, and gives the receipt it wrote, which remembers that ROM.
    fn lay_n64(root: &Path) -> ExpansionReceipt {
        installed(root, N64, &n64_dump(root)).unwrap().receipt
    }

    /// The bytes of `expansion`'s receipt in the installation at `root`.
    fn receipt_file(root: &Path, expansion: Expansion) -> Vec<u8> {
        fs::read(receipt_at(root, expansion)).unwrap()
    }

    /// Holds the status of `expansion` in the installation at `root` to be of the state and the
    /// reason `state` gives.
    #[track_caller]
    pub(in crate::expansions) fn assert_state(
        root: &Path,
        expansion: Expansion,
        state: (ExpansionState, Option<StatusReason>),
    ) {
        let status = status(root, expansion, &running());
        assert_eq!((status.state, status.reason), state, "{status:?}");
    }

    /// The N64 expansion's journal, as [`leftovers`] lists it.
    pub(in crate::expansions) fn n64_journal() -> String {
        format!("{JOURNAL_DIR}/{N64_JOURNAL}")
    }

    /// A change that writes the N64 expansion's receipt anew.
    #[derive(Clone, Copy, Debug)]
    enum Writes {
        /// A check of the tree that is on.
        Check,
        /// A forget of the dump's path.
        Forget,
    }

    /// Every change that writes the receipt anew.
    const WRITES: [Writes; 2] = [Writes::Check, Writes::Forget];

    impl Writes {
        /// The change, as its journal records it.
        fn change(self) -> ExpansionChange {
            match self {
                Writes::Check => ExpansionChange::Check,
                Writes::Forget => ExpansionChange::Forget,
            }
        }

        /// Makes the change in the installation at `root` with `job`, asking the world through
        /// `settings`, and gives the receipt it wrote with what it tells.
        fn make_with(
            self,
            root: &Path,
            job: &Job<'_>,
            settings: &ExpansionSettings<'_>,
        ) -> Result<ExpansionRecorded, ExpansionFailure> {
            match self {
                Writes::Check => {
                    check_with(root, N64, None, &running(), job, settings).map(|checked| {
                        ExpansionRecorded {
                            receipt: checked.receipt.expect("a receipt written"),
                            notices: checked.notices,
                        }
                    })
                }
                Writes::Forget => forget_dump_with(root, N64, &running(), job, settings),
            }
        }

        /// Makes the change as [`make_with`](Self::make_with) does, with a job nothing cancels
        /// and nobody follows.
        fn make(
            self,
            root: &Path,
            settings: &ExpansionSettings<'_>,
        ) -> Result<ExpansionRecorded, ExpansionFailure> {
            let cancel = Cancel::default();
            self.make_with(root, &quiet(&cancel), settings)
        }

        /// What the change writes in place of `old`, with the world a day on.
        fn written(self, old: &ExpansionReceipt) -> ExpansionReceipt {
            match self {
                Writes::Check => ExpansionReceipt {
                    checked: CHECKED_TEXT.to_owned(),
                    ..old.clone()
                },
                Writes::Forget => forgotten(old).expect("a dump's path remembered"),
            }
        }
    }

    #[test]
    fn an_intact_tree_records_its_check() {
        let dumps = Dumps::new();
        for expansion in Expansion::ALL {
            let (_dir, root) = installation();
            let (dump, trust) = dumps.of(expansion);
            let laid = ExpansionSettings {
                trust: trust.clone(),
                ..standing_in(&NoFaults, &FOLDERS)
            };
            let installed = installed_with(&root, expansion, dump, &laid)
                .unwrap()
                .receipt;
            let top = root.join(expansion.as_str()).join(EXTRACTED);
            let tree = tree_entries(&top);
            // What the journal lists as the one move is next.
            let seen = Mutex::new(None);
            let look = || {
                *seen.lock().unwrap() = journal_at(&root, expansion);
                Ok(())
            };
            let swapping = OnPass::new(FaultPoint::ExpansionCommit, 1, &look);
            let settings = ExpansionSettings {
                trust,
                ..a_day_on(&swapping)
            };
            let heard = Heard::new(&|_| {});
            let cancel = Cancel::default();
            let job = Job {
                cancel: &cancel,
                progress: &heard,
            };
            let done = check_with(&root, expansion, None, &running(), &job, &settings).unwrap();
            let expected = ExpansionReceipt {
                checked: CHECKED_TEXT.to_owned(),
                ..installed
            };
            let level = match expansion {
                Expansion::N64 => VerifyLevel::Manifests,
                Expansion::Dreamcast => VerifyLevel::Fingerprints,
            };
            assert_eq!(done.tree, TreeName::On, "{expansion:?}");
            assert!(done.report.is_intact(), "{:?}", done.report.damage);
            assert_eq!(done.report.level, level, "{expansion:?}");
            assert_eq!(done.pins_hold, Some(true), "{expansion:?}");
            assert_eq!(done.receipt.as_ref(), Some(&expected), "{expansion:?}");
            assert_eq!(done.notices, [], "{expansion:?}");
            assert_eq!(receipt_file(&root, expansion), receipt_bytes(&expected));
            let journal = seen.lock().unwrap().take().unwrap();
            assert_eq!(journal["phase"], json!("swapping"), "{expansion:?}");
            assert_eq!(journal["change"], json!("check"), "{expansion:?}");
            assert_eq!(journal["platform"], json!(expansion.as_str()));
            assert_eq!(journal["retire"], json!([]), "{expansion:?}");
            assert_eq!(journal["publish"], json!([EXPANSION_RECEIPT]));
            assert_eq!(journal["madeFolder"], json!(false), "{expansion:?}");
            assert_eq!(journal.get("retired"), None, "{expansion:?}");
            assert_eq!(journal["receipt"], serde_json::to_value(&expected).unwrap());
            let staging = journal["staging"].as_str().unwrap();
            assert!(staging.starts_with(staging_prefix(expansion)), "{staging}");
            // The tree is read, never written.
            assert_eq!(tree_entries(&top), tree, "{expansion:?}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{expansion:?}");
            assert_eq!(heard.phases(), [CHECK_INSTALLED.0, VERIFY.0]);
            assert_eq!(heard.holds(), []);
            assert_state(&root, expansion, (ExpansionState::On, None));
        }
    }

    #[test]
    fn a_damaged_tree_records_intact_false_and_reads_as_damaged() {
        let (_dir, root) = installation();
        let installed = lay_n64(&root);
        let tree = tree_at(&root, N64);
        // A file the manifest lists, of the size it records but not of its bytes.
        let listed = damage_a_listed_file(&tree);
        let file = tree.join(&listed);
        let bytes = fs::read(&file).unwrap();
        let done = checked(&root, N64, None).unwrap();
        assert!(
            done.report
                .damage
                .iter()
                .any(|damage| damage.path == listed && damage.kind == DamageKind::Digest),
            "{:?}",
            done.report.damage
        );
        assert_eq!(done.pins_hold, Some(true));
        let expected = ExpansionReceipt {
            checked: CHECKED_TEXT.to_owned(),
            intact: false,
            ..installed
        };
        assert_eq!(done.receipt.as_ref(), Some(&expected));
        assert_eq!(receipt_file(&root, N64), receipt_bytes(&expected));
        // The check repairs nothing: the file stays as it was found.
        assert_eq!(fs::read(&file).unwrap(), bytes);
        assert_state(
            &root,
            N64,
            (ExpansionState::Damaged, Some(StatusReason::LastCheckFailed)),
        );
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_tree_whose_manifests_changed_breaks_the_pins() {
        let (_dir, root) = installation();
        let installed = lay_n64(&root);
        // The manifest's bytes changed, its rows as they were: every file it lists still holds.
        let manifest = tree_at(&root, N64).join(N64_MANIFEST);
        let mut bytes = fs::read(&manifest).unwrap();
        bytes.extend_from_slice(b"\n");
        fs::write(&manifest, bytes).unwrap();
        let changed = (ExpansionState::Damaged, Some(StatusReason::ManifestChanged));
        assert_state(&root, N64, changed);
        let done = checked(&root, N64, None).unwrap();
        assert!(done.report.is_intact(), "{:?}", done.report.damage);
        assert_eq!(done.pins_hold, Some(false));
        let expected = ExpansionReceipt {
            checked: CHECKED_TEXT.to_owned(),
            intact: false,
            ..installed
        };
        assert_eq!(done.receipt.as_ref(), Some(&expected));
        assert_eq!(receipt_file(&root, N64), receipt_bytes(&expected));
        assert_state(&root, N64, changed);
    }

    #[test]
    fn a_foreign_tree_is_checked_without_a_receipt_written() {
        let (_dir, root) = installation();
        lay_n64(&root);
        fs::remove_file(receipt_at(&root, N64)).unwrap();
        let before = as_it_is(&root);
        let done = checked(&root, N64, None).unwrap();
        assert_eq!(done.tree, TreeName::On);
        assert!(done.report.is_intact(), "{:?}", done.report.damage);
        assert_eq!(done.pins_hold, None);
        assert_eq!(done.receipt, None);
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
        assert_state(&root, N64, (ExpansionState::Foreign, None));
    }

    #[test]
    fn a_newer_receipt_is_checked_and_kept() {
        // A receipt a later launcher wrote, and one that cannot be read: the tree is read beside
        // either, and the receipt is left as it stands.
        let unreadable =
            |folder: &Path| fs::write(folder.join(EXPANSION_RECEIPT), b"not json").unwrap();
        let cases: [(&str, Spoil<'_>); 2] = [
            ("a later launcher's", &newer_receipt),
            ("one that cannot be read", &unreadable),
        ];
        for (what, spoil) in cases {
            let (_dir, root) = installation();
            lay_n64(&root);
            spoil(&root.join("n64"));
            let bytes = receipt_file(&root, N64);
            let before = as_it_is(&root);
            let done = checked(&root, N64, None).unwrap();
            assert!(done.report.is_intact(), "{what}: {:?}", done.report.damage);
            assert_eq!(done.pins_hold, None, "{what}");
            assert_eq!(done.receipt, None, "{what}");
            assert_eq!(receipt_file(&root, N64), bytes, "{what}");
            assert_eq!(as_it_is(&root), before, "{what}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{what}");
        }
    }

    #[test]
    fn a_conflict_needs_the_tree_named() {
        let (_dir, root) = installation();
        lay_n64(&root);
        let folder = root.join("n64");
        // Another tree beside it, holding no manifest of its own.
        let other = folder.join(EXTRACTED_OFF);
        fs::create_dir(&other).unwrap();
        fs::write(other.join("other.bin"), b"another's").unwrap();
        let before = as_it_is(&root);
        let error = refused(checked(&root, N64, None), "conflict");
        assert!(matches!(error, ExpansionError::Conflict), "{error:?}");
        assert_eq!(as_it_is(&root), before);
        // The other cannot be read as a tree, and nothing is written for it.
        let error = refused(checked(&root, N64, Some(TreeName::Off)), "manifest");
        assert!(matches!(error, ExpansionError::Verify(_)), "{error:?}");
        assert_eq!(as_it_is(&root), before);
        // A whole copy of the tree beside it instead, holding the manifest the receipt pins: either
        // tree named is read and found whole, but the receipt, which cannot tell which of the two
        // it was written for, records neither check and stands byte for byte as it was.
        fs::remove_dir_all(&other).unwrap();
        copy_tree(&folder.join(EXTRACTED), &other);
        let receipt = receipt_file(&root, N64);
        let before = as_it_is(&root);
        for tree in TreeName::ALL {
            let done = checked(&root, N64, Some(tree)).unwrap();
            assert_eq!(done.tree, tree);
            assert!(
                done.report.is_intact(),
                "{tree:?}: {:?}",
                done.report.damage
            );
            assert_eq!(done.pins_hold, None, "{tree:?}");
            assert_eq!(done.receipt, None, "{tree:?}");
            assert_eq!(done.notices, [], "{tree:?}");
            assert_eq!(receipt_file(&root, N64), receipt, "{tree:?}");
            assert_eq!(as_it_is(&root), before, "{tree:?}");
        }
        assert_eq!(leftovers(&root), Vec::<String>::new());
        assert_state(&root, N64, (ExpansionState::Conflict, None));
    }

    #[test]
    fn extra_files_are_reported_and_are_no_damage() {
        let (_dir, root) = installation();
        lay_n64(&root);
        // A research file beside the tree's own, which no manifest lists.
        fs::write(tree_at(&root, N64).join("audio-catalog.json"), b"{}").unwrap();
        let done = checked(&root, N64, None).unwrap();
        assert!(done.report.is_intact(), "{:?}", done.report.damage);
        assert_eq!(done.report.extra, ["audio-catalog.json"]);
        assert_eq!(done.pins_hold, Some(true));
        assert!(done.receipt.unwrap().intact);
        assert_state(&root, N64, (ExpansionState::On, None));
    }

    /// Holds `writes` to run while the game runs, never holding for it.
    fn runs_while_the_game_runs(writes: Writes) {
        let (_dir, root) = installation();
        let old = lay_n64(&root);
        // The game runs throughout, but closes once a change is told it waits for it, so that a
        // change that held would be heard holding rather than wait for ever.
        let running_game = AtomicBool::new(true);
        let close = |_: Hold| running_game.store(false, Ordering::SeqCst);
        let game = |_: &Path| {
            if running_game.load(Ordering::SeqCst) {
                Err(GameUseError::Running)
            } else {
                Ok(())
            }
        };
        let settings = ExpansionSettings {
            game_closed: &game,
            ..a_day_on(&NoFaults)
        };
        let heard = Heard::new(&close);
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &heard,
        };
        let written = writes.make_with(&root, &job, &settings).unwrap();
        assert_eq!(written.notices, [], "{writes:?}");
        let written = written.receipt;
        assert_eq!(written, writes.written(&old), "{writes:?}");
        assert_eq!(receipt_file(&root, N64), receipt_bytes(&written));
        assert_eq!(heard.holds(), [], "{writes:?}");
        assert_eq!(leftovers(&root), Vec::<String>::new(), "{writes:?}");
    }

    #[test]
    fn a_check_runs_while_the_game_runs() {
        runs_while_the_game_runs(Writes::Check);
    }

    #[test]
    fn forget_runs_while_the_game_runs() {
        runs_while_the_game_runs(Writes::Forget);
    }

    #[test]
    fn another_jobs_lock_is_waited_for() {
        for writes in WRITES {
            let (_dir, root) = installation();
            let old = lay_n64(&root);
            // Another job's lock, which it lets go once the change is told it waits.
            let held = Mutex::new(Some(InstallFolder::at(&root).unwrap().lock().unwrap()));
            let let_go = |_: Hold| {
                held.lock().unwrap().take();
            };
            let heard = Heard::new(&let_go);
            let cancel = Cancel::default();
            let job = Job {
                cancel: &cancel,
                progress: &heard,
            };
            let written = writes.make_with(&root, &job, &a_day_on(&NoFaults));
            assert_eq!(written.unwrap().receipt, writes.written(&old), "{writes:?}");
            assert_eq!(
                heard.holds(),
                [Told::Held(Hold::LockBusy), Told::Resumed],
                "{writes:?}"
            );
        }
    }

    #[test]
    fn a_cancelled_check_writes_nothing() {
        /// A progress that cancels the job as the check begins to read the tree, which looks at
        /// the cancel before it lists the tree's first folder.
        struct CancelAtVerify<'a> {
            cancel: &'a Cancel,
        }

        impl Progress for CancelAtVerify<'_> {
            fn phase(&self, phase: PhaseId) {
                if phase == VERIFY {
                    self.cancel.cancel();
                }
            }

            fn advance(&self, _: u64, _: u64, _: Option<&RelPath>) {}
        }

        let (_dir, root) = installation();
        lay_n64(&root);
        let before = as_it_is(&root);
        let cancel = Cancel::default();
        let progress = CancelAtVerify { cancel: &cancel };
        let job = Job {
            cancel: &cancel,
            progress: &progress,
        };
        let settings = a_day_on(&NoFaults);
        let result = check_with(&root, N64, None, &running(), &job, &settings);
        let error = refused(result, "cancelled");
        assert!(matches!(error, ExpansionError::Cancelled), "{error:?}");
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_cancel_once_the_tree_was_read_writes_nothing() {
        let (_dir, root) = installation();
        lay_n64(&root);
        // The last file a check reads, found short, is passed over without a read, so that the
        // check's last advance comes after the last look its read of the tree takes at the
        // cancel.
        let cancel = Cancel::default();
        let finding = LastAdvance {
            cancel: None,
            last: Mutex::new(None),
        };
        let job = Job {
            cancel: &cancel,
            progress: &finding,
        };
        check_with(&root, N64, None, &running(), &job, &a_day_on(&NoFaults)).unwrap();
        let last = finding.last.lock().unwrap().take().expect("a file read");
        let last = tree_at(&root, N64).join(last);
        assert!(fs::metadata(&last).unwrap().len() > 0, "{}", last.display());
        fs::write(&last, b"").unwrap();
        let before = as_it_is(&root);
        let cancelling = LastAdvance {
            cancel: Some(&cancel),
            last: Mutex::new(None),
        };
        let job = Job {
            cancel: &cancel,
            progress: &cancelling,
        };
        let result = check_with(&root, N64, None, &running(), &job, &a_day_on(&NoFaults));
        let error = refused(result, "cancelled");
        assert!(matches!(error, ExpansionError::Cancelled), "{error:?}");
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_failure_before_the_journal_writes_nothing() {
        for writes in WRITES {
            let (_dir, root) = installation();
            lay_n64(&root);
            let before = as_it_is(&root);
            let fail = FailAt::new(FaultPoint::ExpansionStage, 1);
            let failure = writes.make(&root, &a_day_on(&fail)).unwrap_err();
            assert_eq!(failure.error.rule(), "io", "{writes:?}: {failure:?}");
            assert_eq!(failure.changes, Changes::None, "{writes:?}");
            assert_eq!(as_it_is(&root), before, "{writes:?}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{writes:?}");
        }
    }

    #[test]
    fn a_failure_before_the_move_takes_the_staging_back_and_then_the_journal() {
        for writes in WRITES {
            let (_dir, root) = installation();
            lay_n64(&root);
            let before = as_it_is(&root);
            // What is left as each step of taking the change back is passed.
            let seen = Mutex::new(Vec::new());
            let look = || {
                seen.lock().unwrap().push(leftovers(&root));
                Ok(())
            };
            let fail = FailAt::new(FaultPoint::ExpansionCommit, 1);
            let first = OnPass::new(FaultPoint::ExpansionRollback, 1, &look);
            let second = OnPass::new(FaultPoint::ExpansionRollback, 2, &look);
            let faults = Faults(&[&fail, &first, &second]);
            let failure = writes.make(&root, &a_day_on(&faults)).unwrap_err();
            assert_eq!(failure.error.rule(), "io", "{writes:?}: {failure:?}");
            assert_eq!(failure.changes, Changes::RolledBack, "{writes:?}");
            assert_eq!(
                *seen.lock().unwrap(),
                [vec![n64_journal()], Vec::new()],
                "{writes:?}"
            );
            assert_eq!(as_it_is(&root), before, "{writes:?}");
        }
    }

    #[test]
    fn a_take_back_stopped_between_its_staging_and_its_journal_is_settled_by_the_next_start() {
        // The staging goes before the journal: a take-back stopped between them leaves a journal
        // whose staging is gone, which the next start settles by the receipt in the expansion's
        // folder, the one that stood before.
        for writes in WRITES {
            let (_dir, root) = installation();
            lay_n64(&root);
            let before = as_it_is(&root);
            let receipt = receipt_file(&root, N64);
            let fail = FailAt::new(FaultPoint::ExpansionCommit, 1);
            let stop = FailAt::new(FaultPoint::ExpansionRollback, 1);
            let faults = Faults(&[&fail, &stop]);
            let failure = writes.make(&root, &a_day_on(&faults)).unwrap_err();
            assert_eq!(failure.error.rule(), "io", "{writes:?}: {failure:?}");
            assert_eq!(failure.changes, Changes::Kept, "{writes:?}");
            assert_eq!(leftovers(&root), [n64_journal()], "{writes:?}");
            let journal = journal_at(&root, N64).unwrap();
            assert_eq!(journal["phase"], json!("swapping"), "{writes:?}");
            assert_eq!(journal["change"], json!(writes.change().as_str()));
            assert_eq!(receipt_file(&root, N64), receipt, "{writes:?}");
            assert_eq!(
                recovered_at(&root).n64,
                ExpansionRecovery::RolledBack { kept: Vec::new() },
                "{writes:?}"
            );
            assert_eq!(receipt_file(&root, N64), receipt, "{writes:?}");
            assert_eq!(as_it_is(&root), before, "{writes:?}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{writes:?}");
        }
    }

    #[test]
    fn a_failed_move_is_taken_back() {
        for writes in WRITES {
            let (_dir, root) = installation();
            lay_n64(&root);
            let before = as_it_is(&root);
            let refusing =
                |_: &Path, _: &Path| -> io::Result<()> { Err(io::Error::other("refused")) };
            let settings = ExpansionSettings {
                replace: &refusing,
                ..a_day_on(&NoFaults)
            };
            let failure = writes.make(&root, &settings).unwrap_err();
            match &failure.error {
                ExpansionError::Io { path, .. } => {
                    assert!(path.starts_with(root.join(STATE_DIR)), "{}", path.display());
                    assert!(path.ends_with(EXPANSION_RECEIPT), "{}", path.display());
                }
                other => panic!("{writes:?}: {other:?}"),
            }
            assert_eq!(failure.changes, Changes::RolledBack, "{writes:?}");
            assert_eq!(as_it_is(&root), before, "{writes:?}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{writes:?}");
        }
    }

    #[cfg(windows)]
    #[test]
    fn a_receipt_another_program_holds_is_in_use_where_it_stands() {
        let (_dir, root) = installation();
        lay_n64(&root);
        let before = as_it_is(&root);
        let receipt = receipt_at(&root, N64);
        // Held open, with the sharing the standard library opens every file with, for longer than
        // a move waits for a scanner: the receipt cannot be replaced, and the hold is told where
        // it is, not at the receipt the check staged.
        let held = fs::File::open(&receipt).unwrap();
        let failure = Writes::Check.make(&root, &a_day_on(&NoFaults)).unwrap_err();
        drop(held);
        match &failure.error {
            ExpansionError::InUse { path } => assert_eq!(*path, receipt),
            other => panic!("{other:?}"),
        }
        assert_eq!(failure.error.rule(), "inUse");
        assert_eq!(failure.changes, Changes::RolledBack);
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_failed_move_that_landed_is_the_change() {
        for writes in WRITES {
            let (_dir, root) = installation();
            let old = lay_n64(&root);
            // The move is made, and then answered with a failure, as a sync after it may.
            let refuse_after = |from: &Path, to: &Path| {
                replace(from, to)?;
                Err(io::Error::other("refused once made"))
            };
            let settings = ExpansionSettings {
                replace: &refuse_after,
                ..a_day_on(&NoFaults)
            };
            let written = writes.make(&root, &settings).unwrap();
            assert_eq!(written.notices, [], "{writes:?}");
            let written = written.receipt;
            assert_eq!(written, writes.written(&old), "{writes:?}");
            assert_eq!(receipt_file(&root, N64), receipt_bytes(&written));
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{writes:?}");
        }
    }

    #[test]
    fn a_failure_past_the_move_is_finished_by_the_next_start() {
        // Once the receipt is moved the change stands: what stops the cleanup is told, and
        // leaves the journal for the next start, which finds the change made.
        let cases = [
            (
                (FaultPoint::ExpansionPublish, 1),
                true,
                ExpansionRecovery::Finished,
            ),
            (
                (FaultPoint::ExpansionCleanup, 1),
                true,
                ExpansionRecovery::Finished,
            ),
            (
                (FaultPoint::ExpansionCleanup, 2),
                false,
                ExpansionRecovery::Nothing,
            ),
        ];
        for writes in WRITES {
            for ((point, at), left, recovery) in cases.clone() {
                let case = format!("{writes:?} at {point:?}:{at}");
                let (_dir, root) = installation();
                let old = lay_n64(&root);
                let fail = FailAt::new(point, at);
                let written = writes
                    .make(&root, &a_day_on(&fail))
                    .unwrap_or_else(|failure| panic!("{case}: {failure:?}"));
                assert!(
                    matches!(
                        written.notices.as_slice(),
                        [ExpansionNotice::CleanupLeft { .. }]
                    ),
                    "{case}: {:?}",
                    written.notices
                );
                let written = written.receipt;
                assert_eq!(written, writes.written(&old), "{case}");
                assert_eq!(receipt_file(&root, N64), receipt_bytes(&written), "{case}");
                assert_eq!(journal_at(&root, N64).is_some(), left, "{case}");
                assert_eq!(recovered_at(&root).n64, recovery, "{case}");
                assert_eq!(receipt_file(&root, N64), receipt_bytes(&written), "{case}");
                assert_eq!(leftovers(&root), Vec::<String>::new(), "{case}");
            }
        }
    }

    #[test]
    fn forget_removes_the_path_and_keeps_the_rest() {
        let dumps = Dumps::new();
        for expansion in Expansion::ALL {
            let (_dir, root) = installation();
            let (dump, trust) = dumps.of(expansion);
            let settings = ExpansionSettings {
                trust,
                ..standing_in(&NoFaults, &FOLDERS)
            };
            installed_with(&root, expansion, dump, &settings).unwrap();
            // Keys a later launcher added, at the top and in the source, which stay.
            let path = receipt_at(&root, expansion);
            let mut old: Value = serde_json::from_slice(&fs::read(&path).unwrap()).unwrap();
            old["addedLater"] = json!("kept");
            old["source"]["addedLater"] = json!(1);
            fs::write(&path, pretty_json(&old)).unwrap();
            assert!(old["source"]["path"].is_string(), "{old}");
            let mut expected = old.clone();
            expected["source"].as_object_mut().unwrap().remove("path");
            // What the journal lists as the one move is next.
            let seen = Mutex::new(None);
            let look = || {
                *seen.lock().unwrap() = journal_at(&root, expansion);
                Ok(())
            };
            let swapping = OnPass::new(FaultPoint::ExpansionCommit, 1, &look);
            let watched = ExpansionSettings {
                faults: &swapping,
                ..standing_in(&NoFaults, &FOLDERS)
            };
            let heard = Heard::new(&|_| {});
            let cancel = Cancel::default();
            let job = Job {
                cancel: &cancel,
                progress: &heard,
            };
            let done = forget_dump_with(&root, expansion, &running(), &job, &watched).unwrap();
            assert_eq!(done.notices, [], "{expansion:?}");
            assert_eq!(serde_json::to_value(&done.receipt).unwrap(), expected);
            let written: Value = serde_json::from_slice(&fs::read(&path).unwrap()).unwrap();
            assert_eq!(written, expected, "{expansion:?}");
            let journal = seen.lock().unwrap().take().unwrap();
            assert_eq!(journal["phase"], json!("swapping"), "{expansion:?}");
            assert_eq!(journal["change"], json!("forget"), "{expansion:?}");
            assert_eq!(journal["publish"], json!([EXPANSION_RECEIPT]));
            assert_eq!(journal["receipt"], expected, "{expansion:?}");
            assert_eq!(heard.phases(), [CHECK_INSTALLED.0, FORGET.0]);
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{expansion:?}");
            assert_state(&root, expansion, (ExpansionState::On, None));
            // Forgotten, there is nothing left to forget: the job ends at once.
            let bytes = fs::read(&path).unwrap();
            let heard = Heard::new(&|_| {});
            let job = Job {
                cancel: &cancel,
                progress: &heard,
            };
            let again = forget_dump_with(&root, expansion, &running(), &job, &settings).unwrap();
            assert_eq!(again, done, "{expansion:?}");
            assert_eq!(heard.phases(), [CHECK_INSTALLED.0]);
            assert_eq!(fs::read(&path).unwrap(), bytes, "{expansion:?}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{expansion:?}");
        }
    }

    #[test]
    fn a_left_journal_is_recovered_before_forget() {
        // A repair of the same expansion stopped once its journal recorded it staged: taken back
        // first, then the path forgotten from the receipt the rollback left.
        let (_dir, root) = installation();
        let old = lay_n64(&root);
        let tree = tree_entries(&tree_at(&root, N64));
        let journal = shaped(ExpansionChange::Repair, N64);
        let state = root.join(STATE_DIR);
        let staging = state.join(journal.staging.as_deref().unwrap());
        fs::create_dir_all(staging.join(EXTRACTED)).unwrap();
        fs::write(staging.join(EXTRACTED).join("staged.bin"), b"staged").unwrap();
        let retired = state.join(journal.retired.as_deref().unwrap());
        fs::create_dir(&retired).unwrap();
        write_journal(&root, N64, &journal_bytes(&journal));
        let rolled_back = AtomicBool::new(false);
        let note = || {
            rolled_back.store(true, Ordering::SeqCst);
            Ok(())
        };
        let first = OnPass::new(FaultPoint::ExpansionRollback, 1, &note);
        let laid = standing_in(&NoFaults, &FOLDERS);
        let settings = ExpansionSettings {
            recovery: UpdateSettings {
                faults: &first,
                ..laid.recovery
            },
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let done = forgot_with(&root, N64, &settings).unwrap();
        assert!(rolled_back.load(Ordering::SeqCst));
        assert_eq!(done.notices, []);
        let done = done.receipt;
        assert_eq!(done, forgotten(&old).unwrap());
        assert_eq!(receipt_file(&root, N64), receipt_bytes(&done));
        assert!(!staging.exists());
        assert!(!retired.exists());
        assert_eq!(tree_entries(&tree_at(&root, N64)), tree);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    /// An installation with the N64 expansion's tree that is on and its receipt, with `change`
    /// then made to what stands in the expansion's folder.
    fn changed(change: &dyn Fn(&Path)) -> Laid {
        let (dir, root) = installation();
        lay_out(&root, N64, TreeName::On);
        change(&root.join("n64"));
        (dir, root)
    }

    /// Holds the plan of the change `request` asks of the N64 expansion, a check or a forget, and
    /// the change itself, to refuse the folder `lay` lays out by the rule `rule`, neither changing
    /// anything in it or beside it; `what` names the case.
    fn agree(what: &str, rule: &str, request: ChangeRequest, lay: &dyn Fn() -> Laid) {
        let (dir, root) = lay();
        let before = contents(dir.path());
        let settings = standing_in(&NoFaults, &FOLDERS);
        let planned = plan_change_with(&root, N64, request, &running(), &settings);
        match planned {
            Err(error) => assert_eq!(error.rule(), rule, "{what}: the plan's {error:?}"),
            Ok(plan) => panic!("{what}: {plan:?}"),
        }
        assert_eq!(contents(dir.path()), before, "{what}: the plan");
        let cancel = Cancel::default();
        let job = quiet(&cancel);
        let made = match request {
            ChangeRequest::Check(tree) => {
                check_with(&root, N64, tree, &running(), &job, &settings).map(drop)
            }
            ChangeRequest::Forget => {
                forget_dump_with(&root, N64, &running(), &job, &settings).map(drop)
            }
            other => panic!("{other:?} writes no receipt anew"),
        };
        match made {
            Err(failure) => {
                assert_eq!(failure.error.rule(), rule, "{what}: {failure:?}");
                assert_eq!(failure.changes, Changes::None, "{what}");
            }
            Ok(()) => panic!("{what}: made"),
        }
        assert_eq!(contents(dir.path()), before, "{what}");
    }

    /// A refusal a change and its plan share: what it is, its rule, and what lays its folder
    /// out.
    type Refusal<'a> = (&'a str, &'a str, LaidBy<'a>);

    /// Runs `each` over the refusals a check and a forget share: a folder that is no installation
    /// of the launcher's, a later launcher's state, a launcher older than the installation, the
    /// expansion's own journal unreadable, nothing of the expansion's, what the launcher does not
    /// write at its names, links, and what other jobs left that the recovery refuses.
    fn shared_refusals(each: &dyn Fn(Refusal<'_>)) {
        let linked_root = || {
            let (dir, root) = changed(&|_| {});
            let linked = dir.path().join("linked");
            link_folder(&linked, &root).unwrap();
            (dir, linked)
        };
        let later_journal = || {
            let (dir, root) = changed(&|_| {});
            let later = json!({"schema": 1, "minLauncher": "9.0.0", "phase": "staged"});
            write_journal(&root, Expansion::Dreamcast, &pretty_json(&later));
            (dir, root)
        };
        let older_launcher = || {
            let (dir, root) = installation_of("1.0.0-beta.1");
            lay_out(&root, N64, TreeName::On);
            (dir, root)
        };
        let journal_unreadable = || {
            let (dir, root) = changed(&|_| {});
            write_journal(&root, N64, UNREADABLE_JOURNAL);
            (dir, root)
        };
        let linked_folder = || {
            let (dir, root) = installation();
            let elsewhere = dir.path().join("elsewhere");
            fs::create_dir(&elsewhere).unwrap();
            link_folder(&root.join("n64"), &elsewhere).unwrap();
            (dir, root)
        };
        let nothing = |folder: &Path| fs::remove_dir_all(folder).unwrap();
        let file_at_tree = |folder: &Path| {
            fs::write(folder.join(EXTRACTED_OFF), b"not a tree").unwrap();
        };
        let folder_at_receipt = |folder: &Path| {
            fs::remove_file(folder.join(EXPANSION_RECEIPT)).unwrap();
            fs::create_dir(folder.join(EXPANSION_RECEIPT)).unwrap();
        };
        let cases: [Refusal<'_>; 11] = [
            ("an alpha folder", "baseMissing", &|| no_installation(true)),
            ("an empty folder", "baseMissing", &|| no_installation(false)),
            ("a link to the installation", "baseMissing", &linked_root),
            (
                "a later launcher's journal",
                "newerLauncher",
                &later_journal,
            ),
            (
                "a launcher older than the installation",
                "olderLauncher",
                &older_launcher,
            ),
            (
                "its journal unreadable",
                "journalUnreadable",
                &journal_unreadable,
            ),
            ("nothing of the expansion", "absent", &|| changed(&nothing)),
            ("a file at the other tree's name", "foreign", &|| {
                changed(&file_at_tree)
            }),
            ("a folder at the receipt's name", "foreign", &|| {
                changed(&folder_at_receipt)
            }),
            ("a link at the tree's name", "links", &|| {
                changed(&|folder: &Path| link_at(folder, EXTRACTED))
            }),
            ("a link at the expansion's folder", "links", &linked_folder),
        ];
        for refusal in cases {
            each(refusal);
        }
        for (what, rule, leave) in LEFT_BY_OTHER_JOBS {
            each((what, rule, &|| {
                changed(&|folder: &Path| leave(folder.parent().unwrap()))
            }));
        }
    }

    #[test]
    fn every_refusal_of_a_check_is_its_plans() {
        shared_refusals(&|(what, rule, lay)| agree(what, rule, ChangeRequest::Check(None), lay));
        let tree_gone = |folder: &Path| fs::remove_dir_all(folder.join(EXTRACTED)).unwrap();
        let both = |folder: &Path| fs::create_dir(folder.join(EXTRACTED_OFF)).unwrap();
        let cases: [(&str, &str, ChangeRequest, LaidBy<'_>); 4] = [
            (
                "its receipt without a tree",
                "absent",
                ChangeRequest::Check(None),
                &|| changed(&tree_gone),
            ),
            (
                "the tree named missing",
                "absent",
                ChangeRequest::Check(Some(TreeName::Off)),
                &|| changed(&|_| {}),
            ),
            (
                "both trees, none named",
                "conflict",
                ChangeRequest::Check(None),
                &|| changed(&both),
            ),
            (
                "both trees, a link at the one named",
                "links",
                ChangeRequest::Check(Some(TreeName::On)),
                &|| {
                    changed(&|folder: &Path| {
                        both(folder);
                        link_at(folder, EXTRACTED);
                    })
                },
            ),
        ];
        for (what, rule, request, lay) in cases {
            agree(what, rule, request, lay);
        }
    }

    #[test]
    fn every_refusal_of_a_forget_is_its_plans() {
        shared_refusals(&|(what, rule, lay)| agree(what, rule, ChangeRequest::Forget, lay));
        let foreign = |folder: &Path| fs::remove_file(folder.join(EXPANSION_RECEIPT)).unwrap();
        let unreadable = |folder: &Path| {
            fs::write(folder.join(EXPANSION_RECEIPT), b"not json").unwrap();
        };
        let cases: [Refusal<'_>; 3] = [
            ("a tree without a receipt", "absent", &|| changed(&foreign)),
            (
                "a receipt that cannot be read",
                "receiptUnreadable",
                &|| changed(&unreadable),
            ),
            ("a receipt a later launcher wrote", "newerReceipt", &|| {
                changed(&newer_receipt)
            }),
        ];
        for (what, rule, lay) in cases {
            agree(what, rule, ChangeRequest::Forget, lay);
        }
    }

    #[cfg(unix)]
    #[test]
    fn another_device_is_refused() {
        use std::os::unix::fs::MetadataExt;

        for request in [ChangeRequest::Check(None), ChangeRequest::Forget] {
            let (_dir, root) = installation();
            lay_out(&root, N64, TreeName::On);
            let tree = tree_at(&root, N64);
            let device_of = |path: &Path| -> io::Result<u64> {
                let device = fs::metadata(path)?.dev();
                Ok(if path == tree { device + 1 } else { device })
            };
            let settings = ExpansionSettings {
                device_of: &device_of,
                ..standing_in(&NoFaults, &FOLDERS)
            };
            let planned = plan_change_with(&root, N64, request, &running(), &settings);
            assert!(
                matches!(&planned, Err(ExpansionError::OtherVolume { path }) if *path == tree),
                "{planned:?}"
            );
            let before = as_it_is(&root);
            let cancel = Cancel::default();
            let job = quiet(&cancel);
            let made = match request {
                ChangeRequest::Check(tree) => {
                    check_with(&root, N64, tree, &running(), &job, &settings).map(drop)
                }
                _ => forget_dump_with(&root, N64, &running(), &job, &settings).map(drop),
            };
            match refused(made, "otherVolume") {
                ExpansionError::OtherVolume { path } => assert_eq!(path, tree),
                other => panic!("{other:?}"),
            }
            assert_eq!(as_it_is(&root), before, "{request:?}");
        }
    }

    /// Holds `writes` to keep the system out of idle sleep while it runs, as read when its phase
    /// `phase` begins, and to ask no more of it once it ends.
    #[cfg(windows)]
    fn kept_awake(writes: Writes, phase: PhaseId) {
        use windows_sys::Win32::System::Power::{ES_CONTINUOUS, ES_SYSTEM_REQUIRED};

        use crate::platform;

        /// A progress that reads the thread's requests as the phase `at` begins.
        struct Awake {
            at: PhaseId,
            state: Mutex<Option<u32>>,
        }

        impl Progress for Awake {
            fn phase(&self, phase: PhaseId) {
                if phase == self.at {
                    *self.state.lock().unwrap() = Some(platform::execution_state());
                }
            }

            fn advance(&self, _: u64, _: u64, _: Option<&RelPath>) {}
        }

        let (_dir, root) = installation();
        lay_n64(&root);
        let before = platform::execution_state();
        let awake = Awake {
            at: phase,
            state: Mutex::new(None),
        };
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &awake,
        };
        writes.make_with(&root, &job, &a_day_on(&NoFaults)).unwrap();
        assert_eq!(
            *awake.state.lock().unwrap(),
            Some(ES_CONTINUOUS | ES_SYSTEM_REQUIRED),
            "{writes:?}"
        );
        assert_eq!(platform::execution_state(), before, "{writes:?}");
    }

    #[cfg(windows)]
    #[test]
    fn the_check_keeps_the_system_awake() {
        kept_awake(Writes::Check, VERIFY);
    }

    #[cfg(windows)]
    #[test]
    fn the_forget_keeps_the_system_awake() {
        kept_awake(Writes::Forget, FORGET);
    }

    /// The variable that makes a run of this test program check an expansion's tree from the
    /// system's default error mode, in `fails_critical_errors_without_a_dialog`. Unset, as in a
    /// run of the tests, that part does nothing.
    #[cfg(windows)]
    const ERROR_MODE_CHILD: &str = "GDL_EXPANSION_CHECK_ERROR_MODE_CHILD";

    /// The test that a child run of this program, started in the default error mode, runs alone.
    #[cfg(windows)]
    const CHECKING_TEST: &str = "expansions::check::tests::checking_from_the_default_error_mode";

    /// The variable that makes a run of this test program forget a dump's path from the system's
    /// default error mode, in `a_forget_fails_critical_errors_without_a_dialog`. Unset, as in a
    /// run of the tests, that part does nothing.
    #[cfg(windows)]
    const FORGET_ERROR_MODE_CHILD: &str = "GDL_EXPANSION_FORGET_ERROR_MODE_CHILD";

    /// The test that a child run of this program, started in the default error mode, runs alone to
    /// forget a dump's path.
    #[cfg(windows)]
    const FORGETTING_TEST: &str =
        "expansions::check::tests::forgetting_from_the_default_error_mode";

    /// The check is made in a child started in the system's default error mode, which shows
    /// critical errors, as a launcher started from Explorer is.
    #[cfg(windows)]
    #[test]
    fn fails_critical_errors_without_a_dialog() {
        crate::default_error_mode::run_in_default_error_mode(CHECKING_TEST, ERROR_MODE_CHILD);
    }

    /// The forget is made in a child started in the system's default error mode, as the check is
    /// in `fails_critical_errors_without_a_dialog`.
    #[cfg(windows)]
    #[test]
    fn a_forget_fails_critical_errors_without_a_dialog() {
        crate::default_error_mode::run_in_default_error_mode(
            FORGETTING_TEST,
            FORGET_ERROR_MODE_CHILD,
        );
    }

    /// The child's part of `fails_critical_errors_without_a_dialog`.
    #[cfg(windows)]
    #[test]
    fn checking_from_the_default_error_mode() {
        changed_from_the_default_error_mode(ERROR_MODE_CHILD, Writes::Check);
    }

    /// The child's part of `a_forget_fails_critical_errors_without_a_dialog`.
    #[cfg(windows)]
    #[test]
    fn forgetting_from_the_default_error_mode() {
        changed_from_the_default_error_mode(FORGET_ERROR_MODE_CHILD, Writes::Forget);
    }

    /// Lays out in the installation at `root`, without a job of the launcher's, the N64 tree an
    /// install of the fixture ROM writes, extracted in a staging of `dir`, and a receipt of it
    /// that remembers the ROM.
    #[cfg(windows)]
    pub(in crate::expansions) fn lay_n64_by_hand(dir: &Path, root: &Path) {
        use gdl_extract::{Strictness, check_n64, extract_n64};
        use gdl_files::{PAYLOAD_NAMES, Staging};
        use gdl_media::{N64Rom, identify};

        use crate::expansions::{EXPANSION_LAYOUT, ExpansionSource, VerifiedBy};

        let dump = n64_dump(root);
        let cancel = Cancel::default();
        let job = quiet(&cancel);
        let rom = N64Rom::open(&dump, &job).unwrap();
        let rom = check_n64(&rom, &Strictness::Script, &job).unwrap();
        let staging = Staging::create_in(dir, "tree-").unwrap();
        let top = RelPath::parse(EXTRACTED, &PAYLOAD_NAMES).unwrap();
        let written = extract_n64(&rom, &staging, &top, &job).unwrap();
        let folder = root.join("n64");
        fs::create_dir(&folder).unwrap();
        fs::rename(top.path_under(staging.path()), folder.join(EXTRACTED)).unwrap();
        let source = ExpansionSource::cartridge(&identify(&dump).unwrap().source, &dump).unwrap();
        let receipt = ExpansionReceipt::installed(
            N64,
            source,
            VerifiedBy::Cartridge,
            &[(N64_MANIFEST, written.manifest_sha256)],
            &running(),
            SystemTime::now(),
            EXPANSION_LAYOUT,
        );
        fs::write(folder.join(EXPANSION_RECEIPT), receipt_bytes(&receipt)).unwrap();
    }

    /// In a child run with the variable `child` set, makes `writes` over the N64 expansion, laid
    /// out by hand so that no job has run in the child before the change, holds the process's
    /// error mode to fail critical errors from before the change's first look on, and ends the
    /// child with [`ERROR_MODE_CHECKED`]; without the variable it does nothing.
    ///
    /// [`ERROR_MODE_CHECKED`]: crate::default_error_mode::ERROR_MODE_CHECKED
    #[cfg(windows)]
    fn changed_from_the_default_error_mode(child: &str, writes: Writes) {
        use windows_sys::Win32::System::Diagnostics::Debug::SEM_FAILCRITICALERRORS;

        use crate::default_error_mode::{ERROR_MODE_CHECKED, started_in_default_error_mode};
        use crate::platform::error_mode;

        /// A progress that reads the process's error mode as the change's first phase begins,
        /// before the change looks at the folder.
        #[derive(Default)]
        struct Mode {
            at_phase: Mutex<Option<u32>>,
        }

        impl Progress for Mode {
            fn phase(&self, phase: PhaseId) {
                if phase == CHECK_INSTALLED {
                    *self.at_phase.lock().unwrap() = Some(error_mode());
                }
            }

            fn advance(&self, _: u64, _: u64, _: Option<&RelPath>) {}
        }

        let Some(started) = started_in_default_error_mode(child) else {
            return;
        };
        let (dir, root) = installation();
        lay_n64_by_hand(dir.path(), &root);
        let mode = Mode::default();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &mode,
        };
        let written = writes.make_with(&root, &job, &a_day_on(&NoFaults)).unwrap();
        assert!(written.receipt.intact, "{written:?}");
        // Critical errors fail calls from before the change's first look on, and the rest of the
        // mode is as it was.
        let failing = started | SEM_FAILCRITICALERRORS;
        assert_eq!(*mode.at_phase.lock().unwrap(), Some(failing));
        assert_eq!(error_mode(), failing);
        // Removed before the exit, which runs no destructor.
        dir.close().unwrap();
        std::process::exit(ERROR_MODE_CHECKED);
    }
}
