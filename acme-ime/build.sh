#!/bin/sh
# Build a patched Acme with the existing reference VM's stock ARM64 compiler.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
vm=${NINEFRONT_VM:?Set NINEFRONT_VM explicitly to a running ARM64 compiler VM directory}
stage=$(mktemp -d "$vm/root/usr/glenda/acme-ime-build.XXXXXX")
trap 'rm -rf "$stage"' EXIT HUP INT TERM
cp "$vm/root/sys/src/cmd/acme/"*.[ch] "$vm/root/sys/src/cmd/acme/mkfile" "$stage/"
patch -s -F 0 -p1 -d "$stage" <"$here/acme-ime/9front.patch"
# Override only these libframe objects, without changing the guest library ABI
# or the reference root. The remaining objects still come from libframe.a.
cp "$vm/root/sys/src/libframe/frinit.c" "$vm/root/sys/src/libframe/frdraw.c" "$stage/"
patch -s -F 0 -p1 -d "$stage" <"$here/acme-ime/frame.patch"
cp "$here/acme-ime/ime.c" "$stage/ime.c"
"$vm/drawterm.sh" -G -c "cd /usr/glenda/$(basename "$stage") && objtype=arm64 mk"
test -s "$stage/7.out"
cp "$stage/7.out" "$here/acme-ime.arm64"
shasum -a 256 "$here/acme-ime.arm64"
