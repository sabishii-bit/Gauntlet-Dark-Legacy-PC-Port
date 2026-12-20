import base64
from collections import namedtuple
import hashlib
from pathlib import Path
import re

MAX_LIST_LEN = 64 << 10
KEYRING_SOURCE = Path("src/launcher/crates/gdl-release/src/keyring.rs")
KEY_ROLES = ("offline", "ci")
PUBLIC_KEY_LEN = 42
SIGNATURE_LEN = 74
GLOBAL_SIGNATURE_LEN = 64
LEGACY = b"Ed"
PREHASHED = b"ED"
KEY_ID = slice(2, 10)
UNTRUSTED_PREFIX = "untrusted comment: "
TRUSTED_PREFIX = "trusted comment: "
FIELD_SEPARATOR = "\t"
KEY_SEPARATOR = ":"
FIELD_KEY = re.compile(r"[a-z]+")
FILE_FIELD = "file"
VERSION_FIELD = "version"
RELEASE_KEYS = re.compile(r'^const RELEASE_KEYS: &\[&str\] = &\[\n((?:    "[A-Za-z0-9+/=]+",\n)+)\];$',
                          re.MULTILINE)
TEST_PUBLIC_KEY = re.compile(r'^pub const TEST_PUBLIC_KEY: &str = "([A-Za-z0-9+/=]+)";$', re.MULTILINE)
QUOTED_LINE = re.compile(r'"([A-Za-z0-9+/=]+)"')
DEBUG_ESCAPES = {"\0": "\\0", "\t": "\\t", "\r": "\\r", "\n": "\\n", '"': '\\"', "\\": "\\\\"}

NO_TRUSTED_KEY = "signed by no key this launcher trusts"
MALFORMED = "it is not the four lines of a minisign signature"
OTHER_ALGORITHM = "it names a signature algorithm other than minisign's Ed25519"
LEGACY_REFUSED = "it is a legacy signature, made over the list itself rather than its hash"
NOT_VERIFIED = "it does not verify over this list and its trusted comment"

FIELD_PRIME = 2 ** 255 - 19
GROUP_ORDER = 2 ** 252 + 27742317777372353535851937790883648493
CURVE_D = -121665 * pow(121666, FIELD_PRIME - 2, FIELD_PRIME) % FIELD_PRIME
SQRT_MINUS_ONE = pow(2, (FIELD_PRIME - 1) // 4, FIELD_PRIME)
IDENTITY = (0, 1, 1, 0)

CompiledKeys = namedtuple("CompiledKeys", KEY_ROLES)


class SignatureRefused(ValueError):
    pass


def recovered_x(y, sign):
    if y >= FIELD_PRIME:
        return None
    squared = (y * y - 1) * pow(CURVE_D * y * y + 1, FIELD_PRIME - 2, FIELD_PRIME) % FIELD_PRIME
    if squared == 0:
        return None if sign else 0
    x = pow(squared, (FIELD_PRIME + 3) // 8, FIELD_PRIME)
    if (x * x - squared) % FIELD_PRIME:
        x = x * SQRT_MINUS_ONE % FIELD_PRIME
    if (x * x - squared) % FIELD_PRIME:
        return None
    return FIELD_PRIME - x if (x & 1) != sign else x


BASE_Y = 4 * pow(5, FIELD_PRIME - 2, FIELD_PRIME) % FIELD_PRIME
BASE_X = recovered_x(BASE_Y, 0)
BASE = (BASE_X, BASE_Y, 1, BASE_X * BASE_Y % FIELD_PRIME)


def point_sum(first, second):
    a = (first[1] - first[0]) * (second[1] - second[0]) % FIELD_PRIME
    b = (first[1] + first[0]) * (second[1] + second[0]) % FIELD_PRIME
    c = 2 * first[3] * second[3] * CURVE_D % FIELD_PRIME
    d = 2 * first[2] * second[2] % FIELD_PRIME
    e, f, g, h = b - a, d - c, d + c, b + a
    return (e * f % FIELD_PRIME, g * h % FIELD_PRIME, f * g % FIELD_PRIME, e * h % FIELD_PRIME)


def point_multiple(scalar, point):
    result = IDENTITY
    while scalar:
        if scalar & 1:
            result = point_sum(result, point)
        point = point_sum(point, point)
        scalar >>= 1
    return result


def encoded(point):
    inverse = pow(point[2], FIELD_PRIME - 2, FIELD_PRIME)
    x, y = point[0] * inverse % FIELD_PRIME, point[1] * inverse % FIELD_PRIME
    return (y | ((x & 1) << 255)).to_bytes(32, "little")


def decoded_point(data):
    y = int.from_bytes(data, "little")
    sign = y >> 255
    y &= (1 << 255) - 1
    x = recovered_x(y, sign)
    return None if x is None else (x, y, 1, x * y % FIELD_PRIME)


def hash_scalar(data):
    return int.from_bytes(hashlib.sha512(data).digest(), "little") % GROUP_ORDER


def ed25519_verify(public, message, signature):
    if len(public) != 32 or len(signature) != 64:
        return False
    s = int.from_bytes(signature[32:], "little")
    if s >= GROUP_ORDER or public == encoded(IDENTITY) or not any(public):
        return False
    point = decoded_point(public)
    if point is None:
        return False
    negated = ((FIELD_PRIME - point[0]) % FIELD_PRIME, point[1], point[2],
               (FIELD_PRIME - point[3]) % FIELD_PRIME)
    h = hash_scalar(signature[:32] + public + message)
    return encoded(point_sum(point_multiple(s, BASE), point_multiple(h, negated))) == signature[:32]


def canonical_base64(text, length):
    if not isinstance(text, str) or not text.isascii():
        return None
    try:
        raw = base64.b64decode(text, validate=True)
    except ValueError:
        return None
    if len(raw) != length or base64.b64encode(raw).decode("ascii") != text:
        return None
    return raw


def rust_lines(text):
    pieces = text.split("\n")
    last = pieces.pop()
    lines = [piece[:-1] if piece.endswith("\r") else piece for piece in pieces]
    if last:
        lines.append(last)
    return lines


def debug_text(text):
    escaped = []
    for character in text:
        if character in DEBUG_ESCAPES:
            escaped.append(DEBUG_ESCAPES[character])
        elif ord(character) < 0x20 or ord(character) == 0x7F:
            escaped.append(f"\\u{{{ord(character):x}}}")
        else:
            escaped.append(character)
    return '"' + "".join(escaped) + '"'


def key_id(line):
    raw = base64.b64decode(line)
    return raw[KEY_ID][::-1].hex().upper()


def signature_key_id(signature):
    try:
        lines = rust_lines(bytes(signature).decode("utf-8"))
    except UnicodeDecodeError:
        return None
    raw = canonical_base64(lines[1], SIGNATURE_LEN) if len(lines) > 1 else None
    return None if raw is None else raw[KEY_ID][::-1].hex().upper()


def release_keys(source, name=KEYRING_SOURCE.name):
    found = RELEASE_KEYS.findall(source)
    if len(found) != 1:
        raise ValueError(f"{name} does not hold exactly one RELEASE_KEYS list of key lines alone")
    lines = tuple(QUOTED_LINE.findall(found[0]))
    test_keys = {raw[10:] for raw in (canonical_base64(line, PUBLIC_KEY_LEN)
                                      for line in TEST_PUBLIC_KEY.findall(source)) if raw}
    ids = set()
    for place, line in enumerate(lines, 1):
        raw = canonical_base64(line, PUBLIC_KEY_LEN)
        if raw is None or raw[:2] != LEGACY:
            raise ValueError(f"{name}: key {place} of RELEASE_KEYS is no minisign Ed25519 public key")
        if raw[10:] in test_keys:
            raise ValueError(f"{name}: key {place} of RELEASE_KEYS is the tests' own key")
        if raw[KEY_ID] in ids:
            raise ValueError(f"{name}: key {place} of RELEASE_KEYS has the id of a key before it")
        ids.add(raw[KEY_ID])
    return lines


def compiled_keys(root):
    lines = release_keys((Path(root) / KEYRING_SOURCE).read_text(encoding="utf-8"))
    if len(lines) != len(KEY_ROLES):
        raise ValueError(f"{KEYRING_SOURCE.name} holds {len(lines)} release keys, not the offline key "
                         "and the CI key")
    return CompiledKeys(*lines)


def check_comment(comment, list_name, version):
    seen = {}
    for field in comment.split(FIELD_SEPARATOR):
        key, separator, value = field.partition(KEY_SEPARATOR)
        if not separator:
            raise SignatureRefused(f"its trusted comment holds {debug_text(field)}, which is no key and value")
        if not FIELD_KEY.fullmatch(key):
            raise SignatureRefused(f"its trusted comment holds the key {debug_text(key)}, which is not "
                                   "lower-case letters")
        if key in seen:
            raise SignatureRefused(f"its trusted comment gives {key} twice")
        seen[key] = value
    for field, wanted in ((FILE_FIELD, list_name), (VERSION_FIELD, version)):
        if field not in seen:
            raise SignatureRefused(f"its trusted comment gives no {field}")
        if seen[field] != wanted:
            raise SignatureRefused(f"its trusted comment gives the {field} {debug_text(seen[field])}, "
                                   f"not {wanted}")


class KeyringProxy:
    def __init__(self, keys):
        self.keys = tuple(keys)

    @classmethod
    def of(cls, lines):
        keys = []
        for place, line in enumerate(lines, 1):
            raw = canonical_base64(line, PUBLIC_KEY_LEN)
            if raw is None or raw[:2] not in (LEGACY, PREHASHED):
                raise SignatureRefused(f"key {place} of the keyring is no minisign public key")
            keys.append((raw[KEY_ID], raw[10:]))
        return cls(keys)

    def chosen_key(self, wanted_id):
        return next((key for identity, key in self.keys if identity == wanted_id), None)

    def verify_list(self, listed, list_name, version, signature):
        algorithm, identity, signed, comment, global_signature = self.decoded(signature)
        key = self.chosen_key(identity)
        if key is None:
            raise SignatureRefused(NO_TRUSTED_KEY)
        if algorithm != PREHASHED:
            raise SignatureRefused(LEGACY_REFUSED)
        digest = hashlib.blake2b(bytes(listed), digest_size=64).digest()
        if not (ed25519_verify(key, digest, signed)
                and ed25519_verify(key, signed + comment.encode("utf-8"), global_signature)):
            raise SignatureRefused(NOT_VERIFIED)
        check_comment(comment, list_name, version)

    @staticmethod
    def decoded(signature):
        signature = bytes(signature)
        if len(signature) > MAX_LIST_LEN:
            raise SignatureRefused(f"it holds more than {MAX_LIST_LEN} bytes")
        try:
            text = signature.decode("utf-8")
        except UnicodeDecodeError:
            raise SignatureRefused("it is not UTF-8 text") from None
        lines = rust_lines(text)
        if not lines or not lines[0].startswith(UNTRUSTED_PREFIX):
            raise SignatureRefused("its first line is not an untrusted comment")
        if len(lines) < 4:
            raise SignatureRefused(MALFORMED)
        first = canonical_base64(lines[1], SIGNATURE_LEN)
        second = canonical_base64(lines[3], GLOBAL_SIGNATURE_LEN)
        if first is None or second is None or not lines[2].startswith(TRUSTED_PREFIX):
            raise SignatureRefused(MALFORMED)
        if first[:2] not in (LEGACY, PREHASHED):
            raise SignatureRefused(OTHER_ALGORITHM)
        return first[:2], first[KEY_ID], first[10:], lines[2][len(TRUSTED_PREFIX):], second
