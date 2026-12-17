//! The variables and output shared by the stand-in and the tests that start it.

use std::time::Duration;

/// The variable naming the file in which the stand-in records what it found.
pub const STAND_IN_RECORD: &str = "GDL_STAND_IN_RECORD";
/// The variable giving how many milliseconds the stand-in waits before exiting; unset, none.
pub const STAND_IN_SLEEP: &str = "GDL_STAND_IN_SLEEP";
/// The variable giving the stand-in's exit code; unset, zero.
pub const STAND_IN_EXIT: &str = "GDL_STAND_IN_EXIT";
/// The optional marker whose removal releases the stand-in after its recording and sleep.
pub const STAND_IN_HOLD: &str = "GDL_STAND_IN_HOLD";
/// The maximum wait for the marker to disappear, in milliseconds; required with the marker.
pub const STAND_IN_HOLD_WAIT: &str = "GDL_STAND_IN_HOLD_WAIT";
/// The longest a marker may keep the fixture alive without being released.
pub const STAND_IN_HOLD_LIMIT: Duration = Duration::from_secs(60);
/// The line the stand-in writes to standard output.
pub const STAND_IN_OUTPUT: &str = "the game's stand-in writes to its output";
/// The line the stand-in writes to standard error.
pub const STAND_IN_ERRORS: &str = "the game's stand-in writes to its errors";
/// The exit code for missing or malformed instructions, or a record that could not be written.
pub const STAND_IN_FAILED: i32 = 86;
/// The argument that prints the exact environment as JSON, even when it is empty.
pub const STAND_IN_ENVIRONMENT: &str = "--environment";
pub const STAND_IN_PROBE: &str = "--probe";
pub const STAND_IN_PROBE_EXIT: &str = "GDL_STAND_IN_PROBE_EXIT";
pub const STAND_IN_PROBE_STDERR: &str = "GDL_STAND_IN_PROBE_STDERR";
