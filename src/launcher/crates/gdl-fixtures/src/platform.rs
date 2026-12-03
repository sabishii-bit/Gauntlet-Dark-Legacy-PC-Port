//! Native fixture operations, behind safe functions so no test needs to start a system shell.

use std::ffi::c_void;
use std::fs::{self, OpenOptions};
use std::io;
use std::os::windows::ffi::OsStrExt;
use std::os::windows::fs::OpenOptionsExt;
use std::os::windows::io::AsRawHandle;
use std::path::{Component, Path, Prefix};
use std::ptr;

/// Opens a folder itself, without following a reparse point at its name.
const OPEN_REPARSE_FOLDER: u32 = 0x0200_0000 | 0x0020_0000;
/// The control code that sets a reparse point on an open file or folder.
const FSCTL_SET_REPARSE_POINT: u32 = 0x0009_00a4;
/// The tag of a directory junction's mount-point reparse data.
const IO_REPARSE_TAG_MOUNT_POINT: u32 = 0xa000_0003;
/// The header before the mount-point fields and their path buffer.
const REPARSE_HEADER_BYTES: usize = 8;
/// The two offset-and-length pairs at the beginning of mount-point data.
const MOUNT_POINT_FIELDS_BYTES: usize = 8;
/// The maximum reparse buffer accepted by Windows.
const MAX_REPARSE_BYTES: usize = 16 * 1024;
/// The prefix of a Win32 verbatim path, in UTF-16 units.
const VERBATIM_PREFIX_UNITS: usize = 4;

#[link(name = "kernel32")]
unsafe extern "system" {
    fn DeviceIoControl(
        device: *mut c_void,
        code: u32,
        input: *const c_void,
        input_size: u32,
        output: *mut c_void,
        output_size: u32,
        returned: *mut u32,
        overlapped: *mut c_void,
    ) -> i32;
}

/// Creates a fresh junction with native reparse data; an existing entry is never changed.
pub(crate) fn make_junction(link: &Path, target: &Path) -> io::Result<()> {
    let link = std::path::absolute(link)?;
    let target = std::path::absolute(target)?;
    let data = junction_data(&target)?;
    fs::create_dir(&link)?;
    let result = set_junction(&link, &data);
    if result.is_err() {
        // Only the empty directory this call just created can be removed on failure.
        let _ = fs::remove_dir(&link);
    }
    result
}

/// Writes mount-point data through a handle to the directory itself.
fn set_junction(link: &Path, data: &[u8]) -> io::Result<()> {
    let folder = OpenOptions::new()
        .write(true)
        .custom_flags(OPEN_REPARSE_FOLDER)
        .open(link)?;
    let mut returned = 0;
    // SAFETY: the live folder handle and initialized input remain valid through this synchronous
    // call. There is no output buffer or asynchronous completion; returned points to a u32.
    let success = unsafe {
        DeviceIoControl(
            folder.as_raw_handle(),
            FSCTL_SET_REPARSE_POINT,
            data.as_ptr().cast(),
            data.len() as u32,
            ptr::null_mut(),
            0,
            &mut returned,
            ptr::null_mut(),
        )
    };
    if success == 0 {
        Err(io::Error::last_os_error())
    } else {
        Ok(())
    }
}

/// A mount-point reparse buffer holding the local drive's native name and its display name.
fn junction_data(target: &Path) -> io::Result<Vec<u8>> {
    let invalid = || io::Error::new(io::ErrorKind::InvalidInput, "invalid junction target");
    let wide: Vec<u16> = target.as_os_str().encode_wide().collect();
    let print = match target.components().next() {
        Some(Component::Prefix(prefix)) => match prefix.kind() {
            Prefix::Disk(_) => &wide[..],
            Prefix::VerbatimDisk(_) => &wide[VERBATIM_PREFIX_UNITS..],
            _ => return Err(invalid()),
        },
        _ => return Err(invalid()),
    };
    if print.contains(&0) {
        return Err(invalid());
    }
    let substitute: Vec<u16> = r"\??\"
        .encode_utf16()
        .chain(print.iter().copied())
        .collect();
    let substitute_bytes = substitute.len() * size_of::<u16>();
    let print_bytes = print.len() * size_of::<u16>();
    let print_offset = substitute_bytes + size_of::<u16>();
    let data_bytes = MOUNT_POINT_FIELDS_BYTES + print_offset + print_bytes + size_of::<u16>();
    if data_bytes + REPARSE_HEADER_BYTES > MAX_REPARSE_BYTES {
        return Err(invalid());
    }
    let mut data = Vec::with_capacity(REPARSE_HEADER_BYTES + data_bytes);
    data.extend_from_slice(&IO_REPARSE_TAG_MOUNT_POINT.to_le_bytes());
    for field in [
        data_bytes as u16,
        0,
        0,
        substitute_bytes as u16,
        print_offset as u16,
        print_bytes as u16,
    ] {
        data.extend_from_slice(&field.to_le_bytes());
    }
    for unit in substitute
        .into_iter()
        .chain([0])
        .chain(print.iter().copied())
        .chain([0])
    {
        data.extend_from_slice(&unit.to_le_bytes());
    }
    Ok(data)
}

#[cfg(test)]
mod tests {
    use super::make_junction;
    use std::fs;

    #[test]
    fn a_junction_refuses_an_existing_directory_without_changing_it() {
        let dir = tempfile::tempdir().unwrap();
        let link = dir.path().join("occupied");
        let target = dir.path().join("target");
        fs::create_dir(&link).unwrap();
        fs::create_dir(&target).unwrap();
        fs::write(link.join("kept"), b"kept").unwrap();
        assert!(make_junction(&link, &target).is_err());
        assert_eq!(fs::read(link.join("kept")).unwrap(), b"kept");
        assert!(
            !fs::symlink_metadata(&link)
                .unwrap()
                .file_type()
                .is_symlink()
        );
        assert!(fs::read_dir(&target).unwrap().next().is_none());
    }
}
