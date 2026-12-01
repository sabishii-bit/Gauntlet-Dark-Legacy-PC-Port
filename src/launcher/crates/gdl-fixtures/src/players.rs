//! Where the trusted machine keeps the player's own files for the tests that read them, which are
//! ignored everywhere else: the Legends dumps and the trees the extraction scripts wrote of them,
//! the extracted GameCube disc and its image, and the folder the expansion tests keep the
//! installation they make in, for the game's own tests to read. Each is the place a variable of
//! the environment names, an empty one naming nothing; a dump or a tree, unnamed, is the one under
//! the repository's `assets/`, which git ignores.

use std::env;
use std::path::PathBuf;

/// The variable that names the player's own N64 ROM for the tests that need it.
pub const PLAYERS_N64_ROM_VARIABLE: &str = "GDL_LEGENDS_N64_ROM";

/// The variable that names the player's own Dreamcast disc for the tests that need it: the cue
/// sheet of its dump.
pub const PLAYERS_DREAMCAST_DISC_VARIABLE: &str = "GDL_LEGENDS_DREAMCAST_DISC";

/// The variable that names the N64 tree the extraction scripts wrote of the player's own
/// cartridge, for the tests that need it.
pub const PLAYERS_N64_TREE_VARIABLE: &str = "GDL_LEGENDS_N64_TREE";

/// The variable that names the Dreamcast tree the extraction scripts wrote of the player's own
/// disc, for the tests that need it.
pub const PLAYERS_DREAMCAST_TREE_VARIABLE: &str = "GDL_LEGENDS_DREAMCAST_TREE";

/// The variable that names the player's extracted GameCube disc for the tests that need it: the
/// folder that holds its `Gauntlet` and `carddemo` trees.
pub const PLAYERS_GAMECUBE_TREE_VARIABLE: &str = "GDL_GAMECUBE_TREE";

/// The variable that names the player's own GameCube disc image, an ISO or a CISO: it has no
/// default, since the repository's assets hold no image.
pub const PLAYERS_GAMECUBE_IMAGE_VARIABLE: &str = "GDL_GAMECUBE_IMAGE";

/// The variable that names the folder where the ignored expansion tests keep the installation
/// they make, for the game's own catalog case to read.
pub const PLAYERS_INSTALLATION_VARIABLE: &str = "GDL_LEGENDS_INSTALLATION";

/// The repository's root, from this crate's folder.
const REPOSITORY_ROOT: &str = concat!(env!("CARGO_MANIFEST_DIR"), "/../../../..");

/// Where the player's N64 ROM lies in the repository's assets, when its variable names no other
/// place.
const N64_ROM_IN_ASSETS: &str = "assets/n64/Gauntlet Legends (USA).z64";

/// Where the player's Dreamcast disc lies in the repository's assets, when its variable names no
/// other place.
const DREAMCAST_DISC_IN_ASSETS: &str =
    "assets/dreamcast/Gauntlet Legends (USA)/Gauntlet Legends (USA).cue";

/// Where the N64 tree of the player's cartridge lies in the repository's assets, when its
/// variable names no other place.
const N64_TREE_IN_ASSETS: &str = "assets/n64/extracted";

/// Where the Dreamcast tree of the player's disc lies in the repository's assets, when its
/// variable names no other place.
const DREAMCAST_TREE_IN_ASSETS: &str = "assets/dreamcast/extracted";

/// Where the player's extracted GameCube disc lies in the repository's assets, when its variable
/// names no other place.
const GAMECUBE_TREE_IN_ASSETS: &str = "assets/GUNE5D";

/// The repository's root folder: it holds the `assets/` the player's files lie in when no
/// variable names another place, and the `build/` folder a test of them may make what it needs
/// in.
pub fn repository_root() -> PathBuf {
    PathBuf::from(REPOSITORY_ROOT)
}

/// The player's own N64 ROM: the file [`PLAYERS_N64_ROM_VARIABLE`] names, else the one in the
/// repository's assets, whether or not it is there.
pub fn players_n64_rom() -> PathBuf {
    named_or_in_assets(PLAYERS_N64_ROM_VARIABLE, N64_ROM_IN_ASSETS)
}

/// The cue sheet of the player's own Dreamcast disc: the file
/// [`PLAYERS_DREAMCAST_DISC_VARIABLE`] names, else the one in the repository's assets, whether or
/// not it is there.
pub fn players_dreamcast_disc() -> PathBuf {
    named_or_in_assets(PLAYERS_DREAMCAST_DISC_VARIABLE, DREAMCAST_DISC_IN_ASSETS)
}

/// The N64 tree the extraction scripts wrote of the player's cartridge: the folder
/// [`PLAYERS_N64_TREE_VARIABLE`] names, else the one in the repository's assets, whether or not
/// it is there.
pub fn players_n64_tree() -> PathBuf {
    named_or_in_assets(PLAYERS_N64_TREE_VARIABLE, N64_TREE_IN_ASSETS)
}

/// The Dreamcast tree the extraction scripts wrote of the player's disc: the folder
/// [`PLAYERS_DREAMCAST_TREE_VARIABLE`] names, else the one in the repository's assets, whether or
/// not it is there.
pub fn players_dreamcast_tree() -> PathBuf {
    named_or_in_assets(PLAYERS_DREAMCAST_TREE_VARIABLE, DREAMCAST_TREE_IN_ASSETS)
}

/// The player's extracted GameCube disc: the folder [`PLAYERS_GAMECUBE_TREE_VARIABLE`] names,
/// else the one in the repository's assets, whether or not it is there.
pub fn players_gamecube_tree() -> PathBuf {
    named_or_in_assets(PLAYERS_GAMECUBE_TREE_VARIABLE, GAMECUBE_TREE_IN_ASSETS)
}

/// The player's own GameCube disc image, which [`PLAYERS_GAMECUBE_IMAGE_VARIABLE`] names. Panics,
/// naming the variable, when it is unset or empty, or names no file.
pub fn players_gamecube_image() -> PathBuf {
    let image = named(PLAYERS_GAMECUBE_IMAGE_VARIABLE).unwrap_or_else(|| {
        panic!("set {PLAYERS_GAMECUBE_IMAGE_VARIABLE} to the player's GameCube disc image")
    });
    assert!(
        image.is_file(),
        "no disc image at {}: set {PLAYERS_GAMECUBE_IMAGE_VARIABLE} to the player's GameCube disc \
         image",
        image.display()
    );
    image
}

/// The folder [`PLAYERS_INSTALLATION_VARIABLE`] names, when it is set and not empty: where the
/// ignored expansion tests keep the installation they make of the player's dumps, whether or not
/// it is there yet. Panics, naming the variable, when it names no absolute path, which a test would
/// take in its own working folder: its crate's, among the repository's sources.
pub fn players_installation() -> Option<PathBuf> {
    let installation = named(PLAYERS_INSTALLATION_VARIABLE)?;
    assert!(
        installation.is_absolute(),
        "{PLAYERS_INSTALLATION_VARIABLE} names {}, no absolute path: set it to the absolute path \
         of the folder the installation is kept in",
        installation.display()
    );
    Some(installation)
}

/// The place the variable `variable` names, when it is set and not empty: an empty value names no
/// place, as an unset one does.
fn named(variable: &str) -> Option<PathBuf> {
    env::var_os(variable)
        .filter(|value| !value.is_empty())
        .map(PathBuf::from)
}

/// The place the variable `variable` names, else `in_assets` under the repository's root.
fn named_or_in_assets(variable: &str, in_assets: &str) -> PathBuf {
    named(variable).unwrap_or_else(|| repository_root().join(in_assets))
}

#[cfg(test)]
mod tests {
    use std::collections::BTreeMap;
    use std::env;
    use std::fs;
    use std::path::{Path, PathBuf};
    use std::process::{Command, Output, Stdio};

    use super::{
        PLAYERS_DREAMCAST_DISC_VARIABLE, PLAYERS_DREAMCAST_TREE_VARIABLE,
        PLAYERS_GAMECUBE_IMAGE_VARIABLE, PLAYERS_GAMECUBE_TREE_VARIABLE,
        PLAYERS_INSTALLATION_VARIABLE, PLAYERS_N64_ROM_VARIABLE, PLAYERS_N64_TREE_VARIABLE,
        players_dreamcast_disc, players_dreamcast_tree, players_gamecube_image,
        players_gamecube_tree, players_installation, players_n64_rom, players_n64_tree,
        repository_root,
    };

    /// The variable that has this test program, run again as a child, play the part of a test it
    /// names.
    const PART_VARIABLE: &str = "GDL_FIXTURES_PLAYERS_PART";

    /// The part that reports every place but the image's.
    const PLACES_PART: &str = "places";

    /// The part that reports the image's place.
    const IMAGE_PART: &str = "image";

    /// The test that plays a child's part.
    const CHILD_TEST: &str = "players::tests::a_child_reports_the_places";

    /// What a child writes before each place it reports, so that its report is told from what the
    /// test harness writes around it.
    const REPORTED: &str = "players' place: ";

    /// The variables whose places the places part reports.
    const PLACE_VARIABLES: [&str; 6] = [
        PLAYERS_N64_ROM_VARIABLE,
        PLAYERS_DREAMCAST_DISC_VARIABLE,
        PLAYERS_N64_TREE_VARIABLE,
        PLAYERS_DREAMCAST_TREE_VARIABLE,
        PLAYERS_GAMECUBE_TREE_VARIABLE,
        PLAYERS_INSTALLATION_VARIABLE,
    ];

    /// Every variable that names a place of the player's.
    const VARIABLES: [&str; 7] = [
        PLAYERS_N64_ROM_VARIABLE,
        PLAYERS_DREAMCAST_DISC_VARIABLE,
        PLAYERS_N64_TREE_VARIABLE,
        PLAYERS_DREAMCAST_TREE_VARIABLE,
        PLAYERS_GAMECUBE_TREE_VARIABLE,
        PLAYERS_GAMECUBE_IMAGE_VARIABLE,
        PLAYERS_INSTALLATION_VARIABLE,
    ];

    /// Where this crate lies in the repository.
    const CRATE_IN_REPOSITORY: &str = "src/launcher/crates/gdl-fixtures";

    /// Runs [`CHILD_TEST`] in a child of this test program, without a window, playing `part`, with
    /// each variable of `set` set to its place and every other variable of [`VARIABLES`] unset, so
    /// that no place the test process was started with reaches it.
    fn run_child(part: &str, set: &[(&str, &Path)]) -> Output {
        let mut command = Command::new(env::current_exe().unwrap());
        command
            .args(["--exact", CHILD_TEST, "--test-threads", "1", "--nocapture"])
            .env(PART_VARIABLE, part)
            .stdin(Stdio::null());
        for variable in VARIABLES {
            command.env_remove(variable);
        }
        for &(variable, place) in set {
            command.env(variable, place);
        }
        #[cfg(windows)]
        {
            use std::os::windows::process::CommandExt;

            command.creation_flags(crate::folder::CREATE_NO_WINDOW);
        }
        command.output().unwrap()
    }

    /// What a child wrote, out and error alike, for a failure's message.
    fn written(output: &Output) -> String {
        format!(
            "{}{}",
            String::from_utf8_lossy(&output.stdout),
            String::from_utf8_lossy(&output.stderr)
        )
    }

    /// The places a child that played its part reported, each by its variable, as the child
    /// wrote it.
    fn reported(output: &Output) -> BTreeMap<String, String> {
        assert!(output.status.success(), "{}", written(output));
        String::from_utf8_lossy(&output.stdout)
            .lines()
            .filter_map(|line| line.split_once(REPORTED))
            .filter_map(|(_, report)| report.split_once('='))
            .map(|(variable, place)| (variable.to_owned(), place.to_owned()))
            .collect()
    }

    /// Writes the place `place` that the variable `variable` gives, as the parent reads it.
    fn write_place(variable: &str, place: &impl std::fmt::Debug) {
        println!("{REPORTED}{variable}={place:?}");
    }

    #[test]
    fn a_child_reports_the_places() {
        // Plays a child's part, and nothing in a run of the tests.
        let Some(part) = env::var_os(PART_VARIABLE) else {
            return;
        };
        if part == PLACES_PART {
            write_place(PLAYERS_N64_ROM_VARIABLE, &players_n64_rom());
            write_place(PLAYERS_DREAMCAST_DISC_VARIABLE, &players_dreamcast_disc());
            write_place(PLAYERS_N64_TREE_VARIABLE, &players_n64_tree());
            write_place(PLAYERS_DREAMCAST_TREE_VARIABLE, &players_dreamcast_tree());
            write_place(PLAYERS_GAMECUBE_TREE_VARIABLE, &players_gamecube_tree());
            write_place(PLAYERS_INSTALLATION_VARIABLE, &players_installation());
        } else {
            assert_eq!(part, IMAGE_PART);
            write_place(PLAYERS_GAMECUBE_IMAGE_VARIABLE, &players_gamecube_image());
        }
    }

    #[test]
    fn a_variable_names_the_place() {
        // Each variable, set in a child, is the place its function gives there, whatever the test
        // process was started with: none of them need be there but the image, which must be a
        // file.
        let dir = tempfile::tempdir().unwrap();
        let places: Vec<(&str, PathBuf)> = PLACE_VARIABLES
            .iter()
            .map(|&variable| (variable, dir.path().join(variable)))
            .collect();
        let set: Vec<(&str, &Path)> = places
            .iter()
            .map(|(variable, place)| (*variable, place.as_path()))
            .collect();
        let report = reported(&run_child(PLACES_PART, &set));
        assert_eq!(report.len(), PLACE_VARIABLES.len(), "{report:?}");
        for (variable, place) in &places {
            let expected = if *variable == PLAYERS_INSTALLATION_VARIABLE {
                format!("{:?}", Some(place))
            } else {
                format!("{place:?}")
            };
            assert_eq!(report[*variable], expected, "{variable}");
        }

        let image = dir.path().join("image.iso");
        fs::write(&image, b"image").unwrap();
        let set = [(PLAYERS_GAMECUBE_IMAGE_VARIABLE, image.as_path())];
        let report = reported(&run_child(IMAGE_PART, &set));
        assert_eq!(
            report.get(PLAYERS_GAMECUBE_IMAGE_VARIABLE),
            Some(&format!("{image:?}"))
        );
    }

    #[test]
    fn without_its_variable_a_place_is_in_the_repositorys_assets() {
        // With no variable set, in a child, or with every one set but empty, each dump and tree
        // lies where the repository's assets keep it, and no installation is named.
        let empty: Vec<(&str, &Path)> = VARIABLES
            .iter()
            .map(|&variable| (variable, Path::new("")))
            .collect();
        for set in [&[][..], &empty[..]] {
            assert_in_assets(&reported(&run_child(PLACES_PART, set)));
        }

        // The root is this repository's: this crate lies below it where the repository keeps it.
        assert_eq!(
            fs::canonicalize(repository_root().join(CRATE_IN_REPOSITORY)).unwrap(),
            fs::canonicalize(env!("CARGO_MANIFEST_DIR")).unwrap()
        );
    }

    /// Checks that `report` gives each dump and tree where the repository's assets keep it, and
    /// names no installation.
    fn assert_in_assets(report: &BTreeMap<String, String>) {
        let in_assets = [
            (
                PLAYERS_N64_ROM_VARIABLE,
                "assets/n64/Gauntlet Legends (USA).z64",
            ),
            (
                PLAYERS_DREAMCAST_DISC_VARIABLE,
                "assets/dreamcast/Gauntlet Legends (USA)/Gauntlet Legends (USA).cue",
            ),
            (PLAYERS_N64_TREE_VARIABLE, "assets/n64/extracted"),
            (
                PLAYERS_DREAMCAST_TREE_VARIABLE,
                "assets/dreamcast/extracted",
            ),
            (PLAYERS_GAMECUBE_TREE_VARIABLE, "assets/GUNE5D"),
        ];
        for (variable, place) in in_assets {
            let expected = format!("{:?}", repository_root().join(place));
            assert_eq!(report[variable], expected, "{variable}");
        }
        assert_eq!(
            report[PLAYERS_INSTALLATION_VARIABLE],
            format!("{:?}", None::<PathBuf>)
        );
    }

    #[test]
    fn an_installation_is_named_by_an_absolute_path() {
        // A child whose installation variable names a path that is not absolute fails, naming the
        // variable, before it reports an installation: a test would otherwise keep one in its
        // own working folder.
        let mut relative = vec!["installation", "../installation"];
        if cfg!(windows) {
            // Rooted on no drive, or on a drive but no root: neither is absolute on Windows.
            relative.extend([r"\installation", "C:installation"]);
        }
        for place in relative {
            let output = run_child(
                PLACES_PART,
                &[(PLAYERS_INSTALLATION_VARIABLE, Path::new(place))],
            );
            let written = written(&output);
            assert!(!output.status.success(), "{place}: {written}");
            let refused =
                format!("{PLAYERS_INSTALLATION_VARIABLE} names {place}, no absolute path");
            assert!(written.contains(&refused), "{place}: {written}");
            let installation = format!("{REPORTED}{PLAYERS_INSTALLATION_VARIABLE}=");
            assert!(!written.contains(&installation), "{place}: {written}");
        }
    }

    #[test]
    fn the_image_has_no_default() {
        // A child whose image variable is unset or empty fails, naming it, and so does one whose
        // variable names a folder, each for what it lacks: the image is never looked for anywhere
        // else.
        let dir = tempfile::tempdir().unwrap();
        let named = format!("set {PLAYERS_GAMECUBE_IMAGE_VARIABLE} to");
        let unset_named = format!("{named} the player's GameCube disc image");
        let no_file = format!("no disc image at {}", dir.path().display());
        let unset: &[(&str, &Path)] = &[];
        let empty: &[(&str, &Path)] = &[(PLAYERS_GAMECUBE_IMAGE_VARIABLE, Path::new(""))];
        let folder: &[(&str, &Path)] = &[(PLAYERS_GAMECUBE_IMAGE_VARIABLE, dir.path())];
        for (set, unnamed) in [(unset, true), (empty, true), (folder, false)] {
            let output = run_child(IMAGE_PART, set);
            let written = written(&output);
            assert!(!output.status.success(), "{written}");
            assert!(!written.contains(REPORTED), "{written}");
            assert!(written.contains(&named), "{written}");
            if unnamed {
                assert!(written.contains(&unset_named), "{written}");
                assert!(!written.contains("no disc image at"), "{written}");
            } else {
                assert!(written.contains(&no_file), "{written}");
            }
        }
    }
}
