use std::io;

use gdl_session::links::link_url;
use windows_sys::Win32::Foundation::{S_FALSE, S_OK};
use windows_sys::Win32::UI::Controls::{
    TASKDIALOG_FLAGS, TDF_ALLOW_DIALOG_CANCELLATION, TDF_ENABLE_HYPERLINKS,
    TDF_EXPANDED_BY_DEFAULT, TDN_BUTTON_CLICKED, TDN_EXPANDO_BUTTON_CLICKED, TDN_HYPERLINK_CLICKED,
};
use windows_sys::core::HRESULT;

use crate::dialog::{DialogChain, DialogStrategy, NativeAnswer, ToolFailure};
use crate::message::NativeMessage;
use crate::platform;

pub const PLAY_BUTTON: i32 = 1001;
pub const COPY_DETAILS_BUTTON: i32 = 1002;
pub const CLOSE_BUTTON: i32 = 1003;

pub(crate) const BUTTON_CLICKED: u32 = TDN_BUTTON_CLICKED.cast_unsigned();
pub(crate) const HYPERLINK_CLICKED: u32 = TDN_HYPERLINK_CLICKED.cast_unsigned();
pub(crate) const EXPANDO_CLICKED: u32 = TDN_EXPANDO_BUTTON_CLICKED.cast_unsigned();
const COPY_DETAILS: usize = COPY_DETAILS_BUTTON.cast_unsigned() as usize;
const COLLAPSED: usize = 0;

const TASK_DIALOG: &str = "taskDialog";
const MESSAGE_BOX: &str = "messageBox";
const PARAGRAPH: &str = "\n\n";
const LINE: &str = "\n";
const CLIPBOARD_LINE: &str = "\r\n";
const NUL: u16 = 0;
const NO_FLAGS: TASKDIALOG_FLAGS = 0;

pub fn chain() -> DialogChain {
    DialogChain::new(vec![
        Box::new(TaskDialogStrategy),
        Box::new(MessageBoxStrategy),
    ])
}

pub struct TaskDialogStrategy;

impl DialogStrategy for TaskDialogStrategy {
    fn name(&self) -> &'static str {
        TASK_DIALOG
    }

    fn show(&mut self, message: &NativeMessage) -> Result<NativeAnswer, ToolFailure> {
        let content = TaskDialogContent::from_message(message);
        let dialog = content.wide().map_err(ToolFailure::Io)?;
        platform::task_dialog(&dialog).map(|button| content.answer(button))
    }
}

pub struct MessageBoxStrategy;

impl DialogStrategy for MessageBoxStrategy {
    fn name(&self) -> &'static str {
        MESSAGE_BOX
    }

    fn show(&mut self, message: &NativeMessage) -> Result<NativeAnswer, ToolFailure> {
        let caption = WideText::new(&message.caption).map_err(ToolFailure::Io)?;
        let text = WideText::new(&message_box_text(message)).map_err(ToolFailure::Io)?;
        platform::message_box(&caption, &text).map_err(ToolFailure::Io)?;
        Ok(NativeAnswer::Close)
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct TaskDialogContent {
    pub caption: String,
    pub instruction: String,
    pub content: String,
    pub details: Option<String>,
    pub control_text: String,
    pub copied: String,
    pub buttons: Vec<(i32, String)>,
    pub default_button: i32,
    pub flags: TASKDIALOG_FLAGS,
    pub play: bool,
}

impl TaskDialogContent {
    pub fn from_message(message: &NativeMessage) -> TaskDialogContent {
        let labels = &message.labels;
        let links: Vec<String> = message
            .links
            .iter()
            .filter(|(id, _)| link_url(id).is_some())
            .map(|(id, label)| format!("<a href=\"{id}\">{label}</a>"))
            .collect();
        let mut content = message.body.clone();
        if !links.is_empty() {
            content.push_str(PARAGRAPH);
            content.push_str(&links.join(LINE));
        }
        let mut buttons = Vec::new();
        if message.play {
            buttons.push((PLAY_BUTTON, labels.play.clone()));
        }
        if message.details.is_some() {
            buttons.push((COPY_DETAILS_BUTTON, labels.copy_details.clone()));
        }
        buttons.push((CLOSE_BUTTON, labels.close.clone()));
        let hyperlinks = if links.is_empty() {
            NO_FLAGS
        } else {
            TDF_ENABLE_HYPERLINKS
        };
        TaskDialogContent {
            caption: message.caption.clone(),
            instruction: message.title.clone(),
            content,
            details: message.details.clone(),
            control_text: labels.technical_details.clone(),
            copied: labels.copied.clone(),
            buttons,
            default_button: CLOSE_BUTTON,
            flags: TDF_ALLOW_DIALOG_CANCELLATION | hyperlinks,
            play: message.play,
        }
    }

    pub fn answer(&self, button: i32) -> NativeAnswer {
        if button == PLAY_BUTTON && self.play {
            NativeAnswer::Play
        } else {
            NativeAnswer::Close
        }
    }

    pub(crate) fn wide(&self) -> io::Result<WideTaskDialog> {
        Ok(WideTaskDialog {
            caption: WideText::new(&self.caption)?,
            instruction: WideText::new(&self.instruction)?,
            content: WideText::new(&self.content)?,
            details: self.details.as_deref().map(WideText::new).transpose()?,
            clipboard: self
                .details
                .as_deref()
                .map(|details| WideText::new(&clipboard_text(details)))
                .transpose()?,
            control_text: WideText::new(&self.control_text)?,
            copied: WideText::new(&self.copied)?,
            buttons: self
                .buttons
                .iter()
                .map(|(id, label)| WideText::new(label).map(|label| (*id, label)))
                .collect::<io::Result<_>>()?,
            default_button: self.default_button,
            flags: self.flags,
        })
    }
}

#[derive(Debug)]
pub(crate) struct WideTaskDialog {
    pub(crate) caption: WideText,
    pub(crate) instruction: WideText,
    pub(crate) content: WideText,
    pub(crate) details: Option<WideText>,
    pub(crate) clipboard: Option<WideText>,
    pub(crate) control_text: WideText,
    pub(crate) copied: WideText,
    pub(crate) buttons: Vec<(i32, WideText)>,
    pub(crate) default_button: i32,
    pub(crate) flags: TASKDIALOG_FLAGS,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub(crate) struct WideText(Vec<u16>);

impl WideText {
    pub(crate) fn new(text: &str) -> io::Result<WideText> {
        let mut units: Vec<u16> = text.encode_utf16().collect();
        if units.contains(&NUL) {
            return Err(io::ErrorKind::InvalidInput.into());
        }
        units.push(NUL);
        Ok(WideText(units))
    }

    pub(crate) fn units(&self) -> &[u16] {
        &self.0
    }

    pub(crate) fn as_ptr(&self) -> *const u16 {
        self.0.as_ptr()
    }
}

pub(crate) fn link_target(href: &[u16]) -> Option<String> {
    String::from_utf16(href).ok().and_then(|id| link_url(&id))
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub(crate) enum Reply {
    Copy,
    Open(String),
    Expanded(bool),
    Proceed,
}

impl Reply {
    pub(crate) fn of(notification: u32, wparam: usize, href: Option<&[u16]>) -> Reply {
        match notification {
            BUTTON_CLICKED if wparam == COPY_DETAILS => Reply::Copy,
            HYPERLINK_CLICKED => href
                .and_then(link_target)
                .map_or(Reply::Proceed, Reply::Open),
            EXPANDO_CLICKED => Reply::Expanded(wparam != COLLAPSED),
            _ => Reply::Proceed,
        }
    }

    pub(crate) fn code(&self) -> HRESULT {
        if *self == Reply::Copy { S_FALSE } else { S_OK }
    }
}

pub(crate) fn answered(shown: HRESULT, button: i32) -> Result<i32, ToolFailure> {
    if shown < 0 {
        Err(ToolFailure::Exited(shown))
    } else {
        Ok(button)
    }
}

pub(crate) fn copied_flags(flags: TASKDIALOG_FLAGS, expanded: bool) -> TASKDIALOG_FLAGS {
    if expanded {
        flags | TDF_EXPANDED_BY_DEFAULT
    } else {
        flags
    }
}

fn clipboard_text(details: &str) -> String {
    details
        .replace(CLIPBOARD_LINE, LINE)
        .replace(LINE, CLIPBOARD_LINE)
}

fn message_box_text(message: &NativeMessage) -> String {
    let mut text = format!("{}{PARAGRAPH}{}", message.title, message.body);
    if let Some(details) = &message.details {
        text.push_str(PARAGRAPH);
        text.push_str(&message.labels.technical_details);
        text.push_str(LINE);
        text.push_str(details);
    }
    text
}

#[cfg(test)]
mod tests {
    use gdl_install::Unsupported;
    use gdl_session::links::LINKS;
    use gdl_session::privilege::Refusal;
    use gdl_session::window_start::{StartRefusal, WebviewVersion};

    use super::*;
    use crate::message::{Labels, MessageBuilder};
    use crate::words::Words;

    const ARM64_MACHINE: u16 = 0xAA64;
    const DETAILS: &str = "version=1.0.0-beta\nrule=elevated";
    const HREF_OPEN: &str = "<a href=\"";
    const HREF_CLOSE: &str = "\">";

    fn refusals() -> [StartRefusal; 6] {
        [
            StartRefusal::Privilege(Refusal::Elevated),
            StartRefusal::Privilege(Refusal::Root),
            StartRefusal::Unsupported(Unsupported {
                native_machine: ARM64_MACHINE,
            }),
            StartRefusal::WebviewMissing {
                detail: "no runtime".into(),
            },
            StartRefusal::WebviewTooOld {
                found: WebviewVersion([100, 0, 0, 0]),
            },
            StartRefusal::WindowFailed {
                detail: "no web view".into(),
            },
        ]
    }

    fn words() -> &'static Words {
        Words::embedded()
    }

    fn webview(refusal: &StartRefusal) -> bool {
        matches!(
            refusal,
            StartRefusal::WebviewMissing { .. } | StartRefusal::WebviewTooOld { .. }
        )
    }

    fn message(play: bool, details: Option<&str>) -> NativeMessage {
        NativeMessage {
            caption: "Caption".into(),
            title: "Title.".into(),
            body: "Body.".into(),
            rule: "webviewMissing",
            values: Vec::new(),
            links: vec![("webview2", "Installer".into())],
            details: details.map(str::to_owned),
            play,
            labels: Labels {
                play: "Play".into(),
                close: "Close".into(),
                copy_details: "Copy details".into(),
                technical_details: "Technical details".into(),
                copied: "Copied.".into(),
            },
        }
    }

    fn hrefs(content: &str) -> Vec<&str> {
        content
            .split(HREF_OPEN)
            .skip(1)
            .filter_map(|rest| rest.split(HREF_CLOSE).next())
            .collect()
    }

    fn wide(text: &str) -> Vec<u16> {
        text.encode_utf16().chain([NUL]).collect()
    }

    #[test]
    fn each_refusal_becomes_its_task_dialog_with_links_only_for_webview2() {
        for refusal in refusals() {
            let message = MessageBuilder::for_refusal(&refusal)
                .details(DETAILS)
                .play(true)
                .build(words());
            let content = TaskDialogContent::from_message(&message);
            assert_eq!(content.caption, words().text("window.title"));
            assert_eq!(content.instruction, message.title);
            assert_eq!(content.details.as_deref(), Some(DETAILS));
            assert_eq!(
                content.control_text,
                words().text("common.technicalDetails")
            );
            assert_eq!(content.copied, words().text("common.copied"));
            assert_eq!(content.default_button, CLOSE_BUTTON);
            if webview(&refusal) {
                assert_eq!(
                    content.content,
                    format!(
                        "{}\n\n<a href=\"webview2\">{}</a>\n<a href=\"webview2Standalone\">{}</a>",
                        message.body,
                        words().text("native.link.webview2"),
                        words().text("native.link.webview2Standalone"),
                    )
                );
                assert_eq!(
                    content.flags,
                    TDF_ALLOW_DIALOG_CANCELLATION | TDF_ENABLE_HYPERLINKS
                );
            } else {
                assert_eq!(content.content, message.body, "{refusal:?}");
                assert_eq!(content.flags, TDF_ALLOW_DIALOG_CANCELLATION);
            }
            for href in hrefs(&content.content) {
                assert!(LINKS.iter().any(|(id, _)| *id == href), "{href}");
            }
        }
    }

    #[test]
    fn the_buttons_are_play_when_offered_then_copy_details_and_close() {
        for refusal in refusals() {
            let message = MessageBuilder::for_refusal(&refusal)
                .details(DETAILS)
                .play(true)
                .build(words());
            let buttons = TaskDialogContent::from_message(&message).buttons;
            let mut expected = Vec::new();
            if !matches!(refusal, StartRefusal::Privilege(_)) {
                expected.push((PLAY_BUTTON, words().text("action.play").to_owned()));
            }
            expected.extend([
                (
                    COPY_DETAILS_BUTTON,
                    words().text("action.copyDetails").to_owned(),
                ),
                (CLOSE_BUTTON, words().text("common.close").to_owned()),
            ]);
            assert_eq!(buttons, expected, "{refusal:?}");
            let without_play = MessageBuilder::for_refusal(&refusal)
                .details(DETAILS)
                .build(words());
            let ids: Vec<_> = TaskDialogContent::from_message(&without_play)
                .buttons
                .iter()
                .map(|(id, _)| *id)
                .collect();
            assert_eq!(ids, [COPY_DETAILS_BUTTON, CLOSE_BUTTON], "{refusal:?}");
        }
    }

    #[test]
    fn without_details_there_is_nothing_to_copy_or_expand() {
        let content = TaskDialogContent::from_message(&message(true, None));
        let ids: Vec<_> = content.buttons.iter().map(|(id, _)| *id).collect();
        assert_eq!(ids, [PLAY_BUTTON, CLOSE_BUTTON]);
        assert_eq!(content.details, None);
        let content = TaskDialogContent::from_message(&message(false, None));
        assert_eq!(content.buttons, [(CLOSE_BUTTON, "Close".to_owned())]);
    }

    #[test]
    fn a_link_outside_the_allowlist_is_never_shown() {
        let message = NativeMessage {
            links: vec![
                ("https://example.com", "Elsewhere".into()),
                ("webview2", "Installer".into()),
                ("", "Nothing".into()),
            ],
            ..message(false, Some(DETAILS))
        };
        let content = TaskDialogContent::from_message(&message);
        assert_eq!(
            content.content,
            "Body.\n\n<a href=\"webview2\">Installer</a>"
        );
        assert_eq!(hrefs(&content.content), ["webview2"]);
        let message = NativeMessage {
            links: vec![("https://example.com", "Elsewhere".into())],
            ..message
        };
        let content = TaskDialogContent::from_message(&message);
        assert_eq!(content.content, "Body.");
        assert_eq!(content.flags, TDF_ALLOW_DIALOG_CANCELLATION);
    }

    #[test]
    fn only_an_offered_play_button_answers_play() {
        let offered = TaskDialogContent::from_message(&message(true, Some(DETAILS)));
        assert_eq!(offered.answer(PLAY_BUTTON), NativeAnswer::Play);
        let refused = TaskDialogContent::from_message(&message(false, Some(DETAILS)));
        assert_eq!(refused.answer(PLAY_BUTTON), NativeAnswer::Close);
        for content in [offered, refused] {
            for button in [COPY_DETAILS_BUTTON, CLOSE_BUTTON, 0, 1, 2, -1, i32::MAX] {
                assert_eq!(content.answer(button), NativeAnswer::Close, "{button}");
            }
        }
    }

    #[test]
    fn an_href_resolves_only_when_the_allowlist_holds_it() {
        for (id, _) in LINKS {
            let units: Vec<u16> = id.encode_utf16().collect();
            assert_eq!(link_target(&units), link_url(id), "{id}");
            assert!(link_target(&units).is_some(), "{id}");
        }
        for refused in [
            "",
            "WEBVIEW2",
            "webview2 ",
            "https://developer.microsoft.com/microsoft-edge/webview2/",
            "file:///C:/Windows/System32/cmd.exe",
            "javascript:alert(1)",
        ] {
            let units: Vec<u16> = refused.encode_utf16().collect();
            assert_eq!(link_target(&units), None, "{refused}");
        }
        assert_eq!(link_target(&[0xD800]), None);
        assert_eq!(link_target(&[u16::from(b'w'), 0xDC00]), None);
    }

    #[test]
    fn wide_text_ends_in_one_nul_and_refuses_an_interior_one() {
        assert_eq!(WideText::new("").unwrap().units(), [NUL]);
        assert_eq!(
            WideText::new("Play").unwrap().units(),
            [0x50, 0x6C, 0x61, 0x79, NUL]
        );
        assert_eq!(
            WideText::new("\u{1F3AE}").unwrap().units(),
            [0xD83C, 0xDFAE, NUL]
        );
        let text = WideText::new("Close").unwrap();
        assert_eq!(text.as_ptr(), text.units().as_ptr());
        for interior in ["a\0b", "\0", "end\0"] {
            assert_eq!(
                WideText::new(interior).unwrap_err().kind(),
                io::ErrorKind::InvalidInput,
                "{interior:?}"
            );
        }
    }

    #[test]
    fn the_wide_dialog_holds_every_text_and_a_nul_anywhere_refuses_it() {
        let content = TaskDialogContent::from_message(&message(true, Some(DETAILS)));
        let dialog = content.wide().unwrap();
        assert_eq!(dialog.caption.units(), wide("Caption"));
        assert_eq!(dialog.instruction.units(), wide("Title."));
        assert_eq!(dialog.content.units(), wide(&content.content));
        assert_eq!(dialog.details.as_ref().unwrap().units(), wide(DETAILS));
        assert_eq!(dialog.control_text.units(), wide("Technical details"));
        assert_eq!(dialog.copied.units(), wide("Copied."));
        let buttons: Vec<_> = dialog
            .buttons
            .iter()
            .map(|(id, label)| (*id, label.units().to_vec()))
            .collect();
        assert_eq!(
            buttons,
            [
                (PLAY_BUTTON, wide("Play")),
                (COPY_DETAILS_BUTTON, wide("Copy details")),
                (CLOSE_BUTTON, wide("Close")),
            ]
        );
        assert_eq!(dialog.default_button, CLOSE_BUTTON);
        assert_eq!(dialog.flags, content.flags);
        assert!(
            TaskDialogContent::from_message(&message(false, None))
                .wide()
                .unwrap()
                .details
                .is_none()
        );
        for broken in [
            TaskDialogContent {
                details: Some("panicked at\0".into()),
                ..content.clone()
            },
            TaskDialogContent {
                caption: "\0".into(),
                ..content.clone()
            },
            TaskDialogContent {
                buttons: vec![(CLOSE_BUTTON, "Clo\0se".into())],
                ..content.clone()
            },
        ] {
            assert_eq!(
                broken.wide().unwrap_err().kind(),
                io::ErrorKind::InvalidInput
            );
        }
    }

    #[test]
    fn the_clipboard_takes_the_details_with_cr_lf_line_ends() {
        let content = TaskDialogContent {
            details: Some("a\nb\r\nc".into()),
            ..TaskDialogContent::from_message(&message(false, Some(DETAILS)))
        };
        let dialog = content.wide().unwrap();
        assert_eq!(dialog.clipboard.unwrap().units(), wide("a\r\nb\r\nc"));
        assert_eq!(dialog.details.unwrap().units(), wide("a\nb\r\nc"));
        let without = TaskDialogContent::from_message(&message(false, None));
        assert!(without.wide().unwrap().clipboard.is_none());
    }

    #[test]
    fn only_copy_details_keeps_the_dialog_open() {
        for button in [PLAY_BUTTON, CLOSE_BUTTON, 2, 0, -1, i32::MAX] {
            let wparam = button.cast_unsigned() as usize;
            let reply = Reply::of(BUTTON_CLICKED, wparam, None);
            assert_eq!(reply, Reply::Proceed, "{button}");
            assert_eq!(reply.code(), S_OK, "{button}");
        }
        let copy = Reply::of(BUTTON_CLICKED, COPY_DETAILS, None);
        assert_eq!(copy, Reply::Copy);
        assert_eq!(copy.code(), S_FALSE);
    }

    #[test]
    fn a_link_opens_only_its_allowlisted_page_and_the_expander_is_followed() {
        for (id, _) in LINKS {
            let href: Vec<u16> = id.encode_utf16().collect();
            let reply = Reply::of(HYPERLINK_CLICKED, 0, Some(&href));
            assert_eq!(reply, Reply::Open(link_url(id).unwrap()), "{id}");
            assert_eq!(reply.code(), S_OK);
        }
        let unknown: Vec<u16> = "https://example.com".encode_utf16().collect();
        for href in [Some(&unknown[..]), None] {
            assert_eq!(Reply::of(HYPERLINK_CLICKED, 0, href), Reply::Proceed);
        }
        assert_eq!(Reply::of(EXPANDO_CLICKED, 1, None), Reply::Expanded(true));
        assert_eq!(Reply::of(EXPANDO_CLICKED, 0, None), Reply::Expanded(false));
        for notification in [0, 1, 3, 7, u32::MAX] {
            let reply = Reply::of(notification, COPY_DETAILS, None);
            assert_eq!(reply, Reply::Proceed, "{notification}");
            assert_eq!(reply.code(), S_OK);
        }
    }

    #[test]
    fn a_failed_task_dialog_falls_to_the_message_box_and_a_shown_one_gives_its_button() {
        for failed in [-1, i32::MIN, 0x8007_0057_u32.cast_signed()] {
            assert!(
                matches!(answered(failed, PLAY_BUTTON), Err(ToolFailure::Exited(code)) if code == failed),
                "{failed}"
            );
        }
        for button in [PLAY_BUTTON, COPY_DETAILS_BUTTON, CLOSE_BUTTON, 2] {
            assert!(matches!(answered(0, button), Ok(found) if found == button));
            assert!(matches!(answered(1, button), Ok(found) if found == button));
        }
    }

    #[test]
    fn the_copied_page_stays_expanded_only_when_the_details_were_open() {
        let flags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_ENABLE_HYPERLINKS;
        assert_eq!(copied_flags(flags, false), flags);
        assert_eq!(copied_flags(flags, true), flags | TDF_EXPANDED_BY_DEFAULT);
    }

    #[test]
    fn the_message_box_text_is_title_body_and_the_details_under_their_heading() {
        assert_eq!(
            message_box_text(&message(true, Some(DETAILS))),
            format!("Title.\n\nBody.\n\nTechnical details\n{DETAILS}")
        );
        assert_eq!(message_box_text(&message(true, None)), "Title.\n\nBody.");
    }

    #[test]
    fn the_chain_is_the_task_dialog_then_the_message_box() {
        assert_eq!(chain().names(), ["taskDialog", "messageBox"]);
        assert_eq!(TaskDialogStrategy.name(), "taskDialog");
        assert_eq!(MessageBoxStrategy.name(), "messageBox");
    }
}
