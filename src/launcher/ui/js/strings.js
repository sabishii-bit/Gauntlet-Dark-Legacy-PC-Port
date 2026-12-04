/** Loads the local wording table and records unresolved and displayed keys. */

/** The language whose plural categories match the shipped wording. */
const LANGUAGE = "en-GB";
/** The categories an Intl plural rule can select. */
const PLURAL_CATEGORIES = new Set(["zero", "one", "two", "few", "many", "other"]);
const plurals = new Intl.PluralRules(LANGUAGE);
const missing = new Set();
const used = new Set();
let words = Object.freeze({});

/** The loaded table's language, direction and wording-approval metadata. */
export let meta = Object.freeze({
  language: LANGUAGE, name: "", direction: "ltr", draft: true, held: Object.freeze([]),
});

function object(value) {
  return value !== null && typeof value === "object" && !Array.isArray(value);
}

function tableIsValid(value) {
  if (!object(value) || !object(value.meta) || !object(value.strings)) return false;
  if (Object.keys(value).some(key => key !== "meta" && key !== "strings")) return false;
  const info = value.meta;
  if (info.language !== LANGUAGE || typeof info.name !== "string"
      || !["ltr", "rtl"].includes(info.direction) || typeof info.draft !== "boolean"
      || !Array.isArray(info.held) || info.held.some(key => typeof key !== "string")) return false;
  const entries = Object.entries(value.strings);
  if (entries.length === 0) return false;
  for (const [key, word] of entries) {
    if (!key.includes(".") || key.split(".").some(part => part.length === 0)) return false;
    if (typeof word === "string") continue;
    if (!object(word) || !Object.hasOwn(word, "other")) return false;
    if (Object.entries(word).some(([category, text]) => !PLURAL_CATEGORIES.has(category)
        || typeof text !== "string" || !text.includes("{n}"))) return false;
  }
  return info.held.every(key => Object.hasOwn(value.strings, key));
}

/** Loads only a JSON wording response, leaving the last good table intact on refusal. */
export async function load(fetcher = fetch) {
  const response = await fetcher("strings/en.json");
  const mime = response.headers.get("Content-Type")?.split(";")[0].trim().toLowerCase();
  if (!response.ok || mime !== "application/json") {
    throw new TypeError("The wording response is not application/json");
  }
  const value = await response.json();
  if (!tableIsValid(value)) throw new TypeError("The wording table has an invalid shape");
  for (const word of Object.values(value.strings)) {
    if (object(word)) Object.freeze(word);
  }
  words = Object.freeze(value.strings);
  meta = Object.freeze({ ...value.meta, held: Object.freeze([...value.meta.held]) });
  resetMissing();
  resetUsed();
  return meta;
}

/** Whether a key is present, without marking it as displayed or unresolved. */
export function has(key) {
  return Object.hasOwn(words, key);
}

/** Selects the first available wording; an exhausted fallback records its missing keys. */
export function pick(...keys) {
  for (const key of keys) {
    if (has(key)) {
      used.add(key);
      return words[key];
    }
  }
  for (const key of keys) missing.add(key);
  return null;
}

/** Selects a plural's form using its n argument, which may be a typed DOM argument. */
export function resolve(value, args = {}) {
  if (typeof value === "string") return value;
  if (value === null || value === undefined) return "";
  const n = object(args.n) ? args.n.value : args.n;
  if (typeof n !== "number" || !Number.isFinite(n)) {
    throw new TypeError("A plural wording needs a finite n argument");
  }
  return value[plurals.select(n)] ?? value.other;
}

/** Names every unresolved wording lookup since the last reset. */
export function missingKeys() {
  return [...missing].sort();
}

/** Starts a fresh missing-word check without altering the loaded table. */
export function resetMissing() {
  missing.clear();
}

/** Names the keys actually selected during the current render. */
export function usedKeys() {
  return [...used].sort();
}

/** Starts a new render's record of words, including held wording. */
export function resetUsed() {
  used.clear();
}
