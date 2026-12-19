mod bundle;
mod recorded;

use std::ffi::OsStr;
use std::fs;
use std::io;
use std::panic;
use std::path::{Path, PathBuf};

use gdl_install::Linger;
use gdl_install::Previous;
use gdl_install::window_copy::{
    CopyError, CopyEvent, PlaceKind, Placement, ProbeStatus, SkipReason,
};
use gdl_native::{NativeAnswer, Presentation};
use gdl_session::entry_log::parse;
use gdl_session::headless::{Build, OwnFile};

use crate::entry::{EXIT_PANICKED, EntrySystem, error_text, window_argv};
use crate::entry_native::{Native, without_deleted_suffix};

use recorded::{
    COPY_HEX, FOLDER, HOME, KERNEL, LAUNCHER, PANIC_TEXT, PLACE_MS, PLAYED, PROBE_MS, Placed,
    Point, Recorded, UBUNTU, USER, VERSION, cache_copy, cache_folder, carried, file_line, memfd,
    os, os_error, panic_messages, refused_rule, run, runtime_folder, start, unreadable, written,
};

const ROOT: u32 = 0;
const GAME: u32 = 4242;
const FEDORA: &str = "NAME=\"Fedora Linux\"\nID=fedora\n";
const WEBKIT_LINE: &str = "/proc/self/fd/5: error while loading shared libraries: \
                           libwebkit2gtk-4.1.so.0: cannot open shared object file: No such \
                           file or directory";
const GDK_LINE: &str = "/proc/self/fd/5: error while loading shared libraries: libgdk-3.so.0: \
                        cannot open shared object file: No such file or directory";
const GLIBC_LINE: &str = "/proc/self/fd/5: /lib/x86_64-linux-gnu/libc.so.6: version \
                          `GLIBC_2.39' not found (required by /proc/self/fd/5)";
const DBUS_LINE: &str = "/proc/self/fd/5: /lib/x86_64-linux-gnu/libdbus-1.so.3: version \
                         `LIBDBUS_1_3' not found (required by /proc/self/fd/5)";
const SYMBOL_LINE: &str = "/proc/self/fd/5: symbol lookup error: /proc/self/fd/5: undefined \
                           symbol: webkit_web_view_new";

#[test]
fn every_route_reaches_its_handler() {
    let (code, system) = run(Recorded::new(), Ok(None), &[]);
    assert_eq!((code, system.usage), (2, 1));
    assert!(system.lines.is_empty() && system.opened.is_none());
    let headless: [(OwnFile, &[&str], &[&str]); 5] = [
        (carried(), &["--version"], &["--version"]),
        (carried(), &["--allow-root", "--version"], &["--version"]),
        (
            carried(),
            &["--update", "/x", "--yes"],
            &["--update", "/x", "--yes"],
        ),
        (unreadable(), &["--check-payload"], &["--check-payload"]),
        (Ok(None), &["--after-update", "5"], &["--after-update", "5"]),
    ];
    for (own, args, given) in headless {
        let (code, system) = run(Recorded::new(), own, args);
        assert_eq!(code, 0, "{args:?}");
        assert_eq!(system.headless, [os(given)], "{args:?}");
        assert!(
            system.lines.is_empty() && system.shown.is_empty(),
            "{args:?}"
        );
        assert!(system.hooked, "{args:?}");
    }
    let misused: [(OwnFile, &[&str], &str); 3] = [
        (carried(), &["--bogus"], "--bogus"),
        (carried(), &["--check-window", "game.iso"], "game.iso"),
        (unreadable(), &["--bogus"], "--bogus"),
    ];
    for (own, args, given) in misused {
        let (code, system) = run(Recorded::new(), own, args);
        assert_eq!(code, 2, "{args:?}");
        assert_eq!(
            system.output,
            [format!(
                "start refused: windowArgs: the window does not take {given}"
            )]
        );
        assert!(
            system.lines.is_empty() && system.opened.is_none(),
            "{args:?}"
        );
        assert!(
            system.shown.is_empty() && system.places.is_empty(),
            "{args:?}"
        );
    }
}

#[test]
fn a_plain_start_places_probes_and_execs_the_window_by_its_descriptor() {
    let (code, system) = start(Recorded::new(), &["game.iso"]);
    assert_eq!(code, 1);
    let copy = cache_copy().display().to_string();
    assert_eq!(
        system.events(),
        [
            format!("start version={VERSION} kernel={KERNEL} memfdNoexec=unreadable"),
            file_line(),
            "route automatic=none quiet=no".to_owned(),
            format!("copy written path={copy} ms={PLACE_MS}"),
            format!("probe exit=0 ms={PROBE_MS} stderr=\"\""),
            format!("exec copy={copy}"),
            "exec failed error=ENOEXEC".to_owned(),
            "refused rule=execFailed".to_owned(),
            "dialog tool=zenity answer=close".to_owned(),
        ]
    );
    let state = Path::new(HOME).join(".local").join("state");
    assert_eq!(system.opened, Some((state, USER)));
    let places: Vec<PlaceKind> = system.places[0].iter().map(|place| place.kind).collect();
    assert_eq!(places, [PlaceKind::Cache, PlaceKind::Runtime]);
    let (argv, given) = &system.execs[0];
    assert_eq!(
        *argv,
        os(&[
            "gdl-launcher",
            "--launcher-file",
            LAUNCHER,
            "--launcher-fd",
            "7",
            "game.iso"
        ])
    );
    let names: Vec<&OsStr> = given.iter().map(|(name, _)| name.as_os_str()).collect();
    assert_eq!(
        names,
        ["HOME", "USER", "DISPLAY", "XDG_RUNTIME_DIR", "LANG"]
    );
    assert_eq!(system.probed, [(false, given.clone())]);
    let (message, presentation, display) = &system.shown[0];
    assert_eq!((*presentation, *display), (Presentation::Shown, true));
    assert_eq!(message.rule, "execFailed");
    assert_eq!(
        message.details.as_deref().unwrap(),
        "rule=execFailed\nerror=Exec format error (os error 8)\n\
         launcher=~/Games/Gauntlet Dark Legacy/GauntletDarkLegacy-Launcher\n\
         log=~/.local/state/io.github.sabishii-bit.gdl-launcher/logs/entry.log"
    );
    assert!(!message.play && system.readable_asked == 1);
}

#[test]
fn the_window_argv_puts_the_hand_off_before_the_original_arguments() {
    assert_eq!(
        window_argv(Path::new("/a b/launcher"), 3, &os(&["--after-update", "9"])),
        os(&[
            "gdl-launcher",
            "--launcher-file",
            "/a b/launcher",
            "--launcher-fd",
            "3",
            "--after-update",
            "9"
        ])
    );
}

#[test]
fn root_is_refused_unless_allowed_or_exempt() {
    let mut system = Recorded::new();
    system.euid = ROOT;
    system.readable = true;
    system.answer = Some(NativeAnswer::Play);
    let (code, system) = start(system, &[]);
    assert_eq!(code, 1);
    assert_eq!(refused_rule(&system).as_deref(), Some("root"));
    assert!(system.places.is_empty() && system.execs.is_empty());
    assert!(!system.refused().unwrap().play && system.plays.is_empty());
    assert_eq!(system.readable_asked, 0);
    for (args, presentation) in [
        (&["--allow-root"][..], Presentation::Shown),
        (&["--check-window"][..], Presentation::Quiet),
        (&["--preview", "installed"][..], Presentation::Quiet),
    ] {
        let mut system = Recorded::new();
        system.euid = ROOT;
        let (code, system) = start(system, args);
        assert_eq!(code, 1, "{args:?}");
        assert_eq!(system.execs.len(), 1, "{args:?}");
        assert_eq!(system.shown[0].1, presentation, "{args:?}");
    }
}

#[test]
fn an_after_update_start_goes_to_the_window_with_a_display_and_not_as_root() {
    let (_, system) = start(Recorded::new(), &["--after-update", "5"]);
    assert!(system.headless.is_empty());
    assert_eq!(system.execs[0].0[5..], os(&["--after-update", "5"]));
    let mut root = Recorded::new();
    root.euid = ROOT;
    let (code, system) = start(root, &["--after-update", "5"]);
    assert_eq!(
        (code, system.headless.clone()),
        (0, vec![os(&["--after-update", "5"])])
    );
    assert!(system.execs.is_empty() && system.lines.is_empty());
}

#[test]
fn without_a_display_the_refusal_is_the_terminal_s_alone() {
    let mut system = Recorded::new();
    system.env.retain(|(name, _)| name != "DISPLAY");
    system.readable = true;
    let (code, system) = start(system, &[]);
    assert_eq!(code, 1);
    assert_eq!(refused_rule(&system).as_deref(), Some("noDisplay"));
    assert!(system.places.is_empty());
    assert_eq!(system.shown[0].1, Presentation::Shown);
    assert!(!system.shown[0].2);
    assert!(!system.shown[0].0.play && system.readable_asked == 0);
    assert!(
        system
            .events()
            .contains(&"dialog tool=none answer=close".to_owned())
    );
    let mut wayland = Recorded::new();
    wayland.env.retain(|(name, _)| name != "DISPLAY");
    wayland.wayland = true;
    let (_, wayland) = start(wayland, &[]);
    assert_eq!(wayland.execs.len(), 1);
}

#[test]
fn each_placement_and_copy_event_is_logged() {
    let copy = cache_copy();
    let shown = copy.display();
    let cases = [
        (
            Placement::Reused(copy.clone()),
            format!("copy reused path={shown} ms=12"),
        ),
        (
            Placement::Replaced(copy.clone()),
            format!("copy replaced path={shown} ms=12"),
        ),
        (
            Placement::Memfd {
                exec_flag_refused: false,
            },
            "memfd exec=flag ms=12".to_owned(),
        ),
        (
            Placement::Memfd {
                exec_flag_refused: true,
            },
            "memfd exec=retried ms=12".to_owned(),
        ),
    ];
    for (placement, line) in cases {
        let events = vec![
            CopyEvent::Skipped {
                folder: cache_folder(),
                why: SkipReason::Writable,
            },
            CopyEvent::Skipped {
                folder: runtime_folder(),
                why: SkipReason::Io(os_error(libc::EIO)),
            },
            CopyEvent::Pruned(cache_folder().join("0".repeat(64))),
        ];
        let system = Recorded::new().placing(Placed::Window {
            placement,
            place: None,
            events,
        });
        let (_, system) = start(system, &[]);
        let events = system.events();
        let at = events.iter().position(|event| *event == line).unwrap();
        assert_eq!(
            events[at - 3..at],
            [
                format!("skip place={} why=writable", cache_folder().display()),
                format!("skip place={} why=io error=EIO", runtime_folder().display()),
                format!(
                    "pruned path={}/{}",
                    cache_folder().display(),
                    "0".repeat(64)
                ),
            ]
        );
    }
}

#[test]
fn each_copy_error_is_its_refusal() {
    let damaged = CopyError::WindowDamaged {
        expected: gdl_media::Sha256Digest([1; 32]),
        found: gdl_media::Sha256Digest([2; 32]),
    };
    let cases = [
        (
            CopyError::NoRunnablePlace(os_error(libc::ENOSPC)),
            "noRunnablePlace",
        ),
        (CopyError::NoSpace(os_error(libc::ENOSPC)), "noSpace"),
        (damaged, "windowDamaged"),
        (
            CopyError::LauncherUnreadable(os_error(libc::EIO)),
            "launcherUnreadable",
        ),
        (CopyError::NoWindowSection, "launcherUnreadable"),
    ];
    for (error, rule) in cases {
        let (code, system) = start(Recorded::new().placing(Placed::Failed(error)), &[]);
        assert_eq!(code, 1);
        assert_eq!(refused_rule(&system).as_deref(), Some(rule));
        assert!(system.probed.is_empty() && system.execs.is_empty());
        assert!(
            system
                .refused()
                .unwrap()
                .details
                .as_ref()
                .unwrap()
                .contains("\nerror=")
        );
    }
}

#[test]
fn an_unreadable_launcher_file_refuses_a_plain_start_and_plays_an_automatic_one() {
    let (code, system) = run(Recorded::new(), unreadable(), &[]);
    assert_eq!(code, 1);
    let events = system.events();
    assert!(events[1].starts_with(&format!("file unreadable path=\"{LAUNCHER}\" error=")));
    assert_eq!(refused_rule(&system).as_deref(), Some("launcherUnreadable"));
    assert_eq!(system.shown[0].1, Presentation::Shown);
    assert!(system.places.is_empty());
    let (code, system) = run(Recorded::new(), unreadable(), &["--after-game", "4242"]);
    assert_eq!(code, 0);
    assert!(system.shown.is_empty());
    assert_eq!(system.plays, [PathBuf::from(FOLDER)]);
    assert_eq!(system.waits, [format!("game {GAME}")]);
    assert_eq!(
        system.events()[2..],
        [
            "route automatic=game quiet=yes".to_owned(),
            "refused rule=launcherUnreadable".to_owned(),
            "automatic plays".to_owned(),
            format!("play game={PLAYED}"),
        ]
    );
}

#[test]
fn a_launcher_path_that_cannot_be_read_refuses_and_loses_an_automatic_start() {
    let mut system = Recorded::new();
    system.launcher = None;
    system.readable = true;
    let (code, system) = start(system, &[]);
    assert_eq!(code, 1);
    assert_eq!(system.events()[1], "file unreadable error=ENOENT");
    assert_eq!(refused_rule(&system).as_deref(), Some("launcherUnreadable"));
    assert!(!system.refused().unwrap().play && system.readable_asked == 0);
    let mut automatic = Recorded::new();
    automatic.launcher = None;
    let (code, system) = start(automatic, &["--play-after-update", "77"]);
    assert_eq!(code, 1);
    assert!(system.plays.is_empty() && system.waits.is_empty());
    assert_eq!(
        system.events()[system.lines.len() - 2..],
        ["automatic plays", "automatic lost"]
    );
}

#[test]
fn a_disk_place_that_cannot_run_falls_through_to_the_next_and_then_the_memfd() {
    let system = Recorded::new()
        .placing(written(cache_copy(), 0))
        .placing(written(runtime_folder().join(COPY_HEX), 0))
        .placing(memfd())
        .probing(ProbeStatus::NotStarted(os_error(libc::EACCES)), "")
        .probing(ProbeStatus::NotStarted(os_error(libc::ENOEXEC)), "");
    let (_, system) = start(system, &[]);
    let kinds: Vec<Vec<PlaceKind>> = system
        .places
        .iter()
        .map(|places| places.iter().map(|place| place.kind).collect())
        .collect();
    assert_eq!(
        kinds,
        [
            vec![PlaceKind::Cache, PlaceKind::Runtime],
            vec![PlaceKind::Runtime],
            vec![]
        ]
    );
    let events = system.events();
    for skipped in [
        format!(
            "skip place={} why=notRunnable error=EACCES",
            cache_folder().display()
        ),
        format!(
            "skip place={} why=notRunnable error=ENOEXEC",
            runtime_folder().display()
        ),
        "exec copy=memfd".to_owned(),
    ] {
        assert!(events.contains(&skipped), "{skipped}: {events:#?}");
    }
    assert!(events.contains(&format!(
        "probe exit=notStarted ms={PROBE_MS} stderr=\"\" error=EACCES"
    )));
    for (placed, error) in [
        (memfd(), libc::EACCES),
        (written(cache_copy(), 0), libc::ENOENT),
    ] {
        let system = Recorded::new()
            .placing(placed)
            .probing(ProbeStatus::NotStarted(os_error(error)), "");
        let (code, system) = start(system, &[]);
        assert_eq!(code, 1);
        assert_eq!(system.places.len(), 1);
        assert_eq!(refused_rule(&system).as_deref(), Some("noRunnablePlace"));
        let details = system.refused().unwrap().details.clone().unwrap();
        assert!(details.contains(&format!("error={}", error_text(&os_error(error)))));
    }
}

#[test]
fn each_probe_outcome_is_classified_by_the_loader_s_text() {
    let webkit = "refused rule=webkitMissing package=libwebkit2gtk-4.1-0";
    let cases: [(ProbeStatus, &str, &str, &str); 8] = [
        (
            ProbeStatus::TimedOut,
            "",
            UBUNTU,
            "refused rule=probeTimedOut",
        ),
        (ProbeStatus::Exited(127), WEBKIT_LINE, UBUNTU, webkit),
        (
            ProbeStatus::Exited(127),
            WEBKIT_LINE,
            FEDORA,
            "refused rule=webkitMissing",
        ),
        (
            ProbeStatus::Exited(127),
            GDK_LINE,
            UBUNTU,
            "refused rule=libraryMissing library=libgdk-3.so.0",
        ),
        (
            ProbeStatus::Exited(1),
            GLIBC_LINE,
            UBUNTU,
            "refused rule=systemTooOld minimum=2.39",
        ),
        (
            ProbeStatus::Exited(1),
            DBUS_LINE,
            UBUNTU,
            "refused rule=libraryTooOld library=libdbus-1.so.3",
        ),
        (
            ProbeStatus::Exited(127),
            SYMBOL_LINE,
            UBUNTU,
            "refused rule=webkitTooOld package=libwebkit2gtk-4.1-0",
        ),
        (
            ProbeStatus::Signalled(11),
            "",
            UBUNTU,
            "refused rule=unknownLoader",
        ),
    ];
    for (status, stderr, os_release, refused) in cases {
        let timed_out = matches!(status, ProbeStatus::TimedOut);
        let exit = match &status {
            ProbeStatus::Exited(code) => code.to_string(),
            ProbeStatus::Signalled(signal) => format!("signal:{signal}"),
            _ => "timeout".to_owned(),
        };
        let mut system = Recorded::new().probing(status, stderr);
        system.os_release = os_release;
        let (code, system) = start(system, &[]);
        assert_eq!(code, 1, "{refused}");
        let events = system.events();
        assert!(
            events.contains(&refused.to_owned()),
            "{refused}: {events:#?}"
        );
        assert!(system.execs.is_empty(), "{refused}");
        let traces: Vec<bool> = system.probed.iter().map(|(trace, _)| *trace).collect();
        let details = system.refused().unwrap().details.clone().unwrap();
        if timed_out {
            assert_eq!(traces, [false]);
            continue;
        }
        assert_eq!(traces, [false, true], "{refused}");
        assert!(
            events
                .iter()
                .any(|event| event.starts_with("trace missing="))
        );
        assert!(details.contains(&format!("\nexit={exit}\n")), "{details}");
        assert!(details.contains(&format!("\nloader={stderr}")), "{details}");
    }
    let traced = "\tlibgdk-3.so.0 => not found\n\tlibwebkit2gtk-4.1.so.0 => not found\n";
    let mut system = Recorded::new().probing(ProbeStatus::Exited(127), GDK_LINE);
    system.trace = traced;
    let (_, system) = start(system, &[]);
    assert!(
        system
            .events()
            .contains(&"trace missing=libgdk-3.so.0,libwebkit2gtk-4.1.so.0".to_owned())
    );
    assert_eq!(refused_rule(&system).as_deref(), Some("webkitMissing"));
}

#[test]
fn play_is_offered_for_a_readable_installation_and_played_only_on_play() {
    let cases = [
        (false, Some(NativeAnswer::Play), false, 0),
        (true, Some(NativeAnswer::Close), true, 0),
        (true, Some(NativeAnswer::Play), true, 1),
        (true, None, true, 0),
    ];
    for (readable, answer, offered, plays) in cases {
        let mut system = Recorded::new().probing(ProbeStatus::TimedOut, "");
        system.readable = readable;
        system.answer = answer;
        let (code, system) = start(system, &[]);
        assert_eq!(code, 1);
        assert_eq!(
            system.refused().unwrap().play,
            offered,
            "{readable} {answer:?}"
        );
        assert_eq!(system.plays.len(), plays, "{readable} {answer:?}");
        if plays == 1 {
            assert_eq!(system.plays, [PathBuf::from(FOLDER)]);
            assert_eq!(
                system.events()[system.lines.len() - 2..],
                [
                    "dialog tool=zenity answer=play".to_owned(),
                    format!("play game={PLAYED}")
                ]
            );
        }
    }
    let mut failing = Recorded::new().probing(ProbeStatus::TimedOut, "");
    failing.readable = true;
    failing.answer = Some(NativeAnswer::Play);
    failing.played = Err("no game".to_owned());
    let (_, failing) = start(failing, &[]);
    assert_eq!(
        failing.events().last().unwrap(),
        "play failed error=\"no game\""
    );
    let mut none = Recorded::new().probing(ProbeStatus::TimedOut, "");
    none.answer = None;
    let (_, none) = start(none, &[]);
    assert_eq!(
        none.events().last().unwrap(),
        "dialog tool=none answer=close failed=zenity:255,xmessage:missing"
    );
}

#[test]
fn quiet_runs_show_the_terminal_only_and_automatic_runs_show_nothing() {
    let mut system = Recorded::new().probing(ProbeStatus::TimedOut, "");
    system.readable = true;
    let (code, system) = start(system, &["--check-window"]);
    assert_eq!(code, 1);
    assert_eq!(system.shown.len(), 1);
    assert_eq!(system.shown[0].1, Presentation::Quiet);
    assert!(!system.shown[0].0.play && system.readable_asked == 0);
    assert!(
        system
            .events()
            .contains(&"route automatic=none quiet=yes".to_owned())
    );
    let (_, system) = start(
        Recorded::new().probing(ProbeStatus::TimedOut, ""),
        &["--after-game", "4242"],
    );
    assert!(system.shown.is_empty());
}

#[test]
fn an_automatic_refusal_plays_after_the_game_or_the_old_launcher() {
    let refused = |args: &[&str], change: fn(&mut Recorded)| {
        let mut system = Recorded::new().probing(ProbeStatus::TimedOut, "");
        change(&mut system);
        start(system, args)
    };
    let waited = format!("wait game {GAME}");
    let play = "play".to_owned();
    let (code, system) = refused(&["--after-game", "4242"], |_| {});
    assert_eq!(code, 0);
    assert_eq!(
        (system.waits.clone(), system.outlasted),
        (vec![format!("game {GAME}")], 0)
    );
    assert_eq!(system.plays, [PathBuf::from(FOLDER)]);
    assert_eq!(system.calls, [waited.clone(), play.clone()]);
    for (code, system) in [
        refused(&["--after-game", "4242"], |system| system.game = None),
        refused(&["--after-game", "4242"], |system| {
            system.game = Some(Previous::Unknown);
        }),
    ] {
        assert_eq!((code, system.outlasted, system.plays.len()), (0, 1, 1));
        assert_eq!(
            system.calls,
            [waited.clone(), "outlast".to_owned(), play.clone()]
        );
    }
    let (code, system) = refused(&["--after-game", "4242"], |system| {
        system.game = Some(Previous::Lingering(Linger::NotALauncher));
    });
    assert_eq!((code, system.plays.len()), (0, 0));
    assert_eq!(system.calls, [waited]);
    let (code, system) = refused(&["--play-after-update", "77"], |_| {});
    assert_eq!(code, 0);
    assert_eq!(system.waits, [format!("previous 77 {FOLDER}")]);
    assert_eq!(system.plays.len(), 1);
    assert_eq!(system.calls, [format!("previous 77 {FOLDER}"), play]);
    let (code, system) = refused(&["--after-game", "4242"], |system| {
        system.played = Err("refused".to_owned());
    });
    assert_eq!((code, system.plays.len()), (1, 1));
    assert!(system.shown.is_empty());
}

#[test]
fn a_panic_in_a_plain_start_shows_one_panic_message() {
    for point in [Point::PlaceWindow, Point::Probe, Point::Show] {
        let system = Recorded::new()
            .probing(ProbeStatus::TimedOut, "")
            .panicking(point);
        let (code, system) = start(system, &[]);
        assert_eq!(code, EXIT_PANICKED, "{point:?}");
        assert_eq!(panic_messages(&system), 1, "{point:?}");
        let (message, presentation, display) = system.shown.last().unwrap();
        assert_eq!((*presentation, *display), (Presentation::Shown, true));
        assert!(PANIC_TEXT.contains(HOME));
        assert_eq!(
            message.details.as_deref(),
            Some("panicked at ~/src: scripted")
        );
        assert!(
            system.execs.is_empty() && system.plays.is_empty(),
            "{point:?}"
        );
    }
    let (code, system) = start(
        Recorded::new().panicking(Point::PlaceWindow),
        &["--check-window"],
    );
    assert_eq!(code, EXIT_PANICKED);
    assert!(system.shown.is_empty());
}

#[test]
fn a_panic_in_an_automatic_start_plays_exactly_once() {
    let cases = [
        (&["--after-game", "4242"][..], Point::PlaceWindow, 0),
        (&["--after-game", "4242"][..], Point::Probe, 0),
        (&["--play-after-update", "77"][..], Point::PlaceWindow, 0),
        (&["--play-after-update", "77"][..], Point::Probe, 0),
        (&["--after-game", "4242"][..], Point::Play, 1),
        (&["--play-after-update", "77"][..], Point::Play, 1),
        (&["--after-game", "4242"][..], Point::PlayNote, 0),
        (&["--play-after-update", "77"][..], Point::PlayNote, 0),
    ];
    for (args, point, exit) in cases {
        let system = Recorded::new()
            .probing(ProbeStatus::TimedOut, "")
            .panicking(point);
        let (code, system) = start(system, args);
        assert_eq!(code, exit, "{args:?} {point:?}");
        assert_eq!(system.plays, [PathBuf::from(FOLDER)], "{args:?} {point:?}");
        assert!(system.shown.is_empty(), "{args:?} {point:?}");
        let waited = if args[0] == "--after-game" {
            format!("wait game {GAME}")
        } else {
            format!("previous 77 {FOLDER}")
        };
        assert_eq!(
            system.calls,
            [waited, "play".to_owned()],
            "{args:?} {point:?}"
        );
    }
}

#[test]
fn a_root_refusal_answered_with_play_starts_nothing() {
    let mut system = Recorded::new();
    system.euid = ROOT;
    system.readable = true;
    system.answer = Some(NativeAnswer::Play);
    let (_, system) = start(system, &["game.iso"]);
    assert_eq!(
        system.events().last().unwrap(),
        "dialog tool=zenity answer=play"
    );
    assert!(system.plays.is_empty());
}

#[test]
fn root_is_offered_play_only_with_allow_root() {
    let as_root = |probe: Option<ProbeStatus>| {
        let mut system = Recorded::new();
        if let Some(status) = probe {
            system = system.probing(status, "");
        }
        system.euid = ROOT;
        system.readable = true;
        system.answer = Some(NativeAnswer::Play);
        system
    };
    let (code, system) = run(as_root(None), unreadable(), &[]);
    assert_eq!(code, 1);
    assert_eq!(refused_rule(&system).as_deref(), Some("launcherUnreadable"));
    assert!(!system.refused().unwrap().play);
    assert!(system.plays.is_empty() && system.readable_asked == 0);
    let (_, system) = run(as_root(None), unreadable(), &["--allow-root"]);
    assert!(!system.refused().unwrap().play && system.plays.is_empty());
    let (_, system) = start(as_root(Some(ProbeStatus::TimedOut)), &["--allow-root"]);
    assert_eq!(refused_rule(&system).as_deref(), Some("probeTimedOut"));
    assert!(system.refused().unwrap().play);
    assert_eq!(system.plays, [PathBuf::from(FOLDER)]);
}

#[test]
fn the_file_is_checked_before_root_and_root_before_the_display() {
    let mut system = Recorded::new();
    system.euid = ROOT;
    system.env.retain(|(name, _)| name != "DISPLAY");
    system.wayland = false;
    let (code, system) = start(system, &[]);
    assert_eq!(code, 1);
    assert_eq!(refused_rule(&system).as_deref(), Some("root"));
    assert!(!system.shown[0].2 && system.places.is_empty());
    let mut system = Recorded::new();
    system.euid = ROOT;
    let (_, system) = run(system, unreadable(), &[]);
    assert_eq!(refused_rule(&system).as_deref(), Some("launcherUnreadable"));
    let mut system = Recorded::new();
    system.env.retain(|(name, _)| name != "DISPLAY");
    let (_, system) = run(system, unreadable(), &[]);
    assert_eq!(refused_rule(&system).as_deref(), Some("launcherUnreadable"));
    assert!(system.places.is_empty());
}

#[test]
fn the_panic_hook_logs_the_panic_and_keeps_its_text_for_the_message() {
    let state = tempfile::tempdir().unwrap();
    let mut native = Native::new(Build {
        version: VERSION,
        features: &[],
    });
    let euid = native.euid();
    let log = native.open_log(state.path(), euid).unwrap();
    let previous = panic::take_hook();
    native.panic_hook();
    let caught = panic::catch_unwind(|| panic!("scripted at /home/player/src"));
    drop(panic::take_hook());
    panic::set_hook(previous);
    assert!(caught.is_err());
    let text = native.last_panic().unwrap();
    assert!(text.contains("scripted at /home/player/src"), "{text}");
    assert_eq!(native.last_panic(), None);
    let written = fs::read_to_string(&log).unwrap();
    let logged: Vec<String> = written
        .lines()
        .filter_map(parse)
        .filter(|(_, name, _)| name == "panic")
        .filter_map(|(_, _, fields)| {
            fields
                .into_iter()
                .find_map(|(key, value)| (key == "text").then_some(value))
        })
        .collect();
    assert_eq!(logged, [text], "{written}");
}

#[test]
fn the_installation_place_comes_first_when_the_file_is_the_installation_s_copy() {
    let mut system = Recorded::new();
    system.installation = Some(PathBuf::from(FOLDER));
    let (_, system) = start(system, &[]);
    let places: Vec<PlaceKind> = system.places[0].iter().map(|place| place.kind).collect();
    assert_eq!(
        places,
        [
            PlaceKind::Installation,
            PlaceKind::Cache,
            PlaceKind::Runtime
        ]
    );
    assert_eq!(
        system.places[0][0].folder(),
        Path::new(FOLDER).join(".gdl-launcher").join("bin")
    );
}

#[test]
fn errors_are_named_by_their_errno() {
    assert_eq!(error_text(&os_error(libc::EACCES)), "EACCES");
    assert_eq!(error_text(&os_error(libc::ETXTBSY)), "ETXTBSY");
    assert_eq!(error_text(&os_error(4095)), "errno:4095");
    assert_eq!(error_text(&io::Error::other("changed")), "changed");
}

#[test]
fn a_removed_launcher_file_is_named_by_its_path() {
    assert_eq!(
        without_deleted_suffix(OsStr::new("/opt/gdl/launcher (deleted)")),
        OsStr::new("/opt/gdl/launcher")
    );
    assert_eq!(
        without_deleted_suffix(OsStr::new("/memfd:gdl-launcher")),
        OsStr::new("/memfd:gdl-launcher")
    );
}
