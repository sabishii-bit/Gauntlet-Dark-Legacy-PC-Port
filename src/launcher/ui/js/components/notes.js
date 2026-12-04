/** Sets the release's plain-text changes in two named lists. */

import { el, say, setText } from "../dom.js";
import { word } from "./word.js";

/** Empty, pending and refused reads have distinct wording and never invent changes. */
export function notes(view, { status = "ready" } = {}) {
  const section = el("section", { class: "gdl-notes-section" });
  const groups = [["page.w8.added", view?.added ?? []], ["page.w8.fixed", view?.fixed ?? []]];
  if (status !== "ready" || groups.every(([, lines]) => !lines.length)) {
    const key = status === "reading" ? "page.w8.reading" : status === "failed" ? "page.w8.notesFailed" : "page.w8.noNotes";
    section.append(say(el("p", { class: "gdl-ink gdl-body gdl-floor", role: "status" }), key));
    return section;
  }
  for (const [key, lines] of groups) {
    if (!lines.length) continue;
    section.append(word(key, { tag: "h2", className: "gdl-heading" }),
      el("ul", { class: "gdl-notes gdl-ink gdl-small gdl-floor", role: "list" },
        lines.map(line => el("li", {}, [el("span", { class: "gdl-figs", "aria-hidden": "true" }, "·"),
          setText(el("span"), line)]))));
  }
  return section;
}
