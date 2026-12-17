//! A window session owns its plans and workers; every request names the folder it concerns.

use std::collections::BTreeMap;
use std::ffi::OsString;
use std::fs::File;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, MutexGuard};
use std::time::{Duration, SystemTime};

use gdl_extract::Expansion;
use gdl_files::{Cancel, Hold, Job, NoProgress, PhaseId, Progress, RelPath, no_links};
use gdl_install::expansions::{self, ChangeRequest, ExpansionFailure, PlannedChange};
use gdl_install::{
    Access, DiscTrust, ExpansionRecovery, FolderRecord, InstallError, InstallFailure,
    InstallFolder, InstallPlan, Installed, PlanSource, Probed, RecoverError, Recovered,
    RecoveryOutcome, Sections, UpdateError, UpdateFailure, UpdateOutcome, UpdateRecovery,
    UpdateRequest, UpdateSource,
};
use gdl_media::GameCubeImage;
use gdl_release::{
    Answer, Feed, FeedConfig, Platform, ReleaseError, SECONDARY_LIMIT_WAIT, UpdateCheck, Version,
};
use serde::Serialize;

use crate::error::{Action, ChangesView, LauncherError, SessionError};
use crate::expansion_cards;
use crate::game::GameWatch;
use crate::handing_over::{self, AfterUpdate};
use crate::headless::{OwnFile, shown};
use crate::job::{
    JobEnd, JobId, JobKind, JobResult, JobSink, JobSlot, JobStart, JobView, Outcome, ProgressScope,
};
use crate::log::{LauncherLog, Level};
use crate::mode::{self, FolderFacts, LaunchSettingsFacts, Mode};
use crate::path_arg::{GivenPaths, PathArg};
use crate::plans::{
    Plans, StoredPlan, StoredSource, expansion_change_kind, expansion_change_phases,
    expansion_phases, install_phases, recovery_phases, update_phases,
};
use crate::prefs::{
    HeldUpdate, KnownInstallation, KnownState, PrefsRecord, PrefsStore, TEXT_SIZES, Written,
};
use crate::startup::{self, StartInputs, StartedBy};
use crate::updating::{self, SourceChoice};
use crate::view::expansion::{ChangePlanView, ExpansionCard, ExpansionPlanView};
use crate::view::folder::{FolderView, FoldersView};
use crate::view::game::GameState;
use crate::view::input::{ChangeRequestView, ExpansionId, PrefsPatch, Purpose, Slot, UpdateFrom};
use crate::view::install::{
    DefaultFolder, DiscIconView, InstallPlanView, InstallStatus, LicenceText, SourceReport,
};
use crate::view::recovery::{RecoverPlanView, RecoveredView};
use crate::view::update::{ReleaseNotes, UpdateOffer, UpdatePlanView, UpdateStatus};
use crate::web_engine_env::Assignment;
use crate::window_args::WindowArgs;

/// What starts an installation's launcher copy for a hand-over: given its folder, its platform
/// and the environment the copy gets, it gives the copy's process id.
type CopyStarter = fn(&Path, Platform, Option<&[(OsString, OsString)]>) -> std::io::Result<u32>;

/// Inputs captured by the program before opening its window. Tests supply temporary roots.
pub struct SessionEnv {
    pub running: Version,
    pub commit: Option<&'static str>,
    pub features: &'static [&'static str],
    pub platform: Option<Platform>,
    pub web_engine: Option<String>,
    pub web_engine_defaults: Vec<Assignment>,
    pub own: OwnFile,
    pub own_path: Option<PathBuf>,
    pub home: PathBuf,
    pub config_dir: PathBuf,
    pub local_data_dir: PathBuf,
    pub environment: Vec<(OsString, OsString)>,
    pub feed: FeedConfig,
    pub now: fn() -> SystemTime,
    /// What a GameCube disc's files are held to as an install plans and copies them.
    pub disc_trust: DiscTrust,
}

/// Why the window opened; the hand-over result belongs to this run alone.
pub enum StartHint {
    None,
    AfterUpdate(AfterUpdate),
    GameStopped,
    /// A plain start of the game, handed to the launcher, which has yet to decide whether to play,
    /// update or open its window; a window it opens without updating shows as an ordinary start.
    AutomaticRun,
    /// An automatic run updating the installation on the scroll before it plays.
    AutomaticUpdate,
    /// The copy an automatic update put in place, which plays; its window opens only when the game
    /// cannot be started, and then shows the hand-over as `AfterUpdate` does.
    PlayAfterUpdate(AfterUpdate),
}

/// Receives the final state of a game started by this session, outside the session's locks.
pub trait GameWatcher: Send + Sync {
    fn ended(&self, game: &GameState);
}

type Planner = fn(
    &mut GameCubeImage,
    &mut Sections<File>,
    &Path,
    &str,
    &DiscTrust,
) -> Result<InstallPlan, InstallError>;
type Installer = fn(
    &InstallPlan,
    &mut GameCubeImage,
    &mut Sections<File>,
    &mut dyn FolderRecord,
    &Job<'_>,
) -> Result<Installed, InstallFailure>;
type Updater = fn(UpdateRequest<'_>, &Job<'_>) -> Result<UpdateOutcome, UpdateFailure>;

/// Each licence is bounded independently of the runtime's much larger payload limit.
pub const MAX_LICENCE_LEN: u64 = 1 << 20;
/// Bounds the page's list even when a runtime contains many small notices.
pub const MAX_LICENCES: usize = 500;

struct Shared {
    running: Version,
    platform: Option<Platform>,
    own: Mutex<OwnFile>,
    prefs: PrefsStore,
    log: Arc<LauncherLog>,
    recovered: Mutex<BTreeMap<PathBuf, Vec<Expansion>>>,
    now: fn() -> SystemTime,
    planner: Planner,
    installer: Installer,
    updater: Updater,
    feed: FeedConfig,
    check: Mutex<Option<UpdateCheck>>,
    notes: Mutex<Option<(u64, Box<gdl_release::Release>)>>,
    disc_trust: DiscTrust,
}

/// Blocking operations used by the window, independent of any window runtime.
pub struct Session {
    shared: Arc<Shared>,
    launcher: LauncherView,
    home: PathBuf,
    own_path: Option<PathBuf>,
    args: WindowArgs,
    hint: Mutex<StartHint>,
    expansions_override: Mutex<Option<bool>>,
    opened: Mutex<Option<(PathBuf, StartedBy)>>,
    given: Mutex<GivenPaths>,
    plans: Mutex<Plans>,
    jobs: JobSlot,
    offered: Mutex<Option<(PathBuf, Version)>>,
    environment: Vec<(OsString, OsString)>,
    web_engine_defaults: Vec<Assignment>,
    game: Mutex<GameWatch>,
}

impl Session {
    /// Opens per-user preferences and prepares a log without choosing or changing an installation.
    pub fn new(env: SessionEnv, args: &WindowArgs, hint: StartHint) -> Self {
        let (prefs, note) = PrefsStore::open(&env.config_dir, &env.running);
        let log = Arc::new(LauncherLog::new(&env.local_data_dir));
        if let Some(path) = &args.diagnostic_log {
            log.also_to(path);
        }
        if let Some(note) = note {
            log.line(Level::Warn, &format!("Preferences: {note:?}"));
        }
        let launcher = LauncherView {
            version: env.running.to_string(),
            commit: env.commit,
            platform: env.platform.map(Platform::as_str),
            web_engine: env.web_engine,
            features: env.features,
            automatic_updates: env.platform.is_some_and(gdl_install::hands_off),
        };
        let check = prefs
            .read()
            .update_check
            .as_ref()
            .and_then(UpdateCheck::from_value);
        Self {
            shared: Arc::new(Shared {
                running: env.running,
                platform: env.platform,
                own: Mutex::new(env.own),
                prefs,
                log,
                recovered: Mutex::new(BTreeMap::new()),
                now: env.now,
                planner: gdl_install::plan_install,
                installer: gdl_install::install_game,
                updater: gdl_install::update,
                feed: env.feed,
                check: Mutex::new(check),
                notes: Mutex::new(None),
                disc_trust: env.disc_trust,
            }),
            launcher,
            home: env.home,
            own_path: env.own_path,
            args: args.clone(),
            hint: Mutex::new(hint),
            expansions_override: Mutex::new(None),
            opened: Mutex::new(None),
            given: Mutex::new(GivenPaths::default()),
            plans: Mutex::new(Plans::default()),
            jobs: JobSlot::default(),
            offered: Mutex::new(None),
            environment: env.environment,
            web_engine_defaults: env.web_engine_defaults,
            game: Mutex::new(GameWatch::default()),
        }
    }

    /// Chooses startup once. A page reload reads that same folder's current state.
    pub fn open(&self) -> Result<SessionView, LauncherError> {
        let mut opened = lock(&self.opened);
        if opened.is_none() {
            if let Some(path) = &self.args.directory {
                checked(path)?;
            }
            for path in &self.args.paths {
                checked(path)?;
            }
            let prefs = self.shared.prefs.read();
            let choice = startup::choose_start(
                &StartInputs {
                    directory: self.args.directory.as_deref(),
                    own_folder: self.own_path.as_deref().and_then(Path::parent),
                    known: &prefs.installations,
                    home: &self.home,
                    running: &self.shared.running,
                },
                &|path| InstallFolder::inspect(path, &self.shared.running),
            )
            .map_err(|error| problem(SessionError::DefaultFolderUnavailable(error)))?;
            checked(&choice.folder)?;
            if (!choice.forget.is_empty() || self.args.expansions.is_some())
                && let Err(error) = self.shared.prefs.update(|prefs| {
                    prefs
                        .installations
                        .retain(|entry| !choice.forget.contains(&entry.path));
                    if let Some(shown) = self.args.expansions {
                        prefs.show_expansions = Some(shown);
                    }
                })
            {
                self.shared
                    .log
                    .line(Level::Warn, &problem(SessionError::Prefs(error)).detail);
                *lock(&self.expansions_override) = self.args.expansions;
            }
            self.given(&choice.folder);
            self.given(Path::new(&choice.inspection.path));
            for entry in self.shared.prefs.read().installations {
                self.given(Path::new(&entry.path));
            }
            for path in &self.args.paths {
                self.given(path);
            }
            *opened = Some((choice.folder, choice.by));
        }
        let (path, started_by) = opened.as_ref().expect("startup chosen");
        // A reload cannot select an installation log while a job may remove that state.
        let _plans = lock(&self.plans);
        let start = self.folder_open(path, Purpose::Installation)?;
        self.given(Path::new(&start.path));
        if self.jobs.running().is_none() {
            self.shared.move_log(&start);
        }
        let prefs = self.shared.prefs.read();
        let expansions_shown =
            lock(&self.expansions_override).unwrap_or_else(|| prefs.expansions_shown());
        let (hint, after_update) = match &*lock(&self.hint) {
            StartHint::None | StartHint::AutomaticRun => ("none", None),
            StartHint::GameStopped => ("gameStopped", None),
            StartHint::AutomaticUpdate => ("automaticUpdate", None),
            StartHint::AfterUpdate(result) | StartHint::PlayAfterUpdate(result) => {
                ("afterUpdate", Some(AfterUpdateView::from(result)))
            }
        };
        Ok(SessionView {
            launcher: self.launcher.clone(),
            prefs: PrefsView {
                writable: self.shared.prefs.writable(),
                read_only: self.shared.prefs.read_only(),
                text_size: prefs.text_size.unwrap_or(TEXT_SIZES[0]),
                text_sizes: TEXT_SIZES.to_vec(),
                show_expansions: expansions_shown,
            },
            installations: prefs
                .installations
                .into_iter()
                .map(|entry| KnownInstallationView {
                    path: shown(Path::new(&entry.path)),
                    state: entry.state,
                    last_used: entry.last_used,
                })
                .collect(),
            start,
            started_by: *started_by,
            hint,
            after_update,
            paths: self.args.paths.iter().map(|path| shown(path)).collect(),
            expansions_shown,
            game: self.game_status(),
            job: self.jobs.running(),
            offered: lock(&self.offered)
                .as_ref()
                .map(|(path, version)| OfferedLauncher {
                    path: shown(path),
                    version: version.to_string(),
                }),
        })
    }

    /// Reading a folder never grants permission to change it.
    pub fn folder_open(&self, path: &Path, purpose: Purpose) -> Result<FolderView, LauncherError> {
        let path = checked(path)?;
        Ok(self.shared.folder_view(path.as_path(), purpose))
    }

    /// Chooses a default without creating it, and measures the existing ancestor's free space.
    pub fn install_default(&self) -> Result<DefaultFolder, LauncherError> {
        let path = startup::default_folder(&self.home, &|path| {
            InstallFolder::inspect(path, &self.shared.running)
        })
        .map_err(|error| problem(SessionError::DefaultFolderUnavailable(error)))?;
        checked(&path)?;
        let free_bytes = gdl_files::nearest_existing(&path)
            .ok()
            .and_then(|existing| gdl_files::volume_of(&existing).ok())
            .map(|volume| volume.available);
        self.given(&path);
        self.given(&path.join(startup::DEFAULT_FOLDER));
        Ok(DefaultFolder {
            path: shown(&path),
            free_bytes,
        })
    }

    /// Reads destination facts without probes, a lock or a disc. Authorized planning still
    /// checks writability and case handling before an installation can start.
    pub fn install_inspect(&self, path: &Path) -> Result<InstallStatus, LauncherError> {
        self.install_inspect_with(path, gdl_install::inspect_destination)
    }

    fn install_inspect_with(
        &self,
        path: &Path,
        judge: impl FnOnce(
            &Path,
            &[RelPath],
            u64,
        )
            -> Result<gdl_install::DestinationReport, gdl_install::DestinationError>,
    ) -> Result<InstallStatus, LauncherError> {
        let path = checked(path)?;
        let inspection = InstallFolder::inspect(path.as_path(), &self.shared.running);
        let report = judge(
            path.as_path(),
            &gdl_install::install_names(self.shared.platform),
            0,
        )
        .map_err(|error| LauncherError::destination(&error))?;
        let status = InstallStatus::from_reports(&inspection, &report);
        if status.suggested.is_some() && self.check_given(path.as_path()).is_ok() {
            // Only a folder already chosen in Rust can authorize its fixed installation child.
            self.given(&path.as_path().join(startup::DEFAULT_FOLDER));
        }
        Ok(status)
    }

    /// Finds the chosen installation or its first direct child, with no recursive search.
    pub fn locate(&self, chosen: &Path) -> Result<Option<FolderView>, LauncherError> {
        let chosen = checked(chosen)?;
        let inspect = |path: &Path| InstallFolder::inspect(path, &self.shared.running);
        let mut found = startup::holds_launcher_state(&inspect(chosen.as_path()))
            .then(|| chosen.as_path().to_path_buf());
        if found.is_none() && no_links(chosen.as_path()).is_ok() {
            let mut children: Vec<_> = std::fs::read_dir(chosen.as_path())
                .into_iter()
                .flatten()
                .filter_map(Result::ok)
                .filter(|entry| entry.file_type().is_ok_and(|kind| kind.is_dir()))
                .map(|entry| entry.path())
                .collect();
            children.sort();
            found = children
                .into_iter()
                .find(|path| startup::holds_launcher_state(&inspect(path)));
        }
        found
            .map(|path| {
                let view = self.folder_open(&path, Purpose::Installation)?;
                self.given(&path);
                self.given(Path::new(&view.path));
                Ok(view)
            })
            .transpose()
    }

    /// Keeps the reader's full verdict even when the expansion planner accepts its container.
    pub fn source_identify(&self, path: &Path, slot: Slot) -> SourceReport {
        let mut report = SourceReport {
            path: shown(path),
            slot,
            console: None,
            container: "unknown",
            title: None,
            serial: None,
            revision: None,
            region: None,
            verdict: "refused",
            problem: None,
            size_bytes: None,
            files: Vec::new(),
        };
        let path = match checked(path) {
            Ok(path) => path,
            Err(error) => {
                report.problem = Some(error);
                return report;
            }
        };
        let dump = match slot {
            Slot::Gamecube => None,
            Slot::N64 => Some(expansions::identify_dump(Expansion::N64, path.as_path())),
            Slot::Dreamcast => Some(expansions::identify_dump(
                Expansion::Dreamcast,
                path.as_path(),
            )),
        };
        // Expansion identification resolves extractor-style paths but omits display metadata
        // and the trust verdict. Read its resolved source to retain both in the page's report.
        let read_at = match &dump {
            Some(Ok(dump)) => dump.read_at.clone(),
            Some(Err(_)) => gdl_media::dump_path(path.as_path()),
            None => path.as_path().to_path_buf(),
        };
        let identity = match gdl_media::identify(&read_at) {
            Ok(identity) => identity,
            Err(error) => {
                report.problem = Some(LauncherError::media(&error));
                return report;
            }
        };
        report.console = identity.console.map(Slot::from);
        report.container = identity.container.as_str();
        report.title = identity.title;
        report.serial = identity.serial;
        report.revision = identity.revision;
        report.region = identity.region.map(|region| match region {
            gdl_media::Region::Japan => "japan",
            gdl_media::Region::NorthAmerica => "northAmerica",
            gdl_media::Region::Europe => "europe",
        });
        report.size_bytes = match &identity.source {
            gdl_media::Source::N64 { size, .. } | gdl_media::Source::GameCube { size, .. } => {
                Some(*size)
            }
            gdl_media::Source::Dreamcast { tracks, .. } => tracks
                .iter()
                .try_fold(0_u64, |sum, track| sum.checked_add(track.size?)),
            gdl_media::Source::Unread => None,
        };
        report.problem = match identity.verdict {
            gdl_media::Verdict::Refused(refusal) if refusal.refuses_container() => {
                Some(LauncherError::dump_refusal(refusal, Some(report.container)))
            }
            _ if report.console != Some(slot) => Some(problem(SessionError::WrongSlot {
                found: report.console,
                wanted: slot,
            })),
            _ => match dump {
                Some(Err(expansions::IdentifyError::Refused(refusal))) => {
                    Some(LauncherError::dump_refusal(refusal, Some(report.container)))
                }
                Some(Err(error)) => Some(LauncherError::identify(&error, slot)),
                _ => match identity.verdict {
                    gdl_media::Verdict::Refused(refusal) => {
                        Some(LauncherError::dump_refusal(refusal, Some(report.container)))
                    }
                    _ => None,
                },
            },
        };
        report.verdict = if report.problem.is_some() {
            "refused"
        } else {
            match identity.verdict {
                gdl_media::Verdict::Supported => "supported",
                gdl_media::Verdict::Unchecked => "unchecked",
                gdl_media::Verdict::Refused(_) => "refused",
            }
        };
        if slot != Slot::Gamecube && report.console == Some(slot) {
            report.files = match identity.source {
                gdl_media::Source::N64 { .. } => vec![shown(&read_at)],
                gdl_media::Source::Dreamcast { sheet, tracks, .. } => {
                    let folder = sheet.parent().unwrap_or(Path::new(""));
                    std::iter::once(shown(&sheet))
                        .chain(tracks.iter().map(|track| shown(&folder.join(&track.name))))
                        .collect()
                }
                _ => Vec::new(),
            };
        }
        report
    }

    /// Decodes the bounded first icon frame in memory; missing or damaged icons remain absent.
    pub fn disc_icon(&self, folder: &Path) -> Result<Option<DiscIconView>, LauncherError> {
        let folder = checked(folder)?;
        let bytes = gdl_files::read_bounded(
            &folder.as_path().join(gdl_install::DISC_ICON),
            gdl_media::MAX_TPL_LEN,
        )
        .ok();
        Ok(bytes
            .and_then(|bytes| gdl_media::first_frame(&bytes).ok())
            .map(DiscIconView::from))
    }

    /// Reads only bounded licence entries from this launcher's checked runtime section.
    pub fn licence_texts(&self) -> Result<Vec<LicenceText>, LauncherError> {
        let mut own = lock(&self.shared.own);
        if matches!(&*own, Ok(None)) {
            return Ok(Vec::new());
        }
        let mut payload = sections(&mut own)?
            .runtime()
            .map_err(|error| LauncherError::payload(&error))?;
        let entries: Vec<_> = payload
            .entries()
            .iter()
            .filter(|entry| {
                entry
                    .name
                    .as_str()
                    .split_once('/')
                    .is_some_and(|(folder, _)| folder == gdl_install::LICENCE_FOLDER)
                    && entry.size <= MAX_LICENCE_LEN
            })
            .take(MAX_LICENCES)
            .map(|entry| (entry.index, entry.name.as_str().to_owned()))
            .collect();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        entries
            .into_iter()
            .map(|(index, name)| {
                let mut bytes = Vec::new();
                payload
                    .copy_entry(index, &mut bytes, &job)
                    .map_err(|error| LauncherError::payload(&error))?;
                Ok(LicenceText {
                    name,
                    text: String::from_utf8_lossy(&bytes).into_owned(),
                })
            })
            .collect()
    }

    /// Formats captured environment and a fresh inspection; copying diagnostics never changes a folder.
    pub fn diagnostics(
        &self,
        folder: Option<&Path>,
        last_error: Option<&serde_json::Value>,
    ) -> Result<String, LauncherError> {
        self.diagnostics_with(folder, last_error, gdl_install::windows_build)
    }

    fn diagnostics_with(
        &self,
        folder: Option<&Path>,
        last_error: Option<&serde_json::Value>,
        windows_build: impl FnOnce() -> Option<u32>,
    ) -> Result<String, LauncherError> {
        let folder = folder.map(checked).transpose()?;
        let inspection =
            folder.map(|folder| InstallFolder::inspect(folder.as_path(), &self.shared.running));
        let tail = self.shared.log.tail(crate::log::DIAGNOSTIC_TAIL_LINES);
        Ok(crate::diagnostics::details(&crate::diagnostics::Details {
            launcher: &self.launcher,
            os: std::env::consts::OS,
            architecture: std::env::consts::ARCH,
            windows_build: windows_build(),
            home: &self.home,
            environment: &self.environment,
            web_engine_defaults: &self.web_engine_defaults,
            inspection: inspection.as_ref(),
            last_error,
            log_tail: &tail,
        }))
    }

    /// Changes only accepted text sizes, with a later preferences file retained byte for byte.
    pub fn prefs_set(&self, patch: PrefsPatch) -> Result<PrefsView, LauncherError> {
        if let Some(size) = patch.text_size {
            if !TEXT_SIZES.contains(&size) {
                return Err(problem(SessionError::TextSize { given: size }));
            }
            self.shared
                .prefs
                .update(|prefs| prefs.text_size = Some(size))
                .map_err(|error| problem(SessionError::Prefs(error)))?;
        }
        let prefs = self.shared.prefs.read();
        Ok(PrefsView {
            writable: self.shared.prefs.writable(),
            read_only: self.shared.prefs.read_only(),
            text_size: prefs.text_size.unwrap_or(TEXT_SIZES[0]),
            text_sizes: TEXT_SIZES.to_vec(),
            show_expansions: lock(&self.expansions_override)
                .unwrap_or_else(|| prefs.expansions_shown()),
        })
    }

    /// Resolves only named, fixed destinations; the page never supplies an arbitrary URL.
    pub fn link_url(&self, id: &str) -> Result<String, LauncherError> {
        crate::links::link_url(id)
            .ok_or_else(|| problem(SessionError::LinkUnknown { id: id.into() }))
    }

    /// Starts the updated installation's launcher with the captured startup environment.
    pub fn hand_over(&self, root: &Path) -> Result<u32, LauncherError> {
        self.start_copy(root, gdl_install::hand_over)
    }

    /// Starts the installation's launcher copy that an automatic update put in place, which plays
    /// once this launcher has gone, with the captured startup environment.
    pub fn hand_over_and_play(&self, root: &Path) -> Result<u32, LauncherError> {
        self.start_copy(root, gdl_install::hand_over_and_play)
    }

    /// Starts the launcher copy of the installation at `root`, a folder the program gave, through
    /// `start`, with the captured startup environment.
    fn start_copy(&self, root: &Path, start: CopyStarter) -> Result<u32, LauncherError> {
        let root = checked(root)?;
        self.check_given(root.as_path())?;
        let platform = self
            .shared
            .platform
            .ok_or_else(|| problem(SessionError::NoRuntime))?;
        start(root.as_path(), platform, Some(&self.environment))
            .map_err(|error| LauncherError::installed_launcher(&error))
    }

    /// Starts the game of the installation at `folder`, a folder the program gave, as an automatic
    /// run plays: as Play starts it, its output captured and the startup environment given, but
    /// neither watched nor waited for, since the launcher leaves once it has started. The caller
    /// may let the process go.
    pub fn play(&self, folder: &Path) -> Result<gdl_install::GameProcess, LauncherError> {
        let folder = checked(folder)?;
        self.check_given(folder.as_path())?;
        let installation =
            InstallFolder::at(folder.as_path()).map_err(|error| LauncherError::folder(&error))?;
        let game = self
            .launch_captured(&installation)
            .map_err(|error| LauncherError::launch(&error))?;
        self.shared.log.line(
            Level::Info,
            &format!(
                "Game started without a window: pid {}; folder {}; kept in job: {}",
                game.id(),
                installation.root().display(),
                game.kept_in_job
            ),
        );
        Ok(game)
    }

    /// Starts the game of `folder` as every start of this session does: its output captured, with
    /// the startup environment.
    fn launch_captured(
        &self,
        folder: &InstallFolder,
    ) -> Result<gdl_install::GameProcess, gdl_install::LaunchError> {
        gdl_install::launch(
            folder,
            &self.shared.running,
            &gdl_install::LaunchOptions { capture: true },
            &self.environment,
        )
    }

    /// Names why the window opens when the run decides it only after the session began: an
    /// automatic run that updates on the scroll. The window built after it reads the new hint.
    pub fn set_start_hint(&self, hint: StartHint) {
        *lock(&self.hint) = hint;
    }

    /// The session's clock, by which it writes the times it records.
    pub fn now(&self) -> SystemTime {
        (self.shared.now)()
    }

    /// Starts a known installation's copy only while the current actions still offer it.
    pub fn start_installed_launcher(&self, folder: &Path) -> Result<u32, LauncherError> {
        self.start_installed_launcher_with(folder, gdl_install::start_installed_launcher)
    }

    /// Opens the offered copy after this launcher exits, retaining ownership if starting fails.
    pub fn hand_over_installed_launcher(&self, folder: &Path) -> Result<u32, LauncherError> {
        self.start_installed_launcher_with(folder, gdl_install::hand_over_installed_launcher)
    }

    fn start_installed_launcher_with(
        &self,
        folder: &Path,
        start: impl FnOnce(&Path, Platform, Option<&[(OsString, OsString)]>) -> std::io::Result<u32>,
    ) -> Result<u32, LauncherError> {
        let folder = checked(folder)?;
        self.check_given(folder.as_path())?;
        let view = self
            .shared
            .folder_view(folder.as_path(), Purpose::Installation);
        let offered = view
            .problem
            .as_ref()
            .is_some_and(|error| error.actions.contains(&Action::OpenInstalledLauncher))
            || [Expansion::N64, Expansion::Dreamcast]
                .into_iter()
                .any(|expansion| {
                    let card = self
                        .shared
                        .expansion_card(folder.as_path(), expansion, &view);
                    card.state == "newer"
                        && card
                            .actions
                            .contains(&expansion_cards::CardAction::OpenInstalledLauncher)
                });
        if !offered {
            return Err(problem(SessionError::NotOffered));
        }
        let platform = self
            .shared
            .platform
            .ok_or_else(|| problem(SessionError::NotOffered))?;
        start(folder.as_path(), platform, Some(&self.environment))
            .map_err(|error| LauncherError::installed_launcher(&error))
    }

    /// Turns the game's automatic updates on or off in an installation this launcher made and may
    /// change, in a folder the program gave, and answers the folder as it then stands. Another
    /// folder is refused before anything under it is read for a change or written.
    pub fn launch_settings_set(
        &self,
        folder: &Path,
        automatic_updates: bool,
    ) -> Result<FolderView, LauncherError> {
        let folder = checked(folder)?;
        self.check_given(folder.as_path())?;
        let view = self
            .shared
            .folder_view(folder.as_path(), Purpose::Installation);
        if !view.can_change {
            return Err(problem(SessionError::NotChangeable {
                path: folder.as_path().into(),
            }));
        }
        let installation =
            InstallFolder::at(folder.as_path()).map_err(|error| LauncherError::folder(&error))?;
        if let Err(error) = gdl_install::set_automatic_updates(
            &installation,
            &self.shared.running,
            automatic_updates,
        ) {
            let mut refusal = LauncherError::launch_settings(&error);
            // Only what the folder offers stays, as a folder's own problem keeps it.
            mode::keep_offered(&mut refusal.actions, view.can_play, view.installed_launcher);
            return Err(refusal);
        }
        self.shared.log.line(
            Level::Info,
            &format!(
                "Launch settings: automatic updates {} in {}",
                if automatic_updates { "on" } else { "off" },
                installation.root().display()
            ),
        );
        Ok(self
            .shared
            .folder_view(folder.as_path(), Purpose::Installation))
    }

    /// Remembers that an automatic run could not apply the release `version` to the installation
    /// at `folder`, a folder the program gave that this launcher may change, so that the runs after
    /// it play without trying that release again for a while. Only the per-user record changes:
    /// the folder's entry keeps its other fields, and a folder the record does not know yet is
    /// recorded as installed and used now, as the run is about to play it, which also keeps the
    /// record's bound from dropping it first. Any other folder is refused as not changeable.
    pub fn hold_automatic_update(
        &self,
        folder: &Path,
        version: &Version,
    ) -> Result<(), LauncherError> {
        let folder = checked(folder)?;
        self.check_given(folder.as_path())?;
        let view = self
            .shared
            .folder_view(folder.as_path(), Purpose::Installation);
        if !view.can_change {
            return Err(problem(SessionError::NotChangeable {
                path: folder.as_path().into(),
            }));
        }
        let installation =
            InstallFolder::at(folder.as_path()).map_err(|error| LauncherError::folder(&error))?;
        let root = checked(installation.root())?;
        let now = (self.shared.now)();
        let held = HeldUpdate::new(version, now);
        let (_, written) = self
            .shared
            .prefs
            .update(|prefs| {
                let known = prefs
                    .installations
                    .iter()
                    .position(|entry| remembers(entry, root.as_path()));
                match known {
                    Some(index) => prefs.installations[index].automatic_update_held = Some(held),
                    None => prefs.installations.push(KnownInstallation {
                        // A path the checks above accepted is Unicode, so this is its whole text.
                        path: root.as_path().display().to_string(),
                        state: KnownState::Installed,
                        last_used: Some(gdl_install::utc_text(now)),
                        automatic_update_held: Some(held),
                        other: Default::default(),
                    }),
                }
            })
            .map_err(|error| problem(SessionError::Prefs(error)))?;
        let held = format!(
            "Automatic update {version} held in {}",
            root.as_path().display()
        );
        match written {
            Written::Yes => self.shared.log.line(Level::Info, &held),
            Written::No => self.shared.log.line(
                Level::Warn,
                &format!("{held} for this run alone: the preferences are a later launcher's"),
            ),
        }
        Ok(())
    }

    /// The update an automatic run last could not apply to the installation at `folder`, as the
    /// per-user record holds it; `None` for a folder the record does not know.
    pub fn automatic_update_held(&self, folder: &Path) -> Option<HeldUpdate> {
        let folder = checked(folder).ok()?;
        let root = gdl_files::absolute_lexical(folder.as_path()).ok()?;
        self.shared
            .prefs
            .read()
            .installations
            .into_iter()
            .find(|entry| remembers(entry, &root))?
            .automatic_update_held
    }

    /// Records a native path supplied by the program, such as a dialog answer or a drop.
    pub fn given(&self, path: &Path) {
        if let Ok(path) = PathArg::from_path(path) {
            lock(&self.given).give(path.as_path());
        }
    }

    fn check_given(&self, path: &Path) -> Result<(), LauncherError> {
        lock(&self.given).check(path).map_err(problem)
    }

    /// Reads both expansions without taking the installation's lock or changing their files.
    pub fn expansions_status(&self, folder: &Path) -> Result<[ExpansionCard; 2], LauncherError> {
        let folder = checked(folder)?;
        let view = self
            .shared
            .folder_view(folder.as_path(), Purpose::Installation);
        let refused = if self.jobs.running().is_none() && view.mode != Mode::Recover {
            lock(&self.shared.recovered)
                .get(Path::new(&view.path))
                .cloned()
                .unwrap_or_default()
        } else {
            Vec::new()
        };
        Ok(Expansion::ALL.map(|expansion| {
            let mut card = self
                .shared
                .expansion_card(folder.as_path(), expansion, &view);
            if refused.contains(&expansion) {
                // A completed refusal stays visible, but cannot reopen recovery this session.
                card.actions
                    .retain(|action| *action != expansion_cards::CardAction::OpenTask);
            }
            card
        }))
    }

    /// Plans an add, repair or replacement from a dump; the job checks it again before writing.
    pub fn plan_expansion(
        &self,
        folder: &Path,
        expansion: ExpansionId,
        dump: &Path,
    ) -> Result<ExpansionPlanView, LauncherError> {
        let folder = checked(folder)?;
        let dump = checked(dump)?;
        self.check_given(folder.as_path())?;
        let expansion = expansion.into();
        let plan = expansions::plan(
            folder.as_path(),
            expansion,
            dump.as_path(),
            &self.shared.running,
            &Job {
                cancel: &Cancel::default(),
                progress: &NoProgress,
            },
        )
        .map_err(|error| LauncherError::expansion_plan(&error, expansion))?;
        let view = self
            .shared
            .folder_view(folder.as_path(), Purpose::Installation);
        let card = expansion_cards::card(folder.as_path(), &plan.status, &view);
        let id = lock(&self.plans).insert(StoredPlan::Expansion {
            folder: folder.as_path().into(),
            expansion,
            dump: dump.as_path().into(),
            change: plan.change,
        });
        Ok(ExpansionPlanView::from_plan(
            id.as_str().into(),
            &plan,
            card,
            crate::view::install::volume_shown(folder.as_path()),
            expansion_phases(expansion),
        ))
    }

    /// Plans a change of the tree or its receipt without accepting a library type from the page.
    pub fn plan_expansion_change(
        &self,
        folder: &Path,
        expansion: ExpansionId,
        request: ChangeRequestView,
    ) -> Result<ChangePlanView, LauncherError> {
        let folder = checked(folder)?;
        self.check_given(folder.as_path())?;
        let expansion = expansion.into();
        let request = request.into();
        let plan =
            expansions::plan_change(folder.as_path(), expansion, request, &self.shared.running)
                .map_err(|error| LauncherError::expansion_plan(&error, expansion))?;
        let view = self
            .shared
            .folder_view(folder.as_path(), Purpose::Installation);
        let card = expansion_cards::card(folder.as_path(), &plan.status, &view);
        let id = lock(&self.plans).insert(StoredPlan::ExpansionChange {
            folder: folder.as_path().into(),
            expansion,
            request,
        });
        Ok(ChangePlanView::from_plan(
            id.as_str().into(),
            &plan,
            card,
            expansion_change_phases(request),
        ))
    }

    /// Checks only the installation record and release feed; no disc or game is opened.
    pub fn update_check(&self, folder: Option<&Path>, force: bool) -> UpdateStatus {
        let mut status = self.shared.check_update(folder, force).0;
        // A local offer never overrides a folder refusal or the older-launcher rule.
        if (folder.is_none() || status.installed.is_some())
            && !matches!(status.offer, UpdateOffer::OlderLauncher { .. })
            && let Some((path, version)) = lock(&self.offered).as_ref()
        {
            status.offer = UpdateOffer::Offered {
                path: shown(path),
                version: version.to_string(),
            };
        }
        status
    }

    /// Returns bounded plain text from a release answer this launcher can validate.
    pub fn release_notes(&self, version: &str) -> Result<ReleaseNotes, LauncherError> {
        if let Some(notes) = self.cached_release_notes(version)? {
            return Ok(notes);
        }
        let status = self.update_check(None, false);
        self.cached_release_notes(version)?.ok_or_else(|| {
            status.error.unwrap_or_else(|| {
                problem(SessionError::NotesUnavailable {
                    version: version.into(),
                })
            })
        })
    }

    /// Reads matching validated notes without refreshing the feed or changing the kept answer.
    pub fn cached_release_notes(
        &self,
        version: &str,
    ) -> Result<Option<ReleaseNotes>, LauncherError> {
        let requested = Version::parse(version)
            .map_err(|_| {
                problem(SessionError::NotesUnavailable {
                    version: version.into(),
                })
            })?
            .to_string();
        let now = updating::seconds((self.shared.now)());
        let recent = lock(&self.shared.notes)
            .as_ref()
            .filter(|(checked, release)| {
                release.version.to_string() == requested
                    && *checked <= now.saturating_add(gdl_release::MAX_CLOCK_SKEW)
                    && now < checked.saturating_add(gdl_release::UPDATE_CHECK_LIFETIME)
            })
            .map(|(_, release)| release.clone());
        let release = recent.or_else(|| {
            let platform = self.shared.platform?;
            let check = lock(&self.shared.check);
            let check = check
                .as_ref()
                .filter(|check| updating::fresh(check, now, &self.shared.running, platform))?;
            updating::answer(check)
                .ok()
                .flatten()
                .filter(|release| release.version.to_string() == requested)
                .map(Box::new)
        });
        Ok(release.map(|release| {
            let notes = crate::release_notes::parse(release.notes.as_deref().unwrap_or_default());
            ReleaseNotes {
                version: release.version.to_string(),
                date: release.published,
                added: notes.added,
                fixed: notes.fixed,
            }
        }))
    }

    /// Remembers a forwarded Windows launcher only after checking its complete runtime.
    pub fn offer_launcher(&self, path: &Path) -> Option<OfferedLauncher> {
        #[cfg(windows)]
        {
            let text = path.as_os_str().to_string_lossy();
            if !text.contains(['/', '\\']) {
                return None;
            }
            let path = checked(path).ok()?;
            let mut source = offered_sections(path.as_path()).ok()?;
            let payload = source.runtime().ok()?;
            let version = payload.build_info().version();
            payload.for_launcher(&version.to_string()).ok()?;
            if version <= self.shared.running {
                return None;
            }
            let view = OfferedLauncher {
                path: shown(path.as_path()),
                version: version.to_string(),
            };
            let mut offered = lock(&self.offered);
            if offered.as_ref().is_some_and(|(known, found)| {
                known == path.as_path() && found.to_string() == version.to_string()
            }) {
                return None;
            }
            *offered = Some((path.as_path().into(), version));
            Some(view)
        }
        #[cfg(not(windows))]
        {
            let _ = path;
            None
        }
    }

    /// Holds the selected source, leaving the worker to judge the folder again under its lock.
    pub fn plan_update(
        &self,
        folder: &Path,
        from: UpdateFrom,
    ) -> Result<UpdatePlanView, LauncherError> {
        let folder = checked(folder)?;
        self.check_given(folder.as_path())?;
        let source = match from {
            UpdateFrom::Auto => {
                let (status, source) = self.shared.check_update(Some(folder.as_path()), false);
                source.ok_or_else(|| {
                    status.error.unwrap_or_else(|| match status.offer {
                        UpdateOffer::OlderLauncher { installed } => {
                            LauncherError::update_plan(&UpdateError::OlderLauncher {
                                running: self.shared.running.to_string().into(),
                                installed: installed.into(),
                            })
                        }
                        _ => problem(SessionError::NoUpdate),
                    })
                })?
            }
            UpdateFrom::Offered => {
                let (path, version) = lock(&self.offered)
                    .clone()
                    .ok_or_else(|| problem(SessionError::NotOffered))?;
                StoredSource::Offered { path, version }
            }
        };
        let phases = update_phases(matches!(source, StoredSource::Release(_)));
        let plan = match &source {
            StoredSource::Bundled => {
                let mut own = lock(&self.shared.own);
                gdl_install::plan_update(
                    folder.as_path(),
                    &self.shared.running,
                    PlanSource::Bundled(sections(&mut own)?),
                )
            }
            StoredSource::Offered { path, version } => {
                let mut sections = offered_sections(path)?;
                gdl_install::plan_update(
                    folder.as_path(),
                    &self.shared.running,
                    PlanSource::Offered {
                        sections: &mut sections,
                        version,
                    },
                )
            }
            StoredSource::Release(release) => gdl_install::plan_update(
                folder.as_path(),
                &self.shared.running,
                PlanSource::Release(release),
            ),
        }
        .map_err(|error| LauncherError::update_plan(&error))?;
        let offered = match &source {
            StoredSource::Offered { path, .. } => Some(path.as_path()),
            _ => None,
        };
        let mut view = UpdatePlanView::from_plan(String::new(), &plan, offered, phases.clone());
        self.given(&plan.root);
        view.plan_id = lock(&self.plans)
            .insert(StoredPlan::Update {
                folder: plan.root,
                source,
                phases,
            })
            .as_str()
            .into();
        Ok(view)
    }

    /// Checks the source and destination and keeps the actual library plan behind a one-use id. The
    /// disc's files are held to the session's GameCube fingerprints, by their names here and by
    /// their bytes as the install copies them.
    pub fn plan_install(
        &self,
        source: &Path,
        folder: &Path,
    ) -> Result<InstallPlanView, LauncherError> {
        let source = checked(source)?;
        let folder = checked(folder)?;
        self.check_given(folder.as_path())?;
        let mut image =
            GameCubeImage::open(source.as_path()).map_err(|error| LauncherError::media(&error))?;
        let mut own = lock(&self.shared.own);
        let sections = sections(&mut own)?;
        let plan = (self.shared.planner)(
            &mut image,
            sections,
            folder.as_path(),
            &self.shared.running.to_string(),
            &self.shared.disc_trust,
        )
        .map_err(|error| LauncherError::install_plan(&error))?;
        let view = InstallPlanView::from_plan(String::new(), &plan, install_phases());
        self.given(Path::new(&view.destination));
        let id = lock(&self.plans).insert(StoredPlan::Install {
            folder: plan.destination.clone(),
            plan: Box::new(plan),
            image,
        });
        Ok(InstallPlanView {
            plan_id: id.as_str().into(),
            ..view
        })
    }

    /// Plans only unfinished work or leftovers this session has not recovered yet.
    pub fn plan_recover(&self, folder: &Path) -> Result<RecoverPlanView, LauncherError> {
        let folder = checked(folder)?;
        self.check_given(folder.as_path())?;
        let view = self
            .shared
            .folder_view(folder.as_path(), Purpose::Installation);
        if view.mode != Mode::Recover {
            return Err(view.problem.unwrap_or_else(|| {
                problem(SessionError::NotRecoverable {
                    path: folder.as_path().into(),
                })
            }));
        }
        let id = lock(&self.plans).insert(StoredPlan::Recover {
            folder: PathBuf::from(&view.path),
        });
        self.given(Path::new(&view.path));
        Ok(RecoverPlanView {
            plan_id: id.as_str().into(),
            folder: view.path,
            journals: view.inspection.journals,
            phases: recovery_phases(),
        })
    }

    /// A busy slot does not consume the plan. All starts serialize the take and reservation.
    pub fn start(&self, plan: &str, sink: Arc<dyn JobSink>) -> Result<JobId, LauncherError> {
        let mut plans = lock(&self.plans);
        if self.jobs.running().is_some() {
            return Err(problem(SessionError::JobRunning));
        }
        let plan = plans.take(plan).map_err(problem)?;
        // Work that might give up a fresh installation cannot leave its own log there.
        self.shared.log.per_user();
        let shared = self.shared.clone();
        let (kind, phases, progress) = match &plan {
            StoredPlan::Install { .. } => (JobKind::Install, install_phases(), ProgressScope::Job),
            StoredPlan::Recover { .. } => {
                (JobKind::Recover, recovery_phases(), ProgressScope::Phase)
            }
            StoredPlan::Update { phases, .. } => {
                (JobKind::Update, phases.clone(), ProgressScope::Phase)
            }
            StoredPlan::Expansion { expansion, .. } => (
                JobKind::ExpansionInstall,
                expansion_phases(*expansion),
                ProgressScope::Phase,
            ),
            StoredPlan::ExpansionChange { request, .. } => (
                expansion_change_kind(*request),
                expansion_change_phases(*request),
                ProgressScope::Phase,
            ),
        };
        self.jobs
            .start(
                JobStart {
                    kind,
                    phases,
                    progress,
                    work: Box::new(move |job| shared.run(plan, job)),
                },
                sink,
                self.shared.log.clone(),
            )
            .map_err(problem)
    }

    /// Starts Play with the environment captured before the window opened.
    pub fn game_launch(
        &self,
        folder: &Path,
        watcher: Arc<dyn GameWatcher>,
    ) -> Result<GameState, LauncherError> {
        let folder = checked(folder)?;
        self.check_given(folder.as_path())?;
        // Use the same gate as job starts so a worker cannot reserve its slot during Play.
        let _plans = lock(&self.plans);
        if self.jobs.running().is_some() {
            return Err(problem(SessionError::JobRunning));
        }
        let mut game = lock(&self.game);
        let current = game.status();
        if current.state == "running" {
            return Ok(current);
        }
        let folder =
            InstallFolder::at(folder.as_path()).map_err(|error| LauncherError::folder(&error))?;
        // A newer receipt may have made the former log's installation read-only since open.
        self.shared.log.per_user();
        let shared = self.shared.clone();
        let used = folder.root().to_path_buf();
        game.launch(
            folder.root(),
            || self.launch_captured(&folder),
            self.shared.log.clone(),
            move |state| {
                if let Err(error) = PrefsRecord::new(&shared.prefs, &shared.now).installed(&used) {
                    shared
                        .log
                        .line(Level::Warn, &format!("Recording game use: {error}"));
                }
                watcher.ended(state);
            },
        )
        .map_err(|error| LauncherError::launch(&error))
    }

    /// The state of the last game this session started, including its final result.
    pub fn game_status(&self) -> GameState {
        lock(&self.game).status()
    }

    /// Only the log this session captured for this folder can be offered to the file manager.
    pub fn game_log(&self, folder: &Path) -> Result<PathBuf, LauncherError> {
        let folder = checked(folder)?;
        let missing = || {
            problem(SessionError::NoGameLog {
                folder: folder.as_path().into(),
            })
        };
        let installed = InstallFolder::at(folder.as_path()).map_err(|_| missing())?;
        lock(&self.game)
            .log_for(installed.root())
            .ok_or_else(missing)
    }

    /// Asks only this session's current worker to stop at a permitted phase or hold.
    pub fn cancel(&self, job: &str) -> Result<bool, LauncherError> {
        self.jobs.cancel(job).map_err(problem)
    }
    /// Asks only this session's current worker to stop at its first permitted phase or hold,
    /// keeping the request until the work reaches one.
    pub fn cancel_when_permitted(&self, job: &str) -> Result<(), LauncherError> {
        self.jobs.cancel_when_permitted(job).map_err(problem)
    }
    /// Replays and then streams a worker's events to a reloaded page.
    pub fn attach(&self, job: &str, sink: Arc<dyn JobSink>) -> Result<bool, LauncherError> {
        self.jobs.attach(job, sink).map_err(problem)
    }
    /// Waits a bounded time for work and its final event delivery to finish.
    pub fn wait_idle(&self, limit: Duration) -> bool {
        self.jobs.wait_idle(limit)
    }
    /// The shared diagnostic log, which holds no file open between lines.
    pub fn log(&self) -> &Arc<LauncherLog> {
        &self.shared.log
    }
}

impl Shared {
    fn check_update(
        &self,
        folder: Option<&Path>,
        force: bool,
    ) -> (UpdateStatus, Option<StoredSource>) {
        self.check_update_with(folder, force, |floor, platform| {
            Feed::new(self.feed.clone()).newest(floor, platform, &Cancel::default())
        })
    }

    fn check_update_with(
        &self,
        folder: Option<&Path>,
        force: bool,
        newest: impl FnOnce(&Version, Platform) -> Result<Option<gdl_release::Release>, ReleaseError>,
    ) -> (UpdateStatus, Option<StoredSource>) {
        let mut status = UpdateStatus {
            folder: folder.map(shown),
            installed: None,
            running: self.running.to_string(),
            offer: UpdateOffer::None,
            checked_at: None,
            kept: false,
            rate_limited_until: None,
            error: None,
        };
        let installed = match folder {
            Some(folder) => match checked(folder).and_then(|folder| {
                status.folder = Some(shown(folder.as_path()));
                gdl_install::installed_release(folder.as_path(), &self.running)
                    .map_err(|error| LauncherError::update_plan(&error))
            }) {
                Ok(installed) => {
                    status.installed = Some(installed.to_string());
                    installed
                }
                Err(error) => {
                    status.error = Some(error);
                    return (status, None);
                }
            },
            None => self.running.clone(),
        };
        if self.running < installed {
            status.offer = UpdateOffer::OlderLauncher {
                installed: installed.to_string(),
            };
            return (status, None);
        }
        let Some(platform) = self.platform else {
            status.error = Some(problem(SessionError::NoRuntime));
            return (status, None);
        };
        let own = lock(&self.own)
            .as_mut()
            .ok()
            .and_then(Option::as_mut)
            .and_then(|sections| sections.runtime().ok())
            .filter(|payload| payload.for_launcher(&self.running.to_string()).is_ok())
            .map(|payload| payload.build_info().version());
        // Serializing checks also prevents two page requests spending the same hourly budget.
        let mut cache = lock(&self.check);
        let now = updating::seconds((self.now)());
        let kept = !force
            && cache.as_ref().is_some_and(|check| {
                updating::fresh(check, now, &self.running, platform)
                    && !(own.is_none()
                        && installed < self.running
                        && matches!(check.answer, Answer::UpToDate))
            });
        let answer = if kept {
            updating::answer(cache.as_ref().expect("fresh check"))
        } else {
            // An unsectioned launcher may download its own release to update an older game.
            // With a valid bundled runtime, only a release above it can change the choice.
            let floor = if own.is_some() {
                &self.running
            } else {
                &installed
            };
            let answer = newest(floor, platform).map_err(|error| match error {
                ReleaseError::RateLimited { reset_at } => ReleaseError::RateLimited {
                    reset_at: Some(
                        reset_at.unwrap_or_else(|| now.saturating_add(SECONDARY_LIMIT_WAIT)),
                    ),
                },
                error => error,
            });
            let saved = match &answer {
                Ok(Some(release)) if release.version > self.running => Some(Answer::Available {
                    release: Box::new(release.clone()),
                }),
                // The shared cache accepts releases above the running launcher only. Keep that
                // origin/version guard; a downloadable older runtime must be checked again.
                Ok(Some(_)) => None,
                Ok(None) => Some(Answer::UpToDate),
                Err(ReleaseError::RateLimited {
                    reset_at: Some(until),
                }) => Some(Answer::RateLimited { until: *until }),
                Err(_) => None,
            };
            *cache = saved.map(|answer| UpdateCheck::new(now, &self.running, platform, answer));
            let value = cache
                .as_ref()
                .map(|check| serde_json::to_value(check).expect("update check is JSON"));
            if let Err(error) = self.prefs.update(|prefs| prefs.update_check = value) {
                self.log
                    .line(Level::Warn, &problem(SessionError::Prefs(error)).detail);
            }
            answer
        };
        // Keep only validated feed answers here; persisted answers first pass the cache's
        // origin and size checks. A page can then read the selected release without a new scan.
        *lock(&self.notes) = answer
            .as_ref()
            .ok()
            .and_then(|release| release.clone())
            .map(|release| {
                (
                    cache.as_ref().map_or(now, |check| check.checked_at),
                    Box::new(release),
                )
            });
        status.kept = kept;
        status.checked_at = Some(updating::time_text(
            cache.as_ref().map_or(now, |check| check.checked_at),
        ));
        if let Err(error) = &answer {
            if let ReleaseError::RateLimited {
                reset_at: Some(until),
            } = error
            {
                status.rate_limited_until = Some(updating::time_text(*until));
            }
            status.error = Some(LauncherError::release(error));
        }
        let choice =
            updating::choose_source(&self.running, own.as_ref(), &installed, Some(|| answer));
        let source = match choice {
            Ok(SourceChoice::Bundled { version }) => {
                status.offer = UpdateOffer::Bundled {
                    version: version.to_string(),
                };
                Some(StoredSource::Bundled)
            }
            Ok(SourceChoice::Release(release)) => {
                status.offer = UpdateOffer::Release {
                    version: release.version.to_string(),
                    tag: release.tag.clone(),
                    download_bytes: release.launcher.size,
                    date: release.published.clone(),
                };
                Some(StoredSource::Release(release))
            }
            Ok(SourceChoice::OlderLauncher { installed }) => {
                status.offer = UpdateOffer::OlderLauncher {
                    installed: installed.to_string(),
                };
                None
            }
            Ok(SourceChoice::UpToDate { .. }) | Err(_) => None,
        };
        (status, source)
    }

    fn folder_view(&self, path: &Path, purpose: Purpose) -> FolderView {
        let inspection = InstallFolder::inspect(path, &self.running);
        let folder = InstallFolder::at(path).ok();
        let installed = folder
            .as_ref()
            .map(|folder| folder.installed(&self.running));
        let game_present = matches!(installed, Some(Ok(_)));
        let launch_settings = match (&folder, &installed) {
            (Some(folder), Some(Ok(game))) => {
                Some(self.launch_settings(folder, game.build_info.platform))
            }
            _ => None,
        };
        let launcher_copy = self.platform.is_some_and(|platform| {
            regular(&path.join(gdl_install::installed_launcher_name(platform)))
        });
        let recovered = lock(&self.recovered)
            .get(Path::new(&inspection.path))
            .cloned();
        let facts = FolderFacts {
            known: self
                .prefs
                .read()
                .installations
                .iter()
                .find(|entry| remembers(entry, Path::new(&inspection.path)))
                .map(|entry| entry.state),
            game_present,
            launcher_copy,
            folders: game_present.then(|| FoldersView {
                game: shown(path),
                saves: gdl_install::save_folder(path).ok().as_deref().map(shown),
                settings: shown(&path.join(gdl_install::CONFIG_FOLDER)),
            }),
            recovered: recovered.is_some(),
            refused_expansions: recovered.unwrap_or_default(),
            expansion_cleanup_pending: [Expansion::N64, Expansion::Dreamcast].into_iter().any(
                |expansion| {
                    gdl_install::expansions::status(path, expansion, &self.running).cleanup_pending
                },
            ),
            receipt_error: installed.and_then(Result::err),
            launch_settings,
            ..FolderFacts::default()
        };
        let view = mode::folder_view(&inspection, &facts, purpose);
        // Inspection may discover that a formerly playable folder can no longer be changed.
        if !matches!(view.mode, Mode::Launch | Mode::Update | Mode::OlderLauncher) {
            self.log.leave_beside(Path::new(&view.path));
        }
        self.log.line(
            Level::Info,
            &format!("Folder inspection: {inspection:?}; mode: {:?}", view.mode),
        );
        view
    }

    /// What the launch settings of an installation for `platform` say, read without its lock:
    /// automatic updates are on only where the game, reading them, hands its plain starts to the
    /// launcher. A file that cannot be read is logged and reads as off, as the game reads it; it
    /// stays changeable, so that a change reports why the file was refused.
    fn launch_settings(&self, folder: &InstallFolder, platform: Platform) -> LaunchSettingsFacts {
        match gdl_install::read_launch_settings(folder) {
            Ok(Some(settings)) => LaunchSettingsFacts {
                automatic_updates: settings.hands_off_to(platform),
                writable: settings.access(&self.running) == Access::Writable,
            },
            Ok(None) => LaunchSettingsFacts {
                automatic_updates: false,
                writable: true,
            },
            Err(error) => {
                self.log
                    .line(Level::Warn, &format!("Reading launch settings: {error}"));
                LaunchSettingsFacts {
                    automatic_updates: false,
                    writable: true,
                }
            }
        }
    }

    fn move_log(&self, view: &FolderView) {
        if matches!(view.mode, Mode::Launch | Mode::Update | Mode::OlderLauncher) {
            self.log.move_beside(Path::new(&view.path));
        } else {
            self.log.per_user();
        }
    }

    /// Only a completed recovery can establish which expansion jobs it tried and refused.
    fn record_recovery(&self, folder: &Path, recovered: &Recovered) {
        let refused = Expansion::ALL
            .into_iter()
            .filter(|&expansion| {
                matches!(recovered.of(expansion), ExpansionRecovery::Refused { .. })
            })
            .collect();
        lock(&self.recovered).insert(folder.into(), refused);
    }

    fn expansion_card(
        &self,
        root: &Path,
        expansion: Expansion,
        view: &FolderView,
    ) -> ExpansionCard {
        expansion_cards::card(
            root,
            &expansions::status(root, expansion, &self.running),
            view,
        )
    }

    fn finish_expansion(
        &self,
        root: &Path,
        expansion: Expansion,
        result: Result<ExpansionOutcome, ExpansionFailure>,
    ) -> JobEnd {
        let view = self.folder_view(root, Purpose::Installation);
        let result = match result {
            Ok(result) => result,
            Err(failure) => {
                let changes = failure.changes.into();
                let mut end = if matches!(failure.error, expansions::ExpansionError::Cancelled) {
                    cancelled(changes)
                } else {
                    failed(LauncherError::expansion(&failure, expansion), changes)
                };
                // A refused discard may already have recorded the kept tree's check.
                end.result =
                    failure
                        .checked
                        .as_deref()
                        .map(|checked| JobResult::ExpansionChecked {
                            expansion: expansion.into(),
                            checked: checked.into(),
                            card: Box::new(self.expansion_card(root, expansion, &view)),
                            notices: checked.notices.iter().map(Into::into).collect(),
                        });
                return end;
            }
        };
        let card = Box::new(match &result {
            // The switch reports the judgment made while it still held the installation.
            ExpansionOutcome::Switched(switched) => {
                expansion_cards::card(root, &switched.status, &view)
            }
            _ => self.expansion_card(root, expansion, &view),
        });
        let expansion = expansion.into();
        let (result, changed) = match result {
            ExpansionOutcome::Installed(installed) => (
                JobResult::ExpansionInstalled {
                    expansion,
                    change: installed.change.as_str(),
                    tree: installed.tree.into(),
                    card,
                    notices: installed.notices.iter().map(Into::into).collect(),
                },
                true,
            ),
            ExpansionOutcome::Removed(removed) => {
                let changed = !removed.retired.is_empty()
                    || removed
                        .checked
                        .as_ref()
                        .is_some_and(|checked| checked.receipt.is_some());
                let notices = removed
                    .checked
                    .iter()
                    .flat_map(|checked| &checked.notices)
                    .chain(&removed.notices)
                    .map(Into::into)
                    .collect();
                (
                    JobResult::ExpansionRemoved {
                        expansion,
                        retired: removed.retired,
                        kept: removed.kept,
                        checked: removed.checked.as_ref().map(Into::into),
                        card,
                        notices,
                    },
                    changed,
                )
            }
            ExpansionOutcome::Switched(switched) => (
                JobResult::ExpansionSwitched {
                    expansion,
                    tree: switched.tree.into(),
                    renamed: switched.renamed,
                    card,
                    notices: switched.notices.iter().map(Into::into).collect(),
                },
                switched.renamed,
            ),
            ExpansionOutcome::Checked(checked) => {
                let changed = checked.receipt.is_some();
                (
                    JobResult::ExpansionChecked {
                        expansion,
                        checked: (&checked).into(),
                        card,
                        notices: checked.notices.iter().map(Into::into).collect(),
                    },
                    changed,
                )
            }
            ExpansionOutcome::Recorded { recorded, changed } => (
                JobResult::ExpansionRecorded {
                    expansion,
                    card,
                    notices: recorded.notices.iter().map(Into::into).collect(),
                },
                changed,
            ),
        };
        if let Err(error) = PrefsRecord::new(&self.prefs, &self.now).installed(root) {
            self.log.line(
                Level::Warn,
                &format!("Recording expansion installation: {error}"),
            );
        }
        self.move_log(&view);
        succeeded(
            result,
            if changed {
                ChangesView::Committed
            } else {
                ChangesView::None
            },
        )
    }

    fn run(&self, plan: StoredPlan, job: &Job<'_>) -> JobEnd {
        let mut record = PrefsRecord::new(&self.prefs, &self.now);
        match plan {
            StoredPlan::Expansion {
                folder,
                expansion,
                dump,
                change,
            } => {
                let result = match change {
                    PlannedChange::Add => {
                        expansions::install(&folder, expansion, &dump, &self.running, job)
                    }
                    PlannedChange::Repair | PlannedChange::Replace => {
                        expansions::repair(&folder, expansion, &dump, &self.running, job)
                    }
                };
                self.finish_expansion(&folder, expansion, result.map(ExpansionOutcome::Installed))
            }
            StoredPlan::ExpansionChange {
                folder,
                expansion,
                request,
            } => {
                let result = match request {
                    ChangeRequest::Remove => {
                        expansions::remove(&folder, expansion, &self.running, job)
                            .map(ExpansionOutcome::Removed)
                    }
                    ChangeRequest::Keep(tree) => {
                        expansions::keep(&folder, expansion, tree, &self.running, job)
                            .map(ExpansionOutcome::Removed)
                    }
                    ChangeRequest::Enable(enabled) => {
                        expansions::set_enabled(&folder, expansion, enabled, &self.running, job)
                            .map(ExpansionOutcome::Switched)
                    }
                    ChangeRequest::Check(tree) => {
                        expansions::check(&folder, expansion, tree, &self.running, job)
                            .map(ExpansionOutcome::Checked)
                    }
                    ChangeRequest::Forget => {
                        let progress = ForgetProgress {
                            inner: job.progress,
                            wrote: AtomicBool::new(false),
                        };
                        let observed = Job {
                            cancel: job.cancel,
                            progress: &progress,
                        };
                        expansions::forget_dump(&folder, expansion, &self.running, &observed).map(
                            |recorded| ExpansionOutcome::Recorded {
                                recorded,
                                changed: progress.wrote.load(Ordering::Acquire),
                            },
                        )
                    }
                    ChangeRequest::Adopt => {
                        expansions::adopt(&folder, expansion, &self.running, job).map(|recorded| {
                            ExpansionOutcome::Recorded {
                                recorded,
                                changed: true,
                            }
                        })
                    }
                };
                self.finish_expansion(&folder, expansion, result)
            }
            StoredPlan::Install {
                folder,
                plan,
                mut image,
            } => {
                let mut own = lock(&self.own);
                let sections = match sections(&mut own) {
                    Ok(sections) => sections,
                    Err(error) => return failed(error, ChangesView::None),
                };
                match (self.installer)(&plan, &mut image, sections, &mut record, job) {
                    Ok(installed) => {
                        // The install records publication itself, including a refused record as a notice.
                        let view = self.folder_view(&folder, Purpose::Installation);
                        self.move_log(&view);
                        succeeded(
                            JobResult::Installed {
                                folder: shown(&folder),
                                version: installed.receipt.version,
                                notices: installed.notices.iter().map(Into::into).collect(),
                            },
                            ChangesView::Committed,
                        )
                    }
                    Err(failure) => {
                        let changes = failure.changes.into();
                        if matches!(failure.error, InstallError::Cancelled) {
                            cancelled(changes)
                        } else {
                            failed(LauncherError::install(&failure), changes)
                        }
                    }
                }
            }
            StoredPlan::Recover { folder } => {
                let was_installed_copy = match handing_over::was_installed_copy(
                    &lock(&self.own),
                    &folder,
                    self.platform,
                    |path, source| RecoverError::Io { path, source },
                ) {
                    Ok(was) => was,
                    Err(error) => {
                        lock(&self.recovered).insert(folder, Vec::new());
                        return failed(LauncherError::recover(&error), ChangesView::Kept);
                    }
                };
                let result = gdl_install::recover(&folder, &self.running, &mut record, job);
                match result {
                    Ok(recovered) => {
                        self.record_recovery(&folder, &recovered);
                        let view = self.folder_view(&folder, Purpose::Installation);
                        if view.can_play
                            && let Err(error) = record.installed(&folder)
                        {
                            self.log.line(
                                Level::Warn,
                                &format!("Recording recovered installation: {error}"),
                            );
                        }
                        self.move_log(&view);
                        let changes = recovery_changes(&recovered);
                        let hand_over = handing_over::hands_over(was_installed_copy, &recovered);
                        succeeded(
                            JobResult::Recovered {
                                folder: shown(&folder),
                                recovered: Box::new(RecoveredView::from(&recovered)),
                                hand_over,
                            },
                            changes,
                        )
                    }
                    // A cancelled lock wait must retry even if only committed cleanup remains.
                    Err(RecoverError::Cancelled) => cancelled(ChangesView::Kept),
                    Err(error) => {
                        lock(&self.recovered).insert(folder, Vec::new());
                        failed(LauncherError::recover(&error), ChangesView::Kept)
                    }
                }
            }
            StoredPlan::Update { folder, source, .. } => {
                let was = match handing_over::was_installed_copy(
                    &lock(&self.own),
                    &folder,
                    self.platform,
                    |path, source| UpdateError::Io { path, source },
                ) {
                    Ok(was) => was,
                    Err(error) => {
                        return failed(LauncherError::update_plan(&error), ChangesView::None);
                    }
                };
                let result = match source {
                    StoredSource::Bundled => {
                        let mut own = lock(&self.own);
                        let sections = match sections(&mut own) {
                            Ok(sections) => sections,
                            Err(error) => return failed(error, ChangesView::None),
                        };
                        (self.updater)(
                            UpdateRequest {
                                root: &folder,
                                running: &self.running,
                                source: UpdateSource::Bundled(sections),
                            },
                            job,
                        )
                    }
                    StoredSource::Offered { path, version } => {
                        let mut sections = match offered_sections(&path) {
                            Ok(sections) => sections,
                            Err(error) => return failed(error, ChangesView::None),
                        };
                        (self.updater)(
                            UpdateRequest {
                                root: &folder,
                                running: &self.running,
                                source: UpdateSource::Offered {
                                    sections: &mut sections,
                                    version: &version,
                                },
                            },
                            job,
                        )
                    }
                    StoredSource::Release(release) => {
                        let feed = Feed::new(self.feed.clone());
                        (self.updater)(
                            UpdateRequest {
                                root: &folder,
                                running: &self.running,
                                source: UpdateSource::Release {
                                    files: &feed,
                                    release: &release,
                                },
                            },
                            job,
                        )
                    }
                };
                match result {
                    Ok(outcome) => {
                        let recovered = match &outcome {
                            UpdateOutcome::Updated(updated) => &updated.recovered,
                            UpdateOutcome::AlreadyCurrent { recovered, .. } => recovered,
                        };
                        self.record_recovery(&folder, recovered);
                        let view = self.folder_view(&folder, Purpose::Installation);
                        if let Err(error) = record.installed(&folder) {
                            self.log.line(
                                Level::Warn,
                                &format!("Recording updated installation: {error}"),
                            );
                        }
                        self.move_log(&view);
                        match outcome {
                            UpdateOutcome::Updated(updated) => succeeded(
                                JobResult::Updated {
                                    folder: shown(&folder),
                                    from: updated.from.to_string(),
                                    to: updated.to.to_string(),
                                    changes: (&updated.changes).into(),
                                    retired: (&updated.retired).into(),
                                    probed: matches!(updated.probed, Probed::Staged),
                                    recovered: Box::new((&updated.recovered).into()),
                                    notices: updated.notices.iter().map(Into::into).collect(),
                                    hand_over: gdl_install::hand_over_needed(
                                        was,
                                        &self.running,
                                        &updated.to,
                                    ),
                                },
                                ChangesView::Committed,
                            ),
                            UpdateOutcome::AlreadyCurrent { version, recovered } => {
                                let changes = recovery_changes(&recovered);
                                let hand_over = handing_over::hands_over(was, &recovered);
                                succeeded(
                                    JobResult::AlreadyCurrent {
                                        folder: shown(&folder),
                                        version: version.to_string(),
                                        recovered: Box::new((&recovered).into()),
                                        hand_over,
                                    },
                                    changes,
                                )
                            }
                        }
                    }
                    Err(failure) => {
                        let mut changes = failure.changes.into();
                        let result = failure.recovered.as_deref().map(|recovered| {
                            self.record_recovery(&folder, recovered);
                            if changes != ChangesView::Kept
                                && recovery_changes(recovered) == ChangesView::Committed
                            {
                                changes = ChangesView::Committed;
                            }
                            JobResult::Recovered {
                                folder: shown(&folder),
                                recovered: Box::new(recovered.into()),
                                hand_over: failure.changes != gdl_install::Changes::Kept
                                    && handing_over::hands_over(was, recovered),
                            }
                        });
                        let mut end = if matches!(failure.error, UpdateError::Cancelled) {
                            cancelled(changes)
                        } else {
                            let mut error = LauncherError::update(&failure);
                            error.changes = Some(changes);
                            failed(error, changes)
                        };
                        end.result = result;
                        end
                    }
                }
            }
        }
    }
}

enum ExpansionOutcome {
    Installed(expansions::ExpansionInstalled),
    Removed(expansions::ExpansionRemoved),
    Switched(expansions::ExpansionSwitched),
    Checked(expansions::ExpansionChecked),
    Recorded {
        recorded: expansions::ExpansionRecorded,
        changed: bool,
    },
}

struct ForgetProgress<'a> {
    inner: &'a dyn Progress,
    wrote: AtomicBool,
}
impl Progress for ForgetProgress<'_> {
    fn phase(&self, phase: PhaseId) {
        // A no-op returns before this phase; the saved plan can be stale by worker time.
        if phase == expansions::FORGET {
            self.wrote.store(true, Ordering::Release);
        }
        self.inner.phase(phase);
    }
    fn advance(&self, done: u64, total: u64, item: Option<&RelPath>) {
        self.inner.advance(done, total, item);
    }
    fn hold(&self, hold: Hold) {
        self.inner.hold(hold);
    }
    fn resumed(&self) {
        self.inner.resumed();
    }
}

fn checked(path: &Path) -> Result<PathArg, LauncherError> {
    PathArg::from_path(path).map_err(problem)
}
/// Whether a remembered installation is the folder at `root`, an absolute path without `.` or
/// `..` parts, however the entry spelt it.
fn remembers(entry: &KnownInstallation, root: &Path) -> bool {
    PathArg::from_path(Path::new(&entry.path)).is_ok()
        && gdl_files::absolute_lexical(Path::new(&entry.path)).is_ok_and(|known| known == root)
}
fn problem(error: SessionError) -> LauncherError {
    LauncherError::session(&error)
}
fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(|poison| poison.into_inner())
}
fn sections(own: &mut OwnFile) -> Result<&mut Sections<File>, LauncherError> {
    match own {
        Ok(Some(sections)) => Ok(sections),
        Ok(None) => Err(problem(SessionError::NoRuntime)),
        Err(error) => Err(LauncherError::sections(error)),
    }
}
fn regular(path: &Path) -> bool {
    no_links(path).is_ok()
        && path
            .symlink_metadata()
            .is_ok_and(|metadata| metadata.is_file() && !metadata.is_symlink())
}
fn offered_sections(path: &Path) -> Result<Sections<File>, LauncherError> {
    let refused = || problem(SessionError::NotOffered);
    if !regular(path) {
        return Err(refused());
    }
    let file = crate::platform::open_log(path, false, false).map_err(|_| refused())?;
    no_links(path).map_err(|_| refused())?;
    Sections::of_file(file).map_err(|error| LauncherError::sections(&error))
}
fn failed(error: LauncherError, changes: ChangesView) -> JobEnd {
    JobEnd {
        outcome: Outcome::Failed,
        changes,
        result: None,
        error: Some(error),
    }
}
fn cancelled(changes: ChangesView) -> JobEnd {
    JobEnd {
        outcome: Outcome::Cancelled,
        changes,
        result: None,
        error: None,
    }
}
fn succeeded(result: JobResult, changes: ChangesView) -> JobEnd {
    JobEnd {
        outcome: Outcome::Succeeded,
        changes,
        result: Some(result),
        error: None,
    }
}
fn recovery_changes(recovered: &Recovered) -> ChangesView {
    // A cleanup or a refused change can have moved or deleted files before it stopped. Only
    // an unreadable journal is refused before its part runs, so it can prove no work was done.
    let expansion_unchanged = |part: &ExpansionRecovery| {
        matches!(
            part,
            ExpansionRecovery::Nothing
                | ExpansionRecovery::Refused {
                    refusal: gdl_install::expansions::ExpansionRefusal::JournalUnreadable,
                    ..
                }
        )
    };
    if matches!(recovered.install, RecoveryOutcome::Nothing)
        && matches!(recovered.update, UpdateRecovery::Nothing)
        && expansion_unchanged(&recovered.n64)
        && expansion_unchanged(&recovered.dreamcast)
        && recovered.swept.is_empty()
        && recovered.left.is_empty()
    {
        ChangesView::None
    } else {
        ChangesView::Committed
    }
}

/// Public startup data; preference extension fields and installation receipts stay private.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct SessionView {
    pub launcher: LauncherView,
    pub prefs: PrefsView,
    pub installations: Vec<KnownInstallationView>,
    pub start: FolderView,
    pub started_by: StartedBy,
    pub hint: &'static str,
    pub after_update: Option<AfterUpdateView>,
    pub paths: Vec<String>,
    pub expansions_shown: bool,
    pub game: GameState,
    pub job: Option<JobView>,
    pub offered: Option<OfferedLauncher>,
}

/// The launcher build and web engine reported by the program that owns this session.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct LauncherView {
    pub version: String,
    pub commit: Option<&'static str>,
    pub platform: Option<&'static str>,
    pub web_engine: Option<String>,
    pub features: &'static [&'static str],
    /// Whether an installation this launcher makes can keep itself up to date.
    pub automatic_updates: bool,
}
/// The settings this run applies, and whether they can be kept for another start.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct PrefsView {
    pub writable: bool,
    pub read_only: bool,
    pub text_size: f64,
    pub text_sizes: Vec<f64>,
    pub show_expansions: bool,
}
/// A remembered installation without the preferences file's unknown extension fields.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct KnownInstallationView {
    pub path: String,
    pub state: KnownState,
    pub last_used: Option<String>,
}
/// The identity of a launcher file offered to this session, absent until one is accepted.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct OfferedLauncher {
    pub path: String,
    pub version: String,
}

/// The previous launcher's outcome, without process handles or its internal timing state.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct AfterUpdateView {
    pub previous: &'static str,
    pub lingering: Option<&'static str>,
    pub waited_ms: Option<u64>,
    pub sweep: Option<SweepView>,
}
/// Retired launcher copies counted for the startup message.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct SweepView {
    pub retired_removed: usize,
    pub retired_kept: usize,
    pub lock_busy: bool,
}
impl From<&AfterUpdate> for AfterUpdateView {
    fn from(result: &AfterUpdate) -> Self {
        use gdl_install::{Linger, Previous};
        let (previous, lingering, waited_ms) = match &result.previous {
            Previous::Gone => ("gone", None, None),
            Previous::Newer => ("newer", None, None),
            Previous::Exited { waited } => (
                "exited",
                None,
                Some(u64::try_from(waited.as_millis()).unwrap_or(u64::MAX)),
            ),
            Previous::Ended => ("ended", None, None),
            Previous::Unknown => ("unknown", None, None),
            Previous::Lingering(why) => (
                "lingering",
                Some(match why {
                    Linger::NotALauncher => "notALauncher",
                    Linger::NoRight => "noRight",
                }),
                None,
            ),
        };
        Self {
            previous,
            lingering,
            waited_ms,
            sweep: result.swept.as_ref().map(|sweep| SweepView {
                retired_removed: sweep.removed.len(),
                retired_kept: sweep.kept.len(),
                lock_busy: sweep.lock_busy,
            }),
        }
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use std::fs;
    use std::sync::Condvar;
    use std::time::{Instant, UNIX_EPOCH};

    use gdl_fixtures::{
        FixtureParts, GAMECUBE_FIXTURE_FINGERPRINTS, InstallFixture, RuntimeFiles, append_sections,
        link_folder, pretty_json, snapshot, synthetic_iso, tiny_elf, tiny_pe,
    };
    use gdl_install::{
        DestinationReport, DiscSummary, FolderState, INSTALL_JOURNAL, InstallPhase, JOURNAL_DIR,
        JOURNAL_SCHEMA, MIN_LAUNCHER, Previous, RECEIPT_FILE, RUNTIME_SECTION, RetiredSweep,
        RuntimeSummary, STATE_DIR, UPDATE_JOURNAL,
    };
    use gdl_release::ProxySettings;
    use serde_json::{Value, json};

    use crate::job::JobEvent;
    use crate::prefs::{MAX_KNOWN_INSTALLATIONS, PREFS_FILE};
    use crate::view::recovery::{ExpansionRecoveryView, InstallRecoveryView, UpdateRecoveryView};

    use super::*;

    const VERSION: &str = "1.0.0-beta";
    const INSTALL_STAGE: &str = "install-AbC123xy";
    const UPDATE_STAGE: &str = "stage-AbC123xy";
    const WAIT: Duration = Duration::from_secs(10);

    fn now() -> SystemTime {
        UNIX_EPOCH + Duration::from_secs(1_700_000_000)
    }

    fn platform() -> Platform {
        Platform::of_this_build().expect("the launcher checks run on supported platforms")
    }

    fn runtime(version: &str) -> RuntimeFiles {
        RuntimeFiles::standard(platform().as_str(), version)
    }

    /// The target the update check asks the feed's first page of releases at.
    #[cfg(feature = "test-hooks")]
    fn releases_page() -> String {
        format!(
            "/repos/{}/releases?per_page=100&page=1",
            gdl_release::REPOSITORY
        )
    }

    /// Constructing a feed never reads it; no operation in these tests checks for updates.
    fn env(root: &Path) -> SessionEnv {
        SessionEnv {
            running: Version::parse(VERSION).unwrap(),
            commit: Some("test-commit"),
            features: &[],
            platform: Some(platform()),
            web_engine: None,
            web_engine_defaults: Vec::new(),
            own: Ok(None),
            own_path: None,
            home: root.join("home"),
            config_dir: root.join("config"),
            local_data_dir: root.join("local"),
            environment: Vec::new(),
            feed: FeedConfig::github(VERSION, ProxySettings::none()),
            now,
            disc_trust: DiscTrust::parse(GAMECUBE_FIXTURE_FINGERPRINTS).unwrap(),
        }
    }

    fn session(root: &Path, folder: &Path) -> Session {
        Session::new(
            env(root),
            &WindowArgs {
                directory: Some(folder.into()),
                ..WindowArgs::default()
            },
            StartHint::None,
        )
    }

    fn installed(root: &Path) -> InstallFixture {
        InstallFixture::write(root, runtime(VERSION)).unwrap()
    }

    fn journal_path(root: &Path, name: &str) -> PathBuf {
        root.join(STATE_DIR).join(JOURNAL_DIR).join(name)
    }

    mod reads {
        use super::*;

        #[test]
        fn a_hand_over_refuses_unparsed_and_ungiven_paths() {
            let dir = tempfile::tempdir().unwrap();
            let root = dir.path().join("chosen");
            let session = session(dir.path(), &root);
            for path in ["", "relative", r"\\?\C:\game"] {
                assert_eq!(
                    session.hand_over(Path::new(path)).unwrap_err().rule,
                    "pathRefused"
                );
            }
            assert_eq!(session.hand_over(&root).unwrap_err().rule, "pathNotGiven");
        }

        #[cfg(feature = "test-hooks")]
        #[test]
        fn a_session_hand_over_runs_only_the_standalone_fixture() {
            use std::cell::Cell;
            use std::process::Stdio;
            use std::rc::Rc;

            use gdl_fixtures::{StandInAsk, StandInRecord, TestChild, place_stand_in};
            use gdl_install::{AFTER_UPDATE_OPTION, with_handover_starter};

            let dir = tempfile::tempdir().unwrap();
            let root = installed(&dir.path().join("installed")).root;
            let program = root.join(gdl_install::installed_launcher_name(platform()));
            place_stand_in(&program).unwrap();
            let record = dir.path().join("hand-over-record.json");
            let mut inputs = env(dir.path());
            inputs.environment = StandInAsk::recording(&record)
                .environment([("ONLY_CAPTURED".into(), "yes".into())]);
            let mut session = Session::new(inputs, &WindowArgs::default(), StartHint::None);
            session.given(&root);
            let expected_root = root.clone();
            let snapshot = session.environment.clone();
            let started_pid = Rc::new(Cell::new(0));
            let capture_pid = Rc::clone(&started_pid);
            let pid = with_handover_starter(
                move |mut command| {
                    assert_eq!(command.get_program(), program.as_os_str());
                    assert_eq!(command.get_current_dir(), Some(expected_root.as_path()));
                    let args: Vec<_> = command.get_args().map(OsString::from).collect();
                    assert_eq!(
                        args,
                        [
                            OsString::from(AFTER_UPDATE_OPTION),
                            std::process::id().to_string().into()
                        ]
                    );
                    command.stdout(Stdio::null()).stderr(Stdio::null());
                    // Linux supplies the snapshot directly to execve, outside Command's
                    // visible environment changes. Observe the bounded fixture itself.
                    let mut child = TestChild::spawn_hidden(&mut command)?;
                    let pid = child.id();
                    capture_pid.set(pid);
                    assert!(child.wait()?.success());
                    Ok(pid)
                },
                || session.hand_over(&root),
            )
            .unwrap();
            assert_ne!(pid, 0);
            assert_eq!(pid, started_pid.get());
            let found = StandInRecord::read(&record).unwrap();
            assert_eq!(found.folder, root);
            assert_eq!(
                &found.args[1..],
                &[
                    AFTER_UPDATE_OPTION.to_owned(),
                    std::process::id().to_string()
                ]
            );
            let expected: BTreeMap<_, _> = snapshot
                .into_iter()
                .map(|(name, value)| (name.into_string().unwrap(), value.into_string().unwrap()))
                .collect();
            assert_eq!(found.variables, expected);
            let error = with_handover_starter(
                |_| {
                    Err(std::io::Error::new(
                        std::io::ErrorKind::NotFound,
                        "synthetic missing copy",
                    ))
                },
                || session.hand_over(&root),
            )
            .unwrap_err();
            assert_eq!(error.rule, "notOffered");
            Arc::get_mut(&mut session.shared).unwrap().platform = None;
            with_handover_starter(
                |_| panic!("a platformless session must not start a copy"),
                || assert!(session.hand_over(&root).is_err()),
            );
        }

        #[test]
        fn a_hand_over_to_play_refuses_unparsed_and_ungiven_paths() {
            let dir = tempfile::tempdir().unwrap();
            let root = dir.path().join("chosen");
            let session = session(dir.path(), &root);
            for path in ["", "relative", r"\\?\C:\game"] {
                assert_eq!(
                    session
                        .hand_over_and_play(Path::new(path))
                        .unwrap_err()
                        .rule,
                    "pathRefused"
                );
            }
            assert_eq!(
                session.hand_over_and_play(&root).unwrap_err().rule,
                "pathNotGiven"
            );
        }

        #[cfg(feature = "test-hooks")]
        #[test]
        fn a_hand_over_to_play_starts_the_copy_with_the_play_option() {
            use gdl_install::{PLAY_AFTER_UPDATE_OPTION, with_handover_starter};

            let dir = tempfile::tempdir().unwrap();
            let root = installed(&dir.path().join("installed")).root;
            let program = root.join(gdl_install::installed_launcher_name(platform()));
            let mut inputs = env(dir.path());
            inputs.environment = vec![("ONLY_CAPTURED".into(), "yes".into())];
            let mut session = Session::new(inputs, &WindowArgs::default(), StartHint::None);
            session.given(&root);
            let expected_root = root.clone();
            let pid = with_handover_starter(
                move |command| {
                    assert_eq!(command.get_program(), program.as_os_str());
                    assert_eq!(command.get_current_dir(), Some(expected_root.as_path()));
                    let args: Vec<_> = command.get_args().map(OsString::from).collect();
                    assert_eq!(
                        args,
                        [
                            OsString::from(PLAY_AFTER_UPDATE_OPTION),
                            std::process::id().to_string().into()
                        ]
                    );
                    Ok(4242)
                },
                || session.hand_over_and_play(&root),
            )
            .unwrap();
            assert_eq!(pid, 4242);
            let error = with_handover_starter(
                |_| {
                    Err(std::io::Error::new(
                        std::io::ErrorKind::NotFound,
                        "synthetic missing copy",
                    ))
                },
                || session.hand_over_and_play(&root),
            )
            .unwrap_err();
            assert_eq!(error.rule, "notOffered");
            Arc::get_mut(&mut session.shared).unwrap().platform = None;
            with_handover_starter(
                |_| panic!("a platformless session must not start a copy"),
                || assert!(session.hand_over_and_play(&root).is_err()),
            );
        }

        #[test]
        fn an_automatic_start_shows_the_hint_its_run_names() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("game");
            installed(&folder);
            let session = Session::new(
                env(dir.path()),
                &WindowArgs {
                    directory: Some(folder.clone()),
                    ..WindowArgs::default()
                },
                StartHint::AutomaticRun,
            );
            // A run yet to decide, and a window it opens without updating, show as ordinary.
            let opened = session.open().unwrap();
            assert_eq!((opened.hint, opened.after_update), ("none", None));
            session.set_start_hint(StartHint::AutomaticUpdate);
            let opened = session.open().unwrap();
            assert_eq!(
                (opened.hint, opened.after_update),
                ("automaticUpdate", None)
            );
            let after = AfterUpdate {
                previous: Previous::Gone,
                swept: None,
                waited_from: Instant::now(),
            };
            let expected = AfterUpdateView::from(&after);
            session.set_start_hint(StartHint::PlayAfterUpdate(after));
            let opened = session.open().unwrap();
            assert_eq!(opened.hint, "afterUpdate");
            assert_eq!(opened.after_update, Some(expected));
            assert_eq!(session.now(), now());
        }

        fn later(folder: &Path) -> InstallFixture {
            let fixture = installed(folder);
            fixture
                .write_receipt(&json!({"schema": 2, "minLauncher": MIN_LAUNCHER}))
                .unwrap();
            fs::write(
                folder.join(gdl_install::installed_launcher_name(platform())),
                b"synthetic launcher",
            )
            .unwrap();
            fixture
        }

        #[test]
        fn the_default_folder_and_its_space() {
            let dir = tempfile::tempdir().unwrap();
            let session = session(dir.path(), &dir.path().join("unused"));
            let default = session.install_default().unwrap();
            let expected = session.home.join("Games").join(startup::DEFAULT_FOLDER);
            assert_eq!(default.path, shown(&expected));
            assert!(default.free_bytes.is_some_and(|bytes| bytes > 0));
            assert!(!expected.exists());
            session.check_given(&expected).unwrap();
            session
                .check_given(&expected.join(startup::DEFAULT_FOLDER))
                .unwrap();
        }

        #[test]
        fn install_inspect_needs_no_disc_and_finds_collisions() {
            let dir = tempfile::tempdir().unwrap();
            let root = dir.path().join("destination");
            fs::create_dir_all(root.join(STATE_DIR)).unwrap();
            fs::write(root.join(STATE_DIR).join("players-file"), b"keep").unwrap();
            let before = snapshot(&root).unwrap();
            let session = session(dir.path(), &dir.path().join("elsewhere"));
            // The reserved state name refuses the real judge before its system-query probes.
            let status = session.install_inspect(&root).unwrap();
            assert!(!status.ready);
            assert!(
                status
                    .blockers
                    .iter()
                    .any(|finding| finding.code == "folder.collision")
            );
            assert_eq!(
                status.suggested,
                Some(shown(&root.join(startup::DEFAULT_FOLDER)))
            );
            assert!(status.volume.is_some());
            assert_eq!(session.check_given(&root).unwrap_err().rule, "pathNotGiven");
            assert_eq!(
                session
                    .check_given(&root.join(startup::DEFAULT_FOLDER))
                    .unwrap_err()
                    .rule,
                "pathNotGiven"
            );
            assert_eq!(snapshot(&root).unwrap(), before);
        }

        #[test]
        #[cfg(target_os = "linux")]
        fn arbitrary_inspection_leaves_old_probes_and_missing_descendants_untouched() {
            let dir = tempfile::tempdir().unwrap();
            let root = dir.path().join("ungranted");
            fs::create_dir(&root).unwrap();
            fs::write(
                root.join(format!("{}Abcd1234", gdl_files::PROBE_PREFIX)),
                [],
            )
            .unwrap();
            fs::create_dir(root.join(format!("{}Efgh5678", gdl_files::PROBE_PREFIX))).unwrap();
            fs::write(root.join("kept.txt"), b"unchanged").unwrap();
            gdl_fixtures::backdate(&root).unwrap();
            let before = snapshot(&root).unwrap();
            let session = session(dir.path(), &dir.path().join("elsewhere"));
            // Linux has no account-folder queries; Windows uses the library's controlled
            // system checks to verify the same read-only boundary.
            for path in [&root, &root.join("new").join("game")] {
                let report = session.install_inspect(path).unwrap();
                assert!(report.ready, "{report:?}");
                assert_eq!(session.check_given(path).unwrap_err().rule, "pathNotGiven");
                assert_eq!(snapshot(&root).unwrap(), before);
            }
        }

        #[test]
        fn destination_judgment_gets_all_platform_names_and_no_space_requirement() {
            let dir = tempfile::tempdir().unwrap();
            let root = dir.path().join("destination");
            let session = session(dir.path(), &root);
            let status = session
                .install_inspect_with(&root, |path, names, needed| {
                    assert_eq!(path, root);
                    assert_eq!(needed, 0);
                    assert_eq!(names, gdl_install::install_names(Some(platform())));
                    Ok(DestinationReport {
                        path: root.clone(),
                        exists: Some(false),
                        nearest_existing: Some(dir.path().into()),
                        available_bytes: Some(1234),
                        root_utf16: None,
                        probe: None,
                        noexec: None,
                        blockers: Vec::new(),
                        warnings: Vec::new(),
                        components: Vec::new(),
                        onedrive_variables: Vec::new(),
                        cloud_roots: Vec::new(),
                    })
                })
                .unwrap();
            assert!(status.ready);
            assert_eq!(status.available_bytes, Some(1234));
            assert_eq!(status.suggested, None);
        }

        #[test]
        fn a_chosen_collision_authorizes_only_its_fixed_suggested_child() {
            let dir = tempfile::tempdir().unwrap();
            let root = dir.path().join("chosen");
            fs::create_dir_all(root.join("Gauntlet")).unwrap();
            fs::write(root.join("Gauntlet").join("players-file"), b"keep").unwrap();
            let before = snapshot(&root).unwrap();
            let (session, source) = install_session(dir.path(), &dir.path().join("elsewhere"));
            let child = root.join(startup::DEFAULT_FOLDER);
            let inspect = || {
                session.install_inspect_with(&root, |_, _, _| {
                    Ok(DestinationReport {
                        path: root.clone(),
                        exists: Some(true),
                        nearest_existing: Some(root.clone()),
                        available_bytes: Some(1234),
                        root_utf16: None,
                        probe: None,
                        noexec: None,
                        blockers: vec![gdl_install::Blocker::Collision {
                            names: vec!["Gauntlet".into()],
                        }],
                        warnings: Vec::new(),
                        components: Vec::new(),
                        onedrive_variables: Vec::new(),
                        cloud_roots: Vec::new(),
                    })
                })
            };
            let read = inspect().unwrap();
            assert_eq!(read.suggested, Some(shown(&child)));
            assert_eq!(
                session.plan_install(&source, &child).unwrap_err().rule,
                "pathNotGiven"
            );

            session.given(&root);
            assert_eq!(
                session.plan_install(&source, &child).unwrap_err().rule,
                "pathNotGiven"
            );
            assert_eq!(inspect().unwrap().suggested, read.suggested);
            let plan = session.plan_install(&source, &child).unwrap();
            assert!(plan.ready);
            assert_eq!(plan.destination, shown(&child));
            assert_eq!(
                session
                    .plan_install(&source, &root.join("other"))
                    .unwrap_err()
                    .rule,
                "pathNotGiven"
            );
            assert_eq!(snapshot(&root).unwrap(), before);
        }

        #[test]
        fn locate_finds_an_installation_one_level_down() {
            let dir = tempfile::tempdir().unwrap();
            let chosen = dir.path().join("chosen");
            let first = installed(&chosen.join("a-game"));
            installed(&chosen.join("z-game"));
            let session = session(dir.path(), &dir.path().join("elsewhere"));
            assert_eq!(
                session.locate(&chosen).unwrap().unwrap().path,
                shown(&first.root)
            );
            session.check_given(&first.root).unwrap();
            assert_eq!(
                session.check_given(&chosen).unwrap_err().rule,
                "pathNotGiven"
            );
            assert_eq!(
                session.locate(&first.root).unwrap().unwrap().path,
                shown(&first.root)
            );
            let deep = dir.path().join("deep");
            installed(&deep.join("one").join("two"));
            assert!(session.locate(&deep).unwrap().is_none());
            let linked = dir.path().join("linked");
            link_folder(&linked, &chosen).unwrap();
            assert!(session.locate(&linked).unwrap().is_none());
            let absent = dir.path().join("absent");
            assert!(session.locate(&absent).unwrap().is_none());
            assert!(!absent.exists());
        }

        #[test]
        fn a_dropped_path_is_identified_and_a_url_is_refused() {
            let dir = tempfile::tempdir().unwrap();
            let source = dir.path().join("disc.iso");
            fs::write(&source, synthetic_iso()).unwrap();
            let session = session(dir.path(), &dir.path().join("game"));
            session.given(&source);
            let report = session.source_identify(&source, Slot::Gamecube);
            assert_eq!(report.verdict, "supported");
            assert_eq!(report.console, Some(Slot::Gamecube));
            assert_eq!(report.container, "gameCubeIso");
            let identity = gdl_media::identify(&source).unwrap();
            assert_eq!(report.title, identity.title);
            assert_eq!(report.serial, identity.serial);
            assert_eq!(report.revision, identity.revision);
            assert_eq!(
                report.size_bytes,
                Some(fs::metadata(&source).unwrap().len())
            );
            assert!(report.problem.is_none() && report.files.is_empty());
            let refused = session.source_identify(
                Path::new("https://example.invalid/disc.iso"),
                Slot::Gamecube,
            );
            assert_eq!(refused.problem.unwrap().rule, "pathRefused");
        }

        #[test]
        fn a_dump_in_the_wrong_slot_says_where_it_belongs() {
            let dir = tempfile::tempdir().unwrap();
            let source = dir.path().join("disc.iso");
            fs::write(&source, synthetic_iso()).unwrap();
            let session = session(dir.path(), &dir.path().join("game"));
            for slot in [Slot::N64, Slot::Dreamcast] {
                let report = session.source_identify(&source, slot);
                assert_eq!(report.console, Some(Slot::Gamecube));
                assert_eq!(report.verdict, "refused");
                let error = report.problem.unwrap();
                assert_eq!(error.code, "source.wrongSlot");
                assert_eq!(
                    error.args["found"],
                    crate::error::ArgValue::Text("gamecube".into())
                );
                assert_eq!(
                    error.args["wanted"],
                    crate::error::ArgValue::Text(slot.as_str().into())
                );
            }
        }

        #[test]
        fn expansion_identity_keeps_the_full_verdict_and_file_list() {
            let dir = tempfile::tempdir().unwrap();
            let session = session(dir.path(), &dir.path().join("game"));
            let rom = dir.path().join("synthetic.z64");
            let mut bytes = gdl_fixtures::expansion_rom().bytes;
            gdl_fixtures::set_game_code(&mut bytes, *b"NGXE");
            fs::write(&rom, bytes).unwrap();
            assert!(gdl_install::expansions::identify_dump(Expansion::N64, &rom).is_ok());
            let report = session.source_identify(&rom, Slot::N64);
            assert_eq!(report.files, [shown(&rom)]);
            assert_eq!(report.console, Some(Slot::N64));
            assert_eq!(report.verdict, "refused");
            assert_eq!(report.problem.unwrap().code, "dump.hashMismatch");
            let wrong = session.source_identify(&rom, Slot::Gamecube);
            assert_eq!(wrong.problem.unwrap().code, "source.wrongSlot");
            let dc = dir.path().join("dreamcast");
            fs::create_dir(&dc).unwrap();
            gdl_fixtures::DiscSet::full(gdl_fixtures::Edc::Zero)
                .write(&dc)
                .unwrap();
            let identity = gdl_media::identify(&dc).unwrap();
            let report = session.source_identify(&dc, Slot::Dreamcast);
            assert_eq!(report.console, Some(Slot::Dreamcast));
            assert!(report.files.len() > 1);
            assert_eq!(report.title, identity.title);
            assert_eq!(report.serial, identity.serial);
            assert_eq!(report.verdict, "supported");
            assert_eq!(report.size_bytes, None); // The synthetic sheet deliberately lacks its audio file.
        }

        #[test]
        fn unsupported_containers_keep_their_wording_argument() {
            let dir = tempfile::tempdir().unwrap();
            let source = dir.path().join("compressed");
            fs::write(&source, b"RVZ\x01synthetic").unwrap();
            let session = session(dir.path(), &dir.path().join("game"));
            for slot in [Slot::Gamecube, Slot::N64, Slot::Dreamcast] {
                let report = session.source_identify(&source, slot);
                assert_eq!(report.container, "rvz");
                let error = report.problem.unwrap();
                assert_eq!(error.code, "source.unsupportedContainer");
                assert_eq!(
                    error.args["container"],
                    crate::error::ArgValue::Text("rvz".into())
                );
            }
        }

        #[test]
        fn a_relative_or_prefixed_path_is_refused_before_any_read() {
            let dir = tempfile::tempdir().unwrap();
            let session = session(dir.path(), &dir.path().join("game"));
            for path in [
                "relative",
                "file:///game",
                r"\\?\C:\game",
                r"\\.\C:\game",
                "/bad\0path",
            ] {
                let path = Path::new(path);
                assert_eq!(
                    session
                        .install_inspect_with(path, |_, _, _| panic!("must not judge"))
                        .unwrap_err()
                        .rule,
                    "pathRefused"
                );
                assert_eq!(session.locate(path).unwrap_err().rule, "pathRefused");
                assert_eq!(session.disc_icon(path).unwrap_err().rule, "pathRefused");
                assert_eq!(
                    session
                        .diagnostics_with(Some(path), None, || panic!("must not query"))
                        .unwrap_err()
                        .rule,
                    "pathRefused"
                );
                assert_eq!(
                    session
                        .start_installed_launcher_with(path, |_, _, _| panic!("must not start"))
                        .unwrap_err()
                        .rule,
                    "pathRefused"
                );
            }
        }

        #[test]
        fn an_install_folder_rust_never_gave_is_refused() {
            let dir = tempfile::tempdir().unwrap();
            let fixture = later(&dir.path().join("game"));
            let session = session(dir.path(), &dir.path().join("elsewhere"));
            session
                .folder_open(&fixture.root, Purpose::Installation)
                .unwrap();
            assert_eq!(
                session
                    .start_installed_launcher_with(&fixture.root, |_, _, _| panic!(
                        "must not start"
                    ))
                    .unwrap_err()
                    .rule,
                "pathNotGiven"
            );
        }

        #[test]
        fn a_folder_that_is_no_installation_starts_nothing() {
            let dir = tempfile::tempdir().unwrap();
            let root = dir.path().join("game");
            fs::create_dir(&root).unwrap();
            fs::write(
                root.join(gdl_install::installed_launcher_name(platform())),
                b"not a program",
            )
            .unwrap();
            let session = session(dir.path(), &root);
            session.given(&root);
            assert_eq!(
                session
                    .start_installed_launcher_with(&root, |_, _, _| panic!("must not start"))
                    .unwrap_err()
                    .rule,
                "notOffered"
            );
            let root = installed(&dir.path().join("current")).root;
            session.given(&root);
            assert_eq!(
                session
                    .start_installed_launcher_with(&root, |_, _, _| panic!(
                        "same-version copy not offered"
                    ))
                    .unwrap_err()
                    .rule,
                "notOffered"
            );
        }

        #[test]
        fn an_offered_copy_gets_the_captured_environment() {
            let dir = tempfile::tempdir().unwrap();
            let fixture = later(&dir.path().join("game"));
            let mut environment = env(dir.path());
            environment.environment = vec![("ONLY_CAPTURED".into(), "yes".into())];
            let session = Session::new(environment, &WindowArgs::default(), StartHint::None);
            session.given(&fixture.root);
            let pid = session
                .start_installed_launcher_with(&fixture.root, |root, selected, environment| {
                    assert_eq!(root, fixture.root);
                    assert_eq!(selected, platform());
                    assert_eq!(
                        environment.unwrap(),
                        &[(OsString::from("ONLY_CAPTURED"), OsString::from("yes"))]
                    );
                    Ok(123)
                })
                .unwrap();
            assert_eq!(pid, 123);
        }

        #[test]
        fn older_launchers_and_newer_expansions_offer_the_installed_copy() {
            let dir = tempfile::tempdir().unwrap();
            let root = dir.path().join("game");
            InstallFixture::write(&root, runtime("2.0.0")).unwrap();
            let copy = root.join(gdl_install::installed_launcher_name(platform()));
            fs::write(&copy, b"synthetic launcher").unwrap();
            let session = session(dir.path(), &root);
            session.given(&root);
            assert_eq!(
                session
                    .folder_open(&root, Purpose::Installation)
                    .unwrap()
                    .mode,
                Mode::OlderLauncher
            );
            assert_eq!(
                session
                    .start_installed_launcher_with(&root, |_, _, _| Ok(123))
                    .unwrap(),
                123
            );
            let root = installed(&dir.path().join("current")).root;
            fs::write(
                root.join(gdl_install::installed_launcher_name(platform())),
                b"synthetic launcher",
            )
            .unwrap();
            session.given(&root);
            let tree = root.join("n64");
            fs::create_dir(&tree).unwrap();
            fs::write(
                tree.join(gdl_install::expansions::EXPANSION_RECEIPT),
                br#"{"schema":2,"minLauncher":"1.0.0"}"#,
            )
            .unwrap();
            let [card, _] = session.expansions_status(&root).unwrap();
            assert_eq!(card.state, "newer");
            assert!(
                card.actions
                    .contains(&expansion_cards::CardAction::OpenInstalledLauncher)
            );
            assert_eq!(
                session
                    .start_installed_launcher_with(&root, |_, _, _| Ok(456))
                    .unwrap(),
                456
            );
        }

        #[test]
        fn a_linked_launcher_copy_is_refused_and_a_replaced_copy_keeps_its_evidence() {
            let dir = tempfile::tempdir().unwrap();
            let fixture = later(&dir.path().join("game"));
            let session = session(dir.path(), &fixture.root);
            session.given(&fixture.root);
            let copy = fixture
                .root
                .join(gdl_install::installed_launcher_name(platform()));
            let target = dir.path().join("outside");
            fs::create_dir(&target).unwrap();
            let error = session
                .start_installed_launcher_with(&fixture.root, |root, platform, environment| {
                    fs::remove_file(&copy).unwrap();
                    link_folder(&copy, &target).unwrap();
                    gdl_install::start_installed_launcher(root, platform, environment)
                })
                .unwrap_err();
            assert_eq!((error.code, error.rule), ("folder.links", "link"));
            assert_eq!(
                session
                    .start_installed_launcher_with(&fixture.root, |_, _, _| panic!(
                        "must not start a link"
                    ))
                    .unwrap_err()
                    .rule,
                "notOffered"
            );
            assert!(fs::read_dir(&target).unwrap().next().is_none());
        }

        #[test]
        fn a_missing_copy_at_start_is_not_offered() {
            let dir = tempfile::tempdir().unwrap();
            let fixture = later(&dir.path().join("game"));
            let session = session(dir.path(), &fixture.root);
            session.given(&fixture.root);
            let error = session
                .start_installed_launcher_with(&fixture.root, |root, platform, environment| {
                    fs::remove_file(root.join(gdl_install::installed_launcher_name(platform)))
                        .unwrap();
                    gdl_install::start_installed_launcher(root, platform, environment)
                })
                .unwrap_err();
            assert_eq!(error.rule, "notOffered");
            assert!(
                error
                    .detail
                    .contains(gdl_install::installed_launcher_name(platform()))
            );
        }

        #[test]
        fn a_read_only_store_applies_the_text_size_without_keeping_it() {
            let dir = tempfile::tempdir().unwrap();
            let config = dir.path().join("config");
            fs::create_dir(&config).unwrap();
            let bytes = br#"{"schema":2,"minLauncher":"1.0.0","textSize":1.25,"later":true}"#;
            fs::write(config.join(PREFS_FILE), bytes).unwrap();
            let session = session(dir.path(), &dir.path().join("game"));
            let before = snapshot(&config).unwrap();
            let view = session
                .prefs_set(PrefsPatch {
                    text_size: Some(1.75),
                })
                .unwrap();
            assert!(view.read_only && !view.writable);
            assert_eq!(view.text_size, 1.75);
            assert_eq!(
                session.prefs_set(PrefsPatch { text_size: None }).unwrap(),
                view
            );
            assert_eq!(snapshot(&config).unwrap(), before);
        }

        #[test]
        fn preferences_reject_unoffered_sizes_and_preserve_unknown_fields() {
            let dir = tempfile::tempdir().unwrap();
            let session = session(dir.path(), &dir.path().join("game"));
            let before = snapshot(&dir.path().join("config")).unwrap();
            session.prefs_set(PrefsPatch { text_size: None }).unwrap();
            assert_eq!(snapshot(&dir.path().join("config")).unwrap(), before);
            for size in [0.0, 1.1, f64::INFINITY, f64::NAN] {
                assert_eq!(
                    session
                        .prefs_set(PrefsPatch {
                            text_size: Some(size)
                        })
                        .unwrap_err()
                        .rule,
                    "textSize"
                );
            }
            session
                .shared
                .prefs
                .update(|prefs| {
                    prefs.other.insert("future".into(), json!({"kept": true}));
                })
                .unwrap();
            for size in TEXT_SIZES {
                assert_eq!(
                    session
                        .prefs_set(PrefsPatch {
                            text_size: Some(size)
                        })
                        .unwrap()
                        .text_size,
                    size
                );
            }
            let saved: Value = serde_json::from_slice(
                &fs::read(dir.path().join("config").join(PREFS_FILE)).unwrap(),
            )
            .unwrap();
            assert_eq!(saved["future"], json!({"kept": true}));
        }

        #[test]
        fn the_disc_icon_is_decoded_in_memory_and_never_cached() {
            let dir = tempfile::tempdir().unwrap();
            let root = dir.path().join("game");
            let path = root.join(gdl_install::DISC_ICON);
            fs::create_dir_all(path.parent().unwrap()).unwrap();
            let bytes = gdl_fixtures::first_frame_only_tpl();
            fs::write(&path, &bytes).unwrap();
            let session = session(dir.path(), &root);
            let frame = gdl_media::first_frame(&bytes).unwrap();
            let before = snapshot(&root).unwrap();
            let icon = session.disc_icon(&root).unwrap().unwrap();
            assert_eq!(
                (icon.width, icon.height, icon.rgba),
                (frame.width, frame.height, frame.rgba)
            );
            assert_eq!(snapshot(&root).unwrap(), before);
            fs::write(&path, b"damaged").unwrap();
            assert!(session.disc_icon(&root).unwrap().is_none());
            let file = File::create(&path).unwrap();
            file.set_len(gdl_media::MAX_TPL_LEN + 1).unwrap();
            drop(file);
            assert!(session.disc_icon(&root).unwrap().is_none());
            fs::remove_file(&path).unwrap();
            assert!(session.disc_icon(&root).unwrap().is_none());
            let target = dir.path().join("outside");
            fs::create_dir(&target).unwrap();
            fs::write(target.join("icon.tpl"), &bytes).unwrap();
            fs::remove_dir(path.parent().unwrap()).unwrap();
            link_folder(path.parent().unwrap(), &target).unwrap();
            assert!(session.disc_icon(&root).unwrap().is_none());
        }

        #[test]
        fn licences_are_bounded_runtime_text_and_empty_without_sections() {
            let dir = tempfile::tempdir().unwrap();
            let session = session(dir.path(), &dir.path().join("game"));
            assert!(session.licence_texts().unwrap().is_empty());
            let mut files = runtime(VERSION);
            files
                .files
                .push(("licenses/000-lossy.txt".into(), vec![b'A', 0xff]));
            files.files.push((
                "licenses/001-limit.txt".into(),
                vec![b'B'; MAX_LICENCE_LEN as usize],
            ));
            files.files.push((
                "licenses/002-too-large.txt".into(),
                vec![b'C'; MAX_LICENCE_LEN as usize + 1],
            ));
            for n in 0..MAX_LICENCES {
                files
                    .files
                    .push((format!("licenses/more/{n:03}.txt"), b"notice".to_vec()));
            }
            let mut bytes = if cfg!(windows) { tiny_pe() } else { tiny_elf() };
            append_sections(&mut bytes, &[(RUNTIME_SECTION, &files.zip())], 0);
            let launcher = dir.path().join("launcher");
            fs::write(&launcher, bytes).unwrap();
            *lock(&session.shared.own) = Ok(Some(
                Sections::of_file(File::open(&launcher).unwrap()).unwrap(),
            ));
            let texts = session.licence_texts().unwrap();
            assert_eq!(texts.len(), MAX_LICENCES);
            assert_eq!(texts[0].text, "A\u{fffd}");
            assert_eq!(texts[1].text.len(), MAX_LICENCE_LEN as usize);
            assert!(texts.iter().all(|text| text.name.starts_with("licenses/")
                && text.text.len() <= MAX_LICENCE_LEN as usize));
            assert!(!texts.iter().any(|text| text.name.contains("too-large")));
        }

        #[test]
        fn a_damaged_licence_keeps_the_payload_refusal() {
            let dir = tempfile::tempdir().unwrap();
            let session = session(dir.path(), &dir.path().join("game"));
            let mut files = runtime(VERSION);
            files
                .files
                .push(("licenses/damaged.txt".into(), b"notice".to_vec()));
            let mut archive = files.raw();
            let entry = archive
                .entries
                .iter_mut()
                .find(|entry| entry.name == b"licenses/damaged.txt")
                .unwrap();
            entry.crc = Some(0);
            let mut bytes = if cfg!(windows) { tiny_pe() } else { tiny_elf() };
            append_sections(&mut bytes, &[(RUNTIME_SECTION, &archive.to_bytes())], 0);
            let path = dir.path().join("launcher");
            fs::write(&path, bytes).unwrap();
            *lock(&session.shared.own) =
                Ok(Some(Sections::of_file(File::open(path).unwrap()).unwrap()));
            assert_eq!(session.licence_texts().unwrap_err().code, "payload.damaged");
        }

        #[test]
        fn diagnostics_use_the_session_snapshot_and_fixed_links() {
            let dir = tempfile::tempdir().unwrap();
            let mut environment = env(dir.path());
            environment.environment.push((
                "WEBVIEW2_USER_DATA_FOLDER".into(),
                environment.home.join("profile").into_os_string(),
            ));
            environment
                .environment
                .push(("WEBKIT_DISABLE_COMPOSITING_MODE".into(), "0".into()));
            environment.web_engine_defaults = vec![("__NV_DISABLE_EXPLICIT_SYNC", "1")];
            let session = Session::new(environment, &WindowArgs::default(), StartHint::None);
            session
                .shared
                .log
                .line(Level::Error, &shown(&session.home.join("private")));
            let error = json!({"code":"io.failed","rule":"io","detail":shown(&session.home.join("failure"))});
            let text = session
                .diagnostics_with(Some(&session.home.join("game")), Some(&error), || {
                    Some(19045)
                })
                .unwrap();
            assert!(text.contains("Launcher version:") && text.contains("Folder state: absent"));
            assert!(text.contains("Windows build: 19045"));
            assert!(text.contains("WEBVIEW2_USER_DATA_FOLDER: ~"));
            assert!(text.contains("WEBKIT_DISABLE_COMPOSITING_MODE: 0\n"));
            assert!(text.contains("Web engine defaults: __NV_DISABLE_EXPLICIT_SYNC=1\n"));
            assert!(
                !session
                    .environment
                    .iter()
                    .any(|(name, _)| name == "__NV_DISABLE_EXPLICIT_SYNC")
            );
            assert!(text.contains("Last error code: io.failed"));
            assert!(!text.contains(&shown(&session.home)));
            assert_eq!(
                session.link_url("project").unwrap(),
                crate::links::link_url("project").unwrap()
            );
            for id in ["source", "https://example.invalid"] {
                assert_eq!(session.link_url(id).unwrap_err().rule, "linkUnknown");
            }
        }
    }

    #[test]
    fn expansion_reads_are_lock_free_and_grant_no_write_path() {
        let dir = tempfile::tempdir().unwrap();
        let fixture = installed(&dir.path().join("game"));
        let session = session(dir.path(), &dir.path().join("elsewhere"));
        let folder_lock = InstallFolder::at(&fixture.root).unwrap().lock().unwrap();
        drop(folder_lock);
        let before = snapshot(&fixture.root).unwrap();
        let folder_lock = InstallFolder::at(&fixture.root).unwrap().lock().unwrap();
        let cards = session.expansions_status(&fixture.root).unwrap();
        assert_eq!(
            cards.map(|card| card.expansion),
            [ExpansionId::N64, ExpansionId::Dreamcast]
        );
        assert_eq!(
            session
                .plan_expansion_change(&fixture.root, ExpansionId::N64, ChangeRequestView::Remove)
                .unwrap_err()
                .rule,
            "pathNotGiven"
        );
        assert_eq!(
            session
                .plan_expansion(&fixture.root, ExpansionId::N64, &dir.path().join("dump"))
                .unwrap_err()
                .rule,
            "pathNotGiven"
        );
        for path in [
            "relative",
            "https://example.invalid/game",
            "/bad\0path",
            r"\\?\C:\game",
        ] {
            assert_eq!(
                session.expansions_status(Path::new(path)).unwrap_err().rule,
                "pathRefused"
            );
            assert_eq!(
                session
                    .plan_expansion_change(
                        Path::new(path),
                        ExpansionId::N64,
                        ChangeRequestView::Remove
                    )
                    .unwrap_err()
                    .rule,
                "pathRefused"
            );
        }
        drop(folder_lock);
        assert_eq!(snapshot(&fixture.root).unwrap(), before);
    }

    mod game {
        use std::sync::{Weak, mpsc};

        use gdl_fixtures::{
            STAND_IN_ERRORS, STAND_IN_OUTPUT, StandInAsk, StandInHold, StandInRecord,
            place_stand_in,
        };
        use gdl_install::{GAME_LOGS_KEPT, LOGS_DIR};

        use super::*;

        #[derive(Default)]
        struct Ended {
            states: Mutex<Vec<GameState>>,
            threads: Mutex<Vec<String>>,
            session: Mutex<Weak<Session>>,
            changed: Condvar,
        }

        impl GameWatcher for Ended {
            fn ended(&self, game: &GameState) {
                // Window callbacks may read the session again while presenting the exit.
                if let Some(session) = lock(&self.session).upgrade() {
                    assert_eq!(session.game_status(), *game);
                }
                lock(&self.threads).push(std::thread::current().name().unwrap().into());
                lock(&self.states).push(game.clone());
                self.changed.notify_all();
            }
        }

        struct Case {
            dir: tempfile::TempDir,
            fixture: InstallFixture,
            record: PathBuf,
            session: Arc<Session>,
            ended: Arc<Ended>,
            hold: Option<StandInHold>,
        }

        impl Case {
            fn new(sleep: Duration, exit: i32) -> Self {
                Self::with_environment(sleep, exit, std::env::vars_os().collect())
            }

            fn with_environment(
                sleep: Duration,
                exit: i32,
                base: Vec<(OsString, OsString)>,
            ) -> Self {
                Self::with_hold(sleep, exit, base, false)
            }

            fn held() -> Self {
                Self::with_hold(Duration::ZERO, 0, std::env::vars_os().collect(), true)
            }

            fn with_hold(
                sleep: Duration,
                exit: i32,
                base: Vec<(OsString, OsString)>,
                held: bool,
            ) -> Self {
                let dir = tempfile::tempdir().unwrap();
                let fixture = installed(&dir.path().join("game"));
                place_stand_in(&fixture.root.join(platform().executable())).unwrap();
                let record = dir.path().join("record.json");
                let mut environment = env(dir.path());
                let hold = held.then(|| StandInHold::new(&dir.path().join("game-held")).unwrap());
                let ask = StandInAsk {
                    record: record.clone(),
                    sleep,
                    exit,
                };
                environment.environment = match &hold {
                    Some(hold) => hold.environment(&ask, base),
                    None => ask.environment(base),
                };
                let session = Arc::new(Session::new(
                    environment,
                    &WindowArgs {
                        directory: Some(fixture.root.clone()),
                        ..WindowArgs::default()
                    },
                    StartHint::None,
                ));
                let ended = Arc::new(Ended::default());
                *lock(&ended.session) = Arc::downgrade(&session);
                let case = Self {
                    dir,
                    fixture,
                    record,
                    session,
                    ended,
                    hold,
                };
                assert_eq!(case.session.open().unwrap().game, GameState::default());
                case
            }

            fn launch(&self) -> GameState {
                self.session
                    .game_launch(&self.fixture.root, self.ended.clone())
                    .unwrap()
            }

            fn wait(&self, count: usize) -> GameState {
                let (states, timeout) = self
                    .ended
                    .changed
                    .wait_timeout_while(lock(&self.ended.states), WAIT, |states| {
                        states.len() < count
                    })
                    .unwrap();
                assert!(
                    !timeout.timed_out() || states.len() >= count,
                    "game watcher did not finish"
                );
                states[count - 1].clone()
            }

            fn logs(&self) -> PathBuf {
                self.fixture.root.join(STATE_DIR).join(LOGS_DIR)
            }

            fn release(&mut self) {
                if let Some(hold) = &mut self.hold {
                    hold.release().unwrap();
                }
            }
        }

        impl Drop for Case {
            fn drop(&mut self) {
                // Release before joining, including on assertion unwinding. The fixture also
                // has its own deadline if release fails; never look up or stop another process.
                if let Some(hold) = &mut self.hold {
                    let _ = hold.release();
                }
                let workers = lock(&self.session.game).take_workers();
                for worker in workers {
                    let _ = worker.join();
                }
                assert!(self.session.wait_idle(WAIT));
            }
        }

        #[test]
        fn play_starts_the_game_in_its_folder_with_no_arguments() {
            let mut case = Case::held();
            let first = case.launch();
            assert_eq!(first.state, "running");
            assert_eq!(first.folder, Some(shown(&case.fixture.root)));
            assert!(first.pid.is_some_and(|pid| pid != 0));
            assert!(first.started_at.is_some());
            assert!(first.exit.is_none());
            assert_eq!(case.session.open().unwrap().game, first);
            case.release();
            let ended = case.wait(1);
            let record = StandInRecord::read(&case.record).unwrap();
            assert_eq!(record.folder, case.fixture.root);
            assert_eq!(record.args.len(), 1);
            assert_eq!(
                Path::new(&record.args[0]),
                case.fixture.root.join(platform().executable())
            );
            assert_eq!(ended.state, "exited");
            assert_eq!(ended.pid, first.pid);
            assert_eq!(ended.exit.as_ref().unwrap().code, Some(0));
            assert_eq!(case.session.open().unwrap().game, ended);
            assert_eq!(*lock(&case.ended.threads), ["game-watch"]);
            let prefs = case.session.shared.prefs.read();
            let used = prefs
                .installations
                .iter()
                .find(|entry| entry.path == shown(&case.fixture.root))
                .unwrap();
            assert_eq!(
                used.last_used.as_deref(),
                Some(gdl_install::utc_text(now()).as_str())
            );
            assert_eq!(used.state, KnownState::Installed);
        }

        #[test]
        fn a_play_without_a_window_starts_the_game_once_and_never_watches_it() {
            let case = Case::new(Duration::ZERO, 0);
            let game = case.session.play(&case.fixture.root).unwrap();
            assert_ne!(game.id(), 0);
            let log = game
                .log
                .clone()
                .expect("an automatic start captures the game's output");
            assert!(game.wait().unwrap().success());
            let record = StandInRecord::read(&case.record).unwrap();
            assert_eq!(record.folder, case.fixture.root);
            assert_eq!(record.args.len(), 1);
            assert_eq!(
                record.values_named(gdl_install::STARTED_BY_LAUNCHER),
                [case.session.shared.running.to_string()]
            );
            assert_eq!(log.parent(), Some(case.logs().as_path()));
            assert!(fs::read_to_string(&log).unwrap().contains(STAND_IN_OUTPUT));
            // Nothing watches it: the session never saw a game, and the record was not touched.
            assert_eq!(case.session.game_status(), GameState::default());
            assert!(lock(&case.ended.states).is_empty());
            assert!(
                case.session
                    .shared
                    .prefs
                    .read()
                    .installations
                    .iter()
                    .all(|entry| entry.last_used.is_none())
            );
        }

        #[test]
        fn a_play_without_a_window_refuses_what_play_refuses() {
            let case = Case::new(Duration::ZERO, 0);
            for folder in ["relative", "", r"\\?\C:\game"] {
                assert_eq!(
                    case.session.play(Path::new(folder)).unwrap_err().rule,
                    "pathRefused"
                );
            }
            let other = installed(&case.dir.path().join("other")).root;
            assert_eq!(case.session.play(&other).unwrap_err().rule, "pathNotGiven");
            fs::remove_file(case.fixture.root.join(platform().executable())).unwrap();
            assert_eq!(
                case.session.play(&case.fixture.root).unwrap_err().rule,
                "gameMissing"
            );
            assert!(!case.record.exists());
        }

        #[test]
        fn the_game_s_output_goes_to_its_log() {
            let case = Case::new(Duration::ZERO, 0);
            let running = case.launch();
            case.wait(1);
            let log = case.session.game_log(&case.fixture.root).unwrap();
            assert_eq!(running.log, Some(shown(&log)));
            assert_eq!(log.parent(), Some(case.logs().as_path()));
            assert!(gdl_install::is_game_log(log.file_name().unwrap()));
            let text = fs::read_to_string(log).unwrap();
            assert!(text.contains(STAND_IN_OUTPUT));
            assert!(text.contains(STAND_IN_ERRORS));
        }

        #[test]
        fn only_ten_game_logs_are_kept() {
            let case = Case::new(Duration::ZERO, 0);
            fs::create_dir_all(case.logs()).unwrap();
            for day in 1..=GAME_LOGS_KEPT {
                fs::write(
                    case.logs().join(format!("game-202001{day:02}T000000Z.log")),
                    "old",
                )
                .unwrap();
            }
            let other = case.logs().join("game-not-a-time.log");
            fs::write(&other, "kept").unwrap();
            case.launch();
            case.wait(1);
            let logs: Vec<_> = fs::read_dir(case.logs())
                .unwrap()
                .map(|entry| entry.unwrap().path())
                .filter(|path| path.file_name().is_some_and(gdl_install::is_game_log))
                .collect();
            assert_eq!(logs.len(), GAME_LOGS_KEPT);
            assert!(logs.contains(&case.session.game_log(&case.fixture.root).unwrap()));
            assert!(!case.logs().join("game-20200101T000000Z.log").exists());
            assert_eq!(fs::read_to_string(other).unwrap(), "kept");
        }

        #[test]
        fn the_game_log_opened_is_the_one_the_session_wrote() {
            let case = Case::new(Duration::ZERO, 0);
            assert_eq!(
                case.session.game_log(&case.fixture.root).unwrap_err().rule,
                "noGameLog"
            );
            let first = case.launch();
            case.wait(1);
            assert_eq!(
                Some(shown(&case.session.game_log(&case.fixture.root).unwrap())),
                first.log
            );
            let other = installed(&case.dir.path().join("other-game"));
            assert_eq!(
                case.session.game_log(&other.root).unwrap_err().rule,
                "noGameLog"
            );
            let second = case.launch();
            case.wait(2);
            assert_ne!(second.log, first.log);
            assert_eq!(
                Some(shown(&case.session.game_log(&case.fixture.root).unwrap())),
                second.log
            );
        }

        #[test]
        fn a_file_planted_in_the_logs_folder_is_not_opened() {
            let case = Case::new(Duration::ZERO, 0);
            fs::create_dir_all(case.logs()).unwrap();
            let planted = case.logs().join("game-29991231T235959Z.log");
            fs::write(&planted, "not this session's log").unwrap();
            assert_eq!(
                case.session.game_log(&case.fixture.root).unwrap_err().rule,
                "noGameLog"
            );
            case.launch();
            case.wait(1);
            let own = case.session.game_log(&case.fixture.root).unwrap();
            assert_ne!(own, planted);
            fs::remove_file(&own).unwrap();
            assert_eq!(
                case.session.game_log(&case.fixture.root).unwrap_err().rule,
                "noGameLog"
            );
            fs::create_dir(&own).unwrap();
            assert_eq!(
                case.session.game_log(&case.fixture.root).unwrap_err().rule,
                "noGameLog"
            );
            fs::remove_dir(&own).unwrap();
            let saved = case.dir.path().join("former-logs");
            fs::rename(case.logs(), &saved).unwrap();
            fs::write(saved.join(own.file_name().unwrap()), "substituted").unwrap();
            link_folder(&case.logs(), &saved).unwrap();
            assert_eq!(
                case.session.game_log(&case.fixture.root).unwrap_err().rule,
                "noGameLog"
            );
        }

        #[test]
        fn a_quick_or_failing_exit_is_unexpected_and_names_its_tail() {
            for code in [0, 7] {
                let case = Case::new(Duration::ZERO, code);
                let running = case.launch();
                let ended = case.wait(1);
                let exit = ended.exit.unwrap();
                assert_eq!(exit.code, Some(code));
                assert_eq!(exit.signal, None);
                assert!(exit.unexpected);
                assert_eq!(exit.error.unwrap().code, "game.exitedUnexpectedly");
                let text = fs::read_to_string(running.log.unwrap()).unwrap();
                assert_eq!(
                    exit.tail,
                    text.lines().map(str::to_owned).collect::<Vec<_>>()
                );
                assert!(exit.tail.join("\n").contains(STAND_IN_OUTPUT.trim_end()));
                assert!(exit.tail.join("\n").contains(STAND_IN_ERRORS.trim_end()));
            }
        }

        #[test]
        fn a_clean_long_exit_is_expected() {
            let case = Case::new(Duration::from_millis(150), 0);
            lock(&case.session.game).set_quick_exit(Duration::from_millis(50));
            case.launch();
            let exit = case.wait(1).exit.unwrap();
            assert_eq!(exit.code, Some(0));
            assert!(exit.duration_ms >= 50);
            assert!(!exit.unexpected);
            assert!(exit.error.is_none());
        }

        #[test]
        fn play_while_a_job_runs_is_refused() {
            let case = Case::new(Duration::ZERO, 0);
            let (release, held) = mpsc::sync_channel(1);
            case.session
                .jobs
                .start(
                    JobStart {
                        kind: JobKind::Recover,
                        phases: recovery_phases(),
                        progress: ProgressScope::Phase,
                        work: Box::new(move |_| {
                            let _ = held.recv_timeout(WAIT);
                            JobEnd {
                                outcome: Outcome::Succeeded,
                                changes: ChangesView::None,
                                result: None,
                                error: None,
                            }
                        }),
                    },
                    Arc::new(Heard::default()),
                    case.session.shared.log.clone(),
                )
                .unwrap();
            let result = case
                .session
                .game_launch(&case.fixture.root, case.ended.clone());
            release.send(()).unwrap();
            assert!(case.session.wait_idle(WAIT));
            assert_eq!(result.unwrap_err().rule, "jobRunning");
            assert!(!case.record.exists());
            assert_eq!(case.session.game_status(), GameState::default());
        }

        #[test]
        fn the_game_gets_the_start_up_environment() {
            let mut captured: Vec<_> = std::env::vars_os()
                .filter(|(key, _)| !key.eq_ignore_ascii_case("PATH"))
                .collect();
            captured.push(("GDL_SESSION_SNAPSHOT".into(), "captured value".into()));
            let case = Case::with_environment(Duration::ZERO, 0, captured.clone());
            let snapshot = case.session.environment.clone();
            // Change the caller's environment after capture without mutating this test process.
            captured.push(("GDL_AFTER_SNAPSHOT".into(), "later value".into()));
            assert!(std::env::var_os("PATH").is_some());
            case.launch();
            case.wait(1);
            let record = StandInRecord::read(&case.record).unwrap();
            let mut expected: std::collections::BTreeMap<_, _> = snapshot
                .iter()
                .map(|(name, value)| {
                    (
                        name.to_string_lossy().into_owned(),
                        value.to_string_lossy().into_owned(),
                    )
                })
                .collect();
            // With the marker every start of the game carries.
            expected.insert(
                gdl_install::STARTED_BY_LAUNCHER.to_owned(),
                case.session.shared.running.to_string(),
            );
            assert_eq!(record.variables, expected);
            assert_eq!(record.variables["GDL_SESSION_SNAPSHOT"], "captured value");
            assert!(!record.variables.contains_key("GDL_AFTER_SNAPSHOT"));
            assert!(
                !record
                    .variables
                    .keys()
                    .any(|name| name.eq_ignore_ascii_case("PATH"))
            );
            assert!(
                captured
                    .iter()
                    .any(|(name, _)| name == "GDL_AFTER_SNAPSHOT")
            );
        }

        #[test]
        fn simultaneous_play_returns_the_same_running_game() {
            let mut case = Case::held();
            let states = std::thread::scope(|scope| {
                let a = scope.spawn(|| case.launch());
                let b = scope.spawn(|| case.launch());
                (a.join().unwrap(), b.join().unwrap())
            });
            assert_eq!(states.0, states.1);
            assert_eq!(case.session.game_status(), states.0);
            case.release();
            assert_eq!(case.wait(1).exit.as_ref().unwrap().code, Some(0));
            assert_eq!(lock(&case.ended.states).len(), 1);
        }

        #[test]
        fn invalid_or_ungiven_paths_and_missing_games_start_nothing() {
            let case = Case::new(Duration::ZERO, 0);
            for folder in ["relative", "", r"\\?\C:\game"] {
                assert_eq!(
                    case.session
                        .game_launch(Path::new(folder), case.ended.clone())
                        .unwrap_err()
                        .rule,
                    "pathRefused"
                );
                assert_eq!(
                    case.session.game_log(Path::new(folder)).unwrap_err().rule,
                    "pathRefused"
                );
            }
            let other = installed(&case.dir.path().join("not-given"));
            assert_eq!(
                case.session
                    .game_launch(&other.root, case.ended.clone())
                    .unwrap_err()
                    .rule,
                "pathNotGiven"
            );
            let executable = case.fixture.root.join(platform().executable());
            fs::remove_file(&executable).unwrap();
            let error = case
                .session
                .game_launch(&case.fixture.root, case.ended.clone())
                .unwrap_err();
            assert_eq!(error.code, "game.missing");
            assert_eq!(error.rule, "gameMissing");
            assert!(!case.record.exists());
            assert_eq!(case.session.game_status(), GameState::default());
            assert!(lock(&case.ended.states).is_empty());
        }

        #[test]
        fn play_keeps_a_newer_receipts_installation_unchanged() {
            let case = Case::new(Duration::ZERO, 0);
            // Open already placed the launcher log here; Play must stop writing it as well.
            fs::write(
                case.fixture.root.join(STATE_DIR).join(RECEIPT_FILE),
                serde_json::to_vec(&json!({"schema": 2, "minLauncher": MIN_LAUNCHER})).unwrap(),
            )
            .unwrap();
            let before = snapshot(&case.fixture.root).unwrap();
            let running = case.launch();
            let ended = case.wait(1);
            assert_eq!(running.log, None);
            assert_eq!(ended.exit.unwrap().tail, Vec::<String>::new());
            assert_eq!(
                case.session.game_log(&case.fixture.root).unwrap_err().rule,
                "noGameLog"
            );
            assert_eq!(snapshot(&case.fixture.root).unwrap(), before);
            assert!(case.record.exists());
        }
    }

    #[cfg(feature = "test-hooks")]
    mod expansions {
        use super::*;
        use crate::expansion_cards::CardAction;
        use crate::view::input::TreeNameView;
        use gdl_fixtures::{DiscSet, Edc, expansion_rom};
        use gdl_install::expansions::{
            self as library, EXPANSION_RECEIPT, EXTRACTED, EXTRACTED_OFF, TreeName,
        };

        fn dump(root: &Path, expansion: ExpansionId) -> PathBuf {
            fs::create_dir_all(root).unwrap();
            match expansion {
                ExpansionId::N64 => {
                    let path = root.join("synthetic.z64");
                    fs::write(&path, expansion_rom().bytes).unwrap();
                    path
                }
                ExpansionId::Dreamcast => DiscSet::full(Edc::Computed)
                    .with_audio_files()
                    .write(root)
                    .unwrap(),
            }
        }

        fn done(events: &[JobEvent], expected: ChangesView) -> &JobResult {
            match events.last().unwrap() {
                JobEvent::Finished {
                    outcome: Outcome::Succeeded,
                    changes,
                    result: Some(result),
                    error: None,
                    ..
                } => {
                    assert_eq!(*changes, expected);
                    result
                }
                other => panic!("{other:?}"),
            }
        }

        fn changed(
            session: &Session,
            folder: &Path,
            expansion: ExpansionId,
            request: ChangeRequestView,
        ) -> Vec<JobEvent> {
            let plan = session
                .plan_expansion_change(folder, expansion, request)
                .unwrap();
            let events = run(session, &plan.plan_id);
            let mut previous = 0;
            for event in &events {
                if let JobEvent::Phase {
                    id,
                    unit,
                    cancellable,
                    ..
                } = event
                {
                    let index = plan
                        .phases
                        .iter()
                        .position(|phase| phase.id == *id)
                        .unwrap();
                    assert!(index >= previous, "{events:?}");
                    let phase = &plan.phases[index];
                    assert_eq!((*unit, *cancellable), (phase.unit, phase.cancellable));
                    previous = index;
                }
            }
            let ids: Vec<_> = events
                .iter()
                .filter_map(|event| match event {
                    JobEvent::Phase { id, .. } => Some(*id),
                    _ => None,
                })
                .collect();
            let expected: &[&str] = match request {
                ChangeRequestView::Check { .. } => &["checkInstalled", "verify"],
                _ if plan.nothing_to_do => &["checkInstalled"],
                ChangeRequestView::Remove => &["checkInstalled", "remove", "cleanup"],
                ChangeRequestView::Keep { .. } => {
                    &["checkInstalled", "verify", "remove", "cleanup"]
                }
                ChangeRequestView::Enable { .. } => &["checkInstalled", "toggle"],
                ChangeRequestView::Forget => &["checkInstalled", "forget"],
                ChangeRequestView::Adopt => &["checkInstalled", "verify", "adopt"],
            };
            assert_eq!(ids, expected);
            events
        }

        fn add(session: &Session, folder: &Path, expansion: ExpansionId, source: &Path) {
            session.given(folder);
            let plan = session.plan_expansion(folder, expansion, source).unwrap();
            assert_eq!(plan.change, "add");
            let events = run(session, &plan.plan_id);
            assert!(matches!(
                done(&events, ChangesView::Committed),
                JobResult::ExpansionInstalled { change: "add", .. }
            ));
            let ids: Vec<_> = events
                .iter()
                .filter_map(|event| match event {
                    JobEvent::Phase { id, .. } => Some(*id),
                    _ => None,
                })
                .collect();
            let read = match expansion {
                ExpansionId::N64 => "readCartridge",
                ExpansionId::Dreamcast => "readDisc",
            };
            assert_eq!(
                ids,
                [
                    "checkInstalled",
                    read,
                    "unpack",
                    "check",
                    "publish",
                    "cleanup"
                ]
            );
            assert_eq!(
                session
                    .start(&plan.plan_id, Arc::new(Heard::default()))
                    .unwrap_err()
                    .rule,
                "planUnknown"
            );
        }

        #[test]
        fn both_sources_install_repair_off_check_forget_and_remove() {
            for expansion in [ExpansionId::N64, ExpansionId::Dreamcast] {
                let dir = tempfile::tempdir().unwrap();
                let fixture = installed(&dir.path().join("game"));
                let session = session(dir.path(), &fixture.root);
                let source = dump(&dir.path().join("dump"), expansion);
                add(&session, &fixture.root, expansion, &source);
                let cards = session.expansions_status(&fixture.root).unwrap();
                assert_eq!(
                    cards.map(|card| card.expansion),
                    [ExpansionId::N64, ExpansionId::Dreamcast]
                );
                let events = changed(
                    &session,
                    &fixture.root,
                    expansion,
                    ChangeRequestView::Enable { enabled: false },
                );
                assert!(
                    matches!(done(&events, ChangesView::Committed), JobResult::ExpansionSwitched { tree: TreeNameView::Off, renamed: true, card, .. } if card.state == "off")
                );
                let events = changed(
                    &session,
                    &fixture.root,
                    expansion,
                    ChangeRequestView::Enable { enabled: false },
                );
                assert!(matches!(
                    done(&events, ChangesView::None),
                    JobResult::ExpansionSwitched { renamed: false, .. }
                ));
                let repair = session
                    .plan_expansion(&fixture.root, expansion, &source)
                    .unwrap();
                assert_eq!(repair.change, "repair");
                assert_eq!(repair.tree, TreeNameView::Off);
                let events = run(&session, &repair.plan_id);
                assert!(matches!(
                    done(&events, ChangesView::Committed),
                    JobResult::ExpansionInstalled {
                        change: "repair",
                        tree: TreeNameView::Off,
                        ..
                    }
                ));
                let events = changed(
                    &session,
                    &fixture.root,
                    expansion,
                    ChangeRequestView::Check { tree: None },
                );
                assert!(
                    matches!(done(&events, ChangesView::Committed), JobResult::ExpansionChecked { checked, .. } if checked.intact && checked.recorded)
                );
                let stale = session
                    .plan_expansion_change(&fixture.root, expansion, ChangeRequestView::Forget)
                    .unwrap();
                assert!(!stale.nothing_to_do);
                let events = changed(
                    &session,
                    &fixture.root,
                    expansion,
                    ChangeRequestView::Forget,
                );
                assert!(
                    matches!(done(&events, ChangesView::Committed), JobResult::ExpansionRecorded { card, .. } if !card.receipt.as_ref().unwrap().remembers_dump)
                );
                let events = run(&session, &stale.plan_id);
                done(&events, ChangesView::None);
                let name = Expansion::from(expansion).as_str();
                fs::write(fixture.root.join(name).join("player-note.txt"), b"kept").unwrap();
                let events = changed(
                    &session,
                    &fixture.root,
                    expansion,
                    ChangeRequestView::Remove,
                );
                assert!(
                    matches!(done(&events, ChangesView::Committed), JobResult::ExpansionRemoved { kept, card, .. } if kept == &["player-note.txt"] && card.state == "absent")
                );
                assert_eq!(
                    fs::read(fixture.root.join(name).join("player-note.txt")).unwrap(),
                    b"kept"
                );
                let entry = session
                    .shared
                    .prefs
                    .read()
                    .installations
                    .into_iter()
                    .find(|entry| entry.path == shown(&fixture.root))
                    .unwrap();
                assert!(entry.last_used.is_some());
            }
        }

        #[test]
        fn a_foreign_tree_is_found_checked_and_adopted() {
            let dir = tempfile::tempdir().unwrap();
            let fixture = installed(&dir.path().join("game"));
            let session = session(dir.path(), &fixture.root);
            let source = dump(&dir.path().join("dump"), ExpansionId::N64);
            add(&session, &fixture.root, ExpansionId::N64, &source);
            let folder = fixture.root.join("n64");
            fs::remove_file(folder.join(EXPANSION_RECEIPT)).unwrap();
            let before = snapshot(&folder).unwrap();
            let [card, _] = session.expansions_status(&fixture.root).unwrap();
            assert_eq!(card.state, "foreign");
            assert_eq!(
                card.actions,
                [CardAction::Adopt, CardAction::Replace, CardAction::Leave]
            );
            let events = changed(
                &session,
                &fixture.root,
                ExpansionId::N64,
                ChangeRequestView::Check { tree: None },
            );
            assert!(
                matches!(done(&events, ChangesView::None), JobResult::ExpansionChecked { checked, .. } if checked.intact && !checked.recorded)
            );
            assert_eq!(snapshot(&folder).unwrap(), before);
            let events = changed(
                &session,
                &fixture.root,
                ExpansionId::N64,
                ChangeRequestView::Adopt,
            );
            assert!(
                matches!(done(&events, ChangesView::Committed), JobResult::ExpansionRecorded { card, .. } if card.state == "on" && !card.receipt.as_ref().unwrap().remembers_dump)
            );
        }

        #[test]
        fn a_foreign_tree_can_be_replaced_and_a_conflict_keeps_only_the_chosen_tree() {
            let dir = tempfile::tempdir().unwrap();
            let fixture = installed(&dir.path().join("game"));
            let session = session(dir.path(), &fixture.root);
            session.given(&fixture.root);
            let source = dump(&dir.path().join("dump"), ExpansionId::N64);
            let folder = fixture.root.join("n64");
            fs::create_dir_all(folder.join(EXTRACTED)).unwrap();
            fs::write(folder.join(EXTRACTED).join("foreign.txt"), b"replace").unwrap();
            let plan = session
                .plan_expansion(&fixture.root, ExpansionId::N64, &source)
                .unwrap();
            assert_eq!(plan.change, "replace");
            let events = run(&session, &plan.plan_id);
            assert!(matches!(
                done(&events, ChangesView::Committed),
                JobResult::ExpansionInstalled {
                    change: "replace",
                    ..
                }
            ));
            fs::create_dir(folder.join(EXTRACTED_OFF)).unwrap();
            fs::write(folder.join(EXTRACTED_OFF).join("other.txt"), b"other").unwrap();
            let [card, _] = session.expansions_status(&fixture.root).unwrap();
            assert_eq!(card.state, "conflict");
            let sizes = card.sizes.unwrap();
            assert!(sizes.on.unwrap().bytes > 0);
            assert_eq!(sizes.off.unwrap().bytes, 5);
            let events = changed(
                &session,
                &fixture.root,
                ExpansionId::N64,
                ChangeRequestView::Keep {
                    tree: TreeNameView::On,
                },
            );
            assert!(
                matches!(done(&events, ChangesView::Committed), JobResult::ExpansionRemoved { retired, checked: Some(checked), .. } if retired == &[EXTRACTED_OFF] && checked.recorded && checked.intact)
            );
            assert!(!folder.join(EXTRACTED_OFF).exists());
            let events = changed(
                &session,
                &fixture.root,
                ExpansionId::N64,
                ChangeRequestView::Keep {
                    tree: TreeNameView::On,
                },
            );
            done(&events, ChangesView::None);
        }

        #[test]
        fn plans_name_their_folder_and_workers_refuse_a_tree_that_arrives_later() {
            let dir = tempfile::tempdir().unwrap();
            let first = installed(&dir.path().join("first"));
            let second = installed(&dir.path().join("second"));
            let session = session(dir.path(), &first.root);
            session.given(&second.root);
            let source = dump(&dir.path().join("dump"), ExpansionId::N64);
            let plan = session
                .plan_expansion(&second.root, ExpansionId::N64, &source)
                .unwrap();
            let planted = second.root.join("n64").join(EXTRACTED);
            fs::create_dir_all(&planted).unwrap();
            fs::write(planted.join("keep.txt"), b"keep").unwrap();
            let events = run(&session, &plan.plan_id);
            assert!(
                matches!(events.last(), Some(JobEvent::Finished { outcome: Outcome::Failed, changes: ChangesView::None, error: Some(error), .. }) if error.rule == "present")
            );
            assert!(!first.root.join("n64").exists());
            assert_eq!(fs::read(planted.join("keep.txt")).unwrap(), b"keep");
        }

        #[test]
        fn a_switch_returns_the_status_it_read_under_its_lock() {
            let dir = tempfile::tempdir().unwrap();
            let fixture = installed(&dir.path().join("game"));
            let session = session(dir.path(), &fixture.root);
            let source = dump(&dir.path().join("dump"), ExpansionId::N64);
            add(&session, &fixture.root, ExpansionId::N64, &source);
            let switched = library::set_enabled(
                &fixture.root,
                Expansion::N64,
                false,
                &session.shared.running,
                &Job {
                    cancel: &Cancel::default(),
                    progress: &NoProgress,
                },
            )
            .unwrap();
            fs::rename(
                fixture.root.join("n64").join(EXTRACTED_OFF),
                fixture.root.join("n64").join(EXTRACTED),
            )
            .unwrap();
            assert_eq!(
                session.expansions_status(&fixture.root).unwrap()[0].state,
                "on"
            );
            let end = session.shared.finish_expansion(
                &fixture.root,
                Expansion::N64,
                Ok(ExpansionOutcome::Switched(switched)),
            );
            assert!(
                matches!(end.result, Some(JobResult::ExpansionSwitched { card, .. }) if card.state == "off")
            );
        }

        #[test]
        fn a_newer_receipt_makes_the_card_read_only_and_the_worker_refuses_it() {
            let dir = tempfile::tempdir().unwrap();
            let fixture = installed(&dir.path().join("game"));
            let session = session(dir.path(), &fixture.root);
            let source = dump(&dir.path().join("dump"), ExpansionId::N64);
            add(&session, &fixture.root, ExpansionId::N64, &source);
            let plan = session
                .plan_expansion_change(&fixture.root, ExpansionId::N64, ChangeRequestView::Remove)
                .unwrap();
            let receipt = fixture.root.join("n64").join(EXPANSION_RECEIPT);
            let mut value: Value = serde_json::from_slice(&fs::read(&receipt).unwrap()).unwrap();
            value["minLauncher"] = json!("99.0.0");
            fs::write(&receipt, pretty_json(&value)).unwrap();
            let before = snapshot(&fixture.root.join("n64")).unwrap();
            let [card, _] = session.expansions_status(&fixture.root).unwrap();
            assert_eq!(card.state, "newer");
            assert!(card.actions.iter().all(|action| matches!(
                action,
                CardAction::OpenInstalledLauncher | CardAction::UpdateLauncher
            )));
            let events = run(&session, &plan.plan_id);
            assert!(
                matches!(events.last(), Some(JobEvent::Finished { outcome: Outcome::Failed, changes: ChangesView::None, error: Some(error), .. }) if error.rule == "newerReceipt")
            );
            assert_eq!(snapshot(&fixture.root.join("n64")).unwrap(), before);
        }

        #[test]
        fn an_expansion_waiting_for_the_lock_can_cancel_without_changing_its_tree() {
            let dir = tempfile::tempdir().unwrap();
            let fixture = installed(&dir.path().join("game"));
            let session = session(dir.path(), &fixture.root);
            let source = dump(&dir.path().join("dump"), ExpansionId::N64);
            add(&session, &fixture.root, ExpansionId::N64, &source);
            let plan = session
                .plan_expansion_change(&fixture.root, ExpansionId::N64, ChangeRequestView::Remove)
                .unwrap();
            let before = snapshot(&fixture.root.join("n64")).unwrap();
            let folder_lock = InstallFolder::at(&fixture.root).unwrap().lock().unwrap();
            let heard = Arc::new(Heard::default());
            let id = session.start(&plan.plan_id, heard.clone()).unwrap();
            let held = heard.held();
            let cancelled = session.cancel(&id);
            drop(folder_lock);
            assert!(session.wait_idle(WAIT));
            assert!(held);
            assert!(cancelled.unwrap());
            assert!(matches!(
                heard.events().last(),
                Some(JobEvent::Finished {
                    outcome: Outcome::Cancelled,
                    changes: ChangesView::None,
                    error: None,
                    ..
                })
            ));
            assert_eq!(snapshot(&fixture.root.join("n64")).unwrap(), before);
        }

        #[test]
        fn a_failed_keep_keeps_its_recorded_check_and_notices_beside_the_error() {
            let dir = tempfile::tempdir().unwrap();
            let fixture = installed(&dir.path().join("game"));
            let session = session(dir.path(), &fixture.root);
            let source = dump(&dir.path().join("dump"), ExpansionId::N64);
            add(&session, &fixture.root, ExpansionId::N64, &source);
            let mut checked = library::check(
                &fixture.root,
                Expansion::N64,
                Some(TreeName::On),
                &session.shared.running,
                &Job {
                    cancel: &Cancel::default(),
                    progress: &NoProgress,
                },
            )
            .unwrap();
            checked.notices.push(library::ExpansionNotice::CleanupLeft {
                detail: "synthetic cleanup refusal".into(),
            });
            let end = session.shared.finish_expansion(
                &fixture.root,
                Expansion::N64,
                Err(ExpansionFailure {
                    error: library::ExpansionError::Taken {
                        path: fixture.root.join("n64").join(EXTRACTED_OFF),
                    },
                    changes: gdl_install::Changes::RolledBack,
                    checked: Some(Box::new(checked)),
                }),
            );
            assert_eq!(end.outcome, Outcome::Failed);
            assert_eq!(end.changes, ChangesView::RolledBack);
            assert_eq!(end.error.unwrap().changes, Some(ChangesView::RolledBack));
            assert!(
                matches!(end.result, Some(JobResult::ExpansionChecked { checked, notices, .. }) if checked.recorded && notices.len() == 1 && notices[0].rule == "cleanupLeft")
            );
        }

        #[test]
        fn the_expansions_switch_changes_only_what_is_shown() {
            let dir = tempfile::tempdir().unwrap();
            let fixture = installed(&dir.path().join("game"));
            let hidden = Session::new(
                env(&dir.path().join("hidden")),
                &WindowArgs {
                    directory: Some(fixture.root.clone()),
                    expansions: Some(false),
                    ..WindowArgs::default()
                },
                StartHint::None,
            );
            let visible = Session::new(
                env(&dir.path().join("visible")),
                &WindowArgs {
                    directory: Some(fixture.root.clone()),
                    expansions: Some(true),
                    ..WindowArgs::default()
                },
                StartHint::None,
            );
            let mut hidden_view = serde_json::to_value(hidden.open().unwrap()).unwrap();
            let visible_view = serde_json::to_value(visible.open().unwrap()).unwrap();
            assert_eq!(hidden_view["expansionsShown"], false);
            assert_eq!(hidden_view["prefs"]["showExpansions"], false);
            assert_eq!(visible_view["prefs"]["showExpansions"], true);
            hidden_view["expansionsShown"] = json!(true);
            hidden_view["prefs"]["showExpansions"] = json!(true);
            assert_eq!(hidden_view, visible_view);
            assert_eq!(visible.shared.prefs.read().show_expansions, Some(true));
            assert_eq!(
                hidden.expansions_status(&fixture.root).unwrap(),
                visible.expansions_status(&fixture.root).unwrap()
            );
            let source = dump(&dir.path().join("dump"), ExpansionId::N64);
            let mut a = hidden
                .plan_expansion(&fixture.root, ExpansionId::N64, &source)
                .unwrap();
            let b = visible
                .plan_expansion(&fixture.root, ExpansionId::N64, &source)
                .unwrap();
            let id = a.plan_id.clone();
            a.plan_id.clone_from(&b.plan_id);
            // Other tests and applications can allocate space between these two measurements.
            assert!(a.available_bytes >= a.needed_bytes);
            assert!(b.available_bytes >= b.needed_bytes);
            a.available_bytes = b.available_bytes;
            assert_eq!(a, b);
            let events = run(&hidden, &id);
            done(&events, ChangesView::Committed);
            let mut a = hidden
                .plan_expansion_change(
                    &fixture.root,
                    ExpansionId::N64,
                    ChangeRequestView::Enable { enabled: false },
                )
                .unwrap();
            let b = visible
                .plan_expansion_change(
                    &fixture.root,
                    ExpansionId::N64,
                    ChangeRequestView::Enable { enabled: false },
                )
                .unwrap();
            a.plan_id.clone_from(&b.plan_id);
            assert_eq!(a, b);
        }
    }

    #[cfg(feature = "test-hooks")]
    mod update_jobs {
        use super::*;
        use gdl_fixtures::LoopbackServer;
        use gdl_install::{Changes, FileChanges, RetiredCopy, Updated};
        use gdl_media::Sha256Digest;
        use gdl_release::{Asset, REPOSITORY, Release, checksums_asset, launcher_asset};

        const NEWER: &str = "1.0.1";

        fn nothing() -> Recovered {
            Recovered {
                install: RecoveryOutcome::Nothing,
                update: UpdateRecovery::Nothing,
                n64: ExpansionRecovery::Nothing,
                dreamcast: ExpansionRecovery::Nothing,
                swept: Vec::new(),
                left: Vec::new(),
            }
        }

        /// The session owns scheduling and reporting; this operation keeps publication synthetic
        /// so these tests cannot run the game's probe or notify the desktop shell.
        fn complete(
            request: UpdateRequest<'_>,
            job: &Job<'_>,
        ) -> Result<UpdateOutcome, UpdateFailure> {
            let release = matches!(request.source, UpdateSource::Release { .. });
            let source = match request.source {
                UpdateSource::Bundled(sections) => PlanSource::Bundled(sections),
                UpdateSource::Offered { sections, version } => {
                    PlanSource::Offered { sections, version }
                }
                UpdateSource::Release { release, .. } => PlanSource::Release(release),
            };
            let plan = gdl_install::plan_update(request.root, request.running, source).map_err(
                |error| UpdateFailure {
                    error,
                    changes: Changes::None,
                    recovered: None,
                },
            )?;
            job.progress.phase(gdl_install::CHECK_INSTALLED);
            if plan.to <= plan.from {
                return Ok(UpdateOutcome::AlreadyCurrent {
                    version: plan.from,
                    recovered: nothing(),
                });
            }
            if release {
                job.progress.phase(gdl_install::DOWNLOAD);
                job.progress.advance(1, 1, None);
            }
            for (phase, bytes) in [
                (gdl_install::VERIFY_DOWNLOAD, true),
                (gdl_install::STAGE, true),
                (gdl_install::CHECK_GAME, false),
                (gdl_install::SWAP, false),
                (gdl_install::CLEANUP, false),
            ] {
                job.progress.phase(phase);
                if bytes {
                    job.progress.advance(1, 1, None);
                }
            }
            let folder = InstallFolder::at(request.root).unwrap();
            let receipt = folder.installed(request.running).unwrap().receipt.unwrap();
            Ok(UpdateOutcome::Updated(Box::new(Updated {
                folder,
                from: plan.from,
                to: plan.to,
                receipt,
                changes: plan.changes.unwrap_or(FileChanges {
                    added: vec![],
                    replaced: vec![],
                    removed: vec![],
                    unchanged: 0,
                }),
                recovered: nothing(),
                retired: RetiredCopy::Left {
                    name: retired(VERSION),
                },
                probed: Probed::NotStaged,
                notices: vec![gdl_install::UpdateNotice::CleanupLeft {
                    detail: "synthetic retained copy".into(),
                }],
            })))
        }

        /// These locations are cache metadata only: the synthetic operation never downloads them.
        fn newer_release() -> Release {
            let version = Version::parse(NEWER).unwrap();
            let asset = |name: String| Asset {
                url: format!("https://github.com/{REPOSITORY}/releases/download/v{NEWER}/{name}"),
                name,
                size: 32,
                sha256: Sha256Digest::of(b"synthetic release asset"),
            };
            Release {
                version: version.clone(),
                tag: format!("v{NEWER}"),
                platform: platform(),
                launcher: asset(launcher_asset(&version, platform())),
                checksums: asset(checksums_asset(&version, platform())),
                signature: None,
                notes: None,
                published: None,
            }
        }

        fn prepared(root: &Path, folder: &Path, installed_copy: bool) -> Session {
            let mut inputs = env(root);
            let server = LoopbackServer::start().unwrap();
            inputs.feed = FeedConfig::loopback(&server.base(), VERSION).unwrap();
            drop(server);
            let (file, answer) = if installed_copy {
                let launcher = launcher_bytes(VERSION);
                InstallFixture::write_with(
                    folder,
                    runtime(VERSION),
                    FixtureParts {
                        launcher: Some(&launcher),
                        ..FixtureParts::default()
                    },
                )
                .unwrap();
                (
                    folder.join(gdl_install::installed_launcher_name(platform())),
                    Answer::Available {
                        release: Box::new(newer_release()),
                    },
                )
            } else {
                installed(folder);
                let file = root.join("downloaded-launcher");
                fs::write(&file, launcher_bytes(NEWER)).unwrap();
                inputs.running = Version::parse(NEWER).unwrap();
                (file, Answer::UpToDate)
            };
            inputs.own = Sections::of_path(&file);
            inputs.own_path = Some(file);
            let mut session = Session::new(inputs, &WindowArgs::default(), StartHint::None);
            let shared = Arc::get_mut(&mut session.shared).unwrap();
            shared.updater = complete;
            let check = UpdateCheck::new(
                updating::seconds(now()),
                &shared.running,
                platform(),
                answer,
            );
            assert!(
                check
                    .fresh(updating::seconds(now()), &shared.running, platform())
                    .is_some()
            );
            *lock(&shared.check) = Some(check);
            session.given(folder);
            session
        }

        fn updated(events: &[JobEvent]) -> bool {
            match events.last().unwrap() {
                JobEvent::Finished {
                    outcome: Outcome::Succeeded,
                    result:
                        Some(JobResult::Updated {
                            from,
                            to,
                            notices,
                            hand_over,
                            ..
                        }),
                    error: None,
                    ..
                } => {
                    assert_eq!(from, VERSION);
                    assert_eq!(to, NEWER);
                    assert_eq!(notices.len(), 1);
                    *hand_over
                }
                other => panic!("update failed: {other:?}"),
            }
        }

        #[test]
        fn an_update_of_the_installed_copy_hands_over() {
            for inside in [false, true] {
                let dir = tempfile::tempdir().unwrap();
                let folder = dir.path().join("install");
                let session = prepared(dir.path(), &folder, inside);
                let plan = session.plan_update(&folder, UpdateFrom::Auto).unwrap();
                assert_eq!(
                    matches!(
                        plan.source,
                        crate::view::update::UpdatePlanSource::Release { .. }
                    ),
                    inside
                );
                let events = run(&session, &plan.plan_id);
                assert_eq!(updated(&events), inside);
                let phases: Vec<_> = events
                    .iter()
                    .filter_map(|event| match event {
                        JobEvent::Phase { id, .. } => Some(*id),
                        _ => None,
                    })
                    .collect();
                let expected: &[&str] = if inside {
                    &[
                        "checkInstalled",
                        "download",
                        "verifyDownload",
                        "stage",
                        "checkGame",
                        "swap",
                        "cleanup",
                    ]
                } else {
                    &[
                        "checkInstalled",
                        "verifyDownload",
                        "stage",
                        "checkGame",
                        "swap",
                        "cleanup",
                    ]
                };
                assert_eq!(phases, expected);
                assert!(
                    phases
                        .iter()
                        .all(|id| plan.phases.iter().any(|phase| phase.id == *id))
                );
                let mut phase = None;
                for event in &events {
                    match event {
                        JobEvent::Phase { id, .. } => phase = Some(*id),
                        JobEvent::Progress {
                            unit, done, total, ..
                        } => {
                            assert!(matches!(
                                phase,
                                Some("download" | "verifyDownload" | "stage")
                            ));
                            assert_eq!(*unit, crate::job::Unit::Bytes);
                            assert_eq!((*done, *total), (1, 1));
                        }
                        _ => {}
                    }
                }
                assert!(matches!(events[events.len() - 2], JobEvent::Notice { .. }));
                assert_eq!(
                    session
                        .start(&plan.plan_id, Arc::new(Heard::default()))
                        .unwrap_err()
                        .rule,
                    "planUnknown"
                );
            }
        }

        #[test]
        fn an_update_another_launcher_made_first_is_already_current() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            let session = prepared(dir.path(), &folder, false);
            let plan = session.plan_update(&folder, UpdateFrom::Auto).unwrap();
            let other =
                InstallFixture::write(&dir.path().join("other-update"), runtime(NEWER)).unwrap();
            for (name, _) in &other.runtime.files {
                fs::copy(other.root.join(name), folder.join(name)).unwrap();
            }
            fs::copy(
                other.root.join("build-info.json"),
                folder.join("build-info.json"),
            )
            .unwrap();
            fs::copy(
                other
                    .root
                    .join(gdl_install::installed_launcher_name(platform())),
                folder.join(gdl_install::installed_launcher_name(platform())),
            )
            .unwrap();
            fs::write(
                folder.join(STATE_DIR).join(RECEIPT_FILE),
                pretty_json(&other.receipt()),
            )
            .unwrap();
            let events = run(&session, &plan.plan_id);
            assert!(matches!(events.last(), Some(JobEvent::Finished {
                outcome: Outcome::Succeeded, changes: ChangesView::None,
                result: Some(JobResult::AlreadyCurrent { version, hand_over: false, .. }), ..
            }) if version == NEWER));
            let phases: Vec<_> = events
                .iter()
                .filter_map(|event| match event {
                    JobEvent::Phase { id, .. } => Some(*id),
                    _ => None,
                })
                .collect();
            assert_eq!(phases, ["checkInstalled"]);
            assert!(
                !events
                    .iter()
                    .any(|event| matches!(event, JobEvent::Progress { .. }))
            );
        }

        #[test]
        fn a_later_receipt_refuses_the_stored_update_before_work() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            let session = prepared(dir.path(), &folder, false);
            let plan = session.plan_update(&folder, UpdateFrom::Auto).unwrap();
            let path = folder.join(STATE_DIR).join(RECEIPT_FILE);
            let mut receipt: Value = serde_json::from_slice(&fs::read(&path).unwrap()).unwrap();
            receipt["minLauncher"] = json!("99.0.0");
            fs::write(&path, pretty_json(&receipt)).unwrap();
            let before = snapshot(&folder).unwrap();
            let events = run(&session, &plan.plan_id);
            assert!(
                matches!(events.last(), Some(JobEvent::Finished { outcome: Outcome::Failed, changes: ChangesView::None, error: Some(error), .. }) if error.rule == "newerLauncher")
            );
            assert_eq!(snapshot(&folder).unwrap(), before);
        }

        #[cfg(windows)]
        #[test]
        fn the_forwarded_newer_file_is_offered_and_updates() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            let session = prepared(dir.path(), &folder, true);
            let offered = dir.path().join("offered-launcher.exe");
            fs::write(&offered, launcher_bytes(NEWER)).unwrap();
            assert!(session.offer_launcher(&offered).is_some());
            let plan = session.plan_update(&folder, UpdateFrom::Offered).unwrap();
            assert!(
                matches!(&plan.source, crate::view::update::UpdatePlanSource::Offered { path, .. } if path == &shown(&offered))
            );
            let events = run(&session, &plan.plan_id);
            assert!(updated(&events));
            let phases: Vec<_> = events
                .iter()
                .filter_map(|event| match event {
                    JobEvent::Phase { id, .. } => Some(*id),
                    _ => None,
                })
                .collect();
            assert_eq!(
                phases,
                [
                    "checkInstalled",
                    "verifyDownload",
                    "stage",
                    "checkGame",
                    "swap",
                    "cleanup"
                ]
            );
            assert!(
                phases
                    .iter()
                    .all(|id| plan.phases.iter().any(|phase| phase.id == *id))
            );
        }

        #[cfg(windows)]
        #[test]
        fn a_changed_offered_file_is_refused_when_the_job_reopens_it() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            let session = prepared(dir.path(), &folder, true);
            let offered = dir.path().join("offered-launcher.exe");
            fs::write(&offered, launcher_bytes(NEWER)).unwrap();
            assert!(session.offer_launcher(&offered).is_some());
            let plan = session.plan_update(&folder, UpdateFrom::Offered).unwrap();
            fs::write(&offered, launcher_bytes("1.0.2")).unwrap();
            let before = snapshot(&folder).unwrap();
            let events = run(&session, &plan.plan_id);
            assert!(matches!(events.last(), Some(JobEvent::Finished {
                outcome: Outcome::Failed, changes: ChangesView::None,
                result: None, error: Some(error),
            }) if error.rule == "sourceMismatch"));
            assert_eq!(snapshot(&folder).unwrap(), before);
            assert!(
                !events
                    .iter()
                    .any(|event| matches!(event, JobEvent::Phase { .. }))
            );
        }

        #[cfg(windows)]
        #[test]
        fn an_offered_parent_replaced_by_a_link_is_refused_at_start() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            let session = prepared(dir.path(), &folder, true);
            let parent = dir.path().join("download");
            fs::create_dir(&parent).unwrap();
            let offered = parent.join("launcher.exe");
            fs::write(&offered, launcher_bytes(NEWER)).unwrap();
            assert!(session.offer_launcher(&offered).is_some());
            let plan = session.plan_update(&folder, UpdateFrom::Offered).unwrap();
            let moved = dir.path().join("moved-download");
            fs::rename(&parent, &moved).unwrap();
            link_folder(&parent, &moved).unwrap();
            let before = snapshot(&folder).unwrap();
            let target_before = snapshot(&moved).unwrap();
            let events = run(&session, &plan.plan_id);
            assert!(matches!(events.last(), Some(JobEvent::Finished {
                outcome: Outcome::Failed, changes: ChangesView::None,
                result: None, error: Some(error),
            }) if error.rule == "notOffered"));
            assert_eq!(snapshot(&folder).unwrap(), before);
            assert_eq!(snapshot(&moved).unwrap(), target_before);
        }

        fn restored() -> Recovered {
            Recovered {
                update: UpdateRecovery::RolledBack {
                    kept: Vec::new(),
                    launcher_restored: true,
                },
                n64: ExpansionRecovery::Refused {
                    refusal: gdl_install::expansions::ExpansionRefusal::Inconsistent,
                    detail: "synthetic expansion trees stand in both places".into(),
                },
                ..nothing()
            }
        }

        fn updated_after_recovery(
            request: UpdateRequest<'_>,
            job: &Job<'_>,
        ) -> Result<UpdateOutcome, UpdateFailure> {
            let outcome = complete(request, job)?;
            let UpdateOutcome::Updated(mut updated) = outcome else {
                panic!("the synthetic release must offer an update")
            };
            updated.recovered = restored();
            Ok(UpdateOutcome::Updated(updated))
        }

        fn current_after_recovery(
            _: UpdateRequest<'_>,
            _: &Job<'_>,
        ) -> Result<UpdateOutcome, UpdateFailure> {
            Ok(UpdateOutcome::AlreadyCurrent {
                version: Version::parse(VERSION).unwrap(),
                recovered: restored(),
            })
        }
        fn refused_after_recovery(
            _: UpdateRequest<'_>,
            _: &Job<'_>,
        ) -> Result<UpdateOutcome, UpdateFailure> {
            Err(UpdateFailure {
                error: UpdateError::NewerLauncher,
                changes: Changes::None,
                recovered: Some(Box::new(restored())),
            })
        }
        fn stopped_after_recovery(
            _: UpdateRequest<'_>,
            _: &Job<'_>,
        ) -> Result<UpdateOutcome, UpdateFailure> {
            Err(UpdateFailure {
                error: UpdateError::Cancelled,
                changes: Changes::None,
                recovered: Some(Box::new(restored())),
            })
        }
        fn kept_after_recovery(
            _: UpdateRequest<'_>,
            _: &Job<'_>,
        ) -> Result<UpdateOutcome, UpdateFailure> {
            Err(UpdateFailure {
                error: UpdateError::NewerLauncher,
                changes: Changes::Kept,
                recovered: Some(Box::new(restored())),
            })
        }
        fn rolled_back_after_recovery(
            _: UpdateRequest<'_>,
            _: &Job<'_>,
        ) -> Result<UpdateOutcome, UpdateFailure> {
            Err(UpdateFailure {
                error: UpdateError::Cancelled,
                changes: Changes::RolledBack,
                recovered: Some(Box::new(restored())),
            })
        }

        #[test]
        fn recovery_is_reported_even_when_the_update_stops_or_is_current() {
            for (updater, outcome, hands, changes) in [
                (
                    updated_after_recovery as Updater,
                    Outcome::Succeeded,
                    true,
                    ChangesView::Committed,
                ),
                (
                    current_after_recovery as Updater,
                    Outcome::Succeeded,
                    true,
                    ChangesView::Committed,
                ),
                (
                    refused_after_recovery,
                    Outcome::Failed,
                    true,
                    ChangesView::Committed,
                ),
                (
                    stopped_after_recovery,
                    Outcome::Cancelled,
                    true,
                    ChangesView::Committed,
                ),
                (
                    rolled_back_after_recovery,
                    Outcome::Cancelled,
                    true,
                    ChangesView::Committed,
                ),
                (
                    kept_after_recovery,
                    Outcome::Failed,
                    false,
                    ChangesView::Kept,
                ),
            ] {
                let dir = tempfile::tempdir().unwrap();
                let folder = dir.path().join("install");
                let mut session = prepared(dir.path(), &folder, true);
                Arc::get_mut(&mut session.shared).unwrap().updater = updater;
                let plan = session.plan_update(&folder, UpdateFrom::Auto).unwrap();
                inconsistent_expansion(&folder);
                let events = run(&session, &plan.plan_id);
                let JobEvent::Finished {
                    outcome: actual,
                    changes: actual_changes,
                    result: Some(result),
                    error,
                    ..
                } = events.last().unwrap()
                else {
                    panic!("missing result")
                };
                assert_eq!(*actual, outcome);
                assert_eq!(*actual_changes, changes);
                if outcome == Outcome::Cancelled {
                    assert!(error.is_none());
                }
                let hand_over = match result {
                    JobResult::Updated { hand_over, .. }
                    | JobResult::AlreadyCurrent { hand_over, .. }
                    | JobResult::Recovered { hand_over, .. } => *hand_over,
                    _ => panic!("wrong result"),
                };
                assert_eq!(hand_over, hands);
                let home = session.folder_open(&folder, Purpose::Installation).unwrap();
                assert_eq!(home.mode, Mode::Launch);
                assert_eq!(home.inspection.expansion_jobs, [Expansion::N64.as_str()]);
            }
        }
    }

    fn write_journal(root: &Path, name: &str, value: &Value) {
        let path = journal_path(root, name);
        fs::create_dir_all(path.parent().unwrap()).unwrap();
        fs::write(path, pretty_json(value)).unwrap();
    }

    fn unreadable_expansion(root: &Path) -> PathBuf {
        let name = gdl_install::expansions::N64_JOURNAL;
        write_journal(
            root,
            name,
            &json!({"schema": JOURNAL_SCHEMA, "minLauncher": MIN_LAUNCHER}),
        );
        journal_path(root, name)
    }

    /// A readable expansion journal cannot choose between its staged and published trees.
    fn inconsistent_expansion(root: &Path) -> (PathBuf, PathBuf) {
        use gdl_install::expansions::{
            EXPANSION_LAYOUT, EXPANSION_RECEIPT, EXPANSION_RECEIPT_SCHEMA, EXTRACTED, N64_JOURNAL,
            staging_prefix,
        };

        const RANDOM: &str = "AbC123xy";
        const WRITTEN_AT: &str = "2026-12-01T10:03:04Z";
        let staging = format!("{}{RANDOM}", staging_prefix(Expansion::N64));
        let stage = root.join(STATE_DIR).join(&staging);
        fs::create_dir_all(stage.join(EXTRACTED)).unwrap();
        fs::write(stage.join(EXTRACTED).join("new.bin"), b"staged tree").unwrap();
        let tree = root.join(Expansion::N64.as_str()).join(EXTRACTED);
        fs::create_dir_all(&tree).unwrap();
        fs::write(tree.join("other.bin"), b"another tree").unwrap();
        let manifests: BTreeMap<_, _> = Expansion::N64
            .manifests()
            .iter()
            .map(|name| (*name, "a".repeat(64)))
            .collect();
        let receipt = json!({
            "schema": EXPANSION_RECEIPT_SCHEMA, "minLauncher": MIN_LAUNCHER,
            "platform": Expansion::N64.as_str(), "layout": EXPANSION_LAYOUT,
            "source": null, "verified": "manifests", "manifests": manifests,
            "launcher": VERSION, "installed": WRITTEN_AT, "checked": WRITTEN_AT,
            "intact": true
        });
        fs::write(stage.join(EXPANSION_RECEIPT), pretty_json(&receipt)).unwrap();
        write_journal(
            root,
            N64_JOURNAL,
            &json!({
                "schema": JOURNAL_SCHEMA, "minLauncher": MIN_LAUNCHER,
                "phase": "swapping", "change": "install",
                "platform": Expansion::N64.as_str(), "staging": staging,
                "retire": [], "publish": [EXTRACTED, EXPANSION_RECEIPT],
                "madeFolder": true, "receipt": receipt
            }),
        );
        (journal_path(root, N64_JOURNAL), stage)
    }

    /// The fixture records cancellation before recovery, so the real rollback removes the roots
    /// and state folder without committing a receipt or notifying the desktop shell.
    fn staged_rollback(root: &Path) {
        let fixture = installed(root);
        let state = root.join(STATE_DIR);
        let stage = state.join(INSTALL_STAGE);
        fs::create_dir(&stage).unwrap();
        let mut roots: Vec<_> = fs::read_dir(root)
            .unwrap()
            .map(|entry| entry.unwrap().file_name().into_string().unwrap())
            .filter(|name| name != STATE_DIR)
            .collect();
        roots.sort();
        for name in &roots {
            fs::rename(root.join(name), stage.join(name)).unwrap();
        }
        fs::remove_file(state.join(RECEIPT_FILE)).unwrap();
        write_journal(
            root,
            INSTALL_JOURNAL,
            &json!({
                "schema": JOURNAL_SCHEMA, "minLauncher": MIN_LAUNCHER,
                "phase": InstallPhase::RollingBack, "madeFolders": 1,
                "staging": INSTALL_STAGE, "roots": roots, "published": [], "receipt": fixture.receipt(),
            }),
        );
    }

    fn retired(version: &str) -> String {
        format!(
            "retired-launcher-{version}-AbC123xy{}",
            if cfg!(windows) { ".exe" } else { "" }
        )
    }

    fn update_journal(fixture: &InstallFixture, phase: &str, from: &str, to: &str, receipt: Value) {
        write_journal(
            &fixture.root,
            UPDATE_JOURNAL,
            &json!({
                "schema": JOURNAL_SCHEMA, "minLauncher": MIN_LAUNCHER, "phase": phase,
                "from": from, "to": to, "staging": UPDATE_STAGE,
                "backup": [], "publish": [], "madeFolders": [],
                "launcher": gdl_install::installed_launcher_name(platform()),
                "retired": retired(from), "receipt": receipt,
            }),
        );
    }

    #[derive(Default)]
    struct Heard {
        events: Mutex<Vec<JobEvent>>,
        changed: Condvar,
    }

    impl JobSink for Heard {
        fn send(&self, event: &JobEvent) {
            lock(&self.events).push(event.clone());
            self.changed.notify_all();
        }
    }

    impl Heard {
        fn events(&self) -> Vec<JobEvent> {
            lock(&self.events).clone()
        }

        fn held(&self) -> bool {
            let events = lock(&self.events);
            let (events, _) = self
                .changed
                .wait_timeout_while(events, WAIT, |events| {
                    !events
                        .iter()
                        .any(|event| matches!(event, JobEvent::Hold { .. }))
                })
                .unwrap();
            events
                .iter()
                .any(|event| matches!(event, JobEvent::Hold { .. }))
        }
    }

    fn run(session: &Session, plan: &str) -> Vec<JobEvent> {
        let heard = Arc::new(Heard::default());
        session.start(plan, heard.clone()).unwrap();
        assert!(
            session.wait_idle(WAIT),
            "the synthetic recovery did not finish"
        );
        let events = heard.events();
        assert!(matches!(events.first(), Some(JobEvent::Started { .. })));
        assert!(matches!(events.last(), Some(JobEvent::Finished { .. })));
        events
    }

    fn recovered(events: &[JobEvent]) -> (&RecoveredView, bool) {
        match events.last().unwrap() {
            JobEvent::Finished {
                outcome: Outcome::Succeeded,
                result:
                    Some(JobResult::Recovered {
                        recovered,
                        hand_over,
                        ..
                    }),
                error: None,
                ..
            } => (recovered, *hand_over),
            other => panic!("recovery did not succeed: {other:?}"),
        }
    }

    fn logs(root: &Path) -> Vec<PathBuf> {
        match fs::read_dir(root) {
            Ok(entries) => entries.map(|entry| entry.unwrap().path()).collect(),
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => Vec::new(),
            Err(error) => panic!("{}: {error}", root.display()),
        }
    }

    fn launcher_bytes(version: &str) -> Vec<u8> {
        let mut bytes = if cfg!(windows) { tiny_pe() } else { tiny_elf() };
        append_sections(&mut bytes, &[(RUNTIME_SECTION, &runtime(version).zip())], 0);
        bytes
    }

    /// The planner seam supplies only synthetic destination facts, avoiding queries about this
    /// account's folders while exercising the session's real image and sections handling.
    fn planned(
        image: &mut GameCubeImage,
        _: &mut Sections<File>,
        folder: &Path,
        version: &str,
        trust: &DiscTrust,
    ) -> Result<InstallPlan, InstallError> {
        let destination_report = DestinationReport {
            path: folder.into(),
            exists: Some(false),
            nearest_existing: folder.parent().map(Path::to_path_buf),
            available_bytes: Some(1 << 30),
            root_utf16: None,
            probe: None,
            noexec: None,
            blockers: Vec::new(),
            warnings: Vec::new(),
            components: Vec::new(),
            onedrive_variables: Vec::new(),
            cloud_roots: Vec::new(),
        };
        Ok(InstallPlan {
            destination: folder.into(),
            launcher_version: version.into(),
            roots: Vec::new(),
            disc: DiscSummary {
                container: image.container(),
                revision: image.revision(),
                folders: 2,
                files: 2,
                bytes: image.files_len(),
            },
            runtime: RuntimeSummary {
                version: version.into(),
                commit: "test-commit".into(),
                platform: platform(),
                files: 1,
                bytes: 32,
            },
            launcher_bytes: 64,
            needed_bytes: 128,
            blockers: Vec::new(),
            warnings: Vec::new(),
            destination_report,
            disc_trust: trust.clone(),
        })
    }

    /// Publish a receipt through the fixture rather than launching a game probe or notifying the
    /// shell. The session still owns its plan, worker, events, preference record and log switch.
    fn install_fixture(
        plan: &InstallPlan,
        _: &mut GameCubeImage,
        _: &mut Sections<File>,
        record: &mut dyn FolderRecord,
        job: &Job<'_>,
    ) -> Result<Installed, InstallFailure> {
        record.pending(&plan.destination).unwrap();
        job.progress.phase(gdl_install::CHECK_DISC);
        job.progress.phase(gdl_install::PREPARE);
        job.progress.phase(gdl_install::GET_RUNTIME);
        job.progress.phase(gdl_install::COPY_DISC_FILES);
        #[cfg(windows)]
        job.progress.phase(gdl_install::PERSONALISE);
        job.progress.phase(gdl_install::COPY_LAUNCHER);
        job.progress.phase(gdl_install::CHECK_GAME);
        let fixture =
            InstallFixture::write(&plan.destination, runtime(&plan.launcher_version)).unwrap();
        job.progress.phase(gdl_install::PUBLISH);
        record.installed(&plan.destination).unwrap();
        Ok(Installed {
            folder: InstallFolder::at(&fixture.root).unwrap(),
            receipt: serde_json::from_value(fixture.receipt()).unwrap(),
            notices: Vec::new(),
        })
    }

    fn install_session(root: &Path, destination: &Path) -> (Session, PathBuf) {
        let source = root.join("synthetic.iso");
        fs::write(&source, synthetic_iso()).unwrap();
        let launcher = root.join("bundled-launcher");
        fs::write(&launcher, launcher_bytes(VERSION)).unwrap();
        let mut environment = env(root);
        environment.own = Sections::of_path(&launcher);
        environment.own_path = Some(launcher);
        let mut session = Session::new(
            environment,
            &WindowArgs {
                directory: Some(destination.into()),
                ..WindowArgs::default()
            },
            StartHint::None,
        );
        let shared = Arc::get_mut(&mut session.shared).unwrap();
        shared.planner = planned;
        shared.installer = install_fixture;
        (session, source)
    }

    #[test]
    fn session_is_send_and_sync() {
        fn check<T: Send + Sync>() {}
        check::<Session>();
    }

    #[test]
    fn startup_is_chosen_once_and_its_known_paths_are_given() {
        let dir = tempfile::tempdir().unwrap();
        let first = dir.path().join("first");
        let second = dir.path().join("second");
        installed(&first);
        installed(&second);
        let session = Session::new(
            env(dir.path()),
            &WindowArgs {
                expansions: Some(true),
                ..WindowArgs::default()
            },
            StartHint::GameStopped,
        );
        session
            .shared
            .prefs
            .update(|prefs| {
                prefs.installations = vec![
                    KnownInstallation {
                        path: shown(&first),
                        state: KnownState::Installed,
                        last_used: Some("2023-11-14T22:13:20Z".into()),
                        automatic_update_held: None,
                        other: Default::default(),
                    },
                    KnownInstallation {
                        path: shown(&second),
                        state: KnownState::Installed,
                        last_used: None,
                        automatic_update_held: None,
                        other: Default::default(),
                    },
                ]
            })
            .unwrap();
        let opened = session.open().unwrap();
        assert_eq!(opened.start.path, shown(&first));
        assert_eq!(opened.started_by, StartedBy::List);
        assert_eq!(opened.hint, "gameStopped");
        assert!(opened.expansions_shown && opened.prefs.show_expansions);
        assert!(session.check_given(&first).is_ok() && session.check_given(&second).is_ok());
        session
            .shared
            .prefs
            .update(|prefs| {
                prefs.installations.reverse();
                prefs.installations[0].last_used = Some("2099-01-01T00:00:00Z".into());
            })
            .unwrap();
        assert_eq!(session.open().unwrap().start.path, shown(&first));
        let saved: Value =
            serde_json::from_slice(&fs::read(dir.path().join("config").join(PREFS_FILE)).unwrap())
                .unwrap();
        assert_eq!(saved["showExpansions"], true);
    }

    #[test]
    fn reading_a_folder_never_grants_a_plan_and_bad_paths_are_refused_first() {
        let dir = tempfile::tempdir().unwrap();
        let folder = dir.path().join("install");
        installed(&folder);
        unreadable_expansion(&folder);
        let session = session(dir.path(), &dir.path().join("start"));
        assert_eq!(
            session
                .folder_open(&folder, Purpose::Installation)
                .unwrap()
                .mode,
            Mode::Recover
        );
        assert_eq!(
            session.plan_recover(&folder).unwrap_err().rule,
            "pathNotGiven"
        );
        assert_eq!(
            session
                .plan_install(&dir.path().join("missing.iso"), &folder)
                .unwrap_err()
                .rule,
            "pathNotGiven"
        );
        for path in [Path::new(""), Path::new("relative"), Path::new("/a\0b")] {
            assert_eq!(
                session
                    .folder_open(path, Purpose::Installation)
                    .unwrap_err()
                    .rule,
                "pathRefused"
            );
            assert_eq!(session.plan_recover(path).unwrap_err().rule, "pathRefused");
        }
        session.given(&folder);
        assert!(session.plan_recover(&folder).is_ok());
    }

    #[test]
    fn a_recovery_plan_keeps_the_folders_own_problem() {
        let dir = tempfile::tempdir().unwrap();
        let folder = dir.path().join("install");
        let fixture = installed(&folder);
        fixture.write_receipt(&json!({"broken": true})).unwrap();
        let session = session(dir.path(), &folder);
        let view = session.open().unwrap().start;
        assert_eq!(view.mode, Mode::Invalid);
        assert_eq!(
            session.plan_recover(&folder).unwrap_err(),
            view.problem.unwrap()
        );
        let empty = dir.path().join("empty");
        session.given(&empty);
        assert_eq!(
            session.plan_recover(&empty).unwrap_err().rule,
            "notRecoverable"
        );
    }

    #[test]
    fn unavailable_preferences_still_open_with_the_requested_ribbon() {
        let dir = tempfile::tempdir().unwrap();
        let config = dir.path().join("config");
        fs::write(&config, b"not a preferences folder").unwrap();
        let session = Session::new(
            env(dir.path()),
            &WindowArgs {
                expansions: Some(true),
                ..WindowArgs::default()
            },
            StartHint::None,
        );
        let opened = session.open().unwrap();
        assert_eq!(opened.start.mode, Mode::Install);
        assert_eq!(opened.started_by, StartedBy::Default);
        assert!(opened.prefs.show_expansions && opened.expansions_shown);
        assert_eq!(fs::read(config).unwrap(), b"not a preferences folder");
        assert!(!logs(&dir.path().join("local").join("logs")).is_empty());
    }

    #[test]
    fn the_startup_path_the_page_receives_is_given() {
        let dir = tempfile::tempdir().unwrap();
        let parent = dir.path().join("parent");
        fs::create_dir(&parent).unwrap();
        let folder = dir.path().join("install");
        installed(&folder);
        unreadable_expansion(&folder);
        let spelled = parent.join("..").join("install");
        let session = session(dir.path(), &spelled);
        let opened = session.open().unwrap();
        assert_eq!(opened.start.path, shown(&folder));
        let plan = session.plan_recover(Path::new(&opened.start.path)).unwrap();
        let events = run(&session, &plan.plan_id);
        assert!(recovered(&events).0.worth_telling);
        assert_eq!(session.open().unwrap().start.mode, Mode::Launch);
    }

    #[cfg(windows)]
    #[test]
    fn a_verbatim_known_path_does_not_grant_its_normal_spelling() {
        let dir = tempfile::tempdir().unwrap();
        let folder = dir.path().join("install");
        installed(&folder);
        unreadable_expansion(&folder);
        let verbatim = format!(r"\\?\{}", folder.display());
        let session = session(dir.path(), &dir.path().join("start"));
        session
            .shared
            .prefs
            .update(|prefs| {
                prefs.installations.push(KnownInstallation {
                    path: verbatim,
                    state: KnownState::Installed,
                    last_used: None,
                    automatic_update_held: None,
                    other: Default::default(),
                })
            })
            .unwrap();
        session.open().unwrap();
        assert_eq!(
            session.plan_recover(&folder).unwrap_err().rule,
            "pathNotGiven"
        );
        assert!(session.check_given(&folder).is_err());
    }

    #[test]
    fn folder_refreshes_preserve_the_open_installations_log_until_it_is_refused() {
        let dir = tempfile::tempdir().unwrap();
        let folder = dir.path().join("install");
        let fixture = installed(&folder);
        let other = dir.path().join("other");
        installed(&other);
        let other_before = snapshot(&other).unwrap();
        let session = session(dir.path(), &folder);
        assert_eq!(session.open().unwrap().start.mode, Mode::Launch);
        let beside = folder.join(STATE_DIR).join("logs");
        let local = dir.path().join("local").join("logs");
        let local_before = snapshot(&local).unwrap();
        assert_eq!(
            session
                .folder_open(&folder, Purpose::Installation)
                .unwrap()
                .mode,
            Mode::Launch
        );
        session.folder_open(&other, Purpose::Installation).unwrap();
        session
            .folder_open(&dir.path().join("missing"), Purpose::Installation)
            .unwrap();
        session
            .log()
            .line(Level::Info, "after the folder refreshes");
        assert_eq!(snapshot(&local).unwrap(), local_before);
        assert_eq!(snapshot(&other).unwrap(), other_before);
        assert!(session.check_given(&other).is_err());
        assert!(logs(&beside).iter().any(|path| {
            fs::read_to_string(path)
                .unwrap()
                .contains("after the folder refreshes")
        }));

        fixture
            .write_receipt(&json!({"schema": 2, "minLauncher": MIN_LAUNCHER}))
            .unwrap();
        let before = snapshot(&folder).unwrap();
        assert_eq!(
            session
                .folder_open(&folder, Purpose::Installation)
                .unwrap()
                .mode,
            Mode::Invalid
        );
        session
            .log()
            .line(Level::Info, "after the folder was refused");
        assert_eq!(snapshot(&folder).unwrap(), before);
        assert!(logs(&local).iter().any(|path| {
            fs::read_to_string(path)
                .unwrap()
                .contains("after the folder was refused")
        }));
    }

    #[test]
    fn reopening_during_a_job_keeps_logging_outside_the_installation() {
        use std::sync::mpsc;

        struct PauseStarted {
            ready: mpsc::SyncSender<()>,
            release: Mutex<mpsc::Receiver<()>>,
        }

        impl JobSink for PauseStarted {
            fn send(&self, event: &JobEvent) {
                if matches!(event, JobEvent::Started { .. }) {
                    self.ready.send(()).unwrap();
                    lock(&self.release).recv_timeout(WAIT).unwrap();
                }
            }
        }

        let dir = tempfile::tempdir().unwrap();
        let folder = dir.path().join("install");
        installed(&folder);
        let session = session(dir.path(), &folder);
        assert_eq!(session.open().unwrap().start.mode, Mode::Launch);
        session.log().line(Level::Info, "before the job");
        let before = snapshot(&folder).unwrap();
        let plan = lock(&session.plans).insert(StoredPlan::Recover {
            folder: folder.clone(),
        });
        let (ready, receive_ready) = mpsc::sync_channel(1);
        let (release, receive_release) = mpsc::sync_channel(1);
        session
            .start(
                plan.as_str(),
                Arc::new(PauseStarted {
                    ready,
                    release: Mutex::new(receive_release),
                }),
            )
            .unwrap();
        let assertions = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
            receive_ready.recv_timeout(WAIT).unwrap();
            assert_eq!(session.open().unwrap().start.mode, Mode::Launch);
            session.log().line(Level::Info, "while the job is active");
            assert_eq!(snapshot(&folder).unwrap(), before);
            assert!(
                logs(&dir.path().join("local").join("logs"))
                    .iter()
                    .any(|path| {
                        fs::read_to_string(path)
                            .unwrap()
                            .contains("while the job is active")
                    })
            );
        }));
        let _ = release.send(());
        assert!(session.wait_idle(WAIT));
        if let Err(payload) = assertions {
            std::panic::resume_unwind(payload);
        }
    }

    #[test]
    fn reopening_for_recovery_moves_an_existing_installation_log_back_to_user_data() {
        let dir = tempfile::tempdir().unwrap();
        let folder = dir.path().join("install");
        installed(&folder);
        let session = session(dir.path(), &folder);
        assert_eq!(session.open().unwrap().start.mode, Mode::Launch);
        session.log().line(Level::Info, "the installation stands");
        let beside = folder.join(STATE_DIR).join("logs");
        let before = snapshot(&beside).unwrap();
        unreadable_expansion(&folder);
        assert_eq!(session.open().unwrap().start.mode, Mode::Recover);
        session
            .log()
            .line(Level::Info, "recovery still needs to run");
        assert_eq!(snapshot(&beside).unwrap(), before);
        let local = logs(&dir.path().join("local").join("logs"));
        assert!(local.iter().any(|path| {
            fs::read_to_string(path)
                .unwrap()
                .contains("recovery still needs to run")
        }));
    }

    #[cfg(windows)]
    #[test]
    fn a_selected_verbatim_known_folder_is_refused_before_its_normal_path_is_given() {
        let dir = tempfile::tempdir().unwrap();
        let folder = dir.path().join("install");
        installed(&folder);
        let session = Session::new(env(dir.path()), &WindowArgs::default(), StartHint::None);
        session
            .shared
            .prefs
            .update(|prefs| {
                prefs.installations.push(KnownInstallation {
                    path: format!(r"\\?\{}", folder.display()),
                    state: KnownState::Installed,
                    last_used: None,
                    automatic_update_held: None,
                    other: Default::default(),
                })
            })
            .unwrap();
        assert_eq!(session.open().unwrap_err().rule, "pathRefused");
        assert!(session.check_given(&folder).is_err());
    }

    #[test]
    fn a_missing_known_installation_keeps_its_retry_when_opened_through_a_dot_alias() {
        let dir = tempfile::tempdir().unwrap();
        let parent = dir.path().join("parent");
        fs::create_dir(&parent).unwrap();
        let folder = dir.path().join("missing-install");
        let session = session(dir.path(), &parent.join("..").join("missing-install"));
        session
            .shared
            .prefs
            .update(|prefs| {
                prefs.installations.push(KnownInstallation {
                    path: shown(&folder),
                    state: KnownState::Installed,
                    last_used: None,
                    automatic_update_held: None,
                    other: Default::default(),
                })
            })
            .unwrap();
        let opened = session.open().unwrap().start;
        assert_eq!(opened.path, shown(&folder));
        assert_eq!(opened.mode, Mode::Invalid);
        assert!(opened.retry_after_ms.is_some());
        assert_eq!(opened.problem.unwrap().rule, "unreachable");
        assert!(!folder.exists());
    }

    mod automatic_holds {
        use super::*;

        const RELEASE: &str = "1.0.1";

        fn release() -> Version {
            Version::parse(RELEASE).unwrap()
        }

        fn saved(root: &Path) -> Value {
            let bytes = fs::read(root.join("config").join(PREFS_FILE)).unwrap();
            serde_json::from_slice(&bytes).unwrap()
        }

        #[test]
        fn a_hold_is_kept_for_its_installation_alone_and_read_at_the_next_start() {
            let dir = tempfile::tempdir().unwrap();
            let folder = installed(&dir.path().join("install")).root;
            let other = installed(&dir.path().join("other")).root;
            let first = session(dir.path(), &folder);
            first.given(&folder);
            assert_eq!(first.automatic_update_held(&folder), None);
            let before = snapshot(&folder).unwrap();
            first.hold_automatic_update(&folder, &release()).unwrap();
            let held = HeldUpdate::new(&release(), now());
            assert_eq!(held.at, "2023-11-14T22:13:20Z");
            assert_eq!(first.automatic_update_held(&folder), Some(held.clone()));
            assert_eq!(first.automatic_update_held(&other), None);
            // Only the per-user record changes: the installation is left as it was.
            assert_eq!(snapshot(&folder).unwrap(), before);
            assert_eq!(
                saved(dir.path())["installations"],
                json!([{"path": shown(&folder), "state": "installed", "lastUsed": held.at,
                    "automaticUpdateHeld": {"version": RELEASE, "at": held.at}}])
            );

            // The next start reads it, through another spelling of the same folder too.
            let next = session(dir.path(), &folder);
            let alias = dir
                .path()
                .join(".")
                .join("other")
                .join("..")
                .join("install");
            assert_eq!(next.automatic_update_held(&alias), Some(held));
            // A later hold replaces the one before, in the same entry.
            next.given(&folder);
            next.hold_automatic_update(&folder, &Version::parse("1.0.2").unwrap())
                .unwrap();
            assert_eq!(
                next.automatic_update_held(&folder).unwrap().version,
                "1.0.2"
            );
            assert_eq!(
                saved(dir.path())["installations"].as_array().unwrap().len(),
                1
            );
        }

        #[test]
        fn a_known_installation_keeps_its_entry_spelling_and_fields() {
            let dir = tempfile::tempdir().unwrap();
            let folder = installed(&dir.path().join("install")).root;
            let spelt = folder.join("..").join("install");
            let pending = dir.path().join("pending");
            let session = session(dir.path(), &folder);
            session
                .shared
                .prefs
                .update(|prefs| {
                    prefs.installations = vec![
                        KnownInstallation {
                            path: shown(&spelt),
                            state: KnownState::Installed,
                            last_used: Some("2023-11-14T22:13:20Z".into()),
                            automatic_update_held: None,
                            other: serde_json::Map::from_iter([("later".into(), json!([1, 2]))]),
                        },
                        KnownInstallation {
                            path: shown(&pending),
                            state: KnownState::Pending,
                            last_used: None,
                            automatic_update_held: None,
                            other: Default::default(),
                        },
                    ];
                })
                .unwrap();
            session.given(&folder);
            session.hold_automatic_update(&folder, &release()).unwrap();
            assert_eq!(
                saved(dir.path())["installations"],
                json!([{"path": shown(&spelt), "state": "installed",
                        "lastUsed": "2023-11-14T22:13:20Z", "later": [1, 2],
                        "automaticUpdateHeld": {"version": RELEASE, "at": "2023-11-14T22:13:20Z"}},
                    {"path": shown(&pending), "state": "pending"}])
            );
        }

        #[test]
        fn a_folder_not_given_or_not_standing_is_refused_and_nothing_is_recorded() {
            let dir = tempfile::tempdir().unwrap();
            let folder = installed(&dir.path().join("install")).root;
            let session = session(dir.path(), &folder);
            for path in ["", "relative", r"\\?\C:\game"] {
                let error = session
                    .hold_automatic_update(Path::new(path), &release())
                    .unwrap_err();
                assert_eq!(error.rule, "pathRefused");
                assert_eq!(session.automatic_update_held(Path::new(path)), None);
            }
            let error = session
                .hold_automatic_update(&folder, &release())
                .unwrap_err();
            assert_eq!(error.rule, "pathNotGiven");
            let missing = dir.path().join("missing");
            session.given(&missing);
            assert!(session.hold_automatic_update(&missing, &release()).is_err());
            assert!(!missing.exists());
            assert!(!dir.path().join("config").join(PREFS_FILE).exists());
            assert_eq!(session.automatic_update_held(&folder), None);
        }

        #[test]
        fn a_hold_for_an_installation_a_full_record_lacks_is_kept() {
            // The record holds as many installed folders as it keeps, each used before: the
            // folder held for joins them, used now, and the record's bound drops another.
            let dir = tempfile::tempdir().unwrap();
            let folder = installed(&dir.path().join("install")).root;
            let first = session(dir.path(), &folder);
            first
                .shared
                .prefs
                .update(|prefs| {
                    prefs.installations = (0..MAX_KNOWN_INSTALLATIONS)
                        .map(|index| KnownInstallation {
                            path: shown(&dir.path().join(format!("known-{index}"))),
                            state: KnownState::Installed,
                            last_used: Some(format!("2023-11-{:02}T00:00:00Z", index % 28 + 1)),
                            automatic_update_held: None,
                            other: Default::default(),
                        })
                        .collect();
                })
                .unwrap();
            first.given(&folder);
            first.hold_automatic_update(&folder, &release()).unwrap();
            let next = session(dir.path(), &folder);
            assert_eq!(
                next.automatic_update_held(&folder),
                Some(HeldUpdate::new(&release(), now()))
            );
            assert_eq!(
                saved(dir.path())["installations"].as_array().unwrap().len(),
                MAX_KNOWN_INSTALLATIONS
            );
        }

        #[test]
        fn a_folder_this_launcher_may_not_change_is_refused_and_nothing_is_recorded() {
            // An empty folder, another installer's, and one a later launcher's receipt closes: none
            // is an installation an automatic run updates, so none is remembered as one.
            let dir = tempfile::tempdir().unwrap();
            let empty = dir.path().join("empty");
            fs::create_dir(&empty).unwrap();
            let other = dir.path().join("other");
            fs::create_dir(&other).unwrap();
            gdl_fixtures::make_alpha_markers(&other, &["installation.json"]).unwrap();
            let later = installed(&dir.path().join("later"));
            later
                .write_receipt(&json!({"schema": 2, "minLauncher": MIN_LAUNCHER}))
                .unwrap();
            let session = session(dir.path(), &empty);
            for root in [empty.as_path(), other.as_path(), later.root.as_path()] {
                session.given(root);
                let before = snapshot(root).unwrap();
                let error = session.hold_automatic_update(root, &release()).unwrap_err();
                assert_eq!(
                    (error.code, error.rule),
                    ("internal", "notChangeable"),
                    "{}",
                    root.display()
                );
                assert_eq!(snapshot(root).unwrap(), before, "{}", root.display());
                assert_eq!(session.automatic_update_held(root), None);
            }
            assert!(!dir.path().join("config").join(PREFS_FILE).exists());
        }

        #[test]
        fn a_later_launchers_preferences_keep_the_hold_for_this_run_alone() {
            let dir = tempfile::tempdir().unwrap();
            let folder = installed(&dir.path().join("install")).root;
            let config = dir.path().join("config");
            fs::create_dir_all(&config).unwrap();
            let bytes =
                serde_json::to_vec(&json!({"schema": 2, "minLauncher": MIN_LAUNCHER})).unwrap();
            fs::write(config.join(PREFS_FILE), &bytes).unwrap();
            let first = session(dir.path(), &folder);
            first.given(&folder);
            first.hold_automatic_update(&folder, &release()).unwrap();
            assert_eq!(
                first.automatic_update_held(&folder),
                Some(HeldUpdate::new(&release(), now()))
            );
            assert_eq!(fs::read(config.join(PREFS_FILE)).unwrap(), bytes);
            assert!(
                first
                    .log()
                    .tail(20)
                    .iter()
                    .any(|line| line.contains("for this run alone"))
            );
            let next = session(dir.path(), &folder);
            assert_eq!(next.automatic_update_held(&folder), None);
        }
    }

    #[cfg(feature = "test-hooks")]
    mod updates {
        use gdl_fixtures::{LoopbackServer, ReleaseRow, Reply};
        use gdl_media::Sha256Digest;
        use gdl_release::{
            Asset, MAX_NOTES_LEN, REPOSITORY, Release, checksums_asset, launcher_asset,
        };

        use super::*;

        const NEXT: &str = "1.0.1";
        const DATE: &str = "2026-12-01T12:00:00Z";

        fn feed_env(root: &Path, server: &LoopbackServer) -> SessionEnv {
            SessionEnv {
                feed: FeedConfig::loopback(&server.base(), VERSION).unwrap(),
                ..env(root)
            }
        }

        fn with_feed(root: &Path, server: &LoopbackServer) -> Session {
            Session::new(
                feed_env(root, server),
                &WindowArgs::default(),
                StartHint::None,
            )
        }

        fn before_hour() -> SystemTime {
            now() + Duration::from_secs(3_599)
        }

        fn after_hour() -> SystemTime {
            now() + Duration::from_secs(3_600)
        }

        fn before_minute() -> SystemTime {
            now() + Duration::from_secs(59)
        }

        fn after_minute() -> SystemTime {
            now() + Duration::from_secs(60)
        }

        fn at(session: &mut Session, clock: fn() -> SystemTime) {
            Arc::get_mut(&mut session.shared).unwrap().now = clock;
        }

        fn page(server: &LoopbackServer, body: &str) {
            let mut row = ReleaseRow::new_line(
                &server.base(),
                NEXT,
                platform().as_str(),
                b"synthetic launcher",
                Some(b"synthetic signature"),
            );
            row.body = Some(body.into());
            let mut value = row.to_json();
            value["published_at"] = json!(DATE);
            server.route(
                &releases_page(),
                Reply::ok(serde_json::to_vec(&json!([value])).unwrap()),
            );
        }

        /// Cached release locations are validated as metadata; refreshes use only the loopback feed.
        fn cached_release(notes: &str) -> Release {
            let version = Version::parse(NEXT).unwrap();
            let asset = |name: String| Asset {
                url: format!("https://github.com/{REPOSITORY}/releases/download/v{NEXT}/{name}"),
                name,
                size: 32,
                sha256: Sha256Digest::of(b"synthetic asset"),
            };
            Release {
                version: version.clone(),
                tag: format!("v{NEXT}"),
                platform: platform(),
                launcher: asset(launcher_asset(&version, platform())),
                checksums: asset(checksums_asset(&version, platform())),
                signature: None,
                notes: Some(notes.into()),
                published: Some(DATE.into()),
            }
        }

        fn keep(session: &Session, release: Release) {
            let check = UpdateCheck::new(
                updating::seconds(now()),
                &session.shared.running,
                platform(),
                Answer::Available {
                    release: Box::new(release),
                },
            );
            let value = serde_json::to_value(&check).unwrap();
            session
                .shared
                .prefs
                .update(|prefs| prefs.update_check = Some(value))
                .unwrap();
            *lock(&session.shared.check) = Some(check);
        }

        #[test]
        fn a_check_is_kept_an_hour_and_force_asks_again() {
            let dir = tempfile::tempdir().unwrap();
            let server = LoopbackServer::start().unwrap();
            server.route(&releases_page(), Reply::ok(b"[]".to_vec()));
            let mut session = with_feed(dir.path(), &server);
            let first = session.update_check(None, false);
            assert_eq!(first.folder, None);
            assert_eq!(first.installed, None);
            assert_eq!(first.running, VERSION);
            assert_eq!(first.offer, UpdateOffer::None);
            assert!(!first.kept && first.error.is_none());
            assert_eq!(first.checked_at.as_deref(), Some("2023-11-14T22:13:20Z"));
            assert_eq!(server.requests().len(), 1);

            at(&mut session, before_hour);
            let held = session.update_check(None, false);
            assert!(held.kept);
            assert_eq!(held.checked_at, first.checked_at);
            assert_eq!(server.requests().len(), 1);

            at(&mut session, after_hour);
            assert!(!session.update_check(None, false).kept);
            assert_eq!(server.requests().len(), 2);
            assert!(!session.update_check(None, true).kept);
            assert_eq!(server.requests().len(), 3);
            let mut next_env = feed_env(dir.path(), &server);
            next_env.now = after_hour;
            let next_start = Session::new(next_env, &WindowArgs::default(), StartHint::None);
            assert!(next_start.update_check(None, false).kept);
            assert_eq!(server.requests().len(), 3);
            assert!(
                server
                    .requests()
                    .iter()
                    .all(|request| request.target == releases_page())
            );
        }

        #[test]
        fn a_rate_limit_without_a_reset_is_kept_a_minute() {
            let dir = tempfile::tempdir().unwrap();
            let server = LoopbackServer::start().unwrap();
            server.route(
                &releases_page(),
                Reply::status(403).with_header("x-ratelimit-remaining", "0"),
            );
            server.route(&releases_page(), Reply::ok(b"[]".to_vec()));
            let mut session = with_feed(dir.path(), &server);
            let first = session.update_check(None, false);
            assert_eq!(first.error.as_ref().unwrap().code, "net.rateLimited");
            assert_eq!(
                first.rate_limited_until.as_deref(),
                Some("2023-11-14T22:14:20Z")
            );
            assert!(!first.kept);
            at(&mut session, before_minute);
            let held = session.update_check(None, false);
            assert!(held.kept);
            assert_eq!(held.rate_limited_until, first.rate_limited_until);
            assert_eq!(held.error.as_ref().unwrap().code, "net.rateLimited");
            assert_eq!(server.requests().len(), 1);
            at(&mut session, after_minute);
            let retried = session.update_check(None, false);
            assert!(!retried.kept);
            assert!(retried.error.is_none() && retried.rate_limited_until.is_none());
            assert_eq!(server.requests().len(), 2);
        }

        #[test]
        fn an_offline_check_still_offers_this_files_update() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            installed(&folder);
            let before = snapshot(&folder).unwrap();
            let server = LoopbackServer::start().unwrap();
            let mut environment = feed_env(dir.path(), &server);
            drop(server);
            environment.running = Version::parse(NEXT).unwrap();
            let path = dir.path().join("new-launcher");
            fs::write(&path, launcher_bytes(NEXT)).unwrap();
            environment.own = Sections::of_path(&path);
            let session = Session::new(environment, &WindowArgs::default(), StartHint::None);
            let status = session.update_check(Some(&folder), false);
            assert_eq!(
                status.offer,
                UpdateOffer::Bundled {
                    version: NEXT.into()
                }
            );
            assert_eq!(status.installed.as_deref(), Some(VERSION));
            assert_eq!(status.error.as_ref().unwrap().code, "net.offline");
            assert!(!status.kept);
            assert!(lock(&session.shared.check).is_none());
            assert!(session.shared.prefs.read().update_check.is_none());
            assert_eq!(snapshot(&folder).unwrap(), before);
        }

        #[test]
        fn an_older_launcher_and_invalid_receipts_never_read_the_feed() {
            let dir = tempfile::tempdir().unwrap();
            let server = LoopbackServer::start().unwrap();
            server.route(&releases_page(), Reply::ok(b"[]".to_vec()));
            let session = with_feed(dir.path(), &server);
            let folder = dir.path().join("newer-install");
            InstallFixture::write(&folder, runtime(NEXT)).unwrap();
            let before = snapshot(&folder).unwrap();
            let status = session.update_check(Some(&folder), true);
            assert_eq!(status.offer, UpdateOffer::None);
            let error = status.error.as_ref().unwrap();
            assert_eq!(error.code, "launcher.older");
            assert_eq!(error.rule, "olderLauncher");
            assert_eq!(
                serde_json::to_value(&error.args).unwrap(),
                json!({"installed": NEXT, "running": VERSION})
            );
            assert!(status.checked_at.is_none());
            assert_eq!(snapshot(&folder).unwrap(), before);

            let invalid = dir.path().join("invalid-install");
            let fixture = installed(&invalid);
            for receipt in [
                json!({"broken":true}),
                json!({"schema":2,"minLauncher":VERSION}),
            ] {
                fixture.write_receipt(&receipt).unwrap();
                let before = snapshot(&invalid).unwrap();
                let status = session.update_check(Some(&invalid), true);
                assert_eq!(status.offer, UpdateOffer::None);
                assert!(status.error.is_some() && status.checked_at.is_none());
                assert_eq!(snapshot(&invalid).unwrap(), before);
            }
            assert!(server.requests().is_empty());
        }

        #[test]
        fn an_auto_plan_for_a_newer_installation_keeps_the_typed_refusal() {
            let dir = tempfile::tempdir().unwrap();
            let server = LoopbackServer::start().unwrap();
            let session = with_feed(dir.path(), &server);
            let folder = dir.path().join("newer-install");
            InstallFixture::write(&folder, runtime(NEXT)).unwrap();
            session.given(&folder);
            let before = snapshot(&folder).unwrap();
            let error = session.plan_update(&folder, UpdateFrom::Auto).unwrap_err();
            assert_eq!(error.code, "launcher.older");
            assert_eq!(error.rule, "olderLauncher");
            assert_eq!(
                serde_json::to_value(&error.args).unwrap(),
                json!({"installed": NEXT, "running": VERSION})
            );
            assert!(
                error
                    .actions
                    .contains(&crate::error::Action::OpenInstalledLauncher)
            );
            assert_eq!(snapshot(&folder).unwrap(), before);
            assert!(server.requests().is_empty());
        }

        #[test]
        fn an_unsectioned_launcher_finds_its_release_for_an_older_installation() {
            let dir = tempfile::tempdir().unwrap();
            let server = LoopbackServer::start().unwrap();
            page(&server, "## Added\n- Downloadable runtime\n");
            let mut inputs = feed_env(dir.path(), &server);
            inputs.running = Version::parse(NEXT).unwrap();
            let session = Session::new(inputs, &WindowArgs::default(), StartHint::None);
            let folder = dir.path().join("install");
            installed(&folder);
            session.given(&folder);
            let check = UpdateCheck::new(
                updating::seconds(now()),
                &session.shared.running,
                platform(),
                Answer::UpToDate,
            );
            assert!(
                check
                    .fresh(
                        updating::seconds(now()),
                        &session.shared.running,
                        platform()
                    )
                    .is_some()
            );
            let value = serde_json::to_value(&check).unwrap();
            session
                .shared
                .prefs
                .update(|prefs| prefs.update_check = Some(value))
                .unwrap();
            *lock(&session.shared.check) = Some(check);
            let before = snapshot(&folder).unwrap();
            let status = session.update_check(Some(&folder), false);
            assert!(!status.kept && status.error.is_none());
            assert!(
                matches!(status.offer, UpdateOffer::Release { version, tag, .. }
                if version == NEXT && tag == format!("v{NEXT}"))
            );
            assert!(lock(&session.shared.check).is_none());
            assert!(session.shared.prefs.read().update_check.is_none());
            assert_eq!(server.requests().len(), 1);
            let plan = session.plan_update(&folder, UpdateFrom::Auto).unwrap();
            assert_eq!(plan.from, VERSION);
            assert_eq!(plan.to, NEXT);
            assert!(
                matches!(&plan.source, crate::view::update::UpdatePlanSource::Release { tag, .. }
                if tag == &format!("v{NEXT}"))
            );
            assert!(matches!(lock(&session.plans).take(&plan.plan_id).unwrap(),
                StoredPlan::Update { source: StoredSource::Release(release), .. }
                    if release.version.to_string() == NEXT));
            assert!(lock(&session.shared.check).is_none());
            assert!(session.shared.prefs.read().update_check.is_none());
            assert_eq!(server.requests().len(), 2);
            assert_eq!(snapshot(&folder).unwrap(), before);
        }

        #[test]
        fn an_available_loopback_answer_is_saved_with_its_notes_and_date() {
            let dir = tempfile::tempdir().unwrap();
            let server = LoopbackServer::start().unwrap();
            let body = "## Added\n- Kept addition\n";
            page(&server, body);
            let session = with_feed(dir.path(), &server);
            let status = session.update_check(None, false);
            assert!(!status.kept && status.error.is_none());
            let saved = session.shared.prefs.read().update_check.unwrap();
            let check = UpdateCheck::from_value(&saved).unwrap();
            let Answer::Available { release } = &check.answer else {
                panic!("available answer was not persisted");
            };
            assert_eq!(release.version.to_string(), NEXT);
            assert_eq!(release.notes.as_deref(), Some(body));
            assert_eq!(release.published.as_deref(), Some(DATE));
            assert_eq!(lock(&session.shared.check).as_ref(), Some(&check));
            let next_start = with_feed(dir.path(), &server);
            assert_eq!(lock(&next_start.shared.check).as_ref(), Some(&check));
            // A loopback download URL is never trusted as a persisted production origin.
            assert!(
                check
                    .fresh(
                        updating::seconds(now()),
                        &session.shared.running,
                        platform()
                    )
                    .is_none()
            );
            assert_eq!(server.requests().len(), 1);
        }

        #[test]
        fn a_fresh_release_is_kept_for_repeat_checks_and_the_next_start() {
            let dir = tempfile::tempdir().unwrap();
            let server = LoopbackServer::start().unwrap();
            let session = with_feed(dir.path(), &server);
            let release = cached_release("## Added\n- Kept addition\n");
            let (first, _) = session
                .shared
                .check_update_with(None, false, |floor, target| {
                    assert_eq!(floor.to_string(), VERSION);
                    assert_eq!(target, platform());
                    Ok(Some(release.clone()))
                });
            assert!(!first.kept && first.error.is_none());
            let saved = UpdateCheck::from_value(&session.shared.prefs.read().update_check.unwrap())
                .unwrap();
            assert_eq!(
                saved.answer,
                Answer::Available {
                    release: Box::new(release)
                }
            );
            let repeated = session.update_check(None, false);
            assert!(repeated.kept && repeated.error.is_none());
            assert_eq!(repeated.offer, first.offer);
            let next_start = with_feed(dir.path(), &server);
            let status = next_start.update_check(None, false);
            assert!(status.kept && status.error.is_none());
            assert_eq!(
                status.offer,
                UpdateOffer::Release {
                    version: NEXT.into(),
                    tag: format!("v{NEXT}"),
                    download_bytes: 32,
                    date: Some(DATE.into()),
                }
            );
            let notes = next_start.release_notes(NEXT).unwrap();
            assert_eq!(notes.date.as_deref(), Some(DATE));
            assert_eq!(notes.added, ["Kept addition"]);
            assert!(server.requests().is_empty());
        }

        #[test]
        fn notes_past_their_bound_make_the_kept_answer_stale() {
            let dir = tempfile::tempdir().unwrap();
            let server = LoopbackServer::start().unwrap();
            page(&server, "## Added\n- Fresh addition\n");
            let session = with_feed(dir.path(), &server);
            keep(&session, cached_release(&"x".repeat(MAX_NOTES_LEN + 1)));
            assert!(
                lock(&session.shared.check)
                    .as_ref()
                    .unwrap()
                    .fresh(
                        updating::seconds(now()),
                        &session.shared.running,
                        platform()
                    )
                    .is_some()
            );
            let status = session.update_check(None, false);
            assert!(!status.kept && status.error.is_none());
            assert_eq!(server.requests().len(), 1);
            assert_eq!(
                session.release_notes(NEXT).unwrap().added,
                ["Fresh addition"]
            );
            assert_eq!(server.requests().len(), 1);
        }

        #[test]
        fn cached_notes_never_refresh_missing_mismatched_or_expired_answers() {
            let dir = tempfile::tempdir().unwrap();
            let server = LoopbackServer::start().unwrap();
            page(&server, "## Fixed\n- Native cached note\n");
            let mut session = with_feed(dir.path(), &server);
            assert_eq!(session.cached_release_notes(NEXT).unwrap(), None);
            assert!(server.requests().is_empty());
            session.update_check(None, false);
            assert_eq!(server.requests().len(), 1);
            let notes = session.cached_release_notes(NEXT).unwrap().unwrap();
            assert_eq!(notes.version, NEXT);
            assert_eq!(notes.date.as_deref(), Some(DATE));
            assert_eq!(notes.fixed, ["Native cached note"]);
            assert_eq!(session.cached_release_notes("1.0.1+other").unwrap(), None);
            assert_eq!(
                session
                    .cached_release_notes("not a version")
                    .unwrap_err()
                    .rule,
                "notesUnavailable"
            );
            at(&mut session, after_hour);
            assert_eq!(session.cached_release_notes(NEXT).unwrap(), None);
            assert_eq!(server.requests().len(), 1);
        }

        #[test]
        fn cached_notes_validate_persisted_origins_and_bounds_without_a_check() {
            let dir = tempfile::tempdir().unwrap();
            let server = LoopbackServer::start().unwrap();
            let session = with_feed(dir.path(), &server);
            keep(
                &session,
                cached_release("## Added\n- Validated kept note\n"),
            );
            let next_start = with_feed(dir.path(), &server);
            assert_eq!(
                next_start
                    .cached_release_notes(NEXT)
                    .unwrap()
                    .unwrap()
                    .added,
                ["Validated kept note"]
            );
            assert!(lock(&next_start.shared.notes).is_none());
            keep(&session, cached_release(&"x".repeat(MAX_NOTES_LEN + 1)));
            assert_eq!(session.cached_release_notes(NEXT).unwrap(), None);
            let mut foreign = cached_release("## Added\n- Untrusted note\n");
            foreign.launcher.url = "https://invalid.example/launcher.exe".into();
            keep(&session, foreign);
            assert_eq!(session.cached_release_notes(NEXT).unwrap(), None);
            assert!(server.requests().is_empty());
        }

        #[cfg(windows)]
        #[test]
        fn a_forwarded_offer_keeps_matching_native_notes_without_another_request() {
            let dir = tempfile::tempdir().unwrap();
            let server = LoopbackServer::start().unwrap();
            page(&server, "## Fixed\n- Forwarded release note\n");
            let session = with_feed(dir.path(), &server);
            let folder = dir.path().join("install");
            installed(&folder);
            session.given(&folder);
            let offered = dir.path().join("new-launcher.exe");
            fs::write(&offered, launcher_bytes(NEXT)).unwrap();
            assert!(session.offer_launcher(&offered).is_some());
            assert!(matches!(
                session.update_check(Some(&folder), false).offer,
                UpdateOffer::Offered { version, .. } if version == NEXT
            ));
            let notes = session.cached_release_notes(NEXT).unwrap().unwrap();
            assert_eq!(notes.fixed, ["Forwarded release note"]);
            assert_eq!(session.cached_release_notes("9.0.0").unwrap(), None);
            assert_eq!(server.requests().len(), 1);
        }

        #[test]
        fn release_notes_read_the_loopback_date_and_plain_lists() {
            let dir = tempfile::tempdir().unwrap();
            let server = LoopbackServer::start().unwrap();
            page(
                &server,
                "# Release\nignored\n## Added\n- A synthetic addition\n  on two lines\n## Fixed\n- A synthetic fix\n## Other\n- Ignored\n",
            );
            let session = with_feed(dir.path(), &server);
            let notes = session.release_notes(NEXT).unwrap();
            assert_eq!(notes.version, NEXT);
            assert_eq!(notes.date.as_deref(), Some(DATE));
            assert_eq!(notes.added, ["A synthetic addition on two lines"]);
            assert_eq!(notes.fixed, ["A synthetic fix"]);
            assert_eq!(session.release_notes(NEXT).unwrap(), notes);
            assert_eq!(server.requests().len(), 1);
            assert_eq!(
                session.release_notes("not a version").unwrap_err().rule,
                "notesUnavailable"
            );
            assert_eq!(server.requests().len(), 1);
        }

        #[test]
        fn release_notes_are_asked_for_again_when_the_hour_expires() {
            let dir = tempfile::tempdir().unwrap();
            let server = LoopbackServer::start().unwrap();
            page(&server, "## Fixed\n- First answer\n");
            page(&server, "## Fixed\n- Refreshed answer\n");
            let mut session = with_feed(dir.path(), &server);
            assert_eq!(session.release_notes(NEXT).unwrap().fixed, ["First answer"]);
            at(&mut session, before_hour);
            assert_eq!(session.release_notes(NEXT).unwrap().fixed, ["First answer"]);
            assert_eq!(server.requests().len(), 1);
            at(&mut session, after_hour);
            assert_eq!(
                session.release_notes(NEXT).unwrap().fixed,
                ["Refreshed answer"]
            );
            assert_eq!(server.requests().len(), 2);
        }

        #[test]
        fn release_notes_match_the_requested_build_metadata_exactly() {
            let dir = tempfile::tempdir().unwrap();
            let server = LoopbackServer::start().unwrap();
            for (version, note) in [("1.0.1+build.a", "Build A"), ("1.0.1+build.b", "Build B")] {
                let mut row = ReleaseRow::new_line(
                    &server.base(),
                    version,
                    platform().as_str(),
                    b"synthetic launcher",
                    Some(b"synthetic signature"),
                );
                row.body = Some(format!("## Fixed\n- {note}\n"));
                server.route(&releases_page(), Reply::ok(gdl_fixtures::page(&[row])));
            }
            let session = with_feed(dir.path(), &server);
            let first = session.release_notes("1.0.1+build.a").unwrap();
            assert_eq!(first.version, "1.0.1+build.a");
            assert_eq!(first.fixed, ["Build A"]);
            let second = session.release_notes("1.0.1+build.b").unwrap();
            assert_eq!(second.version, "1.0.1+build.b");
            assert_eq!(second.fixed, ["Build B"]);
            assert_eq!(session.release_notes("1.0.1+build.b").unwrap(), second);
            assert_eq!(server.requests().len(), 2);
        }

        #[cfg(windows)]
        #[test]
        fn the_forwarded_newer_file_is_offered_and_planned() {
            let dir = tempfile::tempdir().unwrap();
            let server = LoopbackServer::start().unwrap();
            server.route(&releases_page(), Reply::ok(b"[]".to_vec()));
            let session = with_feed(dir.path(), &server);
            let folder = dir.path().join("install");
            installed(&folder);
            session.given(&folder);
            let offered = dir.path().join("new-launcher.exe");
            fs::write(&offered, launcher_bytes(NEXT)).unwrap();
            let view = session.offer_launcher(&offered).unwrap();
            assert_eq!(view.path, shown(&offered));
            assert_eq!(view.version, NEXT);
            assert!(session.offer_launcher(&offered).is_none());
            assert_eq!(
                lock(&session.offered).as_ref(),
                Some(&(offered.clone(), Version::parse(NEXT).unwrap()))
            );
            assert_eq!(
                session.update_check(Some(&folder), false).offer,
                UpdateOffer::Offered {
                    path: shown(&offered),
                    version: NEXT.into(),
                }
            );
            let plan = session.plan_update(&folder, UpdateFrom::Offered).unwrap();
            assert_eq!(plan.from, VERSION);
            assert_eq!(plan.to, NEXT);
            assert!(
                matches!(plan.source, crate::view::update::UpdatePlanSource::Offered { path, .. } if path == shown(&offered))
            );
            assert!(matches!(lock(&session.plans).take(&plan.plan_id).unwrap(),
                StoredPlan::Update { source: StoredSource::Offered { path, version }, .. }
                    if path == offered && version.to_string() == NEXT));
        }

        #[cfg(windows)]
        #[test]
        fn a_bare_argv0_and_linked_offered_path_are_refused() {
            let dir = tempfile::tempdir().unwrap();
            let server = LoopbackServer::start().unwrap();
            let session = with_feed(dir.path(), &server);
            for path in ["launcher.exe", "./launcher.exe", r"sub\launcher.exe"] {
                assert!(session.offer_launcher(Path::new(path)).is_none());
            }
            let target = dir.path().join("real");
            fs::create_dir(&target).unwrap();
            fs::write(target.join("launcher.exe"), launcher_bytes(NEXT)).unwrap();
            let before = snapshot(&target).unwrap();
            let link = dir.path().join("linked");
            link_folder(&link, &target).unwrap();
            assert!(session.offer_launcher(&link.join("launcher.exe")).is_none());
            assert!(lock(&session.offered).is_none());
            assert_eq!(snapshot(&target).unwrap(), before);
            assert!(server.requests().is_empty());
        }

        #[cfg(windows)]
        #[test]
        fn a_forwarded_file_with_different_build_metadata_is_a_new_offer() {
            let dir = tempfile::tempdir().unwrap();
            let server = LoopbackServer::start().unwrap();
            let session = with_feed(dir.path(), &server);
            let path = dir.path().join("forwarded-launcher.exe");
            for version in ["1.0.1+build.a", "1.0.1+build.b"] {
                fs::write(&path, launcher_bytes(version)).unwrap();
                let offer = session.offer_launcher(&path).unwrap();
                assert_eq!(offer.version, version);
                assert_eq!(offer.path, shown(&path));
                assert!(session.offer_launcher(&path).is_none());
                assert_eq!(
                    lock(&session.offered).as_ref().unwrap().1.to_string(),
                    version
                );
            }
            assert!(server.requests().is_empty());
        }

        #[cfg(not(windows))]
        #[test]
        fn nothing_is_offered_on_linux() {
            let dir = tempfile::tempdir().unwrap();
            let server = LoopbackServer::start().unwrap();
            let session = with_feed(dir.path(), &server);
            let path = dir.path().join("new-launcher");
            fs::write(&path, launcher_bytes(NEXT)).unwrap();
            let before = fs::read(&path).unwrap();
            assert!(session.offer_launcher(&path).is_none());
            assert!(session.offer_launcher(Path::new("new-launcher")).is_none());
            assert!(lock(&session.offered).is_none());
            assert_eq!(fs::read(path).unwrap(), before);
            assert!(server.requests().is_empty());
        }

        #[cfg(windows)]
        #[test]
        fn a_linked_offered_file_is_refused() {
            let dir = tempfile::tempdir().unwrap();
            let server = LoopbackServer::start().unwrap();
            let session = with_feed(dir.path(), &server);
            let target = dir.path().join("real-launcher.exe");
            fs::write(&target, launcher_bytes(NEXT)).unwrap();
            let before = fs::read(&target).unwrap();
            let link = dir.path().join("linked-launcher.exe");
            if !gdl_fixtures::symlink_file_where_allowed(&link, &target) {
                return;
            }
            assert!(session.offer_launcher(&link).is_none());
            assert!(lock(&session.offered).is_none());
            assert_eq!(fs::read(&target).unwrap(), before);
            assert!(fs::symlink_metadata(link).unwrap().file_type().is_symlink());
            assert!(server.requests().is_empty());
        }
    }

    mod launch_settings {
        use gdl_fixtures::make_alpha_markers;
        use gdl_install::{LAUNCH_SETTINGS, LaunchSettings, MAX_LAUNCH_SETTINGS_LEN, Relation};

        use crate::view::folder::AutomaticUpdatesView;

        use super::*;

        /// What a later launcher writes: a schema this one does not know.
        const LATER: &str =
            "[launcher]\nschema = 2\nminLauncher = 9.0.0\n\n[updates]\nautomatic = true\n";

        fn settings_path(root: &Path) -> PathBuf {
            root.join(STATE_DIR).join(LAUNCH_SETTINGS)
        }

        /// The installed launcher's name this build's installations carry.
        fn program() -> &'static str {
            gdl_install::installed_launcher_name(platform())
        }

        /// Home's toggle for `view`, which an installation of this build's platform carries exactly
        /// when its game hands its plain starts to the launcher.
        #[track_caller]
        fn toggle(view: &FolderView) -> Option<AutomaticUpdatesView> {
            assert_eq!(
                view.automatic_updates.is_some(),
                gdl_install::hands_off(platform()),
                "{:?}",
                view.automatic_updates
            );
            view.automatic_updates
        }

        /// A session given the installation at `root`, with its folder opened at no other path.
        fn given_session(dir: &Path, root: &Path) -> Session {
            let session = session(dir, root);
            session.given(root);
            session
        }

        #[test]
        fn the_view_reads_an_absent_file_as_off_and_changeable() {
            let dir = tempfile::tempdir().unwrap();
            let root = installed(&dir.path().join("game")).root;
            let session = given_session(dir.path(), &root);
            assert!(!settings_path(&root).exists());
            let view = session.folder_open(&root, Purpose::Installation).unwrap();
            assert_eq!(view.mode, Mode::Launch);
            if let Some(toggle) = toggle(&view) {
                assert_eq!(
                    toggle,
                    AutomaticUpdatesView {
                        on: false,
                        can_change: true
                    }
                );
            }
            assert!(!settings_path(&root).exists());
        }

        #[test]
        fn the_view_reads_the_file_as_the_game_does_and_a_later_stamp_locks_it() {
            let dir = tempfile::tempdir().unwrap();
            let root = installed(&dir.path().join("game")).root;
            let session = given_session(dir.path(), &root);
            let folder = InstallFolder::at(&root).unwrap();
            let oversized = "#".repeat(usize::try_from(MAX_LAUNCH_SETTINGS_LEN).unwrap() + 1);
            let later = format!(
                "[launcher]\nschema = 2\nminLauncher = 9.0.0\nprogram = {}\n\n[updates]\n\
                 automatic = true\n",
                program()
            );
            for (text, automatic_updates, writable) in [
                (LaunchSettings::fresh(program(), true), true, true),
                (LaunchSettings::fresh(program(), false), false, true),
                (
                    format!(
                        "[UPDATES]\r\nAutomatic = TRUE\r\n[Launcher]\r\nProgram = {}\r\n",
                        program()
                    ),
                    true,
                    true,
                ),
                ("[updates]\nautomatic = yes\n".to_owned(), false, true),
                // The game hands nothing off where the file names no launcher, or another program,
                // so the box shows off, and a change writes the program.
                ("[UPDATES]\r\nAutomatic = TRUE\r\n".to_owned(), false, true),
                (
                    "[updates]\nautomatic = true\n[launcher]\nprogram = other.exe\n".to_owned(),
                    false,
                    true,
                ),
                (later, true, false),
                // A file the game cannot read reads as off, and a change reports why.
                (oversized, false, true),
            ] {
                fs::write(settings_path(&root), &text).unwrap();
                let facts = LaunchSettingsFacts {
                    automatic_updates,
                    writable,
                };
                assert_eq!(
                    session.shared.launch_settings(&folder, platform()),
                    facts,
                    "{text:.40}"
                );
                let view = session.folder_open(&root, Purpose::Installation).unwrap();
                assert!(view.can_change);
                if let Some(toggle) = toggle(&view) {
                    assert_eq!(
                        toggle,
                        AutomaticUpdatesView {
                            on: automatic_updates,
                            can_change: writable
                        }
                    );
                }
                assert_eq!(fs::read_to_string(settings_path(&root)).unwrap(), text);
            }
        }

        #[test]
        fn a_linux_installation_has_no_toggle() {
            let facts = FolderFacts {
                game_present: true,
                launcher_copy: true,
                launch_settings: Some(LaunchSettingsFacts {
                    automatic_updates: true,
                    writable: true,
                }),
                ..FolderFacts::default()
            };
            let mut inspection = crate::view::tests::inspection();
            inspection.state = FolderState::Installed;
            inspection.detail = None;
            inspection.journals.clear();
            inspection.cleanup_pending = false;
            inspection.expansion_jobs.clear();
            for (relation, mode) in [
                (Relation::Same, Mode::Launch),
                (Relation::Newer, Mode::Update),
                (Relation::Older, Mode::OlderLauncher),
            ] {
                for platform in [Platform::WindowsX64, Platform::LinuxX64] {
                    let installation = inspection.installation.as_mut().unwrap();
                    installation.platform = platform;
                    installation.relation = relation;
                    installation.access = Access::Writable;
                    let view = mode::folder_view(&inspection, &facts, Purpose::Installation);
                    assert_eq!(view.mode, mode);
                    let expected =
                        (platform == Platform::WindowsX64).then_some(AutomaticUpdatesView {
                            on: true,
                            can_change: mode != Mode::OlderLauncher,
                        });
                    assert_eq!(view.automatic_updates, expected, "{platform:?} {mode:?}");
                }
            }
            // A folder Home does not open, or whose settings were not read, shows none either.
            let installation = inspection.installation.as_mut().unwrap();
            installation.platform = Platform::WindowsX64;
            installation.relation = Relation::Same;
            installation.access = Access::ReadOnly;
            let view = mode::folder_view(&inspection, &facts, Purpose::Installation);
            assert_eq!((view.mode, view.automatic_updates), (Mode::Invalid, None));
            inspection.installation.as_mut().unwrap().access = Access::Writable;
            let unread = FolderFacts {
                launch_settings: None,
                ..facts
            };
            let view = mode::folder_view(&inspection, &unread, Purpose::Installation);
            assert_eq!((view.mode, view.automatic_updates), (Mode::Launch, None));
        }

        #[test]
        fn launch_settings_set_writes_and_answers_the_view() {
            let dir = tempfile::tempdir().unwrap();
            let root = installed(&dir.path().join("game")).root;
            let session = given_session(dir.path(), &root);
            for on in [false, true, false] {
                let view = session.launch_settings_set(&root, on).unwrap();
                assert_eq!(
                    fs::read_to_string(settings_path(&root)).unwrap(),
                    LaunchSettings::fresh(program(), on)
                );
                assert_eq!(view.mode, Mode::Launch);
                if let Some(toggle) = toggle(&view) {
                    assert_eq!(
                        toggle,
                        AutomaticUpdatesView {
                            on,
                            can_change: true
                        }
                    );
                }
                assert_eq!(
                    view,
                    session.folder_open(&root, Purpose::Installation).unwrap()
                );
            }
            // A line the player added is kept as it was.
            let added = format!("; kept\n{}", LaunchSettings::fresh(program(), false));
            fs::write(settings_path(&root), &added).unwrap();
            session.launch_settings_set(&root, true).unwrap();
            assert_eq!(
                fs::read_to_string(settings_path(&root)).unwrap(),
                format!("; kept\n{}", LaunchSettings::fresh(program(), true))
            );
        }

        #[test]
        fn it_is_lock_busy_while_a_job_holds_the_folder() {
            let dir = tempfile::tempdir().unwrap();
            let root = installed(&dir.path().join("game")).root;
            let session = given_session(dir.path(), &root);
            let written = LaunchSettings::fresh(program(), true);
            fs::write(settings_path(&root), &written).unwrap();
            let folder = InstallFolder::at(&root).unwrap();
            // The lock file stands already, as it does once any job has run; a held lock keeps
            // even a reading of it out on Windows, so the snapshots are taken around the hold.
            drop(folder.lock().unwrap());
            let before = snapshot(&root).unwrap();
            let held = folder.lock().unwrap();
            let error = session.launch_settings_set(&root, false).unwrap_err();
            assert_eq!((error.code, error.rule), ("lock.busy", "busy"));
            // The job is another's: this request offers another try once it ends.
            assert_eq!(error.actions, [Action::Retry]);
            assert_eq!(fs::read_to_string(settings_path(&root)).unwrap(), written);
            drop(held);
            assert_eq!(snapshot(&root).unwrap(), before);
            session.launch_settings_set(&root, false).unwrap();
            assert_eq!(
                fs::read_to_string(settings_path(&root)).unwrap(),
                LaunchSettings::fresh(program(), false)
            );
        }

        #[test]
        fn a_newer_stamp_is_state_newer_launcher_and_changes_nothing() {
            let dir = tempfile::tempdir().unwrap();
            let root = installed(&dir.path().join("game")).root;
            let session = given_session(dir.path(), &root);
            fs::write(settings_path(&root), LATER).unwrap();
            // The lock file stands already, as it does once any job has run.
            drop(InstallFolder::at(&root).unwrap().lock().unwrap());
            let before = snapshot(&root).unwrap();
            for on in [false, true] {
                let error = session.launch_settings_set(&root, on).unwrap_err();
                assert_eq!(
                    (error.code, error.rule),
                    ("state.newerLauncher", "newerLauncher")
                );
                assert_eq!(
                    error.actions,
                    [
                        Action::Play,
                        Action::OpenInstalledLauncher,
                        Action::OpenReleases
                    ]
                );
                assert_eq!(fs::read_to_string(settings_path(&root)).unwrap(), LATER);
                assert_eq!(snapshot(&root).unwrap(), before);
            }
            // Without the installation's launcher copy the refusal offers no way to open it, as
            // the folder offers none.
            fs::remove_file(root.join(gdl_install::installed_launcher_name(platform()))).unwrap();
            let before = snapshot(&root).unwrap();
            let error = session.launch_settings_set(&root, true).unwrap_err();
            assert_eq!(error.actions, [Action::Play, Action::OpenReleases]);
            assert_eq!(snapshot(&root).unwrap(), before);
        }

        #[test]
        fn launch_settings_set_refuses_a_folder_not_given() {
            let dir = tempfile::tempdir().unwrap();
            let root = installed(&dir.path().join("game")).root;
            let session = session(dir.path(), &dir.path().join("elsewhere"));
            // Reading a folder gives no leave to change it.
            session.folder_open(&root, Purpose::Installation).unwrap();
            let before = snapshot(&root).unwrap();
            for on in [false, true] {
                assert_eq!(
                    session.launch_settings_set(&root, on).unwrap_err().rule,
                    "pathNotGiven"
                );
            }
            for path in ["relative", r"\\?\C:\game", "/bad\0path"] {
                assert_eq!(
                    session
                        .launch_settings_set(Path::new(path), true)
                        .unwrap_err()
                        .rule,
                    "pathRefused"
                );
            }
            assert_eq!(snapshot(&root).unwrap(), before);
            assert!(!settings_path(&root).exists());
        }

        #[test]
        fn launch_settings_set_refuses_a_folder_without_this_launchers_installation() {
            let dir = tempfile::tempdir().unwrap();
            let empty = dir.path().join("empty");
            fs::create_dir(&empty).unwrap();
            let other = dir.path().join("other");
            fs::create_dir(&other).unwrap();
            make_alpha_markers(&other, &["installation.json"]).unwrap();
            let later = installed(&dir.path().join("later"));
            later
                .write_receipt(&json!({"schema": 2, "minLauncher": MIN_LAUNCHER}))
                .unwrap();
            let newer = dir.path().join("newer");
            InstallFixture::write(&newer, runtime("1.0.1")).unwrap();
            let session = session(dir.path(), &empty);
            for (root, mode) in [
                (empty.as_path(), Mode::Install),
                (other.as_path(), Mode::OtherInstallerFolder),
                (later.root.as_path(), Mode::Invalid),
                (newer.as_path(), Mode::OlderLauncher),
            ] {
                session.given(root);
                let view = session.folder_open(root, Purpose::Installation).unwrap();
                assert_eq!(view.mode, mode, "{}", root.display());
                assert!(!view.can_change);
                let made = root.join(STATE_DIR).exists();
                let before = snapshot(root).unwrap();
                let error = session.launch_settings_set(root, true).unwrap_err();
                assert_eq!(
                    (error.code, error.rule),
                    ("internal", "notChangeable"),
                    "{}",
                    root.display()
                );
                assert_eq!(snapshot(root).unwrap(), before, "{}", root.display());
                assert_eq!(root.join(STATE_DIR).exists(), made);
            }
            assert!(!empty.join(STATE_DIR).exists() && !other.join(STATE_DIR).exists());
            // A folder that is not there is never made.
            let absent = dir.path().join("absent");
            session.given(&absent);
            assert_eq!(
                session.launch_settings_set(&absent, true).unwrap_err().rule,
                "notChangeable"
            );
            assert!(!absent.exists());
        }
    }

    pub(crate) fn shapes() -> Value {
        let inspection = crate::view::tests::inspection();
        let folder = mode::folder_view(&inspection, &FolderFacts::default(), Purpose::Installation);
        let after = AfterUpdateView::from(&AfterUpdate {
            previous: Previous::Exited {
                waited: Duration::from_millis(250),
            },
            swept: Some(RetiredSweep {
                removed: vec!["retired-launcher-1.0.0-AbC123xy.exe".into()],
                kept: Vec::new(),
                lock_busy: false,
            }),
            waited_from: Instant::now(),
        });
        let view = SessionView {
            launcher: LauncherView {
                version: VERSION.into(),
                commit: Some("0123456789abcdef"),
                platform: Some("windows-x64"),
                web_engine: Some("120.0.2210.91".into()),
                features: &["test-hooks"],
                automatic_updates: true,
            },
            prefs: PrefsView {
                writable: true,
                read_only: false,
                text_size: 1.25,
                text_sizes: TEXT_SIZES.to_vec(),
                show_expansions: false,
            },
            installations: vec![KnownInstallationView {
                path: folder.path.clone(),
                state: KnownState::Installed,
                last_used: Some("2023-11-14T22:13:20Z".into()),
            }],
            start: folder,
            started_by: StartedBy::Directory,
            hint: "afterUpdate",
            after_update: Some(after.clone()),
            paths: vec![r"C:\Dumps\synthetic.iso".into()],
            expansions_shown: false,
            game: GameState::default(),
            job: None,
            offered: None,
        };
        json!({
            "SessionView": view,
            "AfterUpdateView": after,
            "AutomaticUpdatesView": crate::view::folder::AutomaticUpdatesView {
                on: true,
                can_change: true,
            },
        })
    }

    mod events {
        use std::sync::Weak;

        use super::*;
        use crate::job::{ProgressScope, Unit};

        #[cfg(feature = "test-hooks")]
        pub(super) const NEXT_VERSION: &str = "1.0.1";

        #[cfg(feature = "test-hooks")]
        fn next_launcher() -> Vec<u8> {
            let old = runtime(VERSION);
            let runtime = old.next(NEXT_VERSION);
            assert_eq!(old.executable, runtime.executable);
            assert_eq!(
                old.files.iter().find(|(name, _)| *name == old.executable),
                runtime
                    .files
                    .iter()
                    .find(|(name, _)| *name == runtime.executable),
                "a real update fixture must leave the executable unchanged",
            );
            let mut bytes = if cfg!(windows) { tiny_pe() } else { tiny_elf() };
            append_sections(&mut bytes, &[(RUNTIME_SECTION, &runtime.zip())], 0);
            bytes
        }

        /// Keeping the game's executable unchanged makes a real update skip its probe and shell
        /// notification; every changed file and the installed launcher stays in the fixture.
        #[cfg(feature = "test-hooks")]
        pub(super) fn bundled_update(root: &Path, folder: &Path) -> Session {
            use gdl_fixtures::LoopbackServer;

            fs::create_dir_all(root).unwrap();
            installed(folder);
            let path = root.join("bundled-launcher");
            fs::write(&path, next_launcher()).unwrap();
            let server = LoopbackServer::start().unwrap();
            let mut inputs = env(root);
            inputs.running = Version::parse(NEXT_VERSION).unwrap();
            inputs.feed = FeedConfig::loopback(&server.base(), NEXT_VERSION).unwrap();
            inputs.own = Sections::of_path(&path);
            inputs.own_path = Some(path);
            let session = Session::new(
                inputs,
                &WindowArgs {
                    directory: Some(folder.to_owned()),
                    ..WindowArgs::default()
                },
                StartHint::None,
            );
            *lock(&session.shared.check) = Some(UpdateCheck::new(
                updating::seconds(now()),
                &session.shared.running,
                platform(),
                Answer::UpToDate,
            ));
            session.given(folder);
            session
        }

        /// These expectations describe the library's cancellation boundary independently of the
        /// phase specifications that the session sends to the page.
        fn phase_contract(kind: JobKind, id: &str) -> (Unit, bool) {
            match id {
                "recoverInstall" | "recoverUpdate" | "recoverExpansion" | "finishCleanup"
                | "publish" | "swap" | "cleanup" | "remove" | "toggle" | "adopt" | "forget" => {
                    (Unit::None, false)
                }
                "checkInstalled" => (
                    Unit::None,
                    matches!(
                        kind,
                        JobKind::Update | JobKind::ExpansionInstall | JobKind::Verify
                    ),
                ),
                "checkGame" if kind == JobKind::Update => (Unit::None, true),
                "checkDisc" | "prepare" | "getRuntime" | "copyDiscFiles" | "personalise"
                | "copyLauncher" | "checkGame" | "download" | "verifyDownload" | "stage"
                | "readCartridge" | "readDisc" | "unpack" | "check" | "verify" => {
                    (Unit::Bytes, true)
                }
                other => panic!("unrecognised phase {other} for {kind:?}"),
            }
        }

        fn announced(kind: JobKind, expected: &[&'static str]) -> Vec<&'static str> {
            let recovery = [
                "recoverInstall",
                "recoverUpdate",
                "recoverExpansion",
                "finishCleanup",
            ];
            if kind == JobKind::Recover {
                return recovery.to_vec();
            }
            if kind == JobKind::Install {
                let mut all = recovery.to_vec();
                all.extend(["checkDisc", "prepare", "getRuntime", "copyDiscFiles"]);
                if cfg!(windows) {
                    all.push("personalise");
                }
                all.extend(["copyLauncher", "checkGame", "publish"]);
                return all;
            }
            let mut all = vec!["checkInstalled"];
            all.extend(recovery);
            all.extend(
                expected
                    .iter()
                    .copied()
                    .filter(|id| *id != "checkInstalled" && !recovery.contains(id)),
            );
            all
        }

        /// Check the wire order separately from the list that the worker announced.
        fn phases(events: &[JobEvent], kind: JobKind, expected: &[&'static str]) {
            let JobEvent::Started {
                job,
                phases,
                progress,
                ..
            } = events.first().unwrap()
            else {
                panic!("a worker must announce its phase specifications first");
            };
            assert_eq!(*job, kind);
            assert_eq!(
                phases.iter().map(|phase| phase.id).collect::<Vec<_>>(),
                announced(kind, expected)
            );
            assert_eq!(
                *progress,
                if kind == JobKind::Install {
                    ProgressScope::Job
                } else {
                    ProgressScope::Phase
                }
            );
            let mut seen = std::collections::HashSet::new();
            for phase in phases {
                assert!(seen.insert(phase.id), "duplicate phase specification");
                assert_eq!(
                    (phase.unit, phase.cancellable),
                    phase_contract(kind, phase.id),
                    "{kind:?}: {}",
                    phase.id
                );
            }
            let mut current_unit = None;
            let mut held = false;
            for event in events {
                match event {
                    JobEvent::Phase { unit, .. } => {
                        assert!(!held, "a held worker must resume before another phase");
                        current_unit = Some(*unit);
                    }
                    JobEvent::Progress {
                        done, total, unit, ..
                    } => {
                        assert!(!held, "a held worker must resume before advancing");
                        assert_eq!(current_unit, Some(*unit));
                        assert!(*done <= *total);
                    }
                    JobEvent::Hold { .. } => {
                        assert!(!held, "one hold cannot start twice");
                        held = true;
                    }
                    JobEvent::Resumed => {
                        assert!(held, "a worker cannot resume before holding");
                        held = false;
                    }
                    JobEvent::Finished {
                        outcome: Outcome::Cancelled,
                        error,
                        ..
                    } => {
                        assert!(error.is_none(), "cancellation is not a displayed error");
                    }
                    JobEvent::Finished {
                        outcome: Outcome::Succeeded,
                        ..
                    } => {
                        assert!(
                            !held,
                            "a held job cannot finish successfully without resuming"
                        );
                    }
                    _ => {}
                }
            }
            let actual: Vec<_> = events
                .iter()
                .filter_map(|event| match event {
                    JobEvent::Phase {
                        id,
                        cancellable,
                        unit,
                    } => {
                        let spec = phases
                            .iter()
                            .find(|phase| phase.id == *id)
                            .expect("a library phase must be planned");
                        assert_eq!((*cancellable, *unit), (spec.cancellable, spec.unit));
                        Some(*id)
                    }
                    _ => None,
                })
                .collect();
            assert_eq!(actual, expected);
            assert_eq!(
                events
                    .iter()
                    .filter(|event| matches!(event, JobEvent::Started { .. }))
                    .count(),
                1
            );
            assert_eq!(
                events
                    .iter()
                    .filter(|event| matches!(event, JobEvent::Finished { .. }))
                    .count(),
                1
            );
            assert!(matches!(events.last(), Some(JobEvent::Finished { .. })));
            let expected_notices = match events.last().unwrap() {
                JobEvent::Finished {
                    result:
                        Some(
                            JobResult::Installed { notices, .. }
                            | JobResult::Updated { notices, .. }
                            | JobResult::ExpansionInstalled { notices, .. }
                            | JobResult::ExpansionRemoved { notices, .. }
                            | JobResult::ExpansionSwitched { notices, .. }
                            | JobResult::ExpansionChecked { notices, .. }
                            | JobResult::ExpansionRecorded { notices, .. },
                        ),
                    ..
                } => notices.as_slice(),
                _ => &[],
            };
            let notices: Vec<_> = events
                .iter()
                .filter_map(|event| match event {
                    JobEvent::Notice { notice } => Some(notice),
                    _ => None,
                })
                .collect();
            assert_eq!(notices, expected_notices.iter().collect::<Vec<_>>());
            let notice_start = events.len() - expected_notices.len() - 1;
            assert!(
                events[notice_start..events.len() - 1]
                    .iter()
                    .all(|event| matches!(event, JobEvent::Notice { .. }))
            );
        }

        fn succeeded(events: &[JobEvent], expected: ChangesView) -> &JobResult {
            match events.last().unwrap() {
                JobEvent::Finished {
                    outcome: Outcome::Succeeded,
                    changes,
                    result: Some(result),
                    error: None,
                } => {
                    assert_eq!(*changes, expected);
                    result
                }
                other => panic!("job did not succeed: {other:?}"),
            }
        }

        /// A committed removal still owns its retired tree and journal until recovery cleans it.
        fn pending_expansion_cleanup(folder: &Path, expansion: Expansion) -> (PathBuf, PathBuf) {
            use gdl_install::expansions::{EXTRACTED, journal_name, retired_prefix};

            let name = format!("{}AbC123xy", retired_prefix(expansion));
            let retired = folder.join(STATE_DIR).join(&name);
            fs::create_dir_all(retired.join(EXTRACTED)).unwrap();
            fs::write(retired.join(EXTRACTED).join("old.txt"), b"retired").unwrap();
            let journal = journal_path(folder, journal_name(expansion));
            write_journal(
                folder,
                journal_name(expansion),
                &json!({
                    "schema": JOURNAL_SCHEMA,
                    "minLauncher": MIN_LAUNCHER,
                    "phase": "committed",
                    "change": "remove",
                    "platform": expansion.as_str(),
                    "retired": name,
                    "retire": [EXTRACTED],
                    "publish": [],
                    "madeFolder": false
                }),
            );
            (journal, retired)
        }

        #[test]
        fn install_events_preserve_the_library_phase_sequence() {
            // The public installer has no shell or system-query seam. The fixture reports the
            // library's staging sequence while publication stays inside this temporary folder.
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            let (session, source) = install_session(dir.path(), &folder);
            session.open().unwrap();
            let plan = session.plan_install(&source, &folder).unwrap();
            let events = run(&session, &plan.plan_id);
            let mut expected = vec!["checkDisc", "prepare", "getRuntime", "copyDiscFiles"];
            if cfg!(windows) {
                expected.push("personalise");
            }
            expected.extend(["copyLauncher", "checkGame", "publish"]);
            phases(&events, JobKind::Install, &expected);
            assert!(matches!(
                succeeded(&events, ChangesView::Committed),
                JobResult::Installed { .. }
            ));
        }

        struct StopBeforeJudging {
            session: Weak<Session>,
            heard: Heard,
            job: Mutex<Option<JobId>>,
        }

        impl JobSink for StopBeforeJudging {
            fn send(&self, event: &JobEvent) {
                self.heard.send(event);
                match event {
                    JobEvent::Started { job_id, .. } => *lock(&self.job) = Some(job_id.clone()),
                    JobEvent::Phase {
                        id: "checkDisc", ..
                    } => {
                        let session = self.session.upgrade().unwrap();
                        let job = lock(&self.job).clone().unwrap();
                        assert!(session.cancel(&job).unwrap());
                    }
                    _ => {}
                }
            }
        }

        fn install_before_judging(
            plan: &InstallPlan,
            image: &mut GameCubeImage,
            sections: &mut Sections<File>,
            record: &mut dyn FolderRecord,
            job: &Job<'_>,
        ) -> Result<Installed, InstallFailure> {
            struct FirstPhase<'a> {
                cancel: &'a gdl_files::Cancel,
                progress: &'a dyn gdl_files::Progress,
            }
            impl gdl_files::Progress for FirstPhase<'_> {
                fn phase(&self, phase: gdl_files::PhaseId) {
                    assert_eq!(phase, gdl_install::CHECK_DISC);
                    self.progress.phase(phase);
                    // A callback failure must not let the real worker reach system queries.
                    assert!(
                        self.cancel.check().is_err(),
                        "the sink did not stop the install"
                    );
                }
                fn advance(&self, _: u64, _: u64, _: Option<&gdl_files::RelPath>) {
                    panic!("the install must stop before reporting work");
                }
            }
            let progress = FirstPhase {
                cancel: job.cancel,
                progress: job.progress,
            };
            gdl_install::install_game(
                plan,
                image,
                sections,
                record,
                &Job {
                    cancel: job.cancel,
                    progress: &progress,
                },
            )
        }

        #[test]
        fn the_real_install_can_be_stopped_before_it_reads_system_destination_settings() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            let (mut session, source) = install_session(dir.path(), &folder);
            Arc::get_mut(&mut session.shared).unwrap().installer = install_before_judging;
            let session = Arc::new(session);
            session.open().unwrap();
            let plan = session.plan_install(&source, &folder).unwrap();
            let sink = Arc::new(StopBeforeJudging {
                session: Arc::downgrade(&session),
                heard: Heard::default(),
                job: Mutex::new(None),
            });
            // begin(CHECK_DISC) tells the sink and checks cancellation before judging the folder.
            session.start(&plan.plan_id, sink.clone()).unwrap();
            assert!(session.wait_idle(WAIT));
            let events = sink.heard.events();
            phases(&events, JobKind::Install, &["checkDisc"]);
            assert!(matches!(
                events.last(),
                Some(JobEvent::Finished {
                    outcome: Outcome::Cancelled,
                    changes: ChangesView::None,
                    result: None,
                    error: None,
                })
            ));
            assert!(!folder.exists());
            assert!(session.shared.prefs.read().installations.is_empty());
        }

        #[test]
        fn recover_events_come_in_the_librarys_order() {
            let dir = tempfile::tempdir().unwrap();
            let fresh = dir.path().join("fresh");
            staged_rollback(&fresh);
            let session = super::session(&dir.path().join("fresh-session"), &fresh);
            session.open().unwrap();
            let plan = session.plan_recover(&fresh).unwrap();
            let events = run(&session, &plan.plan_id);
            phases(&events, JobKind::Recover, &["recoverInstall"]);
            assert!(recovered(&events).0.worth_telling);

            let folder = dir.path().join("installed");
            let fixture = installed(&folder);
            fs::create_dir(folder.join(STATE_DIR).join(UPDATE_STAGE)).unwrap();
            let mut next = fixture.receipt();
            next["version"] = json!("1.0.1");
            next["launcher"]["sha256"] = json!("a".repeat(64));
            update_journal(&fixture, "rollingBack", VERSION, "1.0.1", next);
            let session = super::session(&dir.path().join("update-session"), &folder);
            session.open().unwrap();
            let plan = session.plan_recover(&folder).unwrap();
            let events = run(&session, &plan.plan_id);
            phases(
                &events,
                JobKind::Recover,
                &["recoverUpdate", "finishCleanup"],
            );
            assert!(matches!(
                recovered(&events).0.update,
                UpdateRecoveryView::RolledBack { .. }
            ));
            assert_eq!(session.open().unwrap().start.mode, Mode::Launch);
        }

        #[test]
        fn recovery_reports_both_expansion_cleanups_before_its_final_cleanup() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            let fixture = installed(&folder);
            fs::create_dir(folder.join(STATE_DIR).join(UPDATE_STAGE)).unwrap();
            let mut next = fixture.receipt();
            next["version"] = json!("1.0.1");
            next["launcher"]["sha256"] = json!("a".repeat(64));
            update_journal(&fixture, "rollingBack", VERSION, "1.0.1", next);
            let n64 = pending_expansion_cleanup(&folder, Expansion::N64);
            let dreamcast = pending_expansion_cleanup(&folder, Expansion::Dreamcast);
            let session = super::session(dir.path(), &folder);
            session.open().unwrap();
            let plan = session.plan_recover(&folder).unwrap();
            let events = run(&session, &plan.plan_id);
            phases(
                &events,
                JobKind::Recover,
                &[
                    "recoverUpdate",
                    "recoverExpansion",
                    "recoverExpansion",
                    "finishCleanup",
                ],
            );
            assert!(matches!(
                succeeded(&events, ChangesView::Committed),
                JobResult::Recovered { .. }
            ));
            let recovered = recovered(&events).0;
            assert!(matches!(
                recovered.update,
                UpdateRecoveryView::RolledBack { .. }
            ));
            assert!(matches!(recovered.n64, ExpansionRecoveryView::CleanedUp));
            assert!(matches!(
                recovered.dreamcast,
                ExpansionRecoveryView::CleanedUp
            ));
            for (journal, retired) in [n64, dreamcast] {
                assert!(!journal.exists());
                assert!(!retired.exists());
            }
        }

        #[test]
        fn a_recovery_hold_resumes_before_work_or_finishes_cancelled_without_an_error() {
            for cancel in [false, true] {
                let dir = tempfile::tempdir().unwrap();
                let folder = dir.path().join("install");
                installed(&folder);
                let (journal, retired) = pending_expansion_cleanup(&folder, Expansion::N64);
                let session = super::session(dir.path(), &folder);
                session.open().unwrap();
                let plan = session.plan_recover(&folder).unwrap();
                let folder_lock = InstallFolder::at(&folder).unwrap().lock().unwrap();
                let heard = Arc::new(Heard::default());
                let job = session.start(&plan.plan_id, heard.clone()).unwrap();
                let held = heard.held();
                let cancelled = cancel.then(|| session.cancel(&job));
                drop(folder_lock);
                let idle = session.wait_idle(WAIT);
                assert!(held && idle);
                let events = heard.events();
                assert_eq!(
                    events
                        .iter()
                        .filter(|event| matches!(event, JobEvent::Hold { .. }))
                        .count(),
                    1
                );
                if let Some(cancelled) = cancelled {
                    assert!(cancelled.unwrap());
                    phases(&events, JobKind::Recover, &[]);
                    assert!(matches!(
                        events.last(),
                        Some(JobEvent::Finished {
                            outcome: Outcome::Cancelled,
                            changes: ChangesView::Kept,
                            result: None,
                            error: None,
                        })
                    ));
                    assert!(journal.exists() && retired.exists());
                } else {
                    phases(
                        &events,
                        JobKind::Recover,
                        &["recoverExpansion", "finishCleanup"],
                    );
                    succeeded(&events, ChangesView::Committed);
                    assert_eq!(
                        events
                            .iter()
                            .filter(|event| matches!(event, JobEvent::Resumed))
                            .count(),
                        1
                    );
                    assert!(!journal.exists() && !retired.exists());
                }
            }
        }

        #[cfg(feature = "test-hooks")]
        fn assert_updated(
            events: &[JobEvent],
            folder: &Path,
            recovered_cleanup: bool,
            executable: &[u8],
        ) {
            let JobResult::Updated {
                from,
                to,
                probed,
                recovered,
                ..
            } = succeeded(events, ChangesView::Committed)
            else {
                panic!("the update must publish its changed runtime files");
            };
            assert_eq!(from, VERSION);
            assert_eq!(to, NEXT_VERSION);
            assert!(!probed, "an unchanged executable must not start a process");
            if recovered_cleanup {
                assert!(matches!(recovered.n64, ExpansionRecoveryView::CleanedUp));
            } else {
                assert!(matches!(recovered.n64, ExpansionRecoveryView::Nothing));
            }
            let next = runtime(VERSION).next(NEXT_VERSION);
            for (name, bytes) in &next.files {
                let expected = if *name == next.executable {
                    executable
                } else {
                    bytes
                };
                assert_eq!(fs::read(folder.join(name)).unwrap(), expected, "{name}");
            }
            assert!(!folder.join("shaders/test.spv").exists());
        }

        #[cfg(feature = "test-hooks")]
        #[test]
        fn bundled_update_events_follow_the_real_library_with_and_without_recovery_work() {
            for pending in [false, true] {
                let dir = tempfile::tempdir().unwrap();
                let folder = dir.path().join("install");
                let session = bundled_update(dir.path(), &folder);
                let executable = fs::read(folder.join(runtime(VERSION).executable)).unwrap();
                let plan = session.plan_update(&folder, UpdateFrom::Auto).unwrap();
                let cleanup = pending.then(|| pending_expansion_cleanup(&folder, Expansion::N64));
                let events = run(&session, &plan.plan_id);
                // Updates carry recovered outcomes while the library suppresses recovery phases.
                phases(
                    &events,
                    JobKind::Update,
                    &[
                        "checkInstalled",
                        "verifyDownload",
                        "stage",
                        "checkGame",
                        "swap",
                        "cleanup",
                    ],
                );
                assert_updated(&events, &folder, pending, &executable);
                if let Some((journal, retired)) = cleanup {
                    assert!(!journal.exists());
                    assert!(!retired.exists());
                }
            }
        }

        /// Serves the release of NEXT_VERSION from `server`, signed with the test key: the feed's
        /// page naming it, and its launcher file, checksums and signature, whose targets it gives.
        /// The launcher file leaves the game's executable as it is, as `next_launcher` makes it.
        #[cfg(feature = "test-hooks")]
        pub(super) fn serve_next_release(server: &gdl_fixtures::LoopbackServer) -> Vec<String> {
            use gdl_fixtures::{ReleaseRow, Reply, TarEntry, page, sign_with_test_key, tar_gz};
            use gdl_release::{checksums_asset, linux_member};

            let version = Version::parse(NEXT_VERSION).unwrap();
            let launcher = next_launcher();
            let asset = if cfg!(windows) {
                launcher
            } else {
                tar_gz(&[TarEntry::File {
                    name: &linux_member(&version),
                    data: &launcher,
                }])
            };
            let unsigned = ReleaseRow::new_line(
                &server.base(),
                NEXT_VERSION,
                platform().as_str(),
                &asset,
                None,
            );
            let checksums = unsigned.checksum_list();
            let comment = format!(
                "timestamp:1764003600\tfile:{}\tversion:{NEXT_VERSION}",
                checksums_asset(&version, platform()),
            );
            let signature = sign_with_test_key(&checksums, &comment).into_bytes();
            let row = ReleaseRow::new_line(
                &server.base(),
                NEXT_VERSION,
                platform().as_str(),
                &asset,
                Some(&signature),
            );
            server.route(
                &releases_page(),
                Reply::ok(page(std::slice::from_ref(&row))),
            );
            let base = server.base();
            row.assets
                .iter()
                .zip([asset, checksums, signature])
                .map(|(asset, bytes)| {
                    let target = asset
                        .url
                        .as_str()
                        .unwrap()
                        .strip_prefix(base.trim_end_matches('/'))
                        .unwrap()
                        .to_owned();
                    server.route(&target, Reply::ok(bytes));
                    target
                })
                .collect()
        }

        #[cfg(feature = "test-hooks")]
        #[test]
        fn signed_release_update_events_include_download_before_verification_and_staging() {
            use gdl_fixtures::LoopbackServer;

            for pending in [false, true] {
                let dir = tempfile::tempdir().unwrap();
                let folder = dir.path().join("install");
                installed(&folder);
                let executable = fs::read(folder.join(runtime(VERSION).executable)).unwrap();
                let server = LoopbackServer::start().unwrap();
                serve_next_release(&server);
                let mut inputs = env(dir.path());
                inputs.feed = FeedConfig::loopback(&server.base(), VERSION).unwrap();
                let session = Session::new(inputs, &WindowArgs::default(), StartHint::None);
                session.given(&folder);
                let plan = session.plan_update(&folder, UpdateFrom::Auto).unwrap();
                let cleanup = pending.then(|| pending_expansion_cleanup(&folder, Expansion::N64));
                let events = run(&session, &plan.plan_id);
                phases(
                    &events,
                    JobKind::Update,
                    &[
                        "checkInstalled",
                        "download",
                        "verifyDownload",
                        "stage",
                        "checkGame",
                        "swap",
                        "cleanup",
                    ],
                );
                assert_updated(&events, &folder, pending, &executable);
                assert_eq!(server.requests().len(), 4);
                if let Some((journal, retired)) = cleanup {
                    assert!(!journal.exists());
                    assert!(!retired.exists());
                }
            }
        }

        #[cfg(feature = "test-hooks")]
        fn expansion_dump(root: &Path, expansion: ExpansionId) -> PathBuf {
            use gdl_fixtures::{DiscSet, Edc, expansion_rom};

            fs::create_dir_all(root).unwrap();
            match expansion {
                ExpansionId::N64 => {
                    let path = root.join("synthetic.z64");
                    fs::write(&path, expansion_rom().bytes).unwrap();
                    path
                }
                ExpansionId::Dreamcast => DiscSet::full(Edc::Computed)
                    .with_audio_files()
                    .write(root)
                    .unwrap(),
            }
        }

        #[cfg(feature = "test-hooks")]
        fn expansion_events(
            session: &Session,
            folder: &Path,
            expansion: ExpansionId,
            pending: bool,
            plan: &str,
            kind: JobKind,
            work: &[&'static str],
        ) -> Vec<JobEvent> {
            let other = match expansion {
                ExpansionId::N64 => Expansion::Dreamcast,
                ExpansionId::Dreamcast => Expansion::N64,
            };
            let cleanup = pending.then(|| pending_expansion_cleanup(folder, other));
            let events = run(session, plan);
            // Expansion workers recover under checkInstalled without announcing recovery phases.
            let mut expected = vec!["checkInstalled"];
            expected.extend_from_slice(work);
            phases(&events, kind, &expected);
            succeeded(&events, ChangesView::Committed);
            if let Some((journal, retired)) = cleanup {
                assert!(!journal.exists());
                assert!(!retired.exists());
            }
            events
        }

        #[cfg(feature = "test-hooks")]
        #[test]
        fn every_expansion_job_follows_its_library_order_after_any_initial_recovery() {
            use crate::view::input::TreeNameView;
            use gdl_fixtures::{MapKind, map_at};
            use gdl_install::catalog::{GAME_ASSETS, levels_of};
            use gdl_install::expansions::{EXPANSION_RECEIPT, EXTRACTED, EXTRACTED_OFF};

            for expansion in [ExpansionId::N64, ExpansionId::Dreamcast] {
                for pending in [false, true] {
                    let dir = tempfile::tempdir().unwrap();
                    let folder = dir.path().join("install");
                    installed(&folder);
                    let session = super::session(dir.path(), &folder);
                    session.given(&folder);
                    let dump = expansion_dump(&dir.path().join("dump"), expansion);
                    let map_kind = match expansion {
                        ExpansionId::N64 => MapKind::N64,
                        ExpansionId::Dreamcast => MapKind::Dreamcast,
                    };
                    let shadow = map_at(
                        &folder.join(GAME_ASSETS).join(levels_of(expansion.into())),
                        "stray",
                        map_kind,
                    )
                    .unwrap();
                    let plan = session.plan_expansion(&folder, expansion, &dump).unwrap();
                    let read = match expansion {
                        ExpansionId::N64 => "readCartridge",
                        ExpansionId::Dreamcast => "readDisc",
                    };
                    let events = expansion_events(
                        &session,
                        &folder,
                        expansion,
                        pending,
                        &plan.plan_id,
                        JobKind::ExpansionInstall,
                        &[read, "unpack", "check", "publish", "cleanup"],
                    );
                    assert!(
                        matches!(succeeded(&events, ChangesView::Committed), JobResult::ExpansionInstalled { change: "add", notices, .. } if notices.len() == 1 && notices[0].rule == "shadowed")
                    );
                    assert!(
                        events
                            .iter()
                            .any(|event| matches!(event, JobEvent::Progress { .. }))
                    );
                    fs::remove_file(shadow.join(map_kind.world_file())).unwrap();
                    fs::remove_file(shadow.join(map_kind.objects_file())).unwrap();
                    for (request, kind, work) in [
                        (
                            ChangeRequestView::Check { tree: None },
                            JobKind::Verify,
                            &["verify"][..],
                        ),
                        (
                            ChangeRequestView::Forget,
                            JobKind::ExpansionForget,
                            &["forget"][..],
                        ),
                        (
                            ChangeRequestView::Enable { enabled: false },
                            JobKind::ExpansionToggle,
                            &["toggle"][..],
                        ),
                    ] {
                        let plan = session
                            .plan_expansion_change(&folder, expansion, request)
                            .unwrap();
                        let events = expansion_events(
                            &session,
                            &folder,
                            expansion,
                            pending,
                            &plan.plan_id,
                            kind,
                            work,
                        );
                        let result = succeeded(&events, ChangesView::Committed);
                        match kind {
                            JobKind::Verify => assert!(
                                matches!(result, JobResult::ExpansionChecked { checked, .. } if checked.intact && checked.recorded)
                            ),
                            JobKind::ExpansionForget => assert!(
                                matches!(result, JobResult::ExpansionRecorded { card, .. } if !card.receipt.as_ref().unwrap().remembers_dump)
                            ),
                            JobKind::ExpansionToggle => assert!(matches!(
                                result,
                                JobResult::ExpansionSwitched {
                                    tree: TreeNameView::Off,
                                    renamed: true,
                                    ..
                                }
                            )),
                            _ => unreachable!(),
                        }
                    }
                    let expansion_folder = folder.join(Expansion::from(expansion).as_str());
                    fs::create_dir(expansion_folder.join(EXTRACTED)).unwrap();
                    fs::write(expansion_folder.join(EXTRACTED).join("other.txt"), b"other")
                        .unwrap();
                    let keep = session
                        .plan_expansion_change(
                            &folder,
                            expansion,
                            ChangeRequestView::Keep {
                                tree: TreeNameView::Off,
                            },
                        )
                        .unwrap();
                    let events = expansion_events(
                        &session,
                        &folder,
                        expansion,
                        pending,
                        &keep.plan_id,
                        JobKind::ExpansionRemove,
                        &["verify", "remove", "cleanup"],
                    );
                    assert!(
                        matches!(succeeded(&events, ChangesView::Committed), JobResult::ExpansionRemoved { retired, checked: Some(checked), .. } if retired == &[EXTRACTED] && checked.intact)
                    );
                    assert!(!expansion_folder.join(EXTRACTED).exists());
                    assert!(expansion_folder.join(EXTRACTED_OFF).is_dir());
                    fs::remove_file(expansion_folder.join(EXPANSION_RECEIPT)).unwrap();
                    let adopt = session
                        .plan_expansion_change(&folder, expansion, ChangeRequestView::Adopt)
                        .unwrap();
                    let events = expansion_events(
                        &session,
                        &folder,
                        expansion,
                        pending,
                        &adopt.plan_id,
                        JobKind::ExpansionAdopt,
                        &["verify", "adopt"],
                    );
                    assert!(
                        matches!(succeeded(&events, ChangesView::Committed), JobResult::ExpansionRecorded { card, .. } if card.state == "off")
                    );
                    let remove = session
                        .plan_expansion_change(&folder, expansion, ChangeRequestView::Remove)
                        .unwrap();
                    let events = expansion_events(
                        &session,
                        &folder,
                        expansion,
                        pending,
                        &remove.plan_id,
                        JobKind::ExpansionRemove,
                        &["remove", "cleanup"],
                    );
                    assert!(
                        matches!(succeeded(&events, ChangesView::Committed), JobResult::ExpansionRemoved { card, .. } if card.state == "absent")
                    );
                }
            }
        }
    }

    mod flows {
        use super::*;

        #[cfg(feature = "test-hooks")]
        const INTERRUPTED_INSTALL_DEADLINE: Duration = Duration::from_secs(30);
        #[cfg(feature = "test-hooks")]
        const INTERRUPTED_INSTALL_JOIN: Duration = Duration::from_secs(40);
        #[cfg(feature = "test-hooks")]
        const CHILD_POLL: Duration = Duration::from_millis(10);

        #[test]
        fn a_first_start_opens_install_mode_on_the_default_folder() {
            let dir = tempfile::tempdir().unwrap();
            let environment = env(dir.path());
            let expected = environment
                .home
                .join(startup::GAMES_FOLDER)
                .join(startup::DEFAULT_FOLDER);
            let session = Session::new(environment, &WindowArgs::default(), StartHint::None);
            let opened = session.open().unwrap();
            assert_eq!(opened.started_by, StartedBy::Default);
            assert_eq!(opened.start.path, shown(&expected));
            assert_eq!(opened.start.mode, Mode::Install);
            assert!(!opened.start.can_play && !opened.start.can_change);
            assert!(opened.start.problem.is_none());
            assert!(!expected.exists());
            assert!(session.shared.prefs.read().installations.is_empty());
        }

        #[cfg(feature = "test-hooks")]
        fn with_feed(root: &Path, server: &gdl_fixtures::LoopbackServer) -> Session {
            let mut environment = env(root);
            environment.feed = FeedConfig::loopback(&server.base(), VERSION).unwrap();
            Session::new(environment, &WindowArgs::default(), StartHint::None)
        }

        #[cfg(feature = "test-hooks")]
        #[test]
        fn an_update_check_needs_no_installation_or_disc() {
            let dir = tempfile::tempdir().unwrap();
            let server = gdl_fixtures::LoopbackServer::start().unwrap();
            server.route(&releases_page(), gdl_fixtures::Reply::ok(b"[]".to_vec()));
            let session = with_feed(dir.path(), &server);
            let opened = session.open().unwrap().start;
            let status = session.update_check(None, false);
            assert_eq!(status.offer, UpdateOffer::None);
            assert!(status.error.is_none() && status.checked_at.is_some());
            assert!(status.folder.is_none() && status.installed.is_none());
            assert_eq!(status.running, VERSION);
            assert_eq!(server.requests().len(), 1);
            assert_eq!(session.open().unwrap().start, opened);
            assert!(!Path::new(&opened.path).exists());
            assert!(lock(&session.shared.own).as_ref().unwrap().is_none());
        }

        #[cfg(feature = "test-hooks")]
        #[test]
        fn an_offline_check_is_an_error_with_retry_and_keeps_the_mode() {
            let dir = tempfile::tempdir().unwrap();
            let server = gdl_fixtures::LoopbackServer::start().unwrap();
            let session = with_feed(dir.path(), &server);
            drop(server);
            let before = session.open().unwrap().start;
            let failed = session.update_check(None, true);
            assert_eq!(failed.offer, UpdateOffer::None);
            let error = failed.error.unwrap();
            assert_eq!(error.code, "net.offline");
            assert!(error.actions.contains(&crate::error::Action::Retry));
            assert_eq!(session.open().unwrap().start, before);
            assert!(lock(&session.shared.check).is_none());
            assert!(session.shared.prefs.read().update_check.is_none());
        }

        #[test]
        fn every_command_acts_on_the_folder_it_is_given() {
            let dir = tempfile::tempdir().unwrap();
            let startup = dir.path().join("startup");
            let selected = dir.path().join("selected");
            installed(&startup);
            staged_rollback(&selected);
            let session = session(dir.path(), &startup);
            assert_eq!(session.open().unwrap().start.mode, Mode::Launch);
            session.log().per_user();
            let before = snapshot(&startup).unwrap();
            session.given(&selected);
            let view = session
                .folder_open(&selected, Purpose::Installation)
                .unwrap();
            assert_eq!(view.path, shown(&selected));
            assert_eq!(view.mode, Mode::Recover);
            assert!(!view.can_play);
            let status = session.update_check(Some(&selected), false);
            assert_eq!(status.folder.as_deref(), Some(shown(&selected).as_str()));
            assert!(status.error.is_some());
            assert!(session.plan_update(&selected, UpdateFrom::Auto).is_err());
            assert!(
                session
                    .plan_expansion_change(&selected, ExpansionId::N64, ChangeRequestView::Forget)
                    .is_err()
            );
            let plan = session.plan_recover(&selected).unwrap();
            assert_eq!(plan.folder, shown(&selected));
            let events = run(&session, &plan.plan_id);
            assert_eq!(
                recovered(&events).0.install,
                InstallRecoveryView::RolledBack { kept: vec![] }
            );
            assert!(!selected.exists());
            assert_eq!(snapshot(&startup).unwrap(), before);
            let opened = session.open().unwrap().start;
            assert_eq!(opened.path, shown(&startup));
            assert_eq!(opened.mode, Mode::Launch);
        }

        #[test]
        fn an_invalid_receipt_opens_w14_and_offers_no_install() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("invalid");
            let fixture = installed(&folder);
            fixture.write_receipt(&json!({"broken": true})).unwrap();
            let before = snapshot(&folder).unwrap();
            let session = session(dir.path(), &folder);
            let opened = session.open().unwrap().start;
            assert_eq!(opened.mode, Mode::Invalid);
            assert!(!opened.can_play && !opened.can_change);
            assert_eq!(opened.inspection.state, "receiptInvalid");
            assert_eq!(opened.problem.unwrap().code, "install.receiptInvalid");
            assert!(session.plan_update(&folder, UpdateFrom::Auto).is_err());
            assert!(session.plan_recover(&folder).is_err());
            assert_eq!(snapshot(&folder).unwrap(), before);
        }

        #[test]
        fn an_older_launcher_offers_no_update_and_refuses_changes() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("newer");
            InstallFixture::write(&folder, runtime("1.0.1")).unwrap();
            let session = session(dir.path(), &folder);
            let opened = session.open().unwrap().start;
            assert_eq!(opened.mode, Mode::OlderLauncher);
            assert!(opened.can_play && !opened.can_change && opened.installed_launcher);
            let error = opened.problem.unwrap();
            assert_eq!(error.code, "launcher.older");
            assert!(
                error
                    .actions
                    .contains(&crate::error::Action::OpenInstalledLauncher)
            );
            session.log().per_user();
            let before = snapshot(&folder).unwrap();
            let checked = session.update_check(Some(&folder), true);
            assert_eq!(checked.offer, UpdateOffer::None);
            assert_eq!(checked.error.unwrap().code, "launcher.older");
            assert_eq!(
                session
                    .plan_update(&folder, UpdateFrom::Auto)
                    .unwrap_err()
                    .code,
                "launcher.older"
            );
            assert!(session.plan_recover(&folder).is_err());
            assert!(
                session
                    .plan_expansion_change(&folder, ExpansionId::N64, ChangeRequestView::Forget)
                    .is_err()
            );
            assert_eq!(snapshot(&folder).unwrap(), before);
        }

        #[cfg(feature = "test-hooks")]
        #[test]
        fn an_installation_updates_from_this_file_without_a_disc() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            let session = events::bundled_update(dir.path(), &folder);
            let view = session.folder_open(&folder, Purpose::Installation).unwrap();
            assert_eq!(view.mode, Mode::Update);
            assert!(view.can_play && view.can_change);
            let status = session.update_check(Some(&folder), false);
            assert_eq!(
                status.offer,
                UpdateOffer::Bundled {
                    version: events::NEXT_VERSION.into()
                }
            );
            let plan = session.plan_update(&folder, UpdateFrom::Auto).unwrap();
            let events = run(&session, &plan.plan_id);
            assert!(matches!(events.last(), Some(JobEvent::Finished {
                outcome: Outcome::Succeeded, changes: ChangesView::Committed,
                result: Some(JobResult::Updated { to, hand_over: false, .. }), error: None
            }) if to == events::NEXT_VERSION));
            let opened = session.folder_open(&folder, Purpose::Installation).unwrap();
            assert_eq!(opened.mode, Mode::Launch);
            assert_eq!(
                opened.inspection.installation.unwrap().version,
                events::NEXT_VERSION
            );
            assert_eq!(
                fs::read_to_string(folder.join("VERSION")).unwrap().trim(),
                events::NEXT_VERSION
            );
        }

        #[cfg(feature = "test-hooks")]
        #[test]
        fn a_plan_is_judged_again_when_its_job_starts() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            let session = events::bundled_update(dir.path(), &folder);
            let plan = session.plan_update(&folder, UpdateFrom::Auto).unwrap();
            // An existing lock file keeps the snapshot focused on the refused update's files.
            drop(InstallFolder::at(&folder).unwrap().lock().unwrap());
            let receipt = folder.join(STATE_DIR).join(RECEIPT_FILE);
            fs::write(&receipt, pretty_json(&json!({"broken": true}))).unwrap();
            let before = snapshot(&folder).unwrap();
            let events = run(&session, &plan.plan_id);
            assert!(matches!(events.last(), Some(JobEvent::Finished {
                outcome: Outcome::Failed, changes: ChangesView::None,
                result: Some(JobResult::Recovered { recovered, hand_over: false, .. }), error: Some(error)
            }) if error.code == "install.receiptInvalid"
                && recovered.install == InstallRecoveryView::Nothing
                && recovered.update == UpdateRecoveryView::Nothing
                && !recovered.worth_telling));
            assert_eq!(snapshot(&folder).unwrap(), before);
            assert_eq!(
                session
                    .folder_open(&folder, Purpose::Installation)
                    .unwrap()
                    .mode,
                Mode::Invalid
            );
        }

        #[test]
        fn a_committed_journal_that_breaks_its_rules_opens_w14() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            let fixture = installed(&folder);
            update_journal(&fixture, "committed", "0.9.0", VERSION, fixture.receipt());
            let path = journal_path(&folder, UPDATE_JOURNAL);
            let mut journal: Value = serde_json::from_slice(&fs::read(&path).unwrap()).unwrap();
            journal["publish"] = json!(["../player-file"]);
            fs::write(&path, pretty_json(&journal)).unwrap();
            let before = snapshot(&folder).unwrap();
            let session = session(dir.path(), &folder);
            let opened = session.open().unwrap().start;
            assert_eq!(opened.mode, Mode::Invalid);
            assert!(!opened.can_play && !opened.can_change);
            assert_eq!(opened.inspection.state, "journalUnreadable");
            assert_eq!(opened.problem.unwrap().code, "journal.unreadable");
            assert!(session.plan_recover(&folder).is_err());
            assert_eq!(snapshot(&folder).unwrap(), before);
        }

        #[cfg(feature = "test-hooks")]
        #[test]
        fn a_cancelled_job_keeps_the_installation_and_frees_the_slot() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            let session = events::bundled_update(dir.path(), &folder);
            let first = session.plan_update(&folder, UpdateFrom::Auto).unwrap();
            let second = session.plan_update(&folder, UpdateFrom::Auto).unwrap();
            // Windows refuses to read a held lock file even from this process.
            drop(InstallFolder::at(&folder).unwrap().lock().unwrap());
            let before = snapshot(&folder).unwrap();
            let folder_lock = InstallFolder::at(&folder).unwrap().lock().unwrap();
            let heard = Arc::new(Heard::default());
            let job = session.start(&first.plan_id, heard.clone()).unwrap();
            let held = heard.held();
            let cancelled = session.cancel(&job);
            let idle = session.wait_idle(WAIT);
            drop(folder_lock);
            assert!(held && idle && cancelled.unwrap());
            assert!(matches!(
                heard.events().last(),
                Some(JobEvent::Finished {
                    outcome: Outcome::Cancelled,
                    changes: ChangesView::None,
                    result: None,
                    error: None
                })
            ));
            assert_eq!(snapshot(&folder).unwrap(), before);
            let next = run(&session, &second.plan_id);
            assert!(matches!(
                next.last(),
                Some(JobEvent::Finished {
                    outcome: Outcome::Succeeded,
                    result: Some(JobResult::Updated { .. }),
                    ..
                })
            ));
            assert_eq!(session.open().unwrap().start.mode, Mode::Launch);
        }

        #[cfg(feature = "test-hooks")]
        /// The fixture stops during a rollback, before any receipt, so reopening exercises the
        /// real recovery without publishing an executable or notifying the desktop shell.
        fn leave_install_before_receipt(
            plan: &InstallPlan,
            _: &mut GameCubeImage,
            _: &mut Sections<File>,
            record: &mut dyn FolderRecord,
            job: &Job<'_>,
        ) -> Result<Installed, InstallFailure> {
            record.pending(&plan.destination).unwrap();
            staged_rollback(&plan.destination);
            let _folder_lock = InstallFolder::at(&plan.destination)
                .unwrap()
                .lock()
                .unwrap();
            let path = journal_path(&plan.destination, INSTALL_JOURNAL);
            let mut journal: Value = serde_json::from_slice(&fs::read(&path).unwrap()).unwrap();
            let name = journal["roots"][0].as_str().unwrap().to_owned();
            fs::rename(
                plan.destination
                    .join(STATE_DIR)
                    .join(INSTALL_STAGE)
                    .join(&name),
                plan.destination.join(&name),
            )
            .unwrap();
            journal["published"] = json!([name]);
            fs::write(&path, pretty_json(&journal)).unwrap();
            job.progress.phase(gdl_install::PUBLISH);
            fs::write(
                plan.destination.parent().unwrap().join("published"),
                b"ready",
            )
            .unwrap();
            let deadline = Instant::now() + INTERRUPTED_INSTALL_DEADLINE;
            while Instant::now() < deadline {
                std::thread::sleep(CHILD_POLL);
            }
            panic!("the parent did not end the interrupted install child");
        }

        #[cfg(feature = "test-hooks")]
        #[test]
        fn interrupted_install_child() {
            let Some(root) = std::env::var_os("GDL_SESSION_INTERRUPTED_INSTALL_TEST") else {
                return;
            };
            let root = PathBuf::from(root);
            let folder = root.join("install");
            let (mut session, source) = install_session(&root, &folder);
            Arc::get_mut(&mut session.shared).unwrap().installer = leave_install_before_receipt;
            session.open().unwrap();
            let plan = session.plan_install(&source, &folder).unwrap();
            session
                .start(&plan.plan_id, Arc::new(Heard::default()))
                .unwrap();
            assert!(session.wait_idle(INTERRUPTED_INSTALL_JOIN));
            panic!("the parent did not interrupt the install");
        }

        #[cfg(feature = "test-hooks")]
        #[test]
        fn an_install_killed_before_its_receipt_recovers_at_the_next_open() {
            let _one = crate::test_support::INTERRUPTED_CHILD
                .lock()
                .unwrap_or_else(std::sync::PoisonError::into_inner);
            let dir = tempfile::tempdir().unwrap();
            let executable = dir
                .path()
                .join(if cfg!(windows) { "child.exe" } else { "child" });
            fs::copy(std::env::current_exe().unwrap(), &executable).unwrap();
            let mut command = std::process::Command::new(&executable);
            command
                .args([
                    "--exact",
                    "session::tests::flows::interrupted_install_child",
                    "--nocapture",
                ])
                .env("GDL_SESSION_INTERRUPTED_INSTALL_TEST", dir.path())
                .current_dir(dir.path())
                .stdin(std::process::Stdio::null())
                .stdout(std::process::Stdio::null())
                .stderr(std::process::Stdio::null());
            let mut child = gdl_fixtures::TestChild::spawn_hidden(&mut command).unwrap();
            let marker = dir.path().join("published");
            let deadline = Instant::now() + WAIT;
            while !marker.exists() && Instant::now() < deadline {
                assert!(
                    child.try_wait().unwrap().is_none(),
                    "install child ended before publication"
                );
                std::thread::sleep(CHILD_POLL);
            }
            assert!(marker.is_file(), "install child did not reach publication");
            let folder = dir.path().join("install");
            assert!(!folder.join(STATE_DIR).join(RECEIPT_FILE).exists());
            // The guard ends and reaps only the process this test started.
            drop(child);
            let session = session(dir.path(), &folder);
            assert_eq!(session.open().unwrap().start.mode, Mode::Recover);
            let plan = session.plan_recover(&folder).unwrap();
            let events = run(&session, &plan.plan_id);
            assert_eq!(
                recovered(&events).0.install,
                InstallRecoveryView::RolledBack { kept: vec![] }
            );
            assert!(!folder.exists());
            assert_eq!(session.open().unwrap().start.mode, Mode::Install);
            assert!(session.shared.prefs.read().installations.is_empty());
            assert!(!logs(&dir.path().join("local").join("logs")).is_empty());
            assert_eq!(
                session.plan_recover(&folder).unwrap_err().rule,
                "notRecoverable"
            );
        }

        #[test]
        fn an_install_ends_in_launch_mode_and_consumes_its_plan() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            let (session, source) = install_session(dir.path(), &folder);
            assert_eq!(session.open().unwrap().start.mode, Mode::Install);
            let plan = session.plan_install(&source, &folder).unwrap();
            assert!(plan.ready && !folder.exists());
            let events = run(&session, &plan.plan_id);
            assert!(
                matches!(events.last(), Some(JobEvent::Finished { outcome: Outcome::Succeeded,
                changes: ChangesView::Committed, result: Some(JobResult::Installed { version, .. }), error: None }) if version == VERSION)
            );
            assert_eq!(session.open().unwrap().start.mode, Mode::Launch);
            let known = session.shared.prefs.read().installations;
            assert_eq!(known.len(), 1);
            assert_eq!(known[0].state, KnownState::Installed);
            assert_eq!(known[0].last_used.as_deref(), Some("2023-11-14T22:13:20Z"));
            assert!(!logs(&folder.join(STATE_DIR).join("logs")).is_empty());
            assert_eq!(
                session
                    .start(&plan.plan_id, Arc::new(Heard::default()))
                    .unwrap_err()
                    .rule,
                "planUnknown"
            );
        }

        #[test]
        fn a_refused_expansion_journal_reaches_home_after_one_recovery() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            installed(&folder);
            let journal = unreadable_expansion(&folder);
            let before = fs::read(&journal).unwrap();
            let session = session(dir.path(), &folder);
            let opened = session.open().unwrap().start;
            assert_eq!(opened.mode, Mode::Recover);
            let plan = session.plan_recover(&folder).unwrap();
            let events = run(&session, &plan.plan_id);
            let (result, hand_over) = recovered(&events);
            assert!(result.worth_telling && !hand_over);
            assert!(matches!(result.n64, ExpansionRecoveryView::Refused { .. }));
            assert_eq!(fs::read(&journal).unwrap(), before);
            let home = session.open().unwrap().start;
            assert_eq!(home.mode, Mode::Launch);
            assert_eq!(home.cleanup_pending, opened.cleanup_pending);
            let [card, _] = session.expansions_status(&folder).unwrap();
            assert_eq!(card.state, "installing");
            assert_eq!(card.reason, Some("journalUnreadable"));
            assert!(card.actions.is_empty());
            assert!(!card.cleanup_pending);
            assert_eq!(
                session.plan_recover(&folder).unwrap_err().rule,
                "notRecoverable"
            );
            let next = super::session(&dir.path().join("next-session"), &folder);
            assert_eq!(next.open().unwrap().start.mode, Mode::Recover);
        }

        #[test]
        fn a_readable_refused_expansion_journal_reaches_home_after_one_recovery() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            installed(&folder);
            let (journal, stage) = inconsistent_expansion(&folder);
            let expansion = folder.join(Expansion::N64.as_str());
            let before = (
                fs::read(&journal).unwrap(),
                snapshot(&stage).unwrap(),
                snapshot(&expansion).unwrap(),
            );
            let session = session(dir.path(), &folder);
            let opened = session.open().unwrap().start;
            assert_eq!(opened.mode, Mode::Recover);
            assert_eq!(opened.inspection.state, "installed");
            assert_eq!(opened.inspection.expansion_jobs, [Expansion::N64.as_str()]);
            assert_eq!(
                session.expansions_status(&folder).unwrap()[0].actions,
                [expansion_cards::CardAction::OpenTask]
            );

            let plan = session.plan_recover(&folder).unwrap();
            let events = run(&session, &plan.plan_id);
            let (result, hand_over) = recovered(&events);
            assert!(result.worth_telling && !hand_over);
            assert!(matches!(
                &result.n64,
                ExpansionRecoveryView::Refused { error } if error.rule == "inconsistent"
            ));
            let home = session.folder_open(&folder, Purpose::Installation).unwrap();
            assert_eq!(home.mode, Mode::Launch);
            assert!(home.can_play && home.can_change);
            assert_eq!(
                home.inspection.expansion_jobs,
                opened.inspection.expansion_jobs
            );
            assert_eq!(home.cleanup_pending, opened.cleanup_pending);
            let [card, _] = session.expansions_status(&folder).unwrap();
            assert_eq!(card.state, "installing");
            assert_eq!(card.reason, Some("jobLeft"));
            assert!(card.actions.is_empty());
            assert_eq!(
                session.plan_recover(&folder).unwrap_err().rule,
                "notRecoverable"
            );
            let refusal = session
                .plan_expansion_change(&folder, ExpansionId::N64, ChangeRequestView::Remove)
                .unwrap_err();
            assert_eq!(refusal.rule, "foreign");
            assert_eq!(
                (
                    fs::read(&journal).unwrap(),
                    snapshot(&stage).unwrap(),
                    snapshot(&expansion).unwrap(),
                ),
                before
            );
            let next = super::session(&dir.path().join("next-session"), &folder);
            assert_eq!(next.open().unwrap().start.mode, Mode::Recover);
            assert_eq!(
                next.expansions_status(&folder).unwrap()[0].actions,
                [expansion_cards::CardAction::OpenTask]
            );

            let (release, held) = std::sync::mpsc::sync_channel(1);
            session
                .jobs
                .start(
                    JobStart {
                        kind: JobKind::Recover,
                        phases: recovery_phases(),
                        progress: ProgressScope::Phase,
                        work: Box::new(move |_| {
                            let _ = held.recv_timeout(WAIT);
                            cancelled(ChangesView::None)
                        }),
                    },
                    Arc::new(Heard::default()),
                    session.shared.log.clone(),
                )
                .unwrap();
            let while_running = session.expansions_status(&folder);
            let _ = release.send(());
            assert!(session.wait_idle(WAIT));
            assert_eq!(
                while_running.unwrap()[0].actions,
                [expansion_cards::CardAction::OpenTask]
            );
            assert!(
                session.expansions_status(&folder).unwrap()[0]
                    .actions
                    .is_empty()
            );
        }

        #[test]
        fn a_cleanup_left_again_is_never_worth_telling() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            let fixture = installed(&folder);
            update_journal(&fixture, "committed", "0.9.0", VERSION, fixture.receipt());
            let stage = folder.join(STATE_DIR).join(UPDATE_STAGE);
            let target = dir.path().join("outside-staging");
            fs::create_dir(&target).unwrap();
            fs::write(
                target.join("kept"),
                b"the recovery must not follow a substituted staging",
            )
            .unwrap();
            link_folder(&stage, &target).unwrap();
            let before = snapshot(&target).unwrap();
            let session = session(dir.path(), &folder);
            assert_eq!(session.open().unwrap().start.mode, Mode::Recover);
            let plan = session.plan_recover(&folder).unwrap();
            let events = run(&session, &plan.plan_id);
            let (result, _) = recovered(&events);
            assert!(!result.worth_telling);
            assert!(matches!(
                result.update,
                UpdateRecoveryView::CleanupLeft { .. }
            ));
            let home = session.open().unwrap().start;
            assert_eq!(home.mode, Mode::Launch);
            assert!(
                home.cleanup_pending
                    && fs::symlink_metadata(&stage)
                        .unwrap()
                        .file_type()
                        .is_symlink()
            );
            assert_eq!(snapshot(&target).unwrap(), before);
            assert!(journal_path(&folder, UPDATE_JOURNAL).is_file());
            assert!(home.can_play && home.can_change);
            assert_eq!(session.open().unwrap().start.mode, Mode::Launch);
            assert_eq!(
                session.plan_recover(&folder).unwrap_err().rule,
                "notRecoverable"
            );
            let next = super::session(&dir.path().join("next-session"), &folder);
            assert_eq!(next.open().unwrap().start.mode, Mode::Recover);
            let retry = next.plan_recover(&folder).unwrap();
            let retried = run(&next, &retry.plan_id);
            let (recovery, _) = recovered(&retried);
            assert!(!recovery.worth_telling);
            assert!(matches!(
                recovery.update,
                UpdateRecoveryView::CleanupLeft { .. }
            ));
            assert_eq!(next.open().unwrap().start.mode, Mode::Launch);
            assert_eq!(
                next.plan_recover(&folder).unwrap_err().rule,
                "notRecoverable"
            );
            assert_eq!(snapshot(&target).unwrap(), before);
        }

        #[test]
        fn a_partly_finished_cleanup_reports_committed_without_touching_a_link_target() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            let fixture = installed(&folder);
            update_journal(&fixture, "committed", "0.9.0", VERSION, fixture.receipt());
            let stage = folder.join(STATE_DIR).join(UPDATE_STAGE);
            fs::create_dir(&stage).unwrap();
            fs::write(stage.join("staged"), b"left after publication").unwrap();
            let target = dir.path().join("outside-download");
            fs::create_dir(&target).unwrap();
            fs::write(target.join("kept"), b"not a launcher's download").unwrap();
            let download = folder.join(STATE_DIR).join("download-Qw3rTy12");
            link_folder(&download, &target).unwrap();
            let path = journal_path(&folder, UPDATE_JOURNAL);
            let mut journal: Value = serde_json::from_slice(&fs::read(&path).unwrap()).unwrap();
            journal["download"] = json!("download-Qw3rTy12");
            fs::write(&path, pretty_json(&journal)).unwrap();
            let before = snapshot(&target).unwrap();
            let session = session(dir.path(), &folder);
            assert_eq!(session.open().unwrap().start.mode, Mode::Recover);
            let plan = session.plan_recover(&folder).unwrap();
            let events = run(&session, &plan.plan_id);
            assert!(matches!(
                recovered(&events).0.update,
                UpdateRecoveryView::CleanupLeft { .. }
            ));
            assert!(!recovered(&events).0.worth_telling);
            assert!(matches!(
                events.last(),
                Some(JobEvent::Finished {
                    outcome: Outcome::Succeeded,
                    changes: ChangesView::Committed,
                    ..
                })
            ));
            assert!(!stage.exists());
            assert_eq!(snapshot(&target).unwrap(), before);
            assert!(
                fs::symlink_metadata(&download)
                    .unwrap()
                    .file_type()
                    .is_symlink()
            );
            assert!(path.is_file());
        }

        #[test]
        fn an_interrupted_rollback_leaves_an_empty_destination_with_the_log_open() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            staged_rollback(&folder);
            let session = session(dir.path(), &folder);
            assert_eq!(session.open().unwrap().start.mode, Mode::Recover);
            session
                .log()
                .line(Level::Info, "the pending installation is being recovered");
            assert!(!folder.join(STATE_DIR).join("logs").exists());
            let plan = session.plan_recover(&folder).unwrap();
            let events = run(&session, &plan.plan_id);
            let (result, _) = recovered(&events);
            assert_eq!(
                result.install,
                InstallRecoveryView::RolledBack { kept: Vec::new() }
            );
            assert!(matches!(
                events.last(),
                Some(JobEvent::Finished {
                    changes: ChangesView::Committed,
                    ..
                })
            ));
            assert!(!folder.exists());
            assert_eq!(
                InstallFolder::inspect(&folder, &Version::parse(VERSION).unwrap()).state,
                FolderState::Absent
            );
            assert_eq!(session.open().unwrap().start.mode, Mode::Install);
            assert!(session.shared.prefs.read().installations.is_empty());
            assert!(!logs(&dir.path().join("local").join("logs")).is_empty());
        }

        #[test]
        fn the_log_stays_out_of_a_pending_installation() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            staged_rollback(&folder);
            let before = snapshot(&folder).unwrap();
            let session = session(dir.path(), &folder);
            assert_eq!(session.open().unwrap().start.mode, Mode::Recover);
            session
                .log()
                .line(Level::Info, "still waiting for recovery");
            assert_eq!(snapshot(&folder).unwrap(), before);
            assert!(!logs(&dir.path().join("local").join("logs")).is_empty());
        }

        #[test]
        fn a_recovery_that_restored_the_launcher_hands_over() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            let old = launcher_bytes(VERSION);
            let fixture = InstallFixture::write_with(
                &folder,
                runtime(VERSION),
                FixtureParts {
                    launcher: Some(&old),
                    ..FixtureParts::default()
                },
            )
            .unwrap();
            let new_version = "1.0.1";
            let new = launcher_bytes(new_version);
            let launcher = folder.join(gdl_install::installed_launcher_name(platform()));
            fs::rename(&launcher, folder.join(STATE_DIR).join(retired(VERSION))).unwrap();
            fs::write(&launcher, &new).unwrap();
            fs::create_dir(folder.join(STATE_DIR).join(UPDATE_STAGE)).unwrap();
            let mut receipt_fixture = InstallFixture::new(&folder, runtime(new_version));
            receipt_fixture.launcher = new;
            update_journal(
                &fixture,
                "rollingBack",
                VERSION,
                new_version,
                receipt_fixture.receipt(),
            );
            let mut environment = env(dir.path());
            environment.running = Version::parse(new_version).unwrap();
            environment.own = Sections::of_path(&launcher);
            environment.own_path = Some(launcher.clone());
            let session = Session::new(environment, &WindowArgs::default(), StartHint::None);
            assert_eq!(session.open().unwrap().started_by, StartedBy::OwnFolder);
            let plan = session.plan_recover(&folder).unwrap();
            let events = run(&session, &plan.plan_id);
            let (result, hand_over) = recovered(&events);
            assert!(hand_over && result.worth_telling);
            assert!(matches!(
                result.update,
                UpdateRecoveryView::RolledBack {
                    launcher_restored: true,
                    ..
                }
            ));
            assert_eq!(fs::read(&launcher).unwrap(), old);
            assert_eq!(session.open().unwrap().start.mode, Mode::Update);
        }

        #[test]
        fn a_cancelled_hold_retries_and_a_busy_start_keeps_its_plan() {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("install");
            installed(&folder);
            let journal = unreadable_expansion(&folder);
            let session = session(dir.path(), &folder);
            session.open().unwrap();
            let first = session.plan_recover(&folder).unwrap();
            let second = session.plan_recover(&folder).unwrap();
            let folder_lock = InstallFolder::at(&folder).unwrap().lock().unwrap();
            let heard = Arc::new(Heard::default());
            let job = session.start(&first.plan_id, heard.clone()).unwrap();
            let held = heard.held();
            let busy = session.start(&second.plan_id, Arc::new(Heard::default()));
            let cancelled = session.cancel(&job);
            let idle = session.wait_idle(WAIT);
            drop(folder_lock);
            assert!(held && idle);
            assert!(cancelled.unwrap());
            assert_eq!(busy.unwrap_err().rule, "jobRunning");
            assert!(matches!(
                heard.events().last(),
                Some(JobEvent::Finished {
                    outcome: Outcome::Cancelled,
                    result: None,
                    error: None,
                    ..
                })
            ));
            assert!(journal.is_file());
            assert_eq!(session.open().unwrap().start.mode, Mode::Recover);
            assert!(!lock(&session.shared.recovered).contains_key(&folder));
            let done = run(&session, &second.plan_id);
            assert!(recovered(&done).0.worth_telling);
            assert_eq!(session.open().unwrap().start.mode, Mode::Launch);
        }

        /// A player's machine for an automatic run: a temporary root holding an installation of
        /// VERSION as an install leaves one, its launcher copy a launcher file and its launch
        /// settings written with automatic updates at their default, on; and the file the game's
        /// stand-in records its start in.
        #[cfg(feature = "test-hooks")]
        struct Machine {
            dir: tempfile::TempDir,
            folder: PathBuf,
            copy: PathBuf,
            record: PathBuf,
        }

        #[cfg(feature = "test-hooks")]
        impl Machine {
            fn new() -> Machine {
                use gdl_install::{AUTOMATIC_UPDATES_DEFAULT, LaunchSettings};

                let dir = tempfile::tempdir().unwrap();
                let folder = dir.path().join("install");
                let launcher = launcher_bytes(VERSION);
                InstallFixture::write_with(
                    &folder,
                    runtime(VERSION),
                    FixtureParts {
                        launcher: Some(&launcher),
                        ..FixtureParts::default()
                    },
                )
                .unwrap();
                let program = gdl_install::installed_launcher_name(platform());
                let copy = folder.join(program);
                let record = dir.path().join("game-record.json");
                let machine = Machine {
                    dir,
                    folder,
                    copy,
                    record,
                };
                fs::write(
                    machine.settings(),
                    LaunchSettings::fresh(program, AUTOMATIC_UPDATES_DEFAULT),
                )
                .unwrap();
                machine
            }

            /// The installation's launch settings, which the game and every automatic run read.
            fn settings(&self) -> PathBuf {
                self.folder
                    .join(STATE_DIR)
                    .join(gdl_install::LAUNCH_SETTINGS)
            }

            /// Puts the game's stand-in where the installation's game is.
            fn place_game(&self) {
                gdl_fixtures::place_stand_in(&self.folder.join(platform().executable())).unwrap();
            }

            /// The release the installation holds, as its runtime names it.
            fn release(&self) -> String {
                fs::read_to_string(self.folder.join("VERSION"))
                    .unwrap()
                    .trim()
                    .to_owned()
            }

            /// The session of the launcher copy, running `running`, as a start the game handed
            /// over opens it: started from the installation's own folder, reading `feed`, and
            /// asking the game it starts to record what it found.
            fn session(
                &self,
                running: &str,
                feed: &gdl_fixtures::LoopbackServer,
                hint: StartHint,
            ) -> Arc<Session> {
                let mut inputs = env(self.dir.path());
                inputs.running = Version::parse(running).unwrap();
                inputs.feed = FeedConfig::loopback(&feed.base(), running).unwrap();
                inputs.own = Sections::of_path(&self.copy);
                inputs.own_path = Some(self.copy.clone());
                inputs.environment =
                    gdl_fixtures::StandInAsk::recording(&self.record).environment([]);
                Arc::new(Session::new(inputs, &WindowArgs::default(), hint))
            }

            /// What an automatic run puts together for the folder its session opens as its own, as
            /// the window program's run does: the launch settings read again, the bounded check's
            /// answer, and the course decided from them and the per-user record's hold.
            fn decide(
                &self,
                session: &Arc<Session>,
            ) -> (
                crate::automatic::CheckAnswer,
                crate::automatic::AutomaticCourse,
            ) {
                use crate::automatic::{AutomaticInputs, bounded_check, course};

                let opened = session.open().unwrap();
                assert_eq!(opened.started_by, StartedBy::OwnFolder);
                assert_eq!(opened.start.mode, Mode::Launch);
                let folder = PathBuf::from(&opened.start.path);
                assert_eq!(folder, self.folder);
                let settings =
                    gdl_install::read_launch_settings(&InstallFolder::at(&folder).unwrap())
                        .unwrap()
                        .expect("an installation keeps its launch settings");
                let answer = bounded_check(Arc::clone(session), folder.clone(), WAIT).answer;
                let held = session.automatic_update_held(&folder);
                let decided = course(&AutomaticInputs {
                    mode: opened.start.mode,
                    automatic_updates: settings.automatic_updates(),
                    answer: answer.clone(),
                    held: held.as_ref(),
                    now: session.now(),
                });
                (answer, decided)
            }

            /// Plays as an automatic run plays, and holds the game to that one start: before it
            /// nothing had started the game; then the stand-in found the marker naming `running`,
            /// and its output is in the one game log the installation keeps.
            fn plays_once(&self, session: &Session, running: &str) {
                use gdl_fixtures::{STAND_IN_OUTPUT, StandInRecord};
                use gdl_install::{LOGS_DIR, is_game_log};

                assert!(
                    !self.record.exists(),
                    "the game started before the run played"
                );
                let game = session.play(&self.folder).unwrap();
                let log = game
                    .log
                    .clone()
                    .expect("an automatic start captures the game's output");
                assert!(game.wait().unwrap().success());
                let found = StandInRecord::read(&self.record).unwrap();
                assert_eq!(found.folder, self.folder);
                assert_eq!(found.args.len(), 1);
                assert_eq!(
                    found.values_named(gdl_install::STARTED_BY_LAUNCHER),
                    [running]
                );
                let games: Vec<OsString> = logs(&self.folder.join(STATE_DIR).join(LOGS_DIR))
                    .iter()
                    .filter_map(|path| path.file_name())
                    .filter(|name| is_game_log(name))
                    .map(ToOwned::to_owned)
                    .collect();
                assert_eq!(games, [log.file_name().unwrap().to_owned()]);
                assert!(fs::read_to_string(&log).unwrap().contains(STAND_IN_OUTPUT));
            }
        }

        #[cfg(feature = "test-hooks")]
        #[test]
        fn the_automatic_pieces_update_once_and_play_once_over_a_loopback_feed() {
            use std::cell::Cell;
            use std::rc::Rc;

            use gdl_fixtures::{LoopbackServer, Reply};
            use gdl_install::{PLAY_AFTER_UPDATE_OPTION, with_handover_starter};

            use crate::automatic::{
                AfterAutomaticJob, AutomaticCourse, CheckAnswer, JobFinished, after_job,
            };
            use crate::view::update::RetiredCopyView;

            /// The process id the recording starter gives the copy it was asked to start.
            const HANDED_OVER: u32 = 4242;
            let next = Version::parse(events::NEXT_VERSION).unwrap();

            // An offer: the run updates once on the scroll and hands over once, and the copy the
            // update put in place plays once.
            let machine = Machine::new();
            let settings = fs::read(machine.settings()).unwrap();
            let server = LoopbackServer::start().unwrap();
            let assets = events::serve_next_release(&server);
            let session = machine.session(VERSION, &server, StartHint::AutomaticRun);
            let (answer, decided) = machine.decide(&session);
            assert_eq!(
                answer,
                CheckAnswer::Release {
                    version: next.clone()
                }
            );
            assert_eq!(
                decided,
                AutomaticCourse::Update {
                    version: next.clone()
                }
            );
            let plan = session
                .plan_update(&machine.folder, UpdateFrom::Auto)
                .unwrap();
            assert_eq!(
                (plan.from.as_str(), plan.to.as_str()),
                (VERSION, events::NEXT_VERSION)
            );
            let job = run(&session, &plan.plan_id);
            let end = job.last().unwrap();
            // The update never started the game: its executable was left as it was.
            assert!(
                matches!(end, JobEvent::Finished {
                    outcome: Outcome::Succeeded, changes: ChangesView::Committed,
                    result: Some(JobResult::Updated { to, probed: false, hand_over: true, .. }),
                    error: None,
                } if to == events::NEXT_VERSION),
                "{end:?}"
            );
            let JobEvent::Finished {
                result: Some(JobResult::Updated { retired, .. }),
                ..
            } = end
            else {
                unreachable!("{end:?}");
            };
            let retired = *retired;
            assert_eq!(
                after_job(&JobFinished::of(&next, end).unwrap()),
                AfterAutomaticJob::HandOver
            );
            let requests = server.requests();
            for asset in &assets {
                let fetched = requests
                    .iter()
                    .filter(|request| &request.target == asset)
                    .count();
                assert_eq!(fetched, 1, "{asset}");
            }
            // Besides the release's files, the feed's page was asked for by the bounded check and
            // by the plan, whose release, the one the course named, a loopback feed's answer
            // never keeps: only a release from GitHub's own origin is kept.
            let targets: Vec<&str> = requests
                .iter()
                .map(|request| request.target.as_str())
                .collect();
            assert_eq!(requests.len(), assets.len() + 2, "{targets:?}");
            assert_eq!(
                requests
                    .iter()
                    .filter(|request| request.target == releases_page())
                    .count(),
                2
            );
            assert_eq!(machine.release(), events::NEXT_VERSION);
            assert_eq!(fs::read(machine.settings()).unwrap(), settings);
            assert_eq!(session.automatic_update_held(&machine.folder), None);
            let starts = Rc::new(Cell::new(0));
            let counted = Rc::clone(&starts);
            let (copy, folder) = (machine.copy.clone(), machine.folder.clone());
            let pid = with_handover_starter(
                move |command| {
                    counted.set(counted.get() + 1);
                    assert_eq!(command.get_program(), copy.as_os_str());
                    assert_eq!(command.get_current_dir(), Some(folder.as_path()));
                    let args: Vec<_> = command.get_args().map(OsString::from).collect();
                    assert_eq!(
                        args,
                        [
                            OsString::from(PLAY_AFTER_UPDATE_OPTION),
                            std::process::id().to_string().into()
                        ]
                    );
                    Ok(HANDED_OVER)
                },
                || session.hand_over_and_play(&machine.folder),
            )
            .unwrap();
            assert_eq!((pid, starts.get()), (HANDED_OVER, 1));
            drop(session);
            // The new copy sweeps what is left of the copy it retired, as its start does, and
            // plays. Nothing runs from the retired copy here, so the update removed it at once,
            // and the sweep finds nothing; a copy still held is the sweep's own tests'.
            let swept = handing_over::sweep_retired(&machine.folder, &next).unwrap();
            assert_eq!(retired, RetiredCopyView::Removed);
            assert!(
                swept.removed.is_empty() && swept.kept.is_empty() && !swept.lock_busy,
                "{swept:?}"
            );
            assert!(
                !logs(&machine.folder.join(STATE_DIR))
                    .iter()
                    .filter_map(|path| path.file_name())
                    .any(|name| name.to_string_lossy().starts_with("retired-")),
                "a retired copy is left"
            );
            machine.place_game();
            let after = AfterUpdate {
                // The copy that handed over, this test, is not waited for.
                previous: Previous::Gone,
                swept: Some(swept),
                waited_from: Instant::now(),
            };
            let updated = machine.session(
                events::NEXT_VERSION,
                &server,
                StartHint::PlayAfterUpdate(after),
            );
            let opened = updated.open().unwrap();
            assert_eq!(opened.started_by, StartedBy::OwnFolder);
            assert_eq!(opened.start.mode, Mode::Launch);
            machine.plays_once(&updated, events::NEXT_VERSION);
            assert_eq!(server.requests().len(), requests.len());

            // No offer: the run plays, having asked the feed alone.
            let machine = Machine::new();
            machine.place_game();
            let server = LoopbackServer::start().unwrap();
            server.route(&releases_page(), Reply::ok(b"[]".to_vec()));
            let session = machine.session(VERSION, &server, StartHint::AutomaticRun);
            assert_eq!(
                machine.decide(&session),
                (CheckAnswer::Nothing, AutomaticCourse::Play)
            );
            machine.plays_once(&session, VERSION);
            assert_eq!(server.requests().len(), 1);
            assert_eq!(machine.release(), VERSION);

            // The feed down: the run plays.
            let machine = Machine::new();
            machine.place_game();
            let server = LoopbackServer::start().unwrap();
            let session = machine.session(VERSION, &server, StartHint::AutomaticRun);
            drop(server);
            assert_eq!(
                machine.decide(&session),
                (CheckAnswer::Failed, AutomaticCourse::Play)
            );
            machine.plays_once(&session, VERSION);
            assert_eq!(machine.release(), VERSION);

            // A release an earlier run could not apply, held back: the run plays without
            // fetching it.
            let machine = Machine::new();
            machine.place_game();
            let server = LoopbackServer::start().unwrap();
            events::serve_next_release(&server);
            let earlier = machine.session(VERSION, &server, StartHint::AutomaticRun);
            earlier.open().unwrap();
            earlier
                .hold_automatic_update(&machine.folder, &next)
                .unwrap();
            drop(earlier);
            let session = machine.session(VERSION, &server, StartHint::AutomaticRun);
            assert_eq!(
                machine.decide(&session),
                (
                    CheckAnswer::Release { version: next },
                    AutomaticCourse::Play
                )
            );
            machine.plays_once(&session, VERSION);
            let page = releases_page();
            assert!(
                server
                    .requests()
                    .iter()
                    .all(|request| request.target == page)
            );
            assert_eq!(machine.release(), VERSION);
        }
    }
}
