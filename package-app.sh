#!/bin/sh
# Build-time staging only. The resulting bundle does not use this checkout.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
mkdir -p "$here/dist"
stage=$(mktemp -d "$here/dist/.package.XXXXXX")
trap 'rm -rf "$stage"' EXIT HUP INT TERM
app="$stage/9vx.app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
cp "$here/run" "$app/Contents/MacOS/9vx"
cp "$here/Info.plist" "$app/Contents/Info.plist"
# The original 9vx.app icon.
cp "$here/vx32/src/9vx/osx/9vx.app/Contents/Resources/Ball.icns" "$app/Contents/Resources/Ball.icns"
# Never package the working root's user files or test output.
sh "$here/prepare-root.sh" "$app/Contents/Resources/root" >/dev/null
cp "$here/vx32/README.md" "$app/Contents/Resources/VX32-README.md"
cp "$here/vx32/src/9vx/LICENSE" "$app/Contents/Resources/9vx-LICENSE"
cp "$here/vx32/src/libvx32/LICENSE" "$app/Contents/Resources/VX32-LICENSE"
cp "$here/vx32/src/libvx32/LGPLv21" "$app/Contents/Resources/LGPLv21"
plutil -lint "$app/Contents/Info.plist"
codesign --force --sign - --entitlements "$here/entitlements.plist" "$app"
codesign --verify --deep --strict "$app"
rm -rf "$here/dist/9vx.app"
mv "$app" "$here/dist/9vx.app"
printf '%s\n' "$here/dist/9vx.app"
