//! Removing an expansion from an installation the launcher made, or where both of its trees stand
//! keeping the one the player chose and removing the other: the folder judged under the
//! installation's lock once whatever jobs were left in it are recovered, and, once the game is
//! closed, every name the change takes out of the expansion's folder moved into a retired folder
//! of the launcher's state under a journal, one at a time, and removed with that folder. A removal
//! takes every name the launcher owns that stands there; a discard takes the tree not kept alone,
//! and beside a receipt of the launcher's first reads the tree kept and records the read in it.
//! The player's saves, the game's files, the other expansion and every other name in the
//! expansion's folder stay as they stand; the expansion's folder goes only when a removal leaves
//! nothing in it.

use std::path::{Path, PathBuf};

use gdl_extract::Expansion;
use gdl_files::{Job, Staging};
use gdl_release::Version;

use super::check::{read_tree, record_check};
use super::install::{changes_left, game_closed, judged_under_lock, unchanged};
use super::journal::{ExpansionChange, ExpansionJournal, ExpansionPhase, JournalFile};
use super::judge::{Judged, Judging};
use super::names::{TreeName, retired_prefix};
use super::plan::ChangeRequest;
use super::recover::remove_emptied_folder;
use super::settings::ExpansionSettings;
use super::swap::Swap;
use super::{ExpansionError, ExpansionFailure, ExpansionNotice, ExpansionRemoved, REMOVE, VERIFY};
use crate::awake::keep_awake;
use crate::faults::FaultPoint;
use crate::folder::STATE_DIR;
use crate::install::Changes;
#[cfg(windows)]
use crate::platform;
use crate::update::{CHECK_INSTALLED, CLEANUP, remove_named};

/// Removes `expansion` from the installation at `root`, for the launcher of version `running`,
/// its progress and cancel taken from `job`. The system is kept out of idle sleep while it runs,
/// and on Windows set to fail a call that meets a critical error rather than show a dialog. Each
/// phase is told once, as it begins:
///
/// 1. `checkInstalled`: the installation's lock taken, held for while another job has it; under
///    it, whatever jobs were left in the folder recovered first, held for while the game runs
///    where a journal stands, an interrupted change to this expansion that the recovery left as
///    it stood refusing the removal as [`ExpansionError::Left`], one to the other expansion
///    refusing nothing; then the folder judged as [`plan_change`](fn@super::plan_change) judges a
///    removal: an installation the launcher made and may change, the expansion's own journal
///    readable, the launcher's names in the expansion's folder as the change can take them, one
///    of them at least standing, [`ExpansionError::Absent`] otherwise, and a tree only beside its
///    receipt, [`ExpansionError::Foreign`] otherwise, both trees removed together; on Unix the
///    expansion's folder on the device of the launcher's state; and neither the dump the receipt
///    remembers nor the game's save folder inside what the removal moves,
///    [`ExpansionError::PlayerFilesInside`] otherwise.
/// 2. `remove`: the game found closed at the installation's top, held for while it runs; a
///    retired folder made in the launcher's state, its own name synced there, and the journal
///    written as swapping, listing every name the removal moves; each of them moved into the
///    retired folder, the trees first and the receipt last, the last move being the one from
///    which the removal stands; the journal moved to committed.
/// 3. `cleanup`: the retired folder removed with what it holds, the expansion's folder removed
///    when nothing else is left in it, and the journal.
///
/// The removal can be cancelled only while it holds, for the lock or for the game, before it
/// changes anything: [`ExpansionError::Cancelled`], with [`Changes::None`]. A failure before the
/// first move removes the journal and the retired folder: [`Changes::None`]. A failure from the
/// first move until the last is made puts back every name moved, the last first, once the journal
/// records the removal rolling back, and the installation is as it was: [`Changes::RolledBack`].
/// What either leaves, with its journal, is the next start's, which finishes a removal whose
/// journal still records it swapping and takes back one whose journal records it rolling back:
/// [`Changes::Kept`]. Past the last move nothing fails the removal: what stops its cleanup is a
/// notice, [`ExpansionNotice::CleanupLeft`], with the journal kept for the next start.
pub fn remove(
    root: &Path,
    expansion: Expansion,
    running: &Version,
    job: &Job<'_>,
) -> Result<ExpansionRemoved, ExpansionFailure> {
    remove_with(root, expansion, running, job, &ExpansionSettings::shipped())
}

/// Removes the expansion as [`remove`] does, asking the world beyond the folder through
/// `settings`.
pub(crate) fn remove_with(
    root: &Path,
    expansion: Expansion,
    running: &Version,
    job: &Job<'_>,
    settings: &ExpansionSettings<'_>,
) -> Result<ExpansionRemoved, ExpansionFailure> {
    take_out(
        root,
        expansion,
        ChangeRequest::Remove,
        ExpansionChange::Remove,
        running,
        job,
        settings,
    )
}

/// Where both of `expansion`'s trees stand in the installation at `root`, keeps the tree `kept`
/// and removes the other, for the launcher of version `running`, its progress and cancel taken
/// from `job`, as [`remove`] removes an expansion, its phases and its failures told as that says,
/// but for what it takes out of the expansion's folder:
///
/// - the folder is judged as [`plan_change`](fn@super::plan_change) judges keeping a tree: the
///   tree `kept` must stand, [`ExpansionError::Absent`] otherwise, beside the other, which alone
///   goes, whatever the receipt beside them, which stays; where it stands alone nothing is to be
///   done, and the job ends at once, changing nothing and waiting for no game;
/// - neither the dump the receipt remembers nor the game's save folder may lie inside the tree
///   that goes, [`ExpansionError::PlayerFilesInside`] otherwise;
/// - beside a receipt of this launcher's, which cannot tell which of the two trees it was written
///   for, the tree kept is read first, in a `verify` phase between `checkInstalled` and `remove`,
///   as [`check`](fn@super::check) reads a tree, a tree it cannot read refused as
///   [`ExpansionError::Verify`]; and once the game is found closed, before anything is taken out,
///   that read is recorded in the receipt as a check records one, under a journal of its own,
///   so that the receipt is left to describe the tree kept as it was read: whole, or damaged, or
///   not holding the manifests it pins. The keep can be cancelled while it reads the tree and once
///   it has read it, as while it holds, a cancel changing nothing. A failure writing the receipt
///   is a check's, with what that leaves, and nothing is taken out; a failure from there on is the
///   discard's, its [`Changes`] telling what taking the other tree out left, and the check
///   recorded, which stands, goes with it as [`ExpansionFailure::checked`];
/// - its journal records a discard of that tree, whose one move is the one from which the change
///   stands; and the expansion's folder, where the tree kept stands, is never removed.
pub fn keep(
    root: &Path,
    expansion: Expansion,
    kept: TreeName,
    running: &Version,
    job: &Job<'_>,
) -> Result<ExpansionRemoved, ExpansionFailure> {
    keep_with(
        root,
        expansion,
        kept,
        running,
        job,
        &ExpansionSettings::shipped(),
    )
}

/// Keeps the tree as [`keep`] does, asking the world beyond the folder through `settings`.
pub(crate) fn keep_with(
    root: &Path,
    expansion: Expansion,
    kept: TreeName,
    running: &Version,
    job: &Job<'_>,
    settings: &ExpansionSettings<'_>,
) -> Result<ExpansionRemoved, ExpansionFailure> {
    take_out(
        root,
        expansion,
        ChangeRequest::Keep(kept),
        ExpansionChange::Discard,
        running,
        job,
        settings,
    )
}

/// Takes out of `expansion`'s folder what `request` asks, a removal or a discard, as [`remove`]
/// and [`keep`] say, its journal recording it as `change`.
fn take_out(
    root: &Path,
    expansion: Expansion,
    request: ChangeRequest,
    change: ExpansionChange,
    running: &Version,
    job: &Job<'_>,
    settings: &ExpansionSettings<'_>,
) -> Result<ExpansionRemoved, ExpansionFailure> {
    #[cfg(windows)]
    platform::fail_critical_errors();
    let _awake = keep_awake();
    job.progress.phase(CHECK_INSTALLED);
    let judging = Judging::Request(request);
    let (_lock, judged) =
        judged_under_lock(root, expansion, judging, running, job, settings).map_err(unchanged)?;
    // A removal always finds a name to take; a discard finds none where the tree kept stands
    // alone, which is as the player asked.
    if judged.retire.is_empty() {
        return Ok(ExpansionRemoved {
            expansion,
            retired: Vec::new(),
            kept: judged.kept,
            checked: None,
            notices: Vec::new(),
        });
    }
    // The receipt stays beside the tree kept, which it may not have been written for: that tree
    // is read first, so that the receipt is left to describe a tree the launcher has read.
    let read = if matches!(request, ChangeRequest::Keep(_)) && judged.keep_reads() {
        job.progress.phase(VERIFY);
        let report = read_tree(&judged, expansion, job, settings).map_err(unchanged)?;
        // Looked at once more, so that a cancel made once the tree was read changes nothing.
        job.cancel
            .check()
            .map_err(|_| unchanged(ExpansionError::Cancelled))?;
        Some(report)
    } else {
        None
    };
    job.progress.phase(REMOVE);
    game_closed(&judged.root, job, settings).map_err(unchanged)?;
    let checked = match read {
        Some(report) => Some(record_check(&judged, expansion, report, settings)?),
        None => None,
    };
    let swap = Swap::new(&judged.root, expansion, settings);
    let taken = begin(&judged, expansion, change, &swap, settings).and_then(|(journal, places)| {
        match retire_names(&swap, &places, journal.journal()) {
            Ok(()) => Ok((journal, places)),
            Err(error) => Err(put_back(&swap, error, journal)),
        }
    });
    let (mut journal, places) = match taken {
        Ok(taken) => taken,
        // A check recorded stands whatever stops the rest, and goes with the failure.
        Err(failure) => {
            return Err(ExpansionFailure {
                checked: checked.map(Box::new),
                ..failure
            });
        }
    };
    // The change stands from here on: its last move was made.
    let mut notices = Vec::new();
    let committed = swap
        .pass(FaultPoint::ExpansionRetire)
        .and_then(|()| journal.committed())
        .and_then(|()| swap.pass(FaultPoint::ExpansionCommit));
    let cleaned = committed.and_then(|()| {
        job.progress.phase(CLEANUP);
        clean_up(&swap, &places, &journal)
    });
    if let Err(error) = cleaned {
        notices.push(ExpansionNotice::CleanupLeft {
            detail: error.to_string().into(),
        });
    }
    Ok(ExpansionRemoved {
        expansion,
        retired: judged.retire.iter().map(|&name| name.to_owned()).collect(),
        kept: judged.kept,
        checked,
        notices,
    })
}

/// Where a removal or a discard moves the launcher's names from and to.
struct Places {
    /// The launcher's state folder.
    state: PathBuf,
    /// The expansion's folder.
    folder: PathBuf,
    /// The prefix of the expansion's retired folders.
    prefix: &'static str,
    /// The retired folder's name, as the journal names it.
    retired_name: String,
}

impl Places {
    /// The retired folder.
    fn retired(&self) -> PathBuf {
        self.state.join(&self.retired_name)
    }
}

/// Readies the removal or discard, as `change` names it, that `judged` found of `expansion`,
/// through the moves of `swap`: the installation's folder, the expansion's and the state folder
/// held to have no link on their paths; a retired folder made in the state folder with the
/// expansion's prefix, kept, and the state folder synced as `settings` sync one, so that the
/// retired folder's own name is on disk before the journal names it and anything is moved into
/// it; and the journal written as swapping, listing every name the change moves, then
/// [`FaultPoint::ExpansionCommit`] passed. Nothing has moved yet: whatever stops it removes what
/// it made, as [`abandoned`] does. Gives the journal and the places the change moves names
/// between.
fn begin(
    judged: &Judged,
    expansion: Expansion,
    change: ExpansionChange,
    swap: &Swap<'_>,
    settings: &ExpansionSettings<'_>,
) -> Result<(JournalFile, Places), ExpansionFailure> {
    let state = judged.root.join(STATE_DIR);
    let folder = judged.root.join(expansion.as_str());
    swap.hold_places().map_err(unchanged)?;
    let prefix = retired_prefix(expansion);
    let mut retired = Staging::create_in(&state, prefix)
        .map_err(|error| unchanged(ExpansionError::files(error)))?;
    // Kept: removed by its name, as the journal names it, whatever stops the change.
    retired.keep();
    let retired_name = retired.name().to_owned();
    drop(retired);
    // A rename puts on disk only the folders it changes: the retired folder's own name is put
    // there before the journal names it, so that a crash once names are in it cannot lose them.
    if let Err(error) = settings.sync_folder(&state) {
        let removed = remove_named(&state, prefix, &retired_name);
        return Err(ExpansionFailure {
            error,
            changes: changes_left(removed, Changes::None),
            checked: None,
        });
    }
    let written = ExpansionJournal {
        retired: Some(retired_name.clone()),
        ..ExpansionJournal::new(
            change,
            expansion,
            ExpansionPhase::Swapping,
            judged.retire.iter().map(|&name| name.to_owned()).collect(),
            Vec::new(),
        )
    };
    let journal = JournalFile::begin(&state, expansion, written)
        .map_err(|error| abandoned(error, &state, expansion, &retired_name))?;
    if let Err(error) = swap.pass(FaultPoint::ExpansionCommit) {
        return Err(abandoned(error, &state, expansion, &retired_name));
    }
    let places = Places {
        state,
        folder,
        prefix,
        retired_name,
    };
    Ok((journal, places))
}

/// The removal's or discard's failure for `error`, before its first move: its journal removed with
/// its pending file, or what a write of it that failed left, and then its retired folder
/// `retired`, which holds nothing, in the state folder `state`: [`Changes::None`]. The journal
/// goes first, so that no journal names a retired folder that is gone; one that stays leaves the
/// change it records for the next start to finish, and a retired folder that stays is swept:
/// [`Changes::Kept`].
fn abandoned(
    error: ExpansionError,
    state: &Path,
    expansion: Expansion,
    retired: &str,
) -> ExpansionFailure {
    let removed = JournalFile::remove_left(state, expansion)
        .and_then(|()| remove_named(state, retired_prefix(expansion), retired));
    ExpansionFailure {
        error,
        changes: changes_left(removed, Changes::None),
        checked: None,
    }
}

/// Moves each name the journal `journal` lists out of the expansion's folder into the retired
/// folder, in its order, through the moves of `swap` at `places`, passing
/// [`FaultPoint::ExpansionRetire`] after each move but the last, whose pass comes once the change
/// stands.
fn retire_names(
    swap: &Swap<'_>,
    places: &Places,
    journal: &ExpansionJournal,
) -> Result<(), ExpansionError> {
    let retired = places.retired();
    for (at, name) in journal.retire.iter().enumerate() {
        if at > 0 {
            swap.pass(FaultPoint::ExpansionRetire)?;
        }
        swap.checked_move(&places.folder.join(name), &retired.join(name))?;
    }
    Ok(())
}

/// The removal's or discard's failure for `error`, once its journal recorded it swapping and
/// before its last move: every name moved put back from the journal `journal`, the last first,
/// through the moves of `swap`, then the retired folder and the journal removed, and the
/// installation is as it was, [`Changes::RolledBack`]. A put-back that stops leaves what it has
/// not put back, with its journal, for the next start: [`Changes::Kept`].
fn put_back(swap: &Swap<'_>, error: ExpansionError, mut journal: JournalFile) -> ExpansionFailure {
    let changes = match swap.roll_back(&mut journal) {
        Ok(taken) if taken.kept.is_empty() => Changes::RolledBack,
        Ok(_) | Err(_) => Changes::Kept,
    };
    ExpansionFailure {
        error,
        changes,
        checked: None,
    }
}

/// Cleans up after a removal or a discard that stands, whose journal is `journal`, at `places`:
/// its retired folder removed with what it holds, then for a removal the expansion's folder while
/// it holds nothing, then the journal with its pending file, each followed by
/// [`FaultPoint::ExpansionCleanup`] through `swap`. The first failure stops it, what is left kept
/// with the journal for the next start.
fn clean_up(swap: &Swap<'_>, places: &Places, journal: &JournalFile) -> Result<(), ExpansionError> {
    remove_named(&places.state, places.prefix, &places.retired_name)
        .map_err(ExpansionError::files)?;
    swap.pass(FaultPoint::ExpansionCleanup)?;
    if journal.journal().change == ExpansionChange::Remove {
        remove_emptied_folder(&places.folder)?;
        swap.pass(FaultPoint::ExpansionCleanup)?;
    }
    journal.remove().map_err(ExpansionError::files)?;
    swap.pass(FaultPoint::ExpansionCleanup)
}

#[cfg(test)]
pub(super) mod tests {
    use std::collections::BTreeMap;
    use std::ffi::OsStr;
    use std::fs;
    use std::io;
    use std::path::{Path, PathBuf};
    use std::sync::Mutex;
    use std::sync::atomic::{AtomicBool, Ordering};

    use gdl_extract::{Expansion, verify_tree};
    use gdl_files::{
        Cancel, Hold, Job, MAX_JSON_LEN, PhaseId, Progress, RelPath, rename_noreplace,
    };
    use gdl_fixtures::{
        EntryState, backdate, link_folder, make_alpha_markers, pretty_json, snapshot, tree_entries,
    };
    use serde_json::{Value, json};
    use tempfile::TempDir;

    use super::{keep_with, remove_with};
    use crate::expansions::check::tests::{
        CHECKED_TEXT, LastAdvance, a_day_on, damage_a_listed_file,
    };
    use crate::expansions::guard::tests::{naming, write_settings};
    use crate::expansions::install::tests::{
        Dumps, FOLDERS, Heard, Told, UNREADABLE_JOURNAL, as_it_is, bytes_as_they_are, contents,
        folder_in, installed, installed_with, journal_at, leftovers, n64_dump, names_in, quiet,
        receipt_bytes, recovered_at, refused, standing_in, tree_at,
    };
    use crate::expansions::journal::tests::{LEFT_BY_OTHER_JOBS, running, write_journal};
    use crate::expansions::plan::plan_change_with;
    use crate::expansions::settings::ExpansionSettings;
    use crate::expansions::status::tests::{
        install as lay_out, installation, installation_of, receipt_at,
    };
    use crate::expansions::{
        ChangeRequest, EXPANSION_RECEIPT, EXTRACTED, EXTRACTED_OFF, ExpansionError,
        ExpansionFailure, ExpansionNotice, ExpansionReceipt, ExpansionRemoved, ExpansionState,
        PlayerFiles, REMOVE, StatusReason, TreeName, VERIFY, retired_prefix, status,
    };
    use crate::faults::{FailAt, FaultPoint, Faults, NoFaults, OnPass};
    use crate::folder::{LOCK_FILE, STATE_DIR};
    use crate::install::{CONFIG_FOLDER, Changes, SAVES_FOLDER};
    use crate::probe::GameUseError;
    use crate::recover::ExpansionRecovery;
    use crate::update::{CHECK_INSTALLED, CLEANUP};

    /// Removes `expansion` from the installation at `root`, asking the world through `settings`,
    /// with a job nothing cancels and nobody follows.
    fn removed_with(
        root: &Path,
        expansion: Expansion,
        settings: &ExpansionSettings<'_>,
    ) -> Result<ExpansionRemoved, ExpansionFailure> {
        let cancel = Cancel::default();
        remove_with(root, expansion, &running(), &quiet(&cancel), settings)
    }

    /// Removes as [`removed_with`] does, with the world as the tests give it.
    fn removed(root: &Path, expansion: Expansion) -> Result<ExpansionRemoved, ExpansionFailure> {
        removed_with(root, expansion, &standing_in(&NoFaults, &FOLDERS))
    }

    /// Keeps `expansion`'s tree `kept` in the installation at `root` and removes the other,
    /// asking the world through `settings`, with a job nothing cancels and nobody follows.
    fn discarded_with(
        root: &Path,
        expansion: Expansion,
        kept: TreeName,
        settings: &ExpansionSettings<'_>,
    ) -> Result<ExpansionRemoved, ExpansionFailure> {
        let cancel = Cancel::default();
        keep_with(root, expansion, kept, &running(), &quiet(&cancel), settings)
    }

    /// Keeps the tree as [`discarded_with`] does, with the world as the tests give it.
    fn discarded(
        root: &Path,
        expansion: Expansion,
        kept: TreeName,
    ) -> Result<ExpansionRemoved, ExpansionFailure> {
        discarded_with(root, expansion, kept, &standing_in(&NoFaults, &FOLDERS))
    }

    /// Makes the removal or the discard `request` asks of `expansion` in the installation at
    /// `root`, with `job`, asking the world through `settings`.
    fn made_with(
        root: &Path,
        expansion: Expansion,
        request: ChangeRequest,
        job: &Job<'_>,
        settings: &ExpansionSettings<'_>,
    ) -> Result<ExpansionRemoved, ExpansionFailure> {
        match request {
            ChangeRequest::Remove => remove_with(root, expansion, &running(), job, settings),
            ChangeRequest::Keep(kept) => {
                keep_with(root, expansion, kept, &running(), job, settings)
            }
            other => panic!("{other:?} takes nothing out of the expansion's folder"),
        }
    }

    /// Lays out both of `expansion`'s trees beside its receipt in the installation at `root`.
    fn conflict(root: &Path, expansion: Expansion) {
        lay_out(root, expansion, TreeName::On);
        lay_out(root, expansion, TreeName::Off);
    }

    /// Lays out the N64 expansion's tree that is on beside its receipt in the installation at
    /// `root`: what a removal takes.
    fn lay_on(root: &Path) {
        lay_out(root, Expansion::N64, TreeName::On);
    }

    /// Lays out both of the N64 expansion's trees by hand in the installation at `root`, with no
    /// receipt beside them: what a discard resolves without reading the tree it keeps, which it
    /// leaves without a receipt of the launcher's.
    fn lay_both(root: &Path) {
        conflict(root, Expansion::N64);
        fs::remove_file(receipt_at(root, Expansion::N64)).unwrap();
    }

    /// Installs the N64 expansion into the installation at `root` from the expansion's fixture
    /// ROM, and copies its tree whole to the name of the tree that is off, as a player copies one
    /// by hand: both trees, beside a receipt of the launcher's that cannot tell which of them it
    /// was written for. Gives that receipt.
    fn lay_copied(root: &Path) -> ExpansionReceipt {
        let receipt = installed(root, Expansion::N64, &n64_dump(root))
            .unwrap()
            .receipt;
        let folder = root.join(Expansion::N64.as_str());
        copy_tree(&folder.join(EXTRACTED), &folder.join(EXTRACTED_OFF));
        receipt
    }

    /// Every entry of the expansion's folder at `folder`, each with its time of change, but the
    /// folder's own and those of the tree `gone`: what a discard of that tree leaves as it was.
    fn all_but(folder: &Path, gone: TreeName) -> BTreeMap<PathBuf, EntryState> {
        snapshot(folder)
            .unwrap()
            .into_iter()
            .filter(|(path, _)| !path.as_os_str().is_empty() && !path.starts_with(gone.as_str()))
            .collect()
    }

    /// A move that refuses to put the N64 expansion's `name` aside into a retired folder, without
    /// making it, and makes every other move as the launcher makes it.
    pub(in crate::expansions) fn refusing_to_retire(
        name: &'static str,
    ) -> impl Fn(&Path, &Path) -> io::Result<()> {
        move |from, to| {
            let aside = to.file_name() == Some(OsStr::new(name))
                && to.parent().and_then(Path::file_name).is_some_and(|folder| {
                    let folder = folder.to_string_lossy();
                    folder.starts_with(retired_prefix(Expansion::N64))
                });
            if aside {
                Err(io::Error::other("refused"))
            } else {
                rename_noreplace(from, to)
            }
        }
    }

    /// Copies the folder at `from`, with every folder and file below it, to `to`, which must not
    /// stand: a tree copied by hand, as a player copies one beside another.
    pub(in crate::expansions) fn copy_tree(from: &Path, to: &Path) {
        fs::create_dir(to).unwrap();
        for entry in fs::read_dir(from).unwrap() {
            let entry = entry.unwrap();
            let target = to.join(entry.file_name());
            if entry.file_type().unwrap().is_dir() {
                copy_tree(&entry.path(), &target);
            } else {
                fs::copy(entry.path(), &target).unwrap();
            }
        }
    }

    /// Makes the receipt in the expansion's folder `folder` remember the dump at `dump`.
    fn remembering(folder: &Path, dump: &Path) {
        let path = folder.join(EXPANSION_RECEIPT);
        let mut receipt: Value = serde_json::from_slice(&fs::read(&path).unwrap()).unwrap();
        receipt["source"]["path"] = json!(dump.to_str().unwrap());
        fs::write(&path, pretty_json(&receipt)).unwrap();
    }

    /// Makes the receipt in the expansion's folder `folder` one a later launcher wrote.
    pub(in crate::expansions) fn newer_receipt(folder: &Path) {
        let path = folder.join(EXPANSION_RECEIPT);
        let mut receipt: Value = serde_json::from_slice(&fs::read(&path).unwrap()).unwrap();
        receipt["minLauncher"] = json!("9.0.0");
        fs::write(&path, pretty_json(&receipt)).unwrap();
    }

    /// Puts, in place of the tree `tree` in the N64 expansion's folder `folder`, a link to a folder
    /// beside the installation.
    pub(in crate::expansions) fn link_at(folder: &Path, tree: &str) {
        fs::remove_dir_all(folder.join(tree)).unwrap();
        let elsewhere = folder.parent().unwrap().parent().unwrap().join("elsewhere");
        fs::create_dir(&elsewhere).unwrap();
        link_folder(&folder.join(tree), &elsewhere).unwrap();
    }

    /// Makes the game's settings in the installation the N64 expansion's folder `folder` lies in
    /// name a save folder inside its tree `tree`.
    pub(in crate::expansions) fn saves_inside(folder: &Path, tree: &str) {
        write_settings(
            folder.parent().unwrap(),
            &naming(&format!("n64/{tree}/saves")),
        );
    }

    /// Makes the game's settings in the installation the expansion's folder `folder` lies in
    /// longer than they may be read.
    pub(in crate::expansions) fn settings_unread(folder: &Path) {
        let past = usize::try_from(MAX_JSON_LEN).unwrap() + 1;
        write_settings(folder.parent().unwrap(), &vec![b' '; past]);
    }

    /// Keeps a dump inside the tree `tree` of the expansion's folder `folder`, which its receipt
    /// remembers.
    pub(in crate::expansions) fn dump_inside(folder: &Path, tree: &str) {
        let inside = folder.join(tree).join("legends.z64");
        fs::write(&inside, b"a dump").unwrap();
        remembering(folder, &inside);
    }

    /// Every entry of the installation at `root` outside the launcher's state and `expansion`'s
    /// folder, each with its time of change.
    pub(in crate::expansions) fn outside(
        root: &Path,
        expansion: Expansion,
    ) -> BTreeMap<PathBuf, EntryState> {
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

    #[test]
    fn a_removal_takes_the_owned_names_alone() {
        let (_dir, root) = installation();
        lay_out(&root, Expansion::N64, TreeName::On);
        let folder = root.join("n64");
        let notes = folder.join("notes.txt");
        fs::write(&notes, b"the player's").unwrap();
        // What the journal lists as the first move is next.
        let seen = Mutex::new(None);
        let look = || {
            *seen.lock().unwrap() = journal_at(&root, Expansion::N64);
            Ok(())
        };
        let swapping = OnPass::new(FaultPoint::ExpansionCommit, 1, &look);
        let done = removed_with(&root, Expansion::N64, &standing_in(&swapping, &FOLDERS)).unwrap();
        assert_eq!(done.expansion, Expansion::N64);
        assert_eq!(done.retired, [EXTRACTED, EXPANSION_RECEIPT]);
        assert_eq!(done.kept, ["notes.txt"]);
        assert_eq!(done.notices, []);
        let journal = seen.lock().unwrap().take().unwrap();
        assert_eq!(journal["phase"], json!("swapping"));
        assert_eq!(journal["change"], json!("remove"));
        assert_eq!(journal["platform"], json!("n64"));
        assert_eq!(journal["retire"], json!([EXTRACTED, EXPANSION_RECEIPT]));
        assert_eq!(journal["publish"], json!([]));
        assert_eq!(journal["madeFolder"], json!(false));
        assert_eq!(journal.get("staging"), None);
        assert_eq!(journal.get("receipt"), None);
        let retired = journal["retired"].as_str().unwrap();
        assert!(
            retired.starts_with(retired_prefix(Expansion::N64)),
            "{retired}"
        );
        // The player's file stays, and so does the folder it is in.
        assert_eq!(names_in(&folder), ["notes.txt"]);
        assert_eq!(fs::read(&notes).unwrap(), b"the player's");
        assert_eq!(leftovers(&root), Vec::<String>::new());
        assert_eq!(
            status(&root, Expansion::N64, &running()).state,
            ExpansionState::Absent
        );
        // With nothing beside the launcher's names, the folder goes with them: here a tree that
        // is off.
        lay_out(&root, Expansion::Dreamcast, TreeName::Off);
        let done = removed(&root, Expansion::Dreamcast).unwrap();
        assert_eq!(done.retired, [EXTRACTED_OFF, EXPANSION_RECEIPT]);
        assert_eq!(done.kept, Vec::<String>::new());
        assert!(!root.join("dreamcast").exists());
        assert_eq!(leftovers(&root), Vec::<String>::new());
        assert_eq!(
            status(&root, Expansion::Dreamcast, &running()).state,
            ExpansionState::Absent
        );
    }

    #[test]
    fn a_removal_leaves_saves_untouched() {
        let (_dir, root) = installation();
        lay_out(&root, Expansion::N64, TreeName::On);
        lay_out(&root, Expansion::Dreamcast, TreeName::On);
        // The player's saves, in the folder the game's settings name.
        fs::write(
            root.join(SAVES_FOLDER).join("hero.json"),
            b"{\"level\": 12}",
        )
        .unwrap();
        write_settings(&root, &naming(SAVES_FOLDER));
        backdate(&root).unwrap();
        let before = outside(&root, Expansion::N64);
        let state_before = as_it_is(&root).state;
        let player_folders = |root: &Path| {
            (
                snapshot(&root.join(SAVES_FOLDER)).unwrap(),
                snapshot(&root.join(CONFIG_FOLDER)).unwrap(),
            )
        };
        let saves_before = player_folders(&root);
        removed(&root, Expansion::N64).unwrap();
        assert_eq!(player_folders(&root), saves_before);
        // The game's files, the disc's, the runtime and the other expansion stand as they were,
        // each to its time of change; so does the launcher's state, but for the lock.
        assert_eq!(outside(&root, Expansion::N64), before);
        assert_eq!(as_it_is(&root).state, state_before);
        assert!(!root.join("n64").exists());
        assert_eq!(
            status(&root, Expansion::Dreamcast, &running()).state,
            ExpansionState::On
        );
    }

    #[test]
    fn a_conflict_or_a_receipt_alone_is_removed_whole() {
        // Both trees beside the receipt; the receipt alone; a receipt that cannot be read beside
        // its tree.
        type Layout = dyn Fn(&Path);
        let lay: [(&Layout, &[&str]); 3] = [
            (
                &|root| {
                    lay_out(root, Expansion::N64, TreeName::On);
                    lay_out(root, Expansion::N64, TreeName::Off);
                },
                &[EXTRACTED, EXTRACTED_OFF, EXPANSION_RECEIPT],
            ),
            (
                &|root| {
                    lay_out(root, Expansion::N64, TreeName::On);
                    fs::remove_dir_all(tree_at(root, Expansion::N64)).unwrap();
                },
                &[EXPANSION_RECEIPT],
            ),
            (
                &|root| {
                    lay_out(root, Expansion::N64, TreeName::On);
                    fs::write(receipt_at(root, Expansion::N64), b"not json").unwrap();
                },
                &[EXTRACTED, EXPANSION_RECEIPT],
            ),
        ];
        for (lay, retired) in lay {
            let (_dir, root) = installation();
            lay(&root);
            let done = removed(&root, Expansion::N64).unwrap();
            assert_eq!(done.retired, retired);
            assert_eq!(done.notices, []);
            assert!(!root.join("n64").exists(), "{retired:?}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{retired:?}");
        }
    }

    #[test]
    fn a_removal_of_a_foreign_tree_is_refused() {
        // A tree the launcher wrote no receipt for, or two.
        for both in [false, true] {
            let (_dir, root) = installation();
            lay_out(&root, Expansion::N64, TreeName::On);
            fs::remove_file(receipt_at(&root, Expansion::N64)).unwrap();
            if both {
                fs::create_dir(root.join("n64").join(EXTRACTED_OFF)).unwrap();
            }
            let before = as_it_is(&root);
            let error = refused(removed(&root, Expansion::N64), "foreign");
            let tree = root.join("n64").join(EXTRACTED);
            assert!(
                matches!(&error, ExpansionError::Foreign { path } if *path == tree),
                "{error:?}"
            );
            assert_eq!(as_it_is(&root), before, "both {both}");
        }
    }

    #[test]
    fn a_removal_of_nothing_is_absent() {
        // No folder of the expansion's, or one that holds none of the launcher's names.
        let (_dir, root) = installation();
        for with_folder in [false, true] {
            if with_folder {
                let folder = folder_in(&root, "n64");
                fs::write(folder.join("notes.txt"), b"the player's").unwrap();
            }
            let before = as_it_is(&root);
            let error = refused(removed(&root, Expansion::N64), "absent");
            let folder = root.join("n64");
            assert!(
                matches!(&error, ExpansionError::Absent { path } if *path == folder),
                "{error:?}"
            );
            assert_eq!(as_it_is(&root), before, "with its folder {with_folder}");
        }
    }

    #[test]
    fn a_removal_with_saves_inside_is_refused() {
        let (_dir, root) = installation();
        lay_out(&root, Expansion::N64, TreeName::On);
        let tree = tree_at(&root, Expansion::N64);
        write_settings(&root, &naming("n64/extracted/saves"));
        let before = as_it_is(&root);
        match refused(removed(&root, Expansion::N64), "savesInside") {
            ExpansionError::PlayerFilesInside { what, path } => {
                assert_eq!((what, path), (PlayerFiles::Saves, tree.join("saves")));
            }
            other => panic!("{other:?}"),
        }
        assert_eq!(as_it_is(&root), before);
        // The dump the receipt remembers, kept inside the tree, refuses it as well.
        write_settings(&root, &naming(SAVES_FOLDER));
        let inside = tree.join("legends.z64");
        fs::write(&inside, b"a dump").unwrap();
        remembering(&root.join("n64"), &inside);
        let before = as_it_is(&root);
        match refused(removed(&root, Expansion::N64), "dumpInside") {
            ExpansionError::PlayerFilesInside { what, path } => {
                assert_eq!((what, path), (PlayerFiles::Dump, inside));
            }
            other => panic!("{other:?}"),
        }
        assert_eq!(as_it_is(&root), before);
    }

    #[test]
    fn removal_and_install_round_trip() {
        let (_dir, root) = installation();
        let dump = n64_dump(&root);
        let state_before = as_it_is(&root).state;
        installed(&root, Expansion::N64, &dump).unwrap();
        let first = tree_entries(&root.join("n64"));
        let done = removed(&root, Expansion::N64).unwrap();
        assert_eq!(done.retired, [EXTRACTED, EXPANSION_RECEIPT]);
        assert!(!root.join("n64").exists());
        // The launcher's state is as the base installation left it, but for the lock.
        assert_eq!(as_it_is(&root).state, state_before);
        // Installed again, the tree and its receipt are as the first install wrote them, the
        // receipt's times among it, by the tests' clock.
        installed(&root, Expansion::N64, &dump).unwrap();
        assert_eq!(tree_entries(&root.join("n64")), first);
        assert_eq!(
            status(&root, Expansion::N64, &running()).state,
            ExpansionState::On
        );
    }

    #[test]
    fn a_failure_before_the_last_move_takes_the_removal_back() {
        // Before the first move the journal and the retired folder go, and nothing changed; once
        // a name moved, it is put back, the journal moved to rolling back first.
        let cases = [
            ((FaultPoint::ExpansionCommit, 1), Changes::None, None),
            (
                (FaultPoint::ExpansionRetire, 1),
                Changes::RolledBack,
                Some("rollingBack"),
            ),
        ];
        for ((point, at), changes, phase) in cases {
            let case = format!("{point:?}:{at}");
            let (_dir, root) = installation();
            lay_out(&root, Expansion::N64, TreeName::On);
            let exactly = as_it_is(&root);
            let before = bytes_as_they_are(&root);
            let seen = Mutex::new(None);
            let look = || {
                *seen.lock().unwrap() =
                    journal_at(&root, Expansion::N64).map(|journal| journal["phase"].clone());
                Ok(())
            };
            let fail = FailAt::new(point, at);
            let first = OnPass::new(FaultPoint::ExpansionRollback, 1, &look);
            let faults = Faults(&[&fail, &first]);
            let failure =
                removed_with(&root, Expansion::N64, &standing_in(&faults, &FOLDERS)).unwrap_err();
            assert_eq!(failure.error.rule(), "io", "{case}: {failure:?}");
            assert_eq!(failure.changes, changes, "{case}");
            assert_eq!(
                *seen.lock().unwrap(),
                phase.map(|phase| json!(phase)),
                "{case}"
            );
            assert_eq!(bytes_as_they_are(&root), before, "{case}");
            if changes == Changes::None {
                assert_eq!(as_it_is(&root), exactly, "{case}");
            }
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{case}");
            assert_eq!(
                status(&root, Expansion::N64, &running()).state,
                ExpansionState::On,
                "{case}"
            );
        }
    }

    #[test]
    fn a_failure_past_the_last_move_leaves_the_cleanup_to_the_next_start() {
        // Once its last name is aside the removal stands: a failure after it is told, the
        // journal kept at the phase the next start finishes it from.
        let cases = [
            (
                (FaultPoint::ExpansionRetire, 2),
                Some("swapping"),
                ExpansionRecovery::Finished,
            ),
            (
                (FaultPoint::ExpansionCommit, 2),
                Some("committed"),
                ExpansionRecovery::CleanedUp,
            ),
            (
                (FaultPoint::ExpansionCleanup, 1),
                Some("committed"),
                ExpansionRecovery::CleanedUp,
            ),
            (
                (FaultPoint::ExpansionCleanup, 2),
                Some("committed"),
                ExpansionRecovery::CleanedUp,
            ),
            (
                (FaultPoint::ExpansionCleanup, 3),
                None,
                ExpansionRecovery::Nothing,
            ),
        ];
        for ((point, at), phase, recovery) in cases {
            let case = format!("{point:?}:{at}");
            let (_dir, root) = installation();
            lay_out(&root, Expansion::N64, TreeName::On);
            let fail = FailAt::new(point, at);
            let done = removed_with(&root, Expansion::N64, &standing_in(&fail, &FOLDERS))
                .unwrap_or_else(|failure| panic!("{case}: {failure:?}"));
            assert!(
                matches!(
                    done.notices.as_slice(),
                    [ExpansionNotice::CleanupLeft { .. }]
                ),
                "{case}: {:?}",
                done.notices
            );
            let journal = journal_at(&root, Expansion::N64);
            assert_eq!(
                journal.map(|journal| journal["phase"].clone()),
                phase.map(|phase| json!(phase)),
                "{case}"
            );
            assert!(!tree_at(&root, Expansion::N64).exists(), "{case}");
            assert!(!receipt_at(&root, Expansion::N64).exists(), "{case}");
            assert_eq!(recovered_at(&root).n64, recovery, "{case}");
            assert!(!root.join("n64").exists(), "{case}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{case}");
        }
    }

    #[test]
    fn a_failed_move_puts_the_names_back() {
        let (_dir, root) = installation();
        lay_out(&root, Expansion::N64, TreeName::On);
        let before = bytes_as_they_are(&root);
        let refusing = refusing_to_retire(EXPANSION_RECEIPT);
        let settings = ExpansionSettings {
            rename: &refusing,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let failure = removed_with(&root, Expansion::N64, &settings).unwrap_err();
        assert_eq!(failure.error.rule(), "io", "{failure:?}");
        assert_eq!(failure.changes, Changes::RolledBack);
        // The tree is whole where it was, beside its receipt.
        assert_eq!(bytes_as_they_are(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
        assert_eq!(
            status(&root, Expansion::N64, &running()).state,
            ExpansionState::On
        );
    }

    #[test]
    fn a_failure_putting_them_back_keeps_rolling_back() {
        let (_dir, root) = installation();
        lay_out(&root, Expansion::N64, TreeName::On);
        let before = bytes_as_they_are(&root);
        let stop = FailAt::new(FaultPoint::ExpansionRollback, 1);
        let refusing = refusing_to_retire(EXPANSION_RECEIPT);
        let settings = ExpansionSettings {
            rename: &refusing,
            ..standing_in(&stop, &FOLDERS)
        };
        let failure = removed_with(&root, Expansion::N64, &settings).unwrap_err();
        assert_eq!(failure.error.rule(), "io", "{failure:?}");
        assert_eq!(failure.changes, Changes::Kept);
        let journal = journal_at(&root, Expansion::N64).unwrap();
        assert_eq!(journal["phase"], json!("rollingBack"));
        // The next start takes the rest back.
        assert_eq!(
            recovered_at(&root).n64,
            ExpansionRecovery::RolledBack { kept: Vec::new() }
        );
        assert_eq!(bytes_as_they_are(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[cfg(windows)]
    #[test]
    fn a_removal_held_by_another_programs_file_is_in_use() {
        use gdl_extract::N64_MANIFEST;

        let (_dir, root) = installation();
        lay_out(&root, Expansion::N64, TreeName::On);
        let before = bytes_as_they_are(&root);
        let tree = tree_at(&root, Expansion::N64);
        // Held open, with the sharing the standard library opens every file with, for longer than
        // a move waits for a scanner.
        let held = fs::File::open(tree.join(N64_MANIFEST)).unwrap();
        let failure = removed(&root, Expansion::N64).unwrap_err();
        drop(held);
        match &failure.error {
            ExpansionError::InUse { path } => assert_eq!(*path, tree),
            other => panic!("{other:?}"),
        }
        assert_eq!(failure.error.rule(), "inUse");
        assert_eq!(failure.changes, Changes::RolledBack);
        assert_eq!(bytes_as_they_are(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn the_game_running_holds_the_removal() {
        held_while_the_game_runs(ChangeRequest::Remove, lay_on, ExpansionState::Absent);
    }

    #[test]
    fn the_game_running_holds_a_discard() {
        // Beside the launcher's receipt, which the discard rewrites once the tree kept is read:
        // the hold comes before that write too.
        held_while_the_game_runs(
            ChangeRequest::Keep(TreeName::On),
            |root| {
                lay_copied(root);
            },
            ExpansionState::On,
        );
    }

    /// Holds the change `request` asks of the N64 expansion, in an installation where `lay` laid
    /// out what it needs, to hold while the game runs, which closes once the player is told the
    /// change waits for it: the change holds before it writes a journal, with nothing moved or
    /// written, and then stands, leaving the expansion `after`. A discard reads the tree it keeps
    /// before it holds.
    fn held_while_the_game_runs(request: ChangeRequest, lay: fn(&Path), after: ExpansionState) {
        let (_dir, root) = installation();
        lay(&root);
        let folder_before = snapshot(&root.join("n64")).unwrap();
        // The game runs until the player is told the change waits for it, and closes it then.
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
        let done = made_with(&root, Expansion::N64, request, &job, &settings);
        assert!(done.is_ok(), "{done:?}");
        assert_eq!(
            heard.holds(),
            [Told::Held(Hold::GameRunning), Told::Resumed]
        );
        // It held before it wrote a journal, with nothing moved or written.
        assert_eq!(
            *seen.lock().unwrap(),
            Some((Vec::<String>::new(), folder_before))
        );
        let phases = match request {
            ChangeRequest::Keep(_) => vec![CHECK_INSTALLED.0, VERIFY.0, REMOVE.0, CLEANUP.0],
            _ => vec![CHECK_INSTALLED.0, REMOVE.0, CLEANUP.0],
        };
        assert_eq!(heard.phases(), phases);
        assert_eq!(status(&root, Expansion::N64, &running()).state, after);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn keeping_one_tree_removes_the_other() {
        let dumps = Dumps::new();
        for (expansion, kept, state) in [
            (Expansion::N64, TreeName::On, ExpansionState::On),
            (Expansion::Dreamcast, TreeName::Off, ExpansionState::Off),
        ] {
            let case = format!("{expansion:?} keeping {kept:?}");
            let (_dir, root) = installation();
            // The launcher's tree, and a whole copy of it beside it under the other name.
            let (dump, trust) = dumps.of(expansion);
            let laid = ExpansionSettings {
                trust: trust.clone(),
                ..standing_in(&NoFaults, &FOLDERS)
            };
            let installed = installed_with(&root, expansion, dump, &laid)
                .unwrap()
                .receipt;
            let folder = root.join(expansion.as_str());
            copy_tree(&folder.join(EXTRACTED), &folder.join(EXTRACTED_OFF));
            fs::write(folder.join("notes.txt"), b"the player's").unwrap();
            let gone = kept.other();
            let receipt = PathBuf::from(EXPANSION_RECEIPT);
            let as_kept = |folder: &Path| {
                let mut kept = all_but(folder, gone);
                kept.remove(&receipt);
                kept
            };
            let before = (as_kept(&folder), outside(&root, expansion));
            // What the journal lists as the one move is next: the discard's, once the check of
            // the tree kept is recorded under a journal of its own.
            let seen = Mutex::new(None);
            let look = || {
                *seen.lock().unwrap() = journal_at(&root, expansion);
                Ok(())
            };
            let swapping = OnPass::new(FaultPoint::ExpansionCommit, 2, &look);
            let settings = ExpansionSettings {
                trust,
                ..a_day_on(&swapping)
            };
            let done = discarded_with(&root, expansion, kept, &settings).unwrap();
            assert_eq!(done.expansion, expansion, "{case}");
            assert_eq!(done.retired, [gone.as_str()], "{case}");
            assert_eq!(done.kept, ["notes.txt"], "{case}");
            assert_eq!(done.notices, [], "{case}");
            // The tree kept was read, and its check recorded in the receipt, which stays.
            let checked = done.checked.expect("the tree kept read");
            let expected = ExpansionReceipt {
                checked: CHECKED_TEXT.to_owned(),
                ..installed
            };
            assert_eq!(checked.tree, kept, "{case}");
            assert!(checked.report.is_intact(), "{case}: {:?}", checked.report);
            assert_eq!(checked.pins_hold, Some(true), "{case}");
            assert_eq!(checked.receipt.as_ref(), Some(&expected), "{case}");
            assert_eq!(checked.notices, [], "{case}");
            assert_eq!(
                fs::read(folder.join(EXPANSION_RECEIPT)).unwrap(),
                receipt_bytes(&expected),
                "{case}"
            );
            let journal = seen.lock().unwrap().take().unwrap();
            assert_eq!(journal["phase"], json!("swapping"), "{case}");
            assert_eq!(journal["change"], json!("discard"), "{case}");
            assert_eq!(journal["platform"], json!(expansion.as_str()), "{case}");
            assert_eq!(journal["retire"], json!([gone.as_str()]), "{case}");
            assert_eq!(journal["publish"], json!([]), "{case}");
            assert_eq!(journal["madeFolder"], json!(false), "{case}");
            assert_eq!(journal.get("staging"), None, "{case}");
            assert_eq!(journal.get("receipt"), None, "{case}");
            let retired = journal["retired"].as_str().unwrap();
            assert!(retired.starts_with(retired_prefix(expansion)), "{retired}");
            // The tree kept and the player's file stand as they were, each to its time of
            // change, and so does every other name of the installation's.
            assert_eq!(
                (as_kept(&folder), outside(&root, expansion)),
                before,
                "{case}"
            );
            assert!(!folder.join(gone.as_str()).exists(), "{case}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{case}");
            assert_eq!(status(&root, expansion, &running()).state, state, "{case}");
        }
    }

    #[test]
    fn a_tree_kept_beside_the_receipt_is_read_before_the_receipt_is_left_to_it() {
        // The launcher's tree beside a copy made by hand, the copy kept under either name: the
        // receipt, which cannot tell which of the two it was written for, records the read of
        // the copy, so that a whole copy reads as the launcher's tree did, and a damaged one as
        // damaged, never as on or off unread.
        for (kept, whole) in [
            (TreeName::On, false),
            (TreeName::Off, false),
            (TreeName::On, true),
            (TreeName::Off, true),
        ] {
            let case = format!("keeping a copy as {kept:?}, whole: {whole}");
            let (_dir, root) = installation();
            let installed = installed(&root, Expansion::N64, &n64_dump(&root))
                .unwrap()
                .receipt;
            let folder = root.join("n64");
            let launchers = folder.join(kept.other().as_str());
            if kept == TreeName::On {
                fs::rename(folder.join(EXTRACTED), &launchers).unwrap();
            }
            let copy = folder.join(kept.as_str());
            copy_tree(&launchers, &copy);
            let damaged = (!whole).then(|| damage_a_listed_file(&copy));
            let tree = tree_entries(&copy);
            let done = discarded_with(&root, Expansion::N64, kept, &a_day_on(&NoFaults)).unwrap();
            let state = match (whole, kept) {
                (false, _) => (ExpansionState::Damaged, Some(StatusReason::LastCheckFailed)),
                (true, TreeName::On) => (ExpansionState::On, None),
                (true, TreeName::Off) => (ExpansionState::Off, None),
            };
            let after = status(&root, Expansion::N64, &running());
            assert_eq!((after.state, after.reason), state, "{case}");
            let expected = ExpansionReceipt {
                checked: CHECKED_TEXT.to_owned(),
                intact: whole,
                ..installed
            };
            assert_eq!(
                fs::read(receipt_at(&root, Expansion::N64)).unwrap(),
                receipt_bytes(&expected),
                "{case}"
            );
            let checked = done.checked.expect("the tree kept read");
            assert_eq!(checked.tree, kept, "{case}");
            assert_eq!(checked.pins_hold, Some(true), "{case}");
            assert_eq!(checked.receipt, Some(expected), "{case}");
            let found: Vec<&str> = checked
                .report
                .damage
                .iter()
                .map(|damage| damage.path.as_str())
                .collect();
            assert_eq!(found, damaged.as_slice(), "{case}");
            assert_eq!(done.retired, [kept.other().as_str()], "{case}");
            // The copy is read, never written, and the launcher's tree is gone.
            assert_eq!(tree_entries(&copy), tree, "{case}");
            assert!(!launchers.exists(), "{case}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{case}");
        }
    }

    #[test]
    fn a_tree_kept_that_cannot_be_read_refuses_the_keep() {
        // Beside the launcher's receipt, a tree holding no manifest is no tree the receipt can be
        // left to: keeping it is refused as a check of it is, and nothing changes; keeping the
        // launcher's tree beside it reads that tree instead, and takes the other out.
        let (_dir, root) = installation();
        lay_copied(&root);
        let other = root.join("n64").join(EXTRACTED_OFF);
        fs::remove_dir_all(&other).unwrap();
        fs::create_dir(&other).unwrap();
        fs::write(other.join("other.bin"), b"another's").unwrap();
        let before = as_it_is(&root);
        let refusal = discarded_with(&root, Expansion::N64, TreeName::Off, &a_day_on(&NoFaults));
        let error = refused(refusal, "manifest");
        assert!(matches!(error, ExpansionError::Verify(_)), "{error:?}");
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
        let done = discarded_with(&root, Expansion::N64, TreeName::On, &a_day_on(&NoFaults));
        let done = done.unwrap();
        assert_eq!(done.retired, [EXTRACTED_OFF]);
        assert!(done.checked.unwrap().report.is_intact());
        assert_eq!(
            status(&root, Expansion::N64, &running()).state,
            ExpansionState::On
        );
    }

    #[test]
    fn a_keep_cancelled_while_it_reads_or_holds_changes_nothing() {
        /// A progress that cancels the job as the phase it names begins.
        struct CancelAt<'a> {
            cancel: &'a Cancel,
            phase: PhaseId,
        }

        impl Progress for CancelAt<'_> {
            fn phase(&self, phase: PhaseId) {
                if phase == self.phase {
                    self.cancel.cancel();
                }
            }

            fn advance(&self, _: u64, _: u64, _: Option<&RelPath>) {}
        }

        // Cancelled as the tree kept is read, or once it was read and the keep holds for the
        // game: the receipt is written only once the game is found closed.
        let game = |_: &Path| -> Result<(), GameUseError> { Err(GameUseError::Running) };
        for (phase, game_closed) in [(VERIFY, false), (REMOVE, true)] {
            let (_dir, root) = installation();
            lay_copied(&root);
            let before = as_it_is(&root);
            let cancel = Cancel::default();
            let progress = CancelAt {
                cancel: &cancel,
                phase,
            };
            let job = Job {
                cancel: &cancel,
                progress: &progress,
            };
            let closed = a_day_on(&NoFaults);
            let settings = if game_closed {
                ExpansionSettings {
                    game_closed: &game,
                    ..closed
                }
            } else {
                closed
            };
            let made = keep_with(
                &root,
                Expansion::N64,
                TreeName::On,
                &running(),
                &job,
                &settings,
            );
            let error = refused(made, "cancelled");
            assert!(
                matches!(error, ExpansionError::Cancelled),
                "{phase:?}: {error:?}"
            );
            assert_eq!(as_it_is(&root), before, "{phase:?}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{phase:?}");
        }
    }

    #[test]
    fn a_keep_cancelled_once_it_read_the_tree_changes_nothing() {
        // Cancelled as the read of the tree kept ends, with the game closed so that nothing holds:
        // the keep looks at the cancel once more before it writes the receipt.
        let (_dir, root) = installation();
        lay_copied(&root);
        let kept = root.join("n64").join(EXTRACTED);
        // The last file the read reaches, found short, is passed over without a read, so that the
        // read's last advance comes after the last look the read itself takes at the cancel.
        let cancel = Cancel::default();
        let finding = LastAdvance {
            cancel: None,
            last: Mutex::new(None),
        };
        let job = Job {
            cancel: &cancel,
            progress: &finding,
        };
        verify_tree(&kept, Expansion::N64, None, &job).unwrap();
        let last = finding.last.lock().unwrap().take().expect("a file read");
        let last = kept.join(last);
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
        let made = keep_with(
            &root,
            Expansion::N64,
            TreeName::On,
            &running(),
            &job,
            &a_day_on(&NoFaults),
        );
        let error = refused(made, "cancelled");
        assert!(matches!(error, ExpansionError::Cancelled), "{error:?}");
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_failure_once_the_check_is_recorded_leaves_it_standing() {
        // A failure writing the receipt is a check's, the trees and the receipt as they were; one
        // once the receipt records the check of the tree kept leaves that check standing beside
        // both trees, which stay as they were, and gives it with the failure, whose changes tell
        // what taking the other tree out left: nothing made before its journal, or its move into
        // the retired folder refused and taken back.
        let retiring = refusing_to_retire(EXTRACTED_OFF);
        for (case, fault, changes) in [
            (
                "the check's journal",
                Some((FaultPoint::ExpansionStage, 1)),
                None,
            ),
            (
                "the discard's journal",
                Some((FaultPoint::ExpansionCommit, 2)),
                Some(Changes::None),
            ),
            ("the discard's move", None, Some(Changes::RolledBack)),
        ] {
            let recorded = changes.is_some();
            let (_dir, root) = installation();
            let installed = lay_copied(&root);
            let folder = root.join("n64");
            let trees = (
                tree_entries(&folder.join(EXTRACTED)),
                tree_entries(&folder.join(EXTRACTED_OFF)),
            );
            let fail = fault.map(|(point, at)| FailAt::new(point, at));
            let settings = match &fail {
                Some(fail) => a_day_on(fail),
                None => ExpansionSettings {
                    rename: &retiring,
                    ..a_day_on(&NoFaults)
                },
            };
            let failure =
                discarded_with(&root, Expansion::N64, TreeName::On, &settings).unwrap_err();
            assert_eq!(failure.error.rule(), "io", "{case}: {failure:?}");
            assert_eq!(failure.changes, changes.unwrap_or(Changes::None), "{case}");
            let receipt = if recorded {
                ExpansionReceipt {
                    checked: CHECKED_TEXT.to_owned(),
                    ..installed
                }
            } else {
                installed
            };
            match failure.checked.as_deref() {
                Some(checked) => {
                    assert!(recorded, "{case}: {checked:?}");
                    assert_eq!(checked.tree, TreeName::On, "{case}");
                    assert!(checked.report.is_intact(), "{case}");
                    assert_eq!(checked.pins_hold, Some(true), "{case}");
                    assert_eq!(checked.receipt.as_ref(), Some(&receipt), "{case}");
                }
                None => assert!(!recorded, "{case}"),
            }
            assert_eq!(
                fs::read(receipt_at(&root, Expansion::N64)).unwrap(),
                receipt_bytes(&receipt),
                "{case}"
            );
            assert_eq!(
                (
                    tree_entries(&folder.join(EXTRACTED)),
                    tree_entries(&folder.join(EXTRACTED_OFF)),
                ),
                trees,
                "{case}"
            );
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{case}");
            assert_eq!(
                status(&root, Expansion::N64, &running()).state,
                ExpansionState::Conflict,
                "{case}"
            );
        }
    }

    #[test]
    fn keeping_the_only_tree_changes_nothing() {
        for kept in TreeName::ALL {
            let (_dir, root) = installation();
            lay_out(&root, Expansion::N64, kept);
            fs::write(root.join("n64").join("notes.txt"), b"the player's").unwrap();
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
            let done = keep_with(&root, Expansion::N64, kept, &running(), &job, &settings).unwrap();
            assert_eq!(done.retired, Vec::<String>::new(), "{kept:?}");
            assert_eq!(done.kept, ["notes.txt"], "{kept:?}");
            assert_eq!(done.notices, [], "{kept:?}");
            assert_eq!(heard.holds(), [], "{kept:?}");
            assert_eq!(heard.phases(), [CHECK_INSTALLED.0], "{kept:?}");
            assert_eq!(as_it_is(&root), before, "{kept:?}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{kept:?}");
        }
    }

    #[test]
    fn keeping_a_missing_tree_is_absent() {
        // The other tree alone, or nothing of the expansion's.
        for (standing, kept) in [
            (Some(TreeName::Off), TreeName::On),
            (Some(TreeName::On), TreeName::Off),
            (None, TreeName::On),
        ] {
            let (_dir, root) = installation();
            if let Some(tree) = standing {
                lay_out(&root, Expansion::N64, tree);
            }
            let before = as_it_is(&root);
            let error = refused(discarded(&root, Expansion::N64, kept), "absent");
            let missing = root.join("n64").join(kept.as_str());
            assert!(
                matches!(&error, ExpansionError::Absent { path } if *path == missing),
                "{error:?}"
            );
            assert_eq!(as_it_is(&root), before, "{standing:?} keeping {kept:?}");
        }
    }

    #[test]
    fn a_conflict_is_resolved_whatever_the_receipt() {
        // No receipt beside the two trees, or one that cannot be read: the player chose the tree
        // to keep, and what stands at the receipt's name stays as it stood.
        for receipt in [None, Some(&b"not json"[..])] {
            let (_dir, root) = installation();
            conflict(&root, Expansion::N64);
            let path = receipt_at(&root, Expansion::N64);
            match receipt {
                None => fs::remove_file(&path).unwrap(),
                Some(bytes) => fs::write(&path, bytes).unwrap(),
            }
            let done = discarded(&root, Expansion::N64, TreeName::Off).unwrap();
            assert_eq!(done.retired, [EXTRACTED], "{receipt:?}");
            assert_eq!(fs::read(&path).ok().as_deref(), receipt);
            assert!(root.join("n64").join(EXTRACTED_OFF).is_dir());
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{receipt:?}");
            let after = status(&root, Expansion::N64, &running());
            let expected = match receipt {
                None => (ExpansionState::Foreign, None),
                Some(_) => (
                    ExpansionState::Damaged,
                    Some(StatusReason::ReceiptUnreadable),
                ),
            };
            assert_eq!((after.state, after.reason), expected);
        }
    }

    #[test]
    fn what_the_player_keeps_in_the_tree_kept_refuses_nothing() {
        let (_dir, root) = installation();
        lay_copied(&root);
        let folder = root.join("n64");
        saves_inside(&folder, EXTRACTED);
        dump_inside(&folder, EXTRACTED);
        let dump = folder.join(EXTRACTED).join("legends.z64");
        // Kept, the tree that is on keeps the saves and the dump in it, which its read finds no
        // manifest lists, and is no damage; the other goes.
        let done = discarded(&root, Expansion::N64, TreeName::On).unwrap();
        assert_eq!(done.retired, [EXTRACTED_OFF]);
        let checked = done.checked.unwrap();
        assert!(checked.report.is_intact(), "{:?}", checked.report);
        assert_eq!(checked.report.extra, ["legends.z64"]);
        assert_eq!(fs::read(&dump).unwrap(), b"a dump");
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[test]
    fn a_discard_failing_before_its_move_is_taken_back() {
        // Beside no receipt of the launcher's, so that nothing is read or recorded first: a
        // failure once the journal is written and before the move changes nothing; a move that
        // fails is taken back, the journal moved to rolling back first.
        let refusing = refusing_to_retire(EXTRACTED_OFF);
        let fail = FailAt::new(FaultPoint::ExpansionCommit, 1);
        let cases: [(&str, ExpansionSettings<'_>, Changes); 2] = [
            ("the journal", standing_in(&fail, &FOLDERS), Changes::None),
            (
                "the move",
                ExpansionSettings {
                    rename: &refusing,
                    ..standing_in(&NoFaults, &FOLDERS)
                },
                Changes::RolledBack,
            ),
        ];
        for (case, settings, changes) in cases {
            let (_dir, root) = installation();
            lay_both(&root);
            let exactly = as_it_is(&root);
            let before = bytes_as_they_are(&root);
            let failure =
                discarded_with(&root, Expansion::N64, TreeName::On, &settings).unwrap_err();
            assert_eq!(failure.error.rule(), "io", "{case}: {failure:?}");
            assert_eq!(failure.changes, changes, "{case}");
            assert_eq!(bytes_as_they_are(&root), before, "{case}");
            if changes == Changes::None {
                assert_eq!(as_it_is(&root), exactly, "{case}");
            }
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{case}");
            assert_eq!(
                status(&root, Expansion::N64, &running()).state,
                ExpansionState::Conflict,
                "{case}"
            );
        }
    }

    #[test]
    fn a_discard_failing_past_its_move_is_finished_by_the_next_start() {
        // Beside no receipt of the launcher's, so that nothing is read or recorded first: once
        // the tree not kept is aside the discard stands, and a failure after it is told, the
        // journal kept at the phase the next start finishes it from. Its cleanup removes the
        // retired folder and then the journal, and never the expansion's folder. The tree kept
        // stands without a receipt.
        let cases = [
            (
                (FaultPoint::ExpansionRetire, 1),
                Some("swapping"),
                ExpansionRecovery::Finished,
            ),
            (
                (FaultPoint::ExpansionCommit, 2),
                Some("committed"),
                ExpansionRecovery::CleanedUp,
            ),
            (
                (FaultPoint::ExpansionCleanup, 1),
                Some("committed"),
                ExpansionRecovery::CleanedUp,
            ),
            (
                (FaultPoint::ExpansionCleanup, 2),
                None,
                ExpansionRecovery::Nothing,
            ),
        ];
        for ((point, at), phase, recovery) in cases {
            let case = format!("{point:?}:{at}");
            let (_dir, root) = installation();
            lay_both(&root);
            let folder = root.join("n64");
            let before = all_but(&folder, TreeName::Off);
            let fail = FailAt::new(point, at);
            let done = discarded_with(
                &root,
                Expansion::N64,
                TreeName::On,
                &standing_in(&fail, &FOLDERS),
            )
            .unwrap_or_else(|failure| panic!("{case}: {failure:?}"));
            assert!(
                matches!(
                    done.notices.as_slice(),
                    [ExpansionNotice::CleanupLeft { .. }]
                ),
                "{case}: {:?}",
                done.notices
            );
            let journal = journal_at(&root, Expansion::N64);
            assert_eq!(
                journal.map(|journal| journal["phase"].clone()),
                phase.map(|phase| json!(phase)),
                "{case}"
            );
            assert!(!folder.join(EXTRACTED_OFF).exists(), "{case}");
            assert_eq!(recovered_at(&root).n64, recovery, "{case}");
            assert_eq!(all_but(&folder, TreeName::Off), before, "{case}");
            assert_eq!(leftovers(&root), Vec::<String>::new(), "{case}");
            assert_eq!(
                status(&root, Expansion::N64, &running()).state,
                ExpansionState::Foreign,
                "{case}"
            );
        }
        // A third pass of the cleanup would be the expansion's folder's, which a discard leaves.
        let (_dir, root) = installation();
        lay_both(&root);
        let past = FailAt::new(FaultPoint::ExpansionCleanup, 3);
        let done = discarded_with(
            &root,
            Expansion::N64,
            TreeName::On,
            &standing_in(&past, &FOLDERS),
        )
        .unwrap();
        assert_eq!(done.notices, []);
        assert!(root.join("n64").join(EXTRACTED).is_dir());
    }

    #[test]
    fn a_cancel_while_held_for_the_game_changes_nothing() {
        let (_dir, root) = installation();
        lay_out(&root, Expansion::N64, TreeName::On);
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
        let result = remove_with(&root, Expansion::N64, &running(), &job, &settings);
        let error = refused(result, "cancelled");
        assert!(matches!(error, ExpansionError::Cancelled), "{error:?}");
        assert_eq!(heard.holds(), [Told::Held(Hold::GameRunning)]);
        assert_eq!(as_it_is(&root), before);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    /// A folder laid out for a refusal: the folder of the test's own, and the installation's
    /// folder in it.
    pub(in crate::expansions) type Laid = (TempDir, PathBuf);

    /// An installation with the N64 expansion's tree that is on and its receipt, with `change`
    /// then made to what stands in the expansion's folder.
    fn changed(change: &dyn Fn(&Path)) -> Laid {
        let (dir, root) = installation();
        lay_out(&root, Expansion::N64, TreeName::On);
        change(&root.join("n64"));
        (dir, root)
    }

    /// A folder holding no installation of the launcher's, an alpha installation's names when
    /// `alpha`.
    pub(in crate::expansions) fn no_installation(alpha: bool) -> Laid {
        let dir = tempfile::tempdir().unwrap();
        let root = folder_in(dir.path(), "install");
        if alpha {
            make_alpha_markers(&root, &["installation.json"]).unwrap();
        }
        (dir, root)
    }

    /// An installation with both of the N64 expansion's trees beside its receipt, with `change`
    /// then made to what stands in the expansion's folder.
    fn conflicted(change: &dyn Fn(&Path)) -> Laid {
        let (dir, root) = installation();
        conflict(&root, Expansion::N64);
        change(&root.join("n64"));
        (dir, root)
    }

    /// Holds the plan of the removal or the discard `request` asks of the N64 expansion, and the
    /// change itself, to refuse the folder `lay` lays out by the rule `rule`, neither changing
    /// anything in it or beside it; `what` names the case.
    fn agree(what: &str, rule: &str, request: ChangeRequest, lay: &dyn Fn() -> Laid) {
        let (dir, root) = lay();
        let before = contents(dir.path());
        let settings = standing_in(&NoFaults, &FOLDERS);
        let planned = plan_change_with(&root, Expansion::N64, request, &running(), &settings);
        match planned {
            Err(error) => assert_eq!(error.rule(), rule, "{what}: the plan's {error:?}"),
            Ok(plan) => panic!("{what}: {plan:?}"),
        }
        assert_eq!(contents(dir.path()), before, "{what}: the plan");
        let cancel = Cancel::default();
        match made_with(&root, Expansion::N64, request, &quiet(&cancel), &settings) {
            Err(failure) => {
                assert_eq!(failure.error.rule(), rule, "{what}: {failure:?}");
                assert_eq!(failure.changes, Changes::None, "{what}");
            }
            Ok(done) => panic!("{what}: {done:?}"),
        }
        assert_eq!(contents(dir.path()), before, "{what}");
    }

    #[test]
    fn every_refusal_of_a_discard_is_its_plans() {
        let linked_root = || {
            let (dir, root) = conflicted(&|_| {});
            let linked = dir.path().join("linked");
            link_folder(&linked, &root).unwrap();
            (dir, linked)
        };
        let later_journal = || {
            let (dir, root) = conflicted(&|_| {});
            let later = json!({"schema": 1, "minLauncher": "9.0.0", "phase": "staged"});
            write_journal(&root, Expansion::Dreamcast, &pretty_json(&later));
            (dir, root)
        };
        let older_launcher = || {
            let (dir, root) = installation_of("1.0.0-beta.1");
            conflict(&root, Expansion::N64);
            (dir, root)
        };
        let journal_unreadable = || {
            let (dir, root) = conflicted(&|_| {});
            write_journal(&root, Expansion::N64, UNREADABLE_JOURNAL);
            (dir, root)
        };
        let nothing = |folder: &Path| fs::remove_dir_all(folder).unwrap();
        let kept_gone = |folder: &Path| fs::remove_dir_all(folder.join(EXTRACTED)).unwrap();
        let file_at_tree = |folder: &Path| {
            fs::remove_dir_all(folder.join(EXTRACTED_OFF)).unwrap();
            fs::write(folder.join(EXTRACTED_OFF), b"not a tree").unwrap();
        };
        let folder_at_receipt = |folder: &Path| {
            fs::remove_file(folder.join(EXPANSION_RECEIPT)).unwrap();
            fs::create_dir(folder.join(EXPANSION_RECEIPT)).unwrap();
        };
        let cases: [(&str, &str, &dyn Fn() -> Laid); 15] = [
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
                conflicted(&newer_receipt)
            }),
            ("nothing of the expansion", "absent", &|| {
                conflicted(&nothing)
            }),
            ("the tree to keep gone", "absent", &|| {
                conflicted(&kept_gone)
            }),
            ("a file at the other tree's name", "foreign", &|| {
                conflicted(&file_at_tree)
            }),
            ("a folder at the receipt's name", "foreign", &|| {
                conflicted(&folder_at_receipt)
            }),
            ("a link at the other tree's name", "links", &|| {
                conflicted(&|folder: &Path| link_at(folder, EXTRACTED_OFF))
            }),
            ("the saves inside the other tree", "savesInside", &|| {
                conflicted(&|folder: &Path| saves_inside(folder, EXTRACTED_OFF))
            }),
            ("settings past their bound", "settingsUnread", &|| {
                conflicted(&settings_unread)
            }),
            (
                "the remembered dump inside the other tree",
                "dumpInside",
                &|| conflicted(&|folder: &Path| dump_inside(folder, EXTRACTED_OFF)),
            ),
        ];
        for (what, rule, lay) in cases {
            agree(what, rule, ChangeRequest::Keep(TreeName::On), lay);
        }
        for (what, rule, leave) in LEFT_BY_OTHER_JOBS {
            agree(what, rule, ChangeRequest::Keep(TreeName::On), &|| {
                conflicted(&|folder: &Path| leave(folder.parent().unwrap()))
            });
        }
    }

    #[test]
    fn every_refusal_of_a_removal_is_its_plans() {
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
            lay_out(&root, Expansion::N64, TreeName::On);
            (dir, root)
        };
        let journal_unreadable = || {
            let (dir, root) = changed(&|_| {});
            write_journal(&root, Expansion::N64, UNREADABLE_JOURNAL);
            (dir, root)
        };
        let other_journal_unreadable = || {
            let (dir, root) = installation();
            write_journal(&root, Expansion::Dreamcast, UNREADABLE_JOURNAL);
            (dir, root)
        };
        let nothing = |folder: &Path| fs::remove_dir_all(folder).unwrap();
        let foreign = |folder: &Path| fs::remove_file(folder.join(EXPANSION_RECEIPT)).unwrap();
        let file_at_tree = |folder: &Path| {
            fs::write(folder.join(EXTRACTED_OFF), b"not a tree").unwrap();
        };
        let cases: [(&str, &str, &dyn Fn() -> Laid); 15] = [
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
            (
                "nothing of its own beside the other's unreadable journal",
                "absent",
                &other_journal_unreadable,
            ),
            ("a tree without a receipt", "foreign", &|| changed(&foreign)),
            ("a file at a tree's name", "foreign", &|| {
                changed(&file_at_tree)
            }),
            ("a link at a tree's name", "links", &|| {
                changed(&|folder: &Path| link_at(folder, EXTRACTED))
            }),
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
            agree(what, rule, ChangeRequest::Remove, lay);
        }
        for (what, rule, leave) in LEFT_BY_OTHER_JOBS {
            agree(what, rule, ChangeRequest::Remove, &|| {
                changed(&|folder: &Path| leave(folder.parent().unwrap()))
            });
        }
    }

    #[test]
    fn a_link_or_a_folder_at_the_lock_file_refuses_a_removal_as_its_plan() {
        // The lock refuses the link as it opens its file, which a plan never opens: the plan looks
        // at the name instead.
        let link_at_lock = |folder: &Path| {
            let lock_file = folder.parent().unwrap().join(STATE_DIR).join(LOCK_FILE);
            if lock_file.is_file() {
                fs::remove_file(&lock_file).unwrap();
            }
            let elsewhere = folder.parent().unwrap().parent().unwrap().join("elsewhere");
            fs::create_dir(&elsewhere).unwrap();
            link_folder(&lock_file, &elsewhere).unwrap();
        };
        agree(
            "a link at the lock file",
            "links",
            ChangeRequest::Remove,
            &|| changed(&link_at_lock),
        );
        // A folder at its name, which the lock refuses as it opens it to write.
        let folder_at_lock = |folder: &Path| {
            let lock_file = folder.parent().unwrap().join(STATE_DIR).join(LOCK_FILE);
            if lock_file.is_file() {
                fs::remove_file(&lock_file).unwrap();
            }
            fs::create_dir(&lock_file).unwrap();
        };
        agree(
            "a folder at the lock file",
            "io",
            ChangeRequest::Remove,
            &|| changed(&folder_at_lock),
        );
    }

    #[cfg(unix)]
    #[test]
    fn another_device_is_refused() {
        use std::os::unix::fs::MetadataExt;

        // The removal of the tree that is on, and the discard of the tree that is off, each found
        // on another device than the launcher's state.
        for request in [ChangeRequest::Remove, ChangeRequest::Keep(TreeName::On)] {
            let (_dir, root) = installation();
            let name = match request {
                ChangeRequest::Remove => {
                    lay_on(&root);
                    EXTRACTED
                }
                ChangeRequest::Keep(kept) => {
                    lay_both(&root);
                    kept.other().as_str()
                }
                other => panic!("{other:?} takes nothing out of the expansion's folder"),
            };
            let tree = root.join("n64").join(name);
            let device_of = |path: &Path| -> io::Result<u64> {
                let device = fs::metadata(path)?.dev();
                Ok(if path == tree { device + 1 } else { device })
            };
            let settings = ExpansionSettings {
                device_of: &device_of,
                ..standing_in(&NoFaults, &FOLDERS)
            };
            let planned = plan_change_with(&root, Expansion::N64, request, &running(), &settings);
            assert!(
                matches!(&planned, Err(ExpansionError::OtherVolume { path }) if *path == tree),
                "{planned:?}"
            );
            let before = as_it_is(&root);
            let cancel = Cancel::default();
            let made = made_with(&root, Expansion::N64, request, &quiet(&cancel), &settings);
            match refused(made, "otherVolume") {
                ExpansionError::OtherVolume { path } => assert_eq!(path, tree),
                other => panic!("{other:?}"),
            }
            assert_eq!(as_it_is(&root), before, "{request:?}");
        }
    }

    #[cfg(unix)]
    #[test]
    fn a_tree_its_plan_cannot_walk_is_planned_and_removed_unread() {
        use std::os::unix::fs::PermissionsExt;

        use gdl_fixtures::DeniedAccess;

        // The removal of the tree that is on, and the discard of it beside the tree that is off,
        // with no receipt beside them, which leaves the tree kept unread and without one.
        for (request, after) in [
            (ChangeRequest::Remove, ExpansionState::Absent),
            (ChangeRequest::Keep(TreeName::Off), ExpansionState::Foreign),
        ] {
            let (_dir, root) = installation();
            match request {
                ChangeRequest::Remove => lay_on(&root),
                _ => lay_both(&root),
            }
            // A folder in the tree that its owner cannot list, so that a walk of the tree is
            // refused.
            let sealed = tree_at(&root, Expansion::N64).join("sealed");
            fs::create_dir(&sealed).unwrap();
            let denied = DeniedAccess::unlisted(&[&sealed]).unwrap();
            if fs::read_dir(&sealed).is_ok() {
                eprintln!("skipped the folder that cannot be listed: this user lists any, as root");
                return;
            }
            // The plan stands as its job does, the size of what it puts aside untold.
            let settings = standing_in(&NoFaults, &FOLDERS);
            let plan = plan_change_with(&root, Expansion::N64, request, &running(), &settings);
            let plan = plan.unwrap();
            assert_eq!(plan.moved[0], EXTRACTED, "{request:?}");
            assert_eq!(plan.size, None, "{request:?}");
            // The job moves the tree aside without reading it; only its cleanup, which lists what
            // it removes, stops at the folder, and leaves it for the next start.
            let cancel = Cancel::default();
            let made = made_with(&root, Expansion::N64, request, &quiet(&cancel), &settings);
            let done = made.unwrap();
            assert!(
                matches!(
                    done.notices.as_slice(),
                    [ExpansionNotice::CleanupLeft { .. }]
                ),
                "{done:?}"
            );
            assert!(!tree_at(&root, Expansion::N64).exists(), "{request:?}");
            // Listed again where the change put it, it goes at the next start.
            let journal = journal_at(&root, Expansion::N64).unwrap();
            let retired = root
                .join(STATE_DIR)
                .join(journal["retired"].as_str().unwrap());
            let moved = retired.join(EXTRACTED).join("sealed");
            fs::set_permissions(&moved, fs::Permissions::from_mode(0o700)).unwrap();
            drop(denied);
            assert_eq!(recovered_at(&root).n64, ExpansionRecovery::CleanedUp);
            assert_eq!(leftovers(&root), Vec::<String>::new());
            assert_eq!(status(&root, Expansion::N64, &running()).state, after);
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn a_case_variant_beside_is_left_untouched() {
        let (_dir, root) = installation();
        lay_out(&root, Expansion::N64, TreeName::On);
        // Where letter case tells names apart, these are folders of their own.
        let variant = folder_in(&root, "N64");
        fs::write(variant.join("notes.txt"), b"the player's").unwrap();
        let inner = folder_in(&root.join("n64"), "Extracted");
        fs::write(inner.join("keep.bin"), b"another program's").unwrap();
        let before = (snapshot(&variant).unwrap(), snapshot(&inner).unwrap());
        let done = removed(&root, Expansion::N64).unwrap();
        assert_eq!(done.retired, [EXTRACTED, EXPANSION_RECEIPT]);
        assert_eq!(done.kept, ["Extracted"]);
        assert_eq!(
            (snapshot(&variant).unwrap(), snapshot(&inner).unwrap()),
            before
        );
        assert_eq!(names_in(&root.join("n64")), ["Extracted"]);
        assert_eq!(leftovers(&root), Vec::<String>::new());
    }

    #[cfg(windows)]
    #[test]
    fn the_removal_keeps_the_system_awake() {
        kept_awake(ChangeRequest::Remove, lay_on);
    }

    #[cfg(windows)]
    #[test]
    fn the_discard_keeps_the_system_awake() {
        kept_awake(ChangeRequest::Keep(TreeName::On), lay_both);
    }

    /// Holds the change `request` asks of the N64 expansion, in an installation where `lay` laid
    /// out what it needs, to keep the system out of idle sleep while its moves are made, and to
    /// ask no more of it once it ends.
    #[cfg(windows)]
    fn kept_awake(request: ChangeRequest, lay: fn(&Path)) {
        use windows_sys::Win32::System::Power::{ES_CONTINUOUS, ES_SYSTEM_REQUIRED};

        use crate::platform;

        /// A progress that reads the thread's requests as the change's moves begin.
        #[derive(Default)]
        struct Awake {
            state: Mutex<Option<u32>>,
        }

        impl Progress for Awake {
            fn phase(&self, phase: PhaseId) {
                if phase == REMOVE {
                    *self.state.lock().unwrap() = Some(platform::execution_state());
                }
            }

            fn advance(&self, _: u64, _: u64, _: Option<&RelPath>) {}
        }

        let (_dir, root) = installation();
        lay(&root);
        let before = platform::execution_state();
        let awake = Awake::default();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &awake,
        };
        let settings = standing_in(&NoFaults, &FOLDERS);
        made_with(&root, Expansion::N64, request, &job, &settings).unwrap();
        assert_eq!(
            *awake.state.lock().unwrap(),
            Some(ES_CONTINUOUS | ES_SYSTEM_REQUIRED),
            "{request:?}"
        );
        assert_eq!(platform::execution_state(), before, "{request:?}");
    }

    /// The variable that makes a run of this test program remove an expansion from the system's
    /// default error mode, in `fails_critical_errors_without_a_dialog`. Unset, as in a run of the
    /// tests, that part does nothing.
    #[cfg(windows)]
    const ERROR_MODE_CHILD: &str = "GDL_EXPANSION_REMOVE_ERROR_MODE_CHILD";

    /// The test that a child run of this program, started in the default error mode, runs alone.
    #[cfg(windows)]
    const REMOVING_TEST: &str = "expansions::remove::tests::removing_from_the_default_error_mode";

    /// The variable that makes a run of this test program keep one of an expansion's trees from
    /// the system's default error mode, in `a_discard_fails_critical_errors_without_a_dialog`.
    /// Unset, as in a run of the tests, that part does nothing.
    #[cfg(windows)]
    const DISCARD_ERROR_MODE_CHILD: &str = "GDL_EXPANSION_DISCARD_ERROR_MODE_CHILD";

    /// The test that a child run of this program, started in the default error mode, runs alone
    /// to keep one of an expansion's trees.
    #[cfg(windows)]
    const DISCARDING_TEST: &str =
        "expansions::remove::tests::discarding_from_the_default_error_mode";

    /// The removal is made in a child started in the system's default error mode, which shows
    /// critical errors, as a launcher started from Explorer is.
    #[cfg(windows)]
    #[test]
    fn fails_critical_errors_without_a_dialog() {
        crate::default_error_mode::run_in_default_error_mode(REMOVING_TEST, ERROR_MODE_CHILD);
    }

    /// The discard is made in a child started in the system's default error mode, as the removal
    /// is in `fails_critical_errors_without_a_dialog`.
    #[cfg(windows)]
    #[test]
    fn a_discard_fails_critical_errors_without_a_dialog() {
        crate::default_error_mode::run_in_default_error_mode(
            DISCARDING_TEST,
            DISCARD_ERROR_MODE_CHILD,
        );
    }

    /// The child's part of `fails_critical_errors_without_a_dialog`.
    #[cfg(windows)]
    #[test]
    fn removing_from_the_default_error_mode() {
        changed_from_the_default_error_mode(ERROR_MODE_CHILD, ChangeRequest::Remove, lay_on);
    }

    /// The child's part of `a_discard_fails_critical_errors_without_a_dialog`.
    #[cfg(windows)]
    #[test]
    fn discarding_from_the_default_error_mode() {
        changed_from_the_default_error_mode(
            DISCARD_ERROR_MODE_CHILD,
            ChangeRequest::Keep(TreeName::On),
            lay_both,
        );
    }

    /// In a child run with the variable `child` set, makes the change `request` asks of the N64
    /// expansion, laid out by `lay` by hand so that no job has run in the child before the change,
    /// holds the process's error mode to fail critical errors from before the change's first
    /// look on, and ends the child with [`ERROR_MODE_CHECKED`]; without the variable it does
    /// nothing.
    ///
    /// [`ERROR_MODE_CHECKED`]: crate::default_error_mode::ERROR_MODE_CHECKED
    #[cfg(windows)]
    fn changed_from_the_default_error_mode(child: &str, request: ChangeRequest, lay: fn(&Path)) {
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
        lay(&root);
        let mode = Mode::default();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &mode,
        };
        let settings = standing_in(&NoFaults, &FOLDERS);
        made_with(&root, Expansion::N64, request, &job, &settings).unwrap();
        // Critical errors fail calls from before the change's first look on, and the rest of
        // the mode is as it was.
        let failing = started | SEM_FAILCRITICALERRORS;
        assert_eq!(*mode.at_phase.lock().unwrap(), Some(failing));
        assert_eq!(error_mode(), failing);
        // Removed before the exit, which runs no destructor.
        dir.close().unwrap();
        std::process::exit(ERROR_MODE_CHECKED);
    }
}
