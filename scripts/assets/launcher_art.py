"""Paints the launcher's parchment art: original procedural images, no game data.

Every image comes from seeded noise and hand-written drawing code, so the same seed
always paints the same pixels. Only colour values were chosen to sit in the game's
palette; no game image is read, sampled, traced or filtered here. The only image read is
our own sheet JPEG, read back to check its floor after encoding.

Reads launcher_art_zones.json beside this script: where each page's words stand on the
sheet over many window sizes, for roomy windows and for small ones.

Writes into src/launcher/ui/art/:
  sheet-w1.jpg    the whole sheet as one opaque image for W1 in a roomy window, stretched over the
                  sheet's box: paper as a small painted texture shown large is, broad soft clouding,
                  blotchy brown mottling drawn out up and down as the game's paper is streaked with its
                  fibres and folds, soft fine mottling (no pixel grain) stronger in some places than
                  others, faint smudges and bleached patches, the soft light and shade of its crumpled
                  facets, broad yellow-green highlights through its middle and upper part; its structure
                  carried by value and its colour following the broad lightness as the game's paper's
                  does (a saturated gold-ochre through the middle, richer as it darkens, olive to
                  yellow-green over its lightest third, brown in its darks), less steeply where words
                  stand, so the paper there reads by light and dark rather than as green clouds beside
                  orange mottle. Its darks are what soaked through and how it was kept, not round spots:
                  rows of invented pseudo-script in an uneven hand (rows of every length and spacing,
                  their baselines wobbling and tilting, their writing leaning its own way, gaps along
                  them, their headlines broken into short uneven pieces, blurred more in some places than
                  others and more in the margins), a faint robed figure, a small tower and a loosely
                  sketched wyvern in a fine pen soaked through from the back, strokes softened into smudges
                  so the rows read as script and no letter can be made out, a little richer than the
                  paper; long creases, narrow valleys with a lit ridge beside them, and a few thin
                  crease lines across the writing; and long upright light and dark streaks in its
                  margins and over the band above the bottom roll. A burnt band from the torn sides as
                  deep as the game's where no word stands, as deep on the right as on the left, a burnt
                  rim just inside them, then the backdrop's own dark. Only where a line of the board's
                  words stands, at one window size or another (each line's own box and a few px round
                  it, ZONE_GROW, easing off over ZONE_EASE), its broad tone eases onto FLOOR + FLOOR_LIFT
                  and the detail riding on it onto FLOOR as mid-tone marks, so ink keeps 4.5:1 there and nothing is
                  flattened (JPEG at 4:4:4); between the lines, in the gutters and in the margins the
                  paper keeps its darks
  sheet-w1-small.jpg, sheet-w5.jpg, sheet-w5-small.jpg, sheet-w2.jpg, sheet-w2-small.jpg,
  sheet-w2-none(-small).jpg, sheet-w2-refused(-small).jpg, sheet-w2-details(-small).jpg
                  the same paper for each board and window class, its floor laid where that board's
                  words stand in that class (the page picks by its own breakpoint); W2 one pair for
                  each of its states, its floor only where that state's lines stand (the page swaps
                  them with the state); on W5's pair, whose folder rows stand at one height over many
                  window sizes, the paper's lift toward the floor eases off round the words by a
                  wandering, uneven front (FRONT_*), so the floored paper ends in no straight line
  lip.webp        the top roll: a flattened curl of the same paper, a little browner and darker than the
                  sheet, a softly shaded tube, its lit face golden, streaked along its length with thin
                  fibres and softly crinkled (the light and shade of small crumpled facets, no crack
                  drawn), a few broad, shallow folds of its twist slanting across it; its upper edge clean,
                  waving slowly; its lower edge rising and falling in lobes of every size with a few torn
                  notches; its underside turning dark brown, a burnt line under it that thickens, thins
                  and breaks, with a few broad soot tongues and drips (no fine bristles), and a long soft
                  shadow on the sheet; both its ends torn, bitten out of above and below and ragged, and
                  charred in uneven dark patches, both tapering: its left end to a point a little low as
                  it curls down and away, a soft fold showing under it; its right end to a point near the
                  middle of its thickness, its top drooping and its lower edge rising to meet there
                  (3-slice)
  roll.webp       the bottom roll: a flattened lip of the same paper, crumpled: a lit crest over its upper
                  quarter about as light as the paper above it, then a long fall through a mid
                  golden-brown into shade, crumpled by creases running along it (broken, of every length,
                  each with a lit ridge, a short kink across it now and then) and broad lumps at uneven
                  spacing, burnt blotches over its lower middle, streaked along its length with thin
                  fibres; the outer turn's torn edge wandering in broad waves with a few shallow teeth and
                  burnt into a dark band, the turn under it dark, its burnt underside nearly black, a
                  faint lit lip above its torn, dark foot; its top waving, the sheet's edge hanging over
                  it here and there; a faint, broken crevice shade on the paper above it and no line; its
                  left end tapering to a point, torn and charred; near its right end the sheet's corner
                  turning up off it, lopsided: the roll's face ending on a long, shallow slant down to
                  the left, a dark mottled wedge under it whose right side rises steeply into the
                  corner's pale, lit golden flap, which runs on from the paper with no edge of its own
                  and darkens toward the sheet's burnt side (3-slice)
  marble.webp     seamless maroon marble for the parchment lettering, laid by rank, red throughout: deep
                  darks and a deep red body, and over about a third of it large, soft worn patches of a
                  lighter rust-red, their lightest held where the 3:1 gate on the paper's floor allows,
                  pitted all through with small mid-tone tan-brown flecks where the lettering is rubbed
                  thin (about a fifth of it, gathered on small patches, more in the wear, each no lighter
                  than a word's lightest tenth may be on the floor); the page gives every marbled letter a
                  soft, translucent rim, a soft edge growing with its size and its own place on the tile,
                  chosen so every word is worn alike; a 504 px tile shown 420 px wide
  src/launcher/ui/styles/outline.css  the sheet's torn outline, as one CSS rule
  scripts/assets/launcher_art.json   dimensions, pixel and encoded hashes, and luminance checks

Manual authoring requires Python 3.9 or newer, numpy and Pillow. The recorded bytes use
Python 3.13.1, numpy==2.5.4 and Pillow==13.0.0. These packages are not needed to build or
run the launcher. Nothing installs packages or fetches resources.

Use --only with one or more image names (with or without their extension) to paint a
subset. Use --check to paint into a temporary folder and compare against the manifest;
this never changes the checked-in images, manifest or stylesheet.
"""
from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import math
import platform
import random
import sys
import tempfile
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
OUT = ROOT / "src" / "launcher" / "ui" / "art"
OUTLINE = OUT.parent / "styles" / "outline.css"
MANIFEST = HERE / "launcher_art.json"
ZONES = HERE / "launcher_art_zones.json"
ZONE_GRID_WIDTH = 360
ZONE_GRID_HEIGHT = 225
REQUIREMENTS = (("numpy", "numpy==2.5.4"), ("PIL", "Pillow==13.0.0"))
SEED = 20261114
np = None
PIL = None
Image = None
ImageDraw = None


def missing_requirements():
    """Return packages needed for painting, without importing either package."""
    return [requirement for module, requirement in REQUIREMENTS if importlib.util.find_spec(module) is None]


def load_requirements():
    """Keep manifest, zone and command-line checks usable with the standard library."""
    missing = missing_requirements()
    if missing:
        return missing
    global np, PIL, Image, ImageDraw
    import numpy as np
    import PIL
    from PIL import Image, ImageDraw
    return []

def field_rng(name):
    """A generator of the paper's own for each named field, seeded from SEED and the field's name,
    so that changing one field's recipe never changes another's."""
    return np.random.default_rng([SEED, zlib.crc32(name.encode("ascii"))])


def field_random(name):
    """The same for the drawing code's choices (positions, strokes, lengths)."""
    return random.Random(SEED * 1000003 + zlib.crc32(name.encode("ascii")))


def spectral(rng, h, w, *, beta=2.0, lo=None, hi=None, stretch=(1.0, 1.0), angle=0.0):
    """Periodic Gaussian noise, unit variance, power ~ 1/f^beta (seamless when tiled).

    lo/hi bound the band by wavelength in pixels; stretch makes features sx wider and
    sy taller, turned by angle (radians)."""
    white = rng.standard_normal((h, w))
    spec = np.fft.rfft2(white)
    fy = np.fft.fftfreq(h)[:, None] + np.zeros((1, w // 2 + 1))
    fx = np.fft.rfftfreq(w)[None, :] + np.zeros((h, 1))
    if angle:
        c, s = math.cos(angle), math.sin(angle)
        fx, fy = c * fx + s * fy, -s * fx + c * fy
    f = np.sqrt((fx * stretch[0]) ** 2 + (fy * stretch[1]) ** 2)
    f[0, 0] = 1.0
    amp = f ** (-beta / 2.0)
    if lo:
        amp /= 1.0 + (1.0 / (lo * f)) ** 6
    if hi:
        amp *= np.exp(-((f * hi) ** 2))
    amp[0, 0] = 0.0
    n = np.fft.irfft2(spec * amp, s=(h, w))
    return (n - n.mean()) / (n.std() + 1e-12)


def noise1d(rng, n, *, beta=2.0, lo=None, hi=None):
    spec = np.fft.rfft(rng.standard_normal(n))
    f = np.fft.rfftfreq(n)
    f[0] = 1.0
    amp = f ** (-beta / 2.0)
    if lo:
        amp /= 1.0 + (1.0 / (lo * f)) ** 6
    if hi:
        amp *= np.exp(-((f * hi) ** 2))
    amp[0] = 0.0
    x = np.fft.irfft(spec * amp, n)
    return (x - x.mean()) / (x.std() + 1e-12)


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def _box(a, r, axis, wrap):
    n = a.shape[axis]
    pad = [(0, 0)] * a.ndim
    pad[axis] = (r + 1, r)
    p = np.pad(a, pad, mode="wrap" if wrap else "edge")
    c = np.cumsum(p, axis=axis, dtype=np.float64)
    hi = np.take(c, np.arange(2 * r + 1, 2 * r + 1 + n), axis=axis)
    lo = np.take(c, np.arange(0, n), axis=axis)
    return (hi - lo) / (2 * r + 1)


def blur(a, sigma, sigma_y=None, wrap=False):
    """Gaussian blur from three box passes per axis; wrap keeps a tile seamless."""
    for axis, s in ((1, sigma), (0, sigma if sigma_y is None else sigma_y)):
        if s <= 0.3:
            continue
        r = max(1, int(round((math.sqrt(4 * s * s + 1) - 1) / 2)))
        for _ in range(3):
            a = _box(a, r, axis, wrap)
    return a


def soften(a, sigma):
    """A small Gaussian blur (sigma under a pixel and a half) from a three-tap kernel per axis."""
    k = math.exp(-1.0 / (2 * sigma * sigma))
    w = k / (1 + 2 * k)
    p = np.pad(a, 1, mode="edge")
    a = (1 - 2 * w) * p[:, 1:-1] + w * (p[:, :-2] + p[:, 2:])
    return (1 - 2 * w) * a[1:-1] + w * (a[:-2] + a[2:])


def lin(c):
    c = np.clip(c, 0, 255) / 255.0
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def luminance(rgb):
    c = lin(rgb)
    return 0.2126 * c[..., 0] + 0.7152 * c[..., 1] + 0.0722 * c[..., 2]


def mix(a, b, t):
    t = np.asarray(t)[..., None]
    return np.asarray(a, dtype=np.float64) * (1 - t) + np.asarray(b, dtype=np.float64) * t


def ramp(t, stops):
    t = np.clip(t, 0.0, 1.0)
    xs = [s[0] for s in stops]
    out = np.empty(t.shape + (3,))
    for c in range(3):
        out[..., c] = np.interp(t, xs, [s[1][c] for s in stops])
    return out


def sample(a, X, Y):
    """Bilinear sampling of a at real coordinates, wrapping round its edges."""
    h, w = a.shape
    x0 = np.floor(X).astype(np.int64)
    y0 = np.floor(Y).astype(np.int64)
    fx, fy = X - x0, Y - y0
    x0 %= w
    y0 %= h
    x1, y1 = (x0 + 1) % w, (y0 + 1) % h
    return (a[y0, x0] * (1 - fx) * (1 - fy) + a[y0, x1] * fx * (1 - fy)
            + a[y1, x0] * (1 - fx) * fy + a[y1, x1] * fx * fy)


def warped(rng, h, w, *, beta, lo, hi, amp, wl=420.0, stretch=(1.0, 1.0)):
    """Periodic noise seen through a smooth periodic warp of amp pixels: organic, never blocky.
    A small amp keeps it cloudy; a large one draws it out into veins. stretch draws its features
    out (sx wider, sy taller) before the warp."""
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float64)
    wx = amp * spectral(rng, h, w, beta=3.0, lo=wl, hi=wl / 8)
    wy = amp * spectral(rng, h, w, beta=3.0, lo=wl, hi=wl / 8)
    return sample(spectral(rng, h, w, beta=beta, lo=lo, hi=hi, stretch=stretch), xx + wx, yy + wy)


def cells(rng, H, W, *, beta, lo=None, hi=None, stretch=(1.0, 1.0), cell=5.5):
    """Noise painted on a coarse grid of cells (cell sheet px each) and stretched over the sheet by
    bilinear sampling, as a small painted texture is when it is shown large: soft under a cell, busy
    from one cell up. lo and hi are in cells. Unit variance."""
    h, w = int(math.ceil(H / cell)) + 2, int(math.ceil(W / cell)) + 2
    small = spectral(rng, h, w, beta=beta, lo=lo, hi=hi, stretch=stretch)
    yy, xx = np.mgrid[0:H, 0:W].astype(np.float64)
    return norm(sample(small, xx / cell + 0.5, yy / cell + 0.5))


def rank(a):
    """Each value's place in the whole field, 0 to 1 (an equalised copy of it)."""
    order = np.argsort(a, axis=None)
    out = np.empty(a.size)
    out[order] = np.linspace(0.0, 1.0, a.size)
    return out.reshape(a.shape)


def norm(a):
    return (a - a.mean()) / (a.std() + 1e-12)


# ----------------------------------------------------------------------------- crumpling


def fold_list(r, span, n, length, width, slope, branch, vertical=0.0):
    """Folds at every angle: n of them with lengths log-uniform in length, each perhaps
    branching once or twice into a shorter fold that leaves it at an angle; a share (vertical)
    of them run within 17 degrees of upright, as a sheet kept rolled creases. A fold is
    (x, y, angle, t0, t1, half-width of the facets beside it, their slope; + valley, - ridge)."""
    w, h = span
    out = []
    lo, hi = math.log(length[0]), math.log(length[1])
    for _ in range(n):
        cx, cy = r.uniform(0, w), r.uniform(0, h)
        ang = math.pi / 2 + r.uniform(-0.3, 0.3) if r.random() < vertical else r.uniform(0, math.pi)
        ln = math.exp(r.uniform(lo, hi))
        sig = r.uniform(*width)
        amp = r.choice([-1, 1]) * r.uniform(*slope)
        out.append((cx, cy, ang, -ln / 2, ln / 2, sig, amp))
        k = 0
        while r.random() < branch and k < 2:
            k += 1
            tb = r.uniform(-0.42 * ln, 0.42 * ln)
            bx, by = cx + tb * math.cos(ang), cy + tb * math.sin(ang)
            bang = ang + r.choice([-1, 1]) * r.uniform(0.45, 1.3)
            out.append((bx, by, bang, 0.0, r.uniform(0.3, 0.75) * ln, sig * r.uniform(0.5, 0.9),
                        r.choice([-1, 1]) * abs(amp) * r.uniform(0.5, 1.0)))
    return out


def folds_height(folds, X, Y, eps, pad, wrap=True):
    """The sheet's height over warped coordinates (X, Y): each fold a soft V along its line,
    fading out toward its ends and away across it, so the facets beside it tilt. With wrap,
    folds near an edge come round the other side (a seamless tile)."""
    h, w = X.shape
    H = np.zeros((h, w))
    shifts = (-1, 0, 1) if wrap else (0,)
    for cx, cy, ang, t0, t1, sig, amp in folds:
        c, sn = math.cos(ang), math.sin(ang)
        reach = max(abs(t0), abs(t1)) + 2.4 * sig + pad
        for kx in shifts:
            for ky in shifts:
                px, py = cx + kx * w, cy + ky * h
                x0, x1 = int(max(0, px - reach)), int(min(w, px + reach + 1))
                y0, y1 = int(max(0, py - reach)), int(min(h, py + reach + 1))
                if x0 >= x1 or y0 >= y1:
                    continue
                dx = X[y0:y1, x0:x1] - px
                dy = Y[y0:y1, x0:x1] - py
                t = dx * c + dy * sn
                d = -dx * sn + dy * c
                taper = min(0.4 * (t1 - t0), 70.0)
                along = smoothstep(t0, t0 + taper, t) * smoothstep(t1, t1 - taper, t)
                H[y0:y1, x0:x1] += amp * along * np.exp(-(d / sig) ** 2) * (np.sqrt(d * d + eps * eps) - eps)
    return H


def shade_of(H, light=(-0.55, -0.7, 1.0)):
    """Lambert light on the height field from the upper left, 0 where the sheet lies flat."""
    lx, ly, lz = light
    n = math.sqrt(lx * lx + ly * ly + lz * lz)
    lx, ly, lz = lx / n, ly / n, lz / n
    gx = (np.roll(H, -1, 1) - np.roll(H, 1, 1)) / 2
    gy = (np.roll(H, -1, 0) - np.roll(H, 1, 0)) / 2
    return ((-gx * lx - gy * ly + lz) / np.sqrt(gx * gx + gy * gy + 1)) / lz - 1.0


def laplacian(H):
    return np.roll(H, 1, 0) + np.roll(H, -1, 0) + np.roll(H, 1, 1) + np.roll(H, -1, 1) - 4 * H


def crumple(rng, r, h, w, *, big, small, warp=7.0, wrap=True, broad=3.0, vertical=0.0, stretch=(1.0, 1.0)):
    """Relief of a crumpled sheet: (shade, crease) where shade is the light on its facets
    (about -0.2 to 0.2) and crease is +1 in the valley creases and -1 on the ridges. vertical is
    the share of folds that run upright, stretch draws the broad undulation out."""
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float64)
    X = xx + warp * spectral(rng, h, w, beta=3.2, lo=360, hi=40)
    Y = yy + warp * spectral(rng, h, w, beta=3.2, lo=360, hi=40)
    H = (folds_height(fold_list(r, (w, h), *big, vertical=vertical), X, Y, 1.6, 3 * warp, wrap)
         + folds_height(fold_list(r, (w, h), *small, vertical=vertical), X, Y, 1.2, 3 * warp, wrap))
    H += broad * spectral(rng, h, w, beta=3.4, lo=700, hi=80, stretch=stretch)
    Hs = blur(H, 0.8, wrap=wrap)
    lap = laplacian(Hs)
    if not wrap:
        # the laplacian wraps round the image's edges; an unwrapped sheet's edges are no crease, and
        # left in they would set the scale below and hide every real crease
        lap[:6, :] = lap[-6:, :] = 0.0
        lap[:, :6] = lap[:, -6:] = 0.0
    lap = blur(lap, 0.7, wrap=wrap)
    return shade_of(Hs), lap / (np.percentile(np.abs(lap), 99.5) + 1e-9)


# ----------------------------------------------------------------------------- colour by lightness

SHEET_HUES = ((0.0, 24.0, 0.55), (0.015, 27.0, 0.6), (0.04, 30.0, 0.64), (0.08, 31.8, 0.64), (0.14, 33.0, 0.64),
              (0.18, 34.2, 0.62), (0.215, 35.4, 0.62), (0.245, 37.0, 0.6), (0.275, 39.6, 0.57), (0.305, 42.4, 0.57),
              (0.335, 46.6, 0.52), (0.365, 53.0, 0.48), (0.395, 60.0, 0.46), (0.43, 64.5, 0.45), (0.475, 65.9, 0.44))


def hue_ramp(t, stops, dh=0.0, ds=0.0):
    """Colours along hue/saturation stops keyed by t (here the luminance; it is set exactly later),
    turned dh degrees and dh more saturated where asked (a tint that keeps the lightness)."""
    hue = np.interp(t, [p for p, _, _ in stops], [h for _, h, _ in stops]) - dh
    sat = np.clip(np.interp(t, [p for p, _, _ in stops], [c for _, _, c in stops]) + ds, 0, 0.9)
    v = 180.0
    lo = v * (1 - sat)
    # past 60 degrees green is the top channel: red falls as the hue climbs
    rise = np.clip(hue / 60.0, 0.0, 1.0)
    fall = 1.0 - np.clip((hue - 60.0) / 60.0, 0.0, 1.0)
    return np.stack([lo + (v - lo) * fall, lo + (v - lo) * rise, lo], axis=-1)


def set_luminance(rgb, target):
    """Scales each pixel (hue and saturation held) until its luminance is target."""
    out = rgb.copy()
    for _ in range(8):
        cur = luminance(out)
        out = np.clip(out * ((target / np.maximum(cur, 1e-6)) ** (1 / 2.2))[..., None], 0, 255)
    return out


# ----------------------------------------------------------------------------- outline


def fmt(v):
    s = f"{v:.2f}".rstrip("0").rstrip(".")
    return s if s not in ("-0", "") else "0"


TOP_EDGE = 3.0       # % down the sheet's box: the sheet's top, hidden under the top roll
BOTTOM_EDGE = 93.5   # % down: its foot, hidden under the bottom roll (the page gives the roll's image down to the
                     # sheet's box a share of the sheet's height and its seam lies well above the foot, so the
                     # foot always lies inside the tube), right across: the roll runs to the sheet's right side,
                     # where the sheet's corner curls up off it (roll's curl)


TUCK = 2.2      # % of the width: how far the sheet's sides draw in under the top roll's ends, so no corner shows
TUCK_FOOT = 1.2  # % of the width: how far the left side flares out into the bottom roll's rounded end


def sheet_outline(seed=41):
    """Closed outline of the sheet in percent of its box: its sides nearly straight with a fine
    soft rag (a point every half per cent of the height or so, small jumps between them), a slow
    wander and a few tears, drawn in under the top roll's ends (TUCK) so the sheet has no square
    corner there; the top hidden under the top roll; the foot hidden under the bottom roll right
    across, the left side flaring a little into the roll's end (TUCK_FOOT). Returns the polygon and
    its four runs (left and right top to bottom, top left to right, bottom right to left)."""
    r = random.Random(seed)

    def side(base, sign, ragged, notches, depth):
        pts = []
        y = TOP_EDGE
        ph1, ph2 = r.uniform(0, 6.3), r.uniform(0, 6.3)
        tears = [(r.uniform(8, 92), r.uniform(*depth), r.uniform(2.2, 3.6), r.uniform(3.5, 7.5), r.random() < 0.5)
                 for _ in range(notches)]
        while y <= 97.4:
            w = 0.5 * math.sin(y / 9.0 + ph1) + 0.25 * math.sin(y / 3.1 + ph2)
            j = r.uniform(-ragged, ragged)
            n = 0.0
            for c, dep, steep, long_, down in tears:
                d = y - c
                span = steep if (d < 0) == down else long_
                if abs(d) < span:
                    n = max(n, dep * (1 - abs(d) / span) ** 1.3 + r.uniform(-0.08, 0.08))
            tuck = TUCK * (1 - min(1.0, max(0.0, (y - TOP_EDGE) / 7.5))) ** 1.6
            foot = -TUCK_FOOT * min(1.0, max(0.0, (y - 82.0) / 9.0)) ** 1.6 if sign > 0 else 0.0
            pts.append((base + sign * (w + j + n + 0.4 + tuck + foot), y))
            y += r.uniform(0.35, 0.7)
        return pts

    left = [p for p in side(1.0, 1, 0.1, 5, (0.9, 2.2)) if p[1] <= BOTTOM_EDGE + 1.6]
    right = [p for p in side(99.0, -1, 0.1, 4, (0.8, 1.6)) if p[1] <= BOTTOM_EDGE + 1.6]
    top = []
    x = left[0][0] + 0.3
    while x < right[0][0] - 0.3:
        top.append((x, TOP_EDGE + r.uniform(-0.5, 0.6)))
        x += r.uniform(1.2, 2.6)
    bottom = []
    x = right[-1][0] - 0.4
    while x > left[-1][0] + 0.4:
        bottom.append((x, BOTTOM_EDGE + 1.6 + r.uniform(-0.4, 0.4)))
        x -= r.uniform(2, 4)
    return top + right + bottom + list(reversed(left)), left, right, top, bottom


# ----------------------------------------------------------------------------- pen work


def nib(draw, pts, width, angle, fill=255):
    """A broad-nib stroke: each segment swept by a slanted nib (a calligrapher's pen)."""
    nx, ny = 0.5 * width * math.cos(angle), 0.5 * width * math.sin(angle)
    for (x0, y0), (x1, y1) in zip(pts, pts[1:]):
        draw.polygon([(x0 + nx, y0 + ny), (x1 + nx, y1 + ny), (x1 - nx, y1 - ny), (x0 - nx, y0 - ny)], fill=fill)


def subdivide(pts, step):
    """The polyline pts with points added so that no segment is longer than step."""
    out = [pts[0]]
    for (x0, y0), (x1, y1) in zip(pts, pts[1:]):
        n = max(1, int(math.ceil(math.hypot(x1 - x0, y1 - y0) / step)))
        out += [(x0 + (x1 - x0) * k / n, y0 + (y1 - y0) * k / n) for k in range(1, n + 1)]
    return out


def nib_ink(draw, r, pts, width, angle, swing=0.3, step=3.0):
    """A broad-nib stroke whose ink runs unevenly along it, up to swing lighter in places, as a pen
    that is running dry and then dipped again leaves it."""
    pts = subdivide(pts, step)
    nx, ny = 0.5 * width * math.cos(angle), 0.5 * width * math.sin(angle)
    ph, turns, base = r.uniform(0, 6.3), r.uniform(0.4, 1.4), r.uniform(1 - 0.4 * swing, 1.0)
    n = max(len(pts) - 1, 1)
    for i, ((x0, y0), (x1, y1)) in enumerate(zip(pts, pts[1:])):
        k = base * (1 - swing * (0.5 + 0.5 * math.sin(ph + 2 * math.pi * turns * i / n)))
        draw.polygon([(x0 + nx, y0 + ny), (x1 + nx, y1 + ny), (x1 - nx, y1 - ny), (x0 - nx, y0 - ny)],
                     fill=int(round(255 * k)))


def bezier(p0, p1, p2, p3, n=24):
    out = []
    for i in range(n + 1):
        t = i / n
        u = 1 - t
        out.append((u ** 3 * p0[0] + 3 * u * u * t * p1[0] + 3 * u * t * t * p2[0] + t ** 3 * p3[0],
                    u ** 3 * p0[1] + 3 * u * u * t * p1[1] + 3 * u * t * t * p2[1] + t ** 3 * p3[1]))
    return out


def pseudo_glyph(r, x, top, h):
    """One invented glyph hanging from the headline: a stem plus one or two small marks
    (a hook, a side bar, a foot, a tick above), and in about half of them a bowl, a loop or a
    curl joined to the stem, closed or nearly so. Built to read as no real letter."""
    w = h * r.uniform(0.5, 0.85)
    strokes = []
    sx = x + w * r.choice([0.25, 0.55, 0.85])

    def j(v):
        return v + r.gauss(0, 0.04 * h)

    stem_len = h * (r.uniform(0.75, 1.0) if r.random() > 0.15 else r.uniform(1.15, 1.35))
    strokes.append([(j(sx), j(top)), (j(sx + r.uniform(-0.06, 0.06) * h), j(top + 0.5 * stem_len)), (j(sx), j(top + stem_len))])
    if r.random() < 0.4:
        # a bowl, loop or curl leaving the stem and coming back to it (or nearly)
        side = -1 if sx > x + 0.5 * w else 1
        kind = r.choice(["bowl", "bowl", "loop", "curl"])
        y0 = top + h * r.uniform(0.18, 0.5)
        span = h * r.uniform(0.32, 0.5)
        reach = side * w * r.uniform(0.38, 0.62)
        if kind == "bowl":
            back = r.uniform(0.0, 0.12) * span
            strokes.append(bezier((sx, y0), (sx + reach * 1.25, y0 - 0.15 * span), (sx + reach * 1.3, y0 + 1.1 * span),
                                  (sx + side * back, y0 + span), 14))
        elif kind == "loop":
            strokes.append(bezier((sx, y0 + span), (sx + reach * 1.4, y0 + 0.9 * span), (sx + reach * 0.9, y0 - 0.5 * span),
                                  (sx + reach * 0.15, y0 + 0.35 * span), 14))
        else:
            strokes.append(bezier((sx, y0), (sx + reach, y0 - 0.2 * span), (sx + reach * 1.15, y0 + 0.8 * span),
                                  (sx + reach * 0.35, y0 + 0.7 * span), 12))
    marks = r.sample(["hook", "bar", "foot", "tick", "fork", "dot", "wave"], r.randint(1, 2))
    for m in marks:
        if m == "hook":
            side = -1 if sx > x + 0.5 * w else 1
            strokes.append([(j(sx), j(top + 0.3 * h)), (j(sx + side * 0.45 * w), j(top + 0.38 * h)),
                            (j(sx + side * 0.5 * w), j(top + 0.62 * h)), (j(sx + side * 0.18 * w), j(top + 0.7 * h))])
        elif m == "bar":
            yy = top + h * r.uniform(0.35, 0.6)
            strokes.append([(j(sx - 0.5 * w), j(yy)), (j(sx), j(yy + 0.05 * h))])
        elif m == "foot":
            strokes.append([(j(sx), j(top + stem_len)), (j(sx + r.choice([-1, 1]) * 0.4 * w), j(top + stem_len - 0.12 * h))])
        elif m == "tick":
            tx = sx + r.uniform(-0.3, 0.3) * w
            strokes.append([(j(tx), j(top - 0.05 * h)), (j(tx + 0.18 * w), j(top - 0.32 * h))])
        elif m == "fork":
            strokes.append([(j(sx), j(top + 0.45 * h)), (j(sx - 0.45 * w), j(top + 0.85 * h))])
        elif m == "dot":
            dx = sx + r.choice([-1, 1]) * 0.42 * w
            strokes.append([(j(dx), j(top + 0.5 * h)), (j(dx + 0.05 * h), j(top + 0.58 * h))])
        else:
            strokes.append([(j(sx - 0.55 * w + k * 0.2 * w), j(top + h * (0.5 + 0.08 * math.sin(k * 2.1)))) for k in range(5)])
    return strokes, w


def ghost_block(r, glyph, bw, bh, angle, gap, pen, keep, ss=2):
    """One block of invented script, written by an uneven hand: rows of glyphs, each of two to four pen
    strokes, under short, uneven pieces of headline, often missing, so the headline is broken all
    along the row and no glyph hangs from a whole bar. The rows are uneven as a page seen through paper is: their spacing varies (now
    and then a line left blank), each starts and stops where it likes and a quarter of them are short,
    each its own glyph size, its baseline tilting a little its own way and wobbling slowly and fast,
    its writing leaning its own way (some upright, most leaning forward, a few back), and a share of
    its words left out (keep), so gaps open along it; all turned by angle; the ink runs unevenly along
    every stroke. Drawn in a canvas of its own with the block in the middle; returns the ink (0..1),
    each pixel's place out from the block's middle as a share of its half size (a rounded rectangle's
    norm, 1 on the block's edge), and the canvas's half size."""
    ca, sa = math.cos(angle), math.sin(angle)
    hx = 0.5 * (abs(bw * ca) + abs(bh * sa)) + 2 * glyph
    hy = 0.5 * (abs(bw * sa) + abs(bh * ca)) + 2 * glyph
    w, h = int(2 * hx), int(2 * hy)
    img = Image.new("L", (w * ss, h * ss), 0)
    draw = ImageDraw.Draw(img)

    def T(x, y):
        return ((hx + x * ca - y * sa) * ss, (hy + x * sa + y * ca) * ss)

    y = -bh / 2 + r.uniform(0, 0.4 * gap)
    while y + glyph < bh / 2:
        if r.random() < 0.05:
            y += gap * r.uniform(0.8, 1.25)       # a line left blank
            continue
        g = glyph * r.uniform(0.86, 1.14)        # this row's own hand
        x = -bw / 2 + r.uniform(0, 4.0 * g)
        end = bw / 2 - (r.uniform(0.3, 0.62) if r.random() < 0.2 else r.uniform(0, 0.2)) * bw
        drift = r.gauss(0, 0.026)
        amp, period, ph = r.uniform(0.1, 0.3) * g, r.uniform(5, 14) * g, r.uniform(0, 6.3)
        amp2, period2, ph2 = r.uniform(0.03, 0.1) * g, r.uniform(1.6, 3.2) * g, r.uniform(0, 6.3)
        lean = r.choice([0.0, 0.12, 0.2, 0.28, 0.32, -0.1])

        def base(px, y=y, drift=drift, amp=amp, period=period, ph=ph, amp2=amp2, period2=period2, ph2=ph2):
            return (y + (px + bw / 2) * drift + amp * math.sin(px / period * 2 * math.pi + ph)
                    + amp2 * math.sin(px / period2 * 2 * math.pi + ph2))

        def S(px, py, x0, top):
            """A point of a glyph hung from top at x0, its writing leaning this row's way."""
            return T(px - lean * (py - top), py)

        while x < end - 1.5 * g:
            on = r.random() < keep
            for _ in range(r.randint(1, 6)):
                if on:
                    top = base(x)
                    strokes, gw = pseudo_glyph(r, x, top, g)
                    for st in strokes[:4]:
                        nib_ink(draw, r, [S(px, py, x, top) for px, py in st], pen * ss * r.uniform(0.75, 1.2),
                                angle + math.radians(40))
                    # a short piece of headline over part of the glyph, uneven and often missing, so the
                    # headline is broken all along the row and no glyph hangs from a whole bar
                    if r.random() < 0.75:
                        piece = gw * r.uniform(0.4, 0.85)
                        p0 = x + r.uniform(-0.1 * g, max(0.0, gw - piece))
                        p1 = p0 + piece
                        line = [(p0, base(p0) + r.gauss(0, 0.04 * g)), (0.5 * (p0 + p1), base(0.5 * (p0 + p1))),
                                (p1, base(p1) + r.gauss(0, 0.05 * g))]
                        nib_ink(draw, r, [T(px, py) for px, py in line], pen * ss * r.uniform(0.7, 1.0), angle + math.radians(85))
                x += g * r.uniform(0.58, 1.0)
                if x > end - g:
                    break
            x += g * r.uniform(0.6, 1.5)
        y += gap * r.uniform(0.78, 1.3)
    ink = np.asarray(img.resize((w, h), Image.LANCZOS), dtype=np.float64) / 255.0
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float64)
    lx = (xx - hx) * ca + (yy - hy) * sa
    ly = -(xx - hx) * sa + (yy - hy) * ca
    return ink, ((np.abs(lx) / (0.5 * bw)) ** 6 + (np.abs(ly) / (0.5 * bh)) ** 6) ** (1 / 6), hx, hy


GHOST_BLOCKS = ((0.03, 0.09, 0.69, 0.6), (0.06, 0.63, 0.6, 0.86), (0.72, 0.08, 0.97, 0.33))


def ghost_writing(rng, r, W, H):
    """Writing showing through from the back: GHOST_BLOCKS of invented script in uneven rows
    (ghost_block), as a page of text seen through paper, each block its own glyph size, pen and
    slight turn. The glyphs are 25-31 px of this 1440 px sheet (about 17-21 px of the window at its
    default size), each two to four pen strokes 4-5 px wide (about 3 px of the window), softened as
    ink soaked through paper is, unevenly: here only a little (2.2 by 1.8 px), there more (3.8 by 3.0
    px), with a faint halo, so the strokes run together into smudges in rows, blurred more in some
    places than others, and no letter can be made out; the rows fade in and out with the paper's own
    blotching. 0 to 1."""
    out = np.zeros((H, W))
    ragged = spectral(rng, H, W, beta=2.6, lo=200, hi=12)
    flow = 0.6 + 0.4 * smoothstep(-1.4, 0.8, spectral(rng, H, W, beta=2.4, lo=70, hi=12))
    soft_at = smoothstep(-0.7, 0.7, spectral(field_rng("script-soft-10"), H, W, beta=2.6, lo=260, hi=40))
    for u0, v0, u1, v1 in GHOST_BLOCKS:
        glyph = r.uniform(25.0, 31.0)
        bw, bh = (u1 - u0) * W, (v1 - v0) * H
        angle = math.radians(r.uniform(-2.5, 2.5))
        ink, rho, hx, hy = ghost_block(r, glyph, bw, bh, angle, glyph * r.uniform(1.72, 1.86), glyph * r.uniform(0.16, 0.18),
                                       r.uniform(0.88, 0.96))
        x0, y0 = int(round(0.5 * (u0 + u1) * W - hx)), int(round(0.5 * (v0 + v1) * H - hy))
        h, w = ink.shape
        ax0, ay0, ax1, ay1 = max(0, x0), max(0, y0), min(W, x0 + w), min(H, y0 + h)
        sub = (slice(ay0 - y0, ay1 - y0), slice(ax0 - x0, ax1 - x0))
        m = np.zeros((h, w))
        m[sub] = soft_at[ay0:ay1, ax0:ax1]
        ink = np.clip(1.25 * (blur(ink, 2.2, 1.8) * (1 - m) + 1.25 * blur(ink, 3.8, 3.0) * m) + 0.25 * blur(ink, 7.0, 5.0), 0, 1)
        fade = 1 - smoothstep(0.86, 1.04, rho[sub] + 0.06 * ragged[ay0:ay1, ax0:ax1])
        a = ink[sub] * flow[ay0:ay1, ax0:ax1] * fade * r.uniform(0.85, 1.0)
        out[ay0:ay1, ax0:ax1] = 1 - (1 - out[ay0:ay1, ax0:ax1]) * (1 - a)
    # the rows fade in and out with the paper's blotching, over 80-300 px
    patchy = 0.4 + 0.6 * smoothstep(-1.1, 0.7, spectral(rng, H, W, beta=2.6, lo=300, hi=40))
    return np.clip(out * patchy, 0, 1)


def sketch_line(draw, r, pts, pen, ss, *, seg=(20.0, 60.0), gap=(0.15, 0.4), wander=(2.0, 120.0), wob=0.6):
    """A line as a quick sketch draws it: overlapping strokes of 20-60 px along it, a gap of a sixth
    to two fifths of a stroke now and then, each stroke a little off the line and tapering at its ends,
    its weight varying; the whole line wavering by wander[0] px every wander[1] px or so. pts in
    image px."""
    pts = subdivide(pts, 2.0)
    s = np.concatenate([[0.0], np.cumsum([math.hypot(x1 - x0, y1 - y0) for (x0, y0), (x1, y1) in zip(pts, pts[1:])])])
    total = float(s[-1])
    if total < 2.0:
        return
    xs, ys = np.array([p[0] for p in pts]), np.array([p[1] for p in pts])
    amp, wl, ph = wander[0] * r.uniform(0.6, 1.2), wander[1] * r.uniform(0.7, 1.3), r.uniform(0, 6.3)
    t = -r.uniform(0, 10.0)
    while t < total:
        ln = r.uniform(*seg)
        a, b = max(t, 0.0), min(t + ln, total)
        if b - a > 3.0:
            off, wgt = r.gauss(0, 0.8), r.uniform(0.6, 1.25)
            stroke = []
            for q in np.linspace(a, b, max(3, int((b - a) / 3.0))):
                x, y = float(np.interp(q, s, xs)), float(np.interp(q, s, ys))
                k = int(np.clip(np.searchsorted(s, q), 1, len(s) - 1))
                dx, dy = xs[k] - xs[k - 1], ys[k] - ys[k - 1]
                d = math.hypot(dx, dy) or 1.0
                o = off + amp * math.sin(2 * math.pi * q / wl + ph)
                stroke.append((x - dy / d * o + r.gauss(0, wob), y + dx / d * o + r.gauss(0, wob)))
            for i, ((x0, y0), (x1, y1)) in enumerate(zip(stroke, stroke[1:])):
                u = (i + 0.5) / max(len(stroke) - 1, 1)
                w = pen * wgt * (0.35 + 0.65 * math.sin(math.pi * u) ** 0.5)
                nib(draw, [(x0 * ss, y0 * ss), (x1 * ss, y1 * ss)], w * ss, math.radians(30))
        t += ln * (r.uniform(1 + gap[0], 1 + gap[1]) if r.random() < 0.3 else r.uniform(0.72, 0.92))


def hatch(draw, r, poly, ox, oy, sc, pen, ss, *, spacing=9.0, angle=0.6, keep=0.75):
    """Loose hatching over a polygon (in a drawing's own units), its strokes of uneven length and
    weight, a share left out, each ending where it likes near the outline."""
    px = [ox + x * sc for x, _ in poly]
    py = [oy + y * sc for _, y in poly]
    x0, x1, y0, y1 = min(px), max(px), min(py), max(py)
    ca, sa = math.cos(angle), math.sin(angle)
    reach = math.hypot(x1 - x0, y1 - y0)
    mask = Image.new("L", (int(x1 - x0) + 4, int(y1 - y0) + 4), 0)
    ImageDraw.Draw(mask).polygon([(x - x0 + 2, y - y0 + 2) for x, y in zip(px, py)], fill=255)
    m = np.asarray(mask) > 0
    c = -reach / 2
    while c < reach / 2:
        if r.random() < keep:
            cx, cy = 0.5 * (x0 + x1) - sa * c, 0.5 * (y0 + y1) + ca * c
            ins = [q for q in np.linspace(-reach / 2, reach / 2, 90)
                   if 0 <= int(cy + sa * q - y0 + 2) < m.shape[0] and 0 <= int(cx + ca * q - x0 + 2) < m.shape[1]
                   and m[int(cy + sa * q - y0 + 2), int(cx + ca * q - x0 + 2)]]
            if len(ins) > 2:
                q0 = ins[0] + r.uniform(0, 0.25) * (ins[-1] - ins[0])
                q1 = ins[-1] - r.uniform(0, 0.3) * (ins[-1] - ins[0])
                if q1 - q0 > 4:
                    sketch_line(draw, r, [(cx + ca * q0, cy + sa * q0), (cx + ca * q1, cy + sa * q1)], pen * r.uniform(0.5, 0.9), ss,
                                seg=(12.0, 30.0), wander=(0.8, 60.0))
        c += spacing * r.uniform(0.75, 1.3)


# an original drawing: a wyvern coiled on a crag, its wing raised (a 100 x 130 box). The wing is a
# bat's: arm and forearm to the wrist, four finger bones spreading from it, the membrane sagging
# in scallops between their tips and back to the body.
WYVERN = (
    ((40, 22), (34, 18), (26, 20), (22, 26)), ((22, 26), (26, 29), (34, 30), (40, 30)),   # head, looking left
    ((38, 20), (42, 12), (48, 8), (54, 6)), ((40, 21), (46, 16), (50, 15), (56, 14)),      # horns
    ((40, 30), (46, 40), (44, 52), (40, 60)), ((44, 22), (54, 32), (54, 46), (50, 56)),    # neck
    ((50, 56), (62, 58), (74, 66), (78, 80)), ((40, 60), (40, 74), (48, 86), (62, 90)),    # back and belly
    ((66, 74), (74, 78), (76, 90), (70, 96)), ((70, 96), (66, 98), (62, 97), (60, 99)),    # haunch and claw
    ((78, 80), (90, 92), (86, 108), (70, 110)), ((70, 110), (52, 112), (40, 104), (46, 96)),   # tail round the crag
    ((53, 42), (55, 34), (58, 28), (62, 24)), ((62, 24), (66, 18), (70, 13), (74, 10)),    # arm and forearm
    ((74, 10), (71, 6), (68, 5), (66, 7)),                                                 # the thumb's claw
    ((74, 10), (82, 7), (90, 4), (97, 2)), ((74, 10), (84, 13), (92, 17), (99, 21)),       # finger bones
    ((74, 10), (82, 20), (88, 30), (94, 39)), ((74, 10), (77, 24), (79, 36), (80, 48)),
    ((97, 2), (93, 8), (93, 15), (99, 21)), ((99, 21), (91, 26), (89, 33), (94, 39)),      # the membrane's scallops
    ((94, 39), (87, 39), (82, 43), (80, 48)), ((80, 48), (72, 44), (62, 46), (55, 52)),
    ((20, 126), (30, 110), (44, 116), (52, 108)), ((52, 108), (62, 116), (78, 112), (92, 124)),   # the crag
    ((30, 118), (34, 124), (40, 126), (46, 128)),
)
WYVERN_WASH = (   # the membrane and the body's shaded side, washed in
    [(74, 10), (97, 2), (93, 12), (99, 21), (90, 30), (94, 39), (84, 42), (80, 48), (68, 45), (56, 51), (60, 30)],
    [(40, 60), (44, 52), (50, 56), (62, 60), (72, 68), (76, 80), (62, 88), (48, 84), (41, 72)],
)


# loose lines round the wyvern that belong to no part of it (the crag's cracks, the ground, a few
# tries at the wing), so the drawing dissolves into the sheet rather than standing as a motif
WYVERN_LOOSE = (
    ((8, 112), (16, 104), (24, 108), (30, 100)), ((60, 120), (70, 124), (84, 120), (96, 128)),
    ((34, 114), (38, 120), (36, 126), (40, 132)), ((88, 116), (92, 110), (98, 112), (104, 106)),
    ((70, 14), (80, 0), (92, -4), (102, -2)), ((100, 24), (104, 30), (104, 38), (100, 44)),
    ((20, 50), (14, 60), (12, 74), (16, 88)), ((28, 92), (22, 98), (20, 106), (24, 112)),
)


def wyvern(draw, r, ox, oy, sc, pen, ss):
    """The wyvern as a quick sketch: every line broken into overlapping strokes with gaps, gone over
    twice in places, a few loose lines round it, the membrane hatched loosely rather than washed."""
    for k in range(2):
        for p0, p1, p2, p3 in WYVERN:
            if k == 1 and r.random() < 0.45:
                continue
            pts = bezier(*[(ox + x * sc, oy + y * sc) for x, y in (p0, p1, p2, p3)], 30)
            sketch_line(draw, r, pts, pen * (1.0 if k == 0 else 0.6), ss, wander=(1.8 + 1.5 * k, 110.0))
    for p0, p1, p2, p3 in WYVERN_LOOSE:
        sketch_line(draw, r, bezier(*[(ox + x * sc, oy + y * sc) for x, y in (p0, p1, p2, p3)], 24), pen * 0.6, ss,
                    gap=(0.5, 0.9), wander=(2.5, 90.0))
    hatch(draw, r, WYVERN_WASH[0], ox, oy, sc, pen * 0.7, ss, spacing=11.0, angle=0.55)


def arch(P, cx, top, w, h, n=8):
    """An arched opening's outline: up one jamb, over a round head, down the other, along the sill."""
    head = bezier(P(cx - w / 2, top + w * 0.5), P(cx - w / 2, top - w * 0.15), P(cx + w / 2, top - w * 0.15),
                  P(cx + w / 2, top + w * 0.5), n)
    return [P(cx - w / 2, top + h)] + head + [P(cx + w / 2, top + h), P(cx - w / 2, top + h)]


def tower(draw, r, ox, oy, sc, pen, ss):
    """An original drawing: a square keep with a battlemented parapet and a taller round turret
    rising at its corner, a pennant over it, arched windows and a door, stone courses, standing
    on a rocky knoll with a path winding down from it (a 110 x 200 box)."""
    def P(x, y):
        return (ox + x * sc, oy + y * sc)

    lines = [[P(28, 178), P(30, 70)], [P(76, 178), P(74, 70)],                       # the keep's walls
             [P(25, 62), P(25, 70), P(79, 70), P(79, 62)]]                             # its corbelled parapet
    merlons = [P(25, 62)]
    for x in (25, 33, 41, 49):
        merlons += [P(x + 4, 62), P(x + 4, 54), P(x + 8, 54), P(x + 8, 62)]
    lines.append(merlons + [P(58, 62)])
    lines += [bezier(P(58, 62), P(58.5, 48), P(59, 35), P(59.5, 26), 12),               # the turret
              bezier(P(79, 62), P(78.5, 48), P(78, 35), P(77.5, 26), 12),
              [P(57, 26), P(80, 26)],
              [P(57, 26), P(57, 18), P(61, 18), P(61, 22), P(65, 22), P(65, 18), P(69, 18), P(69, 22), P(73, 22),
               P(73, 18), P(77, 18), P(77, 22), P(80, 22), P(80, 26)],
              [P(68.5, 18), P(68.5, 2)],                                                # its pennant
              bezier(P(68.5, 2), P(74, 0), P(79, 5), P(86, 3), 10), bezier(P(86, 3), P(80, 7), P(75, 9), P(68.5, 8), 10)]
    lines += [arch(P, 40, 92, 6, 13), arch(P, 62, 116, 6, 13), arch(P, 68.5, 36, 4.5, 10), arch(P, 40, 132, 5, 11)]
    lines.append(arch(P, 52, 156, 13, 22, 10)[:-1])                                     # the door
    lines += [bezier(P(29.5, yv), P(42, yv + 1.6), P(62, yv + 1.6), P(74.5, yv), 14) for yv in (86, 108, 128, 150)]
    lines += [[P(x0, y0), P(x0, y0 + 8)] for x0, y0 in ((37, 86), (58, 86), (52, 108), (34, 128), (66, 128), (45, 150), (68, 150))]
    lines += [bezier(P(2, 198), P(12, 180), P(22, 184), P(28, 178), 16),                 # the knoll and the path
              bezier(P(76, 178), P(88, 181), P(98, 188), P(110, 199), 16),
              bezier(P(12, 191), P(22, 187), P(30, 193), P(40, 190), 12),
              bezier(P(52, 179), P(62, 186), P(46, 191), P(60, 199), 14),
              bezier(P(80, 188), P(86, 190), P(90, 186), P(96, 191), 10)]
    for k in range(2):
        for pts in lines:
            if k == 1 and r.random() < 0.5:
                continue
            sketch_line(draw, r, pts, pen * (1.0 if k == 0 else 0.6), ss, seg=(14.0, 40.0), wander=(1.0, 80.0))


# an original drawing: a tall robed figure with a staff, seen from the front, its hood up (a 110 x 200
# box). Mostly the long upright folds of its robe, as a quick sketch of a figure is.
ROBED = (
    ((44, 22), (45, 10), (52, 3), (59, 0)), ((59, 0), (61, 9), (64, 17), (67, 25)),          # the hood
    ((49, 23), (52, 31), (59, 32), (63, 25)),                                                # the face's shadow
    ((44, 22), (36, 29), (30, 39), (27, 52)), ((67, 25), (75, 31), (81, 41), (83, 53)),      # the shoulders
    ((27, 52), (23, 100), (19, 150), (13, 196)), ((83, 53), (85, 100), (89, 150), (95, 196)),   # the robe's sides
    ((13, 196), (38, 201), (70, 199), (95, 196)),                                            # its hem
    ((40, 58), (38, 108), (36, 152), (33, 194)), ((54, 36), (55, 98), (55, 150), (54, 198)),   # its folds
    ((67, 58), (69, 108), (71, 152), (74, 196)), ((47, 92), (45, 130), (45, 162), (43, 197)),
    ((31, 96), (49, 101), (68, 101), (85, 96)),                                              # the belt
    ((83, 53), (91, 59), (97, 65), (102, 70)), ((97, 64), (102, 61), (107, 66), (103, 74)),   # the arm and hand
    ((104, 6), (104, 70), (105, 136), (106, 200)), ((100, 8), (103, 2), (108, 3), (108, 9)),   # the staff
)
ROBED_WASH = ([(55, 36), (67, 25), (83, 53), (85, 100), (89, 150), (95, 196), (54, 198), (55, 98)],)


def robed(draw, r, ox, oy, sc, pen, ss):
    """The robed figure as a quick sketch: broken strokes, its long folds wavering a few px every
    hundred or so and tapering, left unfinished here and there."""
    for k in range(2):
        for p0, p1, p2, p3 in ROBED:
            if k == 1 and r.random() < 0.5:
                continue
            pts = bezier(*[(ox + x * sc, oy + y * sc) for x, y in (p0, p1, p2, p3)], 40)
            sketch_line(draw, r, pts, pen * (1.0 if k == 0 else 0.6), ss, seg=(30.0, 80.0), gap=(0.2, 0.5),
                        wander=(6.0, 130.0))


SOFT_CREASES = 9    # long creases across the sheet, as a sheet once rolled and flattened keeps
HAIRLINES = 3       # and a few thin, sharp crease lines, as a sheet folded once keeps


def soft_creases(r, H, W):
    """The sheet's creases: SOFT_CREASES long folds along gently bending lines 300-850 px long, most
    of them near upright and leaning 5-15 degrees the same way (a sheet kept rolled creases across
    its roll), three running diagonally; each a narrow valley 4-9 px wide, its breadth and depth
    changing along it, tapering at its ends, fading in and out and broken here and there, with a
    lit ridge beside it on the side the light comes from; and HAIRLINES thin crease lines 2-3 px wide
    running diagonally across the upper left, where the writing is, as a sheet folded once keeps.
    Nothing is a ruled line: every crease wavers and breaks. Returns the valleys and the ridges, 0 to
    about 1."""
    ss = 2
    valley = Image.new("L", (W * ss, H * ss), 0)
    ridge = Image.new("L", (W * ss, H * ss), 0)
    dv, dr = ImageDraw.Draw(valley), ImageDraw.Draw(ridge)

    def crease(cx, cy, ang, ln, bend, wd, ridge_k, gaps):
        ph, ph2 = r.uniform(0, 6.3), r.uniform(0, 6.3)
        n = 90
        prev = None
        for i in range(n + 1):
            t = i / n - 0.5
            a = ang + bend * t
            wob = 2.0 * math.sin(11.0 * t + ph) + 1.2 * math.sin(23.0 * t + ph2)
            x = cx + ln * t * math.cos(ang) + (0.5 * bend * ln * t * t + wob) * -math.sin(ang)
            y = cy + ln * t * math.sin(ang) + (0.5 * bend * ln * t * t + wob) * math.cos(ang)
            fade = math.sin(math.pi * (t + 0.5)) ** 0.6 * (0.55 + 0.45 * math.sin(6.0 * t + ph))
            for at, gw in gaps:
                fade *= 1 - 0.9 * math.exp(-((t + 0.5 - at) / gw) ** 2)
            if prev is not None:
                (px, py), pf = prev
                f = max(0.0, 0.5 * (fade + pf))
                w = max(1, int(round(wd * (0.6 + 0.6 * f) * ss)))
                nx, ny = -math.sin(a), math.cos(a)
                off = 0.75 * wd + 1.0
                dv.line([(px * ss, py * ss), (x * ss, y * ss)], fill=int(round(255 * f)), width=w)
                if ridge_k:
                    dr.line([((px - nx * off) * ss, (py - ny * off) * ss), ((x - nx * off) * ss, (y - ny * off) * ss)],
                            fill=int(round(255 * f * ridge_k)), width=max(1, int(round(1.3 * wd * ss))))
            prev = ((x, y), fade)

    for k in range(SOFT_CREASES):
        cx, cy = W * (0.05 + 0.9 * (k + r.uniform(0.15, 0.85)) / SOFT_CREASES), r.uniform(0.25 * H, 0.75 * H)
        diag = k % 3 == 1
        ang = r.uniform(0.55, 0.85) if diag else math.pi / 2 + r.uniform(0.09, 0.26)
        gaps = [(r.uniform(0.2, 0.8), r.uniform(0.03, 0.07)) for _ in range(r.randint(1, 2))]
        crease(cx, cy, ang, r.uniform(300, 850), r.uniform(-0.2, 0.2), r.uniform(5.0, 10.0), r.uniform(0.7, 1.0), gaps)
    for _ in range(HAIRLINES):
        cx, cy = r.uniform(0.08 * W, 0.42 * W), r.uniform(0.12 * H, 0.45 * H)
        gaps = [(r.uniform(0.25, 0.75), r.uniform(0.03, 0.06))]
        crease(cx, cy, r.uniform(0.45, 0.75), r.uniform(220, 420), r.uniform(-0.12, 0.12), r.uniform(2.0, 3.0), 0.0, gaps)
    to = lambda im: np.asarray(im.resize((W, H), Image.LANCZOS), dtype=np.float64) / 255.0  # noqa: E731
    return blur(to(valley), 2.0), blur(to(ridge), 3.2)


def line_drawings(r, W, H):
    """The drawings showing through from the back of the sheet: quick,
    broken pen work and a little shade, well softened
    (3-4.6 px, with a wide halo),
    as ink soaked through paper is. The wyvern fills the lower right (about 60% of the sheet's height), sketched with the broadest pen, its wing hatched loosely and its
    body washed faintly, loose lines round it; a tall robed figure stands faintly in the middle, its
    robe's long folds wavering; a small castle tower stands in the left margin. 0 to 1."""
    ss = 2

    def layer(fn):
        canvas = Image.new("L", (W * ss, H * ss), 0)
        fn(ImageDraw.Draw(canvas))
        return np.asarray(canvas.resize((W, H), Image.LANCZOS), dtype=np.float64) / 255.0

    def wash(draw, polys, ox, oy, sc, level):
        for poly in polys:
            draw.polygon([((ox + x * sc) * ss, (oy + y * sc) * ss) for x, y in poly], fill=level)

    def tower_wash(draw, ox, oy, sc):
        # the keep's right wall and the turret's right half in shade, and the knoll's slope
        wash(draw, [[(56, 72), (74, 70), (76, 178), (56, 178)], [(68, 26), (79, 26), (78, 62), (68, 62)],
                    [(76, 178), (88, 181), (104, 194), (78, 194)]], ox, oy, sc, 255)

    wx, wy, ws = 0.665 * W, 0.3 * H, 3.95
    wyv = layer(lambda d: wyvern(d, r, wx, wy, ws, 13.5, ss))
    wyv_wash = layer(lambda d: wash(d, WYVERN_WASH[1:], wx, wy, ws, 255))
    tow = layer(lambda d: tower(d, r, 0.004 * W, 0.47 * H, 2.0, 8.0, ss))
    tow_wash = layer(lambda d: tower_wash(d, 0.004 * W, 0.47 * H, 2.0))
    fx, fy, fs = 0.455 * W, 0.11 * H, 3.3
    fig = layer(lambda d: robed(d, r, fx, fy, fs, 12.0, ss))
    fig_wash = layer(lambda d: wash(d, ROBED_WASH, fx, fy, fs, 255))
    lines = np.clip(0.85 * blur(wyv, 3.8) + 0.3 * blur(wyv, 8.0) + 0.55 * blur(tow, 3.0) + 0.2 * blur(tow, 7.0)
                    + 0.7 * blur(fig, 4.6) + 0.3 * blur(fig, 11.0), 0, 1)
    shade = 0.3 * blur(wyv_wash, 8.0) + 0.2 * blur(tow_wash, 6.0) + 0.2 * blur(fig_wash, 12.0)
    return np.clip(lines + shade, 0, 1)


# ----------------------------------------------------------------------------- the sheet

SHEET_SIZE = (1440, 900)    # px; stretched over the sheet's box, whose aspect runs from 1.47 to 1.8 (the page caps it)
FLOOR = 0.210               # least relative luminance wherever words may stand: the ink (#160c03) keeps 4.5:1 from
                            # 0.195; the rest is the room the marble's lighter streaks take (the lightest tenth of
                            # every marbled word keeps 3:1 on it)
FLOOR_LIFT = 0.04           # where words stand the paper's broad tone (FLOOR_LOW) eases onto FLOOR + this, and the
FLOOR_KNEE = 0.015          # detail riding on it eases onto FLOOR in the room left under it: a smudge, a stroke of the
FLOOR_LOW = 12.0            # writing on the back or the grain keeps its shape and texture there, only shallower, a
FLOOR_SLACK = 0.006         # how far under FLOOR the decoded JPEG may ring before the source is lifted
ZONE_GROW = 6.0             # sheet px: the floor holds over each line's own box (and its few px of margin) grown by
                            # about this much, so a line between two of the swept window sizes stays on it
ZONE_EASE = 13.0            # sheet px: and eases off over about two and a half times this outside it, so the floor's
LEVELS = ((0.0, 0.13), (0.08, 0.178), (0.18, 0.205), (0.3, 0.228), (0.42, 0.254), (0.52, 0.28), (0.6, 0.304), (0.68, 0.336),
          (0.77, 0.376), (0.86, 0.42), (0.94, 0.457), (1.0, 0.49))
CELL = 5.5                  # sheet px per cell of the painted texture: about 3.8 px of the window at its default size,
BROAD_W = 0.9              # the weight of the paper's broad clouding
CELL_W = (0.34, 0.34)      # the weights of its painted mottle (1-30 cells) and of its blotches (2-60 cells); both
CELL_STRETCH = (3.5, 3.9)  # how much taller than wide the mottle's and the blotches' features are
FINE_W = 0.05              # its fine mottling, soft blotches 3-8 px of the window across with no line or pixel grain
                           # in it, stronger in some places than others: this share of the luminance either way
FINE_CELL = 9.0            # sheet px per cell of that mottling
STREAK_W = 0.18            # how much the paper's long upright streaks (light and dark, 6-14 px of the window wide and
SMUDGE_W = 0.4             # the weight of its darker smudges and bleached patches (faint: the darks are the
                           # writing and drawings soaked through and the creases, not round spots)
SOFTEN = 10.0
FOLDS = 0.18               # the weight of the soft, broken light and shade of its folds (faint: no streaks)
CRINKLE = 0.3              # the weight of the soft light and shade of its crumpled facets (no crease is drawn as a line)
GLOW_C, GLOW_R = (0.49, 0.42), (0.4, 0.46)
GLOW_W = 0.65                                 # upper middle: its centre and radii (shares of the sheet) and its weight
VIG_DEPTH = 0.78           # the burn takes this much of the light at the torn edge (more in its burnt smudges),
VIG_REACH = 170.0
                           # 120 px of a 768 px screen deep), and only where no word stands
VIG_RIGHT = 1.3            # the burn reaches this much further in from the sheet's right side, as deep as the left's
VIG_CLEAR = 30.0           # sheet px: how far outside where words stand the burn takes to come in
GHOST = (0.64, 0.42)       # how much light the writing and the drawings on the back take from the paper (the floor
GHOST_MARGIN = 0.375       # catches whatever would go under it where words stand), and how much more in the margins
GHOST_SOFT = 1.6           # sheet px: how much more the writing and drawings are softened in the margins, as ink seen
                           # through more paper is
CREASE_W = 0.38            # how much light the creases take at their deepest (their lit ridges give back half that)
SHEET_SOFTEN = 0.7          # sheet px: the last, gentle softening of the whole sheet
HUE_ZONE = 0.62            # where words stand the colour follows the lightness this much less steeply, so its light
                           # and dark read by value there rather than as green clouds beside orange mottle
HUE_FREE = 1.2             # degrees: how far the paper's colour wanders at a fixed lightness, over 60-200 px
HUE_KEY = 14.0             # sheet px: the colour follows the lightness blurred this much (the broad tone), not the grain
INK_HUE = (0.0, -0.08)     # how much redder (degrees) and duller (saturation) the writing and drawings on the back are
                           # than paper as dark: soaked in, a little richer than the paper, never a grey
MARGIN_SMUDGE = 0.22       # how much deeper the brown smudges go in the margins, where no word stands
BACKDROP_L = 0.0045         # the page's backdrop, which the torn edge falls into
# W5's sheets: its folder rows stand at nearly the same height across a wide range of window sizes, so the
# union of their boxes ends in one long straight edge across the sheet, and the floor under it showed as a
# lighter strip with a ruled top. There the paper's lift toward the floor eases off by a wandering front
# instead: the floor that keeps the words readable stays where it was (the zone and its short ease, where
# the dark detail eases onto FLOOR), while the lift of the broad tone and the margins' extra script,
# smudges and streaks fade out by distance from the zone over a reach that wanders along the edge (FRONT_
# REACH, its log moved by a slow noise of FRONT_WANDER, wavelengths FRONT_BAND) with a soft, uneven front
# (FRONT_RAG px, wavelengths FRONT_RAG_BAND), kept out of the burnt band and off the rolls' shade; so the
# paper lightens gradually and irregularly toward the words, as a cloud of its own does, and keeps its
# marks between them.
FRONT_SHEETS = ("w5", "w5_small")
FRONT_REACH = 50.0          # sheet px: the lift's mean reach out from the zone
FRONT_WANDER = 0.75         # how far the reach wanders along the edge (its log, per unit of a unit-variance noise)
FRONT_BAND = (360, 80)      # sheet px: the wavelengths the wandering runs over (longest, shortest)
FRONT_RAG = 14.0            # sheet px: the front's own unevenness
FRONT_RAG_BAND = (160, 44)
FRONT_BURN = 1.6            # the front fades out as the burnt band comes in (at this many times its weight)
FRONT_STEP = 4              # sheet px: the grid the distance from the zone is measured on


def zone_maps(occ, W, H):
    """A layout's zones on the sheet, from its occupancy grid (1 where some line of words stands at
    some window size, each line's own box with a few px round it): hard, those boxes grown by about
    ZONE_GROW px, so a line at a window size between two swept ones stays on them (the floor holds in
    full there); floor, the same easing off outward over about twice ZONE_EASE, so the floor's edge
    never shows as a line where the paper round it is darker, and the paper keeps its darks between
    the lines, in the gutters and in the margins."""
    occ = np.asarray(occ, dtype=np.uint8)
    z0 = np.asarray(Image.fromarray(occ * 255).resize((W, H), Image.NEAREST), dtype=np.float64) / 255.0
    hard = blur(z0, ZONE_GROW) > 0.04
    hf = hard.astype(np.float64)
    floor = np.maximum(hf, smoothstep(0.0, 1.0, blur(hf, ZONE_EASE) * 2.0))
    return hard, floor


def outside_distance(hard, step=FRONT_STEP):
    """Each pixel's distance (sheet px) out from the zone, 0 inside it: measured exactly on a grid of
    step px cells to the zone's boundary cells, then laid back over the sheet bilinearly."""
    H, W = hard.shape
    h, w = H // step, W // step
    small = hard[: h * step, : w * step].reshape(h, step, w, step).any(axis=(1, 3))
    pad = np.pad(small, 1)
    inner = pad[1:-1, 1:-1] & pad[:-2, 1:-1] & pad[2:, 1:-1] & pad[1:-1, :-2] & pad[1:-1, 2:]
    by, bx = np.nonzero(small & ~inner)
    edge = np.stack([bx, by], 1).astype(np.float32)
    oy, ox = np.nonzero(~small)
    out = np.stack([ox, oy], 1).astype(np.float32)
    d = np.zeros((h, w), dtype=np.float32)
    for k in range(0, len(out), 1500):
        q = out[k:k + 1500]
        d[oy[k:k + 1500], ox[k:k + 1500]] = np.sqrt(((q[:, None, :] - edge[None, :, :]) ** 2).sum(-1).min(1))
    full = np.asarray(Image.fromarray(d * step).resize((W, H), Image.BILINEAR), dtype=np.float64)
    return np.where(hard, 0.0, np.maximum(full, 0.0))


def wandering_front(hard, W, H):
    """How much of the paper's lift toward the floor holds round the zone (1 at its edge, easing to 0):
    by distance out from it over a reach that wanders along the edge, its front uneven, so the lift
    never ends in a straight line (FRONT_*)."""
    d = outside_distance(hard)
    wander = spectral(field_rng("zone-wander"), H, W, beta=2.6, lo=FRONT_BAND[0], hi=FRONT_BAND[1])
    rag = spectral(field_rng("zone-rag"), H, W, beta=2.0, lo=FRONT_RAG_BAND[0], hi=FRONT_RAG_BAND[1])
    reach = FRONT_REACH * np.exp(FRONT_WANDER * np.clip(wander, -2.2, 2.2))
    return 1.0 - smoothstep(0.0, 1.0, np.maximum(d + FRONT_RAG * rag, 0.0) / reach)


def safe_region(hard, W, H, win=90, sigma=28.0):
    """Where no word ever stands, the margin the burnt vignette may darken: per row, how far a pixel
    lies left of the words' zone or right of it, measured from an envelope of the zone's sides that
    is smooth (each side the furthest out over 90 rows round it, smoothed over about 28 rows, and
    never inside that row's own zone), so the vignette's front follows the zone without showing its
    blocky outline. Rows above and below the zone take the nearest row's envelope (they lie under
    the rolls). Returns that distance in px (0 inside the envelope)."""
    rows = np.nonzero(hard.any(1))[0]
    first = np.argmax(hard, 1).astype(np.float64)
    last = (W - 1 - np.argmax(hard[:, ::-1], 1)).astype(np.float64)
    ys = np.arange(H)
    first = np.interp(ys, rows, first[rows])
    last = np.interp(ys, rows, last[rows])
    pad_f = np.pad(first, win, mode="edge")
    pad_l = np.pad(last, win, mode="edge")
    out_f = np.min(np.stack([pad_f[k:k + H] for k in range(2 * win + 1)]), axis=0)
    out_l = np.max(np.stack([pad_l[k:k + H] for k in range(2 * win + 1)]), axis=0)
    out_f = np.minimum(blur(out_f[:, None], 0.0, sigma)[:, 0], first)
    out_l = np.maximum(blur(out_l[:, None], 0.0, sigma)[:, 0], last)
    xx = np.arange(W, dtype=np.float64)[None, :]
    return np.maximum(np.maximum(out_f[:, None] - xx, xx - out_l[:, None]), 0.0)


def edge_distance(W, H, left, right, top, bottom, reach=72):
    """Each pixel's distance in px to the torn outline where it shows: the two torn sides (the top
    and the foot lie under the rolls), to the nearest point of each run within reach rows, so
    notches and tears are followed truly. Also whether the pixel lies inside the whole outline."""
    ys, xs = np.arange(H, dtype=np.float64), np.arange(W, dtype=np.float64)

    def per_row(points):
        py = np.array([p[1] for p in points]) / 100 * (H - 1)
        px = np.array([p[0] for p in points]) / 100 * (W - 1)
        o = np.argsort(py)
        return np.interp(ys, py[o], px[o])

    def per_col(points):
        px = np.array([p[0] for p in points]) / 100 * (W - 1)
        py = np.array([p[1] for p in points]) / 100 * (H - 1)
        o = np.argsort(px)
        return np.interp(xs, px[o], py[o])

    xl, xr, yt, yb = per_row(left), per_row(right), per_col(top), per_col(bottom)
    X, Y = xs[None, :], ys[:, None]
    d = np.full((H, W), 1e4)
    pl, pr = np.pad(xl, reach, mode="edge"), np.pad(xr, reach, mode="edge")
    for k in range(-reach, reach + 1):
        k2 = float(k * k)
        d = np.minimum(d, np.sqrt((X - pl[reach + k: reach + k + H][:, None]) ** 2 + k2))
        d = np.minimum(d, np.sqrt((X - pr[reach + k: reach + k + H][:, None]) ** 2 + k2))
    inside = (X > xl[:, None]) & (X < xr[:, None]) & (Y > yt[None, :]) & (Y < yb[None, :])
    return np.where(inside, d, 0.0), inside


def toward(L, target, a):
    """Luminance laid over by a layer of luminance target at strength a."""
    return L * (1 - a) + target * a


def smudges(rng, H, W):
    """Darker brown smudges with soft edges at two sizes, the larger ones with a faintly darker
    rim, and bleached patches; in the units of the value field the paper is ranked from."""
    out = np.zeros((H, W))
    for lo, hi, amp, q, k in ((300, 18, 8.0, 0.76, 1.0), (150, 12, 6.0, 0.84, 0.6)):
        n = norm(warped(rng, H, W, beta=2.5, lo=lo, hi=hi, amp=amp, wl=lo))
        t = float(np.quantile(n, q))
        inside = smoothstep(t - 0.35, t + 0.45, n)
        rim = np.exp(-((n - t) / 0.12) ** 2) * (lo > 100)
        out -= k * (inside + 0.25 * rim)
    for lo, hi, amp, q, k in ((260, 14, 7.0, 0.8, 0.9), (110, 8, 4.0, 0.86, 0.6)):
        n = norm(warped(rng, H, W, beta=2.5, lo=lo, hi=hi, amp=amp, wl=lo))
        t = float(np.quantile(n, q))
        out += k * smoothstep(t - 0.3, t + 0.5, n)
    return out


FIELDS = ("crumple", "broad", "cells", "cells2", "fine", "finepatch", "streaks", "smudges", "grain", "crumpled", "vig", "burn", "band",
          "rims", "tongue", "hue", "script", "drawing", "folds", "creases")


def paper_fields(W=SHEET_SIZE[0], H=SHEET_SIZE[1], only=None):
    """Everything both layouts' sheets share, so the two are the same sheet of paper: the
    crumple, the painted texture, the smudges, the writing and the drawings showing through. Each
    field draws on a generator of its own (field_rng), so one can be changed alone; only names the
    fields to make (all of them by default)."""
    want = set(only or FIELDS)
    f = {}
    if "crumple" in want:
        f["shade"], f["crease"] = crumple(field_rng("crumple"), field_random("crumple"), H, W,
                                          big=(14, (200, 620), (90, 220), (0.05, 0.1), 0.6),
                                          small=(240, (12, 70), (4, 12), (0.025, 0.06), 0.4), warp=3.0, wrap=False)
    makers = {
        "broad": lambda: warped(field_rng("broad"), H, W, beta=3.0, lo=700, hi=90, amp=12.0),
        # the painted texture: a mottle a cell or a few across, and blotches up to sixty cells, a little
        # taller than wide
        "cells": lambda: cells(field_rng("cells"), H, W, beta=1.6, lo=30, stretch=(1.0, CELL_STRETCH[0]), cell=CELL),
        "cells2": lambda: cells(field_rng("cells2"), H, W, beta=2.2, lo=60, hi=1.2, stretch=(1.0, CELL_STRETCH[1]), cell=CELL),
        # the fine mottling all over: soft blotches a few px across, the paper's own tooth, never a
        # mark nor a pixel grain; stronger here and weaker there (finepatch)
        "fine": lambda: cells(field_rng("fine"), H, W, beta=1.0, lo=3.0, stretch=(1.0, 1.7), cell=FINE_CELL),
        "finepatch": lambda: 0.35 + 1.3 * smoothstep(-1.2, 1.4, spectral(field_rng("finepatch"), H, W, beta=2.4, lo=260, hi=40)),
        # the long upright streaks of its fibres and folds
        "streaks": lambda: norm(warped(field_rng("streaks"), H, W, beta=1.6, lo=160, hi=14, amp=5.0, wl=260, stretch=(1.0, 6.0))),
        "smudges": lambda: smudges(field_rng("smudges"), H, W),
        "grain": lambda: blur(spectral(field_rng("grain"), H, W, beta=1.5, lo=12, hi=2.0), 0.6),
        "crumpled": lambda: 0.45 + 0.55 * smoothstep(-1.0, 1.0, warped(field_rng("crumpled"), H, W, beta=3.0, lo=500, hi=80, amp=9.0)),
        "vig": lambda: warped(field_rng("vig"), H, W, beta=3.0, lo=520, hi=40, amp=12.0),
        "burn": lambda: smoothstep(-0.2, 1.6, warped(field_rng("burn"), H, W, beta=2.5, lo=260, hi=14, amp=9.0, wl=300)),
        "band": lambda: spectral(field_rng("band"), H, W, beta=2.4, lo=300, hi=20),
        "tongue": lambda: smoothstep(0.6, 1.8, warped(field_rng("tongue"), H, W, beta=2.4, lo=260, hi=8, amp=4.0, wl=200)),
        # the colour's own slow wandering, independent of the lightness, over 60-200 px of the sheet
        "hue": lambda: norm(spectral(field_rng("hue"), H, W, beta=2.0, lo=200, hi=40)),
        "script": lambda: ghost_writing(field_rng("script"), field_random("script"), W, H),
        "drawing": lambda: line_drawings(field_random("drawing"), W, H),
        # the soft light and shade of the sheet's folds: drawn out up and down about sixfold, wavering
        # a little, and broken by a slow mask so each runs for a while and stops, never a line
        "folds": lambda: norm(warped(field_rng("folds"), H, W, beta=2.0, lo=220, hi=9, amp=4.0, wl=320, stretch=(1.0, 1.8))
                              * (0.12 + 0.88 * smoothstep(-0.4, 1.1, spectral(field_rng("folds-break"), H, W, beta=2.8, lo=520, hi=50)))),
    }
    for name, make in makers.items():
        if name in want:
            f[name] = make()
    if "rims" in want:
        rng = field_rng("rims")
        f["rl"], f["rr"] = noise1d(rng, H, beta=2.2, hi=10), noise1d(rng, H, beta=2.2, hi=10)
    if "creases" in want:
        f["crease_v"], f["crease_r"] = soft_creases(field_random("creases"), H, W)
    return f


def floor_ease(L, floor, tone=None):
    """Where words may stand (floor, 0 to 1) the luminance is kept over FLOOR without flattening:
    the paper's broad tone (a FLOOR_LOW blur) eases onto FLOOR + FLOOR_LIFT, and the detail riding on
    it keeps its light side whole while its dark side eases into the headroom left over that tone
    (a soft knee, tanh), so whatever would go under the floor keeps its shape and grain, only
    shallower: a mid-tone mark. With tone (W5's wandering front, at least floor everywhere) the broad
    tone's lift reaches as far as tone does, the detail eased only where floor holds."""
    low = blur(L, FLOOR_LOW)
    det = L - low
    f2 = FLOOR + FLOOR_LIFT
    low_f = f2 + FLOOR_KNEE * np.log1p(np.exp(np.clip((low - f2) / FLOOR_KNEE, -50, 50)))
    head = low_f - FLOOR
    det_f = np.where(det < 0, -head * np.tanh(-det / head), det)
    if tone is None:
        return L + floor * (low_f + det_f - L)
    return L + tone * (low_f - low) + floor * (det_f - det)


def sheet(f, runs, occ, W=SHEET_SIZE[0], H=SHEET_SIZE[1], front=False):
    """One layout's sheet: a small painted paper texture shown large: broad soft
    clouding, a mottle and blotches painted a cell or a few across (CELL) and stretched over the
    sheet, drawn out up and down (CELL_STRETCH), faint smudges and bleached patches, the soft broken
    light and shade of its folds and of its crumpled facets, broad and lighter in its middle and upper
    part; all of it ranked onto LEVELS, whose upper third gives the yellow-green highlights room, then
    a soft fine mottling all over, stronger in some places than others; a burnt band from the torn
    sides falling off over about VIG_REACH (further from the right, VIG_RIGHT), with burnt smudges in
    it, only where no word stands; shade under the top roll; the smudges a little deeper in the
    margins; its creases (soft_creases); long upright streaks, full in its margins and over the band
    above the bottom roll (STREAK_W); the writing and drawings from the back taking light from it, more
    where no word stands, so its darks are rows of script, creases and the sketch rather than round
    spots; the burnt rim, measured from the true torn sides, ending in the backdrop's own dark.
    Wherever this board's words may stand (occ) floor_ease keeps it over FLOOR without flattening it.
    Coloured by its broad lightness (SHEET_HUES keyed by the lightness blurred HUE_KEY, less steeply
    where words stand, HUE_ZONE), a saturated gold-ochre through the middle, richer as it darkens,
    olive to yellow-green over its lightest third, the colour also wandering a little of its own
    (HUE_FREE); its finest grain softened last (SHEET_SOFTEN). With front (W5's sheets) the broad
    tone's lift and the margins' extra marks ease off by wandering_front round the zone, out of the
    burnt band and the rolls' shade, so no straight edge of the floor shows. Returns the colours and
    where the floor holds."""
    left, right, top, bottom = runs
    yy, xx = np.mgrid[0:H, 0:W].astype(np.float64)
    v = yy / (H - 1)
    hard, floor = zone_maps(occ, W, H)
    beyond = safe_region(hard, W, H)

    # the value: the painted mottle and blotches, smudges and bleached patches, the folds' light and
    # shade, over a broad glow that is lightest in the upper middle and falls away toward the sides
    glow = np.exp(-(((xx / W - GLOW_C[0]) / GLOW_R[0]) ** 2 + ((yy / H - GLOW_C[1]) / GLOW_R[1]) ** 2))
    value = (BROAD_W * norm(f["broad"]) + CELL_W[0] * f["cells"] + CELL_W[1] * f["cells2"] + SMUDGE_W * blur(f["smudges"], SOFTEN)
             + FOLDS * blur(f["folds"], 1.2, 4.0) + CRINKLE * f["crumpled"] * norm(blur(f["shade"], 1.0)) + 0.02 * f["grain"]
             + GLOW_W * glow)
    L = np.interp(rank(blur(value, 1.6)), [p for p, _ in LEVELS], [q for _, q in LEVELS])
    # the fine mottling on top, all over: the paper's tooth, soft blotches a few px across, stronger in
    # some places than others (finepatch), never an even pixel grain
    L = L * (1 + FINE_W * f["finepatch"] * np.clip(f["fine"], -2.5, 2.5))

    d, inside = edge_distance(W, H, left, right, top, bottom)
    reach = VIG_REACH * (1 + 0.2 * f["vig"]) * (1 + (VIG_RIGHT - 1) * smoothstep(0.4 * W, 0.6 * W, xx))
    burn_in = np.exp(-(d / reach) ** 1.6) * smoothstep(0.0, VIG_CLEAR, beyond)
    L = L * (1 - np.clip(VIG_DEPTH * (1 + 0.12 * smoothstep(0.4 * W, 0.6 * W, xx)) * burn_in * (0.75 + 0.4 * f["burn"]), 0, 0.92))
    # shade under the top roll; under the bottom roll the paper turns away (none above it, so the
    # paper keeps its texture right down to the roll)
    band = (1 - smoothstep(0.0, 0.1, v)) * 0.5 + (1 - smoothstep(0.0, 0.05, 1 - v)) * 0.3
    L = L * (1 - band * (0.7 + 0.3 * smoothstep(-1, 1, f["band"])))

    # W5's front: how far the lift and the margins' holding back reach round the zone, never into the
    # burnt band or the rolls' shade; elsewhere both keep to the floor itself
    tone = None
    margin = floor
    if front:
        keep = (1 - np.clip(FRONT_BURN * burn_in, 0, 1)) * smoothstep(0.08, 0.14, v) * smoothstep(0.08, 0.14, 1 - v)
        tone = np.maximum(floor, wandering_front(hard, W, H) * keep)
        margin = tone

    # In the margins, where no word stands, the brown smudges go a little deeper.
    L = L * (1 - MARGIN_SMUDGE * (1 - margin) * np.clip(-blur(f["smudges"], SOFTEN), 0, 1.2))
    # The sheet's creases: narrow valleys with a lit ridge beside them, and a few thin crease lines.
    L = L * (1 - CREASE_W * f["crease_v"]) * (1 + 0.5 * CREASE_W * f["crease_r"])
    # The long upright streaks of its fibres and folds, light and dark: full in its margins (from the
    # torn sides to about 170 px in) and over the band above the bottom roll, a third as strong
    # elsewhere, never where words stand; every edge of that soft, so no band of them shows.
    sides = 1 - smoothstep(150.0, 300.0, d)
    low = smoothstep(0.74, 0.9, v)
    streak_w = STREAK_W * (1 - margin) * (0.55 + 0.45 * np.maximum(sides, low))
    L = L * (1 + streak_w * np.clip(f["streaks"], -2.5, 2.5))

    # the writing and the drawings on the back take light from the paper, more of it where the
    # floor does not hold
    script = f["script"] + (1 - margin) * (blur(f["script"], GHOST_SOFT) - f["script"])
    drawing = f["drawing"] + (1 - margin) * (blur(f["drawing"], GHOST_SOFT) - f["drawing"])
    a = (GHOST[0] + GHOST_MARGIN * (1 - margin)) * script + (GHOST[1] + GHOST_MARGIN * (1 - margin)) * drawing
    L = L * (1 - np.clip(a, 0, 0.66))

    # The burnt rim from the true torn edge: a wide toasting, a scorch whose front wavers and sends
    # tongues inward, a darker burnt-brown rim 10-20 px wide just inside the edge, and over the
    # last two or three pixels the backdrop's own dark, so the clip leaves neither a cut nor a
    # light rim and the edge reads torn and burnt, not faded.
    rl = np.maximum(38 + 4 * f["rl"], 30)[:, None]
    rr = np.maximum(37 + 4 * f["rr"], 30)[:, None]
    reach_r = np.where(xx < W / 2, rl, rr) * (1 + 0.25 * f["tongue"])
    rim_w = (9.0 + 2.0 * np.where(xx < W / 2, f["rl"][:, None], f["rr"][:, None])) * (1 + 0.12 * f["tongue"])
    L = toward(L, 0.07, 0.4 * np.exp(-(d / (1.6 * reach_r)) ** 2))
    L = toward(L, 0.014, 0.82 * np.exp(-(d / (0.36 * reach_r)) ** 1.5))
    L = toward(L, 0.024, 0.68 * (1 - smoothstep(0.55 * rim_w, rim_w, d)))
    L = toward(L, BACKDROP_L, np.exp(-(d / 2.4) ** 1.5))
    L = np.where(inside, L, BACKDROP_L)

    # wherever words may stand, keep over the floor without flattening
    L = floor_ease(L, floor, tone)

    ink = np.clip(f["script"] + 0.6 * f["drawing"], 0, 1)
    key = blur(L, HUE_KEY)
    # where words stand the colour follows the lightness less steeply (HUE_ZONE), round the zone's
    # upper tones, so its middle and darker tones lean toward the lights' olive rather than the lights
    # toward the darks' orange
    zone = floor > 0.99
    pivot = float(np.percentile(key[zone], 75)) if zone.any() else float(np.percentile(key, 75))
    key = key + margin * (HUE_ZONE - 1) * (key - pivot)
    rgb = set_luminance(hue_ramp(key, SHEET_HUES, dh=HUE_FREE * f["hue"] + INK_HUE[0] * ink, ds=0.008 * f["hue"] - INK_HUE[1] * ink), L)
    # its finest grain softened, as a small painted texture shown large has no pixel grain (the
    # floor is checked again on the saved file)
    rgb = np.dstack([soften(rgb[..., c], SHEET_SOFTEN) for c in range(3)])
    return rgb, floor


def check_sheet(path, zone):
    """The saved sheet keeps its floor where words may stand (JPEG and all)."""
    with Image.open(path) as encoded:
        L = luminance(np.asarray(encoded.convert("RGB"), dtype=np.float64))
    z = zone > 0.999
    lo = float(L[z].min())
    if lo < FLOOR - FLOOR_SLACK - 0.001:
        raise ValueError(f"{Path(path).name}: luminance {lo:.4f} under the floor where words stand")
    return {"min": round(lo, 4), "p1": round(float(np.percentile(L[z], 1)), 4), "p5": round(float(np.percentile(L[z], 5)), 4),
            "p50": round(float(np.percentile(L[z], 50)), 4), "p95": round(float(np.percentile(L[z], 95)), 4)}


# ----------------------------------------------------------------------------- the top roll and the bottom roll

LIP_STOPS = ((0.0, (20, 11, 5)), (0.1, (40, 25, 10)), (0.24, (76, 52, 24)), (0.4, (118, 89, 43)),
             (0.56, (152, 120, 59)), (0.72, (172, 142, 72)), (0.86, (182, 155, 80)), (1.0, (190, 165, 88)))
OLIVE_LIGHT = (172.0, 160.0, 88.0)   # the olive cast where a roll faces up into the light
LIP_TAPER = 150.0   # image px: the top roll's right end tapers to a rounded point over this much (its end slice)
LIP_APEX = 0.47
LIP_TAPER_L = 120.0  # image px: the left end tapers over this much as it curls down
LIP_APEX_L = 0.62   # its point a little lower, where the curl turns down
LIP_LIGHT = 0.82
LIP_FIBRE = 0.08    # how strongly its fibres streak it
LIP_CRINKLE = 0.18  # how strongly the soft light and shade of its small crumpled facets show (no crack drawn)
LIP_GLINT = 0.8


def teeth(r, W, n, depth, width, power=(1.0, 1.8)):
    """Ragged drips hanging from a line: the most of n tapering teeth (depths, half-widths in px;
    a power under 1 rounds a tooth's sides out, over 1 draws it to a point)."""
    xs = np.arange(W, dtype=np.float64)
    out = np.zeros(W)
    for _ in range(n):
        c, hw, k = r.uniform(0, W), r.uniform(*width), r.uniform(*power)
        out = np.maximum(out, r.uniform(*depth) * np.clip(1 - np.abs(xs - c) / hw, 0, 1) ** k)
    return out


def edge_rag(rng, n, amp):
    """A torn edge's offsets along n pixels: jagged at every scale, never a smooth cap."""
    return amp * (0.6 * np.abs(noise1d(rng, n, beta=1.5, hi=3)) + 0.4 * (noise1d(rng, n, beta=2.2, hi=10) + 1.2))


def folds_across(r, xx, yy, T, s, W, *, start, step, slant, reach, width):
    """Broad folds across a roll, each at its own slant, bend and reach and broken somewhere:
    returns how the light swells before each fold and falls behind it, and the fold lines."""
    shape = np.zeros_like(xx)
    crease = np.zeros_like(xx)
    x = r.uniform(*start)
    while x < W - 120:
        sl = r.choice([-1, 1]) * r.uniform(*slant)
        bend, rch = r.uniform(-14, 14), r.uniform(*reach)
        st, wd = r.uniform(0.55, 1.0), r.uniform(*width)
        gap_at, gap_w = r.uniform(0.2, 0.8), r.uniform(0.08, 0.2)
        dx = xx - (x + sl * (yy - T) + bend * np.sin(np.pi * s))
        along = smoothstep(rch, rch - 0.25, s) * (1 - 0.85 * np.exp(-((s - gap_at) / gap_w) ** 2))
        lit_side = np.exp(-((dx + r.uniform(12, 22)) / r.uniform(9, 15)) ** 2)
        shade_side = np.exp(-np.maximum(dx, 0) / r.uniform(24, 46)) * smoothstep(-2.5, 2.5, dx)
        shape += st * along * (0.2 * lit_side - 0.34 * shade_side)
        crease = np.maximum(crease, st * along * np.exp(-((dx - 3) / wd) ** 2))
        x += r.uniform(*step)
    return shape, crease


def fibres(rng, H, W, angle=0.0):
    """Fibre streaks along a roll: long, thin streaks of lighter and darker paper (about fourteen times
    as long as they are broad), turned by angle; unit variance."""
    return norm(spectral(rng, H, W, beta=1.3, lo=90, hi=1.3, stretch=(14.0, 1.0), angle=angle))


def soft_floor(x, lo, knee):
    """x kept over lo with a soft knee (softplus) of about knee: what would fall under it eases onto it."""
    return lo + knee * np.log1p(np.exp(np.clip((x - lo) / knee, -50, 50)))


def creases_along(r, xx, sf, span, W, *, n, length, depth, width, rows=(0.1, 0.98), kink=0.08):
    """A roll's crumple as creases running along it: n soft, narrow folds, each nearly level (its own
    small tilt, a few px over its length, and a slow waver), of its own length (log-uniform in length)
    and depth, faded at its ends and broken somewhere along it, with a lit ridge just above it (the
    light comes from above); a share of them (kink) short kinks slanting across the roll instead.
    sf is each pixel's place down the roll (0 at its top, 1 at its foot) and span the roll's depth in
    rows there. Returns the creases (0 to 1) and their ridges (0 to 1)."""
    h, w = xx.shape
    cre = np.zeros((h, w))
    rid = np.zeros((h, w))
    lo, hi = math.log(length[0]), math.log(length[1])
    for _ in range(n):
        c = r.uniform(-30.0, W + 30.0)
        diag = r.random() < kink
        ln = r.uniform(14.0, 34.0) if diag else math.exp(r.uniform(lo, hi))
        s0, dep, wd = r.uniform(*rows), r.uniform(*depth), r.uniform(*width)
        tilt = (r.choice([-1, 1]) * r.uniform(0.5, 1.1)) if diag else r.uniform(-0.035, 0.035)   # rows per px
        ph, wav = r.uniform(0, 6.3), r.uniform(0.6, 2.2)
        gap_at, gap_w = r.uniform(0.25, 0.75), r.uniform(0.05, 0.14) * (r.random() < 0.6)
        x0, x1 = int(max(0, c - ln / 2 - 4)), int(min(w, c + ln / 2 + 4))
        if x1 <= x0:
            continue
        X = xx[:, x0:x1]
        t = (X - (c - ln / 2)) / ln                                      # 0..1 along the crease
        line = s0 * span[:, x0:x1] + tilt * (X - c) + wav * np.sin(ph + 2 * math.pi * t * r.uniform(0.6, 1.6))
        d = sf[:, x0:x1] * span[:, x0:x1] - line                         # rows below the crease (negative above)
        ends = smoothstep(0.0, 0.18, t) * smoothstep(1.0, 0.82, t)
        if gap_w:
            ends = ends * (1 - 0.9 * np.exp(-((t - gap_at) / gap_w) ** 2))
        cre[:, x0:x1] = np.maximum(cre[:, x0:x1], dep * ends * np.exp(-(d / wd) ** 2))
        rid[:, x0:x1] = np.maximum(rid[:, x0:x1], 0.7 * dep * ends * np.exp(-((d + 1.7 * wd) / (1.3 * wd)) ** 2))
    return blur(cre, 0.8), blur(rid, 1.0)


def notch_folds(xx, yy, notches, reach, width, lean):
    """Dark folds running up into a roll from the notches between its tongues: where two tongues of
    the curl meet, the paper folds in. 0 to 1."""
    out = np.zeros_like(xx)
    for nx, ny in notches:
        up = np.clip((ny - yy) / reach, 0, 1)                   # 0 at the notch, 1 at reach above it
        dx = xx - (nx + lean * (ny - yy))
        out = np.maximum(out, np.exp(-(dx / (width * (1 + up))) ** 2) * (1 - up) ** 1.4 * smoothstep(ny + 16, ny - 2, yy))
    return out


def curl_edge(r, rng, W, base):
    """The lower edge of the top roll's curl, in rows per column: an irregular burnt edge, mostly
    shallow lobes of every size (40-320 px wide, 2-13 px deep) at uneven spacing, with a few
    narrow notches where the curl is torn or folds in, and torn rag along it. Returns the edge and
    the notches (column, top row)."""
    xs = np.arange(W, dtype=np.float64)
    E = base.copy()
    x = r.uniform(-60, 0)
    while x < W + 60:
        w = math.exp(r.uniform(math.log(40), math.log(280)))
        d = r.uniform(4, 18) * (0.5 + 0.5 * min(1.0, w / 180))
        c = x + w / 2
        t = (xs - c) / (w / 2)
        t = t + r.uniform(-0.4, 0.4) * (1 - np.clip(t * t, 0, 1))
        E += d * np.clip(1 - np.abs(t) ** r.uniform(1.6, 2.6), 0, 1) ** r.uniform(0.7, 1.1)
        x += w * r.uniform(0.75, 1.05)
    notches = []
    for _ in range(r.randint(2, 4)):
        c, hw, dep = r.uniform(120, W - 120), r.uniform(14, 30), r.uniform(8, 18)
        E -= dep * np.exp(-((xs - c) / hw) ** 2)
        notches.append((c, float(np.interp(c, xs, E))))
    E += (3.2 * noise1d(rng, W, beta=2.2, hi=22) + 1.6 * noise1d(rng, W, beta=1.4, hi=3)
          + 0.8 * np.abs(noise1d(rng, W, beta=1.0, hi=1.2)))
    return E, notches


def lip(rng, W=1500, H=150):
    """The top roll: the sheet's head curled over toward us, a flattened roll of the
    same paper, a little browner and darker than the sheet (LIP_LIGHT): a softly shaded tube, its
    broad lit golden face with its clean, slowly waving top edge turning under into shade at its foot,
    crossed by a few broad, shallow folds of its twist (one every 230-430 px), each its own depth and
    wavering along its way, a faint lit ridge beside it; streaked along its length with thin fibres
    (LIP_FIBRE) and softly crinkled, the light and shade of its small crumpled facets (LIP_CRINKLE),
    with no crack or crease drawn as a line, so its relief stays shallow. Its lower edge an irregular burnt curl (curl_edge): shallow lobes of every size
    at uneven spacing and a few torn notches where the paper folds in. The curl's underside goes dark
    brown as it turns under, and under its edge a burnt line of dark brown, never black, thickens,
    thins and breaks along the way, with a few broad soot tongues and drips hanging from it (never a
    comb of fine bristles); the two
    make a dark band about 20 px of the page deep, and below it a soft dark-brown shadow falls on the
    sheet, recovering over about 18 px, wholly gone by the image's last sixth (where the words may
    begin in a small window). Both ends are torn, bitten out of above and below and ragged, and burnt
    and charred in uneven dark patches, with no rim or outline, and both taper: the left over its first
    LIP_TAPER_L px to a point a little low (LIP_APEX_L) as it curls down and away, a soft burnt fold
    showing under it; the right to a
    point over its last LIP_TAPER px, its lower edge rising to meet its top, which droops a little, the
    burnt line under it running up to the tip. The sheet's sides draw in under the ends
    (sheet_outline's TUCK), so no corner of it shows. 1.5 px per CSS px; the 150 px end slices are
    drawn unstretched."""
    r = random.Random(SEED + 31)
    xs = np.arange(W, dtype=np.float64)
    top = 6.0 + 2.2 * noise1d(rng, W, beta=2.6, hi=60)
    noise1d(rng, W, beta=1.3, hi=4)   # drawn and set aside, so the rest of the roll keeps its draws
    for _ in range(7):
        c, w, dent = r.uniform(60, W - 60), r.uniform(14, 46), r.uniform(1.5, 4.5)
        top += dent * np.exp(-((xs - c) / w) ** 2)
    base = top + 58 * (1 + 0.15 * noise1d(field_rng("lip-thick"), W, beta=2.8, hi=200)) + 4.0 * noise1d(rng, W, beta=2.4, hi=110) + 11.0 * noise1d(rng, W, beta=3.0, hi=170)
    bot, notches = curl_edge(r, rng, W, base)
    # The left end drooping a little as it curls down and away (and tapering, below); the right end
    # tapering to a rounded point as the curl runs out: over its last
    # LIP_TAPER px its top edge droops and its lower edge rises, both toward a line LIP_APEX of the way
    # down the roll, meeting there in a rounded tip (the top's droop gentle and long, the lower edge's
    # rise steeper near the end).
    tl = np.clip(1 - (xs - 3) / 150, 0, 1)
    tr = np.clip(1 - (W - 3 - xs) / 150, 0, 1)
    top = top + 6.0 * tl ** 1.5
    bot = bot + 4.0 * tl ** 1.5
    bot = np.minimum(bot, H - 52)
    xt = np.clip((xs - (W - LIP_TAPER)) / (LIP_TAPER - 6.0), 0, 1)
    apex = top + LIP_APEX * (bot - top)
    top = apex - (apex - top) * np.clip(1 - xt ** 1.5, 0, 1) ** 0.8
    bot = apex + (bot - apex) * np.clip(1 - xt ** 2.4, 0, 1) ** 0.8
    # the left end tapers too as it curls down and away: its top falls and its lower edge rises toward
    # a point a little lower than the right one's, over a shorter run (LIP_TAPER_L)
    xl = np.clip(((LIP_TAPER_L + 6.0) - xs) / LIP_TAPER_L, 0, 1)
    apex_l = top + LIP_APEX_L * (bot - top)
    top = apex_l - (apex_l - top) * np.clip(1 - xl ** 1.6, 0, 1) ** 0.75
    bot = apex_l + (bot - apex_l) * np.clip(1 - xl ** 2.2, 0, 1) ** 0.8
    # torn: bites out of its upper and lower edges toward both ends (shallower along the right end's
    # taper, which keeps its point)
    rb = field_random("lip-end-tears-10")
    for edge, sign in ((top, 1.0), (bot, -1.0)):
        for right in (False, True):
            for _ in range(5):
                c = W - rb.uniform(10.0, LIP_TAPER + 20.0) if right else rb.uniform(4.0, 130.0)
                hw, dep = rb.uniform(3.5, 11.0), rb.uniform(2.0, 6.5) * (0.6 if right else 1.0)
                edge += sign * dep * np.clip(1 - np.abs(xs - c) / hw, 0, 1) ** rb.uniform(0.8, 1.6)

    yy, xx = np.mgrid[0:H, 0:W].astype(np.float64)
    T, B = top[None, :], bot[None, :]
    Ts, Bs = blur(top[None, :], 3.0), blur(bot[None, :], 4.0)
    s = np.clip((yy - Ts) / np.maximum(Bs - Ts, 1), 0, 1)
    rag_l = edge_rag(rng, H, 1.6)[:, None]
    rag_r = edge_rag(rng, H, 1.6)[:, None]

    # Both ends rounded and torn, as the roll's ends curl down and away: a broad curve bulging out,
    # a little lower than the roll's middle, its edge ragged at every scale, the right one a mirror
    # of the left, a little smaller.
    t_l, b_l = float(top[10]), float(bot[10])
    mid_l, half_l = 0.5 * (t_l + b_l) + 12.0, 0.5 * (b_l - t_l) + 10.0
    bulge = np.sqrt(np.clip(1 - ((yy - mid_l) / half_l) ** 2, 0, 1))
    rag_end = (6.0 * noise1d(field_rng("lip-end-rag"), H, beta=2.0, hi=2.5) + 2.6 * np.abs(noise1d(field_rng("lip-end-rag2"), H, beta=1.2, hi=1.2)))[:, None]
    cut_l = 6.0 + 0.5 * rag_end + 0.4 * rag_l + 8.0 * (1 - bulge)
    # the right end's rounded tip is drawn by its edges meeting; only a little rag on it
    rag_end_r = (3.0 * noise1d(field_rng("lip-end-rag-r"), H, beta=2.0, hi=2.5)
                 + 1.6 * np.abs(noise1d(field_rng("lip-end-rag-r2"), H, beta=1.2, hi=1.2)))[:, None]
    cut_r = W - 6.0 - rag_end_r - 0.3 * rag_r
    inside = (smoothstep(-1.4, 1.4, yy - T) * smoothstep(1.2, -1.2, yy - B) * (B > T + 0.5)
              * smoothstep(cut_l - 1.6, cut_l + 1.6, xx) * smoothstep(cut_r + 1.4, cut_r - 1.4, xx))
    end_t = np.maximum(tl, tr)[None, :]                     # 1 at the very ends, 0 from 150 px in
    from_end = np.minimum(xx - cut_l, cut_r - xx)           # how far in from the end's outline

    # Across the roll: the burnt rim at its very top, the broad lit face, then under into shade;
    # the curl's lowest part is its underside, a deeper brown.
    rows = Bs - Ts
    under = np.clip((yy - (Bs - 0.42 * np.minimum(rows, 60))) / np.maximum(0.42 * np.minimum(rows, 60), 1), 0, 1)
    prof = np.interp(s, [0, 0.05, 0.14, 0.27, 0.42, 0.56, 0.7, 0.84, 1.0], [0.5, 0.72, 0.88, 0.95, 0.9, 0.79, 0.65, 0.52, 0.41])
    prof = prof * (1 - 0.5 * under ** 1.2)
    shape, crease = folds_across(r, xx, yy, T, s, W, start=(130, 250), step=(160, 420), slant=(0.15, 0.85),
                                 reach=(0.5, 0.9), width=(8.0, 15.0))
    for _ in range(11):
        # soft hollows in the face, faint (a smooth tube, not a crumpled one)
        cx, cs = r.uniform(60, W - 60), r.uniform(0.15, 0.7)
        rx_, rs = r.uniform(16, 44), r.uniform(0.08, 0.2)
        shape -= 0.25 * r.uniform(0.06, 0.14) * np.exp(-(((xx - cx) / (2 * rx_)) ** 2 + ((s - cs) / (1.5 * rs)) ** 2))
    folds = notch_folds(xx, yy, notches, reach=40.0, width=8.0, lean=r.uniform(-0.25, 0.25))
    rt = field_random("lip-twist")
    rsoft = field_random("lip-twist-soft")
    twist = np.zeros((H, W))
    x0 = rt.uniform(50, 120)
    while x0 < W - 60:
        # a few broad folds: one every 230-430 px, each broad and shallow
        sl, wd, dep = math.tan(math.radians(rt.uniform(30, 42))), rt.uniform(4.0, 8.0), rt.uniform(0.7, 1.0)
        span = 2.5 * rt.uniform(90, 170)
        wd, dep = wd * 1.5 * rsoft.uniform(1.6, 2.2), dep * rsoft.uniform(0.5, 0.95)
        waver = 1 + 0.45 * np.sin(np.pi * s * rsoft.uniform(1.0, 2.5) + rsoft.uniform(0, 6.3))
        dx = xx - (x0 + sl * (yy - T))
        along = smoothstep(0.0, 0.25, s) * smoothstep(1.0, 0.78, s) * np.clip(waver, 0, 1.4)
        ramp_in = np.clip(-dx / span, 0, 1) * (dx < 0)       # the segment before the fold, 0 at the fold
        twist += dep * along * (np.exp(-(dx / wd) ** 2) - 0.45 * np.exp(-((dx + 2.0 * wd) / (1.3 * wd)) ** 2)
                                + 0.3 * (1 - ramp_in) * (ramp_in > 0) * smoothstep(0.0, 0.25, ramp_in))
        x0 += span
    twist = blur(twist, 2.0)
    fold_shade, fine = crumple(rng, r, H, W, big=(12, (50, 200), (24, 60), (0.04, 0.09), 0.5),
                               small=(60, (16, 60), (6, 16), (0.03, 0.07), 0.45), wrap=False, broad=0.0)
    mottle = warped(rng, H, W, beta=2.6, lo=220, hi=10, amp=6.0, wl=180)
    blot = blur(smoothstep(0.5, 1.6, warped(rng, H, W, beta=2.4, lo=220, hi=9, amp=6.0, wl=170)), 1.5)
    grain = blur(spectral(rng, H, W, beta=1.4, lo=10, hi=1.0), 0.5)
    # the curl's underside darkens as it turns under: a burnt brown band, wider here, narrower there
    rim_w = 10.0 + 13.0 * smoothstep(-0.8, 1.2, noise1d(rng, W, beta=2.2, hi=30))[None, :]
    lip_rim = np.exp(-(np.maximum(Bs - yy, 0) / rim_w) ** 1.3) * (yy <= Bs + 2)
    # A smooth tube: its shading carried by its profile and a few broad folds; the crumple, mottle
    # and blotches only a soft, faint undulation, no crack or crease drawn as a line.
    # its fibres: long thin streaks of lighter and darker paper running along it, a little aslant
    fib = blur(fibres(field_rng("lip-fibres-10"), H, W, angle=0.1), 0.5)
    light = (LIP_LIGHT * prof * (1 + 0.85 * shape + 0.06 * blur(mottle, 3.0) - 0.1 * blur(blot, 3.0) + LIP_CRINKLE * blur(fold_shade, 1.2)
                                 + LIP_FIBRE * fib * smoothstep(0.04, 0.2, s) - 0.35 * blur(folds, 3.0) - 0.82 * lip_rim - 0.62 * twist)
             - 0.03 * blur(crease, 3.0) * smoothstep(0.0, 0.12, s))
    del fine
    tone = 0.02 + 0.95 * light
    tone = np.clip(tone + LIP_GLINT * np.maximum(tone - 0.7, 0), 0, 1)
    rgb = ramp(tone, LIP_STOPS)
    olive = smoothstep(0.76, 0.9, tone) * smoothstep(-0.3, 1.1, warped(rng, H, W, beta=2.6, lo=300, hi=20, amp=6.0))
    rgb = mix(rgb, OLIVE_LIGHT, 0.4 * olive)

    # Burnt ends, soft and uneven, darkening over their last 150-300 px and darkest at the end
    # itself, the left one deeper where it folds under; the top edge a little scorched.
    scorch = smoothstep(0.7, 1.8, warped(rng, H, W, beta=2.4, lo=200, hi=6, amp=4.0, wl=160))
    left_end = (xx < W / 2)
    burn_end = (np.where(left_end, 0.78, 0.5) * end_t ** 1.8 * (0.6 + 0.4 * s)) * (0.85 + 0.3 * scorch)
    burn_rim = smoothstep(26.0, 2.0, from_end) * np.where(left_end, 0.9, 0.55) * (0.85 + 0.25 * scorch)
    burn_top = 0.55 * (1 - smoothstep(0, 3.0 + 6.0 * scorch, yy - T))
    # and charred: uneven dark patches over the last 40 px or so of both ends
    char = smoothstep(-0.2, 1.0, warped(field_rng("lip-end-char-10"), H, W, beta=2.4, lo=80, hi=5, amp=4.0, wl=60))
    near_end = np.exp(-(np.maximum(from_end, 0) / 42.0) ** 1.3)
    burn_char = near_end * (0.3 + 0.6 * char) * np.where(left_end, 1.0, 0.85)
    burnt = np.clip(np.maximum(np.maximum(np.maximum(burn_end, burn_rim), burn_top), burn_char), 0, 0.93)
    rgb = rgb * (1 - burnt[..., None]) + np.array([34.0, 19.0, 8.0]) * burnt[..., None]

    # Under the edge: a burnt line of dark brown that thickens, thins and breaks, V-shaped drips
    # hanging from it, then the soft shadow.
    below = np.maximum(yy - B, 0.0)          # from the torn edge itself, for the line
    below_s = np.maximum(yy - Bs, 0.0)       # from the smoothed edge, for the shadow's falloff
    weight = smoothstep(-1.3, 0.4, noise1d(rng, W, beta=2.0, hi=18)) * (0.6 + 0.4 * smoothstep(-1, 1, noise1d(rng, W, beta=1.4, hi=14)))
    band = ((4.0 + 12.0 * weight) * (0.85 + 0.3 * np.abs(noise1d(rng, W, beta=1.2, hi=9))) + teeth(r, W, 36, (2, 8), (5, 12), power=(0.7, 1.2)))[None, :]
    core = (1 - smoothstep(0.5 * band, band + 2.0, below)) * smoothstep(0.02, 0.25, weight)[None, :]
    drip = np.zeros((H, W))
    for _ in range(12):
        c, hw, dep = r.uniform(40, W - 40), r.uniform(5.0, 9.0), r.uniform(5.0, 10.0)
        k = int(c)
        reach_d = dep * np.clip(1 - np.abs(xs - c) / hw, 0, 1)[None, :]      # 0 at the sides, dep at the middle
        start = bot[k] + 0.6 * band[0, k]
        drip = np.maximum(drip, (1 - smoothstep(reach_d - 1.5, reach_d + 0.8, yy - start)) * (yy >= bot[k])
                          * np.clip(1 - np.abs(xs - c) / (hw + 1.0), 0, 1)[None, :] ** 0.6)
    depth_x = blur((26.0 + 8.0 * weight + 0.25 * np.clip(base + 12 - bot, 0, 30))[None, :], 6.0)
    smoke = warped(rng, H, W, beta=2.4, lo=120, hi=16, amp=4.0, wl=120)
    soot = ((0.78 + 0.18 * weight[None, :]) * np.exp(-(below_s / depth_x) ** 1.3) * (0.88 + 0.12 * np.tanh(smoke))
            * smoothstep(H - 24, H - 50, yy))
    # it runs a few px up under the curl's edge, so the two cover each other with no light seam
    soot = np.clip(np.maximum(np.maximum(soot, 0.95 * core), 0.97 * drip) * smoothstep(-5.0, -2.0, yy - B), 0, 1)
    ends = smoothstep(2.0, 26.0, xx) * smoothstep(W - 2.0, W - 30.0, xx)
    # At the left the roll folds under: a dark burnt fold shows under its end, a wedge about 30 px
    # deep at the end, thinning to nothing about 110 px in, its lower edge soft and a little torn.
    fx = np.clip((xx - 4.0) / 110.0, 0, 1)
    fold_d = 12.0 * (1 - fx) ** 1.5 + 2.0 * noise1d(rng, W, beta=1.6, hi=3)[None, :]
    fold = (1 - smoothstep(fold_d - 6.0, fold_d + 2.0, yy - B)) * (yy >= B - 3) * (xx < 118) * smoothstep(6.0, 26.0, xx)
    # (the right end tapers to its point instead, the burnt line under it running up to the tip)
    soot = np.maximum(blur(soot * ends, 1.2), 0.8 * blur(fold, 2.0))
    core = blur(np.maximum(core, drip) * ends, 0.8)
    tip = blur(drip, 0.6)
    soot_col = mix(mix((60.0, 38.0, 16.0), (24.0, 14.0, 6.0), smoothstep(0.25, 0.8, soot)), (13.0, 7.0, 3.0), core)
    soot_col = mix(soot_col, (8.0, 4.0, 2.0), 0.85 * tip)
    # the curl over its band and shadow, composited properly, so no paler row shows where they meet
    alpha = inside + soot * (1 - inside)
    col = (rgb * inside[..., None] + soot_col * (soot * (1 - inside))[..., None]) / np.maximum(alpha, 1e-6)[..., None]
    return np.dstack([np.clip(col, 0, 255), 255 * np.clip(alpha, 0, 1)])


ROLL_H = 184        # the bottom roll's image height
ROLL_SEAM = 60.0    # the row its top runs along on average; above it only the crevice's shade and the corner's lift
CORNER_AT = 228.0   # image px from the roll's right end: the dark wedge's apex, where the roll's face ends
                    # (about 85% of the sheet's width at the default size)
CORNER_LONG = 2.0   # the wedge's long side: how far left of the apex (in rows of the roll's depth) the roll's
                    # face ends at its foot, so its end slants down to the left, long and shallow
CORNER_STEEP = 0.42  # the wedge's short side: px to the right per row as it runs down from the apex, steep
CORNER_LIFT = 12.0  # rows the corner's lit flap rises over the seam toward the sheet's right side
ROLL_TAPER = 150.0  # image px: the bottom roll's left end tapers to a curled point over this much (inside its end slice)
ROLL_APEX = 0.6     # the point stands this far down the roll, its underside curling up to it
ROLL_TONES = ((0.0, (16, 10, 5)), (0.08, (28, 18, 8)), (0.16, (44, 30, 14)), (0.26, (66, 46, 22)), (0.38, (92, 66, 32)),
              (0.5, (114, 83, 40)), (0.62, (133, 99, 48)), (0.74, (152, 116, 57)), (0.86, (168, 133, 66)), (1.0, (188, 156, 82)))
CREVICE = 0.07      # how dark the crevice's shade on the paper just above the seam is at its deepest (alpha of a deep brown)
ROLL_LAYER = 0.66   # the outer turn's torn edge lies this far down the roll, the turn beneath it below
ROLL_FACE = ((0.0, 0.11, 0.22, 0.33, 0.43, 0.54, 0.65, 0.76, 0.87, 1.0), (0.8, 0.82, 0.76, 0.62, 0.52, 0.45, 0.39, 0.33, 0.28, 0.25))
ROLL_UNDER = ((0.0, 0.14, 0.32, 0.5, 0.68, 0.84, 1.0), (0.08, 0.09, 0.14, 0.2, 0.19, 0.13, 0.06))
ROLL_SWELL = (0.26, 0.16)   # how much its broad lumps (85-250 px of the page apart, at uneven spacing) and its smaller
                             # ones (20-55 px) swell into the light and fall into shade
ROLL_CREASE = 0.42  # how dark its creases running along it are, and how much light their ridges catch
ROLL_RIDGE = 0.16
ROLL_BLOTCH = 0.16  # how dark the burnt blotches over the lower part of its face go
ROLL_FIBRE = 0.06   # how strongly its fibres streak it
ROLL_BURN = 0.88    # how dark the outer turn's torn edge is burnt


def roll(rng, W=1500, H=ROLL_H):
    """The bottom roll: the sheet's foot rolled up toward us into a flattened,
    crumpled lip, lit from above: a lit crest over its upper quarter about as light as the paper
    above it, then a long, even fall through a mid golden-brown into shade (ROLL_FACE); crumpled by creases running along it (creases_along: broken, overlapping and of uneven
    length, each with a lit ridge above it, an occasional short kink across it) and broad lumps
    swelling along it at uneven spacing, larger and smaller (ROLL_SWELL), with burnt blotches over its
    lower middle (ROLL_BLOTCH), streaked along its length with thin fibres (ROLL_FIBRE); no twist
    across it and no crack drawn, and together they never punch a dark hole in it. The outer turn's
    torn edge lies across it about two thirds of the way down (ROLL_LAYER), wandering in broad waves
    with a few shallow teeth, burnt into a dark band (ROLL_BURN); the turn under it in shade
    (ROLL_UNDER), its burnt underside nearly black, with a faint lit lip just above its torn, burnt
    foot. Its top rises and falls where the lip bulges, and here and there the sheet's
    lower edge hangs a few px over it (spans of 30-120 px) with a soft shade under it; the sheet
    falls into a broad, broken, faint crevice shade just above it, and no line is drawn. Its left end
    tapers to a point, torn (bites out of its edges, a ragged cut) and charred in uneven patches.
    CORNER_AT from its right end the sheet's lower right corner turns up off it, lopsided: the roll's face ends there on a long, shallow slant running down to the left
    (CORNER_LONG), and under it a dark wedge opens, the roll's shadowed inside, mottled, facing left
    and down, its right side rising steeply to the apex (CORNER_STEEP); to its right the corner
    itself, a pale, lit golden flap of the same mottled paper, its top feathered into the sheet above
    it so it has no edge of its own, shaded softly where it folds in toward the wedge (no lit outline)
    and burnt toward the sheet's torn side as the sheet is, its right side and foot torn. About 1.5 px
    per CSS px at the default size."""
    r = random.Random(SEED + 47)
    xs = np.arange(W, dtype=np.float64)
    yy, xx = np.mgrid[0:H, 0:W].astype(np.float64)

    # The top, lumpy where the lip bulges; where the sheet's lower edge hangs over it (spans of 30-120
    # px, 4-8 px deep, flat along their middle and a little torn) it lies lower. The foot, the outer
    # turn's torn edge.
    top = ROLL_SEAM + 2.2 * noise1d(rng, W, beta=2.6, hi=80) + 0.9 * noise1d(rng, W, beta=1.8, hi=14)
    for _ in range(12):
        c, w, h = r.uniform(40, W - 200), r.uniform(18, 60), r.uniform(1.5, 4.5)
        top -= h * np.exp(-((xs - c) / w) ** 2)
    ro = field_random("roll-overhang")
    ov = np.zeros(W)
    x0 = ro.uniform(30, 140)
    while x0 < W - CORNER_AT - 60:
        span, dep = ro.uniform(30, 120), ro.uniform(4.0, 8.0)
        t = (xs - x0) / span
        ov = np.maximum(ov, dep * np.sin(np.pi * np.clip(t, 0, 1)) ** 0.45 * ((t > 0) & (t < 1)))
        x0 += span + ro.uniform(20, 120)
    ov = blur(ov[None, :], 1.5)[0]
    ov = ov + 0.8 * np.abs(noise1d(field_rng("roll-overhang-rag"), W, beta=1.4, hi=3)) * smoothstep(0.5, 2.0, ov)
    top = top + ov
    foot = (H - 22.0 + 2.0 * noise1d(rng, W, beta=2.6, hi=90) + 1.2 * noise1d(rng, W, beta=1.6, hi=8)
            + 1.8 * np.abs(noise1d(rng, W, beta=1.0, hi=1.5)))

    xl = np.clip(1 - (xs - 5.0) / (ROLL_TAPER - 5.0), 0, 1)
    apex = top + ROLL_APEX * (foot - top)
    top = apex - (apex - top) * np.clip(1 - xl ** 2.2, 0, 1) ** 0.8
    foot = apex + (foot - apex) * np.clip(1 - xl ** 1.4, 0, 1) ** 0.8
    # torn: bites out of its upper and lower edges over its tapered end, and a ragged cut at its tip
    re = field_random("roll-end-tears-10")
    bites_t, bites_f = np.zeros(W), np.zeros(W)
    for bites in (bites_t, bites_f):
        for _ in range(6):
            c, hw, dep = re.uniform(6.0, ROLL_TAPER + 30.0), re.uniform(3.5, 12.0), re.uniform(2.0, 7.5)
            np.maximum(bites, dep * np.clip(1 - np.abs(xs - c) / hw, 0, 1) ** re.uniform(0.8, 1.6), out=bites)
    endw = smoothstep(ROLL_TAPER + 50.0, ROLL_TAPER - 10.0, xs)
    top = top + bites_t * endw
    foot = foot - bites_f * endw
    rag0 = (3.0 * noise1d(field_rng("roll-end-rag"), H, beta=2.0, hi=2.5)
            + 1.8 * np.abs(noise1d(field_rng("roll-end-rag2"), H, beta=1.2, hi=1.2)))[:, None]
    cut0 = 6.0 + rag0

    # The corner. Its apex stands on the seam CORNER_AT from the end; the roll's face ends on a slant
    # running down to the left from it, the corner's flap begins on a slant running down to the right
    # (bowing out a little), and the dark wedge lies between them. The flap rises toward the end.
    xa = W - CORNER_AT
    seam_a = float(np.interp(xa, xs, top))
    down = np.clip(yy - seam_a, 0, None)
    rag_f = (1.6 * noise1d(field_rng("roll-corner-rag"), H, beta=1.8, hi=4)
             + 0.8 * np.abs(noise1d(field_rng("roll-corner-rag2"), H, beta=1.0, hi=1.2)))[:, None]
    span_d = max(float(np.interp(xa, xs, foot)) - seam_a, 1.0)
    qd = np.clip(down / span_d, 0, 1)
    x_face = xa - 3.0 - CORNER_LONG * span_d * (0.55 * qd + 0.45 * qd ** 0.6) - rag_f
    x_flap = xa + 3.0 + CORNER_STEEP * down + 7.0 * np.sin(np.pi * qd) + 0.6 * rag_f
    # the flap rises over the seam soon after the apex, as the sheet's corner turns up
    lift = CORNER_LIFT * smoothstep(xa - 6.0, xa + 70.0, xs) * (0.75 + 0.25 * smoothstep(xa, W - 10.0, xs))
    Tc = top - lift
    rag_e = (2.0 * noise1d(field_rng("roll-curl-rag"), H, beta=1.6, hi=3)
             + 1.0 * np.abs(noise1d(field_rng("roll-curl-rag2"), H, beta=1.0, hi=1.2)))[:, None]
    tq, fq = float(Tc[-16]), float(foot[-16])
    qe = np.clip((yy - tq) / (fq - tq), 0, 1)
    x_end = W - 8.0 - 12.0 * (1 - np.sin(np.minimum(qe * 1.4, 1.0) * np.pi / 2) ** 0.5) - rag_e   # its torn right side

    T, F = Tc[None, :], foot[None, :]
    Ts, Fs = blur(Tc[None, :], 2.0), blur(foot[None, :], 2.5)
    # over the flap the top edge feathers into the paper over about ten rows: the flap is the sheet's
    # own corner turning up, with no edge of its own against the sheet
    feather = 1.3 + 13.0 * smoothstep(xa + 10.0, xa + 70.0, xs)[None, :]
    body = (smoothstep(-1.3, feather, yy - T) * smoothstep(1.3, -1.3, yy - F) * smoothstep(cut0 - 1.4, cut0 + 1.4, xx)
            * smoothstep(x_end + 1.3, x_end - 1.3, xx))
    on_face = smoothstep(2.4, -2.4, xx - x_face)          # the roll itself, left of the slant
    on_flap = smoothstep(-2.4, 2.4, xx - x_flap)          # the corner's flap, right of its slant
    in_wedge = (1 - on_face) * (1 - on_flap)

    # Across the lip: the outer turn (a narrow lit crest, then a long fall into a mid golden-brown),
    # its torn edge burnt into a dark band with tongues of soot reaching up into it, the turn beneath
    # in shade with a faint lit lip above the dark foot
    top_s = blur(top[None, :], 2.0)[0]
    layer_base = top_s + ROLL_LAYER * (Fs[0] - top_s)
    layer = (layer_base + 6.0 * noise1d(field_rng("roll-layer-12"), W, beta=2.6, hi=45)
             + 1.4 * noise1d(field_rng("roll-layer-fine-12"), W, beta=2.0, hi=8)
             - teeth(field_random("roll-layer-teeth-12"), W, 24, (2.0, 7.0), (4.0, 12.0), power=(1.0, 1.6)))
    layer = np.clip(layer, top_s + 0.44 * (Fs[0] - top_s), Fs[0] - np.minimum(16.0, 0.36 * (Fs[0] - top_s)))
    Lr = layer[None, :]
    wander = 0.05 * noise1d(rng, W, beta=2.4, hi=60)[None, :]
    s = np.clip((yy - Ts) / np.maximum(Fs - Ts, 1), 0, 1)                                       # 0 at the top, 1 at the foot
    sf = np.clip((yy - Ts) / np.maximum(Lr - Ts, 1) + wander * smoothstep(0.2, 0.6, s), 0, 1)   # down the outer turn
    qn = np.clip((yy - Lr) / np.maximum(Fs - Lr, 1), 0, 1)                                       # down the turn beneath
    prof_face = np.interp(sf, ROLL_FACE[0], ROLL_FACE[1])
    prof_under = np.interp(qn, ROLL_UNDER[0], ROLL_UNDER[1])
    on_layer = smoothstep(3.0, -3.0, yy - Lr)
    lumps = warped(rng, H, W, beta=3.0, lo=260, hi=26, amp=8.0, wl=200, stretch=(1.0, 0.7))
    mottle = warped(rng, H, W, beta=2.5, lo=90, hi=6, amp=4.0, wl=90)
    blot = blur(smoothstep(0.6, 1.7, warped(rng, H, W, beta=2.4, lo=140, hi=8, amp=5.0, wl=140)), 1.2)
    span = np.maximum(Lr - Ts, 1.0)
    cre, rid = creases_along(field_random("roll-creases-12"), xx, sf, span, W, n=110, length=(24.0, 240.0), depth=(0.35, 1.0),
                             width=(1.8, 4.2), rows=(0.1, 0.98), kink=0.16)
    swell = norm(spectral(field_rng("roll-swell-12"), H, W, beta=2.6, lo=150, hi=50, stretch=(1.7, 1.0)))
    swell2 = norm(spectral(field_rng("roll-swell2-12"), H, W, beta=2.2, lo=40, hi=12, stretch=(1.4, 1.0)))
    blotch = blur(smoothstep(0.3, 1.5, warped(field_rng("roll-blotch-12"), H, W, beta=2.4, lo=120, hi=10, amp=6.0, wl=120)), 1.5)
    along = smoothstep(0.0, 0.12, sf) * (1 - 0.9 * smoothstep(0.5, 0.85, sf))
    # its fibres: long thin streaks of lighter and darker paper running along it, a little aslant
    fib = blur(fibres(field_rng("roll-fibres-10"), H, W, angle=-0.12), 0.5)
    # (its swell, creases and blotches together never take more than about half its light: no hole)
    face = prof_face * soft_floor(1 + ROLL_SWELL[0] * swell * (1.0 - 0.65 * sf) + ROLL_SWELL[1] * swell2 * (1.0 - 0.6 * sf)
                                  - ROLL_CREASE * along * cre + ROLL_RIDGE * along * rid + ROLL_FIBRE * fib + 0.03 * blur(mottle, 3.0)
                                  - ROLL_BLOTCH * blotch * smoothstep(0.18, 0.38, sf) * smoothstep(0.7, 0.5, sf), 0.5, 0.1)
    span_u = np.maximum(Fs - Lr, 1.0)
    cre_u, rid_u = creases_along(field_random("roll-creases-under-12"), xx, qn, span_u, W, n=40, length=(30.0, 220.0),
                                 depth=(0.3, 0.9), width=(1.2, 2.6), rows=(0.1, 0.9), kink=0.05)
    under = prof_under * (1 + 0.5 * ROLL_SWELL[0] * swell - 0.25 * cre_u + 0.12 * rid_u + 1.4 * ROLL_FIBRE * fib + 0.2 * lumps
                          + 0.2 * blur(mottle, 3.0) - 0.15 * blur(blot, 2.5))
    # the outer turn's torn edge burnt: a dark band along it, thickening and thinning, with narrow
    # tongues of soot reaching up into the face (teeth), and a deep shade under it on the turn beneath
    lay_w = (6.5 + 2.5 * smoothstep(-1.0, 1.0, noise1d(rng, W, beta=2.4, hi=40))
             + teeth(r, W, 10, (2.0, 5.0), (5.0, 12.0), power=(1.0, 1.6)))[None, :]
    lay_burn = blur((1 - smoothstep(0.45 * lay_w, lay_w + 1.5, Lr - yy)) * (yy <= Lr + 1), 1.1)
    face = face * (1 - ROLL_BURN * lay_burn)
    under = under * (1 - 0.55 * np.exp(-np.maximum(yy - Lr, 0) / 5.0))
    roll_light = face * on_layer + under * (1 - on_layer)
    # the face's slanted end turns away into the wedge, darker over its last few px
    roll_light = roll_light * (1 - 0.45 * smoothstep(7.0, 0.0, x_face - xx))

    # the wedge: the roll's shadowed inside, dark and mottled (luma about 40-60), deepest up under the
    # corner and along the flap's fold, a little lighter toward its open foot
    qw = np.clip(down / span_d, 0, 1)
    wedge = (0.2 + 0.08 * qw) * (1 + 0.3 * blur(mottle, 1.5) + 0.25 * lumps - 0.2 * blot)
    wedge = wedge * (1 - 0.35 * smoothstep(9.0, 0.0, x_flap - xx))
    # the flap: the corner of the same mottled paper, lit, darker toward its foot, folding softly in
    # toward the wedge along its slanted side (no lit outline), crossed by a few soft creases
    rc = field_random("roll-curl")
    creases = np.zeros((H, W))
    for _ in range(4):
        x0c, sl = rc.uniform(xa + 30, W - 30), math.tan(math.radians(rc.uniform(28, 50)))
        wd, dep = rc.uniform(2.5, 5.0), rc.uniform(0.35, 0.8)
        dxc = xx - (x0c + sl * (yy - seam_a))
        creases = np.maximum(creases, dep * np.exp(-(dxc / wd) ** 2))
    creases = blur(creases, 1.5) * on_flap
    qf = np.clip((yy - T) / np.maximum(F - T, 1), 0, 1)
    # lit in its middle, darker where it folds in toward the wedge, and burnt toward the sheet's torn
    # side as the sheet above it is, so it runs on from the paper with no edge of its own
    flap = ((0.82 - 0.22 * qf ** 1.3) * (1 + 0.1 * lumps + 0.08 * blur(mottle, 1.5) - 0.14 * blot - 0.15 * creases)
            * (1 - 0.42 * smoothstep(14.0, 0.0, xx - x_flap)) * (1 - 0.5 * smoothstep(W - 190.0, W - 8.0, xx) ** 1.3))
    light = roll_light * on_face + wedge * in_wedge + flap * on_flap
    # the foot torn and burnt dark along its edge
    edge_w = (2.5 + 2.5 * np.abs(noise1d(rng, W, beta=1.4, hi=5)) + teeth(r, W, 60, (1, 4), (3, 9)))[None, :]
    light = light * (1 - 0.8 * (1 - smoothstep(0.3 * edge_w, edge_w + 1.5, F - yy)) * (yy <= F + 1))
    # the top edge rounds away from the light a little, softly; the flap's lifted edge a little burnt
    light = light * (1 - 0.08 * np.exp(-np.maximum(yy - T, 0) / 6.0) * (1 - on_flap))
    # under the sheet's overhanging edge a soft shade on the face
    light = light * (1 - 0.3 * smoothstep(0.5, 4.0, ov)[None, :] * np.exp(-np.maximum(yy - T, 0) / 5.0))
    # the ends burnt: the left toward its blunt end, the right along its torn side
    # its tapered left end scorched: darkening toward the tip in uneven charred patches, a charred
    # rim along its torn edges there
    char = smoothstep(-0.3, 1.0, warped(field_rng("roll-end-char-10"), H, W, beta=2.4, lo=80, hi=5, amp=4.0, wl=60))
    endfall = np.exp(-(np.maximum(xx - cut0, 0) / 46.0) ** 1.3)
    light = light * (1 - 0.5 * endfall - 0.4 * endfall * char)
    charred = (1 - smoothstep(1.0, 5.0, np.minimum(yy - T, F - yy))) * np.exp(-(np.maximum(xx - cut0, 0) / 28.0) ** 1.4) * (0.4 + 0.6 * char)
    light = light * (1 - 0.55 * charred)
    light = light * (1 - 0.6 * (1 - smoothstep(0.5, 4.5, x_end - xx)))

    tone = np.clip(blur(light, 0.8), 0, 1)
    rgb = ramp(tone, ROLL_TONES)
    olive = smoothstep(0.84, 0.97, tone) * smoothstep(-0.2, 1.2, warped(rng, H, W, beta=2.6, lo=260, hi=14, amp=6.0))
    rgb = mix(rgb, OLIVE_LIGHT, 0.1 * olive)

    # Shades on what lies round the roll, each soft with no edge of its own: the crevice on the paper
    # just above the seam (broad, broken along its length, faint), and a little under the foot.
    broken = (0.3 + 0.7 * smoothstep(-0.7, 0.6, noise1d(rng, W, beta=2.0, hi=16)))[None, :]
    above = (CREVICE * broken * np.exp(-(np.maximum(Ts - yy - 1.0, 0) / 6.0) ** 1.3) * smoothstep(T + 1.5, T - 2.5, yy)
             * smoothstep(2, 40, xx) * smoothstep(xa + 20, xa - 20, xx))
    below = 0.6 * np.exp(-np.maximum(yy - F, 0) / 2.6) * (yy > F) * smoothstep(cut0 + 2, cut0 + 30, xx) * smoothstep(x_end, x_end - 20, xx)
    shade = np.clip(np.maximum(above, below), 0, 1)
    alpha = blur(body, 0.6)
    shade = blur(shade, 1.2) * (1 - alpha)
    out_a = alpha + shade
    shade_col = np.array([34.0, 22.0, 9.0])
    col = (rgb * alpha[..., None] + shade_col * shade[..., None]) / np.maximum(out_a, 1e-6)[..., None]
    # Straight colours: where the roll's own opacity fades at its edge, the colour stays its own
    # rather than taking the shade's dark, so no dark line runs along its top.
    col = np.where((alpha > 0.02)[..., None], rgb * (alpha / np.maximum(out_a, 1e-6))[..., None]
                   + shade_col * (shade / np.maximum(out_a, 1e-6))[..., None], col)
    return np.dstack([np.clip(col, 0, 255), 255 * np.clip(out_a, 0, 1)])


# ----------------------------------------------------------------------------- marble


MAROON_RANKED = ((0.0, (22, 1, 0)), (0.06, (30, 2, 0)), (0.18, (41, 4, 1)), (0.35, (51, 5, 1)), (0.5, (56, 6, 1)),
                 (0.65, (61, 8, 2)), (0.8, (67, 10, 2)), (0.92, (73, 13, 3)), (1.0, (80, 16, 4)))
WEAR_RUST = ((86.0, 28.0, 12.0), (95.0, 32.0, 14.0))   # the worn patches' rust-red, at their edges and in their middles:
WEAR_SHARE = 0.36
FLECK = (80.0, 42.0, 20.0)   # the flecks' mid-tone tan-brown, where the lettering is rubbed thin and the paper shows
                             # through a little: about L .034, as light as a tenth of a word may be on the floor
FLECK_JITTER = 6.0           # levels either way, fleck by fleck
FLECK_SHARE = 0.19           # the share of the tile they fleck: small grains 2-4 px across, gathered on patches of 5-8
WEAR_SIZE = (44.0, 6.0)   # tile px: the patches' largest and smallest features (shown at 420/504 of that)
MARBLE_TILE = 504   # source px of the lettering's tile, shown 420 px wide: no two letters share a streak


def marble(rng, size=MARBLE_TILE):
    """Seamless maroon marble for the parchment lettering: a mottled deep red body, laid by rank
    (MAROON_RANKED), with darker specks and faint streaks through it, and over about WEAR_SHARE of
    it worn patches: large soft patches (WEAR_SIZE), gathered a little along the streaks
    and drawn out a little with them, of a lighter rust-red (WEAR_RUST), a little paler in their
    middles; and pitted all through with small mid-tone tan-brown flecks (FLECK, over about FLECK_SHARE
    of it, gathered on small patches and more of them in the wear), where the paper shows through. The page gives every letter a soft, translucent rim and a
    soft edge."""
    s = size
    k = 0.7
    yy, xx = np.mgrid[0:s, 0:s].astype(np.float64) / s
    turb = spectral(rng, s, s, beta=2.2, hi=3 * k)
    body = spectral(rng, s, s, beta=2.4, hi=5 * k)
    veins = np.sin(2 * np.pi * (8 * xx + 14 * yy) + 2.4 * turb)
    veins2 = np.sin(2 * np.pi * (-11 * xx + 6 * yy) + 2.0 * spectral(rng, s, s, beta=2.2, hi=3 * k))
    vein = blur(np.maximum(smoothstep(0.5, 1.0, veins), 0.75 * smoothstep(0.7, 1.0, veins2)), 0.8 * k, wrap=True)
    speck = smoothstep(1.1, 2.0, spectral(rng, s, s, beta=1.8, hi=1.5 * k))
    field = 0.45 * body + 1.0 * vein - 0.2 * speck + 0.04 * spectral(rng, s, s, beta=0.4, hi=1.0 * k)
    rgb = ramp(rank(field), MAROON_RANKED)
    # the wear: large soft patches, the strongest WEAR_SHARE of a field gathered a little along the
    # streaks, of a lighter rust-red (WEAR_RUST), a little paler in their middles
    wr = field_rng("marble-wear")
    patch = (norm(spectral(wr, s, s, beta=2.0, lo=WEAR_SIZE[0], hi=WEAR_SIZE[1], stretch=(1.0, 1.5), angle=math.atan2(14, 8)))
             + 0.35 * vein + 0.25 * norm(spectral(wr, s, s, beta=2.6, lo=140, hi=24)))
    cut = float(np.quantile(patch, 1 - WEAR_SHARE))
    worn = smoothstep(cut - 0.3, cut + 0.4, patch)
    middle = smoothstep(cut + 0.2, cut + 1.2, patch)
    wear = np.asarray(WEAR_RUST[0]) * (1 - middle[..., None]) + np.asarray(WEAR_RUST[1]) * middle[..., None]
    rgb = rgb * (1 - 0.94 * worn[..., None]) + wear * (0.94 * worn[..., None])
    # and pitted all through with small mid-tone flecks where the lettering is rubbed thin: grains 2-4
    # px of the tile across (fine noise), gathered on patches of 5-8 px (coarser noise) and more of
    # them where the wear is lighter, over about FLECK_SHARE of the tile, each a tan-brown a few levels
    # either way of FLECK, with a soft edge of a px or two; all periodic, so the tile stays seamless
    fr = field_rng("marble-flecks-12")
    fine = norm(blur(fr.random((s, s)), 0.8, wrap=True))
    coarse = norm(blur(fr.random((s, s)), 2.0, wrap=True))
    lightness = norm(blur(rgb @ np.array([0.2126, 0.7152, 0.0722]), 3.7, wrap=True))
    score = 0.55 * fine + 0.6 * coarse + 0.45 * lightness
    cut = float(np.quantile(score, 1 - FLECK_SHARE))
    flecks = np.clip((score - cut) / 0.25, 0, 1)
    colour = np.clip(np.asarray(FLECK) + fr.normal(0.0, FLECK_JITTER, (s, s))[..., None], 0, 255)
    rgb = rgb * (1 - flecks[..., None]) + colour * flecks[..., None]
    return np.clip(rgb, 0, 255)


def save(name, arr, *, quality, output_dir, lossless=False):
    pixels = np.round(np.clip(arr, 0, 255)).astype(np.uint8)
    path = Path(output_dir) / name
    if name.endswith(".jpg"):
        Image.fromarray(pixels).save(path, "JPEG", quality=quality, subsampling=0, optimize=True, progressive=True)
    else:
        options = dict(quality=quality, method=6)
        if pixels.shape[2] == 4:
            options["alpha_quality"] = 90
        if lossless:
            options = dict(lossless=True, method=6)
        Image.fromarray(pixels).save(path, "WEBP", **options)
    encoded = path.read_bytes()
    return {"file": name, "size": [int(pixels.shape[1]), int(pixels.shape[0])],
            "bytes": len(encoded), "sha256": hashlib.sha256(encoded).hexdigest(),
            "pixelsSha256": hashlib.sha256(pixels.tobytes()).hexdigest()}


def save_sheet(name, rgb, zone, quality, output_dir):
    """Lift compression undershoot so the decoded JPEG keeps the text's luminance floor."""
    src = rgb.copy()
    where = zone > 0.999
    target = FLOOR - FLOOR_SLACK
    for _ in range(6):
        entry = save(name, src, quality=quality, output_dir=output_dir)
        with Image.open(Path(output_dir) / name) as encoded:
            L = luminance(np.asarray(encoded.convert("RGB"), dtype=np.float64))
        low = where & (L < target)
        if not low.any():
            break
        deficit = np.zeros(L.shape)
        deficit[low] = target - L[low]
        lift = deficit.copy()
        for dy in range(-3, 4):
            for dx in range(-3, 4):
                lift = np.maximum(lift, np.roll(np.roll(deficit, dy, 0), dx, 1))
        lift = np.clip(1.5 * lift + 0.002 * (lift > 0), 0, 0.04)
        cur = luminance(src)
        src = np.clip(src * (((cur + lift) / np.maximum(cur, 1e-6)) ** (1 / 2.2))[..., None], 0, 255)
    return entry


SHEETS = {"sheet-w1.jpg": "w1", "sheet-w1-small.jpg": "w1_small", "sheet-w5.jpg": "w5", "sheet-w5-small.jpg": "w5_small",
          "sheet-w2.jpg": "w2", "sheet-w2-small.jpg": "w2_small", "sheet-w2-none.jpg": "w2_none",
          "sheet-w2-none-small.jpg": "w2_none_small", "sheet-w2-refused.jpg": "w2_refused",
          "sheet-w2-refused-small.jpg": "w2_refused_small", "sheet-w2-details.jpg": "w2_details",
          "sheet-w2-details-small.jpg": "w2_details_small"}
ART_FILES = tuple(SHEETS) + ("lip.webp", "roll.webp", "marble.webp")


def selected_names(names):
    """Use the fixed inventory so CLI names cannot become arbitrary output paths."""
    if not names:
        return ART_FILES
    aliases = {name: name for name in ART_FILES}
    aliases.update({Path(name).stem: name for name in ART_FILES})
    selected = set()
    for name in names:
        if name not in aliases:
            raise ValueError(f"unknown image: {name}")
        selected.add(aliases[name])
    return tuple(name for name in ART_FILES if name in selected)


def decode_zones(document):
    """Expand each row's alternating clear/occupied runs, starting with clear cells."""
    if (not isinstance(document, dict) or document.get("schema") != 1
            or document.get("grid") != [ZONE_GRID_WIDTH, ZONE_GRID_HEIGHT]
            or not isinstance(document.get("groups"), dict)):
        raise ValueError(f"zones: expected schema 1 and a {ZONE_GRID_WIDTH} by {ZONE_GRID_HEIGHT} grid")
    groups = document["groups"]
    if set(groups) != set(SHEETS.values()):
        raise ValueError("zones: groups must match the twelve sheets")
    decoded = {}
    for name, rows in groups.items():
        if not isinstance(rows, list) or len(rows) != ZONE_GRID_HEIGHT:
            raise ValueError(f"zones {name}: expected {ZONE_GRID_HEIGHT} rows")
        expanded = []
        for index, runs in enumerate(rows):
            if (not isinstance(runs, list) or not runs
                    or any(type(run) is not int or run < 0 for run in runs)
                    or sum(runs) != ZONE_GRID_WIDTH):
                raise ValueError(f"zones {name} row {index}: runs must sum to {ZONE_GRID_WIDTH}")
            row = []
            for run_index, count in enumerate(runs):
                row.extend([run_index % 2] * count)
            expanded.append(row)
        decoded[name] = expanded
    return decoded


def outline_css(polygon):
    """Keep the clipping rule free of layout declarations; the veil a dialog lays over the sheet
    takes the same outline, so it never dims anything beyond the paper."""
    return f".gdl-sheet, .gdl-veil {{ clip-path: polygon({polygon}); }}\n"


def write_outline(path, polygon):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", encoding="utf-8", newline="\n") as output:
        output.write(outline_css(polygon))


def paint(names, output_dir, zones_path=None):
    """Paint only named images into an explicit directory and return their manifest."""
    names = selected_names(names)
    missing = load_requirements()
    if missing:
        raise RuntimeError("painting requires " + ", ".join(missing))
    output_dir = Path(output_dir)
    output_dir.mkdir(parents=True, exist_ok=True)
    # Stable stream positions keep each image independent of which others are requested.
    streams = [np.random.default_rng(x) for x in np.random.SeedSequence(SEED).spawn(9)]
    outline, left, right, top, bottom = sheet_outline()
    occupancy = {}
    if any(name in SHEETS for name in names):
        path = Path(zones_path) if zones_path is not None else ZONES
        occupancy = decode_zones(json.loads(path.read_text(encoding="utf-8")))
    fields = {}
    floors = {}

    def sheet_job(name):
        def job():
            if "f" not in fields:
                fields["f"] = paper_fields()
            rgb, floors[name] = sheet(fields["f"], (left, right, top, bottom), occupancy[SHEETS[name]],
                                      front=SHEETS[name] in FRONT_SHEETS)
            return rgb, 90
        return job

    jobs = {name: sheet_job(name) for name in SHEETS}
    jobs.update({
        "lip.webp": lambda: (lip(streams[3]), 86),
        "roll.webp": lambda: (roll(streams[4]), 86),
        "marble.webp": lambda: (marble(streams[5]), 90),
    })
    entries = []
    stats = {}
    for name in names:
        arr, quality = jobs[name]()
        if name in SHEETS:
            entry = save_sheet(name, arr, floors[name], quality, output_dir)
            stats[f"{name}: luminance where words stand"] = check_sheet(output_dir / name, floors[name])
        else:
            entry = save(name, arr, quality=quality, output_dir=output_dir)
        entries.append(entry)
        print(f"{name}: {entry['size'][0]}x{entry['size'][1]}, {entry['bytes']} bytes", flush=True)
    return {"schema": 1, "seed": SEED, "floor": FLOOR,
            "libraries": {"python": platform.python_version(), "numpy": np.__version__, "Pillow": PIL.__version__},
            "clipPolygon": ", ".join(f"{fmt(x)}% {fmt(y)}%" for x, y in outline),
            "files": entries, "stats": stats}


def paint_one(name, output_dir, zones_path=None):
    return paint([name], output_dir, zones_path)["files"][0]


def manifest_entries(document, label):
    """Reject missing and repeated names before indexing the manifest."""
    if not isinstance(document, dict) or not isinstance(document.get("files"), list):
        raise ValueError(f"{label}: missing files list")
    entries = {}
    for entry in document["files"]:
        if not isinstance(entry, dict) or not isinstance(entry.get("file"), str):
            raise ValueError(f"{label}: invalid file entry")
        name = entry["file"]
        if name in entries:
            raise ValueError(f"{label}: duplicate {name}")
        entries[name] = entry
    return entries


def compare_manifest(expected, actual, names):
    """Report every changed field, including pre-encoding pixels and encoded bytes."""
    previous = manifest_entries(expected, "manifest")
    painted = manifest_entries(actual, "painted")
    differences = []
    for name in sorted(set(ART_FILES) - set(previous)):
        differences.append(f"manifest: missing {name}")
    for name in sorted(set(previous) - set(ART_FILES)):
        differences.append(f"manifest: unexpected {name}")
    for name in sorted(set(names) - set(painted)):
        differences.append(f"painted: missing {name}")
    for name in sorted(set(painted) - set(names)):
        differences.append(f"painted: unexpected {name}")
    for key in ("schema", "seed", "floor", "libraries", "clipPolygon"):
        if expected.get(key) != actual.get(key):
            differences.append(f"manifest {key}: expected {expected.get(key)!r}, painted {actual.get(key)!r}")
    fields = {"file", "size", "bytes", "sha256", "pixelsSha256"}
    for name in names:
        if name not in previous or name not in painted:
            continue
        for key in sorted(fields | set(previous[name]) | set(painted[name])):
            if key not in previous[name] or key not in painted[name] or previous[name][key] != painted[name][key]:
                differences.append(f"{name} {key}: expected {previous[name].get(key)!r}, painted {painted[name].get(key)!r}")
    previous_stats = expected.get("stats")
    actual_stats = actual.get("stats")
    if not isinstance(previous_stats, dict) or not isinstance(actual_stats, dict):
        differences.append("manifest stats: expected luminance checks")
    else:
        wanted_stats = {f"{name}: luminance where words stand" for name in SHEETS}
        for key in sorted(wanted_stats - set(previous_stats)):
            differences.append(f"manifest stats: missing {key}")
        for key in sorted(set(previous_stats) - wanted_stats):
            differences.append(f"manifest stats: unexpected {key}")
        for name in names:
            if name in SHEETS:
                key = f"{name}: luminance where words stand"
                if previous_stats.get(key) != actual_stats.get(key):
                    differences.append(f"{key}: expected {previous_stats.get(key)!r}, painted {actual_stats.get(key)!r}")
    return differences


def merge_manifest(previous, painted):
    """A partial repaint preserves unrelated image entries and luminance checks."""
    existing = manifest_entries(previous, "manifest")
    if set(existing) != set(ART_FILES):
        raise ValueError("manifest: partial painting requires the complete fifteen-image inventory")
    existing.update(manifest_entries(painted, "painted"))
    stats = previous.get("stats")
    if not isinstance(stats, dict):
        raise ValueError("manifest: missing luminance checks")
    merged = dict(painted)
    merged["files"] = [existing[name] for name in ART_FILES]
    merged["stats"] = dict(stats, **painted["stats"])
    return merged


def write_manifest(path, manifest):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", encoding="utf-8", newline="\n") as output:
        output.write(json.dumps(manifest, indent=2) + "\n")


def main(argv=None):
    parser = argparse.ArgumentParser(description="Paint or check the launcher's original parchment art.")
    parser.add_argument("--only", action="append", nargs="+", metavar="NAME", help="paint only these image names")
    parser.add_argument("--check", action="store_true", help="compare temporary output with the recorded manifest")
    try:
        args = parser.parse_args(argv)
        names = selected_names([name for group in (args.only or []) for name in group])
    except SystemExit as error:
        return 0 if error.code == 0 else 3
    except ValueError as error:
        parser.print_usage(sys.stderr)
        print(error, file=sys.stderr)
        return 3
    missing = load_requirements()
    if missing:
        print("Painting requires " + ", ".join(missing)
              + "; recorded with Python 3.13.1, numpy 2.5.4 and Pillow 13.0.0.", file=sys.stderr)
        return 2
    try:
        if args.check:
            expected = json.loads(MANIFEST.read_text(encoding="utf-8"))
            with tempfile.TemporaryDirectory(prefix="gdl-launcher-art-") as temporary:
                folder = Path(temporary)
                painted = paint(names, folder)
                write_outline(folder / "outline.css", painted["clipPolygon"])
                differences = compare_manifest(expected, painted, names)
            print("libraries: " + json.dumps(painted["libraries"], sort_keys=True))
            for difference in differences:
                print(difference)
            if differences:
                return 1
            print(f"All {len(names)} requested images match the manifest.")
            return 0
        previous = json.loads(MANIFEST.read_text(encoding="utf-8")) if args.only else None
        if previous is not None:
            # Validate before painting any file, so an incomplete inventory stays untouched.
            merge_manifest(previous, {"files": [], "stats": {}})
        painted = paint(names, OUT)
        manifest = merge_manifest(previous, painted) if previous is not None else painted
        write_manifest(MANIFEST, manifest)
        write_outline(OUTLINE, manifest["clipPolygon"])
        print("libraries: " + json.dumps(manifest["libraries"], sort_keys=True))
        return 0
    except (OSError, ValueError, RuntimeError) as error:
        print(f"art: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
