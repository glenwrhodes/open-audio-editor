#!/usr/bin/env bash
# Builds the macOS release package from a finished CMake build:
#   dist/OpenAudioEditor-<version>-macos-<arch>.dmg   drag "Open Audio Editor" to Applications
#
# Usage: scripts/package-macos.sh [build-dir] [out-dir]
# Needs Qt's macdeployqt on PATH (or MACDEPLOYQT=/path/to/macdeployqt).
# The app is ad-hoc signed, not notarized: the first time, right-click the app and choose Open.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build="$(cd "${1:-${root}/build}" && pwd)"
out="${2:-${root}/dist}"
mkdir -p "$out"
out="$(cd "$out" && pwd)"
version="$(sed -nE 's/^[[:space:]]+VERSION[[:space:]]+([0-9]+\.[0-9]+\.[0-9]+).*/\1/p' "${root}/CMakeLists.txt" | head -n1)"
arch="$(uname -m)"
name="Open Audio Editor"

echo "Packaging ${name} ${version} (${arch})"
stage="${out}/macos-stage"
rm -rf "$stage"
cmake --install "$build" --prefix "$stage" > /dev/null
app="${stage}/${name}.app"
for f in "Contents/MacOS/${name}" Contents/MacOS/ffmpeg Contents/MacOS/ffprobe Contents/Resources/OpenAudioEditor.icns; do
    [[ -e "${app}/${f}" ]] || { echo "${f} is missing from the bundle (did you run scripts/fetch-ffmpeg.sh?)" >&2; exit 1; }
done

deploy="${MACDEPLOYQT:-$(command -v macdeployqt || true)}"
[[ -x "$deploy" ]] || { echo "macdeployqt not found" >&2; exit 1; }
"$deploy" "$app" -verbose=1

# Ad-hoc signature over the whole bundle (Apple silicon refuses to run unsigned code).
codesign --force --deep --sign - "$app"
codesign --verify --deep --strict "$app"

# Smoke test: the packaged app finds its own FFmpeg and can write and read audio.
"${app}/Contents/MacOS/${name}" --self-test

dmgroot="${out}/dmg-root"
rm -rf "$dmgroot"
mkdir -p "$dmgroot"
cp -R "$app" "$dmgroot/"
ln -s /Applications "${dmgroot}/Applications"
cp "${root}/LICENSE" "${dmgroot}/LICENSE.txt"
dmg="${out}/OpenAudioEditor-${version}-macos-${arch}.dmg"
rm -f "$dmg"
hdiutil create -volname "${name} ${version}" -srcfolder "$dmgroot" -ov -format UDZO "$dmg"
rm -rf "$dmgroot" "$stage"
(cd "$out" && shasum -a 256 "$(basename "$dmg")" > "SHA256SUMS-macos-${arch}.txt")
ls -la "$dmg"
