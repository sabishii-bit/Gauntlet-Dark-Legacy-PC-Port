use std::cell::Cell;
use std::ffi::{CStr, c_void};
use std::io;
use std::mem;
use std::panic::{self, AssertUnwindSafe};
use std::ptr;
use std::slice;

use gdl_session::privilege::TokenKind;
use windows_sys::Win32::Foundation::{
    CloseHandle, FreeLibrary, GlobalFree, HANDLE, HGLOBAL, HMODULE, HWND, LPARAM, S_OK, WPARAM,
};
use windows_sys::Win32::Security::{
    self, GetTokenInformation, TOKEN_ELEVATION_TYPE, TOKEN_QUERY, TokenElevationType,
};
use windows_sys::Win32::System::Com::{
    COINIT_APARTMENTTHREADED, COINIT_DISABLE_OLE1DDE, CoInitializeEx, CoUninitialize,
};
use windows_sys::Win32::System::DataExchange::{
    CloseClipboard, EmptyClipboard, OpenClipboard, SetClipboardData,
};
use windows_sys::Win32::System::LibraryLoader::{GetProcAddress, LoadLibraryW};
use windows_sys::Win32::System::Memory::{GMEM_MOVEABLE, GlobalAlloc, GlobalLock, GlobalUnlock};
use windows_sys::Win32::System::Ole::CF_UNICODETEXT;
use windows_sys::Win32::System::Threading::{GetCurrentProcess, OpenProcessToken};
use windows_sys::Win32::UI::Controls::{
    TASKDIALOG_BUTTON, TASKDIALOGCONFIG, TASKDIALOGCONFIG_0, TD_ERROR_ICON, TDM_NAVIGATE_PAGE,
};
use windows_sys::Win32::UI::Shell::ShellExecuteW;
use windows_sys::Win32::UI::WindowsAndMessaging::{
    MB_ICONERROR, MB_OK, MessageBoxW, SW_SHOWNORMAL, SendMessageW,
};
use windows_sys::core::{BOOL, HRESULT, PCWSTR};

use crate::dialog::ToolFailure;
use crate::windows_dialogs::{
    HYPERLINK_CLICKED, Reply, WideTaskDialog, WideText, answered, copied_flags,
};

/// The length of the one value a token's TokenElevationType class holds.
const ELEVATION_TYPE_LEN: u32 = size_of::<TOKEN_ELEVATION_TYPE>() as u32;

/// How the token this process runs with is elevated.
pub(crate) fn token_kind() -> io::Result<TokenKind> {
    let token = ProcessToken::open()?;
    // 0 is no elevation type, so a value the call did not write is refused, not read as a kind.
    let mut elevation: TOKEN_ELEVATION_TYPE = 0;
    let mut written: u32 = 0;
    // SAFETY: `token` is a handle with query access that stays open until it drops after the
    // call, `elevation` is writable for the ELEVATION_TYPE_LEN bytes passed, all that the
    // TokenElevationType class writes, and `written` is writable for the length the call reports.
    let read = unsafe {
        GetTokenInformation(
            token.0,
            TokenElevationType,
            (&raw mut elevation).cast::<c_void>(),
            ELEVATION_TYPE_LEN,
            &mut written,
        )
    };
    if read == 0 {
        return Err(io::Error::last_os_error());
    }
    kind_of(elevation)
}

/// The kind of token that the elevation type `elevation` names, or InvalidData for a value that
/// Windows does not define.
fn kind_of(elevation: TOKEN_ELEVATION_TYPE) -> io::Result<TokenKind> {
    // By path, because a bare name spelled like these reads as a binding in a pattern, and would
    // become one that matches every value were its import ever lost.
    match elevation {
        Security::TokenElevationTypeDefault => Ok(TokenKind::Default),
        Security::TokenElevationTypeFull => Ok(TokenKind::Full),
        Security::TokenElevationTypeLimited => Ok(TokenKind::Limited),
        other => Err(io::Error::new(
            io::ErrorKind::InvalidData,
            format!(
                "the process's token has elevation type {other}, which Windows does not define"
            ),
        )),
    }
}

/// This process's access token, opened for queries and closed when dropped.
struct ProcessToken(HANDLE);

impl ProcessToken {
    /// Opens the token of this process, the one its threads act with unless they impersonate.
    fn open() -> io::Result<ProcessToken> {
        let mut token: HANDLE = ptr::null_mut();
        // SAFETY: GetCurrentProcess returns a pseudo-handle for this process that needs no
        // closing, and `token` is a writable HANDLE that OpenProcessToken fills when it succeeds.
        let opened = unsafe { OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mut token) };
        if opened == 0 {
            Err(io::Error::last_os_error())
        } else {
            Ok(ProcessToken(token))
        }
    }
}

impl Drop for ProcessToken {
    fn drop(&mut self) {
        // SAFETY: the handle came from a successful OpenProcessToken, belongs to this value alone
        // and is closed only here.
        unsafe { CloseHandle(self.0) };
    }
}

type TaskDialogIndirect =
    unsafe extern "system" fn(*const TASKDIALOGCONFIG, *mut i32, *mut i32, *mut BOOL) -> HRESULT;

const COMMON_CONTROLS: &str = "comctl32.dll";
const TASK_DIALOG_INDIRECT: &CStr = c"TaskDialogIndirect";
const OPEN: &str = "open";
const HREF_LIMIT: usize = 2048;
const CONFIG_SIZE: u32 = size_of::<TASKDIALOGCONFIG>() as u32;
const NAVIGATE_PAGE: u32 = TDM_NAVIGATE_PAGE.cast_unsigned();
const APARTMENT: u32 = (COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE).cast_unsigned();

pub(crate) fn task_dialog(dialog: &WideTaskDialog) -> Result<i32, ToolFailure> {
    let library = WideText::new(COMMON_CONTROLS).map_err(ToolFailure::Io)?;
    let library = Library::load(&library).ok_or(ToolFailure::Missing)?;
    let show = library.task_dialog_indirect().ok_or(ToolFailure::Missing)?;
    let buttons = buttons_of(dialog);
    let state = DialogState {
        clipboard: dialog.clipboard.as_ref(),
        copied_page: Cell::new(page(dialog, &buttons, dialog.copied.as_ptr())),
        copied: Cell::new(false),
        expanded: Cell::new(false),
    };
    let first = TASKDIALOGCONFIG {
        lpCallbackData: ptr::from_ref(&state) as isize,
        ..page(dialog, &buttons, ptr::null())
    };
    let mut pressed = 0;
    let shown = unsafe { show(&first, &mut pressed, ptr::null_mut(), ptr::null_mut()) };
    answered(shown, pressed)
}

fn buttons_of(dialog: &WideTaskDialog) -> Vec<TASKDIALOG_BUTTON> {
    dialog
        .buttons
        .iter()
        .map(|(id, label)| TASKDIALOG_BUTTON {
            nButtonID: *id,
            pszButtonText: label.as_ptr(),
        })
        .collect()
}

pub(crate) fn message_box(caption: &WideText, text: &WideText) -> io::Result<()> {
    let answered = unsafe {
        MessageBoxW(
            ptr::null_mut(),
            text.as_ptr(),
            caption.as_ptr(),
            MB_OK | MB_ICONERROR,
        )
    };
    if answered == 0 {
        Err(io::Error::last_os_error())
    } else {
        Ok(())
    }
}

fn page(
    dialog: &WideTaskDialog,
    buttons: &[TASKDIALOG_BUTTON],
    footer: PCWSTR,
) -> TASKDIALOGCONFIG {
    TASKDIALOGCONFIG {
        cbSize: CONFIG_SIZE,
        dwFlags: dialog.flags,
        pszWindowTitle: dialog.caption.as_ptr(),
        Anonymous1: TASKDIALOGCONFIG_0 {
            pszMainIcon: TD_ERROR_ICON,
        },
        pszMainInstruction: dialog.instruction.as_ptr(),
        pszContent: dialog.content.as_ptr(),
        cButtons: buttons.len() as u32,
        pButtons: buttons.as_ptr(),
        nDefaultButton: dialog.default_button,
        pszExpandedInformation: dialog
            .details
            .as_ref()
            .map_or(ptr::null(), WideText::as_ptr),
        pszExpandedControlText: dialog.control_text.as_ptr(),
        pszCollapsedControlText: dialog.control_text.as_ptr(),
        pszFooter: footer,
        pfCallback: Some(respond_to_task_dialog),
        ..TASKDIALOGCONFIG::default()
    }
}

struct DialogState<'a> {
    clipboard: Option<&'a WideText>,
    copied_page: Cell<TASKDIALOGCONFIG>,
    copied: Cell<bool>,
    expanded: Cell<bool>,
}

impl DialogState<'_> {
    fn copy_details(&self, window: HWND, data: isize) {
        if let Some(clipboard) = self.clipboard
            && copy_to_clipboard(window, clipboard)
            && !self.copied.replace(true)
        {
            self.show_copied(window, data);
        }
    }

    fn show_copied(&self, window: HWND, data: isize) {
        let mut page = self.copied_page.get();
        page.lpCallbackData = data;
        page.dwFlags = copied_flags(page.dwFlags, self.expanded.get());
        self.copied_page.set(page);
        unsafe {
            SendMessageW(
                window,
                NAVIGATE_PAGE,
                0,
                self.copied_page.as_ptr() as LPARAM,
            )
        };
    }
}

unsafe extern "system" fn respond_to_task_dialog(
    window: HWND,
    notification: u32,
    wparam: WPARAM,
    lparam: LPARAM,
    data: isize,
) -> HRESULT {
    let Some(state) = (unsafe { (data as *const DialogState).as_ref() }) else {
        return S_OK;
    };
    panic::catch_unwind(AssertUnwindSafe(|| {
        let href = (notification == HYPERLINK_CLICKED)
            .then(|| href_units(lparam as PCWSTR))
            .flatten();
        let reply = Reply::of(notification, wparam, href.as_deref());
        match &reply {
            Reply::Copy => state.copy_details(window, data),
            Reply::Open(url) => open_url(window, url),
            Reply::Expanded(expanded) => state.expanded.set(*expanded),
            Reply::Proceed => {}
        }
        reply.code()
    }))
    .unwrap_or(S_OK)
}

fn open_url(window: HWND, url: &str) {
    let (Ok(operation), Ok(url)) = (WideText::new(OPEN), WideText::new(url)) else {
        return;
    };
    let _apartment = ComApartment::enter();
    unsafe {
        ShellExecuteW(
            window,
            operation.as_ptr(),
            url.as_ptr(),
            ptr::null(),
            ptr::null(),
            SW_SHOWNORMAL,
        )
    };
}

fn href_units(href: PCWSTR) -> Option<Vec<u16>> {
    if href.is_null() {
        return None;
    }
    (0..HREF_LIMIT)
        .find(|&index| unsafe { *href.add(index) } == 0)
        .map(|length| unsafe { slice::from_raw_parts(href, length) }.to_vec())
}

fn copy_to_clipboard(owner: HWND, text: &WideText) -> bool {
    let Some(_clipboard) = OpenedClipboard::open(owner) else {
        return false;
    };
    let emptied = unsafe { EmptyClipboard() } != 0;
    emptied && GlobalText::new(text.units()).is_some_and(GlobalText::hand_to_clipboard)
}

struct Library(HMODULE);

impl Library {
    fn load(name: &WideText) -> Option<Library> {
        let module = unsafe { LoadLibraryW(name.as_ptr()) };
        (!module.is_null()).then_some(Library(module))
    }

    fn task_dialog_indirect(&self) -> Option<TaskDialogIndirect> {
        let address = unsafe { GetProcAddress(self.0, TASK_DIALOG_INDIRECT.as_ptr().cast()) }?;
        Some(unsafe {
            mem::transmute::<unsafe extern "system" fn() -> isize, TaskDialogIndirect>(address)
        })
    }
}

impl Drop for Library {
    fn drop(&mut self) {
        unsafe { FreeLibrary(self.0) };
    }
}

struct OpenedClipboard;

impl OpenedClipboard {
    fn open(owner: HWND) -> Option<OpenedClipboard> {
        (unsafe { OpenClipboard(owner) } != 0).then_some(OpenedClipboard)
    }
}

impl Drop for OpenedClipboard {
    fn drop(&mut self) {
        unsafe { CloseClipboard() };
    }
}

struct GlobalText(HGLOBAL);

impl GlobalText {
    fn new(units: &[u16]) -> Option<GlobalText> {
        let memory = unsafe { GlobalAlloc(GMEM_MOVEABLE, size_of_val(units)) };
        if memory.is_null() {
            return None;
        }
        let text = GlobalText(memory);
        let target = unsafe { GlobalLock(text.0) }.cast::<u16>();
        if target.is_null() {
            return None;
        }
        unsafe { ptr::copy_nonoverlapping(units.as_ptr(), target, units.len()) };
        unsafe { GlobalUnlock(text.0) };
        Some(text)
    }

    fn hand_to_clipboard(self) -> bool {
        let placed = !unsafe { SetClipboardData(u32::from(CF_UNICODETEXT), self.0) }.is_null();
        if placed {
            mem::forget(self);
        }
        placed
    }
}

impl Drop for GlobalText {
    fn drop(&mut self) {
        unsafe { GlobalFree(self.0) };
    }
}

struct ComApartment(bool);

impl ComApartment {
    fn enter() -> ComApartment {
        ComApartment(unsafe { CoInitializeEx(ptr::null(), APARTMENT) } >= 0)
    }
}

impl Drop for ComApartment {
    fn drop(&mut self) {
        if self.0 {
            unsafe { CoUninitialize() };
        }
    }
}

#[cfg(test)]
mod tests {
    use std::io;
    use std::ptr;

    use gdl_session::privilege::TokenKind;
    use windows_sys::Win32::UI::Controls::{TD_ERROR_ICON, TDF_ALLOW_DIALOG_CANCELLATION};

    use super::{CONFIG_SIZE, buttons_of, kind_of, page};
    use crate::windows_dialogs::{
        CLOSE_BUTTON, COPY_DETAILS_BUTTON, PLAY_BUTTON, TaskDialogContent,
    };

    fn content(details: Option<&str>) -> TaskDialogContent {
        TaskDialogContent {
            caption: "Caption".into(),
            instruction: "Title.".into(),
            content: "Body.".into(),
            details: details.map(str::to_owned),
            control_text: "Technical details".into(),
            copied: "Copied.".into(),
            buttons: vec![
                (PLAY_BUTTON, "Play".into()),
                (COPY_DETAILS_BUTTON, "Copy details".into()),
                (CLOSE_BUTTON, "Close".into()),
            ],
            default_button: CLOSE_BUTTON,
            flags: TDF_ALLOW_DIALOG_CANCELLATION,
            play: true,
        }
    }

    #[test]
    fn each_page_holds_the_dialog_s_texts_and_buttons_and_only_the_second_a_footer() {
        let dialog = content(Some("rule=elevated\nversion=1.0.0-beta"))
            .wide()
            .unwrap();
        let buttons = buttons_of(&dialog);
        assert_eq!(buttons.len(), dialog.buttons.len());
        for (button, (id, label)) in buttons.iter().zip(&dialog.buttons) {
            assert_eq!({ button.nButtonID }, *id);
            assert_eq!({ button.pszButtonText }, label.as_ptr());
        }
        let first = page(&dialog, &buttons, ptr::null());
        let copied = page(&dialog, &buttons, dialog.copied.as_ptr());
        for (config, footer) in [(first, ptr::null()), (copied, dialog.copied.as_ptr())] {
            assert_eq!({ config.cbSize }, CONFIG_SIZE);
            assert_eq!({ config.dwFlags }, dialog.flags);
            assert_eq!({ config.pszWindowTitle }, dialog.caption.as_ptr());
            assert_eq!(unsafe { config.Anonymous1.pszMainIcon }, TD_ERROR_ICON);
            assert_eq!({ config.pszMainInstruction }, dialog.instruction.as_ptr());
            assert_eq!({ config.pszContent }, dialog.content.as_ptr());
            assert_eq!({ config.cButtons }, 3);
            assert_eq!({ config.pButtons }, buttons.as_ptr());
            assert_eq!({ config.nDefaultButton }, CLOSE_BUTTON);
            assert_eq!(
                { config.pszExpandedInformation },
                dialog.details.as_ref().unwrap().as_ptr()
            );
            assert_eq!(
                { config.pszExpandedControlText },
                dialog.control_text.as_ptr()
            );
            assert_eq!(
                { config.pszCollapsedControlText },
                dialog.control_text.as_ptr()
            );
            assert_eq!({ config.pszFooter }, footer);
            assert!({ config.pfCallback }.is_some());
            assert_eq!({ config.lpCallbackData }, 0);
        }
        let bare = content(None).wide().unwrap();
        let config = page(&bare, &buttons_of(&bare), ptr::null());
        assert!({ config.pszExpandedInformation }.is_null());
    }

    #[test]
    fn each_elevation_type_names_its_kind() {
        // The three values of TOKEN_ELEVATION_TYPE that Windows defines.
        for (elevation, kind) in [
            (1, TokenKind::Default),
            (2, TokenKind::Full),
            (3, TokenKind::Limited),
        ] {
            assert_eq!(kind_of(elevation).unwrap(), kind, "{elevation}");
        }
        for unknown in [0, 4, -1, i32::MIN, i32::MAX] {
            let error = kind_of(unknown).unwrap_err();
            assert_eq!(error.kind(), io::ErrorKind::InvalidData, "{unknown}");
            assert_eq!(
                error.to_string(),
                format!(
                    "the process's token has elevation type {unknown}, which Windows does not define"
                )
            );
        }
    }
}
