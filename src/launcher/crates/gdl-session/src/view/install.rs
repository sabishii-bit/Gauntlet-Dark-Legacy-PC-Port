//! The destination's inspection and findings as the install page reads them.

use gdl_install::{DestinationReport, Inspection};
use serde::Serialize;

use crate::error::LauncherError;
use crate::headless::shown;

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

#[cfg(test)]
mod tests {
    use serde_json::{Value, json};

    use crate::view::tests::{destination, inspection};

    use super::InstallStatus;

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
}
