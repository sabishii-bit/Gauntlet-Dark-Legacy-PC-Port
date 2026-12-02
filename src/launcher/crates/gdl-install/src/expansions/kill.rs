//! Kills at every step of each change to an expansion, and of the recovery that settles one. The
//! change, or the recovery, runs in a child of this test program, which ends itself at the pass of
//! a fault point the test names, as a crash or a kill stops a job: nothing is unwound, and what the
//! job held, its lock among it, is let go only as the system lets go of what a program that ended
//! held. The test then recovers the installation as the next start does, and holds it to what that
//! recovery must leave: the expansion as it was before the change, or as the change leaves it, and
//! every other name, the game, the player's saves and the other expansion among them, as it was,
//! each entry to its time of change, with the game still installed and playable. After every child
//! and every recovery, no entry in the test's folder has one of the alpha installer's names. The
//! children run one at a time.

use std::env;
use std::path::{Path, PathBuf};

use gdl_extract::Expansion;
use gdl_files::{Cancel, Job, NoProgress};

use super::adopt::adopt_with;
use super::check::{check_with, forget_dump_with};
use super::install::tests::{FOLDERS, standing_in};
use super::install::{install_with, repair_with};
use super::journal::tests::running;
use super::remove::tests::refusing_to_retire;
use super::remove::{keep_with, remove_with};
use super::settings::ExpansionSettings;
use super::tests::{N64_DUMP, full_disc};
use super::toggle::set_enabled_with;
use super::{EXPANSION_RECEIPT, ExpansionNotice, ExpansionState, TreeName};
use crate::faults::{FaultPoints, KillAt, NoFaults, finish, pass_given};
use crate::given_folder;
use crate::install::Unrecorded;
use crate::recover::recover_with;
use crate::update::UpdateSettings;

/// The variable that names the pass a child of this test program is killed at, as
/// `<point>:<pass>`: the point by its name, the pass counted from 1. Unset, the child's change runs
/// to its end.
const KILL: &str = "GDL_EXPANSION_KILL";

/// The variable that names the folder holding the dumps a child's change is made from.
const KILL_ROOT: &str = "GDL_EXPANSION_KILL_ROOT";

/// The variable that names the installation a child changes or recovers. Unset, as in a run of the
/// tests, [`killed_change`] does nothing.
const KILL_DESTINATION: &str = "GDL_EXPANSION_KILL_DESTINATION";

/// The variable that names what a child does to the installation, as [`ChildChange::as_str`]
/// names it.
const KILL_CHANGE: &str = "GDL_EXPANSION_KILL_CHANGE";

/// The folder beside the N64 dump, in the folder [`KILL_ROOT`] names, that holds the disc set.
const DISC_FOLDER: &str = "disc";

/// What a child writes of a change that stands with nothing to tell.
const MADE: &str = "made";

/// What a child of this test program does to the installation.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum ChildChange {
    /// Installs the N64 expansion from the expansion's fixture ROM.
    InstallN64,
    /// Repairs the N64 expansion from that ROM.
    RepairN64,
    /// Installs the Dreamcast expansion from the full disc set.
    InstallDreamcast,
    /// Removes the N64 expansion.
    RemoveN64,
    /// Removes the N64 expansion with a move that refuses to put its receipt, the second name the
    /// removal moves, into the retired folder, and makes every other move as the launcher makes
    /// it, so that the removal puts back the tree it moved first.
    RemoveN64FailingSecondMove,
    /// Keeps the N64 expansion's tree that is on and removes the one that is off.
    KeepOnN64,
    /// Switches the N64 expansion off.
    ToggleN64,
    /// Adopts the N64 expansion's tree that stands without a receipt.
    AdoptN64,
    /// Checks the N64 expansion's one tree into its receipt.
    CheckN64,
    /// Forgets the path of the dump the N64 expansion's receipt remembers.
    ForgetN64,
    /// Recovers the installation, as the next start does.
    Recover,
}

impl ChildChange {
    /// Every change a child makes.
    const ALL: [ChildChange; 11] = [
        ChildChange::InstallN64,
        ChildChange::RepairN64,
        ChildChange::InstallDreamcast,
        ChildChange::RemoveN64,
        ChildChange::RemoveN64FailingSecondMove,
        ChildChange::KeepOnN64,
        ChildChange::ToggleN64,
        ChildChange::AdoptN64,
        ChildChange::CheckN64,
        ChildChange::ForgetN64,
        ChildChange::Recover,
    ];

    /// The change's name, as [`KILL_CHANGE`] gives it.
    fn as_str(self) -> &'static str {
        match self {
            ChildChange::InstallN64 => "installN64",
            ChildChange::RepairN64 => "repairN64",
            ChildChange::InstallDreamcast => "installDreamcast",
            ChildChange::RemoveN64 => "removeN64",
            ChildChange::RemoveN64FailingSecondMove => "removeN64FailingSecondMove",
            ChildChange::KeepOnN64 => "keepOnN64",
            ChildChange::ToggleN64 => "toggleN64",
            ChildChange::AdoptN64 => "adoptN64",
            ChildChange::CheckN64 => "checkN64",
            ChildChange::ForgetN64 => "forgetN64",
            ChildChange::Recover => "recover",
        }
    }

    /// The change whose name, as [`as_str`](Self::as_str) gives it, is `name`.
    fn named(name: &str) -> Option<ChildChange> {
        ChildChange::ALL
            .into_iter()
            .find(|change| change.as_str() == name)
    }
}

/// The dump of `expansion` in the folder `inputs`: the expansion's fixture ROM, or the sheet of the
/// full disc set in [`DISC_FOLDER`].
fn dump_in(inputs: &Path, expansion: Expansion) -> PathBuf {
    match expansion {
        Expansion::N64 => inputs.join(N64_DUMP),
        Expansion::Dreamcast => inputs.join(DISC_FOLDER).join(full_disc().sheet),
    }
}

/// What a change that stands told of itself in `notices`, as a child writes it: none when it told
/// nothing.
fn told(notices: &[ExpansionNotice]) -> Option<String> {
    (!notices.is_empty()).then(|| format!("{notices:?}"))
}

/// Makes `change` to the installation at `root` from the dumps in the folder `inputs`, with the
/// tests' stand-ins and the fault points at `faults`, and gives what it ended in: [`MADE`] for a
/// change that stands with nothing to tell, a switch that left the expansion off and a check that
/// found the tree whole with its receipt's pins holding; otherwise what it stood with, or its
/// failure's rule and what it left; for a recovery, what it did, as it is.
fn make(change: ChildChange, root: &Path, inputs: &Path, faults: &dyn FaultPoints) -> String {
    let cancel = Cancel::default();
    let job = Job {
        cancel: &cancel,
        progress: &NoProgress,
    };
    let refusing = refusing_to_retire(EXPANSION_RECEIPT);
    let standing = standing_in(faults, &FOLDERS);
    let settings = match change {
        ChildChange::RemoveN64FailingSecondMove => ExpansionSettings {
            rename: &refusing,
            ..standing
        },
        _ => standing,
    };
    let launcher = running();
    let n64_dump = || dump_in(inputs, Expansion::N64);
    let stood = match change {
        ChildChange::InstallN64 => install_with(
            root,
            Expansion::N64,
            &n64_dump(),
            &launcher,
            &job,
            &settings,
        )
        .map(|done| told(&done.notices)),
        ChildChange::RepairN64 => repair_with(
            root,
            Expansion::N64,
            &n64_dump(),
            &launcher,
            &job,
            &settings,
        )
        .map(|done| told(&done.notices)),
        ChildChange::InstallDreamcast => {
            let dump = dump_in(inputs, Expansion::Dreamcast);
            install_with(
                root,
                Expansion::Dreamcast,
                &dump,
                &launcher,
                &job,
                &settings,
            )
            .map(|done| told(&done.notices))
        }
        ChildChange::RemoveN64 | ChildChange::RemoveN64FailingSecondMove => {
            remove_with(root, Expansion::N64, &launcher, &job, &settings)
                .map(|done| told(&done.notices))
        }
        ChildChange::KeepOnN64 => keep_with(
            root,
            Expansion::N64,
            TreeName::On,
            &launcher,
            &job,
            &settings,
        )
        .map(|done| {
            // What the check of the tree kept told came first, then what the discard told.
            let mut notices = done.checked.map(|check| check.notices).unwrap_or_default();
            notices.extend(done.notices);
            told(&notices)
        }),
        ChildChange::ToggleN64 => {
            set_enabled_with(root, Expansion::N64, false, &launcher, &job, &settings).map(
                |switched| {
                    let off = switched.status.state == ExpansionState::Off;
                    (!off).then(|| format!("{switched:?}"))
                },
            )
        }
        ChildChange::AdoptN64 => {
            adopt_with(root, Expansion::N64, &launcher, &job, &settings).map(|_| None)
        }
        ChildChange::CheckN64 => check_with(root, Expansion::N64, None, &launcher, &job, &settings)
            .map(|checked| {
                let whole = checked.report.is_intact() && checked.pins_hold == Some(true);
                (!whole).then(|| format!("{checked:?}"))
            }),
        ChildChange::ForgetN64 => {
            forget_dump_with(root, Expansion::N64, &launcher, &job, &settings).map(|_| None)
        }
        ChildChange::Recover => {
            let recovery = UpdateSettings {
                faults,
                ..settings.recovery
            };
            let recovered = recover_with(root, &launcher, &mut Unrecorded, &job, &recovery);
            return format!("{recovered:?}");
        }
    };
    match stood {
        Ok(None) => MADE.to_owned(),
        Ok(Some(what)) => format!("{MADE} with {what}"),
        Err(failure) => format!("{}: {:?}", failure.error.rule(), failure.changes),
    }
}

/// A child's part of the kill tests, which does nothing unless [`KILL_DESTINATION`] names an
/// installation: makes the change [`KILL_CHANGE`] names to it from the dumps in the folder
/// [`KILL_ROOT`] names, with the tests' stand-ins, killed at the pass [`KILL`] names when it names
/// one. A change that ends before that pass writes what it ended in and ends the child with
/// [`FINISHED_EXIT_CODE`](crate::faults::FINISHED_EXIT_CODE), so that the child ends with the
/// kill's own code only when the kill came.
#[test]
fn killed_change() {
    let Some(destination) = env::var_os(KILL_DESTINATION).map(PathBuf::from) else {
        return;
    };
    let named = env::var(KILL_CHANGE).unwrap_or_default();
    let change =
        ChildChange::named(&named).unwrap_or_else(|| panic!("{KILL_CHANGE} names no change"));
    let killed = pass_given(KILL).map(|(point, at)| KillAt::new(point, at));
    let faults: &dyn FaultPoints = match &killed {
        Some(killed) => killed,
        None => &NoFaults,
    };
    finish(&make(
        change,
        &destination,
        &given_folder(KILL_ROOT),
        faults,
    ));
}

mod tests {
    use std::collections::BTreeMap;
    use std::fs;
    use std::path::{Path, PathBuf};
    use std::process::{Command, Stdio};
    use std::time::{Duration, SystemTime, UNIX_EPOCH};

    use gdl_extract::Expansion;
    #[cfg(windows)]
    use gdl_files::MAX_INSTALL_ROOT_UTF16;
    use gdl_files::{Cancel, Job, NoProgress};
    #[cfg(windows)]
    use gdl_fixtures::long_root;
    use gdl_fixtures::{
        EntryState, InstallFixture, RuntimeFiles, backdate, folder_names, snapshot, tree_entries,
    };
    use serde_json::Value;
    use tempfile::TempDir;

    use super::{
        ChildChange, DISC_FOLDER, KILL, KILL_CHANGE, KILL_DESTINATION, KILL_ROOT, MADE, dump_in,
        make,
    };
    use crate::compat::{Access, MIN_LAUNCHER};
    use crate::expansions::install::install_with;
    use crate::expansions::install::tests::{FOLDERS, standing_in};
    #[cfg(windows)]
    use crate::expansions::install::tests::{MAX_PATH_UNITS, deepest_utf16};
    use crate::expansions::journal::tests::running;
    use crate::expansions::remove::tests::copy_tree;
    use crate::expansions::settings::ExpansionSettings;
    use crate::expansions::status::tests::{install as lay_out, receipt_at};
    use crate::expansions::tests::{write_dreamcast_dump, write_n64_dump};
    use crate::expansions::{
        EXPANSION_RECEIPT, EXTRACTED, EXTRACTED_OFF, ExpansionPhase, TreeName, journal_name,
        retired_prefix, staging_prefix,
    };
    use crate::faults::{
        FINISHED_EXIT_CODE, FaultPoint, KILLED_EXIT_CODE, NoFaults, OUTCOME, lock_let_go, pass_name,
    };
    use crate::folder::{InstallFolder, JOURNAL_DIR, LOCK_FILE, RECEIPT_FILE, STATE_DIR};
    use crate::install::tests::assert_no_alpha_name;
    use crate::install::{Changes, RecoveryOutcome, SAVES_FOLDER, Unrecorded};
    use crate::recover::{
        ExpansionRecovery, RecoverError, Recovered, UpdateRecovery, recover_with,
    };
    use crate::test_platform::this_platform;

    /// The test a child of this program runs alone.
    const KILLED_CHANGE: &str = "expansions::kill::killed_change";

    /// The folder of a test's own that the installation is laid out in.
    const INSTALLATION: &str = "install";

    /// The save of the player's that stands in the installation's save folder while the tests
    /// change an expansion beside it.
    const SAVE: &str = "hero.json";

    /// When the installed tree a repair replaces, or a check or a forget writes the receipt of
    /// anew, was written: 2026-11-30T10:03:04Z, a day before the tests' clock writes the receipts
    /// of the changes they make.
    const A_DAY_BEFORE: u64 = 1_796_032_984;

    /// How many steps take back a repair killed once its old tree was put aside: the tree put
    /// back, then the staging, the retired folder and the journal removed.
    const REPAIR_ROLLBACK_STEPS: u32 = 4;

    /// How many steps take back a removal whose move of its receipt failed once its tree was put
    /// aside: the tree put back, then the retired folder and the journal removed.
    const REMOVAL_PUT_BACK_STEPS: u32 = 3;

    /// How many steps settle a change of the receipt that a kill left swapping, whether it was
    /// made or not: its staging removed, then its journal.
    const RECEIPT_SETTLING_STEPS: u32 = 2;

    /// The changes that write the N64 expansion's receipt alone: an adoption, a check and a
    /// forget.
    const RECEIPT_CHANGES: [ChildChange; 3] = [
        ChildChange::AdoptN64,
        ChildChange::CheckN64,
        ChildChange::ForgetN64,
    ];

    /// A pass of a fault point: the point and the pass, counted from 1.
    type Pass = (FaultPoint, u32);

    /// Lays out what stands before a change in the installation at the root it is given.
    type Lay<'a> = &'a dyn Fn(&Path);

    /// Every entry of an installation, as [`contents`] gives them.
    type Contents = BTreeMap<String, Option<String>>;

    /// How many times an install or a repair passes the stage, once the tree is extracted, once
    /// its receipt is staged and once its journal is written.
    const STAGE_PASSES: u32 = 3;

    /// How many times an install, a repair, a removal or a discard passes the commit: as its
    /// journal is written as swapping and as it moves to committed.
    const COMMIT_PASSES: u32 = 2;

    /// How many times a change of the receipt passes the cleanup: as its staging and as its
    /// journal are removed.
    const RECEIPT_CLEANUP_PASSES: u32 = 2;

    /// How many times a discard passes the cleanup: as its retired folder and as its journal are
    /// removed.
    const DISCARD_CLEANUP_PASSES: u32 = 2;

    /// The dumps the changes are made from, written once for a test in a folder of its own, so that
    /// the receipt of every change the test makes names the same dump: the expansion's fixture ROM,
    /// and in [`DISC_FOLDER`] beside it the full disc set.
    struct Inputs(TempDir);

    impl Inputs {
        fn new() -> Inputs {
            let dir = tempfile::tempdir().unwrap();
            write_n64_dump(dir.path());
            write_dreamcast_dump(&dir.path().join(DISC_FOLDER));
            Inputs(dir)
        }

        /// The folder holding the dumps.
        fn path(&self) -> &Path {
            self.0.path()
        }
    }

    /// How a change passes the points that decide what a kill leaves.
    #[derive(Clone, Copy, Debug)]
    enum Shape {
        /// An install or a repair: how many of its publish passes come before its tree is in
        /// place, each name put aside and the expansion's folder made, and how many its cleanup
        /// takes, the retired folder removed when there is one, then the staging and the journal.
        Swap { before_tree: u32, cleanup: u32 },
        /// A removal or a discard: how many names it puts aside, and how many passes its cleanup
        /// takes, the retired folder removed, then for a removal the expansion's folder while it
        /// holds nothing, and the journal.
        Retire { names: u32, cleanup: u32 },
        /// A switch: its journal written, its tree renamed and its journal removed.
        Switch,
        /// A change of the receipt alone: its receipt staged, its journal written, its receipt
        /// moved into place, then its staging and its journal removed.
        Receipt,
        /// A discard beside the launcher's receipt: the check of the tree kept recorded in the
        /// receipt as a change of the receipt alone records one, then the tree not kept put aside
        /// as a discard puts it aside.
        CheckedDiscard,
    }

    /// An install of an expansion whose folder does not stand: the folder made, then the tree and
    /// the receipt put in place; the staging and the journal removed.
    const INSTALL: Shape = Shape::Swap {
        before_tree: 1,
        cleanup: 2,
    };

    /// A repair of a receipted tree that is on: the tree and the receipt put aside, then the new
    /// ones put in place; the retired folder, the staging and the journal removed.
    const REPAIR: Shape = Shape::Swap {
        before_tree: 2,
        cleanup: 3,
    };

    /// A removal of a receipted tree that is on, alone in the expansion's folder: the tree and the
    /// receipt put aside; the retired folder, the expansion's folder and the journal removed.
    const REMOVAL: Shape = Shape::Retire {
        names: 2,
        cleanup: 3,
    };

    /// A discard of the tree that is off beside the one that is on: that tree put aside; the
    /// retired folder and the journal removed.
    const DISCARD: Shape = Shape::Retire {
        names: 1,
        cleanup: DISCARD_CLEANUP_PASSES,
    };

    /// What a kill leaves of a change, and what the next start's recovery makes of it.
    struct Left {
        /// The phase the change's journal was left at; `None` when no journal stands.
        phase: Option<ExpansionPhase>,
        /// What the recovery does to the change.
        outcome: ExpansionRecovery,
        /// How far the expansion is left changed.
        stands: Stands,
    }

    /// How far a change a kill stopped stands once the next start's recovery settles it.
    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    enum Stands {
        /// The expansion as it was before the change.
        Before,
        /// For a discard beside the launcher's receipt, the check of the tree kept recorded in the
        /// receipt, and nothing yet taken out.
        Checked,
        /// The expansion as the change leaves it.
        After,
    }

    impl Shape {
        /// The points a change of this shape passes, in the order it first passes them.
        fn points(self) -> &'static [FaultPoint] {
            use FaultPoint::{
                ExpansionCleanup, ExpansionCommit, ExpansionPublish, ExpansionRetire,
                ExpansionStage,
            };

            match self {
                Shape::Swap { .. } | Shape::Receipt => &[
                    ExpansionStage,
                    ExpansionCommit,
                    ExpansionPublish,
                    ExpansionCleanup,
                ],
                Shape::Retire { .. } => &[ExpansionCommit, ExpansionRetire, ExpansionCleanup],
                Shape::Switch => &[ExpansionCommit, ExpansionPublish, ExpansionCleanup],
                Shape::CheckedDiscard => &[
                    ExpansionStage,
                    ExpansionCommit,
                    ExpansionPublish,
                    ExpansionRetire,
                    ExpansionCleanup,
                ],
            }
        }

        /// How many times a change of this shape that nothing stops passes `point`.
        fn passes(self, point: FaultPoint) -> u32 {
            match (self, point) {
                (Shape::Swap { .. }, FaultPoint::ExpansionStage) => STAGE_PASSES,
                (Shape::Swap { .. } | Shape::Retire { .. }, FaultPoint::ExpansionCommit) => {
                    COMMIT_PASSES
                }
                // The tree's move, then the receipt's.
                (Shape::Swap { before_tree, .. }, FaultPoint::ExpansionPublish) => before_tree + 2,
                (
                    Shape::Swap { cleanup, .. } | Shape::Retire { cleanup, .. },
                    FaultPoint::ExpansionCleanup,
                ) => cleanup,
                (Shape::Retire { names, .. }, FaultPoint::ExpansionRetire) => names,
                (Shape::Receipt, FaultPoint::ExpansionCleanup) => RECEIPT_CLEANUP_PASSES,
                // The receipt's journal written; then the discard's, and moved to committed.
                (Shape::CheckedDiscard, FaultPoint::ExpansionCommit) => 1 + COMMIT_PASSES,
                // The receipt's staging and journal removed; then the discard's retired folder
                // and journal.
                (Shape::CheckedDiscard, FaultPoint::ExpansionCleanup) => {
                    RECEIPT_CLEANUP_PASSES + DISCARD_CLEANUP_PASSES
                }
                // The receipt staged and moved; the one tree put aside.
                (
                    Shape::CheckedDiscard,
                    FaultPoint::ExpansionStage
                    | FaultPoint::ExpansionPublish
                    | FaultPoint::ExpansionRetire,
                ) => 1,
                // A change of one move passes its other points once.
                (
                    Shape::Switch,
                    FaultPoint::ExpansionCommit
                    | FaultPoint::ExpansionPublish
                    | FaultPoint::ExpansionCleanup,
                )
                | (
                    Shape::Receipt,
                    FaultPoint::ExpansionStage
                    | FaultPoint::ExpansionCommit
                    | FaultPoint::ExpansionPublish,
                ) => 1,
                // The rest are another change's, or a rollback's.
                _ => 0,
            }
        }

        /// What a kill at the `at`-th pass of `point` leaves, and what the next start makes of it:
        /// before the journal, a staging it sweeps; an install or a repair staged, or swapping
        /// until its tree is in place, and a change of one move swapping until that move is made,
        /// a change it takes back; a removal or a discard swapping, whatever it has moved, and any
        /// other change swapping once its tree is in place or its one move made, the staging of a
        /// change of the receipt gone or not, a change it finishes; once the journal records the
        /// change committed, a cleanup it completes; and once the journal is gone, nothing. A
        /// discard beside the launcher's receipt is a change of the receipt and then a discard,
        /// each left as it is alone: the check recorded once the receipt's move is made.
        fn left(self, point: FaultPoint, at: u32) -> Left {
            use ExpansionPhase::{Committed, Staged, Swapping};
            use ExpansionRecovery::{CleanedUp, Finished, Nothing};
            use Stands::{After, Before, Checked};

            let last = at == self.passes(point);
            let (phase, outcome, stands) = match (self, point) {
                (_, FaultPoint::ExpansionCleanup) if last => (None, Nothing, After),
                (Shape::CheckedDiscard, _) => match (point, at) {
                    (FaultPoint::ExpansionStage, _) => (None, Nothing, Before),
                    (FaultPoint::ExpansionCommit, 1) => (Some(Swapping), rolled_back(), Before),
                    (FaultPoint::ExpansionPublish, _) | (FaultPoint::ExpansionCleanup, 1) => {
                        (Some(Swapping), Finished, Checked)
                    }
                    (FaultPoint::ExpansionCleanup, 2) => (None, Nothing, Checked),
                    (FaultPoint::ExpansionCommit, 2) | (FaultPoint::ExpansionRetire, _) => {
                        (Some(Swapping), Finished, After)
                    }
                    (FaultPoint::ExpansionCommit | FaultPoint::ExpansionCleanup, _) => {
                        (Some(Committed), CleanedUp, After)
                    }
                    (other, _) => panic!("a checked discard passes no {other:?}"),
                },
                (Shape::Swap { .. }, FaultPoint::ExpansionStage) if at < STAGE_PASSES => {
                    (None, Nothing, Before)
                }
                (Shape::Receipt, FaultPoint::ExpansionStage) => (None, Nothing, Before),
                (Shape::Swap { .. }, FaultPoint::ExpansionStage) => {
                    (Some(Staged), rolled_back(), Before)
                }
                (Shape::Swap { .. } | Shape::Retire { .. }, FaultPoint::ExpansionCommit)
                    if at == COMMIT_PASSES =>
                {
                    (Some(Committed), CleanedUp, After)
                }
                (Shape::Swap { .. } | Shape::Retire { .. }, FaultPoint::ExpansionCleanup) => {
                    (Some(Committed), CleanedUp, After)
                }
                (
                    Shape::Retire { .. },
                    FaultPoint::ExpansionCommit | FaultPoint::ExpansionRetire,
                ) => (Some(Swapping), Finished, After),
                (Shape::Swap { before_tree, .. }, FaultPoint::ExpansionPublish)
                    if at <= before_tree =>
                {
                    (Some(Swapping), rolled_back(), Before)
                }
                (
                    Shape::Swap { .. } | Shape::Switch | Shape::Receipt,
                    FaultPoint::ExpansionCommit,
                ) => (Some(Swapping), rolled_back(), Before),
                (
                    Shape::Swap { .. } | Shape::Switch | Shape::Receipt,
                    FaultPoint::ExpansionPublish,
                )
                | (Shape::Receipt, FaultPoint::ExpansionCleanup) => {
                    (Some(Swapping), Finished, After)
                }
                (shape, other) => panic!("a change of shape {shape:?} passes no {other:?}"),
            };
            Left {
                phase,
                outcome,
                stands,
            }
        }
    }

    /// How the next start's recovery settles what a kill left of a change: the point it passes
    /// after each of its steps, how many steps it takes, the phase the change's journal stands at
    /// between them, what it gives, and whether the change stands once it is settled.
    struct Settling {
        point: FaultPoint,
        steps: u32,
        phase: ExpansionPhase,
        outcome: ExpansionRecovery,
        changed: bool,
    }

    /// What a recovery that took a change back gives.
    fn rolled_back() -> ExpansionRecovery {
        ExpansionRecovery::RolledBack { kept: Vec::new() }
    }

    /// What a recovery gives that did `outcome` to a change to `expansion`, swept `swept` and did
    /// nothing else.
    fn only(expansion: Expansion, outcome: ExpansionRecovery, swept: Vec<String>) -> Recovered {
        let mut recovered = Recovered {
            install: RecoveryOutcome::Nothing,
            update: UpdateRecovery::Nothing,
            n64: ExpansionRecovery::Nothing,
            dreamcast: ExpansionRecovery::Nothing,
            swept,
            left: Vec::new(),
        };
        match expansion {
            Expansion::N64 => recovered.n64 = outcome,
            Expansion::Dreamcast => recovered.dreamcast = outcome,
        }
        recovered
    }

    /// The clock of a change made [`A_DAY_BEFORE`].
    fn a_day_before() -> SystemTime {
        UNIX_EPOCH + Duration::from_secs(A_DAY_BEFORE)
    }

    /// Installs the N64 expansion into the installation at `root` from the ROM in `inputs`, in this
    /// process, its receipt written [`A_DAY_BEFORE`]: a tree a repair replaces, or whose receipt a
    /// check or a forget writes anew.
    fn installed_a_day_before(root: &Path, inputs: &Inputs) {
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        let settings = ExpansionSettings {
            clock: &a_day_before,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let dump = dump_in(inputs.path(), Expansion::N64);
        let done = install_with(root, Expansion::N64, &dump, &running(), &job, &settings).unwrap();
        assert!(done.notices.is_empty(), "{:?}", done.notices);
    }

    /// Makes `change` to the installation at `root` from `inputs` in this process, nothing
    /// stopping it, and asserts that it stands with nothing to tell.
    #[track_caller]
    fn made(root: &Path, inputs: &Inputs, change: ChildChange) {
        assert_eq!(make(change, root, inputs.path(), &NoFaults), MADE);
    }

    /// Writes a save of the player's in the save folder of the installation at `root`.
    fn save_of_the_players(root: &Path) {
        fs::write(root.join(SAVES_FOLDER).join(SAVE), b"the player's").unwrap();
    }

    /// Lays out in the installation at `root`, from `inputs`, what stands before `change`, one of
    /// [`RECEIPT_CHANGES`]: the N64 expansion installed a day before, its receipt remembering the
    /// ROM, for a check or a forget; and for an adoption its tree alone, as a player who copied it
    /// in by hand leaves it, without the receipt.
    fn lay_for_receipt(change: ChildChange, root: &Path, inputs: &Inputs) {
        installed_a_day_before(root, inputs);
        if change == ChildChange::AdoptN64 {
            fs::remove_file(receipt_at(root, Expansion::N64)).unwrap();
        }
    }

    /// Every entry of the installation at `root`, by its path with `/` between its names: a folder
    /// as `None` and a file as the digest of its bytes, but the lock and a journal folder that
    /// holds nothing, which a change leaves made.
    fn contents(root: &Path) -> Contents {
        let mut entries = tree_entries(root);
        entries.remove(&format!("{STATE_DIR}/{LOCK_FILE}"));
        let journals = format!("{STATE_DIR}/{JOURNAL_DIR}");
        let inside = format!("{journals}/");
        if !entries.keys().any(|path| path.starts_with(&inside)) {
            entries.remove(&journals);
        }
        entries
    }

    /// `contents` with the entry at the path `from`, and every entry below it, put at the path
    /// `to` instead, each path with `/` between its names; or left out where `to` is none.
    fn moved(contents: &Contents, from: &str, to: Option<&str>) -> Contents {
        let below = format!("{from}/");
        contents
            .iter()
            .filter_map(|(path, entry)| {
                let rest = if path == from {
                    ""
                } else if let Some(rest) = path.strip_prefix(&below) {
                    rest
                } else {
                    return Some((path.clone(), entry.clone()));
                };
                let to = to?;
                let path = if rest.is_empty() {
                    to.to_owned()
                } else {
                    format!("{to}/{rest}")
                };
                Some((path, entry.clone()))
            })
            .collect()
    }

    /// `before`, what an installation held before a discard beside the launcher's receipt, with
    /// `expansion`'s receipt as `after`, what it holds once the discard stands, holds it: what the
    /// installation holds once the check of the tree kept is recorded, and nothing taken out.
    fn checked_in(before: &Contents, after: &Contents, expansion: Expansion) -> Contents {
        let receipt = format!("{}/{EXPANSION_RECEIPT}", expansion.as_str());
        let mut checked = before.clone();
        checked.insert(receipt.clone(), after[&receipt].clone());
        checked
    }

    /// The path of `expansion`'s tree `tree` in an installation, as [`contents`] names it.
    fn tree_path(expansion: Expansion, tree: TreeName) -> String {
        format!("{}/{}", expansion.as_str(), tree.as_str())
    }

    /// An installation that a child changes or recovers, laid out afresh in a folder of the test's
    /// own, and what stood in it before.
    struct Killed {
        /// The folder of the test's own.
        dir: TempDir,
        /// The installation.
        root: PathBuf,
        /// The expansion the child changes.
        expansion: Expansion,
        /// Every entry of the installation outside the expansion's folder and the launcher's
        /// state, with its time of change, as it was before any child ran.
        rest: BTreeMap<PathBuf, EntryState>,
    }

    impl Killed {
        /// An installation in a folder below the test's own, where `lay` laid out what stands
        /// before a change to `expansion`.
        fn new(expansion: Expansion, lay: Lay<'_>) -> Killed {
            let dir = tempfile::tempdir().unwrap();
            let root = dir.path().join(INSTALLATION);
            Killed::at(dir, root, expansion, lay)
        }

        /// An installation as [`new`](Self::new) lays one out, whose path is as long as an
        /// installation's may be.
        #[cfg(windows)]
        fn longest(expansion: Expansion, lay: Lay<'_>) -> Killed {
            let dir = tempfile::tempdir().unwrap();
            let root = long_root(dir.path(), MAX_INSTALL_ROOT_UTF16).unwrap();
            Killed::at(dir, root, expansion, lay)
        }

        /// An installation of the first launcher's release at `root`, in `dir`, where `lay` laid
        /// out what stands before a change to `expansion`; every entry is then given a time of
        /// change long before, so that a write the change makes outside its names shows.
        fn at(dir: TempDir, root: PathBuf, expansion: Expansion, lay: Lay<'_>) -> Killed {
            let runtime = RuntimeFiles::standard(this_platform().as_str(), MIN_LAUNCHER);
            InstallFixture::write(&root, runtime).unwrap();
            lay(&root);
            backdate(&root).unwrap();
            let rest = rest_of(&root, expansion);
            Killed {
                dir,
                root,
                expansion,
                rest,
            }
        }

        /// What the installation holds, as [`contents`] gives it.
        fn contents(&self) -> Contents {
            contents(&self.root)
        }

        /// The installation's state folder.
        fn state(&self) -> PathBuf {
            self.root.join(STATE_DIR)
        }

        /// The phase the expansion's journal records; `None` when there is none.
        fn journal_phase(&self) -> Option<ExpansionPhase> {
            let path = self
                .state()
                .join(JOURNAL_DIR)
                .join(journal_name(self.expansion));
            let bytes = fs::read(path).ok()?;
            let journal: Value = serde_json::from_slice(&bytes).unwrap();
            Some(serde_json::from_value(journal["phase"].clone()).unwrap())
        }

        /// The names in the state folder that begin with `prefix`.
        fn prefixed(&self, prefix: &str) -> Vec<String> {
            folder_names(&self.state())
                .unwrap()
                .into_iter()
                .filter(|name| name.starts_with(prefix))
                .collect()
        }

        /// The expansion's stagings in the state folder.
        fn stagings(&self) -> Vec<String> {
            self.prefixed(staging_prefix(self.expansion))
        }

        /// The expansion's retired folders in the state folder.
        fn retired_folders(&self) -> Vec<String> {
            self.prefixed(retired_prefix(self.expansion))
        }

        /// The names in the state folder that a change to an expansion makes and its cleanup
        /// removes: its stagings, its retired folders and its journals, with their pending files.
        fn leftovers(&self) -> Vec<String> {
            let mut names: Vec<String> = folder_names(&self.state())
                .unwrap()
                .into_iter()
                .filter(|name| name.starts_with("stage-") || name.starts_with("retired-"))
                .collect();
            let journals = self.state().join(JOURNAL_DIR);
            if journals.exists() {
                let listed = folder_names(&journals).unwrap();
                names.extend(listed.iter().map(|name| format!("{JOURNAL_DIR}/{name}")));
            }
            names
        }

        /// Runs a child of this test program that makes `change` to the installation from
        /// `inputs`, killed at `kill` when it is given, and asserts that the child left no alpha
        /// installer's name. Gives `None` when the kill ended it, and otherwise what its change
        /// ended in.
        fn run(
            &self,
            inputs: &Inputs,
            context: &str,
            change: ChildChange,
            kill: Option<Pass>,
        ) -> Option<String> {
            let mut child = Command::new(std::env::current_exe().unwrap());
            child
                .args(["--exact", KILLED_CHANGE, "--test-threads", "1"])
                .env(KILL_ROOT, inputs.path())
                .env(KILL_DESTINATION, &self.root)
                .env(KILL_CHANGE, change.as_str())
                .stdin(Stdio::null());
            match kill {
                Some((point, at)) => child.env(KILL, pass_name(point, at)),
                None => child.env_remove(KILL),
            };
            #[cfg(windows)]
            {
                use std::os::windows::process::CommandExt;
                use windows_sys::Win32::System::Threading::CREATE_NO_WINDOW;

                child.creation_flags(CREATE_NO_WINDOW);
            }
            let output = {
                let _one = crate::one_test_child();
                child.output().unwrap()
            };
            let stdout = String::from_utf8_lossy(&output.stdout);
            let written = || format!("{stdout}{}", String::from_utf8_lossy(&output.stderr));
            self.holds_no_alpha_name(&format!("{context}, the child ended"));
            match output.status.code() {
                Some(KILLED_EXIT_CODE) => None,
                Some(FINISHED_EXIT_CODE) => {
                    let outcome = stdout.lines().find_map(|line| line.strip_prefix(OUTCOME));
                    let outcome = outcome.unwrap_or_else(|| panic!("{context}: {}", written()));
                    Some(outcome.to_owned())
                }
                _ => panic!("{context}: {}: {}", output.status, written()),
            }
        }

        /// Runs a child as [`run`](Self::run) does, and asserts that the kill at `kill` ended it.
        fn kill(&self, inputs: &Inputs, context: &str, change: ChildChange, kill: Pass) {
            if let Some(outcome) = self.run(inputs, context, change, Some(kill)) {
                panic!(
                    "{context}: the change ran past {}: {outcome}",
                    pass_name(kill.0, kill.1)
                );
            }
        }

        /// Recovers the installation in this process as the next start does, with the stand-ins,
        /// once a killed child's lock is let go, and gives what the recovery did; and asserts that
        /// the recovery left no alpha installer's name.
        fn recover(&self, context: &str) -> Recovered {
            lock_let_go(&InstallFolder::at(&self.root).unwrap(), context);
            let cancel = Cancel::default();
            let job = Job {
                cancel: &cancel,
                progress: &NoProgress,
            };
            let settings = standing_in(&NoFaults, &FOLDERS);
            let recovered = recover_with(
                &self.root,
                &running(),
                &mut Unrecorded,
                &job,
                &settings.recovery,
            )
            .unwrap_or_else(|error| panic!("{context}: {error}"));
            self.holds_no_alpha_name(&format!("{context}, recovered"));
            recovered
        }

        /// Asserts that no entry under the folder of the test's own, at any depth, has one of the
        /// alpha installer's names.
        #[track_caller]
        fn holds_no_alpha_name(&self, context: &str) {
            let walked = assert_no_alpha_name(self.dir.path(), context);
            // The installation's receipt is always there, so that a walk that met nothing cannot
            // pass.
            let below = self.root.strip_prefix(self.dir.path()).unwrap();
            let receipt = below.join(STATE_DIR).join(RECEIPT_FILE);
            assert!(walked.contains(&receipt), "{context}: {walked:?}");
        }

        /// Asserts that the installation holds `expected`, with nothing of a change to an
        /// expansion left in its state folder; that every entry outside the expansion's folder and
        /// the launcher's state is as it was, to its time of change; and that the game is still
        /// installed, as this launcher may change it, and playable.
        #[track_caller]
        fn holds(&self, expected: &Contents, context: &str) {
            assert_eq!(self.contents(), *expected, "{context}");
            assert_eq!(self.leftovers(), Vec::<String>::new(), "{context}");
            assert_eq!(rest_of(&self.root, self.expansion), self.rest, "{context}");
            let installed = InstallFolder::at(&self.root)
                .unwrap()
                .installed(&running())
                .unwrap_or_else(|error| panic!("{context}: {error}"));
            assert_eq!(installed.access, Access::Writable, "{context}");
            let executable = self.root.join(this_platform().executable());
            assert!(executable.is_file(), "{context}");
        }
    }

    /// Every entry of the installation at `root` outside `expansion`'s folder and the launcher's
    /// state, with its time of change.
    fn rest_of(root: &Path, expansion: Expansion) -> BTreeMap<PathBuf, EntryState> {
        snapshot(root)
            .unwrap()
            .into_iter()
            .filter(|(path, _)| {
                !path.as_os_str().is_empty()
                    && !path.starts_with(STATE_DIR)
                    && !path.starts_with(expansion.as_str())
            })
            .collect()
    }

    /// Kills `change` to `expansion`, made in a fresh installation where `lay` laid out what stands
    /// before it, at each pass of each point it passes in turn, until one runs past them all and
    /// the change stands; and after each kill recovers the installation as the next start does,
    /// holding what the kill left and what the recovery made of it to what `shape` says. Each
    /// point is passed as many times as `shape` says. Gives what the installation held before the
    /// change and what it holds once the change stands.
    fn every_pass_is_recovered(
        inputs: &Inputs,
        expansion: Expansion,
        change: ChildChange,
        lay: Lay<'_>,
        shape: Shape,
    ) -> (Contents, Contents) {
        let before = Killed::new(expansion, lay).contents();
        let after = {
            let done = Killed::new(expansion, lay);
            made(&done.root, inputs, change);
            done.contents()
        };
        assert_ne!(before, after);
        for &point in shape.points() {
            let mut at = 0;
            loop {
                at += 1;
                let context = format!("{} killed at {}", change.as_str(), pass_name(point, at));
                let killed = Killed::new(expansion, lay);
                if let Some(outcome) = killed.run(inputs, &context, change, Some((point, at))) {
                    assert_eq!(outcome, MADE, "{context}");
                    killed.holds(&after, &context);
                    break;
                }
                let left = shape.left(point, at);
                assert_eq!(killed.journal_phase(), left.phase, "{context}");
                // A kill before the journal leaves the staging alone, which the next start sweeps.
                let swept = if left.phase.is_none() && left.stands == Stands::Before {
                    let stagings = killed.stagings();
                    assert_eq!(stagings.len(), 1, "{context}: {stagings:?}");
                    stagings
                } else {
                    Vec::new()
                };
                let recovered = killed.recover(&context);
                assert_eq!(recovered, only(expansion, left.outcome, swept), "{context}");
                let expected = match left.stands {
                    Stands::Before => before.clone(),
                    Stands::Checked => checked_in(&before, &after, expansion),
                    Stands::After => after.clone(),
                };
                killed.holds(&expected, &context);
            }
            assert_eq!(at - 1, shape.passes(point), "{point:?}");
        }
        (before, after)
    }

    /// Kills `change` to `expansion`, made in a fresh installation where `lay` laid out what stands
    /// before it, at `first`, which leaves its journal swapping; then kills the recovery that
    /// settles what it left, as `settling` says, at each of its steps in turn, until one runs
    /// through. After each kill of the recovery, recovers the installation again in this process as
    /// the next start does, and holds it to what stood before the change, or to what the change
    /// leaves, as `settling` says. Some kill of the recovery must leave the change's journal
    /// standing with its staging gone.
    fn every_recovery_pass_is_settled(
        inputs: &Inputs,
        expansion: Expansion,
        change: ChildChange,
        lay: Lay<'_>,
        first: Pass,
        settling: &Settling,
    ) {
        let expected = {
            let laid = Killed::new(expansion, lay);
            if settling.changed {
                made(&laid.root, inputs, change);
            }
            laid.contents()
        };
        let mut past_the_staging = false;
        let mut at = 0;
        loop {
            at += 1;
            let kill = (settling.point, at);
            let context = format!(
                "{} killed at {}, then a recovery's {}",
                change.as_str(),
                pass_name(first.0, first.1),
                pass_name(kill.0, kill.1)
            );
            let killed = Killed::new(expansion, lay);
            killed.kill(inputs, &context, change, first);
            assert_eq!(
                killed.journal_phase(),
                Some(ExpansionPhase::Swapping),
                "{context}"
            );
            let outcome = killed.run(inputs, &context, ChildChange::Recover, Some(kill));
            if let Some(outcome) = outcome {
                let whole = Ok::<Recovered, RecoverError>(only(
                    expansion,
                    settling.outcome.clone(),
                    Vec::new(),
                ));
                assert_eq!(outcome, format!("{whole:?}"), "{context}");
                killed.holds(&expected, &context);
                break;
            }
            let next = match killed.journal_phase() {
                Some(phase) => {
                    assert_eq!(phase, settling.phase, "{context}");
                    past_the_staging |= killed.stagings().is_empty();
                    settling.outcome.clone()
                }
                None => ExpansionRecovery::Nothing,
            };
            assert_eq!(
                killed.recover(&context),
                only(expansion, next, Vec::new()),
                "{context}"
            );
            killed.holds(&expected, &context);
        }
        assert_eq!(at - 1, settling.steps, "{}", change.as_str());
        assert!(past_the_staging, "{}", change.as_str());
    }

    #[test]
    fn an_n64_install_killed_at_each_pass_recovers() {
        let inputs = Inputs::new();
        every_pass_is_recovered(
            &inputs,
            Expansion::N64,
            ChildChange::InstallN64,
            &|_| {},
            INSTALL,
        );
    }

    #[test]
    fn an_n64_repair_killed_at_each_pass_recovers() {
        let inputs = Inputs::new();
        let lay = |root: &Path| installed_a_day_before(root, &inputs);
        every_pass_is_recovered(
            &inputs,
            Expansion::N64,
            ChildChange::RepairN64,
            &lay,
            REPAIR,
        );
    }

    #[test]
    fn a_dreamcast_install_killed_at_each_pass_leaves_the_rest_as_it_was() {
        // The N64 expansion installed and a save of the player's: whatever pass a Dreamcast
        // install is killed at, the next start leaves every byte but the Dreamcast expansion's
        // and the launcher's state as it was, and the game installed and playable.
        let inputs = Inputs::new();
        let lay = |root: &Path| {
            made(root, &inputs, ChildChange::InstallN64);
            save_of_the_players(root);
        };
        every_pass_is_recovered(
            &inputs,
            Expansion::Dreamcast,
            ChildChange::InstallDreamcast,
            &lay,
            INSTALL,
        );
    }

    #[test]
    fn a_removal_killed_at_each_pass_is_finished() {
        // The N64 expansion installed and a save of the player's: whatever pass its removal is
        // killed at, the next start finishes it, taking the expansion's folder with it, and the
        // save stays as it was.
        let inputs = Inputs::new();
        let lay = |root: &Path| {
            made(root, &inputs, ChildChange::InstallN64);
            save_of_the_players(root);
        };
        let (before, after) = every_pass_is_recovered(
            &inputs,
            Expansion::N64,
            ChildChange::RemoveN64,
            &lay,
            REMOVAL,
        );
        assert_eq!(after, moved(&before, Expansion::N64.as_str(), None));
    }

    #[test]
    fn a_removal_killed_while_putting_its_names_back_is_taken_back() {
        // A removal whose move of its receipt fails puts back the tree it moved first, then
        // removes its retired folder and its journal. Killed at each of those steps in turn, the
        // next start finishes taking it back, its retired folder gone or not, or finds nothing
        // left to do; and a removal nothing kills reports the failure, the expansion as it was.
        let inputs = Inputs::new();
        let lay = |root: &Path| made(root, &inputs, ChildChange::InstallN64);
        let change = ChildChange::RemoveN64FailingSecondMove;
        let before = Killed::new(Expansion::N64, &lay).contents();
        let mut past_the_retired_folder = false;
        let mut at = 0;
        loop {
            at += 1;
            let kill = (FaultPoint::ExpansionRollback, at);
            let context = format!(
                "{} killed at {}",
                change.as_str(),
                pass_name(kill.0, kill.1)
            );
            let killed = Killed::new(Expansion::N64, &lay);
            if let Some(outcome) = killed.run(&inputs, &context, change, Some(kill)) {
                assert_eq!(
                    outcome,
                    format!("io: {:?}", Changes::RolledBack),
                    "{context}"
                );
                killed.holds(&before, &context);
                break;
            }
            let expected = match killed.journal_phase() {
                Some(phase) => {
                    assert_eq!(phase, ExpansionPhase::RollingBack, "{context}");
                    past_the_retired_folder |= killed.retired_folders().is_empty();
                    rolled_back()
                }
                None => ExpansionRecovery::Nothing,
            };
            assert_eq!(
                killed.recover(&context),
                only(Expansion::N64, expected, Vec::new()),
                "{context}"
            );
            killed.holds(&before, &context);
        }
        assert_eq!(at - 1, REMOVAL_PUT_BACK_STEPS);
        assert!(past_the_retired_folder);
    }

    #[test]
    fn a_discard_killed_at_each_pass_is_finished() {
        // Both of the N64 expansion's trees beside no receipt, so that keeping one reads nothing:
        // whatever pass keeping the one that is on is killed at, the next start finishes removing
        // the other, and the tree kept stays as it was.
        let inputs = Inputs::new();
        let lay = |root: &Path| {
            lay_out(root, Expansion::N64, TreeName::On);
            lay_out(root, Expansion::N64, TreeName::Off);
            fs::remove_file(receipt_at(root, Expansion::N64)).unwrap();
        };
        let (before, after) = every_pass_is_recovered(
            &inputs,
            Expansion::N64,
            ChildChange::KeepOnN64,
            &lay,
            DISCARD,
        );
        let off = tree_path(Expansion::N64, TreeName::Off);
        assert_eq!(after, moved(&before, &off, None));
    }

    #[test]
    fn a_discard_beside_its_receipt_killed_at_each_pass_is_settled() {
        // The N64 expansion installed a day before and a whole copy of its tree beside it, as a
        // player copies one by hand: whatever pass keeping the tree that is on is killed at, the
        // next start leaves the receipt as it was, or recording the read of the tree kept with
        // both trees standing, or the copy gone too.
        let inputs = Inputs::new();
        let lay = |root: &Path| {
            installed_a_day_before(root, &inputs);
            let folder = root.join(Expansion::N64.as_str());
            copy_tree(&folder.join(EXTRACTED), &folder.join(EXTRACTED_OFF));
        };
        let (before, after) = every_pass_is_recovered(
            &inputs,
            Expansion::N64,
            ChildChange::KeepOnN64,
            &lay,
            Shape::CheckedDiscard,
        );
        // The copy goes, and the receipt is written anew, recording the read of the tree kept.
        let off = tree_path(Expansion::N64, TreeName::Off);
        let receipt = format!("{}/{EXPANSION_RECEIPT}", Expansion::N64.as_str());
        assert_ne!(after[&receipt], before[&receipt]);
        assert_eq!(
            moved(&after, &receipt, None),
            moved(&moved(&before, &off, None), &receipt, None)
        );
    }

    #[test]
    fn a_switch_killed_at_each_pass_is_before_or_after() {
        // The N64 expansion installed and on: whatever pass switching it off is killed at, the
        // next start leaves it on or off, its tree byte for byte under one name or the other.
        let inputs = Inputs::new();
        let lay = |root: &Path| made(root, &inputs, ChildChange::InstallN64);
        let (before, after) = every_pass_is_recovered(
            &inputs,
            Expansion::N64,
            ChildChange::ToggleN64,
            &lay,
            Shape::Switch,
        );
        let on = tree_path(Expansion::N64, TreeName::On);
        let off = tree_path(Expansion::N64, TreeName::Off);
        assert_eq!(after, moved(&before, &on, Some(&off)));
    }

    #[test]
    fn an_adoption_check_or_forget_killed_at_each_pass_is_before_or_after() {
        // Whatever pass a change of the N64 expansion's receipt is killed at, the next start
        // leaves the receipt that stood before it, or none for an adoption, or the one it writes.
        let inputs = Inputs::new();
        for change in RECEIPT_CHANGES {
            let lay = |root: &Path| lay_for_receipt(change, root, &inputs);
            let (before, after) =
                every_pass_is_recovered(&inputs, Expansion::N64, change, &lay, Shape::Receipt);
            // Nothing but the receipt changes.
            let receipt = format!("{}/{EXPANSION_RECEIPT}", Expansion::N64.as_str());
            assert_eq!(
                moved(&after, &receipt, None),
                moved(&before, &receipt, None),
                "{}",
                change.as_str()
            );
        }
    }

    #[test]
    fn a_recovery_killed_while_rolling_back_is_finished_by_the_next() {
        // A repair killed once it put its old tree aside, then the recovery that takes it back
        // killed at each of its steps in turn, the steps past the staging's removal among them:
        // the next start finishes taking it back, or finds nothing left to do.
        let inputs = Inputs::new();
        let lay = |root: &Path| installed_a_day_before(root, &inputs);
        let taken_back = Settling {
            point: FaultPoint::ExpansionRollback,
            steps: REPAIR_ROLLBACK_STEPS,
            phase: ExpansionPhase::RollingBack,
            outcome: rolled_back(),
            changed: false,
        };
        every_recovery_pass_is_settled(
            &inputs,
            Expansion::N64,
            ChildChange::RepairN64,
            &lay,
            (FaultPoint::ExpansionPublish, 1),
            &taken_back,
        );
    }

    #[test]
    fn an_adoption_check_or_forget_whose_recovery_is_killed_is_settled_by_the_next() {
        // A change of the N64 expansion's receipt killed once its journal was written, its
        // receipt still staged, is taken back; one killed once its receipt was moved is
        // finished: either way its staging goes, then its journal. The recovery killed between
        // the two leaves the journal beside no staging, which the next start settles by the
        // receipt that stands in the expansion's folder.
        let inputs = Inputs::new();
        for change in RECEIPT_CHANGES {
            let lay = |root: &Path| lay_for_receipt(change, root, &inputs);
            let taken_back = Settling {
                point: FaultPoint::ExpansionRollback,
                steps: RECEIPT_SETTLING_STEPS,
                phase: ExpansionPhase::Swapping,
                outcome: rolled_back(),
                changed: false,
            };
            every_recovery_pass_is_settled(
                &inputs,
                Expansion::N64,
                change,
                &lay,
                (FaultPoint::ExpansionCommit, 1),
                &taken_back,
            );
            let finished = Settling {
                point: FaultPoint::ExpansionCleanup,
                outcome: ExpansionRecovery::Finished,
                changed: true,
                ..taken_back
            };
            every_recovery_pass_is_settled(
                &inputs,
                Expansion::N64,
                change,
                &lay,
                (FaultPoint::ExpansionPublish, 1),
                &finished,
            );
        }
    }

    #[cfg(windows)]
    #[test]
    fn a_long_root_install_or_repair_survives_a_kill() {
        let inputs = Inputs::new();
        let installed = {
            let done = Killed::new(Expansion::N64, &|_| {});
            made(&done.root, &inputs, ChildChange::InstallN64);
            done.contents()
        };

        // An install killed once its tree is in place, its receipt still staged: the next start
        // finishes it.
        let context = "an install killed at expansion.publish:2 under the longest root";
        let killed = Killed::longest(Expansion::N64, &|_| {});
        killed.kill(
            &inputs,
            context,
            ChildChange::InstallN64,
            (FaultPoint::ExpansionPublish, 2),
        );
        assert_eq!(killed.journal_phase(), Some(ExpansionPhase::Swapping));
        assert_eq!(
            killed.recover(context),
            only(Expansion::N64, ExpansionRecovery::Finished, Vec::new())
        );
        killed.holds(&installed, context);

        // A repair killed once its old tree was put aside, the new one staged: both reach past
        // what a path without a verbatim prefix reaches. The recovery that takes it back is
        // killed once it put the old tree back, and the next start finishes taking it back.
        let context = "a repair killed at expansion.publish:1 under the longest root";
        let lay = |root: &Path| installed_a_day_before(root, &inputs);
        let killed = Killed::longest(Expansion::N64, &lay);
        let before = killed.contents();
        killed.kill(
            &inputs,
            context,
            ChildChange::RepairN64,
            (FaultPoint::ExpansionPublish, 1),
        );
        for folders in [killed.stagings(), killed.retired_folders()] {
            assert_eq!(folders.len(), 1, "{folders:?}");
            let deepest = deepest_utf16(&killed.state().join(&folders[0]));
            assert!(deepest > MAX_PATH_UNITS, "{folders:?}: {deepest}");
        }
        killed.kill(
            &inputs,
            context,
            ChildChange::Recover,
            (FaultPoint::ExpansionRollback, 1),
        );
        assert_eq!(killed.journal_phase(), Some(ExpansionPhase::RollingBack));
        assert_eq!(
            killed.recover(context),
            only(Expansion::N64, rolled_back(), Vec::new())
        );
        killed.holds(&before, context);
    }

    #[cfg(windows)]
    #[test]
    fn a_long_root_removal_survives_a_kill() {
        let inputs = Inputs::new();
        let lay = |root: &Path| made(root, &inputs, ChildChange::InstallN64);
        let removed = {
            let done = Killed::new(Expansion::N64, &lay);
            made(&done.root, &inputs, ChildChange::RemoveN64);
            done.contents()
        };

        // A removal killed once it put the tree aside, its receipt still in place: the tree put
        // aside reaches past what a path without a verbatim prefix reaches, and the next start
        // finishes the removal.
        let context = "a removal killed at expansion.retire:1 under the longest root";
        let killed = Killed::longest(Expansion::N64, &lay);
        killed.kill(
            &inputs,
            context,
            ChildChange::RemoveN64,
            (FaultPoint::ExpansionRetire, 1),
        );
        assert_eq!(killed.journal_phase(), Some(ExpansionPhase::Swapping));
        let retired = killed.retired_folders();
        assert_eq!(retired.len(), 1, "{retired:?}");
        let deepest = deepest_utf16(&killed.state().join(&retired[0]));
        assert!(deepest > MAX_PATH_UNITS, "{retired:?}: {deepest}");
        assert_eq!(
            killed.recover(context),
            only(Expansion::N64, ExpansionRecovery::Finished, Vec::new())
        );
        killed.holds(&removed, context);
    }
}
