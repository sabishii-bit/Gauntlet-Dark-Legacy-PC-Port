use std::ffi::{OsStr, OsString};
use std::io::{self, Write};
use std::path::{Path, PathBuf};
use std::process::{Command, ExitStatus, Stdio};

use crate::dialog::{DialogChain, DialogStrategy, NativeAnswer, ToolFailure};
use crate::message::NativeMessage;

const KDIALOG: &str = "kdialog";
const ZENITY: &str = "zenity";
const XMESSAGE: &str = "xmessage";
const DESKTOP_VARIABLE: &str = "XDG_CURRENT_DESKTOP";
const SEARCH_VARIABLE: &str = "PATH";
const KDE_DESKTOP: &str = "kde";
const WRAP_COLUMNS: usize = 70;
const ACCEPTED: i32 = 0;
const DECLINED: i32 = 1;
const XMESSAGE_PLAY: i32 = 101;
const XMESSAGE_CLOSE: i32 = 0;
const PARAGRAPH: &str = "\n\n";
const LINE: char = '\n';
const SPACE: char = ' ';

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum ToolExit {
    Code(i32),
    Signal(i32),
}

#[derive(Clone, Debug, PartialEq, Eq)]
struct ToolInvocation {
    tool: &'static str,
    argv: Vec<String>,
    input: Option<String>,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct ToolProcess {
    pub search: Option<OsString>,
    pub environment: Option<Vec<(OsString, OsString)>>,
    pub folder: Option<PathBuf>,
}

pub fn chain(env: &[(OsString, OsString)]) -> DialogChain {
    chain_in(env, None, None)
}

pub fn chain_in(
    env: &[(OsString, OsString)],
    environment: Option<Vec<(OsString, OsString)>>,
    folder: Option<PathBuf>,
) -> DialogChain {
    let process = ToolProcess {
        search: variable(env, SEARCH_VARIABLE).map(OsStr::to_os_string),
        environment,
        folder,
    };
    let kde = variable(env, DESKTOP_VARIABLE).is_some_and(|desktop| {
        desktop
            .to_string_lossy()
            .to_ascii_lowercase()
            .contains(KDE_DESKTOP)
    });
    let kdialog: Box<dyn DialogStrategy> = Box::new(KdialogStrategy::in_process(process.clone()));
    let zenity: Box<dyn DialogStrategy> = Box::new(ZenityStrategy::in_process(process.clone()));
    let (first, second) = if kde {
        (kdialog, zenity)
    } else {
        (zenity, kdialog)
    };
    DialogChain::new(vec![
        first,
        second,
        Box::new(XmessageStrategy::in_process(process)),
    ])
}

pub struct ZenityStrategy {
    process: ToolProcess,
}

impl ZenityStrategy {
    pub fn new(search: Option<OsString>) -> ZenityStrategy {
        ZenityStrategy::in_process(ToolProcess {
            search,
            ..ToolProcess::default()
        })
    }

    pub fn in_process(process: ToolProcess) -> ZenityStrategy {
        ZenityStrategy { process }
    }

    fn invocation(&self, message: &NativeMessage) -> ToolInvocation {
        ToolInvocation {
            tool: ZENITY,
            argv: zenity_argv(message),
            input: None,
        }
    }

    fn answer(&self, exit: ToolExit, play: bool) -> Result<NativeAnswer, ToolFailure> {
        question_answer(exit, play)
    }
}

impl DialogStrategy for ZenityStrategy {
    fn name(&self) -> &'static str {
        ZENITY
    }

    fn show(&mut self, message: &NativeMessage) -> Result<NativeAnswer, ToolFailure> {
        let exit = run(&self.invocation(message), &self.process)?;
        self.answer(exit, message.play)
    }
}

pub struct KdialogStrategy {
    process: ToolProcess,
}

impl KdialogStrategy {
    pub fn new(search: Option<OsString>) -> KdialogStrategy {
        KdialogStrategy::in_process(ToolProcess {
            search,
            ..ToolProcess::default()
        })
    }

    pub fn in_process(process: ToolProcess) -> KdialogStrategy {
        KdialogStrategy { process }
    }

    fn invocation(&self, message: &NativeMessage) -> ToolInvocation {
        ToolInvocation {
            tool: KDIALOG,
            argv: kdialog_argv(message),
            input: None,
        }
    }

    fn answer(&self, exit: ToolExit, play: bool) -> Result<NativeAnswer, ToolFailure> {
        question_answer(exit, play)
    }
}

impl DialogStrategy for KdialogStrategy {
    fn name(&self) -> &'static str {
        KDIALOG
    }

    fn show(&mut self, message: &NativeMessage) -> Result<NativeAnswer, ToolFailure> {
        let exit = run(&self.invocation(message), &self.process)?;
        self.answer(exit, message.play)
    }
}

pub struct XmessageStrategy {
    process: ToolProcess,
}

impl XmessageStrategy {
    pub fn new(search: Option<OsString>) -> XmessageStrategy {
        XmessageStrategy::in_process(ToolProcess {
            search,
            ..ToolProcess::default()
        })
    }

    pub fn in_process(process: ToolProcess) -> XmessageStrategy {
        XmessageStrategy { process }
    }

    fn invocation(&self, message: &NativeMessage) -> ToolInvocation {
        ToolInvocation {
            tool: XMESSAGE,
            argv: xmessage_argv(message),
            input: Some(wrap(&text(message), WRAP_COLUMNS)),
        }
    }

    fn answer(&self, exit: ToolExit, play: bool) -> Result<NativeAnswer, ToolFailure> {
        xmessage_answer(exit, play)
    }
}

impl DialogStrategy for XmessageStrategy {
    fn name(&self) -> &'static str {
        XMESSAGE
    }

    fn show(&mut self, message: &NativeMessage) -> Result<NativeAnswer, ToolFailure> {
        let exit = run(&self.invocation(message), &self.process)?;
        self.answer(exit, message.play)
    }
}

fn text(message: &NativeMessage) -> String {
    let mut text = format!("{}{PARAGRAPH}{}", message.title, message.body);
    if let Some(details) = &message.details {
        text.push_str(PARAGRAPH);
        text.push_str(&message.labels.technical_details);
        text.push(LINE);
        text.push_str(details);
    }
    text
}

fn zenity_argv(message: &NativeMessage) -> Vec<String> {
    let mut argv = if message.play {
        vec![
            "--question".to_owned(),
            "--default-cancel".to_owned(),
            format!("--ok-label={}", message.labels.play),
            format!("--cancel-label={}", message.labels.close),
        ]
    } else {
        vec!["--error".to_owned()]
    };
    argv.extend([
        format!("--title={}", message.caption),
        "--no-markup".to_owned(),
        format!("--text={}", text(message)),
    ]);
    argv
}

fn kdialog_argv(message: &NativeMessage) -> Vec<String> {
    let mut argv = vec!["--title".to_owned(), message.caption.clone()];
    if message.play {
        argv.extend([
            "--warningyesno".to_owned(),
            text(message),
            "--yes-label".to_owned(),
            message.labels.play.clone(),
            "--no-label".to_owned(),
            message.labels.close.clone(),
        ]);
    } else {
        argv.extend(["--error".to_owned(), text(message)]);
    }
    argv
}

fn xmessage_argv(message: &NativeMessage) -> Vec<String> {
    let close = &message.labels.close;
    let buttons = if message.play {
        format!(
            "{}:{XMESSAGE_PLAY},{close}:{XMESSAGE_CLOSE}",
            message.labels.play
        )
    } else {
        format!("{close}:{XMESSAGE_CLOSE}")
    };
    vec![
        "-center".to_owned(),
        "-title".to_owned(),
        message.caption.clone(),
        "-buttons".to_owned(),
        buttons,
        "-default".to_owned(),
        close.clone(),
        "-file".to_owned(),
        "-".to_owned(),
    ]
}

fn question_answer(exit: ToolExit, play: bool) -> Result<NativeAnswer, ToolFailure> {
    match exit {
        ToolExit::Code(ACCEPTED) if play => Ok(NativeAnswer::Play),
        ToolExit::Code(ACCEPTED | DECLINED) => Ok(NativeAnswer::Close),
        ToolExit::Code(code) => Err(ToolFailure::Exited(code)),
        ToolExit::Signal(signal) => Err(ToolFailure::Signalled(signal)),
    }
}

fn xmessage_answer(exit: ToolExit, play: bool) -> Result<NativeAnswer, ToolFailure> {
    match exit {
        ToolExit::Code(XMESSAGE_PLAY) if play => Ok(NativeAnswer::Play),
        ToolExit::Code(XMESSAGE_CLOSE) => Ok(NativeAnswer::Close),
        ToolExit::Code(code) => Err(ToolFailure::Exited(code)),
        ToolExit::Signal(signal) => Err(ToolFailure::Signalled(signal)),
    }
}

fn wrap(text: &str, columns: usize) -> String {
    text.split(LINE)
        .map(|line| wrap_line(line, columns))
        .collect::<Vec<_>>()
        .join(&LINE.to_string())
}

fn wrap_line(line: &str, columns: usize) -> String {
    if line.chars().count() <= columns {
        return line.to_owned();
    }
    let mut lines = Vec::new();
    let mut current = String::new();
    let mut width = 0;
    for word in line.split_whitespace() {
        let length = word.chars().count();
        if width > 0 && width + 1 + length > columns {
            lines.push(std::mem::take(&mut current));
            width = 0;
        }
        if width > 0 {
            current.push(SPACE);
            width += 1;
        }
        current.push_str(word);
        width += length;
    }
    lines.push(current);
    lines.join(&LINE.to_string())
}

fn variable<'a>(env: &'a [(OsString, OsString)], name: &str) -> Option<&'a OsStr> {
    env.iter()
        .find(|(key, _)| key == name)
        .map(|(_, value)| value.as_os_str())
}

fn candidates<'a>(name: &'a str, search: Option<&'a OsStr>) -> impl Iterator<Item = PathBuf> + 'a {
    search
        .into_iter()
        .flat_map(std::env::split_paths)
        .filter(|folder| folder.is_absolute())
        .map(move |folder| folder.join(name))
}

fn find_tool(name: &str, search: Option<&OsStr>) -> Option<PathBuf> {
    candidates(name, search).find(|candidate| runnable(candidate))
}

fn run(invocation: &ToolInvocation, process: &ToolProcess) -> Result<ToolExit, ToolFailure> {
    let program =
        find_tool(invocation.tool, process.search.as_deref()).ok_or(ToolFailure::Missing)?;
    let mut command = Command::new(program);
    if let Some(environment) = &process.environment {
        command
            .env_clear()
            .envs(environment.iter().map(|(name, value)| (name, value)));
    }
    if let Some(folder) = &process.folder {
        command.current_dir(folder);
    }
    let mut child = command
        .args(&invocation.argv)
        .stdin(if invocation.input.is_some() {
            Stdio::piped()
        } else {
            Stdio::null()
        })
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()
        .map_err(ToolFailure::Io)?;
    if let (Some(input), Some(mut stdin)) = (&invocation.input, child.stdin.take()) {
        let _ = stdin.write_all(input.as_bytes());
    }
    tool_exit(child.wait().map_err(ToolFailure::Io)?)
}

fn tool_exit(status: ExitStatus) -> Result<ToolExit, ToolFailure> {
    status
        .code()
        .map(ToolExit::Code)
        .or_else(|| signal(status).map(ToolExit::Signal))
        .ok_or_else(|| ToolFailure::Io(io::ErrorKind::Other.into()))
}

#[cfg(unix)]
fn runnable(path: &Path) -> bool {
    use std::os::unix::fs::PermissionsExt;
    const EXECUTE_BITS: u32 = 0o111;
    std::fs::metadata(path).is_ok_and(|metadata| {
        metadata.is_file() && metadata.permissions().mode() & EXECUTE_BITS != 0
    })
}

#[cfg(not(unix))]
fn runnable(_: &Path) -> bool {
    false
}

#[cfg(unix)]
fn signal(status: ExitStatus) -> Option<i32> {
    use std::os::unix::process::ExitStatusExt;
    status.signal()
}

#[cfg(not(unix))]
fn signal(_: ExitStatus) -> Option<i32> {
    None
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::message::Labels;

    const PLAY_LABEL: &str = "Spielen";
    const CLOSE_LABEL: &str = "Schliessen";

    fn message(play: bool, details: Option<&str>) -> NativeMessage {
        NativeMessage {
            caption: "Gauntlet Dark Legacy Launcher".into(),
            title: "WebKitGTK 4.1 is missing.".into(),
            body: "Install libwebkit2gtk-4.1-0, then restart the launcher.".into(),
            rule: "webkitMissing",
            values: vec![("package", "libwebkit2gtk-4.1-0".into())],
            links: Vec::new(),
            details: details.map(str::to_owned),
            play,
            labels: Labels {
                play: PLAY_LABEL.into(),
                close: CLOSE_LABEL.into(),
                copy_details: "Copy details".into(),
                technical_details: "Technical details".into(),
                copied: "Copied.".into(),
            },
        }
    }

    fn env(pairs: &[(&str, &str)]) -> Vec<(OsString, OsString)> {
        pairs
            .iter()
            .map(|(name, value)| (OsString::from(name), OsString::from(value)))
            .collect()
    }

    #[cfg(unix)]
    #[test]
    fn a_tool_runs_in_exactly_the_given_environment_and_folder() {
        use std::os::unix::fs::PermissionsExt;
        const BUSY_RETRIES: usize = 50;
        let tools = tempfile::tempdir().unwrap();
        let out = tempfile::tempdir().unwrap();
        let folder = tempfile::tempdir().unwrap();
        let script = tools.path().join(ZENITY);
        std::fs::write(
            &script,
            format!(
                "#!/bin/sh\npwd -P > '{0}/pwd'\nenv > '{0}/env'\n",
                out.path().display()
            ),
        )
        .unwrap();
        std::fs::set_permissions(&script, std::fs::Permissions::from_mode(0o755)).unwrap();
        let mut zenity = ZenityStrategy::in_process(ToolProcess {
            search: Some(tools.path().as_os_str().to_owned()),
            environment: Some(env(&[("GDL_ONLY_VARIABLE", "kept")])),
            folder: Some(folder.path().to_path_buf()),
        });
        let mut shown = zenity.show(&message(false, None));
        for _ in 0..BUSY_RETRIES {
            match &shown {
                Err(ToolFailure::Io(error)) if error.raw_os_error() == Some(libc::ETXTBSY) => {
                    std::thread::sleep(std::time::Duration::from_millis(20));
                    shown = zenity.show(&message(false, None));
                }
                _ => break,
            }
        }
        shown.unwrap();
        let ran_in = std::fs::read_to_string(out.path().join("pwd")).unwrap();
        assert_eq!(
            Path::new(ran_in.trim()),
            folder.path().canonicalize().unwrap()
        );
        let given = std::fs::read_to_string(out.path().join("env")).unwrap();
        let names: Vec<&str> = given
            .lines()
            .filter_map(|line| line.split_once('='))
            .map(|(name, _)| name)
            .filter(|name| !["PWD", "OLDPWD", "SHLVL", "_"].contains(name))
            .collect();
        assert_eq!(names, ["GDL_ONLY_VARIABLE"]);
    }

    #[test]
    fn kde_puts_kdialog_first_and_every_other_desktop_zenity() {
        for desktop in ["KDE", "kde", "KDE:plasma", "Plasma:KDE"] {
            assert_eq!(
                chain(&env(&[("XDG_CURRENT_DESKTOP", desktop)])).names(),
                ["kdialog", "zenity", "xmessage"],
                "{desktop}"
            );
        }
        for desktop in ["GNOME", "ubuntu:GNOME", "XFCE", ""] {
            assert_eq!(
                chain(&env(&[("XDG_CURRENT_DESKTOP", desktop)])).names(),
                ["zenity", "kdialog", "xmessage"],
                "{desktop}"
            );
        }
        assert_eq!(chain(&[]).names(), ["zenity", "kdialog", "xmessage"]);
        assert_eq!(
            chain(&env(&[
                ("XDG_CURRENT_DESKTOP", "KDE"),
                ("XDG_CURRENT_DESKTOP", "GNOME"),
            ]))
            .names(),
            ["kdialog", "zenity", "xmessage"]
        );
        assert_eq!(
            chain(&env(&[
                ("XDG_CURRENT_DESKTOP", "GNOME"),
                ("XDG_CURRENT_DESKTOP", "KDE"),
            ]))
            .names(),
            ["zenity", "kdialog", "xmessage"]
        );
    }

    #[test]
    fn the_text_is_title_body_and_the_details_under_their_heading() {
        assert_eq!(
            text(&message(false, None)),
            "WebKitGTK 4.1 is missing.\n\nInstall libwebkit2gtk-4.1-0, then restart the launcher."
        );
        assert_eq!(
            text(&message(false, Some("rule=webkitMissing\nlog=~/entry.log"))),
            "WebKitGTK 4.1 is missing.\n\nInstall libwebkit2gtk-4.1-0, then restart the launcher.\
             \n\nTechnical details\nrule=webkitMissing\nlog=~/entry.log"
        );
    }

    #[test]
    fn zenity_shows_an_error_or_a_question_that_defaults_to_close() {
        let message_text = text(&message(false, None));
        assert_eq!(
            zenity_argv(&message(false, None)),
            [
                "--error".to_owned(),
                "--title=Gauntlet Dark Legacy Launcher".to_owned(),
                "--no-markup".to_owned(),
                format!("--text={message_text}"),
            ]
        );
        assert_eq!(
            zenity_argv(&message(true, None)),
            [
                "--question".to_owned(),
                "--default-cancel".to_owned(),
                format!("--ok-label={PLAY_LABEL}"),
                format!("--cancel-label={CLOSE_LABEL}"),
                "--title=Gauntlet Dark Legacy Launcher".to_owned(),
                "--no-markup".to_owned(),
                format!("--text={message_text}"),
            ]
        );
    }

    #[test]
    fn kdialog_shows_an_error_or_a_warning_with_play_and_close() {
        let message_text = text(&message(false, None));
        assert_eq!(
            kdialog_argv(&message(false, None)),
            [
                "--title".to_owned(),
                "Gauntlet Dark Legacy Launcher".to_owned(),
                "--error".to_owned(),
                message_text.clone(),
            ]
        );
        assert_eq!(
            kdialog_argv(&message(true, None)),
            [
                "--title".to_owned(),
                "Gauntlet Dark Legacy Launcher".to_owned(),
                "--warningyesno".to_owned(),
                message_text,
                "--yes-label".to_owned(),
                PLAY_LABEL.to_owned(),
                "--no-label".to_owned(),
                CLOSE_LABEL.to_owned(),
            ]
        );
    }

    #[test]
    fn xmessage_offers_close_alone_or_play_then_close_and_reads_stdin() {
        assert_eq!(
            xmessage_argv(&message(false, None)),
            [
                "-center",
                "-title",
                "Gauntlet Dark Legacy Launcher",
                "-buttons",
                "Schliessen:0",
                "-default",
                CLOSE_LABEL,
                "-file",
                "-",
            ]
        );
        assert_eq!(
            xmessage_argv(&message(true, None)),
            [
                "-center",
                "-title",
                "Gauntlet Dark Legacy Launcher",
                "-buttons",
                "Spielen:101,Schliessen:0",
                "-default",
                CLOSE_LABEL,
                "-file",
                "-",
            ]
        );
    }

    #[test]
    fn without_play_no_argv_names_the_play_label_or_its_code() {
        let message = message(false, Some("details"));
        for argv in [
            zenity_argv(&message),
            kdialog_argv(&message),
            xmessage_argv(&message),
        ] {
            for argument in argv {
                assert!(!argument.contains(PLAY_LABEL), "{argument}");
                assert!(!argument.contains("101"), "{argument}");
                assert!(!argument.contains("--question"), "{argument}");
                assert!(!argument.contains("yesno"), "{argument}");
            }
        }
    }

    #[test]
    fn each_strategy_invokes_its_own_tool_with_its_own_argv_and_input() {
        let long = "loader=gdl-launcher: error while loading shared libraries: \
                    libwebkit2gtk-4.1.so.0: cannot open shared object file: No such file or \
                    directory";
        for play in [false, true] {
            let message = message(play, Some(long));
            let zenity = ZenityStrategy::new(None);
            let kdialog = KdialogStrategy::new(None);
            let xmessage = XmessageStrategy::new(None);
            assert_eq!(
                zenity.invocation(&message),
                ToolInvocation {
                    tool: zenity.name(),
                    argv: zenity_argv(&message),
                    input: None,
                }
            );
            assert_eq!(
                kdialog.invocation(&message),
                ToolInvocation {
                    tool: kdialog.name(),
                    argv: kdialog_argv(&message),
                    input: None,
                }
            );
            let wrapped = wrap(&text(&message), WRAP_COLUMNS);
            assert_ne!(wrapped, text(&message));
            assert_eq!(
                xmessage.invocation(&message),
                ToolInvocation {
                    tool: xmessage.name(),
                    argv: xmessage_argv(&message),
                    input: Some(wrapped),
                }
            );
            assert_eq!(
                [zenity.name(), kdialog.name(), xmessage.name()],
                ["zenity", "kdialog", "xmessage"]
            );
        }
    }

    #[test]
    fn each_strategy_reads_its_own_tools_answers() {
        let zenity = ZenityStrategy::new(None);
        let kdialog = KdialogStrategy::new(None);
        let xmessage = XmessageStrategy::new(None);
        for answer in [
            zenity.answer(ToolExit::Code(XMESSAGE_PLAY), true),
            kdialog.answer(ToolExit::Code(XMESSAGE_PLAY), true),
        ] {
            assert!(
                matches!(answer, Err(ToolFailure::Exited(XMESSAGE_PLAY))),
                "{answer:?}"
            );
        }
        assert_eq!(
            xmessage
                .answer(ToolExit::Code(XMESSAGE_PLAY), true)
                .unwrap(),
            NativeAnswer::Play
        );
        assert_eq!(
            zenity.answer(ToolExit::Code(ACCEPTED), true).unwrap(),
            NativeAnswer::Play
        );
        assert_eq!(
            kdialog.answer(ToolExit::Code(ACCEPTED), true).unwrap(),
            NativeAnswer::Play
        );
        assert_eq!(
            xmessage
                .answer(ToolExit::Code(XMESSAGE_CLOSE), true)
                .unwrap(),
            NativeAnswer::Close
        );
    }

    #[test]
    fn zenity_and_kdialog_map_only_their_documented_codes() {
        for play in [false, true] {
            let accepted = if play {
                NativeAnswer::Play
            } else {
                NativeAnswer::Close
            };
            assert_eq!(question_answer(ToolExit::Code(0), play).unwrap(), accepted);
            assert_eq!(
                question_answer(ToolExit::Code(1), play).unwrap(),
                NativeAnswer::Close
            );
            for code in [2, 3, 5, 101, 127, 255, -1] {
                assert!(
                    matches!(
                        question_answer(ToolExit::Code(code), play),
                        Err(ToolFailure::Exited(exited)) if exited == code
                    ),
                    "{code}"
                );
            }
            assert!(matches!(
                question_answer(ToolExit::Signal(9), play),
                Err(ToolFailure::Signalled(9))
            ));
        }
    }

    #[test]
    fn xmessage_maps_only_its_documented_codes() {
        assert_eq!(
            xmessage_answer(ToolExit::Code(101), true).unwrap(),
            NativeAnswer::Play
        );
        assert!(matches!(
            xmessage_answer(ToolExit::Code(101), false),
            Err(ToolFailure::Exited(101))
        ));
        for play in [false, true] {
            assert_eq!(
                xmessage_answer(ToolExit::Code(0), play).unwrap(),
                NativeAnswer::Close
            );
            for code in [1, 2, 255] {
                assert!(
                    matches!(
                        xmessage_answer(ToolExit::Code(code), play),
                        Err(ToolFailure::Exited(exited)) if exited == code
                    ),
                    "{code}"
                );
            }
            assert!(matches!(
                xmessage_answer(ToolExit::Signal(15), play),
                Err(ToolFailure::Signalled(15))
            ));
        }
    }

    #[test]
    fn wrap_keeps_words_whole_within_seventy_columns() {
        let sentence = "The launcher could not find a folder that allows running programs on \
                        this system, so its window cannot start from here at all today.";
        let wrapped = wrap(sentence, WRAP_COLUMNS);
        for line in wrapped.lines() {
            assert!(line.chars().count() <= WRAP_COLUMNS, "{line}");
        }
        assert_eq!(
            wrapped.split_whitespace().collect::<Vec<_>>(),
            sentence.split_whitespace().collect::<Vec<_>>()
        );
        assert_eq!(
            wrapped,
            "The launcher could not find a folder that allows running programs on\n\
             this system, so its window cannot start from here at all today."
        );
    }

    #[test]
    fn wrap_keeps_a_word_over_seventy_columns_whole_on_its_own_line() {
        let long = "x".repeat(WRAP_COLUMNS + 5);
        assert_eq!(
            wrap(&format!("before {long} after"), WRAP_COLUMNS),
            format!("before\n{long}\nafter")
        );
        assert_eq!(wrap(&long, WRAP_COLUMNS), long);
    }

    #[test]
    fn wrap_keeps_short_lines_and_paragraphs_as_they_are() {
        assert_eq!(
            wrap("Title.\n\nBody.\n\tindented", WRAP_COLUMNS),
            "Title.\n\nBody.\n\tindented"
        );
        assert_eq!(wrap("", WRAP_COLUMNS), "");
        assert_eq!(wrap("ab cd ef", 5), "ab cd\nef");
    }

    #[test]
    fn only_absolute_search_folders_are_candidates() {
        let first = tempfile::tempdir().unwrap();
        let second = tempfile::tempdir().unwrap();
        let search = std::env::join_paths([
            Path::new("relative"),
            first.path(),
            Path::new(""),
            second.path(),
        ])
        .unwrap();
        assert_eq!(
            candidates("zenity", Some(search.as_os_str())).collect::<Vec<_>>(),
            [first.path().join("zenity"), second.path().join("zenity")]
        );
        assert_eq!(candidates("zenity", None).count(), 0);
    }

    #[test]
    fn a_missing_tool_fails_as_missing_without_running_anything() {
        let empty = tempfile::tempdir().unwrap();
        let search = Some(empty.path().as_os_str().to_owned());
        let mut strategies: [Box<dyn DialogStrategy>; 6] = [
            Box::new(ZenityStrategy::new(None)),
            Box::new(KdialogStrategy::new(None)),
            Box::new(XmessageStrategy::new(None)),
            Box::new(ZenityStrategy::new(search.clone())),
            Box::new(KdialogStrategy::new(search.clone())),
            Box::new(XmessageStrategy::new(search)),
        ];
        for strategy in &mut strategies {
            assert!(
                matches!(
                    strategy.show(&message(true, None)),
                    Err(ToolFailure::Missing)
                ),
                "{}",
                strategy.name()
            );
        }
    }

    #[cfg(unix)]
    #[test]
    fn tool_lookup_takes_an_executable_file_from_an_absolute_folder() {
        use std::fs;
        use std::os::unix::fs::PermissionsExt;

        let plain = tempfile::tempdir().unwrap();
        let folder = tempfile::tempdir().unwrap();
        let runnable = tempfile::tempdir().unwrap();
        let unrunnable = plain.path().join("zenity");
        fs::write(&unrunnable, b"").unwrap();
        fs::set_permissions(&unrunnable, fs::Permissions::from_mode(0o644)).unwrap();
        fs::create_dir(folder.path().join("zenity")).unwrap();
        fs::set_permissions(
            folder.path().join("zenity"),
            fs::Permissions::from_mode(0o755),
        )
        .unwrap();
        let tool = runnable.path().join("zenity");
        fs::write(&tool, b"").unwrap();
        fs::set_permissions(&tool, fs::Permissions::from_mode(0o755)).unwrap();
        let search = std::env::join_paths([plain.path(), folder.path(), runnable.path()]).unwrap();
        assert_eq!(find_tool("zenity", Some(search.as_os_str())), Some(tool));
        let without = std::env::join_paths([plain.path(), folder.path()]).unwrap();
        assert_eq!(find_tool("zenity", Some(without.as_os_str())), None);
        assert_eq!(find_tool("zenity", Some(OsStr::new("relative"))), None);
        assert_eq!(find_tool("zenity", None), None);
    }

    #[cfg(unix)]
    #[test]
    fn an_exit_status_is_a_code_or_a_signal() {
        use std::os::unix::process::ExitStatusExt;

        assert_eq!(
            tool_exit(ExitStatus::from_raw(0)).unwrap(),
            ToolExit::Code(0)
        );
        assert_eq!(
            tool_exit(ExitStatus::from_raw(255 << 8)).unwrap(),
            ToolExit::Code(255)
        );
        assert_eq!(
            tool_exit(ExitStatus::from_raw(9)).unwrap(),
            ToolExit::Signal(9)
        );
    }

    #[cfg(not(unix))]
    #[test]
    fn no_tool_is_runnable_here() {
        let folder = tempfile::tempdir().unwrap();
        let tool = folder.path().join("zenity");
        std::fs::write(&tool, b"").unwrap();
        let search = folder.path().as_os_str().to_owned();
        assert_eq!(find_tool("zenity", Some(search.as_os_str())), None);
    }

    #[cfg(windows)]
    #[test]
    fn an_exit_status_is_its_code() {
        use std::os::windows::process::ExitStatusExt;

        assert_eq!(
            tool_exit(ExitStatus::from_raw(255)).unwrap(),
            ToolExit::Code(255)
        );
    }
}
