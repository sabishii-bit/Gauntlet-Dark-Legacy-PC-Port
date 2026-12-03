//! Bounded ownership of test-created processes, including cleanup during a failed assertion.

use std::io::{self, Read};
use std::process::{Child, Command, ExitStatus, Output};
use std::thread;
use std::time::{Duration, Instant};

/// How long a controlled test program may run before it is ended and reaped.
const CHILD_WAIT: Duration = Duration::from_secs(60);
/// How often a wait checks whether its child has ended.
const CHILD_POLL: Duration = Duration::from_millis(10);
/// The longest Linux may temporarily refuse a just-written executable.
const TEXT_BUSY_WAIT: Duration = Duration::from_secs(8);
/// ETXTBSY, returned while an executable's file is still open for writing.
const TEXT_BUSY: i32 = 26;
/// The most output retained from either stream of a synthetic test program.
const MAX_OUTPUT_BYTES: u64 = 1024 * 1024;

/// A child started by a test, killed and reaped if its owner leaves before it ends.
#[derive(Debug)]
pub struct TestChild {
    child: Child,
    deadline: Instant,
    ended: Option<ExitStatus>,
}

impl TestChild {
    /// Immediately takes ownership of a just-started child with the ordinary test deadline.
    pub fn new(child: Child) -> Self {
        Self::with_timeout(child, CHILD_WAIT)
    }

    /// Immediately takes ownership with a test-specific deadline.
    pub fn with_timeout(child: Child, wait: Duration) -> Self {
        Self {
            child,
            deadline: Instant::now() + wait,
            ended: None,
        }
    }

    /// Starts a prepared test command, retrying a temporary Linux executable-file conflict.
    /// The caller supplies its stream redirections and hidden-window flags.
    pub fn spawn(command: &mut Command) -> io::Result<Self> {
        let begun = Instant::now();
        loop {
            match command.spawn() {
                Ok(child) => return Ok(Self::new(child)),
                Err(error)
                    if cfg!(target_os = "linux")
                        && error.raw_os_error() == Some(TEXT_BUSY)
                        && begun.elapsed() < TEXT_BUSY_WAIT =>
                {
                    thread::sleep(CHILD_POLL)
                }
                Err(error) => return Err(error),
            }
        }
    }

    /// Starts a fixture without creating a Windows console, keeping the ordinary deadline
    /// and ownership rules. The caller still supplies the command and stream redirections.
    pub fn spawn_hidden(command: &mut Command) -> io::Result<Self> {
        #[cfg(windows)]
        {
            use std::os::windows::process::CommandExt;
            command.creation_flags(crate::folder::CREATE_NO_WINDOW);
        }
        Self::spawn(command)
    }

    /// The identifier of this owned child.
    pub fn id(&self) -> u32 {
        self.child.id()
    }

    /// Checks and reaps an exited child without waiting.
    pub fn try_wait(&mut self) -> io::Result<Option<ExitStatus>> {
        if self.ended.is_none() {
            self.ended = self.child.try_wait()?;
        }
        Ok(self.ended)
    }

    /// Waits up to the deadline, ending and reaping this child before reporting a timeout.
    pub fn wait(&mut self) -> io::Result<ExitStatus> {
        loop {
            match self.try_wait() {
                Ok(Some(status)) => return Ok(status),
                Ok(None) => {}
                Err(error) => {
                    let _ = self.end();
                    return Err(error);
                }
            }
            if Instant::now() >= self.deadline {
                self.end()?;
                return Err(io::Error::new(
                    io::ErrorKind::TimedOut,
                    "test child exceeded its deadline",
                ));
            }
            thread::sleep(CHILD_POLL);
        }
    }

    /// Drains both captured streams while waiting, retaining bounded output from each.
    pub fn wait_with_output(mut self) -> io::Result<Output> {
        drop(self.child.stdin.take());
        let stdout = self.child.stdout.take();
        let stderr = self.child.stderr.take();
        thread::scope(|scope| {
            let stdout = scope.spawn(move || read_output(stdout));
            let stderr = scope.spawn(move || read_output(stderr));
            let status = self.wait();
            if status.is_err() {
                // Readers must see their pipe close before the scope joins them.
                let _ = self.end();
            }
            let stdout = stdout
                .join()
                .map_err(|_| io::Error::other("stdout reader panicked"))?;
            let stderr = stderr
                .join()
                .map_err(|_| io::Error::other("stderr reader panicked"))?;
            Ok(Output {
                status: status?,
                stdout: stdout?,
                stderr: stderr?,
            })
        })
    }

    /// Ends only the owned process and reaps it, tolerating its exit between the check and kill.
    fn end(&mut self) -> io::Result<ExitStatus> {
        if let Ok(Some(status)) = self.try_wait() {
            return Ok(status);
        }
        let killed = self.child.kill();
        let waited = self.child.wait();
        match waited {
            Ok(status) => {
                self.ended = Some(status);
                Ok(status)
            }
            Err(error) => {
                killed?;
                Err(error)
            }
        }
    }
}

impl Drop for TestChild {
    fn drop(&mut self) {
        let _ = self.end();
    }
}

/// Drains a pipe into a bounded buffer; a larger output is a fixture failure.
fn read_output(pipe: Option<impl Read>) -> io::Result<Vec<u8>> {
    let mut bytes = Vec::new();
    if let Some(pipe) = pipe {
        pipe.take(MAX_OUTPUT_BYTES + 1).read_to_end(&mut bytes)?;
        if bytes.len() as u64 > MAX_OUTPUT_BYTES {
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                "test child output is too large",
            ));
        }
    }
    Ok(bytes)
}

#[cfg(test)]
mod tests {
    use std::fs;
    use std::io;
    use std::process::{Command, Stdio};
    use std::thread;
    use std::time::{Duration, Instant};

    use crate::{STAND_IN_OUTPUT, StandInAsk, place_stand_in};

    use super::TestChild;

    /// A sleeping fixture gives cleanup enough time to prove it did not wait for natural exit.
    const LONG_SLEEP: Duration = Duration::from_secs(30);
    /// A test's own short deadline for observing cleanup or an initial record.
    const OBSERVE_WAIT: Duration = Duration::from_secs(5);
    /// The deliberately expired wait used to exercise timeout cleanup.
    const SHORT_WAIT: Duration = Duration::from_millis(50);

    fn sleeping() -> (tempfile::TempDir, TestChild) {
        let dir = tempfile::tempdir().unwrap();
        let program = dir
            .path()
            .join(if cfg!(windows) { "sleep.exe" } else { "sleep" });
        place_stand_in(&program).unwrap();
        let record = dir.path().join("record.json");
        let ask = StandInAsk {
            record: record.clone(),
            sleep: LONG_SLEEP,
            exit: 0,
        };
        let mut command = Command::new(&program);
        command
            .current_dir(dir.path())
            .env_clear()
            .envs(ask.environment(std::env::vars_os()))
            .stdin(Stdio::null())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped());
        let mut child = TestChild::spawn_hidden(&mut command).unwrap();
        let begun = Instant::now();
        while !record.is_file() {
            assert!(child.try_wait().unwrap().is_none());
            assert!(
                begun.elapsed() < OBSERVE_WAIT,
                "the fixture did not record its start"
            );
            thread::sleep(super::CHILD_POLL);
        }
        (dir, child)
    }

    #[test]
    fn a_timed_out_child_is_ended_and_reaped_before_returning() {
        let (_dir, mut child) = sleeping();
        child.deadline = Instant::now() + SHORT_WAIT;
        assert_eq!(child.wait().unwrap_err().kind(), io::ErrorKind::TimedOut);
        assert!(child.try_wait().unwrap().is_some());
        assert!(child.ended.is_some());
    }

    #[test]
    fn output_capture_keeps_its_deadline() {
        let (_dir, mut child) = sleeping();
        child.deadline = Instant::now() + SHORT_WAIT;
        let begun = Instant::now();
        let error = child.wait_with_output().unwrap_err();
        assert_eq!(error.kind(), io::ErrorKind::TimedOut);
        assert!(begun.elapsed() < OBSERVE_WAIT);
    }

    #[test]
    fn unwinding_ends_the_owned_child_and_closes_its_streams() {
        use std::io::Read;
        let (dir, mut child) = sleeping();
        let mut output = child.child.stdout.take().unwrap();
        let begun = Instant::now();
        let failed = std::panic::catch_unwind(move || {
            let _owned = child;
            panic!("a test assertion failed after starting its child");
        });
        assert!(failed.is_err());
        let mut text = String::new();
        output.read_to_string(&mut text).unwrap();
        assert!(text.contains(STAND_IN_OUTPUT));
        assert!(begun.elapsed() < OBSERVE_WAIT);
        assert!(fs::read(dir.path().join("record.json")).is_ok());
    }
}
