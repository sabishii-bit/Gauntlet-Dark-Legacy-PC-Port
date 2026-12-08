/** Offers a fresh installation from the welcome scroll. */

import { el } from "../dom.js";
import * as ipc from "../ipc.js";
import * as store from "../store.js";
import * as router from "../router.js";
import { SHEET } from "../art.js";
import { word } from "../components/word.js";
import { item } from "../components/item.js";
import { stack } from "../components/stack.js";
import { errorBlock } from "../components/error.js";

/** Only welcome's inputs can replace its nodes; jobs and the bar's launcher metadata cannot. */
export function reads(state) {
  return [state.session?.start.path, state.session?.start.suggested, state.session?.startedBy];
}

/** Builds the welcome choices without starting native work until a player asks. */
export function render({ session, bridge = ipc }) {
  let active = true;
  let pending = false;
  const body = el("section", { class: "gdl-w1" });
  const title = el("h1", { id: "w1-title", class: "gdl-w1-title gdl-floor" }, [
    word("page.w1.title.top", { tag: "span", className: "gdl-w1-top", floor: false, size: 64 }), " ",
    word("page.w1.title.bottom", { tag: "span", className: "gdl-w1-bottom", floor: false, size: 34 }),
  ]);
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
      retry, chooseFolder, useDefaultFolder: () => install(null),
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

  // Install's own Change... chooses the folder; opening it plainly would retry the default that failed.
  function chooseFolder() {
    if (!pending && valid()) router.go("w2", { action: "chooseFolder" });
  }

  const installButton = item("page.w1.install", { selected: true, size: 40,
    className: "gdl-w1-install", focus: "install", onActivate: () => install(
      session.startedBy === "directory" ? session.start.path : session.start.suggested) });
  const choices = stack([installButton], { className: "gdl-w1-choices" });
  body.append(title, choices, problems);
  return { id: "w1", name: "page.w1.name", head: "none", sheet: SHEET.w1,
    body, focus: title,
    mount() {
      return () => { active = false; };
    },
  };
}
