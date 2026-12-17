//! A standalone game or launcher copy that never enters a unit-test harness.
#![deny(unsafe_code)]

#[allow(unsafe_code)]
mod platform;
mod protocol;

use std::collections::BTreeMap;
use std::env;
use std::ffi::OsStr;
use std::fmt::Write as _;
use std::fs;
use std::io::{self, Write};
use std::path::{Path, PathBuf};
use std::process;
use std::time::{Duration, Instant};

use protocol::{
    STAND_IN_ENVIRONMENT, STAND_IN_ERRORS, STAND_IN_EXIT, STAND_IN_FAILED, STAND_IN_HOLD,
    STAND_IN_HOLD_LIMIT, STAND_IN_HOLD_WAIT, STAND_IN_OUTPUT, STAND_IN_PROBE, STAND_IN_PROBE_EXIT,
    STAND_IN_PROBE_STDERR, STAND_IN_RECORD, STAND_IN_SLEEP,
};

/// How often a held fixture checks for its test's release.
const HOLD_POLL: Duration = Duration::from_millis(10);

/// Where Linux lists this process's open descriptors.
#[cfg(target_os = "linux")]
const OWN_DESCRIPTORS: &str = "/proc/self/fd";

fn main() {
    let error_mode = platform::initial_error_mode();
    let played = std::panic::catch_unwind(|| run(error_mode));
    process::exit(match played {
        Ok(Ok(code)) => code,
        Ok(Err(_)) | Err(_) => STAND_IN_FAILED,
    });
}

/// Reports the supplied environment or records an ordinary start before waiting and exiting.
fn run(error_mode: Option<u32>) -> io::Result<i32> {
    let args: Vec<_> = env::args_os().collect();
    if args.len() == 2 && args[1] == STAND_IN_ENVIRONMENT {
        writeln!(io::stdout().lock(), "{}", environment())?;
        return Ok(0);
    }
    if args.len() == 2 && args[1] == STAND_IN_PROBE {
        return answer_probe();
    }
    let record = env::var_os(STAND_IN_RECORD)
        .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "no recording path"))?;
    let record = Path::new(&record);
    if !record.is_absolute() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "relative recording path",
        ));
    }
    let sleep = Duration::from_millis(asked_number(STAND_IN_SLEEP)?.unwrap_or(0));
    let exit = asked_number(STAND_IN_EXIT)?.unwrap_or(0);
    let hold = asked_hold()?;
    let mut fields = vec![
        format!("\"folder\":{}", os_text(env::current_dir()?.as_os_str())),
        format!(
            "\"args\":[{}]",
            args.iter()
                .map(|arg| os_text(arg))
                .collect::<Vec<_>>()
                .join(",")
        ),
        format!("\"variables\":{}", environment()),
    ];
    if let Some(mode) = error_mode {
        fields.push(format!("\"errorMode\":{mode}"));
    }
    #[cfg(target_os = "linux")]
    {
        let descriptors = open_descriptors()?;
        fields.push(format!(
            "\"descriptors\":[{}]",
            descriptors
                .iter()
                .map(u32::to_string)
                .collect::<Vec<_>>()
                .join(",")
        ));
        fields.push(format!(
            "\"descriptorFiles\":{{{}}}",
            descriptor_files(&descriptors)
        ));
    }
    fs::write(record, format!("{{{}}}", fields.join(",")))?;
    writeln!(io::stdout().lock(), "{STAND_IN_OUTPUT}")?;
    writeln!(io::stderr().lock(), "{STAND_IN_ERRORS}")?;
    std::thread::sleep(sleep);
    if let Some((marker, wait)) = hold {
        wait_for_release(&marker, wait)?;
    }
    Ok(exit)
}

fn answer_probe() -> io::Result<i32> {
    if let Some(text) = env::var_os(STAND_IN_PROBE_STDERR) {
        writeln!(io::stderr().lock(), "{}", text.to_string_lossy())?;
    }
    std::thread::sleep(Duration::from_millis(
        asked_number(STAND_IN_SLEEP)?.unwrap_or(0),
    ));
    Ok(asked_number(STAND_IN_PROBE_EXIT)?.unwrap_or(0))
}

/// Reads the optional test hold as a pair so an incomplete instruction cannot wait forever.
fn asked_hold() -> io::Result<Option<(PathBuf, Duration)>> {
    let marker = env::var_os(STAND_IN_HOLD);
    let wait = asked_number::<u64>(STAND_IN_HOLD_WAIT)?;
    match (marker, wait) {
        (None, None) => Ok(None),
        (Some(marker), Some(wait)) => {
            let marker = PathBuf::from(marker);
            let wait = Duration::from_millis(wait);
            if marker.is_absolute() && wait <= STAND_IN_HOLD_LIMIT {
                Ok(Some((marker, wait)))
            } else {
                Err(io::Error::new(io::ErrorKind::InvalidInput, "invalid hold"))
            }
        }
        _ => Err(io::Error::new(io::ErrorKind::InvalidInput, "incomplete hold")),
    }
}

/// A missed release is a fixture failure, never a successful exit that could hide a race.
fn wait_for_release(marker: &Path, wait: Duration) -> io::Result<()> {
    let begun = Instant::now();
    loop {
        match fs::symlink_metadata(marker) {
            Err(error) if error.kind() == io::ErrorKind::NotFound => return Ok(()),
            Err(error) => return Err(error),
            Ok(metadata) if metadata.is_file() => {}
            Ok(_) => {
                return Err(io::Error::new(
                    io::ErrorKind::InvalidInput,
                    "hold marker is not a regular file",
                ));
            }
        }
        if begun.elapsed() >= wait {
            return Err(io::Error::new(io::ErrorKind::TimedOut, "hold was not released"));
        }
        std::thread::sleep(HOLD_POLL.min(wait.saturating_sub(begun.elapsed())));
    }
}

/// All environment entries as a stable JSON object, with the same lossy UTF-8 as test records.
fn environment() -> String {
    let entries: BTreeMap<String, String> = env::vars_os()
        .map(|(name, value)| {
            (
                name.to_string_lossy().into_owned(),
                value.to_string_lossy().into_owned(),
            )
        })
        .collect();
    format!(
        "{{{}}}",
        entries
            .iter()
            .map(|(name, value)| format!("{}:{}", text(name), text(value)))
            .collect::<Vec<_>>()
            .join(",")
    )
}

/// A system string encoded as one JSON string.
fn os_text(value: &OsStr) -> String {
    text(&value.to_string_lossy())
}

/// Escapes JSON's quotes, backslashes and control characters while preserving Unicode text.
fn text(value: &str) -> String {
    let mut result = String::from("\"");
    for ch in value.chars() {
        match ch {
            '"' => result.push_str("\\\""),
            '\\' => result.push_str("\\\\"),
            '\n' => result.push_str("\\n"),
            '\r' => result.push_str("\\r"),
            '\t' => result.push_str("\\t"),
            ch if ch < ' ' => {
                write!(result, "\\u{:04x}", u32::from(ch)).expect("a string accepts text")
            }
            ch => result.push(ch),
        }
    }
    result.push('"');
    result
}

/// Reads an optional numeric instruction, refusing malformed values.
fn asked_number<T: std::str::FromStr>(variable: &str) -> io::Result<Option<T>> {
    let Some(value) = env::var_os(variable) else {
        return Ok(None);
    };
    value
        .to_str()
        .and_then(|value| value.parse().ok())
        .map(Some)
        .ok_or_else(|| {
            io::Error::new(
                io::ErrorKind::InvalidInput,
                format!("{variable} holds no number"),
            )
        })
}

/// The descriptors open before the record is written, excluding the descriptor listing itself.
#[cfg(target_os = "linux")]
fn open_descriptors() -> io::Result<Vec<u32>> {
    let listing = Path::new(OWN_DESCRIPTORS);
    let listed = fs::canonicalize(listing)?;
    let mut descriptors = Vec::new();
    for entry in fs::read_dir(listing)? {
        let name = entry?.file_name();
        if fs::read_link(listing.join(&name)).is_ok_and(|target| target == listed) {
            continue;
        }
        let descriptor = name
            .to_str()
            .and_then(|name| name.parse().ok())
            .ok_or_else(|| io::Error::other("a descriptor's name is no number"))?;
        descriptors.push(descriptor);
    }
    descriptors.sort_unstable();
    Ok(descriptors)
}

#[cfg(target_os = "linux")]
fn descriptor_files(descriptors: &[u32]) -> String {
    use std::os::unix::fs::MetadataExt;

    let listing = Path::new(OWN_DESCRIPTORS);
    descriptors
        .iter()
        .filter_map(|descriptor| {
            let link = listing.join(descriptor.to_string());
            let metadata = fs::metadata(&link).ok()?;
            let target = fs::read_link(&link).ok()?;
            Some(format!(
                "\"{descriptor}\":{{\"dev\":{},\"ino\":{},\"target\":{}}}",
                metadata.dev(),
                metadata.ino(),
                os_text(target.as_os_str())
            ))
        })
        .collect::<Vec<_>>()
        .join(",")
}
