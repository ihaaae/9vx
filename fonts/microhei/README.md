# Redistributable desktop fonts

WenQuanYi Micro Hei 0.2.0-beta (Big-Bang), release 0, provides regular and
monospace outline faces in one unchanged TrueType Collection. This project
uses the upstream **Apache License 2.0** option. The original alternative
GPLv3 license, authors, release notes and changelog are retained verbatim.

Source archive:
<https://deb.debian.org/debian/pool/main/f/fonts-wqy-microhei/fonts-wqy-microhei_0.2.0-beta.orig.tar.gz>

Archive SHA-256:
`2802ac8023aa36a66ea6e7445854e3a078d377ffff42169341bd237871f7213e`

Unchanged `wqy-microhei.ttc` SHA-256:
`e4bca8df123ce01b104780f576ea1a58b9a5ff1662a91124b6d3180cb6c88212`

## Project conversion (2026-11-30)

`install.py ROOT` verifies the source and rasterizes both outline faces with
Pillow/FreeType at 16 and 32 pixels. FontTools reads the actual character map;
missing characters are not advertised as supported. The output uses Plan 9
`k8` grayscale subfonts, compact character ranges and matching glyph metrics.
The 32-pixel glyphs are rendered from outlines, not enlarged 16-pixel bitmaps.
Line metrics accommodate all supplied glyphs, including accents, at both
densities. Unsupported characters use the font's replacement glyph.

Generated files live under `ROOT/lib/font/bit/microhei/{regular,mono}/{16a,32a}`.
The original TTC, notices, this conversion description and converter accompany
them in the application. `conversion.json` records the source, coverage,
metrics and rasterizer versions. Generated subfonts are not checked in.
Different FreeType versions may produce different hinted pixels.

The default profile selects the 16-pixel faces on 1× displays and 32-pixel
faces on 2× displays. Both ordinary and inline IME bundles include them.
Explicit user font preferences and optional, locally imported plan9port caches
still take precedence. Personal font caches are never packaged or downloaded.
Build prerequisites are declared in `requirements-build.txt`; the installed
application needs no Python, FreeType installation or external font service.

This asset and converter depend on the guest font format, not Cocoa, HVF,
the host CPU architecture or a particular user's installed fonts.
