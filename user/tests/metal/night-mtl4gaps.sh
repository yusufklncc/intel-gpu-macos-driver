# SPDX-License-Identifier: MIT
# night phase G (branch mtl4gaps): the Metal 4 gaps closed in nullmoth/plugin/NVMTLMetal4.m - commit feedback handlers,
# depth/stencil pipeline variants, suspended/resumed passes, MTL4 acceleration structures, allocatedSize, tensor copies.
# Sourced by a night script (which defines tmo, say and $O), or run directly: bash night-mtl4gaps.sh [stage dir] (then
# tmo/say/O are defined here, the log is <stage>/out/log.txt).
# Stage dir (default ~/b580/mtl4gaps): the branch's NVMTLDriver.bundle and nvmtl_interpose.dylib, and its tests
# (build-intelxe.sh tests: m4_host, mtl4_e2e, mtl4_compiler, mtl4_linking, mtl_m4_inherit, link_host + link/,
# refl_host + refl/, tile_host + tile/). The plugin is used by the test processes only; nothing is installed.
# Expected:
#   G1 m4_host (no GPU) 42 PASS, exit=0; G2 mtl_m4_inherit PASS; G3 link_host 19 PASS; G4 refl_host 20 PASS; G5 tile_host 12 PASS
#   G6 mtl4_e2e all, Metal 4 off: SKIP, exit=3
#   G7 mtl4_e2e <case>, NVMTL_METAL4=1, one process per case: every case exit=0 (feedback crashed before this branch;
#      depth, suspend, allocsize and accel are the closed gaps; accel needs supportsRaytracing)
#   G8 mtl4_e2e dtindirect (the gap left): FAIL expected (the dispatch is dropped), exit=4
#   G9 mtl4_compiler 14 PASS, mtl4_linking 18 PASS (NVMTL_METAL4=1)
# Each test has its own timeout (tmo, bash: the DYLD_* variables reach the test; no perl/env wrapper). After two timeouts
# the GPU cases stop (the GPU may be stuck). GuC/GT reset counts are logged before and after.
phase_mtl4gaps() {
  local D=${1:-~/b580/mtl4gaps} R="$O/mtl4gaps"; mkdir -p "$R"
  local S="NVMTL_ENABLE=1 NVMTL_BUNDLE=$D/NVMTLDriver.bundle DYLD_INSERT_LIBRARIES=$D/nvmtl_interpose.dylib"
  local M4="NVMTL_PROCESS_ENV=1 NVMTL_METAL4=1" TO=0
  local stats='GuC context resets [0-9]+; GT resets [0-9]+'
  say "G: Metal 4 gaps - $(sysctl -n debug.intelxe.stats 2>/dev/null | grep -oE "$stats")"
  ( cd "$D" && export $S; tmo 50 ./m4_host "$D/NVMTLDriver.bundle" > "$R/1-m4-host.txt" 2>&1; echo "exit=$?" >> "$R/1-m4-host.txt" )
  say "G1 m4_host (no GPU; want 42 PASS, exit=0): $(grep -m1 'another NVMTLDriver\|setup:' "$R/1-m4-host.txt" | cut -c1-200) $(tail -2 "$R/1-m4-host.txt" | tr '\n' ' ') FAIL: $(grep '^FAIL' "$R/1-m4-host.txt" | cut -c1-160 | head -4 | tr '\n' ';')"
  ( cd "$D" && export $S; tmo 30 ./mtl_m4_inherit "$D/NVMTLDriver.bundle" > "$R/2-inherit.txt" 2>&1; echo "exit=$?" >> "$R/2-inherit.txt" )
  say "G2 mtl_m4_inherit (no GPU; want PASS): $(grep -E '^(PASS|FAIL) \(|another NVMTLDriver' "$R/2-inherit.txt" | head -2 | cut -c1-200 | tr '\n' ' ') $(tail -1 "$R/2-inherit.txt")"
  local h
  for h in link refl tile; do
    ( cd "$D" && export $S; tmo 50 ./${h}_host "$D/NVMTLDriver.bundle" "$D/$h" > "$R/3-$h-host.txt" 2>&1; echo "exit=$?" >> "$R/3-$h-host.txt" )
    say "G3 ${h}_host (no GPU; want link 19 / refl 20 / tile 12 PASS): $(tail -2 "$R/3-$h-host.txt" | tr '\n' ' ')"
  done
  ( cd "$D" && export $S; tmo 50 ./mtl4_e2e all > "$R/6-e2e-off.txt" 2>&1; echo "exit=$?" >> "$R/6-e2e-off.txt" )
  say "G6 mtl4_e2e all, Metal 4 off (want SKIP, exit=3): $(grep -m1 '^SKIP' "$R/6-e2e-off.txt" | cut -c1-120) $(tail -1 "$R/6-e2e-off.txt")"
  local c out
  for c in $(cd "$D" && ./mtl4_e2e list | grep -v '(gaps)'); do
    if [ "$TO" -ge 2 ]; then say "G7 mtl4_e2e $c: not run (two timeouts: the GPU may be stuck)"; continue; fi
    out="$R/7-e2e-$c.txt"
    ( cd "$D" && export $S $M4 NVMTL_LOG_PATH="$R/7-$c.log"; tmo 50 ./mtl4_e2e "$c" > "$out" 2>&1; echo "exit=$?" >> "$out" )
    grep -q '^TIMEOUT after' "$out" && TO=$((TO + 1))
    say "G7 mtl4_e2e $c (want exit=0): $(grep -E '^[0-9]+ PASS' "$out" | tail -1) $(tail -1 "$out") FAIL: $(grep '^FAIL' "$out" | cut -c1-160 | head -3 | tr '\n' ';')"
  done
  if [ "$TO" -lt 2 ]; then
    ( cd "$D" && export $S $M4 NVMTL_LOG_PATH="$R/8.log"; tmo 50 ./mtl4_e2e dtindirect > "$R/8-dtindirect.txt" 2>&1; echo "exit=$?" >> "$R/8-dtindirect.txt" )
    say "G8 mtl4_e2e dtindirect (the gap left; want FAIL, exit=4): $(grep -E '^(PASS|FAIL) ' "$R/8-dtindirect.txt" | cut -c1-120 | head -1) $(tail -1 "$R/8-dtindirect.txt")"
    ( cd "$D" && export $S $M4 NVMTL_LOG_PATH="$R/9a.log"; tmo 50 ./mtl4_compiler > "$R/9-compiler.txt" 2>&1; echo "exit=$?" >> "$R/9-compiler.txt" )
    say "G9 mtl4_compiler, NVMTL_METAL4=1 (want 14 PASS): $(tail -2 "$R/9-compiler.txt" | tr '\n' ' ')"
    ( cd "$D" && export $S $M4 NVMTL_LOG_PATH="$R/9b.log"; tmo 50 ./mtl4_linking > "$R/9-linking.txt" 2>&1; echo "exit=$?" >> "$R/9-linking.txt" )
    say "G9 mtl4_linking, NVMTL_METAL4=1 (want 18 PASS): $(tail -2 "$R/9-linking.txt" | tr '\n' ' ')"
  fi
  say "G: after: $(sysctl -n debug.intelxe.stats 2>/dev/null | grep -oE "$stats")"
}

# run directly: bash night-mtl4gaps.sh [stage dir]
if [ "${BASH_SOURCE[0]}" = "$0" ]; then
  STAGE=${1:-~/b580/mtl4gaps}
  O="$STAGE/out"; mkdir -p "$O"
  say() { echo "$*" | tee -a "$O/log.txt"; }
  tmo() {
    local secs=$1; shift
    "$@" &
    local pid=$!
    ( trap 'exit 0' TERM
      for ((i = 0; i < secs * 10; i++)); do sleep 0.1; kill -0 "$pid" 2>/dev/null || exit 0; done
      echo "TIMEOUT after ${secs} s: $*"; kill -TERM "$pid" 2>/dev/null; sleep 2; kill -KILL "$pid" 2>/dev/null ) &
    local w=$!
    wait "$pid"; local rc=$?
    kill "$w" 2>/dev/null; wait "$w" 2>/dev/null
    return $rc
  }
  say "mtl4gaps run $(date '+%Y-%m-%d %H:%M:%S'), $(sw_vers -productVersion 2>/dev/null), stage $STAGE"
  phase_mtl4gaps "$STAGE"
  touch "$O/DONE"
fi
