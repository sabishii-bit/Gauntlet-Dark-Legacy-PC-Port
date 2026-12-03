//! The page's values, copied explicitly from library reports so stored state never leaks into IPC.

pub mod expansion;
pub mod folder;
pub mod game;
pub mod input;
pub mod install;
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
    use super::input::{ChangeRequestView, ExpansionId, Purpose, Slot, TreeNameView, UpdateFrom};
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
            "InstallStatus": InstallStatus::from_reports(&inspection, &destination),
            "Purpose": [Purpose::Installation, Purpose::InstallDestination],
            "Slot": [Slot::Gamecube, Slot::N64, Slot::Dreamcast],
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
            "arguments": [
                {"command": "session_open", "args": {}},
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
                {"command": "release_notes", "args": {"version": "1.0.1"}},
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
            ],
        });
        for views in [
            super::install::tests::plan_shapes(),
            super::recovery::tests::shapes(),
            super::update::tests::shapes(),
            super::expansion::tests::shapes(),
            super::game::tests::shapes(),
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
                "session_open" | "game_status" => assert!(keys.is_empty()),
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
                "plan_recover" | "expansions_status" | "game_launch" => {
                    assert_eq!(keys, ["folder"]);
                    let _: String = serde_json::from_value(args["folder"].clone()).unwrap();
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
                    assert_eq!(keys, ["version"]);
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
