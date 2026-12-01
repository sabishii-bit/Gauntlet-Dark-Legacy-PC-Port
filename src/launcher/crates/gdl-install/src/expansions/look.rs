//! What an installation holds of an expansion, by the names the launcher gives it: the
//! expansion's folder, the receipt and the two tree folders in it, each looked at by its exact
//! path without following a link, the names that differ from those in letter case alone, and
//! every other name in the folder. No file is opened, no link followed and nothing changed.

use std::ffi::OsString;
use std::fs;
use std::path::Path;

use gdl_extract::Expansion;
use gdl_files::{FilesError, is_absent};

use super::names::{EXPANSION_RECEIPT, OWNED_NAMES, TreeName};
use crate::folder::names_in;

/// What an installation holds of an expansion, by the launcher's names.
#[derive(Clone, Debug, PartialEq, Eq)]
pub(crate) struct Look {
    /// The expansion's folder, `<root>/<p>`.
    pub(crate) folder: Entry,
    /// The receipt, `<p>/expansion.json`.
    pub(crate) receipt: Entry,
    /// The tree while the expansion is on, `<p>/extracted`.
    pub(crate) on: Entry,
    /// The tree while the expansion is off, `<p>/extracted.off`.
    pub(crate) off: Entry,
    /// The other entries named as the expansion's folder, or as a name the launcher owns in it,
    /// but for ASCII letter case: `N64`, `n64/Extracted`. Where the volume tells letter case
    /// apart they are folders of their own, which no change of the launcher's touches. In byte
    /// order, those beside the expansion's folder first.
    pub(crate) variants: Vec<String>,
    /// Every other name in the expansion's folder, the player's or another program's, in byte
    /// order; a name that is not Unicode with U+FFFD for each part of it that is not.
    pub(crate) unknown: Vec<String>,
}

/// What stands at one of the launcher's names, looked at without following a link.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum Entry {
    /// Nothing.
    Missing,
    /// A folder.
    Folder,
    /// A regular file.
    File,
    /// A symbolic link, or on Windows a junction or a mount point.
    Link,
    /// Anything else, such as a FIFO or a device.
    Other,
}

impl Entry {
    /// What stands at `path`, looked at without following a link. A look the system refuses,
    /// other than for nothing being there, is an error.
    fn at(path: &Path) -> Result<Entry, FilesError> {
        match fs::symlink_metadata(path) {
            Ok(metadata) if metadata.file_type().is_symlink() => Ok(Entry::Link),
            Ok(metadata) if metadata.is_dir() => Ok(Entry::Folder),
            Ok(metadata) if metadata.is_file() => Ok(Entry::File),
            Ok(_) => Ok(Entry::Other),
            Err(error) if is_absent(&error) => Ok(Entry::Missing),
            Err(source) => Err(FilesError::Io {
                path: path.to_path_buf(),
                source,
            }),
        }
    }
}

impl Look {
    /// What stands at the tree folder `tree`.
    pub(crate) fn tree(&self, tree: TreeName) -> Entry {
        match tree {
            TreeName::On => self.on,
            TreeName::Off => self.off,
        }
    }

    /// The tree folders that stand as folders, the one that is on first.
    pub(crate) fn trees(&self) -> Vec<TreeName> {
        [TreeName::On, TreeName::Off]
            .into_iter()
            .filter(|&tree| self.tree(tree) == Entry::Folder)
            .collect()
    }

    /// Each name the launcher owns in the expansion's folder, with what stands there, in the
    /// order of [`OWNED_NAMES`].
    pub(crate) fn owned(&self) -> [(&'static str, Entry); 3] {
        [
            (TreeName::On.as_str(), self.on),
            (TreeName::Off.as_str(), self.off),
            (EXPANSION_RECEIPT, self.receipt),
        ]
    }
}

/// What the installation at `root` holds of `expansion`. `<root>` is listed once, the expansion's
/// folder once when it is a folder, and the folder and each owned name in it are looked at by
/// their exact paths, never through a link: nothing in a folder that is a link is looked at.
///
/// A listed name that is the expansion's folder's, or an owned name's, in ASCII letter case but
/// not in bytes is that very entry, and passed over, when the listing holds no name exactly so
/// and the exact path found an entry, as on a volume that ignores letter case; otherwise it is
/// another entry, named in [`Look::variants`]. A name that is not Unicode is never a variant.
/// A listing or a look the system refuses is an error.
pub(crate) fn look(root: &Path, expansion: Expansion) -> Result<Look, FilesError> {
    let own = expansion.as_str();
    let folder_path = root.join(own);
    let folder = Entry::at(&folder_path)?;
    let mut variants = case_variants(&listed(root)?, own, folder != Entry::Missing);
    let mut looked = Look {
        folder,
        receipt: Entry::Missing,
        on: Entry::Missing,
        off: Entry::Missing,
        variants: Vec::new(),
        unknown: Vec::new(),
    };
    if folder == Entry::Folder {
        looked.on = Entry::at(&folder_path.join(TreeName::On.as_str()))?;
        looked.off = Entry::at(&folder_path.join(TreeName::Off.as_str()))?;
        looked.receipt = Entry::at(&folder_path.join(EXPANSION_RECEIPT))?;
        let names = listed(&folder_path)?;
        let mut inside: Vec<String> = looked
            .owned()
            .into_iter()
            .flat_map(|(name, entry)| case_variants(&names, name, entry != Entry::Missing))
            .collect();
        inside.sort();
        variants.extend(inside.into_iter().map(|variant| format!("{own}/{variant}")));
        looked.unknown = unknown_names(&names);
    }
    looked.variants = variants;
    Ok(looked)
}

/// The names in the folder at `path`, in byte order.
fn listed(path: &Path) -> Result<Vec<OsString>, FilesError> {
    let mut names = names_in(path).map_err(|source| FilesError::Io {
        path: path.to_path_buf(),
        source,
    })?;
    names.sort_by(|a, b| a.as_encoded_bytes().cmp(b.as_encoded_bytes()));
    Ok(names)
}

/// The names among `names` that are `exact` in ASCII letter case alone, each an entry of its own:
/// none when the listing holds no name exactly so while the exact path found an entry, since the
/// one such name is then that very entry on a volume that ignores letter case.
fn case_variants(names: &[OsString], exact: &str, found: bool) -> Vec<String> {
    let listed_exactly = names.iter().any(|name| name == exact);
    if found && !listed_exactly {
        return Vec::new();
    }
    names
        .iter()
        .filter_map(|name| name.to_str())
        .filter(|name| *name != exact && name.eq_ignore_ascii_case(exact))
        .map(str::to_owned)
        .collect()
}

/// The names among `names`, the expansion's folder's, that are neither a name the launcher owns
/// nor one in ASCII letter case alone, in their order.
fn unknown_names(names: &[OsString]) -> Vec<String> {
    names
        .iter()
        .filter(|name| {
            !name
                .to_str()
                .is_some_and(|name| OWNED_NAMES.iter().any(|own| own.eq_ignore_ascii_case(name)))
        })
        .map(|name| name.to_string_lossy().into_owned())
        .collect()
}

#[cfg(test)]
mod tests {
    use std::fs;

    use gdl_extract::Expansion;
    use gdl_fixtures::link_folder;

    use super::{Entry, Look, look};
    use crate::expansions::{EXPANSION_RECEIPT, EXTRACTED, EXTRACTED_OFF, TreeName};

    #[test]
    fn each_owned_name_is_looked_at_and_every_other_listed() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path();
        // Nothing yet: the folder and every name in it missing, the other expansion's folder no
        // business of this one's.
        fs::create_dir_all(root.join("dreamcast").join(EXTRACTED)).unwrap();
        let nothing = Look {
            folder: Entry::Missing,
            receipt: Entry::Missing,
            on: Entry::Missing,
            off: Entry::Missing,
            variants: Vec::new(),
            unknown: Vec::new(),
        };
        assert_eq!(look(root, Expansion::N64).unwrap(), nothing);

        let n64 = root.join("n64");
        fs::create_dir_all(n64.join(EXTRACTED)).unwrap();
        fs::write(n64.join(EXPANSION_RECEIPT), b"{}").unwrap();
        fs::write(n64.join("notes.txt"), b"mine").unwrap();
        fs::write(n64.join("legends.z64"), b"a dump").unwrap();
        fs::create_dir(n64.join("audio")).unwrap();
        let looked = look(root, Expansion::N64).unwrap();
        assert_eq!(looked.folder, Entry::Folder);
        assert_eq!(looked.on, Entry::Folder);
        assert_eq!(looked.off, Entry::Missing);
        assert_eq!(looked.receipt, Entry::File);
        assert_eq!(looked.trees(), [TreeName::On]);
        assert_eq!(looked.variants, Vec::<String>::new());
        assert_eq!(looked.unknown, ["audio", "legends.z64", "notes.txt"]);

        // Both trees stand, the one that is on first; a file where a tree should be is no tree.
        fs::create_dir(n64.join(EXTRACTED_OFF)).unwrap();
        assert_eq!(
            look(root, Expansion::N64).unwrap().trees(),
            [TreeName::On, TreeName::Off]
        );
        fs::remove_dir(n64.join(EXTRACTED)).unwrap();
        fs::write(n64.join(EXTRACTED), b"not a tree").unwrap();
        let looked = look(root, Expansion::N64).unwrap();
        assert_eq!(looked.on, Entry::File);
        assert_eq!(looked.trees(), [TreeName::Off]);
    }

    #[test]
    fn nothing_is_looked_at_through_a_link() {
        let dir = tempfile::tempdir().unwrap();
        let elsewhere = dir.path().join("elsewhere");
        fs::create_dir_all(elsewhere.join(EXTRACTED)).unwrap();
        fs::write(elsewhere.join("notes.txt"), b"not the installation's").unwrap();
        // A link at the expansion's folder: what it leads to is not looked at.
        let linked = dir.path().join("linked");
        fs::create_dir(&linked).unwrap();
        link_folder(&linked.join("n64"), &elsewhere).unwrap();
        let looked = look(&linked, Expansion::N64).unwrap();
        assert_eq!(looked.folder, Entry::Link);
        assert_eq!(looked.on, Entry::Missing);
        assert_eq!(looked.unknown, Vec::<String>::new());

        // A link at a tree's name is a link, whatever it leads to.
        let inside = dir.path().join("inside");
        fs::create_dir_all(inside.join("n64")).unwrap();
        link_folder(&inside.join("n64").join(EXTRACTED), &elsewhere).unwrap();
        let looked = look(&inside, Expansion::N64).unwrap();
        assert_eq!(looked.folder, Entry::Folder);
        assert_eq!(looked.on, Entry::Link);
        assert_eq!(looked.trees(), Vec::<TreeName>::new());
    }

    // A volume that tells letter case apart holds names that differ only in it; Windows' do not,
    // unless a folder is made to.
    #[cfg(unix)]
    #[test]
    fn a_name_in_another_letter_case_is_a_variant_where_the_volume_tells_case_apart() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path();
        // Where the launcher's name is absent, the variant is no entry of the launcher's.
        fs::create_dir_all(root.join("N64").join(EXTRACTED)).unwrap();
        let looked = look(root, Expansion::N64).unwrap();
        assert_eq!(looked.folder, Entry::Missing);
        assert_eq!(looked.variants, ["N64"]);

        // Beside the launcher's names, each variant is named, those in the expansion's folder
        // under the launcher's spelling of it, and none is unknown.
        let n64 = root.join("n64");
        fs::create_dir_all(n64.join(EXTRACTED)).unwrap();
        fs::create_dir(n64.join("Extracted")).unwrap();
        fs::write(n64.join("EXPANSION.JSON"), b"{}").unwrap();
        fs::write(n64.join("notes.txt"), b"mine").unwrap();
        let looked = look(root, Expansion::N64).unwrap();
        assert_eq!(looked.folder, Entry::Folder);
        assert_eq!(looked.on, Entry::Folder);
        assert_eq!(looked.receipt, Entry::Missing);
        assert_eq!(
            looked.variants,
            ["N64", "n64/EXPANSION.JSON", "n64/Extracted"]
        );
        assert_eq!(looked.unknown, ["notes.txt"]);
    }

    #[cfg(windows)]
    #[test]
    fn a_name_in_another_letter_case_is_the_launchers_where_the_volume_ignores_case() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path();
        fs::create_dir_all(root.join("N64").join("Extracted")).unwrap();
        fs::write(root.join("N64").join("Expansion.json"), b"{}").unwrap();
        let looked = look(root, Expansion::N64).unwrap();
        assert_eq!(looked.folder, Entry::Folder);
        assert_eq!(looked.on, Entry::Folder);
        assert_eq!(looked.receipt, Entry::File);
        assert_eq!(looked.variants, Vec::<String>::new());
        assert_eq!(looked.unknown, Vec::<String>::new());
    }
}
