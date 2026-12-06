/** Provides button semantics for links in the words and for the controls on the scroll's bar. */

import { el, say } from "../dom.js";
import { act } from "../store.js";

function button(kind, key, options) {
  const { args = {}, className = "", labelClass = "gdl-u", focus = key, labelKey, labelArgs = args,
    describedBy, onActivate, action, context = {} } = options;
  const label = say(el("span", { class: labelClass }), key, args);
  const control = el("button", { type: "button", class: `${kind} ${className}`.trim(),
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

/** Makes an ink control for the bar whose words stand on a floor, like every word on the paper. */
export function barButton(key, options = {}) {
  return button("gdl-bar-link", key, { ...options, labelClass: "gdl-u gdl-floor" });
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
