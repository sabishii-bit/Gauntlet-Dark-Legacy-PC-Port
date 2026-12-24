//! Configure the local campaign and mod directories for an installed game.

use super::{LauncherError, Path, Purpose, Session, SessionError, checked, problem};

impl Session {
    /// The desktop supplies an optional root from its native chooser only. Record
    /// that choice after a successful install. Never grant an installation merely
    /// because the page asked to inspect a folder.
    pub fn set_mod_folder(
        &self,
        folder: &Path,
        selected: Option<&Path>,
    ) -> Result<(), LauncherError> {
        let destination = checked(folder)?;
        let root = destination.as_path();
        self.check_given(root)?;
        let refuse = || problem(SessionError::NotChangeable { path: root.into() });
        let view = self.shared.folder_view(root, Purpose::Installation);
        if !view.can_change || !view.can_play {
            return Err(refuse());
        }
        let parent = checked(selected.unwrap_or(root))?;
        let parent = parent.as_path();
        // The game's campaign reader accepts only local, fixed storage on Windows.
        #[cfg(windows)]
        if !gdl_files::on_fixed_drive(parent) {
            return Err(refuse());
        }
        let plain = |path: &Path| {
            gdl_files::no_links(path).map_err(|_| refuse())?;
            #[cfg(windows)]
            {
                use std::os::windows::fs::MetadataExt;
                for part in path.ancestors() {
                    match std::fs::symlink_metadata(part) {
                        Ok(meta) if meta.file_attributes() & 0x400 != 0 => return Err(refuse()),
                        Err(error) if !gdl_files::is_absent(&error) => return Err(refuse()),
                        _ => {}
                    }
                }
            }
            Ok(())
        };
        plain(root)?;
        plain(parent)?;
        if !parent.is_dir() {
            return Err(refuse());
        }
        let actual = parent.canonicalize().map_err(|_| refuse())?;
        let game = root.canonicalize().map_err(|_| refuse())?;
        if actual != game && actual.starts_with(&game) {
            return Err(refuse());
        }
        let file = root.join("config").join("lf-folders.json");
        plain(&file)?;
        if file.try_exists().map_err(|_| refuse())? {
            return Err(refuse());
        }
        let folders = [
            root.join("config"),
            parent.join("Mods"),
            parent.join("Campaigns"),
        ];
        for path in &folders {
            plain(path)?;
            if path.try_exists().map_err(|_| refuse())? && !path.is_dir() {
                return Err(refuse());
            }
        }
        for path in folders {
            if !path.is_dir() {
                std::fs::create_dir(&path).map_err(|_| refuse())?;
            }
            plain(&path)?;
        }
        let settings = serde_json::json!({ "schemaVersion": 1, "root": parent });
        gdl_files::write_json_atomic(&file, &settings, 65536).map_err(|_| refuse())
    }
}
