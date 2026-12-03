//! The reasons a window cannot start and the WebView2 floor, independent of the window system.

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

/// The oldest supported WebView2 runtime, paired with the SDK used by webview2-com-sys 0.39.1.
/// Recheck this floor when Tauri or the WebView2 bindings change.
pub const WEBVIEW2_FLOOR: WebviewVersion = WebviewVersion([145, 0, 3800, 47]);

/// A WebView2 runtime's version: four numbers, compared in order.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub struct WebviewVersion(pub [u32; 4]);

impl WebviewVersion {
    /// Reads the loader's four decimal parts before the first space, ignoring its channel suffix.
    /// Anything else, including a part that cannot fit in a `u32`, gives `None`.
    pub fn parse(answer: &str) -> Option<Self> {
        let version = answer
            .split_once(' ')
            .map_or(answer, |(version, _)| version);
        let mut parts = version.split('.');
        let mut numbers = [0; 4];
        for number in &mut numbers {
            let part = parts.next()?;
            if part.is_empty() || !part.bytes().all(|byte| byte.is_ascii_digit()) {
                return None;
            }
            *number = part.parse().ok()?;
        }
        parts.next().is_none().then_some(Self(numbers))
    }
}

/// How the runtime found stands against the floor; unknown text is kept for the diagnostic log.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum WebviewVerdict {
    Fits(WebviewVersion),
    TooOld(WebviewVersion),
    Missing,
    Unknown(Box<str>),
}

/// Judges the loader's answer. An error or empty answer means no runtime was found.
/// Unparseable nonempty text is kept as unknown so the caller can log it and try the window.
pub fn judge_webview(answer: Result<&str, &str>) -> WebviewVerdict {
    match answer {
        Err(_) | Ok("") => WebviewVerdict::Missing,
        Ok(answer) => match WebviewVersion::parse(answer) {
            Some(version) if version < WEBVIEW2_FLOOR => WebviewVerdict::TooOld(version),
            Some(version) => WebviewVerdict::Fits(version),
            None => WebviewVerdict::Unknown(answer.into()),
        },
    }
}

#[cfg(test)]
mod tests {
    use super::{
        Refusal, StartRefusal, Unsupported, WEBVIEW2_FLOOR, WebviewVerdict, WebviewVersion,
        judge_webview,
    };
    use crate::privilege::{Privilege, StartMode, TokenKind, refusal};

    /// The most bytes a start refusal may take when returned by value.
    const MOST_ERROR_BYTES: usize = 128;

    #[test]
    fn the_floor_is_the_sdk_runtime() {
        assert_eq!(WEBVIEW2_FLOOR, WebviewVersion([145, 0, 3800, 47]));
        assert_eq!(
            judge_webview(Ok("145.0.3800.47")),
            WebviewVerdict::Fits(WEBVIEW2_FLOOR)
        );
        assert_eq!(
            judge_webview(Ok("145.0.3800.46")),
            WebviewVerdict::TooOld(WebviewVersion([145, 0, 3800, 46]))
        );
        assert_eq!(
            judge_webview(Ok("145.0.3800.48")),
            WebviewVerdict::Fits(WebviewVersion([145, 0, 3800, 48]))
        );
    }

    #[test]
    fn a_channel_suffix_is_ignored() {
        for answer in ["145.0.3800.47 beta", "145.0.3800.47 dev", "145.0.3800.47 "] {
            assert_eq!(WebviewVersion::parse(answer), Some(WEBVIEW2_FLOOR));
            assert_eq!(
                judge_webview(Ok(answer)),
                WebviewVerdict::Fits(WEBVIEW2_FLOOR)
            );
        }
        assert_eq!(
            judge_webview(Ok("144.0.3800.47 beta")),
            WebviewVerdict::TooOld(WebviewVersion([144, 0, 3800, 47]))
        );
    }

    #[test]
    fn an_empty_answer_is_missing() {
        assert_eq!(WebviewVersion::parse(""), None);
        assert_eq!(judge_webview(Ok("")), WebviewVerdict::Missing);
    }

    #[test]
    fn a_loader_error_is_missing() {
        for detail in ["loader refused", "", "145.0.3800.47"] {
            assert_eq!(judge_webview(Err(detail)), WebviewVerdict::Missing);
        }
    }

    #[test]
    fn three_or_five_parts_are_unknown() {
        for answer in [
            "145.0.3800",
            "145.0.3800.47.1",
            "145.0.3800 beta",
            "145.0.3800.47.1 beta",
        ] {
            assert_eq!(WebviewVersion::parse(answer), None);
            assert_eq!(
                judge_webview(Ok(answer)),
                WebviewVerdict::Unknown(answer.into())
            );
        }
    }

    #[test]
    fn each_part_compares_as_a_number() {
        for (answer, numbers, fits) in [
            ("9.99.9999.999", [9, 99, 9999, 999], false),
            (
                "144.4294967295.4294967295.4294967295",
                [144, u32::MAX, u32::MAX, u32::MAX],
                false,
            ),
            ("146.0.0.0", [146, 0, 0, 0], true),
            ("145.1.0.0", [145, 1, 0, 0], true),
            ("145.0.3799.4294967295", [145, 0, 3799, u32::MAX], false),
            ("145.0.3801.0", [145, 0, 3801, 0], true),
            ("145.0.3800.9", [145, 0, 3800, 9], false),
            ("145.0.3800.100", [145, 0, 3800, 100], true),
            (
                "4294967295.4294967295.4294967295.4294967295",
                [u32::MAX; 4],
                true,
            ),
            ("0.0.0.0", [0; 4], false),
            ("0145.00.03800.047", [145, 0, 3800, 47], true),
        ] {
            let version = WebviewVersion(numbers);
            assert_eq!(WebviewVersion::parse(answer), Some(version), "{answer}");
            let expected = if fits {
                WebviewVerdict::Fits(version)
            } else {
                WebviewVerdict::TooOld(version)
            };
            assert_eq!(judge_webview(Ok(answer)), expected, "{answer}");
        }
        assert!(WebviewVersion([145, 2, u32::MAX, u32::MAX]) < WebviewVersion([145, 10, 0, 0]));
    }

    #[test]
    fn a_part_past_u32_is_unknown() {
        for answer in [
            "4294967296.0.3800.47",
            "145.4294967296.3800.47",
            "145.0.4294967296.47",
            "145.0.3800.4294967296 beta",
        ] {
            assert_eq!(WebviewVersion::parse(answer), None);
            assert_eq!(
                judge_webview(Ok(answer)),
                WebviewVerdict::Unknown(answer.into())
            );
        }
    }

    #[test]
    fn malformed_answers_keep_their_full_text_as_unknown() {
        for answer in [
            " ",
            "unknown runtime ä",
            "145",
            ".0.3800.47",
            "145..3800.47",
            "145.0..47",
            "145.0.3800.",
            "145.0.3800.47.",
            " 145.0.3800.47",
            "+145.0.3800.47",
            "145.+0.3800.47",
            "145.0.+3800.47",
            "145.0.3800.+47",
            "145.0.3800.-1",
            "145.0.3800.4a",
            "145.0.3800.４７",
            "145.0.3800.47beta",
            "145.0.3800.47\tbeta",
            "145.0.3800.47\n",
            "145.0.3800.47\0",
            "bad beta channel",
        ] {
            assert_eq!(WebviewVersion::parse(answer), None, "{answer:?}");
            assert_eq!(
                judge_webview(Ok(answer)),
                WebviewVerdict::Unknown(answer.into()),
                "{answer:?}"
            );
        }
    }

    #[test]
    fn check_window_is_exempt_as_a_headless_mode() {
        for privilege in [
            Privilege::Windows(TokenKind::Full),
            Privilege::Unix { effective_uid: 0 },
        ] {
            assert!(refusal(privilege, StartMode::Window, false).is_some());
            assert_eq!(refusal(privilege, StartMode::Headless, false), None);
        }
    }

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
