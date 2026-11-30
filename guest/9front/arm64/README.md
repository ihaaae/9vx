# Pinned 9front ARM64 inputs

This directory is specific to the **guest OS and architecture**, not to HVF.
It must not contain macOS executables, host font caches, VM credentials or user
roots. An amd64 guest will need separate assets and its own manifest.

`assets.tar.gz` contains the allowlisted stock files selected by `assets.py`
and seven prebuilt project programs. `manifest.json` records SHA-256 for the
archive, every file and the project sources present at import time. Consumers
verify the archive and extracted files. Restoring programs also checks the
recorded sources, so source changes cannot silently fall back to old binaries.
This is a versioned binary input, not a claim of reproducible compilation.

## Provenance and licenses

The stock files were selected from the pristine `root.tar` recorded in the
top-level README, not from the customized/running VM root. Its SHA-256 was
verified as `167dff0d9e267fd112acbbe79002bf49f6658e20196358db88d9a54dcf11de8b`.
The reference revision is recorded from the original installer setup record;
it was not independently inferred from executable bytes.

The project programs were imported from the existing local ARM64 build
outputs. Their exact bytes and the current sources are recorded; this import
did not restart the compiler VM or independently recompile those programs.

`NOTICE` and `mit` reproduce the stock license files. All stock legal notices
are retained under `root/lib/legal/` in the archive and packaged application.
Only the stock VGA font is included. Lucida, Ghostscript fonts and the rest of
the stock font collection are deliberately excluded. WenQuanYi is installed
from `fonts/wqy14/` with its own GPL-2.0/font-exception notices. Personal
plan9port/PingFang font caches are not redistributed.

The runtime root is intentionally a subset, not a complete 9front installation.
Installing an arbitrary program may require explicitly adding its dependencies.

## Normal builds

Use `make app`, `make test`, `make test-gui` or `make test-acme-ime` at the
project root. They use this archive without QEMU, network downloads or any
`NINEFRONT_VM` directory. Host prerequisites are listed in the project README.

## Updating inputs explicitly

1. Prepare a clean reference root from the pinned installer. Do not use a
   personal root; review source changes and redistribution licenses first.
2. To rebuild project guest programs, explicitly select a compiler environment:

   ```sh
   NINEFRONT_VM=/absolute/path/to/compiler-vm make rebuild-guest
   ```

   This uses `7c`, `7a`, `7l` and `mk` through that environment's `drawterm.sh`.
   It creates temporary build directories there and removes them on exit.
   Nothing invokes it implicitly during ordinary application builds.
3. Import the stock allowlist and the resulting project programs:

   ```sh
   python3 guest/9front/arm64/assets.py import /absolute/path/to/clean/root .
   ```

   If changing the reference version, update its provenance here, in the
   importer and in the top-level README. The import normalizes tar timestamps
   and ownership; identical inputs produce the same archive bytes.
4. Review the manifest and source changes, run the full tests in a fresh
   checkout without sibling directories, then commit the archive and manifest
   together. Never hand-edit a checksum to bypass a failed verification.
