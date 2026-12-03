//! Problems shown by the page, with values for its words and actions in primary-first order.

use std::collections::BTreeMap;

use gdl_files::{Hold, MAX_INSTALL_ROOT_UTF16};
use gdl_install::{Blocker, GameUseError, LockError, Warning};
use serde::Serialize;

use crate::codes;
use crate::headless::shown;
use crate::view::Finding;

/// A request the session cannot carry out, or a worker that stopped unexpectedly.
#[derive(Debug, thiserror::Error)]
pub enum SessionError {
    #[error("A launcher job is already running")]
    JobRunning,
    #[error("No running launcher job is named {job}")]
    JobUnknown { job: String },
    #[error("A launcher job panicked: {detail}")]
    Panicked { detail: Box<str> },
}

impl SessionError {
    /// The rule that refused the request, kept separate from its diagnostic text.
    pub fn rule(&self) -> &'static str {
        match self {
            Self::JobRunning => "jobRunning",
            Self::JobUnknown { .. } => "jobUnknown",
            Self::Panicked { .. } => "panicked",
        }
    }
}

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
    /// Byte counts can use the full unsigned range the file system reports.
    Unsigned(u64),
}

impl From<u64> for ArgValue {
    fn from(value: u64) -> Self {
        match i64::try_from(value) {
            Ok(value) => Self::Number(value),
            Err(_) => Self::Unsigned(value),
        }
    }
}

impl LauncherError {
    /// A session failure keeps its complete diagnostic text outside the wording arguments.
    pub(crate) fn session(error: &SessionError) -> Self {
        let codes::Report::Error(code) = codes::session(error) else {
            unreachable!("a session failure has a problem code");
        };
        let args = match error {
            SessionError::JobUnknown { job } => {
                BTreeMap::from([("job", ArgValue::Text(job.clone()))])
            }
            SessionError::JobRunning | SessionError::Panicked { .. } => BTreeMap::new(),
        };
        Self {
            code,
            rule: error.rule(),
            args,
            changes: None,
            actions: codes::actions(code, error.rule(), codes::ActionContext::Installation)
                .to_vec(),
            detail: error.to_string(),
        }
    }

    /// A hold offers Stop while the worker keeps waiting for the condition to end.
    pub(crate) fn hold(hold: Hold) -> Self {
        let (rule, detail) = match hold {
            Hold::GameRunning => (
                GameUseError::Running.rule(),
                GameUseError::Running.to_string(),
            ),
            Hold::LockBusy => (LockError::Busy.rule(), LockError::Busy.to_string()),
        };
        let code = codes::hold(hold);
        Self {
            code,
            rule,
            args: BTreeMap::new(),
            changes: None,
            actions: codes::actions(code, rule, codes::ActionContext::Installation).to_vec(),
            detail,
        }
    }

    /// The values of a destination refusal, apart from its technical text.
    pub(crate) fn finding(blocker: &Blocker) -> Finding {
        let args = match blocker {
            Blocker::Unsupported { native_machine } => BTreeMap::from([(
                "nativeMachine",
                ArgValue::Number(i64::from(*native_machine)),
            )]),
            Blocker::AlphaName { name } => {
                BTreeMap::from([("name", ArgValue::Text((*name).into()))])
            }
            Blocker::Unreachable { path }
            | Blocker::NotDirectory { path }
            | Blocker::Links { path }
            | Blocker::InsideInstallation { path }
            | Blocker::NotWritable { path }
            | Blocker::IgnoresCase { path }
            | Blocker::Noexec { path } => BTreeMap::from([("path", ArgValue::Text(shown(path)))]),
            Blocker::AlphaInstall { markers } => {
                BTreeMap::from([("markers", ArgValue::Text(markers.join(", ")))])
            }
            Blocker::Collision { names } => {
                BTreeMap::from([("names", ArgValue::Text(names.join(", ")))])
            }
            Blocker::TooLong { units } => BTreeMap::from([
                (
                    "units",
                    ArgValue::from(u64::try_from(*units).expect("path length fits u64")),
                ),
                (
                    "limit",
                    ArgValue::from(
                        u64::try_from(MAX_INSTALL_ROOT_UTF16).expect("path limit fits u64"),
                    ),
                ),
            ]),
            Blocker::Space { needed, available } => BTreeMap::from([
                ("needed", ArgValue::from(*needed)),
                ("available", ArgValue::from(*available)),
            ]),
        };
        Finding {
            code: codes::blocker(blocker),
            rule: blocker.rule(),
            args,
        }
    }

    /// A destination warning keeps its rule and values separate from failure actions.
    pub(crate) fn warning(warning: &Warning) -> Finding {
        let args = match warning {
            Warning::CloudSynced { path } => {
                BTreeMap::from([("path", ArgValue::Text(shown(path)))])
            }
            Warning::Protected { folder, path } => BTreeMap::from([
                ("folder", ArgValue::Text(folder.as_str().into())),
                ("path", ArgValue::Text(shown(path))),
            ]),
            Warning::NonAsciiOldWindows { build } => {
                BTreeMap::from([("build", ArgValue::Number(i64::from(*build)))])
            }
            Warning::LegendsCopy { expansion, levels } => BTreeMap::from([
                ("expansion", ArgValue::Text(expansion.as_str().into())),
                ("levels", ArgValue::Text(shown(levels))),
            ]),
        };
        Finding {
            code: codes::warning(warning),
            rule: warning.rule(),
            args,
        }
    }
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
pub(crate) mod tests {
    use std::collections::BTreeMap;
    use std::path::PathBuf;

    use gdl_extract::Expansion;
    use gdl_files::Hold;
    use gdl_install::{Blocker, KnownFolder, Warning};
    use serde_json::{Value, json};

    use super::{Action, ArgValue, ChangesView, LauncherError, SessionError};

    /// The most bytes a problem may take when returned by value.
    const MOST_ERROR_BYTES: usize = 128;

    #[test]
    fn session_failures_keep_their_rule_arguments_and_full_diagnostic() {
        let long_text = "unexpected \u{1d11e} bytes\n".repeat(MOST_ERROR_BYTES);
        let cases = [
            (SessionError::JobRunning, "jobRunning", json!({})),
            (
                SessionError::JobUnknown {
                    job: long_text.clone(),
                },
                "jobUnknown",
                json!({"job": long_text}),
            ),
            (
                SessionError::Panicked {
                    detail: long_text.clone().into(),
                },
                "panicked",
                json!({}),
            ),
        ];
        for (error, rule, args) in cases {
            let problem = LauncherError::session(&error);
            assert_eq!(error.rule(), rule);
            assert_eq!(problem.code, "internal");
            assert_eq!(problem.rule, rule);
            assert_eq!(serde_json::to_value(&problem.args).unwrap(), args);
            assert_eq!(problem.actions, [Action::CopyDetails]);
            assert_eq!(problem.changes, None);
            assert_eq!(problem.detail, error.to_string());
            if rule != "jobRunning" {
                assert!(problem.detail.ends_with(&long_text));
            }
            assert!(std::error::Error::source(&error).is_none());
        }
        assert!(size_of::<SessionError>() <= MOST_ERROR_BYTES);
        assert!(size_of::<LauncherError>() <= MOST_ERROR_BYTES);
    }

    #[test]
    fn held_jobs_offer_stop_without_claiming_a_change() {
        for (hold, code, rule, detail) in [
            (
                Hold::GameRunning,
                "game.running",
                "running",
                "Close the game before changing its installation",
            ),
            (
                Hold::LockBusy,
                "lock.busy",
                "busy",
                "Another job is using this installation",
            ),
        ] {
            let problem = LauncherError::hold(hold);
            assert_eq!(problem.code, code);
            assert_eq!(problem.rule, rule);
            assert!(problem.args.is_empty());
            assert_eq!(problem.actions, [Action::Stop]);
            assert_eq!(problem.changes, None);
            assert_eq!(problem.detail, detail);
        }
    }

    /// Synthetic findings, with their independent expected wire values.
    pub(crate) fn blocker_cases() -> Vec<(Blocker, Value)> {
        let path = PathBuf::from(r"C:\Users\Player\Games\Gauntlet Dark Legacy");
        let path_arg = json!({"path": path.to_str().unwrap()});
        vec![
            (
                Blocker::Unsupported {
                    native_machine: 0xAA64,
                },
                json!({
                    "code": "system.unsupported", "rule": "unsupported", "args": {"nativeMachine": 43620},
                }),
            ),
            (
                Blocker::AlphaName {
                    name: "installation.json",
                },
                json!({
                    "code": "folder.alphaInstall", "rule": "alphaName", "args": {"name": "installation.json"},
                }),
            ),
            (
                Blocker::Unreachable { path: path.clone() },
                json!({
                    "code": "folder.notDirectory", "rule": "unreachable", "args": path_arg,
                }),
            ),
            (
                Blocker::NotDirectory { path: path.clone() },
                json!({
                    "code": "folder.notDirectory", "rule": "notDirectory", "args": path_arg,
                }),
            ),
            (
                Blocker::Links { path: path.clone() },
                json!({
                    "code": "folder.links", "rule": "links", "args": path_arg,
                }),
            ),
            (
                Blocker::InsideInstallation { path: path.clone() },
                json!({
                    "code": "folder.insideInstallation", "rule": "insideInstallation", "args": path_arg,
                }),
            ),
            (
                Blocker::AlphaInstall {
                    markers: vec!["installation.json", ".gdl-update.lock"],
                },
                json!({
                    "code": "folder.alphaInstall", "rule": "alphaInstall",
                    "args": {"markers": "installation.json, .gdl-update.lock"},
                }),
            ),
            (
                Blocker::Collision {
                    names: vec!["Gauntlet".into(), "gauntlet.exe".into()],
                },
                json!({
                    "code": "folder.collision", "rule": "collision", "args": {"names": "Gauntlet, gauntlet.exe"},
                }),
            ),
            (
                Blocker::TooLong { units: 181 },
                json!({
                    "code": "path.tooLong", "rule": "tooLong", "args": {"units": 181, "limit": 180},
                }),
            ),
            (
                Blocker::NotWritable { path: path.clone() },
                json!({
                    "code": "folder.notWritable", "rule": "notWritable", "args": path_arg,
                }),
            ),
            (
                Blocker::IgnoresCase { path: path.clone() },
                json!({
                    "code": "folder.ignoresCase", "rule": "ignoresCase", "args": path_arg,
                }),
            ),
            (
                Blocker::Noexec { path },
                json!({
                    "code": "folder.noexec", "rule": "noexec", "args": path_arg,
                }),
            ),
            (
                Blocker::Space {
                    needed: 4096,
                    available: 2048,
                },
                json!({
                    "code": "space.insufficient", "rule": "space", "args": {"needed": 4096, "available": 2048},
                }),
            ),
        ]
    }

    /// Every kind of destination warning, without any system reads.
    pub(crate) fn warning_cases() -> Vec<(Warning, Value)> {
        let path = PathBuf::from(r"C:\Users\Player\Games\Gauntlet Dark Legacy");
        vec![
            (
                Warning::CloudSynced { path: path.clone() },
                json!({
                    "code": "folder.cloudSynced", "rule": "cloudSynced", "args": {"path": path.to_str().unwrap()},
                }),
            ),
            (
                Warning::Protected {
                    folder: KnownFolder::Documents,
                    path: path.clone(),
                },
                json!({
                    "code": "folder.protected", "rule": "protected",
                    "args": {"folder": "documents", "path": path.to_str().unwrap()},
                }),
            ),
            (
                Warning::NonAsciiOldWindows { build: 17763 },
                json!({
                    "code": "folder.nonAsciiOldWindows", "rule": "nonAsciiOldWindows", "args": {"build": 17763},
                }),
            ),
            (
                Warning::LegendsCopy {
                    expansion: Expansion::N64,
                    levels: PathBuf::from(r"C:\Users\Player\Games\Gauntlet Dark Legacy\n64"),
                },
                json!({
                    "code": "expansion.shadowed", "rule": "legendsCopy",
                    "args": {"expansion": "n64", "levels": r"C:\Users\Player\Games\Gauntlet Dark Legacy\n64"},
                }),
            ),
        ]
    }

    #[test]
    fn every_destination_refusal_builds_its_finding() {
        for (blocker, expected) in blocker_cases() {
            assert_eq!(
                serde_json::to_value(LauncherError::finding(&blocker)).unwrap(),
                expected
            );
        }
    }

    #[test]
    fn every_destination_warning_keeps_its_own_rule_and_values() {
        for (warning, expected) in warning_cases() {
            assert_eq!(
                serde_json::to_value(LauncherError::warning(&warning)).unwrap(),
                expected
            );
        }
        for (folder, name) in [
            (KnownFolder::Documents, "documents"),
            (KnownFolder::Desktop, "desktop"),
            (KnownFolder::Pictures, "pictures"),
            (KnownFolder::Videos, "videos"),
            (KnownFolder::Music, "music"),
        ] {
            let warning = Warning::Protected {
                folder,
                path: PathBuf::from("/synthetic"),
            };
            assert_eq!(
                LauncherError::warning(&warning).args["folder"],
                ArgValue::Text(name.into())
            );
        }
        let warning = Warning::LegendsCopy {
            expansion: Expansion::Dreamcast,
            levels: PathBuf::from("/synthetic/levels"),
        };
        assert_eq!(
            LauncherError::warning(&warning).args["expansion"],
            ArgValue::Text("dreamcast".into())
        );
    }

    #[test]
    fn byte_counts_keep_the_full_unsigned_range() {
        for number in [0, i64::MAX as u64, i64::MAX as u64 + 1, u64::MAX] {
            let finding = LauncherError::finding(&Blocker::Space {
                needed: number,
                available: number,
            });
            let value: Value =
                serde_json::from_str(&serde_json::to_string(&finding).unwrap()).unwrap();
            assert_eq!(value["args"]["needed"].as_u64(), Some(number));
            assert_eq!(value["args"]["available"].as_u64(), Some(number));
        }
        let value = serde_json::to_value(LauncherError::finding(&Blocker::TooLong {
            units: usize::MAX,
        }))
        .unwrap();
        assert_eq!(
            value["args"]["units"].as_u64(),
            Some(u64::try_from(usize::MAX).unwrap())
        );
        assert!(size_of::<LauncherError>() <= MOST_ERROR_BYTES);
    }

    #[cfg(windows)]
    #[test]
    fn paths_lose_their_verbatim_prefix() {
        for (path, expected) in [
            (r"\\?\C:\Games\ä", r"C:\Games\ä"),
            (r"\\?\UNC\server\share\ä", r"\\server\share\ä"),
        ] {
            let blocker = Blocker::Links {
                path: PathBuf::from(path),
            };
            let warning = Warning::CloudSynced {
                path: PathBuf::from(path),
            };
            assert_eq!(
                LauncherError::finding(&blocker).args["path"],
                ArgValue::Text(expected.into())
            );
            assert_eq!(
                LauncherError::warning(&warning).args["path"],
                ArgValue::Text(expected.into())
            );
        }
    }

    #[cfg(unix)]
    #[test]
    fn non_unicode_paths_are_lossy_display_text_only() {
        use std::ffi::OsString;
        use std::os::unix::ffi::OsStringExt;

        let path = PathBuf::from(OsString::from_vec(b"/synthetic/\xff".to_vec()));
        let blocker = Blocker::Links { path: path.clone() };
        let warning = Warning::CloudSynced { path };
        assert_eq!(
            LauncherError::finding(&blocker).args["path"],
            ArgValue::Text("/synthetic/\u{fffd}".into())
        );
        assert_eq!(
            LauncherError::warning(&warning).args["path"],
            ArgValue::Text("/synthetic/\u{fffd}".into())
        );
    }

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
