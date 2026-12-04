#!/bin/bash
# SPDX-License-Identifier: MIT
# test-efi-flow.sh [PACKAGE_DIR]: runs templates/efi.sh against a fake EFI folder made from efi/sample-z790/config.plist,
# set back to how stage 1 leaves it, in a throwaway folder: no root, no EFI partition, no NVRAM. Without PACKAGE_DIR the
# package's IntelXe.kext and SSDT-ARCOFF.aml are stand-ins (and the 0.1.3 table, for adapting it). Checks status, plan,
# apply, settings, undo, the plan hash, a different kext, the ACPI path check, SSDT-ARCOFF adapted to other ports (with
# iasl, when there is one, to disassemble and compare), an earlier B580.kext entry, the boot-path and the ioreg parsing;
# HybridPM.kext by CPU (hybrid with and without Lilu, an existing entry, an earlier build, not hybrid), and its undo;
# then the shared test vectors of the EFI rules (test-efi-vectors.sh); last, tools/parity/devices.py (efi-rules.json's
# cards and the other copies of the supported-device list).
set -uo pipefail
R=$(cd "$(dirname "$0")" && pwd)
S=$R/templates/efi.sh
ROOT=$(mktemp -d -t ixeefi)
trap 'rm -rf -- "$ROOT"' EXIT
fails=0
ok() { echo "ok    $*"; }
bad() { echo "FAIL  $*"; fails=$((fails + 1)); }

# the package: the real one, or stand-ins
P=$ROOT/pkg
if [ $# -ge 1 ]; then
    mkdir -p "$P"; ditto "$1/EFI" "$P/EFI"; [ -f "$1/SHA256SUMS" ] && cp "$1/SHA256SUMS" "$P/"
else
    mkdir -p "$P/EFI/OC/Kexts/IntelXe.kext/Contents/MacOS" "$P/EFI/OC/ACPI"
    printf 'stand-in IntelXe executable\n' > "$P/EFI/OC/Kexts/IntelXe.kext/Contents/MacOS/IntelXe"
    plutil -create xml1 "$P/EFI/OC/Kexts/IntelXe.kext/Contents/Info.plist"
    plutil -insert CFBundleVersion -string 9.9.9 "$P/EFI/OC/Kexts/IntelXe.kext/Contents/Info.plist"
    printf 'SSDT\x2f\x04_SB_PC00PEG1PEGP stand-in' > "$P/EFI/OC/ACPI/SSDT-ARCOFF.aml"
    mkdir -p "$P/EFI/OC/Kexts/HybridPM.kext/Contents/MacOS"
    printf 'stand-in HybridPM executable\n' > "$P/EFI/OC/Kexts/HybridPM.kext/Contents/MacOS/HybridPM"
    plutil -create xml1 "$P/EFI/OC/Kexts/HybridPM.kext/Contents/Info.plist"
    plutil -insert CFBundleIdentifier -string io.github.yusufklncc.HybridPM "$P/EFI/OC/Kexts/HybridPM.kext/Contents/Info.plist"
    plutil -insert CFBundleVersion -string 9.9.8 "$P/EFI/OC/Kexts/HybridPM.kext/Contents/Info.plist"
    (cd "$P" && find EFI -type f | LC_ALL=C sort | while IFS= read -r f; do shasum -a 256 "$f"; done > SHA256SUMS)
fi

# the EFI as stage 1 leaves it: IntelXe.kext and SSDT-ARCOFF disabled (as in the sample), no SIP/AMFI settings, the quirks
# not set, boot-args not in NVRAM > Delete
F=$ROOT/efi
mkdir -p "$F/EFI/OC/Kexts" "$F/EFI/OC/ACPI" "$F/EFI/BOOT"
: > "$F/EFI/OC/OpenCore.efi"
C=$F/EFI/OC/config.plist
cp "$R/../efi/sample-z790/config.plist" "$C"
A=NVRAM.Add.7C436110-AB2A-4BBB-A880-FE41995C9F82
plutil -replace $A.csr-active-config -data AAAAAA== "$C"
plutil -replace $A.boot-args -string "keepsyms=1 debug=0x100 darkwake=0 -btlfxboardid revcpu=1 ctrsmt=off" "$C"
plutil -replace Booter.Quirks.ResizeAppleGpuBars -integer -1 "$C"
plutil -replace Kernel.Quirks.DisableIoMapper -bool false "$C"
plutil -replace UEFI.Output.ReconnectGraphicsOnConnect -bool true "$C"
plutil -remove NVRAM.Delete.7C436110-AB2A-4BBB-A880-FE41995C9F82.0 "$C"   # boot-args
cp "$C" "$ROOT/config.stage1"

export INTELXE_STATE_DIR=$ROOT/state INTELXE_BOOT_PATH="" INTELXE_CARD_ACPI_PATH='\_SB.PC00.PEG1.PEGP'
export INTELXE_CPU_BRAND='Intel(R) Core(TM) i9-9900K CPU @ 3.60GHz'   # no efficiency cores: no HybridPM.kext (tested below)
efi() { "$S" --package "$P" --efi "$F" "$@"; }
state() { efi --status | sed -n "s/^$1=//p"; }
expect() { # expect WHAT KEY VALUE
    local got; got=$(state "$2")
    if [ "$got" = "$3" ]; then ok "$1: $2=$got"; else bad "$1: $2=$got, expected $3"; fi
}
has() { # has WHAT FILE TEXT
    if grep -qF -- "$3" "$2"; then ok "$1"; else bad "$1: no '$3' in:"; sed 's/^/        /' "$2"; fi
}
hasnt() { if grep -qF -- "$3" "$2"; then bad "$1: '$3' in:"; sed 's/^/        /' "$2"; else ok "$1"; fi; }
hash() { shasum -a 256 < "$1" | cut -d' ' -f1; }
pp() { plutil -p "$1"; }   # the parsed contents, for comparing two config.plists

expect "stage 1" opencore yes
expect "stage 1" efi_source folder
expect "stage 1" kext_file absent
expect "stage 1" kext_entry disabled
expect "stage 1" ssdt_file absent
expect "stage 1" ssdt_entry disabled
expect "stage 1" ssdt_package_names_card yes
expect "stage 1" plan_changes 5
expect "stage 1" settings_changes 6
expect "stage 1" backup none
expect "stage 1, a CPU without efficiency cores" hybridpm_needed no

efi --plan > "$ROOT/plan" 2>&1 || bad "--plan exited with an error"
has "plan copies the kext" "$ROOT/plan" "copy     EFI/OC/Kexts/IntelXe.kext"
has "plan enables the kext entry" "$ROOT/plan" "Kernel > Add, item 15 (IntelXe.kext): Enabled false -> true"
has "plan copies the SSDT" "$ROOT/plan" "copy     EFI/OC/ACPI/SSDT-ARCOFF.aml"
has "plan enables the SSDT entry" "$ROOT/plan" "ACPI > Add, item 5 (SSDT-ARCOFF.aml): Enabled false -> true"
has "plan records the boot path from now on" "$ROOT/plan" "ExposeSensitiveData: 6 -> 7"
has "plan names the EFI" "$ROOT/plan" "EFI: the folder $F"

efi --apply --expect 0000 > "$ROOT/out" 2>&1 && bad "--apply with another plan's hash went ahead" || ok "--apply with another plan's hash refuses"
cmp -s "$C" "$ROOT/config.stage1" && [ ! -e "$F/EFI/OC/Kexts/IntelXe.kext" ] && ok "... and changes nothing" || bad "it changed the EFI"

efi --apply --expect "$(hash "$ROOT/plan")" > "$ROOT/out" 2>&1 || { bad "--apply exited with an error"; cat "$ROOT/out"; }
expect "after --apply" kext_file same
expect "after --apply" kext_entry enabled
expect "after --apply" ssdt_file same
expect "after --apply" ssdt_entry enabled
expect "after --apply" plan_changes 0
expect "after --apply" backup_kind "IntelXe files"
cp "$ROOT/config.stage1" "$ROOT/want"
plutil -replace Kernel.Add.15.Enabled -bool true "$ROOT/want"
plutil -replace ACPI.Add.5.Enabled -bool true "$ROOT/want"
plutil -replace Misc.Security.ExposeSensitiveData -integer 7 "$ROOT/want"
[ "$(pp "$C")" = "$(pp "$ROOT/want")" ] && ok "config.plist: those three values changed, the rest is the same" || { bad "config.plist differs from the expected edit:"; diff <(pp "$ROOT/want") <(pp "$C") | head -20; }
head -c 5 "$C" | grep -q '<?xml' && plutil -lint -s "$C" && ok "config.plist stays an XML property list" || bad "config.plist is not XML"
[ -z "$(find "$F" -name '._*')" ] && ok "no AppleDouble files on the EFI" || bad "AppleDouble files on the EFI"
b=$(state backup); [ -f "$b/EFI/OC/config.plist" ] && cmp -s "$b/EFI/OC/config.plist" "$ROOT/config.stage1" && ok "the backup holds the EFI as it was" || bad "backup $b is not the EFI as it was"
cp "$C" "$ROOT/config.files"
efi --plan > "$ROOT/plan" 2>&1; has "plan after --apply" "$ROOT/plan" "nothing to change"

efi --settings-plan > "$ROOT/splan" 2>&1 || bad "--settings-plan exited with an error"
has "settings: ResizeAppleGpuBars" "$ROOT/splan" "ResizeAppleGpuBars: -1 -> 10"
has "settings: DisableIoMapper" "$ROOT/splan" "DisableIoMapper: false -> true"
has "settings: ReconnectGraphicsOnConnect" "$ROOT/splan" "ReconnectGraphicsOnConnect: true -> false"
has "settings: SIP" "$ROOT/splan" "csr-active-config: 0x0 -> 0x803"
has "settings: boot-args" "$ROOT/splan" "add amfi_get_out_of_my_way=0x1 intelxe_surfvram=2"
has "settings: NVRAM > Delete" "$ROOT/splan" "add boot-args (so that"
efi --settings-apply --expect "$(hash "$ROOT/splan")" > "$ROOT/out" 2>&1 || { bad "--settings-apply exited with an error"; cat "$ROOT/out"; }
expect "after --settings-apply" settings_changes 0
[ "$(plutil -extract $A.csr-active-config raw -o - "$C")" = AwgAAA== ] && ok "csr-active-config is 03080000" || bad "csr-active-config"
[ "$(plutil -extract $A.boot-args raw -o - "$C")" = "keepsyms=1 debug=0x100 darkwake=0 -btlfxboardid revcpu=1 ctrsmt=off amfi_get_out_of_my_way=0x1 intelxe_surfvram=2" ] \
    && ok "boot-args: added to, the rest kept" || bad "boot-args: $(plutil -extract $A.boot-args raw -o - "$C")"
plutil -replace $A.csr-active-config -data 7w8AAA== "$C"
expect "a wider SIP setting (0xfef) is kept" settings_changes 0

efi --undo-plan > "$ROOT/uplan" 2>&1
has "undo plan puts config.plist back" "$ROOT/uplan" "restore  EFI/OC/config.plist"
has "undo plan warns about the later edit" "$ROOT/uplan" "config.plist was changed after that change"
efi --undo --expect "$(hash "$ROOT/uplan")" > "$ROOT/out" 2>&1 || { bad "--undo exited with an error"; cat "$ROOT/out"; }
cmp -s "$C" "$ROOT/config.files" && ok "--undo of the settings: config.plist as after --apply" || bad "--undo of the settings"
efi --undo-plan > "$ROOT/uplan" 2>&1
has "second undo removes the kext" "$ROOT/uplan" "remove   EFI/OC/Kexts/IntelXe.kext (it was not there before)"
efi --undo > "$ROOT/out" 2>&1 || { bad "second --undo exited with an error"; cat "$ROOT/out"; }
cmp -s "$C" "$ROOT/config.stage1" && ok "--undo of the files: config.plist byte for byte as in stage 1" || bad "config.plist not back"
expect "after both --undo" kext_file absent
expect "after both --undo" ssdt_file absent
efi --undo > "$ROOT/out" 2>&1 && bad "a third --undo went ahead" || ok "nothing left to undo"
has "... and says so" "$ROOT/out" "no backup to put back"

# a config.plist without NVRAM > Delete: stage 2 adds it (plutil -insert makes no missing parent: before, --settings-apply
# stopped there after the backup)
plutil -remove NVRAM.Delete "$C"; cp "$C" "$ROOT/config.nodel"
efi --settings-plan > "$ROOT/splan" 2>&1
has "no NVRAM > Delete: the plan adds it" "$ROOT/splan" "config   NVRAM > Delete: add (missing)"
efi --settings-apply --expect "$(hash "$ROOT/splan")" > "$ROOT/out" 2>&1 && ok "--settings-apply without NVRAM > Delete" || { bad "--settings-apply without NVRAM > Delete:"; cat "$ROOT/out"; }
[ "$(plutil -extract NVRAM.Delete.7C436110-AB2A-4BBB-A880-FE41995C9F82 xml1 -o - "$C" | grep -c '<string>')" = 2 ] && ok "... with csr-active-config and boot-args in it" || bad "NVRAM > Delete after --settings-apply"
expect "... and nothing left to change" settings_changes 0
efi --undo > /dev/null 2>&1; cmp -s "$C" "$ROOT/config.nodel" && ok "--undo: config.plist as before" || bad "--undo after adding NVRAM > Delete"
cp "$ROOT/config.stage1" "$C"

# a change that stopped before its list of changes was written (efi.sh wrote "changed" last until 0.1.4; now each step
# is listed before it is made): --undo-plan and --undo pass over it to the change before
efi --apply > /dev/null 2>&1; b=$(state backup)
s=$(dirname "$b")/999-20991231-235959; mkdir "$s"; ditto "$b/EFI" "$s/EFI"; echo settings > "$s/kind"; echo '2099-12-31 23:59:59' > "$s/date"
efi --undo-plan > "$ROOT/uplan" 2> "$ROOT/err"; r=$?
[ $r = 0 ] && [ ! -s "$ROOT/err" ] && grep -qF "from     $s (settings" "$ROOT/uplan" && ok "a backup without its list: the undo plan names it, no error" || { bad "undo plan for a backup without its list ($r):"; cat "$ROOT/err" "$ROOT/uplan"; }
efi --undo --expect "$(hash "$ROOT/uplan")" > "$ROOT/out" 2>&1 && [ -f "$s/restored" ] && [ "$(state backup)" = "$b" ] && ok "... --undo marks it put back; the next undo is the change before" || { bad "--undo of a backup without its list"; cat "$ROOT/out"; }
[ "$(cat "$b/changed")" = "$(printf 'Kexts/IntelXe.kext\nACPI/SSDT-ARCOFF.aml\nconfig.plist')" ] && ok "the list names each step in order: $(tr '\n' ' ' < "$b/changed")" || bad "the list of changes: $(cat "$b/changed")"
efi --undo > /dev/null 2>&1; cmp -s "$C" "$ROOT/config.stage1" && [ ! -e "$F/EFI/OC/Kexts/IntelXe.kext" ] && ok "... and that undo gives stage 1 back" || bad "undo after passing over a backup without its list"

# undo acts only on what the rules change (undo_paths): another line in a backup's list is named and left alone
mkdir -p "$F/EFI/OC/Drivers"; printf 'driver\n' > "$F/EFI/OC/Drivers/OpenRuntime.efi"
efi --apply > /dev/null 2>&1; b=$(state backup); echo Drivers/OpenRuntime.efi >> "$b/changed"; rm -f "$b/EFI/OC/Drivers/OpenRuntime.efi"
efi --undo-plan > "$ROOT/uplan" 2>&1
has "a path outside undo_paths: the undo plan names it" "$ROOT/uplan" "note     the backup lists EFI/OC/Drivers/OpenRuntime.efi, which these rules never change: left as it is"
hasnt "... and does not remove it" "$ROOT/uplan" "remove   EFI/OC/Drivers/OpenRuntime.efi"
efi --undo --expect "$(hash "$ROOT/uplan")" > /dev/null 2>&1
[ -f "$F/EFI/OC/Drivers/OpenRuntime.efi" ] && cmp -s "$C" "$ROOT/config.stage1" && [ ! -e "$F/EFI/OC/Kexts/IntelXe.kext" ] && ok "--undo: the rest put back, that file left" || bad "--undo with a path outside undo_paths"
rm -rf "$F/EFI/OC/Drivers"

# a package whose EFI files differ from its SHA256SUMS is not copied
if [ -f "$P/SHA256SUMS" ]; then
    cp -p "$P/EFI/OC/ACPI/SSDT-ARCOFF.aml" "$ROOT/aml"; printf 'x' >> "$P/EFI/OC/ACPI/SSDT-ARCOFF.aml"
    efi --apply > "$ROOT/out" 2>&1 && bad "--apply copied from a damaged package" || has "a damaged package is refused" "$ROOT/out" "differ from its SHA256SUMS"
    cmp -s "$C" "$ROOT/config.stage1" && ok "... and nothing changed" || bad "the EFI changed"
    cp -p "$ROOT/aml" "$P/EFI/OC/ACPI/SSDT-ARCOFF.aml"
    # a file in a kext that SHA256SUMS does not list would be copied unchecked: refused too (as IntelXe-EFI.ps1 does)
    mkdir -p "$P/EFI/OC/Kexts/IntelXe.kext/Contents/Resources"; printf 'added later\n' > "$P/EFI/OC/Kexts/IntelXe.kext/Contents/Resources/extra"
    efi --apply > "$ROOT/out" 2>&1 && bad "--apply copied a file SHA256SUMS does not list" || has "a file SHA256SUMS does not list is refused" "$ROOT/out" "not listed in SHA256SUMS: EFI/OC/Kexts/IntelXe.kext/Contents/Resources/extra"
    cmp -s "$C" "$ROOT/config.stage1" && [ ! -e "$F/EFI/OC/Kexts/IntelXe.kext" ] && ok "... and nothing changed" || bad "the EFI changed"
    rm -rf "$P/EFI/OC/Kexts/IntelXe.kext/Contents/Resources"
    efi --plan > "$ROOT/plan" 2>&1; hasnt "with SHA256SUMS: no note about it" "$ROOT/plan" "no SHA256SUMS"
    mv "$P/SHA256SUMS" "$ROOT/sums"; efi --plan > "$ROOT/plan" 2>&1; mv "$ROOT/sums" "$P/SHA256SUMS"
    has "without SHA256SUMS: the plan says the files are not checked" "$ROOT/plan" "note     the package has no SHA256SUMS: its files are not checked"
fi

# a different IntelXe.kext in the EFI is replaced; the same one is left alone
efi --apply > /dev/null 2>&1
printf 'older build\n' >> "$F/EFI/OC/Kexts/IntelXe.kext/Contents/MacOS/IntelXe"
expect "an older kext in the EFI" kext_file different
efi --plan > "$ROOT/plan" 2>&1; has "plan replaces it" "$ROOT/plan" "replace  EFI/OC/Kexts/IntelXe.kext"
efi --apply > /dev/null 2>&1; expect "after --apply" kext_file same
efi --undo > /dev/null 2>&1; efi --undo > /dev/null 2>&1

# the ACPI path: SSDT-ARCOFF only when a table names the card's port (or the package's can be adapted to it, below)
PX=$ROOT/pkg-stand-in; ditto "$P/EFI" "$PX/EFI"; printf 'SSDT\x2f\x04_SB_PC00PEG1PEGP stand-in' > "$PX/EFI/OC/ACPI/SSDT-ARCOFF.aml"
INTELXE_CARD_ACPI_PATH='\_SB.PC00.PEG0.PEGP' "$S" --package "$PX" --efi "$F" --plan > "$ROOT/plan" 2>&1
hasnt "another port, a table it cannot adapt: the SSDT is not copied" "$ROOT/plan" "EFI/OC/ACPI/SSDT-ARCOFF.aml"
has "another port: says why" "$ROOT/plan" "the card's port here is \\_SB.PC00.PEG0.PEGP, and the package's SSDT-ARCOFF.aml is not laid out"
INTELXE_CARD_ACPI_PATH='\_SB.PC00.PEG1' "$S" --package "$PX" --efi "$F" --plan > "$ROOT/plan" 2>&1
hasnt "a shorter path inside the package's does not count as named" "$ROOT/plan" "EFI/OC/ACPI/SSDT-ARCOFF.aml"
INTELXE_CARD_ACPI_PATH=none efi --plan > "$ROOT/plan" 2>&1; has "no ACPI name: says so" "$ROOT/plan" "has no ACPI name"
INTELXE_CARD_ACPI_PATH= efi --plan > "$ROOT/plan" 2>&1; has "no card: says so" "$ROOT/plan" "No Arc B580 found"
printf 'SSDT\x2f\x04_SB_PC00PEG0PEGP my own build' > "$F/EFI/OC/ACPI/SSDT-ARCOFF.aml"
INTELXE_CARD_ACPI_PATH='\_SB.PC00.PEG0.PEGP' efi --plan > "$ROOT/plan" 2>&1
has "your own table for this port is kept" "$ROOT/plan" "kept: EFI/OC/ACPI/SSDT-ARCOFF.aml differs"
has "... and its entry enabled" "$ROOT/plan" "ACPI > Add, item 5 (SSDT-ARCOFF.aml): Enabled false -> true"
rm "$F/EFI/OC/ACPI/SSDT-ARCOFF.aml"

# an earlier B580.kext entry is turned off   # intelxe-rename: keep
plutil -insert Kernel.Add -json '{"BundlePath":"B580.kext","Enabled":true,"ExecutablePath":"Contents/MacOS/B580","PlistPath":"Contents/Info.plist"}' -append "$C"   # intelxe-rename: keep
efi --plan > "$ROOT/plan" 2>&1; has "the earlier name is turned off" "$ROOT/plan" "item 16 (B580.kext, the earlier name of IntelXe.kext): Enabled true -> false"   # intelxe-rename: keep
cp "$ROOT/config.stage1" "$C"

# a recorded boot path: no ExposeSensitiveData change
INTELXE_BOOT_PATH='PciRoot(0x0)/Pci(0x1B,0x4)/Pci(0x0,0x0)/NVMe(0x1,00-00-00-00-00-00-00-00)/HD(1,GPT,0b8f5a2c-0000-4000-8000-000000000001,0x28,0x64000)/\EFI\OC\OpenCore.efi%00' efi --plan > "$ROOT/plan" 2>&1
hasnt "with a recorded boot path ExposeSensitiveData stays" "$ROOT/plan" "ExposeSensitiveData"

# OpenCore's boot-path, without --efi: the partition UUID is read from it (this one does not exist)
INTELXE_BOOT_PATH='PciRoot(0x0)/Pci(0x1B,0x4)/Pci(0x0,0x0)/NVMe(0x1,00-00-00-00-00-00-00-00)/HD(1,GPT,0b8f5a2c-0000-4000-8000-000000000001,0x28,0x64000)/\EFI\OC\OpenCore.efi%00' \
    "$S" --package "$P" --status > "$ROOT/out" 2>&1
has "boot-path: source" "$ROOT/out" "efi_source=boot-path"
has "boot-path: partition UUID" "$ROOT/out" "efi_partition=0B8F5A2C-0000-4000-8000-000000000001"
has "a partition that is not there: not checked" "$ROOT/out" "kext_file=unknown"
INTELXE_BOOT_PATH='PciRoot(0x0)/HD(1,MBR,0x1234,0x800,0x1000)' "$S" --package "$P" --status > "$ROOT/out" 2>&1
has "no GPT partition in the boot path: none" "$ROOT/out" "efi_source=none"
"$S" --package "$P" --part disk0s1 --status > "$ROOT/out" 2>&1 && bad "--part took a disk number" || ok "--part takes no disk number"
if [ "$(id -u)" != 0 ]; then
    "$S" --package "$P" --part 0B8F5A2C-0000-4000-8000-000000000001 --apply > "$ROOT/out" 2>&1
    has "--apply on a partition needs root" "$ROOT/out" "needs root"
fi

# the card's ACPI path from ioreg's IOService plane: the bridge two PCI levels above the GPU
cat > "$ROOT/ioreg" <<'EOF'
+-o Root  <class IORegistryEntry, id 0x100000100, retain 30>
  +-o PC00@0  <class IOPCIDevice, id 0x100000200, registered, matched, active, busy 0 (1 ms), retain 20>
  | | {
  | |   "acpi-path" = "IOACPIPlane:/_SB/PC00@0"
  | | }
  | +-o PEG1@1  <class IOPCIDevice, id 0x100000300, registered, matched, active, busy 0 (1 ms), retain 12>
  | | | {
  | | |   "acpi-path" = "IOACPIPlane:/_SB/PC00@0/PEG1@10000"
  | | | }
  | | +-o IOPP  <class IOPCI2PCIBridge, id 0x100000310, registered, matched, active, busy 0 (1 ms), retain 8>
  | |   +-o PEGP@0  <class IOPCIDevice, id 0x100000400, registered, matched, active, busy 0 (1 ms), retain 12>
  | |   | | {
  | |   | |   "vendor-id" = <86800000>
  | |   | |   "device-id" = <e2e20000>
  | |   | |   "acpi-path" = "IOACPIPlane:/_SB/PC00@0/PEG1@10000/PEGP@0"
  | |   | | }
  | |   | +-o IOPP  <class IOPCI2PCIBridge, id 0x100000410, registered, matched, active, busy 0 (1 ms), retain 8>
  | |   |   +-o pci-bridge@1  <class IOPCIDevice, id 0x100000500, registered, matched, active, busy 0 (1 ms), retain 12>
  | |   |   | | {
  | |   |   | |   "vendor-id" = <86800000>
  | |   |   | |   "device-id" = <e3e20000>
  | |   |   | | }
  | |   |   | +-o IOPP  <class IOPCI2PCIBridge, id 0x100000510, registered, matched, active, busy 0 (1 ms), retain 8>
  | |   |   |   +-o display@0  <class IOPCIDevice, id 0x100000600, registered, matched, active, busy 0 (1 ms), retain 12>
  | |   |   |   | {
  | |   |   |   |   "device-id" = <0be20000>
  | |   |   |   |   "vendor-id" = <86800000>
  | |   |   |   | }
  | |   |   |   +-o pci8086,e2f7@0,1  <class IOPCIDevice, id 0x100000700, registered, matched, active, busy 0 (1 ms), retain 9>
  | +-o RP01@1C  <class IOPCIDevice, id 0x100000800, registered, matched, active, busy 0 (1 ms), retain 12>
EOF
got=$(env -u INTELXE_CARD_ACPI_PATH INTELXE_IOREG_FILE="$ROOT/ioreg" "$S" --package "$P" --efi "$F" --status | sed -n 's/^card_acpi_path=//p')
[ "$got" = '\_SB.PC00.PEG1.PEGP' ] && ok "ioreg: the card's port is $got" || bad "ioreg: card_acpi_path=$got"
sed '/PEG1@10000\/PEGP@0/d' "$ROOT/ioreg" > "$ROOT/ioreg2"
got=$(env -u INTELXE_CARD_ACPI_PATH INTELXE_IOREG_FILE="$ROOT/ioreg2" "$S" --package "$P" --efi "$F" --status | sed -n 's/^card_acpi_path=//p')
[ "$got" = '\_SB.PC00.PEG1#PCI(0000)' ] && ok "ioreg: a port without an ACPI name is the root port's path and its address: $got" || bad "ioreg without the port's name: $got"
sed '/PEG1@10000/d' "$ROOT/ioreg" > "$ROOT/ioreg2n"   # neither the port nor the root port above it named
got=$(env -u INTELXE_CARD_ACPI_PATH INTELXE_IOREG_FILE="$ROOT/ioreg2n" "$S" --package "$P" --efi "$F" --status | sed -n 's/^card_acpi_path=//p')
[ "$got" = none ] && ok "ioreg: the port and the root port without an ACPI name: 'none'" || bad "ioreg without both names: $got"
sed 's/<0be20000>/<0ce20000>/' "$ROOT/ioreg" > "$ROOT/ioreg4"   # an Arc B570 (8086:e20c) in the same slot
got=$(env -u INTELXE_CARD_ACPI_PATH INTELXE_IOREG_FILE="$ROOT/ioreg4" "$S" --package "$P" --efi "$F" --status | sed -n 's/^card_acpi_path=//p')
[ "$got" = '\_SB.PC00.PEG1.PEGP' ] && ok "ioreg: a B570's port is $got" || bad "ioreg with a B570: card_acpi_path=$got"
sed 's/<0be20000>/<12e20000>/' "$ROOT/ioreg" > "$ROOT/ioreg6"   # an Arc Pro B50 (8086:e212) in the same slot
got=$(env -u INTELXE_CARD_ACPI_PATH INTELXE_IOREG_FILE="$ROOT/ioreg6" "$S" --package "$P" --efi "$F" --status | sed -n 's/^card_acpi_path=//p')
[ "$got" = '\_SB.PC00.PEG1.PEGP' ] && ok "ioreg: a Pro B50's port is $got" || bad "ioreg with a Pro B50: card_acpi_path=$got"
sed 's/<0be20000>/<23e20000>/' "$ROOT/ioreg" > "$ROOT/ioreg7"   # an Arc Pro B70 (8086:e223, BMG-G31): tester boot-arg only
got=$(env -u INTELXE_CARD_ACPI_PATH INTELXE_IOREG_FILE="$ROOT/ioreg7" "$S" --package "$P" --efi "$F" --status | sed -n 's/^card_acpi_path=//p')
[ -z "$got" ] && ok "ioreg: a Pro B70 (BMG-G31) is not a card for efi.sh, no path" || bad "ioreg with 8086:e223: $got"
grep -v 0be20000 "$ROOT/ioreg" > "$ROOT/ioreg3"
got=$(env -u INTELXE_CARD_ACPI_PATH INTELXE_IOREG_FILE="$ROOT/ioreg3" "$S" --package "$P" --efi "$F" --status | sed -n 's/^card_acpi_path=//p')
[ -z "$got" ] && ok "ioreg: no card, no path" || bad "ioreg without a card: $got"
sed 's/<0be20000>/<0de20000>/' "$ROOT/ioreg" > "$ROOT/ioreg5"   # 8086:e20d, a BMG-G21 id outside CARD_IDS
got=$(env -u INTELXE_CARD_ACPI_PATH INTELXE_IOREG_FILE="$ROOT/ioreg5" "$S" --package "$P" --efi "$F" --status | sed -n 's/^card_acpi_path=//p')
[ -z "$got" ] && ok "ioreg: an id efi.sh does not support, no path" || bad "ioreg with 8086:e20d: $got"

# SSDT-ARCOFF adapted to another port. The table: the package's, or (with stand-ins) the 0.1.3 SSDT-ARCOFF.aml, which
# iasl 20260408 builds from efi/SSDT-ARCOFF.dsl
PA=$ROOT/pkg-aml; ditto "$P/EFI" "$PA/EFI"
if [ $# = 0 ]; then
    h=53534454da000000024c5745580000004152434f4646000000100000494e544c08042620a01800155c2f045f53425f5043303050454731
    h=${h}504547500600a04c09905b125c5f4f5349605f4f53490d44617277696e001044085c2f045f53425f5043303050454731504547505b824d
    h=${h}0642524731085f4144520c000001005b824b0547465830085f41445200144e045f44534d04a009936a00a411030103a4123b060d6e616d
    h=${h}6500110c0a0923646973706c6179000d494f4e616d65000d23646973706c6179000d636c6173732d636f64650011070a04ffffffff
    printf "$(printf '%s' "$h" | sed 's/../\\x&/g')" > "$PA/EFI/OC/ACPI/SSDT-ARCOFF.aml"
fi
PAML=$PA/EFI/OC/ACPI/SSDT-ARCOFF.aml
eval "$(sed -n '/^hexof()/p; /^namepath_hex()/,/^}/p; /^card_split()/,/^}/p; /^adr_hex()/,/^}/p; /^aml_names_card()/,/^}/p; /^aml_hex_names_card()/,/^}/p' "$S")"   # efi.sh's own check
PORTRE=$(plutil -extract ssdt.port_pattern raw -o - "$R/templates/efi-rules.json")             # ... with its rule
names() { CARD=$1 aml_names_card "$2"; }
sum_ok() { [ $(( $(od -An -v -tu1 "$1" | tr -s ' \n' '+' | sed 's/^+//; s/+$//') & 255 )) = 0 ]; }
len_ok() { [ "$(od -An -v -tu4 -j4 -N4 "$1" | tr -d ' ')" = "$(wc -c < "$1" | tr -d ' ')" ]; }
IASL=$(command -v iasl || ls /opt/homebrew/bin/iasl /usr/local/bin/iasl 2>/dev/null | head -1 || true)
F2=$ROOT/efi2
fresh() { rm -rf "$F2"; mkdir -p "$F2/EFI/OC/ACPI" "$F2/EFI/OC/Kexts"; : > "$F2/EFI/OC/OpenCore.efi"; cp "$ROOT/config.stage1" "$F2/EFI/OC/config.plist"; }
efi2() { "$S" --package "$PA" --efi "$F2" "$@"; }
state2() { efi2 --status | sed -n "s/^$1=//p"; }
PKGPATH_T='\_SB.PC00.PEG1.PEGP'
names "$PKGPATH_T" "$PAML" && sum_ok "$PAML" && len_ok "$PAML" && ok "the package's table names $PKGPATH_T, checksum and length valid" || bad "the package's table"

# the same depth, the card found through ioreg: \_SB.PC00.RP05.PXSX
sed -e 's|PEG1@10000/PEGP@0|RP05@1c0004/PXSX@0|' -e 's|PEG1@10000"|RP05@1c0004"|' -e 's|PEG1@1 |RP05@1C,4 |' -e 's|PEGP@0 |PXSX@0 |' "$ROOT/ioreg" > "$ROOT/ioreg5"
export INTELXE_IOREG_FILE=$ROOT/ioreg5; unset INTELXE_CARD_ACPI_PATH
fresh
[ "$(state2 card_acpi_path)" = '\_SB.PC00.RP05.PXSX' ] && ok "ioreg: the card at RP05/PXSX" || bad "ioreg5: card_acpi_path=$(state2 card_acpi_path)"
[ "$(state2 ssdt_package_names_card)" = adaptable ] && ok "status: the table is adaptable" || bad "status: ssdt_package_names_card=$(state2 ssdt_package_names_card)"
efi2 --plan > "$ROOT/plan2" 2>&1 || bad "--plan (RP05) exited with an error"
has "plan: the table adapted to RP05" "$ROOT/plan2" "copy     EFI/OC/ACPI/SSDT-ARCOFF.aml (the package's table adapted to this card's port: names \\_SB.PC00.RP05.PXSX instead of \\_SB.PC00.PEG1.PEGP)"
has "plan: its ACPI > Add entry" "$ROOT/plan2" "ACPI > Add, item 5 (SSDT-ARCOFF.aml): Enabled false -> true"
hasnt "plan: no note about editing the table" "$ROOT/plan2" "not added"
efi2 --plan > "$ROOT/plan2b" 2>&1; cmp -s "$ROOT/plan2" "$ROOT/plan2b" && ok "the plan is the same every time" || bad "the plan changes between runs"
efi2 --apply --expect "$(hash "$ROOT/plan2")" > "$ROOT/out" 2>&1 || { bad "--apply (RP05) exited with an error"; cat "$ROOT/out"; }
AD=$F2/EFI/OC/ACPI/SSDT-ARCOFF.aml
names '\_SB.PC00.RP05.PXSX' "$AD" && ok "the EFI's table names \\_SB.PC00.RP05.PXSX" || bad "the EFI's table does not name RP05"
names "$PKGPATH_T" "$AD" && bad "the EFI's table still names PEG1" || ok "... and no longer \\_SB.PC00.PEG1.PEGP"
sum_ok "$AD" && len_ok "$AD" && ok "its checksum and length are valid" || bad "its checksum or length"
a=$(hexof "$AD"); p=$(hexof "$PAML")
a=${a//" 52 50 30 35 50 58 53 58"/" 50 45 47 31 50 45 47 50"}   # RP05PXSX -> PEG1PEGP
[ "${#a}" = "${#p}" ] && [ "${a:0:27}${a:30}" = "${p:0:27}${p:30}" ] && [ "${a:27:3}" != "${p:27:3}" ] \
    && ok "it differs from the package's only in those NameSegs and the checksum" || { bad "it differs elsewhere:"; cmp -l "$AD" "$PAML" | head; }
[ "$(cmp -l "$AD" "$PAML" | wc -l | tr -d ' ')" -le 17 ] && ok "($(cmp -l "$AD" "$PAML" | wc -l | tr -d ' ') bytes differ)" || bad "too many bytes differ"
[ "$(state2 ssdt_file)" = same ] && [ "$(state2 ssdt_entry)" = enabled ] && [ "$(state2 plan_changes)" = 0 ] \
    && ok "after --apply: the adapted table counts as the same, nothing left to change" || bad "after --apply (RP05): $(efi2 --status | grep -E '^(ssdt|plan)')"
if [ -n "$IASL" ]; then
    rm -rf "$ROOT/dis"; mkdir "$ROOT/dis"; cp "$AD" "$ROOT/dis/a.aml"
    "$IASL" -d "$ROOT/dis/a.aml" > "$ROOT/dis/log" 2>&1 || bad "iasl -d failed: $(tail -3 "$ROOT/dis/log")"
    has "iasl: External names RP05" "$ROOT/dis/a.dsl" "External (_SB_.PC00.RP05.PXSX, DeviceObj)"
    has "iasl: Scope names RP05" "$ROOT/dis/a.dsl" "Scope (\\_SB.PC00.RP05.PXSX)"
    has "iasl: the devices below are kept" "$ROOT/dis/a.dsl" "Device (GFX0)"
else echo "skip  iasl not found: no disassembly"; fi
efi2 --undo > /dev/null 2>&1; [ ! -e "$AD" ] && ok "--undo removes the adapted table" || bad "--undo left the adapted table"
unset INTELXE_IOREG_FILE

# another depth: the PkgLengths and the length change; the result must be what iasl builds from the .dsl with that path
for cpath in '\_SB.PCI0.GPP8' '\_SB.PCI0.GPP8.UP00.DP40.UP00' '\PEGP'; do
    fresh
    INTELXE_CARD_ACPI_PATH=$cpath efi2 --plan > "$ROOT/plan3" 2>&1
    has "depth $cpath: plan adapts the table" "$ROOT/plan3" "adapted to this card's port: names $cpath instead of"
    INTELXE_CARD_ACPI_PATH=$cpath efi2 --apply --expect "$(hash "$ROOT/plan3")" > "$ROOT/out" 2>&1 || { bad "--apply ($cpath) exited with an error"; cat "$ROOT/out"; }
    names "$cpath" "$AD" && ! names "$PKGPATH_T" "$AD" && sum_ok "$AD" && len_ok "$AD" \
        && ok "depth $cpath: names it, checksum and length valid" || bad "depth $cpath: the table is wrong"
    if [ -n "$IASL" ]; then
        rm -rf "$ROOT/dis"; mkdir "$ROOT/dis"
        sed -e "s/_SB_\\.PC00\\.PEG1\\.PEGP/${cpath//\\/\\\\}/" -e "s/\\\\_SB\\.PC00\\.PEG1\\.PEGP/${cpath//\\/\\\\}/" "$R/../efi/SSDT-ARCOFF.dsl" > "$ROOT/dis/x.dsl"
        "$IASL" -p "$ROOT/dis/x" "$ROOT/dis/x.dsl" > "$ROOT/dis/log" 2>&1 || bad "iasl could not compile the .dsl for $cpath"
        # the same bytes but the checksum (9) and iasl's version (32-35)
        x=$(hexof "$ROOT/dis/x.aml"); a=$(hexof "$AD")
        [ "${x:0:27}${x:30:66}${x:108}" = "${a:0:27}${a:30:66}${a:108}" ] && ok "depth $cpath: the bytes iasl builds from the .dsl" || { bad "depth $cpath: differs from iasl's"; cmp -l "$ROOT/dis/x.aml" "$AD" | head; }
    fi
    INTELXE_CARD_ACPI_PATH=$cpath efi2 --undo > /dev/null 2>&1
done

# three levels: an Arc B570 on an AMD B550 board (issue #1), where only the root port GPP8 has an ACPI name. The table
# then declares the card's upstream port too, Device (BRG0) with its _ADR, in the root port: the bytes iasl builds from
# SSDT-ARCOFF.dsl with that Device added (224 bytes from the 0.1.3 table)
cat > "$ROOT/ioreg-b550" <<'EOF'
+-o Root  <class IORegistryEntry, id 0x100000100, retain 30>
  +-o PCI0@0  <class IOACPIPlatformDevice, id 0x100000180, registered, matched, active, busy 0 (1 ms), retain 40>
  | +-o AppleACPIPCI  <class AppleACPIPCI, id 0x1000001a0, registered, matched, active, busy 0 (1 ms), retain 30>
  |   +-o GPP8@3,1  <class IOPCIDevice, id 0x100000300, registered, matched, active, busy 0 (1 ms), retain 12>
  |   | | {
  |   | |   "acpi-path" = "IOACPIPlane:/_SB/PCI0@0/GPP8@30001"
  |   | |   "vendor-id" = <22100000>
  |   | |   "device-id" = <33140000>
  |   | | }
  |   | +-o IOPP  <class IOPCI2PCIBridge, id 0x100000310, registered, matched, active, busy 0 (1 ms), retain 8>
  |   |   +-o pci-bridge@0  <class IOPCIDevice, id 0x100000400, registered, matched, active, busy 0 (1 ms), retain 12>
  |   |   | | {
  |   |   | |   "vendor-id" = <86800000>
  |   |   | |   "device-id" = <e2e20000>
  |   |   | | }
  |   |   | +-o IOPP  <class IOPCI2PCIBridge, id 0x100000410, registered, matched, active, busy 0 (1 ms), retain 8>
  |   |   |   +-o pci-bridge@1  <class IOPCIDevice, id 0x100000500, registered, matched, active, busy 0 (1 ms), retain 12>
  |   |   |   | | {
  |   |   |   | |   "vendor-id" = <86800000>
  |   |   |   | |   "device-id" = <e3e20000>
  |   |   |   | | }
  |   |   |   | +-o IOPP  <class IOPCI2PCIBridge, id 0x100000510, registered, matched, active, busy 0 (1 ms), retain 8>
  |   |   |   |   +-o display@0  <class IOPCIDevice, id 0x100000600, registered, matched, active, busy 0 (1 ms), retain 12>
  |   |   |   |   | {
  |   |   |   |   |   "device-id" = <0ce20000>
  |   |   |   |   |   "vendor-id" = <86800000>
  |   |   |   |   | }
  |   |   |   |   +-o pci8086,e2f7@0,1  <class IOPCIDevice, id 0x100000700, registered, matched, active, busy 0 (1 ms), retain 9>
  |   +-o GPP9@3,2  <class IOPCIDevice, id 0x100000800, registered, matched, active, busy 0 (1 ms), retain 12>
EOF
# the same machine once that table is loaded: macOS names the port, the downstream port and the GPU after it
awk '
    /\+-o pci-bridge@0 / { print; getline; print; print "  |   |   | |   \"acpi-path\" = \"IOACPIPlane:/_SB/PCI0@0/GPP8@30001/BRG0@0\""; next }
    /\+-o pci-bridge@1 / { print; getline; print; print "  |   |   |   | |   \"acpi-path\" = \"IOACPIPlane:/_SB/PCI0@0/GPP8@30001/BRG0@0/BRG1@10000\""; next }
    /\+-o display@0 / { print; getline; print; print "  |   |   |   |   |   \"acpi-path\" = \"IOACPIPlane:/_SB/PCI0@0/GPP8@30001/BRG0@0/BRG1@10000/GFX0@0\""; next }
    { print }' "$ROOT/ioreg-b550" > "$ROOT/ioreg-b550-loaded"
B3='\_SB.PCI0.GPP8#PCI(0000)'
export INTELXE_IOREG_FILE=$ROOT/ioreg-b550; unset INTELXE_CARD_ACPI_PATH
fresh
[ "$(state2 card_acpi_path)" = "$B3" ] && ok "ioreg (B550): the card's port is $B3" || bad "ioreg (B550): card_acpi_path=$(state2 card_acpi_path)"
[ "$(state2 ssdt_package_names_card)" = adaptable ] && [ "$(state2 ssdt_levels)" = 3 ] && ok "status (B550): adaptable, ssdt_levels=3" \
    || bad "status (B550): $(efi2 --status | grep -E '^ssdt_(package|levels)' | tr '\n' ' ')"
efi2 --plan > "$ROOT/plan4" 2>&1 || bad "--plan (B550) exited with an error"
has "plan (B550): the table adapted, 3 levels" "$ROOT/plan4" "copy     EFI/OC/ACPI/SSDT-ARCOFF.aml (the package's table adapted (3 levels) to this card's port, which has no ACPI name: declares it as BRG0, _ADR 0x00000000, in \\_SB.PCI0.GPP8 instead of naming \\_SB.PC00.PEG1.PEGP)"
hasnt "plan (B550): no note about the table" "$ROOT/plan4" "SSDT-ARCOFF.aml. The"
efi2 --apply --expect "$(hash "$ROOT/plan4")" > "$ROOT/out" 2>&1 || { bad "--apply (B550) exited with an error"; cat "$ROOT/out"; }
B550HEX=$(od -An -v -tx1 "$AD" | tr -d ' \n')   # the table as ioreg's "ACPI Tables" shows it once loaded (below)
CARD=$B3 aml_names_card "$AD" BRG0 && sum_ok "$AD" && len_ok "$AD" && ok "the EFI's table declares BRG0 (_ADR 0) in \\_SB.PCI0.GPP8, checksum and length valid" || bad "the B550 table is wrong"
names '\_SB.PCI0.GPP8' "$PAML" && bad "the package's table names GPP8" || true
CARD=$B3 aml_names_card "$PAML" && bad "the package's two-level table counts as naming $B3" || ok "the package's two-level table does not count as naming $B3"
[ $# = 0 ] && { [ "$(wc -c < "$AD" | tr -d ' ')" = 224 ] && ok "224 bytes, as the table of issue #1" || bad "the B550 table is $(wc -c < "$AD" | tr -d ' ') bytes"; }
[ "$(state2 ssdt_file)" = same ] && [ "$(state2 plan_changes)" = 0 ] && ok "after --apply (B550): the same table, nothing left to change" || bad "after --apply (B550): $(efi2 --status | grep -E '^(ssdt|plan)' | tr '\n' ' ')"
export INTELXE_IOREG_FILE=$ROOT/ioreg-b550-loaded
[ "$(state2 card_acpi_path)" = "$B3" ] && [ "$(state2 ssdt_file)" = same ] && [ "$(state2 plan_changes)" = 0 ] \
    && ok "with the table loaded (the port named BRG0 by it): still $B3, the same table, nothing to change" || bad "with the table loaded: $(efi2 --status | grep -E '^(card|ssdt|plan)' | tr '\n' ' ')"
if [ -n "$IASL" ]; then
    rm -rf "$ROOT/dis"; mkdir "$ROOT/dis"; cp "$AD" "$ROOT/dis/b.aml"
    "$IASL" -d "$ROOT/dis/b.aml" > "$ROOT/dis/log" 2>&1 || bad "iasl -d (B550) failed: $(tail -3 "$ROOT/dis/log")"
    # what it must disassemble to: SSDT-ARCOFF.dsl with GPP8's path and Device (BRG0) { Name (_ADR, Zero) ... } around BRG1
    awk '/External \(_SB_\.PC00\.PEG1\.PEGP/ { sub(/_SB_\.PC00\.PEG1\.PEGP/, "_SB_.PCI0.GPP8") }
         /Scope \(\\_SB\.PC00\.PEG1\.PEGP\)/ { sub(/\\_SB\.PC00\.PEG1\.PEGP/, "\\_SB.PCI0.GPP8"); scope = 1 }
         scope && /Device \(BRG1\)/ { print "            Device (BRG0)"; print "            {"; print "                Name (_ADR, Zero)  // _ADR: Address"; inside = 1 }
         { print }
         inside && /^            }$/ { print "            }"; inside = 0 }' "$R/../efi/SSDT-ARCOFF.dsl" > "$ROOT/dis/x.dsl"
    "$IASL" -p "$ROOT/dis/x" "$ROOT/dis/x.dsl" > "$ROOT/dis/log" 2>&1 || bad "iasl could not compile the B550 .dsl: $(tail -3 "$ROOT/dis/log")"
    x=$(hexof "$ROOT/dis/x.aml"); a=$(hexof "$AD")
    [ "${x:0:27}${x:30:66}${x:108}" = "${a:0:27}${a:30:66}${a:108}" ] && ok "B550: the bytes iasl builds from the .dsl with BRG0 added" || { bad "B550: differs from iasl's"; cmp -l "$ROOT/dis/x.aml" "$AD" | head; }
    sed -n '/^{/,$p' "$ROOT/dis/b.dsl" | tr -s ' ' | grep -E 'External|Scope|Device \(|_ADR' | tr '\n' '|' > "$ROOT/dis/got"
    want='External (_SB_.PCI0.GPP8, DeviceObj)| Scope (\_SB.PCI0.GPP8)| Device (BRG0)| Name (_ADR, Zero) // _ADR: Address| Device (BRG1)| Name (_ADR, 0x00010000) // _ADR: Address| Device (GFX0)| Name (_ADR, Zero) // _ADR: Address|'
    [ "$(sed 's/^ //' "$ROOT/dis/got")" = "$want" ] && ok "iasl -d (B550): Scope (\\_SB.PCI0.GPP8) { BRG0 (_ADR Zero) { BRG1 (_ADR 0x00010000) { GFX0 (_ADR Zero) } } }" \
        || { bad "iasl -d (B550) reads:"; cat "$ROOT/dis/got"; echo; }
fi
efi2 --undo > /dev/null 2>&1
# the table loaded but not in this EFI (another EFI, or one made again): AppleACPIPlatformExpert's "ACPI Tables" has it.
# Only a table that looks like ours counts (OEM table ID ARCOFF, or "#display"): a board's own SSDT that declares BRG0
# in GPP8 means the firmware names the port, two levels.
FWHEX=53534454570000000279414d440000004750505441424c4501000000494e544c08042620a01400155c2f035f53425f50434930475050380600101d5c2f035f53425f50434930475050385b820b42524730085f41445200
tables() { # tables "KEY=HEX,...": the AppleACPIPlatformExpert node with those tables, then the B550 tree with the table loaded
    echo '+-o Root  <class IORegistryEntry, id 0x100000100, retain 30>'
    echo '  +-o AppleACPIPlatformExpert  <class AppleACPIPlatformExpert, id 0x100000110, registered, matched, active, busy 0 (1 ms), retain 40>'
    echo '  | {'
    echo "  |   \"ACPI Tables\" = {\"FACP\"=<46414350>,$1,\"DSDT\"=<4453445400>}"
    echo '  | }'
    sed 1d "$ROOT/ioreg-b550-loaded"
}
tables "\"SSDT-ARCOFF\"=<$B550HEX>" > "$ROOT/ioreg-b550-tables"
tables "\"SSDT-1\"=<$FWHEX>,\"SSDT-GPPTABLE\"=<$FWHEX>" > "$ROOT/ioreg-b550-fw"
cp "$ROOT/ioreg-b550-tables" "$ROOT/ioreg-b550-tables-x"; sed -i '' 's/4152434f46460000/5858585858585858/' "$ROOT/ioreg-b550-tables-x"   # OEM table ID not ARCOFF: "#display" still says ours
fresh
[ "$(state2 card_acpi_path)" = '\_SB.PCI0.GPP8.BRG0' ] && [ -z "$(state2 card_port_declared_by)" ] && ok "a named BRG0 with no table of ours in the EFI or loaded: two levels" || bad "loaded, no table: $(state2 card_acpi_path)"
export INTELXE_IOREG_FILE=$ROOT/ioreg-b550-tables
[ "$(state2 card_acpi_path)" = "$B3" ] && [ "$(state2 card_port_declared_by)" = loaded ] && [ "$(state2 ssdt_levels)" = 3 ] \
    && ok "our table loaded, none in the EFI: still $B3 (card_port_declared_by=loaded)" || bad "loaded table: $(efi2 --status | grep -E '^(card|ssdt_levels)' | tr '\n' ' ')"
efi2 --plan > "$ROOT/plan6" 2>&1
has "... and the plan copies the three-level table" "$ROOT/plan6" "copy     EFI/OC/ACPI/SSDT-ARCOFF.aml (the package's table adapted (3 levels)"
hasnt "... never one that scopes into BRG0" "$ROOT/plan6" "GPP8.BRG0"
[ "$(INTELXE_IOREG_FILE=$ROOT/ioreg-b550-tables-x state2 card_acpi_path)" = "$B3" ] && ok "a loaded table with another OEM table ID but our #display: three levels" || bad "loaded table, other OEM id"
export INTELXE_IOREG_FILE=$ROOT/ioreg-b550-fw
[ "$(state2 card_acpi_path)" = '\_SB.PCI0.GPP8.BRG0' ] && ok "the board's own SSDT declares BRG0 in GPP8: the firmware names the port, two levels" || bad "firmware SSDT: $(state2 card_acpi_path)"
export INTELXE_IOREG_FILE=$ROOT/ioreg-b550-loaded
# a function number, and one more unnamed level: none
INTELXE_CARD_ACPI_PATH='\_SB.PCI0.GPP8#PCI(0102)' efi2 --plan > "$ROOT/plan5" 2>&1
has "_ADR from PCI(0102): 0x00010002" "$ROOT/plan5" "declares it as BRG0, _ADR 0x00010002, in \\_SB.PCI0.GPP8"
sed -e '/GPP8@30001"/d' "$ROOT/ioreg-b550" > "$ROOT/ioreg-b550n"
INTELXE_IOREG_FILE=$ROOT/ioreg-b550n efi2 --plan > "$ROOT/plan5" 2>&1
has "B550 without GPP8's name: more than one level, a note" "$ROOT/plan5" "has no ACPI name on this board, and neither has the PCI bridge above it"

# a virtual machine with the card passed through (issue #15: an Arc Pro B50 in a macOS VM on Proxmox VE, QEMU q35 with
# OVMF). VFIO gives the VM the GPU alone, without the card's switch, behind the VM's own root port; QEMU's DSDT names
# every cold-plugged device below a root port S<devfn> (hw/acpi/pcihp.c build_append_pci_bus_devices): Proxmox's
# hostpci0 sits at 00:1c.0 (ich9-pcie-port-1, devfn 0xe0: SE0), the GPU at its 00.0 (S00). The table then adds GFX0's
# _DSM to the GPU's own Scope, no level of its own.
vmtree() { # vmtree DSDTHEX: the VM's IOService plane, the GPU named S00 by QEMU's DSDT
    echo '+-o Root  <class IORegistryEntry, id 0x100000100, retain 30>'
    echo '  +-o AppleACPIPlatformExpert  <class AppleACPIPlatformExpert, id 0x100000110, registered, matched, active, busy 0 (1 ms), retain 40>'
    echo '  | {'
    echo "  |   \"ACPI Tables\" = {\"FACP\"=<46414350>,\"DSDT\"=<$1>}"
    echo '  | }'
    cat <<'EOF'
  +-o PCI0@0  <class IOACPIPlatformDevice, id 0x100000180, registered, matched, active, busy 0 (1 ms), retain 40>
  | +-o AppleACPIPCI  <class AppleACPIPCI, id 0x1000001a0, registered, matched, active, busy 0 (1 ms), retain 30>
  |   +-o SE0@1C  <class IOPCIDevice, id 0x100000300, registered, matched, active, busy 0 (1 ms), retain 12>
  |   | | {
  |   | |   "acpi-path" = "IOACPIPlane:/_SB/PCI0@0/SE0@1c0000"
  |   | |   "vendor-id" = <361b0000>
  |   | |   "device-id" = <0c000000>
  |   | | }
  |   | +-o IOPP  <class IOPCI2PCIBridge, id 0x100000310, registered, matched, active, busy 0 (1 ms), retain 8>
  |   |   +-o S00@0  <class IOPCIDevice, id 0x100000400, registered, matched, active, busy 0 (1 ms), retain 12>
  |   |   | {
  |   |   |   "device-id" = <12e20000>
  |   |   |   "vendor-id" = <86800000>
  |   |   |   "acpi-path" = "IOACPIPlane:/_SB/PCI0@0/SE0@1c0000/S00@0"
  |   |   | }
  |   |   +-o S01@0,1  <class IOPCIDevice, id 0x100000500, registered, matched, active, busy 0 (1 ms), retain 9>
  |   |     {
  |   |       "device-id" = <f7e20000>
  |   |       "vendor-id" = <86800000>
  |   |       "acpi-path" = "IOACPIPlane:/_SB/PCI0@0/SE0@1c0000/S01@1"
  |   |     }
  |   +-o SE1@1C,1  <class IOPCIDevice, id 0x100000600, registered, matched, active, busy 0 (1 ms), retain 12>
EOF
}
DSDT_NOHP=4453445400                                     # stand-in DSDT bytes without QEMU's PDSM
DSDT_HP=44534454005044534d00                             # ... with "PDSM" (50 44 53 4d) at a byte
DSDT_ODD=4453445400050445340d00                          # "5044534d" only across byte boundaries: not PDSM
vmtree $DSDT_NOHP > "$ROOT/ioreg-vm"
VM0='\_SB.PCI0.SE0.S00#GPU'
export INTELXE_IOREG_FILE=$ROOT/ioreg-vm; unset INTELXE_CARD_ACPI_PATH
fresh
[ "$(state2 card_acpi_path)" = "$VM0" ] && ok "ioreg (VM): the GPU itself, named by QEMU: $VM0" || bad "ioreg (VM): card_acpi_path=$(state2 card_acpi_path)"
[ "$(state2 ssdt_package_names_card)" = adaptable ] && [ "$(state2 ssdt_levels)" = 0 ] && [ "$(state2 vm_acpi_pcihp)" = no ] \
    && ok "status (VM): adaptable, ssdt_levels=0, vm_acpi_pcihp=no" || bad "status (VM): $(efi2 --status | grep -E '^(ssdt_(package|levels)|vm_)' | tr '\n' ' ')"
efi2 --plan > "$ROOT/plan7" 2>&1 || bad "--plan (VM) exited with an error"
has "plan (VM): the table adapted, 0 levels" "$ROOT/plan7" "copy     EFI/OC/ACPI/SSDT-ARCOFF.aml (the package's table adapted (0 levels) to a GPU in a virtual machine, without the card's switch: adds GFX0's _DSM to \\_SB.PCI0.SE0.S00, which the VM's ACPI names, instead of naming \\_SB.PC00.PEG1.PEGP)"
efi2 --apply --expect "$(hash "$ROOT/plan7")" > "$ROOT/out" 2>&1 || { bad "--apply (VM) exited with an error"; cat "$ROOT/out"; }
VMHEX=$(od -An -v -tx1 "$AD" | tr -d ' \n')
CARD=$VM0 aml_names_card "$AD" && sum_ok "$AD" && len_ok "$AD" && ok "the EFI's table adds a _DSM in \\_SB.PCI0.SE0.S00, checksum and length valid" || bad "the VM table is wrong"
CARD=$VM0 aml_names_card "$PAML" && bad "the package's table counts as adding the GPU's _DSM" || ok "the package's table does not count for $VM0"
[ "$(state2 ssdt_file)" = same ] && [ "$(state2 plan_changes)" = 0 ] && ok "after --apply (VM): the same table, nothing left to change" || bad "after --apply (VM): $(efi2 --status | grep -E '^(ssdt|plan)' | tr '\n' ' ')"
if [ -n "$IASL" ]; then
    rm -rf "$ROOT/dis"; mkdir "$ROOT/dis"; cp "$AD" "$ROOT/dis/v.aml"
    "$IASL" -d "$ROOT/dis/v.aml" > "$ROOT/dis/log" 2>&1 || bad "iasl -d (VM) failed: $(tail -3 "$ROOT/dis/log")"
    # SSDT-ARCOFF.dsl with the GPU's path and BRG1 and GFX0 taken out: the Scope holds GFX0's _DSM alone
    dsm_dsl() { awk '/Method \(_DSM/ { m = 1; ind = $0; sub(/M.*/, "", ind) } m { print } m && $0 == ind "}" { exit }' "$R/../efi/SSDT-ARCOFF.dsl"; }
    { echo 'DefinitionBlock ("", "SSDT", 2, "WEX", "ARCOFF", 0x00001000)'; echo '{'
      echo '    External (_SB_.PCI0.SE0_.S00_, DeviceObj)'; echo '    If ((CondRefOf (\_OSI, Local0) && _OSI ("Darwin")))'; echo '    {'
      echo '        Scope (\_SB.PCI0.SE0.S00)'; echo '        {'; dsm_dsl; echo '        }'; echo '    }'; echo '}'; } > "$ROOT/dis/x.dsl"
    "$IASL" -p "$ROOT/dis/x" "$ROOT/dis/x.dsl" > "$ROOT/dis/log" 2>&1 || bad "iasl could not compile the VM .dsl: $(tail -3 "$ROOT/dis/log")"
    x=$(hexof "$ROOT/dis/x.aml"); a=$(hexof "$AD")
    [ "${x:0:27}${x:30:66}${x:108}" = "${a:0:27}${a:30:66}${a:108}" ] && ok "VM: the bytes iasl builds from the .dsl with only the _DSM in the GPU's Scope" || { bad "VM: differs from iasl's"; cmp -l "$ROOT/dis/x.aml" "$AD" | head; }
    sed -n '/^{/,$p' "$ROOT/dis/v.dsl" | tr -s ' ' | grep -E 'External|Scope|Device \(|_ADR|Method' | tr '\n' '|' > "$ROOT/dis/got"
    want='External (_SB_.PCI0.SE0_.S00_, DeviceObj)| Scope (\_SB.PCI0.SE0.S00)| Method (_DSM, 4, NotSerialized) // _DSM: Device-Specific Method|'
    [ "$(sed 's/^ //' "$ROOT/dis/got")" = "$want" ] && ok "iasl -d (VM): Scope (\\_SB.PCI0.SE0.S00) { Method (_DSM) }, no Device" \
        || { bad "iasl -d (VM) reads:"; cat "$ROOT/dis/got"; echo; }
fi
# the table loaded (QEMU's name stays: the table adds no device): still the same
vmtree "$DSDT_NOHP" | sed "s|\"ACPI Tables\" = {|\"ACPI Tables\" = {\"SSDT-ARCOFF\"=<$VMHEX>,|" > "$ROOT/ioreg-vm-loaded"
[ "$(INTELXE_IOREG_FILE=$ROOT/ioreg-vm-loaded state2 card_acpi_path)" = "$VM0" ] && [ "$(INTELXE_IOREG_FILE=$ROOT/ioreg-vm-loaded state2 plan_changes)" = 0 ] \
    && ok "VM, the table loaded: still $VM0, nothing to change" || bad "VM loaded: $(INTELXE_IOREG_FILE=$ROOT/ioreg-vm-loaded efi2 --status | grep -E '^(card|ssdt|plan)' | tr '\n' ' ')"
efi2 --undo > /dev/null 2>&1
# QEMU's ACPI PCI hotplug on (its default for q35 since machine type 6.1; Proxmox VE turns it off only for old Linux
# VMs): S00 has QEMU's _DSM, so no table; a note says how to turn it off
vmtree $DSDT_HP > "$ROOT/ioreg-vm-hp"
export INTELXE_IOREG_FILE=$ROOT/ioreg-vm-hp
fresh
[ "$(state2 vm_acpi_pcihp)" = yes ] && [ "$(state2 ssdt_package_names_card)" = no ] && ok "VM with ACPI PCI hotplug: vm_acpi_pcihp=yes, not adaptable" || bad "VM hotplug: $(efi2 --status | grep -E '^(ssdt_package|vm_)' | tr '\n' ' ')"
efi2 --plan > "$ROOT/plan8" 2>&1
has "VM with ACPI PCI hotplug: a note" "$ROOT/plan8" "Turn ACPI PCI hotplug off for this VM (QEMU: -global ICH9-LPC.acpi-pci-hotplug-with-bridge-support=off"
hasnt "... and no table" "$ROOT/plan8" "EFI/OC/ACPI/SSDT-ARCOFF.aml (the package's table adapted"
vmtree $DSDT_ODD > "$ROOT/ioreg-vm-odd"
[ "$(INTELXE_IOREG_FILE=$ROOT/ioreg-vm-odd state2 vm_acpi_pcihp)" = no ] && ok "PDSM's bytes across a byte boundary do not count" || bad "PDSM at an odd offset counted"
# the GPU without an ACPI name, its root port with one: the table declares the GPU (GFX0, its _ADR), one level
sed '/S00@0"/d; s/+-o S00@0 /+-o display@0 /' "$ROOT/ioreg-vm" > "$ROOT/ioreg-vm1"
VM1='\_SB.PCI0.SE0#GPU(0000)'
export INTELXE_IOREG_FILE=$ROOT/ioreg-vm1
fresh
[ "$(state2 card_acpi_path)" = "$VM1" ] && [ "$(state2 ssdt_levels)" = 1 ] && ok "ioreg (VM, GPU without a name): $VM1, ssdt_levels=1" || bad "ioreg (VM1): $(efi2 --status | grep -E '^(card_acpi|ssdt_levels)' | tr '\n' ' ')"
efi2 --plan > "$ROOT/plan9" 2>&1
has "plan (VM, 1 level)" "$ROOT/plan9" "(the package's table adapted (1 level) to a GPU in a virtual machine, without the card's switch and without an ACPI name: declares it as GFX0, _ADR 0x00000000, in \\_SB.PCI0.SE0 instead of naming \\_SB.PC00.PEG1.PEGP)"
efi2 --apply --expect "$(hash "$ROOT/plan9")" > "$ROOT/out" 2>&1 || { bad "--apply (VM1) exited with an error"; cat "$ROOT/out"; }
VM1HEX=$(od -An -v -tx1 "$AD" | tr -d ' \n')
CARD=$VM1 aml_names_card "$AD" GFX0 && sum_ok "$AD" && len_ok "$AD" && ok "the EFI's table declares GFX0 (_ADR 0) with its _DSM in \\_SB.PCI0.SE0" || bad "the VM1 table is wrong"
CARD=$B3 aml_names_card "$AD" && bad "the one-level table counts as a three-level one" || ok "the one-level table is not a three-level one"
if [ -n "$IASL" ]; then
    rm -rf "$ROOT/dis"; mkdir "$ROOT/dis"
    { echo 'DefinitionBlock ("", "SSDT", 2, "WEX", "ARCOFF", 0x00001000)'; echo '{'
      echo '    External (_SB_.PCI0.SE0_, DeviceObj)'; echo '    If ((CondRefOf (\_OSI, Local0) && _OSI ("Darwin")))'; echo '    {'
      echo '        Scope (\_SB.PCI0.SE0)'; echo '        {'; echo '            Device (GFX0)'; echo '            {'
      echo '                Name (_ADR, Zero)'; dsm_dsl; echo '            }'; echo '        }'; echo '    }'; echo '}'; } > "$ROOT/dis/x.dsl"
    "$IASL" -p "$ROOT/dis/x" "$ROOT/dis/x.dsl" > "$ROOT/dis/log" 2>&1 || bad "iasl could not compile the VM1 .dsl: $(tail -3 "$ROOT/dis/log")"
    x=$(hexof "$ROOT/dis/x.aml"); a=$(hexof "$AD")
    [ "${x:0:27}${x:30:66}${x:108}" = "${a:0:27}${a:30:66}${a:108}" ] && ok "VM1: the bytes iasl builds from Device (GFX0) { _ADR, _DSM } in the root port" || { bad "VM1: differs from iasl's"; cmp -l "$ROOT/dis/x.aml" "$AD" | head; }
fi
# once that table is loaded, macOS names the GPU GFX0: the table stays the one-level one, not a _DSM in GFX0 (twice)
sed 's|+-o display@0 |+-o GFX0@0 |' "$ROOT/ioreg-vm1" | awk '
    /\+-o GFX0@0 / { print; getline; print; print "  |   |   |   \"acpi-path\" = \"IOACPIPlane:/_SB/PCI0@0/SE0@1c0000/GFX0@0\""; next } { print }' > "$ROOT/ioreg-vm1-named"
sed "s|\"ACPI Tables\" = {|\"ACPI Tables\" = {\"SSDT-ARCOFF\"=<$VM1HEX>,|" "$ROOT/ioreg-vm1-named" > "$ROOT/ioreg-vm1-loaded"
[ "$(INTELXE_IOREG_FILE=$ROOT/ioreg-vm1-loaded state2 card_acpi_path)" = "$VM1" ] && [ "$(INTELXE_IOREG_FILE=$ROOT/ioreg-vm1-loaded state2 card_port_declared_by)" = efi ] \
    && [ "$(INTELXE_IOREG_FILE=$ROOT/ioreg-vm1-loaded state2 plan_changes)" = 0 ] \
    && ok "VM1 with the table in the EFI and loaded (GPU named GFX0 by it): still $VM1, nothing to change" || bad "VM1 loaded: $(INTELXE_IOREG_FILE=$ROOT/ioreg-vm1-loaded efi2 --status | grep -E '^(card|ssdt|plan)' | tr '\n' ' ')"
efi2 --undo > /dev/null 2>&1
fresh
[ "$(INTELXE_IOREG_FILE=$ROOT/ioreg-vm1-loaded state2 card_port_declared_by)" = loaded ] && ok "... and with the table loaded but not in this EFI: still one level (loaded)" || bad "VM1 loaded, not in EFI: $(INTELXE_IOREG_FILE=$ROOT/ioreg-vm1-loaded state2 card_acpi_path)"
[ "$(INTELXE_IOREG_FILE=$ROOT/ioreg-vm1-named state2 card_acpi_path)" = '\_SB.PCI0.SE0.GFX0#GPU' ] && ok "a GPU the firmware names GFX0, no table of ours: zero levels" || bad "VM1 named: $(INTELXE_IOREG_FILE=$ROOT/ioreg-vm1-named state2 card_acpi_path)"
# neither the GPU nor its root port named: none
sed '/SE0@1c0000"/d' "$ROOT/ioreg-vm1" > "$ROOT/ioreg-vm2"
INTELXE_IOREG_FILE=$ROOT/ioreg-vm2 efi2 --plan > "$ROOT/plan10" 2>&1
[ "$(INTELXE_IOREG_FILE=$ROOT/ioreg-vm2 state2 card_acpi_path)" = none ] && ok "VM without names: none" || bad "VM2: $(INTELXE_IOREG_FILE=$ROOT/ioreg-vm2 state2 card_acpi_path)"
unset INTELXE_IOREG_FILE
export INTELXE_CARD_ACPI_PATH='\_SB.PC00.PEG1.PEGP'

# the Safari setting (system-volume copy): SecureBootModel to Disabled, apart from stage 2, and back
plutil -replace Misc.Security.SecureBootModel -string Default "$C"; cp "$C" "$ROOT/config.sbm"
expect "SecureBootModel Default" secure_boot_model Default
efi --safari-plan > "$ROOT/fplan" 2>&1 || bad "--safari-plan exited with an error"
has "safari plan: SecureBootModel" "$ROOT/fplan" "SecureBootModel: Default -> Disabled"
efi --settings-plan > "$ROOT/out" 2>&1; hasnt "stage 2 leaves SecureBootModel alone" "$ROOT/out" "SecureBootModel"
efi --safari-apply --expect "$(hash "$ROOT/fplan")" > "$ROOT/out" 2>&1 || { bad "--safari-apply exited with an error"; cat "$ROOT/out"; }
expect "after --safari-apply" secure_boot_model Disabled
efi --safari-plan > "$ROOT/out" 2>&1; hasnt "nothing left for Safari" "$ROOT/out" "SecureBootModel:"
efi --undo > "$ROOT/out" 2>&1 || { bad "--undo of the Safari setting exited with an error"; cat "$ROOT/out"; }
cmp -s "$C" "$ROOT/config.sbm" && ok "--undo of the Safari setting: config.plist back" || bad "--undo of the Safari setting"

# stage 2 and the Safari setting as one change (the setup assistant's first step with Safari chosen): one backup, one undo
cp "$ROOT/config.stage1" "$C"; plutil -replace Misc.Security.SecureBootModel -string Default "$C"; cp "$C" "$ROOT/config.both"
efi --settings-safari-plan > "$ROOT/bplan" 2>&1 || bad "--settings-safari-plan exited with an error"
has "settings+safari plan: SIP" "$ROOT/bplan" "csr-active-config: 0x0 -> 0x803"
has "settings+safari plan: SecureBootModel" "$ROOT/bplan" "SecureBootModel: Default -> Disabled"
efi --settings-safari-apply --expect "$(hash "$ROOT/bplan")" > "$ROOT/out" 2>&1 || { bad "--settings-safari-apply exited with an error"; cat "$ROOT/out"; }
expect "after --settings-safari-apply: settings" settings_changes 0
expect "after --settings-safari-apply: SecureBootModel" secure_boot_model Disabled
efi --undo > "$ROOT/out" 2>&1 || { bad "--undo of settings+Safari exited with an error"; cat "$ROOT/out"; }
cmp -s "$C" "$ROOT/config.both" && ok "--undo of settings+Safari: config.plist back in one step" || bad "--undo of settings+Safari"

# boot logging (opt-in): OpenCore's log to a file, AppleDebug, ApplePanic, the note on the slower boot, and back (undo,
# then the off change)
cp "$ROOT/config.stage1" "$C"; plutil -replace Misc.Debug.Target -integer 0 "$C"; plutil -replace Misc.Debug.ApplePanic -bool false "$C"
cp "$C" "$ROOT/config.blog"
efi --bootlog-plan > "$ROOT/lplan" 2>&1 || bad "--bootlog-plan exited with an error"
has "bootlog plan: Target" "$ROOT/lplan" "Misc > Debug > Target: 0x0 -> 0x41"
has "bootlog plan: ApplePanic" "$ROOT/lplan" "Misc > Debug > ApplePanic: false -> true"
has "bootlog plan: the slower boot" "$ROOT/lplan" "boot logging slows every boot"
efi --bootlog-apply --expect "$(hash "$ROOT/lplan")" > "$ROOT/out" 2>&1 || { bad "--bootlog-apply exited with an error"; cat "$ROOT/out"; }
[ "$(plutil -extract Misc.Debug.Target raw -o - "$C")" = 65 ] && ok "after --bootlog-apply: Target 65" || bad "after --bootlog-apply: Target $(plutil -extract Misc.Debug.Target raw -o - "$C")"
expect "after --bootlog-apply" backup_kind "boot logging"
efi --undo > "$ROOT/out" 2>&1 || { bad "--undo of boot logging exited with an error"; cat "$ROOT/out"; }
cmp -s "$C" "$ROOT/config.blog" && ok "--undo of boot logging: config.plist back" || bad "--undo of boot logging"
# off is its own change: on, then stage 2 (undo would now take back stage 2), then off; stage 2 stays, and undo of the
# off change turns it on again
expect "boot logging before (Target 0, ApplePanic off, the sample's AppleDebug on)" boot_logging partial
efi --bootlog-plan > "$ROOT/lplan" 2>&1; efi --bootlog-apply --expect "$(hash "$ROOT/lplan")" > "$ROOT/out" 2>&1 || { bad "--bootlog-apply exited with an error"; cat "$ROOT/out"; }
expect "after --bootlog-apply" boot_logging on
efi --settings-plan > "$ROOT/splan" 2>&1; efi --settings-apply --expect "$(hash "$ROOT/splan")" > "$ROOT/out" 2>&1 || { bad "--settings-apply after boot logging exited with an error"; cat "$ROOT/out"; }
efi --undo-plan > "$ROOT/uplan" 2>&1; has "after stage 2, undo would take back stage 2, not boot logging" "$ROOT/uplan" "(settings, "
efi --bootlog-off-plan > "$ROOT/oplan" 2>&1 || bad "--bootlog-off-plan exited with an error"
has "bootlog-off plan: Target" "$ROOT/oplan" "Misc > Debug > Target: 0x41 -> 0x1 (no log file"
has "bootlog-off plan: AppleDebug" "$ROOT/oplan" "Misc > Debug > AppleDebug: true -> false"
has "bootlog-off plan: ApplePanic" "$ROOT/oplan" "Misc > Debug > ApplePanic: true -> false"
hasnt "bootlog-off plan: DisplayLevel kept" "$ROOT/oplan" "DisplayLevel"
efi --bootlog-off-apply --expect "$(hash "$ROOT/oplan")" > "$ROOT/out" 2>&1 || { bad "--bootlog-off-apply exited with an error"; cat "$ROOT/out"; }
expect "after --bootlog-off-apply" boot_logging off
expect "after --bootlog-off-apply: stage 2 stays" settings_changes 0
expect "after --bootlog-off-apply" backup_kind "boot logging off"
efi --undo > "$ROOT/out" 2>&1 || { bad "--undo of boot logging off exited with an error"; cat "$ROOT/out"; }
expect "--undo of boot logging off" boot_logging on
cp "$ROOT/config.stage1" "$C"

# HybridPM.kext: by the CPU's model or name, below Lilu.kext, only when Lilu loads
F3=$ROOT/efi3 C3=$F3/EFI/OC/config.plist
fresh3() { rm -rf "$F3"; mkdir -p "$F3/EFI/OC/ACPI" "$F3/EFI/OC/Kexts/Lilu.kext/Contents/MacOS"; : > "$F3/EFI/OC/OpenCore.efi"; cp "$ROOT/config.stage1" "$C3"; }
efi3() { "$S" --package "$P" --efi "$F3" "$@"; }
state3() { efi3 --status | sed -n "s/^$1=//p"; }
expect3() { local got; got=$(state3 "$2"); if [ "$got" = "$3" ]; then ok "$1: $2=$got"; else bad "$1: $2=$got, expected $3"; fi; }
bp() { plutil -extract Kernel.Add.$1.BundlePath raw -o - "$2" 2>/dev/null; }
en() { plutil -extract Kernel.Add.$1.Enabled raw -o - "$2" 2>/dev/null; }
PH=$P/EFI/OC/Kexts/HybridPM.kext
for cpu in 'Intel(R) Core(TM) i9-9900K CPU @ 3.60GHz' '12th Gen Intel(R) Core(TM) i5-12400F' 'Intel(R) Core(TM) Ultra 7 155H' \
           'Intel(R) Core(TM) Ultra 7 255H' 'Intel(R) Core(TM) Ultra 9 275HX'; do
    fresh3
    INTELXE_CPU_BRAND=$cpu efi3 --plan > "$ROOT/plan" 2>&1
    hasnt "not hybrid ($cpu): no HybridPM in the plan" "$ROOT/plan" "HybridPM"
    [ "$(INTELXE_CPU_BRAND=$cpu state3 hybridpm_needed)" = no ] && ok "... and hybridpm_needed=no" || bad "$cpu: hybridpm_needed=$(INTELXE_CPU_BRAND=$cpu state3 hybridpm_needed)"
done
# Core Ultra 200S (Arrow Lake desktop) and 200V (Lunar Lake) by name; by model (INTELXE_CPU_MODEL, as machdep.cpu.model
# gives it without Cpuid1Data) a Lunar Lake or Arrow Lake model whatever the name, and a made-up model changes nothing
for cm in 'Intel(R) Core(TM) Ultra 7 265K|' 'Intel(R) Core(TM) Ultra 5 245KF|' 'Intel(R) Core(TM) Ultra 9 285|' \
          'Intel(R) Core(TM) Ultra 5 228V|' 'Intel(R) Core(TM) Ultra 9 275HX|198' 'Intel(R) Core(TM) Ultra 7 268V|0xBD'; do
    cpu=${cm%|*} m=${cm##*|}
    [ "$(INTELXE_CPU_BRAND=$cpu INTELXE_CPU_MODEL=$m state3 hybridpm_needed)" = yes ] && ok "hybrid ($cpu${m:+, model $m}): hybridpm_needed=yes" ||
        bad "$cpu${m:+ (model $m)}: hybridpm_needed=$(INTELXE_CPU_BRAND=$cpu INTELXE_CPU_MODEL=$m state3 hybridpm_needed), expected yes"
done
for cm in 'Intel(R) Core(TM) Ultra 7 155H|170' '12th Gen Intel(R) Core(TM) i5-12400F|165' 'Intel(R) Core(TM) i9-9900K CPU @ 3.60GHz|0xA5'; do
    cpu=${cm%|*} m=${cm##*|}
    [ "$(INTELXE_CPU_BRAND=$cpu INTELXE_CPU_MODEL=$m state3 hybridpm_needed)" = no ] && ok "not hybrid ($cpu, model $m): hybridpm_needed=no" ||
        bad "$cpu (model $m): hybridpm_needed=$(INTELXE_CPU_BRAND=$cpu INTELXE_CPU_MODEL=$m state3 hybridpm_needed), expected no"
done
export INTELXE_CPU_BRAND='13th Gen Intel(R) Core(TM) i5-13400F'
if [ -f "$PH/Contents/MacOS/HybridPM" ]; then
    # the sample's disabled HybridPM entry (item 8), Lilu.kext as item 0
    fresh3
    expect3 "hybrid CPU" hybridpm_needed yes
    expect3 "hybrid CPU" hybridpm_package yes
    expect3 "hybrid CPU" hybridpm_file absent
    expect3 "hybrid CPU" hybridpm_entry disabled
    expect3 "hybrid CPU" lilu_entry enabled
    expect3 "hybrid CPU" plan_changes 7
    efi3 --plan > "$ROOT/hplan" 2>&1 || bad "--plan (hybrid) exited with an error"
    has "hybrid: plan copies HybridPM.kext" "$ROOT/hplan" "copy     EFI/OC/Kexts/HybridPM.kext (version $(plutil -extract CFBundleVersion raw -o - "$PH/Contents/Info.plist"); this CPU has efficiency cores"
    has "hybrid: plan enables its disabled entry" "$ROOT/hplan" "Kernel > Add, item 8 (HybridPM.kext): Enabled false -> true"
    hasnt "hybrid: no second entry" "$ROOT/hplan" "add HybridPM.kext"
    efi3 --plan > "$ROOT/hplan2" 2>&1; cmp -s "$ROOT/hplan" "$ROOT/hplan2" && ok "hybrid: the plan is the same every time" || bad "hybrid: the plan changes between runs"
    efi3 --apply --expect "$(hash "$ROOT/hplan")" > "$ROOT/out" 2>&1 || { bad "--apply (hybrid) exited with an error"; cat "$ROOT/out"; }
    expect3 "hybrid, after --apply" hybridpm_file same
    expect3 "hybrid, after --apply" hybridpm_entry enabled
    expect3 "hybrid, after --apply" hybridpm_version_efi "$(plutil -extract CFBundleVersion raw -o - "$PH/Contents/Info.plist")"
    expect3 "hybrid, after --apply" plan_changes 0
    cp "$ROOT/config.stage1" "$ROOT/want"
    for k in Kernel.Add.8.Enabled Kernel.Add.15.Enabled ACPI.Add.5.Enabled; do plutil -replace $k -bool true "$ROOT/want"; done
    plutil -replace Misc.Security.ExposeSensitiveData -integer 7 "$ROOT/want"
    [ "$(pp "$C3")" = "$(pp "$ROOT/want")" ] && ok "hybrid: config.plist has those four values changed, the rest the same" || { bad "hybrid: config.plist differs:"; diff <(pp "$ROOT/want") <(pp "$C3") | head -20; }
    efi3 --undo > "$ROOT/out" 2>&1 || { bad "--undo (hybrid) exited with an error"; cat "$ROOT/out"; }
    cmp -s "$C3" "$ROOT/config.stage1" && [ ! -e "$F3/EFI/OC/Kexts/HybridPM.kext" ] && ok "hybrid: --undo puts config.plist back and removes HybridPM.kext" || bad "hybrid: --undo"

    # no HybridPM entry: one is added right below Lilu.kext; the IntelXe entry below it still gets its change
    fresh3; plutil -remove Kernel.Add.8 "$C3"; cp "$C3" "$ROOT/config.nohpm"
    expect3 "no HybridPM entry" hybridpm_entry absent
    efi3 --plan > "$ROOT/hplan" 2>&1
    has "plan adds the entry below Lilu" "$ROOT/hplan" "Kernel > Add: add HybridPM.kext below Lilu.kext, as item 1"
    has "plan still enables IntelXe.kext's entry" "$ROOT/hplan" "Kernel > Add, item 14 (IntelXe.kext): Enabled false -> true"
    efi3 --apply --expect "$(hash "$ROOT/hplan")" > "$ROOT/out" 2>&1 || { bad "--apply (no entry) exited with an error"; cat "$ROOT/out"; }
    [ "$(bp 0 "$C3")" = Lilu.kext ] && [ "$(bp 1 "$C3")" = HybridPM.kext ] && [ "$(en 1 "$C3")" = true ] && [ "$(bp 2 "$C3")" = VirtualSMC.kext ] \
        && ok "HybridPM.kext is item 1, right below Lilu.kext, on" || bad "Kernel > Add: $(bp 0 "$C3"), $(bp 1 "$C3"), $(bp 2 "$C3")"
    [ "$(plutil -extract Kernel.Add.1.ExecutablePath raw -o - "$C3")" = Contents/MacOS/HybridPM ] && [ "$(plutil -extract Kernel.Add.1.PlistPath raw -o - "$C3")" = Contents/Info.plist ] \
        && ok "... with its ExecutablePath and PlistPath" || bad "the new entry's paths"
    [ "$(bp 15 "$C3")" = IntelXe.kext ] && [ "$(en 15 "$C3")" = true ] && [ "$(plutil -extract Kernel.Add raw -o - "$C3")" = 16 ] \
        && ok "IntelXe.kext's entry moved to item 15 and is on; 16 items" || bad "IntelXe.kext's entry: item 15 is $(bp 15 "$C3") ($(en 15 "$C3"))"
    expect3 "after --apply (no entry)" plan_changes 0
    efi3 --undo > /dev/null 2>&1; cmp -s "$C3" "$ROOT/config.nohpm" && ok "--undo takes the new entry back out" || bad "--undo (no entry)"

    # Lilu not loaded: a note, nothing of HybridPM in the plan
    fresh3; plutil -replace Kernel.Add.0.Enabled -bool false "$C3"
    efi3 --plan > "$ROOT/hplan" 2>&1
    has "Lilu off: a note says why" "$ROOT/hplan" "not added: HybridPM.kext. This CPU (13th Gen Intel(R) Core(TM) i5-13400F) has efficiency cores"
    has "... naming Lilu" "$ROOT/hplan" "this EFI does not load Lilu.kext"
    hasnt "Lilu off: HybridPM.kext not copied" "$ROOT/hplan" "EFI/OC/Kexts/HybridPM.kext"
    hasnt "Lilu off: its entry left alone" "$ROOT/hplan" "item 8 (HybridPM.kext)"
    expect3 "Lilu off" lilu_entry disabled
    fresh3; rm -rf "$F3/EFI/OC/Kexts/Lilu.kext"
    efi3 --plan > "$ROOT/hplan" 2>&1; has "no Lilu.kext file: the same note" "$ROOT/hplan" "this EFI does not load Lilu.kext"
    hasnt "... and no HybridPM change" "$ROOT/hplan" "EFI/OC/Kexts/HybridPM.kext"

    # the test machine's earlier build under the same name: replaced, and put back by --undo
    fresh3; mkdir -p "$F3/EFI/OC/Kexts/HybridPM.kext/Contents/MacOS"
    printf 'org.hackintosh build\n' > "$F3/EFI/OC/Kexts/HybridPM.kext/Contents/MacOS/HybridPM"
    plutil -create xml1 "$F3/EFI/OC/Kexts/HybridPM.kext/Contents/Info.plist"
    plutil -insert CFBundleIdentifier -string org.hackintosh.HybridPM "$F3/EFI/OC/Kexts/HybridPM.kext/Contents/Info.plist"
    plutil -insert CFBundleVersion -string 1.0.0 "$F3/EFI/OC/Kexts/HybridPM.kext/Contents/Info.plist"
    plutil -replace Kernel.Add.8.Enabled -bool true "$C3"
    expect3 "an earlier HybridPM build" hybridpm_file different
    expect3 "an earlier HybridPM build" hybridpm_version_efi 1.0.0
    efi3 --plan > "$ROOT/hplan" 2>&1
    has "plan replaces the earlier build" "$ROOT/hplan" "replace  EFI/OC/Kexts/HybridPM.kext (an earlier build, org.hackintosh.HybridPM 1.0.0, by the package's"
    hasnt "its enabled entry stays as it is" "$ROOT/hplan" "item 8 (HybridPM.kext)"
    efi3 --apply --expect "$(hash "$ROOT/hplan")" > "$ROOT/out" 2>&1 || { bad "--apply (earlier build) exited with an error"; cat "$ROOT/out"; }
    expect3 "after replacing the earlier build" hybridpm_file same
    efi3 --undo > /dev/null 2>&1
    grep -q 'org.hackintosh build' "$F3/EFI/OC/Kexts/HybridPM.kext/Contents/MacOS/HybridPM" 2>/dev/null && ok "--undo puts the earlier build back" || bad "--undo did not put the earlier build back"

    # an entry above Lilu's: a note
    fresh3; plutil -insert Kernel.Add.0 -json '{"BundlePath":"HybridPM.kext","Enabled":true,"ExecutablePath":"Contents/MacOS/HybridPM","PlistPath":"Contents/Info.plist"}' "$C3"
    efi3 --plan > "$ROOT/hplan" 2>&1; has "an entry above Lilu's: a note" "$ROOT/hplan" "HybridPM.kext is item 0 of Kernel > Add, above Lilu.kext (item 1)"

    # a damaged HybridPM.kext in the package is refused like IntelXe.kext
    if [ -f "$P/SHA256SUMS" ] && grep -q 'Kexts/HybridPM.kext/' "$P/SHA256SUMS"; then
        fresh3; cp -p "$PH/Contents/MacOS/HybridPM" "$ROOT/hpmexe"; printf 'x' >> "$PH/Contents/MacOS/HybridPM"
        efi3 --apply > "$ROOT/out" 2>&1 && bad "--apply copied a damaged HybridPM.kext" || has "a damaged HybridPM.kext is refused" "$ROOT/out" "differ from its SHA256SUMS"
        cmp -s "$C3" "$ROOT/config.stage1" && ok "... and nothing changed" || bad "the EFI changed"
        cp -p "$ROOT/hpmexe" "$PH/Contents/MacOS/HybridPM"
    fi
fi
# a package without HybridPM.kext (0.1.3 and earlier): a note
PN=$ROOT/pkg-nohpm; ditto "$P/EFI" "$PN/EFI"; rm -rf "$PN/EFI/OC/Kexts/HybridPM.kext"
fresh3; "$S" --package "$PN" --efi "$F3" --plan > "$ROOT/hplan" 2>&1
has "a package without HybridPM.kext: a note" "$ROOT/hplan" "this package has no HybridPM.kext"
hasnt "... and no HybridPM change" "$ROOT/hplan" "EFI/OC/Kexts/HybridPM.kext"
[ "$("$S" --package "$PN" --efi "$F3" --status | sed -n 's/^hybridpm_package=//p')" = no ] && ok "... and hybridpm_package=no" || bad "hybridpm_package for a package without it"
export INTELXE_CPU_BRAND='Intel(R) Core(TM) i9-9900K CPU @ 3.60GHz'

# the shared test vectors of the EFI rules (release/efi-rules-vectors.json), which IntelXe-EFI.ps1 runs too
if out=$(bash "$R/test-efi-vectors.sh" 2>&1); then ok "shared EFI rule vectors: $(tail -1 <<< "$out" | sed 's/^== //')"
else bad "shared EFI rule vectors:"; grep -A12 '^FAIL' <<< "$out" | sed 's/^/        /'; fi

# efi-rules.json's cards and every other copy of the supported-device list = data/platforms.json "supported"
if out=$(python3 "$R/../tools/parity/devices.py" 2>&1); then ok "supported-device lists: $(tail -1 <<< "$out")"
else bad "supported-device lists differ from data/platforms.json:"; grep -v '^ok' <<< "$out"; fi

echo "== $fails failure(s)"
exit $fails
