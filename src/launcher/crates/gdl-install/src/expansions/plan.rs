//! What a change to an expansion would do, judged as the change judges it and read without the
//! installation's lock, changing nothing. For an install or a repair from the player's dump: which
//! change the expansion's folder calls for, the tree it publishes, how far the dump is held to
//! what it should be, how many bytes the tree takes and whether the volume of the launcher's state
//! has room for it beside what stands. For any other change: what it would move and what it would
//! leave, and how much the trees it moves hold.

use std::path::{Path, PathBuf};

use gdl_extract::{
    CheckedRom, Expansion, ExtractError, Strictness, TreeBounds, Trust, check_n64,
    measure_dreamcast,
};
use gdl_files::Job;
use gdl_media::{Console, DumpRefusal, MediaError, N64Rom, Source, Verdict, dump_path, identify};
use gdl_release::Version;

use super::judge::{Judged, Judging, judge_unlocked};
use super::look::{TreeSize, tree_size_within};
use super::names::{EXPANSION_RECEIPT, TreeName};
use super::receipt::{MAX_SOURCE_TRACKS, VerifiedBy};
use super::settings::ExpansionSettings;
use super::status::{ExpansionStatus, status_with};
use super::toggle::switched_to;
use super::{ExpansionError, NO_CONSOLE};

/// Which change an install or a repair makes, as the expansion's folder calls for it.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PlannedChange {
    /// An install: the launcher owns no name in the expansion's folder.
    Add,
    /// A repair, or a refresh of a tree of an earlier layout: the expansion's receipt stands.
    Repair,
    /// A replace: a tree stands that the launcher wrote no receipt for, which a repair puts aside.
    Replace,
}

impl PlannedChange {
    /// Every change.
    pub const ALL: [PlannedChange; 3] = [
        PlannedChange::Add,
        PlannedChange::Repair,
        PlannedChange::Replace,
    ];

    /// The change's name in the launcher's reports, in camelCase.
    pub fn as_str(self) -> &'static str {
        match self {
            PlannedChange::Add => "add",
            PlannedChange::Repair => "repair",
            PlannedChange::Replace => "replace",
        }
    }
}

/// How the room on the volume of the launcher's state stands against what a change needs.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum SpaceRule {
    /// There is room for the new tree beside what stands.
    Fits,
    /// There is room for the new tree only once the old one is removed.
    RemoveFirst,
    /// There is no room for the new tree, even were the old one removed.
    Short,
}

impl SpaceRule {
    /// Every rule.
    pub const ALL: [SpaceRule; 3] = [SpaceRule::Fits, SpaceRule::RemoveFirst, SpaceRule::Short];

    /// The rule's name in the launcher's reports, in camelCase.
    pub fn as_str(self) -> &'static str {
        match self {
            SpaceRule::Fits => "fits",
            SpaceRule::RemoveFirst => "removeFirst",
            SpaceRule::Short => "short",
        }
    }
}

/// What an install or a repair of an expansion from the player's dump would do.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ExpansionPlan {
    /// The expansion.
    pub expansion: Expansion,
    /// The change the expansion's folder calls for.
    pub change: PlannedChange,
    /// The tree the change publishes: the one that stands, so that a tree that is off stays off,
    /// or the tree that is on where none stands.
    pub tree: TreeName,
    /// How far the change holds the tree to what it should be.
    pub verified: VerifiedBy,
    /// How many bytes the new tree takes once written.
    pub tree_bytes: u64,
    /// How many bytes the change needs on the volume of the launcher's state: the tree's, the
    /// most its receipt may take, and the room kept free beyond.
    pub needed_bytes: u64,
    /// How many bytes that volume has for this process.
    pub available_bytes: u64,
    /// How many bytes the tree a repair or a replace puts aside holds; none where none stands.
    pub old_bytes: Option<u64>,
    /// How the room stands against what the change needs.
    pub space: SpaceRule,
    /// What stands now; [`ExpansionState::Installing`](super::ExpansionState::Installing) for an
    /// unfinished change, which the job recovers first.
    pub status: ExpansionStatus,
}

/// Plans an install or a repair of `expansion` in the installation at `root` from the dump at
/// `dump`, by the launcher of version `running`, reading without the lock and changing nothing.
///
/// The folder is judged as the change judges it before it reads the dump, and what that refuses
/// refuses the plan: a folder that holds no installation the launcher made or whose state folder
/// cannot hold the lock, what the jobs before left that the recovery the change runs first refuses
/// (a link at a journal or at the receipt, a journal the system will not let be read, a fresh
/// install's, an update's or the expansion's own journal that cannot be read), a later launcher's
/// state, a launcher older than the installed release, a path the game does not reach files
/// below, a link or what the launcher does not write at its names, both trees, a receipt a later
/// launcher wrote, and on Unix a folder on another device than the launcher's state. The dump's
/// path is then read by its names, as the extraction scripts read one, and the dump identified by
/// its content: a container the launcher does not read, or content it does not know, is refused,
/// and so are a dump for another console and a disc whose sheet lists more tracks than a disc
/// holds. A repair or a replace is refused when the dump it reads, or the one its receipt
/// remembers, or the game's save folder, lies inside what it puts aside. The dump is then held to
/// the shipped trust as the change holds it: an N64 ROM read whole and checked, a Dreamcast disc
/// opened and measured, no disc file but SIZES.ROM read. Last, the room on the volume of the
/// launcher's state is measured against what the change needs. Room never refuses a plan: the
/// change does.
pub fn plan(
    root: &Path,
    expansion: Expansion,
    dump: &Path,
    running: &Version,
    job: &Job<'_>,
) -> Result<ExpansionPlan, ExpansionError> {
    plan_with(
        root,
        expansion,
        dump,
        running,
        job,
        &ExpansionSettings::shipped(),
    )
}

/// Plans an install of `expansion` in the installation at `root` from the dump at `dump`, by the
/// launcher of version `running`, as [`install`](fn@super::install) judges one: as [`plan`] plans
/// the change the folder calls for, but where a name the launcher owns stands in the expansion's
/// folder, refused as [`ExpansionError::Present`] once the folder is judged, before the dump is
/// read, as the install refuses it.
pub fn plan_install(
    root: &Path,
    expansion: Expansion,
    dump: &Path,
    running: &Version,
    job: &Job<'_>,
) -> Result<ExpansionPlan, ExpansionError> {
    let settings = ExpansionSettings::shipped();
    plan_asked_with(
        root,
        expansion,
        dump,
        Asked::Install,
        running,
        job,
        &settings,
    )
}

/// Plans a repair of `expansion` in the installation at `root` from the dump at `dump`, by the
/// launcher of version `running`, as [`repair`](fn@super::repair) judges one: as [`plan`] plans
/// the change the folder calls for, but where nothing of the expansion stands, refused as
/// [`ExpansionError::Absent`] once the folder is judged, before the dump is read, as the repair
/// refuses it.
pub fn plan_repair(
    root: &Path,
    expansion: Expansion,
    dump: &Path,
    running: &Version,
    job: &Job<'_>,
) -> Result<ExpansionPlan, ExpansionError> {
    let settings = ExpansionSettings::shipped();
    plan_asked_with(
        root,
        expansion,
        dump,
        Asked::Repair,
        running,
        job,
        &settings,
    )
}

/// Which change from the player's dump a job, or its plan, was asked for.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(super) enum Asked {
    /// An install, where the launcher owns no name in the expansion's folder.
    Install,
    /// A repair of what stands of the expansion: a refresh or a replace among it.
    Repair,
}

impl Asked {
    /// Refuses the change asked of `expansion` when its folder, as `judged` found it, calls for
    /// another: an install of an expansion that stands, [`ExpansionError::Present`] at the first
    /// name of the launcher's that stands, or a repair of one that does not,
    /// [`ExpansionError::Absent`] at the expansion's folder.
    pub(super) fn refuse_other(
        self,
        judged: &Judged,
        expansion: Expansion,
    ) -> Result<(), ExpansionError> {
        let folder = judged.root.join(expansion.as_str());
        match (self, judged.change) {
            (Asked::Install, PlannedChange::Add)
            | (Asked::Repair, PlannedChange::Repair | PlannedChange::Replace) => Ok(()),
            (Asked::Install, PlannedChange::Repair | PlannedChange::Replace) => {
                Err(ExpansionError::Present {
                    path: judged
                        .retire
                        .first()
                        .map_or_else(|| folder.clone(), |name| folder.join(name)),
                })
            }
            (Asked::Repair, PlannedChange::Add) => Err(ExpansionError::Absent { path: folder }),
        }
    }
}

/// Plans the change as [`plan`] does, asking the world beyond the folder through `settings`.
pub(crate) fn plan_with(
    root: &Path,
    expansion: Expansion,
    dump: &Path,
    running: &Version,
    job: &Job<'_>,
    settings: &ExpansionSettings<'_>,
) -> Result<ExpansionPlan, ExpansionError> {
    planned(root, expansion, dump, None, running, job, settings)
}

/// Plans the change `asked` names as [`plan_install`] or [`plan_repair`] does, asking the world
/// beyond the folder through `settings`.
pub(crate) fn plan_asked_with(
    root: &Path,
    expansion: Expansion,
    dump: &Path,
    asked: Asked,
    running: &Version,
    job: &Job<'_>,
    settings: &ExpansionSettings<'_>,
) -> Result<ExpansionPlan, ExpansionError> {
    planned(root, expansion, dump, Some(asked), running, job, settings)
}

/// Plans the change the folder calls for, as [`plan`] does, or where `asked` names the change
/// asked for, refuses it once the folder is judged when the folder calls for the other, before the
/// dump is read, as the job refuses it; asking the world beyond the folder through `settings`.
fn planned(
    root: &Path,
    expansion: Expansion,
    dump: &Path,
    asked: Option<Asked>,
    running: &Version,
    job: &Job<'_>,
    settings: &ExpansionSettings<'_>,
) -> Result<ExpansionPlan, ExpansionError> {
    let judged = judge_unlocked(root, expansion, Judging::NewTree, running, settings)?;
    if let Some(asked) = asked {
        asked.refuse_other(&judged, expansion)?;
    }
    let read = PlayersDump::identify(expansion, dump)?;
    judged.refuse_player_files(expansion, &read.files)?;
    let mode = Strictness::Install(&settings.trust);
    let tree_bytes = read.tree_bytes(&mode, job)?;
    let verified = verified_by(expansion, &settings.trust);
    let room = judged.room(expansion, tree_bytes, settings)?;
    Ok(ExpansionPlan {
        expansion,
        change: judged.change,
        tree: judged.tree,
        verified,
        tree_bytes,
        needed_bytes: room.needed,
        available_bytes: room.available,
        old_bytes: room.old,
        space: room.rule,
        status: status_with(&judged.root, expansion, running, settings.layout),
    })
}

/// A change to an expansion other than an install or a repair, as its plan asks for it.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ChangeRequest {
    /// The expansion removed: every name the launcher owns in its folder, with the folder itself
    /// once nothing else is left in it.
    Remove,
    /// Where both trees stand, the one named kept and the other removed; the receipt and every
    /// other name in the expansion's folder stay, a receipt of this launcher's recording the
    /// check of the tree kept, which is read first since the receipt cannot tell which of the two
    /// trees it was written for.
    Keep(TreeName),
    /// The expansion switched on, when `true`, or off: its tree renamed to the name the game
    /// looks under, or to the one it passes by; the receipt, every file of the tree and every
    /// other name in the expansion's folder stay.
    Enable(bool),
    /// The tree named, or where none is named the one tree that stands, checked against its
    /// manifests, and a Dreamcast tree against the trust's fingerprints too, and the check
    /// recorded in the receipt beside it where the tree stands alone: when it was made, and whether
    /// it found the tree whole.
    Check(Option<TreeName>),
    /// The path of the dump the receipt remembers forgotten; the rest of the receipt, the tree and
    /// every other name in the expansion's folder stay.
    Forget,
    /// The one tree that stands without a receipt, as a tree copied in by hand does, checked
    /// against its manifests, and a Dreamcast tree against the trust's fingerprints too, and once
    /// found whole given a receipt that names no dump; the tree and every other name in the
    /// expansion's folder stay.
    Adopt,
}

/// What a change to an expansion other than an install or a repair would do, judged as its job
/// judges it before it moves anything.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ChangePlan {
    /// The expansion.
    pub expansion: Expansion,
    /// The change asked for.
    pub request: ChangeRequest,
    /// Whether what stands is already as the change asks, so that it would change nothing: the
    /// tree to keep standing alone, the tree a switch asks for standing already, or a receipt that
    /// remembers no dump's path to forget.
    pub nothing_to_do: bool,
    /// The tree the change keeps, checks or adopts, or the one a switch leaves standing; none for
    /// a removal and a forget.
    pub tree: Option<TreeName>,
    /// The names the launcher owns that the change would move, put aside or put anew in place, in
    /// the order of its names: for a check, a forget or an adoption the receipt, when it would
    /// write one, and for keeping one tree the receipt too, after the tree it puts aside, when it
    /// would record the check of the tree kept.
    pub moved: Vec<String>,
    /// The other names in the expansion's folder, which the change would leave as they stand, in
    /// byte order.
    pub kept: Vec<String>,
    /// How much the trees a removal or a discard puts aside hold together, or the tree a check or
    /// an adoption reads holds; none where a removal or a discard puts no tree aside, or where a
    /// walk of a tree it puts aside is refused, and for a switch and a forget, which read no tree.
    pub size: Option<TreeSize>,
    /// What stands now; [`ExpansionState::Installing`](super::ExpansionState::Installing) for an
    /// unfinished change, which the job recovers first.
    pub status: ExpansionStatus,
}

/// Plans the change `request` asks of `expansion` in the installation at `root`, by the launcher
/// of version `running`, reading without the lock and changing nothing, and needing no dump.
///
/// The folder is judged as the change's job judges it before it moves anything, and what that
/// refuses refuses the plan: a folder that holds no installation the launcher made or whose state
/// folder cannot hold the lock, what the jobs before left that the recovery the job runs first
/// refuses (a link at a journal or at the receipt, a journal the system will not let be read, a
/// fresh install's, an update's or the expansion's own journal that cannot be read), a later
/// launcher's state, a launcher older than the installed release, a link or what the launcher does
/// not write at its names, a receipt a later launcher wrote, and on Unix a folder on another device
/// than the launcher's state. A removal is
/// refused where none of the launcher's names stands, where a tree stands that it wrote no receipt
/// for, and where the dump its receipt remembers or the game's save folder lies inside what it
/// moves. Keeping one tree is refused where that tree does not stand, and where the dump the
/// receipt remembers or the game's save folder lies inside the other tree, which it removes; with
/// no other tree standing there is nothing to do; beside a receipt of this launcher's it would
/// read the tree kept and record the check in that receipt. A switch is refused where no tree
/// stands, where both do, where its receipt is missing or cannot be read, and where the dump the
/// receipt remembers or the game's save folder lies inside the tree it renames; with the tree
/// asked for standing already there is nothing to do. A check is refused where the tree it names
/// does not stand, or where it names none, where no tree stands or both do; beside a receipt a
/// later launcher wrote, or one that cannot be read, it would record nothing, nor beside both
/// trees. A forget is refused where no receipt stands and where it cannot be read; with no dump's
/// path remembered there is nothing to do. An adoption is refused where a receipt stands, whether
/// it reads or not, where no tree stands and where both do. The trees a removal or a discard would
/// put aside, or the tree a check or an adoption would read, are then measured: a walk that
/// refuses the tree a check or an adoption reads, or the tree kept that a discard reads, refuses
/// the plan, as it refuses the job, while one that refuses a tree a removal or a discard puts
/// aside, which its job moves without reading, leaves the size untold.
pub fn plan_change(
    root: &Path,
    expansion: Expansion,
    request: ChangeRequest,
    running: &Version,
) -> Result<ChangePlan, ExpansionError> {
    plan_change_with(
        root,
        expansion,
        request,
        running,
        &ExpansionSettings::shipped(),
    )
}

/// Plans the change as [`plan_change`] does, asking the world beyond the folder through
/// `settings`.
pub(crate) fn plan_change_with(
    root: &Path,
    expansion: Expansion,
    request: ChangeRequest,
    running: &Version,
    settings: &ExpansionSettings<'_>,
) -> Result<ChangePlan, ExpansionError> {
    let judged = judge_unlocked(
        root,
        expansion,
        Judging::Request(request),
        running,
        settings,
    )?;
    let remembers = judged
        .receipt
        .as_ref()
        .is_some_and(|receipt| receipt.remembered_path().is_some());
    let (tree, nothing_to_do) = match request {
        ChangeRequest::Remove => (None, false),
        ChangeRequest::Keep(kept) => (Some(kept), judged.retire.is_empty()),
        ChangeRequest::Enable(enabled) => (Some(switched_to(enabled)), judged.retire.is_empty()),
        ChangeRequest::Check(_) | ChangeRequest::Adopt => (Some(judged.tree), false),
        ChangeRequest::Forget => (None, !remembers),
    };
    let size = measured(&judged, expansion, request, TreeBounds::SHIPPED)?;
    // A check writes a receipt where one of this launcher's stands, a forget where it remembers
    // a dump's path, an adoption where none stands, and keeping one tree where it reads the tree
    // kept, as it is judged.
    let writes_receipt = match request {
        ChangeRequest::Check(_) => judged.receipt.is_some(),
        ChangeRequest::Forget => remembers,
        ChangeRequest::Adopt => true,
        ChangeRequest::Keep(_) => judged.keep_reads(),
        ChangeRequest::Remove | ChangeRequest::Enable(_) => false,
    };
    let moved = judged
        .retire
        .iter()
        .copied()
        .chain(writes_receipt.then_some(EXPANSION_RECEIPT))
        .map(str::to_owned)
        .collect();
    Ok(ChangePlan {
        expansion,
        request,
        nothing_to_do,
        tree,
        moved,
        kept: judged.kept.clone(),
        size,
        status: status_with(&judged.root, expansion, running, settings.layout),
    })
}

/// How much of `expansion`'s trees that `judged` found the change `request` reads or puts aside,
/// each counted as [`tree_size`](super::tree_size) counts it with the walk held to `bounds`: the
/// trees a removal or a discard puts aside, together, and none where it puts none aside; the tree
/// a check or an adoption reads; and none for a switch, which renames its tree where it stands,
/// or a forget, which rewrites the receipt alone. A removal and a discard move their trees aside
/// without reading them, so a walk that refuses one leaves their size untold, never refusing a
/// change the job would make; a check and an adoption read their tree as the walk does, and its
/// refusal is theirs, as a walk's of the tree kept is a discard's that reads that tree.
fn measured(
    judged: &Judged,
    expansion: Expansion,
    request: ChangeRequest,
    bounds: TreeBounds,
) -> Result<Option<TreeSize>, ExpansionError> {
    match request {
        ChangeRequest::Remove => Ok(retired_size(judged, expansion, bounds).ok().flatten()),
        ChangeRequest::Keep(_) => {
            if judged.keep_reads() {
                tree_size_within(&judged.root, expansion, judged.tree, bounds)?;
            }
            Ok(retired_size(judged, expansion, bounds).ok().flatten())
        }
        ChangeRequest::Check(_) | ChangeRequest::Adopt => {
            tree_size_within(&judged.root, expansion, judged.tree, bounds).map(Some)
        }
        ChangeRequest::Enable(_) | ChangeRequest::Forget => Ok(None),
    }
}

/// How much the trees of `expansion` that `judged` found the change puts aside hold together, each
/// counted with the walk held to `bounds`; none where it puts no tree aside.
fn retired_size(
    judged: &Judged,
    expansion: Expansion,
    bounds: TreeBounds,
) -> Result<Option<TreeSize>, ExpansionError> {
    let mut total: Option<TreeSize> = None;
    let retired = judged
        .trees
        .iter()
        .filter(|tree| judged.retire.contains(&tree.as_str()));
    for &tree in retired {
        let size = tree_size_within(&judged.root, expansion, tree, bounds)?;
        let sum = total.get_or_insert(TreeSize { files: 0, bytes: 0 });
        sum.files = sum.files.saturating_add(size.files);
        sum.bytes = sum.bytes.saturating_add(size.bytes);
    }
    Ok(total)
}

/// How far an install from a dump of `expansion` held to `trust` holds the tree to what it should
/// be: an N64 ROM by the cartridge's digest; a Dreamcast disc by its files' fingerprints, or by
/// its identity alone under a trust that holds none.
pub(super) fn verified_by(expansion: Expansion, trust: &Trust) -> VerifiedBy {
    match expansion {
        Expansion::N64 => VerifiedBy::Cartridge,
        Expansion::Dreamcast if trust.fingerprints.is_some() => VerifiedBy::Fingerprints,
        Expansion::Dreamcast => VerifiedBy::Identity,
    }
}

/// A dump identified for an expansion, as [`identify_dump`] found it.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct IdentifiedDump {
    /// Where its tree is read from: an N64 ROM, by its path as read, or a Dreamcast disc's sheet.
    pub read_at: PathBuf,
    /// Its files: the ROM, or the sheet and each track file beside it.
    pub files: Vec<PathBuf>,
    /// What identifying it read of it.
    pub source: Source,
}

/// Why a dump is not one an expansion's tree is read from, as [`identify_dump`] found it.
#[derive(Debug, thiserror::Error)]
pub enum IdentifyError {
    /// The dump could not be read or identified, or breaks a rule of its format, or the job was
    /// asked to stop as it was read.
    #[error(transparent)]
    Read(MediaError),
    /// The dump comes in a container the launcher does not read, or is nothing it knows.
    #[error("The dump is refused: {}", .0.as_str())]
    Refused(DumpRefusal),
    /// The dump is for another console than the expansion is extracted from.
    #[error(
        "The dump is for {}, not for this expansion",
        .found.map_or(NO_CONSOLE, Console::as_str)
    )]
    WrongSlot {
        /// The console the dump's content tells, if any.
        found: Option<Console>,
    },
}

impl IdentifyError {
    /// The refusal's stable machine name, in camelCase, for reports and logs: the reader's own
    /// rule, the refusal's name, or `wrongSlot`, as a change refusing the dump names it.
    pub fn rule(&self) -> &'static str {
        match self {
            IdentifyError::Read(error) => error.rule(),
            IdentifyError::Refused(refusal) => refusal.as_str(),
            IdentifyError::WrongSlot { .. } => "wrongSlot",
        }
    }
}

/// Identifies the dump at `dump` for `expansion`, as every change from the player's dump and the
/// extraction into a new folder identify one: its path read by its names as the extraction scripts
/// read one, then its content identified. One in a container the launcher does not read, or of
/// content it does not know, is refused, and one for another console is the wrong slot. Its
/// identity is held to the trust by the check alone, which reads the dump and decides on it.
pub fn identify_dump(expansion: Expansion, dump: &Path) -> Result<IdentifiedDump, IdentifyError> {
    let dump = dump_path(dump);
    let identity = identify(&dump).map_err(IdentifyError::Read)?;
    if let Verdict::Refused(refusal) = identity.verdict
        && refusal.refuses_container()
    {
        return Err(IdentifyError::Refused(refusal));
    }
    let (read_at, files) = match (expansion, &identity.source) {
        (Expansion::N64, Source::N64 { .. }) => (dump.clone(), vec![dump]),
        (Expansion::Dreamcast, Source::Dreamcast { sheet, tracks, .. }) => {
            let folder = sheet.parent().unwrap_or(Path::new("")).to_path_buf();
            let tracks = tracks.iter().map(|track| folder.join(&track.name));
            (
                sheet.clone(),
                std::iter::once(sheet.clone()).chain(tracks).collect(),
            )
        }
        _ => {
            return Err(IdentifyError::WrongSlot {
                found: identity.console,
            });
        }
    };
    Ok(IdentifiedDump {
        read_at,
        files,
        source: identity.source,
    })
}

/// A change's refusal of a dump that [`identify_dump`] did not identify for its expansion,
/// `error`: by the same rule, and a stop the job asked for as the change's own.
fn identify_refusal(error: IdentifyError) -> ExpansionError {
    match error {
        IdentifyError::Read(error) => read_failure(error),
        IdentifyError::Refused(refusal) => ExpansionError::Refused { refusal },
        IdentifyError::WrongSlot { found } => ExpansionError::WrongSlot { found },
    }
}

/// The player's dump for an expansion, as identifying it found it.
pub(super) struct PlayersDump {
    /// Where the change reads it: an N64 ROM, by its path as read, or a Dreamcast disc's sheet.
    pub(super) read_at: PathBuf,
    /// Its files: the ROM, or the sheet and each track file beside it.
    pub(super) files: Vec<PathBuf>,
    /// What identifying it read of it, which the receipt records.
    pub(super) source: Source,
    /// The expansion it is read for.
    expansion: Expansion,
}

impl PlayersDump {
    /// The dump at `dump` for `expansion`, identified as [`identify_dump`] identifies it: one in a
    /// container the launcher does not read, or of content it does not know, is
    /// [`ExpansionError::Refused`], and one for another console [`ExpansionError::WrongSlot`]. A
    /// disc whose sheet lists more tracks than a disc holds is
    /// [`ExpansionError::TooManyTracks`], before anything of it is read past its identity: the
    /// receipt of a tree records every track of its disc, and could not record them all.
    pub(super) fn identify(
        expansion: Expansion,
        dump: &Path,
    ) -> Result<PlayersDump, ExpansionError> {
        let IdentifiedDump {
            read_at,
            files,
            source,
        } = identify_dump(expansion, dump).map_err(identify_refusal)?;
        if let Source::Dreamcast { tracks, .. } = &source
            && tracks.len() > MAX_SOURCE_TRACKS
        {
            return Err(ExpansionError::TooManyTracks {
                tracks: tracks.len(),
            });
        }
        Ok(PlayersDump {
            read_at,
            files,
            source,
            expansion,
        })
    }

    /// How many bytes the dump's tree takes once written, the dump held as `mode` says: an N64
    /// ROM read whole and checked, a Dreamcast disc opened and measured, reading no disc file but
    /// SIZES.ROM.
    pub(super) fn tree_bytes(
        &self,
        mode: &Strictness<'_>,
        job: &Job<'_>,
    ) -> Result<u64, ExpansionError> {
        match self.expansion {
            Expansion::N64 => Ok(self.checked_rom(mode, job)?.bytes()),
            Expansion::Dreamcast => {
                measure_dreamcast(&self.read_at, mode, job).map_err(extract_failure)
            }
        }
    }

    /// The N64 ROM read whole and checked, held as `mode` says.
    pub(super) fn checked_rom(
        &self,
        mode: &Strictness<'_>,
        job: &Job<'_>,
    ) -> Result<CheckedRom, ExpansionError> {
        let rom = N64Rom::open(&self.read_at, job).map_err(read_failure)?;
        check_n64(&rom, mode, job).map_err(extract_failure)
    }
}

/// What a reader's failure to read the dump is: the reader's own, but for a stop the job asked
/// for, which is the change's.
fn read_failure(error: MediaError) -> ExpansionError {
    match error {
        MediaError::Cancelled => ExpansionError::Cancelled,
        error => ExpansionError::Dump(error),
    }
}

/// What a check's or an extraction's failure is: its own, but for a stop the job asked for,
/// which is the change's.
pub(super) fn extract_failure(error: ExtractError) -> ExpansionError {
    match error {
        ExtractError::Cancelled => ExpansionError::Cancelled,
        error => ExpansionError::Extract(error),
    }
}

#[cfg(test)]
mod tests {
    use std::fs;
    use std::io;
    use std::path::{Path, PathBuf};

    use gdl_extract::{
        Expansion, ExtractError, Strictness, TreeBounds, Trust, VerifyError, check_dreamcast,
        check_n64, measure_dreamcast,
    };
    use gdl_files::{Cancel, Job, NoProgress, Volume};
    use gdl_fixtures::{
        DiscSet, RAW_SECTOR, ROM_GAME_CODE_AT, expansion_rom, link_folder, make_alpha_markers,
        pretty_json, set_game_code, snapshot, synthetic_iso,
    };
    use gdl_media::{Console, DumpRefusal, MediaError, N64Rom, Source};
    use serde_json::json;

    use super::{
        ChangePlan, ChangeRequest, ExpansionPlan, IdentifyError, PlannedChange, SpaceRule,
        identify_dump, identify_refusal, measured, plan_change_with, plan_with,
    };
    use crate::destination::FolderChecks;
    use crate::expansions::journal::tests::{journal_bytes, running, shaped, write_journal};
    use crate::expansions::judge::{Judging, judge_change};
    use crate::expansions::remove::tests::newer_receipt;
    use crate::expansions::settings::ExpansionSettings;
    use crate::expansions::status::tests::{install, installation, installation_of, receipt_at};
    use crate::expansions::tests::{
        N64_DUMP, full_disc, test_trust, write_dreamcast_dump, write_n64_dump,
    };
    use crate::expansions::{
        EXPANSION_LAYOUT, EXPANSION_RECEIPT, EXTRACTED, EXTRACTED_OFF, ExpansionChange,
        ExpansionError, ExpansionRefusal, ExpansionState, MAX_EXPANSION_RECEIPT_LEN, PlayerFiles,
        StatusReason, TreeName, TreeSize, VerifiedBy, tree_size,
    };
    use crate::install::SPACE_MARGIN;

    /// A release later than the first launcher's.
    const LATER_RELEASE: &str = "1.0.0-beta.1";

    /// The full set's second data track, which holds DISK.ROM, SIZES.ROM and then X.STR.
    const SECOND_TRACK: &str = "track5.bin";

    /// Where X.STR's first sector begins in the second data track: after the track's 225 sectors
    /// of pregap and the sectors of DISK.ROM and SIZES.ROM.
    const STREAM_SECTOR_AT: usize = (225 + 2) * RAW_SECTOR;

    /// Where a raw sector's user data begins.
    const USER_DATA_AT: usize = 16;

    /// Runs `run` with a job that is never cancelled and tells its progress to no one.
    fn with_job<T>(run: impl FnOnce(&Job<'_>) -> T) -> T {
        let cancel = Cancel::default();
        run(&Job {
            cancel: &cancel,
            progress: &NoProgress,
        })
    }

    /// Plans the change of `expansion` in the installation at `root` from the dump at `dump`, the
    /// dump held to `trust` and the volume answering `available` bytes, held to change nothing in
    /// the folder above the installation, where the tests keep their dumps too.
    fn planned_with(
        root: &Path,
        expansion: Expansion,
        dump: &Path,
        available: u64,
        trust: Trust,
    ) -> Result<ExpansionPlan, ExpansionError> {
        let volume = move |_: &Path| -> io::Result<Volume> {
            Ok(Volume {
                available,
                noexec: false,
            })
        };
        let folders = FolderChecks {
            volume: &volume,
            ..FolderChecks::SHIPPED
        };
        let settings = ExpansionSettings {
            trust,
            folders: &folders,
            ..ExpansionSettings::shipped()
        };
        let watched = root.parent().unwrap();
        let before = snapshot(watched).unwrap();
        let plan = with_job(|job| plan_with(root, expansion, dump, &running(), job, &settings));
        assert_eq!(snapshot(watched).unwrap(), before, "{plan:?}");
        plan
    }

    /// Plans the change as [`planned_with`] does, with room to spare and the tests' trust.
    fn planned(
        root: &Path,
        expansion: Expansion,
        dump: &Path,
    ) -> Result<ExpansionPlan, ExpansionError> {
        planned_with(root, expansion, dump, u64::MAX, test_trust())
    }

    /// Writes the dump the tests give `expansion` into `folder`, and gives its path.
    fn write_dump(folder: &Path, expansion: Expansion) -> PathBuf {
        match expansion {
            Expansion::N64 => write_n64_dump(folder),
            Expansion::Dreamcast => write_dreamcast_dump(&folder.join("disc")),
        }
    }

    /// Checks that `result` failed with an error whose rule is `rule`.
    #[track_caller]
    fn assert_rule(result: &Result<ExpansionPlan, ExpansionError>, rule: &str) {
        match result {
            Err(error) => assert_eq!(error.rule(), rule, "{error:?}"),
            Ok(plan) => panic!("{plan:?}"),
        }
    }

    #[test]
    fn an_n64_plan_counts_the_tree_and_the_margin() {
        let (dir, root) = installation();
        let dump = write_n64_dump(dir.path());
        let plan = planned(&root, Expansion::N64, &dump).unwrap();
        let tree_bytes = with_job(|job| {
            let rom = N64Rom::open(&dump, job).unwrap();
            check_n64(&rom, &Strictness::Script, job).unwrap().bytes()
        });
        let needed = tree_bytes + MAX_EXPANSION_RECEIPT_LEN + SPACE_MARGIN;
        assert_eq!(plan.expansion, Expansion::N64);
        assert_eq!(plan.change, PlannedChange::Add);
        assert_eq!(plan.tree, TreeName::On);
        assert_eq!(plan.verified, VerifiedBy::Cartridge);
        assert_eq!(plan.tree_bytes, tree_bytes);
        assert_eq!(plan.needed_bytes, needed);
        assert_eq!(plan.available_bytes, u64::MAX);
        assert_eq!(plan.old_bytes, None);
        assert_eq!(plan.space, SpaceRule::Fits);
        assert_eq!(plan.status.state, ExpansionState::Absent);
        // Exactly the room it needs fits; a byte less, with nothing to remove, is short.
        let exact = planned_with(&root, Expansion::N64, &dump, needed, test_trust()).unwrap();
        assert_eq!(exact.space, SpaceRule::Fits);
        let short = planned_with(&root, Expansion::N64, &dump, needed - 1, test_trust()).unwrap();
        assert_eq!(short.space, SpaceRule::Short);
        assert_eq!(short.available_bytes, needed - 1);
    }

    #[test]
    fn a_dreamcast_plan_reads_no_disc_file_but_sizes_rom() {
        let (dir, root) = installation();
        // X.STR's first sector, a byte of its user data changed, fails its error detection code.
        let set = full_disc();
        let held = set.file(SECOND_TRACK).contents();
        let at = STREAM_SECTOR_AT + USER_DATA_AT;
        let set: DiscSet = set.patched(SECOND_TRACK, at as u64, &[held[at] ^ 0xFF]);
        let whole = write_dreamcast_dump(&dir.path().join("whole"));
        let broken = {
            let folder = dir.path().join("broken");
            fs::create_dir(&folder).unwrap();
            set.write(&folder).unwrap()
        };
        let trust = test_trust();
        let measured = with_job(|job| {
            check_dreamcast(&whole, &Strictness::Install(&trust), job).unwrap();
            let refused = check_dreamcast(&broken, &Strictness::Install(&trust), job);
            assert!(refused.is_err(), "{refused:?}");
            measure_dreamcast(&whole, &Strictness::Script, job).unwrap()
        });
        let plan = planned(&root, Expansion::Dreamcast, &broken).unwrap();
        assert_eq!(plan.change, PlannedChange::Add);
        assert_eq!(plan.tree_bytes, measured);
        assert_eq!(plan.verified, VerifiedBy::Fingerprints);
        assert_eq!(
            plan.needed_bytes,
            measured + MAX_EXPANSION_RECEIPT_LEN + SPACE_MARGIN
        );
        // A trust without fingerprints holds the disc to its identity alone.
        let identity = Trust {
            fingerprints: None,
            ..test_trust()
        };
        let plan = planned_with(&root, Expansion::Dreamcast, &whole, u64::MAX, identity).unwrap();
        assert_eq!(plan.verified, VerifiedBy::Identity);
        assert_eq!(plan.tree_bytes, measured);
    }

    #[test]
    fn a_repair_short_of_room_beside_the_old_tree_is_remove_first() {
        let (dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        let tree = root.join("n64").join(EXTRACTED);
        fs::write(tree.join("old.bin"), vec![0; 1 << 20]).unwrap();
        let old = tree_size(&root, Expansion::N64, TreeName::On)
            .unwrap()
            .bytes;
        assert!(old > 1 << 20, "{old}");
        let dump = write_n64_dump(dir.path());
        let roomy = planned(&root, Expansion::N64, &dump).unwrap();
        assert_eq!(roomy.change, PlannedChange::Repair);
        assert_eq!(roomy.tree, TreeName::On);
        assert_eq!(roomy.old_bytes, Some(old));
        assert_eq!(roomy.space, SpaceRule::Fits);
        assert_eq!(roomy.status.state, ExpansionState::On);
        let needed = roomy.needed_bytes;
        for available in [needed - 1, needed - old] {
            let plan = planned_with(&root, Expansion::N64, &dump, available, test_trust()).unwrap();
            assert_eq!(plan.space, SpaceRule::RemoveFirst, "{available}");
            assert_eq!(plan.old_bytes, Some(old));
        }
    }

    #[test]
    fn a_repair_short_even_without_it_is_short() {
        let (dir, root) = installation();
        install(&root, Expansion::Dreamcast, TreeName::Off);
        let dump = write_dreamcast_dump(&dir.path().join("disc"));
        let roomy = planned(&root, Expansion::Dreamcast, &dump).unwrap();
        // A tree that is off is repaired as it stands, off.
        assert_eq!(roomy.change, PlannedChange::Repair);
        assert_eq!(roomy.tree, TreeName::Off);
        let old = tree_size(&root, Expansion::Dreamcast, TreeName::Off)
            .unwrap()
            .bytes;
        assert_eq!(roomy.old_bytes, Some(old));
        let available = roomy.needed_bytes - old - 1;
        let plan =
            planned_with(&root, Expansion::Dreamcast, &dump, available, test_trust()).unwrap();
        assert_eq!(plan.space, SpaceRule::Short);
    }

    #[test]
    fn a_receipt_alone_is_repaired_as_a_tree_that_is_on() {
        let (dir, root) = installation();
        install(&root, Expansion::N64, TreeName::Off);
        fs::remove_dir_all(root.join("n64").join(EXTRACTED_OFF)).unwrap();
        let dump = write_n64_dump(dir.path());
        let plan = planned_with(&root, Expansion::N64, &dump, 0, test_trust()).unwrap();
        assert_eq!(plan.change, PlannedChange::Repair);
        assert_eq!(plan.tree, TreeName::On);
        assert_eq!(plan.old_bytes, None);
        // With no tree to remove first, too little room is short.
        assert_eq!(plan.space, SpaceRule::Short);
        assert_eq!(
            (plan.status.state, plan.status.reason),
            (ExpansionState::Damaged, Some(StatusReason::TreeMissing))
        );
    }

    #[test]
    fn a_tree_without_a_receipt_is_replaced_and_an_unreadable_receipt_repaired() {
        let (dir, root) = installation();
        install(&root, Expansion::N64, TreeName::Off);
        let receipt = receipt_at(&root, Expansion::N64);
        fs::remove_file(&receipt).unwrap();
        let dump = write_n64_dump(dir.path());
        let replace = planned(&root, Expansion::N64, &dump).unwrap();
        assert_eq!(replace.change, PlannedChange::Replace);
        assert_eq!(replace.tree, TreeName::Off);
        let old = tree_size(&root, Expansion::N64, TreeName::Off)
            .unwrap()
            .bytes;
        assert_eq!(replace.old_bytes, Some(old));
        assert_eq!(replace.status.state, ExpansionState::Foreign);
        // A receipt that cannot be read is put aside with the tree, as a repair.
        fs::write(&receipt, b"not json").unwrap();
        let repair = planned(&root, Expansion::N64, &dump).unwrap();
        assert_eq!(repair.change, PlannedChange::Repair);
        assert_eq!(repair.tree, TreeName::Off);
        assert_eq!(repair.status.state, ExpansionState::Damaged);
    }

    #[test]
    fn a_synthetic_rom_is_refused_by_the_shipped_trust() {
        let (dir, root) = installation();
        // As built, its header names no game the trust knows.
        let dump = write_n64_dump(dir.path());
        let refused = planned_with(&root, Expansion::N64, &dump, u64::MAX, Trust::shipped());
        assert!(
            matches!(
                refused,
                Err(ExpansionError::Extract(ExtractError::Refused {
                    refusal: DumpRefusal::OtherGame
                }))
            ),
            "{refused:?}"
        );
        assert_rule(&refused, "otherGame");
        // Given the US cartridge's game code, its bytes are not the cartridge's.
        let mut bytes = expansion_rom().bytes;
        set_game_code(&mut bytes, *b"NGXE");
        assert_eq!(&bytes[ROM_GAME_CODE_AT..ROM_GAME_CODE_AT + 4], b"NGXE");
        let named = dir.path().join("named.z64");
        fs::write(&named, bytes).unwrap();
        let refused = planned_with(&root, Expansion::N64, &named, u64::MAX, Trust::shipped());
        assert!(
            matches!(
                refused,
                Err(ExpansionError::Extract(ExtractError::Refused {
                    refusal: DumpRefusal::HashMismatch
                }))
            ),
            "{refused:?}"
        );
        assert_rule(&refused, "hashMismatch");
    }

    #[test]
    fn a_gamecube_image_is_the_wrong_slot() {
        let (dir, root) = installation();
        let image = dir.path().join("game.iso");
        fs::write(&image, synthetic_iso()).unwrap();
        for expansion in Expansion::ALL {
            let refused = planned(&root, expansion, &image);
            assert!(
                matches!(
                    refused,
                    Err(ExpansionError::WrongSlot {
                        found: Some(Console::GameCube)
                    })
                ),
                "{refused:?}"
            );
            assert_rule(&refused, "wrongSlot");
        }
        // Each expansion's dump is the other's wrong slot.
        let rom = write_n64_dump(dir.path());
        let sheet = write_dreamcast_dump(&dir.path().join("disc"));
        for (expansion, dump, console) in [
            (Expansion::Dreamcast, &rom, Console::Nintendo64),
            (Expansion::N64, &sheet, Console::Dreamcast),
        ] {
            match planned(&root, expansion, dump) {
                Err(ExpansionError::WrongSlot { found }) => assert_eq!(found, Some(console)),
                other => panic!("{other:?}"),
            }
        }
    }

    #[test]
    fn a_dump_is_identified_for_its_expansion_alone() {
        let dir = tempfile::tempdir().unwrap();
        // A ROM is read at its path, the one file it is.
        let rom = write_n64_dump(dir.path());
        let identified = identify_dump(Expansion::N64, &rom).unwrap();
        assert_eq!(identified.read_at, rom);
        assert_eq!(identified.files, std::slice::from_ref(&rom));
        assert!(matches!(identified.source, Source::N64 { .. }));
        // A disc is read at its sheet, with each track file beside it.
        let sheet = write_dreamcast_dump(&dir.path().join("disc"));
        let identified = identify_dump(Expansion::Dreamcast, &sheet).unwrap();
        assert_eq!(identified.read_at, sheet);
        let (first, tracks) = identified.files.split_first().unwrap();
        assert_eq!(*first, sheet);
        assert!(!tracks.is_empty());
        for track in tracks {
            assert_eq!(track.parent(), sheet.parent(), "{}", track.display());
            assert!(track.is_file(), "{}", track.display());
        }
        assert!(matches!(identified.source, Source::Dreamcast { .. }));
        // Each is the other's wrong slot, and a GameCube image either's.
        let image = dir.path().join("game.iso");
        fs::write(&image, synthetic_iso()).unwrap();
        for (expansion, dump, console) in [
            (Expansion::Dreamcast, &rom, Console::Nintendo64),
            (Expansion::N64, &sheet, Console::Dreamcast),
            (Expansion::N64, &image, Console::GameCube),
            (Expansion::Dreamcast, &image, Console::GameCube),
        ] {
            match identify_dump(expansion, dump) {
                Err(IdentifyError::WrongSlot { found }) => assert_eq!(found, Some(console)),
                other => panic!("{expansion:?}: {other:?}"),
            }
        }
        // Content the launcher does not know is refused, and a dump that is not there is the
        // reader's to refuse.
        let unknown = dir.path().join("unknown.bin");
        fs::write(&unknown, b"nothing of a dump").unwrap();
        for expansion in Expansion::ALL {
            match identify_dump(expansion, &unknown) {
                Err(IdentifyError::Refused(DumpRefusal::Unrecognized)) => {}
                other => panic!("{expansion:?}: {other:?}"),
            }
            let missing = identify_dump(expansion, &dir.path().join("missing.z64"));
            assert!(
                matches!(missing, Err(IdentifyError::Read(_))),
                "{missing:?}"
            );
        }
    }

    #[test]
    fn a_dump_not_identified_is_refused_by_the_rule_a_change_gives() {
        let io = || MediaError::Io {
            path: PathBuf::from("legends.z64"),
            source: io::Error::from(io::ErrorKind::PermissionDenied),
        };
        for (error, rule) in [
            (IdentifyError::Read(io()), "io"),
            (IdentifyError::Read(MediaError::Cancelled), "cancelled"),
            (IdentifyError::Refused(DumpRefusal::Cdi), "cdi"),
            (
                IdentifyError::WrongSlot {
                    found: Some(Console::GameCube),
                },
                "wrongSlot",
            ),
            (IdentifyError::WrongSlot { found: None }, "wrongSlot"),
        ] {
            assert_eq!(error.rule(), rule, "{error:?}");
            let text = error.to_string();
            let refusal = identify_refusal(error);
            assert_eq!(refusal.rule(), rule, "{refusal:?}");
            // The change words a refusal of the dump as identifying it does; a stop is its own.
            if rule != "cancelled" {
                assert_eq!(refusal.to_string(), text, "{refusal:?}");
            }
        }
        assert_eq!(
            IdentifyError::WrongSlot { found: None }.to_string(),
            "The dump is for no console the launcher knows, not for this expansion"
        );
    }

    #[test]
    fn a_cdi_is_refused_as_its_container() {
        let (dir, root) = installation();
        // The end of a DiscJuggler image of its third version and a half: its version, then where
        // its header lies.
        let mut image = vec![0x55; 4096];
        image.extend_from_slice(&0x8000_0006_u32.to_le_bytes());
        image.extend_from_slice(&4000_u32.to_le_bytes());
        let cdi = dir.path().join("disc.cdi");
        fs::write(&cdi, image).unwrap();
        let refused = planned(&root, Expansion::Dreamcast, &cdi);
        assert!(
            matches!(
                refused,
                Err(ExpansionError::Refused {
                    refusal: DumpRefusal::Cdi
                })
            ),
            "{refused:?}"
        );
        assert_rule(&refused, "cdi");
        // Content the launcher does not know is refused as such, before anything is checked.
        let unknown = dir.path().join("unknown.bin");
        fs::write(&unknown, b"nothing of a dump").unwrap();
        let refused = planned(&root, Expansion::N64, &unknown);
        assert!(
            matches!(
                refused,
                Err(ExpansionError::Refused {
                    refusal: DumpRefusal::Unrecognized
                })
            ),
            "{refused:?}"
        );
    }

    #[test]
    fn a_plan_beside_its_expansions_unreadable_journal_is_left() {
        let (dir, root) = installation();
        let unreadable = pretty_json(&json!({"schema": 1, "minLauncher": "1.0.0-beta"}));
        write_journal(&root, Expansion::N64, &unreadable);
        let rom = write_n64_dump(dir.path());
        let left = planned(&root, Expansion::N64, &rom);
        assert!(
            matches!(
                &left,
                Err(ExpansionError::Left {
                    refusal: ExpansionRefusal::JournalUnreadable,
                    ..
                })
            ),
            "{left:?}"
        );
        assert_rule(&left, "journalUnreadable");
        // The other expansion is planned beside it.
        let sheet = write_dreamcast_dump(&dir.path().join("disc"));
        let plan = planned(&root, Expansion::Dreamcast, &sheet).unwrap();
        assert_eq!(plan.change, PlannedChange::Add);
        // A journal that reads is recovered by the change first, and the plan goes on.
        let staged = shaped(ExpansionChange::Install, Expansion::N64);
        write_journal(&root, Expansion::N64, &journal_bytes(&staged));
        let plan = planned(&root, Expansion::N64, &rom).unwrap();
        assert_eq!(plan.change, PlannedChange::Add);
        assert_eq!(
            (plan.status.state, plan.status.reason),
            (ExpansionState::Installing, Some(StatusReason::JobLeft))
        );
    }

    #[test]
    fn a_plan_refuses_a_base_that_is_not_the_launchers() {
        let dir = tempfile::tempdir().unwrap();
        let rom = write_n64_dump(dir.path());
        let empty = dir.path().join("empty");
        fs::create_dir(&empty).unwrap();
        let alpha = dir.path().join("alpha");
        fs::create_dir(&alpha).unwrap();
        make_alpha_markers(&alpha, &["installation.json"]).unwrap();
        let missing = dir.path().join("missing");
        for root in [&empty, &alpha, &missing] {
            let refused = planned(root, Expansion::N64, &rom);
            assert!(
                matches!(&refused, Err(ExpansionError::Base { .. })),
                "{refused:?}"
            );
            assert_rule(&refused, "baseMissing");
        }
    }

    #[test]
    fn a_plan_refuses_a_later_launchers_state_and_an_older_launcher() {
        let (dir, root) = installation();
        let rom = write_n64_dump(dir.path());
        // A journal a later launcher stamped closes the whole installation.
        let later = pretty_json(&json!({"schema": 1, "minLauncher": "9.0.0", "phase": "staged"}));
        write_journal(&root, Expansion::Dreamcast, &later);
        assert_rule(&planned(&root, Expansion::N64, &rom), "newerLauncher");
        // A later launcher's receipt of the expansion closes that expansion.
        let (dir, root) = installation();
        let rom = write_n64_dump(dir.path());
        let receipt = serde_json::to_value(install(&root, Expansion::N64, TreeName::On)).unwrap();
        for (key, later) in [
            ("minLauncher", json!("9.0.0")),
            ("layout", json!(EXPANSION_LAYOUT + 1)),
        ] {
            let mut newer = receipt.clone();
            newer[key] = later;
            fs::write(receipt_at(&root, Expansion::N64), pretty_json(&newer)).unwrap();
            let refused = planned(&root, Expansion::N64, &rom);
            assert!(
                matches!(refused, Err(ExpansionError::NewerReceipt)),
                "{key}: {refused:?}"
            );
        }
        // A launcher older than the installed release changes nothing in it.
        let (dir, root) = installation_of(LATER_RELEASE);
        let rom = write_n64_dump(dir.path());
        match planned(&root, Expansion::N64, &rom) {
            Err(ExpansionError::OlderLauncher {
                running: from,
                installed,
            }) => {
                assert_eq!(&*from, running().to_string());
                assert_eq!(&*installed, LATER_RELEASE);
            }
            other => panic!("{other:?}"),
        }
    }

    #[test]
    fn a_plan_refuses_what_the_launcher_cannot_take_at_its_names() {
        let (dir, root) = installation();
        let rom = write_n64_dump(dir.path());
        let n64 = root.join("n64");
        // Both trees.
        install(&root, Expansion::N64, TreeName::On);
        fs::create_dir(n64.join(EXTRACTED_OFF)).unwrap();
        assert_rule(&planned(&root, Expansion::N64, &rom), "conflict");
        // A file where a tree should be, or a folder where the receipt should be.
        fs::remove_dir(n64.join(EXTRACTED_OFF)).unwrap();
        fs::write(n64.join(EXTRACTED_OFF), b"not a tree").unwrap();
        assert_rule(&planned(&root, Expansion::N64, &rom), "foreign");
        fs::remove_file(n64.join(EXTRACTED_OFF)).unwrap();
        fs::remove_file(n64.join(EXPANSION_RECEIPT)).unwrap();
        fs::create_dir(n64.join(EXPANSION_RECEIPT)).unwrap();
        assert_rule(&planned(&root, Expansion::N64, &rom), "foreign");
        // A link at a tree's name.
        fs::remove_dir_all(&n64).unwrap();
        fs::create_dir(&n64).unwrap();
        let elsewhere = dir.path().join("elsewhere");
        fs::create_dir(&elsewhere).unwrap();
        link_folder(&n64.join(EXTRACTED), &elsewhere).unwrap();
        match planned(&root, Expansion::N64, &rom) {
            Err(ExpansionError::Links { path }) => assert_eq!(path, n64.join(EXTRACTED)),
            other => panic!("{other:?}"),
        }
        // A link at the expansion's folder, or a file in its place. Removing a folder removes a
        // link in it, or a link in its place, never what the link leads to.
        fs::remove_dir_all(&n64).unwrap();
        link_folder(&n64, &elsewhere).unwrap();
        match planned(&root, Expansion::N64, &rom) {
            Err(ExpansionError::Links { path }) => assert_eq!(path, n64),
            other => panic!("{other:?}"),
        }
        fs::remove_dir_all(&n64).unwrap();
        assert!(elsewhere.is_dir());
        fs::write(&n64, b"not a folder").unwrap();
        assert_rule(&planned(&root, Expansion::N64, &rom), "foreign");
    }

    #[test]
    fn a_plan_refuses_a_dump_inside_the_tree_it_repairs() {
        let (_dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        let inside = write_n64_dump(&root.join("n64").join(EXTRACTED));
        match planned(&root, Expansion::N64, &inside) {
            Err(ExpansionError::PlayerFilesInside { what, path }) => {
                assert_eq!((what, path), (PlayerFiles::Dump, inside.clone()));
            }
            other => panic!("{other:?}"),
        }
        // Beside the tree, the dump is no part of what the repair puts aside.
        let beside = root.join("n64").join(N64_DUMP);
        fs::rename(&inside, &beside).unwrap();
        let plan = planned(&root, Expansion::N64, &beside).unwrap();
        assert_eq!(plan.change, PlannedChange::Repair);
    }

    #[test]
    fn a_cancelled_plan_reads_no_further() {
        let (dir, root) = installation();
        let settings = ExpansionSettings {
            trust: test_trust(),
            ..ExpansionSettings::shipped()
        };
        for expansion in Expansion::ALL {
            let dump = write_dump(dir.path(), expansion);
            let cancel = Cancel::default();
            cancel.cancel();
            let job = Job {
                cancel: &cancel,
                progress: &NoProgress,
            };
            let cancelled = plan_with(&root, expansion, &dump, &running(), &job, &settings);
            assert!(
                matches!(cancelled, Err(ExpansionError::Cancelled)),
                "{cancelled:?}"
            );
        }
    }

    #[test]
    fn planning_changes_nothing() {
        // Each plan here, whatever it finds, leaves the folder and the dumps beside it as they
        // were, byte for byte, as every plan of these tests is held to.
        let (dir, root) = installation();
        for expansion in Expansion::ALL {
            let dump = write_dump(dir.path(), expansion);
            planned(&root, expansion, &dump).unwrap();
            install(&root, expansion, TreeName::On);
            planned(&root, expansion, &dump).unwrap();
            planned_with(&root, expansion, &dump, 1, test_trust()).unwrap();
            // The shipped trust refuses the tests' ROM by its digest, while the disc, of the
            // identity a player's disc has, is planned: its files are held to the fingerprints
            // only as the change reads them.
            let shipped = planned_with(&root, expansion, &dump, u64::MAX, Trust::shipped());
            assert_eq!(shipped.is_err(), expansion == Expansion::N64, "{shipped:?}");
        }
    }

    #[cfg(unix)]
    #[test]
    fn another_device_is_refused() {
        use std::os::unix::fs::MetadataExt;

        let (dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        let rom = write_n64_dump(dir.path());
        let n64 = root.join("n64");
        for other in [n64.clone(), n64.join(EXTRACTED)] {
            let device_of = |path: &Path| -> io::Result<u64> {
                let device = fs::metadata(path)?.dev();
                Ok(if path == other { device + 1 } else { device })
            };
            let settings = ExpansionSettings {
                trust: test_trust(),
                device_of: &device_of,
                ..ExpansionSettings::shipped()
            };
            let refused =
                with_job(|job| plan_with(&root, Expansion::N64, &rom, &running(), job, &settings));
            match refused {
                Err(ExpansionError::OtherVolume { path }) => assert_eq!(path, other),
                other => panic!("{other:?}"),
            }
        }
    }

    #[cfg(unix)]
    #[test]
    fn a_folder_the_system_will_not_let_be_looked_into_is_refused_as_it_answered() {
        // Its status calls such a folder foreign; a change that cannot look at what it would
        // move is refused with the system's answer.
        let (dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        let rom = write_n64_dump(dir.path());
        let n64 = root.join("n64");
        let denied = gdl_fixtures::DeniedAccess::deny(&[&n64]).unwrap();
        if fs::read_dir(&n64).is_ok() {
            eprintln!(
                "skipped the folder that cannot be looked into: this user reads any, as root"
            );
            return;
        }
        let settings = ExpansionSettings {
            trust: test_trust(),
            ..ExpansionSettings::shipped()
        };
        let refused =
            with_job(|job| plan_with(&root, Expansion::N64, &rom, &running(), job, &settings));
        drop(denied);
        match refused {
            Err(ExpansionError::Io { path, source }) => {
                assert!(path.starts_with(&n64), "{}", path.display());
                assert_eq!(source.kind(), io::ErrorKind::PermissionDenied);
            }
            other => panic!("{other:?}"),
        }
    }

    #[cfg(windows)]
    #[test]
    fn a_root_past_the_cap_is_too_long() {
        use gdl_files::{MAX_INSTALL_ROOT_UTF16, root_utf16_len};
        use gdl_fixtures::{InstallFixture, RuntimeFiles, long_root};

        use crate::compat::MIN_LAUNCHER;
        use crate::test_platform::this_platform;

        for (units, too_long) in [
            (MAX_INSTALL_ROOT_UTF16 + 1, true),
            (MAX_INSTALL_ROOT_UTF16, false),
        ] {
            let base = tempfile::tempdir().unwrap();
            let rom = write_n64_dump(base.path());
            let root = long_root(&base.path().join("long"), units).unwrap();
            let runtime = RuntimeFiles::standard(this_platform().as_str(), MIN_LAUNCHER);
            InstallFixture::write(&root, runtime).unwrap();
            assert_eq!(root_utf16_len(&root).unwrap(), units);
            match planned(&root, Expansion::N64, &rom) {
                Err(ExpansionError::TooLong { units: found }) if too_long => {
                    assert_eq!(found, units);
                }
                Ok(plan) if !too_long => assert_eq!(plan.change, PlannedChange::Add),
                other => panic!("{units}: {other:?}"),
            }
        }
    }

    /// Plans the change `request` asks of `expansion` in the installation at `root`, held to
    /// change nothing in the folder above the installation.
    fn planned_change(
        root: &Path,
        expansion: Expansion,
        request: ChangeRequest,
    ) -> Result<ChangePlan, ExpansionError> {
        let watched = root.parent().unwrap();
        let before = snapshot(watched).unwrap();
        let plan = plan_change_with(
            root,
            expansion,
            request,
            &running(),
            &ExpansionSettings::shipped(),
        );
        assert_eq!(snapshot(watched).unwrap(), before, "{plan:?}");
        plan
    }

    #[test]
    fn a_removal_plan_names_what_it_moves_keeps_and_frees() {
        let (_dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        let n64 = root.join("n64");
        fs::write(n64.join("notes.txt"), b"the player's").unwrap();
        fs::write(n64.join(EXTRACTED).join("old.bin"), vec![0; 4096]).unwrap();
        let plan = planned_change(&root, Expansion::N64, ChangeRequest::Remove).unwrap();
        assert_eq!(plan.expansion, Expansion::N64);
        assert_eq!(plan.request, ChangeRequest::Remove);
        assert!(!plan.nothing_to_do);
        assert_eq!(plan.tree, None);
        assert_eq!(plan.moved, [EXTRACTED, EXPANSION_RECEIPT]);
        assert_eq!(plan.kept, ["notes.txt"]);
        let on = tree_size(&root, Expansion::N64, TreeName::On).unwrap();
        assert!(on.bytes > 4096, "{on:?}");
        assert_eq!(plan.size, Some(on));
        assert_eq!(plan.status.state, ExpansionState::On);
        // Both trees beside the receipt are removed, and measured, together.
        install(&root, Expansion::N64, TreeName::Off);
        let off = tree_size(&root, Expansion::N64, TreeName::Off).unwrap();
        let plan = planned_change(&root, Expansion::N64, ChangeRequest::Remove).unwrap();
        assert_eq!(plan.moved, [EXTRACTED, EXTRACTED_OFF, EXPANSION_RECEIPT]);
        assert_eq!(
            plan.size,
            Some(TreeSize {
                files: on.files + off.files,
                bytes: on.bytes + off.bytes,
            })
        );
        assert_eq!(plan.status.state, ExpansionState::Conflict);
        // A receipt alone puts no tree aside.
        fs::remove_dir_all(n64.join(EXTRACTED)).unwrap();
        fs::remove_dir_all(n64.join(EXTRACTED_OFF)).unwrap();
        let plan = planned_change(&root, Expansion::N64, ChangeRequest::Remove).unwrap();
        assert_eq!(plan.moved, [EXPANSION_RECEIPT]);
        assert_eq!(plan.size, None);
        assert_eq!(
            (plan.status.state, plan.status.reason),
            (ExpansionState::Damaged, Some(StatusReason::TreeMissing))
        );
        // Nothing of the launcher's is absent, and a tree without its receipt foreign.
        fs::remove_file(receipt_at(&root, Expansion::N64)).unwrap();
        let absent = planned_change(&root, Expansion::N64, ChangeRequest::Remove);
        assert!(
            matches!(&absent, Err(ExpansionError::Absent { path }) if *path == n64),
            "{absent:?}"
        );
        install(&root, Expansion::Dreamcast, TreeName::On);
        fs::remove_file(receipt_at(&root, Expansion::Dreamcast)).unwrap();
        let foreign = planned_change(&root, Expansion::Dreamcast, ChangeRequest::Remove);
        let tree = root.join("dreamcast").join(EXTRACTED);
        assert!(
            matches!(&foreign, Err(ExpansionError::Foreign { path }) if *path == tree),
            "{foreign:?}"
        );
    }

    #[test]
    fn a_discard_plan_names_what_it_moves_keeps_and_frees() {
        let (_dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        install(&root, Expansion::N64, TreeName::Off);
        let n64 = root.join("n64");
        fs::write(n64.join("notes.txt"), b"the player's").unwrap();
        fs::write(n64.join(EXTRACTED).join("old.bin"), vec![0; 4096]).unwrap();
        let on = tree_size(&root, Expansion::N64, TreeName::On).unwrap();
        let off = tree_size(&root, Expansion::N64, TreeName::Off).unwrap();
        assert_ne!(on, off);
        // Keeping either tree puts the other aside alone, and measures it alone; the receipt
        // stays beside the tree kept, which is read first, the receipt recording the read.
        for (kept, moved, size) in [
            (TreeName::Off, EXTRACTED, on),
            (TreeName::On, EXTRACTED_OFF, off),
        ] {
            let request = ChangeRequest::Keep(kept);
            let plan = planned_change(&root, Expansion::N64, request).unwrap();
            assert_eq!(plan.expansion, Expansion::N64);
            assert_eq!(plan.request, request);
            assert!(!plan.nothing_to_do, "{kept:?}");
            assert_eq!(plan.tree, Some(kept));
            assert_eq!(plan.moved, [moved, EXPANSION_RECEIPT]);
            assert_eq!(plan.kept, ["notes.txt"]);
            assert_eq!(plan.size, Some(size));
            assert_eq!(plan.status.state, ExpansionState::Conflict);
        }
        // Beside a receipt that cannot be read, or none, nothing is read or recorded.
        let receipt = receipt_at(&root, Expansion::N64);
        let written = fs::read(&receipt).unwrap();
        for spoil in [true, false] {
            if spoil {
                fs::write(&receipt, b"not json").unwrap();
            } else {
                fs::remove_file(&receipt).unwrap();
            }
            let request = ChangeRequest::Keep(TreeName::On);
            let plan = planned_change(&root, Expansion::N64, request).unwrap();
            assert_eq!(plan.moved, [EXTRACTED_OFF], "{spoil}");
            assert_eq!(plan.size, Some(off), "{spoil}");
        }
        fs::write(&receipt, written).unwrap();
        // With the tree kept standing alone there is nothing to do.
        fs::remove_dir_all(n64.join(EXTRACTED)).unwrap();
        let plan =
            planned_change(&root, Expansion::N64, ChangeRequest::Keep(TreeName::Off)).unwrap();
        assert!(plan.nothing_to_do);
        assert_eq!(plan.tree, Some(TreeName::Off));
        assert_eq!(plan.moved, Vec::<String>::new());
        assert_eq!(plan.kept, ["notes.txt"]);
        assert_eq!(plan.size, None);
        assert_eq!(plan.status.state, ExpansionState::Off);
        // The tree to keep gone is absent, by its name.
        let absent = planned_change(&root, Expansion::N64, ChangeRequest::Keep(TreeName::On));
        let on = n64.join(EXTRACTED);
        assert!(
            matches!(&absent, Err(ExpansionError::Absent { path }) if *path == on),
            "{absent:?}"
        );
    }

    #[test]
    fn a_walk_that_refuses_a_tree_leaves_a_removals_size_untold() {
        let (_dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        install(&root, Expansion::N64, TreeName::Off);
        let settings = ExpansionSettings::shipped();
        let judged = |request| {
            judge_change(
                &root,
                Expansion::N64,
                Judging::Request(request),
                &running(),
                &settings,
            )
            .unwrap()
        };
        // A walk that may list one entry refuses either tree, which a full walk measures.
        let narrow = TreeBounds {
            entries: 1,
            ..TreeBounds::SHIPPED
        };
        let on = tree_size(&root, Expansion::N64, TreeName::On).unwrap();
        // A removal and a discard move their trees aside unread, as their jobs do: the walk's
        // refusal leaves the size untold, and the plan stands.
        for request in [ChangeRequest::Remove, ChangeRequest::Keep(TreeName::Off)] {
            let judged = judged(request);
            let told = measured(&judged, Expansion::N64, request, TreeBounds::SHIPPED);
            assert!(told.unwrap().is_some(), "{request:?}");
            if request == ChangeRequest::Remove {
                let untold = measured(&judged, Expansion::N64, request, narrow);
                assert_eq!(untold.unwrap(), None, "{request:?}");
            }
        }
        // A check reads its tree as the walk does, and so does a discard beside the launcher's
        // receipt the tree it keeps, so the walk's refusal is theirs.
        for request in [
            ChangeRequest::Check(Some(TreeName::On)),
            ChangeRequest::Keep(TreeName::On),
        ] {
            let judged = judged(request);
            match measured(&judged, Expansion::N64, request, narrow) {
                Err(ExpansionError::Verify(VerifyError::TooLarge { .. })) => {}
                other => panic!("{request:?}: {other:?}"),
            }
        }
        let request = ChangeRequest::Check(Some(TreeName::On));
        let told = measured(
            &judged(request),
            Expansion::N64,
            request,
            TreeBounds::SHIPPED,
        );
        assert_eq!(told.unwrap(), Some(on));
        // Beside no receipt the discard reads nothing, and the walk's refusal leaves its size
        // untold.
        fs::remove_file(receipt_at(&root, Expansion::N64)).unwrap();
        let request = ChangeRequest::Keep(TreeName::Off);
        let untold = measured(&judged(request), Expansion::N64, request, narrow);
        assert_eq!(untold.unwrap(), None);
    }

    #[test]
    fn a_later_launchers_receipt_beside_both_trees_closes_every_change_but_a_check() {
        let (_dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        install(&root, Expansion::N64, TreeName::Off);
        newer_receipt(&root.join("n64"));
        let status = crate::expansions::status(&root, Expansion::N64, &running());
        assert_eq!(
            (status.state, status.reason),
            (ExpansionState::Newer, Some(StatusReason::ReceiptNewer))
        );
        // Every change the status offers none of refuses the receipt, before both trees.
        let settings = ExpansionSettings::shipped();
        let new_tree = judge_change(
            &root,
            Expansion::N64,
            Judging::NewTree,
            &running(),
            &settings,
        );
        assert!(
            matches!(new_tree, Err(ExpansionError::NewerReceipt)),
            "{:?}",
            new_tree.err()
        );
        for request in [
            ChangeRequest::Remove,
            ChangeRequest::Keep(TreeName::On),
            ChangeRequest::Keep(TreeName::Off),
            ChangeRequest::Enable(true),
            ChangeRequest::Enable(false),
            ChangeRequest::Adopt,
            ChangeRequest::Forget,
        ] {
            let refused = planned_change(&root, Expansion::N64, request);
            assert!(
                matches!(refused, Err(ExpansionError::NewerReceipt)),
                "{request:?}: {refused:?}"
            );
        }
        // A check reads the tree it names beside such a receipt and writes nothing, and one that
        // names none cannot tell which tree to read.
        let request = ChangeRequest::Check(Some(TreeName::Off));
        let plan = planned_change(&root, Expansion::N64, request).unwrap();
        assert_eq!(plan.moved, Vec::<String>::new());
        let conflict = planned_change(&root, Expansion::N64, ChangeRequest::Check(None));
        assert!(
            matches!(conflict, Err(ExpansionError::Conflict)),
            "{conflict:?}"
        );
    }

    #[test]
    fn a_check_plan_names_the_tree_it_reads_and_the_receipt_it_writes() {
        let (_dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        let n64 = root.join("n64");
        fs::write(n64.join("notes.txt"), b"the player's").unwrap();
        let on = tree_size(&root, Expansion::N64, TreeName::On).unwrap();
        let plan = planned_change(&root, Expansion::N64, ChangeRequest::Check(None)).unwrap();
        assert_eq!(plan.expansion, Expansion::N64);
        assert_eq!(plan.request, ChangeRequest::Check(None));
        assert!(!plan.nothing_to_do);
        assert_eq!(plan.tree, Some(TreeName::On));
        assert_eq!(plan.moved, [EXPANSION_RECEIPT]);
        assert_eq!(plan.kept, ["notes.txt"]);
        assert_eq!(plan.size, Some(on));
        assert_eq!(plan.status.state, ExpansionState::On);
        // Beside both trees, the one named is read and nothing written, since the receipt cannot
        // tell which of them it was written for; with none named it is a conflict.
        install(&root, Expansion::N64, TreeName::Off);
        let off = tree_size(&root, Expansion::N64, TreeName::Off).unwrap();
        let request = ChangeRequest::Check(Some(TreeName::Off));
        let plan = planned_change(&root, Expansion::N64, request).unwrap();
        assert_eq!(plan.tree, Some(TreeName::Off));
        assert_eq!(plan.moved, Vec::<String>::new());
        assert_eq!(plan.size, Some(off));
        assert_eq!(plan.status.state, ExpansionState::Conflict);
        let conflict = planned_change(&root, Expansion::N64, ChangeRequest::Check(None));
        assert!(
            matches!(conflict, Err(ExpansionError::Conflict)),
            "{conflict:?}"
        );
        // A tree named that does not stand is absent, by its name.
        fs::remove_dir_all(n64.join(EXTRACTED_OFF)).unwrap();
        let absent = planned_change(&root, Expansion::N64, request);
        let off = n64.join(EXTRACTED_OFF);
        assert!(
            matches!(&absent, Err(ExpansionError::Absent { path }) if *path == off),
            "{absent:?}"
        );
        // Beside a receipt it cannot rewrite, or none, the tree is read and nothing written.
        let receipt = receipt_at(&root, Expansion::N64);
        for (what, spoil) in [("unreadable", true), ("missing", false)] {
            if spoil {
                fs::write(&receipt, b"not json").unwrap();
            } else {
                fs::remove_file(&receipt).unwrap();
            }
            let plan = planned_change(&root, Expansion::N64, ChangeRequest::Check(None)).unwrap();
            assert_eq!(plan.tree, Some(TreeName::On), "{what}");
            assert_eq!(plan.moved, Vec::<String>::new(), "{what}");
            assert_eq!(plan.size, Some(on), "{what}");
        }
    }

    #[test]
    fn a_forget_plan_names_the_receipt_or_nothing() {
        let (_dir, root) = installation();
        install(&root, Expansion::N64, TreeName::On);
        let plan = planned_change(&root, Expansion::N64, ChangeRequest::Forget).unwrap();
        assert_eq!(plan.request, ChangeRequest::Forget);
        assert!(!plan.nothing_to_do);
        assert_eq!(plan.tree, None);
        assert_eq!(plan.moved, [EXPANSION_RECEIPT]);
        assert_eq!(plan.size, None);
        assert_eq!(plan.status.state, ExpansionState::On);
        // A receipt that remembers no dump's path leaves nothing to forget.
        let receipt = receipt_at(&root, Expansion::N64);
        let mut written: serde_json::Value =
            serde_json::from_slice(&fs::read(&receipt).unwrap()).unwrap();
        written["source"].as_object_mut().unwrap().remove("path");
        fs::write(&receipt, pretty_json(&written)).unwrap();
        let plan = planned_change(&root, Expansion::N64, ChangeRequest::Forget).unwrap();
        assert!(plan.nothing_to_do);
        assert_eq!(plan.moved, Vec::<String>::new());
        // A receipt that cannot be read, or none, is refused.
        fs::write(&receipt, b"not json").unwrap();
        let unreadable = planned_change(&root, Expansion::N64, ChangeRequest::Forget);
        assert!(
            matches!(unreadable, Err(ExpansionError::ReceiptUnreadable { .. })),
            "{unreadable:?}"
        );
        fs::remove_file(&receipt).unwrap();
        let absent = planned_change(&root, Expansion::N64, ChangeRequest::Forget);
        assert!(
            matches!(&absent, Err(ExpansionError::Absent { path }) if *path == receipt),
            "{absent:?}"
        );
    }

    #[test]
    fn an_adoption_plan_names_the_tree_it_reads_and_the_receipt_it_writes() {
        let (_dir, root) = installation();
        // A tree without a receipt, as one copied in by hand stands.
        install(&root, Expansion::Dreamcast, TreeName::On);
        let receipt = receipt_at(&root, Expansion::Dreamcast);
        fs::remove_file(&receipt).unwrap();
        let dreamcast = root.join("dreamcast");
        fs::write(dreamcast.join("notes.txt"), b"the player's").unwrap();
        let on = tree_size(&root, Expansion::Dreamcast, TreeName::On).unwrap();
        let plan = planned_change(&root, Expansion::Dreamcast, ChangeRequest::Adopt).unwrap();
        assert_eq!(plan.expansion, Expansion::Dreamcast);
        assert_eq!(plan.request, ChangeRequest::Adopt);
        assert!(!plan.nothing_to_do);
        assert_eq!(plan.tree, Some(TreeName::On));
        assert_eq!(plan.moved, [EXPANSION_RECEIPT]);
        assert_eq!(plan.kept, ["notes.txt"]);
        assert_eq!(plan.size, Some(on));
        assert_eq!(plan.status.state, ExpansionState::Foreign);
        // A tree that is off is read where it stands.
        fs::rename(dreamcast.join(EXTRACTED), dreamcast.join(EXTRACTED_OFF)).unwrap();
        let plan = planned_change(&root, Expansion::Dreamcast, ChangeRequest::Adopt).unwrap();
        assert_eq!(plan.tree, Some(TreeName::Off));
        assert_eq!(plan.moved, [EXPANSION_RECEIPT]);
        assert_eq!(
            plan.size,
            Some(tree_size(&root, Expansion::Dreamcast, TreeName::Off).unwrap())
        );
        // Both trees are a conflict, and no tree is absent.
        fs::create_dir(dreamcast.join(EXTRACTED)).unwrap();
        let conflict = planned_change(&root, Expansion::Dreamcast, ChangeRequest::Adopt);
        assert!(
            matches!(conflict, Err(ExpansionError::Conflict)),
            "{conflict:?}"
        );
        fs::remove_dir(dreamcast.join(EXTRACTED)).unwrap();
        fs::remove_dir_all(dreamcast.join(EXTRACTED_OFF)).unwrap();
        let absent = planned_change(&root, Expansion::Dreamcast, ChangeRequest::Adopt);
        assert!(
            matches!(&absent, Err(ExpansionError::Absent { path }) if *path == dreamcast),
            "{absent:?}"
        );
        // Beside a receipt, whether it reads or not, the tree is the launcher's already.
        install(&root, Expansion::Dreamcast, TreeName::On);
        for spoil in [false, true] {
            if spoil {
                fs::write(&receipt, b"not json").unwrap();
            }
            let present = planned_change(&root, Expansion::Dreamcast, ChangeRequest::Adopt);
            assert!(
                matches!(&present, Err(ExpansionError::Present { path }) if *path == receipt),
                "{spoil}: {present:?}"
            );
        }
    }

    #[test]
    fn every_change_and_rule_has_its_word() {
        let changes: Vec<&str> = PlannedChange::ALL
            .into_iter()
            .map(PlannedChange::as_str)
            .collect();
        assert_eq!(changes, ["add", "repair", "replace"]);
        let rules: Vec<&str> = SpaceRule::ALL.into_iter().map(SpaceRule::as_str).collect();
        assert_eq!(rules, ["fits", "removeFirst", "short"]);
    }
}
