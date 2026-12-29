import pathlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / "scripts" / "checks"))
import isolated_tree_builder


def write_cache(root, preset, **changes):
    entries = {"CMAKE_HOME_DIRECTORY": str(root), "CMAKE_GENERATOR": "Ninja",
               "CMAKE_BUILD_TYPE": "Debug", "VCPKG_TARGET_TRIPLET": "x64-linux", **changes}
    binary = root / "build" / preset
    binary.mkdir(parents=True, exist_ok=True)
    (binary / "CMakeCache.txt").write_text(
        "".join(f"{name}:STRING={value}\n" for name, value in entries.items()), encoding="utf-8")
    return binary


class IsolatedTreeBuilderTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = pathlib.Path(temporary.name).resolve()
        self.isolated = self.root / "build/alone"

    def configure(self, *settings):
        return isolated_tree_builder.configure_command(self.root, "special", "ordinary",
                                                       self.isolated, settings)

    def test_the_tree_is_named_with_its_settings_and_never_finds_game_data(self):
        self.assertEqual(self.configure("-DONE=1", "-DTWO=2"),
                         ["cmake", "--preset", "special", "-B", str(self.isolated),
                          "-DONE=1", "-DTWO=2", "-DGDL_BUILD_TESTS=ON",
                          f"-DGDL_ASSET_DIR={self.isolated / 'no-assets'}",
                          f"-DGDL_UNPACKED_DIR={self.isolated / 'no-unpacked'}",
                          f"-DVCPKG_INSTALLED_DIR={self.isolated / 'vcpkg_installed'}",
                          "-DVCPKG_MANIFEST_INSTALL=ON"])
        self.assertEqual(list(self.root.iterdir()), [])

    def test_only_a_complete_dependency_tree_is_reused(self):
        installed = write_cache(self.root, "ordinary") / "vcpkg_installed"
        own = [f"-DVCPKG_INSTALLED_DIR={self.isolated / 'vcpkg_installed'}",
               "-DVCPKG_MANIFEST_INSTALL=ON"]
        self.assertEqual(self.configure()[-2:], own)
        (installed / "x64-linux/include").mkdir(parents=True)
        self.assertEqual(self.configure()[-2:], own)
        (installed / "vcpkg").mkdir()
        (installed / "vcpkg/status").write_text("Package: catch2\n", encoding="utf-8")
        self.assertEqual(self.configure()[-2:], [f"-DVCPKG_INSTALLED_DIR={installed}",
                                                 "-DVCPKG_MANIFEST_INSTALL=OFF"])
        (installed / "x64-linux/include").rmdir()
        self.assertEqual(self.configure()[-2:], own)

    def test_an_existing_tree_needs_the_ordinary_one_to_be_checked_against(self):
        write_cache(self.root, "alone")
        with self.assertRaisesRegex(ValueError, "Configure ordinary first"):
            self.configure()

    def test_a_tree_of_another_kind_is_refused_by_what_differs(self):
        write_cache(self.root, "ordinary")
        for name, value, reason in (
                ("CMAKE_HOME_DIRECTORY", str(self.root / "foreign"), "Not this project's"),
                ("CMAKE_GENERATOR", "Visual Studio 17 2022", "Not this project's"),
                ("CMAKE_BUILD_TYPE", "RelWithDebInfo", "different CMAKE_BUILD_TYPE"),
                ("VCPKG_TARGET_TRIPLET", "x64-windows-static", "different VCPKG_TARGET_TRIPLET")):
            with self.subTest(name=name):
                write_cache(self.root, "alone", **{name: value})
                with self.assertRaisesRegex(ValueError, reason):
                    self.configure()

    def test_unresolved_or_missing_detected_compiler_cannot_prove_equivalence(self):
        with self.assertRaises(ValueError):
            isolated_tree_builder.compiler_identity(self.root, {})
        record = self.root / "CMakeFiles/3.31.6/CMakeCXXCompiler.cmake"
        record.parent.mkdir(parents=True)
        record.write_text('set(CMAKE_CXX_COMPILER "cl")\n'
                          'set(CMAKE_CXX_COMPILER_ID "MSVC")\n'
                          'set(CMAKE_CXX_COMPILER_VERSION "19.44")\n', encoding="utf-8")
        with self.assertRaises(ValueError):
            isolated_tree_builder.compiler_identity(self.root, {})


if __name__ == "__main__":
    unittest.main()
