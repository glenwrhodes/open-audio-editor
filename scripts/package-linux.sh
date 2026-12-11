#!/usr/bin/env bash
# Builds the Linux release packages from a finished CMake build:
#   dist/OpenAudioEditor-<version>-<arch>.AppImage      single file; chmod +x and run
#   dist/open-audio-editor_<version>_<debarch>.deb       installer for Debian, Ubuntu, Mint, Pop!_OS
#   dist/OpenAudioEditor-<version>-linux-<arch>.tar.gz  same contents unpacked (no FUSE needed)
#   dist/SHA256SUMS-linux.txt
#
# Usage: scripts/package-linux.sh [build-dir] [out-dir]
# Needs Qt's qmake on PATH (or QMAKE=/path/to/qmake). The pinned linuxdeploy tools are downloaded
# into <out-dir>/.tools and checked against the SHA-256 values below.
# DEB_MAINTAINER sets the .deb Maintainer field (e.g. "Name <address>").
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build="$(realpath "${1:-${root}/build}")"
out="$(realpath -m "${2:-${root}/dist}")"
version="$(grep -m1 -oP '^\s+VERSION\s+\K[0-9]+\.[0-9]+\.[0-9]+' "${root}/CMakeLists.txt")"
arch="$(uname -m)"

LINUXDEPLOY_TAG="1-alpha-20251107-1"
QTPLUGIN_TAG="1-alpha-20250213-1"
declare -A SHA=(
    ["linuxdeploy-x86_64.AppImage"]="c20cd71e3a4e3b80c3483cef793cda3f4e990aca14014d23c544ca3ce1270b4d"
    ["linuxdeploy-aarch64.AppImage"]="620095110d693282b8ebeb244a95b5e911cf8f65f76c88b4b47d16ae6346fcff"
    ["linuxdeploy-plugin-qt-x86_64.AppImage"]="15106be885c1c48a021198e7e1e9a48ce9d02a86dd0a1848f00bdbf3c1c92724"
    ["linuxdeploy-plugin-qt-aarch64.AppImage"]="bf1c24aff6d749b5cf423afad6f15abd4440f81dec1aab95706b25f6667cdcf1"
)

tools="${out}/.tools"
mkdir -p "$tools"
fetch() { # repo tag file
    local file="$3" path="${tools}/$3"
    if [[ ! -x "$path" ]]; then
        echo "Downloading $file ..."
        curl -fsSL --retry 5 --retry-delay 5 --retry-all-errors -o "$path" "https://github.com/$1/releases/download/$2/$file"
        chmod +x "$path"
    fi
    local actual
    actual="$(sha256sum "$path" | cut -d' ' -f1)"
    if [[ "$actual" != "${SHA[$file]}" ]]; then
        echo "SHA-256 mismatch for $file: expected ${SHA[$file]}, got $actual" >&2
        rm -f "$path"
        exit 1
    fi
}
fetch linuxdeploy/linuxdeploy "$LINUXDEPLOY_TAG" "linuxdeploy-${arch}.AppImage"
fetch linuxdeploy/linuxdeploy-plugin-qt "$QTPLUGIN_TAG" "linuxdeploy-plugin-qt-${arch}.AppImage"

echo "Packaging Open Audio Editor ${version} (${arch})"
appdir="${out}/AppDir"
rm -rf "$appdir"
cmake --install "$build" --prefix "${appdir}/usr" > /dev/null

export QMAKE="${QMAKE:-$(command -v qmake6 || command -v qmake)}"
# The installed binary has no RPATH, so tell linuxdeploy where Qt's libraries are.
export LD_LIBRARY_PATH="$("$QMAKE" -query QT_INSTALL_LIBS)${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
export APPIMAGE_EXTRACT_AND_RUN=1 # containers and CI runners have no FUSE
# X11 (also used on Wayland desktops through XWayland) comes by default; offscreen lets --self-test run
# on machines without a display.
export EXTRA_PLATFORM_PLUGINS="libqoffscreen.so"
export LDAI_OUTPUT="${out}/OpenAudioEditor-${version}-${arch}.AppImage"
export OUTPUT="$LDAI_OUTPUT"
rm -f "$LDAI_OUTPUT"
(
    cd "$out"
    "${tools}/linuxdeploy-${arch}.AppImage" --appdir "$appdir" --plugin qt --output appimage \
        --executable "${appdir}/usr/bin/OpenAudioEditor" \
        --desktop-file "${appdir}/usr/share/applications/open-audio-editor.desktop" \
        --icon-file "${appdir}/usr/share/icons/hicolor/512x512/apps/open-audio-editor.png"
) > "${out}/linuxdeploy.log" 2>&1 || { tail -60 "${out}/linuxdeploy.log"; exit 1; }

# Smoke test: the packaged app runs on its own and its bundled FFmpeg can write and read audio.
env -u DISPLAY -u WAYLAND_DISPLAY QT_QPA_PLATFORM=offscreen "$LDAI_OUTPUT" --self-test

# Same files as a plain archive, with a launcher at the top.
tarname="OpenAudioEditor-${version}-linux-${arch}"
rm -rf "${out:?}/${tarname}"
cp -a "$appdir" "${out}/${tarname}"
printf '#!/bin/sh\nexec "$(dirname "$(readlink -f "$0")")/AppRun" "$@"\n' > "${out}/${tarname}/open-audio-editor"
chmod +x "${out}/${tarname}/open-audio-editor"
tar -C "$out" -czf "${out}/${tarname}.tar.gz" "$tarname"
rm -rf "${out:?}/${tarname}"

# Debian package: the same self-contained tree under /opt, with a launcher and a menu entry.
case "$arch" in
    x86_64) debarch=amd64 ;;
    aarch64) debarch=arm64 ;;
    *) debarch="$arch" ;;
esac
deb="${out}/open-audio-editor_${version}_${debarch}.deb"
pkg="${out}/deb-root"
rm -rf "$pkg"
mkdir -p "${pkg}/opt/open-audio-editor" "${pkg}/usr/bin" "${pkg}/usr/share/applications" \
    "${pkg}/usr/share/icons/hicolor/512x512/apps" "${pkg}/DEBIAN"
cp -a "${appdir}/." "${pkg}/opt/open-audio-editor/"
ln -s /opt/open-audio-editor/usr/bin/OpenAudioEditor "${pkg}/usr/bin/open-audio-editor"
sed 's|^Exec=.*|Exec=/opt/open-audio-editor/usr/bin/OpenAudioEditor %F|' \
    "${appdir}/usr/share/applications/open-audio-editor.desktop" > "${pkg}/usr/share/applications/open-audio-editor.desktop"
cp "${appdir}/usr/share/icons/hicolor/512x512/apps/open-audio-editor.png" "${pkg}/usr/share/icons/hicolor/512x512/apps/"
size="$(du -sk "${pkg}/opt" | cut -f1)"
{
    echo "Package: open-audio-editor"
    echo "Version: ${version}"
    echo "Section: sound"
    echo "Priority: optional"
    echo "Architecture: ${debarch}"
    echo "Installed-Size: ${size}"
    echo "Depends: libc6 (>= 2.35), libgl1, libegl1, libfontconfig1, libxkbcommon0, libdbus-1-3, libpulse0"
    echo "Maintainer: ${DEB_MAINTAINER:-Tiny Moosh Games Inc.}"
    echo "Homepage: https://github.com/glenwrhodes/open-audio-editor"
    echo "Description: Free audio editor, an alternative to Adobe Audition"
    echo " Record, edit, restore and master audio: waveform and spectral editing,"
    echo " 31 effects including noise reduction, loudness matching, EQ and dynamics,"
    echo " and every common audio format through the bundled FFmpeg."
} > "${pkg}/DEBIAN/control"
dpkg-deb --root-owner-group --build "$pkg" "$deb" > /dev/null
rm -rf "$pkg"
dpkg-deb --info "$deb" | head -n 14

(cd "$out" && sha256sum "$(basename "$LDAI_OUTPUT")" "$(basename "$deb")" "${tarname}.tar.gz" > SHA256SUMS-linux.txt)
ls -la "$LDAI_OUTPUT" "$deb" "${out}/${tarname}.tar.gz"
