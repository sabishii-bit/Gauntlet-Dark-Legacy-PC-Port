/** Offers a fresh installation or a player-chosen installation from the welcome scroll. */

import { A, el, say } from "../dom.js";
import * as ipc from "../ipc.js";
import * as store from "../store.js";
import * as router from "../router.js";
import { SHEET } from "../art.js";
import { word } from "../components/word.js";
import { item } from "../components/item.js";
import { inkLink } from "../components/bar.js";
import { stack } from "../components/stack.js";
import { dialog, showDialog } from "../components/dialog.js";
import { errorBlock } from "../components/error.js";

/** Only welcome's inputs can replace its nodes; jobs and footer metadata cannot. */
export function reads(state) {
  return [state.session?.start.path, state.session?.start.suggested, state.session?.startedBy,
    state.session?.expansionsShown, state.ui.detailsOpen, state.ui.locate, state.ui.dialog, state.confirm];
}

/** Builds the welcome choices without opening a native chooser until a player asks. */
export function render({ session, ui, confirm, bridge = ipc }) {
  let active = true;
  let pending = false;
  let modal = null;
  const body = el("section", { class: "gdl-w1" });
  const title = el("h1", { id: "w1-title", class: "gdl-w1-title gdl-floor" }, [
    word("page.w1.title.top", { tag: "span", className: "gdl-w1-top", floor: false, size: 64 }), " ",
    word("page.w1.title.bottom", { tag: "span", className: "gdl-w1-bottom", floor: false, size: 34 }),
  ]);
  const said = el("div", { id: "w1-said", class: "gdl-w1-said gdl-floor" });
  const problems = el("div", { class: "gdl-w1-problems" });
  const valid = () => active && body.isConnected;

  function failure(error, retry) {
    if (!valid()) return;
    const copyDetails = () => {
      void perform(() => store.act("copyDetails", { error, bridge, container: problems, isCurrent: valid }), copyDetails);
    };
    if (error.actions?.length) {
      for (const selected of body.querySelectorAll(".is-sel")) selected.classList.remove("is-sel");
    }
    problems.replaceChildren(errorBlock(error, { id: "w1-error", context: { actions: {
      retry, chooseFolder: locate, useDefaultFolder: () => install(null),
      copyDetails,
    } } }));
  }

  async function perform(work, retry) {
    if (pending || !valid()) return;
    pending = true;
    problems.replaceChildren();
    installButton.classList.add("is-sel");
    try { await work(); }
    catch (error) { failure(error, retry); }
    finally { pending = false; }
  }

  function install(path) {
    void perform(async () => {
      const chosen = path ?? (await bridge.call("install_default"))?.path;
      if (!valid() || !chosen) return;
      store.set({ install: { ...store.state.install, folder: chosen, status: null, plan: null } });
      router.go("w2");
    }, () => install(path));
  }

  function locate() {
    void perform(async () => {
      const located = await bridge.call("install_locate");
      if (!valid() || !located?.chosen) return;
      if (located.found) {
        store.set({ folder: located.found, ui: { ...store.state.ui, locate: null } });
        router.go(router.route({ start: located.found, job: null, hint: null }));
      } else {
        store.set({ ui: { ...store.state.ui, locate: located } });
      }
    }, locate);
  }

  let which = null;
  if (ui.locate?.chosen && !ui.locate.found) {
    said.append(say(el("p", { class: "gdl-ink gdl-small" }), "page.w1.locate.none",
      { folder: A.path(ui.locate.chosen) }));
  } else if (ui.detailsOpen) {
    const needs = say(el("p"), "page.w1.details.needs");
    which = inkLink("common.whichFiles", { focus: "which-files", onActivate: () => {
      store.set({ confirm: "which" });
    } });
    needs.append(" ", which);
    said.append(el("div", { class: "gdl-w1-details gdl-ink gdl-small" }, [needs,
      say(el("p", { class: "gdl-w1-alpha" }), "page.w1.details.alpha"),
    ]));
  } else {
    said.append(el("div", { class: "gdl-w1-lede gdl-ink gdl-body" },
      ["page.w1.lede.1", "page.w1.lede.2", "page.w1.lede.3"].map(key => say(el("p"), key))));
  }
  const installButton = item("page.w1.install", { selected: true, size: 40,
    className: "gdl-w1-install", focus: "install", onActivate: () => install(
      session.startedBy === "directory" ? session.start.path : session.start.suggested) });
  const pair = el("div", { class: "gdl-pair" }, [installButton,
    item("page.w1.installed", { className: "gdl-w1-installed", focus: "installed", onActivate: locate }),
  ]);
  const details = item("common.details", { className: "gdl-details", focus: "details",
    expanded: Boolean(ui.detailsOpen), controls: said.id, onActivate: () => {
      store.set({ ui: { ...store.state.ui, detailsOpen: !store.state.ui.detailsOpen, locate: null } });
    } });
  const choices = stack([pair, details], { className: "gdl-w1-choices" });
  if (ui.locate?.chosen && !ui.locate.found) {
    choices.append(item("page.w1.locate.installThere", { focus: "install-there",
      onActivate: () => install(ui.locate.chosen) }));
  }
  body.append(title, said, choices, problems);
  return { id: "w1", name: "page.w1.name", head: "none", bare: true, sheet: SHEET.w1,
    body, focus: title,
    mount() {
      if (confirm === "which" || ui.dialog === "which") {
        const lines = ["dialog.which.gamecube"];
        if (session.expansionsShown) lines.push("dialog.which.n64", "dialog.which.dreamcast");
        lines.push("dialog.which.never", "dialog.which.read");
        modal = dialog({ id: "which-files-dialog", title: "dialog.which.title", body: lines,
          safe: "common.close", onSafe: () => {
            if (valid()) store.set({ confirm: null, ui: { ...store.state.ui, dialog: null } });
          } });
        body.closest(".gdl").append(modal);
        showDialog(modal, which ?? details);
      }
      return () => {
        active = false;
        if (modal?.open) modal.close();
        modal?.remove();
      };
    },
  };
}
