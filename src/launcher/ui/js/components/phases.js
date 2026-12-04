/** Keeps completed, current and future steps distinct without relying on colour. */

import { el, say } from "../dom.js";
import { mark } from "./marks.js";

const lists = new WeakMap();

/** Renders the ordered phases supplied by the job, with shared wording fallbacks. */
export function phases(kind, views, current = null) {
  const label = say(el("span"), "page.w3.steps").textContent;
  const list = el("ol", { class: "gdl-phases gdl-floor", role: "list", "aria-label": label });
  const rows = views.map(view => {
    const space = el("span", { class: "gdl-phase-mark", "aria-hidden": "true" });
    const text = say(el("span"), [`phase.${kind}.${view.id}`, `phase.${view.id}`]);
    const row = el("li", { class: "gdl-ink gdl-small", "data-phase": view.id }, [space, text]);
    list.append(row);
    return { id: view.id, row, space };
  });
  lists.set(list, rows);
  updatePhases(list, current);
  return list;
}

/** Advances the marks while keeping the phase list's nodes and order intact. */
export function updatePhases(list, current, finished = false) {
  const rows = lists.get(list);
  const index = rows.findIndex(row => row.id === current);
  rows.forEach(({ row, space }, at) => {
    const active = !finished && at === index;
    row.classList.toggle("gdl-body", active);
    row.classList.toggle("gdl-small", !active);
    const done = finished || (index >= 0 && at < index);
    if (done && !space.firstChild) space.append(mark("tick"));
    else if (!done) space.replaceChildren();
    if (active) row.setAttribute("aria-current", "step");
    else row.removeAttribute("aria-current");
    space.hidden = active;
  });
}
