use gdl_release::ProxySettings;
use gdl_session::web_engine_env::{DMABUF_RENDERER_VARIABLE, EXPLICIT_SYNC_VARIABLE};

use super::*;

const APPLIED_LINE: &str = "Web engine defaults: WEBKIT_DISABLE_DMABUF_RENDERER=1";

fn with_defaults(mut system: Recorded) -> Recorded {
    system.defaults = vec![(DMABUF_RENDERER_VARIABLE, "1")];
    system
}

fn named(environment: &Environment, name: &str) -> bool {
    environment.iter().any(|(found, _)| found == name)
}

#[test]
fn the_window_keeps_the_snapshot_and_takes_the_defaults_apart() {
    let mut system = with_defaults(Recorded::new(&[]));
    let snapshot = system.environment.clone();
    assert_eq!(dispatch(&mut system), 0);
    let at = system.defaults_at.unwrap();
    assert_eq!(system.steps[at], "window");
    assert_eq!(system.steps.len(), at + 1);
    assert!(system.steps[..at].contains(&"environment"));
    let start = system.opened.unwrap();
    assert_eq!(start.environment, snapshot);
    assert!(!named(&start.environment, DMABUF_RENDERER_VARIABLE));
    assert_eq!(start.web_engine_defaults, [(DMABUF_RENDERER_VARIABLE, "1")]);
    assert!(named(&system.environment, DMABUF_RENDERER_VARIABLE));
    assert_eq!(
        system
            .logs
            .iter()
            .filter(|line| *line == APPLIED_LINE)
            .count(),
        1
    );
}

#[test]
fn no_defaults_are_neither_logged_nor_handed_to_the_window() {
    let mut system = Recorded::new(&[]);
    assert_eq!(dispatch(&mut system), 0);
    assert!(system.defaults_at.is_some());
    assert!(system.opened.unwrap().web_engine_defaults.is_empty());
    assert!(
        !system
            .logs
            .iter()
            .any(|line| line.starts_with("Web engine defaults"))
    );
}

#[test]
fn an_automatic_start_plays_the_game_with_the_snapshot() {
    for start in automatic_starts() {
        let mut system = with_defaults(automatic(&start));
        system.window_error = true;
        let snapshot = system.environment.clone();
        assert_eq!(shown_dispatch(&mut system), 0, "{start:?}");
        assert!(system.defaults_at.is_some(), "{start:?}");
        assert_eq!(system.played.len(), 1, "{start:?}");
        assert_eq!(system.played[0].1, snapshot, "{start:?}");
        assert!(named(&system.environment, DMABUF_RENDERER_VARIABLE));
        assert_eq!(system.opened.unwrap().environment, snapshot);
    }
}

#[test]
fn starts_that_open_no_window_set_no_defaults() {
    let refused: [(&str, &[&str], Refuse); 5] = [
        ("root", &[], |system| {
            system.privilege = Ok(Privilege::Unix { effective_uid: 0 });
        }),
        ("host", &[], |system| {
            system.host = Err(Unsupported {
                native_machine: 0xaa64,
            });
        }),
        ("headless", &["--version"], |_| {}),
        ("state list", &["--list-states"], |_| {}),
        ("misuse", &["--no-such-option"], |_| {}),
    ];
    for (case, args, refuse) in refused {
        let mut system = with_defaults(Recorded::new(args));
        refuse(&mut system);
        shown_dispatch(&mut system);
        assert_eq!(system.defaults_at, None, "{case}");
        assert!(system.opened.is_none(), "{case}");
        assert!(!named(&system.environment, DMABUF_RENDERER_VARIABLE));
    }
}

#[test]
fn a_check_run_takes_the_defaults_as_the_players_window_does() {
    let mut system = Recorded::new(&["--check-window"]);
    system.defaults = vec![(EXPLICIT_SYNC_VARIABLE, "1")];
    assert_eq!(dispatch(&mut system), 0);
    assert_eq!(system.steps[system.defaults_at.unwrap()], "window");
    let start = system.opened.unwrap();
    assert_eq!(start.web_engine_defaults, [(EXPLICIT_SYNC_VARIABLE, "1")]);
    assert!(!named(&start.environment, EXPLICIT_SYNC_VARIABLE));
}

#[test]
fn the_sessions_details_name_the_defaults_but_not_as_the_players_variable() {
    let mut system = with_defaults(Recorded::new(&[]));
    assert_eq!(dispatch(&mut system), 0);
    let root = tempfile::tempdir().unwrap();
    let session = system
        .opened
        .unwrap()
        .into_session(
            || {
                Ok(SessionFolders {
                    home: root.path().join("home"),
                    config: root.path().join("config"),
                    local: root.path().join("local"),
                })
            },
            FeedConfig::github(env!("GDL_VERSION"), ProxySettings::none()),
            &Arc::new(Mutex::new(StartupLog::new())),
        )
        .unwrap();
    let details = session.diagnostics(None, None).unwrap();
    assert!(details.contains(&format!("{APPLIED_LINE}\n")), "{details}");
    assert!(
        !details.contains("WEBKIT_DISABLE_DMABUF_RENDERER:"),
        "{details}"
    );
}
