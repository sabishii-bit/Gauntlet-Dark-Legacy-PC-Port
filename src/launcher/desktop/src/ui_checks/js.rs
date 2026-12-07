//! Keeps the page's executable sources inside the local command and DOM surface.

use super::{
    Javascript, JsKind, JsToken, Stylesheet, ipc_shapes, javascripts, listed_files, read_js,
    stylesheet, ui,
};
use std::collections::{BTreeMap, BTreeSet};
use std::path::Path;

/// XML namespace names identify elements; they are not fetched resources.
const SVG_NAMESPACE: &str = "http://www.w3.org/2000/svg";
/// The custom properties script may set: the marble's offset, the text size, a progress share and
/// the window menu's place.
const SCRIPT_PROPERTIES: [&str; 6] = ["--mx", "--my", "--z", "--done", "--menu-x", "--menu-y"];
/// Names by which the page could reach the window itself rather than its own commands: its globals,
/// and the names a top-level page's window answers to as well, its document's view among them.
const WINDOW_GLOBALS: [&str; 7] = [
    "window",
    "globalThis",
    "self",
    "top",
    "parent",
    "frames",
    "defaultView",
];
/// Window regions the page never declares: Tauri's drag region and the engines' app regions, which
/// would move or maximise the window without the page's own commands.
const WINDOW_REGIONS: [&str; 2] = ["tauri-drag-region", "app-region"];

fn is(tokens: &[JsToken], index: usize, text: &str) -> bool {
    tokens.get(index).is_some_and(|token| token.is(text))
}

fn property(tokens: &[JsToken], index: usize) -> bool {
    index > 0
        && (is(tokens, index - 1, ".")
            || (is(tokens, index - 1, "[")
                && tokens[index].kind == JsKind::String
                && is(tokens, index + 1, "]")))
}

fn after_name(tokens: &[JsToken], index: usize) -> usize {
    index
        + if tokens[index].kind == JsKind::String {
            2
        } else {
            1
        }
}

fn call_open(tokens: &[JsToken], index: usize) -> Option<usize> {
    let after = after_name(tokens, index);
    if is(tokens, after, "(") {
        Some(after)
    } else if is(tokens, after, "?") && is(tokens, after + 1, ".") && is(tokens, after + 2, "(") {
        Some(after + 2)
    } else {
        None
    }
}

fn name(tokens: &[JsToken], index: usize) -> Option<&str> {
    let token = &tokens[index];
    if token.kind == JsKind::Word || (token.kind == JsKind::String && property(tokens, index)) {
        Some(&token.text)
    } else {
        None
    }
}

fn assigned(tokens: &[JsToken], index: usize) -> bool {
    let after = after_name(tokens, index);
    if is(tokens, after, "=") {
        return !is(tokens, after + 1, "=") && !is(tokens, after + 1, ">");
    }
    ["+", "-", "*", "/", "%", "&", "|", "?", "^"]
        .iter()
        .any(|operator| {
            is(tokens, after, operator)
                && (is(tokens, after + 1, "=")
                    || (is(tokens, after + 1, operator)
                        && (matches!(*operator, "+" | "-") || is(tokens, after + 2, "="))))
        })
}

/// A member's receiver may itself use either dot or quoted-bracket notation.
fn receiver(tokens: &[JsToken], index: usize) -> Option<usize> {
    if !property(tokens, index) || index < 2 {
        return None;
    }
    let before = if is(tokens, index - 1, ".") && index > 2 && is(tokens, index - 2, "?") {
        index - 3
    } else {
        index - 2
    };
    if is(tokens, before, "]") && before > 1 && tokens[before - 1].kind == JsKind::String {
        Some(before - 1)
    } else {
        Some(before)
    }
}

fn receiver_has(tokens: &[JsToken], mut index: usize, wanted: &str) -> bool {
    while let Some(before) = receiver(tokens, index) {
        if name(tokens, before) == Some(wanted) {
            return true;
        }
        index = before;
    }
    false
}

/// Splits a call at its own commas, preserving nested expressions and object literals.
fn arguments(tokens: &[JsToken], open: usize) -> Result<Vec<&[JsToken]>, &'static str> {
    let mut nested = Vec::new();
    let mut arguments = Vec::new();
    let mut start = open + 1;
    for index in open + 1..tokens.len() {
        let token = &tokens[index];
        if token.kind != JsKind::Punctuation {
            continue;
        }
        match token.text.as_str() {
            "(" => nested.push(")"),
            "[" => nested.push("]"),
            "{" => nested.push("}"),
            ")" if nested.is_empty() => {
                if start != index {
                    arguments.push(&tokens[start..index]);
                }
                return Ok(arguments);
            }
            ")" | "]" | "}" if nested.pop() != Some(token.text.as_str()) => {
                return Err("unmatched call delimiter");
            }
            "," if nested.is_empty() => {
                if start == index {
                    return Err("empty call argument");
                }
                arguments.push(&tokens[start..index]);
                start = index + 1;
            }
            _ => (),
        }
    }
    Err("unfinished call")
}

fn literal(tokens: &[JsToken]) -> Option<&str> {
    match tokens {
        [token] if token.kind == JsKind::String => Some(&token.text),
        _ => None,
    }
}

/// IPC argument keys must be visible at the call site, never spread or computed.
fn object_keys(tokens: &[JsToken]) -> Result<BTreeSet<String>, &'static str> {
    if !is(tokens, 0, "{") || !is(tokens, tokens.len().saturating_sub(1), "}") {
        return Err("command arguments must be an object literal");
    }
    let mut keys = BTreeSet::new();
    let mut nested = Vec::new();
    let mut starts = vec![1];
    for (index, token) in tokens.iter().enumerate().take(tokens.len() - 1).skip(1) {
        if token.kind != JsKind::Punctuation {
            continue;
        }
        match token.text.as_str() {
            "(" => nested.push(")"),
            "[" => nested.push("]"),
            "{" => nested.push("}"),
            ")" | "]" | "}" if nested.pop() != Some(token.text.as_str()) => {
                return Err("unmatched object delimiter");
            }
            "," if nested.is_empty() => starts.push(index + 1),
            _ => (),
        }
    }
    if !nested.is_empty() {
        return Err("unfinished object value");
    }
    for index in starts {
        if index == tokens.len() - 1 {
            continue;
        }
        let key = &tokens[index];
        if !matches!(key.kind, JsKind::Word | JsKind::String) {
            return Err("command argument keys must be literal, without spreads");
        }
        if !is(tokens, index + 1, ":")
            && !(key.kind == JsKind::Word
                && (is(tokens, index + 1, ",") || is(tokens, index + 1, "}")))
        {
            return Err("command arguments must be values or shorthand properties");
        }
        if !keys.insert(key.text.clone()) {
            return Err("duplicate command argument");
        }
    }
    Ok(keys)
}

fn forbidden(tokens: &[JsToken]) -> Result<(), (usize, &'static str)> {
    for token in tokens {
        if matches!(token.kind, JsKind::String | JsKind::Template)
            && WINDOW_REGIONS
                .iter()
                .any(|region| token.text.to_ascii_lowercase().contains(region))
        {
            return Err((token.line, "the page never declares a window region"));
        }
    }
    for (index, token) in tokens.iter().enumerate() {
        let Some(word) = name(tokens, index) else {
            continue;
        };
        if word == "tauriDragRegion" {
            return Err((token.line, "the page never declares a window region"));
        }
        // Closing goes through the window's close request, which waits for a running job.
        if word == "close"
            && WINDOW_GLOBALS
                .iter()
                .any(|global| receiver_has(tokens, index, global))
        {
            return Err((token.line, "the page never closes its own window"));
        }
        if matches!(
            word,
            "innerHTML" | "outerHTML" | "insertAdjacentHTML" | "cssText" | "eval" | "Function"
        ) {
            return Err((token.line, "executable markup or dynamic code is forbidden"));
        }
        if word == "write" && receiver_has(tokens, index, "document") {
            return Err((token.line, "document.write is forbidden"));
        }
        if assigned(tokens, index)
            && (word == "location"
                || (property(tokens, index) && matches!(word, "href" | "target" | "style"))
                || receiver_has(tokens, index, "location")
                || receiver_has(tokens, index, "style"))
        {
            return Err((
                token.line,
                "navigation and direct style writes are forbidden",
            ));
        }
        let Some(open) = call_open(tokens, index) else {
            continue;
        };
        if word == "open"
            || (matches!(word, "assign" | "replace") && receiver_has(tokens, index, "location"))
        {
            return Err((token.line, "opening a window or navigating is forbidden"));
        }
        if matches!(word, "alert" | "confirm" | "prompt")
            && (!property(tokens, index)
                || WINDOW_GLOBALS
                    .iter()
                    .any(|global| receiver_has(tokens, index, global)))
        {
            return Err((token.line, "native browser dialogs are forbidden"));
        }
        if word == "close" && !property(tokens, index) {
            return Err((token.line, "the page never closes its own window"));
        }
        if word == "setAttribute" {
            let args = arguments(tokens, open).map_err(|error| (token.line, error))?;
            if let Some(attribute) = args.first().and_then(|argument| literal(argument)) {
                let attribute = attribute.to_ascii_lowercase();
                if matches!(attribute.as_str(), "style" | "href" | "target")
                    || attribute.starts_with("on")
                {
                    return Err((
                        token.line,
                        "inline handlers, styles and navigation attributes are forbidden",
                    ));
                }
            }
        }
        if matches!(word, "setTimeout" | "setInterval") {
            let args = arguments(tokens, open).map_err(|error| (token.line, error))?;
            let callback = args
                .first()
                .ok_or((token.line, "a timer needs a callback"))?;
            if callback
                .first()
                .is_some_and(|token| matches!(token.kind, JsKind::String | JsKind::Template))
            {
                return Err((token.line, "string timers are forbidden"));
            }
        }
    }
    Ok(())
}

fn check_script(script: &Javascript, result: Result<(), (usize, &'static str)>) {
    if let Err((line, message)) = result {
        panic!("{}:{line}: {message}", script.path.display());
    }
}

/// Wrapper declarations and the wrapper's native implementation are not page call sites.
pub(super) fn sites<'a>(script: &'a Javascript, wanted: &str) -> Vec<(usize, Vec<&'a [JsToken]>)> {
    let tokens = &script.tokens;
    let mut sites = Vec::new();
    for index in 0..tokens.len() {
        if name(tokens, index) != Some(wanted) || (index > 0 && is(tokens, index - 1, "function")) {
            continue;
        }
        let Some(open) = call_open(tokens, index) else {
            continue;
        };
        if wanted == "listen" && receiver_has(tokens, index, "__TAURI__") {
            continue;
        }
        let args = arguments(tokens, open).unwrap_or_else(|error| {
            panic!("{}:{}: {error}", script.path.display(), tokens[index].line)
        });
        sites.push((tokens[index].line, args));
    }
    sites
}

#[test]
fn no_forbidden_construct() {
    for script in javascripts() {
        check_script(&script, forbidden(&script.tokens));
    }
}

#[test]
fn every_call_sends_the_golden_keys() {
    let golden = ipc_shapes();
    let mut expected = BTreeMap::new();
    for example in golden["arguments"]
        .as_array()
        .expect("IPC examples have arguments")
    {
        let command = example["command"].as_str().expect("example has a command");
        let keys: BTreeSet<String> = example["args"]
            .as_object()
            .expect("arguments are an object")
            .keys()
            .cloned()
            .collect();
        if let Some(previous) = expected.insert(command, keys.clone()) {
            assert_eq!(
                previous, keys,
                "ipc-shapes.json:1: inconsistent argument keys for {command}"
            );
        }
    }
    for script in javascripts() {
        for (line, args) in sites(&script, "call") {
            let command = args
                .first()
                .and_then(|argument| literal(argument))
                .unwrap_or_else(|| {
                    panic!(
                        "{}:{line}: command name must be a string literal",
                        script.path.display()
                    )
                });
            assert!(
                args.len() <= 2,
                "{}:{line}: a command takes one argument object",
                script.path.display()
            );
            let keys = args
                .get(1)
                .map_or_else(|| Ok(BTreeSet::new()), |argument| object_keys(argument))
                .unwrap_or_else(|error| panic!("{}:{line}: {error}", script.path.display()));
            assert_eq!(
                Some(&keys),
                expected.get(command),
                "{}:{line}: {command} keys differ from ipc-shapes.json",
                script.path.display()
            );
        }
    }
}

#[test]
fn only_ipc_touches_tauri() {
    let ipc = ui().join("js/ipc.js");
    for script in javascripts() {
        for token in &script.tokens {
            if token.text.starts_with("__TAURI") {
                assert_eq!(
                    script.path,
                    ipc,
                    "{}:{}: only ipc.js may use Tauri",
                    script.path.display(),
                    token.line
                );
            }
        }
    }
}

#[test]
fn every_command_called_is_registered() {
    for script in javascripts() {
        for (line, args) in sites(&script, "call") {
            let command = args.first().and_then(|argument| literal(argument));
            assert!(
                command.is_some_and(|name| crate::commands::COMMANDS.contains(&name)),
                "{}:{line}: command is not a registered literal: {command:?}",
                script.path.display()
            );
        }
    }
}

#[test]
fn every_event_heard_exists() {
    let events = [
        crate::events::INSTALL_CHANGED,
        crate::events::UPDATE_STATUS,
        crate::events::GAME_STATE,
        crate::events::CLOSING,
        "open-paths",
        "newer-launcher",
        "tauri://drag-enter",
        "tauri://drag-over",
        "tauri://drag-leave",
        "tauri://drag-drop",
    ];
    let forwarding = include_str!("../single_instance.rs");
    for event in ["open-paths", "newer-launcher"] {
        assert!(
            forwarding.contains(&format!("emit(\"{event}\",")),
            "single_instance.rs:1: forwarded event {event} has no emitter"
        );
    }
    for script in javascripts() {
        for (line, args) in sites(&script, "listen") {
            let event = args.first().and_then(|argument| literal(argument));
            assert!(
                event.is_some_and(|name| events.contains(&name)),
                "{}:{line}: event is not a known literal: {event:?}",
                script.path.display()
            );
        }
    }
}

fn module_path(from: &Path, source: &str) -> Option<String> {
    if !(source.starts_with("./") || source.starts_with("../"))
        || source.contains([':', '\\', '?', '#', '%'])
        || source.chars().any(char::is_whitespace)
        || !source.ends_with(".js")
    {
        return None;
    }
    let parent = from.strip_prefix(ui()).ok()?.parent()?;
    let mut parts: Vec<_> = parent.iter().map(|part| part.to_str().unwrap()).collect();
    for part in source.split('/') {
        match part {
            "" => return None,
            "." => (),
            ".." => {
                parts.pop()?;
            }
            _ => parts.push(part),
        }
    }
    Some(parts.join("/"))
}

#[test]
fn every_import_is_a_listed_module() {
    let listed = listed_files();
    for script in javascripts() {
        let tokens = &script.tokens;
        for (index, token) in tokens.iter().enumerate() {
            let source = if token.is("import") {
                assert!(
                    !is(tokens, index + 1, "("),
                    "{}:{}: dynamic imports are forbidden",
                    script.path.display(),
                    token.line
                );
                if tokens
                    .get(index + 1)
                    .is_some_and(|token| token.kind == JsKind::String)
                {
                    Some(&tokens[index + 1].text)
                } else {
                    None
                }
            } else if token.is("from")
                && tokens
                    .get(index + 1)
                    .is_some_and(|token| token.kind == JsKind::String)
            {
                Some(&tokens[index + 1].text)
            } else {
                None
            };
            if let Some(source) = source {
                let path = module_path(&script.path, source).unwrap_or_else(|| {
                    panic!(
                        "{}:{}: import must be relative and inside ui/: {source}",
                        script.path.display(),
                        token.line
                    )
                });
                assert!(
                    listed.contains(&path) && ui().join(&path).is_file(),
                    "{}:{}: imported module is not a listed file: {source}",
                    script.path.display(),
                    token.line
                );
            }
        }
    }
}

fn remote_url(value: &str) -> bool {
    if value == SVG_NAMESPACE {
        return false;
    }
    let lower = value.to_ascii_lowercase();
    lower.starts_with("//")
        || [
            "http:",
            "https:",
            "ftp:",
            "ws:",
            "wss:",
            "data:",
            "javascript:",
        ]
        .iter()
        .any(|scheme| lower.contains(scheme))
}

#[test]
fn no_remote_url() {
    for script in javascripts() {
        for token in &script.tokens {
            if matches!(token.kind, JsKind::String | JsKind::Template) {
                assert!(
                    !remote_url(&token.text),
                    "{}:{}: remote or executable URL in page source",
                    script.path.display(),
                    token.line
                );
            }
        }
    }
}

fn properties(tokens: &[JsToken]) -> Result<(), (usize, &'static str)> {
    for (index, token) in tokens.iter().enumerate() {
        if name(tokens, index) != Some("setProperty") {
            continue;
        }
        let Some(open) = call_open(tokens, index) else {
            continue;
        };
        let args = arguments(tokens, open).map_err(|error| (token.line, error))?;
        if !args
            .first()
            .and_then(|argument| literal(argument))
            .is_some_and(|name| SCRIPT_PROPERTIES.contains(&name))
        {
            return Err((token.line, "only the named CSS properties may be set"));
        }
    }
    Ok(())
}

#[test]
fn only_the_named_properties_are_set_from_script() {
    for script in javascripts() {
        check_script(&script, properties(&script.tokens));
    }
}

/// The sheet map stays a literal table so every paper class can be checked without running code.
fn sheet_classes(tokens: &[JsToken]) -> Result<BTreeSet<String>, &'static str> {
    let declaration = tokens
        .iter()
        .enumerate()
        .find_map(|(index, token)| {
            (token.is("SHEET") && is(tokens, index + 1, "=")).then_some(index)
        })
        .ok_or("art.js must declare SHEET")?;
    if !is(tokens, declaration + 2, "Object")
        || !is(tokens, declaration + 3, ".")
        || !is(tokens, declaration + 4, "freeze")
        || !is(tokens, declaration + 5, "(")
    {
        return Err("SHEET must hold a frozen object literal");
    }
    let open = declaration + 5;
    let args = arguments(tokens, open)?;
    let [object] = args.as_slice() else {
        return Err("SHEET must hold one object literal");
    };
    let keys = object_keys(object)?;
    let mut classes = BTreeSet::new();
    let mut index = 1;
    while index < object.len() - 1 {
        if !matches!(object[index].kind, JsKind::Word | JsKind::String)
            || !is(object, index + 1, ":")
            || object
                .get(index + 2)
                .is_none_or(|token| token.kind != JsKind::String)
        {
            return Err("each SHEET value must be a literal class");
        }
        classes.insert(object[index + 2].text.clone());
        index += 3;
        if is(object, index, ",") {
            index += 1;
        } else if !is(object, index, "}") {
            return Err("SHEET entries need separating commas");
        }
    }
    if keys.is_empty() {
        return Err("SHEET must not be empty");
    }
    Ok(classes)
}

fn sheet_pair(sheet: &Stylesheet, class: &str) -> Result<(), (usize, &'static str)> {
    let stem = class
        .strip_prefix("gdl-")
        .ok_or((1, "sheet classes must carry the gdl prefix"))?;
    let selector = format!(".{class} .gdl-sheet");
    let rules: Vec<_> = sheet
        .rules
        .iter()
        .filter(|rule| rule.selector == selector)
        .collect();
    if rules.len() != 2 {
        return Err((1, "each sheet needs its ordinary and compact rules"));
    }
    let large = format!("url(../art/{stem}.jpg)");
    let small = format!("url(../art/{stem}-small.jpg)");
    let mut ordinary = false;
    let mut compact = false;
    for rule in rules {
        let (name, first, second) = if rule.contexts.is_empty() {
            ordinary = true;
            ("background", &large, &small)
        } else if rule.contexts == ["@media (max-width: 900px), (max-height: 620px)"] {
            compact = true;
            ("background-image", &small, &large)
        } else {
            return Err((
                rule.line,
                "sheet swap must use the compact window condition",
            ));
        };
        let values: Vec<_> = rule
            .declarations
            .iter()
            .filter(|declaration| declaration.name == name)
            .collect();
        let [value] = values.as_slice() else {
            return Err((rule.line, "sheet needs one image declaration"));
        };
        let ordered = value
            .value
            .find(first.as_str())
            .zip(value.value.find(second.as_str()))
            .is_some_and(|(first, second)| first < second);
        if !ordered {
            return Err((
                value.line,
                "sheet must name both images in its size's order",
            ));
        }
    }
    if !ordinary || !compact {
        return Err((1, "sheet must include both sizes"));
    }
    Ok(())
}

#[test]
fn every_sheet_class_has_its_pair() {
    let art = javascripts()
        .into_iter()
        .find(|script| script.path == ui().join("js/art.js"))
        .expect("js/art.js:1: the page needs its sheet map");
    let classes = sheet_classes(&art.tokens).unwrap_or_else(|error| panic!("js/art.js:1: {error}"));
    let sheet = stylesheet("frame.css");
    for class in classes {
        if let Err((line, message)) = sheet_pair(&sheet, &class) {
            panic!("{}:{line}: {class}: {message}", sheet.path.display());
        }
    }
}

#[test]
fn forbidden_constructs_cannot_hide_in_comments_spacing_or_templates() {
    for source in [
        "element.innerHTML = text;",
        "element['outerHTML'] = text;",
        "element['inner\\u0048TML'] = text;",
        "element[`innerHTML`] = text;",
        "element[`outerHTML`] = text;",
        "element[`inner\\u0048TML`] = text;",
        "element.insertAdjacentHTML('beforeend', text);",
        "element[`insertAdjacentHTML`]('beforeend', text);",
        "document /* gap */ . write(text);",
        "document['write'](text);",
        "document[`write`](text);",
        "eval(text);",
        "new Function(text);",
        "Function(text);",
        "`${window.open(path)}`",
        "open(path);",
        "window['open'](path);",
        "window[`open`](path);",
        "location.assign(path);",
        "window['location']['replace'](path);",
        "window[`location`][`replace`](path);",
        "window[`location`][`assign`](path);",
        "location = path;",
        "window.location.href = path;",
        "window[`location`][`href`] = path;",
        "location.hash += text;",
        "link.href = path;",
        "link.target = '_blank';",
        "link.setAttribute('HREF', path);",
        "link[`setAttribute`](`HREF`, path);",
        "node.setAttribute('style', text);",
        "node[`setAttribute`](`style`, text);",
        "node.setAttribute('onclick', text);",
        "node[`setAttribute`](`onclick`, text);",
        "node.style.cssText = text;",
        "node.style.color = text;",
        "node[`style`][`color`] = text;",
        "node.style[`cssText`] = text;",
        "alert(text);",
        "confirm(text);",
        "window['prompt'](text);",
        "window[`prompt`](text);",
        "setTimeout('run()', 1);",
        "setInterval(`run()`, 1);",
        "`${`${document.write(text)}`}`",
        "window.close();",
        "window['close']();",
        "window[`close`]();",
        "window?.close();",
        "globalThis.close();",
        "self.close();",
        "close();",
        "const shut = window.close;",
        "top.close();",
        "parent.close();",
        "frames.close();",
        "document.defaultView.close();",
        "node.ownerDocument.defaultView['close']();",
        "top.alert(text);",
        "parent.confirm(text);",
        "node.setAttribute('data-tauri-drag-region', '');",
        "node[`setAttribute`](`DATA-TAURI-DRAG-REGION`, 'deep');",
        "node.dataset.tauriDragRegion = '';",
        "node.dataset['tauriDragRegion'] = 'deep';",
        "const region = '-webkit-app-region';",
        "const region = `app-region: ${kind}`;",
    ] {
        assert!(
            forbidden(&read_js(source).unwrap()).is_err(),
            "accepted {source}"
        );
    }
    for source in [
        "// eval('text')\nconst text = 'innerHTML';",
        "const pattern = /document.write\\([^)]+\\)/;",
        "const text = `window.open(path)`;",
        "setTimeout(() => finish(), 1);",
        "node.setAttribute('aria-label', text);",
        "node[`setAttribute`](`aria-label`, text);",
        "router.alert(key);",
        "const target = node; const style = getComputedStyle(node);",
        "const same = location.href === path;",
        "value.replace(/a/g, 'b');",
        "modal.close();",
        "if (modal?.open) modal.close();",
        "dialog['close']();",
        "closeWindowMenu();",
        "port1.close();",
        "const top = box.top; const parent = node.parentElement;",
    ] {
        assert!(
            forbidden(&read_js(source).unwrap()).is_ok(),
            "refused {source}"
        );
    }
}

#[test]
fn command_key_reader_keeps_outer_keys_and_rejects_hidden_ones() {
    let tokens = read_js("call('plan_expansion_change', {folder, platform: chosen, request: {kind: 'keep', tree: selected}, events: channel(event => receive(event))});").unwrap();
    let args = arguments(&tokens, 1).unwrap();
    assert_eq!(
        object_keys(args[1]).unwrap(),
        ["events", "folder", "platform", "request"]
            .map(str::to_owned)
            .into_iter()
            .collect()
    );
    assert!(object_keys(&read_js("{}").unwrap()).unwrap().is_empty());
    for source in [
        "args",
        "{...args}",
        "{[key]: value}",
        "{folder, folder}",
        "{folder() {}}",
        "{get folder() {}}",
    ] {
        assert!(
            object_keys(&read_js(source).unwrap()).is_err(),
            "accepted {source}"
        );
    }
    let script = Javascript {
        path: ui().join("js/ipc.js"),
        tokens: read_js("export function call(name, args = {}) {} call('ui_ready');").unwrap(),
    };
    assert_eq!(sites(&script, "call").len(), 1);
}

#[test]
fn imports_urls_and_style_properties_refuse_obscured_or_nonlocal_values() {
    let from = ui().join("js/pages/w1.js");
    assert_eq!(
        module_path(&from, "../dom.js"),
        Some("js/dom.js".to_owned())
    );
    for source in [
        "../../../outside.js",
        "//host/a.js",
        "https://host/a.js",
        "../a%2ejs",
        "../dom.js?x",
        "../dom.js#x",
        "..\\dom.js",
        "dom.js",
    ] {
        assert_eq!(module_path(&from, source), None, "accepted {source}");
    }
    for source in [
        "HTTPS://host/a",
        "//host/a",
        "data:text/html,x",
        "javascript:run()",
        "wss://host/a",
    ] {
        assert!(remote_url(source), "accepted {source}");
    }
    assert!(!remote_url(SVG_NAMESPACE));
    for property in SCRIPT_PROPERTIES {
        assert!(
            properties(&read_js(&format!("node.style.setProperty('{property}', value);")).unwrap())
                .is_ok()
        );
        assert!(
            properties(
                &read_js(&format!(
                    "node[`style`][`setProperty`](`{property}`, value);"
                ))
                .unwrap()
            )
            .is_ok()
        );
    }
    for source in [
        "node.style.setProperty(name, value)",
        "node.style.setProperty('--other', value)",
        "node.style[`setProperty`]('--other', value)",
        "node[`style`][`setProperty`](`--other`, value)",
        "node.style[`setProperty`](name, value)",
        "node.style.setProperty(`--${name}`, value)",
        "menu.style.setProperty('--menu-z', value)",
        "menu.style.setProperty('--menu', value)",
        "menu.style.setProperty('--MENU-X', value)",
    ] {
        assert!(
            properties(&read_js(source).unwrap()).is_err(),
            "accepted {source}"
        );
    }
    assert!(properties(&read_js("node.style['setProperty'](`--z`, value)").unwrap()).is_ok());
}

#[test]
fn sheet_check_requires_both_images_and_the_compact_swap() {
    let source = ".gdl-sheet-w1 .gdl-sheet { background: url(../art/sheet-w1.jpg), url(../art/sheet-w1-small.jpg); } @media (max-width: 900px), (max-height: 620px) { .gdl-sheet-w1 .gdl-sheet { background-image: url(../art/sheet-w1-small.jpg), url(../art/sheet-w1.jpg); } }";
    let make = |source: &str| Stylesheet {
        path: ui().join("styles/frame.css"),
        rules: super::read_css(source).unwrap(),
    };
    assert!(sheet_pair(&make(source), "gdl-sheet-w1").is_ok());
    assert!(sheet_pair(&make(source), "gdl-sheet-absent").is_err());
    for changed in [
        source.replace("sheet-w1-small.jpg", "other.jpg"),
        source.replace("900px", "901px"),
        source.replace(
            "background-image: url(../art/sheet-w1-small.jpg), url(../art/sheet-w1.jpg)",
            "background-image: url(../art/sheet-w1.jpg), url(../art/sheet-w1-small.jpg)",
        ),
        source.split('@').next().unwrap().to_owned(),
    ] {
        assert!(
            sheet_pair(&make(&changed), "gdl-sheet-w1").is_err(),
            "accepted {changed}"
        );
    }
    assert_eq!(sheet_classes(&read_js("const SHEET = Object.freeze({w1: 'gdl-sheet-w1', reading: 'gdl-sheet-w2-details'});").unwrap()).unwrap().len(), 2);
    for source in [
        "const SHEET = Object.freeze({w1: picked});",
        "const SHEET = Object.freeze({});",
        "const SHEET = Object.freeze({...other});",
    ] {
        assert!(
            sheet_classes(&read_js(source).unwrap()).is_err(),
            "accepted {source}"
        );
    }
}
