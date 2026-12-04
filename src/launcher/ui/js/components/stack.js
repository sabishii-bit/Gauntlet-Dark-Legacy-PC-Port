/** Groups actions on one paper floor and in keyboard reading order. */

import { el } from "../dom.js";

/** Gives an action group a shared floor without making a new stacking context. */
export function stack(children, { className = "", id } = {}) {
  return el("div", { class: `gdl-stack gdl-floor ${className}`.trim(), id }, children);
}
