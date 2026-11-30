"""Install the VGA/WenQuanYi font: python3 install.py /path/to/prepared/root.

Converted for 9vx on 2026-11-10; GPL-2.0 with the upstream font exception.
See COPYING, UPSTREAM-README and README.md beside this script.
"""
import argparse
import hashlib
import json
import posixpath
import shutil
import struct
from pathlib import Path

from PIL import Image
from PIL.PcfFontFile import PcfFontFile, PCF_BDF_ENCODINGS

HERE = Path(__file__).resolve().parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('root', type=Path)
ROOT = parser.parse_args().root
DEST = ROOT / 'lib/font/bit/wqy14-vga'
FONT = '/lib/font/bit/wqy14-vga/unicode.font'
RANGES = [(0x2E80, 0x303F), (0x3100, 0x312F), (0x31A0, 0x33FF),
          (0x3400, 0x4DBF), (0x4E00, 0x9FFF), (0xF900, 0xFAFF),
          (0xFE10, 0xFE1F), (0xFE30, 0xFE4F), (0xFF01, 0xFF60), (0xFFE0, 0xFFE6)]
ASCENT, HEIGHT = 13, 17  # 13px above baseline; keep VGA's 4px descent.


def numbers(*values):
    return ''.join(f'{v:11d} ' for v in values).encode('ascii')


source = HERE/'source.pcf'
expected = '4fdd52dd970801b0989ce1c30a894455af25be8230fda06b49930233b4ce71df'
assert hashlib.sha256(source.read_bytes()).hexdigest() == expected
with source.open('rb') as stream:
    pcf = PcfFontFile(stream)
    metrics = pcf._load_metrics()
    bitmaps = pcf._load_bitmaps(metrics)
    fp, _, u16, _ = pcf._getformat(PCF_BDF_ENCODINGS)
    lo, hi, rlo, rhi, _ = [u16(fp.read(2)) for _ in range(5)]
    indices = [u16(fp.read(2)) for _ in range((hi-lo+1)*(rhi-rlo+1))]

glyphs, omitted = {}, {}
for row in range(rlo, rhi+1):
    for col in range(lo, hi+1):
        cp = row*256+col
        if not any(a <= cp <= b for a, b in RANGES):
            continue
        ix = indices[(row-rlo)*(hi-lo+1)+col-lo]
        if ix == 65535:
            continue
        w, h, left, right, advance, ascent, descent, _ = metrics[ix]
        if ascent > ASCENT or descent > HEIGHT-ASCENT:
            omitted[f'U+{cp:04X} {chr(cp)}'] = {'ascent': ascent, 'descent': descent}
            continue
        assert 0 < advance < 256 and -128 <= left < 128
        glyphs[cp] = (bitmaps[ix], left, advance, ASCENT-ascent)

DEST.mkdir(parents=True, exist_ok=True)
mapping = [f'{HEIGHT} {ASCENT}']
for page in sorted({cp//256 for cp in glyphs}):
    cps = sorted(cp for cp in glyphs if cp//256 == page)
    # Subfont indices are compact; ranges below carry explicit index offsets.
    atlas = Image.new('1', (sum(glyphs[cp][0].width for cp in cps), HEIGHT))
    entries = bytearray()
    x = 0
    for cp in cps:
        bitmap, left, advance, y = glyphs[cp]
        atlas.paste(bitmap, (x, y))
        entries.extend(struct.pack('<HBBbB', x, y, y+bitmap.height, left, advance))
        x += bitmap.width
    entries.extend(struct.pack('<HBBbB', x, 0, 0, 0, 0))
    name = f'{page*256:04x}.14'
    payload = (b'         k1 '+numbers(0, 0, atlas.width, HEIGHT)+atlas.tobytes()
               +numbers(len(cps), HEIGHT, ASCENT)+entries)
    (DEST/name).write_bytes(payload)
    # Verify the serialized image and metrics independently of the writer loop.
    offset = 60+((atlas.width+7)//8)*HEIGHT
    assert len(payload) == offset+36+6*(len(cps)+1)
    roundtrip = Image.frombytes('1', atlas.size, payload[60:offset])
    for i, cp in enumerate(cps):
        sx, top, bottom, left, advance = struct.unpack_from('<HBBbB', payload, offset+36+i*6)
        ex = struct.unpack_from('<H', payload, offset+36+(i+1)*6)[0]
        original, origleft, origadvance, origy = glyphs[cp]
        assert roundtrip.crop((sx, top, ex, bottom)).tobytes() == original.tobytes()
        assert (left, advance, top) == (origleft, origadvance, origy)
    start = 0
    for i in range(1, len(cps)+1):
        if i == len(cps) or cps[i] != cps[i-1]+1:
            mapping.append(f'0x{cps[start]:04x} 0x{cps[i-1]:04x} {start} {name}')
            start = i

# Prefix only present glyphs. All other code points keep the stock mapping,
# including its order; overlapping ranges do not provide per-glyph fallback.
stock = (ROOT/'lib/font/bit/vga/unicode.font').read_text().splitlines()
for line in stock[1:]:
    fields = line.split()
    if len(fields) in (3, 4):
        fields[-1] = posixpath.normpath(posixpath.join('/lib/font/bit/vga', fields[-1]))
        mapping.append(' '.join(fields))
(DEST/'unicode.font').write_text('\n'.join(mapping)+'\n')
for name in ('source.pcf', 'COPYING', 'UPSTREAM-README', 'COPYING.FDL', 'README.md', 'install.py'):
    shutil.copy2(HERE/name, DEST/name)
report = {'glyphs': len(glyphs), 'height': HEIGHT, 'ascent': ASCENT,
          'omitted_outliers': omitted, 'source_sha256': expected,
          'source_url': 'https://github.com/AmusementClub/WenQuanYi-Bitmap-Song-TTF/blob/master/Original%20Fonts/wenquanyi_13px.pcf'}
(DEST/'conversion.json').write_text(json.dumps(report, ensure_ascii=False, indent=2)+'\n')
launcher = '#!/bin/rc\nexec acme -f '+FONT+' -F '+FONT+' $*\n'
for bindir in ('bin', 'arm64/bin'):
    path = ROOT/bindir/'acme-wqy14'
    assert not path.exists() or path.read_text() == launcher, path
    path.write_text(launcher)
    path.chmod(0o755)
print(json.dumps(report, ensure_ascii=False, indent=2))
