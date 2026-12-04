/** Exposes deterministic view rendering only in the native check and preview modes. */

import * as store from "./store.js";
import * as router from "./router.js";
import * as strings from "./strings.js";

/** Each sample uses glyphs covered by the corresponding shipped face. */
export const FONT_SAMPLES = Object.freeze({ "GDL AJ": "Gauntlet", "GDL Fig": "1036", "GDL Point": "." });
const CONTROLS = "button, input, select, textarea, [tabindex]";
const TARGET_RADIUS = 22;
const LAYOUT_SLOP = 1;
const MIN_VISIBLE_LINES = 2;
const FLOAT_BYTES = 8;
const SCREEN_READER_BOX = 1;
const coordinateBits = new DataView(new ArrayBuffer(FLOAT_BYTES));

function inward(value, centre) {
  if (value === centre) return value;
  if (value === 0) return centre > 0 ? Number.MIN_VALUE : -Number.MIN_VALUE;
  coordinateBits.setFloat64(0, value);
  const step = (value > 0) === (centre > value) ? 1n : -1n;
  coordinateBits.setBigUint64(0, coordinateBits.getBigUint64(0) + step);
  return coordinateBits.getFloat64(0);
}

function hidden(node) {
  for (let ancestor = node; ancestor; ancestor = ancestor.parentElement) {
    const style = getComputedStyle(ancestor);
    if (ancestor.hidden || ancestor.getAttribute("aria-hidden") === "true"
        || style.display === "none" || style.visibility === "hidden") return true;
  }
  return false;
}

function screenReaderOnly(node) {
  if (node.closest(".gdl-sr")) return true;
  const wrapper = node.closest(".gdl-sr-responsive");
  if (!wrapper) return false;
  const style = getComputedStyle(wrapper);
  return style.position === "absolute" && parseFloat(style.width) === SCREEN_READER_BOX
    && parseFloat(style.height) === SCREEN_READER_BOX && style.overflowX === "hidden"
    && style.overflowY === "hidden" && style.clipPath === "inset(50%)";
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

function layoutAudit(root, main, sheets, words, controls) {
  const sheet = main?.getBoundingClientRect();
  if (!sheet?.width || !sheet.height) return { layout: false };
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
      const rect = node.getBoundingClientRect();
      if (!rect.width || !rect.height) { missedTargets.push(identity(node)); continue; }
      const x = (rect.left + rect.right) / 2;
      const y = (rect.top + rect.bottom) / 2;
      // The right and bottom edges are exclusive; move inward by floating-point precision only.
      const probes = [[x, y], [inward(x - TARGET_RADIUS, x), y], [inward(x + TARGET_RADIUS, x), y],
        [x, inward(y - TARGET_RADIUS, y)], [x, inward(y + TARGET_RADIUS, y)]];
      if (probes.some(([left, top]) => !node.contains(document.elementFromPoint(left, top)))) missedTargets.push(identity(node));
    } finally {
      for (const scroll of scrolls.reverse()) {
        scroll.node.scrollLeft = scroll.left;
        scroll.node.scrollTop = scroll.top;
      }
    }
  }
  const containers = [root, ...root.querySelectorAll(".gdl-scroller, .gdl-acts, dialog[open], dialog[open] .gdl-dialog-scroll")];
  const sidewaysScroll = containers.filter(node => node.scrollWidth > node.clientWidth + LAYOUT_SLOP).map(identity);
  const visibleWords = words.filter(node => !hidden(node) && !screenReaderOnly(node));
  const wordsOutsideSheet = visibleWords.filter(node => {
    const rect = node.getBoundingClientRect();
    const boundary = sheets.find(sheet => sheet.contains(node)).getBoundingClientRect();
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
  const scroller = main.querySelector(".gdl-scroller");
  const body = main.querySelector(".gdl-body");
  const bodyStyle = body ? getComputedStyle(body) : null;
  const acts = main.querySelector(".gdl-acts");
  return { layout: true, missedTargets, sidewaysScroll, wordsOutsideSheet, wordsOutsideFloor,
    scrollerHeight: scroller?.clientHeight ?? 0,
    twoLines: bodyStyle ? MIN_VISIBLE_LINES * parseFloat(bodyStyle.lineHeight) : null,
    bodySize: bodyStyle ? parseFloat(bodyStyle.fontSize) : null,
    actionsBottom: acts?.getBoundingClientRect().bottom ?? null, sheetBottom: sheet.bottom,
    marbleSizes: [...root.querySelectorAll(".gdl-marble")].map(node => ({ element: identity(node), size: parseFloat(getComputedStyle(node).fontSize) })),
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
          && node.closest("header, main, footer, section, dialog, [role=region]") === other.closest("header, main, footer, section, dialog, [role=region]")
          && !node.hasAttribute("aria-describedby") && !other.hasAttribute("aria-describedby")) duplicateNames.push(nameOf(node));
    }
  }
  const focus = router.current()?.focus;
  return {
    ...layoutAudit(root, main, sheets, words, controls),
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
  strings.resetMissing();
  store.seed(view.session);
  store.set({
    folder: view.folder ?? view.session.start,
    install: { folder: (view.folder ?? view.session.start).path, status: view.install ?? null,
      source: view.source ?? null, plan: view.installPlan ?? null, dragging: Boolean(view.ui?.dragOver) },
    update: view.update ?? null, notes: view.notes ?? null, updatePlan: view.updatePlan ?? null,
    recovered: view.recovered ?? null, cards: view.cards ?? null, game: view.game ?? view.session.game,
    expansion: { expansion: view.ui?.expansion?.expansion ?? view.expansionPlan?.expansion ?? view.changePlan?.expansion ?? null,
      change: view.ui?.expansion?.change ?? view.expansionPlan?.change ?? null, source: view.source ?? null,
      plan: view.expansionPlan ?? view.changePlan ?? null },
    licences: view.licences ?? null, confirm: view.confirm ?? null,
    ui: { detailsOpen: false, dialog: null, ...view.ui, locate: view.locate ?? null },
  });
  document.documentElement.style.setProperty("--z", String(view.session.prefs.textSize));
  router.go(view.page.toLowerCase(), {}, false, true);
  for (const event of view.events ?? []) store.jobEvent(event);
  if (view.ui?.closing && store.state.job && !store.state.job.finished) store.set({ job: { ...store.state.job, closing: true } });
  await Promise.resolve();
}

/** Makes the check surface available only when native startup selected a check mode. */
export function install() {
  if (!window.__GDL_CHECK__ && !window.__GDL_PREVIEW__) return;
  window.gdlCheck = Object.freeze({ show, missingStrings: strings.missingKeys, fontSamples: FONT_SAMPLES, audit });
}
