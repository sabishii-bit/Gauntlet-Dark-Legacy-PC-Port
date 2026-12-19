use std::io::{self, Write};

use crate::message::NativeMessage;

const PREFIX: &str = "gdl-launcher:";
const NO_TOOL: &str = "none";
const TERMINAL: &str = "terminal";
const RULE: &str = "rule";
const DIALOG: &str = "dialog";
const FAILED: &str = "failed";
const MISSING: &str = "missing";
const SIGNAL: &str = "signal";
const IO: &str = "io";
const FAILURE_SEPARATOR: &str = ",";

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum NativeAnswer {
    Play,
    Close,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Presentation {
    Shown,
    Quiet,
}

#[derive(Debug)]
pub enum ToolFailure {
    Missing,
    Exited(i32),
    Signalled(i32),
    Io(io::Error),
}

impl ToolFailure {
    pub fn code(&self) -> String {
        match self {
            ToolFailure::Missing => MISSING.to_owned(),
            ToolFailure::Exited(code) => code.to_string(),
            ToolFailure::Signalled(signal) => format!("{SIGNAL}:{signal}"),
            ToolFailure::Io(error) => format!("{IO}:{:?}", error.kind()),
        }
    }
}

pub trait DialogStrategy {
    fn name(&self) -> &'static str;
    fn show(&mut self, message: &NativeMessage) -> Result<NativeAnswer, ToolFailure>;
}

#[derive(Debug, Default)]
pub struct ChainOutcome {
    pub answered: Option<(&'static str, NativeAnswer)>,
    pub failed: Vec<(&'static str, ToolFailure)>,
}

#[derive(Default)]
pub struct DialogChain {
    strategies: Vec<Box<dyn DialogStrategy>>,
}

impl DialogChain {
    pub fn new(strategies: Vec<Box<dyn DialogStrategy>>) -> DialogChain {
        DialogChain { strategies }
    }

    pub fn names(&self) -> Vec<&'static str> {
        self.strategies
            .iter()
            .map(|strategy| strategy.name())
            .collect()
    }

    pub fn run(&mut self, message: &NativeMessage) -> ChainOutcome {
        let mut failed = Vec::new();
        for strategy in &mut self.strategies {
            match strategy.show(message) {
                Ok(answer) => {
                    return ChainOutcome {
                        answered: Some((strategy.name(), answer)),
                        failed,
                    };
                }
                Err(failure) => failed.push((strategy.name(), failure)),
            }
        }
        ChainOutcome {
            answered: None,
            failed,
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Shown {
    pub answer: NativeAnswer,
    pub tool: &'static str,
    pub failed: Vec<(&'static str, String)>,
}

pub struct TerminalStrategy {
    sink: Box<dyn FnMut(&str)>,
}

impl TerminalStrategy {
    pub fn stderr() -> TerminalStrategy {
        TerminalStrategy::with_sink(|line| {
            let _ = writeln!(io::stderr().lock(), "{line}");
        })
    }

    pub fn with_sink(sink: impl FnMut(&str) + 'static) -> TerminalStrategy {
        TerminalStrategy {
            sink: Box::new(sink),
        }
    }

    pub fn block(message: &NativeMessage) -> Vec<String> {
        let bare_rule = format!("{RULE}={}", message.rule);
        let mut rule = format!("{PREFIX} {bare_rule}");
        for (name, value) in &message.values {
            rule.push_str(&format!(" {name}={value}"));
        }
        let mut lines = vec![format!("{PREFIX} {} {}", message.title, message.body), rule];
        if let Some(details) = &message.details {
            lines.extend(
                details
                    .lines()
                    .filter(|line| *line != bare_rule)
                    .map(prefixed),
            );
        }
        lines
    }

    pub fn dialog_line(shown: &Shown) -> String {
        let mut line = format!("{PREFIX} {DIALOG}={}", shown.tool);
        if !shown.failed.is_empty() {
            let failed: Vec<String> = shown
                .failed
                .iter()
                .map(|(tool, code)| format!("{tool}:{code}"))
                .collect();
            line.push_str(&format!(" {FAILED}={}", failed.join(FAILURE_SEPARATOR)));
        }
        line
    }

    fn write(&mut self, line: &str) {
        (self.sink)(line);
    }
}

impl DialogStrategy for TerminalStrategy {
    fn name(&self) -> &'static str {
        TERMINAL
    }

    fn show(&mut self, message: &NativeMessage) -> Result<NativeAnswer, ToolFailure> {
        for line in TerminalStrategy::block(message) {
            self.write(&line);
        }
        Ok(NativeAnswer::Close)
    }
}

pub fn show(message: &NativeMessage, presentation: Presentation, display: bool) -> Shown {
    show_with(message, presentation, display, &mut platform_chain())
}

pub fn show_in(
    message: &NativeMessage,
    presentation: Presentation,
    display: bool,
    environment: &[(std::ffi::OsString, std::ffi::OsString)],
    folder: Option<&std::path::Path>,
) -> Shown {
    show_with(
        message,
        presentation,
        display,
        &mut platform_chain_in(environment, folder),
    )
}

pub fn show_with(
    message: &NativeMessage,
    presentation: Presentation,
    display: bool,
    chain: &mut DialogChain,
) -> Shown {
    present(
        message,
        presentation,
        display,
        chain,
        &mut TerminalStrategy::stderr(),
    )
}

fn present(
    message: &NativeMessage,
    presentation: Presentation,
    display: bool,
    chain: &mut DialogChain,
    terminal: &mut TerminalStrategy,
) -> Shown {
    let _ = terminal.show(message);
    let outcome = if presentation == Presentation::Shown && dialogs_can_show(display) {
        chain.run(message)
    } else {
        ChainOutcome::default()
    };
    let shown = Shown {
        answer: match outcome.answered {
            Some((_, NativeAnswer::Play)) if message.play => NativeAnswer::Play,
            _ => NativeAnswer::Close,
        },
        tool: outcome.answered.map_or(NO_TOOL, |(tool, _)| tool),
        failed: outcome
            .failed
            .iter()
            .map(|(tool, failure)| (*tool, failure.code()))
            .collect(),
    };
    terminal.write(&TerminalStrategy::dialog_line(&shown));
    shown
}

fn dialogs_can_show(display: bool) -> bool {
    cfg!(not(unix)) || display
}

fn prefixed(line: &str) -> String {
    if line.is_empty() {
        PREFIX.to_owned()
    } else {
        format!("{PREFIX} {line}")
    }
}

#[cfg(unix)]
fn platform_chain() -> DialogChain {
    crate::linux_dialogs::chain(&std::env::vars_os().collect::<Vec<_>>())
}

#[cfg(windows)]
fn platform_chain() -> DialogChain {
    crate::windows_dialogs::chain()
}

#[cfg(unix)]
fn platform_chain_in(
    environment: &[(std::ffi::OsString, std::ffi::OsString)],
    folder: Option<&std::path::Path>,
) -> DialogChain {
    crate::linux_dialogs::chain_in(
        environment,
        Some(environment.to_vec()),
        folder.map(std::path::Path::to_path_buf),
    )
}

#[cfg(windows)]
fn platform_chain_in(
    _: &[(std::ffi::OsString, std::ffi::OsString)],
    _: Option<&std::path::Path>,
) -> DialogChain {
    platform_chain()
}

#[cfg(test)]
mod tests {
    use std::cell::{Cell, RefCell};
    use std::rc::Rc;

    use super::*;
    use crate::message::Labels;

    #[derive(Clone, Copy)]
    enum Script {
        Answer(NativeAnswer),
        Exit(i32),
        Signal(i32),
        Missing,
    }

    struct ScriptedStrategy {
        name: &'static str,
        script: Script,
        calls: Rc<Cell<usize>>,
        log: Rc<RefCell<Vec<String>>>,
    }

    impl DialogStrategy for ScriptedStrategy {
        fn name(&self) -> &'static str {
            self.name
        }

        fn show(&mut self, _: &NativeMessage) -> Result<NativeAnswer, ToolFailure> {
            self.calls.set(self.calls.get() + 1);
            self.log.borrow_mut().push(ran(self.name));
            match self.script {
                Script::Answer(answer) => Ok(answer),
                Script::Exit(code) => Err(ToolFailure::Exited(code)),
                Script::Signal(signal) => Err(ToolFailure::Signalled(signal)),
                Script::Missing => Err(ToolFailure::Missing),
            }
        }
    }

    fn ran(name: &str) -> String {
        format!("ran {name}")
    }

    fn scripted(
        scripts: &[(&'static str, Script)],
        log: &Rc<RefCell<Vec<String>>>,
    ) -> (DialogChain, Rc<Cell<usize>>) {
        let calls = Rc::new(Cell::new(0));
        let strategies = scripts
            .iter()
            .map(|&(name, script)| {
                Box::new(ScriptedStrategy {
                    name,
                    script,
                    calls: Rc::clone(&calls),
                    log: Rc::clone(log),
                }) as Box<dyn DialogStrategy>
            })
            .collect();
        (DialogChain::new(strategies), calls)
    }

    fn in_order(message: &NativeMessage, tools: &[&str], dialog: &str) -> Vec<String> {
        let mut lines = TerminalStrategy::block(message);
        lines.extend(tools.iter().map(|tool| ran(tool)));
        lines.push(dialog.to_owned());
        lines
    }

    fn message(play: bool) -> NativeMessage {
        NativeMessage {
            caption: "Caption".into(),
            title: "Title.".into(),
            body: "Body.".into(),
            rule: "webkitMissing",
            values: vec![("package", "libwebkit2gtk-4.1-0".into())],
            links: Vec::new(),
            details: Some("rule=webkitMissing\n\nmissing=libwebkit2gtk-4.1.so.0".into()),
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

    fn capture() -> (TerminalStrategy, Rc<RefCell<Vec<String>>>) {
        let lines = Rc::new(RefCell::new(Vec::new()));
        let sink = Rc::clone(&lines);
        (
            TerminalStrategy::with_sink(move |line| sink.borrow_mut().push(line.to_owned())),
            lines,
        )
    }

    fn present_scripted(
        message: &NativeMessage,
        presentation: Presentation,
        display: bool,
        scripts: &[(&'static str, Script)],
    ) -> (Shown, usize, Vec<String>) {
        let (mut terminal, lines) = capture();
        let (mut chain, calls) = scripted(scripts, &lines);
        let shown = present(message, presentation, display, &mut chain, &mut terminal);
        let lines = lines.borrow().clone();
        (shown, calls.get(), lines)
    }

    #[test]
    fn the_terminal_block_has_its_exact_lines() {
        assert_eq!(
            TerminalStrategy::block(&message(false)),
            [
                "gdl-launcher: Title. Body.",
                "gdl-launcher: rule=webkitMissing package=libwebkit2gtk-4.1-0",
                "gdl-launcher:",
                "gdl-launcher: missing=libwebkit2gtk-4.1.so.0",
            ]
        );
        let other_rule = NativeMessage {
            details: Some("rule=webkitMissingX\nrule=libraryMissing".into()),
            ..message(false)
        };
        assert_eq!(
            TerminalStrategy::block(&other_rule)[2..],
            [
                "gdl-launcher: rule=webkitMissingX",
                "gdl-launcher: rule=libraryMissing"
            ]
        );
        let bare = NativeMessage {
            values: Vec::new(),
            details: None,
            rule: "noDisplay",
            ..message(false)
        };
        assert_eq!(
            TerminalStrategy::block(&bare),
            ["gdl-launcher: Title. Body.", "gdl-launcher: rule=noDisplay"]
        );
    }

    #[test]
    fn a_failing_first_tool_falls_through_to_the_second() {
        let (shown, calls, lines) = present_scripted(
            &message(false),
            Presentation::Shown,
            true,
            &[
                ("zenity", Script::Exit(255)),
                ("kdialog", Script::Answer(NativeAnswer::Close)),
                ("xmessage", Script::Answer(NativeAnswer::Close)),
            ],
        );
        assert_eq!(
            shown,
            Shown {
                answer: NativeAnswer::Close,
                tool: "kdialog",
                failed: vec![("zenity", "255".into())],
            }
        );
        assert_eq!(calls, 2);
        assert_eq!(
            lines,
            in_order(
                &message(false),
                &["zenity", "kdialog"],
                "gdl-launcher: dialog=kdialog failed=zenity:255"
            )
        );
    }

    #[test]
    fn a_signalled_tool_falls_through() {
        let (shown, calls, _) = present_scripted(
            &message(true),
            Presentation::Shown,
            true,
            &[
                ("kdialog", Script::Signal(9)),
                ("zenity", Script::Answer(NativeAnswer::Play)),
            ],
        );
        assert_eq!(
            shown,
            Shown {
                answer: NativeAnswer::Play,
                tool: "zenity",
                failed: vec![("kdialog", "signal:9".into())],
            }
        );
        assert_eq!(calls, 2);
    }

    #[test]
    fn every_tool_failing_closes_with_no_dialog_and_lists_the_failures() {
        let (shown, calls, lines) = present_scripted(
            &message(true),
            Presentation::Shown,
            true,
            &[
                ("zenity", Script::Exit(255)),
                ("kdialog", Script::Signal(15)),
                ("xmessage", Script::Missing),
            ],
        );
        assert_eq!(shown.answer, NativeAnswer::Close);
        assert_eq!(shown.tool, "none");
        assert_eq!(
            shown.failed,
            vec![
                ("zenity", "255".to_owned()),
                ("kdialog", "signal:15".to_owned()),
                ("xmessage", "missing".to_owned()),
            ]
        );
        assert_eq!(calls, 3);
        assert_eq!(
            lines,
            in_order(
                &message(true),
                &["zenity", "kdialog", "xmessage"],
                "gdl-launcher: dialog=none failed=zenity:255,kdialog:signal:15,xmessage:missing"
            )
        );
    }

    #[test]
    fn a_play_answer_to_a_message_without_play_closes() {
        let scripts = [("zenity", Script::Answer(NativeAnswer::Play))];
        let (shown, _, _) = present_scripted(&message(false), Presentation::Shown, true, &scripts);
        assert_eq!(shown.answer, NativeAnswer::Close);
        assert_eq!(shown.tool, "zenity");
        let (shown, _, _) = present_scripted(&message(true), Presentation::Shown, true, &scripts);
        assert_eq!(shown.answer, NativeAnswer::Play);
    }

    #[test]
    fn a_quiet_presentation_runs_no_strategy_and_still_writes_the_block() {
        let (shown, calls, lines) = present_scripted(
            &message(true),
            Presentation::Quiet,
            true,
            &[("zenity", Script::Answer(NativeAnswer::Play))],
        );
        assert_eq!(calls, 0);
        assert_eq!(
            shown,
            Shown {
                answer: NativeAnswer::Close,
                tool: "none",
                failed: Vec::new(),
            }
        );
        let mut expected = TerminalStrategy::block(&message(true));
        expected.push("gdl-launcher: dialog=none".into());
        assert_eq!(lines, expected);
    }

    #[test]
    fn without_a_display_the_chain_runs_on_windows_and_not_on_unix() {
        let (shown, calls, lines) = present_scripted(
            &message(false),
            Presentation::Shown,
            false,
            &[("dialog", Script::Answer(NativeAnswer::Close))],
        );
        if cfg!(unix) {
            assert_eq!(calls, 0);
            assert_eq!(shown.tool, "none");
            assert_eq!(
                lines,
                in_order(&message(false), &[], "gdl-launcher: dialog=none")
            );
        } else {
            assert_eq!(calls, 1);
            assert_eq!(shown.tool, "dialog");
            assert_eq!(
                lines,
                in_order(&message(false), &["dialog"], "gdl-launcher: dialog=dialog")
            );
        }
    }

    #[test]
    fn an_empty_chain_answers_close_with_no_dialog() {
        let (shown, calls, lines) =
            present_scripted(&message(true), Presentation::Shown, true, &[]);
        assert_eq!(calls, 0);
        assert_eq!(shown.answer, NativeAnswer::Close);
        assert_eq!(shown.tool, "none");
        assert_eq!(lines.last().unwrap(), "gdl-launcher: dialog=none");
    }

    #[test]
    fn the_platform_chain_holds_the_linux_tools_on_unix_and_the_windows_dialogs_in_order() {
        let mut names = platform_chain().names();
        if cfg!(unix) {
            names.sort_unstable();
            assert_eq!(names, ["kdialog", "xmessage", "zenity"]);
        } else {
            assert_eq!(names, ["taskDialog", "messageBox"]);
        }
    }

    #[test]
    fn failures_render_as_codes() {
        assert_eq!(ToolFailure::Missing.code(), "missing");
        assert_eq!(ToolFailure::Exited(3).code(), "3");
        assert_eq!(ToolFailure::Exited(-1).code(), "-1");
        assert_eq!(ToolFailure::Signalled(11).code(), "signal:11");
        assert_eq!(
            ToolFailure::Io(io::ErrorKind::PermissionDenied.into()).code(),
            "io:PermissionDenied"
        );
    }

    #[test]
    fn the_terminal_strategy_answers_close() {
        let (mut terminal, lines) = capture();
        assert_eq!(terminal.name(), "terminal");
        assert_eq!(terminal.show(&message(true)).unwrap(), NativeAnswer::Close);
        assert_eq!(*lines.borrow(), TerminalStrategy::block(&message(true)));
    }
}
