//! Keeps ink, links and focus legible on the paper, the bar's links among them.

use super::{Stylesheet, art_manifest, stylesheet};

const TEXT_CONTRAST: f64 = 4.5;
const CONTROL_CONTRAST: f64 = 3.0;
const CHANNEL_MAX: f64 = 255.0;

#[derive(Clone, Copy, Debug, PartialEq)]
struct Colour {
    rgb: [f64; 3],
    alpha: f64,
}

impl Colour {
    /// The tokens use opaque hex colours and comma-separated sRGB alpha colours.
    fn parse(value: &str) -> Option<Self> {
        let value = value.trim();
        if let Some(hex) = value.strip_prefix('#') {
            if !hex.bytes().all(|byte| byte.is_ascii_hexdigit()) {
                return None;
            }
            let expanded = match hex.len() {
                3 => hex.chars().flat_map(|digit| [digit, digit]).collect(),
                6 => hex.to_owned(),
                _ => return None,
            };
            let mut rgb = [0.0; 3];
            for (channel, pair) in rgb.iter_mut().zip(expanded.as_bytes().as_chunks::<2>().0) {
                *channel = f64::from(u8::from_str_radix(std::str::from_utf8(pair).ok()?, 16).ok()?)
                    / CHANNEL_MAX;
            }
            return Some(Self { rgb, alpha: 1.0 });
        }
        let rgba = value.strip_prefix("rgba(")?.strip_suffix(')')?;
        let parts: Vec<f64> = rgba
            .split(',')
            .map(|part| part.trim().parse().ok())
            .collect::<Option<_>>()?;
        let [red, green, blue, alpha] = parts.as_slice() else {
            return None;
        };
        if ![*red, *green, *blue]
            .iter()
            .all(|channel| (0.0..=CHANNEL_MAX).contains(channel))
            || !(0.0..=1.0).contains(alpha)
        {
            return None;
        }
        Some(Self {
            rgb: [red / CHANNEL_MAX, green / CHANNEL_MAX, blue / CHANNEL_MAX],
            alpha: *alpha,
        })
    }

    /// Alpha is composited in sRGB before the WCAG transfer function is applied.
    fn over(self, background: Self) -> Self {
        assert_eq!(
            background.alpha, 1.0,
            "the contrast background must be opaque"
        );
        Self {
            rgb: std::array::from_fn(|channel| {
                self.rgb[channel] * self.alpha + background.rgb[channel] * (1.0 - self.alpha)
            }),
            alpha: 1.0,
        }
    }

    fn luminance(self) -> f64 {
        const LINEAR_LIMIT: f64 = 0.04045;
        const LINEAR_DIVISOR: f64 = 12.92;
        const OFFSET: f64 = 0.055;
        const SCALE: f64 = 1.055;
        const POWER: f64 = 2.4;
        const WEIGHTS: [f64; 3] = [0.2126, 0.7152, 0.0722];
        self.rgb
            .iter()
            .zip(WEIGHTS)
            .map(|(&channel, weight)| {
                let linear = if channel <= LINEAR_LIMIT {
                    channel / LINEAR_DIVISOR
                } else {
                    ((channel + OFFSET) / SCALE).powf(POWER)
                };
                linear * weight
            })
            .sum()
    }
}

fn token(sheet: &Stylesheet, name: &str) -> Colour {
    let declaration = sheet.declaration(":root", name);
    Colour::parse(&declaration.value).unwrap_or_else(|| {
        panic!(
            "{}:{}: {name} must be a hex or rgba colour",
            sheet.path.display(),
            declaration.line
        )
    })
}

fn ratio(first: Colour, second: Colour) -> f64 {
    const LUMINANCE_OFFSET: f64 = 0.05;
    let first = first.luminance();
    let second = second.luminance();
    (first.max(second) + LUMINANCE_OFFSET) / (first.min(second) + LUMINANCE_OFFSET)
}

fn require_contrast(sheet: &Stylesheet, foreground: &str, background: Colour, minimum: f64) {
    let declaration = sheet.declaration(":root", foreground);
    let actual = ratio(token(sheet, foreground).over(background), background);
    assert!(
        actual >= minimum,
        "{}:{}: {foreground} gives {actual:.4}:1, below {minimum}:1",
        sheet.path.display(),
        declaration.line
    );
}

/// Links in the words, the bar's links and the checkboxes, which all letter in the link ink.
const LINKS: [&str; 3] = [".gdl-link", ".gdl-bar-link", ".gdl-toggle"];

#[test]
fn ink_and_link_keep_4_5_on_the_floor() {
    let sheet = stylesheet("tokens.css");
    let floor = token(&sheet, "--floor");
    for foreground in ["--ink", "--link"] {
        require_contrast(&sheet, foreground, floor, TEXT_CONTRAST);
    }
    // The bar's links stand on the paper too, so the link ink's measure holds for them only while
    // they are lettered in it.
    let components = stylesheet("components.css");
    for link in LINKS {
        let colour = components
            .rules
            .iter()
            .rev()
            .filter(|rule| {
                rule.contexts.is_empty()
                    && rule
                        .selector
                        .split(',')
                        .any(|selector| selector.trim() == link)
            })
            .flat_map(|rule| rule.declarations.iter().rev())
            .find(|declaration| declaration.name == "color")
            .unwrap_or_else(|| {
                panic!(
                    "{}:1: {link} has no colour of its own",
                    components.path.display()
                )
            });
        assert_eq!(
            colour.value,
            "var(--link)",
            "{}:{}: {link} must be lettered in the link ink",
            components.path.display(),
            colour.line
        );
    }
    // A checkbox's box and tick take its colour, but no haze backs them as one backs its words:
    // under the pointer they keep the link ink, held on the floor, while the words light.
    let marks = components.declaration(".gdl-toggle:hover .gdl-toggle-box", "color");
    assert_eq!(
        marks.value,
        "var(--link)",
        "{}:{}: a checkbox's marks must keep the link ink under the pointer",
        components.path.display(),
        marks.line
    );
}

#[test]
fn the_focus_ring_keeps_3_on_the_floor() {
    let sheet = stylesheet("tokens.css");
    require_contrast(
        &sheet,
        "--focus",
        token(&sheet, "--floor"),
        CONTROL_CONTRAST,
    );
}

#[test]
fn the_floor_is_at_least_the_sheets_floor() {
    let sheet = stylesheet("tokens.css");
    let declaration = sheet.declaration(":root", "--floor");
    let floor = token(&sheet, "--floor");
    let minimum = art_manifest()["floor"]
        .as_f64()
        .expect("scripts/assets/launcher_art.json:1: floor must be numeric");
    assert_eq!(
        floor.alpha,
        1.0,
        "{}:{}: the ink floor must be opaque",
        sheet.path.display(),
        declaration.line
    );
    assert!(
        floor.luminance() >= minimum,
        "{}:{}: the ink floor is below the sheets' luminance floor {minimum}",
        sheet.path.display(),
        declaration.line
    );
}

#[test]
fn the_groove_keeps_3_on_the_floor() {
    let sheet = stylesheet("tokens.css");
    require_contrast(
        &sheet,
        "--groove",
        token(&sheet, "--floor"),
        CONTROL_CONTRAST,
    );
}

#[test]
fn selected_lettering_is_white() {
    let sheet = stylesheet("tokens.css");
    assert_eq!(
        token(&sheet, "--lit"),
        Colour {
            rgb: [1.0; 3],
            alpha: 1.0
        },
        "{}:{}: selected lettering must remain opaque white",
        sheet.path.display(),
        sheet.declaration(":root", "--lit").line
    );
}

#[test]
fn contrast_uses_linear_light_after_alpha_compositing() {
    const TOLERANCE: f64 = 0.000_001;
    let black = Colour::parse("#000").unwrap();
    let white = Colour::parse("#ffffff").unwrap();
    assert!((ratio(black, white) - 21.0).abs() < TOLERANCE);
    let half_black = Colour::parse("rgba(0, 0, 0, .5)").unwrap().over(white);
    assert_eq!(half_black.rgb, [0.5; 3]);
    assert!((half_black.luminance() - 0.214_041_140).abs() < TOLERANCE);
    assert!((ratio(half_black, white) - 3.976_653).abs() < TOLERANCE);
    for value in ["#abcd", "#ééé", "rgba(0,0,0,1.1)", "rgba(NaN,0,0,1)"] {
        assert_eq!(Colour::parse(value), None, "invalid colour {value}");
    }
}
