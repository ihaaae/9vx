"""Rasterize the bundled Micro Hei outlines into portable Plan 9 subfonts."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import shutil
import struct

from fontTools.ttLib import TTCollection
from PIL import Image, ImageDraw, ImageFont, features
import PIL

HERE = Path(__file__).resolve().parent
SOURCE_SHA256 = "e4bca8df123ce01b104780f576ea1a58b9a5ff1662a91124b6d3180cb6c88212"


def numbers(*values):
    return "".join(f"{value:11d} " for value in values).encode("ascii")


def install(root):
    source = HERE / "wqy-microhei.ttc"
    if hashlib.sha256(source.read_bytes()).hexdigest() != SOURCE_SHA256:
        raise ValueError("Micro Hei source checksum mismatch")
    destination = root / "lib/font/bit/microhei"
    fonts = []
    ascent = descent = 0
    with TTCollection(source) as collection:
        for face, family in enumerate(("regular", "mono")):
            # The missing-character slot uses the font's replacement glyph.
            codepoints = [0] + sorted(cp for cp in collection.fonts[face].getBestCmap() if cp >= 32)
            for scale in (1, 2):
                font = ImageFont.truetype(str(source), 16*scale, index=face,
                                          layout_engine=ImageFont.Layout.BASIC)
                boxes = {cp: font.getbbox(chr(cp or 0xFFFD), anchor="ls") for cp in codepoints}
                # Keep all accents and descenders, with identical logical line
                # metrics across faces and densities. Never crop tall glyphs.
                ascent = max(ascent, math.ceil(-min(box[1] for box in boxes.values())/scale))
                descent = max(descent, math.ceil(max(box[3] for box in boxes.values())/scale))
                fonts.append((family, scale, font, boxes))
    for family, scale, font, boxes in fonts:
        target = destination / family / f"{16*scale}a"
        target.mkdir(parents=True, exist_ok=True)
        height, baseline = (ascent+descent)*scale, ascent*scale
        mapping = [f"{height} {baseline}"]
        for page in sorted({cp//256 for cp in boxes}):
            codepoints = sorted(cp for cp in boxes if cp//256 == page)
            width = sum(boxes[cp][2]-boxes[cp][0] for cp in codepoints)
            atlas = Image.new("L", (width, height))
            draw = ImageDraw.Draw(atlas)
            entries = bytearray()
            x = 0
            for cp in codepoints:
                left, top, right, bottom = boxes[cp]
                character = chr(cp or 0xFFFD)
                advance = round(font.getlength(character))
                assert -128 <= left < 128 and 0 <= advance < 256
                assert 0 <= top+baseline <= bottom+baseline <= height < 256
                draw.text((x-left, baseline), character, font=font, fill=255, anchor="ls")
                entries.extend(struct.pack("<HBBbB", x, top+baseline, bottom+baseline, left, advance))
                x += right-left
            assert x < 65536
            entries.extend(struct.pack("<HBBbB", x, 0, 0, 0, 0))
            name = f"{page*256:06x}.bit"
            payload = (b"         k8 "+numbers(0, 0, width, height)+atlas.tobytes()
                       +numbers(len(codepoints), height, baseline)+entries)
            (target / name).write_bytes(payload)
            start = 0
            for i in range(1, len(codepoints)+1):
                if i == len(codepoints) or codepoints[i] != codepoints[i-1]+1:
                    mapping.append(f"0x{codepoints[start]:x} 0x{codepoints[i-1]:x} {start} {name}")
                    start = i
        (target / "font").write_text("\n".join(mapping)+"\n")
    for name in ("wqy-microhei.ttc", "LICENSE_Apache2.txt", "LICENSE_GPLv3.txt",
                 "AUTHORS.txt", "UPSTREAM-README.txt", "ChangeLog.txt", "README.md", "install.py"):
        shutil.copyfile(HERE / name, destination / name)
    report = {"source_sha256": SOURCE_SHA256, "pixel_sizes": [16, 32],
              "logical_height": ascent+descent, "logical_ascent": ascent,
              "glyphs": {family: len(boxes) for family, _, _, boxes in fonts},
              "pillow": PIL.__version__, "freetype": features.version("freetype2")}
    (destination / "conversion.json").write_text(json.dumps(report, indent=2)+"\n")
    print(json.dumps(report))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    install(parser.parse_args().root)
