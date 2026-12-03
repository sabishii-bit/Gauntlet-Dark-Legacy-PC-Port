//! Expansion cards, confirmation plans and check reports with stored source paths kept private.

use std::collections::BTreeMap;

use gdl_extract::DamageKind;
use gdl_install::catalog::UsedCopy;
use gdl_install::expansions::{
    ChangePlan, ExpansionChecked, ExpansionNotice, ExpansionPlan, ExpansionReceipt,
    ExpansionSource, TreeSize,
};
use serde::Serialize;

use crate::codes;
use crate::error::ArgValue;
use crate::expansion_cards::CardAction;
use crate::headless::shown;
use crate::job::{Notice, NoticeSource, PhaseSpec};

use super::input::{ChangeRequestView, ExpansionId, TreeNameView};

/// The most damaged or extra paths listed on a check's page, with full counts kept separately.
pub const MAX_LISTED: usize = 50;

/// A read-only expansion card, with actions judged by the session.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct ExpansionCard {
    pub expansion: ExpansionId,
    pub state: &'static str,
    pub reason: Option<&'static str>,
    pub code: Option<&'static str>,
    pub trees: Vec<TreeNameView>,
    pub receipt: Option<ExpansionReceiptView>,
    pub unknown_names: Vec<String>,
    pub variants: Vec<String>,
    pub used: Option<UsedCopyView>,
    pub cleanup_pending: bool,
    pub sizes: Option<ExpansionSizesView>,
    pub actions: Vec<CardAction>,
    pub detail: Option<String>,
}

/// The receipt's public facts; the dump's full path and unknown stored keys never cross IPC.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct ExpansionReceiptView {
    pub layout: u64,
    pub verified: String,
    pub installed: String,
    pub checked: String,
    pub intact: bool,
    pub source_name: Option<String>,
    pub remembers_dump: bool,
}

impl From<&ExpansionReceipt> for ExpansionReceiptView {
    fn from(receipt: &ExpansionReceipt) -> Self {
        Self {
            layout: receipt.layout,
            verified: receipt.verified.clone(),
            installed: receipt.installed.clone(),
            checked: receipt.checked.clone(),
            intact: receipt.intact,
            source_name: receipt.source.as_ref().map(|source| match source {
                ExpansionSource::Cartridge(source) => source.name.clone(),
                ExpansionSource::Disc(source) => source.name.clone(),
            }),
            remembers_dump: receipt.remembered_path().is_some(),
        }
    }
}

/// The copy the game currently finds, independent of the launcher's own tree.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct UsedCopyView {
    pub levels: String,
    pub place: &'static str,
    pub maps: usize,
}

impl From<&UsedCopy> for UsedCopyView {
    fn from(used: &UsedCopy) -> Self {
        Self {
            levels: shown(&used.levels),
            place: used.place.as_str(),
            maps: used.maps,
        }
    }
}

/// A tree's regular files and their total length, measured without opening them.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct TreeSizeView {
    pub files: u64,
    pub bytes: u64,
}

impl From<TreeSize> for TreeSizeView {
    fn from(size: TreeSize) -> Self {
        Self {
            files: size.files,
            bytes: size.bytes,
        }
    }
}

/// The two sizes a conflict can compare; a refused measurement stays unknown.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct ExpansionSizesView {
    pub on: Option<TreeSizeView>,
    pub off: Option<TreeSizeView>,
}

/// A source-backed change's confirmation, without retaining a path supplied by the page.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct ExpansionPlanView {
    pub plan_id: String,
    pub expansion: ExpansionId,
    pub change: &'static str,
    pub tree: TreeNameView,
    pub verified: &'static str,
    pub tree_bytes: u64,
    pub needed_bytes: u64,
    pub available_bytes: u64,
    pub old_bytes: Option<u64>,
    pub volume: Option<String>,
    pub space: &'static str,
    pub card: ExpansionCard,
    pub phases: Vec<PhaseSpec>,
}

impl ExpansionPlanView {
    /// Copies the plan's current judgment and the phase list retained with its server-side id.
    pub fn from_plan(
        plan_id: String,
        plan: &ExpansionPlan,
        card: ExpansionCard,
        volume: Option<String>,
        phases: Vec<PhaseSpec>,
    ) -> Self {
        Self {
            plan_id,
            expansion: plan.expansion.into(),
            change: plan.change.as_str(),
            tree: plan.tree.into(),
            verified: plan.verified.as_str(),
            tree_bytes: plan.tree_bytes,
            needed_bytes: plan.needed_bytes,
            available_bytes: plan.available_bytes,
            old_bytes: plan.old_bytes,
            volume,
            space: plan.space.as_str(),
            card,
            phases,
        }
    }
}

/// A change that needs no dump, including the names it leaves untouched.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct ChangePlanView {
    pub plan_id: String,
    pub expansion: ExpansionId,
    pub request: ChangeRequestView,
    pub nothing_to_do: bool,
    pub tree: Option<TreeNameView>,
    pub moved: Vec<String>,
    pub kept: Vec<String>,
    pub size: Option<TreeSizeView>,
    pub card: ExpansionCard,
    pub phases: Vec<PhaseSpec>,
}

impl ChangePlanView {
    /// Copies the non-mutating library judgment without serializing any library state directly.
    pub fn from_plan(
        plan_id: String,
        plan: &ChangePlan,
        card: ExpansionCard,
        phases: Vec<PhaseSpec>,
    ) -> Self {
        Self {
            plan_id,
            expansion: plan.expansion.into(),
            request: plan.request.into(),
            nothing_to_do: plan.nothing_to_do,
            tree: plan.tree.map(Into::into),
            moved: plan.moved.clone(),
            kept: plan.kept.clone(),
            size: plan.size.map(Into::into),
            card,
            phases,
        }
    }
}

/// One bounded check finding, retaining only the relative path and its machine rule.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct ExpansionDamageView {
    pub path: String,
    pub rule: &'static str,
}

/// A completed check's findings and whether its receipt was rewritten.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct ExpansionCheckedView {
    pub tree: TreeNameView,
    pub intact: bool,
    pub checked_files: u64,
    pub checked_bytes: u64,
    pub damage: Vec<ExpansionDamageView>,
    pub damage_count: usize,
    pub extra: Vec<String>,
    pub extra_count: usize,
    pub pins_hold: Option<bool>,
    pub recorded: bool,
}

impl From<&ExpansionChecked> for ExpansionCheckedView {
    fn from(checked: &ExpansionChecked) -> Self {
        Self {
            tree: checked.tree.into(),
            intact: checked.report.is_intact(),
            checked_files: checked.report.checked,
            checked_bytes: checked.report.bytes,
            damage: checked
                .report
                .damage
                .iter()
                .take(MAX_LISTED)
                .map(|damage| ExpansionDamageView {
                    path: damage.path.clone(),
                    rule: match &damage.kind {
                        DamageKind::Missing => "missing",
                        DamageKind::NotAFile => "notAFile",
                        DamageKind::Size { .. } => "size",
                        DamageKind::Digest => "digest",
                        DamageKind::Fingerprint => "fingerprint",
                        DamageKind::Unlisted => "unlisted",
                        DamageKind::LetterCase { .. } => "letterCase",
                    },
                })
                .collect(),
            damage_count: checked.report.damage.len(),
            extra: checked
                .report
                .extra
                .iter()
                .take(MAX_LISTED)
                .cloned()
                .collect(),
            extra_count: checked.report.extra.len(),
            pins_hold: checked.pins_hold,
            recorded: checked.receipt.is_some(),
        }
    }
}

impl From<&ExpansionNotice> for Notice {
    fn from(notice: &ExpansionNotice) -> Self {
        let (args, detail) = match notice {
            ExpansionNotice::CleanupLeft { detail } => (BTreeMap::new(), Some(detail.to_string())),
            ExpansionNotice::Shadowed(used) => (
                BTreeMap::from([
                    ("levels", ArgValue::Text(shown(&used.levels))),
                    ("place", ArgValue::Text(used.place.as_str().into())),
                    ("maps", ArgValue::Unsigned(used.maps as u64)),
                ]),
                None,
            ),
        };
        Self {
            source: NoticeSource::Expansion,
            rule: notice.rule(),
            code: codes::expansion_notice(notice),
            args,
            detail,
        }
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use std::collections::BTreeMap;

    use gdl_extract::{Damage, DamageKind, Expansion, VerifyLevel, VerifyReport};
    use gdl_install::catalog::{CopyPlace, UsedCopy};
    use gdl_install::expansions::{
        ChangePlan, ChangeRequest, ExpansionChecked, ExpansionNotice, ExpansionPlan,
        ExpansionReceipt, ExpansionSource, PlannedChange, SpaceRule, TreeName, TreeSize,
        VerifiedBy,
    };
    use serde_json::{Value, json};

    use crate::expansion_cards::CardAction;
    use crate::job::{JobResult, Notice, NoticeSource};
    use crate::plans::{expansion_change_phases, expansion_phases};
    use crate::view::input::{ChangeRequestView, ExpansionId, TreeNameView};

    use super::{
        ChangePlanView, ExpansionCard, ExpansionCheckedView, ExpansionPlanView,
        ExpansionReceiptView, ExpansionSizesView, MAX_LISTED, TreeSizeView, UsedCopyView,
    };

    pub(crate) fn receipt() -> ExpansionReceipt {
        serde_json::from_value(json!({
            "schema": 1, "minLauncher": "1.0.0", "platform": "n64", "layout": 1,
            "source": {
                "name": "synthetic.z64", "size": 128, "byteOrder": "bigEndian",
                "sha256": "a".repeat(64), "canonicalSha1": "b".repeat(40),
                "canonicalSha256": "c".repeat(64), "path": "/private/remembered/dump.z64",
                "privateSource": {"secret": "retained by receipt only"}
            },
            "verified": "cartridge", "manifests": {"n64.json": "d".repeat(64)},
            "launcher": "1.0.0", "installed": "2026-12-01T10:03:04Z",
            "checked": "2026-12-01T10:04:05Z", "intact": true,
            "privateReceipt": "retained by receipt only"
        }))
        .unwrap()
    }

    pub(crate) fn sample_card() -> ExpansionCard {
        ExpansionCard {
            expansion: ExpansionId::N64,
            state: "on",
            reason: None,
            code: None,
            trees: vec![TreeNameView::On],
            receipt: Some(ExpansionReceiptView::from(&receipt())),
            unknown_names: vec!["notes.txt".into()],
            variants: vec![],
            used: Some(UsedCopyView {
                levels: "/synthetic/game/n64/extracted/levels".into(),
                place: "own",
                maps: 2,
            }),
            cleanup_pending: false,
            sizes: None,
            actions: vec![
                CardAction::Off,
                CardAction::Check,
                CardAction::Remove,
                CardAction::Forget,
            ],
            detail: None,
        }
    }

    fn off_card() -> ExpansionCard {
        let mut card = sample_card();
        card.state = "off";
        card.trees = vec![TreeNameView::Off];
        card.used = None;
        card.actions[0] = CardAction::On;
        card
    }

    fn checked() -> ExpansionChecked {
        ExpansionChecked {
            tree: TreeName::Off,
            report: VerifyReport {
                expansion: Expansion::N64,
                level: VerifyLevel::Manifests,
                manifests: vec![],
                checked: 6,
                bytes: 512,
                damage: vec![Damage {
                    path: "levels/missing.map".into(),
                    kind: DamageKind::Missing,
                }],
                extra: vec!["notes.txt".into()],
            },
            pins_hold: Some(true),
            receipt: Some(receipt()),
            notices: vec![],
        }
    }

    fn source_plan(space: SpaceRule) -> ExpansionPlan {
        ExpansionPlan {
            expansion: Expansion::N64,
            change: PlannedChange::Repair,
            tree: TreeName::Off,
            verified: VerifiedBy::Cartridge,
            tree_bytes: 1024,
            needed_bytes: 4096,
            available_bytes: match space {
                SpaceRule::Fits => 8192,
                SpaceRule::RemoveFirst => 3072,
                SpaceRule::Short => 1024,
            },
            old_bytes: Some(2048),
            space,
            status: crate::expansion_cards::tests::status(
                gdl_install::expansions::ExpansionState::Off,
                None,
            ),
        }
    }

    fn change_plan(request: ChangeRequest) -> ChangePlan {
        let measured = Some(TreeSize {
            files: 5,
            bytes: 100,
        });
        let (tree, moved, size) = match request {
            ChangeRequest::Remove => (None, vec!["extracted", "expansion.json"], measured),
            ChangeRequest::Keep(tree) => (
                Some(tree),
                vec![tree.other().as_str(), "expansion.json"],
                measured,
            ),
            ChangeRequest::Enable(enabled) => {
                let tree = if enabled { TreeName::On } else { TreeName::Off };
                (Some(tree), vec![tree.other().as_str()], None)
            }
            ChangeRequest::Check(tree) => (
                Some(tree.unwrap_or(TreeName::On)),
                vec!["expansion.json"],
                measured,
            ),
            ChangeRequest::Forget => (None, vec!["expansion.json"], None),
            ChangeRequest::Adopt => (Some(TreeName::On), vec!["expansion.json"], measured),
        };
        ChangePlan {
            expansion: Expansion::N64,
            request,
            nothing_to_do: false,
            tree,
            moved: moved.into_iter().map(str::to_owned).collect(),
            kept: vec!["notes.txt".into()],
            size,
            status: crate::expansion_cards::tests::status(
                gdl_install::expansions::ExpansionState::Conflict,
                None,
            ),
        }
    }

    fn notices() -> Vec<Notice> {
        vec![
            Notice::from(&ExpansionNotice::CleanupLeft {
                detail: "synthetic cleanup refused".into(),
            }),
            Notice::from(&ExpansionNotice::Shadowed(UsedCopy {
                levels: "/synthetic/game/levels".into(),
                place: CopyPlace::GameFolder,
                maps: 3,
            })),
        ]
    }

    pub(crate) fn results() -> Vec<JobResult> {
        let mut kept_check = checked();
        kept_check.tree = TreeName::On;
        vec![
            JobResult::ExpansionInstalled {
                expansion: ExpansionId::N64,
                change: "repair",
                tree: TreeNameView::Off,
                card: Box::new(off_card()),
                notices: notices(),
            },
            JobResult::ExpansionRemoved {
                expansion: ExpansionId::N64,
                retired: vec!["extracted.off".into()],
                kept: vec!["notes.txt".into()],
                checked: Some(ExpansionCheckedView::from(&kept_check)),
                card: Box::new(sample_card()),
                notices: notices(),
            },
            JobResult::ExpansionSwitched {
                expansion: ExpansionId::N64,
                tree: TreeNameView::On,
                renamed: false,
                card: Box::new(sample_card()),
                notices: notices(),
            },
            JobResult::ExpansionChecked {
                expansion: ExpansionId::N64,
                checked: ExpansionCheckedView::from(&checked()),
                card: Box::new(off_card()),
                notices: notices(),
            },
            JobResult::ExpansionRecorded {
                expansion: ExpansionId::N64,
                card: Box::new(sample_card()),
                notices: notices(),
            },
        ]
    }

    pub(crate) fn shapes() -> Value {
        let plans: Vec<_> = SpaceRule::ALL
            .into_iter()
            .map(|space| {
                ExpansionPlanView::from_plan(
                    "p-5".into(),
                    &source_plan(space),
                    off_card(),
                    Some("synthetic volume".into()),
                    expansion_phases(Expansion::N64),
                )
            })
            .collect();
        let mut conflict = sample_card();
        conflict.state = "conflict";
        conflict.code = Some("expansion.toggleConflict");
        conflict.trees = vec![TreeNameView::On, TreeNameView::Off];
        conflict.sizes = Some(ExpansionSizesView {
            on: Some(TreeSizeView {
                files: 4,
                bytes: 64,
            }),
            off: None,
        });
        conflict.actions = vec![CardAction::KeepOn, CardAction::KeepOff];
        let requests = [
            ChangeRequest::Remove,
            ChangeRequest::Keep(TreeName::On),
            ChangeRequest::Keep(TreeName::Off),
            ChangeRequest::Enable(true),
            ChangeRequest::Enable(false),
            ChangeRequest::Check(None),
            ChangeRequest::Check(Some(TreeName::On)),
            ChangeRequest::Check(Some(TreeName::Off)),
            ChangeRequest::Forget,
            ChangeRequest::Adopt,
        ];
        let changes: Vec<_> = requests
            .into_iter()
            .map(|request| {
                let card = match request {
                    ChangeRequest::Keep(_) => conflict.clone(),
                    ChangeRequest::Enable(true) | ChangeRequest::Check(Some(TreeName::Off)) => {
                        off_card()
                    }
                    ChangeRequest::Adopt => {
                        let mut foreign = sample_card();
                        foreign.state = "foreign";
                        foreign.code = Some("expansion.foreign");
                        foreign.receipt = None;
                        foreign.actions =
                            vec![CardAction::Adopt, CardAction::Replace, CardAction::Leave];
                        foreign
                    }
                    _ => sample_card(),
                };
                ChangePlanView::from_plan(
                    "p-6".into(),
                    &change_plan(request),
                    card,
                    expansion_change_phases(request),
                )
            })
            .collect();
        let results = results();
        json!({
            "ExpansionCard": [sample_card(), conflict],
            "ExpansionPlanView": plans, "ChangePlanView": changes,
            "ExpansionCheckedView": ExpansionCheckedView::from(&checked()),
            "ExpansionNotice": notices(),
            "ExpansionInstalled": results[0], "ExpansionRemoved": results[1],
            "ExpansionSwitched": results[2], "ExpansionChecked": results[3],
            "ExpansionRecorded": results[4],
        })
    }

    #[test]
    fn receipt_view_has_no_stored_path_or_unknown_keys() {
        let mut receipt = receipt();
        let view = serde_json::to_value(ExpansionReceiptView::from(&receipt)).unwrap();
        assert_eq!(
            view,
            json!({
                "layout": 1, "verified": "cartridge", "installed": "2026-12-01T10:03:04Z",
                "checked": "2026-12-01T10:04:05Z", "intact": true,
                "sourceName": "synthetic.z64", "remembersDump": true,
            })
        );
        let ExpansionSource::Cartridge(source) = receipt.source.as_mut().unwrap() else {
            panic!()
        };
        source.path = None;
        assert!(!ExpansionReceiptView::from(&receipt).remembers_dump);
        receipt.source = Some(
            serde_json::from_value(json!({
                "name": "synthetic.gdi", "sheet": "gdi", "tracks": [["track.bin", 512]],
                "product": "SYNTHETIC", "version": "1", "area": "U",
                "path": "/private/disc.gdi", "privateDisc": true,
            }))
            .unwrap(),
        );
        let view = ExpansionReceiptView::from(&receipt);
        assert_eq!(view.source_name.as_deref(), Some("synthetic.gdi"));
        assert!(view.remembers_dump);
        assert!(!serde_json::to_string(&view).unwrap().contains("private"));
        receipt.source = None;
        let view = ExpansionReceiptView::from(&receipt);
        assert_eq!(view.source_name, None);
        assert!(!view.remembers_dump);
    }

    #[test]
    fn check_lists_are_bounded_without_changing_the_counts_or_receipt_fact() {
        let mut checked = checked();
        let kinds = [
            (DamageKind::Missing, "missing"),
            (DamageKind::NotAFile, "notAFile"),
            (
                DamageKind::Size {
                    expected: 8,
                    found: 3,
                },
                "size",
            ),
            (DamageKind::Digest, "digest"),
            (DamageKind::Fingerprint, "fingerprint"),
            (DamageKind::Unlisted, "unlisted"),
            (
                DamageKind::LetterCase {
                    found: "LEVELS".into(),
                },
                "letterCase",
            ),
        ];
        checked.report.damage = kinds
            .iter()
            .map(|(kind, _)| Damage {
                path: "levels/test.map".into(),
                kind: kind.clone(),
            })
            .collect();
        let view = ExpansionCheckedView::from(&checked);
        assert_eq!(
            view.damage
                .iter()
                .map(|damage| damage.rule)
                .collect::<Vec<_>>(),
            kinds.iter().map(|(_, rule)| *rule).collect::<Vec<_>>()
        );
        checked.report.damage = (0..MAX_LISTED + 7)
            .map(|n| Damage {
                path: format!("levels/{n}.map"),
                kind: DamageKind::Missing,
            })
            .collect();
        checked.report.extra = (0..MAX_LISTED + 9).map(|n| format!("extra/{n}")).collect();
        let view = ExpansionCheckedView::from(&checked);
        assert_eq!(
            (view.damage.len(), view.damage_count),
            (MAX_LISTED, MAX_LISTED + 7)
        );
        assert_eq!(
            (view.extra.len(), view.extra_count),
            (MAX_LISTED, MAX_LISTED + 9)
        );
        assert_eq!(view.damage.last().unwrap().path, "levels/49.map");
        assert_eq!(view.extra.last().unwrap(), "extra/49");
        assert!(!view.intact);
        assert!(view.recorded);
        checked.report.damage.clear();
        checked.pins_hold = Some(false);
        checked.receipt = None;
        let view = ExpansionCheckedView::from(&checked);
        assert!(view.intact);
        assert_eq!(view.pins_hold, Some(false));
        assert!(!view.recorded);
    }

    #[test]
    fn confirmations_keep_room_rules_and_nullable_measurements() {
        for space in SpaceRule::ALL {
            let plan = source_plan(space);
            let view = ExpansionPlanView::from_plan(
                "p-1".into(),
                &plan,
                sample_card(),
                None,
                expansion_phases(Expansion::N64),
            );
            assert_eq!(view.space, space.as_str());
            assert_eq!(view.old_bytes, Some(2048));
            assert_eq!(
                (view.tree_bytes, view.needed_bytes, view.available_bytes),
                (1024, 4096, plan.available_bytes)
            );
            assert_eq!(view.tree, TreeNameView::Off);
            assert_eq!(view.volume, None);
        }
        let mut plan = change_plan(ChangeRequest::Forget);
        plan.nothing_to_do = true;
        plan.tree = None;
        plan.size = None;
        let view = ChangePlanView::from_plan("p-2".into(), &plan, sample_card(), vec![]);
        assert_eq!(view.request, ChangeRequestView::Forget);
        assert!(view.nothing_to_do);
        assert_eq!(view.tree, None);
        assert_eq!(view.size, None);
        assert_eq!(view.moved, plan.moved);
        assert_eq!(view.kept, plan.kept);
    }

    #[test]
    fn returned_notices_keep_their_values_and_cleanup_detail() {
        let notices = notices();
        assert_eq!(notices[0].source, NoticeSource::Expansion);
        assert_eq!(notices[0].rule, "cleanupLeft");
        assert_eq!(notices[0].code, "io.failed");
        assert_eq!(
            notices[0].detail.as_deref(),
            Some("synthetic cleanup refused")
        );
        assert!(notices[0].args.is_empty());
        assert_eq!(
            notices[1].args,
            BTreeMap::from([
                (
                    "levels",
                    crate::error::ArgValue::Text("/synthetic/game/levels".into())
                ),
                ("place", crate::error::ArgValue::Text("gameFolder".into())),
                ("maps", crate::error::ArgValue::Unsigned(3)),
            ])
        );
        assert_eq!(notices[1].detail, None);
    }
}
