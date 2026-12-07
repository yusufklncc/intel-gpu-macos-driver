#!/bin/bash
# SPDX-License-Identifier: MIT
# hidpi.sh: HiDPI modes ("Larger Text ... More Space" in System Settings > Displays) for the monitor on the Arc B580.
# Needs IntelXeFB from release 0.1.3 on. Changes take effect after a restart.
#
#   ./hidpi.sh              what is set now (read-only)
#   ./hidpi.sh --status     the same as key=value lines (for IntelXe Manager)
#   sudo ./hidpi.sh --on [WxH ...]
#                           turns them on: NVRAM intelxefb-hidpi=1 (the framebuffer offers scaled modes, scaled on the
#                           GPU), a display override with HiDPI sizes for the connected monitor, and WindowServer's
#                           DisplayResolutionEnabled; restart afterwards. WxH: more "looks like" sizes besides the
#                           default ones (for example 2560x1440 on a 2560x1440 monitor: a 5120x2880 backing)
#   sudo ./hidpi.sh --off   takes back what --on wrote; restart afterwards
#
# The override goes to /Library/Displays/Contents/Resources/Overrides/DisplayVendorID-<vid>/DisplayProductID-<pid>, the
# place and format other HiDPI tools use (one-key-hidpi): scale-resolutions entries of twice each "looks like" size. An
# override this script did not write is left alone (--on stops; remove it yourself or keep using it). A "looks like"
# size is offered when its double fits the installed IntelXeFB's limit: 5120x2880 from the release after 0.1.8 (a
# 3840x2160 monitor then gets 2560x1440, 2400x1350 and 1920x1080), 4096x2304 before (1920x1080 only on 4K).
set -euo pipefail
export PATH=/usr/bin:/bin:/usr/sbin:/sbin:$PATH   # ioreg, nvram and plutil wherever this is started from
OVR=/Library/Displays/Contents/Resources/Overrides
WS=/Library/Preferences/com.apple.windowserver
BK="/Library/Application Support/intel-gpu-macos-driver"
MARK=IntelXeHiDPI                      # a key in the override: written by this script
FB_BIN=/Library/Extensions/IntelXeFB.kext/Contents/MacOS/IntelXeFB
OLD_MAX=4096x2304                      # the largest scaled size IntelXeFB took through 0.1.8 (no intelxefb-hidpi-max tag)

display_ids() { # vid pid (decimal) of the connected monitor
    ioreg -lw0 -r -c IODisplayConnect 2>/dev/null | awk -F' = ' '/"DisplayVendorID"/{v=$2} /"DisplayProductID"/{p=$2} END{if (v != "" && p != "") print v, p}'
}
native_size() { # WxH of the panel: the first size in IntelXeFB's mode list
    ioreg -lw0 -r -c IntelXeFramebuffer 2>/dev/null | sed -n 's/.*"IntelXeFBModes" = "\([0-9]*x[0-9]*\).*/\1/p' | head -1
}
fb_supports() { # the installed IntelXeFB knows intelxefb-hidpi
    grep -qa "intelxefb-hidpi" "$FB_BIN" 2>/dev/null
}
fb_max() { # WxH: the largest scaled (backing) size the installed IntelXeFB takes (IntelXeFBHidpi.h kMaxTag in its binary)
    local m
    m=$(grep -ao 'intelxefb-hidpi-max=[0-9]*x[0-9]*' "$FB_BIN" 2>/dev/null | head -1 | cut -d= -f2 || true)
    case "$m" in [0-9]*x[0-9]*) echo "$m" ;; *) echo "$OLD_MAX" ;; esac
}
# looks_sizes W H MAX [WxH ...]: the "looks like" sizes for a W x H panel, one "lw lh" a line. The panel times 4/5, 3/4,
# 2/3, 5/8 and 1/2 (scale 125, 133, 150, 160, 200 %), even, then each WxH given; a size is kept when its double fits MAX
# (IntelXeFB's IOFBScalerInfo) and is below three times the panel (IntelXeFB refuses a downscale of 3 or more), once.
# 2560x1440 gives 2048x1152, 1920x1080, 1706x960, 1600x900 and 1280x720; 3840x2160 with 5120x2880 gives 2560x1440,
# 2400x1350 and 1920x1080.
looks_sizes() {
    local w=$1 h=$2 maxw=${3%x*} maxh=${3#*x} fx lw lh x seen=" "; shift 3
    local cand=()
    for fx in 4/5 3/4 2/3 5/8 1/2; do
        cand+=("$(( (w * ${fx%/*} / ${fx#*/}) & ~1 )) $(( (h * ${fx%/*} / ${fx#*/}) & ~1 ))")
    done
    for x in "$@"; do
        case "$x" in [0-9]*x[0-9]*) ;; *) echo "not a size: $x (WxH)" >&2; return 1 ;; esac
        lw=${x%x*} lh=${x#*x}
        case "$lw$lh" in *[!0-9]*) echo "not a size: $x (WxH)" >&2; return 1 ;; esac
        lw=$((10#$lw)) lh=$((10#$lh))
        if [ "$lw" -lt 640 ] || [ "$lh" -lt 480 ]; then echo "$x is below 640x480" >&2; return 1; fi
        if [ $((2 * lw)) -gt "$maxw" ] || [ $((2 * lh)) -gt "$maxh" ]; then
            echo "$x needs a $((2 * lw))x$((2 * lh)) backing: IntelXeFB takes up to ${maxw}x${maxh}" >&2; return 1
        fi
        cand+=("$lw $lh")
    done
    for x in "${cand[@]}"; do
        read -r lw lh <<<"$x"
        if [ $((2 * lw)) -le "$maxw" ] && [ $((2 * lh)) -le "$maxh" ] && [ $((2 * lw)) -lt $((3 * w)) ] && [ $((2 * lh)) -lt $((3 * h)) ] \
           && [ "${seen#* $lw $lh,}" = "$seen" ]; then
            echo "$lw $lh"; seen+=" $lw $lh,"
        fi
    done
}
ovr_path() { printf '%s/DisplayVendorID-%x/DisplayProductID-%x' "$OVR" "$1" "$2"; }

status() {
    local ids vid="" pid="" f nv ws fbp
    ids=$(display_ids)
    if [ -n "$ids" ]; then read -r vid pid <<<"$ids"; fi   # an if: a failed && list ends the script under bash 3.2's set -e
    nv=$(nvram intelxefb-hidpi 2>/dev/null | cut -f2 || true); [ "$nv" = 1 ] || nv=0   # unset: nvram fails
    ws=$(defaults read "$WS" DisplayResolutionEnabled 2>/dev/null || echo 0)
    fbp=$(ioreg -lw0 -r -c IntelXeFramebuffer 2>/dev/null | grep -c '"IOFBScalerInfo"' || true)
    local ovr=none
    if [ -n "$vid" ]; then
        f=$(ovr_path "$vid" "$pid")
        if [ -f "$f" ]; then
            if /usr/libexec/PlistBuddy -c "Print :$MARK" "$f" >/dev/null 2>&1; then ovr=ours; else ovr=other; fi
        fi
    fi
    echo "hidpi_supported=$(fb_supports && echo 1 || echo 0)"
    echo "hidpi_nvram=$nv"
    echo "hidpi_override=$ovr"
    echo "hidpi_windowserver=$ws"
    echo "hidpi_active=$([ "$fbp" -gt 0 ] 2>/dev/null && echo 1 || echo 0)"
    echo "display=${vid:+$(printf '%04x:%04x' "$vid" "$pid")}"
    local nat max sizes=""
    nat=$(native_size); max=$(fb_max)
    echo "native=$nat"
    echo "hidpi_max=$max"
    if [ -n "$nat" ]; then sizes=$(looks_sizes "${nat%x*}" "${nat#*x}" "$max" 2>/dev/null | tr ' ' x | tr '\n' ' ' || true); fi
    echo "hidpi_sizes=${sizes% }"
}

human() {
    local s; s=$(status)
    get() { sed -n "s/^$1=//p" <<<"$s"; }
    echo "== HiDPI modes for the Arc B580"
    echo "  framebuffer support (0.1.3+)   $( [ "$(get hidpi_supported)" = 1 ] && echo yes || echo 'no: install release 0.1.3 or later first')"
    echo "  monitor                        $(get display) $(get native)"
    local sz; sz=$(get hidpi_sizes)
    echo "  \"looks like\" sizes             ${sz:-none} (backing up to $(get hidpi_max))"
    echo "  NVRAM intelxefb-hidpi          $(get hidpi_nvram)"
    echo "  display override               $(get hidpi_override)"
    echo "  DisplayResolutionEnabled       $(get hidpi_windowserver)"
    echo "  in effect this boot            $( [ "$(get hidpi_active)" = 1 ] && echo yes || echo no)"
}

entry() { # entry W H [flags setflags]: base64 of the big-endian words
    local hex; hex=$(printf '%08x%08x' "$1" "$2"); shift 2
    for x in "$@"; do hex+=$(printf '%08x' "$x"); done
    printf '%s' "$hex" | xxd -r -p | base64
}

# write_override FILE VID PID "lw lh"...: the display override (one-key-hidpi's format) with each size's double
write_override() {
    local tmp=$1 vid=$2 pid=$3; shift 3
    rm -f "$tmp"
    plutil -create xml1 "$tmp"
    plutil -insert DisplayVendorID -integer "$vid" "$tmp"
    plutil -insert DisplayProductID -integer "$pid" "$tmp"
    plutil -insert "$MARK" -bool YES "$tmp"
    plutil -insert target-default-ppmm -float 10.0699301 "$tmp"
    plutil -insert scale-resolutions -array "$tmp"
    # each size four ways, as one-key-hidpi writes them (with fewer kinds macOS did not offer the HiDPI modes, B580 test)
    local n=0 l lw lh
    for l in "$@"; do read -r lw lh <<<"$l"; plutil -insert "scale-resolutions.$n" -data "$(entry $((2*lw)) $((2*lh)))" "$tmp"; n=$((n+1)); done
    for l in "$@"; do read -r lw lh <<<"$l"; plutil -insert "scale-resolutions.$n" -data "$(entry $((2*lw)) $((2*lh)) 1 $((0x00200000)))" "$tmp"; n=$((n+1)); done
    for l in "$@"; do read -r lw lh <<<"$l"; plutil -insert "scale-resolutions.$n" -data "$(entry $((2*lw)) $((2*lh)) 1)" "$tmp"; n=$((n+1)); done
    for l in "$@"; do read -r lw lh <<<"$l"; plutil -insert "scale-resolutions.$n" -data "$(entry $((2*lw)) $((2*lh)) 9 $((0x00A00000)))" "$tmp"; n=$((n+1)); done
    plutil -lint "$tmp" >/dev/null
}

on() {
    [ "$(id -u)" = 0 ] || { echo "--on needs root: sudo $0 --on"; exit 1; }
    fb_supports || { echo "IntelXeFB does not support HiDPI modes yet: install release 0.1.3 or later first"; exit 1; }
    local ids vid pid size w h f tmp
    ids=$(display_ids); [ -n "$ids" ] || { echo "no monitor found (IODisplayConnect)"; exit 1; }
    read -r vid pid <<<"$ids"
    size=$(native_size); [ -n "$size" ] || { echo "IntelXeFB's panel size not found"; exit 1; }
    w=${size%x*} h=${size#*x}
    f=$(ovr_path "$vid" "$pid")
    if [ -f "$f" ] && ! /usr/libexec/PlistBuddy -c "Print :$MARK" "$f" >/dev/null 2>&1; then
        echo "$f exists and was not written by this script: left as it is (remove it first to use this one)"; exit 1
    fi
    # "looks like" sizes (looks_sizes) whose doubles the installed IntelXeFB takes, and the ones asked for
    local max looks=() l out
    max=$(fb_max)
    out=$(looks_sizes "$w" "$h" "$max" "$@") || exit 1
    while IFS= read -r l; do [ -n "$l" ] && looks+=("$l"); done <<<"$out"
    [ ${#looks[@]} -gt 0 ] || { echo "no HiDPI size fits for a ${size} panel (IntelXeFB takes up to ${max})"; exit 1; }
    tmp=$(mktemp -t hidpi)
    write_override "$tmp" "$vid" "$pid" "${looks[@]}"
    mkdir -p "$(dirname "$f")" "$BK"
    install -o root -g wheel -m 644 "$tmp" "$f"; rm -f "$tmp"
    echo "  ok    $f (${#looks[@]} sizes: $(printf '%s ' "${looks[@]/ /x}")backing up to ${max})"
    # remember whether DisplayResolutionEnabled was already on, so --off leaves it as it found it
    if [ ! -f "$BK/hidpi-ws-was-set" ]; then
        defaults read "$WS" DisplayResolutionEnabled >/dev/null 2>&1 && echo 1 > "$BK/hidpi-ws-was-set" || echo 0 > "$BK/hidpi-ws-was-set"
    fi
    defaults write "$WS" DisplayResolutionEnabled -bool YES
    echo "  ok    DisplayResolutionEnabled"
    nvram intelxefb-hidpi=1
    echo "  ok    NVRAM intelxefb-hidpi=1"
    echo "== restart; then choose a size in System Settings > Displays"
}

off() {
    [ "$(id -u)" = 0 ] || { echo "--off needs root: sudo $0 --off"; exit 1; }
    local ids vid pid f
    ids=$(display_ids)
    if [ -n "$ids" ]; then
        read -r vid pid <<<"$ids"; f=$(ovr_path "$vid" "$pid")
        if [ -f "$f" ] && /usr/libexec/PlistBuddy -c "Print :$MARK" "$f" >/dev/null 2>&1; then rm -f "$f"; echo "  ok    removed $f"
        elif [ -f "$f" ]; then echo "  keep  $f (not written by this script)"; fi
    fi
    if [ -f "$BK/hidpi-ws-was-set" ]; then
        [ "$(cat "$BK/hidpi-ws-was-set")" = 1 ] || { defaults delete "$WS" DisplayResolutionEnabled 2>/dev/null || true; echo "  ok    DisplayResolutionEnabled removed"; }
        rm -f "$BK/hidpi-ws-was-set"
    fi
    nvram intelxefb-hidpi=0   # nvram -d does not delete on some macOS 26 machines; 0 reads as off
    echo "  ok    NVRAM intelxefb-hidpi=0"
    echo "== restart; a HiDPI size chosen before goes back to the panel's own"
}

# sourced by release/test-hidpi.sh with HIDPI_SH_LIB=1: the functions only
if [ "${HIDPI_SH_LIB:-}" = 1 ]; then return 0 2>/dev/null || exit 0; fi

case "${1:-}" in
    "") human ;;
    --status) status ;;
    --on) shift; on "$@" ;;
    --off) off ;;
    *) sed -n '3,19p' "$0"; exit 2 ;;
esac
