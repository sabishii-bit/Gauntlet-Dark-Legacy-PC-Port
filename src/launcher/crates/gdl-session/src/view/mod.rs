//! The page's values, copied explicitly from library reports so stored state never leaks into IPC.

pub mod expansion;
pub mod folder;
pub mod game;
pub mod input;
pub mod install;
pub mod message;
pub mod recovery;
pub mod update;

use std::collections::BTreeMap;

use serde::Serialize;

use crate::error::ArgValue;

/// A destination blocker or warning, with the values its words take.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Finding {
    pub code: &'static str,
    pub rule: &'static str,
    pub args: BTreeMap<&'static str, ArgValue>,
}

#[cfg(test)]
pub(crate) mod tests {
    use std::collections::BTreeMap;
    use std::fs;
    use std::path::PathBuf;

    use gdl_install::{
        Access, DestinationReport, FolderState, Inspection, InstallationSummary, Relation,
    };
    use gdl_release::Platform;
    use serde_json::{Value, json};

    use crate::error::tests::{blocker_cases, warning_cases};
    use crate::error::{Action, ArgValue, ChangesView, LauncherError};

    use super::folder::{InspectionView, InstallationView};
    use super::input::{
        ChangeRequestView, ExpansionId, LocationKind, PrefsPatch, Purpose, Slot, TreeNameView,
        UpdateFrom,
    };
    use super::install::InstallStatus;

    /// A display path only; no test opens it.
    const FOLDER: &str = r"C:\Users\Player\Games\Gauntlet Dark Legacy";
    const GOLDEN: &str = include_str!("../../tests/data/ipc-shapes.json");

    /// A destination report that also carries private probe details the page must not receive.
    pub(crate) fn destination() -> DestinationReport {
        DestinationReport {
            path: PathBuf::from(FOLDER),
            exists: Some(true),
            nearest_existing: Some(PathBuf::from(FOLDER)),
            available_bytes: Some(2048),
            root_utf16: Some(48),
            probe: None,
            noexec: None,
            blockers: blocker_cases()
                .into_iter()
                .map(|(value, _)| value)
                .collect(),
            warnings: warning_cases()
                .into_iter()
                .map(|(value, _)| value)
                .collect(),
            components: Vec::new(),
            onedrive_variables: vec![("OneDrive".into(), PathBuf::from("/private/cloud"))],
            cloud_roots: vec![PathBuf::from("/private/cloud")],
        }
    }

    /// A complete synthetic library inspection, with no stored receipt passed to the view.
    pub(crate) fn inspection() -> Inspection {
        Inspection {
            path: FOLDER.into(),
            state: FolderState::NewerLauncher,
            detail: Some("receipt.json: minLauncher 9.0.0, schema 1".into()),
            alpha_markers: vec!["installation.json"],
            journals: vec!["update.json".into()],
            cleanup_pending: true,
            expansion_jobs: gdl_extract::Expansion::ALL.to_vec(),
            unknown_names: vec!["future-state.json".into()],
            installation: Some(InstallationSummary {
                version: "1.0.1".into(),
                commit: "0123456789abcdef".into(),
                platform: Platform::WindowsX64,
                disc: None,
                disc_revision: None,
                launcher: "1.0.0-beta".into(),
                relation: Relation::Older,
                access: Access::ReadOnly,
            }),
        }
    }

    fn shapes() -> Value {
        let inspection = inspection();
        let destination = destination();
        let mut install = InstallStatus::from_reports(&inspection, &destination);
        // The golden's display path is Windows text even when the test runs on Linux.
        install.suggested = Some(format!(r"{FOLDER}\Gauntlet Dark Legacy"));
        install.volume = Some("C:".into());
        let error = LauncherError {
            code: "space.insufficient",
            rule: "space",
            args: BTreeMap::from([
                ("needed", ArgValue::Number(4096)),
                ("available", ArgValue::Number(2048)),
            ]),
            changes: Some(ChangesView::RolledBack),
            actions: vec![Action::ChooseFolder, Action::Retry],
            detail: "Not enough free disk space for the installation".into(),
        };
        let findings: BTreeMap<_, _> = destination
            .blockers
            .iter()
            .map(|blocker| (blocker.rule(), LauncherError::finding(blocker)))
            .chain(
                destination
                    .warnings
                    .iter()
                    .map(|warning| (warning.rule(), LauncherError::warning(warning))),
            )
            .collect();
        let mut shapes = json!({
            "LauncherError": error,
            "Finding": findings,
            "InspectionView": InspectionView::from(&inspection),
            "InstallationView": InstallationView::from(inspection.installation.as_ref().unwrap()),
            "InstallStatus": install,
            "Purpose": [Purpose::Installation, Purpose::InstallDestination],
            "Slot": [Slot::Gamecube, Slot::N64, Slot::Dreamcast],
            "LocationKind": [
                LocationKind::GameFolder, LocationKind::Saves, LocationKind::Settings,
                LocationKind::GameLog, LocationKind::LauncherLogs,
            ],
            "PrefsPatch": [
                PrefsPatch::default(),
                PrefsPatch { text_size: Some(1.0) },
                PrefsPatch { text_size: Some(1.25) },
                PrefsPatch { text_size: Some(1.5) },
                PrefsPatch { text_size: Some(1.75) },
                PrefsPatch { text_size: Some(2.0) },
            ],
            "UpdateFrom": [UpdateFrom::Auto, UpdateFrom::Offered],
            "ExpansionId": [ExpansionId::N64, ExpansionId::Dreamcast],
            "TreeNameView": [TreeNameView::On, TreeNameView::Off],
            "ChangeRequestView": [
                ChangeRequestView::Remove,
                ChangeRequestView::Keep { tree: TreeNameView::On },
                ChangeRequestView::Keep { tree: TreeNameView::Off },
                ChangeRequestView::Enable { enabled: true },
                ChangeRequestView::Enable { enabled: false },
                ChangeRequestView::Check { tree: None },
                ChangeRequestView::Check { tree: Some(TreeNameView::On) },
                ChangeRequestView::Check { tree: Some(TreeNameView::Off) },
                ChangeRequestView::Forget,
                ChangeRequestView::Adopt,
            ],
            "JobEvent": crate::job::tests::event_shapes(),
            "arguments": arguments(),
        });
        shapes["arguments"]
            .as_array_mut()
            .unwrap()
            .extend(read_arguments().as_array().unwrap().iter().cloned());
        for views in [
            super::install::tests::plan_shapes(),
            super::install::tests::read_shapes(),
            super::recovery::tests::shapes(),
            super::update::tests::shapes(),
            super::expansion::tests::shapes(),
            super::game::tests::shapes(),
            super::message::tests::shapes(),
            crate::session::tests::shapes(),
        ] {
            for (name, view) in views.as_object().unwrap() {
                assert!(
                    shapes
                        .as_object_mut()
                        .unwrap()
                        .insert(name.clone(), view.clone())
                        .is_none(),
                    "a wire shape is named twice: {name}"
                );
            }
        }
        shapes
    }

    fn arguments() -> Value {
        json!([
            {"command": "session_open", "args": {}},
            {"command": "ui_ready", "args": {}},
            {"command": "selfcheck_states", "args": {}},
            {"command": "selfcheck_layout", "args": {"width": 1080.0, "height": 700.0, "zoom": 1.0}},
            {"command": "selfcheck_report", "args": {"report": {
                "checks": [{"id": "synthetic", "passed": true, "detail": ""}],
                "origin": "tauri://localhost",
                "media": {"forcedColors": false, "prefersContrast": "no-preference", "reducedMotion": false, "colorScheme": "light"},
                "elapsedMs": 1,
            }}},
            {"command": "folder_open", "args": {"path": FOLDER, "purpose": Purpose::Installation}},
            {"command": "folder_open", "args": {"path": FOLDER, "purpose": Purpose::InstallDestination}},
            {"command": "pick_source", "args": {"slot": Slot::Gamecube}},
            {"command": "pick_source", "args": {"slot": Slot::N64}},
            {"command": "pick_source", "args": {"slot": Slot::Dreamcast}},
            {"command": "source_identify", "args": {"path": r"C:\Dumps\synthetic.iso", "slot": Slot::Gamecube}},
            {"command": "plan_install", "args": {"source": r"C:\Dumps\synthetic.iso", "folder": FOLDER}},
            {"command": "plan_recover", "args": {"folder": FOLDER}},
            {"command": "update_check", "args": {"folder": FOLDER, "force": false}},
            {"command": "update_check", "args": {"folder": null, "force": true}},
            {"command": "plan_update", "args": {"folder": FOLDER, "from": UpdateFrom::Auto}},
            {"command": "plan_update", "args": {"folder": FOLDER, "from": UpdateFrom::Offered}},
            {"command": "release_notes", "args": {"version": "1.0.1", "cachedOnly": false}},
            {"command": "release_notes", "args": {"version": "1.0.1", "cachedOnly": true}},
            {"command": "expansions_status", "args": {"folder": FOLDER}},
            {"command": "plan_expansion", "args": {"folder": FOLDER, "platform": ExpansionId::N64, "source": "/synthetic/dump.z64"}},
            {"command": "plan_expansion", "args": {"folder": FOLDER, "platform": ExpansionId::Dreamcast, "source": "/synthetic/disc.gdi"}},
            {"command": "plan_expansion_change", "args": {"folder": FOLDER, "platform": ExpansionId::N64, "request": ChangeRequestView::Remove}},
            {"command": "plan_expansion_change", "args": {"folder": FOLDER, "platform": ExpansionId::Dreamcast, "request": ChangeRequestView::Keep { tree: TreeNameView::On }}},
            {"command": "plan_expansion_change", "args": {"folder": FOLDER, "platform": ExpansionId::Dreamcast, "request": ChangeRequestView::Keep { tree: TreeNameView::Off }}},
            {"command": "plan_expansion_change", "args": {"folder": FOLDER, "platform": ExpansionId::N64, "request": ChangeRequestView::Enable { enabled: true }}},
            {"command": "plan_expansion_change", "args": {"folder": FOLDER, "platform": ExpansionId::N64, "request": ChangeRequestView::Enable { enabled: false }}},
            {"command": "plan_expansion_change", "args": {"folder": FOLDER, "platform": ExpansionId::N64, "request": ChangeRequestView::Check { tree: None }}},
            {"command": "plan_expansion_change", "args": {"folder": FOLDER, "platform": ExpansionId::N64, "request": ChangeRequestView::Check { tree: Some(TreeNameView::On) }}},
            {"command": "plan_expansion_change", "args": {"folder": FOLDER, "platform": ExpansionId::N64, "request": ChangeRequestView::Check { tree: Some(TreeNameView::Off) }}},
            {"command": "plan_expansion_change", "args": {"folder": FOLDER, "platform": ExpansionId::N64, "request": ChangeRequestView::Forget}},
            {"command": "plan_expansion_change", "args": {"folder": FOLDER, "platform": ExpansionId::Dreamcast, "request": ChangeRequestView::Adopt}},
            {"command": "job_start", "args": {"planId": "p-1", "events": "__CHANNEL__:1"}},
            {"command": "job_cancel", "args": {"jobId": "j-1"}},
            {"command": "job_attach", "args": {"jobId": "j-1", "events": "__CHANNEL__:2"}},
            {"command": "game_launch", "args": {"folder": FOLDER}},
            {"command": "game_status", "args": {}},
            {"command": "window_minimize", "args": {}},
            {"command": "window_close", "args": {}},
            {"command": "window_drag", "args": {}},
            {"command": "launch_settings_set", "args": {"folder": FOLDER, "automaticUpdates": false}},
            {"command": "set_mod_folder", "args": {"folder": FOLDER, "chosen": FOLDER}},
        ])
    }

    fn read_arguments() -> Value {
        json!([
            {"command": "install_default", "args": {}},
            {"command": "install_inspect", "args": {"path": FOLDER}},
            {"command": "install_locate", "args": {}},
            {"command": "pick_folder", "args": {}},
            {"command": "pick_mod_folder", "args": {}},
            {"command": "open_installed_launcher", "args": {"folder": FOLDER}},
            {"command": "open_location", "args": {"kind": LocationKind::GameFolder, "folder": FOLDER}},
            {"command": "open_location", "args": {"kind": LocationKind::Saves, "folder": FOLDER}},
            {"command": "open_location", "args": {"kind": LocationKind::Settings, "folder": FOLDER}},
            {"command": "open_location", "args": {"kind": LocationKind::GameLog, "folder": FOLDER}},
            {"command": "open_location", "args": {"kind": LocationKind::LauncherLogs, "folder": FOLDER}},
            {"command": "open_link", "args": {"id": "project"}},
            {"command": "open_link", "args": {"id": "releases"}},
            {"command": "open_link", "args": {"id": "webview2"}},
            {"command": "open_link", "args": {"id": "webview2Standalone"}},
            {"command": "diagnostics_copy", "args": {"folder": FOLDER, "lastError": {
                "code": "io.failed", "rule": "io", "args": {}, "actions": ["copyDetails"],
                "detail": "Synthetic read failure",
            }}},
            {"command": "diagnostics_copy", "args": {"folder": null, "lastError": null}},
            {"command": "license_texts", "args": {}},
            {"command": "disc_icon", "args": {"folder": FOLDER}},
            {"command": "prefs_set", "args": {"patch": PrefsPatch::default()}},
            {"command": "prefs_set", "args": {"patch": PrefsPatch { text_size: Some(1.25) }}},
        ])
    }

    #[test]
    fn the_shapes_are_the_committed_golden() {
        let actual = format!("{}\n", serde_json::to_string_pretty(&shapes()).unwrap());
        if actual != GOLDEN {
            let target = std::env::var_os("CARGO_TARGET_DIR")
                .map(PathBuf::from)
                .unwrap_or_else(|| {
                    PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../../../../build/launcher")
                });
            fs::create_dir_all(&target).unwrap();
            let path = target.join("ipc-shapes.new.json");
            fs::write(&path, actual).unwrap();
            panic!("IPC shapes differ; inspect {}", path.display());
        }
    }

    #[test]
    fn every_input_deserialises_from_the_golden() {
        let golden: Value = serde_json::from_str(GOLDEN).unwrap();
        for value in golden["Purpose"].as_array().unwrap() {
            let read: Purpose = serde_json::from_value(value.clone()).unwrap();
            assert_eq!(serde_json::to_value(read).unwrap(), *value);
        }
        for value in golden["Slot"].as_array().unwrap() {
            let read: Slot = serde_json::from_value(value.clone()).unwrap();
            assert_eq!(serde_json::to_value(read).unwrap(), *value);
        }
        for value in golden["LocationKind"].as_array().unwrap() {
            let read: LocationKind = serde_json::from_value(value.clone()).unwrap();
            assert_eq!(serde_json::to_value(read).unwrap(), *value);
        }
        for value in golden["PrefsPatch"].as_array().unwrap() {
            let read: PrefsPatch = serde_json::from_value(value.clone()).unwrap();
            assert_eq!(serde_json::to_value(read).unwrap(), *value);
        }
        for value in golden["UpdateFrom"].as_array().unwrap() {
            let read: UpdateFrom = serde_json::from_value(value.clone()).unwrap();
            assert_eq!(serde_json::to_value(read).unwrap(), *value);
        }
        for value in golden["ExpansionId"].as_array().unwrap() {
            let read: ExpansionId = serde_json::from_value(value.clone()).unwrap();
            assert_eq!(serde_json::to_value(read).unwrap(), *value);
        }
        for value in golden["TreeNameView"].as_array().unwrap() {
            let read: TreeNameView = serde_json::from_value(value.clone()).unwrap();
            assert_eq!(serde_json::to_value(read).unwrap(), *value);
        }
        for value in golden["ChangeRequestView"].as_array().unwrap() {
            let read: ChangeRequestView = serde_json::from_value(value.clone()).unwrap();
            assert_eq!(serde_json::to_value(read).unwrap(), *value);
        }
        for call in golden["arguments"].as_array().unwrap() {
            let args = call["args"].as_object().unwrap();
            let keys: Vec<_> = args.keys().map(String::as_str).collect();
            match call["command"].as_str().unwrap() {
                "session_open" | "ui_ready" | "selfcheck_states" | "game_status"
                | "install_default" | "install_locate" | "pick_folder" | "pick_mod_folder"
                | "license_texts" | "window_minimize" | "window_close" | "window_drag" => {
                    assert!(keys.is_empty());
                }
                "selfcheck_layout" => {
                    assert_eq!(keys, ["height", "width", "zoom"]);
                    for key in ["height", "width", "zoom"] {
                        let _: f64 = serde_json::from_value(args[key].clone()).unwrap();
                    }
                }
                "selfcheck_report" => {
                    assert_eq!(keys, ["report"]);
                    let report = args["report"].as_object().unwrap();
                    let keys: Vec<_> = report.keys().map(String::as_str).collect();
                    assert_eq!(keys, ["checks", "elapsedMs", "media", "origin"]);
                }
                "install_inspect" => {
                    assert_eq!(keys, ["path"]);
                    let _: String = serde_json::from_value(args["path"].clone()).unwrap();
                }
                "folder_open" => {
                    assert_eq!(keys, ["path", "purpose"]);
                    assert!(args["path"].is_string());
                    let read: Purpose = serde_json::from_value(args["purpose"].clone()).unwrap();
                    assert_eq!(serde_json::to_value(read).unwrap(), args["purpose"]);
                }
                command @ ("pick_source" | "source_identify") => {
                    if command == "pick_source" {
                        assert_eq!(keys, ["slot"]);
                    } else {
                        assert_eq!(keys, ["path", "slot"]);
                        assert!(args["path"].is_string());
                    }
                    let read: Slot = serde_json::from_value(args["slot"].clone()).unwrap();
                    assert_eq!(serde_json::to_value(read).unwrap(), args["slot"]);
                }
                "plan_install" => {
                    assert_eq!(keys, ["folder", "source"]);
                    for key in ["folder", "source"] {
                        let _: String = serde_json::from_value(args[key].clone()).unwrap();
                    }
                }
                "plan_recover"
                | "expansions_status"
                | "game_launch"
                | "open_installed_launcher"
                | "disc_icon" => {
                    assert_eq!(keys, ["folder"]);
                    let _: String = serde_json::from_value(args["folder"].clone()).unwrap();
                }
                "open_location" => {
                    assert_eq!(keys, ["folder", "kind"]);
                    let _: String = serde_json::from_value(args["folder"].clone()).unwrap();
                    let read: LocationKind = serde_json::from_value(args["kind"].clone()).unwrap();
                    assert_eq!(serde_json::to_value(read).unwrap(), args["kind"]);
                }
                "open_link" => {
                    assert_eq!(keys, ["id"]);
                    let id: String = serde_json::from_value(args["id"].clone()).unwrap();
                    assert!(crate::links::link_url(&id).is_some());
                }
                "diagnostics_copy" => {
                    assert_eq!(keys, ["folder", "lastError"]);
                    let _: Option<String> = serde_json::from_value(args["folder"].clone()).unwrap();
                    let _: Option<Value> =
                        serde_json::from_value(args["lastError"].clone()).unwrap();
                }
                "prefs_set" => {
                    assert_eq!(keys, ["patch"]);
                    let read: PrefsPatch = serde_json::from_value(args["patch"].clone()).unwrap();
                    assert_eq!(serde_json::to_value(read).unwrap(), args["patch"]);
                }
                command @ ("plan_expansion" | "plan_expansion_change") => {
                    let extra = if command == "plan_expansion" {
                        "source"
                    } else {
                        "request"
                    };
                    assert_eq!(keys, ["folder", "platform", extra]);
                    let _: String = serde_json::from_value(args["folder"].clone()).unwrap();
                    let platform: ExpansionId =
                        serde_json::from_value(args["platform"].clone()).unwrap();
                    assert_eq!(serde_json::to_value(platform).unwrap(), args["platform"]);
                    if command == "plan_expansion" {
                        let _: String = serde_json::from_value(args["source"].clone()).unwrap();
                    } else {
                        let request: ChangeRequestView =
                            serde_json::from_value(args["request"].clone()).unwrap();
                        assert_eq!(serde_json::to_value(request).unwrap(), args["request"]);
                    }
                }
                "set_mod_folder" => {
                    assert_eq!(keys, ["chosen", "folder"]);
                    let _: String = serde_json::from_value(args["folder"].clone()).unwrap();
                    let _: Option<String> = serde_json::from_value(args["chosen"].clone()).unwrap();
                }
                "launch_settings_set" => {
                    assert_eq!(keys, ["automaticUpdates", "folder"]);
                    let _: String = serde_json::from_value(args["folder"].clone()).unwrap();
                    let _: bool = serde_json::from_value(args["automaticUpdates"].clone()).unwrap();
                }
                "update_check" => {
                    assert_eq!(keys, ["folder", "force"]);
                    let _: Option<String> = serde_json::from_value(args["folder"].clone()).unwrap();
                    let _: bool = serde_json::from_value(args["force"].clone()).unwrap();
                }
                "plan_update" => {
                    assert_eq!(keys, ["folder", "from"]);
                    let _: String = serde_json::from_value(args["folder"].clone()).unwrap();
                    let read: UpdateFrom = serde_json::from_value(args["from"].clone()).unwrap();
                    assert_eq!(serde_json::to_value(read).unwrap(), args["from"]);
                }
                "release_notes" => {
                    assert_eq!(keys, ["cachedOnly", "version"]);
                    let _: bool = serde_json::from_value(args["cachedOnly"].clone()).unwrap();
                    let _: String = serde_json::from_value(args["version"].clone()).unwrap();
                }
                "job_cancel" => {
                    assert_eq!(keys, ["jobId"]);
                    let _: String = serde_json::from_value(args["jobId"].clone()).unwrap();
                }
                command @ ("job_start" | "job_attach") => {
                    let id = if command == "job_start" {
                        "planId"
                    } else {
                        "jobId"
                    };
                    assert_eq!(keys, ["events", id]);
                    let _: String = serde_json::from_value(args[id].clone()).unwrap();
                    let events: String = serde_json::from_value(args["events"].clone()).unwrap();
                    let _: u32 = events
                        .strip_prefix("__CHANNEL__:")
                        .unwrap()
                        .parse()
                        .unwrap();
                }
                command => panic!("No input reader for {command}"),
            }
        }
    }
}
