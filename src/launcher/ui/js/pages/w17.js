/** Keeps build facts and exact licence notices together on the About scroll. */

import { A, el, say, setText } from "../dom.js";
import * as strings from "../strings.js";
import * as ipc from "../ipc.js";
import * as store from "../store.js";
import { SHEET } from "../art.js";
import { word } from "../components/word.js";
import { item } from "../components/item.js";
import { stack } from "../components/stack.js";
import { tech } from "../components/tech.js";
import { errorBlock } from "../components/error.js";

/** Font notices are embedded resources; no view can supply a fetch address. */
const FONTS = Object.freeze([
  { name: "AuntJudy", key: "page.w17.font.auntJudy", label: "page.w17.readNotice", file: "fonts/NOTICE-AuntJudy.txt" },
  { name: "MedievalSharp", key: "page.w17.font.medievalSharp", label: "page.w17.readLicence", file: "fonts/OFL-MedievalSharp.txt" },
  { name: "Almendra SC", key: "page.w17.font.almendra", label: "page.w17.readLicence", file: "fonts/OFL-AlmendraSC-Regular.txt" },
]);
/** An unavailable local resource must not leave a disclosure waiting indefinitely. */
const FONT_TEXT_WAIT = 10_000;

/** A job may continue behind About without replacing the text being read. */
export function reads(state) {
  const launcher = state.session?.launcher;
  return [launcher?.version, launcher?.commit, launcher?.platform, launcher?.webEngine,
    state.folder?.inspection.installation?.version, state.licences];
}

function line(key, args = {}) { return say(el("p", { class: "gdl-ink gdl-small gdl-floor" }), key, args); }

function engineLine(engine) {
  const line = el("p", { class: "gdl-ink gdl-small gdl-floor" });
  const parts = strings.resolve(strings.pick("page.w17.webEngine")).split("{engine}");
  line.append(setText(el("span"), parts[0]), el("span", { class: "gdl-tech" }, engine),
    setText(el("span"), parts[1] ?? ""));
  return line;
}

/** Displays supplied check views directly and reads native notices only on normal entry. */
export function render({ session, folder, licences, bridge = ipc, fetchText = fetch,
  checking = Boolean(window.__GDL_CHECK__ || window.__GDL_PREVIEW__) }) {
  let active = true;
  let linkRequest = 0;
  let loadingLicences = false;
  const aborts = new Set();
  const body = el("section", { class: "gdl-w17" });
  const valid = () => active && body.isConnected;
  const title = word("page.w17.title", { tag: "h1", id: "w17-title", className: "gdl-title", size: 42 });
  const launcher = session.launcher;
  const metadata = el("div", { class: "gdl-w17-facts" },
    line("page.w17.launcher", { version: A.version(launcher.version) }));
  if (launcher.commit) metadata.append(line("page.w17.commit", { commit: A.text(launcher.commit) }));
  if (launcher.platform) metadata.append(line("page.w17.runsOn", { platform: A.value("platform", launcher.platform) }));
  if (launcher.webEngine) metadata.append(engineLine(launcher.webEngine));
  const gameVersion = folder?.inspection.installation?.version;
  if (gameVersion) metadata.append(line("page.w17.game", { version: A.version(gameVersion) }));
  const problems = el("div", { class: "gdl-w17-problems" });

  function failure(error, target = problems, retry) {
    if (!valid()) return;
    const problem = error?.code ? error : { code: "internal", rule: "refused", args: {}, actions: [], detail: String(error) };
    if (problem.actions?.length) {
      for (const selected of body.querySelectorAll(".is-sel")) selected.classList.remove("is-sel");
    }
    const copyDetails = () => {
      void store.act("copyDetails", { error: problem, bridge, container: target, isCurrent: valid })
        .catch(error => failure(error, target, retry));
    };
    target.replaceChildren(errorBlock(problem, { id: `${target.id || "w17"}-error`,
      context: { actions: { retry, copyDetails } } }));
  }

  function openLink(id) {
    const request = ++linkRequest;
    void bridge.call("open_link", { id }).then(() => {
      if (!valid() || request !== linkRequest) return;
      problems.replaceChildren();
      selectPrimary();
    }).catch(error => {
      if (request === linkRequest) failure(error, problems, () => openLink(id));
    });
  }

  function disclosure(name, label, index, source) {
    const id = `w17-${index}-text`;
    const block = tech("", "page.w17.licenceText", { id, focus: `${index}-text`, scroll: true,
      nameArgs: { name: A.text(name) } });
    block.hidden = true;
    let loaded = false;
    let loading = false;
    const read = item("page.w17.read", { focus: `read-${index}`, labelKey: label,
      labelArgs: { name: A.text(name) }, expanded: false, controls: id, onActivate: () => {
        block.hidden = !block.hidden;
        read.setAttribute("aria-expanded", String(!block.hidden));
        if (block.hidden || loaded || loading) return;
        loading = true;
        block.setAttribute("aria-busy", "true");
        void source().then(text => {
          if (!valid()) return;
          block.replaceChildren(tech(text, "page.w17.licenceText", { focus: `${index}-text`, scroll: true,
            nameArgs: { name: A.text(name) } }).firstElementChild);
          loaded = true;
        }).catch(error => failure(error, block)).finally(() => {
          loading = false;
          block.removeAttribute("aria-busy");
        });
      } });
    return [read, block];
  }

  async function fontText(file) {
    const controller = new AbortController();
    aborts.add(controller);
    let timer;
    try {
      return await Promise.race([
        (async () => {
          const response = await fetchText(file, { signal: controller.signal });
          const type = response.headers.get("Content-Type")?.split(";", 1)[0].trim().toLowerCase();
          if (!response.ok || type !== "text/plain") throw new Error("The embedded font notice is not plain text");
          return response.text();
        })(),
        new Promise((_, reject) => { timer = setTimeout(() => {
          controller.abort();
          reject(new Error("The embedded font notice did not answer"));
        }, FONT_TEXT_WAIT); }),
      ]);
    } finally { clearTimeout(timer); aborts.delete(controller); }
  }

  const links = stack([
    item("page.w17.openSource", { selected: true, focus: "open-source", onActivate: () => openLink("source") }),
    item("page.w17.openProject", { focus: "open-project", onActivate: () => openLink("project") }),
  ]);
  function selectPrimary() {
    if (!body.querySelector(".is-sel")) links.firstElementChild.classList.add("is-sel");
  }
  body.append(title, metadata, line("page.w17.free"), line("page.w17.source"), links, problems,
    word("page.w17.lettering", { tag: "h2" }));
  for (const [index, font] of FONTS.entries()) {
    const [read, block] = disclosure(font.name, font.label, `font-${index}`, () => fontText(font.file));
    body.append(el("div", { class: "gdl-w17-notice" }, [line(font.key), stack([read]), block]));
  }
  const runtime = el("div", { class: "gdl-w17-licences", id: "w17-licences" });
  function showLicences(texts) {
    runtime.replaceChildren();
    if (!texts.length) runtime.append(line("page.w17.noLicences"));
    for (const [index, licence] of texts.entries()) {
      const [read, block] = disclosure(licence.name, "page.w17.readLicence", `licence-${index}`,
        () => Promise.resolve(licence.text));
      runtime.append(el("div", { class: "gdl-w17-notice" }, [
        el("p", { class: "gdl-tech gdl-floor" }, licence.name), stack([read]), block,
      ]));
    }
    selectPrimary();
  }
  if (licences !== null && licences !== undefined) showLicences(licences);
  body.append(word("page.w17.licences", { tag: "h2" }), runtime);

  function loadLicences() {
    if (loadingLicences) return;
    loadingLicences = true;
    runtime.setAttribute("aria-busy", "true");
    void bridge.call("license_texts").then(texts => {
      if (valid()) showLicences(texts);
    }).catch(error => failure(error, runtime, loadLicences)).finally(() => {
      loadingLicences = false;
      runtime.removeAttribute("aria-busy");
    });
  }

  return { id: "w17", name: "page.w17.name", head: "back", sheet: SHEET.reading, body, focus: title,
    mount() {
      if (!checking && licences == null) loadLicences();
      return () => {
        active = false;
        for (const controller of aborts) controller.abort();
        aborts.clear();
      };
    },
  };
}
