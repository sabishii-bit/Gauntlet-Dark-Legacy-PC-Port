use std::ffi::OsString;
use std::fs::{self, File};
use std::io::Read;
use std::path::Path;

use crate::entry_route::variable;

pub const SYSFS: &str = "/sys";
pub const EXPLICIT_SYNC_VARIABLE: &str = "__NV_DISABLE_EXPLICIT_SYNC";
pub const DMABUF_RENDERER_VARIABLE: &str = "WEBKIT_DISABLE_DMABUF_RENDERER";
pub const PLAYER_CHOICES: [&str; 4] = [
    EXPLICIT_SYNC_VARIABLE,
    DMABUF_RENDERER_VARIABLE,
    "WEBKIT_DISABLE_COMPOSITING_MODE",
    "WEBKIT_SKIA_ENABLE_CPU_RENDERING",
];

const SESSION_TYPE_VARIABLE: &str = "XDG_SESSION_TYPE";
const GAMESCOPE_DISPLAY_VARIABLE: &str = "GAMESCOPE_WAYLAND_DISPLAY";
const WAYLAND_SESSION_TYPE: &str = "wayland";
const WAYLAND_DISPLAY_VARIABLE: &str = "WAYLAND_DISPLAY";
const TURNED_ON: &str = "1";
const NVIDIA_MODULE: &str = "module/nvidia";
const DRM_CLASS: &str = "class/drm";
const CARD_PREFIX: &str = "card";
const CARD_VENDOR: &str = "device/vendor";
const NVIDIA_VENDOR: &str = "0x10de";
const MAX_VENDOR_BYTES: u64 = 16;
const APPLIED_LABEL: &str = "Web engine defaults";

pub type Assignment = (&'static str, &'static str);

pub fn defaults(
    environment: &[(OsString, OsString)],
    nvidia: bool,
    bundled: bool,
) -> Vec<Assignment> {
    let chosen = PLAYER_CHOICES
        .iter()
        .any(|name| variable(environment, name).is_some());
    if chosen {
        return Vec::new();
    }
    let gamescope =
        variable(environment, GAMESCOPE_DISPLAY_VARIABLE).is_some_and(|name| !name.is_empty());
    if !nvidia {
        return if bundled && gamescope {
            vec![(DMABUF_RENDERER_VARIABLE, TURNED_ON)]
        } else {
            Vec::new()
        };
    }
    let name = if wayland(environment) {
        EXPLICIT_SYNC_VARIABLE
    } else {
        DMABUF_RENDERER_VARIABLE
    };
    vec![(name, TURNED_ON)]
}

fn wayland(environment: &[(OsString, OsString)]) -> bool {
    variable(environment, SESSION_TYPE_VARIABLE).is_some_and(|kind| kind == WAYLAND_SESSION_TYPE)
        || variable(environment, WAYLAND_DISPLAY_VARIABLE).is_some_and(|name| !name.is_empty())
}

pub fn nvidia_present(sys_root: &Path) -> bool {
    sys_root.join(NVIDIA_MODULE).is_dir()
        && fs::read_dir(sys_root.join(DRM_CLASS)).is_ok_and(|cards| {
            cards
                .flatten()
                .filter(|card| {
                    card.file_name()
                        .as_encoded_bytes()
                        .starts_with(CARD_PREFIX.as_bytes())
                })
                .any(|card| nvidia_vendor(&card.path().join(CARD_VENDOR)))
        })
}

fn nvidia_vendor(path: &Path) -> bool {
    let mut vendor = String::new();
    File::open(path)
        .and_then(|file| file.take(MAX_VENDOR_BYTES).read_to_string(&mut vendor))
        .is_ok_and(|_| vendor.trim().eq_ignore_ascii_case(NVIDIA_VENDOR))
}

pub fn applied_line(applied: &[Assignment]) -> Option<String> {
    (!applied.is_empty()).then(|| {
        let assignments: Vec<String> = applied
            .iter()
            .map(|(name, value)| format!("{name}={value}"))
            .collect();
        format!("{APPLIED_LABEL}: {}", assignments.join(" "))
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    const COMPOSITING_VARIABLE: &str = "WEBKIT_DISABLE_COMPOSITING_MODE";
    const CPU_RENDERING_VARIABLE: &str = "WEBKIT_SKIA_ENABLE_CPU_RENDERING";
    const INTEL_VENDOR: &str = "0x8086\n";
    const NVIDIA_VENDOR_FILE: &str = "0x10de\n";

    type SessionCase = (&'static str, Vec<Assignment>, bool);

    fn environment(pairs: &[(&str, &str)]) -> Vec<(OsString, OsString)> {
        pairs
            .iter()
            .map(|(name, value)| (OsString::from(name), OsString::from(value)))
            .collect()
    }

    fn sessions() -> [SessionCase; 6] {
        [
            (
                "x11",
                vec![("DISPLAY", ":0"), (SESSION_TYPE_VARIABLE, "x11")],
                false,
            ),
            ("display only", vec![("DISPLAY", ":0")], false),
            (
                "wayland session",
                vec![("DISPLAY", ":0"), (SESSION_TYPE_VARIABLE, "wayland")],
                true,
            ),
            (
                "wayland display",
                vec![(WAYLAND_DISPLAY_VARIABLE, "wayland-0")],
                true,
            ),
            (
                "an empty wayland display",
                vec![("DISPLAY", ":0"), (WAYLAND_DISPLAY_VARIABLE, "")],
                false,
            ),
            (
                "wayland display in an x11 session",
                vec![
                    (SESSION_TYPE_VARIABLE, "x11"),
                    (WAYLAND_DISPLAY_VARIABLE, "wayland-1"),
                ],
                true,
            ),
        ]
    }

    #[test]
    fn nvidia_gets_one_default_for_its_session_unless_the_player_chose() {
        let choices = [
            None,
            Some((EXPLICIT_SYNC_VARIABLE, "0")),
            Some((DMABUF_RENDERER_VARIABLE, "0")),
            Some((COMPOSITING_VARIABLE, "1")),
            Some((CPU_RENDERING_VARIABLE, "1")),
            Some((DMABUF_RENDERER_VARIABLE, "")),
        ];
        for nvidia in [false, true] {
            for (session, pairs, wayland) in sessions() {
                for choice in choices {
                    let mut pairs = pairs.clone();
                    pairs.extend(choice);
                    let expected: Vec<Assignment> = match (nvidia, choice, wayland) {
                        (true, None, true) => vec![(EXPLICIT_SYNC_VARIABLE, "1")],
                        (true, None, false) => vec![(DMABUF_RENDERER_VARIABLE, "1")],
                        _ => Vec::new(),
                    };
                    assert_eq!(
                        defaults(&environment(&pairs), nvidia, false),
                        expected,
                        "{session} nvidia={nvidia} {choice:?}"
                    );
                }
            }
        }
    }

    #[test]
    fn a_bundled_window_under_gamescope_turns_the_dmabuf_renderer_off() {
        let gamescope = [
            ("GAMESCOPE_WAYLAND_DISPLAY", "gamescope-0"),
            ("DISPLAY", ":0"),
        ];
        assert_eq!(
            defaults(&environment(&gamescope), false, true),
            [(DMABUF_RENDERER_VARIABLE, "1")]
        );
        assert!(defaults(&environment(&gamescope), false, false).is_empty());
        assert!(
            defaults(
                &environment(&[("GAMESCOPE_WAYLAND_DISPLAY", "")]),
                false,
                true
            )
            .is_empty()
        );
        let chosen = [
            ("GAMESCOPE_WAYLAND_DISPLAY", "gamescope-0"),
            ("WEBKIT_DISABLE_COMPOSITING_MODE", "1"),
        ];
        assert!(defaults(&environment(&chosen), false, true).is_empty());
        assert!(defaults(&[], false, true).is_empty());
        assert_eq!(
            defaults(&environment(&gamescope), true, true),
            [(DMABUF_RENDERER_VARIABLE, "1")]
        );
    }

    #[test]
    fn every_player_choice_blocks_the_defaults() {
        assert_eq!(
            PLAYER_CHOICES,
            [
                "__NV_DISABLE_EXPLICIT_SYNC",
                "WEBKIT_DISABLE_DMABUF_RENDERER",
                COMPOSITING_VARIABLE,
                CPU_RENDERING_VARIABLE,
            ]
        );
        for name in PLAYER_CHOICES {
            for session in [
                vec![("DISPLAY", ":0")],
                vec![(WAYLAND_DISPLAY_VARIABLE, "wayland-0")],
            ] {
                let mut pairs = session.clone();
                pairs.push((name, "1"));
                assert!(
                    defaults(&environment(&pairs), true, false).is_empty(),
                    "{name}"
                );
            }
        }
    }

    #[test]
    fn only_the_exact_names_are_a_player_choice() {
        for unrelated in [
            ("webkit_disable_dmabuf_renderer", "1"),
            ("__nv_disable_explicit_sync", "1"),
            ("WEBKIT_FORCE_SANDBOX", "0"),
            ("__NV_PRIME_RENDER_OFFLOAD", "1"),
            ("WEBKIT_DISABLE_DMABUF_RENDERER_EXTRA", "1"),
        ] {
            let pairs = [("DISPLAY", ":0"), unrelated];
            assert_eq!(
                defaults(&environment(&pairs), true, false),
                [(DMABUF_RENDERER_VARIABLE, "1")],
                "{unrelated:?}"
            );
        }
    }

    #[test]
    fn no_session_variables_mean_x11() {
        assert_eq!(
            defaults(&[], true, false),
            [(DMABUF_RENDERER_VARIABLE, "1")]
        );
        assert!(defaults(&[], false, false).is_empty());
    }

    fn sysfs(modules: &[&str], cards: &[(&str, Option<&str>)]) -> tempfile::TempDir {
        let root = tempfile::tempdir().unwrap();
        for module in modules {
            fs::create_dir_all(root.path().join("module").join(module)).unwrap();
        }
        fs::create_dir_all(root.path().join(DRM_CLASS)).unwrap();
        for (card, vendor) in cards {
            let device = root.path().join(DRM_CLASS).join(card).join("device");
            fs::create_dir_all(&device).unwrap();
            if let Some(vendor) = vendor {
                fs::write(device.join("vendor"), vendor).unwrap();
            }
        }
        root
    }

    #[test]
    fn nvidia_needs_its_module_and_one_of_its_cards() {
        for (case, modules, cards, expected) in [
            ("nothing", &[][..], &[][..], false),
            (
                "nvidia",
                &["nvidia"][..],
                &[("card0", Some(NVIDIA_VENDOR_FILE))][..],
                true,
            ),
            (
                "hybrid",
                &["i915", "nvidia"][..],
                &[
                    ("card0", Some(INTEL_VENDOR)),
                    ("card0-eDP-1", None),
                    ("card1", Some(NVIDIA_VENDOR_FILE)),
                ][..],
                true,
            ),
            (
                "upper case",
                &["nvidia"][..],
                &[("card0", Some("0X10DE"))][..],
                true,
            ),
            (
                "intel only",
                &["nvidia"][..],
                &[("card0", Some(INTEL_VENDOR))][..],
                false,
            ),
            (
                "nouveau",
                &["nouveau"][..],
                &[("card0", Some(NVIDIA_VENDOR_FILE))][..],
                false,
            ),
            ("no card", &["nvidia"][..], &[][..], false),
            (
                "render node only",
                &["nvidia"][..],
                &[("renderD128", Some(NVIDIA_VENDOR_FILE))][..],
                false,
            ),
            ("no vendor", &["nvidia"][..], &[("card0", None)][..], false),
            (
                "another vendor's number",
                &["nvidia"][..],
                &[("card0", Some("0x10de0\n"))][..],
                false,
            ),
        ] {
            let root = sysfs(modules, cards);
            assert_eq!(nvidia_present(root.path()), expected, "{case}");
        }
        assert!(!nvidia_present(Path::new("/nonexistent-sysfs-root")));
    }

    #[test]
    fn a_vendor_file_is_read_only_to_its_bound() {
        let padded = format!("{NVIDIA_VENDOR_FILE}{}", " ".repeat(64));
        let root = sysfs(&["nvidia"], &[("card0", Some(&padded))]);
        assert!(nvidia_present(root.path()));
        let long = format!("{}{NVIDIA_VENDOR_FILE}", " ".repeat(16));
        let root = sysfs(&["nvidia"], &[("card0", Some(&long))]);
        assert!(!nvidia_present(root.path()));
    }

    #[test]
    fn the_applied_line_names_each_variable_and_value() {
        assert_eq!(applied_line(&[]), None);
        assert_eq!(
            applied_line(&[(DMABUF_RENDERER_VARIABLE, "1")]).as_deref(),
            Some("Web engine defaults: WEBKIT_DISABLE_DMABUF_RENDERER=1")
        );
        assert_eq!(
            applied_line(&[(EXPLICIT_SYNC_VARIABLE, "1"), ("B", "2")]).as_deref(),
            Some("Web engine defaults: __NV_DISABLE_EXPLICIT_SYNC=1 B=2")
        );
    }
}
