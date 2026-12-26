"""Exercise the public pack command using an isolated project."""

from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


SUFFIX = {"win32": ".dll", "darwin": ".dylib"}.get(sys.platform, ".so")


class PackagingTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.output = self.root / "Dist" / "Demo"
        (self.root / "Assets").mkdir()
        self.manifest = self.root / "Project.toml"
        self.manifest.write_text('[project]\nname = "Demo"\n')

    def pack(self, *args, success=True):
        result = subprocess.run(
            [str(self.cli), "pack", *args], cwd=self.root,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
        )
        self.assertEqual(result.returncode, 0 if success else 1, result.stdout)
        self.assertFalse(self.output.with_suffix(".packing").exists())
        return result.stdout

    def test_repack_and_failure(self):
        self.pack()
        self.assertTrue((self.output / "packs/app.zip").is_file())
        (self.root / "Assets/new.json").write_text("{}")
        self.pack("--format", "dir")
        self.assertFalse((self.output / "packs").exists())
        self.assertEqual((self.output / "Assets/new.json").read_text(), "{}")

        # A failed replacement must leave even the previous executable untouched.
        player = self.output / ("Demo.exe" if sys.platform == "win32" else "Demo")
        player.write_bytes(b"previous build")
        self.manifest.write_text(f'[project]\nname="Demo"\n[plugins]\npaths=["missing{SUFFIX}"]\n')
        self.pack(success=False)
        self.assertEqual(player.read_bytes(), b"previous build")
        self.assertTrue((self.output / "lyra.package.toml").is_file())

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


if __name__ == "__main__":
    PackagingTests.cli = Path(sys.argv.pop(1)).resolve()
    unittest.main()
