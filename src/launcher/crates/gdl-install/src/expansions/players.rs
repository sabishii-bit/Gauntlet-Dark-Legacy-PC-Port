//! The player's own dumps installed into an installation the launcher made, as the trusted machine
//! that holds them runs it: each tree held to the one the extraction scripts wrote of the same
//! dump, its maps counted as the game's search lists them and its check found whole; then both
//! switched off and on, and removed. They read the player's files, so they are ignored but there,
//! and fail naming the variable to set where a dump or a tree is missing. The installation the two
//! installs make is kept in the folder a variable names, when it names one, so that the game's own
//! search can be run over what the launcher wrote.

use std::collections::BTreeMap;
use std::fs;
use std::io;
use std::path::{Path, PathBuf};
use std::sync::{Mutex, OnceLock, PoisonError};
use std::time::{Instant, SystemTime};

use gdl_extract::{Expansion, Trust};
use gdl_files::Cancel;
use gdl_fixtures::{
    EntryState, InstallFixture, PLAYERS_DREAMCAST_DISC_VARIABLE, PLAYERS_DREAMCAST_TREE_VARIABLE,
    PLAYERS_INSTALLATION_VARIABLE, PLAYERS_N64_ROM_VARIABLE, PLAYERS_N64_TREE_VARIABLE,
    RuntimeFiles, players_dreamcast_disc, players_dreamcast_tree, players_installation,
    players_n64_rom, players_n64_tree, snapshot, tree_entries,
};
use tempfile::TempDir;

use super::check::check_with;
use super::install::install_with;
use super::install::tests::{FOLDERS, as_it_is, leftovers, quiet, standing_in};
use super::journal::tests::running;
use super::remove::remove_with;
use super::remove::tests::outside;
use super::settings::ExpansionSettings;
use super::status::tests::installation;
use super::toggle::set_enabled_with;
use super::{
    EXTRACTED, EXTRACTED_OFF, ExpansionSource, ExpansionState, PlannedChange, TreeName, VerifiedBy,
    status,
};
use crate::catalog::{
    CopyPlace, LaunchRoots, UsedCopy, canonical, legends_maps, levels_below, shadow_report,
};
use crate::compat::{Access, MIN_LAUNCHER};
use crate::faults::NoFaults;
use crate::folder::InstallFolder;
use crate::install::{CONFIG_FOLDER, SAVES_FOLDER};
use crate::test_platform::this_platform;
use crate::utc::utc_text;

/// How many maps the game's search lists in the N64 tree of the player's cartridge.
const PLAYERS_N64_MAPS: usize = 34;

/// How many maps the game's search lists in the Dreamcast tree of the player's disc.
const PLAYERS_DREAMCAST_MAPS: usize = 41;

/// Two of the maps the game's search lists in the N64 tree of the player's cartridge, as the tree
/// spells them.
const N64_MAPS_NAMED: [&str; 2] = ["mount1", "tower2"];

/// Two of the maps the game's search lists in the Dreamcast tree of the player's disc, as the tree
/// spells them.
const DREAMCAST_MAPS_NAMED: [&str; 2] = ["levela1", "levelt1"];

/// The research tools' audio catalogue, which they write beside an N64 tree.
const AUDIO_CATALOG: &str = "audio-catalog.json";

/// The folder the research tools write a Dreamcast tree's audio into, beside it.
const AUDIO_WAV: &str = "audio-wav";

/// The product, the version and the area of the disc the Dreamcast expansion is installed from,
/// as its boot area records them.
const PLAYERS_DISC: (&str, &str, &str) = ("T9710N", "V1.003", "U");

/// A save of the test's own, kept where the game keeps a player's saves.
const SAVE: (&str, &[u8]) = ("hero.json", b"{\"level\": 12}");

/// Held by each test that installs into the installation these tests keep, for as long as it
/// installs and looks, so that none looks at what another is installing: the two may share one
/// installation, and the test harness may run them side by side.
static INSTALLING: Mutex<()> = Mutex::new(());

/// What an install of the player's dump installs, and what of it a test holds it to.
struct PlayersDump {
    /// The expansion.
    expansion: Expansion,
    /// How the test names it.
    what: &'static str,
    /// The dump, a ROM or a disc's sheet.
    dump: PathBuf,
    /// The tree the extraction scripts wrote of it.
    reference: PathBuf,
    /// Whether a path of the reference tree is one the research tools wrote beside it, which no
    /// install writes.
    research: fn(&str) -> bool,
    /// How far the install holds the dump to what it should be.
    verified: VerifiedBy,
    /// How many maps the game's search lists in its tree.
    maps: usize,
    /// Maps among them, by their names in the tree.
    named: [&'static str; 2],
}

impl PlayersDump {
    /// The player's N64 ROM and its tree, each failing, naming its variable, when it is not there.
    fn n64() -> PlayersDump {
        PlayersDump {
            expansion: Expansion::N64,
            what: "N64",
            dump: players_file(players_n64_rom(), PLAYERS_N64_ROM_VARIABLE, "N64 ROM"),
            reference: reference_tree(players_n64_tree(), PLAYERS_N64_TREE_VARIABLE, "N64"),
            research: |path| path == AUDIO_CATALOG,
            verified: VerifiedBy::Cartridge,
            maps: PLAYERS_N64_MAPS,
            named: N64_MAPS_NAMED,
        }
    }

    /// The cue sheet of the player's Dreamcast disc and its tree, each failing, naming its
    /// variable, when it is not there.
    fn dreamcast() -> PlayersDump {
        PlayersDump {
            expansion: Expansion::Dreamcast,
            what: "Dreamcast",
            dump: players_file(
                players_dreamcast_disc(),
                PLAYERS_DREAMCAST_DISC_VARIABLE,
                "Dreamcast disc's cue sheet",
            ),
            reference: reference_tree(
                players_dreamcast_tree(),
                PLAYERS_DREAMCAST_TREE_VARIABLE,
                "Dreamcast",
            ),
            research: |path| {
                path == AUDIO_WAV
                    || path
                        .strip_prefix(AUDIO_WAV)
                        .is_some_and(|below| below.starts_with('/'))
            },
            verified: VerifiedBy::Fingerprints,
            maps: PLAYERS_DREAMCAST_MAPS,
            named: DREAMCAST_MAPS_NAMED,
        }
    }
}

/// The player's file at `path`, which `variable` names; fails, naming the variable, when no file
/// is there.
#[track_caller]
fn players_file(path: PathBuf, variable: &str, what: &str) -> PathBuf {
    assert!(
        path.is_file(),
        "no {what} at {}: set {variable} to the player's own dump",
        path.display()
    );
    path
}

/// The tree the extraction scripts wrote of the player's dump at `path`, which `variable` names;
/// fails, naming the variable, when no folder is there.
#[track_caller]
fn reference_tree(path: PathBuf, variable: &str, what: &str) -> PathBuf {
    assert!(
        path.is_dir(),
        "no {what} tree at {}: set {variable} to the tree the extraction scripts wrote of the \
         player's dump",
        path.display()
    );
    path
}

/// The world beyond the folder as these tests give it: the dumps held to the trust a player's
/// installation is held to, in every build, and the receipts written by the system's clock; the
/// rest as the install tests give it.
fn players_settings() -> ExpansionSettings<'static> {
    ExpansionSettings {
        trust: Trust::shipped(),
        clock: &SystemTime::now,
        ..standing_in(&NoFaults, &FOLDERS)
    }
}

/// An installation of the standard runtime of the first launcher's version, laid out in `root`.
fn lay_out_base(root: &Path) -> io::Result<InstallFixture> {
    let runtime = RuntimeFiles::standard(this_platform().as_str(), MIN_LAUNCHER);
    InstallFixture::write(root, runtime)
}

/// The installation the player's dumps are installed into, and the folder of the test's own it
/// lies in, if any: the folder [`PLAYERS_INSTALLATION_VARIABLE`] names, which is kept, else a new
/// one in a folder of the test's own.
fn players_installation_root() -> (Option<TempDir>, PathBuf) {
    match players_installation() {
        Some(folder) => (None, kept_installation(folder)),
        None => {
            let (dir, root) = installation();
            (Some(dir), root)
        }
    }
}

/// The installation in the folder `folder`, laid out the first time a test of this run asks, so
/// that both installs go into the one installation. Fails, naming the variable that names it,
/// when the folder holds anything then: an installation an earlier run left is never installed
/// into again.
fn kept_installation(folder: PathBuf) -> PathBuf {
    static KEPT: OnceLock<PathBuf> = OnceLock::new();
    KEPT.get_or_init(|| {
        let empty = match fs::read_dir(&folder) {
            Ok(mut entries) => entries.next().is_none(),
            Err(error) if error.kind() == io::ErrorKind::NotFound => true,
            Err(error) => panic!(
                "{}: {}: set {PLAYERS_INSTALLATION_VARIABLE} to a folder that is absent or empty",
                folder.display(),
                error.kind()
            ),
        };
        assert!(
            empty,
            "{} is not empty: set {PLAYERS_INSTALLATION_VARIABLE} to a folder that is absent or \
             empty",
            folder.display()
        );
        lay_out_base(&folder)
            .unwrap_or_else(|error| panic!("{}: {}", folder.display(), error.kind()))
            .root
    })
    .clone()
}

/// Installs the player's dump `players` into the installation at `root`, asking the world through
/// `settings`, and holds the install to its receipt; gives how long it took.
#[track_caller]
fn install_players(root: &Path, players: &PlayersDump, settings: &ExpansionSettings<'_>) -> f64 {
    let what = players.what;
    let cancel = Cancel::default();
    let from = utc_text(SystemTime::now());
    let started = Instant::now();
    let done = install_with(
        root,
        players.expansion,
        &players.dump,
        &running(),
        &quiet(&cancel),
        settings,
    )
    .unwrap_or_else(|failure| {
        panic!(
            "the {what} install failed ({}): {failure}",
            failure.error.rule()
        )
    });
    let took = started.elapsed().as_secs_f64();
    let to = utc_text(SystemTime::now());
    assert_eq!(done.change, PlannedChange::Add, "{what}");
    assert_eq!(done.tree, TreeName::On, "{what}");
    assert_eq!(done.notices, [], "{what}");
    // The receipt records the dump it was installed from, how far it was held, and when: an
    // install's writing is its check.
    let receipt = &done.receipt;
    assert_eq!(receipt.verified, players.verified.as_str(), "{what}");
    assert!(receipt.intact, "{what}");
    assert!(
        from <= receipt.installed && receipt.installed <= to,
        "the {what} receipt says it was installed at {}, not between {from} and {to}",
        receipt.installed
    );
    assert_eq!(receipt.checked, receipt.installed, "{what}");
    match (&receipt.source, players.expansion) {
        (Some(ExpansionSource::Cartridge(_)), Expansion::N64) => {}
        (Some(ExpansionSource::Disc(disc)), Expansion::Dreamcast) => {
            assert_eq!(
                (
                    disc.product.as_str(),
                    disc.version.as_str(),
                    disc.area.as_str()
                ),
                PLAYERS_DISC
            );
        }
        (source, _) => panic!("the {what} receipt records another source: {source:?}"),
    }
    took
}

/// Holds the tree at `installed` to the reference tree at `reference`, path by path in letter case
/// and file by file, but for the entries of the reference that `research` picks out; gives how
/// many files it holds. A failure names counts and the first path of each difference, never what
/// a file holds.
#[track_caller]
fn assert_reference_tree(
    installed: &Path,
    reference: &Path,
    research: fn(&str) -> bool,
    what: &str,
) -> usize {
    let installed = tree_entries(installed);
    let mut expected = tree_entries(reference);
    expected.retain(|path, _| !research(path));
    let missing: Vec<&String> = expected
        .keys()
        .filter(|path| !installed.contains_key(*path))
        .collect();
    let unlisted: Vec<&String> = installed
        .keys()
        .filter(|path| !expected.contains_key(*path))
        .collect();
    let other: Vec<&String> = expected
        .iter()
        .filter(|(path, entry)| installed.get(*path).is_some_and(|found| found != *entry))
        .map(|(path, _)| path)
        .collect();
    assert!(
        missing.is_empty() && unlisted.is_empty() && other.is_empty(),
        "the {what} tree is not the reference tree: {} missing (first {:?}), {} not in it (first \
         {:?}), {} other (first {:?})",
        missing.len(),
        missing.first(),
        unlisted.len(),
        unlisted.first(),
        other.len(),
        other.first()
    );
    installed.values().filter(|entry| entry.is_some()).count()
}

/// Holds the game's search, started as the launcher starts the game in the installation at
/// `root`, to list the maps of the player's dump from the launcher's own tree, each in that
/// tree's place of maps.
#[track_caller]
fn assert_found(root: &Path, players: &PlayersDump) {
    let (expansion, what) = (players.expansion, players.what);
    let catalog = legends_maps(expansion, &LaunchRoots::of_installation(root))
        .unwrap_or_else(|| panic!("the game's search finds no {what} map"));
    let own = canonical(&levels_below(root, expansion)).unwrap();
    assert_eq!(catalog.levels, own, "{what}");
    assert_eq!(catalog.maps.len(), players.maps, "{what}");
    for map in &catalog.maps {
        assert_eq!(map.directory, own.join(&map.name), "{what}");
    }
    for named in players.named {
        assert!(
            catalog.maps.iter().any(|map| map.name == named),
            "no {what} map named {named}"
        );
    }
    assert_eq!(
        shadow_report(root, expansion),
        Some(UsedCopy {
            levels: own,
            place: CopyPlace::Own,
            maps: players.maps,
        }),
        "{what}"
    );
}

/// Checks the tree of the player's dump installed in the installation at `root`, asking the world
/// through `settings`, and holds it whole, with nothing beside it and its receipt's pins holding.
#[track_caller]
fn assert_checks_whole(root: &Path, players: &PlayersDump, settings: &ExpansionSettings<'_>) {
    let what = players.what;
    let cancel = Cancel::default();
    let checked = check_with(
        root,
        players.expansion,
        None,
        &running(),
        &quiet(&cancel),
        settings,
    )
    .unwrap_or_else(|failure| {
        panic!(
            "the {what} check failed ({}): {failure}",
            failure.error.rule()
        )
    });
    assert_eq!(checked.tree, TreeName::On, "{what}");
    let report = &checked.report;
    assert!(
        report.is_intact(),
        "the {what} tree's check found {} problems",
        report.damage.len()
    );
    assert!(
        report.extra.is_empty(),
        "the {what} tree holds {} extras",
        report.extra.len()
    );
    assert_eq!(checked.pins_hold, Some(true), "{what}");
    let receipt = checked.receipt.unwrap();
    assert!(receipt.intact, "{what}");
}

/// Installs the player's dump `players` into the installation these tests keep, holds the tree to
/// the reference tree, its maps to the game's search and the tree to its check, and tells how long
/// the install took.
fn installs_as_the_reference_tree_and_is_found(players: &PlayersDump) {
    // Another test that failed while it held the installation leaves it to this one as it stands.
    let _alone = INSTALLING.lock().unwrap_or_else(PoisonError::into_inner);
    let what = players.what;
    let (_dir, root) = players_installation_root();
    let settings = players_settings();
    let took = install_players(&root, players, &settings);
    let tree = root.join(players.expansion.as_str()).join(EXTRACTED);
    let files = assert_reference_tree(&tree, &players.reference, players.research, what);
    let found = status(&root, players.expansion, &running());
    assert_eq!(found.state, ExpansionState::On, "{what}: {found:?}");
    assert_eq!(found.trees, [TreeName::On], "{what}");
    assert_eq!(
        found.receipt.map(|receipt| receipt.verified),
        Some(players.verified.as_str().to_owned()),
        "{what}"
    );
    assert_found(&root, players);
    assert_checks_whole(&root, players, &settings);
    assert_eq!(leftovers(&root), Vec::<String>::new(), "{what}");
    assert_base_installed(&root, what);
    eprintln!(
        "{}: installed in {took:.1} s, {files} files as the reference tree's, {} maps found, \
         checked whole",
        players.expansion.as_str(),
        players.maps
    );
}

/// Holds the installation at `root` to stand as the launcher installed it, which it may change,
/// with the game's executable in place.
#[track_caller]
fn assert_base_installed(root: &Path, context: &str) {
    let installed = InstallFolder::at(root)
        .unwrap()
        .installed(&running())
        .unwrap_or_else(|error| panic!("{context}: {error}"));
    assert_eq!(installed.access, Access::Writable, "{context}");
    assert!(
        root.join(this_platform().executable()).is_file(),
        "{context}"
    );
}

/// What the game's own folders of the installation at `root` hold: its saves and its settings.
fn player_folders(root: &Path) -> [BTreeMap<PathBuf, EntryState>; 2] {
    [SAVES_FOLDER, CONFIG_FOLDER].map(|folder| snapshot(&root.join(folder)).unwrap())
}

/// Switches `expansion` in the installation at `root` on or off, asking the world through
/// `settings`, and holds it to stand as asked.
#[track_caller]
fn switch(root: &Path, expansion: Expansion, enabled: bool, settings: &ExpansionSettings<'_>) {
    let cancel = Cancel::default();
    let switched = set_enabled_with(
        root,
        expansion,
        enabled,
        &running(),
        &quiet(&cancel),
        settings,
    )
    .unwrap_or_else(|failure| {
        panic!(
            "{expansion:?} switched {enabled} failed ({}): {failure}",
            failure.error.rule()
        )
    });
    let (state, tree) = if enabled {
        (ExpansionState::On, TreeName::On)
    } else {
        (ExpansionState::Off, TreeName::Off)
    };
    assert!(switched.renamed, "{expansion:?}");
    assert_eq!(switched.notices, [], "{expansion:?}");
    assert_eq!(switched.status.state, state, "{expansion:?}");
    assert_eq!(switched.status.trees, [tree], "{expansion:?}");
}

#[test]
#[ignore = "needs the player's dump"]
fn the_players_n64_rom_installs_as_the_reference_tree_and_is_found() {
    installs_as_the_reference_tree_and_is_found(&PlayersDump::n64());
}

#[test]
#[ignore = "needs the player's dump"]
fn the_players_dreamcast_disc_installs_as_the_reference_tree_and_is_found() {
    installs_as_the_reference_tree_and_is_found(&PlayersDump::dreamcast());
}

#[test]
#[ignore = "needs the player's dump"]
fn the_players_expansions_switch_and_remove_round_trip() {
    let dumps = [PlayersDump::n64(), PlayersDump::dreamcast()];
    let (_dir, root) = installation();
    let (save, saved) = SAVE;
    fs::write(root.join(SAVES_FOLDER).join(save), saved).unwrap();
    let state_before = as_it_is(&root).state;
    let settings = players_settings();
    for players in &dumps {
        install_players(&root, players, &settings);
    }
    assert_base_installed(&root, "both installed");
    let folders_before = player_folders(&root);

    // Each switched off, its tree stands whole under the name the game passes by, and the game
    // finds no copy of the launcher's; on again, everything is as it was, byte for byte.
    for players in &dumps {
        let (expansion, what) = (players.expansion, players.what);
        let folder = root.join(expansion.as_str());
        let before = (tree_entries(&folder), outside(&root, expansion));
        let tree = tree_entries(&folder.join(EXTRACTED));
        switch(&root, expansion, false, &settings);
        assert!(!folder.join(EXTRACTED).exists(), "{what}");
        assert!(
            tree_entries(&folder.join(EXTRACTED_OFF)) == tree,
            "the {what} tree is not whole once off"
        );
        assert_ne!(
            shadow_report(&root, expansion).map(|used| used.place),
            Some(CopyPlace::Own),
            "{what}"
        );
        assert_base_installed(&root, &format!("{what} off"));
        switch(&root, expansion, true, &settings);
        assert!(
            (tree_entries(&folder), outside(&root, expansion)) == before,
            "the installation is not as it was once {what} is on again"
        );
        assert_eq!(
            shadow_report(&root, expansion).map(|used| used.place),
            Some(CopyPlace::Own),
            "{what}"
        );
        assert_base_installed(&root, &format!("{what} on again"));
        assert_eq!(leftovers(&root), Vec::<String>::new(), "{what}");
    }

    // Each removed, its folder goes, and the saves, the settings and the other expansion stand as
    // they were.
    for players in &dumps {
        let (expansion, what) = (players.expansion, players.what);
        let before = outside(&root, expansion);
        let cancel = Cancel::default();
        let removed = remove_with(&root, expansion, &running(), &quiet(&cancel), &settings)
            .unwrap_or_else(|failure| {
                panic!(
                    "the {what} removal failed ({}): {failure}",
                    failure.error.rule()
                )
            });
        assert_eq!(removed.kept, Vec::<String>::new(), "{what}");
        assert!(!root.join(expansion.as_str()).exists(), "{what}");
        assert!(
            outside(&root, expansion) == before,
            "the installation outside the {what} expansion is not as it was once it is removed"
        );
        assert_eq!(player_folders(&root), folders_before, "{what}");
        assert_eq!(
            status(&root, expansion, &running()).state,
            ExpansionState::Absent,
            "{what}"
        );
        assert_base_installed(&root, &format!("{what} removed"));
    }
    assert_eq!(fs::read(root.join(SAVES_FOLDER).join(save)).unwrap(), saved);
    // The launcher's state is as the base installation left it, but for the lock.
    assert_eq!(as_it_is(&root).state, state_before);
}
