//! The window's startup options, read without opening files or consulting the process's state.

use std::ffi::{OsStr, OsString};
use std::path::{Path, PathBuf};

use crate::privilege::ALLOW_ROOT;

/// The explicit installation folder to open at startup.
pub const DIRECTORY_OPTION: &str = "--directory";
/// Show the expansions, and remember it.
pub const SHOW_EXPANSIONS_OPTION: &str = "--show-expansions";
/// Hide the expansions, and remember it.
pub const HIDE_EXPANSIONS_OPTION: &str = "--hide-expansions";
/// Run the hidden window self-check over temporary folders.
pub const CHECK_WINDOW_OPTION: &str = "--check-window";
/// Debug builds: show one page state over temporary folders.
pub const PREVIEW_OPTION: &str = "--preview";
/// The additional file that receives diagnostic log lines.
pub const DIAGNOSTIC_LOG_OPTION: &str = "--diagnostic-log";
/// Preview only: disable the web view's GPU for paint measurements.
pub const GPU_OFF_OPTION: &str = "--gpu-off";
/// Preview only: measure frames for the given number of seconds.
pub const MEASURE_OPTION: &str = "--measure";
/// Debug builds: print the ids of the page states a preview can show, and exit.
pub const LIST_STATES_OPTION: &str = "--list-states";
/// Debug builds: root a real start's per-user folders under a scratch folder.
pub const USER_FOLDERS_OPTION: &str = "--user-folders";
/// Debug builds, check mode only: make the per-version profile unwritable before the build.
pub const PROFILE_UNWRITABLE_OPTION: &str = "--profile-unwritable";
/// The longest a preview's frames may be measured for, in seconds.
pub const MAX_MEASURE_SECONDS: u32 = 120;

/// An option's prefix, which cannot begin an option's value.
const OPTION_PREFIX: &str = "--";

/// Startup choices and native paths, with no filesystem validation or path rewriting.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct WindowArgs {
    pub directory: Option<PathBuf>,
    /// `Some(true)` shows and remembers the ribbon; `Some(false)` hides and forgets it.
    pub expansions: Option<bool>,
    pub check_window: bool,
    pub preview: Option<String>,
    /// Preview only: the web view without its GPU, for measuring paint.
    pub gpu_off: bool,
    /// Preview only: seconds to measure before reporting and exiting.
    pub measure: Option<u32>,
    /// Print the page states' ids and exit (debug builds).
    pub list_states: bool,
    /// The scratch folder a real start's per-user folders live under (debug builds).
    pub user_folders: Option<PathBuf>,
    /// Check mode only: make the per-version profile unwritable (debug builds).
    pub profile_unwritable: bool,
    pub diagnostic_log: Option<PathBuf>,
    pub allow_root: bool,
    /// Paths given as plain arguments, in the order a file manager passes them.
    pub paths: Vec<PathBuf>,
}

/// An option or value the window cannot accept, kept in full for diagnostic reports.
#[derive(Debug, thiserror::Error)]
#[error("the window does not take {given}")]
pub struct WindowArgsError {
    pub given: Box<str>,
}

impl WindowArgsError {
    /// The stable reason for a window argument refusal.
    pub fn rule(&self) -> &'static str {
        "windowArgs"
    }
}

/// Reads arguments after the program name. `debug_build` is `cfg!(debug_assertions)` in the
/// program; tests supply either value without creating a window.
pub fn parse_window_args(
    args: &[OsString],
    debug_build: bool,
) -> Result<WindowArgs, WindowArgsError> {
    let mut parsed = WindowArgs::default();
    let mut options = Vec::new();
    let mut rest = args.iter().map(OsString::as_os_str);
    while let Some(arg) = rest.next() {
        if !is_option(arg) {
            if arg.is_empty() {
                return Err(refused(arg));
            }
            parsed.paths.push(arg.into());
            continue;
        }
        if options.contains(&arg) {
            return Err(refused(arg));
        }
        options.push(arg);
        match arg.to_str() {
            Some(DIRECTORY_OPTION) => parsed.directory = Some(value(arg, &mut rest)?.into()),
            Some(SHOW_EXPANSIONS_OPTION) if parsed.expansions.is_none() => {
                parsed.expansions = Some(true);
            }
            Some(HIDE_EXPANSIONS_OPTION) if parsed.expansions.is_none() => {
                parsed.expansions = Some(false);
            }
            Some(CHECK_WINDOW_OPTION) => parsed.check_window = true,
            Some(PREVIEW_OPTION) if debug_build => {
                let state = value(arg, &mut rest)?;
                parsed.preview = Some(state.to_str().ok_or_else(|| refused(state))?.into());
            }
            Some(DIAGNOSTIC_LOG_OPTION) => {
                parsed.diagnostic_log = Some(value(arg, &mut rest)?.into());
            }
            Some(GPU_OFF_OPTION) if debug_build => parsed.gpu_off = true,
            Some(MEASURE_OPTION) if debug_build => {
                let seconds = value(arg, &mut rest)?;
                parsed.measure = Some(
                    seconds
                        .to_str()
                        .filter(|text| text.bytes().all(|byte| byte.is_ascii_digit()))
                        .and_then(|text| text.parse().ok())
                        .filter(|seconds| (1..=MAX_MEASURE_SECONDS).contains(seconds))
                        .ok_or_else(|| refused(seconds))?,
                );
            }
            Some(LIST_STATES_OPTION) if debug_build => parsed.list_states = true,
            Some(USER_FOLDERS_OPTION) if debug_build => {
                parsed.user_folders = Some(value(arg, &mut rest)?.into());
            }
            Some(PROFILE_UNWRITABLE_OPTION) if debug_build => parsed.profile_unwritable = true,
            Some(ALLOW_ROOT) => parsed.allow_root = true,
            _ => return Err(refused(arg)),
        }
    }

    // Special runs use their own folders and cannot acquire a real start's paths or switches.
    let allowed: Option<&[&str]> = if parsed.check_window {
        Some(&[
            CHECK_WINDOW_OPTION,
            DIAGNOSTIC_LOG_OPTION,
            PROFILE_UNWRITABLE_OPTION,
        ])
    } else if parsed.preview.is_some() {
        Some(&[
            PREVIEW_OPTION,
            DIAGNOSTIC_LOG_OPTION,
            GPU_OFF_OPTION,
            MEASURE_OPTION,
        ])
    } else if parsed.list_states {
        Some(&[LIST_STATES_OPTION])
    } else {
        None
    };
    if let Some(allowed) = allowed {
        for option in options {
            if !allowed.iter().any(|name| option == *name) {
                return Err(refused(option));
            }
        }
        if let Some(path) = parsed.paths.first() {
            return Err(refused(path.as_os_str()));
        }
    } else if let Some(option) = options.into_iter().find(|option| {
        [GPU_OFF_OPTION, MEASURE_OPTION, PROFILE_UNWRITABLE_OPTION]
            .iter()
            .any(|name| option == name)
    }) {
        return Err(refused(option));
    }
    Ok(parsed)
}

pub fn with_absolute_paths(args: &[OsString], base: &Path, debug_build: bool) -> Vec<OsString> {
    if parse_window_args(args, debug_build).is_err() {
        return args.to_vec();
    }
    let absolute = |value: &OsString| -> OsString {
        let path = Path::new(value);
        if path.is_absolute() {
            value.clone()
        } else {
            base.join(path).into_os_string()
        }
    };
    let mut rewritten = Vec::with_capacity(args.len());
    let mut rest = args.iter();
    while let Some(arg) = rest.next() {
        if !is_option(arg) {
            rewritten.push(absolute(arg));
            continue;
        }
        rewritten.push(arg.clone());
        let path_value = [DIRECTORY_OPTION, DIAGNOSTIC_LOG_OPTION, USER_FOLDERS_OPTION]
            .iter()
            .any(|name| arg == name);
        let plain_value = [PREVIEW_OPTION, MEASURE_OPTION]
            .iter()
            .any(|name| arg == name);
        if let Some(value) = (path_value || plain_value).then(|| rest.next()).flatten() {
            rewritten.push(if path_value {
                absolute(value)
            } else {
                value.clone()
            });
        }
    }
    rewritten
}

fn is_option(arg: &OsStr) -> bool {
    arg.as_encoded_bytes().starts_with(OPTION_PREFIX.as_bytes())
}

fn refused(given: &OsStr) -> WindowArgsError {
    WindowArgsError {
        given: given.to_string_lossy().into_owned().into_boxed_str(),
    }
}

/// A missing value names its option; a bad value keeps what was actually supplied.
fn value<'a>(
    option: &OsStr,
    rest: &mut impl Iterator<Item = &'a OsStr>,
) -> Result<&'a OsStr, WindowArgsError> {
    let value = rest.next().ok_or_else(|| refused(option))?;
    if value.is_empty() || is_option(value) {
        return Err(refused(value));
    }
    Ok(value)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::headless::is_headless;

    /// Every option's valid arguments in a debug build, with the mode it needs alongside it.
    const OPTION_CASES: &[(&str, &[&str], &[&str])] = &[
        (DIRECTORY_OPTION, &["folder"], &[]),
        (SHOW_EXPANSIONS_OPTION, &[], &[]),
        (HIDE_EXPANSIONS_OPTION, &[], &[]),
        (CHECK_WINDOW_OPTION, &[], &[]),
        (PREVIEW_OPTION, &["w1"], &[]),
        (DIAGNOSTIC_LOG_OPTION, &["diagnostic.log"], &[]),
        (GPU_OFF_OPTION, &[], &[PREVIEW_OPTION, "w1"]),
        (MEASURE_OPTION, &["20"], &[PREVIEW_OPTION, "w1"]),
        (LIST_STATES_OPTION, &[], &[]),
        (USER_FOLDERS_OPTION, &["scratch"], &[]),
        (PROFILE_UNWRITABLE_OPTION, &[], &[CHECK_WINDOW_OPTION]),
        (ALLOW_ROOT, &[], &[]),
    ];

    /// The largest error value returned without boxing the whole error.
    const MOST_ERROR_BYTES: usize = 128;

    fn parse(args: &[&str], debug_build: bool) -> Result<WindowArgs, WindowArgsError> {
        parse_window_args(
            &args.iter().map(OsString::from).collect::<Vec<_>>(),
            debug_build,
        )
    }

    fn strings(args: &[&str]) -> Vec<OsString> {
        args.iter().map(OsString::from).collect()
    }

    #[cfg(unix)]
    #[test]
    fn relative_paths_become_absolute_in_their_places() {
        let base = Path::new("/home/deck/Downloads");
        let args = strings(&[
            "--directory",
            "Games/Gauntlet",
            "--diagnostic-log",
            "/tmp/report.log",
            "--user-folders",
            "scratch",
            "disc.iso",
            "--show-expansions",
            "/media/n64.z64",
        ]);
        assert_eq!(
            with_absolute_paths(&args, base, true),
            strings(&[
                "--directory",
                "/home/deck/Downloads/Games/Gauntlet",
                "--diagnostic-log",
                "/tmp/report.log",
                "--user-folders",
                "/home/deck/Downloads/scratch",
                "/home/deck/Downloads/disc.iso",
                "--show-expansions",
                "/media/n64.z64",
            ])
        );
        let preview = strings(&[
            "--preview",
            "w1",
            "--measure",
            "20",
            "--diagnostic-log",
            "r",
        ]);
        assert_eq!(
            with_absolute_paths(&preview, base, true),
            strings(&[
                "--preview",
                "w1",
                "--measure",
                "20",
                "--diagnostic-log",
                "/home/deck/Downloads/r",
            ])
        );
    }

    #[test]
    fn refused_arguments_pass_unchanged() {
        let base = Path::new("base");
        for args in [
            strings(&["--after-update", "4242"]),
            strings(&["--after-game", "7"]),
            strings(&["--preview", "w1"]),
            strings(&["--directory"]),
            strings(&["--bogus", "relative"]),
        ] {
            assert_eq!(with_absolute_paths(&args, base, false), args);
        }
    }

    fn assert_refused_together(first: &[&str], second: &[&str]) {
        for args in [[first, second].concat(), [second, first].concat()] {
            assert!(parse(&args, true).is_err(), "{args:?}");
        }
    }

    #[test]
    fn each_option_parses() {
        for debug_build in [false, true] {
            assert_eq!(parse(&[], debug_build).unwrap(), WindowArgs::default());
            assert_eq!(
                parse(
                    &[
                        "first.iso",
                        DIRECTORY_OPTION,
                        "folder",
                        SHOW_EXPANSIONS_OPTION,
                        DIAGNOSTIC_LOG_OPTION,
                        "diagnostic.log",
                        ALLOW_ROOT,
                        "second.iso",
                    ],
                    debug_build,
                )
                .unwrap(),
                WindowArgs {
                    directory: Some("folder".into()),
                    expansions: Some(true),
                    diagnostic_log: Some("diagnostic.log".into()),
                    allow_root: true,
                    paths: vec!["first.iso".into(), "second.iso".into()],
                    ..WindowArgs::default()
                }
            );
            assert_eq!(
                parse(&[HIDE_EXPANSIONS_OPTION], debug_build)
                    .unwrap()
                    .expansions,
                Some(false)
            );
        }
        for (option, values, required) in OPTION_CASES {
            let args = [*required, &[*option], *values].concat();
            assert!(parse(&args, true).is_ok(), "{args:?}");
        }
    }

    #[test]
    fn each_option_is_accepted_at_most_once() {
        for (option, values, required) in OPTION_CASES {
            let args = [*required, &[*option], *values, &[*option], *values].concat();
            assert!(parse(&args, true).is_err(), "{args:?}");
        }
    }

    #[test]
    fn show_and_hide_are_exclusive() {
        assert_refused_together(&[SHOW_EXPANSIONS_OPTION], &[HIDE_EXPANSIONS_OPTION]);
    }

    #[test]
    fn check_window_takes_only_a_log_and_the_unwritable_profile() {
        for debug_build in [false, true] {
            assert_eq!(
                parse(
                    &[CHECK_WINDOW_OPTION, DIAGNOSTIC_LOG_OPTION, "check.log"],
                    debug_build
                )
                .unwrap(),
                WindowArgs {
                    check_window: true,
                    diagnostic_log: Some("check.log".into()),
                    ..WindowArgs::default()
                }
            );
        }
        assert_eq!(
            parse(
                &[
                    PROFILE_UNWRITABLE_OPTION,
                    DIAGNOSTIC_LOG_OPTION,
                    "check.log",
                    CHECK_WINDOW_OPTION
                ],
                true
            )
            .unwrap(),
            WindowArgs {
                check_window: true,
                profile_unwritable: true,
                diagnostic_log: Some("check.log".into()),
                ..WindowArgs::default()
            }
        );
        for (option, values, _) in OPTION_CASES {
            if ![
                CHECK_WINDOW_OPTION,
                DIAGNOSTIC_LOG_OPTION,
                PROFILE_UNWRITABLE_OPTION,
            ]
            .contains(option)
            {
                assert_refused_together(&[CHECK_WINDOW_OPTION], &[&[*option], *values].concat());
            }
        }
        assert_refused_together(&[CHECK_WINDOW_OPTION], &["file.iso"]);
        assert!(parse(&[PROFILE_UNWRITABLE_OPTION], true).is_err());
    }

    #[test]
    fn payload_is_refused_in_the_window() {
        for debug_build in [false, true] {
            for args in [
                vec!["--payload", "runtime.zip"],
                vec![CHECK_WINDOW_OPTION, "--payload", "runtime.zip"],
                vec![PREVIEW_OPTION, "w1", "--payload", "runtime.zip"],
            ] {
                assert!(parse(&args, debug_build).is_err(), "{args:?}");
            }
        }
    }

    #[test]
    fn preview_takes_gpu_off_and_a_bounded_measure() {
        assert_eq!(MAX_MEASURE_SECONDS, 120);
        for seconds in [1, 20, MAX_MEASURE_SECONDS] {
            let seconds_text = seconds.to_string();
            for args in [
                vec![
                    PREVIEW_OPTION,
                    "w3-install",
                    GPU_OFF_OPTION,
                    MEASURE_OPTION,
                    &seconds_text,
                    DIAGNOSTIC_LOG_OPTION,
                    "measure.log",
                ],
                vec![
                    DIAGNOSTIC_LOG_OPTION,
                    "measure.log",
                    MEASURE_OPTION,
                    &seconds_text,
                    GPU_OFF_OPTION,
                    PREVIEW_OPTION,
                    "w3-install",
                ],
            ] {
                assert_eq!(
                    parse(&args, true).unwrap(),
                    WindowArgs {
                        preview: Some("w3-install".into()),
                        gpu_off: true,
                        measure: Some(seconds),
                        diagnostic_log: Some("measure.log".into()),
                        ..WindowArgs::default()
                    }
                );
            }
        }
        for seconds in [
            "0",
            "121",
            "4294967296",
            "-1",
            "+1",
            "1.5",
            "1e1",
            " 1",
            "1 ",
            "one",
            "١",
        ] {
            assert!(
                parse(&[PREVIEW_OPTION, "w1", MEASURE_OPTION, seconds], true).is_err(),
                "{seconds}"
            );
        }
        for (option, values, _) in OPTION_CASES {
            if ![
                PREVIEW_OPTION,
                DIAGNOSTIC_LOG_OPTION,
                GPU_OFF_OPTION,
                MEASURE_OPTION,
            ]
            .contains(option)
            {
                assert_refused_together(&[PREVIEW_OPTION, "w1"], &[&[*option], *values].concat());
            }
        }
        assert_refused_together(&[PREVIEW_OPTION, "w1"], &["file.iso"]);
    }

    #[test]
    fn gpu_off_and_measure_are_refused_outside_preview() {
        for extra in [vec![GPU_OFF_OPTION], vec![MEASURE_OPTION, "20"]] {
            assert!(parse(&extra, true).is_err(), "{extra:?}");
            for args in [
                vec![DIRECTORY_OPTION, "folder"],
                vec![CHECK_WINDOW_OPTION],
                vec![LIST_STATES_OPTION],
                vec![USER_FOLDERS_OPTION, "scratch"],
            ] {
                assert_refused_together(&args, &extra);
            }
        }
    }

    #[test]
    fn list_states_takes_nothing_else() {
        assert_eq!(
            parse(&[LIST_STATES_OPTION], true).unwrap(),
            WindowArgs {
                list_states: true,
                ..WindowArgs::default()
            }
        );
        for (option, values, _) in OPTION_CASES {
            assert_refused_together(&[LIST_STATES_OPTION], &[&[*option], *values].concat());
        }
        assert_refused_together(&[LIST_STATES_OPTION], &["file.iso"]);
        assert!(parse(&[PREVIEW_OPTION, "--list"], true).is_err());
    }

    #[test]
    fn user_folders_go_with_a_plain_start_only() {
        for expansion in [SHOW_EXPANSIONS_OPTION, HIDE_EXPANSIONS_OPTION] {
            let args = [
                USER_FOLDERS_OPTION,
                "scratch",
                "one.iso",
                DIRECTORY_OPTION,
                "folder",
                expansion,
                ALLOW_ROOT,
                DIAGNOSTIC_LOG_OPTION,
                "diagnostic.log",
                "two.iso",
            ];
            assert_eq!(
                parse(&args, true).unwrap(),
                WindowArgs {
                    directory: Some("folder".into()),
                    expansions: Some(expansion == SHOW_EXPANSIONS_OPTION),
                    user_folders: Some("scratch".into()),
                    diagnostic_log: Some("diagnostic.log".into()),
                    allow_root: true,
                    paths: vec!["one.iso".into(), "two.iso".into()],
                    ..WindowArgs::default()
                }
            );
        }
        for args in [
            vec![CHECK_WINDOW_OPTION],
            vec![PREVIEW_OPTION, "w1"],
            vec![LIST_STATES_OPTION],
            vec![PROFILE_UNWRITABLE_OPTION],
        ] {
            assert_refused_together(&[USER_FOLDERS_OPTION, "scratch"], &args);
        }
    }

    #[test]
    fn the_debug_options_are_refused_in_a_release_build() {
        for args in [
            vec![PREVIEW_OPTION, "w1"],
            vec![PREVIEW_OPTION, "w1", GPU_OFF_OPTION],
            vec![PREVIEW_OPTION, "w1", MEASURE_OPTION, "20"],
            vec![LIST_STATES_OPTION],
            vec![USER_FOLDERS_OPTION, "scratch"],
            vec![CHECK_WINDOW_OPTION, PROFILE_UNWRITABLE_OPTION],
        ] {
            assert!(parse(&args, true).is_ok(), "{args:?}");
            assert!(parse(&args, false).is_err(), "{args:?}");
        }
        assert!(parse(&[GPU_OFF_OPTION], false).is_err());
        assert!(parse(&[MEASURE_OPTION, "20"], false).is_err());
        assert!(parse(&[PROFILE_UNWRITABLE_OPTION], false).is_err());
    }

    #[test]
    fn paths_are_kept_in_order() {
        let first = OsString::from("../Player ä/first image.iso");
        let second = not_unicode();
        let args = [
            first.clone(),
            DIRECTORY_OPTION.into(),
            second.clone(),
            second.clone(),
            DIAGNOSTIC_LOG_OPTION.into(),
            second.clone(),
            USER_FOLDERS_OPTION.into(),
            second.clone(),
            first.clone(),
        ];
        let parsed = parse_window_args(&args, true).unwrap();
        assert_eq!(parsed.directory.unwrap().as_os_str(), second);
        assert_eq!(parsed.user_folders.unwrap().as_os_str(), second);
        assert_eq!(parsed.diagnostic_log.unwrap().as_os_str(), second);
        let paths: Vec<_> = parsed.paths.iter().map(|path| path.as_os_str()).collect();
        assert_eq!(paths, [&first, &second, &first]);
    }

    #[test]
    fn values_must_be_present_nonempty_and_not_options() {
        for (option, values, required) in OPTION_CASES {
            if values.is_empty() {
                continue;
            }
            let args = [*required, &[*option]].concat();
            assert!(parse(&args, true).is_err(), "{args:?}");
            for bad in ["", "--", "--unknown", DIAGNOSTIC_LOG_OPTION] {
                let args = [args.as_slice(), &[bad]].concat();
                assert!(parse(&args, true).is_err(), "{args:?}");
            }
        }
        assert!(parse(&[""], true).is_err());
        assert!(parse_window_args(&[PREVIEW_OPTION.into(), not_unicode()], true).is_err());
        assert!(
            parse_window_args(
                &[
                    PREVIEW_OPTION.into(),
                    "w1".into(),
                    MEASURE_OPTION.into(),
                    not_unicode()
                ],
                true
            )
            .is_err()
        );
    }

    #[test]
    fn unknown_options_and_other_option_forms_are_refused() {
        for args in [
            vec!["--unknown"],
            vec!["--"],
            vec!["--Directory", "folder"],
            vec!["--directory=folder"],
            vec!["--preview=w1"],
            vec!["--list"],
            vec!["--version"],
            vec!["--inspect", "folder"],
            vec!["--after-update", "42"],
        ] {
            for debug_build in [false, true] {
                assert!(parse(&args, debug_build).is_err(), "{args:?}");
            }
        }
        let mut option = OsString::from("--unknown-");
        option.push(not_unicode());
        assert!(parse_window_args(&[option], true).is_err());
    }

    #[test]
    fn no_window_option_names_a_headless_mode() {
        for (option, values, required) in OPTION_CASES {
            assert!(!is_headless(&[OsString::from(option)]), "{option}");
            let args = [*required, &[*option], *values].concat();
            assert!(
                !is_headless(&args.iter().map(OsString::from).collect::<Vec<_>>()),
                "{args:?}"
            );
        }
    }

    #[test]
    fn argument_errors_are_small_and_keep_the_full_diagnostic() {
        assert!(std::mem::size_of::<WindowArgsError>() <= MOST_ERROR_BYTES);
        let given = format!("--{}", "unknown-ä".repeat(MOST_ERROR_BYTES));
        let error = parse(&[&given], true).unwrap_err();
        assert_eq!(error.given.as_ref(), given);
        assert_eq!(error.rule(), "windowArgs");
        assert_eq!(
            error.to_string(),
            format!("the window does not take {given}")
        );
        assert!(std::error::Error::source(&error).is_none());
    }

    #[cfg(unix)]
    fn not_unicode() -> OsString {
        use std::os::unix::ffi::OsStringExt;
        OsString::from_vec(b"native-\xff.iso".to_vec())
    }

    #[cfg(windows)]
    fn not_unicode() -> OsString {
        use std::os::windows::ffi::OsStringExt;
        OsString::from_wide(&[0x006e, 0xd800, 0x002e, 0x0069, 0x0073, 0x006f])
    }
}
