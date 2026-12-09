//! Keeps the words complete, plain and compatible with the session's arguments.

use std::collections::{BTreeMap, BTreeSet};
use std::fs;

use serde_json::{Map, Value, json};

use super::{ui, vocabulary};

const TABLE_PATH: &str = "src/launcher/ui/strings/en.json";
/// The word no key or value of the table may hold, in any letter case: the player is never told
/// of the alpha.
const UNSAID_WORD: &str = "alpha";
/// The categories returned by Intl.PluralRules.
const PLURAL_CATEGORIES: &[&str] = &["zero", "one", "two", "few", "many", "other"];
/// These controls open a dialog or ask the player for a file.
const ELLIPSIS_KEYS: &[&str] = &[
    "action.chooseFolder",
    "action.chooseSource",
    "card.action.add",
    "card.action.forget",
    "card.action.keepOff",
    "card.action.keepOn",
    "card.action.refresh",
    "card.action.remove",
    "card.action.repair",
    "card.action.replace",
    "page.w2.disc.choose",
    "page.w2.disc.chooseAnother",
    "page.w2.folder.change",
    "page.w7.choose",
    "page.w7.chooseAnother",
];

/// Values whose small, fixed rosters are not part of the shared vocabulary file.
const FIXED_VALUES: &[(&str, &[&str])] = &[
    ("console", &["gamecube", "n64", "dreamcast"]),
    ("expansion", &["n64", "dreamcast"]),
    ("platform", &["windows-x64", "linux-x64"]),
    ("region", &["japan", "northAmerica", "europe"]),
    ("tree", &["extracted", "extracted.off"]),
];

/// Reported outcomes whose machine names choose recovery lines.
const RECOVERY_WORDS: &[(&str, &[&str])] = &[
    (
        "install",
        &["rolledBack", "finished", "cleanedUp", "abandonedRemoved"],
    ),
    (
        "update",
        &[
            "rolledBack",
            "rolledBackLauncher",
            "finished",
            "cleanedUp",
            "cleanupLeft",
        ],
    ),
    (
        "expansion",
        &[
            "rolledBack",
            "finished",
            "cleanedUp",
            "cleanupLeft",
            "refused",
        ],
    ),
];

#[derive(Debug)]
struct Table {
    value: Value,
    lines: BTreeMap<Vec<String>, usize>,
}

impl Table {
    fn strings(&self) -> &Map<String, Value> {
        self.value["strings"]
            .as_object()
            .unwrap_or_else(|| panic!("{TABLE_PATH}:1: strings must be an object"))
    }

    fn line(&self, key: &str) -> usize {
        self.lines
            .get(&vec!["strings".into(), key.into()])
            .copied()
            .unwrap_or(1)
    }

    fn require(&self, key: &str) {
        assert!(
            self.strings().contains_key(key),
            "{TABLE_PATH}:1: missing wording {key}"
        );
    }

    fn pair(&self, prefix: &str) {
        self.require(&format!("{prefix}.title"));
        self.require(&format!("{prefix}.body"));
    }

    fn texts(&self) -> Vec<(&str, &str, usize)> {
        let mut texts = Vec::new();
        for (key, value) in self.strings() {
            if let Some(text) = value.as_str() {
                texts.push((key.as_str(), text, self.line(key)));
                continue;
            }
            let forms = value.as_object().unwrap_or_else(|| {
                panic!(
                    "{TABLE_PATH}:{}: {key} must be text or plural forms",
                    self.line(key)
                )
            });
            for (form, value) in forms {
                let line = self.lines[&vec!["strings".into(), key.clone(), form.clone()]];
                let text = value
                    .as_str()
                    .unwrap_or_else(|| panic!("{TABLE_PATH}:{line}: {key}.{form} must be text"));
                texts.push((key.as_str(), text, line));
            }
        }
        texts
    }
}

/// JSON maps discard duplicates and may reorder keys, so source order is read separately.
struct KeyReader<'a> {
    source: &'a str,
    position: usize,
    lines: BTreeMap<Vec<String>, usize>,
}

impl KeyReader<'_> {
    fn line(&self) -> usize {
        self.source[..self.position]
            .bytes()
            .filter(|&byte| byte == b'\n')
            .count()
            + 1
    }

    fn space(&mut self) {
        while self
            .source
            .as_bytes()
            .get(self.position)
            .is_some_and(u8::is_ascii_whitespace)
        {
            self.position += 1;
        }
    }

    fn string(&mut self) -> String {
        let start = self.position;
        self.position += 1;
        loop {
            match self.source.as_bytes()[self.position] {
                b'\\' => self.position += 2,
                b'"' => {
                    self.position += 1;
                    return serde_json::from_str(&self.source[start..self.position])
                        .expect("the complete JSON was validated before reading its keys");
                }
                _ => self.position += 1,
            }
        }
    }

    fn value(&mut self, path: &mut Vec<String>) -> Result<(), (usize, String)> {
        self.space();
        match self.source.as_bytes()[self.position] {
            b'{' => self.object(path)?,
            b'[' => {
                self.position += 1;
                self.space();
                let mut index = 0;
                while self.source.as_bytes()[self.position] != b']' {
                    path.push(index.to_string());
                    self.value(path)?;
                    path.pop();
                    index += 1;
                    self.space();
                    if self.source.as_bytes()[self.position] == b',' {
                        self.position += 1;
                        self.space();
                    }
                }
                self.position += 1;
            }
            b'"' => {
                self.string();
            }
            _ => {
                while self
                    .source
                    .as_bytes()
                    .get(self.position)
                    .is_some_and(|byte| !byte.is_ascii_whitespace() && !b",]}".contains(byte))
                {
                    self.position += 1;
                }
            }
        }
        Ok(())
    }

    fn object(&mut self, path: &mut Vec<String>) -> Result<(), (usize, String)> {
        self.position += 1;
        self.space();
        let mut keys = BTreeSet::new();
        let mut previous: Option<String> = None;
        while self.source.as_bytes()[self.position] != b'}' {
            let line = self.line();
            let start = self.position;
            let key = self.string();
            if !keys.insert(key.clone()) {
                return Err((line, format!("duplicate key {key}")));
            }
            if path.len() == 1 && path[0] == "strings" {
                if previous
                    .as_ref()
                    .is_some_and(|old| old.as_bytes() >= key.as_bytes())
                {
                    return Err((line, format!("{key} is not in byte order")));
                }
                let line_start = self.source[..start].rfind('\n').map_or(0, |at| at + 1);
                if &self.source[line_start..start] != "    " {
                    return Err((
                        line,
                        format!("{key} needs its own line indented four spaces"),
                    ));
                }
                previous = Some(key.clone());
            }
            path.push(key);
            self.lines.insert(path.clone(), line);
            self.space();
            self.position += 1;
            self.value(path)?;
            path.pop();
            self.space();
            if self.source.as_bytes()[self.position] == b',' {
                self.position += 1;
                self.space();
            }
        }
        self.position += 1;
        Ok(())
    }
}

fn read_table(source: &str) -> Result<Table, (usize, String)> {
    let value = serde_json::from_str(source).map_err(|error: serde_json::Error| {
        (error.line(), format!("invalid wording JSON: {error}"))
    })?;
    let mut reader = KeyReader {
        source,
        position: 0,
        lines: BTreeMap::new(),
    };
    reader.value(&mut Vec::new())?;
    if !source.ends_with('\n') {
        return Err((reader.line(), "the table needs a trailing newline".into()));
    }
    Ok(Table {
        value,
        lines: reader.lines,
    })
}

fn table() -> Table {
    let source = fs::read_to_string(ui().join("strings/en.json"))
        .unwrap_or_else(|error| panic!("{TABLE_PATH}:1: cannot read wording: {error}"));
    read_table(&source).unwrap_or_else(|(line, error)| panic!("{TABLE_PATH}:{line}: {error}"))
}

fn placeholders(text: &str) -> Result<BTreeSet<&str>, String> {
    let mut names = BTreeSet::new();
    let mut characters = text.char_indices();
    while let Some((at, character)) = characters.next() {
        if character == '}' {
            return Err("unmatched closing placeholder brace".into());
        }
        if character != '{' {
            continue;
        }
        let end = characters
            .by_ref()
            .find_map(|(at, character)| (character == '}').then_some(at))
            .ok_or("unclosed placeholder")?;
        let name = &text[at + 1..end];
        let mut bytes = name.bytes();
        if !bytes
            .next()
            .is_some_and(|byte| byte.is_ascii_alphabetic() || byte == b'_')
            || !bytes.all(|byte| byte.is_ascii_alphanumeric() || byte == b'_')
        {
            return Err(format!("invalid placeholder {{{name}}}"));
        }
        names.insert(name);
    }
    Ok(names)
}

fn plural(forms: &Map<String, Value>) -> Result<(), String> {
    if !forms.contains_key("other") {
        return Err("plural forms need other".into());
    }
    for (name, value) in forms {
        if !PLURAL_CATEGORIES.contains(&name.as_str()) {
            return Err(format!("unknown plural category {name}"));
        }
        let text = value.as_str().ok_or("a plural form must be text")?;
        if !placeholders(text)?.contains("n") {
            return Err(format!("plural form {name} must take {{n}}"));
        }
    }
    Ok(())
}

fn arguments_fit(text: &str, allowed: &Map<String, Value>) -> Result<(), String> {
    for name in placeholders(text)? {
        if !allowed.contains_key(name) {
            return Err(format!(
                "argument {{{name}}} is not carried by this wording's rule"
            ));
        }
    }
    Ok(())
}

fn arguments_for<'a>(key: &str, vocabulary: &'a Value) -> Result<&'a Map<String, Value>, String> {
    let name = key
        .strip_suffix(".title")
        .or_else(|| key.strip_suffix(".body"))
        .ok_or_else(|| format!("{key} needs a title or body suffix"))?;
    let arguments = if let Some(rule) = name.strip_prefix("notice.") {
        &vocabulary["noticeArgs"][rule]
    } else if let Some(name) = name.strip_prefix("error.") {
        if let Some(code) = vocabulary["args"].get(name) {
            &code["common"]
        } else {
            let (code, rule) = name
                .rsplit_once('.')
                .ok_or_else(|| format!("unknown error wording {key}"))?;
            &vocabulary["args"][code]["rules"][rule]
        }
    } else {
        return Err(format!("{key} is not error or notice wording"));
    };
    arguments
        .as_object()
        .ok_or_else(|| format!("{key} has no declared wording arguments"))
}

fn names(value: &Value) -> impl Iterator<Item = &str> {
    value
        .as_array()
        .expect("src/launcher/crates/gdl-session/tests/data/vocabulary.json:1: expected names")
        .iter()
        .map(|name| {
            name.as_str().expect(
                "src/launcher/crates/gdl-session/tests/data/vocabulary.json:1: expected text",
            )
        })
}

#[test]
fn the_table_is_meta_and_flat_strings_in_byte_order() {
    let table = table();
    let root = table
        .value
        .as_object()
        .unwrap_or_else(|| panic!("{TABLE_PATH}:1: the table must be an object"));
    assert_eq!(
        root.keys().map(String::as_str).collect::<BTreeSet<_>>(),
        BTreeSet::from(["meta", "strings"]),
        "{TABLE_PATH}:1: the table must hold only meta and strings"
    );
    assert_eq!(
        table.value["meta"],
        json!({
            "language": "en-GB", "name": "English", "direction": "ltr",
            "draft": true, "held": []
        }),
        "{TABLE_PATH}:1: the language, draft and held-key metadata must be explicit"
    );
    assert!(
        !table.strings().is_empty(),
        "{TABLE_PATH}:1: the table is empty"
    );
    for (key, value) in table.strings() {
        let line = table.line(key);
        assert!(
            key.contains('.') && key.split('.').all(|part| !part.is_empty()),
            "{TABLE_PATH}:{line}: {key} must be a flat dotted key"
        );
        assert!(
            value.is_string() || value.is_object(),
            "{TABLE_PATH}:{line}: {key} must be text or plural forms"
        );
    }
    let _ = table.texts();
}

#[test]
fn values_are_plain_ascii_and_the_middle_dot() {
    for (key, text, line) in table().texts() {
        assert!(
            text.chars()
                .all(|character| (' '..='~').contains(&character) || character == '\u{b7}'),
            "{TABLE_PATH}:{line}: {key} contains a character outside the lettering's range"
        );
    }
}

/// Every key and text of `value`, at any depth below `path`, that holds [`UNSAID_WORD`] in any
/// letter case, each by its path.
fn naming_the_alpha(value: &Value, path: &mut Vec<String>, found: &mut Vec<Vec<String>>) {
    let names = |text: &str| text.to_ascii_lowercase().contains(UNSAID_WORD);
    match value {
        Value::String(text) if names(text) => found.push(path.clone()),
        Value::Array(values) => {
            for (index, value) in values.iter().enumerate() {
                path.push(index.to_string());
                naming_the_alpha(value, path, found);
                path.pop();
            }
        }
        Value::Object(object) => {
            for (key, value) in object {
                path.push(key.clone());
                if names(key) {
                    found.push(path.clone());
                }
                naming_the_alpha(value, path, found);
                path.pop();
            }
        }
        _ => {}
    }
}

#[test]
fn no_value_names_the_alpha() {
    // No word the player reads names the alpha, and no key does, so no page asks for one.
    let table = table();
    let mut found = Vec::new();
    naming_the_alpha(&table.value, &mut Vec::new(), &mut found);
    let named: Vec<String> = found
        .iter()
        .map(|path| {
            let line = table.lines.get(path).copied().unwrap_or(1);
            format!("{TABLE_PATH}:{line}: {} names the alpha", path.join("."))
        })
        .collect();
    assert!(named.is_empty(), "{}", named.join("\n"));
    // The walk finds the word in a key, a text and a plural form, in any letter case.
    let mut found = Vec::new();
    let named =
        json!({"strings": {"a.Alpha": "x", "b": "an ALPHA build", "c": {"other": "alpha"}}});
    naming_the_alpha(&named, &mut Vec::new(), &mut found);
    assert_eq!(
        found,
        [
            vec!["strings", "a.Alpha"],
            vec!["strings", "b"],
            vec!["strings", "c", "other"],
        ]
    );
}

#[test]
fn no_value_holds_markup() {
    for (key, text, line) in table().texts() {
        assert!(
            !text.contains(['<', '>', '&']),
            "{TABLE_PATH}:{line}: {key} contains markup"
        );
    }
}

#[test]
fn plurals_have_other_and_take_n() {
    let table = table();
    for (key, value) in table.strings() {
        if let Some(forms) = value.as_object() {
            plural(forms)
                .unwrap_or_else(|error| panic!("{TABLE_PATH}:{}: {key}: {error}", table.line(key)));
        }
    }
}

#[test]
fn placeholders_are_well_formed() {
    for (key, text, line) in table().texts() {
        placeholders(text).unwrap_or_else(|error| panic!("{TABLE_PATH}:{line}: {key}: {error}"));
    }
}

#[test]
fn every_code_has_its_words() {
    let table = table();
    let vocabulary = vocabulary();
    let notice_only: BTreeSet<_> = names(&vocabulary["noticeOnlyCodes"]).collect();
    for code in names(&vocabulary["codes"]) {
        if !notice_only.contains(code) {
            table.pair(&format!("error.{code}"));
        }
    }
    for (code, rules) in vocabulary["rulesWorded"].as_object().expect(
        "src/launcher/crates/gdl-session/tests/data/vocabulary.json:1: rulesWorded must be an object",
    ) {
        for rule in names(rules) {
            table.pair(&format!("error.{code}.{rule}"));
        }
    }
    for (key, text, line) in table.texts() {
        for code in &notice_only {
            assert!(
                !key.starts_with(&format!("error.{code}.")),
                "{TABLE_PATH}:{line}: {code} is worded only as a notice"
            );
        }
        if key.starts_with("error.") && key.ends_with(".title") {
            assert!(
                text.ends_with('.'),
                "{TABLE_PATH}:{line}: {key} must end its sentence"
            );
        }
    }
}

#[test]
fn placeholders_are_arguments_the_code_carries() {
    let table = table();
    let vocabulary = vocabulary();
    for (key, text, line) in table.texts() {
        if key.starts_with("error.") || key.starts_with("notice.") {
            let allowed = arguments_for(key, &vocabulary)
                .unwrap_or_else(|error| panic!("{TABLE_PATH}:{line}: {error}"));
            arguments_fit(text, allowed)
                .unwrap_or_else(|error| panic!("{TABLE_PATH}:{line}: {key}: {error}"));
        }
    }
}

#[test]
fn every_phase_of_every_kind_resolves() {
    let table = table();
    for (kind, phases) in vocabulary()["phases"].as_object().expect(
        "src/launcher/crates/gdl-session/tests/data/vocabulary.json:1: phases must be an object",
    ) {
        for phase in names(phases) {
            let key = format!("phase.{kind}.{phase}");
            let shared = format!("phase.{phase}");
            assert!(
                table.strings().contains_key(&key) || table.strings().contains_key(&shared),
                "{TABLE_PATH}:1: missing phase wording {key} or {shared}"
            );
        }
    }
}

#[test]
fn every_notice_rule_hold_action_and_change_has_its_words() {
    let table = table();
    let vocabulary = vocabulary();
    for (field, prefix) in [("noticeRules", "notice"), ("holds", "hold")] {
        for name in names(&vocabulary[field]) {
            table.pair(&format!("{prefix}.{name}"));
        }
    }
    for action in names(&vocabulary["actions"]) {
        table.require(&format!("action.{action}"));
    }
    for change in ["none", "rolledBack", "kept", "committed"] {
        table.require(&format!("changes.{change}"));
    }
    table.require("changes.kept.recover.failed");
    for (part, outcomes) in RECOVERY_WORDS {
        for outcome in *outcomes {
            table.require(&format!("recovery.{part}.{outcome}"));
        }
    }
    table.require("recovery.kept");
    table.require("recovery.left");
}

#[test]
fn every_card_state_reason_action_place_and_value_has_its_words() {
    let table = table();
    let vocabulary = vocabulary();
    for state in names(&vocabulary["cardStates"]) {
        table.require(&format!("card.state.{state}.stamp"));
        // On, off and not added are said by their stamp alone; a line under them would only repeat it.
        let line = format!("card.state.{state}.line");
        if ["on", "off", "absent"].contains(&state) {
            assert!(
                !table.strings().contains_key(&line),
                "{TABLE_PATH}:1: {line} explains a state its stamp already says"
            );
        } else {
            table.require(&line);
        }
    }
    for (field, prefix) in [
        ("reasons", "card.reason"),
        ("cardActions", "card.action"),
        ("places", "value.place"),
        ("containers", "value.container"),
        ("knownFolders", "value.knownFolder"),
    ] {
        for name in names(&vocabulary[field]) {
            table.require(&format!("{prefix}.{name}"));
        }
    }
    for (kind, values) in FIXED_VALUES {
        for value in *values {
            table.require(&format!("value.{kind}.{value}"));
        }
    }
}

#[test]
fn the_held_keys_are_in_the_table() {
    let table = table();
    let held = table.value["meta"]["held"]
        .as_array()
        .unwrap_or_else(|| panic!("{TABLE_PATH}:1: meta.held must be a list"));
    let mut seen = BTreeSet::new();
    for key in held {
        let key = key
            .as_str()
            .unwrap_or_else(|| panic!("{TABLE_PATH}:1: a held key must be text"));
        assert!(seen.insert(key), "{TABLE_PATH}:1: duplicate held key {key}");
        table.require(key);
    }
}

#[test]
fn an_ellipsis_ends_only_a_dialog_label() {
    let table = table();
    for key in ELLIPSIS_KEYS {
        table.require(key);
    }
    for (key, text, line) in table.texts() {
        if text.contains("...") {
            assert!(
                text.ends_with("...") && ELLIPSIS_KEYS.contains(&key),
                "{TABLE_PATH}:{line}: {key} uses an ellipsis outside a dialog label's end"
            );
        }
    }
}

#[test]
fn the_key_reader_keeps_source_order_and_refuses_duplicates() {
    for (source, line, reason) in [
        (
            "{\"strings\": {\n    \"b.key\": \"B\",\n    \"a.key\": \"A\"\n}}\n",
            3,
            "byte order",
        ),
        (
            "{\"strings\": {\n    \"a.key\": \"A\",\n    \"a.key\": \"B\"\n}}\n",
            3,
            "duplicate",
        ),
        (
            "{\"strings\": {\n    \"a.key\": \"A\",\n    \"a.\\u006bey\": \"B\"\n}}\n",
            3,
            "duplicate",
        ),
        (
            "{\"meta\": {}, \"meta\": {}, \"strings\": {}}\n",
            1,
            "duplicate",
        ),
        (
            "{\"strings\": {\n    \"a.key\": {\"other\": \"{n}\", \"other\": \"{n}\"}\n}}\n",
            2,
            "duplicate",
        ),
    ] {
        let (actual_line, error) = read_table(source).expect_err("invalid source was accepted");
        assert_eq!(actual_line, line, "{error}");
        assert!(error.contains(reason), "{error}");
    }
    let table = read_table("{\"strings\": {\n    \"a.key\": \"{quoted} \\\"value\\\"\",\n    \"b.key\": {\"one\": \"{n}\", \"other\": \"{n}\"}\n}}\n").unwrap();
    assert_eq!(table.line("b.key"), 3);
}

#[test]
fn malformed_placeholders_are_refused() {
    for text in [
        "{}",
        "{",
        "}",
        "{name",
        "name}",
        "{{name}}",
        "{two words}",
        "{n-one}",
        "{1}",
        "{na\u{ef}ve}",
    ] {
        assert!(placeholders(text).is_err(), "accepted {text:?}");
    }
    assert_eq!(
        placeholders("{name} · {n} {name}").unwrap(),
        BTreeSet::from(["n", "name"])
    );
}

#[test]
fn malformed_plural_forms_are_refused() {
    for value in [
        json!({"one": "{n} file"}),
        json!({"other": "files"}),
        json!({"one": "file", "other": "{n} files"}),
        json!({"other": "{n} files", "else": "{n} files"}),
        json!({"other": ["{n}"]}),
        json!({"other": "{n"}),
    ] {
        assert!(
            plural(value.as_object().unwrap()).is_err(),
            "accepted {value}"
        );
    }
    assert!(
        plural(
            json!({"one": "{n} file", "other": "{n} files"})
                .as_object()
                .unwrap()
        )
        .is_ok()
    );
}

#[test]
fn rule_arguments_cannot_leak_into_shared_words() {
    let vocabulary = vocabulary();
    let common = arguments_for("error.folder.collision.body", &vocabulary).unwrap();
    let rule = arguments_for("error.folder.collision.present.body", &vocabulary).unwrap();
    assert!(arguments_fit("{path}", common).is_err());
    assert!(arguments_fit("{path}", rule).is_ok());
    assert!(arguments_fit("{names}", rule).is_err());
    assert!(arguments_for("error.folder.collision.unknown.body", &vocabulary).is_err());
    let webview = arguments_for("error.webview.tooOld.body", &vocabulary).unwrap();
    assert!(arguments_fit("{found}", webview).is_err());
    let notice = arguments_for("notice.probeFailed.body", &vocabulary).unwrap();
    assert!(arguments_fit("{status}", notice).is_ok());
    let error = arguments_for("error.game.probeFailed.body", &vocabulary).unwrap();
    assert!(arguments_fit("{status}", error).is_err());
}
