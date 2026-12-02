//! Which copy of an expansion's maps the game started by the launcher would use, and where that
//! copy lies against the installation; and the copies a game installed into a folder would find
//! there before any expansion is installed.

use std::ffi::OsStr;
use std::fs;
use std::path::{Path, PathBuf};

use gdl_extract::Expansion;
use gdl_files::{absolute_lexical, is_absent, strip_verbatim};

use super::locator::{Locator, name_bytes};
use super::{
    ASSETS_FOLDER, GAME_ASSETS, LaunchRoots, legends_maps, legends_maps_once_made, levels_below,
    levels_of,
};

/// Where a copy of an expansion's maps lies, against an installation.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum CopyPlace {
    /// The launcher's own tree, `<p>/extracted` in the installation.
    Own,
    /// Under the game's asset folder, the installation's `Gauntlet`.
    GameFolder,
    /// Under the installation's `assets` folder.
    InstallationAssets,
    /// Elsewhere in the installation: under a name that differs from the launcher's in letter case
    /// alone, where the launcher's is absent, or where a link leads.
    Installation,
    /// Under a folder above the installation, which the game searches after it.
    Above,
    /// None of these, as where a link leads out of the installation.
    Elsewhere,
}

impl CopyPlace {
    /// The place's stable machine name.
    pub fn as_str(self) -> &'static str {
        match self {
            CopyPlace::Own => "own",
            CopyPlace::GameFolder => "gameFolder",
            CopyPlace::InstallationAssets => "installationAssets",
            CopyPlace::Installation => "installation",
            CopyPlace::Above => "above",
            CopyPlace::Elsewhere => "elsewhere",
        }
    }
}

/// The copy of an expansion the game would use.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct UsedCopy {
    /// The folder its maps lie in, canonical: links resolved, without a verbatim prefix.
    pub levels: PathBuf,
    /// Where that folder lies against the installation.
    pub place: CopyPlace,
    /// How many usable maps it holds.
    pub maps: usize,
}

/// A Legends copy the game would find from a folder a player chose to install into.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct LegendsCopy {
    /// The expansion whose maps it holds.
    pub expansion: Expansion,
    /// The folder its maps lie in, canonical: links resolved, without a verbatim prefix.
    pub levels: PathBuf,
}

/// The copy of `expansion` the game started by the launcher in the installation at `root` would
/// use, if any, and where it lies. A relative `root` is taken against the folder this process
/// works in.
pub fn shadow_report(root: &Path, expansion: Expansion) -> Option<UsedCopy> {
    let root = std::path::absolute(root).ok()?;
    let roots = LaunchRoots::of_installation(&root);
    let catalog = legends_maps(expansion, &roots)?;
    let place = place_of(&catalog.levels, &root, &roots, expansion);
    Some(UsedCopy {
        place,
        maps: catalog.maps.len(),
        levels: catalog.levels,
    })
}

/// Each expansion's copy, in the order of [`Expansion::ALL`], that the game installed into
/// `destination` would find before any expansion is installed there: with no link on the way,
/// every copy found lies in that folder or above it. The search starts where the game installed
/// there starts it, at its game folder, the destination and the destination again, each named as
/// the install names it, and takes the folders the install makes as it leaves them, as
/// [`legends_maps_once_made`] takes them; a relative destination is taken against the folder this
/// process works in.
pub fn copies_for_destination(destination: &Path) -> Vec<LegendsCopy> {
    let Ok(destination) = absolute_lexical(destination) else {
        return Vec::new();
    };
    let game = destination.join(GAME_ASSETS);
    let made = first_missing(&game);
    let roots = LaunchRoots {
        asset_root: Some(game),
        executable_directory: Some(destination.clone()),
        working_directory: Some(destination),
    };
    Expansion::ALL
        .into_iter()
        .filter_map(|expansion| {
            legends_maps_once_made(expansion, &roots, made.as_deref()).map(|catalog| LegendsCopy {
                expansion,
                levels: catalog.levels,
            })
        })
        .collect()
}

/// The first folder on the way to `path`, from the top and `path` last, that is not there, which
/// an install down to `path` makes. `None` when each is there, or when one cannot be looked at,
/// which leaves the search to look at it as it is.
fn first_missing(path: &Path) -> Option<PathBuf> {
    let way: Vec<&Path> = path.ancestors().collect();
    for folder in way.into_iter().rev() {
        match fs::symlink_metadata(folder) {
            Ok(_) => {}
            Err(error) if is_absent(&error) => return Some(folder.to_path_buf()),
            Err(_) => return None,
        }
    }
    None
}

/// Where `levels`, the canonical folder of a copy of `expansion`, lies against the installation
/// at `root`, which the game was started in with `roots`: the first of the places that holds it,
/// in the order of [`CopyPlace`]. Every place is compared canonically, name by name, as the game
/// keys a folder it found.
fn place_of(levels: &Path, root: &Path, roots: &LaunchRoots, expansion: Expansion) -> CopyPlace {
    let own = canonical(&levels_below(root, expansion));
    if own.is_some_and(|own| same_folder(levels, &own)) {
        return CopyPlace::Own;
    }
    let game = roots.asset_root.as_deref().and_then(canonical);
    if game.is_some_and(|game| lies_in(levels, &game)) {
        return CopyPlace::GameFolder;
    }
    if canonical(&assets_of(root)).is_some_and(|assets| lies_in(levels, &assets)) {
        return CopyPlace::InstallationAssets;
    }
    let Some(installation) = canonical(root) else {
        return CopyPlace::Elsewhere;
    };
    if lies_in(levels, &installation) {
        return CopyPlace::Installation;
    }
    if searched_from(levels, expansion).is_some_and(|folder| lies_in(&installation, folder)) {
        return CopyPlace::Above;
    }
    CopyPlace::Elsewhere
}

/// The installation's `assets` folder as the game finds it at `root`, whatever its letter case:
/// what the game takes for `assets` there, a copy below which comes before the launcher's tree.
/// Where the game finds none, the folder of that name.
fn assets_of(root: &Path) -> PathBuf {
    Locator::new(root)
        .and_then(|locator| locator.find(ASSETS_FOLDER))
        .ok()
        .flatten()
        .unwrap_or_else(|| root.join(ASSETS_FOLDER))
}

/// The folder the game's search tried when it found `levels`, a copy of `expansion`: `levels`
/// less the expansion's place of maps and an `assets` folder before that place, each name
/// matched as the game's lookup matches it. `None` when `levels` does not end in that place, as
/// where a link leads.
fn searched_from(levels: &Path, expansion: Expansion) -> Option<&Path> {
    let mut folder = levels;
    for name in levels_of(expansion).rsplit('/') {
        if !is_named(folder, name) {
            return None;
        }
        folder = folder.parent()?;
    }
    if is_named(folder, ASSETS_FOLDER) {
        folder = folder.parent()?;
    }
    Some(folder)
}

/// Whether the last name of `path` is `name` but for ASCII letter case, as the game's lookup
/// takes a name.
fn is_named(path: &Path, name: &str) -> bool {
    path.file_name()
        .is_some_and(|own| name_bytes(own).eq_ignore_ascii_case(name.as_bytes()))
}

/// `path` canonical as far as it exists: the longest beginning of it that exists, with links
/// resolved and without a verbatim prefix, and the names after that beginning joined to it.
/// `None` only when the path cannot be made absolute or no beginning of it exists.
pub(crate) fn canonical(path: &Path) -> Option<PathBuf> {
    let absolute = absolute_lexical(path).ok()?;
    let mut existing = absolute.as_path();
    let mut missing = Vec::new();
    loop {
        if let Ok(found) = fs::canonicalize(existing) {
            let found = strip_verbatim(&found);
            return Some(
                missing
                    .into_iter()
                    .rev()
                    .fold(found, |folder, name| folder.join(name)),
            );
        }
        missing.push(existing.file_name()?);
        existing = existing.parent()?;
    }
}

/// Whether `path` is `folder` or lies below it, compared name by name as [`same_name`] compares.
pub(crate) fn lies_in(path: &Path, folder: &Path) -> bool {
    let mut names = path.components();
    folder.components().all(|name| {
        names
            .next()
            .is_some_and(|own| same_name(own.as_os_str(), name.as_os_str()))
    })
}

/// Whether `a` and `b` are the same folder, compared name by name as [`same_name`] compares.
fn same_folder(a: &Path, b: &Path) -> bool {
    a.components().count() == b.components().count() && lies_in(a, b)
}

/// Whether two names are the same as the game keys a folder: read as it reads a name, and on
/// Windows, whose volumes ignore letter case, the same but for ASCII letter case.
fn same_name(a: &OsStr, b: &OsStr) -> bool {
    let (a, b) = (name_bytes(a), name_bytes(b));
    if cfg!(windows) {
        a.eq_ignore_ascii_case(&b)
    } else {
        a == b
    }
}

#[cfg(test)]
mod tests {
    use std::collections::BTreeSet;
    use std::fs;
    use std::path::{Path, PathBuf};

    use gdl_extract::Expansion;
    use gdl_fixtures::{MapKind, link_folder, map_at};

    use super::{
        CopyPlace, LegendsCopy, UsedCopy, copies_for_destination, lies_in, same_folder,
        searched_from, shadow_report,
    };
    use crate::catalog::tests::{
        canonical, expansion_named, lay_out, n64_map, shared_cases, within,
    };
    use crate::catalog::{GAME_ASSETS, LaunchRoots, N64_LEVELS, below};

    /// Every place, in its order.
    const PLACES: [CopyPlace; 6] = [
        CopyPlace::Own,
        CopyPlace::GameFolder,
        CopyPlace::InstallationAssets,
        CopyPlace::Installation,
        CopyPlace::Above,
        CopyPlace::Elsewhere,
    ];

    /// An installation's folder `Install` in `case`, holding the game's asset folder.
    fn installation(case: &Path) -> PathBuf {
        let root = case.join("Install");
        fs::create_dir_all(root.join(GAME_ASSETS)).unwrap();
        root
    }

    #[test]
    fn every_place_has_its_word() {
        assert_eq!(
            PLACES.map(CopyPlace::as_str),
            [
                "own",
                "gameFolder",
                "installationAssets",
                "installation",
                "above",
                "elsewhere",
            ]
        );
    }

    #[test]
    fn the_shared_installation_cases_report_their_place() {
        let shared = shared_cases();
        let mut reported = BTreeSet::new();
        for shared_case in &shared.cases {
            if shared_case
                .searches
                .iter()
                .all(|search| search.installation.is_none())
            {
                continue;
            }
            let dir = tempfile::tempdir().unwrap();
            let case = dir.path();
            lay_out(case, shared_case);
            for (index, search) in shared_case.searches.iter().enumerate() {
                let Some(folder) = &search.installation else {
                    continue;
                };
                let label = format!(
                    "{} ({}), search {}",
                    shared_case.name,
                    shared_case.from,
                    index + 1
                );
                let root = within(case, folder);
                // The search is the one the launcher's launch of the game there makes.
                assert_eq!(
                    search.roots(case),
                    LaunchRoots::of_installation(&root),
                    "{label}"
                );
                let report = shadow_report(&root, expansion_named(&search.platform));
                match (&search.place, &search.levels, &report) {
                    (None, None, None) => {
                        reported.insert("none");
                    }
                    (Some(place), Some(levels), Some(used)) => {
                        assert_eq!(used.place.as_str(), place, "{label}");
                        assert_eq!(used.levels, canonical(&within(case, levels)), "{label}");
                        assert_eq!(used.maps, search.names.len(), "{label}");
                        reported.insert(used.place.as_str());
                    }
                    (place, _, report) => {
                        panic!("{label}: the copy was to be {place:?}, and is {report:?}")
                    }
                }
            }
        }
        // Every place a layout both systems share can make, and a search that finds nothing.
        assert_eq!(
            reported,
            BTreeSet::from(["above", "gameFolder", "installationAssets", "none", "own"])
        );
    }

    #[test]
    fn a_switched_off_tree_with_nothing_above_reports_none() {
        let dir = tempfile::tempdir().unwrap();
        let root = installation(dir.path());
        n64_map(&root.join("n64/extracted.off/levels"), "mount1");
        map_at(
            &root.join("dreamcast/extracted.off/native/levels"),
            "levela1",
            MapKind::Dreamcast,
        )
        .unwrap();
        for expansion in Expansion::ALL {
            assert_eq!(shadow_report(&root, expansion), None, "{expansion:?}");
        }

        // Switched on, the same tree is the launcher's own.
        fs::rename(root.join("n64/extracted.off"), root.join("n64/extracted")).unwrap();
        assert_eq!(
            shadow_report(&root, Expansion::N64),
            Some(UsedCopy {
                levels: canonical(&below(&root, N64_LEVELS)),
                place: CopyPlace::Own,
                maps: 1,
            })
        );
        assert_eq!(shadow_report(&root, Expansion::Dreamcast), None);
    }

    #[test]
    fn a_variant_where_the_launchers_name_is_absent_is_the_installations() {
        let dir = tempfile::tempdir().unwrap();
        let root = installation(dir.path());
        let n64 = root.join("N64/extracted/levels");
        n64_map(&n64, "mount1");
        let dreamcast = root.join("dreamcast/EXTRACTED/native/levels");
        map_at(&dreamcast, "levela1", MapKind::Dreamcast).unwrap();
        for (expansion, levels, exact) in [
            (Expansion::N64, &n64, root.join("n64")),
            (
                Expansion::Dreamcast,
                &dreamcast,
                root.join("dreamcast/extracted"),
            ),
        ] {
            let used = shadow_report(&root, expansion).unwrap();
            assert_eq!(used.levels, canonical(levels), "{expansion:?}");
            assert_eq!(used.maps, 1, "{expansion:?}");
            // Where the volume tells letter case apart, the variant is a folder of its own that
            // the game finds loosely only for want of the launcher's; where it does not, the
            // launcher's name is that very folder.
            let place = if exact.exists() {
                CopyPlace::Own
            } else {
                CopyPlace::Installation
            };
            assert_eq!(used.place, place, "{expansion:?}");
        }
    }

    #[test]
    fn a_differently_cased_assets_folder_is_the_installations_assets() {
        // The game takes the installation's assets folder in whatever case it is written, before
        // the launcher's tree beside it.
        let dir = tempfile::tempdir().unwrap();
        let root = installation(dir.path());
        n64_map(&below(&root, N64_LEVELS), "mount1");
        let stray = root.join("ASSETS/n64/extracted/levels");
        n64_map(&stray, "stray");
        assert_eq!(
            shadow_report(&root, Expansion::N64),
            Some(UsedCopy {
                levels: canonical(&stray),
                place: CopyPlace::InstallationAssets,
                maps: 1,
            })
        );
    }

    #[test]
    fn a_differently_cased_game_folder_is_the_game_folder() {
        // The game takes its asset folder in whatever case the installation holds it, and a copy
        // below it before the launcher's tree.
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path().join("Install");
        let stray = root.join("GAUNTLET/n64/extracted/levels");
        n64_map(&stray, "stray");
        n64_map(&below(&root, N64_LEVELS), "mount1");
        assert_eq!(
            shadow_report(&root, Expansion::N64),
            Some(UsedCopy {
                levels: canonical(&stray),
                place: CopyPlace::GameFolder,
                maps: 1,
            })
        );
    }

    // Only Windows names are UTF-16, in which a unit can pair with nothing.
    #[cfg(windows)]
    #[test]
    fn a_name_the_games_windows_build_cannot_convert_is_read_past() {
        use std::ffi::OsString;
        use std::os::windows::ffi::OsStringExt;

        use crate::catalog::{MapEntry, legends_maps};

        // The game lists the installation as it looks for `assets` there and meets a name holding
        // a unit that pairs with nothing, and one of the launcher's own maps is named so too. The
        // game's Windows build cannot convert either and finds no copy; the launcher reads each
        // unit as U+FFFD and reports its own tree, with both maps.
        let dir = tempfile::tempdir().unwrap();
        let root = installation(dir.path());
        let lone = OsString::from_wide(&[0xD800, u16::from(b'x')]);
        fs::write(root.join(&lone), b"a file").unwrap();
        let levels = below(&root, N64_LEVELS);
        n64_map(&levels, "mount1");
        fs::rename(n64_map(&levels, "odd"), levels.join(&lone)).unwrap();
        let canonical_levels = canonical(&levels);
        assert_eq!(
            shadow_report(&root, Expansion::N64),
            Some(UsedCopy {
                levels: canonical_levels.clone(),
                place: CopyPlace::Own,
                maps: 2,
            })
        );
        // The map's name is read with the replacement; its folder keeps the name the volume holds.
        let catalog = legends_maps(Expansion::N64, &LaunchRoots::of_installation(&root)).unwrap();
        assert_eq!(
            catalog.maps,
            [
                MapEntry {
                    name: "mount1".to_owned(),
                    directory: canonical_levels.join("mount1"),
                },
                MapEntry {
                    name: "\u{FFFD}x".to_owned(),
                    directory: canonical_levels.join(&lone),
                },
            ]
        );
    }

    #[test]
    fn a_linked_levels_folder_inside_is_the_installations() {
        // The installation's assets folder leads, through a link, to maps kept elsewhere in it:
        // the copy lies where the link leads.
        let dir = tempfile::tempdir().unwrap();
        let root = installation(dir.path());
        let kept = root.join("Kept Maps");
        n64_map(&kept, "mount1");
        n64_map(&kept, "tower2");
        let linked = root.join("assets/n64/extracted/levels");
        fs::create_dir_all(linked.parent().unwrap()).unwrap();
        link_folder(&linked, &kept).unwrap();
        assert_eq!(
            shadow_report(&root, Expansion::N64),
            Some(UsedCopy {
                levels: canonical(&kept),
                place: CopyPlace::Installation,
                maps: 2,
            })
        );
    }

    #[test]
    fn a_linked_levels_folder_outside_is_elsewhere() {
        // The game's folder leads, through a link, to maps that lie neither in the installation
        // nor where a search above it would find them.
        let dir = tempfile::tempdir().unwrap();
        let root = installation(dir.path());
        let outside = dir.path().join("Outside").join("maps");
        n64_map(&outside, "mount1");
        let linked = root.join(GAME_ASSETS).join("n64/extracted/levels");
        fs::create_dir_all(linked.parent().unwrap()).unwrap();
        link_folder(&linked, &outside).unwrap();
        assert_eq!(
            shadow_report(&root, Expansion::N64),
            Some(UsedCopy {
                levels: canonical(&outside),
                place: CopyPlace::Elsewhere,
                maps: 1,
            })
        );
    }

    #[test]
    fn a_copy_above_an_installation_not_made_yet_is_above() {
        let dir = tempfile::tempdir().unwrap();
        let checkout = dir.path().join("Checkout");
        let stray = checkout.join("n64/extracted/levels");
        n64_map(&stray, "stray");
        assert_eq!(
            shadow_report(&checkout.join("Install"), Expansion::N64),
            Some(UsedCopy {
                levels: canonical(&stray),
                place: CopyPlace::Above,
                maps: 1,
            })
        );
    }

    #[test]
    fn copies_for_destination_finds_a_copy_above() {
        let dir = tempfile::tempdir().unwrap();
        let checkout = dir.path().join("Checkout");
        let n64 = checkout.join("assets/n64/extracted/levels");
        n64_map(&n64, "stray");
        let dreamcast = checkout.join("dreamcast/extracted/native/levels");
        map_at(&dreamcast, "levela1", MapKind::Dreamcast).unwrap();
        let above = vec![
            LegendsCopy {
                expansion: Expansion::N64,
                levels: canonical(&n64),
            },
            LegendsCopy {
                expansion: Expansion::Dreamcast,
                levels: canonical(&dreamcast),
            },
        ];
        // A folder not made yet, then the same folder made and empty.
        let destination = checkout.join("Install");
        assert_eq!(copies_for_destination(&destination), above);
        fs::create_dir(&destination).unwrap();
        assert_eq!(copies_for_destination(&destination), above);

        // A copy in the folder itself comes before the one above it.
        let own = destination.join("n64/extracted/levels");
        n64_map(&own, "mine");
        assert_eq!(
            copies_for_destination(&destination),
            [
                LegendsCopy {
                    expansion: Expansion::N64,
                    levels: canonical(&own),
                },
                above[1].clone(),
            ]
        );
    }

    // A volume that tells letter case apart holds a folder beside its twin in another case;
    // Windows' do not, so there a folder the install makes has no twin to be taken for.
    #[cfg(unix)]
    #[test]
    fn copies_for_destination_finds_what_the_game_finds_once_installed() {
        use crate::catalog::legends_maps;

        // What the game installed into `destination` finds once the install has made it.
        let once_installed = |destination: &Path| -> Vec<LegendsCopy> {
            fs::create_dir_all(destination.join(GAME_ASSETS)).unwrap();
            let roots = LaunchRoots::of_installation(destination);
            Expansion::ALL
                .into_iter()
                .filter_map(|expansion| {
                    legends_maps(expansion, &roots).map(|catalog| LegendsCopy {
                        expansion,
                        levels: catalog.levels,
                    })
                })
                .collect()
        };
        // Each layout: a copy beside a folder the install makes, under a twin of its name, the
        // destination, and the copy the game finds above it, if any.
        let layouts = [
            // A twin of a folder above the destination holds a copy; a folder above both holds
            // the copy the game finds.
            (
                "x/games/assets/n64/extracted/levels",
                "x/Games/Install",
                Some("x/n64/extracted/levels"),
            ),
            // A twin of the destination holds a copy in its game folder.
            (
                "x/games/Install/Gauntlet/n64/extracted/levels",
                "x/Games/Install",
                None,
            ),
            // The folder the install makes is named as the game looks a place up, and a twin of
            // it beside it holds a copy: once made, it is the one the game takes, holding none.
            ("x/ASSETS/n64/extracted/levels", "x/assets/Install", None),
        ];
        for (twin, destination, found) in layouts {
            let dir = tempfile::tempdir().unwrap();
            let case = dir.path();
            n64_map(&within(case, twin), "twin");
            let expected: Vec<LegendsCopy> = found
                .map(|levels| {
                    let levels = within(case, levels);
                    n64_map(&levels, "kept");
                    LegendsCopy {
                        expansion: Expansion::N64,
                        levels: canonical(&levels),
                    }
                })
                .into_iter()
                .collect();
            let destination = within(case, destination);
            assert_eq!(copies_for_destination(&destination), expected, "{twin}");
            assert_eq!(once_installed(&destination), expected, "{twin}");
        }
    }

    #[test]
    fn copies_for_destination_finds_none_in_a_bare_folder() {
        let dir = tempfile::tempdir().unwrap();
        let none: Vec<LegendsCopy> = Vec::new();
        assert_eq!(copies_for_destination(dir.path()), none);
        assert_eq!(copies_for_destination(&dir.path().join("Install")), none);
    }

    #[test]
    fn places_are_compared_name_by_name() {
        let root = Path::new("/base/Install");
        assert!(lies_in(&root.join("assets/n64"), root));
        assert!(lies_in(root, root));
        // A name that only begins as the folder's does is another folder.
        assert!(!lies_in(Path::new("/base/Installed/n64"), root));
        assert!(!lies_in(Path::new("/base"), root));
        assert!(same_folder(root, root));
        assert!(!same_folder(&root.join("n64"), root));
        // On Windows, whose volumes ignore letter case, ASCII case aside; elsewhere exactly.
        let other_case = Path::new("/BASE/install/N64");
        assert_eq!(lies_in(other_case, root), cfg!(windows));
        assert_eq!(same_folder(Path::new("/BASE/install"), root), cfg!(windows));
    }

    #[test]
    fn the_folder_searched_from_is_the_copy_less_its_place() {
        let base = Path::new("/base");
        let n64 = |relative: &str| searched_from_owned(&below(base, relative), Expansion::N64);
        assert_eq!(n64("n64/extracted/levels"), Some(base.to_path_buf()));
        assert_eq!(n64("assets/n64/extracted/levels"), Some(base.to_path_buf()));
        // Each name as the game's lookup takes it, whatever its case.
        assert_eq!(n64("ASSETS/N64/Extracted/LEVELS"), Some(base.to_path_buf()));
        // A copy that does not end in the place was found where a link leads.
        assert_eq!(n64("n64/extracted.off/levels"), None);
        assert_eq!(n64("maps"), None);
        assert_eq!(
            searched_from_owned(
                &below(base, "assets/dreamcast/extracted/native/levels"),
                Expansion::Dreamcast
            ),
            Some(base.to_path_buf())
        );
        assert_eq!(
            searched_from_owned(&below(base, "n64/extracted/levels"), Expansion::Dreamcast),
            None
        );
    }

    /// The folder [`searched_from`] gives, owned.
    fn searched_from_owned(levels: &Path, expansion: Expansion) -> Option<PathBuf> {
        searched_from(levels, expansion).map(Path::to_path_buf)
    }
}
