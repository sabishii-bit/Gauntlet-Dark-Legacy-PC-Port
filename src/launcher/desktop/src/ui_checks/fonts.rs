//! Keeps the embedded typefaces and their terms unmodified.

use super::{files, ui};
use sha2::{Digest, Sha256};
use std::fmt::Write;
use std::fs;

/// Unmodified font and notice bytes preserve the typefaces' identity and terms.
const PUBLISHED_FILES: [(&str, usize, &str); 6] = [
    (
        "AlmendraSC-Regular.ttf",
        35_988,
        "dca733b5b03e4ea52c666365777c8f6b360d55de04efc9d834cf9f82b68308be",
    ),
    (
        "AuntJudy.ttf",
        16_932,
        "437da01ccd1901650a2d36d85ddab76f2e6c6c996da66bf0aa23656d49c03b89",
    ),
    (
        "MedievalSharp.ttf",
        148_712,
        "74cb2e6738bd7703adf120802f68fba0c9ddb9147a08e6847f1005b1e55df5a5",
    ),
    (
        "NOTICE-AuntJudy.txt",
        705,
        "deec765d21d74e4c13ff4df7f7a6f8a03ce0f0ef6e15e3e3099f51abeef62831",
    ),
    (
        "OFL-AlmendraSC-Regular.txt",
        4_400,
        "b7eae5e3c3447f70caa14e0c43f5e0d953f54ee59df406f6362863bcee1a0a95",
    ),
    (
        "OFL-MedievalSharp.txt",
        4_276,
        "45b1f44d2cb859ea4b7be2f322c57b8ff7be55075c336744e62b5550cd0a97eb",
    ),
];

#[test]
fn every_font_has_its_licence() {
    let found = files(&ui().join("fonts"));
    for font in found
        .iter()
        .filter(|path| path.extension().is_some_and(|ext| ext == "ttf"))
    {
        let stem = font
            .file_stem()
            .and_then(|stem| stem.to_str())
            .unwrap_or_else(|| panic!("{}:1: a font name must be UTF-8", font.display()));
        assert!(
            ["OFL", "NOTICE"].iter().any(|prefix| {
                found.contains(&font.with_file_name(format!("{prefix}-{stem}.txt")))
            }),
            "{}:1: missing OFL-{stem}.txt or NOTICE-{stem}.txt",
            font.display()
        );
    }
}

#[test]
fn the_fonts_and_their_licences_are_the_published_files() {
    let folder = ui().join("fonts");
    let expected = PUBLISHED_FILES.map(|(name, _, _)| folder.join(name));
    assert_eq!(
        files(&folder),
        expected,
        "{}:1: every font and licence must have a recorded hash",
        folder.display()
    );
    for (name, size, hash) in PUBLISHED_FILES {
        let path = folder.join(name);
        let bytes = fs::read(&path)
            .unwrap_or_else(|error| panic!("{}:1: cannot read file: {error}", path.display()));
        assert_eq!(bytes.len(), size, "{}:1: file size changed", path.display());
        let mut actual = String::new();
        for byte in Sha256::digest(&bytes) {
            write!(actual, "{byte:02x}").expect("writing to a String cannot fail");
        }
        assert_eq!(actual, hash, "{}:1: file bytes changed", path.display());
    }
}
