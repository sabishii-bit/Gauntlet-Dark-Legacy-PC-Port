/** Provides button semantics for links and controls on the dark bars. */

import { el, say } from "../dom.js";
import { act } from "../store.js";

function button(kind, key, options) {
  const { args = {}, className = "", focus = key, labelKey, labelArgs = args,
    describedBy, onActivate, action, context = {} } = options;
  const label = say(el("span", { class: "gdl-u" }), key, args);
  const control = el("button", { type: "button", class: `${kind} gdl-sel ${className}`.trim(),
    "data-focus": focus, "aria-describedby": describedBy,
    "aria-label": labelKey ? say(el("span"), labelKey, labelArgs).textContent : null }, label);
  control.addEventListener("click", event => {
    if (onActivate) onActivate(event);
    else if (action) act(action, context);
  });
  return control;
}

/** Makes an ink action whose label never acts as a navigation address. */
export function inkLink(key, options = {}) {
  return button("gdl-link", key, options);
}

/** Makes a control with the dark bar's focus and lettering treatment. */
export function barButton(key, options = {}) {
  return button("gdl-dark", key, options);
}

/** Names the page ribbon and identifies its current page without relying on colour. */
export function nav(entries, current, { onSelect } = {}) {
  const ribbon = el("nav", { class: "gdl-nav",
    "aria-label": say(el("span"), "common.pages").textContent });
  for (const entry of entries) {
    const control = barButton(entry.key, { ...entry,
      onActivate: entry.onActivate ?? (() => onSelect?.(entry.id)) });
    if (entry.id === current) control.setAttribute("aria-current", "page");
    ribbon.append(control);
  }
  return ribbon;
}
