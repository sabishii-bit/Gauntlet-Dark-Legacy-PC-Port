//! What this launcher does with state that a later launcher wrote. Every JSON state file of the
//! launcher's own carries a stamp, its schema and the lowest launcher version allowed to change
//! it, and a stamp of a later schema, or one that asks for a later launcher, leaves the
//! installation playable but closed to changes; the launch settings carry one as well, which
//! closes that file alone. Under `.gdl-launcher/` this launcher changes and removes only the names
//! its own rules make, so whatever else is there stays as it was.

use std::ffi::OsString;
use std::path::{Path, PathBuf};

use gdl_files::{PENDING_SUFFIX, is_staging_name, pending_path};
use gdl_release::{FIRST_SCHEMA, Version, stamp_allows};
use serde_json::{Map, Value};

use crate::expansions::{
    DREAMCAST_JOURNAL, DREAMCAST_STAGING_PREFIX, N64_JOURNAL, N64_STAGING_PREFIX,
};
use crate::folder::{JOURNAL_DIR, LOCK_FILE, RECEIPT_FILE};
use crate::install::{DISC_FILES, INSTALL_JOURNAL, INSTALL_STAGING_PREFIX};
use crate::launch::LOGS_DIR;
use crate::launch_settings::LAUNCH_SETTINGS;
use crate::update::{DOWNLOAD_PREFIX, UPDATE_BACKUP, UPDATE_JOURNAL, UPDATE_STAGING_PREFIX};

/// The lowest launcher version allowed to change a state file of schema 1. Every state file
/// records the same one, the update check's too, so it is spelt once, beside the rule every
/// stamp is held to.
pub use gdl_release::MIN_LAUNCHER;

/// The schema of the journals this launcher reads and writes.
pub const JOURNAL_SCHEMA: u64 = 1;

/// The journals this launcher keeps under `.gdl-launcher/journal/`, one for each kind of job it
/// runs: an install, an update and a change to either expansion. Each is its job's constant, so
/// that each name has one spelling.
pub const JOURNAL_NAMES: [&str; 4] = [
    INSTALL_JOURNAL,
    UPDATE_JOURNAL,
    N64_JOURNAL,
    DREAMCAST_JOURNAL,
];

/// The key of a state file's schema: in a JSON file's top-level object, and in the launch
/// settings' `[launcher]` section.
pub(crate) const SCHEMA_KEY: &str = "schema";

/// The key of the lowest launcher version allowed to change a state file, where its schema is.
pub(crate) const MIN_LAUNCHER_KEY: &str = "minLauncher";

/// What a refusal shows for a key of a stamp that a state file does not give.
const MISSING: &str = "missing";

/// The most characters of a stamp's value that a refusal keeps: enough for any stamp a launcher
/// writes.
const MAX_SHOWN_CHARS: usize = 64;

/// The names this launcher gives its state directly under `.gdl-launcher/`, beside those it makes
/// with a random part, and what each holds. The receipt's, the lock's and the journals' are the
/// folder module's constants, the disc's list the install's, the backup the update's, the logs'
/// the launch's and the launch settings' their own module's, so that each name has one spelling.
pub(crate) const FIXED_NAMES: [(&str, StateName); 9] = [
    (RECEIPT_FILE, StateName::Receipt),
    (LOCK_FILE, StateName::Lock),
    (JOURNAL_DIR, StateName::Journal),
    ("state.json", StateName::State),
    (DISC_FILES, StateName::DiscFiles),
    (LAUNCH_SETTINGS, StateName::LaunchSettings),
    (UPDATE_BACKUP, StateName::UpdateBackup),
    ("bin", StateName::Bin),
    (LOGS_DIR, StateName::Logs),
];

/// The prefixes of the folders a job makes directly under `.gdl-launcher/`, each followed by a
/// random part of [`STAGING_RANDOM_CHARS`](gdl_files::STAGING_RANDOM_CHARS) ASCII letters and
/// digits, as [`is_staging_name`] tells, and what each holds. Each is its job's constant: the
/// install's, the update's and each expansion's.
pub(crate) const RANDOM_PREFIXES: [(&str, StateName); 5] = [
    (INSTALL_STAGING_PREFIX, StateName::Staging),
    (UPDATE_STAGING_PREFIX, StateName::Staging),
    (N64_STAGING_PREFIX, StateName::Staging),
    (DREAMCAST_STAGING_PREFIX, StateName::Staging),
    (DOWNLOAD_PREFIX, StateName::Download),
];

/// The prefix of what an update or an expansion change puts aside under `.gdl-launcher/`, which
/// more of the name always follows.
pub(crate) const RETIRED_PREFIX: &str = "retired-";

/// The names a fresh install makes directly under `.gdl-launcher/` before its first journal that
/// go with the state folder itself, as its lock gives it up: the lock and the journal folder.
const GIVEN_UP_WITH_STATE: [&str; 2] = [LOCK_FILE, JOURNAL_DIR];

/// The state files a fresh install writes directly under `.gdl-launcher/`, each through a pending
/// file beside it: the list of the disc's files, the launch settings and the receipt.
const INSTALL_STATE_FILES: [&str; 3] = [DISC_FILES, LAUNCH_SETTINGS, RECEIPT_FILE];

/// The state files a fresh install writes before its receipt, which are the installation's once
/// something claims them for it and its leftovers until then: the list of the disc's files and
/// the launch settings.
const CLAIMABLE_STATE_FILES: [&str; 2] = [DISC_FILES, LAUNCH_SETTINGS];

/// What a JSON state file records of who may change it.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Stamp {
    /// The file's schema, the shape of what it holds: at least 1.
    pub schema: u64,
    /// The lowest launcher version allowed to change the file.
    pub min_launcher: Version,
}

/// What this launcher may do with an installation whose state carries a stamp.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Access {
    /// The launcher reads the state and may change it.
    Writable,
    /// The state is a later launcher's: this launcher may still play the game, and changes
    /// nothing.
    ReadOnly,
}

/// Reads the stamp of a JSON state file from `object`, the file's top-level object: its schema,
/// an integer of at least 1, judged first, then the lowest launcher version allowed to change it,
/// a semantic version as a release's own files record one. The file's other keys are its own
/// reader's to judge.
pub fn stamp_of(object: &Map<String, Value>) -> Result<Stamp, StampError> {
    let given = object.get(SCHEMA_KEY);
    let Some(schema) = given
        .and_then(Value::as_u64)
        .filter(|&number| number >= FIRST_SCHEMA)
    else {
        return Err(StampError::Schema {
            found: found(given),
        });
    };
    let given = object.get(MIN_LAUNCHER_KEY);
    let Some(min_launcher) = given
        .and_then(Value::as_str)
        .and_then(|text| Version::parse(text).ok())
    else {
        return Err(StampError::MinLauncher {
            found: found(given),
        });
    };
    Ok(Stamp {
        schema,
        min_launcher,
    })
}

/// Whether this launcher, which reads state files of schemas up to `known_schema` and runs as
/// version `running`, may change a file stamped `stamp`: not when the file's schema is later than
/// any it knows, nor when the file asks for a later launcher, as [`stamp_allows`] holds every
/// state file's stamp. Versions compare by precedence, so build metadata alone never closes a
/// file.
pub fn access(stamp: &Stamp, known_schema: u64, running: &Version) -> Access {
    if stamp_allows(stamp.schema, &stamp.min_launcher, known_schema, running) {
        Access::Writable
    } else {
        Access::ReadOnly
    }
}

/// What a name directly under `.gdl-launcher/` holds, among the names this launcher's rules make
/// there.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum StateName {
    /// `receipt.json`: what the installation holds.
    Receipt,
    /// `lock`: held while a job runs.
    Lock,
    /// `journal`: the folder of the journals of the jobs under way.
    Journal,
    /// `state.json`: reserved for the dump paths the launcher remembers.
    State,
    /// `disc-files.json`: the size and digest of every disc file the installation copied.
    DiscFiles,
    /// `launch.ini`: the launch settings the game reads.
    LaunchSettings,
    /// A state file's name with [`PENDING_SUFFIX`] after it: the file's next contents, written
    /// whole before they replace it.
    Pending,
    /// `install-`, `stage-`, `stage-n64-` or `stage-dreamcast-` and a random part: where a job
    /// makes what it will publish.
    Staging,
    /// `download-` and a random part: where an update downloads a launcher file.
    Download,
    /// `update-backup`: what an update or a repair replaced.
    UpdateBackup,
    /// `retired-` and more: a launcher copy an update put aside (`retired-launcher-` and more), or
    /// the names a change to an expansion moved out of its folder (`retired-n64-` or
    /// `retired-dreamcast-` and a random part).
    Retired,
    /// `bin`: the copy of the window program a Linux launcher runs.
    Bin,
    /// `logs`: the launcher's and the game's logs.
    Logs,
}

impl StateName {
    /// Whether the name is a state file's whose next contents are written through a pending file
    /// beside it: a JSON state file's or the launch settings'.
    fn is_written_through_pending(self) -> bool {
        matches!(
            self,
            StateName::Receipt
                | StateName::State
                | StateName::DiscFiles
                | StateName::LaunchSettings
        )
    }
}

/// What `name`, a name directly under `.gdl-launcher/`, holds when it is one that this launcher's
/// rules make, in exactly that letter case. Any other name is `None`: a later launcher's or the
/// player's, which this launcher leaves as it is.
pub fn launcher_state_name(name: &str) -> Option<StateName> {
    if let Some(kind) = fixed_name(name) {
        return Some(kind);
    }
    let pending = name.strip_suffix(PENDING_SUFFIX).and_then(fixed_name);
    if pending.is_some_and(StateName::is_written_through_pending) {
        return Some(StateName::Pending);
    }
    let random = RANDOM_PREFIXES
        .into_iter()
        .find(|&(prefix, _)| is_staging_name(prefix, name));
    if let Some((_, kind)) = random {
        return Some(kind);
    }
    name.strip_prefix(RETIRED_PREFIX)
        .filter(|rest| !rest.is_empty())
        .map(|_| StateName::Retired)
}

/// Whether `name`, directly under `.gdl-launcher/`, is what a fresh install leaves there that no
/// job goes on with, which a rollback or a recovery removes: one of its stagings, by the name its
/// rules give one, the pending file of a state file it writes there, or the list of the disc's
/// files or the launch settings unless `claimed`, the installation's, as they are beside a
/// receipt, under the journal of a publish, or beside the journal of an update or of a change to
/// an expansion.
pub(crate) fn is_install_leftover(name: &str, claimed: bool) -> bool {
    is_staging_name(INSTALL_STAGING_PREFIX, name)
        || (CLAIMABLE_STATE_FILES.contains(&name) && !claimed)
        || name
            .strip_suffix(PENDING_SUFFIX)
            .is_some_and(|file| INSTALL_STATE_FILES.contains(&file))
}

/// Whether `name`, in `.gdl-launcher/journal/`, is what a fresh install leaves there that no job
/// goes on with: the pending file of its journal.
pub(crate) fn is_install_journal_leftover(name: &str) -> bool {
    name.strip_suffix(PENDING_SUFFIX) == Some(INSTALL_JOURNAL)
}

/// The files among what [`is_install_leftover`] and [`is_install_journal_leftover`] tell, by their
/// paths in the state folder `state`, in the order they are removed: the list of the disc's files
/// and the launch settings unless `claimed`, then the pending file of each state file the install
/// writes there and of its journal. Its stagings, named in part at random, are found by listing
/// the state folder.
pub(crate) fn install_leftover_files(state: &Path, claimed: bool) -> Vec<PathBuf> {
    let mut files = Vec::new();
    if !claimed {
        files.extend(CLAIMABLE_STATE_FILES.map(|file| state.join(file)));
    }
    files.extend(INSTALL_STATE_FILES.map(|file| pending_path(&state.join(file))));
    files.push(pending_path(&state.join(JOURNAL_DIR).join(INSTALL_JOURNAL)));
    files
}

/// Whether a state folder holding `names`, whose journal folder holds `journal` (`None` when there
/// is none), is one a fresh install left before its first journal: one that holds nothing but what
/// an install makes before one, an empty state folder included. Each of `names` must be the lock,
/// the journal folder or what [`is_install_leftover`] tells, the list of the disc's files and the
/// launch settings among it, and each name in the journal folder what
/// [`is_install_journal_leftover`] tells. A receipt, a journal, or any other name, a later
/// launcher's or the player's, makes it no such folder.
pub(crate) fn abandoned_install(names: &[OsString], journal: Option<&[OsString]>) -> bool {
    let before_journal = |name: &OsString| {
        name.to_str().is_some_and(|name| {
            GIVEN_UP_WITH_STATE.contains(&name) || is_install_leftover(name, false)
        })
    };
    let left_in_journal = |name: &OsString| name.to_str().is_some_and(is_install_journal_leftover);
    names.iter().all(before_journal)
        && journal.is_none_or(|names| names.iter().all(left_in_journal))
}

/// What `name` holds when it is one of the names this launcher gives its state without a random
/// part.
fn fixed_name(name: &str) -> Option<StateName> {
    FIXED_NAMES
        .into_iter()
        .find(|&(fixed, _)| fixed == name)
        .map(|(_, kind)| kind)
}

/// What a refusal keeps of `value`, the value a state file holds under one of its stamp's keys:
/// its JSON text, cut as [`shown_part`] cuts it.
fn found(value: Option<&Value>) -> Option<Box<str>> {
    value.map(|value| shown_part(&value.to_string()))
}

/// What a refusal keeps of `text`, what a state file holds where its stamp is read: its first
/// [`MAX_SHOWN_CHARS`] characters, with `...` after them when there are more, since a damaged file
/// may hold anything there.
pub(crate) fn shown_part(text: &str) -> Box<str> {
    match text.char_indices().nth(MAX_SHOWN_CHARS) {
        Some((end, _)) => format!("{}...", &text[..end]).into(),
        None => text.into(),
    }
}

/// How a refusal shows what a state file holds under one of its stamp's keys.
fn shown(found: Option<&str>) -> &str {
    found.unwrap_or(MISSING)
}

/// How a refusal names `file`, a state file whose stamp keeps this launcher from changing it, with
/// the schema and lowest launcher it gives: each as the file gives it, quoted and cut as
/// [`shown_part`] cuts it, or [`MISSING`] when it gives none.
pub(crate) fn later_stamp(
    file: &str,
    schema: Option<&str>,
    min_launcher: Option<&str>,
) -> Box<str> {
    let quoted = |given: Option<&str>| {
        given.map_or_else(
            || MISSING.to_owned(),
            |text| format!("{:?}", shown_part(text)),
        )
    };
    format!(
        "{file} ({SCHEMA_KEY} {}, {MIN_LAUNCHER_KEY} {})",
        quoted(schema),
        quoted(min_launcher)
    )
    .into()
}

/// Why a state file's stamp cannot be read, which leaves this launcher unable to tell whether it
/// may change the file: the key whose value is missing or of the wrong kind, and what the file
/// holds there, as technical detail for logs.
#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
pub enum StampError {
    /// The file has no schema, or one that is not an integer of at least 1.
    #[error("schema is {}, not an integer of at least 1", shown(.found.as_deref()))]
    Schema {
        /// The JSON text of what the file holds as its schema, cut short when it is long; `None`
        /// when it holds nothing there.
        found: Option<Box<str>>,
    },
    /// The file has no lowest launcher version allowed to change it, or one that is not a
    /// semantic version.
    #[error("minLauncher is {}, not a semantic version", shown(.found.as_deref()))]
    MinLauncher {
        /// The JSON text of what the file holds as that version, cut short when it is long; `None`
        /// when it holds nothing there.
        found: Option<Box<str>>,
    },
}

#[cfg(test)]
pub(crate) mod tests {
    use std::ffi::{OsStr, OsString};
    use std::path::Path;

    use gdl_files::{ALPHA_NAMES, PENDING_SUFFIX, Staging, is_staging_name, pending_path};
    use gdl_release::Version;
    use serde_json::{Map, Value, json};

    use super::{
        Access, FIXED_NAMES, JOURNAL_NAMES, JOURNAL_SCHEMA, MAX_SHOWN_CHARS, MIN_LAUNCHER,
        RANDOM_PREFIXES, RETIRED_PREFIX, StampError, StateName, abandoned_install, access,
        install_leftover_files, is_install_journal_leftover, is_install_leftover,
        launcher_state_name, stamp_of,
    };
    use crate::folder::{JOURNAL_DIR, LOCK_FILE, RECEIPT_FILE};
    use crate::install::{DISC_FILES, INSTALL_STAGING_PREFIX};
    use crate::launch_settings::LAUNCH_SETTINGS;

    fn version(text: &str) -> Version {
        Version::parse(text).unwrap_or_else(|error| panic!("{error}"))
    }

    /// The top-level object of a state file that holds `value`.
    fn object(value: Value) -> Map<String, Value> {
        match value {
            Value::Object(object) => object,
            other => panic!("{other} is not a JSON object"),
        }
    }

    /// The top-level object of a state file stamped with `schema` and `min_launcher`.
    fn stamped(schema: Value, min_launcher: Value) -> Map<String, Value> {
        object(json!({"schema": schema, "minLauncher": min_launcher}))
    }

    /// The refusal of a stamp whose schema holds `found`.
    fn bad_schema(found: Option<&str>) -> Result<Access, StampError> {
        Err(StampError::Schema {
            found: found.map(Into::into),
        })
    }

    /// The refusal of a stamp whose lowest launcher version holds `found`.
    fn bad_min_launcher(found: Option<&str>) -> Result<Access, StampError> {
        Err(StampError::MinLauncher {
            found: found.map(Into::into),
        })
    }

    #[test]
    fn access_table() {
        let first = version(MIN_LAUNCHER);
        let built = version("1.0.0-beta+build.7");
        let later = version("1.0.1");
        let own = || json!(MIN_LAUNCHER);
        let other_keys = object(json!({
            "schema": 1,
            "minLauncher": MIN_LAUNCHER,
            "phase": "staging",
            "future": {"x": 1},
        }));
        for (what, file, known, running, expected) in [
            (
                "this launcher's own stamp",
                stamped(json!(1), own()),
                JOURNAL_SCHEMA,
                &first,
                Ok(Access::Writable),
            ),
            (
                "a later schema",
                stamped(json!(2), own()),
                JOURNAL_SCHEMA,
                &first,
                Ok(Access::ReadOnly),
            ),
            (
                "an earlier schema than the latest it reads",
                stamped(json!(1), own()),
                2,
                &first,
                Ok(Access::Writable),
            ),
            (
                "the largest schema",
                stamped(json!(u64::MAX), own()),
                JOURNAL_SCHEMA,
                &first,
                Ok(Access::ReadOnly),
            ),
            (
                "a later release",
                stamped(json!(1), json!("1.0.1")),
                JOURNAL_SCHEMA,
                &first,
                Ok(Access::ReadOnly),
            ),
            (
                "the release after the prerelease",
                stamped(json!(1), json!("1.0.0")),
                JOURNAL_SCHEMA,
                &first,
                Ok(Access::ReadOnly),
            ),
            (
                "a later prerelease",
                stamped(json!(1), json!("1.0.0-beta.1")),
                JOURNAL_SCHEMA,
                &first,
                Ok(Access::ReadOnly),
            ),
            (
                "an earlier launcher",
                stamped(json!(1), json!("0.1.0-alpha.3")),
                JOURNAL_SCHEMA,
                &first,
                Ok(Access::Writable),
            ),
            (
                "its own version with build metadata",
                stamped(json!(1), json!("1.0.0-beta+x")),
                JOURNAL_SCHEMA,
                &first,
                Ok(Access::Writable),
            ),
            (
                "a launcher built with build metadata",
                stamped(json!(1), own()),
                JOURNAL_SCHEMA,
                &built,
                Ok(Access::Writable),
            ),
            (
                "the launcher the file asks for",
                stamped(json!(1), json!("1.0.1")),
                JOURNAL_SCHEMA,
                &later,
                Ok(Access::Writable),
            ),
            (
                "keys of the file's own and a later launcher's",
                other_keys,
                JOURNAL_SCHEMA,
                &first,
                Ok(Access::Writable),
            ),
            (
                "schema 0",
                stamped(json!(0), own()),
                JOURNAL_SCHEMA,
                &first,
                bad_schema(Some("0")),
            ),
            (
                "no schema",
                object(json!({"minLauncher": MIN_LAUNCHER})),
                JOURNAL_SCHEMA,
                &first,
                bad_schema(None),
            ),
            (
                "a schema that is text",
                stamped(json!("1"), own()),
                JOURNAL_SCHEMA,
                &first,
                bad_schema(Some(r#""1""#)),
            ),
            (
                "a negative schema",
                stamped(json!(-1), own()),
                JOURNAL_SCHEMA,
                &first,
                bad_schema(Some("-1")),
            ),
            (
                "a schema that is a fraction",
                stamped(json!(1.5), own()),
                JOURNAL_SCHEMA,
                &first,
                bad_schema(Some("1.5")),
            ),
            (
                "a whole schema written as a fraction",
                stamped(json!(1.0), own()),
                JOURNAL_SCHEMA,
                &first,
                bad_schema(Some("1.0")),
            ),
            (
                "a null schema",
                stamped(Value::Null, own()),
                JOURNAL_SCHEMA,
                &first,
                bad_schema(Some("null")),
            ),
            (
                "a bad schema, judged before a missing version",
                object(json!({"schema": [2]})),
                JOURNAL_SCHEMA,
                &first,
                bad_schema(Some("[2]")),
            ),
            (
                "no version",
                object(json!({"schema": 1})),
                JOURNAL_SCHEMA,
                &first,
                bad_min_launcher(None),
            ),
            (
                "no version in a later schema",
                object(json!({"schema": 2})),
                JOURNAL_SCHEMA,
                &first,
                bad_min_launcher(None),
            ),
            (
                "a tag",
                stamped(json!(1), json!("v1.0.0-beta")),
                JOURNAL_SCHEMA,
                &first,
                bad_min_launcher(Some(r#""v1.0.0-beta""#)),
            ),
            (
                "a version with a space before it",
                stamped(json!(1), json!(" 1.0.0-beta")),
                JOURNAL_SCHEMA,
                &first,
                bad_min_launcher(Some(r#"" 1.0.0-beta""#)),
            ),
            (
                "a version short of its patch",
                stamped(json!(1), json!("1.0")),
                JOURNAL_SCHEMA,
                &first,
                bad_min_launcher(Some(r#""1.0""#)),
            ),
            (
                "an empty version",
                stamped(json!(1), json!("")),
                JOURNAL_SCHEMA,
                &first,
                bad_min_launcher(Some(r#""""#)),
            ),
            (
                "a version that is a number",
                stamped(json!(1), json!(1)),
                JOURNAL_SCHEMA,
                &first,
                bad_min_launcher(Some("1")),
            ),
            (
                "a null version",
                stamped(json!(1), Value::Null),
                JOURNAL_SCHEMA,
                &first,
                bad_min_launcher(Some("null")),
            ),
        ] {
            let judged = stamp_of(&file).map(|stamp| access(&stamp, known, running));
            assert_eq!(judged, expected, "{what}");
        }
    }

    #[test]
    fn a_stamp_keeps_the_version_as_the_file_writes_it() {
        let stamp = stamp_of(&stamped(json!(3), json!("1.2.3-rc.1+build.5")))
            .unwrap_or_else(|error| panic!("{error}"));
        assert_eq!(stamp.schema, 3);
        assert_eq!(stamp.min_launcher.to_string(), "1.2.3-rc.1+build.5");
    }

    #[test]
    fn refusals_show_what_the_file_holds() {
        for (file, shown) in [
            (
                object(json!({})),
                "schema is missing, not an integer of at least 1",
            ),
            (
                stamped(json!("1"), json!(MIN_LAUNCHER)),
                r#"schema is "1", not an integer of at least 1"#,
            ),
            (
                stamped(json!(0), json!(MIN_LAUNCHER)),
                "schema is 0, not an integer of at least 1",
            ),
            (
                object(json!({"schema": 1})),
                "minLauncher is missing, not a semantic version",
            ),
            (
                stamped(json!(1), json!("v1.0.0-beta")),
                r#"minLauncher is "v1.0.0-beta", not a semantic version"#,
            ),
            (
                stamped(json!(1), json!({"major": 1})),
                r#"minLauncher is {"major":1}, not a semantic version"#,
            ),
        ] {
            let error = stamp_of(&file).expect_err(shown);
            assert_eq!(error.to_string(), shown);
        }
        // A long value is kept only in part, cut between two characters, and a value of the
        // longest length kept is kept whole.
        for letter in ["x", "\u{e9}"] {
            let quoted = MAX_SHOWN_CHARS - 2;
            for (version, kept) in [
                (
                    letter.repeat(quoted),
                    format!(r#""{}""#, letter.repeat(quoted)),
                ),
                (
                    letter.repeat(quoted + 1),
                    format!(r#""{}..."#, letter.repeat(quoted + 1)),
                ),
                (
                    letter.repeat(1000),
                    format!(r#""{}..."#, letter.repeat(quoted + 1)),
                ),
            ] {
                let error = stamp_of(&stamped(json!(1), json!(version))).expect_err(letter);
                assert_eq!(
                    error,
                    StampError::MinLauncher {
                        found: Some(kept.into())
                    },
                    "{} of {letter}",
                    version.chars().count()
                );
            }
        }
    }

    #[test]
    fn names_this_launcher_owns() {
        for (name, kind) in [
            ("receipt.json", StateName::Receipt),
            ("lock", StateName::Lock),
            ("journal", StateName::Journal),
            ("state.json", StateName::State),
            ("disc-files.json", StateName::DiscFiles),
            ("launch.ini", StateName::LaunchSettings),
            ("receipt.json.pending", StateName::Pending),
            ("state.json.pending", StateName::Pending),
            ("disc-files.json.pending", StateName::Pending),
            ("launch.ini.pending", StateName::Pending),
            ("install-AbC123xy", StateName::Staging),
            ("stage-AbC123xy", StateName::Staging),
            ("stage-n64-AbC123xy", StateName::Staging),
            ("stage-dreamcast-AbC123xy", StateName::Staging),
            ("download-AbC123xy", StateName::Download),
            ("update-backup", StateName::UpdateBackup),
            (
                "retired-launcher-1.0.0-beta-AbC123xy.exe",
                StateName::Retired,
            ),
            ("retired-n64-AbC123xy", StateName::Retired),
            ("retired-x", StateName::Retired),
            ("bin", StateName::Bin),
            ("logs", StateName::Logs),
        ] {
            assert_eq!(launcher_state_name(name), Some(kind), "{name:?}");
        }
        for name in [
            "notes.txt",
            "",
            "install-AbC12",
            "install-AbC123xyz",
            "install-AbC123x-",
            "install-AbC123x\u{e9}",
            "install-",
            "install",
            "stage-n64-AbC12",
            "stage-dreamcast-",
            "download-AbC123xy.part",
            "Receipt.json",
            "RECEIPT.JSON",
            "Lock",
            "Install-AbC123xy",
            "LOGS",
            "lock.pending",
            "journal.pending",
            "update-backup.pending",
            "receipt.json.pending.pending",
            "receipt.pending",
            ".pending",
            "receipt.json.tmp",
            "retired-",
            "retired",
            "update-backup-2",
            "bins",
            "logs.txt",
            " lock",
        ] {
            assert_eq!(launcher_state_name(name), None, "{name:?}");
        }
        // The journals have a folder of their own, and the alpha installer's names are never this
        // launcher's.
        for name in JOURNAL_NAMES.into_iter().chain(ALPHA_NAMES) {
            assert_eq!(launcher_state_name(name), None, "{name:?}");
        }
        assert_eq!(
            JOURNAL_NAMES,
            [
                "install.json",
                "update.json",
                "expansion-n64.json",
                "expansion-dreamcast.json"
            ]
        );
    }

    #[test]
    fn the_names_its_jobs_make_are_its_own() {
        let dest = tempfile::tempdir().unwrap();
        for (prefix, kind) in RANDOM_PREFIXES {
            let staging = Staging::create_in(dest.path(), prefix)
                .unwrap_or_else(|error| panic!("{prefix}: {error}"));
            let name = staging
                .path()
                .file_name()
                .and_then(OsStr::to_str)
                .expect("a staging folder's name is text");
            assert_eq!(launcher_state_name(name), Some(kind), "{name:?}");
        }
        for name in [
            "receipt.json",
            "state.json",
            "disc-files.json",
            "launch.ini",
        ] {
            let pending = pending_path(Path::new(name));
            let pending = pending.to_str().expect("a pending file's name is text");
            assert_eq!(
                launcher_state_name(pending),
                Some(StateName::Pending),
                "{pending:?}"
            );
        }
    }

    /// `names`, as a folder's listing gives them.
    fn listed(names: &[&str]) -> Vec<OsString> {
        names.iter().map(OsString::from).collect()
    }

    #[test]
    fn a_state_folder_left_before_its_journal_holds_only_what_an_install_makes_before_one() {
        let pending_journal = listed(&["install.json.pending"]);
        let empty = listed(&[]);
        let journal = listed(&["install.json"]);
        let other_pending = listed(&["update.json.pending"]);
        for (what, names, journals, abandoned) in [
            ("an empty state folder", vec![], None, true),
            ("the lock", vec!["lock"], None, true),
            (
                "the lock and an empty journal folder",
                vec!["journal", "lock"],
                Some(&empty),
                true,
            ),
            (
                "the journal's pending file",
                vec!["journal", "lock"],
                Some(&pending_journal),
                true,
            ),
            (
                "a staging no journal names",
                vec!["install-AbC123xy", "lock"],
                None,
                true,
            ),
            (
                "the list of the disc's files and the pending files",
                vec![
                    "disc-files.json",
                    "disc-files.json.pending",
                    "lock",
                    "receipt.json.pending",
                ],
                None,
                true,
            ),
            (
                "the launch settings beside the list of the disc's files",
                vec![
                    "disc-files.json",
                    "launch.ini",
                    "launch.ini.pending",
                    "lock",
                ],
                None,
                true,
            ),
            ("a receipt", vec!["lock", "receipt.json"], None, false),
            ("a journal", vec!["journal", "lock"], Some(&journal), false),
            (
                "another job's pending journal",
                vec!["journal", "lock"],
                Some(&other_pending),
                false,
            ),
            (
                "a name of the player's",
                vec!["lock", "notes.txt"],
                None,
                false,
            ),
            (
                "an update's backup",
                vec!["lock", "update-backup"],
                None,
                false,
            ),
            (
                "another job's staging",
                vec!["lock", "stage-AbC123xy"],
                None,
                false,
            ),
            (
                "a name that is no staging's",
                vec!["install-AbC12", "lock"],
                None,
                false,
            ),
            (
                "a pending file of no state file of the install's",
                vec!["lock", "state.json.pending"],
                None,
                false,
            ),
            ("a name in another letter case", vec!["Lock"], None, false),
        ] {
            let names = listed(&names);
            let journals = journals.map(Vec::as_slice);
            assert_eq!(abandoned_install(&names, journals), abandoned, "{what}");
        }
        // A name that is not text is none of the launcher's.
        #[cfg(unix)]
        {
            use std::os::unix::ffi::OsStringExt;

            let odd = OsString::from_vec(vec![b'l', 0xFF]);
            assert!(!abandoned_install(std::slice::from_ref(&odd), None));
            assert!(!abandoned_install(&listed(&["journal"]), Some(&[odd])));
        }
    }

    /// Every name the launcher's rules make directly under `.gdl-launcher/`, a random part filled
    /// in where one goes, the pending file of each fixed one, and a name of the player's.
    pub(crate) fn state_names() -> Vec<String> {
        let mut names: Vec<String> = FIXED_NAMES
            .iter()
            .map(|&(name, _)| name.to_owned())
            .collect();
        names.extend(
            FIXED_NAMES
                .iter()
                .map(|&(name, _)| format!("{name}{PENDING_SUFFIX}")),
        );
        names.extend(
            RANDOM_PREFIXES
                .iter()
                .map(|&(prefix, _)| format!("{prefix}AbC123xy")),
        );
        names.push(format!("{RETIRED_PREFIX}AbC123xy"));
        names.push("notes.txt".to_owned());
        names
    }

    /// Every journal this launcher keeps under `.gdl-launcher/journal/`, and the pending file of
    /// each.
    pub(crate) fn journal_names() -> Vec<String> {
        let mut names: Vec<String> = JOURNAL_NAMES.map(str::to_owned).to_vec();
        names.extend(JOURNAL_NAMES.map(|name| format!("{name}{PENDING_SUFFIX}")));
        names
    }

    #[test]
    fn what_an_install_leaves_is_named_once() {
        let state = Path::new("state");
        let journals = state.join(JOURNAL_DIR);
        for claimed in [false, true] {
            // The files listed are leftovers by the names they have where they lie, ...
            let mut in_state = Vec::new();
            let mut in_journals = Vec::new();
            for file in install_leftover_files(state, claimed) {
                let name = file.file_name().and_then(OsStr::to_str).unwrap().to_owned();
                if file.parent() == Some(state) {
                    in_state.push(name);
                } else {
                    assert_eq!(file.parent(), Some(journals.as_path()), "{file:?}");
                    in_journals.push(name);
                }
            }
            // ... and among every name the launcher's rules make, the leftovers are those and the
            // stagings of an install's, which a listing finds.
            for name in state_names() {
                let listed =
                    in_state.contains(&name) || is_staging_name(INSTALL_STAGING_PREFIX, &name);
                assert_eq!(
                    is_install_leftover(&name, claimed),
                    listed,
                    "{name}, claimed: {claimed}"
                );
            }
            for name in journal_names() {
                assert_eq!(
                    is_install_journal_leftover(&name),
                    in_journals.contains(&name),
                    "{name}"
                );
            }
            // The list of the disc's files and the launch settings are among them only while no
            // installation claims them.
            for file in [DISC_FILES, LAUNCH_SETTINGS] {
                assert_eq!(in_state.iter().any(|name| name == file), !claimed, "{file}");
            }
        }
    }

    #[test]
    fn launch_ini_and_its_pending_file_are_launcher_names() {
        assert_eq!(LAUNCH_SETTINGS, "launch.ini");
        assert_eq!(
            launcher_state_name(LAUNCH_SETTINGS),
            Some(StateName::LaunchSettings)
        );
        let pending = format!("{LAUNCH_SETTINGS}{PENDING_SUFFIX}");
        assert_eq!(launcher_state_name(&pending), Some(StateName::Pending));
        // Only those names, in exactly that letter case: anything else beside them is a later
        // launcher's or the player's.
        for name in [
            "Launch.ini",
            "LAUNCH.INI",
            "launch.ini.tmp",
            "launch.ini.pending.pending",
            "launch.ini.bak",
            "launch",
            "launch.json",
        ] {
            assert_eq!(launcher_state_name(name), None, "{name:?}");
        }
        assert!(
            FIXED_NAMES.contains(&(LAUNCH_SETTINGS, StateName::LaunchSettings)),
            "{FIXED_NAMES:?}"
        );
    }

    #[test]
    fn an_unclaimed_launch_ini_is_an_install_leftover() {
        let pending = format!("{LAUNCH_SETTINGS}{PENDING_SUFFIX}");
        // Written in the same step as the list of the disc's files, before the receipt, it goes
        // with that list: a leftover until something claims it for the installation, and its
        // pending file a leftover always.
        assert!(is_install_leftover(LAUNCH_SETTINGS, false));
        assert!(!is_install_leftover(LAUNCH_SETTINGS, true));
        assert!(is_install_leftover(&pending, false));
        assert!(is_install_leftover(&pending, true));

        let state = Path::new("state");
        let unclaimed = install_leftover_files(state, false);
        assert!(
            unclaimed.contains(&state.join(LAUNCH_SETTINGS)),
            "{unclaimed:?}"
        );
        assert!(unclaimed.contains(&state.join(&pending)), "{unclaimed:?}");
        let claimed = install_leftover_files(state, true);
        assert!(
            !claimed.contains(&state.join(LAUNCH_SETTINGS)),
            "{claimed:?}"
        );
        assert!(claimed.contains(&state.join(&pending)), "{claimed:?}");

        // A state folder that holds it, its pending file and the lock alone is one an install
        // left before its first journal; beside a receipt it is the installation's.
        let left = listed(&[LAUNCH_SETTINGS, &pending, LOCK_FILE]);
        assert!(abandoned_install(&left, None));
        let installed = listed(&[LAUNCH_SETTINGS, LOCK_FILE, RECEIPT_FILE]);
        assert!(!abandoned_install(&installed, None));
    }
}
