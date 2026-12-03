//! Daily launcher logs, with no file held open between lines. Before an installation stands,
//! logging stays in the supplied per-user folder so that it cannot obstruct an install's rollback.

use std::collections::VecDeque;
use std::fs;
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::sync::{Mutex, MutexGuard, PoisonError};
use std::time::SystemTime;

use gdl_files::{UserFolder, no_links};
use gdl_install::{LOGS_DIR, RECEIPT_FILE, STATE_DIR, utc_text};

use crate::job::{JobEvent, Outcome};

/// What a launcher log's name begins with, before its UTC date.
pub const LAUNCHER_LOG_PREFIX: &str = "launcher-";
/// How many daily launcher logs are kept in each folder.
pub const LAUNCHER_LOGS_KEPT: usize = 5;
/// The most bytes a line occupies, including its terminating newline.
pub const MAX_LOG_LINE_BYTES: usize = 4_096;
/// How many recent launcher lines a diagnostic report includes.
pub const DIAGNOSTIC_TAIL_LINES: usize = 50;

/// What each daily log's name ends with.
const LOG_SUFFIX: &str = ".log";
/// How many bytes of a log are read at once when looking backwards for its last lines.
const TAIL_BLOCK_BYTES: usize = 4_096;
/// The total read budget across daily logs, with room to find the first requested line's start.
const MAX_TAIL_READ_BYTES: usize = (DIAGNOSTIC_TAIL_LINES + 1) * MAX_LOG_LINE_BYTES;
/// The digits in the three fields of a daily log's date.
const DATE_DIGITS: [usize; 3] = [4, 2, 2];
/// The days in each month of a year without a leap day.
const MONTH_DAYS: [u32; 12] = [31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31];

/// The severity recorded beside a diagnostic event.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Level {
    Debug,
    Info,
    Warn,
    Error,
}

impl Level {
    fn as_str(self) -> &'static str {
        match self {
            Self::Debug => "debug",
            Self::Info => "info",
            Self::Warn => "warn",
            Self::Error => "error",
        }
    }
}

/// A log shared by the window and its workers. Logging is best effort: an unavailable log must
/// not stop a job or hide its result, and the optional diagnostic file is tried independently.
#[derive(Debug)]
pub struct LauncherLog {
    local_data: PathBuf,
    state: Mutex<LogState>,
}

#[derive(Debug)]
struct LogState {
    folder: LogFolder,
    diagnostic: Option<PathBuf>,
}

/// Which ancestors are protected: all of an installation's, or the per-user root downwards.
#[derive(Clone, Debug)]
enum LogFolder {
    User(PathBuf),
    Installation(PathBuf),
}

impl LauncherLog {
    /// Begins a log in `local_data_dir/logs`. The caller supplies an absolute per-user path;
    /// nothing is read or created until a line is written. A relative path is never used.
    pub fn new(local_data_dir: &Path) -> Self {
        let local_data = folder_path(local_data_dir);
        Self {
            state: Mutex::new(LogState {
                folder: LogFolder::User(local_data.clone()),
                diagnostic: None,
            }),
            local_data,
        }
    }

    /// Appends one UTC-stamped line, escaping controls and cutting at a character boundary.
    /// An installation that can no longer take a log falls back to the per-user folder.
    pub fn line(&self, level: Level, what: &str) {
        self.line_at(SystemTime::now(), level, what);
    }

    /// Keeps each emitted event beside its job id, including diagnostic arguments and details.
    pub fn event(&self, job: &str, event: &JobEvent) {
        let level = match event {
            JobEvent::Finished {
                outcome: Outcome::Failed,
                ..
            } => Level::Error,
            JobEvent::Notice { .. } => Level::Warn,
            _ => Level::Info,
        };
        match serde_json::to_string(event) {
            Ok(event) => self.line(level, &format!("job {job} {event}")),
            Err(error) => self.line(
                Level::Error,
                &format!("job {job} event could not be recorded: {error}"),
            ),
        }
    }

    /// Directs subsequent lines beside an installation the caller has opened in launch, update
    /// or older-launcher mode. Earlier logs stay where written. No installation or state folder
    /// is created here; if either has gone, logging stays in the per-user folder.
    pub fn move_beside(&self, root: &Path) {
        let mut state = self.lock();
        let folder = LogFolder::Installation(folder_path(root));
        state.folder = if folder.base().is_some() {
            folder
        } else {
            LogFolder::User(self.local_data.clone())
        };
    }

    /// Returns to per-user logging before work that can remove an installation's state.
    pub(crate) fn per_user(&self) {
        self.lock().folder = LogFolder::User(self.local_data.clone());
    }

    /// Leaves a selected installation that an inspection no longer permits, without selecting
    /// another destination or disturbing the log when an unrelated folder was inspected.
    pub(crate) fn leave_beside(&self, root: &Path) {
        let root = folder_path(root);
        let mut state = self.lock();
        if matches!(&state.folder, LogFolder::Installation(selected) if same_log_root(selected, &root))
        {
            state.folder = LogFolder::User(self.local_data.clone());
        }
    }

    /// Also appends subsequent lines to this explicit diagnostic file, without pruning it or
    /// creating its parent folders. Its absolute path must be free of links.
    pub fn also_to(&self, diagnostic: &Path) {
        self.lock().diagnostic = Some(diagnostic.to_path_buf());
    }

    /// Reads up to `lines` recent lines from the selected folder's daily logs, oldest first.
    /// Reads cross daily boundaries, create nothing, and omit files that cannot be safely read.
    /// A fixed byte budget bounds the reads; a leading line cut by that budget is omitted.
    pub fn tail(&self, lines: usize) -> Vec<String> {
        self.tail_with(lines, tail_file)
    }

    /// Snapshots the destination before reading so a slow diagnostic reader cannot hold writers.
    fn tail_with(
        &self,
        lines: usize,
        mut read: impl FnMut(&Path, usize, &mut usize, &dyn Fn() -> bool) -> io::Result<Vec<String>>,
    ) -> Vec<String> {
        if lines == 0 {
            return Vec::new();
        }
        let folder = self.lock().folder.clone();
        let mut remaining = MAX_TAIL_READ_BYTES;
        let mut recent = Vec::new();
        for path in folder.files().into_iter().rev() {
            if recent.len() == lines || remaining == 0 {
                break;
            }
            if let Ok(mut found) = read(&path, lines - recent.len(), &mut remaining, &|| {
                folder.regular(&path)
            }) {
                recent.append(&mut found);
            }
        }
        recent.reverse();
        recent
    }

    fn lock(&self) -> MutexGuard<'_, LogState> {
        self.state.lock().unwrap_or_else(PoisonError::into_inner)
    }

    /// Uses an explicit instant so daily rollover and retention can be checked without waiting.
    fn line_at(&self, now: SystemTime, level: Level, what: &str) {
        let stamp = utc_text(now);
        let date = stamp.split_once('T').expect("UTC text includes its time").0;
        let name = format!("{LAUNCHER_LOG_PREFIX}{date}{LOG_SUFFIX}");
        let line = rendered_line(&stamp, level, what);
        let mut state = self.lock();
        let written = state.folder.append(&name, &line).or_else(|| {
            if matches!(state.folder, LogFolder::User(_)) {
                return None;
            }
            let user = LogFolder::User(self.local_data.clone());
            let written = user.append(&name, &line)?;
            state.folder = user;
            Some(written)
        });
        if let Some(diagnostic) = &state.diagnostic {
            // Naming the ordinary log as the diagnostic destination must not duplicate a line.
            if written.as_ref() != Some(diagnostic) {
                let _ = append_file(diagnostic, &line, &|| {
                    diagnostic.is_absolute() && no_links(diagnostic).is_ok()
                });
            }
        }
    }
}

impl LogFolder {
    /// Checks the root without making anything. Installation state must already stand, including
    /// its receipt: logging cannot recreate a state folder that recovery has given up.
    fn base(&self) -> Option<PathBuf> {
        let (Self::User(root) | Self::Installation(root)) = self;
        if !root.is_absolute() || !real_folder(root) {
            return None;
        }
        match self {
            Self::User(_) => Some(root.clone()),
            Self::Installation(_) => {
                let state = root.join(STATE_DIR);
                let receipt = state.join(RECEIPT_FILE);
                (no_links(&receipt).is_ok() && real_folder(&state) && regular_file(&receipt))
                    .then_some(state)
            }
        }
    }

    fn directory(&self) -> Option<PathBuf> {
        let logs = self.base()?.join(LOGS_DIR);
        real_folder(&logs).then_some(logs)
    }

    fn prepare(&self) -> Option<PathBuf> {
        if let Self::User(root) = self {
            UserFolder::at(root).ok()?;
        }
        let logs = self.base()?.join(LOGS_DIR);
        if matches!(self, Self::Installation(_)) {
            no_links(&logs).ok()?;
        }
        match fs::create_dir(&logs) {
            Ok(()) => {}
            Err(error) if error.kind() == io::ErrorKind::AlreadyExists => {}
            Err(_) => return None,
        }
        self.directory()
    }

    /// Checks the protected folders again for each read, append or deletion, including after a
    /// directory listing. Only the internally constructed path immediately under logs is taken.
    fn permits(&self, path: &Path) -> bool {
        self.directory().is_some_and(|logs| {
            path.parent() == Some(logs.as_path())
                && (!matches!(self, Self::Installation(_)) || no_links(path).is_ok())
        })
    }

    fn regular(&self, path: &Path) -> bool {
        self.permits(path) && regular_file(path)
    }

    fn append(&self, name: &str, line: &str) -> Option<PathBuf> {
        let path = self.prepare()?.join(name);
        append_file(&path, line, &|| self.permits(&path)).ok()?;
        self.prune(&path, &|| {});
        Some(path)
    }

    /// Only regular files bearing an exact daily log name belong to retention or the tail.
    fn files(&self) -> Vec<PathBuf> {
        let Some(logs) = self.directory() else {
            return Vec::new();
        };
        let Ok(entries) = fs::read_dir(logs) else {
            return Vec::new();
        };
        let mut files: Vec<_> = entries
            .filter_map(Result::ok)
            .filter(|entry| entry.file_name().to_str().is_some_and(is_log_name))
            .map(|entry| entry.path())
            .filter(|path| self.regular(path))
            .collect();
        files.sort();
        files
    }

    /// Keeps the current file even after a backwards clock change, plus the newest other names.
    /// The callback lets tests replace a listed path before its deletion is attempted.
    fn prune(&self, current: &Path, listed: &dyn Fn()) {
        self.prune_with(current, listed, &|path| fs::remove_file(path));
    }

    /// Checks each listed path before passing it to the deletion operation.
    fn prune_with(
        &self,
        current: &Path,
        listed: &dyn Fn(),
        remove: &dyn Fn(&Path) -> io::Result<()>,
    ) {
        let files = self.files();
        listed();
        for path in files
            .into_iter()
            .rev()
            .filter(|path| path != current)
            .skip(LAUNCHER_LOGS_KEPT - 1)
        {
            if self.regular(&path) {
                let _ = remove(&path);
            }
        }
    }
}

/// Drops terminal separators and dots that would otherwise look through a link at the root.
/// Parent components stay for the filesystem to resolve through permitted per-user ancestors.
fn folder_path(path: &Path) -> PathBuf {
    let mut path = path.components().as_path().to_path_buf();
    while path.file_name().is_some_and(|name| name == ".") {
        path.pop();
    }
    path
}

/// Aliases can revoke a Windows log destination; resolved names never grant path access.
fn same_log_root(selected: &Path, inspected: &Path) -> bool {
    if selected == inspected {
        return true;
    }
    #[cfg(windows)]
    {
        if same_windows_spelling(selected, inspected) {
            return true;
        }
        // An inspection retains its spelling, including an 8.3 alias. Resolve only for
        // revocation; all log writes still use and recheck the originally selected path.
        fs::canonicalize(selected)
            .ok()
            .zip(fs::canonicalize(inspected).ok())
            .is_some_and(|(selected, inspected)| same_windows_spelling(&selected, &inspected))
    }
    #[cfg(not(windows))]
    false
}

#[cfg(windows)]
fn same_windows_spelling(selected: &Path, inspected: &Path) -> bool {
    let selected = selected.to_string_lossy().to_uppercase();
    let inspected = inspected.to_string_lossy().to_uppercase();
    Path::new(&selected) == Path::new(&inspected)
}

fn real_folder(path: &Path) -> bool {
    fs::symlink_metadata(path).is_ok_and(|metadata| metadata.is_dir() && !metadata.is_symlink())
}

fn regular_file(path: &Path) -> bool {
    fs::symlink_metadata(path).is_ok_and(|metadata| metadata.is_file() && !metadata.is_symlink())
}

/// An existing file is appended, never truncated; an absent name is created exclusively so that
/// a link or file taking it since the check is refused. The path is rechecked before any write.
fn append_file(path: &Path, line: &str, permitted: &dyn Fn() -> bool) -> io::Result<()> {
    if !permitted() {
        return Err(io::ErrorKind::PermissionDenied.into());
    }
    let create = match fs::symlink_metadata(path) {
        Ok(metadata) if metadata.is_file() && !metadata.is_symlink() => false,
        Err(error) if error.kind() == io::ErrorKind::NotFound => true,
        _ => return Err(io::ErrorKind::InvalidInput.into()),
    };
    let mut file = crate::platform::open_log(path, true, create)?;
    if !permitted() || !regular_file(path) || !file.metadata()?.is_file() {
        return Err(io::ErrorKind::PermissionDenied.into());
    }
    file.write_all(line.as_bytes())
}

fn rendered_line(stamp: &str, level: Level, what: &str) -> String {
    let mut line = format!("{stamp} {} ", level.as_str());
    for character in what.chars() {
        let escaped = if character.is_control() {
            character.escape_debug().to_string()
        } else {
            character.to_string()
        };
        if line.len() + escaped.len() >= MAX_LOG_LINE_BYTES {
            break;
        }
        line.push_str(&escaped);
    }
    line.push('\n');
    line
}

/// Recognises a real calendar date, so unrelated files sharing the prefix are never pruned.
fn is_log_name(name: &str) -> bool {
    let Some(date) = name
        .strip_prefix(LAUNCHER_LOG_PREFIX)
        .and_then(|rest| rest.strip_suffix(LOG_SUFFIX))
    else {
        return false;
    };
    let mut fields = date.split('-');
    let mut values = [0; DATE_DIGITS.len()];
    for (value, digits) in values.iter_mut().zip(DATE_DIGITS) {
        let Some(field) = fields.next() else {
            return false;
        };
        if field.len() != digits || !field.bytes().all(|byte| byte.is_ascii_digit()) {
            return false;
        }
        *value = field.parse::<u32>().expect("bounded decimal digits");
    }
    let [year, month, day] = values;
    let days = month
        .checked_sub(1)
        .and_then(|index| MONTH_DAYS.get(index as usize))
        .copied()
        .unwrap_or(0);
    let leap = month == 2
        && year.is_multiple_of(4)
        && (!year.is_multiple_of(100) || year.is_multiple_of(400));
    fields.next().is_none() && day != 0 && day <= days + u32::from(leap)
}

/// Reads a guarded file's suffix within the budget shared by all files in this diagnostic tail.
fn tail_file(
    path: &Path,
    lines: usize,
    remaining: &mut usize,
    permitted: &dyn Fn() -> bool,
) -> io::Result<Vec<String>> {
    if !permitted() {
        return Err(io::ErrorKind::PermissionDenied.into());
    }
    let mut file = crate::platform::open_log(path, false, false)?;
    if !permitted() || !file.metadata()?.is_file() {
        return Err(io::ErrorKind::PermissionDenied.into());
    }
    tail_reader(&mut file, lines, remaining)
}

/// Returns complete lines newest first, keeping only a bounded prefix of each. A leading
/// fragment whose start is beyond the read budget is discarded, even if it contains no newline.
fn tail_reader(
    reader: &mut (impl Read + Seek),
    lines: usize,
    remaining: &mut usize,
) -> io::Result<Vec<String>> {
    let mut position = reader.seek(SeekFrom::End(0))?;
    let mut block = [0; TAIL_BLOCK_BYTES];
    let mut pending = VecDeque::new();
    let mut found = Vec::new();
    let mut at_end = true;
    while position != 0 && found.len() < lines && *remaining != 0 {
        let count = position.min(TAIL_BLOCK_BYTES as u64).min(*remaining as u64) as usize;
        position -= count as u64;
        // Charge the entire request even if a short read or an error ends this file early.
        *remaining -= count;
        reader.seek(SeekFrom::Start(position))?;
        reader.read_exact(&mut block[..count])?;
        for &byte in block[..count].iter().rev() {
            if byte == b'\n' {
                if !at_end {
                    found.push(tail_text(&mut pending));
                    if found.len() == lines {
                        break;
                    }
                }
            } else {
                pending.push_front(byte);
                if pending.len() > MAX_LOG_LINE_BYTES {
                    pending.pop_back();
                }
            }
            at_end = false;
        }
    }
    if position == 0 && found.len() < lines && !at_end {
        found.push(tail_text(&mut pending));
    }
    Ok(found)
}

fn tail_text(bytes: &mut VecDeque<u8>) -> String {
    let bytes: Vec<_> = bytes.drain(..).collect();
    let mut text = String::from_utf8_lossy(&bytes).into_owned();
    let mut end = text.len().min(MAX_LOG_LINE_BYTES);
    while !text.is_char_boundary(end) {
        end -= 1;
    }
    text.truncate(end);
    text
}

#[cfg(test)]
mod tests {
    use std::cell::Cell;
    use std::collections::BTreeMap;
    use std::fs;
    use std::io::{self, Cursor, Read, Seek, SeekFrom};
    use std::path::{Path, PathBuf};
    use std::sync::{Arc, mpsc};
    use std::thread;
    use std::time::{Duration, SystemTime, UNIX_EPOCH};

    use gdl_fixtures::{
        InstallFixture, RuntimeFiles, folder_names, hold_closed, holds_bind, link_folder, snapshot,
        symlink_file_where_allowed,
    };
    use gdl_install::{LOGS_DIR, RECEIPT_FILE, STATE_DIR};
    use gdl_release::Platform;
    use serde_json::json;

    use super::{
        DIAGNOSTIC_TAIL_LINES, LAUNCHER_LOGS_KEPT, LauncherLog, Level, LogFolder,
        MAX_LOG_LINE_BYTES, MAX_TAIL_READ_BYTES, TAIL_BLOCK_BYTES, is_log_name, tail_file,
        tail_reader,
    };
    use crate::error::{ChangesView, LauncherError, SessionError};
    use crate::job::{JobEvent, Notice, NoticeSource, Outcome};

    /// The first second of December 2026, for repeatable daily logs on either system.
    const DECEMBER: u64 = 1_796_083_200;
    const DAY_SECONDS: u64 = 86_400;
    const THREAD_WAIT: Duration = Duration::from_secs(5);

    struct Counted<R> {
        reader: R,
        bytes: usize,
    }

    impl<R: Read> Read for Counted<R> {
        fn read(&mut self, bytes: &mut [u8]) -> io::Result<usize> {
            let count = self.reader.read(bytes)?;
            self.bytes += count;
            Ok(count)
        }
    }

    impl<R: Seek> Seek for Counted<R> {
        fn seek(&mut self, position: SeekFrom) -> io::Result<u64> {
            self.reader.seek(position)
        }
    }

    fn day(day: u64) -> SystemTime {
        UNIX_EPOCH + Duration::from_secs(DECEMBER + (day - 1) * DAY_SECONDS)
    }

    fn named(logs: &Path, day: u64) -> PathBuf {
        logs.join(format!("launcher-2026-12-{day:02}.log"))
    }

    fn installation(root: &Path) -> PathBuf {
        let platform = Platform::of_this_build().unwrap();
        InstallFixture::write(
            root,
            RuntimeFiles::standard(platform.as_str(), "1.0.0-beta"),
        )
        .unwrap();
        root.join(STATE_DIR).join(LOGS_DIR)
    }

    fn at_user(root: &Path) -> LauncherLog {
        LauncherLog::new(&root.join("local-data"))
    }

    #[test]
    fn revoking_an_inspected_folder_only_leaves_the_selected_installation() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path().join("game");
        let logs = installation(&root);
        let other = dir.path().join("other");
        installation(&other);
        let other_before = snapshot(&other).unwrap();
        let user_logs = dir.path().join("local-data").join(LOGS_DIR);
        let log = at_user(dir.path());
        log.move_beside(&root);
        log.leave_beside(&other);
        log.line_at(day(1), Level::Info, "the selected installation stays");
        assert_eq!(snapshot(&other).unwrap(), other_before);
        assert!(!user_logs.exists());
        assert!(
            fs::read_to_string(named(&logs, 1))
                .unwrap()
                .contains("the selected installation stays")
        );
        let before = snapshot(&root).unwrap();
        log.leave_beside(&root.join("."));
        log.line_at(day(1), Level::Info, "the selected installation was refused");
        assert_eq!(snapshot(&root).unwrap(), before);
        assert!(
            fs::read_to_string(named(&user_logs, 1))
                .unwrap()
                .contains("the selected installation was refused")
        );
    }

    #[cfg(windows)]
    #[test]
    fn a_resolved_windows_alias_can_revoke_the_selected_log() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path().join("selected-installation");
        installation(&root);
        let alias = dir.path().join("another-spelling");
        // A native junction exercises identity matching without relying on 8.3 names
        // being enabled on the test volume. It can revoke logging but never authorize it.
        gdl_fixtures::link_folder(&alias, &root).unwrap();
        let log = at_user(dir.path());
        log.move_beside(&root);
        log.line_at(day(1), Level::Info, "before the alias refusal");
        let before = snapshot(&root).unwrap();
        log.leave_beside(&alias);
        log.line_at(day(1), Level::Info, "after the alias refusal");
        assert_eq!(snapshot(&root).unwrap(), before);
        assert!(
            fs::read_to_string(named(&dir.path().join("local-data").join(LOGS_DIR), 1))
                .unwrap()
                .contains("after the alias refusal")
        );
    }

    #[cfg(windows)]
    #[test]
    fn a_windows_unicode_case_alias_can_revoke_the_selected_log() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path().join("ÄGame");
        installation(&root);
        let log = at_user(dir.path());
        log.move_beside(&root);
        log.line_at(day(1), Level::Info, "before the refusal");
        let before = snapshot(&root).unwrap();
        let alias = PathBuf::from(root.to_str().unwrap().to_lowercase());
        assert_ne!(root, alias);
        log.leave_beside(&alias);
        log.line_at(day(1), Level::Info, "after the refusal");
        assert_eq!(snapshot(&root).unwrap(), before);
        assert!(
            fs::read_to_string(named(&dir.path().join("local-data").join(LOGS_DIR), 1))
                .unwrap()
                .contains("after the refusal")
        );
    }

    #[cfg(not(windows))]
    #[test]
    fn unix_case_differences_do_not_revoke_another_folders_log() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path().join("ÄGame");
        let logs = installation(&root);
        let log = at_user(dir.path());
        log.move_beside(&root);
        log.leave_beside(&dir.path().join("ägame"));
        log.line_at(
            day(1),
            Level::Info,
            "the different name leaves this log selected",
        );
        assert!(
            fs::read_to_string(named(&logs, 1))
                .unwrap()
                .contains("the different name leaves this log selected")
        );
        assert!(!dir.path().join("local-data").exists());
    }

    #[test]
    fn events_keep_their_job_severity_and_wire_fields_in_one_line() {
        let dir = tempfile::tempdir().unwrap();
        let log = at_user(dir.path());
        let diagnostic = dir.path().join("diagnostic.log");
        log.also_to(&diagnostic);
        let cases = [
            (JobEvent::Resumed, "info", json!({"kind": "resumed"})),
            (
                JobEvent::Notice {
                    notice: Notice {
                        source: NoticeSource::Install,
                        rule: "probeFailed",
                        code: "game.probeFailed",
                        args: BTreeMap::new(),
                        detail: Some("probe\nsaid \"no\"".into()),
                    },
                },
                "warn",
                json!({
                    "kind": "notice",
                    "notice": {
                        "source": "install", "rule": "probeFailed", "code": "game.probeFailed",
                        "args": {}, "detail": "probe\nsaid \"no\"",
                    },
                }),
            ),
            (
                JobEvent::Finished {
                    outcome: Outcome::Failed,
                    changes: ChangesView::Kept,
                    result: None,
                    error: Some(LauncherError::session(&SessionError::Panicked {
                        detail: "worker failed".into(),
                    })),
                },
                "error",
                json!({
                    "kind": "finished", "outcome": "failed", "changes": "kept",
                    "error": {
                        "code": "internal", "rule": "panicked", "args": {},
                        "actions": ["copyDetails"], "detail": "A launcher job panicked: worker failed",
                    },
                }),
            ),
            (
                JobEvent::Finished {
                    outcome: Outcome::Cancelled,
                    changes: ChangesView::None,
                    result: None,
                    error: None,
                },
                "info",
                json!({"kind": "finished", "outcome": "cancelled", "changes": "none"}),
            ),
            (
                JobEvent::Finished {
                    outcome: Outcome::Succeeded,
                    changes: ChangesView::Committed,
                    result: None,
                    error: None,
                },
                "info",
                json!({"kind": "finished", "outcome": "succeeded", "changes": "committed"}),
            ),
        ];
        for (event, level, expected) in &cases {
            log.event("j-42", event);
            let lines = log.tail(1);
            let (_, line) = lines[0].split_once(' ').unwrap();
            let body = line.strip_prefix(&format!("{level} job j-42 ")).unwrap();
            assert_eq!(
                serde_json::from_str::<serde_json::Value>(body).unwrap(),
                *expected
            );
            assert!(!body.contains('\n'));
        }
        let lines = log.tail(cases.len());
        let written = fs::read_to_string(&diagnostic).unwrap();
        assert_eq!(written.lines().collect::<Vec<_>>(), lines);
        assert_eq!(written.lines().count(), cases.len());
        let held = hold_closed(&[&diagnostic]).unwrap();
        drop(held);
    }

    #[test]
    fn five_launcher_logs_are_kept() {
        for installed in [false, true] {
            let dir = tempfile::tempdir().unwrap();
            let log = at_user(dir.path());
            let logs = if installed {
                let root = dir.path().join("game");
                let logs = installation(&root);
                log.move_beside(&root);
                logs
            } else {
                dir.path().join("local-data").join(LOGS_DIR)
            };
            fs::create_dir_all(&logs).unwrap();
            let unrelated = [
                "game-20261201T120000Z.log",
                "launcher-notes.log",
                "launcher-2026-02-30.log",
                "launcher-2026-12-00.log",
                "launcher-2026-12-01.log.old",
                "notes.txt",
            ];
            for name in unrelated {
                fs::write(logs.join(name), b"kept").unwrap();
            }
            let folder = logs.join("launcher-2026-11-01.log");
            fs::create_dir(&folder).unwrap();
            fs::write(folder.join("kept"), b"inside a folder").unwrap();
            for date in 1..=8 {
                log.line_at(day(date), Level::Info, &format!("day {date}"));
            }
            for date in 1..=8 {
                assert_eq!(named(&logs, date).is_file(), date >= 4);
            }
            assert_eq!(log.lock().folder.files().len(), LAUNCHER_LOGS_KEPT);
            for name in unrelated {
                assert_eq!(fs::read(logs.join(name)).unwrap(), b"kept");
            }
            assert_eq!(fs::read(folder.join("kept")).unwrap(), b"inside a folder");
            // A clock set backwards still keeps the file just written, and only five files.
            log.line_at(day(2), Level::Warn, "clock changed");
            assert!(named(&logs, 2).is_file());
            assert!(!named(&logs, 4).exists());
            assert_eq!(log.lock().folder.files().len(), LAUNCHER_LOGS_KEPT);
        }
        for name in ["launcher-2000-02-29.log", "launcher-2024-02-29.log"] {
            assert!(is_log_name(name));
        }
        for name in [
            "launcher-1900-02-29.log",
            "launcher-2026-13-01.log",
            "launcher-2026-1-01.log",
        ] {
            assert!(!is_log_name(name));
        }
    }

    #[test]
    fn a_line_with_control_characters_stays_one_line() {
        let dir = tempfile::tempdir().unwrap();
        let log = at_user(dir.path());
        let value = "a\nb\rc\td\0e\u{1b}\u{7f}\u{85} C:\\Games\\caf\u{e9} \u{1d11e}";
        log.line_at(day(1), Level::Warn, value);
        let path = named(&dir.path().join("local-data").join(LOGS_DIR), 1);
        let written = fs::read_to_string(path).unwrap();
        assert_eq!(
            written,
            "2026-12-01T00:00:00Z warn a\\nb\\rc\\td\\0e\\u{1b}\\u{7f}\\u{85} C:\\Games\\caf\u{e9} \u{1d11e}\n"
        );
        assert_eq!(written.lines().count(), 1);
        for (level, word) in [
            (Level::Debug, "debug"),
            (Level::Info, "info"),
            (Level::Error, "error"),
        ] {
            log.line_at(day(1), level, "test");
            assert_eq!(log.tail(1), [format!("2026-12-01T00:00:00Z {word} test")]);
        }
    }

    #[test]
    fn a_long_line_stops_at_a_character_boundary_after_escaping() {
        let dir = tempfile::tempdir().unwrap();
        let log = at_user(dir.path());
        let path = named(&dir.path().join("local-data").join(LOGS_DIR), 1);
        let prefix = "2026-12-01T00:00:00Z info ";
        let available = MAX_LOG_LINE_BYTES - prefix.len() - 1;
        for value in [
            "x".repeat(available),
            "x".repeat(available + 1),
            "\u{1d11e}".repeat(available),
            "\n".repeat(available),
        ] {
            log.line_at(day(1), Level::Info, &value);
        }
        let text = fs::read_to_string(path).unwrap();
        for line in text.split_inclusive('\n') {
            assert!(line.len() <= MAX_LOG_LINE_BYTES);
            assert!(line.ends_with('\n'));
        }
        let lines: Vec<_> = text.lines().collect();
        assert_eq!(lines.len(), 4);
        assert_eq!(lines[0].len() + 1, MAX_LOG_LINE_BYTES);
        assert_eq!(lines[0], lines[1]);
        assert_eq!(
            &lines[2][prefix.len()..],
            "\u{1d11e}".repeat(available / "\u{1d11e}".len())
        );
        assert_eq!(&lines[3][prefix.len()..], "\\n".repeat(available / 2));
    }

    #[test]
    fn the_log_moves_beside_the_installation() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path().join("game");
        let logs = installation(&root);
        let before = snapshot(&root).unwrap();
        let log = at_user(dir.path());
        log.line_at(day(1), Level::Info, "before installation");
        log.move_beside(&root);
        assert_eq!(snapshot(&root).unwrap(), before);
        log.line_at(day(1), Level::Info, "installed");
        log.line_at(day(1), Level::Info, "opened again");
        assert_eq!(
            fs::read_to_string(named(&logs, 1)).unwrap(),
            "2026-12-01T00:00:00Z info installed\n2026-12-01T00:00:00Z info opened again\n"
        );
        let old = named(&dir.path().join("local-data").join(LOGS_DIR), 1);
        assert_eq!(
            fs::read_to_string(old).unwrap(),
            "2026-12-01T00:00:00Z info before installation\n"
        );
        assert_eq!(log.tail(1), ["2026-12-01T00:00:00Z info opened again"]);
    }

    #[test]
    fn no_handle_stays_open_between_lines() {
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path().join("game");
        let logs = installation(&root);
        let log = at_user(dir.path());
        log.move_beside(&root);
        log.line_at(day(1), Level::Info, "first");
        assert_eq!(log.tail(1).len(), 1);
        // A sharing denial also proves Windows has no outstanding reader or writer handle.
        let held = hold_closed(&[&named(&logs, 1)]).unwrap();
        drop(held);
        let moved = dir.path().join("moved");
        fs::rename(&root, &moved).unwrap();
        fs::remove_dir_all(&moved).unwrap();
        log.line_at(day(1), Level::Info, "second");
        assert!(!root.exists());
        assert_eq!(log.tail(1), ["2026-12-01T00:00:00Z info second"]);
        let local = dir.path().join("local-data");
        fs::rename(&local, &moved).unwrap();
        fs::remove_dir_all(&moved).unwrap();
        log.line_at(day(1), Level::Info, "third");
        assert_eq!(log.tail(1), ["2026-12-01T00:00:00Z info third"]);
    }

    #[test]
    fn the_diagnostic_log_gets_every_line() {
        let dir = tempfile::tempdir().unwrap();
        let diagnostic = dir.path().join("diagnostic.log");
        fs::write(&diagnostic, b"earlier diagnostic\n").unwrap();
        let log = at_user(dir.path());
        log.also_to(&diagnostic);
        log.line_at(day(1), Level::Info, "before");
        let root = dir.path().join("game");
        installation(&root);
        log.move_beside(&root);
        log.line_at(day(2), Level::Error, "after\nfailed");
        assert_eq!(
            fs::read_to_string(&diagnostic).unwrap(),
            "earlier diagnostic\n2026-12-01T00:00:00Z info before\n2026-12-02T00:00:00Z error after\\nfailed\n"
        );
        let held = hold_closed(&[&diagnostic]).unwrap();
        drop(held);
        // No ordinary log can be written, but the explicit diagnostic still gets the event.
        let blocked = dir.path().join("blocked");
        fs::write(&blocked, b"not a folder").unwrap();
        let unavailable = LauncherLog::new(&blocked);
        unavailable.also_to(&diagnostic);
        unavailable.line_at(day(3), Level::Warn, "unavailable");
        assert!(
            fs::read_to_string(&diagnostic)
                .unwrap()
                .ends_with("2026-12-03T00:00:00Z warn unavailable\n")
        );
        // A refused diagnostic never suppresses the ordinary log.
        log.also_to(dir.path());
        log.line_at(day(3), Level::Info, "ordinary");
        assert_eq!(log.tail(1), ["2026-12-03T00:00:00Z info ordinary"]);
    }

    #[test]
    fn naming_the_ordinary_file_as_diagnostic_does_not_repeat_lines() {
        let dir = tempfile::tempdir().unwrap();
        let log = at_user(dir.path());
        let path = named(&dir.path().join("local-data").join(LOGS_DIR), 1);
        log.also_to(&path);
        log.line_at(day(1), Level::Info, "once");
        assert_eq!(log.tail(2), ["2026-12-01T00:00:00Z info once"]);
    }

    #[test]
    fn tail_reads_across_days_without_creating_anything() {
        let dir = tempfile::tempdir().unwrap();
        let log = at_user(dir.path());
        assert!(log.tail(DIAGNOSTIC_TAIL_LINES).is_empty());
        assert!(folder_names(dir.path()).unwrap().is_empty());
        for date in 1..=3 {
            for line in 0..3 {
                log.line_at(day(date), Level::Info, &format!("{date}-{line}"));
            }
        }
        assert!(log.tail(0).is_empty());
        assert_eq!(
            log.tail(4),
            [
                "2026-12-02T00:00:00Z info 2-2",
                "2026-12-03T00:00:00Z info 3-0",
                "2026-12-03T00:00:00Z info 3-1",
                "2026-12-03T00:00:00Z info 3-2",
            ]
        );
        assert_eq!(log.tail(DIAGNOSTIC_TAIL_LINES).len(), 9);
        let logs = dir.path().join("local-data").join(LOGS_DIR);
        // A long edited line and a partial last line neither allocate the whole file nor lose
        // the short lines after it. Newlines on both sides of read-block boundaries count once.
        let huge = "a".repeat(TAIL_BLOCK_BYTES * 3);
        fs::write(named(&logs, 4), format!("{huge}\n\nlast \u{e9}")).unwrap();
        assert_eq!(log.tail(2), ["", "last \u{e9}"]);
        assert_eq!(log.tail(3)[0], "a".repeat(MAX_LOG_LINE_BYTES));
        let before = snapshot(&logs).unwrap();
        let _ = log.tail(DIAGNOSTIC_TAIL_LINES);
        assert_eq!(snapshot(&logs).unwrap(), before);
    }

    #[test]
    fn tail_bounds_reads_and_omits_a_truncated_leading_line() {
        for (text, expected) in [
            (
                "x".repeat(MAX_TAIL_READ_BYTES),
                vec!["x".repeat(MAX_LOG_LINE_BYTES)],
            ),
            ("x".repeat(MAX_TAIL_READ_BYTES * 3), vec![]),
            (
                format!("{}\n\nlast \u{e9}", "\u{e9}".repeat(MAX_TAIL_READ_BYTES)),
                vec!["last \u{e9}".into(), String::new()],
            ),
        ] {
            let mut reader = Counted {
                reader: Cursor::new(text.into_bytes()),
                bytes: 0,
            };
            let mut remaining = MAX_TAIL_READ_BYTES;
            assert_eq!(
                tail_reader(&mut reader, DIAGNOSTIC_TAIL_LINES, &mut remaining).unwrap(),
                expected
            );
            assert_eq!(reader.bytes, MAX_TAIL_READ_BYTES);
            assert_eq!(remaining, 0);
        }
    }

    #[test]
    fn tail_shares_one_read_budget_across_daily_files() {
        let dir = tempfile::tempdir().unwrap();
        let log = at_user(dir.path());
        let logs = dir.path().join("local-data").join(LOGS_DIR);
        fs::create_dir_all(&logs).unwrap();
        fs::write(named(&logs, 1), b"older\n").unwrap();
        fs::write(named(&logs, 2), "x".repeat(MAX_TAIL_READ_BYTES)).unwrap();
        fs::write(named(&logs, 3), "y".repeat(MAX_TAIL_READ_BYTES / 2)).unwrap();
        let mut bytes = 0;
        let mut read = Vec::new();
        let tail = log.tail_with(
            DIAGNOSTIC_TAIL_LINES,
            |path, lines, remaining, permitted| {
                assert!(permitted());
                read.push(path.to_path_buf());
                let mut reader = Counted {
                    reader: fs::File::open(path)?,
                    bytes: 0,
                };
                let found = tail_reader(&mut reader, lines, remaining);
                bytes += reader.bytes;
                found
            },
        );
        assert_eq!(bytes, MAX_TAIL_READ_BYTES);
        assert_eq!(read, [named(&logs, 3), named(&logs, 2)]);
        assert_eq!(tail, ["y".repeat(MAX_LOG_LINE_BYTES)]);
    }

    #[test]
    fn a_waiting_tail_reader_does_not_hold_up_logging() {
        let dir = tempfile::tempdir().unwrap();
        let log = at_user(dir.path());
        log.line_at(day(1), Level::Info, "before");
        let (reading, ready) = mpsc::channel();
        let (resume, continued) = mpsc::channel();
        let (written, logged) = mpsc::channel();
        let (reader_ready, writer_done, tail) = thread::scope(|scope| {
            let log_ref = &log;
            let reader = scope.spawn(move || {
                log_ref.tail_with(1, |path, lines, remaining, permitted| {
                    reading.send(()).unwrap();
                    continued.recv_timeout(THREAD_WAIT * 3).unwrap();
                    tail_file(path, lines, remaining, permitted)
                })
            });
            let reader_ready = ready.recv_timeout(THREAD_WAIT);
            let writer = scope.spawn(|| {
                log.line_at(day(1), Level::Info, "during read");
                written.send(()).unwrap();
            });
            let writer_done = logged.recv_timeout(THREAD_WAIT);
            // Release and join both workers before asserting, including on a blocked writer.
            let _ = resume.send(());
            writer.join().unwrap();
            (reader_ready, writer_done, reader.join().unwrap())
        });
        assert!(reader_ready.is_ok());
        assert!(
            writer_done.is_ok(),
            "the tail held the logger while reading"
        );
        assert_eq!(tail, ["2026-12-01T00:00:00Z info during read"]);
    }

    #[test]
    fn per_user_ancestor_links_are_followed_but_roots_and_children_are_not() {
        let dir = tempfile::tempdir().unwrap();
        let real = dir.path().join("real");
        fs::create_dir(&real).unwrap();
        let alias = dir.path().join("alias");
        link_folder(&alias, &real).unwrap();
        let local = alias.join("local-data");
        let log = LauncherLog::new(&local);
        log.line_at(day(1), Level::Info, "through ancestor");
        assert!(named(&real.join("local-data").join(LOGS_DIR), 1).is_file());
        assert_eq!(log.tail(1), ["2026-12-01T00:00:00Z info through ancestor"]);
        // The root itself, including a terminal dot or separator, is never followed.
        for root in [&alias, &alias.join(".")] {
            let linked = LauncherLog::new(root);
            linked.line_at(day(2), Level::Info, "refused");
            assert!(linked.tail(1).is_empty());
        }
        assert!(!real.join(LOGS_DIR).exists());
        let outside = dir.path().join("outside");
        fs::create_dir(&outside).unwrap();
        let before = snapshot(&outside).unwrap();
        let logs = local.join(LOGS_DIR);
        let moved = dir.path().join("moved");
        fs::rename(&logs, &moved).unwrap();
        link_folder(&logs, &outside).unwrap();
        log.line_at(day(2), Level::Info, "refused child");
        assert!(log.tail(1).is_empty());
        assert_eq!(snapshot(&outside).unwrap(), before);
        // Replacing the already-used per-user root must not turn it into a trusted ancestor.
        let moved_root = dir.path().join("moved-root");
        fs::rename(&local, &moved_root).unwrap();
        link_folder(&local, &outside).unwrap();
        log.line_at(day(3), Level::Info, "refused root");
        assert!(log.tail(1).is_empty());
        assert_eq!(snapshot(&outside).unwrap(), before);
    }

    #[cfg(unix)]
    #[test]
    fn per_user_parent_components_keep_the_filesystems_resolution() {
        let dir = tempfile::tempdir().unwrap();
        let real = dir.path().join("real");
        let child = real.join("child");
        fs::create_dir_all(&child).unwrap();
        let alias = dir.path().join("alias");
        link_folder(&alias, &child).unwrap();
        let local = alias.join("..").join("local-data");
        let log = LauncherLog::new(&local);
        log.line_at(day(1), Level::Info, "resolved by filesystem");
        assert!(named(&real.join("local-data").join(LOGS_DIR), 1).is_file());
        assert!(!dir.path().join("local-data").exists());
        assert_eq!(
            log.tail(1),
            ["2026-12-01T00:00:00Z info resolved by filesystem"]
        );
    }

    #[test]
    fn installation_links_and_missing_state_never_receive_logs() {
        for component in ["root", "state", "receipt", "logs", "file"] {
            let dir = tempfile::tempdir().unwrap();
            let root = dir.path().join("game");
            let logs = installation(&root);
            let log = at_user(dir.path());
            log.move_beside(&root);
            log.line_at(day(1), Level::Info, "before");
            let target = match component {
                "root" => root.clone(),
                "state" => root.join(STATE_DIR),
                "receipt" => root.join(STATE_DIR).join(RECEIPT_FILE),
                "logs" => logs.clone(),
                "file" => named(&logs, 1),
                _ => unreachable!(),
            };
            let moved = dir.path().join("moved");
            fs::rename(&target, &moved).unwrap();
            let outside = dir.path().join("outside");
            fs::create_dir(&outside).unwrap();
            fs::write(outside.join("kept"), b"unchanged").unwrap();
            link_folder(&target, &outside).unwrap();
            let before = snapshot(&outside).unwrap();
            assert!(log.tail(1).is_empty());
            log.line_at(day(1), Level::Info, "fallback");
            assert_eq!(snapshot(&outside).unwrap(), before, "{component}");
            assert_eq!(log.tail(1), ["2026-12-01T00:00:00Z info fallback"]);
        }
        for missing in ["root", "state", "receipt"] {
            let dir = tempfile::tempdir().unwrap();
            let root = dir.path().join("game");
            installation(&root);
            let log = at_user(dir.path());
            log.move_beside(&root);
            let removed = match missing {
                "root" => root.clone(),
                "state" => root.join(STATE_DIR),
                "receipt" => root.join(STATE_DIR).join(RECEIPT_FILE),
                _ => unreachable!(),
            };
            if removed.is_dir() {
                fs::remove_dir_all(&removed).unwrap();
            } else {
                fs::remove_file(&removed).unwrap();
            }
            log.line_at(day(1), Level::Info, "fallback");
            assert!(!removed.exists(), "{missing}");
            assert_eq!(log.tail(1), ["2026-12-01T00:00:00Z info fallback"]);
        }
    }

    #[test]
    fn pruning_rechecks_replaced_folders_and_candidates() {
        for installed in [false, true] {
            for component in ["root", "logs", "file"] {
                let dir = tempfile::tempdir().unwrap();
                let root = dir.path().join("root");
                let (folder, logs) = if installed {
                    let logs = installation(&root);
                    (LogFolder::Installation(root.clone()), logs)
                } else {
                    (LogFolder::User(root.clone()), root.join(LOGS_DIR))
                };
                fs::create_dir_all(&logs).unwrap();
                for date in 1..=6 {
                    fs::write(named(&logs, date), b"kept").unwrap();
                }
                let replaced = match component {
                    "root" => root.clone(),
                    "logs" => logs.clone(),
                    "file" => named(&logs, 1),
                    _ => unreachable!(),
                };
                let moved = dir.path().join("moved");
                let file_link = Cell::new(false);
                let attempts = Cell::new(0);
                folder.prune_with(
                    &named(&logs, 6),
                    &|| {
                        fs::rename(&replaced, &moved).unwrap();
                        // Linked ancestors lead back to the original candidates; a file link
                        // must itself survive, even though deleting it would leave its target.
                        if component == "file" {
                            file_link.set(symlink_file_where_allowed(&replaced, &moved));
                            if !file_link.get() {
                                // Without link privileges, count attempts on a non-regular
                                // replacement that remove_file would fail to delete anyway.
                                fs::create_dir(&replaced).unwrap();
                            }
                        } else {
                            link_folder(&replaced, &moved).unwrap();
                        }
                    },
                    &|path| {
                        attempts.set(attempts.get() + 1);
                        fs::remove_file(path)
                    },
                );
                assert_eq!(attempts.get(), 0, "{installed} {component}");
                if file_link.get() {
                    assert!(fs::symlink_metadata(&replaced).unwrap().is_symlink());
                }
                let original = match component {
                    "root" if installed => named(&moved.join(STATE_DIR).join(LOGS_DIR), 1),
                    "root" => named(&moved.join(LOGS_DIR), 1),
                    "logs" => named(&moved, 1),
                    "file" => moved,
                    _ => unreachable!(),
                };
                assert_eq!(
                    fs::read(original).unwrap(),
                    b"kept",
                    "{installed} {component}"
                );
            }
        }
    }

    #[test]
    fn linked_files_and_diagnostic_paths_are_never_read_or_changed() {
        let dir = tempfile::tempdir().unwrap();
        let outside = dir.path().join("outside.log");
        fs::write(&outside, b"kept\n").unwrap();
        let log = at_user(dir.path());
        let logs = dir.path().join("local-data").join(LOGS_DIR);
        fs::create_dir_all(&logs).unwrap();
        let path = named(&logs, 1);
        if !symlink_file_where_allowed(&path, &outside) {
            eprintln!("skipped: this account may not make symbolic file links");
            return;
        }
        // The open itself refuses the link, independently of the path checks around it: a
        // link substituted after those checks must not yield a handle to the outside file.
        for append in [false, true] {
            assert!(crate::platform::open_log(&path, append, false).is_err());
        }
        log.also_to(&path);
        log.line_at(day(1), Level::Info, "refused");
        assert!(log.tail(1).is_empty());
        assert_eq!(fs::read(&outside).unwrap(), b"kept\n");
        // A linked diagnostic ancestor is refused independently of a usable ordinary log.
        let real = dir.path().join("real");
        fs::create_dir(&real).unwrap();
        let alias = dir.path().join("alias");
        link_folder(&alias, &real).unwrap();
        log.also_to(&alias.join("diagnostic.log"));
        log.line_at(day(2), Level::Info, "ordinary");
        assert!(folder_names(&real).unwrap().is_empty());
        assert_eq!(log.tail(1), ["2026-12-02T00:00:00Z info ordinary"]);
    }

    #[test]
    fn a_refused_open_leaves_existing_bytes_and_diagnostics_working() {
        let dir = tempfile::tempdir().unwrap();
        if !holds_bind(dir.path()).unwrap() {
            eprintln!("skipped: this user can read files with access denied, as root can");
            return;
        }
        let log = at_user(dir.path());
        log.line_at(day(1), Level::Info, "first");
        let logs = dir.path().join("local-data").join(LOGS_DIR);
        let path = named(&logs, 1);
        let before = fs::read(&path).unwrap();
        let diagnostic = dir.path().join("diagnostic.log");
        log.also_to(&diagnostic);
        let held = hold_closed(&[&path]).unwrap();
        assert!(held.proven());
        log.line_at(day(1), Level::Error, "refused open");
        assert!(log.tail(1).is_empty());
        drop(held);
        assert_eq!(fs::read(&path).unwrap(), before);
        assert_eq!(
            fs::read_to_string(&diagnostic).unwrap(),
            "2026-12-01T00:00:00Z error refused open\n"
        );
    }

    #[test]
    fn concurrent_lines_are_whole_and_mirrored_in_the_same_order() {
        let dir = tempfile::tempdir().unwrap();
        let log = Arc::new(at_user(dir.path()));
        let diagnostic = dir.path().join("diagnostic.log");
        log.also_to(&diagnostic);
        let threads: Vec<_> = (0..4)
            .map(|worker| {
                let log = Arc::clone(&log);
                thread::spawn(move || {
                    for entry in 0..20 {
                        log.line_at(day(1), Level::Info, &format!("{worker}/{entry}"));
                    }
                })
            })
            .collect();
        for thread in threads {
            thread.join().unwrap();
        }
        let logs = dir.path().join("local-data").join(LOGS_DIR);
        let bytes = fs::read(named(&logs, 1)).unwrap();
        assert_eq!(bytes, fs::read(&diagnostic).unwrap());
        let text = String::from_utf8(bytes).unwrap();
        assert_eq!(text.lines().count(), 80);
        for worker in 0..4 {
            for entry in 0..20 {
                let expected = format!("2026-12-01T00:00:00Z info {worker}/{entry}");
                assert_eq!(text.lines().filter(|&line| line == expected).count(), 1);
            }
        }
    }
}
