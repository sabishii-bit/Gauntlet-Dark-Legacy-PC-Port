import argparse
from contextlib import contextmanager
import hashlib
import io
import os
from pathlib import Path
import platform as host
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.request

from release import ROOT, validate_tag
import payload
from keyring_proxy import (KeyringProxy, SignatureRefused, canonical_base64, compiled_keys, key_id,
                           signature_key_id)

MINISIGN_URL = "https://github.com/jedisct1/minisign/releases/download/2.0.1/minisign-2.0.1-linux.tar.gz"
MINISIGN_ARCHIVE_SHA256 = "a6e6f0eb5affcd13b730fcd04acc0537c9260ef03eee0b510af2c35255c4273d"
MINISIGN_MEMBER = "minisign-linux/x86_64/minisign"
MINISIGN_SHA256 = "6f3e974ca588f930b0619063f8d81b99541755c53589b6d81869e126f58e5b0b"
MAX_ARCHIVE_LEN = 16 << 20
DOWNLOAD_TRIES = 3
DOWNLOAD_TIMEOUT = 60
DOWNLOAD_PAUSE = 5
SIGN_TIMEOUT = 120
KEY_VARIABLE = "RELEASE_SIGNING_KEY"
PASSWORD_VARIABLE = "RELEASE_SIGNING_PASSWORD"
ENVIRONMENT = "release-signing"
SECRET_KEY_LEN = 158
SECRET_KEY_ALGORITHMS = b"EdScB2"
SECRET_KEY_HEADER = "untrusted comment: minisign encrypted secret key\n"
SELF_TEST_VERSION = "0.0.0-self-test"
LINUX_MACHINES = ("x86_64", "amd64")
PROGRAM_MODE = 0o755


def trusted_comment(list_name, version, signed_at):
    return f"timestamp:{signed_at}\tfile:{list_name}\tversion:{version}"


def child_environment():
    return {"PATH": os.environ.get("PATH", os.defpath), "LANG": "C.UTF-8"}


def sha256(data):
    return hashlib.sha256(data).hexdigest()


class MinisignAdapter:
    def __init__(self, program, run=subprocess.run):
        self.program = str(program)
        self.run = run

    @classmethod
    def fetched(cls, folder, opener=urllib.request.urlopen, sleep=time.sleep, system=sys.platform,
                machine=None, run=subprocess.run):
        machine = (machine or host.machine()).lower()
        if not system.startswith("linux") or machine not in LINUX_MACHINES:
            raise ValueError(f"CI signs on ubuntu-24.04 x86-64, not on {system} {machine}")
        archive = downloaded(opener, sleep)
        if sha256(archive) != MINISIGN_ARCHIVE_SHA256:
            raise ValueError(f"{MINISIGN_URL} does not have the pinned SHA-256 {MINISIGN_ARCHIVE_SHA256}")
        with tarfile.open(fileobj=io.BytesIO(archive), mode="r:gz") as unpacked:
            members = [member for member in unpacked.getmembers() if member.name == MINISIGN_MEMBER]
            if len(members) != 1 or not members[0].isreg():
                raise ValueError(f"The minisign archive does not hold one regular file {MINISIGN_MEMBER}")
            with unpacked.extractfile(members[0]) as stream:
                data = stream.read()
        if sha256(data) != MINISIGN_SHA256:
            raise ValueError(f"{MINISIGN_MEMBER} does not have the pinned SHA-256 {MINISIGN_SHA256}")
        program = Path(folder) / "minisign"
        descriptor = os.open(program, os.O_WRONLY | os.O_CREAT | os.O_EXCL, PROGRAM_MODE)
        with os.fdopen(descriptor, "wb") as stream:
            stream.write(data)
        os.chmod(program, PROGRAM_MODE)
        return cls(program, run)

    def sign(self, key_file, password, listed, signature, comment):
        try:
            done = self.run([self.program, "-S", "-s", str(key_file), "-x", str(signature), "-t", comment,
                             "-m", str(listed)], input=password + b"\n", capture_output=True,
                            timeout=SIGN_TIMEOUT, start_new_session=True, env=child_environment(),
                            check=False)
        except subprocess.TimeoutExpired:
            raise ValueError(f"minisign did not sign {Path(listed).name} within {SIGN_TIMEOUT} s") from None
        if done.returncode != 0:
            said = (done.stdout + done.stderr).decode("utf-8", "replace").strip()
            if "wrong password" in said.lower():
                raise ValueError(f"{PASSWORD_VARIABLE} is not the password of {KEY_VARIABLE}: minisign "
                                 f"says {said!r}")
            raise ValueError(f"minisign did not sign {Path(listed).name} (exit {done.returncode}): {said}")

    def verified_comment(self, public_line, listed, signature):
        try:
            done = self.run([self.program, "-V", "-H", "-P", public_line, "-x", str(signature), "-m",
                             str(listed), "-Q"], capture_output=True, timeout=SIGN_TIMEOUT,
                            env=child_environment(), check=False)
        except subprocess.TimeoutExpired:
            raise ValueError(f"minisign did not check {Path(signature).name} within {SIGN_TIMEOUT} s") from None
        if done.returncode != 0:
            said = (done.stdout + done.stderr).decode("utf-8", "replace").strip()
            raise ValueError(f"minisign does not verify {Path(signature).name} under the CI key: {said}")
        return done.stdout.decode("utf-8", "replace").rstrip("\r\n")


def downloaded(opener, sleep):
    failure = None
    for attempt in range(DOWNLOAD_TRIES):
        if attempt:
            sleep(DOWNLOAD_PAUSE)
        try:
            with opener(MINISIGN_URL, timeout=DOWNLOAD_TIMEOUT) as response:
                data = response.read(MAX_ARCHIVE_LEN + 1)
        except OSError as error:
            failure = error
            continue
        if len(data) > MAX_ARCHIVE_LEN:
            raise ValueError(f"{MINISIGN_URL} is larger than {MAX_ARCHIVE_LEN} bytes")
        return data
    raise ValueError(f"minisign 2.0.1 could not be downloaded from {MINISIGN_URL} in {DOWNLOAD_TRIES} "
                     f"tries: {failure}")


def stored_key(environ):
    key = environ.get(KEY_VARIABLE, "")
    password = environ.get(PASSWORD_VARIABLE, "")
    for name, value in ((KEY_VARIABLE, key), (PASSWORD_VARIABLE, password)):
        if not value:
            raise ValueError(f"The {ENVIRONMENT} environment gives no {name}")
    raw = canonical_base64(key, SECRET_KEY_LEN)
    if raw is None or raw[:len(SECRET_KEY_ALGORITHMS)] != SECRET_KEY_ALGORITHMS:
        raise ValueError(f"{KEY_VARIABLE} is no password-protected minisign Ed25519 secret key line")
    if "\r" in password or "\n" in password:
        raise ValueError(f"{PASSWORD_VARIABLE} holds a line break")
    return key, os.fsencode(password)


@contextmanager
def private_key_file(key_line):
    folder = Path(tempfile.mkdtemp(prefix="gdl-signing-key-", dir=os.environ.get("RUNNER_TEMP") or None))
    try:
        path = folder / "ci.key"
        descriptor = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(descriptor, "w", encoding="ascii", newline="\n") as stream:
            stream.write(SECRET_KEY_HEADER + key_line + "\n")
        yield path
    finally:
        shutil.rmtree(folder, ignore_errors=True)


def check_signature(adapter, keyring, ci_line, listed, signature, version, comment):
    made = signature.read_bytes()
    try:
        keyring.verify_list(listed.read_bytes(), listed.name, version, made)
    except SignatureRefused as refusal:
        signer = signature_key_id(made)
        if signer is not None and signer != key_id(ci_line):
            raise ValueError(f"{signature.name} is signed by key {signer}, not the CI key {key_id(ci_line)} "
                             "of RELEASE_KEYS") from None
        raise ValueError(f"{signature.name} is not what launchers accept: {refusal}") from None
    shown = adapter.verified_comment(ci_line, listed, signature)
    if shown != comment:
        raise ValueError(f"minisign reads the trusted comment of {signature.name} as {shown!r}, not {comment!r}")


def signed_lists(folder, version, adapter, ci_line, key_file, password, clock=time.time):
    folder = Path(folder)
    keyring = KeyringProxy.of([ci_line])
    made = []
    try:
        for platform in payload.RELEASE_PLATFORMS:
            listed = folder / payload.checksums_asset(version, platform)
            signature = folder / payload.signature_asset(version, platform)
            if listed.is_symlink() or not listed.is_file():
                raise ValueError(f"{listed.name} is missing")
            if os.path.lexists(signature):
                raise ValueError(f"{signature.name} exists already; each list is signed once")
            comment = trusted_comment(listed.name, version, int(clock()))
            made.append(signature)
            adapter.sign(key_file, password, listed, signature, comment)
            check_signature(adapter, keyring, ci_line, listed, signature, version, comment)
            print(f"Signed and checked: {signature.name}")
    except BaseException:
        for signature in made:
            if os.path.lexists(signature):
                signature.unlink()
        raise
    return made


def self_test(adapter, ci_line, key_line, password, clock=time.time):
    with tempfile.TemporaryDirectory(prefix="gdl-signing-self-test-") as scratch:
        folder = Path(scratch)
        for platform in payload.RELEASE_PLATFORMS:
            stem = payload.asset_stem(SELF_TEST_VERSION, platform)
            names = (payload.launcher_asset(SELF_TEST_VERSION, platform),
                     payload.licences_asset(SELF_TEST_VERSION, platform))
            (folder / f"{stem}{payload.CHECKSUMS_SUFFIX}").write_bytes(
                "".join(f"{'0' * 64}  {name}\n" for name in names).encode("ascii"))
        with private_key_file(key_line) as key_file:
            signed_lists(folder, SELF_TEST_VERSION, adapter, ci_line, key_file, password, clock)
    print(f"The CI key {key_id(ci_line)} of RELEASE_KEYS signs checksum lists as launchers require.")


def sign_release(adapter, folder, version, ci_line, key_line, password, clock=time.time):
    with private_key_file(key_line) as key_file:
        return signed_lists(folder, version, adapter, ci_line, key_file, password, clock)


def main(argv=None, environ=None, adapter_factory=MinisignAdapter.fetched):
    environ = os.environ if environ is None else environ
    parser = argparse.ArgumentParser(description="Sign the release's checksum lists with the CI key.")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("self-test", help="sign scratch checksum lists to prove the stored key")
    signing = commands.add_parser("sign", help="sign both checksum lists in the release folder")
    signing.add_argument("--release-folder", required=True, type=Path)
    args = parser.parse_args(argv)
    try:
        ci_line = compiled_keys(ROOT).ci
        version = validate_tag(environ.get("RELEASE_TAG", ""))[1:] if args.command == "sign" else None
        key_line, password = stored_key(environ)
        with tempfile.TemporaryDirectory(prefix="gdl-minisign-", dir=environ.get("RUNNER_TEMP") or None) as tools:
            adapter = adapter_factory(Path(tools))
            if args.command == "sign":
                sign_release(adapter, args.release_folder, version, ci_line, key_line, password)
            else:
                self_test(adapter, ci_line, key_line, password)
    except ValueError as error:
        raise SystemExit(f"error: {error}") from None


if __name__ == "__main__":
    main()
