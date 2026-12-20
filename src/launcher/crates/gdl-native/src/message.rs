use gdl_session::codes;
use gdl_session::privilege::Refusal;
use gdl_session::window_start::StartRefusal;

use crate::words::{Words, fill};

const ERROR_FAMILY: &str = "error";
const ENTRY_FAMILY: &str = "native.entry";
const LINK_FAMILY: &str = "native.link";
const TITLE: &str = "title";
const BODY: &str = "body";
const ANY_DISTRIBUTION: &str = "anyDistribution";
const CAPTION_KEY: &str = "window.title";
const PLAY_KEY: &str = "action.play";
const CLOSE_KEY: &str = "common.close";
const COPY_DETAILS_KEY: &str = "action.copyDetails";
const TECHNICAL_DETAILS_KEY: &str = "common.technicalDetails";
const COPIED_KEY: &str = "common.copied";
const PANIC_CODE: &str = "internal";
const PANIC_RULE: &str = "panicked";
const WEBVIEW_LINKS: [&str; 2] = ["webview2", "webview2Standalone"];
const PACKAGE: &str = "package";
const LIBRARY: &str = "library";
const MINIMUM: &str = "minimum";

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum EntryReason {
    Root,
    NoDisplay,
    WebkitMissing { package: Option<String> },
    WebkitTooOld { package: Option<String> },
    LibraryMissing { library: String },
    LibraryTooOld { library: String },
    SystemTooOld { minimum: String },
    NoRunnablePlace,
    NoSpace,
    WindowFailed { rule: &'static str },
}

impl EntryReason {
    pub fn rule(&self) -> &'static str {
        match self {
            EntryReason::Root => StartRefusal::Privilege(Refusal::Root).rule(),
            EntryReason::NoDisplay => "noDisplay",
            EntryReason::WebkitMissing { .. } => "webkitMissing",
            EntryReason::WebkitTooOld { .. } => "webkitTooOld",
            EntryReason::LibraryMissing { .. } => "libraryMissing",
            EntryReason::LibraryTooOld { .. } => "libraryTooOld",
            EntryReason::SystemTooOld { .. } => "systemTooOld",
            EntryReason::NoRunnablePlace => "noRunnablePlace",
            EntryReason::NoSpace => "noSpace",
            EntryReason::WindowFailed { rule } => rule,
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Labels {
    pub play: String,
    pub close: String,
    pub copy_details: String,
    pub technical_details: String,
    pub copied: String,
}

impl Labels {
    pub fn from_words(words: &Words) -> Labels {
        Labels {
            play: words.text(PLAY_KEY).to_owned(),
            close: words.text(CLOSE_KEY).to_owned(),
            copy_details: words.text(COPY_DETAILS_KEY).to_owned(),
            technical_details: words.text(TECHNICAL_DETAILS_KEY).to_owned(),
            copied: words.text(COPIED_KEY).to_owned(),
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct NativeMessage {
    pub caption: String,
    pub title: String,
    pub body: String,
    pub rule: &'static str,
    pub values: Vec<(&'static str, String)>,
    pub links: Vec<(&'static str, String)>,
    pub details: Option<String>,
    pub play: bool,
    pub labels: Labels,
}

#[derive(Clone, Debug)]
pub struct MessageBuilder {
    title_key: String,
    body_key: String,
    rule: &'static str,
    values: Vec<(&'static str, String)>,
    links: &'static [&'static str],
    details: Option<String>,
    play: bool,
    may_offer_play: bool,
}

impl MessageBuilder {
    pub fn for_refusal(refusal: &StartRefusal) -> MessageBuilder {
        let links: &'static [&'static str] = match refusal {
            StartRefusal::WebviewMissing { .. } | StartRefusal::WebviewTooOld { .. } => {
                &WEBVIEW_LINKS
            }
            _ => &[],
        };
        MessageBuilder {
            links,
            may_offer_play: !matches!(refusal, StartRefusal::Privilege(_)),
            ..MessageBuilder::worded(
                &family(ERROR_FAMILY, codes::start_refusal(refusal)),
                refusal.rule(),
            )
        }
    }

    pub fn for_entry(reason: &EntryReason) -> MessageBuilder {
        let rule = reason.rule();
        let entry = family(ENTRY_FAMILY, rule);
        match reason {
            EntryReason::Root => MessageBuilder {
                may_offer_play: false,
                ..MessageBuilder::worded(&family(ERROR_FAMILY, codes::refusal(Refusal::Root)), rule)
            },
            EntryReason::WindowFailed { .. } => MessageBuilder::worded(
                &family(
                    ERROR_FAMILY,
                    codes::start_refusal(&StartRefusal::WindowFailed {
                        detail: Box::default(),
                    }),
                ),
                rule,
            ),
            EntryReason::WebkitMissing { package } | EntryReason::WebkitTooOld { package } => {
                match package {
                    Some(package) => {
                        MessageBuilder::worded(&entry, rule).value(PACKAGE, package.clone())
                    }
                    None => MessageBuilder {
                        body_key: family(&family(&entry, ANY_DISTRIBUTION), BODY),
                        ..MessageBuilder::worded(&entry, rule)
                    },
                }
            }
            EntryReason::LibraryMissing { library } | EntryReason::LibraryTooOld { library } => {
                MessageBuilder::worded(&entry, rule).value(LIBRARY, library.clone())
            }
            EntryReason::SystemTooOld { minimum } => {
                MessageBuilder::worded(&entry, rule).value(MINIMUM, minimum.clone())
            }
            EntryReason::NoDisplay | EntryReason::NoRunnablePlace | EntryReason::NoSpace => {
                MessageBuilder::worded(&entry, rule)
            }
        }
    }

    pub fn for_panic() -> MessageBuilder {
        MessageBuilder::worded(&family(ERROR_FAMILY, PANIC_CODE), PANIC_RULE)
    }

    pub fn details(self, text: impl Into<String>) -> MessageBuilder {
        MessageBuilder {
            details: Some(text.into()),
            ..self
        }
    }

    pub fn play(self, offered: bool) -> MessageBuilder {
        MessageBuilder {
            play: offered,
            ..self
        }
    }

    pub fn build(self, words: &Words) -> NativeMessage {
        let text = |key: &str| fill(words.text(key), &self.values);
        NativeMessage {
            caption: words.text(CAPTION_KEY).to_owned(),
            title: text(&self.title_key),
            body: text(&self.body_key),
            rule: self.rule,
            links: self
                .links
                .iter()
                .map(|id| (*id, words.text(&family(LINK_FAMILY, id)).to_owned()))
                .collect(),
            details: self.details,
            play: self.play && self.may_offer_play,
            labels: Labels::from_words(words),
            values: self.values,
        }
    }

    fn worded(prefix: &str, rule: &'static str) -> MessageBuilder {
        MessageBuilder {
            title_key: family(prefix, TITLE),
            body_key: family(prefix, BODY),
            rule,
            values: Vec::new(),
            links: &[],
            details: None,
            play: false,
            may_offer_play: true,
        }
    }

    fn value(mut self, name: &'static str, value: String) -> MessageBuilder {
        self.values.push((name, value));
        self
    }
}

fn family(prefix: &str, member: &str) -> String {
    format!("{prefix}.{member}")
}

#[cfg(test)]
mod tests {
    use gdl_install::Unsupported;
    use gdl_session::codes::{CODES, Report, session};
    use gdl_session::error::SessionError;
    use gdl_session::links::{LINKS, link_url};
    use gdl_session::window_start::WebviewVersion;

    use super::*;
    use crate::words::NATIVE_KEYS;

    const ARM64_MACHINE: u16 = 0xAA64;
    const DEBIAN_PACKAGE: &str = "libwebkit2gtk-4.1-0";

    fn refusals() -> [(StartRefusal, &'static str); 6] {
        [
            (
                StartRefusal::Privilege(Refusal::Elevated),
                "error.elevated.refused",
            ),
            (StartRefusal::Privilege(Refusal::Root), "error.root.refused"),
            (
                StartRefusal::Unsupported(Unsupported {
                    native_machine: ARM64_MACHINE,
                }),
                "error.system.unsupported",
            ),
            (
                StartRefusal::WebviewMissing {
                    detail: "no runtime".into(),
                },
                "error.webview.missing",
            ),
            (
                StartRefusal::WebviewTooOld {
                    found: WebviewVersion([100, 0, 0, 0]),
                },
                "error.webview.tooOld",
            ),
            (
                StartRefusal::WindowFailed {
                    detail: "no web view".into(),
                },
                "error.window.failedToStart",
            ),
        ]
    }

    fn reasons() -> Vec<(EntryReason, &'static str, &'static str)> {
        vec![
            (
                EntryReason::Root,
                "error.root.refused.title",
                "error.root.refused.body",
            ),
            (
                EntryReason::NoDisplay,
                "native.entry.noDisplay.title",
                "native.entry.noDisplay.body",
            ),
            (
                EntryReason::WebkitMissing {
                    package: Some(DEBIAN_PACKAGE.into()),
                },
                "native.entry.webkitMissing.title",
                "native.entry.webkitMissing.body",
            ),
            (
                EntryReason::WebkitMissing { package: None },
                "native.entry.webkitMissing.title",
                "native.entry.webkitMissing.anyDistribution.body",
            ),
            (
                EntryReason::WebkitTooOld {
                    package: Some(DEBIAN_PACKAGE.into()),
                },
                "native.entry.webkitTooOld.title",
                "native.entry.webkitTooOld.body",
            ),
            (
                EntryReason::WebkitTooOld { package: None },
                "native.entry.webkitTooOld.title",
                "native.entry.webkitTooOld.anyDistribution.body",
            ),
            (
                EntryReason::LibraryMissing {
                    library: "libgtk-3.so.0".into(),
                },
                "native.entry.libraryMissing.title",
                "native.entry.libraryMissing.body",
            ),
            (
                EntryReason::LibraryTooOld {
                    library: "libdbus-1.so.3".into(),
                },
                "native.entry.libraryTooOld.title",
                "native.entry.libraryTooOld.body",
            ),
            (
                EntryReason::SystemTooOld {
                    minimum: "2.41".into(),
                },
                "native.entry.systemTooOld.title",
                "native.entry.systemTooOld.body",
            ),
            (
                EntryReason::NoRunnablePlace,
                "native.entry.noRunnablePlace.title",
                "native.entry.noRunnablePlace.body",
            ),
            (
                EntryReason::NoSpace,
                "native.entry.noSpace.title",
                "native.entry.noSpace.body",
            ),
            (
                EntryReason::WindowFailed {
                    rule: "probeTimedOut",
                },
                "error.window.failedToStart.title",
                "error.window.failedToStart.body",
            ),
        ]
    }

    fn words() -> &'static Words {
        Words::embedded()
    }

    #[test]
    fn each_refusal_reads_its_code_words_and_rule_and_only_webview2_links() {
        for (refusal, prefix) in refusals() {
            let builder = MessageBuilder::for_refusal(&refusal);
            assert_eq!(builder.title_key, format!("{prefix}.title"));
            assert_eq!(builder.body_key, format!("{prefix}.body"));
            let message = builder.build(words());
            assert_eq!(message.caption, words().text("window.title"));
            assert_eq!(message.title, words().text(&format!("{prefix}.title")));
            assert_eq!(message.body, words().text(&format!("{prefix}.body")));
            assert_eq!(message.rule, refusal.rule());
            assert!(message.values.is_empty());
            assert_eq!(message.details, None);
            let webview = matches!(
                refusal,
                StartRefusal::WebviewMissing { .. } | StartRefusal::WebviewTooOld { .. }
            );
            if webview {
                assert_eq!(
                    message.links,
                    vec![
                        ("webview2", words().text("native.link.webview2").to_owned()),
                        (
                            "webview2Standalone",
                            words().text("native.link.webview2Standalone").to_owned()
                        ),
                    ]
                );
            } else {
                assert!(message.links.is_empty(), "{prefix}");
            }
        }
    }

    #[test]
    fn every_link_is_an_allowed_id_with_its_own_label() {
        for id in WEBVIEW_LINKS {
            assert!(LINKS.iter().any(|(allowed, _)| *allowed == id), "{id}");
            assert!(link_url(id).is_some(), "{id}");
            let key = family(LINK_FAMILY, id);
            assert!(NATIVE_KEYS.contains(&key.as_str()), "{key}");
            assert_ne!(words().text(&key), key);
        }
    }

    #[test]
    fn each_entry_reason_reads_its_words_in_both_package_forms() {
        for (reason, title, body) in reasons() {
            let builder = MessageBuilder::for_entry(&reason);
            assert_eq!(builder.title_key, title, "{reason:?}");
            assert_eq!(builder.body_key, body, "{reason:?}");
            let message = builder.build(words());
            assert_eq!(message.rule, reason.rule());
            assert_eq!(message.title, fill(words().text(title), &message.values));
            assert_eq!(message.body, fill(words().text(body), &message.values));
            assert!(message.links.is_empty());
        }
    }

    #[test]
    fn entry_rules_name_the_reason_or_its_window_failure() {
        let rules: Vec<_> = reasons()
            .into_iter()
            .map(|(reason, _, _)| reason.rule())
            .collect();
        assert_eq!(
            rules,
            [
                "root",
                "noDisplay",
                "webkitMissing",
                "webkitMissing",
                "webkitTooOld",
                "webkitTooOld",
                "libraryMissing",
                "libraryTooOld",
                "systemTooOld",
                "noRunnablePlace",
                "noSpace",
                "probeTimedOut",
            ]
        );
        for rule in [
            "probeTimedOut",
            "windowDamaged",
            "execFailed",
            "launcherUnreadable",
            "unknownLoader",
            "launcherFd",
        ] {
            assert_eq!(EntryReason::WindowFailed { rule }.rule(), rule);
        }
    }

    #[test]
    fn the_values_fill_their_placeholders_and_none_is_left_open() {
        for (reason, title, body) in reasons() {
            let message = MessageBuilder::for_entry(&reason).build(words());
            for (name, value) in &message.values {
                let placeholder = format!("{{{name}}}");
                assert!(
                    words().text(title).contains(&placeholder)
                        || words().text(body).contains(&placeholder),
                    "{reason:?} {name}"
                );
                assert!(message.body.contains(value.as_str()), "{reason:?}");
            }
            for text in [&message.title, &message.body] {
                assert!(!text.contains(['{', '}']), "{reason:?}: {text}");
            }
        }
        let package = MessageBuilder::for_entry(&EntryReason::WebkitMissing {
            package: Some(DEBIAN_PACKAGE.into()),
        })
        .build(words());
        assert_eq!(package.values, vec![("package", DEBIAN_PACKAGE.to_owned())]);
        assert!(package.body.contains(DEBIAN_PACKAGE));
        let any =
            MessageBuilder::for_entry(&EntryReason::WebkitMissing { package: None }).build(words());
        assert!(any.values.is_empty());
    }

    #[test]
    fn the_panic_reads_the_internal_words_with_rule_panicked() {
        assert!(CODES.contains(&PANIC_CODE));
        assert_eq!(
            session(&SessionError::Panicked {
                detail: Box::default()
            }),
            Report::Error(PANIC_CODE)
        );
        let message = MessageBuilder::for_panic()
            .details("thread 'main' panicked")
            .build(words());
        assert_eq!(message.title, words().text("error.internal.title"));
        assert_eq!(message.body, words().text("error.internal.body"));
        assert_eq!(message.rule, "panicked");
        assert_eq!(message.details.as_deref(), Some("thread 'main' panicked"));
        assert!(!message.play);
    }

    #[test]
    fn play_is_offered_only_when_asked_and_never_for_a_privilege_refusal() {
        for (refusal, _) in refusals() {
            let privilege = matches!(refusal, StartRefusal::Privilege(_));
            assert!(!MessageBuilder::for_refusal(&refusal).build(words()).play);
            assert_eq!(
                MessageBuilder::for_refusal(&refusal)
                    .play(true)
                    .build(words())
                    .play,
                !privilege
            );
        }
        for (reason, _, _) in reasons() {
            assert_eq!(
                MessageBuilder::for_entry(&reason)
                    .play(true)
                    .build(words())
                    .play,
                reason != EntryReason::Root
            );
            assert!(
                !MessageBuilder::for_entry(&reason)
                    .play(true)
                    .play(false)
                    .build(words())
                    .play
            );
        }
        assert!(MessageBuilder::for_panic().play(true).build(words()).play);
    }

    #[test]
    fn the_labels_are_the_approved_buttons() {
        let labels = Labels::from_words(words());
        assert_eq!(labels.play, words().text("action.play"));
        assert_eq!(labels.close, words().text("common.close"));
        assert_eq!(labels.copy_details, words().text("action.copyDetails"));
        assert_eq!(
            labels.technical_details,
            words().text("common.technicalDetails")
        );
        assert_eq!(labels.copied, words().text("common.copied"));
    }

    #[test]
    fn every_key_a_builder_reads_is_a_native_key() {
        let mut builders: Vec<MessageBuilder> = refusals()
            .iter()
            .map(|(refusal, _)| MessageBuilder::for_refusal(refusal))
            .collect();
        builders.extend(
            reasons()
                .iter()
                .map(|(reason, _, _)| MessageBuilder::for_entry(reason)),
        );
        builders.push(MessageBuilder::for_panic());
        for builder in builders {
            for key in [&builder.title_key, &builder.body_key] {
                assert!(NATIVE_KEYS.contains(&key.as_str()), "{key}");
            }
        }
        for key in [
            CAPTION_KEY,
            PLAY_KEY,
            CLOSE_KEY,
            COPY_DETAILS_KEY,
            TECHNICAL_DETAILS_KEY,
            COPIED_KEY,
        ] {
            assert!(NATIVE_KEYS.contains(&key), "{key}");
        }
    }

    #[test]
    fn details_are_kept_as_given() {
        let message = MessageBuilder::for_entry(&EntryReason::NoRunnablePlace)
            .details("rule=noRunnablePlace\nplace=/tmp")
            .build(words());
        assert_eq!(
            message.details.as_deref(),
            Some("rule=noRunnablePlace\nplace=/tmp")
        );
    }
}
