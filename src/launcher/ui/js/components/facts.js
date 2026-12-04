/** Pairs named facts with wording or already typed path and value elements. */

import { el, say } from "../dom.js";

/** Builds a definition list without turning a path or diagnostic value into markup. */
export function facts(rows, { className = "", id } = {}) {
  const list = el("dl", { class: `gdl-facts gdl-ink gdl-small gdl-floor ${className}`.trim(), id });
  for (const row of rows) {
    const name = say(el("dt"), row.label, row.labelArgs ?? {});
    const value = el("dd");
    if (row.key) say(value, row.key, row.args ?? {});
    else if (row.value instanceof Node) value.append(row.value);
    else throw new TypeError("A fact needs a wording key or a typed value element");
    list.append(name, value);
  }
  return list;
}
