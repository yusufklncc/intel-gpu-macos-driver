A fix release for the GPU, the display and the Metal driver: **GPU faults when another app frees GPU memory are much
rarer** (0.1.7's known issue: Geekbench OpenCL with Safari open; not gone yet, see Known issues), **web pages with heavy
background blur run smoothly**, **a monitor that was off at startup gets its full refresh rate and Variable refresh
back** when it is switched on, **the Memoji picker, the lock screen and Spotlight no longer crash** in the Metal driver,
and **B550 and other AMD boards get their SSDT-ARCOFF from the EFI tools**. Replace `IntelXe.kext` in the EFI when you
update.

> [!WARNING]
> Experimental. Tested on one machine with one GPU (Arc B580); the Arc B570 works by a user's report (issue #1); the
> Pro B60 and Pro B50 are supported but untested. Not signed by Apple; needs relaxed SIP/AMFI and OpenCore. Keep a USB stick with a working EFI before
> installing.

> [!NOTE]
> Developed with AI assistance: the code was written by Anthropic's Claude Opus 5.5 (High effort level) under the
> direction of the maintainer, who tests every build on the real hardware.

### Highlights

- **Far fewer GPU faults when another app frees GPU memory.** In 0.1.7, with Safari open (even in the background), a
  heavy OpenCL program such as Geekbench 7 OpenCL could fail with a GPU fault (`MEMORY_CAT_ERROR`). The cause was not
  Safari's own work: when an app frees GPU memory, the driver tells the GPU to drop its cached address translations
  (a TLB invalidation). It asked for the "heavy" kind, which on this GPU stalls every engine until all work in flight
  has settled, and the GPU firmware then reset the other app's running compute work about 27 microseconds later. Where
  the freed memory already waits for the freeing app's own GPU work to finish, the driver now uses the "light" kind,
  which only drops the translations; the memory still goes back only after that work has ended. It also asks the
  firmware for the fault type (as Linux does) and returns video memory only after its clearing has finished. On the
  B580: 17 of 17 runs without a fault (Safari open, and a reproducer that frees memory while Geekbench runs), against
  faults in 5 of 6 runs with Safari open before. Later runs still met a rarer fault of another kind (Known issues).
- **Smooth heavy blur.** Pages with large blurred backgrounds (frosted-glass themes, translucent panels) asked more of
  the GPU than its clock gave them at the speed the power manager chose, so frames were missed. The display boost now
  adapts to how many frames are missed: it raises the GPU clock in steps (2000 MHz, 2400 MHz, the top), checks whether
  the misses stop, and when a higher clock does not help it waits before it tries again (2 seconds, doubling up to
  30). On the B580 a page with heavy backdrop blur went from about 90 to 173-177 frames per second at 180 Hz. Video
  playback and an idle desktop are unchanged.
- **A monitor that was off at startup.** When the Mac starts while the monitor is off or in standby, the display
  driver could not read the monitor's description (EDID) and kept a fixed list of modes: 165 Hz at most and no Variable
  refresh. `IntelXeFB.kext` now reads the EDID again when the monitor wakes up (a long hotplug pulse), rebuilds the
  mode list and Variable refresh, and tells macOS, so 180 Hz and Variable refresh come back without a restart.
- **Metal driver fixes from nullmoth 3.0 and 3.1.** The Memoji picker and the lock screen could crash in Apple's VFX:
  some of its ray-tracing kernels could not be built, and VFX then divided by a thread count of zero. The shader
  translator now builds them (10 kernels that were refused before). System Settings > Displays opens faster (the
  driver keeps the translator's answer for each shader library instead of asking again), WindowServer marks
  each surface once per command buffer instead of once per use, and video that converts frames through VideoToolbox no
  longer scans the conversion kernel again for every frame, so the desktop and video playback cost WindowServer less.
- **Spotlight no longer crashes in the shader cache.** Turning a cache path into a file name could raise an exception
  (a name with a character that has no file-system form), and it took Spotlight down while it loaded Metal
  Performance Shaders kernels. Such a cache entry is now simply not stored, and the log names the character.
- **B550 and other AMD boards: the three-level SSDT-ARCOFF.** Where the board's ACPI tables name only the PCIe root
  port and not the card's own upstream port (AMD B550, issue #1), `efi.sh`, `IntelXe-EFI.ps1` and IntelXe Manager
  (macOS and Windows) could not adapt `SSDT-ARCOFF` and left it out. They now name the root port and declare the
  upstream port in the table (three levels instead of two), byte for byte the table iasl builds; IntelXe Manager's EFI
  page shows the port as a PCI bridge under its root port. The guide explains it, and that System Information's
  "Gen1 x1" for the GPU is the link inside the card's own switch (the slot's link is in the diagnostics report's
  summary).
- **Camera previews in the Metal driver.** The Metal driver refused the two 4:2:2 pixel formats CoreVideo hands camera
  frames to Metal in (`GBGR422`, `BGRG422`), so a camera preview drawn through Metal stayed black. It now makes them as
  nullmoth does: a texture holding the decoded colours, filled by the CPU or by a small GPU conversion pass. On by
  default; `NVMTL_YUV422=0` in `/Library/GPUBundles/nvmtl/nvrm610.conf` turns it off. Checked on the build Mac (host
  test; the GPU test passes on Apple's own driver); not yet run on the B580.

### Packages

| File | For | Unpack on |
|---|---|---|
| `IntelXe-Manager-0.1.8.zip` | the IntelXe Manager app (macOS 15 or later; its EFI page shows the three-level SSDT-ARCOFF) | macOS |
| `IntelXeManager-0.1.8-win-x64.zip` | IntelXe Manager for Windows: stages 2 and 4 from Windows, a check of the PC, the setup steps, reports (now with the three-level SSDT-ARCOFF, AMD CPUs and virtual machines) | Windows 10 or 11 (x64) |
| `intel-gpu-macos-driver-0.1.8-tahoe.zip` | macOS 26 Tahoe | macOS |
| `intel-gpu-macos-driver-0.1.8-sequoia.zip` | macOS 15 Sequoia (same sources; not re-tested on Sequoia) | macOS |
| `intel-gpu-macos-driver-0.1.8-efi.zip` | the OpenCore pieces: `IntelXe.kext`, `SSDT-ARCOFF`, `HybridPM.kext` (optional), `IntelXe-EFI.ps1` and `efi-rules.json` | any system |
| `intel-gpu-macos-driver-0.1.8-zink-gl.zip` | optional: OpenGL through Mesa's Zink (0.1.5's binaries; it uses the installed ANV) | macOS |
| `intel-gpu-macos-driver-0.1.8-vulkan.zip` | optional, experimental: Vulkan for Wine (0.1.5's binaries) | macOS |
| `xe-probe-stick-0.1.0.img.zip` | optional, experimental: the Xe probe stick's image, for Intel GPUs the driver does not support yet (the same image as since 0.1.5) | write it to a USB stick |

Rebuilt for 0.1.8: `IntelXe.kext`, `IntelXeFB.kext`, the Metal driver (both copies) and the shader translator (nullmoth
3.0/3.1, the Spotlight fix), Mesa's Vulkan driver (patch `0110`, Chromium's GPU sandbox), `NMXAccel.kext` (new
diagnostics, an opt-in present switch), `HybridPM.kext` (Lunar Lake, PR #13), IntelXe Manager (macOS and Windows: the
three-level SSDT-ARCOFF and HybridPM for Core Ultra 200S/200V; macOS: the report fixes; Windows: AMD CPUs and virtual
machines); `efi.sh` and `IntelXe-EFI.ps1` changed with it. The same files as in 0.1.7: `NMXAGDC.kext`, the video
plug-ins, FFmpeg and `SSDT-ARCOFF.aml`; the system-volume copy now carries the video plug-ins and FFmpeg too, with their
install names rewritten (`SOURCES.md` in each package lists every binary and where it comes from).

Checksums: `intel-gpu-macos-driver-0.1.8.sha256`, signed with the project's key in
`intel-gpu-macos-driver-0.1.8.sha256.sig`; it lists the Windows app's zip and the probe stick's image too. Install
guide: `README-INSTALL.md` in each macOS package and
[in the repository](https://github.com/yusufklncc/intel-gpu-macos-driver/blob/v0.1.8/release/README-INSTALL.md)
(Turkish: `README-INSTALL.tr.md`).

### Upgrading from 0.1.7

1. Install the package (the app: *Download v0.1.8*, then *Install this package*; or `sudo ./install.sh --apply`). This
   installs the new `IntelXeFB.kext`, `NMXAccel.kext` and Metal driver.
2. **Replace `IntelXe.kext` in the EFI** before you restart: the app's EFI page or `sudo ./efi.sh --apply` on macOS;
   on Windows IntelXe Manager for Windows (EFI page, *IntelXe.kext and SSDT-ARCOFF (stage 4)*) or `IntelXe-EFI.ps1`;
   or by hand. Its `config.plist` entry stays as it is. The same step replaces `HybridPM.kext` where it is used. The
   GPU fault fix and the blur boost are in `IntelXe.kext`: with 0.1.7's left in the EFI, neither is there. On a B550
   or another board whose card port had no `SSDT-ARCOFF` before, the same step now adds the three-level table.
3. If you installed the system-volume copy for Safari, install this package's too (the app's Driver page, *Safari and
   WebKit*; or `sudo ./system-volume/ssv-install.sh --apply`). It carries this release's Metal driver fixes; until
   you install it, `install.sh` makes `NVMTLDriver.use-library` so that every process uses the `/Library` copy, and
   `ssv-install.sh --apply` removes that file again.
4. Restart.

From 0.1.6, take these steps, then 0.1.7's step 5 (clear the icon caches once after the restart). From 0.1.5 or
earlier, read the notes of each release in between too; from 0.1.4 or earlier, follow the guide's upgrade section
first.

### Fixed

- `IntelXe.kext`: GPU faults (`MEMORY_CAT_ERROR`) in a running OpenCL or compute program while another app freed GPU
  memory, most often with Safari open (0.1.7's known issue, above): much rarer, not gone (Known issues).
- `IntelXe.kext`: missed frames on pages with heavy background blur (above).
- `IntelXeFB.kext`: a monitor that was off or in standby at startup kept a fixed mode list without its top refresh
  rate and without Variable refresh (above).
- `IntelXeFB.kext`: with *Variable* refresh the desktop stuttered (0.1.7's known issue; 4 to 49 fps in IntelXe Manager's
  smoothness test, against 179.9 at a fixed 180 Hz). While Variable refresh runs, the panel's refresh window now stays
  the mode's own, as on Linux, so a finished frame reaches the panel within the panel's shortest frame; before, the
  driver rewrote the window for every frame and a ready frame could wait for up to the longest one. Built and
  host-tested; not yet confirmed on the B580 (Known issues).
- The diagnostics report (`tools/report`, IntelXe Manager's Report page): reports made with 0.1.4 to 0.1.7 marked
  nearly every step "timed out" and lost most of the driver's counters (a bug in the collector's time limit, not the
  GPU load). Fixed: the driver's counters are now read first, each with a 2-second limit, and a step is marked timed
  out only when it ran out of time. The frame-rate sample is taken while IntelXe Manager holds its progress animation
  still, so the app's own spinner is no longer counted as the desktop's redraw.
- The Metal driver: the Memoji picker and the lock screen crashed in VFX (ray-tracing kernels the translator refused);
  Spotlight crashed when a shader-cache path had no file-system form (issue #1, above).
- The Metal driver: a buffer is never copied into a multisample image (the copy is refused and logged), and a device
  refused while it is being created no longer crashes the process that lists the GPUs (nullmoth 3.0).
- Mesa's Vulkan driver: Chrome, Edge and other Chromium 157+ browsers had no GPU acceleration, because their GPU
  sandbox no longer lets Mesa create its shared-memory file in the temp folder; Mesa now creates it in the folder the
  sandbox allows (patch `0110`, issue #11).
- The Metal driver: camera previews through Metal stayed black (4:2:2 textures, above).
- The Metal driver's Metal 4 layer (still opt-in: `NVMTL_METAL4=1`): commit feedback handlers no longer crash the app,
  depth and stencil tests work in Metal 4 render passes, a pass split across command buffers keeps all its parts,
  acceleration structures are built, refitted, copied and compacted (before, a build was dropped and the other calls
  aborted the app) and bound through argument tables, and the tensor copies no longer abort the app. Host-tested
  (`user/tests/plugin/m4_host.m`) and run on Apple's own driver (`user/tests/metal/mtl4_e2e.m`); not yet run on the B580.
- `efi.sh`, `IntelXe-EFI.ps1` and IntelXe Manager: no `SSDT-ARCOFF` on boards whose card upstream port has no ACPI
  name (B550, issue #1, above). `efi.sh` also recognises our table when it is loaded but not in the EFI it writes to.
- IntelXe Manager, `ssv-install.sh --check` and the diagnostics report called a system-volume copy that is missing on
  the very macOS build it was installed for "removed by a macOS update". No update removed it: macOS started from a
  snapshot without it (the restart after `--apply` did not boot the snapshot it blessed, or the sealed one was booted
  again). They now say so and ask to install it again, then restart; between `--apply` and the restart
  `ssv-install.sh --check` says RESTART (exit 6) (issue #11).
- The Metal driver: with many windows open (WindowServer's composite often samples 15 to 50 shared surfaces in one
  frame), only the first 8 surfaces of a submission waited on the GPU for their writers; the others could be read while
  an app still drew them, and animated Electron and Chromium windows behind others flickered when another window came
  forward. A submission now tracks 64 surfaces inline and more on the heap, and the implicit-sync log line gives the
  peak per submission and the surfaces dropped. Thanks to `@yuanshuai2017` (PR #16). Not yet run on the B580.

### Other changes

- **Safari: hardware video decoding.** With the system-volume copy installed, Safari can decode AV1 and VP9 video (and
  H.264 and HEVC where no Apple hardware decoder can run) on the GPU through the driver's VideoToolbox plug-ins: the copy now carries them and FFmpeg inside the
  bundle (`Contents/Frameworks/nvmtl`, linked to each other there), where Safari's GPU process may load them, and the
  Metal driver loads them from there. Still an opt-in for WebKit:
  `sudo touch /Library/GPUBundles/nvmtl/intelxedec-webkit`, then restart Safari (remove the file to turn it off). IntelXe
  Manager and `ssv-install.sh --check` now call a system-volume copy without the decoders "another build than this
  package's"; install this package's copy. Thanks to `@yuanshuai2017` (PR #16), whose Safari 4K measurements showed
  it is worth doing. Not yet run on the B580.
- **Fetch-order fast path.** The framebuffer-fetch ordering analysis (`NVMTL_FETCH_OVERLAP`) proves a draw of
  axis-aligned quads that meet only at shared edges or corners (CoreAnimation's grids, glyphs, blur tiles) disjoint
  without testing its triangles pair by pair, and prunes the remaining tests in blocks of 16 (SSE2): 5 to 15 times
  faster on such draws in the host benchmark. The result is sound but not bit-exact with the old pair test (a few ulps
  of the margin at its edge, checked by the host tests). Thanks to `@yuanshuai2017` (PR #16).

- **HybridPM: Lunar Lake.** `HybridPM.kext` now supports Lunar Lake (Core Ultra 200V, model 0xBD): its P-cores count
  in 86.957 MHz units (Linux's `HYBRID_SCALING_FACTOR_LNL`), and its MSR reads are guarded with `_rdmsr_carefully`.
  Thanks to `@yuanshuai2017` (PR #13, tested on a Core Ultra 5 228V).
- **HybridPM in the EFI tools.** `efi.sh`, `IntelXe-EFI.ps1` and IntelXe Manager (macOS and Windows) left out
  `HybridPM.kext` on every Core Ultra. They now add it on Core Ultra 200S desktop CPUs (Arrow Lake) and 200V (Lunar
  Lake): by the CPU's model where they read the real one (Windows; macOS when OpenCore's `Cpuid1Data` does not replace
  it), otherwise by its name (Core Ultra 2xx with K, KF, F, T or no letter, and 2xxV). Other Core Ultra models are still
  left alone.
- **The Windows app.** The card check names the card it found (a Pro B50 was told about the B570), and the B570 shows
  as working by a user's report. An AMD CPU no longer blocks the setup steps other than building the EFI (the EFI
  builder makes EFIs for Intel CPUs only; with an EFI made another way the rest goes on). In a virtual machine the app
  says so (CPUID's hypervisor bit, the system's maker and model) and points to the guide's notes on virtual machines.
- **`efi.sh`: virtual machines.** With the GPU passed through to a VM, `SSDT-ARCOFF` is adapted to the VM's layout:
  the GPU named by QEMU (no level) or only its root port named (one level), byte for byte what iasl builds; with
  QEMU's ACPI PCI hotplug on, it adds no table and says which setting turns it off. The install guide and the site
  have a new section, *AMD CPUs and virtual machines* (issue #15).

### For developers

- TLB invalidations: `debug.intelxe.tlb_op` (for A/B tests only: bit 0 drops the cache flush, bit 1 forces the light
  kind everywhere, bit 2 forces the heavy kind everywhere, the old behaviour; 0 is the policy). The GuC opt-in
  `OPT_IN_FEATURE_EXT_CAT_ERR_TYPE` puts the fault type into the existing "G2H MEMORY_CAT_ERROR" log line. The
  reproducer `user/tests/metal/churnmtl.m` frees memory in a loop from a second process. Design and measurements:
  `docs/design/DESIGN-cat-fault.md`, section *tlblite*.
- The display boost: `debug.intelxe.disp_boost_adapt` (1, the default: the adaptive steps; 2, the top step only; 0,
  0.1.7's plain lease) and `debug.intelxe.disp_boost_misses` (1, the frame-miss trigger);
  `debug.intelxe.disp_boost_stats` shows the steps and verdicts. Host test `kernel/IntelXe/tests/dispboost_test.cpp`; design in `docs/design/DESIGN-display-boost.md`.
- The EDID on a hotplug: `debug.intelxefb_edidinfo` and `debug.intelxefb_hpdinfo` show what was read and when;
  writing `debug.intelxefb_edid_reprobe` runs the re-read now. Host test `kernel/IntelXeFB/tests/edidhpd_test.cpp`.
- Frame pacing (the 60 fps report in issue #1): `debug.intelxefb_pacing` says what paces `IntelXeFB.kext`'s vblank
  thread (the vblank interrupt, a polling timer or the Variable refresh timer), its period, and since the last wake the
  frames, interrupts, the thread's runs, the calls per vblank client and the VBL multiplier macOS was given;
  `debug.nmxaccel_present_us` (`NMXAccel.kext`) gives each stage of a presented frame in microseconds (count, average,
  maximum; any write resets it). The diagnostics report collects both, the vblank-miss counters and the thermal state
  (`pmset -g therm`). Neither changes how frames are paced. Host tests `kernel/IntelXeFB/tests/pacing_test.cpp` and
  `nullmoth/kexts/NVRM/accel/tests/nmx_present_stats_test.cpp`.
- Variable refresh: `debug.intelxefb_vrr_window` (0, the default: the mode's window while VRR runs; 1: CoreDisplay's
  longest frame into VMAX only; 2: the behaviour until 0.1.8). A fixed mode with VRR forced on keeps the cadence pacer.
  `sudo sysctl -n debug.intelxefb_vrrinfo` ends with the policy and the window CoreDisplay last asked for;
  `kernel/IntelXeFB/scripts/vrrlog.py` decodes the VRR log ring. Host test `kernel/IntelXeFB/tests/vrrwindow_test.cpp`;
  details in `kernel/README.md`.
- The report collector is version 4: the driver's counters are read first in one process with a 2-second limit per
  value (one that does not answer is marked `# name: no answer within 2 s` and listed under "Not collected"), and with
  `XE_REPORT_QUIET=1` it marks the frame sample (`== quiet: frame sample` / `== quiet end`). Same files and format.
- Direct submission (`debug.intelxe.direct`, on by default): the job's batch and descriptors written into video memory
  are now made visible before the mailbox releases the job (a device write barrier first, as Linux's migration
  semaphore does); before, only the system-memory mailbox was flushed. No fault has been traced to it.
- nullmoth 3.0/3.1: what was taken and what was left out, and the plugin's non-throwing path conversion
  (`nvmtl_fspath.h`, host test `user/tests/plugin/fspath_check.m`), are in `nullmoth/CHANGES.md`.
- Latency of a small GPU job's completion (all off by default, for A/B tests; not yet run on the B580): the boot-arg
  `-intelxe_irqfilter` or NVRAM `intelxe-irqfilter=1` gives `IntelXe.kext`'s interrupt a filter interrupt source (the
  default stays 0.1.7's plain source; `-intelxe_noirqfilter` wins over both), and only then does
  `debug.intelxe.irq_wake=1` wake the waiters from the interrupt filter, before the work loop runs (without the filter
  source it does nothing and the log says so); `debug.intelxe.sync_spin_us=N` (at most 1000) lets a syncobj wait that
  would sleep poll its fences for up to N us first; `debug.intelxe.waitlat_stats` names the interrupt source and
  counts both. In the Metal driver, `NVMTL_FENCE_RESET_LATE=1` resets a command buffer's fence after its completion is
  published, and `NVMTL_DONE_SPIN_US=N` lets `waitUntilCompleted` poll for up to N us before it sleeps. The
  diagnostics report collects the kernel's values. Host test `kernel/IntelXe/tests/waitlat_test.cpp`;
  `user/tests/metal/mtl_lat.m gbsync` measures it on the device.
- The fixed cost of a presented frame (all off by default; not yet run on the B580): `debug.intelxefb_flip_first=1`
  completes the flip in flight before the vblank clients are called; `debug.nmxaccel_finish_direct=1` (or the boot-arg
  `nmxfindirect=1` / NVRAM `nmx-finish-direct=1`) finishes a frame with nothing queued behind it on the vblank thread,
  without the worker's wake-up (`debug.nmxaccel_finish_direct_frames` counts them); `debug.intelxe.l2flush_fw=1` takes
  only the GT forcewake domain for the L2 flush before a flip, as Linux does; `debug.intelxe.l2flush_us` times that
  flush. The diagnostics report collects them. Host tests `kernel/IntelXe/tests/l2flush_test.cpp` and
  `nullmoth/kexts/NVRM/accel/tests/nmx_finish_route_test.cpp`; details in `kernel/README.md`.
- Scaled display modes (issue #10), off by default and not yet tried on any panel: with the boot-arg
  `intelxefb_gpuscale=1` or NVRAM `intelxefb-gpuscale=1` (read at startup; `debug.intelxefb_gpuscale` shows it), a
  driver mode smaller than the panel and of the panel's shape is offered as GPU scaled, as the HiDPI modes are:
  WindowServer scales it and the display plane stays at the panel's size. A second switch,
  `debug.intelxefb_scaler_late_detach=1` (or the boot-arg `intelxefb_scaler_late_detach=1`), detaches the plane scaler
  after the plane is armed when a mode change turns it off, as Linux does; by default it is detached before, as in
  0.1.7. `intelxefb_gpuscale=1` always takes the Linux order. Host test `kernel/IntelXeFB/tests/scale_test.cpp`.
- Measured and left as they are: the GuC low-latency hint stays off by default and `ANV_UFENCE` stays opt-in (neither
  moved Geekbench 7 OpenCL on 0.1.7's stack); Zink's descriptor buffers and descriptor sets now cost the same on ANV
  (`docs/design/DESIGN-zink-gpu-gap.md`, section 7).
- GGTT writes (Linux parity, on by default; not yet run on the B580): Wa_22019338487 on BMG-G21 (graphics 20.01), as
  Linux's `xe_ggtt.c`: after every 1100 CPU writes of GGTT entries, `IntelXe.kext` makes a dummy write to the primary
  GT's `GMD_ID`, so the GPU completes the entry writes before it takes more; `IntelXeFB.kext`'s entries count in the
  same counter. `debug.intelxe.ggtt_wa=0` (or the boot-arg `-intelxe_noggttwa`) turns it off for A/B tests;
  `debug.intelxe.stats` counts the writes. Host test `kernel/IntelXe/tests/ggttwa_test.cpp`; details in
  `kernel/README.md`.

### Known issues

- **This release on the B580 as a package:** TODO (release candidate run). The camera preview, Metal 4, latency,
  present-path, scaled-mode, GGTT, implicit-sync and Safari video-decoding changes have not yet run on the B580.
- **A rarer GPU fault with Safari open is still open:** on 17 November the release candidate's kernel driver still met
  `MEMORY_CAT_ERROR`s during Geekbench 7 OpenCL with Safari open, in another app's work, some with a GPU reset: about 4
  of 45 runs (0.1.7: 5 of 6 runs). It does not follow the pattern of the fault fixed above (no invalidation in the
  microseconds before it); candidate causes are under test. Geekbench itself finished and scored normally. If you see a
  `MEMORY_CAT_ERROR`, please send a report from IntelXe Manager.
- **With the HiDPI modes on, the first seconds after a restart** show a half-size copy of the wallpaper in the top-left
  quarter of the screen for about 10 seconds: macOS starts the desktop in its default 1280x720 size and applies your
  size only after login. Nothing in the display override changes that; turn the modes off if you don't use a HiDPI
  size.
- **Variable refresh: a fix is in, not yet confirmed on the B580.** In 0.1.7 and earlier, with *Variable* chosen in
  System Settings > Displays > Refresh rate, the desktop could drop to 40-50 frames per second or less (IntelXe
  Manager's smoothness test on the B580: 4 to 49 fps with Variable, 179.9 with a fixed 180 Hz). This release changes how
  the Variable refresh window is kept (Fixed, above), but it has not yet run on the device. If Variable still stutters,
  choose a fixed refresh rate and please send a report; `sudo sysctl debug.intelxefb_vrr_window=2` restores the old
  behaviour until the next restart.
- **A scaled 2560x1440 mode on a 4K panel garbles the output** (issue #10, since 0.1.4); we are waiting for the
  reporter's diagnostics. A candidate fix is in, behind a switch and not yet tried on any panel:
  `sudo nvram intelxefb-gpuscale=1` and a restart let WindowServer scale such modes on the GPU (For developers);
  `sudo nvram -d intelxefb-gpuscale` undoes it. Otherwise use the panel's native mode or another scaled mode.
- **Phase 4 on a 3440x1440 panel** (issue #7) is checked by the host test but has not yet run on such a panel. If a
  screenshot shows an old frame, `NVMTL_SCANOUT_READBACK=1` in `/Library/GPUBundles/nvmtl/nvrm610.conf` restores the
  full readback (WindowServer takes it at the next restart); please report it.
- **Geekbench's Background Blur and Super Resolution** score lower than on Windows: Geekbench waits for each small
  GPU job in turn, and the round trip of a job costs more here. Not fixed yet.
- The rest as in 0.1.7: OpenCL about 3.5% slower than with 0.1.4's kernel driver in Geekbench 6; `ocvalidate` warns
  about `ResizeAppleGpuBars = 10` (keep 10); a boot held by the boot guard should come up on the firmware framebuffer
  (not yet tested on hardware); IntelXe Manager for Windows has not yet changed a real EFI partition, and no PC has yet
  booted an EFI, a USB installer or a probe stick it made; the Windows app is not code-signed; the B570 works by a user's
  report (issue #1, Ryzen 5 5600 + B550), not tested by us; the Pro B60 and Pro B50 are untested; one monitor on DisplayPort; Safari offers no WebGPU `timestamp-query` on Intel GPUs.

### Credits

- `@mydogbro-beep` for testing 0.1.7 and confirming the fixes for issues #8 and #9.
- `@yuanshuai2017` for HybridPM's Lunar Lake support (PR #13), and for Safari's hardware video decoding, the
  implicit-sync table and the fetch-order fast path (PR #16).
- As in every release: nullmoth (NullMoth Systems), metal2vulkan (Anees Iqbal), Linux `xe` and i915, Mesa, FFmpeg,
  Emil J. Tywoniak's Xe2 VDEnc work and Lilu (acidanthera); see the README.
