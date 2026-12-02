//! Removing an expansion from an installation the launcher made: the folder judged under the
//! installation's lock once whatever jobs were left in it are recovered, and, once the game is
//! closed, every name the launcher owns that stands in the expansion's folder moved into a retired
//! folder of the launcher's state under a journal, one at a time, and removed with that folder.
//! The player's saves, the game's files, the other expansion and every other name in the
//! expansion's folder stay as they stand; the expansion's folder goes only when nothing is left in
//! it.

use std::path::{Path, PathBuf};

use gdl_extract::Expansion;
use gdl_files::{Job, Staging, no_links};
use gdl_release::Version;
use serde_json::Map;

use super::install::{game_closed, judged_under_lock, unchanged};
use super::journal::{ExpansionChange, ExpansionJournal, ExpansionPhase, JournalFile};
use super::judge::{Judged, Judging};
use super::names::retired_prefix;
use super::plan::ChangeRequest;
use super::recover::remove_emptied_folder;
use super::settings::ExpansionSettings;
use super::swap::Swap;
use super::{ExpansionError, ExpansionFailure, ExpansionNotice, ExpansionRemoved, REMOVE};
use crate::awake::keep_awake;
use crate::compat::{JOURNAL_SCHEMA, MIN_LAUNCHER};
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
///    retired folder made in the launcher's state and the journal written as swapping, listing
///    every name the removal moves; each of them moved into the retired folder, the trees first
///    and the receipt last, the last move being the one from which the removal stands; the
///    journal moved to committed.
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
    #[cfg(windows)]
    platform::fail_critical_errors();
    let _awake = keep_awake();
    job.progress.phase(CHECK_INSTALLED);
    let removal = Judging::Request(ChangeRequest::Remove);
    let (_lock, judged) =
        judged_under_lock(root, expansion, removal, running, job, settings).map_err(unchanged)?;
    job.progress.phase(REMOVE);
    game_closed(&judged.root, job, settings).map_err(unchanged)?;
    let swap = Swap::new(&judged.root, expansion, settings);
    let (mut journal, places) = begin(&judged, expansion, &swap)?;
    if let Err(error) = retire_names(&swap, &places, journal.journal()) {
        return Err(put_back(&swap, error, journal));
    }
    // The removal stands from here on: its last move was made.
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
        notices,
    })
}

/// Where a removal moves the launcher's names from and to.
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

/// Readies the removal `judged` found of `expansion`, through the moves of `swap`: the
/// installation's folder, the expansion's and the state folder held to have no link on their
/// paths; a retired folder made in the state folder with the expansion's prefix, kept; and the
/// journal written as swapping, listing every name the removal moves, then
/// [`FaultPoint::ExpansionCommit`] passed. Nothing has moved yet: whatever stops it removes what it
/// made, as [`abandoned`] does. Gives the journal and the places the removal moves names between.
fn begin(
    judged: &Judged,
    expansion: Expansion,
    swap: &Swap<'_>,
) -> Result<(JournalFile, Places), ExpansionFailure> {
    let state = judged.root.join(STATE_DIR);
    let folder = judged.root.join(expansion.as_str());
    for place in [judged.root.as_path(), &folder, &state] {
        no_links(place).map_err(|error| unchanged(ExpansionError::files(error)))?;
    }
    let prefix = retired_prefix(expansion);
    let mut retired = Staging::create_in(&state, prefix)
        .map_err(|error| unchanged(ExpansionError::files(error)))?;
    // Kept: removed by its name, as the journal names it, whatever stops the removal.
    retired.keep();
    let retired_name = retired.name().to_owned();
    drop(retired);
    let written = ExpansionJournal {
        schema: JOURNAL_SCHEMA,
        min_launcher: MIN_LAUNCHER.to_owned(),
        phase: ExpansionPhase::Swapping,
        change: ExpansionChange::Remove,
        platform: expansion.as_str().to_owned(),
        staging: None,
        retired: Some(retired_name.clone()),
        retire: judged.retire.iter().map(|&name| name.to_owned()).collect(),
        publish: Vec::new(),
        made_folder: false,
        receipt: None,
        other: Map::new(),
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

/// The removal's failure for `error`, before its first move: its journal removed with its pending
/// file, or what a write of it that failed left, and then its retired folder `retired`, which
/// holds nothing, in the state folder `state`: [`Changes::None`]. The journal goes first, so that
/// no journal names a retired folder that is gone; one that stays leaves the removal it records
/// for the next start to finish, and a retired folder that stays is swept: [`Changes::Kept`].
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
        changes: if removed.is_ok() {
            Changes::None
        } else {
            Changes::Kept
        },
    }
}

/// Moves each name the journal `journal` lists out of the expansion's folder into the retired
/// folder, in its order, through the moves of `swap` at `places`, passing
/// [`FaultPoint::ExpansionRetire`] after each move but the last, whose pass comes once the removal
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

/// The removal's failure for `error`, once its journal recorded it swapping and before its last
/// move: every name moved put back from the journal `journal`, the last first, through the moves
/// of `swap`, then the retired folder and the journal removed, and the installation is as it was,
/// [`Changes::RolledBack`]. A put-back that stops leaves what it has not put back, with its journal,
/// for the next start: [`Changes::Kept`].
fn put_back(swap: &Swap<'_>, error: ExpansionError, mut journal: JournalFile) -> ExpansionFailure {
    let changes = match swap.roll_back(&mut journal) {
        Ok(taken) if taken.kept.is_empty() => Changes::RolledBack,
        Ok(_) | Err(_) => Changes::Kept,
    };
    ExpansionFailure { error, changes }
}

/// Cleans up after a removal that stands, whose journal is `journal`, at `places`: its retired
/// folder removed with what it holds, then the expansion's folder while it holds nothing, then the
/// journal with its pending file, each followed by [`FaultPoint::ExpansionCleanup`] through
/// `swap`. The first failure stops it, what is left kept with the journal for the next start.
fn clean_up(swap: &Swap<'_>, places: &Places, journal: &JournalFile) -> Result<(), ExpansionError> {
    remove_named(&places.state, places.prefix, &places.retired_name)
        .map_err(ExpansionError::files)?;
    swap.pass(FaultPoint::ExpansionCleanup)?;
    remove_emptied_folder(&places.folder)?;
    swap.pass(FaultPoint::ExpansionCleanup)?;
    journal.remove().map_err(ExpansionError::files)?;
    swap.pass(FaultPoint::ExpansionCleanup)
}

#[cfg(test)]
mod tests {
    use std::collections::BTreeMap;
    use std::ffi::OsStr;
    use std::fs;
    use std::io;
    use std::path::{Path, PathBuf};
    use std::sync::Mutex;
    use std::sync::atomic::{AtomicBool, Ordering};

    use gdl_extract::Expansion;
    use gdl_files::{Cancel, Hold, Job, MAX_JSON_LEN, rename_noreplace};
    use gdl_fixtures::{
        EntryState, backdate, link_folder, make_alpha_markers, pretty_json, snapshot, tree_entries,
    };
    use serde_json::{Value, json};
    use tempfile::TempDir;

    use super::remove_with;
    use crate::expansions::guard::SETTINGS_FILE;
    use crate::expansions::install::tests::{
        FOLDERS, Heard, Told, UNREADABLE_JOURNAL, as_it_is, bytes_as_they_are, contents, folder_in,
        installed, journal_at, leftovers, n64_dump, names_in, quiet, recovered_at, standing_in,
        tree_at,
    };
    use crate::expansions::journal::tests::{running, write_journal};
    use crate::expansions::plan::plan_change_with;
    use crate::expansions::settings::ExpansionSettings;
    use crate::expansions::status::tests::{
        install as lay_out, installation, installation_of, receipt_at,
    };
    use crate::expansions::{
        ChangeRequest, EXPANSION_RECEIPT, EXTRACTED, EXTRACTED_OFF, ExpansionError,
        ExpansionFailure, ExpansionNotice, ExpansionRemoved, ExpansionState, N64_RETIRED_PREFIX,
        PlayerFiles, REMOVE, TreeName, status,
    };
    use crate::faults::{FailAt, FaultPoint, Faults, NoFaults, OnPass};
    use crate::folder::STATE_DIR;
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

    /// The failure `result` gave, which must leave nothing changed and be of the rule `rule`.
    #[track_caller]
    fn refused(result: Result<ExpansionRemoved, ExpansionFailure>, rule: &str) -> ExpansionError {
        match result {
            Err(failure) => {
                assert_eq!(failure.error.rule(), rule, "{failure:?}");
                assert_eq!(failure.changes, Changes::None, "{failure:?}");
                failure.error
            }
            Ok(removed) => panic!("{removed:?}"),
        }
    }

    /// A move that refuses to put the N64 receipt aside into a removal's retired folder, without
    /// making it, and makes every other move as the launcher makes it.
    fn refusing_the_receipt(from: &Path, to: &Path) -> io::Result<()> {
        let aside = to.file_name() == Some(OsStr::new(EXPANSION_RECEIPT))
            && to
                .parent()
                .and_then(Path::file_name)
                .is_some_and(|folder| folder.to_string_lossy().starts_with(N64_RETIRED_PREFIX));
        if aside {
            Err(io::Error::other("refused"))
        } else {
            rename_noreplace(from, to)
        }
    }

    /// Writes `settings` as the game's settings in the installation at `root`.
    fn write_settings(root: &Path, settings: &[u8]) {
        fs::write(root.join(CONFIG_FOLDER).join(SETTINGS_FILE), settings).unwrap();
    }

    /// The settings that name `directory` as the save folder.
    fn naming(directory: &str) -> Vec<u8> {
        pretty_json(&json!({"save": {"directory": directory}}))
    }

    /// Makes the receipt in the expansion's folder `folder` remember the dump at `dump`.
    fn remembering(folder: &Path, dump: &Path) {
        let path = folder.join(EXPANSION_RECEIPT);
        let mut receipt: Value = serde_json::from_slice(&fs::read(&path).unwrap()).unwrap();
        receipt["source"]["path"] = json!(dump.to_str().unwrap());
        fs::write(&path, pretty_json(&receipt)).unwrap();
    }

    /// Every entry of the installation at `root` outside the launcher's state and `expansion`'s
    /// folder, each with its time of change.
    fn outside(root: &Path, expansion: Expansion) -> BTreeMap<PathBuf, EntryState> {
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
        assert!(retired.starts_with(N64_RETIRED_PREFIX), "{retired}");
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
            assert!(matches!(error, ExpansionError::Foreign), "{error:?}");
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
            assert!(matches!(error, ExpansionError::Absent), "{error:?}");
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
        let settings = ExpansionSettings {
            rename: &refusing_the_receipt,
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
        let settings = ExpansionSettings {
            rename: &refusing_the_receipt,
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
        let (_dir, root) = installation();
        lay_out(&root, Expansion::N64, TreeName::On);
        let folder_before = snapshot(&root.join("n64")).unwrap();
        // The game runs until the player is told the removal waits for it, and closes it then.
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
        let done = remove_with(&root, Expansion::N64, &running(), &job, &settings);
        assert!(done.is_ok(), "{done:?}");
        assert_eq!(
            heard.holds(),
            [Told::Held(Hold::GameRunning), Told::Resumed]
        );
        // It held before it wrote its journal, with nothing moved.
        assert_eq!(
            *seen.lock().unwrap(),
            Some((Vec::<String>::new(), folder_before))
        );
        assert_eq!(heard.phases(), [CHECK_INSTALLED.0, REMOVE.0, CLEANUP.0]);
        assert_eq!(
            status(&root, Expansion::N64, &running()).state,
            ExpansionState::Absent
        );
        assert_eq!(leftovers(&root), Vec::<String>::new());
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
    type Laid = (TempDir, PathBuf);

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
    fn no_installation(alpha: bool) -> Laid {
        let dir = tempfile::tempdir().unwrap();
        let root = folder_in(dir.path(), "install");
        if alpha {
            make_alpha_markers(&root, &["installation.json"]).unwrap();
        }
        (dir, root)
    }

    /// Holds the plan of a removal of the N64 expansion and the removal itself to refuse the
    /// folder `lay` lays out by the rule `rule`, neither changing anything in it or beside it;
    /// `what` names the case.
    fn agree(what: &str, rule: &str, lay: &dyn Fn() -> Laid) {
        let (dir, root) = lay();
        let before = contents(dir.path());
        let settings = standing_in(&NoFaults, &FOLDERS);
        let planned = plan_change_with(
            &root,
            Expansion::N64,
            ChangeRequest::Remove,
            &running(),
            &settings,
        );
        match planned {
            Err(error) => assert_eq!(error.rule(), rule, "{what}: the plan's {error:?}"),
            Ok(plan) => panic!("{what}: {plan:?}"),
        }
        assert_eq!(contents(dir.path()), before, "{what}: the plan");
        match removed_with(&root, Expansion::N64, &settings) {
            Err(failure) => {
                assert_eq!(failure.error.rule(), rule, "{what}: {failure:?}");
                assert_eq!(failure.changes, Changes::None, "{what}");
            }
            Ok(done) => panic!("{what}: {done:?}"),
        }
        assert_eq!(contents(dir.path()), before, "{what}");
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
        let newer_receipt = |folder: &Path| {
            let path = folder.join(EXPANSION_RECEIPT);
            let mut receipt: Value = serde_json::from_slice(&fs::read(&path).unwrap()).unwrap();
            receipt["minLauncher"] = json!("9.0.0");
            fs::write(&path, pretty_json(&receipt)).unwrap();
        };
        let nothing = |folder: &Path| fs::remove_dir_all(folder).unwrap();
        let foreign = |folder: &Path| fs::remove_file(folder.join(EXPANSION_RECEIPT)).unwrap();
        let file_at_tree = |folder: &Path| {
            fs::write(folder.join(EXTRACTED_OFF), b"not a tree").unwrap();
        };
        let link_at_tree = |folder: &Path| {
            fs::remove_dir_all(folder.join(EXTRACTED)).unwrap();
            let elsewhere = folder.parent().unwrap().parent().unwrap().join("elsewhere");
            fs::create_dir(&elsewhere).unwrap();
            link_folder(&folder.join(EXTRACTED), &elsewhere).unwrap();
        };
        let saves_inside = |folder: &Path| {
            write_settings(folder.parent().unwrap(), &naming("n64/extracted/saves"));
        };
        let settings_unread = |folder: &Path| {
            let past = usize::try_from(MAX_JSON_LEN).unwrap() + 1;
            write_settings(folder.parent().unwrap(), &vec![b' '; past]);
        };
        let dump_inside = |folder: &Path| {
            let inside = folder.join(EXTRACTED).join("legends.z64");
            fs::write(&inside, b"a dump").unwrap();
            remembering(folder, &inside);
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
                changed(&link_at_tree)
            }),
            ("the saves inside the tree", "savesInside", &|| {
                changed(&saves_inside)
            }),
            ("settings past their bound", "settingsUnread", &|| {
                changed(&settings_unread)
            }),
            ("the remembered dump inside the tree", "dumpInside", &|| {
                changed(&dump_inside)
            }),
        ];
        for (what, rule, lay) in cases {
            agree(what, rule, lay);
        }
    }

    #[cfg(unix)]
    #[test]
    fn another_device_is_refused() {
        use std::os::unix::fs::MetadataExt;

        let (_dir, root) = installation();
        lay_out(&root, Expansion::N64, TreeName::On);
        let tree = tree_at(&root, Expansion::N64);
        let device_of = |path: &Path| -> io::Result<u64> {
            let device = fs::metadata(path)?.dev();
            Ok(if path == tree { device + 1 } else { device })
        };
        let settings = ExpansionSettings {
            device_of: &device_of,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        let planned = plan_change_with(
            &root,
            Expansion::N64,
            ChangeRequest::Remove,
            &running(),
            &settings,
        );
        assert!(
            matches!(&planned, Err(ExpansionError::OtherVolume { path }) if *path == tree),
            "{planned:?}"
        );
        let before = as_it_is(&root);
        match refused(
            removed_with(&root, Expansion::N64, &settings),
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
        use gdl_files::{PhaseId, Progress, RelPath};
        use windows_sys::Win32::System::Power::{ES_CONTINUOUS, ES_SYSTEM_REQUIRED};

        use crate::platform;

        /// A progress that reads the thread's requests as the removal's moves begin.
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
        lay_out(&root, Expansion::N64, TreeName::On);
        let before = platform::execution_state();
        let awake = Awake::default();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &awake,
        };
        let settings = standing_in(&NoFaults, &FOLDERS);
        remove_with(&root, Expansion::N64, &running(), &job, &settings).unwrap();
        assert_eq!(
            *awake.state.lock().unwrap(),
            Some(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)
        );
        assert_eq!(platform::execution_state(), before);
    }

    /// The variable that makes a run of this test program remove an expansion from the system's
    /// default error mode, in `fails_critical_errors_without_a_dialog`. Unset, as in a run of the
    /// tests, that part does nothing.
    #[cfg(windows)]
    const ERROR_MODE_CHILD: &str = "GDL_EXPANSION_REMOVE_ERROR_MODE_CHILD";

    /// The test that a child run of this program, started in the default error mode, runs alone.
    #[cfg(windows)]
    const REMOVING_TEST: &str = "expansions::remove::tests::removing_from_the_default_error_mode";

    /// The removal is made in a child started in the system's default error mode, which shows
    /// critical errors, as a launcher started from Explorer is.
    #[cfg(windows)]
    #[test]
    fn fails_critical_errors_without_a_dialog() {
        crate::default_error_mode::run_in_default_error_mode(REMOVING_TEST, ERROR_MODE_CHILD);
    }

    /// The child's part of `fails_critical_errors_without_a_dialog`: the expansion it removes is
    /// laid out by hand, so that no job has run in the child before the removal.
    #[cfg(windows)]
    #[test]
    fn removing_from_the_default_error_mode() {
        use gdl_files::{PhaseId, Progress, RelPath};
        use windows_sys::Win32::System::Diagnostics::Debug::SEM_FAILCRITICALERRORS;

        use crate::default_error_mode::{ERROR_MODE_CHECKED, started_in_default_error_mode};
        use crate::platform::error_mode;

        /// A progress that reads the process's error mode as the removal's first phase begins,
        /// before the removal looks at the folder.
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
        lay_out(&root, Expansion::N64, TreeName::On);
        let mode = Mode::default();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &mode,
        };
        let settings = standing_in(&NoFaults, &FOLDERS);
        remove_with(&root, Expansion::N64, &running(), &job, &settings).unwrap();
        // Critical errors fail calls from before the removal's first look on, and the rest of
        // the mode is as it was.
        let failing = started | SEM_FAILCRITICALERRORS;
        assert_eq!(*mode.at_phase.lock().unwrap(), Some(failing));
        assert_eq!(error_mode(), failing);
        // Removed before the exit, which runs no destructor.
        dir.close().unwrap();
        std::process::exit(ERROR_MODE_CHECKED);
    }
}
