//! Keeps the excluded ornament out of the embedded page.

use super::{files, ui};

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
