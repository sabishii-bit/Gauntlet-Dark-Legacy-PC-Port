/** Shows a native destination without making its path editable or interpreting it. */

import { el, say, pathSpan } from "../dom.js";
import { item } from "./item.js";

/** Shows the complete path beside its change control, named by the heading of its line, and keeps
 *  checking text beneath the same output. */
export function folder(path, { id, labelledBy, changeKey, checkingKey, checking = false, size = 29, onChange }) {
  const root = el("div", { class: "gdl-folder gdl-floor" }, [
    el("output", { id, class: "gdl-folder-path gdl-ink gdl-small", "aria-labelledby": labelledBy }, pathSpan(path ?? "")),
    item(changeKey, { className: "gdl-step-item gdl-folder-change", size, focus: `${id}-change`, onActivate: onChange }),
  ]);
  if (checking) root.append(say(el("p", { class: "gdl-folder-checking gdl-ink gdl-small", role: "status" }), checkingKey));
  return root;
}
