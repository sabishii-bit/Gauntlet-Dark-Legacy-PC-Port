/** Renders the shared shell, retaining the reader's place when its views change. */

import { el, say, setText, A } from "./dom.js";
import * as strings from "./strings.js";
import * as store from "./store.js";
import { sheetFor } from "./art.js";

const pages = new Map();
const liveTasks = new Map();
let page = null;
let params = {};
let readKey = null;
let shellKey = null;
let unsubscribe = null;
let unmount = null;

/** Registers a statically imported page with the views that control its rendering. */
export function register(id, module) {
  if (pages.has(id)) throw new TypeError("A page is already registered");
  pages.set(id, module);
  return () => pages.delete(id);
}

function shellPage(id) {
  const heading = say(el("h1", { id: `${id}-title`, tabindex: "-1", class: "gdl-floor gdl-ink gdl-shell-title" }), `page.${id}.name`);
  return { id, name: `page.${id}.name`, head: "none", sheet: sheetFor(id, store.state),
    body: heading, focus: heading, bare: id === "w1" };
}

function moduleFor(id) {
  return pages.get(id) ?? { reads: state => [state.folder, state.install, state.ui], render: () => shellPage(id) };
}

function keyFor(id, state = store.state) {
  return JSON.stringify([moduleFor(id).reads(state), params]);
}

function barButton(key, focus, action) {
  const button = say(el("button", { type: "button", class: "gdl-dark", "data-focus": focus }), key);
  button.addEventListener("click", action);
  return button;
}

function header() {
  if (page.bare) return el("div", { class: "gdl-spacer", "aria-hidden": "true" });
  if (page.head === "home") return page.header();
  const head = el("header", { class: "gdl-head" }, say(el("span", { class: "gdl-wordmark" }), "common.wordmark"));
  if (page.head === "back") head.append(barButton("common.back", "back", page.back ?? back));
  return head;
}

function footer() {
  const foot = el("footer", { class: "gdl-foot" });
  foot.append(barButton("common.about", "about", () => go("w17")));
  if (strings.meta.draft || strings.usedKeys().some(key => strings.meta.held.includes(key))) {
    foot.append(say(el("span", { class: "gdl-bar-print gdl-draft" }), "common.draft"));
  }
  foot.append(say(el("span", { class: "gdl-bar-print gdl-version" }), "common.launcherVersion",
    { version: A.version(store.state.session?.launcher.version ?? "") }));
  return foot;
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

function focusPage() {
  const heading = document.querySelector("#gdl-root h1");
  const style = heading ? getComputedStyle(heading) : null;
  const target = heading && !heading.hidden && !heading.classList.contains("gdl-sr")
    && style.display !== "none" && style.visibility !== "hidden"
    ? heading : page.focus;
  target?.focus({ preventScroll: true });
}

function render(id, fresh) {
  const root = document.getElementById("gdl-root");
  const kept = fresh ? null : remember(root);
  if (fresh) page?.leave?.();
  unmount?.();
  unmount = null;
  strings.resetUsed();
  page = moduleFor(id).render({ ...store.state, params, act: store.act });
  root.classList.toggle("gdl-bare", Boolean(page.bare));
  let main = root.querySelector("main.gdl-scroll");
  let scroller;
  if (fresh || !main) {
    const art = el("div", { class: "gdl-art", "aria-hidden": "true" }, [
      el("div", { class: "gdl-sheet" }), el("div", { class: "gdl-lip" }), el("div", { class: "gdl-roll" }),
    ]);
    scroller = el("div", { class: "gdl-scroller", "data-focus": "scroller" });
    main = el("main", {}, [art, scroller]);
    root.replaceChildren(header(), main, footer());
  } else {
    scroller = main.querySelector(".gdl-scroller");
  }
  main.className = `gdl-scroll ${page.sheet ?? sheetFor(id, store.state)}`;
  main.classList.toggle("gdl-has-acts", Boolean(page.acts));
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
  if (retainedCopy) scroller.append(retainedCopy);
  main.querySelector(":scope > .gdl-acts")?.remove();
  if (page.acts) main.append(el("div", { class: "gdl-acts" }, page.acts));
  root.firstElementChild.replaceWith(header());
  root.querySelector(":scope > footer").replaceWith(footer());
  document.title = strings.resolve(strings.pick("window.title"));
  readKey = keyFor(id);
  shellKey = JSON.stringify(store.state.session?.launcher);
  if (kept) restore(root, kept);
  else { focusPage(); announce(page.name); }
  unmount = page.mount?.() ?? null;
}

function watch() {
  if (unsubscribe) return;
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
      root.querySelector(":scope > footer").replaceWith(footer());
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

/** The rendered page, including the focus target and header's navigation choice. */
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
