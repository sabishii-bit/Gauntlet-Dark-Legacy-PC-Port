/** Keeps a completed installation's notices beside its saves, settings and Play. */

import * as ipc from "../ipc.js";
import * as router from "../router.js";
import { A, el, say } from "../dom.js";
import { SHEET } from "../art.js";
import { word } from "../components/word.js";
import { item } from "../components/item.js";
import { stack } from "../components/stack.js";
import { notice } from "../components/notice.js";
import { rows } from "../components/rows.js";
import { createController, errors } from "./w5.js";

let owner = null;
let ownerBridge = null;
let ownerChecking = null;

function resultOf(state) { return state.result ?? state.job?.finished?.result; }

/** Completion notices stay independent of unrelated feed or job progress updates. */
export function reads(state) {
  return [resultOf(state), state.folder, state.game, state.session?.hint,
    state.session?.start.inspection.installation?.version, state.ui.locate, owner?.snapshot()];
}

/** Reopens the completed job's folder once, since its old view may still be uninstalled. */
export function render(state) {
  const { session, folder, game, bridge = ipc, navigate = router.go,
    checking = Boolean(window.__GDL_CHECK__ || window.__GDL_PREVIEW__) } = state;
  const result = resultOf(state);
  const path = result?.folder ?? folder.path;
  if (!owner?.current() || owner.path !== path || ownerBridge !== bridge || ownerChecking !== checking) {
    owner?.dispose();
    owner = createController({ bridge, navigate, checking, ready: true, path });
    ownerBridge = bridge;
    ownerChecking = checking;
  }
  const controller = owner;
  const local = controller.snapshot();
  const body = el("div", { class: "gdl-w4" });
  const title = word("page.w4.title", { tag: "h1", id: "w4-title", className: "gdl-title", size: 42 });
  const installed = result?.kind === "installed";
  const version = result?.version ?? result?.to ?? session.start.inspection.installation?.version ?? "";
  body.append(title, say(el("p", { class: "gdl-body gdl-ink gdl-floor" }),
    installed ? "page.w4.installed" : "page.w4.updated", { version: A.version(version) }));
  for (const [index, view] of (result?.notices ?? []).entries()) {
    const id = `w4-notice-${index}`;
    body.append(notice(view, { id, detailsOpen: controller.details(id), onDetails: open => controller.remember(id, open) }));
  }
  const locations = local.ready && folder.path === path ? folder.folders : null;
  body.append(word("page.w4.where", { id: "w4-where", className: "gdl-heading-big", size: 46 }),
    rows([
      { key: "page.w4.saves", labelKey: "page.w4.openSaves", kind: "saves", path: locations?.saves, focus: "w4-open-saves" },
      { key: "page.w4.settings", labelKey: "page.w4.openSettings", kind: "settings", path: locations?.settings, focus: "w4-open-settings" },
    ], { onOpen: kind => controller.openLocation(kind) }));
  const failure = errors(controller, body, "w4-error", session.launcher.platform);
  if (failure) body.append(failure);
  const isRunning = game?.state === "running";
  const choices = [];
  if (local.ready && folder.canPlay && folder.path === path) {
    const play = item("common.play", { selected: !local.error?.actions?.length, focus: "w4-play",
      waiting: isRunning, describedBy: isRunning ? "w4-running" : null, onActivate: () => controller.play() });
    play.setAttribute("aria-busy", String(local.pending));
    choices.push(play);
  }
  choices.push(item("page.w4.openFolder", { focus: "w4-open-folder", onActivate: () => controller.openLocation("gameFolder") }));
  body.append(stack(choices));
  if (isRunning) body.append(say(el("p", { id: "w4-running", class: "gdl-small gdl-ink gdl-floor" }), "page.w5.gameRunning"));
  return { id: "w4", name: "page.w4.name", head: "none", sheet: SHEET.reading, body, focus: title,
    mount() { void controller.start(); },
    leave() { controller.dispose(); },
  };
}
