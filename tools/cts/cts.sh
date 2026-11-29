#!/bin/sh
# Full Vulkan CTS (vk-default mustpass, 196 groups, 3,215,124 cases) on the hackintosh, hang-tolerant and resumable.
# Plain sh + base macOS tools only (no python, no CLT tools: they pop the install dialog on the hackintosh).
#
#   ~/b580/cts-full/cts.sh start     start or resume in the background (returns at once; safe to repeat, also after a reboot)
#   ~/b580/cts-full/cts.sh status    one screen: progress, ETA, current case, events, reset counters
#   ~/b580/cts-full/cts.sh stop      stop after killing the current deqp-vk (its unfinished case is run again on resume)
#   ~/b580/cts-full/cts.sh run       the runner itself in the foreground (start uses it)
#
# Layout: deqp-vk and its data in $CTS (default ~/vk-cts: deqp-vk, vulkan/); this kit next to this script
# (lists/<group>.txt.gz, groups.tsv, skip.txt, skip.re, slow.re); results in $RES (default <kit>/results):
#   <group>/s0000.aN.qpa     attempt N of shard s0000 (a new attempt after every crash/timeout restart)
#   <group>/events.txt       TIMEOUT <case> | CRASH rc=<rc> <case> | UNKILLABLE <case> | HEALTH ... | MISSING <n> <shard>
#   <group>/DONE, STOPPED    group finished / given up (STOPPED groups are partial; rm the file to retry them)
#   run.log progress.tsv counters.tsv   runner log; one line per deqp-vk process; GPU counters per group/attempt
# This is the layout tools/parity/cts_import.py reads (copy <results> to the build Mac, then
#   python3 tools/parity/cts_import.py --results <dir> --run-id <id> --date ... --stack ...).
#
# Per-case watchdog: the qpa grows at the start and end of every case. No growth for HANG_S s (SLOW_S s when the case
# matches slow.re) = hang: kill -9, TIMEOUT event, canary case, then the next case. A process that is still there 13 s
# after kill -9 is recorded UNKILLABLE (ps state + sample) and left alone; the run goes on while the canary passes.
# Stops the whole run (STOPPED file, exit 4) only when the GPU is no longer usable: canary fails, WEDGED in
# debug.b580.stats, WindowServer restarted (STOP_ON_WS=1), MAX_UNKILLABLE stuck processes, disk below MIN_FREE_GB.
# Resume: a shard's remaining cases = its list minus every case an earlier attempt started. After a reboot the case that
# was running is recorded as a crash (REBOOT event; PANIC when a new panic report exists) and not run again.
# java / Geekbench (the user is gaming or benchmarking): deqp-vk is killed and the runner waits, then continues.
set -u
PATH=$PATH:/usr/bin:/bin:/usr/sbin:/sbin
KIT=$(cd "$(dirname "$0")" && pwd)
CTS=${CTS:-$HOME/vk-cts}
DEQP=${DEQP:-$CTS/deqp-vk}
LIB=${LIB:-/usr/local/lib/libvulkan.1.dylib}
RES=${RES:-$KIT/results}
ST=$RES/.state
HANG_S=${HANG_S:-60}            # per-case: seconds without qpa progress
SLOW_S=${SLOW_S:-300}           # the same for cases matching slow.re
SHARD=${SHARD:-1000}            # cases per deqp-vk process
SLIM=${SLIM:-1}                 # 1: Pass/NotSupported cases keep only status + duration in the qpa (full run ~1 GB, not ~6)
MAX_GROUP_TIMEOUTS=${MAX_GROUP_TIMEOUTS:-50}
MAX_GROUP_CRASHES=${MAX_GROUP_CRASHES:-1000}
MAX_UNKILLABLE=${MAX_UNKILLABLE:-3}
STOP_ON_WS=${STOP_ON_WS:-1}
MIN_FREE_GB=${MIN_FREE_GB:-5}
CANARY=${CANARY:-dEQP-VK.api.smoke.triangle}
LOG=$RES/run.log

log() { echo "$(date '+%m-%d %H:%M:%S') $*" >> "$LOG"; }
now() { date +%s; }
boottime() { sysctl -n kern.boottime | sed 's/^{ sec = \([0-9]*\),.*/\1/'; }
panics() { ls /Library/Logs/DiagnosticReports/ 2>/dev/null | grep -c -i 'kernel.*panic'; }
gpurestarts() { ls /Library/Logs/DiagnosticReports/ 2>/dev/null | grep -c 'gpuRestart'; }
fsize() { if [ -f "$1" ]; then wc -c < "$1" | tr -d ' '; else echo 0; fi; }
lastcase() { grep '^#beginTestCaseResult' "$1" 2>/dev/null | tail -1 | awk '{print $2}'; }
lastmarker() { grep -E '^#(begin|end|terminate)TestCaseResult' "$1" 2>/dev/null | tail -1 | awk '{print $1}'; }
nbegun() { nbg=$(grep -c '^#beginTestCaseResult' "$1" 2>/dev/null); echo "${nbg:-0}"; }
runner_pid() {
	p=$(cat "$ST/runner.pid" 2>/dev/null) || return 1
	ps -p "$p" -o command= 2>/dev/null | grep -q 'cts.sh run' && echo "$p"
}

# GPU health snapshot (debug.b580.stats is world-readable): one line of key=value
counters() {
	sysctl -n debug.b580.stats 2>/dev/null | awk -v ws="$(pgrep -x WindowServer | head -1)" -v pan="$(panics)" \
		-v gr="$(gpurestarts)" '
	function num(s) { sub(/^[^0-9]*/, "", s); return s + 0 }
	{
		if (match($0, /bans [0-9]+ \(watchdog [0-9]+\)/)) { split(substr($0, RSTART, RLENGTH), a, /[ ()]+/); b = a[2]; w = a[4] }
		if (match($0, /GuC context resets [0-9]+/)) c = num(substr($0, RSTART, RLENGTH))
		if (match($0, /GT resets [0-9]+/)) g = num(substr($0, RSTART, RLENGTH))
		if (match($0, /page faults [0-9]+ \(lost [0-9]+\)/)) { split(substr($0, RSTART, RLENGTH), f, /[ ()]+/); pf = f[3]; pl = f[5] }
		if (match($0, /leaked [0-9]+/)) l = num(substr($0, RSTART, RLENGTH))
		if ($0 ~ /WEDGED/) wd = 1
	}
	function v(x) { return x == "" ? "?" : x }
	END { printf "bans=%s watchdog=%s ctxresets=%s gtresets=%s pagefaults=%s pflost=%s qleaked=%s wedged=%d panics=%s gpuRestart=%s ws=%s\n",
		v(b), v(w), v(c), v(g), v(pf), v(pl), v(l), wd + 0, pan, gr, ws }'
}
cval() { echo "$1" | tr ' ' '\n' | sed -n "s/^$2=//p"; }
gpu_part() { echo "$1" | sed 's/ panics=.*//'; }   # the GPU counters only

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

status_counts() {   # Pass=12 NotSupported=3 ... of one qpa
	grep -o 'StatusCode="[A-Za-z]*"' "$1" 2>/dev/null | sed 's/StatusCode="\(.*\)"/\1/' | sort | uniq -c |
		awk '{ printf "%s%s=%s", sep, $2, $1; sep = "," }'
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
	( /usr/bin/sample "$1" 3 -file "$RES/.state/sample-$1.txt" > /dev/null 2>&1 & )
}

# one known-good case in a fresh process: is the GPU still usable after a hang/kill?
canary() {
	mkdir -p "$RES/.canary"; cq=$RES/.canary/$(now).qpa
	# shellcheck disable=SC2086
	"$DEQP" --deqp-case="$CANARY" --deqp-log-filename="$cq" $DEQP_ARGS > "$cq.out" 2>&1 &
	cp=$!; t=0
	while kill -0 $cp 2>/dev/null && [ $t -lt 30 ]; do sleep 1; t=$((t+1)); done
	if kill -0 $cp 2>/dev/null; then
		kill_hard $cp "$CANARY" "$RES/.canary/events.txt"; log "CANARY $CANARY hung (unkillable=$UNKILL)"; return 1
	fi
	if grep -q 'StatusCode="Pass"' "$cq"; then log "canary pass ($t s)"; rm -f "$cq" "$cq.out"; return 0; fi
	log "CANARY $CANARY did not pass: $(grep -o 'StatusCode="[A-Za-z]*"' "$cq" | tail -1)"; return 1
}

# one deqp-vk process over a case list; sets KIND: ok | timeout | stop | pause; RC; UNKILL
run_deqp() {   # $1 caselist $2 qpa $3 events
	# shellcheck disable=SC2086
	"$DEQP" --deqp-caselist-file="$1" --deqp-log-filename="$2" $DEQP_ARGS > "$2.out" 2>&1 &
	PID=$!
	echo "$CUR_G $CUR_S $CUR_A $PID $(boottime) $(now)" > "$ST/current"
	last_sz=-1; still=0; tick=0; KIND=ok; RC=0; UNKILL=0
	while kill -0 $PID 2>/dev/null; do
		sleep 1; tick=$((tick+1))
		if [ -f "$RES/STOP" ]; then kill -9 $PID 2>/dev/null; KIND=stop; break; fi
		if [ $((tick % 5)) = 0 ] && [ -n "$(games)" ]; then
			kill -9 $PID 2>/dev/null; KIND=pause; break
		fi
		sz=$(fsize "$2")
		if [ "$sz" = "$last_sz" ]; then still=$((still+1)); else still=0; last_sz=$sz; fi
		if [ $still -ge "$HANG_S" ]; then
			c=$(lastcase "$2"); lm=$(lastmarker "$2")
			if [ "$lm" = "#beginTestCaseResult" ] && [ $still -lt "$SLOW_S" ] && [ -s "$ST/slow.res" ] &&
				echo "$c" | grep -q -E -f "$ST/slow.res"; then continue; fi
			if [ "$lm" != "#beginTestCaseResult" ]; then c="(between cases, after ${c:-start})"; fi
			log "TIMEOUT: no progress for ${still}s in $c - kill -9"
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
		[ "$(cval "$C1" wedged)" = 1 ] && stop_run "debug.b580.stats says WEDGED after $1/$2.a$a"
		if [ "$STOP_ON_WS" = 1 ] && [ "$(cval "$C0" ws)" != "$(cval "$C1" ws)" ]; then
			stop_run "WindowServer restarted ($(cval "$C0" ws) -> $(cval "$C1" ws)) during $1/$2.a$a"
		fi
		rm -f "$ST/current"
		nt=$(grep -c '^TIMEOUT' "$EV"); nc=$(grep -c '^CRASH' "$EV")
		if [ "$nt" -ge "$MAX_GROUP_TIMEOUTS" ] || [ "$nc" -ge "$MAX_GROUP_CRASHES" ]; then
			log "GROUP $1: $nt timeouts, $nc crashes - group stopped"; touch "$GD/STOPPED"; return 1
		fi
		att=$((att+1))
		if [ $att -ge 400 ]; then log "GROUP $1: shard $2 restarted 400 times - group stopped"; touch "$GD/STOPPED"; return 1; fi
		remaining "$GD" "$2"
	done
	rm -f "$GD/$2.remaining"; touch "$GD/$2.done"
}

prepare_group() {   # $1 group: case list minus skips, split into shards
	GD=$RES/$1; mkdir -p "$GD/shards"
	gunzip -c "$KIT/lists/$1.txt.gz" > "$GD/cases.all"
	grep -v -e '^#' -e '^$' "$KIT/skip.txt" 2>/dev/null > "$GD/skip.exact"
	awk 'FILENAME == ARGV[1] { s[$1] = 1; next } !($1 in s)' "$GD/skip.exact" "$GD/cases.all" > "$GD/cases.1"
	if grep -q -v -e '^#' -e '^$' "$KIT/skip.re" 2>/dev/null; then
		grep -v -e '^#' -e '^$' "$KIT/skip.re" > "$GD/skip.res"
		grep -v -E -f "$GD/skip.res" "$GD/cases.1" > "$GD/cases.txt"; rm -f "$GD/skip.res"
	else mv "$GD/cases.1" "$GD/cases.txt"; fi
	awk 'FILENAME == ARGV[1] { k[$1] = 1; next } !($1 in k)' "$GD/cases.txt" "$GD/cases.all" > "$GD/skipped.txt"
	awk -v n="$SHARD" -v d="$GD/shards" '{ f = sprintf("%s/s%04d.txt", d, int((NR - 1) / n)); if (f != o) { if (o) close(o); o = f }; print > f }' "$GD/cases.txt"
	ns=$(wc -l < "$GD/skipped.txt" | tr -d ' ')
	[ "$ns" -gt 0 ] && echo "SKIPPED $ns (skip.txt/skip.re; list in skipped.txt)" >> "$GD/events.txt"
	echo "$(wc -l < "$GD/cases.txt" | tr -d ' ')" > "$GD/ncases"
	rm -f "$GD/cases.all" "$GD/cases.1" "$GD/skip.exact" "$GD/cases.txt"
	touch "$GD/.prepared"
}

run_group() {
	g=$1; GD=$RES/$g
	[ -f "$GD/DONE" ] || [ -f "$GD/STOPPED" ] && return 0
	mkdir -p "$GD"; touch "$GD/events.txt"
	[ -f "$GD/.prepared" ] || prepare_group "$g"
	t0=$(now); log "GROUP $g begin ($(cat "$GD/ncases") cases, $(ls "$GD/shards" | wc -l | tr -d ' ') shards)"
	echo "$(date '+%m-%d %H:%M:%S')	$g	-	before	$(counters)" >> "$RES/counters.tsv"
	for sl in "$GD"/shards/s*.txt; do
		[ -f "$sl" ] || continue
		s=$(basename "$sl" .txt)
		[ -f "$GD/$s.done" ] && continue
		fk=$(df -k "$RES" | awk 'NR == 2 { print $4 }')
		[ "$fk" -lt $((MIN_FREE_GB * 1048576)) ] && stop_run "disk: $((fk / 1048576)) GB free"
		run_shard "$g" "$s" || break
	done
	echo "$(date '+%m-%d %H:%M:%S')	$g	-	after	$(counters)" >> "$RES/counters.tsv"
	sc=$(awk -F'\t' -v g="$g" '$2 == g { n = split($10, a, ","); for (i = 1; i <= n; i++) { split(a[i], b, "="); s[b[1]] += b[2] } }
		END { for (k in s) printf "%s=%d ", k, s[k] }' "$RES/progress.tsv")
	log "GROUP $g end in $(( $(now) - t0 ))s; status: $sc; events: $(cut -d' ' -f1 "$GD/events.txt" | sort | uniq -c | tr -s ' ' | tr '\n' ' ')"
	[ -f "$GD/STOPPED" ] || touch "$GD/DONE"
	rm -rf "$GD/shards"; rm -f "$GD"/s*.done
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

cmd_run() {
	mkdir -p "$ST"
	if p=$(runner_pid) && [ "$p" != $$ ]; then echo "runner already running (pid $p)"; exit 1; fi
	echo $$ > "$ST/runner.pid"
	rm -f "$RES/STOP" "$RES/STOPPED" "$RES/DONE"
	touch "$ST/unkillable.pids"
	grep -v -e '^#' -e '^$' "$KIT/slow.re" > "$ST/slow.res" 2>/dev/null
	[ -x "$DEQP" ] || { log "no deqp-vk at $DEQP"; exit 2; }
	[ -f "$LIB" ] || { log "no Vulkan loader at $LIB"; exit 2; }
	recover
	if pgrep -x deqp-vk > /dev/null; then
		log "deqp-vk already running (pids $(pgrep -x deqp-vk | tr '\n' ' ')): not starting next to it"; rm -f "$ST/runner.pid"; exit 2
	fi
	want=$(sed -n 's/^deqp_vk_sha256 //p' "$KIT/MANIFEST"); have=$(openssl dgst -sha256 "$DEQP" 2>/dev/null | sed 's/.*= //')
	[ "$want" = "$have" ] || log "WARNING: deqp-vk sha256 $have differs from the one the lists were made for ($want)"
	log "START $(cat "$KIT/MANIFEST" | tr '\n' ' ')"
	log "START hang=${HANG_S}s slow=${SLOW_S}s shard=$SHARD video=$(sysctl -n debug.b580.video 2>/dev/null) boot=$(boottime) $(uname -r)"
	log "START counters: $(counters)"
	log "START kexts: $(kmutil showloaded --list-only 2>/dev/null | grep -i -E 'b580|nmx' | awk '{print $6, $7}' | tr '\n' ' ')"
	if [ -n "$(games)" ]; then log "java/Geekbench running: waiting"; while [ -n "$(games)" ]; do sleep 30; done; fi
	while IFS='	' read -r _ g _ _; do
		[ -n "$g" ] || continue
		run_group "$g"
	done < "$KIT/groups.tsv"
	log "ALL DONE; counters: $(counters)"
	touch "$RES/DONE"; rm -f "$ST/runner.pid"
}

cmd_start() {
	mkdir -p "$ST"
	if p=$(runner_pid); then echo "already running (pid $p)"; cmd_status; exit 0; fi
	nohup /bin/sh "$KIT/cts.sh" run >> "$RES/nohup.out" 2>&1 < /dev/null &
	sleep 2; echo "started (pid $(cat "$ST/runner.pid" 2>/dev/null)); log $LOG"; tail -3 "$LOG"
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
			if (rate) printf "rate %.0f cases/s -> ETA %.1f h\n", rate, (total - done) / rate / 3600
			printf "status:"; for (x in s) printf " %s=%d", x, s[x]; printf "\n"
			printf "processes:"; for (x in k) printf " %s=%d", x, k[x]; printf "\n"
		}' "$RES/progress.tsv" 2>/dev/null
	printf "events:"; cat "$RES"/g*/events.txt 2>/dev/null | awk '{ c[$1]++ } END { for (x in c) printf " %s=%d", x, c[x] }'; echo
	if [ -f "$ST/current" ]; then
		read -r cg cs ca cpid cbt ct0 < "$ST/current"; cq=$RES/$cg/$cs.a$ca.qpa
		echo "now: $cg/$cs.a$ca pid $cpid, $(nbegun "$cq") cases in $(( $(now) - ct0 ))s; case: $(lastcase "$cq") ($(lastmarker "$cq"))"
	fi
	echo "counters at start: $(grep 'START counters' "$LOG" | tail -1 | sed 's/.*counters: //')"
	echo "counters now:      $(counters)"
	echo "disk: $(du -sh "$RES" 2>/dev/null | cut -f1) used, $(df -h "$RES" | awk 'NR == 2 { print $4 }') free"
	echo "-- run.log (last 6)"; tail -6 "$LOG"
}

case "${1:-}" in
	start) cmd_start ;;
	run) cmd_run ;;
	stop) cmd_stop ;;
	status) cmd_status ;;
	*) sed -n '2,8p' "$0"; exit 1 ;;
esac
