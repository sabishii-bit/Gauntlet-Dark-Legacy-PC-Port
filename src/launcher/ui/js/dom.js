/** Builds wording as text and typed values without parsing it as markup. */

import * as strings from "./strings.js";
import * as format from "./format.js";

/** SVG marks use the browser's SVG element namespace. */
const SVG_NAMESPACE = "http://www.w3.org/2000/svg";
/** Numeric punctuation stays with its digits; a sentence's final point does not. */
const FIGURES = /\d+(?:[.,]\d+)*/g;
/** A number and the following unit word stay on the same line. */
const UNIT_WORD = /^ ([A-Za-z]+)\b/;
/** Wording placeholders are deliberately smaller than a template language. */
const PLACEHOLDER = /\{([A-Za-z_][A-Za-z_0-9]*)\}/g;
/** These attributes could turn a generic element into navigation or executable content. */
const ACTIVE_ATTRIBUTES = new Set(["style", "href", "target", "src", "srcdoc", "action", "formaction"]);
/** These element kinds have effects beyond displaying a locally built page. */
const ACTIVE_ELEMENTS = new Set(["script", "style", "iframe", "object", "embed", "link", "base", "meta"]);

function textNode(text) {
  const holder = document.createElement("span");
  holder.textContent = text;
  return holder.firstChild;
}

function append(parent, children) {
  for (const child of Array.isArray(children) ? children : [children]) {
    if (child === null || child === undefined || child === false) continue;
    const node = child instanceof Node ? child : textNode(String(child));
    if (node) parent.append(node);
  }
}

function attributesOn(element, attributes) {
  for (const [name, value] of Object.entries(attributes)) {
    const lower = name.toLowerCase();
    if (lower.startsWith("on") || ACTIVE_ATTRIBUTES.has(lower)) {
      throw new TypeError("An element attribute cannot execute content or navigate");
    }
    if (value !== null && value !== undefined && value !== false) {
      element.setAttribute(name, value === true ? "" : String(value));
    }
  }
}

/** Creates a local HTML element with inert attributes and text or node children. */
export function el(tag, attributes = {}, children = []) {
  if (ACTIVE_ELEMENTS.has(tag.toLowerCase())) throw new TypeError("An active element is refused");
  const element = document.createElement(tag);
  attributesOn(element, attributes);
  append(element, children);
  return element;
}

/** Creates an SVG mark with inert attributes and text or node children. */
export function svg(tag, attributes = {}, children = []) {
  if (ACTIVE_ELEMENTS.has(tag.toLowerCase()) || tag.toLowerCase() === "foreignobject") {
    throw new TypeError("An active SVG element is refused");
  }
  const element = document.createElementNS(SVG_NAMESPACE, tag);
  attributesOn(element, attributes);
  append(element, children);
  return element;
}

function appendText(parent, text) {
  let at = 0;
  for (const match of text.matchAll(FIGURES)) {
    if (match.index < at) continue;
    append(parent, text.slice(at, match.index));
    const number = el("span", { class: "gdl-figs" }, match[0]);
    at = match.index + match[0].length;
    const unit = text.slice(at).match(UNIT_WORD);
    if (unit) {
      parent.append(el("span", { class: "gdl-keep" }, [number, unit[0]]));
      at += unit[0].length;
    } else {
      parent.append(number);
    }
  }
  append(parent, text.slice(at));
}

/** Replaces text, setting complete numeric runs in the figures' face. */
export function setText(parent, text) {
  parent.replaceChildren();
  appendText(parent, String(text));
  return parent;
}

/** Preserves every path character, with a line-break opportunity after each separator. */
export function pathSpan(text) {
  const parent = el("span", { class: "gdl-path" });
  const parts = String(text).match(/[^\\/]*[\\/]|[^\\/]+$/g) ?? [];
  for (const part of parts) {
    parent.append(setText(el("span"), part));
    if (/[\\/]$/.test(part)) parent.append(el("wbr"));
  }
  return parent;
}

function argument(type, value, options = {}) {
  return Object.freeze({ type, value, ...options });
}

/** Typed wording arguments keep paths, sizes and named values in their proper lettering. */
export const A = Object.freeze({
  /** A byte count, with the platform's size units. */
  bytes: (value, platform = null) => argument("bytes", value, { platform }),
  /** A path whose characters and copyable text must stay intact. */
  path: value => argument("path", value),
  /** A version, whose numeric runs use the figures' face. */
  version: value => argument("version", value),
  /** A count, also suitable for a plural's n argument. */
  count: value => argument("count", value),
  /** A calendar date from the session. */
  date: value => argument("date", value),
  /** A local clock time from the session. */
  clock: value => argument("clock", value),
  /** A machine value whose readable name comes from the wording table. */
  value: (kind, value) => argument("value", value, { kind }),
  /** Plain text with no markup interpretation. */
  text: value => argument("text", value),
  /** A list of names joined using the current language's conjunction. */
  list: value => argument("list", Object.freeze([...value])),
});

function appendArgument(parent, input) {
  const arg = input && typeof input === "object" && Object.hasOwn(input, "type")
    ? input : A.text(input ?? "");
  switch (arg.type) {
    case "bytes": {
      const size = format.bytes(arg.value, arg.platform);
      const wording = strings.resolve(strings.pick(size.key), { n: size.n });
      const keep = el("span", { class: "gdl-keep" });
      appendWording(keep, wording, { n: A.text(size.number) });
      parent.append(keep);
      break;
    }
    case "path": parent.append(pathSpan(arg.value)); break;
    case "count": appendText(parent, format.count(arg.value)); break;
    case "date": appendText(parent, format.date(arg.value)); break;
    case "clock": appendText(parent, format.clock(arg.value)); break;
    case "list": appendText(parent, format.list(arg.value)); break;
    case "value": {
      const wording = strings.resolve(strings.pick(`value.${arg.kind}.${arg.value}`));
      appendText(parent, wording);
      break;
    }
    case "version":
    case "text": appendText(parent, String(arg.value)); break;
    default: throw new TypeError("An unknown wording argument type was refused");
  }
}

function appendWording(parent, wording, args) {
  let at = 0;
  for (const match of wording.matchAll(PLACEHOLDER)) {
    appendText(parent, wording.slice(at, match.index));
    if (!Object.hasOwn(args, match[1])) throw new TypeError("A wording argument is missing");
    appendArgument(parent, args[match[1]]);
    at = match.index + match[0].length;
  }
  appendText(parent, wording.slice(at));
}

/** Replaces an element's words from a key or ordered fallback keys and typed arguments. */
export function say(parent, key, args = {}) {
  const value = strings.pick(...(Array.isArray(key) ? key : [key]));
  const wording = strings.resolve(value, args);
  parent.replaceChildren();
  appendWording(parent, wording, args);
  return parent;
}
