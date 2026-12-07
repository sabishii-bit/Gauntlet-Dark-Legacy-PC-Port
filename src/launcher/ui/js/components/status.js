/** Words the native update decision without making version or source decisions here. */

import { A, el, say } from "../dom.js";

function answerFor(folder, update) {
  return update?.folder === folder?.path && (!update.installed
    || update.installed === folder?.inspection.installation?.version) ? update : null;
}

/** An answer for another installation cannot offer a change to this one. */
export function offerFor(folder, update) {
  if (folder?.mode === "olderLauncher") return { kind: "olderLauncher" };
  return answerFor(folder, update)?.offer ?? null;
}

/** Names both status parts and the action; an older launcher's status is plain ink with no feed check. */
export function status(folder, update, { onCheck, onOffer } = {}) {
  const offer = offerFor(folder, update);
  const answer = answerFor(folder, update);
  const older = offer?.kind === "olderLauncher";
  const available = ["release", "bundled", "offered"].includes(offer?.kind);
  let key = "page.w5.status.checking";
  let args = {};
  if (older) key = "page.w5.status.newer";
  else if (available) { key = "page.w5.status.ready"; args = { version: A.version(offer.version) }; }
  else if (answer?.rateLimitedUntil) { key = "page.w5.status.waitUntil"; args = { time: A.clock(answer.rateLimitedUntil) }; }
  else if (answer?.error) key = "page.w5.status.couldNotCheck";
  else if (offer?.kind === "none") key = "page.w5.status.upToDate";
  const game = say(el("span", { class: "gdl-u" }), "page.w5.status.game",
    { version: A.version(folder?.inspection.installation?.version ?? "") });
  const state = say(el("span", { class: "gdl-u" }), key, args);
  // One floor under both parts, so a keyboard's ring round it lies on the floor throughout.
  const words = el("span", { class: "gdl-status-words gdl-floor" },
    [game, el("span", { class: "gdl-dot", "aria-hidden": "true" }, "·"), state]);
  const control = el(older ? "span" : "button", { class: `${older ? "gdl-ink" : "gdl-bar-link"} gdl-status`,
    type: older ? null : "button", "data-focus": older ? null : "w5-status" }, words);
  if (!older) {
    const action = say(el("span"), available ? "page.w5.status.toSeeNew" : "page.w5.status.toCheck");
    control.setAttribute("aria-label", say(el("span"), "page.w5.status.name", {
      game: A.text(game.textContent), state: A.text(state.textContent), action: A.text(action.textContent),
    }).textContent);
    control.addEventListener("click", () => available ? onOffer?.() : onCheck?.());
  }
  return control;
}
