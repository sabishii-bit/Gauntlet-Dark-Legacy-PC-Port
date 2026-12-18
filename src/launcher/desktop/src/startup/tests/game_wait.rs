use super::*;

#[test]
fn a_game_wait_that_cannot_tell_outlasts_the_game_before_the_automatic_run() {
    let mut system = automatic(&automatic_starts()[0]);
    system.game_wait = Ok(Previous::Unknown);
    assert_eq!(dispatch(&mut system), 0);
    assert_eq!(
        system.steps[system.steps.len() - 3..],
        ["wait-game", "outlast", "window"]
    );
    assert!(matches!(
        system.opened.unwrap().hint,
        StartHint::AutomaticRun
    ));
    assert!(
        system
            .logs
            .iter()
            .any(|line| line == "Game handing over: Unknown")
    );
}

#[test]
fn a_game_known_to_be_gone_is_not_outlasted() {
    for previous in [
        Previous::Gone,
        Previous::Exited {
            waited: std::time::Duration::ZERO,
        },
        Previous::Newer,
    ] {
        let mut system = automatic(&automatic_starts()[0]);
        system.game_wait = Ok(previous);
        assert_eq!(dispatch(&mut system), 0, "{previous:?}");
        assert!(
            !system.steps.contains(&"outlast"),
            "{previous:?}: {:?}",
            system.steps
        );
        assert_eq!(system.steps.last(), Some(&"window"), "{previous:?}");
    }
}
