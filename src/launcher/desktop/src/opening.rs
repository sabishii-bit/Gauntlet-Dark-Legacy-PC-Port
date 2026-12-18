//! Checked local paths and session-approved links sent to the system's default applications.

use std::fs;
use std::io;
use std::path::Path;

use gdl_install::{InstallFolder, LOGS_DIR, STATE_DIR, check_links, is_game_log};
use gdl_session::error::{LauncherError, SessionError};

/// System effects stay behind a seam so command tests only record what would be opened.
pub(crate) trait Opening: Send + Sync {
    fn folder(&self, path: &Path) -> io::Result<()>;
    fn file(&self, path: &Path) -> io::Result<()>;
    fn link(&self, url: &str) -> io::Result<()>;
}

/// Checks and previews cannot start a file association or a browser.
pub(crate) struct RefusingOpening;

impl Opening for RefusingOpening {
    fn folder(&self, _path: &Path) -> io::Result<()> {
        Err(io::ErrorKind::PermissionDenied.into())
    }

    fn file(&self, _path: &Path) -> io::Result<()> {
        Err(io::ErrorKind::PermissionDenied.into())
    }

    fn link(&self, _url: &str) -> io::Result<()> {
        Err(io::ErrorKind::PermissionDenied.into())
    }
}

/// Uses the native free functions without registering any page-accessible opener commands.
pub(crate) struct SystemOpening;

impl SystemOpening {
    fn on_host(target: &std::ffi::OsStr) -> Option<io::Result<()>> {
        #[cfg(target_os = "linux")]
        if crate::host::bundled() {
            return match crate::platform::open_on_host(
                target,
                &crate::host::environment(),
                crate::host::working_folder().as_deref(),
            ) {
                Ok(true) => Some(Ok(())),
                Ok(false) => None,
                Err(error) => Some(Err(error)),
            };
        }
        let _ = target;
        None
    }
}

impl Opening for SystemOpening {
    fn folder(&self, path: &Path) -> io::Result<()> {
        SystemOpening::on_host(path.as_os_str()).unwrap_or_else(|| {
            tauri_plugin_opener::open_path(path, None::<&str>).map_err(io::Error::other)
        })
    }

    fn file(&self, path: &Path) -> io::Result<()> {
        SystemOpening::on_host(path.as_os_str()).unwrap_or_else(|| {
            tauri_plugin_opener::open_path(path, None::<&str>).map_err(io::Error::other)
        })
    }

    fn link(&self, url: &str) -> io::Result<()> {
        SystemOpening::on_host(std::ffi::OsStr::new(url)).unwrap_or_else(|| {
            tauri_plugin_opener::open_url(url, None::<&str>).map_err(io::Error::other)
        })
    }
}

/// Rechecks the path immediately before the system sees it; a file must never run as a folder.
pub(crate) fn open_folder(opening: &dyn Opening, path: &Path) -> Result<(), LauncherError> {
    check_links(path).map_err(|error| LauncherError::files(&error))?;
    let folder = InstallFolder::at(path).map_err(|error| LauncherError::folder(&error))?;
    opening
        .folder(folder.root())
        .map_err(|error| LauncherError::io(&error))
}

/// Opens only a regular log directly inside this installation's logs, after the session has
/// supplied the path of the game it started. No caller-supplied filename reaches the opener.
pub(crate) fn open_file(
    opening: &dyn Opening,
    folder: &Path,
    path: &Path,
) -> Result<(), LauncherError> {
    let refused = || {
        LauncherError::session(&SessionError::NoGameLog {
            folder: folder.into(),
        })
    };
    if path.parent() != Some(folder.join(STATE_DIR).join(LOGS_DIR).as_path())
        || !path.file_name().is_some_and(is_game_log)
    {
        return Err(refused());
    }
    check_links(path).map_err(|_| refused())?;
    let metadata = fs::symlink_metadata(path).map_err(|_| refused())?;
    if !metadata.is_file() || metadata.file_type().is_symlink() {
        return Err(refused());
    }
    opening
        .file(path)
        .map_err(|error| LauncherError::io(&error))
}

/// The session resolves the link id before this function receives its fixed target URL.
pub(crate) fn open_link(opening: &dyn Opening, url: &str) -> Result<(), LauncherError> {
    opening.link(url).map_err(|error| LauncherError::io(&error))
}

#[cfg(test)]
mod tests {
    use std::path::PathBuf;
    use std::sync::Mutex;

    use super::*;

    #[derive(Default)]
    struct RecordingOpening {
        folders: Mutex<Vec<PathBuf>>,
        files: Mutex<Vec<PathBuf>>,
        links: Mutex<Vec<String>>,
    }

    impl Opening for RecordingOpening {
        fn folder(&self, path: &Path) -> io::Result<()> {
            self.folders.lock().unwrap().push(path.into());
            Ok(())
        }

        fn file(&self, path: &Path) -> io::Result<()> {
            self.files.lock().unwrap().push(path.into());
            Ok(())
        }

        fn link(&self, url: &str) -> io::Result<()> {
            self.links.lock().unwrap().push(url.into());
            Ok(())
        }
    }

    #[test]
    fn a_linked_folder_is_not_opened() {
        let dir = tempfile::tempdir().unwrap();
        let real = dir.path().join("real");
        fs::create_dir_all(real.join("inside")).unwrap();
        let link = dir.path().join("link");
        gdl_fixtures::link_folder(&link, &real).unwrap();
        let opening = RecordingOpening::default();
        for path in [&link, &link.join("inside"), &link.join("..").join("real")] {
            assert_eq!(
                open_folder(&opening, path).unwrap_err().code,
                "folder.links"
            );
        }
        assert!(opening.folders.lock().unwrap().is_empty());
        open_folder(&opening, &real).unwrap();
        assert_eq!(*opening.folders.lock().unwrap(), [real]);
    }

    #[test]
    fn a_file_is_never_opened_as_a_folder() {
        let dir = tempfile::tempdir().unwrap();
        let file = dir.path().join("settings.json");
        fs::write(&file, b"{}").unwrap();
        let opening = RecordingOpening::default();
        assert_eq!(
            open_folder(&opening, &file).unwrap_err().code,
            "folder.notDirectory"
        );
        assert!(opening.folders.lock().unwrap().is_empty());
        assert!(opening.files.lock().unwrap().is_empty());
    }

    #[test]
    fn only_a_regular_game_log_in_the_named_folder_is_opened() {
        let dir = tempfile::tempdir().unwrap();
        let folder = dir.path().join("game");
        let logs = folder.join(STATE_DIR).join(LOGS_DIR);
        fs::create_dir_all(&logs).unwrap();
        let log = logs.join("game-20261201T120000Z.log");
        fs::write(&log, b"synthetic game output").unwrap();
        let opening = RecordingOpening::default();
        open_file(&opening, &folder, &log).unwrap();
        assert_eq!(
            opening.files.lock().unwrap().as_slice(),
            std::slice::from_ref(&log)
        );
        for path in [
            logs.join("settings.json"),
            dir.path().join("game-20261201T120000Z.log"),
        ] {
            fs::write(&path, b"not the session's game log").unwrap();
            assert_eq!(
                open_file(&opening, &folder, &path).unwrap_err().rule,
                "noGameLog"
            );
        }
        fs::remove_file(&log).unwrap();
        fs::create_dir(&log).unwrap();
        assert_eq!(
            open_file(&opening, &folder, &log).unwrap_err().rule,
            "noGameLog"
        );
        assert_eq!(opening.files.lock().unwrap().len(), 1);
    }

    #[test]
    fn a_log_below_a_replaced_folder_is_not_opened() {
        let dir = tempfile::tempdir().unwrap();
        let folder = dir.path().join("game");
        let state = folder.join(STATE_DIR);
        fs::create_dir_all(&state).unwrap();
        let outside = dir.path().join("outside");
        fs::create_dir(&outside).unwrap();
        let log_name = "game-20261201T120000Z.log";
        fs::write(outside.join(log_name), b"untouched").unwrap();
        let logs = state.join(LOGS_DIR);
        gdl_fixtures::link_folder(&logs, &outside).unwrap();
        let opening = RecordingOpening::default();
        assert_eq!(
            open_file(&opening, &folder, &logs.join(log_name))
                .unwrap_err()
                .rule,
            "noGameLog"
        );
        assert!(opening.files.lock().unwrap().is_empty());
        assert_eq!(fs::read(outside.join(log_name)).unwrap(), b"untouched");
    }

    #[test]
    fn refusing_opening_never_accepts_a_target() {
        assert!(RefusingOpening.folder(Path::new("folder")).is_err());
        assert!(RefusingOpening.file(Path::new("file.log")).is_err());
        assert!(RefusingOpening.link("https://example.invalid/").is_err());
    }

    #[test]
    fn an_approved_link_is_sent_to_the_opener() {
        let opening = RecordingOpening::default();
        let url = gdl_session::links::link_url("project").unwrap();
        open_link(&opening, &url).unwrap();
        assert_eq!(*opening.links.lock().unwrap(), [url]);
    }
}
