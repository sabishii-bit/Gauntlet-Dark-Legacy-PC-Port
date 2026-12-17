//! The bounded Added and Fixed lists read from a release's Markdown as plain text.

/// The most entries kept in either release-notes list.
pub const MAX_NOTE_ITEMS: usize = 200;

/// The most Unicode characters kept in one release-notes entry.
pub const MAX_NOTE_ITEM_CHARS: usize = 2_000;

/// The two lists a release body gives the page, without its version or publication date.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub(crate) struct ParsedNotes {
    pub added: Vec<String>,
    pub fixed: Vec<String>,
}

/// Reads only Added and Fixed bullet lists, retaining their text without interpreting markup.
pub(crate) fn parse(body: &str) -> ParsedNotes {
    let mut notes = ParsedNotes::default();
    let mut list: Option<&mut Vec<String>> = None;
    let mut item = None;
    let mut characters = 0;
    for line in body.lines() {
        if line.starts_with('#') {
            list = match line.trim_end() {
                "## Added" => Some(&mut notes.added),
                "## Fixed" => Some(&mut notes.fixed),
                _ => None,
            };
            item = None;
            continue;
        }
        let Some(list) = list.as_deref_mut() else {
            continue;
        };
        if let Some(text) = line.strip_prefix("- ") {
            item = None;
            if list.len() < MAX_NOTE_ITEMS {
                let mut entry = String::new();
                characters = 0;
                append(&mut entry, &mut characters, text.trim());
                list.push(entry);
                item = Some(list.len() - 1);
            }
        } else if line.starts_with([' ', '\t']) && !line.trim().is_empty() {
            if let Some(index) = item {
                append(&mut list[index], &mut characters, line.trim());
            }
        } else {
            item = None;
        }
    }
    notes
}

/// Joins one continued line while keeping the allocation inside the entry's character limit.
fn append(entry: &mut String, characters: &mut usize, text: &str) {
    if !entry.is_empty() && *characters < MAX_NOTE_ITEM_CHARS {
        entry.push(' ');
        *characters += 1;
    }
    for character in text.chars().take(MAX_NOTE_ITEM_CHARS - *characters) {
        entry.push(character);
        *characters += 1;
    }
}

#[cfg(test)]
mod tests {
    use std::fs;
    use std::path::Path;

    use super::{MAX_NOTE_ITEM_CHARS, MAX_NOTE_ITEMS, ParsedNotes, parse};

    #[test]
    fn a_body_without_lists_has_none() {
        for body in [
            "",
            "# Release\nAn introduction.\n- Outside either list.",
            "## Changed\n- Something changed.\n## Removed\n- Something removed.",
            "## Added\nA paragraph, not a bullet.\n## Fixed\n* Another bullet style.",
        ] {
            assert_eq!(parse(body), ParsedNotes::default(), "{body:?}");
        }
    }

    #[test]
    fn crlf_and_indented_continuations() {
        let body = concat!(
            "# Release\r\n\r\n",
            "## Added\r\n\r\n",
            "- First line\r\n",
            "  continues here.  \r\n",
            "\tAnd here.\r\n",
            "- Second item.\r\n\r\n",
            "A separate paragraph is ignored.\r\n",
            "  Its continuation is ignored too.\r\n",
            "## Fixed\r\n",
            "- A fixed thing\r\n",
            "  with its continuation.\r\n",
            "## Removed\r\n",
            "- This belongs to neither list.\r\n",
        );
        assert_eq!(
            parse(body),
            ParsedNotes {
                added: vec![
                    "First line continues here. And here.".into(),
                    "Second item.".into(),
                ],
                fixed: vec!["A fixed thing with its continuation.".into()],
            }
        );
    }

    #[test]
    fn every_heading_ends_the_previous_list_and_markup_stays_plain_text() {
        let notes = parse(concat!(
            "## Added\n- `code` and **emphasis** stay text.\n",
            "### Details\n- Not an Added item.\n",
            "## Fixed\n- <script>alert('text')</script>\n",
            "## Other\n- Not a Fixed item.\n",
            "## Added\n- Another Added item.\n",
        ));
        assert_eq!(
            notes.added,
            ["`code` and **emphasis** stay text.", "Another Added item.",]
        );
        assert_eq!(notes.fixed, ["<script>alert('text')</script>"]);
    }

    #[test]
    fn limits_cut_at_a_char_boundary() {
        let body = format!(
            "## Added\n- {}🙂x\n  discarded continuation\n## Fixed\n- {}\n  界終\n",
            "é".repeat(MAX_NOTE_ITEM_CHARS - 1),
            "a".repeat(MAX_NOTE_ITEM_CHARS - 2),
        );
        let notes = parse(&body);
        assert_eq!(notes.added[0].chars().count(), MAX_NOTE_ITEM_CHARS);
        assert!(notes.added[0].ends_with('🙂'));
        assert_eq!(notes.fixed[0].chars().count(), MAX_NOTE_ITEM_CHARS);
        assert!(notes.fixed[0].ends_with(" 界"));
    }

    #[test]
    fn each_list_keeps_its_own_item_bound_without_extending_the_last_item() {
        let mut body = String::new();
        for heading in ["Added", "Fixed"] {
            body.push_str(&format!("## {heading}\n"));
            for index in 0..=MAX_NOTE_ITEMS {
                body.push_str(&format!("- {heading} {index}\n  continued\n"));
            }
        }
        let notes = parse(&body);
        for (heading, items) in [("Added", notes.added), ("Fixed", notes.fixed)] {
            assert_eq!(items.len(), MAX_NOTE_ITEMS);
            assert_eq!(items[0], format!("{heading} 0 continued"));
            assert_eq!(
                items.last().unwrap(),
                &format!("{heading} {} continued", MAX_NOTE_ITEMS - 1)
            );
        }
    }

    #[test]
    fn every_published_changelog_parses() {
        let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../../docs/changelog");
        let mut folders = vec![root.clone()];
        let mut files = Vec::new();
        while let Some(folder) = folders.pop() {
            for entry in fs::read_dir(&folder)
                .unwrap_or_else(|error| panic!("read {}: {error}", folder.display()))
            {
                let path = entry.unwrap().path();
                if path.is_dir() {
                    folders.push(path);
                } else if path.extension().is_some_and(|extension| extension == "md") {
                    files.push(path);
                }
            }
        }
        assert!(!files.is_empty(), "no changelogs in {}", root.display());
        for file in files {
            let body = fs::read_to_string(&file).unwrap();
            let notes = parse(&body);
            assert!(
                !notes.added.is_empty() || !notes.fixed.is_empty(),
                "no release notes read from {}",
                file.display()
            );
            for list in [&notes.added, &notes.fixed] {
                assert!(list.len() <= MAX_NOTE_ITEMS, "{}", file.display());
                for item in list {
                    assert!(!item.is_empty(), "{}", file.display());
                    assert!(
                        item.chars().count() <= MAX_NOTE_ITEM_CHARS,
                        "{}",
                        file.display()
                    );
                    assert!(!item.contains(['\r', '\n']), "{}", file.display());
                }
            }
        }
    }
}
