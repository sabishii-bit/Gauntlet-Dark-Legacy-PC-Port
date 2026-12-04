//! Static checks of the files embedded in the launcher's page.

use std::fs;
use std::path::{Path, PathBuf};

mod art;
mod fonts;

/// The source folder, independent of the test process's working folder.
fn ui() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../ui")
}

/// Lists regular files in path order without following links outside the page.
fn files(path: &Path) -> Vec<PathBuf> {
    let metadata = fs::symlink_metadata(path)
        .unwrap_or_else(|error| panic!("{}:1: cannot inspect entry: {error}", path.display()));
    assert!(
        !metadata.file_type().is_symlink(),
        "{}:1: a UI entry must not be a link",
        path.display()
    );
    #[cfg(windows)]
    {
        use std::os::windows::fs::MetadataExt;
        const FILE_ATTRIBUTE_REPARSE_POINT: u32 = 0x400;
        assert_eq!(
            metadata.file_attributes() & FILE_ATTRIBUTE_REPARSE_POINT,
            0,
            "{}:1: a UI entry must not be a reparse point",
            path.display()
        );
    }
    if metadata.is_file() {
        return vec![path.to_owned()];
    }
    assert!(
        metadata.is_dir(),
        "{}:1: a UI entry must be a regular file or folder",
        path.display()
    );
    let entries = fs::read_dir(path)
        .unwrap_or_else(|error| panic!("{}:1: cannot read folder: {error}", path.display()));
    let mut found = Vec::new();
    for entry in entries {
        let entry = entry
            .unwrap_or_else(|error| panic!("{}:1: cannot read entry: {error}", path.display()));
        found.extend(files(&entry.path()));
    }
    found.sort();
    found
}
