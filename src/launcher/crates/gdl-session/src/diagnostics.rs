//! Copyable technical details from captured session values, with personal path components hidden.

use std::ffi::OsString;
use std::fmt::Write;
use std::path::Path;

use gdl_install::Inspection;
use serde_json::Value;

use crate::headless::shown;
use crate::log::DIAGNOSTIC_TAIL_LINES;
use crate::session::LauncherView;
use crate::web_engine_env::{Assignment, applied_line};

/// Facts already gathered by the session; formatting them performs no filesystem or system read.
pub struct Details<'a> {
    pub launcher: &'a LauncherView,
    pub os: &'a str,
    pub architecture: &'a str,
    pub windows_build: Option<u32>,
    pub home: &'a Path,
    pub environment: &'a [(OsString, OsString)],
    pub web_engine_defaults: &'a [Assignment],
    pub inspection: Option<&'a Inspection>,
    pub last_error: Option<&'a Value>,
    pub log_tail: &'a [String],
}

/// Builds the diagnostic text from the supplied snapshot, sanitizing every included field.
pub fn details(facts: &Details<'_>) -> String {
    let mut text = String::new();
    field(&mut text, "Launcher version", &facts.launcher.version);
    field(
        &mut text,
        "Launcher commit",
        facts.launcher.commit.unwrap_or("unknown"),
    );
    field(
        &mut text,
        "Launcher platform",
        facts.launcher.platform.unwrap_or("unknown"),
    );
    field(&mut text, "OS", facts.os);
    field(&mut text, "Architecture", facts.architecture);
    if let Some(build) = facts.windows_build {
        field(&mut text, "Windows build", &build.to_string());
    }
    field(
        &mut text,
        "Web engine",
        facts.launcher.web_engine.as_deref().unwrap_or("unknown"),
    );
    if let Some(applied) = applied_line(facts.web_engine_defaults) {
        writeln!(&mut text, "{applied}").expect("writing to a string");
    }
    if let Some(inspection) = facts.inspection {
        field(&mut text, "Folder", &inspection.path);
        field(&mut text, "Folder state", inspection.state.as_str());
        field(
            &mut text,
            "Game version",
            inspection
                .installation
                .as_ref()
                .map_or("unknown", |installed| &installed.version),
        );
    }
    let windows = facts.os.eq_ignore_ascii_case("windows");
    let mut variables: Vec<_> = facts
        .environment
        .iter()
        .filter_map(|(name, value)| {
            let name = name.to_string_lossy();
            let web_engine = WEB_ENGINE_PREFIXES.iter().any(|wanted| {
                if windows {
                    name.get(..wanted.len())
                        .is_some_and(|prefix| prefix.eq_ignore_ascii_case(wanted))
                } else {
                    name.starts_with(wanted)
                }
            });
            web_engine.then(|| (name, value.to_string_lossy()))
        })
        .collect();
    variables.sort();
    for (name, value) in variables {
        field(&mut text, &name, &value);
    }
    if let Some(error) = facts.last_error {
        for (key, label) in [
            ("code", "Last error code"),
            ("rule", "Last error rule"),
            ("detail", "Last error detail"),
        ] {
            if let Some(value) = error.get(key).and_then(Value::as_str) {
                field(&mut text, label, value);
            }
        }
    }
    if !facts.log_tail.is_empty() {
        text.push_str("Launcher log:\n");
        let start = facts.log_tail.len().saturating_sub(DIAGNOSTIC_TAIL_LINES);
        for line in &facts.log_tail[start..] {
            writeln!(&mut text, "{line}").expect("writing to a string");
        }
    }
    redacted(&text, facts.home, facts.environment, windows)
}

pub fn sanitized(text: &str, home: &Path, environment: &[(OsString, OsString)]) -> String {
    redacted(text, home, environment, cfg!(windows))
}

fn redacted(
    text: &str,
    home: &Path,
    environment: &[(OsString, OsString)],
    windows: bool,
) -> String {
    let user_variable = if windows { "USERNAME" } else { "USER" };
    let user = environment.iter().find_map(|(name, value)| {
        let name = name.to_string_lossy();
        let matches = if windows {
            name.eq_ignore_ascii_case(user_variable)
        } else {
            name == user_variable
        };
        matches.then(|| value.to_string_lossy())
    });
    sanitize(text, &shown(home), user.as_deref(), windows)
}

/// The web-view environment is relevant to startup without exposing unrelated variables.
const WEB_ENGINE_PREFIXES: [&str; 3] = ["WEBVIEW2_", "WEBKIT_", "__NV_"];

fn field(text: &mut String, label: &str, value: &str) {
    writeln!(text, "{label}: {value}").expect("writing to a string");
}

/// Recognizes both separators in diagnostic paths, including paths quoted in a JSON log entry.
fn separator(character: char) -> bool {
    matches!(character, '/' | '\\')
}

fn path_end(character: char) -> bool {
    character.is_whitespace() || matches!(character, '\'' | '"' | ')' | ']' | '}' | ',' | ';' | ':')
}

fn path_start(character: char) -> bool {
    character.is_whitespace() || matches!(character, '\'' | '"' | '(' | '[' | '{' | '=' | ':')
}

/// Keeps the original byte boundary when Unicode casing changes the length of a path component.
fn matching_prefix(text: &str, expected: &str, windows: bool) -> Option<usize> {
    if !windows || expected.is_empty() {
        return text.strip_prefix(expected).map(|_| expected.len());
    }
    let mut characters = text.char_indices();
    let mut end = 0;
    for expected in expected.chars() {
        let (at, character) = characters.next()?;
        if character != expected
            && !character.to_uppercase().eq(expected.to_uppercase())
            && !character.to_lowercase().eq(expected.to_lowercase())
        {
            return None;
        }
        end = at + character.len_utf8();
    }
    Some(end)
}

/// Replaces complete home prefixes before hiding the account name in any remaining path.
fn sanitize(text: &str, home: &str, user: Option<&str>, windows: bool) -> String {
    let home = home.trim_end_matches(separator);
    let mut homes = vec![home.to_owned()];
    if windows && !home.is_empty() {
        let backslashes = home.replace('/', "\\");
        let verbatim = backslashes.strip_prefix(r"\\").map_or_else(
            || format!(r"\\?\{backslashes}"),
            |tail| format!(r"\\?\UNC\{tail}"),
        );
        homes.push(home.replace('\\', "/"));
        homes.push(verbatim.clone());
        homes.push(backslashes.clone());
        homes.push(backslashes.replace('\\', "\\\\"));
        homes.push(verbatim.replace('\\', "\\\\"));
    }
    homes.sort_by_key(|home| std::cmp::Reverse(home.len()));
    homes.dedup();
    let mut hidden = String::new();
    let mut at = 0;
    while at < text.len() {
        let rest = &text[at..];
        let before = text[..at].chars().next_back();
        let home_end = before.is_none_or(path_start).then(|| {
            homes
                .iter()
                .filter(|home| !home.is_empty())
                .find_map(|home| {
                    let end = matching_prefix(rest, home, windows)?;
                    rest[end..]
                        .chars()
                        .next()
                        .is_none_or(|next| separator(next) || path_end(next))
                        .then_some(end)
                })
        });
        if let Some(Some(end)) = home_end {
            hidden.push('~');
            at += end;
        } else {
            let next = rest.chars().next().expect("not at the end");
            hidden.push(next);
            at += next.len_utf8();
        }
    }
    let Some(user) = user.filter(|user| !user.is_empty() && !user.contains(separator)) else {
        return hidden;
    };
    let mut result = String::new();
    let mut at = 0;
    while at < hidden.len() {
        let rest = &hidden[at..];
        let before = hidden[..at].chars().next_back();
        let end = matching_prefix(rest, user, windows);
        let after = end.and_then(|end| rest[end..].chars().next());
        let path_component = before.is_some_and(separator)
            || (before.is_none_or(path_start) && after.is_some_and(separator));
        if let Some(end) = end.filter(|_| {
            path_component && after.is_none_or(|next| separator(next) || path_end(next))
        }) {
            result.push_str("<user>");
            at += end;
        } else {
            let next = rest.chars().next().expect("not at the end");
            result.push(next);
            at += next.len_utf8();
        }
    }
    result
}

#[cfg(test)]
mod tests {
    use gdl_install::{Access, FolderState, InstallationSummary, Relation};
    use gdl_release::Platform;
    use serde_json::json;

    use super::*;

    fn launcher() -> LauncherView {
        LauncherView {
            version: "1.0.1".into(),
            commit: Some("0123456789abcdef"),
            platform: Some("windows-x64"),
            web_engine: Some("WebView2 120.0.2210.61".into()),
            features: &[],
            automatic_updates: true,
        }
    }

    fn facts(launcher: &LauncherView) -> Details<'_> {
        Details {
            launcher,
            os: "windows",
            architecture: "x86_64",
            windows_build: Some(19045),
            home: Path::new(r"C:\Users\Player"),
            environment: &[],
            web_engine_defaults: &[],
            inspection: None,
            last_error: None,
            log_tail: &[],
        }
    }

    #[test]
    fn the_snapshot_names_the_build_system_folder_and_error() {
        let launcher = launcher();
        let inspection = Inspection {
            path: r"C:\Users\Player\Games\Gauntlet Dark Legacy".into(),
            state: FolderState::NewerLauncher,
            detail: Some("not part of the requested diagnostic fields".into()),
            alpha_markers: Vec::new(),
            journals: Vec::new(),
            cleanup_pending: false,
            expansion_jobs: Vec::new(),
            unknown_names: Vec::new(),
            installation: Some(InstallationSummary {
                version: "1.0.2".into(),
                commit: "game-commit".into(),
                platform: Platform::WindowsX64,
                disc: None,
                disc_revision: None,
                launcher: "1.0.1".into(),
                relation: Relation::Older,
                access: Access::ReadOnly,
            }),
        };
        let error = json!({
            "code": "folder.links", "rule": "links",
            "detail": r"C:\Users\Player\game is a link",
            "unrelated": "not copied",
        });
        let mut facts = facts(&launcher);
        facts.inspection = Some(&inspection);
        facts.last_error = Some(&error);
        assert_eq!(
            details(&facts),
            concat!(
                "Launcher version: 1.0.1\n",
                "Launcher commit: 0123456789abcdef\n",
                "Launcher platform: windows-x64\n",
                "OS: windows\nArchitecture: x86_64\nWindows build: 19045\n",
                "Web engine: WebView2 120.0.2210.61\n",
                "Folder: ~\\Games\\Gauntlet Dark Legacy\n",
                "Folder state: newerLauncher\nGame version: 1.0.2\n",
                "Last error code: folder.links\nLast error rule: links\n",
                "Last error detail: ~\\game is a link\n",
            )
        );
    }

    #[test]
    fn diagnostics_hide_the_home_and_the_user_name() {
        for (windows, home, user, text, expected) in [
            (
                false,
                "/home/alice",
                "alice",
                "/home/alice/game /srv/alice/log",
                "~/game /srv/<user>/log",
            ),
            (
                false,
                "/home/älice",
                "älice",
                "/home/älice /srv/älice/file",
                "~ /srv/<user>/file",
            ),
            (
                true,
                r"C:\Users\Player",
                "Player",
                r"C:\Users\Player\game D:\Player\log",
                r"~\game D:\<user>\log",
            ),
            (
                true,
                r"C:\Users\Player",
                "Player",
                r"c:/users/player/game D:/PLAYER/log",
                "~/game D:/<user>/log",
            ),
            (
                true,
                r"C:\Users\Player",
                "Player",
                r"\\?\C:\Users\Player\game",
                r"~\game",
            ),
            (
                true,
                r"C:\Users\Player",
                "Player",
                r#"{"path":"C:\\Users\\Player\\game"}"#,
                r#"{"path":"~\\game"}"#,
            ),
            (
                false,
                "/home/alice",
                "alice",
                "alice /srv/malice /home/alice2 /srv/alice.txt",
                "alice /srv/malice /home/alice2 /srv/alice.txt",
            ),
            (
                false,
                "/home/alice",
                "alice",
                "'/srv/alice' /srv/alice",
                "'/srv/<user>' /srv/<user>",
            ),
            (
                false,
                "/home/alice",
                "alice",
                "alice/log alice was here",
                "<user>/log alice was here",
            ),
            (
                true,
                r"C:\Users\Player",
                "Player",
                r"Player\log D:\Player2\log",
                r"<user>\log D:\Player2\log",
            ),
            (
                true,
                r"\\server\share\Player Name",
                "Player Name",
                r"\\server\share\Player Name\game",
                r"~\game",
            ),
            (
                true,
                r"\\server\share\Player Name",
                "Player Name",
                "//server/share/Player Name/game",
                "~/game",
            ),
            (
                true,
                r"\\server\share\Player Name",
                "Player Name",
                r"\\?\UNC\server\share\Player Name\game",
                r"~\game",
            ),
            (
                true,
                r"\\server\share\Player Name",
                "Player Name",
                r#"{"path":"\\\\?\\UNC\\server\\share\\Player Name\\game"}"#,
                r#"{"path":"~\\game"}"#,
            ),
        ] {
            assert_eq!(sanitize(text, home, Some(user), windows), expected);
        }
        assert_eq!(sanitize("unchanged", "", Some(""), false), "unchanged");
    }

    #[test]
    fn sanitized_text_hides_this_systems_home_and_user() {
        let (home, environment, text, expected) = if cfg!(windows) {
            (
                r"C:\Users\Player",
                [
                    (OsString::from("username"), OsString::from("Player")),
                    (OsString::from("USER"), OsString::from("other")),
                ],
                "log=C:\\Users\\Player\\AppData\\entry.log\nsaves=D:\\Player\\saves other",
                "log=~\\AppData\\entry.log\nsaves=D:\\<user>\\saves other",
            )
        } else {
            (
                "/home/player",
                [
                    (OsString::from("USER"), OsString::from("player")),
                    (OsString::from("USERNAME"), OsString::from("other")),
                ],
                "log=/home/player/.local/state/entry.log\nsaves=/mnt/player/saves other",
                "log=~/.local/state/entry.log\nsaves=/mnt/<user>/saves other",
            )
        };
        assert_eq!(sanitized(text, Path::new(home), &environment), expected);
        assert_eq!(sanitized(text, Path::new(home), &[]).lines().count(), 2);
        assert!(!sanitized(text, Path::new(home), &[]).contains(home));
    }

    #[test]
    fn windows_unicode_case_aliases_hide_home_and_account_components() {
        for (home, user, text, expected) in [
            (
                r"C:\Users\Älice",
                "Älice",
                r"c:\users\älice\game D:\backups\älice\save",
                r"~\game D:\backups\<user>\save",
            ),
            (
                r"C:\Users\Älice",
                "Älice",
                r#"{"home":"c:\\users\\älice\\game","copy":"D:\\älice\\save"}"#,
                r#"{"home":"~\\game","copy":"D:\\<user>\\save"}"#,
            ),
            (
                r"C:\Users\Älice",
                "Älice",
                r"\\?\c:\users\älice\game D:/backups/ÄLICE/save",
                r"~\game D:/backups/<user>/save",
            ),
            (
                r"\\server\share\Älice",
                "Älice",
                r#"{"home":"\\\\?\\unc\\SERVER\\SHARE\\älice\\game"}"#,
                r#"{"home":"~\\game"}"#,
            ),
            (
                r"C:\Users\ılice",
                "ılice",
                r"C:\Users\ILICE\game D:\ILICE\save",
                r"~\game D:\<user>\save",
            ),
            (
                r"C:\Users\Ilice",
                "Ilice",
                r"C:\Users\ılice\game D:\ılice\save",
                r"~\game D:\<user>\save",
            ),
            (
                r"C:\Users\IẞK",
                "IẞK",
                r"C:\Users\ıßK\game D:\ıßK\save",
                r"~\game D:\<user>\save",
            ),
        ] {
            assert_eq!(sanitize(text, home, Some(user), true), expected);
        }
    }

    #[test]
    fn unicode_redaction_keeps_component_boundaries_and_unix_case() {
        assert_eq!(
            sanitize(
                r"c:\users\älice2\game D:\älice.txt älice was here älice\game",
                r"C:\Users\Älice",
                Some("Älice"),
                true,
            ),
            r"c:\users\älice2\game D:\älice.txt älice was here <user>\game",
        );
        assert_eq!(
            sanitize(
                "/home/älice/game /srv/älice/save /home/Älice/game /srv/Älice/save",
                "/home/Älice",
                Some("Älice"),
                false,
            ),
            "/home/älice/game /srv/älice/save ~/game /srv/<user>/save",
        );
    }

    #[test]
    fn diagnostics_list_the_webview2_variables() {
        let launcher = launcher();
        let environment = [
            ("USERNAME".into(), "Player".into()),
            (
                "WEBVIEW2_USER_DATA_FOLDER".into(),
                r"C:\Users\Player\profile".into(),
            ),
            (
                "WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS".into(),
                "--disable-gpu".into(),
            ),
            (
                "webview2_browser_executable_folder".into(),
                r"D:\Player\runtime".into(),
            ),
            ("WEBVIEW2_EMPTY".into(), "".into()),
            ("WEBVIEW2".into(), "not prefixed".into()),
            ("UNRELATED_SECRET".into(), "not copied".into()),
        ];
        let mut facts = facts(&launcher);
        facts.environment = &environment;
        let text = details(&facts);
        assert!(text.contains("WEBVIEW2_USER_DATA_FOLDER: ~\\profile\n"));
        assert!(text.contains("WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: --disable-gpu\n"));
        assert!(text.contains("webview2_browser_executable_folder: D:\\<user>\\runtime\n"));
        assert!(text.contains("WEBVIEW2_EMPTY: \n"));
        assert!(!text.contains("USERNAME"));
        assert!(!text.contains("UNRELATED_SECRET"));
        assert!(!text.contains("not copied"));
        assert!(!text.contains("not prefixed"));
    }

    #[test]
    fn diagnostics_list_the_webkit_and_nvidia_variables_and_the_applied_defaults() {
        let mut launcher = launcher();
        launcher.platform = Some("linux-x64");
        launcher.web_engine = Some("2.50.4".into());
        let environment = [
            ("USER".into(), "player".into()),
            ("WEBKIT_DISABLE_COMPOSITING_MODE".into(), "1".into()),
            (
                "WEBKIT_INSPECTOR_SERVER".into(),
                "/home/player/inspector".into(),
            ),
            ("__NV_PRIME_RENDER_OFFLOAD".into(), "1".into()),
            ("webkit_disable_dmabuf_renderer".into(), "1".into()),
            ("XDG_SESSION_TYPE".into(), "wayland".into()),
            ("NV_UNRELATED".into(), "not copied".into()),
        ];
        let applied = [("__NV_DISABLE_EXPLICIT_SYNC", "1")];
        let mut facts = facts(&launcher);
        facts.os = "linux";
        facts.windows_build = None;
        facts.home = Path::new("/home/player");
        facts.environment = &environment;
        facts.web_engine_defaults = &applied;
        assert_eq!(
            details(&facts),
            concat!(
                "Launcher version: 1.0.1\n",
                "Launcher commit: 0123456789abcdef\n",
                "Launcher platform: linux-x64\n",
                "OS: linux\nArchitecture: x86_64\n",
                "Web engine: 2.50.4\n",
                "Web engine defaults: __NV_DISABLE_EXPLICIT_SYNC=1\n",
                "WEBKIT_DISABLE_COMPOSITING_MODE: 1\n",
                "WEBKIT_INSPECTOR_SERVER: ~/inspector\n",
                "__NV_PRIME_RENDER_OFFLOAD: 1\n",
            )
        );
        facts.web_engine_defaults = &[];
        assert!(!details(&facts).contains("Web engine defaults"));
    }

    #[test]
    fn the_last_fifty_lines_are_sanitized_and_kept_in_order() {
        let launcher = launcher();
        let tail: Vec<_> = (0..60)
            .map(|i| format!("line {i}: /home/player/game"))
            .collect();
        let environment = [("USER".into(), "player".into())];
        let mut facts = facts(&launcher);
        facts.os = "linux";
        facts.windows_build = None;
        facts.home = Path::new("/home/player");
        facts.environment = &environment;
        facts.log_tail = &tail;
        let text = details(&facts);
        assert!(!text.contains("Windows build:"));
        assert!(!text.contains("line 9:"));
        assert!(text.contains("Launcher log:\nline 10: ~/game\n"));
        assert!(text.ends_with("line 59: ~/game\n"));
        assert!(!text.contains("/home/player"));
    }

    #[test]
    fn absent_or_malformed_optional_values_need_no_live_system_read() {
        let mut launcher = launcher();
        launcher.commit = None;
        launcher.platform = None;
        launcher.web_engine = None;
        for error in [
            json!(null),
            json!("bad"),
            json!({"code": [], "rule": 2, "detail": {}}),
        ] {
            let mut facts = facts(&launcher);
            facts.last_error = Some(&error);
            let text = details(&facts);
            assert!(text.contains("Launcher commit: unknown\n"));
            assert!(text.contains("Launcher platform: unknown\n"));
            assert!(text.contains("Web engine: unknown\n"));
            assert!(!text.contains("Last error"));
            assert!(!text.contains("Folder:"));
            assert!(!text.contains("Launcher log:"));
        }
    }
}
