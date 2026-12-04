//! Holds lettering, geometry and paint effects to the embedded design values.

use super::{CssRule, stylesheet, stylesheets};
use sha2::{Digest, Sha256};
use std::collections::BTreeSet;
use std::fmt::Write;

/// Whitespace changes may reflow source without changing the recorded shadows.
fn collapsed(value: &str) -> String {
    value.split_whitespace().collect::<Vec<_>>().join(" ")
}

#[test]
fn no_filter_and_no_backdrop_filter() {
    for sheet in stylesheets() {
        for rule in sheet.rules {
            for declaration in rule.declarations {
                let name = declaration.name.to_ascii_lowercase();
                assert!(
                    name != "filter" && !name.ends_with("-filter"),
                    "{}:{}: {} is not permitted",
                    sheet.path.display(),
                    declaration.line,
                    declaration.name
                );
            }
        }
    }
}

#[test]
fn blending_is_the_floors_alone() {
    let mut floors = 0;
    for sheet in stylesheets() {
        for rule in sheet.rules {
            for declaration in rule.declarations {
                if declaration.name == "mix-blend-mode" {
                    assert_eq!(
                        rule.selector,
                        ".gdl-floor::before",
                        "{}:{}: only the floor may blend",
                        sheet.path.display(),
                        declaration.line
                    );
                    assert_eq!(
                        declaration.value,
                        "lighten",
                        "{}:{}: the floor must only raise paper channels",
                        sheet.path.display(),
                        declaration.line
                    );
                    floors += 1;
                }
            }
        }
    }
    assert_eq!(floors, 1, "styles:1: expected one floor blend");
}

/// The pulse preserves the measured trough, with no other animated property.
fn pulse_frames(rules: &[CssRule], keyframes: &CssRule) -> Result<(), (usize, &'static str)> {
    const FRAMES: [(&str, &str); 4] = [("0%", "1"), ("47%", ".5"), ("53%", ".5"), ("100%", "1")];
    let mut context = keyframes.contexts.clone();
    context.push(keyframes.selector.clone());
    let frames = rules
        .iter()
        .filter(|rule| rule.contexts.starts_with(&context))
        .collect::<Vec<_>>();
    if !keyframes.declarations.is_empty() || frames.len() != FRAMES.len() {
        return Err((keyframes.line, "the pulse must have exactly four frames"));
    }
    let mut seen = BTreeSet::new();
    for frame in frames {
        let Some((_, opacity)) = FRAMES
            .iter()
            .find(|(selector, _)| *selector == frame.selector)
        else {
            return Err((frame.line, "unexpected pulse frame selector"));
        };
        if frame.contexts != context || !seen.insert(frame.selector.as_str()) {
            return Err((frame.line, "nested or repeated pulse frame"));
        }
        if frame.declarations.len() != 1
            || frame.declarations[0].name != "opacity"
            || frame.declarations[0].value != *opacity
        {
            return Err((
                frame.line,
                "pulse frames must contain only the approved opacity",
            ));
        }
    }
    Ok(())
}

/// Only a complete pulse shorthand may opt in to motion; overrides are refused.
fn motion_rules(rules: &[CssRule]) -> Result<usize, (usize, &'static str)> {
    let mut keyframes = 0;
    for rule in rules {
        if rule.selector.contains("keyframes") {
            if rule.selector != "@keyframes gdl-pulse" {
                return Err((rule.line, "unexpected keyframes"));
            }
            pulse_frames(rules, rule)?;
            keyframes += 1;
        }
        for declaration in &rule.declarations {
            let name = declaration
                .name
                .trim_start_matches("-webkit-")
                .trim_start_matches("-moz-")
                .trim_start_matches("-o-");
            if name.starts_with("transition") {
                return Err((declaration.line, "transitions are not permitted"));
            }
            if name.starts_with("animation") {
                if !rule.contexts.iter().any(|context| {
                    collapsed(context) == "@media (prefers-reduced-motion: no-preference)"
                }) {
                    return Err((
                        declaration.line,
                        "animation requires the reduced-motion opt-in",
                    ));
                }
                if name != "animation"
                    || collapsed(&declaration.value) != "gdl-pulse 1.417s linear 3"
                {
                    return Err((
                        declaration.line,
                        "only the complete pulse shorthand may animate",
                    ));
                }
            }
        }
    }
    Ok(keyframes)
}

#[test]
fn nothing_moves_but_the_pulse() {
    let mut keyframes = 0;
    for sheet in stylesheets() {
        keyframes += motion_rules(&sheet.rules)
            .unwrap_or_else(|(line, error)| panic!("{}:{line}: {error}", sheet.path.display()));
    }
    assert_eq!(keyframes, 1, "styles:1: expected only gdl-pulse keyframes");
}

#[test]
fn the_motion_guard_refuses_changed_frames_and_animation_overrides() {
    const PULSE: &str = "@keyframes gdl-pulse {
        0% { opacity: 1; }
        47% { opacity: .5; }
        53% { opacity: .5; }
        100% { opacity: 1; }
    }";
    const ANIMATION: &str = "@media (prefers-reduced-motion: no-preference) {
        .gdl-item:is(:hover,:focus-visible) .gdl-glow:not(.gdl-core) {
            animation: gdl-pulse 1.417s linear 3;
        }
    }";
    let approved = format!("{PULSE}\n{ANIMATION}");
    assert_eq!(motion_rules(&super::read_css(&approved).unwrap()), Ok(1));
    for changed in [
        approved.replace("opacity: .5;", "opacity: .5; transform: translateX(100px);"),
        approved.replace("opacity: .5;", "opacity: 0;"),
        approved.replace("47%", "46%"),
        approved.replace("53%", "47%"),
        approved.replace("53% { opacity: .5; }", ""),
        approved.replace(
            "1.417s linear 3;",
            "1.417s linear 3; animation-iteration-count: infinite;",
        ),
        approved.replace(
            "1.417s linear 3;",
            "1.417s linear 3; -webkit-animation-duration: 1s;",
        ),
        approved.replace("1.417s linear 3", "linear 3"),
        approved.replace("1.417s linear 3", "1.417s linear infinite"),
        approved.replace("no-preference", "reduce"),
    ] {
        assert!(
            motion_rules(&super::read_css(&changed).unwrap()).is_err(),
            "accepted altered motion: {changed}"
        );
    }
}

/// Each var() has a declared name or its own fallback; nested fallbacks are checked too.
fn variables(value: &str) -> Vec<(&str, bool)> {
    let mut variables = Vec::new();
    let mut rest = value;
    while let Some(offset) = rest.find("var(") {
        rest = &rest[offset + "var(".len()..];
        let end = rest.find([',', ')']).expect("a parsed var() has its end");
        variables.push((rest[..end].trim(), rest.as_bytes()[end] == b','));
    }
    variables
}

#[test]
fn every_custom_property_used_is_defined() {
    let sheets = stylesheets();
    let defined: BTreeSet<&str> = sheets
        .iter()
        .flat_map(|sheet| &sheet.rules)
        .flat_map(|rule| &rule.declarations)
        .filter(|declaration| declaration.name.starts_with("--"))
        .map(|declaration| declaration.name.as_str())
        .collect();
    for sheet in &sheets {
        for rule in &sheet.rules {
            for declaration in &rule.declarations {
                for (name, fallback) in variables(&declaration.value) {
                    assert!(
                        name.starts_with("--") && (fallback || defined.contains(name)),
                        "{}:{}: {name} has no definition or fallback",
                        sheet.path.display(),
                        declaration.line
                    );
                }
            }
        }
    }
}

#[test]
fn nested_variable_fallbacks_are_not_skipped() {
    assert_eq!(
        variables("var(--ms, .5px) var(--mc, var(--marble-rim))"),
        [("--ms", true), ("--mc", true), ("--marble-rim", false)]
    );
}

#[test]
fn the_glows_are_the_approved_ones() {
    const GLOWS: [(&str, &str); 5] = [
        (
            "--haze",
            "1c2fe3a256f136ba461b7c26a8036c0258c71ad7e83621d5d4d812d2396314d1",
        ),
        (
            "--haze-core",
            "6dcfbe1c271a62baa66a36f51d64ff630658e2f06f1317125b01df7ad198db92",
        ),
        (
            "--haze-sm",
            "81b9bc1c5ba23618a4690702699729312000c243cf7943b600fc14d937b358b0",
        ),
        (
            "--haze-sm-core",
            "5b8780e900eabf762a4e1c7483f422bda92a4b29a259d40223f78e6ba5beca84",
        ),
        (
            "--haze-dark",
            "9b0ae0c16b440cca6631cc922facba15781e873bf8f9ba772ed76439d94c1ad1",
        ),
    ];
    let sheet = stylesheet("tokens.css");
    for (name, expected) in GLOWS {
        let declaration = sheet.declaration(":root", name);
        let mut hash = String::new();
        for byte in Sha256::digest(collapsed(&declaration.value).as_bytes()) {
            write!(hash, "{byte:02x}").unwrap();
        }
        assert_eq!(
            hash,
            expected,
            "{}:{}: {name} shadows changed",
            sheet.path.display(),
            declaration.line
        );
    }
    for sheet in stylesheets() {
        for rule in sheet.rules {
            for declaration in rule.declarations {
                if declaration.name.starts_with("--haze") {
                    assert!(
                        GLOWS.iter().any(|(name, _)| *name == declaration.name)
                            && sheet
                                .path
                                .file_name()
                                .is_some_and(|name| name == "tokens.css")
                            && rule.selector == ":root"
                            && rule.contexts.is_empty(),
                        "{}:{}: glow values must have one unconditional token definition",
                        sheet.path.display(),
                        declaration.line
                    );
                }
            }
        }
    }
}

#[test]
fn the_frame_is_the_approved_geometry() {
    const FRAME: [(&str, &str); 9] = [
        ("--top-w1", "clamp(12px, calc(24 * var(--u)), 24px)"),
        ("--top-page", "clamp(2px, calc((100vh - 560px) / 35), 4px)"),
        ("--head-h", "clamp(44px, calc(52 * var(--u)), 52px)"),
        ("--foot-h", "clamp(46px, calc(54 * var(--u)), 54px)"),
        ("--lip-h", "clamp(52px, calc(138 * var(--u) - 38px), 110px)"),
        ("--roll-drop", "clamp(7px, calc(10 * var(--u)), 10px)"),
        ("--roll-end-r", "clamp(132px, calc(200 * var(--u)), 240px)"),
        ("--roll-end-l", "clamp(80px, calc(120 * var(--u)), 144px)"),
        (
            "--content-top",
            "clamp(46px, calc(129 * var(--u) - 36px), 103px)",
        ),
    ];
    let sheet = stylesheet("tokens.css");
    for (name, expected) in FRAME {
        let declaration = sheet.declaration(":root", name);
        assert_eq!(
            collapsed(&declaration.value),
            expected,
            "{}:{}: {name} geometry changed",
            sheet.path.display(),
            declaration.line
        );
    }
    for (name, expected) in [
        ("--u", "min(calc(100vw / 1080), calc(100vh / 700))"),
        (
            "--t",
            "min(calc(100vw * var(--z) / 1080), calc(100vh * var(--z) / 700))",
        ),
    ] {
        let declaration = sheet.declaration(":root", name);
        assert_eq!(
            collapsed(&declaration.value),
            expected,
            "{}:{}: {name} scale changed",
            sheet.path.display(),
            declaration.line
        );
    }
}

#[test]
fn the_faces_are_declared_as_approved() {
    let sheet = stylesheet("fonts.css");
    let faces = sheet
        .rules
        .iter()
        .filter(|rule| rule.selector == "@font-face")
        .collect::<Vec<_>>();
    assert_eq!(
        faces.len(),
        3,
        "{}:1: expected three embedded faces",
        sheet.path.display()
    );
    for (family, file, weight, range, adjustment) in [
        (
            "'GDL AJ'",
            "AuntJudy.ttf",
            "400 700",
            Some("U+0020-0022,U+0027,U+002C,U+002E,U+003A-003B,U+003F,U+0041-005A,U+0061-007A"),
            None,
        ),
        ("'GDL Fig'", "MedievalSharp.ttf", "400", None, Some("97.1%")),
        (
            "'GDL Point'",
            "AlmendraSC-Regular.ttf",
            "400",
            Some("U+002E"),
            Some("133.7%"),
        ),
    ] {
        let matched = faces
            .iter()
            .filter(|rule| {
                rule.declarations.iter().any(|declaration| {
                    declaration.name == "font-family" && declaration.value == family
                })
            })
            .collect::<Vec<_>>();
        assert_eq!(
            matched.len(),
            1,
            "{}:1: missing or duplicate face {family}",
            sheet.path.display()
        );
        let face = matched[0];
        assert!(
            face.contexts.is_empty(),
            "{}:{}: embedded faces must be unconditional",
            sheet.path.display(),
            face.line
        );
        let mut expected = vec![
            ("font-family", family.to_owned()),
            ("src", format!("url(../fonts/{file})")),
            ("font-weight", weight.to_owned()),
            ("font-display", "block".to_owned()),
        ];
        if let Some(range) = range {
            expected.push(("unicode-range", range.to_owned()));
        }
        if let Some(adjustment) = adjustment {
            expected.push(("size-adjust", adjustment.to_owned()));
        }
        assert_eq!(
            face.declarations.len(),
            expected.len(),
            "{}:{}: unexpected face declaration",
            sheet.path.display(),
            face.line
        );
        for (name, expected) in expected {
            let declarations = face
                .declarations
                .iter()
                .filter(|declaration| declaration.name == name)
                .collect::<Vec<_>>();
            assert_eq!(
                declarations.len(),
                1,
                "{}:{}: missing or duplicate {family} {name}",
                sheet.path.display(),
                face.line
            );
            let actual = if name == "unicode-range" {
                declarations[0].value.replace(' ', "")
            } else {
                collapsed(&declarations[0].value)
            };
            assert_eq!(
                actual,
                expected,
                "{}:{}: {family} {name} changed",
                sheet.path.display(),
                declarations[0].line
            );
        }
    }
}
