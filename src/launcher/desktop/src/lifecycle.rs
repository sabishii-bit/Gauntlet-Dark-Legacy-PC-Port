//! Routes native close, destruction and exit requests through the process's active lifetimes.

use tauri::RunEvent;

use crate::window::WINDOW_LABEL;

/// Native request data, independent of the unconstructible request APIs used by the runtime.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum Event<'a> {
    CloseRequested { label: &'a str },
    Destroyed { label: &'a str },
    ExitRequested { code: Option<i32> },
    Other,
}

impl<'a> Event<'a> {
    /// Passes labels and exit codes unchanged so all routing decisions share the tested dispatcher.
    pub(crate) fn from_native(event: &'a RunEvent) -> Self {
        match event {
            RunEvent::WindowEvent {
                label,
                event: tauri::WindowEvent::CloseRequested { .. },
                ..
            } => Self::CloseRequested { label },
            RunEvent::WindowEvent {
                label,
                event: tauri::WindowEvent::Destroyed,
                ..
            } => Self::Destroyed { label },
            RunEvent::ExitRequested { code, .. } => Self::ExitRequested { code: *code },
            _ => Self::Other,
        }
    }
}

/// Work and hand-over reservations protect explicit exits as well as the last window's departure.
#[derive(Clone, Copy, Debug, Default)]
pub(crate) struct State {
    pub(crate) enabled: bool,
    pub(crate) window_present: bool,
    pub(crate) job_active: bool,
    pub(crate) hand_over_active: bool,
    pub(crate) game_active: bool,
    pub(crate) launching: bool,
}

/// Native prevention and lifecycle continuations; tests record the same decisions without windows.
pub(crate) trait Effects {
    fn prevent_close(&mut self);
    fn request_close(&mut self);
    fn after_destroyed(&mut self);
    fn prevent_exit(&mut self);
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum Action {
    PreventClose,
    RequestClose,
    AfterDestroyed,
    PreventExit,
}

/// Records decisions under the admission lock, then performs callbacks after that lock is free.
#[derive(Default)]
pub(crate) struct Actions(Vec<Action>);

impl Actions {
    pub(crate) fn prevented_exit(&self) -> bool {
        self.0.contains(&Action::PreventExit)
    }

    pub(crate) fn apply(self, effects: &mut impl Effects) {
        for action in self.0 {
            match action {
                Action::PreventClose => effects.prevent_close(),
                Action::RequestClose => effects.request_close(),
                Action::AfterDestroyed => effects.after_destroyed(),
                Action::PreventExit => effects.prevent_exit(),
            }
        }
    }
}

impl Effects for Actions {
    fn prevent_close(&mut self) {
        self.0.push(Action::PreventClose);
    }
    fn request_close(&mut self) {
        self.0.push(Action::RequestClose);
    }
    fn after_destroyed(&mut self) {
        self.0.push(Action::AfterDestroyed);
    }
    fn prevent_exit(&mut self) {
        self.0.push(Action::PreventExit);
    }
}

/// Prevents native teardown before scheduling the continuation that waits for active work.
pub(crate) fn dispatch(event: Event<'_>, state: State, effects: &mut impl Effects) {
    if !state.enabled {
        return;
    }
    match event {
        Event::CloseRequested { label } if label == WINDOW_LABEL => {
            effects.prevent_close();
            effects.request_close();
        }
        Event::Destroyed { label } if label == WINDOW_LABEL => effects.after_destroyed(),
        Event::ExitRequested { code } => {
            let work = state.job_active || state.hand_over_active;
            let resident = state.window_present || state.game_active || state.launching;
            if work || (code.is_none() && resident) {
                effects.prevent_exit();
            }
        }
        _ => {}
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[derive(Default)]
    struct Recorded(Vec<&'static str>);

    impl Effects for Recorded {
        fn prevent_close(&mut self) {
            self.0.push("prevent-close");
        }

        fn request_close(&mut self) {
            self.0.push("request-close");
        }

        fn after_destroyed(&mut self) {
            self.0.push("after-destroyed");
        }

        fn prevent_exit(&mut self) {
            self.0.push("prevent-exit");
        }
    }

    fn window_state() -> State {
        State {
            enabled: true,
            window_present: true,
            ..State::default()
        }
    }

    fn effects(event: Event<'_>, state: State) -> Vec<&'static str> {
        let mut effects = Recorded::default();
        let mut actions = Actions::default();
        dispatch(event, state, &mut actions);
        actions.apply(&mut effects);
        effects.0
    }

    #[test]
    fn main_close_is_prevented_before_its_continuation_in_every_active_state() {
        for state in [
            window_state(),
            State {
                job_active: true,
                ..window_state()
            },
            State {
                hand_over_active: true,
                ..window_state()
            },
            State {
                launching: true,
                ..window_state()
            },
            State {
                game_active: true,
                ..window_state()
            },
            State {
                job_active: true,
                game_active: true,
                ..window_state()
            },
        ] {
            assert_eq!(
                effects(
                    Event::CloseRequested {
                        label: WINDOW_LABEL
                    },
                    state
                ),
                ["prevent-close", "request-close"],
                "{state:?}"
            );
        }
    }

    #[test]
    fn only_the_main_windows_destruction_runs_its_continuation() {
        assert_eq!(
            effects(
                Event::Destroyed {
                    label: WINDOW_LABEL
                },
                window_state()
            ),
            ["after-destroyed"]
        );
        for label in ["other", "", "main-child", "MAIN"] {
            for event in [Event::CloseRequested { label }, Event::Destroyed { label }] {
                assert!(effects(event, window_state()).is_empty(), "{event:?}");
            }
        }
    }

    #[test]
    fn automatic_exits_wait_for_every_active_lifetime() {
        let idle = State {
            enabled: true,
            ..State::default()
        };
        assert!(effects(Event::ExitRequested { code: None }, idle).is_empty());
        for state in [
            State {
                window_present: true,
                ..idle
            },
            State {
                job_active: true,
                ..idle
            },
            State {
                hand_over_active: true,
                ..idle
            },
            State {
                game_active: true,
                ..idle
            },
            State {
                launching: true,
                ..idle
            },
        ] {
            assert_eq!(
                effects(Event::ExitRequested { code: None }, state),
                ["prevent-exit"],
                "{state:?}"
            );
        }
    }

    #[test]
    fn explicit_exits_cannot_end_work_or_a_queued_hand_over() {
        for code in [0, 1] {
            for window_present in [false, true] {
                let state = State {
                    enabled: true,
                    window_present,
                    ..State::default()
                };
                for active in [
                    State {
                        job_active: true,
                        ..state
                    },
                    State {
                        hand_over_active: true,
                        ..state
                    },
                ] {
                    assert_eq!(
                        effects(Event::ExitRequested { code: Some(code) }, active),
                        ["prevent-exit"],
                        "{active:?}"
                    );
                }
                assert!(effects(Event::ExitRequested { code: Some(code) }, state).is_empty());
            }
        }
    }

    #[test]
    fn isolated_modes_and_unrelated_events_have_no_lifecycle_effects() {
        let isolated = State {
            enabled: false,
            window_present: true,
            job_active: true,
            hand_over_active: true,
            game_active: true,
            launching: true,
        };
        for event in [
            Event::CloseRequested {
                label: WINDOW_LABEL,
            },
            Event::Destroyed {
                label: WINDOW_LABEL,
            },
            Event::ExitRequested { code: None },
            Event::ExitRequested { code: Some(0) },
            Event::Other,
        ] {
            assert!(effects(event, isolated).is_empty(), "{event:?}");
        }
        assert!(effects(Event::Other, window_state()).is_empty());
        assert_eq!(Event::from_native(&RunEvent::Ready), Event::Other);
    }

    #[test]
    fn native_translation_leaves_labels_and_exit_codes_for_the_dispatcher() {
        let source = include_str!("lifecycle.rs")
            .split("/// Work and hand-over reservations")
            .next()
            .unwrap()
            .split_whitespace()
            .collect::<Vec<_>>()
            .join(" ");
        assert!(source.contains("RunEvent::WindowEvent { label, event: tauri::WindowEvent::CloseRequested { .. }, .. } => Self::CloseRequested { label }"));
        assert!(source.contains("RunEvent::WindowEvent { label, event: tauri::WindowEvent::Destroyed, .. } => Self::Destroyed { label }"));
        assert!(source.contains(
            "RunEvent::ExitRequested { code, .. } => Self::ExitRequested { code: *code }"
        ));
        assert!(!source.contains(" if "));
    }
}
