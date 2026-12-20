use std::ffi::OsString;
use std::fs;
use std::path::PathBuf;

use gdl_native::{MessageBuilder, NativeMessage, Presentation, Words};
use gdl_release::Platform;
use gdl_session::codes;
use gdl_session::diagnostics::sanitized;
use gdl_session::entry_route::display_present;
use gdl_session::window_args::WindowArgs;
use gdl_session::window_start::StartRefusal;

pub(crate) type Environment = Vec<(OsString, OsString)>;

pub(crate) const EXIT_PANICKED: u8 = 101;

const HOME_VARIABLE: &str = if cfg!(windows) { "USERPROFILE" } else { "HOME" };
const UNKNOWN: &str = "unknown";

#[derive(Clone, Debug)]
pub(crate) struct Audience {
    pub(crate) presentation: Presentation,
    pub(crate) allow_root: bool,
    pub(crate) unprivileged: Option<bool>,
    pub(crate) environment: Environment,
}

impl Audience {
    pub(crate) fn quiet() -> Audience {
        Audience {
            presentation: Presentation::Quiet,
            allow_root: false,
            unprivileged: None,
            environment: Environment::new(),
        }
    }

    pub(crate) fn of_start(
        args: &WindowArgs,
        automatic: bool,
        environment: Environment,
    ) -> Audience {
        let quiet = automatic
            || args.check_window
            || args.preview.is_some()
            || args.list_states
            || args.measure.is_some();
        Audience {
            presentation: if quiet {
                Presentation::Quiet
            } else {
                Presentation::Shown
            },
            allow_root: args.allow_root,
            unprivileged: None,
            environment,
        }
    }

    pub(crate) fn shown(&self) -> bool {
        self.presentation == Presentation::Shown
    }
}

pub(crate) fn refusal_message(
    reason: &StartRefusal,
    environment: &[(OsString, OsString)],
    play: bool,
) -> NativeMessage {
    MessageBuilder::for_refusal(reason)
        .details(sanitize(&refusal_details(reason), environment))
        .play(play)
        .build(Words::embedded())
}

pub(crate) fn panic_message(text: &str, environment: &[(OsString, OsString)]) -> NativeMessage {
    MessageBuilder::for_panic()
        .details(sanitize(text, environment))
        .build(Words::embedded())
}

pub(crate) fn show_on_host(
    message: &NativeMessage,
    presentation: Presentation,
    display: bool,
) -> gdl_native::Shown {
    gdl_native::show_in(
        message,
        presentation,
        display,
        &crate::host::environment(),
        crate::host::working_folder().as_deref(),
    )
}

pub(crate) fn display(environment: &[(OsString, OsString)]) -> bool {
    display_present(environment, |path| fs::metadata(path).is_ok())
}

fn refusal_details(reason: &StartRefusal) -> String {
    [
        ("version", env!("GDL_VERSION").to_owned()),
        (
            "platform",
            Platform::of_this_build()
                .map_or(UNKNOWN, Platform::as_str)
                .to_owned(),
        ),
        ("os", std::env::consts::OS.to_owned()),
        ("code", codes::start_refusal(reason).to_owned()),
        ("rule", reason.rule().to_owned()),
        ("detail", reason.to_string()),
    ]
    .map(|(key, value)| format!("{key}={value}"))
    .join("\n")
}

fn sanitize(text: &str, environment: &[(OsString, OsString)]) -> String {
    sanitized(text, &home(environment), environment)
}

fn home(environment: &[(OsString, OsString)]) -> PathBuf {
    environment
        .iter()
        .find(|(name, _)| {
            name.to_str().is_some_and(|name| {
                if cfg!(windows) {
                    name.eq_ignore_ascii_case(HOME_VARIABLE)
                } else {
                    name == HOME_VARIABLE
                }
            })
        })
        .map_or_else(PathBuf::new, |(_, value)| PathBuf::from(value))
}

#[cfg(test)]
mod tests {
    use gdl_install::Unsupported;
    use gdl_session::privilege::Refusal;
    use gdl_session::window_start::WebviewVersion;

    use super::*;

    const ARM64_MACHINE: u16 = 0xAA64;
    const PLAYER: &str = "player";

    fn refusals() -> [StartRefusal; 6] {
        [
            StartRefusal::Privilege(Refusal::Elevated),
            StartRefusal::Privilege(Refusal::Root),
            StartRefusal::Unsupported(Unsupported {
                native_machine: ARM64_MACHINE,
            }),
            StartRefusal::WebviewMissing {
                detail: "no runtime".into(),
            },
            StartRefusal::WebviewTooOld {
                found: WebviewVersion([100, 0, 0, 0]),
            },
            StartRefusal::WindowFailed {
                detail: "no web view".into(),
            },
        ]
    }

    fn player_home() -> (PathBuf, Environment) {
        let (home, user) = if cfg!(windows) {
            (r"C:\Users\player", "USERNAME")
        } else {
            ("/home/player", "USER")
        };
        (
            PathBuf::from(home),
            vec![
                (OsString::from(HOME_VARIABLE), OsString::from(home)),
                (OsString::from(user), OsString::from(PLAYER)),
            ],
        )
    }

    fn words(key: &str) -> String {
        Words::embedded().text(key).to_owned()
    }

    #[test]
    fn a_refusal_reads_its_codes_words_and_links_only_for_webview2() {
        for reason in refusals() {
            let code = codes::start_refusal(&reason);
            let message = refusal_message(&reason, &[], false);
            assert_eq!(message.caption, words("window.title"));
            assert_eq!(message.title, words(&format!("error.{code}.title")));
            assert_eq!(message.body, words(&format!("error.{code}.body")));
            assert_eq!(message.rule, reason.rule());
            let webview = matches!(
                reason,
                StartRefusal::WebviewMissing { .. } | StartRefusal::WebviewTooOld { .. }
            );
            let links: Vec<&str> = message.links.iter().map(|(id, _)| *id).collect();
            if webview {
                assert_eq!(links, ["webview2", "webview2Standalone"], "{code}");
            } else {
                assert!(links.is_empty(), "{code}");
            }
            assert!(!message.play);
        }
    }

    #[test]
    fn the_details_name_the_build_the_system_and_the_refusal() {
        for reason in refusals() {
            let message = refusal_message(&reason, &[], false);
            let details = message.details.unwrap();
            let lines: Vec<&str> = details.lines().collect();
            assert_eq!(
                lines,
                [
                    format!("version={}", env!("GDL_VERSION")),
                    format!(
                        "platform={}",
                        Platform::of_this_build().map_or(UNKNOWN, Platform::as_str)
                    ),
                    format!("os={}", std::env::consts::OS),
                    format!("code={}", codes::start_refusal(&reason)),
                    format!("rule={}", reason.rule()),
                    format!("detail={reason}"),
                ]
            );
        }
    }

    #[test]
    fn play_is_offered_as_asked_except_for_a_privilege_refusal() {
        for reason in refusals() {
            let privilege = matches!(reason, StartRefusal::Privilege(_));
            assert_eq!(refusal_message(&reason, &[], true).play, !privilege);
        }
    }

    #[test]
    fn the_details_hide_the_players_home_and_name() {
        let (home, environment) = player_home();
        let saves = home.join("saves");
        let elsewhere = if cfg!(windows) {
            r"D:\player\games"
        } else {
            "/mnt/player/games"
        };
        let reason = StartRefusal::WindowFailed {
            detail: format!("{} and {elsewhere}", saves.display()).into(),
        };
        let details = refusal_message(&reason, &environment, false)
            .details
            .unwrap();
        let hidden_saves = PathBuf::from("~").join("saves");
        let hidden_elsewhere = elsewhere.replace(PLAYER, "<user>");
        assert!(
            details.ends_with(&format!(
                "{} and {hidden_elsewhere}",
                hidden_saves.display()
            )),
            "{details}"
        );
        assert!(!details.contains(&home.display().to_string()), "{details}");
        let message = panic_message(&format!("panicked at {}", saves.display()), &environment);
        assert_eq!(
            message.details.as_deref(),
            Some(format!("panicked at {}", hidden_saves.display()).as_str())
        );
    }

    #[test]
    fn the_panic_reads_the_internal_words_without_play() {
        let message = panic_message("synthetic", &[]);
        assert_eq!(message.title, words("error.internal.title"));
        assert_eq!(message.body, words("error.internal.body"));
        assert_eq!(message.rule, "panicked");
        assert_eq!(message.details.as_deref(), Some("synthetic"));
        assert!(message.links.is_empty());
        assert!(!message.play);
    }

    #[test]
    fn the_home_is_this_systems_variable() {
        let (home, environment) = player_home();
        assert_eq!(super::home(&environment), home);
        assert_eq!(super::home(&[]), PathBuf::new());
        let other = if cfg!(windows) { "HOME" } else { "USERPROFILE" };
        assert_eq!(
            super::home(&[(OsString::from(other), OsString::from("/elsewhere"))]),
            PathBuf::new()
        );
        if cfg!(windows) {
            assert_eq!(
                super::home(&[(OsString::from("userprofile"), home.clone().into())]),
                home
            );
        }
    }

    #[test]
    fn a_display_is_named_by_the_environment() {
        assert!(!display(&[]));
        assert!(display(&[(
            OsString::from("DISPLAY"),
            OsString::from(":0")
        )]));
        assert!(display(&[(
            OsString::from("WAYLAND_DISPLAY"),
            OsString::from("wayland-1")
        )]));
        assert!(!display(&[(OsString::from("DISPLAY"), OsString::new())]));
        let runtime = tempfile::tempdir().unwrap();
        let environment = [(
            OsString::from("XDG_RUNTIME_DIR"),
            runtime.path().as_os_str().to_owned(),
        )];
        assert!(!display(&environment));
        fs::write(runtime.path().join("wayland-0"), b"").unwrap();
        assert!(display(&environment));
    }

    #[test]
    fn only_a_start_that_opens_the_window_for_the_player_is_shown() {
        assert!(!Audience::quiet().shown());
        assert!(Audience::quiet().environment.is_empty());
        let environment = vec![(OsString::from("A"), OsString::from("B"))];
        let plain = Audience::of_start(&WindowArgs::default(), false, environment.clone());
        assert!(plain.shown() && !plain.allow_root && plain.unprivileged.is_none());
        assert_eq!(plain.environment, environment);
        let paths = WindowArgs {
            allow_root: true,
            paths: vec![PathBuf::from("game.iso")],
            ..WindowArgs::default()
        };
        let allowed = Audience::of_start(&paths, false, Environment::new());
        assert!(allowed.shown() && allowed.allow_root);
        assert!(!Audience::of_start(&WindowArgs::default(), true, Environment::new()).shown());
        for quiet in [
            WindowArgs {
                check_window: true,
                ..WindowArgs::default()
            },
            WindowArgs {
                preview: Some("w1".into()),
                ..WindowArgs::default()
            },
            WindowArgs {
                list_states: true,
                ..WindowArgs::default()
            },
            WindowArgs {
                measure: Some(3),
                ..WindowArgs::default()
            },
        ] {
            assert!(
                !Audience::of_start(&quiet, false, Environment::new()).shown(),
                "{quiet:?}"
            );
        }
    }
}
