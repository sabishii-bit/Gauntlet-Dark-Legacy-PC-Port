//! Chooses the folder a start opens from explicit input, installed state, remembered folders
//! and the default under the supplied home. Inspection never changes a folder or its record.

use std::path::{Path, PathBuf};

use gdl_install::{FolderState, Inspection};
use gdl_release::Version;
use serde::Serialize;

use crate::prefs::{KnownInstallation, KnownState};

/// The folder under the supplied home that holds the default installation.
pub const GAMES_FOLDER: &str = "Games";
/// The unnumbered default installation's name.
pub const DEFAULT_FOLDER: &str = "Gauntlet Dark Legacy";
/// The highest numbered alternative considered for the default installation.
pub const MAX_DEFAULT_NUMBER: u32 = 99;

/// Which input decided the folder opened at startup.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub enum StartedBy {
    Directory,
    OwnFolder,
    List,
    Default,
}

/// Paths supplied by the caller, with no dependence on this process's working folder or home.
pub struct StartInputs<'a> {
    /// The explicit directory option, which wins whatever its folder holds.
    pub directory: Option<&'a Path>,
    /// The running launcher file's folder, captured before startup work begins.
    pub own_folder: Option<&'a Path>,
    pub known: &'a [KnownInstallation],
    pub home: &'a Path,
    /// The version the caller uses when inspecting each path through `look`.
    pub running: &'a Version,
}

/// A folder and the evidence that selected it, with stale pending records for the caller to drop.
#[derive(Debug)]
pub struct StartChoice {
    pub folder: PathBuf,
    pub by: StartedBy,
    pub inspection: Inspection,
    /// Pending entries encountered before the choice that hold none of the launcher's state.
    pub forget: Vec<String>,
}

/// No permitted default remains within the bounded search; the caller must ask for a folder.
#[derive(Clone, Copy, Debug, PartialEq, Eq, thiserror::Error)]
#[error("No default installation folder is available within the numbered limit")]
pub struct DefaultFolderUnavailable;

impl DefaultFolderUnavailable {
    /// The stable reason for the caller's diagnostic.
    pub fn rule(&self) -> &'static str {
        "defaultFoldersFull"
    }
}

/// Chooses the first applicable startup input, looking at each candidate only when needed.
/// Alpha folders are passed over unless explicitly named; exhausted defaults are refused.
pub fn choose_start(
    inputs: &StartInputs<'_>,
    look: &dyn Fn(&Path) -> Inspection,
) -> Result<StartChoice, DefaultFolderUnavailable> {
    let mut forget = Vec::new();
    if let Some(folder) = inputs.directory {
        return Ok(choice(folder, StartedBy::Directory, look(folder), forget));
    }
    if let Some(folder) = inputs.own_folder {
        let inspection = look(folder);
        if !has_alpha(&inspection) && holds_launcher_state(&inspection) {
            return Ok(choice(folder, StartedBy::OwnFolder, inspection, forget));
        }
    }

    let mut known: Vec<_> = inputs.known.iter().collect();
    // UTC timestamps have a fixed spelling. Keep list order for ties and undated entries.
    known.sort_by(|a, b| b.last_used.cmp(&a.last_used));
    for entry in known {
        let folder = Path::new(&entry.path);
        let inspection = look(folder);
        if entry.state == KnownState::Pending && !holds_launcher_state(&inspection) {
            forget.push(entry.path.clone());
            continue;
        }
        if !has_alpha(&inspection) {
            return Ok(choice(folder, StartedBy::List, inspection, forget));
        }
    }

    let (folder, inspection) = inspected_default(inputs.home, look)?;
    Ok(choice(&folder, StartedBy::Default, inspection, forget))
}

/// The default under `home`, retaining its installation or unfinished work. Otherwise chooses
/// an absent or empty folder, up to the numbered limit, without creating or reserving anything.
pub fn default_folder(
    home: &Path,
    look: &dyn Fn(&Path) -> Inspection,
) -> Result<PathBuf, DefaultFolderUnavailable> {
    inspected_default(home, look).map(|(folder, _)| folder)
}

fn choice(
    folder: &Path,
    by: StartedBy,
    inspection: Inspection,
    forget: Vec<String>,
) -> StartChoice {
    StartChoice {
        folder: folder.to_path_buf(),
        by,
        inspection,
        forget,
    }
}

/// Keeps the inspection that made the choice, so a second read cannot change its evidence.
fn inspected_default(
    home: &Path,
    look: &dyn Fn(&Path) -> Inspection,
) -> Result<(PathBuf, Inspection), DefaultFolderUnavailable> {
    let games = home.join(GAMES_FOLDER);
    let folder = games.join(DEFAULT_FOLDER);
    let inspection = look(&folder);
    if !has_alpha(&inspection) && (holds_launcher_state(&inspection) || free(&inspection)) {
        return Ok((folder, inspection));
    }
    for number in 2..=MAX_DEFAULT_NUMBER {
        let folder = games.join(format!("{DEFAULT_FOLDER} ({number})"));
        let inspection = look(&folder);
        if !has_alpha(&inspection) && free(&inspection) {
            return Ok((folder, inspection));
        }
    }
    Err(DefaultFolderUnavailable)
}

fn has_alpha(inspection: &Inspection) -> bool {
    inspection.state == FolderState::AlphaInstall || !inspection.alpha_markers.is_empty()
}

fn free(inspection: &Inspection) -> bool {
    matches!(inspection.state, FolderState::Absent | FolderState::Empty)
}

/// Receipts and journals keep a folder discoverable even when they cannot be used or read.
pub(crate) fn holds_launcher_state(inspection: &Inspection) -> bool {
    matches!(
        inspection.state,
        FolderState::Pending
            | FolderState::Installed
            | FolderState::ReceiptInvalid
            | FolderState::OtherPlatform
            | FolderState::GameMissing
            | FolderState::NewerLauncher
            | FolderState::JournalUnreadable
    ) || !inspection.journals.is_empty()
}

#[cfg(test)]
mod tests {
    use std::cell::RefCell;
    use std::path::Path;
    use std::time::SystemTime;
    use std::{fs, io};

    use gdl_files::{Cancel, Job, NoProgress};
    use gdl_fixtures::{InstallFixture, RuntimeFiles, link_folder, make_alpha_markers, snapshot};
    use gdl_install::{
        FolderRecord, INSTALL_JOURNAL, InstallFolder, InstallPhase, JOURNAL_DIR, JOURNAL_SCHEMA,
        MIN_LAUNCHER, RECEIPT_FILE, RecoveryOutcome, STATE_DIR, recover_install,
    };
    use gdl_release::Platform;
    use serde_json::{Map, json};

    use crate::mode::{FolderFacts, MISSING_RETRY, Mode, folder_view};
    use crate::prefs::{PrefsRecord, PrefsStore};
    use crate::view::input::Purpose;

    use super::*;

    const VERSION: &str = "1.0.0-beta";
    const EARLIER: &str = "2026-12-01T12:00:00Z";
    const LATER: &str = "2026-12-02T12:00:00Z";
    const MOST_ERROR_BYTES: usize = 128;
    const STAGING: &str = "install-AbC123xy";

    fn running() -> Version {
        Version::parse(VERSION).unwrap()
    }

    fn installed(folder: &Path) {
        let platform = Platform::of_this_build().expect("tests run on a supported platform");
        InstallFixture::write(folder, RuntimeFiles::standard(platform.as_str(), VERSION)).unwrap();
    }

    fn known(folder: &Path, state: KnownState, last_used: Option<&str>) -> KnownInstallation {
        KnownInstallation {
            path: folder.to_str().unwrap().into(),
            state,
            last_used: last_used.map(str::to_owned),
            other: Map::new(),
        }
    }

    fn inputs<'a>(home: &'a Path, running: &'a Version) -> StartInputs<'a> {
        StartInputs {
            directory: None,
            own_folder: None,
            known: &[],
            home,
            running,
        }
    }

    fn choose(inputs: &StartInputs<'_>) -> StartChoice {
        choose_start(inputs, &|folder| {
            InstallFolder::inspect(folder, inputs.running)
        })
        .unwrap()
    }

    fn base(home: &Path) -> PathBuf {
        home.join(GAMES_FOLDER).join(DEFAULT_FOLDER)
    }

    fn numbered(home: &Path, number: u32) -> PathBuf {
        home.join(GAMES_FOLDER)
            .join(format!("{DEFAULT_FOLDER} ({number})"))
    }

    fn assert_mode(choice: &StartChoice, known: Option<KnownState>, expected: Mode) {
        let facts = FolderFacts {
            known,
            ..FolderFacts::default()
        };
        assert_eq!(
            folder_view(&choice.inspection, &facts, Purpose::Installation).mode,
            expected,
            "{choice:?}"
        );
    }

    #[test]
    fn the_installed_copy_opens_its_own_installation_with_the_list() {
        own_installation(true);
    }

    #[test]
    fn the_installed_copy_opens_its_own_installation_without_the_list() {
        own_installation(false);
    }

    fn own_installation(with_list: bool) {
        let dir = tempfile::tempdir().unwrap();
        let home = dir.path().join("home");
        let own = dir.path().join("moved-game");
        installed(&own);
        let entries = if with_list {
            vec![known(
                &dir.path().join("other-game"),
                KnownState::Installed,
                Some(LATER),
            )]
        } else {
            Vec::new()
        };
        let running = running();
        let mut inputs = inputs(&home, &running);
        inputs.own_folder = Some(&own);
        inputs.known = &entries;
        let before = snapshot(dir.path()).unwrap();
        let chosen = choose(&inputs);
        assert_eq!(chosen.folder, own);
        assert_eq!(chosen.by, StartedBy::OwnFolder);
        assert_mode(&chosen, None, Mode::Launch);
        assert!(chosen.forget.is_empty());
        assert_eq!(snapshot(dir.path()).unwrap(), before);
    }

    #[test]
    fn directory_wins_over_everything() {
        let dir = tempfile::tempdir().unwrap();
        let explicit = dir.path().join("alpha");
        fs::create_dir(&explicit).unwrap();
        make_alpha_markers(&explicit, &["installation.json"]).unwrap();
        let own = dir.path().join("own");
        installed(&own);
        let entries = [known(&base(dir.path()), KnownState::Installed, Some(LATER))];
        let running = running();
        let mut inputs = inputs(dir.path(), &running);
        inputs.directory = Some(&explicit);
        inputs.own_folder = Some(&own);
        inputs.known = &entries;
        let chosen = choose_start(&inputs, &|folder| {
            assert_eq!(folder, explicit, "lower priorities must not be inspected");
            InstallFolder::inspect(folder, &running)
        })
        .unwrap();
        assert_eq!(chosen.folder, explicit);
        assert_eq!(chosen.by, StartedBy::Directory);
        assert_mode(&chosen, None, Mode::AlphaFolder);
    }

    #[test]
    fn the_list_uses_newest_times_and_keeps_ties_in_record_order() {
        let dir = tempfile::tempdir().unwrap();
        let entries = [
            known(&dir.path().join("undated"), KnownState::Installed, None),
            known(
                &dir.path().join("older"),
                KnownState::Installed,
                Some(EARLIER),
            ),
            known(
                &dir.path().join("newest"),
                KnownState::Installed,
                Some(LATER),
            ),
            known(&dir.path().join("tied"), KnownState::Installed, Some(LATER)),
        ];
        let unchanged = entries.clone();
        let running = running();
        let mut inputs = inputs(dir.path(), &running);
        inputs.known = &entries;
        assert_eq!(choose(&inputs).folder, Path::new(&entries[2].path));
        inputs.known = &entries[..2];
        assert_eq!(choose(&inputs).folder, Path::new(&entries[1].path));
        inputs.known = &entries[..1];
        assert_eq!(choose(&inputs).folder, Path::new(&entries[0].path));
        assert_eq!(entries, unchanged);
    }

    #[test]
    fn a_pending_entry_with_nothing_is_forgotten() {
        let dir = tempfile::tempdir().unwrap();
        let empty = dir.path().join("empty");
        fs::create_dir(&empty).unwrap();
        let foreign = dir.path().join("foreign");
        fs::create_dir(&foreign).unwrap();
        fs::write(foreign.join("keep.txt"), b"keep").unwrap();
        let entries = [
            known(&empty, KnownState::Pending, None),
            known(&foreign, KnownState::Pending, None),
            known(&dir.path().join("absent"), KnownState::Pending, None),
        ];
        let running = running();
        let mut inputs = inputs(dir.path(), &running);
        inputs.known = &entries;
        let before = snapshot(dir.path()).unwrap();
        let chosen = choose(&inputs);
        assert_eq!(chosen.folder, base(dir.path()));
        assert_eq!(chosen.by, StartedBy::Default);
        assert_eq!(
            chosen.forget,
            entries
                .iter()
                .map(|entry| entry.path.clone())
                .collect::<Vec<_>>()
        );
        assert_eq!(snapshot(dir.path()).unwrap(), before);
    }

    #[test]
    fn a_known_installation_on_a_missing_drive_is_chosen_and_retried() {
        let dir = tempfile::tempdir().unwrap();
        let missing = dir.path().join("absent-drive").join("game");
        let entries = [known(&missing, KnownState::Installed, Some(LATER))];
        let running = running();
        let mut inputs = inputs(dir.path(), &running);
        inputs.known = &entries;
        let chosen = choose(&inputs);
        assert_eq!(chosen.folder, missing);
        assert_eq!(chosen.by, StartedBy::List);
        assert!(chosen.forget.is_empty());
        let view = folder_view(
            &chosen.inspection,
            &FolderFacts {
                known: Some(KnownState::Installed),
                ..FolderFacts::default()
            },
            Purpose::Installation,
        );
        assert_eq!(view.mode, Mode::Invalid);
        assert_eq!(view.problem.unwrap().rule, "unreachable");
        assert_eq!(view.retry_after_ms, Some(MISSING_RETRY.as_millis() as u64));
        assert!(!missing.exists());
    }

    #[test]
    fn a_default_folder_holding_an_alpha_installation_leads_to_two() {
        let dir = tempfile::tempdir().unwrap();
        fs::create_dir_all(base(dir.path())).unwrap();
        make_alpha_markers(&base(dir.path()), &["installation.json"]).unwrap();
        let running = running();
        let chosen = choose(&inputs(dir.path(), &running));
        assert_eq!(chosen.folder, numbered(dir.path(), 2));
        assert_mode(&chosen, None, Mode::Install);
    }

    #[test]
    fn a_launcher_started_in_an_alpha_folder_opens_w1_never_w14() {
        let dir = tempfile::tempdir().unwrap();
        let alpha = dir.path().join("downloads");
        fs::create_dir(&alpha).unwrap();
        make_alpha_markers(&alpha, &["installation.json"]).unwrap();
        let running = running();
        let mut inputs = inputs(dir.path(), &running);
        inputs.own_folder = Some(&alpha);
        let chosen = choose(&inputs);
        assert_eq!(chosen.folder, base(dir.path()));
        assert_mode(&chosen, None, Mode::Install);
    }

    #[test]
    fn alpha_markers_win_over_launcher_state_at_every_implicit_priority() {
        let dir = tempfile::tempdir().unwrap();
        let own = dir.path().join("own");
        let listed = dir.path().join("listed");
        let default = base(dir.path());
        for folder in [&own, &listed, &default] {
            installed(folder);
            make_alpha_markers(folder, &["installation.json"]).unwrap();
        }
        let entries = [known(&listed, KnownState::Installed, Some(LATER))];
        let running = running();
        let mut inputs = inputs(dir.path(), &running);
        inputs.own_folder = Some(&own);
        inputs.known = &entries;
        let before = snapshot(dir.path()).unwrap();
        let chosen = choose(&inputs);
        assert_eq!(chosen.folder, numbered(dir.path(), 2));
        assert_eq!(chosen.by, StartedBy::Default);
        assert!(chosen.forget.is_empty());
        assert_mode(&chosen, None, Mode::Install);
        assert_eq!(snapshot(dir.path()).unwrap(), before);
    }

    #[test]
    fn the_default_folder_is_under_home_never_the_launcher_files_folder_or_temp() {
        let dir = tempfile::tempdir().unwrap();
        let home = dir.path().join("home");
        let own = dir.path().join("download");
        fs::create_dir(&own).unwrap();
        fs::write(own.join("launcher"), b"not a program").unwrap();
        let running = running();
        let mut inputs = inputs(&home, &running);
        inputs.own_folder = Some(&own);
        let chosen = choose(&inputs);
        assert_eq!(
            chosen.folder,
            home.join("Games").join("Gauntlet Dark Legacy")
        );
        assert_eq!(chosen.by, StartedBy::Default);
        assert!(!home.exists());
        assert_eq!(
            default_folder(&home, &|folder| InstallFolder::inspect(folder, &running)).unwrap(),
            chosen.folder
        );
    }

    #[test]
    fn default_keeps_its_installation_and_uses_the_first_free_alternative() {
        let dir = tempfile::tempdir().unwrap();
        let running = running();
        let inputs = inputs(dir.path(), &running);
        installed(&base(dir.path()));
        let chosen = choose(&inputs);
        assert_eq!(chosen.folder, base(dir.path()));
        assert_mode(&chosen, None, Mode::Launch);
        make_alpha_markers(&base(dir.path()), &["installation.json"]).unwrap();
        installed(&numbered(dir.path(), 2));
        fs::write(numbered(dir.path(), 3), b"not a folder").unwrap();
        fs::create_dir(numbered(dir.path(), 4)).unwrap();
        assert_eq!(choose(&inputs).folder, numbered(dir.path(), 4));
    }

    #[test]
    fn links_are_not_free_defaults_or_reasons_to_read_their_targets() {
        let dir = tempfile::tempdir().unwrap();
        let target = dir.path().join("target");
        installed(&target);
        let home = dir.path().join("home");
        fs::create_dir_all(home.join(GAMES_FOLDER)).unwrap();
        link_folder(&base(&home), &target).unwrap();
        let before = snapshot(&target).unwrap();
        let running = running();
        let mut inputs = inputs(&home, &running);
        inputs.own_folder = Some(&target);
        assert_eq!(choose(&inputs).folder, target);
        let linked = base(&home);
        inputs.own_folder = Some(&linked);
        assert_eq!(choose(&inputs).folder, numbered(&home, 2));
        inputs.directory = inputs.own_folder;
        let chosen = choose(&inputs);
        assert_eq!(chosen.inspection.state, FolderState::Links);
        assert_mode(&chosen, None, Mode::Invalid);
        assert_eq!(snapshot(&target).unwrap(), before);
    }

    #[test]
    fn the_numbered_search_reaches_99_and_refuses_when_every_name_is_taken() {
        let dir = tempfile::tempdir().unwrap();
        let running = running();
        let inputs = inputs(dir.path(), &running);
        let seed = InstallFolder::inspect(&base(dir.path()), &running);
        let calls = RefCell::new(Vec::new());
        let look = |folder: &Path| {
            calls.borrow_mut().push(folder.to_path_buf());
            let mut inspection = seed.clone();
            inspection.path = folder.to_str().unwrap().into();
            if folder != numbered(dir.path(), MAX_DEFAULT_NUMBER) {
                inspection.state = FolderState::AlphaInstall;
                inspection.alpha_markers.push("installation.json");
            }
            inspection
        };
        assert_eq!(
            choose_start(&inputs, &look).unwrap().folder,
            numbered(dir.path(), 99)
        );
        assert_eq!(calls.borrow().len(), MAX_DEFAULT_NUMBER as usize);
        calls.borrow_mut().clear();
        let full = |folder: &Path| {
            let mut inspection = look(folder);
            inspection.state = FolderState::AlphaInstall;
            inspection.alpha_markers = vec!["installation.json"];
            inspection
        };
        assert_eq!(
            default_folder(dir.path(), &full),
            Err(DefaultFolderUnavailable)
        );
        assert_eq!(calls.borrow().len(), MAX_DEFAULT_NUMBER as usize);
        assert_eq!(
            choose_start(&inputs, &full).unwrap_err(),
            DefaultFolderUnavailable
        );
        assert_eq!(DefaultFolderUnavailable.rule(), "defaultFoldersFull");
        assert!(DefaultFolderUnavailable.to_string().len() <= MOST_ERROR_BYTES);
    }

    #[test]
    fn every_receipt_or_journal_state_keeps_an_implicit_folder_discoverable() {
        let dir = tempfile::tempdir().unwrap();
        let running = running();
        let own = dir.path().join("own");
        let seed = InstallFolder::inspect(&own, &running);
        let states = [
            (FolderState::Absent, false),
            (FolderState::Empty, false),
            (FolderState::NotInstalled, false),
            (FolderState::AlphaInstall, false),
            (FolderState::Links, false),
            (FolderState::Unreadable, false),
            (FolderState::NotDirectory, false),
            (FolderState::Pending, true),
            (FolderState::Installed, true),
            (FolderState::ReceiptInvalid, true),
            (FolderState::OtherPlatform, true),
            (FolderState::GameMissing, true),
            (FolderState::NewerLauncher, true),
            (FolderState::JournalUnreadable, true),
        ];
        for (state, holds) in states {
            for journals in [false, true] {
                let mut inputs = inputs(dir.path(), &running);
                inputs.own_folder = Some(&own);
                let chosen = choose_start(&inputs, &|folder| {
                    let mut inspection = seed.clone();
                    inspection.path = folder.to_str().unwrap().into();
                    if folder == own {
                        inspection.state = state;
                        if journals {
                            inspection.journals.push("expansion-n64.json".into());
                        }
                    }
                    inspection
                })
                .unwrap();
                let expected = if (holds || journals) && state != FolderState::AlphaInstall {
                    StartedBy::OwnFolder
                } else {
                    StartedBy::Default
                };
                assert_eq!(chosen.by, expected, "{state:?}, journals: {journals}");
            }
        }
    }

    #[test]
    fn the_selected_default_keeps_the_inspection_that_chose_it() {
        let dir = tempfile::tempdir().unwrap();
        let running = running();
        let seen = RefCell::new(Vec::new());
        let chosen = choose_start(&inputs(dir.path(), &running), &|folder| {
            assert!(
                !seen.borrow().contains(&folder.to_path_buf()),
                "candidate read twice"
            );
            seen.borrow_mut().push(folder.to_path_buf());
            InstallFolder::inspect(folder, &running)
        })
        .unwrap();
        assert_eq!(chosen.inspection.state, FolderState::Absent);
        assert_eq!(*seen.borrow(), [chosen.folder]);
    }

    #[test]
    fn startup_reasons_use_the_wire_names() {
        for (by, name) in [
            (StartedBy::Directory, "directory"),
            (StartedBy::OwnFolder, "ownFolder"),
            (StartedBy::List, "list"),
            (StartedBy::Default, "default"),
        ] {
            assert_eq!(serde_json::to_value(by).unwrap(), name);
        }
    }

    /// Stages a synthetic installation for publication or cancellation's rollback. Recovery
    /// reads this journal without planning a destination against the machine's user settings.
    fn staged_install(destination: &Path, phase: InstallPhase) {
        fs::create_dir_all(destination.parent().unwrap()).unwrap();
        let platform = Platform::of_this_build().expect("tests run on a supported platform");
        let fixture = InstallFixture::write(
            destination,
            RuntimeFiles::standard(platform.as_str(), VERSION),
        )
        .unwrap();
        let state = destination.join(STATE_DIR);
        let staging = state.join(STAGING);
        fs::create_dir(&staging).unwrap();
        let mut roots: Vec<_> = fs::read_dir(destination)
            .unwrap()
            .map(|entry| entry.unwrap().file_name().into_string().unwrap())
            .filter(|name| name != STATE_DIR)
            .collect();
        roots.sort();
        for name in &roots {
            fs::rename(destination.join(name), staging.join(name)).unwrap();
        }
        fs::remove_file(state.join(RECEIPT_FILE)).unwrap();
        let journal = json!({
            "schema": JOURNAL_SCHEMA,
            "minLauncher": MIN_LAUNCHER,
            "phase": phase,
            "madeFolders": 1,
            "staging": STAGING,
            "roots": roots,
            "published": [],
            "receipt": fixture.receipt(),
        });
        fs::create_dir(state.join(JOURNAL_DIR)).unwrap();
        fs::write(
            state.join(JOURNAL_DIR).join(INSTALL_JOURNAL),
            serde_json::to_vec_pretty(&journal).unwrap(),
        )
        .unwrap();
        assert_eq!(
            InstallFolder::inspect(destination, &running()).state,
            FolderState::Pending
        );
    }

    /// Both test paths stop before a receipt. Refuse an unexpected commit before recovery
    /// could notify the shell, while retaining the real pending and forgotten records.
    struct BeforeReceipt<'a>(PrefsRecord<'a>);

    impl FolderRecord for BeforeReceipt<'_> {
        fn pending(&mut self, folder: &Path) -> io::Result<()> {
            self.0.pending(folder)
        }

        fn installed(&mut self, _: &Path) -> io::Result<()> {
            panic!("the test must stop before the receipt and shell notification");
        }

        fn forget(&mut self, folder: &Path) -> io::Result<()> {
            self.0.forget(folder)
        }
    }

    #[test]
    fn a_clean_cancel_leaves_nothing_so_the_folder_is_chosen_again() {
        let dir = tempfile::tempdir().unwrap();
        let home = dir.path().join("home");
        let destination = base(&home);
        let (store, note) = PrefsStore::open(&dir.path().join("config"), &running());
        assert!(note.is_none());
        let mut record = BeforeReceipt(PrefsRecord::new(&store, &SystemTime::now));
        record.pending(&destination).unwrap();
        staged_install(&destination, InstallPhase::RollingBack);
        // Complete cancellation's actual rollback, including its removal from preferences.
        let outcome = recover_install(
            &destination,
            &running(),
            &mut record,
            &Job {
                cancel: &Cancel::default(),
                progress: &NoProgress,
            },
        )
        .unwrap();
        assert_eq!(outcome, RecoveryOutcome::RolledBack { kept: Vec::new() });
        assert!(!destination.exists());
        assert!(store.read().installations.is_empty());
        let chosen = choose(&inputs(&home, &running()));
        assert_eq!(chosen.folder, destination);
        assert_eq!(chosen.by, StartedBy::Default);
        assert_mode(&chosen, None, Mode::Install);
    }

    #[cfg(feature = "test-hooks")]
    mod interrupted {
        use std::process::{Command, Stdio};
        use std::sync::Mutex;

        use gdl_fixtures::TestChild;
        use gdl_install::FAULT_VARIABLE;

        use super::*;

        /// Only one interrupted install child may run at a time.
        static ONE_CHILD: Mutex<()> = Mutex::new(());
        const CHILD_ROOT: &str = "GDL_STARTUP_INSTALL_CHILD";
        const CHILD_DESTINATION: &str = "GDL_STARTUP_INSTALL_DESTINATION";
        const CHILD_TEST: &str = "startup::tests::interrupted::install_child";
        const KILLED_EXIT_CODE: i32 = 71;
        #[cfg(windows)]
        const CREATE_NO_WINDOW: u32 = 0x0800_0000;

        #[test]
        fn install_child() {
            let Some(root) = std::env::var_os(CHILD_ROOT) else {
                return;
            };
            let root = PathBuf::from(root);
            let destination = PathBuf::from(std::env::var_os(CHILD_DESTINATION).unwrap());
            assert!(root.is_absolute() && destination.starts_with(&root));
            assert_eq!(std::env::var(FAULT_VARIABLE).unwrap(), "install.publish:1");
            let (store, note) = PrefsStore::open(&root.join("config"), &running());
            assert!(note.is_none());
            let mut record = BeforeReceipt(PrefsRecord::new(&store, &SystemTime::now));
            record.pending(&destination).unwrap();
            staged_install(&destination, InstallPhase::Publishing);
            let result = recover_install(
                &destination,
                &running(),
                &mut record,
                &Job {
                    cancel: &Cancel::default(),
                    progress: &NoProgress,
                },
            );
            panic!("the publication fault was not reached: {result:?}");
        }

        #[test]
        fn an_install_killed_before_its_receipt_opens_in_recover_mode_in_the_default_folder() {
            killed_install(true);
        }

        #[test]
        fn an_install_killed_before_its_receipt_opens_in_recover_mode_in_a_chosen_folder() {
            killed_install(false);
        }

        fn killed_install(default: bool) {
            let _one = ONE_CHILD
                .lock()
                .unwrap_or_else(std::sync::PoisonError::into_inner);
            let dir = tempfile::tempdir().unwrap();
            let home = dir.path().join("home");
            let destination = if default {
                base(&home)
            } else {
                dir.path().join("chosen")
            };
            let program = dir.path().join(if cfg!(windows) {
                "install-test.exe"
            } else {
                "install-test"
            });
            fs::copy(std::env::current_exe().unwrap(), &program).unwrap();
            let mut command = Command::new(&program);
            command
                .args(["--exact", CHILD_TEST, "--test-threads", "1", "--nocapture"])
                .current_dir(dir.path())
                .env(CHILD_ROOT, dir.path())
                .env(CHILD_DESTINATION, &destination)
                .env(FAULT_VARIABLE, "install.publish:1")
                .stdin(Stdio::null())
                .stdout(Stdio::piped())
                .stderr(Stdio::piped());
            #[cfg(windows)]
            {
                use std::os::windows::process::CommandExt;
                command.creation_flags(CREATE_NO_WINDOW);
            }
            let output = TestChild::spawn(&mut command)
                .unwrap()
                .wait_with_output()
                .unwrap();
            assert_eq!(
                output.status.code(),
                Some(KILLED_EXIT_CODE),
                "{}{}",
                String::from_utf8_lossy(&output.stdout),
                String::from_utf8_lossy(&output.stderr)
            );
            assert!(!destination.join(STATE_DIR).join(RECEIPT_FILE).exists());
            let state = destination.join(STATE_DIR);
            let journal: serde_json::Value = serde_json::from_slice(
                &fs::read(state.join(JOURNAL_DIR).join(INSTALL_JOURNAL)).unwrap(),
            )
            .unwrap();
            let roots = journal["roots"].as_array().unwrap();
            assert!(roots.len() > 1);
            let first = roots[0].as_str().unwrap();
            assert!(
                destination.join(first).exists(),
                "publication moved its first root"
            );
            assert!(!state.join(STAGING).join(first).exists());
            assert!(
                state
                    .join(STAGING)
                    .join(roots[1].as_str().unwrap())
                    .exists()
            );
            assert_eq!(
                journal["published"],
                json!([]),
                "the fault preceded its journal entry"
            );
            let running = running();
            let (store, note) = PrefsStore::open(&dir.path().join("config"), &running);
            assert!(note.is_none());
            let prefs = store.read();
            assert_eq!(prefs.installations.len(), 1);
            assert_eq!(prefs.installations[0].state, KnownState::Pending);
            let mut inputs = inputs(&home, &running);
            // The default must still find an interrupted install if the per-user list is lost.
            if !default {
                inputs.known = &prefs.installations;
            }
            let before = snapshot(&destination).unwrap();
            let chosen = choose(&inputs);
            assert_eq!(chosen.folder, destination);
            assert_eq!(
                chosen.by,
                if default {
                    StartedBy::Default
                } else {
                    StartedBy::List
                }
            );
            assert!(chosen.forget.is_empty());
            assert_eq!(chosen.inspection.state, FolderState::Pending);
            assert_mode(&chosen, Some(KnownState::Pending), Mode::Recover);
            assert_eq!(snapshot(&destination).unwrap(), before);
        }
    }
}
