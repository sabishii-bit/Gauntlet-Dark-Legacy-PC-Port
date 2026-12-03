//! The inspected folder and its installation, with only the values the page needs.

use std::path::Path;

use gdl_install::{Access, Inspection, InstallationSummary, Relation};
use serde::Serialize;

use crate::headless::shown;

/// The folder's read-only inspection, independent of the library's serialized state files.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct InspectionView {
    pub path: String,
    pub state: &'static str,
    pub detail: Option<String>,
    pub alpha_markers: Vec<&'static str>,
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
            alpha_markers: inspection.alpha_markers.clone(),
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
    use gdl_extract::Expansion;
    use gdl_install::{Access, FolderState, Inspection, InstallationSummary, Relation};
    use gdl_release::Platform;
    use serde_json::{Value, json};

    use super::{InspectionView, InstallationView};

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
    fn every_folder_state_keeps_its_machine_name() {
        for (state, name) in [
            (FolderState::Absent, "absent"),
            (FolderState::NotDirectory, "notDirectory"),
            (FolderState::Links, "links"),
            (FolderState::Unreadable, "unreadable"),
            (FolderState::JournalUnreadable, "journalUnreadable"),
            (FolderState::AlphaInstall, "alphaInstall"),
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
                "alphaMarkers": ["installation.json"],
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
                "state": "absent", "detail": null, "alphaMarkers": [], "journals": [],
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
