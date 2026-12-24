//! The embedded words needed before the page can paint.

use std::collections::BTreeMap;

use gdl_session::log::{LauncherLog, Level};
use gdl_session::view::input::{Purpose, Slot};

/// The keys read by the native window, also checked against the page's table.
pub(crate) const RUST_KEYS: [&str; 10] = [
    "window.title",
    "native.dialog.gamecube.title",
    "native.dialog.gamecube.filter",
    "native.dialog.n64.title",
    "native.dialog.n64.filter",
    "native.dialog.dreamcast.title",
    "native.dialog.dreamcast.filter",
    "native.dialog.folder.title",
    "native.dialog.mods.title",
    "native.dialog.installation.title",
];
const TABLE: &str = include_str!("../../ui/strings/en.json");

pub(crate) struct Strings {
    words: BTreeMap<&'static str, String>,
}

impl Strings {
    /// Loads only native keys; a broken entry remains identifiable in the window and log.
    pub(crate) fn load(log: &LauncherLog) -> Self {
        Self::read(TABLE, &mut |detail| log.line(Level::Error, detail))
    }

    fn read(table: &str, report: &mut impl FnMut(&str)) -> Self {
        let value = match serde_json::from_str::<serde_json::Value>(table) {
            Ok(value) => value,
            Err(error) => {
                report(&format!(
                    "The embedded word table could not be read: {error}"
                ));
                serde_json::Value::Null
            }
        };
        let words = RUST_KEYS
            .into_iter()
            .map(|key| {
                let word = value["strings"][key].as_str().unwrap_or_else(|| {
                    report(&format!("The embedded word table has no string for {key}"));
                    key
                });
                (key, word.to_owned())
            })
            .collect();
        Self { words }
    }

    pub(crate) fn window_title(&self) -> &str {
        &self.words[RUST_KEYS[0]]
    }

    /// The title and filter name for the console whose dump is being chosen.
    pub(crate) fn source_dialog(&self, slot: Slot) -> (&str, &str) {
        let (title, filter) = match slot {
            Slot::Gamecube => (
                "native.dialog.gamecube.title",
                "native.dialog.gamecube.filter",
            ),
            Slot::N64 => ("native.dialog.n64.title", "native.dialog.n64.filter"),
            Slot::Dreamcast => (
                "native.dialog.dreamcast.title",
                "native.dialog.dreamcast.filter",
            ),
        };
        (&self.words[title], &self.words[filter])
    }

    pub(crate) fn mod_folder_dialog(&self) -> &str {
        &self.words["native.dialog.mods.title"]
    }

    /// Locating an installation and choosing a destination ask distinct questions.
    pub(crate) fn folder_dialog(&self, purpose: Purpose) -> &str {
        &self.words[match purpose {
            Purpose::Installation => "native.dialog.installation.title",
            Purpose::InstallDestination => "native.dialog.folder.title",
        }]
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn every_key_rust_reads_is_in_the_table() {
        let strings = Strings::read(TABLE, &mut |detail| panic!("{detail}"));
        let table: serde_json::Value = serde_json::from_str(TABLE).unwrap();
        for key in RUST_KEYS {
            assert_eq!(strings.words[key], table["strings"][key].as_str().unwrap());
            assert!(!strings.words[key].is_empty());
        }
    }

    #[test]
    fn a_missing_or_non_string_word_is_logged_and_names_its_key() {
        for table in ["{}", r#"{"strings":{"window.title":42}}"#, "not JSON"] {
            let mut log = Vec::new();
            let strings = Strings::read(table, &mut |detail| log.push(detail.to_owned()));
            assert_eq!(strings.window_title(), "window.title");
            assert!(log.iter().any(|line| line.contains("window.title")));
        }
    }

    #[test]
    fn every_dialog_reads_its_own_title_and_filter() {
        let strings = Strings::read(TABLE, &mut |detail| panic!("{detail}"));
        for (slot, prefix) in [
            (Slot::Gamecube, "native.dialog.gamecube"),
            (Slot::N64, "native.dialog.n64"),
            (Slot::Dreamcast, "native.dialog.dreamcast"),
        ] {
            let (title, filter) = strings.source_dialog(slot);
            assert_eq!(title, strings.words[format!("{prefix}.title").as_str()]);
            assert_eq!(filter, strings.words[format!("{prefix}.filter").as_str()]);
        }
        assert_eq!(
            strings.folder_dialog(Purpose::Installation),
            strings.words["native.dialog.installation.title"]
        );
        assert_eq!(
            strings.folder_dialog(Purpose::InstallDestination),
            strings.words["native.dialog.folder.title"]
        );
    }
}
