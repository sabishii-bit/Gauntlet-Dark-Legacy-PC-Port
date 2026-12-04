/** Keeps a notice's short explanation apart from its optional diagnostic text. */

import { A, el, say } from "../dom.js";
import { item } from "./item.js";
import { placeWords } from "./word.js";
import { stack } from "./stack.js";
import { tech } from "./tech.js";

/** A notice's rule owns its words, independently of the error code carried beside it. */
const ARGUMENT_TYPES = Object.freeze({
  cloudSynced: { path: "path" },
  legendsCopy: { expansion: "expansion", levels: "path" },
  nonAsciiOldWindows: { build: "count" },
  probeFailed: { firstLine: "text", startError: "text", status: "count", stderrTail: "text" },
  protected: { folder: "knownFolder", path: "path" },
  shadowed: { levels: "path", maps: "count", place: "place" },
});

/** Gives a sentence its marbled lead-in without introducing a second accessible copy. */
export function runIn(key, { args = {}, seed = key, className = "" } = {}) {
  const label = say(el("span", { class: "gdl-marble" }), key, args);
  const soft = label.cloneNode(true);
  soft.className = "gdl-soft";
  soft.setAttribute("aria-hidden", "true");
  return placeWords(el("strong", { class: `gdl-runin ${className}`.trim() }, [soft, label]),
    seed, label.textContent, 30);
}

function noticeArguments(view) {
  const types = ARGUMENT_TYPES[view.rule] ?? {};
  return Object.fromEntries(Object.entries(view.args ?? {}).map(([name, value]) => {
    const type = types[name] ?? "text";
    return [name, ["path", "count", "text"].includes(type) ? A[type](value) : A.value(type, value)];
  }));
}

function diagnostic(view) {
  const lines = view.detail ? [view.detail] : [];
  if (view.rule === "probeFailed") {
    for (const name of ["status", "startError", "firstLine", "stderrTail"]) {
      const value = view.args?.[name];
      if (value !== null && value !== undefined && value !== "") lines.push(`${name}: ${value}`);
    }
  }
  return lines.join("\n");
}

/** Supplies the longer words for a page that owns one shared Details disclosure. */
export function noticeDetails(view, { args = noticeArguments(view), id,
  focus = `notice-${view.rule}-technical`, bodyKey = `notice.${view.rule}.body` } = {}) {
  const body = el("div", { class: "gdl-floor", id },
    say(el("p", { class: "gdl-ink gdl-small" }), bodyKey, args));
  const detail = diagnostic(view);
  if (detail) body.append(tech(detail, "common.technicalDetails", { focus }));
  return body;
}

/** Makes a short note, or a home-page notice with facts and its offered action. */
export function notice(view, options = {}) {
  const { id = `notice-${view.rule}`, args = noticeArguments(view), note = true,
    titleKey = `notice.${view.rule}.title`, factsKey, action,
    details = true, detailsOpen = false, onDetails } = options;
  const root = el("div", { class: "gdl-notice gdl-floor", id });
  const line = el("p", { id: `${id}-message`, class: "gdl-ink" });
  if (note) line.append(runIn("common.note"), " ");
  line.append(say(el("span"), titleKey, args));
  root.append(line);
  if (factsKey) root.append(say(el("p", { class: "gdl-notice-facts gdl-ink" }), factsKey, args));
  if (action) root.append(stack([action]));
  if (details) {
    const content = noticeDetails(view, { args, id: `${id}-details`, focus: `${id}-technical` });
    content.hidden = !detailsOpen;
    const disclosure = item("common.details", {
      expanded: detailsOpen, controls: content.id, focus: `${id}-disclosure`, describedBy: line.id,
      onActivate: () => {
        content.hidden = !content.hidden;
        disclosure.setAttribute("aria-expanded", String(!content.hidden));
        onDetails?.(!content.hidden);
      },
    });
    root.append(stack([disclosure]), content);
  }
  return root;
}
