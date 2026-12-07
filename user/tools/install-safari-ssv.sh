#!/bin/bash
# One-command Safari GPU + Hardware Video Decode SSV installer for IntelXe / NVMTLDriver.
#
# Usage:
#   ./install-safari-ssv.sh [--preflight]   read-only verification (default)
#   sudo ./install-safari-ssv.sh --apply    stage SSV NVMTLDriver.bundle + enable WebKit decode
#   ./install-safari-ssv.sh --check         show current SSV + WebKit decode status
#   sudo ./install-safari-ssv.sh --uninstall revert SSV snapshot and disable WebKit opt-in
#
# Options:
#   --plugin <path>   override NVMTLDriver binary (default: /Library/GPUBundles/NVMTLDriverLib.bundle/Contents/MacOS/NVMTLDriver)
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
SSV_SCRIPT="$HERE/ssv-install.sh"
LIB_BUNDLE="/Library/GPUBundles/NVMTLDriverLib.bundle"
LIB_NVMTL="/Library/GPUBundles/nvmtl"
WEBKIT_OPTIN="$LIB_NVMTL/intelxedec-webkit"
MODE="--preflight"
PLUGIN_OVERRIDE=""

while [ $# -gt 0 ]; do
    case "$1" in
        --preflight|--apply|--uninstall|--check) MODE="$1"; shift ;;
        --plugin) PLUGIN_OVERRIDE="${2:?missing path after --plugin}"; shift 2 ;;
        -h|--help)
            sed -n '2,12p' "$0" | sed 's/^# \{0,1\}//'
            exit 0
            ;;
        *) echo "usage: $0 [--preflight|--apply|--uninstall|--check] [--plugin <path>]" >&2; exit 2 ;;
    esac
done

[ -x "$SSV_SCRIPT" ] || [ -f "$SSV_SCRIPT" ] || { echo "ERROR: missing $SSV_SCRIPT" >&2; exit 1; }

if [ "$MODE" = "--check" ]; then
    /bin/bash "$SSV_SCRIPT" --check
    if [ -f "$WEBKIT_OPTIN" ]; then
        echo "WebKit hardware decode opt-in: ENABLED ($WEBKIT_OPTIN)"
    else
        echo "WebKit hardware decode opt-in: disabled (missing $WEBKIT_OPTIN)"
    fi
    exit 0
fi

if [ "$MODE" = "--uninstall" ]; then
    [ "$(id -u)" -eq 0 ] || { echo "ERROR: --uninstall requires sudo" >&2; exit 1; }
    /bin/bash "$SSV_SCRIPT" --uninstall
    if [ -f "$WEBKIT_OPTIN" ]; then
        rm -f "$WEBKIT_OPTIN"
        echo "Removed $WEBKIT_OPTIN"
    fi
    exit 0
fi

if [ "$MODE" = "--apply" ] && [ "$(id -u)" -ne 0 ]; then
    echo "ERROR: --apply requires sudo (run: sudo $0 --apply)" >&2
    exit 1
fi

PLUGIN="${PLUGIN_OVERRIDE:-$LIB_BUNDLE/Contents/MacOS/NVMTLDriver}"
[ -d "$LIB_BUNDLE" ] || { echo "ERROR: $LIB_BUNDLE not found; install GPUBundles/ to /Library/GPUBundles/ first." >&2; exit 1; }
[ -f "$PLUGIN" ] || { echo "ERROR: NVMTLDriver binary not found at $PLUGIN" >&2; exit 1; }
[ -f "$LIB_NVMTL/libvulkan_intel.dylib" ] || { echo "ERROR: $LIB_NVMTL/libvulkan_intel.dylib not found; install GPUBundles/ first." >&2; exit 1; }

STAGE="$(mktemp -d /tmp/intelxe-safari-ssv.XXXXXX)"
trap 'rm -rf "$STAGE"' EXIT

mkdir -p "$STAGE/system-layout/NVMTLDriver.bundle/Contents/MacOS" \
         "$STAGE/system-layout/NVMTLDriver.bundle/Contents/Frameworks/nvmtl" \
         "$STAGE/system-layout/NVMTLDriver.bundle/Contents/Resources"

install -m 755 "$SSV_SCRIPT" "$STAGE/ssv-install.sh"
if [ -x "$HERE/sigcheck" ]; then
    install -m 755 "$HERE/sigcheck" "$STAGE/sigcheck"
elif [ -f "$HERE/sigcheck.c" ]; then
    clang -O2 -Wall -Wextra "$HERE/sigcheck.c" -o "$STAGE/sigcheck"
else
    echo "ERROR: missing prebuilt sigcheck (or sigcheck.c) next to $0" >&2
    exit 1
fi

B="$STAGE/system-layout/NVMTLDriver.bundle/Contents"
cp "$LIB_BUNDLE/Contents/Info.plist" "$B/Info.plist"
install -m 755 "$PLUGIN" "$B/MacOS/NVMTLDriver"
cp "$LIB_BUNDLE/Contents/MacOS/libnvmtl_translate.dylib" "$B/MacOS/libnvmtl_translate.dylib"
if [ -f "$LIB_BUNDLE/Contents/MacOS/nvmtl-air-dis" ]; then
    cp "$LIB_BUNDLE/Contents/MacOS/nvmtl-air-dis" "$B/MacOS/nvmtl-air-dis"
    chmod 755 "$B/MacOS/nvmtl-air-dis"
fi
cp -R "$LIB_BUNDLE/Contents/MacOS/air-runtime" "$B/MacOS/air-runtime"
if [ -d "$LIB_BUNDLE/Contents/Resources/air-runtime" ]; then
    cp -R "$LIB_BUNDLE/Contents/Resources/air-runtime" "$B/Resources/air-runtime"
fi

# Companion dylibs inside Contents/Frameworks/nvmtl/ (resolved by nvmtl_companion() under WebKit sandbox).
# Keep libvulkan_intel.dylib byte-identical to /Library/GPUBundles/nvmtl/libvulkan_intel.dylib (preflight checks sha256).
cp "$LIB_NVMTL/libvulkan_intel.dylib" "$B/Frameworks/nvmtl/libvulkan_intel.dylib"
cp "$LIB_BUNDLE/Contents/MacOS/libnvmtl_translate.dylib" "$B/Frameworks/nvmtl/libnvmtl_translate.dylib"

# Bundle VideoToolbox hardware decoder + FFmpeg libs with @loader_path so com.apple.WebKit.GPU can mmap them.
CODECS=(libavutil.61.dylib libavcodec.63.dylib libintelxeav1dec.dylib)
if [ -d "$HERE/codecs" ] && [ -f "$HERE/codecs/libintelxeav1dec.dylib" ] \
   && [ -f "$HERE/codecs/libavcodec.63.dylib" ] && [ -f "$HERE/codecs/libavutil.61.dylib" ]; then
    for f in "${CODECS[@]}"; do
        cp "$HERE/codecs/$f" "$B/Frameworks/nvmtl/$f"
        chmod 755 "$B/Frameworks/nvmtl/$f"
    done
else
    for f in "${CODECS[@]}"; do
        [ -f "$LIB_NVMTL/$f" ] || { echo "ERROR: missing $LIB_NVMTL/$f" >&2; exit 1; }
        cp "$LIB_NVMTL/$f" "$B/Frameworks/nvmtl/$f"
        chmod 755 "$B/Frameworks/nvmtl/$f"
    done
    install_name_tool -id "@loader_path/libavutil.61.dylib" \
        "$B/Frameworks/nvmtl/libavutil.61.dylib"
    install_name_tool -id "@loader_path/libavcodec.63.dylib" \
        -change "/Library/GPUBundles/nvmtl/libavutil.61.dylib" "@loader_path/libavutil.61.dylib" \
        "$B/Frameworks/nvmtl/libavcodec.63.dylib"
    install_name_tool -id "@loader_path/libintelxeav1dec.dylib" \
        -change "/Library/GPUBundles/nvmtl/libavcodec.63.dylib" "@loader_path/libavcodec.63.dylib" \
        -change "/Library/GPUBundles/nvmtl/libavutil.61.dylib" "@loader_path/libavutil.61.dylib" \
        "$B/Frameworks/nvmtl/libintelxeav1dec.dylib"
    for f in "${CODECS[@]}"; do
        /usr/bin/codesign -f -s - "$B/Frameworks/nvmtl/$f" >/dev/null 2>&1
    done
fi

chmod 755 "$B/MacOS/NVMTLDriver" "$B/MacOS/libnvmtl_translate.dylib" \
          "$B/Frameworks/nvmtl/libvulkan_intel.dylib" "$B/Frameworks/nvmtl/libnvmtl_translate.dylib"

/usr/bin/xattr -cr "$STAGE/system-layout/NVMTLDriver.bundle"
/usr/bin/codesign -f -s - "$STAGE/system-layout/NVMTLDriver.bundle" >/dev/null 2>&1

(cd "$STAGE" && find system-layout -type f | LC_ALL=C sort | while IFS= read -r f; do /usr/bin/shasum -a 256 "$f"; done > SHA256SUMS)

/bin/bash "$STAGE/ssv-install.sh" "$MODE"

if [ "$MODE" = "--apply" ]; then
    install -o root -g wheel -m 644 /dev/null "$WEBKIT_OPTIN"
    echo ""
    echo "Enabled Safari / WebKit hardware video decode ($WEBKIT_OPTIN)."
    echo "Reboot now to activate Safari Metal + 4K hardware video decode."
fi
