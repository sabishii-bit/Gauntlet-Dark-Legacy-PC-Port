//! The page's bounded command surface; filesystem work stays off the window thread.

use std::collections::VecDeque;
use std::io;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, MutexGuard};

use gdl_session::check_states::{LocateResult, PageState};
use gdl_session::error::{LauncherError, SessionError};
use gdl_session::job::JobEvent;
use gdl_session::log::Level;
use gdl_session::path_arg::PathArg;
use gdl_session::plans::MAX_PLANS;
use gdl_session::session::{PrefsView, Session, SessionView};
use gdl_session::view::expansion::{ChangePlanView, ExpansionCard, ExpansionPlanView};
use gdl_session::view::folder::FolderView;
use gdl_session::view::game::GameState;
use gdl_session::view::input::{
    ChangeRequestView, ExpansionId, LocationKind, PrefsPatch, Purpose, Slot, UpdateFrom,
};
use gdl_session::view::install::{
    DefaultFolder, DiscIconView, InstallPlanView, InstallStatus, LicenceText, SourceReport,
};
use gdl_session::view::message::{Attached, Cancelled, Closing, Diagnostics, Started};
use gdl_session::view::recovery::RecoverPlanView;
use gdl_session::view::update::{ReleaseNotes, UpdatePlanView, UpdateStatus};
use gdl_session::window_args::WindowArgs;
use serde_json::Value;
use tauri::ipc::Channel;
use tauri::{Emitter, Manager, Runtime, State, WebviewWindow};

use crate::automatic::{AutomaticEffects, AutomaticJob, NativeEffects};
use crate::dialogs::{Dialogs, RefusingDialogs};
use crate::events::{ChannelSink, CopyStart, HandOver, UPDATE_STATUS, WindowJob, queue_hand_over};
use crate::frame::{Frame, WindowFrame};
use crate::opening::{self, Opening, RefusingOpening};
use crate::window::{WindowSlot, WorkKind, WorkReservation};

// Keep both folder pickers behind native dialogs. Each picker grants a
// different permission. Choosing a library cannot authorize a game install.
mod folders;

pub(crate) const COMMANDS: [&str; 38] = [
    "session_open",
    "ui_ready",
    "folder_open",
    "install_default",
    "install_inspect",
    "install_locate",
    "pick_source",
    "pick_folder",
    "pick_mod_folder",
    "set_mod_folder",
    "source_identify",
    "plan_install",
    "plan_recover",
    "update_check",
    "plan_update",
    "release_notes",
    "job_start",
    "job_cancel",
    "job_attach",
    "game_launch",
    "game_status",
    "open_installed_launcher",
    "open_location",
    "open_link",
    "diagnostics_copy",
    "license_texts",
    "disc_icon",
    "prefs_set",
    "expansions_status",
    "plan_expansion",
    "plan_expansion_change",
    "window_minimize",
    "window_close",
    "window_drag",
    "launch_settings_set",
    "selfcheck_states",
    "selfcheck_layout",
    "selfcheck_report",
];
const CHECKING_COMMANDS: [&str; 4] = [
    "prefs_set",
    "selfcheck_states",
    "selfcheck_layout",
    "selfcheck_report",
];
/// The window commands, allowed in a window and a preview, refused while checking.
const FRAME_COMMANDS: [&str; 3] = ["window_minimize", "window_close", "window_drag"];

/// Why the window runs; isolated modes cannot reach a player's installations or native dialogs.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum RunMode {
    Window,
    Check,
    Preview,
}

impl RunMode {
    pub(crate) fn from_args(args: &WindowArgs) -> Self {
        if args.check_window {
            Self::Check
        } else if args.preview.is_some() {
            Self::Preview
        } else {
            Self::Window
        }
    }
}

/// What hears a job's events in place of a page's channel: whether it took the event.
type AutomaticListener = Arc<dyn Fn(&JobEvent) -> bool + Send + Sync>;

/// Native effects are replaceable independently of the real session and its path guards.
pub(crate) struct Services {
    pub(crate) mode: RunMode,
    pub(crate) session: Arc<Session>,
    dialogs: Arc<dyn Dialogs>,

    /// The last library parent chosen in the native picker, scoped to this window.
    ///
    /// The install destination has its own grant in the session. Remembering
    /// the library separately lets the page finish the install before it asks
    /// to save this choice. Hold the lock through the write so that a second
    /// choice cannot replace the one being checked. Consume the grant only
    /// after success, leaving the same choice available for a retry.
    mod_folder: Arc<Mutex<Option<PathBuf>>>,
    opening: Arc<dyn Opening>,
    hand_over: Option<Arc<dyn HandOver>>,
    game_window: Option<Arc<dyn crate::window::GameWindow>>,
    frame: Option<Arc<dyn Frame>>,
    automatic: Option<Arc<dyn AutomaticEffects>>,
    /// Hears an automatic run's update until its page attaches a channel; nothing does in the
    /// program.
    automatic_listener: Option<AutomaticListener>,
    jobs: Arc<Mutex<Jobs>>,
    preferences: Arc<Mutex<()>>,
    update_started: AtomicBool,
}

impl Services {
    pub(crate) fn new(
        mode: RunMode,
        session: Arc<Session>,
        dialogs: Arc<dyn Dialogs>,
        opening: Arc<dyn Opening>,
    ) -> Self {
        let (dialogs, opening): (Arc<dyn Dialogs>, Arc<dyn Opening>) = if mode == RunMode::Window {
            (dialogs, opening)
        } else {
            (Arc::new(RefusingDialogs), Arc::new(RefusingOpening))
        };
        Self {
            mode,
            session,
            dialogs,
            mod_folder: Arc::new(Mutex::new(None)),
            opening,
            hand_over: None,
            game_window: None,
            frame: None,
            automatic: None,
            automatic_listener: None,
            jobs: Arc::new(Mutex::new(Jobs::default())),
            preferences: Arc::new(Mutex::new(())),
            update_started: AtomicBool::new(false),
        }
    }

    fn allow(&self, command: &str) -> Result<(), LauncherError> {
        debug_assert!(COMMANDS.contains(&command));
        // A preview is a window the player looks at, so it can be moved, minimised and closed.
        if self.mode == RunMode::Window
            || CHECKING_COMMANDS.contains(&command)
            || (self.mode == RunMode::Preview && FRAME_COMMANDS.contains(&command))
        {
            Ok(())
        } else {
            Err(problem(SessionError::Checking))
        }
    }

    fn frame<R: Runtime>(&self, window: &WebviewWindow<R>) -> Arc<dyn Frame> {
        self.frame
            .clone()
            .unwrap_or_else(|| Arc::new(WindowFrame::new(window.clone())))
    }

    fn hand_over<R: Runtime>(&self, app: &tauri::AppHandle<R>) -> Arc<dyn HandOver> {
        self.hand_over.clone().unwrap_or_else(|| {
            Arc::new(crate::window::WindowHandOver::new(
                app.clone(),
                self.session.clone(),
            ))
        })
    }

    pub(crate) fn game_window<R: Runtime>(
        &self,
        app: &tauri::AppHandle<R>,
    ) -> Arc<dyn crate::window::GameWindow> {
        self.game_window.clone().unwrap_or_else(|| {
            Arc::new(crate::window::WindowGame::new(
                app.clone(),
                self.session.clone(),
            ))
        })
    }

    /// An automatic run's effects, for a run whose window would be built with `args`.
    pub(crate) fn automatic<R: Runtime>(
        &self,
        app: &tauri::AppHandle<R>,
        args: WindowArgs,
    ) -> Arc<dyn AutomaticEffects> {
        self.automatic
            .clone()
            .unwrap_or_else(|| Arc::new(NativeEffects::new(app.clone(), args)))
    }

    /// Gives the automatic run's effects in place of the running program's.
    #[cfg(test)]
    pub(crate) fn with_automatic(mut self, effects: Arc<dyn AutomaticEffects>) -> Self {
        self.automatic = Some(effects);
        self
    }

    /// Starts an automatic run's update from its plan, `plan_id` for `folder`, before the window
    /// that shows it is built, so that the page finds the job running when it first reads the
    /// session; `job` decides what its end does.
    pub(crate) fn start_automatic_update<R: Runtime>(
        &self,
        app: &tauri::AppHandle<R>,
        plan_id: &str,
        folder: &str,
        job: Arc<AutomaticJob>,
    ) -> Result<String, LauncherError> {
        let mut jobs = lock(&self.jobs);
        jobs.remember(plan_id, folder);
        let slot = app.state::<Arc<WindowSlot>>().inner().clone();
        let work = slot.reserve_before_window(
            WorkKind::Job,
            self.game_window(app),
            self.session.log().clone(),
        )?;
        // The page attaches its own channel when it reads the session; until then nothing listens
        // in the program.
        let listener = self.automatic_listener.clone();
        let sink = Arc::new(ChannelSink::automatic(
            move |event| listener.as_ref().is_none_or(|hear| hear(event)),
            job_window(app, self.session.log().clone(), work, slot),
            self.hand_over(app),
            self.session.log().clone(),
            folder.into(),
            job,
        ));
        jobs.start(&self.session, plan_id, sink)
    }
}

/// A job's window effects, through the window slot that admitted its `work`.
fn job_window<R: Runtime>(
    app: &tauri::AppHandle<R>,
    log: Arc<gdl_session::log::LauncherLog>,
    work: Arc<WorkReservation>,
    slot: Arc<WindowSlot>,
) -> Arc<WindowJob<R>> {
    let closing_app = app.clone();
    Arc::new(WindowJob::new(
        app.clone(),
        log,
        work,
        move || crate::window::close_after_job(&closing_app),
        move || slot.cancel_close(),
    ))
}

#[derive(Default)]
struct Jobs {
    // A result may have no folder (including failed jobs), so retain the plan's native destination.
    plans: VecDeque<(String, String)>,
    active: Option<(String, Arc<ChannelSink>)>,
}

impl Jobs {
    fn remember(&mut self, id: &str, folder: &str) {
        self.plans.push_back((id.into(), folder.into()));
        if self.plans.len() > MAX_PLANS {
            self.plans.pop_front();
        }
    }

    /// The folder remembered with the plan `plan_id`.
    fn folder(&self, plan_id: &str) -> Result<String, LauncherError> {
        self.plans
            .iter()
            .find(|(id, _)| id == plan_id)
            .map(|(_, folder)| folder.clone())
            .ok_or_else(|| {
                problem(SessionError::PlanUnknown {
                    plan: plan_id.into(),
                })
            })
    }

    /// Starts the plan `plan_id`'s job with `sink` as the active one. The plan is forgotten once
    /// its job starts, or once a failed start has consumed it; a busy slot keeps it.
    fn start(
        &mut self,
        session: &Session,
        plan_id: &str,
        sink: Arc<ChannelSink>,
    ) -> Result<String, LauncherError> {
        let index = self
            .plans
            .iter()
            .position(|(id, _)| id == plan_id)
            .ok_or_else(|| {
                problem(SessionError::PlanUnknown {
                    plan: plan_id.into(),
                })
            })?;
        let job_id = match session.start(plan_id, sink.clone()) {
            Ok(job_id) => job_id,
            Err(error) => {
                if error.rule != "jobRunning" {
                    self.plans.remove(index);
                }
                return Err(error);
            }
        };
        self.plans.remove(index);
        self.active = Some((job_id.clone(), sink));
        Ok(job_id)
    }
}

fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(|error| error.into_inner())
}

fn problem(error: SessionError) -> LauncherError {
    LauncherError::session(&error)
}

fn path(text: &str) -> Result<PathArg, LauncherError> {
    PathArg::parse(text).map_err(problem)
}

fn native_path(path: &Path) -> Result<PathArg, LauncherError> {
    let text = path.to_str().ok_or_else(|| {
        problem(SessionError::PathRefused {
            given: path.to_string_lossy().into_owned().into(),
        })
    })?;
    self::path(text)
}

/// Services are installed during setup, after Tauri can resolve this application's folders.
pub(crate) fn register<R: Runtime>(builder: tauri::Builder<R>) -> tauri::Builder<R> {
    builder
        .invoke_handler(tauri::generate_handler![
            session_open,
            ui_ready,
            folder_open,
            install_default,
            install_inspect,
            install_locate,
            pick_source,
            folders::pick_folder,
            folders::pick_mod_folder,
            folders::set_mod_folder,
            source_identify,
            plan_install,
            plan_recover,
            update_check,
            plan_update,
            release_notes,
            job_start,
            job_cancel,
            job_attach,
            game_launch,
            game_status,
            open_installed_launcher,
            open_location,
            open_link,
            diagnostics_copy,
            license_texts,
            disc_icon,
            prefs_set,
            expansions_status,
            plan_expansion,
            plan_expansion_change,
            window_minimize,
            window_close,
            window_drag,
            launch_settings_set,
            selfcheck_states,
            crate::check::selfcheck_layout,
            crate::check::selfcheck_report,
        ])
        .on_window_event(|window, event| {
            if window.label() == crate::window::WINDOW_LABEL
                && let tauri::WindowEvent::DragDrop(tauri::DragDropEvent::Drop { paths, .. }) =
                    event
                && let Some(services) = window.try_state::<Services>()
                && services.mode == RunMode::Window
            {
                for path in paths {
                    services.session.given(path);
                }
            }
        })
}

/// Panics cannot leave a page invocation unanswered; retain the diagnostic in the session log.
pub(crate) async fn off_thread<T: Send + 'static>(
    session: &Arc<Session>,
    work: impl FnOnce(&Session) -> T + Send + 'static,
) -> Result<T, LauncherError> {
    let worker = session.clone();
    tauri::async_runtime::spawn_blocking(move || work(&worker))
        .await
        .map_err(|error| {
            let problem = problem(SessionError::Panicked {
                detail: error.to_string().into(),
            });
            session.log().line(Level::Error, &problem.detail);
            problem
        })
}

#[tauri::command]
async fn session_open(s: State<'_, Services>) -> Result<SessionView, LauncherError> {
    s.allow("session_open")?;
    off_thread(&s.session, |session| {
        let mut view = session.open()?;
        if view.game.exit.as_ref().is_some_and(|exit| exit.unexpected)
            && let Some(folder) = &view.game.folder
        {
            view.start = session.folder_open(Path::new(folder), Purpose::Installation)?;
            view.hint = "gameStopped";
            view.after_update = None;
        }
        Ok(view)
    })
    .await?
}

#[tauri::command]
fn ui_ready<R: Runtime>(
    window: WebviewWindow<R>,
    s: State<'_, Services>,
) -> Result<(), LauncherError> {
    s.allow("ui_ready")?;
    crate::window::ui_ready(window.clone())?;
    if !s.update_started.swap(true, Ordering::AcqRel) {
        let session = s.session.clone();
        let app = window.app_handle().clone();
        tauri::async_runtime::spawn(async move {
            let answer = off_thread(&session, |session| {
                let start = session.open()?;
                Ok(session.update_check(Some(Path::new(&start.start.path)), false))
            })
            .await
            .and_then(|answer| answer);
            match answer {
                Ok(status) => {
                    if let Err(error) = app.emit(UPDATE_STATUS, status) {
                        session.log().line(
                            Level::Warn,
                            &format!("Sending {UPDATE_STATUS} failed: {error}"),
                        );
                    }
                }
                Err(error) => session.log().line(Level::Warn, &error.detail),
            }
        });
    }
    Ok(())
}

#[tauri::command]
async fn folder_open(
    s: State<'_, Services>,
    path: String,
    purpose: Purpose,
) -> Result<FolderView, LauncherError> {
    s.allow("folder_open")?;
    let path = self::path(&path)?;
    off_thread(&s.session, move |s| s.folder_open(path.as_path(), purpose)).await?
}

#[tauri::command]
async fn install_default(s: State<'_, Services>) -> Result<DefaultFolder, LauncherError> {
    s.allow("install_default")?;
    off_thread(&s.session, Session::install_default).await?
}

#[tauri::command]
async fn install_inspect(
    s: State<'_, Services>,
    path: String,
) -> Result<InstallStatus, LauncherError> {
    s.allow("install_inspect")?;
    let path = self::path(&path)?;
    off_thread(&s.session, move |s| s.install_inspect(path.as_path())).await?
}

#[tauri::command]
async fn install_locate<R: Runtime>(
    _window: WebviewWindow<R>,
    s: State<'_, Services>,
) -> Result<LocateResult, LauncherError> {
    s.allow("install_locate")?;
    let dialogs = s.dialogs.clone();
    off_thread(&s.session, move |s| {
        let Some(chosen) = dialogs.pick_folder(Purpose::Installation) else {
            return Ok(LocateResult {
                chosen: None,
                found: None,
            });
        };
        let chosen = native_path(&chosen)?;
        s.given(chosen.as_path());
        let found = s.locate(chosen.as_path())?;
        Ok(LocateResult {
            chosen: Some(chosen.as_path().to_string_lossy().into_owned()),
            found,
        })
    })
    .await?
}

#[tauri::command]
async fn pick_source<R: Runtime>(
    _window: WebviewWindow<R>,
    s: State<'_, Services>,
    slot: Slot,
) -> Result<Option<SourceReport>, LauncherError> {
    s.allow("pick_source")?;
    let dialogs = s.dialogs.clone();
    off_thread(&s.session, move |s| {
        let Some(chosen) = dialogs.pick_file(slot) else {
            return Ok(None);
        };
        let chosen = native_path(&chosen)?;
        s.given(chosen.as_path());
        Ok(Some(s.source_identify(chosen.as_path(), slot)))
    })
    .await?
}

#[tauri::command]
async fn source_identify(
    s: State<'_, Services>,
    path: String,
    slot: Slot,
) -> Result<SourceReport, LauncherError> {
    s.allow("source_identify")?;
    let path = self::path(&path)?;
    off_thread(&s.session, move |s| s.source_identify(path.as_path(), slot)).await
}

#[tauri::command]
async fn plan_install(
    s: State<'_, Services>,
    source: String,
    folder: String,
) -> Result<InstallPlanView, LauncherError> {
    s.allow("plan_install")?;
    let source = path(&source)?;
    let folder = path(&folder)?;
    let jobs = s.jobs.clone();
    off_thread(&s.session, move |s| {
        let mut jobs = lock(&jobs);
        let view = s.plan_install(source.as_path(), folder.as_path())?;
        jobs.remember(&view.plan_id, &view.destination);
        Ok(view)
    })
    .await?
}

#[tauri::command]
async fn plan_recover(
    s: State<'_, Services>,
    folder: String,
) -> Result<RecoverPlanView, LauncherError> {
    s.allow("plan_recover")?;
    let folder = path(&folder)?;
    let jobs = s.jobs.clone();
    off_thread(&s.session, move |s| {
        let mut jobs = lock(&jobs);
        let view = s.plan_recover(folder.as_path())?;
        jobs.remember(&view.plan_id, &view.folder);
        Ok(view)
    })
    .await?
}

#[tauri::command]
async fn update_check(
    s: State<'_, Services>,
    folder: Option<String>,
    force: bool,
) -> Result<UpdateStatus, LauncherError> {
    s.allow("update_check")?;
    let folder = folder.as_deref().map(path).transpose()?;
    off_thread(&s.session, move |s| {
        s.update_check(folder.as_ref().map(PathArg::as_path), force)
    })
    .await
}

#[tauri::command]
async fn plan_update(
    s: State<'_, Services>,
    folder: String,
    from: UpdateFrom,
) -> Result<UpdatePlanView, LauncherError> {
    s.allow("plan_update")?;
    let folder = path(&folder)?;
    let jobs = s.jobs.clone();
    off_thread(&s.session, move |s| {
        let mut jobs = lock(&jobs);
        let view = s.plan_update(folder.as_path(), from)?;
        jobs.remember(&view.plan_id, &view.folder);
        Ok(view)
    })
    .await?
}

#[tauri::command]
async fn release_notes(
    s: State<'_, Services>,
    version: String,
    cached_only: Option<bool>,
) -> Result<Option<ReleaseNotes>, LauncherError> {
    s.allow("release_notes")?;
    off_thread(&s.session, move |s| {
        if cached_only.unwrap_or(false) {
            s.cached_release_notes(&version)
        } else {
            s.release_notes(&version).map(Some)
        }
    })
    .await?
}

#[tauri::command]
async fn job_start<R: Runtime>(
    window: WebviewWindow<R>,
    s: State<'_, Services>,
    plan_id: String,
    events: Channel<JobEvent>,
) -> Result<Started, LauncherError> {
    s.allow("job_start")?;
    let jobs = s.jobs.clone();
    let app = window.app_handle().clone();
    let slot = app
        .state::<Arc<crate::window::WindowSlot>>()
        .inner()
        .clone();
    let game_window = s.game_window(&app);
    let hand_over = s.hand_over(window.app_handle());
    off_thread(&s.session, move |s| {
        let mut jobs = lock(&jobs);
        let folder = jobs.folder(&plan_id)?;
        let work = slot.reserve(WorkKind::Job, game_window, s.log().clone())?;
        let sink = Arc::new(ChannelSink::new(
            move |event| events.send(event.clone()).is_ok(),
            job_window(&app, s.log().clone(), work, slot),
            hand_over,
            s.log().clone(),
            folder,
        ));
        // A busy slot retains its plan; a failed worker start has already consumed it.
        let job_id = jobs.start(s, &plan_id, sink)?;
        Ok(Started { job_id })
    })
    .await?
}

/// The event loop never waits for filesystem work or for a worker's terminal delivery.
pub(crate) fn close_requested<R: Runtime>(app: tauri::AppHandle<R>) {
    if !app.state::<Arc<crate::window::WindowSlot>>().ask_close() {
        return;
    }
    tauri::async_runtime::spawn_blocking(move || {
        let services = app.state::<Services>();
        let jobs = lock(&services.jobs);
        if let Some((job_id, sink)) = &jobs.active
            && !sink.completed()
        {
            sink.close_when_finished(|| {
                let cancelled = match services.session.cancel(job_id) {
                    Ok(accepted) => accepted,
                    Err(error) => {
                        if error.rule != "jobUnknown" {
                            services.session.log().line(Level::Warn, &error.detail);
                        }
                        false
                    }
                };
                if let Err(error) = app.emit(
                    crate::events::CLOSING,
                    Closing {
                        job_id: job_id.clone(),
                        cancelled,
                    },
                ) {
                    services
                        .session
                        .log()
                        .line(Level::Warn, &format!("Sending closing failed: {error}"));
                }
            });
        } else {
            crate::window::close_after_job(&app);
        }
    });
}

#[tauri::command]
async fn game_launch<R: Runtime>(
    app: tauri::AppHandle<R>,
    s: State<'_, Services>,
    folder: String,
) -> Result<GameState, LauncherError> {
    s.allow("game_launch")?;
    let folder = path(&folder)?;
    let jobs = s.jobs.clone();
    let slot = app
        .state::<Arc<crate::window::WindowSlot>>()
        .inner()
        .clone();
    let window = s.game_window(&app);
    off_thread(&s.session, move |session| {
        let _jobs = lock(&jobs);
        crate::window::WindowWatcher::launch(session, folder.as_path(), slot, window)
    })
    .await?
}

#[tauri::command]
async fn game_status(s: State<'_, Services>) -> Result<GameState, LauncherError> {
    s.allow("game_status")?;
    off_thread(&s.session, Session::game_status).await
}

#[tauri::command]
async fn job_cancel(s: State<'_, Services>, job_id: String) -> Result<Cancelled, LauncherError> {
    s.allow("job_cancel")?;
    off_thread(&s.session, move |s| {
        s.cancel(&job_id).map(|accepted| Cancelled { accepted })
    })
    .await?
}

#[tauri::command]
async fn job_attach<R: Runtime>(
    _window: WebviewWindow<R>,
    s: State<'_, Services>,
    job_id: String,
    events: Channel<JobEvent>,
) -> Result<Attached, LauncherError> {
    s.allow("job_attach")?;
    let jobs = s.jobs.clone();
    off_thread(&s.session, move |s| {
        let mut jobs = lock(&jobs);
        let (_, previous) = jobs
            .active
            .as_ref()
            .filter(|(id, _)| id == &job_id)
            .ok_or_else(|| {
                problem(SessionError::JobUnknown {
                    job: job_id.clone(),
                })
            })?;
        let sink = Arc::new(previous.reattach(move |event| events.send(event.clone()).is_ok()));
        let attached = s.attach(&job_id, sink.clone())?;
        if attached {
            jobs.active = Some((job_id, sink));
        }
        Ok(Attached { attached })
    })
    .await?
}

#[tauri::command]
async fn open_installed_launcher<R: Runtime>(
    app: tauri::AppHandle<R>,
    s: State<'_, Services>,
    folder: String,
) -> Result<(), LauncherError> {
    s.allow("open_installed_launcher")?;
    let folder = path(&folder)?;
    let steps = s.hand_over(&app);
    let jobs = s.jobs.clone();
    let slot = app
        .state::<Arc<crate::window::WindowSlot>>()
        .inner()
        .clone();
    let window = s.game_window(&app);
    off_thread(&s.session, move |session| {
        let work = {
            let jobs = lock(&jobs);
            if jobs
                .active
                .as_ref()
                .is_some_and(|(_, sink)| !sink.completed())
                || !session.wait_idle(std::time::Duration::ZERO)
            {
                return Err(problem(SessionError::JobRunning));
            }
            slot.reserve(
                crate::window::WorkKind::HandOver,
                window,
                session.log().clone(),
            )?
        };
        let (send, receive) = std::sync::mpsc::sync_channel(1);
        let queued_work = work.clone();
        let queued_slot = slot.clone();
        let queued = queue_hand_over(
            steps,
            session.log().clone(),
            folder.as_path().to_path_buf(),
            CopyStart::Installed,
            move |answer| {
                if answer.is_ok() {
                    queued_work.retain_until_exit();
                } else {
                    queued_slot.cancel_close();
                    queued_work.release();
                }
                let _ = send.send(answer);
            },
        );
        if let Err(error) = queued {
            slot.cancel_close();
            work.release();
            return Err(error);
        }
        receive
            .recv()
            .map_err(|error| LauncherError::io(&io::Error::other(error)))?
    })
    .await?
}

#[tauri::command]
async fn open_location(
    s: State<'_, Services>,
    kind: LocationKind,
    folder: String,
) -> Result<(), LauncherError> {
    s.allow("open_location")?;
    let folder = path(&folder)?;
    let opening = s.opening.clone();
    off_thread(&s.session, move |s| {
        let folder = folder.as_path();
        if kind == LocationKind::GameLog {
            let file = s.game_log(folder)?;
            return opening::open_file(opening.as_ref(), folder, &file);
        }
        // A linked installation must not be read even to resolve a configured saves folder.
        gdl_install::InstallFolder::at(folder).map_err(|error| LauncherError::folder(&error))?;
        let target: PathBuf = match kind {
            LocationKind::GameFolder => folder.into(),
            LocationKind::Saves => gdl_install::save_folder(folder)
                .map_err(|error| LauncherError::io(&io::Error::other(error)))?,
            LocationKind::Settings => folder.join(gdl_install::CONFIG_FOLDER),
            LocationKind::LauncherLogs => folder
                .join(gdl_install::STATE_DIR)
                .join(gdl_install::LOGS_DIR),
            LocationKind::GameLog => unreachable!("handled above"),
        };
        opening::open_folder(opening.as_ref(), &target)
    })
    .await?
}

#[tauri::command]
async fn open_link(s: State<'_, Services>, id: String) -> Result<(), LauncherError> {
    s.allow("open_link")?;
    let opening = s.opening.clone();
    off_thread(&s.session, move |s| {
        opening::open_link(opening.as_ref(), &s.link_url(&id)?)
    })
    .await?
}

#[tauri::command]
async fn diagnostics_copy(
    s: State<'_, Services>,
    folder: Option<String>,
    last_error: Option<Value>,
) -> Result<Diagnostics, LauncherError> {
    s.allow("diagnostics_copy")?;
    let folder = folder.as_deref().map(path).transpose()?;
    off_thread(&s.session, move |s| {
        s.diagnostics(folder.as_ref().map(PathArg::as_path), last_error.as_ref())
            .map(|text| Diagnostics { text })
    })
    .await?
}

#[tauri::command]
async fn license_texts(s: State<'_, Services>) -> Result<Vec<LicenceText>, LauncherError> {
    s.allow("license_texts")?;
    off_thread(&s.session, Session::licence_texts).await?
}

#[tauri::command]
async fn disc_icon(
    s: State<'_, Services>,
    folder: String,
) -> Result<Option<DiscIconView>, LauncherError> {
    s.allow("disc_icon")?;
    let folder = path(&folder)?;
    off_thread(&s.session, move |s| s.disc_icon(folder.as_path())).await?
}

#[tauri::command]
async fn prefs_set<R: Runtime>(
    window: WebviewWindow<R>,
    s: State<'_, Services>,
    patch: PrefsPatch,
) -> Result<PrefsView, LauncherError> {
    s.allow("prefs_set")?;
    let preferences = s.preferences.clone();
    off_thread(&s.session, move |s| {
        // Concurrent size changes must apply in the same order they are saved.
        let _preferences = lock(&preferences);
        let view = s.prefs_set(patch)?;
        window
            .set_zoom(view.text_size)
            .map_err(|error| LauncherError::io(&io::Error::other(error)))?;
        Ok(view)
    })
    .await?
}

#[tauri::command]
async fn expansions_status(
    s: State<'_, Services>,
    folder: String,
) -> Result<[ExpansionCard; 2], LauncherError> {
    s.allow("expansions_status")?;
    let folder = path(&folder)?;
    off_thread(&s.session, move |s| s.expansions_status(folder.as_path())).await?
}

#[tauri::command]
async fn plan_expansion(
    s: State<'_, Services>,
    folder: String,
    platform: ExpansionId,
    source: String,
) -> Result<ExpansionPlanView, LauncherError> {
    s.allow("plan_expansion")?;
    let source = path(&source)?;
    let parsed = path(&folder)?;
    let jobs = s.jobs.clone();
    off_thread(&s.session, move |s| {
        let mut jobs = lock(&jobs);
        let view = s.plan_expansion(parsed.as_path(), platform, source.as_path())?;
        jobs.remember(&view.plan_id, &folder);
        Ok(view)
    })
    .await?
}

#[tauri::command]
async fn plan_expansion_change(
    s: State<'_, Services>,
    folder: String,
    platform: ExpansionId,
    request: ChangeRequestView,
) -> Result<ChangePlanView, LauncherError> {
    s.allow("plan_expansion_change")?;
    let parsed = path(&folder)?;
    let jobs = s.jobs.clone();
    off_thread(&s.session, move |s| {
        let mut jobs = lock(&jobs);
        let view = s.plan_expansion_change(parsed.as_path(), platform, request)?;
        jobs.remember(&view.plan_id, &folder);
        Ok(view)
    })
    .await?
}

// The window commands stay synchronous, so a move starts while the pointer is still held.
#[tauri::command]
fn window_minimize<R: Runtime>(
    window: WebviewWindow<R>,
    s: State<'_, Services>,
) -> Result<(), LauncherError> {
    s.allow("window_minimize")?;
    s.frame(&window).minimize()
}

#[tauri::command]
fn window_close<R: Runtime>(
    window: WebviewWindow<R>,
    s: State<'_, Services>,
) -> Result<(), LauncherError> {
    s.allow("window_close")?;
    s.frame(&window).close()
}

#[tauri::command]
fn window_drag<R: Runtime>(
    window: WebviewWindow<R>,
    s: State<'_, Services>,
) -> Result<(), LauncherError> {
    s.allow("window_drag")?;
    s.frame(&window).drag()
}

#[tauri::command]
async fn launch_settings_set(
    s: State<'_, Services>,
    folder: String,
    automatic_updates: bool,
) -> Result<FolderView, LauncherError> {
    s.allow("launch_settings_set")?;
    let folder = path(&folder)?;
    off_thread(&s.session, move |s| {
        s.launch_settings_set(folder.as_path(), automatic_updates)
    })
    .await?
}

#[tauri::command]
async fn selfcheck_states(s: State<'_, Services>) -> Result<Vec<PageState>, LauncherError> {
    s.allow("selfcheck_states")?;
    if s.mode == RunMode::Window {
        return Err(problem(SessionError::NotChecking));
    }
    off_thread(&s.session, |_| gdl_session::check_states::page_states()).await
}

#[cfg(test)]
mod tests {
    use std::collections::{BTreeMap, BTreeSet, VecDeque};
    use std::ffi::OsString;
    use std::fs;
    use std::io;
    use std::path::{Path, PathBuf};
    use std::sync::atomic::{AtomicUsize, Ordering};
    use std::sync::{Arc, Condvar, Mutex};
    use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

    use gdl_fixtures::{
        InstallFixture, RuntimeFiles, StandInAsk, StandInHold, StandInRecord, place_stand_in,
        pretty_json, snapshot, synthetic_iso,
    };
    use gdl_install::{
        DiscTrust, InstallFolder, JOURNAL_DIR, JOURNAL_SCHEMA, MIN_LAUNCHER, STATE_DIR,
    };
    use gdl_release::{FeedConfig, Platform, ProxySettings, Version};
    use gdl_session::error::{LauncherError, SessionError};
    use gdl_session::job::JobEvent;
    use gdl_session::session::{Session, SessionEnv, StartHint};
    use gdl_session::view::input::{Purpose, Slot};
    use gdl_session::window_args::WindowArgs;
    use serde_json::{Value, json};
    use tauri::ipc::{CallbackFn, InvokeBody, InvokeResponse};
    use tauri::test::{INVOKE_KEY, MockRuntime};
    use tauri::webview::InvokeRequest;
    use tauri::{Listener, Manager, WebviewWindow};

    use crate::dialogs::Dialogs;
    use crate::events::{CopyStart, HandOver};
    use crate::frame::Frame;
    use crate::opening::Opening;
    use crate::window::game_tests::RecordedGameWindow;

    use super::{CHECKING_COMMANDS, COMMANDS, FRAME_COMMANDS, RunMode, Services, register};

    const VERSION: &str = "1.0.0-beta";
    const WAIT: Duration = Duration::from_secs(10);
    /// The channel the harness hears an automatic run's update on before a page attaches one.
    const AUTOMATIC_EVENTS: u32 = u32::MAX;
    /// Cleanup can still observe the session's reaped child if event delivery itself failed.
    const GAME_REAP_POLL: Duration = Duration::from_millis(10);
    const SHAPES: &str = include_str!("../../crates/gdl-session/tests/data/ipc-shapes.json");

    #[derive(Default)]
    struct ScriptedDialogs {
        files: Mutex<VecDeque<Option<PathBuf>>>,
        folders: Mutex<VecDeque<Option<PathBuf>>>,
        calls: Mutex<Vec<String>>,
    }

    impl Dialogs for ScriptedDialogs {
        fn pick_file(&self, slot: Slot) -> Option<PathBuf> {
            self.calls.lock().unwrap().push(format!("file:{slot:?}"));
            self.files.lock().unwrap().pop_front().flatten()
        }

        fn pick_folder(&self, purpose: Purpose) -> Option<PathBuf> {
            self.calls
                .lock()
                .unwrap()
                .push(format!("folder:{purpose:?}"));
            self.folders.lock().unwrap().pop_front().flatten()
        }
    }

    #[derive(Default)]
    struct RecordingOpening(Mutex<Vec<(String, String)>>);

    impl Opening for RecordingOpening {
        fn folder(&self, path: &Path) -> io::Result<()> {
            self.0.lock().unwrap().push(("folder".into(), native(path)));
            Ok(())
        }

        fn file(&self, path: &Path) -> io::Result<()> {
            self.0.lock().unwrap().push(("file".into(), native(path)));
            Ok(())
        }

        fn link(&self, url: &str) -> io::Result<()> {
            self.0.lock().unwrap().push(("link".into(), url.into()));
            Ok(())
        }
    }

    /// Records what the page asked of its window, refusing it when told to.
    #[derive(Default)]
    struct RecordingFrame {
        calls: Mutex<Vec<&'static str>>,
        refuse: Mutex<bool>,
    }

    impl RecordingFrame {
        fn record(&self, call: &'static str) -> Result<(), LauncherError> {
            self.calls.lock().unwrap().push(call);
            if *self.refuse.lock().unwrap() {
                return Err(LauncherError::io(&io::Error::other("the window refused")));
            }
            Ok(())
        }

        fn calls(&self) -> Vec<&'static str> {
            self.calls.lock().unwrap().clone()
        }
    }

    impl Frame for RecordingFrame {
        fn minimize(&self) -> Result<(), LauncherError> {
            self.record("minimize")
        }

        fn close(&self) -> Result<(), LauncherError> {
            self.record("close")
        }

        fn drag(&self) -> Result<(), LauncherError> {
            self.record("drag")
        }
    }

    #[derive(Default)]
    struct Messages {
        values: Mutex<Vec<(u32, usize, Value)>>,
        changed: Condvar,
        pause: Mutex<Option<Arc<DeliveryPause>>>,
    }

    struct DeliveryPause {
        kind: &'static str,
        released: Mutex<bool>,
        changed: Condvar,
    }

    struct PausedDelivery(Arc<DeliveryPause>);

    impl Drop for PausedDelivery {
        fn drop(&mut self) {
            *self.0.released.lock().unwrap() = true;
            self.0.changed.notify_all();
        }
    }

    impl Messages {
        fn pause(&self, kind: &'static str) -> PausedDelivery {
            let pause = Arc::new(DeliveryPause {
                kind,
                released: Mutex::new(false),
                changed: Condvar::new(),
            });
            *self.pause.lock().unwrap() = Some(pause.clone());
            PausedDelivery(pause)
        }

        fn capture(&self, channel: u32, index: usize, value: Value) {
            let pause = self
                .pause
                .lock()
                .unwrap()
                .clone()
                .filter(|pause| value["kind"] == pause.kind);
            self.values.lock().unwrap().push((channel, index, value));
            self.changed.notify_all();
            if let Some(pause) = pause {
                let (released, _) = pause
                    .changed
                    .wait_timeout_while(pause.released.lock().unwrap(), WAIT, |released| !*released)
                    .unwrap();
                assert!(
                    *released,
                    "paused channel delivery must be released within its wait"
                );
            }
        }

        fn wait_for(&self, channel: u32, kind: &str) -> bool {
            let deadline = Instant::now() + WAIT;
            let mut values = self.values.lock().unwrap();
            loop {
                if values
                    .iter()
                    .any(|(id, _, value)| *id == channel && value["kind"] == kind)
                {
                    return true;
                }
                let Some(left) = deadline.checked_duration_since(Instant::now()) else {
                    return false;
                };
                values = self.changed.wait_timeout(values, left).unwrap().0;
            }
        }

        fn channel(&self, channel: u32) -> Vec<Value> {
            let values = self.values.lock().unwrap();
            let messages: Vec<_> = values.iter().filter(|(id, _, _)| *id == channel).collect();
            for (expected, (_, actual, _)) in messages.iter().enumerate() {
                assert_eq!(*actual, expected, "channel messages keep their send order");
            }
            messages
                .into_iter()
                .map(|(_, _, value)| value.clone())
                .collect()
        }
    }

    struct Harness {
        app: tauri::App<MockRuntime>,
        window: WebviewWindow<MockRuntime>,
        session: Arc<Session>,
        dialogs: Arc<ScriptedDialogs>,
        opening: Arc<RecordingOpening>,
        messages: Arc<Messages>,
        hand_over: Arc<CommandHandOver>,
        game_window: Arc<RecordedGameWindow>,
        frame: Arc<RecordingFrame>,
        game_hold: Option<StandInHold>,
        root: tempfile::TempDir,
    }

    struct CommandHandOver {
        session: Arc<Session>,
        calls: Mutex<Vec<&'static str>>,
        owns_instance: Mutex<bool>,
        defer: Mutex<bool>,
        refuse_dispatch: Mutex<bool>,
        pending: Mutex<Option<Box<dyn FnOnce() + Send>>>,
        changed: Condvar,
    }

    /// Failed assertions release the queued callback before joining their own bounded IPC caller.
    struct DeferredCall {
        hand_over: Arc<CommandHandOver>,
        completed: std::sync::mpsc::Receiver<()>,
        thread: Option<std::thread::JoinHandle<Result<Value, Value>>>,
    }

    struct CallCompletion(std::sync::mpsc::SyncSender<()>);

    impl Drop for CallCompletion {
        fn drop(&mut self) {
            let _ = self.0.send(());
        }
    }

    impl DeferredCall {
        fn open(harness: &Harness, target: String) -> Self {
            let window = harness.window.clone();
            let (send, completed) = std::sync::mpsc::sync_channel(1);
            let thread = std::thread::spawn(move || {
                let _completed = CallCompletion(send);
                Harness::call_from(&window, "open_installed_launcher", json!({"folder":target}))
            });
            Self {
                hand_over: harness.hand_over.clone(),
                completed,
                thread: Some(thread),
            }
        }

        fn answer(mut self) -> Result<Value, Value> {
            self.completed
                .recv_timeout(WAIT)
                .expect("queued IPC must finish within its wait");
            self.thread.take().unwrap().join().unwrap()
        }
    }

    impl Drop for DeferredCall {
        fn drop(&mut self) {
            if let Some(thread) = self.thread.take() {
                *self.hand_over.defer.lock().unwrap() = false;
                let pending = self.hand_over.pending.lock().unwrap().take();
                if let Some(pending) = pending {
                    pending();
                }
                // The IPC caller itself has a finite wait; this includes its failure unwind.
                let completed = self.completed.recv_timeout(WAIT + WAIT).is_ok();
                if completed {
                    let _ = thread.join();
                } else if !std::thread::panicking() {
                    panic!("queued IPC caller did not finish after releasing its callback");
                }
            }
        }
    }

    impl CommandHandOver {
        fn wait_pending(&self) {
            let (pending, _) = self
                .changed
                .wait_timeout_while(self.pending.lock().unwrap(), WAIT, |pending| {
                    pending.is_none()
                })
                .unwrap();
            assert!(pending.is_some(), "hand-over must reach the native queue");
        }

        fn run_pending(&self) {
            let pending = self.pending.lock().unwrap().take().unwrap();
            pending();
        }

        fn second_start(&self) -> bool {
            let forwards = *self.owns_instance.lock().unwrap();
            self.calls.lock().unwrap().push(if forwards {
                "forward"
            } else {
                "second-primary"
            });
            forwards
        }
    }

    impl HandOver for CommandHandOver {
        fn dispatch(&self, work: Box<dyn FnOnce() + Send>) -> Result<(), LauncherError> {
            self.calls.lock().unwrap().push("dispatch");
            if *self.refuse_dispatch.lock().unwrap() {
                return Err(LauncherError::io(&io::Error::other("native queue refused")));
            }
            let defer = self.defer.lock().unwrap();
            if *defer {
                assert!(self.pending.lock().unwrap().replace(work).is_none());
                self.changed.notify_all();
            } else {
                drop(defer);
                work();
            }
            Ok(())
        }

        fn destroy_single_instance(&self) {
            *self.owns_instance.lock().unwrap() = false;
            self.calls.lock().unwrap().push("destroy");
        }

        fn start_copy(&self, root: &Path, kind: CopyStart) -> Result<u32, LauncherError> {
            assert!(*self.owns_instance.lock().unwrap());
            self.calls.lock().unwrap().push("start");
            match kind {
                CopyStart::Installed => self.session.hand_over_installed_launcher(root),
                CopyStart::AfterUpdate => self.session.hand_over(root),
                CopyStart::PlayAfterUpdate => self.session.hand_over_and_play(root),
            }
        }

        fn flush_log(&self) {
            panic!("a refused copy must not reach flush");
        }
        fn exit(&self) {
            panic!("a refused copy must not exit");
        }
    }

    impl Harness {
        fn new(mode: RunMode) -> Self {
            Self::with_platform(mode, None)
        }

        fn with_platform(mode: RunMode, platform: Option<Platform>) -> Self {
            Self::with_inputs(
                mode,
                platform,
                tempfile::tempdir().unwrap(),
                Vec::new(),
                None,
            )
        }

        fn with_game(held: bool) -> Self {
            let root = tempfile::tempdir().unwrap();
            let hold =
                held.then(|| StandInHold::with_timeout(&root.path().join("held"), WAIT).unwrap());
            let ask = StandInAsk::recording(&root.path().join("game-record.json"));
            let environment = hold
                .as_ref()
                .map_or_else(|| ask.environment([]), |hold| hold.environment(&ask, []));
            Self::with_inputs(
                RunMode::Window,
                Platform::of_this_build(),
                root,
                environment,
                hold,
            )
        }

        fn with_inputs(
            mode: RunMode,
            platform: Option<Platform>,
            root: tempfile::TempDir,
            environment: Vec<(OsString, OsString)>,
            game_hold: Option<StandInHold>,
        ) -> Self {
            let session = Arc::new(Session::new(
                SessionEnv {
                    running: Version::parse(VERSION).unwrap(),
                    commit: None,
                    features: &[],
                    // With no target platform, an update request refuses before reaching a feed.
                    platform,
                    web_engine: None,
                    web_engine_defaults: Vec::new(),
                    own: Ok(None),
                    own_path: None,
                    home: root.path().join("home"),
                    config_dir: root.path().join("config"),
                    local_data_dir: root.path().join("local"),
                    environment,
                    feed: FeedConfig::github(VERSION, ProxySettings::none()),
                    now,
                    disc_trust: DiscTrust::shipped(),
                },
                &WindowArgs {
                    directory: Some(root.path().join("initial")),
                    ..WindowArgs::default()
                },
                StartHint::None,
            ));
            let dialogs = Arc::new(ScriptedDialogs::default());
            let opening = Arc::new(RecordingOpening::default());
            let hand_over = Arc::new(CommandHandOver {
                session: session.clone(),
                calls: Mutex::new(Vec::new()),
                owns_instance: Mutex::new(true),
                defer: Mutex::new(false),
                refuse_dispatch: Mutex::new(false),
                pending: Mutex::new(None),
                changed: Condvar::new(),
            });
            let mut services =
                Services::new(mode, session.clone(), dialogs.clone(), opening.clone());
            services.hand_over = Some(hand_over.clone());
            let game_window = Arc::new(RecordedGameWindow::new(true));
            services.game_window = Some(game_window.clone());
            let frame = Arc::new(RecordingFrame::default());
            services.frame = Some(frame.clone());
            let messages = Arc::new(Messages::default());
            let heard = messages.clone();
            let index = AtomicUsize::new(0);
            services.automatic_listener = Some(Arc::new(move |event: &JobEvent| {
                heard.capture(
                    AUTOMATIC_EVENTS,
                    index.fetch_add(1, Ordering::Relaxed),
                    serde_json::to_value(event).unwrap(),
                );
                true
            }));
            let capture = messages.clone();
            let slot = Arc::new(crate::window::WindowSlot::default());
            slot.install_for_test(session.log().clone());
            let builder = tauri::test::mock_builder()
                .manage(services)
                .manage(session.clone())
                .manage(slot)
                .channel_interceptor(move |_, callback, index, body| {
                    let value = body.clone().deserialize::<Value>().unwrap();
                    capture.capture(callback.0, index, value);
                    true
                });
            let app = register(builder)
                .build(crate::context::<MockRuntime>())
                .unwrap();
            let window = tauri::WebviewWindowBuilder::new(&app, "main", Default::default())
                .build()
                .unwrap();
            Self {
                app,
                window,
                session,
                dialogs,
                opening,
                messages,
                hand_over,
                game_window,
                frame,
                game_hold,
                root,
            }
        }

        fn call(&self, command: &str, args: Value) -> Result<Value, Value> {
            Self::call_from(&self.window, command, args)
        }

        fn close_request(&self, label: &str) -> usize {
            let mut prevented = 0;
            crate::window::route_event(
                self.app.handle(),
                crate::lifecycle::Event::CloseRequested { label },
                || prevented += 1,
                || panic!("a close cannot prevent an exit request"),
            );
            prevented
        }

        fn exit_request(&self, code: Option<i32>) -> usize {
            let mut prevented = 0;
            crate::window::route_event(
                self.app.handle(),
                crate::lifecycle::Event::ExitRequested { code },
                || panic!("an exit cannot prevent a close request"),
                || prevented += 1,
            );
            prevented
        }

        fn destroyed(&self) {
            self.game_window.set_exists(false);
            crate::window::route_event(
                self.app.handle(),
                crate::lifecycle::Event::Destroyed {
                    label: crate::window::WINDOW_LABEL,
                },
                || panic!("destruction cannot prevent a close request"),
                || panic!("destruction cannot prevent an exit request"),
            );
        }

        fn call_from(
            window: &WebviewWindow<MockRuntime>,
            command: &str,
            args: Value,
        ) -> Result<Value, Value> {
            let (send, receive) = std::sync::mpsc::sync_channel(1);
            window.as_ref().clone().on_message(
                InvokeRequest {
                    cmd: command.into(),
                    callback: CallbackFn(0),
                    error: CallbackFn(1),
                    url: if cfg!(windows) {
                        "http://tauri.localhost"
                    } else {
                        "tauri://localhost"
                    }
                    .parse()
                    .unwrap(),
                    body: InvokeBody::Json(args),
                    headers: Default::default(),
                    invoke_key: INVOKE_KEY.into(),
                },
                Box::new(move |_, _, response, _, _| {
                    let _ = send.send(response);
                }),
            );
            match receive
                .recv_timeout(WAIT)
                .expect("the IPC command must answer within its wait")
            {
                InvokeResponse::Ok(body) => Ok(body.clone().deserialize::<Value>().unwrap()),
                InvokeResponse::Err(error) => Err(error.0),
            }
        }

        fn folder(&self, name: &str) -> PathBuf {
            self.root.path().join(name)
        }

        fn installed(&self, name: &str) -> PathBuf {
            let folder = self.folder(name);
            let platform = Platform::of_this_build().unwrap();
            InstallFixture::write(&folder, RuntimeFiles::standard(platform.as_str(), VERSION))
                .unwrap();
            folder
        }

        fn choose(&self, folder: &Path) -> Value {
            self.dialogs
                .folders
                .lock()
                .unwrap()
                .push_back(Some(folder.into()));
            self.call("install_locate", json!({})).unwrap()
        }

        fn pending(&self) -> (PathBuf, PathBuf) {
            let folder = self.installed("pending");
            let journal = folder
                .join(STATE_DIR)
                .join(JOURNAL_DIR)
                .join(gdl_install::expansions::N64_JOURNAL);
            fs::create_dir_all(journal.parent().unwrap()).unwrap();
            fs::write(
                &journal,
                pretty_json(&json!({
                    "schema": JOURNAL_SCHEMA, "minLauncher": MIN_LAUNCHER,
                })),
            )
            .unwrap();
            assert_eq!(self.choose(&folder)["found"]["mode"], "recover");
            (folder, journal)
        }
    }

    impl Drop for Harness {
        fn drop(&mut self) {
            if let Some(hold) = &mut self.game_hold {
                let _ = hold.release();
            }
            if self.session.game_status().state != "idle" {
                // The watcher runs only after wait has reaped this fixture's own child.
                let observed = self.game_window.wait_for_exit_if_any(1);
                let deadline = Instant::now() + WAIT;
                while self.session.game_status().state == "running" && Instant::now() < deadline {
                    std::thread::sleep(GAME_REAP_POLL);
                }
                if !std::thread::panicking() {
                    assert_ne!(
                        self.session.game_status().state,
                        "running",
                        "the IPC test must reap its game"
                    );
                    assert!(
                        observed.is_some(),
                        "the game watcher must finish its window effects"
                    );
                }
            }
            self.game_window.discard_lingers();
            // Only this session's worker can be cancelled; every filesystem lock is scoped
            // inside its test and drops before the harness during unwinding.
            if let Ok(view) = self.session.open()
                && let Some(job) = view.job
            {
                let _ = self.session.cancel(&job.job_id);
            }
            let idle = self.session.wait_idle(WAIT);
            if !std::thread::panicking() {
                assert!(idle, "the IPC test must not leave a worker behind");
            }
        }
    }

    fn now() -> SystemTime {
        UNIX_EPOCH + Duration::from_secs(1_700_000_000)
    }

    fn native(path: &Path) -> String {
        path.to_str()
            .expect("synthetic paths are Unicode")
            .to_owned()
    }

    fn golden_arguments() -> Vec<(String, Value)> {
        let shapes: Value = serde_json::from_str(SHAPES).unwrap();
        shapes["arguments"]
            .as_array()
            .unwrap()
            .iter()
            .map(|entry| {
                (
                    entry["command"].as_str().unwrap().to_owned(),
                    entry["args"].clone(),
                )
            })
            .collect()
    }

    fn assert_rule(result: Result<Value, Value>, rule: &str) -> Value {
        let error = result.unwrap_err();
        assert_eq!(error["rule"], rule, "{error}");
        error
    }

    fn csp_directives(policy: &str) -> BTreeMap<&str, BTreeSet<&str>> {
        let mut directives = BTreeMap::new();
        for directive in policy.split(';') {
            let mut words = directive.split_whitespace();
            if let Some(name) = words.next() {
                assert!(
                    directives.insert(name, words.collect()).is_none(),
                    "repeated CSP directive: {name}"
                );
            }
        }
        directives
    }

    #[test]
    fn every_command_is_registered_and_takes_its_golden_arguments() {
        let harness = Harness::new(RunMode::Check);
        let arguments = golden_arguments();
        let registered: BTreeSet<_> = COMMANDS.iter().copied().collect();
        let covered: BTreeSet<_> = arguments
            .iter()
            .map(|(command, _)| command.as_str())
            .collect();
        assert_eq!(covered, registered);
        for (command, args) in arguments {
            if let Err(error) = harness.call(&command, args) {
                assert!(
                    error.is_object(),
                    "{command} rejected its IPC call: {error}"
                );
                assert!(error["code"].is_string(), "{command}: {error}");
            }
        }
    }

    #[test]
    fn check_and_preview_refuse_every_other_command_before_any_service_call() {
        for mode in [RunMode::Check, RunMode::Preview] {
            let harness = Harness::new(mode);
            let before = snapshot(harness.root.path()).unwrap();
            for (command, args) in golden_arguments() {
                // A preview's window may still be moved, minimised and closed.
                if CHECKING_COMMANDS.contains(&command.as_str())
                    || (mode == RunMode::Preview && FRAME_COMMANDS.contains(&command.as_str()))
                {
                    continue;
                }
                let error = assert_rule(harness.call(&command, args), "checking");
                assert_eq!(error["code"], "internal");
            }
            assert!(harness.dialogs.calls.lock().unwrap().is_empty());
            assert!(harness.opening.0.lock().unwrap().is_empty());
            assert!(harness.messages.values.lock().unwrap().is_empty());
            assert!(harness.hand_over.calls.lock().unwrap().is_empty());
            assert!(harness.game_window.calls().is_empty());
            assert!(harness.frame.calls().is_empty());
            assert_eq!(snapshot(harness.root.path()).unwrap(), before);
        }
    }

    #[test]
    fn frame_commands_act_in_a_window_and_a_preview() {
        for mode in [RunMode::Window, RunMode::Preview] {
            let harness = Harness::new(mode);
            let before = snapshot(harness.root.path()).unwrap();
            for command in FRAME_COMMANDS {
                assert_eq!(harness.call(command, json!({})).unwrap(), Value::Null);
            }
            assert_eq!(harness.frame.calls(), ["minimize", "close", "drag"]);
            // A refusal from the window reaches the page whole, as any native failure does.
            *harness.frame.refuse.lock().unwrap() = true;
            let error = assert_rule(harness.call("window_drag", json!({})), "io");
            assert_eq!(error["code"], "io.failed");
            assert!(
                error["detail"]
                    .as_str()
                    .unwrap()
                    .contains("the window refused")
            );
            assert_eq!(harness.frame.calls(), ["minimize", "close", "drag", "drag"]);
            assert!(harness.dialogs.calls.lock().unwrap().is_empty());
            assert!(harness.opening.0.lock().unwrap().is_empty());
            assert!(harness.hand_over.calls.lock().unwrap().is_empty());
            assert!(harness.game_window.calls().is_empty());
            assert_eq!(snapshot(harness.root.path()).unwrap(), before);
        }
    }

    #[test]
    fn frame_commands_are_refused_while_checking() {
        let harness = Harness::new(RunMode::Check);
        for command in FRAME_COMMANDS {
            let error = assert_rule(harness.call(command, json!({})), "checking");
            assert_eq!(error["code"], "internal");
        }
        assert!(harness.frame.calls().is_empty());
    }

    #[test]
    fn selfcheck_states_are_only_available_to_check_and_preview() {
        assert_rule(
            Harness::new(RunMode::Window).call("selfcheck_states", json!({})),
            "notChecking",
        );
        for mode in [RunMode::Check, RunMode::Preview] {
            let states = Harness::new(mode)
                .call("selfcheck_states", json!({}))
                .unwrap();
            assert!(!states.as_array().unwrap().is_empty());
        }
    }

    #[test]
    fn selfcheck_layout_reaches_the_mock_window_only_in_check_mode_and_within_bounds() {
        let original = golden_arguments()
            .into_iter()
            .find(|(command, _)| command == "selfcheck_layout")
            .unwrap()
            .1;
        for mode in [RunMode::Window, RunMode::Preview] {
            let harness = Harness::new(mode);
            let before = snapshot(harness.root.path()).unwrap();
            assert_rule(
                harness.call("selfcheck_layout", original.clone()),
                "notChecking",
            );
            assert_eq!(snapshot(harness.root.path()).unwrap(), before);
        }
        let harness = Harness::new(RunMode::Check);
        let before = snapshot(harness.root.path()).unwrap();
        for args in [
            original,
            json!({"width":720.0,"height":467.0,"zoom":1.0}),
            json!({"width":1920.0,"height":1200.0,"zoom":3.0}),
            json!({"width":720.0,"height":467.0,"zoom":2.25}),
        ] {
            assert!(harness.call("selfcheck_layout", args).unwrap().is_null());
        }
        for (key, outside) in [
            ("width", 719.0),
            ("width", 1921.0),
            ("height", 466.0),
            ("height", 1201.0),
            ("zoom", 0.99),
            ("zoom", 3.01),
        ] {
            let mut args = json!({"width":1080.0,"height":700.0,"zoom":1.0});
            args[key] = outside.into();
            let error = assert_rule(harness.call("selfcheck_layout", args), "io");
            assert_eq!(error["code"], "io.failed");
        }
        for args in [
            json!({"height":700.0,"zoom":1.0}),
            json!({"width":"1080","height":700.0,"zoom":1.0}),
            json!({"width":1080.0,"height":700.0,"zoom":null}),
        ] {
            assert!(
                harness
                    .call("selfcheck_layout", args)
                    .unwrap_err()
                    .is_string()
            );
        }
        assert_eq!(snapshot(harness.root.path()).unwrap(), before);
        assert!(harness.dialogs.calls.lock().unwrap().is_empty());
        assert!(harness.opening.0.lock().unwrap().is_empty());
    }

    #[test]
    fn selfcheck_report_requires_its_matching_isolated_run_and_measured_preview() {
        let report = golden_arguments()
            .into_iter()
            .find(|(command, _)| command == "selfcheck_report")
            .unwrap()
            .1;
        for mode in [RunMode::Window, RunMode::Check, RunMode::Preview] {
            let harness = Harness::new(mode);
            let before = snapshot(harness.root.path()).unwrap();
            assert_rule(
                harness.call("selfcheck_report", report.clone()),
                "notChecking",
            );
            assert_eq!(snapshot(harness.root.path()).unwrap(), before);
        }
        let check = WindowArgs {
            check_window: true,
            ..Default::default()
        };
        let preview = WindowArgs {
            preview: Some("w1".into()),
            ..Default::default()
        };
        for (mode, args) in [
            (RunMode::Window, check.clone()),
            (RunMode::Preview, check),
            (RunMode::Preview, preview.clone()),
            (
                RunMode::Check,
                WindowArgs {
                    measure: Some(1),
                    ..preview
                },
            ),
        ] {
            let harness = Harness::new(mode);
            let run = Arc::new(crate::check::CheckRun::new(&args).unwrap());
            let before = snapshot(harness.root.path()).unwrap();
            let private_before = snapshot(run.root()).unwrap();
            assert!(harness.app.manage(run.clone()));
            assert_rule(
                harness.call("selfcheck_report", report.clone()),
                "notChecking",
            );
            assert_eq!(snapshot(harness.root.path()).unwrap(), before);
            assert_eq!(snapshot(run.root()).unwrap(), private_before);
            assert!(harness.dialogs.calls.lock().unwrap().is_empty());
            assert!(harness.opening.0.lock().unwrap().is_empty());
            // The mock retains managed state; exercise the same explicit teardown as startup.
            run.finish().unwrap();
            assert!(!run.root().exists());
        }
    }

    #[test]
    fn selfcheck_report_rejects_unknown_nested_fields_before_dispatch() {
        let harness = Harness::new(RunMode::Check);
        let mut original = golden_arguments()
            .into_iter()
            .find(|(command, _)| command == "selfcheck_report")
            .unwrap()
            .1;
        original["report"]["measure"] = json!([{
            "state":"w1", "seconds":1.0, "frames":60,
            "p50Ms":16.0, "p95Ms":17.0, "longestMs":18.0,
            "over50Ms":0, "longFrames":null, "litGlows":0,
        }]);
        let before = snapshot(harness.root.path()).unwrap();
        for pointer in [
            "/report",
            "/report/checks/0",
            "/report/media",
            "/report/measure/0",
        ] {
            let mut args = original.clone();
            args.pointer_mut(pointer).unwrap()["unknown"] = true.into();
            let error = harness.call("selfcheck_report", args).unwrap_err();
            assert!(
                error.is_string(),
                "{pointer} must reject its field before dispatch: {error}"
            );
            assert!(error.as_str().unwrap().contains("unknown field"), "{error}");
        }
        for (pointer, wrong) in [
            ("/report/checks/0/passed", json!("true")),
            ("/report/media/forcedColors", json!(0)),
            ("/report/elapsedMs", Value::Null),
            ("/report/measure/0/frames", json!(-1)),
        ] {
            let mut args = original.clone();
            *args.pointer_mut(pointer).unwrap() = wrong;
            assert!(
                harness
                    .call("selfcheck_report", args)
                    .unwrap_err()
                    .is_string()
            );
        }
        assert_eq!(snapshot(harness.root.path()).unwrap(), before);
    }

    #[test]
    fn session_open_keeps_its_start_and_uses_only_the_temporary_roots() {
        let harness = Harness::new(RunMode::Window);
        let first = harness.call("session_open", json!({})).unwrap();
        let next = harness.call("session_open", json!({})).unwrap();
        assert_eq!(first["start"]["path"], native(&harness.folder("initial")));
        assert_eq!(next["start"]["path"], first["start"]["path"]);
        assert_eq!(first["startedBy"], "directory");
        assert!(first["job"].is_null());
        assert!(first["launcher"]["platform"].is_null());
    }

    #[test]
    fn ui_ready_starts_the_initial_update_check_once() {
        let harness = Harness::new(RunMode::Window);
        let (send, receive) = std::sync::mpsc::channel();
        harness.app.listen("update-status", move |event| {
            let _ = send.send(serde_json::from_str::<Value>(event.payload()).unwrap());
        });
        assert!(harness.call("ui_ready", json!({})).unwrap().is_null());
        assert!(harness.call("ui_ready", json!({})).unwrap().is_null());
        let status = receive.recv_timeout(WAIT).unwrap();
        assert_eq!(status["folder"], native(&harness.folder("initial")));
        assert!(status["error"].is_object());
        assert!(
            harness
                .app
                .state::<Services>()
                .update_started
                .load(std::sync::atomic::Ordering::Acquire)
        );
        assert!(receive.recv_timeout(Duration::from_millis(100)).is_err());
        assert!(harness.dialogs.calls.lock().unwrap().is_empty());
        assert!(harness.opening.0.lock().unwrap().is_empty());
    }

    #[test]
    fn a_relative_or_prefixed_path_is_refused() {
        let harness = Harness::new(RunMode::Window);
        for path in [
            "",
            "relative",
            "../game",
            "C:relative",
            r"\\?\C:\game",
            r"\\.\C:\game",
            "/absolute\0path",
        ] {
            for (command, args) in [
                (
                    "folder_open",
                    json!({"path":path, "purpose":"installation"}),
                ),
                ("install_inspect", json!({"path":path})),
                ("source_identify", json!({"path":path, "slot":"gamecube"})),
                ("plan_recover", json!({"folder":path})),
                ("open_installed_launcher", json!({"folder":path})),
                ("game_launch", json!({"folder":path})),
                ("expansions_status", json!({"folder":path})),
                ("disc_icon", json!({"folder":path})),
                ("open_location", json!({"folder":path, "kind":"gameFolder"})),
                (
                    "launch_settings_set",
                    json!({"folder":path, "automaticUpdates":true}),
                ),
            ] {
                assert_rule(harness.call(command, args), "pathRefused");
            }
        }
        assert!(harness.opening.0.lock().unwrap().is_empty());
        assert!(harness.hand_over.calls.lock().unwrap().is_empty());
    }

    #[test]
    fn an_install_folder_rust_never_gave_is_refused() {
        let harness = Harness::new(RunMode::Window);
        let folder = harness.folder("unoffered");
        let source = harness.folder("synthetic.iso");
        fs::write(&source, synthetic_iso()).unwrap();
        harness
            .call(
                "folder_open",
                json!({"path":native(&folder), "purpose":"installDestination"}),
            )
            .unwrap();
        harness
            .call("install_inspect", json!({"path":native(&folder)}))
            .unwrap();
        for (command, args) in [
            ("game_launch", json!({"folder":native(&folder)})),
            (
                "plan_install",
                json!({"source":native(&source), "folder":native(&folder)}),
            ),
            ("plan_recover", json!({"folder":native(&folder)})),
            ("open_installed_launcher", json!({"folder":native(&folder)})),
            (
                "plan_update",
                json!({"folder":native(&folder), "from":"auto"}),
            ),
            (
                "plan_expansion",
                json!({"folder":native(&folder), "source":native(&source), "platform":"n64"}),
            ),
            (
                "plan_expansion_change",
                json!({"folder":native(&folder), "platform":"n64", "request":{"kind":"forget"}}),
            ),
            (
                "launch_settings_set",
                json!({"folder":native(&folder), "automaticUpdates":false}),
            ),
        ] {
            assert_rule(harness.call(command, args), "pathNotGiven");
        }
        assert!(!folder.exists());
        harness
            .dialogs
            .folders
            .lock()
            .unwrap()
            .push_back(Some(folder.clone()));
        harness.call("pick_folder", json!({})).unwrap();
        assert_rule(
            harness.call(
                "plan_install",
                json!({"source":native(&source), "folder":native(&folder)}),
            ),
            "noRuntime",
        );
    }

    #[test]
    fn play_reports_the_game_and_a_reopened_session_keeps_its_folder() {
        let mut harness = Harness::with_game(true);
        let shapes: Value = serde_json::from_str(SHAPES).unwrap();
        assert_eq!(
            harness.call("game_status", json!({})).unwrap(),
            shapes["GameStateIdle"]
        );
        let original = harness.call("session_open", json!({})).unwrap();
        let folder = harness.installed("chosen-game");
        place_stand_in(&folder.join(Platform::of_this_build().unwrap().executable())).unwrap();
        harness.choose(&folder);
        let args = json!({"folder":native(&folder)});
        let running = harness.call("game_launch", args.clone()).unwrap();
        assert_eq!(running["state"], "running");
        assert_eq!(running["folder"], native(&folder));
        assert!(running["pid"].as_u64().is_some_and(|pid| pid != 0));
        assert_eq!(harness.call("game_launch", args).unwrap(), running);
        assert_eq!(harness.call("game_status", json!({})).unwrap(), running);
        assert_eq!(harness.game_window.linger_count(), 1);
        assert_eq!(harness.game_window.states().len(), 1);
        harness.game_window.run_linger();
        harness.destroyed();
        harness.game_hold.as_mut().unwrap().release().unwrap();
        let ended = harness.game_window.wait_for_exit(1);
        assert_eq!(ended.state, "exited");
        assert!(ended.exit.as_ref().unwrap().unexpected);
        assert!(harness.game_window.calls().contains(&"reopen"));
        let wire = serde_json::to_value(&ended).unwrap();
        assert_eq!(harness.call("game_status", json!({})).unwrap(), wire);
        let reopened = harness.call("session_open", json!({})).unwrap();
        assert_eq!(reopened["hint"], "gameStopped");
        assert_eq!(reopened["start"]["path"], native(&folder));
        assert_ne!(reopened["start"]["path"], original["start"]["path"]);
        assert_eq!(reopened["game"], wire);
        let record = StandInRecord::read(&harness.folder("game-record.json")).unwrap();
        assert_eq!(record.folder, folder);
        assert_eq!(record.args.len(), 1);
    }

    #[test]
    fn an_immediate_game_exit_is_kept_whichever_side_of_the_reply_it_arrives() {
        let harness = Harness::with_game(false);
        let folder = harness.installed("quick-game");
        place_stand_in(&folder.join(Platform::of_this_build().unwrap().executable())).unwrap();
        harness.choose(&folder);
        let answer = harness
            .call("game_launch", json!({"folder":native(&folder)}))
            .unwrap();
        let ended = harness.game_window.wait_for_exit(1);
        assert_eq!(answer["state"], "running");
        assert_eq!(answer["pid"], serde_json::to_value(ended.pid).unwrap());
        assert_eq!(harness.game_window.states().last(), Some(&ended));
        if harness.game_window.linger_count() != 0 {
            harness.game_window.run_linger();
        }
        assert!(!harness.game_window.calls().contains(&"destroy"));
        assert_eq!(
            harness.call("game_status", json!({})).unwrap(),
            serde_json::to_value(ended).unwrap()
        );
    }

    #[test]
    fn a_refused_game_start_preserves_its_typed_error_and_has_no_window_effects() {
        let harness = Harness::new(RunMode::Window);
        let folder = harness.folder("absent-game");
        harness.choose(&folder);
        let expected = harness
            .session
            .game_launch(&folder, Arc::new(NoGameEnd))
            .unwrap_err();
        let error = harness
            .call("game_launch", json!({"folder":native(&folder)}))
            .unwrap_err();
        assert_eq!(error, serde_json::to_value(expected).unwrap());
        assert!(harness.game_window.states().is_empty());
        assert_eq!(harness.game_window.linger_count(), 0);
        assert_eq!(
            harness.call("game_status", json!({})).unwrap()["state"],
            "idle"
        );
    }

    struct NoGameEnd;
    impl gdl_session::session::GameWatcher for NoGameEnd {
        fn ended(&self, _: &gdl_session::view::game::GameState) {
            panic!("a refused start has no child");
        }
    }

    #[test]
    fn open_installed_launcher_needs_the_copy() {
        let platform = Platform::of_this_build().unwrap();
        let harness = Harness::with_platform(RunMode::Window, Some(platform));
        let folder = harness.folder("later");
        InstallFixture::write(&folder, RuntimeFiles::standard(platform.as_str(), "2.0.0")).unwrap();
        let copy = folder.join(gdl_install::installed_launcher_name(platform));
        fs::write(&copy, b"synthetic launcher, never executed").unwrap();
        assert_rule(
            harness.call("open_installed_launcher", json!({"folder":native(&folder)})),
            "pathNotGiven",
        );
        assert!(harness.hand_over.second_start());
        harness.choose(&folder);
        let offered = harness
            .call(
                "folder_open",
                json!({"path":native(&folder), "purpose":"installation"}),
            )
            .unwrap();
        assert!(
            offered["problem"]["actions"]
                .as_array()
                .unwrap()
                .contains(&json!("openInstalledLauncher"))
        );

        // This regular file is no executable; the OS refuses it without creating a child.
        let error = harness
            .call("open_installed_launcher", json!({"folder":native(&folder)}))
            .unwrap_err();
        assert_eq!(error["code"], "io.failed");
        assert_eq!(error["rule"], "io");
        assert!(harness.hand_over.second_start());

        // The command must judge the current file, not the page's earlier offer.
        fs::remove_file(&copy).unwrap();
        assert_rule(
            harness.call("open_installed_launcher", json!({"folder":native(&folder)})),
            "notOffered",
        );
        assert!(harness.hand_over.second_start());
        fs::create_dir(&copy).unwrap();
        assert_rule(
            harness.call("open_installed_launcher", json!({"folder":native(&folder)})),
            "notOffered",
        );
        assert!(harness.hand_over.second_start());
        fs::remove_dir(&copy).unwrap();
        let target = harness.folder("untouched");
        fs::create_dir(&target).unwrap();
        fs::write(target.join("kept.txt"), b"kept").unwrap();
        let before = snapshot(&target).unwrap();
        gdl_fixtures::link_folder(&copy, &target).unwrap();
        assert_rule(
            harness.call("open_installed_launcher", json!({"folder":native(&folder)})),
            "notOffered",
        );
        assert!(harness.hand_over.second_start());
        assert_eq!(snapshot(&target).unwrap(), before);

        let current = harness.installed("current");
        fs::write(
            current.join(gdl_install::installed_launcher_name(platform)),
            b"synthetic launcher, never executed",
        )
        .unwrap();
        harness.choose(&current);
        assert_rule(
            harness.call(
                "open_installed_launcher",
                json!({"folder":native(&current)}),
            ),
            "notOffered",
        );
        assert!(harness.hand_over.second_start());
        assert_eq!(
            *harness.hand_over.calls.lock().unwrap(),
            ["dispatch", "start", "forward"].repeat(6)
        );
        assert!(harness.app.get_webview_window("main").is_some());
    }

    #[test]
    fn locate_tells_a_cancel_from_nothing_found_and_authorizes_what_it_finds() {
        let harness = Harness::new(RunMode::Window);
        assert_eq!(
            harness.call("install_locate", json!({})).unwrap(),
            json!({"chosen":null,"found":null})
        );
        let empty = harness.folder("empty");
        fs::create_dir(&empty).unwrap();
        assert_eq!(
            harness.choose(&empty),
            json!({"chosen":native(&empty),"found":null})
        );
        let installed = harness.installed("container/game");
        let parent = installed.parent().unwrap();
        let located = harness.choose(parent);
        assert_eq!(located["chosen"], native(parent));
        assert_eq!(
            Path::new(located["found"]["path"].as_str().unwrap()),
            installed
        );
        assert_eq!(located["found"]["mode"], "launch");
        assert_rule(
            harness.call("plan_recover", json!({"folder":native(&installed)})),
            "notRecoverable",
        );
    }

    #[test]
    fn picked_and_dropped_sources_keep_the_same_report_and_wrong_slot_refusal() {
        let harness = Harness::new(RunMode::Window);
        let source = harness.folder("synthetic.iso");
        fs::write(&source, synthetic_iso()).unwrap();
        assert!(
            harness
                .call("pick_source", json!({"slot":"gamecube"}))
                .unwrap()
                .is_null()
        );
        harness
            .dialogs
            .files
            .lock()
            .unwrap()
            .push_back(Some(source.clone()));
        let picked = harness
            .call("pick_source", json!({"slot":"gamecube"}))
            .unwrap();
        let dropped = harness
            .call(
                "source_identify",
                json!({"path":native(&source),"slot":"gamecube"}),
            )
            .unwrap();
        assert_eq!(picked, dropped);
        assert_eq!(dropped["verdict"], "supported");
        assert_eq!(dropped["serial"], "GUNE5D");
        let wrong = harness
            .call(
                "source_identify",
                json!({"path":native(&source),"slot":"n64"}),
            )
            .unwrap();
        assert_eq!(wrong["problem"]["rule"], "wrongSlot");
        assert_eq!(wrong["problem"]["args"]["found"], "gamecube");
    }

    #[test]
    fn strict_input_types_reject_unknown_keys_and_variants() {
        let harness = Harness::new(RunMode::Check);
        for (command, args) in [
            (
                "folder_open",
                json!({"path":"relative","purpose":"unknown"}),
            ),
            ("pick_source", json!({"slot":"other"})),
            ("plan_update", json!({"folder":"relative","from":"file"})),
            ("open_location", json!({"folder":"relative","kind":"file"})),
            (
                "plan_expansion",
                json!({"folder":"relative","source":"relative","platform":"gamecube"}),
            ),
            (
                "plan_expansion_change",
                json!({"folder":"relative","platform":"n64","request":{"kind":"forget","extra":true}}),
            ),
            (
                "plan_expansion_change",
                json!({"folder":"relative","platform":"n64","request":{"kind":"check","tree":"../elsewhere"}}),
            ),
            ("prefs_set", json!({"patch":{"showExpansions":true}})),
        ] {
            let error = harness.call(command, args).unwrap_err();
            assert!(
                error.is_string(),
                "{command} must reject its argument before dispatch: {error}"
            );
            assert!(!error.as_str().unwrap().contains("not found"), "{error}");
        }
    }

    #[test]
    fn a_launcher_error_reaches_the_page_whole() {
        let harness = Harness::new(RunMode::Window);
        let expected = serde_json::to_value(LauncherError::session(&SessionError::JobUnknown {
            job: "j-99".into(),
        }))
        .unwrap();
        assert_eq!(
            harness
                .call("job_cancel", json!({"jobId":"j-99"}))
                .unwrap_err(),
            expected
        );
    }

    #[test]
    fn named_links_are_the_only_opened_links() {
        let harness = Harness::new(RunMode::Window);
        for (id, _) in gdl_session::links::LINKS {
            harness.call("open_link", json!({"id":id})).unwrap();
        }
        let calls = harness.opening.0.lock().unwrap().clone();
        assert_eq!(calls.len(), gdl_session::links::LINKS.len());
        for ((kind, actual), (id, _)) in calls.iter().zip(gdl_session::links::LINKS) {
            assert_eq!(kind, "link");
            assert_eq!(actual, &gdl_session::links::link_url(id).unwrap());
        }
        for id in ["https://example.invalid/", "file:///a", "unknown", "source"] {
            assert_rule(harness.call("open_link", json!({"id":id})), "linkUnknown");
        }
        assert_eq!(*harness.opening.0.lock().unwrap(), calls);
    }

    #[test]
    fn launch_settings_change_only_a_given_installation_and_answer_its_folder() {
        let harness = Harness::new(RunMode::Window);
        let folder = harness.installed("game");
        let settings = folder.join(STATE_DIR).join(gdl_install::LAUNCH_SETTINGS);
        let program = gdl_install::installed_launcher_name(Platform::of_this_build().unwrap());
        let args = |on: bool| json!({"folder":native(&folder), "automaticUpdates":on});
        assert_rule(
            harness.call("launch_settings_set", args(false)),
            "pathNotGiven",
        );
        assert!(!settings.exists());
        harness.choose(&folder);
        for on in [false, true] {
            let view = harness.call("launch_settings_set", args(on)).unwrap();
            assert_eq!(view["mode"], "launch");
            assert_eq!(
                view["automaticUpdates"],
                json!({"on": on, "canChange": true})
            );
            assert_eq!(
                fs::read_to_string(&settings).unwrap(),
                gdl_install::LaunchSettings::fresh(program, on)
            );
        }
        // An empty folder holds no installation this launcher may change, and stays empty.
        let empty = harness.folder("empty");
        fs::create_dir(&empty).unwrap();
        harness.choose(&empty);
        let error = assert_rule(
            harness.call(
                "launch_settings_set",
                json!({"folder":native(&empty), "automaticUpdates":true}),
            ),
            "notChangeable",
        );
        assert_eq!(error["code"], "internal");
        assert_eq!(fs::read_dir(&empty).unwrap().count(), 0);
        assert!(harness.opening.0.lock().unwrap().is_empty());
        assert_eq!(harness.dialogs.calls.lock().unwrap().len(), 2);
    }

    #[test]
    fn the_settings_location_opens_its_folder() {
        let harness = Harness::new(RunMode::Window);
        let folder = harness.installed("game");
        harness.choose(&folder);
        harness
            .call(
                "open_location",
                json!({"folder":native(&folder),"kind":"settings"}),
            )
            .unwrap();
        assert_eq!(
            *harness.opening.0.lock().unwrap(),
            [("folder".into(), native(&folder.join("config")))]
        );
        assert_rule(
            harness.call(
                "open_location",
                json!({"folder":native(&folder),"kind":"gameLog"}),
            ),
            "noGameLog",
        );
        assert_eq!(harness.opening.0.lock().unwrap().len(), 1);
    }

    #[test]
    fn preferences_only_write_the_harness_folder_in_each_mode() {
        for mode in [RunMode::Window, RunMode::Check, RunMode::Preview] {
            let harness = Harness::new(mode);
            let view = harness
                .call("prefs_set", json!({"patch":{"textSize":1.5}}))
                .unwrap();
            assert_eq!(view["textSize"], 1.5);
            let saved: Value =
                serde_json::from_slice(&fs::read(harness.folder("config/prefs.json")).unwrap())
                    .unwrap();
            assert_eq!(saved["textSize"], 1.5);
            assert_rule(
                harness.call("prefs_set", json!({"patch":{"textSize":1.1}})),
                "textSize",
            );
        }
    }

    #[test]
    fn cached_notes_read_is_optional_typed_and_never_requests_a_feed() {
        let harness = Harness::new(RunMode::Window);
        assert_eq!(
            harness
                .call(
                    "release_notes",
                    json!({"version":"9.0.0","cachedOnly":true})
                )
                .unwrap(),
            Value::Null
        );
        assert_rule(
            harness.call(
                "release_notes",
                json!({"version":"not-a-version","cachedOnly":true}),
            ),
            "notesUnavailable",
        );
        assert_rule(
            harness.call(
                "release_notes",
                json!({"version":"9.0.0","cachedOnly":false}),
            ),
            "noRuntime",
        );
        assert!(
            harness
                .call(
                    "release_notes",
                    json!({"version":"9.0.0","cachedOnly":"true"})
                )
                .is_err()
        );
    }

    #[test]
    fn read_commands_return_their_wire_values_without_a_feed() {
        let harness = Harness::new(RunMode::Window);
        let folder = harness.installed("game");
        let before = snapshot(&folder).unwrap();
        let cards = harness
            .call("expansions_status", json!({"folder":native(&folder)}))
            .unwrap();
        assert_eq!(cards.as_array().unwrap().len(), 2);
        assert_eq!(cards[0]["expansion"], "n64");
        assert_eq!(cards[1]["expansion"], "dreamcast");
        assert_eq!(cards[0]["state"], "absent");
        let status = harness
            .call("update_check", json!({"folder":null,"force":true}))
            .unwrap();
        assert_eq!(status["error"]["rule"], "noRuntime");
        assert_rule(
            harness.call("release_notes", json!({"version":"9.0.0"})),
            "noRuntime",
        );
        assert_rule(
            harness.call("release_notes", json!({"version":"not-a-version"})),
            "notesUnavailable",
        );
        assert_eq!(harness.call("license_texts", json!({})).unwrap(), json!([]));
        let details = harness
            .call(
                "diagnostics_copy",
                json!({"folder":native(&folder),"lastError":null}),
            )
            .unwrap();
        assert!(details["text"].as_str().unwrap().contains(VERSION));
        harness
            .call("disc_icon", json!({"folder":native(&folder)}))
            .unwrap();
        assert_eq!(snapshot(&folder).unwrap(), before);
    }

    #[test]
    fn expansion_plans_and_their_jobs_keep_the_base_installation() {
        let harness = Harness::new(RunMode::Window);
        let folder = harness.installed("game");
        harness.choose(&folder);
        let expansion = folder.join("n64");
        fs::create_dir(&expansion).unwrap();
        let receipt = json!({
            "schema":gdl_install::expansions::EXPANSION_RECEIPT_SCHEMA,
            "minLauncher":MIN_LAUNCHER,
            "platform":"n64", "layout":gdl_install::expansions::EXPANSION_LAYOUT,
            "source":null, "verified":"manifests",
            "manifests":{"manifest.json":"a".repeat(64)},
            "launcher":VERSION, "installed":"2026-12-01T10:03:04Z",
            "checked":"2026-12-01T10:03:04Z", "intact":true
        });
        fs::write(
            expansion.join(gdl_install::expansions::EXPANSION_RECEIPT),
            pretty_json(&receipt),
        )
        .unwrap();
        let before = fs::read(folder.join(STATE_DIR).join("receipt.json")).unwrap();
        let plan = harness
            .call(
                "plan_expansion_change",
                json!({"folder":native(&folder),"platform":"n64","request":{"kind":"forget"}}),
            )
            .unwrap();
        let started = harness
            .call(
                "job_start",
                json!({"planId":plan["planId"],"events":"__CHANNEL__:31"}),
            )
            .unwrap();
        assert!(started["jobId"].as_str().unwrap().starts_with("j-"));
        assert!(harness.messages.wait_for(31, "finished"));
        assert!(harness.session.wait_idle(WAIT));
        let events = harness.messages.channel(31);
        assert_eq!(events[0]["job"], "expansionForget");
        assert_eq!(events.last().unwrap()["outcome"], "succeeded");
        assert_eq!(events.last().unwrap()["changes"], "none");
        assert_eq!(
            fs::read(folder.join(STATE_DIR).join("receipt.json")).unwrap(),
            before
        );
        assert_rule(
            harness.call(
                "job_start",
                json!({"planId":plan["planId"],"events":"__CHANNEL__:32"}),
            ),
            "planUnknown",
        );
    }

    #[test]
    fn job_start_answers_its_job_and_streams_the_recovery_to_completion() {
        let harness = Harness::new(RunMode::Window);
        let (folder, journal) = harness.pending();
        let changed = Arc::new(Mutex::new(Vec::new()));
        let capture = changed.clone();
        harness.app.listen("install-changed", move |event| {
            capture
                .lock()
                .unwrap()
                .push(serde_json::from_str::<Value>(event.payload()).unwrap());
        });
        let plan = harness
            .call("plan_recover", json!({"folder":native(&folder)}))
            .unwrap();
        let answer = harness
            .call(
                "job_start",
                json!({"planId":plan["planId"],"events":"__CHANNEL__:41"}),
            )
            .unwrap();
        assert!(harness.messages.wait_for(41, "finished"));
        assert!(harness.session.wait_idle(WAIT));
        let events = harness.messages.channel(41);
        assert_eq!(events[0]["kind"], "started");
        assert_eq!(events[0]["jobId"], answer["jobId"]);
        assert_eq!(events[0]["job"], "recover");
        assert_eq!(
            events
                .iter()
                .filter(|event| event["kind"] == "finished")
                .count(),
            1
        );
        assert_eq!(events.last().unwrap()["result"]["kind"], "recovered");
        assert!(journal.is_file(), "an unreadable journal is retained");
        assert_eq!(*changed.lock().unwrap(), [json!({"path":native(&folder)})]);
    }

    #[test]
    fn an_automatic_update_starts_as_the_run_s_job_and_a_failed_scroll_stops_it() {
        let harness = Harness::new(RunMode::Window);
        let (folder, _journal) = harness.pending();
        // The job waits for the folder's lock while the test holds it.
        let held_folder = InstallFolder::at(&folder).unwrap();
        let held = held_folder.lock().unwrap();
        let plan = harness.session.plan_recover(&folder).unwrap();
        let effects = Arc::new(crate::automatic::tests::Recorded::default());
        let job = Arc::new(crate::automatic::AutomaticJob::new(
            Version::parse("1.0.1").unwrap(),
            harness.session.clone(),
            effects.clone(),
        ));
        // The worker tells the job's start before its work begins, and is kept there until the
        // scroll has failed: the stop comes before the job has told a phase or a hold.
        let started = harness.messages.pause("started");
        let hint = Mutex::new(None);
        crate::automatic::update_on_the_scroll(
            harness.app.handle(),
            &plan.plan_id,
            &plan.folder,
            job,
            || {
                // The scroll is built for the update, its job already running for the page to
                // find; then building it fails.
                *hint.lock().unwrap() = Some(harness.session.open().unwrap().hint);
                Err("synthetic build refusal".into())
            },
        )
        .unwrap();
        assert_eq!(*hint.lock().unwrap(), Some("automaticUpdate"));
        let view = harness.session.open().unwrap().job.unwrap();
        assert_eq!((view.phase, view.held), (None, None));
        // The job is the window's own, ended as an automatic run's update is.
        let services = harness.app.state::<Services>();
        let automatic = services
            .jobs
            .lock()
            .unwrap()
            .active
            .as_ref()
            .map(|(_, sink)| sink.is_automatic());
        assert_eq!(automatic, Some(true));
        // With no scroll to show it, the job stops at its first chance, the hold for the lock,
        // without waiting for the lock.
        drop(started);
        assert!(harness.session.wait_idle(WAIT));
        drop(held);
        let events = harness.messages.channel(AUTOMATIC_EVENTS);
        let kinds: Vec<_> = events.iter().map(|event| &event["kind"]).collect();
        assert_eq!(kinds, ["started", "hold", "finished"]);
        assert_eq!(events[2]["outcome"], "cancelled");
        let tail = harness.session.log().tail(30);
        assert!(
            tail.iter()
                .any(|line| line.contains(r#""kind":"finished","outcome":"cancelled""#)),
            "{tail:#?}"
        );
        // A recovery stopped before it began keeps its change pending, which never plays.
        assert!(effects.calls().is_empty());
        assert!(harness.hand_over.calls.lock().unwrap().is_empty());
    }

    #[test]
    fn a_close_during_a_job_waits_for_its_end() {
        let harness = Harness::new(RunMode::Window);
        let (folder, journal) = harness.pending();
        let plan = harness
            .call("plan_recover", json!({"folder":native(&folder)}))
            .unwrap();
        let held_folder = InstallFolder::at(&folder).unwrap();
        let held = held_folder.lock().unwrap();
        let answer = harness
            .call(
                "job_start",
                json!({"planId":plan["planId"],"events":"__CHANNEL__:71"}),
            )
            .unwrap();
        assert!(harness.messages.wait_for(71, "hold"));
        assert_rule(
            harness.call("game_launch", json!({"folder":native(&folder)})),
            "jobRunning",
        );
        let (sent, received) = std::sync::mpsc::sync_channel(1);
        harness.app.listen("closing", move |event| {
            let _ = sent.send(serde_json::from_str::<Value>(event.payload()).unwrap());
        });
        assert_eq!(harness.close_request("other"), 0);
        assert_eq!(harness.close_request(crate::window::WINDOW_LABEL), 1);
        let closing = received.recv_timeout(WAIT).unwrap();
        assert_eq!(closing, json!({"jobId":answer["jobId"],"cancelled":true}));
        drop(held);
        assert!(harness.messages.wait_for(71, "finished"));
        assert!(harness.session.wait_idle(WAIT));
        assert_eq!(
            harness.messages.channel(71).last().unwrap()["outcome"],
            "cancelled"
        );
        assert_eq!(
            harness
                .game_window
                .calls()
                .iter()
                .filter(|call| **call == "destroy")
                .count(),
            1
        );
        assert!(journal.is_file());
        assert_eq!(harness.close_request(crate::window::WINDOW_LABEL), 1);
        assert!(received.try_recv().is_err());
    }

    #[test]
    fn an_installed_launcher_waits_for_a_held_job_and_its_terminal_delivery() {
        let harness = Harness::new(RunMode::Window);
        let (folder, _) = harness.pending();
        let plan = harness
            .call("plan_recover", json!({"folder":native(&folder)}))
            .unwrap();
        let installed = InstallFolder::at(&folder).unwrap();
        let held = installed.lock().unwrap();
        let terminal = harness.messages.pause("finished");
        harness
            .call(
                "job_start",
                json!({"planId":plan["planId"],"events":"__CHANNEL__:81"}),
            )
            .unwrap();
        assert!(harness.messages.wait_for(81, "hold"));
        assert_eq!(harness.exit_request(None), 1);
        assert_eq!(harness.exit_request(Some(0)), 1);
        let later = harness.folder("later-launcher");
        let platform = Platform::of_this_build().unwrap();
        InstallFixture::write(&later, RuntimeFiles::standard(platform.as_str(), "2.0.0")).unwrap();
        fs::write(
            later.join(gdl_install::installed_launcher_name(platform)),
            b"synthetic launcher, never executed",
        )
        .unwrap();
        harness.choose(&later);
        let open = || harness.call("open_installed_launcher", json!({"folder":native(&later)}));
        assert_rule(open(), "jobRunning");
        assert!(harness.hand_over.calls.lock().unwrap().is_empty());
        drop(held);
        assert!(harness.messages.wait_for(81, "finished"));
        assert_eq!(harness.exit_request(None), 1);
        assert_eq!(harness.exit_request(Some(0)), 1);
        assert_rule(open(), "jobRunning");
        assert!(harness.hand_over.calls.lock().unwrap().is_empty());
        drop(terminal);
        assert!(harness.session.wait_idle(WAIT));
        fs::remove_file(later.join(gdl_install::installed_launcher_name(platform))).unwrap();
        assert_rule(open(), "notOffered");
        assert!(harness.hand_over.second_start());
    }

    #[test]
    fn a_queued_hand_over_reserves_admission_and_refusal_keeps_the_plan() {
        for refuse_queue in [false, true] {
            let harness = Harness::new(RunMode::Window);
            let (folder, _) = harness.pending();
            let plan = harness
                .call("plan_recover", json!({"folder":native(&folder)}))
                .unwrap();
            *harness.hand_over.defer.lock().unwrap() = !refuse_queue;
            *harness.hand_over.refuse_dispatch.lock().unwrap() = refuse_queue;
            let target = native(&harness.folder("not-authorized"));
            let opening = DeferredCall::open(&harness, target);
            if !refuse_queue {
                harness.hand_over.wait_pending();
                assert_rule(
                    harness.call(
                        "job_start",
                        json!({"planId":plan["planId"],"events":"__CHANNEL__:82"}),
                    ),
                    "jobRunning",
                );
                harness.hand_over.run_pending();
            }
            let answer = opening.answer();
            assert_rule(answer, if refuse_queue { "io" } else { "pathNotGiven" });
            harness
                .call(
                    "job_start",
                    json!({"planId":plan["planId"],"events":"__CHANNEL__:83"}),
                )
                .unwrap();
            assert!(harness.messages.wait_for(83, "finished"));
            assert!(harness.session.wait_idle(WAIT));
        }
    }

    #[test]
    fn terminal_delivery_transfers_its_reservation_to_the_deferred_hand_over() {
        use gdl_session::job::{JobEvent, JobSink};

        let harness = Harness::new(RunMode::Window);
        let (folder, _) = harness.pending();
        let plan = harness
            .call("plan_recover", json!({"folder":native(&folder)}))
            .unwrap();
        let slot = harness
            .app
            .state::<Arc<crate::window::WindowSlot>>()
            .inner()
            .clone();
        let work = slot
            .reserve(
                crate::window::WorkKind::Job,
                harness.game_window.clone(),
                harness.session.log().clone(),
            )
            .unwrap();
        let kept_slot = slot.clone();
        let window = Arc::new(crate::events::WindowJob::new(
            harness.app.handle().clone(),
            harness.session.log().clone(),
            work,
            || panic!("hand-over must not close as an ordinary job"),
            move || kept_slot.cancel_close(),
        ));
        let sink = crate::events::ChannelSink::new(
            |_| true,
            window,
            harness.hand_over.clone(),
            harness.session.log().clone(),
            native(&harness.folder("not-authorized")),
        );
        let event = gdl_session::check_states::page_states()
            .into_iter()
            .find(|state| state.id == "w13-hand-over")
            .unwrap()
            .events
            .unwrap()
            .into_iter()
            .find(|event| matches!(event, JobEvent::Finished { .. }))
            .unwrap();
        *harness.hand_over.defer.lock().unwrap() = true;
        sink.send(&event);
        let attached = sink.reattach(|_| panic!("terminal side effects must not replay"));
        attached.send(&event);
        assert!(sink.completed());
        assert!(attached.completed());
        harness.hand_over.wait_pending();
        assert_eq!(*harness.hand_over.calls.lock().unwrap(), ["dispatch"]);
        assert_rule(
            harness.call(
                "job_start",
                json!({"planId":plan["planId"],"events":"__CHANNEL__:86"}),
            ),
            "jobRunning",
        );
        harness.hand_over.run_pending();
        harness
            .call(
                "job_start",
                json!({"planId":plan["planId"],"events":"__CHANNEL__:87"}),
            )
            .unwrap();
        assert!(harness.messages.wait_for(87, "finished"));
        assert!(harness.session.wait_idle(WAIT));
    }

    #[test]
    fn a_job_started_after_play_keeps_its_page_until_delivery_finishes() {
        let mut harness = Harness::with_game(true);
        let game = harness.installed("playing");
        place_stand_in(&game.join(Platform::of_this_build().unwrap().executable())).unwrap();
        harness.choose(&game);
        let (folder, _) = harness.pending();
        let plan = harness
            .call("plan_recover", json!({"folder":native(&folder)}))
            .unwrap();
        let installed = InstallFolder::at(&folder).unwrap();
        let held = installed.lock().unwrap();
        harness
            .call("game_launch", json!({"folder":native(&game)}))
            .unwrap();
        harness
            .call(
                "job_start",
                json!({"planId":plan["planId"],"events":"__CHANNEL__:84"}),
            )
            .unwrap();
        assert!(harness.messages.wait_for(84, "hold"));
        harness.game_window.run_linger();
        assert!(harness.game_window.calls().is_empty());
        harness.game_hold.as_mut().unwrap().release().unwrap();
        harness.game_window.wait_for_exit(1);
        assert!(harness.game_window.calls().is_empty());
        drop(held);
        assert!(harness.messages.wait_for(84, "finished"));
        assert!(harness.session.wait_idle(WAIT));
        assert!(harness.game_window.calls().is_empty());
        assert_eq!(
            harness.messages.channel(84).last().unwrap()["outcome"],
            "succeeded"
        );
    }

    #[test]
    fn a_close_in_a_noncancellable_phase_waits_for_terminal_delivery() {
        let harness = Harness::new(RunMode::Window);
        let (folder, _) = harness.pending();
        let plan = harness
            .call("plan_recover", json!({"folder":native(&folder)}))
            .unwrap();
        let phase = harness.messages.pause("phase");
        let started = harness
            .call(
                "job_start",
                json!({"planId":plan["planId"],"events":"__CHANNEL__:85"}),
            )
            .unwrap();
        assert!(harness.messages.wait_for(85, "phase"));
        assert!(
            harness
                .messages
                .channel(85)
                .iter()
                .any(|event| event["kind"] == "phase" && event["cancellable"] == false)
        );
        let (sent, received) = std::sync::mpsc::sync_channel(1);
        harness.app.listen("closing", move |event| {
            let _ = sent.send(serde_json::from_str::<Value>(event.payload()).unwrap());
        });
        assert_eq!(harness.close_request(crate::window::WINDOW_LABEL), 1);
        assert_eq!(
            received.recv_timeout(WAIT).unwrap(),
            json!({"jobId":started["jobId"],"cancelled":false})
        );
        assert!(harness.game_window.calls().is_empty());
        drop(phase);
        assert!(harness.messages.wait_for(85, "finished"));
        assert!(harness.session.wait_idle(WAIT));
        assert_eq!(harness.game_window.calls(), ["destroy"]);
        assert_eq!(
            harness.messages.channel(85).last().unwrap()["outcome"],
            "succeeded"
        );
    }

    #[test]
    fn native_routing_isolates_check_modes_and_closes_admission_after_exit() {
        for mode in [RunMode::Check, RunMode::Preview] {
            let harness = Harness::new(mode);
            assert_eq!(harness.close_request(crate::window::WINDOW_LABEL), 0);
            assert_eq!(harness.exit_request(None), 0);
            assert_eq!(harness.exit_request(Some(0)), 0);
            assert!(
                !harness
                    .app
                    .state::<Arc<crate::window::WindowSlot>>()
                    .is_closing()
            );
            assert!(harness.game_window.calls().is_empty());
        }
        let harness = Harness::new(RunMode::Window);
        let (folder, _) = harness.pending();
        let plan = harness
            .call("plan_recover", json!({"folder":native(&folder)}))
            .unwrap();
        assert_eq!(harness.exit_request(None), 1);
        assert_eq!(harness.exit_request(Some(0)), 0);
        assert_rule(
            harness.call(
                "job_start",
                json!({"planId":plan["planId"],"events":"__CHANNEL__:88"}),
            ),
            "io",
        );
        assert!(harness.game_window.calls().is_empty());
    }

    #[test]
    fn job_attach_replays_a_hold_and_cancel_finishes_it_without_an_error() {
        let harness = Harness::new(RunMode::Window);
        let (folder, journal) = harness.pending();
        let plan = harness
            .call("plan_recover", json!({"folder":native(&folder)}))
            .unwrap();
        let held_folder = InstallFolder::at(&folder).unwrap();
        let held = held_folder.lock().unwrap();
        let started = harness
            .call(
                "job_start",
                json!({"planId":plan["planId"],"events":"__CHANNEL__:51"}),
            )
            .unwrap();
        assert!(harness.messages.wait_for(51, "hold"));
        let job = started["jobId"].as_str().unwrap();
        assert_eq!(
            harness
                .call("job_attach", json!({"jobId":job,"events":"__CHANNEL__:52"}))
                .unwrap(),
            json!({"attached":true})
        );
        assert!(harness.messages.wait_for(52, "hold"));
        let replay = harness.messages.channel(52);
        assert_eq!(replay[0]["kind"], "started");
        assert_eq!(replay[0]["jobId"], job);
        assert_eq!(replay.last().unwrap()["kind"], "hold");
        assert_eq!(
            harness.call("job_cancel", json!({"jobId":job})).unwrap(),
            json!({"accepted":true})
        );
        drop(held);
        assert!(harness.messages.wait_for(52, "finished"));
        assert!(harness.session.wait_idle(WAIT));
        let events = harness.messages.channel(52);
        let finished = events.last().unwrap();
        assert_eq!(finished["outcome"], "cancelled");
        assert!(finished.get("error").is_none());
        assert!(journal.is_file());
    }

    #[test]
    fn the_permissions_file_names_every_command_and_only_those() {
        let permissions: Value =
            serde_json::from_str(include_str!("../permissions/launcher.json")).unwrap();
        let entries = permissions["permission"].as_array().unwrap();
        let mut commands = BTreeSet::new();
        let mut identifiers = BTreeSet::new();
        for entry in entries {
            assert!(identifiers.insert(entry["identifier"].as_str().unwrap()));
            let allowed = entry["commands"]["allow"].as_array().unwrap();
            assert_eq!(allowed.len(), 1);
            assert!(commands.insert(allowed[0].as_str().unwrap()));
            assert!(
                entry["commands"]
                    .get("deny")
                    .is_none_or(|deny| deny.as_array().unwrap().is_empty())
            );
            assert!(entry.get("scope").is_none());
        }
        assert_eq!(commands, COMMANDS.iter().copied().collect());
        // The window acts through the page's own commands, never through Tauri's window permissions.
        for command in FRAME_COMMANDS {
            let identifier = format!("allow-{}", command.replace('_', "-"));
            assert!(identifiers.contains(identifier.as_str()), "{identifier}");
        }
        let sets = permissions["set"].as_array().unwrap();
        assert_eq!(sets.len(), 1);
        assert_eq!(sets[0]["identifier"], "launcher");
        assert_eq!(
            sets[0]["permissions"]
                .as_array()
                .unwrap()
                .iter()
                .map(|id| id.as_str().unwrap())
                .collect::<BTreeSet<_>>(),
            identifiers
        );
        let capability: Value =
            serde_json::from_str(include_str!("../capabilities/main.json")).unwrap();
        assert_eq!(capability["windows"], json!(["main"]));
        assert_eq!(
            capability["permissions"],
            json!([
                "launcher",
                "core:event:allow-listen",
                "core:event:allow-unlisten"
            ])
        );
        assert!(capability.get("remote").is_none());
    }

    #[test]
    fn a_plugin_command_is_refused() {
        let harness = Harness::new(RunMode::Window);
        let before = snapshot(harness.root.path()).unwrap();
        for (command, args) in [
            ("plugin:dialog|open", json!({"options":{}})),
            (
                "plugin:opener|open_url",
                json!({"url":"https://example.invalid/"}),
            ),
            (
                "plugin:fs|read_file",
                json!({"path":native(&harness.folder("absent.txt"))}),
            ),
        ] {
            let error = harness.call(command, args).unwrap_err();
            assert!(
                error
                    .as_str()
                    .is_some_and(|text| text.contains("not allowed")),
                "{command} must be refused by the capability before dispatch: {error}"
            );
        }
        assert!(harness.dialogs.calls.lock().unwrap().is_empty());
        assert!(harness.opening.0.lock().unwrap().is_empty());
        assert_eq!(snapshot(harness.root.path()).unwrap(), before);
    }

    #[test]
    fn a_command_from_another_window_is_refused() {
        let harness = Harness::new(RunMode::Window);
        let other = tauri::WebviewWindowBuilder::new(&harness.app, "other", Default::default())
            .build()
            .unwrap();
        let allowed = harness.call("session_open", json!({})).unwrap();
        assert_eq!(allowed["start"]["path"], native(&harness.folder("initial")));
        let before = snapshot(harness.root.path()).unwrap();
        let error = Harness::call_from(&other, "session_open", json!({})).unwrap_err();
        assert!(
            error
                .as_str()
                .is_some_and(|text| text.contains("not allowed")),
            "the other window must be refused by the capability: {error}"
        );
        assert_eq!(snapshot(harness.root.path()).unwrap(), before);
    }

    #[test]
    fn the_served_csp_is_the_configured_one() {
        let config: Value = serde_json::from_str(include_str!("../tauri.conf.json")).unwrap();
        let configured = csp_directives(config["app"]["security"]["csp"].as_str().unwrap());
        assert_eq!(
            configured,
            csp_directives(concat!(
                "default-src 'self'; script-src 'self'; style-src 'self'; ",
                "img-src 'self' data: blob:; font-src 'self'; ",
                "connect-src 'self' ipc: http://ipc.localhost; ",
                "object-src 'none'; base-uri 'none'; form-action 'none'"
            ))
        );
        let harness = Harness::new(RunMode::Window);
        let page = harness
            .app
            .asset_resolver()
            .get("index.html".into())
            .unwrap();
        assert_eq!(page.mime_type(), "text/html");
        let served = csp_directives(page.csp_header().expect("the page must carry its CSP"));
        assert_eq!(
            served.keys().collect::<Vec<_>>(),
            configured.keys().collect::<Vec<_>>()
        );
        for (directive, sources) in &configured {
            let actual = &served[directive];
            assert!(
                sources.is_subset(actual),
                "{directive} lost a configured source"
            );
            for added in actual.difference(sources) {
                // Only Tauri's per-asset hashes and nonces may extend the local script/style rules.
                assert!(
                    matches!(*directive, "script-src" | "style-src")
                        && ["'nonce-", "'sha256-", "'sha384-", "'sha512-"]
                            .iter()
                            .any(|prefix| added
                                .strip_prefix(prefix)
                                .and_then(|value| value.strip_suffix('\''))
                                .is_some_and(|value| !value.is_empty())),
                    "unexpected CSP source in {directive}: {added}"
                );
            }
        }
    }

    #[test]
    fn a_missing_file_is_answered_with_the_page() {
        let harness = Harness::new(RunMode::Window);
        let resolver = harness.app.asset_resolver();
        let missing = resolver.get("absent.json".into()).unwrap();
        assert_eq!(missing.mime_type(), "text/html");
        let html = std::str::from_utf8(missing.bytes()).unwrap();
        assert!(html.contains("id=\"gdl-root\""));
        assert!(serde_json::from_slice::<Value>(missing.bytes()).is_err());
        assert!(missing.csp_header().is_some());

        let strings = resolver.get("strings/en.json".into()).unwrap();
        assert_eq!(strings.mime_type(), "application/json");
        assert!(serde_json::from_slice::<Value>(strings.bytes()).unwrap()["strings"].is_object());
    }

    #[test]
    fn a_panicking_command_answers_internal_and_logs() {
        const PANIC_DETAIL: &str = "synthetic command panic";
        let harness = Harness::new(RunMode::Window);
        let error =
            tauri::async_runtime::block_on(super::off_thread::<()>(&harness.session, |_| {
                panic!("{PANIC_DETAIL}");
            }))
            .unwrap_err();
        assert_eq!(error.code, "internal");
        assert_eq!(error.rule, "panicked");
        assert!(error.detail.contains(PANIC_DETAIL));
        let lines = harness
            .session
            .log()
            .tail(gdl_session::log::DIAGNOSTIC_TAIL_LINES);
        let logged: Vec<_> = lines
            .iter()
            .filter(|line| line.contains(PANIC_DETAIL))
            .collect();
        assert_eq!(logged.len(), 1, "{lines:?}");
        assert!(logged[0].contains(" error "));
        assert!(logged[0].ends_with(&error.detail));
        assert!(harness.call("session_open", json!({})).is_ok());
    }

    #[test]
    fn desktop_plan_metadata_keeps_the_same_bounded_set_as_the_session() {
        let harness = Harness::new(RunMode::Window);
        let (folder, _) = harness.pending();
        let mut plans = Vec::new();
        for _ in 0..=gdl_session::plans::MAX_PLANS {
            plans.push(
                harness
                    .call("plan_recover", json!({"folder":native(&folder)}))
                    .unwrap(),
            );
        }
        {
            let services = harness.app.state::<Services>();
            let jobs = services.jobs.lock().unwrap();
            assert_eq!(jobs.plans.len(), gdl_session::plans::MAX_PLANS);
            assert_eq!(
                jobs.plans.front().unwrap().0,
                plans[1]["planId"].as_str().unwrap()
            );
            assert_eq!(
                jobs.plans.back().unwrap().0,
                plans.last().unwrap()["planId"].as_str().unwrap()
            );
        }
        assert_rule(
            harness.call(
                "job_start",
                json!({"planId":plans[0]["planId"],"events":"__CHANNEL__:61"}),
            ),
            "planUnknown",
        );
        harness
            .call(
                "job_start",
                json!({"planId":plans.last().unwrap()["planId"],"events":"__CHANNEL__:62"}),
            )
            .unwrap();
        assert!(harness.messages.wait_for(62, "finished"));
        assert!(harness.session.wait_idle(WAIT));
        assert_eq!(
            harness
                .app
                .state::<Services>()
                .jobs
                .lock()
                .unwrap()
                .plans
                .len(),
            gdl_session::plans::MAX_PLANS - 1
        );
    }
}
