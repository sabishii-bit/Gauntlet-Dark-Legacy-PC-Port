use gdl_fixtures::{InstallFixture, RuntimeFiles};

use super::*;

const HOOK_CHILD: &str = "GDL_TEST_WINDOW_PANIC_HOOK";
const HOOK_TEST: &str = "the_native_panic_hook_keeps_the_panic_text_for_the_message";
const HOOK_PANIC: &str = "synthetic window hook panic";
const PLAYER: &str = "player";

fn refused_plain_starts() -> [(&'static str, Refuse); 6] {
    [
        ("elevated.refused", |system| {
            system.privilege = Ok(Privilege::Windows(TokenKind::Full));
        }),
        ("root.refused", |system| {
            system.privilege = Ok(Privilege::Unix { effective_uid: 0 });
        }),
        ("system.unsupported", |system| {
            system.host = Err(Unsupported {
                native_machine: 0xaa64,
            });
        }),
        ("webview.missing", |system| {
            system.engine = Err("synthetic loader error".into());
        }),
        ("webview.tooOld", |system| {
            system.engine = Ok("145.0.3800.46".into());
        }),
        ("window.failedToStart", |system| system.window_error = true),
    ]
}

fn words(key: &str) -> String {
    gdl_native::Words::embedded().text(key).to_owned()
}

#[test]
fn each_refusal_of_a_plain_start_shows_one_message() {
    for installed in [false, true] {
        for (code, refuse) in refused_plain_starts() {
            let mut system = Recorded::new(&[]);
            system.installation = installed.then(|| PathBuf::from(INSTALLATION));
            refuse(&mut system);
            assert_eq!(shown_dispatch(&mut system), headless::EXIT_REFUSED);
            assert!(system.shown_start, "{code}");
            assert_eq!(system.messages.len(), 1, "{code}");
            let (message, environment) = &system.messages[0];
            assert_eq!(environment, &system.environment);
            assert_eq!(message.title, words(&format!("error.{code}.title")));
            assert_eq!(message.body, words(&format!("error.{code}.body")));
            let links: Vec<&str> = message.links.iter().map(|(id, _)| *id).collect();
            let webview: &[&str] = if code.starts_with("webview.") {
                &["webview2", "webview2Standalone"]
            } else {
                &[]
            };
            assert_eq!(links, webview, "{code}");
            let privilege = code.ends_with(".refused");
            assert_eq!(message.play, installed && !privilege, "{code}");
            let details = message.details.as_deref().unwrap();
            assert!(details.contains(&format!("\ncode={code}\n")), "{details}");
            assert_eq!(system.logs.len(), 1, "{code}: {:?}", system.logs);
            assert!(system.played.is_empty());
            assert!(!system.steps.contains(&"window") || code == "window.failedToStart");
        }
    }
}

#[test]
fn a_refusal_reaches_the_native_message_without_a_display() {
    let mut system = Recorded::new(&[]);
    system.privilege = Ok(Privilege::Windows(TokenKind::Full));
    assert!(!native_message::display(&system.environment));
    assert_eq!(shown_dispatch(&mut system), headless::EXIT_REFUSED);
    assert_eq!(system.messages.len(), 1);
    assert_eq!(system.messages[0].0.rule, "elevated");
    assert!(!native_message::display(&system.messages[0].1));
}

#[test]
fn play_answered_plays_once_and_only_when_offered() {
    let [(_, elevated), _, (_, unsupported), ..] = refused_plain_starts();
    let mut system = Recorded::new(&[]);
    unsupported(&mut system);
    system.installation = Some(PathBuf::from(INSTALLATION));
    system.answer = NativeAnswer::Play;
    assert_eq!(shown_dispatch(&mut system), headless::EXIT_REFUSED);
    assert_eq!(
        system.played,
        [(PathBuf::from(INSTALLATION), system.environment.clone())]
    );
    assert_eq!(system.steps.last(), Some(&"play"));
    assert!(system.logs[1].contains("game 4242"), "{:?}", system.logs);
    system.played.clear();
    system.host = Ok(());
    system.privilege = Ok(Privilege::Windows(TokenKind::Limited));
    system.window_error = true;
    system.play_refused = true;
    system.logs.clear();
    assert_eq!(shown_dispatch(&mut system), headless::EXIT_REFUSED);
    assert_eq!(system.count("play"), 2);
    assert!(system.logs[1].contains("synthetic launch refusal"));
    for (refuse, installed) in [(unsupported, false), (elevated, true)] {
        let mut system = Recorded::new(&[]);
        refuse(&mut system);
        system.installation = installed.then(|| PathBuf::from(INSTALLATION));
        system.answer = NativeAnswer::Play;
        assert_eq!(shown_dispatch(&mut system), headless::EXIT_REFUSED);
        assert_eq!(system.messages.len(), 1);
        assert!(!system.messages[0].0.play);
        assert!(system.played.is_empty() && !system.steps.contains(&"play"));
    }
}

#[test]
fn a_privilege_left_unknown_offers_no_play() {
    let mut system = Recorded::new(&[]);
    system.privilege = Err(io::Error::other("synthetic token failure"));
    system.window_error = true;
    system.installation = Some(PathBuf::from(INSTALLATION));
    system.answer = NativeAnswer::Play;
    assert_eq!(shown_dispatch(&mut system), headless::EXIT_REFUSED);
    assert_eq!(system.count("privilege"), 1);
    assert!(!system.messages[0].0.play && system.played.is_empty());
}

#[test]
fn check_runs_and_misuse_show_no_message() {
    for args in [&["--check-window"][..], &["--preview", "w1"][..]] {
        for (code, refuse) in refused_plain_starts().into_iter().skip(2) {
            let mut system = Recorded::new(args);
            system.installation = Some(PathBuf::from(INSTALLATION));
            refuse(&mut system);
            assert_eq!(
                shown_dispatch(&mut system),
                headless::EXIT_REFUSED,
                "{code}"
            );
            assert!(system.messages.is_empty() && !system.shown_start, "{code}");
        }
    }
    for args in [
        &["--bogus"][..],
        &["--check-window", "game.iso"][..],
        &["--version", "--bad"][..],
    ] {
        let mut system = Recorded::new(args);
        assert_eq!(
            shown_dispatch(&mut system),
            headless::EXIT_USAGE,
            "{args:?}"
        );
        assert!(
            system.messages.is_empty() && !system.shown_start,
            "{args:?}"
        );
    }
    let parent = tempfile::tempdir().unwrap();
    let mut system = Recorded::new(&["--user-folders"]);
    system
        .args
        .push(parent.path().join("absent").join("scratch").into());
    assert_eq!(shown_dispatch(&mut system), headless::EXIT_USAGE);
    assert!(system.messages.is_empty());
}

#[test]
fn a_hand_over_starts_refusal_is_shown() {
    let mut system = Recorded::new(&[
        gdl_install::AFTER_LAUNCHER_OPTION,
        &predecessor().to_string(),
    ]);
    system.wait = Ok(Previous::Newer);
    assert_eq!(shown_dispatch(&mut system), headless::EXIT_REFUSED);
    assert_eq!(system.messages.len(), 1);
    assert_eq!(system.messages[0].0.rule, "windowFailed");
    let mut system = Recorded::new(&["--after-update", &predecessor().to_string()]);
    system.wait = Err(io::Error::other("synthetic wait failure"));
    assert_eq!(shown_dispatch(&mut system), headless::EXIT_REFUSED);
    assert_eq!(system.messages.len(), 1);
    assert!(
        system.messages[0]
            .0
            .details
            .as_deref()
            .unwrap()
            .contains("synthetic wait failure")
    );
}

#[cfg(target_os = "linux")]
#[test]
fn an_unreadable_descriptor_is_told_and_offers_play_only_to_a_permitted_user() {
    for (args, uid, offered) in [
        (&[][..], 1000, true),
        (&[][..], 0, false),
        (&["--allow-root"][..], 0, true),
    ] {
        let mut system = Recorded::behind_hand_off(args);
        system.descriptor_refused = true;
        system.privilege = Ok(Privilege::Unix { effective_uid: uid });
        system.installation = Some(PathBuf::from(INSTALLATION));
        assert_eq!(shown_dispatch(&mut system), headless::EXIT_REFUSED);
        assert_eq!(system.count("privilege"), 1, "{args:?} {uid}");
        assert_eq!(system.messages.len(), 1);
        let message = &system.messages[0].0;
        assert_eq!(message.rule, "windowFailed");
        assert!(message.details.as_deref().unwrap().contains("launcherFd: "));
        assert_eq!(message.play, offered, "{args:?} {uid}");
    }
    let mut system = Recorded::behind_hand_off(&["--check-window"]);
    system.descriptor_refused = true;
    system.installation = Some(PathBuf::from(INSTALLATION));
    assert_eq!(shown_dispatch(&mut system), headless::EXIT_REFUSED);
    assert!(system.messages.is_empty() && !system.steps.contains(&"privilege"));
}

#[test]
fn a_panic_in_a_shown_start_shows_the_panic_message_once() {
    let mut system = Recorded::new(&[]);
    system.window_panics = true;
    system.installation = Some(PathBuf::from(INSTALLATION));
    system.answer = NativeAnswer::Play;
    assert_eq!(shown_dispatch(&mut system), EXIT_PANICKED);
    assert_eq!(system.messages.len(), 1);
    let (message, environment) = &system.messages[0];
    assert_eq!(message.rule, "panicked");
    assert_eq!(message.title, words("error.internal.title"));
    assert_eq!(message.details.as_deref(), Some(RECORDED_PANIC));
    assert_eq!(environment, &system.environment);
    assert!(!message.play && system.played.is_empty());
    let mut system = Recorded::new(&["--after-update", &predecessor().to_string()]);
    system.sweep_panics = true;
    assert_eq!(shown_dispatch(&mut system), EXIT_PANICKED);
    assert_eq!(system.messages.len(), 1);
    for args in [&["--check-window"][..], &["--preview", "w1"][..]] {
        let mut system = Recorded::new(args);
        system.window_panics = true;
        let ran = catch_unwind(AssertUnwindSafe(|| shown_dispatch(&mut system)));
        assert!(ran.is_err(), "{args:?}");
        assert!(system.messages.is_empty(), "{args:?}");
    }
}

#[test]
fn the_native_system_keeps_the_last_panic_and_the_shown_start() {
    let mut native = Native::new();
    assert_eq!(native.last_panic(), None);
    keep_panic(&native.panicked, "first".into());
    keep_panic(&native.panicked, "second".into());
    assert_eq!(native.last_panic().as_deref(), Some("second"));
    assert_eq!(native.last_panic(), None);
    native.mark_shown_start();
    assert!(native.shown_start());
    let folder = tempfile::tempdir().unwrap();
    native.launcher_path = Some(folder.path().join("GauntletDarkLegacy-Launcher"));
    assert_eq!(native.installation(), None);
    let platform = Platform::of_this_build().unwrap();
    InstallFixture::write(
        folder.path(),
        RuntimeFiles::standard(platform.as_str(), env!("GDL_VERSION")),
    )
    .unwrap();
    assert_eq!(native.installation(), Some(folder.path().to_path_buf()));
}

#[test]
fn the_native_panic_hook_keeps_the_panic_text_for_the_message() {
    if std::env::var_os(HOOK_CHILD).is_none() {
        let module = module_path!().split_once("::").unwrap().1;
        let output = std::process::Command::new(std::env::current_exe().unwrap())
            .arg("--exact")
            .arg(format!("{module}::{HOOK_TEST}"))
            .arg("--nocapture")
            .env(HOOK_CHILD, "1")
            .stdin(std::process::Stdio::null())
            .output()
            .unwrap();
        let shown = String::from_utf8_lossy(&output.stdout);
        assert!(output.status.success(), "{output:?}");
        assert!(shown.contains("1 passed"), "{shown}");
        return;
    }
    let mut native = Native::new();
    let previous = std::panic::take_hook();
    native.panic_hook();
    let caught = catch_unwind(|| panic!("{HOOK_PANIC}"));
    drop(std::panic::take_hook());
    std::panic::set_hook(previous);
    assert!(caught.is_err());
    let text = native.last_panic().unwrap();
    assert!(text.contains(HOOK_PANIC), "{text}");
    assert_eq!(native.last_panic(), None);
}

#[test]
fn the_shown_details_hide_the_players_home_and_name() {
    let (home_variable, home, user_variable, elsewhere) = if cfg!(windows) {
        (
            "USERPROFILE",
            r"C:\Users\player",
            "USERNAME",
            r"D:\player\games",
        )
    } else {
        ("HOME", "/home/player", "USER", "/mnt/player/games")
    };
    let home = PathBuf::from(home);
    let environment: Environment = vec![
        (home_variable.into(), home.clone().into()),
        (user_variable.into(), PLAYER.into()),
    ];
    let named = format!("{} and {elsewhere}", home.join("saves").display());
    let hidden = format!(
        "{} and {}",
        PathBuf::from("~").join("saves").display(),
        elsewhere.replace(PLAYER, "<user>")
    );
    let mut refused = Recorded::new(&["--after-update", &predecessor().to_string()]);
    refused.environment = environment.clone();
    refused.wait = Err(io::Error::other(format!(
        "synthetic wait failure in {named}"
    )));
    assert_eq!(shown_dispatch(&mut refused), headless::EXIT_REFUSED);
    let mut panicked = Recorded::new(&[]);
    panicked.environment = environment;
    panicked.window_panics = true;
    panicked.panic_text = format!("panicked at {named}");
    assert_eq!(shown_dispatch(&mut panicked), EXIT_PANICKED);
    for (rule, shown) in [
        ("windowFailed", &refused.messages),
        ("panicked", &panicked.messages),
    ] {
        assert_eq!(shown.len(), 1, "{rule}");
        assert_eq!(shown[0].0.rule, rule);
        let details = shown[0].0.details.as_deref().unwrap();
        assert!(details.contains(&hidden), "{details}");
        assert!(!details.contains(PLAYER), "{details}");
    }
}
