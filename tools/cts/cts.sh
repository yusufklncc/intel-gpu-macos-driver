#!/bin/sh
# SPDX-License-Identifier: MIT
# Full Vulkan CTS (vk-default mustpass of vulkan-cts-1.4.7.1) on the hackintosh, hang-tolerant and resumable.
# Plain sh + base macOS tools and perl only (no python, no CLT tools: they pop the install dialog on the hackintosh;
# no timeout(1): perl alarm). The same runner drives the video kit (MANIFEST "kind video").
#
#   cts.sh check                 preflight (<= 45 s): kit, deqp-vk + data, loader + ICD, GPU counters, a canary case
#   cts.sh start [--uptime MIN]  start or resume in the background (returns at once; safe to repeat, also after a
#                                reboot); --uptime: the runner first waits until the machine has been up MIN minutes
#   cts.sh status                one screen: progress, ETA, current case, events, GPU counters
#   cts.sh groups [all]          one line per group: state, cases started / list, results, deqp time, events
#   cts.sh stop                  stop after killing the current deqp-vk (its unfinished case is run again on resume)
#   cts.sh run                   the runner itself in the foreground (start uses it)
#
# Layout: deqp-vk and its archive data in $CTS (default: <kit>/cts if it has deqp-vk, else ~/vk-cts): deqp-vk,
# vulkan/ (external/vulkancts/data/vulkan of the CTS tree). This kit next to this script: lists/<group>.txt.gz,
# groups.tsv (run order), limits.tsv (per-group limits), skip.txt, skip.re, slow.re, MANIFEST. Results in $RES
# (default <kit>/results):
#   <group>/s0000.aN.qpa     attempt N of shard s0000 (a new attempt after every crash/timeout restart)
#   <group>/events.txt       TIMEOUT <case> | CRASH rc=<rc> <case> | UNKILLABLE <case> | HEALTH ... | MISSING <n> <shard>
#   <group>/DONE, STOPPED    group finished / given up (STOPPED groups are partial; rm the file to retry them)
#   run.log progress.tsv counters.tsv sessions.tsv   runner log; one line per deqp-vk process; GPU counters per
#                            group/attempt; one line per runner start and end (the run's hours)
# This is the layout tools/parity/cts_import.py reads (copy <results> to the build Mac, then tools/cts/README.md).
#
# Per-case watchdog: the qpa grows at the start and end of every case. No growth for HANG_S s (SLOW_S s when the case
# matches slow.re; limits.tsv sets both per group) = hang, unless deqp-vk is still using the CPU (>= 30% of one core
# over the last 10 s: a shader compile, not a GPU wait) and SLOW_MAX_S is not reached. Then kill -9, TIMEOUT event,
# canary case, next case. A process still there 13 s after kill -9 is UNKILLABLE (ps state + sample), left alone.
# Health: after every deqp-vk process and between groups the GPU counters of debug.intelxe.stats are compared. Bans,
# GuC context resets, page faults: HEALTH event, the run goes on. A GT reset: HEALTH, canary; the run stops when the
# canary fails or the run's GT resets exceed MAX_GT_RESETS. WEDGED, a reset that did not finish ("stopped"), a dead H2G
# channel, unreadable counters, a failing canary, a restarted WindowServer (STOP_ON_WS=1), MAX_UNKILLABLE stuck
# processes or less than MIN_FREE_GB of disk stop the run cleanly: no deqp-vk left, STOPPED file, exit 4;
# 'cts.sh start' resumes later.
# Resume: a shard's remaining cases = its list minus every case an earlier attempt started. After a reboot the case that
# was running is recorded as a crash (REBOOT event; PANIC when a new panic report exists) and not run again.
# java / Geekbench (the user is gaming or benchmarking): deqp-vk is killed and the runner waits, then continues.
set -u
PATH=$PATH:/usr/bin:/bin:/usr/sbin:/sbin
KIT=$(cd "$(dirname "$0")" && pwd)
if [ -z "${CTS:-}" ]; then if [ -x "$KIT/cts/deqp-vk" ]; then CTS=$KIT/cts; else CTS=$HOME/vk-cts; fi; fi
DEQP=${DEQP:-$CTS/deqp-vk}
LIB=${LIB:-/usr/local/lib/libvulkan.1.dylib}
RES=${RES:-$KIT/results}
ST=$RES/.state
HANG_S=${HANG_S:-60}            # per-case: seconds without qpa progress
SLOW_S=${SLOW_S:-300}           # the same for cases matching slow.re
SLOW_MAX_S=${SLOW_MAX_S:-0}     # > the limit: wait up to this long while deqp-vk keeps using the CPU (0: off)
CPU_WIN=${CPU_WIN:-10}          # seconds between the CPU samples of a case without progress (busy: >= 30% of one core)
SHARD=${SHARD:-1000}            # cases per deqp-vk process
SLIM=${SLIM:-1}                 # 1: Pass/NotSupported cases keep only status + duration in the qpa (full run ~1 GB, not ~6)
MAX_GROUP_TIMEOUTS=${MAX_GROUP_TIMEOUTS:-50}
MAX_GROUP_CRASHES=${MAX_GROUP_CRASHES:-1000}
MAX_UNKILLABLE=${MAX_UNKILLABLE:-3}
MAX_GT_RESETS=${MAX_GT_RESETS:-2}   # GT resets the run may see (each followed by a passing canary) before it stops
STOP_ON_WS=${STOP_ON_WS:-1}
MIN_FREE_GB=${MIN_FREE_GB:-5}
CANARY=${CANARY:-dEQP-VK.api.smoke.triangle}
LOG=$RES/run.log
KIND_KIT=$(sed -n 's/^kind //p' "$KIT/MANIFEST" 2>/dev/null)

log() { echo "$(date '+%m-%d %H:%M:%S') $*" >> "$LOG"; }
now() { date +%s; }
# tmo SECONDS CMD...: CMD, killed by SIGALRM after SECONDS (the alarm survives exec); there is no timeout(1) on macOS
tmo() { perl -e 'alarm shift @ARGV; exec @ARGV or exit 127' "$@"; }
boottime() { sysctl -n kern.boottime | sed 's/^{ sec = \([0-9]*\),.*/\1/'; }
uptime_s() { echo $(( $(now) - $(boottime) )); }
panics() { ls /Library/Logs/DiagnosticReports/ 2>/dev/null | grep -c -i 'kernel.*panic'; }
gpurestarts() { ls /Library/Logs/DiagnosticReports/ 2>/dev/null | grep -c 'gpuRestart'; }
fsize() { if [ -f "$1" ]; then wc -c < "$1" | tr -d ' '; else echo 0; fi; }
lastcase() { grep '^#beginTestCaseResult' "$1" 2>/dev/null | tail -1 | awk '{print $2}'; }
lastmarker() { grep -E '^#(begin|end|terminate)TestCaseResult' "$1" 2>/dev/null | tail -1 | awk '{print $1}'; }
nbegun() { nbg=$(grep -c '^#beginTestCaseResult' "$1" 2>/dev/null); echo "${nbg:-0}"; }
cpusecs() { ps -o time= -p "$1" 2>/dev/null | awk '{ n = split($1, a, ":"); s = 0; for (i = 1; i <= n; i++) s = s * 60 + a[i]; printf "%d\n", s }'; }
runner_pid() {
	p=$(cat "$ST/runner.pid" 2>/dev/null) || return 1
	ps -p "$p" -o command= 2>/dev/null | grep -q 'cts.sh run' && echo "$p"
}
stats() { tmo 10 sysctl -n debug.intelxe.stats 2>/dev/null || tmo 10 sysctl -n debug.b580.stats 2>/dev/null; }
video_sysctl() { tmo 5 sysctl -n debug.intelxe.video 2>/dev/null || tmo 5 sysctl -n debug.b580.video 2>/dev/null; }

# GPU health snapshot (debug.intelxe.stats is world-readable; format: kernel/IntelXe/xe_core.cpp, the stats string):
# one line of key=value; "?" when a counter is missing (no driver, or a format change)
counters() {
	stats | awk -v ws="$(pgrep -x WindowServer | head -1)" -v pan="$(panics)" -v gr="$(gpurestarts)" '
	function num(s) { sub(/^[^0-9]*/, "", s); return s + 0 }
	function lastnum(s,   a, n) { n = split(s, a, /[^0-9]+/); while (n > 0 && a[n] == "") n--; return a[n] + 0 }
	{
		if (match($0, /bans [0-9]+ \(watchdog [0-9]+\)/)) { split(substr($0, RSTART, RLENGTH), a, /[ ()]+/); b = a[2]; w = a[4] }
		if (match($0, /GuC context resets [0-9]+/)) c = num(substr($0, RSTART, RLENGTH))
		if (match($0, /GT resets [0-9]+/)) { g = num(substr($0, RSTART, RLENGTH)); rs = ($0 ~ /GT resets [0-9]+ \(stopped\)/) }
		if (match($0, /H2G full [0-9]+, dead [0-9]+/)) hd = lastnum(substr($0, RSTART, RLENGTH))
		if (match($0, /page faults [0-9]+ \(lost [0-9]+\)/)) { split(substr($0, RSTART, RLENGTH), f, /[ ()]+/); pf = f[3]; pl = f[5] }
		if (match($0, /queues: live [0-9]+, freed [0-9]+, leaked [0-9]+/)) l = lastnum(substr($0, RSTART, RLENGTH))
		if (match($0, /\), timeouts [0-9]+, in-ring/)) tt = num(substr($0, RSTART, RLENGTH))
		if ($0 ~ /WEDGED/) wd = 1
	}
	function v(x) { return x == "" ? "?" : x }
	END { printf "bans=%s watchdog=%s ctxresets=%s gtresets=%s resetting=%d h2gdead=%s pagefaults=%s pflost=%s qleaked=%s tlbto=%s wedged=%d panics=%s gpuRestart=%s ws=%s\n",
		v(b), v(w), v(c), v(g), rs + 0, v(hd), v(pf), v(pl), v(l), v(tt), wd + 0, pan, gr, ws }'
}
cval() { echo "$1" | tr ' ' '\n' | sed -n "s/^$2=//p"; }
gpu_part() { echo "$1" | sed 's/ panics=.*//'; }   # the GPU counters only

# health BEFORE AFTER: "ok", "warn <deltas>", "reset <deltas>" (a GT reset) or "wedge <why>"
health() {
	echo "$1|$2" | awk -F'|' '
	function kv(s, h,   a, n, i, p) { n = split(s, a, " "); for (i = 1; i <= n; i++) { p = index(a[i], "="); h[substr(a[i], 1, p - 1)] = substr(a[i], p + 1) } }
	{
		kv($1, A); kv($2, B)
		if (B["wedged"] == 1) { print "wedge WEDGED"; exit }
		if (B["resetting"] == 1) { print "wedge a GT reset did not finish (stopped)"; exit }
		if (B["gtresets"] == "?" || B["ctxresets"] == "?") { print "wedge debug.intelxe.stats unreadable"; exit }
		if (A["h2gdead"] != "?" && B["h2gdead"] != "?" && B["h2gdead"] > A["h2gdead"]) { print "wedge H2G channel dead"; exit }
		d = ""; k = "ok"
		n = split("gtresets ctxresets bans watchdog pagefaults pflost qleaked tlbto", K, " ")
		for (i = 1; i <= n; i++) { x = K[i]; if (A[x] != "?" && B[x] != "?" && B[x] != A[x]) d = d " " x "+" (B[x] - A[x]) }
		if (A["gtresets"] != "?" && B["gtresets"] > A["gtresets"]) k = "reset"; else if (d != "") k = "warn"
		print k d
	}'
}

# a GT reset was seen: the GPU must still run a known-good case, and the run's total stays within MAX_GT_RESETS
on_reset() {   # $1 where $2 counters now
	canary || stop_run "canary $CANARY fails after the GT reset in $1"
	ng=$(( $(cval "$2" gtresets) - $(cval "$(cat "$ST/counters.start")" gtresets) ))
	[ "$ng" -gt "$MAX_GT_RESETS" ] && stop_run "$ng GT resets since the run started (MAX_GT_RESETS=$MAX_GT_RESETS), the last in $1"
	log "GT reset in $1: canary passes, $ng GT reset(s) in this run; going on"
}

# java or Geekbench working = the user is gaming/benchmarking (coordinator rule 2026-10-29: idle Geekbench GUI is fine)
games() {
	pgrep -l java
	pgrep -l geekbench_avx2
	for p in $(pgrep -i geekbench); do
		c=$(ps -o %cpu= -p "$p" 2>/dev/null | tr -d ' '); c=${c%%.*}; [ -z "$c" ] && c=0
		[ "$c" -gt 20 ] && echo "$p geekbench busy ${c}%"
	done
}

# drop a killed attempt's unfinished case so that it runs again (stop, pause, orphan)
trim_qpa() {
	[ -f "$1" ] || return 0
	awk '{ l[NR] = $0 } /^#(end|terminate)TestCaseResult/ { last = NR } /^#beginTestCaseResult/ && !first { first = NR }
		END { if (!first) last = NR; else if (!last) last = first - 1; for (i = 1; i <= last; i++) print l[i] }' "$1" > "$1.tmp" &&
		mv "$1.tmp" "$1"
}

# Pass/NotSupported cases: keep begin, the Result element, TestDuration, end (all cts_import.py reads); others in full
slim_qpa() {
	[ "$SLIM" = 1 ] && [ -f "$1" ] || return 0
	awk '
	function flush(   i, st, inr) {
		st = ""
		for (i = 1; i <= n; i++) if (match(buf[i], /StatusCode="[A-Za-z]+"/)) { st = substr(buf[i], RSTART + 12, RLENGTH - 13); break }
		if (st == "Pass" || st == "NotSupported") {
			print buf[1]; inr = 0
			for (i = 2; i < n; i++) {
				if (buf[i] ~ /<Result StatusCode=/) inr = 1
				if (inr || buf[i] ~ /Name="TestDuration"/) print buf[i]
				if (buf[i] ~ /<\/Result>/) inr = 0
			}
			print buf[n]
		} else for (i = 1; i <= n; i++) print buf[i]
		n = 0; incase = 0
	}
	/^#beginTestCaseResult/ { incase = 1; n = 0 }
	incase { buf[++n] = $0; if ($0 ~ /^#(end|terminate)TestCaseResult/) flush(); next }
	{ print }
	END { for (i = 1; i <= n; i++) print buf[i] }' "$1" > "$1.tmp" && mv "$1.tmp" "$1"
}

status_counts() {   # Pass=12,NotSupported=3,... of one qpa
	grep -o 'StatusCode="[A-Za-z]*"' "$1" 2>/dev/null | sed 's/StatusCode="\(.*\)"/\1/' | sort | uniq -c |
		awk '{ printf "%s%s=%s", sep, $2, $1; sep = "," }'
}

group_secs() {   # deqp-vk seconds a group has used so far (all sessions)
	awk -F'\t' -v g="$1" '$2 == g { s += $9 } END { print s + 0 }' "$RES/progress.tsv" 2>/dev/null || echo 0
}

stop_run() {   # $1 reason: the GPU or machine needs a person
	log "RUN STOPPED: $1 (fix, then 'cts.sh start' resumes)"
	echo "$(date) $1" > "$RES/STOPPED"
	rm -f "$ST/current"   # the attempt was handled; a resume must not run its hung case again
	rm -f "$ST/runner.pid"
	exit 4
}

DEQP_ARGS="--deqp-vk-library-path=$LIB --deqp-archive-dir=$CTS --deqp-log-images=disable --deqp-log-shader-sources=disable
 --deqp-log-decompiled-spirv=disable --deqp-shadercache=disable"
# (the CTS shader cache is off: its index holds 1M entries and 32-bit file offsets, and every process re-reads the
#  whole file; a full run outgrows both)

# kill -9 and check that the process went; sets UNKILL=1 when it did not
kill_hard() {   # $1 pid $2 case $3 events
	UNKILL=0
	kill -9 "$1" 2>/dev/null; sleep 3
	stt=$(ps -o stat= -p "$1" 2>/dev/null | tr -d ' ')
	case "$stt" in ""|Z*) return 0 ;; esac
	sleep 10
	stt=$(ps -o stat=,wchan=,time= -p "$1" 2>/dev/null)
	case "$stt" in ""|Z*) return 0 ;; esac
	UNKILL=1
	log "UNKILLABLE deqp-vk pid $1 ($stt) in $2"
	echo "UNKILLABLE $2 pid=$1 ps=$(echo "$stt" | tr -s ' ' '_')" >> "$3"
	echo "$1" >> "$ST/unkillable.pids"
	( tmo 20 /usr/bin/sample "$1" 3 -file "$RES/.state/sample-$1.txt" > /dev/null 2>&1 & )
}

# one known-good case in a fresh process: is the GPU still usable after a hang/kill/reset?
canary() {
	mkdir -p "$RES/.canary"; cq=$RES/.canary/$(now).qpa
	# shellcheck disable=SC2086
	"$DEQP" --deqp-case="$CANARY" --deqp-log-filename="$cq" $DEQP_ARGS > "$cq.out" 2>&1 < /dev/null &
	cp=$!; t=0
	while kill -0 $cp 2>/dev/null && [ $t -lt 30 ]; do sleep 1; t=$((t+1)); done
	if kill -0 $cp 2>/dev/null; then
		kill_hard $cp "$CANARY" "$RES/.canary/events.txt"; log "CANARY $CANARY hung (unkillable=$UNKILL)"; return 1
	fi
	if grep -q 'StatusCode="Pass"' "$cq"; then log "canary pass ($t s)"; rm -f "$cq" "$cq.out"; return 0; fi
	log "CANARY $CANARY did not pass: $(grep -o 'StatusCode="[A-Za-z]*"' "$cq" | tail -1)"; return 1
}

# one deqp-vk process over a case list; sets KIND: ok | timeout | stop | pause | budget; RC; UNKILL
run_deqp() {   # $1 caselist $2 qpa $3 events
	# shellcheck disable=SC2086
	"$DEQP" --deqp-caselist-file="$1" --deqp-log-filename="$2" $DEQP_ARGS > "$2.out" 2>&1 < /dev/null &
	PID=$!
	echo "$CUR_G $CUR_S $CUR_A $PID $(boottime) $(now)" > "$ST/current"
	last_sz=-1; still=0; tick=0; KIND=ok; RC=0; UNKILL=0; busy=0; cpu_last=-1; ext_logged=
	b_left=-1; [ "$G_BUDGET" -gt 0 ] && b_left=$((G_BUDGET - $(group_secs "$CUR_G")))
	while kill -0 $PID 2>/dev/null; do
		sleep 1; tick=$((tick+1))
		if [ -f "$RES/STOP" ]; then kill -9 $PID 2>/dev/null; KIND=stop; break; fi
		if [ $((tick % 5)) = 0 ] && [ -n "$(games)" ]; then
			kill -9 $PID 2>/dev/null; KIND=pause; break
		fi
		if [ "$b_left" -ge 0 ] && [ $tick -ge "$b_left" ]; then kill -9 $PID 2>/dev/null; KIND=budget; break; fi
		sz=$(fsize "$2")
		if [ "$sz" = "$last_sz" ]; then still=$((still+1)); else still=0; last_sz=$sz; busy=0; cpu_last=-1; ext_logged=; fi
		# while there is no progress: is the process compiling (CPU) or waiting for the GPU? (every CPU_WIN s)
		if [ "$G_SLOWMAX" -gt 0 ] && [ $still -gt 0 ] && [ $((still % CPU_WIN)) = 0 ]; then
			cn=$(cpusecs $PID); cn=${cn:-0}
			if [ "$cpu_last" -ge 0 ] && [ $((cn - cpu_last)) -ge $(( (CPU_WIN * 3 + 9) / 10 )) ]; then busy=1; else busy=0; fi
			cpu_last=$cn
		fi
		if [ $still -ge "$G_HANG" ]; then
			c=$(lastcase "$2"); lm=$(lastmarker "$2"); lim=$G_HANG
			if [ "$lm" = "#beginTestCaseResult" ] && [ -s "$ST/slow.res" ] && echo "$c" | grep -q -E -f "$ST/slow.res"; then
				lim=$G_SLOW
			fi
			[ $still -lt "$lim" ] && continue
			if [ "$lm" = "#beginTestCaseResult" ] && [ "$busy" = 1 ] && [ $still -lt "$G_SLOWMAX" ]; then
				[ -z "$ext_logged" ] && log "EXTEND: $c past ${lim}s without progress, deqp-vk still on the CPU; waiting up to ${G_SLOWMAX}s"
				ext_logged=1; continue
			fi
			if [ "$lm" != "#beginTestCaseResult" ]; then c="(between cases, after ${c:-start})"; fi
			log "TIMEOUT: no progress for ${still}s in $c (cpu busy=$busy) - kill -9"
			echo "TIMEOUT $c" >> "$3"
			kill_hard $PID "$c" "$3"; KIND=timeout
			return
		fi
	done
	if [ $KIND = ok ]; then wait $PID; RC=$?; else sleep 2; fi
}

# remaining cases of a shard: its list minus every case an earlier attempt started (and cases recorded missing)
remaining() {   # $1 group dir $2 shard
	cat "$1/$2".a*.qpa 2>/dev/null | awk '/^#beginTestCaseResult/ { print $2 }' > "$1/$2.started"
	cat "$1/$2.missing" 2>/dev/null >> "$1/$2.started"
	awk 'FILENAME == ARGV[1] { d[$1] = 1; next } !($1 in d)' "$1/$2.started" "$1/shards/$2.txt" > "$1/$2.remaining"
	rm -f "$1/$2.started"
}

group_stop() {   # $1 group $2 why: the group is given up (partial); cts_import.py reads "GROUP g: ... group stopped"
	log "GROUP $1: $2 - group stopped"; touch "$RES/$1/STOPPED"
}

run_shard() {   # $1 group $2 shard
	GD=$RES/$1; EV=$GD/events.txt; CUR_G=$1; CUR_S=$2
	remaining "$GD" "$2"
	nostart=0; att=0
	while [ -s "$GD/$2.remaining" ]; do
		a=0; while [ -e "$GD/$2.a$a.qpa" ]; do a=$((a+1)); done
		CUR_A=$a; qpa=$GD/$2.a$a.qpa; ta=$(now); n0=$(wc -l < "$GD/$2.remaining" | tr -d ' ')
		C0=$(counters)
		run_deqp "$GD/$2.remaining" "$qpa" "$EV"
		lm=$(lastmarker "$qpa"); nb=$(nbegun "$qpa")
		case $KIND in
		stop) trim_qpa "$qpa"; rm -f "$ST/current"; slim_qpa "$qpa"
			echo "$(now)	$1	$2	$a	$n0	$(nbegun "$qpa")	stop	-	$(( $(now) - ta ))	$(status_counts "$qpa")" >> "$RES/progress.tsv"
			log "STOP file: deqp-vk killed in $1/$2.a$a; resume with cts.sh start"
			rm -f "$RES/STOP" "$ST/runner.pid"; exit 3 ;;
		budget) trim_qpa "$qpa"; rm -f "$ST/current"; slim_qpa "$qpa"
			echo "$(now)	$1	$2	$a	$n0	$(nbegun "$qpa")	budget	-	$(( $(now) - ta ))	$(status_counts "$qpa")" >> "$RES/progress.tsv"
			group_stop "$1" "time budget ${G_BUDGET}s used (deqp-vk killed in $2.a$a; its unfinished case is not counted)"; return 1 ;;
		pause) trim_qpa "$qpa"; log "PAUSE: $(games | tr '\n' ' ') - deqp-vk killed in $1/$2.a$a, waiting"
			while [ -n "$(games)" ]; do sleep 30; [ -f "$RES/STOP" ] && break; done
			log "PAUSE over" ;;
		ok)
			if [ "$lm" = "#beginTestCaseResult" ]; then
				c=$(lastcase "$qpa"); echo "CRASH rc=$RC $c" >> "$EV"; log "CRASH rc=$RC in $c"
			elif grep -q 'Test run was ABORTED' "$qpa.out"; then
				# deqp-vk ends the session itself after DEVICE_LOST or a ResourceError (result already written)
				c=$(lastcase "$qpa"); echo "ABORTED $c rc=$RC" >> "$EV"; log "ABORTED by deqp-vk after $c (rc=$RC); restarting"
			elif grep -q '^#endSession' "$qpa" || { [ "$nb" = 0 ] && [ $nostart -ge 1 ]; }; then
				# deqp-vk went through its whole list (or twice started nothing): what is left is unknown to this binary
				[ "$nb" = 0 ] && [ "$RC" != 0 ] && stop_run "deqp-vk starts no case (rc=$RC, see $qpa.out)"
				remaining "$GD" "$2"
				if [ -s "$GD/$2.remaining" ]; then
					nm=$(wc -l < "$GD/$2.remaining" | tr -d ' ')
					cat "$GD/$2.remaining" >> "$GD/$2.missing"
					echo "MISSING $nm $2 rc=$RC" >> "$EV"; log "$1/$2: $nm cases not run by deqp-vk (rc=$RC; see $2.missing)"
				fi
			else
				[ "$nb" = 0 ] && nostart=$((nostart+1))
				log "$1/$2.a$a: deqp-vk rc=$RC between cases (last $(lastcase "$qpa")); restarting"
			fi ;;
		timeout)
			if [ "$UNKILL" = 1 ] && [ "$(wc -l < "$ST/unkillable.pids" | tr -d ' ')" -ge "$MAX_UNKILLABLE" ]; then
				slim_qpa "$qpa"; stop_run "$MAX_UNKILLABLE unkillable deqp-vk processes"
			fi
			canary || { slim_qpa "$qpa"; stop_run "canary $CANARY fails after the timeout in $1/$2.a$a" ;} ;;
		esac
		[ "$nb" -gt 0 ] && nostart=0
		slim_qpa "$qpa"
		if [ -f "$qpa.out" ]; then tail -60 "$qpa.out" > "$qpa.out.t" && mv "$qpa.out.t" "$qpa.out"; fi
		C1=$(counters)
		echo "$(now)	$1	$2	$a	$n0	$nb	$KIND	$RC	$(( $(now) - ta ))	$(status_counts "$qpa")" >> "$RES/progress.tsv"
		echo "$(date '+%m-%d %H:%M:%S')	$1	$2.a$a	attempt	$C1" >> "$RES/counters.tsv"
		if [ "$(gpu_part "$C0")" != "$(gpu_part "$C1")" ]; then
			echo "HEALTH $(lastcase "$qpa") before: $C0 after: $C1" >> "$EV"
			log "HEALTH change in $1/$2.a$a (last case $(lastcase "$qpa")): $C0 -> $C1"
		fi
		h=$(health "$C0" "$C1")
		case $h in
		wedge*) stop_run "GPU: ${h#wedge } after $1/$2.a$a (last case $(lastcase "$qpa"))" ;;
		reset*) rm -f "$ST/current"; on_reset "$1/$2.a$a" "$C1" ;;
		esac
		if [ "$STOP_ON_WS" = 1 ] && [ "$(cval "$C0" ws)" != "$(cval "$C1" ws)" ]; then
			stop_run "WindowServer restarted ($(cval "$C0" ws) -> $(cval "$C1" ws)) during $1/$2.a$a"
		fi
		rm -f "$ST/current"
		nt=$(grep -c '^TIMEOUT' "$EV"); nc=$(grep -c '^CRASH' "$EV")
		if [ "$nt" -ge "$G_MAXTO" ] || [ "$nc" -ge "$G_MAXCR" ]; then
			group_stop "$1" "$nt timeouts, $nc crashes"; return 1
		fi
		att=$((att+1))
		if [ $att -ge 400 ]; then group_stop "$1" "shard $2 restarted 400 times"; return 1; fi
		remaining "$GD" "$2"
	done
	rm -f "$GD/$2.remaining"; touch "$GD/$2.done"
}

# per-group limits from limits.tsv: group hang_s slow_s slow_max_s max_timeouts budget_s stride max_crashes ('-' = default)
group_limits() {   # $1 group: sets G_HANG G_SLOW G_SLOWMAX G_MAXTO G_BUDGET G_STRIDE G_MAXCR
	G_HANG=$HANG_S; G_SLOW=$SLOW_S; G_SLOWMAX=$SLOW_MAX_S; G_MAXTO=$MAX_GROUP_TIMEOUTS; G_BUDGET=0; G_STRIDE=1; G_MAXCR=$MAX_GROUP_CRASHES
	gl=$(grep -v '^#' "$KIT/limits.tsv" 2>/dev/null | awk -F'\t' -v g="$1" '$1 == g { print; exit }')
	[ -n "$gl" ] || return 0
	lcol() { x=$(echo "$gl" | cut -f"$1"); [ -n "$x" ] && [ "$x" != - ] && echo "$x"; }
	G_HANG=$(lcol 2 || echo "$G_HANG"); G_SLOW=$(lcol 3 || echo "$G_SLOW"); G_SLOWMAX=$(lcol 4 || echo "$G_SLOWMAX")
	G_MAXTO=$(lcol 5 || echo "$G_MAXTO"); G_BUDGET=$(lcol 6 || echo 0); G_STRIDE=$(lcol 7 || echo 1); G_MAXCR=$(lcol 8 || echo "$G_MAXCR")
}
limits_text() {
	echo "hang ${G_HANG}s, slow ${G_SLOW}s$([ "$G_SLOWMAX" -gt 0 ] && echo ", on the CPU up to ${G_SLOWMAX}s"), max $G_MAXTO timeouts / $G_MAXCR crashes$([ "$G_BUDGET" -gt 0 ] && echo ", budget ${G_BUDGET}s")$([ "$G_STRIDE" -gt 1 ] && echo ", every ${G_STRIDE}th case")"
}

prepare_group() {   # $1 group: case list minus skips (and only every G_STRIDE-th case), split into shards
	GD=$RES/$1; mkdir -p "$GD/shards"
	gunzip -c "$KIT/lists/$1.txt.gz" > "$GD/cases.all"
	grep -v -e '^#' -e '^$' "$KIT/skip.txt" 2>/dev/null > "$GD/skip.exact"
	awk 'FILENAME == ARGV[1] { s[$1] = 1; next } !($1 in s)' "$GD/skip.exact" "$GD/cases.all" > "$GD/cases.1"
	if grep -q -v -e '^#' -e '^$' "$KIT/skip.re" 2>/dev/null; then
		grep -v -e '^#' -e '^$' "$KIT/skip.re" > "$GD/skip.res"
		grep -v -E -f "$GD/skip.res" "$GD/cases.1" > "$GD/cases.2"; rm -f "$GD/skip.res"
	else mv "$GD/cases.1" "$GD/cases.2"; fi
	awk -v k="$G_STRIDE" 'k <= 1 || NR % k == 1' "$GD/cases.2" > "$GD/cases.txt"
	awk 'FILENAME == ARGV[1] { k[$1] = 1; next } !($1 in k)' "$GD/cases.txt" "$GD/cases.all" > "$GD/skipped.txt"
	awk -v n="$SHARD" -v d="$GD/shards" '{ f = sprintf("%s/s%04d.txt", d, int((NR - 1) / n)); if (f != o) { if (o) close(o); o = f }; print > f }' "$GD/cases.txt"
	ns=$(wc -l < "$GD/skipped.txt" | tr -d ' ')
	[ "$ns" -gt 0 ] && echo "SKIPPED $ns (skip.txt/skip.re$([ "$G_STRIDE" -gt 1 ] && echo ", stride $G_STRIDE"); list in skipped.txt)" >> "$GD/events.txt"
	echo "$(wc -l < "$GD/cases.txt" | tr -d ' ')" > "$GD/ncases"
	rm -f "$GD/cases.all" "$GD/cases.1" "$GD/cases.2" "$GD/skip.exact" "$GD/cases.txt"
	touch "$GD/.prepared"
}

run_group() {
	g=$1; GD=$RES/$g
	[ -f "$GD/DONE" ] || [ -f "$GD/STOPPED" ] && return 0
	group_limits "$g"
	mkdir -p "$GD"; touch "$GD/events.txt"
	[ -f "$GD/.prepared" ] || prepare_group "$g"
	CB=$(counters)
	h=$(health "$CB" "$CB"); case $h in wedge*) stop_run "GPU: ${h#wedge } before group $g" ;; esac
	[ -f "$GD/.before" ] || echo "$CB" > "$GD/.before"   # at the group's first start (kept across resumes)
	t0=$(now); log "GROUP $g begin ($(cat "$GD/ncases") cases, $(ls "$GD/shards" | wc -l | tr -d ' ') shards; $(limits_text))"
	echo "$(date '+%m-%d %H:%M:%S')	$g	-	before	$CB" >> "$RES/counters.tsv"
	for sl in "$GD"/shards/s*.txt; do
		[ -f "$sl" ] || continue
		s=$(basename "$sl" .txt)
		[ -f "$GD/$s.done" ] && continue
		fk=$(df -k "$RES" | awk 'NR == 2 { print $4 }')
		[ "$fk" -lt $((MIN_FREE_GB * 1048576)) ] && stop_run "disk: $((fk / 1048576)) GB free"
		if [ "$G_BUDGET" -gt 0 ] && [ "$(group_secs "$g")" -ge "$G_BUDGET" ]; then group_stop "$g" "time budget ${G_BUDGET}s used"; break; fi
		run_shard "$g" "$s" || break
	done
	CA=$(counters)
	echo "$(date '+%m-%d %H:%M:%S')	$g	-	after	$CA" >> "$RES/counters.tsv"
	sc=$(awk -F'\t' -v g="$g" '$2 == g { n = split($10, a, ","); for (i = 1; i <= n; i++) { split(a[i], b, "="); s[b[1]] += b[2] } }
		END { for (k in s) printf "%s=%d ", k, s[k] }' "$RES/progress.tsv")
	log "GROUP $g end in $(( $(now) - t0 ))s; status: $sc; events: $(cut -d' ' -f1 "$GD/events.txt" | sort | uniq -c | tr -s ' ' | tr '\n' ' ')"
	[ -f "$GD/STOPPED" ] || touch "$GD/DONE"
	rm -rf "$GD/shards"; rm -f "$GD"/s*.done
	# health between groups, over the whole group (since its first start); a GT reset was handled where it happened
	h=$(health "$(cat "$GD/.before")" "$CA")
	case $h in
	ok) ;;
	wedge*) stop_run "GPU: ${h#wedge } after group $g" ;;
	*) echo "HEALTH group ${h#* } before: $(cat "$GD/.before") after: $CA" >> "$GD/events.txt"
		log "HEALTH group $g: ${h#* }" ;;
	esac
}

# what happened to the attempt that was running when the previous runner ended
recover() {
	[ -f "$ST/current" ] || return 0
	read -r pg psh pa ppid pbt pt0 < "$ST/current"
	pq=$RES/$pg/$psh.a$pa.qpa; pev=$RES/$pg/events.txt
	if [ "$pbt" != "$(boottime)" ]; then
		c=$(lastcase "$pq"); lm=$(lastmarker "$pq")
		np=$(find /Library/Logs/DiagnosticReports -iname '*panic*' -newer "$ST/current" 2>/dev/null | head -1)
		if [ "$lm" = "#beginTestCaseResult" ]; then
			echo "REBOOT $c${np:+ panic=$(basename "$np")}" >> "$pev"; echo "CRASH rc=reboot $c" >> "$pev"
			log "RECOVER: machine rebooted during $c ($pg/$psh.a$pa)${np:+; new panic report $np} - recorded as crash"
		else log "RECOVER: machine rebooted between cases of $pg/$psh.a$pa"; fi
		slim_qpa "$pq"
	else
		if kill -0 "$ppid" 2>/dev/null && ps -p "$ppid" -o command= | grep -q deqp-vk; then
			kill_hard "$ppid" "$(lastcase "$pq")" "$pev"
			log "RECOVER: orphan deqp-vk $ppid of $pg/$psh.a$pa killed (unkillable=$UNKILL)"
		fi
		trim_qpa "$pq"; slim_qpa "$pq"; log "RECOVER: $pg/$psh.a$pa trimmed; its unfinished case runs again"
	fi
	rm -f "$ST/current"
}

# the video kit: decode clips are opened relative to the working directory (= $CTS) and the AV1 encoder
# (vulkan-video-samples) dlopen()s "libvulkan.so.1", a name that exists only on Linux: a link in $CTS to $LIB
video_setup() {
	[ "$KIND_KIT" = video ] || return 0
	ln -sfn "$LIB" "$CTS/libvulkan.so.1" 2>/dev/null
}

cmd_run() {
	mkdir -p "$ST"
	if p=$(runner_pid) && [ "$p" != $$ ]; then echo "runner already running (pid $p)"; exit 1; fi
	echo $$ > "$ST/runner.pid"
	rm -f "$RES/STOP" "$RES/STOPPED" "$RES/DONE"
	touch "$ST/unkillable.pids"
	grep -v -e '^#' -e '^$' "$KIT/slow.re" > "$ST/slow.res" 2>/dev/null
	[ -x "$DEQP" ] || { log "no deqp-vk at $DEQP"; rm -f "$ST/runner.pid"; exit 2; }
	[ -f "$LIB" ] || { log "no Vulkan loader at $LIB"; rm -f "$ST/runner.pid"; exit 2; }
	w=${WAIT_UPTIME_S:-0}
	if [ "$(uptime_s)" -lt "$w" ]; then
		log "WAIT: up $(( $(uptime_s) / 60 )) min; the run starts at $(( w / 60 )) min of uptime"
		while [ "$(uptime_s)" -lt "$w" ]; do
			sleep 10; [ -f "$RES/STOP" ] && { log "STOP during the wait"; rm -f "$RES/STOP" "$ST/runner.pid"; exit 3; }
		done
	fi
	cd "$CTS" || { log "cannot cd to $CTS"; rm -f "$ST/runner.pid"; exit 2; }
	video_setup
	recover
	if pgrep -x deqp-vk > /dev/null; then
		log "deqp-vk already running (pids $(pgrep -x deqp-vk | tr '\n' ' ')): not starting next to it"; rm -f "$ST/runner.pid"; exit 2
	fi
	echo "start	$(now)	$(boottime)" >> "$RES/sessions.tsv"
	trap 'echo "end	$(now)" >> "$RES/sessions.tsv"' EXIT
	want=$(sed -n 's/^deqp_vk_sha256 //p' "$KIT/MANIFEST"); have=$(openssl dgst -sha256 "$DEQP" 2>/dev/null | sed 's/.*= //')
	[ "$want" = "$have" ] || log "WARNING: deqp-vk sha256 $have differs from the one the lists were made for ($want)"
	log "START $(tr '\n' ' ' < "$KIT/MANIFEST")"
	log "START hang=${HANG_S}s slow=${SLOW_S}s shard=$SHARD video=$(video_sysctl) boot=$(boottime) up=$(( $(uptime_s) / 60 ))min $(uname -r) $(sw_vers -productVersion 2>/dev/null)"
	log "START Mesa: ${VK_DRIVER_FILES:-installed, the default ICD of the loader}; loader $LIB; cwd $(pwd)"
	C=$(counters); [ -f "$ST/counters.start" ] || echo "$C" > "$ST/counters.start"
	log "START counters: $C"
	log "START kexts: $(tmo 20 kmutil showloaded --list-only 2>/dev/null | grep -i -E 'intelxe|nmx' | awk '{print $6, $7}' | tr '\n' ' ')"
	if [ -n "$(games)" ]; then log "java/Geekbench running: waiting"; while [ -n "$(games)" ]; do sleep 30; done; fi
	while IFS='	' read -r _ g _ _; do
		[ -n "$g" ] || continue
		run_group "$g"
	done < "$KIT/groups.tsv"
	log "ALL DONE; counters: $(counters)"
	touch "$RES/DONE"; rm -f "$ST/runner.pid"
}

cmd_start() {
	w=0
	case "${1:-}" in --uptime) w=$(( ${2:?minutes} * 60 )) ;; "") ;; *) echo "start [--uptime MIN]"; exit 1 ;; esac
	mkdir -p "$ST"
	if p=$(runner_pid); then echo "already running (pid $p)"; cmd_status; exit 0; fi
	WAIT_UPTIME_S=$w nohup /bin/sh "$KIT/cts.sh" run >> "$RES/nohup.out" 2>&1 < /dev/null &
	rp=$!
	nohup /usr/bin/caffeinate -i -w $rp > /dev/null 2>&1 < /dev/null &   # no idle sleep while the runner lives
	sleep 2; echo "started (pid $rp); log $LOG"; tail -3 "$LOG" 2>/dev/null
}

cmd_stop() {
	if p=$(runner_pid); then touch "$RES/STOP"; echo "STOP requested (runner $p ends within ~2 s)"; else echo "not running"; fi
}

cmd_status() {
	[ -f "$LOG" ] || { echo "no run yet ($RES)"; return; }
	if p=$(runner_pid); then st="RUNNING pid $p"; elif [ -f "$RES/DONE" ]; then st=DONE
	elif [ -f "$RES/STOPPED" ]; then st="STOPPED: $(cat "$RES/STOPPED")"; else st="not running (resume: cts.sh start)"; fi
	echo "state: $st"
	total=$(awk -F'\t' '{ s += $3 } END { print s }' "$KIT/groups.tsv")
	ng=$(wc -l < "$KIT/groups.tsv" | tr -d ' ')
	gd=$(ls -d "$RES"/g*/DONE 2>/dev/null | wc -l | tr -d ' '); gs=$(ls -d "$RES"/g*/STOPPED 2>/dev/null | wc -l | tr -d ' ')
	awk -F'\t' -v total="$total" -v ng="$ng" -v gd="$gd" -v gs="$gs" '
		{ done += $6; secs += $9; n = split($10, a, ","); for (i = 1; i <= n; i++) { split(a[i], b, "="); s[b[1]] += b[2] } k[$7]++ }
		END {
			rate = secs ? done / secs : 0
			printf "groups: %d done, %d stopped, of %d; cases started %d of %d (%.1f%%) in %.1f h of deqp time\n",
				gd, gs, ng, done, total, total ? 100 * done / total : 0, secs / 3600
			if (rate) printf "rate %.0f cases/s -> ETA %.1f h at this rate (the slow last group runs at its own pace)\n", rate, (total - done) / rate / 3600
			printf "status:"; for (x in s) printf " %s=%d", x, s[x]; printf "\n"
			printf "processes:"; for (x in k) printf " %s=%d", x, k[x]; printf "\n"
		}' "$RES/progress.tsv" 2>/dev/null
	printf "events:"; cat "$RES"/g*/events.txt 2>/dev/null | awk '{ c[$1]++ } END { for (x in c) printf " %s=%d", x, c[x] }'; echo
	if [ -f "$ST/current" ]; then
		read -r cg cs ca cpid cbt ct0 < "$ST/current"; cq=$RES/$cg/$cs.a$ca.qpa
		echo "now: $cg/$cs.a$ca pid $cpid, $(nbegun "$cq") cases in $(( $(now) - ct0 ))s; case: $(lastcase "$cq") ($(lastmarker "$cq"))"
	fi
	echo "counters at start: $(cat "$ST/counters.start" 2>/dev/null)"
	echo "counters now:      $(counters)"
	echo "disk: $(du -sh "$RES" 2>/dev/null | cut -f1) used, $(df -h "$RES" | awk 'NR == 2 { print $4 }') free"
	echo "-- run.log (last 6)"; tail -6 "$LOG"
}

# one line per group: order, group, state, cases started / list, results, deqp seconds, events
cmd_groups() {
	all=${1:-}
	[ -d "$RES" ] || { echo "no run yet ($RES)"; return; }
	mkdir -p "$ST"
	cur=$(cut -d' ' -f1 "$ST/current" 2>/dev/null)
	for d in "$RES"/g*; do
		[ -d "$d" ] || continue
		g=$(basename "$d"); s=pending
		[ -f "$d/.prepared" ] && s=started; [ -f "$d/DONE" ] && s=done; [ -f "$d/STOPPED" ] && s=STOPPED; [ "$g" = "$cur" ] && s=RUNNING
		ev=$(cut -d' ' -f1 "$d/events.txt" 2>/dev/null | grep -v -e SKIPPED -e '^$' | sort | uniq -c | awk '{ printf "%s%s=%s", sep, $2, $1; sep = "," }')
		printf '%s\t%s\t%s\t%s\n' "$g" "$s" "$(cat "$d/ncases" 2>/dev/null || echo -)" "${ev:--}"
	done > "$ST/groups.state"
	touch "$RES/progress.tsv"
	awk -F'\t' -v all="$all" '
		FILENAME == ARGV[1] { o[++ng] = $2; tot[$2] = $3; next }
		FILENAME == ARGV[2] { st[$1] = $2; nc[$1] = $3; ev[$1] = $4; next }
		{ n0[$2] += $6; t[$2] += $9; m = split($10, a, ","); for (i = 1; i <= m; i++) { split(a[i], b, "="); r[$2, b[1]] += b[2]; key[b[1]] = 1 } }
		END {
			printf "%-4s %-50s %-8s %9s / %-9s %7s  %s\n", "#", "group", "state", "started", "list", "deqp s", "results; events"
			for (j = 1; j <= ng; j++) {
				g = o[j]; s = (g in st) ? st[g] : "pending"
				if (s == "done") nd++; else if (s == "STOPPED") ns++; else if (s == "pending") np++
				if (s == "pending" && all != "all") continue
				line = ""; for (x in key) if (r[g, x]) line = line x "=" r[g, x] " "
				printf "%-4d %-50s %-8s %9d / %-9s %7d  %s%s\n", j - 1, substr(g, 1, 50), s, n0[g], (g in nc && nc[g] != "-") ? nc[g] : tot[g], t[g], line, (g in ev && ev[g] != "-") ? "; " ev[g] : ""
			}
			printf "%d groups: %d done, %d stopped, %d not started\n", ng, nd, ns, np
		}' "$KIT/groups.tsv" "$ST/groups.state" "$RES/progress.tsv"
}

# preflight: everything the run needs, before it is started (exit 2 on a problem)
cmd_check() {
	bad=0
	ok() { echo "ok   $*"; }
	no() { echo "FAIL $*"; bad=$((bad+1)); }
	echo "kit $KIT (${KIND_KIT:-full}); CTS $CTS; results $RES"
	nl=0; ml=0
	while IFS='	' read -r _ g _ _; do
		[ -n "$g" ] || continue; nl=$((nl+1)); [ -f "$KIT/lists/$g.txt.gz" ] || { ml=$((ml+1)); echo "     no lists/$g.txt.gz"; }
	done < "$KIT/groups.tsv"
	[ $ml = 0 ] && ok "$nl groups, $(awk -F'\t' '{ s += $3 } END { print s }' "$KIT/groups.tsv") cases, every list present" || no "$ml of $nl group lists missing"
	if [ -f "$KIT/SHA256SUMS" ]; then
		nb=0; nn=0
		while read -r sum f; do
			nn=$((nn+1)); [ "$(openssl dgst -sha256 "$KIT/$f" 2>/dev/null | sed 's/.*= //')" = "$sum" ] || { nb=$((nb+1)); echo "     differs/missing: $f"; }
		done < "$KIT/SHA256SUMS"
		[ $nb = 0 ] && ok "$nn kit files match SHA256SUMS" || no "$nb of $nn kit files differ from SHA256SUMS (copy the kit again)"
	fi
	if [ -x "$DEQP" ]; then
		want=$(sed -n 's/^deqp_vk_sha256 //p' "$KIT/MANIFEST"); have=$(openssl dgst -sha256 "$DEQP" 2>/dev/null | sed 's/.*= //')
		if [ "$want" = "$have" ]; then ok "deqp-vk $DEQP (sha256 as in MANIFEST)"
		else echo "WARN deqp-vk sha256 $have, MANIFEST $want (the lists were made for that one; unknown cases end up MISSING)"; fi
	else no "no deqp-vk at $DEQP (set CTS=<dir with deqp-vk and vulkan/>)"; fi
	if [ "$KIND_KIT" = video ]; then
		[ -d "$CTS/vulkan/video" ] && ok "video clips: $(ls "$CTS/vulkan/video" | wc -l | tr -d ' ') entries in $CTS/vulkan/video" || no "no $CTS/vulkan/video (the clips)"
	else
		[ -d "$CTS/vulkan/amber" ] && ok "archive data $CTS/vulkan ($(ls "$CTS/vulkan" | tr '\n' ' '))" ||
			no "no CTS archive data in $CTS/vulkan (external/vulkancts/data/vulkan of the CTS tree: amber/ ...)"
	fi
	[ -f "$LIB" ] && ok "loader $LIB -> $(readlink "$LIB" 2>/dev/null || echo file)" || no "no Vulkan loader at $LIB (install zink-gl, or set LIB)"
	icd=${VK_DRIVER_FILES:-/usr/local/share/vulkan/icd.d/intel_icd.x86_64.json}
	if [ -f "$icd" ]; then
		ilib=$(sed -n 's/.*"library_path"[^"]*"\([^"]*\)".*/\1/p' "$icd" | head -1)
		case $ilib in /*) ;; *) ilib=$(dirname "$icd")/$ilib ;; esac
		[ -f "$ilib" ] && ok "ICD $icd -> $ilib${VK_DRIVER_FILES:+ (VK_DRIVER_FILES: not the installed Mesa)}" || no "ICD $icd names $ilib, which is missing"
	else no "no ICD manifest $icd"; fi
	C=$(counters); h=$(health "$C" "$C")
	case $h in wedge*) no "GPU: ${h#wedge } ($C)" ;; *) ok "GPU counters: $C" ;; esac
	if [ "$KIND_KIT" = video ]; then
		v=$(video_sysctl); [ "$v" = 1 ] && ok "debug.intelxe.video=1" || no "debug.intelxe.video=${v:-?}: sudo sysctl debug.intelxe.video=1"
	fi
	if p=$(runner_pid); then echo "note runner running (pid $p): no canary"
	else
		pgrep -x deqp-vk > /dev/null && no "deqp-vk already running (pids $(pgrep -x deqp-vk | tr '\n' ' '))"
		for p in $(pgrep -f 'cts.sh run'); do no "another CTS runner is running (pid $p: $(ps -o command= -p "$p"))"; done
	fi
	fg=$(df -g "$KIT" | awk 'NR == 2 { print $4 }'); [ "${fg:-0}" -ge $((MIN_FREE_GB + 3)) ] && ok "disk: $fg GB free" || no "disk: ${fg:-?} GB free (need $((MIN_FREE_GB + 3)))"
	echo "     up $(( $(uptime_s) / 60 )) min; java/Geekbench busy: $(games | tr '\n' ' ' | sed 's/^$/no/')"
	if [ $bad = 0 ] && ! runner_pid > /dev/null; then
		mkdir -p "$RES"; q=$RES/check-$(date +%m%d-%H%M%S).qpa
		case=$CANARY; [ "$KIND_KIT" = video ] && case=dEQP-VK.info.device_extensions
		# shellcheck disable=SC2086
		( cd "$CTS" && video_setup; tmo 40 "$DEQP" --deqp-case="$case" --deqp-log-filename="$q" $DEQP_ARGS > "$q.out" 2>&1 < /dev/null )
		dev=$(sed -n 's/^#sessionInfo deviceName //p' "$q" 2>/dev/null | head -1)
		if [ "$KIND_KIT" = video ]; then
			ext=$(grep -o 'VK_KHR_video_[a-z0-9_]*' "$q" 2>/dev/null | sort -u | tr '\n' ' ')
			case " $ext " in *" VK_KHR_video_queue "*) ok "device ${dev:-?}; video extensions: $ext" ;;
				*) no "device ${dev:-?} offers no VK_KHR_video_queue (media GT not up?); see $q" ;; esac
		else
			grep -q 'StatusCode="Pass"' "$q" 2>/dev/null && ok "canary $case passes on ${dev:-?}" ||
				no "canary $case: $(grep -o 'StatusCode="[A-Za-z]*"' "$q" 2>/dev/null | tail -1) (see $q.out)"
		fi
		[ $bad = 0 ] && rm -f "$q" "$q.out"
	fi
	[ $bad = 0 ] && { echo "check: ready"; return 0; }
	echo "check: $bad problem(s)"; exit 2
}

case "${1:-}" in
	start) shift; cmd_start "$@" ;;
	run) cmd_run ;;
	stop) cmd_stop ;;
	status) cmd_status ;;
	groups) cmd_groups "${2:-}" ;;
	check) cmd_check ;;
	*) sed -n '7,13p' "$0"; exit 1 ;;
esac
