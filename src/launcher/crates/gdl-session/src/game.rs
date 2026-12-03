//! Watching a game this session started, and reading only its own bounded diagnostic log.

use std::fs;
use std::io::{self, Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};
use std::process::ExitStatus;
use std::sync::{Arc, Mutex, MutexGuard, mpsc};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use gdl_files::no_links;
use gdl_install::{GameProcess, LaunchError};

use crate::headless::shown;
use crate::log::{LauncherLog, Level};
use crate::view::game::{GameExitView, GameState};

/// An exit before this interval is unexpected even when the game reports success.
pub const GAME_QUICK_EXIT: Duration = Duration::from_secs(10);
/// The most recent complete lines shown after the game ends.
pub const GAME_LOG_TAIL_LINES: usize = 20;
/// The maximum suffix read from a game's log for its diagnostic lines.
pub const GAME_LOG_TAIL_BYTES: u64 = 64 << 10;

/// The worker that waits for the session's game and reports its final state.
const GAME_WATCH_THREAD: &str = "game-watch";

/// How a watched game ended, independent of the window's serialized view.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct GameExit {
    pub code: Option<i32>,
    pub signal: Option<i32>,
    pub duration: Duration,
    pub unexpected: bool,
    pub tail: Vec<String>,
}

impl GameExit {
    fn from_status(
        status: Option<ExitStatus>,
        duration: Duration,
        quick_exit: Duration,
        tail: Vec<String>,
    ) -> Self {
        let code = status.and_then(|status| status.code());
        #[cfg(unix)]
        let signal = {
            use std::os::unix::process::ExitStatusExt;
            status.and_then(|status| status.signal())
        };
        #[cfg(not(unix))]
        let signal = None;
        Self {
            code,
            signal,
            duration,
            unexpected: code != Some(0) || signal.is_some() || duration < quick_exit,
            tail,
        }
    }
}

#[derive(Default)]
struct Watched {
    view: GameState,
    folder: Option<PathBuf>,
    log: Option<PathBuf>,
}

/// The last game started here. Native paths never make a round trip through display strings.
pub(crate) struct GameWatch {
    state: Arc<Mutex<Watched>>,
    workers: Vec<JoinHandle<()>>,
    quick_exit: Duration,
}

impl Default for GameWatch {
    fn default() -> Self {
        Self {
            state: Arc::default(),
            workers: Vec::new(),
            quick_exit: GAME_QUICK_EXIT,
        }
    }
}

impl GameWatch {
    pub(crate) fn status(&self) -> GameState {
        lock(&self.state).view.clone()
    }

    pub(crate) fn log_for(&self, folder: &Path) -> Option<PathBuf> {
        let state = lock(&self.state);
        let path = state.log.as_ref()?;
        (state.folder.as_deref() == Some(folder) && valid_log(folder, path)).then(|| path.clone())
    }

    /// Reserves the watching thread before starting a child, so a refused thread cannot orphan it.
    pub(crate) fn launch(
        &mut self,
        folder: &Path,
        start: impl FnOnce() -> Result<GameProcess, LaunchError>,
        log: Arc<LauncherLog>,
        ended: impl FnOnce(&GameState) + Send + 'static,
    ) -> Result<GameState, LaunchError> {
        let current = self.status();
        if current.state == "running" {
            return Ok(current);
        }
        // A callback can call back into the session. Join only workers already finished.
        let mut index = 0;
        while index < self.workers.len() {
            if self.workers[index].is_finished() {
                let _ = self.workers.swap_remove(index).join();
            } else {
                index += 1;
            }
        }
        let (send, receive) = mpsc::sync_channel::<WatchTask>(1);
        let state = self.state.clone();
        let worker = thread::Builder::new()
            .name(GAME_WATCH_THREAD.into())
            .spawn(move || {
                if let Ok(task) = receive.recv() {
                    complete(task, &state, ended);
                }
            })
            .map_err(LaunchError::Start)?;
        self.workers.push(worker);
        let process = start()?;
        let begun = Instant::now();
        // Launch may prune old logs after spawning. Include that interval, then use a monotonic
        // clock so a later wall-clock adjustment cannot change whether the game ended quickly.
        let already_elapsed = process.started.elapsed().unwrap_or_default();
        let view = GameState {
            state: "running",
            folder: Some(shown(folder)),
            pid: Some(process.id()),
            started_at: Some(gdl_install::utc_text(process.started)),
            log: process.log.as_deref().map(shown),
            exit: None,
        };
        *lock(&self.state) = Watched {
            view: view.clone(),
            folder: Some(folder.into()),
            log: process.log.clone(),
        };
        log.line(
            Level::Info,
            &format!(
                "Game started: pid {}; folder {}; kept in job: {}",
                process.id(),
                folder.display(),
                process.kept_in_job
            ),
        );
        let task = WatchTask {
            process,
            folder: folder.into(),
            begun,
            already_elapsed,
            quick_exit: self.quick_exit,
            log,
        };
        if let Err(error) = send.send(task) {
            // Retain ownership even if the waiting thread unexpectedly disappears.
            complete(error.0, &self.state, |_| {});
        }
        Ok(view)
    }

    #[cfg(test)]
    pub(crate) fn set_quick_exit(&mut self, duration: Duration) {
        self.quick_exit = duration;
    }

    /// Tests use only the finite standalone fixture and join it even on assertion unwinding.
    #[cfg(test)]
    pub(crate) fn take_workers(&mut self) -> Vec<JoinHandle<()>> {
        std::mem::take(&mut self.workers)
    }
}

struct WatchTask {
    process: GameProcess,
    folder: PathBuf,
    begun: Instant,
    already_elapsed: Duration,
    quick_exit: Duration,
    log: Arc<LauncherLog>,
}

fn complete(task: WatchTask, state: &Mutex<Watched>, ended: impl FnOnce(&GameState)) {
    let path = task.process.log.clone();
    let result = task.process.wait();
    let duration = task.already_elapsed.saturating_add(task.begun.elapsed());
    let status = match result {
        Ok(status) => Some(status),
        Err(error) => {
            task.log
                .line(Level::Error, &format!("Waiting for game: {error}"));
            None
        }
    };
    let tail = path
        .as_deref()
        .and_then(|path| log_tail(&task.folder, path).ok())
        .unwrap_or_default();
    let exit = GameExit::from_status(status, duration, task.quick_exit, tail);
    task.log.line(
        Level::Info,
        &format!(
            "Game ended: code {:?}; signal {:?}; duration {} ms; unexpected {}",
            exit.code,
            exit.signal,
            exit.duration.as_millis(),
            exit.unexpected
        ),
    );
    let view = {
        let mut state = lock(state);
        state.view.state = "exited";
        state.view.exit = Some(GameExitView::from(&exit));
        state.view.clone()
    };
    ended(&view);
}

/// A remembered log must still be a real file directly in this installation's logs folder.
fn valid_log(folder: &Path, path: &Path) -> bool {
    path.parent()
        == Some(
            folder
                .join(gdl_install::STATE_DIR)
                .join(gdl_install::LOGS_DIR)
                .as_path(),
        )
        && path.file_name().is_some_and(gdl_install::is_game_log)
        && no_links(path).is_ok()
        && fs::symlink_metadata(path).is_ok_and(|metadata| metadata.is_file())
}

fn log_tail(folder: &Path, path: &Path) -> io::Result<Vec<String>> {
    if !valid_log(folder, path) {
        return Err(io::ErrorKind::PermissionDenied.into());
    }
    let mut file = crate::platform::open_log(path, false, false)?;
    if !valid_log(folder, path) {
        return Err(io::ErrorKind::PermissionDenied.into());
    }
    tail_reader(&mut file)
}

fn tail_reader(reader: &mut (impl Read + Seek)) -> io::Result<Vec<String>> {
    let size = reader.seek(SeekFrom::End(0))?;
    let start = size.saturating_sub(GAME_LOG_TAIL_BYTES);
    reader.seek(SeekFrom::Start(start))?;
    let mut bytes = Vec::new();
    reader.take(GAME_LOG_TAIL_BYTES).read_to_end(&mut bytes)?;
    let complete = if start == 0 {
        bytes.as_slice()
    } else {
        // The first line may start before the bounded suffix; never show a misleading fragment.
        bytes
            .iter()
            .position(|&byte| byte == b'\n')
            .map_or(&[][..], |index| &bytes[index + 1..])
    };
    let text = String::from_utf8_lossy(complete);
    let mut lines: Vec<_> = text
        .lines()
        .rev()
        .take(GAME_LOG_TAIL_LINES)
        .map(str::to_owned)
        .collect();
    lines.reverse();
    Ok(lines)
}

fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner)
}

#[cfg(test)]
mod tests {
    use std::fs;
    use std::io::{self, Cursor, Read, Seek, SeekFrom};
    use std::path::{Path, PathBuf};
    use std::process::ExitStatus;
    use std::sync::Arc;
    use std::sync::atomic::{AtomicBool, Ordering};
    use std::time::Duration;

    use gdl_fixtures::{link_folder, snapshot, symlink_file_where_allowed};
    use gdl_install::{LOGS_DIR, LaunchError, STATE_DIR};

    use crate::log::LauncherLog;
    use crate::view::game::GameState;

    use super::{
        GAME_LOG_TAIL_BYTES, GAME_LOG_TAIL_LINES, GAME_QUICK_EXIT, GameExit, GameWatch, log_tail,
        tail_reader, valid_log,
    };

    const LOG_NAME: &str = "game-20261201T120000Z.log";

    #[cfg(windows)]
    fn status(code: u32) -> ExitStatus {
        use std::os::windows::process::ExitStatusExt;
        ExitStatus::from_raw(code)
    }

    #[cfg(unix)]
    fn status(code: i32) -> ExitStatus {
        use std::os::unix::process::ExitStatusExt;
        ExitStatus::from_raw(code << 8)
    }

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

    fn put_log(folder: &Path) -> PathBuf {
        let logs = folder.join(STATE_DIR).join(LOGS_DIR);
        fs::create_dir_all(&logs).unwrap();
        let path = logs.join(LOG_NAME);
        fs::write(&path, b"synthetic first\nsynthetic last\n").unwrap();
        path
    }

    #[test]
    fn a_refused_start_preserves_idle_and_joins_its_unused_watcher() {
        let dir = tempfile::tempdir().unwrap();
        let log = Arc::new(LauncherLog::new(&dir.path().join("local-data")));
        let called = Arc::new(AtomicBool::new(false));
        let callback_called = called.clone();
        let detail = "synthetic system refused to start the game; ".repeat(20);
        let mut watch = GameWatch::default();
        let result = watch.launch(
            &dir.path().join("game"),
            || Err(LaunchError::Start(io::Error::other(detail.clone()))),
            log,
            move |_| callback_called.store(true, Ordering::Relaxed),
        );
        // Reap the reserved receiver before any assertion can unwind this test.
        let workers = watch.take_workers();
        let worker_count = workers.len();
        for worker in workers {
            worker.join().unwrap();
        }
        assert_eq!(worker_count, 1);
        assert_eq!(watch.status(), GameState::default());
        assert!(!called.load(Ordering::Relaxed));
        let error = result.unwrap_err();
        assert_eq!(
            error.to_string(),
            format!("The game did not start: {detail}")
        );
        assert!(matches!(error, LaunchError::Start(_)));
        assert!(watch.take_workers().is_empty());
    }

    #[test]
    fn only_success_at_or_after_the_quick_exit_boundary_is_expected() {
        for (status, duration, expected_code, unexpected) in [
            (
                Some(status(0)),
                GAME_QUICK_EXIT - Duration::from_nanos(1),
                Some(0),
                true,
            ),
            (Some(status(0)), GAME_QUICK_EXIT, Some(0), false),
            (
                Some(status(0)),
                GAME_QUICK_EXIT + Duration::from_nanos(1),
                Some(0),
                false,
            ),
            (Some(status(3)), GAME_QUICK_EXIT, Some(3), true),
            (None, GAME_QUICK_EXIT, None, true),
        ] {
            let tail = vec!["synthetic last line".into()];
            let exit = GameExit::from_status(status, duration, GAME_QUICK_EXIT, tail.clone());
            assert_eq!(exit.code, expected_code);
            assert_eq!(exit.signal, None);
            assert_eq!(exit.duration, duration);
            assert_eq!(exit.unexpected, unexpected);
            assert_eq!(exit.tail, tail);
        }
    }

    #[cfg(unix)]
    #[test]
    fn a_signal_is_kept_separately_and_is_always_unexpected() {
        use std::os::unix::process::ExitStatusExt;

        let exit = GameExit::from_status(
            Some(ExitStatus::from_raw(15)),
            GAME_QUICK_EXIT,
            GAME_QUICK_EXIT,
            Vec::new(),
        );
        assert_eq!(exit.code, None);
        assert_eq!(exit.signal, Some(15));
        assert!(exit.unexpected);
    }

    #[test]
    fn the_tail_reads_only_its_byte_budget_and_keeps_twenty_lines_in_order() {
        let mut bytes = vec![b'x'; usize::try_from(GAME_LOG_TAIL_BYTES).unwrap() * 2];
        bytes.push(b'\n');
        for number in 0..30 {
            bytes.extend_from_slice(format!("line {number}\n").as_bytes());
        }
        let mut reader = Counted {
            reader: Cursor::new(bytes),
            bytes: 0,
        };
        let tail = tail_reader(&mut reader).unwrap();
        assert_eq!(tail.len(), GAME_LOG_TAIL_LINES);
        assert_eq!(
            tail,
            (10..30)
                .map(|number| format!("line {number}"))
                .collect::<Vec<_>>()
        );
        assert_eq!(reader.bytes, usize::try_from(GAME_LOG_TAIL_BYTES).unwrap());
    }

    #[test]
    fn the_tail_handles_crlf_empty_lines_and_invalid_utf8_without_losing_the_last_line() {
        let mut reader = Cursor::new(b"first\r\nbad\xff\r\n\r\nlast");
        assert_eq!(
            tail_reader(&mut reader).unwrap(),
            ["first", "bad\u{fffd}", "", "last"]
        );
        assert!(tail_reader(&mut Cursor::new(b"")).unwrap().is_empty());
    }

    #[test]
    fn a_line_larger_than_the_budget_never_becomes_a_misleading_fragment() {
        let bytes = vec![b'x'; usize::try_from(GAME_LOG_TAIL_BYTES).unwrap() + 1];
        let mut reader = Counted {
            reader: Cursor::new(bytes),
            bytes: 0,
        };
        assert!(tail_reader(&mut reader).unwrap().is_empty());
        assert_eq!(reader.bytes, usize::try_from(GAME_LOG_TAIL_BYTES).unwrap());
    }

    #[test]
    fn only_an_exact_regular_game_log_in_its_own_folder_is_read() {
        let dir = tempfile::tempdir().unwrap();
        let folder = dir.path().join("game");
        let path = put_log(&folder);
        assert!(valid_log(&folder, &path));
        assert_eq!(
            log_tail(&folder, &path).unwrap(),
            ["synthetic first", "synthetic last"]
        );
        let logs = path.parent().unwrap();
        let wrong_name = logs.join("launcher-2026-12-01.log");
        fs::write(&wrong_name, b"not a game log").unwrap();
        let directory = logs.join("game-20261201T120001Z.log");
        fs::create_dir(&directory).unwrap();
        let nested = logs.join("nested").join(LOG_NAME);
        fs::create_dir(nested.parent().unwrap()).unwrap();
        fs::write(&nested, b"nested log").unwrap();
        for refused in [
            wrong_name,
            directory,
            nested,
            logs.join("game-20261201T120002Z.log"),
        ] {
            assert!(!valid_log(&folder, &refused));
            assert_eq!(
                log_tail(&folder, &refused).unwrap_err().kind(),
                io::ErrorKind::PermissionDenied
            );
        }
        assert!(!valid_log(&dir.path().join("other-game"), &path));
    }

    #[test]
    fn a_replaced_installation_or_log_parent_never_exposes_its_target() {
        for component in ["root", "state", "logs"] {
            let dir = tempfile::tempdir().unwrap();
            let folder = dir.path().join("game");
            let path = put_log(&folder);
            let replaced = match component {
                "root" => folder.clone(),
                "state" => folder.join(STATE_DIR),
                "logs" => folder.join(STATE_DIR).join(LOGS_DIR),
                _ => unreachable!(),
            };
            let moved = dir.path().join("moved");
            fs::rename(&replaced, &moved).unwrap();
            link_folder(&replaced, &moved).unwrap();
            let before = snapshot(&moved).unwrap();
            assert!(!valid_log(&folder, &path), "{component}");
            assert_eq!(
                log_tail(&folder, &path).unwrap_err().kind(),
                io::ErrorKind::PermissionDenied
            );
            assert_eq!(snapshot(&moved).unwrap(), before, "{component}");
        }
    }

    #[test]
    fn a_replaced_game_log_file_is_not_followed() {
        let dir = tempfile::tempdir().unwrap();
        let folder = dir.path().join("game");
        let path = put_log(&folder);
        let moved = dir.path().join("moved.log");
        fs::rename(&path, &moved).unwrap();
        if !symlink_file_where_allowed(&path, &moved) {
            eprintln!("skipped: this account may not make symbolic file links");
            return;
        }
        assert!(!valid_log(&folder, &path));
        assert_eq!(
            log_tail(&folder, &path).unwrap_err().kind(),
            io::ErrorKind::PermissionDenied
        );
        assert!(crate::platform::open_log(&path, false, false).is_err());
        assert_eq!(
            fs::read(&moved).unwrap(),
            b"synthetic first\nsynthetic last\n"
        );
    }
}
