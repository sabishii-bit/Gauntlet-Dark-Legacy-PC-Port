//! Static checks of the files embedded in the launcher's page.

use std::collections::BTreeSet;
use std::fs;
use std::path::{Path, PathBuf};

mod art;
mod contrast;
mod css;
mod fonts;
mod html;
mod strings;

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

/// The embedded allowlist uses paths relative to the page, on both systems.
fn listed_files() -> BTreeSet<String> {
    include_str!("../../ui-files.txt")
        .lines()
        .map(str::to_owned)
        .collect()
}

/// The painter's published geometry and luminance floor.
fn art_manifest() -> serde_json::Value {
    serde_json::from_str(include_str!(
        "../../../../../scripts/assets/launcher_art.json"
    ))
    .expect("scripts/assets/launcher_art.json:1: invalid art manifest")
}

/// Machine names and wording arguments shared with the session's views.
fn vocabulary() -> serde_json::Value {
    serde_json::from_str(include_str!(
        "../../../crates/gdl-session/tests/data/vocabulary.json"
    ))
    .expect("src/launcher/crates/gdl-session/tests/data/vocabulary.json:1: invalid vocabulary")
}

/// A declaration retains its source line for a useful failed check.
#[derive(Debug)]
struct Declaration {
    name: String,
    value: String,
    line: usize,
}

/// The enclosing rules keep media conditions attached to each declaration.
#[derive(Debug)]
struct CssRule {
    selector: String,
    contexts: Vec<String>,
    declarations: Vec<Declaration>,
    line: usize,
}

/// A parsed source stylesheet, without requiring a browser or build tool.
struct Stylesheet {
    path: PathBuf,
    rules: Vec<CssRule>,
}

impl Stylesheet {
    fn declaration(&self, selector: &str, name: &str) -> &Declaration {
        let found = self
            .rules
            .iter()
            .filter(|rule| rule.selector == selector)
            .flat_map(|rule| &rule.declarations)
            .filter(|declaration| declaration.name == name)
            .collect::<Vec<_>>();
        assert_eq!(
            found.len(),
            1,
            "{}:1: expected one {selector} declaration of {name}",
            self.path.display()
        );
        found[0]
    }
}

fn stylesheet(name: &str) -> Stylesheet {
    let path = ui().join("styles").join(name);
    let source = fs::read_to_string(&path)
        .unwrap_or_else(|error| panic!("{}:1: cannot read stylesheet: {error}", path.display()));
    let rules = read_css(&source)
        .unwrap_or_else(|(line, error)| panic!("{}:{line}: {error}", path.display()));
    Stylesheet { path, rules }
}

fn stylesheets() -> Vec<Stylesheet> {
    files(&ui().join("styles"))
        .iter()
        .filter(|path| path.extension().is_some_and(|extension| extension == "css"))
        .map(|path| stylesheet(path.file_name().unwrap().to_str().unwrap()))
        .collect()
}

/// Reads the deliberately small CSS grammar, keeping comments out of checks.
fn read_css(source: &str) -> Result<Vec<CssRule>, (usize, &'static str)> {
    let mut rules: Vec<CssRule> = Vec::new();
    let mut stack: Vec<usize> = Vec::new();
    let mut text = String::new();
    let mut line = 1;
    let mut start_line = 1;
    let mut quote = None;
    let mut depth = 0;
    let mut chars = source.chars().peekable();
    while let Some(character) = chars.next() {
        if character == '\n' {
            line += 1;
        }
        if let Some(end) = quote {
            text.push(character);
            if character == '\\' {
                let escaped = chars.next().ok_or((line, "unfinished string escape"))?;
                text.push(escaped);
                if escaped == '\n' {
                    line += 1;
                }
            } else if character == end {
                quote = None;
            }
            continue;
        }
        if character == '/' && chars.peek() == Some(&'*') {
            chars.next();
            let mut closed = false;
            while let Some(comment) = chars.next() {
                if comment == '\n' {
                    line += 1;
                }
                if comment == '*' && chars.peek() == Some(&'/') {
                    chars.next();
                    closed = true;
                    break;
                }
            }
            if !closed {
                return Err((line, "unfinished comment"));
            }
            // A separator prevents a comment from joining two identifiers.
            text.push(' ');
            continue;
        }
        if text.trim().is_empty() && !character.is_whitespace() {
            start_line = line;
        }
        match character {
            '\'' | '"' => {
                quote = Some(character);
                text.push(character);
            }
            '\\' => return Err((line, "escaped CSS identifiers are not supported")),
            '(' | '[' => {
                depth += 1;
                text.push(character);
            }
            ')' | ']' => {
                if depth == 0 {
                    return Err((line, "unmatched CSS delimiter"));
                }
                depth -= 1;
                text.push(character);
            }
            '{' if depth == 0 => {
                let mut selector = text.trim().to_owned();
                if selector.is_empty() {
                    return Err((line, "empty CSS selector"));
                }
                if selector.starts_with('@') {
                    let end = selector.find(char::is_whitespace).unwrap_or(selector.len());
                    selector[..end].make_ascii_lowercase();
                }
                let contexts = stack
                    .iter()
                    .map(|&index| rules[index].selector.clone())
                    .collect();
                let index = rules.len();
                rules.push(CssRule {
                    selector,
                    contexts,
                    declarations: Vec::new(),
                    line: start_line,
                });
                stack.push(index);
                text.clear();
            }
            ';' | '}' if depth == 0 => {
                if !text.trim().is_empty() {
                    let index = *stack.last().ok_or((line, "declaration outside a rule"))?;
                    let (name, value) = text
                        .trim()
                        .split_once(':')
                        .ok_or((start_line, "CSS declaration has no colon"))?;
                    if name.trim().is_empty() || value.trim().is_empty() {
                        return Err((start_line, "empty CSS declaration"));
                    }
                    rules[index].declarations.push(Declaration {
                        name: if name.trim().starts_with("--") {
                            name.trim().to_owned()
                        } else {
                            name.trim().to_ascii_lowercase()
                        },
                        value: value.trim().to_owned(),
                        line: start_line,
                    });
                }
                text.clear();
                if character == '}' && stack.pop().is_none() {
                    return Err((line, "unmatched closing rule"));
                }
            }
            _ => text.push(character),
        }
    }
    if quote.is_some() || depth != 0 || !stack.is_empty() || !text.trim().is_empty() {
        return Err((line, "unfinished CSS rule"));
    }
    Ok(rules)
}

#[test]
fn css_reader_keeps_lines_strings_and_nested_conditions() {
    let source = "/* ignored { filter: blur(1px); } */\n@media (prefers-reduced-motion: no-preference) {\n.gdl-test {\ncontent: \";{}/*text*/\";\n--length: calc(1px + var(--x, 0px));\n}\n}";
    let rules = read_css(source).unwrap();
    assert_eq!(rules.len(), 2);
    assert_eq!(rules[1].selector, ".gdl-test");
    assert_eq!(rules[1].line, 3);
    assert_eq!(
        rules[1].contexts,
        ["@media (prefers-reduced-motion: no-preference)"]
    );
    assert_eq!(rules[1].declarations[0].value, "\";{}/*text*/\"");
    assert_eq!(rules[1].declarations[0].line, 4);
    assert_eq!(rules[1].declarations[1].value, "calc(1px + var(--x, 0px))");
}

#[test]
fn css_reader_refuses_truncated_or_obscured_rules() {
    for source in [
        "a { color: red",
        "a { color: 'red; }",
        "/*",
        "a { filter: blur(2px; }",
        "a { f\\69lter: none; }",
    ] {
        assert!(read_css(source).is_err(), "accepted {source}");
    }
}

#[test]
fn css_reader_normalises_keywords_but_preserves_custom_names() {
    let rules = read_css("@KEYFRAMES Pulse { 0% { OPACITY: 1; --MyValue: 2; } }").unwrap();
    assert_eq!(rules[0].selector, "@keyframes Pulse");
    assert_eq!(rules[1].contexts, ["@keyframes Pulse"]);
    assert_eq!(rules[1].declarations[0].name, "opacity");
    assert_eq!(rules[1].declarations[1].name, "--MyValue");
}
