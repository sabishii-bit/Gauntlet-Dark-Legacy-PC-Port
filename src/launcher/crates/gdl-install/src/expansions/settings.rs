//! What a change to an expansion, and its plan, ask of the world beyond the folder, gathered so
//! that their tests can stand in for each: the trust the player's dump is held to, the measure of
//! a volume's room, the layout of the trees a change writes and, on Unix, the device a path lies
//! on; and for the change itself the named points where a test may stop it, the closed-game
//! probe, the clock its receipt is written by, how often a hold looks again, every move it makes,
//! and what the recovery it runs first asks.

use std::io;
use std::path::Path;
use std::time::{Duration, SystemTime};

use gdl_extract::Trust;
use gdl_files::{rename_noreplace, replace};

use super::receipt::EXPANSION_LAYOUT;
use crate::destination::FolderChecks;
use crate::faults::{FaultPoints, shipped_faults};
use crate::hold::HOLD_POLL;
use crate::probe::{GameUseError, require_game_closed};
use crate::update::UpdateSettings;

/// Moves a name to another place, as the setting that holds it says.
pub(crate) type MoveFn<'a> = dyn Fn(&Path, &Path) -> io::Result<()> + 'a;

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
    /// Where the change passes its fault points.
    pub(crate) faults: &'a dyn FaultPoints,
    /// How the game is found closed, as [`require_game_closed`] finds it.
    pub(crate) game_closed: &'a dyn Fn(&Path) -> Result<(), GameUseError>,
    /// What time it is, for the receipt the change writes.
    pub(crate) clock: &'a dyn Fn() -> SystemTime,
    /// How often a hold looks again whether what holds the change has ended.
    pub(crate) hold_poll: Duration,
    /// How each name the change moves is moved, never over what is there, as
    /// [`rename_noreplace`] moves it.
    pub(crate) rename: &'a MoveFn<'a>,
    /// How a receipt a check or a forget writes is moved over the one that stands, as
    /// [`replace`] moves it.
    pub(crate) replace: &'a MoveFn<'a>,
    /// What the recovery the change runs first, of whatever jobs were left in the folder, asks.
    pub(crate) recovery: UpdateSettings<'a>,
}

impl ExpansionSettings<'static> {
    /// What the launcher asks: the trust of the dumps a player's installation is held to, the
    /// system's measure of a volume, the current layout and the system's devices; no faults but,
    /// in a build with the test hooks, the pass the environment names; the game's own closed-game
    /// probe, the system's clock, holds that look again every [`HOLD_POLL`], moves that never
    /// replace what is there but for a receipt's, which replaces the one that stands, and for the
    /// recovery what the launcher's own recovery asks.
    pub(crate) fn shipped() -> ExpansionSettings<'static> {
        ExpansionSettings {
            trust: Trust::shipped(),
            folders: &FolderChecks::SHIPPED,
            layout: EXPANSION_LAYOUT,
            #[cfg(unix)]
            device_of: &device_of,
            faults: shipped_faults(),
            game_closed: &require_game_closed,
            clock: &SystemTime::now,
            hold_poll: HOLD_POLL,
            rename: &rename_noreplace,
            replace: &replace,
            recovery: UpdateSettings::shipped(),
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
    use std::time::{Duration, SystemTime};

    use super::ExpansionSettings;
    use crate::expansions::EXPANSION_LAYOUT;
    #[cfg(not(feature = "test-hooks"))]
    use crate::expansions::tests::test_trust;
    use crate::hold::HOLD_POLL;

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

    #[test]
    fn a_change_asks_the_systems_clock_and_holds_as_every_job_holds() {
        let shipped = ExpansionSettings::shipped();
        let before = SystemTime::now();
        let now = (shipped.clock)();
        let after = SystemTime::now();
        assert!(before <= now && now <= after, "{now:?}");
        assert_eq!(shipped.hold_poll, HOLD_POLL);
        assert_eq!(shipped.recovery.hold_poll, HOLD_POLL);
        assert!(HOLD_POLL > Duration::ZERO);
    }

    #[test]
    fn a_shipped_move_never_replaces_what_is_there() {
        let dir = tempfile::tempdir().unwrap();
        let from = dir.path().join("from");
        let to = dir.path().join("to");
        std::fs::write(&from, b"moved").unwrap();
        std::fs::write(&to, b"kept").unwrap();
        let shipped = ExpansionSettings::shipped();
        let refused = (shipped.rename)(&from, &to).unwrap_err();
        assert_eq!(refused.kind(), std::io::ErrorKind::AlreadyExists);
        assert_eq!(std::fs::read(&to).unwrap(), b"kept");
        std::fs::remove_file(&to).unwrap();
        (shipped.rename)(&from, &to).unwrap();
        assert_eq!(std::fs::read(&to).unwrap(), b"moved");
        assert!(!from.exists());
    }

    #[test]
    fn a_shipped_replace_puts_the_new_over_the_old() {
        let dir = tempfile::tempdir().unwrap();
        let from = dir.path().join("from");
        let to = dir.path().join("to");
        std::fs::write(&from, b"new").unwrap();
        std::fs::write(&to, b"old").unwrap();
        let shipped = ExpansionSettings::shipped();
        (shipped.replace)(&from, &to).unwrap();
        assert_eq!(std::fs::read(&to).unwrap(), b"new");
        assert!(!from.exists());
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
