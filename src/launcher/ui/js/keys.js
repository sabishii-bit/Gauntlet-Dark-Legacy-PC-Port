/** Stops browser navigation and browser chrome from replacing the launcher page. */

const BROWSER_KEYS = new Set(["F3", "F5", "F7", "F12", "BrowserBack", "BrowserForward", "BrowserRefresh"]);
const CONTROL_KEYS = new Set(["r", "p", "f", "g", "u", "s", "o", "n", "h", "j"]);
const INSPECT_KEYS = new Set(["i", "j", "c"]);
let remove = null;

/** Installs one capturing keyboard guard and returns its cleanup function. */
export function install() {
  if (remove) return remove;
  const keydown = event => {
    const key = event.key.toLowerCase();
    if (BROWSER_KEYS.has(event.key)
        || (event.ctrlKey && CONTROL_KEYS.has(key))
        || (event.ctrlKey && event.shiftKey && INSPECT_KEYS.has(key))
        || (event.altKey && ["ArrowLeft", "ArrowRight"].includes(event.key))) event.preventDefault();
  };
  const contextmenu = event => event.preventDefault();
  const mouseup = event => { if (event.button === 3 || event.button === 4) event.preventDefault(); };
  window.addEventListener("keydown", keydown, true);
  window.addEventListener("contextmenu", contextmenu, true);
  window.addEventListener("mouseup", mouseup, true);
  remove = () => {
    window.removeEventListener("keydown", keydown, true);
    window.removeEventListener("contextmenu", contextmenu, true);
    window.removeEventListener("mouseup", mouseup, true);
    remove = null;
  };
  return remove;
}
