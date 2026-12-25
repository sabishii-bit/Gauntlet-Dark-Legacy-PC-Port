/** Says what a completed installation holds, line by line, beside its notices and Play. */

import * as ipc from "../ipc.js";
import * as router from "../router.js";
import { A, el, say } from "../dom.js";
import { SHEET } from "../art.js";
import { word } from "../components/word.js";
import { item } from "../components/item.js";
import { stack } from "../components/stack.js";
import { notice } from "../components/notice.js";
import { mark } from "../components/marks.js";
import { stateMark } from "../components/card.js";
import { toggle } from "../components/toggle.js";
import { typedArguments } from "../components/error.js";
import { createController, errors } from "./w5.js";

const EXPANSIONS = Object.freeze(["n64", "dreamcast"]);
const BASE_RESULTS = Object.freeze(["installed", "updated", "alreadyCurrent"]);

let owner = null;
let ownerBridge = null;
let ownerChecking = null;

/** The game's own result: an expansion added after an install leaves the install's in what followed it. */
function resultOf(state) {
  const latest = state.result ?? state.job?.finished?.result;
  return BASE_RESULTS.includes(latest?.kind) ? latest : state.install.follow?.result ?? latest;
}

/** One line of what the installation holds: a mark, its name, and its state when that is not plainly there. */
function held(kind, key, args = {}, stampKey = null) {
  const line = el("li", { class: "gdl-ready-line gdl-ink" }, [mark(kind), say(el("span"), key, args)]);
  if (stampKey) line.append(say(el("span", { class: "gdl-ready-stamp gdl-small" }), stampKey));
  return line;
}

/** Completion notices stay independent of unrelated feed or job progress updates. */
export function reads(state) {
  return [resultOf(state), state.folder, state.game, state.session?.hint,
    state.session?.start.inspection.installation?.version, state.ui.locate, owner?.snapshot(),
    state.cards, state.cardsFolder, state.install.follow, state.session?.expansionsShown];
}

/** Reopens the completed job's folder once, since its old view may still be uninstalled. */
export function render(state) {
  const { session, folder, game, cards, cardsFolder, install, bridge = ipc, navigate = router.go,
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
  const platform = session.launcher.platform;
  const lines = el("ul", { id: "w4-held", class: "gdl-ready-lines gdl-floor", role: "list" }, held("tick", "page.w4.line.game"));
  if (session.expansionsShown && cardsFolder === path) for (const expansion of EXPANSIONS) {
    const card = cards?.find(view => view.expansion === expansion);
    if (card) lines.append(held(stateMark(card.state), "page.w4.line.expansion", { expansion: A.value("expansion", expansion) },
      card.state === "on" ? null : `card.state.${card.state}.stamp`));
  }
  body.append(lines);
  // What the install was to do after the game and could not, each with its reason.
  const failures = install?.follow?.folder === path ? install.follow.failures : {};
  for (const [name, error] of Object.entries(failures)) {
    const args = typedArguments(error, platform);
    body.append(el("p", { id: `w4-${name}-failed`, class: "gdl-ink gdl-small gdl-floor" }, [
      name === "automatic" ? say(el("span"), "page.w4.automaticNotSet")
        : say(el("span"), "page.w4.notAdded", { expansion: A.value("expansion", name) }), " ",
      say(el("span"), [`error.${error.code}.${error.rule}.title`, `error.${error.code}.title`], args)]));
  }
  const automatic = local.ready && folder.path === path ? folder.automaticUpdates : null;
  if (automatic) body.append(toggle("page.w5.automatic", { checked: automatic.on, waiting: !automatic.canChange,
    busy: local.settings, reasonKey: "page.w5.automatic.locked", focus: "w4-automatic",
    onChange: on => controller.automatic(on) }));
  const failure = errors(controller, body, "w4-error", platform);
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
  choices.push(item("common.close", { focus: "w4-close", onActivate: () => controller.requestClose() }));
  body.append(stack(choices));
  if (isRunning) body.append(say(el("p", { id: "w4-running", class: "gdl-small gdl-ink gdl-floor" }), "page.w5.gameRunning"));
  return { id: "w4", name: "page.w4.name", head: "none", sheet: SHEET.reading, body, focus: title,
    mount() { void controller.start(); },
    leave() { controller.dispose(); },
  };
}
