use std::ffi::OsString;
use std::path::{Path, PathBuf};

use gdl_install::LAUNCHER_IDENTIFIER;
use gdl_install::window_copy::{
    CopyError, CopyEvent, PlaceKind, Placement, ProbeStatus, SkipReason,
};

use super::recorded::{
    HOME, Placed, Recorded, bundled, carried, env, os, os_error, refused_rule, run,
};
use crate::entry::window_environment;

const WEBKIT_LINE: &str = "/proc/self/fd/5: error while loading shared libraries: \
                           libwebkit2gtk-4.1.so.0: cannot open shared object file: No such \
                           file or directory";
const BUNDLE_HEX: &str = "9a9a9a9a9a9a9a9a9a9a9a9a9a9a9a9a9a9a9a9a9a9a9a9a9a9a9a9a9a9a9a9a";

fn bundle_folder() -> PathBuf {
    Path::new(HOME)
        .join(".cache")
        .join(LAUNCHER_IDENTIFIER)
        .join("bin/window")
        .join(BUNDLE_HEX)
}

fn reused() -> Placed {
    Placed::Window {
        placement: Placement::Reused(bundle_folder()),
        place: Some(0),
        events: Vec::new(),
    }
}

fn names(environment: &[(OsString, OsString)]) -> Vec<String> {
    environment
        .iter()
        .map(|(name, _)| name.to_string_lossy().into_owned())
        .collect()
}

fn launched_args(system: &Recorded) -> Vec<OsString> {
    system.execs[0].0[5..].to_vec()
}

#[test]
fn a_bundle_is_placed_in_the_cache_first() {
    let (_, system) = run(Recorded::new(), bundled(), &[]);
    let file = &system.events()[1];
    assert!(
        file.starts_with("file path=") && file.contains(" window=") && file.contains(" sha256="),
        "{file}"
    );
    let places: Vec<PlaceKind> = system.places[0].iter().map(|place| place.kind).collect();
    assert_eq!(places, [PlaceKind::Cache, PlaceKind::Runtime]);
    assert_eq!(
        system.places[0][0].folder(),
        Path::new(HOME)
            .join(".cache")
            .join(LAUNCHER_IDENTIFIER)
            .join("bin/window")
    );
}

#[test]
fn only_a_bundle_moves_the_library_path_aside() {
    let host = env(&[
        ("HOME", HOME),
        ("LD_LIBRARY_PATH", "/steam/lib"),
        ("GDL_HOST_LD_LIBRARY_PATH", "/stale"),
        ("LD_PRELOAD", "/steam/overlay.so"),
        ("APPIMAGE", "/x.AppImage"),
    ]);
    assert_eq!(
        names(&window_environment(&host, true)),
        ["HOME", "LD_PRELOAD", "GDL_HOST_LD_LIBRARY_PATH"]
    );
    assert_eq!(
        names(&window_environment(&host, false)),
        ["HOME", "LD_LIBRARY_PATH", "LD_PRELOAD"]
    );
    let mut system = Recorded::new();
    system.env.push((
        OsString::from("LD_LIBRARY_PATH"),
        OsString::from("/steam/lib"),
    ));
    let (_, system) = run(system, bundled(), &[]);
    let (_, given) = &system.execs[0];
    assert!(names(given).contains(&"GDL_HOST_LD_LIBRARY_PATH".to_owned()));
    assert!(!names(given).contains(&"LD_LIBRARY_PATH".to_owned()));
    assert_eq!(system.probed[0].1, *given);
}

#[test]
fn handed_routes_reach_the_window_byte_for_byte() {
    for args in [
        &["--after-update", "4242"][..],
        &["--after-game", "7"],
        &["--play-after-update", "9"],
        &["--after-launcher", "3"],
    ] {
        let (_, system) = run(Recorded::new(), bundled(), args);
        assert_eq!(launched_args(&system), os(args), "{args:?}");
    }
}

#[test]
fn a_plain_starts_relative_paths_become_absolute_for_a_bundle_only() {
    let args = [
        "--directory",
        "Games/Gauntlet",
        "disc.iso",
        "/media/disc.iso",
    ];
    let (_, system) = run(Recorded::new(), bundled(), &args);
    let downloads = Path::new(HOME).join("Downloads");
    assert_eq!(
        launched_args(&system),
        [
            OsString::from("--directory"),
            downloads.join("Games/Gauntlet").into_os_string(),
            downloads.join("disc.iso").into_os_string(),
            OsString::from("/media/disc.iso"),
        ]
    );
    let (_, system) = run(Recorded::new(), carried(), &args);
    assert_eq!(launched_args(&system), os(&args));
    let mut lost = Recorded::new();
    lost.cwd = None;
    let (_, system) = run(lost, bundled(), &args);
    assert_eq!(launched_args(&system), os(&args));
}

#[test]
fn a_full_place_is_logged_and_no_place_left_refuses() {
    let full = Path::new(HOME)
        .join(".cache")
        .join(LAUNCHER_IDENTIFIER)
        .join("bin/window");
    let system = Recorded::new().placing(Placed::Window {
        placement: Placement::Written(bundle_folder()),
        place: Some(1),
        events: vec![CopyEvent::Skipped {
            folder: full.clone(),
            why: SkipReason::Io(os_error(libc::ENOSPC)),
        }],
    });
    let (_, system) = run(system, bundled(), &[]);
    let skipped = format!("skip place={} why=io error=ENOSPC", full.display());
    assert!(system.events().contains(&skipped), "{:?}", system.events());
    let system = Recorded::new().placing(Placed::Failed(CopyError::NoRunnablePlace(
        std::io::Error::other("no place may hold the window bundle"),
    )));
    let (_, system) = run(system, bundled(), &[]);
    assert_eq!(refused_rule(&system).as_deref(), Some("noRunnablePlace"));
    assert!(system.execs.is_empty());
}

#[test]
fn places_all_short_of_space_refuse_as_a_full_disk_unless_one_could_not_run() {
    let full = || Placed::Failed(CopyError::NoSpace(os_error(libc::ENOSPC)));
    let (_, system) = run(Recorded::new().placing(full()), bundled(), &[]);
    assert_eq!(refused_rule(&system).as_deref(), Some("noSpace"));
    assert!(system.execs.is_empty());
    let system = Recorded::new()
        .placing(Placed::Window {
            placement: Placement::Written(bundle_folder()),
            place: Some(0),
            events: Vec::new(),
        })
        .probing(ProbeStatus::NotStarted(os_error(libc::EACCES)), "")
        .placing(full());
    let (_, system) = run(system, bundled(), &[]);
    assert_eq!(system.places.len(), 2);
    assert_eq!(refused_rule(&system).as_deref(), Some("noRunnablePlace"));
}

#[test]
fn a_bundles_loader_failure_names_the_library_not_a_package() {
    let system = Recorded::new()
        .probing(ProbeStatus::Exited(127), WEBKIT_LINE)
        .probing(ProbeStatus::Exited(127), WEBKIT_LINE);
    let (_, system) = run(system, bundled(), &[]);
    assert_eq!(refused_rule(&system).as_deref(), Some("libraryMissing"));
    assert!(
        system
            .events()
            .iter()
            .any(|event| event.starts_with("refused rule=libraryMissing library=libwebkit2gtk")),
        "{:?}",
        system.events()
    );
    let (_, system) = run(
        Recorded::new().probing(ProbeStatus::Exited(127), WEBKIT_LINE),
        carried(),
        &[],
    );
    assert_eq!(refused_rule(&system).as_deref(), Some("webkitMissing"));
}

#[test]
fn a_damaged_reused_bundle_is_discarded_and_placed_once_more() {
    let mut system = Recorded::new()
        .placing(reused())
        .probing(ProbeStatus::Exited(127), WEBKIT_LINE);
    system.damaged = true;
    let (_, system) = run(system, bundled(), &[]);
    assert_eq!(system.discarded, [bundle_folder()]);
    let pruned = format!("pruned path={} why=damaged", bundle_folder().display());
    assert!(system.events().contains(&pruned), "{:?}", system.events());
    assert_eq!(system.places.len(), 2);
    assert_eq!(system.execs.len(), 1);
    let healthy = Recorded::new()
        .placing(reused())
        .probing(ProbeStatus::Exited(127), WEBKIT_LINE);
    let (_, system) = run(healthy, bundled(), &[]);
    assert_eq!(system.discarded, [bundle_folder()]);
    assert_eq!(system.places.len(), 1);
    assert!(system.execs.is_empty());
    assert_eq!(refused_rule(&system).as_deref(), Some("libraryMissing"));
}
