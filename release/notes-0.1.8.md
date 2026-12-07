A fix release: **the GPU fault of 0.1.7 (`MEMORY_CAT_ERROR` in OpenCL and compute work) is fixed**, **Variable refresh
runs at the panel's full rate**, heavy blur is smooth, a monitor that was off at startup gets its full refresh rate,
the Memoji picker, the lock screen and Spotlight no longer crash, and B550 and other AMD boards get their SSDT-ARCOFF.
Replace `IntelXe.kext` in the EFI when you update.

Tested on the Arc B580 with macOS 26.7.1 Tahoe (6-7 Dec): the fault and Variable refresh fixes, camera formats, Safari
and Chrome video and GPU acceleration, sleep and wake, the diagnostics report, `efi.sh` status and PR #16's changes.

> [!WARNING]
> Experimental. Tested on one machine with one GPU (Arc B580); the Arc B570 works by a user's report (#1); the Pro B60
> and Pro B50 are supported but untested. Not signed by Apple; needs relaxed SIP/AMFI and OpenCore. Keep a USB stick
> with a working EFI before installing.

> [!NOTE]
> Developed with AI assistance: the code was written by Anthropic's Claude Opus 5.5 (High effort level) under the
> direction of the maintainer, who tests every build on the real hardware.

### Install and upgrade

| File | For |
|---|---|
| `intel-gpu-macos-driver-0.1.8-tahoe.zip` | macOS 26 Tahoe |
| `intel-gpu-macos-driver-0.1.8-sequoia.zip` | macOS 15 Sequoia (same sources; not re-tested on Sequoia) |
| `intel-gpu-macos-driver-0.1.8-efi.zip` | OpenCore pieces: `IntelXe.kext`, `SSDT-ARCOFF`, `HybridPM.kext` (optional), `IntelXe-EFI.ps1`, `efi-rules.json` |
| `IntelXe-Manager-0.1.8.zip` | IntelXe Manager for macOS 15 or later |
| `IntelXeManager-0.1.8-win-x64.zip` | IntelXe Manager for Windows 10 or 11 (x64) |
| `intel-gpu-macos-driver-0.1.8-zink-gl.zip`, `-vulkan.zip` | optional: OpenGL through Zink, Vulkan for Wine (0.1.5's binaries) |
| `xe-probe-stick-0.1.0.img.zip` | optional, experimental: the probe stick for Intel GPUs the driver does not support yet |

Checksums: `intel-gpu-macos-driver-0.1.8.sha256`, signed in `.sha256.sig`; `SOURCES.md` in each package lists every
binary and where it comes from. Guide: `README-INSTALL.md` in each macOS package and
[in the repository](https://github.com/yusufklncc/intel-gpu-macos-driver/blob/v0.1.8/release/README-INSTALL.md).

From 0.1.7:

1. Install the package (the app: *Download v0.1.8*, then *Install this package*; or `sudo ./install.sh --apply`).
2. **Replace `IntelXe.kext` in the EFI** before you restart (the app's EFI page, `sudo ./efi.sh --apply`, IntelXe
   Manager for Windows or `IntelXe-EFI.ps1`). The fault fix and the blur boost are in it. The same step updates
   `HybridPM.kext` and adds the three-level `SSDT-ARCOFF` where it was missing.
3. If you use the system-volume copy for Safari, install this package's too (the app's Driver page, *Safari and
   WebKit*; or `sudo ./system-volume/ssv-install.sh --apply`).
4. Restart.

From 0.1.6, also do 0.1.7's step 5 (clear the icon caches once). From older releases, read the notes in between; from
0.1.4 or earlier, follow the guide's upgrade section first.

### Fixes
- GPU faults (`MEMORY_CAT_ERROR`) in OpenCL and Metal compute work, 0.1.7's known issue: a compute job was switched out
  in the middle of its work for an app that draws all the time (WindowServer, a browser). Geekbench 7 OpenCL faulted
  in about 9 of 10 boots on its first run, often with an animated page open. Compute jobs are now switched out only
  between commands, and freeing GPU memory no longer stalls other apps' work: 0 faults in 12 boots, none with Safari
  open, the desktop stays at 180 fps during Geekbench, scores unchanged (OpenCL 90 448, Metal 96 956).
- Variable refresh: apps saw 20-54 fps in IntelXe Manager's smoothness test (also in 0.1.7) while the panel ran at
  180 Hz: the driver's frame-timing stamps confused macOS's matching of shown frames. The timing now travels with each
  frame's completion, as in Apple's drivers: 180 fps, 0 of 913 frames late.
- Pages with heavy background blur missed frames: the GPU clock boost now steps up when frames are missed (about 90 to
  173-177 fps at 180 Hz on such a page; video and an idle desktop unchanged).
- A monitor that was off or in standby at startup stayed at 165 Hz without Variable refresh; its modes are now read
  again when it wakes, without a restart.
- The Memoji picker and the lock screen crashed in Apple's VFX (ray-tracing kernels the translator could not build),
  and Spotlight crashed on a shader-cache name with no file-system form (#1). From nullmoth 3.0/3.1, also: System
  Settings > Displays opens faster, desktop and video cost WindowServer less, a buffer copy into a multisample image
  is refused, and a refused device no longer crashes the app listing GPUs.
- Camera previews drawn through Metal stayed black: the 4:2:2 camera formats are supported (`NVMTL_YUV422=0` in
  `/Library/GPUBundles/nvmtl/nvrm610.conf` turns them off).
- Chrome, Edge and other Chromium 157+ browsers had no GPU acceleration under their new GPU sandbox (#11).
- Animated Electron and Chromium windows behind others flickered with many windows open: every surface a frame reads
  now waits for its app's drawing, not only the first 8 (PR #16, `@yuanshuai2017`).
- B550 and other boards whose ACPI names only the PCIe root port got no `SSDT-ARCOFF`: `efi.sh`, `IntelXe-EFI.ps1` and
  IntelXe Manager now build a three-level table (#1). The guide explains System Information's "Gen1 x1" for the GPU.
- Workarounds that Linux applies to this GPU and the driver lacked are now applied (GPU memory table writes, render
  state after a GPU reset, a sleep step, the second display pipe's power); see `docs/design/DESIGN-wa-audit.md`.
- IntelXe Manager, `ssv-install.sh --check` and the report said "removed by a macOS update" for a system-volume copy
  that macOS had simply not booted; they now ask to install it again. `--check` says RESTART (exit 6) while an install
  or an upgrade waits for its restart (#11).
- The diagnostics report marked nearly every step "timed out" and lost most driver counters (0.1.4 to 0.1.7); it now
  takes about 12 s, and IntelXe Manager's own spinner no longer counts as desktop redraw.
- IntelXe Manager for Windows named the B570 for any card it found (a Pro B50 included); it names the right one.

### New
- Less CPU per frame in the Metal driver for CoreAnimation's grids, glyphs and blur tiles: their framebuffer-fetch
  overlap check is 5 to 15 times faster (PR #16, `@yuanshuai2017`).
- `HybridPM.kext` supports Lunar Lake (Core Ultra 200V) (PR #13, `@yuanshuai2017`), and the EFI tools add it on Core
  Ultra 200S desktop and 200V CPUs.
- AMD CPUs and virtual machines (#15): an AMD CPU no longer blocks the Windows app's setup steps other than building the
  EFI; the app says when it runs in a VM; `efi.sh` adapts `SSDT-ARCOFF` to a GPU passed through to a VM. The guide
  has a new section, *AMD CPUs and virtual machines*.
- IntelXe Manager's smoothness test also shows how many frames came back with a screen time, so a low rate from
  untimed frames is told apart from frames that never reached the panel.

### New, opt-in
- Safari hardware video decoding (AV1 and VP9; H.264 and HEVC where Apple's decoder cannot run) through the
  system-volume copy: `sudo touch /Library/GPUBundles/nvmtl/intelxedec-webkit`, then restart Safari. 4K VP9 on
  YouTube: Safari's GPU process from 62 % to 4 % CPU, 0 dropped frames; a 4K H.264 file plays too (PR #16,
  `@yuanshuai2017`).
- Scaled modes (#10): `sudo nvram intelxefb-gpuscale=1` and a restart let WindowServer scale driver modes smaller than
  the panel on the GPU. On a 1440p panel the 1x 1920x1080 mode, where widgets and windows vanished and reappeared, is
  stable with it; it looks soft, as any 1x upscale does. `sudo nvram -d intelxefb-gpuscale` undoes it.
- The Metal 4 layer (`NVMTL_METAL4=1`): commit feedback, depth and stencil, passes split across command buffers,
  acceleration structures and tensor copies work. Not yet run on the B580.

### Known issues
- **A scaled 2560x1440 mode on a 4K panel garbles the output** (#10, since 0.1.4). `intelxefb-gpuscale=1` (above) has
  not been tried on a 4K panel yet. A HiDPI "looks like 2560x1440" needs a 5120x2880 backing, which our HiDPI modes do
  not offer yet (they stop at 4096x2304). Use the native mode or another scaled mode meanwhile.
- **With the HiDPI modes on**, a half-size wallpaper shows in the top-left quarter for about 10 seconds after a
  restart: macOS starts at 1280x720 and applies your size after login. Turn the modes off if you don't use them.
- **Phase 4 on a 3440x1440 panel** (#7) has not run on such a panel. If a screenshot shows an old frame,
  `NVMTL_SCANOUT_READBACK=1` in `/Library/GPUBundles/nvmtl/nvrm610.conf` restores the full readback; please report it.
- **Geekbench's Background Blur and Super Resolution** score lower than on Windows: each small GPU job's round trip
  costs more here.
- As in 0.1.7: OpenCL about 3.5 % slower than with 0.1.4's kernel driver in Geekbench 6; `ocvalidate` warns about
  `ResizeAppleGpuBars = 10` (keep 10); IntelXe Manager for Windows has not yet changed a real EFI partition, no PC has
  booted an EFI, installer or probe stick it made, and it is not code-signed; a boot held by the boot guard is untested
  on hardware; one monitor on DisplayPort; no WebGPU `timestamp-query` in Safari.

### Diagnostics
- Send reports from IntelXe Manager's Report page. The report reads the driver's counters first (2 s limit each, lists
  what did not answer) and collects the new switches: Variable refresh timing, compute preemption
  (`debug.intelxe.gpgpu_preempt`, default 3), the workarounds, the latency and present-path switches.
- Variable refresh: `sudo sysctl debug.intelxefb_vrr_stamp=1 debug.nmxaccel_vrr_txn=0` restores the old timing for
  comparison; `debug.intelxefb_vrr_window` (default 0) stays; `debug.intelxefb_vrrinfo` and
  `kernel/IntelXeFB/scripts/vrrlog.py` show what the panel did.
- Frame pacing: `debug.intelxefb_pacing` and `debug.nmxaccel_present_us`; the blur boost: `debug.intelxe.disp_boost_*`;
  a monitor's EDID on hotplug: `debug.intelxefb_edidinfo`, `debug.intelxefb_hpdinfo`.
- A/B switches, all off by default: small-job latency, present-path cost, the late scaler detach. The workarounds and
  GGTT ordering can be turned off (`debug.intelxe.wa_skip`, `debug.intelxe.ggtt_wa=0`). See `kernel/README.md`.
- Building from source: `firmware/fetch.sh` takes linux-firmware tag 20261019 by default.

### Credits
- `@yuanshuai2017` (PR #13, PR #16) and `@mydogbro-beep` (testing 0.1.7, issues #8 and #9).
- `@Char-Love` (issue #1: the Spotlight crash report, the B550 board's `SSDT-ARCOFF`, the report script's bugs),
  `@dobodu` (issue #15) and `@mydogbro-beep` (issues #10 and #11).
- As in every release: nullmoth (NullMoth Systems), metal2vulkan (Anees Iqbal), Linux `xe` and i915, Mesa, FFmpeg,
  Emil J. Tywoniak's Xe2 VDEnc work and Lilu (acidanthera); see the README.
