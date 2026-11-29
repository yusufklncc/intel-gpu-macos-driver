#!/bin/bash
# SPDX-License-Identifier: MIT
# (build Mac) Assemble a CTS kit for the hackintosh from this folder: the runner (cts.sh), the group order, the
# per-group limits, the group splits, the case lists, and optionally deqp-vk with its archive data. Copy the result
# to the hackintosh (tools/cts/README.md). Nothing here runs on the hackintosh.
#
#   tools/cts/stage.sh --lists DIR [--cts DIR | --deqp FILE --data DIR] [--out DIR]
#       full kit. DIR of --lists holds lists/<group>.txt.gz for every line of groups.tsv (made by prepare.py from a
#       CTS checkout; the 4 Nov ones are in the Sequoia backup of the hackintosh's ~/b580/cts-full).
#       --cts DIR: a folder with deqp-vk and vulkan/ (the archive data), copied into <out>/cts.
#       --deqp FILE --data DIR: the same from two places (DIR = external/vulkancts/data/vulkan of the CTS tree).
#       Without them the kit uses ~/vk-cts on the hackintosh (cts.sh check says whether it is there).
#       A deqp-vk built with the video tests (vk-cts-video-on-osx.patch) leaves g193_video out of the full kit: the
#       video kit runs those cases with their clips.
#   tools/cts/stage.sh --video DIR [--out DIR]
#       video kit from an existing video kit folder DIR (lists/, groups.tsv, deqp-vk, vulkan/video/; the 4 Nov one is
#       in the Sequoia backup, b580/cts-video), with this folder's runner and video-limits.tsv.
#
# Default --out: ~/hackintosh/work/ctsrefresh/kit (full) or ~/hackintosh/work/ctsrefresh/kit-video (video). The output
# folder is replaced. Ends with SHA256SUMS of the kit (cts.sh check verifies it on the hackintosh).
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
LISTS= CTSDIR= DEQP= DATA= VIDEO= OUT=
while [ $# -gt 0 ]; do
	case $1 in
	--lists) LISTS=$2; shift 2 ;;
	--cts) CTSDIR=$2; shift 2 ;;
	--deqp) DEQP=$2; shift 2 ;;
	--data) DATA=$2; shift 2 ;;
	--video) VIDEO=$2; shift 2 ;;
	--out) OUT=$2; shift 2 ;;
	*) sed -n '3,18p' "$0"; exit 1 ;;
	esac
done
die() { echo "stage: $*" >&2; exit 1; }
sha() { shasum -a 256 "$1" | cut -c1-64; }
if [ -n "$CTSDIR" ]; then DEQP=$CTSDIR/deqp-vk; DATA=$CTSDIR/vulkan; fi
if [ -n "$DEQP" ] || [ -n "$DATA" ]; then
	[ -f "$DEQP" ] || die "no deqp-vk: $DEQP"
	[ -d "$DATA/amber" ] || die "no CTS archive data (amber/) in $DATA"
fi

kit_sums() {   # SHA256SUMS of every kit file except itself and results
	(cd "$1" && find . -type f ! -name SHA256SUMS ! -path './results*' | sed 's#^\./##' | LC_ALL=C sort |
		while IFS= read -r f; do printf '%s  %s\n' "$(sha "$f")" "$f"; done > SHA256SUMS)
}

if [ -n "$VIDEO" ]; then
	OUT=${OUT:-$HOME/hackintosh/work/ctsrefresh/kit-video}
	for f in groups.tsv MANIFEST deqp-vk; do [ -f "$VIDEO/$f" ] || die "no $VIDEO/$f"; done
	[ -d "$VIDEO/vulkan/video" ] || die "no $VIDEO/vulkan/video"
	rm -rf "$OUT"; mkdir -p "$OUT/lists" "$OUT/cts"
	install -m 755 "$HERE/cts.sh" "$OUT/cts.sh"
	cp "$HERE/video-limits.tsv" "$OUT/limits.tsv"; cp "$HERE/video-slow.re" "$OUT/slow.re"
	cp "$HERE/skip.txt" "$HERE/skip.re" "$VIDEO/groups.tsv" "$OUT/"
	cp "$VIDEO"/lists/*.txt.gz "$OUT/lists/"
	cp "$VIDEO/deqp-vk" "$OUT/cts/deqp-vk"; chmod 755 "$OUT/cts/deqp-vk"
	mkdir -p "$OUT/cts/vulkan"; ditto "$VIDEO/vulkan/video" "$OUT/cts/vulkan/video"
	[ "$(sha "$OUT/cts/deqp-vk")" = "$(sed -n 's/^deqp_vk_sha256 //p' "$VIDEO/MANIFEST")" ] || die "deqp-vk differs from $VIDEO/MANIFEST"
	{ grep -v '^kind ' "$VIDEO/MANIFEST"; echo "kind video"; } > "$OUT/MANIFEST"
	kind=video
else
	OUT=${OUT:-$HOME/hackintosh/work/ctsrefresh/kit}
	[ -n "$LISTS" ] || die "--lists DIR is needed (DIR/lists/<group>.txt.gz)"
	[ -d "$LISTS/lists" ] && LISTS=$LISTS/lists
	rm -rf "$OUT"; mkdir -p "$OUT/lists"
	install -m 755 "$HERE/cts.sh" "$OUT/cts.sh"
	cp "$HERE/limits.tsv" "$HERE/slow.re" "$HERE/skip.txt" "$HERE/skip.re" "$OUT/"
	# the lists as made: every group present, with the case count groups.tsv says
	while IFS=$'\t' read -r _ g n _; do
		[ -f "$LISTS/$g.txt.gz" ] || die "no $LISTS/$g.txt.gz"
		m=$(gunzip -c "$LISTS/$g.txt.gz" | grep -c .)
		[ "$m" = "$n" ] || die "$g: $m cases in the list, groups.tsv says $n"
		cp "$LISTS/$g.txt.gz" "$OUT/lists/"
	done < "$HERE/groups.tsv"
	cp "$HERE/groups.tsv" "$OUT/groups.tsv"
	# splits: move the matching cases of a group into a new group at the end of the run
	ord=$(wc -l < "$OUT/groups.tsv" | tr -d ' ')
	grep -v '^#' "$HERE/split.tsv" | while IFS=$'\t' read -r src new re how; do
		[ -n "$src" ] || continue
		t=$(mktemp -d)
		gunzip -c "$OUT/lists/$src.txt.gz" > "$t/all"
		grep -E "$re" "$t/all" > "$t/new" || die "split $src: no case matches $re"
		grep -v -E "$re" "$t/all" > "$t/rest"
		if [ "$how" = count ]; then
			# ascending by the element count in the name (actual_N wins over count_N), then by name
			awk '{ n = 0; if (match($0, /actual_[0-9]+/)) n = substr($0, RSTART + 7, RLENGTH - 7) + 0
				else if (match($0, /count_[0-9]+/)) n = substr($0, RSTART + 6, RLENGTH - 6) + 0; printf "%012d\t%s\n", n, $0 }' "$t/new" |
				LC_ALL=C sort | cut -f2- > "$t/new.s" && mv "$t/new.s" "$t/new"
		fi
		na=$(grep -c . "$t/all"); nn=$(grep -c . "$t/new"); nr=$(grep -c . "$t/rest")
		[ $((nn + nr)) = "$na" ] || die "split $src: $nn + $nr != $na"
		gzip -9 -n -c "$t/rest" > "$OUT/lists/$src.txt.gz"; gzip -9 -n -c "$t/new" > "$OUT/lists/$new.txt.gz"
		awk -F'\t' -v OFS='\t' -v s="$src" -v n="$nr" '$2 == s { $3 = n } { print }' "$OUT/groups.tsv" > "$t/g"
		printf '%s\t%s\t%s\t%s\n' "$ord" "$new" "$nn" "split from $src: $re" >> "$t/g"
		mv "$t/g" "$OUT/groups.tsv"; rm -rf "$t"
		echo "split: $src $na -> $nr + $new $nn"
		ord=$((ord + 1))
	done
	cp "$HERE/MANIFEST" "$OUT/MANIFEST"
	if [ -n "$DEQP" ]; then
		mkdir -p "$OUT/cts"
		cp "$DEQP" "$OUT/cts/deqp-vk"; chmod 755 "$OUT/cts/deqp-vk"
		ditto "$DATA" "$OUT/cts/vulkan"
		rm -rf "$OUT/cts/vulkan/video"   # the clips belong to the video kit
		s=$(sha "$OUT/cts/deqp-vk")
		if [ "$s" != "$(sed -n 's/^deqp_vk_sha256 //p' "$HERE/MANIFEST")" ]; then
			# same CTS commit, another build (the lists stay valid when the tag is the same; cts.sh logs the sha)
			sed -i '' "s/^deqp_vk_sha256 .*/deqp_vk_sha256 $s/" "$OUT/MANIFEST"
			echo "lists_made_for_deqp_vk_sha256 $(sed -n 's/^deqp_vk_sha256 //p' "$HERE/MANIFEST")" >> "$OUT/MANIFEST"
		fi
		if ! grep -a -q 'Video tests are disabled via' "$OUT/cts/deqp-vk"; then
			awk -F'\t' '$2 != "g193_video"' "$OUT/groups.tsv" > "$OUT/groups.tsv.n" && mv "$OUT/groups.tsv.n" "$OUT/groups.tsv"
			rm -f "$OUT/lists/g193_video.txt.gz"
			echo "video_tests compiled_in (g193_video left to the video kit)" >> "$OUT/MANIFEST"
			echo "deqp-vk has the video tests compiled in: g193_video left out (run the video kit)"
		fi
	fi
	tot=$(awk -F'\t' '{ s += $3 } END { print s }' "$OUT/groups.tsv")
	sed -i '' "s/^groups .*/groups $(wc -l < "$OUT/groups.tsv" | tr -d ' ')/; s/^cases .*/cases $tot/" "$OUT/MANIFEST"
	kind=full
fi
kit_sums "$OUT"
echo "$kind kit: $OUT ($(wc -l < "$OUT/groups.tsv" | tr -d ' ') groups, $(awk -F'\t' '{ s += $3 } END { print s }' "$OUT/groups.tsv") cases, $(du -sh "$OUT" | cut -f1))"
[ -x "$OUT/cts/deqp-vk" ] && echo "deqp-vk in the kit: $(sha "$OUT/cts/deqp-vk")" || echo "no deqp-vk in the kit: the hackintosh's ~/vk-cts is used"
