//! Native paths accepted from the page, and the bounded set the window has handed it.

use std::collections::VecDeque;
use std::path::{Path, PathBuf};

use crate::error::SessionError;

/// The most recently handed paths retained for requests that change an installation.
pub const MAX_GIVEN_PATHS: usize = 256;

/// An absolute native path with no device namespace or embedded NUL.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct PathArg(PathBuf);

impl PathArg {
    /// Parses without accessing the filesystem or resolving against a working directory.
    pub fn parse(given: &str) -> Result<Self, SessionError> {
        let prefix = given.replace('/', "\\");
        let path = Path::new(given);
        if given.is_empty()
            || given.contains('\0')
            || !path.is_absolute()
            || [r"\\?\", r"\\.\", r"\??\"]
                .iter()
                .any(|p| prefix.starts_with(p))
        {
            return Err(SessionError::PathRefused {
                given: given.into(),
            });
        }
        Ok(Self(path.into()))
    }

    /// The parsed path, with the filesystem's own interpretation of its ancestors retained.
    pub fn as_path(&self) -> &Path {
        &self.0
    }

    pub(crate) fn from_path(path: &Path) -> Result<Self, SessionError> {
        match path.to_str() {
            Some(path) => Self::parse(path),
            None => Err(SessionError::PathRefused {
                given: path.to_string_lossy().into(),
            }),
        }
    }
}

/// Exact paths handed out by Rust; looking at an arbitrary path never grants a write to it.
#[derive(Default)]
pub(crate) struct GivenPaths(VecDeque<PathBuf>);

impl GivenPaths {
    pub(crate) fn give(&mut self, path: &Path) {
        self.0.retain(|known| known != path);
        self.0.push_back(path.into());
        if self.0.len() > MAX_GIVEN_PATHS {
            self.0.pop_front();
        }
    }

    pub(crate) fn check(&self, path: &Path) -> Result<(), SessionError> {
        if self.0.iter().any(|known| known == path) {
            Ok(())
        } else {
            Err(SessionError::PathNotGiven { path: path.into() })
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn malformed_relative_and_device_paths_are_refused_without_io() {
        for path in [
            "",
            "relative",
            "../game",
            "file:///game",
            "https://example.invalid/a",
            "C:relative",
            "\0",
            "/absolute\0path",
            r"\\?\C:\game",
            r"\\.\C:\game",
            r"\??\C:\game",
            "//?/C:/game",
            "//./C:/game",
            "/??/C:/game",
        ] {
            assert_eq!(
                PathArg::parse(path).unwrap_err().rule(),
                "pathRefused",
                "{path:?}"
            );
        }
    }

    #[test]
    fn native_paths_keep_their_characters_and_ancestor_resolution() {
        #[cfg(windows)]
        let path = r"C:\players\ä\linked\..\game";
        #[cfg(not(windows))]
        let path = "/players/ä/linked/../game";
        assert_eq!(PathArg::parse(path).unwrap().as_path().as_os_str(), path);
    }

    #[test]
    fn only_given_paths_pass_and_the_oldest_is_evicted() {
        let root = tempfile::tempdir().unwrap();
        let mut given = GivenPaths::default();
        let first = root.path().join("first");
        given.give(&first);
        assert!(given.check(&first).is_ok());
        assert!(given.check(&root.path().join("other")).is_err());
        for n in 0..MAX_GIVEN_PATHS {
            given.give(&root.path().join(n.to_string()));
        }
        assert!(given.check(&first).is_err());
        let last = root.path().join((MAX_GIVEN_PATHS - 1).to_string());
        for _ in 0..MAX_GIVEN_PATHS {
            given.give(&last);
        }
        assert_eq!(given.0.len(), MAX_GIVEN_PATHS);
        assert!(given.check(&root.path().join("0")).is_ok());
    }
}
