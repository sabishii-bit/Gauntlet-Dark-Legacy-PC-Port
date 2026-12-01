//! Legends maps laid out in a folder as the game's catalog tests lay them out: a folder of the
//! map's name under a `levels` folder, holding a world file and an objects file whose words are
//! the catalog tests' own, so that the launcher's search of the maps and the game's are held to
//! the same layouts.

use std::fs;
use std::io;
use std::path::{Path, PathBuf};

/// The world file's words in a map a test lays out, as the game's catalog tests write them.
pub const MAP_WORLD_TEXT: &str = "native world fixture";

/// The objects file's words in a map a test lays out, as the game's catalog tests write them.
pub const MAP_OBJECTS_TEXT: &str = "native objects fixture";

/// Which console's map files a map holds.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum MapKind {
    /// The N64 expansion's: `worlds.wad` and `objects.wad`.
    N64,
    /// The Dreamcast expansion's: `worlds.rom` and `objects.rom`.
    Dreamcast,
}

impl MapKind {
    /// The name of the map's world file.
    pub fn world_file(self) -> &'static str {
        match self {
            MapKind::N64 => "worlds.wad",
            MapKind::Dreamcast => "worlds.rom",
        }
    }

    /// The name of the map's objects file.
    pub fn objects_file(self) -> &'static str {
        match self {
            MapKind::N64 => "objects.wad",
            MapKind::Dreamcast => "objects.rom",
        }
    }
}

/// Makes the map `name` under `levels`, as the game's catalog tests make one: the folder
/// `levels/name`, with every folder above it, and in it the world file holding
/// [`MAP_WORLD_TEXT`] and the objects file holding [`MAP_OBJECTS_TEXT`], each written whole over
/// any file of that name. Gives the map's folder.
pub fn map_at(levels: &Path, name: &str, kind: MapKind) -> io::Result<PathBuf> {
    let directory = levels.join(name);
    fs::create_dir_all(&directory)?;
    fs::write(directory.join(kind.world_file()), MAP_WORLD_TEXT)?;
    fs::write(directory.join(kind.objects_file()), MAP_OBJECTS_TEXT)?;
    Ok(directory)
}

#[cfg(test)]
mod tests {
    use std::fs;

    use super::{MAP_OBJECTS_TEXT, MAP_WORLD_TEXT, MapKind, map_at};
    use crate::folder::tree_entries;

    #[test]
    fn a_map_is_laid_out_as_the_games_tests_lay_one_out() {
        let folder = tempfile::tempdir().unwrap();
        let levels = folder.path().join("Install/n64/extracted/levels");
        // Each kind's two files in a folder of the map's name, every folder above it made.
        let cases = [
            (MapKind::N64, "mount1", ["worlds.wad", "objects.wad"]),
            (MapKind::Dreamcast, "LEVELA1", ["worlds.rom", "objects.rom"]),
        ];
        for (kind, name, [world, objects]) in cases {
            let map = map_at(&levels, name, kind).unwrap();
            assert_eq!(map, levels.join(name));
            assert_eq!((kind.world_file(), kind.objects_file()), (world, objects));
            assert_eq!(
                fs::read(map.join(world)).unwrap(),
                MAP_WORLD_TEXT.as_bytes()
            );
            assert_eq!(
                fs::read(map.join(objects)).unwrap(),
                MAP_OBJECTS_TEXT.as_bytes()
            );
        }
        let laid = tree_entries(folder.path());
        let entries: Vec<String> = laid.keys().cloned().collect();
        let under = "Install/n64/extracted/levels";
        let mut expected = vec![
            "Install".to_owned(),
            "Install/n64".to_owned(),
            "Install/n64/extracted".to_owned(),
            under.to_owned(),
        ];
        for path in [
            "LEVELA1",
            "LEVELA1/objects.rom",
            "LEVELA1/worlds.rom",
            "mount1",
            "mount1/objects.wad",
            "mount1/worlds.wad",
        ] {
            expected.push(format!("{under}/{path}"));
        }
        expected.sort();
        assert_eq!(entries, expected);

        // Laid out again over a map whose files were changed, the map holds the tests' words
        // again, and every entry is as it was laid out first.
        let map = levels.join("mount1");
        fs::write(map.join("worlds.wad"), b"a longer world than the fixture's").unwrap();
        fs::write(map.join("objects.wad"), b"").unwrap();
        assert_ne!(tree_entries(folder.path()), laid);
        assert_eq!(map_at(&levels, "mount1", MapKind::N64).unwrap(), map);
        assert_eq!(tree_entries(folder.path()), laid);
    }

    #[test]
    fn a_map_under_a_file_is_refused() {
        // A `levels` that is a file holds no map: the folder cannot be made, and nothing is.
        let folder = tempfile::tempdir().unwrap();
        let levels = folder.path().join("levels");
        fs::write(&levels, b"not a folder").unwrap();
        map_at(&levels, "mount1", MapKind::N64).unwrap_err();
        assert_eq!(fs::read(&levels).unwrap(), b"not a folder");
        assert_eq!(fs::read_dir(folder.path()).unwrap().count(), 1);
    }
}
