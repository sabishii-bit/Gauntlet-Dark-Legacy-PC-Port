/** Formats the session's numbers and times without deciding their wording. */

/** The locale shared by the wording table and the launcher's numeric forms. */
const LANGUAGE = "en-GB";
/** File Explorer labels powers of this divisor with the ordinary size units. */
const WINDOWS_SIZE_BASE = 1024;
/** Other platforms use decimal size units. */
const DECIMAL_SIZE_BASE = 1000;
/** Sizes keep enough precision to compare space without making lines jump. */
const SIZE_SIGNIFICANT_DIGITS = 3;
/** The unit keys, ordered by their power of the platform's divisor. */
const SIZE_KEYS = ["unit.bytes", "unit.kb", "unit.mb", "unit.gb", "unit.tb"];
/** A duration changes units at a whole minute or hour. */
const SECONDS_PER_MINUTE = 60;
const SECONDS_PER_HOUR = SECONDS_PER_MINUTE * 60;
/** The opening of a shortened name remains recognisable. */
const MIDDLE_HEAD = 24;
/** The ASCII omission mark is covered by the shipped lettering. */
const OMISSION = "...";
/** The current file line stays short enough to read beside progress. */
export const MAX_ITEM_CHARS = 56;
/** Progress shares are presented as whole percentages. */
const PERCENT_SCALE = 100;
const numbers = new Intl.NumberFormat(LANGUAGE);
const sizes = new Intl.NumberFormat(LANGUAGE, { maximumSignificantDigits: SIZE_SIGNIFICANT_DIGITS });
const dates = new Intl.DateTimeFormat(LANGUAGE, { day: "numeric", month: "long", year: "numeric" });
const times = new Intl.DateTimeFormat(LANGUAGE, { hour: "2-digit", minute: "2-digit", hourCycle: "h23" });
const lists = new Intl.ListFormat(LANGUAGE, { type: "conjunction" });

function finite(value) {
  if (typeof value !== "number" || !Number.isFinite(value)) {
    throw new TypeError("A displayed number must be finite");
  }
  return value;
}

/** Gives a size's formatted number and wording key, keeping the numeric plural argument. */
export function bytes(value, platform = null) {
  const base = platform === "windows-x64" ? WINDOWS_SIZE_BASE : DECIMAL_SIZE_BASE;
  let n = finite(value);
  if (n < 0) throw new RangeError("A byte count cannot be negative");
  let unit = 0;
  while (n >= base && unit < SIZE_KEYS.length - 1) {
    n /= base;
    unit += 1;
  }
  return { number: sizes.format(n), key: SIZE_KEYS[unit], n };
}

/** Sets a count in the wording table's locale. */
export function count(value) {
  return numbers.format(finite(value));
}

/** Gives a local calendar date as day, month name and year. */
export function date(value) {
  return dates.format(new Date(value));
}

/** Gives the local hour and minute, both with two digits. */
export function clock(value) {
  return times.format(new Date(value));
}

/** Gives the duration's wording and a count rounded up to its displayed unit. */
export function duration(seconds) {
  const value = Math.max(0, finite(seconds));
  if (value < SECONDS_PER_MINUTE) return { key: "time.seconds", n: Math.ceil(value) };
  if (value < SECONDS_PER_HOUR) {
    return { key: "time.minutes", n: Math.ceil(value / SECONDS_PER_MINUTE) };
  }
  return { key: "time.hours", n: Math.ceil(value / SECONDS_PER_HOUR) };
}

/** Joins names as a conjunction in the wording table's language. */
export function list(items) {
  return lists.format(items);
}

/** Shortens a name's middle by code point, retaining both its opening and ending. */
export function middle(text, max = MAX_ITEM_CHARS) {
  if (!Number.isInteger(max) || max <= OMISSION.length) {
    throw new RangeError("A shortened name needs room for both ends");
  }
  const characters = Array.from(text);
  if (characters.length <= max) return text;
  const head = Math.min(MIDDLE_HEAD, max - OMISSION.length - 1);
  const tail = max - head - OMISSION.length;
  return characters.slice(0, head).join("") + OMISSION + characters.slice(-tail).join("");
}

/** Gives a bounded whole percentage without dividing an unknown total. */
export function percent(done, total) {
  if (finite(total) <= 0) return 0;
  return Math.floor(Math.max(0, Math.min(1, finite(done) / total)) * PERCENT_SCALE);
}
