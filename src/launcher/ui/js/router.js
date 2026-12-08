/** Renders the shared shell, retaining the reader's place when its views change. */

import { el, say, setText } from "./dom.js";
import * as strings from "./strings.js";
import * as store from "./store.js";
import { sheetFor } from "./art.js";
import { barButton } from "./components/bar.js";
import { bindFold, closeWindowMenu } from "./window-frame.js";

/** The narrow window class of modes.css, where the actions end the words instead of being pinned under them,
 *  as a dialog's choices end its words. */
export const NARROW_QUERY ="(max-width: 600px), (max-height: 400px)";

const pages = new Map();
const liveTasks = new Map();
let narrow = null;
let page = null;
let params = {};
let readKey = null;
let shellKey = null;
let unsubscribe = null;
let unmount = null;
let wordsWatch = null;

/** Registers a statically imported page with the views that control its rendering. */
export function register(id, module) {
  if (pages.has(id)) throw new TypeError("A page is already registered");
  pages.set(id, module);
  return () => pages.delete(id);
}

function shellPage(id) {
  const heading = say(el("h1", { id: `${id}-title`, tabindex: "-1", class: "gdl-floor gdl-ink gdl-shell-title" }), `page.${id}.name`);
  return { id, name: `page.${id}.name`, head: "none", sheet: sheetFor(id, store.state),
    body: heading, focus: heading };
}

function moduleFor(id) {
  return pages.get(id) ?? { reads: state => [state.folder, state.install, state.ui], render: () => shellPage(id) };
}

function keyFor(id, state = store.state) {
  return JSON.stringify([moduleFor(id).reads(state), params]);
}

/** The row on the sheet under the top roll: Back or Home's own controls first, About last on every page. */
function bar() {
  const start = page.head === "back" ? barButton("common.back", { focus: "back", onActivate: page.back ?? back })
    : page.head === "home" ? page.bar() : null;
  const end = el("div", { class: "gdl-bar-end" }, [page.head === "home" ? page.barEnd?.() : null,
    barButton("common.about", { focus: "about", onActivate: () => go("w17") })]);
  return el("div", { class: "gdl-bar" }, [start, end]);
}

function remember(root) {
  const active = document.activeElement;
  const scroll = new Map([...root.querySelectorAll("[data-focus]")].map(node => [node.dataset.focus, node.scrollTop]));
  const selection = window.getSelection();
  const selected = [...root.querySelectorAll(".gdl-tech[data-focus]")].find(node => selection?.rangeCount
    && node.contains(selection.anchorNode) && node.contains(selection.focusNode));
  return { focus: root.contains(active) ? active.dataset.focus : null, scroll,
    selected, copy: selected?.closest("[data-copy-details]"),
    anchor: selected ? selection.anchorNode : null, anchorOffset: selection?.anchorOffset,
    extent: selected ? selection.focusNode : null, extentOffset: selection?.focusOffset };
}

function restore(root, kept) {
  if (kept.focus) {
    const focus = [...root.querySelectorAll("[data-focus]")].find(node => node.dataset.focus === kept.focus);
    focus?.focus({ preventScroll: true });
  }
  if (kept.selected?.isConnected) {
    window.getSelection()?.setBaseAndExtent(kept.anchor, kept.anchorOffset, kept.extent, kept.extentOffset);
  }
  for (const node of root.querySelectorAll("[data-focus]")) {
    if (kept.scroll.has(node.dataset.focus)) node.scrollTop = kept.scroll.get(node.dataset.focus);
  }
}

/** Pins the actions under the words, or, in a narrow window, ends the words with them so that focus
 *  is never covered and nothing is pinned over the words. */
function placeActs(main) {
  const scroller = main.querySelector(":scope > .gdl-scroller");
  const acts = main.querySelector(":scope > .gdl-acts, :scope > .gdl-scroller > .gdl-acts");
  if (!scroller || !acts) return;
  if (narrow?.matches) {
    if (acts.parentElement !== scroller) scroller.append(acts);
  } else if (acts.previousElementSibling !== scroller) scroller.after(acts);
}

/** Moves the actions when the window crosses into or out of the narrow class, keeping focus and scrolling. */
function narrowChanged() {
  const root = document.getElementById("gdl-root");
  const main = root?.querySelector(":scope > main.gdl-scroll");
  if (!page || !main) return;
  const kept = remember(root);
  placeActs(main);
  restore(root, kept);
  // Actions moved to the words' end may lie past what the scroller shows; keyboard focus stays in view.
  const focused = document.activeElement;
  if (main.querySelector(":scope > .gdl-scroller")?.contains(focused)) {
    focused.scrollIntoView({ block: "nearest", inline: "nearest" });
  }
}

/** Keeps a focused action that ends the words in view when the words above it change their height,
 *  as a change of text size makes them after the window has already taken its new class. */
function keepFocusedAct() {
  const focused = document.activeElement;
  if (narrow?.matches && focused?.closest?.(".gdl-scroller > .gdl-acts")) {
    focused.scrollIntoView({ block: "nearest", inline: "nearest" });
  }
}

/** Arrival focuses the page's heading, a visually hidden one too, so no action is marked until the player acts. */
function focusPage() {
  (document.querySelector("#gdl-root h1") ?? page.focus)?.focus({ preventScroll: true });
}

function render(id, fresh) {
  const root = document.getElementById("gdl-root");
  const kept = fresh ? null : remember(root);
  if (fresh) {
    page?.leave?.();
    closeWindowMenu();
  }
  unmount?.();
  unmount = null;
  strings.resetUsed();
  page = moduleFor(id).render({ ...store.state, params, act: store.act });
  let main = root.querySelector("main.gdl-scroll");
  let scroller;
  if (fresh || !main) {
    const art = el("div", { class: "gdl-art", "aria-hidden": "true" }, [el("div", { class: "gdl-sheet" })]);
    // The rolls lie apart from the sheet, so that they rise over a dialog's veil, which dims the paper alone.
    const rolls = el("div", { class: "gdl-art gdl-rolls", "aria-hidden": "true" }, [
      el("div", { class: "gdl-lip" }), el("div", { class: "gdl-roll" }),
    ]);
    scroller = el("div", { class: "gdl-scroller", "data-focus": "scroller" });
    // The top roll's fold moves the window and offers its menu; it lies over the roll, above the words.
    main = el("main", {}, [art, rolls, el("div", { class: "gdl-fold", "aria-hidden": "true" }),
      el("div", { class: "gdl-bar" }), scroller, el("div", { class: "gdl-veil", "aria-hidden": "true" })]);
    root.replaceChildren(main);
    bindFold(main, { report: announceAlert });
  } else {
    scroller = main.querySelector(".gdl-scroller");
  }
  main.className = `gdl-scroll ${page.sheet ?? sheetFor(id, store.state)}`;
  const heading = page.body.matches?.("h1") ? page.body : page.body.querySelector("h1");
  if (heading) {
    heading.id ||= `${id}-title`;
    heading.dataset.focus ||= `${id}-title`;
    heading.setAttribute("tabindex", "-1");
    main.setAttribute("aria-labelledby", heading.id);
  }
  if (page.focus?.dataset) page.focus.dataset.focus ||= `${id}-focus`;
  let retainedCopy = null;
  if (kept?.selected) {
    const replacement = [page.body, ...page.body.querySelectorAll(".gdl-tech[data-focus]")]
      .find(node => node.matches?.(".gdl-tech[data-focus]") && node.dataset.focus === kept.selected.dataset.focus);
    if (replacement === page.body) page.body = kept.selected;
    else replacement?.replaceWith(kept.selected);
    if (replacement === page.focus) page.focus = kept.selected;
    // Manual-copy text has no declarative replacement; retain its instruction and floor too.
    if (!replacement) retainedCopy = kept.copy;
  }
  scroller.replaceChildren(page.body);
  wordsWatch?.disconnect();
  wordsWatch?.observe(page.body);
  if (retainedCopy) scroller.append(retainedCopy);
  main.querySelector(":scope > .gdl-acts")?.remove();
  if (page.acts) {
    scroller.after(el("div", { class: "gdl-acts" }, page.acts));
    placeActs(main);
  }
  main.querySelector(":scope > .gdl-bar").replaceWith(bar());
  document.title = strings.resolve(strings.pick("window.title"));
  readKey = keyFor(id);
  shellKey = JSON.stringify(store.state.session?.launcher);
  if (kept) restore(root, kept);
  else { focusPage(); announce(page.name); }
  unmount = page.mount?.() ?? null;
}

function watch() {
  if (unsubscribe) return;
  narrow = window.matchMedia(NARROW_QUERY);
  narrow.addEventListener("change", narrowChanged);
  if (typeof ResizeObserver === "function") wordsWatch = new ResizeObserver(keepFocusedAct);
  store.subscribeJobs((event, previous) => {
    if (!page) return;
    const wasCurrent = keyFor(page.id, previous) === readKey;
    if (pages.get(page.id)?.update?.(event, store.state) === true && wasCurrent) readKey = keyFor(page.id);
  });
  unsubscribe = store.subscribe(() => {
    if (!page) return;
    if (keyFor(page.id) !== readKey) render(page.id, false);
    else if (JSON.stringify(store.state.session?.launcher) !== shellKey) {
      const root = document.getElementById("gdl-root");
      const kept = remember(root);
      root.querySelector("main > .gdl-bar").replaceWith(bar());
      restore(root, kept);
      shellKey = JSON.stringify(store.state.session?.launcher);
    }
  });
}

/** Selects a destination from the session's startup rule, with an active job first. */
export function route(session) {
  if (session.job) return "w3";
  if (session.hint === "afterUpdate") return "w4";
  if (session.hint === "gameStopped") return "w15a";
  switch (session.start.mode) {
    case "install": return "w1";
    case "recover": return "w13";
    case "invalid":
    case "otherInstallerFolder": return "w14";
    default: return "w5";
  }
}

/** Begins with the native startup decision after snapshot and event reconciliation. */
export function start(session) {
  go(route(session), {}, false);
}

/** Opens a page; a same-page visit only renders when its declared views changed. */
export function go(id, nextParams = {}, rememberHistory = true, redraw = false) {
  watch();
  const fresh = !page || page.id !== id;
  if (fresh && page && rememberHistory) store.set({ history: [...store.state.history, { id: page.id, params }] });
  params = nextParams;
  if (fresh || redraw || keyFor(id) !== readKey) render(id, fresh || redraw);
}

/** Returns to the most recent page without adding another history entry. */
export function back() {
  const previous = store.state.history.at(-1);
  if (!previous) return;
  store.set({ history: store.state.history.slice(0, -1) });
  go(previous.id, previous.params, false);
}

/** The rendered page, including the focus target and the bar's navigation choice. */
export function current() { return page; }

function live(id, key, args, text = null) {
  const node = document.getElementById(id);
  clearTimeout(liveTasks.get(id));
  node.replaceChildren();
  liveTasks.set(id, setTimeout(() => text === null ? say(node, key, args) : setText(node, text), 0));
}

/** Announces status in a fresh task so repeated wording is spoken again. */
export function announce(key, args = {}) { live("gdl-live", key, args); }

/** Announces a refusal in the assertive live region without a browser dialog. */
function announceAlert(key, args = {}, text = null) { live("gdl-alert", key, args, text); }
export { announceAlert as alert };
