/** Presents the native expansion judgment without deriving permission from its appearance. */

import { A, el, say } from "../dom.js";
import { word } from "./word.js";
import { item } from "./item.js";
import { stack } from "./stack.js";
import { mark } from "./marks.js";
import { tech } from "./tech.js";

function line(key, args = {}) {
  return say(el("p", { class: "gdl-ink gdl-small" }), key, args);
}
/** The mark that stands for an expansion's state beside its words. */
export function stateMark(state) {
  if (state === "on") return "tick";
  if (["off", "absent"].includes(state)) return "ring";
  if (["newer", "unavailable"].includes(state)) return "cross";
  return "wedge";
}

/** The states whose stamp says all there is to say. */
const PLAIN = Object.freeze(new Set(["on", "off", "absent"]));

/** Renders the expansion's name and state, what explains a state that needs it, and exactly the
 *  actions offered beside them. */
export function card(view, { platform, onAction, error = null, pending = false, selected = false,
  detailsOpen = false, onDetails } = {}) {
  const id = `card-${view.expansion}`;
  const root = el("section", { class: "gdl-card gdl-floor", "aria-labelledby": `${id}-title`,
    "data-expansion": view.expansion });
  root.append(word(`value.expansion.${view.expansion}`, { id: `${id}-title`, className: "gdl-card-title" }),
    el("p", { class: "gdl-card-stamp gdl-ink" }, [mark(stateMark(view.state)),
      say(el("span"), `card.state.${view.state}.stamp`)]));
  if (view.reason) root.append(line(`card.reason.${view.reason}`));
  else if (!PLAIN.has(view.state)) root.append(line(`card.state.${view.state}.line`));
  if (view.used && view.used.place !== "own") root.append(line("card.used", { place: A.value("place", view.used.place) }));
  const facts = el("div", { class: "gdl-card-facts" });
  if (view.state === "conflict") {
    if (view.sizes?.on && view.sizes?.off) facts.append(line("card.sizes", {
      on: A.bytes(view.sizes.on.bytes, platform), off: A.bytes(view.sizes.off.bytes, platform),
    }));
    else {
      // A refused measurement stays absent; a known tree still keeps its own label.
      const sizes = el("dl", { class: "gdl-card-sizes gdl-small gdl-ink" });
      for (const [side, tree] of [["on", "extracted"], ["off", "extracted.off"]]) {
        if (!view.sizes?.[side]) continue;
        sizes.append(say(el("dt"), `value.tree.${tree}`),
          say(el("dd"), "card.size", { size: A.bytes(view.sizes[side].bytes, platform) }));
      }
      if (sizes.childElementCount) facts.append(sizes);
    }
  }
  if (view.variants?.length) facts.append(line("card.variants", { names: A.list(view.variants) }));
  if (view.unknownNames?.length) facts.append(line("card.unknown", { names: A.list(view.unknownNames) }));
  if (facts.childElementCount) root.append(facts);
  if (view.detail) {
    const detail = tech(view.detail, "common.technicalDetails", { focus: `${id}-technical` });
    detail.id = `${id}-detail`;
    detail.hidden = !detailsOpen;
    const disclosure = item("common.details", { focus: `${id}-details`, expanded: detailsOpen,
      controls: detail.id, onActivate: () => {
        detail.hidden = !detail.hidden;
        disclosure.setAttribute("aria-expanded", String(!detail.hidden));
        onDetails?.(!detail.hidden);
      } });
    root.append(stack([disclosure]), detail);
  }
  if (error) root.append(error);
  let chosen = false;
  const choices = (view.actions ?? []).map(action => {
    if (action === "leave") return line("card.action.leave");
    const control = item(`card.action.${action}`, { focus: `${id}-${action}`,
      selected: selected && !chosen, onActivate: () => onAction?.(view.expansion, action) });
    chosen = true;
    control.setAttribute("aria-busy", String(pending));
    return control;
  });
  root.append(stack(choices, { className: "gdl-card-actions" }));
  return root;
}
