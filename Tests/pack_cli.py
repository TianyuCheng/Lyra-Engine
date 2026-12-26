"""Exercise the public pack command using an isolated project."""

from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile
import unittest


IS_MACOS = sys.platform == "darwin"
SUFFIX = {"win32": ".dll", "darwin": ".dylib"}.get(sys.platform, ".so")


class PackagingTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.output = self.root / "Dist" / ("Demo.app" if IS_MACOS else "Demo")
        self.resources = self.output / "Contents" / "Resources" if IS_MACOS else self.output
        self.player = (
            self.output / "Contents" / "MacOS" / "Demo"
            if IS_MACOS
            else self.output / ("Demo.exe" if sys.platform == "win32" else "Demo")
        )
        (self.root / "Assets").mkdir()
        self.manifest = self.root / "Project.toml"
        self.manifest.write_text('[project]\nname = "Demo"\n')

    def pack(self, *args, success=True, output=None):
        target = output or self.output
        result = subprocess.run(
            [str(self.cli), "pack", *args], cwd=self.root,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
        )
        self.assertEqual(result.returncode, 0 if success else 1, result.stdout)
        self.assertFalse(Path(str(target) + ".packing").exists())
        return result.stdout

    def test_repack_and_failure(self):
        self.pack()
        self.assertTrue((self.resources / "packs/app.zip").is_file())
        self.assertTrue(self.player.is_file())

        # Verify the staged executable resolves its runtime libraries and launches lyra-player.
        launch_args = ["-psn_0_12345", "--help"] if IS_MACOS else ["--help"]
        launch = subprocess.run(
            [str(self.player), *launch_args], cwd=self.root,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
        )
        self.assertEqual(launch.returncode, 0, launch.stdout)

        if IS_MACOS:
            plist_path = self.output / "Contents" / "Info.plist"
            self.assertTrue(plist_path.is_file())
            with plist_path.open("rb") as handle:
                info = plistlib.load(handle)
            self.assertEqual(info["CFBundleExecutable"], "Demo")
            self.assertEqual(info["CFBundleName"], "Demo")
            self.assertEqual(info["CFBundleIdentifier"], "com.lyraengine.Demo")
            self.assertEqual(info["CFBundlePackageType"], "APPL")
            self.assertTrue(info["NSHighResolutionCapable"])
            self.assertTrue((self.output / "Contents" / "Frameworks" / "lyra-player.dylib").is_file())
            self.assertTrue((self.output / "Contents" / "Frameworks" / "lyra-engine.dylib").is_file())

        (self.root / "Assets/new.json").write_text("{}")
        self.pack("--format", "dir")
        self.assertFalse((self.resources / "packs").exists())
        self.assertEqual((self.resources / "Assets/new.json").read_text(), "{}")

        # A failed replacement must leave even the previous executable untouched.
        self.player.write_bytes(b"previous build")
        self.manifest.write_text(f'[project]\nname="Demo"\n[plugins]\npaths=["missing{SUFFIX}"]\n')
        self.pack(success=False)
        self.assertEqual(self.player.read_bytes(), b"previous build")
        self.assertTrue((self.resources / "lyra.package.toml").is_file())

    def test_duplicate_plugins(self):
        for folder in ("Build", "Binaries"):
            (self.root / folder).mkdir()
            (self.root / folder / ("script" + SUFFIX)).write_text(folder)
        self.assertIn("conflicts", self.pack(success=False))
        self.assertFalse(self.output.exists())

    def test_runtime_collision(self):
        plugin = "lyra-player" + SUFFIX
        (self.root / plugin).write_text("project plugin")
        self.manifest.write_text(f'[project]\nname="Demo"\n[plugins]\npaths=["{plugin}"]\n')
        self.assertIn("conflicts", self.pack(success=False))
        self.assertFalse(self.output.exists())

    def test_unrelated_output(self):
        self.output.mkdir(parents=True)
        keep = self.output / "keep.txt"
        keep.write_text("original")
        self.pack(success=False)
        self.assertEqual(keep.read_text(), "original")

    @unittest.skipUnless(IS_MACOS, "macOS .app bundle test")
    def test_macos_bundle_out_and_metadata(self):
        self.manifest.write_text(
            '[project]\nname = "Demo"\nbundle_id = "com.example.demo"\nversion = "2.3.4"\n'
        )
        custom = self.root / "CustomRelease"
        expected = self.root / "CustomRelease.app"
        self.pack("-o", str(custom), output=expected)
        with (expected / "Contents" / "Info.plist").open("rb") as handle:
            info = plistlib.load(handle)
        self.assertEqual(info["CFBundleIdentifier"], "com.example.demo")
        self.assertEqual(info["CFBundleShortVersionString"], "2.3.4")
        self.assertEqual(info["CFBundleVersion"], "2.3.4")


if __name__ == "__main__":
    PackagingTests.cli = Path(sys.argv.pop(1)).resolve()
    unittest.main()
