/** Gives numbered choices a list order without reading decorative figures twice. */

import { el, setText } from "../dom.js";
import { word, placeWords } from "./word.js";

/** Builds the steps with one named heading and an explicit current step. */
export function steps(entries, current = 0) {
  return el("ol", { class: "gdl-steps", role: "list" }, entries.map((entry, index) => {
    const label = setText(el("span", { class: "gdl-marble" }), index + 1);
    const soft = label.cloneNode(true);
    soft.className = "gdl-soft";
    const number = el("span", { class: "gdl-word gdl-step-number", "aria-hidden": "true" }, [soft, label]);
    placeWords(number, `step ${index + 1}`, label.textContent, 34);
    return el("li", { class: "gdl-step", "aria-current": current === index ? "step" : null },
      el("section", { "aria-labelledby": entry.id }, [
        el("div", { class: "gdl-step-head gdl-floor" }, [number,
          word(entry.key, { id: entry.id, className: "gdl-step-heading", floor: false, size: 34 })]),
        entry.body,
      ]));
  }));
}
