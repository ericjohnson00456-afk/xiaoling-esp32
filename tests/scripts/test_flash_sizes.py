import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
from check_flash_sizes import check_images


class FlashSizeTests(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        self.partitions = [
            SimpleNamespace(name="emoji", offset=0x303000, size=0x84000),
            SimpleNamespace(name="wake_word", offset=0x387000, size=0x1000),
            SimpleNamespace(name="respak", offset=0x388000, size=0x78000),
        ]
        self.manifest = {"partition-table": {"offset": "0x8000"}, "flash_files": {}}

    def image(self, offset, filename, size):
        self.manifest["flash_files"][hex(offset)] = filename
        with (self.root / filename).open("wb") as stream:
            stream.truncate(size)

    def check(self):
        check_images(self.root, self.manifest, self.partitions, 0x400000)

    def test_exact_fit_and_unwritten_partitions(self):
        self.image(0x303000, "emoji.bin", 0x84000)
        self.image(0x388000, "respak.bin", 0x78000)
        self.check()

    def test_release_respak_overflow(self):
        self.image(0x388000, "respak.bin", 0x78400)
        with self.assertRaisesRegex(ValueError, "respak.*492544.*491520.*overflow 1024"):
            self.check()

    def test_middle_partition_overflows_even_with_room_in_flash(self):
        self.image(0x303000, "emoji.bin", 0x84001)
        with self.assertRaisesRegex(ValueError, "emoji.*overflow 1 "):
            self.check()

    def test_unmapped_image_fails(self):
        self.image(0x388010, "respak.bin", 1)
        with self.assertRaisesRegex(ValueError, "no partition starts"):
            self.check()

    def test_oversized_merge_rejected_before_packaging(self):
        self.image(0, "merged-binary.bin", 0x400001)
        result = subprocess.run([
            sys.executable, str(ROOT / "scripts/package_release_artifacts.py"),
            "--build-dir", str(self.root), "--project-name", "sample",
            "--board", "board", "--flash-bytes", str(0x400000),
        ], text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("overflow 1 bytes", result.stderr)
        self.assertFalse(list(self.root.glob("board-*")))


if __name__ == "__main__":
    unittest.main()
