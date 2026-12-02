//! What an install or a repair of an expansion makes before it moves anything: a staging in the
//! launcher's state folder holding the new tree at its top under the name it will have in the
//! expansion's folder, with the receipt beside it, every staged folder synced; for a change that
//! puts names aside, the retired folder they go into, its own name synced; and the journal,
//! written as staged, which names both folders and lists every move the swap will make, the
//! receipt it publishes among them. Nothing in the expansion's folder is touched.

use std::path::Path;

use gdl_extract::{
    CheckedDisc, CheckedRom, DISC_MANIFEST, Expansion, N64_MANIFEST, NATIVE_MANIFEST,
    extract_dreamcast, extract_n64,
};
use gdl_files::{Job, PAYLOAD_NAMES, RelPath, Staging};
use gdl_media::Sha256Digest;
use gdl_release::Version;
use serde_json::Map;

use super::journal::{ExpansionChange, ExpansionJournal, ExpansionPhase, JournalFile};
use super::names::{EXPANSION_RECEIPT, TreeName, retired_prefix, staging_prefix};
use super::plan::extract_failure;
use super::receipt::{ExpansionReceipt, ExpansionSource, VerifiedBy};
use super::settings::ExpansionSettings;
use super::{ExpansionError, ExpansionFailure};
use crate::compat::{JOURNAL_SCHEMA, MIN_LAUNCHER};
use crate::faults::FaultPoint;
use crate::install::{Changes, remove_staging};

/// The player's dump a change extracts a tree from, read and checked as an installation holds it.
pub(crate) enum CheckedDump {
    /// An N64 ROM, every file of it decoded.
    Cartridge(CheckedRom),
    /// A Dreamcast disc, open for its files to be read.
    Disc(CheckedDisc),
}

/// The tree a change stages, and what its receipt and journal record of it.
pub(crate) struct NewTree<'a> {
    /// The expansion.
    pub(crate) expansion: Expansion,
    /// Which change it is, as its journal records it.
    pub(crate) change: ExpansionChange,
    /// The tree's name in the expansion's folder.
    pub(crate) tree: TreeName,
    /// The dump it is extracted from, as the receipt records it.
    pub(crate) source: ExpansionSource,
    /// How far the dump was held to what it should be.
    pub(crate) verified: VerifiedBy,
    /// The names the launcher owns that the change puts aside first, in the order of its names.
    pub(crate) retire: &'a [&'static str],
    /// Whether the change makes the expansion's folder, which does not stand.
    pub(crate) made_folder: bool,
    /// The receipt the new one takes the place of, when it reads as this launcher's: the keys it
    /// holds beyond a receipt's own are carried into the new one.
    pub(crate) replaces: Option<&'a ExpansionReceipt>,
    /// The version of the launcher that writes the receipt.
    pub(crate) running: &'a Version,
}

/// What a change has staged, under its journal: the staging and, when it puts names aside, the
/// retired folder, both kept whatever stops the change, so that they go only by the names the
/// journal gives, as it is rolled back, recovered or cleaned up after; and the receipt it
/// publishes.
pub(crate) struct Staged {
    /// The staging, holding the tree and the receipt at its top.
    pub(crate) staging: Staging,
    /// The folder the names put aside go into.
    pub(crate) retired: Option<Staging>,
    /// The journal, at staged.
    pub(crate) journal: JournalFile,
    /// The receipt the change publishes.
    pub(crate) receipt: ExpansionReceipt,
}

/// Stages `new`, extracted from `checked`, in the state folder `state`, its job's cancel looked at
/// and its progress told as `job` says and the world asked through `settings`:
///
/// 1. in the extraction's phases, a staging made with the expansion's prefix and the tree written
///    into it, at its top under its name; then [`FaultPoint::ExpansionStage`] passed;
/// 2. the receipt written beside it, its manifests' digests as the extraction wrote them, its
///    times the settings' clock's and the keys of the receipt it replaces that are beyond a
///    receipt's own carried, and every folder of the staging synced; the stage passed;
/// 3. the cancel looked at once more; then, for a change that puts names aside, a retired folder
///    made with the expansion's prefix and the state folder synced as the settings sync one, so
///    that the retired folder's own name is on disk before the journal names it and anything is
///    moved into it; both kept, and the journal written as staged, listing the names put aside,
///    then the tree and the receipt last. The pass after it is the caller's, which takes the
///    change back from its journal whatever stops it from then on.
///
/// Before the journal a failure or a cancel removes what was made, waiting out a scanner's hold on
/// a file as a removal does: [`Changes::None`], or [`Changes::Kept`] when the system keeps some of
/// it, which the next start sweeps. A journal that cannot be written has moved nothing: the
/// staging and the retired folder go, then whatever the write left of the journal,
/// [`Changes::RolledBack`], or [`Changes::Kept`] when one of them stays.
pub(crate) fn stage(
    state: &Path,
    checked: &mut CheckedDump,
    new: NewTree<'_>,
    job: &Job<'_>,
    settings: &ExpansionSettings<'_>,
) -> Result<Staged, ExpansionFailure> {
    let expansion = new.expansion;
    let mut staging =
        Staging::create_in(state, staging_prefix(expansion)).map_err(|error| ExpansionFailure {
            error: ExpansionError::files(error),
            changes: Changes::None,
        })?;
    // Kept from the start, so that whatever stops the change removes it below, where a removal
    // the system refuses for a moment is tried again and one it keeps refusing is told.
    staging.keep();
    let staged = staged_receipt(&staging, checked, &new, job, settings);
    let receipt = match staged {
        Ok(receipt) => receipt,
        Err(error) => return Err(dropped(error, staging, None)),
    };
    let retired = if new.retire.is_empty() {
        None
    } else {
        match Staging::create_in(state, retired_prefix(expansion)) {
            Ok(mut made) => {
                made.keep();
                Some(made)
            }
            Err(error) => return Err(dropped(ExpansionError::files(error), staging, None)),
        }
    };
    // A rename puts on disk only the folders it changes: the retired folder's own name is put
    // there before the journal names it, so that a crash once names are in it cannot lose them.
    if retired.is_some()
        && let Err(error) = settings.sync_folder(state)
    {
        return Err(dropped(error, staging, retired));
    }
    let journal = ExpansionJournal {
        schema: JOURNAL_SCHEMA,
        min_launcher: MIN_LAUNCHER.to_owned(),
        phase: ExpansionPhase::Staged,
        change: new.change,
        platform: expansion.as_str().to_owned(),
        staging: Some(staging.name().to_owned()),
        retired: retired.as_ref().map(|retired| retired.name().to_owned()),
        retire: new.retire.iter().map(|&name| name.to_owned()).collect(),
        publish: vec![new.tree.as_str().to_owned(), EXPANSION_RECEIPT.to_owned()],
        made_folder: new.made_folder,
        receipt: Some(receipt.clone()),
        other: Map::new(),
    };
    let journal = match JournalFile::begin(state, expansion, journal) {
        Ok(journal) => journal,
        Err(error) => {
            // The stagings first, so that a journal the write left names nothing that stands.
            let removed = remove_staging(staging)
                .and_then(|()| retired.map_or(Ok(()), remove_staging))
                .and_then(|()| JournalFile::remove_left(state, expansion));
            let changes = if removed.is_ok() {
                Changes::RolledBack
            } else {
                Changes::Kept
            };
            return Err(ExpansionFailure { error, changes });
        }
    };
    Ok(Staged {
        staging,
        retired,
        journal,
        receipt,
    })
}

/// Writes the tree of `new`, extracted from `checked`, into `staging`, and its receipt beside it,
/// as the first two steps of [`stage`] say, and gives the receipt once the job's cancel was looked
/// at once more.
fn staged_receipt(
    staging: &Staging,
    checked: &mut CheckedDump,
    new: &NewTree<'_>,
    job: &Job<'_>,
    settings: &ExpansionSettings<'_>,
) -> Result<ExpansionReceipt, ExpansionError> {
    let manifests = extract(checked, staging, new.tree, job)?;
    pass(settings, FaultPoint::ExpansionStage, staging.path())?;
    let mut receipt = ExpansionReceipt::installed(
        new.expansion,
        new.source.clone(),
        new.verified,
        &manifests,
        new.running,
        (settings.clock)(),
        settings.layout,
    );
    if let Some(old) = new.replaces {
        receipt.keep_unknown_keys_of(old);
    }
    receipt
        .stage(staging)
        .and_then(|()| staging.sync_folders())
        .map_err(ExpansionError::files)?;
    pass(settings, FaultPoint::ExpansionStage, staging.path())?;
    // Looked at once more, so that a cancel made as the receipt was staged stops the change
    // before its journal names anything.
    job.cancel.check().map_err(|_| ExpansionError::Cancelled)?;
    Ok(receipt)
}

/// The change's failure for `error`, before its journal named anything: `staging` and the
/// `retired` folder removed, [`Changes::None`], or [`Changes::Kept`] when the system keeps either.
fn dropped(error: ExpansionError, staging: Staging, retired: Option<Staging>) -> ExpansionFailure {
    let removed = remove_staging(staging).and_then(|()| retired.map_or(Ok(()), remove_staging));
    ExpansionFailure {
        error,
        changes: if removed.is_ok() {
            Changes::None
        } else {
            Changes::Kept
        },
    }
}

/// Writes the tree of `checked` into `staging`, at its top under the name of `tree`, and gives the
/// SHA-256 digest of each manifest the extraction wrote, by its name, in the order the
/// expansion's tree holds them.
fn extract(
    checked: &mut CheckedDump,
    staging: &Staging,
    tree: TreeName,
    job: &Job<'_>,
) -> Result<Vec<(&'static str, Sha256Digest)>, ExpansionError> {
    let root = tree_path(tree);
    match checked {
        CheckedDump::Cartridge(rom) => {
            let written = extract_n64(rom, staging, &root, job).map_err(extract_failure)?;
            Ok(vec![(N64_MANIFEST, written.manifest_sha256)])
        }
        CheckedDump::Disc(disc) => {
            let written = extract_dreamcast(disc, staging, &root, job).map_err(extract_failure)?;
            Ok(vec![
                (DISC_MANIFEST, written.disc_manifest_sha256),
                (NATIVE_MANIFEST, written.native_manifest_sha256),
            ])
        }
    }
}

/// The tree's name as a staging's root.
fn tree_path(tree: TreeName) -> RelPath {
    RelPath::parse(tree.as_str(), &PAYLOAD_NAMES)
        .expect("a tree's name is one name the payload's rules take")
}

/// Passes `point` through the settings' fault points, a failure there reported as one at `at`,
/// what the step before it made or changed.
pub(super) fn pass(
    settings: &ExpansionSettings<'_>,
    point: FaultPoint,
    at: &Path,
) -> Result<(), ExpansionError> {
    settings
        .faults
        .pass(point)
        .map_err(|source| ExpansionError::io(at, source))
}

#[cfg(test)]
mod tests {
    use super::tree_path;
    use crate::expansions::{EXTRACTED, EXTRACTED_OFF, TreeName};

    #[test]
    fn each_tree_is_one_name_a_staging_takes() {
        assert_eq!(tree_path(TreeName::On).as_str(), EXTRACTED);
        assert_eq!(tree_path(TreeName::Off).as_str(), EXTRACTED_OFF);
        assert_eq!(tree_path(TreeName::Off).depth(), 1);
    }
}
