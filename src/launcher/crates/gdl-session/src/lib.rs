//! The launcher window's logic without the window: its modes, the plans it shows, the jobs it runs
//! and their events, where an update comes from, what an automatic run does with a start the game
//! hands over, the error codes the page turns into words, the headless modes and what they print
//! of the Legends expansions, the extraction of a Legends expansion's tree into a new folder, and
//! whether the window may start under the process's token or user.
#![forbid(unsafe_code)]

pub mod automatic;
pub mod bundle_environment;
pub mod check_states;
pub mod codes;
pub mod diagnostics;
pub mod distribution;
pub mod entry_log;
pub mod entry_route;
pub mod error;
pub mod expansion_cards;
pub mod expansion_report;
pub mod extraction;
pub mod game;
pub mod handing_over;
pub mod headless;
pub mod job;
pub mod links;
pub mod loader_verdict;
pub mod log;
pub mod mode;
pub mod path_arg;
pub mod plans;
mod playing;
pub mod prefs;
pub mod privilege;
mod release_notes;
pub mod session;
pub mod startup;
pub mod updating;
pub mod view;
pub mod web_engine_env;
pub mod window_args;
pub mod window_start;

#[cfg(all(test, feature = "test-hooks"))]
mod test_support {
    /// Interrupted-install parents share this guard until their child has been reaped.
    pub(crate) static INTERRUPTED_CHILD: std::sync::Mutex<()> = std::sync::Mutex::new(());
}

/// File-open options that prevent a replaced log name from following a link or waiting on a
/// pipe. The flags are fixed by the supported systems' file APIs; all calls go through std.
mod platform {
    use std::fs::{File, OpenOptions};
    use std::io;
    use std::path::Path;

    /// Linux x86-64: refuse a symbolic link at the name being opened.
    #[cfg(all(target_os = "linux", target_arch = "x86_64"))]
    const O_NOFOLLOW: i32 = 0x20000;
    /// Linux x86-64: opening a pipe must not wait for its other end.
    #[cfg(all(target_os = "linux", target_arch = "x86_64"))]
    const O_NONBLOCK: i32 = 0x800;
    /// Windows: open the reparse point itself so its handle can be refused before any I/O.
    #[cfg(windows)]
    const FILE_FLAG_OPEN_REPARSE_POINT: u32 = 0x0020_0000;

    /// Opens a regular file without following a link at its name. Appends never truncate, and
    /// creation is exclusive; an unsupported system is refused before the path is opened.
    pub(crate) fn open_log(path: &Path, append: bool, create: bool) -> io::Result<File> {
        let mut options = OpenOptions::new();
        options.read(!append).append(append).create_new(create);
        #[cfg(all(target_os = "linux", target_arch = "x86_64"))]
        {
            use std::os::unix::fs::OpenOptionsExt;
            options.custom_flags(O_NOFOLLOW | O_NONBLOCK);
        }
        #[cfg(windows)]
        {
            use std::os::windows::fs::OpenOptionsExt;
            options.custom_flags(FILE_FLAG_OPEN_REPARSE_POINT);
        }
        if !cfg!(any(
            windows,
            all(target_os = "linux", target_arch = "x86_64")
        )) {
            return Err(io::ErrorKind::Unsupported.into());
        }
        let file = options.open(path)?;
        let metadata = file.metadata()?;
        if metadata.is_symlink() || !metadata.is_file() {
            return Err(io::ErrorKind::InvalidInput.into());
        }
        Ok(file)
    }
}
