A fix release for the GPU and the display: **a GPU program no longer faults when another app frees GPU memory** (0.1.7's
known issue: Geekbench OpenCL with Safari open), **web pages with heavy background blur run smoothly**, and **a monitor
that was off at startup gets its full refresh rate and Variable refresh back** when it is switched on. Only the two
kernel drivers changed (`IntelXe.kext`, `IntelXeFB.kext`); replace `IntelXe.kext` in the EFI when you update.

> [!WARNING]
> Experimental. Tested on one machine with one GPU (Arc B580); the Arc B570, Pro B60 and Pro B50 are supported but
> untested. Not signed by Apple; needs relaxed SIP/AMFI and OpenCore. Keep a USB stick with a working EFI before
> installing.

> [!NOTE]
> Developed with AI assistance: the code was written by Anthropic's Claude Opus 5.5 (High effort level) under the
> direction of the maintainer, who tests every build on the real hardware.

### Highlights

- **No GPU faults when another app frees GPU memory.** In 0.1.7, with Safari open (even in the background), a heavy
  OpenCL program such as Geekbench 7 OpenCL could fail with a GPU fault (`MEMORY_CAT_ERROR`). The cause was not
  Safari's own work: when an app frees GPU memory, the driver tells the GPU to drop its cached address translations
  (a TLB invalidation). It asked for the "heavy" kind, which on this GPU stalls every engine until all work in flight
  has settled, and the GPU firmware then reset the other app's running compute work about 27 microseconds later. Where
  the freed memory already waits for the freeing app's own GPU work to finish, the driver now uses the "light" kind,
  which only drops the translations; the memory still goes back only after that work has ended. It also asks the
  firmware for the fault type (as Linux does) and returns video memory only after its clearing has finished. On the
  B580: 17 of 17 runs without a fault (Safari open, and a reproducer that frees memory while Geekbench runs), against
  faults in 5 of 6 runs with Safari open before.
- **Smooth heavy blur.** Pages with large blurred backgrounds (frosted-glass themes, translucent panels) asked more of
  the GPU than its clock gave them at the speed the power manager chose, so frames were missed. The display boost now
  adapts to how many frames are missed: it raises the GPU clock in steps (2000 MHz, 2400 MHz, the top), checks whether
  the misses stop, and when a higher clock does not help it waits before it tries again (2 seconds, doubling up to 30). On the B580 a page with heavy
  backdrop blur went from about 90 to 173-177 frames per second at 180 Hz. Video playback and an idle desktop are
  unchanged.
- **A monitor that was off at startup.** When the Mac starts while the monitor is off or in standby, the display
  driver could not read the monitor's description (EDID) and kept a fixed list of modes: 165 Hz at most and no Variable
  refresh. `IntelXeFB.kext` now reads the EDID again when the monitor wakes up (a long hotplug pulse), rebuilds the
  mode list and Variable refresh, and tells macOS, so 180 Hz and Variable refresh come back without a restart.

### Packages

| File | For | Unpack on |
|---|---|---|
| `IntelXe-Manager-0.1.8.zip` | the IntelXe Manager app (macOS 15 or later; unchanged apart from its version) | macOS |
| `IntelXeManager-0.1.8-win-x64.zip` | IntelXe Manager for Windows: stages 2 and 4 from Windows, a check of the PC, the setup steps, reports (unchanged apart from its version) | Windows 10 or 11 (x64) |
| `intel-gpu-macos-driver-0.1.8-tahoe.zip` | macOS 26 Tahoe | macOS |
| `intel-gpu-macos-driver-0.1.8-sequoia.zip` | macOS 15 Sequoia (same sources; not re-tested on Sequoia) | macOS |
| `intel-gpu-macos-driver-0.1.8-efi.zip` | the OpenCore pieces: `IntelXe.kext`, `SSDT-ARCOFF`, `HybridPM.kext` (optional), `IntelXe-EFI.ps1` and `efi-rules.json` | any system |
| `intel-gpu-macos-driver-0.1.8-zink-gl.zip` | optional: OpenGL through Mesa's Zink (0.1.5's binaries; it uses the installed ANV) | macOS |
| `intel-gpu-macos-driver-0.1.8-vulkan.zip` | optional, experimental: Vulkan for Wine (0.1.5's binaries) | macOS |
| `xe-probe-stick-0.1.0.img.zip` | optional, experimental: the Xe probe stick's image, for Intel GPUs the driver does not support yet (the same image as since 0.1.5) | write it to a USB stick |

Rebuilt for 0.1.8: `IntelXe.kext`, `IntelXeFB.kext`. Rebuilt from unchanged sources for their version: the Metal driver
(both copies), `HybridPM.kext`, IntelXe Manager (macOS and Windows). The same files as in 0.1.7: Mesa's Vulkan driver,
the shader translator, `NMXAccel.kext`, `NMXAGDC.kext`, the video plug-ins and FFmpeg (`SOURCES.md` in each package
lists every binary).

Checksums: `intel-gpu-macos-driver-0.1.8.sha256`, signed with the project's key in
`intel-gpu-macos-driver-0.1.8.sha256.sig`; it lists the Windows app's zip and the probe stick's image too. Install
guide: `README-INSTALL.md` in each macOS package and
[in the repository](https://github.com/yusufklncc/intel-gpu-macos-driver/blob/v0.1.8/release/README-INSTALL.md)
(Turkish: `README-INSTALL.tr.md`).

### Upgrading from 0.1.7

1. Install the package (the app: *Download v0.1.8*, then *Install this package*; or `sudo ./install.sh --apply`). This
   installs the new `IntelXeFB.kext`.
2. **Replace `IntelXe.kext` in the EFI** before you restart: the app's EFI page or `sudo ./efi.sh --apply` on macOS;
   on Windows IntelXe Manager for Windows (EFI page, *IntelXe.kext and SSDT-ARCOFF (stage 4)*) or `IntelXe-EFI.ps1`;
   or by hand. Its `config.plist` entry stays as it is. The same step replaces `HybridPM.kext` where it is used. The
   GPU fault fix and the blur boost are in `IntelXe.kext`: with 0.1.7's left in the EFI, neither is there.
3. If you installed the system-volume copy for Safari, install this package's too (the app's Driver page, *Safari and
   WebKit*; or `sudo ./system-volume/ssv-install.sh --apply`). Its Metal driver is rebuilt for the version only; until
   you install it, `install.sh` makes `NVMTLDriver.use-library` so that every process uses the `/Library` copy, and
   `ssv-install.sh --apply` removes that file again.
4. Restart.

From 0.1.6, take these steps, then 0.1.7's step 5 (clear the icon caches once after the restart). From 0.1.5 or
earlier, read the notes of each release in between too; from 0.1.4 or earlier, follow the guide's upgrade section
first.

### Fixed

- `IntelXe.kext`: GPU faults (`MEMORY_CAT_ERROR`) in a running OpenCL or compute program while another app freed GPU
  memory, most often with Safari open (0.1.7's known issue, above).
- `IntelXe.kext`: missed frames on pages with heavy background blur (above).
- `IntelXeFB.kext`: a monitor that was off or in standby at startup kept a fixed mode list without its top refresh
  rate and without Variable refresh (above).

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
- Measured and left as they are: the GuC low-latency hint stays off by default and `ANV_UFENCE` stays opt-in (neither
  moved Geekbench 7 OpenCL on 0.1.7's stack); Zink's descriptor buffers and descriptor sets now cost the same on ANV
  (`docs/design/DESIGN-zink-gpu-gap.md`, section 7).

### Known issues

- **This release on the B580 as a package:** TODO (release candidate run).
- **A GPU fault seen once on the release candidate's kernel driver:** on 17 November, two `MEMORY_CAT_ERROR`s and one
  GPU reset during Geekbench 7 OpenCL, in another app's work (Geekbench itself finished and scored normally). It did
  not happen again in the following 18 runs, including right after restarts. If you see a `MEMORY_CAT_ERROR`, please
  send a report from IntelXe Manager.
- **With the HiDPI modes on, the first seconds after a restart** show a half-size copy of the wallpaper in the top-left
  quarter of the screen for about 10 seconds: macOS starts the desktop in its default 1280x720 size and applies your
  size only after login. Nothing in the display override changes that; turn the modes off if you don't use a HiDPI
  size.
- **Variable refresh makes animations stutter** (also in 0.1.7 and earlier): with *Variable* chosen in System Settings >
  Displays > Refresh rate, the desktop can drop to 40-50 frames per second or less (IntelXe Manager's smoothness test on
  the B580: 4 to 49 fps with Variable, 179.9 with a fixed 180 Hz). Choose a fixed refresh rate until it is fixed.
- **A scaled 2560x1440 mode on a 4K panel garbles the output** (issue #10, since 0.1.4); we are waiting for the
  reporter's diagnostics. Until then use the panel's native mode or another scaled mode.
- **Phase 4 on a 3440x1440 panel** (issue #7) is checked by the host test but has not yet run on such a panel. If a
  screenshot shows an old frame, `NVMTL_SCANOUT_READBACK=1` in `/Library/GPUBundles/nvmtl/nvrm610.conf` restores the
  full readback (WindowServer takes it at the next restart); please report it.
- **Geekbench's Background Blur and Super Resolution** score lower than on Windows: Geekbench waits for each small
  GPU job in turn, and the round trip of a job costs more here. Not fixed yet.
- The rest as in 0.1.7: OpenCL about 3.5% slower than with 0.1.4's kernel driver in Geekbench 6; `ocvalidate` warns
  about `ResizeAppleGpuBars = 10` (keep 10); a boot held by the boot guard should come up on the firmware framebuffer
  (not yet tested on hardware); IntelXe Manager for Windows has not yet changed a real EFI partition, and no PC has yet
  booted an EFI, a USB installer or a probe stick it made; the Windows app is not code-signed; the B570, Pro B60 and
  Pro B50 are untested; one monitor on DisplayPort; Safari offers no WebGPU `timestamp-query` on Intel GPUs.

### Credits

- `@mydogbro-beep` for testing 0.1.7 and confirming the fixes for issues #8 and #9.
- As in every release: nullmoth (NullMoth Systems), metal2vulkan (Anees Iqbal), Linux `xe` and i915, Mesa, FFmpeg,
  Emil J. Tywoniak's Xe2 VDEnc work and Lilu (acidanthera); see the README.
