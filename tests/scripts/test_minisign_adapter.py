import base64
import contextlib
import hashlib
import io
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / "scripts" / "release"))
import minisign_adapter
from minisign_adapter import (KEY_VARIABLE, PASSWORD_VARIABLE, SECRET_KEY_HEADER, MinisignAdapter,
                              private_key_file, self_test, sign_release, stored_key)
import minisign_fixtures
from minisign_fixtures import CI_STAND_IN, OFFLINE_STAND_IN, public_line
import payload
from keyring_proxy import key_id, rust_lines

VERSION = "1.0.2-beta"
PASSWORD = "correct horse é"
KEY_LINE = base64.b64encode(b"EdScB2" + bytes(152)).decode("ascii")
SECRETS = {KEY_VARIABLE: KEY_LINE, PASSWORD_VARIABLE: PASSWORD}
CI_LINE = public_line(CI_STAND_IN)
CLOCK = 1797714476


def tarball(members):
    stream = io.BytesIO()
    with tarfile.open(fileobj=stream, mode="w:gz") as archive:
        for name, data, kind in members:
            info = tarfile.TarInfo(name)
            info.type = kind
            info.size = len(data) if kind == tarfile.REGTYPE else 0
            info.mode = 0o644
            if kind == tarfile.SYMTYPE:
                info.linkname = "/bin/sh"
            archive.addfile(info, io.BytesIO(data) if kind == tarfile.REGTYPE else None)
    return stream.getvalue()


PROGRAM = b"\x7fELF a static minisign"
GOOD_ARCHIVE = tarball([("._minisign-linux", b"apple", tarfile.REGTYPE),
                        ("minisign-linux/aarch64/minisign", b"arm", tarfile.REGTYPE),
                        ("minisign-linux/x86_64/._minisign", b"apple", tarfile.REGTYPE),
                        (minisign_adapter.MINISIGN_MEMBER, PROGRAM, tarfile.REGTYPE)])


class Response(io.BytesIO):
    pass


class Opener:
    def __init__(self, *answers):
        self.answers = list(answers)
        self.calls = []

    def __call__(self, url, timeout=None):
        self.calls.append((url, timeout))
        answer = self.answers.pop(0)
        if isinstance(answer, BaseException):
            raise answer
        return Response(answer)


class FakeMinisign:
    def __init__(self, key=CI_STAND_IN, sign_code=0, shown=None, said=b""):
        self.key = key
        self.sign_code = sign_code
        self.shown = shown
        self.said = said
        self.calls = []
        self.key_files = []

    def __call__(self, argv, **options):
        self.calls.append((list(argv), options))
        if argv[1] == "-S":
            flags = {argv[index]: argv[index + 1] for index in range(2, len(argv) - 1, 2)}
            key_file = Path(flags["-s"])
            self.key_files.append((key_file, key_file.read_text(encoding="ascii"),
                                   key_file.stat().st_mode & 0o777, key_file.parent.stat().st_mode & 0o777))
            if self.sign_code:
                return subprocess.CompletedProcess(argv, self.sign_code, b"", self.said)
            listed = Path(flags["-m"]).read_bytes()
            Path(flags["-x"]).write_bytes(
                minisign_fixtures.signature(self.key, listed, flags["-t"]).encode("utf-8"))
            return subprocess.CompletedProcess(argv, 0, b"", b"")
        signature = Path(argv[argv.index("-x") + 1]).read_text(encoding="utf-8")
        comment = rust_lines(signature)[2][len("trusted comment: "):]
        shown = comment if self.shown is None else self.shown
        return subprocess.CompletedProcess(argv, 0, (shown + "\n").encode("utf-8"), b"")


class MinisignAdapterTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="gdl minisign tests ")
        self.addCleanup(temporary.cleanup)
        self.folder = Path(temporary.name)
        self.releases = self.folder / "release-assets"
        self.releases.mkdir()
        for platform in payload.RELEASE_PLATFORMS:
            self.list_path(platform).write_bytes(f"{'1' * 64}  {platform}\n".encode("ascii"))

    def list_path(self, platform, version=VERSION):
        return self.releases / payload.checksums_asset(version, platform)

    def sig_path(self, platform, version=VERSION):
        return self.releases / payload.signature_asset(version, platform)

    def fetched(self, opener, **options):
        tools = self.folder / "tools"
        tools.mkdir(exist_ok=True)
        options.setdefault("system", "linux")
        options.setdefault("machine", "x86_64")
        return MinisignAdapter.fetched(tools, opener=opener, sleep=lambda _: None, **options)

    def enter_pins(self, archive, program):
        stack = contextlib.ExitStack()
        stack.enter_context(mock.patch.object(minisign_adapter, "MINISIGN_ARCHIVE_SHA256",
                                              hashlib.sha256(archive).hexdigest()))
        stack.enter_context(mock.patch.object(minisign_adapter, "MINISIGN_SHA256",
                                              hashlib.sha256(program).hexdigest()))
        self.addCleanup(stack.close)
        return stack

    def sign(self, fake, version=VERSION):
        adapter = MinisignAdapter("minisign", run=fake)
        with contextlib.redirect_stdout(io.StringIO()):
            return sign_release(adapter, self.releases, version, CI_LINE, KEY_LINE, PASSWORD.encode("utf-8"),
                                clock=lambda: CLOCK)

    def test_the_pins_name_minisign_2_0_1_for_linux_by_digest(self):
        self.assertTrue(minisign_adapter.MINISIGN_URL.startswith(
            "https://github.com/jedisct1/minisign/releases/download/2.0.1/"))
        for pin in (minisign_adapter.MINISIGN_ARCHIVE_SHA256, minisign_adapter.MINISIGN_SHA256):
            self.assertRegex(pin, "^[0-9a-f]{64}$")
        self.assertEqual(minisign_adapter.MINISIGN_MEMBER, "minisign-linux/x86_64/minisign")

    def test_only_the_pinned_member_is_taken_from_the_pinned_archive(self):
        self.enter_pins(GOOD_ARCHIVE, PROGRAM)
        opener = Opener(GOOD_ARCHIVE)
        adapter = self.fetched(opener)
        self.assertEqual(opener.calls, [(minisign_adapter.MINISIGN_URL, minisign_adapter.DOWNLOAD_TIMEOUT)])
        program = Path(adapter.program)
        self.assertEqual(program.read_bytes(), PROGRAM)
        self.assertEqual(sorted(path.name for path in program.parent.iterdir()), ["minisign"])
        if os.name == "posix":
            self.assertEqual(program.stat().st_mode & 0o777, 0o755)

    def test_an_archive_or_program_off_its_pin_is_refused(self):
        with self.assertRaisesRegex(ValueError, "does not have the pinned SHA-256"):
            self.fetched(Opener(GOOD_ARCHIVE))
        self.enter_pins(GOOD_ARCHIVE, b"another program")
        with self.assertRaisesRegex(ValueError, f"{minisign_adapter.MINISIGN_MEMBER} does not have the pinned"):
            self.fetched(Opener(GOOD_ARCHIVE))
        self.assertFalse((self.folder / "tools" / "minisign").exists())

    def test_an_archive_without_one_regular_program_is_refused(self):
        member = minisign_adapter.MINISIGN_MEMBER
        for label, members in (
                ("missing", [("minisign-linux/aarch64/minisign", PROGRAM, tarfile.REGTYPE)]),
                ("a link", [(member, b"", tarfile.SYMTYPE)]),
                ("twice", [(member, PROGRAM, tarfile.REGTYPE), (member, PROGRAM, tarfile.REGTYPE)])):
            archive = tarball(members)
            with self.subTest(label=label), mock.patch.object(
                    minisign_adapter, "MINISIGN_ARCHIVE_SHA256", hashlib.sha256(archive).hexdigest()):
                with self.assertRaisesRegex(ValueError, "does not hold one regular file"):
                    self.fetched(Opener(archive))

    def test_a_failed_download_is_tried_again_then_refused(self):
        self.enter_pins(GOOD_ARCHIVE, PROGRAM)
        self.fetched(Opener(OSError("reset"), GOOD_ARCHIVE))
        (self.folder / "tools" / "minisign").unlink()
        opener = Opener(*[OSError("timed out")] * minisign_adapter.DOWNLOAD_TRIES)
        with self.assertRaisesRegex(ValueError, "could not be downloaded .* 3 tries: timed out"):
            self.fetched(opener)
        self.assertEqual(len(opener.calls), minisign_adapter.DOWNLOAD_TRIES)
        with mock.patch.object(minisign_adapter, "MAX_ARCHIVE_LEN", 10), \
                self.assertRaisesRegex(ValueError, "larger than 10 bytes"):
            self.fetched(Opener(GOOD_ARCHIVE))

    def test_signing_runs_only_on_linux_x86_64(self):
        for system, machine in (("win32", "AMD64"), ("darwin", "x86_64"), ("linux", "aarch64")):
            with self.subTest(system=system, machine=machine), self.assertRaisesRegex(
                    ValueError, "CI signs on ubuntu-24.04 x86-64"):
                self.fetched(Opener(), system=system, machine=machine)

    def test_missing_or_malformed_secrets_are_refused_by_name_without_their_values(self):
        cases = [({PASSWORD_VARIABLE: PASSWORD}, f"gives no {KEY_VARIABLE}"),
                 ({KEY_VARIABLE: "", PASSWORD_VARIABLE: PASSWORD}, f"gives no {KEY_VARIABLE}"),
                 ({KEY_VARIABLE: KEY_LINE}, f"gives no {PASSWORD_VARIABLE}"),
                 ({KEY_VARIABLE: KEY_LINE, PASSWORD_VARIABLE: ""}, f"gives no {PASSWORD_VARIABLE}")]
        raw = base64.b64decode(KEY_LINE)
        for broken in (KEY_LINE[:-4], KEY_LINE + "=", " " + KEY_LINE,
                       base64.b64encode(b"Ed\0\0B2" + raw[6:]).decode(),
                       base64.b64encode(b"EDScB2" + raw[6:]).decode(),
                       KEY_LINE[:-1] + ("B" if KEY_LINE[-1] != "B" else "C")):
            cases.append(({KEY_VARIABLE: broken, PASSWORD_VARIABLE: PASSWORD},
                          f"{KEY_VARIABLE} is no password-protected minisign Ed25519 secret key"))
        for password in ("a\nb", "trailing\r", "\n"):
            cases.append(({KEY_VARIABLE: KEY_LINE, PASSWORD_VARIABLE: password},
                          f"{PASSWORD_VARIABLE} holds a line break"))
        for environ, message in cases:
            with self.subTest(environ=sorted(environ)), self.assertRaisesRegex(ValueError, message) as caught:
                stored_key(environ)
            for value in environ.values():
                if value:
                    self.assertNotIn(value, str(caught.exception))
        self.assertEqual(stored_key(SECRETS), (KEY_LINE, PASSWORD.encode("utf-8")))

    def test_each_list_is_signed_for_its_release_with_the_password_on_stdin(self):
        fake = FakeMinisign()
        made = self.sign(fake)
        self.assertEqual(made, [self.sig_path(platform) for platform in payload.RELEASE_PLATFORMS])
        signs = [(argv, options) for argv, options in fake.calls if argv[1] == "-S"]
        checks = [(argv, options) for argv, options in fake.calls if argv[1] == "-V"]
        self.assertEqual(len(signs), 2)
        self.assertEqual(len(checks), 2)
        for (argv, options), platform in zip(signs, payload.RELEASE_PLATFORMS):
            name = payload.checksums_asset(VERSION, platform)
            self.assertEqual(argv[argv.index("-t") + 1], f"timestamp:{CLOCK}\tfile:{name}\tversion:{VERSION}")
            self.assertEqual(argv[argv.index("-m") + 1], str(self.list_path(platform)))
            self.assertEqual(argv[argv.index("-x") + 1], str(self.sig_path(platform)))
            self.assertEqual(options["input"], PASSWORD.encode("utf-8") + b"\n")
            self.assertTrue(options["start_new_session"])
            self.assertEqual(options["timeout"], minisign_adapter.SIGN_TIMEOUT)
            self.assertEqual(sorted(options["env"]), ["LANG", "PATH"])
            self.assertFalse(any(PASSWORD in part or KEY_LINE in part for part in argv))
        for argv, options in checks:
            self.assertEqual(argv[1:5], ["-V", "-H", "-P", CI_LINE])
            self.assertNotIn("input", options)
            self.assertEqual(sorted(options["env"]), ["LANG", "PATH"])

    def test_the_key_file_is_private_while_signing_and_gone_afterwards(self):
        for fake in (FakeMinisign(), FakeMinisign(sign_code=2, said=b"Wrong password for that key\n")):
            with self.subTest(code=fake.sign_code), contextlib.suppress(ValueError):
                self.sign(fake)
            for signature in self.releases.glob("*.sig"):
                signature.unlink()
            key_file, text, mode, folder_mode = fake.key_files[0]
            self.assertEqual(text, SECRET_KEY_HEADER + KEY_LINE + "\n")
            self.assertFalse(key_file.exists())
            self.assertFalse(key_file.parent.exists())
            if os.name == "posix":
                self.assertEqual((mode, folder_mode), (0o600, 0o700))
        with private_key_file(KEY_LINE) as path:
            self.assertEqual(path.read_bytes(), (SECRET_KEY_HEADER + KEY_LINE + "\n").encode("ascii"))
        self.assertFalse(path.parent.exists())

    def test_a_list_signed_already_is_never_signed_again(self):
        platform = payload.RELEASE_PLATFORMS[-1]
        self.sig_path(platform).write_bytes(b"an earlier signature")
        fake = FakeMinisign()
        with self.assertRaisesRegex(ValueError, "exists already"):
            self.sign(fake)
        self.assertEqual(self.sig_path(platform).read_bytes(), b"an earlier signature")
        self.assertFalse(self.sig_path(payload.RELEASE_PLATFORMS[0]).exists())
        self.list_path(platform).unlink()
        self.sig_path(platform).unlink()
        with self.assertRaisesRegex(ValueError, f"{payload.checksums_asset(VERSION, platform)} is missing"):
            self.sign(FakeMinisign())

    def test_a_wrong_password_signs_nothing_and_names_the_password_secret(self):
        fake = FakeMinisign(sign_code=2, said=b"Wrong password for that key\n")
        with self.assertRaisesRegex(ValueError, f"^{PASSWORD_VARIABLE} is not the password of {KEY_VARIABLE}"):
            self.sign(fake)
        self.assertEqual([path.name for path in self.releases.iterdir() if path.suffix == ".sig"], [])
        with self.assertRaisesRegex(ValueError, r"did not sign .* \(exit 1\): no such file"):
            self.sign(FakeMinisign(sign_code=1, said=b"no such file\n"))

    def test_a_key_other_than_the_compiled_ci_key_is_refused_by_both_ids(self):
        with self.assertRaises(ValueError) as caught:
            self.sign(FakeMinisign(key=OFFLINE_STAND_IN))
        self.assertIn(f"signed by key {key_id(public_line(OFFLINE_STAND_IN))}, not the CI key {key_id(CI_LINE)}",
                      str(caught.exception))
        self.assertEqual([path for path in self.releases.iterdir() if path.suffix == ".sig"], [])

    def test_minisign_reading_another_trusted_comment_is_refused(self):
        with self.assertRaisesRegex(ValueError, "minisign reads the trusted comment"):
            self.sign(FakeMinisign(shown="timestamp:1\tfile:other\tversion:0"))
        self.assertEqual([path for path in self.releases.iterdir() if path.suffix == ".sig"], [])

    def test_the_self_test_signs_scratch_lists_of_a_version_no_release_has(self):
        fake = FakeMinisign()
        adapter = MinisignAdapter("minisign", run=fake)
        with contextlib.redirect_stdout(io.StringIO()) as shown:
            self_test(adapter, CI_LINE, KEY_LINE, PASSWORD.encode("utf-8"), clock=lambda: CLOCK)
        signed = [Path(argv[argv.index("-m") + 1]) for argv, _ in fake.calls if argv[1] == "-S"]
        self.assertEqual([path.name for path in signed],
                         [payload.checksums_asset(minisign_adapter.SELF_TEST_VERSION, platform)
                          for platform in payload.RELEASE_PLATFORMS])
        self.assertFalse(any(path.parent.exists() for path in signed))
        self.assertTrue(all(self.releases not in path.parents for path in signed))
        self.assertIn(f"The CI key {key_id(CI_LINE)} of RELEASE_KEYS", shown.getvalue())

    def test_the_command_line_signs_with_the_tags_version_and_refuses_without_secrets(self):
        minisign_fixtures.write_launcher_sources(self.folder, (public_line(OFFLINE_STAND_IN), CI_LINE))
        fake = FakeMinisign()
        factory = mock.Mock(side_effect=lambda tools: MinisignAdapter(tools / "minisign", run=fake))
        environ = {**SECRETS, "RELEASE_TAG": f"v{VERSION}"}
        with mock.patch.object(minisign_adapter, "ROOT", self.folder), mock.patch.object(
                minisign_adapter, "validate_tag", side_effect=lambda tag: tag), contextlib.redirect_stdout(
                io.StringIO()):
            minisign_adapter.main(["sign", "--release-folder", str(self.releases)], environ, factory)
            self.assertTrue(all(self.sig_path(platform).is_file() for platform in payload.RELEASE_PLATFORMS))
            minisign_adapter.main(["self-test"], SECRETS, factory)
            for argv, environ, message in (
                    (["self-test"], {}, f"error: The release-signing environment gives no {KEY_VARIABLE}"),
                    (["sign", "--release-folder", str(self.releases)], {**SECRETS, "RELEASE_TAG": f"v{VERSION}"},
                     "error: .* exists already")):
                with self.subTest(argv=argv), self.assertRaisesRegex(SystemExit, message):
                    minisign_adapter.main(argv, environ, factory)
        minisign_fixtures.write_launcher_sources(self.folder, (CI_LINE,))
        with mock.patch.object(minisign_adapter, "ROOT", self.folder), \
                self.assertRaisesRegex(SystemExit, "error: keyring.rs holds 1 release keys"):
            minisign_adapter.main(["self-test"], SECRETS, factory)
        self.assertEqual(factory.call_count, 3)

    def test_the_tag_must_be_the_version_being_signed(self):
        with self.assertRaisesRegex(SystemExit, "error: Tag 'v0.0.1' must equal"):
            minisign_adapter.main(["sign", "--release-folder", str(self.releases)],
                                  {**SECRETS, "RELEASE_TAG": "v0.0.1"}, mock.Mock())


if __name__ == "__main__":
    unittest.main()
