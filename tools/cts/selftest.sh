#!/bin/bash
# SPDX-License-Identifier: MIT
# (build Mac) cts.sh against a fake deqp-vk and a fake debug.intelxe.stats: shards, crash, hang (timeout + canary), a
# case the binary does not know (MISSING), the CPU-busy extension of a slow case, stride, a time budget, a GT reset
# (canary, the run goes on; MAX_GT_RESETS=0 stops it), WEDGED (clean stop, resume), STOP + resume, cts.sh groups and
# check, then tools/parity/cts_import.py on the results. ~2 min. Prints PASS/FAIL per check; exit 1 on a failure.
#
#   T=<empty or new dir> tools/cts/selftest.sh      (default: a new mktemp -d folder, kept for a look afterwards)
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
T=${T:-$(mktemp -d)}
mkdir -p "$T"; [ -z "$(ls -A "$T")" ] || { echo "T=$T is not empty"; exit 2; }
F=$T/fake; K=$T/kit; C=$T/cts; mkdir -p "$F/bin" "$K/lists" "$C/vulkan/amber"
fails=0
pass() { echo "PASS $*"; }
fail() { echo "FAIL $*"; fails=$((fails+1)); }
check() { if [ "$2" = "$3" ]; then pass "$1"; else fail "$1: got '$2', want '$3'"; fi; }

# ---- the fakes ------------------------------------------------------------------------------------------------------
cat > "$C/deqp-vk" <<'EOF'
#!/usr/bin/perl
# fake deqp-vk: the qpa markers cts.sh reads; behaviour per case from $FAKE/rules (regex TAB action)
use strict; my ($list, $one, $qpa);
for (@ARGV) { $list = $1 if /^--deqp-caselist-file=(.*)/; $one = $1 if /^--deqp-case=(.*)/; $qpa = $1 if /^--deqp-log-filename=(.*)/ }
my @cases = $one ? ($one) : do { open my $f, '<', $list or die; map { chomp; $_ } grep { /\S/ } <$f> };
my @rules; if (open my $r, '<', "$ENV{FAKE}/rules") { while (<$r>) { chomp; my ($re, $a) = split /\t/; push @rules, [$re, $a] if $re } }
open my $q, '>>', $qpa or die; select $q; $| = 1;
print "#sessionInfo deviceName Fake B580\n#beginSession\n";
sub bump { my $n = shift; my $v = 0; if (open my $f, '<', "$ENV{FAKE}/$n") { $v = <$f> } open my $f, '>', "$ENV{FAKE}/$n"; print $f $v + 1 }
for my $c (@cases) {
	my $a = 'pass'; for (@rules) { if ($c =~ $_->[0]) { $a = $_->[1]; last } }
	next if $a eq 'missing';
	print "#beginTestCaseResult $c\n";
	if ($a eq 'crash') { exit 139 }
	if ($a eq 'hang') { sleep 100000 }
	if ($a =~ /^busy:(\d+)/) { my $t = time + $1; while (time < $t) { } }
	if ($a =~ /^idle:(\d+)/) { sleep $1 }
	bump('gtresets') if $a eq 'gtreset';
	if ($a eq 'wedge') { open my $w, '>', "$ENV{FAKE}/wedged"; close $w }
	my $st = { fail => 'Fail', ns => 'NotSupported', qw => 'QualityWarning' }->{$a} || 'Pass';
	print "<TestCaseResult CasePath=\"$c\"><Number Name=\"TestDuration\" Unit=\"us\">10</Number><Result StatusCode=\"$st\">x</Result></TestCaseResult>\n#endTestCaseResult\n";
}
print "#endSession\n";
EOF
cat > "$F/bin/sysctl" <<'EOF'
#!/bin/sh
case "$*" in
*debug.intelxe.stats*)
	g=$(cat "$FAKE/gtresets" 2>/dev/null || echo 0); w=; [ -f "$FAKE/wedged" ] && w="; WEDGED"
	echo "jobs: direct 0, via worker 5021, now waiting 0 in 0 queues; worker runs 5000; bans $g (watchdog 0); same-queue in-fences skipped 0"
	echo "TDR: checks 51, re-enabled 0, never started 0; GuC context resets $g; GT resets $g (queues banned 0, replayed 0); H2G full 0, dead 0; page faults 0 (lost 0)$w"
	echo "queues: live 14, freed 220, leaked 0; GGTT: system mappings 12, display ranges 3/64 (48 MB)"
	echo "TLB invalidations 812 (ranged 700, done 812/0), timeouts 0, in-ring 33; deferred frees 10, pending 0, held by jobs 0; PT pages 300, splits 0, detached 0, leaked 7; userptr read-only 0" ;;
*debug.intelxe.video*) echo 1 ;;
*) exec /usr/sbin/sysctl "$@" ;;
esac
EOF
cat > "$F/bin/pgrep" <<'EOF'
#!/bin/sh
case "$*" in *java*|*geekbench*) exit 1 ;; esac
exec /usr/bin/pgrep "$@"
EOF
chmod 755 "$C/deqp-vk" "$F/bin/sysctl" "$F/bin/pgrep"
touch "$F/lib.dylib"; printf '{ "ICD": { "library_path": "%s" } }\n' "$F/lib.dylib" > "$F/icd.json"

# ---- the kit --------------------------------------------------------------------------------------------------------
mk() {   # group cases...
	g=$1; shift; printf 'dEQP-VK.%s\n' "$@" | gzip -c > "$K/lists/$g.txt.gz"
	printf '%s\t%s\t%s\t-\n' "$(wc -l < "$K/groups.tsv" 2>/dev/null | tr -d ' ' || echo 0)" "$g" $# >> "$K/groups.tsv"
}
: > "$K/groups.tsv"
mk g000_basic a.1 a.2 a.3 a.4 a.5 a.6 a.7
mk g001_hang b.1 b.2 b.3 b.4
mk g002_slow c.1 c.2 c.3
mk g003_stride d.1 d.2 d.3 d.4 d.5 d.6
mk g004_budget e.1 e.2 e.3
mk g005_reset f.1 f.2
mk g006_wedge h.1 h.2 h.3
printf 'a\\.2$\tfail\na\\.3$\tns\na\\.5$\tcrash\na\\.6$\tqw\nb\\.2$\thang\nb\\.4$\tmissing\nc\\.1$\tbusy:9\nc\\.2$\thang\ne\\.[12]$\tbusy:3\nf\\.1$\tgtreset\nh\\.2$\twedge\n' > "$F/rules"
printf 'g002_slow\t4\t4\t20\t-\t-\t-\t-\ng003_stride\t-\t-\t-\t-\t-\t2\t-\ng004_budget\t-\t-\t-\t-\t4\t-\t-\n' > "$K/limits.tsv"
printf 'cts_commit test\ncts_tag test\ndeqp_vk_sha256 %s\ngroups 7\ncases 28\n' "$(shasum -a 256 "$C/deqp-vk" | cut -c1-64)" > "$K/MANIFEST"
: > "$K/slow.re"; : > "$K/skip.txt"; : > "$K/skip.re"
install -m 755 "$HERE/cts.sh" "$K/cts.sh"

export FAKE=$F PATH="$F/bin:$PATH" CTS=$C LIB=$F/lib.dylib VK_DRIVER_FILES=$F/icd.json HANG_S=3 SLOW_S=3 SHARD=3 \
	MIN_FREE_GB=1 STOP_ON_WS=0 CPU_WIN=2
R=$K/results
waitfor() {   # seconds pattern-in-run.log | DONE | NOTRUNNING
	for _ in $(seq 1 "$1"); do
		case $2 in
		NOTRUNNING) [ -f "$R/.state/runner.pid" ] || return 0 ;;
		*) grep -q -E "$2" "$R/run.log" 2>/dev/null && return 0 ;;
		esac
		sleep 1
	done
	return 1
}

# ---- the run ----------------------------------------------------------------------------------------------------------
out=$("$K/cts.sh" check 2>&1); echo "$out" | grep -q 'check: ready' && pass "check: ready" || { fail "check"; echo "$out"; }
"$K/cts.sh" start > /dev/null
waitfor 60 'EXTEND: dEQP-VK.c.1' && pass "slow case extended while on the CPU" || fail "no EXTEND for c.1"
"$K/cts.sh" stop > /dev/null
waitfor 20 NOTRUNNING && pass "STOP: runner ended" || fail "STOP: runner still running"
grep -q 'STOP file: deqp-vk killed in g002_slow' "$R/run.log" && pass "STOP logged" || fail "STOP not logged"
"$K/cts.sh" start > /dev/null
waitfor 120 'RUN STOPPED' && pass "run stopped" || fail "run did not stop"
check "stop reason: WEDGED" "$(grep -c 'RUN STOPPED: GPU: WEDGED after g006_wedge' "$R/run.log")" 1
[ -f "$R/STOPPED" ] && pass "STOPPED file" || fail "no STOPPED file"
waitfor 10 NOTRUNNING || fail "runner still running after the stop"
rm -f "$F/wedged"
"$K/cts.sh" start > /dev/null
waitfor 60 'ALL DONE' && pass "resumed to ALL DONE" || fail "no ALL DONE"
waitfor 10 NOTRUNNING

# ---- what ran -----------------------------------------------------------------------------------------------------------
begun=$(cat "$R"/g*/*.qpa | grep '^#beginTestCaseResult' | awk '{ print $2 }' | sort)
check "no case started twice" "$(echo "$begun" | uniq -d | wc -l | tr -d ' ')" 0
check "cases started" "$(echo "$begun" | sed 's/dEQP-VK.//' | tr '\n' ' ')" "a.1 a.2 a.3 a.4 a.5 a.6 a.7 b.1 b.2 b.3 c.1 c.2 c.3 d.1 d.3 d.5 e.1 f.1 f.2 h.1 h.2 h.3 "
check "c.1 ran twice (STOP trimmed it), passed once" "$(grep -h -A1 'beginTestCaseResult dEQP-VK.c.1$' "$R"/g002_slow/*.qpa | grep -c 'StatusCode="Pass"')" 1
check "timeouts" "$(cat "$R"/g*/events.txt | grep '^TIMEOUT' | awk '{ print $2 }' | tr '\n' ' ')" "dEQP-VK.b.2 dEQP-VK.c.2 "
check "crash" "$(grep -h '^CRASH' "$R"/g000_basic/events.txt | awk '{ print $3 }')" "dEQP-VK.a.5"
check "missing" "$(grep -h '^MISSING' "$R"/g001_hang/events.txt | awk '{ print $2 }')" 1
check "stride skipped" "$(grep -c . "$R/g003_stride/skipped.txt")" 3
check "budget stopped the group" "$(grep -c 'GROUP g004_budget: time budget 4s used' "$R/run.log")" 1
[ -f "$R/g004_budget/STOPPED" ] && pass "g004 STOPPED" || fail "g004 not STOPPED"
grep -q 'GT reset in g005_reset/s0000.a0: canary passes, 1 GT reset' "$R/run.log" && pass "GT reset: canary, going on" || fail "GT reset handling"
grep -q '^HEALTH group gtresets+1 ctxresets+1 bans+1' "$R/g005_reset/events.txt" && pass "HEALTH between groups" || fail "no group HEALTH line in g005"
check "sessions" "$(cut -f1 "$R/sessions.tsv" | tr '\n' ' ')" "start end start end start end "
g=$("$K/cts.sh" groups); echo "$g" | grep -q '7 groups: 6 done, 1 stopped, 0 not started' && pass "groups summary" || { fail "groups"; echo "$g"; }
echo "$g" | grep -E '^2 +g002_slow +done +3 / 3' > /dev/null && pass "groups line" || { fail "groups line"; echo "$g"; }

# ---- import --------------------------------------------------------------------------------------------------------------
mkdir -p "$T/data"
python3 "$ROOT/tools/parity/cts_import.py" --results "$R" --run-id selftest --stack fake --full --out-dir "$T/data" > "$T/import.txt" ||
	fail "cts_import.py"
python3 - "$T/data/runs.json" <<'EOF' && pass "import: statuses, partial, full, wall_hours, date" || fail "import"
import json, sys
r = json.load(open(sys.argv[1]))[-1]
want = {'Pass': 16, 'Fail': 1, 'NotSupported': 1, 'QualityWarning': 1, 'Crash': 1, 'Timeout': 2}
assert r['cases'] == 22, r['cases']   # e.2 was killed by the budget (trimmed), e.3 never started
assert r['status'] == want, r['status']
assert r['partial_groups'] == ['g004_budget'], r['partial_groups']
assert r['full'] is True and r['wall_hours'] > 0 and len(r['date']) >= 16, r
EOF

# ---- MAX_GT_RESETS=0: the first GT reset stops the run ---------------------------------------------------------------------
K2=$T/kit2; mkdir -p "$K2/lists"; cp "$K"/{cts.sh,MANIFEST,slow.re,skip.txt,skip.re} "$K2/"
cp "$K/lists/g005_reset.txt.gz" "$K2/lists/"; grep g005 "$K/groups.tsv" > "$K2/groups.tsv"; rm -f "$F/gtresets"
MAX_GT_RESETS=0 "$K2/cts.sh" start > /dev/null; R=$K2/results
waitfor 30 'RUN STOPPED' && pass "MAX_GT_RESETS=0 stops" || fail "MAX_GT_RESETS=0 did not stop"
grep -q 'RUN STOPPED: 1 GT resets since the run started (MAX_GT_RESETS=0)' "$R/run.log" && pass "reason logged" || fail "reason"

echo "selftest: $fails failure(s); files in $T"
[ $fails = 0 ]
