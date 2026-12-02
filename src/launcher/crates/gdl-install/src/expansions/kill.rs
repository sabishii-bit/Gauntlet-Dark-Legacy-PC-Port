//! Kills at every step of an expansion's install and repair, and of the recovery that takes one
//! back. The change, or the recovery, runs in a child of this test program, which ends itself at
//! the pass of a fault point the test names, as a crash or a kill stops a job: nothing is unwound,
//! and what the job held, its lock among it, is let go only as the system lets go of what a
//! program that ended held. The test then recovers the installation as the next start does, and
//! holds it to what that recovery must leave: the expansion as it was before the change, or as the
//! change leaves it, and every other name, the game, the player's saves and the other expansion
//! among them, as it was, each entry to its time of change, with the game still installed and
//! playable. After every child and every recovery, no entry in the test's folder has one of the
//! alpha installer's names. The children run one at a time.

use std::env;
use std::io::{self, Write};
use std::path::{Path, PathBuf};
use std::process;

use gdl_extract::Expansion;
use gdl_files::{Cancel, Job, NoProgress};

use super::install::tests::{FOLDERS, standing_in};
use super::install::{install_with, repair_with};
use super::journal::tests::running;
use super::tests::{N64_DUMP, full_disc};
use crate::faults::{FaultPoints, KillAt, NoFaults, pass_given};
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

/// The exit code of a child whose change ended before the pass it was to be killed at, having
/// written what it ended in: none that a run that passed, a test that failed, a name that matched
/// no test or a kill gives.
const FINISHED_EXIT_CODE: i32 = 72;

/// What starts the line a child writes what its change ended in on.
const OUTCOME: &str = "outcome: ";

/// What a child writes of an install or a repair that stands with nothing to tell.
const INSTALLED: &str = "installed";

/// What a child of this test program does to the installation.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum ChildChange {
    /// Installs the N64 expansion from the expansion's fixture ROM.
    InstallN64,
    /// Repairs the N64 expansion from that ROM.
    RepairN64,
    /// Installs the Dreamcast expansion from the full disc set.
    InstallDreamcast,
    /// Recovers the installation, as the next start does.
    Recover,
}

impl ChildChange {
    /// Every change a child makes.
    const ALL: [ChildChange; 4] = [
        ChildChange::InstallN64,
        ChildChange::RepairN64,
        ChildChange::InstallDreamcast,
        ChildChange::Recover,
    ];

    /// The change's name, as [`KILL_CHANGE`] gives it.
    fn as_str(self) -> &'static str {
        match self {
            ChildChange::InstallN64 => "installN64",
            ChildChange::RepairN64 => "repairN64",
            ChildChange::InstallDreamcast => "installDreamcast",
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

/// Makes `change` to the installation at `root` from the dumps in the folder `inputs`, with the
/// tests' stand-ins and the fault points at `faults`, and gives what it ended in: [`INSTALLED`]
/// for an install or a repair that stands with nothing to tell, otherwise what it stood with or
/// its failure's rule and what it left; for a recovery, what it did, as it is.
fn make(change: ChildChange, root: &Path, inputs: &Path, faults: &dyn FaultPoints) -> String {
    let cancel = Cancel::default();
    let job = Job {
        cancel: &cancel,
        progress: &NoProgress,
    };
    let settings = standing_in(faults, &FOLDERS);
    let put = match change {
        ChildChange::InstallN64 => {
            let dump = dump_in(inputs, Expansion::N64);
            install_with(root, Expansion::N64, &dump, &running(), &job, &settings)
        }
        ChildChange::RepairN64 => {
            let dump = dump_in(inputs, Expansion::N64);
            repair_with(root, Expansion::N64, &dump, &running(), &job, &settings)
        }
        ChildChange::InstallDreamcast => {
            let dump = dump_in(inputs, Expansion::Dreamcast);
            install_with(
                root,
                Expansion::Dreamcast,
                &dump,
                &running(),
                &job,
                &settings,
            )
        }
        ChildChange::Recover => {
            let recovery = UpdateSettings {
                faults,
                ..settings.recovery
            };
            let recovered = recover_with(root, &running(), &mut Unrecorded, &job, &recovery);
            return format!("{recovered:?}");
        }
    };
    match put {
        Ok(done) if done.notices.is_empty() => INSTALLED.to_owned(),
        Ok(done) => format!("{INSTALLED} with {:?}", done.notices),
        Err(failure) => format!("{}: {:?}", failure.error.rule(), failure.changes),
    }
}

/// Writes `outcome` on a line of its own, past the test harness's capture of what a test prints
/// and after the test's name the harness has begun a line with, and ends the child with
/// [`FINISHED_EXIT_CODE`].
fn finish(outcome: &str) -> ! {
    let mut out = io::stdout().lock();
    writeln!(out, "\n{OUTCOME}{outcome}")
        .and_then(|()| out.flush())
        .expect("a child's outcome is written");
    process::exit(FINISHED_EXIT_CODE)
}

/// A child's part of the kill tests, which does nothing unless [`KILL_DESTINATION`] names an
/// installation: makes the change [`KILL_CHANGE`] names to it from the dumps in the folder
/// [`KILL_ROOT`] names, with the tests' stand-ins, killed at the pass [`KILL`] names when it names
/// one. A change that ends before that pass writes what it ended in and ends the child with
/// [`FINISHED_EXIT_CODE`], so that the child ends with the kill's own code only when the kill came.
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
    use std::path::{Path, PathBuf};
    use std::process::{Command, Stdio};
    use std::thread;
    use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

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
        ChildChange, DISC_FOLDER, FINISHED_EXIT_CODE, INSTALLED, KILL, KILL_CHANGE,
        KILL_DESTINATION, KILL_ROOT, OUTCOME, dump_in, make,
    };
    use crate::compat::{Access, MIN_LAUNCHER};
    use crate::expansions::install::install_with;
    use crate::expansions::install::tests::{FOLDERS, standing_in};
    use crate::expansions::journal::tests::running;
    use crate::expansions::settings::ExpansionSettings;
    use crate::expansions::tests::{write_dreamcast_dump, write_n64_dump};
    #[cfg(windows)]
    use crate::expansions::{N64_RETIRED_PREFIX, N64_STAGING_PREFIX};
    use crate::expansions::{journal_name, staging_prefix};
    use crate::faults::{FaultPoint, KILLED_EXIT_CODE, NoFaults, pass_name};
    use crate::folder::{
        InstallFolder, JOURNAL_DIR, LOCK_FILE, LockError, RECEIPT_FILE, STATE_DIR,
    };
    use crate::install::tests::assert_no_alpha_name;
    use crate::install::{RecoveryOutcome, SAVES_FOLDER, Unrecorded};
    use crate::recover::{
        ExpansionRecovery, RecoverError, Recovered, UpdateRecovery, recover_with,
    };
    use crate::test_platform::this_platform;

    /// The test a child of this program runs alone.
    const KILLED_CHANGE: &str = "expansions::kill::killed_change";

    /// The folder of a test's own that the installation is laid out in.
    const INSTALLATION: &str = "install";

    /// When the installed tree a repair replaces was written: 2026-11-30T10:03:04Z, a day before
    /// the tests' clock writes the receipts of the changes they make.
    const A_DAY_BEFORE: u64 = 1_796_032_984;

    /// How many steps take back a repair killed once its old tree was put aside: the tree put
    /// back, then the staging, the retired folder and the journal removed.
    const REPAIR_ROLLBACK_STEPS: u32 = 4;

    /// How often the installation's lock is looked at again while a killed child's is not yet let
    /// go.
    const LOCK_RETRY_INTERVAL: Duration = Duration::from_millis(100);

    /// How long the lock a killed child held is waited for: Windows lets go of the locks of a
    /// program that ended some time after it ended.
    const LOCK_RELEASE_WAIT: Duration = Duration::from_secs(10);

    /// The most UTF-16 units a path reaches on Windows without a verbatim prefix.
    #[cfg(windows)]
    const MAX_PATH_UNITS: usize = 260;

    /// A pass of a fault point: the point and the pass, counted from 1.
    type Pass = (FaultPoint, u32);

    /// Lays out what stands before a change in the installation at the root it is given.
    type Lay<'a> = &'a dyn Fn(&Path);

    /// Every entry of an installation, as [`contents`] gives them.
    type Contents = BTreeMap<String, Option<String>>;

    /// The points an install or a repair passes, in the order it first passes them.
    const POINTS: [FaultPoint; 4] = [
        FaultPoint::ExpansionStage,
        FaultPoint::ExpansionCommit,
        FaultPoint::ExpansionPublish,
        FaultPoint::ExpansionCleanup,
    ];

    /// How many times an install or a repair passes the stage, once the tree is extracted, once
    /// its receipt is staged and once its journal is written.
    const STAGE_PASSES: u32 = 3;

    /// How many times it passes the commit: as its journal moves to swapping and to committed.
    const COMMIT_PASSES: u32 = 2;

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

    /// How an install or a repair passes the points that decide what a kill leaves: how many of
    /// its publish passes come before its tree is in place, and how many its cleanup takes.
    #[derive(Clone, Copy, Debug)]
    struct Shape {
        /// The passes of its swap before the tree's move: each name put aside, the expansion's
        /// folder made.
        before_tree: u32,
        /// The passes of its cleanup: the retired folder removed, when there is one, then the
        /// staging and the journal.
        cleanup: u32,
    }

    /// An install of an expansion whose folder does not stand: the folder made, then the tree and
    /// the receipt put in place; the staging and the journal removed.
    const INSTALL: Shape = Shape {
        before_tree: 1,
        cleanup: 2,
    };

    /// A repair of a receipted tree that is on: the tree and the receipt put aside, then the new
    /// ones put in place; the retired folder, the staging and the journal removed.
    const REPAIR: Shape = Shape {
        before_tree: 2,
        cleanup: 3,
    };

    /// What a kill leaves of a change, and what the next start's recovery makes of it.
    struct Left {
        /// The phase the change's journal was left at; `None` when no journal stands.
        phase: Option<&'static str>,
        /// What the recovery does to the change.
        outcome: ExpansionRecovery,
        /// Whether the expansion is left as the change leaves it, rather than as it was before.
        changed: bool,
    }

    impl Shape {
        /// How many times a change of this shape that nothing stops passes `point`.
        fn passes(self, point: FaultPoint) -> u32 {
            match point {
                FaultPoint::ExpansionStage => STAGE_PASSES,
                FaultPoint::ExpansionCommit => COMMIT_PASSES,
                // The tree's move, then the receipt's.
                FaultPoint::ExpansionPublish => self.before_tree + 2,
                FaultPoint::ExpansionCleanup => self.cleanup,
                // The rest are another job's, or a rollback's.
                _ => 0,
            }
        }

        /// What a kill at the `at`-th pass of `point` leaves: before the journal, a staging the
        /// next start sweeps; until the tree is in place, a change it takes back; once the tree is
        /// in place, a change it finishes, the receipt moved where it was not; once the journal
        /// records the change committed, a cleanup it finishes; and once the journal is gone,
        /// nothing.
        fn left(self, point: FaultPoint, at: u32) -> Left {
            let (phase, outcome, changed) = match point {
                FaultPoint::ExpansionStage if at < STAGE_PASSES => {
                    (None, ExpansionRecovery::Nothing, false)
                }
                FaultPoint::ExpansionStage => (Some("staged"), rolled_back(), false),
                FaultPoint::ExpansionCommit if at == 1 => (Some("swapping"), rolled_back(), false),
                FaultPoint::ExpansionCommit => {
                    (Some("committed"), ExpansionRecovery::CleanedUp, true)
                }
                FaultPoint::ExpansionPublish if at <= self.before_tree => {
                    (Some("swapping"), rolled_back(), false)
                }
                FaultPoint::ExpansionPublish => {
                    (Some("swapping"), ExpansionRecovery::Finished, true)
                }
                FaultPoint::ExpansionCleanup if at < self.cleanup => {
                    (Some("committed"), ExpansionRecovery::CleanedUp, true)
                }
                FaultPoint::ExpansionCleanup => (None, ExpansionRecovery::Nothing, true),
                other => panic!("an install or a repair that nothing stops passes no {other:?}"),
            };
            Left {
                phase,
                outcome,
                changed,
            }
        }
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
    /// process, its receipt written [`A_DAY_BEFORE`]: a tree a repair replaces.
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
        assert_eq!(make(change, root, inputs.path(), &NoFaults), INSTALLED);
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
        fn journal_phase(&self) -> Option<String> {
            let path = self
                .state()
                .join(JOURNAL_DIR)
                .join(journal_name(self.expansion));
            let bytes = std::fs::read(path).ok()?;
            let journal: Value = serde_json::from_slice(&bytes).unwrap();
            Some(journal["phase"].as_str().unwrap().to_owned())
        }

        /// The expansion's stagings in the state folder.
        fn stagings(&self) -> Vec<String> {
            let prefix = staging_prefix(self.expansion);
            folder_names(&self.state())
                .unwrap()
                .into_iter()
                .filter(|name| name.starts_with(prefix))
                .collect()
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
            let folder = InstallFolder::at(&self.root).unwrap();
            let begun = Instant::now();
            loop {
                match folder.lock() {
                    Ok(lock) => {
                        drop(lock);
                        break;
                    }
                    Err(LockError::Busy) if begun.elapsed() < LOCK_RELEASE_WAIT => {
                        thread::sleep(LOCK_RETRY_INTERVAL);
                    }
                    Err(error) => panic!("{context}: {error}"),
                }
            }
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
    /// point is passed as many times as `shape` says.
    fn every_pass_is_recovered(
        inputs: &Inputs,
        expansion: Expansion,
        change: ChildChange,
        lay: Lay<'_>,
        shape: Shape,
    ) {
        let before = Killed::new(expansion, lay).contents();
        let after = {
            let done = Killed::new(expansion, lay);
            made(&done.root, inputs, change);
            done.contents()
        };
        assert_ne!(before, after);
        for point in POINTS {
            let mut at = 0;
            loop {
                at += 1;
                let context = format!("{} killed at {}", change.as_str(), pass_name(point, at));
                let killed = Killed::new(expansion, lay);
                if let Some(outcome) = killed.run(inputs, &context, change, Some((point, at))) {
                    assert_eq!(outcome, INSTALLED, "{context}");
                    killed.holds(&after, &context);
                    break;
                }
                let left = shape.left(point, at);
                assert_eq!(killed.journal_phase().as_deref(), left.phase, "{context}");
                // A kill before the journal leaves the staging alone, which the next start sweeps.
                let swept = if left.phase.is_none() && !left.changed {
                    let stagings = killed.stagings();
                    assert_eq!(stagings.len(), 1, "{context}: {stagings:?}");
                    stagings
                } else {
                    Vec::new()
                };
                let recovered = killed.recover(&context);
                assert_eq!(recovered, only(expansion, left.outcome, swept), "{context}");
                killed.holds(if left.changed { &after } else { &before }, &context);
            }
            assert_eq!(at - 1, shape.passes(point), "{point:?}");
        }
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
            std::fs::write(root.join(SAVES_FOLDER).join("hero.json"), b"the player's").unwrap();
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
    fn a_recovery_killed_while_rolling_back_is_finished_by_the_next() {
        // A repair killed once it put its old tree aside, then the recovery that takes it back
        // killed at each of its steps in turn, the steps past the staging's removal among them:
        // the next start finishes taking it back, or finds nothing left to do.
        let inputs = Inputs::new();
        let lay = |root: &Path| installed_a_day_before(root, &inputs);
        let before = Killed::new(Expansion::N64, &lay).contents();
        let first = (FaultPoint::ExpansionPublish, 1);
        let mut past_the_staging = false;
        let mut at = 0;
        loop {
            at += 1;
            let kill = (FaultPoint::ExpansionRollback, at);
            let context = format!(
                "{}, then a recovery's {}",
                pass_name(first.0, first.1),
                pass_name(kill.0, kill.1)
            );
            let killed = Killed::new(Expansion::N64, &lay);
            killed.kill(&inputs, &context, ChildChange::RepairN64, first);
            assert_eq!(
                killed.journal_phase().as_deref(),
                Some("swapping"),
                "{context}"
            );
            let outcome = killed.run(&inputs, &context, ChildChange::Recover, Some(kill));
            if let Some(outcome) = outcome {
                let whole =
                    Ok::<Recovered, RecoverError>(only(Expansion::N64, rolled_back(), Vec::new()));
                assert_eq!(outcome, format!("{whole:?}"), "{context}");
                killed.holds(&before, &context);
                break;
            }
            let expected = match killed.journal_phase() {
                Some(phase) => {
                    assert_eq!(phase, "rollingBack", "{context}");
                    past_the_staging |= killed.stagings().is_empty();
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
        assert_eq!(at - 1, REPAIR_ROLLBACK_STEPS);
        assert!(past_the_staging);
    }

    /// How many UTF-16 units the longest path of an entry under `folder` takes.
    #[cfg(windows)]
    fn deepest_utf16(folder: &Path) -> usize {
        use std::os::windows::ffi::OsStrExt;

        let mut deepest = 0;
        let mut folders = vec![folder.to_path_buf()];
        while let Some(folder) = folders.pop() {
            for entry in std::fs::read_dir(&folder).unwrap() {
                let path = entry.unwrap().path();
                deepest = deepest.max(path.as_os_str().encode_wide().count());
                if path.is_dir() {
                    folders.push(path);
                }
            }
        }
        deepest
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
        assert_eq!(killed.journal_phase().as_deref(), Some("swapping"));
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
        for prefix in [N64_STAGING_PREFIX, N64_RETIRED_PREFIX] {
            let folders: Vec<String> = folder_names(&killed.state())
                .unwrap()
                .into_iter()
                .filter(|name| name.starts_with(prefix))
                .collect();
            assert_eq!(folders.len(), 1, "{prefix}: {folders:?}");
            let deepest = deepest_utf16(&killed.state().join(&folders[0]));
            assert!(deepest > MAX_PATH_UNITS, "{prefix}: {deepest}");
        }
        killed.kill(
            &inputs,
            context,
            ChildChange::Recover,
            (FaultPoint::ExpansionRollback, 1),
        );
        assert_eq!(killed.journal_phase().as_deref(), Some("rollingBack"));
        assert_eq!(
            killed.recover(context),
            only(Expansion::N64, rolled_back(), Vec::new())
        );
        killed.holds(&before, context);
    }
}
