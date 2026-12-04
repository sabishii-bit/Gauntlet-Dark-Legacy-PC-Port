/** Shows a native destination without making its path editable or interpreting it. */

import { el, say, pathSpan } from "../dom.js";
import { item } from "./item.js";

/** Labels the complete path and keeps checking text beneath the same output. */
export function folder(path, { id, labelKey, changeKey, checkingKey, checking = false, onChange }) {
  const root = el("div", { class: "gdl-folder gdl-floor" }, [
    say(el("label", { for: id, class: "gdl-folder-label gdl-ink gdl-small" }), labelKey),
    item(changeKey, { className: "gdl-step-item gdl-folder-change", size: 29, focus: `${id}-change`, onActivate: onChange }),
    el("output", { id, class: "gdl-folder-path gdl-ink gdl-small" }, pathSpan(path ?? "")),
  ]);
  if (checking) root.append(say(el("p", { class: "gdl-folder-checking gdl-ink gdl-small", role: "status" }), checkingKey));
  return root;
}
