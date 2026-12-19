//! The crate's direct calls into the system, each behind a safe function. Nothing else in the
//! crate may use `unsafe`.

#[cfg(target_os = "linux")]
mod linux;
#[cfg(windows)]
mod standard_streams;
#[cfg(windows)]
mod windows;

#[cfg(target_os = "linux")]
pub(crate) use linux::{
    EntryStat, OpenedPid, add_seals, adopt_descriptor, available_bytes, exec_directly,
    exec_directly_with_env, exec_named_with_env, fexecve, fstatvfs_noexec, inheritable_duplicate,
    memfd_create, mkdir_at, open_dir_at, open_file_at, pidfd_kill, pidfd_open, pidfd_wait,
    remove_folder_at, rename_at, stat_at_no_follow, unlink_at,
};
#[cfg(all(target_os = "linux", test))]
pub(crate) use linux::{
    SEALS, exec_directly_marking_each, is_close_on_exec, leak_descriptor, make_fifo, seals,
};
#[cfg(windows)]
pub(crate) use standard_streams::keep_standard_streams_from_children;
#[cfg(all(windows, test))]
pub(crate) use windows::{
    MEDIUM_INTEGRITY, ProcessHandle, error_mode, execution_state, map_image, refuse_fault_dialogs,
    resource_bytes, set_short_name, short_path, spawn_filtered, token_integrity,
    token_is_administrator,
};
#[cfg(windows)]
pub(crate) use windows::{
    OpenedProcess, Resource, allow_foreground, end_process, fail_critical_errors, has_console,
    internet_settings_values, is_same_file, known_folder, long_path, native_machine,
    notify_item_updated, onedrive_account_folders, open_process, own_process_created,
    process_created, process_image, reparse_tag, set_execution_state, update_resources,
    wait_process, windows_build,
};
