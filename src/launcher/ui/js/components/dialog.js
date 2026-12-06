/** Places a confirmation on its own scroll and returns focus to the action that opened it. */

import { el, say } from "../dom.js";
import { SHEET } from "../art.js";
import { item } from "./item.js";
import { stack } from "./stack.js";
import { word } from "./word.js";

const choices = new WeakMap();

function restoreSelection(state) {
  state.safe.classList.remove("is-sel");
  for (const selected of state.selection) {
    if (selected.isConnected) selected.classList.add("is-sel");
  }
  state.selection = [];
}

/** Builds a modal with the safe choice first; callers attach it before showing it. Its title and
 *  lines scroll inside its paper, above the choices, which stay in view. */
export function dialog({ id, title, args = {}, body = [], safe, other, onSafe, onOther }) {
  if (!id || !title || !safe) throw new TypeError("A dialog needs its id, title and safe choice");
  const modal = el("dialog", { class: "gdl-dialog", id, "aria-labelledby": `${id}-title` });
  const art = el("div", { class: "gdl-art", "aria-hidden": "true" },
    [el("div", { class: "gdl-sheet" }), el("div", { class: "gdl-lip" }), el("div", { class: "gdl-roll" })]);
  const words = el("div", { class: "gdl-dialog-body" }, [word(title, { args, id: `${id}-title` })]);
  const scroll = el("div", { class: `gdl-dialog-scroll ${SHEET.reading}` }, [art, words]);
  for (const line of Array.isArray(body) ? body : [body]) {
    if (line instanceof Node) words.append(el("div", { class: "gdl-floor" }, line));
    else {
      const key = typeof line === "string" ? line : line.key;
      words.append(say(el("p", { class: "gdl-ink gdl-body gdl-floor" }), key,
        typeof line === "string" ? args : line.args ?? args));
    }
  }
  const state = { safe: null, returnTo: null, settled: false, selection: [] };
  const settle = callback => {
    if (state.settled) return;
    state.settled = true;
    modal.close();
    restoreSelection(state);
    state.returnTo?.focus({ preventScroll: true });
    callback?.();
  };
  state.safe = item(safe, { args, focus: `${id}-safe`, onActivate: () => settle(onSafe) });
  const buttons = [state.safe];
  if (other) buttons.push(item(other, { args, focus: `${id}-other`, onActivate: () => settle(onOther) }));
  scroll.append(stack(buttons));
  modal.append(scroll);
  modal.addEventListener("cancel", event => {
    event.preventDefault();
    settle(onSafe);
  });
  modal.addEventListener("close", () => {
    if (!state.settled && !modal.open) {
      state.settled = true;
      restoreSelection(state);
      state.returnTo?.focus({ preventScroll: true });
    }
  });
  choices.set(modal, state);
  return modal;
}

/** Opens a connected dialog and explicitly focuses its safe choice. */
export function showDialog(modal, returnTo = document.activeElement) {
  const state = choices.get(modal);
  if (!state || !modal.isConnected || modal.open) throw new TypeError("A closed dialog must be attached before it is shown");
  state.returnTo = returnTo;
  state.settled = false;
  modal.showModal();
  // The modal's safe action is the only selection while the page behind it is inert.
  const root = modal.closest(".gdl") ?? document.getElementById("gdl-root");
  state.selection = [...(root?.querySelectorAll(".is-sel") ?? [])].filter(node => !modal.contains(node));
  for (const selected of state.selection) selected.classList.remove("is-sel");
  state.safe.classList.add("is-sel");
  state.safe.focus();
  return modal;
}
