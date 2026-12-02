//! Adopting an expansion's tree that stands without a receipt, as one the extraction scripts wrote
//! and the player copied into the installation by hand stands: the folder judged under the
//! installation's lock once whatever jobs were left in it are recovered, and, once the game is
//! closed, the tree read against its manifests, and a Dreamcast tree against the trust's
//! fingerprints too. A tree found whole is given a receipt that names no dump, made new in a
//! staging of the launcher's state and moved where none stands under a journal that lists that one
//! move; a damaged one is left as it stands. The tree, and every other name in the expansion's
//! folder, never change.

use std::path::Path;

use gdl_extract::{Expansion, verify_tree};
use gdl_files::Job;
use gdl_release::Version;

use super::check::{verify_failure, write_receipt};
use super::install::{game_closed, judged_under_lock, unchanged};
use super::journal::ExpansionChange;
use super::judge::Judging;
use super::plan::ChangeRequest;
use super::receipt::ExpansionReceipt;
use super::settings::ExpansionSettings;
use super::swap::Swap;
use super::{ADOPT, ExpansionError, ExpansionFailure, VERIFY};
use crate::awake::keep_awake;
#[cfg(windows)]
use crate::platform;
use crate::update::CHECK_INSTALLED;

/// Adopts `expansion`'s tree in the installation at `root`, the one tree that stands there without
/// a receipt, for the launcher of version `running`, its progress and cancel taken from `job`, once
/// the tree checks whole, and gives the receipt written beside it. The system is kept out of idle
/// sleep while it runs, and on Windows set to fail a call that meets a critical error rather than
/// show a dialog. Each phase is told once, as it begins:
///
/// 1. `checkInstalled`: the installation's lock taken, held for while another job has it; under
///    it, whatever jobs were left in the folder recovered first, held for while the game runs
///    where a journal stands, an interrupted change to this expansion that the recovery left as
///    it stood refusing the adoption as [`ExpansionError::Left`], one to the other expansion
///    refusing nothing; then the folder judged as [`plan_change`](fn@super::plan_change) judges an
///    adoption: an installation the launcher made and may change, the expansion's own journal
///    readable, the launcher's names in the expansion's folder as the change can take them, one
///    tree standing, [`ExpansionError::Absent`] where none does and [`ExpansionError::Conflict`]
///    where both do, and no receipt beside it, [`ExpansionError::Present`] where one stands,
///    whether it reads or not, and [`ExpansionError::NewerReceipt`] where a later launcher wrote
///    it; and on Unix the expansion's folder on the device of the launcher's state.
/// 2. `verify`: the game found closed at the installation's top, held for while it runs; then the
///    tree read against its manifests, and a Dreamcast tree against the trust's fingerprints too,
///    as [`verify_tree`] reads one: a tree it cannot read is refused as
///    [`ExpansionError::Verify`], and one it finds damaged as [`ExpansionError::Damaged`].
/// 3. `adopt`: the job's cancel looked at once more; then the receipt written beside the tree,
///    naming no dump, recording how far the check held the tree and the digest of each manifest
///    as it read them, and moved where none stands by a move that never replaces what is there.
///
/// The adoption can be cancelled while it holds, for the lock or for the game, while it reads the
/// tree and once it has read it, until it begins to write the receipt, a cancel changing nothing:
/// [`ExpansionError::Cancelled`], with [`Changes::None`]. The receipt is made new in a staging of
/// the launcher's state, which a failure before the journal is written removes: [`Changes::None`],
/// or [`Changes::Kept`] where the system keeps it, which the next start sweeps. A failure from the
/// journal on, before the receipt is moved into place, takes the change back, the staging removed
/// and then the journal, and the installation is as it was: [`Changes::RolledBack`]; one that stops
/// while it does leaves the journal for the next start, which finds no receipt beside the tree and
/// so the adoption never made: [`Changes::Kept`]. A receipt found where the adoption's goes, put
/// there since the folder was judged, refuses the move as [`ExpansionError::Present`], and the
/// adoption is taken back, that receipt left as it stands. A move that answers a failure stands all
/// the same when the staging no longer holds the receipt and the expansion's folder holds the new
/// one. Past the move nothing fails the adoption: what stops the staging's or the journal's removal
/// leaves the journal for the next start, which finds the adoption made.
///
/// [`Changes::None`]: crate::install::Changes::None
/// [`Changes::Kept`]: crate::install::Changes::Kept
/// [`Changes::RolledBack`]: crate::install::Changes::RolledBack
pub fn adopt(
    root: &Path,
    expansion: Expansion,
    running: &Version,
    job: &Job<'_>,
) -> Result<ExpansionReceipt, ExpansionFailure> {
    adopt_with(root, expansion, running, job, &ExpansionSettings::shipped())
}

/// Adopts the tree as [`adopt`] does, asking the world beyond the folder through `settings`.
pub(crate) fn adopt_with(
    root: &Path,
    expansion: Expansion,
    running: &Version,
    job: &Job<'_>,
    settings: &ExpansionSettings<'_>,
) -> Result<ExpansionReceipt, ExpansionFailure> {
    #[cfg(windows)]
    platform::fail_critical_errors();
    let _awake = keep_awake();
    job.progress.phase(CHECK_INSTALLED);
    let judging = Judging::Request(ChangeRequest::Adopt);
    let (_lock, judged) =
        judged_under_lock(root, expansion, judging, running, job, settings).map_err(unchanged)?;
    job.progress.phase(VERIFY);
    game_closed(&judged.root, job, settings).map_err(unchanged)?;
    let top = judged
        .root
        .join(expansion.as_str())
        .join(judged.tree.as_str());
    // An N64 tree holds no disc's files, so fingerprints given for it would all be damage.
    let fingerprints = match expansion {
        Expansion::N64 => None,
        Expansion::Dreamcast => settings.trust.fingerprints.as_ref(),
    };
    // Reading the tree moves nothing, so a cancel while it is read, or once it was, writes nothing.
    let report = verify_tree(&top, expansion, fingerprints, job)
        .map_err(|error| unchanged(verify_failure(error)))?;
    if !report.is_intact() {
        return Err(unchanged(ExpansionError::Damaged {
            damage: report.damage.len(),
        }));
    }
    job.progress.phase(ADOPT);
    job.cancel
        .check()
        .map_err(|_| unchanged(ExpansionError::Cancelled))?;
    let receipt = ExpansionReceipt::adopted(&report, running, (settings.clock)(), settings.layout);
    write_receipt(
        &judged,
        expansion,
        ExpansionChange::Adopt,
        &receipt,
        settings,
        &Swap::new(&judged.root, expansion, settings),
    )
    .map_err(|failure| ExpansionFailure {
        error: present_if_taken(failure.error),
        changes: failure.changes,
    })?;
    Ok(receipt)
}

/// What an adoption's failure is once it began to write its receipt: a name found where the
/// receipt goes, which the move refuses since it never replaces what is there, is a receipt put
/// there since the folder was judged, [`ExpansionError::Present`]; anything else is its own.
fn present_if_taken(error: ExpansionError) -> ExpansionError {
    match error {
        ExpansionError::Inconsistent { .. } => ExpansionError::Present,
        error => error,
    }
}

#[cfg(test)]
mod tests {
    use std::fmt::Debug;
    use std::fs;
    use std::io;
    use std::path::Path;
    use std::sync::Mutex;
    use std::sync::atomic::{AtomicBool, Ordering};

    use gdl_extract::{DamageKind, Expansion, N64_MANIFEST, verify_tree};
    use gdl_files::{Cancel, Hold, Job, PhaseId, Progress, RelPath, rename_noreplace, state_json};
    use gdl_fixtures::{link_folder, pretty_json, snapshot, tree_entries};
    use serde_json::{Value, json};

    use super::adopt_with;
    use crate::expansions::install::tests::{
        Dumps, FOLDERS, Heard, Told, UNREADABLE_JOURNAL, as_it_is, contents, installed,
        installed_with, journal_at, leftovers, n64_dump, quiet, recovered_at, standing_in, tree_at,
    };
    use crate::expansions::journal::tests::{running, write_journal};
    use crate::expansions::plan::plan_change_with;
    use crate::expansions::remove::tests::{Laid, link_at, newer_receipt, no_installation};
    use crate::expansions::settings::ExpansionSettings;
    use crate::expansions::status::tests::{
        install as lay_out, installation, installation_of, receipt_at,
    };
    use crate::expansions::{
        ADOPT, ChangeRequest, EXPANSION_LAYOUT, EXPANSION_RECEIPT, EXTRACTED, EXTRACTED_OFF,
        ExpansionError, ExpansionFailure, ExpansionReceipt, ExpansionState,
        MAX_EXPANSION_RECEIPT_LEN, N64_JOURNAL, StatusReason, TreeName, VERIFY, VerifiedBy,
        staging_prefix, status,
    };
    use crate::faults::{FailAt, FaultPoint, FaultPoints, Faults, NoFaults, OnPass};
    use crate::folder::{JOURNAL_DIR, STATE_DIR};
    use crate::install::Changes;
    use crate::probe::GameUseError;
    use crate::recover::ExpansionRecovery;
    use crate::update::CHECK_INSTALLED;

    /// The expansion most of the tests adopt a tree of.
    const N64: Expansion = Expansion::N64;

    /// What lays out a folder for a refusal.
    type LaidBy<'a> = &'a dyn Fn() -> Laid;

    /// Adopts `expansion`'s tree in the installation at `root`, asking the world through
    /// `settings`, with a job nothing cancels and nobody follows.
    fn adopted_with(
        root: &Path,
        expansion: Expansion,
        settings: &ExpansionSettings<'_>,
    ) -> Result<ExpansionReceipt, ExpansionFailure> {
        let cancel = Cancel::default();
        adopt_with(root, expansion, &running(), &quiet(&cancel), settings)
    }

    /// Adopts as [`adopted_with`] does, with the world as the tests give it, `faults` passed.
    fn adopted(
        root: &Path,
        faults: &dyn FaultPoints,
    ) -> Result<ExpansionReceipt, ExpansionFailure> {
        adopted_with(root, N64, &standing_in(faults, &FOLDERS))
    }

    /// Installs the N64 expansion into the installation at `root` from the fixture ROM beside it,
    /// as the job does, and takes its receipt away: the tree a player copied in by hand from what
    /// the extraction scripts wrote, which the launcher wrote no receipt for.
    fn lay_foreign(root: &Path) {
        installed(root, N64, &n64_dump(root)).unwrap();
        fs::remove_file(receipt_at(root, N64)).unwrap();
    }

    /// The bytes of `receipt` as its file holds it.
    fn receipt_bytes(receipt: &ExpansionReceipt) -> Vec<u8> {
        state_json(
            receipt,
            MAX_EXPANSION_RECEIPT_LEN,
            Path::new(EXPANSION_RECEIPT),
        )
        .unwrap()
    }

    /// The failure `result` gave, which must leave nothing changed and be of the rule `rule`.
    #[track_caller]
    fn refused<T: Debug>(result: Result<T, ExpansionFailure>, rule: &str) -> ExpansionError {
        match result {
            Err(failure) => {
                assert_eq!(failure.error.rule(), rule, "{failure:?}");
                assert_eq!(failure.changes, Changes::None, "{failure:?}");
                failure.error
            }
            Ok(done) => panic!("{done:?}"),
        }
    }

    /// Holds the status of `expansion` in the installation at `root` to be of the state and the
    /// reason `state` gives.
    #[track_caller]
    fn assert_state(
        root: &Path,
        expansion: Expansion,
        state: (ExpansionState, Option<StatusReason>),
    ) {
        let status = status(root, expansion, &running());
        assert_eq!((status.state, status.reason), state, "{status:?}");
    }

    /// The N64 expansion's journal, as [`leftovers`] lists it.
    fn n64_journal() -> String {
        format!("{JOURNAL_DIR}/{N64_JOURNAL}")
    }

    /// Holds the receipt `adopted` to be one of a tree adopted as it was found: no dump named,
    /// held as far as `verified` says, written by this launcher in the current layout and whole.
    #[track_caller]
    fn holds_as_adopted(adopted: &ExpansionReceipt, verified: VerifiedBy) {
        assert_eq!(adopted.source, None, "{adopted:?}");
        assert_eq!(adopted.verified, verified.as_str(), "{adopted:?}");
        assert_eq!(adopted.launcher, running().to_string(), "{adopted:?}");
        assert_eq!(adopted.layout, EXPANSION_LAYOUT, "{adopted:?}");
        assert_eq!(adopted.installed, adopted.checked, "{adopted:?}");
        assert!(adopted.intact, "{adopted:?}");
    }

    #[test]
    fn a_foreign_tree_is_detected_verified_and_adopted() {
        let dumps = Dumps::new();
        for (expansion, verified) in [
            (Expansion::N64, VerifiedBy::Manifests),
            (Expansion::Dreamcast, VerifiedBy::Fingerprints),
        ] {
            let (_dir, root) = installation();
            let (dump, trust) = dumps.of(expansion);
            let laid = ExpansionSettings {
                trust: trust.clone(),
                ..standing_in(&NoFaults, &FOLDERS)
            };
            let installed = installed_with(&root, expansion, dump, &laid)
                .unwrap()
                .receipt;
            fs::remove_file(receipt_at(&root, expansion)).unwrap();
            let folder = root.join(expansion.as_str());
            fs::write(folder.join("notes.txt"), b"the player's").unwrap();
            assert_state(&root, expansion, (ExpansionState::Foreign, None));
            let top = folder.join(EXTRACTED);
            let tree = tree_entries(&top);
            // What the journal lists as the one move is next.
            let seen = Mutex::new(None);
            let look = || {
                *seen.lock().unwrap() = journal_at(&root, expansion);
                Ok(())
            };
            let swapping = OnPass::new(FaultPoint::ExpansionCommit, 1, &look);
            let settings = ExpansionSettings {
                trust: trust.clone(),
                ..standing_in(&swapping, &FOLDERS)
            };
            let heard = Heard::new(&|_| {});
            let cancel = Cancel::default();
            let job = Job {
                cancel: &cancel,
                progress: &heard,
            };
            let done = adopt_with(&root, expansion, &running(), &job, &settings).unwrap();
            // The receipt records the tree as a check of it reads it, at the settings' time.
            let fingerprints = match expansion {
                Expansion::N64 => None,
                Expansion::Dreamcast => trust.fingerprints.as_ref(),
            };
            let report = verify_tree(&top, expansion, fingerprints, &quiet(&cancel)).unwrap();
            let expected = ExpansionReceipt::adopted(
                &report,
                &running(),
                (settings.clock)(),
                EXPANSION_LAYOUT,
            );
            assert_eq!(done, expected, "{expansion:?}");
            holds_as_adopted(&done, verified);
            // The manifests it pins are those the extraction wrote.
            assert_eq!(done.manifests, installed.manifests, "{expansion:?}");
            assert_eq!(
                fs::read(receipt_at(&root, expansion)).unwrap(),
                receipt_bytes(&expected)
            );
            let journal = seen.lock().unwrap().take().unwrap();
            assert_eq!(journal["phase"], json!("swapping"), "{expansion:?}");
            assert_eq!(journal["change"], json!("adopt"), "{expansion:?}");
            assert_eq!(journal["platform"], json!(expansion.as_str()));
            assert_eq!(journal["retire"], json!([]), "{expansion:?}");
            assert_eq!(journal["publish"], json!([EXPANSION_RECEIPT]));
            assert_eq!(journal["madeFolder"], json!(false), "{expansion:?}");
            assert_eq!(journal.get("retired"), None, "{expansion:?}");
            assert_eq!(journal["receipt"], serde_json::to_value(&expected).unwrap());
            let staging = journal["staging"].as_str().unwrap();
            assert!(staging.starts_with(staging_prefix(expansion)), "{staging}");
            // The tree is read, never written, and the player's file stays.
            assert_eq!(tree_entries(&top), tree, "{expansion:?}");
            assert_eq!(fs::read(folder.join("notes.txt")).unwrap(), b"the player's");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{expansion:?}");
            assert_eq!(heard.phases(), [CHECK_INSTALLED.0, VERIFY.0, ADOPT.0]);
            assert_eq!(heard.holds(), []);
            assert_state(&root, expansion, (ExpansionState::On, None));
        }
    }

    #[test]
    fn a_foreign_tree_that_is_off_is_adopted_off() {
        let (_dir, root) = installation();
        lay_foreign(&root);
        let folder = root.join("n64");
        fs::rename(folder.join(EXTRACTED), folder.join(EXTRACTED_OFF)).unwrap();
        let tree = tree_entries(&folder.join(EXTRACTED_OFF));
        let done = adopted(&root, &NoFaults).unwrap();
        holds_as_adopted(&done, VerifiedBy::Manifests);
        assert_eq!(tree_entries(&folder.join(EXTRACTED_OFF)), tree);
        assert!(!folder.join(EXTRACTED).exists());
        assert_state(&root, N64, (ExpansionState::Off, None));
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_damaged_foreign_tree_is_not_adopted() {
        let (_dir, root) = installation();
        lay_foreign(&root);
        let tree = tree_at(&root, N64);
        // A file the manifest lists, of the size it records but not of its bytes.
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
        // The check names the file and what is wrong with it.
        let cancel = Cancel::default();
        let file = tree.join(&listed);
        let mut bytes = fs::read(&file).unwrap();
        bytes[0] ^= 0xFF;
        fs::write(&file, &bytes).unwrap();
        let report = verify_tree(&tree, N64, None, &quiet(&cancel)).unwrap();
        assert!(
            report
                .damage
                .iter()
                .any(|damage| damage.path == listed && damage.kind == DamageKind::Digest),
            "{:?}",
            report.damage
        );
        let before = as_it_is(&root);
        match refused(adopted(&root, &NoFaults), "damaged") {
            ExpansionError::Damaged { damage } => assert_eq!(damage, report.damage.len()),
            other => panic!("{other:?}"),
        }
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
        assert_state(&root, N64, (ExpansionState::Foreign, None));
        // A tree whose manifest is gone cannot be read as a tree at all.
        fs::remove_file(tree.join(N64_MANIFEST)).unwrap();
        let before = as_it_is(&root);
        let error = refused(adopted(&root, &NoFaults), "manifest");
        assert!(matches!(error, ExpansionError::Verify(_)), "{error:?}");
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_tree_that_gained_a_receipt_meanwhile_is_present() {
        // Another's receipt put beside the tree once the folder was judged and the journal
        // written: the move that never replaces what is there refuses, and the adoption is taken
        // back, that receipt left as it stands.
        let (_dir, root) = installation();
        lay_foreign(&root);
        let tree = tree_entries(&tree_at(&root, N64));
        let receipt = receipt_at(&root, N64);
        let plant = || fs::write(&receipt, b"another's");
        let meanwhile = OnPass::new(FaultPoint::ExpansionCommit, 1, &plant);
        let failure = adopted(&root, &meanwhile).unwrap_err();
        assert!(
            matches!(failure.error, ExpansionError::Present),
            "{failure:?}"
        );
        assert_eq!(failure.error.rule(), "present");
        assert_eq!(failure.changes, Changes::RolledBack);
        assert_eq!(fs::read(&receipt).unwrap(), b"another's");
        assert_eq!(tree_entries(&tree_at(&root, N64)), tree);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn the_game_running_holds_the_adoption() {
        let (_dir, root) = installation();
        lay_foreign(&root);
        let folder_before = snapshot(&root.join("n64")).unwrap();
        // The game runs until the player is told the adoption waits for it, and closes it then.
        let running_game = AtomicBool::new(true);
        let seen = Mutex::new(None);
        let close = |_: Hold| {
            let folder = snapshot(&root.join("n64")).unwrap();
            *seen.lock().unwrap() = Some((leftovers(&root), folder));
            running_game.store(false, Ordering::SeqCst);
        };
        let heard = Heard::new(&close);
        let game = |_: &Path| {
            if running_game.load(Ordering::SeqCst) {
                Err(GameUseError::Running)
            } else {
                Ok(())
            }
        };
        let settings = ExpansionSettings {
            game_closed: &game,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &heard,
        };
        let done = adopt_with(&root, N64, &running(), &job, &settings);
        assert!(done.is_ok(), "{done:?}");
        assert_eq!(
            heard.holds(),
            [Told::Held(Hold::GameRunning), Told::Resumed]
        );
        // It held before it wrote anything, the expansion's folder as it was.
        assert_eq!(
            *seen.lock().unwrap(),
            Some((Vec::<String>::new(), folder_before))
        );
        assert_eq!(heard.phases(), [CHECK_INSTALLED.0, VERIFY.0, ADOPT.0]);
        assert_state(&root, N64, (ExpansionState::On, None));
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_cancel_while_held_for_the_game_changes_nothing() {
        let (_dir, root) = installation();
        lay_foreign(&root);
        let before = as_it_is(&root);
        let cancel = Cancel::default();
        let stop = |_: Hold| cancel.cancel();
        let heard = Heard::new(&stop);
        let game = |_: &Path| -> Result<(), GameUseError> { Err(GameUseError::Running) };
        let settings = ExpansionSettings {
            game_closed: &game,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let job = Job {
            cancel: &cancel,
            progress: &heard,
        };
        let error = refused(
            adopt_with(&root, N64, &running(), &job, &settings),
            "cancelled",
        );
        assert!(matches!(error, ExpansionError::Cancelled), "{error:?}");
        assert_eq!(heard.holds(), [Told::Held(Hold::GameRunning)]);
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_cancel_while_the_tree_is_read_or_once_it_is_writes_nothing() {
        /// A progress that cancels the job as the phase `at` begins: the adoption's read of the
        /// tree, which looks at the cancel before it lists the tree's first folder, or the
        /// adoption's write, once the tree was read whole.
        struct CancelAt<'a> {
            cancel: &'a Cancel,
            at: PhaseId,
        }

        impl Progress for CancelAt<'_> {
            fn phase(&self, phase: PhaseId) {
                if phase == self.at {
                    self.cancel.cancel();
                }
            }

            fn advance(&self, _: u64, _: u64, _: Option<&RelPath>) {}
        }

        for at in [VERIFY, ADOPT] {
            let (_dir, root) = installation();
            lay_foreign(&root);
            let before = as_it_is(&root);
            let cancel = Cancel::default();
            let progress = CancelAt {
                cancel: &cancel,
                at,
            };
            let job = Job {
                cancel: &cancel,
                progress: &progress,
            };
            let settings = standing_in(&NoFaults, &FOLDERS);
            let error = refused(
                adopt_with(&root, N64, &running(), &job, &settings),
                "cancelled",
            );
            assert!(
                matches!(error, ExpansionError::Cancelled),
                "{at:?}: {error:?}"
            );
            assert_eq!(as_it_is(&root), before, "{at:?}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{at:?}");
            assert_state(&root, N64, (ExpansionState::Foreign, None));
        }
    }

    #[test]
    fn a_failure_before_the_journal_writes_nothing() {
        let (_dir, root) = installation();
        lay_foreign(&root);
        let before = as_it_is(&root);
        let fail = FailAt::new(FaultPoint::ExpansionStage, 1);
        let failure = adopted(&root, &fail).unwrap_err();
        assert_eq!(failure.error.rule(), "io", "{failure:?}");
        assert_eq!(failure.changes, Changes::None);
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_failure_before_the_move_takes_the_staging_back_and_then_the_journal() {
        let (_dir, root) = installation();
        lay_foreign(&root);
        let before = as_it_is(&root);
        // What is left as each step of taking the adoption back is passed.
        let seen = Mutex::new(Vec::new());
        let look = || {
            seen.lock().unwrap().push(leftovers(&root));
            Ok(())
        };
        let fail = FailAt::new(FaultPoint::ExpansionCommit, 1);
        let first = OnPass::new(FaultPoint::ExpansionRollback, 1, &look);
        let second = OnPass::new(FaultPoint::ExpansionRollback, 2, &look);
        let failure = adopted(&root, &Faults(&[&fail, &first, &second])).unwrap_err();
        assert_eq!(failure.error.rule(), "io", "{failure:?}");
        assert_eq!(failure.changes, Changes::RolledBack);
        assert_eq!(*seen.lock().unwrap(), [vec![n64_journal()], Vec::new()]);
        assert_eq!(as_it_is(&root), before);
    }

    #[test]
    fn a_take_back_stopped_between_its_staging_and_its_journal_is_settled_by_the_next_start() {
        // The staging goes before the journal: a take-back stopped between them leaves a journal
        // whose staging is gone, or stands holding nothing, which the next start settles by the
        // receipt in the expansion's folder: none, as before the adoption, so it never was made.
        for emptied in [false, true] {
            let (_dir, root) = installation();
            lay_foreign(&root);
            let before = as_it_is(&root);
            let fail = FailAt::new(FaultPoint::ExpansionCommit, 1);
            let stop = FailAt::new(FaultPoint::ExpansionRollback, 1);
            let failure = adopted(&root, &Faults(&[&fail, &stop])).unwrap_err();
            assert_eq!(failure.error.rule(), "io", "{emptied}: {failure:?}");
            assert_eq!(failure.changes, Changes::Kept, "{emptied}");
            assert_eq!(leftovers(&root), [n64_journal()], "{emptied}");
            let journal = journal_at(&root, N64).unwrap();
            assert_eq!(journal["phase"], json!("swapping"), "{emptied}");
            assert_eq!(journal["change"], json!("adopt"), "{emptied}");
            let staging = root
                .join(STATE_DIR)
                .join(journal["staging"].as_str().unwrap());
            assert!(!staging.exists(), "{emptied}");
            if emptied {
                fs::create_dir(&staging).unwrap();
            }
            assert!(!receipt_at(&root, N64).exists(), "{emptied}");
            assert_eq!(
                recovered_at(&root).n64,
                ExpansionRecovery::RolledBack { kept: Vec::new() },
                "{emptied}"
            );
            assert!(!receipt_at(&root, N64).exists(), "{emptied}");
            assert_eq!(as_it_is(&root), before, "{emptied}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{emptied}");
            assert_state(&root, N64, (ExpansionState::Foreign, None));
        }
    }

    #[test]
    fn a_failed_move_is_taken_back() {
        let (_dir, root) = installation();
        lay_foreign(&root);
        let before = as_it_is(&root);
        let refusing = |_: &Path, _: &Path| -> io::Result<()> { Err(io::Error::other("refused")) };
        let settings = ExpansionSettings {
            rename: &refusing,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let failure = adopted_with(&root, N64, &settings).unwrap_err();
        match &failure.error {
            ExpansionError::Io { path, .. } => {
                assert!(path.starts_with(root.join(STATE_DIR)), "{}", path.display());
                assert!(path.ends_with(EXPANSION_RECEIPT), "{}", path.display());
            }
            other => panic!("{other:?}"),
        }
        assert_eq!(failure.changes, Changes::RolledBack);
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_failed_move_that_landed_is_the_adoption() {
        let (_dir, root) = installation();
        lay_foreign(&root);
        // The move is made, and then answered with a failure, as a sync after it may.
        let refuse_after = |from: &Path, to: &Path| {
            rename_noreplace(from, to)?;
            Err(io::Error::other("refused once made"))
        };
        let settings = ExpansionSettings {
            rename: &refuse_after,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let done = adopted_with(&root, N64, &settings).unwrap();
        holds_as_adopted(&done, VerifiedBy::Manifests);
        assert_eq!(
            fs::read(receipt_at(&root, N64)).unwrap(),
            receipt_bytes(&done)
        );
        assert_eq!(leftovers(&root), Vec::<String>::new());
        assert_state(&root, N64, (ExpansionState::On, None));
    }

    #[test]
    fn a_failure_past_the_move_is_finished_by_the_next_start() {
        // Once the receipt is moved the adoption stands: what stops the cleanup leaves the
        // journal for the next start, which finds the receipt in place.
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
        for ((point, at), left, recovery) in cases {
            let case = format!("{point:?}:{at}");
            let (_dir, root) = installation();
            lay_foreign(&root);
            let fail = FailAt::new(point, at);
            let done =
                adopted(&root, &fail).unwrap_or_else(|failure| panic!("{case}: {failure:?}"));
            holds_as_adopted(&done, VerifiedBy::Manifests);
            let bytes = receipt_bytes(&done);
            assert_eq!(fs::read(receipt_at(&root, N64)).unwrap(), bytes, "{case}");
            assert_eq!(journal_at(&root, N64).is_some(), left, "{case}");
            assert_eq!(recovered_at(&root).n64, recovery, "{case}");
            assert_eq!(fs::read(receipt_at(&root, N64)).unwrap(), bytes, "{case}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{case}");
            assert_state(&root, N64, (ExpansionState::On, None));
        }
    }

    /// An installation with the N64 expansion's tree that is on and no receipt beside it, with
    /// `change` then made to what stands in the expansion's folder.
    fn foreign(change: &dyn Fn(&Path)) -> Laid {
        let (dir, root) = installation();
        lay_out(&root, N64, TreeName::On);
        fs::remove_file(receipt_at(&root, N64)).unwrap();
        change(&root.join("n64"));
        (dir, root)
    }

    /// An installation with the N64 expansion's tree that is on and its receipt beside it, with
    /// `change` then made to what stands in the expansion's folder.
    fn receipted(change: &dyn Fn(&Path)) -> Laid {
        let (dir, root) = installation();
        lay_out(&root, N64, TreeName::On);
        change(&root.join("n64"));
        (dir, root)
    }

    /// Holds the plan of an adoption of the N64 expansion's tree, and the adoption itself, to
    /// refuse the folder `lay` lays out by the rule `rule`, neither changing anything in it or
    /// beside it; `what` names the case.
    fn agree(what: &str, rule: &str, lay: LaidBy<'_>) {
        let (dir, root) = lay();
        let before = contents(dir.path());
        let settings = standing_in(&NoFaults, &FOLDERS);
        let planned = plan_change_with(&root, N64, ChangeRequest::Adopt, &running(), &settings);
        match planned {
            Err(error) => assert_eq!(error.rule(), rule, "{what}: the plan's {error:?}"),
            Ok(plan) => panic!("{what}: {plan:?}"),
        }
        assert_eq!(contents(dir.path()), before, "{what}: the plan");
        match adopted_with(&root, N64, &settings) {
            Err(failure) => {
                assert_eq!(failure.error.rule(), rule, "{what}: {failure:?}");
                assert_eq!(failure.changes, Changes::None, "{what}");
            }
            Ok(done) => panic!("{what}: {done:?}"),
        }
        assert_eq!(contents(dir.path()), before, "{what}");
    }

    #[test]
    fn every_refusal_of_an_adoption_is_its_plans() {
        let linked_root = || {
            let (dir, root) = foreign(&|_| {});
            let linked = dir.path().join("linked");
            link_folder(&linked, &root).unwrap();
            (dir, linked)
        };
        let later_journal = || {
            let (dir, root) = foreign(&|_| {});
            let later = json!({"schema": 1, "minLauncher": "9.0.0", "phase": "staged"});
            write_journal(&root, Expansion::Dreamcast, &pretty_json(&later));
            (dir, root)
        };
        let older_launcher = || {
            let (dir, root) = installation_of("1.0.0-beta.1");
            lay_out(&root, N64, TreeName::On);
            fs::remove_file(receipt_at(&root, N64)).unwrap();
            (dir, root)
        };
        let journal_unreadable = || {
            let (dir, root) = foreign(&|_| {});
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
        let unreadable = |folder: &Path| {
            fs::write(folder.join(EXPANSION_RECEIPT), b"not json").unwrap();
        };
        let tree_gone = |folder: &Path| fs::remove_dir_all(folder.join(EXTRACTED)).unwrap();
        let nothing = |folder: &Path| fs::remove_dir_all(folder).unwrap();
        let notes_alone = |folder: &Path| {
            fs::remove_dir_all(folder.join(EXTRACTED)).unwrap();
            fs::write(folder.join("notes.txt"), b"the player's").unwrap();
        };
        let both = |folder: &Path| fs::create_dir(folder.join(EXTRACTED_OFF)).unwrap();
        let file_at_tree = |folder: &Path| {
            fs::write(folder.join(EXTRACTED_OFF), b"not a tree").unwrap();
        };
        let folder_at_receipt = |folder: &Path| {
            fs::create_dir(folder.join(EXPANSION_RECEIPT)).unwrap();
        };
        let cases: [(&str, &str, LaidBy<'_>); 17] = [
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
            ("a receipt a later launcher wrote", "newerReceipt", &|| {
                receipted(&newer_receipt)
            }),
            ("its receipt", "present", &|| receipted(&|_| {})),
            ("a receipt that cannot be read", "present", &|| {
                receipted(&unreadable)
            }),
            ("a receipt without a tree", "present", &|| {
                receipted(&tree_gone)
            }),
            ("nothing of the expansion", "absent", &|| foreign(&nothing)),
            ("its folder holding the player's alone", "absent", &|| {
                foreign(&notes_alone)
            }),
            ("both trees", "conflict", &|| foreign(&both)),
            ("a file at the other tree's name", "foreign", &|| {
                foreign(&file_at_tree)
            }),
            ("a folder at the receipt's name", "foreign", &|| {
                foreign(&folder_at_receipt)
            }),
            ("a link at the tree's name", "links", &|| {
                foreign(&|folder: &Path| link_at(folder, EXTRACTED))
            }),
            ("a link at the expansion's folder", "links", &linked_folder),
        ];
        for (what, rule, lay) in cases {
            agree(what, rule, lay);
        }
    }

    #[cfg(unix)]
    #[test]
    fn another_device_is_refused() {
        use std::os::unix::fs::MetadataExt;

        let (_dir, root) = foreign(&|_| {});
        let tree = tree_at(&root, N64);
        let device_of = |path: &Path| -> io::Result<u64> {
            let device = fs::metadata(path)?.dev();
            Ok(if path == tree { device + 1 } else { device })
        };
        let settings = ExpansionSettings {
            device_of: &device_of,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let planned = plan_change_with(&root, N64, ChangeRequest::Adopt, &running(), &settings);
        assert!(
            matches!(&planned, Err(ExpansionError::OtherVolume { path }) if *path == tree),
            "{planned:?}"
        );
        let before = as_it_is(&root);
        match refused(adopted_with(&root, N64, &settings), "otherVolume") {
            ExpansionError::OtherVolume { path } => assert_eq!(path, tree),
            other => panic!("{other:?}"),
        }
        assert_eq!(as_it_is(&root), before);
    }

    #[cfg(windows)]
    #[test]
    fn the_adoption_keeps_the_system_awake() {
        use windows_sys::Win32::System::Power::{ES_CONTINUOUS, ES_SYSTEM_REQUIRED};

        use crate::platform;

        /// A progress that reads the thread's requests as the adoption begins to write its
        /// receipt.
        #[derive(Default)]
        struct Awake {
            state: Mutex<Option<u32>>,
        }

        impl Progress for Awake {
            fn phase(&self, phase: PhaseId) {
                if phase == ADOPT {
                    *self.state.lock().unwrap() = Some(platform::execution_state());
                }
            }

            fn advance(&self, _: u64, _: u64, _: Option<&RelPath>) {}
        }

        let (_dir, root) = installation();
        lay_foreign(&root);
        let before = platform::execution_state();
        let awake = Awake::default();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &awake,
        };
        let settings = standing_in(&NoFaults, &FOLDERS);
        adopt_with(&root, N64, &running(), &job, &settings).unwrap();
        assert_eq!(
            *awake.state.lock().unwrap(),
            Some(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)
        );
        assert_eq!(platform::execution_state(), before);
    }

    /// The variable that makes a run of this test program adopt an expansion's tree from the
    /// system's default error mode, in `fails_critical_errors_without_a_dialog`. Unset, as in a
    /// run of the tests, that part does nothing.
    #[cfg(windows)]
    const ERROR_MODE_CHILD: &str = "GDL_EXPANSION_ADOPT_ERROR_MODE_CHILD";

    /// The test that a child run of this program, started in the default error mode, runs alone.
    #[cfg(windows)]
    const ADOPTING_TEST: &str = "expansions::adopt::tests::adopting_from_the_default_error_mode";

    /// The adoption is made in a child started in the system's default error mode, which shows
    /// critical errors, as a launcher started from Explorer is.
    #[cfg(windows)]
    #[test]
    fn fails_critical_errors_without_a_dialog() {
        crate::default_error_mode::run_in_default_error_mode(ADOPTING_TEST, ERROR_MODE_CHILD);
    }

    /// The child's part of `fails_critical_errors_without_a_dialog`: in a child run with
    /// [`ERROR_MODE_CHILD`] set, adopts the N64 tree an install of the fixture ROM writes, laid
    /// out by hand without its receipt so that no job has run in the child before the adoption,
    /// holds the process's error mode to fail critical errors from before the adoption's first
    /// look on, and ends the child with [`ERROR_MODE_CHECKED`]; without the variable it does
    /// nothing.
    ///
    /// [`ERROR_MODE_CHECKED`]: crate::default_error_mode::ERROR_MODE_CHECKED
    #[cfg(windows)]
    #[test]
    fn adopting_from_the_default_error_mode() {
        use windows_sys::Win32::System::Diagnostics::Debug::SEM_FAILCRITICALERRORS;

        use crate::default_error_mode::{ERROR_MODE_CHECKED, started_in_default_error_mode};
        use crate::expansions::check::tests::lay_n64_by_hand;
        use crate::platform::error_mode;

        /// A progress that reads the process's error mode as the adoption's first phase begins,
        /// before the adoption looks at the folder.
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

        let Some(started) = started_in_default_error_mode(ERROR_MODE_CHILD) else {
            return;
        };
        let (dir, root) = installation();
        lay_n64_by_hand(dir.path(), &root);
        fs::remove_file(receipt_at(&root, N64)).unwrap();
        let mode = Mode::default();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &mode,
        };
        let settings = standing_in(&NoFaults, &FOLDERS);
        let adopted = adopt_with(&root, N64, &running(), &job, &settings).unwrap();
        assert!(adopted.intact, "{adopted:?}");
        // Critical errors fail calls from before the adoption's first look on, and the rest of
        // the mode is as it was.
        let failing = started | SEM_FAILCRITICALERRORS;
        assert_eq!(*mode.at_phase.lock().unwrap(), Some(failing));
        assert_eq!(error_mode(), failing);
        // Removed before the exit, which runs no destructor.
        dir.close().unwrap();
        std::process::exit(ERROR_MODE_CHECKED);
    }
}
