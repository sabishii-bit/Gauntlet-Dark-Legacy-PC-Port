import base64
from functools import lru_cache
import hashlib
from pathlib import Path
import shutil
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts" / "release"))
from keyring_proxy import (BASE, GROUP_ORDER, KEYRING_SOURCE, LEGACY, PREHASHED, RELEASE_KEYS,
                           encoded, hash_scalar, point_multiple)

NAMES_SOURCE = Path("src/launcher/crates/gdl-release/src/names.rs")
TEST_KEY = (b"gdl-launcher test key, not real!", b"GDL-TEST")
OFFLINE_STAND_IN = (b"gdl offline stand-in, not real!!", b"GDL-OFFL")
CI_STAND_IN = (b"gdl ci stand-in key, not real!!!", b"GDL-CIST")
UNTRUSTED_COMMENT = "untrusted comment: signature from the launcher's test key"
SIGNED_AT = 1764003600


def secret_scalar(seed):
    digest = hashlib.sha512(seed).digest()
    return int.from_bytes(digest[:32], "little") & ((1 << 254) - 8) | (1 << 254), digest[32:]


@lru_cache(maxsize=None)
def public_key(seed):
    return encoded(point_multiple(secret_scalar(seed)[0], BASE))


def public_line(key):
    seed, keynum = key
    return base64.b64encode(LEGACY + keynum + public_key(seed)).decode("ascii")


def ed25519_sign(seed, message):
    scalar, prefix = secret_scalar(seed)
    nonce = hash_scalar(prefix + message)
    commitment = encoded(point_multiple(nonce, BASE))
    proof = (nonce + hash_scalar(commitment + public_key(seed) + message) * scalar) % GROUP_ORDER
    return commitment + proof.to_bytes(32, "little")


@lru_cache(maxsize=512)
def signature(key, listed, comment, legacy=False, line_end="\n"):
    seed, keynum = key
    signed = ed25519_sign(seed, listed if legacy else hashlib.blake2b(listed, digest_size=64).digest())
    global_signature = ed25519_sign(seed, signed + comment.encode("utf-8"))
    lines = (UNTRUSTED_COMMENT,
             base64.b64encode((LEGACY if legacy else PREHASHED) + keynum + signed).decode("ascii"),
             "trusted comment: " + comment,
             base64.b64encode(global_signature).decode("ascii"))
    return "".join(line + line_end for line in lines)


def trusted_comment(list_name, version, signed_at=SIGNED_AT):
    return f"timestamp:{signed_at}\tfile:{list_name}\tversion:{version}"


def sign_list(path, version, key=CI_STAND_IN, line_end="\n"):
    path = Path(path)
    made = path.with_name(path.name + ".sig")
    text = signature(key, path.read_bytes(), trusted_comment(path.name, version), line_end=line_end)
    made.write_bytes(text.encode("utf-8"))
    return made


def keyring_source(lines):
    text = (ROOT / KEYRING_SOURCE).read_text(encoding="utf-8")
    block = "".join(f'    "{line}",\n' for line in lines)
    return RELEASE_KEYS.sub(lambda _: "const RELEASE_KEYS: &[&str] = &[\n" + block + "];", text, count=1)


def write_launcher_sources(root, lines=None):
    root = Path(root)
    if lines is None:
        lines = (public_line(OFFLINE_STAND_IN), public_line(CI_STAND_IN))
    keyring = root / KEYRING_SOURCE
    keyring.parent.mkdir(parents=True, exist_ok=True)
    keyring.write_bytes(keyring_source(lines).encode("utf-8"))
    shutil.copyfile(ROOT / NAMES_SOURCE, root / NAMES_SOURCE)
    return keyring
