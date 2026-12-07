# Kernel extensions

## IntelXe/ — GPU core (`io.github.yusufklncc.IntelXe`, IntelXe.kext)

A plain IOKit kext, without Lilu, for the Arc B580 (Battlemage BMG-G21, `8086:e20b`), since 0.1.4 the Arc B570
(the same chip with fewer Xe-cores, `8086:e20c`) and since 2026-11-13 the Arc Pro B60 and Pro B50 (the G21 workstation
cards, `8086:e211`, `8086:e212`); the last three are untested on hardware. BMG-G31 (Arc Pro B70, `8086:e220`-`e223`) is
matched in a personality of its own and refused at start unless the tester boot-arg `-intelxe_allow_g31` is set. It
follows Linux `drivers/gpu/drm/xe` closely.

- **Platforms:** `xe_platform.h`/`xe_platform.cpp` hold one descriptor per device-ID list, as Linux `xe_pci.c` does (IP
  versions, flags, engine mask, WOPCM, PAT entries, MOCS index, firmware names). Start looks the device up once and
  logs it (`IntelXe: 8086:e20b: BMG-G21, graphics 20.01, media 13.01, discrete`); only BMG-G21 is supported, every
  other entry stops start with one log line. The Battlemage constants of the code read the descriptor. Design and what
  the other families need: [DESIGN-platforms.md](../docs/design/DESIGN-platforms.md).

- **Bring-up:**
  - pcode init status, forcewake;
  - PAT/MOCS tables (xe2), GT and engine workarounds and tunings;
  - GuC 70.72.1 load with ADS, CT, SLPC and GuC RC;
  - golden contexts per engine class;
  - MSI interrupts;
  - media GT (VCS0/VCS2, VECS) with its own GuC, HuC 8.2.10 authentication and media SLPC.
- **Memory:**
  - VRAM buddy allocator (drm_buddy style) and GGTT range allocator;
  - 5-level PPGTT with 64 KB and 2 MB/1 GB leaves;
  - a CPU-visible BAR2 window, with buffers spilling to system memory when it is full;
  - userptr, including read-only imports.
- **uAPI:** the xe uAPI that Mesa's ANV uses (`uapi/xe_drm.h`), over an IOUserClient (`IOAccelIntelXeClient`):
  - queries, GEM create/mmap (the `GEM_CREATE` extension chain checked as `xe_bo.c` does, in `xe_uapi_args.cpp`),
    VM bind (async), exec queues on GuC submission;
  - DRM syncobjs (binary and timeline);
  - user fences: `DRM_XE_SYNC_TYPE_USER_FENCE` on exec (written by the ring after the batch) and VM_BIND (written once
    the bind's fence signals), and `DRM_IOCTL_XE_WAIT_USER_FENCE`, as Intel's compute runtime uses them.
  - `uapi/intelxe_drm.h` adds IOSurface implicit fences (the dma-resv model) and scan-out pinning for the display side.
- **Robustness:** job watchdog / TDR, GT reset, shutdown quiesce, sleep/wake (`intelxePowerEvent`); an engine and
  fault-register dump in the G2H log when the GuC resets a context or a job never starts, with the BO moves, TLB
  invalidations and the faulting VM's last unbind/remap/bind.
- **Direct submission** (`debug.intelxe.direct`; 0.1.4: opt-in, default 0; in this tree since 12 Nov: on once the device is
  up, `-intelxe_nodirect` keeps it off): an application's render or compute queue keeps an
  armed slot on its ring, so a job starts without a GuC round trip ([design](../docs/design/DESIGN-direct-submission.md)).
- **Settings and readings:** the GPU power profile and clock range from NVRAM (`intelxe-gpu-profile`,
  `intelxe-gpu-min-mhz`, `intelxe-gpu-max-mhz`, written by the app); `debug.intelxe.sensors` (GT clock, temperatures,
  and on BMG the card and package energy and average power from PMT telemetry as Linux xe_hwmon reads them, with
  implausible power windows refused and counted, then the card and package PL1/PL2 and the card's I1 read through the
  pcode mailbox as xe_hwmon reads them, read only; readable by anyone); `debug.intelxe.sensors_raw` (the same sample as
  `struct intelxe_sensors`, `uapi/intelxe_sensors.h`: MHz, degrees, microjoules, milliwatts, a timestamp; version 2
  adds per-engine busy and total ticks from the GuC's engine activity statistics, `xe_engact.h`; what Level Zero
  sysman reads through xemac; both sysctls sample under `gDevLock` and write telemetry/mailbox registers only on a GPU
  that is up); `debug.intelxe.slpc_min` / `slpc_max` (root: the GT clock floor and ceiling, live: sent to the GuC at
  once, clamped to RPn..RP0, kept for every SLPC start; Level Zero's `zesFrequencySetRange`); `debug.intelxe.jobtime` (each job's stages in GPU timestamps, off by default).
- **Display boost** (`debug.intelxe.disp_boost`, on by default; `-intelxe_nodispboost` keeps it off): the first frame
  NMXAccel presents after 250 ms of a quiet display (`debug.nmxaccel_idle_boost_ms`) asks for a lease on the GT's minimum
  clock (`debug.intelxe.disp_boost_idle_ms`, 400 ms), so a window started after idle does not wait for SLPC's ramp. The
  miss trigger (a lease while frames are still running at the vblank they were due at, as i915 boosts after a missed
  vblank) is on with adaptive rules (`debug.intelxe.disp_boost_misses` 1, `disp_boost_adapt` 1, since 16 Nov): it
  starts at a mid floor and steps up only while misses go on, keeps the lease while it works, steps down after a quiet
  second, and backs off (2 s, doubling to 30 s) where boosting does not reduce the misses, as in video
  (`disp_boost_adapt` 0: the plain lease of 14 Nov; `disp_boost_misses` 0: no miss trigger); counters in
  `debug.intelxe.disp_boost_stats` ([design](../docs/design/DESIGN-display-boost.md)).
- **PCIe ASPM (experimental, untested, off unless written):** `xe_aspm.cpp`, the checks in `xe_aspm.h`.
  - `sysctl debug.intelxe.aspm` (anyone): every link between the GPU function and its root port (on the B580: the
    card's switch downstream port <-> GPU, and root port <-> the card's switch upstream port), each end's Link
    Capabilities (ASPM support, L0s/L1 exit latency), Link Control (ASPM, Common Clock, CLKREQ#), Link Status (speed,
    width, slot clock), Device Capabilities (acceptable latencies, RBER) and L1 PM Substates, whether L1 passes the
    checks, the endpoints below the path, and the last change made.
  - `sudo sysctl debug.intelxe.aspm_l1=1`: ASPM L1 on every link of the path, only if every link passes Linux
    `drivers/pci/pcie/aspm.c`'s rules (L1 in both ends' Link Capabilities, no pre-1.1 function, Common Clock configured
    where the slot clock is shared, each endpoint's acceptable L1 latency against the link's exit latency plus 1 us per
    link); otherwise nothing changes and the reason is in the report and the log. `=0`: ASPM off on the path. `=-1`
    (default): leave the links alone (what was changed stays until a reboot). Changes go through
    `IOPCIDevice::setASPMState`, upstream end first to enable and downstream end first to disable, the root port's
    link first to enable and the GPU's link first to disable; L1 substates are not enabled (IOPCIFamily clears their
    control registers on a link it changes). After a system wake the last 0 or 1 is applied again where the links lost
    it.

**Version:** since 0.1.2 the kext carries the number of the release that last rebuilt it (0.1.8 here). 0.1.0 to 0.1.3
shipped `rb7u` (renamed to IntelXe; tested on macOS 26.7.1); 0.1.4 adds the B570's ID, the NVRAM settings, the sensors and job-timing sysctls, the engine dump and direct submission (the 9 Nov test build), and since 10 Nov in this tree the platform descriptors, user fences, the wider CAT-fault dump, the card and package power in `debug.intelxe.sensors` and the experimental, untested ASPM sysctls. `rb7u` is
`rb7t` (VRAM-shared IOSurfaces fixed at boot, purgeable BOs, shared BOs, external fds behind `debug.intelxe.fds`)
plus `rb7u` (macOS 26 starts drivers while the card is still leaving its reset: wait for config space, read the VRAM
size again). The earlier steps, each a separate patch in the development tree:

| Step | What |
|---|---|
| `ph` | `pi` + IODMACommand-based DMA (VT-d ready) + `intelxePowerEvent` for IntelXeFB's sleep/wake save/restore |
| `pv` | **BAR window under pressure.** 32 MB of the 1 GB CPU-visible window is kept for page tables (a full window had made every VM_BIND fail with ENOMEM); one memory descriptor per CPU map (GEM_MMAP_OFFSET returns a cookie), so `IOConnectUnmapMemory64` finds and removes VRAM mappings (it never did); cheap eviction scans; `debug.intelxe.vram` (window, VRAM and system BOs per process) and window counters in `debug.intelxe.stats` |
| `pv2` | EXEC waits behind the VM's kernel fences (BO clears), as `xe_exec` waits on the VM resv KERNEL slot |
| `pv3` | a CPU map of a BO beyond a full window moves it to system memory (`boMoveSys`, xe's fault migrate to TT) instead of failing with ENOSPC |
| `sv1`-`sv7` | VRAM-shared IOSurfaces (`uapi/intelxe_surfvram_kabi.h`, the registry NMXAccel and the plugin use; on at boot with `intelxe_surfvram=2`, as the install guide sets it, otherwise off until `debug.intelxe.surfvram` is set) |

What is not done yet for the window: a BO the CPU has mapped never leaves it (an IOKit user mapping of a physical range
cannot be pointed elsewhere), so the window is first come, first served, with spills to system memory.

## IntelXeFB/ — display (`io.github.yusufklncc.IntelXeFB`, IntelXeFB.kext, class `IntelXeFramebuffer`)

An IOFramebuffer for the card's DisplayPort outputs (display IP 14.01, C20 PHYs).

- **Mode setup:**
  - takes over the mode the GOP lit;
  - reads EDID over DP AUX;
  - scaled modes through the pipe scaler;
  - the modes and refresh rates the monitor's EDID offers (all blocks, Linux's drm_edid parsing; 120 modes on the test
    monitor, the same rates as Windows);
  - Adaptive-Sync (VRR) with an LFC pacer.
- **Link:** retraining and a full modeset with C20 PLL programming (`IntelXeLink.cpp`).
- **Cursor:** hardware cursor.
- **Pipe gamma:** for IOPresentment.
- **Flips:** real flips from scan-out buffers pinned in VRAM.
- **Power:** sleep save/restore.
- **Boot-time arming:** at boot it matches from the AuxKC and arms acceleration in the kernel together with NMXAccel ("boot1"), with an NVRAM panic-loop guard (`intelxe-guard`).
- **Second display pipe (in this tree, implemented behind `-intelxefb_pipeb` / NVRAM `intelxefb-pipeb=1`, default off,
  untested: needs a second monitor):** connector scan over every port's AUX channel, pipe B lit for a DP sink
  (`IntelXeLink` `kEnableNew`, the arithmetic in `IntelXeDisplayPlan.h` with a host test in `tests/plan_test.cpp`), a second
  framebuffer `IntelXeFramebufferPipe` as head 1, published at IntelXeFB's start disconnected (`IntelXeFBConnected`) and
  connected when a sink lights pipe B, so a monitor is a connection change without a WindowServer restart (with
  `NVRMTiming` for NMXAGDC; NMXAccel's boot arm gives it a display pipe with `nmxheads=1`:
  [`DESIGN-multihead-accel.md`](../docs/design/DESIGN-multihead-accel.md)). `debug.intelxefb_pipeb` (knob
  only): 1 scan + light, 0 off, 2 scan.
  The dry run `sudo sysctl -n debug.intelxefb_pipeb_plan` is always there and only reads registers; the mode it plans
  for is `debug.intelxefb_pipeb_mode` (empty = pipe A's timing, `1920x1080@60`, `1920x1080@60n`, `edid`, with
  `:tc1`..`:tc4`/`:a` for the port). Design: [`docs/design/DESIGN-second-pipe.md`](../docs/design/DESIGN-second-pipe.md).

**Version:** the number of the release that last rebuilt it (0.1.8 here). 0.1.0 to 0.1.2 shipped v10m: boot1 + v9 + v10b (`intelxefbRunGated`: NMXAccel's pipe registration inside IOGraphics' gate order; detailed timings answered with their mode size) + v10c (boot-guard fix) + the later steps up to v10m (modes from the EDID). 0.1.3 added refresh rates above the firmware's mode, Adaptive-Sync modes on by default and the opt-in HiDPI modes (`intelxefb-hidpi`); 0.1.4 reads the user settings from NVRAM (`intelxefb-hwcursor`, `intelxefb-dpms`, `intelxefb-vrr-lfc`, `intelxefb-vrr-floor`).

Boot guard (`intelxe-guard` in NVRAM): after two accelerated boots in a row that end inside their first minute the next boots arm with
NMXAccel's safest settings (`IntelXeFBAccelSafe`); four in a row turn acceleration off for the next boots (`intelxe-accel-off`, until
`sudo nvram intelxe-accel-off=ok intelxe-guard=ok`; `nvram -d` leaves it in place on macOS 26). On macOS 26 WindowServer uses no display
without the accelerator's pipe, so IntelXeFB alone left the Apple logo on screen; from 0.1.5 IntelXe.kext reads the same values first
(`uapi/intelxe_bootguard.h`, shared with IntelXeFB and `IntelXe/tests/bootguard_test.cpp`) and on a held boot (also `-intelxe_noaccel`,
safe mode) gives the display to Apple's IONDRVFramebuffer on the firmware's surface before IntelXeFB and NMXAccel are offered the GPU, so a
held boot has an unaccelerated desktop to repair from (`sysctl debug.intelxe.bootguard`; NVRAM `intelxe-held-display=fb` or the boot-arg
`intelxe_helddisplay=1` keeps IntelXeFB instead; [`DESIGN-boot-guard-held-display.md`](../docs/design/DESIGN-boot-guard-held-display.md)). One such boot only makes
the next one try again: it may have been a power cut. On x86 macOS the kernel's NVRAM writes after boot stay in memory until a clean
shutdown (AppleEFINVRAM ignores the SYNCNOW keys, and calling `IODTNVRAM::sync()` from IntelXeFB's start hung the boot), so `install.sh`
adds a LaunchDaemon that writes the cleared guard with `nvram` once per boot; tested on the B580 with a power cut (5 Nov). Since v10c "healthy" needs WindowServer itself: its
IOFramebuffer server connection (opened by the process named WindowServer, the last time 45 s ago or more), steady VBL
clients, and for the accelerated stage at least 120 NMXAccel frame calls. Before, VBL clients and one frame call were
enough, and NMXAccel's display pipe provides both on its own: at a boot where WindowServer deadlocked before it started
the guard still cleared.

Scripts (`scripts/`):
- `intelxe-accel.sh`: arms WindowServer acceleration by hand, used by builds before boot1.
- `intelxefb-load.sh` + `io.github.yusufklncc.intelxefb.plist`: the LaunchDaemon loader for builds before boot1; a no-op with boot1.
- `install-boot1.sh` / `rollback-boot1.sh`: switch the installed kexts to boot1 and back. Paths inside them are those of the development machine.

Licence: `IntelXeFB.cpp` is derived from nullmoth's NMIntelFB/NVRMFB and is therefore PolyForm Noncommercial 1.0.0. `IntelXeLink.*`, `IntelXeEdid.*`, `IntelXeDisplayPlan.h`, `IntelXeFBPacing.h` and `tests/` are MIT. See `IntelXeFB/LICENSE`.

Host test of the second-pipe arithmetic: `cd kernel/IntelXeFB/tests && c++ -std=c++17 -Wall -Wextra -I.. -o plan_test plan_test.cpp ../IntelXeEdid.cpp && ./plan_test`.

Display pacing (`sysctl debug.intelxefb_pacing`, any user): what paces the VBL thread (vblank interrupt, polling timer,
VRR timer), the period, and since the last wake (or start) the vblank interrupts per pipe, the VBL thread's runs (from the
interrupt or the timer), the calls per VBL client (IOFramebuffer, NMXAccel's display pipe) with their on/off state, when
the clients and the flip completions came after the start of vblank, the falls back to polling and the VBL multiplier
IOGraphics was given. NMXAccel's side of a frame is `sysctl debug.nmxaccel_present_us`. Host test of the text:
`cd kernel/IntelXeFB/tests && c++ -std=c++17 -Wall -Wextra -Wconversion -Wsign-conversion -Werror -I.. -o pacing_test pacing_test.cpp && ./pacing_test`.

Present cost (presentcost, in this tree, untested on hardware, every switch off by default): `debug.intelxefb_flip_first=1`
completes the flip in flight before the VBL clients are called instead of after them (the "flip seen" latency of
`debug.intelxefb_pacing` shows the difference). In IntelXe.kext, `debug.intelxe.l2flush_us` times the L2 write-back
NMXAccel asks for before every flip (forcewake get, `XE2_GLOBAL_INVAL`, put; any write resets it) and
`debug.intelxe.l2flush_fw=1` takes the GT forcewake domain alone for it, as Linux's `xe_device_l2_flush` does
(`xe_device.c:1224`), instead of GT and render (`xe_l2flush.h`; host test `tests/l2flush_test.cpp`).

Completion latency (dispatchlat, in this tree, untested on hardware, every switch off by default): the interrupt keeps
0.1.7's plain `IOInterruptEventSource` unless the boot-arg `-intelxe_irqfilter` or NVRAM `intelxe-irqfilter=1` asks for
the filter source (read when the interrupt is first set up; `-intelxe_noirqfilter` wins over both). Only with the filter
source does `debug.intelxe.irq_wake=1` wake the waiters from the filter routine, before the work loop runs; without it
the value is kept, does nothing, and one log line says so. `debug.intelxe.sync_spin_us=N` (at most 1000) lets a syncobj
wait that would sleep poll its queue seqnos for up to N us. `debug.intelxe.waitlat_stats` (also in `debug.intelxe.dump`)
names the interrupt source and counts the filter's runs, its wakeups and the polls (`xe_waitlat.h`; host test
`tests/waitlat_test.cpp`).

GGTT write ordering (ggttwa, shipped in 0.1.8, ON by default as in Linux): Wa_22019338487 on graphics
20.01 (BMG-G21), `xe_ggtt.c:184-215`: after every 1100 CPU writes of GGTT entries, a dummy write of 0 to the primary GT's
read-only `GMD_ID` (0xd8c), so the gunit completes the entry writes before it takes more. One counter for the GGTT, under
one spinlock: IntelXe's own entries (`ggttMap`, `ggttMapVram`, `ggttClear`) and IntelXeFB's (slots, cursor, home surface,
pipe B, the resume rewrite), which go through IntelXe.kext's `intelxeGgttPteWriter`. The rule comes from `GMD_ID`, so a
G31 that reads 20.02 does not get it, as in Linux. `debug.intelxe.ggtt_wa=0` (or the boot-arg `-intelxe_noggttwa`) turns
it off for A/B tests; `debug.intelxe.stats` counts the entry writes and the dummy writes (`xe_ggttwa.h`; host test
`tests/ggttwa_test.cpp`). Linux's 2133 MHz MERT cap of the same workaround lasts only from each GuC PC start to
`xe_gt_sanitize_freq` and is not applied (`xe_core.cpp`, SLPC knobs).

Plane scaler order (issue #10 work, in this tree, untested on hardware): a mode change that turns the plane scaler off
detaches it before the plane is armed, as through 0.1.7. `debug.intelxefb_scaler_late_detach=1` (or the boot-arg
`intelxefb_scaler_late_detach=1`) detaches it after the arm, as Linux does (`commit_pipe_post_planes`); that order is
also taken whenever `intelxefb_gpuscale=1` (`IntelXeFBScale.h`; host test `IntelXeFB/tests/scale_test.cpp`).

Workaround audit (waaudit, shipped in 0.1.8 and run on the B580 6-7 Dec; `docs/design/DESIGN-wa-audit.md`): every Linux xe
workaround and tuning for BMG checked against IntelXe/IntelXeFB. Added: Wa_14019789679 (SVG state in the golden render
context), the WMTP-fuse CS_CHICKEN1 LRI, Wa_16023588340's suspend half (`debug.intelxe.wa_skip` bits 0-2 leave them out,
boot-arg `intelxe_wa_skip=N`; default 0 = all on), Wa_22021048059 on the second pipe's power well
(`debug.intelxefb_wa_skip` bit 0). `debug.intelxe.default_lrc=1` (boot-arg `-intelxe_default_lrc`) starts render contexts
from the golden image as Linux does (off by default until tested). Host test `tests/waaudit_test.cpp`.

GPGPU preemption level (catpatch, 0.1.8; the `MEMORY_CAT_ERROR` fix, `docs/design/DESIGN-cat-fault.md`):
`debug.intelxe.gpgpu_preempt` sets the level at which the GuC may switch a render context's compute work out for
another queue, written to `CS_CHICKEN1` by an `MI_LOAD_REGISTER_IMM` in the ring before every render batch (IntelXe's
contexts start without a saved image, so there is no `CTX_CS_CHICKEN1` dword to set as Linux's
`xe_lrc_set_gpgpu_preemption_level` does). 3 = command (default): compute is switched out only at command boundaries.
2 = thread-group (Mesa ANV's own choice), 1 = mid-thread (refused when the WMTP fuse is set), 0 = nothing written, so
a context keeps the level it last had (the hardware's mid-thread). Why 3: below command level, compute switched out
for a client that draws all the time (WindowServer, a browser) faulted with a GuC `MEMORY_CAT_ERROR`; with the
reproducer (the first Geekbench 7 OpenCL run after boot, Safari open) level 0 faulted in 4 of 5 boots, level 2 in 3 of
8, level 3 in 0 of 9, and 0.1.8 in 0 of 12. Why thread-group faults too is open (a missing system routine, STATE_SIP,
explains mid-thread only). Linux's debugfs knob is `gpgpu_preemption_level` (`xe_gt_debugfs.c`);
`debug.intelxe.ctxpreempt` and the CAT dump read the level back from a saved context image. `xe_preempt.h`; host test
`tests/preempt_test.cpp`.

EDID re-detection on a DP hotplug (edidhpd, in this tree, untested on hardware): a long HPD pulse on the panel's port runs
Linux's full detection (`intel_dp_detect`: the sink's DPCD, the link state with a retrain if needed, the EDID again),
then `intel_ddi_hotplug`'s retries (5 x 1 s on a Type-C port). Two complete, identical EDID reads that differ from the one
in use rebuild the mode list, the EDID handed to IODisplay and `IOFBTimingRange` inside IOGraphics' gates (the running
timing stays valid) and raise the connect interrupt, so WindowServer reads the modes again (a monitor that was in standby
at boot gets its 180 Hz mode back when it wakes). A sink found outside D0 (DPCD 0x600) is put in D0 before the retrain,
as Linux's modeset does. A monitor that was off when the driver started (no AUX answered, the fixed mode table) is
found at its long pulse: the port's own AUX channel is asked again, and the first EDID replaces the fixed table (the link
the firmware trained is retrained only if its status says so). `sudo sysctl -n debug.intelxefb_edidinfo` shows the state; test knobs (root only):
`debug.intelxefb_edid_reprobe=1` (re-read now) and `debug.intelxefb_edid_test_drop_displayid=1` (re-reads lose the
DisplayID block, as the G5's standby EDID). Host test: `cd kernel/IntelXeFB/tests && c++ -std=c++17 -Wall -Wextra -I..
-o edidhpd_test edidhpd_test.cpp ../IntelXeEdid.cpp && ./edidhpd_test`.

Variable refresh window (vrrfix, shipped in 0.1.8): in a *Variable* mode the Adaptive-Sync window stays the mode's
[vmin, vmax] while VRR runs, as Linux keeps it (flipline = vmin; flipline/vmin/vmax change only with VRR off), and every
flip pushes, so a ready frame reaches the panel within the panel's shortest frame. Until 0.1.8 CoreDisplay's
per-transaction window went into TRANS_VRR_FLIPLINE/VMAX on the running timing generator and, without one, the cadence
pacer rewrote FLIPLINE at every frame: a ready frame could wait for up to vmax (Variable: 4-49 fps in the smoothness
test, a fixed 180 Hz: 180). `debug.intelxefb_vrr_window` (root): 0 = the mode's window (default), 1 = CoreDisplay's
longest frame into VMAX only, 2 = the old behaviour. A fixed mode with VRR forced on (`debug.intelxefb_vrr=1`) keeps the
pacer. `sudo sysctl -n debug.intelxefb_vrrinfo` ends with the policy and the last window CoreDisplay asked for;
`scripts/vrrlog.py` decodes `sysctl -b debug.intelxefb_vrrlog` (frame lengths, flip latencies, the windows asked for).
`IntelXeFBVrrWindow.h` is MIT. Host test: `cd kernel/IntelXeFB/tests && c++ -std=c++17 -Wall -Wextra -Wconversion
-Wsign-conversion -I.. -o vrrwindow_test vrrwindow_test.cpp && ./vrrwindow_test`.

VRR frame timing (vrrpace, 0.1.8, run on the B580 6-7 Dec: 180 fps with *Variable*, 0 of 913 frames late in IntelXe
Manager's smoothness test, against 20-54 fps before): each frame's VRR time stamp travels with the frame's
transaction completion, as in Apple's drivers, instead of reaching CoreDisplay as a stamp event of its own, which
confused its matching of shown frames. `debug.intelxefb_vrr_stamp`: 0 = no VRR time stamps, 1 = one per frame start to
the display pipe (CoreDisplay; 0.1.7), 2 = one per flip, after its completion, 3 = every frame start to NMXAccel only,
carried on the transaction completions (default). `debug.nmxaccel_vrr_txn` (NMXAccel): 0 = completions carry no VRR
words, 1 = the last stamp's frame start, earliest and latest time (default), 2 = also its frame start as the
completion time. `sudo sysctl debug.intelxefb_vrr_stamp=1 debug.nmxaccel_vrr_txn=0` restores 0.1.7's timing for
comparison; `debug.nmxaccel_vrr_txn_filled` and `_stale` count the completions given the words and those left alone.
The other vrrpace switches stay off by default: under VRR the VBL clients
(IOFramebuffer, NMXAccel's display pipe) stamp the time of each call as the vblank, so the phase of the calls is the
phase WindowServer believes in. `debug.intelxefb_vrr_vbl=3` re-anchors the steady tick at each frame start (a frame start
gets its own call, an idle panel keeps the tick from its last frame); 1 (default) is the free-running tick as before.
`debug.intelxefb_vrr_stamp_late=1` sends a frame's VRR time stamp after the completion of the flip that latched at it.
With `debug.intelxefb_vrr_stamp` 1 or 2, WindowServer (SkyLight) hands each stamp to the same handler as transaction
completions, with present time 0 and a present id CoreDisplay leaves unset; only fields 0-2 of a stamp reach
CoreDisplay (`IntelXeFBVrrVbl.h`).
`debug.intelxefb_pacing` adds, under VRR, the calls at frame starts and at ticks, their intervals, the age of the last
frame start at each call, per-second VBL calls / panel frames / flips (last and busiest second), the display pipe's
next-vblank period and the stamps; `debug.intelxefb_vrr_stats_reset=1` starts those over. `IntelXeFBVrrVbl.h` is MIT.
Host test: `cd kernel/IntelXeFB/tests && c++ -std=c++17 -Wall -Wextra -Wconversion -Wsign-conversion -Werror -I.. -o
vrrvbl_test vrrvbl_test.cpp && ./vrrvbl_test`.

## HybridPM/ — CPU clocks for hybrid Intel CPUs (`io.github.yusufklncc.HybridPM`, HybridPM.kext)

A Lilu plugin, separate from the GPU driver, for Alder Lake / Raptor Lake CPUs (12th to 14th generation Core with P- and
E-cores). macOS's XCPM writes the P-cores' HWP request in 100 MHz units where they count 78.741 MHz, and pins busy cores
to low clocks; HybridPM converts the request and lets the hardware pick each core's clock. On the test machine's
i7-14700K one thread went from ~55 to 128 M iterations/s and Geekbench's GPU scores rose about a third (the driver's
CPU work per command buffer runs faster). `efi.sh` and the app add it below Lilu at stage 4 when the CPU needs it.
Details, controls and `hpmstat`: [HybridPM/README.md](HybridPM/README.md).
Built by `kernel/HybridPM/build.py` (MacKernelSDK and Lilu's headers).

## Building

```sh
firmware/fetch.sh                                   # GuC/HuC blobs (not in git)
git clone https://github.com/acidanthera/MacKernelSDK external/MacKernelSDK   # or MACKERNELSDK=/path
python3 kernel/IntelXe/build.py                        # -> build/IntelXe.kext, build/IntelXeFB.kext
python3 kernel/IntelXe/build.py --debug                # -O0, INTELXE_DEBUG=1 (destructive bring-up steps, batch dumps)
python3 kernel/IntelXe/build.py --only IntelXe --output /tmp/k
python3 kernel/HybridPM/build.py --lilu /path/to/Lilu.kext   # -> build/HybridPM/HybridPM.kext, hpmstat
```

Built on an Apple Silicon Mac with the Command Line Tools (x86_64 kext target).

Host tests (no GPU, any Mac), from `kernel/IntelXe/tests/`:

```sh
c++ -std=c++17 -Wall -Wextra -I.. -o platform_test platform_test.cpp ../xe_platform.cpp && ./platform_test
c++ -std=c++17 -Wall -Wextra -I.. -o uapi_test uapi_test.cpp ../xe_uapi_args.cpp && ./uapi_test
c++ -std=c++17 -Wall -Wextra -I.. -o pmt_test pmt_test.cpp ../xe_platform.cpp && ./pmt_test
c++ -std=c++17 -Wall -Wextra -I.. -o aspm_test aspm_test.cpp && ./aspm_test
c++ -std=c++17 -Wall -Wextra -I.. -o pcode_test pcode_test.cpp ../xe_platform.cpp && ./pcode_test
c++ -std=c++17 -Wall -Wextra -I.. -o sensors_test sensors_test.cpp && ./sensors_test
c++ -std=c++17 -Wall -Wextra -I.. -o dispboost_test dispboost_test.cpp && ./dispboost_test
c++ -std=c++17 -Wall -Wextra -Werror -I.. -o l2flush_test l2flush_test.cpp && ./l2flush_test
```

`platform_test` checks the descriptor table against the constants the code used, XeProbe's former family table and
Linux's BMG id lists; `uapi_test` checks the sync, user-fence wait and `GEM_CREATE` extension argument handling against
Linux xe; `pmt_test` checks the BMG energy path (PMT offsets, GUID decode, field extraction, unit scaling, wrap
accumulation, average power, the power-window sanity guard); `pcode_test` checks the pcode mailbox protocol against a
fake pcode (write order, busy mailbox, timeout, error codes as Linux `xe_pcode.c`) and the power-limit units and report
text; `sensors_test` checks `debug.intelxe.sensors_raw`'s struct layout (`uapi/intelxe_sensors.h`), the sample built
from the registers, the energy meter and the limits, and that `debug.intelxe.sensors`' text made from that sample is
byte for byte the text before it existed (against a copy of the old code, every buffer length); `engact_test` checks the
GuC engine activity arithmetic (`xe_engact.h`) against a transcription of Linux `xe_guc_engine_activity.c`; `slpcboost_test`
checks the `slpc_boost` lease and the live `slpc_min`/`slpc_max` rules; `dispboost_test` checks the display boost lease
(`debug.intelxe.disp_boost`, [DESIGN-display-boost.md](../docs/design/DESIGN-display-boost.md): the miss streak, the floor,
renewal and expiry, the rate limit, the gates, sleep and switch-off; the adaptive miss trigger's rules one by one and
in simulated blur, video and idle workloads); `aspm_test` checks the ASPM path logic (latency decoding against Linux aspm.c, which links may take L1, the call
order for enabling and disabling, the report text). The GPU test for user fences is `user/tests/kernel/ufence.c`.
