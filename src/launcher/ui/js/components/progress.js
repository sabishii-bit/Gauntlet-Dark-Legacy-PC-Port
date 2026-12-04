/** Shows the reported count and whole-job share without inventing movement. */

import { A, el, say, setText } from "../dom.js";
import { duration, middle, percent } from "../format.js";

const parts = new WeakMap();

/** Builds persistent progress nodes so a count cannot disturb focus or selection. */
export function progress({ labelledBy = "w3-phase", platform = null } = {}) {
  const fill = el("span", { class: "gdl-progress-fill" });
  const bar = el("div", { class: "gdl-progress", role: "progressbar", "aria-labelledby": labelledBy,
    "aria-valuemin": "0" }, fill);
  const count = el("span", { class: "gdl-progress-count" });
  const rate = el("span", { class: "gdl-progress-rate" });
  const time = el("span", { class: "gdl-progress-time" });
  const numbers = el("p", { class: "gdl-ink gdl-small gdl-progress-text gdl-floor" }, [count, " ", rate, " ", time]);
  const long = say(el("p", { class: "gdl-ink gdl-small gdl-floor" }), "page.w3.long");
  const current = el("p", { class: "gdl-ink gdl-small gdl-progress-item gdl-floor", "aria-hidden": "true" });
  const root = el("div", { class: "gdl-progress-block" }, [bar, numbers, long, current]);
  parts.set(root, { bar, fill, count, rate, time, numbers, long, current, platform });
  updateProgress(root, null, null);
  return root;
}

/** Uses the overall share for the groove and the phase's own units for its words. */
export function updateProgress(root, phase, event) {
  const p = parts.get(root);
  const unit = phase?.unit ?? event?.unit ?? "none";
  const measured = unit !== "none";
  p.bar.hidden = !measured;
  p.numbers.hidden = !measured;
  p.long.hidden = measured;
  const done = event?.done ?? 0;
  const total = event?.total ?? 0;
  const share = event?.overall ?? { done, total };
  const value = percent(share.done, share.total);
  p.fill.style.setProperty("--done", `${value}%`);
  p.bar.setAttribute("aria-valuemax", String(share.total));
  p.bar.setAttribute("aria-valuenow", String(Math.min(share.done, share.total)));
  const description = say(el("span"), "page.w3.live.progress", { percent: A.count(value) });
  p.bar.setAttribute("aria-valuetext", description.textContent);
  if (measured) say(p.count, unit === "bytes" ? "page.w3.bytes" : "page.w3.files",
    unit === "bytes" ? { done: A.bytes(done, p.platform), total: A.bytes(total, p.platform) }
      : { done: A.count(done), n: A.count(total) });
  const rated = measured && unit === "bytes" && event?.bytesPerSecond > 0;
  p.rate.hidden = !rated;
  p.time.hidden = !rated;
  if (rated) {
    say(p.rate, "page.w3.rate", { rate: A.bytes(event.bytesPerSecond, p.platform) });
    const remaining = duration(Math.max(0, total - done) / event.bytesPerSecond);
    say(p.time, remaining.key, { n: A.count(remaining.n) });
  }
  p.current.hidden = !event?.item;
  setText(p.current, middle(event?.item ?? ""));
}
