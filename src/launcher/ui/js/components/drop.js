/** Keeps native file drops separate from browser navigation and path interpretation. */

import { el, say } from "../dom.js";
import * as store from "../store.js";

/** Replaces a source's lines while the native window reports a drag over it. */
export function dragLine(key) {
  return say(el("p", { class: "gdl-dragline gdl-floor", role: "status" }), key);
}

/** Consumes one native batch before identifying its first path, ignoring its position. */
export function takePaths(identify) {
  const paths = store.state.session?.paths;
  if (!paths?.length) return false;
  store.set({ session: { ...store.state.session, paths: [] } });
  void identify(paths[0]);
  return true;
}
