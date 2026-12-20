//! The Linux calls: starting a program with execv, or with execve and an environment of its own,
//! from a hook that runs in the child before it starts, once close_range, or fcntl one descriptor
//! at a time, has marked every descriptor past the standard streams close-on-exec, so that the
//! program inherits none of them; and another process, opened by its id as a descriptor with
//! pidfd_open, to be waited for with poll and ended with pidfd_send_signal, so that a process that
//! took the id of one that ended is never waited for or signalled in its place.

use std::ffi::{CString, OsStr, OsString, c_char, c_int, c_uint};
use std::fs::File;
use std::io;
use std::os::fd::{AsRawFd, FromRawFd, OwnedFd};
use std::os::unix::ffi::OsStrExt;
use std::os::unix::process::CommandExt;
use std::process::Command;
use std::time::{Duration, Instant};

use crate::probe::MAX_MARKED_DESCRIPTORS;

/// The first descriptor past standard input, output and error.
const FIRST_INHERITED: c_int = 3;

/// The lowest descriptor [`leak_descriptor`] gives, well past any the test process has open.
#[cfg(test)]
const LEAKED_FROM: c_int = 10;

/// How a hook marks the descriptors past the standard streams.
#[derive(Clone, Copy)]
enum Marking {
    /// With close_range, which kernels from 5.11 on take, and one at a time where it is refused.
    Range,
    /// One at a time alone, as on a kernel that refuses close_range.
    #[cfg(test)]
    EachDescriptor,
}

/// Makes `command` start its program with no descriptor past its standard streams, whatever this
/// process holds open without close-on-exec, and as the system loads a program: by execv, never
/// handed to a shell. A hook that runs in the child after its streams and folder are set marks
/// every descriptor from 3 up close-on-exec and then starts the program itself, so the system
/// closes them as the program starts. Marking rather than closing keeps the descriptor through
/// which a child that fails to start tells its parent why. The program is started with execv
/// because a command with a hook is otherwise started with execvp, which hands a file that holds
/// no program to `/bin/sh` to run as a script; with execv such a file is refused.
///
/// The program and its arguments are taken as they stand: call this once they are set. The
/// program runs with this process's environment and names itself by its path: a command whose
/// environment was changed through `env`, `envs` or `env_remove` is refused, while `env_clear`
/// and `CommandExt::arg0`, which a command does not show, are not honoured, so a caller must not
/// use them. A program or argument that holds a NUL never reaches the hook: std refuses such a
/// command as it starts it.
pub(crate) fn exec_directly(command: &mut Command) -> io::Result<()> {
    install_hook(command, Marking::Range, None, None)
}

/// What [`exec_directly`] does, the program started with execve and exactly `env` as its
/// environment, each variable a name and its value, whatever this process's own environment is:
/// so that a program started long after the launcher started, from a thread of its own, gets the
/// environment the launcher was given, not one a library changed since. A command whose own
/// environment was changed is refused as [`exec_directly`] refuses it, since its changes would not
/// reach the program; so are a variable whose name is empty or holds `=`, and a name or value that
/// holds a NUL, which no environment can carry, before anything starts.
pub(crate) fn exec_directly_with_env(
    command: &mut Command,
    env: &[(OsString, OsString)],
) -> io::Result<()> {
    install_hook(command, Marking::Range, Some(env), None)
}

pub(crate) fn exec_named_with_env(
    command: &mut Command,
    name: &OsStr,
    env: &[(OsString, OsString)],
) -> io::Result<()> {
    install_hook(command, Marking::Range, Some(env), Some(name))
}

/// What [`exec_directly`] does, with every descriptor marked one at a time, as on a kernel that
/// refuses close_range.
#[cfg(test)]
pub(crate) fn exec_directly_marking_each(command: &mut Command) -> io::Result<()> {
    install_hook(command, Marking::EachDescriptor, None, None)
}

/// Sets the hook that marks the descriptors as `marking` says and starts `command`'s program, with
/// `env` as its environment when given and this process's otherwise.
fn install_hook(
    command: &mut Command,
    marking: Marking,
    env: Option<&[(OsString, OsString)]>,
    name: Option<&OsStr>,
) -> io::Result<()> {
    if command.get_envs().next().is_some() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "a program started without inherited descriptors takes no change to the environment",
        ));
    }
    let program = Program::of(command, env, name)?;
    let limit = descriptor_limit();
    // SAFETY: the hook runs in the child between fork and exec, where only calls safe in a
    // signal handler may be made: it calls close_range, fcntl and execv or execve, which are, and
    // reads errno; it allocates nothing, takes no lock and touches only what it owns, the
    // program's strings made before the fork.
    unsafe {
        command.pre_exec(move || {
            mark_inherited(limit, marking)?;
            Err(program.exec())
        });
    }
    Ok(())
}

/// A program, its arguments and the environment it is given as execv and execve take them:
/// NUL-terminated strings, and lists of pointers to them that a null ends.
struct Program {
    path: CString,
    _name: Option<CString>,
    /// The arguments after the first, which `argv` points into.
    _args: Vec<CString>,
    argv: Vec<*const c_char>,
    /// Each variable of the environment the program is given, as `name=value`, which `envp`
    /// points into.
    _variables: Vec<CString>,
    /// Pointers to each variable, then a null, when the program is given an environment of its
    /// own; `None` when it takes this process's.
    envp: Option<Vec<*const c_char>>,
}

// SAFETY: `argv` and `envp` point only into strings this value owns, whose bytes stay where they
// are while it lives, since moving a CString moves only its pointer; nothing writes through the
// pointers.
unsafe impl Send for Program {}
// SAFETY: the same; the value is only read.
unsafe impl Sync for Program {}

impl Program {
    /// `command`'s program and arguments, and `env` when given, refused when one holds a NUL,
    /// which std's command, keeping a stand-in for such a string, never gives, or when a variable's
    /// name is empty or holds `=`, which would make another variable of it.
    fn of(
        command: &Command,
        env: Option<&[(OsString, OsString)]>,
        name: Option<&OsStr>,
    ) -> io::Result<Program> {
        let path = c_string(command.get_program().as_bytes())?;
        let name = name.map(|name| c_string(name.as_bytes())).transpose()?;
        let args = command
            .get_args()
            .map(|arg| c_string(arg.as_bytes()))
            .collect::<io::Result<Vec<_>>>()?;
        let mut argv = Vec::with_capacity(args.len() + 2);
        argv.push(name.as_ref().unwrap_or(&path).as_ptr());
        argv.extend(args.iter().map(|arg| arg.as_ptr()));
        argv.push(std::ptr::null());
        let variables = variables_of(env.unwrap_or_default())?;
        let envp = env.map(|_| pointers(&variables));
        Ok(Program {
            path,
            _name: name,
            _args: args,
            argv,
            _variables: variables,
            envp,
        })
    }

    /// Replaces the calling process with the program; returns only when the system refused, with
    /// why.
    fn exec(&self) -> io::Error {
        match &self.envp {
            Some(envp) => unsafe {
                libc::execve(self.path.as_ptr(), self.argv.as_ptr(), envp.as_ptr())
            },
            None => unsafe { libc::execv(self.path.as_ptr(), self.argv.as_ptr()) },
        };
        io::Error::last_os_error()
    }
}

/// The highest descriptor number a hook marks one at a time, plus one: this process's soft limit
/// on open files, read before the fork, at most [`MAX_MARKED_DESCRIPTORS`].
fn descriptor_limit() -> c_int {
    let mut limit = libc::rlimit {
        rlim_cur: 0,
        rlim_max: 0,
    };
    // SAFETY: the call writes the limit into `limit`, a local that outlives it.
    let read = unsafe { libc::getrlimit(libc::RLIMIT_NOFILE, &mut limit) };
    let soft = if read == 0 {
        limit.rlim_cur.min(MAX_MARKED_DESCRIPTORS)
    } else {
        MAX_MARKED_DESCRIPTORS
    };
    c_int::try_from(soft).unwrap_or(c_int::MAX)
}

/// Marks every open descriptor from [`FIRST_INHERITED`] up close-on-exec, as `marking` says: with
/// close_range when the kernel takes it, else each below `limit` with fcntl, passing over those
/// that are not open. Runs in the child before its program starts.
fn mark_inherited(limit: c_int, marking: Marking) -> io::Result<()> {
    if matches!(marking, Marking::Range) {
        // SAFETY: close_range with CLOSE_RANGE_CLOEXEC only sets the close-on-exec flag of the
        // descriptors in the range, and takes only numbers; a kernel that does not know it, or
        // its flag, refuses it and changes nothing.
        let marked = unsafe {
            libc::syscall(
                libc::SYS_close_range,
                FIRST_INHERITED.cast_unsigned(),
                c_uint::MAX,
                libc::CLOSE_RANGE_CLOEXEC,
            )
        };
        if marked == 0 {
            return Ok(());
        }
    }
    for descriptor in FIRST_INHERITED..limit {
        // SAFETY: F_SETFD only sets the descriptor's flags, of which FD_CLOEXEC is the one there
        // is, and fails with EBADF when the descriptor is not open.
        let set = unsafe { libc::fcntl(descriptor, libc::F_SETFD, libc::FD_CLOEXEC) };
        if set == -1 {
            let error = io::Error::last_os_error();
            if error.raw_os_error() != Some(libc::EBADF) {
                return Err(error);
            }
        }
    }
    Ok(())
}

/// What opening a process by its id as a descriptor found.
pub(crate) enum OpenedPid {
    /// The process's descriptor, which stays the process's whatever later takes its id.
    Open(OwnedFd),
    /// No process has the id: it ended, and was reaped. The id may still name the process group
    /// or session it led, while another process is in it.
    Gone,
    /// The kernel has no pidfd_open, as kernels before 5.3 do not.
    Unsupported,
}

/// Opens the process whose id is `pid` as a descriptor, as pidfd_open opens one: ESRCH, no such
/// process, and EINVAL are [`OpenedPid::Gone`], and ENOSYS [`OpenedPid::Unsupported`]; any other
/// refusal is the kernel's own error. An id of 0 names no process and is refused before the call.
///
/// The kernel answers EINVAL for an id that no process has but a process group or session still
/// does: that of a group leader reaped while another process of its group runs, as a launcher
/// started from a job-control shell is once the shell has reaped it and the copy it handed over
/// to still runs in its group. Newer kernels answer ESRCH there too. With the id above 0 and no
/// flags given, EINVAL means nothing else.
pub(crate) fn pidfd_open(pid: u32) -> io::Result<OpenedPid> {
    let pid = libc::pid_t::try_from(pid)
        .ok()
        .filter(|&pid| pid > 0)
        .ok_or_else(|| {
            io::Error::new(
                io::ErrorKind::InvalidInput,
                "a process id is 0 or past what Linux numbers processes with",
            )
        })?;
    // SAFETY: the call takes only numbers, and a descriptor it gives is this process's own, which
    // no other value owns.
    let opened = unsafe { libc::syscall(libc::SYS_pidfd_open, pid, 0) };
    if opened == -1 {
        let error = io::Error::last_os_error();
        return match error.raw_os_error() {
            Some(libc::ESRCH | libc::EINVAL) => Ok(OpenedPid::Gone),
            Some(libc::ENOSYS) => Ok(OpenedPid::Unsupported),
            _ => Err(error),
        };
    }
    let descriptor = c_int::try_from(opened).map_err(|_| {
        io::Error::new(
            io::ErrorKind::InvalidData,
            "pidfd_open gave a descriptor past any descriptor's number",
        )
    })?;
    // SAFETY: the descriptor was just opened, and is owned by nothing else, so the value made from
    // it alone closes it.
    Ok(OpenedPid::Open(unsafe { OwnedFd::from_raw_fd(descriptor) }))
}

/// Waits up to `limit` for the process `pidfd` opened to end, as poll tells of one: `true` when it
/// has ended, `false` when it still runs at the limit. A wait a signal cuts short goes on for what
/// is left of the limit.
pub(crate) fn pidfd_wait(pidfd: &OwnedFd, limit: Duration) -> io::Result<bool> {
    let deadline = Instant::now() + limit;
    loop {
        let left = deadline.saturating_duration_since(Instant::now());
        // Rounded up, so that a wait never ends before its limit.
        let millis = c_int::try_from(left.as_micros().div_ceil(1000)).unwrap_or(c_int::MAX);
        let mut watched = libc::pollfd {
            fd: pidfd.as_raw_fd(),
            events: libc::POLLIN,
            revents: 0,
        };
        // SAFETY: the call reads and writes one pollfd, a local that outlives it, which names a
        // descriptor open through the call.
        let ready = unsafe { libc::poll(&mut watched, 1, millis) };
        if ready > 0 {
            return Ok(true);
        }
        if ready == 0 {
            if Instant::now() >= deadline {
                return Ok(false);
            }
            continue;
        }
        let error = io::Error::last_os_error();
        if error.raw_os_error() != Some(libc::EINTR) {
            return Err(error);
        }
    }
}

/// Ends the process `pidfd` opened with SIGKILL, as pidfd_send_signal sends a signal to the very
/// process the descriptor names. The kernel ends it after the call returns: [`pidfd_wait`] tells
/// when it has.
pub(crate) fn pidfd_kill(pidfd: &OwnedFd) -> io::Result<()> {
    // SAFETY: the call takes a descriptor open through it, a signal's number, no information about
    // the signal, which a null asks for, and no flags; it reaches only the process the descriptor
    // names.
    let sent = unsafe {
        libc::syscall(
            libc::SYS_pidfd_send_signal,
            pidfd.as_raw_fd(),
            libc::SIGKILL,
            std::ptr::null::<libc::siginfo_t>(),
            0_u32,
        )
    };
    if sent == -1 {
        Err(io::Error::last_os_error())
    } else {
        Ok(())
    }
}

/// A copy of `file`'s descriptor without close-on-exec, numbered [`LEAKED_FROM`] or above, as a
/// library that opens a file without the flag leaves one: every program this process starts
/// inherits it unless it is marked.
#[cfg(test)]
pub(crate) fn leak_descriptor(file: &std::fs::File) -> io::Result<OwnedFd> {
    // SAFETY: F_DUPFD makes a new descriptor for the file `file` holds open, without
    // close-on-exec, and takes only numbers.
    let copy = unsafe { libc::fcntl(file.as_raw_fd(), libc::F_DUPFD, LEAKED_FROM) };
    if copy == -1 {
        return Err(io::Error::last_os_error());
    }
    // SAFETY: `copy` is a descriptor just made, which nothing else owns or closes.
    Ok(unsafe { OwnedFd::from_raw_fd(copy) })
}

fn c_string(text: &[u8]) -> io::Result<CString> {
    CString::new(text).map_err(|_| {
        io::Error::new(
            io::ErrorKind::InvalidInput,
            "a string given to Linux holds a NUL",
        )
    })
}

fn variables_of(env: &[(OsString, OsString)]) -> io::Result<Vec<CString>> {
    env.iter()
        .map(|(name, value)| {
            let name = name.as_bytes();
            if name.is_empty() || name.contains(&b'=') {
                return Err(io::Error::new(
                    io::ErrorKind::InvalidInput,
                    "a variable's name is empty or holds '='",
                ));
            }
            c_string(&[name, &b"="[..], value.as_bytes()].concat())
        })
        .collect()
}

fn pointers(strings: &[CString]) -> Vec<*const c_char> {
    strings
        .iter()
        .map(|text| text.as_ptr())
        .chain(std::iter::once(std::ptr::null()))
        .collect()
}

fn entry_name(name: &OsStr) -> io::Result<CString> {
    let bytes = name.as_bytes();
    if bytes.is_empty() || bytes.contains(&b'/') || bytes == b"." || bytes == b".." {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "a name inside a folder is empty, holds '/' or names a folder itself",
        ));
    }
    c_string(bytes)
}

fn checked(result: c_int) -> io::Result<c_int> {
    if result == -1 {
        Err(io::Error::last_os_error())
    } else {
        Ok(result)
    }
}

fn adopt_opened(opened: c_int) -> io::Result<File> {
    let descriptor = checked(opened)?;
    Ok(unsafe { File::from_raw_fd(descriptor) })
}

pub(crate) const SEALS: c_int =
    libc::F_SEAL_SEAL | libc::F_SEAL_SHRINK | libc::F_SEAL_GROW | libc::F_SEAL_WRITE;

pub(crate) fn memfd_create(name: &str) -> io::Result<(File, bool)> {
    let name = c_string(name.as_bytes())?;
    let flags = libc::MFD_CLOEXEC | libc::MFD_ALLOW_SEALING;
    let made = unsafe { libc::memfd_create(name.as_ptr(), flags | libc::MFD_EXEC) };
    if made == -1 && io::Error::last_os_error().raw_os_error() == Some(libc::EINVAL) {
        let made = unsafe { libc::memfd_create(name.as_ptr(), flags) };
        return Ok((adopt_opened(made)?, true));
    }
    Ok((adopt_opened(made)?, false))
}

pub(crate) fn add_seals(file: &File) -> io::Result<()> {
    checked(unsafe { libc::fcntl(file.as_raw_fd(), libc::F_ADD_SEALS, SEALS) }).map(drop)
}

#[cfg(test)]
pub(crate) fn seals(file: &File) -> io::Result<c_int> {
    checked(unsafe { libc::fcntl(file.as_raw_fd(), libc::F_GET_SEALS) })
}

pub(crate) fn open_dir_at(parent: &File, name: &OsStr) -> io::Result<File> {
    let name = entry_name(name)?;
    let flags = libc::O_RDONLY | libc::O_DIRECTORY | libc::O_NOFOLLOW | libc::O_CLOEXEC;
    adopt_opened(unsafe { libc::openat(parent.as_raw_fd(), name.as_ptr(), flags) })
}

pub(crate) fn mkdir_at(parent: &File, name: &OsStr, mode: u32) -> io::Result<()> {
    let name = entry_name(name)?;
    checked(unsafe { libc::mkdirat(parent.as_raw_fd(), name.as_ptr(), mode) }).map(drop)
}

pub(crate) fn open_file_at(
    folder: &File,
    name: &OsStr,
    flags: c_int,
    mode: u32,
) -> io::Result<File> {
    let name = entry_name(name)?;
    let flags = flags | libc::O_CLOEXEC;
    adopt_opened(unsafe { libc::openat(folder.as_raw_fd(), name.as_ptr(), flags, mode) })
}

pub(crate) fn rename_at(folder: &File, from: &OsStr, to: &OsStr) -> io::Result<()> {
    let from = entry_name(from)?;
    let to = entry_name(to)?;
    let descriptor = folder.as_raw_fd();
    checked(unsafe { libc::renameat(descriptor, from.as_ptr(), descriptor, to.as_ptr()) }).map(drop)
}

pub(crate) fn unlink_at(folder: &File, name: &OsStr) -> io::Result<()> {
    let name = entry_name(name)?;
    checked(unsafe { libc::unlinkat(folder.as_raw_fd(), name.as_ptr(), 0) }).map(drop)
}

pub(crate) fn remove_folder_at(folder: &File, name: &OsStr) -> io::Result<()> {
    let name = entry_name(name)?;
    checked(unsafe { libc::unlinkat(folder.as_raw_fd(), name.as_ptr(), libc::AT_REMOVEDIR) })
        .map(drop)
}

pub(crate) fn available_bytes(file: &File) -> io::Result<u64> {
    let mut volume: libc::statvfs = unsafe { std::mem::zeroed() };
    checked(unsafe { libc::fstatvfs(file.as_raw_fd(), &mut volume) })?;
    Ok(volume.f_bavail.saturating_mul(volume.f_frsize))
}

pub(crate) fn fstatvfs_noexec(file: &File) -> io::Result<bool> {
    let mut volume: libc::statvfs = unsafe { std::mem::zeroed() };
    checked(unsafe { libc::fstatvfs(file.as_raw_fd(), &mut volume) })?;
    Ok(volume.f_flag & libc::ST_NOEXEC != 0)
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) struct EntryStat {
    pub(crate) mode: u32,
    pub(crate) uid: u32,
    pub(crate) size: u64,
    pub(crate) modified: (i64, i64),
}

impl EntryStat {
    pub(crate) fn is_regular(&self) -> bool {
        self.mode & libc::S_IFMT == libc::S_IFREG
    }

    pub(crate) fn is_link(&self) -> bool {
        self.mode & libc::S_IFMT == libc::S_IFLNK
    }
}

pub(crate) fn stat_at_no_follow(folder: &File, name: &OsStr) -> io::Result<EntryStat> {
    let name = entry_name(name)?;
    let mut stat: libc::stat = unsafe { std::mem::zeroed() };
    checked(unsafe {
        libc::fstatat(
            folder.as_raw_fd(),
            name.as_ptr(),
            &mut stat,
            libc::AT_SYMLINK_NOFOLLOW,
        )
    })?;
    Ok(EntryStat {
        mode: stat.st_mode,
        uid: stat.st_uid,
        size: u64::try_from(stat.st_size).unwrap_or(0),
        modified: (stat.st_mtime, stat.st_mtime_nsec),
    })
}

pub(crate) fn inheritable_duplicate(file: &File) -> io::Result<OwnedFd> {
    let copy = checked(unsafe { libc::fcntl(file.as_raw_fd(), libc::F_DUPFD, FIRST_INHERITED) })?;
    Ok(unsafe { OwnedFd::from_raw_fd(copy) })
}

pub(crate) fn adopt_descriptor(descriptor: c_int) -> io::Result<File> {
    let mut stat: libc::stat = unsafe { std::mem::zeroed() };
    checked(unsafe { libc::fstat(descriptor, &mut stat) })?;
    let flags = checked(unsafe { libc::fcntl(descriptor, libc::F_GETFD) })?;
    if flags & libc::FD_CLOEXEC != 0 {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "the descriptor is this process's own, not one an exec handed it",
        ));
    }
    checked(unsafe { libc::fcntl(descriptor, libc::F_SETFD, flags | libc::FD_CLOEXEC) })?;
    if stat.st_mode & libc::S_IFMT != libc::S_IFREG {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            "the descriptor is not a regular file's",
        ));
    }
    Ok(unsafe { File::from_raw_fd(descriptor) })
}

#[cfg(test)]
pub(crate) fn is_close_on_exec(descriptor: c_int) -> io::Result<bool> {
    let flags = checked(unsafe { libc::fcntl(descriptor, libc::F_GETFD) })?;
    Ok(flags & libc::FD_CLOEXEC != 0)
}

#[cfg(test)]
pub(crate) fn make_fifo(path: &std::path::Path) -> io::Result<()> {
    let path = c_string(path.as_os_str().as_bytes())?;
    checked(unsafe { libc::mkfifo(path.as_ptr(), 0o600) }).map(drop)
}

pub(crate) fn fexecve(file: &File, argv: &[OsString], env: &[(OsString, OsString)]) -> io::Error {
    let prepared = argv
        .iter()
        .map(|arg| c_string(arg.as_bytes()))
        .collect::<io::Result<Vec<_>>>()
        .and_then(|args| Ok((args, variables_of(env)?)));
    let (args, variables) = match prepared {
        Ok(prepared) => prepared,
        Err(error) => return error,
    };
    if args.is_empty() {
        return io::Error::new(io::ErrorKind::InvalidInput, "a program is given no name");
    }
    let argv = pointers(&args);
    let envp = pointers(&variables);
    unsafe { libc::fexecve(file.as_raw_fd(), argv.as_ptr(), envp.as_ptr()) };
    io::Error::last_os_error()
}

#[cfg(test)]
mod tests {
    use std::collections::BTreeMap;
    use std::ffi::OsString;
    use std::io;
    use std::process::{Command, Stdio};

    use gdl_fixtures::{STAND_IN_ENVIRONMENT, TestChild, place_stand_in};

    use super::{exec_directly, exec_directly_with_env};

    /// An absolute program name used only when command preparation must refuse to start it.
    const NOT_STARTED: &str = "/program-that-must-not-start";

    /// A variable the test changes for a command, which nothing reads.
    const VARIABLE: &str = "GDL_EXEC_DIRECTLY_TEST";

    /// `env` as a command's environment, each variable a name and its value.
    fn given(env: &[(&str, &str)]) -> Vec<(OsString, OsString)> {
        env.iter()
            .map(|&(name, value)| (OsString::from(name), OsString::from(value)))
            .collect()
    }

    /// The exact environment reported by a standalone program copied into this test's folder.
    fn environment_written(env: &[(OsString, OsString)]) -> BTreeMap<String, String> {
        let dir = tempfile::tempdir().unwrap();
        let program = dir.path().join("environment");
        place_stand_in(&program).unwrap();
        let mut command = Command::new(&program);
        command
            .arg(STAND_IN_ENVIRONMENT)
            .stdin(Stdio::null())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped());
        exec_directly_with_env(&mut command, env).unwrap();
        let output = TestChild::spawn(&mut command)
            .unwrap()
            .wait_with_output()
            .unwrap();
        assert!(output.status.success(), "{output:?}");
        serde_json::from_slice(&output.stdout).unwrap()
    }

    #[test]
    fn a_given_environment_is_the_whole_environment() {
        // Whatever this process's own environment holds, the program gets exactly what is given,
        // with neither inherited additions nor lost empty values.
        let env = given(&[(VARIABLE, "given value"), ("SECOND", "")]);
        assert_eq!(
            environment_written(&env),
            BTreeMap::from([
                (VARIABLE.to_owned(), "given value".to_owned()),
                ("SECOND".to_owned(), String::new())
            ])
        );
        // An empty one is empty.
        assert!(environment_written(&[]).is_empty());
    }

    #[test]
    fn a_variable_no_environment_can_carry_is_refused() {
        for (what, env) in [
            ("an empty name", given(&[("", "value")])),
            ("a name with '='", given(&[("A=B", "value")])),
            ("a NUL in a name", given(&[("A\0B", "value")])),
            ("a NUL in a value", given(&[(VARIABLE, "a\0b")])),
        ] {
            let mut command = Command::new(NOT_STARTED);
            let error = exec_directly_with_env(&mut command, &env).unwrap_err();
            assert_eq!(error.kind(), io::ErrorKind::InvalidInput, "{what}: {error}");
        }
        // A change to the command's own environment would not reach the program either.
        let mut command = Command::new(NOT_STARTED);
        command.env(VARIABLE, "1");
        let error = exec_directly_with_env(&mut command, &given(&[])).unwrap_err();
        assert_eq!(error.kind(), io::ErrorKind::InvalidInput, "{error}");
    }

    #[test]
    fn a_changed_environment_is_refused() {
        // The program would run with this process's environment, not the one asked for, so a
        // command that sets or removes a variable is refused rather than started without it.
        let mut set = Command::new(NOT_STARTED);
        set.env(VARIABLE, "1");
        let mut removed = Command::new(NOT_STARTED);
        removed.env_remove(VARIABLE);
        for (what, mut command) in [("set", set), ("removed", removed)] {
            let error = exec_directly(&mut command).unwrap_err();
            assert_eq!(error.kind(), io::ErrorKind::InvalidInput, "{what}: {error}");
        }
        // A command that leaves the environment alone is started.
        let dir = tempfile::tempdir().unwrap();
        let program = dir.path().join("environment");
        place_stand_in(&program).unwrap();
        let mut command = Command::new(&program);
        command
            .arg(STAND_IN_ENVIRONMENT)
            .stdin(Stdio::null())
            .stdout(Stdio::null())
            .stderr(Stdio::null());
        exec_directly(&mut command).unwrap();
        let status = TestChild::spawn(&mut command).unwrap().wait().unwrap();
        assert!(status.success(), "{status:?}");
    }
}
