#!/usr/bin/env python3
"""Import or consume the pinned ARM64 guest inputs; never starts a VM."""
import argparse
import gzip
import hashlib
import io
import json
from pathlib import Path
import shutil
import tarfile

HERE = Path(__file__).resolve().parent
PROJECT = HERE.parents[2]
PROGRAMS = ("hello", "threadcheck", "netcheck", "syscallcheck", "boot", "os", "acme-ime")
STOCK = [
    "arm64/init", "rc/bin/kill", "rc/bin/window", "rc/lib/rcmain",
    "lib/font/bit/vga", "lib/legal", "acme", "sys/lib/plumb", "sys/lib/acid",
] + ["arm64/bin/" + name for name in (
    "rc echo cat bind sleep ls cp mv rm chmod mkdir date ps test sed ramfs mount "
    "unmount rio acme acid basename pwd plumber plumb awk hjfs 9660srv "
    "ndb/csquery ndb/dnsquery aux/listen1 disk/prep disk/fdisk disk/mk9660 disk/dump9660"
).split()]


def digest(data):
    return hashlib.sha256(data).hexdigest()


def import_assets(root, programs):
    files = {}
    for entry in STOCK:
        path = root / entry
        if not path.exists():
            raise ValueError(f"Missing stock input: {path}")
        paths = sorted(path.rglob("*")) if path.is_dir() else [path]
        for source in paths:
            if source.is_symlink():
                raise ValueError(f"Symlink is not a stock input: {source}")
            if source.is_file():
                relative = source.relative_to(root).as_posix()
                # Acme's other architecture binaries are not ARM64 inputs.
                if relative.startswith("acme/bin/") and relative.split("/")[2] not in (
                    "arm64", "source", "dial",
                ):
                    continue
                files["root/" + relative] = (source.read_bytes(), source.stat().st_mode & 0o777)
    for name in PROGRAMS:
        source = programs / (name + ".arm64")
        data = source.read_bytes()
        if data[:4] != bytes.fromhex("00008c47"):
            raise ValueError(f"Not a Plan 9 ARM64 executable: {source}")
        files["programs/" + source.name] = (data, 0o755)
    archive = HERE / "assets.tar.gz"
    with archive.open("wb") as output:
        with gzip.GzipFile(filename="", fileobj=output, mode="wb", mtime=0) as compressed:
            with tarfile.open(fileobj=compressed, mode="w") as tar:
                for name, (data, mode) in sorted(files.items()):
                    info = tarfile.TarInfo(name)
                    info.size, info.mode = len(data), mode
                    tar.addfile(info, io.BytesIO(data))
    sources = [PROJECT / (name + ".c") for name in PROGRAMS if name != "acme-ime"]
    sources += [PROJECT / "abi.s", PROJECT / "build-guest.sh"]
    sources += sorted(path for path in (PROJECT / "acme-ime").iterdir()
                      if path.suffix in (".c", ".patch") or path.name == "build.sh")
    manifest = {
        "guest": "9front", "architecture": "arm64",
        "reference_revision": "9610f85bab9e03f8c183ce43fc31d8ac5da41384",
        "archive_sha256": digest(archive.read_bytes()),
        "files": {name: digest(data) for name, (data, _) in sorted(files.items())},
        "project_sources": {str(path.relative_to(PROJECT)): digest(path.read_bytes())
                            for path in sources},
    }
    (HERE / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    for name in ("NOTICE", "mit"):
        shutil.copyfile(root / "lib/legal" / name, HERE / name)
    print(f"Imported {len(files)} files, {archive.stat().st_size} compressed bytes")


def install(kind, destination, program=None):
    manifest = json.loads((HERE / "manifest.json").read_text())
    archive = HERE / "assets.tar.gz"
    if digest(archive.read_bytes()) != manifest["archive_sha256"]:
        raise ValueError("Guest archive checksum mismatch")
    prefix = "root/" if kind == "root" else "programs/"
    if program:
        for name, expected in manifest["project_sources"].items():
            if digest((PROJECT / name).read_bytes()) != expected:
                raise ValueError(f"Guest sources changed: {name}; rebuild and import guest assets explicitly")
    with tarfile.open(archive, "r:gz") as tar:
        for member in tar:
            if not member.name.startswith(prefix):
                continue
            relative = Path(member.name.removeprefix(prefix))
            if program and str(relative) != program:
                continue
            if relative.is_absolute() or ".." in relative.parts or not member.isfile():
                raise ValueError(f"Invalid guest asset: {member.name}")
            data = tar.extractfile(member).read()
            if digest(data) != manifest["files"][member.name]:
                raise ValueError(f"Guest asset checksum mismatch: {member.name}")
            target = destination / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
            target.chmod(member.mode)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    importer = sub.add_parser("import")
    importer.add_argument("root", type=Path)
    importer.add_argument("programs", type=Path)
    root = sub.add_parser("root")
    root.add_argument("destination", type=Path)
    program = sub.add_parser("program")
    program.add_argument("name", choices=[name + ".arm64" for name in PROGRAMS])
    program.add_argument("destination", type=Path)
    args = parser.parse_args()
    if args.command == "import":
        import_assets(args.root, args.programs)
    else:
        install(args.command, args.destination, getattr(args, "name", None))


if __name__ == "__main__":
    main()
