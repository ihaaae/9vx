#!/bin/sh
# Rebuild the fixture using the existing diskless 9front's stock compiler/libc.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
vm=${NINEFRONT_VM:?Set NINEFRONT_VM explicitly to a running ARM64 compiler VM directory}
stage=$(mktemp -d "$vm/root/usr/glenda/hvf-build.XXXXXX")
trap 'rm -rf "$stage"' EXIT HUP INT TERM
cp "$here/hello.c" "$stage/hello.c"
cp "$here/abi.s" "$stage/abi.s"
cp "$here/threadcheck.c" "$stage/threadcheck.c"
cp "$here/netcheck.c" "$stage/netcheck.c"
cp "$here/syscallcheck.c" "$stage/syscallcheck.c"
cp "$here/boot.c" "$stage/boot.c"
cp "$here/os.c" "$stage/os.c"
"$vm/drawterm.sh" -G -c "cd /usr/glenda/$(basename "$stage") && 7c hello.c && 7a abi.s && 7l -o hello.arm64 hello.7 abi.7 && 7c threadcheck.c && 7l -o threadcheck.arm64 threadcheck.7 && 7c netcheck.c && 7l -o netcheck.arm64 netcheck.7"
"$vm/drawterm.sh" -G -c "cd /usr/glenda/$(basename "$stage") && 7c syscallcheck.c && 7l -o syscallcheck.arm64 syscallcheck.7 abi.7"
"$vm/drawterm.sh" -G -c "cd /usr/glenda/$(basename "$stage") && 7c boot.c && 7l -o boot.arm64 boot.7 && 7c os.c && 7l -o os.arm64 os.7"
test -s "$stage/hello.arm64"
cp "$stage/hello.arm64" "$here/hello.arm64"
cp "$stage/threadcheck.arm64" "$here/threadcheck.arm64"
cp "$stage/netcheck.arm64" "$here/netcheck.arm64"
cp "$stage/syscallcheck.arm64" "$here/syscallcheck.arm64"
cp "$stage/boot.arm64" "$here/boot.arm64"
cp "$stage/os.arm64" "$here/os.arm64"
shasum -a 256 "$here/hello.arm64"
