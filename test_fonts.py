"""Public font-conversion contracts for offline, redistributable defaults."""
from pathlib import Path
import subprocess
import struct
import sys
import tempfile
import unittest

from PIL import Image

HERE = Path(__file__).resolve().parent


def glyph(directory, character):
    codepoint = ord(character)
    for line in (directory / "font").read_text().splitlines()[1:]:
        first, last, offset, name = line.split()
        if int(first, 0) <= codepoint <= int(last, 0):
            payload = (directory / name).read_bytes()
            channel, x0, y0, x1, y1 = payload[:60].split()
            assert channel == b"k8" and int(x0) == int(y0) == 0
            width, height = int(x1), int(y1)
            metrics = 60+width*height
            count, line_height, ascent = map(int, payload[metrics:metrics+36].split())
            assert len(payload) == metrics+36+6*(count+1)
            index = int(offset)+codepoint-int(first, 0)
            entry = metrics+36+6*index
            x, top, bottom, left, advance = struct.unpack_from("<HBBbB", payload, entry)
            end = struct.unpack_from("<H", payload, entry+6)[0]
            atlas = Image.frombytes("L", (width, height), payload[60:metrics])
            return atlas.crop((x, top, end, bottom)), advance, (line_height, ascent), left
    raise KeyError(character)


class DesktopFontsTest(unittest.TestCase):
    def test_outline_fonts_at_both_densities(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            subprocess.run([sys.executable, str(HERE / "fonts/microhei/install.py"), str(root)],
                           check=True, capture_output=True)
            fonts = root / "lib/font/bit/microhei"
            self.assertEqual((fonts / "wqy-microhei.ttc").read_bytes(),
                             (HERE / "fonts/microhei/wqy-microhei.ttc").read_bytes())
            self.assertEqual((fonts / "LICENSE_Apache2.txt").read_bytes(),
                             (HERE / "fonts/microhei/LICENSE_Apache2.txt").read_bytes())
            for family in ("regular", "mono"):
                with self.subTest(family=family):
                    small = fonts / family / "16a"
                    large = fonts / family / "32a"
                    w1, width1, metrics1, _ = glyph(small, "W")
                    w2, width2, metrics2, _ = glyph(large, "W")
                    i1 = glyph(small, "i")[1]
                    i2 = glyph(large, "i")[1]
                    self.assertEqual((width1, i1), (14, 4) if family == "regular" else (10, 10))
                    self.assertEqual((width2, i2), (28, 8) if family == "regular" else (19, 19))
                    self.assertEqual(metrics2, tuple(2*v for v in metrics1))
                    self.assertNotEqual(w2.tobytes(), w1.resize(w2.size, Image.Resampling.NEAREST).tobytes())
                    for directory, advance in ((small, 16), (large, 32)):
                        for character in "你台灣僅单，揾锕":
                            pixels, width, _, _ = glyph(directory, character)
                            self.assertEqual(width, advance)
                            self.assertIsNotNone(pixels.getbbox())
                            self.assertTrue(any(0 < value < 255 for value in pixels.tobytes()))
                        with self.assertRaises(KeyError):
                            glyph(directory, "𠮷")
                        self.assertIsNotNone(glyph(directory, "\0")[0].getbbox())


if __name__ == "__main__":
    unittest.main(verbosity=2)
