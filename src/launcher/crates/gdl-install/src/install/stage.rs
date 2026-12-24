//! A fresh install's work in its folder, phase by phase: the folder judged again, then made with
//! the launcher's state folder, locked, its staging made and its journal begun; the runtime, the
//! disc's trees and the launcher's copy staged, each file synced and closed before the next is
//! made; the staged game probed; then every root put in place and the receipt written, the point
//! past which the installation stands and nothing is taken back. A failure or a cancel before it
//! takes back what the install made, as far as it got.

use std::collections::BTreeMap;
use std::fs::{self, File};
use std::io::{self, Read, Seek};
use std::path::{Path, PathBuf};

#[cfg(windows)]
use gdl_files::read_bounded;
use gdl_files::{
    Cancelled, FilesError, Job, PROBE_PREFIX, PhaseId, Progress, RelPath, RunningTotal, Staging,
    is_absent, is_staging_name, no_links, refuses_writes, write_text_atomic,
};
#[cfg(windows)]
use gdl_media::MAX_TPL_LEN;
use gdl_media::{DiscEntryKind, GameCubeImage, MediaError, Sha256Digest};
use gdl_release::Platform;
use serde_json::Map;

use super::disc_files::{CopiedFile, DiscFiles};
use super::journal::{InstallJournal, JournalFile};
use super::rollback::{
    Begun, Rollback, clean_up, commit_receipt, remove_made_folders, remove_unlocked_state,
};
use super::settings::InstallSettings;
use super::{
    CHECK_DISC, CHECK_GAME, CONFIG_FOLDER, COPY_DISC_FILES, COPY_LAUNCHER, Candidates, Changes,
    FolderRecord, GET_RUNTIME, INSTALL_STAGING_PREFIX, InstallError, InstallFailure, InstallNotice,
    InstallPlan, Installed, PREPARE, PUBLISH, SAVES_FOLDER, disc_files_of, install_name,
};
#[cfg(windows)]
use super::{PERSONALISE, icon_entry};
use crate::compat::MIN_LAUNCHER;
use crate::destination::{Blocker, DestinationError, FolderChecks, judge_with, no_legends_copies};
use crate::faults::FaultPoint;
use crate::folder::{
    FolderError, InstallFolder, InstallLock, JOURNAL_DIR, LOCK_FILE, LockError, STATE_DIR,
};
#[cfg(windows)]
use crate::icon::{DISC_ICON, Personalised};
use crate::launch_settings::{
    AUTOMATIC_UPDATES_DEFAULT, LAUNCH_SETTINGS, LaunchSettings, MAX_LAUNCH_SETTINGS_LEN,
};
use crate::payload::PayloadError;
use crate::probe::GameStartError;
use crate::receipt::{
    DiscIcon, GUNE5D, InstalledLauncher, RECEIPT_SCHEMA, Receipt, installed_launcher_name,
};
use crate::sections::{Sections, SectionsError};

/// The mode of the game's executable and the launcher's copy, which run as programs, whichever
/// job writes them.
#[cfg(unix)]
pub(crate) const PROGRAM_MODE: u32 = 0o755;

/// The mode of every other file of the runtime, whichever job writes it.
#[cfg(unix)]
pub(crate) const FILE_MODE: u32 = 0o644;

/// How far an install's work has come, in bytes: the sections read, then the runtime, the disc
/// and the launcher's copy written.
#[derive(Clone, Copy, Debug)]
struct Tally {
    /// The bytes done.
    done: u64,
    /// The bytes of every part of the install.
    total: u64,
}

impl Tally {
    /// The part of the install's progress that begins where the work has come to.
    fn part<'p>(&self, job: &Job<'p>) -> RunningTotal<'p> {
        RunningTotal {
            job: job.progress,
            before: self.done,
            total: self.total,
        }
    }
}

/// What the install keeps of the runtime once its files are staged: what the receipt records.
#[derive(Clone, Debug)]
struct RuntimeRecord {
    /// The release's version.
    version: String,
    /// The commit it was built from.
    commit: String,
    /// The platform it was built for.
    platform: Platform,
    /// The game's executable, by its name in the runtime.
    executable: String,
    /// The executable's digest as the release lists it, which the receipt keeps once the disc's
    /// icon is set into the executable.
    #[cfg(windows)]
    executable_sha256: Sha256Digest,
    /// The digest of the release record, `build-info.json`, as the runtime holds it.
    build_info_sha256: Sha256Digest,
}

/// What the install holds once its folder is prepared: the folder, its lock, the staging and the
/// journal that names it.
struct Prepared<'a> {
    /// The installation's folder.
    folder: InstallFolder,
    /// Its lock, held until the job ends.
    lock: InstallLock,
    /// Where the install makes what it will publish, kept for the journal that names it.
    staging: Staging,
    /// The install's journal.
    journal: JournalFile<'a>,
}

/// What the install has staged, ready to put in place: what it keeps of the runtime, the receipt
/// it will write, what went wrong without stopping it, and how far its progress has come.
struct Staged {
    /// What the install kept of the runtime.
    runtime: RuntimeRecord,
    /// The receipt the publish writes.
    receipt: Receipt,
    /// What went wrong without stopping the install.
    notices: Vec<InstallNotice>,
    /// How far the install's progress has come.
    tally: Tally,
}

/// A fresh install of a plan, as it runs.
pub(super) struct Install<'a> {
    /// The install planned.
    plan: &'a InstallPlan,
    /// How the job is asked to stop and where its progress goes.
    job: Job<'a>,
    /// What the install asks of the world beyond its folder.
    settings: &'a InstallSettings<'a>,
    /// How many folders the install made: the destination and the missing folders above it.
    made_folders: u32,
    /// The innermost folder the install made, from which the folders it made go up one by one:
    /// the destination once it is made, else the last folder above it that was made before the
    /// next could not be; `None` while none is made.
    innermost_made: Option<PathBuf>,
}

impl<'a> Install<'a> {
    /// An install of `plan`, not yet begun.
    pub(super) fn new(
        plan: &'a InstallPlan,
        job: Job<'a>,
        settings: &'a InstallSettings<'a>,
    ) -> Install<'a> {
        Install {
            plan,
            job,
            settings,
            made_folders: 0,
            innermost_made: None,
        }
    }

    /// Runs the install, phase by phase, telling each phase first and then looking at the cancel,
    /// but for the publish, which is never cancelled. A failure or a cancel before the receipt is
    /// written takes back what the install made, and says what it left.
    pub(super) fn run<R: Read + Seek>(
        &mut self,
        image: &mut GameCubeImage,
        launcher: &mut Sections<R>,
        record: &mut dyn FolderRecord,
    ) -> Result<Installed, InstallFailure> {
        let mut candidates = self
            .check_disc(image)
            .map_err(|error| judging_failed(error, &self.plan.destination))?;
        let prepared = self.prepare(record)?;
        match self.stage(image, launcher, &prepared, &mut candidates) {
            Ok(staged) => self.publish(prepared, staged, record),
            Err(error) => {
                let Prepared {
                    lock,
                    staging,
                    journal,
                    ..
                } = prepared;
                let begun = Begun {
                    staging: Some(staging),
                    journal: Some(journal),
                };
                Err(self.roll_back(error, self.rollback(lock, Some(begun)), record))
            }
        }
    }

    /// Stages everything the install puts in place: the runtime, the disc's trees, each file held
    /// to the sets of fingerprints `candidates` still names, on Windows the disc's icon in the
    /// game's executable, and the launcher's copy; then probes the staged game and builds the
    /// receipt.
    fn stage<R: Read + Seek>(
        &self,
        image: &mut GameCubeImage,
        launcher: &mut Sections<R>,
        prepared: &Prepared<'_>,
        candidates: &mut Candidates,
    ) -> Result<Staged, InstallError> {
        let sections: u64 = launcher.sections().iter().map(|section| section.size).sum();
        let mut tally = Tally {
            done: 0,
            total: sections
                .saturating_add(self.plan.runtime.bytes)
                .saturating_add(self.plan.disc.bytes)
                .saturating_add(launcher.file_len()),
        };
        let runtime = self.get_runtime(launcher, &prepared.staging, sections, &mut tally)?;
        self.copy_disc_files(image, prepared, runtime.platform, candidates, &mut tally)?;
        #[cfg(windows)]
        let icon = self.personalise(image, &prepared.staging, &runtime)?;
        // Only Windows shows a program by an icon it carries.
        #[cfg(not(windows))]
        let icon = SetIcon::default();
        let launcher_sha256 =
            self.copy_launcher(launcher, &prepared.staging, runtime.platform, &mut tally)?;
        let mut notices = Vec::new();
        self.check_game(&prepared.staging, &runtime, &mut notices)?;
        let receipt = receipt_of(image, &runtime, launcher_sha256, icon);
        Ok(Staged {
            runtime,
            receipt,
            notices,
            tally,
        })
    }

    /// What a rollback takes back of the install, under its `lock`, with what it `begun` of its
    /// staging and journal.
    fn rollback(&self, lock: InstallLock, begun: Option<Begun<'a>>) -> Rollback<'a> {
        let plan = self.plan;
        Rollback {
            folder: &plan.destination,
            made_folders: self.made_folders,
            lock,
            begun,
            faults: self.settings.faults,
        }
    }

    /// The install's failure for `error` once `rollback` has taken back what the install made:
    /// all of it, or some, which the next start takes back, the journal kept with it.
    fn roll_back(
        &self,
        error: InstallError,
        rollback: Rollback<'_>,
        record: &mut dyn FolderRecord,
    ) -> InstallFailure {
        let changes = match rollback.run(record) {
            Ok(taken) if taken.is_whole() => Changes::RolledBack,
            // What the rollback left, and its journal while it names anything, is for the next
            // start: the failure reported is the install's own.
            Ok(_) | Err(_) => Changes::Kept,
        };
        InstallFailure { error, changes }
    }

    /// Removes the folders the install made on the way to its folder while they hold nothing,
    /// innermost first: the destination and those above it once it is made, else those above it
    /// that were made before the next could not be.
    fn remove_made(&self) {
        if let Some(innermost) = &self.innermost_made {
            remove_made_folders(innermost, self.made_folders);
        }
    }

    /// The install's failure for `error` before its state folder was made: the folders it made
    /// are removed while they hold nothing, and `record`, when given, forgets the folder, a
    /// failure to forget passed over. Nothing is left of its own, and nothing was made when it
    /// made no folder.
    fn unmade(&self, error: InstallError, record: Option<&mut dyn FolderRecord>) -> InstallFailure {
        let destination = &self.plan.destination;
        self.remove_made();
        if let Some(record) = record {
            let _ = record.forget(destination);
        }
        let changes = if self.made_folders == 0 {
            Changes::None
        } else {
            Changes::RolledBack
        };
        InstallFailure { error, changes }
    }

    /// The install's failure for `error` once its state folder `state` was made but before its
    /// lock was held: the state folder goes while it holds nothing, then as [`unmade`] says. A
    /// lock file in it, another job's or one this job made but holds no lock on, is no job's to
    /// remove without its lock, so everything stays for the next start, whose recovery gives the
    /// state folder up under the lock, and the record keeps the folder.
    ///
    /// [`unmade`]: Install::unmade
    fn unlocked(
        &self,
        error: InstallError,
        state: &Path,
        record: &mut dyn FolderRecord,
    ) -> InstallFailure {
        if !remove_unlocked_state(state) {
            return InstallFailure {
                error,
                changes: Changes::Kept,
            };
        }
        self.remove_made();
        let _ = record.forget(&self.plan.destination);
        InstallFailure {
            error,
            changes: Changes::RolledBack,
        }
    }

    /// Tells `phase` and looks at the cancel.
    fn begin(&self, phase: PhaseId) -> Result<(), InstallError> {
        self.job.progress.phase(phase);
        self.check_cancel()
    }

    /// Fails with [`InstallError::Cancelled`] once the job has been asked to stop.
    fn check_cancel(&self) -> Result<(), InstallError> {
        self.job
            .cancel
            .check()
            .map_err(|Cancelled| InstallError::Cancelled)
    }

    /// Passes `point`, a failure there reported as one at `at`, what the step before it made.
    fn pass(&self, point: FaultPoint, at: &Path) -> Result<(), InstallError> {
        self.settings
            .faults
            .pass(point)
            .map_err(|source| InstallError::Io {
                path: at.to_path_buf(),
                source,
            })
    }

    /// The install's failure for what a file operation reported: a link on the destination's
    /// path, the destination itself or a folder above it, refuses the folder as the judging
    /// refuses it; anything else, a link inside the install's own folders among it, is the
    /// operation's own failure.
    fn files_error(&self, error: FilesError) -> InstallError {
        match error {
            FilesError::Link { path } if self.plan.destination.starts_with(&path) => {
                InstallError::Blocked(Blocker::Links { path })
            }
            other => InstallError::Files(other),
        }
    }

    /// The install's failure for why its lock was not taken: a link on the destination's path as
    /// [`files_error`](Self::files_error) takes one, anything else as the lock's own failure.
    fn lock_error(&self, error: LockError) -> InstallError {
        match error {
            LockError::Links { path } if self.plan.destination.starts_with(&path) => {
                InstallError::Blocked(Blocker::Links { path })
            }
            other => InstallError::Lock(other),
        }
    }

    /// Holds the files of the disc in `image`, which need not be the one the plan read, by their
    /// names to the fingerprints the plan was made against, as the plan held them, and gives the
    /// sets its files' bytes are then held to as they are copied. Then judges the destination
    /// again, as the plan judged it, for the plan's roots and the state folder: the folder may have
    /// changed since. The host's finding, which cannot have, is taken from the plan, before the
    /// folder's. The first finding refuses the install. Only what refuses it is read, so the
    /// game's search for Legends copies, which only warns and which the plan already made, is not
    /// made again.
    fn check_disc(&self, image: &GameCubeImage) -> Result<Candidates, InstallError> {
        self.begin(CHECK_DISC)?;
        let plan = self.plan;
        let candidates = plan.disc_trust.candidates(disc_files_of(image))?;
        let mut names = plan.roots.clone();
        names.push(install_name(STATE_DIR));
        let folders = FolderChecks {
            legends_copies: &no_legends_copies,
            ..*self.settings.folders
        };
        let report = judge_with(&plan.destination, &names, plan.needed_bytes, &folders)
            .map_err(InstallError::Destination)?;
        let host = plan
            .blockers
            .iter()
            .filter(|blocker| matches!(blocker, Blocker::Unsupported { .. }));
        match host.chain(&report.blockers).next() {
            Some(blocker) => Err(InstallError::Blocked(blocker.clone())),
            None => Ok(candidates),
        }
    }

    /// Makes the folder ready to stage into: tells the record of installations of it, makes it
    /// and the missing folders above it, makes the launcher's state folder in it, which no other
    /// job may have made, takes the installation's lock, judges the folder again under the lock,
    /// then makes the journal folder and the staging, and writes the journal, which names the
    /// staging, kept from then on for the journal's sake.
    ///
    /// A failure takes back what was made by then: before the state folder, the folders made;
    /// before the lock, the state folder while it holds nothing, then those folders; under the
    /// lock, as a rollback takes an install back.
    fn prepare(&mut self, record: &mut dyn FolderRecord) -> Result<Prepared<'a>, InstallFailure> {
        self.begin(PREPARE).map_err(nothing_made)?;
        let plan = self.plan;
        let destination = &plan.destination;
        record
            .pending(destination)
            .map_err(|source| nothing_made(InstallError::Record { source }))?;
        let state = match self.make_state() {
            Ok(state) => state,
            // Another job made the state folder since the folder was judged, and the record holds
            // one entry for each folder: the one this install would forget is that job's now, by
            // which the next start finds the folder should the job be cut short.
            Err(error @ InstallError::Blocked(Blocker::Collision { .. })) => {
                return Err(self.unmade(error, None));
            }
            Err(error) => return Err(self.unmade(error, Some(record))),
        };
        let (folder, lock) = match self.lock(&state) {
            Ok(locked) => locked,
            Err(error) => return Err(self.unlocked(error, &state, record)),
        };
        if let Err(error) = self
            .pass(FaultPoint::Prepare, &state.join(LOCK_FILE))
            .and_then(|()| self.judge_again())
        {
            return Err(self.roll_back(error, self.rollback(lock, None), record));
        }
        let journals = state.join(JOURNAL_DIR);
        let made = fs::create_dir(&journals)
            .map_err(|source| InstallError::Io {
                path: journals.clone(),
                source,
            })
            .and_then(|()| {
                Staging::create_in(&state, INSTALL_STAGING_PREFIX)
                    .map_err(|error| self.files_error(error))
            });
        let mut staging = match made {
            Ok(staging) => staging,
            Err(error) => return Err(self.roll_back(error, self.rollback(lock, None), record)),
        };
        let journal = InstallJournal::staging(self.made_folders, staging.name());
        let journal = match JournalFile::begin(&journals, journal, self.settings.faults) {
            Ok(journal) => journal,
            Err(error) => {
                let begun = Begun {
                    staging: Some(staging),
                    journal: None,
                };
                let rollback = self.rollback(lock, Some(begun));
                return Err(self.roll_back(self.files_error(error), rollback, record));
            }
        };
        staging.keep();
        if let Err(error) = self.pass(FaultPoint::Prepare, journal.path()) {
            let begun = Begun {
                staging: Some(staging),
                journal: Some(journal),
            };
            return Err(self.roll_back(error, self.rollback(lock, Some(begun)), record));
        }
        Ok(Prepared {
            folder,
            lock,
            staging,
            journal,
        })
    }

    /// Makes the destination and the missing folders above it, then the launcher's state folder in
    /// it, and gives the state folder. A state folder there already is another launcher's, which
    /// installs into the folder or did before this job began: a collision.
    fn make_state(&mut self) -> Result<PathBuf, InstallError> {
        self.make_destination()?;
        let destination = &self.plan.destination;
        let state = destination.join(STATE_DIR);
        match fs::create_dir(&state) {
            Ok(()) => Ok(state),
            Err(error) if error.kind() == io::ErrorKind::AlreadyExists => {
                Err(InstallError::Blocked(Blocker::Collision {
                    names: vec![STATE_DIR.to_owned()],
                }))
            }
            Err(error) if refuses_writes(&error) => {
                Err(InstallError::Blocked(Blocker::NotWritable {
                    path: destination.clone(),
                }))
            }
            Err(source) => Err(InstallError::Io {
                path: state,
                source,
            }),
        }
    }

    /// Passes the state folder `state` just made, then takes the installation's lock.
    fn lock(&self, state: &Path) -> Result<(InstallFolder, InstallLock), InstallError> {
        self.pass(FaultPoint::Prepare, state)?;
        let folder = InstallFolder::at(&self.plan.destination).map_err(folder_error)?;
        let lock = folder.lock().map_err(|error| self.lock_error(error))?;
        Ok((folder, lock))
    }

    /// Makes the destination and each missing folder above it, outermost first, counting those
    /// made and keeping the innermost, from which they go up should the install fail. A folder
    /// that another made meanwhile is not the install's, and neither is any above it, so the count
    /// starts again below it.
    fn make_destination(&mut self) -> Result<(), InstallError> {
        let plan = self.plan;
        let mut missing = Vec::new();
        for folder in plan.destination.ancestors() {
            match fs::symlink_metadata(folder) {
                Ok(_) => break,
                Err(error) if is_absent(&error) => missing.push(folder),
                Err(source) => {
                    return Err(InstallError::Io {
                        path: folder.to_path_buf(),
                        source,
                    });
                }
            }
        }
        for folder in missing.into_iter().rev() {
            match fs::create_dir(folder) {
                Ok(()) => {
                    self.made_folders += 1;
                    self.innermost_made = Some(folder.to_path_buf());
                }
                Err(error) if error.kind() == io::ErrorKind::AlreadyExists => {
                    self.made_folders = 0;
                    self.innermost_made = None;
                }
                Err(error) if refuses_writes(&error) => {
                    return Err(InstallError::Blocked(Blocker::NotWritable {
                        path: folder.parent().unwrap_or(folder).to_path_buf(),
                    }));
                }
                Err(source) => {
                    return Err(InstallError::Io {
                        path: folder.to_path_buf(),
                        source,
                    });
                }
            }
        }
        Ok(())
    }

    /// Judges the folder again under the lock, for links on its path and for the roots it holds,
    /// since either could have changed while the lock was not held. The state folder the install
    /// has just made is left out.
    fn judge_again(&self) -> Result<(), InstallError> {
        let plan = self.plan;
        let report = judge_with(&plan.destination, &plan.roots, 0, self.settings.folders)
            .map_err(InstallError::Destination)?;
        for blocker in report.blockers {
            match blocker {
                Blocker::Collision { mut names } => {
                    names.retain(|name| name != STATE_DIR);
                    if !names.is_empty() {
                        return Err(InstallError::Blocked(Blocker::Collision { names }));
                    }
                }
                other => return Err(InstallError::Blocked(other)),
            }
        }
        Ok(())
    }

    /// Reads every section of the launcher file against its table, then stages every file of the
    /// runtime it carries, in its archive's order, each checked against the release record as it
    /// is written and synced. On Unix the game's executable is made a program and every other file
    /// readable by all. What the receipt needs of the runtime is kept, and the runtime let go of.
    fn get_runtime<R: Read + Seek>(
        &self,
        launcher: &mut Sections<R>,
        staging: &Staging,
        sections: u64,
        tally: &mut Tally,
    ) -> Result<RuntimeRecord, InstallError> {
        self.begin(GET_RUNTIME)?;
        let told = tally.part(&self.job);
        launcher
            .verify(&Job {
                cancel: self.job.cancel,
                progress: &told,
            })
            .map_err(sections_error)?;
        tally.done = tally.done.saturating_add(sections);
        let mut payload = launcher.runtime().map_err(payload_error)?;
        let info = payload.build_info().clone();
        let entries = payload.entries().to_vec();
        for entry in &entries {
            let mut file = staging
                .create_file(&entry.name)
                .map_err(|error| self.files_error(error))?;
            let told = tally.part(&self.job);
            let copied = payload
                .copy_entry(
                    entry.index,
                    &mut file,
                    &Job {
                        cancel: self.job.cancel,
                        progress: &told,
                    },
                )
                .map_err(payload_error)?;
            if copied == 0 {
                told_empty(&told, &entry.name);
            }
            #[cfg(unix)]
            set_mode(
                &file,
                if crate::payload::roots::is_program(entry.name.as_str(), &info.executable) {
                    PROGRAM_MODE
                } else {
                    FILE_MODE
                },
            )
            .map_err(|source| InstallError::Io {
                path: entry.name.path_under(staging.path()),
                source,
            })?;
            close_synced(file, &entry.name.path_under(staging.path()))?;
            tally.done = tally.done.saturating_add(copied);
        }
        let runtime = RuntimeRecord {
            // A release record always lists its platform's executable.
            #[cfg(windows)]
            executable_sha256: info.files[&info.executable],
            version: info.version,
            commit: info.commit,
            platform: info.platform,
            executable: info.executable,
            build_info_sha256: payload.build_info_sha256(),
        };
        drop(payload);
        self.pass(FaultPoint::Stage, staging.path())?;
        Ok(runtime)
    }

    /// Stages the disc's `Gauntlet` and `carddemo` trees, every entry in the file table's order:
    /// a folder made, its empty ones included, a file copied, its digest held to the sets of
    /// fingerprints `candidates` still names, and synced. The cancel is looked at before every
    /// entry, as the installer looks, and a file of no bytes, which no block tells, is told once
    /// as it is made, so that every file the install makes is named in its progress. Then the list
    /// of what was copied and the launch settings are written into the state folder: automatic
    /// updates as a new installation has them, and the launcher copy of `platform` as the program
    /// the game hands a plain start to.
    fn copy_disc_files(
        &self,
        image: &mut GameCubeImage,
        prepared: &Prepared<'_>,
        platform: Platform,
        candidates: &mut Candidates,
        tally: &mut Tally,
    ) -> Result<(), InstallError> {
        self.begin(COPY_DISC_FILES)?;
        let staging = &prepared.staging;
        let entries = image.entries().to_vec();
        let mut folders = Vec::new();
        let mut files = Vec::new();
        for entry in &entries {
            self.check_cancel()?;
            let DiscEntryKind::File { size, .. } = entry.kind else {
                staging
                    .create_dir(&entry.path)
                    .map_err(|error| self.files_error(error))?;
                folders.push(entry.path.as_str().to_owned());
                continue;
            };
            let mut file = staging
                .create_file(&entry.path)
                .map_err(|error| self.files_error(error))?;
            let told = tally.part(&self.job);
            let sha256 = image
                .copy(
                    entry,
                    &mut file,
                    &Job {
                        cancel: self.job.cancel,
                        progress: &told,
                    },
                )
                .map_err(media_error)?;
            candidates.hold(&self.plan.disc_trust, entry.path.as_str(), sha256)?;
            if size == 0 {
                told_empty(&told, &entry.path);
            }
            close_synced(file, &entry.path.path_under(staging.path()))?;
            tally.done = tally.done.saturating_add(size);
            files.push(CopiedFile::new(entry.path.as_str(), size, sha256));
        }
        let state = prepared.folder.state_dir();
        DiscFiles::listing(folders, files)
            .write(&state)
            .map_err(|error| self.files_error(error))?;
        let settings = state.join(LAUNCH_SETTINGS);
        let text =
            LaunchSettings::fresh(installed_launcher_name(platform), AUTOMATIC_UPDATES_DEFAULT);
        write_text_atomic(&settings, &text, MAX_LAUNCH_SETTINGS_LEN)
            .map_err(|error| self.files_error(error))?;
        self.pass(FaultPoint::Stage, &settings)
    }

    /// Sets the disc's icon, read from its staged copy no further than a TPL may hold, into the
    /// staged game's executable, and gives what the receipt records of it.
    #[cfg(windows)]
    fn personalise(
        &self,
        image: &GameCubeImage,
        staging: &Staging,
        runtime: &RuntimeRecord,
    ) -> Result<SetIcon, InstallError> {
        self.begin(PERSONALISE)?;
        let icon = match icon_entry(image.entries()) {
            Some(entry) => entry.path.path_under(staging.path()),
            None => staging.path().join(DISC_ICON),
        };
        let tpl = read_bounded(&icon, MAX_TPL_LEN).map_err(|error| self.files_error(error))?;
        let executable = staging.path().join(&runtime.executable);
        let personalised =
            (self.settings.personalise)(&executable, &tpl).map_err(InstallError::Icon)?;
        self.pass(FaultPoint::Stage, &executable)?;
        Ok(SetIcon::of(runtime, &personalised))
    }

    /// Makes the folders the game keeps the player's saves and settings in, then copies the whole
    /// launcher file, through the handle its sections were found on, as the installation's copy of
    /// the launcher, a program on Unix, synced; and gives the copy's digest.
    fn copy_launcher<R: Read + Seek>(
        &self,
        launcher: &mut Sections<R>,
        staging: &Staging,
        platform: Platform,
        tally: &mut Tally,
    ) -> Result<Sha256Digest, InstallError> {
        self.begin(COPY_LAUNCHER)?;
        for folder in [SAVES_FOLDER, CONFIG_FOLDER] {
            staging
                .create_dir(&install_name(folder))
                .map_err(|error| self.files_error(error))?;
        }
        let name = install_name(installed_launcher_name(platform));
        let path = name.path_under(staging.path());
        let mut file = staging
            .create_file(&name)
            .map_err(|error| self.files_error(error))?;
        let told = tally.part(&self.job);
        let sha256 = launcher
            .copy_file(
                &mut file,
                &Job {
                    cancel: self.job.cancel,
                    progress: &told,
                },
            )
            .map_err(sections_error)?;
        #[cfg(unix)]
        set_mode(&file, PROGRAM_MODE).map_err(|source| InstallError::Io {
            path: path.clone(),
            source,
        })?;
        close_synced(file, &path)?;
        tally.done = tally.done.saturating_add(launcher.file_len());
        self.pass(FaultPoint::Stage, &path)?;
        Ok(sha256)
    }

    /// Runs the staged game with `--version`, once its executable is seen to be a regular file
    /// reached through no link, so that nothing planted at its name is run. A game that does not
    /// answer is a notice, and the install goes on; a cancel stops the game and the install.
    fn check_game(
        &self,
        staging: &Staging,
        runtime: &RuntimeRecord,
        notices: &mut Vec<InstallNotice>,
    ) -> Result<(), InstallError> {
        self.begin(CHECK_GAME)?;
        let executable = staging.path().join(&runtime.executable);
        no_links(&executable).map_err(|error| self.files_error(error))?;
        match fs::symlink_metadata(&executable) {
            Ok(metadata) if metadata.is_file() => {}
            Ok(_) => {
                return Err(InstallError::Io {
                    path: executable,
                    source: io::Error::new(io::ErrorKind::InvalidInput, "not a regular file"),
                });
            }
            Err(source) => {
                return Err(InstallError::Io {
                    path: executable,
                    source,
                });
            }
        }
        match (self.settings.probe)(&executable, self.job.cancel) {
            Ok(probe) if probe.succeeded() => {}
            Ok(probe) => notices.push(InstallNotice::ProbeFailed {
                status: probe.status.code(),
                first_line: probe.first_line,
                stderr_tail: probe.stderr_tail,
                start_error: None,
            }),
            Err(GameStartError::Cancelled) => return Err(InstallError::Cancelled),
            Err(error) => notices.push(InstallNotice::ProbeFailed {
                status: None,
                first_line: None,
                stderr_tail: String::new(),
                start_error: Some(error.to_string().into_boxed_str()),
            }),
        }
        self.pass(FaultPoint::Stage, &executable)
    }

    /// Puts every root in place and writes the receipt, never cancelled. The receipt in place is
    /// the commit point: a failure before it takes the install back, and from it on the
    /// installation stands, so that a failure to clean up is only a notice, which the next start
    /// finishes; a rollback beside a receipt that stands takes nothing back, and leaves the journal
    /// of the publish for the next start to finish from. The record of installations is then
    /// told, and the shell, and the progress reaches its total.
    fn publish(
        &self,
        prepared: Prepared<'a>,
        staged: Staged,
        record: &mut dyn FolderRecord,
    ) -> Result<Installed, InstallFailure> {
        self.job.progress.phase(PUBLISH);
        let plan = self.plan;
        let Prepared {
            folder,
            lock,
            staging,
            mut journal,
        } = prepared;
        let Staged {
            runtime,
            receipt,
            mut notices,
            tally,
        } = staged;
        if let Err(error) = self.put_in_place(&folder, &staging, &mut journal, &receipt) {
            let begun = Begun {
                staging: Some(staging),
                journal: Some(journal),
            };
            return Err(self.roll_back(error, self.rollback(lock, Some(begun)), record));
        }
        let cleaned = self
            .pass(FaultPoint::Publish, journal.path())
            .and_then(|()| journal.committed().map_err(|error| self.files_error(error)))
            .and_then(|()| {
                clean_up(Some(staging), &journal, self.settings.faults)
                    .map_err(|error| self.files_error(error))
            });
        if let Err(error) = cleaned {
            notices.push(InstallNotice::CleanupLeft {
                detail: error.to_string().into(),
            });
        }
        if let Err(error) = record.installed(&plan.destination) {
            notices.push(InstallNotice::NotRecorded {
                detail: error.to_string().into(),
            });
        }
        (self.settings.notify_shell)(&plan.destination.join(&runtime.executable));
        self.job.progress.advance(tally.total, tally.total, None);
        drop(lock);
        Ok(Installed {
            folder,
            receipt,
            notices,
        })
    }

    /// Puts every root of the staging in place and writes the receipt: the staged tree synced
    /// first and the journal moved to publishing with the roots and the receipt, so that the moves
    /// can be finished from it, each root recorded as it moves, then the receipt written. A write
    /// that succeeded is the commit point; one that failed is too when it left the receipt in
    /// place, as one can after its rename, in putting the rename on disk.
    fn put_in_place(
        &self,
        folder: &InstallFolder,
        staging: &Staging,
        journal: &mut JournalFile<'_>,
        receipt: &Receipt,
    ) -> Result<(), InstallError> {
        let plan = self.plan;
        staging
            .sync_folders()
            .map_err(|error| self.files_error(error))?;
        journal
            .publishing(&plan.roots, receipt)
            .map_err(|error| self.files_error(error))?;
        self.pass(FaultPoint::Publish, journal.path())?;
        staging
            .publish_new(&plan.roots, &plan.destination, journal)
            .map_err(|error| self.files_error(error))?;
        self.pass(FaultPoint::Publish, journal.path())?;
        commit_receipt(receipt, folder).map_err(|error| self.files_error(error))
    }
}

/// The install's failure for `error` before it made anything in the folder.
fn nothing_made(error: InstallError) -> InstallFailure {
    InstallFailure {
        error,
        changes: Changes::None,
    }
}

/// The install's failure for `error`, met as it judged `destination` again before it made
/// anything there: nothing is made, unless the folder's probe could not remove an entry it made,
/// which the error names and which is left, for a probe of that folder a minute or more later to
/// remove when it can.
fn judging_failed(error: InstallError, destination: &Path) -> InstallFailure {
    let left = matches!(
        &error,
        InstallError::Destination(DestinationError::Files(FilesError::Io { path, .. }))
            if made_by_probe(path, destination)
    );
    InstallFailure {
        error,
        changes: if left { Changes::Kept } else { Changes::None },
    }
}

/// Whether `path`, named by a failed judging of `destination`, is an entry the folder's probe
/// made: one of a probe's names, in the destination or a folder above it, where the probe makes
/// its entries, and itself no folder on the destination's path, which is the judging's to look at.
fn made_by_probe(path: &Path, destination: &Path) -> bool {
    let named = path
        .file_name()
        .and_then(|name| name.to_str())
        .is_some_and(|name| is_staging_name(PROBE_PREFIX, name));
    named
        && path
            .parent()
            .is_some_and(|folder| destination.starts_with(folder))
        && !destination.starts_with(path)
}

/// What the receipt records of the icon set into the game's executable: the executable's digest
/// with the icon in it, in place of the one the release lists, and where the icon came from. An
/// install that sets no icon records neither.
#[derive(Clone, Debug, Default)]
struct SetIcon {
    /// The digest of each installed file whose bytes are not the ones the release lists, by its
    /// name there.
    installed_digests: BTreeMap<String, String>,
    /// Where the icon came from, and what the executable was before.
    disc_icon: Option<DiscIcon>,
}

#[cfg(windows)]
impl SetIcon {
    /// What the receipt records of the executable of `runtime`, `personalised`.
    fn of(runtime: &RuntimeRecord, personalised: &Personalised) -> SetIcon {
        SetIcon {
            installed_digests: BTreeMap::from([(
                runtime.executable.clone(),
                personalised.executable_sha256.hex(),
            )]),
            disc_icon: Some(DiscIcon {
                path: DISC_ICON.to_owned(),
                sha256: personalised.icon_sha256.hex(),
                release_executable_sha256: runtime.executable_sha256.hex(),
                other: Map::new(),
            }),
        }
    }
}

/// The receipt of an install of the disc in `image` and of `runtime`, whose launcher copy has the
/// digest `launcher_sha256`, with what `icon` records of the icon set into the executable.
fn receipt_of(
    image: &GameCubeImage,
    runtime: &RuntimeRecord,
    launcher_sha256: Sha256Digest,
    icon: SetIcon,
) -> Receipt {
    Receipt {
        schema: RECEIPT_SCHEMA,
        min_launcher: MIN_LAUNCHER.to_owned(),
        version: runtime.version.clone(),
        commit: runtime.commit.clone(),
        platform: runtime.platform.as_str().to_owned(),
        disc: GUNE5D.to_owned(),
        disc_revision: image.revision(),
        build_info_sha256: runtime.build_info_sha256.hex(),
        installed_digests: icon.installed_digests,
        disc_icon: icon.disc_icon,
        launcher: InstalledLauncher {
            name: installed_launcher_name(runtime.platform).to_owned(),
            sha256: launcher_sha256.hex(),
            other: Map::new(),
        },
        other: Map::new(),
    }
}

/// Tells `told` that the file `name`, which holds no bytes and so had no block to tell, is made.
fn told_empty(told: &RunningTotal<'_>, name: &RelPath) {
    told.advance(0, 0, Some(name));
}

/// Writes the staged file `file`, at `path`, through to its disk, then closes it, before the next
/// is made.
fn close_synced(file: File, path: &Path) -> Result<(), InstallError> {
    file.sync_all().map_err(|source| InstallError::Io {
        path: path.to_path_buf(),
        source,
    })
}

/// Gives the open file `file` the mode `mode`.
#[cfg(unix)]
pub(crate) fn set_mode(file: &File, mode: u32) -> io::Result<()> {
    use std::os::unix::fs::PermissionsExt;

    file.set_permissions(fs::Permissions::from_mode(mode))
}

/// The install's failure for why the folder it made could not be taken as an installation's: a
/// link or a file on its path refuses the folder as the judging refuses it.
fn folder_error(error: FolderError) -> InstallError {
    match error {
        FolderError::Links { path } => InstallError::Blocked(Blocker::Links { path }),
        FolderError::NotDirectory { path } => InstallError::Blocked(Blocker::NotDirectory { path }),
        FolderError::Absent { path } => InstallError::Io {
            path,
            source: io::Error::from(io::ErrorKind::NotFound),
        },
        FolderError::Io { path, source } => InstallError::Io { path, source },
    }
}

/// The install's failure for what reading the launcher file's sections reported.
fn sections_error(error: SectionsError) -> InstallError {
    match error {
        SectionsError::Cancelled => InstallError::Cancelled,
        other => InstallError::Launcher(other),
    }
}

/// The install's failure for what reading the runtime reported.
fn payload_error(error: PayloadError) -> InstallError {
    match error {
        PayloadError::Cancelled | PayloadError::Sections(SectionsError::Cancelled) => {
            InstallError::Cancelled
        }
        other => InstallError::Runtime(other),
    }
}

/// The install's failure for what reading the disc's image reported.
fn media_error(error: MediaError) -> InstallError {
    match error {
        MediaError::Cancelled => InstallError::Cancelled,
        other => InstallError::Image(other),
    }
}
