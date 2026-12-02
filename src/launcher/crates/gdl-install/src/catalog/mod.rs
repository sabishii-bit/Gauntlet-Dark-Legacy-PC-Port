//! Where the game finds each Legends expansion's maps: the folders the game started by the
//! launcher searches, in its order, its names matched as it matches them and links followed as it
//! follows them, so that the launcher can tell which copy of an expansion the game would use and
//! where that copy lies. The search reads and never writes.

mod locator;
mod shadow;

pub use shadow::{CopyPlace, LegendsCopy, UsedCopy, copies_for_destination, shadow_report};
pub(crate) use shadow::{canonical, lies_in};

use std::cmp::Ordering;
use std::collections::HashSet;
use std::fs;
use std::io;
use std::path::{Path, PathBuf};

use gdl_extract::Expansion;
use gdl_files::{absolute_lexical, strip_verbatim};

use locator::{Locator, name_bytes};

/// Where the game looks for the N64 expansion's maps below each folder it tries.
pub const N64_LEVELS: &str = "n64/extracted/levels";

/// Where the game looks for the Dreamcast expansion's maps below each folder it tries.
pub const DREAMCAST_LEVELS: &str = "dreamcast/extracted/native/levels";

/// The folder the game tries before the bare place of the maps at each folder.
pub const ASSETS_FOLDER: &str = "assets";

/// The game's asset folder beside its executable.
pub const GAME_ASSETS: &str = "Gauntlet";

/// The world file and the objects file that make a folder of the N64 expansion's maps a map.
const N64_MAP_FILES: [&str; 2] = ["worlds.wad", "objects.wad"];

/// The world file and the objects file that make a folder of the Dreamcast expansion's maps a
/// map.
const DREAMCAST_MAP_FILES: [&str; 2] = ["worlds.rom", "objects.rom"];

/// Where the game looks for `expansion`'s maps below each folder it tries.
pub fn levels_of(expansion: Expansion) -> &'static str {
    match expansion {
        Expansion::N64 => N64_LEVELS,
        Expansion::Dreamcast => DREAMCAST_LEVELS,
    }
}

/// Where the game looks for `expansion`'s maps below the folder `root`: in an installation, the
/// launcher's own tree's place of maps.
pub(crate) fn levels_below(root: &Path, expansion: Expansion) -> PathBuf {
    below(root, levels_of(expansion))
}

/// `relative`, whose names are split at `/`, below `root`.
pub(crate) fn below(root: &Path, relative: &str) -> PathBuf {
    relative
        .split('/')
        .fold(root.to_path_buf(), |folder, name| folder.join(name))
}

/// The two files a map of `expansion` holds.
fn map_files(expansion: Expansion) -> [&'static str; 2] {
    match expansion {
        Expansion::N64 => N64_MAP_FILES,
        Expansion::Dreamcast => DREAMCAST_MAP_FILES,
    }
}

/// A map the game lists: a folder of the catalog holding the world and objects files.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct MapEntry {
    /// The folder's name as the volume holds it; on Windows, a UTF-16 unit in it that pairs with
    /// nothing is read as U+FFFD, where the game's Windows build finds no map at all.
    pub name: String,
    /// The map's folder: the catalog's folder joined with the name, absolute.
    pub directory: PathBuf,
}

/// The maps the game would use, and the folder it found them in.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Catalog {
    /// The folder the maps lie in, canonical: links resolved, without a verbatim prefix.
    pub levels: PathBuf,
    /// Every usable map there, in the game's order, never none.
    pub maps: Vec<MapEntry>,
}

/// The three folders the game searches from; `None` is the game's empty path, which it does not
/// search from.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct LaunchRoots {
    /// The game's asset folder.
    pub asset_root: Option<PathBuf>,
    /// The folder of the game's executable.
    pub executable_directory: Option<PathBuf>,
    /// The folder the game was started in, which a relative root is taken against; with `None`
    /// relative roots are taken against the folder this process works in, which is not searched.
    pub working_directory: Option<PathBuf>,
}

impl LaunchRoots {
    /// The roots of the game the launcher starts in `root`, absolute as the game's are: its
    /// `Gauntlet` folder found as the game finds it, else `root/Gauntlet`; the executable's folder
    /// and the working folder both `root`. A relative `root` is taken against the folder this
    /// process works in, once, so that the search does not take it against itself again.
    pub fn of_installation(root: &Path) -> LaunchRoots {
        let root = std::path::absolute(root).unwrap_or_else(|_| root.to_path_buf());
        let found = Locator::new(&root)
            .and_then(|locator| locator.find(GAME_ASSETS))
            .ok()
            .flatten()
            .filter(|folder| is_folder(folder));
        LaunchRoots {
            asset_root: Some(found.unwrap_or_else(|| root.join(GAME_ASSETS))),
            executable_directory: Some(root.clone()),
            working_directory: Some(root),
        }
    }
}

/// The first catalog with a usable map, searched as the game searches: from the asset root, the
/// executable's folder and the working folder in turn, a relative one taken against the working
/// folder and its `.` and `..` folded by name, at that folder and at every folder above it, first
/// `assets/` and the expansion's place of maps below it, then that place alone. A folder found
/// again, the same once links are resolved, is passed over. A folder that cannot be opened holds
/// nothing; one whose listing fails part-way while a name is looked up in it ends the search at
/// the folder being tried, both places there, and the search goes on above it. `None` when no
/// folder holds a usable map. On Windows, a name it meets holding a UTF-16 unit that pairs with
/// nothing is read past, where the game's Windows build, which cannot convert such a name, ends
/// its whole search without a copy.
pub fn legends_maps(expansion: Expansion, roots: &LaunchRoots) -> Option<Catalog> {
    search(expansion, roots, None, &mut |levels| {
        maps_in(levels, expansion)
    })
}

/// The first catalog with a usable map that the game started from `roots` finds once an install
/// has made `made`, the first folder on the roots' way that is not there yet, and every folder
/// below it on that way, each named as the roots name it. Searched as [`legends_maps`] searches,
/// but for those folders: once made they hold only the next of them or the game the install puts
/// there, where no map lies, so none is looked in; and the folder above `made` then holds it, so
/// a place that begins with its exact name is found in it, not in another case of that name.
/// Where `made` and a name already there differ only in letter case, the game takes the one its
/// listing gives first, which cannot be known before `made` is made: the one there is searched.
/// With `made` `None` this is [`legends_maps`].
pub(crate) fn legends_maps_once_made(
    expansion: Expansion,
    roots: &LaunchRoots,
    made: Option<&Path>,
) -> Option<Catalog> {
    search(expansion, roots, made, &mut |levels| {
        maps_in(levels, expansion)
    })
}

/// The canonical folder of the first catalog with a usable map, searched as [`legends_maps`]
/// searches from these three roots; an empty path is no root.
pub fn first_usable(
    expansion: Expansion,
    asset_root: &Path,
    exe_dir: &Path,
    cwd: &Path,
) -> Option<PathBuf> {
    let root = |path: &Path| given(Some(path)).map(Path::to_path_buf);
    let roots = LaunchRoots {
        asset_root: root(asset_root),
        executable_directory: root(exe_dir),
        working_directory: root(cwd),
    };
    legends_maps(expansion, &roots).map(|catalog| catalog.levels)
}

/// A root that names a folder: `None` for none and for the empty path.
fn given(root: Option<&Path>) -> Option<&Path> {
    root.filter(|root| !root.as_os_str().is_empty())
}

/// The search [`legends_maps`] makes, or with `made` the one [`legends_maps_once_made`] makes,
/// each folder it finds read by `read`, whose error, as an error looking a name up, ends the
/// search at the folder it was found from.
fn search(
    expansion: Expansion,
    roots: &LaunchRoots,
    made: Option<&Path>,
    read: &mut dyn FnMut(&Path) -> io::Result<Vec<MapEntry>>,
) -> Option<Catalog> {
    let working = match given(roots.working_directory.as_deref()) {
        Some(working) => working.to_path_buf(),
        None => std::env::current_dir().ok()?,
    };
    let working = std::path::absolute(working).ok()?;
    let levels = levels_of(expansion);
    let places = [format!("{ASSETS_FOLDER}/{levels}"), levels.to_owned()];
    let mut visited = HashSet::new();
    let starts = [
        &roots.asset_root,
        &roots.executable_directory,
        &roots.working_directory,
    ];
    for start in starts.into_iter().filter_map(|root| given(root.as_deref())) {
        let Ok(start) = absolute_lexical(&working.join(start)) else {
            continue;
        };
        for folder in start.ancestors() {
            // An extraction that cannot be read must not hide another the game can use.
            if let Ok(Some(catalog)) = search_at(folder, &places, made, &mut visited, read) {
                return Some(catalog);
            }
        }
    }
    None
}

/// The first catalog with a usable map at `folder`, of the places tried there in turn, passing
/// over a folder visited already and marking each it reads as visited, and, with `made`, the
/// folders an install makes as [`legends_maps_once_made`] passes them over. An error looking a
/// name up or reading a catalog ends the folder, given back.
fn search_at(
    folder: &Path,
    places: &[String],
    made: Option<&Path>,
    visited: &mut HashSet<Vec<u8>>,
    read: &mut dyn FnMut(&Path) -> io::Result<Vec<MapEntry>>,
) -> io::Result<Option<Catalog>> {
    // Missing now, a folder the install makes would be looked for again in another case, which
    // the game, finding it there once made, never does; and once made it holds no map.
    if made.is_some_and(|made| folder.starts_with(made)) {
        return Ok(None);
    }
    let made_here = made
        .filter(|made| made.parent() == Some(folder))
        .and_then(Path::file_name)
        .map(name_bytes);
    let locator = Locator::new(folder)?;
    for place in places {
        let first = place.split('/').next().unwrap_or_default();
        if made_here
            .as_deref()
            .is_some_and(|name| name == first.as_bytes())
        {
            continue;
        }
        let Some(found) = locator.find(place)? else {
            continue;
        };
        if !is_folder(&found) {
            continue;
        }
        let Ok(canonical) = fs::canonicalize(&found) else {
            continue;
        };
        let levels = strip_verbatim(&canonical);
        if !visited.insert(visit_key(&levels)) {
            continue;
        }
        let maps = read(&levels)?;
        if !maps.is_empty() {
            return Ok(Some(Catalog { levels, maps }));
        }
    }
    Ok(None)
}

/// The key a folder is visited under: its path with `/` between names, and on Windows, whose
/// volumes ignore letter case, in ASCII lower case, its names read as `name_bytes` reads them.
fn visit_key(path: &Path) -> Vec<u8> {
    #[cfg(windows)]
    {
        path.to_string_lossy()
            .replace('\\', "/")
            .to_ascii_lowercase()
            .into_bytes()
    }
    #[cfg(not(windows))]
    {
        path.as_os_str().as_encoded_bytes().to_vec()
    }
}

/// The usable maps directly in `levels`, in the game's order: each entry there that is a folder,
/// or a link to one, holding a world file and an objects file of more than nothing, each found as
/// the game finds it. A folder that cannot be listed, or whose listing fails part-way, holds none,
/// since the game publishes no partial listing; an error looking a map's files up is given back.
pub(crate) fn maps_in(levels: &Path, expansion: Expansion) -> io::Result<Vec<MapEntry>> {
    let Ok(listing) = fs::read_dir(levels) else {
        return Ok(Vec::new());
    };
    let [world, objects] = map_files(expansion);
    let mut maps = Vec::new();
    for entry in listing {
        let Ok(entry) = entry else {
            return Ok(Vec::new());
        };
        let directory = entry.path();
        if !is_folder(&directory) {
            continue;
        }
        let files = Locator::new(&directory)?;
        if nonempty_file(&files, world)? && nonempty_file(&files, objects)? {
            maps.push((name_bytes(&entry.file_name()).into_owned(), directory));
        }
    }
    maps.sort_by(|(a, _), (b, _)| game_order(a, b));
    Ok(maps
        .into_iter()
        .map(|(name, directory)| MapEntry {
            name: String::from_utf8_lossy(&name).into_owned(),
            directory,
        })
        .collect())
}

/// The game's order of map names: by their bytes in ASCII lower case, then by their bytes as
/// they are, so that of two names that differ only in case the upper comes first.
fn game_order(a: &[u8], b: &[u8]) -> Ordering {
    let lower = |name: &[u8]| name.to_ascii_lowercase();
    lower(a).cmp(&lower(b)).then_with(|| a.cmp(b))
}

/// Whether `files` holds `name`, as the game finds it, as a file of more than nothing, a link to
/// one among them. An error while listing a folder on the way is given back.
fn nonempty_file(files: &Locator, name: &str) -> io::Result<bool> {
    Ok(files.find(name)?.is_some_and(|path| {
        fs::metadata(path).is_ok_and(|metadata| metadata.is_file() && metadata.len() != 0)
    }))
}

/// Whether `path` is a folder, or a link to one.
fn is_folder(path: &Path) -> bool {
    fs::metadata(path).is_ok_and(|metadata| metadata.is_dir())
}

#[cfg(test)]
pub(crate) mod tests {
    use std::collections::HashSet;
    use std::fs;
    use std::path::{Path, PathBuf};

    use gdl_extract::Expansion;
    use gdl_files::strip_verbatim;
    use gdl_fixtures::{MapKind, link_folder, map_at, symlink_folder_where_allowed};
    use serde::Deserialize;

    use super::{
        Catalog, DREAMCAST_LEVELS, GAME_ASSETS, LaunchRoots, MapEntry, N64_LEVELS, first_usable,
        game_order, legends_maps, levels_of, search,
    };

    /// The catalog cases the game's own tests run through its search as well.
    const SHARED_CASES: &str = include_str!(concat!(
        env!("CARGO_MANIFEST_DIR"),
        "/../../../../tests/scripts/data/launcher/legends-catalog-vectors.json"
    ));

    /// The names a search's roots go by in the shared cases.
    const ROOT_KEYS: [&str; 3] = ["assetRoot", "executableDirectory", "workingDirectory"];

    /// The shared file. An unknown field is refused, so none goes untested here.
    #[derive(Deserialize)]
    #[serde(deny_unknown_fields)]
    pub(super) struct SharedCases {
        format: String,
        version: u32,
        pub(super) cases: Vec<SharedCase>,
    }

    /// Folders, files and maps laid out in a folder of the case's own, and the searches made
    /// there. Every path lies below that folder, its names split at `/`.
    #[derive(Deserialize)]
    #[serde(deny_unknown_fields)]
    pub(super) struct SharedCase {
        pub(super) name: String,
        /// The game's lines the case re-expresses or rests on.
        pub(super) from: String,
        /// Folders made, with every folder above them.
        folders: Vec<String>,
        files: Vec<SharedFile>,
        maps: Vec<SharedMap>,
        pub(super) searches: Vec<SharedSearch>,
    }

    /// A file written whole, its folders made first.
    #[derive(Deserialize)]
    #[serde(deny_unknown_fields)]
    struct SharedFile {
        path: String,
        text: String,
    }

    /// A map laid out as the game's tests lay one out.
    #[derive(Deserialize)]
    #[serde(deny_unknown_fields)]
    struct SharedMap {
        levels: String,
        name: String,
        platform: String,
    }

    /// A search, and the maps the game finds with it.
    #[derive(Deserialize)]
    #[serde(deny_unknown_fields, rename_all = "camelCase")]
    pub(super) struct SharedSearch {
        pub(super) platform: String,
        /// Each root: `None` for the game's empty path, `""` for the case's folder itself, else a
        /// path below it.
        asset_root: Option<String>,
        executable_directory: Option<String>,
        working_directory: Option<String>,
        /// The roots passed as written, relative, rather than below the case's folder.
        as_given: Vec<String>,
        /// The folder the maps are found in; `None` when the game finds none.
        pub(super) levels: Option<String>,
        /// The maps found, in the game's order.
        pub(super) names: Vec<String>,
        /// The installation whose launch the roots are, on a search from one.
        pub(super) installation: Option<String>,
        /// Where the copy found lies against that installation, as [`super::CopyPlace::as_str`]
        /// names it; `None` when nothing is found.
        pub(super) place: Option<String>,
    }

    impl SharedSearch {
        /// The roots of the search made in the case's folder `case`.
        pub(super) fn roots(&self, case: &Path) -> LaunchRoots {
            let root = |key: &str, value: Option<&str>| {
                value.map(|value| {
                    if self.as_given.iter().any(|given| given == key) {
                        PathBuf::from(value)
                    } else {
                        within(case, value)
                    }
                })
            };
            LaunchRoots {
                asset_root: root("assetRoot", self.asset_root.as_deref()),
                executable_directory: root(
                    "executableDirectory",
                    self.executable_directory.as_deref(),
                ),
                working_directory: root("workingDirectory", self.working_directory.as_deref()),
            }
        }
    }

    /// The shared cases, read and held to their format.
    pub(super) fn shared_cases() -> SharedCases {
        let shared: SharedCases =
            serde_json::from_str(SHARED_CASES).expect("the shared cases parse");
        assert_eq!(shared.format, "gdl-legends-catalog-cases");
        assert_eq!(shared.version, 1);
        assert!(!shared.cases.is_empty());
        shared
    }

    /// A shared case's `path` below the case's folder `case`; the empty path is the folder itself.
    pub(super) fn within(case: &Path, path: &str) -> PathBuf {
        path.split('/')
            .filter(|name| !name.is_empty())
            .fold(case.to_path_buf(), |folder, name| folder.join(name))
    }

    /// The expansion a shared case names.
    pub(super) fn expansion_named(word: &str) -> Expansion {
        Expansion::parse(word).unwrap_or_else(|| panic!("no expansion is named {word}"))
    }

    /// The kind of map an expansion's maps are.
    fn map_kind(expansion: Expansion) -> MapKind {
        match expansion {
            Expansion::N64 => MapKind::N64,
            Expansion::Dreamcast => MapKind::Dreamcast,
        }
    }

    /// Lays a shared case out in `case`: its folders, then its files, then its maps.
    pub(super) fn lay_out(case: &Path, shared: &SharedCase) {
        for folder in &shared.folders {
            fs::create_dir_all(within(case, folder)).unwrap();
        }
        for file in &shared.files {
            let path = within(case, &file.path);
            fs::create_dir_all(path.parent().unwrap()).unwrap();
            fs::write(path, &file.text).unwrap();
        }
        for map in &shared.maps {
            let kind = map_kind(expansion_named(&map.platform));
            map_at(&within(case, &map.levels), &map.name, kind).unwrap();
        }
    }

    /// The roots of a search: each a folder given, or the game's empty path.
    fn roots(
        asset_root: Option<&Path>,
        executable_directory: Option<&Path>,
        working_directory: Option<&Path>,
    ) -> LaunchRoots {
        LaunchRoots {
            asset_root: asset_root.map(Path::to_path_buf),
            executable_directory: executable_directory.map(Path::to_path_buf),
            working_directory: working_directory.map(Path::to_path_buf),
        }
    }

    /// `path` as the search gives a folder it found: links resolved, without a verbatim prefix.
    pub(crate) fn canonical(path: &Path) -> PathBuf {
        strip_verbatim(&fs::canonicalize(path).unwrap())
    }

    /// The names of a catalog's maps, in its order.
    fn names(catalog: &Catalog) -> Vec<&str> {
        catalog.maps.iter().map(|map| map.name.as_str()).collect()
    }

    /// Lays out the N64 map `name` under `levels`, as the game's tests lay one out.
    pub(super) fn n64_map(levels: &Path, name: &str) -> PathBuf {
        map_at(levels, name, MapKind::N64).unwrap()
    }

    #[test]
    fn each_expansion_has_its_place_of_maps() {
        assert_eq!(levels_of(Expansion::N64), N64_LEVELS);
        assert_eq!(levels_of(Expansion::Dreamcast), DREAMCAST_LEVELS);
        assert_eq!(N64_LEVELS, "n64/extracted/levels");
        assert_eq!(DREAMCAST_LEVELS, "dreamcast/extracted/native/levels");
    }

    // A volume that tells letter case apart holds two names that differ only in it; Windows' do
    // not, unless a folder is made to.
    #[cfg(unix)]
    #[test]
    fn an_exact_name_wins_over_a_loose_one() {
        use super::locator::Locator;

        let dir = tempfile::tempdir().unwrap();
        let case = dir.path();
        for name in ["A", "a"] {
            fs::create_dir_all(case.join("levels").join(name)).unwrap();
        }
        // Each is found by its own name, whatever the listing's order.
        let locator = Locator::new(case).unwrap();
        for name in ["A", "a"] {
            assert_eq!(
                locator.find(&format!("levels/{name}")).unwrap(),
                Some(case.join("levels").join(name))
            );
        }

        // The search takes the folder of the exact name, though another case of it beside it
        // holds a map; and in a map, an empty world file of the exact name hides a full one.
        let extracted = case.join("n64").join("extracted");
        n64_map(&extracted.join("LEVELS"), "loose");
        let levels = extracted.join("levels");
        n64_map(&levels, "exact");
        let hidden = n64_map(&levels, "hidden");
        fs::write(hidden.join("worlds.wad"), b"").unwrap();
        fs::write(hidden.join("WORLDS.WAD"), b"a world").unwrap();
        let found = legends_maps(Expansion::N64, &roots(None, Some(case), Some(case))).unwrap();
        assert_eq!(found.levels, canonical(&levels));
        assert_eq!(names(&found), ["exact"]);
    }

    #[test]
    fn a_missing_root_is_found_loosely_from_the_top() {
        let dir = tempfile::tempdir().unwrap();
        let case = dir.path();
        // The folders in a disc's capitals, one map's files too, beside a map of the other
        // console and the other console's own maps.
        let levels = case.join("ASSETS/N64/EXTRACTED/LEVELS");
        n64_map(&levels, "Zeta");
        let alpha = n64_map(&levels, "alpha");
        for name in ["worlds.wad", "objects.wad"] {
            fs::rename(alpha.join(name), alpha.join(name.to_ascii_uppercase())).unwrap();
        }
        n64_map(&levels, "Beta");
        map_at(&levels, "wrong_platform", MapKind::Dreamcast).unwrap();
        let disc = case.join("ASSETS/DREAMCAST/EXTRACTED/NATIVE/LEVELS");
        map_at(&disc, "levelA1", MapKind::Dreamcast).unwrap();

        // The asset root is named in another case and its last folders are missing: the walk up
        // finds `assets` from the top, and the maps below it as the disc names them.
        let asset_root = case.join("assets/GUNE5D/Gauntlet");
        let found =
            legends_maps(Expansion::N64, &roots(Some(&asset_root), None, Some(case))).unwrap();
        assert_eq!(found.levels, canonical(&levels));
        assert_eq!(names(&found), ["alpha", "Beta", "Zeta"]);
        for map in &found.maps {
            assert_eq!(map.directory, found.levels.join(&map.name));
        }
        let assets = case.join("assets");
        let found = legends_maps(
            Expansion::Dreamcast,
            &roots(Some(&assets), None, Some(case)),
        )
        .unwrap();
        assert_eq!(found.levels, canonical(&disc));
        assert_eq!(names(&found), ["levelA1"]);
    }

    #[test]
    fn a_relative_root_is_taken_against_the_working_folder() {
        let dir = tempfile::tempdir().unwrap();
        let case = dir.path();
        let map = n64_map(&case.join("assets/n64/extracted/levels"), "mount1");
        let expected = [MapEntry {
            name: "mount1".to_owned(),
            directory: canonical(&map),
        }];
        // As given, and with a `.` and a `..` folded by name before anything is looked up.
        for asset_root in ["assets/GUNE5D/Gauntlet", "./elsewhere/../assets/GUNE5D"] {
            let found = legends_maps(
                Expansion::N64,
                &roots(Some(Path::new(asset_root)), None, Some(case)),
            )
            .unwrap();
            assert_eq!(found.maps, expected, "{asset_root}");
            assert!(found.maps[0].directory.is_absolute());
        }
    }

    #[test]
    fn a_folder_found_twice_is_listed_once() {
        let dir = tempfile::tempdir().unwrap();
        let case = dir.path();
        let levels = case.join("assets/n64/extracted/levels");
        n64_map(&levels, "mount1");
        // The working folder alone finds the maps; every root reaching the same folder finds
        // the same maps, once each.
        let alone = legends_maps(Expansion::N64, &roots(None, None, Some(case))).unwrap();
        assert_eq!(names(&alone), ["mount1"]);
        let assets = case.join("assets");
        let bin = case.join("./bin");
        let shared = legends_maps(
            Expansion::N64,
            &roots(Some(&assets), Some(&bin), Some(case)),
        )
        .unwrap();
        assert_eq!(shared, alone);

        // With nothing usable there, the folder is read once, whether it is reached by its own
        // spelling or by another case of it, from the root itself or from a folder below.
        let mut read = Vec::new();
        let other_case = case.join("ASSETS");
        let none = search(
            Expansion::N64,
            &roots(Some(&assets), Some(&other_case), Some(case)),
            None,
            &mut |folder| {
                read.push(folder.to_path_buf());
                Ok(Vec::new())
            },
        );
        assert_eq!(none, None);
        assert_eq!(read, [canonical(&levels)]);
    }

    #[test]
    fn an_unusable_catalog_lets_the_search_go_on() {
        let dir = tempfile::tempdir().unwrap();
        let case = dir.path();
        let configured = case.join("configured");
        let executable = case.join("installed");
        let working = case.join("working");
        n64_map(
            &executable.join("assets/n64/extracted/levels"),
            "executable_map",
        );
        n64_map(&working.join("assets/n64/extracted/levels"), "working_map");

        // The configured folder holds no usable map: a folder with no files, one without its
        // objects file, one whose objects file or world file holds nothing, one whose world
        // file is a folder, a file, and a map one folder too deep.
        let levels = configured.join("n64/extracted/levels");
        fs::create_dir_all(levels.join("empty")).unwrap();
        let missing = levels.join("missing");
        fs::create_dir_all(&missing).unwrap();
        fs::write(missing.join("worlds.wad"), b"world only").unwrap();
        let empty_objects = n64_map(&levels, "empty_objects");
        fs::write(empty_objects.join("objects.wad"), b"").unwrap();
        let empty_world = n64_map(&levels, "empty_world");
        fs::write(empty_world.join("worlds.wad"), b"").unwrap();
        let folder_world = levels.join("directory_instead_of_file");
        fs::create_dir_all(folder_world.join("worlds.wad")).unwrap();
        fs::write(folder_world.join("objects.wad"), b"objects").unwrap();
        fs::write(levels.join("a_file"), b"not a map").unwrap();
        n64_map(&levels.join("nested"), "not_a_direct_map");

        let search_roots = roots(
            Some(&configured.join("GUNE5D/Gauntlet")),
            Some(&executable.join("bin")),
            Some(&working),
        );
        let found = legends_maps(Expansion::N64, &search_roots).unwrap();
        assert_eq!(names(&found), ["executable_map"]);
        assert_eq!(
            found.levels,
            canonical(&executable.join("assets/n64/extracted/levels"))
        );

        // A usable map in the configured folder outranks the others, and is listed alone.
        n64_map(&levels, "configured_map");
        let found = legends_maps(Expansion::N64, &search_roots).unwrap();
        assert_eq!(names(&found), ["configured_map"]);
        assert_eq!(found.levels, canonical(&levels));
    }

    #[test]
    fn the_maps_are_sorted_as_the_game_sorts_them() {
        // By the names in ASCII lower case, which puts `_` before the letters, then as they
        // are, which puts the upper case of two names that differ only in it first.
        let mut order: Vec<&[u8]> = vec![b"Zeta", b"alpha", b"map", b"Beta", b"MAP", b"_under"];
        order.sort_by(|a, b| game_order(a, b));
        let expected: [&[u8]; 6] = [b"_under", b"alpha", b"Beta", b"MAP", b"map", b"Zeta"];
        assert_eq!(order, expected);

        let dir = tempfile::tempdir().unwrap();
        let levels = dir.path().join("n64/extracted/levels");
        n64_map(&levels, "MAP");
        // Both cases of one name only where the volume tells them apart.
        let both = !levels.join("map").exists();
        for name in ["Zeta", "alpha", "Beta", "_under"]
            .into_iter()
            .chain(both.then_some("map"))
        {
            n64_map(&levels, name);
        }
        let found = legends_maps(
            Expansion::N64,
            &roots(None, Some(dir.path()), Some(dir.path())),
        )
        .unwrap();
        let mut expected = vec!["_under", "alpha", "Beta", "MAP"];
        if both {
            expected.push("map");
        }
        expected.push("Zeta");
        assert_eq!(names(&found), expected);
    }

    #[test]
    fn a_link_is_followed_when_reading() {
        let dir = tempfile::tempdir().unwrap();
        let case = dir.path();
        // A levels folder that is a link, any account's kind of link to a folder, holding a map
        // and a link to a map that lies elsewhere.
        let target = case.join("elsewhere").join("levels");
        let map = n64_map(&target, "mount1");
        let kept = n64_map(&case.join("outside"), "kept");
        link_folder(&target.join("linked"), &kept).unwrap();
        let install = case.join("Install");
        fs::create_dir_all(install.join("n64/extracted")).unwrap();
        link_folder(&install.join("n64/extracted/levels"), &target).unwrap();
        let found =
            legends_maps(Expansion::N64, &roots(None, Some(&install), Some(&install))).unwrap();
        let levels = canonical(&target);
        assert_eq!(found.levels, levels);
        assert_eq!(
            found.maps,
            [
                // A map's folder is named in the catalog's folder, not where its link leads.
                MapEntry {
                    name: "linked".to_owned(),
                    directory: levels.join("linked"),
                },
                MapEntry {
                    name: "mount1".to_owned(),
                    directory: canonical(&map),
                },
            ]
        );

        // A symbolic link to a folder, on Windows too, where this account may make one.
        let disc_levels = case.join("disc levels");
        map_at(&disc_levels, "levela1", MapKind::Dreamcast).unwrap();
        let disc_install = case.join("Disc");
        let native = disc_install.join("dreamcast/extracted/native");
        fs::create_dir_all(&native).unwrap();
        if symlink_folder_where_allowed(&native.join("levels"), &disc_levels) {
            let found = legends_maps(
                Expansion::Dreamcast,
                &roots(None, Some(&disc_install), Some(&disc_install)),
            )
            .unwrap();
            assert_eq!(found.levels, canonical(&disc_levels));
            assert_eq!(names(&found), ["levela1"]);
        } else {
            eprintln!("skipped the symbolic link: this account may not make one");
        }
    }

    #[test]
    fn the_shared_cases_find_what_the_game_finds() {
        let shared = shared_cases();
        let mut named = HashSet::new();
        for shared_case in &shared.cases {
            let label = format!("{} ({})", shared_case.name, shared_case.from);
            assert!(named.insert(&shared_case.name), "{label}: named twice");
            let dir = tempfile::tempdir().unwrap();
            let case = dir.path();
            lay_out(case, shared_case);
            for (index, search) in shared_case.searches.iter().enumerate() {
                let label = format!("{label}, search {}", index + 1);
                for key in &search.as_given {
                    assert!(
                        ROOT_KEYS.contains(&key.as_str()),
                        "{label}: {key} is no root"
                    );
                }
                let search_roots = search.roots(case);
                // A search from an installation is made from the roots the launcher starts the
                // game with there, and names where the copy it finds lies when it finds one.
                match &search.installation {
                    Some(installation) => {
                        assert_eq!(
                            search_roots,
                            LaunchRoots::of_installation(&within(case, installation)),
                            "{label}"
                        );
                        assert_eq!(search.place.is_some(), search.levels.is_some(), "{label}");
                    }
                    None => assert_eq!(search.place, None, "{label}"),
                }

                let found = legends_maps(expansion_named(&search.platform), &search_roots);
                let found_names = found.as_ref().map(names).unwrap_or_default();
                assert_eq!(found_names, search.names, "{label}");
                match (&search.levels, &found) {
                    (None, None) => {}
                    (Some(levels), Some(catalog)) => {
                        assert_eq!(catalog.levels, canonical(&within(case, levels)), "{label}");
                        for map in &catalog.maps {
                            assert_eq!(map.directory, catalog.levels.join(&map.name), "{label}");
                            assert!(map.directory.is_absolute(), "{label}");
                        }
                    }
                    (levels, found) => {
                        panic!("{label}: the maps were to be in {levels:?}, and are {found:?}")
                    }
                }
            }
        }
    }

    #[test]
    fn first_usable_gives_the_canonical_levels_folder() {
        let dir = tempfile::tempdir().unwrap();
        let case = dir.path();
        let install = case.join("Install");
        let levels = install.join("n64/extracted/levels");
        n64_map(&levels, "mount1");
        let none = Path::new("");
        assert_eq!(
            first_usable(Expansion::N64, none, &install, &install),
            Some(canonical(&levels))
        );
        // A relative asset root, taken against the working folder.
        assert_eq!(
            first_usable(Expansion::N64, Path::new("Install/Gauntlet"), none, case),
            Some(canonical(&levels))
        );
        assert_eq!(
            first_usable(Expansion::Dreamcast, none, &install, &install),
            None
        );
        // No root at all: nothing is searched, the folder this process works in included.
        assert_eq!(first_usable(Expansion::N64, none, none, none), None);
    }

    #[test]
    fn of_installation_finds_the_games_folder_loosely() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path().join("Install");
        fs::create_dir_all(root.join("GAUNTLET")).unwrap();
        assert_eq!(
            LaunchRoots::of_installation(&root),
            LaunchRoots {
                asset_root: Some(root.join("GAUNTLET")),
                executable_directory: Some(root.clone()),
                working_directory: Some(root.clone()),
            }
        );
        // Without the folder, with a file of its name, or in a missing installation, the asset
        // root is the folder of its name all the same.
        let bare = dir.path().join("Bare");
        fs::create_dir(&bare).unwrap();
        let file = dir.path().join("File");
        fs::create_dir(&file).unwrap();
        fs::write(file.join("Gauntlet"), b"not a folder").unwrap();
        let missing = dir.path().join("Missing");
        for root in [bare, file, missing] {
            assert_eq!(
                LaunchRoots::of_installation(&root).asset_root,
                Some(root.join("Gauntlet"))
            );
        }
    }

    #[test]
    fn of_installation_takes_a_relative_folder_against_the_working_folder_once() {
        // A relative installation has its absolute form's roots, so that the search starts at
        // the installation's game folder and not at the installation's name joined to itself.
        // Nothing is searched: the folder this process works in lies among the repository's
        // sources, whose assets may hold the player's own trees.
        let relative = Path::new("no installation here").join("Install");
        let absolute = std::env::current_dir().unwrap().join(&relative);
        let roots = LaunchRoots::of_installation(&relative);
        assert_eq!(
            roots,
            LaunchRoots {
                asset_root: Some(absolute.join(GAME_ASSETS)),
                executable_directory: Some(absolute.clone()),
                working_directory: Some(absolute.clone()),
            }
        );
        assert_eq!(roots, LaunchRoots::of_installation(&absolute));
    }
}
