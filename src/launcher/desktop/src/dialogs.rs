//! Native choices made on blocking workers, parented to the current launcher window.

use std::path::PathBuf;

use gdl_session::view::input::{Purpose, Slot};
use tauri::{AppHandle, Manager, Runtime};
use tauri_plugin_dialog::{DialogExt, FilePath};

use crate::strings::Strings;
use crate::window::WINDOW_LABEL;

/// File extensions include both cases because native choosers need not fold their filters.
const DIALOG_FILTERS: [(Slot, &[&str]); 3] = [
    (
        Slot::Gamecube,
        &["iso", "ISO", "gcm", "GCM", "ciso", "CISO"],
    ),
    (Slot::N64, &["z64", "Z64", "n64", "N64", "v64", "V64"]),
    (Slot::Dreamcast, &["cue", "CUE", "gdi", "GDI"]),
];

/// The choices commands can request, without exposing native dialogs to the page.
pub(crate) trait Dialogs: Send + Sync {
    fn pick_file(&self, slot: Slot) -> Option<PathBuf>;
    fn pick_folder(&self, purpose: Purpose) -> Option<PathBuf>;
    fn pick_mod_folder(&self) -> Option<PathBuf> {
        None
    }
}

/// Checks and previews never request a native choice.
pub(crate) struct RefusingDialogs;

impl Dialogs for RefusingDialogs {
    fn pick_file(&self, _slot: Slot) -> Option<PathBuf> {
        None
    }

    fn pick_folder(&self, _purpose: Purpose) -> Option<PathBuf> {
        None
    }
}

/// Resolves the parent afresh so a recreated window never leaves a stale native handle.
pub(crate) struct PluginDialogs<R: Runtime> {
    app: AppHandle<R>,
    strings: Strings,
}

impl<R: Runtime> PluginDialogs<R> {
    pub(crate) fn new(app: AppHandle<R>, strings: Strings) -> Self {
        Self { app, strings }
    }
}

impl<R: Runtime> Dialogs for PluginDialogs<R> {
    fn pick_file(&self, slot: Slot) -> Option<PathBuf> {
        let window = self.app.get_webview_window(WINDOW_LABEL)?;
        let (title, filter) = self.strings.source_dialog(slot);
        let extensions = DIALOG_FILTERS
            .iter()
            .find(|(console, _)| *console == slot)
            .expect("every source slot has a native filter")
            .1;
        let mut picker = self
            .app
            .dialog()
            .file()
            .set_parent(&window)
            .set_title(title)
            .add_filter(filter, extensions);
        if let Some(folder) = crate::host::starting_folder() {
            picker = picker.set_directory(folder);
        }
        local_path(picker.blocking_pick_file())
    }

    fn pick_mod_folder(&self) -> Option<PathBuf> {
        let window = self.app.get_webview_window(WINDOW_LABEL)?;
        let picker = self
            .app
            .dialog()
            .file()
            .set_parent(&window)
            .set_title(self.strings.mod_folder_dialog());
        local_path(picker.blocking_pick_folder())
    }

    fn pick_folder(&self, purpose: Purpose) -> Option<PathBuf> {
        let window = self.app.get_webview_window(WINDOW_LABEL)?;
        let mut picker = self
            .app
            .dialog()
            .file()
            .set_parent(&window)
            .set_title(self.strings.folder_dialog(purpose));
        if let Some(folder) = crate::host::starting_folder() {
            picker = picker.set_directory(folder);
        }
        local_path(picker.blocking_pick_folder())
    }
}

/// A URL is never a local choice, even when the plugin could convert a file URL to a path.
fn local_path(answer: Option<FilePath>) -> Option<PathBuf> {
    match answer? {
        path @ FilePath::Path(_) => path.into_path().ok(),
        FilePath::Url(_) => None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn every_filter_lists_both_cases() {
        for (slot, extensions) in DIALOG_FILTERS {
            let lower: Vec<_> = extensions
                .iter()
                .copied()
                .filter(|extension| extension.to_ascii_lowercase() == *extension)
                .collect();
            assert_eq!(
                lower,
                match slot {
                    Slot::Gamecube => vec!["iso", "gcm", "ciso"],
                    Slot::N64 => vec!["z64", "n64", "v64"],
                    Slot::Dreamcast => vec!["cue", "gdi"],
                }
            );
            assert_eq!(extensions.len(), lower.len() * 2);
            for extension in lower {
                assert!(extensions.contains(&extension.to_ascii_uppercase().as_str()));
            }
        }
    }

    #[test]
    fn a_url_answer_is_none() {
        for url in [
            "https://example.invalid/dump.iso",
            "file:///tmp/dump.iso",
            "content://provider/dump.iso",
        ] {
            assert!(local_path(Some(FilePath::Url(url.parse().unwrap()))).is_none());
        }
        assert!(local_path(None).is_none());
        let path = PathBuf::from("a local choice.iso");
        assert_eq!(local_path(Some(FilePath::Path(path.clone()))), Some(path));
    }

    #[test]
    fn refusing_dialogs_never_choose_a_path() {
        for (slot, _) in DIALOG_FILTERS {
            assert!(RefusingDialogs.pick_file(slot).is_none());
        }
        for purpose in [Purpose::Installation, Purpose::InstallDestination] {
            assert!(RefusingDialogs.pick_folder(purpose).is_none());
        }
    }
}
