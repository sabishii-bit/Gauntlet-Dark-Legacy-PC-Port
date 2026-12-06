/** Turns refused actions into named choices and exact, separately readable details. */

import { A, el, say } from "../dom.js";
import { item } from "./item.js";
import { runIn } from "./notice.js";
import { stack } from "./stack.js";
import { tech } from "./tech.js";

/** Argument names can mean different things for different failures, so rules keep their types. */
const ARGUMENT_TYPES = Object.freeze({
  "download.corrupt": {
    common: {"asset": "path"},
    rules: {},
  },
  "dump.hashMismatch": {
    common: {},
    rules: {
      "changed": {"path": "path"},
      "fingerprintDigest": {"path": "path"},
      "fingerprintMissing": {"path": "path"},
      "fingerprintUnexpected": {"path": "path"},
    },
  },
  "expansion.absent": {
    common: {"path": "path"},
    rules: {},
  },
  "expansion.damaged": {
    common: {},
    rules: {
      "damaged": {"damage": "count"},
      "manifest": {"path": "path"},
      "tooLarge": {"path": "path"},
    },
  },
  "expansion.foreign": {
    common: {"path": "path"},
    rules: {},
  },
  "expansion.inUse": {
    common: {},
    rules: {
      "inUse": {"path": "path"},
    },
  },
  "expansion.playerFilesInside": {
    common: {"path": "path"},
    rules: {
      "dumpInside": {"path": "path"},
      "savesInside": {"path": "path"},
      "settingsUnread": {"path": "path"},
    },
  },
  "expansion.shadowed": {
    common: {"expansion": "expansion", "levels": "path"},
    rules: {},
  },
  "expansion.spaceForRepair": {
    common: {"available": "bytes", "freed": "bytes", "needed": "bytes"},
    rules: {},
  },
  "folder.cloudSynced": {
    common: {"path": "path"},
    rules: {},
  },
  "folder.collision": {
    common: {},
    rules: {
      "collision": {"names": "names"},
      "exists": {"path": "path"},
      "present": {"path": "path"},
    },
  },
  "folder.ignoresCase": {
    common: {"path": "path"},
    rules: {},
  },
  "folder.insideInstallation": {
    common: {"path": "path"},
    rules: {},
  },
  "folder.links": {
    common: {"path": "path"},
    rules: {},
  },
  "folder.noexec": {
    common: {"path": "path"},
    rules: {},
  },
  "folder.nonAsciiOldWindows": {
    common: {"build": "count"},
    rules: {},
  },
  "folder.notDirectory": {
    common: {"path": "path"},
    rules: {
      "unreachable": {"path": "path"},
    },
  },
  "folder.notWritable": {
    common: {"path": "path"},
    rules: {
      "executableNotWritable": {"path": "path"},
    },
  },
  "folder.otherInstaller": {
    common: {},
    rules: {
      "otherInstaller": {"markers": "names"},
      "reservedName": {"name": "text"},
    },
  },
  "folder.protected": {
    common: {"folder": "knownFolder", "path": "path"},
    rules: {},
  },
  "game.missing": {
    common: {},
    rules: {
      "gameMissing": {"executable": "path"},
    },
  },
  "install.otherPlatform": {
    common: {"platform": "platform"},
    rules: {},
  },
  "install.receiptInvalid": {
    common: {},
    rules: {
      "disagrees": {"field": "text"},
      "installedNames": {"name": "path"},
    },
  },
  "internal": {
    common: {},
    rules: {
      "jobUnknown": {"job": "text"},
      "linkUnknown": {"id": "text"},
      "noGameLog": {"folder": "path"},
      "notRecoverable": {"path": "path"},
      "notesUnavailable": {"version": "version"},
      "pathNotGiven": {"path": "path"},
      "pathRefused": {"given": "path"},
      "planUnknown": {"plan": "text"},
      "stateUnknown": {"id": "text"},
      "textSize": {"given": "count"},
    },
  },
  "io.failed": {
    common: {},
    rules: {
      "embed": {"path": "path"},
      "io": {"file": "path", "path": "path"},
      "json": {"path": "path"},
      "link": {"path": "path"},
      "noStateFolder": {"path": "path"},
      "notRoot": {"name": "text"},
      "otherVolume": {"path": "path"},
      "prefsBusy": {},
      "rehash": {"path": "path"},
      "tooLarge": {"limit": "bytes", "path": "path"},
      "unreadable": {"path": "path"},
    },
  },
  "launcher.older": {
    common: {"installed": "version", "running": "version"},
    rules: {
      "recoverUpdate": {"installed": "version", "running": "version"},
    },
  },
  "net.failed": {
    common: {},
    rules: {
      "assetList": {"tag": "text"},
      "redirects": {"url": "text"},
      "status": {"status": "count", "url": "text"},
    },
  },
  "net.rateLimited": {
    common: {"until": "time"},
    rules: {
      "rateLimited": {"resetAt": "count", "until": "time"},
    },
  },
  "net.untrustedHost": {
    common: {"url": "text"},
    rules: {},
  },
  "path.tooLong": {
    common: {"limit": "count", "units": "count"},
    rules: {},
  },
  "payload.damaged": {
    common: {},
    rules: {
      "buildInfoTooLarge": {"bytes": "bytes"},
      "conflict": {"name": "path"},
      "damaged": {"name": "path"},
      "dataDescriptor": {"name": "path"},
      "dataNotJson": {"name": "path"},
      "digest": {"name": "path"},
      "directory": {"name": "path"},
      "duplicate": {"name": "path"},
      "encrypted": {"name": "path"},
      "executable": {"name": "path"},
      "fileRoot": {"name": "path"},
      "folderRoot": {"name": "path"},
      "incomplete": {"name": "path"},
      "inventory": {"name": "path"},
      "journalTooLarge": {"limit": "bytes"},
      "link": {"name": "path"},
      "method": {"method": "count", "name": "path"},
      "missingSection": {"name": "text"},
      "name": {"name": "path"},
      "noRuntime": {},
      "otherPlatform": {"platform": "platform"},
      "otherVersion": {"expected": "version", "found": "version"},
      "platform": {"text": "text"},
      "platformRoot": {"name": "path"},
      "programLength": {"actual": "bytes", "recorded": "bytes"},
      "schema": {"found": "count"},
      "sectionDigest": {"name": "text"},
      "sectionDigestText": {"name": "text"},
      "sectionName": {"name": "text"},
      "sectionPlace": {"name": "text", "offset": "bytes", "size": "bytes"},
      "sectionTooLarge": {"name": "text"},
      "tableLength": {"len": "bytes"},
      "tooLarge": {"bytes": "bytes", "count": "count"},
      "unknownRoot": {"name": "path"},
      "version": {"text": "text"},
    },
  },
  "recover.failed": {
    common: {},
    rules: {
      "changed": {"name": "path", "path": "path"},
      "failed": {},
      "inconsistent": {},
    },
  },
  "release.incomplete": {
    common: {},
    rules: {
      "ambiguous": {"asset": "path"},
      "checksumMismatch": {"asset": "path"},
      "incomplete": {"asset": "path"},
    },
  },
  "source.damaged": {
    common: {},
    rules: {
      "tooManyTracks": {"tracks": "count"},
    },
  },
  "source.unsupportedContainer": {
    common: {},
    rules: {
      "cisoBlockSize": {},
      "gdiOffset": {},
      "gdiSectorSize": {},
      "highDensityStart": {},
      "nkit": {},
      "severalSheets": {},
      "trackMode": {},
      "trackPerFile": {},
      "unsupportedContainer": {"container": "container"},
    },
  },
  "source.wrongSlot": {
    common: {"wanted": "console"},
    rules: {
      "wrongSlot": {"found": "console", "wanted": "console"},
    },
  },
  "space.insufficient": {
    common: {"available": "bytes", "needed": "bytes"},
    rules: {},
  },
  "space.ranOut": {
    common: {},
    rules: {
      "embed": {"path": "path"},
      "io": {"file": "path", "path": "path"},
      "rehash": {"path": "path"},
    },
  },
  "state.newerLauncher": {
    common: {},
    rules: {
      "newerReceipt": {},
    },
  },
  "system.unsupported": {
    common: {"nativeMachine": "count"},
    rules: {},
  },
  "update.caseChange": {
    common: {"new": "path", "old": "path"},
    rules: {},
  },
  "update.ownedFileChanged": {
    common: {"name": "path"},
    rules: {},
  },
  "update.unownedFile": {
    common: {"name": "path"},
    rules: {},
  },
});

/** Gives error arguments their recorded path, size, name or number treatment. */
export function typedArguments(error, platform = null) {
  const entry = ARGUMENT_TYPES[error.code] ?? {};
  const types = { ...entry.common, ...entry.rules?.[error.rule] };
  return Object.fromEntries(Object.entries(error.args ?? {}).map(([name, value]) => {
    const type = types[name] ?? "text";
    let argument;
    if (type === "bytes") argument = A.bytes(value, platform);
    else if (type === "time") argument = A.clock(value);
    else if (type === "names") argument = A.text(value);
    else if (["path", "version", "count", "text"].includes(type)) argument = A[type](value);
    else argument = A.value(type, value);
    return [name, argument];
  }));
}

/** Renders only the actions the session offered, and keeps technical detail out of the prose. */
export function errorBlock(error, options = {}) {
  const { id = `error-${error.code}-${error.rule}`, context = {}, platform = null,
    args = typedArguments(error, platform), detailsOpen = false, onDetails } = options;
  const root = el("div", { class: "gdl-error gdl-floor", id });
  const title = [`error.${error.code}.${error.rule}.title`, `error.${error.code}.title`];
  const body = [`error.${error.code}.${error.rule}.body`, `error.${error.code}.body`];
  const line = el("p", { id: `${id}-message`, class: "gdl-ink gdl-body", role: "alert", "aria-atomic": "true" },
    [runIn(title, { args }), " ", say(el("span"), body, args)]);
  root.append(line);
  if (error.changes !== null && error.changes !== undefined) {
    root.append(say(el("p", { class: "gdl-ink gdl-small" }),
      [`changes.${error.changes}.${error.code}`, `changes.${error.changes}`], args));
  }
  if (error.actions?.length) {
    root.append(stack(error.actions.map((action, index) => item(`action.${action}`, {
      selected: index === 0, action, context: { ...context, error }, focus: `${id}-${action}`,
    }))));
  }
  const technical = tech(`${error.code} (${error.rule})${error.detail ? `\n${error.detail}` : ""}`,
    "common.technicalDetails", { id: `${id}-technical`, focus: `${id}-technical` });
  technical.hidden = !detailsOpen;
  const details = item("common.details", {
    expanded: detailsOpen, controls: technical.id, focus: `${id}-details`, describedBy: line.id,
    onActivate: () => {
      technical.hidden = !technical.hidden;
      details.setAttribute("aria-expanded", String(!technical.hidden));
      onDetails?.(!technical.hidden);
    },
  });
  root.append(stack([details]), technical);
  return root;
}
