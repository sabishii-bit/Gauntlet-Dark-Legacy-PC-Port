use std::ffi::OsString;
use std::fs::File;
use std::io;
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::path::{Path, PathBuf};

use gdl_install::window_copy::{
    CopyError, CopyEvent, CopyPlace, PlacedWindow, Placement, ProbeRun, ProbeStatus, SkipReason,
    WindowPlacementStrategy, places_for,
};
use gdl_install::{Previous, Sections, WINDOW_BUNDLE_SECTION, WINDOW_SECTION};
use gdl_native::{
    EntryReason, MessageBuilder, NativeAnswer, NativeMessage, Presentation, Shown, Words,
};
use gdl_session::bundle_environment::stash_library_path;
use gdl_session::diagnostics::sanitized;
use gdl_session::distribution::webkit_package;
use gdl_session::entry_log::{render, state_base};
use gdl_session::entry_route::{
    Automatic, EntryRoute, LAUNCHER_FD_OPTION, LAUNCHER_FILE_OPTION, WINDOW_ARGV0, WindowSection,
    display_present, route,
};
use gdl_session::headless::{EXIT_OK, EXIT_REFUSED, EXIT_USAGE, OwnFile};
use gdl_session::loader_verdict::{LoaderVerdict, classify};
use gdl_session::window_args::with_absolute_paths;

pub(crate) type Environment = Vec<(OsString, OsString)>;

pub(crate) const EXIT_PANICKED: u8 = 101;

const ROOT_UID: u32 = 0;
const HIDDEN_VARIABLES: [&str; 2] = ["APPIMAGE", "APPDIR"];
const HOME_VARIABLE: &str = "HOME";
const MISUSE: &str = "start refused";
const UNREADABLE: &str = "unreadable";
const MEMFD: &str = "memfd";
const NOT_RUNNABLE: &str = "notRunnable";
const LAUNCHER_UNREADABLE: &str = "launcherUnreadable";
const WINDOW_DAMAGED: &str = "windowDamaged";
const PROBE_TIMED_OUT: &str = "probeTimedOut";
const EXEC_FAILED: &str = "execFailed";
const UNKNOWN_LOADER: &str = "unknownLoader";
const LIST_SEPARATOR: &str = ",";
const DAMAGED: &str = "damaged";
const BUNDLED_WEBKIT: &str = "libwebkit2gtk-4.1.so.0";
const NOT_RUNNABLE_ERRORS: [i32; 3] = [libc::EACCES, libc::EPERM, libc::ENOEXEC];
const ERRNO_NAMES: [(i32, &str); 24] = [
    (libc::EPERM, "EPERM"),
    (libc::ENOENT, "ENOENT"),
    (libc::EINTR, "EINTR"),
    (libc::EIO, "EIO"),
    (libc::E2BIG, "E2BIG"),
    (libc::ENOEXEC, "ENOEXEC"),
    (libc::EBADF, "EBADF"),
    (libc::EAGAIN, "EAGAIN"),
    (libc::ENOMEM, "ENOMEM"),
    (libc::EACCES, "EACCES"),
    (libc::EFAULT, "EFAULT"),
    (libc::EEXIST, "EEXIST"),
    (libc::ENOTDIR, "ENOTDIR"),
    (libc::EISDIR, "EISDIR"),
    (libc::EINVAL, "EINVAL"),
    (libc::ENFILE, "ENFILE"),
    (libc::EMFILE, "EMFILE"),
    (libc::ETXTBSY, "ETXTBSY"),
    (libc::EFBIG, "EFBIG"),
    (libc::ENOSPC, "ENOSPC"),
    (libc::EROFS, "EROFS"),
    (libc::ENAMETOOLONG, "ENAMETOOLONG"),
    (libc::ENOSYS, "ENOSYS"),
    (libc::ELOOP, "ELOOP"),
];

const START: &str = "start";
const FILE_EVENT: &str = "file";
const FILE_UNREADABLE: &str = "file unreadable";
const ROUTE: &str = "route";
const SKIP: &str = "skip";
const PRUNED: &str = "pruned";
const COPY_WRITTEN: &str = "copy written";
const COPY_REUSED: &str = "copy reused";
const COPY_REPLACED: &str = "copy replaced";
const MEMFD_EVENT: &str = "memfd";
const PROBE: &str = "probe";
const TRACE: &str = "trace";
const EXEC: &str = "exec";
const EXEC_FAILED_EVENT: &str = "exec failed";
const REFUSED: &str = "refused";
const DIALOG: &str = "dialog";
const PLAY: &str = "play";
const PLAY_FAILED: &str = "play failed";
const AUTOMATIC_PLAYS: &str = "automatic plays";
const AUTOMATIC_LOST: &str = "automatic lost";

pub(crate) trait EntrySystem {
    fn panic_hook(&mut self);
    fn last_panic(&mut self) -> Option<String>;
    fn stamp(&mut self) -> String;
    fn open_log(&mut self, state_base: &Path, euid: u32) -> Option<PathBuf>;
    fn log(&mut self, line: &str);
    fn euid(&mut self) -> u32;
    fn environment(&mut self) -> Environment;
    fn wayland_socket(&self, path: &Path) -> bool;
    fn kernel(&mut self) -> Option<String>;
    fn memfd_noexec(&mut self) -> Option<String>;
    fn launcher_path(&mut self) -> io::Result<PathBuf>;
    fn installation_of(&mut self, own: &File, launcher: &Path) -> Option<PathBuf>;
    fn place_window(
        &mut self,
        own: &mut Sections<File>,
        places: &[CopyPlace],
        euid: u32,
        events: &mut dyn FnMut(CopyEvent),
    ) -> Result<PlacedWindow, CopyError>;
    fn probe(&mut self, copy: &File, env: &[(OsString, OsString)], trace: bool) -> ProbeRun;
    fn os_release(&mut self) -> String;
    fn show(&mut self, message: &NativeMessage, presentation: Presentation, display: bool)
    -> Shown;
    fn readable_installation(&mut self, folder: &Path) -> bool;
    fn play(&mut self, root: &Path, env: &[(OsString, OsString)]) -> Result<u32, String>;
    fn wait_game(&mut self, pid: u32) -> io::Result<Previous>;
    fn wait_previous(&mut self, pid: u32, root: &Path) -> io::Result<Previous>;
    fn outlast_accept_wait(&mut self);
    fn exec(
        &mut self,
        copy: &File,
        own: &File,
        argv: &dyn Fn(i32) -> Vec<OsString>,
        env: &[(OsString, OsString)],
    ) -> io::Error;
    fn working_directory(&mut self) -> Option<PathBuf>;
    fn discard_damaged(&mut self, bundle: &Path) -> io::Result<bool>;
    fn headless(&mut self, args: &[OsString], own: &mut OwnFile) -> u8;
    fn usage(&mut self) -> u8;
    fn output(&mut self, line: &str);
}

struct WindowStart {
    args: Vec<OsString>,
    handed: bool,
    automatic: Option<Automatic>,
    root_exempt: bool,
    allow_root: bool,
    presentation: Presentation,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Played {
    NotTried,
    Trying,
    Started,
    Failed,
}

impl Played {
    fn code(self) -> Option<u8> {
        match self {
            Played::NotTried => None,
            Played::Started => Some(EXIT_OK),
            Played::Trying | Played::Failed => Some(EXIT_REFUSED),
        }
    }
}

struct Attempt {
    env: Environment,
    euid: u32,
    display: bool,
    launcher: Option<PathBuf>,
    log: Option<PathBuf>,
    played: Played,
}

impl Attempt {
    fn folder(&self) -> Option<PathBuf> {
        self.launcher
            .as_deref()
            .and_then(Path::parent)
            .map(Path::to_path_buf)
    }
}

struct Refusal {
    reason: EntryReason,
    details: Vec<(&'static str, String)>,
}

impl Refusal {
    fn of(reason: EntryReason) -> Refusal {
        Refusal {
            reason,
            details: Vec::new(),
        }
    }

    fn failed(rule: &'static str) -> Refusal {
        Refusal::of(EntryReason::WindowFailed { rule })
    }

    fn with(mut self, key: &'static str, value: impl Into<String>) -> Refusal {
        self.details.push((key, value.into()));
        self
    }
}

pub(crate) struct EntryFacade<S> {
    system: S,
    version: &'static str,
    debug_build: bool,
}

impl<S: EntrySystem> EntryFacade<S> {
    pub(crate) fn new(system: S, version: &'static str) -> EntryFacade<S> {
        EntryFacade {
            system,
            version,
            debug_build: cfg!(debug_assertions),
        }
    }

    #[cfg(test)]
    pub(crate) fn with_debug_build(mut self, debug_build: bool) -> EntryFacade<S> {
        self.debug_build = debug_build;
        self
    }

    #[cfg(test)]
    pub(crate) fn into_system(self) -> S {
        self.system
    }

    pub(crate) fn run(&mut self, mut own: OwnFile, args: &[OsString]) -> u8 {
        self.system.panic_hook();
        let env = self.system.environment();
        let euid = self.system.euid();
        let system = &self.system;
        let display = display_present(&env, |path| system.wayland_socket(path));
        let window = WindowSection::of(&own);
        let start = match route(args, window, display, euid == ROOT_UID, self.debug_build) {
            EntryRoute::Usage => return self.system.usage(),
            EntryRoute::Misuse(error) => {
                self.system
                    .output(&format!("{MISUSE}: {}: {error}", error.rule()));
                return EXIT_USAGE;
            }
            EntryRoute::Headless(args) => return self.system.headless(&args, &mut own),
            EntryRoute::Window(window) => WindowStart {
                presentation: presentation(window.quiet || window.automatic.is_some()),
                handed: window.predecessor,
                args: window.args,
                automatic: window.automatic,
                root_exempt: window.root_exempt,
                allow_root: window.allow_root,
            },
            EntryRoute::Unreadable { automatic, quiet } => WindowStart {
                presentation: presentation(quiet || automatic.is_some()),
                handed: false,
                args: Vec::new(),
                automatic,
                root_exempt: false,
                allow_root: false,
            },
        };
        let mut attempt = Attempt {
            env,
            euid,
            display,
            launcher: None,
            log: None,
            played: Played::NotTried,
        };
        let ran = catch_unwind(AssertUnwindSafe(|| {
            self.window(&start, &mut own, &mut attempt)
        }));
        match ran {
            Ok(code) => code,
            Err(_) => self.after_panic(&start, &mut attempt),
        }
    }

    fn window(&mut self, start: &WindowStart, own: &mut OwnFile, attempt: &mut Attempt) -> u8 {
        attempt.log =
            state_base(&attempt.env).and_then(|base| self.system.open_log(&base, attempt.euid));
        let kernel = self.system.kernel().unwrap_or_else(|| UNREADABLE.into());
        let memfd_noexec = self
            .system
            .memfd_noexec()
            .unwrap_or_else(|| UNREADABLE.into());
        self.note(
            START,
            &[
                ("version", self.version.into()),
                ("kernel", kernel),
                ("memfdNoexec", memfd_noexec),
            ],
        );
        let launcher = self.system.launcher_path();
        self.note_file(&launcher, own);
        self.note(
            ROUTE,
            &[
                ("automatic", automatic_name(start.automatic).into()),
                (
                    "quiet",
                    yes_no(start.presentation == Presentation::Quiet).into(),
                ),
            ],
        );
        attempt.launcher = launcher.as_ref().ok().cloned();
        let refusal = self.launch(start, own, launcher, attempt);
        self.note_refused(&refusal.reason);
        match start.automatic {
            Some(automatic) => self.play_automatic(automatic, attempt),
            None => self.refuse(start, refusal, attempt),
        }
    }

    fn launch(
        &mut self,
        start: &WindowStart,
        own: &mut OwnFile,
        launcher: io::Result<PathBuf>,
        attempt: &Attempt,
    ) -> Refusal {
        let path = match launcher {
            Ok(path) => path,
            Err(error) => {
                return Refusal::failed(LAUNCHER_UNREADABLE).with("error", error_text(&error));
            }
        };
        let sections = match own {
            Ok(Some(sections)) => sections,
            Ok(None) => return Refusal::failed(LAUNCHER_UNREADABLE),
            Err(error) => {
                return Refusal::failed(LAUNCHER_UNREADABLE).with("error", error.to_string());
            }
        };
        if attempt.euid == ROOT_UID && !start.root_exempt && !start.allow_root {
            return Refusal::of(EntryReason::Root);
        }
        if !attempt.display {
            return Refusal::of(EntryReason::NoDisplay);
        }
        let strategy = WindowPlacementStrategy::of(sections)
            .unwrap_or(WindowPlacementStrategy::ProgramPlacement);
        let bundled = strategy == WindowPlacementStrategy::BundlePlacement;
        let window_env = window_environment(&attempt.env, bundled);
        let placed = match self.placed_window(sections, &path, attempt, &window_env, strategy) {
            Ok(placed) => placed,
            Err(refusal) => return refusal,
        };
        let args = match self.system.working_directory() {
            Some(base) if bundled && !start.handed => {
                with_absolute_paths(&start.args, &base, self.debug_build)
            }
            _ => start.args.clone(),
        };
        let copy = match &placed.placement {
            Placement::Written(path) | Placement::Reused(path) | Placement::Replaced(path) => {
                path.to_string_lossy().into_owned()
            }
            Placement::Memfd { .. } => MEMFD.to_owned(),
        };
        self.note(EXEC, &[("copy", copy)]);
        let argv = |fd: i32| window_argv(&path, fd, &args);
        let error = self
            .system
            .exec(&placed.copy, sections.file(), &argv, &window_env);
        self.note(EXEC_FAILED_EVENT, &[("error", error_text(&error))]);
        Refusal::failed(EXEC_FAILED).with("error", error.to_string())
    }

    fn placed_window(
        &mut self,
        sections: &mut Sections<File>,
        launcher: &Path,
        attempt: &Attempt,
        window_env: &[(OsString, OsString)],
        strategy: WindowPlacementStrategy,
    ) -> Result<PlacedWindow, Refusal> {
        let installation = self.system.installation_of(sections.file(), launcher);
        let places = places_for(strategy, installation.as_deref(), &attempt.env);
        let bundled = strategy == WindowPlacementStrategy::BundlePlacement;
        let mut repaired = false;
        let mut from = 0;
        loop {
            let mut events = Vec::new();
            let placed =
                self.system
                    .place_window(sections, &places[from..], attempt.euid, &mut |event| {
                        events.push(event)
                    });
            for event in events {
                self.note_copy_event(event);
            }
            let placed = placed.map_err(|error| copy_refusal(error, from == 0))?;
            self.note_placement(&placed);
            let run = self.system.probe(&placed.copy, window_env, false);
            self.note_probe(&run);
            match (&run.status, placed.place) {
                (ProbeStatus::Exited(0), _) => return Ok(placed),
                (ProbeStatus::NotStarted(error), Some(index)) if is_not_runnable(error) => {
                    let folder = places[from + index].folder();
                    self.note(
                        SKIP,
                        &[
                            ("place", folder.to_string_lossy().into_owned()),
                            ("why", NOT_RUNNABLE.into()),
                            ("error", error_text(error)),
                        ],
                    );
                    from += index + 1;
                }
                (ProbeStatus::NotStarted(error), _) => {
                    return Err(
                        Refusal::of(EntryReason::NoRunnablePlace).with("error", error_text(error))
                    );
                }
                (ProbeStatus::TimedOut, _) => return Err(Refusal::failed(PROBE_TIMED_OUT)),
                _ => {
                    let refusal = self.loader_refusal(&placed, window_env, &run, bundled);
                    let Placement::Reused(bundle) = &placed.placement else {
                        return Err(refusal);
                    };
                    if !bundled || repaired {
                        return Err(refusal);
                    }
                    let bundle = bundle.clone();
                    drop(placed);
                    if !matches!(self.system.discard_damaged(&bundle), Ok(true)) {
                        return Err(refusal);
                    }
                    self.note(
                        PRUNED,
                        &[
                            ("path", bundle.to_string_lossy().into_owned()),
                            ("why", DAMAGED.into()),
                        ],
                    );
                    repaired = true;
                }
            }
        }
    }

    fn loader_refusal(
        &mut self,
        placed: &PlacedWindow,
        window_env: &[(OsString, OsString)],
        run: &ProbeRun,
        bundled: bool,
    ) -> Refusal {
        let trace = self.system.probe(&placed.copy, window_env, true);
        let verdict = classify(&run.stderr, &trace.stdout);
        let missing = match &verdict {
            LoaderVerdict::WebkitMissing { missing }
            | LoaderVerdict::LibraryMissing { missing, .. } => missing.join(LIST_SEPARATOR),
            _ => String::new(),
        };
        self.note(TRACE, &[("missing", missing.clone())]);
        let package = match verdict {
            LoaderVerdict::WebkitMissing { .. } | LoaderVerdict::WebkitTooOld { .. }
                if !bundled =>
            {
                webkit_package(&self.system.os_release()).map(str::to_owned)
            }
            _ => None,
        };
        let reason = match verdict {
            LoaderVerdict::WebkitMissing { missing } if bundled => EntryReason::LibraryMissing {
                library: missing
                    .first()
                    .cloned()
                    .unwrap_or_else(|| BUNDLED_WEBKIT.to_owned()),
            },
            LoaderVerdict::WebkitTooOld { .. } if bundled => EntryReason::LibraryTooOld {
                library: BUNDLED_WEBKIT.to_owned(),
            },
            LoaderVerdict::WebkitMissing { .. } => EntryReason::WebkitMissing { package },
            LoaderVerdict::WebkitTooOld { .. } => EntryReason::WebkitTooOld { package },
            LoaderVerdict::LibraryMissing { library, .. } => {
                EntryReason::LibraryMissing { library }
            }
            LoaderVerdict::LibraryTooOld { library, .. } => EntryReason::LibraryTooOld { library },
            LoaderVerdict::SystemTooOld { minimum } => EntryReason::SystemTooOld { minimum },
            LoaderVerdict::Unknown { .. } => EntryReason::WindowFailed {
                rule: UNKNOWN_LOADER,
            },
        };
        let refusal = Refusal::of(reason)
            .with("exit", status_text(&run.status))
            .with("loader", first_line(&run.stderr));
        if missing.is_empty() {
            refusal
        } else {
            refusal.with("missing", missing)
        }
    }

    fn refuse(&mut self, start: &WindowStart, refusal: Refusal, attempt: &Attempt) -> u8 {
        let folder = attempt.folder();
        let privileged = attempt.euid == ROOT_UID && !start.allow_root;
        let offered = start.presentation == Presentation::Shown
            && attempt.display
            && !privileged
            && refusal.reason != EntryReason::Root
            && folder
                .as_deref()
                .is_some_and(|folder| self.system.readable_installation(folder));
        let details = self.details(&refusal, attempt);
        let message = MessageBuilder::for_entry(&refusal.reason)
            .details(details)
            .play(offered)
            .build(Words::embedded());
        let shown = self
            .system
            .show(&message, start.presentation, attempt.display);
        self.note_dialog(&shown);
        if message.play
            && shown.answer == NativeAnswer::Play
            && let Some(root) = folder
        {
            match self.system.play(&root, &attempt.env) {
                Ok(pid) => self.note(PLAY, &[("game", pid.to_string())]),
                Err(error) => self.note(PLAY_FAILED, &[("error", error)]),
            }
        }
        EXIT_REFUSED
    }

    fn play_automatic(&mut self, automatic: Automatic, attempt: &mut Attempt) -> u8 {
        if let Some(code) = attempt.played.code() {
            return code;
        }
        self.note(AUTOMATIC_PLAYS, &[]);
        let Some(root) = attempt.folder() else {
            self.note(AUTOMATIC_LOST, &[]);
            return EXIT_REFUSED;
        };
        match automatic {
            Automatic::Game(pid) => match self.system.wait_game(pid) {
                Ok(Previous::Lingering(_)) => return EXIT_OK,
                Ok(Previous::Unknown) | Err(_) => self.system.outlast_accept_wait(),
                Ok(_) => {}
            },
            Automatic::PlayAfterUpdate(pid) => {
                let _ = self.system.wait_previous(pid, &root);
            }
        }
        attempt.played = Played::Trying;
        match self.system.play(&root, &attempt.env) {
            Ok(pid) => {
                attempt.played = Played::Started;
                self.note(PLAY, &[("game", pid.to_string())]);
                EXIT_OK
            }
            Err(error) => {
                attempt.played = Played::Failed;
                self.note(PLAY_FAILED, &[("error", error)]);
                EXIT_REFUSED
            }
        }
    }

    fn after_panic(&mut self, start: &WindowStart, attempt: &mut Attempt) -> u8 {
        if let Some(automatic) = start.automatic {
            if attempt.launcher.is_none() {
                attempt.launcher = self.system.launcher_path().ok();
            }
            return self.play_automatic(automatic, attempt);
        }
        if start.presentation == Presentation::Shown {
            let details = self
                .system
                .last_panic()
                .map(|text| sanitize(&text, &attempt.env))
                .unwrap_or_default();
            let message = MessageBuilder::for_panic()
                .details(details)
                .build(Words::embedded());
            self.system
                .show(&message, Presentation::Shown, attempt.display);
        }
        EXIT_PANICKED
    }

    fn details(&self, refusal: &Refusal, attempt: &Attempt) -> String {
        let mut lines = vec![format!("rule={}", refusal.reason.rule())];
        lines.extend(
            refusal
                .details
                .iter()
                .map(|(key, value)| format!("{key}={value}")),
        );
        if let Some(launcher) = &attempt.launcher {
            lines.push(format!("launcher={}", launcher.display()));
        }
        if let Some(log) = &attempt.log {
            lines.push(format!("log={}", log.display()));
        }
        sanitize(&lines.join("\n"), &attempt.env)
    }

    fn note(&mut self, name: &str, fields: &[(&str, String)]) {
        let stamp = self.system.stamp();
        let fields: Vec<(&str, &str)> = fields
            .iter()
            .map(|(key, value)| (*key, value.as_str()))
            .collect();
        self.system.log(&render(&stamp, name, &fields));
    }

    fn note_refused(&mut self, reason: &EntryReason) {
        let mut fields = vec![("rule", reason.rule().to_owned())];
        fields.extend(reason_values(reason));
        self.note(REFUSED, &fields);
    }

    fn note_file(&mut self, launcher: &io::Result<PathBuf>, own: &OwnFile) {
        let path = match launcher {
            Ok(path) => path.to_string_lossy().into_owned(),
            Err(error) => return self.note(FILE_UNREADABLE, &[("error", error_text(error))]),
        };
        match own {
            Ok(Some(sections)) => {
                let mut fields = vec![("path", path), ("size", sections.file_len().to_string())];
                if let Some(window) = sections.sections().iter().find(|section| {
                    [WINDOW_SECTION, WINDOW_BUNDLE_SECTION].contains(&section.name.as_str())
                }) {
                    fields.push(("window", format!("{}@{}", window.size, window.offset)));
                    fields.push(("sha256", window.sha256.hex()));
                }
                self.note(FILE_EVENT, &fields);
            }
            Ok(None) => self.note(FILE_EVENT, &[("path", path)]),
            Err(error) => self.note(
                FILE_UNREADABLE,
                &[("path", path), ("error", error.to_string())],
            ),
        }
    }

    fn note_copy_event(&mut self, event: CopyEvent) {
        match event {
            CopyEvent::Skipped { folder, why } => {
                let mut fields = vec![
                    ("place", folder.to_string_lossy().into_owned()),
                    ("why", why.rule().to_owned()),
                ];
                if let SkipReason::Io(error) = &why {
                    fields.push(("error", error_text(error)));
                }
                self.note(SKIP, &fields);
            }
            CopyEvent::Pruned(path) => {
                self.note(PRUNED, &[("path", path.to_string_lossy().into_owned())]);
            }
        }
    }

    fn note_placement(&mut self, placed: &PlacedWindow) {
        let ms = placed.elapsed.as_millis().to_string();
        let (name, path) = match &placed.placement {
            Placement::Written(path) => (COPY_WRITTEN, path),
            Placement::Reused(path) => (COPY_REUSED, path),
            Placement::Replaced(path) => (COPY_REPLACED, path),
            Placement::Memfd { exec_flag_refused } => {
                let exec = if *exec_flag_refused {
                    "retried"
                } else {
                    "flag"
                };
                return self.note(MEMFD_EVENT, &[("exec", exec.into()), ("ms", ms)]);
            }
        };
        self.note(
            name,
            &[("path", path.to_string_lossy().into_owned()), ("ms", ms)],
        );
    }

    fn note_probe(&mut self, run: &ProbeRun) {
        let mut fields = vec![
            ("exit", status_text(&run.status)),
            ("ms", run.elapsed.as_millis().to_string()),
            ("stderr", first_line(&run.stderr)),
        ];
        if let ProbeStatus::NotStarted(error) = &run.status {
            fields.push(("error", error_text(error)));
        }
        self.note(PROBE, &fields);
    }

    fn note_dialog(&mut self, shown: &Shown) {
        let mut fields = vec![
            ("tool", shown.tool.to_owned()),
            (
                "answer",
                match shown.answer {
                    NativeAnswer::Play => "play",
                    NativeAnswer::Close => "close",
                }
                .to_owned(),
            ),
        ];
        if !shown.failed.is_empty() {
            let failed: Vec<String> = shown
                .failed
                .iter()
                .map(|(tool, code)| format!("{tool}:{code}"))
                .collect();
            fields.push(("failed", failed.join(LIST_SEPARATOR)));
        }
        self.note(DIALOG, &fields);
    }
}

fn presentation(quiet: bool) -> Presentation {
    if quiet {
        Presentation::Quiet
    } else {
        Presentation::Shown
    }
}

fn automatic_name(automatic: Option<Automatic>) -> &'static str {
    match automatic {
        None => "none",
        Some(Automatic::Game(_)) => "game",
        Some(Automatic::PlayAfterUpdate(_)) => "playAfterUpdate",
    }
}

fn yes_no(yes: bool) -> &'static str {
    if yes { "yes" } else { "no" }
}

fn reason_values(reason: &EntryReason) -> Vec<(&'static str, String)> {
    match reason {
        EntryReason::WebkitMissing {
            package: Some(package),
        }
        | EntryReason::WebkitTooOld {
            package: Some(package),
        } => vec![("package", package.clone())],
        EntryReason::LibraryMissing { library } | EntryReason::LibraryTooOld { library } => {
            vec![("library", library.clone())]
        }
        EntryReason::SystemTooOld { minimum } => vec![("minimum", minimum.clone())],
        _ => Vec::new(),
    }
}

fn copy_refusal(error: CopyError, every_place_tried: bool) -> Refusal {
    let rule = match &error {
        CopyError::NoSpace(_) if every_place_tried => {
            return Refusal::of(EntryReason::NoSpace).with("error", error.to_string());
        }
        CopyError::NoRunnablePlace(_) | CopyError::NoSpace(_) => {
            return Refusal::of(EntryReason::NoRunnablePlace).with("error", error.to_string());
        }
        CopyError::WindowDamaged { .. } | CopyError::BundleRefused { .. } => WINDOW_DAMAGED,
        CopyError::LauncherUnreadable(_) | CopyError::NoWindowSection => LAUNCHER_UNREADABLE,
    };
    Refusal::failed(rule).with("error", error.to_string())
}

pub(crate) fn window_environment(env: &[(OsString, OsString)], bundled: bool) -> Environment {
    let visible: Environment = env
        .iter()
        .filter(|(name, _)| !HIDDEN_VARIABLES.iter().any(|hidden| name == hidden))
        .cloned()
        .collect();
    stash_library_path(&visible, bundled)
}

pub(crate) fn window_argv(launcher: &Path, fd: i32, args: &[OsString]) -> Vec<OsString> {
    let mut argv = vec![
        OsString::from(WINDOW_ARGV0),
        OsString::from(LAUNCHER_FILE_OPTION),
        launcher.as_os_str().to_owned(),
        OsString::from(LAUNCHER_FD_OPTION),
        OsString::from(fd.to_string()),
    ];
    argv.extend(args.iter().cloned());
    argv
}

fn sanitize(text: &str, env: &[(OsString, OsString)]) -> String {
    let home = env
        .iter()
        .find(|(name, _)| name == HOME_VARIABLE)
        .map_or_else(PathBuf::new, |(_, value)| PathBuf::from(value));
    sanitized(text, &home, env)
}

fn status_text(status: &ProbeStatus) -> String {
    match status {
        ProbeStatus::Exited(code) => code.to_string(),
        ProbeStatus::Signalled(signal) => format!("signal:{signal}"),
        ProbeStatus::TimedOut => "timeout".into(),
        ProbeStatus::NotStarted(_) => "notStarted".into(),
    }
}

fn first_line(text: &str) -> String {
    text.lines()
        .map(str::trim)
        .find(|line| !line.is_empty())
        .unwrap_or_default()
        .to_owned()
}

fn is_not_runnable(error: &io::Error) -> bool {
    error
        .raw_os_error()
        .is_some_and(|code| NOT_RUNNABLE_ERRORS.contains(&code))
}

pub(crate) fn error_text(error: &io::Error) -> String {
    match error.raw_os_error() {
        Some(code) => ERRNO_NAMES
            .iter()
            .find(|(known, _)| *known == code)
            .map_or_else(|| format!("errno:{code}"), |(_, name)| (*name).to_owned()),
        None => error.to_string(),
    }
}
