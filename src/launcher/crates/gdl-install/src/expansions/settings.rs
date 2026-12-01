//! What a change to an expansion, and its plan, ask of the world beyond the folder, gathered so
//! that their tests can stand in for each: the trust the player's dump is held to, the measure of
//! a volume's room, the layout of the trees a change writes and, on Unix, the device a path lies
//! on.

#[cfg(unix)]
use std::io;
#[cfg(unix)]
use std::path::Path;

use gdl_extract::Trust;

use super::receipt::EXPANSION_LAYOUT;
use crate::destination::FolderChecks;

/// What a change to an expansion, and its plan, ask of the world beyond the folder.
pub(crate) struct ExpansionSettings<'a> {
    /// What the player's dump is held to: the cartridge's digest, the disc's identity and the
    /// fingerprints of its files.
    pub(crate) trust: Trust,
    /// What judging a folder asks of the system, of which a change reads the measure of the room
    /// on the volume of the launcher's state.
    pub(crate) folders: &'a FolderChecks<'a>,
    /// The layout of the trees the change writes, which a tree of an earlier one is refreshed to.
    pub(crate) layout: u64,
    /// The device a path lies on, as the system tells it, following a link.
    #[cfg(unix)]
    pub(crate) device_of: &'a dyn Fn(&Path) -> io::Result<u64>,
}

impl ExpansionSettings<'static> {
    /// What the launcher asks: the trust of the dumps a player's installation is held to, the
    /// system's measure of a volume, the current layout and the system's devices.
    pub(crate) fn shipped() -> ExpansionSettings<'static> {
        ExpansionSettings {
            trust: Trust::shipped(),
            folders: &FolderChecks::SHIPPED,
            layout: EXPANSION_LAYOUT,
            #[cfg(unix)]
            device_of: &device_of,
        }
    }
}

/// The device the entry at `path` lies on, following a link.
#[cfg(unix)]
fn device_of(path: &Path) -> io::Result<u64> {
    use std::os::unix::fs::MetadataExt;
    std::fs::metadata(path).map(|metadata| metadata.dev())
}

#[cfg(test)]
mod tests {
    use super::ExpansionSettings;
    use crate::expansions::EXPANSION_LAYOUT;
    #[cfg(not(feature = "test-hooks"))]
    use crate::expansions::tests::test_trust;

    #[cfg(not(feature = "test-hooks"))]
    #[test]
    fn the_shipped_trust_is_the_builds() {
        // A player's build holds the dumps to the cartridge and the disc a player owns, never to
        // the tests' own.
        let shipped = ExpansionSettings::shipped();
        assert_eq!(shipped.trust, gdl_extract::Trust::shipped());
        let test = test_trust();
        assert_ne!(shipped.trust.n64_canonical_sha1, test.n64_canonical_sha1);
    }

    #[test]
    fn the_shipped_layout_is_the_current_one() {
        assert_eq!(ExpansionSettings::shipped().layout, EXPANSION_LAYOUT);
    }

    #[cfg(unix)]
    #[test]
    fn a_device_is_the_systems() {
        use std::os::unix::fs::MetadataExt;

        let dir = tempfile::tempdir().unwrap();
        let shipped = ExpansionSettings::shipped();
        let device = (shipped.device_of)(dir.path()).unwrap();
        assert_eq!(device, std::fs::metadata(dir.path()).unwrap().dev());
        let missing = (shipped.device_of)(&dir.path().join("missing")).unwrap_err();
        assert_eq!(missing.kind(), std::io::ErrorKind::NotFound);
    }
}
