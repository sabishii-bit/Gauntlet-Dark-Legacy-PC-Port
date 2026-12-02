//! What an installation holds of an expansion, by the names the launcher gives it: the
//! expansion's folder, the receipt and the two tree folders in it, each looked at by its exact
//! path without following a link, the names that differ from those in letter case alone, and
//! every other name in the folder; and how much one of its trees holds. No file is opened, no
//! link followed and nothing changed.

use std::ffi::OsString;
use std::fs;
use std::path::{Path, PathBuf};

use gdl_extract::{Expansion, MAX_TREE_ENTRIES, MAX_TREE_NAME_BYTES, VerifyError};
use gdl_files::{FilesError, is_absent, no_links};

use super::ExpansionError;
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
    /// The other entries beside the expansion's folder named as it but for ASCII letter case:
    /// `N64`. Where the volume tells letter case apart they are folders of their own, which no
    /// change of the launcher's touches. In byte order.
    pub(crate) variants: Vec<String>,
    /// The other entries in the expansion's folder named as a name the launcher owns there but
    /// for ASCII letter case, by their names in it: `Extracted`. Like
    /// [`variants`](Self::variants), no change of the launcher's touches them. In byte order.
    pub(crate) variants_inside: Vec<String>,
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
    fn at(path: &Path) -> Result<Entry, ExpansionError> {
        match fs::symlink_metadata(path) {
            Ok(metadata) if metadata.file_type().is_symlink() => Ok(Entry::Link),
            Ok(metadata) if metadata.is_dir() => Ok(Entry::Folder),
            Ok(metadata) if metadata.is_file() => Ok(Entry::File),
            Ok(_) => Ok(Entry::Other),
            Err(error) if is_absent(&error) => Ok(Entry::Missing),
            Err(source) => Err(ExpansionError::io(path, source)),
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
        TreeName::ALL
            .into_iter()
            .filter(|&tree| self.tree(tree) == Entry::Folder)
            .collect()
    }

    /// Every name in [`variants`](Self::variants) and [`variants_inside`](Self::variants_inside)
    /// of `expansion`, as a report names them: those beside the expansion's folder first, then
    /// those in it under the launcher's name for the folder, `n64/Extracted`.
    pub(crate) fn all_variants(&self, expansion: Expansion) -> Vec<String> {
        let own = expansion.as_str();
        let inside = self
            .variants_inside
            .iter()
            .map(|variant| format!("{own}{SEPARATOR}{variant}"));
        self.variants.iter().cloned().chain(inside).collect()
    }

    /// Each name the launcher owns in the expansion's folder, with what stands there, in the
    /// order of [`OWNED_NAMES`].
    pub(crate) fn owned(&self) -> [(&'static str, Entry); 3] {
        OWNED_NAMES.map(|name| {
            let entry = match TreeName::named(name) {
                Some(tree) => self.tree(tree),
                None => self.receipt,
            };
            (name, entry)
        })
    }

    /// The first name the launcher owns in the expansion's folder, in the order of
    /// [`OWNED_NAMES`], where something stands that the launcher never writes there: a tree's
    /// name that is no folder, a receipt's that is no regular file, or anything that is neither.
    /// A link is none of these, since every judge of the folder tells a link apart first; and
    /// none where every name holds what the launcher writes, or nothing.
    pub(crate) fn wrong_kind(&self) -> Option<&'static str> {
        self.owned()
            .into_iter()
            .find(|&(name, entry)| match entry {
                Entry::Missing | Entry::Link => false,
                Entry::Folder => name == EXPANSION_RECEIPT,
                Entry::File => name != EXPANSION_RECEIPT,
                Entry::Other => true,
            })
            .map(|(name, _)| name)
    }
}

/// What the installation at `root` holds of `expansion`. `<root>` is listed once, the expansion's
/// folder once when it is a folder, and the folder and each owned name in it are looked at by
/// their exact paths, never through a link: nothing in a folder that is a link is looked at.
///
/// A listed name that is the expansion's folder's, or an owned name's, in ASCII letter case but
/// not in bytes is that very entry, and passed over, when the listing holds no name exactly so
/// and the exact path found an entry, as on a volume that ignores letter case; otherwise it is
/// another entry, named in [`Look::variants`] or [`Look::variants_inside`]. A name that is not
/// Unicode is never a variant.
/// A listing or a look the system refuses is the system's refusal, [`ExpansionError::Io`].
pub(crate) fn look(root: &Path, expansion: Expansion) -> Result<Look, ExpansionError> {
    let own = expansion.as_str();
    let folder_path = root.join(own);
    let folder = Entry::at(&folder_path)?;
    let mut looked = Look {
        folder,
        receipt: Entry::Missing,
        on: Entry::Missing,
        off: Entry::Missing,
        variants: case_variants(&listed(root)?, own, folder != Entry::Missing),
        variants_inside: Vec::new(),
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
        looked.variants_inside = inside;
        looked.unknown = unknown_names(&names);
    }
    Ok(looked)
}

/// The names in the folder at `path`, in byte order.
fn listed(path: &Path) -> Result<Vec<OsString>, ExpansionError> {
    let mut names = names_in(path).map_err(|source| ExpansionError::io(path, source))?;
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

/// How many files and bytes one of an expansion's trees holds.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct TreeSize {
    /// How many regular files it holds.
    pub files: u64,
    /// How many bytes they hold together.
    pub bytes: u64,
}

/// How far a walk of a tree may go before it refuses the tree as too large.
#[derive(Clone, Copy, Debug)]
pub(super) struct WalkBounds {
    /// The most entries it lists, folders included.
    pub(super) entries: usize,
    /// The most bytes of path text it keeps, each entry's path under the tree's top with `/`
    /// between its names, taken together.
    pub(super) name_bytes: usize,
}

/// The bounds of a check's walk of a tree, which a walk that counts a tree is held to as well.
pub(super) const TREE_BOUNDS: WalkBounds = WalkBounds {
    entries: MAX_TREE_ENTRIES,
    name_bytes: MAX_TREE_NAME_BYTES,
};

/// The separator between the names of an entry's path in a tree, as the bounds count it.
const SEPARATOR: char = '/';

/// How many files and bytes `expansion`'s tree `tree` in the installation at `root` holds: each
/// regular file's length, listed by one walk that never follows a link, as a check's walk lists a
/// tree. A link of any kind, and anything else that is no regular file or folder, counts as an
/// entry of no bytes. A walk that would list more than [`MAX_TREE_ENTRIES`] entries, or keep more
/// than [`MAX_TREE_NAME_BYTES`] bytes of their paths, stops at the folder it is listing and
/// refuses the tree as [`VerifyError::TooLarge`]. A link at the tree or above it is
/// [`ExpansionError::Links`], and a listing the system refuses, nothing being there among it, is
/// that refusal. Nothing is opened or changed.
pub fn tree_size(
    root: &Path,
    expansion: Expansion,
    tree: TreeName,
) -> Result<TreeSize, ExpansionError> {
    tree_size_within(root, expansion, tree, TREE_BOUNDS)
}

/// How many files and bytes `expansion`'s tree `tree` in the installation at `root` holds, as
/// [`tree_size`] counts them, the walk held to `bounds`.
pub(super) fn tree_size_within(
    root: &Path,
    expansion: Expansion,
    tree: TreeName,
    bounds: WalkBounds,
) -> Result<TreeSize, ExpansionError> {
    let top = root.join(expansion.as_str()).join(tree.as_str());
    size_within(&top, bounds)
}

/// How many files and bytes the tree at `top` holds, as [`tree_size`] counts them, the walk held
/// to `bounds`.
fn size_within(top: &Path, bounds: WalkBounds) -> Result<TreeSize, ExpansionError> {
    no_links(top).map_err(|error| match error {
        FilesError::Link { path } => ExpansionError::Links { path },
        FilesError::Io { path, source } => ExpansionError::Io { path, source },
        error => ExpansionError::Files(error),
    })?;
    let mut size = TreeSize { files: 0, bytes: 0 };
    let mut listed: usize = 0;
    let mut name_bytes: usize = 0;
    let mut folders: Vec<(PathBuf, String)> = vec![(top.to_path_buf(), String::new())];
    while let Some((folder, above)) = folders.pop() {
        let failed = |source| ExpansionError::io(&folder, source);
        for entry in fs::read_dir(&folder).map_err(failed)? {
            let entry = entry.map_err(failed)?;
            let path = format!("{above}{}", entry.file_name().to_string_lossy());
            listed = listed.saturating_add(1);
            name_bytes = name_bytes.saturating_add(path.len());
            if listed > bounds.entries || name_bytes > bounds.name_bytes {
                return Err(ExpansionError::Verify(VerifyError::TooLarge {
                    path: folder,
                }));
            }
            let looked = |source| ExpansionError::io(&entry.path(), source);
            // The entry's own type and length, never a link's target's.
            let file_type = entry.file_type().map_err(looked)?;
            if file_type.is_dir() {
                folders.push((entry.path(), format!("{path}{SEPARATOR}")));
            } else if file_type.is_file() {
                let len = entry.metadata().map_err(looked)?.len();
                size.files = size.files.saturating_add(1);
                size.bytes = size.bytes.saturating_add(len);
            }
        }
    }
    Ok(size)
}

#[cfg(test)]
mod tests {
    use std::fs;

    use gdl_extract::{Expansion, VerifyError};
    use gdl_fixtures::{link_folder, symlink_folder_where_allowed};

    use super::{Entry, Look, TreeSize, WalkBounds, look, size_within, tree_size};
    use crate::expansions::{
        EXPANSION_RECEIPT, EXTRACTED, EXTRACTED_OFF, ExpansionError, TreeName,
    };

    #[test]
    fn a_trees_size_counts_its_files_and_never_follows_a_link() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path();
        let tree = root.join("n64").join(EXTRACTED);
        fs::create_dir_all(tree.join("levels").join("mount1")).unwrap();
        fs::create_dir(tree.join("empty")).unwrap();
        fs::write(tree.join("manifest.json"), b"{}\n").unwrap();
        fs::write(
            tree.join("levels").join("mount1").join("worlds.wad"),
            b"world",
        )
        .unwrap();
        fs::write(tree.join("nothing.bin"), b"").unwrap();
        let counted = TreeSize { files: 3, bytes: 8 };
        assert_eq!(
            tree_size(root, Expansion::N64, TreeName::On).unwrap(),
            counted
        );
        // A link inside the tree counts nothing of what it leads to: a junction on Windows, and
        // a symbolic link where one can be made.
        let elsewhere = root.join("elsewhere");
        fs::create_dir(&elsewhere).unwrap();
        fs::write(elsewhere.join("large.bin"), vec![0; 4096]).unwrap();
        link_folder(&tree.join("joined"), &elsewhere).unwrap();
        assert_eq!(
            tree_size(root, Expansion::N64, TreeName::On).unwrap(),
            counted
        );
        if symlink_folder_where_allowed(&tree.join("linked"), &elsewhere) {
            assert_eq!(
                tree_size(root, Expansion::N64, TreeName::On).unwrap(),
                counted
            );
        }
        // The other tree is its own.
        fs::create_dir_all(root.join("n64").join(EXTRACTED_OFF)).unwrap();
        assert_eq!(
            tree_size(root, Expansion::N64, TreeName::Off).unwrap(),
            TreeSize { files: 0, bytes: 0 }
        );
    }

    #[test]
    fn a_tree_that_is_a_link_or_missing_is_refused() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path();
        let missing = tree_size(root, Expansion::Dreamcast, TreeName::On).unwrap_err();
        assert!(
            matches!(&missing, ExpansionError::Io { source, .. }
                if source.kind() == std::io::ErrorKind::NotFound),
            "{missing:?}"
        );
        let elsewhere = root.join("elsewhere");
        fs::create_dir(&elsewhere).unwrap();
        let link = root.join("dreamcast").join(EXTRACTED);
        fs::create_dir(root.join("dreamcast")).unwrap();
        link_folder(&link, &elsewhere).unwrap();
        match tree_size(root, Expansion::Dreamcast, TreeName::On) {
            Err(ExpansionError::Links { path }) => assert_eq!(path, link),
            other => panic!("{other:?}"),
        }
    }

    #[test]
    fn a_tree_past_its_bounds_is_too_large() {
        let dir = tempfile::tempdir().unwrap();
        let top = dir.path().join("tree");
        fs::create_dir_all(top.join("sub")).unwrap();
        for name in ["a", "b", "c"] {
            fs::write(top.join("sub").join(name), b"x").unwrap();
        }
        // Four entries in all, `sub` and its three, with 18 bytes of their paths: `sub` and
        // `sub/a` to `sub/c`.
        let within = |entries, name_bytes| {
            size_within(
                &top,
                WalkBounds {
                    entries,
                    name_bytes,
                },
            )
        };
        assert_eq!(within(4, 64).unwrap(), TreeSize { files: 3, bytes: 3 });
        assert_eq!(within(4, 18).unwrap(), TreeSize { files: 3, bytes: 3 });
        for (entries, name_bytes) in [(3, 64), (4, 17)] {
            match within(entries, name_bytes) {
                Err(ExpansionError::Verify(VerifyError::TooLarge { path })) => {
                    assert_eq!(path, top.join("sub"));
                }
                other => panic!("{entries} {name_bytes}: {other:?}"),
            }
        }
    }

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
            variants_inside: Vec::new(),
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

        // Beside the launcher's names, each variant is named, those in the expansion's folder by
        // their names in it, reported under the launcher's spelling of it, and none is unknown.
        let n64 = root.join("n64");
        fs::create_dir_all(n64.join(EXTRACTED)).unwrap();
        fs::create_dir(n64.join("Extracted")).unwrap();
        fs::write(n64.join("EXPANSION.JSON"), b"{}").unwrap();
        fs::write(n64.join("notes.txt"), b"mine").unwrap();
        let looked = look(root, Expansion::N64).unwrap();
        assert_eq!(looked.folder, Entry::Folder);
        assert_eq!(looked.on, Entry::Folder);
        assert_eq!(looked.receipt, Entry::Missing);
        assert_eq!(looked.variants, ["N64"]);
        assert_eq!(looked.variants_inside, ["EXPANSION.JSON", "Extracted"]);
        assert_eq!(
            looked.all_variants(Expansion::N64),
            ["N64", "n64/EXPANSION.JSON", "n64/Extracted"]
        );
        assert_eq!(looked.unknown, ["notes.txt"]);
    }

    #[test]
    fn the_first_owned_name_of_the_wrong_kind_is_told() {
        use Entry::{File, Folder, Link, Missing, Other};

        let looked = |on, off, receipt| Look {
            folder: Folder,
            receipt,
            on,
            off,
            variants: Vec::new(),
            variants_inside: Vec::new(),
            unknown: Vec::new(),
        };
        assert_eq!(
            looked(Folder, Missing, File).owned(),
            [
                (EXTRACTED, Folder),
                (EXTRACTED_OFF, Missing),
                (EXPANSION_RECEIPT, File)
            ]
        );
        // What the launcher writes, nothing, or a link, which is told apart before: none.
        for (on, off, receipt) in [
            (Folder, Missing, File),
            (Missing, Folder, File),
            (Folder, Folder, Missing),
            (Missing, Missing, Missing),
            (Link, Link, Link),
        ] {
            assert_eq!(looked(on, off, receipt).wrong_kind(), None);
        }
        for (on, off, receipt, wrong) in [
            (File, Missing, File, EXTRACTED),
            (Folder, Other, File, EXTRACTED_OFF),
            (Folder, Missing, Folder, EXPANSION_RECEIPT),
            (Folder, Missing, Other, EXPANSION_RECEIPT),
            // The first in the order of the launcher's names.
            (Other, File, Folder, EXTRACTED),
            (Link, File, Folder, EXTRACTED_OFF),
        ] {
            assert_eq!(looked(on, off, receipt).wrong_kind(), Some(wrong));
        }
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
        assert_eq!(looked.all_variants(Expansion::N64), Vec::<String>::new());
        assert_eq!(looked.unknown, Vec::<String>::new());
    }
}
