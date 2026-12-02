//! Names looked up as the game looks up the names of its files: in each folder, an entry of
//! exactly the name at once, else the first whose name differs from it only in ASCII letter case,
//! so that a disc's names in whatever case they were written are found on a volume that tells
//! case apart, and an exact name wins where the volume holds both.

use std::borrow::Cow;
use std::ffi::OsStr;
use std::fs;
use std::io;
use std::path::{Component, Path, PathBuf};

/// A folder below which names are looked up as the game looks them up.
pub(crate) struct Locator {
    /// The folder: as given, or as found from the top when it was given missing.
    root: PathBuf,
}

impl Locator {
    /// A locator below `root`. A root that does not exist is looked for again, name by name from
    /// the top of its absolute form, each name as [`match_component`] finds it; a root of which a
    /// name is not found so is kept as given. An error while listing a folder on the way is given
    /// back, as the game's own lookup throws there.
    pub(crate) fn new(root: &Path) -> io::Result<Locator> {
        let given = Locator {
            root: root.to_path_buf(),
        };
        if fs::metadata(root).is_ok() {
            return Ok(given);
        }
        let Ok(absolute) = std::path::absolute(root) else {
            return Ok(given);
        };
        let mut resolved = PathBuf::new();
        let mut named = false;
        for component in absolute.components() {
            let name = match component {
                Component::Prefix(_) | Component::RootDir => {
                    resolved.push(component);
                    continue;
                }
                Component::Normal(name) => name,
                // A listing holds no `.` or `..`, so such a name is never found.
                Component::CurDir | Component::ParentDir => return Ok(given),
            };
            match match_component(&resolved, &name_bytes(name))? {
                Some(found) => resolved = found,
                None => return Ok(given),
            }
            named = true;
        }
        Ok(if named {
            Locator { root: resolved }
        } else {
            given
        })
    }

    /// The entry `relative` names below the root: its names split at `/` and at `\`, empty ones
    /// passed over, each found in the folder the last one found as [`match_component`] finds it,
    /// with no going back to try another. `None` when a name is not found; an error while
    /// listing a folder on the way is given back.
    pub(crate) fn find(&self, relative: &str) -> io::Result<Option<PathBuf>> {
        let mut current = self.root.clone();
        for name in relative.split(['/', '\\']).filter(|name| !name.is_empty()) {
            match match_component(&current, name.as_bytes())? {
                Some(found) => current = found,
                None => return Ok(None),
            }
        }
        Ok(Some(current))
    }
}

/// The entry of `folder` named `name`: one of exactly that name at once, else the first in the
/// listing's order whose name is the same but for ASCII letter case. A folder that cannot be
/// opened holds no such entry; an error while listing one that opened is given back.
fn match_component(folder: &Path, name: &[u8]) -> io::Result<Option<PathBuf>> {
    let Ok(listing) = fs::read_dir(folder) else {
        return Ok(None);
    };
    let mut loose = None;
    for entry in listing {
        let entry = entry?;
        let listed = entry.file_name();
        let listed = name_bytes(&listed);
        if *listed == *name {
            return Ok(Some(entry.path()));
        }
        if loose.is_none() && same_ignoring_case(&listed, name) {
            loose = Some(entry.path());
        }
    }
    Ok(loose)
}

/// Whether two names are the same but for ASCII letter case, the only case the game folds: it
/// never leaves the C locale.
fn same_ignoring_case(a: &[u8], b: &[u8]) -> bool {
    a.eq_ignore_ascii_case(b)
}

/// A name's bytes as the game compares them: as they are on Unix; on Windows as UTF-8, a UTF-16
/// unit that pairs with nothing read as U+FFFD. There the game reads no such unit: its Windows
/// build cannot convert a name holding one, and the conversion throws out of its whole search, so
/// that wherever the search meets one (a name it lists while it looks a name up, a usable map's
/// name, a catalog's path) the game finds no copy, while the launcher reads past it.
pub(crate) fn name_bytes(name: &OsStr) -> Cow<'_, [u8]> {
    #[cfg(windows)]
    {
        match name.to_string_lossy() {
            Cow::Borrowed(text) => Cow::Borrowed(text.as_bytes()),
            Cow::Owned(text) => Cow::Owned(text.into_bytes()),
        }
    }
    #[cfg(not(windows))]
    {
        Cow::Borrowed(name.as_encoded_bytes())
    }
}

#[cfg(test)]
mod tests {
    use std::fs;
    use std::path::Path;

    use super::{Locator, match_component, same_ignoring_case};

    #[test]
    fn only_ascii_letters_fold() {
        assert!(same_ignoring_case(b"Levels", b"LEVELS"));
        assert!(same_ignoring_case(b"worlds.wad", b"WORLDS.WAD"));
        // A letter past ASCII keeps its case, as in the C locale: É is not é.
        assert!(!same_ignoring_case(
            "\u{c9}".as_bytes(),
            "\u{e9}".as_bytes()
        ));
        // Neither does a sign that sits beside a letter's other case in ASCII: `[` is not `{`.
        assert!(!same_ignoring_case(b"[", b"{"));
        assert!(!same_ignoring_case(b"level", b"levels"));
    }

    #[test]
    fn a_folder_that_cannot_be_opened_matches_nothing() {
        let dir = tempfile::tempdir().unwrap();
        let file = dir.path().join("file");
        fs::write(&file, b"not a folder").unwrap();
        for folder in [dir.path().join("missing"), file] {
            assert_eq!(match_component(&folder, b"name").unwrap(), None);
        }
        // A name the folder does not hold in any case is not found either.
        assert_eq!(match_component(dir.path(), b"name").unwrap(), None);
    }

    #[test]
    fn a_loose_name_is_found_folder_by_folder() {
        let dir = tempfile::tempdir().unwrap();
        let deep = dir.path().join("Levels").join("MOUNT1");
        fs::create_dir_all(&deep).unwrap();
        fs::write(deep.join("WORLDS.WAD"), b"world").unwrap();
        let locator = Locator::new(dir.path()).unwrap();
        // Each name in another case, split at either separator, empty names passed over.
        assert_eq!(
            locator.find("levels\\mount1//worlds.wad/").unwrap(),
            Some(deep.join("WORLDS.WAD"))
        );
        // Nothing to look up is the root itself.
        assert_eq!(locator.find("").unwrap(), Some(dir.path().to_path_buf()));
        // A name not found at any depth finds nothing, whatever lies below it.
        assert_eq!(locator.find("levels/tower2/worlds.wad").unwrap(), None);
        assert_eq!(locator.find("other/mount1").unwrap(), None);
    }

    // Only Windows names are UTF-16, in which a unit can pair with nothing.
    #[cfg(windows)]
    #[test]
    fn a_unit_that_pairs_with_nothing_is_read_as_a_replacement() {
        use std::ffi::OsString;
        use std::os::windows::ffi::OsStringExt;

        use super::name_bytes;

        let lone = OsString::from_wide(&[0xD800, u16::from(b'x')]);
        assert_eq!(*name_bytes(&lone), *"\u{FFFD}x".as_bytes());
        // A listing that holds such a name is read past it, and the name is found by that
        // reading, where the game's own lookup cannot convert it.
        let dir = tempfile::tempdir().unwrap();
        fs::write(dir.path().join(&lone), b"lone").unwrap();
        fs::create_dir(dir.path().join("Levels")).unwrap();
        assert_eq!(match_component(dir.path(), b"missing").unwrap(), None);
        assert_eq!(
            match_component(dir.path(), b"levels").unwrap(),
            Some(dir.path().join("Levels"))
        );
        assert_eq!(
            match_component(dir.path(), "\u{FFFD}x".as_bytes()).unwrap(),
            Some(dir.path().join(&lone))
        );
    }

    #[test]
    fn a_root_that_exists_or_cannot_be_found_is_kept_as_given() {
        let dir = tempfile::tempdir().unwrap();
        fs::create_dir(dir.path().join("Install")).unwrap();
        let roots = [
            dir.path().to_path_buf(),
            // Missing, and one of its names is found in no case.
            dir.path().join("Install").join("missing").join("Gauntlet"),
            // Missing, behind a `..`, which no listing holds where an absolute path keeps it.
            dir.path().join("Install").join("..").join("missing"),
        ];
        for root in roots {
            assert_eq!(Locator::new(&root).unwrap().find("").unwrap(), Some(root));
        }
    }

    #[test]
    fn a_missing_root_is_found_in_the_case_its_folders_have() {
        let dir = tempfile::tempdir().unwrap();
        let real = dir.path().join("ASSETS").join("N64");
        fs::create_dir_all(&real).unwrap();
        let given = dir.path().join("assets").join("n64");
        let found = Locator::new(&given).unwrap().find("").unwrap().unwrap();
        // A volume that ignores case holds the root as given; one that tells case apart is
        // searched from the top for it.
        assert_eq!(
            fs::canonicalize(&found).unwrap(),
            fs::canonicalize(&real).unwrap()
        );
        if !given.exists() {
            assert!(found.ends_with(Path::new("ASSETS").join("N64")));
        }
    }
}
