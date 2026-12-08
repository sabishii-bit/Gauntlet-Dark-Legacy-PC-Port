/** Gives states simple hand-drawn marks; their adjacent words carry the meaning. */

import { svg } from "../dom.js";

const PATHS = Object.freeze({
  tick: ["M1.8 11.2Q3.2 9.2 5.4 10.4L9.6 14.0L7.8 18.4Z",
    "M5.6 16.2Q10.8 7.4 16.4 2.2Q18.8 1.0 19.0 3.4Q14.4 9.8 10.6 18.2Q8.0 20.2 5.6 16.2Z"],
  ring: ["M10 2.4C14.7 2.3 17.7 5.7 17.5 10.2C17.3 14.7 13.9 17.7 9.6 17.6C5.2 17.5 2.3 14.2 2.5 9.8C2.7 5.4 5.8 2.5 10 2.4ZM10.1 5.3C7.5 5.2 5.7 7.3 5.6 9.9C5.5 12.6 7.3 14.7 9.8 14.8C12.4 14.9 14.3 12.8 14.4 10.1C14.5 7.4 12.7 5.4 10.1 5.3Z"],
  box: ["M2.6 2.2Q10 1.5 17.7 2.4Q18.5 10 17.8 17.7Q10 18.5 2.3 17.8Q1.5 10 2.6 2.2Z"
    + "M4.3 4.2Q4 10 4.2 15.8Q10 16.1 15.8 15.7Q16.1 10 15.7 4.3Q10 3.9 4.3 4.2Z"],
  wedge: ["M8.3 2.6Q10 1.2 11.7 2.6L10.9 12.7Q10 13.7 9.1 12.7Z",
    "M10 14.6C11.2 14.6 12 15.4 12 16.5C12 17.6 11.2 18.4 10 18.4C8.8 18.4 8 17.6 8 16.5C8 15.4 8.8 14.6 10 14.6Z"],
  cross: ["M3.4 4.6Q4.4 3.2 5.8 4L16.6 14.8Q17.2 16.4 15.6 16.8L4.2 6.2Q3.2 5.4 3.4 4.6Z",
    "M15.8 3.4Q17.2 3.6 16.6 5.2L5.6 16.6Q4 17.4 3.6 15.8L14.2 4Q15 3.2 15.8 3.4Z"],
});

/** The marks drawn as an outline with its inside left open. */
const OUTLINES = Object.freeze(new Set(["ring", "box"]));

/** Makes a decorative mark whose colour follows the nearby words. */
export function mark(kind) {
  if (!Object.hasOwn(PATHS, kind)) throw new TypeError("An unknown state mark was refused");
  return svg("svg", { class: "gdl-mark", viewBox: "0 0 20 20", width: "1em", height: "1em",
    "aria-hidden": "true", focusable: "false", fill: "currentColor" },
  PATHS[kind].map(d => svg("path", { d, "fill-rule": OUTLINES.has(kind) ? "evenodd" : null })));
}
