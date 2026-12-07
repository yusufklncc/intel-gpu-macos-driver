#!/bin/bash
# SPDX-License-Identifier: MIT
# test-hidpi.sh: hidpi.sh's size rules and override, on any Mac, without root, a monitor or the driver (issue #10). It
# sources templates/hidpi.sh with HIDPI_SH_LIB=1 (functions only) and checks: the installed IntelXeFB's limit read from
# its binary (the intelxefb-hidpi-max tag, 4096x2304 without one, as through 0.1.8); the "looks like" sizes for the
# 2560x1440 test monitor (unchanged), a 3840x2160 panel under both limits, 3440x1440 and 1920x1080; sizes asked for on
# --on's command line (kept, refused, deduplicated); the override's entries (four kinds a size, big-endian doubles).
set -uo pipefail
R=$(cd "$(dirname "$0")" && pwd)
W=$(mktemp -d -t ixehidpi)
trap 'rm -rf "$W"' EXIT
fails=0
ok()  { echo "ok    $*"; }
bad() { echo "FAIL  $*"; fails=$((fails + 1)); }
eq()  { if [ "$2" = "$3" ]; then ok "$1"; else bad "$1: got [$2], want [$3]"; fi; }

HIDPI_SH_LIB=1 source "$R/templates/hidpi.sh"
set +e   # hidpi.sh's set -e would end the test at the first refused size

sizes() { looks_sizes "$@" 2>/dev/null | tr ' ' x | tr '\n' ' ' | sed 's/ $//'; }

# the limit, from a made-up binary
FB_BIN=$W/IntelXeFB
printf 'junk\0intelxefb-hidpi\0more\0intelxefb-hidpi-max=5120x2880\0tail' > "$FB_BIN"
eq "fb_max: the tag in the binary" "$(fb_max)" 5120x2880
printf 'junk\0intelxefb-hidpi\0tail' > "$FB_BIN"
eq "fb_max: a 0.1.3-0.1.8 binary (no tag)" "$(fb_max)" 4096x2304
FB_BIN=$W/none
eq "fb_max: no IntelXeFB" "$(fb_max)" 4096x2304
# the tag the kext carries is the one this reads (IntelXeFBHidpi.h)
H=$R/../kernel/IntelXeFB/IntelXeFBHidpi.h
eq "IntelXeFBHidpi.h's limit" "$(sed -n 's/^#define INTELXEFB_HIDPI_MAX_W \([0-9]*\)$/\1/p' "$H")x$(sed -n 's/^#define INTELXEFB_HIDPI_MAX_H \([0-9]*\)$/\1/p' "$H")" 5120x2880
grep -q '"intelxefb-hidpi-max="' "$H" && ok "IntelXeFBHidpi.h spells the tag hidpi.sh looks for" || bad "the tag's prefix in IntelXeFBHidpi.h"

# default sizes
eq "2560x1440, 5120x2880: the five sizes of 0.1.8" "$(sizes 2560 1440 5120x2880)" "2048x1152 1920x1080 1706x960 1600x900 1280x720"
eq "2560x1440, 4096x2304: the same" "$(sizes 2560 1440 4096x2304)" "2048x1152 1920x1080 1706x960 1600x900 1280x720"
eq "3840x2160, 5120x2880 (issue #10)" "$(sizes 3840 2160 5120x2880)" "2560x1440 2400x1350 1920x1080"
eq "3840x2160, 4096x2304 (0.1.8)" "$(sizes 3840 2160 4096x2304)" "1920x1080"
eq "3440x1440, 5120x2880" "$(sizes 3440 1440 5120x2880)" "2292x960 2150x900 1720x720"
eq "3440x1440, 4096x2304" "$(sizes 3440 1440 4096x2304)" "1720x720"
eq "1920x1080, 5120x2880" "$(sizes 1920 1080 5120x2880)" "1536x864 1440x810 1280x720 1200x674 960x540"
eq "2560x1600, 5120x2880" "$(sizes 2560 1600 5120x2880)" "2048x1280 1920x1200 1706x1066 1600x1000 1280x800"
eq "5120x2880 panel, 5120x2880" "$(sizes 5120 2880 5120x2880)" "2560x1440"
eq "7680x4320 panel, 5120x2880: none" "$(sizes 7680 4320 5120x2880)" ""

# sizes asked for
eq "2560x1440 + 2560x1440: the 5K backing on the test monitor" "$(sizes 2560 1440 5120x2880 2560x1440)" "2048x1152 1920x1080 1706x960 1600x900 1280x720 2560x1440"
eq "a size already in the list once" "$(sizes 3840 2160 5120x2880 2560x1440 1920x1080)" "2560x1440 2400x1350 1920x1080"
eq "1920x1080 + 2560x1440 (factor 2.67)" "$(sizes 1920 1080 5120x2880 2560x1440)" "1536x864 1440x810 1280x720 1200x674 960x540 2560x1440"
looks_sizes 2560 1440 4096x2304 2560x1440 >/dev/null 2>&1 && bad "2560x1440 under 4096x2304 must be refused" || ok "2560x1440 under 4096x2304 refused (an older IntelXeFB)"
looks_sizes 3840 2160 5120x2880 3072x1728 >/dev/null 2>&1 && bad "3072x1728 (6144x3456) must be refused" || ok "3072x1728 on 4K refused (6144x3456 above the limit)"
looks_sizes 2560 1440 5120x2880 600x400 >/dev/null 2>&1 && bad "600x400 must be refused" || ok "below 640x480 refused"
for x in 2560 x1440 2560x 25a0x1440 2560x1440x2 -1x5; do
	looks_sizes 2560 1440 5120x2880 "$x" >/dev/null 2>&1 && bad "[$x] must be refused" || ok "[$x] refused"
done
msg=$(looks_sizes 2560 1440 4096x2304 2560x1440 2>&1 >/dev/null)
case "$msg" in *"5120x2880 backing"*"4096x2304"*) ok "the refusal names the backing and the limit" ;; *) bad "refusal text: $msg" ;; esac

# the override
f=$W/override.plist
write_override "$f" 19501 29964 "2560 1440" "2400 1350" "1920 1080" && ok "write_override ran" || bad "write_override failed"
pb() { /usr/libexec/PlistBuddy -c "Print :$1" "$f" 2>/dev/null; }
eq "vendor id" "$(pb DisplayVendorID)" 19501
eq "product id" "$(pb DisplayProductID)" 29964
eq "our mark" "$(pb IntelXeHiDPI)" true
n=0; while pb "scale-resolutions:$n" >/dev/null; do n=$((n + 1)); done
eq "four entries a size" "$n" 12
hexof() { plutil -extract "scale-resolutions.$1" raw -o - "$f" | base64 -D | xxd -p | tr -d '\n'; }
eq "entry 0: 5120x2880" "$(hexof 0)" 0000140000000b40
eq "entry 3: 5120x2880, flags 1, set 0x00200000" "$(hexof 3)" 0000140000000b400000000100200000
eq "entry 8: 3840x2160, flags 1" "$(hexof 8)" 00000f000000087000000001
eq "entry 11: 3840x2160, flags 9, set 0x00A00000" "$(hexof 11)" 00000f00000008700000000900a00000
plutil -lint "$f" >/dev/null && ok "plutil -lint" || bad "plutil -lint"

if [ "$fails" = 0 ]; then echo "== test-hidpi: all passed"; else echo "== test-hidpi: $fails failed"; exit 1; fi
