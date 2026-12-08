/** Presents the native expansion judgment without deriving permission from its appearance. */

import { A, el, say } from "../dom.js";
import { word } from "./word.js";
import { item } from "./item.js";
import { stack } from "./stack.js";
import { mark } from "./marks.js";
import { tech } from "./tech.js";

function line(key, args = {}, small = true) {
  return say(el("p", { class: `gdl-ink ${small ? "gdl-small" : "gdl-body"}` }), key, args);
}
/** The mark that stands for an expansion's state beside its words. */
export function stateMark(state) {
  if (state === "on") return "tick";
  if (["off", "absent"].includes(state)) return "ring";
  if (["newer", "unavailable"].includes(state)) return "cross";
  return "wedge";
}

/** Renders supplied facts and exactly the actions offered beside them. */
export function card(view, { platform, onAction, error = null, pending = false, selected = false,
  detailsOpen = false, onDetails } = {}) {
  const id = `card-${view.expansion}`;
  const root = el("section", { class: "gdl-card gdl-floor", "aria-labelledby": `${id}-title`,
    "data-expansion": view.expansion });
  root.append(say(el("p", { class: "gdl-card-eyebrow gdl-small gdl-ink" }), "card.eyebrow"),
    word(`value.expansion.${view.expansion}`, { id: `${id}-title`, className: "gdl-card-title" }),
    el("p", { class: "gdl-card-stamp gdl-ink" }, [mark(stateMark(view.state)),
      say(el("span"), `card.state.${view.state}.stamp`)]),
    line(view.reason ? `card.reason.${view.reason}` : `card.state.${view.state}.line`, {}, false));
  if (view.used && view.used.place !== "own") root.append(line("card.used", { place: A.value("place", view.used.place) }));
  const facts = el("div", { class: "gdl-card-facts" });
  const receipt = view.receipt;
  if (receipt?.sourceName) facts.append(line("card.source", { name: A.text(receipt.sourceName) }));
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
  } else {
    const measured = view.sizes?.[view.trees?.includes("extracted") ? "on" : "off"];
    if (measured) facts.append(line("card.size", { size: A.bytes(measured.bytes, platform) }));
  }
  if (receipt) {
    facts.append(line("card.added", { date: A.date(receipt.installed) }),
      line("card.checked", { date: A.date(receipt.checked) }),
      line(receipt.intact ? "card.intact" : "card.damagedThen"),
      line("card.verified", { verified: A.value("verified", receipt.verified) }));
    if (receipt.remembersDump) facts.append(line("card.remembers"));
  }
  if (view.variants?.length) facts.append(line("card.variants", { names: A.list(view.variants) }));
  if (view.unknownNames?.length) facts.append(line("card.unknown", { names: A.list(view.unknownNames) }));
  if (view.cleanupPending) facts.append(line("card.cleanupPending"));
  if (["on", "off", "shadowed"].includes(view.state)) facts.append(line("card.reach"));
  root.append(facts);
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
