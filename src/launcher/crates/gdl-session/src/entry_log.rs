use std::borrow::Cow;
use std::ffi::OsString;
use std::path::{Path, PathBuf};

use crate::entry_route::variable;
use crate::log::MAX_LOG_LINE_BYTES;

pub const LOGS_FOLDER: &str = "logs";
pub const ENTRY_LOG: &str = "entry.log";

const STATE_HOME_VARIABLE: &str = "XDG_STATE_HOME";
const HOME_VARIABLE: &str = "HOME";
const HOME_STATE: [&str; 2] = [".local", "state"];
const LINE_END: char = '\n';
const SEPARATOR: &str = " ";
const ASSIGN: char = '=';
const QUOTE: char = '"';
const ESCAPE: char = '\\';

pub type ParsedLine = (String, String, Vec<(String, String)>);

pub fn state_base(env: &[(OsString, OsString)]) -> Option<PathBuf> {
    let absolute = |name| {
        variable(env, name)
            .map(PathBuf::from)
            .filter(|path| path.is_absolute())
    };
    absolute(STATE_HOME_VARIABLE).or_else(|| {
        absolute(HOME_VARIABLE)
            .map(|home| HOME_STATE.iter().fold(home, |path, name| path.join(name)))
    })
}

pub fn log_path(state_base: &Path, identifier: &str) -> PathBuf {
    state_base
        .join(identifier)
        .join(LOGS_FOLDER)
        .join(ENTRY_LOG)
}

pub fn render(stamp: &str, name: &str, fields: &[(&str, &str)]) -> String {
    let bound = MAX_LOG_LINE_BYTES - LINE_END.len_utf8();
    let mut line = format!("{stamp}{SEPARATOR}{name}");
    for (key, value) in fields.iter().filter(|(key, _)| is_identifier(key)) {
        let field = format!("{SEPARATOR}{key}{ASSIGN}{}", written(value));
        if line.len() + field.len() > bound {
            break;
        }
        line.push_str(&field);
    }
    line
}

pub fn parse(line: &str) -> Option<ParsedLine> {
    let (stamp, rest) = line.split_once(SEPARATOR)?;
    if !is_bare(stamp) {
        return None;
    }
    let mut words: Vec<&str> = Vec::new();
    let mut fields: Vec<(String, String)> = Vec::new();
    let mut rest = Some(rest);
    while let Some(text) = rest {
        let (token, after) = split_token(text);
        if fields.is_empty() && !token.contains(ASSIGN) {
            if !is_bare(token) {
                return None;
            }
            words.push(token);
            rest = after;
            continue;
        }
        let (key, value_text) = text.split_once(ASSIGN)?;
        if !is_identifier(key) {
            return None;
        }
        let (value, after) = read_value(value_text)?;
        fields.push((key.to_owned(), value));
        rest = after;
    }
    if words.is_empty() {
        return None;
    }
    Some((stamp.to_owned(), words.join(SEPARATOR), fields))
}

fn written(value: &str) -> Cow<'_, str> {
    if is_bare(value) {
        return Cow::Borrowed(value);
    }
    let mut text = String::with_capacity(value.len() + 2 * QUOTE.len_utf8());
    text.push(QUOTE);
    for character in value.chars() {
        match character {
            QUOTE | ESCAPE => {
                text.push(ESCAPE);
                text.push(character);
            }
            '\n' => text.push_str("\\n"),
            '\t' => text.push_str("\\t"),
            control if control.is_control() => {
                text.push_str(&format!("\\u{:04x}", u32::from(control)));
            }
            other => text.push(other),
        }
    }
    text.push(QUOTE);
    Cow::Owned(text)
}

fn is_bare(value: &str) -> bool {
    !value.is_empty()
        && !value.chars().any(|character| {
            matches!(character, ASSIGN | QUOTE | ESCAPE)
                || character.is_whitespace()
                || character.is_control()
        })
}

fn is_identifier(key: &str) -> bool {
    let mut characters = key.chars();
    characters
        .next()
        .is_some_and(|first| first.is_ascii_alphabetic() || first == '_')
        && characters.all(|character| character.is_ascii_alphanumeric() || character == '_')
}

fn split_token(text: &str) -> (&str, Option<&str>) {
    match text.split_once(SEPARATOR) {
        Some((token, after)) => (token, Some(after)),
        None => (text, None),
    }
}

fn read_value(text: &str) -> Option<(String, Option<&str>)> {
    if !text.starts_with(QUOTE) {
        let (value, after) = split_token(text);
        return is_bare(value).then(|| (value.to_owned(), after));
    }
    let end = closing_quote(text)?;
    let value = serde_json::from_str::<String>(&text[..=end]).ok()?;
    let after = &text[end + QUOTE.len_utf8()..];
    if after.is_empty() {
        return Some((value, None));
    }
    after
        .strip_prefix(SEPARATOR)
        .map(|after| (value, Some(after)))
}

fn closing_quote(text: &str) -> Option<usize> {
    let mut escaped = false;
    for (at, byte) in text.bytes().enumerate().skip(1) {
        match byte {
            _ if escaped => escaped = false,
            b'\\' => escaped = true,
            b'"' => return Some(at),
            _ => {}
        }
    }
    None
}

#[cfg(test)]
mod tests {
    use super::*;

    const STAMP: &str = "2026-12-17T10:00:00Z";

    fn env(pairs: &[(&str, &Path)]) -> Vec<(OsString, OsString)> {
        pairs
            .iter()
            .map(|(name, value)| (OsString::from(name), value.as_os_str().to_owned()))
            .collect()
    }

    fn absolute(name: &str) -> PathBuf {
        let root = if cfg!(windows) { r"C:\" } else { "/" };
        Path::new(root).join(name)
    }

    fn round_trip(name: &str, fields: &[(&str, &str)]) -> String {
        let line = render(STAMP, name, fields);
        let (stamp, parsed_name, parsed) = parse(&line).expect("a rendered line parses");
        assert_eq!(stamp, STAMP);
        assert_eq!(parsed_name, name);
        let expected: Vec<(String, String)> = fields
            .iter()
            .map(|(key, value)| ((*key).to_owned(), (*value).to_owned()))
            .collect();
        assert_eq!(parsed, expected, "{line}");
        line
    }

    #[test]
    fn the_state_base_is_xdg_state_home_or_the_home_state_folder() {
        let state = absolute("state");
        let home = absolute("home");
        let home_state = home.join(".local").join("state");
        assert_eq!(
            state_base(&env(&[
                ("XDG_STATE_HOME", state.as_path()),
                ("HOME", home.as_path())
            ])),
            Some(state.clone())
        );
        assert_eq!(
            state_base(&env(&[("XDG_STATE_HOME", state.as_path())])),
            Some(state.clone())
        );
        for relative in ["state", ""] {
            assert_eq!(
                state_base(&env(&[
                    ("XDG_STATE_HOME", Path::new(relative)),
                    ("HOME", home.as_path())
                ])),
                Some(home_state.clone())
            );
        }
        assert_eq!(
            state_base(&env(&[("HOME", home.as_path())])),
            Some(home_state)
        );
        assert_eq!(state_base(&env(&[("HOME", Path::new("home"))])), None);
        assert_eq!(
            state_base(&env(&[
                ("XDG_STATE_HOME", Path::new("state")),
                ("HOME", Path::new(""))
            ])),
            None
        );
        assert_eq!(state_base(&[]), None);
        let other = absolute("other");
        assert_eq!(
            state_base(&env(&[
                ("XDG_STATE_HOME", state.as_path()),
                ("XDG_STATE_HOME", other.as_path())
            ])),
            Some(state)
        );
    }

    #[test]
    fn the_log_lies_in_the_identifiers_logs_folder() {
        let base = absolute("state");
        assert_eq!(
            log_path(&base, "io.github.sabishii-bit.gdl-launcher"),
            base.join("io.github.sabishii-bit.gdl-launcher")
                .join("logs")
                .join("entry.log")
        );
        assert_eq!((LOGS_FOLDER, ENTRY_LOG), ("logs", "entry.log"));
    }

    #[test]
    fn plain_values_are_written_bare() {
        assert_eq!(
            round_trip(
                "copy written",
                &[
                    ("path", "/home/player/.cache/id/bin/5bf8ea6d"),
                    ("ms", "56")
                ]
            ),
            "2026-12-17T10:00:00Z copy written path=/home/player/.cache/id/bin/5bf8ea6d ms=56"
        );
        assert_eq!(
            round_trip(
                "start",
                &[
                    ("kernel", "5.15.167.4-microsoft-standard-WSL2"),
                    ("who", "ä")
                ]
            ),
            "2026-12-17T10:00:00Z start kernel=5.15.167.4-microsoft-standard-WSL2 who=ä"
        );
        assert_eq!(
            round_trip("automatic plays", &[]),
            "2026-12-17T10:00:00Z automatic plays"
        );
    }

    #[test]
    fn other_values_are_written_as_json_strings() {
        for (value, written) in [
            (
                "/home/player/Games/Gauntlet Dark Legacy/.gdl-launcher/bin",
                "\"/home/player/Games/Gauntlet Dark Legacy/.gdl-launcher/bin\"",
            ),
            ("k=v", "\"k=v\""),
            ("say \"hi\"", "\"say \\\"hi\\\"\""),
            ("a\\b", "\"a\\\\b\""),
            ("one\ntwo", "\"one\\ntwo\""),
            ("one\ttwo", "\"one\\ttwo\""),
            ("carriage\r", "\"carriage\\u000d\""),
            ("nul\u{0}", "\"nul\\u0000\""),
            ("delete\u{7f}", "\"delete\\u007f\""),
            ("next\u{85}line", "\"next\\u0085line\""),
            ("Spieler ä ö", "\"Spieler ä ö\""),
            ("no\u{a0}break", "\"no\u{a0}break\""),
            ("", "\"\""),
        ] {
            let line = round_trip("file", &[("path", value), ("size", "9525122")]);
            assert_eq!(
                line,
                format!("{STAMP} file path={written} size=9525122"),
                "{value:?}"
            );
            assert_eq!(
                serde_json::from_str::<String>(written).unwrap(),
                value,
                "{written}"
            );
        }
    }

    #[test]
    fn an_unreadable_launcher_file_is_its_own_event_with_its_path_and_error() {
        assert_eq!(
            round_trip(
                "file unreadable",
                &[
                    (
                        "path",
                        "/home/player/Games/Gauntlet Dark Legacy/GauntletDarkLegacy-Launcher"
                    ),
                    ("error", "the section table's hash does not match")
                ]
            ),
            "2026-12-17T10:00:00Z file unreadable \
             path=\"/home/player/Games/Gauntlet Dark Legacy/GauntletDarkLegacy-Launcher\" \
             error=\"the section table's hash does not match\""
        );
        assert_eq!(
            round_trip(
                "file unreadable",
                &[("path", "/opt/gdl/launcher"), ("error", "EIO")]
            ),
            "2026-12-17T10:00:00Z file unreadable path=/opt/gdl/launcher error=EIO"
        );
        assert_eq!(
            parse("2026-12-17T10:00:00Z file path=/opt/gdl/launcher unreadable error=EIO"),
            None
        );
    }

    #[test]
    fn a_value_that_is_not_unicode_is_written_lossily() {
        #[cfg(unix)]
        let path = {
            use std::os::unix::ffi::OsStringExt;
            OsString::from_vec(b"/home/player/\xff copy".to_vec())
        };
        #[cfg(windows)]
        let path = {
            use std::os::windows::ffi::OsStringExt;
            OsString::from_wide(&[0x002f, 0xd800, 0x0020, 0x0063])
        };
        let lossy = path.to_string_lossy();
        assert!(lossy.contains('\u{fffd}'));
        round_trip("skip", &[("place", &lossy), ("why", "link")]);
    }

    #[test]
    fn a_key_that_is_no_identifier_is_left_out() {
        assert_eq!(
            render(
                STAMP,
                "probe",
                &[
                    ("exit", "127"),
                    ("bad key", "x"),
                    ("", "y"),
                    ("1st", "z"),
                    ("é", "w"),
                    ("ms", "2")
                ]
            ),
            "2026-12-17T10:00:00Z probe exit=127 ms=2"
        );
    }

    #[test]
    fn a_long_line_keeps_whole_fields_within_the_bound() {
        let bound = MAX_LOG_LINE_BYTES - 1;
        let long = "x".repeat(1000);
        let spaced = format!("a {}", "y".repeat(2100));
        let fields = [
            ("first", long.as_str()),
            ("second", long.as_str()),
            ("third", spaced.as_str()),
            ("fourth", long.as_str()),
            ("ms", "1"),
        ];
        let line = render(STAMP, "panic", &fields);
        assert!(line.len() <= bound, "{}", line.len());
        let (_, _, parsed) = parse(&line).unwrap();
        let kept: Vec<&str> = parsed.iter().map(|(key, _)| key.as_str()).collect();
        assert_eq!(kept, ["first", "second"]);
        assert_eq!(parsed[1].1, long);

        let prefix = format!("{STAMP} panic text=");
        let exact = "z".repeat(bound - prefix.len());
        assert_eq!(render(STAMP, "panic", &[("text", &exact)]).len(), bound);
        let over = "z".repeat(bound - prefix.len() + 1);
        assert_eq!(
            render(STAMP, "panic", &[("text", &over), ("ms", "1")]),
            format!("{STAMP} panic")
        );
    }

    #[test]
    fn parse_gives_back_stamp_name_and_fields() {
        assert_eq!(
            parse(
                "2026-12-17T10:00:00Z exec failed error=\"Permission denied (os error 13)\" copy=memfd"
            ),
            Some((
                STAMP.to_owned(),
                "exec failed".to_owned(),
                vec![
                    (
                        "error".to_owned(),
                        "Permission denied (os error 13)".to_owned()
                    ),
                    ("copy".to_owned(), "memfd".to_owned()),
                ]
            ))
        );
        assert_eq!(
            parse("s probe stderr=\"\\u0041\\/\\b\\f\\r\" k=v"),
            Some((
                "s".to_owned(),
                "probe".to_owned(),
                vec![
                    ("stderr".to_owned(), "A/\u{8}\u{c}\r".to_owned()),
                    ("k".to_owned(), "v".to_owned()),
                ]
            ))
        );
    }

    #[test]
    fn parse_refuses_what_render_never_writes() {
        for line in [
            "",
            STAMP,
            "2026-12-17T10:00:00Z ",
            "2026-12-17T10:00:00Z copy=written",
            "2026-12-17T10:00:00Z copy path=\"/home/player",
            "2026-12-17T10:00:00Z copy path=\"/home/player\\\"",
            "2026-12-17T10:00:00Z copy path=",
            "2026-12-17T10:00:00Z copy path=a\"b",
            "2026-12-17T10:00:00Z copy path=a\\b",
            "2026-12-17T10:00:00Z copy path=\"a\"b",
            "2026-12-17T10:00:00Z copy path=\"a\\x\"",
            "2026-12-17T10:00:00Z copy path=\"a\nb\"",
            "2026-12-17T10:00:00Z copy path=a\tb",
            "2026-12-17T10:00:00Z copy path=a ms=1 written",
            "2026-12-17T10:00:00Z copy 1path=a",
            "2026-12-17T10:00:00Z copy pa-th=a",
            "2026-12-17T10:00:00Z copy  path=a",
            "2026-12-17T10:00:00Z copy path=a ",
            "2026-12-17T10:00:00Z  copy",
            "2026-12-17T10:00:00Z copy\"x path=a",
            "stamp=1 copy",
        ] {
            assert_eq!(parse(line), None, "{line:?}");
        }
    }
}
