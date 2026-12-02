//! The journal of a change to an expansion, `.gdl-launcher/journal/expansion-<p>.json`: what the
//! change moves out of the expansion's folder and into it, by the launcher's own names there, the
//! staging and retired folders it moves them through, whether it made the expansion's folder, and
//! the receipt it publishes. Every move is listed before the first is made, and the journal is
//! written whole as the change reaches each phase, never once a move, so that the next start
//! tells each move's state from where its name is.

use std::collections::BTreeSet;
use std::fs;
use std::io;
use std::path::{Path, PathBuf};

use gdl_extract::Expansion;
use gdl_files::{
    FilesError, MAX_JSON_LEN, is_absent, is_staging_name, pending_path, read_json_bounded,
    write_json_atomic,
};
use gdl_release::Version;
use serde::{Deserialize, Serialize};
use serde_json::{Map, Value};

use super::ExpansionError;
use super::names::{
    EXPANSION_RECEIPT, OWNED_NAMES, TreeName, journal_name, retired_prefix, staging_prefix,
};
use super::receipt::ExpansionReceipt;
use crate::compat::{Access, JOURNAL_SCHEMA, MIN_LAUNCHER, access, stamp_of};
use crate::folder::{JOURNAL_DIR, STATE_DIR};
use crate::install::remove_if_there;

/// How far a change to an expansion has come, as its journal records it.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub(crate) enum ExpansionPhase {
    /// Everything the change puts in place is staged; nothing has moved.
    Staged,
    /// The names it moves are moving: out of the expansion's folder, then into it.
    Swapping,
    /// What moved goes back to where it was.
    RollingBack,
    /// The change stands; what is left is cleaning up after it.
    Committed,
}

impl ExpansionPhase {
    /// Every phase.
    #[cfg(test)]
    pub(crate) const ALL: [ExpansionPhase; 4] = [
        ExpansionPhase::Staged,
        ExpansionPhase::Swapping,
        ExpansionPhase::RollingBack,
        ExpansionPhase::Committed,
    ];

    /// The phase's word, as a journal records it.
    pub(crate) fn as_str(self) -> &'static str {
        match self {
            ExpansionPhase::Staged => "staged",
            ExpansionPhase::Swapping => "swapping",
            ExpansionPhase::RollingBack => "rollingBack",
            ExpansionPhase::Committed => "committed",
        }
    }
}

/// Which change to an expansion a journal records.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub(crate) enum ExpansionChange {
    /// A tree and its receipt put in place where the launcher owned no name.
    Install,
    /// A tree and its receipt put in place of what stood: a repair, a refresh of a tree of an
    /// earlier layout, or the replacing of a tree the launcher did not write.
    Repair,
    /// Every name the launcher owns that stands, moved out of the expansion's folder.
    Remove,
    /// The one of two trees not kept, moved out of the expansion's folder.
    Discard,
    /// The tree renamed from on to off, or from off to on.
    Toggle,
    /// A receipt put in place beside a tree that had none.
    Adopt,
    /// The receipt replaced by one that records a check of the tree.
    Check,
    /// The receipt replaced by one that no longer remembers the dump's path.
    Forget,
}

impl ExpansionChange {
    /// Every change.
    #[cfg(test)]
    pub(crate) const ALL: [ExpansionChange; 8] = [
        ExpansionChange::Install,
        ExpansionChange::Repair,
        ExpansionChange::Remove,
        ExpansionChange::Discard,
        ExpansionChange::Toggle,
        ExpansionChange::Adopt,
        ExpansionChange::Check,
        ExpansionChange::Forget,
    ];

    /// The change's word, as a journal records it.
    pub(crate) fn as_str(self) -> &'static str {
        match self {
            ExpansionChange::Install => "install",
            ExpansionChange::Repair => "repair",
            ExpansionChange::Remove => "remove",
            ExpansionChange::Discard => "discard",
            ExpansionChange::Toggle => "toggle",
            ExpansionChange::Adopt => "adopt",
            ExpansionChange::Check => "check",
            ExpansionChange::Forget => "forget",
        }
    }

    /// Whether a journal of this change ever stands at `phase`: an install and a repair at every
    /// phase; a removal and a discard from the first move on, since they stage nothing; and the
    /// changes of one move, the switch and the receipt's changes, only while they move it.
    fn reaches(self, phase: ExpansionPhase) -> bool {
        match self {
            ExpansionChange::Install | ExpansionChange::Repair => true,
            ExpansionChange::Remove | ExpansionChange::Discard => phase != ExpansionPhase::Staged,
            ExpansionChange::Toggle
            | ExpansionChange::Adopt
            | ExpansionChange::Check
            | ExpansionChange::Forget => phase == ExpansionPhase::Swapping,
        }
    }

    /// Whether this change makes what it publishes in a staging: every change that puts a receipt
    /// in place.
    fn stages(self) -> bool {
        !matches!(
            self,
            ExpansionChange::Remove | ExpansionChange::Discard | ExpansionChange::Toggle
        )
    }

    /// Whether this change moves names out of the expansion's folder into a retired folder.
    fn retires(self) -> bool {
        matches!(
            self,
            ExpansionChange::Repair | ExpansionChange::Remove | ExpansionChange::Discard
        )
    }
}

/// What a change to an expansion's journal holds. The keys a journal holds beyond these are kept,
/// so that what a later launcher adds survives this one's rewrite.
#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub(crate) struct ExpansionJournal {
    /// The journal's schema: [`JOURNAL_SCHEMA`].
    pub(crate) schema: u64,
    /// The lowest launcher version allowed to change the journal.
    pub(crate) min_launcher: String,
    /// How far the change has come.
    pub(crate) phase: ExpansionPhase,
    /// Which change it is.
    pub(crate) change: ExpansionChange,
    /// The expansion, by its folder's name in the installation.
    pub(crate) platform: String,
    /// The staging's name, in the state folder, for a change that publishes a receipt.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub(crate) staging: Option<String>,
    /// The retired folder's name, in the state folder, for a change that moves names aside.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub(crate) retired: Option<String>,
    /// The names moved out of the expansion's folder, in the order they move.
    pub(crate) retire: Vec<String>,
    /// The names moved into the expansion's folder, in the order they move: an install's or a
    /// repair's receipt last.
    pub(crate) publish: Vec<String>,
    /// Whether the change makes the expansion's folder, which none stood in before.
    pub(crate) made_folder: bool,
    /// The receipt the change publishes.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub(crate) receipt: Option<ExpansionReceipt>,
    /// The keys the journal holds beyond these, kept as they are.
    #[serde(flatten)]
    pub(crate) other: Map<String, Value>,
}

impl ExpansionJournal {
    /// A new journal of `change` to `expansion` at `phase`, stamped as every state file of this
    /// schema is, whatever launcher writes it, that moves `retire` out of the expansion's folder
    /// and `publish` into it, through no staging or retired folder, making no folder and
    /// publishing no receipt: what a change that needs any of those adds to it.
    pub(crate) fn new(
        change: ExpansionChange,
        expansion: Expansion,
        phase: ExpansionPhase,
        retire: Vec<String>,
        publish: Vec<String>,
    ) -> ExpansionJournal {
        ExpansionJournal {
            schema: JOURNAL_SCHEMA,
            min_launcher: MIN_LAUNCHER.to_owned(),
            phase,
            change,
            platform: expansion.as_str().to_owned(),
            staging: None,
            retired: None,
            retire,
            publish,
            made_folder: false,
            receipt: None,
            other: Map::new(),
        }
    }

    /// The journal `object`, read from `expansion`'s journal file with a stamp that lets this
    /// launcher change it, held to what a change to `expansion` writes: its platform the
    /// expansion's; its staging and retired folders named as that expansion's changes name them;
    /// every name it moves one the launcher owns in the expansion's folder, none twice in a list;
    /// and its phase, its lists, its folders, whether it made the expansion's folder and its
    /// receipt as its kind of change has them, the receipt one of the expansion's. Otherwise what
    /// is wrong, so that no journal can have a change move anything but the launcher's own names
    /// in that expansion's folder.
    pub(crate) fn from_object(
        object: &Map<String, Value>,
        expansion: Expansion,
    ) -> Result<ExpansionJournal, Box<str>> {
        let journal: ExpansionJournal = serde_json::from_value(Value::Object(object.clone()))
            .map_err(|error| error.to_string())?;
        journal.check(expansion)?;
        Ok(journal)
    }

    /// Holds the journal to what a change to `expansion` writes, as
    /// [`from_object`](Self::from_object) says.
    fn check(&self, expansion: Expansion) -> Result<(), String> {
        let change = self.change.as_str();
        if self.platform != expansion.as_str() {
            return Err(format!(
                "its platform {:?} is not {}",
                self.platform,
                expansion.as_str()
            ));
        }
        if !self.change.reaches(self.phase) {
            return Err(format!(
                "a change of the kind {change} never stands at {}",
                self.phase.as_str()
            ));
        }
        let given = |key: &str, name: &Option<String>, prefix: &str, wanted: bool| match name {
            Some(name) if !wanted => Err(format!("its {key} {name:?} is no {change}'s")),
            Some(name) if !is_staging_name(prefix, name) => Err(format!(
                "its {key} {name:?} is none of the {} expansion's",
                expansion.as_str()
            )),
            None if wanted => Err(format!("it names no {key}, which every {change} names")),
            _ => Ok(()),
        };
        given(
            "staging",
            &self.staging,
            staging_prefix(expansion),
            self.change.stages(),
        )?;
        given(
            "retired",
            &self.retired,
            retired_prefix(expansion),
            self.change.retires(),
        )?;
        let retire = owned_names("retire", &self.retire)?;
        let publish = owned_names("publish", &self.publish)?;
        self.check_moves(&retire, &publish)?;
        if self.made_folder && self.change != ExpansionChange::Install {
            return Err(format!(
                "it made the expansion's folder, which no {change} makes"
            ));
        }
        match (&self.receipt, self.change.stages()) {
            (Some(receipt), true) => receipt
                .holds_to(expansion)
                .map_err(|detail| format!("its receipt is no receipt: {detail}")),
            (None, false) => Ok(()),
            (Some(_), false) => Err(format!("it holds a receipt, which no {change} publishes")),
            (None, true) => Err(format!(
                "it holds no receipt, which every {change} publishes"
            )),
        }
    }

    /// Holds the names the journal moves, `retire` out of the expansion's folder and `publish`
    /// into it, to what its kind of change moves: an install puts a tree and then the receipt in
    /// place, moving nothing aside; a repair does the same once at least one name is aside; a
    /// removal moves aside at least one name and a discard exactly one tree, putting nothing in
    /// place; the switch renames one tree to the other; and a receipt's change puts the receipt
    /// alone in place.
    fn check_moves(&self, retire: &[&str], publish: &[&str]) -> Result<(), String> {
        let change = self.change.as_str();
        let tree_then_receipt = matches!(publish, [tree, EXPANSION_RECEIPT] if is_tree(tree));
        let holds = match self.change {
            ExpansionChange::Install => retire.is_empty() && tree_then_receipt,
            ExpansionChange::Repair => !retire.is_empty() && tree_then_receipt,
            ExpansionChange::Remove => !retire.is_empty() && publish.is_empty(),
            ExpansionChange::Discard => {
                matches!(retire, [tree] if is_tree(tree)) && publish.is_empty()
            }
            ExpansionChange::Toggle => match (retire, publish) {
                ([from], [to]) => {
                    TreeName::named(from).is_some_and(|from| from.other().as_str() == *to)
                }
                _ => false,
            },
            ExpansionChange::Adopt | ExpansionChange::Check | ExpansionChange::Forget => {
                retire.is_empty() && publish == [EXPANSION_RECEIPT]
            }
        };
        if holds {
            Ok(())
        } else {
            Err(format!(
                "no {change} retires {retire:?} and publishes {publish:?}"
            ))
        }
    }
}

/// The journal of a change to an expansion under way, and where it is written. Every phase writes
/// it whole, through its pending file, so that a reader finds the journal as it was before the
/// phase or as it is after it, never part of either; the keys it holds beyond the launcher's own
/// are written back with it. The caller holds the installation's lock throughout.
pub(crate) struct JournalFile {
    /// The journal file.
    path: PathBuf,
    /// What it holds.
    journal: ExpansionJournal,
}

impl JournalFile {
    /// Writes `journal` as `expansion`'s journal in the state folder `state`, whose journal folder
    /// is made when it is not there, and gives it back to be moved on as the change goes on.
    pub(crate) fn begin(
        state: &Path,
        expansion: Expansion,
        journal: ExpansionJournal,
    ) -> Result<JournalFile, ExpansionError> {
        let folder = state.join(JOURNAL_DIR);
        match fs::create_dir(&folder) {
            Ok(()) => {}
            Err(error)
                if error.kind() == io::ErrorKind::AlreadyExists
                    && fs::symlink_metadata(&folder).is_ok_and(|entry| entry.is_dir()) => {}
            Err(source) => return Err(ExpansionError::io(&folder, source)),
        }
        let file = JournalFile {
            path: journal_path(state, expansion),
            journal,
        };
        file.write()?;
        Ok(file)
    }

    /// The journal `journal`, read from `expansion`'s journal file in the state folder `state` as
    /// a change left it, to be moved on as the next start's recovery finishes or takes the change
    /// back. Nothing is written.
    pub(crate) fn resume(
        state: &Path,
        expansion: Expansion,
        journal: ExpansionJournal,
    ) -> JournalFile {
        JournalFile {
            path: journal_path(state, expansion),
            journal,
        }
    }

    /// Removes what a [`begin`](Self::begin) of `expansion`'s journal in the state folder `state`
    /// that failed may have left, as [`remove`](Self::remove) removes a journal: a write can fail
    /// once its pending file is made, or once it is renamed into place.
    pub(crate) fn remove_left(state: &Path, expansion: Expansion) -> Result<(), FilesError> {
        remove_journal(&journal_path(state, expansion))
    }

    /// What the journal holds.
    pub(crate) fn journal(&self) -> &ExpansionJournal {
        &self.journal
    }

    /// Where the journal is written.
    pub(crate) fn path(&self) -> &Path {
        &self.path
    }

    /// Moves the journal to swapping: the change's first move is next.
    pub(crate) fn swapping(&mut self) -> Result<(), ExpansionError> {
        self.move_to(ExpansionPhase::Swapping)
    }

    /// Moves the journal to rolling back: what the change moved goes back next.
    pub(crate) fn rolling_back(&mut self) -> Result<(), ExpansionError> {
        self.move_to(ExpansionPhase::RollingBack)
    }

    /// Moves the journal to committed: the change stands, and only cleaning up is left.
    pub(crate) fn committed(&mut self) -> Result<(), ExpansionError> {
        self.move_to(ExpansionPhase::Committed)
    }

    /// Removes the journal file and then the pending file an interrupted write of it left, each
    /// counted removed when it is already gone. A file a scanner holds for a moment is waited for.
    pub(crate) fn remove(&self) -> Result<(), FilesError> {
        remove_journal(&self.path)
    }

    /// Writes the journal whole at `phase`, and holds it at that phase once written. A write that
    /// fails leaves it held at the phase before, the last one known on disk, though the file may
    /// have reached the new one.
    fn move_to(&mut self, phase: ExpansionPhase) -> Result<(), ExpansionError> {
        let before = std::mem::replace(&mut self.journal.phase, phase);
        let written = self.write();
        if written.is_err() {
            self.journal.phase = before;
        }
        written
    }

    /// Writes the journal whole, as the launcher's state files are written, to the bound its
    /// readers read journals to.
    fn write(&self) -> Result<(), ExpansionError> {
        write_json_atomic(&self.path, &self.journal, MAX_JSON_LEN).map_err(ExpansionError::files)
    }
}

/// Where `expansion`'s journal lies in the state folder `state`.
fn journal_path(state: &Path, expansion: Expansion) -> PathBuf {
    state.join(JOURNAL_DIR).join(journal_name(expansion))
}

/// Removes the journal file at `path` and then the pending file an interrupted write of it left,
/// each counted removed when it is already gone.
fn remove_journal(path: &Path) -> Result<(), FilesError> {
    remove_if_there(path)?;
    remove_if_there(&pending_path(path)).map(drop)
}

/// What reading an expansion's journal found.
#[derive(Clone, Debug, PartialEq)]
pub(crate) enum JournalRead {
    /// No journal stands.
    Absent,
    /// A journal this launcher reads and may change, holding to what a change to the expansion
    /// writes.
    Held(Box<ExpansionJournal>),
    /// A later launcher's journal, of a later schema or asking for a later launcher, which this
    /// launcher does not interpret.
    Later,
    /// A journal this launcher cannot read, and why, as technical detail for logs.
    Unreadable(Box<str>),
}

/// Reads `expansion`'s journal in the installation at `root` for the launcher of version
/// `running`, as recovery reads it: at most [`MAX_JSON_LEN`] bytes of a JSON object with a stamp,
/// then held to what a change to the expansion writes. A link at it or above it, an entry that is
/// no regular file, and a file the system will not let be read are journals that cannot be read.
/// Nothing is written.
pub(crate) fn read_journal(root: &Path, expansion: Expansion, running: &Version) -> JournalRead {
    let path = root
        .join(STATE_DIR)
        .join(JOURNAL_DIR)
        .join(journal_name(expansion));
    let unreadable = |detail: &dyn std::fmt::Display| {
        JournalRead::Unreadable(format!("{}: {detail}", path.display()).into())
    };
    let object = match read_json_bounded::<Map<String, Value>>(&path, MAX_JSON_LEN) {
        Ok(object) => object,
        Err(FilesError::Io { source, .. }) if is_absent(&source) => return JournalRead::Absent,
        Err(error) => return JournalRead::Unreadable(error.to_string().into()),
    };
    let stamp = match stamp_of(&object) {
        Ok(stamp) => stamp,
        Err(error) => return unreadable(&error),
    };
    if access(&stamp, JOURNAL_SCHEMA, running) == Access::ReadOnly {
        return JournalRead::Later;
    }
    match ExpansionJournal::from_object(&object, expansion) {
        Ok(journal) => JournalRead::Held(Box::new(journal)),
        Err(detail) => unreadable(&detail),
    }
}

/// The names of the journal's list `key`, `names`, each one the launcher owns in an expansion's
/// folder and none twice, in their order.
fn owned_names<'a>(key: &str, names: &'a [String]) -> Result<Vec<&'a str>, String> {
    let mut seen = BTreeSet::new();
    names
        .iter()
        .map(|name| {
            if !OWNED_NAMES.contains(&name.as_str()) {
                return Err(format!("its {key} name {name:?} is none the launcher owns"));
            }
            if !seen.insert(name.as_str()) {
                return Err(format!("its {key} lists {name:?} twice"));
            }
            Ok(name.as_str())
        })
        .collect()
}

/// Whether `name` is one of an expansion's two tree folders.
fn is_tree(name: &str) -> bool {
    TreeName::named(name).is_some()
}

#[cfg(test)]
pub(in crate::expansions) mod tests {
    use std::fs;
    use std::path::Path;
    use std::time::{Duration, UNIX_EPOCH};

    use gdl_extract::Expansion;
    use gdl_fixtures::{link_folder, pretty_json};
    use gdl_media::{ByteOrder, Sha1Digest, Sha256Digest};
    use gdl_release::Version;
    use serde_json::{Map, Value, json};

    use gdl_files::{pending_path, state_json};

    use super::{
        ExpansionChange, ExpansionJournal, ExpansionPhase, JournalFile, JournalRead, read_journal,
    };
    use crate::compat::{JOURNAL_SCHEMA, MIN_LAUNCHER};
    use crate::expansions::{
        CartridgeSource, DiscSource, EXPANSION_LAYOUT, EXPANSION_RECEIPT, EXTRACTED, EXTRACTED_OFF,
        ExpansionError, ExpansionReceipt, ExpansionSource, MAX_EXPANSION_RECEIPT_LEN, VerifiedBy,
        journal_name, retired_prefix, staging_prefix,
    };
    use crate::folder::{JOURNAL_DIR, RECEIPT_FILE, STATE_DIR};
    use crate::{INSTALL_JOURNAL, UPDATE_JOURNAL};

    /// When the tests' receipts are written: 2026-12-01T10:03:04Z.
    const WRITTEN_AT: u64 = 1_796_119_384;

    /// The random part of the stagings and retired folders the tests' journals name.
    const RANDOM: &str = "AbC123xy";

    /// The version the tests run the launcher as: the first launcher's.
    pub(in crate::expansions) fn running() -> Version {
        Version::parse(MIN_LAUNCHER).unwrap()
    }

    /// The other expansion than `expansion`.
    pub(in crate::expansions) fn other_than(expansion: Expansion) -> Expansion {
        match expansion {
            Expansion::N64 => Expansion::Dreamcast,
            Expansion::Dreamcast => Expansion::N64,
        }
    }

    /// The receipt an install of `expansion` from a dump of the tests' own writes, by the first
    /// launcher, for a tree whose manifests have the digests `manifests`.
    pub(in crate::expansions) fn receipt_with(
        expansion: Expansion,
        manifests: &[(&str, Sha256Digest)],
    ) -> ExpansionReceipt {
        let (source, verified) = match expansion {
            Expansion::N64 => (
                ExpansionSource::Cartridge(CartridgeSource {
                    name: "legends.z64".to_owned(),
                    size: 64,
                    byte_order: ByteOrder::BigEndian.as_str().to_owned(),
                    sha256: Sha256Digest([1; 32]).hex(),
                    canonical_sha1: Sha1Digest([2; 20]).hex(),
                    canonical_sha256: Sha256Digest([1; 32]).hex(),
                    path: Some("/dumps/legends.z64".to_owned()),
                    other: Map::new(),
                }),
                VerifiedBy::Cartridge,
            ),
            Expansion::Dreamcast => (
                ExpansionSource::Disc(DiscSource {
                    name: "full.cue".to_owned(),
                    sheet: "cue".to_owned(),
                    tracks: vec![("track3.bin".to_owned(), 2352)],
                    product: "T9710N".to_owned(),
                    version: "V1.003".to_owned(),
                    area: "U".to_owned(),
                    path: Some("/dumps/full.cue".to_owned()),
                    other: Map::new(),
                }),
                VerifiedBy::Fingerprints,
            ),
        };
        ExpansionReceipt::installed(
            expansion,
            source,
            verified,
            manifests,
            &running(),
            UNIX_EPOCH + Duration::from_secs(WRITTEN_AT),
            EXPANSION_LAYOUT,
        )
    }

    /// A receipt of `expansion` whose manifests' digests are of no file.
    fn some_receipt(expansion: Expansion) -> ExpansionReceipt {
        let manifests: Vec<_> = expansion
            .manifests()
            .iter()
            .map(|&name| (name, Sha256Digest([7; 32])))
            .collect();
        receipt_with(expansion, &manifests)
    }

    /// The journal a change of the kind `change` to `expansion` writes at the first phase it
    /// reaches: an install of the tree that is on into a folder it made, a repair of that tree
    /// and its receipt, the removal of both, the discard of the tree that is off, the switch off,
    /// and the receipt's changes.
    pub(in crate::expansions) fn shaped(
        change: ExpansionChange,
        expansion: Expansion,
    ) -> ExpansionJournal {
        let names = |names: &[&str]| names.iter().map(|&name| name.to_owned()).collect();
        let staging = Some(format!("{}{RANDOM}", staging_prefix(expansion)));
        let retired = Some(format!("{}{RANDOM}", retired_prefix(expansion)));
        let receipt = Some(some_receipt(expansion));
        let tree_then_receipt: Vec<String> = names(&[EXTRACTED, EXPANSION_RECEIPT]);
        let (phase, staging, retired, retire, publish, receipt) = match change {
            ExpansionChange::Install => (
                ExpansionPhase::Staged,
                staging,
                None,
                Vec::new(),
                tree_then_receipt,
                receipt,
            ),
            ExpansionChange::Repair => (
                ExpansionPhase::Staged,
                staging,
                retired,
                tree_then_receipt.clone(),
                tree_then_receipt,
                receipt,
            ),
            ExpansionChange::Remove => (
                ExpansionPhase::Swapping,
                None,
                retired,
                tree_then_receipt,
                Vec::new(),
                None,
            ),
            ExpansionChange::Discard => (
                ExpansionPhase::Swapping,
                None,
                retired,
                names(&[EXTRACTED_OFF]),
                Vec::new(),
                None,
            ),
            ExpansionChange::Toggle => (
                ExpansionPhase::Swapping,
                None,
                None,
                names(&[EXTRACTED]),
                names(&[EXTRACTED_OFF]),
                None,
            ),
            ExpansionChange::Adopt | ExpansionChange::Check | ExpansionChange::Forget => (
                ExpansionPhase::Swapping,
                staging,
                None,
                Vec::new(),
                names(&[EXPANSION_RECEIPT]),
                receipt,
            ),
        };
        ExpansionJournal {
            schema: JOURNAL_SCHEMA,
            min_launcher: MIN_LAUNCHER.to_owned(),
            phase,
            change,
            platform: expansion.as_str().to_owned(),
            staging,
            retired,
            retire,
            publish,
            made_folder: change == ExpansionChange::Install,
            receipt,
            other: Map::new(),
        }
    }

    /// `journal` as the JSON its file holds.
    pub(in crate::expansions) fn journal_bytes(journal: &ExpansionJournal) -> Vec<u8> {
        pretty_json(&serde_json::to_value(journal).unwrap())
    }

    /// Writes `bytes` as `expansion`'s journal in the installation at `root`, making the state
    /// folder and the journal folder when they are missing.
    pub(in crate::expansions) fn write_journal(root: &Path, expansion: Expansion, bytes: &[u8]) {
        let folder = root.join(STATE_DIR).join(JOURNAL_DIR);
        fs::create_dir_all(&folder).unwrap();
        fs::write(folder.join(journal_name(expansion)), bytes).unwrap();
    }

    /// Something left in an installation that a change refuses: what it is, the rule, and what
    /// lays it out in the installation at the path it is given.
    pub(in crate::expansions) type LeftInFolder = (&'static str, &'static str, fn(&Path));

    /// What another job, or a hand, leaves in an installation that refuses every change to the N64
    /// expansion where the recovery it runs first refuses it, and so its plan by the same rule. A
    /// link at the state folder is refused as taking the installation's lock refuses one, as no
    /// installation the launcher made.
    pub(in crate::expansions) const LEFT_BY_OTHER_JOBS: [LeftInFolder; 6] = [
        (
            "an update journal that cannot be read",
            "journalUnreadable",
            unreadable_update_journal,
        ),
        (
            "an install journal that cannot be read",
            "journalUnreadable",
            unreadable_install_journal,
        ),
        ("a link at the other expansion's journal", "links", |root| {
            link_in_state(
                root,
                &format!("{JOURNAL_DIR}/{}", journal_name(Expansion::Dreamcast)),
            )
        }),
        ("a link at its own journal", "links", |root| {
            link_in_state(
                root,
                &format!("{JOURNAL_DIR}/{}", journal_name(Expansion::N64)),
            )
        }),
        ("a link at the installation's receipt", "links", |root| {
            link_in_state(root, RECEIPT_FILE)
        }),
        (
            "a link at the state folder",
            "baseMissing",
            link_at_state_folder,
        ),
    ];

    /// Writes an update's journal in the installation at `root` that holds a stamp this launcher
    /// may change and a phase, but nothing else an update writes, so that it cannot be read as one.
    fn unreadable_update_journal(root: &Path) {
        let journals = root.join(STATE_DIR).join(JOURNAL_DIR);
        fs::create_dir_all(&journals).unwrap();
        let journal = json!({"schema": 1, "minLauncher": MIN_LAUNCHER, "phase": "extracting"});
        fs::write(journals.join(UPDATE_JOURNAL), pretty_json(&journal)).unwrap();
    }

    /// Writes a fresh install's journal in the installation at `root` that holds a stamp this
    /// launcher may change and nothing else, so that it cannot be read as one.
    fn unreadable_install_journal(root: &Path) {
        let journals = root.join(STATE_DIR).join(JOURNAL_DIR);
        fs::create_dir_all(&journals).unwrap();
        let journal = json!({"schema": 1, "minLauncher": MIN_LAUNCHER});
        fs::write(journals.join(INSTALL_JOURNAL), pretty_json(&journal)).unwrap();
    }

    /// Puts a link at `name`, a path in the state folder of the installation at `root` with `/`
    /// between its names, in place of whatever stood there, leading to an empty folder beside the
    /// installation.
    fn link_in_state(root: &Path, name: &str) {
        let path = root.join(STATE_DIR).join(name);
        fs::create_dir_all(path.parent().unwrap()).unwrap();
        if path.is_file() {
            fs::remove_file(&path).unwrap();
        }
        let elsewhere = root.parent().unwrap().join("linked-from-state");
        fs::create_dir(&elsewhere).unwrap();
        link_folder(&path, &elsewhere).unwrap();
    }

    /// Moves the state folder of the installation at `root` beside the installation and puts a
    /// link to it in its place.
    fn link_at_state_folder(root: &Path) {
        let state = root.join(STATE_DIR);
        let elsewhere = root.parent().unwrap().join("state-elsewhere");
        fs::rename(&state, &elsewhere).unwrap();
        link_folder(&state, &elsewhere).unwrap();
    }

    /// `journal` read back as `expansion`'s, as recovery reads one whose stamp lets it change it.
    fn reads(
        journal: &ExpansionJournal,
        expansion: Expansion,
    ) -> Result<ExpansionJournal, Box<str>> {
        match serde_json::to_value(journal).unwrap() {
            Value::Object(object) => ExpansionJournal::from_object(&object, expansion),
            other => panic!("{other:?}"),
        }
    }

    /// Checks that `journal` cannot be read as `expansion`'s, for the case `what` names.
    #[track_caller]
    fn refused(journal: &ExpansionJournal, expansion: Expansion, what: &str) {
        if let Ok(read) = reads(journal, expansion) {
            panic!("{what}: {read:?}");
        }
    }

    /// The names `names`, as a journal's list holds them.
    fn listed(names: &[&str]) -> Vec<String> {
        names.iter().map(|&name| name.to_owned()).collect()
    }

    #[test]
    fn every_phase_and_change_has_its_word() {
        // The words a journal records them by are the words the reports give them.
        for phase in ExpansionPhase::ALL {
            assert_eq!(serde_json::to_value(phase).unwrap(), json!(phase.as_str()));
        }
        assert_eq!(
            ExpansionPhase::ALL.map(ExpansionPhase::as_str),
            ["staged", "swapping", "rollingBack", "committed"]
        );
        for change in ExpansionChange::ALL {
            assert_eq!(
                serde_json::to_value(change).unwrap(),
                json!(change.as_str())
            );
        }
        assert_eq!(
            ExpansionChange::ALL.map(ExpansionChange::as_str),
            [
                "install", "repair", "remove", "discard", "toggle", "adopt", "check", "forget"
            ]
        );
    }

    #[test]
    fn a_journal_cannot_name_what_the_launcher_does_not_own() {
        for expansion in Expansion::ALL {
            let other = other_than(expansion);
            let base = ExpansionJournal {
                phase: ExpansionPhase::Swapping,
                ..shaped(ExpansionChange::Repair, expansion)
            };
            assert_eq!(reads(&base, expansion).as_ref(), Ok(&base));
            // No list may name anything but the launcher's own names in the expansion's folder,
            // nor one of them in another letter case, nor one twice.
            for name in [
                "saves",
                "../x",
                "Gauntlet",
                "extracted/levels",
                "installation.json",
                "Extracted",
                "",
            ] {
                let mut retire = base.clone();
                retire.retire[0] = name.to_owned();
                refused(&retire, expansion, &format!("retire {name:?}"));
                let mut publish = base.clone();
                publish.publish[0] = name.to_owned();
                refused(&publish, expansion, &format!("publish {name:?}"));
            }
            let twice = ExpansionJournal {
                retire: listed(&[EXTRACTED, EXTRACTED]),
                ..base.clone()
            };
            refused(&twice, expansion, "a name twice");
            // Its folders are the expansion's own, named as its changes name them.
            for staging in [
                format!("stage-{RANDOM}"),
                format!("{}{RANDOM}", staging_prefix(other)),
                format!("{}{RANDOM}", retired_prefix(expansion)),
                format!("{}short", staging_prefix(expansion)),
                format!("install-{RANDOM}"),
            ] {
                let named = ExpansionJournal {
                    staging: Some(staging.clone()),
                    ..base.clone()
                };
                refused(&named, expansion, &staging);
            }
            for retired in [
                format!("retired-launcher-{MIN_LAUNCHER}-{RANDOM}"),
                format!("{}{RANDOM}", retired_prefix(other)),
                format!("{}{RANDOM}", staging_prefix(expansion)),
                "update-backup".to_owned(),
            ] {
                let named = ExpansionJournal {
                    retired: Some(retired.clone()),
                    ..base.clone()
                };
                refused(&named, expansion, &retired);
            }
            // The receipt it publishes is one of the expansion's, and the journal is the
            // expansion's own.
            let foreign_receipt = ExpansionJournal {
                receipt: Some(some_receipt(other)),
                ..base.clone()
            };
            refused(&foreign_receipt, expansion, "the other expansion's receipt");
            let other_platform = ExpansionJournal {
                platform: other.as_str().to_owned(),
                ..base.clone()
            };
            refused(&other_platform, expansion, "the other platform");
            refused(&base, other, "the other expansion's journal");
        }
    }

    #[test]
    fn each_change_holds_to_its_shape() {
        for expansion in Expansion::ALL {
            for change in ExpansionChange::ALL {
                let journal = shaped(change, expansion);
                // Each change stands at the phases it reaches, and at no other: a switch never
                // stands staged, nor an adoption committed.
                let reaches: &[ExpansionPhase] = match change {
                    ExpansionChange::Install | ExpansionChange::Repair => &ExpansionPhase::ALL,
                    ExpansionChange::Remove | ExpansionChange::Discard => &[
                        ExpansionPhase::Swapping,
                        ExpansionPhase::RollingBack,
                        ExpansionPhase::Committed,
                    ],
                    ExpansionChange::Toggle
                    | ExpansionChange::Adopt
                    | ExpansionChange::Check
                    | ExpansionChange::Forget => &[ExpansionPhase::Swapping],
                };
                for phase in ExpansionPhase::ALL {
                    let at = ExpansionJournal {
                        phase,
                        ..journal.clone()
                    };
                    let read = reads(&at, expansion);
                    if reaches.contains(&phase) {
                        assert_eq!(read.as_ref(), Ok(&at), "{change:?} at {phase:?}");
                    } else {
                        assert!(read.is_err(), "{change:?} at {phase:?}: {read:?}");
                    }
                }
            }

            // Every shape each change writes reads.
            let of = |change| shaped(change, expansion);
            let fits = [
                (
                    "an install into a folder that stood",
                    ExpansionJournal {
                        made_folder: false,
                        ..of(ExpansionChange::Install)
                    },
                ),
                (
                    "a repair of a tree that is off",
                    ExpansionJournal {
                        retire: listed(&[EXTRACTED_OFF, EXPANSION_RECEIPT]),
                        publish: listed(&[EXTRACTED_OFF, EXPANSION_RECEIPT]),
                        ..of(ExpansionChange::Repair)
                    },
                ),
                (
                    "a repair of a receipt alone",
                    ExpansionJournal {
                        retire: listed(&[EXPANSION_RECEIPT]),
                        ..of(ExpansionChange::Repair)
                    },
                ),
                (
                    "a replace of a foreign tree",
                    ExpansionJournal {
                        retire: listed(&[EXTRACTED]),
                        ..of(ExpansionChange::Repair)
                    },
                ),
                (
                    "the removal of a conflict",
                    ExpansionJournal {
                        retire: listed(&[EXTRACTED, EXTRACTED_OFF, EXPANSION_RECEIPT]),
                        ..of(ExpansionChange::Remove)
                    },
                ),
                (
                    "the removal of a receipt alone",
                    ExpansionJournal {
                        retire: listed(&[EXPANSION_RECEIPT]),
                        ..of(ExpansionChange::Remove)
                    },
                ),
                (
                    "the discard of the tree that is on",
                    ExpansionJournal {
                        retire: listed(&[EXTRACTED]),
                        ..of(ExpansionChange::Discard)
                    },
                ),
                (
                    "the switch on",
                    ExpansionJournal {
                        retire: listed(&[EXTRACTED_OFF]),
                        publish: listed(&[EXTRACTED]),
                        ..of(ExpansionChange::Toggle)
                    },
                ),
            ];
            for (what, journal) in fits {
                assert_eq!(reads(&journal, expansion).as_ref(), Ok(&journal), "{what}");
            }

            // And none other.
            let retired = of(ExpansionChange::Repair).retired;
            let staging = of(ExpansionChange::Install).staging;
            let broken = [
                (
                    "an install that moves a name aside",
                    ExpansionJournal {
                        retire: listed(&[EXTRACTED]),
                        ..of(ExpansionChange::Install)
                    },
                ),
                (
                    "an install that publishes no receipt",
                    ExpansionJournal {
                        publish: listed(&[EXTRACTED]),
                        ..of(ExpansionChange::Install)
                    },
                ),
                (
                    "an install that publishes its receipt first",
                    ExpansionJournal {
                        publish: listed(&[EXPANSION_RECEIPT, EXTRACTED]),
                        ..of(ExpansionChange::Install)
                    },
                ),
                (
                    "an install of both trees",
                    ExpansionJournal {
                        publish: listed(&[EXTRACTED, EXTRACTED_OFF, EXPANSION_RECEIPT]),
                        ..of(ExpansionChange::Install)
                    },
                ),
                (
                    "an install with a retired folder",
                    ExpansionJournal {
                        retired: retired.clone(),
                        ..of(ExpansionChange::Install)
                    },
                ),
                (
                    "an install without its staging",
                    ExpansionJournal {
                        staging: None,
                        ..of(ExpansionChange::Install)
                    },
                ),
                (
                    "an install without its receipt",
                    ExpansionJournal {
                        receipt: None,
                        ..of(ExpansionChange::Install)
                    },
                ),
                (
                    "a repair that moves nothing aside",
                    ExpansionJournal {
                        retire: Vec::new(),
                        ..of(ExpansionChange::Repair)
                    },
                ),
                (
                    "a repair without its retired folder",
                    ExpansionJournal {
                        retired: None,
                        ..of(ExpansionChange::Repair)
                    },
                ),
                (
                    "a repair that made the expansion's folder",
                    ExpansionJournal {
                        made_folder: true,
                        ..of(ExpansionChange::Repair)
                    },
                ),
                (
                    "a removal that moves nothing",
                    ExpansionJournal {
                        retire: Vec::new(),
                        ..of(ExpansionChange::Remove)
                    },
                ),
                (
                    "a removal that publishes",
                    ExpansionJournal {
                        publish: listed(&[EXPANSION_RECEIPT]),
                        ..of(ExpansionChange::Remove)
                    },
                ),
                (
                    "a removal with a staging",
                    ExpansionJournal {
                        staging,
                        ..of(ExpansionChange::Remove)
                    },
                ),
                (
                    "a removal with a receipt",
                    ExpansionJournal {
                        receipt: Some(some_receipt(expansion)),
                        ..of(ExpansionChange::Remove)
                    },
                ),
                (
                    "a discard of two names",
                    ExpansionJournal {
                        retire: listed(&[EXTRACTED, EXTRACTED_OFF]),
                        ..of(ExpansionChange::Discard)
                    },
                ),
                (
                    "a discard of the receipt",
                    ExpansionJournal {
                        retire: listed(&[EXPANSION_RECEIPT]),
                        ..of(ExpansionChange::Discard)
                    },
                ),
                (
                    "a switch to the same tree",
                    ExpansionJournal {
                        publish: listed(&[EXTRACTED]),
                        ..of(ExpansionChange::Toggle)
                    },
                ),
                (
                    "a switch of the receipt",
                    ExpansionJournal {
                        retire: listed(&[EXPANSION_RECEIPT]),
                        ..of(ExpansionChange::Toggle)
                    },
                ),
                (
                    "a switch with a retired folder",
                    ExpansionJournal {
                        retired,
                        ..of(ExpansionChange::Toggle)
                    },
                ),
                (
                    "a switch that made the expansion's folder",
                    ExpansionJournal {
                        made_folder: true,
                        ..of(ExpansionChange::Toggle)
                    },
                ),
                (
                    "an adoption that publishes a tree",
                    ExpansionJournal {
                        publish: listed(&[EXTRACTED, EXPANSION_RECEIPT]),
                        ..of(ExpansionChange::Adopt)
                    },
                ),
                (
                    "a check that moves a name aside",
                    ExpansionJournal {
                        retire: listed(&[EXPANSION_RECEIPT]),
                        ..of(ExpansionChange::Check)
                    },
                ),
                (
                    "a check without its receipt",
                    ExpansionJournal {
                        receipt: None,
                        ..of(ExpansionChange::Check)
                    },
                ),
                (
                    "a forget without its staging",
                    ExpansionJournal {
                        staging: None,
                        ..of(ExpansionChange::Forget)
                    },
                ),
                (
                    "a forget with a retired folder's name in its staging",
                    ExpansionJournal {
                        staging: of(ExpansionChange::Remove).retired,
                        ..of(ExpansionChange::Forget)
                    },
                ),
            ];
            for (what, journal) in broken {
                refused(&journal, expansion, what);
            }
        }
    }

    #[test]
    fn a_journal_is_read_as_recovery_reads_it() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path();
        let read = |expansion| read_journal(root, expansion, &running());
        // Nothing there, not even the state folder.
        assert_eq!(read(Expansion::N64), JournalRead::Absent);
        // Each expansion's own journal, and only its own.
        let journal = shaped(ExpansionChange::Install, Expansion::N64);
        write_journal(root, Expansion::N64, &journal_bytes(&journal));
        assert_eq!(
            read(Expansion::N64),
            JournalRead::Held(Box::new(journal.clone()))
        );
        assert_eq!(read(Expansion::Dreamcast), JournalRead::Absent);
        // A later launcher's, by its schema or the launcher it asks for, is not read further.
        for (key, later) in [
            ("schema", json!(JOURNAL_SCHEMA + 1)),
            ("minLauncher", json!("9.0.0")),
        ] {
            let mut value = serde_json::to_value(&journal).unwrap();
            value[key] = later;
            value["phase"] = json!("no phase this launcher knows");
            write_journal(root, Expansion::N64, &pretty_json(&value));
            assert_eq!(read(Expansion::N64), JournalRead::Later, "{key}");
        }
        // Anything else that is not a journal this launcher writes cannot be read, and says why.
        let path = root
            .join(STATE_DIR)
            .join(JOURNAL_DIR)
            .join(journal_name(Expansion::N64));
        let other = shaped(ExpansionChange::Install, Expansion::Dreamcast);
        for (what, bytes) in [
            ("not JSON", b"{".to_vec()),
            ("an array", b"[]".to_vec()),
            ("no stamp", b"{}".to_vec()),
            (
                "a stamp alone",
                pretty_json(&json!({"schema": 1, "minLauncher": MIN_LAUNCHER})),
            ),
            ("the other expansion's", journal_bytes(&other)),
        ] {
            write_journal(root, Expansion::N64, &bytes);
            match read(Expansion::N64) {
                JournalRead::Unreadable(detail) => {
                    let shown = path.display().to_string();
                    assert!(detail.contains(&shown), "{what}: {detail}");
                }
                unexpected => panic!("{what}: {unexpected:?}"),
            }
        }
        fs::remove_file(&path).unwrap();
        fs::create_dir(&path).unwrap();
        assert!(
            matches!(read(Expansion::N64), JournalRead::Unreadable(_)),
            "a folder at the journal's name"
        );
    }

    /// The journal of a change of the kind `change` to `expansion` at `phase`, with the
    /// launcher's stamp, moving nothing, through no staging or retired folder, publishing no
    /// receipt and holding no keys beyond the launcher's own: what each test fills in.
    fn journal_of(
        expansion: Expansion,
        phase: ExpansionPhase,
        change: ExpansionChange,
    ) -> ExpansionJournal {
        ExpansionJournal {
            schema: JOURNAL_SCHEMA,
            min_launcher: MIN_LAUNCHER.to_owned(),
            phase,
            change,
            platform: expansion.as_str().to_owned(),
            staging: None,
            retired: None,
            retire: Vec::new(),
            publish: Vec::new(),
            made_folder: false,
            receipt: None,
            other: Map::new(),
        }
    }

    /// Writes `journal` as `expansion`'s through the journal's own writer into a state folder of
    /// the test's own, and gives what the file holds, as text.
    fn written(expansion: Expansion, journal: ExpansionJournal) -> String {
        let dir = tempfile::tempdir().unwrap();
        let file = JournalFile::begin(dir.path(), expansion, journal).unwrap();
        assert_eq!(file.journal().platform, expansion.as_str());
        let path = dir.path().join(JOURNAL_DIR).join(journal_name(expansion));
        String::from_utf8(fs::read(path).unwrap()).unwrap()
    }

    #[test]
    fn an_install_journal_is_byte_for_byte() {
        let receipt = some_receipt(Expansion::N64);
        let journal = ExpansionJournal {
            staging: Some("stage-n64-AbC123xy".to_owned()),
            publish: listed(&[EXTRACTED, EXPANSION_RECEIPT]),
            made_folder: true,
            receipt: Some(receipt.clone()),
            ..journal_of(
                Expansion::N64,
                ExpansionPhase::Staged,
                ExpansionChange::Install,
            )
        };
        // The receipt stands two spaces deeper than in its own file.
        let rendered = state_json(
            &receipt,
            MAX_EXPANSION_RECEIPT_LEN,
            Path::new(EXPANSION_RECEIPT),
        )
        .unwrap();
        let nested = String::from_utf8(rendered)
            .unwrap()
            .trim_end()
            .replace('\n', "\n  ");
        let expected = format!(
            r#"{{
  "schema": 1,
  "minLauncher": "1.0.0-beta",
  "phase": "staged",
  "change": "install",
  "platform": "n64",
  "staging": "stage-n64-AbC123xy",
  "retire": [],
  "publish": [
    "extracted",
    "expansion.json"
  ],
  "madeFolder": true,
  "receipt": {nested}
}}
"#
        );
        assert_eq!(written(Expansion::N64, journal), expected);
    }

    #[test]
    fn a_removal_journal_is_byte_for_byte() {
        let journal = ExpansionJournal {
            retired: Some("retired-dreamcast-Qw3rTy12".to_owned()),
            retire: listed(&[EXTRACTED, EXPANSION_RECEIPT]),
            ..journal_of(
                Expansion::Dreamcast,
                ExpansionPhase::Swapping,
                ExpansionChange::Remove,
            )
        };
        let expected = r#"{
  "schema": 1,
  "minLauncher": "1.0.0-beta",
  "phase": "swapping",
  "change": "remove",
  "platform": "dreamcast",
  "retired": "retired-dreamcast-Qw3rTy12",
  "retire": [
    "extracted",
    "expansion.json"
  ],
  "publish": [],
  "madeFolder": false
}
"#;
        assert_eq!(written(Expansion::Dreamcast, journal), expected);
    }

    #[test]
    fn a_toggle_journal_is_byte_for_byte() {
        let journal = ExpansionJournal {
            retire: listed(&[EXTRACTED]),
            publish: listed(&[EXTRACTED_OFF]),
            ..journal_of(
                Expansion::N64,
                ExpansionPhase::Swapping,
                ExpansionChange::Toggle,
            )
        };
        let expected = r#"{
  "schema": 1,
  "minLauncher": "1.0.0-beta",
  "phase": "swapping",
  "change": "toggle",
  "platform": "n64",
  "retire": [
    "extracted"
  ],
  "publish": [
    "extracted.off"
  ],
  "madeFolder": false
}
"#;
        assert_eq!(written(Expansion::N64, journal), expected);
    }

    #[test]
    fn unknown_keys_are_kept_through_each_phase() {
        let dir = tempfile::tempdir().unwrap();
        let expansion = Expansion::Dreamcast;
        let mut journal = shaped(ExpansionChange::Install, expansion);
        journal
            .other
            .insert("laterKey".to_owned(), json!({"kept": [1, 2]}));
        let path = dir.path().join(JOURNAL_DIR).join(journal_name(expansion));
        let on_disk = || -> Value { serde_json::from_slice(&fs::read(&path).unwrap()).unwrap() };
        let mut file = JournalFile::begin(dir.path(), expansion, journal.clone()).unwrap();
        type Step = fn(&mut JournalFile) -> Result<(), ExpansionError>;
        let steps: [(&str, Step); 3] = [
            ("swapping", JournalFile::swapping),
            ("rollingBack", JournalFile::rolling_back),
            ("committed", JournalFile::committed),
        ];
        assert_eq!(on_disk()["phase"], json!("staged"));
        assert_eq!(on_disk()["laterKey"], json!({"kept": [1, 2]}));
        for (phase, step) in steps {
            step(&mut file).unwrap();
            let read = on_disk();
            assert_eq!(read["phase"], json!(phase));
            assert_eq!(read["laterKey"], json!({"kept": [1, 2]}), "{phase}");
            // What it holds is what it wrote, and reads back as the expansion's journal.
            let Value::Object(object) = read else {
                panic!("{read:?}")
            };
            let back = ExpansionJournal::from_object(&object, expansion).unwrap();
            assert_eq!(&back, file.journal());
            assert_eq!(back.other, journal.other);
        }
    }

    #[test]
    fn a_journal_is_begun_in_its_folder_and_removed_with_its_pending_file() {
        let dir = tempfile::tempdir().unwrap();
        let state = dir.path();
        // The journal folder is made where none stands, and taken where one does.
        let n64 = JournalFile::begin(
            state,
            Expansion::N64,
            shaped(ExpansionChange::Install, Expansion::N64),
        )
        .unwrap();
        let dreamcast = JournalFile::begin(
            state,
            Expansion::Dreamcast,
            shaped(ExpansionChange::Install, Expansion::Dreamcast),
        )
        .unwrap();
        let folder = state.join(JOURNAL_DIR);
        let path = folder.join(journal_name(Expansion::N64));
        assert!(path.is_file());
        assert!(folder.join(journal_name(Expansion::Dreamcast)).is_file());
        // A pending file an interrupted write left goes with the journal; one already gone
        // counts as removed.
        fs::write(pending_path(&path), b"{").unwrap();
        n64.remove().unwrap();
        assert!(!path.exists());
        assert!(!pending_path(&path).exists());
        n64.remove().unwrap();
        assert!(folder.join(journal_name(Expansion::Dreamcast)).is_file());
        dreamcast.remove().unwrap();
        assert_eq!(fs::read_dir(&folder).unwrap().count(), 0);
        // A file in the journal folder's place is refused, and left as it is.
        fs::remove_dir(&folder).unwrap();
        fs::write(&folder, b"not a folder").unwrap();
        let refused = JournalFile::begin(
            state,
            Expansion::N64,
            shaped(ExpansionChange::Install, Expansion::N64),
        );
        match refused {
            Err(ExpansionError::Io { path, .. }) => assert_eq!(path, folder),
            Err(error) => panic!("{error:?}"),
            Ok(_) => panic!("a journal begun beside a file in its folder's place"),
        }
        assert_eq!(fs::read(&folder).unwrap(), b"not a folder");
        // Nothing of the journal stands below it, so nothing is left to remove.
        JournalFile::remove_left(state, Expansion::N64).unwrap();
        assert_eq!(fs::read(&folder).unwrap(), b"not a folder");
    }

    #[test]
    fn what_a_begin_that_failed_left_is_removed() {
        let dir = tempfile::tempdir().unwrap();
        let state = dir.path();
        let folder = state.join(JOURNAL_DIR);
        fs::create_dir(&folder).unwrap();
        let path = folder.join(journal_name(Expansion::Dreamcast));
        let other = folder.join(journal_name(Expansion::N64));
        // A journal renamed into place, and the pending file of one that was not; the other
        // expansion's journal stays.
        fs::write(&path, b"{}").unwrap();
        fs::write(pending_path(&path), b"{").unwrap();
        fs::write(&other, b"{}").unwrap();
        JournalFile::remove_left(state, Expansion::Dreamcast).unwrap();
        assert!(!path.exists());
        assert!(!pending_path(&path).exists());
        assert_eq!(fs::read(&other).unwrap(), b"{}");
        // Nothing left counts as removed.
        JournalFile::remove_left(state, Expansion::Dreamcast).unwrap();
    }

    #[test]
    fn a_phase_whose_write_fails_is_not_taken() {
        let dir = tempfile::tempdir().unwrap();
        let expansion = Expansion::N64;
        let mut file = JournalFile::begin(
            dir.path(),
            expansion,
            shaped(ExpansionChange::Install, expansion),
        )
        .unwrap();
        // A folder in the pending file's place refuses every write, which leaves the journal as
        // it was.
        let path = dir.path().join(JOURNAL_DIR).join(journal_name(expansion));
        let before = fs::read(&path).unwrap();
        fs::create_dir(pending_path(&path)).unwrap();
        type Step = fn(&mut JournalFile) -> Result<(), ExpansionError>;
        let steps: [Step; 3] = [
            JournalFile::swapping,
            JournalFile::rolling_back,
            JournalFile::committed,
        ];
        for step in steps {
            assert!(step(&mut file).is_err());
            assert_eq!(file.journal().phase, ExpansionPhase::Staged);
            assert_eq!(fs::read(&path).unwrap(), before);
        }
        // Written, it is.
        fs::remove_dir(pending_path(&path)).unwrap();
        file.rolling_back().unwrap();
        assert_eq!(file.journal().phase, ExpansionPhase::RollingBack);
        let read: Value = serde_json::from_slice(&fs::read(&path).unwrap()).unwrap();
        assert_eq!(read["phase"], json!("rollingBack"));
    }
}
