//! The inspected folder and its installation, with only the values the page needs.

use std::collections::BTreeMap;
use std::path::Path;

use gdl_install::{Access, Inspection, InstallationSummary, ReceiptError, Relation};
use serde::Serialize;

use crate::codes::{self, ActionContext};
use crate::error::{ArgValue, LauncherError};
use crate::headless::shown;
use crate::mode::Mode;

/// What the page may do with a folder, together with the findings that decided it.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct FolderView {
    pub path: String,
    pub mode: Mode,
    pub problem: Option<LauncherError>,
    pub can_play: bool,
    pub can_change: bool,
    /// Home's toggle, only for an installation whose game hands its plain starts to the launcher.
    pub automatic_updates: Option<AutomaticUpdatesView>,
    pub installed_launcher: bool,
    pub cleanup_pending: bool,
    pub retry_after_ms: Option<u64>,
    pub suggested: Option<String>,
    pub folders: Option<FoldersView>,
    pub inspection: InspectionView,
}

/// Whether the game keeps itself up to date through the launcher, and whether this launcher may
/// change that here.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct AutomaticUpdatesView {
    pub on: bool,
    pub can_change: bool,
}

/// The locations an installation's page can show, with no save path when it could not be read.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct FoldersView {
    pub game: String,
    pub saves: Option<String>,
    pub settings: String,
}

impl LauncherError {
    /// Keeps a receipt refusal's own values when an inspection cannot carry them.
    pub(crate) fn receipt(error: &ReceiptError, context: ActionContext) -> Self {
        let args = match error {
            ReceiptError::Links { path } | ReceiptError::Io { path, .. } => {
                BTreeMap::from([("path", ArgValue::Text(shown(path)))])
            }
            ReceiptError::Unreadable { .. } => BTreeMap::new(),
            ReceiptError::Disagrees { field } => {
                BTreeMap::from([("field", ArgValue::Text((*field).into()))])
            }
            ReceiptError::OtherPlatform { platform } => {
                BTreeMap::from([("platform", ArgValue::Text(platform.as_str().into()))])
            }
            ReceiptError::GameMissing { executable } => {
                BTreeMap::from([("executable", ArgValue::Text(shown(executable)))])
            }
        };
        let code = codes::receipt(error);
        let rule = error.rule();
        Self {
            code,
            rule,
            args,
            changes: None,
            actions: codes::actions(code, rule, context).to_vec(),
            detail: error.to_string(),
        }
    }
}

/// The folder's read-only inspection, independent of the library's serialized state files.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct InspectionView {
    pub path: String,
    pub state: &'static str,
    pub detail: Option<String>,
    pub other_installer_markers: Vec<&'static str>,
    pub journals: Vec<String>,
    pub cleanup_pending: bool,
    pub expansion_jobs: Vec<&'static str>,
    pub unknown_names: Vec<String>,
    pub installation: Option<InstallationView>,
}

impl From<&Inspection> for InspectionView {
    fn from(inspection: &Inspection) -> Self {
        Self {
            path: shown(Path::new(&inspection.path)),
            state: inspection.state.as_str(),
            detail: inspection.detail.clone(),
            other_installer_markers: inspection.alpha_markers.clone(),
            journals: inspection.journals.clone(),
            cleanup_pending: inspection.cleanup_pending,
            expansion_jobs: inspection
                .expansion_jobs
                .iter()
                .map(|expansion| expansion.as_str())
                .collect(),
            unknown_names: inspection.unknown_names.clone(),
            installation: inspection.installation.as_ref().map(InstallationView::from),
        }
    }
}

/// The installation's identity and access, without its receipt or source-file inventory.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct InstallationView {
    pub version: String,
    pub commit: String,
    pub platform: &'static str,
    pub disc: Option<String>,
    pub disc_revision: Option<u8>,
    pub launcher: String,
    pub relation: &'static str,
    pub access: &'static str,
}

impl From<&InstallationSummary> for InstallationView {
    fn from(installation: &InstallationSummary) -> Self {
        Self {
            version: installation.version.clone(),
            commit: installation.commit.clone(),
            platform: installation.platform.as_str(),
            disc: installation.disc.clone(),
            disc_revision: installation.disc_revision,
            launcher: installation.launcher.clone(),
            relation: match installation.relation {
                Relation::Older => "older",
                Relation::Same => "same",
                Relation::Newer => "newer",
            },
            access: match installation.access {
                Access::Writable => "writable",
                Access::ReadOnly => "readOnly",
            },
        }
    }
}

#[cfg(test)]
mod tests {
    use std::io;
    use std::path::PathBuf;

    use gdl_extract::Expansion;
    use gdl_install::{
        Access, FolderState, Inspection, InstallationSummary, ReceiptError, Relation,
    };
    use gdl_release::Platform;
    use serde_json::{Value, json};

    use crate::codes::ActionContext;
    use crate::error::LauncherError;
    use crate::mode::Mode;

    use super::{AutomaticUpdatesView, FolderView, FoldersView, InspectionView, InstallationView};

    fn inspection(state: FolderState) -> Inspection {
        Inspection {
            path: "C:\\Users\\Player\\Games\\Gauntlet Dark Legacy".into(),
            state,
            detail: None,
            alpha_markers: Vec::new(),
            journals: Vec::new(),
            cleanup_pending: false,
            expansion_jobs: Vec::new(),
            unknown_names: Vec::new(),
            installation: None,
        }
    }

    fn installation() -> InstallationSummary {
        InstallationSummary {
            version: "1.0.1".into(),
            commit: "0123456789abcdef".into(),
            platform: Platform::WindowsX64,
            disc: Some("GUNE5D".into()),
            disc_revision: Some(1),
            launcher: "1.0.0-beta".into(),
            relation: Relation::Older,
            access: Access::ReadOnly,
        }
    }

    #[test]
    fn every_mode_has_its_wire_name() {
        for (mode, name) in [
            (Mode::Install, "install"),
            (Mode::Update, "update"),
            (Mode::OlderLauncher, "olderLauncher"),
            (Mode::Launch, "launch"),
            (Mode::Recover, "recover"),
            (Mode::Invalid, "invalid"),
            (Mode::OtherInstallerFolder, "otherInstallerFolder"),
        ] {
            assert_eq!(serde_json::to_value(mode).unwrap(), name);
        }
    }

    #[test]
    fn the_folder_view_has_only_its_documented_fields() {
        let source = inspection(FolderState::Absent);
        let path = source.path.clone();
        let error = ReceiptError::GameMissing {
            executable: PathBuf::from(r"C:\Games\Gauntlet Dark Legacy\gauntlet.exe"),
        };
        let view = FolderView {
            path: path.clone(),
            mode: Mode::Invalid,
            problem: Some(LauncherError::receipt(&error, ActionContext::Installation)),
            can_play: false,
            can_change: false,
            automatic_updates: Some(AutomaticUpdatesView {
                on: true,
                can_change: false,
            }),
            installed_launcher: true,
            cleanup_pending: true,
            retry_after_ms: Some(3000),
            suggested: Some(r"C:\Games\Gauntlet Dark Legacy (2)".into()),
            folders: Some(FoldersView {
                game: r"C:\Games\Gauntlet Dark Legacy".into(),
                saves: Some(r"C:\Games\Gauntlet Dark Legacy\saves".into()),
                settings: r"C:\Games\Gauntlet Dark Legacy\config".into(),
            }),
            inspection: InspectionView::from(&source),
        };
        assert_eq!(
            serde_json::to_value(view).unwrap(),
            json!({
                "path": path,
                "mode": "invalid",
                "problem": {
                    "code": "game.missing", "rule": "gameMissing",
                    "args": {"executable": r"C:\Games\Gauntlet Dark Legacy\gauntlet.exe"},
                    "actions": ["chooseFolder", "copyDetails"],
                    "detail": error.to_string(),
                },
                "canPlay": false,
                "canChange": false,
                "automaticUpdates": {"on": true, "canChange": false},
                "installedLauncher": true,
                "cleanupPending": true,
                "retryAfterMs": 3000,
                "suggested": r"C:\Games\Gauntlet Dark Legacy (2)",
                "folders": {
                    "game": r"C:\Games\Gauntlet Dark Legacy",
                    "saves": r"C:\Games\Gauntlet Dark Legacy\saves",
                    "settings": r"C:\Games\Gauntlet Dark Legacy\config",
                },
                "inspection": {
                    "path": path, "state": "absent", "detail": null,
                    "otherInstallerMarkers": [], "journals": [], "cleanupPending": false,
                    "expansionJobs": [], "unknownNames": [], "installation": null,
                },
            }),
        );
    }

    #[test]
    fn absent_folder_values_and_an_unknown_save_location_stay_null() {
        let source = inspection(FolderState::Empty);
        let path = source.path.clone();
        let view = FolderView {
            path: path.clone(),
            mode: Mode::Install,
            problem: None,
            can_play: false,
            can_change: false,
            automatic_updates: None,
            installed_launcher: false,
            cleanup_pending: false,
            retry_after_ms: None,
            suggested: None,
            folders: None,
            inspection: InspectionView::from(&source),
        };
        assert_eq!(
            serde_json::to_value(view).unwrap(),
            json!({
                "path": path, "mode": "install", "problem": null,
                "canPlay": false, "canChange": false, "automaticUpdates": null,
                "installedLauncher": false,
                "cleanupPending": false, "retryAfterMs": null, "suggested": null,
                "folders": null,
                "inspection": {
                    "path": path, "state": "empty", "detail": null,
                    "otherInstallerMarkers": [], "journals": [], "cleanupPending": false,
                    "expansionJobs": [], "unknownNames": [], "installation": null,
                },
            }),
        );
        assert_eq!(
            serde_json::to_value(FoldersView {
                game: "game".into(),
                saves: None,
                settings: "game/config".into(),
            })
            .unwrap(),
            json!({"game": "game", "saves": null, "settings": "game/config"}),
        );
    }

    #[test]
    fn every_receipt_refusal_keeps_its_rule_values_actions_and_detail() {
        let path = PathBuf::from(r"C:\Games\Gauntlet Dark Legacy\receipt.json");
        let executable = PathBuf::from(r"C:\Games\Gauntlet Dark Legacy\gauntlet.exe");
        let cases = [
            (
                ReceiptError::Links { path: path.clone() },
                "folder.links",
                "links",
                json!({"path": path.to_str().unwrap()}),
                json!(["retry", "copyDetails"]),
                json!(["chooseFolder", "useDefaultFolder"]),
            ),
            (
                ReceiptError::Unreadable {
                    detail: "receipt.json is not an object".into(),
                },
                "install.receiptInvalid",
                "unreadable",
                json!({}),
                json!(["chooseFolder", "copyDetails"]),
                json!(["chooseFolder", "copyDetails"]),
            ),
            (
                ReceiptError::Disagrees { field: "VERSION" },
                "install.receiptInvalid",
                "disagrees",
                json!({"field": "VERSION"}),
                json!(["chooseFolder", "copyDetails"]),
                json!(["chooseFolder", "copyDetails"]),
            ),
            (
                ReceiptError::OtherPlatform {
                    platform: Platform::LinuxX64,
                },
                "install.otherPlatform",
                "otherPlatform",
                json!({"platform": "linux-x64"}),
                json!(["chooseFolder", "copyDetails"]),
                json!(["chooseFolder", "copyDetails"]),
            ),
            (
                ReceiptError::GameMissing {
                    executable: executable.clone(),
                },
                "game.missing",
                "gameMissing",
                json!({"executable": executable.to_str().unwrap()}),
                json!(["chooseFolder", "copyDetails"]),
                json!(["chooseFolder", "copyDetails"]),
            ),
            (
                ReceiptError::Io {
                    path: path.clone(),
                    source: io::Error::from(io::ErrorKind::PermissionDenied),
                },
                "io.failed",
                "io",
                json!({"path": path.to_str().unwrap()}),
                json!(["retry", "copyDetails"]),
                json!(["retry", "copyDetails"]),
            ),
        ];
        for (error, code, rule, args, installed_actions, destination_actions) in cases {
            for (context, actions) in [
                (ActionContext::Installation, installed_actions),
                (ActionContext::Destination, destination_actions),
            ] {
                assert_eq!(
                    serde_json::to_value(LauncherError::receipt(&error, context)).unwrap(),
                    json!({
                        "code": code, "rule": rule, "args": args,
                        "actions": actions, "detail": error.to_string(),
                    }),
                    "{rule}: {context:?}",
                );
            }
        }
    }

    /// Exercises every receipt argument that names a path without opening that path.
    fn assert_receipt_path(path: &str, expected: &str) {
        let path = PathBuf::from(path);
        for (error, name) in [
            (ReceiptError::Links { path: path.clone() }, "path"),
            (
                ReceiptError::Io {
                    path: path.clone(),
                    source: io::Error::from(io::ErrorKind::PermissionDenied),
                },
                "path",
            ),
            (ReceiptError::GameMissing { executable: path }, "executable"),
        ] {
            let value =
                serde_json::to_value(LauncherError::receipt(&error, ActionContext::Installation))
                    .unwrap();
            assert_eq!(value["args"], json!({(name): expected}));
            assert_eq!(value["detail"], error.to_string());
        }
    }

    #[cfg(windows)]
    #[test]
    fn receipt_path_arguments_lose_their_verbatim_prefix() {
        for (path, expected) in [
            (r"\\?\C:\Games\game", r"C:\Games\game"),
            (r"\\?\UNC\server\share\game", r"\\server\share\game"),
        ] {
            assert_receipt_path(path, expected);
        }
    }

    #[cfg(not(windows))]
    #[test]
    fn receipt_path_arguments_keep_backslashes_in_unix_names() {
        assert_receipt_path(r"/tmp/\\?\game", r"/tmp/\\?\game");
    }

    #[test]
    fn every_folder_state_keeps_its_machine_name() {
        for (state, name) in [
            (FolderState::Absent, "absent"),
            (FolderState::NotDirectory, "notDirectory"),
            (FolderState::Links, "links"),
            (FolderState::Unreadable, "unreadable"),
            (FolderState::JournalUnreadable, "journalUnreadable"),
            (FolderState::OtherInstaller, "otherInstaller"),
            (FolderState::Empty, "empty"),
            (FolderState::NotInstalled, "notInstalled"),
            (FolderState::Pending, "pending"),
            (FolderState::Installed, "installed"),
            (FolderState::ReceiptInvalid, "receiptInvalid"),
            (FolderState::OtherPlatform, "otherPlatform"),
            (FolderState::GameMissing, "gameMissing"),
            (FolderState::NewerLauncher, "newerLauncher"),
        ] {
            let view = InspectionView::from(&inspection(state));
            assert_eq!(serde_json::to_value(view).unwrap()["state"], name);
        }
    }

    #[test]
    fn the_inspection_owns_only_its_documented_fields() {
        let mut source = inspection(FolderState::NewerLauncher);
        source.detail = Some("receipt.json: minLauncher 9.0.0, schema 1".into());
        source.alpha_markers = vec!["installation.json"];
        source.journals = vec!["update.json".into()];
        source.cleanup_pending = true;
        source.expansion_jobs = vec![Expansion::N64, Expansion::Dreamcast];
        source.unknown_names = vec!["future-state.json".into()];
        source.installation = Some(installation());
        let view = InspectionView::from(&source);
        source.path.clear();
        source.detail = None;
        source.alpha_markers.clear();
        source.journals.clear();
        source.expansion_jobs.clear();
        source.unknown_names.clear();
        source.installation = None;
        assert_eq!(
            serde_json::to_value(view).unwrap(),
            json!({
                "path": "C:\\Users\\Player\\Games\\Gauntlet Dark Legacy",
                "state": "newerLauncher",
                "detail": "receipt.json: minLauncher 9.0.0, schema 1",
                "otherInstallerMarkers": ["installation.json"],
                "journals": ["update.json"],
                "cleanupPending": true,
                "expansionJobs": ["n64", "dreamcast"],
                "unknownNames": ["future-state.json"],
                "installation": {
                    "version": "1.0.1", "commit": "0123456789abcdef",
                    "platform": "windows-x64", "disc": "GUNE5D", "discRevision": 1,
                    "launcher": "1.0.0-beta", "relation": "older", "access": "readOnly",
                },
            }),
        );
    }

    #[test]
    fn absent_details_and_installations_stay_null() {
        assert_eq!(
            serde_json::to_value(InspectionView::from(&inspection(FolderState::Absent))).unwrap(),
            json!({
                "path": "C:\\Users\\Player\\Games\\Gauntlet Dark Legacy",
                "state": "absent", "detail": null, "otherInstallerMarkers": [], "journals": [],
                "cleanupPending": false, "expansionJobs": [], "unknownNames": [],
                "installation": null,
            }),
        );
        let mut source = installation();
        source.disc = None;
        source.disc_revision = None;
        let value = serde_json::to_value(InstallationView::from(&source)).unwrap();
        assert_eq!(value["disc"], Value::Null);
        assert_eq!(value["discRevision"], Value::Null);
        assert_eq!(value.as_object().unwrap().len(), 8);
    }

    #[test]
    fn the_installations_platform_relation_and_access_are_independent() {
        let mut source = installation();
        for (platform, platform_name) in [
            (Platform::WindowsX64, "windows-x64"),
            (Platform::LinuxX64, "linux-x64"),
        ] {
            for (relation, relation_name) in [
                (Relation::Older, "older"),
                (Relation::Same, "same"),
                (Relation::Newer, "newer"),
            ] {
                for (access, access_name) in [
                    (Access::Writable, "writable"),
                    (Access::ReadOnly, "readOnly"),
                ] {
                    source.platform = platform;
                    source.relation = relation;
                    source.access = access;
                    let value = serde_json::to_value(InstallationView::from(&source)).unwrap();
                    assert_eq!(value["platform"], platform_name);
                    assert_eq!(value["relation"], relation_name);
                    assert_eq!(value["access"], access_name);
                }
            }
        }
    }

    #[cfg(windows)]
    #[test]
    fn inspection_paths_lose_their_verbatim_prefix() {
        for (path, expected) in [
            (
                r"\\?\C:\Games\Gauntlet Dark Legacy",
                r"C:\Games\Gauntlet Dark Legacy",
            ),
            (r"\\?\UNC\server\share\game", r"\\server\share\game"),
        ] {
            let mut source = inspection(FolderState::Absent);
            source.path = path.into();
            assert_eq!(InspectionView::from(&source).path, expected);
        }
    }

    #[cfg(not(windows))]
    #[test]
    fn a_backslash_in_a_unix_name_is_preserved() {
        let mut source = inspection(FolderState::Absent);
        source.path = r"/tmp/\\?\game".into();
        assert_eq!(InspectionView::from(&source).path, source.path);
    }
}
