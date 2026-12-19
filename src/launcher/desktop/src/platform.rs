//! Console attachment, temporary profile permissions and the system menu for the window program.

use std::fs::{self, File};
use std::io;
use std::path::Path;

#[cfg(target_os = "linux")]
mod bundled_libraries;
#[cfg(target_os = "linux")]
mod host_opening;
#[cfg(target_os = "linux")]
mod web_engine;

#[cfg(target_os = "linux")]
pub(crate) use bundled_libraries::apply_bundled_libraries;
#[cfg(target_os = "linux")]
pub(crate) use host_opening::open_on_host;
#[cfg(target_os = "linux")]
pub(crate) use web_engine::apply_web_engine_defaults;

/// Deletes Maximize and Size from a window's system menu: the scroll is never maximised or sized by
/// the system. Restore, Move, Minimize and Close stay.
#[cfg(windows)]
pub(crate) fn trim_system_menu(hwnd: isize) -> io::Result<()> {
    system_menu::trim(hwnd)
}

/// Deletes each of `entries` with `delete`, every one tried whatever the others gave: an entry the
/// system reports as `absent` counts as deleted, and the first other failure is answered.
#[cfg(any(windows, test))]
fn delete_each<E: Copy>(
    entries: &[E],
    absent: i32,
    mut delete: impl FnMut(E) -> io::Result<()>,
) -> io::Result<()> {
    let mut first = None;
    for &entry in entries {
        if let Err(error) = delete(entry)
            && error.raw_os_error() != Some(absent)
        {
            first.get_or_insert(error);
        }
    }
    first.map_or(Ok(()), Err)
}

#[cfg(windows)]
mod system_menu {
    #![allow(unsafe_code)]

    use std::io;

    use windows_sys::Win32::Foundation::{ERROR_MENU_ITEM_NOT_FOUND, HWND};
    use windows_sys::Win32::UI::WindowsAndMessaging::{
        DeleteMenu, GetSystemMenu, MF_BYCOMMAND, SC_MAXIMIZE, SC_SIZE,
    };

    pub(super) fn trim(hwnd: isize) -> io::Result<()> {
        // The handle names this process's own window. Not reverting asks for the window's own copy
        // of the menu, which the window then keeps and shows.
        let menu = unsafe { GetSystemMenu(hwnd as HWND, 0) };
        if menu.is_null() {
            return Err(io::Error::other("the window has no system menu"));
        }
        // An entry the system already left out is as good as one deleted.
        super::delete_each(
            &[SC_MAXIMIZE, SC_SIZE],
            ERROR_MENU_ITEM_NOT_FOUND as i32,
            |command| {
                // The menu handle came from the call above and the entry is named by its command.
                if unsafe { DeleteMenu(menu, command, MF_BYCOMMAND) } == 0 {
                    Err(io::Error::last_os_error())
                } else {
                    Ok(())
                }
            },
        )
    }
}

/// Opens an append handle without following a replaced name or blocking on a pipe. Missing
/// names are created exclusively; checks of the ancestors belong to the diagnostic writer.
pub(crate) fn open_diagnostic(path: &Path, create: bool) -> io::Result<File> {
    let mut options = fs::OpenOptions::new();
    options.append(true).create_new(create);
    #[cfg(all(target_os = "linux", target_arch = "x86_64"))]
    {
        use std::os::unix::fs::OpenOptionsExt;
        /// Linux x86-64: refuse a symbolic link at the final name.
        const O_NOFOLLOW: i32 = 0x20000;
        /// Linux x86-64: a substituted pipe cannot wait for another process.
        const O_NONBLOCK: i32 = 0x800;
        options.custom_flags(O_NOFOLLOW | O_NONBLOCK);
    }
    #[cfg(windows)]
    {
        use std::os::windows::fs::OpenOptionsExt;
        use windows_sys::Win32::Storage::FileSystem::FILE_FLAG_OPEN_REPARSE_POINT;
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

/// Keeps a temporary profile's original permissions until the window is gone. Restoration
/// uses the open directory itself, so replacing its name cannot change another directory.
pub(crate) struct DeniedWrites {
    folder: File,
    original: Option<ProfilePermissions>,
    skipped: bool,
}

#[cfg(unix)]
type ProfilePermissions = fs::Permissions;
#[cfg(windows)]
type ProfilePermissions = Vec<usize>;

impl DeniedWrites {
    /// Root bypasses Unix mode bits, so that run cannot measure a write refusal.
    pub(crate) fn skipped(&self) -> bool {
        self.skipped
    }

    /// Restores the permissions before the owned temporary tree is removed.
    pub(crate) fn allow_writes(&mut self) -> io::Result<()> {
        if let Some(original) = self.original.as_mut() {
            #[cfg(unix)]
            self.folder.set_permissions(original.clone())?;
            #[cfg(windows)]
            profile_windows::restore(&self.folder, original)?;
            self.original = None;
        }
        Ok(())
    }
}

impl Drop for DeniedWrites {
    fn drop(&mut self) {
        // The explicit cleanup reports errors; this also covers a refused build or unwind.
        let _ = self.allow_writes();
    }
}

/// Denies writes only on an empty directory owned by the temporary check session. A link at
/// its name is never followed, and a file or an already populated profile is refused.
pub(crate) fn deny_writes(path: &Path) -> io::Result<DeniedWrites> {
    #[cfg(unix)]
    let folder = {
        use std::os::unix::fs::OpenOptionsExt;
        // Linux's open flags reject a substituted final symlink and require a directory.
        const NO_FOLLOW_DIRECTORY: i32 = 0o400_000 | 0o200_000;
        fs::OpenOptions::new()
            .read(true)
            .custom_flags(NO_FOLLOW_DIRECTORY)
            .open(path)?
    };
    #[cfg(windows)]
    let folder = profile_windows::open(path)?;
    if !folder.metadata()?.is_dir() || fs::read_dir(path)?.next().transpose()?.is_some() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "write refusal requires an empty temporary profile",
        ));
    }

    #[cfg(unix)]
    let skipped = matches!(
        gdl_native::privilege::current_privilege()?,
        gdl_session::privilege::Privilege::Unix { effective_uid: 0 }
    );
    #[cfg(windows)]
    let skipped = false;

    let original = if skipped {
        None
    } else {
        #[cfg(unix)]
        let original = {
            use std::os::unix::fs::PermissionsExt;
            let original = folder.metadata()?.permissions();
            folder.set_permissions(fs::Permissions::from_mode(0o500))?;
            original
        };
        #[cfg(windows)]
        let original = profile_windows::deny(&folder)?;
        Some(original)
    };
    Ok(DeniedWrites {
        folder,
        original,
        skipped,
    })
}

#[cfg(windows)]
mod profile_windows {
    #![allow(unsafe_code)]

    use std::fs::{File, OpenOptions};
    use std::io;
    use std::os::windows::fs::{MetadataExt, OpenOptionsExt};
    use std::os::windows::io::AsRawHandle;
    use std::path::Path;
    use std::ptr;

    use windows_sys::Win32::Foundation::ERROR_INSUFFICIENT_BUFFER;
    use windows_sys::Win32::Security::{
        ACCESS_DENIED_ACE, ACE_HEADER, ACL, ACL_REVISION_DS, AddAccessDeniedAceEx, AddAce,
        CONTAINER_INHERIT_ACE, CreateWellKnownSid, DACL_SECURITY_INFORMATION, GetAce,
        GetKernelObjectSecurity, GetSecurityDescriptorDacl, InitializeAcl,
        InitializeSecurityDescriptor, OBJECT_INHERIT_ACE, SECURITY_DESCRIPTOR,
        SECURITY_MAX_SID_SIZE, SetKernelObjectSecurity, SetSecurityDescriptorDacl, WinWorldSid,
    };
    use windows_sys::Win32::Storage::FileSystem::{
        FILE_APPEND_DATA, FILE_ATTRIBUTE_REPARSE_POINT, FILE_FLAG_BACKUP_SEMANTICS,
        FILE_FLAG_OPEN_REPARSE_POINT, FILE_WRITE_ATTRIBUTES, FILE_WRITE_DATA, FILE_WRITE_EA,
        READ_CONTROL, WRITE_DAC,
    };

    /// The revision accepted by InitializeSecurityDescriptor for an absolute descriptor.
    const DESCRIPTOR_REVISION: u32 = 1;
    /// Deny file creation and writing without denying the shared read/synchronization rights.
    const WRITE_RIGHTS: u32 =
        FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES;

    pub(super) fn open(path: &Path) -> io::Result<File> {
        let file = OpenOptions::new()
            .access_mode(READ_CONTROL | WRITE_DAC)
            .custom_flags(FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT)
            .open(path)?;
        let metadata = file.metadata()?;
        if !metadata.is_dir() || metadata.file_attributes() & FILE_ATTRIBUTE_REPARSE_POINT != 0 {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "temporary profile is not an ordinary directory",
            ));
        }
        Ok(file)
    }

    /// Reads a self-relative descriptor into storage aligned for its native fields.
    fn descriptor(file: &File) -> io::Result<Vec<usize>> {
        let mut bytes = 0;
        // The zero-sized query writes only the required length for the open directory.
        let queried = unsafe {
            GetKernelObjectSecurity(
                file.as_raw_handle(),
                DACL_SECURITY_INFORMATION,
                ptr::null_mut(),
                0,
                &mut bytes,
            )
        };
        let error = io::Error::last_os_error();
        if queried != 0 || error.raw_os_error() != Some(ERROR_INSUFFICIENT_BUFFER as i32) {
            return Err(error);
        }
        let mut storage = vec![0usize; (bytes as usize).div_ceil(size_of::<usize>())];
        // The buffer has at least the requested byte count and native descriptor alignment.
        let read = unsafe {
            GetKernelObjectSecurity(
                file.as_raw_handle(),
                DACL_SECURITY_INFORMATION,
                storage.as_mut_ptr().cast(),
                bytes,
                &mut bytes,
            )
        };
        if read == 0 {
            return Err(io::Error::last_os_error());
        }
        Ok(storage)
    }

    pub(super) fn deny(file: &File) -> io::Result<Vec<usize>> {
        let mut original = descriptor(file)?;
        let mut old_acl = ptr::null_mut();
        let (mut present, mut defaulted) = (0, 0);
        // The returned DACL points into original, which is kept alive through this function.
        let read = unsafe {
            GetSecurityDescriptorDacl(
                original.as_mut_ptr().cast(),
                &mut present,
                &mut old_acl,
                &mut defaulted,
            )
        };
        if read == 0 {
            return Err(io::Error::last_os_error());
        }
        if present == 0 || old_acl.is_null() {
            return Err(io::Error::new(
                io::ErrorKind::Unsupported,
                "temporary profile has no discretionary access list",
            ));
        }

        let mut sid = [0u32; (SECURITY_MAX_SID_SIZE as usize).div_ceil(size_of::<u32>())];
        let mut sid_bytes = size_of_val(&sid) as u32;
        // The well-known Everyone SID has no domain; its buffer is aligned and bounded.
        if unsafe {
            CreateWellKnownSid(
                WinWorldSid,
                ptr::null_mut(),
                sid.as_mut_ptr().cast(),
                &mut sid_bytes,
            )
        } == 0
        {
            return Err(io::Error::last_os_error());
        }
        // GetSecurityDescriptorDacl supplied a valid native ACL within the live descriptor.
        let old = unsafe { &*old_acl };
        let bytes = usize::from(old.AclSize) + size_of::<ACCESS_DENIED_ACE>() - size_of::<u32>()
            + sid_bytes as usize;
        if bytes > u16::MAX as usize {
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                "temporary profile access list is too large",
            ));
        }
        let mut storage = vec![0u32; bytes.div_ceil(size_of::<u32>())];
        let acl = storage.as_mut_ptr().cast::<ACL>();
        // Each native call stays within the allocated ACL; the deny is first so explicit
        // allows cannot grant the write rights that this temporary check must withhold.
        if unsafe { InitializeAcl(acl, bytes as u32, ACL_REVISION_DS) } == 0
            || unsafe {
                AddAccessDeniedAceEx(
                    acl,
                    ACL_REVISION_DS,
                    CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE,
                    WRITE_RIGHTS,
                    sid.as_mut_ptr().cast(),
                )
            } == 0
        {
            return Err(io::Error::last_os_error());
        }
        for index in 0..u32::from(old.AceCount) {
            let mut ace = ptr::null_mut();
            // The index is within the validated old ACL. Its ACE remains inside original.
            if unsafe { GetAce(old_acl, index, &mut ace) } == 0 {
                return Err(io::Error::last_os_error());
            }
            // GetAce returned the native ACE header and the size of that complete entry.
            let bytes = unsafe { (*ace.cast::<ACE_HEADER>()).AceSize };
            // The new list was sized for the whole old list plus the new deny entry.
            if unsafe { AddAce(acl, ACL_REVISION_DS, u32::MAX, ace, u32::from(bytes)) } == 0 {
                return Err(io::Error::last_os_error());
            }
        }
        let mut changed = SECURITY_DESCRIPTOR::default();
        let changed_ptr = ptr::from_mut(&mut changed).cast();
        // The absolute descriptor borrows only the ACL above, alive until the synchronous
        // write completes. A failed preparation leaves the directory unchanged.
        if unsafe { InitializeSecurityDescriptor(changed_ptr, DESCRIPTOR_REVISION) } == 0
            || unsafe { SetSecurityDescriptorDacl(changed_ptr, 1, acl, 0) } == 0
            || unsafe {
                SetKernelObjectSecurity(
                    file.as_raw_handle(),
                    DACL_SECURITY_INFORMATION,
                    changed_ptr,
                )
            } == 0
        {
            return Err(io::Error::last_os_error());
        }
        Ok(original)
    }

    pub(super) fn restore(file: &File, original: &mut [usize]) -> io::Result<()> {
        // The saved self-relative descriptor and the same directory handle remain alive.
        if unsafe {
            SetKernelObjectSecurity(
                file.as_raw_handle(),
                DACL_SECURITY_INFORMATION,
                original.as_mut_ptr().cast(),
            )
        } == 0
        {
            return Err(io::Error::last_os_error());
        }
        Ok(())
    }
}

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

#[cfg(not(target_os = "linux"))]
pub(crate) fn apply_bundled_libraries(
    _: &[(std::ffi::OsString, std::ffi::OsString)],
) -> io::Result<Option<crate::host::AppliedBundle>> {
    Ok(None)
}

#[cfg(not(target_os = "linux"))]
pub(crate) fn apply_web_engine_defaults(
    _: &[(std::ffi::OsString, std::ffi::OsString)],
) -> io::Result<Vec<gdl_session::web_engine_env::Assignment>> {
    Ok(Vec::new())
}

#[cfg(test)]
mod tests {
    use std::collections::VecDeque;
    use std::io;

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

    /// The system menu's module, whitespace removed; no test changes a real window's menu.
    fn system_menu_module(source: &str) -> String {
        source
            .lines()
            .skip_while(|line| line.trim_end() != "mod system_menu {")
            .take_while(|line| line.trim_end() != "}")
            .flat_map(str::split_whitespace)
            .collect()
    }

    /// Maximize and Size are deleted from the window's own menu by command; Restore, which brings
    /// a minimised window back from the taskbar, and Move, the keyboard's only way to move a
    /// frameless window, stay.
    fn trims_maximize_and_size_alone(module: &str) -> bool {
        module.contains("GetSystemMenu(hwndasHWND,0)")
            && module.matches("DeleteMenu(").count() == 1
            && module.contains(concat!(
                "super::delete_each(&[SC_MAXIMIZE,SC_SIZE],ERROR_MENU_ITEM_NOT_FOUNDasi32,",
                "|command|{"
            ))
            && module.contains(concat!(
                "ifunsafe{DeleteMenu(menu,command,MF_BYCOMMAND)}==0{",
                "Err(io::Error::last_os_error())}else{Ok(())}"
            ))
            && [
                "SC_RESTORE",
                "SC_MOVE",
                "SC_MINIMIZE",
                "SC_CLOSE",
                "RemoveMenu(",
            ]
            .iter()
            .all(|name| !module.contains(name))
    }

    #[test]
    fn the_system_menu_loses_maximize_and_size() {
        let module = system_menu_module(include_str!("platform.rs"));
        assert!(trims_maximize_and_size_alone(&module), "{module}");
        for (kept, changed) in [
            ("[SC_MAXIMIZE,SC_SIZE]", "[SC_MAXIMIZE]"),
            ("}==0{", "}!=0{"),
            ("ERROR_MENU_ITEM_NOT_FOUNDasi32", "0"),
            ("[SC_MAXIMIZE,SC_SIZE]", "[SC_SIZE]"),
            ("[SC_MAXIMIZE,SC_SIZE]", "[SC_MAXIMIZE,SC_SIZE,SC_MOVE]"),
            ("[SC_MAXIMIZE,SC_SIZE]", "[SC_MAXIMIZE,SC_SIZE,SC_RESTORE]"),
            ("MF_BYCOMMAND)", "MF_BYPOSITION)"),
            ("GetSystemMenu(hwndasHWND,0)", "GetSystemMenu(hwndasHWND,1)"),
            (
                "}else{Ok(())}",
                "}else{DeleteMenu(menu,SC_MOVE,MF_BYCOMMAND);Ok(())}",
            ),
        ] {
            let changed_module = module.replacen(kept, changed, 1);
            assert_ne!(changed_module, module, "fixture did not change {kept}");
            assert!(
                !trims_maximize_and_size_alone(&changed_module),
                "accepted a changed menu: {changed}"
            );
        }
    }

    #[test]
    fn every_menu_entry_is_tried_and_an_absent_one_counts_as_deleted() {
        const ABSENT: i32 = 1456;
        const DENIED: i32 = 5;
        let attempt = |answers: [Option<i32>; 2]| {
            let mut tried = Vec::new();
            let result = super::delete_each(&[61488_u32, 61440], ABSENT, |entry| {
                tried.push(entry);
                let answer = answers[tried.len() - 1];
                answer.map_or(Ok(()), |code| Err(io::Error::from_raw_os_error(code)))
            });
            (tried, result.map_err(|error| error.raw_os_error()))
        };
        assert_eq!(attempt([None, None]), (vec![61488, 61440], Ok(())));
        // An entry the system already left out is as good as one deleted.
        assert_eq!(attempt([Some(ABSENT), None]), (vec![61488, 61440], Ok(())));
        assert_eq!(attempt([Some(ABSENT), Some(ABSENT)]).1, Ok(()));
        // A failure still leaves the next entry tried, and the first failure is answered.
        assert_eq!(
            attempt([Some(DENIED), None]),
            (vec![61488, 61440], Err(Some(DENIED)))
        );
        assert_eq!(attempt([None, Some(DENIED)]).1, Err(Some(DENIED)));
        assert_eq!(
            attempt([Some(DENIED), Some(DENIED + 1)]).1,
            Err(Some(DENIED))
        );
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

#[cfg(test)]
mod profile_tests {
    use std::fs;
    use std::io;
    use std::path::{Path, PathBuf};

    use super::deny_writes;

    fn profile(root: &Path) -> PathBuf {
        let path = root.join("profile");
        #[cfg(unix)]
        {
            use std::os::unix::fs::DirBuilderExt;
            fs::DirBuilder::new().mode(0o700).create(&path).unwrap();
        }
        #[cfg(windows)]
        fs::create_dir(&path).unwrap();
        path
    }

    #[test]
    fn a_temporary_profile_refuses_writes_until_its_permissions_are_restored() {
        let root = tempfile::tempdir().unwrap();
        let path = profile(root.path());
        let mut denied = deny_writes(&path).unwrap();
        if denied.skipped() {
            eprintln!("skipped write refusal: root bypasses Unix directory permissions");
        } else {
            assert_eq!(
                fs::write(path.join("file"), b"blocked").unwrap_err().kind(),
                io::ErrorKind::PermissionDenied
            );
            // Windows folder creation uses backup intent and an enabled restore privilege
            // can bypass its write denial; ordinary file creation cannot use that privilege.
            #[cfg(unix)]
            assert_eq!(
                fs::create_dir(path.join("child")).unwrap_err().kind(),
                io::ErrorKind::PermissionDenied
            );
        }
        fs::write(root.path().join("sibling"), b"allowed").unwrap();
        denied.allow_writes().unwrap();
        denied.allow_writes().unwrap();
        fs::write(path.join("file"), b"allowed").unwrap();
        fs::create_dir(path.join("child")).unwrap();
    }

    #[test]
    fn dropping_the_guard_restores_permissions_after_an_early_return() {
        let root = tempfile::tempdir().unwrap();
        let path = profile(root.path());
        {
            let _denied = deny_writes(&path).unwrap();
        }
        fs::write(path.join("after"), b"allowed").unwrap();
        fs::create_dir(path.join("child")).unwrap();
    }

    #[test]
    fn a_missing_file_populated_folder_or_link_is_never_changed() {
        let root = tempfile::tempdir().unwrap();
        assert!(deny_writes(&root.path().join("absent")).is_err());
        let file = root.path().join("file");
        fs::write(&file, b"keep").unwrap();
        assert!(deny_writes(&file).is_err());
        assert_eq!(fs::read(&file).unwrap(), b"keep");
        let path = profile(root.path());
        fs::write(path.join("kept"), b"keep").unwrap();
        assert!(deny_writes(&path).is_err());
        fs::write(path.join("after"), b"allowed").unwrap();
        let target = root.path().join("target");
        fs::create_dir(&target).unwrap();
        let link = root.path().join("link");
        gdl_fixtures::link_folder(&link, &target).unwrap();
        assert!(deny_writes(&link).is_err());
        fs::write(target.join("after"), b"allowed").unwrap();
    }

    #[test]
    fn restoration_never_follows_a_replacement_link() {
        let root = tempfile::tempdir().unwrap();
        let path = profile(root.path());
        let mut original = deny_writes(&path).unwrap();
        let moved = root.path().join("moved");
        fs::rename(&path, &moved).unwrap();
        let target = root.path().join("target");
        fs::create_dir(&target).unwrap();
        let mut target_guard = deny_writes(&target).unwrap();
        gdl_fixtures::link_folder(&path, &target).unwrap();
        original.allow_writes().unwrap();
        fs::write(moved.join("after"), b"allowed").unwrap();
        if !target_guard.skipped() {
            assert_eq!(
                fs::write(target.join("blocked"), b"blocked")
                    .unwrap_err()
                    .kind(),
                io::ErrorKind::PermissionDenied
            );
        }
        target_guard.allow_writes().unwrap();
        fs::write(target.join("after"), b"allowed").unwrap();
    }

    #[cfg(unix)]
    #[test]
    fn unix_modes_and_restoration_follow_the_open_directory() {
        use std::os::unix::fs::PermissionsExt;

        let root = tempfile::tempdir().unwrap();
        let path = profile(root.path());
        assert_eq!(
            fs::metadata(&path).unwrap().permissions().mode() & 0o777,
            0o700
        );
        let mut denied = deny_writes(&path).unwrap();
        let expected = if denied.skipped() { 0o700 } else { 0o500 };
        assert_eq!(
            fs::metadata(&path).unwrap().permissions().mode() & 0o777,
            expected
        );
        let moved = root.path().join("moved");
        fs::rename(&path, &moved).unwrap();
        fs::create_dir(&path).unwrap();
        fs::set_permissions(&path, fs::Permissions::from_mode(0o750)).unwrap();
        denied.allow_writes().unwrap();
        assert_eq!(
            fs::metadata(&moved).unwrap().permissions().mode() & 0o777,
            0o700
        );
        assert_eq!(
            fs::metadata(&path).unwrap().permissions().mode() & 0o777,
            0o750
        );
        let mut other_mode = deny_writes(&path).unwrap();
        other_mode.allow_writes().unwrap();
        assert_eq!(
            fs::metadata(&path).unwrap().permissions().mode() & 0o777,
            0o750
        );
    }
}

#[cfg(all(test, not(target_os = "linux")))]
mod web_engine_tests {
    #[test]
    fn other_systems_apply_no_default() {
        let wayland = [("WAYLAND_DISPLAY".into(), "wayland-0".into())];
        assert!(
            super::apply_web_engine_defaults(&wayland)
                .unwrap()
                .is_empty()
        );
        assert!(super::apply_web_engine_defaults(&[]).unwrap().is_empty());
    }
}
