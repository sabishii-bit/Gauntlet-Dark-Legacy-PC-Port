use std::ffi::{OsStr, OsString};
use std::io;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::thread;

const OPENER: &str = "xdg-open";
const SEARCH_VARIABLE: &str = "PATH";

pub(crate) fn host_program(name: &str, environment: &[(OsString, OsString)]) -> Option<PathBuf> {
    let search = environment
        .iter()
        .find(|(variable, _)| variable == SEARCH_VARIABLE)
        .map(|(_, value)| value)?;
    std::env::split_paths(search)
        .filter(|folder| folder.is_absolute())
        .map(|folder| folder.join(name))
        .find(|candidate| candidate.is_file())
}

pub(crate) fn open_on_host(
    target: &OsStr,
    environment: &[(OsString, OsString)],
    folder: Option<&Path>,
) -> io::Result<bool> {
    let Some(opener) = host_program(OPENER, environment) else {
        return Ok(false);
    };
    let mut command = Command::new(opener);
    command
        .arg(target)
        .env_clear()
        .envs(environment.iter().map(|(name, value)| (name, value)))
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null());
    if let Some(folder) = folder {
        command.current_dir(folder);
    }
    let mut child = command.spawn()?;
    thread::spawn(move || {
        let _ = child.wait();
    });
    Ok(true)
}

#[cfg(test)]
mod tests {
    use std::fs;

    use super::*;

    #[test]
    fn the_opener_is_found_in_the_hosts_search_path_only() {
        let dir = tempfile::tempdir().unwrap();
        fs::write(dir.path().join(OPENER), b"").unwrap();
        let host = [(
            OsString::from(SEARCH_VARIABLE),
            OsString::from(format!("relative:{}", dir.path().display())),
        )];
        assert_eq!(host_program(OPENER, &host), Some(dir.path().join(OPENER)));
        assert_eq!(host_program(OPENER, &[]), None);
        assert!(!open_on_host(OsStr::new("/tmp"), &[], None).unwrap());
    }
}
