#!/bin/sh
# Build-time staging only. The resulting bundle does not use this checkout.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
output="$here/dist"
host=run
case "${1:-}" in
    '') ;;
    --inline-ime) output="$output/inline"; host=run-ime ;;
    *) echo "usage: $0 [--inline-ime]" >&2; exit 1 ;;
esac
mkdir -p "$output"
stage=$(mktemp -d "$output/.package.XXXXXX")
trap 'rm -rf "$stage"' EXIT HUP INT TERM
app="$stage/9vx.app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
cp "$here/$host" "$app/Contents/MacOS/9vx"
cp "$here/Info.plist" "$app/Contents/Info.plist"
# The original 9vx.app icon.
cp "$here/vx32/src/9vx/osx/9vx.app/Contents/Resources/Ball.icns" "$app/Contents/Resources/Ball.icns"
# Never package the working root's user files or test output.
sh "$here/prepare-root.sh" "$app/Contents/Resources/root" >/dev/null
if [ "$host" = run-ime ]; then
    root="$app/Contents/Resources/root"
    for bin in bin arm64/bin; do
        cp "$here/acme-ime.arm64" "$root/$bin/acme-ime"
        cp "$here/acme-ime/start" "$root/$bin/acme-ime-start"
        chmod 755 "$root/$bin/acme-ime" "$root/$bin/acme-ime-start"
    done
    sed 's/acme-start/acme-ime-start/g' "$here/profile" >"$root/usr/glenda/lib/profile"
    plutil -replace CFBundleIdentifier -string org.9vx.arm64.inline-ime "$app/Contents/Info.plist"
    plutil -replace CFBundleDisplayName -string '9vx (Inline IME)' "$app/Contents/Info.plist"
fi
cp "$here/vx32/README.md" "$app/Contents/Resources/VX32-README.md"
cp "$here/vx32/src/9vx/LICENSE" "$app/Contents/Resources/9vx-LICENSE"
cp "$here/vx32/src/libvx32/LICENSE" "$app/Contents/Resources/VX32-LICENSE"
cp "$here/vx32/src/libvx32/LGPLv21" "$app/Contents/Resources/LGPLv21"
plutil -lint "$app/Contents/Info.plist"
codesign --force --sign - --entitlements "$here/entitlements.plist" "$app"
codesign --verify --deep --strict "$app"
rm -rf "$output/9vx.app"
mv "$app" "$output/9vx.app"
printf '%s\n' "$output/9vx.app"
