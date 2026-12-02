//! What a change to an expansion, and its plan, ask of the world beyond the folder, gathered so
//! that their tests can stand in for each: the trust the player's dump is held to, the measure of
//! a volume's room, the layout of the trees a change writes and, on Unix, the device a path lies
//! on; and for the change itself the named points where a test may stop it, the closed-game
//! probe, the clock its receipt is written by, how often a hold looks again, every move it makes,
//! every folder it syncs, and what the recovery it runs first asks. A build with the test hooks
//! holds the dumps to the tests' own alone, so that a rehearsal of the built program installs an
//! expansion from a dump the tests build, and from no dump a player owns.

use std::io;
use std::path::Path;
#[cfg(any(test, feature = "test-hooks"))]
use std::sync::OnceLock;
use std::time::{Duration, SystemTime};

#[cfg(any(test, feature = "test-hooks"))]
use gdl_extract::Fingerprints;
use gdl_extract::Trust;
use gdl_files::{rename_noreplace, replace};
#[cfg(any(test, feature = "test-hooks"))]
use gdl_media::{N64Rom, SourceName, US_DISC};

use super::ExpansionError;
use super::receipt::EXPANSION_LAYOUT;
use crate::destination::FolderChecks;
use crate::faults::{FaultPoints, shipped_faults};
use crate::hold::HOLD_POLL;
use crate::probe::{GameUseError, require_game_closed};
use crate::update::UpdateSettings;

/// Moves a name to another place, as the setting that holds it says.
pub(crate) type MoveFn<'a> = dyn Fn(&Path, &Path) -> io::Result<()> + 'a;

/// The fingerprints of the files of the tests' full disc set, which a build with the test hooks,
/// and every test that means the tests' own dumps, holds a disc's files to.
#[cfg(any(test, feature = "test-hooks"))]
const TEST_DISC_FINGERPRINTS: &str = include_str!(concat!(
    env!("CARGO_MANIFEST_DIR"),
    "/../../../../tests/scripts/data/legends/dreamcast-full-fingerprints.json"
));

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
    /// What the recovery the change runs first, of whatever jobs were left in the folder, asks;
    /// its sync of a folder is the change's own too, as [`sync_folder`](Self::sync_folder) says.
    pub(crate) recovery: UpdateSettings<'a>,
}

impl ExpansionSettings<'_> {
    /// Puts the names the folder `folder` holds on disk, as the recovery's settings sync a folder:
    /// how a change syncs the folder above one it made, before a journal names that one and before
    /// anything is moved into it, since a rename puts on disk only the folders it changes.
    pub(crate) fn sync_folder(&self, folder: &Path) -> Result<(), ExpansionError> {
        (self.recovery.sync_folder)(folder).map_err(ExpansionError::files)
    }
}

impl ExpansionSettings<'static> {
    /// What the launcher asks: the trust of the dumps a player's installation is held to, or in a
    /// build with the test hooks the tests' own dumps' alone; the system's measure of a volume, the
    /// current layout and the system's devices; no faults but, in a build with the test hooks, the
    /// pass the environment names; the game's own closed-game probe, the system's clock, holds
    /// that look again every [`HOLD_POLL`], moves that never replace what is there but for a
    /// receipt's, which replaces the one that stands, and for the recovery what the launcher's own
    /// recovery asks.
    pub(crate) fn shipped() -> ExpansionSettings<'static> {
        ExpansionSettings {
            trust: shipped_trust(),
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

/// The trust the launcher's own settings hold the player's dumps to: the one a player's
/// installation is held to, and in a build with the test hooks [`test_dumps_trust`] instead.
fn shipped_trust() -> Trust {
    #[cfg(feature = "test-hooks")]
    {
        test_dumps_trust()
    }
    #[cfg(not(feature = "test-hooks"))]
    {
        Trust::shipped()
    }
}

/// What a build with the test hooks holds the dumps to, and every test that means the tests' own
/// dumps: the fixtures' expansion ROM by its own SHA-1, and the fixtures' full disc set by the
/// identity of the disc the expansion is installed from and [`TEST_DISC_FINGERPRINTS`]; never a
/// cartridge or a disc a player owns. Made once, as the ROM is built and the fingerprints read.
#[cfg(any(test, feature = "test-hooks"))]
pub(crate) fn test_dumps_trust() -> Trust {
    static TRUST: OnceLock<Trust> = OnceLock::new();
    TRUST
        .get_or_init(|| {
            let rom = gdl_fixtures::expansion_rom().bytes;
            let rom = N64Rom::from_bytes(SourceName::from_units(Vec::new()), rom)
                .expect("the expansion ROM is a ROM");
            let fingerprints = Fingerprints::parse(TEST_DISC_FINGERPRINTS)
                .expect("the test disc's fingerprints are well formed");
            Trust {
                n64_canonical_sha1: rom.canonical_sha1(),
                disc: US_DISC,
                fingerprints: Some(fingerprints),
            }
        })
        .clone()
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

    use gdl_extract::Trust;
    use gdl_fixtures::{expansion_rom, set_game_code};
    use gdl_media::{DumpRefusal, N64Rom, SourceName, Verdict, n64_verdict};

    use super::ExpansionSettings;
    use crate::expansions::EXPANSION_LAYOUT;
    use crate::expansions::tests::test_trust;
    use crate::hold::HOLD_POLL;

    /// How the N64 ROM `bytes` stands against the cartridge `trust` holds a dump to.
    fn n64_held(bytes: Vec<u8>, trust: &Trust) -> Verdict {
        let rom = N64Rom::from_bytes(SourceName::from_units(Vec::new()), bytes).unwrap();
        n64_verdict(
            &rom.header(),
            rom.canonical_sha1(),
            trust.n64_canonical_sha1,
        )
    }

    #[test]
    fn the_shipped_trust_is_the_builds() {
        let shipped = ExpansionSettings::shipped().trust;
        let test = test_trust();
        let mut coded = expansion_rom().bytes;
        set_game_code(&mut coded, *b"NGXE");
        // The tests' ROM given the US cartridge's game code is never the cartridge itself.
        assert_eq!(
            n64_held(coded, &shipped),
            Verdict::Refused(DumpRefusal::HashMismatch)
        );
        #[cfg(not(feature = "test-hooks"))]
        {
            // A player's build holds the dumps to the cartridge and the disc a player owns, never
            // to the tests' own.
            assert_eq!(shipped, Trust::shipped());
            assert_ne!(shipped.n64_canonical_sha1, test.n64_canonical_sha1);
            assert_ne!(shipped.fingerprints, test.fingerprints);
            assert_eq!(
                n64_held(expansion_rom().bytes, &shipped),
                Verdict::Refused(DumpRefusal::OtherGame)
            );
        }
        #[cfg(feature = "test-hooks")]
        {
            // A build with the test hooks holds them to the tests' own alone: the ROM and the disc
            // set every install test installs, and never the cartridge or the disc a player owns.
            assert_eq!(shipped, test);
            let player = Trust::shipped();
            assert_ne!(shipped.n64_canonical_sha1, player.n64_canonical_sha1);
            assert_ne!(shipped.fingerprints, player.fingerprints);
            assert_eq!(
                n64_held(expansion_rom().bytes, &shipped),
                Verdict::Supported
            );
            // Made once, it is the same trust at every ask.
            assert_eq!(ExpansionSettings::shipped().trust, shipped);
        }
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
