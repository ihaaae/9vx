"""Black-box contracts for offline, architecture-specific guest inputs."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
ASSETS = Path("guest/9front/arm64")


class GuestAssetsTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.project = Path(temporary.name)
        shutil.copytree(HERE / ASSETS, self.project / ASSETS)
        manifest = json.loads((HERE / ASSETS / "manifest.json").read_text())
        for name in manifest["project_sources"]:
            target = self.project / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(HERE / name, target)

    def install(self, *args):
        return subprocess.run([sys.executable, str(self.project / ASSETS / "assets.py"),
                               *args], cwd=self.project, capture_output=True, text=True)

    def test_offline_root_and_programs(self):
        result = self.install("root", "root")
        self.assertEqual(result.returncode, 0, result.stderr)
        root = self.project / "root"
        self.assertEqual((root / "arm64/bin/rc").read_bytes()[:4], bytes.fromhex("00008c47"))
        self.assertTrue((root / "lib/font/bit/vga/unicode.font").is_file())
        self.assertTrue((root / "lib/legal/mit").is_file())
        self.assertFalse((root / "cfg").exists())
        self.assertFalse((root / "usr").exists())
        self.assertFalse((root / "lib/font/bit/lucida").exists())
        result = self.install("program", "hello.arm64", ".")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual((self.project / "hello.arm64").read_bytes()[:4], bytes.fromhex("00008c47"))
        (self.project / "hello.c").write_text("changed guest source\n")
        (self.project / "hello.arm64").unlink()
        result = self.install("program", "hello.arm64", ".")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Guest sources changed: hello.c", result.stderr)
        self.assertFalse((self.project / "hello.arm64").exists())

    def test_corrupt_archive_does_not_install(self):
        archive = self.project / ASSETS / "assets.tar.gz"
        with archive.open("ab") as stream:
            stream.write(b"corrupted")
        result = self.install("root", "root")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("checksum mismatch", result.stderr)
        self.assertFalse((self.project / "root").exists())


if __name__ == "__main__":
    unittest.main()
