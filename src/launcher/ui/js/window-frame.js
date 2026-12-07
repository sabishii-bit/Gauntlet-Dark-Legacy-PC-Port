/** Moves the window by its top fold and offers Minimise and Close from it. */

import * as ipc from "./ipc.js";
import * as store from "./store.js";
import { el, say } from "./dom.js";
import { typedArguments } from "./components/error.js";

/** The gap, in CSS px, kept between the menu and the sheet's top and bottom when it is placed. */
const MENU_EDGE = 8;

/** The open menu, the control focus returns to, and the listener that closes it on a press elsewhere. */
let shown = null;

/** Asks the window for one of its commands; a refusal is announced, never left to the page. */
async function ask(request, report) {
  try {
    await request();
  } catch (error) {
    const value = error?.code ? error : { code: "internal", rule: "refused", args: {} };
    report?.([`error.${value.code}.${value.rule}.title`, `error.${value.code}.title`],
      typedArguments(value, store.state.session?.launcher.platform));
  }
}

function menuItem(key, focus, request, report) {
  const button = el("button", { type: "button", class: "gdl-menu-item", role: "menuitem", tabindex: "-1",
    "data-focus": focus }, say(el("span"), key));
  button.addEventListener("click", () => {
    closeWindowMenu();
    void ask(request, report);
  });
  return button;
}

/** Places the menu at a point, keeping its whole box on the paper: across, between the bar's ends,
 *  which stand inside the sheet's torn edges; down, inside the scroll's content box, which is the
 *  sheet's place and which forced colours keep when they hide the art. */
function place(menu, point) {
  const main = document.querySelector("#gdl-root > main");
  const bar = main?.querySelector(":scope > .gdl-bar")?.getBoundingClientRect();
  if (!bar?.width) return;
  const sheet = main.getBoundingClientRect();
  const style = getComputedStyle(main);
  const box = menu.getBoundingClientRect();
  const within = (value, low, high) => Math.max(low, Math.min(value, high));
  const x = within(point.x, bar.left, bar.right - box.width);
  const y = within(point.y, sheet.top + parseFloat(style.paddingTop) + MENU_EDGE,
    sheet.bottom - parseFloat(style.paddingBottom) - MENU_EDGE - box.height);
  menu.style.setProperty("--menu-x", `${x}px`);
  menu.style.setProperty("--menu-y", `${y}px`);
}

/** Binds the fold of `main`: a primary press asks to move the window, a context menu opens the menu. */
export function bindFold(main, { bridge = ipc, report = null } = {}) {
  const fold = main.querySelector(":scope > .gdl-fold");
  // A secondary press takes focus off the page before its context menu arrives, so the control that
  // had it is kept from the press for the menu to return to.
  let pressedFrom = null;
  fold.addEventListener("pointerdown", event => {
    if (event.button === 2) {
      pressedFrom = document.activeElement;
      return;
    }
    if (event.button !== 0 || !event.isPrimary) return;
    // The press is the system's from here: no focus change and no text selection on the page.
    event.preventDefault();
    void ask(() => bridge.call("window_drag"), report);
  });
  fold.addEventListener("contextmenu", event => {
    event.preventDefault();
    const returnTo = pressedFrom;
    pressedFrom = null;
    openWindowMenu({ x: event.clientX, y: event.clientY }, { bridge, report, returnTo });
  });
}

/** Opens the window menu at a point, or at the fold for the keyboard; focus returns where it was,
 *  or to `returnTo` when given. It answers whether the menu opened: never while a dialog holds the page. */
export function openWindowMenu(point = null, { bridge = ipc, report = null, returnTo: given = null } = {}) {
  const root = document.getElementById("gdl-root");
  const fold = root?.querySelector(":scope > main > .gdl-fold");
  if (!fold || document.querySelector("dialog[open]")) return false;
  const returnTo = shown?.returnTo ?? (given?.isConnected ? given : document.activeElement);
  if (shown) {
    window.removeEventListener("pointerdown", shown.outside, true);
    shown.menu.remove();
  }
  const menu = el("div", { class: "gdl-window-menu", role: "menu",
    "aria-label": say(el("span"), "window.menu.label").textContent }, [
    menuItem("window.menu.minimise", "window-minimise", () => bridge.call("window_minimize"), report),
    menuItem("common.close", "window-close", () => bridge.call("window_close"), report),
  ]);
  const outside = event => { if (!menu.contains(event.target)) closeWindowMenu(); };
  shown = { menu, returnTo, outside };
  root.append(menu);
  const edge = fold.getBoundingClientRect();
  place(menu, point ?? { x: edge.left, y: edge.top + edge.height / 2 });
  window.addEventListener("pointerdown", outside, true);
  menu.querySelector('[role="menuitem"]').focus({ preventScroll: true });
  return true;
}

/** Closes the menu if it is open, returning focus; it answers whether one was open. */
export function closeWindowMenu() {
  if (!shown) return false;
  const { menu, returnTo, outside } = shown;
  shown = null;
  window.removeEventListener("pointerdown", outside, true);
  menu.remove();
  if (returnTo?.isConnected) returnTo.focus({ preventScroll: true });
  return true;
}
