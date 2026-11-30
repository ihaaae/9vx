"""Import local fontsrv caches, never used by packaging.

Usage: python3 fonts/import-plan9port.py ROOT [CACHE]
The default CACHE is ~/Library/Application Support/plan9port/fonts.
Font licenses still apply to the copied glyphs; do not redistribute them
without permission. No host font service is needed after this import.
"""
import argparse
from pathlib import Path
import shutil


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("cache", type=Path, nargs="?", default=Path.home() /
                        "Library/Application Support/plan9port/fonts")
    args = parser.parse_args()
    files = []
    # Validate the complete set before modifying the guest's installed cache.
    for family in ("PingFangSC-Regular", "IoskeleyMonoNF"):
        for size in ("16a", "32a"):
            directory = args.cache / family / size
            font = directory / "font"
            lines = font.read_text().splitlines()
            height, ascent = map(int, lines[0].split())
            if not 0 < ascent <= height:
                raise ValueError(f"Invalid font metrics: {font}")
            files.append(font.relative_to(args.cache))
            for line in lines[1:]:
                fields = line.split()
                if not fields or fields[0].startswith("#"):
                    continue
                if len(fields) not in (3, 4):
                    raise ValueError(f"Invalid font mapping: {font}: {line}")
                subfont = Path(fields[-1])
                if subfont.is_absolute() or ".." in subfont.parts:
                    raise ValueError(f"Non-relocatable subfont: {font}: {subfont}")
                source = directory / subfont
                if not source.is_file():
                    raise FileNotFoundError(source)
                files.append(source.relative_to(args.cache))
    destination = args.root / "lib/font/bit/plan9port"
    for relative in sorted(set(files)):
        target = destination / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(args.cache / relative, target)
    print(f"Imported 16a/32a PingFang SC and Ioskeley Mono into {destination}")
    print("Use acme-start in the guest to select fonts for its startup display scale.")


if __name__ == "__main__":
    main()
