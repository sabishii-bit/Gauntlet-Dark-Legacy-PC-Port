//! An expansion's state in an installation, as its card shows it: told from the installation the
//! folder holds, the expansion's journal, what stands at the launcher's names in the expansion's
//! folder, the receipt and the manifests it pins, and the copy of the expansion the game would
//! use. Nothing is made, changed or locked, and whatever goes wrong is a state with its reason.

use std::fmt::Display;
use std::path::Path;

use gdl_extract::Expansion;
use gdl_files::{FilesError, MAX_JSON_LEN, absolute_lexical, is_absent, read_bounded};
use gdl_media::Sha256Digest;
use gdl_release::Version;

use super::ExpansionError;
use super::journal::{ExpansionPhase, JournalRead, read_journal};
use super::look::{Entry, Look, look};
use super::names::{EXPANSION_RECEIPT, TreeName};
use super::receipt::{EXPANSION_LAYOUT, ExpansionReceipt, NewerPart, ReceiptProblem, ReceiptRead};
use crate::catalog::{CopyPlace, UsedCopy, levels_below, maps_in, shadow_report};
use crate::compat::Access;
use crate::folder::InstallFolder;
use crate::inspect::{FolderState, Inspection, InstallationSummary, Relation};

/// How many times, at most, status reads an expansion's names while its journal keeps changing
/// around them; past that, what it read last is judged.
const MOST_NAME_READS: usize = 3;

/// What an expansion's card shows.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ExpansionState {
    /// The launcher owns no name in the expansion's folder, or there is no such folder.
    Absent,
    /// A change to the expansion was left unfinished, or its journal cannot be read.
    Installing,
    /// The expansion's tree is on, and the game uses it.
    On,
    /// The expansion's tree is off: the game passes it by.
    Off,
    /// The tree or its receipt does not hold, or the tree holds no map the game would list.
    Damaged,
    /// The tree is of an earlier layout than the installed release's launcher writes.
    Outdated,
    /// The tree is on and holds maps, but the game would use another copy.
    Shadowed,
    /// A tree stands that the launcher did not write, or something it cannot take stands at one
    /// of its names.
    Foreign,
    /// Both trees stand, on and off.
    Conflict,
    /// A later launcher's state stands, or this launcher is older than the installation.
    Newer,
    /// The folder holds no installation of the launcher's.
    Unavailable,
}

impl ExpansionState {
    /// Every state.
    pub const ALL: [ExpansionState; 11] = [
        ExpansionState::Absent,
        ExpansionState::Installing,
        ExpansionState::On,
        ExpansionState::Off,
        ExpansionState::Damaged,
        ExpansionState::Outdated,
        ExpansionState::Shadowed,
        ExpansionState::Foreign,
        ExpansionState::Conflict,
        ExpansionState::Newer,
        ExpansionState::Unavailable,
    ];

    /// The state's name in the launcher's reports, in camelCase.
    pub fn as_str(self) -> &'static str {
        match self {
            ExpansionState::Absent => "absent",
            ExpansionState::Installing => "installing",
            ExpansionState::On => "on",
            ExpansionState::Off => "off",
            ExpansionState::Damaged => "damaged",
            ExpansionState::Outdated => "outdated",
            ExpansionState::Shadowed => "shadowed",
            ExpansionState::Foreign => "foreign",
            ExpansionState::Conflict => "conflict",
            ExpansionState::Newer => "newer",
            ExpansionState::Unavailable => "unavailable",
        }
    }
}

/// Why an expansion's state is what it is, when a reason decides it.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum StatusReason {
    /// [`ExpansionState::Unavailable`]: no installation of the launcher's is in the folder.
    NoInstallation,
    /// [`ExpansionState::Newer`]: a later launcher wrote the installation's receipt or a journal.
    InstallationNewer,
    /// [`ExpansionState::Newer`]: this launcher is older than the installed release.
    LauncherOlder,
    /// [`ExpansionState::Newer`]: a later launcher wrote the expansion's receipt.
    ReceiptNewer,
    /// [`ExpansionState::Newer`]: the tree is of a later layout than this launcher writes.
    LayoutNewer,
    /// [`ExpansionState::Installing`]: the expansion's journal stands, its change not committed.
    JobLeft,
    /// [`ExpansionState::Installing`]: the expansion's journal cannot be read.
    JournalUnreadable,
    /// [`ExpansionState::Damaged`]: the receipt cannot be read.
    ReceiptUnreadable,
    /// [`ExpansionState::Damaged`]: the receipt stands without a tree.
    TreeMissing,
    /// [`ExpansionState::Damaged`]: a manifest the receipt pins is not at the tree's top.
    ManifestMissing,
    /// [`ExpansionState::Damaged`]: a manifest is not the one the receipt pins.
    ManifestChanged,
    /// [`ExpansionState::Damaged`]: the tree's last check found it damaged.
    LastCheckFailed,
    /// [`ExpansionState::Damaged`]: the tree is on, but holds no map the game would list.
    NoUsableMap,
    /// [`ExpansionState::Foreign`]: a link stands at the expansion's folder or at a name the
    /// launcher owns in it.
    Links,
    /// [`ExpansionState::Foreign`]: what stands at the expansion's folder or at a name the
    /// launcher owns in it is not what the launcher writes there, or the system will not let it be
    /// looked at.
    NotFolder,
}

impl StatusReason {
    /// Every reason.
    pub const ALL: [StatusReason; 15] = [
        StatusReason::NoInstallation,
        StatusReason::InstallationNewer,
        StatusReason::LauncherOlder,
        StatusReason::ReceiptNewer,
        StatusReason::LayoutNewer,
        StatusReason::JobLeft,
        StatusReason::JournalUnreadable,
        StatusReason::ReceiptUnreadable,
        StatusReason::TreeMissing,
        StatusReason::ManifestMissing,
        StatusReason::ManifestChanged,
        StatusReason::LastCheckFailed,
        StatusReason::NoUsableMap,
        StatusReason::Links,
        StatusReason::NotFolder,
    ];

    /// The reason's name in the launcher's reports, in camelCase.
    pub fn as_str(self) -> &'static str {
        match self {
            StatusReason::NoInstallation => "noInstallation",
            StatusReason::InstallationNewer => "installationNewer",
            StatusReason::LauncherOlder => "launcherOlder",
            StatusReason::ReceiptNewer => "receiptNewer",
            StatusReason::LayoutNewer => "layoutNewer",
            StatusReason::JobLeft => "jobLeft",
            StatusReason::JournalUnreadable => "journalUnreadable",
            StatusReason::ReceiptUnreadable => "receiptUnreadable",
            StatusReason::TreeMissing => "treeMissing",
            StatusReason::ManifestMissing => "manifestMissing",
            StatusReason::ManifestChanged => "manifestChanged",
            StatusReason::LastCheckFailed => "lastCheckFailed",
            StatusReason::NoUsableMap => "noUsableMap",
            StatusReason::Links => "links",
            StatusReason::NotFolder => "notFolder",
        }
    }
}

/// An expansion's state in an installation, and what it was told from.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ExpansionStatus {
    /// The expansion.
    pub expansion: Expansion,
    /// What its card shows.
    pub state: ExpansionState,
    /// Why, when a reason decides the state.
    pub reason: Option<StatusReason>,
    /// What decided the state, as technical detail for logs, when there is more to say than the
    /// reason.
    pub detail: Option<String>,
    /// The tree folders that stand, the one that is on first.
    pub trees: Vec<TreeName>,
    /// The receipt, when one reads as this launcher's.
    pub receipt: Option<ExpansionReceipt>,
    /// The names in the expansion's folder that are neither the launcher's nor those in another
    /// letter case alone, in byte order.
    pub unknown_names: Vec<String>,
    /// The names that differ from the launcher's in letter case alone, as entries of their own:
    /// the expansion's folder's beside it, and those of the names it owns in that folder.
    pub variants: Vec<String>,
    /// The copy of the expansion the game would use, if any; none when no installation is there.
    pub used: Option<UsedCopy>,
    /// Whether the expansion's journal stands committed: the change stands, and only cleaning up
    /// after it is left.
    pub cleanup_pending: bool,
}

/// The state of `expansion` in the installation at `root`, for the launcher of version `running`:
/// the first of these that holds decides it.
///
/// - The folder, inspected as [`InstallFolder::inspect`] inspects it: a later launcher's state,
///   its receipt among it whatever journal stands beside it, makes the expansion
///   [`ExpansionState::Newer`], as does a release later than this launcher;
///   no installation of the launcher's there makes it [`ExpansionState::Unavailable`].
/// - The expansion's journal, read as recovery reads it: one that cannot be read, or that stands
///   uncommitted, makes it [`ExpansionState::Installing`]; one committed leaves its cleanup
///   pending.
/// - The launcher's names in the expansion's folder: a link at any of them, or what the launcher
///   does not write there, makes it [`ExpansionState::Foreign`]; none of them standing,
///   [`ExpansionState::Absent`]; a receipt a later launcher wrote, which closes the expansion to
///   every change of this launcher's, [`ExpansionState::Newer`]; and then both trees, whatever
///   else the receipt is, [`ExpansionState::Conflict`].
/// - The receipt: one that cannot be read, or one without a tree, makes it
///   [`ExpansionState::Damaged`]; a tree without one is [`ExpansionState::Foreign`].
/// - The tree and its receipt: a manifest missing or not the one the receipt pins, or a last
///   check that found damage, makes it [`ExpansionState::Damaged`]; a tree of an earlier layout
///   under a launcher of the installed release, [`ExpansionState::Outdated`]; then
///   [`ExpansionState::Off`], or, for a tree that is on, [`ExpansionState::On`] when the game uses
///   it, [`ExpansionState::Damaged`] when it holds no map the game would list, and
///   [`ExpansionState::Shadowed`] when the game would use another copy.
///
/// The copy the game would use is reported in every state but [`ExpansionState::Unavailable`].
/// Nothing is made, changed or locked, so the status is told beside a job, and the tree is never
/// hashed: only the manifests at its top are read.
pub fn status(root: &Path, expansion: Expansion, running: &Version) -> ExpansionStatus {
    status_with(root, expansion, running, EXPANSION_LAYOUT)
}

/// The state of `expansion` as [`status`] tells it, for a launcher that writes trees of the
/// layout `layout`.
pub(crate) fn status_with(
    root: &Path,
    expansion: Expansion,
    running: &Version,
    layout: u64,
) -> ExpansionStatus {
    status_reading(root, expansion, running, layout, &|_| {})
}

/// What status reads of an expansion in turn, which a job beside it may change in between.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum StatusRead {
    /// The expansion's journal.
    Journal,
    /// What stands at the launcher's names in the expansion's folder, and the receipt.
    Names,
}

/// The state of `expansion` as [`status_with`] tells it, calling `reading` before each read of
/// the expansion's journal and of its names, so that a test can move a job on between them.
fn status_reading(
    root: &Path,
    expansion: Expansion,
    running: &Version,
    layout: u64,
    reading: &dyn Fn(StatusRead),
) -> ExpansionStatus {
    let root = absolute_lexical(root).unwrap_or_else(|_| root.to_path_buf());
    let inspection = InstallFolder::inspect(&root, running);
    // A later launcher's state decides before the installation, whatever it holds; its receipt
    // does so too where a journal beside it decides the folder's state.
    let installation = match (inspection.state, &inspection.installation) {
        (FolderState::NewerLauncher, _) => None,
        (_, Some(installation)) if installation.access == Access::ReadOnly => None,
        (_, Some(installation)) => Some(installation),
        (_, None) => {
            return Verdict::of(ExpansionState::Unavailable, StatusReason::NoInstallation)
                .with(folder_state(&inspection))
                .alone(expansion);
        }
    };
    let found = Found::at(&root, expansion, running, layout, reading);
    let verdict = match installation {
        None => Verdict::of(ExpansionState::Newer, StatusReason::InstallationNewer),
        Some(installation) if installation.relation == Relation::Older => {
            Verdict::of(ExpansionState::Newer, StatusReason::LauncherOlder).with(format_args!(
                "the installed release is {}",
                installation.version
            ))
        }
        Some(installation) => found.judge(&root, expansion, installation, layout),
    };
    found.status(expansion, verdict)
}

/// A state, its reason when one decides it, and the detail that tells more.
struct Verdict {
    /// The state.
    state: ExpansionState,
    /// Its reason.
    reason: Option<StatusReason>,
    /// The detail.
    detail: Option<String>,
}

impl Verdict {
    /// The state `state`, for the reason `reason`.
    fn of(state: ExpansionState, reason: StatusReason) -> Verdict {
        Verdict {
            state,
            reason: Some(reason),
            detail: None,
        }
    }

    /// The state `state`, which no reason decides.
    fn plain(state: ExpansionState) -> Verdict {
        Verdict {
            state,
            reason: None,
            detail: None,
        }
    }

    /// The same verdict, with `detail`.
    fn with(self, detail: impl Display) -> Verdict {
        Verdict {
            detail: Some(detail.to_string()),
            ..self
        }
    }

    /// The status of `expansion` this verdict gives where nothing else was looked at.
    fn alone(self, expansion: Expansion) -> ExpansionStatus {
        ExpansionStatus {
            expansion,
            state: self.state,
            reason: self.reason,
            detail: self.detail,
            trees: Vec::new(),
            receipt: None,
            unknown_names: Vec::new(),
            variants: Vec::new(),
            used: None,
            cleanup_pending: false,
        }
    }
}

/// What an expansion's state is told from in an installation of the launcher's.
struct Found {
    /// The expansion's journal.
    journal: JournalRead,
    /// What stands at the launcher's names, or why that could not be looked at.
    looked: Result<Look, ExpansionError>,
    /// The receipt as it reads, when a file stands at its name.
    receipt: Option<Result<ReceiptRead, ReceiptProblem>>,
    /// The copy the game would use.
    used: Option<UsedCopy>,
}

impl Found {
    /// Reads what `expansion`'s state in the installation at `root` is told from, for the
    /// launcher of version `running`, which writes trees of the layout `layout`, calling
    /// `reading` before each read of the journal and of the names.
    ///
    /// The journal is read before the names and again after them, and the names are judged
    /// against the journal only when it read the same both times: a job beside the status that
    /// moved on meanwhile may have moved a name, and the names are then read again, at most
    /// [`MOST_NAME_READS`] times in all.
    fn at(
        root: &Path,
        expansion: Expansion,
        running: &Version,
        layout: u64,
        reading: &dyn Fn(StatusRead),
    ) -> Found {
        reading(StatusRead::Journal);
        let mut journal = read_journal(root, expansion, running);
        let mut reads = 0;
        loop {
            reads += 1;
            reading(StatusRead::Names);
            let looked = look(root, expansion);
            let receipt = looked
                .as_ref()
                .is_ok_and(|looked| looked.receipt == Entry::File)
                .then(|| {
                    let path = root.join(expansion.as_str()).join(EXPANSION_RECEIPT);
                    ExpansionReceipt::read(&path, expansion, running, layout)
                });
            reading(StatusRead::Journal);
            let after = read_journal(root, expansion, running);
            if after == journal || reads == MOST_NAME_READS {
                return Found {
                    journal: after,
                    looked,
                    receipt,
                    used: shadow_report(root, expansion),
                };
            }
            journal = after;
        }
    }

    /// The status of `expansion` that `verdict` gives, with what was found.
    fn status(self, expansion: Expansion, verdict: Verdict) -> ExpansionStatus {
        let looked = self.looked.ok();
        let receipt = match self.receipt {
            Some(Ok(ReceiptRead::Writable(receipt))) => Some(*receipt),
            _ => None,
        };
        let cleanup_pending = matches!(
            &self.journal,
            JournalRead::Held(journal) if journal.phase == ExpansionPhase::Committed
        );
        ExpansionStatus {
            trees: looked.as_ref().map(Look::trees).unwrap_or_default(),
            receipt,
            unknown_names: looked
                .as_ref()
                .map(|looked| looked.unknown.clone())
                .unwrap_or_default(),
            variants: looked
                .map(|looked| looked.all_variants(expansion))
                .unwrap_or_default(),
            used: self.used,
            cleanup_pending,
            ..verdict.alone(expansion)
        }
    }

    /// The verdict on `expansion` in the installation `installation` at `root`, which a launcher
    /// that writes trees of the layout `layout` may change, from its journal on.
    fn judge(
        &self,
        root: &Path,
        expansion: Expansion,
        installation: &InstallationSummary,
        layout: u64,
    ) -> Verdict {
        match &self.journal {
            JournalRead::Unreadable(detail) => {
                return Verdict::of(ExpansionState::Installing, StatusReason::JournalUnreadable)
                    .with(detail);
            }
            JournalRead::Later => {
                return Verdict::of(ExpansionState::Newer, StatusReason::InstallationNewer);
            }
            JournalRead::Held(journal) if journal.phase != ExpansionPhase::Committed => {
                return Verdict::of(ExpansionState::Installing, StatusReason::JobLeft).with(
                    format_args!("{} {}", journal.change.as_str(), journal.phase.as_str()),
                );
            }
            JournalRead::Held(_) | JournalRead::Absent => {}
        }
        let looked = match &self.looked {
            Ok(looked) => looked,
            Err(error) => {
                return Verdict::of(ExpansionState::Foreign, StatusReason::NotFolder).with(error);
            }
        };
        let folder = root.join(expansion.as_str());
        if let Some(verdict) = foreign_entry(looked, &folder) {
            return verdict;
        }
        let trees = looked.trees();
        // A later launcher's receipt closes the expansion to every change of this launcher's,
        // keeping one of two trees among them, so it decides before both trees do; whatever else
        // stands at the receipt's name, both trees are a conflict, which keeping one resolves.
        let receipt = match &self.receipt {
            None | Some(Err(ReceiptProblem::Missing)) => Ok(None),
            Some(Err(ReceiptProblem::Links { path })) => {
                Err(Verdict::of(ExpansionState::Foreign, StatusReason::Links).with(path.display()))
            }
            Some(Err(problem @ ReceiptProblem::Unreadable { .. })) => Err(Verdict::of(
                ExpansionState::Damaged,
                StatusReason::ReceiptUnreadable,
            )
            .with(problem)),
            Some(Ok(ReceiptRead::Newer(NewerPart::Stamp))) => {
                return Verdict::of(ExpansionState::Newer, StatusReason::ReceiptNewer);
            }
            Some(Ok(ReceiptRead::Newer(NewerPart::Layout))) => {
                return Verdict::of(ExpansionState::Newer, StatusReason::LayoutNewer);
            }
            Some(Ok(ReceiptRead::Writable(receipt))) => Ok(Some(receipt)),
        };
        if trees.len() > 1 {
            return Verdict::plain(ExpansionState::Conflict);
        }
        let receipt = match receipt {
            Ok(receipt) => receipt,
            Err(verdict) => return verdict,
        };
        match (receipt, trees.first()) {
            (None, None) => Verdict::plain(ExpansionState::Absent),
            (None, Some(_)) => Verdict::plain(ExpansionState::Foreign),
            (Some(_), None) => Verdict::of(ExpansionState::Damaged, StatusReason::TreeMissing),
            (Some(receipt), Some(&tree)) => {
                self.judge_tree(root, expansion, receipt, tree, installation, layout)
            }
        }
    }

    /// The verdict on `expansion`'s tree `tree` in the installation `installation` at `root`,
    /// with its receipt `receipt`, once neither the journal nor the names decide one.
    fn judge_tree(
        &self,
        root: &Path,
        expansion: Expansion,
        receipt: &ExpansionReceipt,
        tree: TreeName,
        installation: &InstallationSummary,
        layout: u64,
    ) -> Verdict {
        let tree_path = root.join(expansion.as_str()).join(tree.as_str());
        for &name in expansion.manifests() {
            let pinned = receipt.manifests.get(name).map(String::as_str);
            if let Some(verdict) = manifest_verdict(&tree_path.join(name), pinned) {
                return verdict;
            }
        }
        if !receipt.intact {
            return Verdict::of(ExpansionState::Damaged, StatusReason::LastCheckFailed)
                .with(format_args!("checked {}", receipt.checked));
        }
        if receipt.layout < layout && installation.relation == Relation::Same {
            return Verdict::plain(ExpansionState::Outdated)
                .with(format_args!("layout {} of {layout}", receipt.layout));
        }
        if tree == TreeName::Off {
            return Verdict::plain(ExpansionState::Off);
        }
        if self
            .used
            .as_ref()
            .is_some_and(|used| used.place == CopyPlace::Own)
        {
            return Verdict::plain(ExpansionState::On);
        }
        // The game passes over a folder of no usable map and searches on, so a copy it then uses
        // tells nothing of a tree that holds none.
        let levels = levels_below(root, expansion);
        if maps_in(&levels, expansion).is_ok_and(|maps| !maps.is_empty()) {
            Verdict::plain(ExpansionState::Shadowed)
        } else {
            Verdict::of(ExpansionState::Damaged, StatusReason::NoUsableMap).with(levels.display())
        }
    }
}

/// The verdict on what stands at the launcher's names in the expansion's folder `folder`, as
/// `looked` found it, when that decides one: a link at any of them is foreign; nothing at the
/// folder, or none of them in it, is absent; and a folder that is no folder, a tree that is no
/// folder or a receipt that is no file is foreign.
fn foreign_entry(looked: &Look, folder: &Path) -> Option<Verdict> {
    let owned = looked.owned();
    let link = std::iter::once((None, looked.folder))
        .chain(owned.map(|(name, entry)| (Some(name), entry)))
        .find(|&(_, entry)| entry == Entry::Link);
    if let Some((name, _)) = link {
        let path = name.map_or_else(|| folder.to_path_buf(), |name| folder.join(name));
        return Some(
            Verdict::of(ExpansionState::Foreign, StatusReason::Links).with(path.display()),
        );
    }
    match looked.folder {
        Entry::Missing => return Some(Verdict::plain(ExpansionState::Absent)),
        Entry::Folder => {}
        Entry::File | Entry::Other | Entry::Link => {
            return Some(not_folder(folder));
        }
    }
    let wrong = owned.into_iter().find(|&(name, entry)| match entry {
        Entry::Missing | Entry::Link => false,
        Entry::Folder => name == EXPANSION_RECEIPT,
        Entry::File => name != EXPANSION_RECEIPT,
        Entry::Other => true,
    });
    if let Some((name, _)) = wrong {
        return Some(not_folder(&folder.join(name)));
    }
    owned
        .iter()
        .all(|&(_, entry)| entry == Entry::Missing)
        .then(|| Verdict::plain(ExpansionState::Absent))
}

/// The verdict on `path`, where the launcher writes a folder or a file of its own and found
/// something else.
fn not_folder(path: &Path) -> Verdict {
    Verdict::of(ExpansionState::Foreign, StatusReason::NotFolder).with(path.display())
}

/// The verdict on the manifest at `path`, which the receipt pins to the digest `pinned`, when it
/// decides one: nothing there, or something that cannot be read, is a manifest missing; one past
/// the bound of a manifest's bytes, or of another digest, a manifest changed.
fn manifest_verdict(path: &Path, pinned: Option<&str>) -> Option<Verdict> {
    let missing = Verdict::of(ExpansionState::Damaged, StatusReason::ManifestMissing);
    let changed = Verdict::of(ExpansionState::Damaged, StatusReason::ManifestChanged);
    match read_bounded(path, MAX_JSON_LEN) {
        Ok(bytes) if pinned == Some(Sha256Digest::of(&bytes).hex().as_str()) => None,
        Ok(_) | Err(FilesError::TooLarge { .. }) => Some(changed.with(path.display())),
        Err(FilesError::Io { source, .. }) if is_absent(&source) => {
            Some(missing.with(path.display()))
        }
        Err(error) => Some(missing.with(error)),
    }
}

/// What a report tells of the state `inspection` found the folder in: the state's name, and the
/// refusal that decided it when one did.
pub(super) fn folder_state(inspection: &Inspection) -> String {
    match &inspection.detail {
        Some(detail) => format!("{}: {detail}", inspection.state.as_str()),
        None => inspection.state.as_str().to_owned(),
    }
}

#[cfg(test)]
pub(in crate::expansions) mod tests {
    use std::cell::Cell;
    use std::fs;
    use std::path::{Path, PathBuf};

    use gdl_extract::Expansion;
    use gdl_files::{state_json, strip_verbatim};
    use gdl_fixtures::{
        InstallFixture, MapKind, RuntimeFiles, backdate, link_folder, make_alpha_markers, map_at,
        pretty_json, snapshot,
    };
    use gdl_media::Sha256Digest;
    use gdl_release::Version;
    use serde_json::json;
    use tempfile::TempDir;

    use super::{
        ExpansionState, ExpansionStatus, StatusRead, StatusReason, status, status_reading,
        status_with,
    };
    use crate::catalog::{
        ASSETS_FOLDER, CopyPlace, GAME_ASSETS, UsedCopy, below, levels_below, levels_of,
    };
    use crate::compat::{Access, MIN_LAUNCHER};
    use crate::expansions::journal::ExpansionJournal;
    use crate::expansions::journal::tests::{
        journal_bytes, other_than, receipt_with, running, shaped, write_journal,
    };
    use crate::expansions::{
        EXPANSION_LAYOUT, EXPANSION_RECEIPT, EXTRACTED, ExpansionChange, ExpansionPhase,
        ExpansionReceipt, MAX_EXPANSION_RECEIPT_LEN, TreeName, journal_name,
    };
    use crate::folder::{InstallFolder, JOURNAL_DIR, STATE_DIR};
    use crate::inspect::FolderState;
    use crate::test_platform::this_platform;
    use crate::update::UPDATE_JOURNAL;

    /// A release later than the first launcher's.
    const LATER_RELEASE: &str = "1.0.0-beta.1";

    /// The name the maps a test lays out where the game would find them before the launcher's
    /// own go by.
    const STRAY_MAP: &str = "stray";

    fn version(text: &str) -> Version {
        Version::parse(text).unwrap_or_else(|error| panic!("{error}"))
    }

    /// An installation of the standard runtime of `version` for the platform this test program
    /// was built for, as the launcher leaves one, in a folder of a folder of the test's own: the
    /// folder above the installation, where the game would find a copy after the installation's.
    pub(in crate::expansions) fn installation_of(version: &str) -> (TempDir, PathBuf) {
        let dir = tempfile::tempdir().unwrap();
        let runtime = RuntimeFiles::standard(this_platform().as_str(), version);
        let fixture = InstallFixture::write(&dir.path().join("install"), runtime).unwrap();
        (dir, fixture.root)
    }

    /// An installation of the standard runtime of the first launcher's version.
    pub(in crate::expansions) fn installation() -> (TempDir, PathBuf) {
        installation_of(MIN_LAUNCHER)
    }

    /// Which kind of map `expansion`'s trees hold.
    fn kind_of(expansion: Expansion) -> MapKind {
        match expansion {
            Expansion::N64 => MapKind::N64,
            Expansion::Dreamcast => MapKind::Dreamcast,
        }
    }

    /// The maps the tests lay out in `expansion`'s trees.
    fn maps_of(expansion: Expansion) -> [&'static str; 2] {
        match expansion {
            Expansion::N64 => ["mount1", "tower2"],
            Expansion::Dreamcast => ["levela1", "levelt1"],
        }
    }

    /// The folder of `expansion`'s tree `tree` in the installation at `root`.
    fn tree_at(root: &Path, expansion: Expansion, tree: TreeName) -> PathBuf {
        root.join(expansion.as_str()).join(tree.as_str())
    }

    /// Where the game looks for `expansion`'s maps in its tree at `top`.
    fn levels_in(top: &Path, expansion: Expansion) -> PathBuf {
        let own = format!("{}/{EXTRACTED}/", expansion.as_str());
        below(top, levels_of(expansion).strip_prefix(&own).unwrap())
    }

    /// Lays out `expansion`'s tree `tree` in the installation at `root` as an install leaves one:
    /// each of its manifests at its top, holding words of the test's own, and its maps where the
    /// game looks for them. Gives the receipt an install of it writes.
    fn lay_tree(root: &Path, expansion: Expansion, tree: TreeName) -> ExpansionReceipt {
        let top = tree_at(root, expansion, tree);
        fs::create_dir_all(&top).unwrap();
        let manifests: Vec<_> = expansion
            .manifests()
            .iter()
            .map(|&name| {
                let words = format!("the {name} of a {} tree", expansion.as_str());
                fs::write(top.join(name), &words).unwrap();
                (name, Sha256Digest::of(words.as_bytes()))
            })
            .collect();
        for map in maps_of(expansion) {
            map_at(&levels_in(&top, expansion), map, kind_of(expansion)).unwrap();
        }
        receipt_with(expansion, &manifests)
    }

    /// The path of `expansion`'s receipt in the installation at `root`.
    pub(in crate::expansions) fn receipt_at(root: &Path, expansion: Expansion) -> PathBuf {
        root.join(expansion.as_str()).join(EXPANSION_RECEIPT)
    }

    /// Writes `receipt` as `expansion`'s receipt in the installation at `root`, as the launcher
    /// writes one.
    fn write_receipt(root: &Path, expansion: Expansion, receipt: &ExpansionReceipt) {
        let path = receipt_at(root, expansion);
        let json = state_json(receipt, MAX_EXPANSION_RECEIPT_LEN, &path).unwrap();
        fs::write(path, json).unwrap();
    }

    /// Lays out `expansion`'s tree `tree` with its receipt beside it in the installation at
    /// `root`, as an install leaves them, and gives the receipt.
    pub(in crate::expansions) fn install(
        root: &Path,
        expansion: Expansion,
        tree: TreeName,
    ) -> ExpansionReceipt {
        let receipt = lay_tree(root, expansion, tree);
        write_receipt(root, expansion, &receipt);
        receipt
    }

    /// Lays out a copy of `expansion`'s maps, one map, where the game searching at `folder` finds
    /// it, and gives the folder the maps lie in.
    fn stray_copy(folder: &Path, expansion: Expansion) -> PathBuf {
        let levels = levels_below(folder, expansion);
        map_at(&levels, STRAY_MAP, kind_of(expansion)).unwrap();
        levels
    }

    /// `path` as the game keys a folder it found: canonical, without a verbatim prefix.
    fn canonical(path: &Path) -> PathBuf {
        strip_verbatim(&fs::canonicalize(path).unwrap())
    }

    /// The copy at `levels`, in the place `place`, holding `maps` maps.
    fn copy(levels: &Path, place: CopyPlace, maps: usize) -> Option<UsedCopy> {
        Some(UsedCopy {
            levels: canonical(levels),
            place,
            maps,
        })
    }

    /// The launcher's own tree of `expansion` in the installation at `root`, which the tests lay
    /// out with two maps, as the copy the game uses.
    fn own_copy(root: &Path, expansion: Expansion) -> Option<UsedCopy> {
        copy(&levels_below(root, expansion), CopyPlace::Own, 2)
    }

    /// The status of `expansion` in the folder at `root` for the launcher of version `running`,
    /// which writes trees of the layout `layout`, held to change nothing in the folder or beside
    /// it in the folder above it.
    fn judged_with(
        root: &Path,
        expansion: Expansion,
        running: &Version,
        layout: u64,
    ) -> ExpansionStatus {
        let watched = root.parent().unwrap();
        let before = snapshot(watched).unwrap();
        let status = status_with(root, expansion, running, layout);
        assert_eq!(snapshot(watched).unwrap(), before, "{status:?}");
        status
    }

    /// The status of `expansion` in the folder at `root` for the first launcher, held to change
    /// nothing as [`judged_with`] holds it.
    fn judged(root: &Path, expansion: Expansion) -> ExpansionStatus {
        let watched = root.parent().unwrap();
        let before = snapshot(watched).unwrap();
        let status = status(root, expansion, &running());
        assert_eq!(snapshot(watched).unwrap(), before, "{status:?}");
        status
    }

    /// Checks that `status` is of the state `state`, for the reason `reason`.
    #[track_caller]
    fn assert_state(status: &ExpansionStatus, state: ExpansionState, reason: Option<StatusReason>) {
        assert_eq!((status.state, status.reason), (state, reason), "{status:?}");
    }

    /// What a status of `expansion` holds where nothing of it stands and nothing decides its
    /// state.
    fn nothing_of(expansion: Expansion) -> ExpansionStatus {
        ExpansionStatus {
            expansion,
            state: ExpansionState::Absent,
            reason: None,
            detail: None,
            trees: Vec::new(),
            receipt: None,
            unknown_names: Vec::new(),
            variants: Vec::new(),
            used: None,
            cleanup_pending: false,
        }
    }

    #[test]
    fn every_state_and_reason_has_its_word() {
        assert_eq!(
            ExpansionState::ALL.map(ExpansionState::as_str),
            [
                "absent",
                "installing",
                "on",
                "off",
                "damaged",
                "outdated",
                "shadowed",
                "foreign",
                "conflict",
                "newer",
                "unavailable",
            ]
        );
        assert_eq!(
            StatusReason::ALL.map(StatusReason::as_str),
            [
                "noInstallation",
                "installationNewer",
                "launcherOlder",
                "receiptNewer",
                "layoutNewer",
                "jobLeft",
                "journalUnreadable",
                "receiptUnreadable",
                "treeMissing",
                "manifestMissing",
                "manifestChanged",
                "lastCheckFailed",
                "noUsableMap",
                "links",
                "notFolder",
            ]
        );
    }

    #[test]
    fn a_folder_without_the_expansion_is_absent() {
        let (dir, root) = installation();
        for expansion in Expansion::ALL {
            assert_eq!(judged(&root, expansion), nothing_of(expansion));
        }
        // A folder of the expansion's that holds none of the launcher's names holds no tree.
        let n64 = root.join(Expansion::N64.as_str());
        fs::create_dir(&n64).unwrap();
        fs::write(n64.join("notes.txt"), b"mine").unwrap();
        let status = judged(&root, Expansion::N64);
        assert_eq!(
            status,
            ExpansionStatus {
                unknown_names: vec!["notes.txt".to_owned()],
                ..nothing_of(Expansion::N64)
            }
        );

        // A copy above the installation is the one the game would use.
        for expansion in Expansion::ALL {
            let above = stray_copy(dir.path(), expansion);
            let status = judged(&root, expansion);
            assert_state(&status, ExpansionState::Absent, None);
            assert_eq!(status.used, copy(&above, CopyPlace::Above, 1));
        }
    }

    #[test]
    fn a_receipted_tree_is_on_and_used() {
        let (_dir, root) = installation();
        for expansion in Expansion::ALL {
            let receipt = install(&root, expansion, TreeName::On);
            assert_eq!(
                judged(&root, expansion),
                ExpansionStatus {
                    state: ExpansionState::On,
                    trees: vec![TreeName::On],
                    receipt: Some(receipt),
                    used: own_copy(&root, expansion),
                    ..nothing_of(expansion)
                }
            );
        }
    }

    #[test]
    fn a_switched_off_tree_is_off() {
        let (_dir, root) = installation();
        for expansion in Expansion::ALL {
            let receipt = install(&root, expansion, TreeName::Off);
            assert_eq!(
                judged(&root, expansion),
                ExpansionStatus {
                    state: ExpansionState::Off,
                    trees: vec![TreeName::Off],
                    receipt: Some(receipt),
                    ..nothing_of(expansion)
                }
            );
            // A copy in the game's folder is what the game would use then, and the tree stays
            // off.
            let stray = stray_copy(&root.join(GAME_ASSETS), expansion);
            let status = judged(&root, expansion);
            assert_state(&status, ExpansionState::Off, None);
            assert_eq!(status.used, copy(&stray, CopyPlace::GameFolder, 1));
        }
    }

    #[test]
    fn both_trees_are_a_conflict() {
        let (_dir, root) = installation();
        for expansion in Expansion::ALL {
            let receipt = install(&root, expansion, TreeName::On);
            lay_tree(&root, expansion, TreeName::Off);
            let status = judged(&root, expansion);
            assert_state(&status, ExpansionState::Conflict, None);
            assert_eq!(status.trees, [TreeName::On, TreeName::Off]);
            assert_eq!(status.receipt.as_ref(), Some(&receipt));
            assert_eq!(status.used, own_copy(&root, expansion));
            // Without a receipt, both trees are still both trees.
            fs::remove_file(receipt_at(&root, expansion)).unwrap();
            let status = judged(&root, expansion);
            assert_state(&status, ExpansionState::Conflict, None);
            assert_eq!(status.receipt, None);
            // So they are beside a receipt that cannot be read: the trees decide before it, since
            // keeping one of them resolves them whatever the receipt.
            fs::write(receipt_at(&root, expansion), b"{").unwrap();
            let status = judged(&root, expansion);
            assert_state(&status, ExpansionState::Conflict, None);
            assert_eq!(status.receipt, None);
            // A later launcher's receipt decides before them: it closes the expansion to every
            // change of this launcher's, keeping one of them among them.
            let mut later = serde_json::to_value(&receipt).unwrap();
            later["minLauncher"] = json!("9.0.0");
            fs::write(receipt_at(&root, expansion), pretty_json(&later)).unwrap();
            let status = judged(&root, expansion);
            assert_state(
                &status,
                ExpansionState::Newer,
                Some(StatusReason::ReceiptNewer),
            );
            assert_eq!(status.trees, [TreeName::On, TreeName::Off]);
            assert_eq!(status.receipt, None);
        }
    }

    #[test]
    fn a_tree_without_a_receipt_is_foreign() {
        for tree in [TreeName::On, TreeName::Off] {
            let (_dir, root) = installation();
            for expansion in Expansion::ALL {
                lay_tree(&root, expansion, tree);
                let status = judged(&root, expansion);
                assert_eq!(
                    status,
                    ExpansionStatus {
                        state: ExpansionState::Foreign,
                        trees: vec![tree],
                        // The game uses a tree that is on, whoever wrote it.
                        used: (tree == TreeName::On)
                            .then(|| own_copy(&root, expansion))
                            .flatten(),
                        ..nothing_of(expansion)
                    }
                );
            }
        }
    }

    #[test]
    fn a_receipt_without_a_tree_is_damaged() {
        let (_dir, root) = installation();
        for expansion in Expansion::ALL {
            let receipt = install(&root, expansion, TreeName::On);
            fs::remove_dir_all(tree_at(&root, expansion, TreeName::On)).unwrap();
            assert_eq!(
                judged(&root, expansion),
                ExpansionStatus {
                    state: ExpansionState::Damaged,
                    reason: Some(StatusReason::TreeMissing),
                    receipt: Some(receipt),
                    ..nothing_of(expansion)
                }
            );
        }
    }

    #[test]
    fn a_changed_manifest_is_damaged() {
        let (_dir, root) = installation();
        for expansion in Expansion::ALL {
            install(&root, expansion, TreeName::On);
            let top = tree_at(&root, expansion, TreeName::On);
            for &name in expansion.manifests() {
                let manifest = top.join(name);
                let kept = fs::read(&manifest).unwrap();
                fs::write(&manifest, b"another manifest").unwrap();
                let status = judged(&root, expansion);
                assert_state(
                    &status,
                    ExpansionState::Damaged,
                    Some(StatusReason::ManifestChanged),
                );
                assert_eq!(status.detail, Some(manifest.display().to_string()));
                fs::write(&manifest, kept).unwrap();
            }
            // As it was, it holds.
            assert_state(&judged(&root, expansion), ExpansionState::On, None);
        }
    }

    #[test]
    fn a_missing_manifest_is_damaged() {
        let (_dir, root) = installation();
        for expansion in Expansion::ALL {
            install(&root, expansion, TreeName::On);
            let top = tree_at(&root, expansion, TreeName::On);
            for &name in expansion.manifests() {
                let manifest = top.join(name);
                let kept = fs::read(&manifest).unwrap();
                fs::remove_file(&manifest).unwrap();
                let status = judged(&root, expansion);
                assert_state(
                    &status,
                    ExpansionState::Damaged,
                    Some(StatusReason::ManifestMissing),
                );
                assert_eq!(status.detail, Some(manifest.display().to_string()));
                // A folder in its place is no manifest either.
                fs::create_dir(&manifest).unwrap();
                let status = judged(&root, expansion);
                assert_state(
                    &status,
                    ExpansionState::Damaged,
                    Some(StatusReason::ManifestMissing),
                );
                fs::remove_dir(&manifest).unwrap();
                fs::write(&manifest, kept).unwrap();
            }
        }
    }

    #[test]
    fn a_failed_last_check_is_damaged() {
        let (_dir, root) = installation();
        for expansion in Expansion::ALL {
            let receipt = ExpansionReceipt {
                intact: false,
                ..install(&root, expansion, TreeName::On)
            };
            write_receipt(&root, expansion, &receipt);
            let status = judged(&root, expansion);
            assert_state(
                &status,
                ExpansionState::Damaged,
                Some(StatusReason::LastCheckFailed),
            );
            assert_eq!(status.receipt, Some(receipt));
        }
    }

    #[test]
    fn an_unreadable_receipt_is_damaged() {
        let (_dir, root) = installation();
        for expansion in Expansion::ALL {
            install(&root, expansion, TreeName::On);
            let path = receipt_at(&root, expansion);
            let other = receipt_with(other_than(expansion), &[]);
            for (what, bytes) in [
                ("not JSON", b"{".to_vec()),
                ("no stamp", b"{}".to_vec()),
                (
                    "the other expansion's",
                    pretty_json(&serde_json::to_value(other).unwrap()),
                ),
            ] {
                fs::write(&path, bytes).unwrap();
                let status = judged(&root, expansion);
                assert_state(
                    &status,
                    ExpansionState::Damaged,
                    Some(StatusReason::ReceiptUnreadable),
                );
                let shown = path.display().to_string();
                assert!(
                    status
                        .detail
                        .as_deref()
                        .is_some_and(|detail| detail.contains(&shown)),
                    "{what}: {status:?}"
                );
                assert_eq!(status.receipt, None, "{what}");
                assert_eq!(status.trees, [TreeName::On], "{what}");
            }
        }
    }

    #[test]
    fn an_on_tree_without_a_usable_map_is_damaged() {
        let (dir, root) = installation();
        for expansion in Expansion::ALL {
            install(&root, expansion, TreeName::On);
            let levels = levels_below(&root, expansion);
            fs::remove_dir_all(&levels).unwrap();
            fs::create_dir(&levels).unwrap();
            let status = judged(&root, expansion);
            assert_state(
                &status,
                ExpansionState::Damaged,
                Some(StatusReason::NoUsableMap),
            );
            assert_eq!(status.used, None);
            assert_eq!(status.detail, Some(levels.display().to_string()));

            // The game passes such a tree over and goes on searching, so a copy above the
            // installation is the one it uses, and the tree is no less damaged.
            let above = stray_copy(dir.path(), expansion);
            let status = judged(&root, expansion);
            assert_state(
                &status,
                ExpansionState::Damaged,
                Some(StatusReason::NoUsableMap),
            );
            assert_eq!(status.used, copy(&above, CopyPlace::Above, 1));
        }
    }

    #[test]
    fn a_copy_above_never_shadows_a_usable_tree() {
        let (dir, root) = installation();
        for expansion in Expansion::ALL {
            install(&root, expansion, TreeName::On);
            stray_copy(dir.path(), expansion);
            let status = judged(&root, expansion);
            assert_state(&status, ExpansionState::On, None);
            assert_eq!(status.used, own_copy(&root, expansion));
        }
    }

    #[test]
    fn an_older_layout_of_this_release_is_outdated() {
        let (_dir, root) = installation();
        let later = EXPANSION_LAYOUT + 1;
        for (expansion, tree) in [
            (Expansion::N64, TreeName::On),
            (Expansion::Dreamcast, TreeName::Off),
        ] {
            let receipt = install(&root, expansion, tree);
            let status = judged_with(&root, expansion, &running(), later);
            assert_state(&status, ExpansionState::Outdated, None);
            assert_eq!(status.receipt, Some(receipt));
            // At its own layout it is as it stands.
            assert_eq!(
                judged_with(&root, expansion, &running(), EXPANSION_LAYOUT).state,
                match tree {
                    TreeName::On => ExpansionState::On,
                    TreeName::Off => ExpansionState::Off,
                }
            );
        }
    }

    #[test]
    fn an_older_layout_of_another_release_is_on() {
        // Until the installation is updated to the launcher's release, a tree of the layout that
        // release wrote is as it should be.
        let (_dir, root) = installation();
        for expansion in Expansion::ALL {
            install(&root, expansion, TreeName::On);
            let status = judged_with(
                &root,
                expansion,
                &version(LATER_RELEASE),
                EXPANSION_LAYOUT + 1,
            );
            assert_state(&status, ExpansionState::On, None);
        }
    }

    #[test]
    fn a_newer_receipt_is_newer() {
        let (_dir, root) = installation();
        for expansion in Expansion::ALL {
            let receipt = serde_json::to_value(install(&root, expansion, TreeName::On)).unwrap();
            for (key, later, reason) in [
                ("minLauncher", json!("9.0.0"), StatusReason::ReceiptNewer),
                ("schema", json!(2), StatusReason::ReceiptNewer),
                (
                    "layout",
                    json!(EXPANSION_LAYOUT + 1),
                    StatusReason::LayoutNewer,
                ),
            ] {
                let mut newer = receipt.clone();
                newer[key] = later;
                fs::write(receipt_at(&root, expansion), pretty_json(&newer)).unwrap();
                let status = judged(&root, expansion);
                assert_state(&status, ExpansionState::Newer, Some(reason));
                // A later launcher's receipt is not interpreted.
                assert_eq!(status.receipt, None, "{key}");
                assert_eq!(status.trees, [TreeName::On], "{key}");
            }
        }
    }

    #[test]
    fn a_newer_journal_makes_every_expansion_newer() {
        let (_dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        let later = json!({"schema": 1, "minLauncher": "9.0.0", "phase": "staged"});
        write_journal(&root, Expansion::Dreamcast, &pretty_json(&later));
        for expansion in Expansion::ALL {
            let status = judged(&root, expansion);
            assert_state(
                &status,
                ExpansionState::Newer,
                Some(StatusReason::InstallationNewer),
            );
        }
        // So does an update's of a later schema.
        let journals = root.join(STATE_DIR).join(JOURNAL_DIR);
        fs::remove_dir_all(&journals).unwrap();
        fs::create_dir(&journals).unwrap();
        let update = json!({"schema": 2, "minLauncher": MIN_LAUNCHER});
        fs::write(journals.join(UPDATE_JOURNAL), pretty_json(&update)).unwrap();
        for expansion in Expansion::ALL {
            let status = judged(&root, expansion);
            assert_state(
                &status,
                ExpansionState::Newer,
                Some(StatusReason::InstallationNewer),
            );
        }
    }

    #[test]
    fn a_later_receipt_beside_a_journal_makes_every_expansion_newer() {
        // A journal of this launcher's beside a later launcher's receipt decides the folder's
        // state, but the installation stays the later launcher's to change, and so does every
        // expansion in it.
        let dir = tempfile::tempdir().unwrap();
        let runtime = RuntimeFiles::standard(this_platform().as_str(), MIN_LAUNCHER);
        let fixture = InstallFixture::write(&dir.path().join("install"), runtime).unwrap();
        let root = &fixture.root;
        install(root, Expansion::N64, TreeName::On);
        let mut receipt = fixture.receipt();
        receipt["minLauncher"] = json!("9.0.0");
        fixture.write_receipt(&receipt).unwrap();
        let journals = root.join(STATE_DIR).join(JOURNAL_DIR);
        fs::create_dir_all(&journals).unwrap();
        let update = journals.join(UPDATE_JOURNAL);
        let staged = json!({"schema": 1, "minLauncher": MIN_LAUNCHER, "phase": "staged"});
        fs::write(&update, pretty_json(&staged)).unwrap();
        let inspection = InstallFolder::inspect(root, &running());
        assert_eq!(inspection.state, FolderState::Pending, "{inspection:?}");
        let access = inspection
            .installation
            .map(|installation| installation.access);
        assert_eq!(access, Some(Access::ReadOnly));
        for expansion in Expansion::ALL {
            let status = judged(root, expansion);
            assert_state(
                &status,
                ExpansionState::Newer,
                Some(StatusReason::InstallationNewer),
            );
        }
        // So does an expansion's own journal, which a later launcher's change would finish.
        fs::remove_file(&update).unwrap();
        let journal = shaped(ExpansionChange::Install, Expansion::Dreamcast);
        write_journal(root, Expansion::Dreamcast, &journal_bytes(&journal));
        for expansion in Expansion::ALL {
            let status = judged(root, expansion);
            assert_state(
                &status,
                ExpansionState::Newer,
                Some(StatusReason::InstallationNewer),
            );
        }
    }

    #[test]
    fn an_older_launcher_sees_newer() {
        let (_dir, root) = installation_of(LATER_RELEASE);
        install(&root, Expansion::N64, TreeName::On);
        for expansion in Expansion::ALL {
            let status = judged(&root, expansion);
            assert_state(
                &status,
                ExpansionState::Newer,
                Some(StatusReason::LauncherOlder),
            );
            assert!(
                status
                    .detail
                    .as_deref()
                    .is_some_and(|detail| detail.contains(LATER_RELEASE)),
                "{status:?}"
            );
        }
    }

    #[test]
    fn a_copy_in_the_games_folder_shadows_a_tree_that_is_on() {
        for (folder, place) in [
            (GAME_ASSETS, CopyPlace::GameFolder),
            (ASSETS_FOLDER, CopyPlace::InstallationAssets),
        ] {
            let (_dir, root) = installation();
            for expansion in Expansion::ALL {
                let receipt = install(&root, expansion, TreeName::On);
                let stray = stray_copy(&root.join(folder), expansion);
                assert_eq!(
                    judged(&root, expansion),
                    ExpansionStatus {
                        state: ExpansionState::Shadowed,
                        trees: vec![TreeName::On],
                        receipt: Some(receipt),
                        used: copy(&stray, place, 1),
                        ..nothing_of(expansion)
                    }
                );
            }
        }
    }

    #[test]
    fn a_linked_copy_from_outside_shadows_a_tree_that_is_on() {
        // The game's folder leads, through a link, to maps that lie outside the installation:
        // the game uses them before the launcher's tree, wherever they lie.
        let (dir, root) = installation();
        for expansion in Expansion::ALL {
            install(&root, expansion, TreeName::On);
            let outside = dir.path().join("outside").join(expansion.as_str());
            map_at(&outside, STRAY_MAP, kind_of(expansion)).unwrap();
            let linked = levels_below(&root.join(GAME_ASSETS), expansion);
            fs::create_dir_all(linked.parent().unwrap()).unwrap();
            link_folder(&linked, &outside).unwrap();
            let status = judged(&root, expansion);
            assert_state(&status, ExpansionState::Shadowed, None);
            assert_eq!(status.used, copy(&outside, CopyPlace::Elsewhere, 1));
        }
    }

    #[test]
    fn an_uncommitted_journal_is_installing() {
        let (_dir, root) = installation();
        let receipt = install(&root, Expansion::N64, TreeName::On);
        for (change, phase) in [
            (ExpansionChange::Install, ExpansionPhase::Staged),
            (ExpansionChange::Repair, ExpansionPhase::Swapping),
            (ExpansionChange::Remove, ExpansionPhase::RollingBack),
            (ExpansionChange::Toggle, ExpansionPhase::Swapping),
        ] {
            let journal = shaped(change, Expansion::N64);
            let journal = journal_bytes(&ExpansionJournal { phase, ..journal });
            write_journal(&root, Expansion::N64, &journal);
            assert_eq!(
                judged(&root, Expansion::N64),
                ExpansionStatus {
                    state: ExpansionState::Installing,
                    reason: Some(StatusReason::JobLeft),
                    detail: Some(format!("{} {}", change.as_str(), phase.as_str())),
                    trees: vec![TreeName::On],
                    receipt: Some(receipt.clone()),
                    used: own_copy(&root, Expansion::N64),
                    ..nothing_of(Expansion::N64)
                }
            );
            // The other expansion's state is its own.
            assert_eq!(
                judged(&root, Expansion::Dreamcast),
                nothing_of(Expansion::Dreamcast)
            );
        }
    }

    #[test]
    fn an_unreadable_journal_is_installing_with_its_reason() {
        let (_dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        let path = root
            .join(STATE_DIR)
            .join(JOURNAL_DIR)
            .join(journal_name(Expansion::N64));
        let other = shaped(ExpansionChange::Install, Expansion::Dreamcast);
        for (what, bytes) in [
            (
                "a stamp alone",
                pretty_json(&json!({"schema": 1, "minLauncher": MIN_LAUNCHER})),
            ),
            ("the other expansion's", journal_bytes(&other)),
        ] {
            write_journal(&root, Expansion::N64, &bytes);
            let status = judged(&root, Expansion::N64);
            assert_state(
                &status,
                ExpansionState::Installing,
                Some(StatusReason::JournalUnreadable),
            );
            let shown = path.display().to_string();
            assert!(
                status
                    .detail
                    .as_deref()
                    .is_some_and(|detail| detail.contains(&shown)),
                "{what}: {status:?}"
            );
            assert_eq!(status.used, own_copy(&root, Expansion::N64), "{what}");
            assert_eq!(
                judged(&root, Expansion::Dreamcast),
                nothing_of(Expansion::Dreamcast),
                "{what}"
            );
        }
    }

    #[test]
    fn a_committed_journal_is_cleanup_pending() {
        let (_dir, root) = installation();
        let receipt = install(&root, Expansion::N64, TreeName::On);
        let journal = ExpansionJournal {
            phase: ExpansionPhase::Committed,
            ..shaped(ExpansionChange::Install, Expansion::N64)
        };
        write_journal(&root, Expansion::N64, &journal_bytes(&journal));
        assert_eq!(
            judged(&root, Expansion::N64),
            ExpansionStatus {
                state: ExpansionState::On,
                trees: vec![TreeName::On],
                receipt: Some(receipt),
                used: own_copy(&root, Expansion::N64),
                cleanup_pending: true,
                ..nothing_of(Expansion::N64)
            }
        );
        // A committed removal leaves the expansion absent, its cleanup still pending.
        let removed = ExpansionJournal {
            phase: ExpansionPhase::Committed,
            ..shaped(ExpansionChange::Remove, Expansion::Dreamcast)
        };
        write_journal(&root, Expansion::Dreamcast, &journal_bytes(&removed));
        assert_eq!(
            judged(&root, Expansion::Dreamcast),
            ExpansionStatus {
                cleanup_pending: true,
                ..nothing_of(Expansion::Dreamcast)
            }
        );
    }

    /// The status of `expansion` in the installation at `root` for the first launcher, with
    /// `between` called before each of its reads of the journal and of the names.
    fn read_between(
        root: &Path,
        expansion: Expansion,
        between: &dyn Fn(StatusRead),
    ) -> ExpansionStatus {
        status_reading(root, expansion, &running(), EXPANSION_LAYOUT, between)
    }

    #[test]
    fn a_change_that_ends_while_its_names_are_read_is_told_as_it_ended() {
        // A removal has moved the tree away and not yet the receipt, and it ends just after the
        // names are first read: the receipt goes, and the journal is committed. Told against the
        // journal that then stands, those names would be a receipt without its tree.
        let (_dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        fs::remove_dir_all(tree_at(&root, Expansion::N64, TreeName::On)).unwrap();
        let removal = shaped(ExpansionChange::Remove, Expansion::N64);
        write_journal(&root, Expansion::N64, &journal_bytes(&removal));
        let names_read = Cell::new(false);
        let ended = Cell::new(false);
        let status = read_between(&root, Expansion::N64, &|read| match read {
            StatusRead::Names => names_read.set(true),
            StatusRead::Journal if names_read.get() && !ended.replace(true) => {
                fs::remove_file(receipt_at(&root, Expansion::N64)).unwrap();
                let committed = ExpansionJournal {
                    phase: ExpansionPhase::Committed,
                    ..removal.clone()
                };
                write_journal(&root, Expansion::N64, &journal_bytes(&committed));
            }
            StatusRead::Journal => {}
        });
        assert!(ended.get());
        assert_eq!(
            status,
            ExpansionStatus {
                cleanup_pending: true,
                ..nothing_of(Expansion::N64)
            }
        );
    }

    #[test]
    fn a_change_that_begins_while_status_reads_is_installing() {
        // No change stands as the journal is first read; a removal then begins and moves the tree
        // away before the names are read. The journal read after them tells of the change.
        let (_dir, root) = installation();
        let receipt = install(&root, Expansion::N64, TreeName::On);
        let began = Cell::new(false);
        let status = read_between(&root, Expansion::N64, &|read| {
            if read == StatusRead::Names && !began.replace(true) {
                let removal = shaped(ExpansionChange::Remove, Expansion::N64);
                write_journal(&root, Expansion::N64, &journal_bytes(&removal));
                fs::remove_dir_all(tree_at(&root, Expansion::N64, TreeName::On)).unwrap();
            }
        });
        assert!(began.get());
        assert_eq!(
            status,
            ExpansionStatus {
                state: ExpansionState::Installing,
                reason: Some(StatusReason::JobLeft),
                detail: Some("remove swapping".to_owned()),
                receipt: Some(receipt),
                ..nothing_of(Expansion::N64)
            }
        );
    }

    #[test]
    fn a_link_is_foreign() {
        let (dir, root) = installation();
        let elsewhere = dir.path().join("elsewhere");
        fs::create_dir_all(elsewhere.join(EXTRACTED)).unwrap();
        // A link at the expansion's folder, ...
        let n64 = root.join(Expansion::N64.as_str());
        link_folder(&n64, &elsewhere).unwrap();
        let status = judged(&root, Expansion::N64);
        assert_state(&status, ExpansionState::Foreign, Some(StatusReason::Links));
        assert_eq!(status.detail, Some(n64.display().to_string()));
        // ... and at a name the launcher owns in it.
        let receipt = install(&root, Expansion::Dreamcast, TreeName::Off);
        let linked = tree_at(&root, Expansion::Dreamcast, TreeName::On);
        link_folder(&linked, &elsewhere).unwrap();
        let status = judged(&root, Expansion::Dreamcast);
        assert_state(&status, ExpansionState::Foreign, Some(StatusReason::Links));
        assert_eq!(status.detail, Some(linked.display().to_string()));
        assert_eq!(status.trees, [TreeName::Off]);
        assert_eq!(status.receipt, Some(receipt));
    }

    #[test]
    fn a_name_of_the_wrong_kind_is_foreign() {
        // A file where the expansion's folder should be, ...
        let (_dir, root) = installation();
        let n64 = root.join(Expansion::N64.as_str());
        fs::write(&n64, b"not a folder").unwrap();
        let status = judged(&root, Expansion::N64);
        assert_state(
            &status,
            ExpansionState::Foreign,
            Some(StatusReason::NotFolder),
        );
        assert_eq!(status.detail, Some(n64.display().to_string()));
        // ... a file where a tree should be, and a folder where the receipt should be.
        let tree = tree_at(&root, Expansion::Dreamcast, TreeName::Off);
        fs::create_dir_all(tree.parent().unwrap()).unwrap();
        fs::write(&tree, b"not a tree").unwrap();
        let status = judged(&root, Expansion::Dreamcast);
        assert_state(
            &status,
            ExpansionState::Foreign,
            Some(StatusReason::NotFolder),
        );
        assert_eq!(status.detail, Some(tree.display().to_string()));
        fs::remove_file(&tree).unwrap();
        lay_tree(&root, Expansion::Dreamcast, TreeName::On);
        let receipt = receipt_at(&root, Expansion::Dreamcast);
        fs::create_dir(&receipt).unwrap();
        let status = judged(&root, Expansion::Dreamcast);
        assert_state(
            &status,
            ExpansionState::Foreign,
            Some(StatusReason::NotFolder),
        );
        assert_eq!(status.detail, Some(receipt.display().to_string()));
    }

    #[cfg(unix)]
    #[test]
    fn a_folder_the_system_will_not_let_be_looked_into_is_foreign() {
        // The launcher cannot vouch for what it cannot look at, and no change of its touches it.
        let (_dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        let n64 = root.join(Expansion::N64.as_str());
        let denied = gdl_fixtures::DeniedAccess::deny(&[&n64]).unwrap();
        if fs::read_dir(&n64).is_ok() {
            eprintln!(
                "skipped the folder that cannot be looked into: this user reads any, as root"
            );
            return;
        }
        let status = status(&root, Expansion::N64, &running());
        drop(denied);
        assert_state(
            &status,
            ExpansionState::Foreign,
            Some(StatusReason::NotFolder),
        );
        let detail = status.detail.unwrap_or_default();
        assert!(detail.starts_with(&*n64.display().to_string()), "{detail}");
    }

    // A volume that tells letter case apart holds names that differ only in it; Windows' do not,
    // unless a folder is made to.
    #[cfg(unix)]
    #[test]
    fn a_case_variant_beside_the_launchers_name_is_reported_and_passed_over() {
        let (_dir, root) = installation();
        let receipt = install(&root, Expansion::N64, TreeName::On);
        fs::create_dir(root.join("N64")).unwrap();
        fs::create_dir(root.join("n64").join("Extracted")).unwrap();
        assert_eq!(
            judged(&root, Expansion::N64),
            ExpansionStatus {
                state: ExpansionState::On,
                trees: vec![TreeName::On],
                receipt: Some(receipt),
                variants: vec!["N64".to_owned(), "n64/Extracted".to_owned()],
                used: own_copy(&root, Expansion::N64),
                ..nothing_of(Expansion::N64)
            }
        );
    }

    #[cfg(windows)]
    #[test]
    fn a_case_variant_on_a_case_blind_volume_is_the_launchers() {
        let (_dir, root) = installation();
        fs::create_dir_all(root.join("N64").join("Extracted")).unwrap();
        // Laid out through the launcher's names, which the volume takes for those it holds.
        let receipt = install(&root, Expansion::N64, TreeName::On);
        let names = gdl_fixtures::folder_names(&root.join("N64")).unwrap();
        assert_eq!(names, ["Extracted", EXPANSION_RECEIPT]);
        let status = judged(&root, Expansion::N64);
        assert_state(&status, ExpansionState::On, None);
        assert_eq!(status.receipt, Some(receipt));
        assert_eq!(status.variants, Vec::<String>::new());
        assert_eq!(status.unknown_names, Vec::<String>::new());
        assert_eq!(status.used.map(|used| used.place), Some(CopyPlace::Own));
    }

    #[test]
    fn no_installation_is_unavailable() {
        let dir = tempfile::tempdir().unwrap();
        let empty = dir.path().join("empty");
        fs::create_dir(&empty).unwrap();
        let alpha = dir.path().join("alpha");
        fs::create_dir(&alpha).unwrap();
        make_alpha_markers(&alpha, &["installation.json"]).unwrap();
        // Even a tree the launcher would own, in a folder that is no installation of its own.
        install(&alpha, Expansion::N64, TreeName::On);
        for (root, state) in [(&empty, "empty"), (&alpha, "alphaInstall")] {
            for expansion in Expansion::ALL {
                assert_eq!(
                    judged(root, expansion),
                    ExpansionStatus {
                        state: ExpansionState::Unavailable,
                        reason: Some(StatusReason::NoInstallation),
                        detail: Some(state.to_owned()),
                        ..nothing_of(expansion)
                    }
                );
            }
        }
    }

    #[test]
    fn status_changes_nothing() {
        // A busy installation: a tree on with the player's file beside it and its install's
        // cleanup left, both trees of the other with a receipt that cannot be read, and a copy of
        // each above the installation. Every status is taken twice, and the whole folder above the
        // installation is held to change in nothing, not even in when it was last changed.
        let (dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        fs::write(root.join("n64").join("notes.txt"), b"mine").unwrap();
        let committed = ExpansionJournal {
            phase: ExpansionPhase::Committed,
            ..shaped(ExpansionChange::Install, Expansion::N64)
        };
        write_journal(&root, Expansion::N64, &journal_bytes(&committed));
        install(&root, Expansion::Dreamcast, TreeName::On);
        lay_tree(&root, Expansion::Dreamcast, TreeName::Off);
        fs::write(receipt_at(&root, Expansion::Dreamcast), b"{").unwrap();
        for expansion in Expansion::ALL {
            stray_copy(dir.path(), expansion);
        }
        backdate(dir.path()).unwrap();
        let before = snapshot(dir.path()).unwrap();
        for _ in 0..2 {
            for expansion in Expansion::ALL {
                let status = status(&root, expansion, &running());
                assert_ne!(status.state, ExpansionState::Unavailable, "{status:?}");
            }
        }
        assert_eq!(snapshot(dir.path()).unwrap(), before);
    }
}
