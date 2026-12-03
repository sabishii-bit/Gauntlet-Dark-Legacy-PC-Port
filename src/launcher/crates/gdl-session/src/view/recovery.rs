//! The recovery's public outcomes, without the receipts or journals that decided them.

use std::collections::BTreeMap;

use gdl_install::{ExpansionRecovery, Recovered, RecoveryOutcome, UpdateRecovery};
use serde::Serialize;

use crate::codes::{self, ActionContext};
use crate::error::{ChangesView, LauncherError};
use crate::job::PhaseSpec;

/// The recovery a page can start for a folder whose unfinished work was inspected.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct RecoverPlanView {
    pub plan_id: String,
    pub folder: String,
    pub journals: Vec<String>,
    pub phases: Vec<PhaseSpec>,
}

/// What each recovery part did, and whether it needs a result page before the folder reopens.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct RecoveredView {
    pub install: InstallRecoveryView,
    pub update: UpdateRecoveryView,
    pub n64: ExpansionRecoveryView,
    pub dreamcast: ExpansionRecoveryView,
    pub swept: Vec<String>,
    pub left: Vec<String>,
    pub worth_telling: bool,
}

impl From<&Recovered> for RecoveredView {
    fn from(recovered: &Recovered) -> Self {
        let install = InstallRecoveryView::from(&recovered.install);
        let update = UpdateRecoveryView::from(&recovered.update);
        let n64 = ExpansionRecoveryView::from(&recovered.n64);
        let dreamcast = ExpansionRecoveryView::from(&recovered.dreamcast);
        let worth_telling = install.worth_telling()
            || update.worth_telling()
            || n64.worth_telling()
            || dreamcast.worth_telling();
        Self {
            install,
            update,
            n64,
            dreamcast,
            swept: recovered.swept.clone(),
            left: recovered.left.clone(),
            worth_telling,
        }
    }
}

/// A fresh install's recovery reports its release, never the receipt's private state.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(
    tag = "kind",
    rename_all = "camelCase",
    rename_all_fields = "camelCase"
)]
pub enum InstallRecoveryView {
    Nothing,
    RolledBack { kept: Vec<String> },
    Finished { version: String },
    CleanedUp,
    AbandonedRemoved,
}

impl InstallRecoveryView {
    fn worth_telling(&self) -> bool {
        matches!(
            self,
            Self::RolledBack { .. } | Self::Finished { .. } | Self::AbandonedRemoved
        )
    }
}

impl From<&RecoveryOutcome> for InstallRecoveryView {
    fn from(outcome: &RecoveryOutcome) -> Self {
        match outcome {
            RecoveryOutcome::Nothing => Self::Nothing,
            RecoveryOutcome::RolledBack { kept } => Self::RolledBack { kept: kept.clone() },
            RecoveryOutcome::Finished { receipt } => Self::Finished {
                version: receipt.version.clone(),
            },
            RecoveryOutcome::CleanedUp => Self::CleanedUp,
            RecoveryOutcome::AbandonedRemoved => Self::AbandonedRemoved,
        }
    }
}

/// An update's recovery keeps the restored-launcher flag needed for a hand-over.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(
    tag = "kind",
    rename_all = "camelCase",
    rename_all_fields = "camelCase"
)]
pub enum UpdateRecoveryView {
    Nothing,
    RolledBack {
        kept: Vec<String>,
        launcher_restored: bool,
    },
    Finished,
    CleanedUp,
    CleanupLeft {
        detail: String,
    },
}

impl UpdateRecoveryView {
    fn worth_telling(&self) -> bool {
        matches!(self, Self::RolledBack { .. } | Self::Finished)
    }
}

impl From<&UpdateRecovery> for UpdateRecoveryView {
    fn from(outcome: &UpdateRecovery) -> Self {
        match outcome {
            UpdateRecovery::Nothing => Self::Nothing,
            UpdateRecovery::RolledBack {
                kept,
                launcher_restored,
            } => Self::RolledBack {
                kept: kept.clone(),
                launcher_restored: *launcher_restored,
            },
            UpdateRecovery::Finished => Self::Finished,
            UpdateRecovery::CleanedUp => Self::CleanedUp,
            UpdateRecovery::CleanupLeft { detail } => Self::CleanupLeft {
                detail: detail.to_string(),
            },
        }
    }
}

/// One expansion's recovery can be refused while the installation and other expansion go on.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(
    tag = "kind",
    rename_all = "camelCase",
    rename_all_fields = "camelCase"
)]
pub enum ExpansionRecoveryView {
    Nothing,
    RolledBack { kept: Vec<String> },
    Finished,
    CleanedUp,
    CleanupLeft { detail: String },
    Refused { error: LauncherError },
}

impl ExpansionRecoveryView {
    fn worth_telling(&self) -> bool {
        matches!(
            self,
            Self::RolledBack { .. } | Self::Finished | Self::Refused { .. }
        )
    }
}

impl From<&ExpansionRecovery> for ExpansionRecoveryView {
    fn from(outcome: &ExpansionRecovery) -> Self {
        match outcome {
            ExpansionRecovery::Nothing => Self::Nothing,
            ExpansionRecovery::RolledBack { kept } => Self::RolledBack { kept: kept.clone() },
            ExpansionRecovery::Finished => Self::Finished,
            ExpansionRecovery::CleanedUp => Self::CleanedUp,
            ExpansionRecovery::CleanupLeft { detail } => Self::CleanupLeft {
                detail: detail.to_string(),
            },
            ExpansionRecovery::Refused { refusal, detail } => {
                let code = codes::expansion_refusal(*refusal);
                let rule = refusal.rule();
                Self::Refused {
                    error: LauncherError {
                        code,
                        rule,
                        args: BTreeMap::new(),
                        changes: Some(ChangesView::Kept),
                        actions: codes::actions(code, rule, ActionContext::Installation).to_vec(),
                        detail: detail.to_string(),
                    },
                }
            }
        }
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use gdl_install::{InstalledLauncher, Receipt, expansions::ExpansionRefusal};
    use serde_json::{Value, json};

    use crate::error::Action;
    use crate::job::Unit;

    use super::*;

    /// A receipt with extra values that no recovery result is allowed to expose.
    fn receipt() -> Receipt {
        Receipt {
            schema: 1,
            min_launcher: "1.0.0-beta".into(),
            version: "1.0.1".into(),
            commit: "0123456789abcdef".into(),
            platform: "windows-x64".into(),
            disc: "GUNE5D".into(),
            disc_revision: 0,
            build_info_sha256: "1".repeat(64),
            installed_digests: BTreeMap::new(),
            disc_icon: None,
            launcher: InstalledLauncher {
                name: "GauntletDarkLegacy-Launcher.exe".into(),
                sha256: "2".repeat(64),
                other: serde_json::Map::from_iter([("private".into(), json!(true))]),
            },
            other: serde_json::Map::from_iter([("private".into(), json!(true))]),
        }
    }

    fn nothing() -> Recovered {
        Recovered {
            install: RecoveryOutcome::Nothing,
            update: UpdateRecovery::Nothing,
            n64: ExpansionRecovery::Nothing,
            dreamcast: ExpansionRecovery::Nothing,
            swept: Vec::new(),
            left: Vec::new(),
        }
    }

    fn install_outcomes() -> Vec<RecoveryOutcome> {
        vec![
            RecoveryOutcome::Nothing,
            RecoveryOutcome::RolledBack {
                kept: vec!["saves".into()],
            },
            RecoveryOutcome::Finished {
                receipt: Box::new(receipt()),
            },
            RecoveryOutcome::CleanedUp,
            RecoveryOutcome::AbandonedRemoved,
        ]
    }

    fn update_outcomes() -> Vec<UpdateRecovery> {
        vec![
            UpdateRecovery::Nothing,
            UpdateRecovery::RolledBack {
                kept: vec!["data/new-folder".into()],
                launcher_restored: true,
            },
            UpdateRecovery::Finished,
            UpdateRecovery::CleanedUp,
            UpdateRecovery::CleanupLeft {
                detail: "Could not remove the update backup".into(),
            },
        ]
    }

    fn expansion_outcomes() -> Vec<ExpansionRecovery> {
        let mut outcomes = vec![
            ExpansionRecovery::Nothing,
            ExpansionRecovery::RolledBack {
                kept: vec!["n64".into()],
            },
            ExpansionRecovery::Finished,
            ExpansionRecovery::CleanedUp,
            ExpansionRecovery::CleanupLeft {
                detail: "Could not remove the retired expansion tree".into(),
            },
        ];
        outcomes.extend(
            ExpansionRefusal::ALL.map(|refusal| ExpansionRecovery::Refused {
                refusal,
                detail: "Expansion journal was left for a later recovery".into(),
            }),
        );
        outcomes
    }

    /// Every outcome has a wire example shared with the page's shape checks.
    pub(crate) fn shapes() -> Value {
        let recovered = Recovered {
            install: RecoveryOutcome::RolledBack {
                kept: vec!["saves".into()],
            },
            update: UpdateRecovery::RolledBack {
                kept: Vec::new(),
                launcher_restored: true,
            },
            n64: ExpansionRecovery::Refused {
                refusal: ExpansionRefusal::JournalUnreadable,
                detail: "Expansion journal was left for a later recovery".into(),
            },
            dreamcast: ExpansionRecovery::Finished,
            swept: vec!["stage-AbC123xy".into()],
            left: vec!["retired-launcher-AbC123xy".into()],
        };
        json!({
            "InstallRecoveryView": install_outcomes().iter().map(InstallRecoveryView::from).collect::<Vec<_>>(),
            "UpdateRecoveryView": update_outcomes().iter().map(UpdateRecoveryView::from).collect::<Vec<_>>(),
            "ExpansionRecoveryView": expansion_outcomes().iter().map(ExpansionRecoveryView::from).collect::<Vec<_>>(),
            "RecoveredView": RecoveredView::from(&recovered),
            "RecoverPlanView": RecoverPlanView {
                plan_id: "p-2".into(),
                folder: r"C:\Users\Player\Games\Gauntlet Dark Legacy".into(),
                journals: vec!["install.json".into(), "update.json".into()],
                phases: vec![PhaseSpec {
                    id: "recoverInstall", unit: Unit::None, cancellable: false, bytes: None,
                }],
            },
        })
    }

    #[test]
    fn every_significant_part_is_worth_telling() {
        for (install, expected) in install_outcomes()
            .into_iter()
            .zip([false, true, true, false, true])
        {
            let recovered = Recovered {
                install,
                ..nothing()
            };
            assert_eq!(
                RecoveredView::from(&recovered).worth_telling,
                expected,
                "{recovered:?}"
            );
        }
        for (update, expected) in update_outcomes()
            .into_iter()
            .zip([false, true, true, false, false])
        {
            let recovered = Recovered {
                update,
                ..nothing()
            };
            assert_eq!(
                RecoveredView::from(&recovered).worth_telling,
                expected,
                "{recovered:?}"
            );
        }
        for (outcome, expected) in expansion_outcomes()
            .into_iter()
            .zip([false, true, true, false, false, true, true, true, true])
        {
            for recovered in [
                Recovered {
                    n64: outcome.clone(),
                    ..nothing()
                },
                Recovered {
                    dreamcast: outcome.clone(),
                    ..nothing()
                },
            ] {
                assert_eq!(
                    RecoveredView::from(&recovered).worth_telling,
                    expected,
                    "{recovered:?}"
                );
            }
        }
    }

    #[test]
    fn cleanup_left_again_is_never_worth_telling() {
        let recovered = Recovered {
            install: RecoveryOutcome::CleanedUp,
            update: UpdateRecovery::CleanupLeft {
                detail: "update remains".into(),
            },
            n64: ExpansionRecovery::CleanupLeft {
                detail: "n64 remains".into(),
            },
            dreamcast: ExpansionRecovery::CleanedUp,
            swept: vec!["stage-AbC123xy".into()],
            left: vec!["retired-launcher-AbC123xy".into()],
        };
        let view = RecoveredView::from(&recovered);
        assert!(!view.worth_telling);
        assert_eq!(view.swept, recovered.swept);
        assert_eq!(view.left, recovered.left);
        assert_eq!(
            view.update,
            UpdateRecoveryView::CleanupLeft {
                detail: "update remains".into()
            }
        );
        assert_eq!(
            view.n64,
            ExpansionRecoveryView::CleanupLeft {
                detail: "n64 remains".into()
            }
        );
    }

    #[test]
    fn expansion_refusals_keep_their_codes_rules_and_full_details() {
        let detail = "diagnostic context ".repeat(30);
        for (refusal, code, rule, actions) in [
            (
                ExpansionRefusal::JournalUnreadable,
                "journal.unreadable",
                "journalUnreadable",
                vec![Action::ChooseFolder, Action::CopyDetails],
            ),
            (
                ExpansionRefusal::Inconsistent,
                "recover.failed",
                "inconsistent",
                vec![Action::Retry, Action::CopyDetails],
            ),
            (
                ExpansionRefusal::InUse,
                "expansion.inUse",
                "inUse",
                vec![Action::Retry, Action::CopyDetails],
            ),
            (
                ExpansionRefusal::Failed,
                "recover.failed",
                "failed",
                vec![Action::Retry, Action::CopyDetails],
            ),
        ] {
            let outcome = ExpansionRecovery::Refused {
                refusal,
                detail: detail.clone().into(),
            };
            let ExpansionRecoveryView::Refused { error } = ExpansionRecoveryView::from(&outcome)
            else {
                panic!("a refused part must carry its error");
            };
            assert_eq!(error.code, code);
            assert_eq!(error.rule, rule);
            assert!(error.args.is_empty());
            assert_eq!(error.changes, Some(ChangesView::Kept));
            assert_eq!(error.actions, actions);
            assert_eq!(error.detail, detail);
        }
    }

    #[test]
    fn a_finished_install_exposes_only_its_version() {
        let outcome = RecoveryOutcome::Finished {
            receipt: Box::new(receipt()),
        };
        assert_eq!(
            serde_json::to_value(InstallRecoveryView::from(&outcome)).unwrap(),
            json!({
                "kind": "finished", "version": "1.0.1",
            })
        );
    }
}
