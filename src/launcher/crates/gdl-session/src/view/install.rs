//! The destination's inspection and findings as the install page reads them.

use std::collections::BTreeMap;
use std::path::Path;

use gdl_install::{
    DestinationReport, DiscSummary, Inspection, InstallNotice, InstallPlan, RuntimeSummary,
};
use serde::Serialize;

use crate::codes;
use crate::error::{ArgValue, LauncherError};
use crate::headless::shown;
use crate::job::{Notice, NoticeSource, PhaseSpec};

use super::{Finding, folder::InspectionView};

/// A destination's current findings; readiness means no blocker was found, not a held plan.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct InstallStatus {
    pub path: String,
    pub inspection: InspectionView,
    pub blockers: Vec<Finding>,
    pub warnings: Vec<Finding>,
    pub available_bytes: Option<u64>,
    pub ready: bool,
}

impl InstallStatus {
    /// Copies the inspection and judging of the same destination without looking at it again.
    pub fn from_reports(inspection: &Inspection, destination: &DestinationReport) -> Self {
        Self {
            path: shown(&destination.path),
            inspection: InspectionView::from(inspection),
            blockers: destination
                .blockers
                .iter()
                .map(LauncherError::finding)
                .collect(),
            warnings: destination
                .warnings
                .iter()
                .map(LauncherError::warning)
                .collect(),
            available_bytes: destination.available_bytes,
            ready: destination.blockers.is_empty(),
        }
    }
}

/// The install's held plan, with only the facts the confirmation page needs.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct InstallPlanView {
    pub plan_id: String,
    pub destination: String,
    pub launcher_version: String,
    pub roots: Vec<String>,
    pub disc: DiscSummaryView,
    pub runtime: RuntimeSummaryView,
    pub launcher_bytes: u64,
    pub needed_bytes: u64,
    pub available_bytes: Option<u64>,
    pub volume: Option<String>,
    pub blockers: Vec<Finding>,
    pub warnings: Vec<Finding>,
    pub ready: bool,
    pub phases: Vec<PhaseSpec>,
}

impl InstallPlanView {
    /// Copies the plan's findings and inventories, keeping the underlying plan on the Rust side.
    pub fn from_plan(plan_id: String, plan: &InstallPlan, phases: Vec<PhaseSpec>) -> Self {
        Self {
            plan_id,
            destination: shown(&plan.destination),
            launcher_version: plan.launcher_version.clone(),
            roots: plan.roots.iter().map(|root| root.as_str().into()).collect(),
            disc: DiscSummaryView::from(&plan.disc),
            runtime: RuntimeSummaryView::from(&plan.runtime),
            launcher_bytes: plan.launcher_bytes,
            needed_bytes: plan.needed_bytes,
            available_bytes: plan.destination_report.available_bytes,
            volume: volume_shown(&plan.destination),
            blockers: plan.blockers.iter().map(LauncherError::finding).collect(),
            warnings: plan.warnings.iter().map(LauncherError::warning).collect(),
            ready: plan.is_ready(),
            phases,
        }
    }
}

/// The disc's copied trees, counted without exposing its file inventory.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct DiscSummaryView {
    pub container: &'static str,
    pub revision: u8,
    pub folders: usize,
    pub files: usize,
    pub bytes: u64,
}

impl From<&DiscSummary> for DiscSummaryView {
    fn from(summary: &DiscSummary) -> Self {
        Self {
            container: summary.container.as_str(),
            revision: summary.revision,
            folders: summary.folders,
            files: summary.files,
            bytes: summary.bytes,
        }
    }
}

/// The bundled runtime's release identity and uncompressed file counts.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct RuntimeSummaryView {
    pub version: String,
    pub commit: String,
    pub platform: &'static str,
    pub files: usize,
    pub bytes: u64,
}

impl From<&RuntimeSummary> for RuntimeSummaryView {
    fn from(summary: &RuntimeSummary) -> Self {
        Self {
            version: summary.version.clone(),
            commit: summary.commit.clone(),
            platform: summary.platform.as_str(),
            files: summary.files,
            bytes: summary.bytes,
        }
    }
}

impl From<&InstallNotice> for Notice {
    fn from(notice: &InstallNotice) -> Self {
        let (args, detail) = match notice {
            InstallNotice::ProbeFailed {
                status,
                first_line,
                stderr_tail,
                start_error,
            } => {
                let mut args =
                    BTreeMap::from([("stderrTail", ArgValue::Text(stderr_tail.clone()))]);
                if let Some(status) = status {
                    args.insert("status", ArgValue::Number(i64::from(*status)));
                }
                if let Some(first_line) = first_line {
                    args.insert("firstLine", ArgValue::Text(first_line.clone()));
                }
                if let Some(start_error) = start_error {
                    args.insert("startError", ArgValue::Text(start_error.to_string()));
                }
                (args, None)
            }
            InstallNotice::NotRecorded { detail } | InstallNotice::CleanupLeft { detail } => {
                (BTreeMap::new(), Some(detail.to_string()))
            }
        };
        Self {
            source: NoticeSource::Install,
            rule: notice.rule(),
            code: codes::notice(notice),
            args,
            detail,
        }
    }
}

/// The drive, share or mount point named by a space line, without changing the path's spelling.
pub fn volume_shown(path: &Path) -> Option<String> {
    if !path.is_absolute() {
        return None;
    }
    #[cfg(windows)]
    {
        use std::path::{Component, Prefix};

        let Component::Prefix(prefix) = path.components().next()? else {
            return None;
        };
        match prefix.kind() {
            Prefix::Disk(drive) | Prefix::VerbatimDisk(drive) => {
                Some(format!("{}:", char::from(drive)))
            }
            Prefix::UNC(_, _) | Prefix::VerbatimUNC(_, _) => {
                Some(shown(Path::new(prefix.as_os_str())))
            }
            _ => None,
        }
    }
    #[cfg(unix)]
    {
        use std::fs;
        use std::io::ErrorKind;
        use std::os::unix::fs::MetadataExt;

        let mut nearest = None;
        for ancestor in path.ancestors() {
            match fs::metadata(ancestor) {
                Ok(metadata) if metadata.is_dir() => {
                    nearest = Some((ancestor, metadata.dev()));
                    break;
                }
                Ok(_) => {}
                Err(error)
                    if matches!(error.kind(), ErrorKind::NotFound | ErrorKind::NotADirectory) => {}
                Err(_) => return None,
            }
        }
        let (mut mount, device) = nearest?;
        while let Some(parent) = mount.parent() {
            let metadata = fs::metadata(parent).ok()?;
            if !metadata.is_dir() || metadata.dev() != device {
                break;
            }
            mount = parent;
        }
        Some(shown(mount))
    }
    #[cfg(not(any(windows, unix)))]
    {
        None
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use std::path::Path;

    use gdl_files::{PAYLOAD_NAMES, RelPath};
    use gdl_install::{DiscSummary, InstallNotice, InstallPlan, RuntimeSummary};
    use gdl_media::Container;
    use gdl_release::Platform;
    use serde_json::{Value, json};

    use crate::error::ArgValue;
    use crate::job::{Notice, NoticeSource, PhaseSpec, Unit};
    use crate::view::tests::{destination, inspection};

    use super::{InstallPlanView, InstallStatus, volume_shown};

    fn plan() -> InstallPlan {
        let report = destination();
        InstallPlan {
            destination: report.path.clone(),
            launcher_version: "1.0.1".into(),
            roots: ["Gauntlet", "carddemo", "config", "data", "saves"]
                .map(|name| RelPath::parse(name, &PAYLOAD_NAMES).unwrap())
                .to_vec(),
            disc: DiscSummary {
                container: Container::GameCubeCiso,
                revision: 1,
                folders: 3,
                files: 7,
                bytes: 4096,
            },
            runtime: RuntimeSummary {
                version: "1.0.1".into(),
                commit: "0123456789abcdef".into(),
                platform: Platform::WindowsX64,
                files: 12,
                bytes: 8192,
            },
            launcher_bytes: 1024,
            needed_bytes: 13_312,
            blockers: report.blockers.clone(),
            warnings: report.warnings.clone(),
            destination_report: report,
        }
    }

    fn phases() -> Vec<PhaseSpec> {
        vec![PhaseSpec {
            id: "copyDiscFiles",
            unit: Unit::Bytes,
            cancellable: true,
            bytes: Some(4096),
        }]
    }

    fn notices() -> Vec<InstallNotice> {
        vec![
            InstallNotice::ProbeFailed {
                status: Some(2),
                first_line: Some("synthetic game version".into()),
                stderr_tail: "synthetic probe refused".into(),
                start_error: None,
            },
            InstallNotice::ProbeFailed {
                status: None,
                first_line: None,
                stderr_tail: String::new(),
                start_error: Some("synthetic game did not start".into()),
            },
            InstallNotice::NotRecorded {
                detail: "The record refused the completed installation".into(),
            },
            InstallNotice::CleanupLeft {
                detail: "The committed install's staging could not be removed".into(),
            },
        ]
    }

    /// Fixed display-only values keep the plan and every install notice in the shared golden.
    pub(crate) fn plan_shapes() -> Value {
        let mut view = InstallPlanView::from_plan("p-1".into(), &plan(), phases());
        // The golden's path names no test file and has the same display volume on both systems.
        view.volume = Some("C:".into());
        json!({
            "InstallPlanView": view,
            "InstallNotice": notices().iter().map(Notice::from).collect::<Vec<_>>(),
        })
    }

    #[test]
    fn only_blockers_refuse_the_destination() {
        let inspection = inspection();
        let mut report = destination();
        assert!(!InstallStatus::from_reports(&inspection, &report).ready);
        report.blockers.clear();
        let view = InstallStatus::from_reports(&inspection, &report);
        assert!(view.ready);
        assert!(!view.warnings.is_empty());
        report.warnings.clear();
        report.available_bytes = None;
        let value =
            serde_json::to_value(InstallStatus::from_reports(&inspection, &report)).unwrap();
        assert_eq!(value["ready"], true);
        assert_eq!(value["availableBytes"], Value::Null);
    }

    #[test]
    fn findings_stay_in_order_and_private_probe_values_stay_out() {
        let report = destination();
        let view = InstallStatus::from_reports(&inspection(), &report);
        assert_eq!(
            view.blockers
                .iter()
                .map(|finding| finding.rule)
                .collect::<Vec<_>>(),
            report
                .blockers
                .iter()
                .map(|blocker| blocker.rule())
                .collect::<Vec<_>>()
        );
        assert_eq!(
            view.warnings
                .iter()
                .map(|finding| finding.rule)
                .collect::<Vec<_>>(),
            report
                .warnings
                .iter()
                .map(|warning| warning.rule())
                .collect::<Vec<_>>()
        );
        let value = serde_json::to_value(view).unwrap();
        let keys: Vec<_> = value
            .as_object()
            .unwrap()
            .keys()
            .map(String::as_str)
            .collect();
        assert_eq!(
            keys,
            [
                "availableBytes",
                "blockers",
                "inspection",
                "path",
                "ready",
                "warnings"
            ]
        );
        assert_eq!(value["availableBytes"], json!(2048));
        assert!(!value.to_string().contains("/private/cloud"));
    }

    #[test]
    fn the_plan_carries_its_own_findings_and_only_its_public_counts() {
        let mut plan = plan();
        let view = InstallPlanView::from_plan("p-3".into(), &plan, phases());
        assert_eq!(view.plan_id, "p-3");
        assert_eq!(
            view.roots,
            ["Gauntlet", "carddemo", "config", "data", "saves"]
        );
        assert_eq!(view.disc.container, "gameCubeCiso");
        assert_eq!(view.disc.revision, 1);
        assert_eq!(view.disc.folders, 3);
        assert_eq!(view.disc.files, 7);
        assert_eq!(view.disc.bytes, 4096);
        assert_eq!(view.runtime.version, "1.0.1");
        assert_eq!(view.runtime.commit, "0123456789abcdef");
        assert_eq!(view.runtime.platform, "windows-x64");
        assert_eq!(view.runtime.files, 12);
        assert_eq!(view.runtime.bytes, 8192);
        assert_eq!(view.launcher_bytes, 1024);
        assert_eq!(view.needed_bytes, 13_312);
        assert_eq!(view.available_bytes, Some(2048));
        assert_eq!(view.phases, phases());
        assert!(!view.ready);
        assert_eq!(view.blockers.len(), plan.blockers.len());
        assert_eq!(view.warnings.len(), plan.warnings.len());
        let value = serde_json::to_value(view).unwrap();
        assert_eq!(value.as_object().unwrap().len(), 14);
        assert!(!value.to_string().contains("/private/cloud"));
        assert!(value.get("destinationReport").is_none());

        // A plan's top-level findings are authoritative even when its raw report keeps others.
        plan.blockers.clear();
        plan.destination_report.available_bytes = None;
        let view = InstallPlanView::from_plan("p-4".into(), &plan, phases());
        assert!(view.ready);
        assert!(view.blockers.is_empty());
        assert!(!view.warnings.is_empty());
        assert_eq!(view.available_bytes, None);
    }

    #[test]
    fn install_notices_preserve_optional_probe_values_and_full_diagnostics() {
        let detail = "synthetic diagnostic context ".repeat(30);
        let notice = InstallNotice::ProbeFailed {
            status: Some(-1),
            first_line: Some(String::new()),
            stderr_tail: detail.clone(),
            start_error: Some(detail.clone().into()),
        };
        let view = Notice::from(&notice);
        assert_eq!(view.source, NoticeSource::Install);
        assert_eq!(view.code, "game.probeFailed");
        assert_eq!(view.rule, "probeFailed");
        assert_eq!(view.args["status"], ArgValue::Number(-1));
        assert_eq!(view.args["firstLine"], ArgValue::Text(String::new()));
        assert_eq!(view.args["stderrTail"], ArgValue::Text(detail.clone()));
        assert_eq!(view.args["startError"], ArgValue::Text(detail.clone()));
        assert_eq!(view.detail, None);

        let no_status = Notice::from(&InstallNotice::ProbeFailed {
            status: None,
            first_line: None,
            stderr_tail: String::new(),
            start_error: None,
        });
        assert_eq!(no_status.args.len(), 1);
        assert_eq!(no_status.args["stderrTail"], ArgValue::Text(String::new()));
        let value = serde_json::to_value(no_status).unwrap();
        assert!(value.get("detail").is_none());
        for (notice, rule) in [
            (
                InstallNotice::NotRecorded {
                    detail: detail.clone().into(),
                },
                "notRecorded",
            ),
            (
                InstallNotice::CleanupLeft {
                    detail: detail.clone().into(),
                },
                "cleanupLeft",
            ),
        ] {
            let view = Notice::from(&notice);
            assert_eq!(view.code, "io.failed");
            assert_eq!(view.rule, rule);
            assert!(view.args.is_empty());
            assert_eq!(view.detail.as_deref(), Some(detail.as_str()));
        }
    }

    #[test]
    fn a_relative_volume_is_not_resolved_against_the_working_directory() {
        for path in ["", "game", "../game"] {
            assert_eq!(volume_shown(Path::new(path)), None);
        }
    }

    #[cfg(windows)]
    #[test]
    fn the_volume_is_the_native_drive_or_share_without_a_verbatim_prefix() {
        for (path, expected) in [
            (r"C:\Games\Gauntlet Dark Legacy", "C:"),
            (r"\\?\C:\Games\Gauntlet Dark Legacy", "C:"),
            (r"\\server\share\game", r"\\server\share"),
            (r"\\?\UNC\server\share\game", r"\\server\share"),
        ] {
            assert_eq!(volume_shown(Path::new(path)).as_deref(), Some(expected));
        }
        for path in [r"C:game", r"\game", r"\\.\COM1"] {
            assert_eq!(volume_shown(Path::new(path)), None);
        }
    }

    #[cfg(unix)]
    #[test]
    fn an_unmade_destination_shows_its_existing_folders_mount_point() {
        use std::fs;
        use std::os::unix::fs::MetadataExt;

        let temp = tempfile::tempdir().unwrap();
        let missing = temp.path().join("unmade").join("game");
        let mount = volume_shown(&missing).unwrap();
        assert_eq!(volume_shown(temp.path()), Some(mount.clone()));
        let mounted = Path::new(&mount);
        assert!(temp.path().starts_with(mounted));
        let device = fs::metadata(temp.path()).unwrap().dev();
        assert_eq!(fs::metadata(mounted).unwrap().dev(), device);
        if let Some(parent) = mounted.parent() {
            assert_ne!(fs::metadata(parent).unwrap().dev(), device);
        }
        assert!(!missing.exists());
    }
}
