//! The installation's launch settings, `.gdl-launcher/launch.ini`: plain INI text the game reads
//! at start-up, of which the launcher owns a few keys and keeps every other line as it is.

use std::fs;
use std::io;
use std::path::{Path, PathBuf};
use std::slice;

use gdl_files::{FilesError, is_absent, read_bounded, write_text_atomic};
use gdl_release::{FIRST_SCHEMA, Platform, Version};

use crate::compat::{
    Access, MIN_LAUNCHER, MIN_LAUNCHER_KEY, SCHEMA_KEY, Stamp, access, later_stamp,
};
use crate::folder::{InstallFolder, LOCK_FILE, LockError, RECEIPT_FILE};
use crate::receipt::{ReceiptError, installed_launcher_name};

/// The settings file's name in the state folder.
pub const LAUNCH_SETTINGS: &str = "launch.ini";

/// The shape of what it holds.
pub const LAUNCH_SETTINGS_SCHEMA: u64 = 1;

/// The most bytes it may hold, on both sides.
pub const MAX_LAUNCH_SETTINGS_LEN: u64 = 64 << 10;

/// Whether a new installation keeps its game up to date by itself (the user's choice).
pub const AUTOMATIC_UPDATES_DEFAULT: bool = true;

/// The section of the file's stamp and of the program the game hands a start to.
const LAUNCHER_SECTION: &str = "launcher";

/// The section of how the game is kept up to date.
const UPDATES_SECTION: &str = "updates";

/// The key whose value `true` has the game hand a plain start to the launcher.
const AUTOMATIC_KEY: &str = "automatic";

/// The key that names the launcher copy the game starts, by its file name.
const PROGRAM_KEY: &str = "program";

/// The keys the launcher owns, each in its section, in the order it writes them.
const OWNED: [(&str, &str); 4] = [
    (LAUNCHER_SECTION, SCHEMA_KEY),
    (LAUNCHER_SECTION, MIN_LAUNCHER_KEY),
    (LAUNCHER_SECTION, PROGRAM_KEY),
    (UPDATES_SECTION, AUTOMATIC_KEY),
];

/// The sections that hold the owned keys, in the order the launcher writes them.
const OWNED_SECTIONS: [&str; 2] = [LAUNCHER_SECTION, UPDATES_SECTION];

/// The value that turns automatic updates on, in any ASCII case; any other leaves them off.
const ON: &str = "true";

/// The value the launcher writes for automatic updates off.
const OFF: &str = "false";

/// The mark a file may begin with, which a reading passes over and a rewrite keeps.
const BYTE_ORDER_MARK: char = '\u{feff}';

/// What a line, a section's name, a key and a value are trimmed of.
const BLANKS: [char; 2] = [' ', '\t'];

/// What a comment begins with, once its line is trimmed.
const COMMENT_MARKS: [char; 2] = [';', '#'];

/// The line end the launcher writes in a file that has none of its own.
const LINE_END: &str = "\n";

/// The line end that holds a carriage return of its own before the line feed.
const CRLF: &str = "\r\n";

/// What may end a line's text while nothing follows it, and is then part of it.
const CARRIAGE_RETURN: char = '\r';

/// Launch settings as read: every line, for a rewrite that keeps the rest.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct LaunchSettings {
    /// Whether the text began with a byte order mark.
    marked: bool,
    /// The lines after it, in order.
    lines: Vec<Line>,
}

/// One line of the file as read.
#[derive(Clone, Debug, PartialEq, Eq)]
struct Line {
    /// The line without its line end.
    text: String,
    /// Its line end: `\r\n`, `\n`, or nothing for a last line that has none.
    end: &'static str,
    /// What it holds.
    kind: LineKind,
}

/// What a line holds, by the grammar both the launcher and the game read the file with.
#[derive(Clone, Debug, PartialEq, Eq)]
enum LineKind {
    /// A blank line or a comment.
    Passed,
    /// `[name]`: opens the section `name`, trimmed.
    Section(String),
    /// `key = value`, both trimmed, in the section last opened.
    Entry {
        /// The text before the first `=`.
        key: String,
        /// The text after it.
        value: String,
    },
    /// Anything else, passed over: a line with no `=`, an empty key or an empty section name.
    Malformed,
}

impl LineKind {
    /// What `line`, without its line end, holds.
    fn of(line: &str) -> LineKind {
        let line = line.trim_matches(BLANKS);
        if line.is_empty() || line.starts_with(COMMENT_MARKS) {
            return LineKind::Passed;
        }
        if let Some(name) = line
            .strip_prefix('[')
            .and_then(|rest| rest.strip_suffix(']'))
        {
            let name = name.trim_matches(BLANKS);
            return if name.is_empty() {
                LineKind::Malformed
            } else {
                LineKind::Section(name.to_owned())
            };
        }
        match line.split_once('=') {
            Some((key, value)) if !key.trim_matches(BLANKS).is_empty() => LineKind::Entry {
                key: key.trim_matches(BLANKS).to_owned(),
                value: value.trim_matches(BLANKS).to_owned(),
            },
            _ => LineKind::Malformed,
        }
    }
}

/// A file's lines, each with the name of the section it lies in: the empty name before the first
/// section, and a section's own name for its header. It runs forwards only, since a line's
/// section is the one last opened before it.
struct Sectioned<'a> {
    /// The lines not yet given.
    lines: slice::Iter<'a, Line>,
    /// The section last opened.
    section: &'a str,
}

impl<'a> Iterator for Sectioned<'a> {
    type Item = (&'a str, &'a Line);

    fn next(&mut self) -> Option<Self::Item> {
        let line = self.lines.next()?;
        if let LineKind::Section(name) = &line.kind {
            self.section = name.as_str();
        }
        Some((self.section, line))
    }
}

impl LaunchSettings {
    /// Reads `text` with the grammar the game reads it with. A byte order mark at the start is
    /// passed over, and LF and CRLF both end a line. Each line is trimmed of spaces and tabs; a
    /// blank one, or one beginning with `;` or `#`, is passed over; `[name]` opens the section
    /// `name`; otherwise the text before the first `=` is a key and the rest its value, both
    /// trimmed, in the section last opened. Anything else, such as a line with no `=`, an empty
    /// key or an empty section name, is malformed and passed over. Names compare ignoring ASCII
    /// case, and the last of a repeated key counts.
    pub fn parse(text: &str) -> LaunchSettings {
        let (marked, mut rest) = match text.strip_prefix(BYTE_ORDER_MARK) {
            Some(rest) => (true, rest),
            None => (false, text),
        };
        let mut lines = Vec::new();
        while !rest.is_empty() {
            let (line, end, next) = match rest.split_once('\n') {
                Some((line, next)) => match line.strip_suffix(CARRIAGE_RETURN) {
                    Some(line) => (line, CRLF, next),
                    None => (line, "\n", next),
                },
                None => (rest, "", ""),
            };
            lines.push(Line {
                text: line.to_owned(),
                end,
                kind: LineKind::of(line),
            });
            rest = next;
        }
        LaunchSettings { marked, lines }
    }

    /// Whether the settings turn automatic updates on: `true` only when written `true`.
    pub fn automatic_updates(&self) -> bool {
        self.value(UPDATES_SECTION, AUTOMATIC_KEY)
            .is_some_and(|value| value.eq_ignore_ascii_case(ON))
    }

    /// Whether the game of an installation for `platform` hands its plain starts to the launcher
    /// by these settings, as the game reads them: automatic updates on, and `[launcher] program`
    /// naming the platform's installed launcher copy, ignoring ASCII case on Windows, whose file
    /// names do, and exactly elsewhere. A platform [`hands_off`] does not name hands nothing off,
    /// whatever its settings say.
    pub fn hands_off_to(&self, platform: Platform) -> bool {
        let launcher = installed_launcher_name(platform);
        self.automatic_updates()
            && self
                .value(LAUNCHER_SECTION, PROGRAM_KEY)
                .is_some_and(|program| match platform {
                    Platform::WindowsX64 => program.eq_ignore_ascii_case(launcher),
                    _ => program == launcher,
                })
    }

    /// What this launcher may do with the file: a later schema or minLauncher makes it read-only.
    /// So does a value of either that is no schema or version, which a later launcher may write;
    /// a key the file does not give counts as this launcher writes it.
    pub fn access(&self, running: &Version) -> Access {
        self.stamp().map_or(Access::ReadOnly, |stamp| {
            access(&stamp, LAUNCH_SETTINGS_SCHEMA, running)
        })
    }

    /// The file with only `[updates] automatic` (and the `[launcher]` keys) changed.
    ///
    /// The launcher's own keys are written `key = value`: the schema, the lowest launcher allowed
    /// to change the file, `program` and `automatic`. Each line of one of them is replaced, keeping
    /// its line end, and a key the file lacks is added after the last header or key of its
    /// section, or with its section at the end of the file, after a blank line. Every other line,
    /// and a byte order mark at the start, is kept byte for byte, but for a line end given to a
    /// last line that had none when a line follows it: CRLF when that line ends in a carriage
    /// return, which stays part of it, else the line end added lines take. Added lines end as the
    /// file's first line does, or with LF.
    pub fn with_automatic_updates(&self, on: bool, program: &str) -> String {
        let schema = LAUNCH_SETTINGS_SCHEMA.to_string();
        let values = [
            schema.as_str(),
            MIN_LAUNCHER,
            program,
            if on { ON } else { OFF },
        ];
        let owned_line = |section: &str, line: &Line| match &line.kind {
            LineKind::Entry { key, .. } => owned_key(section, key),
            _ => None,
        };
        // Which owned keys the file gives, and after which line each owned section takes those it
        // lacks.
        let mut held = [false; OWNED.len()];
        let mut last_of = [None; OWNED_SECTIONS.len()];
        for (index, (section, line)) in self.sectioned().enumerate() {
            if let Some(key) = owned_line(section, line) {
                held[key] = true;
            }
            if matches!(line.kind, LineKind::Section(_) | LineKind::Entry { .. })
                && let Some(owned) = owned_section(section)
            {
                last_of[owned] = Some(index);
            }
        }
        let end = self
            .lines
            .iter()
            .map(|line| line.end)
            .find(|end| !end.is_empty())
            .unwrap_or(LINE_END);
        let mut written = Written {
            // Each owned key, and for each owned section a header and the blank line before it.
            lines: Vec::with_capacity(self.lines.len() + OWNED.len() + 2 * OWNED_SECTIONS.len()),
            end,
        };
        for (index, (section, line)) in self.sectioned().enumerate() {
            let text = match owned_line(section, line) {
                Some(key) => entry_line(key, &values),
                None => line.text.clone(),
            };
            written.lines.push((text, line.end));
            for owned in (0..OWNED_SECTIONS.len()).filter(|&owned| last_of[owned] == Some(index)) {
                for key in lacking(owned, &held) {
                    written.push(entry_line(key, &values));
                }
            }
        }
        for (owned, section) in OWNED_SECTIONS.into_iter().enumerate() {
            if last_of[owned].is_some() {
                continue;
            }
            let after_text = written
                .lines
                .last()
                .is_some_and(|(text, _)| !text.trim_matches(BLANKS).is_empty());
            if after_text {
                written.push(String::new());
            }
            written.push(format!("[{section}]"));
            for key in lacking(owned, &held) {
                written.push(entry_line(key, &values));
            }
        }
        let mut text = String::new();
        if self.marked {
            text.push(BYTE_ORDER_MARK);
        }
        for (line, end) in &written.lines {
            text.push_str(line);
            text.push_str(end);
        }
        text
    }

    /// A new installation's text.
    pub fn fresh(program: &str, on: bool) -> String {
        LaunchSettings::parse("").with_automatic_updates(on, program)
    }

    /// The lines with the section each lies in.
    fn sectioned(&self) -> Sectioned<'_> {
        Sectioned {
            lines: self.lines.iter(),
            section: "",
        }
    }

    /// The value of `key` in `section`, names compared ignoring ASCII case: the last the file
    /// gives, or `None` when it gives none.
    fn value(&self, section: &str, key: &str) -> Option<&str> {
        self.sectioned()
            .filter_map(|(found_in, line)| match &line.kind {
                LineKind::Entry { key: found, value }
                    if found_in.eq_ignore_ascii_case(section)
                        && found.eq_ignore_ascii_case(key) =>
                {
                    Some(value.as_str())
                }
                _ => None,
            })
            .last()
    }

    /// The file's stamp, a key it does not give taken as this launcher writes it; `None` when it
    /// gives a schema that is not all digits or is under the first, or a lowest launcher that is
    /// no semantic version.
    fn stamp(&self) -> Option<Stamp> {
        let schema = match self.value(LAUNCHER_SECTION, SCHEMA_KEY) {
            None => LAUNCH_SETTINGS_SCHEMA,
            Some(text) if !text.is_empty() && text.bytes().all(|byte| byte.is_ascii_digit()) => {
                text.parse().ok().filter(|&schema| schema >= FIRST_SCHEMA)?
            }
            Some(_) => return None,
        };
        let min_launcher = self
            .value(LAUNCHER_SECTION, MIN_LAUNCHER_KEY)
            .unwrap_or(MIN_LAUNCHER);
        let min_launcher = Version::parse(min_launcher).ok()?;
        Some(Stamp {
            schema,
            min_launcher,
        })
    }

    /// What a refusal shows of the file's stamp: each key's value as the file gives it, cut short
    /// when it is long.
    fn stamp_shown(&self) -> Box<str> {
        later_stamp(
            LAUNCH_SETTINGS,
            self.value(LAUNCHER_SECTION, SCHEMA_KEY),
            self.value(LAUNCHER_SECTION, MIN_LAUNCHER_KEY),
        )
    }
}

/// The lines of a file being written, each with its line end.
struct Written {
    /// The lines so far.
    lines: Vec<(String, &'static str)>,
    /// The line end of a line the launcher adds.
    end: &'static str,
}

impl Written {
    /// Adds `line` with the launcher's line end, first ending the line before it when it had none:
    /// with CRLF when that line ends in a carriage return, which a line feed alone would take into
    /// the line end and out of the line.
    fn push(&mut self, line: String) {
        if let Some((text, end)) = self.lines.last_mut()
            && end.is_empty()
        {
            *end = if text.ends_with(CARRIAGE_RETURN) {
                CRLF
            } else {
                self.end
            };
        }
        self.lines.push((line, self.end));
    }
}

/// Which of [`OWNED`] `key` in `section` is, names compared ignoring ASCII case.
fn owned_key(section: &str, key: &str) -> Option<usize> {
    OWNED.iter().position(|&(owned_section, owned_key)| {
        owned_section.eq_ignore_ascii_case(section) && owned_key.eq_ignore_ascii_case(key)
    })
}

/// Which of [`OWNED_SECTIONS`] `section` is, ignoring ASCII case.
fn owned_section(section: &str) -> Option<usize> {
    OWNED_SECTIONS
        .iter()
        .position(|owned| owned.eq_ignore_ascii_case(section))
}

/// The keys of [`OWNED`] in the section `OWNED_SECTIONS[owned]` that `held` says the file lacks.
fn lacking(owned: usize, held: &[bool; OWNED.len()]) -> impl Iterator<Item = usize> + '_ {
    OWNED
        .iter()
        .enumerate()
        .filter(move |&(key, &(section, _))| section == OWNED_SECTIONS[owned] && !held[key])
        .map(|(key, _)| key)
}

/// The line the launcher writes for the owned key `key`, of [`OWNED`], given `values` in that
/// order.
fn entry_line(key: usize, values: &[&str; OWNED.len()]) -> String {
    format!("{} = {}", OWNED[key].1, values[key])
}

/// The installation's settings, `None` when the file is absent.
///
/// The file is read to [`MAX_LAUNCH_SETTINGS_LEN`] bytes, through no link: one larger is
/// [`FilesError::TooLarge`], and a link on its path [`FilesError::Link`], both under
/// [`LaunchSettingsError::Files`]. A file that is not all UTF-8 text is read with U+FFFD in place
/// of what is not, which moves no line end, `=`, bracket or ASCII name the game finds in it;
/// [`set_automatic_updates`] never rewrites such a file.
pub fn read_launch_settings(
    folder: &InstallFolder,
) -> Result<Option<LaunchSettings>, LaunchSettingsError> {
    let bytes = read_settings_bytes(&settings_path(folder))?;
    Ok(bytes.map(|bytes| LaunchSettings::parse(&String::from_utf8_lossy(&bytes))))
}

/// Sets automatic updates under the installation's lock, taken without waiting, in an
/// installation this launcher made and may change; never makes the state folder.
///
/// The installation is read through its receipt first, so that a folder this launcher may not
/// change is refused before its lock is taken, which would make the lock file, and again once the
/// lock is held: a receipt that cannot be read is [`LaunchSettingsError::Receipt`], and one a later
/// launcher wrote [`LaunchSettingsError::NewerLauncher`]. Another job's hold is
/// [`LockError::Busy`], whatever the receipt says while that job changes the installation. The
/// settings, read as [`read_launch_settings`] reads them, are then rewritten as
/// [`LaunchSettings::with_automatic_updates`] writes them, with this installation's launcher copy
/// as the program, or made new as [`LaunchSettings::fresh`] makes them when absent, through a
/// pending file that one rename puts in their place. A file a later launcher stamped is
/// [`LaunchSettingsError::NewerLauncher`], and one that is not UTF-8 text [`FilesError::Io`] with
/// [`io::ErrorKind::InvalidData`]; either is left as it is.
pub fn set_automatic_updates(
    folder: &InstallFolder,
    running: &Version,
    on: bool,
) -> Result<(), LaunchSettingsError> {
    changeable(folder, running).map_err(|refused| busy_instead(folder, refused))?;
    let _lock = folder.lock().map_err(LaunchSettingsError::Lock)?;
    let program = installed_launcher_name(changeable(folder, running)?);
    let path = settings_path(folder);
    let text = match read_settings_bytes(&path)? {
        None => LaunchSettings::fresh(program, on),
        Some(bytes) => {
            let text = String::from_utf8(bytes).map_err(|_| not_text(&path))?;
            let settings = LaunchSettings::parse(&text);
            if settings.access(running) == Access::ReadOnly {
                return Err(LaunchSettingsError::NewerLauncher {
                    found: settings.stamp_shown(),
                });
            }
            settings.with_automatic_updates(on, program)
        }
    };
    write_text_atomic(&path, &text, MAX_LAUNCH_SETTINGS_LEN).map_err(LaunchSettingsError::Files)
}

/// Whether the game of an installation for `platform` hands its plain starts to the launcher:
/// Windows only, until the Linux entry program passes the hand-off through.
pub const fn hands_off(platform: Platform) -> bool {
    matches!(platform, Platform::WindowsX64)
}

/// The platform of the installation at `folder` when this launcher may change it.
fn changeable(folder: &InstallFolder, running: &Version) -> Result<Platform, LaunchSettingsError> {
    let game = folder
        .installed(running)
        .map_err(LaunchSettingsError::Receipt)?;
    match game.access {
        Access::Writable => Ok(game.build_info.platform),
        Access::ReadOnly => Err(LaunchSettingsError::NewerLauncher {
            found: later_stamp(
                RECEIPT_FILE,
                Some(&game.stamp.schema.to_string()),
                Some(&game.stamp.min_launcher.to_string()),
            ),
        }),
    }
}

/// `refused`, what the installation at `folder` was refused for before its lock was taken, or
/// [`LockError::Busy`] when another job holds the lock: a job in the middle of changing the
/// installation leaves its files and its receipt disagreeing until it is done. The lock is tried
/// only where its file already stands, since taking it would otherwise make that file.
fn busy_instead(folder: &InstallFolder, refused: LaunchSettingsError) -> LaunchSettingsError {
    let lock_file = folder.state_dir().join(LOCK_FILE);
    let stands = fs::symlink_metadata(&lock_file).is_ok_and(|metadata| metadata.is_file());
    if stands && matches!(folder.lock(), Err(LockError::Busy)) {
        LaunchSettingsError::Lock(LockError::Busy)
    } else {
        refused
    }
}

/// Where `folder` keeps its launch settings.
fn settings_path(folder: &InstallFolder) -> PathBuf {
    folder.state_dir().join(LAUNCH_SETTINGS)
}

/// The bytes of the settings file at `path`, `None` when nothing is there.
fn read_settings_bytes(path: &Path) -> Result<Option<Vec<u8>>, LaunchSettingsError> {
    match read_bounded(path, MAX_LAUNCH_SETTINGS_LEN) {
        Ok(bytes) => Ok(Some(bytes)),
        Err(FilesError::Io { source, .. }) if is_absent(&source) => Ok(None),
        Err(error) => Err(LaunchSettingsError::Files(error)),
    }
}

/// The refusal of the settings file at `path` for holding bytes that are not UTF-8 text, which a
/// rewrite could not keep as they are.
fn not_text(path: &Path) -> LaunchSettingsError {
    LaunchSettingsError::Files(FilesError::Io {
        path: path.to_path_buf(),
        source: io::Error::new(io::ErrorKind::InvalidData, "not UTF-8 text"),
    })
}

/// Why the settings could not be read or changed, as technical detail for logs. What a player
/// reads is chosen from it elsewhere.
#[derive(Debug, thiserror::Error)]
pub enum LaunchSettingsError {
    /// The installation's lock was not taken: another job holds it, or the state folder or the
    /// lock file is refused.
    #[error(transparent)]
    Lock(LockError),
    /// The installation cannot be read through its receipt.
    #[error(transparent)]
    Receipt(ReceiptError),
    /// A later launcher's stamp stands on the receipt, which closes the installation to this
    /// launcher, or on the settings file, which closes that file: a later schema, or a later
    /// lowest launcher allowed to change it.
    #[error("{found} was written by a later launcher; this launcher changes nothing")]
    NewerLauncher {
        /// The file and the stamp it gives.
        found: Box<str>,
    },
    /// The settings file could not be read or written: a link on its path, more bytes than it
    /// may hold, text that is not UTF-8, or the system's refusal.
    #[error(transparent)]
    Files(FilesError),
}

impl LaunchSettingsError {
    /// The failure's stable machine name, in camelCase, for reports and logs: the lock's, the
    /// receipt's or the file operation's own where one of theirs failed.
    pub fn rule(&self) -> &'static str {
        match self {
            LaunchSettingsError::Lock(error) => error.rule(),
            LaunchSettingsError::Receipt(error) => error.rule(),
            LaunchSettingsError::NewerLauncher { .. } => "newerLauncher",
            LaunchSettingsError::Files(error) => error.rule(),
        }
    }
}

#[cfg(test)]
mod tests {
    use std::collections::{BTreeMap, BTreeSet};
    use std::fmt::Debug;
    use std::fs;
    use std::io;
    use std::path::{Path, PathBuf};

    use gdl_files::FilesError;
    use gdl_fixtures::{
        InstallFixture, RuntimeFiles, backdate, folder_names, link_folder, snapshot,
        symlink_file_where_allowed,
    };
    use gdl_release::{Platform, Version};
    use serde::Deserialize;
    use serde_json::json;
    use tempfile::TempDir;

    use super::{
        AUTOMATIC_KEY, AUTOMATIC_UPDATES_DEFAULT, LAUNCH_SETTINGS, LAUNCH_SETTINGS_SCHEMA,
        LAUNCHER_SECTION, LaunchSettings, LaunchSettingsError, LineKind, MAX_LAUNCH_SETTINGS_LEN,
        MIN_LAUNCHER_KEY, OWNED, PROGRAM_KEY, SCHEMA_KEY, UPDATES_SECTION, hands_off,
        read_launch_settings, set_automatic_updates,
    };
    use crate::compat::{Access, MIN_LAUNCHER};
    use crate::folder::{InstallFolder, LOCK_FILE, LockError, RECEIPT_FILE, STATE_DIR};
    use crate::handover::AFTER_GAME_OPTION;
    use crate::launch::STARTED_BY_LAUNCHER;
    use crate::payload::BUILD_INFO;
    use crate::receipt::{ReceiptError, installed_launcher_name};
    use crate::test_platform::this_platform;

    /// The cases the game's own reader is held to as well, and the names both sides spell.
    const VECTORS: &str = include_str!(concat!(
        env!("CARGO_MANIFEST_DIR"),
        "/../../../../tests/scripts/data/launcher/launch-ini-vectors.json"
    ));

    /// The most bytes an error may take, so that returning one by value stays cheap.
    const MOST_ERROR_BYTES: usize = 128;

    /// The shared file. An unknown key is refused, so nothing in it goes untested here.
    #[derive(Deserialize)]
    #[serde(deny_unknown_fields)]
    struct Vectors {
        /// The names the launcher and the game both spell, by what each names.
        names: BTreeMap<String, String>,
        /// The limits both sides keep, by what each limits.
        limits: BTreeMap<String, u64>,
        /// The reading cases.
        cases: Vec<Case>,
    }

    /// A file's text and what the grammar finds in it.
    #[derive(Deserialize)]
    #[serde(deny_unknown_fields)]
    struct Case {
        /// What the case shows.
        name: String,
        /// The file's text.
        text: String,
        /// Every key the file gives, as `section.key`, the section empty before the first one, with
        /// its value: the last of a repeated key's.
        values: BTreeMap<String, String>,
        /// How many of its lines are malformed.
        malformed: usize,
        /// Whether the game hands a plain start to the launcher.
        automatic: bool,
    }

    fn vectors() -> Vectors {
        serde_json::from_str(VECTORS).expect("the shared vectors have the shape read here")
    }

    /// The shared case named `name`.
    fn shared_case(name: &str) -> Case {
        vectors()
            .cases
            .into_iter()
            .find(|case| case.name == name)
            .unwrap_or_else(|| panic!("the shared vectors have no case {name:?}"))
    }

    /// The version the tests run the launcher as: the first launcher's.
    fn running() -> Version {
        Version::parse(MIN_LAUNCHER).unwrap()
    }

    /// Every key `settings` give, by `section.key` in lower case, with its value: the last of a
    /// repeated key's.
    fn entries(settings: &LaunchSettings) -> BTreeMap<String, String> {
        let mut entries = BTreeMap::new();
        for (section, line) in settings.sectioned() {
            if let LineKind::Entry { key, value } = &line.kind {
                entries.insert(
                    format!("{section}.{key}").to_ascii_lowercase(),
                    value.clone(),
                );
            }
        }
        entries
    }

    /// What [`entries`] gives of `settings` but the launcher's own keys.
    fn not_owned(settings: &LaunchSettings) -> BTreeMap<String, String> {
        let mut entries = entries(settings);
        for (section, key) in OWNED {
            entries.remove(&format!("{section}.{key}").to_ascii_lowercase());
        }
        entries
    }

    /// How many of the lines of `settings` are malformed.
    fn malformed(settings: &LaunchSettings) -> usize {
        settings
            .lines
            .iter()
            .filter(|line| line.kind == LineKind::Malformed)
            .count()
    }

    /// Checks that `result` refused the settings file at `at` as larger than it may be.
    #[track_caller]
    fn assert_too_large<T: Debug>(result: Result<T, LaunchSettingsError>, at: &Path) {
        match result {
            Err(LaunchSettingsError::Files(FilesError::TooLarge { path, limit })) => {
                assert_eq!(path, at);
                assert_eq!(limit, MAX_LAUNCH_SETTINGS_LEN);
            }
            other => panic!("{other:?}"),
        }
    }

    /// Checks that `result` refused the link at `at`.
    #[track_caller]
    fn assert_link<T: Debug>(result: Result<T, LaunchSettingsError>, at: &Path) {
        match result {
            Err(LaunchSettingsError::Files(FilesError::Link { path })) => assert_eq!(path, at),
            other => panic!("{other:?}"),
        }
    }

    /// An installation as the launcher leaves one, of the standard runtime for this platform, in a
    /// folder of the test's own.
    struct Installed {
        /// The folder the installation lies in, with room beside it.
        dir: TempDir,
        /// What the installation was laid out from.
        fixture: InstallFixture,
        /// The installation.
        folder: InstallFolder,
    }

    impl Installed {
        fn new() -> Installed {
            let dir = tempfile::tempdir().unwrap();
            let root = dir.path().join("install");
            let runtime = RuntimeFiles::standard(this_platform().as_str(), MIN_LAUNCHER);
            let fixture = InstallFixture::write(&root, runtime).unwrap();
            let folder = InstallFolder::at(&root).unwrap();
            Installed {
                dir,
                fixture,
                folder,
            }
        }

        /// Where the installation keeps its launch settings.
        fn settings(&self) -> PathBuf {
            self.folder.state_dir().join(LAUNCH_SETTINGS)
        }

        /// Sets automatic updates as the launcher the tests run as.
        fn set(&self, on: bool) -> Result<(), LaunchSettingsError> {
            set_automatic_updates(&self.folder, &running(), on)
        }

        /// What the installation's state folder holds.
        fn state_names(&self) -> Vec<String> {
            folder_names(&self.folder.state_dir()).unwrap()
        }
    }

    #[test]
    fn the_vectors_parse_as_the_game_reads_them() {
        let cases = vectors().cases;
        assert!(cases.len() >= 20, "{} cases", cases.len());
        let mut names = BTreeSet::new();
        for case in &cases {
            let what = &case.name;
            assert!(names.insert(what.as_str()), "{what} is named twice");
            let settings = LaunchSettings::parse(&case.text);
            for (name, value) in &case.values {
                let (section, key) = name
                    .split_once('.')
                    .unwrap_or_else(|| panic!("{what}: {name:?} is no section.key"));
                assert_eq!(
                    settings.value(section, key),
                    Some(value.as_str()),
                    "{what}: {name}"
                );
                // Names compare ignoring ASCII case.
                let section = section.to_ascii_uppercase();
                let key = key.to_ascii_uppercase();
                assert_eq!(
                    settings.value(&section, &key),
                    Some(value.as_str()),
                    "{what}: {name} in capitals"
                );
            }
            let listed: BTreeMap<String, String> = case
                .values
                .iter()
                .map(|(name, value)| (name.to_ascii_lowercase(), value.clone()))
                .collect();
            assert_eq!(entries(&settings), listed, "{what}");
            assert_eq!(malformed(&settings), case.malformed, "{what}");
            assert_eq!(settings.automatic_updates(), case.automatic, "{what}");
        }
    }

    #[test]
    fn the_game_hands_off_by_the_setting_and_the_launcher_it_names() {
        // Every shared case, as the game's own hand-off is held to them: on when automatic updates
        // are, and the program is the platform's launcher copy, ignoring ASCII case on Windows.
        let windows = installed_launcher_name(Platform::WindowsX64);
        let linux = installed_launcher_name(Platform::LinuxX64);
        for case in vectors().cases {
            let what = &case.name;
            let settings = LaunchSettings::parse(&case.text);
            let program = case.values.get("launcher.program");
            assert_eq!(
                settings.hands_off_to(Platform::WindowsX64),
                case.automatic
                    && program.is_some_and(|program| program.eq_ignore_ascii_case(windows)),
                "{what}"
            );
            assert_eq!(
                settings.hands_off_to(Platform::LinuxX64),
                case.automatic && program.is_some_and(|program| program == linux),
                "{what}"
            );
        }
        // The program in other letter case, another program, none, and the setting off.
        for (text, on_windows, on_linux) in [
            (
                "[launcher]\nprogram = GAUNTLETDARKLEGACY-LAUNCHER.EXE\n[updates]\nautomatic = true\n",
                true,
                false,
            ),
            (
                "[launcher]\nprogram = gauntletdarklegacy-launcher\n[updates]\nautomatic = true\n",
                false,
                false,
            ),
            (
                "[launcher]\nprogram = other.exe\n[updates]\nautomatic = true\n",
                false,
                false,
            ),
            ("[updates]\nautomatic = true\n", false, false),
        ] {
            let settings = LaunchSettings::parse(text);
            assert!(settings.automatic_updates(), "{text:?}");
            assert_eq!(
                settings.hands_off_to(Platform::WindowsX64),
                on_windows,
                "{text:?}"
            );
            assert_eq!(
                settings.hands_off_to(Platform::LinuxX64),
                on_linux,
                "{text:?}"
            );
        }
        for platform in Platform::ALL {
            let fresh = LaunchSettings::fresh(installed_launcher_name(platform), true);
            assert!(
                LaunchSettings::parse(&fresh).hands_off_to(platform),
                "{platform:?}"
            );
            let off = LaunchSettings::fresh(installed_launcher_name(platform), false);
            assert!(
                !LaunchSettings::parse(&off).hands_off_to(platform),
                "{platform:?}"
            );
        }
    }

    #[test]
    fn a_rewrite_keeps_unknown_sections_keys_and_comments() {
        let windows = installed_launcher_name(Platform::WindowsX64);
        let linux = installed_launcher_name(Platform::LinuxX64);
        let rewritten = |given: &str, on, program| {
            LaunchSettings::parse(given).with_automatic_updates(on, program)
        };

        // Only the owned key's line changes, its spelling and spacing with its value: comments, a
        // key before any section, unknown keys and sections, a malformed line and blank lines
        // stay as they were.
        let given = "; Settings the game reads at start-up.\ntop = level\n[launcher]\nschema = 1\n\
                     minLauncher = 1.0.0-beta\nprogram = GauntletDarkLegacy-Launcher.exe\n\
                     future = kept\n\n[Updates]\n  Automatic=TRUE   \nchannel = stable\n\
                     this line has no equals\n\n[display]\n# a comment\nwidth = 640\n";
        let expected = given.replace("  Automatic=TRUE   \n", "automatic = false\n");
        assert_eq!(rewritten(given, false, windows), expected);

        // Keys a section lacks follow its last key, before what comes after it; a section the
        // file lacks comes at its end, after a blank line. It is the shared case of a rewritten
        // file.
        let given = "[updates]\nchannel = stable\n; what follows is the display's\n\n\
                     [display]\nwidth = 640\nthis line has no equals\n";
        let expected = "[updates]\nchannel = stable\nautomatic = true\n\
                        ; what follows is the display's\n\n[display]\nwidth = 640\n\
                        this line has no equals\n\n[launcher]\nschema = 1\n\
                        minLauncher = 1.0.0-beta\nprogram = GauntletDarkLegacy-Launcher.exe\n";
        assert_eq!(rewritten(given, true, windows), expected);
        assert_eq!(
            shared_case("a rewritten file with unknown lines").text,
            expected
        );

        // A byte order mark, CRLF line ends and a last line without one are kept, every line of a
        // repeated owned key is replaced, and added lines end as the file's lines do.
        let given = "\u{feff}[launcher]\r\nprogram = other.exe\r\nPROGRAM = other2.exe\r\n\
                     [updates]\r\nautomatic = true";
        let expected = "\u{feff}[launcher]\r\nprogram = GauntletDarkLegacy-Launcher\r\n\
                        program = GauntletDarkLegacy-Launcher\r\nschema = 1\r\n\
                        minLauncher = 1.0.0-beta\r\n[updates]\r\nautomatic = false";
        assert_eq!(rewritten(given, false, linux), expected);

        // A last line without a line end gets one when a line follows it.
        let given = "[display]\r\nwidth = 640";
        let expected = "[display]\r\nwidth = 640\r\n\r\n[launcher]\r\nschema = 1\r\n\
                        minLauncher = 1.0.0-beta\r\nprogram = GauntletDarkLegacy-Launcher.exe\r\n\
                        \r\n[updates]\r\nautomatic = true\r\n";
        assert_eq!(rewritten(given, true, windows), expected);

        // A carriage return that ends a last line without a line end stays part of it when a
        // line follows: the line takes a CRLF of its own, whatever the file's line end.
        let given = "[display]\nwidth = 640\r";
        let expected = "[display]\nwidth = 640\r\r\n\n[launcher]\nschema = 1\n\
                        minLauncher = 1.0.0-beta\nprogram = GauntletDarkLegacy-Launcher.exe\n\
                        \n[updates]\nautomatic = true\n";
        assert_eq!(rewritten(given, true, windows), expected);
        assert_eq!(
            LaunchSettings::parse(expected).value("display", "width"),
            Some("640\r")
        );

        // A key missing from a section the file opens twice goes into the last, and a blank line
        // already at the end is not doubled.
        let given = "[updates]\nchannel = stable\n[other]\n[UPDATES]\nmore = 1\n\n";
        let expected = "[updates]\nchannel = stable\n[other]\n[UPDATES]\nmore = 1\n\
                        automatic = true\n\n[launcher]\nschema = 1\nminLauncher = 1.0.0-beta\n\
                        program = GauntletDarkLegacy-Launcher.exe\n";
        assert_eq!(rewritten(given, true, windows), expected);

        // Whatever each shared case holds, a rewrite reads back with the launcher's keys as it
        // wrote them and every other key and malformed line as they were, and writing it again
        // changes nothing.
        let running = running();
        for case in vectors().cases {
            let what = &case.name;
            let before = LaunchSettings::parse(&case.text);
            for on in [true, false] {
                for program in [windows, linux] {
                    let text = before.with_automatic_updates(on, program);
                    let after = LaunchSettings::parse(&text);
                    assert_eq!(after.automatic_updates(), on, "{what}");
                    assert_eq!(
                        after.value(LAUNCHER_SECTION, PROGRAM_KEY),
                        Some(program),
                        "{what}"
                    );
                    assert_eq!(
                        after.value(LAUNCHER_SECTION, SCHEMA_KEY),
                        Some("1"),
                        "{what}"
                    );
                    assert_eq!(
                        after.value(LAUNCHER_SECTION, MIN_LAUNCHER_KEY),
                        Some(MIN_LAUNCHER),
                        "{what}"
                    );
                    assert_eq!(after.access(&running), Access::Writable, "{what}");
                    assert_eq!(not_owned(&after), not_owned(&before), "{what}");
                    assert_eq!(malformed(&after), malformed(&before), "{what}");
                    assert_eq!(after.with_automatic_updates(on, program), text, "{what}");
                }
            }
        }
    }

    #[test]
    fn fresh_text_is_the_exact_format() {
        // The user's choice: a new installation keeps its game up to date.
        const { assert!(AUTOMATIC_UPDATES_DEFAULT) };
        let windows = LaunchSettings::fresh(
            installed_launcher_name(Platform::WindowsX64),
            AUTOMATIC_UPDATES_DEFAULT,
        );
        assert_eq!(
            windows,
            "[launcher]\nschema = 1\nminLauncher = 1.0.0-beta\n\
             program = GauntletDarkLegacy-Launcher.exe\n\n[updates]\nautomatic = true\n"
        );
        assert_eq!(
            LaunchSettings::fresh(installed_launcher_name(Platform::LinuxX64), false),
            "[launcher]\nschema = 1\nminLauncher = 1.0.0-beta\n\
             program = GauntletDarkLegacy-Launcher\n\n[updates]\nautomatic = false\n"
        );
        assert_eq!(LAUNCH_SETTINGS_SCHEMA, 1);
        assert_eq!(MIN_LAUNCHER, "1.0.0-beta");
        // UTF-8 without a mark, LF line ends, no comment, and a line end after the last line.
        assert!(windows.is_ascii());
        assert!(!windows.contains(['\r', ';', '#']));
        assert!(windows.ends_with('\n'));
        // It is the shared fresh case, and reads back as it was written.
        assert_eq!(shared_case("a fresh file").text, windows);
        let read = LaunchSettings::parse(&windows);
        assert!(read.automatic_updates());
        assert_eq!(read.access(&running()), Access::Writable);
    }

    #[test]
    fn a_later_schema_or_min_launcher_is_read_only() {
        let first = running();
        let later = Version::parse("1.0.1").unwrap();
        let fresh = LaunchSettings::fresh(installed_launcher_name(Platform::WindowsX64), true);
        let writable = Access::Writable;
        let read_only = Access::ReadOnly;
        for (what, text, running, expected) in [
            ("a fresh file", fresh.as_str(), &first, writable),
            ("an empty file", "", &first, writable),
            (
                "no stamp",
                "[updates]\nautomatic = true\n",
                &first,
                writable,
            ),
            (
                "a later schema",
                "[launcher]\nschema = 2\n",
                &first,
                read_only,
            ),
            (
                "a later schema in capitals",
                "[LAUNCHER]\nSCHEMA = 2\n",
                &first,
                read_only,
            ),
            (
                "a later launcher",
                "[launcher]\nminLauncher = 1.0.1\n",
                &first,
                read_only,
            ),
            (
                "the release after the prerelease",
                "[launcher]\nminLauncher = 1.0.0\n",
                &first,
                read_only,
            ),
            (
                "the launcher it asks for",
                "[launcher]\nminLauncher = 1.0.1\n",
                &later,
                writable,
            ),
            (
                "an earlier launcher",
                "[launcher]\nminLauncher = 0.1.0-alpha.3\n",
                &first,
                writable,
            ),
            (
                "its own version with build metadata",
                "[launcher]\nminLauncher = 1.0.0-beta+build.7\n",
                &first,
                writable,
            ),
            ("schema 0", "[launcher]\nschema = 0\n", &first, read_only),
            (
                "schema 0 in two digits",
                "[launcher]\nschema = 00\n",
                &first,
                read_only,
            ),
            (
                "a schema that is a word",
                "[launcher]\nschema = one\n",
                &first,
                read_only,
            ),
            (
                "a signed schema",
                "[launcher]\nschema = +1\n",
                &first,
                read_only,
            ),
            (
                "an empty schema",
                "[launcher]\nschema =\n",
                &first,
                read_only,
            ),
            (
                "a schema past the largest number",
                "[launcher]\nschema = 18446744073709551616\n",
                &first,
                read_only,
            ),
            (
                "a version that is a tag",
                "[launcher]\nminLauncher = v1.0.0-beta\n",
                &first,
                read_only,
            ),
            (
                "an empty version",
                "[launcher]\nminLauncher =\n",
                &first,
                read_only,
            ),
            (
                "the last of a repeated schema",
                "[launcher]\nschema = 2\nschema = 1\n",
                &first,
                writable,
            ),
            (
                "a schema in another section",
                "[updates]\nschema = 2\n",
                &first,
                writable,
            ),
        ] {
            assert_eq!(
                LaunchSettings::parse(text).access(running),
                expected,
                "{what}"
            );
        }
        // A schema under the first is no stamp at all, as a JSON state file's is not.
        assert_eq!(
            LaunchSettings::parse("[launcher]\nschema = 0\n").stamp(),
            None
        );
    }

    #[test]
    fn automatic_updates_are_set_keeping_every_other_line() {
        let installed = Installed::new();
        let program = installed_launcher_name(this_platform());
        let path = installed.settings();
        let setting = || {
            read_launch_settings(&installed.folder)
                .unwrap()
                .expect("the settings are there")
                .automatic_updates()
        };

        // An installation without the file reads as having none, and the first change makes it.
        assert!(read_launch_settings(&installed.folder).unwrap().is_none());
        installed.set(true).unwrap();
        assert_eq!(
            fs::read_to_string(&path).unwrap(),
            LaunchSettings::fresh(program, true)
        );
        assert!(setting());
        installed.set(false).unwrap();
        assert_eq!(
            fs::read_to_string(&path).unwrap(),
            LaunchSettings::fresh(program, false)
        );
        assert!(!setting());

        // What else the file holds is kept, and the program is always this installation's copy.
        fs::write(
            &path,
            "; mine\r\n[updates]\r\nautomatic = false\r\nchannel = beta\r\n\
             [launcher]\r\nprogram = other.exe\r\n",
        )
        .unwrap();
        installed.set(true).unwrap();
        assert_eq!(
            fs::read_to_string(&path).unwrap(),
            format!(
                "; mine\r\n[updates]\r\nautomatic = true\r\nchannel = beta\r\n\
                 [launcher]\r\nprogram = {program}\r\nschema = 1\r\nminLauncher = 1.0.0-beta\r\n"
            )
        );
        assert!(setting());
        // Written through a pending file, which is gone; the lock the change took stays, as an
        // installation's does.
        assert_eq!(
            installed.state_names(),
            [LAUNCH_SETTINGS, LOCK_FILE, RECEIPT_FILE]
        );
    }

    #[test]
    fn a_link_or_an_oversized_file_is_refused() {
        // A file of the most bytes it may hold is read; one byte more is refused, read or changed,
        // and is kept as it is, as is a file its rewrite would take past the bound.
        let installed = Installed::new();
        let path = installed.settings();
        let sized = |len: u64| {
            let head = "[updates]\nautomatic = true\n";
            let pad = usize::try_from(len).unwrap() - head.len();
            format!("{head}{}", "#".repeat(pad))
        };
        let at_bound = sized(MAX_LAUNCH_SETTINGS_LEN);
        fs::write(&path, &at_bound).unwrap();
        let read = read_launch_settings(&installed.folder).unwrap();
        assert!(read.expect("the settings are there").automatic_updates());
        assert_too_large(installed.set(false), &path);
        assert_eq!(fs::read_to_string(&path).unwrap(), at_bound);
        let past_bound = sized(MAX_LAUNCH_SETTINGS_LEN + 1);
        fs::write(&path, &past_bound).unwrap();
        assert_too_large(read_launch_settings(&installed.folder), &path);
        assert_too_large(installed.set(true), &path);
        assert_eq!(fs::read_to_string(&path).unwrap(), past_bound);
        assert_eq!(
            installed.state_names(),
            [LAUNCH_SETTINGS, LOCK_FILE, RECEIPT_FILE]
        );

        // A link at the file is refused, and what it leads to is left as it was.
        let installed = Installed::new();
        let path = installed.settings();
        let elsewhere = installed.dir.path().join("elsewhere.ini");
        let theirs = "[updates]\nautomatic = true\n";
        fs::write(&elsewhere, theirs).unwrap();
        if symlink_file_where_allowed(&path, &elsewhere) {
            assert_link(read_launch_settings(&installed.folder), &path);
            assert_link(installed.set(false), &path);
            assert!(
                fs::symlink_metadata(&path)
                    .unwrap()
                    .file_type()
                    .is_symlink()
            );
            assert_eq!(fs::read_to_string(&elsewhere).unwrap(), theirs);
            assert_eq!(
                installed.state_names(),
                [LAUNCH_SETTINGS, LOCK_FILE, RECEIPT_FILE]
            );
        } else {
            eprintln!("skipped the file link: this account may not make one");
        }

        // A link in place of the state folder, a junction on Windows, refuses the settings, and
        // the change as the receipt is refused; nothing is made or changed where it leads.
        let installed = Installed::new();
        let state = installed.folder.state_dir();
        let real = installed.dir.path().join("real-state");
        fs::rename(&state, &real).unwrap();
        link_folder(&state, &real).unwrap();
        backdate(&real).unwrap();
        let before = snapshot(&real).unwrap();
        assert_link(read_launch_settings(&installed.folder), &state);
        match installed.set(true) {
            Err(LaunchSettingsError::Receipt(ReceiptError::Links { path })) => {
                assert_eq!(path, state);
            }
            other => panic!("{other:?}"),
        }
        assert_eq!(snapshot(&real).unwrap(), before);
    }

    #[test]
    fn a_busy_lock_refuses_the_change() {
        let installed = Installed::new();
        let path = installed.settings();
        installed.set(false).unwrap();
        let before = fs::read(&path).unwrap();
        let held = installed.folder.lock().unwrap();
        match installed.set(true) {
            Err(LaunchSettingsError::Lock(LockError::Busy)) => {}
            other => panic!("{other:?}"),
        }
        assert_eq!(fs::read(&path).unwrap(), before);
        assert_eq!(
            installed.state_names(),
            [LAUNCH_SETTINGS, LOCK_FILE, RECEIPT_FILE]
        );
        // Once the other job lets the lock go, the change is made.
        drop(held);
        installed.set(true).unwrap();
        assert_eq!(
            fs::read_to_string(&path).unwrap(),
            LaunchSettings::fresh(installed_launcher_name(this_platform()), true)
        );
    }

    #[test]
    fn a_job_changing_the_installation_is_busy_whatever_its_receipt_says() {
        // Another job holds the lock and has put a release's record in place without yet writing
        // the receipt that records it, so the receipt disagrees with the files.
        // The folder is looked at while nobody holds the lock, which keeps others from reading
        // the lock file on Windows.
        let installed = Installed::new();
        installed.set(false).unwrap();
        fs::write(installed.folder.root().join(BUILD_INFO), "{}").unwrap();
        backdate(installed.folder.root()).unwrap();
        let before = snapshot(installed.folder.root()).unwrap();
        let held = installed.folder.lock().unwrap();
        match installed.set(true) {
            Err(LaunchSettingsError::Lock(LockError::Busy)) => {}
            other => panic!("{other:?}"),
        }
        drop(held);
        assert_eq!(snapshot(installed.folder.root()).unwrap(), before);

        // Once nobody holds it, the receipt's own refusal is told, and still nothing changes.
        match installed.set(true) {
            Err(LaunchSettingsError::Receipt(_)) => {}
            other => panic!("{other:?}"),
        }
        assert_eq!(snapshot(installed.folder.root()).unwrap(), before);
    }

    #[test]
    fn a_folder_without_a_receipt_is_refused_and_left_as_it_was() {
        // An installation whose receipt is gone, one whose receipt is no JSON, one without its
        // state folder, and a folder that never held one: each is refused as its receipt is,
        // before the lock is taken, and nothing beside it is made or changed, the state folder
        // and its lock file included.
        // How a case makes the folder it gives to the change, beside an installation.
        type Made = fn(&Installed) -> InstallFolder;
        let cases: [(&str, Made); 4] = [
            ("no receipt", |installed| {
                fs::remove_file(installed.folder.state_dir().join(RECEIPT_FILE)).unwrap();
                installed.folder.clone()
            }),
            ("a receipt that is no JSON", |installed| {
                let receipt = installed.folder.state_dir().join(RECEIPT_FILE);
                fs::write(receipt, "not a receipt").unwrap();
                installed.folder.clone()
            }),
            ("no state folder", |installed| {
                fs::remove_dir_all(installed.folder.state_dir()).unwrap();
                installed.folder.clone()
            }),
            ("a folder that never held one", |installed| {
                let empty = installed.dir.path().join("empty");
                fs::create_dir(&empty).unwrap();
                InstallFolder::at(&empty).unwrap()
            }),
        ];
        for (what, made) in cases {
            let installed = Installed::new();
            let folder = made(&installed);
            backdate(installed.dir.path()).unwrap();
            let before = snapshot(installed.dir.path()).unwrap();
            for on in [true, false] {
                match set_automatic_updates(&folder, &running(), on) {
                    Err(LaunchSettingsError::Receipt(ReceiptError::Unreadable { .. })) => {}
                    other => panic!("{what}: {other:?}"),
                }
            }
            assert_eq!(snapshot(installed.dir.path()).unwrap(), before, "{what}");
        }
    }

    #[test]
    fn a_later_launchers_receipt_or_settings_change_nothing() {
        // A receipt a later launcher wrote is refused before the lock is taken: nothing is made.
        let installed = Installed::new();
        let mut receipt = installed.fixture.receipt();
        receipt["minLauncher"] = json!("9.0.0");
        installed.fixture.write_receipt(&receipt).unwrap();
        backdate(installed.folder.root()).unwrap();
        let before = snapshot(installed.folder.root()).unwrap();
        let error = installed
            .set(false)
            .expect_err("a later launcher's receipt");
        assert_eq!(error.rule(), "newerLauncher");
        assert_eq!(
            error.to_string(),
            "receipt.json (schema \"1\", minLauncher \"9.0.0\") was written by a later launcher; \
             this launcher changes nothing"
        );
        assert_eq!(snapshot(installed.folder.root()).unwrap(), before);

        // Settings a later launcher stamped are refused, and kept as they are.
        for (text, shown) in [
            (
                "[launcher]\nschema = 2\n[updates]\nautomatic = true\n",
                "launch.ini (schema \"2\", minLauncher missing)",
            ),
            (
                "[launcher]\nminLauncher = 9.0.0\n",
                "launch.ini (schema missing, minLauncher \"9.0.0\")",
            ),
        ] {
            let installed = Installed::new();
            let path = installed.settings();
            fs::write(&path, text).unwrap();
            match installed.set(false) {
                Err(LaunchSettingsError::NewerLauncher { found }) => assert_eq!(&*found, shown),
                other => panic!("{text:?}: {other:?}"),
            }
            assert_eq!(fs::read_to_string(&path).unwrap(), text);
            assert_eq!(
                installed.state_names(),
                [LAUNCH_SETTINGS, LOCK_FILE, RECEIPT_FILE]
            );
        }

        // What a refusal shows of a long value is cut short.
        let long = format!("[launcher]\nschema = {}\n", "9".repeat(1000));
        assert_eq!(
            &*LaunchSettings::parse(&long).stamp_shown(),
            format!(
                "launch.ini (schema \"{}...\", minLauncher missing)",
                "9".repeat(64)
            )
        );
    }

    #[test]
    fn a_file_that_is_not_text_is_read_as_the_game_reads_it_and_never_rewritten() {
        let installed = Installed::new();
        let path = installed.settings();
        let bytes = b"[other]\nname = \xff\xfe\n[updates]\nautomatic = true\n";
        fs::write(&path, bytes).unwrap();
        let read = read_launch_settings(&installed.folder)
            .unwrap()
            .expect("the settings are there");
        assert!(read.automatic_updates());
        assert_eq!(read.value("other", "name"), Some("\u{fffd}\u{fffd}"));
        match installed.set(false) {
            Err(LaunchSettingsError::Files(FilesError::Io { path: at, source })) => {
                assert_eq!(at, path);
                assert_eq!(source.kind(), io::ErrorKind::InvalidData);
            }
            other => panic!("{other:?}"),
        }
        assert_eq!(fs::read(&path).unwrap(), bytes);
    }

    #[test]
    fn only_windows_hands_off_until_the_entry_program_passes_it_through() {
        for platform in Platform::ALL {
            assert_eq!(
                hands_off(platform),
                platform == Platform::WindowsX64,
                "{}",
                platform.as_str()
            );
        }
    }

    #[test]
    fn the_names_are_the_shared_vectors_names() {
        let names = vectors().names;
        // Every name both sides spell is held here. The marker and the option are held to the
        // file where they are read as well: by launch's tests, and by gdl-session's reader of
        // the option.
        let listed: Vec<&str> = names.keys().map(String::as_str).collect();
        assert_eq!(
            listed,
            [
                "afterGameOption",
                "automaticKey",
                "file",
                "launcherSection",
                "linuxLauncher",
                "programKey",
                "startedByVariable",
                "stateFolder",
                "updatesSection",
                "windowsLauncher",
            ]
        );
        for (name, ours) in [
            ("stateFolder", STATE_DIR),
            ("file", LAUNCH_SETTINGS),
            ("launcherSection", LAUNCHER_SECTION),
            ("updatesSection", UPDATES_SECTION),
            ("automaticKey", AUTOMATIC_KEY),
            ("programKey", PROGRAM_KEY),
            (
                "windowsLauncher",
                installed_launcher_name(Platform::WindowsX64),
            ),
            ("linuxLauncher", installed_launcher_name(Platform::LinuxX64)),
            ("startedByVariable", STARTED_BY_LAUNCHER),
            ("afterGameOption", AFTER_GAME_OPTION),
        ] {
            assert_eq!(names[name], ours, "{name}");
        }
    }

    #[test]
    fn the_bound_is_the_shared_vectors_bound() {
        // The game reads a file larger than this as absent: both sides must agree on it.
        assert_eq!(vectors().limits["maxBytes"], MAX_LAUNCH_SETTINGS_LEN);
    }

    #[test]
    fn refusals_name_their_rules_and_stay_small() {
        assert!(size_of::<LaunchSettingsError>() <= MOST_ERROR_BYTES);
        for (error, rule) in [
            (LaunchSettingsError::Lock(LockError::Busy), "busy"),
            (
                LaunchSettingsError::Receipt(ReceiptError::Unreadable {
                    detail: "receipt.json".into(),
                }),
                "unreadable",
            ),
            (
                LaunchSettingsError::NewerLauncher {
                    found: "launch.ini".into(),
                },
                "newerLauncher",
            ),
            (
                LaunchSettingsError::Files(FilesError::TooLarge {
                    path: PathBuf::from(LAUNCH_SETTINGS),
                    limit: MAX_LAUNCH_SETTINGS_LEN,
                }),
                "tooLarge",
            ),
        ] {
            assert_eq!(error.rule(), rule, "{error}");
        }
    }
}
