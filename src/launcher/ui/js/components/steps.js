/** Lays a page's choices out one to a line, each under its own named heading. */

import { el } from "../dom.js";
import { word } from "./word.js";

/** Builds the lines in order, with one named heading each and an explicit current line. */
export function steps(entries, current = 0, size = 29) {
  return el("ol", { class: "gdl-steps", role: "list" }, entries.map((entry, index) =>
    el("li", { class: "gdl-step", "aria-current": current === index ? "step" : null },
      el("section", { "aria-labelledby": entry.id }, [
        el("div", { class: "gdl-step-head gdl-floor" },
          word(entry.key, { id: entry.id, className: "gdl-step-heading", floor: false, size })),
        entry.body,
      ]))));
}
