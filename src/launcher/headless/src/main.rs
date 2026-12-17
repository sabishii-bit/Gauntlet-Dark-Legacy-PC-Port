//! The launcher's modes without a window and, on Linux, the entry program that starts the window.
//! Only its `platform` module may call the OS directly.
#![deny(unsafe_code)]

#[cfg(target_os = "linux")]
mod entry;
#[cfg(target_os = "linux")]
mod entry_native;
#[cfg(all(test, target_os = "linux"))]
mod entry_tests;

use std::ffi::OsString;
#[cfg(not(target_os = "linux"))]
use std::io;
use std::process::ExitCode;

use gdl_session::headless::{Build, OwnFile};

/// The optional features this build carries, which `--check-payload` reports.
#[cfg(not(feature = "test-hooks"))]
const FEATURES: &[&str] = &[];

/// The optional features this build carries, which `--check-payload` reports: the test hooks,
/// so that the program a rehearsal of an update builds is never taken for a release.
#[cfg(feature = "test-hooks")]
const FEATURES: &[&str] = &["test-hooks"];

fn main() -> ExitCode {
    // Opened before anything else, so a later rename of this file cannot change what is read.
    let own = gdl_session::headless::open_own_file();
    let args: Vec<OsString> = std::env::args_os().skip(1).collect();
    let build = Build {
        version: env!("GDL_VERSION"),
        features: FEATURES,
    };
    ExitCode::from(start(own, &args, build))
}

#[cfg(target_os = "linux")]
fn start(own: OwnFile, args: &[OsString], build: Build<'static>) -> u8 {
    entry::EntryFacade::new(entry_native::Native::new(build), build.version).run(own, args)
}

#[cfg(not(target_os = "linux"))]
fn start(mut own: OwnFile, args: &[OsString], build: Build<'static>) -> u8 {
    let (mut out, mut err) = (io::stdout().lock(), io::stderr().lock());
    gdl_session::headless::run(args, &build, &mut own, &mut out, &mut err)
        .unwrap_or_else(|| gdl_session::headless::usage(&mut err))
}
