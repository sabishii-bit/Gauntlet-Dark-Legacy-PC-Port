//! Holds lettering, geometry and paint effects to the embedded design values.

use super::{CssRule, Declaration, JsKind, stylesheet, stylesheets};
use sha2::{Digest, Sha256};
use std::collections::{BTreeMap, BTreeSet};
use std::fmt::Write;

/// Marble's contrast relies on lettering staying in the large-text size range.
const MARBLE_MIN_PX: f64 = 24.0;

/// The forced-colours context as the checks compare it, without spaces: the system draws its own
/// palette and marks there.
const FORCED_ACTIVE: &str = "@media(forced-colors:active)";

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

/// Whether a declaration names an app region, the engines' own way to move a window by its page.
fn app_region(name: &str) -> bool {
    name.ends_with("app-region")
}

/// No stylesheet declares an app region: the window moves only through the page's own fold, so the
/// system's menu never opens over the page and the page always sees its own right-click.
fn app_regions(rules: &[CssRule]) -> Result<(), (usize, &'static str)> {
    for rule in rules {
        for declaration in &rule.declarations {
            if app_region(&declaration.name) {
                return Err((declaration.line, "the page never declares a window region"));
            }
        }
    }
    Ok(())
}

#[test]
fn no_app_region() {
    for sheet in stylesheets() {
        app_regions(&sheet.rules)
            .unwrap_or_else(|(line, error)| panic!("{}:{line}: {error}", sheet.path.display()));
    }
    assert_eq!(
        app_regions(&super::read_css(".gdl-fold { cursor: default; }").unwrap()),
        Ok(())
    );
    for source in [
        ".gdl-fold { app-region: drag; }",
        ".gdl-fold { -webkit-app-region: drag; }",
        ".gdl-fold { -WEBKIT-APP-REGION: drag; }",
        ".gdl-bar { app-region: no-drag; }",
        "@media (forced-colors: none) { .gdl-scroll { -webkit-app-region: drag !important; } }",
    ] {
        assert!(
            app_regions(&super::read_css(source).unwrap()).is_err(),
            "accepted {source}"
        );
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
        .gdl-item:hover .gdl-glow:not(.gdl-core) {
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
    const NONE: &str = "@media(forced-colors:none)";
    let mut forced = 0;
    for rule in rules {
        let contexts = rule
            .contexts
            .iter()
            .map(|context| compact_ascii(context))
            .collect::<Vec<_>>();
        if contexts.iter().any(|context| {
            context.contains("forced-colors") && context != FORCED_ACTIVE && context != NONE
        }) {
            return Err((rule.line, "forced-colour media queries must stand alone"));
        }
        let active = contexts.iter().any(|context| context == FORCED_ACTIVE);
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
            .gdl-item:hover .gdl-label {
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

/// The boxes that cover the whole window, or a whole dialog, round the scroll's own art, by every
/// name a selector reaches them by: the scroll is the page's `main`, a confirmation a `dialog`, and
/// `*` is every box. Anything they paint would fill the transparent margins round the scroll.
const WINDOW_BOXES: [&str; 12] = [
    "html",
    "body",
    ":root",
    "#gdl-root",
    ".gdl",
    ".gdl-scroll",
    "main",
    ".gdl-art",
    ".gdl-dialog",
    "dialog",
    "::backdrop",
    "*",
];

/// Whether a declaration draws an edge round its box: an outline or a border, a border image
/// among them, unless its width, style or colour leaves nothing to see.
fn paints_edge(name: &str, value: &str) -> bool {
    let edge = (name.starts_with("outline") && name != "outline-offset")
        || (name.starts_with("border")
            && !name.ends_with("radius")
            && !matches!(name, "border-collapse" | "border-spacing"));
    edge && !value
        .split_whitespace()
        .any(|part| matches!(part, "0" | "0px" | "none" | "transparent"))
}

/// Whether a compound selector names `name`: a class, an id or a pseudo-element anywhere in it, or
/// an element at its start.
fn compound_names(compound: &str, name: &str) -> bool {
    if name.starts_with(['.', '#', ':']) {
        selector_names_class(compound, name)
    } else {
        compound.strip_prefix(name).is_some_and(|rest| {
            rest.chars().next().is_none_or(|character| {
                !character.is_ascii_alphanumeric() && character != '-' && character != '_'
            })
        })
    }
}

/// Outside forced colours, the window's boxes paint no background, no shadow and no edge.
fn window_paint(rules: &[CssRule]) -> Result<usize, (usize, &'static str)> {
    let mut held = 0;
    for rule in rules {
        if rule
            .contexts
            .iter()
            .any(|context| compact_ascii(context) == FORCED_ACTIVE)
        {
            continue;
        }
        let covers = selector_list(&rule.selector).iter().any(|selector| {
            let styled = without_negations(subject(selector));
            WINDOW_BOXES
                .iter()
                .any(|name| compound_names(&styled, name))
        });
        if !covers {
            continue;
        }
        for declaration in &rule.declarations {
            let value =
                compact_ascii(without_important(&declaration.value).unwrap_or(&declaration.value));
            let plain = without_important(&declaration.value).unwrap_or(&declaration.value);
            let paints = if declaration.name.starts_with("background") {
                value != "transparent" && value != "none"
            } else {
                (declaration.name == "box-shadow" && value != "none")
                    || paints_edge(&declaration.name, plain)
            };
            if paints {
                return Err((
                    declaration.line,
                    "the window is the scroll: nothing round it paints",
                ));
            }
            held += usize::from(declaration.name.starts_with("background"));
        }
    }
    Ok(held)
}

#[test]
fn the_page_paints_nothing_outside_the_scroll() {
    let mut held = 0;
    for sheet in stylesheets() {
        held += window_paint(&sheet.rules)
            .unwrap_or_else(|(line, error)| panic!("{}:{line}: {error}", sheet.path.display()));
    }
    let frame = stylesheet("frame.css");
    let components = stylesheet("components.css");
    for (sheet, selector) in [
        (&frame, "html, body"),
        (&frame, ".gdl"),
        (&components, ".gdl-dialog"),
        (&components, ".gdl-dialog::backdrop"),
    ] {
        let declaration = sheet.declaration(selector, "background");
        assert_eq!(
            declaration.value,
            "transparent",
            "{}:{}: {selector} paints round the scroll",
            sheet.path.display(),
            declaration.line
        );
    }
    assert!(
        held >= 4,
        "styles:1: the window's boxes state no background"
    );

    const APPROVED: &str = "
        html, body { background: transparent; }
        .gdl { background: transparent; }
        .gdl-sheet { background: #b09450; }
        .gdl-scroll:has(> .gdl-acts) .gdl-scroller { background-image: none; }
        .gdl:has(> .gdl-dialog[open]) .gdl-veil { background: rgba(12, 8, 5, .72); }
        .gdl-dialog { border: 0; }
        .gdl * { box-sizing: border-box; outline-offset: 2px; border-radius: 6px; }
        .gdl-scroll { outline: 2px solid transparent; }
        @media (forced-colors: active) {
            html, body, .gdl { background: Canvas !important; }
            .gdl-scroll { outline: 2px solid CanvasText !important; }
        }";
    assert_eq!(window_paint(&super::read_css(APPROVED).unwrap()), Ok(2));
    for changed in [
        "body { background: #0c0805; }",
        ":root { background-color: white; }",
        ".gdl:not(.gdl-busy) { background: var(--sheet-under); }",
        ".gdl-scroll { box-shadow: 0 0 8px black; }",
        ".gdl-dialog::backdrop { background: rgba(12, 8, 5, .72); }",
        "@media (max-width: 600px) { html { background: #0c0805 !important; } }",
        "@media (forced-colors: none) { #gdl-root { background-image: url(x.png); } }",
        "main { background: #0c0805; }",
        "#gdl-root > main { box-shadow: 0 0 8px black; }",
        "dialog { background: white; }",
        "* { background: #0c0805; }",
        ".gdl-scroll { outline: 3px solid #0c0805; }",
        "html { border: 4px solid #0c0805; }",
        ".gdl-dialog { border-image: url(x.png) 4; }",
    ] {
        assert!(
            window_paint(&super::read_css(&format!("{APPROVED}\n{changed}")).unwrap()).is_err(),
            "accepted paint round the scroll: {changed}"
        );
    }
}

#[test]
fn forced_colours_give_the_window_a_canvas() {
    // The art is hidden there, so without its own canvas the window would leave words over the
    // desktop; each dialog's paper, and the window menu, is a canvas of its own with the same edge.
    let modes = stylesheet("modes.css");
    let paper = ".gdl-dialog-scroll, .gdl-window-menu";
    let forced = |selector: &str, name: &str| {
        let found = modes
            .rules
            .iter()
            .filter(|rule| {
                rule.selector == selector
                    && rule
                        .contexts
                        .iter()
                        .any(|context| compact_ascii(context) == FORCED_ACTIVE)
            })
            .flat_map(|rule| &rule.declarations)
            .filter(|declaration| declaration.name == name)
            .collect::<Vec<_>>();
        assert_eq!(
            found.len(),
            1,
            "{}:1: expected one forced {selector} declaration of {name}",
            modes.path.display()
        );
        (collapsed(&found[0].value), found[0].line)
    };
    for (selector, name, expected) in [
        ("html, body, .gdl", "background", "Canvas !important"),
        (".gdl-scroll", "outline", "2px solid CanvasText !important"),
        (".gdl-scroll", "outline-offset", "-2px !important"),
        (paper, "background", "Canvas !important"),
        (paper, "border", "2px solid CanvasText !important"),
    ] {
        let (value, line) = forced(selector, name);
        assert_eq!(
            value,
            expected,
            "{}:{line}: forced {selector} {name} changed",
            modes.path.display()
        );
    }
    let hidden = modes
        .rules
        .iter()
        .find(|rule| {
            selector_list(&rule.selector).contains(&".gdl-art")
                && rule
                    .contexts
                    .iter()
                    .any(|context| compact_ascii(context) == FORCED_ACTIVE)
        })
        .expect("modes.css:1: forced colours keep the art");
    assert!(
        hidden
            .declarations
            .iter()
            .any(|declaration| declaration.name == "display"
                && collapsed(&declaration.value) == "none !important"),
        "{}:{}: forced colours keep the art",
        modes.path.display(),
        hidden.line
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
    const GLOWS: [(&str, &str); 4] = [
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

/// Splits a selector list at its top-level commas, leaving those inside `:is()` and the like.
fn selector_list(selector: &str) -> Vec<&str> {
    let mut selectors = Vec::new();
    let mut depth = 0;
    let mut start = 0;
    for (index, character) in selector.char_indices() {
        match character {
            '(' | '[' => depth += 1,
            ')' | ']' => depth -= 1,
            ',' if depth == 0 => {
                selectors.push(selector[start..index].trim());
                start = index + 1;
            }
            _ => {}
        }
    }
    selectors.push(selector[start..].trim());
    selectors
}

/// A selector without its negations, since what a `:not()` names is what the rule does not match.
fn without_negations(selector: &str) -> String {
    without_function(selector, ":not(")
}

/// A selector without every use of the pseudo-class `function`, which opens with its parenthesis.
fn without_function(selector: &str, function: &str) -> String {
    let mut kept = String::new();
    let mut rest = selector;
    while let Some(start) = rest.find(function) {
        kept.push_str(&rest[..start]);
        let mut depth = 0;
        let mut end = rest.len();
        for (index, character) in rest[start..].char_indices() {
            match character {
                '(' => depth += 1,
                ')' => {
                    depth -= 1;
                    if depth == 0 {
                        end = start + index + 1;
                        break;
                    }
                }
                _ => {}
            }
        }
        rest = &rest[end..];
    }
    kept.push_str(rest);
    kept
}

/// A complex selector's compounds, each with the combinator that joins it to the one before: a
/// space for a descendant, or `>`, `+` or `~`.
fn compounds(selector: &str) -> Vec<(char, &str)> {
    let mut found = Vec::new();
    let mut depth = 0;
    let mut start = None;
    let mut combinator = ' ';
    for (index, character) in selector.char_indices() {
        match character {
            ' ' | '>' | '+' | '~' if depth == 0 => {
                if let Some(from) = start.take() {
                    found.push((combinator, &selector[from..index]));
                    combinator = ' ';
                }
                if character != ' ' {
                    combinator = character;
                }
            }
            _ => {
                match character {
                    '(' | '[' => depth += 1,
                    ')' | ']' => depth -= 1,
                    _ => {}
                }
                start.get_or_insert(index);
            }
        }
    }
    if let Some(from) = start {
        found.push((combinator, &selector[from..]));
    }
    found
}

/// The compound a complex selector styles: what follows its last top-level combinator.
fn subject(selector: &str) -> &str {
    let mut depth = 0;
    let mut start = 0;
    for (index, character) in selector.char_indices() {
        match character {
            '(' | '[' => depth += 1,
            ')' | ']' => depth -= 1,
            ' ' | '>' | '+' | '~' if depth == 0 => start = index + 1,
            _ => {}
        }
    }
    selector[start..].trim()
}

/// The drag line is drawn only while a file is dragged over the window, so it answers the pointer
/// by being there at all.
const DRAG_LINE: &str = ".gdl-dragline";

/// Values that light a control: the white lettering and the hazes.
const LIT_VALUES: [&str; 2] = ["var(--lit)", "var(--haze"];

/// The line of the declaration with which a rule lights a control, if it does, for a selector that
/// styles a glow or one that does not: the glow shown, the white label, a haze, or the pulse. The
/// glow's own haze is its hidden paint, shown only by its opacity.
fn lighting(rule: &CssRule, glow: bool) -> Option<usize> {
    rule.declarations
        .iter()
        .find(|declaration| {
            if declaration
                .name
                .trim_start_matches("-webkit-")
                .starts_with("animation")
            {
                return true;
            }
            if glow {
                return declaration.name == "opacity"
                    && declaration
                        .value
                        .parse::<f64>()
                        .ok()
                        .is_none_or(|opacity| opacity != 0.0);
            }
            LIT_VALUES
                .iter()
                .any(|value| declaration.value.contains(value))
        })
        .map(|declaration| declaration.line)
}

/// Whether a selector lights what it styles only while the pointer is over a control: a `:hover`,
/// outside any `:has()`, on a compound that names one of the controls, which the subject lies in
/// through descendant and child combinators alone, never beside it.
fn under_the_pointer(selector: &str) -> bool {
    let plain = without_function(&without_negations(selector), ":has(");
    let parts = compounds(&plain);
    let Some(hovered) = parts.iter().rposition(|(_, compound)| {
        compound.contains(":hover")
            && RINGED
                .iter()
                .any(|(control, _)| selector_names_class(compound, control))
    }) else {
        return false;
    };
    parts[hovered + 1..]
        .iter()
        .all(|(combinator, _)| matches!(combinator, ' ' | '>'))
}

/// Every rule that lights a control holds it under the pointer over that control, selector by
/// selector, and none lights it for being selected or focused.
fn glow_rules(rules: &[CssRule]) -> Result<usize, (usize, &'static str)> {
    let mut lit = 0;
    for rule in rules {
        if rule.selector.starts_with('@')
            || rule.selector == DRAG_LINE
            || rule
                .contexts
                .iter()
                .any(|context| context.starts_with("@keyframes"))
        {
            continue;
        }
        let mut lights = false;
        for selector in selector_list(&rule.selector) {
            let glow = selector_names_class(&without_negations(subject(selector)), ".gdl-glow");
            let Some(line) = lighting(rule, glow) else {
                continue;
            };
            if selector_names_class(selector, ".is-sel") || selector.contains(":focus") {
                return Err((
                    line,
                    "only the pointer may light a control, never selection or focus",
                ));
            }
            if !under_the_pointer(selector) {
                return Err((line, "a control is lit only under the pointer over it"));
            }
            lights = true;
        }
        lit += usize::from(lights);
    }
    Ok(lit)
}

#[test]
fn the_glow_answers_the_pointer_alone() {
    let mut lit = 0;
    for sheet in stylesheets() {
        lit += glow_rules(&sheet.rules)
            .unwrap_or_else(|(line, error)| panic!("{}:{line}: {error}", sheet.path.display()));
    }
    assert!(
        lit > 0,
        "styles:1: no rule lights a control under the pointer"
    );
    let components = stylesheet("components.css");
    let hidden = components.declaration(".gdl-glow", "opacity");
    assert_eq!(
        hidden.value,
        "0",
        "{}:{}: the glow must be hidden until the pointer shows it",
        components.path.display(),
        hidden.line
    );

    const APPROVED: &str = "
        .gdl-glow { color: transparent; text-shadow: var(--haze); opacity: 0; }
        .gdl-glow.gdl-core { text-shadow: var(--haze-core); }
        .gdl-dragline { color: var(--lit); text-shadow: var(--haze-core), var(--haze); }
        @media (forced-colors: none) {
            .gdl-item:hover .gdl-glow { opacity: 1; }
            .gdl-item:hover .gdl-label { color: var(--lit); -webkit-text-stroke: .3px var(--lit); }
            .gdl-item[aria-disabled=\"true\"] .gdl-glow { opacity: 0; }
            :is(.gdl-link, .gdl-other-link):hover { text-shadow: var(--haze-sm-core), var(--haze-sm); }
        }
        @media (prefers-reduced-motion: no-preference) {
            .gdl-item:not([aria-disabled=\"true\"]):hover .gdl-glow:not(.gdl-core) {
                animation: gdl-pulse 1.417s linear 3;
            }
        }";
    assert_eq!(glow_rules(&super::read_css(APPROVED).unwrap()), Ok(4));
    for changed in [
        APPROVED.replace(
            ".gdl-item:hover .gdl-glow",
            ".gdl-item:is(.is-sel, :hover) .gdl-glow",
        ),
        APPROVED.replace(".gdl-item:hover .gdl-glow", ".gdl-item.is-sel .gdl-glow"),
        APPROVED.replace(
            ".gdl-item:hover .gdl-glow",
            ".gdl-item:hover .gdl-glow, .gdl-item:focus-visible .gdl-glow",
        ),
        APPROVED.replace(
            ".gdl-item:hover .gdl-label",
            ".gdl-item:focus-within .gdl-label",
        ),
        APPROVED.replace(
            "-other-link):hover",
            "-other-link):is(:hover, :focus-visible)",
        ),
        APPROVED.replace(
            ".gdl-item:hover .gdl-glow",
            ".gdl-item:not(:hover) .gdl-glow",
        ),
        APPROVED.replace(
            "):hover .gdl-glow:not(.gdl-core)",
            ") .gdl-glow:not(.gdl-core)",
        ),
        APPROVED.replace(".gdl-dragline {", ".gdl-dragline:focus {"),
        format!("{APPROVED}\n.gdl-item.is-sel {{ text-shadow: var(--haze-sm); }}"),
        format!("{APPROVED}\n.gdl-glow {{ opacity: .5; }}"),
        format!("{APPROVED}\n.gdl-scroll:hover .gdl-play .gdl-glow {{ opacity: 1; }}"),
        format!("{APPROVED}\n.gdl:has(:hover) .gdl-item .gdl-glow {{ opacity: 1; }}"),
        format!("{APPROVED}\n.gdl-item:hover ~ .gdl-item .gdl-glow {{ opacity: 1; }}"),
        format!("{APPROVED}\n.gdl-item:hover + .gdl-item .gdl-label {{ color: var(--lit); }}"),
        format!(
            "{APPROVED}\n.gdl-item.is-sel .gdl-label, .gdl-glow.gdl-core {{ -webkit-text-fill-color: var(--lit); }}"
        ),
    ] {
        assert!(
            glow_rules(&super::read_css(&changed).unwrap()).is_err(),
            "accepted a glow the pointer does not ask for: {changed}"
        );
    }
}

/// The ring keyboard focus draws on every control, of the focus colour held at 3:1 on the floor.
const FOCUS_RING: &str = "var(--control-ring) solid var(--focus)";

/// Controls that keyboard focus marks with the shared ring, each with the selector of what draws
/// its ring: the focused control itself, or, for the bar's controls and the checkbox, which are a
/// whole target tall, the floor its words stand on, so that the ring lies on that floor.
const RINGED: [(&str, &str); 5] = [
    (".gdl-item", ".gdl-item:focus-visible"),
    (".gdl-link", ".gdl-link:focus-visible"),
    (".gdl-bar-link", ".gdl-bar-link:focus-visible > .gdl-floor"),
    (".gdl-menu-item", ".gdl-menu-item:focus-visible"),
    (".gdl-toggle", ".gdl-toggle:focus-visible > .gdl-floor"),
];

/// The outline's properties: its shorthand and the three parts it sets.
const OUTLINE: [&str; 4] = ["outline", "outline-color", "outline-style", "outline-width"];

/// The focus ring's parts, as longhands may restate them.
const RING_PARTS: [(&str, &str); 3] = [
    ("outline-width", "var(--control-ring)"),
    ("outline-style", "solid"),
    ("outline-color", "var(--focus)"),
];

/// Controls drawn as underlined ink, whose underline thickens under keyboard focus.
const UNDERLINED: [&str; 2] = [".gdl-link", ".gdl-bar-link"];

/// Whether a rule draws outside forced colours, which draw their own marks: every rule but theirs
/// and keyframes', one under a window class or a preference too, since a mark it takes away there
/// is gone in that window.
fn unforced(rule: &CssRule) -> bool {
    !rule
        .contexts
        .iter()
        .any(|context| compact_ascii(context) == FORCED_ACTIVE || context.starts_with("@keyframes"))
}

/// Every declaration of one of `names` that rules outside forced colours make for one of the
/// selectors, in source order.
fn applying<'a>(
    rules: &'a [CssRule],
    selectors: &[String],
    names: &[&str],
) -> Vec<&'a Declaration> {
    rules
        .iter()
        .filter(|rule| {
            unforced(rule)
                && selector_list(&rule.selector)
                    .iter()
                    .any(|selector| selectors.iter().any(|wanted| wanted == selector))
        })
        .flat_map(|rule| &rule.declarations)
        .filter(|declaration| names.contains(&declaration.name.as_str()))
        .collect()
}

/// The last value of a property that rules outside forced colours give one of the selectors.
fn last_applying<'a>(
    rules: &'a [CssRule],
    selectors: &[String],
    name: &str,
) -> Option<&'a Declaration> {
    applying(rules, selectors, &[name]).pop()
}

/// The outline the selectors are left with, `expected` as its last shorthand and no longhand after
/// it but one restating a part of `parts`; refused with `lost` otherwise.
fn outline_is(
    rules: &[CssRule],
    selectors: &[String],
    expected: &str,
    parts: &[(&str, &str)],
    lost: &'static str,
) -> Result<(), (usize, &'static str)> {
    let declarations = applying(rules, selectors, &OUTLINE);
    let Some(at) = declarations
        .iter()
        .rposition(|declaration| declaration.name == "outline")
    else {
        return Err((1, lost));
    };
    if collapsed(&declarations[at].value) != expected {
        return Err((declarations[at].line, lost));
    }
    for later in &declarations[at + 1..] {
        if !parts
            .iter()
            .any(|(name, value)| later.name == *name && collapsed(&later.value) == *value)
        {
            return Err((later.line, lost));
        }
    }
    Ok(())
}

/// Rules that set an outline on a focused control by a selector the shared rules do not use, which
/// could take its ring away by weight or by a window class: refused outside forced colours. Only
/// the shared rules' own stylesheet, `shared`, may use their selectors.
fn foreign_rings(rules: &[CssRule], shared: bool) -> Result<(), (usize, &'static str)> {
    for rule in rules.iter().filter(|rule| unforced(rule)) {
        let Some(outline) = rule
            .declarations
            .iter()
            .find(|declaration| OUTLINE.contains(&declaration.name.as_str()))
        else {
            continue;
        };
        for selector in selector_list(&rule.selector) {
            let plain = without_negations(selector);
            let reaches = plain.contains(":focus")
                && RINGED
                    .iter()
                    .any(|(control, _)| selector_names_class(&plain, control));
            let own = shared
                && RINGED.iter().any(|(control, ring)| {
                    selector == *ring
                        || selector == format!("{control}:focus")
                        || selector == format!("{control}:focus-visible")
                });
            if reaches && !own {
                return Err((
                    outline.line,
                    "keyboard focus rings belong to the shared ring rules",
                ));
            }
        }
    }
    Ok(())
}

/// Keyboard focus draws its ring on items and links, an item's ink mark too, and a link a thicker
/// underline, on the bar too; a heading focused on arrival draws nothing.
fn focus_marks(rules: &[CssRule]) -> Result<(), (usize, &'static str)> {
    foreign_rings(rules, true)?;
    for (control, ring) in RINGED {
        // A later `:focus` rule of the same weight would take the ring away again.
        let focused = [
            format!("{control}:focus"),
            format!("{control}:focus-visible"),
        ];
        if focused.iter().any(|selector| selector == ring) {
            outline_is(
                rules,
                &focused,
                FOCUS_RING,
                &RING_PARTS,
                "keyboard focus must keep its ring",
            )?;
        } else {
            // The ring is drawn inside the control, which draws none of its own.
            outline_is(
                rules,
                &[ring.to_owned()],
                FOCUS_RING,
                &RING_PARTS,
                "keyboard focus must keep its ring",
            )?;
            outline_is(
                rules,
                &focused,
                "none",
                &[],
                "a control whose ring is inside it draws none of its own",
            )?;
        }
    }
    let mark = [".gdl-item:focus-visible::after".to_owned()];
    match last_applying(rules, &mark, "opacity") {
        Some(opacity) if opacity.value == "1" => {}
        Some(opacity) => return Err((opacity.line, "a focused item must show its ink mark")),
        None => return Err((1, "a focused item has no ink mark")),
    }
    for link in UNDERLINED {
        let underline = [format!("{link}:focus-visible")];
        match last_applying(rules, &underline, "text-decoration-thickness") {
            Some(thickness) if collapsed(&thickness.value) == "var(--control-ring)" => {}
            Some(thickness) => {
                return Err((thickness.line, "a focused link must thicken its underline"));
            }
            None => return Err((1, "a focused link keeps its thin underline")),
        }
    }
    let heading = ["h1[tabindex=\"-1\"]:focus".to_owned()];
    match last_applying(rules, &heading, "outline") {
        Some(outline) if outline.value == "none" => Ok(()),
        Some(outline) => Err((
            outline.line,
            "a heading focused on arrival must draw no ring",
        )),
        None => Err((1, "a heading focused on arrival keeps the engine's ring")),
    }
}

#[test]
fn keyboard_focus_has_its_own_mark() {
    let components = stylesheet("components.css");
    if let Err((line, error)) = focus_marks(&components.rules) {
        panic!("{}:{line}: {error}", components.path.display());
    }
    // The marks are the components' alone: no other sheet may restyle them outside forced colours.
    for sheet in stylesheets() {
        if sheet.path == components.path {
            continue;
        }
        if let Err((line, error)) = foreign_rings(&sheet.rules, false) {
            panic!("{}:{line}: {error}", sheet.path.display());
        }
    }

    const APPROVED: &str = "
        .gdl-item:focus, .gdl-link:focus, .gdl-bar-link:focus, .gdl-menu-item:focus,
        .gdl-toggle:focus { outline: none; }
        .gdl-item:focus-visible, .gdl-tech:focus-visible {
            outline: var(--control-ring) solid var(--focus);
        }
        .gdl-item:focus-visible::after { opacity: 1; }
        .gdl-link:focus-visible, .gdl-menu-item:focus-visible {
            outline: var(--control-ring) solid var(--focus);
            text-decoration-thickness: var(--control-ring);
        }
        .gdl-bar-link:focus-visible { text-decoration-thickness: var(--control-ring); }
        .gdl-bar-link:focus-visible > .gdl-floor { outline: var(--control-ring) solid var(--focus); }
        .gdl-toggle:focus-visible > .gdl-floor { outline: var(--control-ring) solid var(--focus); }
        h1[tabindex=\"-1\"]:focus { outline: none; }
        @media (forced-colors: active) {
            .gdl-link:focus-visible { outline: 3px solid Highlight !important; }
        }";
    assert_eq!(focus_marks(&super::read_css(APPROVED).unwrap()), Ok(()));
    // Longhands restating the ring's own parts keep it.
    assert_eq!(
        focus_marks(
            &super::read_css(&format!(
                "{APPROVED}\n.gdl-link:focus-visible {{ outline-color: var(--focus); }}"
            ))
            .unwrap()
        ),
        Ok(())
    );
    for changed in [
        APPROVED.replacen(
            "solid var(--focus);\n            text-decoration",
            "solid transparent;\n            text-decoration",
            1,
        ),
        APPROVED.replacen("solid var(--focus);", "solid transparent;", 1),
        APPROVED.replace("{ opacity: 1; }", "{ opacity: 0; }"),
        APPROVED.replace(".gdl-item:focus-visible::after { opacity: 1; }", ""),
        APPROVED.replace(
            "text-decoration-thickness: var(--control-ring);",
            "text-decoration-thickness: 1px;",
        ),
        APPROVED.replace("h1[tabindex=\"-1\"]:focus { outline: none; }", ""),
        format!("{APPROVED}\n.gdl-link:focus {{ outline: none; }}"),
        format!("{APPROVED}\n.gdl-bar-link:focus-visible {{ outline: 2px solid red; }}"),
        format!("{APPROVED}\n.gdl-bar-link:focus-visible > .gdl-floor {{ outline: none; }}"),
        format!("{APPROVED}\n.gdl-bar-link:focus-visible .gdl-floor {{ outline: none; }}"),
        APPROVED.replace(
            ".gdl-bar-link:focus-visible > .gdl-floor { outline: var(--control-ring) solid var(--focus); }",
            ".gdl-bar-link:focus-visible { outline: var(--control-ring) solid var(--focus); }",
        ),
        format!("{APPROVED}\n.gdl-menu-item:focus {{ outline: none; }}"),
        APPROVED.replace(", .gdl-menu-item:focus-visible {", " {"),
        APPROVED.replace(
            ".gdl-toggle:focus-visible > .gdl-floor { outline: var(--control-ring) solid var(--focus); }",
            "",
        ),
        APPROVED.replace(
            ".gdl-toggle:focus-visible > .gdl-floor { outline: var(--control-ring) solid var(--focus); }",
            ".gdl-toggle:focus-visible { outline: var(--control-ring) solid var(--focus); }",
        ),
        format!("{APPROVED}\n.gdl-toggle:focus-visible > .gdl-floor {{ outline: none; }}"),
        format!("{APPROVED}\n.gdl-toggle:focus-visible {{ outline-color: transparent; }}"),
        format!("{APPROVED}\n.gdl-toggle:focus-visible {{ outline: 2px solid red; }}"),
        format!("{APPROVED}\n.gdl-bar-link:focus-visible {{ text-decoration-thickness: 1px; }}"),
        format!("{APPROVED}\n.gdl-item:focus-visible {{ outline: 0; }}"),
        format!(
            "{APPROVED}\n@media (forced-colors: none) {{ .gdl-link:focus-visible {{ outline: none; }} }}"
        ),
        format!(
            "{APPROVED}\n@media (max-width: 600px), (max-height: 400px) {{ .gdl-item:focus-visible {{ outline: 0; }} }}"
        ),
        format!("{APPROVED}\n.gdl-link:focus-visible {{ outline-color: transparent; }}"),
        format!("{APPROVED}\n.gdl-menu-item:focus-visible {{ outline-width: 0; }}"),
        format!("{APPROVED}\n.gdl-scroller .gdl-link:focus-visible {{ outline: none; }}"),
        format!("{APPROVED}\n:is(.gdl-item, .gdl-link):focus-visible {{ outline-style: none; }}"),
    ] {
        assert!(
            focus_marks(&super::read_css(&changed).unwrap()).is_err(),
            "accepted keyboard focus without its mark: {changed}"
        );
    }
}

/// Selection is the script's marker alone: no stylesheet paints a selected control, in any context,
/// so nothing marks a control on arrival or by selection.
fn selection_unpainted(rules: &[CssRule]) -> Result<(), (usize, &'static str)> {
    match rules.iter().find(|rule| {
        selector_list(&rule.selector)
            .iter()
            .any(|selector| selector_names_class(selector, ".is-sel"))
    }) {
        Some(rule) => Err((
            rule.line,
            "selection is the script's marker and paints nothing",
        )),
        None => Ok(()),
    }
}

/// The marks forced colours draw on each control in the system's highlight: an outline under the
/// pointer, and a thicker one under keyboard focus.
const FORCED_MARKS: [(&str, &str); 2] = [
    (":hover", "2px solid Highlight !important"),
    (":focus-visible", "3px solid Highlight !important"),
];

/// In forced colours, every control is outlined under the pointer and under keyboard focus.
fn forced_marks(rules: &[CssRule]) -> Result<(), (usize, &'static str)> {
    for (control, _) in RINGED {
        for (state, expected) in FORCED_MARKS {
            let wanted = format!("{control}{state}");
            let outline = rules
                .iter()
                .filter(|rule| {
                    rule.contexts
                        .iter()
                        .any(|context| compact_ascii(context) == FORCED_ACTIVE)
                        && selector_list(&rule.selector).contains(&wanted.as_str())
                })
                .flat_map(|rule| &rule.declarations)
                .rfind(|declaration| declaration.name == "outline");
            match outline {
                Some(outline) if collapsed(&outline.value) == expected => {}
                Some(outline) => {
                    return Err((outline.line, "forced colours lost a control's mark"));
                }
                None => {
                    return Err((
                        1,
                        "forced colours mark a control under neither pointer nor focus",
                    ));
                }
            }
        }
    }
    Ok(())
}

#[test]
fn selection_paints_nothing_and_forced_colours_mark_pointer_and_focus() {
    for sheet in stylesheets() {
        if let Err((line, error)) = selection_unpainted(&sheet.rules) {
            panic!("{}:{line}: {error}", sheet.path.display());
        }
    }
    let modes = stylesheet("modes.css");
    if let Err((line, error)) = forced_marks(&modes.rules) {
        panic!("{}:{line}: {error}", modes.path.display());
    }

    const APPROVED: &str = "
        .gdl-item[aria-expanded=\"true\"] .gdl-label { text-decoration: underline; }
        @media (forced-colors: active) {
            .gdl-item:hover, .gdl-link:hover, .gdl-bar-link:hover, .gdl-menu-item:hover,
            .gdl-toggle:hover {
                outline: 2px solid Highlight !important;
            }
            .gdl-item:focus-visible, .gdl-link:focus-visible, .gdl-bar-link:focus-visible,
            .gdl-menu-item:focus-visible, .gdl-toggle:focus-visible, .gdl-tech:focus-visible {
                outline: 3px solid Highlight !important;
            }
        }";
    let approved = super::read_css(APPROVED).unwrap();
    assert_eq!(selection_unpainted(&approved), Ok(()));
    assert_eq!(forced_marks(&approved), Ok(()));
    for changed in [
        format!(
            "{APPROVED}\n@media (forced-colors: active) {{ .gdl-item.is-sel {{ border-style: double !important; }} }}"
        ),
        format!("{APPROVED}\n.gdl-item.is-sel .gdl-label {{ text-decoration: underline; }}"),
        format!(
            "{APPROVED}\n@media (prefers-reduced-motion: reduce) {{ .is-sel {{ outline: 1px solid; }} }}"
        ),
    ] {
        assert!(
            selection_unpainted(&super::read_css(&changed).unwrap()).is_err(),
            "accepted paint on a selected control: {changed}"
        );
    }
    for changed in [
        APPROVED.replace(".gdl-link:hover, ", ""),
        APPROVED.replace("2px solid Highlight", "1px solid Highlight"),
        APPROVED.replace(".gdl-menu-item:focus-visible, ", ""),
        APPROVED.replace(".gdl-toggle:focus-visible, ", ""),
        APPROVED.replace(",\n            .gdl-toggle:hover {", " {"),
        APPROVED.replace("3px solid Highlight", "2px solid Highlight"),
        APPROVED.replace(
            "@media (forced-colors: active)",
            "@media (forced-colors: none)",
        ),
    ] {
        assert!(
            forced_marks(&super::read_css(&changed).unwrap()).is_err(),
            "accepted forced colours without a control's mark: {changed}"
        );
    }
}

/// The scroll's frame at the approved 1080x700, where `--u` is one pixel: every length is a share
/// of the page, so the art fills it at any size and only the words keep floors.
const FRAME: [(&str, &str); 12] = [
    ("--sheet-in-l", "calc(12.73 * var(--u))"),
    ("--sheet-in-r", "calc(6.37 * var(--u))"),
    ("--lip-in-l", "calc(3.18 * var(--u))"),
    ("--roll-in-r", "calc(16.98 * var(--u))"),
    ("--lip-h", "calc(100 * var(--u))"),
    ("--roll-drop", "calc(10 * var(--u))"),
    (
        "--roll-h",
        "calc(14.6 * (100vh - var(--roll-drop)) / 100 + var(--roll-drop))",
    ),
    ("--roll-end-r", "calc(200 * var(--u))"),
    ("--roll-end-l", "calc(120 * var(--u))"),
    ("--content-top", "calc(93 * var(--u))"),
    ("--content-bottom", "calc(71.65 * var(--u))"),
    ("--acts-gap", "calc(4 * var(--u))"),
];

/// Where the art's three pieces and the scroll's content box stand, by the frame's tokens alone.
const PLACEMENT: [(&str, &str, &str); 12] = [
    (
        ".gdl-scroll",
        "padding",
        "0 var(--sheet-in-r) var(--roll-drop) var(--sheet-in-l)",
    ),
    (".gdl-sheet", "left", "var(--sheet-in-l)"),
    (".gdl-sheet", "right", "var(--sheet-in-r)"),
    (".gdl-sheet", "top", "0"),
    (".gdl-sheet", "bottom", "var(--roll-drop)"),
    (".gdl-lip", "left", "var(--lip-in-l)"),
    (".gdl-lip", "right", "0"),
    (".gdl-lip", "height", "var(--lip-h)"),
    (".gdl-roll", "left", "0"),
    (".gdl-roll", "right", "var(--roll-in-r)"),
    (".gdl-roll", "bottom", "0"),
    (".gdl-roll", "height", "var(--roll-h)"),
];

/// Where a confirmation's sheet and rolls stand in its own box, which is its paper.
const DIALOG_PLACEMENT: [(&str, &str, &str); 9] = [
    (".gdl-dialog-scroll .gdl-sheet", "left", "0"),
    (".gdl-dialog-scroll .gdl-sheet", "right", "0"),
    (".gdl-dialog-scroll .gdl-sheet", "bottom", "0"),
    (".gdl-dialog-scroll .gdl-lip", "left", "-0.9%"),
    (".gdl-dialog-scroll .gdl-lip", "right", "-0.6%"),
    (".gdl-dialog-scroll .gdl-roll", "left", "-1.2%"),
    (".gdl-dialog-scroll .gdl-roll", "right", "1%"),
    (
        ".gdl-dialog-scroll .gdl-roll",
        "bottom",
        "calc(-1 * var(--roll-drop))",
    ),
    (
        ".gdl-dialog-scroll .gdl-roll",
        "height",
        "calc(14.6% + var(--roll-drop))",
    ),
];

#[test]
fn the_frame_is_the_approved_geometry() {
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
    let frame = stylesheet("frame.css");
    for (selector, name, expected) in PLACEMENT {
        let declaration = frame.declaration(selector, name);
        assert_eq!(
            collapsed(&declaration.value),
            expected,
            "{}:{}: {selector} {name} changed",
            frame.path.display(),
            declaration.line
        );
    }
    // The veil's box is the sheet's, so the sheet's own outline cuts it at the torn edges.
    for side in ["left", "right", "top", "bottom"] {
        let veil = frame.declaration(".gdl-veil", side);
        assert_eq!(
            collapsed(&veil.value),
            collapsed(&frame.declaration(".gdl-sheet", side).value),
            "{}:{}: the veil's {side} is not the sheet's",
            frame.path.display(),
            veil.line
        );
    }
    // A confirmation's box is its paper, and its rolls overhang that box by shares of it.
    let components = stylesheet("components.css");
    for (selector, name, expected) in DIALOG_PLACEMENT {
        let declaration = components.declaration(selector, name);
        assert_eq!(
            collapsed(&declaration.value),
            expected,
            "{}:{}: {selector} {name} changed",
            components.path.display(),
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
    // The rolls' overhang would otherwise reach past every dialog's paper at its sides.
    let components = stylesheet("components.css");
    assert_eq!(
        components
            .declaration(".gdl-dialog-scroll > .gdl-art", "overflow-x")
            .value,
        "clip"
    );
}

/// The containers the page scrolls its words in. Their insets are margins, so each one's bar stands
/// on the paper beside its words rather than at the sheet's torn edge.
const SCROLL_CONTAINERS: [&str; 2] = [".gdl-scroller", ".gdl-dialog-body"];

/// The only side padding a scroll container may keep: the room between its words and its own bar.
const SCROLL_PAD: &str = "var(--scroll-pad)";

/// A value's space-separated parts, keeping each function's arguments whole.
fn value_parts(value: &str) -> Vec<&str> {
    let mut parts = Vec::new();
    let mut depth = 0;
    let mut start = None;
    for (index, character) in value.char_indices() {
        match character {
            '(' => depth += 1,
            ')' => depth -= 1,
            _ if character.is_whitespace() && depth == 0 => {
                if let Some(begun) = start.take() {
                    parts.push(&value[begun..index]);
                }
                continue;
            }
            _ => {}
        }
        start.get_or_insert(index);
    }
    if let Some(begun) = start {
        parts.push(&value[begun..]);
    }
    parts
}

/// The sides a padding declaration sets, or `None` when it sets only the top and bottom.
fn side_padding<'a>(name: &str, value: &'a str) -> Option<Vec<&'a str>> {
    let parts = value_parts(value);
    match name {
        "padding" => Some(match parts.len() {
            1 => vec![parts[0]],
            2 | 3 => vec![parts[1]],
            4 => vec![parts[1], parts[3]],
            _ => parts,
        }),
        "padding-left"
        | "padding-right"
        | "padding-inline"
        | "padding-inline-start"
        | "padding-inline-end" => Some(parts),
        _ => None,
    }
}

/// Every rule that styles a scroll container keeps its sides to `--scroll-pad` at most, wherever
/// it stands, so its insets stay margins and its bar stays on the paper.
fn scroll_padding(rules: &[CssRule]) -> Result<usize, (usize, &'static str)> {
    let mut held = 0;
    for rule in rules {
        let scrolls = selector_list(&rule.selector).iter().any(|selector| {
            let styled = without_negations(subject(selector));
            SCROLL_CONTAINERS
                .iter()
                .any(|class| selector_names_class(&styled, class))
        });
        if !scrolls {
            continue;
        }
        for declaration in &rule.declarations {
            let value = without_important(&declaration.value).unwrap_or(&declaration.value);
            let Some(sides) = side_padding(&declaration.name, value) else {
                continue;
            };
            if sides.iter().any(|side| *side != "0" && *side != SCROLL_PAD) {
                return Err((
                    declaration.line,
                    "a scroll container's insets are margins: its sides keep --scroll-pad at most",
                ));
            }
            held += 1;
        }
    }
    Ok(held)
}

#[test]
fn scroll_insets_are_margins() {
    let tokens = stylesheet("tokens.css");
    let pad = tokens.declaration(":root", "--scroll-pad");
    // Room for a 46px heading's floor (.3em) and a ring 5px round a control reaching 10px into it.
    assert_eq!(
        pad.value,
        "16px",
        "{}:{}: the room beside a scroll container's bar changed",
        tokens.path.display(),
        pad.line
    );
    let mut held = 0;
    for sheet in stylesheets() {
        held += scroll_padding(&sheet.rules)
            .unwrap_or_else(|(line, error)| panic!("{}:{line}: {error}", sheet.path.display()));
    }
    assert!(
        held >= SCROLL_CONTAINERS.len(),
        "styles:1: the scroll containers state no padding"
    );
    let frame = stylesheet("frame.css");
    let components = stylesheet("components.css");
    for (sheet, selector, margin) in [
        (
            &frame,
            ".gdl-scroller",
            "0 var(--pad-r, 9%) var(--content-bottom) var(--pad-l, 9%)",
        ),
        (&components, ".gdl-dialog-body", "0 var(--dialog-inset)"),
    ] {
        for (name, expected) in [
            ("margin", margin),
            ("padding", "0 var(--scroll-pad)"),
            ("overflow-y", "auto"),
            ("scrollbar-gutter", "stable"),
        ] {
            let declaration = sheet.declaration(selector, name);
            assert_eq!(
                collapsed(&declaration.value),
                expected,
                "{}:{}: {selector} {name} changed",
                sheet.path.display(),
                declaration.line
            );
        }
    }
    // Pinned actions end the column at the paper's bottom, by the same inset the scroller keeps.
    let acts = frame.declaration(".gdl-acts", "margin");
    assert_eq!(
        collapsed(&acts.value),
        "var(--acts-gap) 0 var(--content-bottom)",
        "{}:{}: the pinned actions' margin changed",
        frame.path.display(),
        acts.line
    );
    // The page itself never scrolls; only the scroll's containers do.
    for (selector, name, expected) in [
        ("html, body", "height", "100vh"),
        ("html, body", "overflow", "hidden"),
        (".gdl", "height", "100vh"),
        (".gdl", "overflow", "hidden"),
    ] {
        let declaration = frame.declaration(selector, name);
        assert_eq!(
            collapsed(&declaration.value),
            expected,
            "{}:{}: {selector} {name} changed",
            frame.path.display(),
            declaration.line
        );
    }
    // A dialog never scrolls: its words scroll inside its paper.
    let dialog = components.declaration(".gdl-dialog", "overflow");
    assert_eq!(
        dialog.value,
        "visible",
        "{}:{}: the dialog scrolls",
        components.path.display(),
        dialog.line
    );
}

#[test]
fn the_scroll_padding_guard_refuses_side_insets_as_padding() {
    const APPROVED: &str = "
        .gdl-scroller { padding: 0 var(--scroll-pad); }
        .gdl-scroll:has(.gdl-w2) .gdl-scroller { padding-top: 4px; padding-bottom: 6px; }
        .gdl-scroller > .gdl-acts { padding: 0 9%; }
        .gdl-dialog-body { padding: calc(1px + 2px) 0 !important; }
    ";
    assert_eq!(scroll_padding(&super::read_css(APPROVED).unwrap()), Ok(2));
    for changed in [
        ".gdl-scroller { padding: 0 9%; }",
        ".gdl-scroller { padding: 0 var(--pad-r, 9%) 0 var(--pad-l, 9%); }",
        ".gdl-scroller { padding: 4px; }",
        ".gdl-scroll:has(.gdl-w2) .gdl-scroller { padding-left: 9%; }",
        "@media (max-width: 600px) { .gdl-dialog-body { padding-inline: 1em; } }",
        ".gdl-acts, .gdl-scroller:not(.gdl-w2) { padding-right: 12px; }",
        ".gdl-dialog-body { padding: 0 0 0 calc(var(--scroll-pad) + 1px) !important; }",
    ] {
        assert!(
            scroll_padding(&super::read_css(&format!("{APPROVED}\n{changed}")).unwrap()).is_err(),
            "accepted side padding on a scroll container: {changed}"
        );
    }
}

#[test]
fn the_router_moves_the_actions_by_the_narrow_class() {
    // The router ends the words with the actions exactly where modes.css draws the narrow class.
    let router = super::javascripts()
        .into_iter()
        .find(|script| script.path == super::ui().join("js/router.js"))
        .expect("js/router.js:1: the page needs its router");
    let query = router
        .tokens
        .windows(3)
        .find(|tokens| {
            tokens[0].is("NARROW_QUERY") && tokens[1].is("=") && tokens[2].kind == JsKind::String
        })
        .map(|tokens| tokens[2].text.clone())
        .expect("js/router.js:1: the router names no narrow class");
    let modes = stylesheet("modes.css");
    let narrow = collapsed(&format!("@media {query}"));
    assert!(
        modes.rules.iter().any(|rule| rule
            .contexts
            .iter()
            .any(|context| collapsed(context) == narrow)),
        "{}:1: no window class matches the router's {query}",
        modes.path.display()
    );
}

#[test]
fn no_control_of_a_line_reaches_into_a_margin() {
    // A control drawn narrower than its own label breaks its words: one that reached into a margin
    // while its width was capped was laid out short by that reach. A line's controls stand at its
    // end by an automatic margin alone.
    let pages = stylesheet("pages.css");
    let mut seen = 0;
    for rule in pages.rules.iter().filter(|rule| {
        rule.selector.contains(".gdl-source-choices")
            || rule.selector.contains(".gdl-folder-change")
    }) {
        for declaration in &rule.declarations {
            if declaration.name.starts_with("margin") {
                seen += 1;
                assert_eq!(
                    collapsed(&declaration.value),
                    "auto",
                    "{}:{}: a line's control reaches into a margin",
                    pages.path.display(),
                    declaration.line
                );
            }
        }
    }
    assert_eq!(
        seen,
        2,
        "{}:1: a line's controls lost their place at its end",
        pages.path.display()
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
fn the_window_menu_letters_link_ink_on_the_floor() {
    // The link ink is held to 4.5:1 on the floor, so the menu stands on that floor and letters in
    // it; script places the menu only through its two properties, and each item is a whole target
    // whose focus ring, drawn round it, lies within the menu's own room on that floor.
    let components = stylesheet("components.css");
    for (selector, name, expected) in [
        (
            ":root",
            "--menu-pad",
            "calc(var(--control-ring) + var(--control-ring-offset))",
        ),
        (".gdl-window-menu", "padding", "var(--menu-pad)"),
        (".gdl-window-menu", "background", "var(--floor)"),
        (".gdl-window-menu", "position", "fixed"),
        (".gdl-window-menu", "left", "var(--menu-x, 0px)"),
        (".gdl-window-menu", "top", "var(--menu-y, 0px)"),
        (".gdl-menu-item", "color", "var(--link)"),
        (".gdl-menu-item", "min-height", "var(--control-target)"),
    ] {
        let declaration = components.declaration(selector, name);
        assert_eq!(
            collapsed(&declaration.value),
            expected,
            "{}:{}: {selector} {name} changed",
            components.path.display(),
            declaration.line
        );
    }
    // The fold covers the top roll down to the words and lies above the art alone.
    let frame = stylesheet("frame.css");
    for (name, expected) in [
        ("position", "absolute"),
        ("left", "var(--lip-in-l)"),
        ("right", "0"),
        ("top", "0"),
        ("height", "var(--content-top)"),
    ] {
        let declaration = frame.declaration(".gdl-fold", name);
        assert_eq!(
            collapsed(&declaration.value),
            expected,
            "{}:{}: .gdl-fold {name} changed",
            frame.path.display(),
            declaration.line
        );
    }
}

#[test]
fn the_rolls_rise_over_a_dialogs_veil() {
    // The veil dims the paper behind a dialog; the rolls stand over it then, so neither is dimmed,
    // and under the words otherwise, as the sheet's art.
    let frame = stylesheet("frame.css");
    let layer = |selector: &str| {
        let declaration = frame.declaration(selector, "z-index");
        let value = declaration.value.parse::<i32>().unwrap_or_else(|_| {
            panic!(
                "{}:{}: {selector} z-index is not a number",
                frame.path.display(),
                declaration.line
            )
        });
        (value, declaration.line)
    };
    let (art, _) = layer(".gdl-art");
    let (veil, _) = layer(".gdl-veil");
    let (rolls, line) = layer(".gdl:has(> .gdl-dialog[open]) .gdl-rolls");
    assert!(
        art < 0 && rolls > veil,
        "{}:{line}: the rolls lie under the veil while a dialog is open",
        frame.path.display()
    );
}
