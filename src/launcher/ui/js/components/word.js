/** Keeps a heading's readable words and its decorative shadow in the same cell. */

import { el, say } from "../dom.js";
import { place } from "../marble.js";
import { has } from "../strings.js";

/** Places the tile once, using the design size so resizing never moves its grain. */
export function placeWords(element, key, text, size) {
  const seed = Array.isArray(key) ? key.find(has) ?? key[0] : key;
  const position = place(seed, text, size);
  element.style.setProperty("--mx", `${position.x}px`);
  element.style.setProperty("--my", `${position.y}px`);
  return element;
}

/** Makes one semantic heading, with only the marbled copy exposed to reading tools. */
export function word(key, options = {}) {
  const { args = {}, tag = "h2", className = "", id, focus, seed = key,
    size = 30, floor = true } = options;
  if (!["h1", "h2", "h3", "span", "strong"].includes(tag)) {
    throw new TypeError("A marbled word needs a heading or inline text element");
  }
  const label = say(el("span", { class: "gdl-marble" }), key, args);
  const soft = label.cloneNode(true);
  soft.className = "gdl-soft";
  soft.setAttribute("aria-hidden", "true");
  const heading = el(tag, { class: `gdl-word${floor ? " gdl-floor" : ""} ${className}`.trim(),
    id, "data-focus": focus, tabindex: tag === "h1" ? "-1" : null }, [soft, label]);
  return placeWords(heading, seed, label.textContent, size);
}
