//! The install folder: its receipt, payload policy, embedded sections, lock and probes; installing
//! the game and the fingerprints its disc's files are held to, updating it and the launcher, the
//! hand-over to the launcher copy an update put in place and starting that copy on its own, the
//! wait for a game that handed its start to the launcher, recovering interrupted work, the
//! expansions and where the game finds their maps, the disc icon, the launch settings the game
//! reads and launching; and the proxy the system's settings name.
//! Only its `platform` module may call the OS directly.
#![deny(unsafe_code)]

mod awake;
pub mod catalog;
mod compat;
#[cfg(all(test, windows))]
mod default_error_mode;
mod destination;
pub mod expansions;
mod faults;
mod folder;
#[cfg(test)]
mod full_disk;
mod handover;
mod hold;
mod host;
mod icon;
mod inspect;
mod install;
mod launch;
mod launch_settings;
mod payload;
#[allow(unsafe_code)]
mod platform;
mod probe;
mod receipt;
mod recover;
mod sections;
mod system_proxy;
#[cfg(test)]
mod test_platform;
mod update;
mod utc;
#[cfg(target_os = "linux")]
pub mod window_copy;

pub use awake::{KeepAwake, keep_awake};
pub use compat::{
    Access, JOURNAL_NAMES, JOURNAL_SCHEMA, MIN_LAUNCHER, Stamp, StampError, StateName, access,
    launcher_state_name, stamp_of,
};
pub use destination::{
    Blocker, ComponentAttributes, DestinationError, DestinationReport, KnownFolder, Warning,
    inspect_destination, judge_destination,
};
pub use expansions::save_folder;
#[cfg(feature = "test-hooks")]
pub use faults::{FAULT_VARIABLE, check_fault_variable};
pub use folder::{
    FolderError, InstallFolder, InstallLock, JOURNAL_DIR, LOCK_FILE, LockError, RECEIPT_FILE,
    STATE_DIR, alpha_markers, check_links,
};
#[cfg(feature = "test-hooks")]
pub use handover::with_handover_starter;
pub use handover::{
    AFTER_GAME_OPTION, AFTER_LAUNCHER_OPTION, AFTER_UPDATE_OPTION, ENDED_WAIT_LIMIT, Linger,
    PLAY_AFTER_UPDATE_OPTION, PREVIOUS_WAIT_LIMIT, Previous, RETIRED_DELETE_INTERVAL,
    RETIRED_DELETE_WINDOW, RetiredSweep, hand_over, hand_over_and_play,
    hand_over_installed_launcher, hand_over_needed, is_installed_copy, start_installed_launcher,
    sweep_retired, wait_for_previous, wait_game,
};
pub use hold::HOLD_POLL;
pub use host::{Unsupported, host_supported};
pub use icon::{
    DISC_ICON, ICON_SIZES, IconError, IconResources, icon_resources, refresh_shell_icon,
};
#[cfg(windows)]
pub use icon::{Personalised, personalise};
pub use inspect::{FolderState, INSPECTION_SCHEMA, Inspection, InstallationSummary, Relation};
pub use install::{
    CHECK_DISC, CHECK_GAME, CONFIG_FOLDER, COPY_DISC_FILES, COPY_LAUNCHER, Candidates, Changes,
    CopiedFile, DISC_FILES, DISC_FILES_SCHEMA, DiscFiles, DiscSummary, DiscTrust, DiscTrustError,
    FolderRecord, GAMECUBE_FINGERPRINTS_FORMAT, GAMECUBE_FINGERPRINTS_VERSION, GET_RUNTIME,
    INSTALL_JOURNAL, INSTALL_STAGING_PREFIX, InstallError, InstallFailure, InstallNotice,
    InstallPhase, InstallPlan, Installed, MAX_FINGERPRINT_SETS, PERSONALISE, PREPARE, PUBLISH,
    RECOVER_INSTALL, RecoveryError, RecoveryOutcome, RuntimeSummary, SAVES_FOLDER, SPACE_MARGIN,
    Unrecorded, install_game, install_names, plan_install, recover_install,
};
pub use launch::{
    GAME_LOG_PREFIX, GAME_LOG_SUFFIX, GAME_LOGS_KEPT, GameProcess, LOGS_DIR, LaunchError,
    LaunchOptions, STARTED_BY_LAUNCHER, is_game_log, launch,
};
pub use launch_settings::{
    AUTOMATIC_UPDATES_DEFAULT, LAUNCH_SETTINGS, LAUNCH_SETTINGS_SCHEMA, LaunchSettings,
    LaunchSettingsError, MAX_LAUNCH_SETTINGS_LEN, hands_off, read_launch_settings,
    set_automatic_updates,
};
pub use payload::{
    BUILD_INFO, BuildInfo, DATA_SUFFIX, DEFAULT_CONFIG, LIBRARY_SUFFIX, LICENCE_FOLDER,
    MAX_BUILD_INFO_LEN, MAX_PAYLOAD_BYTES, MAX_PAYLOAD_ENTRIES, MAX_VERSION_FILE_LEN,
    PORTABLE_FLAG, Payload, PayloadEntry, PayloadError, ROOT_FILES, ROOT_FOLDERS, VERSION_FILE,
};
pub use probe::{
    GAME_PROBE_LIMIT, GameStartError, GameUseError, MAX_PROBE_OUTPUT, VersionProbe,
    probe_game_version, probe_game_version_with, require_game_closed,
};
pub use receipt::{
    DiscIcon, GUNE5D, InstalledGame, InstalledLauncher, MAX_RECEIPT_LEN, RECEIPT_SCHEMA, Receipt,
    ReceiptError, installed_launcher_name,
};
pub use recover::{ExpansionRecovery, RecoverError, Recovered, UpdateRecovery, recover};
pub use sections::{
    MAX_SECTION_LEN, MAX_SECTION_NAME, MAX_TABLE_LEN, RUNTIME_SECTION, Section, SectionView,
    Sections, SectionsError, WINDOW_SECTION,
};
pub use system_proxy::internet_settings;
pub use update::{
    CHECK_INSTALLED, CLEANUP, DOWNLOAD, DOWNLOAD_PREFIX, FINISH_CLEANUP, FileChanges, PlanSource,
    Probed, RECOVER_UPDATE, RETIRED_LAUNCHER_PREFIX, RetiredCopy, STAGE, SWAP, SourceSummary,
    UPDATE_BACKUP, UPDATE_JOURNAL, UPDATE_STAGING_PREFIX, UpdateError, UpdateFailure, UpdateNotice,
    UpdateOutcome, UpdatePhase, UpdatePlan, UpdateRequest, UpdateSource, Updated, VERIFY_DOWNLOAD,
    installed_release, plan_update, update,
};
pub use utc::{is_utc_text, utc_text};
#[cfg(target_os = "linux")]
pub use window_copy::inherited_launcher_file;

pub const LAUNCHER_IDENTIFIER: &str = "io.github.sabishii-bit.gdl-launcher";
pub const WINDOW_BUNDLE_SECTION: &str = "window.zip";

/// The system's build number, such as 19045 for Windows 10 22H2, as the system itself gives it,
/// whatever manifest the program carries: `None` off Windows, or when the system does not say.
pub fn windows_build() -> Option<u32> {
    #[cfg(windows)]
    {
        Some(platform::windows_build()).filter(|&build| build != 0)
    }
    #[cfg(not(windows))]
    {
        None
    }
}

/// The key under which the game's stand-in records the error mode it started in: Windows alone
/// has one.
#[cfg(all(test, windows))]
const STAND_IN_ERROR_MODE: &str = "errorMode";

/// Held while children of this test program run that must not run beside one another: a job a kill
/// may end, an install's or an update's, and a hand-over test's children.
#[cfg(test)]
static ONE_TEST_CHILD: std::sync::Mutex<()> = std::sync::Mutex::new(());

/// Waits until no other test runs such children, whatever the last that ran them did, and holds the
/// others off until what it gives is dropped.
#[cfg(test)]
fn one_test_child() -> std::sync::MutexGuard<'static, ()> {
    ONE_TEST_CHILD
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner)
}

/// The folder the variable `variable` of this test program's environment names, as a test names
/// one to the child of this program it starts. Unset, it panics: such a child is always given its
/// folders.
#[cfg(test)]
fn given_folder(variable: &str) -> std::path::PathBuf {
    std::env::var_os(variable)
        .map(std::path::PathBuf::from)
        .unwrap_or_else(|| panic!("{variable} names no folder"))
}

#[cfg(test)]
mod tests {
    use super::windows_build;

    #[test]
    fn only_windows_tells_its_build() {
        // Windows tells the build the system itself gives, whatever manifest the test program
        // carries; any other system tells none.
        #[cfg(windows)]
        assert_eq!(windows_build(), Some(crate::platform::windows_build()));
        #[cfg(not(windows))]
        assert_eq!(windows_build(), None);
    }
}
