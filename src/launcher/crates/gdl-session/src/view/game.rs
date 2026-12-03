//! The last game started by this session, with its process result and bounded log tail.

use std::collections::BTreeMap;

use serde::Serialize;

use crate::codes::{self, ActionContext};
use crate::error::LauncherError;
use crate::game::GameExit;

/// The page can distinguish an untouched session, a running game and its final result.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct GameState {
    pub state: &'static str,
    pub folder: Option<String>,
    pub pid: Option<u32>,
    pub started_at: Option<String>,
    pub log: Option<String>,
    pub exit: Option<GameExitView>,
}

impl Default for GameState {
    fn default() -> Self {
        Self {
            state: "idle",
            folder: None,
            pid: None,
            started_at: None,
            log: None,
            exit: None,
        }
    }
}

/// An exit keeps the code and signal separate and carries a problem only when unexpected.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct GameExitView {
    pub code: Option<i32>,
    pub signal: Option<i32>,
    pub duration_ms: u64,
    pub unexpected: bool,
    pub error: Option<LauncherError>,
    pub tail: Vec<String>,
}

impl From<&GameExit> for GameExitView {
    fn from(exit: &GameExit) -> Self {
        let duration_ms = u64::try_from(exit.duration.as_millis()).unwrap_or(u64::MAX);
        Self {
            code: exit.code,
            signal: exit.signal,
            duration_ms,
            unexpected: exit.unexpected,
            error: codes::game_exit(exit).map(|code| LauncherError {
                code,
                rule: "unexpected",
                args: BTreeMap::new(),
                changes: None,
                actions: codes::actions(code, "unexpected", ActionContext::Installation).to_vec(),
                detail: format!(
                    "Game stopped after {duration_ms} ms; exit code {:?}, signal {:?}",
                    exit.code, exit.signal
                ),
            }),
            tail: exit.tail.clone(),
        }
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use std::time::Duration;

    use serde_json::{Value, json};

    use crate::error::Action;

    use super::{GameExit, GameExitView, GameState};

    const FOLDER: &str = r"C:\Users\Player\Games\Gauntlet Dark Legacy";
    const LOG: &str =
        r"C:\Users\Player\Games\Gauntlet Dark Legacy\.gdl-launcher\logs\game-20261201T120000Z.log";

    fn exited(code: Option<i32>, signal: Option<i32>, unexpected: bool) -> GameExit {
        GameExit {
            code,
            signal,
            duration: Duration::from_millis(12_345),
            unexpected,
            tail: vec!["synthetic output".into(), "synthetic final line".into()],
        }
    }

    /// Every state keeps the same nullable fields so a reloaded page needs no inference.
    pub(crate) fn shapes() -> Value {
        let running = GameState {
            state: "running",
            folder: Some(FOLDER.into()),
            pid: Some(1234),
            started_at: Some("2026-12-01T12:00:00Z".into()),
            log: Some(LOG.into()),
            exit: None,
        };
        let ended = |exit| GameState {
            state: "exited",
            exit: Some(GameExitView::from(&exit)),
            ..running.clone()
        };
        json!({
            "GameStateIdle": GameState::default(),
            "GameStateRunning": running,
            "GameStateExited": ended(exited(Some(0), None, false)),
            "GameStateUnexpected": ended(exited(Some(3), None, true)),
            "GameStateSignalled": ended(exited(None, Some(15), true)),
        })
    }

    #[test]
    fn ordinary_exits_have_no_problem_and_unexpected_exits_keep_their_actions() {
        for unexpected in [false, true] {
            let exit = exited(Some(0), None, unexpected);
            let view = GameExitView::from(&exit);
            assert_eq!(view.code, exit.code);
            assert_eq!(view.signal, exit.signal);
            assert_eq!(view.duration_ms, 12_345);
            assert_eq!(view.unexpected, unexpected);
            assert_eq!(view.tail, exit.tail);
            if let Some(error) = view.error {
                assert!(unexpected);
                assert_eq!(error.code, "game.exitedUnexpectedly");
                assert_eq!(error.rule, "unexpected");
                assert!(error.args.is_empty());
                assert_eq!(error.changes, None);
                assert_eq!(
                    error.actions,
                    [Action::Play, Action::OpenLog, Action::CopyDetails]
                );
                assert_eq!(
                    error.detail,
                    "Game stopped after 12345 ms; exit code Some(0), signal None"
                );
            } else {
                assert!(!unexpected);
            }
        }
    }

    #[test]
    fn idle_and_signal_results_keep_their_null_fields() {
        assert_eq!(
            serde_json::to_value(GameState::default()).unwrap(),
            json!({"state": "idle", "folder": null, "pid": null, "startedAt": null, "log": null, "exit": null}),
        );
        let value =
            serde_json::to_value(GameExitView::from(&exited(None, Some(15), true))).unwrap();
        assert_eq!(value["code"], Value::Null);
        assert_eq!(value["signal"], 15);
        assert_eq!(value["durationMs"], 12_345);
        assert!(value.get("duration_ms").is_none());
        assert_eq!(value["error"]["code"], "game.exitedUnexpectedly");
        let mut exit = exited(Some(0), None, false);
        exit.duration = Duration::MAX;
        assert_eq!(GameExitView::from(&exit).duration_ms, u64::MAX);
    }
}
