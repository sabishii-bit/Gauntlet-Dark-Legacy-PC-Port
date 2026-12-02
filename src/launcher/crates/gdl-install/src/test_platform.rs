//! The platforms the tests install runtimes for and read and judge installations of: the one this
//! test program was built for, and the other one a release is built for; and, on Windows, how the
//! tests hold a file open as another program would.

use gdl_release::Platform;

/// FILE_SHARE_READ: the share mode of a handle that lets others only read the file beside it, as
/// the system holds a running program's file, and as a scanner's look at a file just written or a
/// program still reading a file it opened may.
#[cfg(windows)]
pub(crate) const SHARE_READ: u32 = 0x1;

/// The platform this test program was built for.
pub(crate) fn this_platform() -> Platform {
    Platform::of_this_build().expect("a release is built for the system the tests run on")
}

/// The platform a release is built for that this test program was not built for.
pub(crate) fn other_platform() -> Platform {
    let this = this_platform();
    Platform::ALL
        .into_iter()
        .find(|&platform| platform != this)
        .expect("releases are built for two platforms")
}
