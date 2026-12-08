/** Exposes deterministic view rendering only in the native check and preview modes. */

import * as store from "./store.js";
import * as router from "./router.js";
import * as strings from "./strings.js";

/** Each sample uses glyphs covered by the corresponding shipped face. */
export const FONT_SAMPLES = Object.freeze({ "GDL AJ": "Gauntlet", "GDL Fig": "1036", "GDL Point": "." });
const CONTROLS = "button, input, select, textarea, [tabindex]";
/** Links in the words and on the bar, and checkboxes, which glow by a text shadow of their own over
 *  their parent's ink. */
const LINKS = ".gdl-link, .gdl-bar-link, .gdl-toggle";
/** Where a control's name must be its own: the ribbon's landmark keeps its page names apart from the page's. */
const NAME_REGIONS = "main, nav, section, dialog, [role=region]";
const TARGET_RADIUS = 22;
/** The engines lay out in 64ths of a device pixel and take a hit-test point to that grid. */
const LAYOUT_UNIT = 1 / 64;
const LAYOUT_SLOP = 1;
const MIN_VISIBLE_LINES = 2;
/** The labels and headings whose words stay whole wherever the paper has room for the word. */
const WHOLE_WORDS = ".gdl-item > .gdl-label, .gdl-word > .gdl-marble, .gdl-link, .gdl-bar-link, .gdl-menu-item";
/** The sheet's torn edges lie outside these shares of its width over the words, so a scroll
 *  container between them keeps its bar on the paper. */
const PAPER_LEFT = 0.03;
const PAPER_RIGHT = 0.955;
/** The grid of points, across and down, at which the top roll is asked for the window menu. */
const FOLD_COLUMNS = 8;
const FOLD_ROWS = 3;
/** The overflow values that give a box a scrollbar the player can see. */
const SCROLLING = ["auto", "scroll"];
/** Match the native whole-second bounds; progress and focus have fixed sampling cues. */
const MAX_MEASURE_SECONDS = 120;
const SECOND = 1_000;
const PROGRESS_TICK = 100;
const LONG_FRAME = 50;
/** A stalled frame stream must fail shortly after its requested sampling span. */
const FRAME_WAIT = 1_000;
let shownView = null;
let cancelMeasure = null;

function hidden(node) {
  for (let ancestor = node; ancestor; ancestor = ancestor.parentElement) {
    const style = getComputedStyle(ancestor);
    if (ancestor.hidden || ancestor.getAttribute("aria-hidden") === "true"
        || style.display === "none" || style.visibility === "hidden") return true;
  }
  return false;
}

function screenReaderOnly(node) {
  return Boolean(node.closest(".gdl-sr"));
}

function wordsOf(node) {
  if (node.nodeType === Node.TEXT_NODE) return node.textContent;
  if (node.nodeType !== Node.ELEMENT_NODE || hidden(node)) return "";
  return [...node.childNodes].map(wordsOf).join("");
}

function nameOf(node) {
  const refs = node.getAttribute("aria-labelledby");
  if (refs) return refs.split(/\s+/).map(id => document.getElementById(id)?.textContent ?? "").join(" ").trim();
  return (node.getAttribute("aria-label") ?? wordsOf(node)).trim();
}

function identity(node) { return node.id || node.dataset.focus || node.tagName; }

function clipped(rect, clip) {
  return { left: Math.max(rect.left, clip.left), top: Math.max(rect.top, clip.top),
    right: Math.min(rect.right, clip.right), bottom: Math.min(rect.bottom, clip.bottom) };
}

function outside(rect, bounds) {
  return rect.right > rect.left && rect.bottom > rect.top
    && (rect.left < bounds.left - LAYOUT_SLOP || rect.right > bounds.right + LAYOUT_SLOP
      || rect.top < bounds.top - LAYOUT_SLOP || rect.bottom > bounds.bottom + LAYOUT_SLOP);
}

/** The box that takes a target's pointer: its own, joined by an `::after` that extends it. */
function hitBox(node, rect) {
  const after = getComputedStyle(node, "::after");
  if (after.content === "none" || after.display === "none" || after.pointerEvents === "none"
      || after.position !== "absolute" || getComputedStyle(node).position === "static") return rect;
  // The positioned target is the containing block, so the insets are from its padding box.
  const style = getComputedStyle(node);
  const left = rect.left + parseFloat(style.borderLeftWidth) + parseFloat(after.left);
  const top = rect.top + parseFloat(style.borderTopWidth) + parseFloat(after.top);
  const right = rect.right - parseFloat(style.borderRightWidth) - parseFloat(after.right);
  const bottom = rect.bottom - parseFloat(style.borderBottomWidth) - parseFloat(after.bottom);
  if (![left, top, right, bottom].every(Number.isFinite) || right <= left || bottom <= top) return rect;
  return { left: Math.min(rect.left, left), top: Math.min(rect.top, top),
    right: Math.max(rect.right, right), bottom: Math.max(rect.bottom, bottom) };
}

/** Whether a target takes the pointer over the whole square of `TARGET_RADIUS` about its centre. */
function targetHolds(node) {
  const rect = node.getBoundingClientRect();
  if (!rect.width || !rect.height) return false;
  const x = (rect.left + rect.right) / 2;
  const y = (rect.top + rect.bottom) / 2;
  const pixel = 1 / devicePixelRatio;
  const unit = LAYOUT_UNIT * pixel;
  // Layout decides the size: a hit test cannot see where a target's last pixel ends.
  const box = hitBox(node, rect);
  if (box.left > x - TARGET_RADIUS + unit || box.right < x + TARGET_RADIUS - unit
      || box.top > y - TARGET_RADIUS + unit || box.bottom < y + TARGET_RADIUS - unit) return false;
  // A point hit test answers for the device pixel whose top-left corner is the point, so each
  // probe names one of the square's outermost pixels, a layout unit in from its neighbours.
  const near = TARGET_RADIUS - unit;
  const far = TARGET_RADIUS - pixel - unit;
  const probes = [[x, y], [x - near, y], [x + far, y], [x, y - near], [x, y + far]];
  return probes.every(([left, top]) => node.contains(document.elementFromPoint(left, top)));
}

/** Scroll containers whose border box reaches past the paper of their own sheet: the page's, or their dialog's. */
function scrollbarsOffPaper(root, main) {
  const containers = [main, ...root.querySelectorAll("dialog[open]")].flatMap(host => [...host.querySelectorAll("*")]);
  return containers.filter(node => {
    const style = getComputedStyle(node);
    if (!SCROLLING.includes(style.overflowX) && !SCROLLING.includes(style.overflowY)) return false;
    const rect = node.getBoundingClientRect();
    if (!rect.width || !rect.height || hidden(node)) return false;
    const paper = (node.closest(".gdl-dialog-scroll") ?? main).querySelector(":scope > .gdl-art > .gdl-sheet");
    const sheet = paper?.getBoundingClientRect();
    if (!sheet?.width) return true;
    return rect.left < sheet.left + sheet.width * PAPER_LEFT - LAYOUT_SLOP
      || rect.right > sheet.left + sheet.width * PAPER_RIGHT + LAYOUT_SLOP;
  }).map(identity);
}

/** What a point hit names in a report: its id or focus name, else its element and classes. */
function hitName(node) {
  if (!node) return "nothing";
  return node.id || node.dataset?.focus || [node.localName, ...node.classList].join(".");
}

/** Points of the top roll above the words that a pointer would not find the fold at, and the page's
 *  own parts that reach up under it. The words begin with the bar, so the roll above it is the fold's. */
function foldAudit(main) {
  const fold = main.querySelector(":scope > .gdl-fold");
  const lip = main.querySelector(":scope > .gdl-art > .gdl-lip")?.getBoundingClientRect();
  const bar = main.querySelector(":scope > .gdl-bar")?.getBoundingClientRect();
  if (!fold || !lip?.width || !bar) return { foldMisses: ["The sheet has no fold over its top roll"], underFold: [] };
  const bottom = Math.min(lip.bottom, bar.top);
  const foldMisses = [];
  for (let column = 0; column < FOLD_COLUMNS; column += 1) {
    for (let row = 0; row < FOLD_ROWS; row += 1) {
      const x = lip.left + lip.width * (column + 0.5) / FOLD_COLUMNS;
      const y = lip.top + (bottom - lip.top) * (row + 0.5) / FOLD_ROWS;
      const hit = document.elementFromPoint(x, y);
      if (hit !== fold) foldMisses.push(`${Math.round(x)},${Math.round(y)}: ${hitName(hit)}`);
    }
  }
  const reach = fold.getBoundingClientRect().bottom;
  const underFold = [...main.querySelectorAll(":scope > .gdl-bar, :scope > .gdl-scroller, :scope > .gdl-acts")]
    .filter(node => node.getBoundingClientRect().top < reach - LAYOUT_SLOP).map(hitName);
  return { foldMisses, underFold };
}

/** The page's paper: the scroll's content box, where its sheet stands inside the rolls' overhangs,
 *  which forced colours keep when they hide the art. */
function paperOf(main) {
  const box = main.getBoundingClientRect();
  const style = getComputedStyle(main);
  return { left: box.left + parseFloat(style.paddingLeft), right: box.right - parseFloat(style.paddingRight),
    top: box.top + parseFloat(style.paddingTop), bottom: box.bottom - parseFloat(style.paddingBottom) };
}

/** The words a line break divides although the paper is wide enough for the whole word: a control
 *  narrower than its own label breaks it wherever it must, which reads as two words. */
function splitWords(root, paper) {
  const split = [];
  const room = paper.right - paper.left;
  for (const label of root.querySelectorAll(WHOLE_WORDS)) {
    if (hidden(label) || screenReaderOnly(label)) continue;
    const texts = document.createTreeWalker(label, NodeFilter.SHOW_TEXT);
    for (let text = texts.nextNode(); text; text = texts.nextNode()) {
      for (const found of text.textContent.matchAll(/\S+/g)) {
        const range = document.createRange();
        range.setStart(text, found.index);
        range.setEnd(text, found.index + found[0].length);
        const boxes = [...range.getClientRects()].filter(box => box.width);
        const lines = new Set(boxes.map(box => Math.round(box.top)));
        const width = boxes.reduce((sum, box) => sum + box.width, 0);
        if (lines.size > 1 && width <= room) split.push(`${identity(label.closest("[data-focus], [id]") ?? label)}: ${found[0]}`);
      }
    }
  }
  return split;
}

function layoutAudit(root, main, sheets, words, controls) {
  const sheet = main?.getBoundingClientRect();
  if (!sheet?.width || !sheet.height) return { layout: false };
  const paper = paperOf(main);
  const missedTargets = [];
  const modal = [...root.querySelectorAll("dialog[open]")].at(-1);
  for (const node of controls.filter(control => !modal || modal.contains(control))) {
    const scrolls = [];
    for (let ancestor = node.parentElement; ancestor; ancestor = ancestor.parentElement) {
      scrolls.push({ node: ancestor, left: ancestor.scrollLeft, top: ancestor.scrollTop });
    }
    try {
      // Probe every active target, including those reached by scrolling a narrow page.
      node.scrollIntoView({ block: "center", inline: "center", behavior: "instant" });
      if (!targetHolds(node)) missedTargets.push(identity(node));
    } finally {
      for (const scroll of scrolls.reverse()) {
        scroll.node.scrollLeft = scroll.left;
        scroll.node.scrollTop = scroll.top;
      }
    }
  }
  const containers = [root, ...root.querySelectorAll(".gdl-scroller, .gdl-acts, dialog[open], dialog[open] .gdl-dialog-scroll, dialog[open] .gdl-dialog-body")];
  const sidewaysScroll = containers.filter(node => node.scrollWidth > node.clientWidth + LAYOUT_SLOP).map(identity);
  const visibleWords = words.filter(node => !hidden(node) && !screenReaderOnly(node));
  // A dialog's box is its paper; the page's paper lies inside the scroll's box.
  const wordsOutsideSheet = visibleWords.filter(node => {
    const rect = node.getBoundingClientRect();
    const host = sheets.find(sheet => sheet.contains(node));
    const boundary = host === main ? paper : host.getBoundingClientRect();
    return rect.width && (rect.left < boundary.left - LAYOUT_SLOP || rect.right > boundary.right + LAYOUT_SLOP);
  }).map(identity);
  const wordsOutsideFloor = [];
  for (const node of visibleWords) {
    const floor = node.closest(".gdl-floor");
    const boundary = sheets.find(sheet => sheet.contains(node));
    if (!floor || !boundary.contains(floor)) continue;
    const rect = floor.getBoundingClientRect();
    const patch = getComputedStyle(floor, "::before");
    const bounds = { left: rect.left + (parseFloat(patch.left) || 0), right: rect.right - (parseFloat(patch.right) || 0),
      top: rect.top + (parseFloat(patch.top) || 0), bottom: rect.bottom - (parseFloat(patch.bottom) || 0) };
    const container = node.closest(".gdl-tech, .gdl-scroller, dialog[open]") ?? boundary;
    const clip = container.getBoundingClientRect();
    for (const text of [...node.childNodes].filter(child => child.nodeType === Node.TEXT_NODE && child.textContent.trim())) {
      const range = document.createRange();
      range.selectNodeContents(text);
      if ([...range.getClientRects()].some(box => outside(clipped(box, clip), bounds))) wordsOutsideFloor.push(identity(node));
    }
  }
  const scroller = main.querySelector(":scope > .gdl-scroller");
  const body = main.querySelector(".gdl-body");
  const bodyStyle = body ? getComputedStyle(body) : null;
  // Pinned actions end the column above the bottom roll; a narrow window's end the words instead,
  // inside the scroller, which then ends the column itself.
  const pinned = main.querySelector(":scope > .gdl-acts");
  const acts = pinned ?? scroller?.querySelector(":scope > .gdl-acts") ?? null;
  const last = pinned ?? scroller;
  const contentBottom = last ? parseFloat(getComputedStyle(last).marginBottom) : 0;
  const page = document.scrollingElement ?? document.documentElement;
  // An open dialog holds the pointer, and the window menu waits until it closes.
  const fold = modal ? { foldMisses: null, underFold: null } : foldAudit(main);
  // A dialog's words, its title alone or its lines, keep two lines in view as the page's do.
  const dialogWords = modal?.querySelector(":scope > .gdl-dialog-scroll > .gdl-dialog-body") ?? null;
  const dialogLine = dialogWords?.querySelector(".gdl-body") ?? dialogWords?.firstElementChild ?? null;
  return { layout: true, missedTargets, sidewaysScroll, wordsOutsideSheet, wordsOutsideFloor, ...fold,
    documentOverflow: { width: page.scrollWidth - innerWidth, height: page.scrollHeight - innerHeight },
    scrollbarsOffPaper: scrollbarsOffPaper(root, main),
    splitWords: splitWords(root, paper),
    scrollerHeight: scroller?.clientHeight ?? 0,
    twoLines: bodyStyle ? MIN_VISIBLE_LINES * parseFloat(bodyStyle.lineHeight) : null,
    dialogHeight: dialogWords?.clientHeight ?? null,
    dialogTwoLines: dialogLine ? MIN_VISIBLE_LINES * parseFloat(getComputedStyle(dialogLine).lineHeight) : null,
    bodySize: bodyStyle ? parseFloat(bodyStyle.fontSize) : null,
    actsInScroller: acts ? acts !== pinned : null,
    actionsBottom: acts ? last.getBoundingClientRect().bottom : null, paperBottom: paper.bottom - contentBottom,
    marbleSizes: [...root.querySelectorAll(".gdl-marble")].map(node => ({ element: identity(node), size: parseFloat(getComputedStyle(node).fontSize) })),
  };
}

/** What is lit with no pointer over it: an item's glow, or a link's own shadow over its ink. A link
 *  is a button, whose shadow is none until it is lit, and one it inherits from ink words is not its own. */
function lit(root) {
  const shadow = node => getComputedStyle(node).textShadow;
  return {
    litGlows: [...root.querySelectorAll(".gdl-glow")].filter(node => Number(getComputedStyle(node).opacity) !== 0)
      .map(node => identity(node.closest(".gdl-item") ?? node)),
    litLinks: [...root.querySelectorAll(LINKS)].filter(node => shadow(node) !== "none"
      && (!node.parentElement || shadow(node) !== shadow(node.parentElement))).map(identity),
    draglines: root.querySelectorAll(".gdl-dragline").length,
  };
}

function audit() {
  const root = document.getElementById("gdl-root");
  const main = root.querySelector("main");
  const sheets = [main, ...root.querySelectorAll("dialog[open] .gdl-dialog-scroll")].filter(Boolean);
  const elements = [...root.querySelectorAll("*")];
  const references = [];
  for (const node of elements) {
    for (const attribute of ["aria-describedby", "aria-controls", "aria-labelledby", "for"]) {
      for (const id of (node.getAttribute(attribute) ?? "").split(/\s+/).filter(Boolean)) {
        if (!document.getElementById(id)) references.push({ element: node.id || node.tagName, attribute, id });
      }
    }
  }
  const words = sheets.flatMap(sheet => [...sheet.querySelectorAll("*")]).filter(node => [...node.childNodes]
    .some(child => child.nodeType === Node.TEXT_NODE && child.textContent.trim()));
  const floors = sheets.flatMap(sheet => [...sheet.querySelectorAll(".gdl-floor")]);
  const stacked = floors.filter(floor => {
    if (screenReaderOnly(floor)) return false;
    const boundary = sheets.find(sheet => sheet.contains(floor));
    for (let node = floor.parentElement; node && node !== boundary; node = node.parentElement) {
      const style = getComputedStyle(node);
      const parent = node.parentElement ? getComputedStyle(node.parentElement) : null;
      if (style.isolation === "isolate" || style.transform !== "none" || Number(style.opacity) < 1
          || style.filter !== "none" || style.mixBlendMode !== "normal"
          || style.perspective !== "none" || style.clipPath !== "none"
          || /paint|layout|strict|content/.test(style.contain)
          || /transform|opacity|filter|perspective/.test(style.willChange)
          || ["fixed", "sticky"].includes(style.position)
          || (style.zIndex !== "auto" && (style.position !== "static" || /flex|grid/.test(parent?.display)))) return true;
    }
    return false;
  });
  const controls = [...root.querySelectorAll(CONTROLS)].filter(node => node.tabIndex >= 0 && !node.disabled && !hidden(node));
  const duplicateNames = [];
  for (let index = 0; index < controls.length; index += 1) {
    const node = controls[index];
    for (const other of controls.slice(index + 1)) {
      if (nameOf(node) && nameOf(node) === nameOf(other)
          && node.closest(NAME_REGIONS) === other.closest(NAME_REGIONS)
          && !node.hasAttribute("aria-describedby") && !other.hasAttribute("aria-describedby")) duplicateNames.push(nameOf(node));
    }
  }
  const focus = router.current()?.focus;
  return {
    ...layoutAudit(root, main, sheets, words, controls),
    ...lit(root),
    h1: root.querySelectorAll("h1").length, selected: root.querySelectorAll(".is-sel").length,
    wordsWithoutFloor: words.filter(node => !sheets.find(sheet => sheet.contains(node)).contains(node.closest(".gdl-floor")))
      .map(identity),
    scrollingFloors: floors.filter(node => {
      const style = getComputedStyle(node);
      return style.overflowX !== "visible" || style.overflowY !== "visible";
    }).map(node => node.id || node.tagName),
    stackedFloors: stacked.map(node => node.id || node.tagName),
    unnamedItems: [...root.querySelectorAll(".gdl-item")].filter(node => !nameOf(node)).map(node => node.id || node.tagName),
    duplicateNames, references,
    focusable: Boolean(focus?.isConnected && (focus.hasAttribute("tabindex") || focus.matches("button, input, select, textarea")) && !focus.disabled && !hidden(focus)),
  };
}

async function show(view) {
  cancelMeasure?.(new Error("The measured state was replaced"));
  shownView = view;
  strings.resetMissing();
  store.seed(view.session);
  store.set({
    folder: view.folder ?? view.session.start,
    install: { folder: (view.folder ?? view.session.start).path, status: view.install ?? null,
      source: view.source ?? null, plan: view.installPlan ?? null, dragging: Boolean(view.ui?.dragOver),
      dumps: Object.fromEntries((view.dumps ?? []).map(dump => [dump.slot, dump])), dumpReading: {},
      automatic: !view.ui?.automaticOff,
      follow: view.notAdded ? { jobId: null, folder: (view.folder ?? view.session.start).path, automatic: null, queue: [],
        failures: Object.fromEntries(view.notAdded.map(entry => [entry.expansion, entry.error])), result: null, reading: null } : null },
    update: view.update ?? null, notes: view.notes ?? null, updatePlan: view.updatePlan ?? null,
    recovered: view.recovered ?? null, cards: view.cards ?? null, game: view.game ?? view.session.game,
    expansion: { expansion: view.ui?.expansion?.expansion ?? view.expansionPlan?.expansion ?? view.changePlan?.expansion ?? null,
      change: view.ui?.expansion?.change ?? view.expansionPlan?.change ?? null, source: view.source ?? null,
      plan: view.expansionPlan ?? view.changePlan ?? null },
    licences: view.licences ?? null, confirm: view.confirm ?? null,
    ui: { dialog: null, ...view.ui, locate: view.locate ?? null },
  });
  document.documentElement.style.setProperty("--z", String(view.session.prefs.textSize));
  router.go(view.page.toLowerCase(), {}, false, true);
  for (const event of view.events ?? []) store.jobEvent(event);
  if (view.ui?.closing && store.state.job && !store.state.job.finished) store.set({ job: { ...store.state.job, closing: true } });
  await Promise.resolve();
}

/** Samples animation-frame intervals while synthetic progress preserves the job and its focused controls. */
async function measure(seconds) {
  if (!window.__GDL_CHECK__ && !window.__GDL_PREVIEW__) throw new Error("Measurement needs a check mode");
  if (!Number.isInteger(seconds) || seconds < 1 || seconds > MAX_MEASURE_SECONDS) throw new Error("Invalid measurement duration");
  if (!shownView?.id) throw new Error("No state is shown");
  if (cancelMeasure) throw new Error("A measurement is already running");
  const view = shownView;
  const page = router.current();
  const job = store.state.job;
  const samples = !job || job.finished ? [] : (view.events ?? []).filter(event => event.kind === "progress" && event.unit === job.phase?.unit);
  return new Promise((resolve, reject) => {
    const intervals = [];
    const started = performance.now();
    const endpoint = started + seconds * SECOND;
    let previous = started;
    let frame;
    let deadline;
    let focusTimer;
    let progressTimer;
    let observer;
    let longFrames = null;
    let sample = 0;
    let finished = false;
    let focused = false;
    const cleanup = () => {
      window.cancelAnimationFrame(frame);
      window.clearTimeout(deadline);
      window.clearTimeout(focusTimer);
      window.clearInterval(progressTimer);
      observer?.disconnect();
      window.removeEventListener("pagehide", leaving);
      cancelMeasure = null;
    };
    const fail = error => {
      if (finished) return;
      finished = true;
      cleanup();
      reject(error);
    };
    const leaving = () => fail(new Error("The measured page was closed"));
    const guarded = task => (...args) => {
      if (finished) return;
      try {
        if (shownView !== view || router.current() !== page) throw new Error("The measured page changed");
        task(...args);
      } catch (error) { fail(error); }
    };
    const paint = guarded(time => {
      if (!Number.isFinite(time) || time < previous) throw new Error("Invalid animation-frame timestamp");
      if (time > previous) intervals.push(time - previous);
      previous = time;
      if (time >= endpoint && focused) {
        if (observer) longFrames += observer.takeRecords().length;
        const sorted = intervals.slice().sort((a, b) => a - b);
        // Nearest-rank percentiles retain observed intervals rather than interpolated timings.
        const percentile = share => sorted[Math.ceil(sorted.length * share) - 1];
        // The glow and its pulse answer only the pointer: a run that never lit one never painted them.
        const litGlows = lit(document.getElementById("gdl-root")).litGlows.length;
        const result = { state: view.id, seconds, frames: intervals.length,
          p50Ms: percentile(0.5), p95Ms: percentile(0.95), longestMs: sorted.at(-1),
          over50Ms: intervals.filter(value => value > LONG_FRAME).length, longFrames, litGlows };
        finished = true;
        cleanup();
        resolve(result);
        return;
      }
      frame = window.requestAnimationFrame(paint);
    });
    cancelMeasure = fail;
    window.addEventListener("pagehide", leaving);
    try {
      const Observer = window.PerformanceObserver;
      if (Observer?.supportedEntryTypes?.includes("long-animation-frame")) {
        longFrames = 0;
        observer = new Observer(list => { longFrames += list.getEntries().length; });
        observer.observe({ type: "long-animation-frame" });
      }
      frame = window.requestAnimationFrame(paint);
      if (samples.length) progressTimer = window.setInterval(guarded(() => {
        if (store.state.job?.jobId !== job.jobId || store.state.job.finished) throw new Error("The measured job changed");
        store.jobEvent(samples[sample++ % samples.length], job.jobId);
      }), PROGRESS_TICK);
      focusTimer = window.setTimeout(guarded(() => {
        const root = document.getElementById("gdl-root");
        const modal = [...root.querySelectorAll("dialog[open]")].at(-1);
        const target = modal?.querySelector(".is-sel") ?? root.querySelector('[data-focus="w3-stop"]')
          ?? root.querySelector(".is-sel") ?? page.focus;
        if (!target?.isConnected || target.disabled || hidden(target)) throw new Error("The measurement focus target is unavailable");
        target.focus({ preventScroll: true });
        if (document.activeElement !== target) throw new Error("The measurement focus target did not receive focus");
        focused = true;
      }), SECOND);
      deadline = window.setTimeout(guarded(() => {
        throw new Error("The animation-frame stream did not cover the measurement endpoint");
      }), seconds * SECOND + FRAME_WAIT);
    } catch (error) { fail(error); }
  });
}

/** Makes the check surface available only when native startup selected a check mode. */
export function install() {
  if (!window.__GDL_CHECK__ && !window.__GDL_PREVIEW__) return;
  window.gdlCheck = Object.freeze({ show, missingStrings: strings.missingKeys, fontSamples: FONT_SAMPLES, audit, measure });
}
