//! Installing an expansion from the player's own dump into an installation the launcher made, or
//! repairing, refreshing or replacing the tree that stands of it from one: the folder judged
//! under the installation's lock once whatever jobs were left in it are recovered, the dump
//! identified, read and held to the trust, the room measured, the tree and its receipt staged in
//! the launcher's state folder under a journal, and, once the game is closed, what stands of the
//! expansion moved aside, then each new name moved into the expansion's folder by a rename that
//! never replaces anything, the receipt last.

use std::path::Path;
use std::sync::{Mutex, PoisonError};

use gdl_extract::{
    Expansion, ExtractError, READ_CARTRIDGE, READ_DISC, Strictness, check_dreamcast,
};
use gdl_files::{Hold, Job, PhaseId, Progress, RelPath, no_links};
use gdl_release::{Platform, Version};

use super::judge::{Judged, Judging, folder_refusal, judge_change, lock_refusal, recovery_refusal};
use super::plan::{Asked, PlannedChange, PlayersDump, extract_failure, verified_by};
use super::receipt::ExpansionSource;
use super::settings::ExpansionSettings;
use super::stage::{CheckedDump, NewTree, pass, stage};
use super::swap::Swap;
use super::{
    ExpansionChange, ExpansionError, ExpansionFailure, ExpansionInstalled, ExpansionNotice,
    TreeName,
};
use crate::awake::keep_awake;
use crate::catalog::{CopyPlace, shadow_report};
use crate::faults::FaultPoint;
use crate::folder::{InstallFolder, InstallLock, LockError, STATE_DIR};
use crate::hold::{HeldGame, HeldLock, game_closed_holding, lock_holding};
use crate::install::{Changes, PUBLISH, Unrecorded};
#[cfg(windows)]
use crate::platform;
use crate::recover::{ExpansionRecovery, recover_held};
use crate::update::{CHECK_INSTALLED, CLEANUP};

/// Installs `expansion` into the installation at `root` from the player's dump at `dump`, for the
/// launcher of version `running`, its progress and cancel taken from `job`. The system is kept
/// out of idle sleep while it runs, and on Windows set to fail a call that meets a critical error
/// rather than show a dialog. Each phase is told once, as it begins:
///
/// 1. `checkInstalled`: the installation's lock taken, held for while another job has it; under
///    it, whatever jobs were left in the folder recovered first, held for while the game runs
///    where a journal stands, an interrupted change to this expansion that the recovery left as
///    it stood refusing the install as [`ExpansionError::Left`], one to the other expansion
///    refusing nothing; then the folder judged as [`plan_install`](fn@super::plan_install) judges
///    it: an installation the launcher made and may change, at a path the game reaches files
///    below, the expansion's own journal readable, the launcher's names in the expansion's folder
///    as the change can take them, and on Unix the expansion's folder on the device of the
///    launcher's state. A name the launcher owns that stands there already is
///    [`ExpansionError::Present`], before the dump is read.
/// 2. `readCartridge` or `readDisc`: the dump's path read by its names and the dump identified by
///    its content, as [`plan`](fn@super::plan) identifies it; an N64 ROM read whole and checked
///    under the trust, a Dreamcast disc opened and measured under it; the room the tree, its
///    receipt and the margin need measured on the volume of the launcher's state, too little
///    being [`ExpansionError::Space`] before anything is made; then every file of a disc read
///    against the trust's fingerprints.
/// 3. `unpack` and `check`: the tree written into a staging of the state folder's under its name,
///    its receipt beside it, the staging synced, and the journal written as staged.
/// 4. `publish`: the game found closed at the installation's top, held for while it runs; the
///    cancel looked at for the last time; the journal moved to swapping; the expansion's folder
///    made when none stood, the tree moved into it, and the receipt: the commit point; the
///    journal moved to committed.
/// 5. `cleanup`: the staging and then the journal removed.
///
/// A failure or a cancel before the journal is written removes what the install made, and
/// changes nothing else: [`Changes::None`]. One from the journal on, before the receipt is in
/// place, a cancel while the install holds for the game among them, takes back what the install
/// made from its journal, every move undone and the staging and the journal removed, and the
/// installation is as it was: [`Changes::RolledBack`]. A rollback that stops leaves what it has
/// not taken back, with the journal, for the next start, and one that leaves the expansion's
/// folder it made, for something put in it since, leaves that: [`Changes::Kept`]. Past the
/// receipt nothing fails the install: what stops its cleanup is a notice,
/// [`ExpansionNotice::CleanupLeft`], with the journal kept for the next start; and a copy of the
/// expansion's maps the game would use before the new tree is another,
/// [`ExpansionNotice::Shadowed`].
pub fn install(
    root: &Path,
    expansion: Expansion,
    dump: &Path,
    running: &Version,
    job: &Job<'_>,
) -> Result<ExpansionInstalled, ExpansionFailure> {
    install_with(
        root,
        expansion,
        dump,
        running,
        job,
        &ExpansionSettings::shipped(),
    )
}

/// Installs the expansion as [`install`] does, asking the world beyond the folder through
/// `settings`.
pub(crate) fn install_with(
    root: &Path,
    expansion: Expansion,
    dump: &Path,
    running: &Version,
    job: &Job<'_>,
    settings: &ExpansionSettings<'_>,
) -> Result<ExpansionInstalled, ExpansionFailure> {
    put_in_place(
        root,
        expansion,
        dump,
        running,
        job,
        settings,
        Asked::Install,
    )
}

/// Repairs `expansion`'s tree in the installation at `root` from the player's dump at `dump`, for
/// the launcher of version `running`, its progress and cancel taken from `job`, as [`install`]
/// installs one, but over what stands of the expansion: its receipt with the tree beside it, the
/// receipt alone, or a tree it has none for, which is replaced. The new tree is written under the
/// name of the tree that stands, so that a tree that is off stays off, or as the tree that is on
/// where none stands. Once the game is closed, the tree and the receipt that stand are moved aside
/// into a retired folder of the launcher's state, the new tree and then its receipt are moved into
/// the expansion's folder, and the retired folder, with what it holds, is removed in the cleanup
/// before the staging.
/// The new receipt records the dump and the layout this launcher writes, so that a tree of an
/// earlier layout is refreshed to it, and carries the keys the old receipt holds beyond a
/// receipt's own, when that one reads as this launcher's. Every other name in the expansion's
/// folder stays as it stands.
///
/// The folder is judged as [`plan_repair`](fn@super::plan_repair) judges it: as [`install`]
/// judges it, but where nothing of the expansion stands the repair is [`ExpansionError::Absent`],
/// before the dump is read. The change is refused before the dump is read past its
/// identity when the dump, the one the old receipt remembers or the game's save folder lies inside
/// what it moves aside. The new tree needs its room while the old one stands: too little is
/// [`ExpansionError::SpaceForRepair`] where removing the old tree would make that room, and
/// [`ExpansionError::Space`] otherwise, before anything is made. A failure, a cancel or a stop
/// leaves the folder as [`install`] says, every name moved aside put back by a rollback.
pub fn repair(
    root: &Path,
    expansion: Expansion,
    dump: &Path,
    running: &Version,
    job: &Job<'_>,
) -> Result<ExpansionInstalled, ExpansionFailure> {
    repair_with(
        root,
        expansion,
        dump,
        running,
        job,
        &ExpansionSettings::shipped(),
    )
}

/// Repairs the expansion as [`repair`] does, asking the world beyond the folder through
/// `settings`.
pub(crate) fn repair_with(
    root: &Path,
    expansion: Expansion,
    dump: &Path,
    running: &Version,
    job: &Job<'_>,
    settings: &ExpansionSettings<'_>,
) -> Result<ExpansionInstalled, ExpansionFailure> {
    put_in_place(root, expansion, dump, running, job, settings, Asked::Repair)
}

/// Puts a new tree of `expansion` in place in the installation at `root` from the dump at `dump`,
/// by the launcher of version `running`, as `asked` says: an install as [`install`] does, or a
/// repair as [`repair`] does, asking the world beyond the folder through `settings`.
fn put_in_place(
    root: &Path,
    expansion: Expansion,
    dump: &Path,
    running: &Version,
    job: &Job<'_>,
    settings: &ExpansionSettings<'_>,
    asked: Asked,
) -> Result<ExpansionInstalled, ExpansionFailure> {
    #[cfg(windows)]
    platform::fail_critical_errors();
    let _awake = keep_awake();
    let phases = OncePerPhase::new(job.progress);
    let job = &Job {
        cancel: job.cancel,
        progress: &phases,
    };
    job.progress.phase(CHECK_INSTALLED);
    let (_lock, judged) =
        judged_under_lock(root, expansion, Judging::NewTree, running, job, settings)
            .map_err(unchanged)?;
    asked.refuse_other(&judged, expansion).map_err(unchanged)?;
    job.progress.phase(match expansion {
        Expansion::N64 => READ_CARTRIDGE,
        Expansion::Dreamcast => READ_DISC,
    });
    let (mut checked, source) =
        read_dump(&judged, expansion, dump, job, settings).map_err(unchanged)?;
    let new = NewTree {
        expansion,
        change: match judged.change {
            PlannedChange::Add => ExpansionChange::Install,
            PlannedChange::Repair | PlannedChange::Replace => ExpansionChange::Repair,
        },
        tree: judged.tree,
        source,
        verified: verified_by(expansion, &settings.trust),
        retire: &judged.retire,
        made_folder: !judged.folder_stands,
        replaces: judged.receipt.as_ref(),
        running,
    };
    let state = judged.root.join(STATE_DIR);
    let mut staged = stage(&state, &mut checked, new, job, settings)?;
    // The dump's files are let go before anything moves.
    drop(checked);
    let swap = Swap::new(&judged.root, expansion, settings);
    // From the journal on, until the receipt stands, whatever stops the install takes back what
    // it made.
    let swapped = pass(settings, FaultPoint::ExpansionStage, &state)
        .and_then(|()| {
            job.progress.phase(PUBLISH);
            game_closed(&judged.root, job, settings)
        })
        .and_then(|()| swap.begin(&mut staged, job))
        .and_then(|()| swap.publish(&staged))
        .and_then(|()| swap.commit(&staged));
    if let Err(error) = swapped {
        return Err(swap.taken_back(error, staged));
    }
    // The change stands from here on.
    let receipt = staged.receipt.clone();
    let mut notices = Vec::new();
    let committed = swap
        .pass(FaultPoint::ExpansionPublish)
        .and_then(|()| staged.journal.committed())
        .and_then(|()| swap.pass(FaultPoint::ExpansionCommit));
    let cleaned = committed.and_then(|()| {
        job.progress.phase(CLEANUP);
        swap.clean_up(staged)
    });
    if let Err(error) = cleaned {
        notices.push(ExpansionNotice::CleanupLeft {
            detail: error.to_string().into(),
        });
    }
    let used = shadow_report(&judged.root, expansion);
    if judged.tree == TreeName::On
        && let Some(used) = used
        && used.place != CopyPlace::Own
    {
        notices.push(ExpansionNotice::Shadowed(used));
    }
    Ok(ExpansionInstalled {
        expansion,
        change: judged.change,
        tree: judged.tree,
        receipt,
        notices,
    })
}

/// The installation at `root` judged for the change `judging` names to `expansion` by the launcher
/// of version `running`, with the lock that holds it: the lock taken, held for while another job
/// has it; whatever jobs were left in the folder recovered under it, held for while the game runs
/// where a journal stands; then the folder judged as the change's plan judges it. A folder that
/// cannot be taken as an installation, or whose state folder cannot hold the lock, is refused as
/// the plan refuses it, and as that says where the plan finds nothing to refuse. An interrupted
/// change to this expansion that its recovery left as it stood refuses the change as
/// [`ExpansionError::Left`], while one to the other expansion left so refuses nothing here.
pub(super) fn judged_under_lock(
    root: &Path,
    expansion: Expansion,
    judging: Judging,
    running: &Version,
    job: &Job<'_>,
    settings: &ExpansionSettings<'_>,
) -> Result<(InstallLock, Judged), ExpansionError> {
    let folder = InstallFolder::at(root).map_err(|error| folder_refusal(root, running, error))?;
    let locked = |job: &Job<'_>| {
        lock_holding(&folder, job, settings.hold_poll).map_err(|held| match held {
            HeldLock::Lock(LockError::Busy) => ExpansionError::Lock(LockError::Busy),
            HeldLock::Lock(error) => lock_refusal(root, running, error),
            HeldLock::Cancelled => ExpansionError::Cancelled,
        })
    };
    let lock = locked(job)?;
    let (recovered, lock) = recover_held(
        &folder,
        lock,
        running,
        &mut Unrecorded,
        job,
        &settings.recovery,
        false,
    )
    .map_err(recovery_refusal)?;
    if let ExpansionRecovery::Refused { refusal, detail } = recovered.of(expansion) {
        return Err(ExpansionError::Left {
            refusal: *refusal,
            detail: detail.clone(),
        });
    }
    let lock = match lock {
        Some(lock) => lock,
        // A fresh install its recovery took back gave its state folder up with the lock: what is
        // left is judged as any other folder is.
        None => locked(job)?,
    };
    let judged = judge_change(folder.root(), expansion, judging, running, settings)?;
    Ok((lock, judged))
}

/// Reads the dump at `dump` for `expansion`, judged as `judged` says, and holds it to the trust
/// as an installation holds it, measuring the room its tree needs beside what stands before any
/// of its files is read against fingerprints. Gives the dump checked, and what the receipt
/// records of it.
fn read_dump(
    judged: &Judged,
    expansion: Expansion,
    dump: &Path,
    job: &Job<'_>,
    settings: &ExpansionSettings<'_>,
) -> Result<(CheckedDump, ExpansionSource), ExpansionError> {
    let read = PlayersDump::identify(expansion, dump)?;
    judged.refuse_player_files(expansion, &read.files)?;
    let mode = Strictness::Install(&settings.trust);
    let (rom, tree_bytes) = match expansion {
        Expansion::N64 => {
            let rom = read.checked_rom(&mode, job)?;
            let bytes = rom.bytes();
            (Some(rom), bytes)
        }
        Expansion::Dreamcast => (None, read.tree_bytes(&mode, job)?),
    };
    judged
        .room(expansion, tree_bytes, settings)?
        .refuse_short()?;
    let (checked, source) = match rom {
        Some(rom) => (
            CheckedDump::Cartridge(rom),
            ExpansionSource::cartridge(&read.source, &read.read_at),
        ),
        None => {
            let disc = check_dreamcast(&read.read_at, &mode, job).map_err(extract_failure)?;
            (
                CheckedDump::Disc(disc),
                ExpansionSource::disc(&read.source, &settings.trust.disc),
            )
        }
    };
    // The check found a file for every track the sheet lists: one that was missing as the dump
    // was identified is a dump that changed while it was read.
    let source = source.ok_or_else(|| {
        ExpansionError::Extract(ExtractError::Changed {
            path: read.read_at.display().to_string().into(),
        })
    })?;
    Ok((checked, source))
}

/// Waits until the game the installation at `root` runs is closed, holding while it runs, as
/// the settings' probe finds it. A link at the executable or above it is refused first, since the
/// probe follows one. A launcher built for no release's platform has no game of its own to find.
pub(super) fn game_closed(
    root: &Path,
    job: &Job<'_>,
    settings: &ExpansionSettings<'_>,
) -> Result<(), ExpansionError> {
    let Some(platform) = Platform::of_this_build() else {
        return Ok(());
    };
    let executable = root.join(platform.executable());
    no_links(&executable).map_err(ExpansionError::files)?;
    game_closed_holding(
        &[executable.as_path()],
        settings.game_closed,
        job,
        settings.hold_poll,
    )
    .map_err(|held| match held {
        HeldGame::Game(error) => ExpansionError::Game(error),
        HeldGame::Cancelled => ExpansionError::Cancelled,
    })
}

/// The change's failure for `error`, before it changed anything.
pub(super) fn unchanged(error: ExpansionError) -> ExpansionFailure {
    ExpansionFailure {
        error,
        changes: Changes::None,
        checked: None,
    }
}

/// What a change that stopped left in the folder once it was to remove what it made, as `removed`
/// answered: `clean` where all of it went, and [`Changes::Kept`] where the system kept any of it,
/// which the next start's recovery or sweep then removes.
pub(super) fn changes_left<E>(removed: Result<(), E>, clean: Changes) -> Changes {
    if removed.is_ok() {
        clean
    } else {
        Changes::Kept
    }
}

/// A job's progress, told each phase once however many of the steps that run in it begin it: an
/// install tells the phase of reading the dump as it begins identifying it, and the checks and
/// the measure it reads the dump with each begin that phase again.
struct OncePerPhase<'a> {
    /// The job's own progress.
    job: &'a dyn Progress,
    /// The phase it was told last.
    last: Mutex<Option<PhaseId>>,
}

impl<'a> OncePerPhase<'a> {
    fn new(job: &'a dyn Progress) -> OncePerPhase<'a> {
        OncePerPhase {
            job,
            last: Mutex::new(None),
        }
    }
}

impl Progress for OncePerPhase<'_> {
    fn phase(&self, phase: PhaseId) {
        let told = {
            let mut last = self.last.lock().unwrap_or_else(PoisonError::into_inner);
            last.replace(phase) != Some(phase)
        };
        if told {
            self.job.phase(phase);
        }
    }

    fn advance(&self, done: u64, total: u64, item: Option<&RelPath>) {
        self.job.advance(done, total, item);
    }

    fn hold(&self, hold: Hold) {
        self.job.hold(hold);
    }

    fn resumed(&self) {
        self.job.resumed();
    }
}

#[cfg(test)]
pub(super) mod tests {
    use std::collections::BTreeMap;
    use std::fs;
    use std::io;
    use std::panic::{AssertUnwindSafe, catch_unwind};
    use std::path::{Path, PathBuf};
    use std::sync::Mutex;
    use std::sync::atomic::{AtomicBool, Ordering};
    use std::time::{Duration, SystemTime, UNIX_EPOCH};

    use gdl_extract::{
        DISC_FOLDER, DISC_MANIFEST, Expansion, ExtractError, Fingerprints, IP_BIN, N64_MANIFEST,
        NATIVE_MANIFEST, Strictness, Trust, check_dreamcast, check_n64, extract_dreamcast,
        extract_n64,
    };
    use gdl_files::{
        Cancel, Hold, Job, NoProgress, PAYLOAD_NAMES, PhaseId, Progress, RelPath, Staging, Volume,
        rename_noreplace, state_json, strip_verbatim,
    };
    use gdl_fixtures::{
        DiscSet, Edc, EntryState, SparseFile, backdate, expansion_rom, link_folder,
        make_alpha_markers, map_at, pretty_json, set_game_code, snapshot, synthetic_iso,
        tree_entries,
    };
    use gdl_media::{DumpRefusal, N64Rom, Sha256Digest, US_DISC, identify};
    use serde_json::{Value, json};

    use super::{install_with, repair_with};
    use crate::catalog::{CopyPlace, GAME_ASSETS, LaunchRoots, legends_maps, levels_below};
    use crate::destination::{FolderChecks, no_legends_copies};
    use crate::expansions::journal::tests::{LEFT_BY_OTHER_JOBS, running, write_journal};
    use crate::expansions::plan::{Asked, plan_asked_with, plan_with};
    use crate::expansions::settings::ExpansionSettings;
    use crate::expansions::status::status_with;
    use crate::expansions::status::tests::{install as lay_out, installation, receipt_at};
    use crate::expansions::tests::{N64_DUMP, test_trust, write_n64_dump};
    use crate::expansions::{
        EXPANSION_LAYOUT, EXPANSION_RECEIPT, EXTRACTED, EXTRACTED_OFF, ExpansionError,
        ExpansionFailure, ExpansionInstalled, ExpansionNotice, ExpansionReceipt, ExpansionRefusal,
        ExpansionSource, ExpansionState, MAX_EXPANSION_RECEIPT_LEN, MAX_SOURCE_TRACKS, N64_JOURNAL,
        N64_RETIRED_PREFIX, PlannedChange, PlayerFiles, ReceiptRead, SpaceRule, StatusReason,
        TreeName, VerifiedBy, journal_name, status, tree_size,
    };
    use crate::faults::{FailAt, FaultPoint, FaultPoints, Faults, NoFaults, OnPass, PanicAt};
    use crate::folder::{InstallFolder, JOURNAL_DIR, LOCK_FILE, STATE_DIR};
    use crate::install::{Changes, PUBLISH, Unrecorded};
    use crate::probe::GameUseError;
    use crate::recover::{ExpansionRecovery, Recovered, recover_with};
    use crate::update::{CHECK_INSTALLED, CLEANUP, UpdateSettings};

    /// How often the tests' holds look again: far more often than a job's, so that they run fast.
    const POLL: Duration = Duration::from_millis(20);

    /// When the tests' receipts are written: 2026-12-01T10:03:04Z.
    const WRITTEN_AT: u64 = 1_796_119_384;

    /// The folder of the test's own, beside the installation, that the tests keep their dumps in.
    const DUMPS: &str = "dumps";

    /// The maps the expansion's fixture ROM holds, as the game's search lists them.
    const N64_MAPS: [&str; 2] = ["mount1", "tower2"];

    /// The maps the catalog disc set holds, as the game's search lists them.
    const DREAMCAST_MAPS: [&str; 2] = ["levela1", "levelt1"];

    /// What the tests ask of a folder: what the system answers, but for a search for Legends
    /// copies, which finds none, whatever lies above the test's temporary folder.
    pub(in crate::expansions) const FOLDERS: FolderChecks<'static> = FolderChecks {
        legends_copies: &no_legends_copies,
        ..FolderChecks::SHIPPED
    };

    /// The tests' clock: always [`WRITTEN_AT`].
    fn written_at() -> SystemTime {
        UNIX_EPOCH + Duration::from_secs(WRITTEN_AT)
    }

    /// A closed-game probe that always finds the game closed.
    fn closed(_: &Path) -> Result<(), GameUseError> {
        Ok(())
    }

    /// The world beyond the folder as the install tests give it: the tests' trust, `folders`,
    /// `faults`, a game that is closed, the tests' clock, holds that look again every [`POLL`]
    /// and the system's moves; and the recovery run first the same.
    pub(in crate::expansions) fn standing_in<'a>(
        faults: &'a dyn FaultPoints,
        folders: &'a FolderChecks<'a>,
    ) -> ExpansionSettings<'a> {
        ExpansionSettings {
            trust: test_trust(),
            folders,
            faults,
            game_closed: &closed,
            clock: &written_at,
            hold_poll: POLL,
            recovery: UpdateSettings {
                faults: &NoFaults,
                folders,
                game_closed: &closed,
                hold_poll: POLL,
                ..UpdateSettings::shipped()
            },
            ..ExpansionSettings::shipped()
        }
    }

    /// Installs `expansion` into the installation at `root` from the dump at `dump`, asking the
    /// world through `settings`, with a job nothing cancels and nobody follows.
    pub(in crate::expansions) fn installed_with(
        root: &Path,
        expansion: Expansion,
        dump: &Path,
        settings: &ExpansionSettings<'_>,
    ) -> Result<ExpansionInstalled, ExpansionFailure> {
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        install_with(root, expansion, dump, &running(), &job, settings)
    }

    /// Installs as [`installed_with`] does, with the world as the tests give it.
    pub(in crate::expansions) fn installed(
        root: &Path,
        expansion: Expansion,
        dump: &Path,
    ) -> Result<ExpansionInstalled, ExpansionFailure> {
        installed_with(root, expansion, dump, &standing_in(&NoFaults, &FOLDERS))
    }

    /// Repairs `expansion` in the installation at `root` from the dump at `dump`, asking the world
    /// through `settings`, with a job nothing cancels and nobody follows.
    fn repaired_with(
        root: &Path,
        expansion: Expansion,
        dump: &Path,
        settings: &ExpansionSettings<'_>,
    ) -> Result<ExpansionInstalled, ExpansionFailure> {
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        repair_with(root, expansion, dump, &running(), &job, settings)
    }

    /// Repairs as [`repaired_with`] does, with the world as the tests give it.
    fn repaired(
        root: &Path,
        expansion: Expansion,
        dump: &Path,
    ) -> Result<ExpansionInstalled, ExpansionFailure> {
        repaired_with(root, expansion, dump, &standing_in(&NoFaults, &FOLDERS))
    }

    /// An expansion's journal that holds a stamp this launcher may change and nothing else, which
    /// no change writes, so that it cannot be read as one.
    pub(in crate::expansions) const UNREADABLE_JOURNAL: &[u8] =
        br#"{"schema": 1, "minLauncher": "1.0.0-beta"}"#;

    /// Recovers the installation at `root` as the next start does, with the world as the tests
    /// give it.
    pub(in crate::expansions) fn recovered_at(root: &Path) -> Recovered {
        let cancel = Cancel::default();
        let settings = standing_in(&NoFaults, &FOLDERS);
        recover_with(
            root,
            &running(),
            &mut Unrecorded,
            &quiet(&cancel),
            &settings.recovery,
        )
        .unwrap()
    }

    /// A job that puts a tree in place, as the tests run it: an install or a repair.
    type PutInPlace = fn(
        &Path,
        Expansion,
        &Path,
        &ExpansionSettings<'_>,
    ) -> Result<ExpansionInstalled, ExpansionFailure>;

    /// The failure `result` gave, which must leave nothing changed and be of the rule `rule`.
    #[track_caller]
    pub(in crate::expansions) fn refused<T: std::fmt::Debug>(
        result: Result<T, ExpansionFailure>,
        rule: &str,
    ) -> ExpansionError {
        match result {
            Err(failure) => {
                assert_eq!(failure.error.rule(), rule, "{failure:?}");
                assert_eq!(failure.changes, Changes::None, "{failure:?}");
                failure.error
            }
            Ok(done) => panic!("{done:?}"),
        }
    }

    /// Makes the folder `name` in `dir` and gives its path.
    pub(in crate::expansions) fn folder_in(dir: &Path, name: &str) -> PathBuf {
        let folder = dir.join(name);
        fs::create_dir(&folder).unwrap();
        folder
    }

    /// Writes the expansion's fixture ROM in the tests' folder of dumps beside the installation
    /// at `root`, and gives its path.
    pub(in crate::expansions) fn n64_dump(root: &Path) -> PathBuf {
        let dumps = root.parent().unwrap().join(DUMPS);
        fs::create_dir_all(&dumps).unwrap();
        write_n64_dump(&dumps)
    }

    /// Writes the catalog disc set in a folder `disc` of the tests' folder of dumps beside the
    /// installation at `root`, and gives its sheet's path.
    fn catalog_disc(root: &Path) -> PathBuf {
        let folder = root.parent().unwrap().join(DUMPS).join("disc");
        fs::create_dir_all(&folder).unwrap();
        DiscSet::catalog(Edc::Computed).write(&folder).unwrap()
    }

    /// A job nothing cancels and nobody follows.
    pub(in crate::expansions) fn quiet(cancel: &Cancel) -> Job<'_> {
        Job {
            cancel,
            progress: &NoProgress,
        }
    }

    /// The tree's name as a staging's root.
    fn tree_root() -> RelPath {
        RelPath::parse(EXTRACTED, &PAYLOAD_NAMES).unwrap()
    }

    /// The tree the extractor's rules write of the N64 ROM at `dump`, in a staging of `dir`, by
    /// its entries, and the digest of its manifest.
    fn n64_script_tree(
        dump: &Path,
        dir: &Path,
    ) -> (BTreeMap<String, Option<String>>, Sha256Digest) {
        let cancel = Cancel::default();
        let job = quiet(&cancel);
        let rom = N64Rom::open(dump, &job).unwrap();
        let checked = check_n64(&rom, &Strictness::Script, &job).unwrap();
        let staging = Staging::create_in(dir, "script-").unwrap();
        let written = extract_n64(&checked, &staging, &tree_root(), &job).unwrap();
        let tree = tree_entries(&tree_root().path_under(staging.path()));
        (tree, written.manifest_sha256)
    }

    /// The tree the extractor's rules write of the disc whose sheet is at `sheet`, in a staging
    /// of `dir`, by its entries; and the trust that holds the disc to fingerprints made from it,
    /// each disc file's row of its disc manifest and the digest of the tree's own IP.BIN, with the
    /// identity and the ROM's digest of the tests' own.
    fn disc_script_tree(sheet: &Path, dir: &Path) -> (BTreeMap<String, Option<String>>, Trust) {
        let cancel = Cancel::default();
        let job = quiet(&cancel);
        let mut checked = check_dreamcast(sheet, &Strictness::Script, &job).unwrap();
        let staging = Staging::create_in(dir, "script-").unwrap();
        let written = extract_dreamcast(&mut checked, &staging, &tree_root(), &job).unwrap();
        let top = tree_root().path_under(staging.path());
        let ip_bin = Sha256Digest::of(&fs::read(top.join(IP_BIN)).unwrap());
        let rows = written.disc.files.iter().map(|row| {
            let path = format!("{DISC_FOLDER}/{}", row.path.as_str());
            (path, row.sha256)
        });
        let files = rows.chain([(IP_BIN.to_owned(), ip_bin)]);
        let trust = Trust {
            fingerprints: Some(Fingerprints::from_files(files).unwrap()),
            ..test_trust()
        };
        (tree_entries(&top), trust)
    }

    /// The tree of `expansion` that is on in the installation at `root`.
    pub(in crate::expansions) fn tree_at(root: &Path, expansion: Expansion) -> PathBuf {
        root.join(expansion.as_str()).join(EXTRACTED)
    }

    /// The names in the state folder of the installation at `root` that a change to an expansion
    /// makes and its cleanup removes: its stagings, its retired folders and its journals, with
    /// their pending files. In byte order.
    pub(in crate::expansions) fn leftovers(root: &Path) -> Vec<String> {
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

    /// What the journal of `expansion` in the installation at `root` holds, when one stands.
    pub(in crate::expansions) fn journal_at(root: &Path, expansion: Expansion) -> Option<Value> {
        let path = root
            .join(STATE_DIR)
            .join(JOURNAL_DIR)
            .join(journal_name(expansion));
        let bytes = fs::read(path).ok()?;
        Some(serde_json::from_slice(&bytes).unwrap())
    }

    /// What a change that makes nothing leaves as it was in an installation: every entry outside
    /// its state folder, each with its time of change, and each entry of its state folder with
    /// its bytes, but the lock and an empty journal folder.
    #[derive(Debug, PartialEq, Eq)]
    pub(in crate::expansions) struct AsItWas {
        outside: BTreeMap<PathBuf, EntryState>,
        pub(in crate::expansions) state: BTreeMap<String, Option<String>>,
    }

    /// What the installation at `root` holds, as [`AsItWas`] keeps it.
    pub(in crate::expansions) fn as_it_is(root: &Path) -> AsItWas {
        let outside = snapshot(root)
            .unwrap()
            .into_iter()
            .filter(|(path, _)| !path.as_os_str().is_empty() && !path.starts_with(STATE_DIR))
            .collect();
        let mut state = tree_entries(&root.join(STATE_DIR));
        state.remove(LOCK_FILE);
        let journal_in_use = state
            .keys()
            .any(|path| path.starts_with(&format!("{JOURNAL_DIR}/")));
        if !journal_in_use {
            state.remove(JOURNAL_DIR);
        }
        AsItWas { outside, state }
    }

    /// The expected receipt of the N64 dump at `dump`, whose tree's manifest has the digest
    /// `manifest`, as an install by the tests writes it.
    fn n64_receipt(dump: &Path, manifest: Sha256Digest) -> ExpansionReceipt {
        let source = identify(dump).unwrap().source;
        let source = ExpansionSource::cartridge(&source, dump).unwrap();
        ExpansionReceipt::installed(
            Expansion::N64,
            source,
            VerifiedBy::Cartridge,
            &[(N64_MANIFEST, manifest)],
            &running(),
            written_at(),
            EXPANSION_LAYOUT,
        )
    }

    /// The bytes of `receipt` as its file holds it.
    pub(in crate::expansions) fn receipt_bytes(receipt: &ExpansionReceipt) -> Vec<u8> {
        state_json(
            receipt,
            MAX_EXPANSION_RECEIPT_LEN,
            Path::new(EXPANSION_RECEIPT),
        )
        .unwrap()
    }

    /// The names of the maps the game started by the launcher in the installation at `root` would
    /// list for `expansion`, and the place of the copy they lie in.
    fn found_maps(root: &Path, expansion: Expansion) -> (Vec<String>, Option<CopyPlace>) {
        let catalog = legends_maps(expansion, &LaunchRoots::of_installation(root));
        let names = catalog
            .iter()
            .flat_map(|catalog| catalog.maps.iter().map(|map| map.name.clone()))
            .collect();
        let place = crate::catalog::shadow_report(root, expansion).map(|used| used.place);
        (names, place)
    }

    /// A progress that keeps the phases and holds it is told, and runs `on_hold` as a hold
    /// begins.
    pub(in crate::expansions) struct Heard<'a> {
        told: Mutex<Vec<Told>>,
        on_hold: &'a (dyn Fn(Hold) + Sync),
    }

    /// What a job told its progress of its phases and holds.
    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    pub(in crate::expansions) enum Told {
        Phase(&'static str),
        Held(Hold),
        Resumed,
    }

    impl<'a> Heard<'a> {
        pub(in crate::expansions) fn new(on_hold: &'a (dyn Fn(Hold) + Sync)) -> Heard<'a> {
            Heard {
                told: Mutex::default(),
                on_hold,
            }
        }

        /// The phases told, in order.
        pub(in crate::expansions) fn phases(&self) -> Vec<&'static str> {
            let told = self.told.lock().unwrap();
            told.iter()
                .filter_map(|told| match told {
                    Told::Phase(phase) => Some(*phase),
                    _ => None,
                })
                .collect()
        }

        /// The holds and their ends told, in order.
        pub(in crate::expansions) fn holds(&self) -> Vec<Told> {
            let told = self.told.lock().unwrap();
            told.iter()
                .copied()
                .filter(|told| !matches!(told, Told::Phase(_)))
                .collect()
        }
    }

    impl Progress for Heard<'_> {
        fn phase(&self, phase: PhaseId) {
            self.told.lock().unwrap().push(Told::Phase(phase.0));
        }

        fn advance(&self, _: u64, _: u64, _: Option<&RelPath>) {}

        fn hold(&self, hold: Hold) {
            self.told.lock().unwrap().push(Told::Held(hold));
            (self.on_hold)(hold);
        }

        fn resumed(&self) {
            self.told.lock().unwrap().push(Told::Resumed);
        }
    }

    #[test]
    fn an_n64_install_lands_where_the_game_finds_it() {
        let (dir, root) = installation();
        let dump = n64_dump(&root);
        let (tree, manifest) = n64_script_tree(&dump, dir.path());
        let done = installed(&root, Expansion::N64, &dump).unwrap();
        assert_eq!(done.expansion, Expansion::N64);
        assert_eq!(done.change, PlannedChange::Add);
        assert_eq!(done.tree, TreeName::On);
        assert_eq!(done.notices, []);
        // The tree is the one the extractor's rules write, file by file.
        assert_eq!(tree_entries(&tree_at(&root, Expansion::N64)), tree);
        // Its receipt beside it, remembering the dump by its path.
        let receipt = n64_receipt(&dump, manifest);
        assert_eq!(done.receipt, receipt);
        assert_eq!(
            fs::read(receipt_at(&root, Expansion::N64)).unwrap(),
            receipt_bytes(&receipt)
        );
        // The game finds its maps in the launcher's own tree.
        let status = status(&root, Expansion::N64, &running());
        assert_eq!(status.state, ExpansionState::On, "{status:?}");
        assert_eq!(
            found_maps(&root, Expansion::N64),
            (N64_MAPS.map(str::to_owned).to_vec(), Some(CopyPlace::Own))
        );
        // Nothing of the change is left beside it.
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_dreamcast_install_lands_where_the_game_finds_it() {
        let (dir, root) = installation();
        let sheet = catalog_disc(&root);
        let (tree, trust) = disc_script_tree(&sheet, dir.path());
        let settings = ExpansionSettings {
            trust,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let done = installed_with(&root, Expansion::Dreamcast, &sheet, &settings).unwrap();
        assert_eq!(done.change, PlannedChange::Add);
        assert_eq!(done.tree, TreeName::On);
        assert_eq!(tree_entries(&tree_at(&root, Expansion::Dreamcast)), tree);
        // Held to the fingerprints, the receipt says so, and pins both manifests as written.
        assert_eq!(done.receipt.verified, VerifiedBy::Fingerprints.as_str());
        let top = tree_at(&root, Expansion::Dreamcast);
        for name in [DISC_MANIFEST, NATIVE_MANIFEST] {
            let digest = Sha256Digest::of(&fs::read(top.join(name)).unwrap());
            assert_eq!(done.receipt.manifests[name], digest.hex(), "{name}");
        }
        match &done.receipt.source {
            Some(ExpansionSource::Disc(disc)) => {
                assert_eq!(
                    (
                        disc.product.as_str(),
                        disc.version.as_str(),
                        disc.area.as_str()
                    ),
                    ("T9710N", "V1.003", "U")
                );
                assert_eq!(disc.path.as_deref(), sheet.to_str());
            }
            other => panic!("{other:?}"),
        }
        assert_eq!(
            fs::read(receipt_at(&root, Expansion::Dreamcast)).unwrap(),
            receipt_bytes(&done.receipt)
        );
        let status = status(&root, Expansion::Dreamcast, &running());
        assert_eq!(status.state, ExpansionState::On, "{status:?}");
        assert_eq!(
            found_maps(&root, Expansion::Dreamcast),
            (
                DREAMCAST_MAPS.map(str::to_owned).to_vec(),
                Some(CopyPlace::Own)
            )
        );
        assert_eq!(leftovers(&root), Vec::<String>::new());
        // Held to the identity of a player's disc alone, the receipt says that.
        let (_dir, root) = installation();
        let identity = ExpansionSettings {
            trust: Trust {
                fingerprints: None,
                disc: US_DISC,
                ..test_trust()
            },
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let done = installed_with(&root, Expansion::Dreamcast, &sheet, &identity).unwrap();
        assert_eq!(done.receipt.verified, VerifiedBy::Identity.as_str());
        assert_eq!(tree_entries(&tree_at(&root, Expansion::Dreamcast)), tree);
    }

    /// The full disc set the tests hold to their trust, with audio tracks added after its own so
    /// that its cue sheet lists `tracks` tracks, each added in a file of its own of one sector of
    /// silence: a sheet the extractor reads whatever its count, though no pressed disc's passes
    /// 99.
    fn disc_of_tracks(tracks: usize) -> DiscSet {
        let mut set = DiscSet::full(Edc::Computed);
        let sheet = set.sheet.clone();
        let mut text = String::from_utf8(set.file(&sheet).contents()).unwrap();
        // The full set lists tracks 03 to 05; those added are numbered on from 06.
        for number in 6..=tracks + 2 {
            text.push_str(&format!(
                "FILE \"track{number}.bin\" BINARY\r\n  TRACK {number:02} AUDIO\r\n    INDEX 01 \
                 00:00:00\r\n"
            ));
        }
        *set.file_mut(&sheet) = SparseFile::holding(text.into_bytes());
        set.with_audio_files()
    }

    #[test]
    fn a_sheet_of_more_tracks_than_a_disc_holds_is_refused_as_its_plan_refuses_it() {
        // A disc's receipt records every track its sheet lists, up to as many as a disc holds: an
        // install from a sheet that lists more would publish a receipt the launcher cannot read.
        let cancel = Cancel::default();
        let settings = standing_in(&NoFaults, &FOLDERS);
        for tracks in [MAX_SOURCE_TRACKS, MAX_SOURCE_TRACKS + 1] {
            let (dir, root) = installation();
            let sheet = disc_of_tracks(tracks)
                .write(&folder_in(dir.path(), "disc"))
                .unwrap();
            let before = as_it_is(&root);
            let job = quiet(&cancel);
            let plan = plan_asked_with(
                &root,
                Expansion::Dreamcast,
                &sheet,
                Asked::Install,
                &running(),
                &job,
                &settings,
            );
            let done = installed_with(&root, Expansion::Dreamcast, &sheet, &settings);
            if tracks > MAX_SOURCE_TRACKS {
                let planned = plan.unwrap_err();
                let error = refused(done, "tooManyTracks");
                for refusal in [planned, error] {
                    assert!(
                        matches!(refusal, ExpansionError::TooManyTracks { tracks: listed }
                            if listed == tracks),
                        "{refusal:?}"
                    );
                }
                assert_eq!(as_it_is(&root), before);
                assert_eq!(leftovers(&root), Vec::<String>::new());
            } else {
                assert!(plan.is_ok(), "{plan:?}");
                let done = done.unwrap();
                match &done.receipt.source {
                    Some(ExpansionSource::Disc(disc)) => assert_eq!(disc.tracks.len(), tracks),
                    other => panic!("{other:?}"),
                }
                // The receipt written reads back as one of the launcher's own.
                let read = ExpansionReceipt::read(
                    &receipt_at(&root, Expansion::Dreamcast),
                    Expansion::Dreamcast,
                    &running(),
                    EXPANSION_LAYOUT,
                );
                assert_eq!(read, Ok(ReceiptRead::Writable(Box::new(done.receipt))));
            }
        }
    }

    #[test]
    fn an_install_writes_nothing_outside_its_names() {
        for (expansion, other) in [
            (Expansion::N64, Expansion::Dreamcast),
            (Expansion::Dreamcast, Expansion::N64),
        ] {
            let (dir, root) = installation();
            let (dump, trust) = match expansion {
                Expansion::N64 => (n64_dump(&root), test_trust()),
                Expansion::Dreamcast => {
                    let sheet = catalog_disc(&root);
                    let (_, trust) = disc_script_tree(&sheet, dir.path());
                    (sheet, trust)
                }
            };
            // The other expansion stands, with a player's file beside it.
            lay_out(&root, other, TreeName::On);
            fs::write(root.join(other.as_str()).join("notes.txt"), b"the player's").unwrap();
            backdate(&root).unwrap();
            let outside = |root: &Path| -> BTreeMap<PathBuf, EntryState> {
                snapshot(root)
                    .unwrap()
                    .into_iter()
                    .filter(|(path, _)| {
                        !path.as_os_str().is_empty()
                            && !path.starts_with(STATE_DIR)
                            && !path.starts_with(expansion.as_str())
                    })
                    .collect()
            };
            let before = outside(&root);
            let state_before = as_it_is(&root).state;
            let settings = ExpansionSettings {
                trust,
                ..standing_in(&NoFaults, &FOLDERS)
            };
            installed_with(&root, expansion, &dump, &settings).unwrap();
            // The game's files, the disc's, the player's folders, the runtime and the other
            // expansion stand as they were; so does the launcher's state, but for the lock.
            assert_eq!(outside(&root), before, "{expansion:?}");
            assert_eq!(as_it_is(&root).state, state_before, "{expansion:?}");
            let mut names: Vec<String> = fs::read_dir(root.join(expansion.as_str()))
                .unwrap()
                .map(|entry| entry.unwrap().file_name().into_string().unwrap())
                .collect();
            names.sort();
            assert_eq!(names, [EXPANSION_RECEIPT, EXTRACTED], "{expansion:?}");
        }
    }

    #[test]
    fn the_install_holds_while_another_job_has_the_lock() {
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        let before = as_it_is(&root);
        // Another job's lock, which it lets go once the install is told it waits; and then the
        // same, but the install cancelled as it is told so.
        for cancelled in [true, false] {
            let held = Mutex::new(Some(InstallFolder::at(&root).unwrap().lock().unwrap()));
            let cancel = Cancel::default();
            let let_go = |_: Hold| {
                if cancelled {
                    cancel.cancel();
                } else {
                    held.lock().unwrap().take();
                }
            };
            let heard = Heard::new(&let_go);
            let job = Job {
                cancel: &cancel,
                progress: &heard,
            };
            let settings = standing_in(&NoFaults, &FOLDERS);
            let result = install_with(&root, Expansion::N64, &dump, &running(), &job, &settings);
            if cancelled {
                let error = refused(result, "cancelled");
                assert!(matches!(error, ExpansionError::Cancelled), "{error:?}");
                assert_eq!(heard.holds(), [Told::Held(Hold::LockBusy)]);
                held.lock().unwrap().take();
                assert_eq!(as_it_is(&root), before);
            } else {
                assert!(result.is_ok(), "{result:?}");
                assert_eq!(heard.holds(), [Told::Held(Hold::LockBusy), Told::Resumed]);
            }
        }
        assert_eq!(
            status(&root, Expansion::N64, &running()).state,
            ExpansionState::On
        );
    }

    #[test]
    fn an_install_keeps_a_folder_it_did_not_make() {
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        let folder = folder_in(&root, "n64");
        fs::write(folder.join("notes.txt"), b"the player's").unwrap();
        let made = Mutex::new(None);
        let look = || {
            let journal = journal_at(&root, Expansion::N64).unwrap();
            *made.lock().unwrap() = Some(journal["madeFolder"].clone());
            Ok(())
        };
        let swapping = OnPass::new(FaultPoint::ExpansionCommit, 1, &look);
        installed_with(
            &root,
            Expansion::N64,
            &dump,
            &standing_in(&swapping, &FOLDERS),
        )
        .unwrap();
        assert_eq!(*made.lock().unwrap(), Some(json!(false)));
        assert_eq!(fs::read(folder.join("notes.txt")).unwrap(), b"the player's");
        assert!(tree_at(&root, Expansion::N64).is_dir());
        // A folder it makes is recorded as made.
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        *made.lock().unwrap() = None;
        let look = || {
            let journal = journal_at(&root, Expansion::N64).unwrap();
            *made.lock().unwrap() = Some(journal["madeFolder"].clone());
            Ok(())
        };
        let swapping = OnPass::new(FaultPoint::ExpansionCommit, 1, &look);
        installed_with(
            &root,
            Expansion::N64,
            &dump,
            &standing_in(&swapping, &FOLDERS),
        )
        .unwrap();
        assert_eq!(*made.lock().unwrap(), Some(json!(true)));
    }

    /// A progress that asks the job to stop as it is told the phase `phase`, or, when
    /// `on_advance`, at the first progress told within it.
    struct CancelIn<'a> {
        cancel: &'a Cancel,
        phase: &'static str,
        on_advance: bool,
        current: Mutex<Option<&'static str>>,
    }

    impl Progress for CancelIn<'_> {
        fn phase(&self, phase: PhaseId) {
            *self.current.lock().unwrap() = Some(phase.0);
            if !self.on_advance && phase.0 == self.phase {
                self.cancel.cancel();
            }
        }

        fn advance(&self, _: u64, _: u64, _: Option<&RelPath>) {
            if self.on_advance && *self.current.lock().unwrap() == Some(self.phase) {
                self.cancel.cancel();
            }
        }
    }

    #[test]
    fn a_cancel_before_the_journal_leaves_nothing() {
        let (dir, root) = installation();
        let rom = n64_dump(&root);
        let sheet = catalog_disc(&root);
        let (_, trust) = disc_script_tree(&sheet, dir.path());
        let before = as_it_is(&root);
        // As the dump is read, as its disc's files are read against their fingerprints, as the
        // tree is written, and as its manifest is.
        let cases = [
            (Expansion::N64, &rom, "readCartridge", false),
            (Expansion::N64, &rom, "unpack", false),
            (Expansion::N64, &rom, "unpack", true),
            (Expansion::N64, &rom, "check", false),
            (Expansion::Dreamcast, &sheet, "readDisc", false),
            (Expansion::Dreamcast, &sheet, "readDisc", true),
            (Expansion::Dreamcast, &sheet, "unpack", false),
            (Expansion::Dreamcast, &sheet, "check", false),
        ];
        let settings = ExpansionSettings {
            trust,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        for (expansion, dump, phase, on_advance) in cases {
            let cancel = Cancel::default();
            let progress = CancelIn {
                cancel: &cancel,
                phase,
                on_advance,
                current: Mutex::new(None),
            };
            let job = Job {
                cancel: &cancel,
                progress: &progress,
            };
            let result = install_with(&root, expansion, dump, &running(), &job, &settings);
            let case = format!("{expansion:?} in {phase}, on advance {on_advance}");
            assert!(cancel.is_cancelled(), "{case}");
            match result {
                Err(failure) => {
                    assert!(
                        matches!(failure.error, ExpansionError::Cancelled),
                        "{case}: {failure:?}"
                    );
                    assert_eq!(failure.changes, Changes::None, "{case}");
                }
                Ok(done) => panic!("{case}: {done:?}"),
            }
            assert_eq!(as_it_is(&root), before, "{case}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{case}");
        }
        // As the receipt is staged, the last look before the journal names anything.
        let cancel = Cancel::default();
        let stop = || {
            cancel.cancel();
            Ok(())
        };
        let staged = OnPass::new(FaultPoint::ExpansionStage, 2, &stop);
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        let settings = standing_in(&staged, &FOLDERS);
        let result = install_with(&root, Expansion::N64, &rom, &running(), &job, &settings);
        let error = refused(result, "cancelled");
        assert!(matches!(error, ExpansionError::Cancelled), "{error:?}");
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn the_game_running_holds_the_publish() {
        // An install, with its staging and its journal standing as it waits; and a repair, with
        // its retired folder too, and the old tree and receipt where they were.
        for (repair, staged_names) in [(false, 2), (true, 3)] {
            let (_dir, root) = installation();
            let dump = n64_dump(&root);
            if repair {
                lay_out(&root, Expansion::N64, TreeName::On);
            }
            let folder_before = snapshot(&root.join("n64")).ok();
            // The game runs until the player is told the change waits for it, and closes it then.
            let running_game = AtomicBool::new(true);
            let seen = Mutex::new(None);
            let close = |_: Hold| {
                let staged =
                    journal_at(&root, Expansion::N64).map(|journal| journal["phase"].clone());
                let folder = snapshot(&root.join("n64")).ok();
                *seen.lock().unwrap() = Some((staged, leftovers(&root).len(), folder));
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
            let change = if repair { repair_with } else { install_with };
            let done = change(&root, Expansion::N64, &dump, &running(), &job, &settings);
            assert!(done.is_ok(), "repair {repair}: {done:?}");
            assert_eq!(
                heard.holds(),
                [Told::Held(Hold::GameRunning), Told::Resumed],
                "repair {repair}"
            );
            // It held with everything staged under its journal, and nothing moved.
            assert_eq!(
                *seen.lock().unwrap(),
                Some((Some(json!("staged")), staged_names, folder_before)),
                "repair {repair}"
            );
            let phases = heard.phases();
            let publishing = phases.iter().position(|phase| *phase == PUBLISH.0).unwrap();
            assert_eq!(phases[publishing + 1..], [CLEANUP.0], "repair {repair}");
            assert_eq!(
                status(&root, Expansion::N64, &running()).state,
                ExpansionState::On,
                "repair {repair}"
            );
            assert_eq!(leftovers(&root), Vec::<String>::new(), "repair {repair}");
        }
    }

    #[test]
    fn each_phase_is_told_once_in_order() {
        // Identifying a dump, checking it, measuring a disc and reading its files against their
        // fingerprints all begin the phase of reading it: the job's progress hears it once.
        let (dir, root) = installation();
        let rom = n64_dump(&root);
        let sheet = catalog_disc(&root);
        let (_, trust) = disc_script_tree(&sheet, dir.path());
        let settings = ExpansionSettings {
            trust,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        for (expansion, dump, read) in [
            (Expansion::N64, &rom, "readCartridge"),
            (Expansion::Dreamcast, &sheet, "readDisc"),
        ] {
            let heard = Heard::new(&|_| {});
            let cancel = Cancel::default();
            let job = Job {
                cancel: &cancel,
                progress: &heard,
            };
            install_with(&root, expansion, dump, &running(), &job, &settings).unwrap();
            assert_eq!(
                heard.phases(),
                [
                    CHECK_INSTALLED.0,
                    read,
                    "unpack",
                    "check",
                    PUBLISH.0,
                    CLEANUP.0
                ],
                "{expansion:?}"
            );
        }
    }

    #[test]
    fn an_install_short_of_room_is_refused_before_the_staging() {
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        let needed = {
            let cancel = Cancel::default();
            let settings = standing_in(&NoFaults, &FOLDERS);
            plan_with(
                &root,
                Expansion::N64,
                &dump,
                &running(),
                &quiet(&cancel),
                &settings,
            )
            .unwrap()
            .needed_bytes
        };
        let before = as_it_is(&root);
        let short = move |_: &Path| -> io::Result<Volume> {
            Ok(Volume {
                available: needed - 1,
                noexec: false,
            })
        };
        let folders = FolderChecks {
            volume: &short,
            ..FOLDERS
        };
        let result = installed_with(
            &root,
            Expansion::N64,
            &dump,
            &standing_in(&NoFaults, &folders),
        );
        match refused(result, "space") {
            ExpansionError::Space {
                needed: asked,
                available,
            } => assert_eq!((asked, available), (needed, needed - 1)),
            other => panic!("{other:?}"),
        }
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
        // Exactly the room it needs is room enough.
        let exact = move |_: &Path| -> io::Result<Volume> {
            Ok(Volume {
                available: needed,
                noexec: false,
            })
        };
        let folders = FolderChecks {
            volume: &exact,
            ..FOLDERS
        };
        installed_with(
            &root,
            Expansion::N64,
            &dump,
            &standing_in(&NoFaults, &folders),
        )
        .unwrap();
    }

    #[test]
    fn the_shipped_trust_refuses_a_synthetic_rom() {
        let (_dir, root) = installation();
        // Given the US cartridge's game code, its bytes are not the cartridge's.
        let mut bytes = expansion_rom().bytes;
        set_game_code(&mut bytes, *b"NGXE");
        let dumps = folder_in(root.parent().unwrap(), DUMPS);
        let dump = dumps.join("named.z64");
        fs::write(&dump, bytes).unwrap();
        let before = as_it_is(&root);
        let shipped = ExpansionSettings {
            trust: Trust::shipped(),
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let result = installed_with(&root, Expansion::N64, &dump, &shipped);
        let error = refused(result, "hashMismatch");
        assert!(
            matches!(
                error,
                ExpansionError::Extract(ExtractError::Refused {
                    refusal: DumpRefusal::HashMismatch
                })
            ),
            "{error:?}"
        );
        assert_eq!(as_it_is(&root), before);
        assert!(!root.join("n64").exists());
    }

    #[test]
    fn an_existing_expansion_is_present() {
        // A receipted tree, on or off; a tree without a receipt; a receipt without a tree; each
        // refused at the first of the launcher's names that stands.
        type Layout = dyn Fn(&Path);
        let lay: [(&str, &Layout, &str); 4] = [
            (
                "on",
                &|root| {
                    lay_out(root, Expansion::N64, TreeName::On);
                },
                EXTRACTED,
            ),
            (
                "off",
                &|root| {
                    lay_out(root, Expansion::N64, TreeName::Off);
                },
                EXTRACTED_OFF,
            ),
            (
                "a foreign tree",
                &|root| {
                    lay_out(root, Expansion::N64, TreeName::On);
                    fs::remove_file(receipt_at(root, Expansion::N64)).unwrap();
                },
                EXTRACTED,
            ),
            (
                "a receipt alone",
                &|root| {
                    lay_out(root, Expansion::N64, TreeName::On);
                    fs::remove_dir_all(tree_at(root, Expansion::N64)).unwrap();
                },
                EXPANSION_RECEIPT,
            ),
        ];
        for (what, lay, standing) in lay {
            let (_dir, root) = installation();
            let dump = n64_dump(&root);
            lay(&root);
            let before = as_it_is(&root);
            let error = refused(installed(&root, Expansion::N64, &dump), "present");
            let at = root.join("n64").join(standing);
            assert!(
                matches!(&error, ExpansionError::Present { path } if *path == at),
                "{what}: {error:?}"
            );
            assert_eq!(as_it_is(&root), before, "{what}");
        }
    }

    #[test]
    fn a_failed_receipt_move_that_landed_is_the_commit() {
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        let receipt = receipt_at(&root, Expansion::N64);
        // The receipt's move is made, and then answered with a failure, as a sync after it may.
        let refuse_after = |from: &Path, to: &Path| {
            rename_noreplace(from, to)?;
            if to == receipt {
                Err(io::Error::other("refused once made"))
            } else {
                Ok(())
            }
        };
        let settings = ExpansionSettings {
            rename: &refuse_after,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let done = installed_with(&root, Expansion::N64, &dump, &settings).unwrap();
        assert_eq!(done.notices, []);
        assert_eq!(fs::read(&receipt).unwrap(), receipt_bytes(&done.receipt));
        assert_eq!(leftovers(&root), Vec::<String>::new());
        assert_eq!(
            status(&root, Expansion::N64, &running()).state,
            ExpansionState::On
        );
    }

    #[test]
    fn an_install_beside_its_own_refused_journal_is_left() {
        // The expansion's own journal cannot be read: its recovery leaves it as it stands, and so
        // does the install, which makes nothing.
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        write_journal(&root, Expansion::N64, UNREADABLE_JOURNAL);
        let before = as_it_is(&root);
        let failure = installed(&root, Expansion::N64, &dump).unwrap_err();
        match &failure.error {
            ExpansionError::Left { refusal, detail } => {
                assert_eq!(*refusal, ExpansionRefusal::JournalUnreadable);
                assert!(detail.contains(N64_JOURNAL), "{detail}");
            }
            other => panic!("{other:?}"),
        }
        assert_eq!(failure.error.rule(), "journalUnreadable");
        assert_eq!(failure.changes, Changes::None);
        assert_eq!(as_it_is(&root), before);
    }

    #[test]
    fn an_install_beside_the_other_expansions_refused_journal_goes_on() {
        // The Dreamcast expansion's journal cannot be read: that is the Dreamcast expansion's
        // alone, and the N64 install stands beside it, which stays as it was.
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        write_journal(&root, Expansion::Dreamcast, UNREADABLE_JOURNAL);
        let done = installed(&root, Expansion::N64, &dump).unwrap();
        assert_eq!(done.change, PlannedChange::Add);
        assert_eq!(
            status(&root, Expansion::N64, &running()).state,
            ExpansionState::On
        );
        let journal = root
            .join(STATE_DIR)
            .join(JOURNAL_DIR)
            .join(journal_name(Expansion::Dreamcast));
        assert_eq!(fs::read(journal).unwrap(), UNREADABLE_JOURNAL);
        assert_eq!(
            leftovers(&root),
            [format!(
                "{JOURNAL_DIR}/{}",
                journal_name(Expansion::Dreamcast)
            )]
        );
    }

    #[test]
    fn a_panic_while_staging_or_swapping_keeps_what_recovery_needs() {
        // A fault in the launcher unwinds the install at a pass from its journal on: the journal
        // stands for the next start, beside the staging until the change commits, and the
        // recovery then leaves the expansion as it was before the install or as the install
        // leaves it, as the pass decides.
        let dumps = Dumps::new();
        let after = {
            let (_dir, root) = installation();
            installed_with(
                &root,
                Expansion::N64,
                &dumps.rom,
                &standing_in(&NoFaults, &FOLDERS),
            )
            .unwrap();
            tree_entries(&root.join(Expansion::N64.as_str()))
        };
        let rolled_back = ExpansionRecovery::RolledBack { kept: Vec::new() };
        let passes = [
            ((FaultPoint::ExpansionStage, 3), &rolled_back),
            ((FaultPoint::ExpansionCommit, 1), &rolled_back),
            ((FaultPoint::ExpansionPublish, 1), &rolled_back),
            (
                (FaultPoint::ExpansionPublish, 2),
                &ExpansionRecovery::Finished,
            ),
            (
                (FaultPoint::ExpansionPublish, 3),
                &ExpansionRecovery::Finished,
            ),
            (
                (FaultPoint::ExpansionCommit, 2),
                &ExpansionRecovery::CleanedUp,
            ),
            (
                (FaultPoint::ExpansionCleanup, 1),
                &ExpansionRecovery::CleanedUp,
            ),
        ];
        for ((point, at), outcome) in passes {
            let case = format!("{point:?}:{at}");
            let (_dir, root) = installation();
            let before = bytes_as_they_are(&root);
            let panic = PanicAt::new(point, at);
            let settings = standing_in(&panic, &FOLDERS);
            let unwound = catch_unwind(AssertUnwindSafe(|| {
                installed_with(&root, Expansion::N64, &dumps.rom, &settings)
            }));
            assert!(unwound.is_err(), "{case}: {unwound:?}");
            let journal = journal_at(&root, Expansion::N64).unwrap();
            if journal["phase"] != json!("committed") {
                assert!(staging_named(&root, Expansion::N64).is_dir(), "{case}");
            }
            let recovered = recovered_at(&root);
            assert_eq!(recovered.n64, *outcome, "{case}");
            assert_eq!(recovered.dreamcast, ExpansionRecovery::Nothing, "{case}");
            if *outcome == rolled_back {
                assert_eq!(bytes_as_they_are(&root), before, "{case}");
            } else {
                assert_eq!(
                    tree_entries(&root.join(Expansion::N64.as_str())),
                    after,
                    "{case}"
                );
            }
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{case}");
        }
    }

    #[test]
    fn a_failure_past_the_receipt_leaves_the_cleanup_to_the_next_start() {
        // After the receipt's move, after the journal moved to committed, after the staging went,
        // after the journal went: the install stands, and says its cleanup was left, with the
        // journal at the phase the next start finishes it from.
        let cases = [
            (FaultPoint::ExpansionPublish, 3, Some("swapping")),
            (FaultPoint::ExpansionCommit, 2, Some("committed")),
            (FaultPoint::ExpansionCleanup, 1, Some("committed")),
            (FaultPoint::ExpansionCleanup, 2, None),
        ];
        for (point, at, phase) in cases {
            let (_dir, root) = installation();
            let dump = n64_dump(&root);
            let fail = FailAt::new(point, at);
            let done = installed_with(&root, Expansion::N64, &dump, &standing_in(&fail, &FOLDERS))
                .unwrap_or_else(|failure| panic!("{point:?}:{at}: {failure:?}"));
            assert!(
                matches!(
                    done.notices.as_slice(),
                    [ExpansionNotice::CleanupLeft { .. }]
                ),
                "{point:?}:{at}: {:?}",
                done.notices
            );
            let journal = journal_at(&root, Expansion::N64);
            assert_eq!(
                journal.as_ref().map(|journal| journal["phase"].clone()),
                phase.map(|phase| json!(phase)),
                "{point:?}:{at}"
            );
            assert_eq!(
                fs::read(receipt_at(&root, Expansion::N64)).unwrap(),
                receipt_bytes(&done.receipt),
                "{point:?}:{at}"
            );
            assert!(tree_at(&root, Expansion::N64).is_dir(), "{point:?}:{at}");
        }
    }

    /// Every entry of a folder by its kind, length and bytes.
    pub(in crate::expansions) type Bytes = BTreeMap<PathBuf, (fs::FileType, u64, Option<[u8; 32]>)>;

    /// What [`as_it_is`] keeps, but every entry outside the state folder by its kind, length and
    /// bytes alone: what a change that put names into a folder that stood and took them out again
    /// leaves as it was, the folder's time of change aside.
    pub(in crate::expansions) fn bytes_as_they_are(
        root: &Path,
    ) -> (Bytes, BTreeMap<String, Option<String>>) {
        let AsItWas { outside, state } = as_it_is(root);
        let outside = outside
            .into_iter()
            .map(|(path, entry)| (path, (entry.file_type, entry.len, entry.digest)))
            .collect();
        (outside, state)
    }

    /// The staging the journal of `expansion` in the installation at `root` names.
    fn staging_named(root: &Path, expansion: Expansion) -> PathBuf {
        let journal = journal_at(root, expansion).unwrap();
        root.join(STATE_DIR)
            .join(journal["staging"].as_str().unwrap())
    }

    /// The dumps the rollback tests install from, written once in a folder of the test's own: the
    /// expansion's fixture ROM, the catalog disc set, and the trust that holds the disc to its
    /// own fingerprints.
    pub(in crate::expansions) struct Dumps {
        _dir: tempfile::TempDir,
        rom: PathBuf,
        sheet: PathBuf,
        disc_trust: Trust,
    }

    impl Dumps {
        pub(in crate::expansions) fn new() -> Dumps {
            let dir = tempfile::tempdir().unwrap();
            let rom = write_n64_dump(dir.path());
            let disc = folder_in(dir.path(), "disc");
            let sheet = DiscSet::catalog(Edc::Computed).write(&disc).unwrap();
            let (_, disc_trust) = disc_script_tree(&sheet, dir.path());
            Dumps {
                _dir: dir,
                rom,
                sheet,
                disc_trust,
            }
        }

        /// The dump of `expansion`, and the trust it is held to.
        pub(in crate::expansions) fn of(&self, expansion: Expansion) -> (&Path, Trust) {
            match expansion {
                Expansion::N64 => (&self.rom, test_trust()),
                Expansion::Dreamcast => (&self.sheet, self.disc_trust.clone()),
            }
        }
    }

    /// What stands of an expansion in an installation before a job a failure test runs, and the
    /// job.
    struct Before<'a> {
        /// What stands, as a case names it.
        what: &'a str,
        /// Lays out what stands of the expansion it is given in the installation at the root it
        /// is given.
        lay: &'a dyn Fn(&Path, Expansion),
        /// The job.
        job: PutInPlace,
    }

    /// Runs the job of `before_it` for `expansion` from `dumps` in a new installation where it laid
    /// out what stands, the `at`-th pass of `point` failing; and holds the job to have failed
    /// there leaving `changes`, its journal at `phase` as its rollback first passed, if one ran,
    /// and the installation as it was, byte for byte.
    fn fails_at(
        dumps: &Dumps,
        expansion: Expansion,
        before_it: &Before<'_>,
        (point, at): (FaultPoint, u32),
        changes: Changes,
        phase: Option<&str>,
    ) {
        let (_dir, root) = installation();
        (before_it.lay)(&root, expansion);
        let before = bytes_as_they_are(&root);
        let seen = Mutex::new(None);
        let look = || {
            *seen.lock().unwrap() =
                journal_at(&root, expansion).map(|journal| journal["phase"].clone());
            Ok(())
        };
        let fail = FailAt::new(point, at);
        let first = OnPass::new(FaultPoint::ExpansionRollback, 1, &look);
        let faults = Faults(&[&fail, &first]);
        let (dump, trust) = dumps.of(expansion);
        let settings = ExpansionSettings {
            trust,
            ..standing_in(&faults, &FOLDERS)
        };
        let case = format!("{expansion:?} at {point:?}:{at} over {}", before_it.what);
        match (before_it.job)(&root, expansion, dump, &settings) {
            Err(failure) => {
                assert_eq!(failure.error.rule(), "io", "{case}: {failure:?}");
                assert_eq!(failure.changes, changes, "{case}");
            }
            Ok(done) => panic!("{case}: {done:?}"),
        }
        assert_eq!(
            *seen.lock().unwrap(),
            phase.map(|phase| json!(phase)),
            "{case}"
        );
        assert_eq!(bytes_as_they_are(&root), before, "{case}");
        assert_eq!(leftovers(&root), Vec::<String>::new(), "{case}");
    }

    #[test]
    fn a_failure_at_each_step_rolls_back() {
        let dumps = Dumps::new();
        // Every pass before the receipt stands. Those before the journal leave nothing made; from
        // the journal on, what was made is taken back, the journal moved to rolling back before
        // anything moves back once it records the swap.
        let staged = [
            ((FaultPoint::ExpansionStage, 1), Changes::None, None),
            ((FaultPoint::ExpansionStage, 2), Changes::None, None),
            (
                (FaultPoint::ExpansionStage, 3),
                Changes::RolledBack,
                Some("staged"),
            ),
            (
                (FaultPoint::ExpansionCommit, 1),
                Changes::RolledBack,
                Some("rollingBack"),
            ),
        ];
        // The expansion's folder made, then the tree moved into it.
        let made = [
            (
                (FaultPoint::ExpansionPublish, 1),
                Changes::RolledBack,
                Some("rollingBack"),
            ),
            (
                (FaultPoint::ExpansionPublish, 2),
                Changes::RolledBack,
                Some("rollingBack"),
            ),
        ];
        // The tree moved into the folder that stood.
        let into = [(
            (FaultPoint::ExpansionPublish, 1),
            Changes::RolledBack,
            Some("rollingBack"),
        )];
        let nothing = Before {
            what: "nothing",
            lay: &|_, _| {},
            job: installed_with,
        };
        let a_folder = Before {
            what: "the expansion's folder, with a player's file",
            lay: &|root, expansion| {
                let folder = folder_in(root, expansion.as_str());
                fs::write(folder.join("notes.txt"), b"the player's").unwrap();
            },
            job: installed_with,
        };
        for expansion in Expansion::ALL {
            for (pass, changes, phase) in staged.into_iter().chain(made) {
                fails_at(&dumps, expansion, &nothing, pass, changes, phase);
            }
        }
        for (pass, changes, phase) in staged.into_iter().chain(into) {
            fails_at(&dumps, Expansion::N64, &a_folder, pass, changes, phase);
        }
        // A repair moves each name it puts aside, and then the tree, before its receipt: the
        // tree that is on and its receipt, the tree that is off and its receipt, the receipt
        // alone, or a tree without one, which it replaces.
        let moved = |moves: u32| {
            (1..=moves).map(|at| {
                (
                    (FaultPoint::ExpansionPublish, at),
                    Changes::RolledBack,
                    Some("rollingBack"),
                )
            })
        };
        let on = Before {
            what: "a receipted tree that is on",
            lay: &|root, expansion| {
                lay_out(root, expansion, TreeName::On);
            },
            job: repaired_with,
        };
        let off = Before {
            what: "a receipted tree that is off",
            lay: &|root, expansion| {
                lay_out(root, expansion, TreeName::Off);
            },
            job: repaired_with,
        };
        let receipt_alone = Before {
            what: "a receipt alone",
            lay: &|root, expansion| {
                lay_out(root, expansion, TreeName::On);
                fs::remove_dir_all(tree_at(root, expansion)).unwrap();
            },
            job: repaired_with,
        };
        let foreign = Before {
            what: "a tree without a receipt",
            lay: &|root, expansion| {
                lay_out(root, expansion, TreeName::On);
                fs::remove_file(receipt_at(root, expansion)).unwrap();
            },
            job: repaired_with,
        };
        for expansion in Expansion::ALL {
            for (pass, changes, phase) in staged.into_iter().chain(moved(3)) {
                fails_at(&dumps, expansion, &on, pass, changes, phase);
            }
        }
        for (before_it, moves) in [(&off, 3), (&receipt_alone, 2), (&foreign, 2)] {
            for (pass, changes, phase) in staged.into_iter().chain(moved(moves)) {
                fails_at(&dumps, Expansion::N64, before_it, pass, changes, phase);
            }
        }
        // The receipt's move refused before it was made: the commit point is not reached, by an
        // install, which leaves even every time of change as it was, nor by a repair, whose
        // names put aside go back.
        for (before_it, exact) in [(&nothing, true), (&on, false)] {
            let (_dir, root) = installation();
            (before_it.lay)(&root, Expansion::N64);
            let exactly = as_it_is(&root);
            let before = bytes_as_they_are(&root);
            let receipt = receipt_at(&root, Expansion::N64);
            // The first move to the receipt's place is the new receipt's; a rollback's that puts
            // the old one back is let through.
            let refused_once = std::cell::Cell::new(false);
            let refuse_receipt = |from: &Path, to: &Path| {
                if to == receipt && !refused_once.replace(true) {
                    Err(io::Error::other("refused"))
                } else {
                    rename_noreplace(from, to)
                }
            };
            let settings = ExpansionSettings {
                rename: &refuse_receipt,
                ..standing_in(&NoFaults, &FOLDERS)
            };
            let failure =
                (before_it.job)(&root, Expansion::N64, &dumps.rom, &settings).unwrap_err();
            assert!(refused_once.get(), "{}", before_it.what);
            assert_eq!(
                failure.error.rule(),
                "io",
                "{}: {failure:?}",
                before_it.what
            );
            assert_eq!(failure.changes, Changes::RolledBack, "{}", before_it.what);
            assert_eq!(bytes_as_they_are(&root), before, "{}", before_it.what);
            if exact {
                assert_eq!(as_it_is(&root), exactly);
            }
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{}", before_it.what);
        }
    }

    #[test]
    fn a_cancel_held_at_the_game_rolls_back() {
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        let before = as_it_is(&root);
        // The game runs, and the player cancels as they are told the install waits for it.
        let cancel = Cancel::default();
        let stop = |_: Hold| cancel.cancel();
        let heard = Heard::new(&stop);
        let running_game = |_: &Path| -> Result<(), GameUseError> { Err(GameUseError::Running) };
        let settings = ExpansionSettings {
            game_closed: &running_game,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let job = Job {
            cancel: &cancel,
            progress: &heard,
        };
        let failure =
            install_with(&root, Expansion::N64, &dump, &running(), &job, &settings).unwrap_err();
        assert!(
            matches!(failure.error, ExpansionError::Cancelled),
            "{failure:?}"
        );
        assert_eq!(failure.changes, Changes::RolledBack);
        assert_eq!(heard.holds(), [Told::Held(Hold::GameRunning)]);
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_move_across_mounts_rolls_back_as_another_volume() {
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        let before = as_it_is(&root);
        // The tree's move is refused as one across mounts of the same device would be.
        let tree = tree_at(&root, Expansion::N64);
        let across = |from: &Path, to: &Path| {
            if to == tree {
                Err(io::Error::from(io::ErrorKind::CrossesDevices))
            } else {
                rename_noreplace(from, to)
            }
        };
        let settings = ExpansionSettings {
            rename: &across,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let failure = installed_with(&root, Expansion::N64, &dump, &settings).unwrap_err();
        match &failure.error {
            ExpansionError::OtherVolume { path } => assert_eq!(*path, root.join("n64")),
            other => panic!("{other:?}"),
        }
        assert_eq!(failure.changes, Changes::RolledBack);
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[cfg(windows)]
    #[test]
    fn a_move_another_program_refuses_rolls_back_in_use() {
        /// What Windows answers a rename of a folder while another program holds a file in it
        /// without sharing its deletion: a sharing violation.
        const SHARING_VIOLATION: i32 = 32;

        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        let before = as_it_is(&root);
        let tree = tree_at(&root, Expansion::N64);
        let held = |from: &Path, to: &Path| {
            if to == tree {
                Err(io::Error::from_raw_os_error(SHARING_VIOLATION))
            } else {
                rename_noreplace(from, to)
            }
        };
        let settings = ExpansionSettings {
            rename: &held,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let failure = installed_with(&root, Expansion::N64, &dump, &settings).unwrap_err();
        assert_eq!(failure.error.rule(), "inUse", "{failure:?}");
        assert_eq!(failure.changes, Changes::RolledBack);
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_rollback_that_stops_keeps_its_journal_rolling_back() {
        // The install fails once its tree is in the folder it made; its rollback stops once the
        // tree went back, and once the folder went.
        for (at, folder_stays) in [(1, true), (2, false)] {
            let (_dir, root) = installation();
            let dump = n64_dump(&root);
            let fail = FailAt::new(FaultPoint::ExpansionPublish, 2);
            let stop = FailAt::new(FaultPoint::ExpansionRollback, at);
            let faults = Faults(&[&fail, &stop]);
            let failure = installed_with(
                &root,
                Expansion::N64,
                &dump,
                &standing_in(&faults, &FOLDERS),
            )
            .unwrap_err();
            assert_eq!(failure.error.rule(), "io", "{at}: {failure:?}");
            assert_eq!(failure.changes, Changes::Kept, "{at}");
            // The journal records the rollback for the next start to go on with, and names the
            // staging, which holds the tree and the receipt again.
            let journal = journal_at(&root, Expansion::N64).unwrap();
            assert_eq!(journal["phase"], json!("rollingBack"), "{at}");
            let staging = staging_named(&root, Expansion::N64);
            assert!(staging.join(EXTRACTED).is_dir(), "{at}");
            assert!(staging.join(EXPANSION_RECEIPT).is_file(), "{at}");
            assert!(!tree_at(&root, Expansion::N64).exists(), "{at}");
            assert_eq!(root.join("n64").exists(), folder_stays, "{at}");
        }
    }

    #[test]
    fn a_rollback_keeps_a_folder_it_made_once_something_was_put_in_it() {
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        // Once the tree is in the folder the install made, a file of the player's is put beside
        // it, and the install fails.
        let notes = root.join("n64").join("notes.txt");
        let put = || {
            fs::write(&notes, b"the player's")?;
            Err(io::Error::other("the test fails the install"))
        };
        let faults = OnPass::new(FaultPoint::ExpansionPublish, 2, &put);
        let failure = installed_with(
            &root,
            Expansion::N64,
            &dump,
            &standing_in(&faults, &FOLDERS),
        )
        .unwrap_err();
        assert_eq!(failure.error.rule(), "io", "{failure:?}");
        assert_eq!(failure.changes, Changes::Kept);
        // The tree went, and so did everything of the install's in the state folder; the folder
        // and the player's file stay.
        let names: Vec<String> = fs::read_dir(root.join("n64"))
            .unwrap()
            .map(|entry| entry.unwrap().file_name().into_string().unwrap())
            .collect();
        assert_eq!(names, ["notes.txt"]);
        assert_eq!(fs::read(&notes).unwrap(), b"the player's");
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_rollback_that_finds_a_name_in_both_places_keeps_its_journal() {
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        // Once the tree is in place, a folder of its name stands in the staging again.
        let put = || {
            fs::create_dir(staging_named(&root, Expansion::N64).join(EXTRACTED))?;
            Err(io::Error::other("the test fails the install"))
        };
        let faults = OnPass::new(FaultPoint::ExpansionPublish, 2, &put);
        let failure = installed_with(
            &root,
            Expansion::N64,
            &dump,
            &standing_in(&faults, &FOLDERS),
        )
        .unwrap_err();
        assert_eq!(failure.error.rule(), "io", "{failure:?}");
        assert_eq!(failure.changes, Changes::Kept);
        // Nothing is moved: both stand, and the journal records the rollback for whoever looks.
        let journal = journal_at(&root, Expansion::N64).unwrap();
        assert_eq!(journal["phase"], json!("rollingBack"));
        assert!(tree_at(&root, Expansion::N64).join(N64_MANIFEST).is_file());
        let staged = staging_named(&root, Expansion::N64).join(EXTRACTED);
        assert_eq!(fs::read_dir(staged).unwrap().count(), 0);
    }

    #[test]
    fn a_name_made_where_the_tree_goes_stops_the_swap_and_stays() {
        // As the swap begins into the expansion's folder that stood, or once it made the folder,
        // the player makes a folder of the tree's name with a file in it: the tree's move finds
        // the name taken, and what the install made is taken back around the player's folder.
        let cases = [
            (true, (FaultPoint::ExpansionCommit, 1), Changes::RolledBack),
            (false, (FaultPoint::ExpansionPublish, 1), Changes::Kept),
        ];
        for (stood, (point, at), changes) in cases {
            let (_dir, root) = installation();
            let dump = n64_dump(&root);
            let folder = root.join("n64");
            if stood {
                folder_in(&root, "n64");
            }
            let notes = folder.join(EXTRACTED).join("notes.txt");
            let make = || {
                fs::create_dir(notes.parent().unwrap())?;
                fs::write(&notes, b"the player's")
            };
            let made = OnPass::new(point, at, &make);
            let failure =
                installed_with(&root, Expansion::N64, &dump, &standing_in(&made, &FOLDERS))
                    .unwrap_err();
            let case = format!("the folder stood: {stood}");
            // The place taken while the change ran, from which it then takes back what it moved:
            // the failure names the place, and no journal at odds with the folder.
            let tree = folder.join(EXTRACTED);
            assert!(
                matches!(&failure.error, ExpansionError::Taken { path } if *path == tree),
                "{case}: {failure:?}"
            );
            assert_eq!(failure.error.rule(), "changed", "{case}");
            assert_eq!(
                failure.error.to_string(),
                format!(
                    "Something took the place the change was moving a name into: {}",
                    tree.display()
                ),
                "{case}"
            );
            assert_eq!(failure.changes, changes, "{case}");
            // The player's folder stays as it was made, and nothing of the install's is left: a
            // folder the install made stays for what the player put in it.
            assert_eq!(names_in(&folder), [EXTRACTED], "{case}");
            assert_eq!(names_in(notes.parent().unwrap()), ["notes.txt"], "{case}");
            assert_eq!(fs::read(&notes).unwrap(), b"the player's", "{case}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{case}");
        }
    }

    /// What the player does to the expansion's folder in the installation at the root it is given.
    type PlayersChange<'a> = &'a (dyn Fn(&Path) + Sync);

    #[test]
    fn a_change_cancelled_before_its_swap_takes_back_its_stagings_alone() {
        // While the change waits for the game, with everything staged under its journal and
        // nothing moved, the player changes the expansion's folder, and then cancels: whatever
        // the folder holds then is the player's, and only the change's stagings and journal go.
        let make_tree = |root: &Path| {
            let tree = root.join("n64").join(EXTRACTED);
            fs::create_dir_all(&tree).unwrap();
            fs::write(tree.join("notes.txt"), b"the player's").unwrap();
        };
        let make_folder = |root: &Path| {
            let folder = folder_in(root, "n64");
            fs::write(folder.join("notes.txt"), b"the player's").unwrap();
        };
        let remove_receipt =
            |root: &Path| fs::remove_file(receipt_at(root, Expansion::N64)).unwrap();
        let cases: [(&str, bool, PlayersChange<'_>); 3] = [
            ("a tree made where none stood", false, &make_tree),
            ("the folder made", false, &make_folder),
            ("the receipt removed", true, &remove_receipt),
        ];
        for (what, repair, change) in cases {
            let (_dir, root) = installation();
            let dump = n64_dump(&root);
            if repair {
                lay_out(&root, Expansion::N64, TreeName::On);
            }
            let cancel = Cancel::default();
            let left = Mutex::new(None);
            let changed_then_cancelled = |_: Hold| {
                change(&root);
                *left.lock().unwrap() = Some(snapshot(&root.join("n64")).unwrap());
                cancel.cancel();
            };
            let heard = Heard::new(&changed_then_cancelled);
            let running_game =
                |_: &Path| -> Result<(), GameUseError> { Err(GameUseError::Running) };
            let settings = ExpansionSettings {
                game_closed: &running_game,
                ..standing_in(&NoFaults, &FOLDERS)
            };
            let job = Job {
                cancel: &cancel,
                progress: &heard,
            };
            let change_of = if repair { repair_with } else { install_with };
            let failure =
                change_of(&root, Expansion::N64, &dump, &running(), &job, &settings).unwrap_err();
            assert!(
                matches!(failure.error, ExpansionError::Cancelled),
                "{what}: {failure:?}"
            );
            assert_eq!(failure.changes, Changes::RolledBack, "{what}");
            assert_eq!(heard.holds(), [Told::Held(Hold::GameRunning)], "{what}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{what}");
            // The folder is as the player left it, to its times of change.
            let left = left.lock().unwrap().take();
            assert_eq!(snapshot(&root.join("n64")).ok(), left, "{what}");
        }
    }

    /// Moves the folder `folder` to `elsewhere` and leaves a link to it in its place, and gives
    /// what it held.
    fn linked_away(
        folder: &Path,
        elsewhere: &Path,
    ) -> io::Result<BTreeMap<String, Option<String>>> {
        fs::rename(folder, elsewhere)?;
        link_folder(folder, elsewhere)?;
        Ok(tree_entries(elsewhere))
    }

    #[test]
    fn a_link_planted_before_the_swap_refuses_it() {
        let (dir, root) = installation();
        let dump = n64_dump(&root);
        let folder = folder_in(&root, "n64");
        fs::write(folder.join("notes.txt"), b"the player's").unwrap();
        let outside = dir.path().join("outside");
        // Once everything is staged under its journal, the expansion's folder is moved outside
        // the installation and a link to it takes its place.
        let held = Mutex::new(None);
        let plant = || {
            *held.lock().unwrap() = Some(linked_away(&folder, &outside)?);
            Ok(())
        };
        let planted = OnPass::new(FaultPoint::ExpansionStage, 3, &plant);
        let swapped = AtomicBool::new(false);
        let swap = || {
            swapped.store(true, Ordering::SeqCst);
            Ok(())
        };
        let recorded = OnPass::new(FaultPoint::ExpansionCommit, 1, &swap);
        let faults = Faults(&[&planted, &recorded]);
        let failure = installed_with(
            &root,
            Expansion::N64,
            &dump,
            &standing_in(&faults, &FOLDERS),
        )
        .unwrap_err();
        match &failure.error {
            ExpansionError::Links { path } => assert_eq!(*path, folder),
            other => panic!("{other:?}"),
        }
        // Refused before the journal recorded the swap: nothing moved, nothing reached the folder
        // the link leads to, and nothing of the install's is left.
        assert!(!swapped.load(Ordering::SeqCst));
        assert_eq!(failure.changes, Changes::RolledBack);
        assert_eq!(Some(tree_entries(&outside)), held.lock().unwrap().take());
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_link_planted_mid_swap_stops_the_moves() {
        let (dir, root) = installation();
        let dump = n64_dump(&root);
        lay_out(&root, Expansion::N64, TreeName::On);
        let folder = root.join("n64");
        fs::write(folder.join("notes.txt"), b"the player's").unwrap();
        let outside = dir.path().join("outside");
        // Once the repair put the old tree aside, the expansion's folder, holding the old receipt
        // still, is moved outside the installation and a link to it takes its place.
        let held = Mutex::new(None);
        let plant = || {
            *held.lock().unwrap() = Some(linked_away(&folder, &outside)?);
            Ok(())
        };
        let planted = OnPass::new(FaultPoint::ExpansionPublish, 1, &plant);
        let failure = repaired_with(
            &root,
            Expansion::N64,
            &dump,
            &standing_in(&planted, &FOLDERS),
        )
        .unwrap_err();
        match &failure.error {
            ExpansionError::Links { path } => assert_eq!(*path, folder),
            other => panic!("{other:?}"),
        }
        // Neither the next move aside nor the rollback's move back went through the link: the
        // folder outside holds what it held, the old tree waits in the retired folder, and the
        // journal records the rollback for the next start to go on with.
        assert_eq!(failure.changes, Changes::Kept);
        let held = held.lock().unwrap().take().unwrap();
        assert!(held.contains_key(EXPANSION_RECEIPT), "{held:?}");
        assert!(!held.contains_key(EXTRACTED), "{held:?}");
        assert_eq!(tree_entries(&outside), held);
        let journal = journal_at(&root, Expansion::N64).unwrap();
        assert_eq!(journal["phase"], json!("rollingBack"));
        let retired = root
            .join(STATE_DIR)
            .join(journal["retired"].as_str().unwrap());
        assert!(retired.join(EXTRACTED).join(N64_MANIFEST).is_file());
    }

    #[cfg(unix)]
    #[test]
    fn a_link_at_the_game_refuses_the_publish() {
        let (dir, root) = installation();
        let dump = n64_dump(&root);
        let executable = root.join(gdl_release::Platform::of_this_build().unwrap().executable());
        let game = dir.path().join("game");
        // Once everything is staged under its journal, a link to a program outside the
        // installation takes the game's place.
        let plant = || {
            fs::rename(&executable, &game)?;
            std::os::unix::fs::symlink(&game, &executable)
        };
        let planted = OnPass::new(FaultPoint::ExpansionStage, 3, &plant);
        let probed = AtomicBool::new(false);
        let probe = |_: &Path| {
            probed.store(true, Ordering::SeqCst);
            Ok(())
        };
        let settings = ExpansionSettings {
            game_closed: &probe,
            ..standing_in(&planted, &FOLDERS)
        };
        let failure = installed_with(&root, Expansion::N64, &dump, &settings).unwrap_err();
        match &failure.error {
            ExpansionError::Links { path } => assert_eq!(*path, executable),
            other => panic!("{other:?}"),
        }
        // The probe, which follows a link, never looked through it.
        assert!(!probed.load(Ordering::SeqCst));
        assert_eq!(failure.changes, Changes::RolledBack);
        assert!(!root.join("n64").exists());
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[cfg(unix)]
    #[test]
    fn a_track_file_inside_the_tree_refuses_the_repair_as_its_plan() {
        let (dir, root) = installation();
        lay_out(&root, Expansion::Dreamcast, TreeName::On);
        let sheet = catalog_disc(&root);
        // One of the disc's track files moved into the tree, a link to it left under its name
        // beside the sheet, which the dump's reader follows.
        let mut tracks: Vec<PathBuf> = fs::read_dir(sheet.parent().unwrap())
            .unwrap()
            .map(|entry| entry.unwrap().path())
            .filter(|path| *path != sheet)
            .collect();
        tracks.sort();
        let track = tracks.pop().unwrap();
        let inside = tree_at(&root, Expansion::Dreamcast).join(track.file_name().unwrap());
        fs::rename(&track, &inside).unwrap();
        std::os::unix::fs::symlink(&inside, &track).unwrap();
        let before = contents(dir.path());
        let settings = standing_in(&NoFaults, &FOLDERS);
        let cancel = Cancel::default();
        let inside_at = |error: &ExpansionError| match error {
            ExpansionError::PlayerFilesInside {
                what: PlayerFiles::Dump,
                path,
            } => assert_eq!(*path, track),
            other => panic!("{other:?}"),
        };
        let planned = plan_with(
            &root,
            Expansion::Dreamcast,
            &sheet,
            &running(),
            &quiet(&cancel),
            &settings,
        );
        inside_at(&planned.unwrap_err());
        let failure = repaired_with(&root, Expansion::Dreamcast, &sheet, &settings).unwrap_err();
        inside_at(&failure.error);
        assert_eq!(failure.changes, Changes::None);
        assert_eq!(contents(dir.path()), before);
    }

    #[cfg(unix)]
    #[test]
    fn a_staging_the_system_keeps_before_the_journal_is_told() {
        use std::os::unix::fs::PermissionsExt;

        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        // Once the tree is written, the folder holding it lets nothing in it be removed, and the
        // install fails.
        let state = root.join(STATE_DIR);
        let staged_tree = Mutex::new(None);
        let shut = || {
            let staging = fs::read_dir(&state)?
                .map(|entry| entry.unwrap().path())
                .find(|path| {
                    path.file_name()
                        .unwrap()
                        .to_str()
                        .unwrap()
                        .starts_with("stage-")
                })
                .unwrap();
            let tree = staging.join(EXTRACTED);
            fs::set_permissions(&tree, fs::Permissions::from_mode(0o555))?;
            *staged_tree.lock().unwrap() = Some(tree);
            Err(io::Error::other("the test fails the install"))
        };
        let faults = OnPass::new(FaultPoint::ExpansionStage, 1, &shut);
        let failure = installed_with(
            &root,
            Expansion::N64,
            &dump,
            &standing_in(&faults, &FOLDERS),
        )
        .unwrap_err();
        let tree = staged_tree.lock().unwrap().take().unwrap();
        let entries = fs::read_dir(&tree).map(Iterator::count).unwrap_or(0);
        if tree.exists() {
            fs::set_permissions(&tree, fs::Permissions::from_mode(0o755)).unwrap();
        }
        if entries == 0 {
            eprintln!("skipped the staging kept: this user removes anything, as root");
            return;
        }
        assert_eq!(failure.error.rule(), "io", "{failure:?}");
        // What stays is told, and left for the next start's sweep.
        assert_eq!(failure.changes, Changes::Kept);
        let left = leftovers(&root);
        assert_eq!(left.len(), 1, "{left:?}");
        assert!(left[0].starts_with("stage-n64-"), "{left:?}");
        assert!(!root.join("n64").exists());
    }

    #[test]
    fn a_journal_that_cannot_be_begun_takes_back_what_was_staged() {
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        let before = as_it_is(&root);
        // As the receipt is staged, a file takes the journal folder's place.
        let journals = root.join(STATE_DIR).join(JOURNAL_DIR);
        let block = || {
            if journals.is_dir() {
                fs::remove_dir(&journals)?;
            }
            fs::write(&journals, b"not a folder")
        };
        let faults = OnPass::new(FaultPoint::ExpansionStage, 2, &block);
        let failure = installed_with(
            &root,
            Expansion::N64,
            &dump,
            &standing_in(&faults, &FOLDERS),
        )
        .unwrap_err();
        match &failure.error {
            ExpansionError::Io { path, .. } => assert_eq!(*path, journals),
            other => panic!("{other:?}"),
        }
        assert_eq!(failure.changes, Changes::RolledBack);
        // The staging went, and the file stays as it was put there.
        assert_eq!(leftovers(&root), Vec::<String>::new());
        assert_eq!(fs::read(&journals).unwrap(), b"not a folder");
        fs::remove_file(&journals).unwrap();
        assert_eq!(as_it_is(&root), before);
    }

    #[test]
    fn a_copy_the_game_would_use_first_is_told() {
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        let levels = levels_below(&root.join(GAME_ASSETS), Expansion::N64);
        map_at(&levels, "stray", gdl_fixtures::MapKind::N64).unwrap();
        let done = installed(&root, Expansion::N64, &dump).unwrap();
        match done.notices.as_slice() {
            [ExpansionNotice::Shadowed(used)] => {
                assert_eq!(used.place, CopyPlace::GameFolder);
                assert_eq!(used.maps, 1);
                assert_eq!(
                    used.levels,
                    strip_verbatim(&fs::canonicalize(&levels).unwrap())
                );
            }
            other => panic!("{other:?}"),
        }
        // The install stands all the same.
        assert_eq!(
            status(&root, Expansion::N64, &running()).state,
            ExpansionState::Shadowed
        );
    }

    /// The names in the folder `folder`, in byte order.
    pub(in crate::expansions) fn names_in(folder: &Path) -> Vec<String> {
        let mut names: Vec<String> = fs::read_dir(folder)
            .unwrap()
            .map(|entry| entry.unwrap().file_name().into_string().unwrap())
            .collect();
        names.sort();
        names
    }

    #[test]
    fn a_repair_replaces_the_tree_and_keeps_it_on() {
        let (dir, root) = installation();
        let dump = n64_dump(&root);
        let (tree, manifest) = n64_script_tree(&dump, dir.path());
        installed(&root, Expansion::N64, &dump).unwrap();
        // The tree damaged and a file put in it, and a player's file beside it.
        let top = tree_at(&root, Expansion::N64);
        fs::write(top.join(N64_MANIFEST), b"changed").unwrap();
        fs::write(top.join("stray.bin"), b"none of the tree's").unwrap();
        let notes = root.join("n64").join("notes.txt");
        fs::write(&notes, b"the player's").unwrap();
        let damaged = status(&root, Expansion::N64, &running());
        assert_eq!(damaged.state, ExpansionState::Damaged, "{damaged:?}");
        // What the journal lists as the swap begins.
        let seen = Mutex::new(None);
        let look = || {
            *seen.lock().unwrap() = journal_at(&root, Expansion::N64);
            Ok(())
        };
        let swapping = OnPass::new(FaultPoint::ExpansionCommit, 1, &look);
        let done = repaired_with(
            &root,
            Expansion::N64,
            &dump,
            &standing_in(&swapping, &FOLDERS),
        )
        .unwrap();
        assert_eq!(done.change, PlannedChange::Repair);
        assert_eq!(done.tree, TreeName::On);
        assert_eq!(done.notices, []);
        let journal = seen.lock().unwrap().take().unwrap();
        assert_eq!(journal["change"], json!("repair"));
        assert_eq!(journal["retire"], json!([EXTRACTED, EXPANSION_RECEIPT]));
        assert_eq!(journal["publish"], json!([EXTRACTED, EXPANSION_RECEIPT]));
        assert_eq!(journal["madeFolder"], json!(false));
        let retired = journal["retired"].as_str().unwrap();
        assert!(retired.starts_with(N64_RETIRED_PREFIX), "{retired}");
        // The tree is the extractor's again, file by file, beside the receipt an install writes.
        assert_eq!(tree_entries(&top), tree);
        let receipt = n64_receipt(&dump, manifest);
        assert_eq!(done.receipt, receipt);
        assert_eq!(
            fs::read(receipt_at(&root, Expansion::N64)).unwrap(),
            receipt_bytes(&receipt)
        );
        assert_eq!(fs::read(&notes).unwrap(), b"the player's");
        let status = status(&root, Expansion::N64, &running());
        assert_eq!(status.state, ExpansionState::On, "{status:?}");
        assert_eq!(
            found_maps(&root, Expansion::N64),
            (N64_MAPS.map(str::to_owned).to_vec(), Some(CopyPlace::Own))
        );
        // The old tree went with the retired folder, and so did everything else of the change.
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_repair_of_a_tree_that_is_off_keeps_it_off() {
        let (dir, root) = installation();
        let sheet = catalog_disc(&root);
        let (tree, trust) = disc_script_tree(&sheet, dir.path());
        let settings = ExpansionSettings {
            trust,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        installed_with(&root, Expansion::Dreamcast, &sheet, &settings).unwrap();
        // Switched off, and then damaged.
        let folder = root.join(Expansion::Dreamcast.as_str());
        let off = folder.join(EXTRACTED_OFF);
        fs::rename(folder.join(EXTRACTED), &off).unwrap();
        fs::write(off.join(DISC_MANIFEST), b"changed").unwrap();
        let done = repaired_with(&root, Expansion::Dreamcast, &sheet, &settings).unwrap();
        assert_eq!(done.change, PlannedChange::Repair);
        assert_eq!(done.tree, TreeName::Off);
        assert_eq!(tree_entries(&off), tree);
        assert_eq!(names_in(&folder), [EXPANSION_RECEIPT, EXTRACTED_OFF]);
        assert_eq!(
            fs::read(receipt_at(&root, Expansion::Dreamcast)).unwrap(),
            receipt_bytes(&done.receipt)
        );
        let status = status(&root, Expansion::Dreamcast, &running());
        assert_eq!(status.state, ExpansionState::Off, "{status:?}");
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_repair_of_a_receipt_alone_publishes_a_tree_that_is_on() {
        let (dir, root) = installation();
        let dump = n64_dump(&root);
        let (tree, manifest) = n64_script_tree(&dump, dir.path());
        installed(&root, Expansion::N64, &dump).unwrap();
        // The tree, switched off, is gone; its receipt stands alone.
        let folder = root.join("n64");
        fs::rename(folder.join(EXTRACTED), folder.join(EXTRACTED_OFF)).unwrap();
        fs::remove_dir_all(folder.join(EXTRACTED_OFF)).unwrap();
        let alone = status(&root, Expansion::N64, &running());
        assert_eq!(
            (alone.state, alone.reason),
            (ExpansionState::Damaged, Some(StatusReason::TreeMissing))
        );
        let done = repaired(&root, Expansion::N64, &dump).unwrap();
        assert_eq!(done.change, PlannedChange::Repair);
        assert_eq!(done.tree, TreeName::On);
        assert_eq!(tree_entries(&tree_at(&root, Expansion::N64)), tree);
        assert_eq!(done.receipt, n64_receipt(&dump, manifest));
        assert_eq!(names_in(&folder), [EXPANSION_RECEIPT, EXTRACTED]);
        let status = status(&root, Expansion::N64, &running());
        assert_eq!(status.state, ExpansionState::On, "{status:?}");
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_refresh_of_an_outdated_tree_writes_the_current_layout() {
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        installed(&root, Expansion::N64, &dump).unwrap();
        // A launcher that writes a later layout finds the tree outdated, and refreshes it.
        let later = EXPANSION_LAYOUT + 1;
        let outdated = status_with(&root, Expansion::N64, &running(), later);
        assert_eq!(outdated.state, ExpansionState::Outdated, "{outdated:?}");
        let settings = ExpansionSettings {
            layout: later,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let done = repaired_with(&root, Expansion::N64, &dump, &settings).unwrap();
        assert_eq!(done.change, PlannedChange::Repair);
        assert_eq!(done.receipt.layout, later);
        let path = receipt_at(&root, Expansion::N64);
        match ExpansionReceipt::read(&path, Expansion::N64, &running(), later) {
            Ok(ReceiptRead::Writable(read)) => assert_eq!(*read, done.receipt),
            other => panic!("{other:?}"),
        }
        let refreshed = status_with(&root, Expansion::N64, &running(), later);
        assert_eq!(refreshed.state, ExpansionState::On, "{refreshed:?}");
        // To a launcher of the earlier layout the refreshed tree is a later launcher's.
        let earlier = status(&root, Expansion::N64, &running());
        assert_eq!(
            (earlier.state, earlier.reason),
            (ExpansionState::Newer, Some(StatusReason::LayoutNewer))
        );
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_repair_keeps_the_old_receipts_unknown_keys() {
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        installed(&root, Expansion::N64, &dump).unwrap();
        // A later launcher's keys, at the receipt's top and in its source.
        let path = receipt_at(&root, Expansion::N64);
        let mut value: Value = serde_json::from_slice(&fs::read(&path).unwrap()).unwrap();
        value["laterKey"] = json!({"kept": [1, 2]});
        value["source"]["laterSourceKey"] = json!("kept too");
        fs::write(&path, pretty_json(&value)).unwrap();
        let done = repaired(&root, Expansion::N64, &dump).unwrap();
        assert_eq!(done.receipt.other["laterKey"], json!({"kept": [1, 2]}));
        match &done.receipt.source {
            Some(ExpansionSource::Cartridge(source)) => {
                assert_eq!(source.other["laterSourceKey"], json!("kept too"));
            }
            other => panic!("{other:?}"),
        }
        assert_eq!(fs::read(&path).unwrap(), receipt_bytes(&done.receipt));
        let written: Value = serde_json::from_slice(&fs::read(&path).unwrap()).unwrap();
        assert_eq!(written["laterKey"], json!({"kept": [1, 2]}));
        assert_eq!(written["source"]["laterSourceKey"], json!("kept too"));
        // A receipt that cannot be read is put aside with its tree, and carries nothing.
        fs::write(&path, pretty_json(&json!({"laterKey": 1}))).unwrap();
        let done = repaired(&root, Expansion::N64, &dump).unwrap();
        assert_eq!(done.change, PlannedChange::Repair);
        assert!(done.receipt.other.is_empty(), "{:?}", done.receipt);
        assert_eq!(fs::read(&path).unwrap(), receipt_bytes(&done.receipt));
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_replace_takes_a_foreign_tree_and_keeps_its_unknown_names() {
        for tree in TreeName::ALL {
            let (dir, root) = installation();
            // The player keeps their dump and a file of theirs in the expansion's folder, beside
            // a tree they copied in by hand, which the launcher wrote no receipt for.
            let folder = folder_in(&root, "n64");
            let dump = write_n64_dump(&folder);
            fs::write(folder.join("notes.txt"), b"the player's").unwrap();
            let top = folder.join(tree.as_str());
            fs::create_dir(&top).unwrap();
            fs::write(top.join("copied.bin"), b"by hand").unwrap();
            let (expected, manifest) = n64_script_tree(&dump, dir.path());
            let foreign = status(&root, Expansion::N64, &running());
            assert_eq!(foreign.state, ExpansionState::Foreign, "{foreign:?}");
            let done = repaired(&root, Expansion::N64, &dump).unwrap();
            assert_eq!(done.change, PlannedChange::Replace, "{tree:?}");
            assert_eq!(done.tree, tree);
            assert_eq!(tree_entries(&top), expected, "{tree:?}");
            assert_eq!(done.receipt, n64_receipt(&dump, manifest), "{tree:?}");
            let mut names = vec![
                EXPANSION_RECEIPT.to_owned(),
                tree.as_str().to_owned(),
                dump.file_name().unwrap().to_str().unwrap().to_owned(),
                "notes.txt".to_owned(),
            ];
            names.sort();
            assert_eq!(names_in(&folder), names, "{tree:?}");
            assert_eq!(fs::read(&dump).unwrap(), expansion_rom().bytes, "{tree:?}");
            assert_eq!(
                fs::read(folder.join("notes.txt")).unwrap(),
                b"the player's",
                "{tree:?}"
            );
            let state = status(&root, Expansion::N64, &running()).state;
            let expected_state = match tree {
                TreeName::On => ExpansionState::On,
                TreeName::Off => ExpansionState::Off,
            };
            assert_eq!(state, expected_state, "{tree:?}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{tree:?}");
        }
    }

    #[test]
    fn a_repair_where_nothing_stands_is_absent() {
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        // Nothing of the expansion's, then its folder with a player's file alone.
        for laid in [false, true] {
            if laid {
                let folder = folder_in(&root, "n64");
                fs::write(folder.join("notes.txt"), b"the player's").unwrap();
            }
            let before = as_it_is(&root);
            let error = refused(repaired(&root, Expansion::N64, &dump), "absent");
            let folder = root.join("n64");
            assert!(
                matches!(&error, ExpansionError::Absent { path } if *path == folder),
                "{error:?}"
            );
            assert_eq!(as_it_is(&root), before, "{laid}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{laid}");
        }
    }

    #[test]
    fn a_repair_short_of_room_offers_removal_first() {
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        installed(&root, Expansion::N64, &dump).unwrap();
        fs::write(
            tree_at(&root, Expansion::N64).join("old.bin"),
            vec![0; 1 << 20],
        )
        .unwrap();
        let old = tree_size(&root, Expansion::N64, TreeName::On)
            .unwrap()
            .bytes;
        // What the repair needs, as its plan measures it.
        let room = |available: u64| {
            move |_: &Path| -> io::Result<Volume> {
                Ok(Volume {
                    available,
                    noexec: false,
                })
            }
        };
        let planned = |available: u64| {
            let volume = room(available);
            let folders = FolderChecks {
                volume: &volume,
                ..FOLDERS
            };
            let cancel = Cancel::default();
            let settings = standing_in(&NoFaults, &folders);
            plan_with(
                &root,
                Expansion::N64,
                &dump,
                &running(),
                &quiet(&cancel),
                &settings,
            )
            .unwrap()
        };
        let needed = planned(u64::MAX).needed_bytes;
        assert!(needed > old, "{needed} {old}");
        let before = as_it_is(&root);
        // Short of room beside the old tree but not once it is removed, and short even then.
        for (available, rule) in [
            (needed - 1, SpaceRule::RemoveFirst),
            (needed - old, SpaceRule::RemoveFirst),
            (needed - old - 1, SpaceRule::Short),
        ] {
            let plan = planned(available);
            assert_eq!(
                (plan.space, plan.old_bytes),
                (rule, Some(old)),
                "{available}"
            );
            let volume = room(available);
            let folders = FolderChecks {
                volume: &volume,
                ..FOLDERS
            };
            let result = repaired_with(
                &root,
                Expansion::N64,
                &dump,
                &standing_in(&NoFaults, &folders),
            );
            match (rule, result) {
                (
                    SpaceRule::RemoveFirst,
                    Err(ExpansionFailure {
                        error:
                            ExpansionError::SpaceForRepair {
                                needed: asked,
                                available: had,
                                freed,
                            },
                        changes: Changes::None,
                        ..
                    }),
                ) => assert_eq!((asked, had, freed), (needed, available, old)),
                (
                    SpaceRule::Short,
                    Err(ExpansionFailure {
                        error:
                            ExpansionError::Space {
                                needed: asked,
                                available: had,
                            },
                        changes: Changes::None,
                        ..
                    }),
                ) => assert_eq!((asked, had), (needed, available)),
                (_, other) => panic!("{available}: {other:?}"),
            }
            assert_eq!(as_it_is(&root), before, "{available}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{available}");
        }
        // Exactly the room it needs beside the old tree is room enough.
        let volume = room(needed);
        let folders = FolderChecks {
            volume: &volume,
            ..FOLDERS
        };
        let done = repaired_with(
            &root,
            Expansion::N64,
            &dump,
            &standing_in(&NoFaults, &folders),
        )
        .unwrap();
        assert_eq!(done.change, PlannedChange::Repair);
    }

    #[test]
    fn a_dump_inside_the_tree_refuses_the_repair() {
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        installed(&root, Expansion::N64, &dump).unwrap();
        let inside = write_n64_dump(&tree_at(&root, Expansion::N64));
        let before = as_it_is(&root);
        match refused(repaired(&root, Expansion::N64, &inside), "dumpInside") {
            ExpansionError::PlayerFilesInside { what, path } => {
                assert_eq!((what, path), (PlayerFiles::Dump, inside.clone()));
            }
            other => panic!("{other:?}"),
        }
        assert_eq!(as_it_is(&root), before);
        assert_eq!(fs::read(&inside).unwrap(), expansion_rom().bytes);
        // The dump the receipt remembers, inside the tree, refuses it too.
        let receipt = receipt_at(&root, Expansion::N64);
        let mut value: Value = serde_json::from_slice(&fs::read(&receipt).unwrap()).unwrap();
        value["source"]["path"] = json!(inside.to_str().unwrap());
        fs::write(&receipt, pretty_json(&value)).unwrap();
        let before = as_it_is(&root);
        match refused(repaired(&root, Expansion::N64, &dump), "dumpInside") {
            ExpansionError::PlayerFilesInside { what, path } => {
                assert_eq!(what, PlayerFiles::Dump);
                assert!(path.ends_with(N64_DUMP), "{}", path.display());
            }
            other => panic!("{other:?}"),
        }
        assert_eq!(as_it_is(&root), before);
    }

    /// What a change that changes nothing leaves in the folder `dir`: every entry's kind, length
    /// and bytes, but the installation's lock, which any job makes.
    pub(in crate::expansions) fn contents(
        dir: &Path,
    ) -> BTreeMap<PathBuf, (fs::FileType, u64, Option<[u8; 32]>)> {
        snapshot(dir)
            .unwrap()
            .into_iter()
            .filter(|(path, _)| {
                !(path.ends_with(LOCK_FILE)
                    && path
                        .parent()
                        .is_some_and(|parent| parent.ends_with(STATE_DIR)))
            })
            .map(|(path, entry)| (path, (entry.file_type, entry.len, entry.digest)))
            .collect()
    }

    /// A folder laid out for a refusal: the folder of the test's own, the installation's folder
    /// and the dump.
    type Laid = (tempfile::TempDir, PathBuf, PathBuf);

    /// A refusal a change and its plan share: what it is, its rule, what lays its folder and dump
    /// out, and the trust the dump is held to.
    type Refusal<'a> = (&'a str, &'a str, &'a dyn Fn() -> Laid, Trust);

    /// An installation of the first launcher's version and the expansion's fixture ROM beside it.
    fn with_n64_dump() -> Laid {
        let (dir, root) = installation();
        let dump = n64_dump(&root);
        (dir, root, dump)
    }

    /// A folder `name` holding no installation of the launcher's, an alpha installation's names
    /// when `alpha`, and the fixture ROM beside it.
    fn no_installation(name: &str, alpha: bool) -> Laid {
        let dir = tempfile::tempdir().unwrap();
        let root = folder_in(dir.path(), name);
        if alpha {
            make_alpha_markers(&root, &["installation.json"]).unwrap();
        }
        let dump = n64_dump(&root);
        (dir, root, dump)
    }

    /// An installation with the expansion's tree that is on and its receipt, with `change` made
    /// to what stands in the expansion's folder, and the fixture ROM beside it.
    fn changed(change: &dyn Fn(&Path)) -> Laid {
        let (dir, root, dump) = with_n64_dump();
        lay_out(&root, Expansion::N64, TreeName::On);
        change(&root.join("n64"));
        (dir, root, dump)
    }

    /// An installation and, beside it, a dump named `name` holding `bytes`.
    fn with_dump(name: &str, bytes: &[u8]) -> Laid {
        let (dir, root) = installation();
        let dumps = folder_in(dir.path(), DUMPS);
        let dump = dumps.join(name);
        fs::write(&dump, bytes).unwrap();
        (dir, root, dump)
    }

    /// The end of a DiscJuggler image of its third version and a half: its version, then where
    /// its header lies.
    fn cdi_image() -> Vec<u8> {
        let mut image = vec![0x55; 4096];
        image.extend_from_slice(&0x8000_0006_u32.to_le_bytes());
        image.extend_from_slice(&4000_u32.to_le_bytes());
        image
    }

    /// The expansion's fixture ROM with the US cartridge's game code in its header.
    fn named_rom() -> Vec<u8> {
        let mut bytes = expansion_rom().bytes;
        set_game_code(&mut bytes, *b"NGXE");
        bytes
    }

    #[test]
    fn every_refusal_of_a_change_is_its_plans() {
        // Whatever refuses an install or a repair before it moves anything refuses its plan by
        // the same rule, and the folder and the dump beside it stay as they were.
        // A receipted tree laid out where `lay` laid an installation out.
        let with_tree = |lay: &dyn Fn() -> Laid| -> Laid {
            let (dir, root, dump) = lay();
            lay_out(&root, Expansion::N64, TreeName::On);
            (dir, root, dump)
        };
        let gamecube_image = || with_dump("game.iso", &synthetic_iso());
        let later_journal = || {
            let (dir, root, dump) = with_n64_dump();
            let journals = root.join(STATE_DIR).join(JOURNAL_DIR);
            fs::create_dir_all(&journals).unwrap();
            let later = json!({"schema": 1, "minLauncher": "9.0.0", "phase": "staged"});
            fs::write(
                journals.join(journal_name(Expansion::Dreamcast)),
                pretty_json(&later),
            )
            .unwrap();
            (dir, root, dump)
        };
        let older_launcher = || {
            let (dir, root) = crate::expansions::status::tests::installation_of("1.0.0-beta.1");
            let dump = n64_dump(&root);
            (dir, root, dump)
        };
        let newer_receipt = |folder: &Path| {
            let path = folder.join(EXPANSION_RECEIPT);
            let mut receipt: Value = serde_json::from_slice(&fs::read(&path).unwrap()).unwrap();
            receipt["minLauncher"] = json!("9.0.0");
            fs::write(&path, pretty_json(&receipt)).unwrap();
        };
        let both_trees = |folder: &Path| fs::create_dir(folder.join(EXTRACTED_OFF)).unwrap();
        let file_at_tree = |folder: &Path| {
            fs::remove_dir_all(folder.join(EXTRACTED)).unwrap();
            fs::write(folder.join(EXTRACTED_OFF), b"not a tree").unwrap();
        };
        let link_at_tree = |folder: &Path| {
            fs::remove_dir_all(folder.join(EXTRACTED)).unwrap();
            let elsewhere = folder.parent().unwrap().parent().unwrap().join("elsewhere");
            fs::create_dir(&elsewhere).unwrap();
            link_folder(&folder.join(EXTRACTED), &elsewhere).unwrap();
        };
        // The expansion's own journal, which cannot be read as one.
        let journal_unreadable = || {
            let (dir, root, dump) = with_n64_dump();
            write_journal(&root, Expansion::N64, UNREADABLE_JOURNAL);
            (dir, root, dump)
        };
        // The installation reached through a link to its folder.
        let linked_root = |lay: &dyn Fn() -> Laid| -> Laid {
            let (dir, root, dump) = lay();
            let linked = dir.path().join("linked");
            link_folder(&linked, &root).unwrap();
            (dir, linked, dump)
        };
        let receipt_gone = |folder: &Path| fs::remove_file(folder.join(EXPANSION_RECEIPT)).unwrap();
        let cases: [Refusal<'_>; 16] = [
            (
                "an alpha folder",
                "baseMissing",
                &|| no_installation("alpha", true),
                test_trust(),
            ),
            (
                "an empty folder",
                "baseMissing",
                &|| no_installation("empty", false),
                test_trust(),
            ),
            (
                "a link to the installation",
                "baseMissing",
                &|| linked_root(&with_n64_dump),
                test_trust(),
            ),
            (
                "a later launcher's journal",
                "newerLauncher",
                &later_journal,
                test_trust(),
            ),
            (
                "a launcher older than the installation",
                "olderLauncher",
                &older_launcher,
                test_trust(),
            ),
            (
                "its journal unreadable",
                "journalUnreadable",
                &journal_unreadable,
                test_trust(),
            ),
            (
                "a receipt a later launcher wrote",
                "newerReceipt",
                &|| changed(&newer_receipt),
                test_trust(),
            ),
            (
                "both trees",
                "conflict",
                &|| changed(&both_trees),
                test_trust(),
            ),
            (
                "a file at a tree's name",
                "foreign",
                &|| changed(&file_at_tree),
                test_trust(),
            ),
            (
                "a link at a tree's name",
                "links",
                &|| changed(&link_at_tree),
                test_trust(),
            ),
            (
                "a GameCube image",
                "wrongSlot",
                &|| with_dump("game.iso", &synthetic_iso()),
                test_trust(),
            ),
            (
                "a container the launcher does not read",
                "cdi",
                &|| with_dump("disc.cdi", &cdi_image()),
                test_trust(),
            ),
            (
                "a synthetic ROM under the shipped trust",
                "hashMismatch",
                &|| with_dump("named.z64", &named_rom()),
                Trust::shipped(),
            ),
            // What stands of the expansion calls for a repair, which an install refuses before
            // it reads the dump, whatever the dump is.
            (
                "an installed expansion",
                "present",
                &|| with_tree(&with_n64_dump),
                test_trust(),
            ),
            (
                "a tree the launcher wrote no receipt for",
                "present",
                &|| changed(&receipt_gone),
                test_trust(),
            ),
            (
                "an installed expansion, from a GameCube image",
                "present",
                &|| with_tree(&gamecube_image),
                test_trust(),
            ),
        ];
        // A repair's, over a receipted tree wherever an installation stands: the same refusals,
        // and the dump inside the tree it puts aside.
        let dump_inside = || {
            let (dir, root) = installation();
            lay_out(&root, Expansion::N64, TreeName::On);
            let dump = write_n64_dump(&tree_at(&root, Expansion::N64));
            (dir, root, dump)
        };
        let repairs: [Refusal<'_>; 16] = [
            (
                "an alpha folder",
                "baseMissing",
                &|| no_installation("alpha", true),
                test_trust(),
            ),
            (
                "an empty folder",
                "baseMissing",
                &|| no_installation("empty", false),
                test_trust(),
            ),
            (
                "a link to the installation",
                "baseMissing",
                &|| linked_root(&|| with_tree(&with_n64_dump)),
                test_trust(),
            ),
            (
                "a later launcher's journal",
                "newerLauncher",
                &|| with_tree(&later_journal),
                test_trust(),
            ),
            (
                "a launcher older than the installation",
                "olderLauncher",
                &|| with_tree(&older_launcher),
                test_trust(),
            ),
            (
                "its journal unreadable",
                "journalUnreadable",
                &|| with_tree(&journal_unreadable),
                test_trust(),
            ),
            (
                "a receipt a later launcher wrote",
                "newerReceipt",
                &|| changed(&newer_receipt),
                test_trust(),
            ),
            (
                "both trees",
                "conflict",
                &|| changed(&both_trees),
                test_trust(),
            ),
            (
                "a file at a tree's name",
                "foreign",
                &|| changed(&file_at_tree),
                test_trust(),
            ),
            (
                "a link at a tree's name",
                "links",
                &|| changed(&link_at_tree),
                test_trust(),
            ),
            (
                "a GameCube image",
                "wrongSlot",
                &|| with_tree(&|| with_dump("game.iso", &synthetic_iso())),
                test_trust(),
            ),
            (
                "a container the launcher does not read",
                "cdi",
                &|| with_tree(&|| with_dump("disc.cdi", &cdi_image())),
                test_trust(),
            ),
            (
                "a synthetic ROM under the shipped trust",
                "hashMismatch",
                &|| with_tree(&|| with_dump("named.z64", &named_rom())),
                Trust::shipped(),
            ),
            (
                "the dump inside the tree",
                "dumpInside",
                &dump_inside,
                test_trust(),
            ),
            // Nothing of the expansion stands, which a repair refuses before it reads the dump,
            // whatever the dump is.
            (
                "nothing of the expansion",
                "absent",
                &with_n64_dump,
                test_trust(),
            ),
            (
                "nothing of the expansion, from a GameCube image",
                "absent",
                &gamecube_image,
                test_trust(),
            ),
        ];
        let jobs: [(&str, PutInPlace, Asked, &[Refusal<'_>]); 2] = [
            ("the install", installed_with, Asked::Install, &cases),
            ("the repair", repaired_with, Asked::Repair, &repairs),
        ];
        for (job_name, job, asked, cases) in jobs {
            for (what, rule, lay, trust) in cases {
                let what = format!("{job_name} beside {what}");
                agree(&what, rule, *lay, trust.clone(), (job, asked));
            }
        }
        // What another job left, or a link the recovery refuses, refuses both before the
        // expansion's folder is looked at, whatever stands there.
        for (what, rule, leave) in LEFT_BY_OTHER_JOBS {
            let left = |lay: &dyn Fn() -> Laid| {
                let (dir, root, dump) = lay();
                leave(&root);
                (dir, root, dump)
            };
            let what = format!("the install beside {what}");
            let job = (installed_with as PutInPlace, Asked::Install);
            agree(&what, rule, &|| left(&with_n64_dump), test_trust(), job);
            let what = what.replacen("install", "repair", 1);
            let job = (repaired_with as PutInPlace, Asked::Repair);
            agree(
                &what,
                rule,
                &|| left(&|| with_tree(&with_n64_dump)),
                test_trust(),
                job,
            );
        }
    }

    /// Holds the plan of an install or a repair, as `asked` names it, and the job `job` that makes
    /// it to refuse the folder and the dump `lay` lays out, the dump held to `trust`, by the rule
    /// `rule`, the plan and the job changing nothing in the folder or beside it; `what` names the
    /// case.
    fn agree(
        what: &str,
        rule: &str,
        lay: &dyn Fn() -> Laid,
        trust: Trust,
        (job, asked): (PutInPlace, Asked),
    ) {
        let (dir, root, dump) = lay();
        let settings = ExpansionSettings {
            trust,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let before = contents(dir.path());
        let cancel = Cancel::default();
        let planned = plan_asked_with(
            &root,
            Expansion::N64,
            &dump,
            asked,
            &running(),
            &quiet(&cancel),
            &settings,
        );
        match planned {
            Err(error) => assert_eq!(error.rule(), rule, "{what}: the plan's {error:?}"),
            Ok(plan) => panic!("{what}: {plan:?}"),
        }
        assert_eq!(contents(dir.path()), before, "{what}: the plan");
        match job(&root, Expansion::N64, &dump, &settings) {
            Err(failure) => {
                assert_eq!(failure.error.rule(), rule, "{what}: {failure:?}");
                assert_eq!(failure.changes, Changes::None, "{what}");
            }
            Ok(done) => panic!("{what}: {done:?}"),
        }
        assert_eq!(contents(dir.path()), before, "{what}");
    }

    #[cfg(unix)]
    #[test]
    fn an_installation_the_system_will_not_let_be_looked_into_is_refused_as_its_plan_refuses_it() {
        let jobs: [(&str, PutInPlace, bool); 2] = [
            ("the install", installed_with, false),
            ("the repair", repaired_with, true),
        ];
        for (what, job, receipted) in jobs {
            let (dir, root, dump) = with_n64_dump();
            if receipted {
                lay_out(&root, Expansion::N64, TreeName::On);
            }
            let before = contents(dir.path());
            let denied = gdl_fixtures::DeniedAccess::deny(&[&root]).unwrap();
            if fs::symlink_metadata(root.join(STATE_DIR)).is_ok() {
                drop(denied);
                eprintln!(
                    "skipped the folder that cannot be looked into: this user looks, as root"
                );
                return;
            }
            let settings = standing_in(&NoFaults, &FOLDERS);
            let cancel = Cancel::default();
            let planned = plan_with(
                &root,
                Expansion::N64,
                &dump,
                &running(),
                &quiet(&cancel),
                &settings,
            );
            let done = job(&root, Expansion::N64, &dump, &settings);
            drop(denied);
            match planned {
                Err(error) => assert_eq!(error.rule(), "baseMissing", "{what}: {error:?}"),
                Ok(plan) => panic!("{what}: {plan:?}"),
            }
            match done {
                Err(failure) => {
                    assert_eq!(failure.error.rule(), "baseMissing", "{what}: {failure:?}");
                    assert_eq!(failure.changes, Changes::None, "{what}");
                }
                Ok(done) => panic!("{what}: {done:?}"),
            }
            assert_eq!(contents(dir.path()), before, "{what}");
        }
    }

    #[cfg(unix)]
    #[test]
    fn another_device_is_refused() {
        use std::os::unix::fs::MetadataExt;

        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        let folder = folder_in(&root, "n64");
        fs::write(folder.join("notes.txt"), b"the player's").unwrap();
        let device_of = |path: &Path| -> io::Result<u64> {
            let device = fs::metadata(path)?.dev();
            Ok(if path == folder { device + 1 } else { device })
        };
        let settings = ExpansionSettings {
            device_of: &device_of,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let cancel = Cancel::default();
        let planned = plan_with(
            &root,
            Expansion::N64,
            &dump,
            &running(),
            &quiet(&cancel),
            &settings,
        );
        assert!(
            matches!(&planned, Err(ExpansionError::OtherVolume { .. })),
            "{planned:?}"
        );
        let before = as_it_is(&root);
        match refused(
            installed_with(&root, Expansion::N64, &dump, &settings),
            "otherVolume",
        ) {
            ExpansionError::OtherVolume { path } => assert_eq!(path, folder),
            other => panic!("{other:?}"),
        }
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn a_case_variant_beside_is_left_untouched() {
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        // A folder of the player's named as the expansion's in other letter case, on a volume
        // that tells them apart, holding a tree of its own.
        let variant = folder_in(&root, "N64");
        fs::create_dir(variant.join(EXTRACTED)).unwrap();
        fs::write(variant.join("notes.txt"), b"the player's").unwrap();
        backdate(&variant).unwrap();
        let before = snapshot(&variant).unwrap();
        installed(&root, Expansion::N64, &dump).unwrap();
        assert!(tree_at(&root, Expansion::N64).is_dir());
        assert_eq!(snapshot(&variant).unwrap(), before);
        let status = status(&root, Expansion::N64, &running());
        assert_eq!(status.state, ExpansionState::On, "{status:?}");
        assert_eq!(status.variants, ["N64"]);
    }

    #[cfg(windows)]
    #[test]
    fn an_install_into_a_case_variant_folder_takes_it() {
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        // On a volume that ignores letter case, the folder of the player's named as the
        // expansion's in other letter case is the expansion's folder.
        let variant = folder_in(&root, "N64");
        fs::write(variant.join("notes.txt"), b"the player's").unwrap();
        let made = Mutex::new(None);
        let look = || {
            let journal = journal_at(&root, Expansion::N64).unwrap();
            *made.lock().unwrap() = Some(journal["madeFolder"].clone());
            Ok(())
        };
        let swapping = OnPass::new(FaultPoint::ExpansionCommit, 1, &look);
        installed_with(
            &root,
            Expansion::N64,
            &dump,
            &standing_in(&swapping, &FOLDERS),
        )
        .unwrap();
        assert_eq!(*made.lock().unwrap(), Some(json!(false)));
        let names: Vec<String> = fs::read_dir(&root)
            .unwrap()
            .map(|entry| entry.unwrap().file_name().into_string().unwrap())
            .filter(|name| name.eq_ignore_ascii_case("n64"))
            .collect();
        assert_eq!(names, ["N64"]);
        let mut inside: Vec<String> = fs::read_dir(&variant)
            .unwrap()
            .map(|entry| entry.unwrap().file_name().into_string().unwrap())
            .collect();
        inside.sort();
        assert_eq!(inside, [EXPANSION_RECEIPT, EXTRACTED, "notes.txt"]);
        assert_eq!(
            fs::read(variant.join("notes.txt")).unwrap(),
            b"the player's"
        );
        let status = status(&root, Expansion::N64, &running());
        assert_eq!(status.state, ExpansionState::On, "{status:?}");
        assert_eq!(status.variants, Vec::<String>::new());
    }

    /// An installation of the first launcher's version at a root of exactly `units` UTF-16 units
    /// in a folder of the test's own, and the expansion's fixture ROM in that folder too.
    #[cfg(windows)]
    fn long_installation(units: usize) -> Laid {
        use gdl_fixtures::{InstallFixture, RuntimeFiles, long_root};

        use crate::compat::MIN_LAUNCHER;
        use crate::test_platform::this_platform;

        let base = tempfile::tempdir().unwrap();
        let dumps = folder_in(base.path(), DUMPS);
        let dump = write_n64_dump(&dumps);
        let root = long_root(&base.path().join("long"), units).unwrap();
        let runtime = RuntimeFiles::standard(this_platform().as_str(), MIN_LAUNCHER);
        InstallFixture::write(&root, runtime).unwrap();
        (base, root, dump)
    }

    #[cfg(windows)]
    #[test]
    fn a_root_past_the_cap_is_too_long() {
        use gdl_files::{MAX_INSTALL_ROOT_UTF16, root_utf16_len};

        let (_base, root, dump) = long_installation(MAX_INSTALL_ROOT_UTF16 + 1);
        assert_eq!(root_utf16_len(&root).unwrap(), MAX_INSTALL_ROOT_UTF16 + 1);
        let before = as_it_is(&root);
        match refused(installed(&root, Expansion::N64, &dump), "tooLong") {
            ExpansionError::TooLong { units } => assert_eq!(units, MAX_INSTALL_ROOT_UTF16 + 1),
            other => panic!("{other:?}"),
        }
        assert_eq!(as_it_is(&root), before);
    }

    /// How many UTF-16 units the longest path of an entry under `folder` takes.
    #[cfg(windows)]
    pub(in crate::expansions) fn deepest_utf16(folder: &Path) -> usize {
        use std::os::windows::ffi::OsStrExt;

        let mut deepest = 0;
        let mut folders = vec![folder.to_path_buf()];
        while let Some(folder) = folders.pop() {
            for entry in fs::read_dir(&folder).unwrap() {
                let path = entry.unwrap().path();
                deepest = deepest.max(path.as_os_str().encode_wide().count());
                if path.is_dir() {
                    folders.push(path);
                }
            }
        }
        deepest
    }

    /// The most UTF-16 units a path reaches on Windows without a verbatim prefix.
    #[cfg(windows)]
    pub(in crate::expansions) const MAX_PATH_UNITS: usize = 260;

    #[cfg(windows)]
    #[test]
    fn an_install_and_a_repair_work_under_a_180_unit_root() {
        use gdl_files::MAX_INSTALL_ROOT_UTF16;

        let (base, root, dump) = long_installation(MAX_INSTALL_ROOT_UTF16);
        let (tree, _) = n64_script_tree(&dump, base.path());
        let state = root.join(STATE_DIR);
        // How many UTF-16 units the longest path takes in the state folder's folder named with
        // `prefix`.
        let deepest_in = |prefix: &str| {
            let mut deepest = 0;
            for entry in fs::read_dir(&state).unwrap() {
                let path = entry.unwrap().path();
                let name = path.file_name().unwrap().to_string_lossy().into_owned();
                if name.starts_with(prefix) {
                    deepest = deepest.max(deepest_utf16(&path));
                }
            }
            deepest
        };
        // The staged tree, measured once it is extracted.
        let staged = Mutex::new(0);
        let measure_staged = || {
            *staged.lock().unwrap() = deepest_in("stage-n64-");
            Ok(())
        };
        let extracted = OnPass::new(FaultPoint::ExpansionStage, 1, &measure_staged);
        let done = installed_with(
            &root,
            Expansion::N64,
            &dump,
            &standing_in(&extracted, &FOLDERS),
        )
        .unwrap();
        assert_eq!(done.notices, []);
        // The staged paths reach past what a path without a verbatim prefix reaches.
        let deepest = *staged.lock().unwrap();
        assert!(deepest > MAX_PATH_UNITS, "{deepest}");
        assert_eq!(tree_entries(&tree_at(&root, Expansion::N64)), tree);
        assert_eq!(
            status(&root, Expansion::N64, &running()).state,
            ExpansionState::On
        );
        assert_eq!(leftovers(&root), Vec::<String>::new());
        // Repaired, its staged tree and the old one put aside reach as far, the old one measured
        // once it is aside.
        let retired = Mutex::new(0);
        let measure_retired = || {
            *retired.lock().unwrap() = deepest_in(N64_RETIRED_PREFIX);
            Ok(())
        };
        *staged.lock().unwrap() = 0;
        let extracted = OnPass::new(FaultPoint::ExpansionStage, 1, &measure_staged);
        let aside = OnPass::new(FaultPoint::ExpansionPublish, 1, &measure_retired);
        let faults = Faults(&[&extracted, &aside]);
        let done = repaired_with(
            &root,
            Expansion::N64,
            &dump,
            &standing_in(&faults, &FOLDERS),
        )
        .unwrap();
        assert_eq!(done.change, PlannedChange::Repair);
        assert_eq!(done.notices, []);
        for (what, deepest) in [("staged", &staged), ("retired", &retired)] {
            let deepest = *deepest.lock().unwrap();
            assert!(deepest > MAX_PATH_UNITS, "{what}: {deepest}");
        }
        assert_eq!(tree_entries(&tree_at(&root, Expansion::N64)), tree);
        assert_eq!(
            status(&root, Expansion::N64, &running()).state,
            ExpansionState::On
        );
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[cfg(windows)]
    #[test]
    fn the_job_keeps_the_system_awake() {
        use windows_sys::Win32::System::Power::{ES_CONTINUOUS, ES_SYSTEM_REQUIRED};

        use crate::platform;

        /// A progress that reads the thread's requests as the tree's writing begins.
        #[derive(Default)]
        struct Awake {
            state: Mutex<Option<u32>>,
        }

        impl Progress for Awake {
            fn phase(&self, phase: PhaseId) {
                if phase.0 == "unpack" {
                    *self.state.lock().unwrap() = Some(platform::execution_state());
                }
            }

            fn advance(&self, _: u64, _: u64, _: Option<&RelPath>) {}
        }

        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        let before = platform::execution_state();
        let awake = Awake::default();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &awake,
        };
        let settings = standing_in(&NoFaults, &FOLDERS);
        install_with(&root, Expansion::N64, &dump, &running(), &job, &settings).unwrap();
        assert_eq!(
            *awake.state.lock().unwrap(),
            Some(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)
        );
        assert_eq!(platform::execution_state(), before);
        // A repair, once the install let the system go, asks it again for its own run.
        *awake.state.lock().unwrap() = None;
        repair_with(&root, Expansion::N64, &dump, &running(), &job, &settings).unwrap();
        assert_eq!(
            *awake.state.lock().unwrap(),
            Some(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)
        );
        assert_eq!(platform::execution_state(), before);
    }

    /// The variable that makes a run of this test program install an expansion from the system's
    /// default error mode, in `fails_critical_errors_without_a_dialog`. Unset, as in a run of the
    /// tests, that part does nothing.
    #[cfg(windows)]
    const ERROR_MODE_CHILD: &str = "GDL_EXPANSION_INSTALL_ERROR_MODE_CHILD";

    /// The test that a child run of this program, started in the default error mode, runs alone.
    #[cfg(windows)]
    const INSTALLING_TEST: &str =
        "expansions::install::tests::installing_from_the_default_error_mode";

    /// The install is made in a child started in the system's default error mode, which shows
    /// critical errors, as a launcher started from Explorer is.
    #[cfg(windows)]
    #[test]
    fn fails_critical_errors_without_a_dialog() {
        crate::default_error_mode::run_in_default_error_mode(INSTALLING_TEST, ERROR_MODE_CHILD);
    }

    /// The child's part of `fails_critical_errors_without_a_dialog`.
    #[cfg(windows)]
    #[test]
    fn installing_from_the_default_error_mode() {
        use windows_sys::Win32::System::Diagnostics::Debug::SEM_FAILCRITICALERRORS;

        use crate::default_error_mode::{ERROR_MODE_CHECKED, started_in_default_error_mode};
        use crate::platform::error_mode;

        /// A progress that reads the process's error mode as the install's first phase begins,
        /// before the install looks at the folder.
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
        let dump = n64_dump(&root);
        let mode = Mode::default();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &mode,
        };
        let settings = standing_in(&NoFaults, &FOLDERS);
        install_with(&root, Expansion::N64, &dump, &running(), &job, &settings).unwrap();
        // Critical errors fail calls from before the install's first look on, and the rest of
        // the mode is as it was.
        let failing = started | SEM_FAILCRITICALERRORS;
        assert_eq!(*mode.at_phase.lock().unwrap(), Some(failing));
        assert_eq!(error_mode(), failing);
        // Removed before the exit, which runs no destructor.
        dir.close().unwrap();
        std::process::exit(ERROR_MODE_CHECKED);
    }

    /// The variable that makes a run of this test program repair an expansion from the system's
    /// default error mode, in `a_repair_fails_critical_errors_without_a_dialog`. Unset, as in a
    /// run of the tests, that part does nothing.
    #[cfg(windows)]
    const REPAIR_ERROR_MODE_CHILD: &str = "GDL_EXPANSION_REPAIR_ERROR_MODE_CHILD";

    /// The test that a child run of this program, started in the default error mode, runs alone
    /// to repair an expansion.
    #[cfg(windows)]
    const REPAIRING_TEST: &str =
        "expansions::install::tests::repairing_from_the_default_error_mode";

    /// The repair is made in a child started in the system's default error mode, as the install
    /// is in `fails_critical_errors_without_a_dialog`.
    #[cfg(windows)]
    #[test]
    fn a_repair_fails_critical_errors_without_a_dialog() {
        crate::default_error_mode::run_in_default_error_mode(
            REPAIRING_TEST,
            REPAIR_ERROR_MODE_CHILD,
        );
    }

    /// The child's part of `a_repair_fails_critical_errors_without_a_dialog`: the tree it repairs
    /// is laid out by hand, so that no job has run in the child before the repair.
    #[cfg(windows)]
    #[test]
    fn repairing_from_the_default_error_mode() {
        use windows_sys::Win32::System::Diagnostics::Debug::SEM_FAILCRITICALERRORS;

        use crate::default_error_mode::{ERROR_MODE_CHECKED, started_in_default_error_mode};
        use crate::platform::error_mode;

        /// A progress that reads the process's error mode as the repair's first phase begins.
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

        let Some(started) = started_in_default_error_mode(REPAIR_ERROR_MODE_CHILD) else {
            return;
        };
        let (dir, root) = installation();
        let dump = n64_dump(&root);
        lay_out(&root, Expansion::N64, TreeName::On);
        let mode = Mode::default();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &mode,
        };
        let settings = standing_in(&NoFaults, &FOLDERS);
        let done = repair_with(&root, Expansion::N64, &dump, &running(), &job, &settings).unwrap();
        assert_eq!(done.change, PlannedChange::Repair);
        let failing = started | SEM_FAILCRITICALERRORS;
        assert_eq!(*mode.at_phase.lock().unwrap(), Some(failing));
        assert_eq!(error_mode(), failing);
        // Removed before the exit, which runs no destructor.
        dir.close().unwrap();
        std::process::exit(ERROR_MODE_CHECKED);
    }
}
