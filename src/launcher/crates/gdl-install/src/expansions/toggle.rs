//! Switching an expansion off or on in an installation the launcher made: the folder judged under
//! the installation's lock once whatever jobs were left in it are recovered, and, once the game is
//! closed, the expansion's tree renamed within the expansion's folder, from the name the game looks
//! under to one it passes by, or back, under a journal that lists that one move. The receipt, every
//! file of the tree and every other name in the expansion's folder stay as they stand.

use std::path::Path;

use gdl_extract::Expansion;
use gdl_files::{Job, no_links};
use gdl_release::Version;
use serde_json::Map;

use super::check::cleanup_notices;
use super::install::{game_closed, judged_under_lock, unchanged};
use super::journal::{ExpansionChange, ExpansionJournal, ExpansionPhase, JournalFile};
use super::judge::{Judged, Judging};
use super::names::TreeName;
use super::plan::ChangeRequest;
use super::settings::ExpansionSettings;
use super::status::status_with;
use super::swap::{Swap, is_there};
use super::{ExpansionError, ExpansionFailure, ExpansionSwitched, TOGGLE};
use crate::awake::keep_awake;
use crate::compat::{JOURNAL_SCHEMA, MIN_LAUNCHER};
use crate::faults::FaultPoint;
use crate::folder::STATE_DIR;
use crate::install::Changes;
#[cfg(windows)]
use crate::platform;
use crate::update::CHECK_INSTALLED;

/// The tree that stands once an expansion is switched on, when `enabled`, or off.
pub(super) fn switched_to(enabled: bool) -> TreeName {
    if enabled { TreeName::On } else { TreeName::Off }
}

/// Switches `expansion` in the installation at `root` on, when `enabled`, or off, for the launcher
/// of version `running`, its progress and cancel taken from `job`, and gives the tree that stands,
/// whether it was renamed, and the expansion's status once it is switched. The system is kept out
/// of idle sleep while it runs, and on Windows set to fail a call that meets a critical error
/// rather than show a dialog. Each phase is told once, as it begins:
///
/// 1. `checkInstalled`: the installation's lock taken, held for while another job has it; under
///    it, whatever jobs were left in the folder recovered first, held for while the game runs
///    where a journal stands, an interrupted change to this expansion that the recovery left as
///    it stood refusing the switch as [`ExpansionError::Left`], one to the other expansion
///    refusing nothing; then the folder judged as [`plan_change`](fn@super::plan_change) judges a
///    switch: an installation the launcher made and may change, the expansion's own journal
///    readable, the launcher's names in the expansion's folder as the change can take them, one
///    tree standing, [`ExpansionError::Absent`] otherwise, and not both,
///    [`ExpansionError::Conflict`], beside a receipt the launcher wrote,
///    [`ExpansionError::Foreign`] without one, that reads, [`ExpansionError::ReceiptUnreadable`]
///    otherwise, and as this launcher's, [`ExpansionError::NewerReceipt`] otherwise; on Unix the
///    expansion's folder on the device of the launcher's state; and neither the dump the receipt
///    remembers nor the game's save folder inside the tree it renames,
///    [`ExpansionError::PlayerFilesInside`] otherwise. Where the tree asked for stands already
///    nothing is to be done, and the job ends at once, changing nothing and waiting for no game.
/// 2. `toggle`: the game found closed at the installation's top, held for while it runs; the
///    journal written as swapping, listing the tree's one move; the tree renamed within the
///    expansion's folder by a rename that never replaces what is there, the move from which the
///    switch stands; and the journal removed.
///
/// The switch can be cancelled only while it holds, for the lock or for the game, before it
/// changes anything: [`ExpansionError::Cancelled`], with [`Changes::None`]. A failure before the
/// move removes the journal: [`Changes::None`]. A move that fails is judged by where the tree
/// stands: one still under its old name was never renamed, so the journal is removed and the
/// installation is as it was, [`Changes::RolledBack`]; one under its new name alone was renamed
/// whatever the move answered, and the switch stands. A journal that cannot be removed, or a tree
/// found under neither name, leaves the journal for the next start, which settles the switch by
/// the same look: [`Changes::Kept`]. Past the move nothing fails the switch: what stops the
/// journal's removal is a notice, [`ExpansionNotice::CleanupLeft`], with the journal left for the
/// next start, which finds the switch made, and the status given shows it waiting.
///
/// [`ExpansionNotice::CleanupLeft`]: super::ExpansionNotice::CleanupLeft
pub fn set_enabled(
    root: &Path,
    expansion: Expansion,
    enabled: bool,
    running: &Version,
    job: &Job<'_>,
) -> Result<ExpansionSwitched, ExpansionFailure> {
    set_enabled_with(
        root,
        expansion,
        enabled,
        running,
        job,
        &ExpansionSettings::shipped(),
    )
}

/// Switches the expansion as [`set_enabled`] does, asking the world beyond the folder through
/// `settings`.
pub(crate) fn set_enabled_with(
    root: &Path,
    expansion: Expansion,
    enabled: bool,
    running: &Version,
    job: &Job<'_>,
    settings: &ExpansionSettings<'_>,
) -> Result<ExpansionSwitched, ExpansionFailure> {
    #[cfg(windows)]
    platform::fail_critical_errors();
    let _awake = keep_awake();
    job.progress.phase(CHECK_INSTALLED);
    let judging = Judging::Request(ChangeRequest::Enable(enabled));
    let (_lock, judged) =
        judged_under_lock(root, expansion, judging, running, job, settings).map_err(unchanged)?;
    let to = switched_to(enabled);
    // Read while the lock is held, so that the status is the switch's own.
    let switched = |renamed, notices| ExpansionSwitched {
        tree: to,
        renamed,
        status: status_with(&judged.root, expansion, running, settings.layout),
        notices,
    };
    // The tree asked for stands already, as the player asked.
    if judged.retire.is_empty() {
        return Ok(switched(false, Vec::new()));
    }
    job.progress.phase(TOGGLE);
    game_closed(&judged.root, job, settings).map_err(unchanged)?;
    let swap = Swap::new(&judged.root, expansion, settings);
    let journal = begin(&judged, expansion, to, &swap)?;
    rename(&swap, &judged.root.join(expansion.as_str()), to, &journal)?;
    // The switch stands from here on, its one move made: what stops what follows leaves the
    // journal for the next start, which finds the move made, and the status shows it waiting.
    let cleaned = swap
        .pass(FaultPoint::ExpansionPublish)
        .and_then(|()| journal.remove().map_err(ExpansionError::files))
        .and_then(|()| swap.pass(FaultPoint::ExpansionCleanup));
    Ok(switched(true, cleanup_notices(cleaned)))
}

/// Readies the switch of `expansion` that `judged` found to the tree `to`, through the moves of
/// `swap`: the installation's folder, the expansion's and the state folder held to have no link on
/// their paths, and the journal written as swapping, listing the tree's one move, then
/// [`FaultPoint::ExpansionCommit`] passed. Nothing has moved yet: whatever stops it removes the
/// journal, as [`abandoned`] does. Gives the journal.
fn begin(
    judged: &Judged,
    expansion: Expansion,
    to: TreeName,
    swap: &Swap<'_>,
) -> Result<JournalFile, ExpansionFailure> {
    let state = judged.root.join(STATE_DIR);
    let folder = judged.root.join(expansion.as_str());
    for place in [judged.root.as_path(), &folder, &state] {
        no_links(place).map_err(|error| unchanged(ExpansionError::files(error)))?;
    }
    let written = ExpansionJournal {
        schema: JOURNAL_SCHEMA,
        min_launcher: MIN_LAUNCHER.to_owned(),
        phase: ExpansionPhase::Swapping,
        change: ExpansionChange::Toggle,
        platform: expansion.as_str().to_owned(),
        staging: None,
        retired: None,
        retire: vec![to.other().as_str().to_owned()],
        publish: vec![to.as_str().to_owned()],
        made_folder: false,
        receipt: None,
        other: Map::new(),
    };
    let journal = JournalFile::begin(&state, expansion, written)
        .map_err(|error| abandoned(error, &state, expansion))?;
    if let Err(error) = swap.pass(FaultPoint::ExpansionCommit) {
        return Err(abandoned(error, &state, expansion));
    }
    Ok(journal)
}

/// The switch's failure for `error`, before its move: its journal removed with its pending file,
/// or what a write of it that failed left, in the state folder `state`, [`Changes::None`]; one
/// that stays leaves the switch for the next start, which finds it never made,
/// [`Changes::Kept`].
fn abandoned(error: ExpansionError, state: &Path, expansion: Expansion) -> ExpansionFailure {
    ExpansionFailure {
        error,
        changes: match JournalFile::remove_left(state, expansion) {
            Ok(()) => Changes::None,
            Err(_) => Changes::Kept,
        },
    }
}

/// Renames the tree in the expansion's folder `folder` from the other tree's name to `to`, with
/// the moves of `swap`. A move that fails is judged by where the tree stands, as [`set_enabled`]
/// says: one made is the switch's all the same, and one never made removes the journal `journal`.
fn rename(
    swap: &Swap<'_>,
    folder: &Path,
    to: TreeName,
    journal: &JournalFile,
) -> Result<(), ExpansionFailure> {
    let from = folder.join(to.other().as_str());
    let into = folder.join(to.as_str());
    let Err(error) = swap.checked_move(&from, &into) else {
        return Ok(());
    };
    let changes = match landed(&from, &into) {
        Some(true) => return Ok(()),
        Some(false) => match journal.remove() {
            Ok(()) => Changes::RolledBack,
            Err(_) => Changes::Kept,
        },
        None => Changes::Kept,
    };
    Err(ExpansionFailure { error, changes })
}

/// Whether a rename of the tree at `from` to `into` that answered a failure was made all the same:
/// never while anything stands at `from`, since a rename leaves nothing behind, so that what stands
/// at `into` beside it is another's; made where only `into` stands; `None` where neither stands, or
/// where the system will not tell.
fn landed(from: &Path, into: &Path) -> Option<bool> {
    match (is_there(from).ok()?, is_there(into).ok()?) {
        (true, _) => Some(false),
        (false, true) => Some(true),
        (false, false) => None,
    }
}

#[cfg(test)]
mod tests {
    use std::fs;
    use std::io;
    use std::path::Path;
    use std::sync::Mutex;
    use std::sync::atomic::{AtomicBool, Ordering};

    use gdl_extract::Expansion;
    use gdl_files::{Cancel, Hold, Job, rename_noreplace};
    use gdl_fixtures::{backdate, link_folder, pretty_json, tree_entries};
    use serde_json::json;

    use super::set_enabled_with;
    use crate::catalog::{CopyPlace, shadow_report};
    use crate::expansions::guard::tests::{naming, write_settings};
    use crate::expansions::install::tests::{
        FOLDERS, Heard, Told, UNREADABLE_JOURNAL, as_it_is, contents, journal_at, leftovers, quiet,
        recovered_at, refused, standing_in, tree_at,
    };
    use crate::expansions::journal::tests::{LEFT_BY_OTHER_JOBS, running, write_journal};
    use crate::expansions::plan::plan_change_with;
    use crate::expansions::remove::tests::{
        Laid, dump_inside, link_at, newer_receipt, no_installation, outside, saves_inside,
        settings_unread,
    };
    use crate::expansions::settings::ExpansionSettings;
    use crate::expansions::status::tests::{
        install as lay_out, installation, installation_of, receipt_at,
    };
    use crate::expansions::{
        ChangeRequest, EXPANSION_RECEIPT, EXTRACTED, EXTRACTED_OFF, ExpansionError,
        ExpansionFailure, ExpansionNotice, ExpansionState, ExpansionSwitched, PlayerFiles,
        StatusReason, TOGGLE, TreeName, status,
    };
    use crate::faults::{FailAt, FaultPoint, NoFaults, OnPass};
    use crate::install::{Changes, SAVES_FOLDER};
    use crate::probe::GameUseError;
    use crate::recover::ExpansionRecovery;
    use crate::update::CHECK_INSTALLED;

    /// Switches `expansion` in the installation at `root` on, when `enabled`, or off, asking the
    /// world through `settings`, with a job nothing cancels and nobody follows.
    fn switched_with(
        root: &Path,
        expansion: Expansion,
        enabled: bool,
        settings: &ExpansionSettings<'_>,
    ) -> Result<ExpansionSwitched, ExpansionFailure> {
        let cancel = Cancel::default();
        set_enabled_with(
            root,
            expansion,
            enabled,
            &running(),
            &quiet(&cancel),
            settings,
        )
    }

    /// Switches as [`switched_with`] does, with the world as the tests give it.
    fn switched(
        root: &Path,
        expansion: Expansion,
        enabled: bool,
    ) -> Result<ExpansionSwitched, ExpansionFailure> {
        switched_with(root, expansion, enabled, &standing_in(&NoFaults, &FOLDERS))
    }

    /// Lays out the N64 expansion's tree that is on beside its receipt in the installation at
    /// `root`: what a switch off takes.
    fn lay_on(root: &Path) {
        lay_out(root, Expansion::N64, TreeName::On);
    }

    /// The place of the copy of `expansion`'s maps the game started by the launcher in the
    /// installation at `root` would use, if any.
    fn used_place(root: &Path, expansion: Expansion) -> Option<CopyPlace> {
        shadow_report(root, expansion).map(|used| used.place)
    }

    #[test]
    fn off_and_on_round_trip_byte_for_byte() {
        for expansion in Expansion::ALL {
            let (_dir, root) = installation();
            lay_out(&root, expansion, TreeName::On);
            let folder = root.join(expansion.as_str());
            fs::write(folder.join("notes.txt"), b"the player's").unwrap();
            backdate(&root).unwrap();
            let before = (tree_entries(&folder), outside(&root, expansion));
            let tree = tree_entries(&folder.join(EXTRACTED));
            assert_eq!(used_place(&root, expansion), Some(CopyPlace::Own));
            // What the journal lists as the one move is next.
            let seen = Mutex::new(None);
            let look = || {
                *seen.lock().unwrap() = journal_at(&root, expansion);
                Ok(())
            };
            let swapping = OnPass::new(FaultPoint::ExpansionCommit, 1, &look);
            let off =
                switched_with(&root, expansion, false, &standing_in(&swapping, &FOLDERS)).unwrap();
            let journal = seen.lock().unwrap().take().unwrap();
            assert_eq!(journal["phase"], json!("swapping"), "{expansion:?}");
            assert_eq!(journal["change"], json!("toggle"), "{expansion:?}");
            assert_eq!(journal["platform"], json!(expansion.as_str()));
            assert_eq!(journal["retire"], json!([EXTRACTED]), "{expansion:?}");
            assert_eq!(journal["publish"], json!([EXTRACTED_OFF]), "{expansion:?}");
            assert_eq!(journal["madeFolder"], json!(false), "{expansion:?}");
            for key in ["staging", "retired", "receipt"] {
                assert_eq!(journal.get(key), None, "{expansion:?}: {key}");
            }
            // Off, the tree stands whole under the name the game passes by, its receipt and the
            // player's file beside it, and the game uses no copy of the launcher's.
            assert_eq!(off.tree, TreeName::Off, "{expansion:?}");
            assert!(off.renamed, "{expansion:?}");
            assert_eq!(off.notices, [], "{expansion:?}");
            assert_eq!(off.status.state, ExpansionState::Off, "{expansion:?}");
            assert_eq!(off.status.trees, [TreeName::Off], "{expansion:?}");
            assert!(!folder.join(EXTRACTED).exists(), "{expansion:?}");
            assert_eq!(tree_entries(&folder.join(EXTRACTED_OFF)), tree);
            assert_eq!(fs::read(folder.join("notes.txt")).unwrap(), b"the player's");
            assert_ne!(used_place(&root, expansion), Some(CopyPlace::Own));
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{expansion:?}");
            // On again, everything is as it was, byte for byte.
            let on = switched(&root, expansion, true).unwrap();
            assert_eq!(on.tree, TreeName::On, "{expansion:?}");
            assert!(on.renamed, "{expansion:?}");
            assert_eq!(on.notices, [], "{expansion:?}");
            assert_eq!(on.status.state, ExpansionState::On, "{expansion:?}");
            assert_eq!(on.status.trees, [TreeName::On], "{expansion:?}");
            assert_eq!(
                (tree_entries(&folder), outside(&root, expansion)),
                before,
                "{expansion:?}"
            );
            assert_eq!(used_place(&root, expansion), Some(CopyPlace::Own));
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{expansion:?}");
        }
    }

    #[test]
    fn a_conflict_is_refused() {
        // Both trees, beside their receipt or without one.
        for with_receipt in [true, false] {
            for enabled in [true, false] {
                let case = format!("receipt {with_receipt}, on {enabled}");
                let (_dir, root) = installation();
                lay_out(&root, Expansion::N64, TreeName::On);
                lay_out(&root, Expansion::N64, TreeName::Off);
                if !with_receipt {
                    fs::remove_file(receipt_at(&root, Expansion::N64)).unwrap();
                }
                assert_eq!(
                    status(&root, Expansion::N64, &running()).state,
                    ExpansionState::Conflict,
                    "{case}"
                );
                let before = as_it_is(&root);
                let error = refused(switched(&root, Expansion::N64, enabled), "conflict");
                assert!(
                    matches!(error, ExpansionError::Conflict),
                    "{case}: {error:?}"
                );
                assert_eq!(as_it_is(&root), before, "{case}");
            }
        }
    }

    #[test]
    fn a_foreign_tree_is_not_switched() {
        for (tree, enabled) in [(TreeName::On, false), (TreeName::Off, true)] {
            let (_dir, root) = installation();
            lay_out(&root, Expansion::N64, tree);
            fs::remove_file(receipt_at(&root, Expansion::N64)).unwrap();
            let before = as_it_is(&root);
            let error = refused(switched(&root, Expansion::N64, enabled), "foreign");
            let standing = root.join("n64").join(tree.as_str());
            assert!(
                matches!(&error, ExpansionError::Foreign { path } if *path == standing),
                "{error:?}"
            );
            assert_eq!(as_it_is(&root), before, "{tree:?}");
        }
    }

    #[test]
    fn switching_nothing_or_a_receipt_alone_is_absent() {
        // No folder of the expansion's, one that holds none of the launcher's names, or its
        // receipt without a tree.
        let lay: [&dyn Fn(&Path); 3] = [
            &|_| {},
            &|root| fs::create_dir(root.join("n64")).unwrap(),
            &|root| {
                lay_on(root);
                fs::remove_dir_all(tree_at(root, Expansion::N64)).unwrap();
            },
        ];
        for (at, lay) in lay.into_iter().enumerate() {
            for enabled in [true, false] {
                let (_dir, root) = installation();
                lay(&root);
                let before = as_it_is(&root);
                let error = refused(switched(&root, Expansion::N64, enabled), "absent");
                let folder = root.join("n64");
                assert!(
                    matches!(&error, ExpansionError::Absent { path } if *path == folder),
                    "{at}: {error:?}"
                );
                assert_eq!(as_it_is(&root), before, "{at}, on {enabled}");
            }
        }
    }

    #[test]
    fn a_receipt_that_cannot_be_read_refuses_the_switch() {
        // Where it is unreadable, the dump it may remember cannot be held outside the tree.
        let (_dir, root) = installation();
        lay_on(&root);
        let receipt = receipt_at(&root, Expansion::N64);
        fs::write(&receipt, b"not json").unwrap();
        let before = as_it_is(&root);
        match refused(switched(&root, Expansion::N64, false), "receiptUnreadable") {
            ExpansionError::ReceiptUnreadable { detail } => {
                assert!(detail.contains(&*receipt.to_string_lossy()), "{detail}");
            }
            other => panic!("{other:?}"),
        }
        assert_eq!(as_it_is(&root), before);
    }

    #[test]
    fn switching_to_the_state_it_is_in_changes_nothing() {
        for tree in TreeName::ALL {
            let (_dir, root) = installation();
            lay_out(&root, Expansion::N64, tree);
            let folder = root.join("n64");
            fs::write(folder.join("notes.txt"), b"the player's").unwrap();
            // What the switch would refuse to move, had it a tree to move.
            saves_inside(&folder, tree.as_str());
            let before = as_it_is(&root);
            // A game that runs holds nothing that has nothing to do: were it held, the game
            // would close as it is told, and the hold would show.
            let running_game = AtomicBool::new(true);
            let close = |_: Hold| running_game.store(false, Ordering::SeqCst);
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
            let enabled = tree == TreeName::On;
            let done =
                set_enabled_with(&root, Expansion::N64, enabled, &running(), &job, &settings)
                    .unwrap();
            let state = match tree {
                TreeName::On => ExpansionState::On,
                TreeName::Off => ExpansionState::Off,
            };
            assert_eq!(done.tree, tree, "{tree:?}");
            assert!(!done.renamed, "{tree:?}");
            assert_eq!(done.notices, [], "{tree:?}");
            assert_eq!(done.status.state, state, "{tree:?}");
            assert_eq!(done.status.trees, [tree], "{tree:?}");
            assert_eq!(heard.holds(), [], "{tree:?}");
            assert_eq!(heard.phases(), [CHECK_INSTALLED.0], "{tree:?}");
            assert_eq!(as_it_is(&root), before, "{tree:?}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{tree:?}");
        }
    }

    #[test]
    fn a_save_folder_inside_refuses_the_switch() {
        for (tree, enabled) in [(TreeName::On, false), (TreeName::Off, true)] {
            let (_dir, root) = installation();
            lay_out(&root, Expansion::N64, tree);
            let folder = root.join("n64");
            saves_inside(&folder, tree.as_str());
            let before = as_it_is(&root);
            let failure = switched(&root, Expansion::N64, enabled);
            match refused(failure, "savesInside") {
                ExpansionError::PlayerFilesInside { what, path } => {
                    let saves = folder.join(tree.as_str()).join("saves");
                    assert_eq!((what, path), (PlayerFiles::Saves, saves));
                }
                other => panic!("{other:?}"),
            }
            assert_eq!(as_it_is(&root), before, "{tree:?}");
        }
    }

    #[test]
    fn a_remembered_dump_inside_refuses_the_switch() {
        let (_dir, root) = installation();
        lay_on(&root);
        let folder = root.join("n64");
        dump_inside(&folder, EXTRACTED);
        let before = as_it_is(&root);
        match refused(switched(&root, Expansion::N64, false), "dumpInside") {
            ExpansionError::PlayerFilesInside { what, path } => {
                let dump = folder.join(EXTRACTED).join("legends.z64");
                assert_eq!((what, path), (PlayerFiles::Dump, dump));
            }
            other => panic!("{other:?}"),
        }
        assert_eq!(as_it_is(&root), before);
        // A save folder elsewhere, as the game's settings name it, refuses nothing.
        let (_dir, root) = installation();
        lay_on(&root);
        write_settings(&root, &naming(SAVES_FOLDER));
        let off = switched(&root, Expansion::N64, false).unwrap();
        assert_eq!(off.status.state, ExpansionState::Off);
    }

    #[test]
    fn a_receipt_that_is_newer_closes_the_switch() {
        // Switching the tree to the other name, or to the one it stands under: either is refused.
        for enabled in [false, true] {
            let (_dir, root) = installation();
            lay_on(&root);
            newer_receipt(&root.join("n64"));
            let after = status(&root, Expansion::N64, &running());
            assert_eq!(
                (after.state, after.reason),
                (ExpansionState::Newer, Some(StatusReason::ReceiptNewer))
            );
            let before = as_it_is(&root);
            let error = refused(switched(&root, Expansion::N64, enabled), "newerReceipt");
            assert!(matches!(error, ExpansionError::NewerReceipt), "{error:?}");
            assert_eq!(as_it_is(&root), before, "on {enabled}");
        }
    }

    #[test]
    fn the_game_running_holds_the_switch() {
        let (_dir, root) = installation();
        lay_on(&root);
        let folder_before = tree_entries(&root.join("n64"));
        // The game runs until the player is told the switch waits for it, and closes it then.
        let running_game = AtomicBool::new(true);
        let seen = Mutex::new(None);
        let close = |_: Hold| {
            let folder = tree_entries(&root.join("n64"));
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
        let done =
            set_enabled_with(&root, Expansion::N64, false, &running(), &job, &settings).unwrap();
        assert_eq!(
            heard.holds(),
            [Told::Held(Hold::GameRunning), Told::Resumed]
        );
        // It held before it wrote its journal, with nothing renamed.
        assert_eq!(
            *seen.lock().unwrap(),
            Some((Vec::<String>::new(), folder_before))
        );
        assert_eq!(heard.phases(), [CHECK_INSTALLED.0, TOGGLE.0]);
        assert_eq!(done.status.state, ExpansionState::Off);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_cancel_while_held_for_the_game_changes_nothing() {
        let (_dir, root) = installation();
        lay_on(&root);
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
        let result = set_enabled_with(&root, Expansion::N64, false, &running(), &job, &settings);
        let error = refused(result, "cancelled");
        assert!(matches!(error, ExpansionError::Cancelled), "{error:?}");
        assert_eq!(heard.holds(), [Told::Held(Hold::GameRunning)]);
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_failure_before_the_move_changes_nothing() {
        let (_dir, root) = installation();
        lay_on(&root);
        let before = as_it_is(&root);
        let fail = FailAt::new(FaultPoint::ExpansionCommit, 1);
        let failure =
            switched_with(&root, Expansion::N64, false, &standing_in(&fail, &FOLDERS)).unwrap_err();
        assert_eq!(failure.error.rule(), "io", "{failure:?}");
        assert_eq!(failure.changes, Changes::None);
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
        assert_eq!(
            status(&root, Expansion::N64, &running()).state,
            ExpansionState::On
        );
    }

    #[test]
    fn a_failed_move_is_taken_back() {
        let (_dir, root) = installation();
        lay_on(&root);
        let before = as_it_is(&root);
        let refusing = |_: &Path, _: &Path| -> io::Result<()> { Err(io::Error::other("refused")) };
        let settings = ExpansionSettings {
            rename: &refusing,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let failure = switched_with(&root, Expansion::N64, false, &settings).unwrap_err();
        match &failure.error {
            ExpansionError::Io { path, .. } => {
                assert_eq!(*path, tree_at(&root, Expansion::N64));
            }
            other => panic!("{other:?}"),
        }
        assert_eq!(failure.changes, Changes::RolledBack);
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
        assert_eq!(
            status(&root, Expansion::N64, &running()).state,
            ExpansionState::On
        );
    }

    #[test]
    fn a_tree_put_at_the_other_name_meanwhile_stops_the_switch_and_stays() {
        // Something else put a folder where the tree goes once the switch was judged: the move,
        // which never replaces what is there, is refused, and what stands is left as it stands.
        let (_dir, root) = installation();
        lay_on(&root);
        let folder = root.join("n64");
        let tree = tree_entries(&folder.join(EXTRACTED));
        let taking = |from: &Path, to: &Path| {
            fs::create_dir(to)?;
            fs::write(to.join("another.bin"), b"another program's")?;
            rename_noreplace(from, to)
        };
        let settings = ExpansionSettings {
            rename: &taking,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let failure = switched_with(&root, Expansion::N64, false, &settings).unwrap_err();
        // Named as the place taken while the switch ran, which it then takes back from, and no
        // journal at odds with the folder.
        assert_eq!(failure.error.rule(), "changed", "{failure:?}");
        assert_eq!(
            failure.error.to_string(),
            format!(
                "Something took the place the change was moving a name into: {}",
                folder.join(EXTRACTED_OFF).display()
            )
        );
        assert_eq!(failure.changes, Changes::RolledBack);
        assert_eq!(
            fs::read(folder.join(EXTRACTED_OFF).join("another.bin")).unwrap(),
            b"another program's"
        );
        // The tree stands where it stood, whole, beside its receipt.
        assert_eq!(tree_entries(&folder.join(EXTRACTED)), tree);
        assert!(folder.join(EXPANSION_RECEIPT).is_file());
        assert_eq!(leftovers(&root), Vec::<String>::new());
        assert_eq!(
            status(&root, Expansion::N64, &running()).state,
            ExpansionState::Conflict
        );
    }

    #[test]
    fn a_failed_move_that_landed_is_the_switch() {
        let (_dir, root) = installation();
        lay_on(&root);
        // The move is made, and then answered with a failure, as a sync after it may.
        let refuse_after = |from: &Path, to: &Path| {
            rename_noreplace(from, to)?;
            Err(io::Error::other("refused once made"))
        };
        let settings = ExpansionSettings {
            rename: &refuse_after,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let off = switched_with(&root, Expansion::N64, false, &settings).unwrap();
        assert!(off.renamed);
        assert_eq!(off.notices, []);
        assert_eq!(off.status.state, ExpansionState::Off);
        assert!(root.join("n64").join(EXTRACTED_OFF).is_dir());
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_failure_past_the_move_is_finished_by_the_next_start() {
        // Once the tree is renamed the switch stands: what stops the journal's removal is told,
        // and leaves it for the next start, and the status shows it waiting.
        let cases = [
            (
                (FaultPoint::ExpansionPublish, 1),
                Some("swapping"),
                ExpansionRecovery::Finished,
            ),
            (
                (FaultPoint::ExpansionCleanup, 1),
                None,
                ExpansionRecovery::Nothing,
            ),
        ];
        for ((point, at), phase, recovery) in cases {
            let case = format!("{point:?}:{at}");
            let (_dir, root) = installation();
            lay_on(&root);
            let fail = FailAt::new(point, at);
            let done = switched_with(&root, Expansion::N64, false, &standing_in(&fail, &FOLDERS))
                .unwrap_or_else(|failure| panic!("{case}: {failure:?}"));
            let journal = journal_at(&root, Expansion::N64);
            assert_eq!(
                journal.map(|journal| journal["phase"].clone()),
                phase.map(|phase| json!(phase)),
                "{case}"
            );
            let waiting = (ExpansionState::Installing, Some(StatusReason::JobLeft));
            let off = (ExpansionState::Off, None);
            let expected = if phase.is_some() { waiting } else { off };
            assert!(done.renamed, "{case}");
            assert!(
                matches!(
                    done.notices.as_slice(),
                    [ExpansionNotice::CleanupLeft { .. }]
                ),
                "{case}: {:?}",
                done.notices
            );
            assert_eq!((done.status.state, done.status.reason), expected, "{case}");
            assert_eq!(done.status.trees, [TreeName::Off], "{case}");
            assert_eq!(recovered_at(&root).n64, recovery, "{case}");
            assert_eq!(
                status(&root, Expansion::N64, &running()).state,
                ExpansionState::Off,
                "{case}"
            );
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{case}");
        }
    }

    #[cfg(windows)]
    #[test]
    fn a_tree_held_open_is_in_use() {
        use gdl_extract::N64_MANIFEST;

        let (_dir, root) = installation();
        lay_on(&root);
        let before = as_it_is(&root);
        let tree = tree_at(&root, Expansion::N64);
        // Held open, with the sharing the standard library opens every file with, for longer than
        // a move waits for a scanner.
        let held = fs::File::open(tree.join(N64_MANIFEST)).unwrap();
        let failure = switched(&root, Expansion::N64, false).unwrap_err();
        drop(held);
        match &failure.error {
            ExpansionError::InUse { path } => assert_eq!(*path, tree),
            other => panic!("{other:?}"),
        }
        assert_eq!(failure.error.rule(), "inUse");
        assert_eq!(failure.changes, Changes::RolledBack);
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_switch_plan_names_what_it_moves_and_keeps() {
        let (_dir, root) = installation();
        lay_on(&root);
        let folder = root.join("n64");
        fs::write(folder.join("notes.txt"), b"the player's").unwrap();
        let settings = standing_in(&NoFaults, &FOLDERS);
        let planned = |request| {
            let before = contents(root.parent().unwrap());
            let plan = plan_change_with(&root, Expansion::N64, request, &running(), &settings);
            assert_eq!(contents(root.parent().unwrap()), before, "{plan:?}");
            plan.unwrap()
        };
        // Off: the tree that is on renamed; the receipt and the player's file left.
        let off = planned(ChangeRequest::Enable(false));
        assert_eq!(off.expansion, Expansion::N64);
        assert_eq!(off.request, ChangeRequest::Enable(false));
        assert!(!off.nothing_to_do);
        assert_eq!(off.tree, Some(TreeName::Off));
        assert_eq!(off.moved, [EXTRACTED]);
        assert_eq!(off.kept, ["notes.txt"]);
        assert_eq!(off.size, None);
        assert_eq!(off.status.state, ExpansionState::On);
        // On, where it is on already: nothing to do.
        let on = planned(ChangeRequest::Enable(true));
        assert!(on.nothing_to_do);
        assert_eq!(on.tree, Some(TreeName::On));
        assert_eq!(on.moved, Vec::<String>::new());
        assert_eq!(on.kept, ["notes.txt"]);
        assert_eq!(on.size, None);
        // Switched off, the plans turn round.
        switched(&root, Expansion::N64, false).unwrap();
        let on = planned(ChangeRequest::Enable(true));
        assert!(!on.nothing_to_do);
        assert_eq!(on.tree, Some(TreeName::On));
        assert_eq!(on.moved, [EXTRACTED_OFF]);
        assert_eq!(on.status.state, ExpansionState::Off);
        assert!(planned(ChangeRequest::Enable(false)).nothing_to_do);
    }

    /// An installation with the N64 expansion's tree that is on and its receipt, with `change`
    /// then made to what stands in the expansion's folder.
    fn changed(change: &dyn Fn(&Path)) -> Laid {
        let (dir, root) = installation();
        lay_on(&root);
        change(&root.join("n64"));
        (dir, root)
    }

    /// Holds the plan of the switch off of the N64 expansion, and the switch itself, to refuse
    /// the folder `lay` lays out by the rule `rule`, neither changing anything in it or beside
    /// it; `what` names the case.
    fn agree(what: &str, rule: &str, lay: &dyn Fn() -> Laid) {
        let (dir, root) = lay();
        let before = contents(dir.path());
        let settings = standing_in(&NoFaults, &FOLDERS);
        let request = ChangeRequest::Enable(false);
        let planned = plan_change_with(&root, Expansion::N64, request, &running(), &settings);
        match planned {
            Err(error) => assert_eq!(error.rule(), rule, "{what}: the plan's {error:?}"),
            Ok(plan) => panic!("{what}: {plan:?}"),
        }
        assert_eq!(contents(dir.path()), before, "{what}: the plan");
        match switched_with(&root, Expansion::N64, false, &settings) {
            Err(failure) => {
                assert_eq!(failure.error.rule(), rule, "{what}: {failure:?}");
                assert_eq!(failure.changes, Changes::None, "{what}");
            }
            Ok(done) => panic!("{what}: {done:?}"),
        }
        assert_eq!(contents(dir.path()), before, "{what}");
    }

    #[test]
    fn every_refusal_of_a_switch_is_its_plans() {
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
            lay_on(&root);
            (dir, root)
        };
        let journal_unreadable = || {
            let (dir, root) = changed(&|_| {});
            write_journal(&root, Expansion::N64, UNREADABLE_JOURNAL);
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
        let tree_gone = |folder: &Path| fs::remove_dir_all(folder.join(EXTRACTED)).unwrap();
        let foreign = |folder: &Path| fs::remove_file(folder.join(EXPANSION_RECEIPT)).unwrap();
        let both = |folder: &Path| fs::create_dir(folder.join(EXTRACTED_OFF)).unwrap();
        let unreadable = |folder: &Path| {
            fs::write(folder.join(EXPANSION_RECEIPT), b"not json").unwrap();
        };
        let file_at_tree = |folder: &Path| {
            fs::write(folder.join(EXTRACTED_OFF), b"not a tree").unwrap();
        };
        let folder_at_receipt = |folder: &Path| {
            fs::remove_file(folder.join(EXPANSION_RECEIPT)).unwrap();
            fs::create_dir(folder.join(EXPANSION_RECEIPT)).unwrap();
        };
        let cases: [(&str, &str, &dyn Fn() -> Laid); 19] = [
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
                changed(&newer_receipt)
            }),
            ("nothing of the expansion", "absent", &|| changed(&nothing)),
            ("its receipt without a tree", "absent", &|| {
                changed(&tree_gone)
            }),
            ("a tree without a receipt", "foreign", &|| changed(&foreign)),
            ("both trees", "conflict", &|| changed(&both)),
            (
                "a receipt that cannot be read",
                "receiptUnreadable",
                &|| changed(&unreadable),
            ),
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
            ("the saves inside the tree", "savesInside", &|| {
                changed(&|folder: &Path| saves_inside(folder, EXTRACTED))
            }),
            ("settings past their bound", "settingsUnread", &|| {
                changed(&settings_unread)
            }),
            ("the remembered dump inside the tree", "dumpInside", &|| {
                changed(&|folder: &Path| dump_inside(folder, EXTRACTED))
            }),
        ];
        for (what, rule, lay) in cases {
            agree(what, rule, lay);
        }
        for (what, rule, leave) in LEFT_BY_OTHER_JOBS {
            agree(what, rule, &|| {
                changed(&|folder: &Path| leave(folder.parent().unwrap()))
            });
        }
    }

    #[cfg(unix)]
    #[test]
    fn another_device_is_refused() {
        use std::os::unix::fs::MetadataExt;

        let (_dir, root) = installation();
        lay_on(&root);
        let tree = tree_at(&root, Expansion::N64);
        let device_of = |path: &Path| -> io::Result<u64> {
            let device = fs::metadata(path)?.dev();
            Ok(if path == tree { device + 1 } else { device })
        };
        let settings = ExpansionSettings {
            device_of: &device_of,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let request = ChangeRequest::Enable(false);
        let planned = plan_change_with(&root, Expansion::N64, request, &running(), &settings);
        assert!(
            matches!(&planned, Err(ExpansionError::OtherVolume { path }) if *path == tree),
            "{planned:?}"
        );
        let before = as_it_is(&root);
        match refused(
            switched_with(&root, Expansion::N64, false, &settings),
            "otherVolume",
        ) {
            ExpansionError::OtherVolume { path } => assert_eq!(path, tree),
            other => panic!("{other:?}"),
        }
        assert_eq!(as_it_is(&root), before);
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn a_case_variant_beside_is_left_untouched() {
        use gdl_fixtures::snapshot;

        use crate::expansions::install::tests::{folder_in, names_in};

        let (_dir, root) = installation();
        lay_on(&root);
        // Where letter case tells names apart, these are folders of their own.
        let variant = folder_in(&root, "N64");
        fs::write(variant.join("notes.txt"), b"the player's").unwrap();
        let inner = folder_in(&root.join("n64"), "Extracted");
        fs::write(inner.join("keep.bin"), b"another program's").unwrap();
        let before = (snapshot(&variant).unwrap(), snapshot(&inner).unwrap());
        let off = switched(&root, Expansion::N64, false).unwrap();
        assert_eq!(off.status.state, ExpansionState::Off);
        assert_eq!(off.status.variants, ["N64", "n64/Extracted"]);
        let on = switched(&root, Expansion::N64, true).unwrap();
        assert_eq!(on.status.state, ExpansionState::On);
        assert_eq!(
            (snapshot(&variant).unwrap(), snapshot(&inner).unwrap()),
            before
        );
        assert_eq!(
            names_in(&root.join("n64")),
            ["Extracted", EXPANSION_RECEIPT, EXTRACTED]
        );
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[cfg(windows)]
    #[test]
    fn the_switch_keeps_the_system_awake() {
        use gdl_files::{PhaseId, Progress, RelPath};
        use windows_sys::Win32::System::Power::{ES_CONTINUOUS, ES_SYSTEM_REQUIRED};

        use crate::platform;

        /// A progress that reads the thread's requests as the switch's move begins.
        #[derive(Default)]
        struct Awake {
            state: Mutex<Option<u32>>,
        }

        impl Progress for Awake {
            fn phase(&self, phase: PhaseId) {
                if phase == TOGGLE {
                    *self.state.lock().unwrap() = Some(platform::execution_state());
                }
            }

            fn advance(&self, _: u64, _: u64, _: Option<&RelPath>) {}
        }

        let (_dir, root) = installation();
        lay_on(&root);
        let before = platform::execution_state();
        let awake = Awake::default();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &awake,
        };
        let settings = standing_in(&NoFaults, &FOLDERS);
        set_enabled_with(&root, Expansion::N64, false, &running(), &job, &settings).unwrap();
        assert_eq!(
            *awake.state.lock().unwrap(),
            Some(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)
        );
        assert_eq!(platform::execution_state(), before);
    }

    /// The variable that makes a run of this test program switch an expansion off from the
    /// system's default error mode, in `fails_critical_errors_without_a_dialog`. Unset, as in a
    /// run of the tests, that part does nothing.
    #[cfg(windows)]
    const ERROR_MODE_CHILD: &str = "GDL_EXPANSION_TOGGLE_ERROR_MODE_CHILD";

    /// The test that a child run of this program, started in the default error mode, runs alone.
    #[cfg(windows)]
    const SWITCHING_TEST: &str = "expansions::toggle::tests::switching_from_the_default_error_mode";

    /// The switch is made in a child started in the system's default error mode, which shows
    /// critical errors, as a launcher started from Explorer is.
    #[cfg(windows)]
    #[test]
    fn fails_critical_errors_without_a_dialog() {
        crate::default_error_mode::run_in_default_error_mode(SWITCHING_TEST, ERROR_MODE_CHILD);
    }

    /// The child's part of `fails_critical_errors_without_a_dialog`: in a child run with
    /// [`ERROR_MODE_CHILD`] set, switches off the N64 expansion, laid out by hand so that no job
    /// has run in the child before the switch, holds the process's error mode to fail critical
    /// errors from before the switch's first look on, and ends the child with
    /// [`ERROR_MODE_CHECKED`]; without the variable it does nothing.
    ///
    /// [`ERROR_MODE_CHECKED`]: crate::default_error_mode::ERROR_MODE_CHECKED
    #[cfg(windows)]
    #[test]
    fn switching_from_the_default_error_mode() {
        use gdl_files::{PhaseId, Progress, RelPath};
        use windows_sys::Win32::System::Diagnostics::Debug::SEM_FAILCRITICALERRORS;

        use crate::default_error_mode::{ERROR_MODE_CHECKED, started_in_default_error_mode};
        use crate::platform::error_mode;

        /// A progress that reads the process's error mode as the switch's first phase begins,
        /// before the switch looks at the folder.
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
        lay_on(&root);
        let mode = Mode::default();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &mode,
        };
        let settings = standing_in(&NoFaults, &FOLDERS);
        set_enabled_with(&root, Expansion::N64, false, &running(), &job, &settings).unwrap();
        // Critical errors fail calls from before the switch's first look on, and the rest of
        // the mode is as it was.
        let failing = started | SEM_FAILCRITICALERRORS;
        assert_eq!(*mode.at_phase.lock().unwrap(), Some(failing));
        assert_eq!(error_mode(), failing);
        // Removed before the exit, which runs no destructor.
        dir.close().unwrap();
        std::process::exit(ERROR_MODE_CHECKED);
    }
}
