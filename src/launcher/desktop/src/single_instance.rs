//! Queues second starts off the native callback and returns them to the running window.

use std::io;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex, mpsc};
use std::thread::{self, JoinHandle};

use gdl_install::Previous;
use gdl_session::entry_route::{LAUNCHER_FD_OPTION, LAUNCHER_FILE_OPTION};
use gdl_session::log::Level;
use gdl_session::path_arg::PathArg;
use gdl_session::session::{Session, StartHint};
use gdl_session::view::message::OpenPaths;
use gdl_session::window_args::WindowArgs;
use serde_json::{Value, json};
use tauri::{AppHandle, Emitter, Manager, Runtime};

/// A lingering predecessor still owns the native instance, so this run must bypass it. An automatic
/// start bypasses it too: a launcher window already running would take the forwarded start, and
/// this process would leave without starting the game it was handed.
pub(crate) fn enabled(args: &WindowArgs, hint: &StartHint) -> bool {
    !args.check_window
        && args.preview.is_none()
        && !matches!(
            hint,
            StartHint::AfterUpdate(after) if matches!(after.previous, Previous::Lingering(_))
        )
        && !matches!(
            hint,
            StartHint::AutomaticRun | StartHint::AutomaticUpdate | StartHint::PlayAfterUpdate(_)
        )
}

enum Forwarded {
    Start { argv: Vec<String>, cwd: String },
    Stop,
}

/// Requests can arrive before setup. The callback only queues; one worker keeps their order.
pub(crate) struct Forwarding {
    sender: mpsc::Sender<Forwarded>,
    receiver: Mutex<Option<mpsc::Receiver<Forwarded>>>,
    worker: Mutex<Option<JoinHandle<()>>>,
}

impl Forwarding {
    pub(crate) fn new() -> Self {
        let (sender, receiver) = mpsc::channel();
        Self {
            sender,
            receiver: Mutex::new(Some(receiver)),
            worker: Mutex::new(None),
        }
    }

    /// This callback runs inside the platform's native message handler on Windows.
    pub(crate) fn plugin<R: Runtime>(&self) -> tauri::plugin::TauriPlugin<R> {
        let forward = self.callback();
        tauri_plugin_single_instance::init(move |_, argv, cwd| forward(argv, cwd))
    }

    fn callback(&self) -> impl Fn(Vec<String>, String) + Send + Sync + 'static {
        let sender = self.sender.clone();
        move |argv, cwd| {
            let _ = sender.send(Forwarded::Start { argv, cwd });
        }
    }

    /// Starts only after the session and its first window have been prepared.
    pub(crate) fn start<R: Runtime>(&self, app: AppHandle<R>, args: WindowArgs) -> io::Result<()> {
        self.start_worker(move |argv, cwd| {
            let session = app.state::<Arc<Session>>();
            let mut events = Vec::new();
            receive(&session, &argv, Path::new(&cwd), |event, payload| {
                events.push((event.to_owned(), payload));
            });
            let front_app = app.clone();
            let front_args = args.clone();
            if let Err(error) = app.run_on_main_thread(move || {
                let front = NativeFront {
                    app: &front_app,
                    args: &front_args,
                };
                let slot = front_app.state::<std::sync::Arc<crate::window::WindowSlot>>();
                if !front.exists() {
                    slot.hold_events();
                }
                for (event, payload) in slot.forwarded(events) {
                    if let Err(error) = front_app.emit(&event, payload) {
                        front_app
                            .state::<Arc<Session>>()
                            .log()
                            .line(Level::Warn, &format!("Sending {event} failed: {error}"));
                    }
                }
                if let Err(error) = bring_forward(&front) {
                    front_app.state::<Arc<Session>>().log().line(
                        Level::Error,
                        &format!("Bringing the window forward failed: {error}"),
                    );
                }
            }) {
                session.log().line(
                    Level::Error,
                    &format!("Queueing the second start's window failed: {error}"),
                );
            }
        })
    }

    fn start_worker(
        &self,
        mut receive: impl FnMut(Vec<String>, String) + Send + 'static,
    ) -> io::Result<()> {
        let receiver = self
            .receiver
            .lock()
            .unwrap_or_else(|error| error.into_inner())
            .take()
            .ok_or_else(|| io::Error::other("second-start worker already started"))?;
        let worker = thread::Builder::new()
            .name("second-start".into())
            .spawn(move || {
                while let Ok(Forwarded::Start { argv, cwd }) = receiver.recv() {
                    receive(argv, cwd);
                }
            })?;
        *self
            .worker
            .lock()
            .unwrap_or_else(|error| error.into_inner()) = Some(worker);
        Ok(())
    }

    /// Stops and joins our worker before releasing the window's profile.
    pub(crate) fn finish(&self) {
        let _ = self.sender.send(Forwarded::Stop);
        let worker = self
            .worker
            .lock()
            .unwrap_or_else(|error| error.into_inner())
            .take();
        if let Some(worker) = worker {
            let _ = worker.join();
        }
    }
}

impl Drop for Forwarding {
    fn drop(&mut self) {
        self.finish();
    }
}

/// Joins only against the forwarded working folder; device and incomplete paths stay refused.
fn resolved(path: &str, cwd: &Path) -> Option<PathBuf> {
    let prefix = path.replace('/', "\\");
    if path.is_empty()
        || [r"\\?\", r"\\.\", r"\??\"]
            .iter()
            .any(|device| prefix.starts_with(device))
    {
        return None;
    }
    #[cfg(windows)]
    if !Path::new(path).is_absolute()
        && matches!(
            Path::new(path).components().next(),
            Some(std::path::Component::Prefix(_))
        )
    {
        return None;
    }
    let path = cwd.join(path);
    PathArg::parse(path.to_str()?)
        .ok()
        .map(|path| path.as_path().into())
}

fn forwarded_paths(args: &[String], cwd: &Path) -> Vec<PathBuf> {
    let mut paths = Vec::new();
    let mut args = args.iter();
    while let Some(arg) = args.next() {
        if arg == LAUNCHER_FILE_OPTION || arg == LAUNCHER_FD_OPTION {
            args.next();
        } else if !arg.starts_with("--")
            && let Some(path) = resolved(arg, cwd)
        {
            paths.push(path);
        }
    }
    paths
}

fn offered_path(argv: &[String], cwd: &Path) -> Option<PathBuf> {
    #[cfg(windows)]
    {
        let first = argv.first()?;
        // A bare name was resolved through PATH, not necessarily from the supplied cwd.
        first
            .contains(['/', '\\'])
            .then(|| resolved(first, cwd))
            .flatten()
    }
    #[cfg(not(windows))]
    {
        let _ = (argv, cwd);
        None
    }
}

fn receive(session: &Session, argv: &[String], cwd: &Path, mut emit: impl FnMut(&str, Value)) {
    let paths = forwarded_paths(argv.get(1..).unwrap_or_default(), cwd);
    for path in &paths {
        session.given(path);
    }
    if !paths.is_empty() {
        emit("open-paths", json!(OpenPaths::second_start(&paths)));
    }
    if let Some(path) = offered_path(argv, cwd)
        && let Some(offered) = session.offer_launcher(&path)
    {
        emit("newer-launcher", json!(offered));
    }
}

/// Native window calls stay on the main thread; tests record the same sequence without one.
trait Front {
    fn exists(&self) -> bool;
    fn rebuild(&self) -> Result<(), String>;
    fn show(&self) -> Result<(), String>;
    fn unminimize(&self) -> Result<(), String>;
    fn focus(&self) -> Result<(), String>;
}

fn bring_forward(front: &impl Front) -> Result<(), String> {
    if !front.exists() {
        return front.rebuild();
    }
    front.show()?;
    front.unminimize()?;
    front.focus()
}

struct NativeFront<'a, R: Runtime> {
    app: &'a AppHandle<R>,
    args: &'a WindowArgs,
}

impl<R: Runtime> NativeFront<'_, R> {
    fn window(&self) -> Result<tauri::WebviewWindow<R>, String> {
        self.app
            .get_webview_window(crate::window::WINDOW_LABEL)
            .ok_or_else(|| "the main window is absent".into())
    }
}

impl<R: Runtime> Front for NativeFront<'_, R> {
    fn exists(&self) -> bool {
        self.app
            .get_webview_window(crate::window::WINDOW_LABEL)
            .is_some()
    }

    fn rebuild(&self) -> Result<(), String> {
        crate::window::build_window(
            self.app,
            self.args,
            &self.app.state::<Arc<Session>>(),
            false,
        )
        .map(|_| ())
        .map_err(|error| error.to_string())
    }

    fn show(&self) -> Result<(), String> {
        self.window()?.show().map_err(|error| error.to_string())
    }

    fn unminimize(&self) -> Result<(), String> {
        self.window()?
            .unminimize()
            .map_err(|error| error.to_string())
    }

    fn focus(&self) -> Result<(), String> {
        self.window()?
            .set_focus()
            .map_err(|error| error.to_string())
    }
}

#[cfg(test)]
mod tests {
    use std::cell::RefCell;
    use std::fs;
    use std::time::{Duration, Instant, SystemTime};

    use gdl_fixtures::{RuntimeFiles, append_sections, link_folder, tiny_elf, tiny_pe};
    use gdl_install::{DiscTrust, Linger, RUNTIME_SECTION};
    use gdl_release::{FeedConfig, Platform, ProxySettings, Version};
    use gdl_session::handing_over::AfterUpdate;
    use gdl_session::session::SessionEnv;

    use super::*;

    const RUNNING: &str = "1.0.0-beta";
    const NEWER: &str = "1.0.1";
    const WORKER_WAIT: Duration = Duration::from_secs(5);

    fn strings(args: &[&str]) -> Vec<String> {
        args.iter().map(|arg| (*arg).to_owned()).collect()
    }

    fn session(root: &Path) -> Session {
        Session::new(
            SessionEnv {
                running: Version::parse(RUNNING).unwrap(),
                commit: None,
                features: &[],
                platform: Platform::of_this_build(),
                web_engine: None,
                web_engine_defaults: Vec::new(),
                own: Ok(None),
                own_path: None,
                home: root.join("home"),
                config_dir: root.join("config"),
                local_data_dir: root.join("local"),
                environment: Vec::new(),
                // Constructing the feed does not read it; forwarding never checks online.
                feed: FeedConfig::github(RUNNING, ProxySettings::none()),
                now: SystemTime::now,
                disc_trust: DiscTrust::shipped(),
            },
            &WindowArgs {
                directory: Some(root.join("install")),
                ..Default::default()
            },
            StartHint::None,
        )
    }

    fn launcher(path: &Path, version: &str) {
        let platform = Platform::of_this_build().unwrap();
        let runtime = RuntimeFiles::standard(platform.as_str(), version).zip();
        let mut bytes = if cfg!(windows) { tiny_pe() } else { tiny_elf() };
        append_sections(&mut bytes, &[(RUNTIME_SECTION, &runtime)], 0);
        fs::write(path, bytes).unwrap();
    }

    fn events(session: &Session, argv: &[String], cwd: &Path) -> Vec<(String, Value)> {
        let mut events = Vec::new();
        receive(session, argv, cwd, |name, value| {
            events.push((name.into(), value))
        });
        events
    }

    #[test]
    fn forwarded_paths_takes_paths_only() {
        let root = tempfile::tempdir().unwrap();
        let cwd = root.path().join("forwarded ä");
        let absolute = root.path().join("absolute.iso");
        let args = strings(&[
            "--show-expansions",
            "first.iso",
            "--launcher-fd",
            "7",
            "--unknown",
            "../second.iso",
            absolute.to_str().unwrap(),
            "--launcher-fd=9",
            "",
            "--launcher-fd",
        ]);
        assert_eq!(
            forwarded_paths(&args, &cwd),
            [cwd.join("first.iso"), cwd.join("../second.iso"), absolute,]
        );
        assert_eq!(
            forwarded_paths(
                &strings(&["--launcher-file", "/x", "--launcher-fd", "4", "game.iso"]),
                &cwd
            ),
            [cwd.join("game.iso")]
        );
        assert!(forwarded_paths(&strings(&["bad\0path", ""]), &cwd).is_empty());
        assert!(forwarded_paths(&strings(&["relative.iso"]), Path::new("relative-cwd")).is_empty());
    }

    #[cfg(windows)]
    #[test]
    fn forwarded_device_and_drive_relative_paths_are_refused() {
        let cwd = Path::new(r"C:\forwarded");
        for path in [
            r"\\?\C:\file",
            r"\\.\pipe\file",
            r"\??\C:\file",
            "/??/C:/file",
            "D:file",
            "C:file",
        ] {
            assert!(forwarded_paths(&strings(&[path]), cwd).is_empty(), "{path}");
        }
    }

    #[test]
    fn forwarded_paths_are_given_before_their_event() {
        let root = tempfile::tempdir().unwrap();
        let session = session(root.path());
        let folder = root.path().join("game ä");
        assert_eq!(
            session.plan_recover(&folder).unwrap_err().rule,
            "pathNotGiven"
        );
        receive(
            &session,
            &strings(&["launcher", "game ä"]),
            root.path(),
            |name, value| {
                assert_eq!(name, "open-paths");
                assert_eq!(
                    value,
                    json!({"paths": [folder.to_string_lossy()], "from": "secondStart"})
                );
                assert_ne!(
                    session.plan_recover(&folder).unwrap_err().rule,
                    "pathNotGiven"
                );
            },
        );
        assert_eq!(
            session
                .plan_recover(&root.path().join("other"))
                .unwrap_err()
                .rule,
            "pathNotGiven"
        );
        assert!(events(&session, &[], root.path()).is_empty());
    }

    #[test]
    fn an_older_or_equal_file_is_not_offered() {
        let root = tempfile::tempdir().unwrap();
        let session = session(root.path());
        for version in ["1.0.0-alpha", RUNNING] {
            launcher(&root.path().join("launcher.exe"), version);
            assert!(events(&session, &strings(&["./launcher.exe"]), root.path()).is_empty());
            assert!(session.open().unwrap().offered.is_none());
        }
    }

    #[cfg(windows)]
    #[test]
    fn a_newer_file_is_offered_once() {
        let root = tempfile::tempdir().unwrap();
        let session = session(root.path());
        let path = root.path().join("newer.exe");
        launcher(&path, NEWER);
        let before = fs::read(&path).unwrap();
        let argv = strings(&["./newer.exe", "disc.iso"]);
        let first = events(&session, &argv, root.path());
        assert_eq!(
            first,
            [
                (
                    "open-paths".into(),
                    json!({"paths": [root.path().join("disc.iso").to_string_lossy()], "from": "secondStart"})
                ),
                (
                    "newer-launcher".into(),
                    json!({"path": root.path().join("./newer.exe").to_string_lossy(), "version": NEWER})
                ),
            ]
        );
        assert_eq!(events(&session, &argv, root.path()), first[..1]);
        let offered = session.open().unwrap().offered.unwrap();
        assert_eq!(offered.version, NEWER);
        assert_eq!(offered.path, first[1].1["path"]);
        assert_eq!(fs::read(&path).unwrap(), before);
    }

    #[test]
    fn a_bare_argv0_is_never_offered() {
        let root = tempfile::tempdir().unwrap();
        let session = session(root.path());
        launcher(&root.path().join("launcher.exe"), NEWER);
        assert!(events(&session, &strings(&["launcher.exe"]), root.path()).is_empty());
        assert!(session.open().unwrap().offered.is_none());
    }

    #[cfg(not(windows))]
    #[test]
    fn linux_never_offers_argv0() {
        let root = tempfile::tempdir().unwrap();
        let session = session(root.path());
        let path = root.path().join("launcher");
        launcher(&path, NEWER);
        for name in ["./launcher", path.to_str().unwrap()] {
            assert!(events(&session, &strings(&[name]), root.path()).is_empty());
        }
        assert!(session.open().unwrap().offered.is_none());
    }

    #[test]
    fn linked_non_regular_and_damaged_launchers_are_not_offered() {
        let root = tempfile::tempdir().unwrap();
        let session = session(root.path());
        let real = root.path().join("real");
        fs::create_dir(&real).unwrap();
        launcher(&real.join("launcher.exe"), NEWER);
        let link = root.path().join("linked");
        link_folder(&link, &real).unwrap();
        fs::write(root.path().join("damaged.exe"), b"not a launcher").unwrap();
        let before = fs::read(real.join("launcher.exe")).unwrap();
        for name in [
            "./linked/launcher.exe",
            "./real",
            "./missing.exe",
            "./damaged.exe",
        ] {
            assert!(events(&session, &strings(&[name]), root.path()).is_empty());
        }
        assert!(session.open().unwrap().offered.is_none());
        assert_eq!(fs::read(real.join("launcher.exe")).unwrap(), before);
    }

    #[test]
    fn registration_is_only_for_an_ordinary_window_without_a_lingering_predecessor() {
        let plain = WindowArgs::default();
        assert!(enabled(&plain, &StartHint::None));
        assert!(enabled(&plain, &StartHint::GameStopped));
        assert!(!enabled(&plain, &StartHint::AutomaticRun));
        assert!(!enabled(&plain, &StartHint::AutomaticUpdate));
        for previous in [
            Previous::Gone,
            Previous::Newer,
            Previous::Exited {
                waited: Duration::ZERO,
            },
            Previous::Ended,
            Previous::Unknown,
            Previous::Lingering(Linger::NotALauncher),
            Previous::Lingering(Linger::NoRight),
        ] {
            let hint = StartHint::AfterUpdate(AfterUpdate {
                previous,
                swept: None,
                waited_from: Instant::now(),
            });
            assert_eq!(
                enabled(&plain, &hint),
                !matches!(previous, Previous::Lingering(_))
            );
            // The copy an automatic update started never registers, whatever became of the old.
            assert!(!enabled(
                &plain,
                &StartHint::PlayAfterUpdate(AfterUpdate {
                    previous,
                    swept: None,
                    waited_from: Instant::now(),
                })
            ));
            assert!(!enabled(
                &WindowArgs {
                    check_window: true,
                    ..Default::default()
                },
                &hint
            ));
            assert!(!enabled(
                &WindowArgs {
                    preview: Some("w1".into()),
                    ..Default::default()
                },
                &hint
            ));
        }
    }

    #[test]
    fn callbacks_queue_before_setup_and_never_wait_for_the_worker() {
        let forwarding = Forwarding::new();
        let callback = forwarding.callback();
        callback(strings(&["first"]), "first-cwd".into());
        let (received, messages) = mpsc::channel();
        let (release, waiting) = mpsc::channel();
        forwarding
            .start_worker(move |argv, cwd| {
                received.send((argv, cwd, thread::current().id())).unwrap();
                waiting.recv_timeout(WORKER_WAIT).unwrap();
            })
            .unwrap();
        let first = messages.recv_timeout(WORKER_WAIT).unwrap();
        assert_eq!(
            (&first.0, first.1.as_str()),
            (&strings(&["first"]), "first-cwd")
        );
        assert_ne!(first.2, thread::current().id());
        // The worker is still held when the native callback returns from this second send.
        callback(strings(&["second"]), "second-cwd".into());
        release.send(()).unwrap();
        let second = messages.recv_timeout(WORKER_WAIT).unwrap();
        assert_eq!(
            (&second.0, second.1.as_str()),
            (&strings(&["second"]), "second-cwd")
        );
        assert_eq!(first.2, second.2);
        release.send(()).unwrap();
        forwarding.finish();
        assert!(forwarding.worker.lock().unwrap().is_none());
        assert!(messages.recv_timeout(WORKER_WAIT).is_err());
    }

    struct RecordedFront {
        exists: bool,
        fail: Option<&'static str>,
        steps: RefCell<Vec<&'static str>>,
    }

    impl RecordedFront {
        fn step(&self, step: &'static str) -> Result<(), String> {
            self.steps.borrow_mut().push(step);
            if self.fail == Some(step) {
                Err(step.into())
            } else {
                Ok(())
            }
        }
    }

    impl Front for RecordedFront {
        fn exists(&self) -> bool {
            self.exists
        }
        fn rebuild(&self) -> Result<(), String> {
            self.step("rebuild")
        }
        fn show(&self) -> Result<(), String> {
            self.step("show")
        }
        fn unminimize(&self) -> Result<(), String> {
            self.step("unminimize")
        }
        fn focus(&self) -> Result<(), String> {
            self.step("focus")
        }
    }

    #[test]
    fn a_second_start_reveals_only_an_existing_window() {
        for exists in [false, true] {
            let front = RecordedFront {
                exists,
                fail: None,
                steps: RefCell::new(Vec::new()),
            };
            bring_forward(&front).unwrap();
            assert_eq!(
                *front.steps.borrow(),
                if exists {
                    vec!["show", "unminimize", "focus"]
                } else {
                    vec!["rebuild"]
                }
            );
        }
    }

    #[test]
    fn a_refused_window_operation_stops_the_remaining_steps() {
        let missing = RecordedFront {
            exists: false,
            fail: Some("rebuild"),
            steps: RefCell::new(Vec::new()),
        };
        assert_eq!(bring_forward(&missing).unwrap_err(), "rebuild");
        assert_eq!(*missing.steps.borrow(), ["rebuild"]);

        let steps = ["show", "unminimize", "focus"];
        for (index, fail) in steps.iter().enumerate() {
            let front = RecordedFront {
                exists: true,
                fail: Some(fail),
                steps: RefCell::new(Vec::new()),
            };
            assert_eq!(bring_forward(&front).unwrap_err(), *fail);
            assert_eq!(*front.steps.borrow(), steps[..=index]);
        }
    }
}
