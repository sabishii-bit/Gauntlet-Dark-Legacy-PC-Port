/** Builds a checkbox on the paper: a hand-drawn box, ticked when on, beside its ink words. */

import { el, say } from "../dom.js";
import { mark } from "./marks.js";

/** Makes a checkbox whose words, box and tick stand on one floor. A waiting checkbox never
 *  changes, a synthetic click included, and says why beneath it; a busy one keeps its place
 *  while its change is under way. */
export function toggle(key, options = {}) {
  const { checked = false, waiting = false, busy = false, describedBy = null, reasonKey = null,
    focus = key, onChange } = options;
  if (waiting && !reasonKey) throw new TypeError("A waiting checkbox needs its reason");
  const reason = waiting
    ? say(el("p", { id: `${focus}-reason`, class: "gdl-ink gdl-small gdl-floor" }), reasonKey) : null;
  const box = el("span", { class: "gdl-toggle-box", "aria-hidden": "true" }, [
    mark("box"),
    checked ? mark("tick") : null,
  ]);
  const words = say(el("span", { class: "gdl-toggle-label" }), key);
  const control = el("button", { type: "button", class: "gdl-toggle", role: "checkbox",
    "aria-checked": String(checked), "data-focus": focus,
    "aria-disabled": waiting ? "true" : null, "aria-busy": busy ? "true" : null,
    "aria-describedby": [describedBy, reason?.id].filter(Boolean).join(" ") || null },
  el("span", { class: "gdl-toggle-face gdl-floor" }, [box, words]));
  control.addEventListener("click", event => {
    if (control.getAttribute("aria-disabled") === "true" || control.getAttribute("aria-busy") === "true") {
      event.preventDefault();
      return;
    }
    onChange?.(!checked);
  });
  return el("div", { class: "gdl-toggle-field" }, [control, reason]);
}
