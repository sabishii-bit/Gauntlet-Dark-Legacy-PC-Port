/** Chooses the approved paper pair from the words and findings on a page. */

/** The reading paper also belongs to dialogs, independently of the page beneath. */
export const SHEET = Object.freeze({
  w1: "gdl-sheet-w1",
  w2: "gdl-sheet-w2",
  w2None: "gdl-sheet-w2-none",
  w2Refused: "gdl-sheet-w2-refused",
  w5: "gdl-sheet-w5",
  reading: "gdl-sheet-w2-details",
});

/** A refusal takes precedence over a warning. */
export function sheetFor(page, view) {
  if (page === "w1") return SHEET.w1;
  if (page === "w5") return SHEET.w5;
  if (page !== "w2") return SHEET.reading;
  const install = view.install ?? {};
  const findings = install.plan ?? install.status;
  if (findings?.blockers?.length || install.error
      || install.source?.verdict === "refused") return SHEET.w2Refused;
  if (findings?.warnings?.length) return SHEET.w2;
  return SHEET.w2None;
}
