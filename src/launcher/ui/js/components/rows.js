/** Keeps folder names, named Open controls and exact paths in shared columns. */

import { el, say, pathSpan } from "../dom.js";
import { item } from "./item.js";

/** Omits unavailable locations; the native view alone supplies each displayed path. */
export function rows(entries, { onOpen } = {}) {
  return el("dl", { class: "gdl-rows gdl-floor" }, entries.filter(entry => entry.path != null).map(entry =>
    el("div", { class: "gdl-row" }, [
      say(el("dt", { class: "gdl-ink" }), entry.key),
      el("dd", {}, item("common.open", { className: "gdl-tight", labelKey: entry.labelKey,
        focus: entry.focus, onActivate: () => onOpen?.(entry.kind) })),
      el("dd", { class: "gdl-row-path gdl-ink" }, pathSpan(entry.path)),
    ])));
}
