#!/bin/bash
# SPDX-License-Identifier: MIT
# system-layout.sh: a release input's system-volume copy of the Metal plugin, made from its /Library part (macOS).
#
#   release/system-layout.sh INPUT_DIR
#
# Reads INPUT_DIR/Library/GPUBundles/NVMTLDriverLib.bundle (the plugin, translator, air-runtime, nvmtl-air-dis; signed)
# and INPUT_DIR/Library/GPUBundles/nvmtl/ (Mesa's libvulkan_intel.dylib, and the VideoToolbox plug-ins with FFmpeg:
# libintelxeav1dec.dylib, libintelxevenc.dylib, libavcodec.63.dylib, libavutil.61.dylib). Writes
#   INPUT_DIR/system-volume/system-layout/NVMTLDriver.bundle   (must not exist: nothing is removed here)
#     the same bundle, with Contents/Frameworks/nvmtl/ holding Mesa and the translator (byte for byte the /Library
#     files) and the four codec libraries, their install names and the load commands between them rewritten to
#     @loader_path (install_name_tool) and signed ad-hoc again; then the bundle is re-signed ad-hoc
#   INPUT_DIR/system-volume/SHA256SUMS                          (system-layout/ only, as ssv-install.sh checks it)
#
# Why the codecs are there: WebKit's GPU process (com.apple.WebKit.GPUProcess.sb) maps code only from the system volume,
# so Safari can use the B580's video decoders only from this copy (the plugin finds them with nvmtl_companion(), as it
# finds Mesa). Both codec libraries link FFmpeg: in the bundle they load the bundle's FFmpeg (@loader_path), from
# /Library the /Library one (the /Library files keep their names), so one process never maps two FFmpeg copies. The
# AV1/H.264/HEVC/VP9 decoder finds Mesa by its LC_UUID among the loaded images (intelxeav1.c open_anv), which is the
# bundle's own copy here: the two Mesa copies must stay the same build (ssv-install.sh --preflight checks it).
# An input without any of the four codec files gets a layout without them (a warning); with only some of them, it fails.
set -euo pipefail
[ $# = 1 ] || { sed -n '3,25p' "$0"; exit 2; }
I=$(cd "$1" && pwd)
L=$I/Library/GPUBundles/NVMTLDriverLib.bundle
N=$I/Library/GPUBundles/nvmtl
S=$I/system-volume/system-layout/NVMTLDriver.bundle
F=$S/Contents/Frameworks/nvmtl
CODECS=(libavutil.61.dylib libavcodec.63.dylib libintelxeav1dec.dylib libintelxevenc.dylib)
LIBDIR=/Library/GPUBundles/nvmtl
[ -d "$L" ] || { echo "no $L"; exit 1; }
[ -f "$N/libvulkan_intel.dylib" ] || { echo "no $N/libvulkan_intel.dylib"; exit 1; }
[ ! -e "$S" ] || { echo "$S exists: this script only makes a new one"; exit 1; }
codesign -v "$L" || { echo "$L: its signature does not verify"; exit 1; }

have=0; for c in "${CODECS[@]}"; do [ -f "$N/$c" ] && have=$((have + 1)); done
[ $have = 0 ] || [ $have = ${#CODECS[@]} ] || { echo "$N has $have of the ${#CODECS[@]} codec libraries (${CODECS[*]}): all or none"; exit 1; }

mkdir -p "$(dirname "$S")"
ditto "$L" "$S"
mkdir -p "$F"
cp "$N/libvulkan_intel.dylib" "$F/"
cp "$S/Contents/MacOS/libnvmtl_translate.dylib" "$F/"
if [ $have = 0 ]; then
    echo "warning: $N has no codec libraries: the layout has none (Safari keeps Apple's decoders)"
else
    for c in "${CODECS[@]}"; do
        cp "$N/$c" "$F/$c"; chmod 755 "$F/$c"
        args=(-id "@loader_path/$c")
        # every dependency on a codec library in /Library: the bundle's own copy beside it
        while IFS= read -r dep; do
            b=$(basename "$dep")
            [ -f "$N/$b" ] && printf '%s\n' "${CODECS[@]}" | grep -qxF "$b" || { echo "$c links $dep, which is not one of the codec libraries"; exit 1; }
            args+=(-change "$dep" "@loader_path/$b")
        done < <(otool -L "$F/$c" | awk -v d="$LIBDIR/" 'NR > 2 && index($1, d) == 1 { print $1 }')
        install_name_tool "${args[@]}" "$F/$c" 2>/dev/null
        codesign -f -s - "$F/$c" 2>/dev/null
        # checked: its own name and every codec dependency in @loader_path, nothing left in /Library, signed
        [ "$(otool -D "$F/$c" | tail -1)" = "@loader_path/$c" ] || { echo "$c: install name not rewritten"; exit 1; }
        ! otool -L "$F/$c" | awk 'NR > 1 { print $1 }' | grep -q "^$LIBDIR/" || { echo "$c: still loads from $LIBDIR"; otool -L "$F/$c"; exit 1; }
        codesign -v "$F/$c" || { echo "$c: not signed"; exit 1; }
    done
fi
codesign -f -s - "$S" 2>/dev/null
codesign -v "$S" || { echo "$S: the bundle's signature does not verify"; exit 1; }
(cd "$I/system-volume" && find system-layout -type f | LC_ALL=C sort | while IFS= read -r f; do shasum -a 256 "$f"; done > SHA256SUMS)
echo "system layout: $S ($(cd "$F" && ls | tr '\n' ' '))"
