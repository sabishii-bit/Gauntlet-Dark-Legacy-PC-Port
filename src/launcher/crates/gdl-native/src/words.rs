use std::collections::BTreeMap;
use std::sync::OnceLock;

use serde_json::Value;

pub const NATIVE_KEYS: [&str; 40] = [
    "window.title",
    "action.play",
    "action.copyDetails",
    "common.close",
    "common.technicalDetails",
    "common.copied",
    "error.elevated.refused.title",
    "error.elevated.refused.body",
    "error.root.refused.title",
    "error.root.refused.body",
    "error.system.unsupported.title",
    "error.system.unsupported.body",
    "error.webview.missing.title",
    "error.webview.missing.body",
    "error.webview.tooOld.title",
    "error.webview.tooOld.body",
    "error.window.failedToStart.title",
    "error.window.failedToStart.body",
    "error.internal.title",
    "error.internal.body",
    "native.entry.webkitMissing.title",
    "native.entry.webkitMissing.body",
    "native.entry.webkitMissing.anyDistribution.body",
    "native.entry.webkitTooOld.title",
    "native.entry.webkitTooOld.body",
    "native.entry.webkitTooOld.anyDistribution.body",
    "native.entry.libraryMissing.title",
    "native.entry.libraryMissing.body",
    "native.entry.libraryTooOld.title",
    "native.entry.libraryTooOld.body",
    "native.entry.systemTooOld.title",
    "native.entry.systemTooOld.body",
    "native.entry.noDisplay.title",
    "native.entry.noDisplay.body",
    "native.entry.noRunnablePlace.title",
    "native.entry.noRunnablePlace.body",
    "native.entry.noSpace.title",
    "native.entry.noSpace.body",
    "native.link.webview2",
    "native.link.webview2Standalone",
];

const TABLE: &str = include_str!("../../../ui/strings/en.json");
const STRINGS: &str = "strings";
const OPEN: char = '{';
const CLOSE: char = '}';

#[derive(Debug)]
pub struct Words {
    texts: BTreeMap<&'static str, String>,
    missing: Vec<&'static str>,
}

impl Words {
    pub fn embedded() -> &'static Words {
        static EMBEDDED: OnceLock<Words> = OnceLock::new();
        EMBEDDED.get_or_init(|| Words::read(TABLE))
    }

    pub fn read(table: &str) -> Words {
        let value = serde_json::from_str::<Value>(table).unwrap_or(Value::Null);
        let mut missing = Vec::new();
        let texts = NATIVE_KEYS
            .into_iter()
            .map(|key| {
                let text = value[STRINGS][key].as_str().unwrap_or_else(|| {
                    missing.push(key);
                    key
                });
                (key, text.to_owned())
            })
            .collect();
        Words { texts, missing }
    }

    pub fn text<'a>(&'a self, key: &'a str) -> &'a str {
        self.texts.get(key).map_or(key, String::as_str)
    }

    pub fn missing(&self) -> &[&'static str] {
        &self.missing
    }
}

pub fn fill<V: AsRef<str>>(text: &str, values: &[(&str, V)]) -> String {
    let mut filled = String::with_capacity(text.len());
    let mut rest = text;
    while let Some(open) = rest.find(OPEN) {
        filled.push_str(&rest[..open]);
        let after = &rest[open + OPEN.len_utf8()..];
        let named = after.find(CLOSE).and_then(|close| {
            values
                .iter()
                .find(|(name, _)| *name == &after[..close])
                .map(|(_, value)| (close, value.as_ref()))
        });
        match named {
            Some((close, value)) => {
                filled.push_str(value);
                rest = &after[close + CLOSE.len_utf8()..];
            }
            None => {
                filled.push(OPEN);
                rest = after;
            }
        }
    }
    filled.push_str(rest);
    filled
}

#[cfg(test)]
mod tests {
    use std::collections::BTreeSet;

    use super::*;

    #[test]
    fn every_native_key_has_text_in_the_table() {
        let table: Value = serde_json::from_str(TABLE).unwrap();
        let words = Words::read(TABLE);
        assert!(words.missing().is_empty(), "{:?}", words.missing());
        for key in NATIVE_KEYS {
            let text = table[STRINGS][key].as_str().unwrap_or_default();
            assert!(!text.is_empty(), "{key}");
            assert_eq!(words.text(key), text, "{key}");
            assert_eq!(Words::embedded().text(key), text, "{key}");
        }
    }

    #[test]
    fn each_key_is_listed_once() {
        let unique: BTreeSet<_> = NATIVE_KEYS.into_iter().collect();
        assert_eq!(unique.len(), NATIVE_KEYS.len());
    }

    #[test]
    fn a_missing_or_non_string_word_falls_back_to_its_key_and_is_recorded() {
        for table in [
            "{}",
            r#"{"strings":{"window.title":42}}"#,
            "not JSON",
            r#"{"strings":{"window.title":null}}"#,
        ] {
            let words = Words::read(table);
            assert_eq!(words.text("window.title"), "window.title", "{table}");
            assert_eq!(words.missing(), NATIVE_KEYS, "{table}");
        }
        let words = Words::read(r#"{"strings":{"window.title":"Caption"}}"#);
        assert_eq!(words.text("window.title"), "Caption");
        assert_eq!(words.missing(), &NATIVE_KEYS[1..]);
        assert_eq!(words.text("not.a.native.key"), "not.a.native.key");
    }

    #[test]
    fn fill_replaces_each_named_placeholder() {
        assert_eq!(
            fill("Install {package}, then restart.", &[("package", "libfoo")]),
            "Install libfoo, then restart."
        );
        assert_eq!(
            fill("{a} and {b} and {a}", &[("a", "1"), ("b", "2")]),
            "1 and 2 and 1"
        );
        assert_eq!(fill("No placeholder.", &[("a", "1")]), "No placeholder.");
    }

    #[test]
    fn fill_leaves_unknown_and_unclosed_braces_and_never_refills_a_value() {
        assert_eq!(fill("{other} {a}", &[("a", "1")]), "{other} 1");
        assert_eq!(fill("open { only", &[("a", "1")]), "open { only");
        assert_eq!(fill("ends {a", &[("a", "1")]), "ends {a");
        assert_eq!(fill("{a} {b}", &[("a", "{b}"), ("b", "2")]), "{b} 2");
        assert_eq!(fill("{{a}}", &[("a", "1")]), "{1}");
        let values: [(&str, String); 1] = [("library", "libdbus-1.so.3".to_owned())];
        assert_eq!(fill("Update {library}.", &values), "Update libdbus-1.so.3.");
    }
}
