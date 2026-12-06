/** Keeps navigation, disclosures, the window menu and text size under the launcher's keyboard rules. */

import * as ipc from "./ipc.js";
import * as store from "./store.js";
import * as router from "./router.js";
import { typedArguments } from "./components/error.js";
import { closeWindowMenu, openWindowMenu } from "./window-frame.js";

const BROWSER_KEYS = new Set(["F3", "F5", "F7", "F12", "BrowserBack", "BrowserForward", "BrowserRefresh"]);
const CONTROL_KEYS = new Set(["r", "p", "f", "g", "u", "s", "o", "n", "h", "j"]);
const INSPECT_KEYS = new Set(["i", "j", "c"]);
/** Keys that move within the window menu: to the next or previous item, round its ends, or to an end. */
const MENU_KEYS = new Set(["ArrowUp", "ArrowDown", "Home", "End"]);
let remove = null;

/** Hidden engines still have focus; visibility must not depend on a layout rectangle. */
function available(node) {
  for (let parent = node; parent; parent = parent.parentElement) {
    const style = getComputedStyle(parent);
    if (parent.hidden || parent.inert || parent.getAttribute("aria-hidden") === "true"
        || style.display === "none" || ["hidden", "collapse"].includes(style.visibility)) return false;
  }
  return !node.disabled;
}

/** The ContextMenu key, Shift+F10 and Alt+Space ask for the window menu, as the fold's right-click does. */
function asksForMenu(event) {
  if (event.ctrlKey || event.metaKey) return false;
  return (event.key === "ContextMenu" && !event.altKey) || (event.shiftKey && !event.altKey && event.key === "F10")
    || (event.altKey && !event.shiftKey && event.key === " ");
}

/** Moves focus among the open window menu's items, wrapping round its ends. */
function moveInMenu(event, menu) {
  const items = [...menu.querySelectorAll('[role="menuitem"]')].filter(available);
  const index = items.indexOf(document.activeElement);
  const next = event.key === "Home" ? 0 : event.key === "End" ? items.length - 1
    : (index + (event.key === "ArrowUp" ? -1 : 1) + items.length) % items.length;
  items[next]?.focus();
}

function escape() {
  // An open window menu takes Escape alone: no disclosure closes and the page does not go back.
  if (closeWindowMenu()) return;
  const modal = [...document.querySelectorAll("dialog[open]")].at(-1);
  if (modal) {
    // The dialog owns both the safe callback and restoration of its caller's focus.
    modal.dispatchEvent(new Event("cancel", { cancelable: true }));
    return;
  }
  const details = [...document.querySelectorAll('.gdl-details[aria-expanded="true"]')].filter(available);
  const focused = document.activeElement;
  const disclosure = details.find(node => node === focused
    || document.getElementById(node.getAttribute("aria-controls"))?.contains(focused)) ?? details[0];
  if (disclosure) {
    disclosure.focus({ preventScroll: true });
    disclosure.click();
    return;
  }
  const page = router.current();
  if (page?.head === "back") (page.back ?? router.back)();
}

/** Installs one capture listener and returns its teardown; native buttons own activation. */
export function install({ bridge = ipc, announce = router.announce, alert: announceError = router.alert } = {}) {
  if (remove) return remove;
  let active = true;
  let resizing = Promise.resolve();

  async function resize(key) {
    const prefs = store.state.session?.prefs;
    if (!active || !prefs) return;
    const index = prefs.textSizes.indexOf(prefs.textSize);
    const next = key === "0" ? 0 : index + (key === "-" ? -1 : 1);
    if (index < 0 || next < 0 || next >= prefs.textSizes.length || next === index) return;
    try {
      const returned = await bridge.call("prefs_set", { patch: { textSize: prefs.textSizes[next] } });
      if (!active) return;
      document.documentElement.style.setProperty("--z", String(returned.textSize));
      store.set({ session: { ...store.state.session, prefs: returned },
        ui: { ...store.state.ui, textSizeNotKept: returned.readOnly } });
      if (returned.readOnly) announce("common.textSizeNotKept");
    } catch (error) {
      if (!active) return;
      const value = error?.code ? error : { code: "internal", rule: "refused", args: {} };
      announceError([`error.${value.code}.${value.rule}.title`, `error.${value.code}.title`],
        typedArguments(value, store.state.session?.launcher.platform));
    }
  }

  const keydown = event => {
    const key = event.key.toLowerCase();
    if (BROWSER_KEYS.has(event.key)
        || (event.ctrlKey && CONTROL_KEYS.has(key))
        || (event.ctrlKey && event.shiftKey && INSPECT_KEYS.has(key))
        || (event.altKey && ["ArrowLeft", "ArrowRight"].includes(event.key))) {
      event.preventDefault();
      return;
    }
    if (event.defaultPrevented || event.isComposing) return;
    if (asksForMenu(event)) {
      if (openWindowMenu(null, { bridge, report: announceError })) event.preventDefault();
      return;
    }
    if (event.key === "Tab" && !event.ctrlKey && !event.altKey && !event.metaKey && closeWindowMenu()) {
      event.preventDefault();
      return;
    }
    if (event.ctrlKey && !event.altKey && !event.metaKey && ["+", "=", "-", "0"].includes(key)) {
      event.preventDefault();
      // Repeated keys step from each confirmed reply, with only one write in flight.
      resizing = resizing.then(() => resize(key));
      return;
    }
    if (event.ctrlKey && !event.altKey && !event.metaKey && ["PageUp", "PageDown"].includes(event.key)) {
      const page = router.current();
      const ribbon = document.querySelector(".gdl-bar .gdl-nav");
      if (!document.querySelector("dialog[open]") && ribbon && available(ribbon)
          && ["w5", "w6"].includes(page?.id)) {
        const next = ribbon.querySelector(`[data-focus="${page.id === "w5" ? "nav-expansions" : "nav-play"}"]`);
        if (next && available(next)) { event.preventDefault(); next.click(); }
      }
      return;
    }
    if (event.ctrlKey || event.altKey || event.metaKey || event.shiftKey) return;
    if (event.key === "Escape") {
      event.preventDefault();
      escape();
      return;
    }
    const menu = document.activeElement?.closest?.(".gdl-window-menu");
    if (menu && MENU_KEYS.has(event.key)) {
      event.preventDefault();
      moveInMenu(event, menu);
      return;
    }
    if (["ArrowUp", "ArrowLeft", "ArrowDown", "ArrowRight"].includes(event.key)) {
      const focused = document.activeElement;
      const group = focused?.closest(".gdl-stack");
      if (!group) return;
      const items = [...group.querySelectorAll("button")]
        .filter(node => node.closest(".gdl-stack") === group && available(node));
      const index = items.indexOf(focused);
      if (index < 0) return;
      event.preventDefault();
      const next = index + (["ArrowUp", "ArrowLeft"].includes(event.key) ? -1 : 1);
      items[next]?.focus();
    }
  };
  // The browser's menu never opens; the top fold's own listener offers the window menu after this one.
  const contextmenu = event => event.preventDefault();
  const mouseup = event => { if (event.button === 3 || event.button === 4) event.preventDefault(); };
  window.addEventListener("keydown", keydown, true);
  window.addEventListener("contextmenu", contextmenu, true);
  window.addEventListener("mouseup", mouseup, true);
  remove = () => {
    if (!active) return;
    active = false;
    window.removeEventListener("keydown", keydown, true);
    window.removeEventListener("contextmenu", contextmenu, true);
    window.removeEventListener("mouseup", mouseup, true);
    remove = null;
  };
  return remove;
}
