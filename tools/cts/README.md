# tools/cts: the full Vulkan CTS run on the hackintosh

The kit that ran the 4 Nov full CTS (`data/cts/runs.json` id `2026-11-04-prod9t`: CTS 1.4.7.1, 196 groups, 6.3 h,
Pass 1,772,948, Fail 84, 50 timeouts in `g183_spirv-assembly`, which was stopped there), updated for the rerun on
the 0.1.8 stack, and the tools that turn a run into the repository's data and the site's figures.

| File | What it is |
|---|---|
| `cts.sh` | the runner (hackintosh; plain `sh`, base macOS tools and `perl`, no python, no CLT, perl `alarm` instead of `timeout`): `check`, `start [--uptime MIN]`, `status`, `groups [all]`, `stop` |
| `groups.tsv`, `MANIFEST` | run order and the mustpass split of vulkan-cts-1.4.7.1 (`0d18b347`): 196 groups, 3,215,124 cases |
| `split.tsv` | groups split by `stage.sh`: g183's 104 `constant_data` cases with 65532 / 131064 / 262128 elements become the last group, `g196_spirv-assembly-constant-data-large` |
| `limits.tsv` | per-group limits (hang, slow, CPU-busy maximum, timeouts, crashes, time budget, stride) |
| `slow.re`, `skip.txt`, `skip.re` | cases with 300 s instead of 60 s; optional skips (empty) |
| `stage.sh` | (build Mac) assembles a kit folder: runner, lists, the split, optionally deqp-vk + archive data; the video kit |
| `prepare.py` | (build Mac) the lists from a CTS checkout (`lists/<group>.txt.gz`, `groups.tsv`, `MANIFEST`) |
| `video-limits.tsv`, `video-slow.re`, `vk-cts-video-on-osx.patch` | the video kit: limits (gv14 sampled), slow cases, the CMake option that builds deqp-vk with the video tests on macOS |
| `selftest.sh` | (build Mac) `cts.sh` against a fake deqp-vk and fake GPU counters: 25 checks, ~2 min |
| `site_update.py` | (build Mac) the CTS figures of `site/`, the READMEs and the platform matrix from the newest full run; `--check` |

## What changed since the 4 Nov run

- **g183 finishes.** The `constant_data` cases store one constant array with a single `OpStore` from one invocation
  (CTS `vktSpvAsmConstantDataTests.cpp`); the compiler turns that into one store per element, so the time is a CPU
  compile that grows with the element count: 32766 elements passed within 60 s, every 65532+ case went past 60 s and
  50 of them stopped the group. Now those 104 cases are the last group of the run, ascending by size, with 300 s per
  case and, while deqp-vk is still on the CPU, up to 1800 s; the group stops after 10 timeouts or 4 h (budget), so it
  cannot hold up the rest. The other 70,207 cases of g183 run in their place with the normal 60 s (the
  `constant_data` family gets 300 s through `slow.re`, and 900 s while on the CPU). Durations land in the qpa
  (`TestDuration`), so the next run can set the limits from data.
- **Health.** `debug.intelxe.stats` (the kext's new name) is read after every deqp-vk process and between groups. Bans,
  GuC context resets, page faults: a `HEALTH` event, the run goes on (CTS provokes some). A GT reset: canary case;
  the run stops if it fails or after more than `MAX_GT_RESETS` (2). WEDGED, an unfinished reset, a dead H2G channel,
  unreadable counters, a failing canary, a new WindowServer: a clean stop (no deqp-vk left, `results/STOPPED`, exit 4),
  resumed by `cts.sh start`.
- **Progress.** `cts.sh groups` prints one line per group (state, cases started / list, results, deqp seconds, events);
  `cts.sh status` the totals, the rate, the ETA and the current case.
- `start --uptime 20` waits inside the runner until the machine has been up 20 minutes, so it can be given right
  after login. `caffeinate -i` keeps the machine from idle sleep while the runner lives.
- `results/sessions.tsv` records every runner start and end: `cts_import.py` takes the run's hours from it
  (`wall_hours`), the site its "no hangs in N hours".

## Inputs: what exists where (29 Nov)

- **Lists**: the 4 Nov lists are in the Sequoia backup of the hackintosh's `~/b580` (`cts-full/lists/`); the build
  Mac's own kit folder was lost. `stage.sh --lists <backup>/b580/cts-full` checks every list against `groups.tsv`.
- **deqp-vk and its archive data** (`vulkan/`: amber, data, ...) are **not on the build Mac**: the 4 Nov binary
  (sha256 `142931cf...`) lived in `~/vk-cts` on the hackintosh, which was reinstalled with Tahoe on 4 Nov, and the CTS
  source tree it was built from is gone. `cts.sh check` on the hackintosh says whether `~/vk-cts` is still there.
- The **video build** of deqp-vk (same CTS commit, `-DDEQP_VK_VIDEO_ON_OSX=ON`, sha256 `1ebcb904...`, 92 MB, x86_64,
  system libraries only) and the **50 video clips** (141 MB) are in the backup (`cts-video/`): the video kit needs no
  download.

## 1. Build Mac: make the kits

```sh
B=<backup>/b580            # the Sequoia backup of the hackintosh's ~/b580
tools/cts/selftest.sh       # optional, ~2 min: the runner on this Mac against fakes

# (a) the hackintosh still has ~/vk-cts (deqp-vk 142931cf + vulkan/): lists only, ~11 MB
K=~/hackintosh/work/ctsrefresh
tools/cts/stage.sh --lists $B/cts-full --out $K/kit

# (b) it does not: the video build + the archive data of the same CTS tag (a shallow clone, a few hundred MB;
#     not fetched yet). The full kit then leaves g193_video to the video kit (stage.sh notices the video build).
git clone --depth 1 --branch vulkan-cts-1.4.7.1 https://github.com/KhronosGroup/VK-GL-CTS.git <dir>
tools/cts/stage.sh --lists $B/cts-full --deqp $B/cts-video/deqp-vk --data <dir>/external/vulkancts/data/vulkan --out $K/kit

# the video kit (229 MB): deqp-vk, clips, 16 groups
tools/cts/stage.sh --video $B/cts-video --out $K/kit-video
```

Rebuilding deqp-vk instead (option (c), ~25 min + the clone with its external sources): `vk-cts-video-on-osx.patch`,
then CMake with `-DDEQP_TARGET=osx -DCMAKE_OSX_ARCHITECTURES=x86_64 -DDEQP_VK_VIDEO_ON_OSX=ON` (the backup's
`cts-video/tools/build-deqp-vk.sh` has the full command), and `prepare.py --cts` for the lists.

## 2. The hackintosh

Requirements: the 0.1.8 stack installed (driver + zink-gl, which installs the Khronos loader
`/usr/local/lib/libvulkan.1.dylib` and `/usr/local/share/vulkan/icd.d/intel_icd.x86_64.json`), nothing else using the
GPU for tests, about 10 GB free. Every command below returns within seconds (the runner is detached, output to files).

```sh
rsync -a ~/hackintosh/work/ctsrefresh/kit/ <hackintosh>:b580/cts-018/          # a new folder; old results stay as they are
ssh <hackintosh> '~/b580/cts-018/cts.sh check'       # <= 45 s; "check: ready", else the FAIL lines say what is missing
#   with option (a): CTS is ~/vk-cts by default; with (b) the kit's own cts/ is used
```

Reboot (the usual rules: logout state saving off, monitor on), log in, then at once:

```sh
ssh <hackintosh> '~/b580/cts-018/cts.sh start --uptime 20'   # the runner waits until 20 min of uptime, then starts
ssh <hackintosh> '~/b580/cts-018/cts.sh status'              # totals, rate, ETA, current case, GPU counters
ssh <hackintosh> '~/b580/cts-018/cts.sh groups'              # one line per group
ssh <hackintosh> '~/b580/cts-018/cts.sh stop'                # if needed; 'start' resumes (also after a reboot)
```

A stop for health reasons leaves `results/STOPPED` with the reason (also the last `RUN STOPPED` line of
`results/run.log`). Look at the GPU (`sysctl debug.intelxe.stats`, the desktop), reboot if needed, then `start`
again: the case that was running is recorded as a crash and not run again. Java or Geekbench pause the run.

**Duration.** The 4 Nov run took 6.3 h, about 55 min of it g183's 50 timeouts (60 s + canary each), so ~5.4 h for the
other 195 groups on the Sequoia/prod9 stack. For 0.1.8 on Tahoe: **~6.5-7 h** for groups g000-g195 (g193_video is
seconds when compiled out; with the video build it is in the video kit), **plus g183's other 70,207 cases, never run
before: ~15-60 min** (the rate of comparable shader-heavy groups, 20-70 cases/s), **plus the large `constant_data`
group: up to 4 h** (its budget; unmeasured: 32 cases of 65532 elements are expected to take minutes each, the 40 of
262128 elements may reach the 30 min cap). In all ~7-8 h without the last group, ~11-12 h at most. Starting at 20 min
after boot in the evening, the main groups are done in the morning. `status` gives the ETA from the measured rate
after the first groups. Results: ~1 GB.

## 3. The video kit (after the full run, never at the same time)

```sh
rsync -a ~/hackintosh/work/ctsrefresh/kit-video/ <hackintosh>:b580/cts-video-018/
ssh <hackintosh> 'sysctl -n debug.intelxe.video'               # 0: sudo sysctl debug.intelxe.video=1
ssh <hackintosh> '~/b580/cts-video-018/cts.sh check'           # also: VK_KHR_video_* as deqp-vk sees them
ssh <hackintosh> '~/b580/cts-video-018/cts.sh start'
```

Measured on 4 Nov (`results-vb1`): gv00-gv13 (4,024 cases) take ~2 min together; gv14 (5,383 AV1 encodes at 720x480)
~5.7 s per case = **8.5 h for all**, so `video-limits.tsv` runs every 10th (539 cases, ~50 min; set its stride to `-`
for all of them); gv15 (64 AV1 encodes at 1080p/4K/8K, which first generate 2.8 GB of input once) ~10-30 min. In all
**~1-1.5 h sampled, ~9.5 h complete**. Every video group stops after 10 hangs or 200 crashes. Known on 4 Nov:
H.265 encode 26 InternalError, AV1 encode small 28 Fail. The optional 5.9 GB encode clips are not needed (the AV1
encode cases generate missing input).

## 4. Back on the build Mac: import, graphs, site

```sh
rsync -a <hackintosh>:b580/cts-018/results/ ~/hackintosh/work/ctsrefresh/results-018/
# with option (b), also the video kit's results:
rsync -a <hackintosh>:b580/cts-video-018/results/ ~/hackintosh/work/ctsrefresh/results-video-018/
python3 tools/parity/cts_import.py --full --run-id <YYYY-MM-DD>-rc018b \
    --results ~/hackintosh/work/ctsrefresh/results-018 [--results ~/hackintosh/work/ctsrefresh/results-video-018] \
    --stack "0.1.8 (rc018b): kernel <...>, Mesa <...>, Khronos loader /usr/local/lib/libvulkan.1.dylib" \
    --source "hackintosh ~/b580/cts-018/results (tools/cts/cts.sh), copied <date>" --note "<what was special>"
#   --date and wall_hours come from results/sessions.tsv; partial groups from run.log
python3 tools/parity/render.py                   # docs/parity/svg/cts*.svg from the newest run (no other change)
python3 tools/cts/site_update.py --check         # the diff of the site / README / platform figures
python3 tools/cts/site_update.py                 # write them
```

With the video kit imported next to a full run of a binary that has the video tests compiled out, give
`--drop-group g193_video` so the video cases are not counted twice. The pages say "no GPU hangs". A run's timeouts
are named on them ("the 50 timeouts are a CPU-side shader compile limit") only when its `runs.json` entry gives that
cause, `"timeouts_cause": "cpu-compile"` (the 4 Nov run: the slow compiles above, with the GPU fine). For timeouts
without it, crashes or lost devices `site_update.py` prints a note and a person decides whether the wording holds. `docs/devices/b580.md` and `docs/ROADMAP.md` describe the
runs in prose and are updated by hand.
