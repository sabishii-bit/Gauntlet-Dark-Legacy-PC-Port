//! Console attachment for headless runs of the Windows window program.

/// Restores headless output to the parent's console without replacing redirected streams.
/// A process already running in a console needs no attachment; other systems need none.
pub(crate) fn attach_parent_console() {
    #[cfg(windows)]
    attach(&mut windows::Console);
}

#[cfg(any(windows, test))]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Stream {
    Output,
    Error,
}

/// Keeps the console's process-wide effects behind a seam that tests can record.
#[cfg(any(windows, test))]
trait Console {
    type Handle: Copy + Eq;

    fn handle(&mut self, stream: Stream) -> Self::Handle;
    fn invalid(&self, handle: Self::Handle) -> bool;
    fn attach(&mut self);
    fn open_output(&mut self) -> Option<Self::Handle>;
    fn set(&mut self, stream: Stream, handle: Self::Handle) -> bool;
    fn close(&mut self, handle: Self::Handle);
}

#[cfg(any(windows, test))]
fn attach(console: &mut impl Console) {
    let streams = [Stream::Output, Stream::Error];
    let before = streams.map(|stream| console.handle(stream));
    if before.iter().all(|handle| !console.invalid(*handle)) {
        return;
    }

    // Attachment can replace the standard handles, including redirected ones. Keep their
    // original values so a pipe supplied by the caller remains the destination of its stream.
    console.attach();
    for (stream, original) in streams.into_iter().zip(before) {
        let current = console.handle(stream);
        if !console.invalid(original) {
            if current != original {
                console.set(stream, original);
            }
        } else if console.invalid(current)
            && let Some(opened) = console.open_output()
            && !console.set(stream, opened)
        {
            // A failed attachment can mean this process already owns a console. An output
            // handle is ours to close only when it could not become a standard handle.
            console.close(opened);
        }
    }
}

#[cfg(windows)]
mod windows {
    #![allow(unsafe_code)]

    use std::ptr;

    use windows_sys::Win32::Foundation::{
        CloseHandle, GENERIC_READ, GENERIC_WRITE, HANDLE, INVALID_HANDLE_VALUE,
    };
    use windows_sys::Win32::Storage::FileSystem::{
        CreateFileW, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_WRITE, OPEN_EXISTING,
    };
    use windows_sys::Win32::System::Console::{
        ATTACH_PARENT_PROCESS, AttachConsole, GetStdHandle, STD_ERROR_HANDLE, STD_HANDLE,
        STD_OUTPUT_HANDLE, SetStdHandle,
    };

    use super::Stream;

    /// The console output device, with the terminating wide NUL required by CreateFileW.
    const CONSOLE_OUTPUT: &[u16] = &[67, 79, 78, 79, 85, 84, 36, 0];

    pub(super) struct Console;

    fn standard_handle(stream: Stream) -> STD_HANDLE {
        match stream {
            Stream::Output => STD_OUTPUT_HANDLE,
            Stream::Error => STD_ERROR_HANDLE,
        }
    }

    impl super::Console for Console {
        type Handle = HANDLE;

        fn handle(&mut self, stream: Stream) -> HANDLE {
            // These are fixed standard-handle identifiers, with no borrowed buffer.
            unsafe { GetStdHandle(standard_handle(stream)) }
        }

        fn invalid(&self, handle: HANDLE) -> bool {
            handle.is_null() || handle == INVALID_HANDLE_VALUE
        }

        fn attach(&mut self) {
            // Attaching to the existing parent's console never opens a new console window.
            unsafe { AttachConsole(ATTACH_PARENT_PROCESS) };
        }

        fn open_output(&mut self) -> Option<HANDLE> {
            // The fixed device name is NUL-terminated. Null attributes keep the new handle
            // non-inheritable, and no template handle is supplied for this existing device.
            let handle = unsafe {
                CreateFileW(
                    CONSOLE_OUTPUT.as_ptr(),
                    GENERIC_READ | GENERIC_WRITE,
                    FILE_SHARE_WRITE,
                    ptr::null(),
                    OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL,
                    ptr::null_mut(),
                )
            };
            (!self.invalid(handle)).then_some(handle)
        }

        fn set(&mut self, stream: Stream, handle: HANDLE) -> bool {
            // The caller passes either a saved standard handle or one opened just above.
            unsafe { SetStdHandle(standard_handle(stream), handle) != 0 }
        }

        fn close(&mut self, handle: HANDLE) {
            // Only an output handle we opened but could not install reaches this method.
            unsafe { CloseHandle(handle) };
        }
    }
}

#[cfg(test)]
mod tests {
    use std::collections::VecDeque;

    use super::{Console, Stream, attach};

    const NULL: usize = 0;
    const INVALID: usize = usize::MAX;
    const REDIRECTED_OUTPUT: usize = 11;
    const REDIRECTED_ERROR: usize = 12;
    const ATTACHED_OUTPUT: usize = 21;
    const ATTACHED_ERROR: usize = 22;
    const OPENED_OUTPUT: usize = 31;
    const OPENED_ERROR: usize = 32;

    #[derive(Debug, PartialEq, Eq)]
    enum Call {
        Attach,
        Open,
        Set(Stream, usize),
        Close(usize),
    }

    struct Recorded {
        handles: [usize; 2],
        attached: [usize; 2],
        opened: VecDeque<Option<usize>>,
        set_succeeds: bool,
        calls: Vec<Call>,
    }

    impl Recorded {
        fn new(before: [usize; 2], after: [usize; 2]) -> Self {
            Self {
                handles: before,
                attached: after,
                opened: [Some(OPENED_OUTPUT), Some(OPENED_ERROR)].into(),
                set_succeeds: true,
                calls: Vec::new(),
            }
        }
    }

    fn index(stream: Stream) -> usize {
        match stream {
            Stream::Output => 0,
            Stream::Error => 1,
        }
    }

    impl Console for Recorded {
        type Handle = usize;

        fn handle(&mut self, stream: Stream) -> usize {
            self.handles[index(stream)]
        }

        fn invalid(&self, handle: usize) -> bool {
            handle == NULL || handle == INVALID
        }

        fn attach(&mut self) {
            self.calls.push(Call::Attach);
            self.handles = self.attached;
        }

        fn open_output(&mut self) -> Option<usize> {
            self.calls.push(Call::Open);
            self.opened.pop_front().expect("an expected device open")
        }

        fn set(&mut self, stream: Stream, handle: usize) -> bool {
            self.calls.push(Call::Set(stream, handle));
            if self.set_succeeds {
                self.handles[index(stream)] = handle;
            }
            self.set_succeeds
        }

        fn close(&mut self, handle: usize) {
            self.calls.push(Call::Close(handle));
        }
    }

    #[test]
    fn valid_streams_are_left_untouched() {
        let original = [REDIRECTED_OUTPUT, REDIRECTED_ERROR];
        let mut console = Recorded::new(original, [ATTACHED_OUTPUT, ATTACHED_ERROR]);
        attach(&mut console);
        assert!(console.calls.is_empty());
        assert_eq!(console.handles, original);
    }

    #[test]
    fn either_missing_stream_attaches_and_preserves_the_other_redirect() {
        for invalid in [NULL, INVALID] {
            for (before, restored) in [
                (
                    [REDIRECTED_OUTPUT, invalid],
                    (Stream::Output, REDIRECTED_OUTPUT),
                ),
                (
                    [invalid, REDIRECTED_ERROR],
                    (Stream::Error, REDIRECTED_ERROR),
                ),
            ] {
                let mut console = Recorded::new(before, [ATTACHED_OUTPUT, ATTACHED_ERROR]);
                attach(&mut console);
                assert_eq!(
                    console.calls,
                    [Call::Attach, Call::Set(restored.0, restored.1)]
                );
                assert_eq!(console.handles[index(restored.0)], restored.1);
            }
        }
    }

    #[test]
    fn attachment_supplies_valid_streams_without_opening_again() {
        let after = [ATTACHED_OUTPUT, ATTACHED_ERROR];
        let mut console = Recorded::new([NULL, INVALID], after);
        attach(&mut console);
        assert_eq!(console.calls, [Call::Attach]);
        assert_eq!(console.handles, after);
    }

    #[test]
    fn null_and_invalid_streams_are_repaired_after_attachment() {
        for handles in [[NULL, INVALID], [INVALID, NULL]] {
            let mut console = Recorded::new(handles, handles);
            attach(&mut console);
            assert_eq!(
                console.calls,
                [
                    Call::Attach,
                    Call::Open,
                    Call::Set(Stream::Output, OPENED_OUTPUT),
                    Call::Open,
                    Call::Set(Stream::Error, OPENED_ERROR),
                ]
            );
            assert_eq!(console.handles, [OPENED_OUTPUT, OPENED_ERROR]);
        }
    }

    #[test]
    fn an_unavailable_console_changes_no_stream() {
        let handles = [NULL, INVALID];
        let mut console = Recorded::new(handles, handles);
        console.opened = [None, None].into();
        attach(&mut console);
        assert_eq!(console.calls, [Call::Attach, Call::Open, Call::Open]);
        assert_eq!(console.handles, handles);
    }

    #[test]
    fn only_opened_handles_that_cannot_be_installed_are_closed() {
        let mut console = Recorded::new([REDIRECTED_OUTPUT, INVALID], [ATTACHED_OUTPUT, NULL]);
        console.set_succeeds = false;
        attach(&mut console);
        assert_eq!(
            console.calls,
            [
                Call::Attach,
                Call::Set(Stream::Output, REDIRECTED_OUTPUT),
                Call::Open,
                Call::Set(Stream::Error, OPENED_OUTPUT),
                Call::Close(OPENED_OUTPUT),
            ]
        );
    }
}
