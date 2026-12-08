//! Routes an inspected folder without reading it again or changing anything in it.

use std::collections::BTreeMap;
use std::path::{Path, PathBuf};
use std::time::Duration;

use gdl_extract::Expansion;
use gdl_install::{Access, Blocker, FolderState, Inspection, ReceiptError, Relation, UpdateError};
use serde::Serialize;

use crate::codes::{self, ActionContext};
use crate::error::{Action, ArgValue, LauncherError};
use crate::headless::shown;
use crate::prefs::KnownState;
use crate::view::folder::{AutomaticUpdatesView, FolderView, FoldersView, InspectionView};
use crate::view::input::Purpose;

/// How long the page waits before looking again for a recorded installation that is absent.
pub const MISSING_RETRY: Duration = Duration::from_secs(3);

/// The page's route for a folder, independent of an update feed's later answer.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub enum Mode {
    Install,
    Update,
    OlderLauncher,
    Launch,
    Recover,
    Invalid,
    OtherInstallerFolder,
}

/// What the session knows of a folder besides its inspection.
#[derive(Debug, Default)]
pub struct FolderFacts {
    pub known: Option<KnownState>,
    pub game_present: bool,
    pub launcher_copy: bool,
    pub suggested: Option<PathBuf>,
    pub folders: Option<FoldersView>,
    /// Whether this process already ran a recovery of the folder, whatever its outcome.
    pub recovered: bool,
    /// Expansion jobs a completed recovery refused; they remain visible on their own cards.
    pub refused_expansions: Vec<Expansion>,
    /// Whether either expansion's status reports a committed change awaiting cleanup.
    pub expansion_cleanup_pending: bool,
    /// The receipt's own refusal, read again for a receipt's state.
    pub receipt_error: Option<ReceiptError>,
    /// The installation's launch settings, when the session read them: only for a folder whose
    /// installation it read through its receipt.
    pub launch_settings: Option<LaunchSettingsFacts>,
}

/// What the session read of an installation's launch settings. A file that is absent, or that
/// cannot be read, reads as off, as the game reads it, and as one this launcher may write.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct LaunchSettingsFacts {
    /// Whether the game hands a plain start to the launcher.
    pub automatic_updates: bool,
    /// Whether this launcher may write the file: not when a later launcher stamped it.
    pub writable: bool,
}

/// Classifies a folder from the inspection and the facts its caller already gathered.
pub fn folder_view(inspection: &Inspection, facts: &FolderFacts, purpose: Purpose) -> FolderView {
    let context = match purpose {
        Purpose::Installation => ActionContext::Installation,
        Purpose::InstallDestination => ActionContext::Destination,
    };
    let (mode, can_play, mut problem) = classify(inspection, facts, context);
    if let Some(problem) = &mut problem {
        keep_offered(&mut problem.actions, can_play, facts.launcher_copy);
    }
    let missing =
        inspection.state == FolderState::Absent && facts.known == Some(KnownState::Installed);
    let can_change = matches!(mode, Mode::Launch | Mode::Update);
    FolderView {
        path: shown(Path::new(&inspection.path)),
        mode,
        problem,
        can_play,
        can_change,
        automatic_updates: automatic_updates(inspection, facts, mode, can_change),
        installed_launcher: facts.launcher_copy,
        cleanup_pending: inspection.cleanup_pending || facts.expansion_cleanup_pending,
        retry_after_ms: missing.then(|| {
            u64::try_from(MISSING_RETRY.as_millis()).expect("retry interval fits milliseconds")
        }),
        suggested: facts
            .suggested
            .as_deref()
            .filter(|_| mode == Mode::Install)
            .map(shown),
        folders: facts.folders.as_ref().map(|folders| FoldersView {
            game: shown(Path::new(&folders.game)),
            saves: folders.saves.as_deref().map(Path::new).map(shown),
            settings: shown(Path::new(&folders.settings)),
        }),
        inspection: InspectionView::from(inspection),
    }
}

/// Keeps of `actions` only those a folder offers: Play where its game can be played, and opening
/// the installed launcher where that copy stands.
pub(crate) fn keep_offered(actions: &mut Vec<Action>, can_play: bool, launcher_copy: bool) {
    actions.retain(|action| match action {
        Action::Play => can_play,
        Action::OpenInstalledLauncher => launcher_copy,
        _ => true,
    });
}

/// What Home shows of automatic updates: only for an installation Home opens, whose game hands its
/// plain starts to the launcher on the installation's platform, and changeable only where both the
/// installation and its launch settings are this launcher's to change.
fn automatic_updates(
    inspection: &Inspection,
    facts: &FolderFacts,
    mode: Mode,
    can_change: bool,
) -> Option<AutomaticUpdatesView> {
    let settings = facts.launch_settings?;
    let platform = inspection.installation.as_ref()?.platform;
    (matches!(mode, Mode::Launch | Mode::Update | Mode::OlderLauncher)
        && gdl_install::hands_off(platform))
    .then_some(AutomaticUpdatesView {
        on: settings.automatic_updates,
        can_change: can_change && settings.writable,
    })
}

/// Applies refusals before recovery so a journal cannot grant access to a refused folder.
fn classify(
    inspection: &Inspection,
    facts: &FolderFacts,
    context: ActionContext,
) -> (Mode, bool, Option<LauncherError>) {
    let installation = inspection.installation.as_ref();
    match inspection.state {
        FolderState::Absent if facts.known == Some(KnownState::Installed) => {
            let finding = LauncherError::finding(&Blocker::Unreachable {
                path: PathBuf::from(&inspection.path),
            });
            let problem = problem(
                finding.code,
                finding.rule,
                finding.args,
                format!("Recorded installation is unreachable: {}", inspection.path),
                context,
            );
            (Mode::Invalid, false, Some(problem))
        }
        FolderState::Absent | FolderState::Empty | FolderState::NotInstalled => {
            (Mode::Install, false, None)
        }
        FolderState::OtherInstaller => (
            Mode::OtherInstallerFolder,
            false,
            Some(state_problem(inspection, facts, context)),
        ),
        _ if installation.is_some_and(|installed| installed.access == Access::ReadOnly) => (
            Mode::Invalid,
            facts.game_present,
            Some(newer_problem(inspection, context)),
        ),
        FolderState::Pending
            if installation.is_some_and(|installed| installed.relation == Relation::Older) =>
        {
            (
                Mode::Invalid,
                facts.game_present,
                Some(older_problem(inspection, "recoverUpdate", context)),
            )
        }
        FolderState::Pending => (Mode::Recover, facts.game_present, None),
        FolderState::Installed => {
            let Some(installed) = installation else {
                return (
                    Mode::Invalid,
                    false,
                    Some(problem(
                        codes::state(FolderState::ReceiptInvalid)
                            .expect("invalid receipt has a code"),
                        FolderState::ReceiptInvalid.as_str(),
                        BTreeMap::new(),
                        "Installed inspection has no installation summary".into(),
                        context,
                    )),
                );
            };
            if inspection.recovery_pending()
                && (!facts.recovered
                    || inspection
                        .expansion_jobs
                        .iter()
                        .any(|expansion| !facts.refused_expansions.contains(expansion)))
            {
                return (Mode::Recover, facts.game_present, None);
            }
            if !inspection.journals.is_empty() && !facts.recovered {
                return (Mode::Recover, true, None);
            }
            match installed.relation {
                Relation::Newer => (Mode::Update, true, None),
                Relation::Same => (Mode::Launch, true, None),
                Relation::Older => (
                    Mode::OlderLauncher,
                    true,
                    Some(older_problem(inspection, "olderLauncher", context)),
                ),
            }
        }
        FolderState::NewerLauncher => (
            Mode::Invalid,
            facts.game_present,
            Some(newer_problem(inspection, context)),
        ),
        FolderState::ReceiptInvalid
        | FolderState::OtherPlatform
        | FolderState::GameMissing
        | FolderState::JournalUnreadable
        | FolderState::Unreadable
        | FolderState::Links
        | FolderState::NotDirectory => (
            Mode::Invalid,
            false,
            Some(state_problem(inspection, facts, context)),
        ),
    }
}

fn problem(
    code: &'static str,
    rule: &'static str,
    args: BTreeMap<&'static str, ArgValue>,
    detail: String,
    context: ActionContext,
) -> LauncherError {
    LauncherError {
        code,
        rule,
        args,
        changes: None,
        actions: codes::actions(code, rule, context).to_vec(),
        detail,
    }
}

fn newer_problem(inspection: &Inspection, context: ActionContext) -> LauncherError {
    problem(
        codes::state(FolderState::NewerLauncher).expect("newer state has a code"),
        FolderState::NewerLauncher.as_str(),
        BTreeMap::new(),
        inspection
            .detail
            .clone()
            .unwrap_or_else(|| format!("Later launcher state in {}", inspection.path)),
        context,
    )
}

fn older_problem(
    inspection: &Inspection,
    rule: &'static str,
    context: ActionContext,
) -> LauncherError {
    let installed = inspection
        .installation
        .as_ref()
        .expect("installation present");
    let refusal = UpdateError::OlderLauncher {
        running: installed.launcher.clone().into(),
        installed: installed.version.clone().into(),
    };
    let codes::Report::Error(code) = codes::update(&refusal) else {
        unreachable!("an older launcher is a refusal");
    };
    problem(
        code,
        rule,
        BTreeMap::from([
            ("running", ArgValue::Text(installed.launcher.clone())),
            ("installed", ArgValue::Text(installed.version.clone())),
        ]),
        refusal.to_string(),
        context,
    )
}

fn state_problem(
    inspection: &Inspection,
    facts: &FolderFacts,
    context: ActionContext,
) -> LauncherError {
    if matches!(
        inspection.state,
        FolderState::ReceiptInvalid | FolderState::OtherPlatform | FolderState::GameMissing
    ) {
        // These states come only from the receipt. Its unlocked reread can change the
        // refusal, so keep that refusal's code and values together without granting access.
        return match &facts.receipt_error {
            Some(error) => LauncherError::receipt(error, context),
            None => problem(
                codes::state(FolderState::ReceiptInvalid).expect("invalid receipt has a code"),
                FolderState::ReceiptInvalid.as_str(),
                BTreeMap::new(),
                "Receipt refusal is unavailable after folder inspection".into(),
                context,
            ),
        };
    }
    let code = codes::state(inspection.state).expect("refused state has a code");
    if matches!(
        inspection.state,
        FolderState::Links | FolderState::Unreadable
    ) {
        // A link or an I/O refusal can belong to a journal instead of the receipt. Keep the
        // inspection's refusal unless the receipt read identifies that same failure.
        if let Some(error) = &facts.receipt_error
            && codes::receipt(error) == code
            && inspection.detail.as_deref() == Some(error.to_string().as_str())
        {
            return LauncherError::receipt(error, context);
        }
    }
    let args = match inspection.state {
        FolderState::OtherInstaller => BTreeMap::from([(
            "markers",
            ArgValue::Text(inspection.alpha_markers.join(", ")),
        )]),
        FolderState::Links | FolderState::NotDirectory | FolderState::Unreadable => {
            BTreeMap::from([("path", ArgValue::Text(shown(Path::new(&inspection.path))))])
        }
        _ => BTreeMap::new(),
    };
    problem(
        code,
        inspection.state.as_str(),
        args,
        inspection
            .detail
            .clone()
            .unwrap_or_else(|| format!("{}: {}", inspection.path, inspection.state.as_str())),
        context,
    )
}

#[cfg(test)]
mod tests {
    use gdl_extract::Expansion;
    use gdl_install::InstallationSummary;
    use gdl_release::Platform;
    use serde_json::json;

    use super::*;

    /// Display text only: these tests never look at an installation or its files.
    const FOLDER: &str = r"C:\Games\Gauntlet Dark Legacy";
    const PURPOSES: [Purpose; 2] = [Purpose::Installation, Purpose::InstallDestination];

    fn inspection(state: FolderState) -> Inspection {
        Inspection {
            path: FOLDER.into(),
            state,
            detail: None,
            alpha_markers: Vec::new(),
            journals: Vec::new(),
            cleanup_pending: false,
            expansion_jobs: Vec::new(),
            unknown_names: Vec::new(),
            installation: (state == FolderState::Installed).then(|| installation(Relation::Same)),
        }
    }

    fn installation(relation: Relation) -> InstallationSummary {
        InstallationSummary {
            version: "1.0.1".into(),
            commit: "0123456789abcdef".into(),
            platform: Platform::WindowsX64,
            disc: Some("GUNE5D".into()),
            disc_revision: Some(0),
            launcher: match relation {
                Relation::Older => "1.0.0-beta",
                Relation::Same => "1.0.1",
                Relation::Newer => "1.0.2",
            }
            .into(),
            relation,
            access: Access::Writable,
        }
    }

    fn receipt_error(state: FolderState) -> Option<ReceiptError> {
        match state {
            FolderState::ReceiptInvalid => Some(ReceiptError::Unreadable {
                detail: "synthetic damaged receipt".into(),
            }),
            FolderState::OtherPlatform => Some(ReceiptError::OtherPlatform {
                platform: Platform::LinuxX64,
            }),
            FolderState::GameMissing => Some(ReceiptError::GameMissing {
                executable: PathBuf::from("/synthetic/gauntlet"),
            }),
            _ => None,
        }
    }

    #[test]
    fn every_state_has_its_mode() {
        for purpose in PURPOSES {
            for (state, mode, code, can_play, can_change) in [
                (FolderState::Absent, Mode::Install, None, false, false),
                (FolderState::Empty, Mode::Install, None, false, false),
                (FolderState::NotInstalled, Mode::Install, None, false, false),
                (FolderState::Pending, Mode::Recover, None, true, false),
                (FolderState::Installed, Mode::Launch, None, true, true),
                (
                    FolderState::OtherInstaller,
                    Mode::OtherInstallerFolder,
                    Some("folder.otherInstaller"),
                    false,
                    false,
                ),
                (
                    FolderState::NotDirectory,
                    Mode::Invalid,
                    Some("folder.notDirectory"),
                    false,
                    false,
                ),
                (
                    FolderState::Links,
                    Mode::Invalid,
                    Some("folder.links"),
                    false,
                    false,
                ),
                (
                    FolderState::Unreadable,
                    Mode::Invalid,
                    Some("io.failed"),
                    false,
                    false,
                ),
                (
                    FolderState::JournalUnreadable,
                    Mode::Invalid,
                    Some("journal.unreadable"),
                    false,
                    false,
                ),
                (
                    FolderState::ReceiptInvalid,
                    Mode::Invalid,
                    Some("install.receiptInvalid"),
                    false,
                    false,
                ),
                (
                    FolderState::OtherPlatform,
                    Mode::Invalid,
                    Some("install.otherPlatform"),
                    false,
                    false,
                ),
                (
                    FolderState::GameMissing,
                    Mode::Invalid,
                    Some("game.missing"),
                    false,
                    false,
                ),
                (
                    FolderState::NewerLauncher,
                    Mode::Invalid,
                    Some("state.newerLauncher"),
                    true,
                    false,
                ),
            ] {
                let inspection = inspection(state);
                let facts = FolderFacts {
                    game_present: true,
                    receipt_error: receipt_error(state),
                    ..FolderFacts::default()
                };
                let view = folder_view(&inspection, &facts, purpose);
                assert_eq!(view.mode, mode, "{state:?}, {purpose:?}");
                assert_eq!(
                    view.problem.as_ref().map(|problem| problem.code),
                    code,
                    "{state:?}"
                );
                assert_eq!(view.can_play, can_play, "{state:?}");
                assert_eq!(view.can_change, can_change, "{state:?}");
                assert_eq!(view.retry_after_ms, None);
                assert_eq!(view.inspection, InspectionView::from(&inspection));
            }
        }
    }

    #[test]
    fn a_known_installation_on_a_missing_drive_is_retried() {
        let inspection = inspection(FolderState::Absent);
        for purpose in PURPOSES {
            for known in [None, Some(KnownState::Pending), Some(KnownState::Installed)] {
                let facts = FolderFacts {
                    known,
                    ..FolderFacts::default()
                };
                let view = folder_view(&inspection, &facts, purpose);
                if known == Some(KnownState::Installed) {
                    assert_eq!(view.mode, Mode::Invalid);
                    assert_eq!(view.retry_after_ms, Some(3000));
                    let problem = view.problem.unwrap();
                    assert_eq!(problem.code, "folder.notDirectory");
                    assert_eq!(problem.rule, "unreachable");
                    assert_eq!(
                        problem.args,
                        BTreeMap::from([("path", ArgValue::Text(FOLDER.into()))])
                    );
                    assert_eq!(
                        problem.actions,
                        match purpose {
                            Purpose::Installation =>
                                vec![Action::Retry, Action::ChooseFolder, Action::CopyDetails],
                            Purpose::InstallDestination =>
                                vec![Action::ChooseFolder, Action::UseDefaultFolder],
                        }
                    );
                } else {
                    assert_eq!(view.mode, Mode::Install);
                    assert_eq!(view.retry_after_ms, None);
                    assert!(view.problem.is_none());
                }
                assert!(!view.can_play);
                assert!(!view.can_change);
            }
        }
    }

    #[test]
    fn a_pending_journal_beside_a_newer_receipt_is_not_recovered() {
        for purpose in PURPOSES {
            for state in [FolderState::Pending, FolderState::Installed] {
                for relation in [Relation::Older, Relation::Same, Relation::Newer] {
                    let mut inspection = inspection(state);
                    let mut installed = installation(relation);
                    installed.access = Access::ReadOnly;
                    inspection.installation = Some(installed);
                    inspection.journals = vec!["update.json".into()];
                    inspection.expansion_jobs = Expansion::ALL.to_vec();
                    for recovered in [false, true] {
                        for game_present in [false, true] {
                            let facts = FolderFacts {
                                game_present,
                                recovered,
                                ..FolderFacts::default()
                            };
                            let view = folder_view(&inspection, &facts, purpose);
                            assert_eq!(view.mode, Mode::Invalid);
                            assert_eq!(view.can_play, game_present);
                            assert!(!view.can_change);
                            let problem = view.problem.unwrap();
                            assert_eq!(problem.code, "state.newerLauncher");
                            assert_eq!(problem.rule, "newerLauncher");
                        }
                    }
                }
            }
        }
    }

    #[test]
    fn an_older_launcher_facing_a_pending_update_names_it() {
        let mut inspection = inspection(FolderState::Pending);
        inspection.installation = Some(installation(Relation::Older));
        inspection.journals = vec!["update.json".into()];
        for purpose in PURPOSES {
            for recovered in [false, true] {
                let facts = FolderFacts {
                    game_present: true,
                    launcher_copy: true,
                    recovered,
                    ..FolderFacts::default()
                };
                let view = folder_view(&inspection, &facts, purpose);
                assert_eq!(view.mode, Mode::Invalid);
                assert!(view.can_play);
                assert!(!view.can_change);
                let problem = view.problem.unwrap();
                assert_eq!(problem.code, "launcher.older");
                assert_eq!(problem.rule, "recoverUpdate");
                assert_eq!(
                    serde_json::to_value(problem.args).unwrap(),
                    json!({
                        "running": "1.0.0-beta", "installed": "1.0.1",
                    })
                );
                assert_eq!(
                    problem.actions,
                    [
                        Action::OpenReleases,
                        Action::ChooseFolder,
                        Action::CopyDetails
                    ]
                );
                assert!(problem.detail.contains("1.0.0-beta"));
                assert!(problem.detail.contains("1.0.1"));
            }
        }
    }

    #[test]
    fn a_newer_launcher_s_folder_still_plays() {
        let mut inspection = inspection(FolderState::NewerLauncher);
        inspection.detail = Some("journal/future.json".into());
        for purpose in PURPOSES {
            for game_present in [false, true] {
                for launcher_copy in [false, true] {
                    let facts = FolderFacts {
                        game_present,
                        launcher_copy,
                        ..FolderFacts::default()
                    };
                    let view = folder_view(&inspection, &facts, purpose);
                    assert_eq!(view.mode, Mode::Invalid);
                    assert_eq!(view.can_play, game_present);
                    assert_eq!(view.installed_launcher, launcher_copy);
                    assert!(!view.can_change);
                    let problem = view.problem.unwrap();
                    let mut expected = Vec::new();
                    if game_present {
                        expected.push(Action::Play);
                    }
                    if launcher_copy {
                        expected.push(Action::OpenInstalledLauncher);
                    }
                    expected.push(Action::OpenReleases);
                    assert_eq!(problem.actions, expected);
                    assert_eq!(problem.detail, "journal/future.json");
                }
            }
        }
    }

    #[test]
    fn an_installed_folders_relation_decides_its_mode_and_actions() {
        for purpose in PURPOSES {
            for (relation, mode) in [
                (Relation::Same, Mode::Launch),
                (Relation::Newer, Mode::Update),
                (Relation::Older, Mode::OlderLauncher),
            ] {
                let mut inspection = inspection(FolderState::Installed);
                inspection.installation = Some(installation(relation));
                for launcher_copy in [false, true] {
                    let facts = FolderFacts {
                        launcher_copy,
                        ..FolderFacts::default()
                    };
                    let view = folder_view(&inspection, &facts, purpose);
                    assert_eq!(view.mode, mode);
                    assert!(view.can_play);
                    assert_eq!(view.can_change, relation != Relation::Older);
                    if relation == Relation::Older {
                        let problem = view.problem.unwrap();
                        assert_eq!(problem.code, "launcher.older");
                        assert_eq!(problem.rule, "olderLauncher");
                        assert_eq!(
                            problem.actions,
                            if launcher_copy {
                                vec![Action::OpenInstalledLauncher, Action::Play]
                            } else {
                                vec![Action::Play]
                            }
                        );
                    } else {
                        assert!(view.problem.is_none());
                    }
                }
            }
        }
    }

    #[test]
    fn a_committed_cleanup_is_recovered_once_then_opens_home() {
        for purpose in PURPOSES {
            for (relation, mode) in [
                (Relation::Same, Mode::Launch),
                (Relation::Newer, Mode::Update),
                (Relation::Older, Mode::OlderLauncher),
            ] {
                let mut inspection = inspection(FolderState::Installed);
                inspection.installation = Some(installation(relation));
                inspection.journals = vec!["update.json".into()];
                inspection.cleanup_pending = true;
                let mut facts = FolderFacts::default();
                let first = folder_view(&inspection, &facts, purpose);
                assert_eq!(first.mode, Mode::Recover);
                assert!(first.problem.is_none());
                assert!(first.can_play);
                assert!(!first.can_change);
                assert!(first.cleanup_pending);
                facts.recovered = true;
                let next = folder_view(&inspection, &facts, purpose);
                assert_eq!(next.mode, mode);
                assert!(next.cleanup_pending);
            }
        }
    }

    #[test]
    fn a_committed_expansion_cleanup_is_recovered_once() {
        for expansion in Expansion::ALL {
            let mut inspection = inspection(FolderState::Installed);
            inspection.journals = vec![gdl_install::expansions::journal_name(expansion).into()];
            assert!(!inspection.recovery_pending());
            let mut facts = FolderFacts {
                expansion_cleanup_pending: true,
                ..FolderFacts::default()
            };
            assert_eq!(
                folder_view(&inspection, &facts, Purpose::Installation).mode,
                Mode::Recover
            );
            facts.recovered = true;
            let view = folder_view(&inspection, &facts, Purpose::Installation);
            assert_eq!(view.mode, Mode::Launch);
            assert!(view.cleanup_pending);
            assert!(!view.inspection.cleanup_pending);
        }
    }

    #[test]
    fn a_cleanup_left_again_opens_home() {
        let mut inspection = inspection(FolderState::Installed);
        inspection.journals = vec![
            "update.json".into(),
            "n64.json".into(),
            "dreamcast.json".into(),
        ];
        for update_cleanup in [false, true] {
            inspection.cleanup_pending = update_cleanup;
            for expansion_cleanup_pending in [false, true] {
                let facts = FolderFacts {
                    recovered: true,
                    expansion_cleanup_pending,
                    ..FolderFacts::default()
                };
                for purpose in PURPOSES {
                    let view = folder_view(&inspection, &facts, purpose);
                    assert_eq!(view.mode, Mode::Launch);
                    assert_eq!(
                        view.cleanup_pending,
                        update_cleanup || expansion_cleanup_pending
                    );
                    assert!(view.problem.is_none());
                    assert!(view.can_play && view.can_change);
                }
            }
        }
    }

    #[test]
    fn an_unreadable_expansion_journal_is_tried_once() {
        let mut inspection = inspection(FolderState::Installed);
        inspection.journals = vec!["n64.json".into()];
        let mut facts = FolderFacts::default();
        assert_eq!(
            folder_view(&inspection, &facts, Purpose::Installation).mode,
            Mode::Recover
        );
        facts.recovered = true;
        let view = folder_view(&inspection, &facts, Purpose::Installation);
        assert_eq!(view.mode, Mode::Launch);
        assert!(!view.cleanup_pending);
    }

    #[test]
    fn unfinished_work_is_recovered_at_every_open() {
        for purpose in PURPOSES {
            for state in [FolderState::Pending, FolderState::Installed] {
                let mut inspection = inspection(state);
                if state == FolderState::Installed {
                    inspection.expansion_jobs = Expansion::ALL.to_vec();
                }
                for recovered in [false, true] {
                    for game_present in [false, true] {
                        let facts = FolderFacts {
                            recovered,
                            game_present,
                            ..FolderFacts::default()
                        };
                        let view = folder_view(&inspection, &facts, purpose);
                        assert_eq!(view.mode, Mode::Recover);
                        assert_eq!(view.can_play, game_present);
                        assert!(!view.can_change);
                        assert!(view.problem.is_none());
                    }
                }
            }
        }
    }

    #[test]
    fn completed_expansion_refusals_open_home_without_bypassing_untried_work() {
        for purpose in PURPOSES {
            for expansion in Expansion::ALL {
                for (relation, mode) in [
                    (Relation::Same, Mode::Launch),
                    (Relation::Newer, Mode::Update),
                    (Relation::Older, Mode::OlderLauncher),
                ] {
                    let mut inspection = inspection(FolderState::Installed);
                    inspection.installation = Some(installation(relation));
                    inspection.expansion_jobs = vec![expansion];
                    inspection.journals =
                        vec![gdl_install::expansions::journal_name(expansion).into()];
                    let mut facts = FolderFacts {
                        game_present: true,
                        refused_expansions: vec![expansion],
                        ..FolderFacts::default()
                    };
                    assert_eq!(
                        folder_view(&inspection, &facts, purpose).mode,
                        Mode::Recover
                    );
                    facts.recovered = true;
                    let home = folder_view(&inspection, &facts, purpose);
                    assert_eq!(home.mode, mode);
                    assert!(home.can_play);
                    assert_eq!(home.can_change, relation != Relation::Older);
                    assert_eq!(home.inspection.journals, inspection.journals);

                    inspection.expansion_jobs = Expansion::ALL.to_vec();
                    assert_eq!(
                        folder_view(&inspection, &facts, purpose).mode,
                        Mode::Recover
                    );
                    facts.refused_expansions = Expansion::ALL.to_vec();
                    assert_eq!(folder_view(&inspection, &facts, purpose).mode, mode);

                    inspection.state = FolderState::Pending;
                    let pending = folder_view(&inspection, &facts, purpose);
                    assert_eq!(
                        pending.mode,
                        if relation == Relation::Older {
                            Mode::Invalid
                        } else {
                            Mode::Recover
                        }
                    );
                    assert!(!pending.can_change);

                    inspection.state = FolderState::Installed;
                    inspection.installation.as_mut().unwrap().access = Access::ReadOnly;
                    let newer = folder_view(&inspection, &facts, purpose);
                    assert_eq!(newer.mode, Mode::Invalid);
                    assert!(!newer.can_change);
                }
            }
        }
    }

    #[test]
    fn expansion_work_never_overrides_a_folder_refusal() {
        for state in [
            FolderState::ReceiptInvalid,
            FolderState::OtherPlatform,
            FolderState::GameMissing,
            FolderState::JournalUnreadable,
            FolderState::Unreadable,
            FolderState::Links,
            FolderState::NotDirectory,
            FolderState::NewerLauncher,
        ] {
            let mut inspection = inspection(state);
            inspection.expansion_jobs = Expansion::ALL.to_vec();
            inspection.journals = vec!["n64.json".into(), "update.json".into()];
            inspection.detail = Some("Synthetic folder refusal".into());
            assert!(inspection.recovery_pending());
            for purpose in PURPOSES {
                for recovered in [false, true] {
                    let facts = FolderFacts {
                        recovered,
                        game_present: true,
                        receipt_error: receipt_error(state),
                        ..FolderFacts::default()
                    };
                    let view = folder_view(&inspection, &facts, purpose);
                    assert_eq!(view.mode, Mode::Invalid, "{state:?}");
                    assert!(!view.can_change);
                    assert_eq!(view.can_play, state == FolderState::NewerLauncher);
                    let problem = view.problem.unwrap();
                    assert_eq!(Some(problem.code), codes::state(state));
                    assert_eq!(
                        problem.detail,
                        facts
                            .receipt_error
                            .as_ref()
                            .map_or_else(|| "Synthetic folder refusal".into(), ToString::to_string)
                    );
                }
            }
        }
    }

    #[test]
    fn an_alpha_folder_chosen_as_an_installation_is_w14_and_as_a_destination_a_notice() {
        let mut inspection = inspection(FolderState::OtherInstaller);
        inspection.alpha_markers = vec!["installation.json", ".gdl-update.lock"];
        for purpose in PURPOSES {
            let view = folder_view(&inspection, &FolderFacts::default(), purpose);
            assert_eq!(view.mode, Mode::OtherInstallerFolder);
            assert!(!view.can_play && !view.can_change);
            let problem = view.problem.unwrap();
            assert_eq!(problem.code, "folder.otherInstaller");
            assert_eq!(problem.rule, "otherInstaller");
            assert_eq!(
                problem.args,
                BTreeMap::from([(
                    "markers",
                    ArgValue::Text("installation.json, .gdl-update.lock".into())
                )])
            );
            assert_eq!(
                problem.actions,
                [Action::UseDefaultFolder, Action::ChooseFolder]
            );
        }
    }

    #[test]
    fn a_receipt_state_s_problem_names_its_platform_or_program() {
        for purpose in PURPOSES {
            for (state, refusal, code, args) in [
                (
                    FolderState::OtherPlatform,
                    ReceiptError::OtherPlatform {
                        platform: Platform::LinuxX64,
                    },
                    "install.otherPlatform",
                    json!({"platform": "linux-x64"}),
                ),
                (
                    FolderState::GameMissing,
                    ReceiptError::GameMissing {
                        executable: PathBuf::from("/synthetic/gauntlet"),
                    },
                    "game.missing",
                    json!({"executable": "/synthetic/gauntlet"}),
                ),
            ] {
                let mut inspection = inspection(state);
                inspection.detail = Some("Earlier inspection text".into());
                let detail = refusal.to_string();
                let facts = FolderFacts {
                    receipt_error: Some(refusal),
                    ..FolderFacts::default()
                };
                let view = folder_view(&inspection, &facts, purpose);
                let problem = view.problem.unwrap();
                assert_eq!(view.mode, Mode::Invalid);
                assert!(!view.can_play && !view.can_change);
                assert_eq!(problem.code, code);
                assert_eq!(serde_json::to_value(problem.args).unwrap(), args);
                assert_eq!(problem.detail, detail);
                assert_eq!(
                    view.inspection.detail.as_deref(),
                    Some("Earlier inspection text")
                );
            }
        }
    }

    #[test]
    fn a_changed_receipt_refusal_keeps_its_complete_problem() {
        for state in [
            FolderState::ReceiptInvalid,
            FolderState::OtherPlatform,
            FolderState::GameMissing,
        ] {
            for purpose in PURPOSES {
                for (error, code, rule, args, actions) in [
                    (
                        ReceiptError::Unreadable {
                            detail: "synthetic damaged receipt".into(),
                        },
                        "install.receiptInvalid",
                        "unreadable",
                        json!({}),
                        json!(["chooseFolder", "copyDetails"]),
                    ),
                    (
                        ReceiptError::Disagrees { field: "VERSION" },
                        "install.receiptInvalid",
                        "disagrees",
                        json!({"field": "VERSION"}),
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
                    ),
                    (
                        ReceiptError::GameMissing {
                            executable: PathBuf::from("/synthetic/gauntlet"),
                        },
                        "game.missing",
                        "gameMissing",
                        json!({"executable": "/synthetic/gauntlet"}),
                        json!(["chooseFolder", "copyDetails"]),
                    ),
                    (
                        ReceiptError::Links {
                            path: PathBuf::from("/synthetic/receipt.json"),
                        },
                        "folder.links",
                        "links",
                        json!({"path": "/synthetic/receipt.json"}),
                        match purpose {
                            Purpose::Installation => json!(["retry", "copyDetails"]),
                            Purpose::InstallDestination => {
                                json!(["chooseFolder", "useDefaultFolder"])
                            }
                        },
                    ),
                    (
                        ReceiptError::Io {
                            path: PathBuf::from("/synthetic/receipt.json"),
                            source: std::io::Error::from(std::io::ErrorKind::PermissionDenied),
                        },
                        "io.failed",
                        "io",
                        json!({"path": "/synthetic/receipt.json"}),
                        json!(["retry", "copyDetails"]),
                    ),
                ] {
                    let mut inspection = inspection(state);
                    inspection.detail = Some("Earlier inspection refusal".into());
                    let detail = error.to_string();
                    let facts = FolderFacts {
                        receipt_error: Some(error),
                        game_present: true,
                        launcher_copy: true,
                        ..FolderFacts::default()
                    };
                    let view = folder_view(&inspection, &facts, purpose);
                    assert_eq!(view.mode, Mode::Invalid);
                    assert!(!view.can_play && !view.can_change);
                    assert_eq!(
                        serde_json::to_value(view.problem.unwrap()).unwrap(),
                        json!({
                            "code": code,
                            "rule": rule,
                            "args": args,
                            "actions": actions,
                            "detail": detail,
                        }),
                        "{state:?}, {purpose:?}, {rule}"
                    );
                    assert_eq!(view.inspection, InspectionView::from(&inspection));
                }
            }
        }
    }

    #[test]
    fn a_receipt_refusal_without_reread_evidence_stays_complete_and_refused() {
        for state in [
            FolderState::ReceiptInvalid,
            FolderState::OtherPlatform,
            FolderState::GameMissing,
        ] {
            for purpose in PURPOSES {
                let mut inspection = inspection(state);
                inspection.detail = Some("Earlier inspection refusal".into());
                let facts = FolderFacts {
                    game_present: true,
                    launcher_copy: true,
                    ..FolderFacts::default()
                };
                let view = folder_view(&inspection, &facts, purpose);
                assert_eq!(view.mode, Mode::Invalid);
                assert!(!view.can_play && !view.can_change);
                assert_eq!(
                    serde_json::to_value(view.problem.unwrap()).unwrap(),
                    json!({
                        "code": "install.receiptInvalid",
                        "rule": "receiptInvalid",
                        "args": {},
                        "actions": ["chooseFolder", "copyDetails"],
                        "detail": "Receipt refusal is unavailable after folder inspection",
                    }),
                    "{state:?}, {purpose:?}"
                );
                assert_eq!(view.inspection, InspectionView::from(&inspection));
            }
        }
    }

    #[test]
    fn a_receipt_reread_never_hides_a_different_refusal() {
        for state in [
            FolderState::Links,
            FolderState::Unreadable,
            FolderState::JournalUnreadable,
            FolderState::NewerLauncher,
        ] {
            let mut inspection = inspection(state);
            inspection.detail = Some("journal/update.json".into());
            let facts = FolderFacts {
                receipt_error: Some(ReceiptError::GameMissing {
                    executable: PathBuf::from("/synthetic/gauntlet"),
                }),
                ..FolderFacts::default()
            };
            let view = folder_view(&inspection, &facts, Purpose::Installation);
            let problem = view.problem.unwrap();
            assert_eq!(Some(problem.code), codes::state(state));
            assert_eq!(problem.detail, "journal/update.json");
        }
    }

    #[test]
    fn an_installed_state_without_its_summary_grants_no_access() {
        let mut inspection = inspection(FolderState::Installed);
        inspection.installation = None;
        for purpose in PURPOSES {
            let facts = FolderFacts {
                game_present: true,
                launcher_copy: true,
                ..FolderFacts::default()
            };
            let view = folder_view(&inspection, &facts, purpose);
            assert_eq!(view.mode, Mode::Invalid);
            assert!(!view.can_play && !view.can_change);
            let problem = view.problem.unwrap();
            assert_eq!(problem.code, "install.receiptInvalid");
            assert_eq!(
                problem.detail,
                "Installed inspection has no installation summary"
            );
            assert!(problem.args.is_empty());
        }
    }

    #[test]
    fn a_journals_link_or_io_failure_is_not_replaced_by_the_receipts() {
        for (state, error, journal_error) in [
            (
                FolderState::Links,
                ReceiptError::Links {
                    path: PathBuf::from("/synthetic/receipt.json"),
                },
                ReceiptError::Links {
                    path: PathBuf::from("/synthetic/journal/update.json"),
                },
            ),
            (
                FolderState::Unreadable,
                ReceiptError::Io {
                    path: PathBuf::from("/synthetic/receipt.json"),
                    source: std::io::Error::from(std::io::ErrorKind::PermissionDenied),
                },
                ReceiptError::Io {
                    path: PathBuf::from("/synthetic/journal/update.json"),
                    source: std::io::Error::from(std::io::ErrorKind::PermissionDenied),
                },
            ),
        ] {
            let mut inspection = inspection(state);
            let facts = FolderFacts {
                receipt_error: Some(error),
                ..FolderFacts::default()
            };
            for purpose in PURPOSES {
                inspection.detail = Some(journal_error.to_string());
                let view = folder_view(&inspection, &facts, purpose);
                assert_eq!(view.problem.unwrap().detail, journal_error.to_string());
                inspection.detail = Some(facts.receipt_error.as_ref().unwrap().to_string());
                let view = folder_view(&inspection, &facts, purpose);
                let problem = view.problem.unwrap();
                assert_eq!(
                    problem.args["path"],
                    ArgValue::Text("/synthetic/receipt.json".into())
                );
                assert_eq!(problem.rule, facts.receipt_error.as_ref().unwrap().rule());
            }
        }
    }

    #[test]
    fn suggestions_belong_to_install_mode_and_locations_keep_missing_saves() {
        let facts = FolderFacts {
            suggested: Some(PathBuf::from("/synthetic/game (2)")),
            folders: Some(FoldersView {
                game: "/synthetic/game".into(),
                saves: None,
                settings: "/synthetic/game/config".into(),
            }),
            ..FolderFacts::default()
        };
        let view = folder_view(
            &inspection(FolderState::Empty),
            &facts,
            Purpose::InstallDestination,
        );
        assert_eq!(view.suggested.as_deref(), Some("/synthetic/game (2)"));
        let view = folder_view(
            &inspection(FolderState::Installed),
            &facts,
            Purpose::Installation,
        );
        assert_eq!(view.suggested, None);
        assert_eq!(view.folders, facts.folders);
    }
}
