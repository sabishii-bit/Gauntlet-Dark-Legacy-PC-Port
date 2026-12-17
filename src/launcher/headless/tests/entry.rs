#![cfg(target_os = "linux")]

mod common;

use std::collections::BTreeMap;
use std::ffi::OsString;
use std::fs::{self, OpenOptions, Permissions};
use std::io::{Seek, SeekFrom, Write};
use std::os::unix::fs::{MetadataExt, PermissionsExt};
use std::path::{Path, PathBuf};
use std::process::{Command, Output};

use gdl_fixtures::{
    DescriptorFile, InstallFixture, RuntimeFiles, STAND_IN_PROBE_EXIT, STAND_IN_PROBE_STDERR,
    STAND_IN_RECORD, StandInRecord, append_sections, place_stand_in,
};
use gdl_install::{LAUNCHER_IDENTIFIER, RUNTIME_SECTION, WINDOW_SECTION, installed_launcher_name};
use gdl_release::Platform;
use gdl_session::entry_log::{log_path, parse};
use tempfile::TempDir;

use common::{PROGRAM, VERSION, inspect_json, run_to_end};

#[cfg(not(feature = "test-hooks"))]
const FEATURES: &str = "none";

#[cfg(feature = "test-hooks")]
const FEATURES: &str = "test-hooks";

const PLATFORM: &str = "linux-x64";
const PRIVATE: u32 = 0o700;
const SHARED: u32 = 0o777;
const TAMPERED_AT: u64 = 4096;
const WEBKIT_LINE: &str = "/proc/self/fd/5: error while loading shared libraries: \
                           libwebkit2gtk-4.1.so.0: cannot open shared object file: No such \
                           file or directory";
const GDK_LINE: &str = "/proc/self/fd/5: error while loading shared libraries: libgdk-3.so.0: \
                        cannot open shared object file: No such file or directory";

type Event = (String, BTreeMap<String, String>);

struct Fixture {
    dir: TempDir,
    file: PathBuf,
    table_at: usize,
}

impl Fixture {
    fn new() -> Fixture {
        Fixture::in_dir(tempfile::tempdir().unwrap())
    }

    fn in_dir(dir: TempDir) -> Fixture {
        let root = dir.path();
        for folder in ["home", "cache", "state", "run", "path", "download"] {
            fs::create_dir(root.join(folder)).unwrap();
        }
        fs::set_permissions(root.join("run"), Permissions::from_mode(PRIVATE)).unwrap();
        let stand_in = root.join("stand-in");
        place_stand_in(&stand_in).unwrap();
        let window = fs::read(&stand_in).unwrap();
        let runtime = RuntimeFiles::standard(PLATFORM, VERSION).zip();
        let mut bytes = fs::read(PROGRAM).unwrap();
        let listed = append_sections(
            &mut bytes,
            &[(WINDOW_SECTION, &window), (RUNTIME_SECTION, &runtime)],
            0,
        );
        let (_, offset, size, _) = listed.last().unwrap();
        let file = root
            .join("download")
            .join(format!("GauntletDarkLegacy-{VERSION}-{PLATFORM}-launcher"));
        write_program(&file, &bytes);
        Fixture {
            table_at: usize::try_from(offset + size).unwrap(),
            file: fs::canonicalize(&file).unwrap(),
            dir,
        }
    }

    fn path(&self, name: &str) -> PathBuf {
        self.dir.path().join(name)
    }

    fn record(&self) -> PathBuf {
        self.path("record.json")
    }

    fn state(&self) -> PathBuf {
        self.path("state")
    }

    fn environment(&self) -> Vec<(OsString, OsString)> {
        [
            ("HOME", self.path("home")),
            ("XDG_CACHE_HOME", self.path("cache")),
            ("XDG_STATE_HOME", self.state()),
            ("XDG_RUNTIME_DIR", self.path("run")),
            ("PATH", self.path("path")),
            ("APPIMAGE", self.path("gdl.AppImage")),
            (STAND_IN_RECORD, self.record()),
            ("DISPLAY", PathBuf::from(":99")),
        ]
        .into_iter()
        .map(|(name, value)| (OsString::from(name), value.into_os_string()))
        .collect()
    }

    fn run(&self, args: &[&str]) -> Output {
        self.run_with(&self.file, args, |_| {})
    }

    fn run_with(
        &self,
        file: &Path,
        args: &[&str],
        change: impl FnOnce(&mut Vec<(OsString, OsString)>),
    ) -> Output {
        let mut env = self.environment();
        change(&mut env);
        let mut command = Command::new(file);
        command.args(args).env_clear().envs(env);
        run_to_end(command, file)
    }

    fn events(&self) -> Vec<Event> {
        let log = log_path(&self.state(), LAUNCHER_IDENTIFIER);
        fs::read_to_string(log)
            .unwrap_or_default()
            .lines()
            .map(|line| {
                let (_, name, fields) = parse(line).unwrap_or_else(|| panic!("{line}"));
                (name, fields.into_iter().collect())
            })
            .collect()
    }

    fn event(&self, name: &str) -> BTreeMap<String, String> {
        self.events()
            .into_iter()
            .rev()
            .find(|(found, _)| found == name)
            .unwrap_or_else(|| panic!("no {name} in {:#?}", self.events()))
            .1
    }

    fn window_record(&self) -> StandInRecord {
        StandInRecord::read(&self.record()).unwrap()
    }
}

fn write_program(path: &Path, bytes: &[u8]) {
    fs::write(path, bytes).unwrap();
    fs::set_permissions(path, Permissions::from_mode(PRIVATE)).unwrap();
}

fn without(name: &'static str) -> impl FnOnce(&mut Vec<(OsString, OsString)>) {
    move |env| env.retain(|(variable, _)| variable != name)
}

fn text(bytes: &[u8]) -> &str {
    std::str::from_utf8(bytes).unwrap()
}

fn same_file(file: &DescriptorFile, path: &Path) -> bool {
    let metadata = fs::metadata(path).unwrap();
    (file.dev, file.ino) == (metadata.dev(), metadata.ino())
}

fn handed_descriptor(record: &StandInRecord) -> u32 {
    record.args[4].parse().unwrap()
}

fn is_root() -> bool {
    fs::metadata("/proc/self").unwrap().uid() == 0
}

fn gone_process() -> String {
    let mut child = Command::new("true").spawn().unwrap();
    let pid = child.id().to_string();
    child.wait().unwrap();
    pid
}

fn rule_lines(err: &str) -> usize {
    err.lines()
        .filter(|line| line.starts_with("gdl-launcher: rule="))
        .count()
}

fn names(events: &[Event]) -> Vec<&str> {
    events.iter().map(|(name, _)| name.as_str()).collect()
}

#[test]
fn the_window_runs_from_a_verified_copy_with_the_launcher_file_s_descriptor() {
    if is_root() {
        return;
    }
    let fixture = Fixture::new();
    let output = fixture.run(&["game.iso"]);
    assert_eq!(output.status.code(), Some(0), "{output:?}");
    let record = fixture.window_record();
    let fd = handed_descriptor(&record);
    assert_eq!(
        record.args,
        [
            "gdl-launcher".to_owned(),
            "--launcher-file".to_owned(),
            fixture.file.display().to_string(),
            "--launcher-fd".to_owned(),
            fd.to_string(),
            "game.iso".to_owned(),
        ]
    );
    let files = record.descriptor_files.clone().unwrap();
    assert!(same_file(&files[&fd], &fixture.file), "{files:?}");
    let copy = PathBuf::from(&fixture.event("copy written")["path"]);
    assert_eq!(
        copy.parent().unwrap(),
        fixture.path("cache").join(LAUNCHER_IDENTIFIER).join("bin")
    );
    assert!(
        files.values().all(|file| !same_file(file, &copy)),
        "{files:?}"
    );
    let descriptors = record.descriptors.clone().unwrap();
    assert!(
        descriptors.iter().all(|&open| open < 3 || open == fd),
        "{descriptors:?}"
    );
    assert!(record.values_named("APPIMAGE").is_empty());
    assert_eq!(record.values_named("DISPLAY"), [":99"]);
    assert_eq!(
        names(&fixture.events()),
        ["start", "file", "route", "copy written", "probe", "exec"]
    );
    assert_eq!(fixture.event("probe")["exit"], "0");
}

#[test]
fn a_second_run_reuses_the_copy_and_a_tampered_copy_is_replaced() {
    if is_root() {
        return;
    }
    let fixture = Fixture::new();
    assert_eq!(fixture.run(&[]).status.code(), Some(0));
    let copy = PathBuf::from(&fixture.event("copy written")["path"]);
    assert_eq!(fixture.run(&[]).status.code(), Some(0));
    assert_eq!(
        fixture.event("copy reused")["path"],
        copy.display().to_string()
    );
    let mut file = OpenOptions::new().write(true).open(&copy).unwrap();
    file.seek(SeekFrom::Start(TAMPERED_AT)).unwrap();
    file.write_all(&[0xA5]).unwrap();
    drop(file);
    let output = fixture.run(&[]);
    assert_eq!(output.status.code(), Some(0), "{output:?}");
    assert_eq!(
        fixture.event("copy replaced")["path"],
        copy.display().to_string()
    );
}

#[test]
fn refused_places_leave_the_memfd_and_the_window_still_runs() {
    if is_root() {
        return;
    }
    let fixture = Fixture::new();
    let shared = fixture.path("cache").join(LAUNCHER_IDENTIFIER);
    fs::create_dir(&shared).unwrap();
    fs::set_permissions(&shared, Permissions::from_mode(SHARED)).unwrap();
    let output = fixture.run_with(&fixture.file, &[], without("XDG_RUNTIME_DIR"));
    assert_eq!(output.status.code(), Some(0), "{output:?}");
    let skip = fixture.event("skip");
    assert_eq!(skip["why"], "writable");
    assert_eq!(skip["place"], shared.join("bin").display().to_string());
    assert!(["flag", "retried"].contains(&fixture.event("memfd")["exec"].as_str()));
    assert_eq!(fixture.event("exec")["copy"], "memfd");
    let record = fixture.window_record();
    assert_eq!(record.args[0], "gdl-launcher");
    let fd = handed_descriptor(&record);
    assert!(same_file(
        &record.descriptor_files.unwrap()[&fd],
        &fixture.file
    ));
}

#[test]
fn the_installation_s_copy_runs_its_window_from_the_installation() {
    if is_root() {
        return;
    }
    let fixture = Fixture::new();
    let installation = fixture.path("inst");
    InstallFixture::write(&installation, RuntimeFiles::standard(PLATFORM, VERSION)).unwrap();
    let copy = installation.join(installed_launcher_name(Platform::LinuxX64));
    write_program(&copy, &fs::read(&fixture.file).unwrap());
    let before = inspect_json(&installation);
    assert_eq!(before["state"], "installed", "{before}");
    let output = fixture.run_with(&copy, &[], |_| {});
    assert_eq!(output.status.code(), Some(0), "{output:?}");
    let written = PathBuf::from(&fixture.event("copy written")["path"]);
    assert_eq!(
        written.parent().unwrap(),
        installation.join(".gdl-launcher").join("bin")
    );
    assert_eq!(fixture.window_record().args[0], "gdl-launcher");
    assert_eq!(inspect_json(&installation), before);
}

#[test]
fn a_window_the_loader_refuses_is_named_on_the_terminal_and_in_the_log() {
    if is_root() {
        return;
    }
    for (line, rule, value) in [
        (WEBKIT_LINE, "webkitMissing", None),
        (GDK_LINE, "libraryMissing", Some("library=libgdk-3.so.0")),
    ] {
        let fixture = Fixture::new();
        let output = fixture.run_with(&fixture.file, &[], |env| {
            env.retain(|(name, _)| name != STAND_IN_RECORD);
            env.push((STAND_IN_PROBE_EXIT.into(), "127".into()));
            env.push((STAND_IN_PROBE_STDERR.into(), line.into()));
        });
        assert_eq!(output.status.code(), Some(1), "{output:?}");
        let err = text(&output.stderr);
        let rule_line = err
            .lines()
            .find(|text| text.starts_with("gdl-launcher: rule="))
            .unwrap_or_else(|| panic!("{err}"));
        assert!(
            rule_line.starts_with(&format!("gdl-launcher: rule={rule}")),
            "{err}"
        );
        assert_eq!(rule_lines(err), 1, "{err}");
        if let Some(value) = value {
            assert!(rule_line.ends_with(value), "{err}");
        }
        assert!(
            err.lines()
                .any(|text| text.starts_with("gdl-launcher: dialog=none")),
            "{err}"
        );
        assert!(
            err.contains(&format!("gdl-launcher: loader={line}")),
            "{err}"
        );
        assert_eq!(fixture.event("probe")["exit"], "127");
        assert_eq!(fixture.event("probe")["stderr"], line);
        assert_eq!(fixture.event("refused")["rule"], rule);
        assert!(fixture.event("dialog")["tool"] == "none");
        assert!(!fixture.record().exists());
    }
}

#[test]
fn without_a_display_the_start_is_refused_as_no_display() {
    let fixture = Fixture::new();
    let output = fixture.run_with(&fixture.file, &["--allow-root"], without("DISPLAY"));
    assert_eq!(output.status.code(), Some(1), "{output:?}");
    let err = text(&output.stderr);
    assert!(err.contains("gdl-launcher: rule=noDisplay\n"), "{err}");
    assert_eq!(rule_lines(err), 1, "{err}");
    assert!(err.contains("gdl-launcher: dialog=none\n"), "{err}");
    assert_eq!(fixture.event("refused")["rule"], "noDisplay");
    assert!(!names(&fixture.events()).contains(&"copy written"));
}

#[test]
fn the_headless_modes_still_answer() {
    let fixture = Fixture::new();
    let output = fixture.run(&["--version"]);
    assert_eq!(output.status.code(), Some(0), "{output:?}");
    assert_eq!(text(&output.stdout), format!("{VERSION}\n"));
    let output = fixture.run(&["--check-payload"]);
    assert_eq!(output.status.code(), Some(0), "{output:?}");
    assert_eq!(
        text(&output.stdout),
        format!("Verified {VERSION} ({PLATFORM})\nFeatures: {FEATURES}\n")
    );
    assert!(fixture.events().is_empty());
}

#[test]
fn an_after_update_start_goes_to_the_window_only_with_a_display() {
    if is_root() {
        return;
    }
    let fixture = Fixture::new();
    let pid = gone_process();
    let output = fixture.run(&["--after-update", &pid]);
    assert_eq!(output.status.code(), Some(0), "{output:?}");
    let record = fixture.window_record();
    assert_eq!(record.args[5..], ["--after-update".to_owned(), pid.clone()]);
    fs::remove_file(fixture.record()).unwrap();
    let output = fixture.run_with(&fixture.file, &["--after-update", &pid], without("DISPLAY"));
    assert_eq!(output.status.code(), Some(0), "{output:?}");
    assert_eq!(
        text(&output.stdout),
        "previous: gone\nretired: removed 0, kept 0\n"
    );
    assert!(!fixture.record().exists());
}

#[test]
fn misuse_exits_2_with_the_window_s_line_and_no_log() {
    let fixture = Fixture::new();
    let output = fixture.run(&["--bogus"]);
    assert_eq!(output.status.code(), Some(2), "{output:?}");
    assert_eq!(
        text(&output.stderr),
        "start refused: windowArgs: the window does not take --bogus\n"
    );
    assert!(!fixture.state().join(LAUNCHER_IDENTIFIER).exists());
}

#[test]
fn a_launcher_file_whose_table_is_damaged_is_refused_as_unreadable() {
    let fixture = Fixture::new();
    let mut bytes = fs::read(&fixture.file).unwrap();
    bytes[fixture.table_at] ^= 1;
    write_program(&fixture.file, &bytes);
    let output = fixture.run(&["--allow-root"]);
    assert_eq!(output.status.code(), Some(1), "{output:?}");
    let err = text(&output.stderr);
    assert!(
        err.contains("gdl-launcher: rule=launcherUnreadable\n"),
        "{err}"
    );
    assert!(!err.contains("usage:"), "{err}");
    assert_eq!(rule_lines(err), 1, "{err}");
    assert_eq!(fixture.event("refused")["rule"], "launcherUnreadable");
    assert!(names(&fixture.events()).contains(&"file unreadable"));
}

#[test]
fn a_path_with_spaces_is_quoted_in_the_log_and_read_back() {
    if is_root() {
        return;
    }
    let dir = tempfile::Builder::new()
        .prefix("entry with space ")
        .tempdir()
        .unwrap();
    let fixture = Fixture::in_dir(dir);
    assert_eq!(fixture.run(&[]).status.code(), Some(0));
    let log = fs::read_to_string(log_path(&fixture.state(), LAUNCHER_IDENTIFIER)).unwrap();
    let line = log
        .lines()
        .find(|line| line.contains(" copy written "))
        .unwrap();
    let copy = fixture.path("cache").join(LAUNCHER_IDENTIFIER).join("bin");
    assert!(
        line.contains(&format!(" path=\"{}/", copy.display())),
        "{line}"
    );
    let written = PathBuf::from(&fixture.event("copy written")["path"]);
    assert_eq!(written.parent().unwrap(), copy);
    assert!(written.is_file());
}

#[test]
fn root_is_refused_unless_allowed_or_checking() {
    if !is_root() {
        return;
    }
    let fixture = Fixture::new();
    let output = fixture.run(&[]);
    assert_eq!(output.status.code(), Some(1), "{output:?}");
    let err = text(&output.stderr);
    assert!(err.contains("gdl-launcher: rule=root\n"), "{err}");
    assert_eq!(rule_lines(err), 1, "{err}");
    assert!(!fixture.record().exists());
    for args in [&["--allow-root"][..], &["--check-window"][..]] {
        let output = fixture.run(args);
        assert_eq!(output.status.code(), Some(0), "{args:?} {output:?}");
        assert_eq!(fixture.window_record().args[5..], *args);
        fs::remove_file(fixture.record()).unwrap();
    }
    let output = fixture.run(&["--after-update", &gone_process()]);
    assert_eq!(output.status.code(), Some(0), "{output:?}");
    assert!(
        text(&output.stdout).starts_with("previous: gone\n"),
        "{output:?}"
    );
    assert!(!fixture.record().exists());
}
