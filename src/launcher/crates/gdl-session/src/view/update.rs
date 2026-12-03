//! Update offers, plans and results without exposing a release's download URLs or stored state.

use std::collections::BTreeMap;
use std::path::Path;

use gdl_install::{FileChanges, RetiredCopy, SourceSummary, UpdateNotice, UpdatePlan};
use serde::Serialize;

use crate::codes;
use crate::error::{ArgValue, LauncherError};
use crate::headless::shown;
use crate::job::{Notice, NoticeSource, PhaseSpec};

/// The update available to this folder, or why this launcher offers none.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(
    tag = "kind",
    rename_all = "camelCase",
    rename_all_fields = "camelCase"
)]
pub enum UpdateOffer {
    None,
    Bundled {
        version: String,
    },
    Release {
        version: String,
        tag: String,
        download_bytes: u64,
        date: Option<String>,
    },
    Offered {
        version: String,
        path: String,
    },
    OlderLauncher {
        installed: String,
    },
}

/// The last check's public answer; a usable bundled update may accompany a feed error.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct UpdateStatus {
    pub folder: Option<String>,
    pub installed: Option<String>,
    pub running: String,
    pub offer: UpdateOffer,
    pub checked_at: Option<String>,
    pub kept: bool,
    pub rate_limited_until: Option<String>,
    pub error: Option<LauncherError>,
}

/// A source's display summary, without download locations or a mutable library handle.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(
    tag = "kind",
    rename_all = "camelCase",
    rename_all_fields = "camelCase"
)]
pub enum UpdatePlanSource {
    Bundled { file_bytes: u64 },
    Release { tag: String, download_bytes: u64 },
    Offered { path: String, file_bytes: u64 },
}

/// The counts of runtime names affected by a plan or a completed update.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct FileChangesView {
    pub added: usize,
    pub replaced: usize,
    pub removed: usize,
    pub unchanged: usize,
}

impl From<&FileChanges> for FileChangesView {
    fn from(changes: &FileChanges) -> Self {
        Self {
            added: changes.added.len(),
            replaced: changes.replaced.len(),
            removed: changes.removed.len(),
            unchanged: changes.unchanged,
        }
    }
}

/// The previous launcher copy's disposition, with its internal retired name kept private.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub enum RetiredCopyView {
    NotMoved,
    Removed,
    Left,
}

impl From<&RetiredCopy> for RetiredCopyView {
    fn from(retired: &RetiredCopy) -> Self {
        match retired {
            RetiredCopy::NotMoved => Self::NotMoved,
            RetiredCopy::Removed => Self::Removed,
            RetiredCopy::Left { .. } => Self::Left,
        }
    }
}

/// The held update's confirmation data, with uncertain download facts left absent.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct UpdatePlanView {
    pub plan_id: String,
    pub folder: String,
    pub from: String,
    pub to: String,
    pub source: UpdatePlanSource,
    pub changes: Option<FileChangesView>,
    pub needed_bytes: Option<u64>,
    pub recovery_pending: bool,
    pub cleanup_pending: bool,
    pub phases: Vec<PhaseSpec>,
}

impl UpdatePlanView {
    /// Copies the library's judgment, naming an offered file only when it supplied the plan.
    pub fn from_plan(
        plan_id: String,
        plan: &UpdatePlan,
        offered: Option<&Path>,
        phases: Vec<PhaseSpec>,
    ) -> Self {
        let source = match &plan.source {
            SourceSummary::Bundled { file_len } => match offered {
                Some(path) => UpdatePlanSource::Offered {
                    path: shown(path),
                    file_bytes: *file_len,
                },
                None => UpdatePlanSource::Bundled {
                    file_bytes: *file_len,
                },
            },
            SourceSummary::Release {
                tag,
                download_bytes,
            } => UpdatePlanSource::Release {
                tag: tag.clone(),
                download_bytes: *download_bytes,
            },
        };
        Self {
            plan_id,
            folder: shown(&plan.root),
            from: plan.from.to_string(),
            to: plan.to.to_string(),
            source,
            changes: plan.changes.as_ref().map(FileChangesView::from),
            needed_bytes: plan.needed_bytes,
            recovery_pending: plan.recovery_pending,
            cleanup_pending: plan.cleanup_pending,
            phases,
        }
    }
}

/// Bounded plain-text lists from the release the page asked to read.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct ReleaseNotes {
    pub version: String,
    pub date: Option<String>,
    pub added: Vec<String>,
    pub fixed: Vec<String>,
}

impl From<&UpdateNotice> for Notice {
    fn from(notice: &UpdateNotice) -> Self {
        let (args, detail) = match notice {
            UpdateNotice::ProbeFailed {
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
            UpdateNotice::CleanupLeft { detail } => (BTreeMap::new(), Some(detail.to_string())),
        };
        Self {
            source: NoticeSource::Update,
            rule: notice.rule(),
            code: codes::update_notice(notice),
            args,
            detail,
        }
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use gdl_files::{PAYLOAD_NAMES, RelPath};
    use gdl_install::{ExpansionRecovery, Recovered, RecoveryOutcome, UpdateRecovery};
    use gdl_release::Version;
    use serde_json::{Value, json};

    use crate::job::JobResult;
    use crate::plans::update_phases;
    use crate::view::recovery::RecoveredView;

    use super::*;

    const FOLDER: &str = r"C:\Users\Player\Games\Gauntlet Dark Legacy";
    const OFFERED: &str = r"C:\Downloads\GauntletDarkLegacy-new-launcher.exe";
    const DATE: &str = "2026-12-01T12:00:00Z";

    fn changes() -> FileChanges {
        let name = |value| RelPath::parse(value, &PAYLOAD_NAMES).unwrap();
        FileChanges {
            added: vec![name("data/added.json")],
            replaced: vec![name("build-info.json"), name("data/changed.json")],
            removed: vec![name("data/removed.json")],
            unchanged: 4,
        }
    }

    fn plan(source: SourceSummary) -> UpdatePlan {
        UpdatePlan {
            root: FOLDER.into(),
            from: Version::parse("1.0.0-beta").unwrap(),
            to: Version::parse("1.0.1").unwrap(),
            source,
            changes: Some(changes()),
            needed_bytes: Some(4096),
            recovery_pending: false,
            cleanup_pending: false,
        }
    }

    fn nothing() -> Box<RecoveredView> {
        Box::new(RecoveredView::from(&Recovered {
            install: RecoveryOutcome::Nothing,
            update: UpdateRecovery::Nothing,
            n64: ExpansionRecovery::Nothing,
            dreamcast: ExpansionRecovery::Nothing,
            swept: Vec::new(),
            left: Vec::new(),
        }))
    }

    fn notices() -> Vec<Notice> {
        [
            UpdateNotice::ProbeFailed {
                status: Some(3),
                first_line: Some("synthetic game".into()),
                stderr_tail: "synthetic probe output".into(),
                start_error: Some("synthetic start refusal".into()),
            },
            UpdateNotice::CleanupLeft {
                detail: "synthetic cleanup refused".into(),
            },
        ]
        .iter()
        .map(Notice::from)
        .collect()
    }

    /// A successful update result shared with the terminal event golden.
    pub(crate) fn updated() -> JobResult {
        JobResult::Updated {
            folder: FOLDER.into(),
            from: "1.0.0-beta".into(),
            to: "1.0.1".into(),
            changes: FileChangesView::from(&changes()),
            retired: RetiredCopyView::Left,
            probed: true,
            recovered: nothing(),
            notices: notices(),
            hand_over: true,
        }
    }

    /// A current installation still reports the recovery its update first performed.
    pub(crate) fn already_current() -> JobResult {
        JobResult::AlreadyCurrent {
            folder: FOLDER.into(),
            version: "1.0.1".into(),
            recovered: nothing(),
            hand_over: false,
        }
    }

    fn already_current_restored() -> JobResult {
        JobResult::AlreadyCurrent {
            folder: FOLDER.into(),
            version: "1.0.1".into(),
            recovered: Box::new(RecoveredView::from(&Recovered {
                install: RecoveryOutcome::Nothing,
                update: UpdateRecovery::RolledBack {
                    kept: Vec::new(),
                    launcher_restored: true,
                },
                n64: ExpansionRecovery::Nothing,
                dreamcast: ExpansionRecovery::Nothing,
                swept: Vec::new(),
                left: Vec::new(),
            })),
            hand_over: true,
        }
    }

    /// Every new update shape is checked by the shared IPC golden.
    pub(crate) fn shapes() -> Value {
        let offers = vec![
            UpdateOffer::None,
            UpdateOffer::Bundled {
                version: "1.0.1".into(),
            },
            UpdateOffer::Release {
                version: "1.0.1".into(),
                tag: "v1.0.1".into(),
                download_bytes: 2048,
                date: Some(DATE.into()),
            },
            UpdateOffer::Offered {
                version: "1.0.1".into(),
                path: OFFERED.into(),
            },
            UpdateOffer::OlderLauncher {
                installed: "1.0.1".into(),
            },
        ];
        let bundled = plan(SourceSummary::Bundled { file_len: 1024 });
        let release = UpdatePlan {
            changes: None,
            needed_bytes: None,
            recovery_pending: true,
            cleanup_pending: true,
            ..plan(SourceSummary::Release {
                tag: "v1.0.1".into(),
                download_bytes: 2048,
            })
        };
        json!({
            "UpdateOffer": offers,
            "UpdateStatus": UpdateStatus {
                folder: Some(FOLDER.into()), installed: Some("1.0.0-beta".into()),
                running: "1.0.0-beta".into(), offer: offers[2].clone(),
                checked_at: Some(DATE.into()), kept: true, rate_limited_until: None, error: None,
            },
            "UpdatePlanView": [
                UpdatePlanView::from_plan("p-3".into(), &bundled, None, update_phases(false)),
                UpdatePlanView::from_plan("p-4".into(), &release, None, update_phases(true)),
                UpdatePlanView::from_plan("p-5".into(), &bundled, Some(Path::new(OFFERED)), update_phases(false)),
            ],
            "ReleaseNotes": ReleaseNotes {
                version: "1.0.1".into(), date: Some(DATE.into()),
                added: vec!["A synthetic addition".into()], fixed: vec!["A synthetic fix".into()],
            },
            "UpdateNotice": notices(),
            "RetiredCopyView": [RetiredCopyView::NotMoved, RetiredCopyView::Removed, RetiredCopyView::Left],
            "Updated": updated(),
            "AlreadyCurrent": already_current(),
            "AlreadyCurrentRestored": already_current_restored(),
        })
    }

    #[test]
    fn plan_views_keep_unknown_facts_absent_and_name_the_given_source() {
        let mut library = plan(SourceSummary::Bundled { file_len: 123 });
        let view = UpdatePlanView::from_plan("p-3".into(), &library, None, Vec::new());
        assert_eq!(
            view.changes,
            Some(FileChangesView {
                added: 1,
                replaced: 2,
                removed: 1,
                unchanged: 4
            })
        );
        assert_eq!(view.source, UpdatePlanSource::Bundled { file_bytes: 123 });
        assert_eq!(view.needed_bytes, Some(4096));
        let offered =
            UpdatePlanView::from_plan("p-4".into(), &library, Some(Path::new(OFFERED)), Vec::new());
        assert_eq!(
            offered.source,
            UpdatePlanSource::Offered {
                path: OFFERED.into(),
                file_bytes: 123
            }
        );
        library.source = SourceSummary::Release {
            tag: "v1.0.1".into(),
            download_bytes: 456,
        };
        library.changes = None;
        library.needed_bytes = None;
        let view = UpdatePlanView::from_plan("p-5".into(), &library, None, Vec::new());
        let json = serde_json::to_value(view).unwrap();
        assert!(json["changes"].is_null() && json["neededBytes"].is_null());
        assert_eq!(
            json["source"],
            json!({"kind":"release", "tag":"v1.0.1", "downloadBytes":456})
        );
    }

    #[test]
    fn notices_keep_the_probe_reason_and_omit_missing_values() {
        let full = notices();
        assert_eq!(full[0].source, NoticeSource::Update);
        assert_eq!(full[0].code, "game.probeFailed");
        assert_eq!(
            full[0].args["startError"],
            ArgValue::Text("synthetic start refusal".into())
        );
        assert_eq!(full[1].code, "io.failed");
        assert_eq!(full[1].detail.as_deref(), Some("synthetic cleanup refused"));
        let absent = Notice::from(&UpdateNotice::ProbeFailed {
            status: None,
            first_line: None,
            stderr_tail: String::new(),
            start_error: None,
        });
        assert_eq!(
            absent.args,
            BTreeMap::from([("stderrTail", ArgValue::Text(String::new()))])
        );
        assert!(absent.detail.is_none());
    }

    #[test]
    fn a_retired_copys_private_name_never_reaches_the_page() {
        for (value, expected) in [
            (RetiredCopy::NotMoved, "notMoved"),
            (RetiredCopy::Removed, "removed"),
            (
                RetiredCopy::Left {
                    name: "private-retired-name".into(),
                },
                "left",
            ),
        ] {
            assert_eq!(
                serde_json::to_value(RetiredCopyView::from(&value)).unwrap(),
                expected
            );
        }
    }
}
