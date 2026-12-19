use std::ffi::{OsStr, OsString};
use std::fs::{self, File};
use std::io::{self, Read, Write};
use std::os::unix::ffi::OsStrExt;
use std::panic;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex, PoisonError};
use std::thread;
use std::time::{Instant, SystemTime};

use gdl_install::window_copy::bundle::{bundle_damaged, discard_bundle};
use gdl_install::window_copy::{
    CopyError, CopyEvent, CopyPlace, EntryLog, PROBE_LIMIT, PlacedWindow, ProbeRun, exec_window,
    place_window, probe_window,
};
use gdl_install::{InstallFolder, LaunchOptions, Previous, Sections, is_installed_copy, utc_text};
use gdl_native::{NativeMessage, Presentation, Shown};
use gdl_release::{Platform, Version};
use gdl_session::entry_log::render;
use gdl_session::handing_over::{self, PAST_GAME_ACCEPT_WAIT};
use gdl_session::headless::{self, Build, OwnFile};
use gdl_session::privilege::Privilege;

use crate::entry::{EntrySystem, Environment};

const OWN_PROGRAM: &str = "/proc/self/exe";
const DELETED_SUFFIX: &[u8] = b" (deleted)";
const KERNEL_RELEASE: &str = "/proc/sys/kernel/osrelease";
const MEMFD_NOEXEC: &str = "/proc/sys/vm/memfd_noexec";
const OS_RELEASES: [&str; 2] = ["/etc/os-release", "/usr/lib/os-release"];
const MAX_SYSTEM_TEXT: u64 = 64 << 10;
const PANIC_EVENT: &str = "panic";
const PANIC_TEXT: &str = "text";
const ROOT_WHEN_UNANSWERED: u32 = 0;

pub(crate) struct Native {
    build: Build<'static>,
    started: Instant,
    log: Arc<Mutex<Option<EntryLog>>>,
    panicked: Arc<Mutex<Option<String>>>,
}

impl Native {
    pub(crate) fn new(build: Build<'static>) -> Native {
        Native {
            build,
            started: Instant::now(),
            log: Arc::default(),
            panicked: Arc::default(),
        }
    }

    fn running(&self) -> Option<Version> {
        Version::parse(self.build.version).ok()
    }
}

impl EntrySystem for Native {
    fn panic_hook(&mut self) {
        let log = Arc::clone(&self.log);
        let panicked = Arc::clone(&self.panicked);
        let default = panic::take_hook();
        panic::set_hook(Box::new(move |info| {
            let text = info.to_string();
            if let Ok(log) = log.try_lock()
                && let Some(log) = log.as_ref()
            {
                let line = render(
                    &utc_text(SystemTime::now()),
                    PANIC_EVENT,
                    &[(PANIC_TEXT, &text)],
                );
                let _ = log.append(&line);
            }
            if let Ok(mut kept) = panicked.try_lock() {
                *kept = Some(text);
            }
            default(info);
        }));
    }

    fn last_panic(&mut self) -> Option<String> {
        self.panicked
            .lock()
            .unwrap_or_else(PoisonError::into_inner)
            .take()
    }

    fn stamp(&mut self) -> String {
        utc_text(SystemTime::now())
    }

    fn open_log(&mut self, state_base: &Path, euid: u32) -> Option<PathBuf> {
        let log = EntryLog::open(state_base, euid).ok()?;
        let path = log.path().to_path_buf();
        *self.log.lock().unwrap_or_else(PoisonError::into_inner) = Some(log);
        Some(path)
    }

    fn log(&mut self, line: &str) {
        if let Some(log) = self
            .log
            .lock()
            .unwrap_or_else(PoisonError::into_inner)
            .as_ref()
        {
            let _ = log.append(line);
        }
    }

    fn euid(&mut self) -> u32 {
        match gdl_native::privilege::current_privilege() {
            Ok(Privilege::Unix { effective_uid }) => effective_uid,
            _ => ROOT_WHEN_UNANSWERED,
        }
    }

    fn environment(&mut self) -> Environment {
        std::env::vars_os().collect()
    }

    fn wayland_socket(&self, path: &Path) -> bool {
        fs::metadata(path).is_ok()
    }

    fn kernel(&mut self) -> Option<String> {
        system_text(Path::new(KERNEL_RELEASE)).map(|text| text.trim().to_owned())
    }

    fn memfd_noexec(&mut self) -> Option<String> {
        system_text(Path::new(MEMFD_NOEXEC)).map(|text| text.trim().to_owned())
    }

    fn launcher_path(&mut self) -> io::Result<PathBuf> {
        fs::read_link(OWN_PROGRAM)
            .map(|link| PathBuf::from(without_deleted_suffix(link.as_os_str())))
    }

    fn installation_of(&mut self, own: &File, launcher: &Path) -> Option<PathBuf> {
        let folder = launcher.parent()?;
        is_installed_copy(own, folder, Platform::LinuxX64)
            .ok()?
            .then(|| folder.to_path_buf())
    }

    fn place_window(
        &mut self,
        own: &mut Sections<File>,
        places: &[CopyPlace],
        euid: u32,
        events: &mut dyn FnMut(CopyEvent),
    ) -> Result<PlacedWindow, CopyError> {
        place_window(own, places, euid, events)
    }

    fn probe(&mut self, copy: &File, env: &[(OsString, OsString)], trace: bool) -> ProbeRun {
        probe_window(copy, env, trace, PROBE_LIMIT)
    }

    fn os_release(&mut self) -> String {
        OS_RELEASES
            .iter()
            .find_map(|path| system_text(Path::new(path)))
            .unwrap_or_default()
    }

    fn show(
        &mut self,
        message: &NativeMessage,
        presentation: Presentation,
        display: bool,
    ) -> Shown {
        gdl_native::show(message, presentation, display)
    }

    fn readable_installation(&mut self, folder: &Path) -> bool {
        let Some(running) = self.running() else {
            return false;
        };
        InstallFolder::at(folder).is_ok_and(|folder| folder.installed(&running).is_ok())
    }

    fn play(&mut self, root: &Path, env: &[(OsString, OsString)]) -> Result<u32, String> {
        let running = self
            .running()
            .ok_or_else(|| format!("no semantic version: {}", self.build.version))?;
        let folder = InstallFolder::at(root).map_err(|error| error.to_string())?;
        gdl_install::launch(&folder, &running, &LaunchOptions { capture: true }, env)
            .map(|game| game.id())
            .map_err(|error| error.to_string())
    }

    fn wait_game(&mut self, pid: u32) -> io::Result<Previous> {
        gdl_install::wait_game(pid)
    }

    fn wait_previous(&mut self, pid: u32, root: &Path) -> io::Result<Previous> {
        handing_over::wait_previous(pid, root)
    }

    fn outlast_accept_wait(&mut self) {
        let past = self.started + PAST_GAME_ACCEPT_WAIT;
        thread::sleep(past.saturating_duration_since(Instant::now()));
    }

    fn exec(
        &mut self,
        copy: &File,
        own: &File,
        argv: &dyn Fn(i32) -> Vec<OsString>,
        env: &[(OsString, OsString)],
    ) -> io::Error {
        exec_window(copy, own, argv, env)
    }

    fn working_directory(&mut self) -> Option<PathBuf> {
        std::env::current_dir().ok()
    }

    fn discard_damaged(&mut self, bundle: &Path) -> io::Result<bool> {
        if !bundle_damaged(bundle)? {
            return Ok(false);
        }
        discard_bundle(bundle)
    }

    fn headless(&mut self, args: &[OsString], own: &mut OwnFile) -> u8 {
        let (mut out, mut err) = (io::stdout().lock(), io::stderr().lock());
        headless::run(args, &self.build, own, &mut out, &mut err)
            .unwrap_or_else(|| headless::usage(&mut err))
    }

    fn usage(&mut self) -> u8 {
        headless::usage(&mut io::stderr().lock())
    }

    fn output(&mut self, line: &str) {
        let _ = writeln!(io::stderr().lock(), "{line}");
    }
}

fn system_text(path: &Path) -> Option<String> {
    let mut text = String::new();
    File::open(path)
        .ok()?
        .take(MAX_SYSTEM_TEXT)
        .read_to_string(&mut text)
        .ok()?;
    Some(text)
}

pub(crate) fn without_deleted_suffix(link: &OsStr) -> &OsStr {
    OsStr::from_bytes(
        link.as_bytes()
            .strip_suffix(DELETED_SUFFIX)
            .unwrap_or(link.as_bytes()),
    )
}
