/** Keeps exact diagnostic text on a stationary paper floor while its region scrolls. */

import { el, say } from "../dom.js";

/** Requires a wording key so the keyboard can distinguish every technical region. */
export function tech(text, nameKey, { nameArgs = {}, focus = nameKey, scroll = false, id } = {}) {
  if (!nameKey || typeof nameKey !== "string") throw new TypeError("A technical region needs its name key");
  const region = el("div", { class: `gdl-tech${scroll ? " gdl-tech-scroll" : ""}`,
    tabindex: "0", role: "region", "data-focus": focus,
    "aria-label": say(el("span"), nameKey, nameArgs).textContent });
  region.textContent = String(text);
  return el("div", { class: "gdl-floor gdl-tech-frame", id }, region);
}
