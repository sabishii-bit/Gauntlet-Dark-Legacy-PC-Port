//! Command replies and global notices shared by the session and the page.

use std::path::{Path, PathBuf};

use serde::Serialize;

use crate::headless::shown;

/// The identifier needed to cancel or reattach to an accepted job.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Started {
    pub job_id: String,
}

/// Whether the job accepted a cancellation request in its current phase.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Cancelled {
    pub accepted: bool,
}

/// Whether a page channel was attached to the requested job.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Attached {
    pub attached: bool,
}

/// Technical details ready for the page's copy action.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Diagnostics {
    pub text: String,
}

/// The installation whose completed job requires the page to refresh its view.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct InstallChanged {
    path: String,
}

impl InstallChanged {
    /// Display paths share the session's handling of verbatim and non-Unicode names.
    pub fn new(path: &Path) -> Self {
        Self { path: shown(path) }
    }
}

/// A close request waits for this job even when its phase cannot be cancelled.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Closing {
    pub job_id: String,
    pub cancelled: bool,
}

/// Paths supplied by another start, in the order the player supplied them.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct OpenPaths {
    paths: Vec<String>,
    from: OpenPathsFrom,
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
enum OpenPathsFrom {
    SecondStart,
}

impl OpenPaths {
    /// Keeps the event's origin fixed while formatting every path through the shared rule.
    pub fn second_start(paths: &[PathBuf]) -> Self {
        Self {
            paths: paths.iter().map(|path| shown(path)).collect(),
            from: OpenPathsFrom::SecondStart,
        }
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use serde_json::{Value, json};

    use super::*;

    pub(crate) fn shapes() -> Value {
        json!({
            "Started": Started { job_id: "j-1".into() },
            "Cancelled": [Cancelled { accepted: true }, Cancelled { accepted: false }],
            "Attached": [Attached { attached: true }, Attached { attached: false }],
            "Diagnostics": Diagnostics { text: "Synthetic launcher diagnostics".into() },
            "InstallChanged": InstallChanged::new(Path::new("/synthetic/installation")),
            "Closing": [
                Closing { job_id: "j-1".into(), cancelled: true },
                Closing { job_id: "j-1".into(), cancelled: false },
            ],
            "OpenPaths": OpenPaths::second_start(&[
                PathBuf::from("/synthetic/one.iso"),
                PathBuf::from("/synthetic/two.iso"),
            ]),
        })
    }

    fn assert_path_text(path: &Path, expected: &str) {
        assert_eq!(
            serde_json::to_value(InstallChanged::new(path)).unwrap(),
            json!({"path": expected})
        );
        assert_eq!(
            serde_json::to_value(OpenPaths::second_start(&[path.to_path_buf()])).unwrap(),
            json!({"paths": [expected], "from": "secondStart"})
        );
    }

    #[test]
    fn path_notices_preserve_unicode_and_relative_components() {
        let path = "/synthetic/ä/../installation";
        assert_path_text(Path::new(path), path);
    }

    #[cfg(windows)]
    #[test]
    fn path_notices_strip_verbatim_prefixes() {
        for (path, expected) in [
            (
                r"\\?\C:\synthetic\installation",
                r"C:\synthetic\installation",
            ),
            (
                r"\\?\UNC\server\share\installation",
                r"\\server\share\installation",
            ),
        ] {
            assert_path_text(Path::new(path), expected);
        }
    }

    #[cfg(unix)]
    #[test]
    fn path_notices_show_non_unicode_names_lossily() {
        use std::ffi::OsString;
        use std::os::unix::ffi::OsStringExt;

        let path = PathBuf::from(OsString::from_vec(b"/synthetic/\xff".to_vec()));
        assert_path_text(&path, "/synthetic/\u{fffd}");
    }

    #[cfg(windows)]
    #[test]
    fn path_notices_show_non_unicode_names_lossily() {
        use std::ffi::OsString;
        use std::os::windows::ffi::OsStringExt;

        let mut units: Vec<_> = r"C:\synthetic\".encode_utf16().collect();
        units.push(0xd800);
        let path = PathBuf::from(OsString::from_wide(&units));
        assert_path_text(&path, "C:\\synthetic\\\u{fffd}");
    }
}
