#!/bin/sh
# Stage only the pinned ARM64 guest inputs; never consult a compiler VM.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
vm=$(mktemp -d)
trap 'rm -rf "$vm"' EXIT HUP INT TERM
python3 "$here/guest/9front/arm64/assets.py" root "$vm/root"
root=${1:-"$here/rootfs"}
mkdir -p "$root/bin" "$root/rc/lib" "$root/env" "$root/fd" "$root/tmp" "$root/dev" "$root/proc" "$root/srv" "$root/mnt"
mkdir -p "$root/net" "$root/bin/ndb" "$root/bin/aux"
cp "$vm/root/arm64/bin/ndb/csquery" "$root/bin/ndb/"
cp "$vm/root/arm64/bin/ndb/dnsquery" "$root/bin/ndb/"
cp "$vm/root/arm64/bin/aux/listen1" "$root/bin/aux/"
for program in rc echo cat bind sleep ls cp mv rm chmod mkdir date ps test sed ramfs mount unmount rio acme acid basename pwd plumber plumb awk; do
    cp "$vm/root/arm64/bin/$program" "$root/bin/$program"
done
cp "$vm/root/rc/bin/kill" "$root/bin/kill"
cp "$vm/root/rc/bin/window" "$root/bin/window"
cp "$vm/root/rc/lib/rcmain" "$root/rc/lib/rcmain"
cp "$here/hello.arm64" "$root/bin/hello"
cp "$here/os.arm64" "$root/bin/os"
mkdir -p "$root/boot" "$root/arm64/bin" "$root/rc/bin" "$root/adm/timezone" "$root/root"
cp "$vm/root/arm64/init" "$root/arm64/init"
cp "$here/boot.arm64" "$root/boot/boot"
cp "$vm/root/arm64/bin/hjfs" "$vm/root/arm64/bin/9660srv" "$root/boot/"
mkdir -p "$root/bin/disk"
cp "$vm/root/arm64/bin/disk/prep" "$vm/root/arm64/bin/disk/fdisk" "$vm/root/arm64/bin/disk/mk9660" "$vm/root/arm64/bin/disk/dump9660" "$root/bin/disk/"
cp "$vm/root/arm64/bin/hjfs" "$vm/root/arm64/bin/9660srv" "$root/bin/"
cp -R "$root/bin/." "$root/arm64/bin/"
if [ ! -f "$root/adm/timezone/local" ]; then
    printf 'GMT 0 GMT 0\n' > "$root/adm/timezone/local"
fi
mkdir -p "$root/lib" "$root/usr/glenda" "$root/mnt/wsys" "$root/mnt/acme" "$root/mnt/temp"
cp -R "$vm/root/lib/font" "$root/lib/"
python3 "$here/fonts/wqy14/install.py" "$root"
python3 "$here/fonts/microhei/install.py" "$root"
cp "$here/fonts/fontenv" "$root/lib/fontenv"
for bin in bin arm64/bin; do
    cp "$here/fonts/acme-start" "$root/$bin/acme-start"
    chmod 755 "$root/$bin/acme-start"
done
cp -R "$vm/root/lib/legal" "$root/lib/"
cp -R "$vm/root/acme" "$root/"
mkdir -p "$root/mnt/plumb" "$root/sys/lib" "$root/usr/glenda/lib"
for entry in 'namespace lib/namespace' 'termrc rc/bin/termrc' 'profile usr/glenda/lib/profile'; do
    set -- $entry
    if [ ! -f "$root/$2" ]; then cp "$here/$1" "$root/$2"; fi
done
cp -R "$vm/root/sys/lib/plumb" "$root/sys/lib/"
cp -R "$vm/root/sys/lib/acid" "$root/sys/lib/"
# Preserve user rules on subsequent preparations.
if [ ! -f "$root/usr/glenda/lib/plumbing" ]; then
    cp "$here/plumbing" "$root/usr/glenda/lib/plumbing"
fi
find "$root/bin" -type f -exec shasum -a 256 {} +
shasum -a 256 "$root/rc/lib/rcmain"
