//! Static checks of the files embedded in the launcher's page.

use std::collections::BTreeSet;
use std::fs;
use std::path::{Path, PathBuf};

mod art;
mod contrast;
mod coverage;
mod css;
mod fonts;
mod html;
mod js;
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

/// The same examples that the session and the command dispatcher deserialize.
fn ipc_shapes() -> serde_json::Value {
    serde_json::from_str(include_str!(
        "../../../crates/gdl-session/tests/data/ipc-shapes.json"
    ))
    .expect("src/launcher/crates/gdl-session/tests/data/ipc-shapes.json:1: invalid IPC examples")
}

/// Synthetic states shared by the page previews and their module coverage check.
fn page_states() -> serde_json::Value {
    serde_json::from_str(include_str!(
        "../../../crates/gdl-session/tests/data/page-states.json"
    ))
    .expect("src/launcher/crates/gdl-session/tests/data/page-states.json:1: invalid page states")
}

/// Keeps each discriminator's location, since recovery parts use a shared renderer.
fn kinds(value: &serde_json::Value, path: &str) -> Vec<(String, String)> {
    let mut found = Vec::new();
    match value {
        serde_json::Value::Object(fields) => {
            for (name, value) in fields {
                let component = name.replace('~', "~0").replace('/', "~1");
                let path = format!("{path}/{component}");
                if name == "kind" {
                    found.push((
                        path,
                        value
                            .as_str()
                            .expect("src/launcher/crates/gdl-session/tests/data/ipc-shapes.json:1: a golden kind must be text")
                            .into(),
                    ));
                } else {
                    found.extend(kinds(value, &path));
                }
            }
        }
        serde_json::Value::Array(values) => {
            for (index, value) in values.iter().enumerate() {
                found.extend(kinds(value, &format!("{path}/{index}")));
            }
        }
        _ => (),
    }
    found
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum JsKind {
    Word,
    Number,
    String,
    Template,
    Regex,
    Punctuation,
}

/// Literal contents stay separate from executable tokens, with their source line.
#[derive(Debug)]
struct JsToken {
    kind: JsKind,
    text: String,
    line: usize,
}

impl JsToken {
    fn is(&self, text: &str) -> bool {
        matches!(self.kind, JsKind::Word | JsKind::Punctuation) && self.text == text
    }
}

struct Javascript {
    path: PathBuf,
    tokens: Vec<JsToken>,
}

fn javascripts() -> Vec<Javascript> {
    files(&ui())
        .into_iter()
        .filter(|path| path.extension().is_some_and(|extension| extension == "js"))
        .map(|path| {
            let source = fs::read_to_string(&path).unwrap_or_else(|error| {
                panic!("{}:1: cannot read JavaScript: {error}", path.display())
            });
            let tokens = read_js(&source)
                .unwrap_or_else(|(line, error)| panic!("{}:{line}: {error}", path.display()));
            Javascript { path, tokens }
        })
        .collect()
}

/// Keeps template expressions executable while comments and literal bodies stay inert.
fn read_js(source: &str) -> Result<Vec<JsToken>, (usize, &'static str)> {
    let mut reader = JsReader {
        chars: source.chars().collect(),
        position: 0,
        line: 1,
        tokens: Vec::new(),
    };
    reader.code(false)?;
    let mut brackets = Vec::new();
    for token in &reader.tokens {
        if token.kind != JsKind::Punctuation {
            continue;
        }
        match token.text.as_str() {
            "(" => brackets.push(")"),
            "[" => brackets.push("]"),
            "{" => brackets.push("}"),
            ")" | "]" | "}" if brackets.pop() != Some(token.text.as_str()) => {
                return Err((token.line, "unmatched JavaScript delimiter"));
            }
            _ => (),
        }
    }
    if !brackets.is_empty() {
        return Err((reader.line, "unfinished JavaScript delimiter"));
    }
    Ok(reader.tokens)
}

struct JsReader {
    chars: Vec<char>,
    position: usize,
    line: usize,
    tokens: Vec<JsToken>,
}

impl JsReader {
    fn peek(&self) -> Option<char> {
        self.chars.get(self.position).copied()
    }

    fn next(&mut self) -> Option<char> {
        let character = self.peek()?;
        self.position += 1;
        if character == '\n' {
            self.line += 1;
        }
        Some(character)
    }

    fn push(&mut self, kind: JsKind, text: impl Into<String>, line: usize) {
        self.tokens.push(JsToken {
            kind,
            text: text.into(),
            line,
        });
    }

    fn code(&mut self, interpolation: bool) -> Result<(), (usize, &'static str)> {
        let mut braces = 0;
        while let Some(character) = self.next() {
            let line = self.line;
            if character.is_whitespace() {
                continue;
            }
            match character {
                '/' if self.peek() == Some('/') => {
                    while self.next().is_some_and(|character| character != '\n') {}
                }
                '/' if self.peek() == Some('*') => {
                    self.next();
                    loop {
                        match self.next() {
                            Some('*') if self.peek() == Some('/') => {
                                self.next();
                                break;
                            }
                            Some(_) => (),
                            None => return Err((line, "unfinished JavaScript comment")),
                        }
                    }
                }
                '\'' | '"' => {
                    let text = self.string(character)?;
                    self.push(JsKind::String, text, line);
                }
                '`' => self.template(line)?,
                '/' if self.regex_allowed() => {
                    let text = self.regex()?;
                    self.push(JsKind::Regex, text, line);
                }
                '\\' => return Err((line, "escaped JavaScript identifiers are not supported")),
                character if character.is_ascii_digit() => {
                    let mut number = String::from(character);
                    while self.peek().is_some_and(|next| {
                        next.is_ascii_alphanumeric() || matches!(next, '.' | '_')
                    }) {
                        number.push(self.next().unwrap());
                    }
                    self.push(JsKind::Number, number, line);
                }
                character if identifier_start(character) => {
                    let mut word = String::from(character);
                    while self
                        .peek()
                        .is_some_and(|next| identifier_start(next) || next.is_ascii_digit())
                    {
                        word.push(self.next().unwrap());
                    }
                    self.push(JsKind::Word, word, line);
                }
                '{' => {
                    braces += 1;
                    self.push(JsKind::Punctuation, "{", line);
                }
                '}' if interpolation && braces == 0 => {
                    self.push(JsKind::Punctuation, "}", line);
                    return Ok(());
                }
                '}' => {
                    braces -= 1;
                    self.push(JsKind::Punctuation, "}", line);
                }
                character => self.push(JsKind::Punctuation, character.to_string(), line),
            }
        }
        if interpolation {
            return Err((self.line, "unfinished template expression"));
        }
        Ok(())
    }

    fn regex_allowed(&self) -> bool {
        self.tokens.last().is_none_or(|token| match token.kind {
            JsKind::Word => matches!(
                token.text.as_str(),
                "return"
                    | "throw"
                    | "case"
                    | "delete"
                    | "void"
                    | "typeof"
                    | "yield"
                    | "await"
                    | "in"
                    | "of"
                    | "instanceof"
                    | "new"
                    | "else"
            ),
            JsKind::Punctuation => !matches!(token.text.as_str(), ")" | "]" | "}"),
            _ => false,
        })
    }

    fn regex(&mut self) -> Result<String, (usize, &'static str)> {
        let mut text = String::new();
        let mut class = false;
        loop {
            let character = self
                .next()
                .ok_or((self.line, "unfinished regular expression"))?;
            match character {
                '\n' | '\r' => return Err((self.line, "newline in regular expression")),
                '\\' => {
                    text.push(character);
                    let escaped = self
                        .next()
                        .ok_or((self.line, "unfinished regular expression escape"))?;
                    if matches!(escaped, '\n' | '\r') {
                        return Err((self.line, "newline in regular expression escape"));
                    }
                    text.push(escaped);
                }
                '/' if !class => break,
                '[' => {
                    class = true;
                    text.push(character);
                }
                ']' => {
                    class = false;
                    text.push(character);
                }
                _ => text.push(character),
            }
        }
        while self
            .peek()
            .is_some_and(|character| character.is_ascii_alphabetic())
        {
            text.push(self.next().unwrap());
        }
        Ok(text)
    }

    fn string(&mut self, quote: char) -> Result<String, (usize, &'static str)> {
        let mut text = String::new();
        loop {
            match self.next() {
                Some(character) if character == quote => return Ok(text),
                Some('\\') => self.escape(&mut text)?,
                Some('\n' | '\r') => return Err((self.line, "newline in JavaScript string")),
                Some(character) => text.push(character),
                None => return Err((self.line, "unfinished JavaScript string")),
            }
        }
    }

    fn template(&mut self, mut line: usize) -> Result<(), (usize, &'static str)> {
        let mut text = String::new();
        let mut interpolated = false;
        loop {
            match self.next() {
                Some('`') => {
                    // Constant templates must pass through the same member and
                    // argument checks as quoted strings.
                    let kind = if interpolated {
                        JsKind::Template
                    } else {
                        JsKind::String
                    };
                    self.push(kind, text, line);
                    return Ok(());
                }
                Some('\\') => self.escape(&mut text)?,
                Some('$') if self.peek() == Some('{') => {
                    interpolated = true;
                    self.next();
                    self.push(JsKind::Template, std::mem::take(&mut text), line);
                    self.push(JsKind::Punctuation, "{", self.line);
                    self.code(true)?;
                    line = self.line;
                }
                Some(character) => text.push(character),
                None => return Err((line, "unfinished template literal")),
            }
        }
    }

    fn escape(&mut self, text: &mut String) -> Result<(), (usize, &'static str)> {
        let escaped = self.next().ok_or((self.line, "unfinished string escape"))?;
        match escaped {
            '\n' => (),
            '\r' => {
                if self.peek() == Some('\n') {
                    self.next();
                }
            }
            'n' => text.push('\n'),
            'r' => text.push('\r'),
            't' => text.push('\t'),
            'b' => text.push('\u{8}'),
            'f' => text.push('\u{c}'),
            'v' => text.push('\u{b}'),
            '0' if !self
                .peek()
                .is_some_and(|character| character.is_ascii_digit()) =>
            {
                text.push('\0')
            }
            'x' => text.push(self.hex_escape(2)?),
            'u' if self.peek() == Some('{') => {
                self.next();
                let mut value = String::new();
                while self
                    .peek()
                    .is_some_and(|character| character.is_ascii_hexdigit())
                {
                    value.push(self.next().unwrap());
                }
                if self.next() != Some('}') {
                    return Err((self.line, "invalid Unicode escape"));
                }
                text.push(self.codepoint(&value)?);
            }
            'u' => text.push(self.hex_escape(4)?),
            character if character.is_ascii_digit() => {
                return Err((self.line, "legacy octal escape"));
            }
            character => text.push(character),
        }
        Ok(())
    }

    fn hex_escape(&mut self, count: usize) -> Result<char, (usize, &'static str)> {
        let mut value = String::new();
        for _ in 0..count {
            let character = self.next().ok_or((self.line, "unfinished hex escape"))?;
            if !character.is_ascii_hexdigit() {
                return Err((self.line, "invalid hex escape"));
            }
            value.push(character);
        }
        self.codepoint(&value)
    }

    fn codepoint(&self, value: &str) -> Result<char, (usize, &'static str)> {
        u32::from_str_radix(value, 16)
            .ok()
            .and_then(char::from_u32)
            .ok_or((self.line, "invalid Unicode codepoint"))
    }
}

fn identifier_start(character: char) -> bool {
    character.is_alphabetic() || matches!(character, '_' | '$')
}

#[test]
fn javascript_reader_separates_literals_and_expressions_with_lines() {
    let source = "// ignored eval()\nconst x = /[\\/]innerHTML/gi;\nconst y = value / 2 + other[0] / 3;\nconst z = `text ${`${call(\"folder_open\", {path, purpose})}`} end`;";
    let tokens = read_js(source).unwrap();
    assert!(!tokens.iter().any(|token| token.is("eval")));
    assert_eq!(
        tokens
            .iter()
            .filter(|token| token.kind == JsKind::Regex)
            .count(),
        1
    );
    assert_eq!(tokens.iter().filter(|token| token.is("/")).count(), 2);
    assert!(
        tokens
            .iter()
            .any(|token| token.is("call") && token.line == 4)
    );
    assert!(
        tokens
            .iter()
            .any(|token| token.kind == JsKind::String && token.text == "folder_open")
    );
    assert_eq!(read_js("return /test/;").unwrap()[1].kind, JsKind::Regex);
    assert_eq!(
        read_js("'\\x69nner\\u0048TML'").unwrap()[0].text,
        "innerHTML"
    );
}

#[test]
fn javascript_reader_refuses_incomplete_and_obscured_syntax() {
    for source in [
        "/*",
        "'unfinished",
        "`unfinished",
        "`${call('x')",
        "/[x/",
        "a([)]",
        "a(",
        "e\\u0076al('x')",
        "'\\u00zz'",
        "'line\nbreak'",
        "'\\01'",
    ] {
        assert!(read_js(source).is_err(), "accepted {source}");
    }
}

#[test]
fn constant_templates_share_string_values_without_hiding_expressions() {
    for source in ["'\\x69nner\\u0048TML'", "`\\x69nner\\u0048TML`"] {
        let tokens = read_js(source).unwrap();
        assert_eq!(tokens.len(), 1);
        assert_eq!(tokens[0].kind, JsKind::String);
        assert_eq!(tokens[0].text, "innerHTML");
    }
    let tokens = read_js("`inner${suffix}HTML`").unwrap();
    assert_eq!(tokens.first().unwrap().kind, JsKind::Template);
    assert_eq!(tokens.last().unwrap().kind, JsKind::Template);
    assert!(tokens.iter().any(|token| token.is("suffix")));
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
