use std::cell::Cell;
use std::collections::BTreeSet;
use std::env;
use std::ffi::{OsStr, OsString};
use std::fs::{self, DirBuilder, File, OpenOptions, Permissions};
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::os::fd::{AsRawFd, IntoRawFd};
use std::os::unix::fs::{DirBuilderExt, MetadataExt, PermissionsExt, chown, symlink};
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::{OnceLock, mpsc};
use std::thread;
use std::time::{Duration, SystemTime};

use gdl_fixtures::{
    STAND_IN_PROBE_EXIT, STAND_IN_PROBE_STDERR, STAND_IN_SLEEP, StandInAsk, StandInRecord,
    TestChild, append_sections, place_stand_in, tiny_elf,
};
use gdl_media::Sha256Digest;

use super::places::{STAGE_HOOK, Stage};
use super::probe::WINDOW_ARGV0;
use super::{
    COPY_FOLDER, CopyError, CopyEvent, CopyPlace, ENTRY_LOG, EntryLog, LOGS_FOLDER, MAX_ENTRY_LOG,
    PROBE_LIMIT, PlaceKind, PlacedWindow, Placement, ProbeStatus, SkipReason, copy_places,
    exec_window, inherited_launcher_file, place_window, probe_window,
};
use crate::LAUNCHER_IDENTIFIER;
use crate::folder::STATE_DIR;
use crate::platform;
use crate::sections::{RUNTIME_SECTION, Sections, WINDOW_SECTION};

const RUNTIME_BYTES: &[u8] = b"PK\x05\x06\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0";
const LAUNCHER_NAME: &str = "GauntletDarkLegacy-Launcher";
const PRIVATE: u32 = 0o700;
const PERMISSION_BITS: u32 = 0o7777;
const OTHER_USER: u32 = 1;
const NO_SUCH_PROCESS: u32 = 1 << 30;
const NO_SUCH_DESCRIPTOR: i32 = i32::MAX;
const GUARD: Duration = Duration::from_secs(10);
const SHORT_LIMIT: Duration = Duration::from_secs(1);
const LONG_SLEEP: &str = "30000";
const NOEXEC_MOUNT: &str = "GDL_NOEXEC_MOUNT";
const FLIPPED_AT: u64 = 100;
const LOADER_LINE: &str = "gdl-launcher: error while loading shared libraries: \
                           libwebkit2gtk-4.1.so.0: cannot open shared object file: No such file or directory";

fn stand_in_bytes() -> &'static [u8] {
    static BYTES: OnceLock<Vec<u8>> = OnceLock::new();
    BYTES.get_or_init(|| {
        let dir = tempfile::tempdir().unwrap();
        let program = dir.path().join("stand-in");
        place_stand_in(&program).unwrap();
        fs::read(&program).unwrap()
    })
}

fn euid() -> u32 {
    static EUID: OnceLock<u32> = OnceLock::new();
    *EUID.get_or_init(|| {
        fs::metadata(tempfile::tempdir().unwrap().path())
            .unwrap()
            .uid()
    })
}

fn is_root() -> bool {
    if euid() != 0 {
        eprintln!("skipped: only root may give a folder to another user");
    }
    euid() == 0
}

struct Launcher {
    _dir: tempfile::TempDir,
    path: PathBuf,
    offset: u64,
    sha256: Sha256Digest,
}

impl Launcher {
    fn new() -> Launcher {
        let dir = tempfile::tempdir().unwrap();
        let mut bytes = tiny_elf();
        let listed = append_sections(
            &mut bytes,
            &[
                (WINDOW_SECTION, stand_in_bytes()),
                (RUNTIME_SECTION, RUNTIME_BYTES),
            ],
            0,
        );
        let path = dir.path().join(LAUNCHER_NAME);
        fs::write(&path, &bytes).unwrap();
        Launcher {
            _dir: dir,
            path,
            offset: listed[0].1,
            sha256: Sha256Digest(listed[0].3),
        }
    }

    fn sections(&self) -> Sections<File> {
        Sections::of_path(&self.path).unwrap().unwrap()
    }

    fn hex(&self) -> String {
        self.sha256.hex()
    }

    fn place(&self, places: &[CopyPlace]) -> (Result<PlacedWindow, CopyError>, Vec<CopyEvent>) {
        let mut events = Vec::new();
        let placed = place_window(&mut self.sections(), places, euid(), &mut |event| {
            events.push(event)
        });
        (placed, events)
    }

    fn placed(&self, places: &[CopyPlace]) -> PlacedWindow {
        self.place(places).0.unwrap()
    }
}

fn cache_place(base: &Path) -> CopyPlace {
    CopyPlace {
        kind: PlaceKind::Cache,
        base: base.to_path_buf(),
        owned: vec![
            OsString::from(LAUNCHER_IDENTIFIER),
            OsString::from(COPY_FOLDER),
        ],
        make_base: true,
    }
}

fn leaf(base: &Path) -> PathBuf {
    base.join(LAUNCHER_IDENTIFIER).join(COPY_FOLDER)
}

fn make_private(folder: &Path) {
    DirBuilder::new()
        .recursive(true)
        .mode(PRIVATE)
        .create(folder)
        .unwrap();
}

fn set_mode(path: &Path, mode: u32) {
    fs::set_permissions(path, Permissions::from_mode(mode)).unwrap();
}

fn mode(path: &Path) -> u32 {
    fs::symlink_metadata(path).unwrap().mode() & PERMISSION_BITS
}

fn contents(mut file: &File) -> Vec<u8> {
    let mut bytes = Vec::new();
    file.seek(SeekFrom::Start(0)).unwrap();
    file.read_to_end(&mut bytes).unwrap();
    bytes
}

fn flip_byte(path: &Path, at: u64) {
    let mut file = OpenOptions::new()
        .read(true)
        .write(true)
        .open(path)
        .unwrap();
    let mut byte = [0];
    file.seek(SeekFrom::Start(at)).unwrap();
    file.read_exact(&mut byte).unwrap();
    file.seek(SeekFrom::Start(at)).unwrap();
    file.write_all(&[!byte[0]]).unwrap();
}

fn names(folder: &Path) -> BTreeSet<String> {
    fs::read_dir(folder)
        .unwrap()
        .map(|entry| entry.unwrap().file_name().into_string().unwrap())
        .collect()
}

fn refused(launcher: &Launcher, place: &CopyPlace) -> SkipReason {
    let (placed, mut events) = launcher.place(std::slice::from_ref(place));
    let placed = placed.unwrap();
    assert!(
        matches!(placed.placement, Placement::Memfd { .. }),
        "{placed:?}"
    );
    assert_eq!(placed.place, None);
    assert_eq!(events.len(), 1, "{events:?}");
    match events.remove(0) {
        CopyEvent::Skipped { folder, why } => {
            assert_eq!(folder, place.folder());
            why
        }
        other => panic!("{other:?}"),
    }
}

fn with_stage_hook<T>(hook: impl FnMut(Stage, &Path) + 'static, run: impl FnOnce() -> T) -> T {
    STAGE_HOOK.with_borrow_mut(|slot| *slot = Some(Box::new(hook)));
    let result = run();
    STAGE_HOOK.with_borrow_mut(|slot| *slot = None);
    result
}

fn given(pairs: &[(&str, &str)]) -> Vec<(OsString, OsString)> {
    pairs
        .iter()
        .map(|&(name, value)| (OsString::from(name), OsString::from(value)))
        .collect()
}

#[test]
fn a_copy_is_written_then_reused_then_replaced() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    let base = home.path().join("cache");
    let places = [cache_place(&base)];
    let copy = leaf(&base).join(launcher.hex());
    let (placed, events) = launcher.place(&places);
    let placed = placed.unwrap();
    assert!(events.is_empty(), "{events:?}");
    assert_eq!(placed.placement, Placement::Written(copy.clone()));
    assert_eq!(placed.place, Some(0));
    assert_eq!(contents(&placed.copy), stand_in_bytes());
    assert_eq!(fs::read(&copy).unwrap(), stand_in_bytes());
    for made in [&base, &base.join(LAUNCHER_IDENTIFIER), &leaf(&base), &copy] {
        assert_eq!(mode(made), PRIVATE, "{}", made.display());
    }
    assert_eq!(names(&leaf(&base)), BTreeSet::from([launcher.hex()]));
    drop(placed);
    assert_eq!(
        launcher.placed(&places).placement,
        Placement::Reused(copy.clone())
    );
    flip_byte(&copy, FLIPPED_AT);
    let placed = launcher.placed(&places);
    assert_eq!(placed.placement, Placement::Replaced(copy.clone()));
    assert_eq!(contents(&placed.copy), stand_in_bytes());
    assert_eq!(fs::read(&copy).unwrap(), stand_in_bytes());
}

#[test]
fn a_copy_without_its_execute_bit_is_replaced() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    let places = [cache_place(home.path())];
    let copy = leaf(home.path()).join(launcher.hex());
    launcher.placed(&places);
    set_mode(&copy, 0o600);
    assert_eq!(
        launcher.placed(&places).placement,
        Placement::Replaced(copy.clone())
    );
    assert_eq!(mode(&copy), PRIVATE);
}

#[test]
fn a_fifo_at_the_copy_name_is_replaced_without_blocking() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    let places = vec![cache_place(home.path())];
    make_private(&leaf(home.path()));
    let copy = leaf(home.path()).join(launcher.hex());
    platform::make_fifo(&copy).unwrap();
    let (sender, answer) = mpsc::channel();
    let path = launcher.path.clone();
    let euid = euid();
    thread::spawn(move || {
        let mut sections = Sections::of_path(&path).unwrap().unwrap();
        let placed = place_window(&mut sections, &places, euid, &mut |_| {});
        let _ = sender.send(placed.map(|placed| placed.placement));
    });
    let placement = answer
        .recv_timeout(GUARD)
        .expect("placing the copy waited on a FIFO")
        .unwrap();
    assert_eq!(placement, Placement::Replaced(copy.clone()));
    assert!(fs::symlink_metadata(&copy).unwrap().is_file());
}

#[test]
fn a_link_at_the_copy_name_is_replaced_and_its_target_kept() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    make_private(&leaf(home.path()));
    let target = home.path().join("target");
    place_stand_in(&target).unwrap();
    let copy = leaf(home.path()).join(launcher.hex());
    symlink(&target, &copy).unwrap();
    assert_eq!(
        launcher.placed(&[cache_place(home.path())]).placement,
        Placement::Replaced(copy.clone())
    );
    assert!(fs::symlink_metadata(&copy).unwrap().is_file());
    assert_eq!(fs::read(&target).unwrap(), stand_in_bytes());
}

#[test]
fn the_installation_place_is_used_only_when_given_and_present() {
    let launcher = Launcher::new();
    let top = tempfile::tempdir().unwrap();
    let home = top.path().join("home");
    let installation = top.path().join("installation");
    make_private(&home);
    make_private(&installation);
    let env = given(&[("HOME", home.to_str().unwrap())]);
    let without = copy_places(None, &env);
    assert!(
        without
            .iter()
            .all(|place| place.kind != PlaceKind::Installation)
    );
    let places = copy_places(Some(&installation), &env);
    let state = installation.join(STATE_DIR);
    assert_eq!(
        places[0],
        CopyPlace {
            kind: PlaceKind::Installation,
            base: state.clone(),
            owned: vec![OsString::from(COPY_FOLDER)],
            make_base: false,
        }
    );
    let (placed, events) = launcher.place(&places);
    assert_eq!(placed.unwrap().place, Some(1));
    assert!(
        matches!(
            &events[..],
            [CopyEvent::Skipped { folder, why: SkipReason::NotFolder }]
                if *folder == state.join(COPY_FOLDER)
        ),
        "{events:?}"
    );
    assert!(!state.exists());
    make_private(&state);
    let placed = launcher.placed(&places);
    assert_eq!(placed.place, Some(0));
    assert_eq!(
        placed.placement,
        Placement::Written(state.join(COPY_FOLDER).join(launcher.hex()))
    );
}

#[test]
fn a_link_on_the_way_is_refused() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    let elsewhere = home.path().join("elsewhere");
    make_private(&elsewhere);
    let linked_identifier = home.path().join("first");
    make_private(&linked_identifier);
    symlink(&elsewhere, linked_identifier.join(LAUNCHER_IDENTIFIER)).unwrap();
    let linked_bin = home.path().join("second");
    make_private(&linked_bin.join(LAUNCHER_IDENTIFIER));
    symlink(&elsewhere, leaf(&linked_bin)).unwrap();
    for base in [&linked_identifier, &linked_bin] {
        let why = refused(&launcher, &cache_place(base));
        assert!(matches!(why, SkipReason::Link), "{why:?}");
    }
    assert!(names(&elsewhere).is_empty());
}

#[test]
fn a_folder_others_may_write_is_refused() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    let group = home.path().join("group");
    make_private(&group.join(LAUNCHER_IDENTIFIER));
    set_mode(&group.join(LAUNCHER_IDENTIFIER), 0o770);
    let world = home.path().join("world");
    make_private(&leaf(&world));
    set_mode(&leaf(&world), 0o777);
    for base in [&group, &world] {
        let why = refused(&launcher, &cache_place(base));
        assert!(matches!(why, SkipReason::Writable), "{why:?}");
    }
    assert!(names(&leaf(&world)).is_empty());
}

#[test]
fn a_file_in_place_of_a_folder_is_refused() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    fs::write(home.path().join(LAUNCHER_IDENTIFIER), b"").unwrap();
    let why = refused(&launcher, &cache_place(home.path()));
    assert!(matches!(why, SkipReason::NotFolder), "{why:?}");
}

#[test]
fn a_folder_that_runs_no_program_is_refused() {
    let Some(mount) = env::var_os(NOEXEC_MOUNT) else {
        eprintln!("skipped: {NOEXEC_MOUNT} names no folder on a noexec mount");
        return;
    };
    let launcher = Launcher::new();
    let base = tempfile::tempdir_in(mount).unwrap();
    let why = refused(&launcher, &cache_place(base.path()));
    assert!(matches!(why, SkipReason::NoExec), "{why:?}");
    assert!(names(&leaf(base.path())).is_empty());
}

#[test]
fn a_folder_of_another_user_is_refused_and_none_is_made_in_one() {
    if !is_root() {
        return;
    }
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    let given_away = home.path().join("given");
    make_private(&given_away.join(LAUNCHER_IDENTIFIER));
    give_away(&given_away.join(LAUNCHER_IDENTIFIER));
    let why = refused(&launcher, &cache_place(&given_away));
    assert!(matches!(why, SkipReason::NotOwned), "{why:?}");
    let theirs = home.path().join("theirs");
    make_private(&theirs);
    give_away(&theirs);
    let why = refused(&launcher, &cache_place(&theirs));
    assert!(matches!(why, SkipReason::NotOwned), "{why:?}");
    assert!(names(&theirs).is_empty());
    let why = refused(&launcher, &cache_place(&theirs.join("missing")));
    assert!(matches!(why, SkipReason::NotOwned), "{why:?}");
    assert!(names(&theirs).is_empty());
}

fn make_group_writable(path: &Path) {
    set_mode(path, 0o770);
}

fn change_a_byte(path: &Path) {
    flip_byte(path, FLIPPED_AT);
}

fn give_away(path: &Path) {
    chown(path, Some(OTHER_USER), None).unwrap();
}

#[test]
fn a_copy_changed_after_writing_is_not_used() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    let place = cache_place(home.path());
    let mut changes: Vec<fn(&Path)> = vec![make_group_writable, change_a_byte];
    if euid() == 0 {
        changes.push(give_away);
    }
    for change in changes {
        let hook = move |stage, copy: &Path| {
            if stage == Stage::Renamed {
                change(copy);
            }
        };
        let why = with_stage_hook(hook, || refused(&launcher, &place));
        assert!(
            matches!(&why, SkipReason::Io(error) if error.to_string() == "changed after writing"),
            "{why:?}"
        );
        fs::remove_file(leaf(home.path()).join(launcher.hex())).unwrap();
    }
}

#[test]
fn a_folder_swapped_after_it_was_opened_keeps_the_copy() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    let opened = leaf(home.path());
    let moved = home.path().join(LAUNCHER_IDENTIFIER).join("moved");
    let destination = moved.clone();
    let hook = move |stage, folder: &Path| {
        if stage == Stage::LeafOpened {
            fs::rename(folder, &destination).unwrap();
            make_private(folder);
        }
    };
    let placed = with_stage_hook(hook, || launcher.placed(&[cache_place(home.path())]));
    assert_eq!(
        placed.placement,
        Placement::Written(opened.join(launcher.hex()))
    );
    assert!(names(&opened).is_empty());
    assert_eq!(
        fs::read(moved.join(launcher.hex())).unwrap(),
        stand_in_bytes()
    );
}

#[test]
fn pruning_keeps_two_copies_and_the_partials_of_running_processes() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    let folder = leaf(home.path());
    make_private(&folder);
    let now = SystemTime::now();
    let older = ["a", "b", "c"].map(|digit| digit.repeat(64));
    for (age, name) in [300, 200, 100].into_iter().zip(&older) {
        let file = File::create(folder.join(name)).unwrap();
        file.set_modified(now - Duration::from_secs(age)).unwrap();
    }
    let dead = format!(".{}.{NO_SUCH_PROCESS}.partial", "d".repeat(64));
    let live = format!(".{}.{}.partial", "e".repeat(64), std::process::id());
    for name in [&dead, &live, &"notes.txt".to_owned()] {
        fs::write(folder.join(name), b"").unwrap();
    }
    let (placed, events) = launcher.place(&[cache_place(home.path())]);
    assert_eq!(
        placed.unwrap().placement,
        Placement::Written(folder.join(launcher.hex()))
    );
    assert_eq!(
        names(&folder),
        BTreeSet::from([
            launcher.hex(),
            older[2].clone(),
            live.clone(),
            "notes.txt".to_owned()
        ])
    );
    let pruned: BTreeSet<PathBuf> = events
        .iter()
        .map(|event| match event {
            CopyEvent::Pruned(path) => path.clone(),
            other => panic!("{other:?}"),
        })
        .collect();
    assert_eq!(
        pruned,
        BTreeSet::from([
            folder.join(&older[0]),
            folder.join(&older[1]),
            folder.join(&dead)
        ])
    );
}

#[test]
fn the_memfd_is_sealed_and_verified_when_every_place_is_refused() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    make_private(&home.path().join(LAUNCHER_IDENTIFIER));
    set_mode(&home.path().join(LAUNCHER_IDENTIFIER), 0o777);
    let (placed, events) = launcher.place(&[cache_place(home.path())]);
    let placed = placed.unwrap();
    assert_eq!(events.len(), 1, "{events:?}");
    assert!(matches!(placed.placement, Placement::Memfd { .. }));
    assert_eq!(placed.place, None);
    let seals = platform::seals(&placed.copy).unwrap();
    assert_eq!(seals & platform::SEALS, platform::SEALS, "{seals:#x}");
    assert_eq!(contents(&placed.copy), stand_in_bytes());
    assert!((&placed.copy).write_all(b"x").is_err());
    assert!(placed.copy.set_len(0).is_err());
    let shown = fs::read_link(format!("/proc/self/fd/{}", placed.copy.as_raw_fd())).unwrap();
    assert!(
        shown.to_string_lossy().starts_with("/memfd:gdl-launcher"),
        "{shown:?}"
    );
}

#[test]
fn no_places_go_straight_to_the_memfd() {
    let launcher = Launcher::new();
    let (placed, events) = launcher.place(&[]);
    let placed = placed.unwrap();
    assert!(events.is_empty(), "{events:?}");
    assert!(matches!(placed.placement, Placement::Memfd { .. }));
    assert_eq!(placed.place, None);
    assert_eq!(contents(&placed.copy), stand_in_bytes());
    let run = probe_window(&placed.copy, &[], false, PROBE_LIMIT);
    assert!(matches!(run.status, ProbeStatus::Exited(0)), "{run:?}");
}

fn two_places(home: &Path) -> [CopyPlace; 2] {
    [
        cache_place(&home.join("first")),
        cache_place(&home.join("second")),
    ]
}

#[test]
fn a_window_unlike_its_table_is_damaged_and_leaves_nothing() {
    let launcher = Launcher::new();
    flip_byte(&launcher.path, launcher.offset + FLIPPED_AT);
    let home = tempfile::tempdir().unwrap();
    for places in [two_places(home.path()).to_vec(), Vec::new()] {
        let (placed, events) = launcher.place(&places);
        match placed {
            Err(CopyError::WindowDamaged { expected, found }) => {
                assert_eq!(expected, launcher.sha256);
                assert_ne!(found, expected);
            }
            other => panic!("{other:?}"),
        }
        assert!(events.is_empty(), "{events:?}");
    }
    assert!(names(&leaf(&home.path().join("first"))).is_empty());
    assert!(!home.path().join("second").exists());
}

#[test]
fn a_launcher_file_that_ends_early_is_unreadable_and_leaves_nothing() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    let mut on_disk = launcher.sections();
    let mut for_memfd = launcher.sections();
    OpenOptions::new()
        .write(true)
        .open(&launcher.path)
        .unwrap()
        .set_len(launcher.offset + FLIPPED_AT)
        .unwrap();
    let places = two_places(home.path());
    for (sections, places) in [(&mut on_disk, &places[..]), (&mut for_memfd, &[][..])] {
        let mut events = Vec::new();
        match place_window(sections, places, euid(), &mut |event| events.push(event)) {
            Err(CopyError::LauncherUnreadable(error)) => {
                assert_eq!(error.kind(), io::ErrorKind::UnexpectedEof);
            }
            other => panic!("{other:?}"),
        }
        assert!(events.is_empty(), "{events:?}");
    }
    assert!(names(&leaf(&home.path().join("first"))).is_empty());
    assert!(!home.path().join("second").exists());
}

#[test]
fn copy_places_take_absolute_folders_alone() {
    let identifier = OsString::from(LAUNCHER_IDENTIFIER);
    let cache = |base: &str| CopyPlace {
        kind: PlaceKind::Cache,
        base: PathBuf::from(base),
        owned: vec![identifier.clone(), OsString::from(COPY_FOLDER)],
        make_base: true,
    };
    let runtime = |base: &str| CopyPlace {
        kind: PlaceKind::Runtime,
        base: PathBuf::from(base),
        owned: vec![identifier.clone()],
        make_base: false,
    };
    let cases = [
        (
            given(&[
                ("XDG_CACHE_HOME", "/c"),
                ("XDG_RUNTIME_DIR", "/r"),
                ("HOME", "/h"),
            ]),
            vec![cache("/c"), runtime("/r")],
        ),
        (
            given(&[
                ("XDG_CACHE_HOME", "c"),
                ("XDG_RUNTIME_DIR", "r"),
                ("HOME", "/h"),
            ]),
            vec![cache("/h/.cache")],
        ),
        (
            given(&[("XDG_CACHE_HOME", ""), ("HOME", "/h")]),
            vec![cache("/h/.cache")],
        ),
        (
            given(&[("HOME", "h"), ("XDG_RUNTIME_DIR", "/r")]),
            vec![runtime("/r")],
        ),
        (Vec::new(), Vec::new()),
    ];
    for (env, expected) in cases {
        assert_eq!(copy_places(None, &env), expected, "{env:?}");
    }
    let installed = copy_places(Some(Path::new("/i")), &[]);
    assert_eq!(installed.len(), 1);
    assert_eq!(installed[0].kind, PlaceKind::Installation);
    assert_eq!(installed[0].folder(), Path::new("/i/.gdl-launcher/bin"));
}

#[test]
fn the_probe_runs_the_copy_by_its_descriptor() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    let placed = launcher.placed(&[cache_place(home.path())]);
    let run = probe_window(&placed.copy, &[], false, PROBE_LIMIT);
    assert!(matches!(run.status, ProbeStatus::Exited(0)), "{run:?}");
    let env = given(&[
        (STAND_IN_PROBE_EXIT, "127"),
        (STAND_IN_PROBE_STDERR, LOADER_LINE),
    ]);
    let run = probe_window(&placed.copy, &env, false, PROBE_LIMIT);
    assert!(matches!(run.status, ProbeStatus::Exited(127)), "{run:?}");
    assert_eq!(run.stderr.trim_end(), LOADER_LINE);
    let traced = probe_window(&placed.copy, &env, true, PROBE_LIMIT);
    assert!(
        matches!(traced.status, ProbeStatus::Exited(0)),
        "{traced:?}"
    );
    assert!(traced.stdout.contains("libc.so"), "{traced:?}");
}

#[test]
fn the_probe_names_itself_and_inherits_only_its_streams() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    let placed = launcher.placed(&[cache_place(home.path())]);
    let record = home.path().join("record.json");
    let env = StandInAsk::recording(&record).environment([]);
    let program = PathBuf::from(format!("/proc/self/fd/{}", placed.copy.as_raw_fd()));
    let mut command =
        crate::probe::named_probe_command(&program, OsStr::new(WINDOW_ARGV0), &[], &env).unwrap();
    let output = TestChild::spawn(&mut command)
        .unwrap()
        .wait_with_output()
        .unwrap();
    assert!(output.status.success(), "{output:?}");
    let found = StandInRecord::read(&record).unwrap();
    assert_eq!(found.args, [WINDOW_ARGV0]);
    assert_eq!(found.folder, Path::new("/"));
    assert_eq!(found.descriptors, Some(vec![0, 1, 2]));
    assert_eq!(found.variables.len(), env.len());
}

#[test]
fn a_probe_past_its_limit_times_out() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    let placed = launcher.placed(&[cache_place(home.path())]);
    let run = probe_window(
        &placed.copy,
        &given(&[(STAND_IN_SLEEP, LONG_SLEEP)]),
        false,
        SHORT_LIMIT,
    );
    assert!(matches!(run.status, ProbeStatus::TimedOut), "{run:?}");
    assert!(run.elapsed < GUARD, "{run:?}");
}

#[test]
fn a_copy_that_may_not_run_is_not_started() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    let placed = launcher.placed(&[cache_place(home.path())]);
    set_mode(&leaf(home.path()).join(launcher.hex()), 0o600);
    let run = probe_window(&placed.copy, &[], false, PROBE_LIMIT);
    assert!(
        matches!(&run.status, ProbeStatus::NotStarted(error) if error.raw_os_error() == Some(libc::EACCES)),
        "{run:?}"
    );
}

#[test]
fn a_failed_exec_leaves_no_inheritable_descriptor_of_the_launcher() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    let placed = launcher.placed(&[cache_place(home.path())]);
    set_mode(&leaf(home.path()).join(launcher.hex()), 0o600);
    let own = File::open(&launcher.path).unwrap();
    let given_descriptor = Cell::new(None);
    let argv = |descriptor: i32| {
        given_descriptor.set(Some(descriptor));
        vec![
            OsString::from("gdl-launcher"),
            OsString::from(descriptor.to_string()),
        ]
    };
    let error = exec_window(&placed.copy, &own, &argv, &[]);
    assert_eq!(error.raw_os_error(), Some(libc::EACCES), "{error}");
    assert!(
        given_descriptor
            .get()
            .is_some_and(|descriptor| descriptor >= 3)
    );
    let held = own.metadata().unwrap();
    for entry in fs::read_dir("/proc/self/fd").unwrap() {
        let Some(descriptor) = entry
            .unwrap()
            .file_name()
            .to_str()
            .and_then(|name| name.parse::<i32>().ok())
            .filter(|&descriptor| descriptor >= 3)
        else {
            continue;
        };
        if platform::is_close_on_exec(descriptor).unwrap_or(true) {
            continue;
        }
        if let Ok(open) = fs::metadata(format!("/proc/self/fd/{descriptor}")) {
            assert_ne!((open.dev(), open.ino()), (held.dev(), held.ino()));
        }
    }
}

fn record_of_stand_in(dir: &Path, name: &str) -> StandInRecord {
    let program = dir.join("stand-in");
    if !program.exists() {
        place_stand_in(&program).unwrap();
    }
    let record = dir.join(name);
    let mut command = Command::new(&program);
    command
        .env_clear()
        .envs(StandInAsk::recording(&record).environment(env::vars_os()))
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null());
    let status = TestChild::spawn(&mut command).unwrap().wait().unwrap();
    assert!(status.success(), "{status:?}");
    StandInRecord::read(&record).unwrap()
}

#[test]
fn a_duplicate_is_inherited_and_an_adopted_descriptor_is_not() {
    let dir = tempfile::tempdir().unwrap();
    let held = File::create(dir.path().join("held")).unwrap();
    let metadata = held.metadata().unwrap();
    let duplicate = platform::inheritable_duplicate(&held).unwrap();
    let number = duplicate.as_raw_fd();
    let shown = u32::try_from(number).unwrap();
    let found = record_of_stand_in(dir.path(), "inherited.json");
    let files = found.descriptor_files.unwrap();
    assert_eq!(
        (files[&shown].dev, files[&shown].ino),
        (metadata.dev(), metadata.ino())
    );
    let adopted = platform::adopt_descriptor(duplicate.into_raw_fd()).unwrap();
    let found = record_of_stand_in(dir.path(), "adopted.json");
    assert!(!found.descriptors.unwrap().contains(&shown));
    drop(adopted);
}

#[test]
fn only_an_inherited_regular_file_is_taken() {
    for standard in [0, 2] {
        let error = inherited_launcher_file(standard).unwrap_err();
        assert_eq!(error.kind(), io::ErrorKind::InvalidInput, "{error}");
    }
    let closed = inherited_launcher_file(NO_SUCH_DESCRIPTOR).unwrap_err();
    assert_eq!(closed.raw_os_error(), Some(libc::EBADF), "{closed}");
    let (reader, writer) = io::pipe().unwrap();
    let error = inherited_launcher_file(reader.as_raw_fd()).unwrap_err();
    assert_eq!(error.kind(), io::ErrorKind::InvalidInput, "{error}");
    let folder = tempfile::tempdir().unwrap();
    for handed in [
        File::from(std::os::fd::OwnedFd::from(reader)),
        File::open(folder.path()).unwrap(),
    ] {
        let inherited = platform::inheritable_duplicate(&handed).unwrap();
        assert!(!platform::is_close_on_exec(inherited.as_raw_fd()).unwrap());
        let error = inherited_launcher_file(inherited.as_raw_fd()).unwrap_err();
        assert_eq!(error.kind(), io::ErrorKind::InvalidInput, "{error}");
        assert_eq!(error.to_string(), "the descriptor is not a regular file's");
        assert!(platform::is_close_on_exec(inherited.as_raw_fd()).unwrap());
    }
    drop(writer);
    let launcher = Launcher::new();
    let own = File::open(&launcher.path).unwrap();
    let descriptor = platform::inheritable_duplicate(&own).unwrap().into_raw_fd();
    let taken = inherited_launcher_file(descriptor).unwrap();
    assert!(platform::is_close_on_exec(descriptor).unwrap());
    for owned in [descriptor, own.as_raw_fd()] {
        let error = inherited_launcher_file(owned).unwrap_err();
        assert_eq!(error.kind(), io::ErrorKind::InvalidInput, "{error}");
    }
    let (taken, own) = (taken.metadata().unwrap(), own.metadata().unwrap());
    assert_eq!((taken.dev(), taken.ino()), (own.dev(), own.ino()));
}

fn log_folder(state: &Path) -> PathBuf {
    state.join(LAUNCHER_IDENTIFIER).join(LOGS_FOLDER)
}

#[test]
fn the_entry_log_appends_and_keeps_one_older_generation() {
    let top = tempfile::tempdir().unwrap();
    let state = top.path().join("state");
    let log = EntryLog::open(&state, euid()).unwrap();
    let path = log_folder(&state).join(ENTRY_LOG);
    assert_eq!(log.path(), path);
    for made in [
        &state,
        &state.join(LAUNCHER_IDENTIFIER),
        &log_folder(&state),
    ] {
        assert_eq!(mode(made), PRIVATE, "{}", made.display());
    }
    assert_eq!(mode(&path), 0o600);
    log.append("first").unwrap();
    log.append("second line=\"x\"").unwrap();
    assert_eq!(
        fs::read_to_string(&path).unwrap(),
        "first\nsecond line=\"x\"\n"
    );
    drop(log);
    let older = log_folder(&state).join("entry.log.1");
    fs::write(&older, b"oldest").unwrap();
    let at_bound = vec![b'x'; usize::try_from(MAX_ENTRY_LOG).unwrap()];
    fs::write(&path, &at_bound).unwrap();
    EntryLog::open(&state, euid())
        .unwrap()
        .append("kept")
        .unwrap();
    assert_eq!(fs::read(&older).unwrap(), b"oldest");
    assert_eq!(
        fs::metadata(&path).unwrap().len(),
        MAX_ENTRY_LOG + "kept\n".len() as u64
    );
    EntryLog::open(&state, euid())
        .unwrap()
        .append("third")
        .unwrap();
    assert_eq!(fs::read_to_string(&path).unwrap(), "third\n");
    assert_eq!(
        fs::metadata(&older).unwrap().len(),
        MAX_ENTRY_LOG + "kept\n".len() as u64
    );
}

#[test]
fn the_entry_log_refuses_a_link_and_a_folder_others_may_write() {
    let top = tempfile::tempdir().unwrap();
    let linked = top.path().join("linked");
    make_private(&log_folder(&linked));
    let target = top.path().join("target");
    fs::write(&target, b"kept").unwrap();
    symlink(&target, log_folder(&linked).join(ENTRY_LOG)).unwrap();
    assert!(EntryLog::open(&linked, euid()).is_err());
    assert_eq!(fs::read(&target).unwrap(), b"kept");
    let open = top.path().join("open");
    make_private(&log_folder(&open));
    set_mode(&log_folder(&open), 0o770);
    let error = EntryLog::open(&open, euid()).unwrap_err();
    assert_eq!(error.to_string(), "writable");
    assert!(names(&log_folder(&open)).is_empty());
}

#[test]
fn as_root_the_entry_log_refuses_folders_of_another_user() {
    if !is_root() {
        return;
    }
    let top = tempfile::tempdir().unwrap();
    let given_away = top.path().join("given");
    make_private(&given_away.join(LAUNCHER_IDENTIFIER));
    give_away(&given_away.join(LAUNCHER_IDENTIFIER));
    assert!(EntryLog::open(&given_away, euid()).is_err());
    assert!(names(&given_away.join(LAUNCHER_IDENTIFIER)).is_empty());
    let theirs = top.path().join("theirs");
    make_private(&theirs);
    give_away(&theirs);
    assert!(EntryLog::open(&theirs, euid()).is_err());
    assert!(names(&theirs).is_empty());
}

#[test]
fn only_a_full_disk_or_quota_is_a_lack_of_space() {
    for (why, short) in [
        (
            SkipReason::Io(io::Error::from_raw_os_error(libc::ENOSPC)),
            true,
        ),
        (
            SkipReason::Io(io::Error::from_raw_os_error(libc::EDQUOT)),
            true,
        ),
        (
            SkipReason::Io(io::Error::from_raw_os_error(libc::EACCES)),
            false,
        ),
        (
            SkipReason::Io(io::Error::other("changed after writing")),
            false,
        ),
        (SkipReason::NoExec, false),
        (SkipReason::Busy, false),
    ] {
        assert_eq!(why.is_space_shortage(), short, "{why:?}");
    }
    assert_eq!(
        CopyError::NoSpace(io::Error::from_raw_os_error(libc::ENOSPC)).rule(),
        "noSpace"
    );
}
