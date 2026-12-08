/** Builds a checkbox on the paper: a hand-drawn box, ticked when on, beside its ink words. */

import { el, say, svg } from "../dom.js";
import { mark } from "./marks.js";

/** The box's outline, drawn in the marks' 20-unit square, its inside left open. */
const BOX = "M2.6 2.2Q10 1.5 17.7 2.4Q18.5 10 17.8 17.7Q10 18.5 2.3 17.8Q1.5 10 2.6 2.2Z"
  + "M4.3 4.2Q4 10 4.2 15.8Q10 16.1 15.8 15.7Q16.1 10 15.7 4.3Q10 3.9 4.3 4.2Z";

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
    svg("svg", { class: "gdl-mark", viewBox: "0 0 20 20", width: "1em", height: "1em",
      "aria-hidden": "true", focusable: "false", fill: "currentColor" },
    svg("path", { d: BOX, "fill-rule": "evenodd" })),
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
