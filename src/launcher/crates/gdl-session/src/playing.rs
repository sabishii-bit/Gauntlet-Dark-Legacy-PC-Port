use std::ffi::OsString;
use std::io::Write;
use std::path::Path;

use gdl_install::{GameProcess, InstallFolder, LaunchOptions, launch};
use gdl_release::Version;

use crate::codes::Report;
use crate::error::LauncherError;
use crate::headless::{Build, refuse, reported, running_version};

pub(crate) fn play_mode(
    folder: &Path,
    build: &Build<'_>,
    out: &mut dyn Write,
    err: &mut dyn Write,
) -> u8 {
    let environment: Vec<(OsString, OsString)> = std::env::vars_os().collect();
    match started(folder, &running_version(build), &environment) {
        Ok(game) => reported(out, &format!("game {}\n", game.id())),
        Err(problem) => refuse(
            err,
            Report::Error(problem.code),
            problem.rule,
            &problem.detail,
        ),
    }
}

fn started(
    folder: &Path,
    running: &Version,
    environment: &[(OsString, OsString)],
) -> Result<GameProcess, LauncherError> {
    let folder = InstallFolder::at(folder).map_err(|error| LauncherError::folder(&error))?;
    launch(
        &folder,
        running,
        &LaunchOptions { capture: true },
        environment,
    )
    .map_err(|error| LauncherError::launch(&error))
}

#[cfg(test)]
mod tests {
    use std::ffi::{OsStr, OsString};
    use std::fs;
    use std::path::Path;

    use gdl_files::absolute_lexical;
    use gdl_fixtures::{InstallFixture, RuntimeFiles, StandInAsk, StandInRecord, place_stand_in};
    use gdl_install::{LOGS_DIR, STARTED_BY_LAUNCHER, STATE_DIR, is_game_log};
    use gdl_release::{Platform, Version};

    use super::started;
    use crate::headless::{Build, EXIT_REFUSED, EXIT_USAGE, is_headless, run, usage};

    const VERSION: &str = "1.0.0-beta";

    const GIVEN: &str = "GDL_PLAYING_GIVEN";

    const RELEASE: Build<'static> = Build {
        version: VERSION,
        features: &[],
    };

    #[derive(Debug, PartialEq, Eq)]
    struct Ran {
        code: Option<u8>,
        out: String,
        err: String,
    }

    fn ran<A: AsRef<OsStr>>(args: &[A]) -> Ran {
        let args: Vec<OsString> = args.iter().map(|arg| arg.as_ref().to_owned()).collect();
        let (mut out, mut err) = (Vec::new(), Vec::new());
        let code = run(&args, &RELEASE, &mut Ok(None), &mut out, &mut err);
        Ran {
            code,
            out: String::from_utf8(out).unwrap(),
            err: String::from_utf8(err).unwrap(),
        }
    }

    fn usage_line() -> String {
        let mut line = Vec::new();
        assert_eq!(usage(&mut line), EXIT_USAGE);
        String::from_utf8(line).unwrap()
    }

    fn installation(root: &Path, platform: Platform) -> InstallFixture {
        InstallFixture::write(root, RuntimeFiles::standard(platform.as_str(), VERSION)).unwrap()
    }

    fn running() -> Version {
        Version::parse(VERSION).unwrap()
    }

    #[test]
    fn play_takes_one_folder_and_nothing_else() {
        let misused: &[&[&str]] = &[
            &["--play"],
            &["--play", ""],
            &["--play", "--json"],
            &["--json", "--play"],
            &["--play", "a", "b"],
            &["--play", "a", "--play", "b"],
            &["--play", "a", "--json"],
            &["--play", "a", "--yes"],
            &["--play", "a", "--offline"],
            &["--play", "a", "--payload", "runtime.zip"],
            &["--play", "a", "--output", "out"],
            &["--play", "a", "--strict", "script"],
            &["--play", "a", "--feed", "http://127.0.0.1:1/"],
            &["--play", "a", "--version"],
            &["--recover", "a", "--play", "b"],
            &["--play", "a", "--after-update", "1"],
            &["--expansions", "a", "--play", "b"],
        ];
        for &args in misused {
            let ran = ran(args);
            assert_eq!(
                ran,
                Ran {
                    code: Some(EXIT_USAGE),
                    out: String::new(),
                    err: usage_line(),
                },
                "{args:?}"
            );
            assert!(is_headless(
                &args.iter().map(OsString::from).collect::<Vec<_>>()
            ));
        }
        for args in [&["--play=a"][..], &["--Play", "a"], &["--PLAY", "a"]] {
            assert!(!is_headless(
                &args.iter().map(OsString::from).collect::<Vec<_>>()
            ));
            assert_eq!(ran(args).code, None, "{args:?}");
        }
        assert!(usage_line().contains(" | --play <dir> | "));
    }

    #[test]
    fn play_refuses_a_folder_without_an_installation_with_its_codes() {
        let Some(platform) = Platform::of_this_build() else {
            return;
        };
        let dir = tempfile::tempdir().unwrap();
        let missing = dir.path().join("missing");
        let ran_missing = ran(&[OsStr::new("--play"), missing.as_os_str()]);
        assert_eq!(
            ran_missing,
            Ran {
                code: Some(EXIT_REFUSED),
                out: String::new(),
                err: format!(
                    "error: folder.notDirectory (absent): Install folder does not exist: {}\n",
                    absolute_lexical(&missing).unwrap().display()
                ),
            }
        );
        let file = dir.path().join("file");
        fs::write(&file, b"no folder").unwrap();
        let ran_file = ran(&[OsStr::new("--play"), file.as_os_str()]);
        assert_eq!(ran_file.code, Some(EXIT_REFUSED));
        assert!(
            ran_file
                .err
                .starts_with("error: folder.notDirectory (notDirectory): "),
            "{ran_file:?}"
        );
        let empty = dir.path().join("empty");
        fs::create_dir(&empty).unwrap();
        let ran_empty = ran(&[OsStr::new("--play"), empty.as_os_str()]);
        assert_eq!(ran_empty.code, Some(EXIT_REFUSED));
        assert!(
            ran_empty
                .err
                .starts_with("error: install.receiptInvalid (unreadable): "),
            "{ran_empty:?}"
        );
        assert_eq!(fs::read_dir(&empty).unwrap().count(), 0);
        let fixture = installation(&dir.path().join("install"), platform);
        let executable = fixture.root.join(platform.executable());
        fs::remove_file(&executable).unwrap();
        let ran_gone = ran(&[OsStr::new("--play"), fixture.root.as_os_str()]);
        assert_eq!(ran_gone.code, Some(EXIT_REFUSED));
        assert!(
            ran_gone
                .err
                .starts_with("error: game.missing (gameMissing): "),
            "{ran_gone:?}"
        );
        for refused in [&ran_missing, &ran_file, &ran_empty, &ran_gone] {
            assert_eq!(refused.out, "");
            assert_eq!(refused.err.lines().count(), 1, "{refused:?}");
        }
        assert!(!fixture.root.join(STATE_DIR).join(LOGS_DIR).exists());
    }

    #[test]
    fn play_starts_the_game_in_its_folder_marked_and_with_the_environment_given() {
        let Some(platform) = Platform::of_this_build() else {
            return;
        };
        let dir = tempfile::tempdir().unwrap();
        let fixture = installation(&dir.path().join("install"), platform);
        place_stand_in(&fixture.root.join(platform.executable())).unwrap();
        let record = dir.path().join("record.json");
        let environment = StandInAsk::recording(&record).environment([
            (OsString::from(GIVEN), OsString::from("kept")),
            (OsString::from(STARTED_BY_LAUNCHER), OsString::from("0.0.1")),
        ]);
        let game = started(&fixture.root, &running(), &environment).unwrap();
        assert!(game.wait().unwrap().success());
        let found = StandInRecord::read(&record).unwrap();
        assert_eq!(found.folder, fixture.root);
        assert_eq!(found.args.len(), 1);
        assert_eq!(found.values_named(STARTED_BY_LAUNCHER), [VERSION]);
        assert_eq!(found.values_named(GIVEN), ["kept"]);
        let logs: Vec<OsString> = fs::read_dir(fixture.root.join(STATE_DIR).join(LOGS_DIR))
            .unwrap()
            .map(|entry| entry.unwrap().file_name())
            .collect();
        assert_eq!(logs.len(), 1, "{logs:?}");
        assert!(is_game_log(&logs[0]), "{logs:?}");
    }
}
