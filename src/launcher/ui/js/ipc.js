/** Keeps native calls, ordered channels and event envelopes at one boundary. */

/** Native work has a bound; a player choosing a file does not. */
export const COMMAND_WAIT = 120_000;
const DIALOG_COMMANDS = new Set(["pick_source", "pick_folder", "pick_mod_folder", "install_locate"]);
const CHECK_COMMANDS = new Set(["prefs_set", "selfcheck_states"]);
/** The window's own commands: a preview's window is moved, minimised and closed like any other, while
 *  the hidden check only records them. */
const FRAME_COMMANDS = new Set(["window_minimize", "window_close", "window_drag"]);
let checking = false;
const recorded = [];

function refusal(error, rule = "refused") {
  if (error && typeof error === "object" && typeof error.code === "string"
      && typeof error.rule === "string" && error.args && Array.isArray(error.actions)) return error;
  return { code: "internal", rule, args: {}, actions: ["copyDetails"], detail: String(error) };
}

/** A preview names the state it shows; the self-check marks every isolated start, previews too. */
function previewing() {
  return typeof window.__GDL_PREVIEW__ === "string";
}

/** Calls native code, preserving structured refusals and bounding unanswered work. */
export async function call(name, args = {}) {
  if (checking) {
    recorded.push({ name, args });
    if (!CHECK_COMMANDS.has(name) && !(FRAME_COMMANDS.has(name) && previewing())) return null;
  }
  let timer;
  try {
    const answer = Promise.resolve().then(() => window.__TAURI__.core.invoke(name, args));
    if (DIALOG_COMMANDS.has(name)) return await answer;
    const deadline = new Promise((_, reject) => {
      timer = setTimeout(() => reject(refusal(name, "noAnswer")), COMMAND_WAIT);
    });
    return await Promise.race([answer, deadline]);
  } catch (error) {
    throw refusal(error);
  } finally {
    clearTimeout(timer);
  }
}

/** Builds an ordered channel; check-mode replays need no native channel. */
export function channel(onEvent) {
  const result = checking ? {} : new window.__TAURI__.core.Channel();
  result.onmessage = onEvent;
  return result;
}

/** Installs a listener and exposes only its wire payload to the page. */
export async function listen(name, handler) {
  return window.__TAURI__.event.listen(name, event => handler(event.payload));
}

/** Restricts check and preview calls, resetting their call record on entry. */
export function stubbed(on) {
  checking = on;
  recorded.length = 0;
}

/** Returns a snapshot so page checks can prove a rendered state caused no native work. */
export function calls() {
  return recorded.slice();
}
