# intel-gpu-macos-driver 0.1.8 for macOS 26 Tahoe (Intel Arc B580 / B570)

[Türkçe](README-INSTALL.tr.md)

Experimental. Tested on one machine only: an Arc B580 in a Z790 desktop, macOS 26.7.1, OpenCore. Unsigned, unsupported, and it changes how your PC boots macOS. **Keep a USB stick with a working OpenCore EFI
before you start**, and know how to boot from it (your firmware's boot menu key). Noncommercial use only (see `LICENSES/`).

What you get when it works:

- The desktop composited on the card with Metal. Window dragging runs at the monitor's refresh rate (up to 180 Hz
  tested).
- Desktop widgets, Metal apps and games.
- Safari on the GPU, with the optional system-volume copy (3.3).
- VideoToolbox decode (H.264, HEVC, AV1, VP9) and encode (H.264, HEVC, AV1) on the GPU.
- One DisplayPort monitor with VRR, sleep and wake.

Optional: OpenGL through Mesa's zink for LWJGL games such as Minecraft Java (the `-zink-gl.zip`,
[below](#optional-opengl-through-zink)). For 12th-14th gen hybrid Intel CPUs and
Core Ultra 200S/200V: `HybridPM.kext` ([below](#hybrid-intel-cpus-12th-14th-gen-core-ultra-200s-and-200v-hybridpmkext)).
Known issues: the first seconds after login are still less smooth than later (less so from 0.1.3, when WindowServer keeps
its compiled shaders; the first login after an install compiles them once); a light grey band on the
login screen after a restart; ffmpeg-style tools that bring Metal up through a VideoToolbox encode miss our encoders in
their first session. Only 1 GB of the card's 12 GB can be mapped by the CPU (a macOS limit, stage 2 item 1): the
driver keeps that window for what needs it and puts background processes' buffers in system memory, but many open
GPU-heavy apps can still fill it.

Already running an earlier build of this driver? Go to [Upgrading](#upgrading-from-an-earlier-build).

## What you need

- A PC that OpenCore can boot macOS on (x86_64). Tested with an Intel CPU; an AMD Ryzen works by a user's report
  ([AMD CPUs](#amd-cpus-and-virtual-machines)).
- In it, an Arc B580, B570, Pro B60 or Pro B50. An integrated GPU is not needed.
- **One monitor on the card's DisplayPort**.
- Any computer with Windows, Linux or macOS, to prepare the USB stick and edit the EFI. You do not need a Mac.
- Files from the [release page](https://github.com/yusufklncc/intel-gpu-macos-driver/releases/tag/v0.1.8):

  | File | What | Unpack it on |
  |---|---|---|
  | `intel-gpu-macos-driver-0.1.8-efi.zip` | the OpenCore pieces: `IntelXe.kext`, `SSDT-ARCOFF.aml` and its source, `HybridPM.kext` (optional, [hybrid Intel CPUs](#hybrid-intel-cpus-12th-14th-gen-core-ultra-200s-and-200v-hybridpmkext)); `IntelXe-EFI.ps1`, the script that makes stages 2 and 4 on Windows | any system |
  | `IntelXeManager-0.1.8-win-x64.zip` | IntelXe Manager for Windows: stages 2 and 4 with buttons, a check of the PC and a diagnostics report ([below](#on-windows-intelxe-manager-for-windows)); it takes the `-efi.zip` | Windows 10 or 11 (x64) |
  | `IntelXe-Manager-0.1.8.zip` | the IntelXe Manager app: stages 3 and 4 (and later updates) with buttons instead of Terminal; it downloads the next file itself | macOS on the PC |
  | `intel-gpu-macos-driver-0.1.8-tahoe.zip` | everything else, with `install.sh` and `efi.sh` | **macOS on the PC** (stage 3) |
  | `intel-gpu-macos-driver-0.1.8-zink-gl.zip` | optional: OpenGL through zink for LWJGL games | macOS on the PC, after stage 4 |
  | `intel-gpu-macos-driver-0.1.8-vulkan.zip` | optional, experimental (when the release has it): Vulkan for Wine games (DXVK, vkd3d-proton) | macOS on the PC, after stage 4 |

  Unpack the macOS files on macOS only. Windows and most Linux unzip tools drop the executable bits and the code
  signatures that the installer checks.

  Check the files by hand? The `.sha256` file on the release page lists their checksums. `.sha256.sig` is its
  signature with the project's key. IntelXe Manager checks it. By hand:
  `swift release/signing.swift verify <the key in app/Sources/Signing.swift> <.sha256> <.sha256.sig>`
- [Dortania's OpenCore Install Guide](https://dortania.github.io/OpenCore-Install-Guide/), for everything that is not
  about the GPU: your board's EFI, ACPI tables, SMBIOS, USB mapping.
- A config.plist editor for your system, for example [ProperTree](https://github.com/corpnewt/ProperTree) (Windows,
  Linux and macOS; needs Python).

## The stages

| Stage | Done on | What | The screen afterwards |
|---|---|---|---|
| 1 | Windows, Linux or macOS, then the PC | macOS installed with a plain OpenCore EFI | the card's firmware output: no acceleration, slow |
| 2 | config.plist, from any system | SIP, AMFI, two quirks, one output setting | the same |
| 3 | macOS on the PC | the app's **Install**, or `sudo ./install.sh --apply`; **no reboot yet** | the same |
| 4 | the EFI, from macOS on the PC or any system | `IntelXe.kext` and `SSDT-ARCOFF.aml`, and `HybridPM.kext` on a hybrid Intel CPU (the app's EFI page, `efi.sh`, IntelXe Manager for Windows, `IntelXe-EFI.ps1` or by hand), then reboot | accelerated |

Do not put `IntelXe.kext` or `SSDT-ARCOFF.aml` into the EFI before stage 4.

**Background.** The table hides the card from the generic display driver that shows the installer. Nothing takes its
place until stage 3 has installed the driver's own display kext.

**How far this was tested:** On the test machine, macOS was installed on the B580 alone. The B570 works by a user's
report (issue #1, on a Ryzen 5 5600 + B550), not tested by us. The Pro B60 (8086:e211) and Pro B50 (8086:e212) are
supported but untested: please report how it goes. Each stage's end
state is one the test machine ran in. The four stages were not repeated end to end on a fresh install. If you get
stuck somewhere, tell us where, and the guide gets fixed.

## On Windows: IntelXe Manager for Windows

Stages 2 and 4 change the EFI. You can make them from Windows, on the same PC or on another one. The recommended way
there is **IntelXe Manager for Windows** (`IntelXeManager-0.1.8-win-x64.zip`). `IntelXe-EFI.ps1` in the `-efi.zip`
makes the same changes from a script or the command line.

1. Download `IntelXeManager-0.1.8-win-x64.zip` and `intel-gpu-macos-driver-0.1.8-efi.zip` from the release page.
2. Check the app's zip before you unpack it. In PowerShell, in the download folder:

   ```powershell
   Get-FileHash .\IntelXeManager-0.1.8-win-x64.zip -Algorithm SHA256
   ```

   Its SHA-256 must be the one listed for it in `intel-gpu-macos-driver-0.1.8.sha256` on the release page.
3. Unpack both zips into the same folder (right-click > Extract All).
4. Start `IntelXeManager.exe` in `IntelXeManager-0.1.8-win-x64`. "Windows protected your PC"? Press *More info* >
   *Run anyway* (why: below).

Then use its **EFI** page for stages 2 and 4 (stage 2 and stage 4 below, "On Windows").

**Unknown publisher.** The app is not signed with a code-signing certificate. So SmartScreen may stop its first start
with "Windows protected your PC" (*More info* > *Run anyway*). The administrator prompt shows "Unknown publisher". That
only says Windows cannot tell who made it. What tells you the zip is the release's is the SHA-256 of step 2. Do not run
a copy from anywhere but the release page.

**Administrator rights: only for disks.** The app runs with your rights; its Overview never asks for more. Windows asks
for administrator rights only when the app works on a disk: an EFI partition (once to read the EFI, once for a plan,
once for the change), *Build the EFI*, which scans the PC, and writing a USB stick. An EFI folder on a USB stick, or a
copy of one, needs no prompt at all. If the app asks for administrator rights at any other time, say no and open an
issue.

**More about these steps:**

- Nothing is installed. The folder carries .NET, the Windows App SDK and the EFI builder's Python (about 205 MB).
- The app finds the unpacked `-efi.zip` next to its own folder. *Choose the -efi.zip...* on its EFI page takes the zip
  itself.
- The project has no code-signing certificate. A changed copy would look the same to Windows. The list of SHA-256 values
  is signed with the project's key (`.sha256.sig`). Windows has no tool for that signature; the
  `swift release/signing.swift verify` line above checks it on macOS.
- The app and the script read the same rules (`efi-rules.json`, as `efi.sh` on macOS). Both back up the whole EFI folder
  before a change, and each undoes the other's changes.
- Windows lets only administrators mount an EFI partition. So for each reading, plan and change of a partition the app
  starts a helper of its own, `IntelXeManager.exe --efi-helper`, with administrator rights. The same helper scans the PC
  for *Build the EFI* (`--efi-helper sniff`). Writing a USB stick uses `--stick-helper` for the installer stick and
  `--probe-helper` for the probe stick.

**The app's pages.** **Overview** reads this PC and changes nothing: the card and its driver, the CPU and whether it
needs `HybridPM.kext`, the firmware settings of stage 1, BitLocker, the EFI partitions. **EFI** has stage 2, the Safari
setting, stage 4 and undo. Each shows its plan first: its steps, notes and the plan's SHA-256. It changes only after you
confirm it. It also has boot logging ([below](#if-it-does-not-come-up)). **Report** runs
`tools/report/collect-windows.ps1`, with *Boot logs* OpenCore's logs from the EFI too, and opens the issue form. It also
writes and reads the Xe probe stick ([Reporting a problem](#reporting-a-problem)). The app writes only to the EFI folder
or partition chosen on its EFI page and to a USB stick you confirm by name and size. It uploads nothing.
`README-Windows.md` in the `-efi.zip` describes the script.

**Set up (experimental)** is the app's first page. It shows the way from this PC to an installed macOS as a list of
steps. Each step is marked done, next or blocked. These pages are new: stage 1 below, by hand, is the tested way.

- **BIOS settings** lists this board maker's menu names for the firmware settings of stage 1, item 1. Each is marked
  done, to do or "cannot tell from Windows". It changes no setting.
- **Build the EFI** makes a stage-1 OpenCore EFI for this PC. OpCore Simplify makes it, at a pinned commit, from pinned
  downloads. Stage 2 is already in it, and `ocvalidate` checks it. The scan keeps only the DSDT, SSDT, APIC and DMAR
  tables. The generated serial numbers stay masked.
- **USB installer** downloads macOS's recovery from Apple's servers and checks it against Apple's chunklist. Then it
  writes it, with an EFI, to a USB stick.

**How far this was tested:** The app was tested on Windows 11 on test EFI folders, the administrator helper included.
**Changing a real EFI partition, and booting from an EFI it changed, have not been tested yet**, so keep the USB stick
of the first paragraph. On a Windows test PC (14 November) the Set up pages built an EFI that `ocvalidate` passed and
wrote a real installer stick that read back identical, but no stick they wrote has booted a PC yet.

## 1. Install macOS with a plain OpenCore EFI

1. **Firmware (BIOS):** Above 4G decoding **on**, Resizable BAR **on**, CSM **off**. The rest as Dortania describes for
   your platform.
2. **USB installer:** follow Dortania for the system you have:
   - [on Windows](https://dortania.github.io/OpenCore-Install-Guide/installer-guide/windows-install.html) or
     [on Linux](https://dortania.github.io/OpenCore-Install-Guide/installer-guide/linux-install.html): the PC needs a
     network connection that works in recovery (Ethernet with the right kext, or a Wi-Fi kext);
   - [on macOS](https://dortania.github.io/OpenCore-Install-Guide/installer-guide/mac-install.html): the full installer.
3. **EFI:**
   1. Build it as Dortania describes for your CPU and board.
   2. Alder Lake or Raptor Lake (12th to 14th generation)? Dortania has no page for them. Its newest desktop page is
      [Comet Lake](https://dortania.github.io/OpenCore-Install-Guide/config.plist/comet-lake.html). Use that page plus
      the [sample of the test machine](https://github.com/yusufklncc/intel-gpu-macos-driver/tree/main/efi/sample-z790)
      (Z790, i7-14700K).
   3. Add nothing GPU-specific for the card yet: no `DeviceProperties` and no WhateverGreen settings for it.
   4. Keep `UEFI > Output > ReconnectGraphicsOnConnect = false`.
   5. Set `Booter > Quirks > ResizeAppleGpuBars = 10`.

   **Not yet:** `IntelXe.kext` and `SSDT-ARCOFF.aml` stay out of this EFI until stage 4. With the table in place the
   installer has no picture.
4. Install macOS and finish the setup assistant. The screen then has one resolution, no acceleration, everything is
   slow, and sleep does not work yet. That is expected.

**More about these steps:**

- From Windows or Linux, both fetch macOS recovery with `macrecovery.py`. Recovery downloads macOS during the install.
  That is why the PC needs a network connection there.
- What is in the sample of the test machine: its config without serial numbers, the SSDT sources, the kext list with
  versions, and what it changes for the installer.
- Making the EFI on Windows or Linux? The tools run on Windows too: [SSDTTime](https://github.com/corpnewt/SSDTTime)
  (the SSDTs from your board's DSDT; Windows and Linux can dump the DSDT),
  [USBToolBox](https://github.com/USBToolBox/tool) (USB map, on Windows) and
  [GenSMBIOS](https://github.com/corpnewt/GenSMBIOS) (serial numbers).
- Why these two settings? They are the two settings for the card already now. Dortania's sample has
  `ReconnectGraphicsOnConnect` so. Dortania's default for `ResizeAppleGpuBars` is `-1`. Stage 2 explains both.
- Why so slow? The screen runs on the card's firmware output (UEFI GOP) through macOS's generic display driver.
  Acceleration comes with stage 4.

**How far this was tested:** The test machine installed macOS with both settings. With `-1` and Resizable BAR on, the
install on the B580 was not tried.

## 2. SIP, AMFI, quirks and the console setting (config.plist)

The EFI partition is a small FAT32 partition, which every system can mount:

| System | Mount the EFI partition |
|---|---|
| Windows | in an administrator Command Prompt: `mountvol S: /S`, then start ProperTree from the same prompt and open `S:\EFI\OC\config.plist`; `mountvol S: /D` when done |
| Linux | `lsblk -o NAME,FSTYPE,PARTTYPENAME` shows it (`vfat`, type "EFI System"), then `sudo mount /dev/nvme0n1p1 /mnt` with your partition |
| macOS | `diskutil list` shows it (`EFI` on the disk you boot from), then `sudo diskutil mount disk0s1` with your partition |

**On Windows**, IntelXe Manager for Windows ([above](#on-windows-intelxe-manager-for-windows)) makes items 1 to 5
for you, any time after macOS is installed:

1. On the **EFI (OpenCore)** page, choose the EFI: an EFI partition of the PC, or *Use an EFI folder...* for a USB
   stick's `EFI` folder.
2. Under **Settings (stage 2)**, press *Show the plan...* and read it. Then press *Back up and apply*.
3. Reboot into macOS.

Want Safari on the GPU (item 6)? Tick *Also prepare Safari on the GPU* in the same change. *Undo* puts back, from the
newest backup, the files the last change touched.

The script way is `IntelXe-EFI.ps1` in the `-efi.zip`: right-click > Run with PowerShell, press *Settings: plan*,
then *Settings: apply...*. On the command line: `-Plan settings`, then `-Apply settings`. `README-Windows.md` in the
zip has every detail.

**More about these steps:** both back up the whole EFI folder first and keep the rest of `config.plist` as it is.
Every change is planned first and carries the plan's SHA-256; if the EFI changed since the plan was shown, nothing is
written. The script makes item 6 as a change of its own (`-Plan safari`).

**On macOS on the PC**, the IntelXe Manager app's EFI page (*Change these settings*)
or `sudo ./efi.sh --settings-apply` from the macOS package make the same changes in the EFI OpenCore booted from (see
3.1).

In `config.plist`, set these entries:

1. `Booter > Quirks > ResizeAppleGpuBars = 10`. OpenCore's `ocvalidate` warns about this value. The warning is
   expected; keep 10.
2. `Kernel > Quirks > DisableIoMapper = true`.
3. `NVRAM > Add > 7C436110-AB2A-4BBB-A880-FE41995C9F82`:
   - `csr-active-config` = `03080000` (Data);
   - `boot-args`: add `amfi_get_out_of_my_way=0x1` and `intelxe_surfvram=2`.
4. `NVRAM > Delete > 7C436110-AB2A-4BBB-A880-FE41995C9F82` must list `csr-active-config` and `boot-args`, so that the
   new values replace the old ones. Dortania's sample config does.
5. `UEFI > Output > ReconnectGraphicsOnConnect = false`.
6. For the system-volume copy (Safari on the GPU, 3.3): `Misc > Security > SecureBootModel = Disabled`.

Reboot into macOS. The screen still runs on the firmware output.

**Why 10, and OpenCore's warning.** macOS cannot map the card's 16 GB BAR; this gives it a 1 GB window. `ocvalidate`
reports this value as "unstable with macOS sleep-wake". The card forgets its BAR size in sleep, and macOS does not set
it again; Apple's own GPU drivers do not handle this. IntelXe.kext sets it again on wake, as Linux does, and sleep
works on the test machine. 9 gets the same warning with half the window. 0, the value ocvalidate accepts, works too,
but its 256 MB window is too small for the desktop and a game. Details: `docs/design/DESIGN-rebar-window.md` in the
source repository.

**What the NVRAM values do:**

- `03080000` relaxes SIP, so that unsigned kexts load from the Auxiliary Kernel Collection.
- Without `amfi_get_out_of_my_way=0x1`, WindowServer refuses the unsigned Metal driver.
- `intelxe_surfvram=2`: IOSurfaces shared in VRAM between processes.

**Why `ReconnectGraphicsOnConnect = false`.** With `true`, OpenCore's RELEASE build sets up the console before the
card's firmware display (GOP) is back from the reconnect. macOS then boots without a console framebuffer. Lilu never
completes its start, VirtualSMC's SMC device is not hooked up, and `watchdogd` panics the boot about 20 seconds in.
OpenCore's DEBUG build is slow enough to hide this.

## 3. The macOS part (on the PC)

### 3.1 With the IntelXe Manager app

<p align="center"><img src="https://raw.githubusercontent.com/yusufklncc/intel-gpu-macos-driver/main/docs/images/manager-overview.png" width="70%" alt="IntelXe Manager's Overview page with the driver working"></p>

The app walks you through stages 3 and 4. It shows each change and asks for your password before it makes it.

1. Download `IntelXe-Manager-0.1.8.zip` in Terminal and unpack it into your Applications folder:

   ```sh
   cd ~/Downloads
   curl -LO https://github.com/yusufklncc/intel-gpu-macos-driver/releases/download/v0.1.8/IntelXe-Manager-0.1.8.zip
   mkdir -p ~/Applications && ditto -x -k IntelXe-Manager-0.1.8.zip ~/Applications
   open ~/Applications/"IntelXe Manager.app"
   ```

   Downloaded with a browser instead? Then macOS refuses to open the app. Run
   `xattr -dr com.apple.quarantine ~/Applications/"IntelXe Manager.app"`, or open it once and allow it under System
   Settings > Privacy & Security (*Open Anyway*).
2. On its first start, the app opens its **setup assistant**. It takes you through the next steps, one page at a time.
3. Stage 2 not done yet? On **EFI (OpenCore)**, press *Change these settings* under "Settings (stage 2)". Reboot and
   open the app again. The assistant goes on where it stopped.
4. **Driver:** press *Download v0.1.8*, then *Install this package*. **Do not reboot yet.**
5. **EFI (OpenCore):** press *Make these changes* under "IntelXe.kext and SSDT-ARCOFF (stage 4)".
6. Reboot, then do the checks at the end of stage 4.

The app also repairs, undoes and uninstalls the driver, and installs the optional extras.

**More about these steps:**

- The app does the work with `install.sh` and `efi.sh` from the package, so it is the same as the Terminal steps in 3.2.
- The app is signed ad hoc, not by an Apple developer ID. A download in Terminal leaves no "downloaded from the
  internet" mark, so macOS opens it.
- The setup assistant ends with a GPU test and the optional extras (Safari on the GPU, Zink, HiDPI, the menu bar item).
  Its first step can prepare Safari's setting in the same change (*Also prepare Safari on the GPU*).
- Without the assistant, do the same steps by hand on the app's pages.
- **Overview** shows what the driver needs (macOS, SIP, the AMFI boot-arg, the card) and what is installed.
- *Download v0.1.8* fetches the package for your macOS. It checks that the release's checksum list is signed with the
  project's key and compares the package with it. The EFI page takes its files from this package too.
- The install needs stage 2: it refuses to run without relaxed SIP and the AMFI boot-arg. If OpenCore did not record
  the EFI it booted from, choose the partition first, or *Use an EFI folder…*.
- *Install this package* is the same as `sudo ./install.sh --apply`.
- Every EFI change shows its list of changes and asks first. Stage 4 below explains what the stage-4 change does.

**What else the app does.** It installs the system-volume copy for Safari (3.3; the Driver page's *Safari and WebKit*,
with `SecureBootModel` on the EFI page). It turns the HiDPI modes on (Display page), tests the GPU, makes a diagnostics
report, and later installs a new release over the old one. Before a macOS update its Overview says whether this
release supports it. *Prepare for the macOS update* leaves a one-shot check that repairs the driver at the first start
after the update. It never touches the EFI, and it has not yet run across a real update. Its opt-in game mode (Power
and app page) raises the GPU's lowest clock while a game is in front. It contacts only GitHub and sends no data.

**How far this was tested:** The Driver page was used on the test machine. The EFI page was used there on the EFI of
its SSD. *Undo* on a real EFI and a whole install from a fresh macOS were not repeated with the app.

### 3.2 In Terminal

1. Download and unpack the package in Terminal:

   ```sh
   cd ~/Downloads
   curl -LO https://github.com/yusufklncc/intel-gpu-macos-driver/releases/download/v0.1.8/intel-gpu-macos-driver-0.1.8-tahoe.zip
   ditto -x -k intel-gpu-macos-driver-0.1.8-tahoe.zip .
   cd intel-gpu-macos-driver-0.1.8-tahoe
   ```

   Downloaded with a browser instead? Unpack it with a double click, open Terminal in the folder and run
   `xattr -dr com.apple.quarantine .` first.
2. Stage 2 not done yet? `./efi.sh --settings-plan` shows it. `sudo ./efi.sh --settings-apply` makes it in the EFI
   OpenCore booted from. Then reboot and come back here.
3. Check first:

   ```sh
   ./install.sh                # checks only: macOS, SIP, AMFI, the card, checksums, signatures
   ```

   At this stage the check warns that `IntelXe.kext` is not loaded; it comes in stage 4.
4. Install:

   ```sh
   sudo ./install.sh --apply
   ```

   **Do not reboot yet:** do stage 4 first.

**Background.** Files fetched with `curl` carry no "downloaded from the internet" mark, so Gatekeeper
leaves them alone. `--apply` backs up what it replaces to
`/Library/Application Support/intel-gpu-macos-driver/backup-<date>/`. It copies the kexts and the Metal driver into
`/Library`. It installs the boot guard's LaunchDaemon (see [If it does not come up](#if-it-does-not-come-up)). Then it
rebuilds the Auxiliary Kernel Collection.

### 3.3 Recommended for Safari: the system-volume copy

**Recommended.** Without this copy, Safari does not draw on the GPU. It is slower, and some page elements are not drawn.

With the app:

1. On the **EFI (OpenCore)** page, press *Turn Apple Secure Boot off*, if it is not off yet. This sets
   `SecureBootModel` to `Disabled`. The app backs up the EFI first, and you can undo it.
2. On the **Driver** page, under *Safari and WebKit*, press *Install the system-volume copy*.
3. Restart.

*Safari and WebKit* also checks and removes the copy. It tells you when a macOS update removed it.

In Terminal, in the package folder:

1. Set `Misc > Security > SecureBootModel = Disabled` in `config.plist`, if it is not set yet (stage 2, item 6).
2. Check, then install the copy:

   ```sh
   cd system-volume && ./ssv-install.sh          # read-only checks
   sudo ./ssv-install.sh --apply
   ```
3. Restart.

Safari's first pages after each start wait a few seconds.

A macOS update removes the copy. `./ssv-install.sh --check` says so. Install it again.

**Background.** Safari's GPU process may only load code from the system volume. `system-volume/ssv-install.sh` copies
the Metal driver there and blesses a new boot snapshot, as OpenCore Legacy Patcher's root patches do. That needs
`Misc > Security > SecureBootModel = Disabled`. Nothing else needs it. Safari's GPU process cannot keep translated
shaders between starts (its sandbox). That is why its first pages after each start wait.

**Not installing the copy?** Then Safari runs on macOS's software path. It is slower, and some page elements with CSS
colour filters are not drawn. This is a CoreGraphics problem without a Metal device. To work around it, turn off
*GraphicsContext Filter Rendering* in Safari > Settings > Feature Flags. The tab appears after Advanced > *Show
features for web developers*.

**After an upgrade.** When the system-volume copy of an earlier release is installed, `install.sh --apply` creates
`/Library/GPUBundles/NVMTLDriver.use-library`, so that every process uses the `/Library` copy in the meantime.
`ssv-install.sh --apply` removes it again once it has installed this package's copy (only the file `install.sh` made: one
you made yourself stays, and the script says so). `./install.sh --status` shows `use_library` (with `use_library_by`)
and `system_volume_state`: `pending` between `ssv-install.sh --apply` and the restart, `same` after it.

**How far this was tested:** macOS 26.7.1: Safari runs on the B580 and its pages draw correctly, filters included.

## 4. IntelXe.kext and SSDT-ARCOFF (the EFI)

**After the driver is installed, before the next macOS boot.** Take the files from
`intel-gpu-macos-driver-0.1.8-efi.zip`. The macOS package has the same files under `EFI/OC/`. Mount the EFI partition
as in stage 2. On the PC itself: `sudo diskutil mount disk0s1`, with your partition.

On the PC itself, `efi.sh` in the macOS package does steps 1 to 3 for you. The IntelXe Manager app's EFI page does
the same.

```sh
./efi.sh --plan             # shows the changes
sudo ./efi.sh --apply       # makes them
```

Then reboot and check (step 4). To take the changes back: `sudo ./efi.sh --undo`. `./efi.sh` alone lists every
option; `--settings-plan` / `--settings-apply` do stage 2.

**What `efi.sh` changes.** It finds the EFI OpenCore booted from and backs up the whole EFI folder. Then it copies the
files and enables their `config.plist` entries. It reads your card's ACPI path (step 2) from the I/O Registry. When the
path is not the shipped table's, it writes your path into a copy of `SSDT-ARCOFF.aml` and adds that; the plan says
"adapted to this card's port". When the card's upstream port has no ACPI name, the copy declares that port too
("adapted (3 levels)", step 2). In a virtual machine, where the GPU sits alone below the VM's root port, it adapts
the table to that ("adapted (0 levels)" or "(1 level)", [virtual machines](#amd-cpus-and-virtual-machines)). So there is
no table to edit or compile. On a 12th-14th gen hybrid Intel CPU or a Core Ultra 200S/200V it adds
`HybridPM.kext` as well ([below](#hybrid-intel-cpus-12th-14th-gen-core-ultra-200s-and-200v-hybridpmkext)).

**On Windows**, IntelXe Manager for Windows or `IntelXe-EFI.ps1` in the `-efi.zip` does steps 1 and 3 in the EFI you
choose, with a backup and an undo. Do it after `sudo ./install.sh --apply` on macOS, before macOS starts again.

- **Run the app or the script on the PC that boots the EFI.** They add `HybridPM.kext` by the CPU of the PC they run
  on.
- The app: under **IntelXe.kext and SSDT-ARCOFF (stage 4)** on its EFI page, check the card's ACPI path from step 2.
  The app fills it in from Device Manager when Windows runs on the PC with the card; correct it if needed. Tick that
  macOS is installed, stage 3 is done and you checked the path. Then *Show the plan...* and *Back up and apply*.
- The script: for **SSDT-ARCOFF.aml**, tick its box and give your card's ACPI path (`-CardAcpiPath` on the command
  line). *Read from Windows* reads it when Windows runs on the PC with the card. Then press *Driver: plan*, then
  *Driver: apply...*.

**Background.** Windows cannot check the ACPI path the way `efi.sh` does on macOS, so both add `SSDT-ARCOFF.aml`
only when you confirm your card's path. For a path other than the shipped table's they adapt a copy of the table, as
`efi.sh` does. On a 12th-14th gen hybrid Intel CPU or a Core Ultra 200S/200V they add `HybridPM.kext` too.

1. Copy `IntelXe.kext` to `EFI/OC/Kexts/` and add it under `Kernel > Add`: `BundlePath IntelXe.kext`,
   `ExecutablePath Contents/MacOS/IntelXe`, `PlistPath Contents/Info.plist`, `Enabled true`. This is the GPU driver.
   It does not need Lilu.
2. `SSDT-ARCOFF.aml` hides the card from macOS's generic display driver. **Its ACPI path depends on the board.** Find
   your card's ACPI path:

   | System | How |
   |---|---|
   | Windows | Device Manager → Display adapters → the Arc card (or "Microsoft Basic Display Adapter" without Intel's driver) → Properties → Details → **Location paths**. The `ACPI(...)` line looks like `ACPI(_SB_)#ACPI(PC00)#ACPI(PEG1)#ACPI(PEGP)#PCI(0100)#PCI(0000)`, which is `\_SB.PC00.PEG1.PEGP` |
   | Linux | `lspci -nn \| grep -e e20b -e e20c -e e211 -e e212` gives the GPU (e.g. `03:00.0`); `lspci -tv` shows the card's upstream port two levels above it (e.g. `01:00.0`); `cat /sys/bus/pci/devices/0000:01:00.0/firmware_node/path` prints its ACPI path, e.g. `\_SB_.PC00.PEG1.PEGP` |
   | macOS | [gfxutil](https://github.com/acidanthera/gfxutil/releases) lists every PCI device with its ACPI path: take the `8086:e20b` line (`8086:e20c` on a B570, `8086:e211` on a Pro B60, `8086:e212` on a Pro B50). IORegistryExplorer shows the same names in the IOService plane (`PC00@0` → `PEG1@1` → `PEGP@0` → ...) |

   - Is your path the shipped one, `\_SB.PC00.PEG1.PEGP`? Then use `SSDT-ARCOFF.aml` as it is.
   - Another path? Put your path in the two places of `SSDT-ARCOFF.dsl` that name it: the `External` line and the
     `Scope` line. Then compile it with `iasl SSDT-ARCOFF.dsl`.
   - Rather not compile? On macOS, let `efi.sh` or the app's EFI page adapt it (above). It does this for a path of any
     length.
   - **Only the root port has a name?** AMD boards (the B550, for example) and some others name only the root port: the
     last `ACPI(...)` part is followed by three `PCI(...)` parts instead of two, as in
     `ACPI(_SB_)#ACPI(PCI0)#ACPI(GPP8)#PCI(0000)#PCI(0100)#PCI(0000)`. The tools handle this: `efi.sh`, the app's EFI
     page, IntelXe Manager for Windows and `IntelXe-EFI.ps1` declare the card's upstream port in the table too, one more
     level (`Device (BRG0)`, its `_ADR` from the first `PCI(...)` part), and the plan says "adapted (3 levels)". On
     Windows, paste the whole line, or give `\_SB.PCI0.GPP8#PCI(0000)`. By hand: put the root port's path in the two
     places of `SSDT-ARCOFF.dsl`, and put `Device (BRG1)` inside `Device (BRG0) { Name (_ADR, Zero) ... }` (`PCI(0000)`
     is `Zero`, `PCI(0102)` is `0x00010002`).
   - If the root port has no `ACPI(...)` name either, open an issue with your Location paths line.
3. Copy the `.aml` to `EFI/OC/ACPI/` and add it under `ACPI > Add` (`Path SSDT-ARCOFF.aml`, `Enabled true`).
4. Reboot and check:
   - The desktop should now be accelerated: transparency and blur, smooth window dragging.
   - `About This Mac` names the card (the Arc B580 with 12 GB).
   - In Terminal, `kmutil showloaded | grep -i intelxe` lists `IntelXe` and `IntelXeFB`, and `sysctl debug.nmxaccelfb`
     prints `1`.
   - IntelXe Manager's Overview should say the driver is working.
   - System Information (PCI) shows the GPU's link as Gen1 x1 (2.5 GT/s). That is normal: it is the link inside the
     card's own PCIe switch. The slot's link is on the card's upstream port. IntelXe Manager's diagnostics report gives
     it in its summary (the Report page; turn on *Administrator mode* for the full report).

   The first login after an install is a few seconds less smooth: macOS compiles the desktop's shaders once and keeps
   them.

**More about steps 1 to 3:**

- `IntelXe.kext` includes the GPU's GuC/HuC firmware.
- Why hide the card: on Tahoe, macOS's generic display driver otherwise takes the card, and the IntelXe kexts cannot
  start.
- The shipped table is for a board whose ACPI names the slot's root port `\_SB.PC00.PEG1` and the card's own PCIe
  switch below it `PEGP`. Below `PEGP` every B580 looks the same: a downstream port at `PCI(0100)`, then the GPU at
  `PCI(0000)`.
- Edit the EFI's `config.plist` after stage 4, not a copy from before it: copying an older `config.plist` over it
  removes the entries stage 4 added (`IntelXe.kext`, `SSDT-ARCOFF.aml`, `HybridPM.kext`), and the driver then looks
  not loaded (issue #12).
- `iasl` is part of ACPICA: on Windows ACPICA's Windows binary tools (acpica.org, Downloads), on Linux the
  `acpica-tools` (or `iasl`) package, on macOS `brew install acpica` or the `iasl` inside
  [MaciASL](https://github.com/acidanthera/MaciASL/releases).

## Hybrid Intel CPUs (12th-14th gen, Core Ultra 200S and 200V): HybridPM.kext

On these CPUs, macOS's power management holds the cores back, and the GPU looks slow too. `HybridPM.kext` fixes that.
HybridPM is separate from the GPU driver and optional. It is in the `-efi.zip` and in the macOS package under
`EFI/OC/Kexts/`.

**Which CPUs:** 12th, 13th and 14th generation Core i3/i5/i7/i9 with P- and E-cores (Alder Lake and Raptor Lake,
desktop and laptop; e.g. i5-12600K, i5-13400F, i7-14700K, i7-13620H), Core Ultra 200S desktop CPUs (Arrow Lake,
e.g. Core Ultra 7 265K, 245KF, 285) and Core Ultra 200V laptop CPUs (Lunar Lake, e.g. Core Ultra 5 228V, tested by a
contributor). Other Core Ultra CPUs (Series 1, 200H/200U, Series 3), CPUs without E-cores and older CPUs it leaves
alone (it only logs why). The model list is in `kernel/HybridPM/README.md` in the repository.

**On the PC, stage 4 adds it for you:** `efi.sh --plan` / `sudo ./efi.sh --apply` and the app's EFI page copy
`HybridPM.kext` with `IntelXe.kext` for these CPUs. They go by the CPU's model where they can read the real one (on
Windows; on macOS when OpenCore's `Cpuid1Data` does not replace it), otherwise by its name: i3/i5/i7/i9 12xxx-14xxx
with E-cores, Core Ultra 2xx with K, KF, F, T or no letter (200S) and 2xxV (200V).

**By hand:**

1. Your EFI needs `Lilu.kext`: HybridPM is a Lilu plugin. Most OpenCore EFIs already have it for VirtualSMC. If yours
   has not, add it from [acidanthera/Lilu](https://github.com/acidanthera/Lilu/releases). This package does not
   include Lilu.
2. Copy `HybridPM.kext` to `EFI/OC/Kexts/`.
3. Add it under `Kernel > Add`, **below** `Lilu.kext`: `BundlePath HybridPM.kext`,
   `ExecutablePath Contents/MacOS/HybridPM`, `PlistPath Contents/Info.plist`, `Enabled true`.
4. Reboot. It starts working 20 seconds after boot.

**Why the CPU makes the GPU look slow.** macOS's CPU power management (XCPM) predates CPUs with performance and
efficiency cores. On Alder Lake and Raptor Lake it caps the P-cores (an i7-14700K stayed at 4.4 GHz instead of 5.6)
and can hold fully busy cores at 800 MHz. The GPU driver does a lot of CPU work per command buffer, so the GPU looks
slow too. On the test machine Geekbench's GPU scores were about a third higher with `HybridPM.kext`, and one CPU
thread more than twice as fast.

**What the tools do with HybridPM.** They add its entry right below `Lilu.kext`'s. An existing entry is turned on; an
earlier build under the same name is replaced. They leave it out, with a note, when the EFI does not load Lilu.
IntelXe Manager for Windows and `IntelXe-EFI.ps1` do the same on Windows, by the CPU of the PC they run on.

**How far this was tested:** Lilu 1.7.2 was used on the test machine. Core Ultra 200S was measured by a contributor,
not on the test machine.

**Checking it:**

```sh
sysctl debug.hybridpm.enabled debug.hybridpm.why debug.hybridpm.route
# debug.hybridpm.enabled: 1, debug.hybridpm.why: on (model 0xB7), debug.hybridpm.route: 1
./hpmstat 1000 3     # in the package folder: each core's clock and load, HWP limits, package power
```

With `enabled` 0, `why` says why: `not hybrid` or `unsupported model` (Core Ultra and others), or `route 3` when a macOS
update changed the routine it corrects. macOS then runs as without it.

When `debug.hybridpm` does not exist, HybridPM or Lilu did not load. Check with
`kmutil showloaded | grep -i -e lilu -e hybridpm`.

**Turning it off:** add `-hpmoff` to the boot-args, or set its `Kernel > Add` entry to `Enabled false`. Until the next
restart, `sudo sysctl debug.hybridpm.hwp=0 debug.hybridpm.autonomous=0 debug.hybridpm.epp=-1 debug.hybridpm.eet_off=0`
gives back macOS's own settings.

## AMD CPUs and virtual machines

**AMD CPUs.** The driver does not depend on the CPU's maker. A user runs it with a B570 on a Ryzen 5 5600 and a B550
board ([issue #1](https://github.com/yusufklncc/intel-gpu-macos-driver/issues/1)): macOS 26.7.3, SMBIOS MacPro7,1, the
EFI otherwise as for any AMD hackintosh (the AMD Vanilla kernel patches, Dortania's AMD settings). On such boards only
the slot's root port has an ACPI name, which the tools handle (stage 4, step 2: "adapted (3 levels)"). IntelXe Manager
for Windows does not build AMD EFIs yet: make the EFI with OpCore Simplify or Dortania's guide, then do stages 2 and 4
with the tools as usual. HybridPM.kext is for hybrid Intel CPUs only.

**Virtual machines: a card passed through to macOS.** Not tested by the project; please report if you try it. This is
what the driver needs and how a VM can give it, for QEMU/KVM with OVMF (Proxmox VE, for example):

- **The host's CPU does not matter.** macOS sees the CPU model the VM gives it (for example `Haswell-noTSX`), not the
  host's. The kexts and the Metal driver need nothing beyond what any CPU macOS 26 runs on has. An AMD host is fine.
- **The card's firmware must light its monitor.** IntelXeFB takes over the picture that the card's own UEFI firmware
  (the GOP in its option ROM) set up at boot on the card's DisplayPort. It does not set a mode up from nothing: without
  that picture there is no display on the card and no accelerated desktop. In the VM: OVMF (UEFI), the card passed
  through as PCIe (Proxmox: `pcie=1`) with its ROM (`rombar=1`, the default, or `romfile=` with a dump of the card's
  ROM), the monitor on the card's DisplayPort, and the VM's own virtual display off (Proxmox: `vga: none`), so that
  OpenCore and macOS start on the card. Check this first: OpenCore's picker must appear on that monitor.
- **BAR2: at most 1 GB.** macOS maps at most 1 GB of a card's memory BAR (stage 2, `ResizeAppleGpuBars`).
  The VM gets the BAR size the host gave the card, and the VM's copy of the card offers only that one size, so
  `ResizeAppleGpuBars` in the VM's OpenCore changes nothing. With Resizable BAR on in the host's firmware, BAR2 is the
  whole VRAM (16 GB on a Pro B50). Make it 1 GB on the host before the VM starts. On Linux:
  `echo 10 > /sys/bus/pci/devices/0000:BB:DD.F/resource2_resize` (10 is 1 GB), with no driver bound to the GPU at
  that moment; bind it to `vfio-pci` again afterwards. A Proxmox hookscript can do this at `pre-start`. Turning
  Resizable BAR off in the host's firmware gives 256 MB: that works, but the desktop alone fills most of it.
- **SSDT-ARCOFF for the VM's layout.** On a PC the table names the card's own PCIe switch. In a VM the GPU sits alone
  below the VM's root port, and the switch stays on the host. Run `efi.sh` or the IntelXe Manager app's EFI page inside
  the VM: they see this and adapt the table.
  - When the VM's ACPI names the GPU itself, the table adds only the GPU's `_DSM` there: "adapted (0 levels)". QEMU 8.0
    and later name every device below a root port, for example `\_SB.PCI0.SE0.S00` for Proxmox's first passthrough
    port (`00:1c.0`).
  - When only the root port has a name, the table declares the GPU below it: "adapted (1 level)".
  - **Turn QEMU's ACPI PCI hotplug off for that VM.** With it on (QEMU's default for q35 machines since 6.1), QEMU gives
    each device below a root port a `_DSM` of its own, and a table cannot add a second one. `efi.sh` then says so and
    adds no table. On Proxmox VE, add this line to `/etc/pve/qemu-server/<vmid>.conf`:
    `args: -global ICH9-LPC.acpi-pci-hotplug-with-bridge-support=off`.
  - By hand: in `SSDT-ARCOFF.dsl`, put the GPU's path in the `External` and `Scope` lines and take `Device (BRG1)` and
    `Device (GFX0)` out, so that only `Method (_DSM, ...)` stays inside the `Scope`.
- **SMBIOS.** MacPro7,1 works on the AMD PC of issue #1 and is the usual choice for a VM. iMacPro1,1 is common too.
- **The rest is stages 2 to 4 inside the VM.** Stage 2's settings (`ResizeAppleGpuBars` does nothing there, but does
  no harm), stage 3 with the app or `install.sh`, stage 4 with the app's EFI page or `efi.sh`. IntelXe Manager for
  Windows in a Windows VM cannot do this for the macOS VM: what it reads is the Windows VM.
- **Guesses, not checked:** whether the card's GOP runs under OVMF and lights the DisplayPort; whether the GPU starts
  again cleanly after a restart inside the VM (if the screen stays dark, stop the VM fully and start it again).
- **Report:** a diagnostics report from IntelXe Manager inside the VM (the Report page, with *Administrator mode* on).

## Optional: OpenGL through zink

macOS's own OpenGL is slow on this driver. Minecraft Java (1.13 and later) and other LWJGL 3 Java games can use Mesa's
zink instead. It needs the driver and `intelxe_surfvram=2` (stage 2).

With the app:

1. In IntelXe Manager, open the **OpenGL (Zink)** page.
2. Press *Install Zink*.
3. Under *Every LWJGL application*, press *Use Zink for every LWJGL application*.
4. Start your game. Games you start after this use zink.

In Terminal:

1. Download and unpack the package:

   ```sh
   cd ~/Downloads
   curl -LO https://github.com/yusufklncc/intel-gpu-macos-driver/releases/download/v0.1.8/intel-gpu-macos-driver-0.1.8-zink-gl.zip
   ditto -x -k intel-gpu-macos-driver-0.1.8-zink-gl.zip .
   cd intel-gpu-macos-driver-0.1.8-zink-gl
   ```
2. Install it:

   ```sh
   sudo ./install.sh                # /Library/IntelXe/GL and the Vulkan loader; backs up what it replaces
   ```
3. Test it:

   ```sh
   ./install.sh --test              # a GL context through zink on the B580
   ```
4. Turn it on:

   ```sh
   sudo ./install.sh --global on    # every LWJGL 3 application started afterwards uses zink
   ```

`--global off` switches back, `--undo` removes it; `README.md` in the zip has the rest.

**Game still on Apple's OpenGL?** A launcher that macOS reopens by itself at login can start before the setting is in
place. Quit it and start it again. Java prints "Picked up JAVA_TOOL_OPTIONS" when zink is on.

**Background.** macOS's own OpenGL runs on top of Metal. Zink turns OpenGL straight into Vulkan for the driver. Only
applications that open OpenGL through GLFW/LWJGL use it; everything else stays on Apple's OpenGL.

**Native macOS OpenGL applications (experimental).** A native macOS OpenGL application (CGL/NSOpenGL) can go through
zink too, one application at a time: `./cglzink-app.sh add /Applications/X.app` makes `~/Applications/X (zink).app`
(the zip's `README.md`, "Native OpenGL applications"). Or every such application at once with an experimental switch,
off by default: `sudo ./install.sh --global-gl on`, or the IntelXe Manager Zink page. That page also keeps the list of
applications that use zink or stay on Apple's OpenGL. **Before you delete `/Library/IntelXe/GL` by hand, turn that
switch off** (`sudo ./install.sh --global-gl off`). The switch inserts a library into every application the session
starts. If the inserted library is missing, no application starts. No IOSurface drawing (browsers) or CGL pbuffers
through zink yet.

**How far this was tested:** measured on the test machine (macOS 26.7.1, Minecraft 1.21.1 with Sodium and Iris,
windowed, the same spot): with the BSL shader pack 197–205 fps with zink, 214–218 on the same PC under Windows with
Intel's driver; without a shader pack 1400–1500 fps with zink against 700–1000 on Windows. GZDoom, a native OpenGL
application, ran at about 1910 fps through zink, against about 1600 on Apple's OpenGL.

## Optional, experimental: Vulkan for Windows games in Wine

**Not yet tried with Wine on the hardware.** Wine runs Direct3D games through DXVK and vkd3d-proton. The optional
`-vulkan.zip` (when the release has it) gives them the driver's own Vulkan, one game at a time. It needs the driver and
a 64-bit Wine prefix.

1. Unpack and install the package:

   ```sh
   cd ~/Downloads
   ditto -x -k intel-gpu-macos-driver-0.1.8-vulkan.zip .
   cd intel-gpu-macos-driver-0.1.8-vulkan
   sudo ./install.sh                   # /Library/IntelXe/Vulkan; backs up what it replaces
   ```
2. Test it:

   ```sh
   ./install.sh --test                 # a window with 120 frames through the provider: PASS
   ```
3. Check that your Wine build can use it. `intelxe-vk check` tells you.

   ```sh
   V=/Library/IntelXe/Vulkan/bin/intelxe-vk
   $V check "/Applications/Wine Stable.app"   # which Vulkan library that Wine opens; your prefixes
   ```
4. Download DXVK and vkd3d-proton. This needs `zstd` for vkd3d-proton's archive (`brew install zstd`).

   ```sh
   $V fetch                            # downloads DXVK and vkd3d-proton (pinned versions, checksums checked)
   ```
5. Put their DLLs into your Wine prefix:

   ```sh
   $V prefix-install ~/.wine           # their DLLs into the prefix; the prefix's own are kept
   ```
6. Start the game through `intelxe-vk run`:

   ```sh
   WINEPREFIX=~/.wine $V run wine game.exe
   ```

To undo: `$V prefix-restore ~/.wine` gives the prefix Wine's own Direct3D back, `sudo ./install.sh --undo` removes the
rest. With the app instead? IntelXe Manager's Zink page installs, tests and removes this package too.

**Background.** DXVK (Direct3D 8-11) and vkd3d-proton (Direct3D 12) speak Vulkan. On macOS that Vulkan is normally
MoltenVK, which translates it again into Metal. This package gives them the driver's own Vulkan (ANV) instead. Only
what you start through `intelxe-vk run` uses it. Wine, its MoltenVK and the driver stay as they are. The zip's
`README.md` has the details and the limits. `dxvk.conf` in the prefix turns two DXVK descriptor features off on
purpose.

**How far this was tested:** not yet tried with Wine on the hardware; 32-bit games and HDR are untested.

## Optional: HiDPI modes (display scaling)

Like display scaling on Windows: System Settings > Displays then offers "looks like" sizes (Larger Text ... More Space).
They draw text and windows sharp at a larger size, at the monitor's full refresh rate. They are off unless turned on.

With the app:

1. In IntelXe Manager, open the **Display** page.
2. Press *Turn HiDPI modes on*.
3. Restart.
4. Choose a size in System Settings > Displays.

To turn them off, press *Turn HiDPI modes off* on the same page, then restart.

In Terminal, in the package folder:

1. See what is set now:

   ```sh
   ./hidpi.sh               # what is set now
   ```
2. Turn the modes on:

   ```sh
   sudo ./hidpi.sh --on     # NVRAM intelxefb-hidpi=1, a display override with the HiDPI sizes, DisplayResolutionEnabled
   ```
3. Restart.
4. Choose a size in System Settings > Displays.

To turn them off, run this, then restart:

```sh
sudo ./hidpi.sh --off    # takes back only what --on wrote
```

Your monitor already has an override from another tool (one-key-hidpi and the like)? Then `hidpi.sh` leaves it alone
and stops: remove it first.

If a size leaves the screen black, turn the modes off over SSH with `sudo ./hidpi.sh --off` and restart; **Reset
NVRAM** in the OpenCore picker turns them off as well (the switch is the NVRAM variable).

**Background.** On a 2560x1440 monitor the sizes are 2048x1152, 1920x1080, 1706x960, 1600x900 and 1280x720. They run at
the monitor's full refresh rate (180 Hz and Variable on the test monitor): macOS draws at twice the size and the GPU
scales each frame down to the panel. The override goes where other HiDPI tools put theirs
(`/Library/Displays/Contents/Resources/Overrides`).

**The largest sizes.** The sizes stop where their double fits 4096x2304. On a 3840x2160 monitor that leaves only
"looks like 1920x1080"; "looks like 2560x1440", with its 5120x2880 backing, is planned. The scaled (not HiDPI)
2560x1440 mode garbles the output on a 4K panel (issue #10); `intelxefb-gpuscale=1` in NVRAM (0.1.8, opt-in) lets
WindowServer scale such modes on the GPU, but has not been tried on a 4K panel yet.

**How far this was tested:** on a 2560x1440 monitor only; sizes for other monitors are untested.

**Known: the first seconds after a restart.** While the modes are on, macOS starts the desktop in the 1280x720 size and
switches to your chosen size only once you are logged in. For about 10 seconds a half-size copy of the wallpaper can sit
in the top-left quarter of the screen, over other windows, until the Dock catches up. This is macOS: with automatic
login it applies the saved display setting only after login, and its default for a monitor with HiDPI sizes is the 2x
one. Nothing in the override changes that (tested on 26.7.1). If it bothers you and you don't use a HiDPI size, turn
the modes off.

## If it does not come up

The way back is always the same: your USB stick with a working EFI, or safe mode.

**Black screen or a reboot loop.**

1. Boot from your USB stick with the working EFI. Or select the OpenCore entry and press Shift to boot safe mode.
2. Undo the driver: `sudo ./install.sh --undo` in the package folder.
3. Undo the EFI: `sudo ./efi.sh --undo`, or remove `IntelXe.kext` and `SSDT-ARCOFF.aml` from the EFI by hand.

Then send a report ([Reporting a problem](#reporting-a-problem)): a boot that does not come up is a bug we want to see.
Safe mode skips the Auxiliary Kernel Collection, which holds the kexts `install.sh` installed.

**Crashes in the first minute, or a held boot (the boot guard).** You see boots that end inside their first minute.
After a few in a row, the desktop comes up without acceleration, or stays at the Apple logo. IntelXe Manager's Overview
page shows the guard in its *Boot guard* card. A held boot shows the desktop on the firmware framebuffer: no
acceleration and no Metal, one resolution. **Do not put the Mac to sleep in it.**

1. Log in and find out why: a panic report in `/Library/Logs/DiagnosticReports`, or IntelXe Manager's Report page.
2. Repair or uninstall the driver.
3. Clear the guard and restart: IntelXe Manager's Overview page, *Boot guard* > *Clear the boot guard*, or in
   Terminal (or over SSH):

   ```sh
   sudo nvram intelxe-accel-off=ok intelxe-guard=ok
   ```

Crashes that keep coming back: send a report (it holds the panic's text).

If a held boot still stays at the Apple logo, the `IntelXe.kext` in the EFI is older than 0.1.5, or the hand-off
failed (`handoff=` in the sysctl below, read over SSH). Either:

- restart, and in the OpenCore picker choose **Reset NVRAM** (press Space if it is hidden). That clears the guard;
- or clear it over SSH (Remote Login turned on beforehand) with the command above and restart.

**More about the boot guard:**

- How it counts: one boot that ends inside its first accelerated minute (a panic, or the power button held) only makes
  the next one try again. After two in a row, the next boots arm with the safest settings: no async swaps, no flips.
  After four in a row, acceleration is held. A boot that runs for a minute returns the guard to normal.
- `sysctl debug.intelxe.bootguard` shows the guard's reading of the boot (`state=held`, `display=firmware`). After two
  in a row, `ioreg -rc IntelXeFramebuffer -d1 | grep AccelSafe` says `Yes` (the safest settings).
- The guard comes from the LaunchDaemon `install.sh` installs, which clears it once a boot has run for a minute.
- The firmware framebuffer is Apple's own framebuffer driver on the picture the firmware lit. The macOS installer runs
  on this card the same way. A boot with the boot-arg `-intelxe_noaccel`, or in safe mode, also shows the firmware
  framebuffer.
- Why both variables: on a held boot, the count is cleared only in memory until a clean restart. `nvram -d` reports no
  error on macOS 26 but leaves a variable in place; `=ok` works on every version.
- Reset NVRAM is safe here: OpenCore writes its own boot-args and SIP setting again at every boot.
- Older releases: the firmware framebuffer for a held boot came in 0.1.5. In 0.1.4 a held boot ran IntelXeFB without
  acceleration, which on macOS 26 stays at the Apple logo. To get that behaviour back, set
  `sudo nvram intelxe-held-display=fb`; `=ok` undoes it. The kernel log of 0.1.0 and 0.1.1 still named `nvram -d`.

**How far this was tested:** **Reset NVRAM** to clear the guard was tested on the B580. The firmware framebuffer of a
held boot has not yet run on the B580.

**Panic about 20 seconds into the boot, `watchdogd ... exited`.** The report in
`/Library/Logs/DiagnosticReports/Kernel-*.panic` names `watchdogd`, and `UEFI > Output > ReconnectGraphicsOnConnect`
is `true`.

1. Set it to `false` (stage 2, item 5). The app's EFI page and the Windows tool set it for you.
2. Restart.

**Check this setting above all before you move OpenCore to a RELEASE build.** With `true`, OpenCore's RELEASE build
boots macOS without a console framebuffer. Its DEBUG build is slow enough to hide this.

**The boot stops silently after `CoreAnalyticsHub` (stage 1, a B760 board).** The verbose log ends with
`virtual boot CoreAnalyticsHub:start completed`: no `IOAPIC:`, `ACPI:` or `pci (...)` line follows, the screen stays
on these lines, and USB never comes up (Num Lock does not answer). The driver is not involved yet; this is the
OpenCore setup. On a Colorful B760M board with an i5-13490F two prebuilt SSDTs did not match the board's DSDT
(issue #12, reported and solved by `@Raoshun-tech`):

1. Dump your board's DSDT (SSDTTime, or `acpidump` and `iasl`) and check the paths in it before you trust a prebuilt
   table.
2. **The CPU table.** If the DSDT declares the CPUs as `Device` objects, not `Processor` objects, Dortania's
   `SSDT-PLUG-DRTNIA` does nothing. Use `SSDT-PLUG-ALT` instead: the one SSDTTime makes from your DSDT, or the
   source in the test machine's sample (`acpi/SSDT-PLUG-ALT.dsl`).
3. **The RTC table.** The AWAC/RTC table must name the path your DSDT has. On that board the device is `\_SB.AWAC`;
   an `SSDT-RTCAWAC` taken from another B760 board names `\_SB.RTCAWAC`, which does not exist there, so it did
   nothing. Dortania's `SSDT-AWAC` (for `\_SB.AWAC`), or the table SSDTTime makes from your DSDT, is the right one.

With both changed, that PC got past `CoreAnalyticsHub`, installed macOS 26 and runs the driver. Before that, the same
PC had stopped right after `EXITBS:START`; the CPU settings that the test machine's sample lists in its README
(`Cpuid1Data` and `Cpuid1Mask`, `ProvideCurrentCpuInfo`) got it past that point.

**macOS does not start and you cannot tell why: boot logging.**

1. Turn boot logging on from the boot that works (your USB stick) or from Windows: the apps' EFI pages
   (*Boot logging (for troubleshooting)*), `./efi.sh --bootlog-plan` then `sudo ./efi.sh --bootlog-apply`, or
   `IntelXe-EFI.ps1 -Plan bootlog` then `-Apply bootlog -Expect HASH`. HASH is the hash the plan printed.
2. Boot the failing way once more.
3. Collect the logs with the report ([Reporting a problem](#reporting-a-problem)).
4. **Every boot is slower while it is on**: turn it off afterwards (the same section of the app,
   `--bootlog-off-apply`, `-Apply bootlog-off`).

OpenCore writes its log, boot.efi's lines and the panics it saves at the next boot into the root of the EFI, for a
report.

**Undo everything.**

1. Undo the driver: `sudo ./install.sh --undo`.
2. Remove `IntelXe.kext` and `SSDT-ARCOFF.aml` from the EFI: the app's EFI page (*Undo*), `sudo ./efi.sh --undo`,
   `IntelXe-EFI.ps1`'s *Undo last change...*, or by hand. Each undo goes one change further back.
3. Reboot.
4. If you added them, also remove the system-volume copy (the Driver page's *Safari and WebKit*), the Zink package
   (`sudo ./install.sh --undo` in its folder; it turns `--global-gl` off first) and the HiDPI modes
   (`sudo ./hidpi.sh --off`).

The stage 2 settings stay in `config.plist` until you change them back.

**Other install.sh commands**, in the package folder (the app's Driver page has the same as buttons):

- `./install.sh --status` compares what is installed with this package and changes nothing.
- `sudo ./install.sh --repair` puts back installed files that differ from the package and leaves the last backup alone.
- `sudo ./install.sh --uninstall` removes the kexts and the Metal driver from `/Library` and keeps the backups.
- `sudo ./install.sh --undo` goes back to what the last install replaced.

**After `--uninstall`, remove `IntelXe.kext` from the EFI before you reboot.**

## Upgrading from an earlier build

A new release installs over the old one. Every earlier build takes the same four steps, on the PC, in macOS:

1. Install the package: the app's Driver page (*Download v0.1.8*, then *Install this package*), or
   `sudo ./install.sh --apply`.
2. **Replace `IntelXe.kext` in the EFI before you restart:** the app's EFI page, or `sudo ./efi.sh --apply`.
3. Installed the system-volume copy for Safari (3.3)? Install this package's too: the Driver page's *Safari and
   WebKit*, or `sudo ./system-volume/ssv-install.sh --apply`.
4. Restart.

Then read the entry for your release below: it says what changed and if it needs anything more.

**More about these steps:**

- The app's Driver page downloads the new release, checks its signature and installs it. Then its EFI page replaces
  `IntelXe.kext`.
- `IntelXe.kext` lives in the EFI, so installing the package alone does not replace it.
- On Windows, IntelXe Manager for Windows (EFI page, *IntelXe.kext and SSDT-ARCOFF (stage 4)*) or `IntelXe-EFI.ps1`
  replace it. You can also copy it by hand.
- Its `config.plist` entry stays as it is. The same step replaces `HybridPM.kext` where it is used.

**From 0.1.7:** take the four steps. 0.1.8 changes `IntelXe.kext` and `HybridPM.kext` (step 2, which also adds the
three-level `SSDT-ARCOFF` where it was missing), `IntelXeFB.kext`, `NMXAccel.kext`, the Metal driver and Mesa's
Vulkan driver (step 1), and their system-volume copy (step 3, for Safari); nothing more is needed.

What 0.1.8 changes:

- **The GPU fault in compute work is fixed** (`MEMORY_CAT_ERROR`, 0.1.7's known issue). A compute job (OpenCL, Metal
  compute) was switched out in the middle of its work for an app that draws all the time (WindowServer, a browser).
  Compute is now switched out only between commands, and freeing GPU memory no longer stalls other apps' work:
  `IntelXe.kext`. Geekbench 7 OpenCL with Safari open faulted on its first run after boot in about 9 of 10 boots;
  with 0.1.8, 0 faults in 12 boots, and the desktop stays at 180 fps during Geekbench.
- **Variable refresh runs at the panel's rate:** apps saw 20-54 fps in the app's smoothness test while the panel ran
  at 180 Hz. The frame-timing stamps now travel with each frame's completion, as in Apple's drivers: 180 fps, 0 of 913
  frames late: `IntelXeFB.kext` and `NMXAccel.kext`.
- **Heavy blur keeps up with the refresh rate:** while frames keep missing their refresh, the display boost raises the
  GPU clock in steps until they stop (a web page full of backdrop blur: 90 -> 173-177 fps at 180 Hz). Video and an
  idle desktop draw the same power as before: `IntelXe.kext`.
- **A monitor that was off or in standby at boot gets all its modes** when it comes on: `IntelXeFB.kext` reads its
  EDID again and rebuilds the mode list and VRR. Before, it could stay at 165 Hz or on a fixed list of 25 modes.
- **The Memoji picker, the lock screen and Spotlight no longer crash** in the Metal driver (nullmoth 3.0/3.1 and a
  shader-cache name fix, issue #1): the Metal driver, both copies.
- **Chrome, Edge and other Chromium 157+ browsers get GPU acceleration** under their new GPU sandbox (issue #11):
  Mesa's Vulkan driver.
- **Camera previews drawn through Metal** are no longer black: the 4:2:2 camera formats are supported
  (`NVMTL_YUV422=0` in `/Library/GPUBundles/nvmtl/nvrm610.conf` turns them off). Animated Electron and Chromium
  windows behind others no longer flicker with many windows open (PR #16): the Metal driver.
- Workarounds that Linux applies to this GPU and the driver lacked are applied (GPU memory table writes, render state
  after a GPU reset, a sleep step, the second display pipe's power).
- `HybridPM.kext` supports Core Ultra 200V (PR #13); the EFI tools add it on Core Ultra 200S and 200V CPUs. IntelXe
  Manager (macOS and Windows), `efi.sh` and `IntelXe-EFI.ps1` make the three-level `SSDT-ARCOFF` on B550 and other
  boards whose card port has no ACPI name, and handle AMD CPUs and virtual machines (issue #15,
  [AMD CPUs and virtual machines](#amd-cpus-and-virtual-machines)). The diagnostics report takes about 12 s and no
  longer marks nearly every step "timed out". The Xe probe stick image is still `xe-probe-stick-0.1.0.img.zip`.
- **New, opt-in:** Safari hardware video decoding (AV1 and VP9; H.264 and HEVC where Apple's decoder cannot run)
  through the system-volume copy: `sudo touch /Library/GPUBundles/nvmtl/intelxedec-webkit`, then restart Safari.
  GPU scaling for driver modes smaller than the panel (issue #10): `sudo nvram intelxefb-gpuscale=1` and a restart; on
  a 1440p panel the 1x modes, where windows vanished and reappeared, are stable with it (not yet tried on a 4K panel);
  `sudo nvram -d intelxefb-gpuscale` undoes it.

Something misbehaves since 0.1.8? Until the next restart, `sudo sysctl debug.intelxe.disp_boost_misses=0` goes back to
0.1.7's display boost (only when a window starts after idle), and
`sudo sysctl debug.intelxefb_vrr_stamp=1 debug.nmxaccel_vrr_txn=0` to 0.1.7's Variable refresh timing. If one of them
fixes something, please send a report that names it ([Reporting a problem](#reporting-a-problem)).

**From 0.1.6:** take the four steps. 0.1.7 changes `IntelXe.kext` (step 2), and the Metal driver and Mesa's Vulkan
driver in both copies (step 3, for Safari). Then, **after the restart, clear the icon caches once**: app icons that
0.1.6 drew with a layer missing stay in macOS's icon caches, broken, until the caches are cleared. In Terminal:

```bash
rm -rf "$(getconf DARWIN_USER_CACHE_DIR)com.apple.iconservices" "$(getconf DARWIN_USER_CACHE_DIR)com.apple.dock.iconcache"
sudo rm -rf /Library/Caches/com.apple.iconservices.store
killall Dock
```

The Dock and Finder then draw the icons again, with the new driver. Clear the caches after the restart, not before
it: until the restart the earlier driver would draw them again. Coming from 0.1.5 or earlier, clear them too; it does
no harm.

What 0.1.7 changes:

- **No kernel panic at shutdown** ("complete() while dma active", issue #8): `IntelXe.kext` and `NMXAccel.kext`.
- **App icons keep all their layers** (issue #9: Safari's compass needle, WeChat's front bubble): the Metal driver
  and Mesa's Vulkan driver.
- IntelXe Manager no longer says "macOS restarted after a kernel panic" after a normal restart.
- IntelXe Manager for Windows is unchanged apart from its version; the Xe probe stick image is still
  `xe-probe-stick-0.1.0.img.zip`.

**From 0.1.5:** take the four steps, and clear the icon caches as from 0.1.6. The display boost is in `IntelXe.kext`: with 0.1.5's `IntelXe.kext` left in the
EFI, NMXAccel's display-boost requests are only counted as failed (`debug.nmxaccel_vbl_boost_fail`). 0.1.6 changes the
Metal driver, so Safari needs the new copy. Until then `install.sh --apply` makes every process use the `/Library` copy
(`NVMTLDriver.use-library`). `ssv-install.sh --apply` removes that file again, also one that 0.1.5's `install.sh` left
behind. One you made yourself stays (3.3). No `sudo rm` by hand.

What 0.1.6 changes:

- **Scan-out phase 4:** 0.1.6 no longer reads every composited frame back into system memory. A screenshot, a screen
  recording or a frame the kernel copies pages the newest frame off on demand.
- **The display boost** raises the GPU clock when a window starts after the GPU was idle.
- IntelXe Manager for Windows is unchanged apart from its version.
- 0.1.6 carries `xe-probe-stick-0.1.0.img.zip`, the same Xe probe stick image as 0.1.5.

Something misbehaves since 0.1.6? To go back to 0.1.5's behaviour for one of the changes only:

| Switch | 0.1.5's behaviour |
|---|---|
| `NVMTL_SCANOUT_READBACK=1` in `/Library/GPUBundles/nvmtl/nvrm610.conf` | The full readback of every frame; WindowServer takes it at the next restart |
| `-intelxe_nodispboost` in the boot-args, or `sudo sysctl debug.intelxe.disp_boost=0` until the next restart | The display boost off |
| `NVMTL_MESH_OBJECT=0` in the same file | Object + mesh pipelines refused |

If one of them fixes something, please send a report that names it ([Reporting a problem](#reporting-a-problem)).

**From 0.1.4:** take the four steps. 0.1.6's changes come on top of 0.1.5's, with their own switches back (From 0.1.5).
0.1.5 changes four defaults:

- **Direct submission** is on. It was opt-in in 0.1.4 (`sudo sysctl debug.intelxe.direct=1` turned it on until the
  next restart). Unattended runs with it on showed no fault.
- The Metal driver uses the **descriptor-buffer model** for applications. WindowServer stays on the classic model.
- **Video decoding goes straight through Vulkan Video** for H.264, HEVC, AV1 and VP9. libavcodec handles only what that
  path does not cover.
- The encoders **upload through the copy engine**.

Also new in 0.1.5:

- **A held boot shows the desktop on the firmware framebuffer**: Apple's own framebuffer driver on the picture the
  firmware lit. No acceleration and no Metal, one resolution; do not put the Mac to sleep in it. It needs 0.1.5's or a
  later `IntelXe.kext` in the EFI. Up to 0.1.4, on macOS 26, a held boot stayed on the Apple logo while macOS ran
  ([If it does not come up](#if-it-does-not-come-up)).
- The Arc Pro B60 (8086:e211) and Pro B50 (8086:e212) are accepted, like the B570.
- IntelXe Manager for Windows was first published with 0.1.5. 0.1.4's Windows way was the script `IntelXe-EFI.ps1`.

If video, a Metal app or a Vulkan program misbehaves, go back to 0.1.4's behaviour for that one default and please send
a report. The `NVMTL_` and `INTELXE` lines go into `/Library/GPUBundles/nvmtl/nvrm610.conf`, one line each. Processes
started afterwards take them.

| Switch | 0.1.4's behaviour |
|---|---|
| `-intelxe_nodirect` in the boot-args | Direct submission off |
| `NVMTL_DESC_MODEL=classic` | The classic descriptor model |
| `INTELXEDEC_DIRECT=0` | Video decoding through libavcodec; a list such as `h264,hevc` keeps only those codecs direct |
| `INTELXEVENC_UPLOAD=copy` | The encoders' CPU copy |
| `sudo nvram intelxe-held-display=fb`; `=ok` undoes it | A held boot on IntelXeFB without acceleration, which on macOS 26 stays at the Apple logo |

**From 0.1.3:** take the same steps as from 0.1.5. On a hybrid Intel CPU, the EFI step (the app's EFI page,
`sudo ./efi.sh --apply`, IntelXe Manager for Windows or `IntelXe-EFI.ps1`) also adds `HybridPM.kext`. If you installed
the system-volume copy, install this package's too, so that Safari gets the new Metal driver. What 0.1.4 brought:
`IntelXe.kext` (in the EFI), `IntelXeFB.kext`, `NMXAccel.kext` and the Metal driver are new (lock V2, the translator
fix, the B570's ID, the GPU clock and temperature readings, direct submission). 0.1.4 kept Mesa and the video codecs of
0.1.3, which 0.1.5 replaces. The GuC low-latency hint that keeps the GPU clock up for apps is off by default from
0.1.4; measured again on 17 November 2026, it no longer gains anything. The app's *Power and app* page (*Fast GPU
response for apps*) or `sudo touch /Library/GPUBundles/NVMTLDriver.low-latency` turns it on. Direct submission was off
as well in 0.1.4; from 0.1.5 it is on by default, and the boot-arg `-intelxe_nodirect` turns it off.

**From 0.1.2:** take the same steps as from 0.1.5. On top of 0.1.3's changes, `NMXAGDC.kext`, the video decoder and
Mesa's Vulkan driver are new too: refresh rates above the firmware's, Adaptive-Sync modes on by default, the optional
HiDPI modes at the full refresh rate, full-range video decoded as full range, WindowServer keeping its compiled
shaders. So from 0.1.3 the first seconds after login are smoother: the first login after an install compiles the
shaders once. If you installed the system-volume copy, `install.sh --apply` creates
`/Library/GPUBundles/NVMTLDriver.use-library`, because the copy holds the older Mesa. Installing this package's copy
(the app's Driver page, or `sudo ./system-volume/ssv-install.sh --apply`) removes it again (3.3); then restart.

**From 0.1.0 or 0.1.1:** take the same steps as from 0.1.5. Every kext, the Metal driver and the video libraries are
new, **`IntelXe.kext` in the EFI too**. The new kext closes a security hole: an unprivileged process could get writable
GPU mappings of pages it may only read. `--apply` also installs the boot guard's LaunchDaemon. It replaces the
allow-list of 0.1.0 and 0.1.1 (with or without the `-NotificationCenter` line 0.1.1's guide asked for), so that
Safari's GPU process, the Dock's icons and the desktop widgets use the driver again. An allow-list you changed in
another way is kept: compare it with the package's `Library/GPUBundles/nvmtl-allow.txt`. If you had installed the
system-volume copy, `--apply` makes every process use the `/Library` copy until you install this package's (3.3). That
removes `/Library/GPUBundles/NVMTLDriver.use-library` again. Check `UEFI > Output > ReconnectGraphicsOnConnect = false`
in your `config.plist` (stage 2, item 5), above all before you move OpenCore to a RELEASE build. The kernel log of
0.1.0 and 0.1.1 still named `nvram -d` to clear the boot guard; today's way is in
[If it does not come up](#if-it-does-not-come-up).

**From the private builds named B580 (before 0.1.0):** `B580.kext` is now `IntelXe.kext`, `B580FB.kext` is
`IntelXeFB.kext`, and the boot-args start with `intelxe_`. Do both halves before you reboot:

1. In the EFI, delete `EFI/OC/Kexts/B580.kext`, copy `IntelXe.kext` in its place and change its `Kernel > Add` entry
   to the paths in stage 4. Only one of the two may be in your EFI.
2. Run `sudo ./install.sh --apply`. It backs up and removes `/Library/Extensions/B580FB.kext`. `--undo` puts it back,
   and then your EFI needs `B580.kext` again.

With only one of the two, macOS comes up without the driver. On Windows, the stage 4 of `IntelXe-EFI.ps1` turns off an
earlier `B580.kext` entry. If you installed the system-volume copy of the earlier build, `--apply` creates
`/Library/GPUBundles/NVMTLDriver.use-library`, so that every process uses the `/Library` copy. Install this package's
system-volume copy (3.3), which removes `/Library/GPUBundles/NVMTLDriver.use-library` again, and reboot.

Rename the boot-args too. 0.1.x still reads the earlier names when the new one is absent and logs
`boot-arg ... is deprecated` once per name (`log show --last boot --predicate 'eventMessage CONTAINS "is deprecated"'`);
later releases read only the new names. Values and meanings are unchanged:

| Earlier name | New name |
|---|---|
| `b580surfvram=N`, `b580svwsfull=N`, `b580fds=N` | `intelxe_surfvram=N`, `intelxe_svwsfull=N`, `intelxe_fds=N` |
| `-b580off`, `-b580lazy`, `-b580nometal`, `-b580novideo`, `-b580nohugepages`, `-b580nousm`, `-b580lrcsys`, `-b580vcssingle`, `-b580nowhitelist` | `-intelxe_off`, `-intelxe_lazy`, `-intelxe_nometal`, `-intelxe_novideo`, `-intelxe_nohugepages`, `-intelxe_nousm`, `-intelxe_lrcsys`, `-intelxe_vcssingle`, `-intelxe_nowhitelist` |
| `-b580nofb`, `-b580noaccel` | `-intelxe_nofb`, `-intelxe_noaccel` |
| `-b580fboff`, `-b580fbnoscale`, `-b580fbnorates`, `-b580fbedidonly`, `-b580fbnogamma`, `-b580fbnovrr`, `-b580fbnohwcursor`, `-b580fbnoirq`, `-b580fbnoedidfix` | `-intelxefb_off`, `-intelxefb_noscale`, `-intelxefb_norates`, `-intelxefb_edidonly`, `-intelxefb_nogamma`, `-intelxefb_novrr`, `-intelxefb_nohwcursor`, `-intelxefb_noirq`, `-intelxefb_noedidfix` |
| `b580fbvrr=N`, `b580fbvrrmodes=N` | `intelxefb_vrr=N`, `intelxefb_vrrmodes=N` |

NVRAM settings and sysctls have only the new names: the variable `b580fb-vrr-modes` is now `intelxefb-vrr-modes`,
`debug.b580.*` is `debug.intelxe.*`, `debug.b580fb_*` is `debug.intelxefb_*`. The boot guard starts afresh under
`intelxe-guard` / `intelxe-accel-off`. The earlier variables (`b580-guard`, `b580-accel-off`, `b580-shutdown`,
`b580fb-shutdown`, `b580fb-vrr-modes`) are not read any more; they can stay.

**How far this was tested:** 0.1.5 ran on the B580 with its four new defaults on. 0.1.6's scan-out phase 4 ran on the
B580 at 2560x1440 and HiDPI 4096x2304; on a 3440x1440 panel it is checked only by a host test so far. The held boot on
the firmware framebuffer (0.1.5) has not yet run on the B580. We have no Pro B60 or Pro B50 and have not run one.

## Contents

| Path | Goes to |
|---|---|
| `EFI/OC/Kexts/IntelXe.kext` | the EFI, `Kernel > Add` (stage 4); the same file as in the `-efi.zip` |
| `EFI/OC/ACPI/SSDT-ARCOFF.aml`, `.dsl` | the EFI, `ACPI > Add`, after checking the path (stage 4) |
| `EFI/OC/Kexts/HybridPM.kext` | optional: the EFI, `Kernel > Add` below Lilu, for 12th-14th gen hybrid Intel CPUs and Core Ultra 200S/200V |
| `Library/Extensions/IntelXeFB.kext`, `NMXAccel.kext`, `NMXAGDC.kext` | `/Library/Extensions` (display, accelerator), via `install.sh` |
| `Library/GPUBundles/NVMTLDriverLib.bundle`, `nvmtl/`, `nvmtl-allow.txt` | `/Library/GPUBundles` (Metal driver, Mesa, codecs), via `install.sh` |
| (made by `install.sh`) | `/Library/LaunchDaemons/io.github.yusufklncc.intelxe.guard.plist`: clears the boot guard once a boot has run for a minute |
| `system-volume/` | optional: the copy of the Metal driver on the system volume (Safari on the GPU, 3.3) |
| `efi.sh` | optional, on macOS: stages 2 and 4 in the EFI OpenCore booted from, with a backup and an undo |
| `hidpi.sh` | optional: HiDPI modes for the monitor (display scaling), on and off |
| `hpmstat` | optional: per-core clocks and package power, with HybridPM loaded |
| `SHA256SUMS`, `sigcheck` | the checks `install.sh` runs |
| `SOURCES.md`, `LICENSES/` | which source and script built each binary; the licence texts |

## Reporting a problem

A report is one file named after a report ID such as `XR-1A2B3C4D`. You attach it to a GitHub issue yourself. Nothing
is uploaded.

1. Make the report: the apps' Report page (*Create a diagnostics report*), or `sh collect-macos.sh` from the
   repository's `tools/report/`.
2. Open a new issue with the bug template (*Something is broken*). Put the report ID in the first field.
3. Drag the file into the description box. Say what you did, what you expected and what happened instead.

Please do not post raw system reports: they carry serial numbers.

**macOS does not start?** Turn boot logging on first ([above](#if-it-does-not-come-up)) and boot the failing way once
more. Then `collect-macos.sh --boot-logs`, `collect-windows.ps1 -BootLogs` or the Report page's *Boot logs* add
OpenCore's logs and saved panics from the EFI.

**An Intel GPU the driver does not support yet?** Open a *Support for my Intel GPU* issue with the Linux report
(`tools/report/collect-linux.sh`). The Xe probe stick (`xe-probe-stick-VERSION.img.zip`, when the release has it) makes
that report on a PC without Linux. It boots offline, keeps the disks read-only and writes the report to the stick.
IntelXe Manager for Windows writes and reads it; details in `tools/probe-stick/README.md`.

**Background.** The repository's `tools/report/` collects logs and removes serial numbers, UUIDs, MAC addresses and
user names first. The apps' Report page runs it.

**How far this was tested:** The Xe probe stick is experimental: tested in QEMU and written to a real USB stick, not
yet booted on real hardware.
