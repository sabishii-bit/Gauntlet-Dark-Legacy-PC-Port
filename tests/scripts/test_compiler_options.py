import pathlib
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
CHECKED_MODE = {"MSVC": {"_MSVC_STL_HARDENING=1"},
                "GNU": {"_GLIBCXX_ASSERTIONS", "_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST"}}


@unittest.skipUnless(shutil.which("cmake"), "CMake is required for script-only contract checks")
class CheckedModeOptionTests(unittest.TestCase):
    def private_settings(self, compiler, hardened):
        with tempfile.TemporaryDirectory(prefix="compiler-options-") as temporary:
            script = pathlib.Path(temporary) / "options.cmake"
            script.write_text(
                'cmake_minimum_required(VERSION 3.30)\n'
                'function(target_compile_options target visibility)\n'
                '    foreach(setting IN LISTS ARGN)\n'
                '        message("${target} ${visibility} <${setting}>")\n'
                '    endforeach()\n'
                'endfunction()\n'
                'function(target_compile_definitions)\n'
                '    target_compile_options(${ARGV})\n'
                'endfunction()\n'
                f'include("{(ROOT / "cmake" / "GdlCompilerOptions.cmake").as_posix()}")\n'
                f'include("{(ROOT / "cmake" / "GdlHardening.cmake").as_posix()}")\n'
                f'set(MSVC {"TRUE" if compiler == "MSVC" else "FALSE"})\n'
                f'set(CMAKE_CXX_COMPILER_ID {compiler})\n'
                f'{hardened}\n'
                'gdl_apply_compiler_options(sample)\n',
                encoding="utf-8")
            result = subprocess.run([shutil.which("cmake"), "-P", str(script)], cwd=temporary,
                                    capture_output=True, text=True, check=False)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        prefix = "sample PRIVATE <"
        lines = result.stderr.splitlines()
        self.assertTrue(lines and all(line.startswith(prefix) for line in lines), result.stderr)
        return {line[len(prefix):-1] for line in lines}

    def test_the_option_adds_only_the_checked_mode_to_a_target(self):
        for compiler, checked_mode in CHECKED_MODE.items():
            with self.subTest(compiler=compiler):
                plain = self.private_settings(compiler, "set(GDL_HARDEN_ALL OFF)")
                self.assertEqual(self.private_settings(compiler, "set(GDL_HARDEN_ALL ON)"),
                                 plain | checked_mode)

    def test_a_target_is_not_in_the_checked_mode_without_the_option(self):
        for compiler, checked_mode in CHECKED_MODE.items():
            for hardened in ("set(GDL_HARDEN_ALL OFF)", "unset(GDL_HARDEN_ALL)"):
                with self.subTest(compiler=compiler, hardened=hardened):
                    self.assertFalse(self.private_settings(compiler, hardened) & checked_mode)


if __name__ == "__main__":
    unittest.main()
