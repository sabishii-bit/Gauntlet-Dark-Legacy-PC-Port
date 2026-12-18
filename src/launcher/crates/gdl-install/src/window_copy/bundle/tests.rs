use std::collections::BTreeSet;
use std::ffi::OsString;
use std::fs::{self, DirBuilder, File, OpenOptions, Permissions};
use std::io::{Read, Seek, SeekFrom, Write};
use std::os::unix::fs::{DirBuilderExt, MetadataExt, PermissionsExt, symlink};
use std::path::{Path, PathBuf};
use std::sync::OnceLock;

use gdl_fixtures::{
    BUNDLE_LIBRARY_PATH, BUNDLE_PROGRAM_PATH, WindowBundleBuilder, append_sections, place_stand_in,
    tiny_elf,
};

use super::super::{
    CopyError, CopyEvent, CopyPlace, PROBE_LIMIT, PlaceKind, PlacedWindow, Placement, ProbeStatus,
    SkipReason, WindowPlacementStrategy, bundle_places, place_window, places_for, probe_window,
};
use super::{
    BUNDLE_FOLDER, BUNDLE_MANIFEST, WINDOW_BUNDLE_SECTION, bundle_damaged, discard_bundle,
};
use crate::LAUNCHER_IDENTIFIER;
use crate::folder::STATE_DIR;
use crate::sections::{RUNTIME_SECTION, Sections, WINDOW_SECTION};

const RUNTIME_BYTES: &[u8] = b"PK\x05\x06\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0";
const PRIVATE: u32 = 0o700;
const PRIVATE_FILE: u32 = 0o600;
const PERMISSION_BITS: u32 = 0o7777;
const OLD_DIGESTS: [&str; 3] = [
    "1111111111111111111111111111111111111111111111111111111111111111",
    "2222222222222222222222222222222222222222222222222222222222222222",
    "3333333333333333333333333333333333333333333333333333333333333333",
];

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
    fs::metadata(tempfile::tempdir().unwrap().path())
        .unwrap()
        .uid()
}

struct Launcher {
    _dir: tempfile::TempDir,
    path: PathBuf,
    hex: String,
    offset: u64,
}

impl Launcher {
    fn of(zip: &[u8]) -> Launcher {
        let dir = tempfile::tempdir().unwrap();
        let mut bytes = tiny_elf();
        let listed = append_sections(
            &mut bytes,
            &[
                (WINDOW_BUNDLE_SECTION, zip),
                (RUNTIME_SECTION, RUNTIME_BYTES),
            ],
            0,
        );
        let path = dir.path().join("GauntletDarkLegacy-Launcher");
        fs::write(&path, &bytes).unwrap();
        Launcher {
            _dir: dir,
            path,
            hex: gdl_media::Sha256Digest(listed[0].3).hex(),
            offset: listed[0].1,
        }
    }

    fn new() -> Launcher {
        Launcher::of(&WindowBundleBuilder::new(stand_in_bytes()).zip())
    }

    fn sections(&self) -> Sections<File> {
        Sections::of_path(&self.path).unwrap().unwrap()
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
        owned: [LAUNCHER_IDENTIFIER, "bin", BUNDLE_FOLDER]
            .map(OsString::from)
            .to_vec(),
        make_base: true,
    }
}

fn leaf(base: &Path) -> PathBuf {
    base.join(LAUNCHER_IDENTIFIER)
        .join("bin")
        .join(BUNDLE_FOLDER)
}

fn mode(path: &Path) -> u32 {
    fs::symlink_metadata(path).unwrap().mode() & PERMISSION_BITS
}

fn names(folder: &Path) -> BTreeSet<String> {
    fs::read_dir(folder)
        .unwrap()
        .map(|entry| entry.unwrap().file_name().into_string().unwrap())
        .collect()
}

fn contents(mut file: &File) -> Vec<u8> {
    let mut bytes = Vec::new();
    file.seek(SeekFrom::Start(0)).unwrap();
    file.read_to_end(&mut bytes).unwrap();
    bytes
}

fn refusal(index: usize, zip: Vec<u8>) -> CopyError {
    let home = tempfile::tempdir().unwrap();
    match Launcher::of(&zip).place(&[cache_place(home.path())]).0 {
        Err(error) => error,
        Ok(placed) => panic!("zip {index} placed {:?}", placed.placement),
    }
}

#[test]
fn a_bundle_is_written_then_reused_then_replaced() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    let places = [cache_place(home.path())];
    let bundle = leaf(home.path()).join(&launcher.hex);
    let placed = launcher.placed(&places);
    assert_eq!(placed.placement, Placement::Written(bundle.clone()));
    assert_eq!(placed.place, Some(0));
    assert!(placed.hold.is_some());
    assert_eq!(contents(&placed.copy), stand_in_bytes());
    assert_eq!(mode(&bundle), PRIVATE);
    assert_eq!(mode(&bundle.join(BUNDLE_PROGRAM_PATH)), PRIVATE);
    assert_eq!(mode(&bundle.join(BUNDLE_LIBRARY_PATH)), PRIVATE_FILE);
    assert!(bundle.join(BUNDLE_MANIFEST).is_file());
    assert_eq!(
        names(&leaf(home.path())),
        BTreeSet::from([launcher.hex.clone()])
    );
    drop(placed);
    assert_eq!(
        launcher.placed(&places).placement,
        Placement::Reused(bundle.clone())
    );
    let damages: [&dyn Fn(&Path); 3] = [
        &|bundle: &Path| fs::remove_file(bundle.join(BUNDLE_LIBRARY_PATH)).unwrap(),
        &|bundle: &Path| {
            fs::write(
                bundle.join(BUNDLE_LIBRARY_PATH),
                b"longer than the library was",
            )
            .unwrap()
        },
        &|bundle: &Path| {
            fs::set_permissions(
                bundle.join(BUNDLE_PROGRAM_PATH),
                Permissions::from_mode(PRIVATE_FILE),
            )
            .unwrap()
        },
    ];
    for (index, damage) in damages.iter().enumerate() {
        damage(&bundle);
        let placed = launcher.placed(&places);
        assert_eq!(
            placed.placement,
            Placement::Replaced(bundle.clone()),
            "damage {index}"
        );
        assert_eq!(contents(&placed.copy), stand_in_bytes());
    }
}

#[test]
fn the_placed_program_answers_its_probe() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    let placed = launcher.placed(&[cache_place(home.path())]);
    let run = probe_window(&placed.copy, &[], false, PROBE_LIMIT);
    assert!(matches!(run.status, ProbeStatus::Exited(_)), "{run:?}");
}

#[test]
fn the_strategy_follows_the_section_the_file_carries() {
    let bundled = Launcher::new();
    assert_eq!(
        WindowPlacementStrategy::of(&bundled.sections()),
        Some(WindowPlacementStrategy::BundlePlacement)
    );
    let dir = tempfile::tempdir().unwrap();
    for (sections, expected) in [
        (
            vec![
                (WINDOW_SECTION, stand_in_bytes()),
                (RUNTIME_SECTION, RUNTIME_BYTES),
            ],
            Some(WindowPlacementStrategy::ProgramPlacement),
        ),
        (vec![(RUNTIME_SECTION, RUNTIME_BYTES)], None),
    ] {
        let mut bytes = tiny_elf();
        append_sections(&mut bytes, &sections, 0);
        let path = dir.path().join("launcher");
        fs::write(&path, &bytes).unwrap();
        let read = Sections::of_path(&path).unwrap().unwrap();
        assert_eq!(WindowPlacementStrategy::of(&read), expected);
    }
}

#[test]
fn bundles_go_to_the_cache_then_the_installation_then_the_runtime_folder() {
    let env = [
        (OsString::from("HOME"), OsString::from("/home/deck")),
        (
            OsString::from("XDG_RUNTIME_DIR"),
            OsString::from("/run/user/1000"),
        ),
    ];
    let installation = Path::new("/games/Gauntlet");
    let places = bundle_places(Some(installation), &env);
    let folders: Vec<PathBuf> = places.iter().map(CopyPlace::folder).collect();
    assert_eq!(
        folders,
        [
            Path::new("/home/deck/.cache")
                .join(LAUNCHER_IDENTIFIER)
                .join("bin/window"),
            installation.join(STATE_DIR).join("bin/window"),
            Path::new("/run/user/1000")
                .join(LAUNCHER_IDENTIFIER)
                .join("window"),
        ]
    );
    assert_eq!(
        places_for(
            WindowPlacementStrategy::BundlePlacement,
            Some(installation),
            &env
        ),
        places
    );
    assert_ne!(
        places_for(
            WindowPlacementStrategy::ProgramPlacement,
            Some(installation),
            &env
        ),
        places
    );
}

#[test]
fn unfit_places_are_skipped_and_none_left_refuses_without_a_memfd() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    let linked = home.path().join("linked");
    let writable = home.path().join("writable");
    let target = home.path().join("target");
    DirBuilder::new().mode(PRIVATE).create(&target).unwrap();
    DirBuilder::new().mode(PRIVATE).create(&linked).unwrap();
    symlink(&target, linked.join(LAUNCHER_IDENTIFIER)).unwrap();
    DirBuilder::new()
        .recursive(true)
        .mode(PRIVATE)
        .create(writable.join(LAUNCHER_IDENTIFIER))
        .unwrap();
    fs::set_permissions(
        writable.join(LAUNCHER_IDENTIFIER),
        Permissions::from_mode(0o777),
    )
    .unwrap();
    let (placed, events) = launcher.place(&[cache_place(&linked), cache_place(&writable)]);
    assert!(
        matches!(placed, Err(CopyError::NoRunnablePlace(_))),
        "{placed:?}"
    );
    let reasons: Vec<&str> = events
        .iter()
        .map(|event| match event {
            CopyEvent::Skipped { why, .. } => why.rule(),
            CopyEvent::Pruned(path) => panic!("pruned {}", path.display()),
        })
        .collect();
    assert_eq!(reasons, ["link", "writable"]);
}

#[test]
fn a_broken_bundle_is_refused_before_anything_runs() {
    let program = stand_in_bytes();
    let builder = WindowBundleBuilder::new(program);
    let manifest = builder.manifest_bytes();
    let mut extra = builder.entries();
    extra.push(gdl_fixtures::RawEntry::deflated(
        "usr/lib/unlisted.so",
        b"x",
    ));
    let mut missing = builder.entries();
    missing.pop();
    let mut linked = builder.entries();
    linked.push(WindowBundleBuilder::link_entry(
        "usr/lib/link.so",
        "/etc/passwd",
    ));
    let mut twice = builder.entries();
    twice.push(builder.entries()[1].clone());
    let mut resized = builder.entries();
    resized[1] = gdl_fixtures::RawEntry::deflated(BUNDLE_LIBRARY_PATH, b"other bytes");
    let mut schema = WindowBundleBuilder::new(program);
    schema.schema = 2;
    let mut variable = WindowBundleBuilder::new(program);
    variable
        .environment
        .push(("LD_PRELOAD".into(), "usr/lib/x.so".into()));
    let zips = [
        WindowBundleBuilder::zip_with(&manifest, extra),
        WindowBundleBuilder::zip_with(&manifest, missing),
        WindowBundleBuilder::zip_with(&manifest, linked),
        WindowBundleBuilder::zip_with(&manifest, twice),
        WindowBundleBuilder::zip_with(&manifest, resized),
        WindowBundleBuilder::new(program)
            .file("../escape", b"x", false)
            .zip(),
        WindowBundleBuilder::new(program)
            .file("/etc/absolute", b"x", false)
            .zip(),
        WindowBundleBuilder::new(program)
            .file("usr/./lib", b"x", false)
            .zip(),
        WindowBundleBuilder::new(program)
            .file("usr/lib/libstand-in.so.0/inner", b"x", false)
            .zip(),
        schema.zip(),
        variable.zip(),
        b"not a zip".to_vec(),
    ];
    for (index, zip) in zips.into_iter().enumerate() {
        let error = refusal(index, zip);
        assert!(
            matches!(error, CopyError::BundleRefused { .. }),
            "{error:?}"
        );
        assert_eq!(error.rule(), "windowDamaged");
    }
}

#[test]
fn a_bundle_whose_bytes_are_not_the_tables_is_damaged() {
    let launcher = Launcher::new();
    let mut file = OpenOptions::new()
        .read(true)
        .write(true)
        .open(&launcher.path)
        .unwrap();
    let at = launcher.offset + 40;
    let mut byte = [0];
    file.seek(SeekFrom::Start(at)).unwrap();
    file.read_exact(&mut byte).unwrap();
    file.seek(SeekFrom::Start(at)).unwrap();
    file.write_all(&[!byte[0]]).unwrap();
    drop(file);
    let home = tempfile::tempdir().unwrap();
    let error = launcher.place(&[cache_place(home.path())]).0.unwrap_err();
    assert!(
        matches!(error, CopyError::WindowDamaged { .. }),
        "{error:?}"
    );
}

fn old_bundle(folder: &Path, name: &str, age: u64) -> PathBuf {
    let bundle = folder.join(name);
    DirBuilder::new()
        .recursive(true)
        .mode(PRIVATE)
        .create(bundle.join("usr"))
        .unwrap();
    fs::write(bundle.join(BUNDLE_MANIFEST), b"{}").unwrap();
    let file = File::open(&bundle).unwrap();
    let when = std::time::SystemTime::now() - std::time::Duration::from_secs(age);
    file.set_modified(when).unwrap();
    bundle
}

#[test]
fn pruning_keeps_two_and_every_busy_bundle_and_dead_partials_go() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    let folder = leaf(home.path());
    DirBuilder::new()
        .recursive(true)
        .mode(PRIVATE)
        .create(&folder)
        .unwrap();
    let newest = old_bundle(&folder, OLD_DIGESTS[0], 10);
    let busy = old_bundle(&folder, OLD_DIGESTS[1], 20);
    let oldest = old_bundle(&folder, OLD_DIGESTS[2], 30);
    let partial = folder.join(format!(".{}.{}.partial", OLD_DIGESTS[2], 1u32 << 30));
    DirBuilder::new().mode(PRIVATE).create(&partial).unwrap();
    let outside = home.path().join("outside");
    fs::create_dir(&outside).unwrap();
    fs::write(outside.join("kept"), b"kept").unwrap();
    symlink(&outside, oldest.join("usr/link")).unwrap();
    let held = File::open(busy.join(BUNDLE_MANIFEST)).unwrap();
    held.lock_shared().unwrap();
    let (placed, events) = launcher.place(&[cache_place(home.path())]);
    placed.unwrap();
    assert!(newest.is_dir());
    assert!(busy.is_dir());
    assert!(!oldest.exists());
    assert!(!partial.exists());
    assert!(outside.join("kept").is_file());
    assert!(events.iter().any(|event| matches!(
        event,
        CopyEvent::Skipped { folder, why: SkipReason::Busy } if *folder == busy
    )));
    drop(held);
}

#[test]
fn an_unfit_bundle_held_by_a_running_window_is_left_alone() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    let places = [cache_place(home.path())];
    let bundle = leaf(home.path()).join(&launcher.hex);
    drop(launcher.placed(&places));
    let held = File::open(bundle.join(BUNDLE_MANIFEST)).unwrap();
    held.lock_shared().unwrap();
    fs::remove_file(bundle.join(BUNDLE_LIBRARY_PATH)).unwrap();
    let (placed, events) = launcher.place(&places);
    assert!(matches!(placed, Err(CopyError::NoRunnablePlace(_))));
    assert!(matches!(
        events.as_slice(),
        [CopyEvent::Skipped {
            why: SkipReason::Busy,
            ..
        }]
    ));
    assert!(!discard_bundle(&bundle).unwrap());
    assert!(bundle.is_dir());
    drop(held);
    assert_eq!(
        launcher.placed(&places).placement,
        Placement::Replaced(bundle)
    );
}

#[test]
fn same_size_damage_is_found_by_the_digests_and_the_bundle_discarded() {
    let launcher = Launcher::new();
    let home = tempfile::tempdir().unwrap();
    let places = [cache_place(home.path())];
    let bundle = leaf(home.path()).join(&launcher.hex);
    drop(launcher.placed(&places));
    assert!(!bundle_damaged(&bundle).unwrap());
    let library = bundle.join(BUNDLE_LIBRARY_PATH);
    let mut bytes = fs::read(&library).unwrap();
    bytes[0] ^= 0xFF;
    fs::write(&library, &bytes).unwrap();
    assert!(bundle_damaged(&bundle).unwrap());
    assert_eq!(
        launcher.placed(&places).placement,
        Placement::Reused(bundle.clone())
    );
    assert!(discard_bundle(&bundle).unwrap());
    assert!(!bundle.exists());
    assert_eq!(
        launcher.placed(&places).placement,
        Placement::Written(bundle)
    );
}
