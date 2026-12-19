use std::ffi::{OsStr, OsString};
use std::path::{Path, PathBuf};

use gdl_install::{Sections, SectionsError, WINDOW_BUNDLE_SECTION, WINDOW_SECTION};

use crate::handing_over::{
    after_game_args, after_launcher_args, after_update_args, play_after_update_args,
};
use crate::headless::is_headless;
use crate::privilege::ALLOW_ROOT;
use crate::window_args::{WindowArgsError, parse_window_args};

pub const LAUNCHER_FILE_OPTION: &str = "--launcher-file";
pub const LAUNCHER_FD_OPTION: &str = "--launcher-fd";
pub const PROBE_OPTION: &str = "--probe";
pub const WINDOW_ARGV0: &str = "gdl-launcher";
pub const FIRST_HANDED_FD: i32 = 3;

const DISPLAY_VARIABLE: &str = "DISPLAY";
const WAYLAND_DISPLAY_VARIABLE: &str = "WAYLAND_DISPLAY";
const RUNTIME_DIR_VARIABLE: &str = "XDG_RUNTIME_DIR";
const WAYLAND_SOCKET: &str = "wayland-0";

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct EntryHandOff {
    pub launcher_file: PathBuf,
    pub fd: i32,
}

pub fn split_hand_off(
    args: &[OsString],
) -> Result<(Option<EntryHandOff>, Vec<OsString>), WindowArgsError> {
    let (hand_off, rest) = match args {
        [option, rest @ ..] if option == LAUNCHER_FILE_OPTION => {
            let (hand_off, rest) = hand_off_prefix(rest)?;
            (Some(hand_off), rest)
        }
        _ => (None, args),
    };
    if let Some(stray) = rest.iter().find(|arg| is_hand_off_option(arg)) {
        return Err(refused(stray));
    }
    Ok((hand_off, rest.to_vec()))
}

fn hand_off_prefix(args: &[OsString]) -> Result<(EntryHandOff, &[OsString]), WindowArgsError> {
    let [file, rest @ ..] = args else {
        return Err(refused(OsStr::new(LAUNCHER_FILE_OPTION)));
    };
    let launcher_file = PathBuf::from(file);
    if !launcher_file.is_absolute() {
        return Err(refused(file));
    }
    let [fd_option, rest @ ..] = rest else {
        return Err(refused(OsStr::new(LAUNCHER_FILE_OPTION)));
    };
    if fd_option != LAUNCHER_FD_OPTION {
        return Err(refused(fd_option));
    }
    let [fd, rest @ ..] = rest else {
        return Err(refused(OsStr::new(LAUNCHER_FD_OPTION)));
    };
    let fd = handed_fd(fd).ok_or_else(|| refused(fd))?;
    Ok((EntryHandOff { launcher_file, fd }, rest))
}

fn handed_fd(value: &OsStr) -> Option<i32> {
    value
        .to_str()
        .filter(|digits| !digits.is_empty() && digits.bytes().all(|byte| byte.is_ascii_digit()))
        .and_then(|digits| digits.parse().ok())
        .filter(|&fd| fd >= FIRST_HANDED_FD)
}

fn is_hand_off_option(arg: &OsStr) -> bool {
    arg == LAUNCHER_FILE_OPTION || arg == LAUNCHER_FD_OPTION
}

fn refused(given: &OsStr) -> WindowArgsError {
    WindowArgsError {
        given: given.to_string_lossy().into_owned().into_boxed_str(),
    }
}

pub fn is_probe(args: &[OsString]) -> bool {
    matches!(args, [only] if only == PROBE_OPTION)
}

pub fn display_present(
    env: &[(OsString, OsString)],
    wayland_socket: impl Fn(&Path) -> bool,
) -> bool {
    let named = |name| variable(env, name).is_some_and(|value| !value.is_empty());
    named(DISPLAY_VARIABLE)
        || named(WAYLAND_DISPLAY_VARIABLE)
        || variable(env, RUNTIME_DIR_VARIABLE)
            .map(Path::new)
            .filter(|folder| folder.is_absolute())
            .is_some_and(|folder| wayland_socket(&folder.join(WAYLAND_SOCKET)))
}

pub(crate) fn variable<'a>(env: &'a [(OsString, OsString)], name: &str) -> Option<&'a OsStr> {
    env.iter()
        .find(|(key, _)| key == name)
        .map(|(_, value)| value.as_os_str())
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Automatic {
    Game(u32),
    PlayAfterUpdate(u32),
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum WindowSection {
    Carried,
    Absent,
    Unreadable,
}

impl WindowSection {
    pub fn of<R>(own: &Result<Option<Sections<R>>, SectionsError>) -> WindowSection {
        match own {
            Ok(Some(sections))
                if sections.sections().iter().any(|section| {
                    [WINDOW_SECTION, WINDOW_BUNDLE_SECTION].contains(&section.name.as_str())
                }) =>
            {
                WindowSection::Carried
            }
            Ok(_) => WindowSection::Absent,
            Err(_) => WindowSection::Unreadable,
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct WindowRoute {
    pub args: Vec<OsString>,
    pub automatic: Option<Automatic>,
    pub predecessor: bool,
    pub quiet: bool,
    pub root_exempt: bool,
    pub allow_root: bool,
}

impl WindowRoute {
    fn handed(args: &[OsString], automatic: Option<Automatic>) -> WindowRoute {
        WindowRoute {
            args: args.to_vec(),
            automatic,
            predecessor: true,
            quiet: automatic.is_some(),
            root_exempt: false,
            allow_root: false,
        }
    }
}

#[derive(Debug)]
pub enum EntryRoute {
    Headless(Vec<OsString>),
    Window(WindowRoute),
    Unreadable {
        automatic: Option<Automatic>,
        quiet: bool,
    },
    Misuse(WindowArgsError),
    Usage,
}

pub fn route(
    args: &[OsString],
    window: WindowSection,
    display: bool,
    root: bool,
    debug_build: bool,
) -> EntryRoute {
    if after_update_args(args).is_some() {
        return if window == WindowSection::Carried && display && !root {
            EntryRoute::Window(WindowRoute::handed(args, None))
        } else {
            EntryRoute::Headless(args.to_vec())
        };
    }
    let headless: Vec<OsString> = args
        .iter()
        .filter(|arg| *arg != ALLOW_ROOT)
        .cloned()
        .collect();
    if is_headless(&headless) {
        return EntryRoute::Headless(headless);
    }
    let automatic = after_game_args(args)
        .map(Automatic::Game)
        .or_else(|| play_after_update_args(args).map(Automatic::PlayAfterUpdate));
    if automatic.is_some() || after_launcher_args(args).is_some() {
        return match window {
            WindowSection::Carried => EntryRoute::Window(WindowRoute::handed(args, automatic)),
            WindowSection::Unreadable => EntryRoute::Unreadable {
                automatic,
                quiet: automatic.is_some(),
            },
            WindowSection::Absent => EntryRoute::Usage,
        };
    }
    if window == WindowSection::Absent {
        return EntryRoute::Usage;
    }
    let parsed = match parse_window_args(args, debug_build) {
        Ok(parsed) => parsed,
        Err(error) => return EntryRoute::Misuse(error),
    };
    let quiet = parsed.check_window
        || parsed.preview.is_some()
        || parsed.list_states
        || parsed.measure.is_some();
    if window == WindowSection::Unreadable {
        return EntryRoute::Unreadable {
            automatic: None,
            quiet,
        };
    }
    EntryRoute::Window(WindowRoute {
        args: args.to_vec(),
        automatic: None,
        predecessor: false,
        quiet,
        root_exempt: parsed.check_window || parsed.preview.is_some(),
        allow_root: parsed.allow_root,
    })
}

#[cfg(test)]
mod tests {
    use std::cell::RefCell;
    use std::io::Cursor;

    use gdl_fixtures::{append_sections, tiny_elf};
    use gdl_install::RUNTIME_SECTION;

    use super::*;

    #[derive(Clone, Debug, PartialEq, Eq)]
    enum Seen {
        Headless(Vec<OsString>),
        Window {
            automatic: Option<Automatic>,
            predecessor: bool,
            quiet: bool,
            root_exempt: bool,
            allow_root: bool,
        },
        Unreadable {
            automatic: Option<Automatic>,
            quiet: bool,
        },
        Misuse(String),
        Usage,
    }

    impl Seen {
        fn when_unreadable(&self) -> Seen {
            match self {
                Seen::Window { quiet, .. } => Seen::Unreadable {
                    automatic: None,
                    quiet: *quiet,
                },
                other => other.clone(),
            }
        }
    }

    const TRAILER_BYTES: usize = 48;

    const SECTIONS: [WindowSection; 3] = [
        WindowSection::Carried,
        WindowSection::Absent,
        WindowSection::Unreadable,
    ];

    const PLAIN: Seen = Seen::Window {
        automatic: None,
        predecessor: false,
        quiet: false,
        root_exempt: false,
        allow_root: false,
    };

    const CHECKED: Seen = Seen::Window {
        automatic: None,
        predecessor: false,
        quiet: true,
        root_exempt: true,
        allow_root: false,
    };

    const ROOT_ALLOWED: Seen = Seen::Window {
        automatic: None,
        predecessor: false,
        quiet: false,
        root_exempt: false,
        allow_root: true,
    };

    fn os(args: &[&str]) -> Vec<OsString> {
        args.iter().map(OsString::from).collect()
    }

    fn absolute(name: &str) -> PathBuf {
        let root = if cfg!(windows) { r"C:\" } else { "/" };
        Path::new(root).join("launcher").join(name)
    }

    fn another_process() -> String {
        (std::process::id() + 1).to_string()
    }

    fn handed(file: impl Into<OsString>, fd: &str, rest: &[&str]) -> Vec<OsString> {
        let mut args = vec![
            OsString::from(LAUNCHER_FILE_OPTION),
            file.into(),
            OsString::from(LAUNCHER_FD_OPTION),
            OsString::from(fd),
        ];
        args.extend(os(rest));
        args
    }

    fn refused_given(args: &[OsString]) -> String {
        let error = split_hand_off(args).expect_err("a malformed hand-off is refused");
        assert_eq!(error.rule(), "windowArgs");
        error.given.into()
    }

    fn seen(
        args: &[OsString],
        window: WindowSection,
        display: bool,
        root: bool,
        debug_build: bool,
    ) -> Seen {
        match route(args, window, display, root, debug_build) {
            EntryRoute::Headless(args) => Seen::Headless(args),
            EntryRoute::Window(route) => {
                assert_eq!(route.args, args);
                Seen::Window {
                    automatic: route.automatic,
                    predecessor: route.predecessor,
                    quiet: route.quiet,
                    root_exempt: route.root_exempt,
                    allow_root: route.allow_root,
                }
            }
            EntryRoute::Unreadable { automatic, quiet } => Seen::Unreadable { automatic, quiet },
            EntryRoute::Misuse(error) => {
                assert_eq!(error.rule(), "windowArgs");
                Seen::Misuse(error.given.into())
            }
            EntryRoute::Usage => Seen::Usage,
        }
    }

    fn every_start(args: &[OsString], window: WindowSection, expected: &Seen) {
        for display in [false, true] {
            for root in [false, true] {
                for debug_build in [false, true] {
                    assert_eq!(
                        &seen(args, window, display, root, debug_build),
                        expected,
                        "{args:?} {window:?} display={display} root={root} debug={debug_build}"
                    );
                }
            }
        }
    }

    #[test]
    fn the_names_the_entry_and_window_share() {
        assert_eq!(LAUNCHER_FILE_OPTION, "--launcher-file");
        assert_eq!(LAUNCHER_FD_OPTION, "--launcher-fd");
        assert_eq!(PROBE_OPTION, "--probe");
        assert_eq!(WINDOW_ARGV0, "gdl-launcher");
        assert_eq!(FIRST_HANDED_FD, 3);
    }

    #[test]
    fn a_hand_off_is_taken_from_the_exact_prefix() {
        let file = absolute("GauntletDarkLegacy-Launcher");
        let (hand_off, rest) =
            split_hand_off(&handed(&file, "4", &["game.iso", "--allow-root"])).unwrap();
        assert_eq!(
            hand_off,
            Some(EntryHandOff {
                launcher_file: file.clone(),
                fd: 4
            })
        );
        assert_eq!(rest, os(&["game.iso", "--allow-root"]));
        for (fd, expected) in [("3", 3), ("10", 10), ("2147483647", i32::MAX)] {
            let (hand_off, rest) = split_hand_off(&handed(&file, fd, &[])).unwrap();
            assert_eq!(hand_off.unwrap().fd, expected);
            assert!(rest.is_empty());
        }
        let after_update = handed(&file, "5", &["--after-update", "42"]);
        assert_eq!(
            split_hand_off(&after_update).unwrap().1,
            os(&["--after-update", "42"])
        );
    }

    #[test]
    fn arguments_without_the_prefix_pass_unchanged() {
        for args in [
            os(&[]),
            os(&["game.iso", "--allow-root"]),
            os(&["--check-window", "--diagnostic-log", "check.log"]),
            os(&["--launcher-file=/x", "--launcher-fd=4"]),
            os(&["--Launcher-File", "/x"]),
        ] {
            let (hand_off, rest) = split_hand_off(&args).unwrap();
            assert_eq!(hand_off, None, "{args:?}");
            assert_eq!(rest, args);
        }
    }

    #[test]
    fn each_malformed_prefix_is_refused() {
        let file = absolute("GauntletDarkLegacy-Launcher");
        let mut file_only = os(&[LAUNCHER_FILE_OPTION]);
        assert_eq!(refused_given(&file_only), LAUNCHER_FILE_OPTION);
        file_only.push(file.clone().into_os_string());
        assert_eq!(refused_given(&file_only), LAUNCHER_FILE_OPTION);
        let mut fd_missing = file_only.clone();
        fd_missing.push(LAUNCHER_FD_OPTION.into());
        assert_eq!(refused_given(&fd_missing), LAUNCHER_FD_OPTION);
        let mut other_option = file_only.clone();
        other_option.extend(os(&["--fd", "4"]));
        assert_eq!(refused_given(&other_option), "--fd");
        for relative in [
            "",
            "GauntletDarkLegacy-Launcher",
            "launcher/file",
            "--launcher-fd",
        ] {
            assert_eq!(refused_given(&handed(relative, "4", &[])), relative);
        }
        for fd in [
            "",
            "0",
            "1",
            "2",
            "-1",
            "+4",
            " 4",
            "4 ",
            "0x4",
            "4.0",
            "four",
            "2147483648",
            "99999999999999999999",
            "\u{0664}",
            LAUNCHER_FD_OPTION,
        ] {
            assert_eq!(refused_given(&handed(&file, fd, &[])), fd, "{fd:?}");
        }
    }

    #[test]
    fn the_options_are_refused_anywhere_but_the_prefix() {
        let file = absolute("GauntletDarkLegacy-Launcher");
        for (args, given) in [
            (os(&[LAUNCHER_FD_OPTION, "4"]), LAUNCHER_FD_OPTION),
            (
                os(&["game.iso", LAUNCHER_FILE_OPTION]),
                LAUNCHER_FILE_OPTION,
            ),
            (os(&["--directory", LAUNCHER_FD_OPTION]), LAUNCHER_FD_OPTION),
            (
                handed(&file, "4", &[LAUNCHER_FD_OPTION, "5"]),
                LAUNCHER_FD_OPTION,
            ),
            (
                handed(&file, "4", &["game.iso", LAUNCHER_FILE_OPTION]),
                LAUNCHER_FILE_OPTION,
            ),
        ] {
            assert_eq!(refused_given(&args), given, "{args:?}");
        }
        let mut late = os(&["game.iso"]);
        late.extend(handed(&file, "4", &[]));
        assert_eq!(refused_given(&late), LAUNCHER_FILE_OPTION);
    }

    #[cfg(unix)]
    #[test]
    fn a_path_that_is_not_unicode_is_taken() {
        use std::os::unix::ffi::OsStringExt;
        let file = OsString::from_vec(b"/home/player/Gauntlet \xff/launcher".to_vec());
        let (hand_off, rest) =
            split_hand_off(&handed(file.clone(), "7", &["--allow-root"])).unwrap();
        let hand_off = hand_off.unwrap();
        assert_eq!(hand_off.launcher_file.as_os_str(), file);
        assert_eq!(hand_off.fd, 7);
        assert_eq!(rest, os(&["--allow-root"]));
    }

    #[test]
    fn a_probe_is_exactly_one_argument() {
        assert!(is_probe(&os(&[PROBE_OPTION])));
        for args in [
            os(&[]),
            os(&[PROBE_OPTION, PROBE_OPTION]),
            os(&[PROBE_OPTION, "game.iso"]),
            os(&["game.iso", PROBE_OPTION]),
            os(&["--Probe"]),
            os(&["--probe="]),
            os(&["-probe"]),
        ] {
            assert!(!is_probe(&args), "{args:?}");
        }
    }

    #[test]
    fn a_display_is_a_variable_or_the_wayland_socket() {
        let no_socket =
            |path: &Path| -> bool { panic!("no socket is looked for: {}", path.display()) };
        let env = |pairs: &[(&str, &str)]| -> Vec<(OsString, OsString)> {
            pairs
                .iter()
                .map(|(name, value)| (OsString::from(name), OsString::from(value)))
                .collect()
        };
        assert!(!display_present(&[], no_socket));
        assert!(display_present(&env(&[("DISPLAY", ":0")]), no_socket));
        assert!(display_present(
            &env(&[("WAYLAND_DISPLAY", "wayland-1")]),
            no_socket
        ));
        assert!(!display_present(
            &env(&[("DISPLAY", ""), ("WAYLAND_DISPLAY", "")]),
            no_socket
        ));
        assert!(!display_present(
            &env(&[("display", ":0"), ("PATH", "/usr/bin")]),
            no_socket
        ));
        assert!(display_present(
            &env(&[("DISPLAY", ":0"), ("DISPLAY", "")]),
            no_socket
        ));
        assert!(!display_present(
            &env(&[("DISPLAY", ""), ("DISPLAY", ":1")]),
            no_socket
        ));
        assert!(!display_present(
            &env(&[("XDG_RUNTIME_DIR", "run/user/1000")]),
            no_socket
        ));
        assert!(!display_present(
            &env(&[("XDG_RUNTIME_DIR", "")]),
            no_socket
        ));

        let runtime = absolute("run");
        let runtime_env = vec![(
            OsString::from("XDG_RUNTIME_DIR"),
            runtime.clone().into_os_string(),
        )];
        let asked = RefCell::new(Vec::new());
        let socket = |present: bool| {
            let asked = &asked;
            move |path: &Path| {
                asked.borrow_mut().push(path.to_path_buf());
                present
            }
        };
        assert!(display_present(&runtime_env, socket(true)));
        assert!(!display_present(&runtime_env, socket(false)));
        assert_eq!(
            asked.into_inner(),
            vec![runtime.join("wayland-0"), runtime.join("wayland-0")]
        );
    }

    #[test]
    fn the_window_section_is_read_from_the_own_file() {
        let launcher_file = |names: &[&str]| {
            let mut file = tiny_elf();
            let sections: Vec<(&str, &[u8])> =
                names.iter().map(|name| (*name, &b"bytes"[..])).collect();
            append_sections(&mut file, &sections, 0);
            file
        };
        let sectioned = |names: &[&str]| Sections::find(Cursor::new(launcher_file(names)));
        assert_eq!(
            WindowSection::of(&sectioned(&[WINDOW_SECTION, RUNTIME_SECTION])),
            WindowSection::Carried
        );
        assert_eq!(
            WindowSection::of(&sectioned(&[RUNTIME_SECTION, WINDOW_SECTION])),
            WindowSection::Carried
        );
        assert_eq!(
            WindowSection::of(&sectioned(&[WINDOW_BUNDLE_SECTION, RUNTIME_SECTION])),
            WindowSection::Carried
        );
        assert_eq!(
            WindowSection::of(&sectioned(&[RUNTIME_SECTION])),
            WindowSection::Absent
        );
        assert_eq!(
            WindowSection::of(&Sections::find(Cursor::new(tiny_elf()))),
            WindowSection::Absent
        );
        let unreadable: Result<Option<Sections<Cursor<Vec<u8>>>>, SectionsError> =
            Err(SectionsError::NoSections);
        assert_eq!(WindowSection::of(&unreadable), WindowSection::Unreadable);
        let mut damaged = launcher_file(&[WINDOW_SECTION, RUNTIME_SECTION]);
        let table_end = damaged.len() - TRAILER_BYTES - 1;
        damaged[table_end] ^= 1;
        let damaged = Sections::find(Cursor::new(damaged));
        assert!(matches!(damaged, Err(SectionsError::TableHash)));
        assert_eq!(WindowSection::of(&damaged), WindowSection::Unreadable);
    }

    #[test]
    fn headless_modes_run_headless_with_or_without_allow_root() {
        for mode in [
            os(&["--version"]),
            os(&["--check-payload"]),
            os(&["--check-payload", "--payload", "runtime.zip"]),
            os(&["--inspect", "folder", "--json"]),
            os(&["--check-folder", "folder"]),
            os(&["--extract", "n64", "dump.z64", "--output", "out"]),
            os(&["--check-feed"]),
            os(&["--update", "folder", "--yes"]),
            os(&["--update", "folder", "--offline"]),
            os(&["--recover", "folder"]),
            os(&["--expansions", "folder", "--json"]),
            os(&["--expansion", "dreamcast", "folder", "remove", "--yes"]),
            os(&["--update"]),
            os(&["--version", "--json"]),
            os(&["--version", "game.iso"]),
        ] {
            let mut appended = mode.clone();
            appended.push(ALLOW_ROOT.into());
            let mut around = os(&[ALLOW_ROOT]);
            around.extend(mode.iter().cloned());
            around.push(ALLOW_ROOT.into());
            for args in [&mode, &appended, &around] {
                for window in SECTIONS {
                    every_start(args, window, &Seen::Headless(mode.clone()));
                }
            }
        }
    }

    #[test]
    fn after_update_opens_the_window_only_carried_with_a_display_and_not_root() {
        let pid = another_process();
        let args = os(&["--after-update", &pid]);
        let mut allowed = args.clone();
        allowed.push(ALLOW_ROOT.into());
        for window in SECTIONS {
            for display in [false, true] {
                for root in [false, true] {
                    let expected = if window == WindowSection::Carried && display && !root {
                        Seen::Window {
                            automatic: None,
                            predecessor: true,
                            quiet: false,
                            root_exempt: false,
                            allow_root: false,
                        }
                    } else {
                        Seen::Headless(args.clone())
                    };
                    for debug_build in [false, true] {
                        assert_eq!(seen(&args, window, display, root, debug_build), expected);
                        assert_eq!(
                            seen(&allowed, window, display, root, debug_build),
                            Seen::Headless(args.clone())
                        );
                    }
                }
            }
        }
    }

    #[test]
    fn handed_starts_need_the_window_section() {
        let pid = another_process();
        let number: u32 = pid.parse().unwrap();
        for (option, automatic) in [
            ("--after-launcher", None),
            ("--after-game", Some(Automatic::Game(number))),
            (
                "--play-after-update",
                Some(Automatic::PlayAfterUpdate(number)),
            ),
        ] {
            let args = os(&[option, &pid]);
            every_start(
                &args,
                WindowSection::Carried,
                &Seen::Window {
                    automatic,
                    predecessor: true,
                    quiet: automatic.is_some(),
                    root_exempt: false,
                    allow_root: false,
                },
            );
            every_start(
                &args,
                WindowSection::Unreadable,
                &Seen::Unreadable {
                    automatic,
                    quiet: automatic.is_some(),
                },
            );
            every_start(&args, WindowSection::Absent, &Seen::Usage);
        }
    }

    #[test]
    fn a_start_naming_this_process_is_no_handed_start() {
        let own = std::process::id().to_string();
        every_start(
            &os(&["--after-game", &own]),
            WindowSection::Carried,
            &Seen::Misuse("--after-game".into()),
        );
        every_start(
            &os(&["--after-update", &own]),
            WindowSection::Carried,
            &Seen::Headless(os(&["--after-update", &own])),
        );
    }

    #[test]
    fn plain_starts_are_read_as_the_window_reads_them() {
        let file = absolute("GauntletDarkLegacy-Launcher");
        let cases = [
            (os(&[]), PLAIN),
            (os(&["game.iso"]), PLAIN),
            (os(&[ALLOW_ROOT]), ROOT_ALLOWED),
            (os(&["--directory", "folder", ALLOW_ROOT]), ROOT_ALLOWED),
            (os(&["--check-window"]), CHECKED),
            (os(&["--check-window", "--diagnostic-log", "x"]), CHECKED),
            (
                os(&["--check-window", "game.iso"]),
                Seen::Misuse("game.iso".into()),
            ),
            (
                os(&["--check-window", ALLOW_ROOT]),
                Seen::Misuse(ALLOW_ROOT.into()),
            ),
            (os(&["--bogus"]), Seen::Misuse("--bogus".into())),
            (os(&[PROBE_OPTION]), Seen::Misuse(PROBE_OPTION.into())),
            (
                handed(&file, "4", &[]),
                Seen::Misuse(LAUNCHER_FILE_OPTION.into()),
            ),
        ];
        for (args, expected) in &cases {
            every_start(args, WindowSection::Carried, expected);
            every_start(args, WindowSection::Unreadable, &expected.when_unreadable());
            every_start(args, WindowSection::Absent, &Seen::Usage);
        }
        let shown = Seen::Unreadable {
            automatic: None,
            quiet: false,
        };
        let quiet = Seen::Unreadable {
            automatic: None,
            quiet: true,
        };
        for (args, expected) in [
            (os(&[]), &shown),
            (os(&["game.iso"]), &shown),
            (os(&[ALLOW_ROOT]), &shown),
            (os(&["--check-window"]), &quiet),
            (os(&["--check-window", "--diagnostic-log", "x"]), &quiet),
        ] {
            every_start(&args, WindowSection::Unreadable, expected);
        }
        for (args, given) in [
            (os(&["--bogus"]), "--bogus"),
            (os(&["--check-window", "game.iso"]), "game.iso"),
            (os(&["--check-window", ALLOW_ROOT]), ALLOW_ROOT),
            (os(&[PROBE_OPTION]), PROBE_OPTION),
            (handed(&file, "4", &[]), LAUNCHER_FILE_OPTION),
        ] {
            every_start(
                &args,
                WindowSection::Unreadable,
                &Seen::Misuse(given.into()),
            );
        }
    }

    #[test]
    fn the_debug_runs_are_quiet_in_a_debug_build_and_misuse_in_a_release() {
        let listed = Seen::Window {
            automatic: None,
            predecessor: false,
            quiet: true,
            root_exempt: false,
            allow_root: false,
        };
        for (args, debug, release) in [
            (os(&["--list-states"]), listed, "--list-states"),
            (os(&["--preview", "s"]), CHECKED, "--preview"),
            (
                os(&["--preview", "s", "--measure", "3"]),
                CHECKED,
                "--preview",
            ),
            (
                os(&["--measure", "3", "--preview", "s"]),
                CHECKED,
                "--measure",
            ),
        ] {
            for display in [false, true] {
                for root in [false, true] {
                    assert_eq!(
                        seen(&args, WindowSection::Carried, display, root, true),
                        debug,
                        "{args:?}"
                    );
                    assert_eq!(
                        seen(&args, WindowSection::Unreadable, display, root, true),
                        Seen::Unreadable {
                            automatic: None,
                            quiet: true
                        },
                        "{args:?}"
                    );
                    for window in [WindowSection::Carried, WindowSection::Unreadable] {
                        assert_eq!(
                            seen(&args, window, display, root, false),
                            Seen::Misuse(release.into()),
                            "{args:?} {window:?}"
                        );
                    }
                }
            }
        }
        for window in [WindowSection::Carried, WindowSection::Unreadable] {
            assert_eq!(
                seen(&os(&["--measure", "3"]), window, true, false, true),
                Seen::Misuse("--measure".into())
            );
        }
    }
}
