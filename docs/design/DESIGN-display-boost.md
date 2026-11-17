# Display boost: the GT clock while frames miss their vblank

> Design note with its date (2026-11-14, branch `dispboost`): it records the plan and the state of that day, not the
> current status. The last section (2026-11-16, branch `dispadapt`) adds the adaptive miss trigger; with it the miss
> trigger is on by default from 0.1.8 (`disp_boost_misses` 1, `disp_boost_adapt` 1), next to the idle-exit lease.

## 1. The problem (B580, macOS 26, 180 Hz, HiDPI 4096x2304 backing, 14 Nov)

`user/tests/wsi/p4check.m smooth -v` (a 640x360 pt CAMetalLayer window, displaySync on, 3 drawables, one clear per
frame): in steady state 0 of ~1790 frames late in 10 s. Started after the GPU was idle, the first ~370 ms run at 90 Hz
(every frame two refreshes, ~20-23 late frames, the app's `nextDrawable` blocks ~8 ms), then 180 Hz. With
`sysctl debug.intelxe.slpc_min=2850` the same start has 0-1 late frames. So what is left is the SLPC ramp from idle (floor
1200 MHz, RP0 2850): WindowServer's composite at this size is ~1.37 ms per command buffer and ~3.6 command buffers per
frame, which at the idle clock does not fit in 5.56 ms. SLPC raises the clock from its own busyness samples, which
take a few hundred ms to see a desktop that has just started animating.

## 2. What Linux does (read in torvalds/linux v7.4-rc2, commit 7475ea8b5861, 8 Nov 2026)

### i915: a boost when a flip misses its vblank

- `drivers/gpu/drm/i915/display/intel_plane.c` `intel_prepare_plane_fb()`: for a plane state with a fence,
  `intel_display_rps_boost_after_vblank(crtc, fence)`, then `intel_display_rps_mark_interactive(..., true)`.
- `drivers/gpu/drm/i915/display/intel_display_rps.c` `intel_display_rps_boost_after_vblank()`: if the parent driver has an
  rps interface (`intel_parent_rps_available()`), takes a vblank reference and adds a wait entry to the crtc's vblank wait
  queue. At the next vblank `do_rps_boost()` calls `intel_parent_rps_boost_if_not_started(display, fence)` once and frees
  the entry. Its comment: "If we missed the vblank, but the request is already running it is reasonable to assume that
  it will complete before the next vblank without our intervention, so leave RPS alone if not started."
- `drivers/gpu/drm/i915/gt/intel_rps.c` `boost_if_not_started()` (the `i915_display_rps_interface`): an i915 fence whose
  request has not started (`!i915_request_started(rq)`) gets `intel_rps_boost(rq)`.
- `intel_rps_boost()` (same file): nothing for a signalled or already boosted request, nothing for a context with
  `CONTEXT_LOW_LATENCY`; sets `I915_FENCE_FLAG_BOOST`; with GuC SLPC nothing under the power-saving profile
  (`SLPC_POWER_PROFILES_POWER_SAVING`), else `atomic_fetch_inc(&slpc->num_waiters)` and, on the first waiter, unless
  `min_freq_softlimit >= boost_freq`, queues `slpc->boost_work`.
- `drivers/gpu/drm/i915/gt/uc/intel_guc_slpc.c` `slpc_boost_work()` -> `slpc_force_min_freq(slpc, slpc->boost_freq)`: a
  non-blocking `SLPC_PARAM_GLOBAL_MIN_GT_UNSLICE_FREQ_MHZ` that leaves the user's soft limit alone. `boost_freq` is RP0
  unless set (`slpc_get_rp_values`; sysfs `gt_boost_freq_mhz`, `intel_guc_slpc_set_boost_freq`).
- It ends with the request: `drivers/gpu/drm/i915/i915_request.c` `i915_request_retire()` -> `intel_rps_dec_waiters()` ->
  `intel_guc_slpc_dec_waiters()`: when `num_waiters` drops to 0, `slpc_force_min_freq(slpc, min_freq_softlimit)`. No
  timer: the floor stays up exactly while some boosted request is unfinished.
- `intel_rps_mark_interactive()` only changes host RPS thresholds; with SLPC `intel_rps_enable()` returns before
  `intel_rps_set_active()`, so it does nothing.

### i915: waitboost

- `i915_request.c` `i915_request_wait_timeout()`: `if (flags & I915_WAIT_PRIORITY && !i915_request_started(rq))
  intel_rps_boost(rq)` before sleeping. `I915_WAIT_PRIORITY` comes from `i915_fence_wait()` (the dma_fence `.wait`, so any
  `dma_fence_wait()` on an i915 fence), `gem/i915_gem_wait.c` (GEM_WAIT; it first boosts every not-started fence of the
  reservation, `i915_gem_object_boost`) and `gem/i915_gem_domain.c` (set-domain).
- `drivers/gpu/drm/drm_syncobj.c` `drm_syncobj_array_wait_timeout()` does not call the fence's `.wait`: it adds callbacks
  and sleeps, and calls `dma_fence_set_deadline()` only when the caller passes `DRM_SYNCOBJ_WAIT_FLAGS_WAIT_DEADLINE`.
  Neither i915 nor xe implements `.set_deadline`. So a Vulkan driver's fence waits (syncobjs) never waitboost, on i915
  either. (msm does use deadlines: `drivers/gpu/drm/msm/msm_fence.c` `deadline_work()` -> `msm_devfreq_boost()`, with
  `drm_atomic_helper.c` `set_fence_deadline()` giving plane fences the next vblank start.)

### xe: nothing of the kind

- `drivers/gpu/drm/xe`: no occurrence of "boost" at all.
- The display code is the same (`xe/Makefile` builds `i915-display/intel_display_rps.o`), but `xe/display/xe_display.c`'s
  `intel_display_parent_interface` has no `.rps`, so `intel_parent_rps_available()` is false and
  `intel_display_rps_boost_after_vblank()` returns at once.
- xe leaves the clock to SLPC: `xe_guc_pc.c` sets `SLPC_OPTIMIZED_STRATEGY_COMPUTE` and the power profile (sysfs
  `power_profile`, `xe_gt_freq.c`), and a queue created with `DRM_XE_EXEC_QUEUE_LOW_LATENCY_HINT` gets
  `SLPC_CTX_FREQ_REQ_IS_COMPUTE` in its GuC policy (`xe_exec_queue.c`, `xe_guc_submit.c`).

## 3. What this stack has

- The present path (stage 2/3 of `framepath.md`, phase 4): WindowServer does not wait for its composite. The Metal
  plugin marks the composite surface pending at commit and ready when its GPU work is done; NMXAccel's present worker
  (`nullmoth/kexts/NVRM/accel/nvrm-accel.cpp` `nmxPresent`) waits for the mark (`nvSurfWaitReady`), then flips (or
  copies). That wait is the one place the kernel knows "this frame is presented, its GPU work is not done": the
  equivalent of i915's plane fence at `prepare_fb`.
- The vblank: IntelXeFB times it (`vblFire`, `usSinceVblank()`: `TIMESTAMP_CTR - PIPE_FRMTMSTMP`, microseconds) and
  publishes the frame length (`NVRMFlipWaitUs`, 5/4 of a frame).
- The clock: `xe_slpcboost.h`'s lease on SLPC's minimum (slpc_boost, 13 Nov), with its timer, the sleep handling and
  the rule that the minimum the GuC gets is the highest of the administrator's floor and the leases, clamped to
  `slpc_max`.
- CPU waits on GPU fences: `xe_core.cpp` `syncobjWait` (SYNCOBJ_WAIT / TIMELINE_WAIT) and `waitUserFence`.

## 4. The choice

(a) display boost: implemented. (b) waitboost: not implemented, because:

- Linux xe has none, and i915 has none on the path a Vulkan driver uses (syncobj waits, section 2);
- here every WindowServer composite is waited for by the plugin's worker (`vkWaitForFences`), so a waitboost without
  i915's "not started" test would fire on every desktop frame, video included; the kernel has no cheap "has this job
  started" per fence;
- the measurement points at the display: the late frames are composites; (a) sees them directly.

## 5. Design

**Trigger (NMXAccel, `nmx_vbldue.h`, `nmxPresent`).** When the present worker takes a frame whose surface is still
pending, it works out when the frame was due: the first start of vblank after `t0`, the time the worker took it (its
present, or, for a frame that waited behind another, the landing of that one). The phase comes from IntelXeFB's
`nmxScanout` op 4 (NMXScanout version 4: `vblAgoNs` since the last start of vblank, `frameNs`); without it (an older
IntelXeFB, the second pipe) one frame after `t0` (any interval of one frame holds a start of vblank). The wait
(`nvSurfWaitReadyDue`) sleeps until the due time; a frame still pending then missed its vblank: NMXAccel counts it
(`debug.nmxaccel_vbl_miss`) and calls IntelXe's `intelxeDispBoost` once, then waits on as before. Like i915, the boost is
asked at the vblank, while the late frame is still running. Unlike i915 there is no "not started" test (no cheap
per-frame started bit for a plugin mark): "not done at the vblank" is the condition.

**Lease (IntelXe, `xe_slpcboost.h` `XeDispLease`, `xe_core.cpp` `dispRun`).** `intelxeDispBoost` never blocks: it counts
the miss and enters a thread call that takes `gDevLock` and applies the rules:

- a miss while a display lease runs renews it: it ends `disp_boost_ms` (50 ms) after the last miss;
- without a lease, misses less than a lease length apart form a streak; the `disp_boost_misses`-th (2) starts a lease,
  so one late frame of an idle desktop does not lift the clock (`1` = i915's every miss);
- at most 5 new leases a second (renewals send nothing and are not counted);
- the floor is `disp_boost_mhz`, 0 = the ceiling (RP0, i915's `boost_freq`), always clamped to [RPn, `slpc_max`]; the
  GuC gets the highest of `slpc_min`, a `slpc_boost` lease and the display lease, sent as slpc_boost sends it
  (`IGNORE_EFFICIENT_FREQUENCY` + `GLOBAL_MIN_GT_UNSLICE_FREQ_MHZ`); the lease's end arms the slpc_boost timer, which
  sends the floor back;
- nothing while switched off, while `debug.intelxe.freq_manual` is set, with the power-saving SLPC profile
  (`slpc_profile 1`, as i915's `intel_rps_boost`) or while the GT cannot take a new minimum (reset, sleep, no SLPC);
  each is counted;
- system sleep ends the lease (`xeBoostSleep`), and so does writing 0 to `disp_boost` (the floor goes back at once).

Why a lease and not i915's "until the request retires": the late frame's work is done in a few ms, and SLPC's own
estimate needs longer than that to follow; a 50 ms lease renewed by each miss holds the clock while frames keep missing
and lets go 50 ms after the last one. The cost is bounded by the misses: a desktop whose frames are on time never boosts.

**Knobs and counters.**

| Name | What |
|---|---|
| `debug.intelxe.disp_boost` | 1 on (default), 0 off (ends a running lease); root writes |
| boot-arg `-intelxe_nodispboost` | 0 from the start |
| `debug.intelxe.disp_boost_ms` | lease length, 10-200 ms (200 since the B580 results below; was 50) |
| `debug.intelxe.disp_boost_misses` | streak that starts a lease, 1-8 (1; was 2) |
| `debug.intelxe.disp_boost_mhz` | floor, 0 = RP0 / `slpc_max` (0) |
| `debug.intelxe.disp_boost_stats` | anyone: `disp_boost lease_ms misses_needed floor_mhz active left_ms misses grants renewals streak ratelimited off manual powersave notready expiries sleepends switchoffs boosted_ms` (name value pairs; also in `debug.intelxe.dump` as `[disp_boost]`) |
| `debug.nmxaccel_vbl_miss` | frames still on the GPU at the vblank they were due at (counted with the boost off too) |
| `debug.nmxaccel_vbl_due` / `_nophase` / `_unknown` | presents of a pending frame, due from IntelXeFB's phase / one refresh after t0 / not checked |
| `debug.nmxaccel_vbl_boost_fail` | misses IntelXe did not take (an older IntelXe.kext) |

## 6. Measuring it (`user/tests/wsi/night-dispboost.sh`)

For boost off and on, five times each, interleaved (ABBA): wait until the GT is idle (`debug.intelxe.sensors` act at or
below the idle clock for 3 s), run `p4check smooth -t 3 -v` with the GT clock sampled every 25 ms, and record the late
frames in the first 500 ms and overall, the clock ramp, `debug.nmxaccel_vbl_miss` and the boost counters. Then 20 s of
idle desktop with each setting (and 20 s of video if a player is given): misses, leases, time boosted, mean clock and
the card's average power from the PMT energy counter. What decides the default: late frames in the first 500 ms with
the boost on near the `slpc_min=2850` result (0-1), and at idle / video few leases and a power difference within the
noise.

## 7. Files

(16 Nov: the adaptive trigger, `XeDispAdapt` and its functions in `xe_slpcboost.h`, `dispAdaptCfg` /
`xeDispBoostKnob` / `dispAdaptStats` in `xe_core.cpp`, the knobs in `IntelXe.cpp`; see the last section.)

- `kernel/IntelXe/xe_slpcboost.h`: `XeDispLease`, `xeDispMiss`, `xeDispEnd`, `xeDispSwitchOff`, and the display lease in
  `xeBoostEffectiveMin` / `xeBoostExpire` / `xeBoostSleep` / `xeBoostNextNs`.
- `kernel/IntelXe/xe_core.cpp`: `dispRun`, `xeDispBoostMiss`, `xeDispBoostSet`, `xeDispBoostStats`, `gDispCall`.
- `kernel/IntelXe/IntelXe.cpp`: the sysctls, the boot-arg, the dump section; `IntelXeClient.cpp`: `intelxeDispBoost`.
- `kernel/IntelXeFB/IntelXeFB.cpp`: NMXScanout version 4 (op 4 answers the vblank phase).
- `nullmoth/kexts/NVRM/accel/nmx_vbldue.h`, `nvrm-accel.cpp` (`nmxVblDueAbs`, `nmxVblMissed`, `nvSurfWaitReadyDue`).
- Tests: `kernel/IntelXe/tests/dispboost_test.cpp`, `nullmoth/kexts/NVRM/accel/tests/nmx_vbldue_test.cpp`.

## B580 results and the idle-exit trigger (14 Nov 2026)

First run with the defaults above (2 misses within 50 ms, 50 ms lease): no change (about 23 late frames per start from
idle, boost off or on). NMXAccel saw only ~3 misses per start: in the ~370 ms SLPC ramp WindowServer composites every
other refresh, but its frames are rarely still on the GPU at the vblank they were due at, so the miss trigger fires
seldom and late. Measured instead:

| Setting (8 starts from idle each, `p4check smooth -t 3 -v`) | late frames (sum) | per start | fps |
|---|---|---|---|
| boost off | 206 | 23-42 | 170.8 |
| boost on: 1 miss starts a 200 ms lease, plus the idle-exit trigger | 16 | 0-5 | 179.0 |

Reference: `slpc_min` pinned at 2400 MHz gives 1-25 late per start; 2000 MHz gives 4-5.

**Idle-exit trigger** (NMXAccel, `debug.nmxaccel_idle_boost_ms`, default 250, 0 = off; counter
`debug.nmxaccel_idle_boosts`): the first frame after the display was quiet that long asks IntelXe for the boost at once,
so the clock is raised when the ramp starts, not after frames have already been missed. Defaults changed to
`disp_boost_misses` 1 and `disp_boost_ms` 200.

Cost: idle desktop 20 s, 36.58 W off / 36.57 W on, no leases. Periodic small updates (a window changing colour every
600 ms, like a blinking caret): a lease on every update (31% of the time boosted), card power 36.70 / 37.96 W off,
36.66 / 36.65 W on, so no measurable cost. Video playback was not sampled (QuickTime automation was refused); it
presents without quiet gaps, so only the miss trigger can fire there.

## Final defaults (14 Nov 2026, evening): the idle-exit lease alone

Video cost of the miss trigger (AVPlayer looping a clip in a 1280x720 window, 20 s, card power from PMT): H.264 4K60
55.4 W off / 63.4 W on (lease 54% of the time), HEVC10 4K60 50.7 W / 61.0 W (lease 100% of the time, misses ~58 a second
whether boosted or not: boosting did not reduce them). 1080p30: no change. So the idle-exit trigger now has its own
entry ("intelxeDispBoostIdle" -> xeDispBoostIdle, a lease of `debug.intelxe.disp_boost_idle_ms`, default 400, at once,
not through the miss streak), and `debug.intelxe.disp_boost_misses` 0 switches the miss trigger off: that is the default.

12 starts from idle each (`p4check smooth -t 2 -v`, two interleaved rounds):

| Setting | late frames (sum) | worst start | fps |
|---|---|---|---|
| boost off | 303 | 44 | 166.8 |
| idle exit only, 200 ms | 88 | 43 | 176.1 |
| **idle exit only, 400 ms (default)** | **13** | **2** | **179.3** |
| idle exit 400 ms + miss trigger | 14 | 3 | 179.1 |

Video with the default: H.264 4K60 56.0 W, HEVC10 4K60 51.6 W, no lease taken (a playing video never leaves the display
quiet for 250 ms). The miss trigger stays available (`disp_boost_misses` 1-8) for experiments.

## Adaptive miss trigger (16 Nov 2026, branch `dispadapt`)

### Why

Backdrop blur in WindowServer (`blurbench cab12-web`, B580 at 2560x1440 180 Hz) keeps the GPU about half busy, so SLPC
holds the GT at its 1200 MHz floor, but each composite then takes more than one 5.55 ms refresh: frames miss their
vblank and the desktop runs at ~100 fps. Measured on the B580 on 16 Nov:

| Setting | cab12-web fps | vev12-shad fps | card W (cab12) |
|---|---|---|---|
| default (`slpc_min` 1200, miss trigger off) | 100 | 146 | 48.5 |
| `slpc_min` 1800 | 135 | 180 | 53.5 |
| `slpc_min` 2400 | 179 | 180 | 64.5 |
| miss trigger on (`disp_boost_misses=1`), floor RP0 2850, 200 ms lease | 170 | 179 | 68 |
| miss trigger on, `disp_boost_mhz=2400` | 170 | 179 | 61.7 |

The plain miss trigger of 14 Nov helps, with two faults: it reaches ~170 fps, not 180 (the lease ends 200 ms after the
last miss, the clock drops, frames miss again, a new lease), and it costs power where boosting does not help: in 4K60
video (AVPlayer, 1280x720 window) misses came at ~58/s whether boosted or not, so the lease ran 54-100% of the time for
+8-10 W (section "Final defaults" above). 2400 MHz is as good as RP0 for this blur at 7 W less.

### First version on the B580 (16 Nov evening, kext 759e6bf3091a)

20 min after boot, Safari closed; A = adaptive, P = `disp_boost_adapt=0`, O = `disp_boost_misses=0`.

| | cab12-web fps / card W / act mean-max | vev12-shad fps / W / act |
|---|---|---|
| A | 177.1 / 68.7 / 2569-2850 | 179.3 / 53.9 / 1648-2000 |
| P | 176.6 / 68.4 / 2577-2850 | 179.3 / 56.8 / 1812-2850 |
| O | 90.0 / 47.3 / 951-1500 | 136.4 / 50.4 / 1208-1850 |

- cab12-web A: 13 step-ups, 12 step-downs, a third of the boosted time at RP0 (ms at 2000/2400/2850: 1370/13483/7700),
  so no saving against P (`slpc_min` 2400: 179 fps at 64.5 W). The first version stepped up on any two misses within
  150 ms, and stray pairs at 2400 are common enough.
- Idle desktop: A 36.59 / 36.41 W, O 36.68 / 36.63 W, no leases. `p4check smooth` from idle: 177.2-179.9 fps, 0-1 late.
- H.264 2160p60 (`vplay`): A, O, P all ~50.9 W, 1-3 misses, 200 ms boosted.
- HEVC10 2160p60: misses 4.1/s with O (44.84 W), 2.8/s boosted (A 49.65 W, P 49.70 W): single misses, a 32% drop, under
  the 50% threshold, yet A was boosted 39.7 of 40 s with no verdict at all: a lease begun on one miss had base 1, the
  windows were 150 ms (no window ever held enough misses), and a proven lease of unknown base was judged only at
  40 misses/s.

### Second version on the B580 (16 Nov night, kext 2540ba249024)

| Test | O (off) | v1 | v2 |
|---|---|---|---|
| cab12-web | 90 fps / 47 W | 177 / 68.7 W | 162.3 (timed window 174.4) / 57.5 W, act 1991-2800 |
| vev12-shad | 136 / 50 W | 179 / 53.9 W | 179.7 / 53.6 W, max 2000 |
| HEVC10 4K60, 3 x 45 s | 44.84 W | 49.65 W, boosted 99% | 44.9 W; boosted 7.9 / 1.0 / 4.1 s; ineffective 5 / 1 / 1 |
| H.264 4K60 | 50.85 W | 50.82 W | 50.69 W, no lease |
| idle | 36.6 W | 36.5 W | 36.61 / 36.72 W |
| p4check from idle | | | 179.6 / 179.9 / 179.9 fps, late 1/0/0 |

Video fixed. cab12-web settled at 2000 (ms at 2000/2400/2850: 4446/1261/1169 in 30 s): 2000 halves its misses
(fps 100 -> ~160) and v2 called that "effective" (at most half of thr's share). Third version (below): "effective" only
with the misses gone; a meaningful drop with misses left is "partial" and steps up whatever the base.

### Design, second and third version (`xe_slpcboost.h` `XeDispAdapt`, `xeDispAdaptMiss`, `xeDispAdaptJudge`, `xeDispAdaptTick`; `xe_core.cpp` `dispAdaptCfg`)

The adaptive trigger has its own lease next to the existing one; the GuC gets the highest of `slpc_min`, a
`slpc_boost` lease, the idle-exit lease and the adaptive lease, clamped to [RPn, `slpc_max`] as before. The idle-exit
trigger keeps the existing lease and is unchanged; misses while it runs are only counted (`idle_misses`).

- **Steps.** `step0` (0 = the midpoint of max(RPe, `slpc_min`) and the top, rounded down to 50 MHz: 2000 on the B580),
  `step1` (0 = the midpoint of step0 and the top: 2400), the top (`disp_boost_mhz`, 0 = RP0 or `slpc_max`); `adapt 2`
  uses the top only. A lease starts at step0. Misses in the 20 ms after a step change are not judged (frames already
  running at the old clock).
- **Fast step up** only on four judged misses within 150 ms (>= ~27/s: cab12-web at 2000 has 30/s). Pairs and
  triples do not step up: stray misses at a step that is enough (cab12-web at 2400) stay there, and single video
  misses at ~3/s make four within 150 ms about once in 40 s.
- **Epoch and verdict.** base = the unboosted miss rate per `disp_boost_eval_ms` (W, now 1 s) over up to 3 W before
  the lease (since the last lease ended, at least W; a ring of 64 miss times, and their own span when it is full): one W
  of a ~4/s stream is too noisy (a 1 s window of 13 misses kept a simulated video lease up for a minute). An epoch is W
  of boosted time at the current step (a step change starts a new one); a lease that ends at the lowest step and starts
  again within W carries its epoch on, so sparse misses that end a lease between them still reach a verdict. A stream
  (a second miss) gets `sustain_ms` leases so that its misses fall under them. At each full epoch, at any step:
  - **ineffective** (no meaningful drop): misses > `eff_pct`% of base; with base < 12 (small, noisy counts, as video at
    ~4/s) already at `eff_pct`/2 %; at least 2, and 3 while base < 3. The lease ends; hold-off 2 s doubling to 30 s;
    misses in it feed the next base. With base < 3 (unknown) the first such verdict is **inconclusive**: a measuring
    hold-off of up to W that ends as soon as 8 misses came (blur: ~100 ms), base then their rate per W, and the next
    lease resumes at the step it was on. Below the top with >= 8 misses: once per lease straight to the top first.
  - **effective** (third version: the misses are gone): at most 3 a second and half of thr (2 while base < 3), at
    least 1. Proven (sustain); with base >= 12 the failures are forgotten.
  - **partial** (a meaningful drop, misses left), any base: proven, one step up; with only a few left (at most twice
    the cleared count: a stray burst at a step that is enough) on the second such epoch in a row.
  - With base >= 12 the ineffective verdict comes as soon as the epoch's misses reach thr (58/s video: ~0.5 s).
  - A lone miss (base 1, nothing more) gets no verdict: its 200 ms lease just ends.
- **Sustain and step down.** At the lowest step a proven lease lasts `sustain_ms` after its last miss; above it the
  lease steps down after `disp_boost_down_ms` without a pair of misses, never before the step's first verdict; more than
  twice the cleared count of misses at the lower step take it straight back up. A step-down undone by the lower step's
  first two verdicts (or a proven lease started again within 300 ms) doubles that step's wait, up to 8x.
- 5 s without misses forgets the hold-off; `disp_boost=0`, `disp_boost_misses=0`, `disp_boost_adapt=0`, sleep end the
  lease at once. NMXAccel is unchanged.

### Knobs (root writes; defaults)

| Name | What |
|---|---|
| `debug.intelxe.disp_boost_misses` | 1 (was 0): the miss trigger on |
| `debug.intelxe.disp_boost_adapt` | 1 adaptive, stepped (default); 2 adaptive, the top only; 0 the plain lease |
| `debug.intelxe.disp_boost_ms` | 200: a lone miss's lease (adaptive), the lease (plain) |
| `debug.intelxe.disp_boost_mhz` | 0 = RP0 / `slpc_max`: the top step (adaptive), the floor (plain and idle exit) |
| `debug.intelxe.disp_boost_step0_mhz`, `_step1_mhz` | 0 = the midpoints above |
| `debug.intelxe.disp_boost_eff_pct` | 50 (1-100) |
| `debug.intelxe.disp_boost_eval_ms` | 1000 (100-5000): the epoch and the pre-boost window |
| `debug.intelxe.disp_boost_sustain_ms` | 500 (10-5000) |
| `debug.intelxe.disp_boost_down_ms` | 1000 (50-10000) |
| `debug.intelxe.disp_boost_hold_ms`, `_hold_max_ms` | 2000 (100-60000), 30000 (100-600000) |

`debug.intelxe.disp_boost_stats` keeps its pairs and adds, on the same line: `adapt`, `steps` (the floors now),
`a_active step a_floor_mhz proven base thr`, `a_grants a_renewals a_settle carried stepups stepdowns downfails downshift`
(per step), `effective partial ineffective inconclusive tops epoch_ms epoch_misses` (verdicts, one per epoch; the
running epoch), `held hold_left_ms holdfails hold_total_ms`, `idle_misses a_expiries a_sleepends a_switchoffs
quiet_resets`, `step0_ms step1_ms step2_ms a_boosted_ms` (time at each step) and the knobs. `boosted_ms` stays the
idle-exit (or plain) lease's time.

### Host test (`kernel/IntelXe/tests/dispboost_test.cpp`, sections 9-15)

The rules one by one, then workloads simulated in 1 ms ticks: the GT follows the GuC's minimum 10 ms later, misses per
second from the clock (cab12-web: 80/s at 1200, 45 at 1800, 30 at 2000, none from 2400), the timer at `xeBoostNextNs`.
Third version (16 Nov, night):

| Workload | adaptive | plain trigger (RP0, 200 ms) |
|---|---|---|
| blur like cab12-web, 20 s | 179.2 fps, 0 at RP0, no hold-off | 175.3 fps, 18.8 s at RP0 |
| the same + a stray pair at 2400 every 3 s, 30 s | 179.1 fps, 0 at RP0 | |
| **the v2 B580 case**: 2000 halves the misses (80 -> 40/s; also -> 20/s), 2400 clears them (0.5/s), Poisson, 5 seeds each | 178.0-178.8 fps, settles at 2400, RP0 0 of 30 s | |
| the same, evenly spread 20/s at 2000 (no fast step-up) | 178.6 fps, settles at 2400 (1 s at RP0 once) | |
| heavier blur (needs RP0) | 178.2 fps, held at RP0 | |
| lighter blur (2000 is enough) | 179.7 fps, only 2000 | |
| blur, Poisson + 1.5/s stray at 2400 (5 seeds) | 177.3-177.8 fps, RP0 0-1 s of 30, one ~100 ms measuring hold-off | |
| HEVC10 as measured: 4.1/s unboosted, 2.8/s boosted, 180 s (5 seeds) | 6.8-13.1% boosted, 9 ineffective verdicts | 51% |
| video, 58 misses/s whatever the clock, 60 s | 4.6 s boosted | 60 s |
| idle desktop / a stray miss every 2.5 s | no lease / one 200 ms lease each | |
| idle-exit lease | RP0 for 400 ms as before; misses under it start nothing; a hold-off does not stop it | |

The model's fps is 180 minus the misses a second; the B580 decides (test plan in the stage README:
`~/hackintosh/work/dispadapt-stage`).
