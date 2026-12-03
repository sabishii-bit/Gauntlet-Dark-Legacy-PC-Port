//! The Legends expansions in an installation the launcher made, installed from the player's own
//! dumps. Under each expansion's folder the launcher owns only the expansion's tree, on or off,
//! and the tree's receipt beside it, and leaves every other name there as it stands. Every change
//! is made under a journal, what it puts in place staged in the launcher's state folder and moved
//! into place by rename, and what it takes out moved by rename into that folder before it goes.

mod adopt;
mod check;
mod guard;
mod install;
mod journal;
mod judge;
#[cfg(test)]
mod kill;
mod look;
mod names;
mod plan;
#[cfg(test)]
mod players;
mod receipt;
mod recover;
mod remove;
mod settings;
mod stage;
mod status;
mod swap;
mod toggle;

use std::io;
use std::path::{Path, PathBuf};

use gdl_extract::{Expansion, ExtractError, VerifyError, VerifyReport};
use gdl_files::{FilesError, MAX_INSTALL_ROOT_UTF16, PhaseId};
use gdl_media::{Console, DumpRefusal, MediaError};

pub use adopt::adopt;
pub use check::{check, forget_dump};
pub use guard::{PlayerFiles, save_folder};
pub use install::{install, repair};
pub(crate) use journal::{ExpansionChange, ExpansionJournal, ExpansionPhase};
pub use look::{TreeSize, tree_size};
pub use names::{
    DREAMCAST_JOURNAL, DREAMCAST_RETIRED_PREFIX, DREAMCAST_STAGING_PREFIX, EXPANSION_RECEIPT,
    EXTRACTED, EXTRACTED_OFF, N64_JOURNAL, N64_RETIRED_PREFIX, N64_STAGING_PREFIX, OWNED_NAMES,
    TreeName, journal_name, retired_prefix, staging_prefix,
};
pub use plan::{
    ChangePlan, ChangeRequest, ExpansionPlan, IdentifiedDump, IdentifyError, PlannedChange,
    SpaceRule, identify_dump, plan, plan_change, plan_install, plan_repair,
};
pub use receipt::{
    CartridgeSource, DiscSource, EXPANSION_LAYOUT, EXPANSION_RECEIPT_SCHEMA, ExpansionReceipt,
    ExpansionSource, MAX_EXPANSION_RECEIPT_LEN, MAX_SOURCE_TRACKS, NewerPart, ReceiptProblem,
    ReceiptRead, VerifiedBy,
};
pub(crate) use recover::recover_expansion;
pub use remove::{keep, remove};
pub use status::{ExpansionState, ExpansionStatus, StatusReason, status};
pub use toggle::set_enabled;

use crate::catalog::UsedCopy;
use crate::folder::LockError;
use crate::install::Changes;
use crate::probe::GameUseError;
use crate::recover::RecoverError;

/// The phase in which a removal of an expansion, or the discard of the one of its two trees not
/// kept, once the game is closed, moves the launcher's names out of the expansion's folder; a
/// discard that read the tree it keeps first records that read in the receipt.
pub const REMOVE: PhaseId = PhaseId("remove");

/// The phase in which a switch of an expansion off or on, once the game is closed, renames its
/// tree within the expansion's folder.
pub const TOGGLE: PhaseId = PhaseId("toggle");

/// The phase in which a check reads an expansion's tree against its manifests, and records what
/// it found in the receipt beside it; and in which an adoption, or a discard beside the launcher's
/// receipt, reads the tree it adopts or keeps.
pub const VERIFY: PhaseId = PhaseId("verify");

/// The phase in which a forget writes an expansion's receipt anew without the dump's path.
pub const FORGET: PhaseId = PhaseId("forget");

/// The phase in which an adoption, once it found a tree without a receipt whole, writes a receipt
/// beside it.
pub const ADOPT: PhaseId = PhaseId("adopt");

/// The phase in which the recovery of whatever jobs were left in an installation finishes or
/// takes back a change to an expansion.
pub const RECOVER_EXPANSION: PhaseId = PhaseId("recoverExpansion");

/// How a refusal names the console of a dump whose content tells none.
const NO_CONSOLE: &str = "no console the launcher knows";

/// A change to an expansion that did not happen, and what it left in the folder.
#[derive(Debug, thiserror::Error)]
#[error("{error}")]
pub struct ExpansionFailure {
    /// Why it did not happen.
    pub error: ExpansionError,
    /// What it left in the folder: for a keep that recorded the check of the tree it keeps, what
    /// taking the other tree out left, the check aside.
    pub changes: Changes,
    /// For a keep that read the tree it keeps beside a receipt of this launcher's and recorded
    /// the read in that receipt before taking the other tree out failed, that check, which stands
    /// in the receipt, with what the player should be told of writing it; none for every other
    /// failure, which recorded nothing.
    pub checked: Option<Box<ExpansionChecked>>,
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

/// An expansion taken out of an installation, or the one of its two trees not kept: the
/// launcher's names moved out of its folder and removed.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ExpansionRemoved {
    /// The expansion.
    pub expansion: Expansion,
    /// The names the launcher owns that the change took out of the expansion's folder, in the
    /// order of its names: none where the tree to keep stood alone.
    pub retired: Vec<String>,
    /// The other names the change found in the expansion's folder, the player's or another
    /// program's, which it left as they stood, in byte order. A removal removes the folder itself
    /// only where there are none; a discard never does, since the tree kept stands in it.
    pub kept: Vec<String>,
    /// For a discard beside a receipt of this launcher's, which cannot tell which of the two trees
    /// it was written for, the check of the tree kept: read before the other went, and recorded in
    /// that receipt, with what the player should be told of writing it; none for a removal, and
    /// for a discard beside no such receipt, which reads nothing.
    pub checked: Option<ExpansionChecked>,
    /// What the player should be told of a change that stands, in the order it came: for a
    /// discard, of what it took out once the check of the tree kept was recorded.
    pub notices: Vec<ExpansionNotice>,
}

/// An expansion's tree checked, and what the check recorded in its receipt.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ExpansionChecked {
    /// The tree checked.
    pub tree: TreeName,
    /// What the check found of the tree.
    pub report: VerifyReport,
    /// Whether each manifest the check read has the digest the receipt pins it to; none where no
    /// receipt of this launcher's stands beside the tree alone.
    pub pins_hold: Option<bool>,
    /// The receipt the check wrote, recording when it was made and whether the tree was whole
    /// and held to its pins; none where no receipt of this launcher's stands beside the tree
    /// alone: a tree the launcher wrote no receipt for, a receipt a later launcher wrote or one
    /// that cannot be read, which the check leaves as it stands, and a receipt beside both trees,
    /// which cannot tell which of them it was written for.
    pub receipt: Option<ExpansionReceipt>,
    /// What the player should be told of a check that wrote its receipt, in the order it came.
    pub notices: Vec<ExpansionNotice>,
}

/// An expansion switched on or off, or found standing as the switch asked.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ExpansionSwitched {
    /// The tree that stands, on or off as asked.
    pub tree: TreeName,
    /// Whether the switch renamed the tree: not where the tree asked for stood already, which
    /// changed nothing.
    pub renamed: bool,
    /// The expansion's status once switched, read before the switch let the installation go.
    pub status: ExpansionStatus,
    /// What the player should be told of a switch that renamed the tree, in the order it came.
    pub notices: Vec<ExpansionNotice>,
}

/// A receipt an adoption or a forget wrote beside an expansion's tree, or for a forget that found
/// no dump's path to forget, the receipt as it stood.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ExpansionRecorded {
    /// The receipt that stands.
    pub receipt: ExpansionReceipt,
    /// What the player should be told of a change that wrote the receipt, in the order it came.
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

impl ExpansionNotice {
    /// The notice's stable machine name, in camelCase, for reports and logs.
    pub fn rule(&self) -> &'static str {
        match self {
            ExpansionNotice::CleanupLeft { .. } => "cleanupLeft",
            ExpansionNotice::Shadowed(_) => "shadowed",
        }
    }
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
    /// A link or a junction stands at a place the change looks at, moves or writes, or on the
    /// way to one: the installation's folder, its state folder, the expansion's folder or a name
    /// the launcher owns in it, the game's executable, or what the change stages or records.
    #[error(
        "A link or a junction stands on the way of what the change looks at, moves or writes: {}",
        .path.display()
    )]
    Links {
        /// The link.
        path: PathBuf,
    },
    /// Something stands already where the change writes: a name the launcher owns in the
    /// expansion's folder, a tree or the receipt, where an install makes it, or a receipt where an
    /// adoption writes one.
    #[error("Something stands already where this change writes: {}", .path.display())]
    Present {
        /// What stands there.
        path: PathBuf,
    },
    /// What the change acts on does not stand in the expansion's folder: nothing of the
    /// expansion's for a removal, a repair, a switch, an adoption or a check that names no tree;
    /// the tree named for a check or for keeping one tree; the receipt for a forget.
    #[error("Nothing this change acts on stands at {}", .path.display())]
    Absent {
        /// The name in the expansion's folder that the change acts on, or the folder itself
        /// where it acts on whatever of the expansion's stands there.
        path: PathBuf,
    },
    /// What stands at the expansion's folder, or at a name the launcher owns in it, is not what
    /// the launcher writes there, or is a tree it wrote no receipt for.
    #[error("What stands at {} is not the launcher's", .path.display())]
    Foreign {
        /// The folder, or the name in it.
        path: PathBuf,
    },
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
    /// The disc's sheet lists more tracks than a disc holds, and than its receipt may record:
    /// more than [`MAX_SOURCE_TRACKS`].
    #[error(
        "The disc's sheet lists {tracks} tracks, more than the {MAX_SOURCE_TRACKS} a disc holds"
    )]
    TooManyTracks {
        /// How many tracks the sheet lists.
        tracks: usize,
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
    /// Something took a place the change was moving a name into while the change ran: the move,
    /// which never replaces what is there, was not made, and a job takes back what it moved,
    /// leaving what took the place as it stands.
    #[error("Something took the place the change was moving a name into: {}", .path.display())]
    Taken {
        /// The place.
        path: PathBuf,
    },
    /// What the expansion's journal records does not match what the folder holds, so that the
    /// interrupted change can be neither finished nor taken back.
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
            ExpansionError::Present { .. } => "present",
            ExpansionError::Absent { .. } => "absent",
            ExpansionError::Foreign { .. } => "foreign",
            ExpansionError::Conflict => "conflict",
            ExpansionError::ReceiptUnreadable { .. } => "receiptUnreadable",
            ExpansionError::PlayerFilesInside { what, .. } => what.rule(),
            ExpansionError::OtherVolume { .. } => "otherVolume",
            ExpansionError::Dump(error) => error.rule(),
            ExpansionError::WrongSlot { .. } => "wrongSlot",
            ExpansionError::Refused { refusal } => refusal.as_str(),
            ExpansionError::TooManyTracks { .. } => "tooManyTracks",
            ExpansionError::Extract(error) => error.rule(),
            ExpansionError::Verify(error) => error.rule(),
            ExpansionError::Damaged { .. } => "damaged",
            ExpansionError::Space { .. } => "space",
            ExpansionError::SpaceForRepair { .. } => "spaceForRepair",
            ExpansionError::InUse { .. } => "inUse",
            ExpansionError::Taken { .. } => "changed",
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
    use std::cell::{Cell, RefCell};
    use std::collections::{BTreeMap, BTreeSet};
    use std::ffi::OsString;
    use std::fs;
    use std::io;
    use std::path::{Path, PathBuf};
    use std::sync::Mutex;

    use gdl_extract::{Expansion, ExtractError, Trust, VerifyError};
    use gdl_files::{
        Cancel, FilesError, Hold, Job, MAX_INSTALL_ROOT_UTF16, NoProgress, rename_noreplace,
        replace, state_json, sync_folder,
    };
    use gdl_fixtures::{DiscSet, Edc, EntryState, backdate, expansion_rom, snapshot, tree_entries};
    use gdl_media::{Console, DumpRefusal, MediaError};
    use serde_json::Value;

    use super::adopt::adopt_with;
    use super::check::tests::{CHECKED_TEXT, checked_at};
    use super::check::{check_with, forget_dump_with};
    use super::install::tests::{
        Dumps, FOLDERS, Heard, Told, bytes_as_they_are, installed_with, leftovers, quiet,
        standing_in,
    };
    use super::install::{install_with, repair_with};
    use super::journal::tests::{journal_bytes, other_than, running, shaped, write_journal};
    use super::remove::tests::copy_tree;
    use super::remove::{keep_with, remove_with};
    use super::settings::{ExpansionSettings, test_dumps_trust};
    use super::status::tests::{install as lay_out, installation, receipt_at};
    use super::toggle::set_enabled_with;
    use super::{
        EXPANSION_RECEIPT, EXTRACTED, EXTRACTED_OFF, ExpansionChange, ExpansionError,
        ExpansionFailure, ExpansionNotice, ExpansionRefusal, ExpansionState, IdentifyError,
        MAX_EXPANSION_RECEIPT_LEN, PlayerFiles, TreeName, journal_name, status,
    };
    use crate::catalog::{CopyPlace, UsedCopy};
    use crate::faults::NoFaults;
    use crate::folder::{InstallFolder, JOURNAL_DIR, LOCK_FILE, LockError, STATE_DIR};
    use crate::install::Changes;
    use crate::probe::GameUseError;
    use crate::recover::RecoverError;
    use crate::update::UpdateSettings;

    /// The most bytes an error may take, so that returning one by value stays cheap.
    const MOST_ERROR_BYTES: usize = 128;

    /// The name the tests give the N64 dumps they write.
    pub(crate) const N64_DUMP: &str = "legends.z64";

    /// What the tests hold the dumps they build to: the ROM of the expansion's fixture by its own
    /// SHA-1, and the full disc set by the identity of the disc the expansion is installed from
    /// and the fingerprints of its files.
    pub(crate) fn test_trust() -> Trust {
        test_dumps_trust()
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

    /// Lays out in the installation at `root` what an install of `expansion` that stopped once
    /// its journal recorded it staged leaves: a staging holding a tree of the test's own and the
    /// receipt it publishes, and the journal naming it. Gives the staging's path.
    pub(crate) fn staged_install_left(root: &Path, expansion: Expansion) -> PathBuf {
        let journal = shaped(ExpansionChange::Install, expansion);
        let staging = root
            .join(STATE_DIR)
            .join(journal.staging.as_deref().unwrap());
        fs::create_dir_all(staging.join(EXTRACTED)).unwrap();
        fs::write(staging.join(EXTRACTED).join("staged.bin"), b"staged").unwrap();
        let receipt = staging.join(EXPANSION_RECEIPT);
        let bytes = state_json(
            journal.receipt.as_ref().unwrap(),
            MAX_EXPANSION_RECEIPT_LEN,
            &receipt,
        )
        .unwrap();
        fs::write(receipt, bytes).unwrap();
        write_journal(root, expansion, &journal_bytes(&journal));
        staging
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
            (ExpansionError::Present { path: path.clone() }, "present"),
            (ExpansionError::Absent { path: path.clone() }, "absent"),
            (ExpansionError::Foreign { path: path.clone() }, "foreign"),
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
                ExpansionError::TooManyTracks { tracks: 100 },
                "tooManyTracks",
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
            (ExpansionError::Taken { path: path.clone() }, "changed"),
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
            ExpansionError::TooManyTracks { tracks: 100 }.to_string(),
            "The disc's sheet lists 100 tracks, more than the 99 a disc holds"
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
    fn every_expansion_notice_has_its_rule() {
        let shadowed = ExpansionNotice::Shadowed(UsedCopy {
            levels: PathBuf::from("Gauntlet/n64/extracted/levels"),
            place: CopyPlace::GameFolder,
            maps: 1,
        });
        let cleanup_left = ExpansionNotice::CleanupLeft {
            detail: "why".into(),
        };
        assert_eq!(cleanup_left.rule(), "cleanupLeft");
        assert_eq!(shadowed.rule(), "shadowed");
    }

    #[test]
    fn an_expansion_error_is_small() {
        assert!(size_of::<ExpansionError>() <= MOST_ERROR_BYTES);
        assert!(size_of::<ExpansionFailure>() <= MOST_ERROR_BYTES);
        assert!(size_of::<IdentifyError>() <= MOST_ERROR_BYTES);
    }

    /// A change to an expansion as the tests that hold every change to one rule run it.
    struct Change {
        /// What it is, as a case names it.
        name: &'static str,
        /// Lays out what the change needs of the expansion it is given in the installation at the
        /// root it is given, from the dump at the path it is given where it installs a tree, with
        /// the settings given.
        lay: LayOf,
        /// Makes the change to the expansion it is given in the installation at the root it is
        /// given, from the dump at the path it is given where it reads one, with the job and the
        /// settings given.
        make: ChangeOf,
        /// The state the expansion is in once the change is made.
        after: ExpansionState,
    }

    /// How a [`Change`] lays out what it needs.
    type LayOf = fn(&Path, Expansion, &Path, &ExpansionSettings<'_>);

    /// How a [`Change`] is made.
    type ChangeOf = fn(
        &Path,
        Expansion,
        &Path,
        &Job<'_>,
        &ExpansionSettings<'_>,
    ) -> Result<(), ExpansionFailure>;

    /// Every change to an expansion, each over what it needs standing.
    fn every_change() -> [Change; 8] {
        [
            Change {
                name: "an install",
                lay: |_, _, _, _| {},
                make: |root, expansion, dump, job, settings| {
                    install_with(root, expansion, dump, &running(), job, settings).map(drop)
                },
                after: ExpansionState::On,
            },
            Change {
                name: "a repair",
                lay: |root, expansion, _, _| {
                    lay_out(root, expansion, TreeName::On);
                },
                make: |root, expansion, dump, job, settings| {
                    repair_with(root, expansion, dump, &running(), job, settings).map(drop)
                },
                after: ExpansionState::On,
            },
            Change {
                name: "a removal",
                lay: |root, expansion, _, _| {
                    lay_out(root, expansion, TreeName::On);
                },
                make: |root, expansion, _, job, settings| {
                    remove_with(root, expansion, &running(), job, settings).map(drop)
                },
                after: ExpansionState::Absent,
            },
            Change {
                name: "a discard",
                // A tree an install wrote from the dump and a whole copy of it beside it, the
                // receipt beside both; the discard reads the tree it keeps.
                lay: |root, expansion, dump, settings| {
                    installed_with(root, expansion, dump, settings).unwrap();
                    let folder = root.join(expansion.as_str());
                    copy_tree(&folder.join(EXTRACTED), &folder.join(EXTRACTED_OFF));
                },
                make: |root, expansion, _, job, settings| {
                    keep_with(root, expansion, TreeName::On, &running(), job, settings).map(drop)
                },
                after: ExpansionState::On,
            },
            Change {
                name: "a switch",
                lay: |root, expansion, _, _| {
                    lay_out(root, expansion, TreeName::On);
                },
                make: |root, expansion, _, job, settings| {
                    set_enabled_with(root, expansion, false, &running(), job, settings).map(drop)
                },
                after: ExpansionState::Off,
            },
            Change {
                name: "a check",
                // A tree an install wrote from the dump, which the check reads whole.
                lay: |root, expansion, dump, settings| {
                    installed_with(root, expansion, dump, settings).unwrap();
                },
                make: |root, expansion, _, job, settings| {
                    check_with(root, expansion, None, &running(), job, settings).map(drop)
                },
                after: ExpansionState::On,
            },
            Change {
                name: "a forget",
                lay: |root, expansion, _, _| {
                    lay_out(root, expansion, TreeName::On);
                },
                make: |root, expansion, _, job, settings| {
                    forget_dump_with(root, expansion, &running(), job, settings).map(drop)
                },
                after: ExpansionState::On,
            },
            Change {
                name: "an adoption",
                // A tree an install wrote from the dump, its receipt taken away, as a tree copied
                // in by hand stands; the adoption reads it whole.
                lay: |root, expansion, dump, settings| {
                    installed_with(root, expansion, dump, settings).unwrap();
                    fs::remove_file(receipt_at(root, expansion)).unwrap();
                },
                make: |root, expansion, _, job, settings| {
                    adopt_with(root, expansion, &running(), job, settings).map(drop)
                },
                after: ExpansionState::On,
            },
        ]
    }

    /// The dump of `expansion` in `dumps`, and the world beyond the folder as the tests give it,
    /// with that dump held to the trust that is its own.
    fn trusting(dumps: &Dumps, expansion: Expansion) -> (&Path, ExpansionSettings<'static>) {
        let (dump, trust) = dumps.of(expansion);
        let settings = ExpansionSettings {
            trust,
            ..standing_in(&NoFaults, &FOLDERS)
        };
        (dump, settings)
    }

    #[test]
    fn every_change_holds_while_another_job_has_the_lock() {
        let dumps = Dumps::new();
        for change in every_change() {
            for expansion in Expansion::ALL {
                let case = format!("{} of {expansion:?}", change.name);
                let (_dir, root) = installation();
                let (dump, settings) = trusting(&dumps, expansion);
                (change.lay)(&root, expansion, dump, &settings);
                // Another job's lock, which it lets go once the change is told it waits.
                let held = Mutex::new(Some(InstallFolder::at(&root).unwrap().lock().unwrap()));
                let let_go = |_: Hold| {
                    held.lock().unwrap().take();
                };
                let heard = Heard::new(&let_go);
                let cancel = Cancel::default();
                let job = Job {
                    cancel: &cancel,
                    progress: &heard,
                };
                let made = (change.make)(&root, expansion, dump, &job, &settings);
                assert!(made.is_ok(), "{case}: {made:?}");
                assert_eq!(
                    heard.holds(),
                    [Told::Held(Hold::LockBusy), Told::Resumed],
                    "{case}"
                );
                assert_eq!(
                    status(&root, expansion, &running()).state,
                    change.after,
                    "{case}"
                );
            }
        }
    }

    #[test]
    fn every_change_recovers_first() {
        // A change to one expansion takes back, before it does anything of its own, an install of
        // the other that stopped once its journal recorded it staged.
        let dumps = Dumps::new();
        for change in every_change() {
            for expansion in Expansion::ALL {
                let case = format!("{} of {expansion:?}", change.name);
                let (_dir, root) = installation();
                let (dump, settings) = trusting(&dumps, expansion);
                (change.lay)(&root, expansion, dump, &settings);
                let other = other_than(expansion);
                let staging = staged_install_left(&root, other);
                let cancel = Cancel::default();
                let job = Job {
                    cancel: &cancel,
                    progress: &NoProgress,
                };
                let made = (change.make)(&root, expansion, dump, &job, &settings);
                assert!(made.is_ok(), "{case}: {made:?}");
                let journal = root
                    .join(STATE_DIR)
                    .join(JOURNAL_DIR)
                    .join(journal_name(other));
                assert!(!journal.exists(), "{case}");
                assert!(!staging.exists(), "{case}");
                assert!(!root.join(other.as_str()).exists(), "{case}");
                assert_eq!(
                    status(&root, expansion, &running()).state,
                    change.after,
                    "{case}"
                );
            }
        }
    }

    /// Holds every change to `changed` to leave the installation as it was outside the
    /// expansion's folder and the launcher's state, `other`'s tree and a file of the player's
    /// beside it among it, each entry to its time of change; and the launcher's state as it was
    /// but for the lock.
    fn every_change_leaves_the_other_alone(changed: Expansion, other: Expansion) {
        let dumps = Dumps::new();
        let outside = |root: &Path| -> BTreeMap<PathBuf, EntryState> {
            snapshot(root)
                .unwrap()
                .into_iter()
                .filter(|(path, _)| {
                    !path.as_os_str().is_empty()
                        && !path.starts_with(STATE_DIR)
                        && !path.starts_with(changed.as_str())
                })
                .collect()
        };
        // A change makes the journal folder it writes in, and leaves it.
        let state = |root: &Path| {
            let mut entries = tree_entries(&root.join(STATE_DIR));
            entries.remove(LOCK_FILE);
            if entries.get(JOURNAL_DIR) == Some(&None)
                && !entries
                    .keys()
                    .any(|path| path.starts_with(&format!("{JOURNAL_DIR}/")))
            {
                entries.remove(JOURNAL_DIR);
            }
            entries
        };
        for change in every_change() {
            let (_dir, root) = installation();
            lay_out(&root, other, TreeName::On);
            fs::write(root.join(other.as_str()).join("notes.txt"), b"the player's").unwrap();
            let (dump, settings) = trusting(&dumps, changed);
            (change.lay)(&root, changed, dump, &settings);
            backdate(&root).unwrap();
            let before = (outside(&root), state(&root));
            let cancel = Cancel::default();
            let job = Job {
                cancel: &cancel,
                progress: &NoProgress,
            };
            let made = (change.make)(&root, changed, dump, &job, &settings);
            assert!(made.is_ok(), "{}: {made:?}", change.name);
            assert_eq!((outside(&root), state(&root)), before, "{}", change.name);
        }
    }

    #[test]
    fn the_dreamcast_change_never_touches_n64() {
        every_change_leaves_the_other_alone(Expansion::Dreamcast, Expansion::N64);
    }

    #[test]
    fn the_n64_change_never_touches_dreamcast() {
        every_change_leaves_the_other_alone(Expansion::N64, Expansion::Dreamcast);
    }

    /// The changes that make a folder of the installation's and move names into it: an install the
    /// expansion's folder, where none stood, and a repair, a removal and a discard the retired
    /// folder they put names aside into.
    const MAKE_A_FOLDER: [&str; 4] = ["an install", "a repair", "a removal", "a discard"];

    /// What a change did to the folders of an installation, in its order, as a test that watches
    /// its syncs hears it.
    #[derive(Debug)]
    enum Done {
        /// The folder `folder` synced, holding `names`, while the expansion's journal stood or not.
        Synced {
            folder: PathBuf,
            names: BTreeSet<OsString>,
            journal: bool,
        },
        /// A name moved into the folder `into`.
        Moved { into: PathBuf },
    }

    /// Every folder under `root`, `root` among them, none reached through a link.
    fn folders_under(root: &Path) -> BTreeSet<PathBuf> {
        let mut folders = BTreeSet::new();
        let mut next = vec![root.to_path_buf()];
        while let Some(folder) = next.pop() {
            for entry in fs::read_dir(&folder).unwrap() {
                let entry = entry.unwrap();
                if entry.file_type().unwrap().is_dir() {
                    next.push(entry.path());
                }
            }
            folders.insert(folder);
        }
        folders
    }

    #[test]
    fn a_folder_a_change_makes_is_on_disk_before_anything_moves_into_it() {
        // A move puts on disk only the folders it changes, and a folder's own name is on disk
        // only once the folder above it is synced: a power cut could otherwise lose the way to
        // what was moved into it. A folder of the state's is synced before the journal names it,
        // so that no journal names a folder whose name could be lost.
        let dumps = Dumps::new();
        let mut unsynced = Vec::new();
        for change in every_change() {
            for expansion in Expansion::ALL {
                let case = format!("{} of {expansion:?}", change.name);
                let (_dir, root) = installation();
                let (dump, laid) = trusting(&dumps, expansion);
                (change.lay)(&root, expansion, dump, &laid);
                let stood = folders_under(&root);
                let state = root.join(STATE_DIR);
                let journal = state.join(JOURNAL_DIR).join(journal_name(expansion));
                let done = RefCell::new(Vec::new());
                let sync = |folder: &Path| {
                    let names = fs::read_dir(folder)
                        .map(|names| names.map(|name| name.unwrap().file_name()).collect())
                        .unwrap_or_default();
                    done.borrow_mut().push(Done::Synced {
                        folder: folder.to_path_buf(),
                        names,
                        journal: journal.exists(),
                    });
                    sync_folder(folder)
                };
                let moved = |to: &Path| {
                    let into = to.parent().unwrap().to_path_buf();
                    done.borrow_mut().push(Done::Moved { into });
                };
                let renaming = |from: &Path, to: &Path| {
                    moved(to);
                    rename_noreplace(from, to)
                };
                let replacing = |from: &Path, to: &Path| {
                    moved(to);
                    replace(from, to)
                };
                let settings = ExpansionSettings {
                    rename: &renaming,
                    replace: &replacing,
                    recovery: UpdateSettings {
                        sync_folder: &sync,
                        ..standing_in(&NoFaults, &FOLDERS).recovery
                    },
                    ..trusting(&dumps, expansion).1
                };
                let cancel = Cancel::default();
                let made = (change.make)(&root, expansion, dump, &quiet(&cancel), &settings);
                assert!(made.is_ok(), "{case}: {made:?}");
                let done = done.into_inner();
                let mut reached = BTreeSet::new();
                for (at, step) in done.iter().enumerate() {
                    let Done::Moved { into } = step else {
                        continue;
                    };
                    // A folder that stood before the change, or one a move reached before.
                    if stood.contains(into) || !reached.insert(into.clone()) {
                        continue;
                    }
                    let holder = into.parent().unwrap();
                    let name = into.file_name().unwrap();
                    let synced = done[..at].iter().find_map(|step| match step {
                        Done::Synced {
                            folder,
                            names,
                            journal,
                        } if folder == holder && names.contains(name) => Some(*journal),
                        _ => None,
                    });
                    match synced {
                        None => unsynced.push(format!(
                            "{case}: {} is not synced into the folder above it as a name moves \
                             into it",
                            into.display()
                        )),
                        Some(true) if holder == state => unsynced.push(format!(
                            "{case}: {} is synced into the state folder only once the journal \
                             stands",
                            into.display()
                        )),
                        Some(_) => {}
                    }
                }
                assert_eq!(
                    !reached.is_empty(),
                    MAKE_A_FOLDER.contains(&change.name),
                    "{case}: {reached:?}"
                );
            }
        }
        assert_eq!(unsynced, Vec::<String>::new());
    }

    #[test]
    fn a_folder_sync_refused_leaves_the_installation_as_it_was() {
        // Each sync a change makes refused in turn, as a failing disk refuses one: what the
        // change made goes, before its journal named it or by its rollback. A discard first
        // records the check of the tree it keeps, a day after the install that laid its receipt,
        // and that check stands beside both trees and comes with the failure.
        let dumps = Dumps::new();
        for change in every_change() {
            for expansion in Expansion::ALL {
                let case = format!("{} of {expansion:?}", change.name);
                // How many folders the change syncs as it is made.
                let syncs = {
                    let (_dir, root) = installation();
                    let (dump, laid) = trusting(&dumps, expansion);
                    (change.lay)(&root, expansion, dump, &laid);
                    let count = Cell::new(0);
                    let sync = |folder: &Path| {
                        count.set(count.get() + 1);
                        sync_folder(folder)
                    };
                    let settings = ExpansionSettings {
                        recovery: UpdateSettings {
                            sync_folder: &sync,
                            ..standing_in(&NoFaults, &FOLDERS).recovery
                        },
                        ..trusting(&dumps, expansion).1
                    };
                    let cancel = Cancel::default();
                    let made = (change.make)(&root, expansion, dump, &quiet(&cancel), &settings);
                    assert!(made.is_ok(), "{case}: {made:?}");
                    count.get()
                };
                let made_a_folder = MAKE_A_FOLDER.contains(&change.name);
                assert_eq!(syncs, usize::from(made_a_folder), "{case}");
                for refused in 1..=syncs {
                    let (_dir, root) = installation();
                    let (dump, laid) = trusting(&dumps, expansion);
                    (change.lay)(&root, expansion, dump, &laid);
                    let mut before = bytes_as_they_are(&root);
                    let receipt = receipt_at(&root, expansion);
                    let laid_receipt = fs::read(&receipt).ok();
                    let count = Cell::new(0);
                    let sync = |folder: &Path| {
                        count.set(count.get() + 1);
                        if count.get() == refused {
                            return Err(FilesError::Io {
                                path: folder.to_path_buf(),
                                source: io::Error::other("the disk failed"),
                            });
                        }
                        sync_folder(folder)
                    };
                    let settings = ExpansionSettings {
                        clock: &checked_at,
                        recovery: UpdateSettings {
                            sync_folder: &sync,
                            ..standing_in(&NoFaults, &FOLDERS).recovery
                        },
                        ..trusting(&dumps, expansion).1
                    };
                    let cancel = Cancel::default();
                    let made = (change.make)(&root, expansion, dump, &quiet(&cancel), &settings);
                    let failure = made.unwrap_err();
                    let recorded = change.name == "a discard";
                    assert_eq!(failure.checked.is_some(), recorded, "{case}: {failure:?}");
                    if recorded {
                        let json =
                            |bytes: &[u8]| -> Value { serde_json::from_slice(bytes).unwrap() };
                        let mut expected = json(laid_receipt.as_deref().unwrap());
                        expected["checked"] = Value::from(CHECKED_TEXT);
                        assert_eq!(json(&fs::read(&receipt).unwrap()), expected, "{case}");
                        // The receipt aside, what stands is as it was.
                        let name = Path::new(expansion.as_str()).join(EXPANSION_RECEIPT);
                        let entry = bytes_as_they_are(&root).0.remove(&name).unwrap();
                        before.0.insert(name, entry);
                    }
                    assert!(
                        matches!(failure.error, ExpansionError::Files(FilesError::Io { .. })),
                        "{case}: {failure:?}"
                    );
                    // An install syncs the expansion's folder it made once its journal records the
                    // swap; the others sync their retired folder before their journal names it.
                    let changes = if change.name == "an install" {
                        Changes::RolledBack
                    } else {
                        Changes::None
                    };
                    assert_eq!(failure.changes, changes, "{case}");
                    assert_eq!(bytes_as_they_are(&root), before, "{case}");
                    assert_eq!(leftovers(&root), Vec::<String>::new(), "{case}");
                }
            }
        }
    }
}
