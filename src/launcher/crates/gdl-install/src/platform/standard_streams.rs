use windows_sys::Win32::Foundation::{
    HANDLE, HANDLE_FLAG_INHERIT, INVALID_HANDLE_VALUE, SetHandleInformation,
};
use windows_sys::Win32::System::Console::{
    GetStdHandle, STD_ERROR_HANDLE, STD_HANDLE, STD_INPUT_HANDLE, STD_OUTPUT_HANDLE,
};

const STREAMS: [STD_HANDLE; 3] = [STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE];

fn stream_handle(stream: STD_HANDLE) -> Option<HANDLE> {
    let handle = unsafe { GetStdHandle(stream) };
    (!handle.is_null() && handle != INVALID_HANDLE_VALUE).then_some(handle)
}

pub(crate) fn keep_standard_streams_from_children() {
    for handle in STREAMS.into_iter().filter_map(stream_handle) {
        unsafe { SetHandleInformation(handle, HANDLE_FLAG_INHERIT, 0) };
    }
}

#[cfg(test)]
mod tests {
    use windows_sys::Win32::Foundation::GetHandleInformation;

    use super::*;

    #[test]
    fn no_standard_stream_is_inherited_afterwards() {
        keep_standard_streams_from_children();
        for handle in STREAMS.into_iter().filter_map(stream_handle) {
            let mut flags = 0;
            if unsafe { GetHandleInformation(handle, &mut flags) } != 0 {
                assert_eq!(flags & HANDLE_FLAG_INHERIT, 0, "{handle:?}");
            }
        }
    }
}
