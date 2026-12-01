//! Installing an expansion from the player's own dump into an installation the launcher made:
//! the folder judged under the installation's lock once whatever jobs were left in it are
//! recovered, the dump identified, read and held to the trust, the room measured, the tree and
//! its receipt staged in the launcher's state folder under a journal, and, once the game is
//! closed, each moved into the expansion's folder by a rename that never replaces anything, the
//! receipt last.

use std::path::Path;
use std::sync::{Mutex, PoisonError};

use gdl_extract::{
    Expansion, ExtractError, READ_CARTRIDGE, READ_DISC, Strictness, check_dreamcast,
};
use gdl_files::{Hold, Job, PhaseId, Progress, RelPath, no_links};
use gdl_release::{Platform, Version};

use super::judge::{Judged, judge_base, judge_change};
use super::plan::{
    PlannedChange, PlayersDump, available_bytes, extract_failure, needed_bytes, verified_by,
};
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
use crate::folder::{FolderError, InstallFolder, InstallLock, LockError, STATE_DIR};
use crate::hold::{HeldGame, HeldLock, game_closed_holding, lock_holding};
use crate::install::{Changes, PUBLISH, Unrecorded};
#[cfg(windows)]
use crate::platform;
use crate::recover::{RecoverError, recover_held};
use crate::update::{CHECK_INSTALLED, CLEANUP};

/// Installs `expansion` into the installation at `root` from the player's dump at `dump`, for the
/// launcher of version `running`, its progress and cancel taken from `job`. The system is kept
/// out of idle sleep while it runs, and on Windows set to fail a call that meets a critical error
/// rather than show a dialog. Each phase is told once, as it begins:
///
/// 1. `checkInstalled`: the installation's lock taken, held for while another job has it; under
///    it, whatever jobs were left in the folder recovered first, held for while the game runs
///    where a journal stands; then the folder judged as [`plan`](fn@super::plan) judges it: an
///    installation the launcher made and may change, at a path the game reaches files below, the
///    expansion's own journal readable, the launcher's names in the expansion's folder as the
///    change can take them, and on Unix the expansion's folder on the device of the launcher's
///    state. A name the launcher owns that stands there already is [`ExpansionError::Present`].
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
        judged_under_lock(root, expansion, running, job, settings).map_err(unchanged)?;
    if judged.change != PlannedChange::Add {
        return Err(unchanged(ExpansionError::Present));
    }
    job.progress.phase(match expansion {
        Expansion::N64 => READ_CARTRIDGE,
        Expansion::Dreamcast => READ_DISC,
    });
    let (mut checked, source) =
        read_dump(&judged, expansion, dump, job, settings).map_err(unchanged)?;
    let new = NewTree {
        expansion,
        change: ExpansionChange::Install,
        tree: judged.tree,
        source,
        verified: verified_by(expansion, &settings.trust),
        retire: &judged.retire,
        made_folder: !judged.folder_stands,
        running,
    };
    let state = judged.root.join(STATE_DIR);
    let mut staged = stage(&state, &mut checked, new, job, settings)?;
    // The dump's files are let go before anything moves.
    drop(checked);
    let swap = Swap::new(&judged.root, expansion, running, settings);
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

/// The installation at `root` judged for a change to `expansion` by the launcher of version
/// `running`, with the lock that holds it: the lock taken, held for while another job has it;
/// whatever jobs were left in the folder recovered under it, held for while the game runs where a
/// journal stands; then the folder judged as the change's plan judges it. A folder that holds no
/// state folder to lock is refused as the plan refuses it.
fn judged_under_lock(
    root: &Path,
    expansion: Expansion,
    running: &Version,
    job: &Job<'_>,
    settings: &ExpansionSettings<'_>,
) -> Result<(InstallLock, Judged), ExpansionError> {
    let folder = InstallFolder::at(root).map_err(|error| folder_refusal(root, running, error))?;
    let locked = |job: &Job<'_>| {
        lock_holding(&folder, job, settings.hold_poll).map_err(|held| match held {
            HeldLock::Lock(LockError::NoStateFolder { path }) => judge_base(root, running)
                .err()
                .unwrap_or(ExpansionError::Lock(LockError::NoStateFolder { path })),
            HeldLock::Lock(error) => ExpansionError::Lock(error),
            HeldLock::Cancelled => ExpansionError::Cancelled,
        })
    };
    let lock = locked(job)?;
    let (_recovered, lock) = recover_held(
        &folder,
        lock,
        running,
        &mut Unrecorded,
        job,
        &settings.recovery,
        false,
    )
    .map_err(recovery_refusal)?;
    let lock = match lock {
        Some(lock) => lock,
        // A fresh install its recovery took back gave its state folder up with the lock: what is
        // left is judged as any other folder is.
        None => locked(job)?,
    };
    let judged = judge_change(folder.root(), expansion, running, settings)?;
    Ok((lock, judged))
}

/// Reads the dump at `dump` for `expansion`, judged as `judged` says, and holds it to the trust
/// as an installation holds it, measuring the room its tree needs before any of its files is read
/// against fingerprints. Gives the dump checked, and what the receipt records of it.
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
    let needed = needed_bytes(tree_bytes);
    let available = available_bytes(&judged.root, settings)?;
    if needed > available {
        return Err(ExpansionError::Space { needed, available });
    }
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
fn game_closed(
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

/// The change's refusal of the folder at `root` for the launcher of version `running`, which
/// cannot hold an installation: a link on its path is refused as one, nothing there or something
/// other than a folder as the change's plan refuses it.
fn folder_refusal(root: &Path, running: &Version, error: FolderError) -> ExpansionError {
    match error {
        FolderError::Links { path } => ExpansionError::Links { path },
        FolderError::Absent { path } => {
            judge_base(root, running)
                .err()
                .unwrap_or(ExpansionError::io(
                    &path,
                    std::io::ErrorKind::NotFound.into(),
                ))
        }
        FolderError::NotDirectory { path } => {
            judge_base(root, running)
                .err()
                .unwrap_or(ExpansionError::io(
                    &path,
                    std::io::ErrorKind::NotADirectory.into(),
                ))
        }
        FolderError::Io { path, source } => ExpansionError::Io { path, source },
    }
}

/// The change's failure for what refused the recovery it runs first. What a change refuses for
/// itself too is the change's own: a lock refused, a game that could not be found closed, a
/// cancel while held, and a later or an older launcher; anything else is the recovery's.
fn recovery_refusal(error: RecoverError) -> ExpansionError {
    match error {
        RecoverError::Lock(error) => ExpansionError::Lock(error),
        RecoverError::Game(error) => ExpansionError::Game(error),
        RecoverError::Cancelled => ExpansionError::Cancelled,
        RecoverError::NewerLauncher => ExpansionError::NewerLauncher,
        RecoverError::OlderLauncher { running, installed } => {
            ExpansionError::OlderLauncher { running, installed }
        }
        other => ExpansionError::Recover(other),
    }
}

/// The change's failure for `error`, before it changed anything.
fn unchanged(error: ExpansionError) -> ExpansionFailure {
    ExpansionFailure {
        error,
        changes: Changes::None,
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
mod tests {
    use std::collections::BTreeMap;
    use std::fs;
    use std::io;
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
        DiscSet, Edc, EntryState, backdate, expansion_rom, link_folder, make_alpha_markers, map_at,
        pretty_json, set_game_code, snapshot, synthetic_iso, tree_entries,
    };
    use gdl_media::{DumpRefusal, N64Rom, Sha256Digest, US_DISC, identify};
    use serde_json::{Value, json};

    use super::install_with;
    use crate::catalog::{CopyPlace, GAME_ASSETS, LaunchRoots, legends_maps, levels_below};
    use crate::destination::{FolderChecks, no_legends_copies};
    use crate::expansions::journal::tests::running;
    use crate::expansions::plan::plan_with;
    use crate::expansions::settings::ExpansionSettings;
    use crate::expansions::status::tests::{install as lay_out, installation, receipt_at};
    use crate::expansions::tests::{test_trust, write_n64_dump};
    use crate::expansions::{
        EXPANSION_LAYOUT, EXPANSION_RECEIPT, EXTRACTED, EXTRACTED_OFF, ExpansionError,
        ExpansionFailure, ExpansionInstalled, ExpansionNotice, ExpansionReceipt, ExpansionSource,
        ExpansionState, MAX_EXPANSION_RECEIPT_LEN, PlannedChange, TreeName, VerifiedBy,
        journal_name, status,
    };
    use crate::faults::{FailAt, FaultPoint, FaultPoints, Faults, NoFaults, OnPass};
    use crate::folder::{InstallFolder, JOURNAL_DIR, LOCK_FILE, STATE_DIR};
    use crate::install::{Changes, PUBLISH};
    use crate::probe::GameUseError;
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
    const FOLDERS: FolderChecks<'static> = FolderChecks {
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
    fn standing_in<'a>(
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
    fn installed_with(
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
    fn installed(
        root: &Path,
        expansion: Expansion,
        dump: &Path,
    ) -> Result<ExpansionInstalled, ExpansionFailure> {
        installed_with(root, expansion, dump, &standing_in(&NoFaults, &FOLDERS))
    }

    /// The failure `result` gave, which must leave nothing changed and be of the rule `rule`.
    #[track_caller]
    fn refused(result: Result<ExpansionInstalled, ExpansionFailure>, rule: &str) -> ExpansionError {
        match result {
            Err(failure) => {
                assert_eq!(failure.error.rule(), rule, "{failure:?}");
                assert_eq!(failure.changes, Changes::None, "{failure:?}");
                failure.error
            }
            Ok(installed) => panic!("{installed:?}"),
        }
    }

    /// Makes the folder `name` in `dir` and gives its path.
    fn folder_in(dir: &Path, name: &str) -> PathBuf {
        let folder = dir.join(name);
        fs::create_dir(&folder).unwrap();
        folder
    }

    /// Writes the expansion's fixture ROM in the tests' folder of dumps beside the installation
    /// at `root`, and gives its path.
    fn n64_dump(root: &Path) -> PathBuf {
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
    fn quiet(cancel: &Cancel) -> Job<'_> {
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
    fn tree_at(root: &Path, expansion: Expansion) -> PathBuf {
        root.join(expansion.as_str()).join(EXTRACTED)
    }

    /// The names in the state folder of the installation at `root` that a change to an expansion
    /// makes and its cleanup removes: its stagings, its retired folders and its journals, with
    /// their pending files. In byte order.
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

    /// What the journal of `expansion` in the installation at `root` holds, when one stands.
    fn journal_at(root: &Path, expansion: Expansion) -> Option<Value> {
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
    struct AsItWas {
        outside: BTreeMap<PathBuf, EntryState>,
        state: BTreeMap<String, Option<String>>,
    }

    /// What the installation at `root` holds, as [`AsItWas`] keeps it.
    fn as_it_is(root: &Path) -> AsItWas {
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
    fn receipt_bytes(receipt: &ExpansionReceipt) -> Vec<u8> {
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
    struct Heard<'a> {
        told: Mutex<Vec<Told>>,
        on_hold: &'a (dyn Fn(Hold) + Sync),
    }

    /// What a job told its progress of its phases and holds.
    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    enum Told {
        Phase(&'static str),
        Held(Hold),
        Resumed,
    }

    impl<'a> Heard<'a> {
        fn new(on_hold: &'a (dyn Fn(Hold) + Sync)) -> Heard<'a> {
            Heard {
                told: Mutex::default(),
                on_hold,
            }
        }

        /// The phases told, in order.
        fn phases(&self) -> Vec<&'static str> {
            let told = self.told.lock().unwrap();
            told.iter()
                .filter_map(|told| match told {
                    Told::Phase(phase) => Some(*phase),
                    _ => None,
                })
                .collect()
        }

        /// The holds and their ends told, in order.
        fn holds(&self) -> Vec<Told> {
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
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        // The game runs until the player is told the install waits for it, and closes it then.
        let running_game = AtomicBool::new(true);
        let seen = Mutex::new(None);
        let close = |_: Hold| {
            let staged = journal_at(&root, Expansion::N64).map(|journal| journal["phase"].clone());
            *seen.lock().unwrap() = Some((staged, leftovers(&root).len()));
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
        let done = install_with(&root, Expansion::N64, &dump, &running(), &job, &settings);
        assert!(done.is_ok(), "{done:?}");
        assert_eq!(
            heard.holds(),
            [Told::Held(Hold::GameRunning), Told::Resumed]
        );
        // It held with everything staged under its journal, and nothing moved.
        assert_eq!(*seen.lock().unwrap(), Some((Some(json!("staged")), 2)));
        let phases = heard.phases();
        let publishing = phases.iter().position(|phase| *phase == PUBLISH.0).unwrap();
        assert_eq!(phases[publishing + 1..], [CLEANUP.0]);
        assert_eq!(
            status(&root, Expansion::N64, &running()).state,
            ExpansionState::On
        );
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
        // A receipted tree, on or off; a tree without a receipt; a receipt without a tree.
        type Layout = dyn Fn(&Path);
        let lay: [(&str, &Layout); 4] = [
            ("on", &|root| {
                lay_out(root, Expansion::N64, TreeName::On);
            }),
            ("off", &|root| {
                lay_out(root, Expansion::N64, TreeName::Off);
            }),
            ("a foreign tree", &|root| {
                lay_out(root, Expansion::N64, TreeName::On);
                fs::remove_file(receipt_at(root, Expansion::N64)).unwrap();
            }),
            ("a receipt alone", &|root| {
                lay_out(root, Expansion::N64, TreeName::On);
                fs::remove_dir_all(tree_at(root, Expansion::N64)).unwrap();
            }),
        ];
        for (what, lay) in lay {
            let (_dir, root) = installation();
            let dump = n64_dump(&root);
            lay(&root);
            let before = as_it_is(&root);
            let error = refused(installed(&root, Expansion::N64, &dump), "present");
            assert!(
                matches!(error, ExpansionError::Present),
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
    type Bytes = BTreeMap<PathBuf, (fs::FileType, u64, Option<[u8; 32]>)>;

    /// What [`as_it_is`] keeps, but every entry outside the state folder by its kind, length and
    /// bytes alone: what a change that put names into a folder that stood and took them out again
    /// leaves as it was, the folder's time of change aside.
    fn bytes_as_they_are(root: &Path) -> (Bytes, BTreeMap<String, Option<String>>) {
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
    struct Dumps {
        _dir: tempfile::TempDir,
        rom: PathBuf,
        sheet: PathBuf,
        disc_trust: Trust,
    }

    impl Dumps {
        fn new() -> Dumps {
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
        fn of(&self, expansion: Expansion) -> (&Path, Trust) {
            match expansion {
                Expansion::N64 => (&self.rom, test_trust()),
                Expansion::Dreamcast => (&self.sheet, self.disc_trust.clone()),
            }
        }
    }

    /// Installs `expansion` from `dumps` into a new installation, the expansion's folder standing
    /// with a player's file in it when `stood`, the `at`-th pass of `point` failing; and holds
    /// the install to have failed there leaving `changes`, its journal at `phase` as its rollback
    /// first passed, if one ran, and the installation as it was.
    fn fails_at(
        dumps: &Dumps,
        expansion: Expansion,
        stood: bool,
        (point, at): (FaultPoint, u32),
        changes: Changes,
        phase: Option<&str>,
    ) {
        let (_dir, root) = installation();
        if stood {
            let folder = folder_in(&root, expansion.as_str());
            fs::write(folder.join("notes.txt"), b"the player's").unwrap();
        }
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
        let case = format!("{expansion:?} at {point:?}:{at}, its folder standing: {stood}");
        match installed_with(&root, expansion, dump, &settings) {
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
        for expansion in Expansion::ALL {
            for (pass, changes, phase) in staged.into_iter().chain(made) {
                fails_at(&dumps, expansion, false, pass, changes, phase);
            }
        }
        for (pass, changes, phase) in staged.into_iter().chain(into) {
            fails_at(&dumps, Expansion::N64, true, pass, changes, phase);
        }
        // The receipt's move refused before it was made: the commit point is not reached.
        let (_dir, root) = installation();
        let before = as_it_is(&root);
        let receipt = receipt_at(&root, Expansion::N64);
        let refuse_receipt = |from: &Path, to: &Path| {
            if to == receipt {
                Err(io::Error::other("refused"))
            } else {
                rename_noreplace(from, to)
            }
        };
        let settings = ExpansionSettings {
            rename: &refuse_receipt,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let failure = installed_with(&root, Expansion::N64, &dumps.rom, &settings).unwrap_err();
        assert_eq!(failure.error.rule(), "io", "{failure:?}");
        assert_eq!(failure.changes, Changes::RolledBack);
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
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

    /// What a change that changes nothing leaves in the folder `dir`: every entry's kind, length
    /// and bytes, but the installation's lock, which any job makes.
    fn contents(dir: &Path) -> BTreeMap<PathBuf, (fs::FileType, u64, Option<[u8; 32]>)> {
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
        // Whatever refuses an install before it moves anything refuses its plan by the same rule,
        // and the folder and the dump beside it stay as they were.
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
        let cases: [(&str, &str, &dyn Fn() -> Laid, Trust); 11] = [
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
                "refused",
                &|| with_dump("disc.cdi", &cdi_image()),
                test_trust(),
            ),
            (
                "a synthetic ROM under the shipped trust",
                "hashMismatch",
                &|| with_dump("named.z64", &named_rom()),
                Trust::shipped(),
            ),
        ];
        for (what, rule, lay, trust) in cases {
            let (dir, root, dump) = lay();
            let settings = ExpansionSettings {
                trust,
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
            match planned {
                Err(error) => assert_eq!(error.rule(), rule, "{what}: the plan's {error:?}"),
                Ok(plan) => panic!("{what}: {plan:?}"),
            }
            let before = contents(dir.path());
            refused(
                installed_with(&root, Expansion::N64, &dump, &settings),
                rule,
            );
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
    fn deepest_utf16(folder: &Path) -> usize {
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
    const MAX_PATH_UNITS: usize = 260;

    #[cfg(windows)]
    #[test]
    fn an_install_works_under_a_180_unit_root() {
        use gdl_files::MAX_INSTALL_ROOT_UTF16;

        let (base, root, dump) = long_installation(MAX_INSTALL_ROOT_UTF16);
        let (tree, _) = n64_script_tree(&dump, base.path());
        let deepest = Mutex::new(0);
        let state = root.join(STATE_DIR);
        let measure = || {
            for entry in fs::read_dir(&state).unwrap() {
                let path = entry.unwrap().path();
                let name = path.file_name().unwrap().to_string_lossy().into_owned();
                if name.starts_with("stage-n64-") {
                    *deepest.lock().unwrap() = deepest_utf16(&path);
                }
            }
            Ok(())
        };
        let extracted = OnPass::new(FaultPoint::ExpansionStage, 1, &measure);
        let done = installed_with(
            &root,
            Expansion::N64,
            &dump,
            &standing_in(&extracted, &FOLDERS),
        )
        .unwrap();
        assert_eq!(done.notices, []);
        // The staged paths reach past what a path without a verbatim prefix reaches.
        let deepest = *deepest.lock().unwrap();
        assert!(deepest > MAX_PATH_UNITS, "{deepest}");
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
}
