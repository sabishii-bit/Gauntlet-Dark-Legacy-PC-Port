//! Holds the paper's geometry and references to the embedded art.

use super::{art_manifest, files, listed_files, stylesheet, stylesheets, ui};
use std::collections::BTreeSet;

#[test]
fn no_rune_ships() {
    let folder = ui();
    for path in files(&folder) {
        let relative = path.strip_prefix(&folder).expect("a UI file is below ui/");
        assert!(
            !relative.to_string_lossy().to_lowercase().contains("rune"),
            "{}:1: excluded art must not ship",
            path.display()
        );
    }
    for (line, path) in include_str!("../../ui-files.txt").lines().enumerate() {
        assert!(
            !path.to_lowercase().contains("rune"),
            "ui-files.txt:{}: excluded art must not be listed",
            line + 1
        );
    }
}

/// Extracts URL arguments, refusing image syntax with implicit string resources.
fn urls(value: &str) -> Result<Vec<String>, &'static str> {
    let mut urls = Vec::new();
    let mut chars = value.chars().peekable();
    let mut word = String::new();
    while let Some(character) = chars.next() {
        if character == '\'' || character == '"' {
            let quote = character;
            loop {
                match chars.next() {
                    Some('\\') => {
                        chars.next().ok_or("unfinished CSS escape")?;
                    }
                    Some(character) if character == quote => break,
                    Some(_) => (),
                    None => return Err("unfinished CSS string"),
                }
            }
            word.clear();
        } else if character.is_ascii_alphanumeric() || matches!(character, '-' | '_') {
            word.push(character);
        } else if character == '('
            && (word.eq_ignore_ascii_case("image-set")
                || word.eq_ignore_ascii_case("-webkit-image-set"))
        {
            return Err("image-set sources are not supported; use explicit url() resources");
        } else if character == '(' && word.eq_ignore_ascii_case("url") {
            let mut argument = String::new();
            let mut quote = None;
            loop {
                match chars.next() {
                    Some('\\') => return Err("escaped URL text is not permitted"),
                    Some(character) if quote == Some(character) => {
                        quote = None;
                        argument.push(character);
                    }
                    Some(character @ ('\'' | '"')) if quote.is_none() => {
                        quote = Some(character);
                        argument.push(character);
                    }
                    Some(')') if quote.is_none() => break,
                    Some(character) => argument.push(character),
                    None => return Err("unfinished CSS URL"),
                }
            }
            let argument = argument.trim();
            let argument = if argument.starts_with(['\'', '"']) {
                let quote = argument.chars().next().unwrap();
                argument
                    .strip_prefix(quote)
                    .and_then(|text| text.strip_suffix(quote))
                    .ok_or("malformed quoted CSS URL")?
            } else {
                argument
            };
            urls.push(argument.to_owned());
            word.clear();
        } else {
            word.clear();
        }
    }
    Ok(urls)
}

/// URL paths resolve from styles/, never from the process's working directory.
fn relative_file(url: &str) -> Option<String> {
    if url.is_empty()
        || url.starts_with('/')
        || url.contains([':', '\\', '?', '#', '%'])
        || url.chars().any(char::is_whitespace)
    {
        return None;
    }
    let mut parts = vec!["styles"];
    for part in url.split('/') {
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

fn referenced_files() -> BTreeSet<String> {
    let listed = listed_files();
    let mut referenced = BTreeSet::new();
    for sheet in stylesheets() {
        for rule in sheet.rules {
            for declaration in rule.declarations {
                let found = urls(&declaration.value).unwrap_or_else(|error| {
                    panic!("{}:{}: {error}", sheet.path.display(), declaration.line)
                });
                for url in found {
                    let relative = relative_file(&url).unwrap_or_else(|| {
                        panic!(
                            "{}:{}: URL must be a local relative file: {url}",
                            sheet.path.display(),
                            declaration.line
                        )
                    });
                    assert!(
                        listed.contains(&relative),
                        "{}:{}: URL is not listed: {url}",
                        sheet.path.display(),
                        declaration.line
                    );
                    let path = ui().join(&relative);
                    assert_eq!(
                        files(&path),
                        std::slice::from_ref(&path),
                        "{}:{}: URL must name one regular file: {url}",
                        sheet.path.display(),
                        declaration.line
                    );
                    referenced.insert(relative);
                }
            }
        }
    }
    referenced
}

#[test]
fn every_url_in_a_stylesheet_is_a_ui_file() {
    assert!(
        !referenced_files().is_empty(),
        "styles:1: expected embedded art and font URLs"
    );
}

#[test]
fn every_art_file_is_drawn_by_a_stylesheet() {
    let referenced = referenced_files();
    for path in files(&ui().join("art")) {
        let relative = format!("art/{}", path.file_name().unwrap().to_str().unwrap());
        assert!(
            referenced.contains(&relative),
            "{}:1: art has no stylesheet reference",
            path.display()
        );
    }
}

#[test]
fn the_outline_is_the_published_polygon() {
    let sheet = stylesheet("outline.css");
    assert_eq!(
        sheet.rules.len(),
        1,
        "{}:1: expected one sheet outline",
        sheet.path.display()
    );
    assert_eq!(
        sheet.rules[0].declarations.len(),
        1,
        "{}:1: only the clip belongs in the outline",
        sheet.path.display()
    );
    let manifest = art_manifest();
    let polygon = manifest["clipPolygon"]
        .as_str()
        .expect("scripts/assets/launcher_art.json:1: missing clip polygon");
    assert_eq!(
        polygon.split(',').count(),
        433,
        "scripts/assets/launcher_art.json:1: expected 433 outline points"
    );
    // A dialog's veil over the sheet takes the same outline, so it dims nothing beyond the paper.
    assert_eq!(
        sheet.rules[0].selector,
        ".gdl-sheet, .gdl-veil",
        "{}:{}: the outline clips the sheet and its veil alone",
        sheet.path.display(),
        sheet.rules[0].line
    );
    let declaration = sheet.declaration(".gdl-sheet, .gdl-veil", "clip-path");
    assert_eq!(
        declaration.value,
        format!("polygon({polygon})"),
        "{}:{}: outline differs from the published art",
        sheet.path.display(),
        declaration.line
    );
}

#[test]
fn stylesheet_urls_ignore_strings_and_refuse_escaping_the_page() {
    assert_eq!(
        urls("url(../art/sheet-w1.jpg), URL('../art/roll.webp'), url(\"../art/lip.webp\")")
            .unwrap(),
        ["../art/sheet-w1.jpg", "../art/roll.webp", "../art/lip.webp"]
    );
    assert!(
        urls("\"url(https://example.invalid/image)\"")
            .unwrap()
            .is_empty()
    );
    assert_eq!(
        relative_file("../art/roll.webp"),
        Some("art/roll.webp".to_owned())
    );
    for url in [
        "../../outside.jpg",
        "data:image/png,none",
        "https://example.invalid/a",
        "//example.invalid/a",
        "/art/a",
        "..\\art\\a",
        "../art/%61",
        "../art/a?x",
        "../art/a#x",
    ] {
        assert_eq!(relative_file(url), None, "accepted nonlocal URL: {url}");
    }
    assert!(urls(r"url(\61 rt/roll.webp)").is_err());
}

#[test]
fn stylesheet_resources_refuse_implicit_image_set_sources() {
    for function in ["image-set", "-webkit-image-set", "IMAGE-SET"] {
        for quote in ['\'', '"'] {
            for source in [
                "../art/missing.webp",
                "../unlisted.webp",
                "https://example.invalid/image.webp",
                "//example.invalid/image.webp",
                "../art/roll.webp",
            ] {
                let source = format!(
                    ".gdl-sheet {{ background-image: {function}({quote}{source}{quote} 1x); }}"
                );
                let rules = super::read_css(&source).unwrap();
                assert!(
                    urls(&rules[0].declarations[0].value).is_err(),
                    "accepted unsupported image source: {source}"
                );
            }
        }
    }
    assert!(urls("\"image-set('ordinary text')\"").unwrap().is_empty());
}
