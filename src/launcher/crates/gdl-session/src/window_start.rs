//! The reasons a window cannot start, independent of the window system that reports them.

use std::fmt;

use gdl_install::Unsupported;

use crate::privilege::Refusal;

/// Why the window does not start, with technical detail for the diagnostic log.
#[derive(Debug)]
pub enum StartRefusal {
    Privilege(Refusal),
    Unsupported(Unsupported),
    WebviewMissing { detail: Box<str> },
    WebviewTooOld { found: WebviewVersion },
    WindowFailed { detail: Box<str> },
}

impl StartRefusal {
    /// The refusal's stable machine name, in camelCase, for reports and logs.
    pub fn rule(&self) -> &'static str {
        match self {
            Self::Privilege(Refusal::Elevated) => "elevated",
            Self::Privilege(Refusal::Root) => "root",
            Self::Unsupported(_) => "unsupported",
            Self::WebviewMissing { .. } => "webviewMissing",
            Self::WebviewTooOld { .. } => "webviewTooOld",
            Self::WindowFailed { .. } => "windowFailed",
        }
    }
}

impl fmt::Display for StartRefusal {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::Privilege(Refusal::Elevated) => f.write_str("The process has an elevated token"),
            Self::Privilege(Refusal::Root) => {
                f.write_str("The process runs as root without permission")
            }
            Self::Unsupported(host) => {
                write!(
                    f,
                    "Unsupported native machine: {:#06x}",
                    host.native_machine
                )
            }
            Self::WebviewMissing { detail } => write!(f, "WebView2 is unavailable: {detail}"),
            Self::WebviewTooOld {
                found: WebviewVersion([major, minor, build, patch]),
            } => {
                write!(
                    f,
                    "WebView2 is below the supported floor: {major}.{minor}.{build}.{patch}"
                )
            }
            Self::WindowFailed { detail } => write!(f, "The window could not be built: {detail}"),
        }
    }
}

impl std::error::Error for StartRefusal {}

/// A WebView2 runtime's version: four numbers, compared in order.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub struct WebviewVersion(pub [u32; 4]);

#[cfg(test)]
mod tests {
    use super::{Refusal, StartRefusal, Unsupported, WebviewVersion};

    /// The most bytes a start refusal may take when returned by value.
    const MOST_ERROR_BYTES: usize = 128;

    #[test]
    fn start_refusals_keep_their_rules_and_technical_details() {
        let cases = [
            (
                StartRefusal::Privilege(Refusal::Elevated),
                "elevated",
                "The process has an elevated token",
            ),
            (
                StartRefusal::Privilege(Refusal::Root),
                "root",
                "The process runs as root without permission",
            ),
            (
                StartRefusal::Unsupported(Unsupported {
                    native_machine: 0xaa64,
                }),
                "unsupported",
                "Unsupported native machine: 0xaa64",
            ),
            (
                StartRefusal::WebviewMissing {
                    detail: "loader refused".into(),
                },
                "webviewMissing",
                "WebView2 is unavailable: loader refused",
            ),
            (
                StartRefusal::WebviewTooOld {
                    found: WebviewVersion([1, 2, 3, 4]),
                },
                "webviewTooOld",
                "WebView2 is below the supported floor: 1.2.3.4",
            ),
            (
                StartRefusal::WindowFailed {
                    detail: "build refused".into(),
                },
                "windowFailed",
                "The window could not be built: build refused",
            ),
        ];
        for (refusal, rule, detail) in cases {
            assert_eq!(refusal.rule(), rule);
            assert_eq!(refusal.to_string(), detail);
        }
        assert!(size_of::<StartRefusal>() <= MOST_ERROR_BYTES);
    }
}
