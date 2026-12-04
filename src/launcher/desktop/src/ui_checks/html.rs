//! Holds the embedded document to its empty, locally linked shell.

use super::{files, listed_files, ui};
use std::collections::BTreeMap;
use std::fs;

/// Page content is supplied by the page modules after the shell has loaded.
const SHELL: &str = r#"<!doctype html>
<html lang="en-GB">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title></title>
<link rel="icon" href="data:,">
<link rel="stylesheet" href="styles/tokens.css">
<link rel="stylesheet" href="styles/fonts.css">
<link rel="stylesheet" href="styles/frame.css">
<link rel="stylesheet" href="styles/outline.css">
<link rel="stylesheet" href="styles/lettering.css">
<link rel="stylesheet" href="styles/components.css">
<link rel="stylesheet" href="styles/pages.css">
<link rel="stylesheet" href="styles/modes.css">
<script type="module" src="js/main.js"></script>
</head>
<body>
<div id="gdl-root" class="gdl"></div>
<div id="gdl-live" class="gdl-sr" role="status" aria-live="polite"></div>
<div id="gdl-alert" class="gdl-sr" role="alert" aria-live="assertive"></div>
</body>
</html>"#;

#[derive(Debug, PartialEq)]
enum Node {
    Doctype,
    Open(String, BTreeMap<String, String>),
    Close(String),
    Text(String),
}

#[derive(Debug)]
struct LocatedNode {
    node: Node,
    line: usize,
}

/// Reads just HTML's tag, attribute and text boundaries, without interpreting markup.
fn parse(source: &str) -> Result<Vec<LocatedNode>, (usize, String)> {
    let mut position = 0;
    let mut nodes = Vec::new();
    while position < source.len() {
        let line = source[..position]
            .bytes()
            .filter(|&byte| byte == b'\n')
            .count()
            + 1;
        let rest = &source[position..];
        if rest.starts_with("<!--") {
            let end = rest
                .find("-->")
                .ok_or((line, "unterminated comment".to_owned()))?;
            position += end + "-->".len();
            continue;
        }
        if !rest.starts_with('<') {
            let end = rest.find('<').unwrap_or(rest.len());
            let text = rest[..end].trim();
            if !text.is_empty() {
                nodes.push(LocatedNode {
                    node: Node::Text(text.to_owned()),
                    line,
                });
            }
            position += end;
            continue;
        }
        let bytes = rest.as_bytes();
        let mut quote = None;
        let mut end = None;
        for (index, &byte) in bytes.iter().enumerate().skip(1) {
            if quote == Some(byte) {
                quote = None;
            } else if quote.is_none() {
                match byte {
                    b'\'' | b'"' => quote = Some(byte),
                    b'>' => {
                        end = Some(index);
                        break;
                    }
                    _ => {}
                }
            }
        }
        let end = end.ok_or((line, "unterminated tag".to_owned()))?;
        let inside = rest[1..end].trim();
        let node = if inside.eq_ignore_ascii_case("!doctype html") {
            Node::Doctype
        } else if let Some(name) = inside.strip_prefix('/') {
            if !name.bytes().all(|byte| byte.is_ascii_alphanumeric()) || name.is_empty() {
                return Err((line, "invalid closing tag".to_owned()));
            }
            Node::Close(name.to_ascii_lowercase())
        } else {
            let (name, attributes) = attributes(inside).map_err(|error| (line, error))?;
            Node::Open(name, attributes)
        };
        nodes.push(LocatedNode { node, line });
        position += end + 1;
    }
    Ok(nodes)
}

fn attributes(tag: &str) -> Result<(String, BTreeMap<String, String>), String> {
    let mut rest = tag;
    let end = rest.find(char::is_whitespace).unwrap_or(rest.len());
    let name = &rest[..end];
    if name.is_empty() || !name.bytes().all(|byte| byte.is_ascii_alphanumeric()) {
        return Err("invalid tag name".to_owned());
    }
    rest = &rest[end..];
    let mut attributes = BTreeMap::new();
    loop {
        rest = rest.trim_start();
        if rest.is_empty() {
            return Ok((name.to_ascii_lowercase(), attributes));
        }
        let end = rest
            .find(|character: char| {
                !(character.is_ascii_alphanumeric() || "-_:".contains(character))
            })
            .unwrap_or(rest.len());
        if end == 0 {
            return Err("invalid attribute name".to_owned());
        }
        let attribute = rest[..end].to_ascii_lowercase();
        rest = rest[end..].trim_start();
        let value = if let Some(after_equals) = rest.strip_prefix('=') {
            rest = after_equals.trim_start();
            let first = rest.chars().next().ok_or("missing attribute value")?;
            if matches!(first, '\'' | '"') {
                rest = &rest[1..];
                let end = rest.find(first).ok_or("unterminated attribute value")?;
                let value = rest[..end].to_owned();
                rest = &rest[end + 1..];
                if !rest.is_empty() && !rest.starts_with(char::is_whitespace) {
                    return Err("attributes need a separating space".to_owned());
                }
                value
            } else {
                let end = rest.find(char::is_whitespace).unwrap_or(rest.len());
                let value = &rest[..end];
                if value.is_empty() || value.contains(['\'', '"', '<', '=', '`']) {
                    return Err("invalid unquoted attribute value".to_owned());
                }
                rest = &rest[end..];
                value.to_owned()
            }
        } else {
            String::new()
        };
        if attributes.insert(attribute, value).is_some() {
            return Err("duplicate attribute".to_owned());
        }
    }
}

fn document() -> Vec<LocatedNode> {
    let path = ui().join("index.html");
    let source = fs::read_to_string(&path)
        .unwrap_or_else(|error| panic!("{}:1: cannot read HTML: {error}", path.display()));
    parse(&source).unwrap_or_else(|(line, error)| panic!("{}:{line}: {error}", path.display()))
}

#[test]
fn index_html_is_the_shell() {
    let actual = document();
    let expected = parse(SHELL).expect("the shell's expected markup is valid");
    for (index, node) in actual.iter().enumerate() {
        assert_eq!(
            Some(&node.node),
            expected.get(index).map(|expected| &expected.node),
            "index.html:{}: shell element {index} changed; no inline content or handlers are allowed",
            node.line
        );
    }
    assert_eq!(
        actual.len(),
        expected.len(),
        "index.html:{}: the shell is incomplete",
        actual.last().map_or(1, |node| node.line)
    );
}

fn relative_file(value: &str) -> bool {
    !value.is_empty()
        && value
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || b"-_./".contains(&byte))
        && value
            .split('/')
            .all(|part| !part.is_empty() && part != "." && part != "..")
}

#[test]
fn every_link_is_a_listed_file() {
    let root = ui();
    let listed = listed_files();
    let regular_files = files(&root);
    for LocatedNode { node, line } in document() {
        let Node::Open(name, attributes) = node else {
            continue;
        };
        let field = match name.as_str() {
            "link" => "href",
            "script" => "src",
            _ => continue,
        };
        let value = attributes
            .get(field)
            .unwrap_or_else(|| panic!("index.html:{line}: {name} must name its local {field}"));
        if name == "link"
            && attributes.get("rel").is_some_and(|rel| rel == "icon")
            && value == "data:,"
        {
            continue;
        }
        assert!(
            relative_file(value),
            "index.html:{line}: {value:?} is not a relative UI file"
        );
        assert!(
            listed.contains(value),
            "index.html:{line}: {value} is absent from ui-files.txt"
        );
        assert!(
            regular_files.contains(&root.join(value)),
            "index.html:{line}: {value} is not a regular UI file"
        );
    }
}

#[test]
fn the_html_reader_keeps_quoted_delimiters_and_rejects_ambiguous_attributes() {
    let nodes = parse("<!-- <style> -->\n<div data-value='a>b' class = \"gdl\"></div>").unwrap();
    assert_eq!(nodes[0].line, 2);
    let Node::Open(name, attributes) = &nodes[0].node else {
        panic!("expected the div")
    };
    assert_eq!(name, "div");
    assert_eq!(attributes["data-value"], "a>b");
    for source in [
        "<div id='one' ID='two'>",
        "<div class='gdl'id='root'>",
        "<div id='open>",
        "<!-- open",
    ] {
        assert!(parse(source).is_err(), "accepted ambiguous HTML: {source}");
    }
    for path in [
        "../outside.css",
        "/styles/tokens.css",
        "https://example.invalid/a.css",
        "styles/a%2ecss",
        "styles\\a.css",
    ] {
        assert!(!relative_file(path), "accepted non-local link: {path}");
    }
}
