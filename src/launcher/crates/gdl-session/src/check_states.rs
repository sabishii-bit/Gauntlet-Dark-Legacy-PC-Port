//! Synthetic page states and the vocabulary shared by the window checks and its word table.

use std::collections::BTreeMap;

use gdl_extract::Expansion;
use gdl_files::Hold;
use gdl_install::{
    Access, Blocker, FolderState, Inspection, InstallationSummary, KnownFolder, ReceiptError,
    Relation, Warning,
};
use gdl_media::{Container, DumpRefusal};
use gdl_release::Platform;
use serde::Serialize;
use serde_json::{Value, json};

use crate::codes::{self, ActionContext};
use crate::error::{Action, ArgValue, ChangesView, LauncherError, SessionError};
use crate::expansion_cards::CardAction;
use crate::job::{JobEvent, JobKind, JobResult, Notice, Outcome, PhaseSpec, ProgressScope, Unit};
use crate::mode::{self, FolderFacts, LaunchSettingsFacts, Mode};
use crate::plans;
use crate::prefs::{KnownState, TEXT_SIZES};
use crate::session::{
    AfterUpdateView, KnownInstallationView, LauncherView, OfferedLauncher, PrefsView, SessionView,
    SweepView,
};
use crate::startup::StartedBy;
use crate::view::expansion::{ChangePlanView, ExpansionCard, ExpansionPlanView};
use crate::view::folder::{FolderView, FoldersView};
use crate::view::game::{GameExitView, GameState};
use crate::view::input::{Purpose, Slot};
use crate::view::install::{
    DiscSummaryView, InstallPlanView, InstallStatus, LicenceText, RuntimeSummaryView, SourceReport,
};
use crate::view::recovery::{
    ExpansionRecoveryView, InstallRecoveryView, RecoveredView, UpdateRecoveryView,
};
use crate::view::update::{
    FileChangesView, ReleaseNotes, RetiredCopyView, UpdateOffer, UpdatePlanSource, UpdatePlanView,
    UpdateStatus,
};

/// These are display strings on every system; building a state never opens their paths.
const FOLDER: &str = r"C:\Users\Player\Games\Gauntlet Dark Legacy";
const SOURCE: &str = r"C:\Users\Player\Dumps\synthetic.iso";
/// The disc's path of the file a refused dump names, as a disc spells it.
const MISMATCHED_DISC_FILE: &str = "Gauntlet/data/synthetic.bin";
const OFFERED: &str = r"C:\Users\Player\Downloads\synthetic-launcher.exe";
const TIME: &str = "2026-12-01T12:00:00Z";
const VERSION: &str = "1.0.0-beta";
const NEXT_VERSION: &str = "1.0.1";
const COMMIT: &str = "0123456789abcdef";
const FREE_BYTES: u64 = 212 << 30;
const DISC_BYTES: u64 = 1 << 30;
const RUNTIME_BYTES: u64 = 128 << 20;
const LAUNCHER_BYTES: u64 = 64 << 20;
const NEEDED_BYTES: u64 = DISC_BYTES + RUNTIME_BYTES + LAUNCHER_BYTES;

/// Pages rendered by the window, including the expansion pages behind its preference.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
pub enum PageId {
    W1,
    W2,
    W3,
    W4,
    W5,
    W8,
    W13,
    W14,
    W15a,
    W17,
    W6,
    W7,
}

/// The dialog shown over a synthetic page, with the same choices as the page's own flow.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub enum Confirm {
    Stop,
    Remove,
    Keep,
    Forget,
    Replace,
    RemoveThenAdd,
}

/// Transient page state that no session read or job event carries.
#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct PageUi {
    #[serde(skip_serializing_if = "Option::is_none")]
    pub drag_over: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub closing: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub text_size_not_kept: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub expansion: Option<PageExpansion>,
    /// Install's automatic updates choice once the player has turned it off.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub automatic_off: Option<bool>,
}

/// The selected expansion and operation exist before a source or plan does.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
pub struct PageExpansion {
    pub expansion: crate::view::input::ExpansionId,
    pub change: ExpansionPageChange,
}

/// The source page's operation, independent of its later held plan.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub enum ExpansionPageChange {
    Add,
    Repair,
    Replace,
}

/// An expansion an install was to add and could not, with its refusal.
#[derive(Clone, Debug, PartialEq, Serialize)]
pub struct NotAdded {
    pub expansion: crate::view::input::ExpansionId,
    pub error: LauncherError,
}

/// A cancelled chooser and a chosen folder with no installation remain distinct.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct LocateResult {
    pub chosen: Option<String>,
    pub found: Option<FolderView>,
}

/// All inputs a page needs to render without calling a command or reading a player's files.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct PageState {
    pub id: String,
    pub page: PageId,
    pub session: SessionView,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub folder: Option<FolderView>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub install: Option<InstallStatus>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub source: Option<SourceReport>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub install_plan: Option<InstallPlanView>,
    /// The expansion dumps Install holds beside its disc image, each in its own slot.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub dumps: Option<Vec<SourceReport>>,
    /// The expansions the finished install could not add.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub not_added: Option<Vec<NotAdded>>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub update: Option<UpdateStatus>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub notes: Option<ReleaseNotes>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub update_plan: Option<UpdatePlanView>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub events: Option<Vec<JobEvent>>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub recovered: Option<RecoveredView>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub cards: Option<Vec<ExpansionCard>>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub expansion_plan: Option<ExpansionPlanView>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub change_plan: Option<ChangePlanView>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub game: Option<GameState>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub licences: Option<Vec<LicenceText>>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub confirm: Option<Confirm>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub ui: Option<PageUi>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub locate: Option<LocateResult>,
}

/// Every page fixture, built from values alone in a stable order on Windows and Linux.
pub fn page_states() -> Vec<PageState> {
    let mut states = welcome_states();
    states.extend(install_states());
    states.extend(task_states());
    states.extend(ready_states());
    states.extend(home_states());
    states.extend(update_states());
    states.extend(recovery_states());
    states.extend(problem_states());
    states.extend(game_states());
    states.push(about_state());
    states.extend(expansion_states());
    states
}

/// Finds exactly the state requested by a preview, without accepting aliases or path names.
pub fn state(id: &str) -> Result<PageState, SessionError> {
    page_states()
        .into_iter()
        .find(|state| state.id == id)
        .ok_or_else(|| SessionError::StateUnknown { id: id.into() })
}

fn page(id: impl Into<String>, page: PageId, folder: FolderView) -> PageState {
    PageState {
        id: id.into(),
        page,
        session: SessionView {
            launcher: LauncherView {
                version: VERSION.into(),
                commit: Some(COMMIT),
                platform: Some(Platform::WindowsX64.as_str()),
                web_engine: Some("145.0.3800.47".into()),
                features: &[],
                automatic_updates: true,
            },
            prefs: PrefsView {
                writable: true,
                read_only: false,
                text_size: 1.0,
                text_sizes: TEXT_SIZES.to_vec(),
                show_expansions: true,
            },
            installations: vec![],
            start: folder.clone(),
            started_by: StartedBy::Default,
            hint: "none",
            after_update: None,
            paths: vec![],
            expansions_shown: true,
            game: GameState::default(),
            job: None,
            offered: None,
        },
        folder: Some(folder),
        install: None,
        source: None,
        install_plan: None,
        dumps: None,
        not_added: None,
        update: None,
        notes: None,
        update_plan: None,
        events: None,
        recovered: None,
        cards: None,
        expansion_plan: None,
        change_plan: None,
        game: None,
        licences: None,
        confirm: None,
        ui: None,
        locate: None,
    }
}

fn inspection(state: FolderState) -> Inspection {
    Inspection {
        path: FOLDER.into(),
        state,
        detail: None,
        alpha_markers: vec![],
        journals: vec![],
        cleanup_pending: false,
        expansion_jobs: vec![],
        unknown_names: vec![],
        installation: None,
    }
}

fn installed_inspection() -> Inspection {
    let mut inspection = inspection(FolderState::Installed);
    inspection.installation = Some(InstallationSummary {
        version: VERSION.into(),
        commit: COMMIT.into(),
        platform: Platform::WindowsX64,
        disc: Some("GUNE5D".into()),
        disc_revision: Some(0),
        launcher: VERSION.into(),
        relation: Relation::Same,
        access: Access::Writable,
    });
    inspection
}

fn installation_facts() -> FolderFacts {
    FolderFacts {
        known: Some(KnownState::Installed),
        game_present: true,
        launcher_copy: true,
        folders: Some(FoldersView {
            game: FOLDER.into(),
            saves: Some(format!(r"{FOLDER}\saves")),
            settings: format!(r"{FOLDER}\config"),
        }),
        // As every new installation writes them.
        launch_settings: Some(LaunchSettingsFacts {
            automatic_updates: true,
            writable: true,
        }),
        ..FolderFacts::default()
    }
}

fn home_folder() -> FolderView {
    mode::folder_view(
        &installed_inspection(),
        &installation_facts(),
        Purpose::Installation,
    )
}

fn empty_folder() -> FolderView {
    mode::folder_view(
        &inspection(FolderState::Absent),
        &FolderFacts {
            suggested: Some(FOLDER.into()),
            ..FolderFacts::default()
        },
        Purpose::InstallDestination,
    )
}

fn problem(
    code: &'static str,
    rule: &'static str,
    args: &[(&'static str, ArgValue)],
) -> LauncherError {
    LauncherError {
        code,
        rule,
        args: args.iter().cloned().collect(),
        changes: None,
        actions: codes::actions(code, rule, ActionContext::Installation).to_vec(),
        detail: format!("Synthetic {code} ({rule})"),
    }
}

fn welcome_states() -> Vec<PageState> {
    ["w1", "w1-known-installations"]
        .into_iter()
        .map(|id| {
            let mut state = page(id, PageId::W1, empty_folder());
            if id == "w1-known-installations" {
                state.session.installations = vec![KnownInstallationView {
                    path: FOLDER.into(),
                    state: KnownState::Installed,
                    last_used: Some(TIME.into()),
                }];
            }
            state
        })
        .collect()
}

fn source(slot: Slot) -> SourceReport {
    SourceReport {
        path: SOURCE.into(),
        slot,
        console: Some(slot),
        container: Container::GameCubeIso.as_str(),
        title: Some("Synthetic disc".into()),
        serial: Some("GUNE5D".into()),
        revision: Some("0".into()),
        region: Some("northAmerica"),
        verdict: "supported",
        problem: None,
        size_bytes: Some(DISC_BYTES),
        files: vec![SOURCE.into()],
    }
}

fn install_status() -> InstallStatus {
    InstallStatus {
        path: FOLDER.into(),
        inspection: empty_folder().inspection,
        blockers: vec![],
        warnings: vec![],
        available_bytes: Some(FREE_BYTES),
        ready: true,
        suggested: None,
        volume: Some("C:".into()),
    }
}

fn install_plan() -> InstallPlanView {
    InstallPlanView {
        plan_id: "p-1".into(),
        destination: FOLDER.into(),
        launcher_version: VERSION.into(),
        roots: vec!["Gauntlet".into(), "carddemo".into()],
        disc: DiscSummaryView {
            container: Container::GameCubeIso.as_str(),
            revision: 0,
            folders: 12,
            files: 128,
            bytes: DISC_BYTES,
        },
        runtime: RuntimeSummaryView {
            version: VERSION.into(),
            commit: COMMIT.into(),
            platform: Platform::WindowsX64.as_str(),
            files: 16,
            bytes: RUNTIME_BYTES,
        },
        launcher_bytes: LAUNCHER_BYTES,
        needed_bytes: NEEDED_BYTES,
        available_bytes: Some(FREE_BYTES),
        volume: Some("C:".into()),
        blockers: vec![],
        warnings: vec![],
        ready: true,
        phases: fixture_phases(JobKind::Install),
    }
}

fn blockers() -> Vec<Blocker> {
    vec![
        Blocker::Unsupported {
            native_machine: 0xaa64,
        },
        Blocker::ReservedName {
            name: ".gdl-install.lock",
        },
        Blocker::Unreachable {
            path: FOLDER.into(),
        },
        Blocker::NotDirectory {
            path: FOLDER.into(),
        },
        Blocker::Links {
            path: FOLDER.into(),
        },
        Blocker::InsideInstallation {
            path: FOLDER.into(),
        },
        Blocker::OtherInstaller {
            markers: vec!["installation.json"],
        },
        Blocker::Collision {
            names: vec!["Gauntlet".into(), "carddemo".into()],
        },
        Blocker::TooLong {
            units: gdl_files::MAX_INSTALL_ROOT_UTF16 + 1,
        },
        Blocker::NotWritable {
            path: FOLDER.into(),
        },
        Blocker::IgnoresCase {
            path: FOLDER.into(),
        },
        Blocker::Noexec {
            path: FOLDER.into(),
        },
        Blocker::Space {
            needed: NEEDED_BYTES,
            available: LAUNCHER_BYTES,
        },
    ]
}

fn warnings() -> Vec<Warning> {
    vec![
        Warning::CloudSynced {
            path: FOLDER.into(),
        },
        Warning::Protected {
            folder: KnownFolder::Documents,
            path: FOLDER.into(),
        },
        Warning::NonAsciiOldWindows { build: 17763 },
        Warning::LegendsCopy {
            expansion: Expansion::N64,
            levels: format!(r"{FOLDER}\n64\extracted\levels").into(),
        },
    ]
}

fn install_states() -> Vec<PageState> {
    let base = || {
        let mut state = page("w2-empty", PageId::W2, empty_folder());
        state.install = Some(install_status());
        state
    };
    let mut states = vec![base()];
    for id in [
        "w2-identifying",
        "w2-recognised",
        "w2-ready",
        "w2-several-notices",
        "w2-drag-over",
    ] {
        let mut state = base();
        state.id = id.into();
        if id != "w2-drag-over" {
            let mut source = source(Slot::Gamecube);
            if id == "w2-identifying" {
                source.verdict = "unchecked";
                source.console = None;
                source.container = Container::Unknown.as_str();
                source.title = None;
                source.serial = None;
                source.revision = None;
                source.region = None;
                source.size_bytes = None;
                source.files.clear();
            }
            state.source = Some(source);
        }
        if matches!(id, "w2-ready" | "w2-several-notices") {
            state.install_plan = Some(install_plan());
        }
        if id == "w2-several-notices" {
            let findings: Vec<_> = warnings().iter().map(LauncherError::warning).collect();
            state.install.as_mut().unwrap().warnings = findings.clone();
            state.install_plan.as_mut().unwrap().warnings = findings;
        }
        if id == "w2-drag-over" {
            state.ui = Some(PageUi {
                drag_over: Some(true),
                ..PageUi::default()
            });
        }
        states.push(state);
    }
    // The expansions' own lines: both dumps chosen, one refused beside a ready install, one still
    // being read, the lines switched off, and the automatic updates choice turned off.
    for id in [
        "w2-dumps-chosen",
        "w2-dump-refused",
        "w2-dump-reading",
        "w2-expansions-hidden",
        "w2-automatic-off",
    ] {
        use crate::view::input::ExpansionId;

        let mut state = base();
        state.id = id.into();
        state.source = Some(source(Slot::Gamecube));
        state.install_plan = Some(install_plan());
        match id {
            "w2-dumps-chosen" => {
                state.dumps = Some(vec![
                    expansion_source_fixture(ExpansionId::N64),
                    expansion_source_fixture(ExpansionId::Dreamcast),
                ]);
            }
            "w2-dump-refused" => {
                let mut dump = expansion_source_fixture(ExpansionId::N64);
                dump.verdict = "refused";
                dump.problem = Some(LauncherError::dump_refusal(
                    DumpRefusal::HashMismatch,
                    Some(Container::N64Rom.as_str()),
                ));
                state.dumps = Some(vec![dump]);
            }
            "w2-dump-reading" => {
                let mut dump = expansion_source_fixture(ExpansionId::Dreamcast);
                dump.verdict = "unchecked";
                dump.title = None;
                state.dumps = Some(vec![expansion_source_fixture(ExpansionId::N64), dump]);
            }
            "w2-expansions-hidden" => hide_expansions(&mut state),
            _ => {
                state.ui = Some(PageUi {
                    automatic_off: Some(true),
                    ..PageUi::default()
                });
            }
        }
        states.push(state);
    }
    // Only what a GameCube source can be refused for: a cartridge's mismatch is the Legends page's,
    // and a disc whose files the fingerprints do not hold is refused by its plan or its copy.
    for refusal in [
        DumpRefusal::OtherGame,
        DumpRefusal::OtherRevision,
        DumpRefusal::UnsupportedContainer,
        DumpRefusal::Cdi,
        DumpRefusal::Archive,
        DumpRefusal::Unrecognized,
    ] {
        let container = match refusal {
            DumpRefusal::UnsupportedContainer => Container::Rvz,
            DumpRefusal::Cdi => Container::Cdi,
            DumpRefusal::Archive => Container::Zip,
            DumpRefusal::Unrecognized => Container::Unknown,
            _ => Container::GameCubeIso,
        };
        let mut state = base();
        state.id = format!("w2-source-{}", refusal.as_str());
        let mut source = source(Slot::Gamecube);
        source.verdict = "refused";
        source.container = container.as_str();
        source.problem = Some(LauncherError::dump_refusal(
            refusal,
            Some(container.as_str()),
        ));
        state.source = Some(source);
        states.push(state);
    }
    for (id, error) in [
        (
            "w2-source-io",
            LauncherError::media(&gdl_media::MediaError::Io {
                path: SOURCE.into(),
                source: std::io::ErrorKind::NotFound.into(),
            }),
        ),
        (
            "w2-source-truncatedIso",
            LauncherError::media(&gdl_media::MediaError::GameCube {
                rule: gdl_media::GameCubeRule::TruncatedIso,
                detail: "Synthetic disc ends before its header".into(),
            }),
        ),
        (
            "w2-source-fstEntry",
            LauncherError::media(&gdl_media::MediaError::GameCube {
                rule: gdl_media::GameCubeRule::FstEntry,
                detail: "Synthetic disc has an invalid file entry".into(),
            }),
        ),
        (
            "w2-wrong-slot",
            LauncherError::session(&SessionError::WrongSlot {
                found: Some(Slot::N64),
                wanted: Slot::Gamecube,
            }),
        ),
    ] {
        let mut state = base();
        state.id = id.into();
        let mut source = source(Slot::Gamecube);
        source.verdict = "refused";
        if id == "w2-wrong-slot" {
            source.console = Some(Slot::N64);
            source.container = Container::N64Rom.as_str();
        }
        source.problem = Some(error);
        state.source = Some(source);
        states.push(state);
    }
    for warning in warnings() {
        let mut state = base();
        state.id = format!("w2-warning-{}", warning.rule());
        state
            .install
            .as_mut()
            .unwrap()
            .warnings
            .push(LauncherError::warning(&warning));
        state.source = Some(source(Slot::Gamecube));
        states.push(state);
    }
    for blocker in blockers() {
        let mut state = base();
        state.id = format!("w2-blocker-{}", blocker.rule());
        let status = state.install.as_mut().unwrap();
        status.ready = false;
        status.blockers.push(LauncherError::finding(&blocker));
        if matches!(blocker, Blocker::Collision { .. }) {
            status.suggested = Some(format!(r"{FOLDER}\Gauntlet Dark Legacy"));
        }
        if let Blocker::Space { available, .. } = blocker {
            status.available_bytes = Some(available);
        }
        state.source = Some(source(Slot::Gamecube));
        states.push(state);
    }
    states
}

const JOB_KINDS: [JobKind; 9] = [
    JobKind::Install,
    JobKind::Recover,
    JobKind::Update,
    JobKind::ExpansionInstall,
    JobKind::ExpansionRemove,
    JobKind::ExpansionToggle,
    JobKind::ExpansionAdopt,
    JobKind::Verify,
    JobKind::ExpansionForget,
];

fn fixture_phases(kind: JobKind) -> Vec<PhaseSpec> {
    use gdl_install::expansions::ChangeRequest;
    match kind {
        JobKind::Install => {
            let mut phases = plans::install_phases();
            // These fixtures portray the Windows installation on either build host.
            if !phases.iter().any(|phase| phase.id == "personalise") {
                let before = phases
                    .iter()
                    .position(|phase| phase.id == "copyLauncher")
                    .unwrap();
                phases.insert(
                    before,
                    PhaseSpec {
                        id: "personalise",
                        unit: Unit::Bytes,
                        cancellable: true,
                        bytes: None,
                    },
                );
            }
            phases
        }
        JobKind::Recover => plans::recovery_phases(),
        JobKind::Update => plans::update_phases(true),
        JobKind::ExpansionInstall => plans::expansion_phases(Expansion::N64),
        JobKind::ExpansionRemove => plans::expansion_change_phases(ChangeRequest::Remove),
        JobKind::ExpansionToggle => plans::expansion_change_phases(ChangeRequest::Enable(false)),
        JobKind::ExpansionAdopt => plans::expansion_change_phases(ChangeRequest::Adopt),
        JobKind::Verify => plans::expansion_change_phases(ChangeRequest::Check(None)),
        JobKind::ExpansionForget => plans::expansion_change_phases(ChangeRequest::Forget),
    }
}

fn event_prefix(kind: JobKind, through: &'static str) -> Vec<JobEvent> {
    let phases = fixture_phases(kind);
    assert!(
        phases.iter().any(|phase| phase.id == through),
        "unknown fixture phase {through}"
    );
    let progress = if kind == JobKind::Install {
        ProgressScope::Job
    } else {
        ProgressScope::Phase
    };
    let job_total = phases
        .iter()
        .filter(|phase| phase.unit == Unit::Bytes)
        .count() as u64
        * DISC_BYTES;
    let mut completed = 0;
    let mut events = vec![JobEvent::Started {
        job_id: "j-1".into(),
        job: kind,
        progress,
        phases: phases.clone(),
    }];
    for phase in phases {
        // Install starts with its disc check; the other workers suppress nested recovery events.
        if kind != JobKind::Recover
            && plans::recovery_phases()
                .iter()
                .any(|recovery| recovery.id == phase.id)
        {
            continue;
        }
        events.push(JobEvent::Phase {
            id: phase.id,
            cancellable: phase.cancellable,
            unit: phase.unit,
        });
        if phase.unit == Unit::Bytes {
            let part = if phase.id == through {
                DISC_BYTES / 2
            } else {
                DISC_BYTES
            };
            events.push(JobEvent::Progress {
                done: if progress == ProgressScope::Job {
                    completed + part
                } else {
                    part
                },
                total: if progress == ProgressScope::Job {
                    job_total
                } else {
                    DISC_BYTES
                },
                unit: phase.unit,
                item: Some("data/synthetic.bin".into()),
                bytes_per_second: Some(16 << 20),
                overall: None,
            });
            completed += DISC_BYTES;
        }
        if phase.id == through {
            break;
        }
    }
    events
}

fn with_events(mut state: PageState, events: Vec<JobEvent>) -> PageState {
    let Some(JobEvent::Started {
        job_id,
        job,
        progress,
        phases,
    }) = events.first()
    else {
        unreachable!("a fixture's events start by declaring its job")
    };
    let mut view = crate::job::JobView {
        job_id: job_id.clone(),
        kind: *job,
        progress: *progress,
        phases: phases.clone(),
        phase: None,
        held: None,
    };
    let mut finished = false;
    for event in &events {
        match event {
            JobEvent::Phase { id, .. } => {
                view.phase = Some(id);
                view.held = None;
            }
            JobEvent::Hold {
                error,
                resumes_when,
            } => {
                view.held = Some(crate::job::HeldView {
                    error: error.clone(),
                    resumes_when,
                })
            }
            JobEvent::Resumed => view.held = None,
            JobEvent::Finished { .. } => finished = true,
            _ => {}
        }
    }
    state.session.job = (!finished).then_some(view);
    state.events = Some(events);
    state
}

fn task_states() -> Vec<PageState> {
    let mut states = Vec::new();
    for (id, kind, phase) in [
        ("w3-install", JobKind::Install, "copyDiscFiles"),
        ("w3-install-past-commit", JobKind::Install, "publish"),
        ("w3-update-download", JobKind::Update, "download"),
        ("w3-update-swap", JobKind::Update, "swap"),
        // The update an automatic run applies on the scroll before the game starts.
        ("w3-automatic-update", JobKind::Update, "download"),
        ("w3-recover", JobKind::Recover, "recoverInstall"),
        ("w3-expansion-install", JobKind::ExpansionInstall, "unpack"),
        ("w3-expansion-cleanup", JobKind::ExpansionInstall, "cleanup"),
        ("w3-expansion-remove", JobKind::ExpansionRemove, "remove"),
        ("w3-expansion-toggle", JobKind::ExpansionToggle, "toggle"),
        ("w3-expansion-adopt", JobKind::ExpansionAdopt, "verify"),
        ("w3-verify", JobKind::Verify, "verify"),
        ("w3-expansion-forget", JobKind::ExpansionForget, "forget"),
        ("w3-closing", JobKind::Update, "cleanup"),
        ("w3-failed", JobKind::Install, "getRuntime"),
        (
            "w3-install-fingerprint-refused",
            JobKind::Install,
            "copyDiscFiles",
        ),
        ("w3-cancelled", JobKind::Install, "copyDiscFiles"),
        ("w3-stop", JobKind::Install, "copyDiscFiles"),
    ] {
        let folder = if kind == JobKind::Install {
            empty_folder()
        } else {
            home_folder()
        };
        let mut state = page(id, PageId::W3, folder);
        let mut events = event_prefix(kind, phase);
        let failure = match id {
            "w3-failed" => Some(problem(
                "io.failed",
                "io",
                &[(
                    "path",
                    ArgValue::Text(format!(r"{FOLDER}\data\synthetic.bin")),
                )],
            )),
            // A disc file whose bytes no set of fingerprints holds, found as it is copied.
            "w3-install-fingerprint-refused" => Some(problem(
                "dump.hashMismatch",
                "fingerprintDigest",
                &[("path", ArgValue::Text(MISMATCHED_DISC_FILE.into()))],
            )),
            _ => None,
        };
        if let Some(mut error) = failure {
            error.changes = Some(ChangesView::RolledBack);
            events.push(JobEvent::Finished {
                outcome: Outcome::Failed,
                changes: ChangesView::RolledBack,
                result: None,
                error: Some(error),
            });
        } else if id == "w3-cancelled" {
            events.push(JobEvent::Finished {
                outcome: Outcome::Cancelled,
                changes: ChangesView::RolledBack,
                result: None,
                error: None,
            });
        } else if id == "w3-stop" {
            state.confirm = Some(Confirm::Stop);
        }
        if id == "w3-closing" {
            state.ui = Some(PageUi {
                closing: Some(true),
                ..PageUi::default()
            });
        }
        if id == "w3-automatic-update" {
            state.session.hint = "automaticUpdate";
        }
        if kind == JobKind::Install {
            state.install_plan = Some(install_plan());
        }
        states.push(with_events(state, events));
    }
    for (id, hold) in [
        ("w3-hold-game", Hold::GameRunning),
        ("w3-hold-lock", Hold::LockBusy),
    ] {
        let mut events = event_prefix(JobKind::Update, "checkInstalled");
        events.push(JobEvent::Hold {
            error: LauncherError::hold(hold),
            resumes_when: hold.resumes_when(),
        });
        states.push(with_events(page(id, PageId::W3, home_folder()), events));
    }
    states
}

fn nothing_recovered() -> RecoveredView {
    RecoveredView {
        install: InstallRecoveryView::Nothing,
        update: UpdateRecoveryView::Nothing,
        n64: ExpansionRecoveryView::Nothing,
        dreamcast: ExpansionRecoveryView::Nothing,
        swept: vec![],
        left: vec![],
        worth_telling: false,
    }
}

fn notice(rule: &'static str) -> Notice {
    let (code, args) = match rule {
        "probeFailed" => (
            "game.probeFailed",
            BTreeMap::from([
                ("status", ArgValue::Number(1)),
                (
                    "firstLine",
                    ArgValue::Text("Synthetic probe refusal".into()),
                ),
                (
                    "stderrTail",
                    ArgValue::Text("Synthetic probe diagnostic".into()),
                ),
            ]),
        ),
        "notRecorded" | "cleanupLeft" | "textSizeNotKept" => ("io.failed", BTreeMap::new()),
        _ => unreachable!("fixture notice rule"),
    };
    Notice {
        source: crate::job::NoticeSource::Install,
        rule,
        code,
        args,
        detail: Some(format!("Synthetic {rule} diagnostic")),
    }
}

fn changed_files() -> FileChangesView {
    FileChangesView {
        added: 2,
        replaced: 12,
        removed: 1,
        unchanged: 7,
    }
}

fn installed_result(notices: Vec<Notice>) -> JobResult {
    JobResult::Installed {
        folder: FOLDER.into(),
        version: VERSION.into(),
        notices,
    }
}

fn updated_result() -> JobResult {
    JobResult::Updated {
        folder: FOLDER.into(),
        from: VERSION.into(),
        to: NEXT_VERSION.into(),
        changes: changed_files(),
        retired: RetiredCopyView::Removed,
        probed: true,
        recovered: Box::new(nothing_recovered()),
        notices: vec![],
        hand_over: false,
    }
}

fn succeeded(kind: JobKind, result: JobResult) -> Vec<JobEvent> {
    let last = fixture_phases(kind).last().unwrap().id;
    let mut events = event_prefix(kind, last);
    events.push(JobEvent::Finished {
        outcome: Outcome::Succeeded,
        changes: ChangesView::Committed,
        result: Some(result),
        error: None,
    });
    events
}

fn ready_states() -> Vec<PageState> {
    use crate::view::input::ExpansionId;
    use gdl_install::expansions::ExpansionState as S;

    [
        "w4-installed",
        "w4-installed-expansions",
        "w4-expansion-not-added",
        "w4-expansions-hidden",
        "w4-probe-failed",
        "w4-not-recorded",
        "w4-updated",
        "w4-after-update",
    ]
    .into_iter()
    .map(|id| {
        let folder = home_folder();
        let mut state = page(id, PageId::W4, folder.clone());
        // What stands of each expansion beside the game: both added, one the install could not
        // add, or neither.
        let (n64, dreamcast) = match id {
            "w4-installed-expansions" => (S::On, S::On),
            "w4-expansion-not-added" => (S::On, S::Absent),
            _ => (S::Absent, S::Absent),
        };
        state.cards = Some(vec![
            expansion_card_fixture(ExpansionId::N64, n64, None, &folder),
            expansion_card_fixture(ExpansionId::Dreamcast, dreamcast, None, &folder),
        ]);
        if id == "w4-expansion-not-added" {
            state.not_added = Some(vec![NotAdded {
                expansion: ExpansionId::Dreamcast,
                error: LauncherError::dump_refusal(DumpRefusal::Cdi, Some(Container::Cdi.as_str())),
            }]);
        }
        if id == "w4-expansions-hidden" {
            hide_expansions(&mut state);
        }
        if id == "w4-after-update" {
            state.session.hint = "afterUpdate";
            state.session.after_update = Some(after_update());
        } else if id == "w4-updated" {
            state = with_events(state, succeeded(JobKind::Update, updated_result()));
        } else {
            let notices = match id {
                "w4-probe-failed" => vec![notice("probeFailed")],
                "w4-not-recorded" => vec![notice("notRecorded")],
                _ => vec![],
            };
            let mut events = event_prefix(JobKind::Install, "publish");
            for notice in &notices {
                events.push(JobEvent::Notice {
                    notice: notice.clone(),
                });
            }
            events.push(JobEvent::Finished {
                outcome: Outcome::Succeeded,
                changes: ChangesView::Committed,
                result: Some(installed_result(notices)),
                error: None,
            });
            state = with_events(state, events);
        }
        if matches!(id, "w4-updated" | "w4-after-update") {
            state.session.launcher.version = NEXT_VERSION.into();
            let folder = state.folder.as_mut().unwrap();
            let installed = folder.inspection.installation.as_mut().unwrap();
            installed.version = NEXT_VERSION.into();
            installed.launcher = NEXT_VERSION.into();
            state.session.start = folder.clone();
        }
        state
    })
    .collect()
}

fn after_update() -> AfterUpdateView {
    AfterUpdateView {
        previous: "exited",
        lingering: None,
        waited_ms: Some(250),
        sweep: Some(SweepView {
            retired_removed: 1,
            retired_kept: 0,
            lock_busy: false,
        }),
    }
}

fn update_status(offer: UpdateOffer) -> UpdateStatus {
    UpdateStatus {
        folder: Some(FOLDER.into()),
        installed: Some(VERSION.into()),
        running: VERSION.into(),
        offer,
        checked_at: Some(TIME.into()),
        kept: false,
        rate_limited_until: None,
        error: None,
    }
}

fn release_offer() -> UpdateOffer {
    UpdateOffer::Release {
        version: NEXT_VERSION.into(),
        tag: format!("v{NEXT_VERSION}"),
        download_bytes: LAUNCHER_BYTES,
        date: Some(TIME.into()),
    }
}

fn relation_folder(relation: Relation) -> FolderView {
    let mut inspection = installed_inspection();
    let installed = inspection.installation.as_mut().unwrap();
    installed.relation = relation;
    if relation == Relation::Older {
        installed.version = NEXT_VERSION.into();
    }
    if relation == Relation::Newer {
        installed.launcher = NEXT_VERSION.into();
    }
    mode::folder_view(&inspection, &installation_facts(), Purpose::Installation)
}

fn notes() -> ReleaseNotes {
    ReleaseNotes {
        version: NEXT_VERSION.into(),
        date: Some(TIME.into()),
        added: vec!["Synthetic addition".into()],
        fixed: vec!["Synthetic correction".into()],
    }
}

fn home_states() -> Vec<PageState> {
    [
        "w5-launch",
        "w5-update-bundled",
        "w5-update-release",
        "w5-update-offered",
        "w5-older-launcher",
        "w5-cleanup-pending",
        "w5-cleanup-left-again",
        "w5-text-size-not-kept",
        "w5-check-offline",
        "w5-check-rate-limited",
        "w5-game-running",
        "w5-expansions-hidden",
        "w5-automatic-off",
        "w5-automatic-locked",
    ]
    .into_iter()
    .map(|id| {
        let folder = match id {
            "w5-update-bundled" => relation_folder(Relation::Newer),
            "w5-older-launcher" => relation_folder(Relation::Older),
            // Turned off by the player, or stamped by a later launcher, which closes the file to
            // this one.
            "w5-automatic-off" | "w5-automatic-locked" => {
                let mut facts = installation_facts();
                facts.launch_settings = Some(LaunchSettingsFacts {
                    automatic_updates: id == "w5-automatic-locked",
                    writable: id == "w5-automatic-off",
                });
                mode::folder_view(&installed_inspection(), &facts, Purpose::Installation)
            }
            _ => home_folder(),
        };
        let mut state = page(id, PageId::W5, folder);
        let offer = match id {
            "w5-update-bundled" => {
                state.session.launcher.version = NEXT_VERSION.into();
                UpdateOffer::Bundled {
                    version: NEXT_VERSION.into(),
                }
            }
            "w5-update-release" => release_offer(),
            "w5-update-offered" => {
                state.session.offered = Some(OfferedLauncher {
                    path: OFFERED.into(),
                    version: NEXT_VERSION.into(),
                });
                UpdateOffer::Offered {
                    version: NEXT_VERSION.into(),
                    path: OFFERED.into(),
                }
            }
            "w5-older-launcher" => UpdateOffer::OlderLauncher {
                installed: NEXT_VERSION.into(),
            },
            _ => UpdateOffer::None,
        };
        let mut update = update_status(offer);
        update.running = state.session.launcher.version.clone();
        if id == "w5-older-launcher" {
            update.installed = Some(NEXT_VERSION.into());
        }
        if id == "w5-update-release" {
            state.notes = Some(notes());
        }
        if matches!(id, "w5-cleanup-pending" | "w5-cleanup-left-again") {
            let mut inspection = installed_inspection();
            inspection.cleanup_pending = true;
            let mut facts = installation_facts();
            facts.recovered = true;
            let folder = mode::folder_view(&inspection, &facts, Purpose::Installation);
            state.session.start = folder.clone();
            state.folder = Some(folder);
            if id == "w5-cleanup-left-again" {
                let mut recovered = nothing_recovered();
                recovered.update = UpdateRecoveryView::CleanupLeft {
                    detail: "Synthetic backup remains busy".into(),
                };
                recovered.left = vec!["runtime-old".into()];
                state.recovered = Some(recovered);
            }
        }
        if id == "w5-text-size-not-kept" {
            state.session.prefs.writable = false;
            state.session.prefs.read_only = true;
            state.session.prefs.text_size = 1.5;
            state.ui = Some(PageUi {
                text_size_not_kept: Some(true),
                ..PageUi::default()
            });
        }
        if id == "w5-check-offline" {
            update.error = Some(LauncherError::release(
                &gdl_release::ReleaseError::Offline {
                    detail: "Synthetic feed is unavailable".into(),
                },
            ));
        }
        if id == "w5-check-rate-limited" {
            update.rate_limited_until = Some(TIME.into());
            update.error = Some(LauncherError::release(
                &gdl_release::ReleaseError::RateLimited {
                    reset_at: Some(1_796_126_400),
                },
            ));
        }
        if id == "w5-game-running" {
            state.game = Some(running_game());
            state.session.game = running_game();
        }
        if id == "w5-expansions-hidden" {
            hide_expansions(&mut state);
        }
        state.update = Some(update);
        state
    })
    .collect()
}

fn update_states() -> Vec<PageState> {
    ["w8", "w8-bundled", "w8-offered"]
        .into_iter()
        .map(|id| {
            let folder = if id == "w8-bundled" {
                relation_folder(Relation::Newer)
            } else {
                home_folder()
            };
            let mut state = page(id, PageId::W8, folder);
            let source = match id {
                "w8-bundled" => {
                    state.session.launcher.version = NEXT_VERSION.into();
                    UpdatePlanSource::Bundled {
                        file_bytes: LAUNCHER_BYTES,
                    }
                }
                "w8-offered" => {
                    state.session.offered = Some(OfferedLauncher {
                        path: OFFERED.into(),
                        version: NEXT_VERSION.into(),
                    });
                    UpdatePlanSource::Offered {
                        path: OFFERED.into(),
                        file_bytes: LAUNCHER_BYTES,
                    }
                }
                _ => UpdatePlanSource::Release {
                    tag: format!("v{NEXT_VERSION}"),
                    download_bytes: LAUNCHER_BYTES,
                },
            };
            let release = matches!(source, UpdatePlanSource::Release { .. });
            state.notes = Some(notes());
            state.update_plan = Some(UpdatePlanView {
                plan_id: "p-update".into(),
                folder: FOLDER.into(),
                from: VERSION.into(),
                to: NEXT_VERSION.into(),
                source,
                changes: (!release).then(changed_files),
                needed_bytes: (!release).then_some(LAUNCHER_BYTES + RUNTIME_BYTES),
                recovery_pending: false,
                cleanup_pending: false,
                phases: plans::update_phases(release),
            });
            state
        })
        .collect()
}

fn recovery_folder() -> FolderView {
    let mut inspection = installed_inspection();
    inspection.state = FolderState::Pending;
    inspection.journals.push("install.json".into());
    mode::folder_view(&inspection, &installation_facts(), Purpose::Installation)
}

fn recovery_states() -> Vec<PageState> {
    [
        "w13-install-rolled-back",
        "w13-install-finished",
        "w13-update-rolled-back",
        "w13-expansion-refused",
        "w13-held",
        "w13-stopped",
        "w13-hand-over",
    ]
    .into_iter()
    .map(|id| {
        let mut state = page(id, PageId::W13, recovery_folder());
        let mut events = event_prefix(
            JobKind::Recover,
            if id == "w13-held" {
                "recoverInstall"
            } else {
                "finishCleanup"
            },
        );
        if id == "w13-held" {
            let hold = Hold::GameRunning;
            events.push(JobEvent::Hold {
                error: LauncherError::hold(hold),
                resumes_when: hold.resumes_when(),
            });
        } else if id == "w13-stopped" {
            events.truncate(1);
            let hold = Hold::LockBusy;
            events.push(JobEvent::Hold {
                error: LauncherError::hold(hold),
                resumes_when: hold.resumes_when(),
            });
            events.push(JobEvent::Finished {
                outcome: Outcome::Cancelled,
                changes: ChangesView::Kept,
                result: None,
                error: None,
            });
        } else {
            let mut recovered = nothing_recovered();
            recovered.worth_telling = true;
            match id {
                "w13-install-rolled-back" => {
                    recovered.install = InstallRecoveryView::RolledBack {
                        kept: vec!["saves".into()],
                    }
                }
                "w13-install-finished" => {
                    recovered.install = InstallRecoveryView::Finished {
                        version: VERSION.into(),
                    }
                }
                "w13-update-rolled-back" | "w13-hand-over" => {
                    recovered.update = UpdateRecoveryView::RolledBack {
                        kept: vec!["data/player-notes.txt".into()],
                        launcher_restored: true,
                    }
                }
                "w13-expansion-refused" => {
                    recovered.n64 =
                        ExpansionRecoveryView::from(&gdl_install::ExpansionRecovery::Refused {
                            refusal: gdl_install::expansions::ExpansionRefusal::JournalUnreadable,
                            detail: "Synthetic expansion journal is unreadable".into(),
                        });
                }
                _ => unreachable!("recovery fixture"),
            }
            state.recovered = Some(recovered.clone());
            events.push(JobEvent::Finished {
                outcome: Outcome::Succeeded,
                changes: ChangesView::Committed,
                result: Some(JobResult::Recovered {
                    folder: FOLDER.into(),
                    recovered: Box::new(recovered),
                    hand_over: id == "w13-hand-over",
                }),
                error: None,
            });
        }
        with_events(state, events)
    })
    .collect()
}

fn problem_states() -> Vec<PageState> {
    let mut states = Vec::new();
    for (id, kind) in [
        ("receiptInvalid", FolderState::ReceiptInvalid),
        ("otherPlatform", FolderState::OtherPlatform),
        ("gameMissing", FolderState::GameMissing),
        ("newerLauncher", FolderState::NewerLauncher),
        ("journalUnreadable", FolderState::JournalUnreadable),
        ("unreadable", FolderState::Unreadable),
        ("links", FolderState::Links),
        ("notDirectory", FolderState::NotDirectory),
        ("missingDrive", FolderState::Absent),
        ("otherInstaller", FolderState::OtherInstaller),
        ("olderRecoverUpdate", FolderState::Pending),
    ] {
        let mut inspection = inspection(kind);
        let mut facts = installation_facts();
        match kind {
            FolderState::ReceiptInvalid => {
                facts.receipt_error = Some(ReceiptError::Disagrees { field: "version" })
            }
            FolderState::OtherPlatform => {
                facts.receipt_error = Some(ReceiptError::OtherPlatform {
                    platform: Platform::LinuxX64,
                })
            }
            FolderState::GameMissing => {
                facts.receipt_error = Some(ReceiptError::GameMissing {
                    executable: format!(r"{FOLDER}\GauntletDarkLegacy.exe").into(),
                })
            }
            FolderState::OtherInstaller => inspection.alpha_markers = vec!["installation.json"],
            FolderState::Pending => {
                inspection.installation = installed_inspection().installation;
                let installed = inspection.installation.as_mut().unwrap();
                installed.relation = Relation::Older;
                installed.version = NEXT_VERSION.into();
                inspection.journals = vec!["update.json".into()];
            }
            FolderState::NewerLauncher => {
                inspection.installation = installed_inspection().installation;
                inspection.installation.as_mut().unwrap().access = Access::ReadOnly;
            }
            _ => {}
        }
        let folder = mode::folder_view(&inspection, &facts, Purpose::Installation);
        states.push(page(format!("w14-{id}"), PageId::W14, folder));
    }
    let mut locate = states
        .iter()
        .find(|state| state.id == "w14-missingDrive")
        .unwrap()
        .clone();
    locate.id = "w14-locate-none".into();
    locate.locate = Some(LocateResult {
        chosen: Some(FOLDER.into()),
        found: None,
    });
    states.push(locate);
    states
}

fn running_game() -> GameState {
    GameState {
        state: "running",
        folder: Some(FOLDER.into()),
        pid: Some(4242),
        started_at: Some(TIME.into()),
        log: Some(format!(
            r"{FOLDER}\.gdl-launcher\logs\game-20261201T120000Z.log"
        )),
        exit: None,
    }
}

fn game_states() -> Vec<PageState> {
    ["w15a", "w15a-start-failed"]
        .into_iter()
        .map(|id| {
            let mut state = page(id, PageId::W15a, home_folder());
            let mut game = running_game();
            game.state = "exited";
            game.pid = None;
            let exit = if id == "w15a-start-failed" {
                game.started_at = None;
                game.log = None;
                GameExitView {
                    code: None,
                    signal: None,
                    duration_ms: 0,
                    unexpected: true,
                    error: Some(LauncherError::launch(&gdl_install::LaunchError::Start(
                        std::io::Error::other("Synthetic game could not start"),
                    ))),
                    tail: vec![],
                }
            } else {
                GameExitView::from(&crate::game::GameExit {
                    code: Some(1),
                    signal: None,
                    duration: std::time::Duration::from_millis(500),
                    unexpected: true,
                    tail: vec!["Synthetic game diagnostic".into()],
                })
            };
            game.exit = Some(exit);
            state.session.game = game.clone();
            state.game = Some(game);
            state
        })
        .collect()
}

fn about_state() -> PageState {
    let mut state = page("w17", PageId::W17, home_folder());
    state.licences = Some(vec![LicenceText {
        name: "Synthetic component".into(),
        text: "Synthetic licence text for the page check.".into(),
    }]);
    state
}

fn expansion_states() -> Vec<PageState> {
    use crate::view::input::{ChangeRequestView, ExpansionId, TreeNameView};
    use gdl_install::expansions::{ExpansionState as S, StatusReason as R};

    let cases = [
        ("w6-absent", S::Absent, None),
        ("w6-installing", S::Installing, Some(R::JobLeft)),
        ("w6-on", S::On, None),
        ("w6-off", S::Off, None),
        ("w6-damaged", S::Damaged, Some(R::LastCheckFailed)),
        ("w6-outdated", S::Outdated, None),
        ("w6-shadowed", S::Shadowed, None),
        ("w6-foreign", S::Foreign, None),
        ("w6-conflict", S::Conflict, None),
        ("w6-newer", S::Newer, Some(R::ReceiptNewer)),
        ("w6-unavailable", S::Unavailable, Some(R::NoInstallation)),
        (
            "w6-installing-journal-unreadable",
            S::Installing,
            Some(R::JournalUnreadable),
        ),
        (
            "w6-damaged-receipt-unreadable",
            S::Damaged,
            Some(R::ReceiptUnreadable),
        ),
        ("w6-damaged-tree-missing", S::Damaged, Some(R::TreeMissing)),
        (
            "w6-damaged-manifest-missing",
            S::Damaged,
            Some(R::ManifestMissing),
        ),
        (
            "w6-damaged-manifest-changed",
            S::Damaged,
            Some(R::ManifestChanged),
        ),
        ("w6-damaged-no-usable-map", S::Damaged, Some(R::NoUsableMap)),
        ("w6-foreign-links", S::Foreign, Some(R::Links)),
        ("w6-foreign-not-folder", S::Foreign, Some(R::NotFolder)),
        (
            "w6-newer-installation-newer",
            S::Newer,
            Some(R::InstallationNewer),
        ),
        ("w6-newer-launcher-older", S::Newer, Some(R::LauncherOlder)),
        ("w6-newer-layout-newer", S::Newer, Some(R::LayoutNewer)),
    ];
    let mut states: Vec<_> = cases
        .into_iter()
        .map(|(id, card_state, reason)| {
            let folder = expansion_folder(reason);
            let card = expansion_card_fixture(ExpansionId::N64, card_state, reason, &folder);
            let other = if matches!(
                reason,
                Some(R::NoInstallation | R::InstallationNewer | R::LauncherOlder)
            ) {
                expansion_card_fixture(ExpansionId::Dreamcast, card_state, reason, &folder)
            } else {
                expansion_card_fixture(ExpansionId::Dreamcast, S::Off, None, &folder)
            };
            let mut state = expansion_page(id, PageId::W6, folder);
            state.cards = Some(vec![card, other]);
            state
        })
        .collect();

    for (id, request, confirm, card_state) in [
        (
            "w6-confirm-remove",
            ChangeRequestView::Remove,
            Confirm::Remove,
            S::On,
        ),
        (
            "w6-confirm-keep",
            ChangeRequestView::Keep {
                tree: TreeNameView::On,
            },
            Confirm::Keep,
            S::Conflict,
        ),
        (
            "w6-confirm-forget",
            ChangeRequestView::Forget,
            Confirm::Forget,
            S::Off,
        ),
    ] {
        let folder = home_folder();
        let card = expansion_card_fixture(ExpansionId::N64, card_state, None, &folder);
        let other = expansion_card_fixture(ExpansionId::Dreamcast, S::Off, None, &folder);
        let mut state = expansion_page(id, PageId::W6, folder);
        state.change_plan = Some(expansion_change_plan_fixture(request, card.clone()));
        state.cards = Some(vec![card, other]);
        state.confirm = Some(confirm);
        states.push(state);
    }

    let folder = home_folder();
    let mut card = expansion_card_fixture(ExpansionId::N64, S::On, None, &folder);
    card.cleanup_pending = true;
    let other = expansion_card_fixture(ExpansionId::Dreamcast, S::Off, None, &folder);
    let mut cleanup = expansion_page("w6-cleanup-pending", PageId::W6, folder);
    cleanup.cards = Some(vec![card, other]);
    states.push(cleanup);
    states.extend(expansion_source_states());
    states
}

fn expansion_page(id: &str, page_id: PageId, folder: FolderView) -> PageState {
    page(id, page_id, folder)
}

/// The session of a player who switched the expansions off.
fn hide_expansions(state: &mut PageState) {
    state.session.expansions_shown = false;
    state.session.prefs.show_expansions = false;
}

fn expansion_folder(reason: Option<gdl_install::expansions::StatusReason>) -> FolderView {
    use gdl_install::expansions::StatusReason;

    if reason == Some(StatusReason::NoInstallation) {
        return mode::folder_view(
            &inspection(FolderState::Absent),
            &FolderFacts::default(),
            Purpose::Installation,
        );
    }
    let mut inspected = installed_inspection();
    let installed = inspected
        .installation
        .as_mut()
        .expect("synthetic installation");
    match reason {
        Some(StatusReason::InstallationNewer) => installed.access = Access::ReadOnly,
        Some(StatusReason::LauncherOlder) => {
            installed.version = NEXT_VERSION.into();
            installed.relation = Relation::Older;
        }
        _ => {}
    }
    mode::folder_view(&inspected, &installation_facts(), Purpose::Installation)
}

const EXPANSION_TREE_BYTES: u64 = 64 << 20;
const EXPANSION_OLD_BYTES: u64 = 48 << 20;
const EXPANSION_NEEDED_BYTES: u64 = 192 << 20;
const EXPANSION_TREE_FILES: u64 = 128;

// The conflict view carries sizes directly so a display path never becomes a filesystem read.
fn expansion_card_fixture(
    expansion: crate::view::input::ExpansionId,
    state: gdl_install::expansions::ExpansionState,
    reason: Option<gdl_install::expansions::StatusReason>,
    folder: &FolderView,
) -> ExpansionCard {
    use crate::expansion_cards::CardAction as A;
    use crate::view::expansion::{
        ExpansionReceiptView, ExpansionSizesView, TreeSizeView, UsedCopyView,
    };
    use crate::view::input::{ExpansionId, TreeNameView as T};
    use gdl_install::expansions::{ExpansionState as S, StatusReason as R};

    let has_receipt = matches!(
        state,
        S::On | S::Off | S::Damaged | S::Outdated | S::Shadowed | S::Conflict
    ) && reason != Some(R::ReceiptUnreadable);
    let remembers_dump = has_receipt;
    let trees = if matches!(state, S::Absent | S::Unavailable | S::Installing)
        || matches!(
            reason,
            Some(
                R::TreeMissing | R::Links | R::NotFolder | R::InstallationNewer | R::LauncherOlder
            )
        ) {
        vec![]
    } else if state == S::Conflict {
        vec![T::On, T::Off]
    } else if state == S::Off {
        vec![T::Off]
    } else {
        vec![T::On]
    };
    let receipt = has_receipt.then(|| ExpansionReceiptView {
        layout: gdl_install::expansions::EXPANSION_LAYOUT,
        verified: match expansion {
            ExpansionId::N64 => "cartridge",
            ExpansionId::Dreamcast => "fingerprints",
        }
        .into(),
        installed: TIME.into(),
        checked: TIME.into(),
        intact: state != S::Damaged,
        source_name: Some(
            match expansion {
                ExpansionId::N64 => "synthetic.z64",
                ExpansionId::Dreamcast => "synthetic.gdi",
            }
            .into(),
        ),
        remembers_dump,
    });
    let used = match state {
        S::On | S::Shadowed => Some(UsedCopyView {
            levels: if state == S::Shadowed {
                format!(r"{FOLDER}\Gauntlet\n64\extracted\levels")
            } else {
                format!(
                    r"{FOLDER}\{}",
                    gdl_install::catalog::levels_of(expansion.into()).replace('/', "\\")
                )
            },
            place: if state == S::Shadowed {
                "gameFolder"
            } else {
                "own"
            },
            maps: 3,
        }),
        _ => None,
    };
    let mut actions = match state {
        S::Absent => vec![A::Add],
        S::Installing if reason == Some(R::JobLeft) => vec![A::OpenTask],
        S::Installing | S::Unavailable => vec![],
        S::On | S::Off => {
            let mut actions = vec![
                if state == S::On { A::Off } else { A::On },
                A::Check,
                A::Remove,
            ];
            if remembers_dump {
                actions.push(A::Forget);
            }
            actions
        }
        S::Damaged if reason == Some(R::ReceiptUnreadable) => vec![A::Repair, A::Remove],
        S::Damaged => vec![A::Repair, A::Check, A::Remove],
        S::Outdated => vec![A::Refresh, A::Remove],
        S::Shadowed => vec![A::Off, A::Check, A::Remove],
        S::Foreign if reason == Some(R::NotFolder) => vec![A::Leave],
        S::Foreign => vec![A::Adopt, A::Replace, A::Leave],
        S::Conflict => vec![A::KeepOn, A::KeepOff],
        S::Newer => {
            let mut actions = vec![];
            if folder.installed_launcher {
                actions.push(A::OpenInstalledLauncher);
            }
            actions.push(A::UpdateLauncher);
            actions
        }
    };
    if !folder.can_change {
        actions.retain(|action| matches!(action, A::Leave | A::OpenTask));
    }
    ExpansionCard {
        expansion,
        state: state.as_str(),
        reason: reason.map(R::as_str),
        code: codes::expansion_state(state),
        trees,
        receipt,
        unknown_names: if matches!(state, S::Foreign | S::Conflict) {
            vec!["notes.txt".into()]
        } else {
            vec![]
        },
        variants: if state == S::Foreign && reason.is_none() {
            vec!["Extracted".into()]
        } else {
            vec![]
        },
        used,
        cleanup_pending: false,
        sizes: (state == S::Conflict).then_some(ExpansionSizesView {
            on: Some(TreeSizeView {
                files: EXPANSION_TREE_FILES,
                bytes: EXPANSION_TREE_BYTES,
            }),
            off: Some(TreeSizeView {
                files: EXPANSION_TREE_FILES - 4,
                bytes: EXPANSION_OLD_BYTES,
            }),
        }),
        actions,
        detail: reason
            .filter(|reason| {
                matches!(
                    reason,
                    R::JournalUnreadable | R::ReceiptUnreadable | R::Links | R::NotFolder
                )
            })
            .map(|reason| format!("Synthetic expansion refusal: {}", reason.as_str())),
    }
}

fn expansion_change_plan_fixture(
    request: crate::view::input::ChangeRequestView,
    card: ExpansionCard,
) -> ChangePlanView {
    use crate::view::expansion::TreeSizeView;
    use crate::view::input::{ChangeRequestView as R, TreeNameView as T};
    use gdl_install::expansions::{EXPANSION_RECEIPT, EXTRACTED, EXTRACTED_OFF};

    let (tree, moved, size) = match request {
        R::Remove => (
            None,
            vec![EXTRACTED, EXPANSION_RECEIPT],
            Some(TreeSizeView {
                files: EXPANSION_TREE_FILES,
                bytes: EXPANSION_TREE_BYTES,
            }),
        ),
        R::Keep { tree: T::On } => (
            Some(T::On),
            vec![EXTRACTED_OFF, EXPANSION_RECEIPT],
            Some(TreeSizeView {
                files: EXPANSION_TREE_FILES - 4,
                bytes: EXPANSION_OLD_BYTES,
            }),
        ),
        R::Keep { tree: T::Off } => (
            Some(T::Off),
            vec![EXTRACTED, EXPANSION_RECEIPT],
            Some(TreeSizeView {
                files: EXPANSION_TREE_FILES,
                bytes: EXPANSION_TREE_BYTES,
            }),
        ),
        R::Forget => (None, vec![EXPANSION_RECEIPT], None),
        _ => unreachable!("synthetic dialog request"),
    };
    ChangePlanView {
        plan_id: "p-1".into(),
        expansion: card.expansion,
        request,
        nothing_to_do: false,
        tree,
        moved: moved.into_iter().map(str::to_owned).collect(),
        kept: card.unknown_names.clone(),
        size,
        card,
        phases: plans::expansion_change_phases(request.into()),
    }
}

fn expansion_source_states() -> Vec<PageState> {
    use crate::view::input::ExpansionId;
    use gdl_install::expansions::{ExpansionState as S, StatusReason as R};

    let mut states = Vec::new();
    for id in [
        "w7-empty",
        "w7-fits",
        "w7-remove-first",
        "w7-short",
        "w7-refused",
        "w7-refused-cartridge",
        "w7-drag-over",
        "w7-replace",
        "w7-remove-then-add",
    ] {
        let folder = home_folder();
        let (expansion, card_state, reason, change) = match id {
            "w7-remove-first" | "w7-remove-then-add" => (
                ExpansionId::N64,
                S::Damaged,
                Some(R::ManifestChanged),
                "repair",
            ),
            "w7-replace" => (ExpansionId::Dreamcast, S::Foreign, None, "replace"),
            "w7-refused" => (ExpansionId::Dreamcast, S::Absent, None, "add"),
            _ => (ExpansionId::N64, S::Absent, None, "add"),
        };
        let card = expansion_card_fixture(expansion, card_state, reason, &folder);
        let mut state = expansion_page(id, PageId::W7, folder.clone());
        let selected = PageExpansion {
            expansion,
            change: match change {
                "add" => ExpansionPageChange::Add,
                "repair" => ExpansionPageChange::Repair,
                "replace" => ExpansionPageChange::Replace,
                _ => unreachable!("source page operation"),
            },
        };
        state.ui = Some(PageUi {
            expansion: Some(selected),
            ..PageUi::default()
        });
        state.cards = Some(match expansion {
            ExpansionId::N64 => vec![
                card.clone(),
                expansion_card_fixture(ExpansionId::Dreamcast, S::Off, None, &folder),
            ],
            ExpansionId::Dreamcast => vec![
                expansion_card_fixture(ExpansionId::N64, S::On, None, &folder),
                card.clone(),
            ],
        });
        if !matches!(id, "w7-empty" | "w7-drag-over") {
            let mut report = expansion_source_fixture(expansion);
            if id == "w7-refused" {
                report.path = r"C:\Users\Player\Dumps\synthetic.cdi".into();
                report.files = vec![report.path.clone()];
                report.container = Container::Cdi.as_str();
                report.console = None;
                report.title = None;
                report.serial = None;
                report.revision = None;
                report.region = None;
                report.verdict = "refused";
                report.problem = Some(LauncherError::dump_refusal(
                    DumpRefusal::Cdi,
                    Some(Container::Cdi.as_str()),
                ));
            } else if id == "w7-refused-cartridge" {
                // The game's cartridge, dumped, whose bytes are not the known USA cartridge's.
                report.verdict = "refused";
                report.problem = Some(LauncherError::dump_refusal(
                    DumpRefusal::HashMismatch,
                    Some(Container::N64Rom.as_str()),
                ));
            } else {
                let space = match id {
                    "w7-remove-first" | "w7-remove-then-add" => "removeFirst",
                    "w7-short" => "short",
                    _ => "fits",
                };
                state.expansion_plan = Some(expansion_plan_fixture(card, change, space));
            }
            state.source = Some(report);
        }
        match id {
            "w7-drag-over" => {
                state.ui.as_mut().unwrap().drag_over = Some(true);
            }
            "w7-replace" => state.confirm = Some(Confirm::Replace),
            "w7-remove-then-add" => state.confirm = Some(Confirm::RemoveThenAdd),
            _ => {}
        }
        states.push(state);
    }
    states
}

fn expansion_source_fixture(expansion: crate::view::input::ExpansionId) -> SourceReport {
    use crate::view::input::ExpansionId;

    let slot = match expansion {
        ExpansionId::N64 => Slot::N64,
        ExpansionId::Dreamcast => Slot::Dreamcast,
    };
    let mut report = source(slot);
    let (path, container, serial, size) = match expansion {
        ExpansionId::N64 => (
            r"C:\Users\Player\Dumps\synthetic.z64",
            Container::N64Rom,
            "NGUE",
            32 << 20,
        ),
        ExpansionId::Dreamcast => (
            r"C:\Users\Player\Dumps\synthetic.gdi",
            Container::Gdi,
            "T-9701N",
            512 << 20,
        ),
    };
    report.path = path.into();
    report.container = container.as_str();
    report.title = Some("Synthetic expansion".into());
    report.serial = Some(serial.into());
    report.size_bytes = Some(size);
    report.files = vec![path.into()];
    if expansion == ExpansionId::Dreamcast {
        report
            .files
            .push(r"C:\Users\Player\Dumps\track01.bin".into());
        report
            .files
            .push(r"C:\Users\Player\Dumps\track03.bin".into());
    }
    report
}

fn expansion_plan_fixture(
    card: ExpansionCard,
    change: &'static str,
    space: &'static str,
) -> ExpansionPlanView {
    use crate::view::input::{ExpansionId, TreeNameView};

    let expansion = card.expansion;
    ExpansionPlanView {
        plan_id: "p-1".into(),
        expansion,
        change,
        tree: TreeNameView::On,
        verified: match expansion {
            ExpansionId::N64 => "cartridge",
            ExpansionId::Dreamcast => "fingerprints",
        },
        tree_bytes: EXPANSION_TREE_BYTES,
        needed_bytes: EXPANSION_NEEDED_BYTES,
        available_bytes: match space {
            "removeFirst" => EXPANSION_NEEDED_BYTES - EXPANSION_OLD_BYTES,
            "short" => 1 << 20,
            _ => FREE_BYTES,
        },
        old_bytes: (change != "add").then_some(EXPANSION_OLD_BYTES),
        volume: Some("C:".into()),
        space,
        card,
        phases: plans::expansion_phases(expansion.into()),
    }
}

/// Machine words and argument types shared by the page's strings and its static checks.
pub fn vocabulary() -> Value {
    use crate::error::ArgType;
    use gdl_install::catalog::CopyPlace;
    use gdl_install::expansions::{ChangeRequest, ExpansionState, StatusReason, TreeName};

    let rules_worded: BTreeMap<&str, &[&str]> = BTreeMap::from([
        ("recover.failed", &["inconsistent", "changed", "failed"][..]),
        (
            "expansion.playerFilesInside",
            &["dumpInside", "savesInside", "settingsUnread"][..],
        ),
        ("folder.notDirectory", &["unreachable"][..]),
        ("launcher.older", &["recoverUpdate"][..]),
        ("source.damaged", &["tooManyTracks"][..]),
        (
            "folder.otherInstaller",
            &["reservedName", "otherInstaller"][..],
        ),
        ("io.failed", &["otherVolume", "prefsBusy"][..]),
        ("payload.damaged", &["noRuntime"][..]),
        ("folder.collision", &["collision", "present", "exists"][..]),
        ("folder.notWritable", &["executableNotWritable"][..]),
        ("game.missing", &["gameMissing"][..]),
        ("source.wrongSlot", &["wrongSlot"][..]),
        (
            "source.unsupportedContainer",
            &[
                "unsupportedContainer",
                "trackPerFile",
                "trackMode",
                "severalSheets",
                "gdiSectorSize",
                "gdiOffset",
                "highDensityStart",
                "nkit",
                "cisoBlockSize",
            ][..],
        ),
        (
            "dump.hashMismatch",
            &[
                "changed",
                "fingerprintDigest",
                "fingerprintMissing",
                "fingerprintUnexpected",
                "hashMismatch",
            ][..],
        ),
        ("state.newerLauncher", &["newerReceipt"][..]),
    ]);
    let args: BTreeMap<_, _> = codes::CODES
        .into_iter()
        .map(|code| {
            let common: BTreeMap<&str, ArgType> =
                codes::common_arg_types(code).iter().copied().collect();
            let mut rules: BTreeMap<&str, BTreeMap<&str, ArgType>> = codes::ARGUMENT_SCHEMAS
                .iter()
                .filter(|schema| {
                    schema.code == code && schema.args != codes::common_arg_types(code)
                })
                .map(|schema| (schema.rule, schema.args.iter().copied().collect()))
                .collect();
            for rule in rules_worded
                .get(code)
                .into_iter()
                .flat_map(|rules| rules.iter())
            {
                rules.insert(rule, codes::arg_types(code, rule).iter().copied().collect());
            }
            (code, json!({ "common": common, "rules": rules }))
        })
        .collect();
    let notice_args: BTreeMap<_, BTreeMap<_, _>> = codes::NOTICE_ARGUMENT_SCHEMAS
        .iter()
        .map(|schema| (schema.rule, schema.args.iter().copied().collect()))
        .collect();
    let notice_rules: Vec<_> = codes::NOTICE_ARGUMENT_SCHEMAS
        .iter()
        .map(|schema| schema.rule)
        .collect();
    let phases: BTreeMap<String, Vec<&str>> = JOB_KINDS
        .into_iter()
        .map(|kind| {
            let mut phases = if kind == JobKind::ExpansionRemove {
                plans::expansion_change_phases(ChangeRequest::Keep(TreeName::On))
            } else {
                fixture_phases(kind)
            };
            if kind == JobKind::ExpansionInstall {
                let read = phases
                    .iter()
                    .position(|phase| phase.id == gdl_extract::READ_CARTRIDGE.0)
                    .expect("cartridge read phase");
                phases.insert(
                    read + 1,
                    PhaseSpec {
                        id: gdl_extract::READ_DISC.0,
                        unit: Unit::Bytes,
                        cancellable: true,
                        bytes: None,
                    },
                );
            }
            let key = serde_json::to_value(kind)
                .expect("job name")
                .as_str()
                .expect("job name is text")
                .to_owned();
            (key, phases.into_iter().map(|phase| phase.id).collect())
        })
        .collect();
    json!({
        "codes": codes::CODES.as_slice(),
        "rulesWorded": rules_worded,
        "phases": phases,
        "noticeRules": notice_rules,
        "actions": [Action::Retry, Action::ChooseFolder, Action::UseDefaultFolder, Action::UseSuggestedFolder,
            Action::ChooseSource, Action::UseInOtherSlot, Action::OpenInstalledLauncher, Action::OpenReleases,
            Action::OpenLog, Action::CopyDetails, Action::Play, Action::Stop, Action::RemoveThenAdd,
            Action::Update, Action::Continue],
        "cardActions": [CardAction::Add, CardAction::Repair, CardAction::Refresh, CardAction::Replace,
            CardAction::Adopt, CardAction::Leave, CardAction::On, CardAction::Off, CardAction::Check,
            CardAction::Remove, CardAction::KeepOn, CardAction::KeepOff, CardAction::Forget,
            CardAction::OpenTask, CardAction::UpdateLauncher, CardAction::OpenInstalledLauncher],
        "cardStates": ExpansionState::ALL.map(ExpansionState::as_str),
        "reasons": StatusReason::ALL.map(StatusReason::as_str),
        "places": ([CopyPlace::Own, CopyPlace::GameFolder, CopyPlace::InstallationAssets,
            CopyPlace::Installation, CopyPlace::Above, CopyPlace::Elsewhere].map(CopyPlace::as_str)),
        "containers": ([Container::N64Rom, Container::CueSheet, Container::Gdi, Container::GameCubeIso,
            Container::GameCubeCiso, Container::Rvz, Container::Wia, Container::Gcz, Container::Wbfs,
            Container::Tgc, Container::Nfs, Container::Zip, Container::SevenZip, Container::Chd,
            Container::Cdi, Container::MdsMdf, Container::Nrg, Container::CloneCd, Container::PlainIso,
            Container::Unknown].map(Container::as_str)),
        "knownFolders": ([KnownFolder::Documents, KnownFolder::Desktop, KnownFolder::Pictures,
            KnownFolder::Videos, KnownFolder::Music].map(KnownFolder::as_str)),
        "modes": [Mode::Install, Mode::Update, Mode::OlderLauncher, Mode::Launch, Mode::Recover,
            Mode::Invalid, Mode::OtherInstallerFolder],
        "holds": ([Hold::GameRunning, Hold::LockBusy].map(Hold::resumes_when)),
        "args": args,
        "noticeArgs": notice_args,
        "noticeOnlyCodes": ["folder.cloudSynced", "folder.protected", "folder.nonAsciiOldWindows", "expansion.shadowed"],
    })
}

#[cfg(test)]
mod tests {
    use std::collections::BTreeSet;
    use std::fs;
    use std::path::PathBuf;

    use gdl_install::expansions::{ExpansionState, StatusReason};

    use crate::error::ArgType;
    use crate::view::input::ExpansionId;

    use super::*;

    const STATES_GOLDEN: &str = include_str!("../tests/data/page-states.json");
    const VOCABULARY_GOLDEN: &str = include_str!("../tests/data/vocabulary.json");
    const IPC_SHAPES_GOLDEN: &str = include_str!("../tests/data/ipc-shapes.json");

    /// The word no machine name the window can print may hold, in any letter case.
    const UNPRINTED_WORD: &str = "alpha";

    fn golden<T: Serialize>(value: &T, expected: &str, name: &str) {
        let actual = format!("{}\n", serde_json::to_string_pretty(value).unwrap());
        if actual != expected {
            let target = std::env::var_os("CARGO_TARGET_DIR")
                .map(PathBuf::from)
                .unwrap_or_else(|| {
                    PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../../../../build/launcher")
                });
            fs::create_dir_all(&target).unwrap();
            let path = target.join(format!("{name}.new.json"));
            fs::write(&path, actual).unwrap();
            panic!("{name} differ; inspect {}", path.display());
        }
    }

    #[test]
    fn the_states_are_the_committed_golden() {
        golden(&page_states(), STATES_GOLDEN, "page-states");
    }

    #[test]
    fn the_vocabulary_is_the_committed_golden() {
        golden(&vocabulary(), VOCABULARY_GOLDEN, "vocabulary");
    }

    /// Every key and every text of `value`, at any depth, that holds [`UNPRINTED_WORD`] in any
    /// letter case, each by its trail below `trail`.
    fn naming_the_alpha(value: &Value, trail: &str, found: &mut Vec<String>) {
        let names = |text: &str| text.to_ascii_lowercase().contains(UNPRINTED_WORD);
        match value {
            Value::String(text) if names(text) => found.push(format!("{trail}: {text}")),
            Value::Array(values) => {
                for (index, value) in values.iter().enumerate() {
                    naming_the_alpha(value, &format!("{trail}[{index}]"), found);
                }
            }
            Value::Object(object) => {
                for (key, value) in object {
                    let trail = format!("{trail}.{key}");
                    if names(key) {
                        found.push(trail.clone());
                    }
                    naming_the_alpha(value, &trail, found);
                }
            }
            _ => {}
        }
    }

    #[test]
    fn no_wire_name_names_the_alpha() {
        // The page prints codes, rules, states, modes and an inspection's keys in its technical
        // details, so none of the machine words it is given, nor any value of a state or a
        // command's shape, names the alpha.
        for (name, golden) in [
            ("vocabulary", VOCABULARY_GOLDEN),
            ("page-states", STATES_GOLDEN),
            ("ipc-shapes", IPC_SHAPES_GOLDEN),
        ] {
            let value: Value = serde_json::from_str(golden).unwrap();
            let mut found = Vec::new();
            naming_the_alpha(&value, name, &mut found);
            assert!(found.is_empty(), "{name} names the alpha: {found:?}");
        }
        // The walk finds the word in a key and in a text at any depth, in any letter case.
        let mut found = Vec::new();
        let named = json!({"rules": [{"Alpha": 1}, "folder.ALPHAInstall"], "mode": "launch"});
        naming_the_alpha(&named, "named", &mut found);
        assert_eq!(
            found,
            [
                "named.rules[0].Alpha",
                "named.rules[1]: folder.ALPHAInstall"
            ]
        );
    }

    #[test]
    fn installation_versions_agree_with_the_inspecting_session() {
        use std::cmp::Ordering;

        use gdl_release::Version;

        for state in page_states() {
            let running = Version::parse(&state.session.launcher.version).unwrap();
            for folder in std::iter::once(&state.session.start).chain(state.folder.iter()) {
                let Some(installed) = &folder.inspection.installation else {
                    continue;
                };
                assert_eq!(
                    installed.launcher, state.session.launcher.version,
                    "{}",
                    state.id
                );
                let version = Version::parse(&installed.version).unwrap();
                let relation = match running.cmp(&version) {
                    Ordering::Less => "older",
                    Ordering::Equal => "same",
                    Ordering::Greater => "newer",
                };
                assert_eq!(installed.relation, relation, "{}", state.id);
                if let Some(problem) = folder
                    .problem
                    .as_ref()
                    .filter(|problem| problem.code == "launcher.older")
                {
                    assert_eq!(
                        problem.args["running"],
                        ArgValue::Text(installed.launcher.clone())
                    );
                    assert_eq!(
                        problem.args["installed"],
                        ArgValue::Text(installed.version.clone())
                    );
                }
            }
        }
    }

    #[test]
    fn every_page_has_a_state() {
        let states = page_states();
        for page in [
            PageId::W1,
            PageId::W2,
            PageId::W3,
            PageId::W4,
            PageId::W5,
            PageId::W6,
            PageId::W7,
            PageId::W8,
            PageId::W13,
            PageId::W14,
            PageId::W15a,
            PageId::W17,
        ] {
            assert!(
                states.iter().any(|state| state.page == page),
                "missing page {page:?}"
            );
        }
    }

    #[test]
    fn every_mode_has_a_state() {
        let states = page_states();
        for mode in [
            Mode::Install,
            Mode::Update,
            Mode::OlderLauncher,
            Mode::Launch,
            Mode::Recover,
            Mode::Invalid,
            Mode::OtherInstallerFolder,
        ] {
            assert!(
                states.iter().any(|state| state.session.start.mode == mode
                    || state
                        .folder
                        .as_ref()
                        .is_some_and(|folder| folder.mode == mode)),
                "missing mode {mode:?}"
            );
        }
    }

    #[test]
    fn every_card_state_and_its_reasons_have_a_state() {
        let states = page_states();
        let cards: Vec<_> = states
            .iter()
            .filter(|state| state.page == PageId::W6)
            .flat_map(|state| state.cards.iter().flatten())
            .collect();
        for state in ExpansionState::ALL {
            assert!(
                cards.iter().any(|card| card.state == state.as_str()),
                "missing card state {state:?}"
            );
        }
        for reason in StatusReason::ALL {
            assert!(
                cards
                    .iter()
                    .any(|card| card.reason == Some(reason.as_str())),
                "missing card reason {reason:?}"
            );
        }
    }

    #[test]
    fn every_job_kind_has_a_w3_state() {
        let states = page_states();
        for kind in JOB_KINDS {
            assert!(
                states
                    .iter()
                    .filter(|state| state.page == PageId::W3)
                    .flat_map(|state| state.events.iter().flatten())
                    .any(|event| matches!(event, JobEvent::Started { job, .. } if *job == kind)),
                "missing job kind {kind:?}"
            );
        }
    }

    #[test]
    fn the_review_states_are_listed() {
        let states = page_states();
        let ids: BTreeSet<_> = states.iter().map(|state| state.id.as_str()).collect();
        for id in [
            "w1",
            "w1-known-installations",
            "w2-empty",
            "w2-identifying",
            "w2-recognised",
            "w2-ready",
            "w2-wrong-slot",
            "w2-several-notices",
            "w2-drag-over",
            "w2-dumps-chosen",
            "w2-dump-refused",
            "w2-dump-reading",
            "w2-expansions-hidden",
            "w2-automatic-off",
            "w3-install",
            "w3-install-past-commit",
            "w3-update-download",
            "w3-update-swap",
            "w3-automatic-update",
            "w3-hold-game",
            "w3-hold-lock",
            "w3-recover",
            "w3-expansion-install",
            "w3-expansion-cleanup",
            "w3-expansion-remove",
            "w3-expansion-toggle",
            "w3-expansion-adopt",
            "w3-verify",
            "w3-expansion-forget",
            "w3-closing",
            "w3-failed",
            "w3-install-fingerprint-refused",
            "w3-cancelled",
            "w3-stop",
            "w4-installed",
            "w4-installed-expansions",
            "w4-expansion-not-added",
            "w4-expansions-hidden",
            "w4-probe-failed",
            "w4-not-recorded",
            "w4-updated",
            "w4-after-update",
            "w5-launch",
            "w5-update-bundled",
            "w5-update-release",
            "w5-update-offered",
            "w5-older-launcher",
            "w5-cleanup-pending",
            "w5-cleanup-left-again",
            "w5-text-size-not-kept",
            "w5-check-offline",
            "w5-check-rate-limited",
            "w5-game-running",
            "w5-expansions-hidden",
            "w5-automatic-off",
            "w5-automatic-locked",
            "w8",
            "w8-bundled",
            "w8-offered",
            "w13-install-rolled-back",
            "w13-install-finished",
            "w13-update-rolled-back",
            "w13-expansion-refused",
            "w13-held",
            "w13-stopped",
            "w13-hand-over",
            "w14-receiptInvalid",
            "w14-otherPlatform",
            "w14-gameMissing",
            "w14-newerLauncher",
            "w14-journalUnreadable",
            "w14-unreadable",
            "w14-links",
            "w14-notDirectory",
            "w14-missingDrive",
            "w14-otherInstaller",
            "w14-olderRecoverUpdate",
            "w14-locate-none",
            "w15a",
            "w15a-start-failed",
            "w17",
            "w6-damaged-receipt-unreadable",
            "w6-foreign-not-folder",
            "w6-newer-launcher-older",
            "w6-confirm-remove",
            "w6-confirm-keep",
            "w6-confirm-forget",
            "w7-empty",
            "w7-fits",
            "w7-remove-first",
            "w7-short",
            "w7-refused",
            "w7-refused-cartridge",
            "w7-drag-over",
            "w7-replace",
            "w7-remove-then-add",
        ] {
            assert!(ids.contains(id), "missing state {id}");
        }
        for card_state in ExpansionState::ALL {
            assert!(ids.contains(format!("w6-{}", card_state.as_str()).as_str()));
        }
        for blocker in blockers() {
            assert!(ids.contains(format!("w2-blocker-{}", blocker.rule()).as_str()));
        }
        for warning in warnings() {
            assert!(ids.contains(format!("w2-warning-{}", warning.rule()).as_str()));
        }
        for code in codes::CODES
            .into_iter()
            .filter(|code| code.starts_with("source.") || code.starts_with("dump."))
        {
            // A cartridge's mismatch is refused as the Legends page reads its dump; a GameCube
            // source is never refused for it.
            let page = if code == "dump.hashMismatch" {
                PageId::W7
            } else {
                PageId::W2
            };
            assert!(
                states.iter().any(|state| state.page == page
                    && state
                        .source
                        .as_ref()
                        .and_then(|source| source.problem.as_ref())
                        .is_some_and(|problem| problem.code == code)),
                "missing source refusal {code}"
            );
        }
    }

    #[test]
    fn states_are_repeatable_unique_and_selected_by_their_exact_id() {
        let states = page_states();
        assert_eq!(states, page_states());
        let mut ids = BTreeSet::new();
        for page in &states {
            assert!(ids.insert(&page.id), "duplicate state {}", page.id);
            assert_eq!(state(&page.id).unwrap(), *page);
        }
        for id in ["", "W1", "w1 ", "not-a-page"] {
            assert!(
                matches!(state(id), Err(SessionError::StateUnknown { id: unknown }) if unknown == id)
            );
        }
    }

    #[test]
    fn expansion_pages_keep_their_ribbon_card_order_and_library_actions() {
        let root = tempfile::tempdir().unwrap();
        for state in page_states()
            .into_iter()
            .filter(|state| matches!(state.page, PageId::W6 | PageId::W7))
        {
            assert!(state.session.expansions_shown, "{}", state.id);
            assert!(state.session.prefs.show_expansions, "{}", state.id);
            let cards = state.cards.as_ref().unwrap();
            assert_eq!(
                cards.iter().map(|card| card.expansion).collect::<Vec<_>>(),
                [ExpansionId::N64, ExpansionId::Dreamcast]
            );
            let folder = state.folder.as_ref().unwrap();
            for card in cards {
                let card_state = ExpansionState::ALL
                    .into_iter()
                    .find(|state| state.as_str() == card.state)
                    .unwrap();
                let reason = card.reason.map(|reason| {
                    StatusReason::ALL
                        .into_iter()
                        .find(|known| known.as_str() == reason)
                        .unwrap()
                });
                let mut status = crate::expansion_cards::tests::status(card_state, reason);
                status.expansion = card.expansion.into();
                if card
                    .receipt
                    .as_ref()
                    .is_some_and(|receipt| receipt.remembers_dump)
                {
                    status.receipt = Some(crate::view::expansion::tests::receipt());
                }
                let actual = crate::expansion_cards::card(root.path(), &status, folder);
                assert_eq!(card.actions, actual.actions, "{} {}", state.id, card.state);
            }
        }
    }

    #[test]
    fn expansion_confirmations_keep_their_measurements_and_space_rules() {
        use crate::view::input::{ChangeRequestView, TreeNameView};

        let keep = state("w6-confirm-keep").unwrap().change_plan.unwrap();
        assert_eq!(
            keep.request,
            ChangeRequestView::Keep {
                tree: TreeNameView::On
            }
        );
        assert_eq!(keep.size, keep.card.sizes.as_ref().unwrap().off);
        assert!(keep.moved.contains(&"extracted.off".into()));
        assert!(!keep.moved.contains(&"extracted".into()));
        assert_eq!(keep.kept, keep.card.unknown_names);
        let forget = state("w6-confirm-forget").unwrap().change_plan.unwrap();
        assert_eq!(forget.request, ChangeRequestView::Forget);
        assert_eq!(forget.tree, None);
        assert_eq!(forget.size, None);
        assert_eq!(forget.moved, ["expansion.json"]);
        for (id, space) in [
            ("w7-fits", "fits"),
            ("w7-remove-first", "removeFirst"),
            ("w7-short", "short"),
        ] {
            let page = state(id).unwrap();
            let plan = page.expansion_plan.unwrap();
            assert_eq!(plan.space, space);
            let old = plan.old_bytes.unwrap_or(0);
            let expected = if plan.available_bytes >= plan.needed_bytes {
                "fits"
            } else if plan.available_bytes.saturating_add(old) >= plan.needed_bytes {
                "removeFirst"
            } else {
                "short"
            };
            assert_eq!(space, expected);
        }
    }

    #[test]
    fn transient_page_state_is_explicit_without_interpreting_its_id() {
        assert_eq!(state("w3-closing").unwrap().ui.unwrap().closing, Some(true));
        let size = state("w5-text-size-not-kept").unwrap();
        assert_eq!(size.ui.unwrap().text_size_not_kept, Some(true));
        assert!(!size.session.prefs.writable && size.session.prefs.read_only);
        for state in page_states()
            .into_iter()
            .filter(|state| state.page == PageId::W7)
        {
            let selected = state.ui.unwrap().expansion.unwrap();
            let slot = match selected.expansion {
                ExpansionId::N64 => Slot::N64,
                ExpansionId::Dreamcast => Slot::Dreamcast,
            };
            if let Some(source) = state.source {
                assert_eq!(source.slot, slot, "{}", state.id);
            }
            if let Some(plan) = state.expansion_plan {
                assert_eq!(plan.expansion, selected.expansion, "{}", state.id);
                assert_eq!(
                    serde_json::to_value(selected.change).unwrap(),
                    plan.change,
                    "{}",
                    state.id
                );
            }
        }
    }

    #[test]
    fn vocabulary_keeps_all_argument_types_and_distinguishes_notice_words() {
        let vocabulary = vocabulary();
        for code in codes::CODES {
            assert_eq!(
                vocabulary["args"][code]["common"],
                json!(
                    codes::common_arg_types(code)
                        .iter()
                        .copied()
                        .collect::<BTreeMap<_, _>>()
                )
            );
        }
        for schema in codes::ARGUMENT_SCHEMAS {
            let code = &vocabulary["args"][schema.code];
            let stored = code["rules"].get(schema.rule).unwrap_or(&code["common"]);
            assert_eq!(
                *stored,
                json!(schema.args.iter().copied().collect::<BTreeMap<_, _>>()),
                "{} {}",
                schema.code,
                schema.rule
            );
        }
        for schema in codes::NOTICE_ARGUMENT_SCHEMAS {
            assert_eq!(
                vocabulary["noticeArgs"][schema.rule],
                json!(schema.args.iter().copied().collect::<BTreeMap<_, _>>())
            );
        }
        assert_eq!(vocabulary["args"]["game.probeFailed"]["common"], json!({}));
        assert_eq!(vocabulary["noticeArgs"]["probeFailed"]["status"], "count");
        assert_eq!(
            vocabulary["args"]["source.wrongSlot"]["common"],
            json!({ "wanted": "console" })
        );
        assert_eq!(
            vocabulary["args"]["source.wrongSlot"]["rules"]["wrongSlot"]["found"],
            "console"
        );
    }

    fn check_arguments(value: &Value, trail: &str) {
        match value {
            Value::Object(object) => {
                if let (Some(code), Some(rule), Some(args)) = (
                    object.get("code").and_then(Value::as_str),
                    object.get("rule").and_then(Value::as_str),
                    object.get("args").and_then(Value::as_object),
                ) {
                    assert!(
                        codes::CODES.contains(&code),
                        "unknown code at {trail}: {code}"
                    );
                    let schema = if object.contains_key("source") {
                        codes::notice_arg_types(rule)
                    } else {
                        for (name, _) in codes::common_arg_types(code) {
                            assert!(
                                args.contains_key(*name),
                                "missing argument at {trail}: {code} {name}"
                            );
                        }
                        codes::arg_types(code, rule)
                    };
                    for (name, value) in args {
                        let kind = schema
                            .iter()
                            .find_map(|(known, kind)| (*known == name).then_some(*kind))
                            .unwrap_or_else(|| {
                                panic!("undeclared argument at {trail}: {code} {rule} {name}")
                            });
                        let matches = match kind {
                            ArgType::Bytes => value.as_u64().is_some(),
                            ArgType::Count => value.is_number(),
                            ArgType::Path
                            | ArgType::Version
                            | ArgType::Time
                            | ArgType::Text
                            | ArgType::Names
                            | ArgType::Platform
                            | ArgType::Console
                            | ArgType::Container
                            | ArgType::Expansion
                            | ArgType::KnownFolder
                            | ArgType::Place
                            | ArgType::Tree
                            | ArgType::Verified => value.is_string(),
                        };
                        assert!(
                            matches,
                            "wrong type at {trail}: {code} {rule} {name}: {value}"
                        );
                    }
                }
                for (key, value) in object {
                    check_arguments(value, &format!("{trail}.{key}"));
                }
            }
            Value::Array(values) => {
                for (index, value) in values.iter().enumerate() {
                    check_arguments(value, &format!("{trail}[{index}]"));
                }
            }
            _ => {}
        }
    }

    #[test]
    fn every_state_argument_has_its_declared_type() {
        for state in page_states() {
            check_arguments(&serde_json::to_value(&state).unwrap(), &state.id);
        }
    }

    #[test]
    fn state_events_follow_the_announced_job_and_its_progress_scope() {
        for state in page_states() {
            let Some(events) = &state.events else {
                continue;
            };
            let Some(JobEvent::Started {
                phases, progress, ..
            }) = events.first()
            else {
                panic!("{} starts without a job", state.id);
            };
            let mut current = None;
            let mut previous_done = 0;
            let mut ended = false;
            for event in events.iter().skip(1) {
                assert!(!ended, "{} sends an event after finishing", state.id);
                match event {
                    JobEvent::Started { .. } => panic!("{} starts twice", state.id),
                    JobEvent::Phase {
                        id,
                        cancellable,
                        unit,
                    } => {
                        let declared = phases.iter().find(|phase| phase.id == *id).unwrap();
                        assert_eq!(
                            (*cancellable, *unit),
                            (declared.cancellable, declared.unit),
                            "{} {id}",
                            state.id
                        );
                        current = Some(*unit);
                        if *progress == ProgressScope::Phase {
                            previous_done = 0;
                        }
                    }
                    JobEvent::Progress {
                        done, total, unit, ..
                    } => {
                        assert_eq!(
                            current,
                            Some(*unit),
                            "{} progress without its phase",
                            state.id
                        );
                        assert_ne!(*unit, Unit::None);
                        assert!(
                            *done <= *total && *done >= previous_done,
                            "{} invalid progress {done}/{total}",
                            state.id
                        );
                        previous_done = *done;
                    }
                    JobEvent::Hold {
                        error,
                        resumes_when,
                    } => {
                        let hold = match *resumes_when {
                            "gameClosed" => Hold::GameRunning,
                            "lockFree" => Hold::LockBusy,
                            _ => panic!("unknown hold"),
                        };
                        assert_eq!(error.code, codes::hold(hold));
                    }
                    JobEvent::Finished {
                        outcome,
                        changes,
                        result,
                        error,
                    } => {
                        ended = true;
                        match outcome {
                            Outcome::Succeeded => {
                                assert!(result.is_some());
                                assert!(error.is_none());
                            }
                            Outcome::Cancelled => {
                                assert!(result.is_none());
                                assert!(error.is_none());
                            }
                            Outcome::Failed => {
                                assert!(result.is_none());
                                assert_eq!(error.as_ref().unwrap().changes, Some(*changes));
                            }
                        }
                    }
                    JobEvent::Notice { .. } | JobEvent::Resumed => {}
                }
            }
            assert_eq!(
                state.session.job.is_none(),
                ended,
                "{} replay status",
                state.id
            );
        }
    }

    #[test]
    fn vocabulary_contains_both_platform_phase_sets_and_every_expansion_worker_phase() {
        let vocabulary = vocabulary();
        let phases = &vocabulary["phases"];
        for id in [gdl_install::PERSONALISE.0, gdl_install::COPY_LAUNCHER.0] {
            assert!(phases["install"].as_array().unwrap().contains(&json!(id)));
        }
        for expansion in [Expansion::N64, Expansion::Dreamcast] {
            for phase in plans::expansion_phases(expansion) {
                assert!(
                    phases["expansionInstall"]
                        .as_array()
                        .unwrap()
                        .contains(&json!(phase.id))
                );
            }
        }
        for request in [
            gdl_install::expansions::ChangeRequest::Remove,
            gdl_install::expansions::ChangeRequest::Keep(gdl_install::expansions::TreeName::On),
        ] {
            for phase in plans::expansion_change_phases(request) {
                assert!(
                    phases["expansionRemove"]
                        .as_array()
                        .unwrap()
                        .contains(&json!(phase.id))
                );
            }
        }
        for (kind, phases) in phases.as_object().unwrap() {
            let unique: BTreeSet<_> = phases
                .as_array()
                .unwrap()
                .iter()
                .map(|phase| phase.as_str().unwrap())
                .collect();
            assert_eq!(
                unique.len(),
                phases.as_array().unwrap().len(),
                "duplicate phase in {kind}"
            );
        }
    }
}
