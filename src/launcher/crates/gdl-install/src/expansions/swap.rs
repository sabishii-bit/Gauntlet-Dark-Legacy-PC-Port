//! How an install or a repair of an expansion moves what it staged into the expansion's folder,
//! one name at a time and never over what is there: the names it puts aside into its retired
//! folder, the expansion's folder made when none stood, the tree, and last the receipt, the point
//! from which the change stands; and how it cleans up after it. Every move is on disk before the
//! next is made, and each is passed as a fault point once made.

use std::fs;
use std::io;
use std::path::{Path, PathBuf};

use gdl_extract::Expansion;
use gdl_files::{Job, is_absent, no_links, sync_folder};
use gdl_release::Version;

use super::ExpansionError;
use super::names::{EXPANSION_RECEIPT, retired_prefix};
use super::receipt::{ExpansionReceipt, ReceiptRead};
use super::settings::ExpansionSettings;
use super::stage::{Staged, pass};
use crate::faults::FaultPoint;
use crate::folder::STATE_DIR;
use crate::install::remove_staging;
use crate::update::remove_named;

/// What Windows answers a rename of a folder that another program holds a file in, or that its
/// permissions keep from being changed, once [`gdl_files::retry_locked`] has waited: access denied
/// and a sharing violation.
#[cfg(windows)]
const IN_USE_ERRORS: [i32; 2] = [5, 32];

/// An install's or a repair's moves in an installation, under its lock.
pub(crate) struct Swap<'a> {
    /// The installation's folder, absolute.
    root: &'a Path,
    /// The expansion's folder in it.
    folder: PathBuf,
    /// The launcher's state folder in it.
    state: PathBuf,
    /// The expansion.
    expansion: Expansion,
    /// The version of the launcher that runs, which reads the receipt back.
    running: &'a Version,
    /// What the change asks of the world beyond the folder.
    settings: &'a ExpansionSettings<'a>,
}

impl<'a> Swap<'a> {
    /// The moves of a change to `expansion` in the installation at `root`, which is absolute, by
    /// the launcher of version `running`, asking the world through `settings`.
    pub(crate) fn new(
        root: &'a Path,
        expansion: Expansion,
        running: &'a Version,
        settings: &'a ExpansionSettings<'a>,
    ) -> Swap<'a> {
        Swap {
            root,
            folder: root.join(expansion.as_str()),
            state: root.join(STATE_DIR),
            expansion,
            running,
            settings,
        }
    }

    /// Readies the swap of what `staged` holds: the job's cancel looked at for the last time, the
    /// installation's folder, the expansion's when it stands and the state folder held to have no
    /// link on their paths, and the journal moved to swapping, then
    /// [`FaultPoint::ExpansionCommit`] passed. Nothing has moved yet.
    pub(crate) fn begin(&self, staged: &mut Staged, job: &Job<'_>) -> Result<(), ExpansionError> {
        job.cancel.check().map_err(|_| ExpansionError::Cancelled)?;
        let stands = fs::symlink_metadata(&self.folder).is_ok();
        let places = [
            Some(self.root),
            stands.then_some(self.folder.as_path()),
            Some(&*self.state),
        ];
        for place in places.into_iter().flatten() {
            no_links(place).map_err(ExpansionError::files)?;
        }
        staged.journal.swapping()?;
        self.pass(FaultPoint::ExpansionCommit)
    }

    /// Moves what `staged` holds into the expansion's folder up to the receipt, as its journal
    /// lists the moves, each followed by [`FaultPoint::ExpansionPublish`]: each name put aside
    /// into the retired folder, the expansion's folder made when the journal says the change
    /// makes it, which a folder found there already satisfies, and then the tree.
    pub(crate) fn publish(&self, staged: &Staged) -> Result<(), ExpansionError> {
        let journal = staged.journal.journal();
        if let Some(retired) = &staged.retired {
            for name in &journal.retire {
                self.checked_move(&self.folder.join(name), &retired.path().join(name))?;
                self.pass(FaultPoint::ExpansionPublish)?;
            }
        }
        if journal.made_folder {
            make_folder(&self.folder)?;
            sync_folder(self.root).map_err(ExpansionError::files)?;
            self.pass(FaultPoint::ExpansionPublish)?;
        }
        for name in journal
            .publish
            .iter()
            .filter(|name| *name != EXPANSION_RECEIPT)
        {
            self.checked_move(&staged.staging.path().join(name), &self.folder.join(name))?;
            self.pass(FaultPoint::ExpansionPublish)?;
        }
        Ok(())
    }

    /// Moves the receipt `staged` holds into the expansion's folder: the commit point, from which
    /// the change stands. A move that answers a failure stands all the same when the staging no
    /// longer holds the receipt and the one in the expansion's folder reads as the journal's,
    /// as a move made and then refused its sync leaves it. The pass after it is the caller's.
    pub(crate) fn commit(&self, staged: &Staged) -> Result<(), ExpansionError> {
        let from = staged.staging.path().join(EXPANSION_RECEIPT);
        let to = self.folder.join(EXPANSION_RECEIPT);
        match self.checked_move(&from, &to) {
            Ok(()) => Ok(()),
            Err(_)
                if self.receipt_landed(&from, &to, staged.journal.journal().receipt.as_ref()) =>
            {
                Ok(())
            }
            Err(error) => Err(error),
        }
    }

    /// Cleans up after a change that stands, as `staged` left it: its retired folder removed with
    /// what it holds, then its staging, then its journal with the journal's pending file, each
    /// followed by [`FaultPoint::ExpansionCleanup`]. The first failure stops it, what is left kept
    /// with the journal for the next start.
    pub(crate) fn clean_up(&self, staged: Staged) -> Result<(), ExpansionError> {
        let Staged {
            staging,
            retired,
            journal,
            ..
        } = staged;
        if let Some(retired) = retired {
            let name = retired.name().to_owned();
            // Kept: removed below by its name, as the journal names it.
            drop(retired);
            remove_named(&self.state, retired_prefix(self.expansion), &name)
                .map_err(ExpansionError::files)?;
            self.pass(FaultPoint::ExpansionCleanup)?;
        }
        remove_staging(staging).map_err(ExpansionError::files)?;
        self.pass(FaultPoint::ExpansionCleanup)?;
        journal.remove().map_err(ExpansionError::files)?;
        self.pass(FaultPoint::ExpansionCleanup)
    }

    /// Passes `point`, a failure there reported as one in the expansion's folder.
    pub(crate) fn pass(&self, point: FaultPoint) -> Result<(), ExpansionError> {
        pass(self.settings, point, &self.folder)
    }

    /// Moves `from` to `to` with the settings' move, once neither `from` nor the folder `to` lies
    /// in has a link on its path. A name already at `to` is [`ExpansionError::Inconsistent`], a
    /// move across devices [`ExpansionError::OtherVolume`], and on Windows one that another
    /// program's hold or the folder's permissions refuse [`ExpansionError::InUse`].
    fn checked_move(&self, from: &Path, to: &Path) -> Result<(), ExpansionError> {
        no_links(from).map_err(ExpansionError::files)?;
        no_links(to.parent().unwrap_or(to)).map_err(ExpansionError::files)?;
        (self.settings.rename)(from, to).map_err(|source| self.move_failure(from, to, source))
    }

    /// What a move of `from` to `to` that the system answered with `source` is.
    fn move_failure(&self, from: &Path, to: &Path, source: io::Error) -> ExpansionError {
        match source.kind() {
            io::ErrorKind::AlreadyExists => ExpansionError::Inconsistent {
                detail: format!("{} was taken during the change", to.display()).into(),
            },
            io::ErrorKind::CrossesDevices => ExpansionError::OtherVolume {
                path: self.folder.clone(),
            },
            #[cfg(windows)]
            _ if source
                .raw_os_error()
                .is_some_and(|code| IN_USE_ERRORS.contains(&code)) =>
            {
                ExpansionError::InUse {
                    path: from.to_path_buf(),
                }
            }
            _ => ExpansionError::io(from, source),
        }
    }

    /// Whether the receipt moved from `from` to `to` stands although its move answered a failure:
    /// nothing is at `from` any more, and `to` reads as a receipt this launcher may change equal
    /// to `expected`, the journal's.
    fn receipt_landed(&self, from: &Path, to: &Path, expected: Option<&ExpansionReceipt>) -> bool {
        let gone = matches!(fs::symlink_metadata(from), Err(error) if is_absent(&error));
        let read = ExpansionReceipt::read(to, self.expansion, self.running, self.settings.layout);
        let equal = match read {
            Ok(ReceiptRead::Writable(read)) => expected == Some(&*read),
            _ => false,
        };
        gone && equal
    }
}

/// Makes the expansion's folder at `folder`; one found there already is taken as it is.
fn make_folder(folder: &Path) -> Result<(), ExpansionError> {
    match fs::create_dir(folder) {
        Ok(()) => Ok(()),
        Err(_) if fs::symlink_metadata(folder).is_ok_and(|entry| entry.is_dir()) => Ok(()),
        Err(source) => Err(ExpansionError::io(folder, source)),
    }
}
