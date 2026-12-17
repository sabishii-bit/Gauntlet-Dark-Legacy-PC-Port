use std::ffi::{OsStr, OsString};
use std::fs::File;
use std::io::{self, Write};
use std::os::unix::fs::MetadataExt;
use std::path::{Path, PathBuf};

use super::{ENTRY_LOG, LOGS_FOLDER, MAX_ENTRY_LOG, PrivateFolder, SkipReason};
use crate::LAUNCHER_IDENTIFIER;

const ROTATED_ENTRY_LOG: &str = "entry.log.1";

#[derive(Debug)]
pub struct EntryLog {
    file: File,
    path: PathBuf,
}

impl EntryLog {
    pub fn open(state_base: &Path, euid: u32) -> io::Result<EntryLog> {
        let owned = [
            OsString::from(LAUNCHER_IDENTIFIER),
            OsString::from(LOGS_FOLDER),
        ];
        let folder = PrivateFolder::open(state_base, &owned, euid, true, false)
            .map_err(SkipReason::into_io)?;
        let name = OsStr::new(ENTRY_LOG);
        match folder.stat(name) {
            Ok(stat) if stat.is_regular() && stat.size > MAX_ENTRY_LOG => {
                folder.rename(name, OsStr::new(ROTATED_ENTRY_LOG))?;
            }
            Ok(_) => {}
            Err(error) if error.kind() == io::ErrorKind::NotFound => {}
            Err(error) => return Err(error),
        }
        let file = folder.open_log(name)?;
        let metadata = file.metadata()?;
        if !metadata.is_file() || metadata.uid() != euid {
            return Err(io::Error::new(
                io::ErrorKind::PermissionDenied,
                "the entry log is not a file of the user the launcher runs as",
            ));
        }
        Ok(EntryLog {
            file,
            path: folder.path().join(ENTRY_LOG),
        })
    }

    pub fn path(&self) -> &Path {
        &self.path
    }

    pub fn append(&self, line: &str) -> io::Result<()> {
        let mut text = String::with_capacity(line.len() + 1);
        text.push_str(line);
        text.push('\n');
        (&self.file).write_all(text.as_bytes())
    }
}
