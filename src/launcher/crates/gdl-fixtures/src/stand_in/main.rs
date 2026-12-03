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
use std::path::Path;
use std::process;
use std::time::Duration;

use protocol::{
    STAND_IN_ENVIRONMENT, STAND_IN_ERRORS, STAND_IN_EXIT, STAND_IN_FAILED, STAND_IN_OUTPUT,
    STAND_IN_RECORD, STAND_IN_SLEEP,
};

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
    fields.push(format!(
        "\"descriptors\":[{}]",
        open_descriptors()?
            .iter()
            .map(u32::to_string)
            .collect::<Vec<_>>()
            .join(",")
    ));
    fs::write(record, format!("{{{}}}", fields.join(",")))?;
    writeln!(io::stdout().lock(), "{STAND_IN_OUTPUT}")?;
    writeln!(io::stderr().lock(), "{STAND_IN_ERRORS}")?;
    std::thread::sleep(sleep);
    Ok(exit)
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
