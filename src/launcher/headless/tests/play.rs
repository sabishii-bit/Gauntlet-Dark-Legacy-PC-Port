mod common;

use std::fs;
use std::io;
use std::path::Path;
use std::process::{Child, Command, Stdio};
use std::thread;
use std::time::Instant;

use gdl_files::{RETRY_INTERVAL, RETRY_WINDOW, absolute_lexical};
use gdl_fixtures::{
    InstallFixture, RuntimeFiles, STAND_IN_HOLD_LIMIT, StandInAsk, StandInHold, StandInRecord,
    place_stand_in,
};
use gdl_install::STARTED_BY_LAUNCHER;
use gdl_release::Platform;

use common::{PROGRAM, VERSION, inspect_json, run_to_end};

const PLANTED_MARK: &str = "0.0.1";

fn spawned(mut command: Command) -> Child {
    command.stdin(Stdio::null());
    #[cfg(feature = "test-hooks")]
    common::without_inherited_fault(&mut command);
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        command.creation_flags(common::CREATE_NO_WINDOW);
    }
    let begun = Instant::now();
    loop {
        match command.spawn() {
            Err(error)
                if error.kind() == io::ErrorKind::ExecutableFileBusy
                    && begun.elapsed() < RETRY_WINDOW =>
            {
                thread::sleep(RETRY_INTERVAL);
            }
            started => return started.unwrap_or_else(|error| panic!("{PROGRAM}: {error}")),
        }
    }
}

fn recorded(record: &Path) -> StandInRecord {
    let begun = Instant::now();
    loop {
        match StandInRecord::read(record) {
            Ok(found) => return found,
            Err(_) if begun.elapsed() < STAND_IN_HOLD_LIMIT => thread::sleep(RETRY_INTERVAL),
            Err(error) => panic!("{}: {error}", record.display()),
        }
    }
}

fn removed_once_let_go(path: &Path) {
    let begun = Instant::now();
    loop {
        match fs::remove_dir_all(path) {
            Ok(()) => return,
            Err(error) if error.kind() == io::ErrorKind::NotFound => return,
            Err(_) if begun.elapsed() < STAND_IN_HOLD_LIMIT => thread::sleep(RETRY_INTERVAL),
            Err(error) => panic!("{}: {error}", path.display()),
        }
    }
}

#[test]
fn play_starts_the_installed_game_and_exits_while_it_runs() {
    let Some(platform) = Platform::of_this_build() else {
        return;
    };
    let dir = tempfile::tempdir().unwrap();
    let runtime = RuntimeFiles::standard(platform.as_str(), VERSION);
    let fixture = InstallFixture::write(&dir.path().join("install"), runtime).unwrap();
    place_stand_in(&fixture.root.join(platform.executable())).unwrap();
    let record = dir.path().join("record.json");
    let mut hold = StandInHold::new(&dir.path().join("held")).unwrap();
    let ask = StandInAsk::recording(&record);
    let mut command = Command::new(PROGRAM);
    command
        .arg("--play")
        .arg(&fixture.root)
        .env(STARTED_BY_LAUNCHER, PLANTED_MARK)
        .envs(hold.environment(&ask, Vec::new()))
        .stdout(Stdio::piped())
        .stderr(Stdio::piped());
    let begun = Instant::now();
    let program = spawned(command);
    let headless = program.id();
    let output = program.wait_with_output().unwrap();
    assert!(
        begun.elapsed() < STAND_IN_HOLD_LIMIT,
        "{:?}",
        begun.elapsed()
    );
    assert_eq!(output.status.code(), Some(0), "{output:?}");
    assert_eq!(output.stderr, b"", "{output:?}");
    let printed = String::from_utf8(output.stdout).unwrap();
    let pid = printed
        .strip_prefix("game ")
        .and_then(|rest| rest.strip_suffix('\n'))
        .and_then(|pid| pid.parse::<u32>().ok())
        .unwrap_or_else(|| panic!("{printed:?}"));
    assert_ne!(pid, 0);
    assert_ne!(pid, headless);
    let found = recorded(&record);
    #[cfg(target_os = "linux")]
    assert_eq!(
        fs::read_link(format!("/proc/{pid}/cwd")).unwrap(),
        fixture.root
    );
    hold.release().unwrap();
    assert_eq!(found.folder, fixture.root);
    assert_eq!(found.args.len(), 1, "{:?}", found.args);
    assert_eq!(found.values_named(STARTED_BY_LAUNCHER), [VERSION]);
    assert_eq!(inspect_json(&fixture.root)["state"], "installed");
    removed_once_let_go(dir.path());
}

#[test]
fn play_refuses_a_folder_that_holds_no_installation() {
    let dir = tempfile::tempdir().unwrap();
    let empty = dir.path().join("empty");
    fs::create_dir(&empty).unwrap();
    let missing = dir.path().join("missing");
    let absent = format!(
        "error: folder.notDirectory (absent): Install folder does not exist: {}\n",
        absolute_lexical(&missing).unwrap().display()
    );
    for (folder, refusal) in [
        (&empty, "error: install.receiptInvalid (unreadable): "),
        (&missing, absent.as_str()),
    ] {
        let mut command = Command::new(PROGRAM);
        command.arg("--play").arg(folder);
        let output = run_to_end(command, Path::new(PROGRAM));
        assert_eq!(output.status.code(), Some(1), "{output:?}");
        assert_eq!(output.stdout, b"", "{output:?}");
        let refused = String::from_utf8(output.stderr).unwrap();
        assert!(refused.starts_with(refusal), "{refused:?}");
        assert!(refused.ends_with('\n'), "{refused:?}");
        assert_eq!(refused.lines().count(), 1, "{refused:?}");
    }
    assert_eq!(fs::read_dir(&empty).unwrap().count(), 0);
    assert!(!missing.exists());
}
