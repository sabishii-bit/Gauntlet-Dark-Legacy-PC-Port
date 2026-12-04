/** Loads the words and joins the native session only after its listeners are ready. */

import * as ipc from "./ipc.js";
import * as strings from "./strings.js";
import * as store from "./store.js";
import * as router from "./router.js";
import * as keys from "./keys.js";
import * as check from "./check.js";
import * as marble from "./marble.js";
import * as w1 from "./pages/w1.js";
import * as w2 from "./pages/w2.js";
import * as w3 from "./pages/w3.js";
import * as w4 from "./pages/w4.js";
import * as w5 from "./pages/w5.js";
import * as w6 from "./pages/w6.js";
import * as w7 from "./pages/w7.js";
import * as w8 from "./pages/w8.js";
import * as w13 from "./pages/w13.js";
import * as w14 from "./pages/w14.js";
import * as w15a from "./pages/w15a.js";
import * as w17 from "./pages/w17.js";

router.register("w1", w1);
router.register("w2", w2);
router.register("w3", w3);
router.register("w4", w4);
router.register("w5", w5);
router.register("w6", w6);
router.register("w7", w7);
router.register("w8", w8);
router.register("w13", w13);
router.register("w14", w14);
router.register("w15a", w15a);
router.register("w17", w17);

const FONT_WAIT = 1_000;
const SNAPSHOT_ATTEMPTS = 3;
const REFRESH_PAGES = new Set(["w5", "w6", "w14"]);

/** Waits for the three covered samples without depending on layout or a frame. */
export async function fontsReady(fonts = document.fonts) {
  let timer;
  try {
    await Promise.race([
      Promise.allSettled(Object.entries(check.FONT_SAMPLES).map(([face, sample]) => fonts.load(`16px "${face}"`, sample))),
      new Promise(resolve => { timer = setTimeout(resolve, FONT_WAIT); }),
    ]);
  } finally { clearTimeout(timer); }
}

function dispatch(name, payload, bridge = ipc) {
  store.event(name, payload);
  if (name === "install-changed" && payload.path === store.state.folder?.path) {
    void store.refreshFolder(router.current()?.id === "w14", bridge).catch(error => console.error(error));
  }
  if (name === "game-state" && payload.state === "exited" && payload.exit?.unexpected
      && (!store.state.job || store.state.job.finished) && router.current()) router.go("w15a");
}

/** Starts the page; injected boundaries let checks replay startup without native work. */
export async function start({ bridge = ipc, loadWords = strings.load, waitFonts = fontsReady, waitMarble = marble.ready,
  checking = Boolean(window.__GDL_CHECK__ || window.__GDL_PREVIEW__) } = {}) {
  await loadWords();
  keys.install();
  if (checking) {
    bridge.stubbed(true);
    check.install();
    await waitMarble();
    await waitFonts();
    window.dispatchEvent(new Event("gdl:ready"));
    return () => {};
  }
  let reading = true;
  const pending = [];
  const unlisten = [];
  const receive = name => payload => {
    if (reading) pending.push({ name, payload });
    else dispatch(name, payload, bridge);
  };
  const focused = () => {
    if (REFRESH_PAGES.has(router.current()?.id)) {
      void store.refreshFolder(router.current().id === "w14", bridge).catch(error => console.error(error));
    }
  };
  const stop = () => {
    for (const remove of unlisten) remove();
    window.removeEventListener("focus", focused);
  };
  try {
    unlisten.push(await bridge.listen("install-changed", receive("install-changed")));
    unlisten.push(await bridge.listen("update-status", receive("update-status")));
    unlisten.push(await bridge.listen("game-state", receive("game-state")));
    unlisten.push(await bridge.listen("open-paths", receive("open-paths")));
    unlisten.push(await bridge.listen("newer-launcher", receive("newer-launcher")));
    unlisten.push(await bridge.listen("closing", receive("closing")));
    unlisten.push(await bridge.listen("tauri://drag-enter", receive("tauri://drag-enter")));
    unlisten.push(await bridge.listen("tauri://drag-over", receive("tauri://drag-over")));
    unlisten.push(await bridge.listen("tauri://drag-drop", receive("tauri://drag-drop")));
    unlisten.push(await bridge.listen("tauri://drag-leave", receive("tauri://drag-leave")));
    let refused = null;
    for (let attempt = 0; attempt < SNAPSHOT_ATTEMPTS; attempt += 1) {
      const session = await bridge.call("session_open");
      if (refused && refused.jobId === session.job?.jobId) throw refused.error;
      store.seed(session);
      if (!session.job) break;
      const jobId = session.job.jobId;
      const events = bridge.channel(event => store.jobEvent(event, jobId));
      let attached;
      try { attached = await bridge.call("job_attach", { jobId, events }); }
      catch (error) {
        // A completed job can disappear between the snapshot and attachment.
        // A refusal for a job that still exists must remain a refusal.
        refused = { jobId, error };
        attached = { attached: false };
      }
      if (attached.attached) break;
      if (attempt === SNAPSHOT_ATTEMPTS - 1) throw refused?.error ?? new Error("The running job changed during each session read");
    }
    await waitMarble();
    // Forwarded paths are not part of a later snapshot; keep them across a re-read.
    for (const event of pending) store.event(event.name, event.payload);
    reading = false;
    const session = { ...store.state.session, start: store.state.folder, game: store.state.game };
    if (store.state.game?.state === "exited" && store.state.game.exit?.unexpected) session.hint = "gameStopped";
    document.documentElement.style.setProperty("--z", String(session.prefs.textSize));
    // Recovery keeps its progress and report together, including an attachment replay.
    if (store.state.job?.kind === "recover") router.go("w13", {}, false);
    else router.start(session);
    window.addEventListener("focus", focused);
    for (const event of pending) {
      if (event.name === "install-changed") dispatch(event.name, event.payload, bridge);
    }
    await waitFonts();
    await bridge.call("ui_ready");
    return stop;
  } catch (error) { stop(); throw error; }
}

void start().catch(error => console.error(error));
