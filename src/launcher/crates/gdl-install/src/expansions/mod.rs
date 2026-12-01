//! The Legends expansions in an installation the launcher made, installed from the player's own
//! dumps. Under each expansion's folder the launcher owns only the expansion's tree, on or off,
//! and the tree's receipt beside it, and leaves every other name there as it stands. Every change
//! is staged in the launcher's state folder under a journal and moved into place by rename.

mod guard;
mod install;
mod journal;
mod judge;
mod look;
mod names;
mod plan;
mod receipt;
mod settings;
mod stage;
mod status;
mod swap;

use std::io;
use std::path::{Path, PathBuf};

use gdl_extract::{Expansion, ExtractError, VerifyError};
use gdl_files::{FilesError, MAX_INSTALL_ROOT_UTF16};
use gdl_media::{Console, DumpRefusal, MediaError};

pub use guard::PlayerFiles;
pub use install::{install, repair};
pub use journal::{ExpansionChange, ExpansionPhase};
pub use look::{TreeSize, tree_size};
pub use names::{
    DREAMCAST_JOURNAL, DREAMCAST_RETIRED_PREFIX, DREAMCAST_STAGING_PREFIX, EXPANSION_RECEIPT,
    EXTRACTED, EXTRACTED_OFF, N64_JOURNAL, N64_RETIRED_PREFIX, N64_STAGING_PREFIX, OWNED_NAMES,
    TreeName, journal_name, retired_prefix, staging_prefix,
};
pub use plan::{ExpansionPlan, PlannedChange, SpaceRule, plan};
pub use receipt::{
    CartridgeSource, DiscSource, EXPANSION_LAYOUT, EXPANSION_RECEIPT_SCHEMA, ExpansionReceipt,
    ExpansionSource, MAX_EXPANSION_RECEIPT_LEN, MAX_SOURCE_TRACKS, NewerPart, ReceiptProblem,
    ReceiptRead, VerifiedBy,
};
pub use status::{ExpansionState, ExpansionStatus, StatusReason, status};

use crate::catalog::UsedCopy;
use crate::folder::LockError;
use crate::install::Changes;
use crate::probe::GameUseError;
use crate::recover::RecoverError;

/// How a refusal names the console of a dump whose content tells none.
const NO_CONSOLE: &str = "no console the launcher knows";

/// A change to an expansion that did not happen, and what it left in the folder.
#[derive(Debug, thiserror::Error)]
#[error("{error}")]
pub struct ExpansionFailure {
    /// Why it did not happen.
    pub error: ExpansionError,
    /// What it left in the folder.
    pub changes: Changes,
}

/// An expansion's tree put in place from the player's dump, with its receipt beside it.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ExpansionInstalled {
    /// The expansion.
    pub expansion: Expansion,
    /// The change the expansion's folder called for.
    pub change: PlannedChange,
    /// The tree put in place: on, or off where a tree that was off was repaired.
    pub tree: TreeName,
    /// The receipt written beside it.
    pub receipt: ExpansionReceipt,
    /// What the player should be told of a change that stands, in the order it came.
    pub notices: Vec<ExpansionNotice>,
}

/// What went wrong in a change to an expansion that stands, or what the player should know of it,
/// as technical detail for logs. What a player reads is chosen from it elsewhere.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum ExpansionNotice {
    /// The change stands, but its cleanup stopped part-way; its journal is kept for the next
    /// start to finish it.
    CleanupLeft {
        /// What stopped it.
        detail: Box<str>,
    },
    /// The change stands, but the game would use another copy of the expansion's maps first.
    Shadowed(UsedCopy),
}

/// Why an expansion's interrupted change was left as it stood, for that expansion alone: the
/// base game, its updates and the other expansion go on beside it.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ExpansionRefusal {
    /// The change's journal cannot be read.
    JournalUnreadable,
    /// A name the journal lists stands in both its places, or in neither.
    Inconsistent,
    /// A move or a removal was refused because another program holds a file in the expansion's
    /// folder, or the folder refuses the change.
    InUse,
    /// A link was met, or the system refused a move or a removal for another reason.
    Failed,
}

impl ExpansionRefusal {
    /// Every refusal.
    pub const ALL: [ExpansionRefusal; 4] = [
        ExpansionRefusal::JournalUnreadable,
        ExpansionRefusal::Inconsistent,
        ExpansionRefusal::InUse,
        ExpansionRefusal::Failed,
    ];

    /// The refusal's stable machine name, in camelCase, for reports and logs.
    pub fn rule(self) -> &'static str {
        match self {
            ExpansionRefusal::JournalUnreadable => "journalUnreadable",
            ExpansionRefusal::Inconsistent => "inconsistent",
            ExpansionRefusal::InUse => "inUse",
            ExpansionRefusal::Failed => "failed",
        }
    }
}

/// Why a change to an expansion, or its plan, was refused or failed, as technical detail for logs.
/// What a player reads is chosen from it elsewhere.
#[derive(Debug, thiserror::Error)]
pub enum ExpansionError {
    /// The installation's lock was refused, for another reason than another job's hold, which is
    /// waited out.
    #[error(transparent)]
    Lock(LockError),
    /// Whether the game runs from the installation could not be told.
    #[error(transparent)]
    Game(GameUseError),
    /// The change was asked to stop before it changed anything.
    #[error("The expansion change was cancelled; nothing was changed")]
    Cancelled,
    /// What jobs left in the folder could not be recovered first, so the change changes nothing.
    #[error(transparent)]
    Recover(RecoverError),
    /// The expansion's own interrupted change was left as it stood, so its changes and plans
    /// refuse until it is dealt with.
    #[error("This expansion's interrupted change was left as it stood: {detail}")]
    Left {
        /// Why it was left.
        refusal: ExpansionRefusal,
        /// What stopped it, with the journal's path.
        detail: Box<str>,
    },
    /// The folder holds no installation the launcher made and may change: none at all, an alpha
    /// installation, or one whose receipt and files disagree.
    #[error("No launcher-made installation stands in this folder: {detail}")]
    Base {
        /// The state the folder was found in, and the refusal that decided it.
        detail: Box<str>,
    },
    /// A later launcher's receipt or journal stands in the installation.
    #[error("A later launcher's state stands in this installation; this launcher changes nothing")]
    NewerLauncher,
    /// The launcher file that runs is older than the installed release.
    #[error("This launcher file ({running}) is older than the installation ({installed})")]
    OlderLauncher {
        /// The running launcher's version.
        running: Box<str>,
        /// The installed release's version.
        installed: Box<str>,
    },
    /// A later launcher wrote the expansion's receipt, or its tree is of a later layout.
    #[error("A later launcher wrote this expansion's receipt; this launcher changes nothing")]
    NewerReceipt,
    /// The installation's path is longer than the game reaches files below.
    #[error(
        "The installation's path is {units} UTF-16 units long, more than the \
         {MAX_INSTALL_ROOT_UTF16} the game reaches files below"
    )]
    TooLong {
        /// Its length.
        units: usize,
    },
    /// A link stands at the expansion's folder or at a name the launcher owns in it.
    #[error("The expansion's folder holds a link or a junction: {}", .path.display())]
    Links {
        /// The link.
        path: PathBuf,
    },
    /// A name the launcher owns stands in the expansion's folder, where an install makes it.
    #[error("The expansion is installed in this folder already")]
    Present,
    /// Nothing of the expansion's stands for the change to act on.
    #[error("The expansion is not installed in this folder")]
    Absent,
    /// What stands at the expansion's folder, or at a name the launcher owns in it, is not what
    /// the launcher writes there, or is a tree it wrote no receipt for.
    #[error("The launcher did not write this expansion's tree; adopt or replace it first")]
    Foreign,
    /// Both trees stand, on and off.
    #[error("Both {EXTRACTED} and {EXTRACTED_OFF} stand; keep one first")]
    Conflict,
    /// The receipt cannot be read, where the change needs it.
    #[error("The expansion's receipt cannot be read: {detail}")]
    ReceiptUnreadable {
        /// The receipt's path and what is wrong with it.
        detail: Box<str>,
    },
    /// What the player keeps lies inside what the change would move, or where it lies cannot be
    /// told.
    #[error("{}: {}", .what.told(), .path.display())]
    PlayerFilesInside {
        /// What it is.
        what: PlayerFiles,
        /// Where it lies, or the settings that could not be read.
        path: PathBuf,
    },
    /// The expansion's folder, or the installation's, lies on another device than the launcher's
    /// state, where no rename reaches.
    #[error(
        "The expansion's folder lies on another volume or mount than the launcher's state: {}",
        .path.display()
    )]
    OtherVolume {
        /// The folder.
        path: PathBuf,
    },
    /// The dump could not be read or identified, or breaks a rule of its format. A stop the job
    /// asked for is [`ExpansionError::Cancelled`].
    #[error(transparent)]
    Dump(MediaError),
    /// The dump is for another console than the expansion is extracted from.
    #[error(
        "The dump is for {}, not for this expansion",
        .found.map_or(NO_CONSOLE, Console::as_str)
    )]
    WrongSlot {
        /// The console the dump's content tells, if any.
        found: Option<Console>,
    },
    /// The dump comes in a container the launcher does not read, or is nothing it knows.
    #[error("The dump is refused: {}", .refusal.as_str())]
    Refused {
        /// What identifying it found.
        refusal: DumpRefusal,
    },
    /// The check or the extraction refused the dump or failed. A stop the job asked for is
    /// [`ExpansionError::Cancelled`].
    #[error(transparent)]
    Extract(ExtractError),
    /// The tree could not be checked.
    #[error(transparent)]
    Verify(VerifyError),
    /// The tree does not match its manifests.
    #[error("The tree does not match its manifests: {damage} problems")]
    Damaged {
        /// How many problems the check found.
        damage: usize,
    },
    /// The volume of the launcher's state has too little room for the new tree.
    #[error(
        "Not enough free disk space for the expansion: {needed} bytes needed, {available} \
         available"
    )]
    Space {
        /// The bytes the change needs.
        needed: u64,
        /// The bytes the volume has for this process.
        available: u64,
    },
    /// The volume has too little room for the new tree beside the old, but would have once the
    /// old was removed.
    #[error(
        "Not enough free disk space to repair beside the old tree: {needed} bytes needed, \
         {available} available, {freed} more once it is removed"
    )]
    SpaceForRepair {
        /// The bytes the change needs.
        needed: u64,
        /// The bytes the volume has for this process.
        available: u64,
        /// The bytes the old tree holds.
        freed: u64,
    },
    /// Another program holds a file in the expansion's folder, or the folder refuses the change.
    #[error(
        "Another program holds a file in the expansion's folder, or the folder refuses the \
         change: {}",
        .path.display()
    )]
    InUse {
        /// What could not be moved or removed.
        path: PathBuf,
    },
    /// What the expansion's journal records does not match what the folder holds.
    #[error("The interrupted expansion change cannot be finished or taken back: {detail}")]
    Inconsistent {
        /// What does not match.
        detail: Box<str>,
    },
    /// A file operation in the folder failed.
    #[error(transparent)]
    Files(FilesError),
    /// The system refused to look at, list or change `path`.
    #[error("{}: {source}", .path.display())]
    Io {
        /// What was looked at, listed or changed.
        path: PathBuf,
        /// What the system answered.
        #[source]
        source: io::Error,
    },
}

impl ExpansionError {
    /// The failure's stable machine name, in camelCase, for reports and logs: the lock's, the
    /// game's, the recovery's, the reader's, the extraction's, the check's or the file
    /// operation's own rule where one of theirs failed, and the refusal's where the expansion's
    /// interrupted change was left, the dump was refused, as the extraction names a refusal of
    /// its own, or the player's files lie inside.
    pub fn rule(&self) -> &'static str {
        // Every variant is named, with no wildcard, so that a failure added later is given its
        // rule on purpose.
        match self {
            ExpansionError::Lock(error) => error.rule(),
            ExpansionError::Game(error) => error.rule(),
            ExpansionError::Cancelled => "cancelled",
            ExpansionError::Recover(error) => error.rule(),
            ExpansionError::Left { refusal, .. } => refusal.rule(),
            ExpansionError::Base { .. } => "baseMissing",
            ExpansionError::NewerLauncher => "newerLauncher",
            ExpansionError::OlderLauncher { .. } => "olderLauncher",
            ExpansionError::NewerReceipt => "newerReceipt",
            ExpansionError::TooLong { .. } => "tooLong",
            ExpansionError::Links { .. } => "links",
            ExpansionError::Present => "present",
            ExpansionError::Absent => "absent",
            ExpansionError::Foreign => "foreign",
            ExpansionError::Conflict => "conflict",
            ExpansionError::ReceiptUnreadable { .. } => "receiptUnreadable",
            ExpansionError::PlayerFilesInside { what, .. } => what.rule(),
            ExpansionError::OtherVolume { .. } => "otherVolume",
            ExpansionError::Dump(error) => error.rule(),
            ExpansionError::WrongSlot { .. } => "wrongSlot",
            ExpansionError::Refused { refusal } => refusal.as_str(),
            ExpansionError::Extract(error) => error.rule(),
            ExpansionError::Verify(error) => error.rule(),
            ExpansionError::Damaged { .. } => "damaged",
            ExpansionError::Space { .. } => "space",
            ExpansionError::SpaceForRepair { .. } => "spaceForRepair",
            ExpansionError::InUse { .. } => "inUse",
            ExpansionError::Inconsistent { .. } => "inconsistent",
            ExpansionError::Files(error) => error.rule(),
            ExpansionError::Io { .. } => "io",
        }
    }

    /// The system's refusal to look at, list or change `path`.
    pub(crate) fn io(path: &Path, source: io::Error) -> ExpansionError {
        ExpansionError::Io {
            path: path.to_path_buf(),
            source,
        }
    }

    /// What a file operation reported: a link refused as one, anything else as the operation's
    /// own failure.
    pub(crate) fn files(error: FilesError) -> ExpansionError {
        match error {
            FilesError::Link { path } => ExpansionError::Links { path },
            other => ExpansionError::Files(other),
        }
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use std::io;
    use std::path::{Path, PathBuf};

    use gdl_extract::{ExtractError, Fingerprints, Trust, VerifyError};
    use gdl_files::{FilesError, MAX_INSTALL_ROOT_UTF16};
    use gdl_fixtures::{DiscSet, Edc, expansion_rom};
    use gdl_media::{Console, DumpRefusal, MediaError, N64Rom, SourceName, US_DISC};

    use super::{ExpansionError, ExpansionFailure, ExpansionRefusal, PlayerFiles};
    use crate::folder::LockError;
    use crate::probe::GameUseError;
    use crate::recover::RecoverError;

    /// The most bytes an error may take, so that returning one by value stays cheap.
    const MOST_ERROR_BYTES: usize = 128;

    /// What the fingerprint writer wrote for the tree the full disc set extracts to.
    const FULL_FINGERPRINTS: &str = include_str!(concat!(
        env!("CARGO_MANIFEST_DIR"),
        "/../../../../tests/scripts/data/legends/dreamcast-full-fingerprints.json"
    ));

    /// The name the tests give the N64 dumps they write.
    pub(crate) const N64_DUMP: &str = "legends.z64";

    /// What the tests hold the dumps they build to: the ROM of the expansion's fixture by its own
    /// SHA-1, and the full disc set by the identity of the disc the expansion is installed from
    /// and the fingerprints of its files.
    pub(crate) fn test_trust() -> Trust {
        let rom = N64Rom::from_bytes(SourceName::from_units(Vec::new()), expansion_rom().bytes)
            .expect("the expansion ROM is a ROM");
        Trust {
            n64_canonical_sha1: rom.canonical_sha1(),
            disc: US_DISC,
            fingerprints: Some(Fingerprints::parse(FULL_FINGERPRINTS).expect("the fingerprints")),
        }
    }

    /// The full disc set the tests hold to [`test_trust`], with a file for every track its sheet
    /// lists, as an installation's rules ask.
    pub(crate) fn full_disc() -> DiscSet {
        DiscSet::full(Edc::Computed).with_audio_files()
    }

    /// Writes the expansion's fixture ROM into `folder` as [`N64_DUMP`], and gives its path.
    pub(crate) fn write_n64_dump(folder: &Path) -> PathBuf {
        let path = folder.join(N64_DUMP);
        std::fs::write(&path, expansion_rom().bytes).unwrap();
        path
    }

    /// Writes [`full_disc`] into `folder`, and gives its sheet's path.
    pub(crate) fn write_dreamcast_dump(folder: &Path) -> PathBuf {
        std::fs::create_dir_all(folder).unwrap();
        full_disc().write(folder).unwrap()
    }

    #[test]
    fn every_expansion_failure_has_its_rule() {
        let path = PathBuf::from("n64");
        let io = || io::Error::from(io::ErrorKind::PermissionDenied);
        let detail = || Box::<str>::from("why");
        let cases: Vec<(ExpansionError, &str)> = vec![
            (ExpansionError::Lock(LockError::Busy), "busy"),
            (ExpansionError::Game(GameUseError::Running), "running"),
            (ExpansionError::Cancelled, "cancelled"),
            (
                ExpansionError::Recover(RecoverError::NewerLauncher),
                "newerLauncher",
            ),
            (
                ExpansionError::Left {
                    refusal: ExpansionRefusal::Inconsistent,
                    detail: detail(),
                },
                "inconsistent",
            ),
            (ExpansionError::Base { detail: detail() }, "baseMissing"),
            (ExpansionError::NewerLauncher, "newerLauncher"),
            (
                ExpansionError::OlderLauncher {
                    running: "1.0.0-beta".into(),
                    installed: "1.0.0".into(),
                },
                "olderLauncher",
            ),
            (ExpansionError::NewerReceipt, "newerReceipt"),
            (ExpansionError::TooLong { units: 200 }, "tooLong"),
            (ExpansionError::Links { path: path.clone() }, "links"),
            (ExpansionError::Present, "present"),
            (ExpansionError::Absent, "absent"),
            (ExpansionError::Foreign, "foreign"),
            (ExpansionError::Conflict, "conflict"),
            (
                ExpansionError::ReceiptUnreadable { detail: detail() },
                "receiptUnreadable",
            ),
            (
                ExpansionError::PlayerFilesInside {
                    what: PlayerFiles::Dump,
                    path: path.clone(),
                },
                "dumpInside",
            ),
            (
                ExpansionError::PlayerFilesInside {
                    what: PlayerFiles::Saves,
                    path: path.clone(),
                },
                "savesInside",
            ),
            (
                ExpansionError::PlayerFilesInside {
                    what: PlayerFiles::Settings,
                    path: path.clone(),
                },
                "settingsUnread",
            ),
            (
                ExpansionError::OtherVolume { path: path.clone() },
                "otherVolume",
            ),
            (ExpansionError::Dump(MediaError::Cancelled), "cancelled"),
            (
                ExpansionError::WrongSlot {
                    found: Some(Console::GameCube),
                },
                "wrongSlot",
            ),
            (
                ExpansionError::Refused {
                    refusal: DumpRefusal::Cdi,
                },
                "cdi",
            ),
            (
                ExpansionError::Extract(ExtractError::Refused {
                    refusal: DumpRefusal::HashMismatch,
                }),
                "hashMismatch",
            ),
            (
                ExpansionError::Verify(VerifyError::TooLarge { path: path.clone() }),
                "tooLarge",
            ),
            (ExpansionError::Damaged { damage: 2 }, "damaged"),
            (
                ExpansionError::Space {
                    needed: 2,
                    available: 1,
                },
                "space",
            ),
            (
                ExpansionError::SpaceForRepair {
                    needed: 3,
                    available: 1,
                    freed: 2,
                },
                "spaceForRepair",
            ),
            (ExpansionError::InUse { path: path.clone() }, "inUse"),
            (
                ExpansionError::Inconsistent { detail: detail() },
                "inconsistent",
            ),
            (
                ExpansionError::Files(FilesError::Link { path: path.clone() }),
                "link",
            ),
            (ExpansionError::Io { path, source: io() }, "io"),
        ];
        for (error, rule) in &cases {
            assert_eq!(error.rule(), *rule, "{error:?}");
            assert!(!error.to_string().is_empty(), "{error:?}");
        }
        let rules: Vec<&str> = ExpansionRefusal::ALL
            .into_iter()
            .map(ExpansionRefusal::rule)
            .collect();
        assert_eq!(
            rules,
            ["journalUnreadable", "inconsistent", "inUse", "failed"]
        );
        // Each names what it is in words of its own.
        assert_eq!(
            ExpansionError::Conflict.to_string(),
            "Both extracted and extracted.off stand; keep one first"
        );
        assert_eq!(
            ExpansionError::TooLong { units: 200 }.to_string(),
            format!(
                "The installation's path is 200 UTF-16 units long, more than the \
                 {MAX_INSTALL_ROOT_UTF16} the game reaches files below"
            )
        );
        assert_eq!(
            ExpansionError::WrongSlot { found: None }.to_string(),
            "The dump is for no console the launcher knows, not for this expansion"
        );
        assert_eq!(
            ExpansionError::WrongSlot {
                found: Some(Console::GameCube)
            }
            .to_string(),
            "The dump is for gamecube, not for this expansion"
        );
        let inside = |what| {
            ExpansionError::PlayerFilesInside {
                what,
                path: PathBuf::from("place"),
            }
            .to_string()
        };
        assert_eq!(
            inside(PlayerFiles::Dump),
            "The dump lies inside what this change would move: place"
        );
        assert_eq!(
            inside(PlayerFiles::Saves),
            "The save folder lies inside what this change would move: place"
        );
        assert_eq!(
            inside(PlayerFiles::Settings),
            "The game's settings cannot be read, so where its saves lie cannot be told: place"
        );
    }

    #[test]
    fn an_expansion_error_is_small() {
        assert!(size_of::<ExpansionError>() <= MOST_ERROR_BYTES);
        assert!(size_of::<ExpansionFailure>() <= MOST_ERROR_BYTES);
    }
}
