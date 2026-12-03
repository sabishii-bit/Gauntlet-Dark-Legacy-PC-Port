//! The launcher window's logic without the window: its modes, the plans it shows, the jobs it runs
//! and their events, where an update comes from, the error codes the page turns into words, the
//! headless modes and what they print of the Legends expansions, the extraction of a Legends
//! expansion's tree into a new folder, and whether the window may start under the process's token
//! or user.
#![forbid(unsafe_code)]

pub mod codes;
pub mod error;
pub mod expansion_report;
pub mod extraction;
pub mod handing_over;
pub mod headless;
pub mod mode;
pub mod prefs;
pub mod privilege;
pub mod startup;
pub mod updating;
pub mod view;
pub mod window_args;
pub mod window_start;
