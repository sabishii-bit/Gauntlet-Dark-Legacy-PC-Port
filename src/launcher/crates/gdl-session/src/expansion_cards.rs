//! The actions an expansion card offers, constrained by the installation's current access.

use std::path::Path;

use gdl_install::expansions::{ExpansionState, ExpansionStatus, StatusReason, TreeName, tree_size};
use serde::Serialize;

use crate::codes;
use crate::view::expansion::{ExpansionReceiptView, ExpansionSizesView, UsedCopyView};
use crate::view::folder::FolderView;

pub use crate::view::expansion::ExpansionCard;

/// A card action the page may draw; changing actions still receive a fresh library judgment.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub enum CardAction {
    Add,
    Repair,
    Refresh,
    Replace,
    Adopt,
    Leave,
    On,
    Off,
    Check,
    Remove,
    KeepOn,
    KeepOff,
    Forget,
    OpenTask,
    UpdateLauncher,
    OpenInstalledLauncher,
}

/// Builds a card from one status read, measuring both trees only for a conflict.
pub fn card(root: &Path, status: &ExpansionStatus, folder: &FolderView) -> ExpansionCard {
    let sizes = (status.state == ExpansionState::Conflict).then(|| ExpansionSizesView {
        on: tree_size(root, status.expansion, TreeName::On)
            .ok()
            .map(Into::into),
        off: tree_size(root, status.expansion, TreeName::Off)
            .ok()
            .map(Into::into),
    });
    ExpansionCard {
        expansion: status.expansion.into(),
        state: status.state.as_str(),
        reason: status.reason.map(StatusReason::as_str),
        code: codes::expansion_state(status.state),
        trees: status.trees.iter().copied().map(Into::into).collect(),
        receipt: status.receipt.as_ref().map(ExpansionReceiptView::from),
        unknown_names: status.unknown_names.clone(),
        variants: status.variants.clone(),
        used: status.used.as_ref().map(UsedCopyView::from),
        cleanup_pending: status.cleanup_pending,
        sizes,
        actions: actions(status, folder.can_change, folder.installed_launcher),
        detail: status.detail.clone(),
    }
}

fn actions(
    status: &ExpansionStatus,
    can_change: bool,
    installed_launcher: bool,
) -> Vec<CardAction> {
    use CardAction as A;
    let mut actions = match status.state {
        ExpansionState::Absent => vec![A::Add],
        ExpansionState::Installing => {
            if status.reason == Some(StatusReason::JobLeft) {
                vec![A::OpenTask]
            } else {
                vec![]
            }
        }
        ExpansionState::On | ExpansionState::Off => {
            let mut actions = vec![
                if status.state == ExpansionState::On {
                    A::Off
                } else {
                    A::On
                },
                A::Check,
                A::Remove,
            ];
            if status
                .receipt
                .as_ref()
                .is_some_and(|receipt| receipt.remembered_path().is_some())
            {
                actions.push(A::Forget);
            }
            actions
        }
        ExpansionState::Damaged => {
            if status.reason == Some(StatusReason::ReceiptUnreadable) {
                vec![A::Repair, A::Remove]
            } else {
                vec![A::Repair, A::Check, A::Remove]
            }
        }
        ExpansionState::Outdated => vec![A::Refresh, A::Remove],
        ExpansionState::Shadowed => vec![A::Off, A::Check, A::Remove],
        ExpansionState::Foreign => {
            if status.reason == Some(StatusReason::NotFolder) {
                vec![A::Leave]
            } else {
                vec![A::Adopt, A::Replace, A::Leave]
            }
        }
        ExpansionState::Conflict => vec![A::KeepOn, A::KeepOff],
        ExpansionState::Newer => {
            let mut actions = Vec::new();
            if installed_launcher {
                actions.push(A::OpenInstalledLauncher);
            }
            actions.push(A::UpdateLauncher);
            actions
        }
        ExpansionState::Unavailable => Vec::new(),
    };
    if !can_change {
        actions.retain(|action| matches!(action, A::Leave | A::OpenTask));
    }
    actions
}

#[cfg(test)]
pub(crate) mod tests {
    use std::fs;

    use gdl_extract::Expansion;
    use gdl_install::expansions::{ExpansionState, ExpansionStatus, StatusReason, TreeName};

    use crate::mode::Mode;
    use crate::view::expansion::tests::receipt;
    use crate::view::expansion::{ExpansionSizesView, TreeSizeView};
    use crate::view::folder::{FolderView, InspectionView};

    use super::{CardAction, actions, card};

    pub(crate) fn status(state: ExpansionState, reason: Option<StatusReason>) -> ExpansionStatus {
        ExpansionStatus {
            expansion: Expansion::N64,
            state,
            reason,
            detail: None,
            trees: vec![],
            receipt: None,
            unknown_names: vec![],
            variants: vec![],
            used: None,
            cleanup_pending: false,
        }
    }

    fn folder() -> FolderView {
        FolderView {
            path: "/synthetic/display/only".into(),
            mode: Mode::Launch,
            problem: None,
            can_play: true,
            can_change: true,
            automatic_updates: None,
            installed_launcher: true,
            cleanup_pending: false,
            retry_after_ms: None,
            suggested: None,
            folders: None,
            inspection: InspectionView::from(&crate::view::tests::inspection()),
        }
    }

    #[test]
    fn each_state_and_reason_offers_only_its_eligible_actions() {
        use CardAction as A;
        use ExpansionState as S;
        use StatusReason as R;
        let cases = [
            (S::Absent, None, vec![A::Add]),
            (S::Installing, Some(R::JobLeft), vec![A::OpenTask]),
            (S::Installing, Some(R::JournalUnreadable), vec![]),
            (S::On, None, vec![A::Off, A::Check, A::Remove]),
            (S::Off, None, vec![A::On, A::Check, A::Remove]),
            (
                S::Damaged,
                Some(R::ReceiptUnreadable),
                vec![A::Repair, A::Remove],
            ),
            (
                S::Damaged,
                Some(R::TreeMissing),
                vec![A::Repair, A::Check, A::Remove],
            ),
            (
                S::Damaged,
                Some(R::ManifestMissing),
                vec![A::Repair, A::Check, A::Remove],
            ),
            (
                S::Damaged,
                Some(R::ManifestChanged),
                vec![A::Repair, A::Check, A::Remove],
            ),
            (
                S::Damaged,
                Some(R::LastCheckFailed),
                vec![A::Repair, A::Check, A::Remove],
            ),
            (
                S::Damaged,
                Some(R::NoUsableMap),
                vec![A::Repair, A::Check, A::Remove],
            ),
            (S::Outdated, None, vec![A::Refresh, A::Remove]),
            (S::Shadowed, None, vec![A::Off, A::Check, A::Remove]),
            (S::Foreign, None, vec![A::Adopt, A::Replace, A::Leave]),
            (
                S::Foreign,
                Some(R::Links),
                vec![A::Adopt, A::Replace, A::Leave],
            ),
            (S::Foreign, Some(R::NotFolder), vec![A::Leave]),
            (S::Conflict, None, vec![A::KeepOn, A::KeepOff]),
            (
                S::Newer,
                Some(R::InstallationNewer),
                vec![A::OpenInstalledLauncher, A::UpdateLauncher],
            ),
            (
                S::Newer,
                Some(R::LauncherOlder),
                vec![A::OpenInstalledLauncher, A::UpdateLauncher],
            ),
            (
                S::Newer,
                Some(R::ReceiptNewer),
                vec![A::OpenInstalledLauncher, A::UpdateLauncher],
            ),
            (
                S::Newer,
                Some(R::LayoutNewer),
                vec![A::OpenInstalledLauncher, A::UpdateLauncher],
            ),
            (S::Unavailable, Some(R::NoInstallation), vec![]),
        ];
        for state in S::ALL {
            assert!(
                cases.iter().any(|case| case.0 == state),
                "untested state {state:?}"
            );
        }
        for reason in R::ALL {
            assert!(
                cases.iter().any(|case| case.1 == Some(reason)),
                "untested reason {reason:?}"
            );
        }
        let root = tempfile::tempdir().unwrap();
        gdl_fixtures::backdate(root.path()).unwrap();
        let before = gdl_fixtures::snapshot(root.path()).unwrap();
        for (state, reason, expected) in cases {
            let status = status(state, reason);
            let view = card(root.path(), &status, &folder());
            assert_eq!(view.actions, expected, "{state:?}/{reason:?}");
            assert_eq!(view.state, state.as_str());
            assert_eq!(view.reason, reason.map(R::as_str));
            let mut readonly = folder();
            readonly.can_change = false;
            let retained: Vec<_> = expected
                .into_iter()
                .filter(|action| matches!(action, A::Leave | A::OpenTask))
                .collect();
            assert_eq!(card(root.path(), &status, &readonly).actions, retained);
        }
        assert_eq!(gdl_fixtures::snapshot(root.path()).unwrap(), before);
    }

    #[test]
    fn remembering_a_dump_changes_only_the_two_managed_tree_cards() {
        for state in ExpansionState::ALL {
            let mut status = status(state, None);
            let before = actions(&status, true, false);
            status.receipt = Some(receipt());
            let after = actions(&status, true, false);
            if matches!(state, ExpansionState::On | ExpansionState::Off) {
                let mut expected = before;
                expected.push(CardAction::Forget);
                assert_eq!(after, expected);
            } else {
                assert_eq!(after, before);
            }
            assert!(!actions(&status, false, false).contains(&CardAction::Forget));
        }
    }

    #[test]
    fn a_newer_receipt_never_offers_to_keep_either_tree() {
        let root = tempfile::tempdir().unwrap();
        let mut status = status(ExpansionState::Newer, Some(StatusReason::ReceiptNewer));
        status.trees = TreeName::ALL.to_vec();
        let mut folder = folder();
        folder.installed_launcher = false;
        let view = card(root.path(), &status, &folder);
        assert_eq!(view.actions, [CardAction::UpdateLauncher]);
        assert_eq!(view.sizes, None);
        folder.can_change = false;
        assert!(card(root.path(), &status, &folder).actions.is_empty());
    }

    #[test]
    fn conflict_sizes_use_the_real_root_and_never_change_its_files() {
        let root = tempfile::tempdir().unwrap();
        let on = root.path().join("n64/extracted");
        let off = root.path().join("n64/extracted.off");
        fs::create_dir_all(on.join("levels")).unwrap();
        fs::create_dir_all(&off).unwrap();
        fs::write(on.join("levels/a.map"), b"abcdef").unwrap();
        fs::write(on.join("b.bin"), b"xyz").unwrap();
        fs::write(off.join("c.bin"), b"hello").unwrap();
        let mut status = status(ExpansionState::Conflict, None);
        status.trees = TreeName::ALL.to_vec();
        status.cleanup_pending = true;
        status.unknown_names.push("notes.txt".into());
        status.variants.push("Extracted".into());
        status.detail = Some("synthetic diagnostic".into());
        gdl_fixtures::backdate(root.path()).unwrap();
        let before = gdl_fixtures::snapshot(root.path()).unwrap();
        let view = card(root.path(), &status, &folder());
        assert_eq!(
            view.sizes,
            Some(ExpansionSizesView {
                on: Some(TreeSizeView { files: 2, bytes: 9 }),
                off: Some(TreeSizeView { files: 1, bytes: 5 }),
            })
        );
        assert!(view.cleanup_pending);
        assert_eq!(view.unknown_names, ["notes.txt"]);
        assert_eq!(view.variants, ["Extracted"]);
        assert_eq!(view.detail.as_deref(), Some("synthetic diagnostic"));
        assert_eq!(gdl_fixtures::snapshot(root.path()).unwrap(), before);
    }

    #[test]
    fn a_refused_conflict_measurement_stays_unknown_and_never_follows_a_link() {
        let root = tempfile::tempdir().unwrap();
        let outside = root.path().join("outside");
        fs::create_dir_all(&outside).unwrap();
        fs::write(outside.join("preserved.bin"), b"do not open through link").unwrap();
        fs::create_dir_all(root.path().join("n64")).unwrap();
        gdl_fixtures::link_folder(&root.path().join("n64/extracted"), &outside).unwrap();
        gdl_fixtures::backdate(root.path()).unwrap();
        let before = gdl_fixtures::snapshot(root.path()).unwrap();
        let view = card(
            root.path(),
            &status(ExpansionState::Conflict, None),
            &folder(),
        );
        assert_eq!(
            view.sizes,
            Some(ExpansionSizesView {
                on: None,
                off: None
            })
        );
        assert_eq!(gdl_fixtures::snapshot(root.path()).unwrap(), before);
    }
}
