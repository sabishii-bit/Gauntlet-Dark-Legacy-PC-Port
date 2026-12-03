//! The stand-in's platform calls, kept apart from its recording and command handling.

/// Reads the initial mode before suppressing fault dialogs in this fixture alone.
#[cfg(windows)]
pub(super) fn initial_error_mode() -> Option<u32> {
    /// Suppresses the system's fault dialog if this test program fails.
    const SEM_NOGPFAULTERRORBOX: u32 = 0x0002;
    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn GetErrorMode() -> u32;
        fn SetErrorMode(mode: u32) -> u32;
    }
    // SAFETY: these calls read and change only this process's error mode, before any threads run.
    let mode = unsafe { GetErrorMode() };
    unsafe { SetErrorMode(mode | SEM_NOGPFAULTERRORBOX) };
    Some(mode)
}

/// Non-Windows processes have no error-mode flags.
#[cfg(not(windows))]
pub(super) fn initial_error_mode() -> Option<u32> {
    None
}
