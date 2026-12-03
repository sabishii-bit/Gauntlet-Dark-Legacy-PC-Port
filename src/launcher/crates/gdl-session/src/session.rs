//! A window session owns its plans and workers; every request names the folder it concerns.

use std::collections::BTreeSet;
use std::ffi::OsString;
use std::fs::File;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex, MutexGuard};
use std::time::{Duration, SystemTime};

use gdl_extract::Expansion;
use gdl_files::{Job, no_links};
use gdl_install::{
    ExpansionRecovery, FolderRecord, InstallError, InstallFailure, InstallFolder, InstallPlan,
    Installed, RecoverError, Recovered, RecoveryOutcome, Sections, UpdateRecovery,
};
use gdl_media::GameCubeImage;
use gdl_release::{FeedConfig, Platform, Version};
use serde::Serialize;

use crate::error::{ChangesView, LauncherError, SessionError};
use crate::handing_over::{self, AfterUpdate};
use crate::headless::{OwnFile, shown};
use crate::job::{
    JobEnd, JobId, JobKind, JobResult, JobSink, JobSlot, JobStart, JobView, Outcome, ProgressScope,
};
use crate::log::{LauncherLog, Level};
use crate::mode::{self, FolderFacts, Mode};
use crate::path_arg::{GivenPaths, PathArg};
use crate::plans::{Plans, StoredPlan, install_phases, recovery_phases};
use crate::prefs::{KnownState, PrefsRecord, PrefsStore, TEXT_SIZES};
use crate::startup::{self, StartInputs, StartedBy};
use crate::view::folder::{FolderView, FoldersView};
use crate::view::input::Purpose;
use crate::view::install::InstallPlanView;
use crate::view::recovery::{RecoverPlanView, RecoveredView};
use crate::window_args::WindowArgs;

/// Inputs captured by the program before opening its window. Tests supply temporary roots.
pub struct SessionEnv {
    pub running: Version,
    pub commit: Option<&'static str>,
    pub features: &'static [&'static str],
    pub platform: Option<Platform>,
    pub web_engine: Option<String>,
    pub own: OwnFile,
    pub own_path: Option<PathBuf>,
    pub home: PathBuf,
    pub config_dir: PathBuf,
    pub local_data_dir: PathBuf,
    pub environment: Vec<(OsString, OsString)>,
    pub feed: FeedConfig,
    pub now: fn() -> SystemTime,
}

/// Why the window opened; the hand-over result belongs to this run alone.
pub enum StartHint {
    None,
    AfterUpdate(AfterUpdate),
    GameStopped,
}

type Planner =
    fn(&mut GameCubeImage, &mut Sections<File>, &Path, &str) -> Result<InstallPlan, InstallError>;
type Installer = fn(
    &InstallPlan,
    &mut GameCubeImage,
    &mut Sections<File>,
    &mut dyn FolderRecord,
    &Job<'_>,
) -> Result<Installed, InstallFailure>;

struct Shared {
    running: Version,
    platform: Option<Platform>,
    own: Mutex<OwnFile>,
    prefs: PrefsStore,
    log: Arc<LauncherLog>,
    recovered: Mutex<BTreeSet<PathBuf>>,
    now: fn() -> SystemTime,
    planner: Planner,
    installer: Installer,
}

/// Blocking operations used by the window, independent of any window runtime.
pub struct Session {
    shared: Arc<Shared>,
    launcher: LauncherView,
    home: PathBuf,
    own_path: Option<PathBuf>,
    args: WindowArgs,
    hint: StartHint,
    expansions_override: Mutex<Option<bool>>,
    opened: Mutex<Option<(PathBuf, StartedBy)>>,
    given: Mutex<GivenPaths>,
    plans: Mutex<Plans>,
    jobs: JobSlot,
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
        };
        Self {
            shared: Arc::new(Shared {
                running: env.running,
                platform: env.platform,
                own: Mutex::new(env.own),
                prefs,
                log,
                recovered: Mutex::new(BTreeSet::new()),
                now: env.now,
                planner: gdl_install::plan_install,
                installer: gdl_install::install_game,
            }),
            launcher,
            home: env.home,
            own_path: env.own_path,
            args: args.clone(),
            hint,
            expansions_override: Mutex::new(None),
            opened: Mutex::new(None),
            given: Mutex::new(GivenPaths::default()),
            plans: Mutex::new(Plans::default()),
            jobs: JobSlot::default(),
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
        let start = self.folder_open(path, Purpose::Installation)?;
        self.given(Path::new(&start.path));
        self.shared.move_log(&start);
        let prefs = self.shared.prefs.read();
        let expansions_shown =
            lock(&self.expansions_override).unwrap_or_else(|| prefs.expansions_shown());
        let (hint, after_update) = match &self.hint {
            StartHint::None => ("none", None),
            StartHint::GameStopped => ("gameStopped", None),
            StartHint::AfterUpdate(result) => ("afterUpdate", Some(AfterUpdateView::from(result))),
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
            game: IdleGameView::default(),
            job: self.jobs.running(),
            offered: None,
        })
    }

    /// Reading a folder never grants permission to change it.
    pub fn folder_open(&self, path: &Path, purpose: Purpose) -> Result<FolderView, LauncherError> {
        let path = checked(path)?;
        Ok(self.shared.folder_view(path.as_path(), purpose))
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

    /// Checks the source and destination and keeps the actual library plan behind a one-use id.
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

    /// Asks only this session's current worker to stop at a permitted phase or hold.
    pub fn cancel(&self, job: &str) -> Result<bool, LauncherError> {
        self.jobs.cancel(job).map_err(problem)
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
    fn folder_view(&self, path: &Path, purpose: Purpose) -> FolderView {
        let inspection = InstallFolder::inspect(path, &self.running);
        let installed = InstallFolder::at(path)
            .ok()
            .map(|folder| folder.installed(&self.running));
        let game_present = matches!(installed, Some(Ok(_)));
        let launcher_copy = self.platform.is_some_and(|platform| {
            regular(&path.join(gdl_install::installed_launcher_name(platform)))
        });
        let facts = FolderFacts {
            known: self
                .prefs
                .read()
                .installations
                .iter()
                .find(|entry| {
                    PathArg::from_path(Path::new(&entry.path)).is_ok()
                        && gdl_files::absolute_lexical(Path::new(&entry.path))
                            .is_ok_and(|known| known == Path::new(&inspection.path))
                })
                .map(|entry| entry.state),
            game_present,
            launcher_copy,
            folders: game_present.then(|| FoldersView {
                game: shown(path),
                saves: gdl_install::save_folder(path).ok().as_deref().map(shown),
                settings: shown(&path.join(gdl_install::CONFIG_FOLDER)),
            }),
            recovered: lock(&self.recovered).contains(Path::new(&inspection.path)),
            expansion_cleanup_pending: [Expansion::N64, Expansion::Dreamcast].into_iter().any(
                |expansion| {
                    gdl_install::expansions::status(path, expansion, &self.running).cleanup_pending
                },
            ),
            receipt_error: installed.and_then(Result::err),
            ..FolderFacts::default()
        };
        let view = mode::folder_view(&inspection, &facts, purpose);
        // Inspection may discover that a formerly playable folder can no longer be changed.
        self.log.per_user();
        self.log.line(
            Level::Info,
            &format!("Folder inspection: {inspection:?}; mode: {:?}", view.mode),
        );
        view
    }

    fn move_log(&self, view: &FolderView) {
        if matches!(view.mode, Mode::Launch | Mode::Update | Mode::OlderLauncher) {
            self.log.move_beside(Path::new(&view.path));
        } else {
            self.log.per_user();
        }
    }

    fn run(&self, plan: StoredPlan, job: &Job<'_>) -> JobEnd {
        let mut record = PrefsRecord::new(&self.prefs, &self.now);
        match plan {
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
                        lock(&self.recovered).insert(folder);
                        return failed(LauncherError::recover(&error), ChangesView::Kept);
                    }
                };
                let result = gdl_install::recover(&folder, &self.running, &mut record, job);
                // A cancelled lock wait must retry even if only committed cleanup remains.
                if !matches!(result, Err(RecoverError::Cancelled)) {
                    lock(&self.recovered).insert(folder.clone());
                }
                match result {
                    Ok(recovered) => {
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
                    Err(RecoverError::Cancelled) => cancelled(ChangesView::Kept),
                    Err(error) => failed(LauncherError::recover(&error), ChangesView::Kept),
                }
            }
        }
    }
}

fn checked(path: &Path) -> Result<PathArg, LauncherError> {
    PathArg::from_path(path).map_err(problem)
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
    pub game: IdleGameView,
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

/// Before this session starts any game, every process field is absent.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct IdleGameView {
    state: &'static str,
    folder: Option<String>,
    pid: Option<u32>,
    started_at: Option<String>,
    log: Option<String>,
    exit: Option<()>,
}
impl Default for IdleGameView {
    fn default() -> Self {
        Self {
            state: "idle",
            folder: None,
            pid: None,
            started_at: None,
            log: None,
            exit: None,
        }
    }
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
        FixtureParts, InstallFixture, RuntimeFiles, append_sections, link_folder, pretty_json,
        snapshot, synthetic_iso, tiny_elf, tiny_pe,
    };
    use gdl_install::{
        DestinationReport, DiscSummary, FolderState, INSTALL_JOURNAL, InstallPhase, JOURNAL_DIR,
        JOURNAL_SCHEMA, MIN_LAUNCHER, Previous, RECEIPT_FILE, RUNTIME_SECTION, RetiredSweep,
        RuntimeSummary, STATE_DIR, UPDATE_JOURNAL,
    };
    use gdl_release::ProxySettings;
    use serde_json::{Value, json};

    use crate::job::JobEvent;
    use crate::prefs::{KnownInstallation, PREFS_FILE};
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

    /// Constructing a feed never reads it; no operation in these tests checks for updates.
    fn env(root: &Path) -> SessionEnv {
        SessionEnv {
            running: Version::parse(VERSION).unwrap(),
            commit: Some("test-commit"),
            features: &[],
            platform: Some(platform()),
            web_engine: None,
            own: Ok(None),
            own_path: None,
            home: root.join("home"),
            config_dir: root.join("config"),
            local_data_dir: root.join("local"),
            environment: Vec::new(),
            feed: FeedConfig::github(VERSION, ProxySettings::none()),
            now,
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
                        other: Default::default(),
                    },
                    KnownInstallation {
                        path: shown(&second),
                        state: KnownState::Installed,
                        last_used: None,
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
            game: IdleGameView::default(),
            job: None,
            offered: None,
        };
        json!({"SessionView": view, "AfterUpdateView": after})
    }

    mod events {
        use std::sync::Weak;

        use super::*;

        /// Check the wire order separately from the list that the worker announced.
        fn phases(events: &[JobEvent], kind: JobKind, expected: &[&str]) {
            let JobEvent::Started { job, phases, .. } = events.first().unwrap() else {
                panic!("a worker must announce its phase specifications first");
            };
            assert_eq!(*job, kind);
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
    }

    mod flows {
        use super::*;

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
            assert_eq!(
                session.plan_recover(&folder).unwrap_err().rule,
                "notRecoverable"
            );
            let next = super::session(&dir.path().join("next-session"), &folder);
            assert_eq!(next.open().unwrap().start.mode, Mode::Recover);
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
            let next = super::session(&dir.path().join("next-session"), &folder);
            assert_eq!(next.open().unwrap().start.mode, Mode::Recover);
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
            assert!(!lock(&session.shared.recovered).contains(&folder));
            let done = run(&session, &second.plan_id);
            assert!(recovered(&done).0.worth_telling);
            assert_eq!(session.open().unwrap().start.mode, Mode::Launch);
        }
    }
}
