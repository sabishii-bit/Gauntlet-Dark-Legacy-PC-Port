/** Gives each word a repeatable, evenly worn part of the embedded marble tile. */

/** CSS repeats the tile at the established lettering scale. */
const TILE = 420;
/** Sample the original pixels without introducing resampling or rounding. */
const NATIVE_TILE = 504;
/** Eight deterministic regions balance even wear with bounded scoring work. */
const TRIES = 8;
/** A missing image must not hold the hidden window indefinitely. */
const MARBLE_WAIT = 1_000;
/** Luma above this mark is the tile's visible wear. */
const LIGHT_THRESHOLD = 40;
/** A region much brighter than the tile receives an extra penalty. */
const LIGHT_TOLERANCE = 3;
/** The sampled box approximates a word's width in the lettering face. */
const WORD_WIDTH = .55;
/** The sampled height follows the letters rather than the line box. */
const WORD_HEIGHT = .75;
/** Unspecified item roles use the menu's design size. */
const DEFAULT_SIZE = 34;
/** Repeated renders reuse scores without retaining every translated word. */
const CACHE_LIMIT = 256;
/** The reflected IEEE polynomial keeps seeds compatible across platforms. */
const CRC_POLYNOMIAL = 0xedb88320;
const ORIGIN = Object.freeze({ x: 0, y: 0 });

// Seeds stay fixed when wording changes, keeping the established words' wear.
const APPROVED_SEEDS = Object.freeze({
  "page.w1.title.top": "w1 Gauntlet",
  "page.w1.title.bottom": "w1 Dark Legacy",
  "page.w1.install": "Install",
  "page.w1.installed": "I already have it installed",
  "page.w2.title": "w2 Install title",
  "page.w2.install": "Install",
  "page.w2.step1": "step Your disc image",
  "page.w2.step2": "step Where to install",
  "page.w2.disc.chooseAnother": "Choose another...",
  "page.w2.folder.change": "Change...",
  "page.w2.refusal": "run-in Can&#39;t install here.",
  "page.w5.yourGame": "w5 Your game",
  "page.w5.update.seeNew": "See what's new",
  "page.w5.older.open": "Open the installed launcher",
  "page.w5.openFolder": "Open the game folder",
  "page.w5.openSaves": "Open the saves folder",
  "action.openInstalledLauncher": "Open the installed launcher",
  "action.useDefaultFolder": "Use the default folder",
  "action.play": "Play",
  "common.play": "Play",
  "common.details": "Details",
  "common.note": "run-in Note.",
});

let tile = null;
let loading = null;
const places = new Map();

/** Returns the unsigned CRC-32 of UTF-8 bytes, independent of the host platform. */
export function crc32(value) {
  let crc = 0xffffffff;
  for (const byte of new TextEncoder().encode(value)) {
    crc ^= byte;
    for (let bit = 0; bit < 8; bit += 1) crc = (crc >>> 1) ^ ((crc & 1) ? CRC_POLYNOMIAL : 0);
  }
  return (crc ^ 0xffffffff) >>> 0;
}

function lightAt90(values) {
  values.sort();
  const index = (values.length - 1) * .9;
  const lower = Math.floor(index);
  return values[lower] + (values[Math.ceil(index)] - values[lower]) * (index - lower);
}

function readTile(image) {
  if (image.naturalWidth !== NATIVE_TILE || image.naturalHeight !== NATIVE_TILE) {
    throw new Error("The marble tile has unexpected dimensions");
  }
  const canvas = document.createElement("canvas");
  canvas.width = NATIVE_TILE;
  canvas.height = NATIVE_TILE;
  const context = canvas.getContext("2d", { willReadFrequently: true });
  if (!context) throw new Error("The marble tile cannot be read");
  context.drawImage(image, 0, 0);
  const pixels = context.getImageData(0, 0, NATIVE_TILE, NATIVE_TILE).data;
  const luma = new Float64Array(NATIVE_TILE * NATIVE_TILE);
  let light = 0;
  for (let i = 0; i < luma.length; i += 1) {
    const offset = i * 4;
    luma[i] = .2126 * pixels[offset] + .7152 * pixels[offset + 1] + .0722 * pixels[offset + 2];
    if (luma[i] > LIGHT_THRESHOLD) light += 1;
  }
  const share = light / luma.length;
  const percentile = lightAt90(luma.slice());
  if (!share || !percentile) throw new Error("The marble tile has no light wear");
  return { luma, share, percentile };
}

/** Reads the same-origin tile once; a deadline or read failure keeps every word at its origin. */
export function ready(timeoutMs = MARBLE_WAIT) {
  if (loading) return loading;
  loading = new Promise(resolve => {
    const image = new Image();
    let settled = false;
    let timer;
    const finish = (value, error) => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      image.onload = null;
      image.onerror = null;
      tile = value;
      if (error) console.warn("Marble placement is unavailable; words use the tile's origin.", error);
      resolve();
    };
    image.onload = () => {
      try { finish(readTile(image)); }
      catch (error) { finish(null, error); }
    };
    image.onerror = () => finish(null, new Error("The marble tile could not be loaded"));
    timer = setTimeout(() => finish(null, new Error("The marble tile did not load before its deadline")), timeoutMs);
    image.src = new URL("../art/marble.webp", import.meta.url).href;
  });
  return loading;
}

function wear(x, y, width, height) {
  const left = Math.trunc(x);
  const top = Math.trunc(y);
  // Truncate the far edge separately: the fractional origin changes the box.
  const right = Math.trunc(x + width);
  const bottom = Math.trunc(y + height);
  const values = new Float64Array((right - left) * (bottom - top));
  let light = 0;
  let index = 0;
  for (let row = top; row < bottom; row += 1) {
    for (let column = left; column < right; column += 1) {
      const value = tile.luma[(row % NATIVE_TILE) * NATIVE_TILE + column % NATIVE_TILE];
      values[index++] = value;
      if (value > LIGHT_THRESHOLD) light += 1;
    }
  }
  return { share: light / values.length, percentile: lightAt90(values) };
}

/** Selects the least uneven of eight seeded regions, returning positive tile coordinates. */
export function place(key, text, size = DEFAULT_SIZE) {
  if (!tile) return ORIGIN;
  if (!Number.isFinite(size) || size < 1) throw new Error("A marble word needs a positive pixel size");
  const seed = Object.hasOwn(APPROVED_SEEDS, key) ? APPROVED_SEEDS[key] : key;
  const length = Math.max(1, Array.from(text).length);
  const cacheKey = JSON.stringify([seed, length, size]);
  if (places.has(cacheKey)) return places.get(cacheKey);
  const scale = NATIVE_TILE / TILE;
  const width = Math.max(1, WORD_WIDTH * size * length) * scale;
  const height = WORD_HEIGHT * size * scale;
  let best = ORIGIN;
  let bestCost = Infinity;
  for (let attempt = 0; attempt < TRIES; attempt += 1) {
    const hash = crc32(attempt ? `${seed}#${attempt}` : seed);
    const x = hash % TILE;
    const y = Math.floor(hash / TILE) % TILE;
    const sample = wear(x * scale, y * scale, width, height);
    const cost = Math.abs(sample.share - tile.share) / tile.share
      + Math.abs(sample.percentile - tile.percentile) / tile.percentile
      + (sample.percentile > tile.percentile + LIGHT_TOLERANCE ? 1 : 0);
    if (cost < bestCost) {
      bestCost = cost;
      best = Object.freeze({ x, y });
    }
  }
  if (places.size >= CACHE_LIMIT) places.delete(places.keys().next().value);
  places.set(cacheKey, best);
  return best;
}
