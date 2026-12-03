//! What a change to an expansion never takes with a tree it moves: the player's dump it reads,
//! the dump its receipt remembers, and the folder the game keeps the player's saves in, as the
//! game's settings in the installation name it. Each place is compared with each name the change
//! moves canonically, name by name, as the system reaches it, so that a short name, a junction or
//! a substituted drive cannot pass for another folder. Nothing is changed.

use std::fs;
use std::path::{Path, PathBuf};

use gdl_extract::Expansion;
use gdl_files::{
    MAX_JSON_LEN, absolute_lexical, is_absent, read_bounded_following, strip_verbatim,
};
use serde_json::Value;

use super::ExpansionError;
use super::receipt::{ExpansionReceipt, ExpansionSource};
use crate::catalog::{canonical, lies_in};
use crate::install::{CONFIG_FOLDER, SAVES_FOLDER};

/// The game's settings in its installation, in [`CONFIG_FOLDER`].
pub(crate) const SETTINGS_FILE: &str = "settings.json";

/// The section of the game's settings that names where it keeps the player's saves.
const SAVE_SECTION: &str = "save";

/// The key of that section that names the folder.
const SAVE_DIRECTORY: &str = "directory";

/// The mark an editor may write at the start of a file of UTF-8 text, which the game's reader of
/// its settings passes over.
const UTF8_BYTE_ORDER_MARK: &[u8] = b"\xEF\xBB\xBF";

/// What a change would take with a tree that the player keeps, or why that cannot be told.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PlayerFiles {
    /// The player's dump: the one the change reads, or the one the receipt remembers.
    Dump,
    /// The folder the game keeps the player's saves in.
    Saves,
    /// The game's settings, which name that folder, could not be read.
    Settings,
}

impl PlayerFiles {
    /// Every kind.
    pub const ALL: [PlayerFiles; 3] =
        [PlayerFiles::Dump, PlayerFiles::Saves, PlayerFiles::Settings];

    /// The refusal's stable machine name, in camelCase, for reports and logs.
    pub fn rule(self) -> &'static str {
        match self {
            PlayerFiles::Dump => "dumpInside",
            PlayerFiles::Saves => "savesInside",
            PlayerFiles::Settings => "settingsUnread",
        }
    }

    /// What a refusal for it says, in English, before the path it names.
    pub(super) fn told(self) -> &'static str {
        match self {
            PlayerFiles::Dump => "The dump lies inside what this change would move",
            PlayerFiles::Saves => "The save folder lies inside what this change would move",
            PlayerFiles::Settings => {
                "The game's settings cannot be read, so where its saves lie cannot be told"
            }
        }
    }
}

/// Refuses a change to `expansion` in the installation at `root` that moves the names `moved` of
/// the expansion's folder when what the player keeps lies at or below one of them: a file of
/// `dump`, the dump the change reads; the dump `receipt` remembers, and for a disc each track file
/// beside its sheet; or the folder the game keeps the saves in. That folder is the one the game's
/// settings, `config/settings.json`, name, read as the game reads them, following a link: nothing
/// there, a folder there, or settings that name none mean the game's own `saves`, and settings the
/// system will not let be read, or longer than [`MAX_JSON_LEN`] bytes, refuse the change, since
/// where the saves lie cannot then be told. A change that moves nothing is never refused, and
/// reads nothing.
///
/// Each place is compared as the system reaches it, following links and `..`, and as it reads
/// made absolute with its `.` and `..` folded by name, the longest beginning of it that exists
/// made canonical: either form at or below a moved name refuses. Names are compared one by one,
/// on Windows the same but for ASCII letter case.
pub(crate) fn refuse_player_files(
    root: &Path,
    expansion: Expansion,
    moved: &[&str],
    dump: &[PathBuf],
    receipt: Option<&ExpansionReceipt>,
) -> Result<(), ExpansionError> {
    if moved.is_empty() {
        return Ok(());
    }
    let folder = root.join(expansion.as_str());
    let moved: Vec<PathBuf> = moved
        .iter()
        .flat_map(|name| forms(&folder.join(name)))
        .collect();
    let inside = |place: &Path| {
        forms(place)
            .iter()
            .any(|form| moved.iter().any(|name| lies_in(form, name)))
    };
    let refused = |what, path: &Path| ExpansionError::PlayerFilesInside {
        what,
        path: path.to_path_buf(),
    };
    for path in dump.iter().cloned().chain(remembered(receipt)) {
        if inside(&path) {
            return Err(refused(PlayerFiles::Dump, &path));
        }
    }
    let saves = save_folder(root)?;
    if inside(&saves) {
        return Err(refused(PlayerFiles::Saves, &saves));
    }
    Ok(())
}

/// The forms `path` is compared in: as the system reaches it, when it exists, and as it reads,
/// made canonical as far as it exists; or, when neither can be made, as it reads made absolute,
/// or as it is.
fn forms(path: &Path) -> Vec<PathBuf> {
    let reached = fs::canonicalize(path)
        .ok()
        .map(|found| strip_verbatim(&found));
    let read = canonical(path);
    let mut forms: Vec<PathBuf> = reached.into_iter().chain(read).collect();
    if forms.is_empty() {
        forms.push(absolute_lexical(path).unwrap_or_else(|_| path.to_path_buf()));
    }
    forms
}

/// The files of the dump `receipt` remembers: its path, a cartridge's ROM or a disc's sheet, and
/// for a disc each track file the receipt records beside the sheet.
fn remembered(receipt: Option<&ExpansionReceipt>) -> Vec<PathBuf> {
    let Some(receipt) = receipt else {
        return Vec::new();
    };
    let Some(path) = receipt.remembered_path().map(PathBuf::from) else {
        return Vec::new();
    };
    let tracks = match &receipt.source {
        Some(ExpansionSource::Disc(disc)) => {
            let folder = path.parent().unwrap_or(Path::new(""));
            disc.tracks
                .iter()
                .map(|(name, _)| folder.join(name))
                .collect()
        }
        Some(ExpansionSource::Cartridge(_)) | None => Vec::new(),
    };
    std::iter::once(path).chain(tracks).collect()
}

/// The folder the game in the installation at `root` keeps the player's saves in, read as the
/// game reads it: the folder its settings, `config/settings.json` read following a link, name as
/// `save.directory`, joined to `root` as the game joins it; or the game's own `saves` when
/// nothing is there, something that is no file is there, or the settings name no folder. Settings
/// the system will not let be read, or longer than [`MAX_JSON_LEN`] bytes, are refused as
/// [`ExpansionError::PlayerFilesInside`] for [`PlayerFiles::Settings`], since where the saves lie
/// cannot then be told. Nothing is changed.
pub fn save_folder(root: &Path) -> Result<PathBuf, ExpansionError> {
    let settings = root.join(CONFIG_FOLDER).join(SETTINGS_FILE);
    let default = root.join(SAVES_FOLDER);
    let unread = || ExpansionError::PlayerFilesInside {
        what: PlayerFiles::Settings,
        path: settings.clone(),
    };
    let metadata = match fs::metadata(&settings) {
        Ok(metadata) => metadata,
        Err(error) if is_absent(&error) => return Ok(default),
        Err(_) => return Err(unread()),
    };
    // The game reads no folder, nor anything else that is no file, as its settings, and keeps
    // its defaults.
    if !metadata.is_file() {
        return Ok(default);
    }
    // Read as the game opens them, following a link; what took the name since, a read the system
    // refuses and settings past the bound leave where the saves lie untold.
    let bytes = read_bounded_following(&settings, MAX_JSON_LEN).map_err(|_| unread())?;
    // Read as the game reads its settings, which passes over a byte order mark at the start.
    let text = bytes.strip_prefix(UTF8_BYTE_ORDER_MARK).unwrap_or(&bytes);
    let named = serde_json::from_slice::<Value>(text)
        .ok()
        .and_then(|settings| {
            let directory = settings.get(SAVE_SECTION)?.get(SAVE_DIRECTORY)?.as_str()?;
            (!directory.is_empty()).then(|| PathBuf::from(directory))
        });
    Ok(named.map_or(default, |directory| beside(root, &directory)))
}

/// The folder `named` taken as the game takes a save folder its settings name, beside its
/// executable in `root`: one named absolute as it is, any other below `root`. On Windows a name
/// that gives a drive but no folder at its root, `C:saves`, is below `root` when `root` lies on
/// that drive, as the game joins it, and taken as it is otherwise.
fn beside(root: &Path, named: &Path) -> PathBuf {
    #[cfg(windows)]
    {
        let mut components = named.components();
        if !named.has_root()
            && let Some(drive) = components.next().and_then(drive_of)
            && root
                .components()
                .next()
                .and_then(drive_of)
                .is_some_and(|at| at.eq_ignore_ascii_case(&drive))
        {
            return root.join(components.as_path());
        }
    }
    root.join(named)
}

/// The drive letter `component` names, when it is a path's beginning that names one.
#[cfg(windows)]
fn drive_of(component: std::path::Component<'_>) -> Option<u8> {
    use std::path::{Component, Prefix};

    match component {
        Component::Prefix(prefix) => match prefix.kind() {
            Prefix::Disk(drive) | Prefix::VerbatimDisk(drive) => Some(drive),
            _ => None,
        },
        _ => None,
    }
}

#[cfg(test)]
pub(super) mod tests {
    use std::fs;
    use std::path::{Path, PathBuf};

    use gdl_extract::Expansion;
    use gdl_files::MAX_JSON_LEN;
    use gdl_fixtures::{link_folder, pretty_json};
    use serde_json::json;

    use super::{
        PlayerFiles, SETTINGS_FILE, UTF8_BYTE_ORDER_MARK, refuse_player_files, save_folder,
    };
    use crate::expansions::receipt::{ExpansionReceipt, ExpansionSource};
    use crate::expansions::status::tests::{install, installation};
    use crate::expansions::{
        EXPANSION_RECEIPT, EXTRACTED, EXTRACTED_OFF, ExpansionError, TreeName,
    };
    use crate::install::{CONFIG_FOLDER, SAVES_FOLDER};

    /// What a removal of a tree that is on, with its receipt, moves.
    const REMOVED: [&str; 2] = [EXTRACTED, EXPANSION_RECEIPT];

    /// What switching a tree that is on off moves.
    const SWITCHED: [&str; 1] = [EXTRACTED];

    /// Writes `settings` as the game's settings in the installation at `root`.
    pub(in crate::expansions) fn write_settings(root: &Path, settings: &[u8]) -> PathBuf {
        let config = root.join(CONFIG_FOLDER);
        fs::create_dir_all(&config).unwrap();
        let path = config.join(SETTINGS_FILE);
        fs::write(&path, settings).unwrap();
        path
    }

    /// The settings that name `directory` as the save folder.
    pub(in crate::expansions) fn naming(directory: &str) -> Vec<u8> {
        pretty_json(&json!({"save": {"directory": directory, "slots": 8}}))
    }

    /// Checks that `result` refused the change for `what`, at `path`.
    #[track_caller]
    fn assert_refused(result: Result<(), ExpansionError>, what: PlayerFiles, path: &Path) {
        match result {
            Err(ExpansionError::PlayerFilesInside {
                what: found,
                path: at,
            }) => {
                assert_eq!((found, at.as_path()), (what, path));
            }
            other => panic!("{other:?}"),
        }
    }

    /// `receipt` remembering the dump at `path`.
    fn remembering(mut receipt: ExpansionReceipt, path: &Path) -> ExpansionReceipt {
        let path = Some(path.to_string_lossy().into_owned());
        match receipt.source.as_mut().expect("a source") {
            ExpansionSource::Cartridge(cartridge) => cartridge.path = path,
            ExpansionSource::Disc(disc) => disc.path = path,
        }
        receipt
    }

    #[test]
    fn a_dump_inside_the_tree_refuses_a_repair() {
        let (_dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        let rom = root.join("n64").join(EXTRACTED).join("legends.z64");
        fs::write(&rom, b"a dump").unwrap();
        let repaired = refuse_player_files(
            &root,
            Expansion::N64,
            &REMOVED,
            std::slice::from_ref(&rom),
            None,
        );
        assert_refused(repaired, PlayerFiles::Dump, &rom);
        // Given by a path that steps into the tree through `..`, it is found all the same.
        let stepping = root.join("n64").join("..").join("n64").join(EXTRACTED);
        let stepping = stepping.join("legends.z64");
        let repaired = refuse_player_files(
            &root,
            Expansion::N64,
            &REMOVED,
            std::slice::from_ref(&stepping),
            None,
        );
        assert_refused(repaired, PlayerFiles::Dump, &stepping);
    }

    #[test]
    fn a_track_file_inside_refuses_it() {
        let (_dir, root) = installation();
        install(&root, Expansion::Dreamcast, TreeName::Off);
        let dumps = root.parent().unwrap().join("dumps");
        fs::create_dir(&dumps).unwrap();
        let sheet = dumps.join("full.cue");
        fs::write(&sheet, b"FILE").unwrap();
        let track = root
            .join("dreamcast")
            .join(EXTRACTED_OFF)
            .join("track3.bin");
        fs::write(&track, b"a track").unwrap();
        let moved = [EXTRACTED_OFF, EXPANSION_RECEIPT];
        let files = [sheet.clone(), track.clone()];
        let repaired = refuse_player_files(&root, Expansion::Dreamcast, &moved, &files, None);
        assert_refused(repaired, PlayerFiles::Dump, &track);
        // The sheet alone, beside the installation, takes nothing with it.
        let sheet_alone = refuse_player_files(&root, Expansion::Dreamcast, &moved, &[sheet], None);
        assert!(sheet_alone.is_ok(), "{sheet_alone:?}");
    }

    #[test]
    fn a_save_folder_inside_refuses_a_removal() {
        let (_dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        write_settings(&root, &naming("n64/extracted/saves"));
        let saves = root.join("n64/extracted/saves");
        let removed = refuse_player_files(&root, Expansion::N64, &REMOVED, &[], None);
        assert_refused(removed, PlayerFiles::Saves, &saves);
        // Moving the receipt alone takes no save with it.
        let receipt = refuse_player_files(&root, Expansion::N64, &[EXPANSION_RECEIPT], &[], None);
        assert!(receipt.is_ok(), "{receipt:?}");
    }

    #[test]
    fn a_save_folder_inside_refuses_a_switch() {
        let (_dir, root) = installation();
        install(&root, Expansion::Dreamcast, TreeName::On);
        let saves = root.join("dreamcast").join(EXTRACTED).join("saves");
        fs::create_dir(&saves).unwrap();
        // Named absolute, as the game takes such a name.
        write_settings(&root, &naming(&saves.to_string_lossy()));
        let switched = refuse_player_files(&root, Expansion::Dreamcast, &SWITCHED, &[], None);
        assert_refused(switched, PlayerFiles::Saves, &saves);
    }

    #[test]
    fn a_remembered_dump_inside_refuses_a_switch() {
        let (_dir, root) = installation();
        for expansion in Expansion::ALL {
            let receipt = install(&root, expansion, TreeName::On);
            let inside = root.join(expansion.as_str()).join(EXTRACTED).join("dump");
            let receipt = remembering(receipt, &inside);
            let switched = refuse_player_files(&root, expansion, &SWITCHED, &[], Some(&receipt));
            assert_refused(switched, PlayerFiles::Dump, &inside);
        }
        // A disc's track file beside its remembered sheet counts as the dump too.
        let receipt = install(&root, Expansion::Dreamcast, TreeName::On);
        let tree = root.join("dreamcast").join(EXTRACTED);
        let receipt = remembering(receipt, &tree.join("..").join("..").join("full.cue"));
        let Some(ExpansionSource::Disc(disc)) = &receipt.source else {
            panic!("{receipt:?}");
        };
        assert_eq!(disc.tracks[0].0, "track3.bin");
        let mut inside = receipt.clone();
        if let Some(ExpansionSource::Disc(disc)) = &mut inside.source {
            disc.tracks[0].0 = format!("{}/{EXTRACTED}/track3.bin", Expansion::Dreamcast.as_str());
        }
        let switched =
            refuse_player_files(&root, Expansion::Dreamcast, &SWITCHED, &[], Some(&inside));
        assert!(
            matches!(
                switched,
                Err(ExpansionError::PlayerFilesInside {
                    what: PlayerFiles::Dump,
                    ..
                })
            ),
            "{switched:?}"
        );
        // Beside the installation, nothing is taken.
        let beside =
            refuse_player_files(&root, Expansion::Dreamcast, &SWITCHED, &[], Some(&receipt));
        assert!(beside.is_ok(), "{beside:?}");
    }

    #[test]
    fn an_absolute_save_folder_elsewhere_refuses_nothing() {
        let (dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        let elsewhere = dir.path().join("saves");
        write_settings(&root, &naming(&elsewhere.to_string_lossy()));
        assert_eq!(save_folder(&root).unwrap(), elsewhere);
        let removed = refuse_player_files(&root, Expansion::N64, &REMOVED, &[], None);
        assert!(removed.is_ok(), "{removed:?}");
    }

    #[test]
    fn a_settings_file_that_is_not_json_means_the_default_folder() {
        let (_dir, root) = installation();
        let default = root.join(SAVES_FOLDER);
        // No settings at all, settings that are no JSON, that name no folder, or an empty one, or
        // a folder in the settings' place: the game keeps its own.
        assert_eq!(save_folder(&root).unwrap(), default);
        for settings in [
            b"not json".to_vec(),
            pretty_json(&json!({"audio": {"masterVolume": 1}})),
            pretty_json(&json!({"save": {"directory": ""}})),
            pretty_json(&json!({"save": {"directory": 7}})),
            pretty_json(&json!({"save": "saves"})),
        ] {
            write_settings(&root, &settings);
            assert_eq!(save_folder(&root).unwrap(), default);
        }
        let settings = root.join(CONFIG_FOLDER).join(SETTINGS_FILE);
        fs::remove_file(&settings).unwrap();
        fs::create_dir(&settings).unwrap();
        assert_eq!(save_folder(&root).unwrap(), default);
        // A name of its own is taken beside the executable.
        fs::remove_dir(&settings).unwrap();
        write_settings(&root, &naming("Saved Games"));
        assert_eq!(save_folder(&root).unwrap(), root.join("Saved Games"));
    }

    #[test]
    fn settings_that_begin_with_a_byte_order_mark_are_read_as_the_game_reads_them() {
        let (_dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        let marked = |settings: &[u8]| [UTF8_BYTE_ORDER_MARK, settings].concat();
        write_settings(&root, &marked(&naming("n64/extracted/saves")));
        let saves = root.join("n64/extracted/saves");
        assert_eq!(save_folder(&root).unwrap(), saves);
        let removed = refuse_player_files(&root, Expansion::N64, &REMOVED, &[], None);
        assert_refused(removed, PlayerFiles::Saves, &saves);
        let switched = refuse_player_files(&root, Expansion::N64, &SWITCHED, &[], None);
        assert_refused(switched, PlayerFiles::Saves, &saves);
        // Marked settings that name no folder, and a mark alone, mean the game's own.
        for settings in [
            marked(&pretty_json(&json!({"audio": {"masterVolume": 1}}))),
            marked(b""),
        ] {
            write_settings(&root, &settings);
            assert_eq!(save_folder(&root).unwrap(), root.join(SAVES_FOLDER));
        }
    }

    #[cfg(windows)]
    #[test]
    fn a_save_folder_named_by_its_drive_alone_is_joined_as_the_game_joins_it() {
        use std::path::{Component, Prefix};

        let (_dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        let Some(Component::Prefix(prefix)) = root.components().next() else {
            panic!("{}", root.display());
        };
        let Prefix::Disk(drive) = prefix.kind() else {
            panic!("{}", root.display());
        };
        // On the installation's drive, in either letter case, below the installation.
        for letter in [drive.to_ascii_uppercase(), drive.to_ascii_lowercase()] {
            let named = format!("{}:n64\\extracted\\saves", char::from(letter));
            write_settings(&root, &naming(&named));
            let saves = root.join("n64\\extracted\\saves");
            assert_eq!(save_folder(&root).unwrap(), saves, "{named}");
            let removed = refuse_player_files(&root, Expansion::N64, &REMOVED, &[], None);
            assert_refused(removed, PlayerFiles::Saves, &saves);
        }
        // On another drive, as it is named.
        let other = if drive.eq_ignore_ascii_case(&b'Q') {
            'R'
        } else {
            'Q'
        };
        let named = format!("{other}:saves");
        write_settings(&root, &naming(&named));
        assert_eq!(save_folder(&root).unwrap(), PathBuf::from(&named));
    }

    #[cfg(unix)]
    #[test]
    fn a_dump_named_through_a_link_and_back_out_is_where_the_system_finds_it() {
        let (_dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        let tree = root.join("n64").join(EXTRACTED);
        fs::create_dir(tree.join("sub")).unwrap();
        fs::write(tree.join("legends.z64"), b"a dump").unwrap();
        let link = root.join("link");
        link_folder(&link, &tree.join("sub")).unwrap();
        // Read by its names, it lies beside the installation's folders; the system steps back out
        // of the link's target, into the tree.
        let rom = link.join("..").join("legends.z64");
        let repaired = refuse_player_files(
            &root,
            Expansion::N64,
            &REMOVED,
            std::slice::from_ref(&rom),
            None,
        );
        assert_refused(repaired, PlayerFiles::Dump, &rom);
    }

    #[test]
    fn a_settings_file_past_its_bound_refuses() {
        let (_dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        let mut settings = naming("saves");
        settings.resize(usize::try_from(MAX_JSON_LEN).unwrap() + 1, b' ');
        let path = write_settings(&root, &settings);
        let removed = refuse_player_files(&root, Expansion::N64, &REMOVED, &[], None);
        assert_refused(removed, PlayerFiles::Settings, &path);
        // At the bound, it reads.
        settings.truncate(usize::try_from(MAX_JSON_LEN).unwrap());
        write_settings(&root, &settings);
        assert_eq!(save_folder(&root).unwrap(), root.join("saves"));
        // An install moves nothing, so reads nothing either.
        settings.resize(usize::try_from(MAX_JSON_LEN).unwrap() + 1, b' ');
        write_settings(&root, &settings);
        assert!(refuse_player_files(&root, Expansion::N64, &[], &[], None).is_ok());
    }

    #[cfg(unix)]
    #[test]
    fn settings_the_system_will_not_let_be_read_refuse() {
        let (_dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        let path = write_settings(&root, &naming("saves"));
        let denied = gdl_fixtures::DeniedAccess::deny(&[&root.join(CONFIG_FOLDER)]).unwrap();
        if fs::metadata(&path).is_ok() {
            eprintln!("skipped the settings that cannot be read: this user reads any, as root");
            return;
        }
        let removed = refuse_player_files(&root, Expansion::N64, &REMOVED, &[], None);
        drop(denied);
        assert_refused(removed, PlayerFiles::Settings, &path);
    }

    #[test]
    fn a_dump_beside_the_tree_refuses_nothing() {
        let (_dir, root) = installation();
        let receipt = install(&root, Expansion::N64, TreeName::On);
        let beside = root.join("n64").join("rom.z64");
        fs::write(&beside, b"a dump").unwrap();
        let receipt = remembering(receipt, &beside);
        // Nor does a name that begins as the tree's does.
        let alike = root.join("n64").join("extracted2").join("rom.z64");
        fs::create_dir(alike.parent().unwrap()).unwrap();
        fs::write(&alike, b"a dump").unwrap();
        let repaired = refuse_player_files(
            &root,
            Expansion::N64,
            &REMOVED,
            &[beside, alike],
            Some(&receipt),
        );
        assert!(repaired.is_ok(), "{repaired:?}");
    }

    #[test]
    fn settings_reached_through_a_link_are_read_as_the_game_reads_them() {
        // The game's config folder a link to a folder elsewhere, as the game follows it: its
        // settings there name the save folder inside the tree.
        let (dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        let config = root.join(CONFIG_FOLDER);
        let kept = dir.path().join("kept-config");
        if config.exists() {
            fs::rename(&config, &kept).unwrap();
        } else {
            fs::create_dir(&kept).unwrap();
        }
        fs::write(kept.join(SETTINGS_FILE), naming("n64/extracted/saves")).unwrap();
        link_folder(&config, &kept).unwrap();
        let saves = root.join("n64/extracted/saves");
        let removed = refuse_player_files(&root, Expansion::N64, &REMOVED, &[], None);
        assert_refused(removed, PlayerFiles::Saves, &saves);
    }

    #[test]
    fn a_save_folder_named_through_a_link_inside_refuses() {
        let (_dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        let elsewhere = root.join("elsewhere");
        link_folder(&elsewhere, &root.join("n64").join(EXTRACTED)).unwrap();
        write_settings(&root, &naming("elsewhere/saves"));
        let saves = root.join("elsewhere/saves");
        let removed = refuse_player_files(&root, Expansion::N64, &REMOVED, &[], None);
        assert_refused(removed, PlayerFiles::Saves, &saves);
        // A dump reached through the link is found inside too.
        let rom = elsewhere.join("legends.z64");
        fs::write(&rom, b"a dump").unwrap();
        let repaired = refuse_player_files(
            &root,
            Expansion::N64,
            &SWITCHED,
            std::slice::from_ref(&rom),
            None,
        );
        assert_refused(repaired, PlayerFiles::Dump, &rom);
    }

    #[cfg(windows)]
    #[test]
    fn the_comparison_folds_letter_case() {
        let (_dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        let rom = root.join("N64").join("EXTRACTED").join("rom.z64");
        fs::write(&rom, b"a dump").unwrap();
        let repaired = refuse_player_files(
            &root,
            Expansion::N64,
            &REMOVED,
            std::slice::from_ref(&rom),
            None,
        );
        assert_refused(repaired, PlayerFiles::Dump, &rom);
        // A save folder not made yet, named in another case, is found by its names alone.
        write_settings(&root, &naming("N64\\Extracted\\Saves"));
        let removed = refuse_player_files(&root, Expansion::N64, &REMOVED, &[], None);
        assert_refused(
            removed,
            PlayerFiles::Saves,
            &root.join("N64\\Extracted\\Saves"),
        );
    }

    #[test]
    fn every_kind_has_its_rule() {
        let rules: Vec<&str> = PlayerFiles::ALL
            .into_iter()
            .map(PlayerFiles::rule)
            .collect();
        assert_eq!(rules, ["dumpInside", "savesInside", "settingsUnread"]);
    }
}
