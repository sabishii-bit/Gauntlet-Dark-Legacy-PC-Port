//! The crate's direct calls into the system, each behind a safe function. Nothing else in the
//! crate may use `unsafe`.

#[cfg(target_os = "linux")]
mod linux;
#[cfg(windows)]
mod windows;

#[cfg(target_os = "linux")]
pub(crate) use linux::{file_system_of, renameat2_noreplace};
#[cfg(windows)]
pub use windows::on_fixed_drive;
#[cfg(windows)]
pub(crate) use windows::{available_to_caller, move_file};
