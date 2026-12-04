//! Joins the embedded words and pages to the machine names their readers use.

use std::collections::BTreeSet;
use std::fs;

use serde_json::Value;

use super::{
    Javascript, JsKind, JsToken, files, ipc_shapes, javascripts, kinds, listed_files, page_states,
    read_js, ui, vocabulary,
};

const TABLE: &str = "src/launcher/ui/strings/en.json";
const STATES: &str = "src/launcher/crates/gdl-session/tests/data/page-states.json";
const SHAPES: &str = "src/launcher/crates/gdl-session/tests/data/ipc-shapes.json";
const SHAPES_SOURCE: &str = include_str!("../../../crates/gdl-session/tests/data/ipc-shapes.json");
const STATES_SOURCE: &str = include_str!("../../../crates/gdl-session/tests/data/page-states.json");

fn names(value: &Value) -> impl Iterator<Item = &str> {
    value
        .as_array()
        .expect("a vocabulary roster must be an array")
        .iter()
        .map(|name| name.as_str().expect("a vocabulary name must be text"))
}

fn line_of(source: &str, text: &str) -> usize {
    let quoted = serde_json::to_string(text).unwrap();
    source
        .lines()
        .position(|line| line.contains(&quoted))
        .map_or(1, |line| line + 1)
}

/// Locate a value, not the first equal string elsewhere in the golden.
/// Serde consumes each sibling whole, so punctuation inside strings is inert.
fn pointer_line(source: &str, pointer: &str) -> usize {
    fn space(source: &str, at: usize) -> usize {
        source.len() - source[at..].trim_start().len()
    }
    fn end(source: &str, at: usize) -> usize {
        let mut values = serde_json::Deserializer::from_str(&source[at..]).into_iter::<Value>();
        values.next().unwrap().unwrap();
        at + values.byte_offset()
    }
    let mut at = space(source, 0);
    for part in pointer.split('/').skip(1) {
        let part = part.replace("~1", "/").replace("~0", "~");
        let object = source.as_bytes()[at] == b'{';
        if !object && source.as_bytes()[at] != b'[' {
            return 1;
        }
        at = space(source, at + 1);
        let mut index = 0;
        loop {
            if matches!(source.as_bytes()[at], b'}' | b']') {
                return 1;
            }
            let name = if object {
                let key_end = end(source, at);
                let name = serde_json::from_str::<String>(&source[at..key_end]).unwrap();
                at = space(source, space(source, key_end) + 1);
                name
            } else {
                index.to_string()
            };
            if name == part {
                break;
            }
            at = space(source, end(source, at));
            if source.as_bytes()[at] == b',' {
                at = space(source, at + 1);
            }
            index += 1;
        }
    }
    source[..at].bytes().filter(|&byte| byte == b'\n').count() + 1
}

fn table() -> (String, Value) {
    let source = fs::read_to_string(ui().join("strings/en.json"))
        .expect("src/launcher/ui/strings/en.json:1: cannot read words");
    let value = serde_json::from_str(&source)
        .expect("src/launcher/ui/strings/en.json:1: invalid word table");
    (source, value)
}

fn table_keys(table: &Value) -> BTreeSet<String> {
    table["strings"]
        .as_object()
        .expect("strings must be an object")
        .keys()
        .cloned()
        .collect()
}

fn wording(text: &str) -> bool {
    text.split_once('.').is_some_and(|(prefix, _)| {
        matches!(
            prefix,
            "window"
                | "common"
                | "page"
                | "dialog"
                | "error"
                | "phase"
                | "notice"
                | "action"
                | "hold"
                | "changes"
                | "recovery"
                | "card"
                | "value"
                | "unit"
                | "time"
                | "native"
        )
    })
}

fn literals(scripts: &[Javascript]) -> BTreeSet<String> {
    scripts
        .iter()
        .flat_map(|script| &script.tokens)
        .filter(|token| token.kind == JsKind::String)
        .map(|token| token.text.clone())
        .collect()
}

fn pair(keys: &mut BTreeSet<String>, prefix: &str) {
    keys.extend([format!("{prefix}.title"), format!("{prefix}.body")]);
}

/// Enumerating members and suffixes prevents an obsolete word hiding under a live prefix.
fn driven_keys(vocabulary: &Value) -> BTreeSet<String> {
    let mut keys = BTreeSet::new();
    for code in names(&vocabulary["codes"]) {
        if !names(&vocabulary["noticeOnlyCodes"]).any(|notice| notice == code) {
            pair(&mut keys, &format!("error.{code}"));
        }
        for change in ["none", "rolledBack", "kept", "committed"] {
            keys.insert(format!("changes.{change}.{code}"));
        }
    }
    for (code, rules) in vocabulary["rulesWorded"].as_object().unwrap() {
        for rule in names(rules) {
            pair(&mut keys, &format!("error.{code}.{rule}"));
        }
    }
    for (kind, phases) in vocabulary["phases"].as_object().unwrap() {
        for phase in names(phases) {
            keys.insert(format!("phase.{kind}.{phase}"));
            keys.insert(format!("phase.{phase}"));
        }
    }
    for (field, prefix) in [("noticeRules", "notice"), ("holds", "hold")] {
        for name in names(&vocabulary[field]) {
            pair(&mut keys, &format!("{prefix}.{name}"));
        }
    }
    for (field, prefix) in [
        ("actions", "action"),
        ("cardActions", "card.action"),
        ("reasons", "card.reason"),
        ("places", "value.place"),
        ("containers", "value.container"),
        ("knownFolders", "value.knownFolder"),
    ] {
        for name in names(&vocabulary[field]) {
            keys.insert(format!("{prefix}.{name}"));
        }
    }
    for state in names(&vocabulary["cardStates"]) {
        keys.extend([
            format!("card.state.{state}.stamp"),
            format!("card.state.{state}.line"),
        ]);
    }
    for change in ["none", "rolledBack", "kept", "committed"] {
        keys.insert(format!("changes.{change}"));
    }
    keys
}

/// Fixed value domains and page selections supplement the shared vocabulary.
/// These are candidates, not exemptions: a live template must name each one.
fn template_keys(
    vocabulary: &Value,
    shapes: &Value,
    states: &Value,
    scripts: &[Javascript],
) -> (BTreeSet<String>, BTreeSet<String>) {
    let mut required = BTreeSet::new();
    for (domain, values) in [
        ("console", &["gamecube", "n64", "dreamcast"][..]),
        ("expansion", &["n64", "dreamcast"][..]),
        ("platform", &["windows-x64", "linux-x64"][..]),
        ("region", &["japan", "northAmerica", "europe"][..]),
        ("tree", &["extracted", "extracted.off"][..]),
        (
            "verified",
            &["cartridge", "fingerprints", "identity", "manifests"][..],
        ),
    ] {
        for value in values {
            required.insert(format!("value.{domain}.{value}"));
        }
    }
    for state in states.as_array().unwrap() {
        required.insert(format!(
            "page.{}.name",
            state["page"].as_str().unwrap().to_ascii_lowercase()
        ));
    }
    for kind in vocabulary["phases"].as_object().unwrap().keys() {
        required.insert(format!("page.w3.title.{kind}"));
    }
    for (_, kind) in kinds(&shapes["UpdateOffer"], "") {
        if !matches!(kind.as_str(), "none" | "olderLauncher") {
            required.insert(format!("page.w5.update.{kind}"));
        }
    }
    for expansion in names(&shapes["ExpansionId"]) {
        required.insert(format!("page.w7.empty.{expansion}"));
    }
    for change in ["add", "repair", "refresh", "replace"] {
        required.extend([
            format!("page.w7.title.{change}"),
            format!("page.w7.go.{change}"),
        ]);
    }
    // The result selector uses local words rather than wire discriminators.
    let result_words = scripts
        .iter()
        .filter(|script| script.path.ends_with("pages/w6.js"))
        .flat_map(|script| &script.tokens)
        .filter(|token| token.kind == JsKind::String)
        .map(|token| token.text.as_str())
        .collect::<BTreeSet<_>>();
    for result in [
        "added",
        "repaired",
        "replaced",
        "kept",
        "removed",
        "checkedWhole",
        "checkedDamaged",
        "switchedOn",
        "switchedOff",
        "adopted",
        "forgotten",
    ] {
        if result_words.contains(result) {
            required.insert(format!("page.w6.result.{result}"));
        }
    }
    for dialog in ["remove", "keep", "forget", "replace", "removeThenAdd"] {
        for suffix in ["title", "body", "confirm", "back"] {
            if dialog != "remove" || suffix != "back" {
                required.insert(format!("dialog.{dialog}.{suffix}"));
            }
        }
    }
    for (shape, part) in [
        ("InstallRecoveryView", "install"),
        ("UpdateRecoveryView", "update"),
        ("ExpansionRecoveryView", "expansion"),
    ] {
        for (_, kind) in kinds(&shapes[shape], "") {
            if kind != "nothing" {
                required.insert(format!("recovery.{part}.{kind}"));
            }
        }
    }
    required.insert("recovery.update.rolledBackLauncher".into());
    let mut candidates = required.clone();
    candidates.extend(driven_keys(vocabulary));
    // Stop and phase readers deliberately try a specific key before a shared fallback.
    for kind in vocabulary["phases"].as_object().unwrap().keys() {
        candidates.insert(format!("dialog.stop.{kind}.body"));
    }
    (candidates, required)
}

/// Reads the literal fragments while respecting nested expressions and templates.
fn template_parts(tokens: &[JsToken], start: usize) -> Vec<&str> {
    let mut parts = vec![tokens[start].text.as_str()];
    let mut at = start + 1;
    while tokens.get(at).is_some_and(|token| token.is("{")) {
        let mut depth = 1;
        at += 1;
        while depth > 0 {
            if tokens[at].is("{") {
                depth += 1;
            }
            if tokens[at].is("}") {
                depth -= 1;
            }
            at += 1;
        }
        let token = &tokens[at];
        assert_eq!(token.kind, JsKind::Template);
        parts.push(&token.text);
        at += 1;
    }
    parts
}

fn matches_template(key: &str, parts: &[&str]) -> bool {
    let Some(rest) = key.strip_prefix(parts[0]) else {
        return false;
    };
    if parts.len() == 1 {
        return rest.is_empty();
    }
    // A hole consumes at least one character; code and tree names may contain dots.
    rest.char_indices()
        .skip(1)
        .map(|(at, _)| at)
        .chain(std::iter::once(rest.len()))
        .any(|at| at > 0 && matches_template(&rest[at..], &parts[1..]))
}

fn word_errors(
    table: &Value,
    scripts: &[Javascript],
    vocabulary: &Value,
    shapes: &Value,
    states: &Value,
) -> (Vec<String>, Vec<String>) {
    let keys = table_keys(table);
    let mut used = driven_keys(vocabulary);
    used.extend(literals(scripts));
    used.extend(crate::strings::RUST_KEYS.map(str::to_owned));
    used.extend(names(&table["meta"]["held"]).map(str::to_owned));
    let (candidates, required) = template_keys(vocabulary, shapes, states, scripts);
    let mut missing = Vec::new();
    for script in scripts {
        for (index, token) in script.tokens.iter().enumerate() {
            if !wording(&token.text) {
                continue;
            }
            let location = format!("{}:{}", script.path.display(), token.line);
            match token.kind {
                JsKind::String if !keys.contains(&token.text) => {
                    missing.push(format!("{location}: missing wording {}", token.text))
                }
                JsKind::Template => {
                    let parts = template_parts(&script.tokens, index);
                    let matched = candidates
                        .iter()
                        .filter(|key| matches_template(key, &parts))
                        .collect::<Vec<_>>();
                    if matched.is_empty() {
                        missing.push(format!(
                            "{location}: unknown wording family {}",
                            parts.join("${…}")
                        ));
                    }
                    for key in matched {
                        used.insert(key.clone());
                        if required.contains(key) && !keys.contains(key) {
                            missing.push(format!("{location}: missing template wording {key}"));
                        }
                    }
                }
                _ => (),
            }
        }
    }
    (keys.difference(&used).cloned().collect(), missing)
}

fn page_errors(
    states: &Value,
    listed: &BTreeSet<String>,
    present: &BTreeSet<String>,
) -> Vec<String> {
    let mut errors = Vec::new();
    for (index, state) in states.as_array().unwrap().iter().enumerate() {
        let page = state["page"].as_str().unwrap();
        let module = format!("js/pages/{}.js", page.to_ascii_lowercase());
        if !listed.contains(&module) || !present.contains(&module) {
            errors.push(format!(
                "{STATES}:{}: state {} needs the listed file {module}",
                pointer_line(STATES_SOURCE, &format!("/{index}/page")),
                state["id"]
            ));
        }
    }
    errors
}

fn has_loop_prefix(script: &Javascript, source: &str) -> bool {
    let mut expected = read_js(source).unwrap();
    // The rest of the loop renders kept files and diagnostic details.
    assert!(expected.pop().unwrap().is("}"));
    script.tokens.windows(expected.len()).any(|tokens| {
        tokens
            .iter()
            .zip(&expected)
            .all(|(actual, expected)| actual.kind == expected.kind && actual.text == expected.text)
    })
}

fn recovery_part(path: &str) -> Option<&str> {
    let fields = path.split('/').collect::<Vec<_>>();
    match fields.get(1).copied() {
        Some("InstallRecoveryView") => return Some("install"),
        Some("UpdateRecoveryView") => return Some("update"),
        Some("ExpansionRecoveryView") => return Some("expansion"),
        _ => (),
    }
    if fields.len() >= 3
        && (fields.get(1) == Some(&"RecoveredView") || fields.contains(&"recovered"))
    {
        return match fields[fields.len() - 2] {
            "install" => Some("install"),
            "update" => Some("update"),
            "n64" | "dreamcast" => Some("expansion"),
            _ => None,
        };
    }
    None
}

fn kind_errors(shapes: &Value, scripts: &[Javascript], words: &BTreeSet<String>) -> Vec<String> {
    let readers = scripts
        .iter()
        .filter(|script| {
            script.path.ends_with("js/store.js")
                || script
                    .path
                    .parent()
                    .is_some_and(|path| path.ends_with("js/pages"))
        })
        .collect::<Vec<_>>();
    let literals = readers
        .iter()
        .flat_map(|script| &script.tokens)
        .filter(|token| token.kind == JsKind::String)
        .map(|token| token.text.as_str())
        .collect::<BTreeSet<_>>();
    // Recovery deliberately renders the wire kind through the word table. Keep
    // the complete dispatch, including the silent outcome and launcher variant.
    let recovery = readers.iter().any(|script| script.path.ends_with("pages/w13.js") && has_loop_prefix(script, r#"
        for (const part of ["install", "update", "n64", "dreamcast"]) {
            const value = recovered[part];
            if (value.kind === "nothing") continue;
            const expansion = part === "n64" || part === "dreamcast";
            const kind = part === "update" && value.kind === "rolledBack" && value.launcherRestored
                ? "rolledBackLauncher" : value.kind;
            root.append(line(`recovery.${expansion ? "expansion" : part}.${kind}`,
                { version: A.version(value.version ?? ""), expansion: A.value("expansion", part) }));
        }
    "#));
    let mut errors = Vec::new();
    for (path, kind) in kinds(shapes, "") {
        // These are command inputs, already checked at every call site by js.rs.
        if path.starts_with("/arguments/") {
            continue;
        }
        let handled = if let Some(part) = recovery_part(&path) {
            recovery
                && (kind == "nothing" || words.contains(&format!("recovery.{part}.{kind}")))
                && words.contains("recovery.update.rolledBackLauncher")
        } else {
            literals.contains(kind.as_str())
        };
        if !handled {
            errors.push(format!(
                "{SHAPES}:{}: {path} kind {kind} has no page handler",
                pointer_line(SHAPES_SOURCE, &path)
            ));
        }
    }
    errors
}

#[test]
fn no_key_is_unused() {
    let (source, table) = table();
    let (unused, _) = word_errors(
        &table,
        &javascripts(),
        &vocabulary(),
        &ipc_shapes(),
        &page_states(),
    );
    let errors = unused
        .iter()
        .map(|key| format!("{TABLE}:{}: unused wording {key}", line_of(&source, key)))
        .collect::<Vec<_>>();
    assert!(errors.is_empty(), "{}", errors.join("\n"));
}

#[test]
fn every_key_the_page_names_exists() {
    let (_, table) = table();
    let (_, errors) = word_errors(
        &table,
        &javascripts(),
        &vocabulary(),
        &ipc_shapes(),
        &page_states(),
    );
    assert!(errors.is_empty(), "{}", errors.join("\n"));
}

#[test]
fn every_page_state_has_its_page() {
    let present = files(&ui())
        .iter()
        .map(|path| {
            path.strip_prefix(ui())
                .unwrap()
                .to_string_lossy()
                .replace('\\', "/")
        })
        .collect();
    let errors = page_errors(&page_states(), &listed_files(), &present);
    assert!(errors.is_empty(), "{}", errors.join("\n"));
}

#[test]
fn every_event_and_result_kind_is_handled() {
    let errors = kind_errors(&ipc_shapes(), &javascripts(), &table_keys(&table().1));
    assert!(errors.is_empty(), "{}", errors.join("\n"));
}

#[test]
fn unused_members_and_suffixes_cannot_hide_in_live_families() {
    let (_, mut table) = table();
    let added = [
        "page.w6.result.invented",
        "action.invented",
        "error.io.failed.extra",
        "phase.install.invented",
        "card.state.absent.extra",
        "value.tree.invented",
        "recovery.install.invented",
    ];
    for key in added {
        table["strings"][key] = Value::String("Unused".into());
    }
    let (unused, _) = word_errors(
        &table,
        &javascripts(),
        &vocabulary(),
        &ipc_shapes(),
        &page_states(),
    );
    assert_eq!(
        unused.into_iter().collect::<BTreeSet<_>>(),
        added.map(str::to_owned).into()
    );
}

#[test]
fn missing_literal_and_template_words_are_reported_at_the_reader() {
    let (_, mut table) = table();
    for key in [
        "common.details",
        "page.w7.go.add",
        "recovery.expansion.refused",
    ] {
        table["strings"].as_object_mut().unwrap().remove(key);
    }
    let (_, errors) = word_errors(
        &table,
        &javascripts(),
        &vocabulary(),
        &ipc_shapes(),
        &page_states(),
    );
    for key in [
        "common.details",
        "page.w7.go.add",
        "recovery.expansion.refused",
    ] {
        assert!(
            errors
                .iter()
                .any(|error| error.contains(".js:") && error.ends_with(key)),
            "{key}: {errors:?}"
        );
    }
}

fn script(path: &str, source: &str) -> Javascript {
    Javascript {
        path: path.into(),
        tokens: read_js(source).unwrap(),
    }
}

#[test]
fn comments_and_regexes_are_not_word_or_kind_readers() {
    let scripts = [script(
        "js/pages/w1.js",
        "// 'page.fake.name' 'invented'\n/* `page.fake.name` */\nconst r = /page.fake.name|invented/; const s = `page.w1.name`; ",
    )];
    assert_eq!(literals(&scripts), BTreeSet::from(["page.w1.name".into()]));
    let errors = kind_errors(
        &serde_json::json!({"NewResult": {"kind": "invented"}}),
        &scripts,
        &BTreeSet::new(),
    );
    assert_eq!(errors.len(), 1);
    assert!(errors[0].contains("/NewResult/kind"));
}

#[test]
fn template_holes_keep_nested_code_and_exact_suffixes_separate() {
    let tokens = read_js(r#"`page.${choose({id: `nested.${value}`})}.name`"#).unwrap();
    let parts = template_parts(&tokens, 0);
    assert_eq!(parts, ["page.", ".name"]);
    assert!(matches_template("page.w1.name", &parts));
    assert!(!matches_template("page..name", &parts));
    assert!(!matches_template("page.w1.name.extra", &parts));
}

#[test]
fn unknown_template_families_are_reported_at_the_reader() {
    let scripts = [script(
        "js/pages/w7.js",
        "\nconst key = `page.w7.typo.${change}`;",
    )];
    let (_, errors) = word_errors(
        &table().1,
        &scripts,
        &vocabulary(),
        &ipc_shapes(),
        &page_states(),
    );
    assert_eq!(errors.len(), 1);
    assert!(errors[0].starts_with("js/pages/w7.js:2: unknown wording family page.w7.typo."));
}

#[test]
fn golden_locations_follow_the_path_through_repeated_values() {
    let source = "{\n  \"same\": {\"kind\": \"same\"},\n  \"array\": [\n    {\"text\": \"escaped \\\" ] }\", \"kind\": \"same\"},\n    {\"kind\": \"same\"}\n  ],\n  \"a/b~c\": {\"kind\": \"same\"}\n}";
    assert_eq!(pointer_line(source, "/same/kind"), 2);
    assert_eq!(pointer_line(source, "/array/0/kind"), 4);
    assert_eq!(pointer_line(source, "/array/1/kind"), 5);
    assert_eq!(pointer_line(source, "/a~1b~0c/kind"), 7);
    assert_eq!(pointer_line(source, "/missing/kind"), 1);
}

#[test]
fn missing_and_unlisted_pages_are_both_refused() {
    let states = serde_json::json!([{"id": "w1-preview", "page": "W1"}]);
    let page = BTreeSet::from(["js/pages/w1.js".into()]);
    assert!(page_errors(&states, &page, &page).is_empty());
    for errors in [
        page_errors(&states, &page, &BTreeSet::new()),
        page_errors(&states, &BTreeSet::new(), &page),
    ] {
        assert_eq!(errors.len(), 1);
        assert!(errors[0].contains("w1-preview") && errors[0].contains("js/pages/w1.js"));
    }
}

#[test]
fn new_nested_kinds_need_a_real_reader() {
    let shapes = serde_json::json!({"JobEvent": [{"kind": "finished", "result": {"kind": "newResult"}}], "arguments": [{"args": {"kind": "inputOnly"}}]});
    let scripts = [script(
        "js/store.js",
        "switch (event.kind) { case 'finished': break; }",
    )];
    let errors = kind_errors(&shapes, &scripts, &BTreeSet::new());
    assert_eq!(errors.len(), 1);
    assert!(errors[0].contains("/JobEvent/0/result/kind") && errors[0].contains("newResult"));
    assert!(
        kind_errors(
            &shapes,
            &[script(
                "js/pages/w3.js",
                "const kinds = ['finished', `newResult`];"
            )],
            &BTreeSet::new()
        )
        .is_empty()
    );
}

#[test]
fn the_kind_reader_keeps_array_indices_and_escaped_property_names() {
    let shapes = serde_json::json!({"a/b~c": [{"kind": "outer", "result": {"kind": "inner"}}]});
    assert_eq!(
        kinds(&shapes, ""),
        vec![
            ("/a~1b~0c/0/kind".into(), "outer".into()),
            ("/a~1b~0c/0/result/kind".into(), "inner".into()),
        ]
    );
}

#[test]
fn recovery_needs_its_dispatch_and_its_words() {
    let shapes = ipc_shapes();
    let scripts = javascripts();
    let mut words = table_keys(&table().1);
    words.remove("recovery.expansion.refused");
    assert!(
        kind_errors(&shapes, &scripts, &words)
            .iter()
            .any(|error| error.contains("refused"))
    );
    let without_recovery = scripts
        .into_iter()
        .filter(|script| !script.path.ends_with("pages/w13.js"))
        .collect::<Vec<_>>();
    assert!(
        kind_errors(&shapes, &without_recovery, &table_keys(&table().1))
            .iter()
            .any(|error| error.contains("cleanedUp"))
    );
}

#[test]
fn changing_recovery_dispatch_is_not_hidden_by_its_literals() {
    let mut scripts = javascripts();
    let before = literals(&scripts);
    let recovery = scripts
        .iter_mut()
        .find(|script| script.path.ends_with("pages/w13.js"))
        .unwrap();
    let field = recovery
        .tokens
        .iter_mut()
        .find(|token| token.is("launcherRestored"))
        .unwrap();
    field.text = "wrongField".into();
    assert_eq!(literals(&scripts), before);
    let errors = kind_errors(&ipc_shapes(), &scripts, &table_keys(&table().1));
    assert!(errors.iter().any(|error| error.contains("cleanedUp")));
}
