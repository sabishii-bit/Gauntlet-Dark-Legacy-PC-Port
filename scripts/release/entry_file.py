from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import re
import sys
from typing import Dict, List, Optional, Sequence, Tuple
import unicodedata

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import payload

ENTRY_SECTIONS = (payload.WINDOW_SECTION, payload.RUNTIME_SECTION)
BUNDLED_SECTIONS = (payload.WINDOW_BUNDLE_SECTION, payload.RUNTIME_SECTION)
ENTRY_SYSTEM = "linux-x64"
PROGRAM_MODE = 0o755
ENTRY_KEY = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
ENTRY_UNBARE = '="\\'
ENTRY_EVENTS = frozenset({
    "start", "file", "file unreadable", "route", "skip", "pruned", "copy written", "copy reused",
    "copy replaced", "memfd", "probe", "trace", "exec", "exec failed", "refused", "dialog", "play",
    "play failed", "automatic plays", "automatic lost", "panic"})
EntryEvent = Tuple[str, Dict[str, str]]


def file_digest(path: Path) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(payload.BLOCK), b""):
            digest.update(block)
    return digest.hexdigest()


def carries_trailer(path: Path) -> bool:
    with open(path, "rb") as stream:
        length = os.fstat(stream.fileno()).st_size
        if length < len(payload.MAGIC):
            return False
        stream.seek(length - len(payload.MAGIC))
        return stream.read() == payload.MAGIC


def assemble_entry_file(headless: Path, window: Path, runtime: Path, output: Path,
                        section: str = payload.WINDOW_SECTION) -> None:
    if carries_trailer(window):
        raise payload.SectionsError("carriesSections",
                                    f"the window program {window} already carries sections")
    payload.append_sections(headless, output, [(section, window),
                                               (payload.RUNTIME_SECTION, runtime)])
    os.chmod(output, PROGRAM_MODE)


def check_entry_sections(path: Path, version: str, window: Path, runtime: Path,
                         section: str = payload.WINDOW_SECTION) -> None:
    found = payload.read_sections(path, verify=True)
    names = [section.name for section in found.sections]
    expected = [section, payload.RUNTIME_SECTION]
    if names != expected:
        raise ValueError(f"{path} carries the sections {names}, not {expected}")
    for section, source in zip(found.sections, (window, runtime)):
        if section.sha256 != file_digest(source):
            raise ValueError(f"{path}'s section {section.name} does not hold {source}")
    record = payload.runtime_build_info(path)
    if (record.get("version"), record.get("platform")) != (version, ENTRY_SYSTEM):
        raise ValueError(f"{path} carries the runtime of {record.get('version')} for "
                         f"{record.get('platform')}, not of {version} for {ENTRY_SYSTEM}")


def entry_bare(value: str) -> bool:
    return bool(value) and not any(
        character in ENTRY_UNBARE or character.isspace()
        or unicodedata.category(character) == "Cc" for character in value)


def entry_token(text: str) -> Tuple[str, Optional[str]]:
    token, separator, after = text.partition(" ")
    return token, after if separator else None


def entry_value(text: str) -> Optional[Tuple[str, Optional[str]]]:
    if not text.startswith('"'):
        value, after = entry_token(text)
        return (value, after) if entry_bare(value) else None
    escaped = False
    for end, character in enumerate(text[1:], 1):
        if escaped:
            escaped = False
        elif character == "\\":
            escaped = True
        elif character == '"':
            break
    else:
        return None
    try:
        value = json.loads(text[:end + 1])
        value.encode("utf-8")
    except ValueError:
        return None
    after = text[end + 1:]
    if not after:
        return value, None
    return (value, after[1:]) if after.startswith(" ") else None


def entry_line(line: str) -> Optional[Tuple[str, str, List[Tuple[str, str]]]]:
    stamp, separator, rest = line.partition(" ")
    if not separator or not entry_bare(stamp):
        return None
    words: List[str] = []
    fields: List[Tuple[str, str]] = []
    text: Optional[str] = rest
    while text is not None:
        token, after = entry_token(text)
        if not fields and "=" not in token:
            if not entry_bare(token):
                return None
            words.append(token)
            text = after
            continue
        key, assign, value_text = text.partition("=")
        read = entry_value(value_text) if assign and ENTRY_KEY.fullmatch(key) else None
        if read is None:
            return None
        value, text = read
        fields.append((key, value))
    return (stamp, " ".join(words), fields) if words else None


def entry_events(log_text: str) -> List[EntryEvent]:
    lines = log_text.split("\n")
    if lines[-1] == "":
        lines.pop()
    events = []
    for line in lines:
        parsed = entry_line(line)
        if parsed is None or parsed[1] not in ENTRY_EVENTS:
            raise ValueError(f"not a line of the entry log: {line!r}")
        events.append((parsed[1], dict(parsed[2])))
    return events


def entry_matches(event: EntryEvent, name: str, fields: Dict[str, object]) -> bool:
    return event[0] == name and all(
        event[1].get(key) in (value if isinstance(value, tuple) else (value,))
        for key, value in fields.items())


def unmatched_event(events: Sequence[EntryEvent],
                    wanted: Sequence[Tuple[str, Dict[str, object]]]) -> Optional[str]:
    remaining = iter(events)
    for name, fields in wanted:
        if not any(entry_matches(event, name, fields) for event in remaining):
            return f"the entry log has no {name!r} event with {fields} in its place"
    return None
