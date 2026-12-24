//! Platform-specific files at the top of a game runtime.

use gdl_release::Platform;

use super::{BUILD_INFO, PORTABLE_FLAG, VERSION_FILE};

/// The files a runtime may have at its top, beside its platform's executable.
pub const ROOT_FILES: [&str; 5] = [
    VERSION_FILE,
    BUILD_INFO,
    PORTABLE_FLAG,
    WINDOWS_DECODER,
    LINUX_DECODER,
];

/// Earlier runtime records may lack the native helper.
pub(super) const WINDOWS_DECODER: &str = "lfdecode.exe";
pub(super) const LINUX_DECODER: &str = "lfdecode";

pub(crate) fn files_for(platform: Option<Platform>) -> impl Iterator<Item = &'static str> {
    ROOT_FILES.into_iter().filter(move |&file| match file {
        WINDOWS_DECODER => platform == Some(Platform::WindowsX64),
        LINUX_DECODER => platform == Some(Platform::LinuxX64),
        _ => true,
    })
}

/// An install and an update must grant execute permission to the same files.
#[cfg(unix)]
pub(crate) fn is_program(name: &str, executable: &str) -> bool {
    name == executable || name == LINUX_DECODER
}
