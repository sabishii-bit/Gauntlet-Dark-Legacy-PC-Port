//! The launcher's preferences and record of installations. Writes reread under a per-user lock;
//! a later launcher's file stays untouched and preferences can change for this run alone.

use std::io;
use std::path::{Path, PathBuf};
use std::sync::{Mutex, MutexGuard, PoisonError};
use std::time::{Duration, SystemTime};

use gdl_files::{FilesError, UserFolder};
use gdl_install::{FolderRecord, utc_text};
use gdl_release::{MIN_LAUNCHER, Version, stamp_allows};
use serde::{Deserialize, Serialize};
use serde_json::{Map, Value};

/// The preferences file, beside its lock in the per-user configuration folder.
pub const PREFS_FILE: &str = "prefs.json";
/// The lock serialising changes made by different launcher processes.
pub const PREFS_LOCK: &str = "prefs.lock";
/// The latest preferences schema this launcher writes.
pub const PREFS_SCHEMA: u64 = 1;
/// The most bytes a preferences file may hold, including cached release notes.
pub const MAX_PREFS_LEN: u64 = 1 << 20;
/// How long a change waits for another launcher to finish writing preferences.
pub const PREFS_LOCK_WAIT: Duration = Duration::from_secs(2);
/// The most installations kept; the least recently used installed one goes first, never pending.
pub const MAX_KNOWN_INSTALLATIONS: usize = 32;
/// The text sizes the window offers, as zoom factors.
pub const TEXT_SIZES: [f64; 5] = [1.0, 1.25, 1.5, 1.75, 2.0];
/// Whether the expansions show, on Install and in the ribbon, without an explicit preference or
/// switch.
pub const EXPANSIONS_SHOWN_DEFAULT: bool = true;

/// The prefix of a damaged preferences file kept for inspection.
const UNREADABLE_PREFIX: &str = "prefs-unreadable-";
/// The suffix of a damaged preferences file.
const UNREADABLE_SUFFIX: &str = ".json";
/// Date and time separators forbidden in the basic UTC spelling used for file names.
const LEFT_OUT_OF_NAMES: [char; 2] = ['-', ':'];

/// Preferences understood by this launcher, with unfamiliar fields retained on every rewrite.
#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Prefs {
    pub schema: u64,
    pub min_launcher: String,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub installations: Vec<KnownInstallation>,
    /// Kept as a value so that a later update check's form survives an unrelated change.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub update_check: Option<Value>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub show_expansions: Option<bool>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub text_size: Option<f64>,
    #[serde(flatten)]
    pub other: Map<String, Value>,
}

impl Default for Prefs {
    fn default() -> Self {
        Self {
            schema: PREFS_SCHEMA,
            min_launcher: MIN_LAUNCHER.into(),
            installations: Vec::new(),
            update_check: None,
            show_expansions: None,
            text_size: Some(TEXT_SIZES[0]),
            other: Map::new(),
        }
    }
}

impl Prefs {
    /// Whether the expansions are shown when no command-line switch overrides it.
    pub fn expansions_shown(&self) -> bool {
        self.show_expansions.unwrap_or(EXPANSIONS_SHOWN_DEFAULT)
    }

    /// Keeps the window's zoom within the sizes it offers, including for a damaged value.
    fn normalise_text_size(&mut self) {
        self.text_size = Some(
            self.text_size
                .filter(|size| TEXT_SIZES.contains(size))
                .unwrap_or(TEXT_SIZES[0]),
        );
    }
}

/// An installation remembered before work starts and marked installed once its receipt stands.
#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct KnownInstallation {
    pub path: String,
    pub state: KnownState,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub last_used: Option<String>,
    /// The update an automatic run last could not apply here, which the runs after it leave
    /// alone for a while.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub automatic_update_held: Option<HeldUpdate>,
    #[serde(flatten)]
    pub other: Map<String, Value>,
}

/// An update an automatic run could not apply, and when: the release's version as its own text,
/// since equal versions may be different builds, and the time as the launcher's state files write
/// one. A later launcher's fields in it are kept on every rewrite.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct HeldUpdate {
    pub version: String,
    pub at: String,
    #[serde(flatten)]
    pub other: Map<String, Value>,
}

impl HeldUpdate {
    /// A hold of the release `version`, made at `at`.
    pub fn new(version: &Version, at: SystemTime) -> HeldUpdate {
        HeldUpdate {
            version: version.to_string(),
            at: utc_text(at),
            other: Map::new(),
        }
    }
}

/// Whether the recorded install is still unfinished or has published its receipt.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub enum KnownState {
    Pending,
    Installed,
}

/// Whether a change was kept on disk or applies to this run alone.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Written {
    Yes,
    No,
}

/// Why a preference change could not be kept. A later launcher's file is read-only, not an error.
#[derive(Debug, thiserror::Error)]
pub enum PrefsError {
    #[error("The preferences lock is still held")]
    Busy,
    #[error(transparent)]
    Files(#[from] FilesError),
}

impl PrefsError {
    /// The refusal's stable machine name for reports and logs.
    pub fn rule(&self) -> &'static str {
        match self {
            Self::Busy => "prefsBusy",
            Self::Files(error) => error.rule(),
        }
    }
}

/// What opening the store found, for its caller to report once a log is available.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum PrefsNote {
    SetAside { aside: String },
    ReadOnly { schema: u64, min_launcher: String },
    NoFolder { detail: Box<str> },
}

/// The current run's snapshot and the last assessment of its backing file.
struct StoredPrefs {
    prefs: Prefs,
    available: bool,
    read_only: bool,
}

/// Preferences backed by one per-user folder. Each change rereads while holding the file lock;
/// the in-memory snapshot also keeps preferences applied to a read-only file for this run alone.
pub struct PrefsStore {
    config_dir: PathBuf,
    running: Version,
    stored: Mutex<StoredPrefs>,
}

impl PrefsStore {
    /// Opens preferences without failing startup. An inaccessible folder or file gives defaults
    /// and a note; a subsequent write still reports its refusal instead of silently succeeding.
    pub fn open(config_dir: &Path, running: &Version) -> (PrefsStore, Option<PrefsNote>) {
        Self::open_at(config_dir, running, SystemTime::now())
    }

    /// Opens with an explicit time so names of preserved files do not depend on a test's clock.
    fn open_at(
        config_dir: &Path,
        running: &Version,
        now: SystemTime,
    ) -> (PrefsStore, Option<PrefsNote>) {
        let opened = (|| {
            let folder = UserFolder::at(config_dir)?;
            match load(&folder, running)? {
                Some(loaded) => Ok(loaded),
                None => {
                    let _lock = folder
                        .lock(PREFS_LOCK, PREFS_LOCK_WAIT)?
                        .ok_or(PrefsError::Busy)?;
                    // Another launcher may have repaired or replaced the file while we waited.
                    load_or_repair(&folder, running, now)
                }
            }
        })();
        let (prefs, note, available) = match opened {
            Ok((prefs, note)) => (prefs, note, true),
            Err(error) => (
                Prefs::default(),
                Some(PrefsNote::NoFolder {
                    detail: error.to_string().into(),
                }),
                false,
            ),
        };
        let read_only = matches!(note, Some(PrefsNote::ReadOnly { .. }));
        (
            Self {
                config_dir: config_dir.to_path_buf(),
                running: running.clone(),
                stored: Mutex::new(StoredPrefs {
                    prefs,
                    available,
                    read_only,
                }),
            },
            note,
        )
    }

    /// The current run's snapshot. A successful change refreshes it from disk under the lock.
    pub fn read(&self) -> Prefs {
        self.stored().prefs.clone()
    }

    /// Reads, changes and writes under the lock. On a read-only store, keeps the change in this
    /// run's snapshot and answers `Written::No`, without writing or locking a file.
    pub fn update(&self, change: impl FnOnce(&mut Prefs)) -> Result<(Prefs, Written), PrefsError> {
        self.update_inner(
            |prefs| {
                change(prefs);
                Ok(())
            },
            true,
        )
    }

    /// Whether the last assessment found an available file this launcher may change.
    pub fn writable(&self) -> bool {
        let stored = self.stored();
        stored.available && !stored.read_only
    }

    /// Whether a file's stamp reserves its changes for another launcher.
    pub fn read_only(&self) -> bool {
        self.stored().read_only
    }

    /// A closure changes a copy, so a panic cannot leave half a preference change in the store.
    fn stored(&self) -> MutexGuard<'_, StoredPrefs> {
        self.stored.lock().unwrap_or_else(PoisonError::into_inner)
    }

    /// Installation records do nothing on a read-only store, even to its in-memory snapshot.
    fn update_inner(
        &self,
        change: impl FnOnce(&mut Prefs) -> Result<(), PrefsError>,
        keep_in_memory: bool,
    ) -> Result<(Prefs, Written), PrefsError> {
        let mut stored = self.stored();
        if stored.read_only {
            return change_read_only(&mut stored, change, keep_in_memory);
        }
        let folder = UserFolder::at(&self.config_dir)?;
        let _lock = folder
            .lock(PREFS_LOCK, PREFS_LOCK_WAIT)?
            .ok_or(PrefsError::Busy)?;
        let (mut prefs, note) = load_or_repair(&folder, &self.running, SystemTime::now())?;
        if matches!(note, Some(PrefsNote::ReadOnly { .. })) {
            stored.prefs = prefs;
            stored.available = true;
            stored.read_only = true;
            return change_read_only(&mut stored, change, keep_in_memory);
        }
        change(&mut prefs)?;
        prefs.normalise_text_size();
        bound_installations(&mut prefs, &folder.path().join(PREFS_FILE))?;
        folder.write_json(PREFS_FILE, &prefs, MAX_PREFS_LEN)?;
        stored.prefs = prefs.clone();
        stored.available = true;
        Ok((prefs, Written::Yes))
    }
}

/// Applies a run-only preference change, or leaves installation records as read.
fn change_read_only(
    stored: &mut StoredPrefs,
    change: impl FnOnce(&mut Prefs) -> Result<(), PrefsError>,
    keep_in_memory: bool,
) -> Result<(Prefs, Written), PrefsError> {
    let mut prefs = stored.prefs.clone();
    if keep_in_memory {
        change(&mut prefs)?;
        prefs.normalise_text_size();
        stored.prefs = prefs.clone();
    }
    Ok((prefs, Written::No))
}

/// Reads an object, returning `None` only for damaged contents that can be preserved aside.
fn load(
    folder: &UserFolder,
    running: &Version,
) -> Result<Option<(Prefs, Option<PrefsNote>)>, PrefsError> {
    let value = match folder.read_value(PREFS_FILE, MAX_PREFS_LEN) {
        Ok(None) => return Ok(Some((Prefs::default(), None))),
        Ok(Some(value)) => value,
        Err(FilesError::Json { .. }) => return Ok(None),
        Err(error) => return Err(error.into()),
    };
    let Value::Object(mut object) = value else {
        return Ok(None);
    };
    let schema = object.get("schema").and_then(Value::as_u64);
    let min_text = object.get("minLauncher").and_then(Value::as_str);
    let min = min_text.and_then(|text| Version::parse(text).ok());
    // A future stamp wins over unfamiliar field shapes: such a file is never set aside.
    let read_only = match (schema, min.as_ref()) {
        (Some(schema), Some(min)) => !stamp_allows(schema, min, PREFS_SCHEMA, running),
        _ => {
            schema.is_some_and(|schema| schema != PREFS_SCHEMA)
                || min.as_ref().is_some_and(|min| min > running)
                || (schema.is_some() && min_text.is_some())
        }
    };
    if read_only {
        let schema = schema.unwrap_or(0);
        let min_launcher = min_text.unwrap_or_default().to_owned();
        let mut prefs = read_known_fields(&mut object);
        prefs.schema = schema;
        prefs.min_launcher = min_launcher.clone();
        prefs.normalise_text_size();
        return Ok(Some((
            prefs,
            Some(PrefsNote::ReadOnly {
                schema,
                min_launcher,
            }),
        )));
    }
    if schema.is_none() || min.is_none() {
        return Ok(None);
    }
    // A nonnumeric text size is as unusable as a number between the offered sizes.
    if object.get("textSize").is_some_and(|size| !size.is_number()) {
        object.insert("textSize".into(), Value::from(TEXT_SIZES[0]));
    }
    let Ok(mut prefs) = serde_json::from_value::<Prefs>(Value::Object(object)) else {
        return Ok(None);
    };
    prefs.normalise_text_size();
    Ok(Some((prefs, None)))
}

/// Extracts only understood fields from a later file; its original bytes stay on disk.
fn read_known_fields(object: &mut Map<String, Value>) -> Prefs {
    let mut prefs = Prefs::default();
    if let Some(Value::Array(entries)) = object.remove("installations") {
        prefs.installations = entries
            .into_iter()
            .filter_map(|entry| serde_json::from_value(entry).ok())
            .collect();
    }
    prefs.update_check = object.remove("updateCheck");
    prefs.show_expansions = object.remove("showExpansions").and_then(|v| v.as_bool());
    prefs.text_size = object.remove("textSize").and_then(|v| v.as_f64());
    object.remove("schema");
    object.remove("minLauncher");
    prefs.other = std::mem::take(object);
    prefs
}

/// Reads again under the caller's lock, preserving a damaged file before beginning a new one.
fn load_or_repair(
    folder: &UserFolder,
    running: &Version,
    now: SystemTime,
) -> Result<(Prefs, Option<PrefsNote>), PrefsError> {
    if let Some(loaded) = load(folder, running)? {
        return Ok(loaded);
    }
    let aside = set_aside(folder, now)?;
    let prefs = Prefs::default();
    folder.write_json(PREFS_FILE, &prefs, MAX_PREFS_LEN)?;
    Ok((prefs, Some(PrefsNote::SetAside { aside })))
}

/// Names preserved bytes with basic UTC and a collision suffix, never replacing an older copy.
fn set_aside(folder: &UserFolder, now: SystemTime) -> Result<String, PrefsError> {
    let stamp = utc_text(now).replace(LEFT_OUT_OF_NAMES, "");
    for count in 0..=u32::MAX {
        let suffix = if count == 0 {
            String::new()
        } else {
            format!("-{count}")
        };
        let aside = format!("{UNREADABLE_PREFIX}{stamp}{suffix}{UNREADABLE_SUFFIX}");
        match folder.rename_aside(PREFS_FILE, &aside) {
            Ok(()) => return Ok(aside),
            Err(FilesError::Io { source, .. }) if source.kind() == io::ErrorKind::AlreadyExists => {
            }
            Err(error) => return Err(error.into()),
        }
    }
    Err(FilesError::Io {
        path: folder.path().join(PREFS_FILE),
        source: io::Error::new(
            io::ErrorKind::AlreadyExists,
            "no unused preferences backup name",
        ),
    }
    .into())
}

/// Drops only completed installations, in least-recently-used order. Pending work must remain
/// discoverable after a crash; a full list of pending work refuses another record instead.
fn bound_installations(prefs: &mut Prefs, path: &Path) -> Result<(), PrefsError> {
    while prefs.installations.len() > MAX_KNOWN_INSTALLATIONS {
        let oldest = prefs
            .installations
            .iter()
            .enumerate()
            .filter(|(_, entry)| entry.state == KnownState::Installed)
            .min_by(|(_, a), (_, b)| a.last_used.cmp(&b.last_used))
            .map(|(index, _)| index);
        let Some(index) = oldest else {
            return Err(FilesError::Io {
                path: path.to_path_buf(),
                source: io::Error::new(
                    io::ErrorKind::InvalidData,
                    "the installation record is full of pending installs",
                ),
            }
            .into());
        };
        prefs.installations.remove(index);
    }
    Ok(())
}

/// The install job's record of destinations over the per-user preferences and an explicit clock.
pub struct PrefsRecord<'a> {
    store: &'a PrefsStore,
    clock: &'a dyn Fn() -> SystemTime,
}

impl<'a> PrefsRecord<'a> {
    /// Records through `store`, using `clock` for the completed installation's last-use time.
    pub fn new(store: &'a PrefsStore, clock: &'a dyn Fn() -> SystemTime) -> Self {
        Self { store, clock }
    }

    /// Updates an existing entry in place so its unknown fields survive a state transition.
    fn record(&self, destination: &Path, state: KnownState) -> io::Result<()> {
        self.store
            .update_inner(
                |prefs| {
                    let path = recorded_path(destination)?;
                    let last_used =
                        (state == KnownState::Installed).then(|| utc_text((self.clock)()));
                    if let Some(entry) = prefs
                        .installations
                        .iter_mut()
                        .find(|entry| entry.path == path)
                    {
                        entry.state = state;
                        if last_used.is_some() {
                            entry.last_used = last_used;
                        }
                    } else {
                        prefs.installations.push(KnownInstallation {
                            path,
                            state,
                            last_used,
                            automatic_update_held: None,
                            other: Map::new(),
                        });
                    }
                    Ok(())
                },
                false,
            )
            .map(|_| ())
            .map_err(record_failure)
    }
}

impl FolderRecord for PrefsRecord<'_> {
    fn pending(&mut self, destination: &Path) -> io::Result<()> {
        self.record(destination, KnownState::Pending)
    }

    fn installed(&mut self, destination: &Path) -> io::Result<()> {
        self.record(destination, KnownState::Installed)
    }

    fn forget(&mut self, destination: &Path) -> io::Result<()> {
        self.store
            .update_inner(
                |prefs| {
                    let path = recorded_path(destination)?;
                    prefs.installations.retain(|entry| entry.path != path);
                    Ok(())
                },
                false,
            )
            .map(|_| ())
            .map_err(record_failure)
    }
}

/// A remembered path is used again as a path, so replacing unrepresentable characters would
/// point at a different installation or merge two records. Its verbatim prefix also stays:
/// Windows can interpret trailing dots and spaces differently without it.
fn recorded_path(path: &Path) -> Result<String, PrefsError> {
    path.to_str().map(str::to_owned).ok_or_else(|| {
        FilesError::Io {
            path: path.to_path_buf(),
            source: io::Error::new(
                io::ErrorKind::InvalidInput,
                "the installation path is not Unicode",
            ),
        }
        .into()
    })
}

/// Keeps an operating-system refusal's kind when returning through the install job's record.
fn record_failure(error: PrefsError) -> io::Error {
    let kind = match &error {
        PrefsError::Files(FilesError::Io { source, .. }) => source.kind(),
        _ => io::ErrorKind::Other,
    };
    io::Error::new(kind, error)
}

#[cfg(test)]
mod tests {
    use std::error::Error;
    use std::fs;
    use std::panic::{AssertUnwindSafe, catch_unwind};
    use std::sync::Barrier;
    use std::thread;
    use std::time::{Instant, UNIX_EPOCH};

    use gdl_fixtures::{
        folder_names, hold_closed, holds_bind, link_folder, symlink_file_where_allowed,
    };
    use serde_json::json;

    use super::*;
    use crate::headless::shown;

    /// A fixed instant whose basic UTC spelling is valid in a file name on both systems.
    const NOW: u64 = 1_796_225_445;
    /// The same instant as preferences record it.
    const NOW_TEXT: &str = "2026-12-02T15:30:45Z";
    /// The file name at that instant, before any collision suffix.
    const ASIDE: &str = "prefs-unreadable-20261202T153045Z.json";
    /// Repeated interleaved writes, enough to expose a stale read without prolonging a check.
    const WRITES_PER_STORE: u64 = 12;
    /// The most bytes a refusal may take when returned by value.
    const MOST_ERROR_BYTES: usize = 128;

    fn now() -> SystemTime {
        UNIX_EPOCH + Duration::from_secs(NOW)
    }

    fn version() -> Version {
        Version::parse(MIN_LAUNCHER).unwrap()
    }

    fn open(path: &Path) -> PrefsStore {
        let (store, note) = PrefsStore::open_at(path, &version(), now());
        assert_eq!(note, None);
        store
    }

    fn write(path: &Path, value: &Value) -> Vec<u8> {
        let bytes = serde_json::to_vec_pretty(value).unwrap();
        fs::write(path.join(PREFS_FILE), &bytes).unwrap();
        bytes
    }

    fn saved(path: &Path) -> Value {
        serde_json::from_slice(&fs::read(path.join(PREFS_FILE)).unwrap()).unwrap()
    }

    fn future() -> Value {
        json!({"schema": 2, "minLauncher": MIN_LAUNCHER, "textSize": 1.25,
            "installations": [{"path": "kept", "state": "installed", "future": [1, 2]}],
            "later": {"kept": true}})
    }

    fn entry(path: String, state: KnownState, last_used: Option<String>) -> KnownInstallation {
        KnownInstallation {
            path,
            state,
            last_used,
            automatic_update_held: None,
            other: Map::new(),
        }
    }

    #[test]
    fn a_missing_file_gives_defaults() {
        let dir = tempfile::tempdir().unwrap();
        let config = dir.path().join("config");
        let store = open(&config);
        assert!(store.writable());
        assert!(!store.read_only());
        assert_eq!(store.read(), Prefs::default());
        assert_eq!(store.read().schema, PREFS_SCHEMA);
        assert_eq!(store.read().min_launcher, MIN_LAUNCHER);
        assert!(folder_names(&config).unwrap().is_empty());
        let (prefs, written) = store.update(|prefs| prefs.text_size = Some(1.25)).unwrap();
        assert_eq!(written, Written::Yes);
        assert_eq!(prefs, open(&config).read());
        assert_eq!(saved(&config)["textSize"], 1.25);
        assert_eq!(folder_names(&config).unwrap(), [PREFS_FILE, PREFS_LOCK]);
    }

    #[test]
    fn unknown_keys_survive_every_rewrite() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("game");
        let initial = json!({
            "schema": 1, "minLauncher": MIN_LAUNCHER, "theme": {"later": [null, true, 42]},
            "installations": [{"path": shown(&path), "state": "pending", "extra": {"nested": "kept"}}],
            "updateCheck": {"schema": 97, "answer": {"later": ["notes", 7]}}
        });
        write(dir.path(), &initial);
        let store = open(dir.path());
        let mut record = PrefsRecord::new(&store, &now);
        record.pending(&path).unwrap();
        record.installed(&path).unwrap();
        store
            .update(|prefs| prefs.show_expansions = Some(true))
            .unwrap();
        let kept = saved(dir.path());
        assert_eq!(kept["theme"], initial["theme"]);
        assert_eq!(
            kept["installations"][0]["extra"],
            initial["installations"][0]["extra"]
        );
        assert_eq!(kept["updateCheck"], initial["updateCheck"]);
        assert_eq!(kept["installations"][0]["state"], "installed");
        assert_eq!(kept["installations"][0]["lastUsed"], NOW_TEXT);
        record.forget(&path).unwrap();
        let kept = saved(dir.path());
        assert_eq!(kept["theme"], initial["theme"]);
        assert_eq!(kept["updateCheck"], initial["updateCheck"]);
    }

    #[test]
    fn a_held_update_round_trips_and_an_older_shape_keeps_it() {
        let dir = tempfile::tempdir().unwrap();
        let store = open(dir.path());
        let path = dir.path().join("game");
        let held = HeldUpdate::new(&Version::parse("1.0.1").unwrap(), now());
        assert_eq!(
            (held.version.as_str(), held.at.as_str()),
            ("1.0.1", NOW_TEXT)
        );
        store
            .update(|prefs| {
                prefs.installations.push(KnownInstallation {
                    automatic_update_held: Some(held.clone()),
                    ..entry(shown(&path), KnownState::Installed, None)
                });
                prefs
                    .installations
                    .push(entry("other".into(), KnownState::Installed, None));
            })
            .unwrap();
        let kept = saved(dir.path());
        assert_eq!(
            kept["installations"][0]["automaticUpdateHeld"],
            json!({"version": "1.0.1", "at": NOW_TEXT})
        );
        assert!(
            kept["installations"][1]
                .get("automaticUpdateHeld")
                .is_none()
        );
        assert_eq!(open(dir.path()).read(), store.read());

        // The install's record of the folder changes its state and keeps the hold.
        let mut record = PrefsRecord::new(&store, &now);
        record.pending(&path).unwrap();
        record.installed(&path).unwrap();
        let reopened = open(dir.path()).read();
        assert_eq!(reopened.installations[0].state, KnownState::Installed);
        assert_eq!(reopened.installations[0].automatic_update_held, Some(held));

        // A launcher from before holds keeps the key among the entry's other fields, and writes
        // it back as it found it.
        #[derive(Serialize, Deserialize)]
        #[serde(rename_all = "camelCase")]
        struct OlderShape {
            path: String,
            state: KnownState,
            #[serde(default, skip_serializing_if = "Option::is_none")]
            last_used: Option<String>,
            #[serde(flatten)]
            other: Map<String, Value>,
        }
        let written = saved(dir.path())["installations"][0].clone();
        let older: OlderShape = serde_json::from_value(written.clone()).unwrap();
        assert_eq!(
            older.other["automaticUpdateHeld"],
            written["automaticUpdateHeld"]
        );
        assert_eq!(serde_json::to_value(&older).unwrap(), written);

        // An older launcher's entry holds nothing and gains no hold when written back; a later
        // launcher's fields inside a hold survive a rewrite.
        let later = json!({"version": "1.0.1", "at": NOW_TEXT, "reason": {"later": [1, 2]}});
        write(
            dir.path(),
            &json!({"schema": 1, "minLauncher": MIN_LAUNCHER, "installations": [
                {"path": "older", "state": "installed"},
                {"path": "later", "state": "installed", "automaticUpdateHeld": later}]}),
        );
        let store = open(dir.path());
        let installations = store.read().installations;
        assert_eq!(installations[0].automatic_update_held, None);
        assert_eq!(
            installations[1]
                .automatic_update_held
                .as_ref()
                .unwrap()
                .other["reason"],
            json!({"later": [1, 2]})
        );
        store.update(|prefs| prefs.text_size = Some(1.5)).unwrap();
        let kept = saved(dir.path());
        assert!(
            kept["installations"][0]
                .get("automaticUpdateHeld")
                .is_none()
        );
        assert_eq!(kept["installations"][1]["automaticUpdateHeld"], later);
    }

    #[test]
    fn a_later_schema_is_read_and_never_written() {
        let dir = tempfile::tempdir().unwrap();
        let bytes = write(dir.path(), &future());
        let (store, note) = PrefsStore::open(dir.path(), &version());
        assert_eq!(
            note,
            Some(PrefsNote::ReadOnly {
                schema: 2,
                min_launcher: MIN_LAUNCHER.into()
            })
        );
        assert!(store.read_only());
        assert!(!store.writable());
        assert_eq!(store.read().text_size, Some(1.25));
        assert_eq!(store.read().installations[0].path, "kept");
        assert_eq!(fs::read(dir.path().join(PREFS_FILE)).unwrap(), bytes);
        assert_eq!(folder_names(dir.path()).unwrap(), [PREFS_FILE]);
    }

    #[test]
    fn a_later_minimum_and_an_unknown_stamp_are_read_only() {
        for (schema, min) in [(1, "1.0.1"), (0, MIN_LAUNCHER), (1, "unrecognised")] {
            let dir = tempfile::tempdir().unwrap();
            let bytes = write(
                dir.path(),
                &json!({"schema": schema, "minLauncher": min, "textSize": 1.5}),
            );
            let (store, note) = PrefsStore::open(dir.path(), &version());
            assert_eq!(
                note,
                Some(PrefsNote::ReadOnly {
                    schema,
                    min_launcher: min.into()
                })
            );
            assert_eq!(
                store.update(|prefs| prefs.text_size = Some(2.0)).unwrap().1,
                Written::No
            );
            assert_eq!(fs::read(dir.path().join(PREFS_FILE)).unwrap(), bytes);
        }
        let dir = tempfile::tempdir().unwrap();
        write(
            dir.path(),
            &json!({"schema": 1, "minLauncher": "1.0.0-beta+build.7"}),
        );
        assert!(open(dir.path()).writable());
    }

    #[test]
    fn future_field_shapes_never_make_a_later_file_damaged() {
        for (schema, min) in [(2, MIN_LAUNCHER), (1, "1.0.1")] {
            let dir = tempfile::tempdir().unwrap();
            let bytes = write(
                dir.path(),
                &json!({"schema": schema, "minLauncher": min,
                "installations": [{"path": "future", "state": "retired"},
                    {"path": "known", "state": "installed", "unknown": true}],
                "showExpansions": {"future": true}, "textSize": [1, 2], "unknown": [42]}),
            );
            let (store, note) = PrefsStore::open(dir.path(), &version());
            assert!(matches!(note, Some(PrefsNote::ReadOnly { .. })));
            assert_eq!(store.read().installations.len(), 1);
            assert_eq!(store.read().installations[0].path, "known");
            assert_eq!(store.read().text_size, Some(1.0));
            assert_eq!(store.read().other["unknown"], json!([42]));
            store.update(|prefs| prefs.text_size = Some(1.5)).unwrap();
            assert_eq!(fs::read(dir.path().join(PREFS_FILE)).unwrap(), bytes);
            assert_eq!(folder_names(dir.path()).unwrap(), [PREFS_FILE]);
        }
    }

    #[test]
    fn a_change_to_a_read_only_store_answers_and_writes_nothing() {
        let dir = tempfile::tempdir().unwrap();
        let bytes = write(dir.path(), &future());
        let (store, _) = PrefsStore::open(dir.path(), &version());
        let (prefs, written) = store.update(|prefs| prefs.text_size = Some(2.0)).unwrap();
        assert_eq!(written, Written::No);
        assert_eq!(prefs.text_size, Some(2.0));
        assert_eq!(store.read(), prefs);
        let (prefs, written) = store
            .update(|prefs| prefs.show_expansions = Some(true))
            .unwrap();
        assert_eq!(written, Written::No);
        assert_eq!(prefs.text_size, Some(2.0));
        assert!(prefs.expansions_shown());
        assert_eq!(fs::read(dir.path().join(PREFS_FILE)).unwrap(), bytes);
        assert_eq!(folder_names(dir.path()).unwrap(), [PREFS_FILE]);
    }

    #[test]
    fn a_newer_file_appearing_after_open_is_not_overwritten() {
        let dir = tempfile::tempdir().unwrap();
        let store = open(dir.path());
        let bytes = write(dir.path(), &future());
        let (prefs, written) = store.update(|prefs| prefs.text_size = Some(2.0)).unwrap();
        assert_eq!(written, Written::No);
        assert!(store.read_only());
        assert!(!store.writable());
        assert_eq!(prefs.installations[0].path, "kept");
        assert_eq!(fs::read(dir.path().join(PREFS_FILE)).unwrap(), bytes);
    }

    #[test]
    fn a_damaged_file_is_set_aside_once() {
        for bytes in [
            b"{".as_slice(),
            b"[]",
            b"null",
            b"42",
            b"{}",
            br#"{"schema":1,"minLauncher":"1.0.0-beta","installations":false}"#,
        ] {
            let dir = tempfile::tempdir().unwrap();
            fs::write(dir.path().join(PREFS_FILE), bytes).unwrap();
            let (store, note) = PrefsStore::open_at(dir.path(), &version(), now());
            assert_eq!(
                note,
                Some(PrefsNote::SetAside {
                    aside: ASIDE.into()
                })
            );
            assert_eq!(fs::read(dir.path().join(ASIDE)).unwrap(), bytes);
            assert_eq!(store.read(), Prefs::default());
            assert!(store.writable());
            assert_eq!(open(dir.path()).read(), Prefs::default());
            store.update(|prefs| prefs.text_size = Some(1.5)).unwrap();
            assert_eq!(
                folder_names(dir.path()).unwrap(),
                [ASIDE, PREFS_FILE, PREFS_LOCK]
            );
            assert_eq!(fs::read(dir.path().join(ASIDE)).unwrap(), bytes);
        }
    }

    #[test]
    fn aside_names_are_filename_safe_and_never_overwrite_a_collision() {
        let dir = tempfile::tempdir().unwrap();
        fs::write(dir.path().join(ASIDE), b"first").unwrap();
        fs::write(dir.path().join(PREFS_FILE), b"broken").unwrap();
        let expected = "prefs-unreadable-20261202T153045Z-1.json";
        let (_, note) = PrefsStore::open_at(dir.path(), &version(), now());
        assert_eq!(
            note,
            Some(PrefsNote::SetAside {
                aside: expected.into()
            })
        );
        assert_eq!(fs::read(dir.path().join(ASIDE)).unwrap(), b"first");
        assert_eq!(fs::read(dir.path().join(expected)).unwrap(), b"broken");
        assert!(!expected.contains(':'));
    }

    #[test]
    fn two_opens_set_a_damaged_file_aside_only_once() {
        let dir = tempfile::tempdir().unwrap();
        fs::write(dir.path().join(PREFS_FILE), b"broken").unwrap();
        let barrier = Barrier::new(2);
        thread::scope(|scope| {
            let one = scope.spawn(|| {
                barrier.wait();
                PrefsStore::open_at(dir.path(), &version(), now())
            });
            barrier.wait();
            let (two, second) = PrefsStore::open_at(dir.path(), &version(), now());
            let (one, first) = one.join().unwrap();
            let notes: Vec<_> = [first, second].into_iter().flatten().collect();
            assert_eq!(
                notes,
                [PrefsNote::SetAside {
                    aside: ASIDE.into()
                }]
            );
            assert_eq!(one.read(), two.read());
        });
        assert_eq!(fs::read(dir.path().join(ASIDE)).unwrap(), b"broken");
        assert_eq!(
            folder_names(dir.path()).unwrap(),
            [ASIDE, PREFS_FILE, PREFS_LOCK]
        );
    }

    #[test]
    fn pending_then_installed_then_forget() {
        let dir = tempfile::tempdir().unwrap();
        let store = open(dir.path());
        let path = dir.path().join("uncreated-game");
        let mut record = PrefsRecord::new(&store, &now);
        record.pending(&path).unwrap();
        assert_eq!(
            store.read().installations,
            [entry(shown(&path), KnownState::Pending, None)]
        );
        assert_eq!(open(dir.path()).read(), store.read());
        record.pending(&path).unwrap();
        assert_eq!(store.read().installations.len(), 1);
        record.installed(&path).unwrap();
        assert_eq!(
            store.read().installations,
            [entry(
                shown(&path),
                KnownState::Installed,
                Some(NOW_TEXT.into())
            )]
        );
        assert_eq!(open(dir.path()).read(), store.read());
        record.forget(&path).unwrap();
        record.forget(&path).unwrap();
        assert!(open(dir.path()).read().installations.is_empty());
        assert!(!path.exists());
    }

    #[test]
    fn a_recorded_path_must_round_trip_without_replacement_characters() {
        let dir = tempfile::tempdir().unwrap();
        let store = open(dir.path());
        let mut record = PrefsRecord::new(&store, &now);
        let display_path = dir.path().join("game-\u{fffd}");
        record.pending(&display_path).unwrap();
        let bytes = fs::read(dir.path().join(PREFS_FILE)).unwrap();
        let invalid = {
            #[cfg(unix)]
            {
                use std::os::unix::ffi::OsStringExt;
                std::ffi::OsString::from_vec(b"game-\xff".to_vec())
            }
            #[cfg(windows)]
            {
                use std::os::windows::ffi::OsStringExt;
                std::ffi::OsString::from_wide(&[
                    b'g' as u16,
                    b'a' as u16,
                    b'm' as u16,
                    b'e' as u16,
                    b'-' as u16,
                    0xd800,
                ])
            }
        };
        let path = dir.path().join(invalid);
        for error in [
            record.pending(&path).unwrap_err(),
            record.installed(&path).unwrap_err(),
            record.forget(&path).unwrap_err(),
        ] {
            assert_eq!(error.kind(), io::ErrorKind::InvalidInput);
        }
        assert_eq!(fs::read(dir.path().join(PREFS_FILE)).unwrap(), bytes);
        assert_eq!(store.read().installations[0].path, shown(&display_path));

        let bytes = write(dir.path(), &future());
        let opened_read_only = PrefsStore::open(dir.path(), &version()).0;
        let unused_clock = || panic!("an unrecorded installation must not need a clock");
        for store in [&store, &opened_read_only] {
            let mut record = PrefsRecord::new(store, &unused_clock);
            record.pending(&path).unwrap();
            record.installed(&path).unwrap();
            record.forget(&path).unwrap();
            assert!(store.read_only());
            assert_eq!(store.read().installations[0].path, "kept");
            assert_eq!(fs::read(dir.path().join(PREFS_FILE)).unwrap(), bytes);
        }
    }

    #[test]
    fn a_newer_file_records_nothing_and_lets_the_install_go() {
        for replaced_after_open in [false, true] {
            let dir = tempfile::tempdir().unwrap();
            let store = if replaced_after_open {
                open(dir.path())
            } else {
                write(dir.path(), &future());
                PrefsStore::open(dir.path(), &version()).0
            };
            let bytes = write(dir.path(), &future());
            let mut record = PrefsRecord::new(&store, &now);
            let path = dir.path().join("game");
            record.pending(&path).unwrap();
            record.installed(&path).unwrap();
            record.forget(&path).unwrap();
            assert_eq!(store.read().installations.len(), 1);
            assert_eq!(store.read().installations[0].path, "kept");
            assert_eq!(fs::read(dir.path().join(PREFS_FILE)).unwrap(), bytes);
        }
    }

    #[cfg(windows)]
    #[test]
    fn recorded_verbatim_paths_keep_their_exact_meaning() {
        let dir = tempfile::tempdir().unwrap();
        let store = open(dir.path());
        let mut record = PrefsRecord::new(&store, &now);
        let root = fs::canonicalize(dir.path()).unwrap();
        assert!(root.to_str().unwrap().starts_with(r"\\?\"));
        for name in ["game.", "game "] {
            let verbatim = root.join(name);
            let plain = gdl_files::strip_verbatim(&verbatim);
            assert_ne!(verbatim, plain);
            record.pending(&verbatim).unwrap();
            record.pending(&plain).unwrap();
            record.installed(&verbatim).unwrap();
            let prefs = open(dir.path()).read();
            assert!(prefs.installations.iter().any(|entry| {
                Path::new(&entry.path) == verbatim && entry.state == KnownState::Installed
            }));
            assert!(prefs.installations.iter().any(|entry| {
                Path::new(&entry.path) == plain && entry.state == KnownState::Pending
            }));
            record.forget(&verbatim).unwrap();
            assert_eq!(open(dir.path()).read().installations.len(), 1);
            record.forget(&plain).unwrap();
            assert!(open(dir.path()).read().installations.is_empty());
        }
    }

    #[test]
    fn the_list_keeps_at_most_32_and_never_drops_a_pending_entry() {
        let dir = tempfile::tempdir().unwrap();
        let store = open(dir.path());
        store
            .update(|prefs| {
                prefs
                    .installations
                    .push(entry("pending".into(), KnownState::Pending, None));
                for i in 0..MAX_KNOWN_INSTALLATIONS {
                    prefs.installations.push(entry(
                        format!("game-{i}"),
                        KnownState::Installed,
                        Some(utc_text(now() + Duration::from_secs(i as u64))),
                    ));
                }
            })
            .unwrap();
        let prefs = store.read();
        assert_eq!(prefs.installations.len(), MAX_KNOWN_INSTALLATIONS);
        assert!(
            prefs
                .installations
                .iter()
                .any(|entry| entry.path == "pending")
        );
        assert!(
            !prefs
                .installations
                .iter()
                .any(|entry| entry.path == "game-0")
        );
        assert!(
            prefs
                .installations
                .iter()
                .any(|entry| entry.path == "game-1")
        );
        let new = dir.path().join("new");
        PrefsRecord::new(&store, &now).pending(&new).unwrap();
        assert!(
            !store
                .read()
                .installations
                .iter()
                .any(|entry| entry.path == "game-1")
        );
        assert_eq!(open(dir.path()).read(), store.read());
    }

    #[test]
    fn a_list_full_of_pending_work_refuses_another_install() {
        let dir = tempfile::tempdir().unwrap();
        let store = open(dir.path());
        store
            .update(|prefs| {
                prefs.installations = (0..MAX_KNOWN_INSTALLATIONS)
                    .map(|i| entry(format!("pending-{i}"), KnownState::Pending, None))
                    .collect();
            })
            .unwrap();
        let bytes = fs::read(dir.path().join(PREFS_FILE)).unwrap();
        let mut record = PrefsRecord::new(&store, &now);
        assert!(record.pending(&dir.path().join("new")).is_err());
        assert_eq!(store.read().installations.len(), MAX_KNOWN_INSTALLATIONS);
        assert_eq!(fs::read(dir.path().join(PREFS_FILE)).unwrap(), bytes);
    }

    #[test]
    fn two_stores_never_lose_a_write() {
        let dir = tempfile::tempdir().unwrap();
        let first = open(dir.path());
        let second = open(dir.path());
        let start = Barrier::new(2);
        thread::scope(|scope| {
            let write_many = |store: &PrefsStore, key: &str| {
                start.wait();
                for _ in 0..WRITES_PER_STORE {
                    store
                        .update(|prefs| {
                            let count = prefs
                                .other
                                .get("count")
                                .and_then(Value::as_u64)
                                .unwrap_or(0);
                            prefs.other.insert("count".into(), Value::from(count + 1));
                            prefs.other.insert(key.into(), Value::from(true));
                        })
                        .unwrap();
                }
            };
            let one = scope.spawn(move || write_many(&first, "first"));
            write_many(&second, "second");
            one.join().unwrap();
        });
        let prefs = open(dir.path()).read();
        assert_eq!(prefs.other["count"], WRITES_PER_STORE * 2);
        assert_eq!(prefs.other["first"], true);
        assert_eq!(prefs.other["second"], true);
    }

    #[test]
    fn a_text_size_outside_the_list_reads_as_whole() {
        let dir = tempfile::tempdir().unwrap();
        for size in [
            json!(0),
            json!(-1),
            json!(1.1),
            json!(2.25),
            json!(100),
            json!(null),
            json!("large"),
        ] {
            let bytes = write(
                dir.path(),
                &json!({"schema": 1, "minLauncher": MIN_LAUNCHER, "textSize": size}),
            );
            assert_eq!(open(dir.path()).read().text_size, Some(1.0));
            assert_eq!(fs::read(dir.path().join(PREFS_FILE)).unwrap(), bytes);
        }
        for size in TEXT_SIZES {
            write(
                dir.path(),
                &json!({"schema": 1, "minLauncher": MIN_LAUNCHER, "textSize": size}),
            );
            assert_eq!(open(dir.path()).read().text_size, Some(size));
        }
    }

    #[test]
    fn the_expansions_show_unless_switched_off() {
        let dir = tempfile::tempdir().unwrap();
        let store = open(dir.path());
        assert!(store.read().expansions_shown());
        for value in [Some(true), Some(false), None] {
            store.update(|prefs| prefs.show_expansions = value).unwrap();
            assert_eq!(
                open(dir.path()).read().expansions_shown(),
                value.unwrap_or(true)
            );
        }
    }

    #[test]
    fn a_busy_lock_refuses_without_calling_the_change() {
        let dir = tempfile::tempdir().unwrap();
        let store = open(dir.path());
        let folder = UserFolder::at(dir.path()).unwrap();
        let lock = folder.lock(PREFS_LOCK, Duration::ZERO).unwrap().unwrap();
        let began = Instant::now();
        let error = store
            .update(|_| panic!("a busy write must not change preferences"))
            .unwrap_err();
        assert!(matches!(error, PrefsError::Busy));
        assert!(began.elapsed() >= PREFS_LOCK_WAIT);
        assert_eq!(error.rule(), "prefsBusy");
        assert!(!dir.path().join(PREFS_FILE).exists());
        drop(lock);
        store.update(|prefs| prefs.text_size = Some(1.25)).unwrap();
    }

    #[test]
    fn a_missing_folder_is_not_mistaken_for_a_later_file() {
        let dir = tempfile::tempdir().unwrap();
        let blocked = dir.path().join("config");
        fs::write(&blocked, b"kept").unwrap();
        let (store, note) = PrefsStore::open(&blocked, &version());
        assert!(matches!(note, Some(PrefsNote::NoFolder { .. })));
        assert!(!store.writable());
        assert!(!store.read_only());
        assert_eq!(store.read(), Prefs::default());
        assert!(
            PrefsRecord::new(&store, &now)
                .pending(&dir.path().join("game"))
                .is_err()
        );
        assert_eq!(fs::read(&blocked).unwrap(), b"kept");
        fs::remove_file(&blocked).unwrap();
        store.update(|prefs| prefs.text_size = Some(1.25)).unwrap();
        assert!(store.writable());
        assert_eq!(open(&blocked).read().text_size, Some(1.25));
    }

    #[test]
    fn a_refused_write_keeps_the_old_file_and_snapshot() {
        let dir = tempfile::tempdir().unwrap();
        let store = open(dir.path());
        store.update(|prefs| prefs.text_size = Some(1.25)).unwrap();
        let before = store.read();
        let bytes = fs::read(dir.path().join(PREFS_FILE)).unwrap();
        let pending = gdl_files::pending_path(&dir.path().join(PREFS_FILE));
        fs::create_dir(&pending).unwrap();
        fs::write(pending.join("kept"), b"untouched").unwrap();
        assert!(store.update(|prefs| prefs.text_size = Some(2.0)).is_err());
        assert_eq!(store.read(), before);
        assert_eq!(fs::read(dir.path().join(PREFS_FILE)).unwrap(), bytes);
        assert_eq!(fs::read(pending.join("kept")).unwrap(), b"untouched");
    }

    #[test]
    fn the_length_bound_never_truncates_or_replaces_a_file() {
        let dir = tempfile::tempdir().unwrap();
        let store = open(dir.path());
        store.update(|_| {}).unwrap();
        let bytes = fs::read(dir.path().join(PREFS_FILE)).unwrap();
        let before = store.read();
        assert!(matches!(
            store.update(|prefs| {
                prefs.other.insert(
                    "large".into(),
                    Value::from("a".repeat(MAX_PREFS_LEN as usize)),
                );
            }),
            Err(PrefsError::Files(FilesError::TooLarge { .. }))
        ));
        assert_eq!(store.read(), before);
        assert_eq!(fs::read(dir.path().join(PREFS_FILE)).unwrap(), bytes);
        let large = vec![b' '; MAX_PREFS_LEN as usize + 1];
        fs::write(dir.path().join(PREFS_FILE), &large).unwrap();
        let (store, note) = PrefsStore::open(dir.path(), &version());
        assert!(matches!(note, Some(PrefsNote::NoFolder { .. })));
        assert!(matches!(
            store.update(|_| {}),
            Err(PrefsError::Files(FilesError::TooLarge { .. }))
        ));
        assert_eq!(fs::read(dir.path().join(PREFS_FILE)).unwrap(), large);
        assert_eq!(folder_names(dir.path()).unwrap(), [PREFS_FILE, PREFS_LOCK]);
    }

    #[test]
    fn inaccessible_contents_are_not_mistaken_for_damaged_json() {
        let dir = tempfile::tempdir().unwrap();
        if !holds_bind(dir.path()).unwrap() {
            eprintln!("skipped access refusal: this user can read mode-000 files");
            return;
        }
        let bytes = write(
            dir.path(),
            &json!({"schema": 1, "minLauncher": MIN_LAUNCHER}),
        );
        let held = hold_closed(&[&dir.path().join(PREFS_FILE)]).unwrap();
        let (store, note) = PrefsStore::open(dir.path(), &version());
        assert!(matches!(note, Some(PrefsNote::NoFolder { .. })));
        assert!(!store.read_only());
        assert!(store.update(|_| {}).is_err());
        drop(held);
        assert_eq!(fs::read(dir.path().join(PREFS_FILE)).unwrap(), bytes);
        assert_eq!(folder_names(dir.path()).unwrap(), [PREFS_FILE, PREFS_LOCK]);
    }

    #[test]
    fn links_at_the_root_preferences_and_lock_are_refused() {
        let dir = tempfile::tempdir().unwrap();
        let outside = dir.path().join("outside");
        fs::create_dir(&outside).unwrap();
        fs::write(outside.join("kept"), b"untouched").unwrap();
        let linked = dir.path().join("linked");
        link_folder(&linked, &outside).unwrap();
        let (store, note) = PrefsStore::open(&linked, &version());
        assert!(matches!(note, Some(PrefsNote::NoFolder { .. })));
        assert!(matches!(
            store.update(|_| {}),
            Err(PrefsError::Files(FilesError::Link { .. }))
        ));
        for name in [PREFS_FILE, PREFS_LOCK] {
            let config = dir.path().join(name);
            let store = open(&config);
            link_folder(&config.join(name), &outside).unwrap();
            assert!(matches!(
                store.update(|_| {}),
                Err(PrefsError::Files(FilesError::Link { .. }))
            ));
        }
        assert_eq!(folder_names(&outside).unwrap(), ["kept"]);
        assert_eq!(fs::read(outside.join("kept")).unwrap(), b"untouched");
    }

    #[test]
    fn file_links_and_broken_file_links_are_never_set_aside() {
        let dir = tempfile::tempdir().unwrap();
        let target = dir.path().join("kept.json");
        fs::write(&target, b"not JSON, but not ours").unwrap();
        for (index, target) in [target.clone(), dir.path().join("absent.json")]
            .iter()
            .enumerate()
        {
            let config = dir.path().join(index.to_string());
            fs::create_dir(&config).unwrap();
            if !symlink_file_where_allowed(&config.join(PREFS_FILE), target) {
                eprintln!("skipped file links: this account may not make them");
                return;
            }
            let (store, note) = PrefsStore::open(&config, &version());
            assert!(matches!(note, Some(PrefsNote::NoFolder { .. })));
            assert!(matches!(
                store.update(|_| {}),
                Err(PrefsError::Files(FilesError::Link { .. }))
            ));
            assert!(
                fs::symlink_metadata(config.join(PREFS_FILE))
                    .unwrap()
                    .is_symlink()
            );
            assert_eq!(folder_names(&config).unwrap(), [PREFS_FILE, PREFS_LOCK]);
        }
        assert_eq!(fs::read(target).unwrap(), b"not JSON, but not ours");
        assert!(!dir.path().join("absent.json").exists());
    }

    #[test]
    fn a_link_at_an_aside_name_refuses_instead_of_skipping_it() {
        let dir = tempfile::tempdir().unwrap();
        let config = dir.path().join("config");
        fs::create_dir(&config).unwrap();
        let outside = dir.path().join("outside");
        fs::create_dir(&outside).unwrap();
        link_folder(&config.join(ASIDE), &outside).unwrap();
        fs::write(config.join(PREFS_FILE), b"broken").unwrap();
        let (store, note) = PrefsStore::open_at(&config, &version(), now());
        assert!(matches!(note, Some(PrefsNote::NoFolder { .. })));
        assert!(!store.writable());
        assert_eq!(fs::read(config.join(PREFS_FILE)).unwrap(), b"broken");
        assert_eq!(
            folder_names(&config).unwrap(),
            [ASIDE, PREFS_FILE, PREFS_LOCK]
        );
        assert!(folder_names(&outside).unwrap().is_empty());
    }

    #[test]
    fn a_linked_ancestor_keeps_the_filesystems_own_resolution() {
        let dir = tempfile::tempdir().unwrap();
        let real = dir.path().join("real");
        fs::create_dir(&real).unwrap();
        let alias = dir.path().join("alias");
        link_folder(&alias, &real).unwrap();
        let store = open(&alias.join("config"));
        store.update(|prefs| prefs.text_size = Some(1.5)).unwrap();
        assert_eq!(open(&real.join("config")).read().text_size, Some(1.5));
    }

    #[test]
    fn a_root_replaced_after_open_cannot_redirect_a_change() {
        let dir = tempfile::tempdir().unwrap();
        let config = dir.path().join("config");
        let store = open(&config);
        let outside = dir.path().join("outside");
        fs::create_dir(&outside).unwrap();
        let bytes = write(&outside, &future());
        fs::rename(&config, dir.path().join("moved")).unwrap();
        link_folder(&config, &outside).unwrap();
        let result = store.update(|_| panic!("the replaced root must be refused first"));
        assert!(matches!(
            result,
            Err(PrefsError::Files(FilesError::Link { .. }))
        ));
        assert_eq!(fs::read(outside.join(PREFS_FILE)).unwrap(), bytes);
        assert_eq!(folder_names(&outside).unwrap(), [PREFS_FILE]);
    }

    #[test]
    fn a_preferences_link_placed_during_a_change_is_refused() {
        let dir = tempfile::tempdir().unwrap();
        let config = dir.path().join("config");
        let store = open(&config);
        let outside = dir.path().join("outside");
        fs::create_dir(&outside).unwrap();
        let bytes = write(&outside, &future());
        let result = store.update(|prefs| {
            link_folder(&config.join(PREFS_FILE), &outside).unwrap();
            prefs.text_size = Some(2.0);
        });
        assert!(matches!(
            result,
            Err(PrefsError::Files(FilesError::Link { .. }))
        ));
        assert_eq!(fs::read(outside.join(PREFS_FILE)).unwrap(), bytes);
        assert_eq!(folder_names(&outside).unwrap(), [PREFS_FILE]);
    }

    // Windows prevents renaming a folder while its preferences lock is held open.
    #[cfg(unix)]
    #[test]
    fn a_root_replaced_during_a_change_cannot_redirect_its_write() {
        let dir = tempfile::tempdir().unwrap();
        let config = dir.path().join("config");
        let store = open(&config);
        let outside = dir.path().join("outside");
        fs::create_dir(&outside).unwrap();
        let bytes = write(&outside, &future());
        let moved = dir.path().join("moved");
        let result = store.update(|prefs| {
            fs::rename(&config, &moved).unwrap();
            link_folder(&config, &outside).unwrap();
            prefs.text_size = Some(2.0);
        });
        assert!(matches!(
            result,
            Err(PrefsError::Files(FilesError::Link { .. }))
        ));
        assert_eq!(fs::read(outside.join(PREFS_FILE)).unwrap(), bytes);
        assert_eq!(folder_names(&outside).unwrap(), [PREFS_FILE]);
    }

    #[test]
    fn a_panicking_change_keeps_the_snapshot_and_releases_the_lock() {
        let dir = tempfile::tempdir().unwrap();
        let store = open(dir.path());
        store.update(|prefs| prefs.text_size = Some(1.25)).unwrap();
        let before = store.read();
        let bytes = fs::read(dir.path().join(PREFS_FILE)).unwrap();
        assert!(
            catch_unwind(AssertUnwindSafe(|| {
                let _ = store.update(|prefs| {
                    prefs.text_size = Some(2.0);
                    panic!("interrupted change");
                });
            }))
            .is_err()
        );
        assert_eq!(store.read(), before);
        assert_eq!(fs::read(dir.path().join(PREFS_FILE)).unwrap(), bytes);
        store.update(|prefs| prefs.text_size = Some(1.5)).unwrap();
    }

    #[test]
    fn errors_keep_their_rules_sources_and_fit_by_value() {
        assert_eq!(PrefsError::Busy.rule(), "prefsBusy");
        assert!(!PrefsError::Busy.to_string().is_empty());
        assert!(PrefsError::Busy.source().is_none());
        let error = PrefsError::Files(FilesError::Io {
            path: PathBuf::from(PREFS_FILE),
            source: io::Error::new(io::ErrorKind::PermissionDenied, "denied"),
        });
        assert_eq!(error.rule(), "io");
        assert!(error.to_string().contains("denied"));
        assert!(error.to_string().contains(PREFS_FILE));
        assert!(error.source().is_some());
        assert!(size_of::<PrefsError>() <= MOST_ERROR_BYTES);
    }
}
