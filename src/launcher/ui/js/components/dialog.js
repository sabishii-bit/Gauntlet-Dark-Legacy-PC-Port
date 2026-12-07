/** Places a confirmation on its own scroll and returns focus to the action that opened it. */

import { el, say } from "../dom.js";
import { SHEET } from "../art.js";
import { NARROW_QUERY } from "../router.js";
import { closeWindowMenu } from "../window-frame.js";
import { item } from "./item.js";
import { stack } from "./stack.js";
import { word } from "./word.js";

const choices = new WeakMap();
/** The share of its words' view a page key scrolls them by, keeping a line of the last view in sight. */
const PAGE_SHARE = 0.9;
/** The keys that scroll a dialog's words while focus stays on its choices, by the share of a view. */
const PAGE_KEYS = new Map([["PageUp", -PAGE_SHARE], ["PageDown", PAGE_SHARE]]);
/** The narrow window class, watched once any dialog is shown. */
let narrow = null;

/** Ends the words with the choices in a narrow window, so that its few lines are the words' and the
 *  choices' together; elsewhere the choices stand under the words, always in view. Focus stays put. */
function placeChoices(modal) {
  const scroll = modal.querySelector(":scope > .gdl-dialog-scroll");
  const words = scroll?.querySelector(":scope > .gdl-dialog-body");
  const group = scroll?.querySelector(":scope > .gdl-stack, :scope > .gdl-dialog-body > .gdl-stack");
  if (!words || !group) return;
  const focused = group.contains(document.activeElement) ? document.activeElement : null;
  if (narrow?.matches) {
    if (group.parentElement !== words) words.append(group);
  } else if (group.parentElement !== scroll) scroll.append(group);
  if (focused && document.activeElement !== focused) focused.focus({ preventScroll: true });
}

function narrowChanged() {
  for (const modal of document.querySelectorAll(".gdl-dialog[open]")) placeChoices(modal);
}

/** Lets the keyboard read words that overflow their view: focus stays on a choice, outside them. */
function scrollWords(event, words) {
  if (event.defaultPrevented || event.altKey || event.ctrlKey || event.metaKey || event.shiftKey) return;
  if (PAGE_KEYS.has(event.key)) words.scrollTop += PAGE_KEYS.get(event.key) * words.clientHeight;
  else if (event.key === "Home") words.scrollTop = 0;
  else if (event.key === "End") words.scrollTop = words.scrollHeight;
  else return;
  event.preventDefault();
}

function restoreSelection(state) {
  state.safe.classList.remove("is-sel");
  for (const selected of state.selection) {
    if (selected.isConnected) selected.classList.add("is-sel");
  }
  state.selection = [];
}

/** Builds a modal with the safe choice first; callers attach it before showing it. Its title and
 *  lines scroll inside its paper, above the choices, which stay in view; a narrow window's end them. */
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
  modal.addEventListener("keydown", event => scrollWords(event, words));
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

/** Opens a connected dialog and explicitly focuses its safe choice; focus returns to `returnTo`, or
 *  to the control that had it. */
export function showDialog(modal, returnTo = null) {
  const state = choices.get(modal);
  if (!state || !modal.isConnected || modal.open) throw new TypeError("A closed dialog must be attached before it is shown");
  // The window menu never stays open behind a modal: it closes first, returning focus to the page.
  closeWindowMenu();
  state.returnTo = returnTo ?? document.activeElement;
  state.settled = false;
  if (!narrow) {
    narrow = window.matchMedia(NARROW_QUERY);
    narrow.addEventListener("change", narrowChanged);
  }
  placeChoices(modal);
  modal.showModal();
  // The modal's safe action is the only selection while the page behind it is inert.
  const root = modal.closest(".gdl") ?? document.getElementById("gdl-root");
  state.selection = [...(root?.querySelectorAll(".is-sel") ?? [])].filter(node => !modal.contains(node));
  for (const selected of state.selection) selected.classList.remove("is-sel");
  state.safe.classList.add("is-sel");
  state.safe.focus();
  return modal;
}
