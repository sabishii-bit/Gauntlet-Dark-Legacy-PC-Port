use std::ffi::{OsStr, OsString};
use std::fs::File;
use std::io;
use std::os::fd::AsRawFd;
use std::os::unix::process::ExitStatusExt;
use std::path::Path;
use std::process::ExitStatus;
use std::time::{Duration, Instant};

use gdl_files::Cancel;

use crate::probe::{Followed, GameStartError, follow, named_probe_command, start, stop};

pub(super) const WINDOW_ARGV0: &str = "gdl-launcher";
const PROBE_ARGUMENT: &str = "--probe";
const OWN_DESCRIPTORS: &str = "/proc/self/fd";
const TRACE_VARIABLES: [(&str, &str); 3] = [
    ("LD_TRACE_LOADED_OBJECTS", "1"),
    ("LD_WARN", "yes"),
    ("LD_BIND_NOW", "yes"),
];

#[derive(Debug)]
pub enum ProbeStatus {
    Exited(i32),
    Signalled(i32),
    TimedOut,
    NotStarted(io::Error),
}

#[derive(Debug)]
pub struct ProbeRun {
    pub status: ProbeStatus,
    pub stdout: String,
    pub stderr: String,
    pub elapsed: Duration,
}

pub fn probe_window(
    copy: &File,
    env: &[(OsString, OsString)],
    trace: bool,
    limit: Duration,
) -> ProbeRun {
    let begun = Instant::now();
    let ended = |status| ProbeRun {
        status,
        stdout: String::new(),
        stderr: String::new(),
        elapsed: begun.elapsed(),
    };
    let program = Path::new(OWN_DESCRIPTORS).join(copy.as_raw_fd().to_string());
    let (args, env) = if trace {
        (&[][..], traced(env))
    } else {
        (&[PROBE_ARGUMENT][..], env.to_vec())
    };
    let mut command = match named_probe_command(&program, OsStr::new(WINDOW_ARGV0), args, &env) {
        Ok(command) => command,
        Err(error) => return ended(ProbeStatus::NotStarted(error)),
    };
    let cancel = Cancel::default();
    let mut child = match start(&mut command, &cancel) {
        Ok(child) => child,
        Err(error) => return ended(ProbeStatus::NotStarted(io_error(error))),
    };
    match follow(&mut child, Instant::now() + limit, &cancel) {
        Ok(Followed::Ended(status, output)) => {
            let (stdout, stderr) = output.into_streams();
            ProbeRun {
                status: status_of(status),
                stdout: String::from_utf8_lossy(&stdout).into_owned(),
                stderr: String::from_utf8_lossy(&stderr).into_owned(),
                elapsed: begun.elapsed(),
            }
        }
        Ok(Followed::TimedOut | Followed::Cancelled) => {
            let _ = stop(&mut child);
            ended(ProbeStatus::TimedOut)
        }
        Err(error) => {
            let _ = stop(&mut child);
            ended(ProbeStatus::NotStarted(io_error(error)))
        }
    }
}

fn traced(env: &[(OsString, OsString)]) -> Vec<(OsString, OsString)> {
    let mut traced: Vec<(OsString, OsString)> = env
        .iter()
        .filter(|(name, _)| !TRACE_VARIABLES.iter().any(|(traced, _)| name == traced))
        .cloned()
        .collect();
    traced.extend(
        TRACE_VARIABLES
            .iter()
            .map(|&(name, value)| (OsString::from(name), OsString::from(value))),
    );
    traced
}

fn status_of(status: ExitStatus) -> ProbeStatus {
    match (status.code(), status.signal()) {
        (Some(code), _) => ProbeStatus::Exited(code),
        (None, Some(signal)) => ProbeStatus::Signalled(signal),
        (None, None) => ProbeStatus::Exited(-1),
    }
}

fn io_error(error: GameStartError) -> io::Error {
    match error {
        GameStartError::Start(error) | GameStartError::Io(error) => error,
        other => io::Error::other(other.to_string()),
    }
}
