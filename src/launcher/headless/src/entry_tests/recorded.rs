use std::collections::VecDeque;
use std::ffi::OsString;
use std::fs::File;
use std::io::{self, Write};
use std::panic::resume_unwind;
use std::path::{Path, PathBuf};
use std::time::Duration;

use gdl_fixtures::{append_sections, tiny_elf};
use gdl_install::window_copy::{
    CopyError, CopyEvent, CopyPlace, PlacedWindow, Placement, ProbeRun, ProbeStatus,
};
use gdl_install::{
    LAUNCHER_IDENTIFIER, Previous, RUNTIME_SECTION, Sections, WINDOW_BUNDLE_SECTION, WINDOW_SECTION,
};
use gdl_native::{NativeAnswer, NativeMessage, Presentation, Shown};
use gdl_session::entry_log::log_path;
use gdl_session::headless::OwnFile;

use crate::entry::{EntryFacade, EntrySystem, Environment};

pub(super) const STAMP: &str = "2026-12-17T10:00:00Z";
pub(super) const VERSION: &str = "1.0.0-beta";
pub(super) const KERNEL: &str = "6.8.0-50-generic";
pub(super) const HOME: &str = "/home/player";
pub(super) const FOLDER: &str = "/home/player/Games/Gauntlet Dark Legacy";
pub(super) const LAUNCHER: &str =
    "/home/player/Games/Gauntlet Dark Legacy/GauntletDarkLegacy-Launcher";
pub(super) const USER: u32 = 1000;
pub(super) const HANDED_FD: i32 = 7;
pub(super) const PLAYED: u32 = 5151;
pub(super) const PLACE_MS: u64 = 12;
pub(super) const PROBE_MS: u64 = 40;
pub(super) const COPY_HEX: &str =
    "5bf8ea6d5bf8ea6d5bf8ea6d5bf8ea6d5bf8ea6d5bf8ea6d5bf8ea6d5bf8ea6d";
pub(super) const UBUNTU: &str = "NAME=\"Ubuntu\"\nID=ubuntu\nID_LIKE=debian\n";
pub(super) const PANIC_TEXT: &str = "panicked at /home/player/src: scripted";

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(super) enum Point {
    PlaceWindow,
    Probe,
    Show,
    Play,
    PlayNote,
}

pub(super) enum Placed {
    Window {
        placement: Placement,
        place: Option<usize>,
        events: Vec<CopyEvent>,
    },
    Failed(CopyError),
}

pub(super) struct Recorded {
    pub(super) env: Environment,
    pub(super) euid: u32,
    pub(super) wayland: bool,
    pub(super) launcher: Option<PathBuf>,
    pub(super) installation: Option<PathBuf>,
    pub(super) placements: VecDeque<Placed>,
    pub(super) probes: VecDeque<ProbeRun>,
    pub(super) trace: &'static str,
    pub(super) os_release: &'static str,
    pub(super) answer: Option<NativeAnswer>,
    pub(super) readable: bool,
    pub(super) played: Result<u32, String>,
    pub(super) game: Option<Previous>,
    pub(super) exec_error: i32,
    pub(super) panic_at: Option<Point>,
    pub(super) panicked: Option<String>,
    pub(super) hooked: bool,
    pub(super) opened: Option<(PathBuf, u32)>,
    pub(super) lines: Vec<String>,
    pub(super) places: Vec<Vec<CopyPlace>>,
    pub(super) probed: Vec<(bool, Environment)>,
    pub(super) shown: Vec<(NativeMessage, Presentation, bool)>,
    pub(super) readable_asked: usize,
    pub(super) plays: Vec<PathBuf>,
    pub(super) waits: Vec<String>,
    pub(super) outlasted: usize,
    pub(super) calls: Vec<String>,
    pub(super) execs: Vec<(Vec<OsString>, Environment)>,
    pub(super) headless: Vec<Vec<OsString>>,
    pub(super) usage: usize,
    pub(super) output: Vec<String>,
    pub(super) cwd: Option<PathBuf>,
    pub(super) damaged: bool,
    pub(super) discarded: Vec<PathBuf>,
}

impl Recorded {
    pub(super) fn new() -> Recorded {
        Recorded {
            env: env(&[
                ("HOME", HOME),
                ("USER", "player"),
                ("DISPLAY", ":0"),
                ("XDG_RUNTIME_DIR", "/run/user/1000"),
                ("APPIMAGE", "/home/player/gdl.AppImage"),
                ("APPDIR", "/tmp/.mount_gdl"),
                ("LANG", "C.UTF-8"),
            ]),
            euid: USER,
            wayland: false,
            launcher: Some(PathBuf::from(LAUNCHER)),
            installation: None,
            placements: VecDeque::new(),
            probes: VecDeque::new(),
            trace: "",
            os_release: UBUNTU,
            answer: Some(NativeAnswer::Close),
            readable: false,
            played: Ok(PLAYED),
            game: Some(Previous::Exited {
                waited: Duration::from_millis(300),
            }),
            exec_error: libc::ENOEXEC,
            panic_at: None,
            panicked: None,
            hooked: false,
            opened: None,
            lines: Vec::new(),
            places: Vec::new(),
            probed: Vec::new(),
            shown: Vec::new(),
            readable_asked: 0,
            plays: Vec::new(),
            waits: Vec::new(),
            outlasted: 0,
            calls: Vec::new(),
            execs: Vec::new(),
            headless: Vec::new(),
            usage: 0,
            output: Vec::new(),
            cwd: Some(PathBuf::from(HOME).join("Downloads")),
            damaged: false,
            discarded: Vec::new(),
        }
    }

    pub(super) fn placing(mut self, placed: Placed) -> Recorded {
        self.placements.push_back(placed);
        self
    }

    pub(super) fn probing(mut self, status: ProbeStatus, stderr: &str) -> Recorded {
        self.probes.push_back(probe_run(status, stderr, ""));
        self
    }

    pub(super) fn panicking(mut self, point: Point) -> Recorded {
        self.panic_at = Some(point);
        self
    }

    pub(super) fn reach(&mut self, point: Point) {
        if self.panic_at == Some(point) {
            self.panic_at = None;
            self.panicked = Some(PANIC_TEXT.to_owned());
            resume_unwind(Box::new(PANIC_TEXT));
        }
    }

    pub(super) fn events(&self) -> Vec<String> {
        self.lines
            .iter()
            .map(|line| line.strip_prefix(&format!("{STAMP} ")).unwrap().to_owned())
            .collect()
    }

    pub(super) fn refused(&self) -> Option<&NativeMessage> {
        self.shown.first().map(|(message, _, _)| message)
    }
}

impl EntrySystem for Recorded {
    fn panic_hook(&mut self) {
        self.hooked = true;
    }
    fn last_panic(&mut self) -> Option<String> {
        self.panicked.clone()
    }
    fn stamp(&mut self) -> String {
        STAMP.to_owned()
    }
    fn open_log(&mut self, state_base: &Path, euid: u32) -> Option<PathBuf> {
        self.opened = Some((state_base.to_path_buf(), euid));
        Some(log_path(state_base, LAUNCHER_IDENTIFIER))
    }
    fn log(&mut self, line: &str) {
        self.lines.push(line.to_owned());
        if line.contains(" play game=") {
            self.reach(Point::PlayNote);
        }
    }
    fn euid(&mut self) -> u32 {
        self.euid
    }
    fn environment(&mut self) -> Environment {
        self.env.clone()
    }
    fn wayland_socket(&self, _path: &Path) -> bool {
        self.wayland
    }
    fn kernel(&mut self) -> Option<String> {
        Some(KERNEL.to_owned())
    }
    fn memfd_noexec(&mut self) -> Option<String> {
        None
    }
    fn launcher_path(&mut self) -> io::Result<PathBuf> {
        self.launcher
            .clone()
            .ok_or_else(|| io::Error::from_raw_os_error(libc::ENOENT))
    }
    fn installation_of(&mut self, _own: &File, launcher: &Path) -> Option<PathBuf> {
        assert_eq!(launcher, Path::new(LAUNCHER));
        self.installation.clone()
    }
    fn place_window(
        &mut self,
        _own: &mut Sections<File>,
        places: &[CopyPlace],
        _euid: u32,
        events: &mut dyn FnMut(CopyEvent),
    ) -> Result<PlacedWindow, CopyError> {
        self.places.push(places.to_vec());
        self.reach(Point::PlaceWindow);
        let placed = self
            .placements
            .pop_front()
            .unwrap_or_else(|| Placed::Window {
                placement: Placement::Written(cache_copy()),
                place: Some(0),
                events: Vec::new(),
            });
        match placed {
            Placed::Window {
                placement,
                place,
                events: happened,
            } => {
                happened.into_iter().for_each(&mut *events);
                Ok(PlacedWindow {
                    copy: tempfile::tempfile().unwrap(),
                    placement,
                    place,
                    elapsed: Duration::from_millis(PLACE_MS),
                    hold: None,
                })
            }
            Placed::Failed(error) => Err(error),
        }
    }
    fn probe(&mut self, _copy: &File, env: &[(OsString, OsString)], trace: bool) -> ProbeRun {
        self.probed.push((trace, env.to_vec()));
        self.reach(Point::Probe);
        if trace {
            return probe_run(ProbeStatus::Exited(0), "", self.trace);
        }
        self.probes
            .pop_front()
            .unwrap_or_else(|| probe_run(ProbeStatus::Exited(0), "", ""))
    }
    fn os_release(&mut self) -> String {
        self.os_release.to_owned()
    }
    fn show(
        &mut self,
        message: &NativeMessage,
        presentation: Presentation,
        display: bool,
    ) -> Shown {
        self.shown.push((message.clone(), presentation, display));
        self.reach(Point::Show);
        match self.answer {
            Some(answer) if presentation == Presentation::Shown && display => Shown {
                answer,
                tool: "zenity",
                failed: Vec::new(),
            },
            None if presentation == Presentation::Shown && display => Shown {
                answer: NativeAnswer::Close,
                tool: "none",
                failed: vec![
                    ("zenity", "255".to_owned()),
                    ("xmessage", "missing".to_owned()),
                ],
            },
            _ => Shown {
                answer: NativeAnswer::Close,
                tool: "none",
                failed: Vec::new(),
            },
        }
    }
    fn readable_installation(&mut self, folder: &Path) -> bool {
        assert_eq!(folder, Path::new(FOLDER));
        self.readable_asked += 1;
        self.readable
    }
    fn play(&mut self, root: &Path, _env: &[(OsString, OsString)]) -> Result<u32, String> {
        self.plays.push(root.to_path_buf());
        self.calls.push("play".to_owned());
        self.reach(Point::Play);
        self.played.clone()
    }
    fn wait_game(&mut self, pid: u32) -> io::Result<Previous> {
        self.waits.push(format!("game {pid}"));
        self.calls.push(format!("wait game {pid}"));
        self.game.ok_or_else(|| io::Error::other("no pidfd"))
    }
    fn wait_previous(&mut self, pid: u32, root: &Path) -> io::Result<Previous> {
        self.waits
            .push(format!("previous {pid} {}", root.display()));
        self.calls
            .push(format!("previous {pid} {}", root.display()));
        Ok(Previous::Gone)
    }
    fn outlast_accept_wait(&mut self) {
        self.outlasted += 1;
        self.calls.push("outlast".to_owned());
    }
    fn exec(
        &mut self,
        _copy: &File,
        _own: &File,
        argv: &dyn Fn(i32) -> Vec<OsString>,
        env: &[(OsString, OsString)],
    ) -> io::Error {
        self.execs.push((argv(HANDED_FD), env.to_vec()));
        io::Error::from_raw_os_error(self.exec_error)
    }
    fn working_directory(&mut self) -> Option<PathBuf> {
        self.cwd.clone()
    }
    fn discard_damaged(&mut self, bundle: &Path) -> io::Result<bool> {
        self.discarded.push(bundle.to_path_buf());
        Ok(self.damaged)
    }
    fn headless(&mut self, args: &[OsString], _own: &mut OwnFile) -> u8 {
        self.headless.push(args.to_vec());
        0
    }
    fn usage(&mut self) -> u8 {
        self.usage += 1;
        2
    }
    fn output(&mut self, line: &str) {
        self.output.push(line.to_owned());
    }
}

pub(super) fn env(pairs: &[(&str, &str)]) -> Environment {
    pairs
        .iter()
        .map(|(name, value)| (OsString::from(name), OsString::from(value)))
        .collect()
}

pub(super) fn os(args: &[&str]) -> Vec<OsString> {
    args.iter().map(OsString::from).collect()
}

pub(super) fn probe_run(status: ProbeStatus, stderr: &str, stdout: &str) -> ProbeRun {
    ProbeRun {
        status,
        stdout: stdout.to_owned(),
        stderr: stderr.to_owned(),
        elapsed: Duration::from_millis(PROBE_MS),
    }
}

pub(super) fn os_error(code: i32) -> io::Error {
    io::Error::from_raw_os_error(code)
}

pub(super) fn cache_folder() -> PathBuf {
    Path::new(HOME)
        .join(".cache")
        .join(LAUNCHER_IDENTIFIER)
        .join("bin")
}

pub(super) fn runtime_folder() -> PathBuf {
    Path::new("/run/user/1000").join(LAUNCHER_IDENTIFIER)
}

pub(super) fn cache_copy() -> PathBuf {
    cache_folder().join(COPY_HEX)
}

pub(super) fn written(path: PathBuf, place: usize) -> Placed {
    Placed::Window {
        placement: Placement::Written(path),
        place: Some(place),
        events: Vec::new(),
    }
}

pub(super) fn memfd() -> Placed {
    Placed::Window {
        placement: Placement::Memfd {
            exec_flag_refused: false,
        },
        place: None,
        events: Vec::new(),
    }
}

pub(super) type Listed = Vec<(String, u64, u64, [u8; 32])>;

pub(super) fn launcher_bytes() -> (Vec<u8>, Listed) {
    let mut bytes = tiny_elf();
    let listed = append_sections(
        &mut bytes,
        &[
            (WINDOW_SECTION, b"the window"),
            (RUNTIME_SECTION, b"runtime"),
        ],
        0,
    );
    (bytes, listed)
}

pub(super) fn own_of(bytes: &[u8]) -> OwnFile {
    let mut file = tempfile::tempfile().unwrap();
    file.write_all(bytes).unwrap();
    Sections::find(file)
}

pub(super) fn carried() -> OwnFile {
    own_of(&launcher_bytes().0)
}

pub(super) fn bundled() -> OwnFile {
    let mut bytes = tiny_elf();
    append_sections(
        &mut bytes,
        &[
            (WINDOW_BUNDLE_SECTION, b"the window bundle"),
            (RUNTIME_SECTION, b"runtime"),
        ],
        0,
    );
    own_of(&bytes)
}

pub(super) fn unreadable() -> OwnFile {
    let (mut bytes, listed) = launcher_bytes();
    let (_, offset, size, _) = listed.last().unwrap();
    bytes[usize::try_from(offset + size).unwrap()] ^= 1;
    let own = own_of(&bytes);
    assert!(own.is_err());
    own
}

pub(super) fn file_line() -> String {
    let (bytes, listed) = launcher_bytes();
    let (_, offset, size, sha256) = &listed[0];
    let hex: String = sha256.iter().map(|byte| format!("{byte:02x}")).collect();
    format!(
        "file path=\"{LAUNCHER}\" size={} window={size}@{offset} sha256={hex}",
        bytes.len()
    )
}

pub(super) fn run(system: Recorded, own: OwnFile, args: &[&str]) -> (u8, Recorded) {
    let mut facade = EntryFacade::new(system, VERSION).with_debug_build(true);
    let code = facade.run(own, &os(args));
    (code, facade.into_system())
}

pub(super) fn start(system: Recorded, args: &[&str]) -> (u8, Recorded) {
    run(system, carried(), args)
}

pub(super) fn refused_rule(system: &Recorded) -> Option<String> {
    system
        .events()
        .iter()
        .find_map(|event| event.strip_prefix("refused rule="))
        .map(|rest| rest.split(' ').next().unwrap().to_owned())
}

pub(super) fn panic_messages(system: &Recorded) -> usize {
    system
        .shown
        .iter()
        .filter(|(message, _, _)| message.rule == "panicked")
        .count()
}
