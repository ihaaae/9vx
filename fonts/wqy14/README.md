# VGA / WenQuanYi 14px font

This directory preserves the input and converter for the 9vx font fix.
`prepare-root.sh` runs `python3 fonts/wqy14/install.py ROOT` after copying the
stock 9front fonts. It needs Python 3 and Pillow (validated with 13.0.0).
The installed app needs neither Python nor Pillow; no download occurs at build
or runtime. Generated subfonts are not checked in.

## Source and redistribution

`source.pcf` is an unchanged copy of `Original Fonts/wenquanyi_13px.pcf` from
<https://github.com/AmusementClub/WenQuanYi-Bitmap-Song-TTF>. Despite its filename,
its PCF `PIXEL_SIZE` is 14. SHA-256:
`4fdd52dd970801b0989ce1c30a894455af25be8230fda06b49930233b4ce71df`.
The converter checks this hash; it does not fetch mutable upstream content.

WenQuanYi Bitmap Song 1.0 RC1 (0.9.9.8), release 8, is copyright 2004–2010
The WenQuanYi Project Board of Trustees and Qianqian Fang, with contributions
described in `UPSTREAM-README`. It is GPL v2 with the font embedding exception
printed in that upstream document. `COPYING` contains GPL v2. The upstream
README is GFDL 1.2-or-later; `COPYING.FDL` contains GFDL 1.2.

The 9vx conversion, made on 2026-11-10, retains that font license and exception.
The converter is GPL v2. Preparation includes the original PCF, converter,
notices and conversion metadata alongside the generated font in the app seed.

## Conversion contract

The converter reads the PCF with Pillow's private PCF APIs, preserving glyph
bitmaps, bearings and advances. It writes Plan 9 `k1` subfonts and validates
every serialized glyph against the input. Recheck this when upgrading Pillow.

Only present glyphs in the selected CJK/punctuation ranges precede the stock
VGA mappings, with compact subfont offsets. Old libdraw selects the **first
matching range**; it does not try a later range for a missing glyph. Other
code points retain the stock mapping order and absolute guest font paths.
ASCII remains VGA. The combined font has height 17, ascent 13 and 21,728 WQY
glyphs. Oversized source glyphs 揾 (U+63FE) and 锕 (U+9515) are omitted rather
than cropped. This is not full Unicode/CJK coverage; 𠮷 is still unsupported.

`acme-wqy14` sets both Acme's regular and fixed-width font and forwards its
arguments. Fresh profiles use it; preparation preserves existing profiles.
To regenerate into another prepared root, run this directory's `install.py`
with that root path. It relies on the root's stock VGA font and subfonts.
