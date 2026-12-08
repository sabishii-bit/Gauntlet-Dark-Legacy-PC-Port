//! The launcher's text state files, such as an installation's launch settings, which another
//! program reads as plain text: written whole, as its JSON state files are, so that a reader, or
//! the next start after a crash, finds either the old file or the new one and never part of
//! either.

use std::path::Path;

use crate::FilesError;
use crate::json::{refuse_unnamed, within_bound, write_whole};

/// Writes `text` whole as the file `path` through `<path>.pending`, as JSON state files are
/// written, refusing more than `limit` bytes and a path that names no file.
///
/// The file holds `text`'s own UTF-8 bytes, its line ends and any mark at its start as given: the
/// caller gives the form the file's readers take. As
/// [`write_json_atomic`](crate::write_json_atomic) writes, the file
/// [`pending_path`](crate::pending_path) names is made new, a stale one removed first, synced and
/// closed, and then replaces `path` in one rename. The caller holds the lock of the folder, which
/// must have no link on its path. A path that names no file is refused as [`FilesError::Io`] with
/// [`std::io::ErrorKind::InvalidInput`], and text of more than `limit` bytes as
/// [`FilesError::TooLarge`], both before anything is written or removed.
pub fn write_text_atomic(path: &Path, text: &str, limit: u64) -> Result<(), FilesError> {
    refuse_unnamed(path)?;
    within_bound(path, text.len(), limit)?;
    write_whole(path, text.as_bytes())
}

#[cfg(test)]
mod tests {
    use std::fs;
    use std::io;
    use std::path::Path;

    use gdl_fixtures::{folder_names, link_folder, symlink_file_where_allowed};

    use super::write_text_atomic;
    use crate::error::{assert_io, assert_link};
    use crate::{FilesError, pending_path};

    /// The bound the settings files of these tests are written to: 64 KiB.
    const SETTINGS_LIMIT: u64 = 64 << 10;

    /// A small INI file in the form its writer gives it.
    const SETTINGS: &str = "[launcher]\nschema = 1\n\n[updates]\nautomatic = true\n";

    /// The same file with its one value changed.
    const SETTINGS_OFF: &str = "[launcher]\nschema = 1\n\n[updates]\nautomatic = false\n";

    /// Checks that `result` refused the text written to `at` as past the bound `bound`.
    #[track_caller]
    fn assert_too_large(result: Result<(), FilesError>, at: &Path, bound: u64) {
        match result {
            Err(FilesError::TooLarge { path, limit }) => {
                assert_eq!(path, at);
                assert_eq!(limit, bound);
            }
            other => panic!("{bound}: {other:?}"),
        }
    }

    #[test]
    fn text_is_written_whole_through_a_pending_file() {
        let dir = tempfile::tempdir().unwrap();
        let folder = dir.path().join(".gdl-launcher");
        fs::create_dir(&folder).unwrap();
        let path = folder.join("launch.ini");
        assert_eq!(pending_path(&path), folder.join("launch.ini.pending"));

        // Made new: the file holds the text's bytes, nothing added, and no pending file is left.
        write_text_atomic(&path, SETTINGS, SETTINGS_LIMIT).unwrap();
        assert_eq!(fs::read(&path).unwrap(), SETTINGS.as_bytes());
        assert_eq!(folder_names(&folder).unwrap(), ["launch.ini"]);

        // Unix renames over a file a reader holds open, and the reader keeps reading the old one
        // whole: the file was replaced, not written over.
        #[cfg(unix)]
        let mut held = fs::File::open(&path).unwrap();
        // A mark at the start, CRLF line ends, text past ASCII and no final newline are the
        // caller's, and are written as given.
        let given = "\u{feff}[updates]\r\nautomatic = false\r\n; \u{e9}t\u{e9}";
        write_text_atomic(&path, given, SETTINGS_LIMIT).unwrap();
        assert_eq!(fs::read(&path).unwrap(), given.as_bytes());
        assert_eq!(folder_names(&folder).unwrap(), ["launch.ini"]);
        #[cfg(unix)]
        {
            use std::io::Read;
            let mut old = Vec::new();
            held.read_to_end(&mut old).unwrap();
            assert_eq!(old, SETTINGS.as_bytes());
        }

        // Empty text is an empty file.
        write_text_atomic(&path, "", SETTINGS_LIMIT).unwrap();
        assert!(fs::read(&path).unwrap().is_empty());
        assert_eq!(folder_names(&folder).unwrap(), ["launch.ini"]);

        // A link at the file's own name is replaced by the file, and what it led to is left as it
        // was: the rename takes the name, never the link's target.
        let outside = dir.path().join("outside.ini");
        fs::write(&outside, b"outside").unwrap();
        let linked = folder.join("linked.ini");
        if symlink_file_where_allowed(&linked, &outside) {
            write_text_atomic(&linked, SETTINGS, SETTINGS_LIMIT).unwrap();
            assert!(fs::symlink_metadata(&linked).unwrap().is_file());
            assert_eq!(fs::read(&linked).unwrap(), SETTINGS.as_bytes());
            assert_eq!(fs::read(&outside).unwrap(), b"outside");
        } else {
            eprintln!("skipped the file link: this account may not make one");
        }
    }

    #[test]
    fn a_stale_pending_file_is_removed_first() {
        let dir = tempfile::tempdir().unwrap();
        let outside = dir.path().join("outside");
        fs::create_dir(&outside).unwrap();
        let kept = outside.join("launch.ini");
        fs::write(&kept, b"kept").unwrap();
        let folder = dir.path().join("state");
        fs::create_dir(&folder).unwrap();
        let path = folder.join("launch.ini");
        let pending = pending_path(&path);
        let written = |text: &str| {
            assert_eq!(fs::read(&path).unwrap(), text.as_bytes());
            assert_eq!(folder_names(&folder).unwrap(), ["launch.ini"]);
            assert_eq!(folder_names(&outside).unwrap(), ["launch.ini"]);
            assert_eq!(fs::read(&kept).unwrap(), b"kept");
        };

        // A file from a write cut short, before the file was first made and once it stands.
        fs::write(&pending, b"[updates]\nautoma").unwrap();
        write_text_atomic(&path, SETTINGS, SETTINGS_LIMIT).unwrap();
        written(SETTINGS);
        fs::write(&pending, b"[launcher]\n").unwrap();
        write_text_atomic(&path, SETTINGS_OFF, SETTINGS_LIMIT).unwrap();
        written(SETTINGS_OFF);

        // A link left there is removed itself, never followed: one to a folder, a junction on
        // Windows, then one to a file and one to nothing.
        link_folder(&pending, &outside).unwrap();
        write_text_atomic(&path, SETTINGS, SETTINGS_LIMIT).unwrap();
        written(SETTINGS);
        for target in [kept.clone(), dir.path().join("nowhere.ini")] {
            if !symlink_file_where_allowed(&pending, &target) {
                eprintln!("skipped the file links: this account may not make them");
                break;
            }
            write_text_atomic(&path, SETTINGS_OFF, SETTINGS_LIMIT).unwrap();
            written(SETTINGS_OFF);
        }

        // A folder is no file of the launcher's: the write is refused, and the folder and the file
        // are kept as they were.
        let before = fs::read(&path).unwrap();
        fs::create_dir(&pending).unwrap();
        fs::write(pending.join("inside.ini"), b"inside").unwrap();
        assert_io(write_text_atomic(&path, SETTINGS, SETTINGS_LIMIT), &pending);
        assert_eq!(fs::read(pending.join("inside.ini")).unwrap(), b"inside");
        assert_eq!(fs::read(&path).unwrap(), before);
    }

    #[test]
    fn more_than_the_limit_is_refused_before_anything_is_written() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("launch.ini");
        let pending = pending_path(&path);
        let sized = |len: u64| "x".repeat(usize::try_from(len).unwrap());

        // Text of exactly the bound is written.
        write_text_atomic(&path, &sized(SETTINGS_LIMIT), SETTINGS_LIMIT).unwrap();
        let written = fs::read(&path).unwrap();
        assert_eq!(u64::try_from(written.len()).unwrap(), SETTINGS_LIMIT);

        // A byte more is refused: the file there is kept, a stale pending file too, and no
        // pending file is made.
        fs::write(&pending, b"[updates]\n").unwrap();
        assert_too_large(
            write_text_atomic(&path, &sized(SETTINGS_LIMIT + 1), SETTINGS_LIMIT),
            &path,
            SETTINGS_LIMIT,
        );
        assert_eq!(fs::read(&path).unwrap(), written);
        assert_eq!(fs::read(&pending).unwrap(), b"[updates]\n");
        fs::remove_file(&pending).unwrap();

        // The bound counts bytes, not characters: each of these takes two.
        let accented = "\u{e9}".repeat(4);
        let bytes = u64::try_from(accented.len()).unwrap();
        assert_too_large(
            write_text_atomic(&path, &accented, bytes - 1),
            &path,
            bytes - 1,
        );
        assert_eq!(fs::read(&path).unwrap(), written);
        write_text_atomic(&path, &accented, bytes).unwrap();
        assert_eq!(fs::read(&path).unwrap(), accented.as_bytes());

        // A bound of nothing takes only empty text.
        assert_too_large(write_text_atomic(&path, " ", 0), &path, 0);
        write_text_atomic(&path, "", 0).unwrap();
        assert!(fs::read(&path).unwrap().is_empty());
        assert_eq!(folder_names(dir.path()).unwrap(), ["launch.ini"]);

        // The bound is held before the folders are looked at: under a folder that is not there,
        // the text is refused as too large, and nothing is made.
        let missing = dir.path().join("missing").join("launch.ini");
        assert_too_large(write_text_atomic(&missing, &sized(2), 1), &missing, 1);
        assert_eq!(folder_names(dir.path()).unwrap(), ["launch.ini"]);
    }

    #[test]
    fn a_path_that_names_no_file_or_runs_through_a_link_is_refused() {
        let dir = tempfile::tempdir().unwrap();

        // No name to write to, nor one to name a pending file after.
        for unnamed in [Path::new(""), Path::new("..")] {
            let source = assert_io(
                write_text_atomic(unnamed, SETTINGS, SETTINGS_LIMIT),
                unnamed,
            );
            assert_eq!(source.kind(), io::ErrorKind::InvalidInput, "{source}");
        }

        // A link to a folder above it, a junction on Windows: nothing is written where it leads.
        let real = dir.path().join("real");
        fs::create_dir(&real).unwrap();
        let link = dir.path().join("link");
        link_folder(&link, &real).unwrap();
        assert_link(
            write_text_atomic(&link.join("launch.ini"), SETTINGS, SETTINGS_LIMIT),
            &link,
        );
        let deeper = link.join(".gdl-launcher").join("launch.ini");
        assert_link(write_text_atomic(&deeper, SETTINGS, SETTINGS_LIMIT), &link);
        assert!(folder_names(&real).unwrap().is_empty());

        // A folder that is not there: nothing is made in it, or in its place.
        let missing = dir.path().join("missing").join("launch.ini");
        let source = assert_io(
            write_text_atomic(&missing, SETTINGS, SETTINGS_LIMIT),
            &pending_path(&missing),
        );
        assert_eq!(source.kind(), io::ErrorKind::NotFound, "{source}");
        assert_eq!(folder_names(dir.path()).unwrap(), ["link", "real"]);
    }
}
