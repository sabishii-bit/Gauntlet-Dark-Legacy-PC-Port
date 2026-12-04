/** Builds focusable actions whose waiting reason remains available to the keyboard. */

import { el, say } from "../dom.js";
import { act } from "../store.js";
import { placeWords } from "./word.js";

/** Makes an action; a waiting action never runs, including through a synthetic click. */
export function item(key, options = {}) {
  const { args = {}, className = "", selected = false, waiting = false,
    describedBy, expanded, controls, focus = key, labelKey, labelArgs = args,
    seed = labelKey ?? key, size = 34, onActivate, action, context = {} } = options;
  if (waiting && !describedBy) throw new TypeError("A waiting item needs its reason");
  if (expanded !== undefined && !controls) throw new TypeError("A disclosure needs its content id");
  const label = say(el("span", { class: "gdl-label gdl-marble" }), key, args);
  const copies = ["gdl-soft", "gdl-glow gdl-core", "gdl-glow"].map(className => {
    const copy = label.cloneNode(true);
    copy.className = className;
    copy.setAttribute("aria-hidden", "true");
    return copy;
  });
  const button = el("button", { type: "button",
    class: `gdl-item gdl-sel${selected ? " is-sel" : ""}${expanded !== undefined ? " gdl-details" : ""} ${className}`.trim(),
    "data-focus": focus, "aria-disabled": waiting ? "true" : null,
    "aria-describedby": describedBy, "aria-expanded": expanded === undefined ? null : String(expanded),
    "aria-controls": controls,
    "aria-label": labelKey ? say(el("span"), labelKey, labelArgs).textContent : null }, [...copies, label]);
  button.addEventListener("click", event => {
    if (button.getAttribute("aria-disabled") === "true") {
      event.preventDefault();
      return;
    }
    if (onActivate) onActivate(event);
    else if (action) act(action, context);
  });
  return placeWords(button, seed, label.textContent, size);
}
