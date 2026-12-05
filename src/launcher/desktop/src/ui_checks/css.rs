//! Holds lettering, geometry and paint effects to the embedded design values.

use super::{CssRule, stylesheet, stylesheets};
use sha2::{Digest, Sha256};
use std::collections::{BTreeMap, BTreeSet};
use std::fmt::Write;

/// Marble's contrast relies on lettering staying in the large-text size range.
const MARBLE_MIN_PX: f64 = 24.0;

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

fn compact_ascii(value: &str) -> String {
    value
        .chars()
        .filter(|character| !character.is_ascii_whitespace())
        .map(|character| character.to_ascii_lowercase())
        .collect()
}

fn without_important(value: &str) -> Option<&str> {
    let (body, priority) = value.rsplit_once('!')?;
    (compact_ascii(priority) == "important").then(|| body.trim())
}

/// Forced palettes must not depend on selector specificity or unforced glyph paint.
fn forced_colours_rules(rules: &[CssRule]) -> Result<usize, (usize, &'static str)> {
    const ACTIVE: &str = "@media(forced-colors:active)";
    const NONE: &str = "@media(forced-colors:none)";
    let mut forced = 0;
    for rule in rules {
        let contexts = rule
            .contexts
            .iter()
            .map(|context| compact_ascii(context))
            .collect::<Vec<_>>();
        if contexts.iter().any(|context| {
            context.contains("forced-colors") && context != ACTIVE && context != NONE
        }) {
            return Err((rule.line, "forced-colour media queries must stand alone"));
        }
        let active = contexts.iter().any(|context| context == ACTIVE);
        let none = contexts.iter().any(|context| context == NONE);
        for declaration in &rule.declarations {
            if active {
                if without_important(&declaration.value).is_none() {
                    return Err((
                        declaration.line,
                        "every forced-colour declaration must be important",
                    ));
                }
                forced += 1;
            } else if (declaration.name == "-webkit-text-fill-color"
                || declaration.name.starts_with("-webkit-text-stroke"))
                && !none
            {
                return Err((
                    declaration.line,
                    "glyph fills and strokes require forced-colors: none",
                ));
            }
        }
    }
    Ok(forced)
}

#[test]
fn the_forced_colours_block_wins() {
    let mut declarations = 0;
    for sheet in stylesheets() {
        declarations += forced_colours_rules(&sheet.rules)
            .unwrap_or_else(|(line, error)| panic!("{}:{line}: {error}", sheet.path.display()));
    }
    assert!(declarations > 0, "styles:1: missing forced-colour rules");
}

#[test]
fn the_forced_colours_guard_refuses_lost_priority_and_unprotected_paint() {
    const APPROVED: &str = "
        @media (forced-colors: none) {
            .gdl-item:is(.is-sel, :hover) .gdl-label {
                -webkit-text-fill-color: white;
                -webkit-text-stroke: .3px white;
                -webkit-text-stroke-color: white;
                -webkit-text-stroke-width: .3px;
            }
        }
        @media (forced-colors: active) {
            .gdl-label { color: CanvasText !important;
                -webkit-text-fill-color: CanvasText !important; }
            .gdl-item { border: 2px solid ButtonText !important; }
        }";
    assert_eq!(
        forced_colours_rules(&super::read_css(APPROVED).unwrap()),
        Ok(3)
    );
    for changed in [
        APPROVED.replace(" !important", ""),
        APPROVED.replace("ButtonText !important", "ButtonText"),
        APPROVED.replace("(forced-colors: none)", "(min-width: 600px)"),
        APPROVED.replace("(forced-colors: none)", "(forced-colors: none), screen"),
        APPROVED.replace("(forced-colors: active)", "(forced-colors: active), screen"),
        format!("{APPROVED}\n.gdl-link {{ -webkit-text-stroke-width: .3px; }}"),
    ] {
        assert!(
            forced_colours_rules(&super::read_css(&changed).unwrap()).is_err(),
            "accepted unprotected glyph paint: {changed}"
        );
    }
    assert_eq!(
        forced_colours_rules(
            &super::read_css(&APPROVED.replace("!important", "! IMPORTANT")).unwrap()
        ),
        Ok(3)
    );
}

fn function_arguments<'a>(value: &'a str, function: &str) -> Option<Vec<&'a str>> {
    let body = value
        .strip_prefix(function)?
        .strip_prefix('(')?
        .strip_suffix(')')?;
    let mut depth = 0;
    let mut start = 0;
    let mut arguments = Vec::new();
    for (index, character) in body.char_indices() {
        match character {
            '(' => depth += 1,
            ')' => depth -= 1,
            ',' if depth == 0 => {
                arguments.push(body[start..index].trim());
                start = index + 1;
            }
            _ => {}
        }
    }
    arguments.push(body[start..].trim());
    Some(arguments)
}

/// A floor is proved from fixed lower bounds, never from the viewport's current size.
fn size_floor(
    value: &str,
    tokens: &BTreeMap<&str, Vec<&str>>,
    visiting: &mut BTreeSet<String>,
) -> Option<f64> {
    let value = without_important(value).unwrap_or(value).trim();
    if let Some(pixels) = value.strip_suffix("px") {
        return pixels.parse::<f64>().ok().filter(|value| value.is_finite());
    }
    if let Some(arguments) = function_arguments(value, "var") {
        let name = *arguments.first()?;
        if !visiting.insert(name.to_owned()) {
            return None;
        }
        let floor = if let Some(values) = tokens.get(name) {
            values
                .iter()
                .map(|value| size_floor(value, tokens, visiting))
                .collect::<Option<Vec<_>>>()
                .and_then(|floors| floors.into_iter().reduce(f64::min))
        } else {
            arguments
                .get(1)
                .and_then(|fallback| size_floor(fallback, tokens, visiting))
        };
        visiting.remove(name);
        return floor;
    }
    if let Some(arguments) = function_arguments(value, "clamp") {
        return (arguments.len() == 3)
            .then(|| size_floor(arguments[0], tokens, visiting))
            .flatten();
    }
    if let Some(arguments) = function_arguments(value, "max") {
        return arguments
            .iter()
            .filter_map(|argument| size_floor(argument, tokens, visiting))
            .reduce(f64::max);
    }
    if let Some(arguments) = function_arguments(value, "min") {
        return arguments
            .iter()
            .map(|argument| size_floor(argument, tokens, visiting))
            .collect::<Option<Vec<_>>>()?
            .into_iter()
            .reduce(f64::min);
    }
    None
}

fn selector_names_class(selector: &str, class: &str) -> bool {
    selector.match_indices(class).any(|(index, _)| {
        selector[index + class.len()..]
            .chars()
            .next()
            .is_none_or(|character| {
                !character.is_ascii_alphanumeric() && character != '-' && character != '_'
            })
    })
}

/// Layout and paint rules inherit the four carriers' guarded size defaults.
fn marble_sizes(rules: &[&CssRule]) -> Result<(), (usize, usize, &'static str)> {
    const CARRIERS: [&str; 4] = [".gdl-marble", ".gdl-word", ".gdl-item", ".gdl-runin"];
    let mut tokens = BTreeMap::<&str, Vec<&str>>::new();
    for declaration in rules.iter().flat_map(|rule| &rule.declarations) {
        if declaration.name.starts_with("--") {
            tokens
                .entry(&declaration.name)
                .or_default()
                .push(&declaration.value);
        }
    }
    let mut defaults = BTreeSet::new();
    for (index, rule) in rules.iter().enumerate() {
        if !CARRIERS
            .iter()
            .chain([&".gdl-title"])
            .any(|class| selector_names_class(&rule.selector, class))
        {
            continue;
        }
        let sizes = rule
            .declarations
            .iter()
            .filter(|declaration| matches!(declaration.name.as_str(), "all" | "font" | "font-size"))
            .collect::<Vec<_>>();
        let important = sizes
            .iter()
            .any(|declaration| without_important(&declaration.value).is_some());
        let size = sizes
            .iter()
            .rev()
            .find(|declaration| !important || without_important(&declaration.value).is_some());
        let Some(size) = size else { continue };
        if size.name != "font-size"
            || !size_floor(&size.value, &tokens, &mut BTreeSet::new())
                .is_some_and(|floor| floor >= MARBLE_MIN_PX)
        {
            return Err((
                index,
                size.line,
                "marble lettering needs a proved floor of 24px",
            ));
        }
        if rule.contexts.is_empty() && CARRIERS.contains(&rule.selector.as_str()) {
            defaults.insert(rule.selector.as_str());
        }
    }
    if defaults.len() != CARRIERS.len() {
        return Err((
            0,
            1,
            "every marble carrier needs an unconditional size default",
        ));
    }
    Ok(())
}

#[test]
fn every_marble_is_24px_or_more() {
    let sheets = stylesheets();
    let located = sheets
        .iter()
        .flat_map(|sheet| sheet.rules.iter().map(|rule| (&sheet.path, rule)))
        .collect::<Vec<_>>();
    let rules = located.iter().map(|(_, rule)| *rule).collect::<Vec<_>>();
    if let Err((index, line, error)) = marble_sizes(&rules) {
        panic!("{}:{line}: {error}", located[index].0.display());
    }
}

#[test]
fn the_marble_guard_refuses_small_missing_and_overridden_floors() {
    const APPROVED: &str = "
        :root { --size-heading: clamp(24px, 5vw, 30px);
            --size-item: clamp(24px, 6vw, 34px); }
        .gdl-marble { font-size: max(24px, 1em); }
        .gdl-word { font-size: var(--size-heading); }
        .gdl-word > span { grid-area: 1 / 1; }
        .gdl-item { font: inherit; font-size: var(--size-item); }
        .gdl-runin { font-size: max(24px, 1.12em); }
        .gdl-item:hover .gdl-label { color: white; }";
    let check = |css: &str| {
        let rules = super::read_css(css).unwrap();
        marble_sizes(&rules.iter().collect::<Vec<_>>())
    };
    assert_eq!(check(APPROVED), Ok(()));
    for changed in [
        APPROVED.replace("clamp(24px", "clamp(23px"),
        APPROVED.replace("max(24px", "max(23px"),
        APPROVED.replace("font-size: var(--size-heading);", "font-size: 1.2em;"),
        APPROVED.replace("font-size: var(--size-heading);", ""),
        APPROVED.replace("font-size: var(--size-item);", "font: inherit;"),
        APPROVED.replace("font: inherit;", "font: inherit !important;"),
        APPROVED.replace("font-size: var(--size-item);", "font-size: var(--missing);"),
        format!("{APPROVED} @media (max-width: 400px) {{ .gdl-item {{ font-size: 23px; }} }}"),
        format!("{APPROVED} .small {{ --size-item: clamp(23px, 5vw, 30px); }}"),
        format!("{APPROVED} .small {{ --size-item: var(--size-item); }}"),
        format!("{APPROVED} .gdl-item {{ all: initial; }}"),
    ] {
        assert!(check(&changed).is_err(), "accepted small marble: {changed}");
    }
    assert_eq!(
        check(&format!(
            "{APPROVED} .gdl-item {{ font-size: min(var(--size-item), max(24px, 1em)); }}"
        )),
        Ok(())
    );
    assert_eq!(
        check(&format!(
            "{APPROVED} .gdl-item-description {{ font-size: 12px; }}"
        )),
        Ok(())
    );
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

#[test]
fn the_dialog_art_never_widens_its_dialog() {
    // The paper's overhang would otherwise widen every dialog into a sideways scroll.
    let components = stylesheet("components.css");
    assert_eq!(
        components
            .declaration(".gdl-dialog-scroll > .gdl-art", "overflow-x")
            .value,
        "clip"
    );
}

#[test]
fn only_the_leading_choice_reaches_into_the_margin() {
    // A link wrapped under the choices keeps to the words' edge, inside their floor.
    let pages = stylesheet("pages.css");
    for rule in pages
        .rules
        .iter()
        .filter(|rule| rule.selector == ".gdl-source-choices")
    {
        for declaration in &rule.declarations {
            assert!(
                !declaration.name.starts_with("margin"),
                "{}:{}: the whole choices row reaches past its floor",
                pages.path.display(),
                declaration.line
            );
        }
    }
    assert_eq!(
        collapsed(
            &pages
                .declaration(".gdl-source-choices > :first-child", "margin-left")
                .value
        ),
        "calc(-1 * var(--step-choice-pad))"
    );
}

#[test]
fn a_folder_name_wider_than_its_row_column_wraps_inside_it() {
    let pages = stylesheet("pages.css");
    for (name, value) in [
        ("display", "inline-block"),
        ("white-space", "normal"),
        ("overflow-wrap", "anywhere"),
    ] {
        assert_eq!(
            pages
                .declaration(".gdl-row-path .gdl-path > span", name)
                .value,
            value
        );
    }
}

#[test]
fn a_link_among_the_choices_keeps_its_target_in_flow() {
    // Wrapped under an item, a link's target would otherwise reach over the item and the words.
    let pages = stylesheet("pages.css");
    assert_eq!(
        pages
            .declaration(".gdl-source-choices > .gdl-link", "min-height")
            .value,
        "var(--control-target)"
    );
}
