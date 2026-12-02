//! What a change to an expansion needs before it moves anything, judged the same way by the job,
//! under the installation's lock, and by its plan, without it: a folder whose state can hold the
//! lock, nothing left in it by the jobs before that their recovery refuses, the expansion's own
//! journal readable among them, an installation the launcher made and may change, for a new tree a
//! path the game reaches files below, the launcher's names in the expansion's folder as the change
//! can take them, on Unix the expansion's folder on the device of the launcher's state, where a
//! rename reaches, nothing the player keeps inside what a removal, a discard or a switch moves, and
//! room for a new tree beside what stands. Nothing is changed.

use std::path::{Path, PathBuf};

use gdl_extract::Expansion;
use gdl_files::{absolute_lexical, root_fits, root_utf16_len};
use gdl_release::Version;

use super::guard::refuse_player_files;
use super::look::{Entry, Look, look, tree_size};
use super::names::{EXPANSION_RECEIPT, TreeName};
use super::plan::{ChangeRequest, PlannedChange, SpaceRule};
use super::receipt::{ExpansionReceipt, MAX_EXPANSION_RECEIPT_LEN, ReceiptProblem, ReceiptRead};
use super::settings::ExpansionSettings;
use super::status::folder_state;
use super::toggle::switched_to;
use super::{ExpansionError, ExpansionRefusal};
use crate::compat::Access;
use crate::folder::{FolderError, InstallFolder, LockError, STATE_DIR};
use crate::inspect::{FolderState, Relation};
use crate::install::SPACE_MARGIN;
use crate::recover::{RecoverError, jobs_left};

/// The change a folder is judged for.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum Judging {
    /// An install or a repair: a new tree put in place of whatever stands of the expansion.
    NewTree,
    /// Another change, as its plan asks for it.
    Request(ChangeRequest),
}

/// What judging a change to an expansion found it would do.
pub(crate) struct Judged {
    /// The installation's folder, absolute and folded by name.
    pub(crate) root: PathBuf,
    /// The change a new tree makes, as the expansion's folder calls for it: an install where the
    /// launcher owns no name there, a repair where its receipt stands, a replace where a tree
    /// stands without one.
    pub(crate) change: PlannedChange,
    /// The tree a new tree is published as: the one that stands, so that a tree that is off stays
    /// off, or the tree that is on where none stands. For a check or an adoption, the tree it
    /// reads; for keeping one tree, the tree kept.
    pub(crate) tree: TreeName,
    /// The trees that stand, the one that is on first.
    pub(crate) trees: Vec<TreeName>,
    /// The names the launcher owns that the change puts aside, in the order of its names: every
    /// one that stands, or for a discard the tree not kept alone, which is none where the tree kept
    /// stands alone. For a switch, the tree it renames to the other tree's name, which is none
    /// where the tree asked for stands already. None for a check, a forget or an adoption, which
    /// put a receipt in place, over the one that stands or where none does, and nothing aside.
    pub(crate) retire: Vec<&'static str>,
    /// The receipt that stands, when it reads as this launcher's: for a check, none beside a
    /// receipt a later launcher wrote or one that cannot be read, which it leaves as they stand,
    /// and none beside both trees, since the receipt cannot tell which of them it was written for.
    pub(crate) receipt: Option<ExpansionReceipt>,
    /// Whether the expansion's folder stands, in whatever letter case the volume takes for the
    /// launcher's name: a change that publishes makes it otherwise.
    pub(crate) folder_stands: bool,
    /// The other names in the expansion's folder, the player's or another program's and those
    /// that differ from the launcher's in letter case alone, which the change leaves as they
    /// stand, in byte order.
    pub(crate) kept: Vec<String>,
}

impl Judged {
    /// Whether keeping one tree, judged as this, reads the tree kept before the other goes and
    /// records the read in the receipt: where a receipt of this launcher's stands beside both
    /// trees, which cannot tell which of them it was written for, so that it is left to describe
    /// only a tree the launcher has read. Where the tree kept stands alone, or beside no receipt
    /// of this launcher's, nothing is read.
    pub(crate) fn keep_reads(&self) -> bool {
        self.receipt.is_some() && !self.retire.is_empty()
    }

    /// Refuses the change when it would take what the player keeps with what it puts aside: the
    /// files of `dump`, the dump it reads, among them.
    pub(crate) fn refuse_player_files(
        &self,
        expansion: Expansion,
        dump: &[PathBuf],
    ) -> Result<(), ExpansionError> {
        refuse_player_files(
            &self.root,
            expansion,
            &self.retire,
            dump,
            self.receipt.as_ref(),
        )
    }

    /// The room the change judged needs for a new tree of `expansion` of `tree_bytes` bytes, as
    /// its job and its plan both measure it through `settings`: what the volume of the launcher's
    /// state has for this process, against the tree's bytes, the most its receipt may take and the
    /// room kept free beyond, with the tree the change puts aside counted by [`tree_size`]. The
    /// new tree is written while the old one stands, which goes only once the new one is in
    /// place, so the change needs its room beside the old one; the old tree's bytes tell whether
    /// removing it first would make that room.
    pub(super) fn room(
        &self,
        expansion: Expansion,
        tree_bytes: u64,
        settings: &ExpansionSettings<'_>,
    ) -> Result<Room, ExpansionError> {
        let state = self.root.join(STATE_DIR);
        let available = (settings.folders.volume)(&state)
            .map_err(|source| ExpansionError::io(&state, source))?
            .available;
        let old = match self.trees.first() {
            Some(&tree) => Some(tree_size(&self.root, expansion, tree)?.bytes),
            None => None,
        };
        let needed = tree_bytes
            .saturating_add(MAX_EXPANSION_RECEIPT_LEN)
            .saturating_add(SPACE_MARGIN);
        let rule = if needed <= available {
            SpaceRule::Fits
        } else if old.is_some_and(|old| available.saturating_add(old) >= needed) {
            SpaceRule::RemoveFirst
        } else {
            SpaceRule::Short
        };
        Ok(Room {
            needed,
            available,
            old,
            rule,
        })
    }
}

/// How the room on the volume of the launcher's state stands against a change that writes a tree.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(super) struct Room {
    /// How many bytes the change needs there: the tree's, the most its receipt may take, and the
    /// room kept free beyond.
    pub(super) needed: u64,
    /// How many bytes the volume has for this process.
    pub(super) available: u64,
    /// How many bytes the tree the change puts aside holds; none where none stands.
    pub(super) old: Option<u64>,
    /// How the room stands against what the change needs.
    pub(super) rule: SpaceRule,
}

impl Room {
    /// Refuses a change that the room does not fit: as one that would fit once the old tree was
    /// removed, [`ExpansionError::SpaceForRepair`], so that the player may remove the expansion
    /// and add it again; otherwise as [`ExpansionError::Space`].
    pub(super) fn refuse_short(&self) -> Result<(), ExpansionError> {
        match (self.rule, self.old) {
            (SpaceRule::Fits, _) => Ok(()),
            (SpaceRule::RemoveFirst, Some(freed)) => Err(ExpansionError::SpaceForRepair {
                needed: self.needed,
                available: self.available,
                freed,
            }),
            (SpaceRule::RemoveFirst | SpaceRule::Short, _) => Err(ExpansionError::Space {
                needed: self.needed,
                available: self.available,
            }),
        }
    }
}

/// Judges the change `judging` names to `expansion` in the installation at `root` by the launcher
/// of version `running`, asking the world through `settings`, as its job judges it under the
/// installation's lock once the jobs left in the folder are recovered, but without the lock and
/// changing nothing, as the change's plan judges it:
///
/// 1. the folder must be taken as an installation's as the job takes it, a refusal there being
///    what [`judge_base`] refuses of the folder, else the job's own;
/// 2. its state folder must hold the lock as taking the lock finds it, a link there or none
///    refused likewise;
/// 3. the jobs left in it are read as the recovery the job runs first reads them, and what that
///    refuses is refused alike: a link at a journal or at the receipt, a journal the system will
///    not let be read, a later launcher's state, a launcher older than the installed release, and
///    a fresh install's or an update's journal that cannot be read as
///    [`ExpansionError::Recover`]. This expansion's journal that cannot be read refuses the
///    change as [`ExpansionError::Left`], while the other expansion's refuses nothing here. A
///    journal that reads is recovered by the job before it judges the change, which a plan cannot
///    do, so the plan passes over it;
/// 4. the change is then judged as [`judge_change`] judges it.
pub(crate) fn judge_unlocked(
    root: &Path,
    expansion: Expansion,
    judging: Judging,
    running: &Version,
    settings: &ExpansionSettings<'_>,
) -> Result<Judged, ExpansionError> {
    let folder = InstallFolder::at(root).map_err(|error| folder_refusal(root, running, error))?;
    folder
        .lockable()
        .map_err(|error| lock_refusal(root, running, error))?;
    if let Some(left) = jobs_left(&folder, running).map_err(recovery_refusal)? {
        if let Some(Err(error)) = left.install {
            return Err(ExpansionError::Recover(RecoverError::Install(error)));
        }
        if let Some(Err(detail)) = left.update {
            return Err(ExpansionError::Recover(
                RecoverError::UpdateJournalUnreadable { detail },
            ));
        }
        let [n64, dreamcast] = left.expansions;
        let own = match expansion {
            Expansion::N64 => n64,
            Expansion::Dreamcast => dreamcast,
        };
        if let Some(Err(detail)) = own {
            return Err(ExpansionError::Left {
                refusal: ExpansionRefusal::JournalUnreadable,
                detail,
            });
        }
    }
    judge_change(folder.root(), expansion, judging, running, settings)
}

/// Judges the change `judging` names to `expansion` in the installation at `root` by the launcher
/// of version `running`, asking the world through `settings`, as the change judges it before it
/// moves anything once the jobs left in the folder are recovered, and a new tree before it reads
/// the dump, in this order:
///
/// 1. the folder must hold an installation the launcher made, read through its receipt and the
///    files it pins, as [`ExpansionError::Base`] says otherwise; one a later launcher's receipt or
///    journal stands in is [`ExpansionError::NewerLauncher`], and one of a later release than
///    `running` [`ExpansionError::OlderLauncher`];
/// 2. for a new tree, its path must be one the game reaches files below,
///    [`ExpansionError::TooLong`] otherwise;
/// 3. the launcher's names in the expansion's folder, each looked at without following a link: a
///    link at the folder or at any of them is [`ExpansionError::Links`]; a folder that is no
///    folder, or a name of the wrong kind, [`ExpansionError::Foreign`]; a receipt a later launcher
///    wrote [`ExpansionError::NewerReceipt`]; and then both trees, for a new tree,
///    [`ExpansionError::Conflict`]. Names that differ from the launcher's in letter case alone
///    are passed over. A receipt that cannot be read is put aside with its tree. A removal needs
///    a name of the launcher's to stand, [`ExpansionError::Absent`] otherwise, and a tree to
///    stand only beside its receipt, [`ExpansionError::Foreign`] otherwise; both trees beside it
///    are removed together. Keeping one tree needs that tree to stand,
///    [`ExpansionError::Absent`] otherwise, and puts aside the other tree alone, whatever the
///    receipt, which stays, beside the tree kept once that is read where it is this launcher's;
///    where the tree kept stands alone it puts aside nothing. A switch
///    needs one tree to stand, [`ExpansionError::Absent`] otherwise, and not both,
///    [`ExpansionError::Conflict`], beside its receipt, [`ExpansionError::Foreign`] without one,
///    and that receipt must read, [`ExpansionError::ReceiptUnreadable`] otherwise, so that the
///    dump it remembers can be held outside the tree; it renames that tree, or nothing where the
///    tree asked for stands already. A check reads the tree it names, which must stand,
///    [`ExpansionError::Absent`] otherwise, or where it names none the one tree that stands,
///    [`ExpansionError::Absent`] where none does and [`ExpansionError::Conflict`] where both do;
///    beside a receipt a later launcher wrote, or one that cannot be read, it records nothing, nor
///    beside both trees, since the receipt cannot tell which of them it was written for. A
///    forget needs a receipt, [`ExpansionError::Absent`] otherwise, that reads,
///    [`ExpansionError::ReceiptUnreadable`] otherwise, and as this launcher's. An adoption needs
///    one tree to stand, [`ExpansionError::Absent`] where none does and
///    [`ExpansionError::Conflict`] where both do, with no receipt beside it: one that reads, or
///    cannot be read, is [`ExpansionError::Present`], since the tree is the launcher's already or
///    is repaired instead; it reads that tree, and puts nothing aside;
/// 4. on Unix, the installation's folder, the expansion's and its trees must lie on the device of
///    the launcher's state, [`ExpansionError::OtherVolume`] otherwise;
/// 5. for a removal, a discard or a switch, the dump its receipt remembers and the game's save
///    folder must lie outside what it moves, [`ExpansionError::PlayerFilesInside`] otherwise. A
///    new tree's change holds the dump it reads to the same once it has identified it.
///
/// A look the system refuses is that refusal. Nothing is changed, and no lock is taken.
pub(crate) fn judge_change(
    root: &Path,
    expansion: Expansion,
    judging: Judging,
    running: &Version,
    settings: &ExpansionSettings<'_>,
) -> Result<Judged, ExpansionError> {
    let root = absolute_lexical(root).map_err(|source| ExpansionError::io(root, source))?;
    judge_base(&root, running)?;
    if judging == Judging::NewTree {
        let fits = root_fits(&root).map_err(|source| ExpansionError::io(&root, source))?;
        if !fits {
            let units =
                root_utf16_len(&root).map_err(|source| ExpansionError::io(&root, source))?;
            return Err(ExpansionError::TooLong { units });
        }
    }
    let looked = look(&root, expansion)?;
    let judged = judge_names(&root, expansion, &looked, judging, running, settings.layout)?;
    #[cfg(unix)]
    same_device(&root, expansion, &looked, settings)?;
    match judging {
        // A new tree's change holds the dump it reads once it has identified it, and a check, a
        // forget or an adoption moves no tree.
        Judging::NewTree
        | Judging::Request(
            ChangeRequest::Check(_) | ChangeRequest::Forget | ChangeRequest::Adopt,
        ) => {}
        Judging::Request(
            ChangeRequest::Remove | ChangeRequest::Keep(_) | ChangeRequest::Enable(_),
        ) => {
            judged.refuse_player_files(expansion, &[])?;
        }
    }
    Ok(judged)
}

/// Holds the folder at `root` to an installation the launcher made and the launcher of version
/// `running` may change, as step 1 of [`judge_change`] says.
pub(super) fn judge_base(root: &Path, running: &Version) -> Result<(), ExpansionError> {
    let inspection = InstallFolder::inspect(root, running);
    let installation = match (inspection.state, &inspection.installation) {
        (FolderState::NewerLauncher, _) => return Err(ExpansionError::NewerLauncher),
        (_, Some(installation)) => installation,
        (_, None) => {
            return Err(ExpansionError::Base {
                detail: folder_state(&inspection).into(),
            });
        }
    };
    if installation.access == Access::ReadOnly {
        return Err(ExpansionError::NewerLauncher);
    }
    if installation.relation == Relation::Older {
        return Err(ExpansionError::OlderLauncher {
            running: running.to_string().into(),
            installed: installation.version.as_str().into(),
        });
    }
    Ok(())
}

/// A change's refusal of the folder at `root` for the launcher of version `running`, which it
/// could not take as an installation for `error`: refused as [`judge_base`] refuses the folder,
/// whatever kept it from being taken, a link on its path, nothing there, something other than a
/// folder or the system's refusal to look at it; and as `error` says where that finds nothing to
/// refuse.
pub(super) fn folder_refusal(root: &Path, running: &Version, error: FolderError) -> ExpansionError {
    let refused = match error {
        FolderError::Links { path } => ExpansionError::Links { path },
        FolderError::Absent { path } => {
            ExpansionError::io(&path, std::io::ErrorKind::NotFound.into())
        }
        FolderError::NotDirectory { path } => {
            ExpansionError::io(&path, std::io::ErrorKind::NotADirectory.into())
        }
        FolderError::Io { path, source } => ExpansionError::Io { path, source },
    };
    judge_base(root, running).err().unwrap_or(refused)
}

/// A change's refusal of the folder at `root` for the launcher of version `running`, whose lock
/// was refused for `error`, for another reason than another job's hold, or whose state folder a
/// plan found could not hold it: refused as [`judge_base`] refuses the folder, so that the job and
/// its plan refuse it alike, and as `error` says where that finds nothing to refuse.
pub(super) fn lock_refusal(root: &Path, running: &Version, error: LockError) -> ExpansionError {
    judge_base(root, running)
        .err()
        .unwrap_or(ExpansionError::Lock(error))
}

/// A change's failure for what refused the recovery it runs first. What a change refuses for
/// itself too is the change's own: a lock refused, a game that could not be found closed, a
/// cancel while held, and a later or an older launcher; anything else is the recovery's.
pub(super) fn recovery_refusal(error: RecoverError) -> ExpansionError {
    match error {
        RecoverError::Lock(error) => ExpansionError::Lock(error),
        RecoverError::Game(error) => ExpansionError::Game(error),
        RecoverError::Cancelled => ExpansionError::Cancelled,
        RecoverError::NewerLauncher => ExpansionError::NewerLauncher,
        RecoverError::OlderLauncher { running, installed } => {
            ExpansionError::OlderLauncher { running, installed }
        }
        other => ExpansionError::Recover(other),
    }
}

/// Judges what `looked` found at the launcher's names in `expansion`'s folder in the installation
/// at `root` for the change `judging` names, its receipt read for the launcher of version
/// `running`, which writes trees of the layout `layout`, as step 3 of [`judge_change`] says.
fn judge_names(
    root: &Path,
    expansion: Expansion,
    looked: &Look,
    judging: Judging,
    running: &Version,
    layout: u64,
) -> Result<Judged, ExpansionError> {
    let folder = root.join(expansion.as_str());
    let owned = looked.owned();
    if looked.folder == Entry::Link {
        return Err(ExpansionError::Links { path: folder });
    }
    if let Some((name, _)) = owned.iter().find(|&&(_, entry)| entry == Entry::Link) {
        return Err(ExpansionError::Links {
            path: folder.join(name),
        });
    }
    if matches!(looked.folder, Entry::File | Entry::Other) {
        return Err(ExpansionError::Foreign { path: folder });
    }
    if let Some(name) = looked.wrong_kind() {
        return Err(ExpansionError::Foreign {
            path: folder.join(name),
        });
    }
    let trees = looked.trees();
    // What a change refuses is named in the expansion's folder: the name it acts on, or the
    // folder itself where it acts on whatever of the expansion's stands there.
    let absent = |name: Option<&str>| ExpansionError::Absent {
        path: name.map_or_else(|| folder.clone(), |name| folder.join(name)),
    };
    // The tree that stands without a receipt beside it.
    let foreign = || ExpansionError::Foreign {
        path: trees
            .first()
            .map_or_else(|| folder.clone(), |tree| folder.join(tree.as_str())),
    };
    let checking = matches!(judging, Judging::Request(ChangeRequest::Check(_)));
    let (receipt_stands, receipt, unreadable) = match looked.receipt {
        Entry::File => {
            let path = folder.join(EXPANSION_RECEIPT);
            match ExpansionReceipt::read(&path, expansion, running, layout) {
                Ok(ReceiptRead::Writable(receipt)) => (true, Some(*receipt), None),
                // A check reads the tree beside a later launcher's receipt, and records nothing.
                Ok(ReceiptRead::Newer(_)) if checking => (true, None, None),
                Ok(ReceiptRead::Newer(_)) => return Err(ExpansionError::NewerReceipt),
                Err(ReceiptProblem::Links { path }) => {
                    return Err(ExpansionError::Links { path });
                }
                // Gone since it was looked at: none stands.
                Err(ReceiptProblem::Missing) => (false, None, None),
                // A receipt that cannot be read is put aside, as a repair puts aside what it
                // replaces.
                Err(ReceiptProblem::Unreadable { detail }) => (true, None, Some(detail)),
            }
        }
        _ => (false, None, None),
    };
    // A new tree cannot stand beside both, a switch cannot rename one onto the other, and neither
    // a check that names no tree nor an adoption can tell which of them to read. A later
    // launcher's receipt, which closes the expansion to every change but a check, refused them
    // first, as the expansion's status tells it before both trees.
    let one_tree = matches!(
        judging,
        Judging::NewTree
            | Judging::Request(
                ChangeRequest::Enable(_) | ChangeRequest::Check(None) | ChangeRequest::Adopt
            )
    );
    if one_tree && trees.len() > 1 {
        return Err(ExpansionError::Conflict);
    }
    let retire: Vec<&'static str> = match judging {
        Judging::NewTree | Judging::Request(ChangeRequest::Remove) => trees
            .iter()
            .map(|tree| tree.as_str())
            .chain(receipt_stands.then_some(EXPANSION_RECEIPT))
            .collect(),
        // The player chose the tree to keep, so the other goes whether or not the launcher wrote
        // the receipt that stays beside it.
        Judging::Request(ChangeRequest::Keep(kept)) => {
            if !trees.contains(&kept) {
                return Err(absent(Some(kept.as_str())));
            }
            trees
                .iter()
                .filter(|&&tree| tree != kept)
                .map(|tree| tree.as_str())
                .collect()
        }
        Judging::Request(ChangeRequest::Enable(enabled)) => {
            if trees.is_empty() {
                return Err(absent(None));
            }
            // A tree the launcher wrote no receipt for is no tree of its to switch, and where its
            // receipt cannot be read the dump it remembers cannot be held outside the tree.
            if !receipt_stands {
                return Err(foreign());
            }
            if let Some(detail) = unreadable {
                return Err(ExpansionError::ReceiptUnreadable { detail });
            }
            let asked = switched_to(enabled);
            trees
                .iter()
                .filter(|&&tree| tree != asked)
                .map(|tree| tree.as_str())
                .collect()
        }
        // A check puts nothing aside, whatever receipt stands beside the tree it reads.
        Judging::Request(ChangeRequest::Check(_)) => Vec::new(),
        Judging::Request(ChangeRequest::Forget) => {
            if !receipt_stands {
                return Err(absent(Some(EXPANSION_RECEIPT)));
            }
            if let Some(detail) = unreadable {
                return Err(ExpansionError::ReceiptUnreadable { detail });
            }
            Vec::new()
        }
        // An adoption writes a receipt where none stands, beside the one tree, and puts nothing
        // aside. Beside a receipt that cannot be read, the tree is the launcher's to repair.
        Judging::Request(ChangeRequest::Adopt) => {
            if receipt_stands {
                return Err(ExpansionError::Present {
                    path: folder.join(EXPANSION_RECEIPT),
                });
            }
            if trees.is_empty() {
                return Err(absent(None));
            }
            Vec::new()
        }
    };
    let tree = match judging {
        Judging::Request(ChangeRequest::Check(asked)) => {
            checked_tree(asked, &trees).ok_or_else(|| absent(asked.map(TreeName::as_str)))?
        }
        Judging::Request(ChangeRequest::Keep(kept)) => kept,
        _ => trees.first().copied().unwrap_or(TreeName::On),
    };
    // Beside both trees the receipt cannot tell which of them it was written for, so a check,
    // which reads the one it names alone, records nothing in it.
    let receipt = receipt.filter(|_| !(checking && trees.len() > 1));
    if judging == Judging::Request(ChangeRequest::Remove) {
        if retire.is_empty() {
            return Err(absent(None));
        }
        // A tree the launcher wrote no receipt for is no tree of its to remove.
        if !receipt_stands {
            return Err(foreign());
        }
    }
    let change = match (receipt_stands, trees.first()) {
        (false, None) => PlannedChange::Add,
        (false, Some(_)) => PlannedChange::Replace,
        (true, _) => PlannedChange::Repair,
    };
    Ok(Judged {
        root: root.to_path_buf(),
        change,
        tree,
        trees,
        retire,
        receipt,
        folder_stands: looked.folder == Entry::Folder,
        kept: kept_beside(looked),
    })
}

/// The tree a check reads among `trees`, those that stand: the one `asked` names, which must stand;
/// where it names none, the one that stands. None where the tree is not there; both trees, where
/// none is named, were refused before.
fn checked_tree(asked: Option<TreeName>, trees: &[TreeName]) -> Option<TreeName> {
    match (asked, trees) {
        (Some(asked), _) if trees.contains(&asked) => Some(asked),
        (None, [tree]) => Some(*tree),
        _ => None,
    }
}

/// The names in the expansion's folder, as `looked` found them, that are none of the launcher's:
/// the player's or another program's, and those that differ from the launcher's in letter case
/// alone, in byte order.
fn kept_beside(looked: &Look) -> Vec<String> {
    let mut kept: Vec<String> = looked
        .unknown
        .iter()
        .chain(&looked.variants_inside)
        .cloned()
        .collect();
    kept.sort();
    kept
}

/// Refuses the installation at `root` when it, `expansion`'s folder or a tree that stands in it
/// lies on another device than the launcher's state, where no rename between them reaches, as
/// `looked` found them, the devices told through `settings`.
#[cfg(unix)]
fn same_device(
    root: &Path,
    expansion: Expansion,
    looked: &Look,
    settings: &ExpansionSettings<'_>,
) -> Result<(), ExpansionError> {
    let device =
        |path: &Path| (settings.device_of)(path).map_err(|source| ExpansionError::io(path, source));
    let state = device(&root.join(STATE_DIR))?;
    let folder = root.join(expansion.as_str());
    let mut places = vec![root.to_path_buf()];
    if looked.folder == Entry::Folder {
        places.push(folder.clone());
        places.extend(
            looked
                .trees()
                .into_iter()
                .map(|tree| folder.join(tree.as_str())),
        );
    }
    for place in places {
        if device(&place)? != state {
            return Err(ExpansionError::OtherVolume { path: place });
        }
    }
    Ok(())
}
