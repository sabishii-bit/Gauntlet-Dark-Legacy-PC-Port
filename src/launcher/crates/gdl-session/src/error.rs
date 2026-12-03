//! Problems shown by the page, with values for its words and actions in primary-first order.

use std::collections::BTreeMap;

use serde::Serialize;

/// A problem's code and rule, its word arguments, what the job left and technical detail.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct LauncherError {
    pub code: &'static str,
    pub rule: &'static str,
    pub args: BTreeMap<&'static str, ArgValue>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub changes: Option<ChangesView>,
    pub actions: Vec<Action>,
    pub detail: String,
}

/// A value a code's words take, sent as a plain string or integer.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(untagged)]
pub enum ArgValue {
    Text(String),
    Number(i64),
}

/// What a job left in its folder; only a successful result uses `Committed`.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub enum ChangesView {
    None,
    RolledBack,
    Kept,
    Committed,
}

/// An action the page may offer, worded by its string table.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub enum Action {
    Retry,
    ChooseFolder,
    UseDefaultFolder,
    UseSuggestedFolder,
    ChooseSource,
    UseInOtherSlot,
    OpenInstalledLauncher,
    OpenReleases,
    OpenLog,
    CopyDetails,
    Play,
    Stop,
    RemoveThenAdd,
    Update,
    Continue,
}

#[cfg(test)]
mod tests {
    use std::collections::BTreeMap;

    use serde_json::json;

    use super::{Action, ArgValue, ChangesView, LauncherError};

    /// The most bytes a problem may take when returned by value.
    const MOST_ERROR_BYTES: usize = 128;

    #[test]
    fn the_error_serialises_to_the_documented_shape() {
        let error = LauncherError {
            code: "space.insufficient",
            rule: "space",
            args: BTreeMap::from([
                ("needed", ArgValue::Number(4096)),
                ("available", ArgValue::Number(2048)),
                (
                    "path",
                    ArgValue::Text("C:\\Games\\Gauntlet Dark Legacy".into()),
                ),
            ]),
            changes: Some(ChangesView::RolledBack),
            actions: vec![Action::ChooseFolder, Action::Retry],
            detail: "The volume has insufficient free bytes".into(),
        };
        assert_eq!(
            serde_json::to_string(&error).unwrap(),
            concat!(
                r#"{"code":"space.insufficient","rule":"space","args":{"available":2048,"needed":4096,"path":"C:\\Games\\Gauntlet Dark Legacy"},"#,
                r#""changes":"rolledBack","actions":["chooseFolder","retry"],"detail":"The volume has insufficient free bytes"}"#,
            )
        );
        assert!(size_of::<LauncherError>() <= MOST_ERROR_BYTES);
    }

    #[test]
    fn no_job_changes_are_distinct_from_a_job_that_changed_nothing() {
        let mut error = LauncherError {
            code: "game.startFailed",
            rule: "start",
            args: BTreeMap::new(),
            changes: None,
            actions: vec![Action::Retry, Action::OpenLog, Action::CopyDetails],
            detail: "The system refused to start the game".into(),
        };
        let mut expected = json!({
            "code": "game.startFailed", "rule": "start", "args": {},
            "actions": ["retry", "openLog", "copyDetails"],
            "detail": "The system refused to start the game",
        });
        assert_eq!(serde_json::to_value(&error).unwrap(), expected);
        error.changes = Some(ChangesView::None);
        expected["changes"] = json!("none");
        assert_eq!(serde_json::to_value(&error).unwrap(), expected);
    }

    #[test]
    fn arguments_keep_their_text_and_signed_integer_values() {
        for (value, expected) in [
            (ArgValue::Text("ä\"<path>\n".into()), json!("ä\"<path>\n")),
            (ArgValue::Number(i64::MIN), json!(i64::MIN)),
            (ArgValue::Number(0), json!(0)),
            (ArgValue::Number(i64::MAX), json!(i64::MAX)),
        ] {
            assert_eq!(serde_json::to_value(value).unwrap(), expected);
        }
    }

    #[test]
    fn changes_and_actions_use_the_pages_machine_names() {
        for (value, name) in [
            (ChangesView::None, "none"),
            (ChangesView::RolledBack, "rolledBack"),
            (ChangesView::Kept, "kept"),
            (ChangesView::Committed, "committed"),
        ] {
            assert_eq!(serde_json::to_value(value).unwrap(), name);
        }
        for (value, name) in [
            (Action::Retry, "retry"),
            (Action::ChooseFolder, "chooseFolder"),
            (Action::UseDefaultFolder, "useDefaultFolder"),
            (Action::UseSuggestedFolder, "useSuggestedFolder"),
            (Action::ChooseSource, "chooseSource"),
            (Action::UseInOtherSlot, "useInOtherSlot"),
            (Action::OpenInstalledLauncher, "openInstalledLauncher"),
            (Action::OpenReleases, "openReleases"),
            (Action::OpenLog, "openLog"),
            (Action::CopyDetails, "copyDetails"),
            (Action::Play, "play"),
            (Action::Stop, "stop"),
            (Action::RemoveThenAdd, "removeThenAdd"),
            (Action::Update, "update"),
            (Action::Continue, "continue"),
        ] {
            assert_eq!(serde_json::to_value(value).unwrap(), name);
        }
    }
}
