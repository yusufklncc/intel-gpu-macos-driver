# macOS 27 ("Golden Gate") and this stack: what runs, what breaks, what it would take

> Design note with its date (2026-11-29, branch `research27`). It records research done on the build Mac (Apple
> silicon, macOS 27.2.1, build 26B131) and the state of that day, not the current status. Nothing here was run on the
> B580: no macOS 27 install exists on an Intel PC we control. Every "present"/"resolved" below is a static check of
> binaries (symbols, vtable sizes, Objective-C runtime lists under Rosetta), not a run.

## 0. Summary

* **Apple ships macOS 27 for Apple silicon only.** Its executables are arm64e-only (launchd, WindowServer, kmutil and
  xpcproxy checked; Liberator runs about 445 Apple programs through its interpreter), there is no Intel installer, no
  Intel `boot.efi` and no Intel kernel collection. What survives for x86_64 is the kernel itself (in the OS image and in
  the Kernel Debug Kit), x86_64 builds of the kernel extensions (KDK only) and x86_64 frameworks (only inside the
  Rosetta cryptex's dyld cache, signed for 16 KB pages). macOS 27 on a PC therefore needs a third-party bring-up that
  supplies the rest. NullMoth's **Liberator** (Beta 6, 0.6.0, macOS 27.2 26B123 only) is the one known to boot: one
  desktop PC, Intel CPU, RTX 50 card, an interpreter for Apple's arm64-only programs (WindowServer included).
* **Our binaries link against macOS 27 as they are.** Checked against the 27.2 KDK and the 27.2.1 x86_64 dyld cache:
  every import of IntelXe, IntelXeFB, NMXAccel, NMXAGDC, the Metal plugin, the translator, `nvmtl-air-dis`, Mesa ANV,
  the VideoToolbox codecs, `libcglzink` and IntelXe Manager resolves. **IOAcceleratorFamily2 (491), IOGraphicsFamily
  and AppleGraphicsDeviceControl have exactly the exported symbols and vtable sizes of 26.7.1**, so NMXAccel's
  Tahoe vtable forwarding (`tahoe_fwd.h`) stays valid. `MTLIOAccelDevice`, `initWithAcceleratorPort:` and the
  `MetalPluginName` / `MetalPluginClassName` lookup are still in Metal 27 (x86_64 and arm64e), and every required
  `MTLDevice` / `MTLDeviceSPI` selector is implemented by `NVMTLDevice` or its superclasses.
* **What does not carry over is the platform, not the driver:** the kernel collections our AuxKC links against, the
  installer (`install.sh` links the AuxKC with the running system's `kmutil`, which on 27 is arm64-only), WindowServer
  running as an interpreted arm64 guest (our plugin decides things by `getprogname()`), CoreDisplay's `useIOP_onIG`
  switch, and HybridPM's Lilu version range.
* **Effort:** ~2 days of our own changes before a first try; then a macOS 27 volume on the test machine through
  Liberator (its kit, its build only) and 1-2 weeks of night runs to an accelerated desktop. Parity with Tahoe is open-
  ended and gated on Liberator (no Wi-Fi for the test machine's BE202, Spotlight, several Apple apps). Recommendation:
  keep Tahoe the supported system; treat 27 as an experiment on a second volume of the SN550; ship nothing for 27
  before Liberator leaves beta (§5).

Licensing: Liberator is under the PolyForm Noncommercial License 1.0.0. Its README, CHANGELOG, `docs/`, kit manifest
and scripts were **read** (clone of `github.com/nullmoth/liberator` at `5a067c1`, 29 Nov 2026) to learn what macOS 27
needs; **no code, data or patch was copied** into this repository, and none of the steps below reuses its files. Where
we would depend on it, it is as a separate install the user runs (as with OpenCore), never as vendored material.

## 1. Does macOS 27 run on x86_64 PCs at all?

Checked on the build Mac (27.2.1, 26B131) unless a KDK is named:

| Evidence | Result |
|---|---|
| `file /sbin/launchd`, `.../SkyLight.framework/Resources/WindowServer`, `/usr/bin/kmutil`, `/usr/libexec/xpcproxy` | arm64e + arm64e.x1 only; no x86_64 slice |
| `/System/Library/Kernels/kernel` | **x86_64**, `Darwin Kernel Version 27.2.0 ... xnu-13432.41.4~25/RELEASE_X86_64` (next to the arm64e `kernel.release.t*`) |
| KDK 27.2 (26B123, dortania/KdkSupportPkg, SHA-256 `c582c072...`, the one Liberator pins) | x86_64 `kernel` (SHA-256 `3c931751...`) and x86_64 builds of the families: IOPCIFamily, IOGraphicsFamily 600, IOAcceleratorFamily2 491, IOSurface, AppleGraphicsDeviceControl 8.1.12 (universal or x86_64 Mach-O). No Intel kernel collections (only `kernelcache.release.mac*` manifests) |
| x86_64 user space | only `/System/Volumes/Preboot/Cryptexes/Rosetta/System/Library/dyld/dyld_shared_cache_x86_64` (+ `.01`-`.06`, 2.4 GB, 3945 images). Its code directory says **page size 2^14**; the Intel kernel maps and validates 4 KB pages, so it cannot be used as shipped |
| GPU drivers in that cache | AGX bundles, `AppleMetalOpenGLRenderer`, paravirt only: **no AMD or Intel Metal/GL bundle**. Liberator's own doc says it: "macOS 27 for Intel has no graphics drivers of its own" |
| macOS 27.2 SDK (`MacOSX27.2.sdk`) | still lists `x86_64-macos` in the `.tbd` targets (Rosetta apps are still built), but marks the Mac-only device API deprecated "Not applicable on Apple Silicon" / "Never supported on Apple Silicon": `lowPower`, `headless`, `removable`, `location`, `peerGroupID`, `MTLGPUFamilyMac2`, the device notifications, `depth24Stencil8PixelFormatSupported` (`MTLDevice.h`, 26.5 vs 27.2 diff) |

So: no, not from Apple. Yes, through Liberator, which supplies what is missing.

### 1.1 What Liberator does (README, CHANGELOG, `docs/`, `kit/v3-kit.json`, `kit/*/`, `stock27/README.md`)

| Piece | What it does |
|---|---|
| Lay-down (`kit/laydown/lay-down-27.sh`) | Downloads Apple's `UniversalMac_27.2_26B123_Restore.ipsw`, puts the OS image on two new APFS volumes beside the running 15/26 system; copies **the running system's Intel `boot.efi`** (Apple's 27 image carries none); copies the Rosetta image's x86_64 dyld cache to `/System/Library/dyld/` with a re-hashed 4 KB-page signature (`cache4k`); turns off services that cannot run on a PC (watchdogd, centaurid, ...) |
| Kernel collections (`make-kernel-collections.sh`) | `BootKernelExtensions.kc` / `SystemKernelExtensions.kc` built from the 26B123 KDK's x86_64 kernel and kexts plus bsdiff deltas (link data and their changes); checksum-pinned. The boot KC is forced to contain IOSurface, IOGraphicsFamily, IOAcceleratorFamily2, AppleGraphicsDeviceControl and IOAudioFamily (`force`, min kernel 27) |
| Auxiliary KC | Linked **from the old macOS** with `kmutil create -n aux -a x86_64 --allow-missing-kdk --build 26B123 -z --no-authentication --kernel ...` against exactly that boot KC (`kit/driver_test/install-igpu.sh`); loaded at start by an added `com.apple.kernelmanagement.auxkcload` daemon and `/usr/libexec/auxkcload` (`stock27/vm/sys_added.txt`). An AuxKC is refused by any other boot KC (`install-driver.sh`) |
| Kernel patches | 14 hash-identified patches plus two own ones ("Remove non-monotonic time check" in `thread_invoke` / `thread_dispatch`), for kernel `3c931751...` only |
| Kexts injected by OpenCore | `a2x_exec_hook` (first), Lilu, a platform driver set (`A2XACPIPlatform`, `NetArm2x86IOAPIC`, `AppleRTC`, EFI runtime/NVRAM, SMBIOS, USB HID routing), the GPU driver. Capped at kernel 26.99 (not loaded on 27): WhateverGreen, AppleALC, NVMeFix, RestrictEvents, AMFIPass, every Wi-Fi/Bluetooth kext (AirportItlwm, itlwm, IntelBluetooth*, Brcm*); IOSkywalkFamily blocked |
| arm64 user space | An exec hook (kext) hands every arm64 executable to an **interpreter host** that maps the arm64 binary, binds its imports with `dlsym` to the **x86_64 frameworks** and interprets its own code (`source/interp/host.c` header). So WindowServer's code is interpreted, while SkyLight, QuartzCore, CoreDisplay and Metal run natively as x86_64. An Intel Sandbox policy is supplied (27 ships none for Intel) |
| boot-args (kit) | `-v -lilubetaall -vsmcbeta -no_compat_check debug=0x100100 a2xbootarm=1 a2x_conlive=1 pci_log=0x201 pci_log_mode=0x2`, plus per-path ones (`gfxrst=4 nvrmholdcap=180` NVIDIA; `nmxintel=3 nmxamd=3` its own iGPU driver) |
| SIP / AMFI / SMBIOS | `csr-active-config` `ff0f0000` (0xFFF), `SecureBootModel Disabled`, SMBIOS `Mac15,14` (an Apple silicon model; Beta 6 makes About This Mac show an M-series chip). The README: "System Integrity Protection is lowered and Apple's code-signing enforcement is off"; the exec-hook source assumes `amfi_get_out_of_my_way=1` (`stock27/hook/a2x_adopt.c`) |
| Graphics | Paths `nvidia` (its NVRM), `apple` (the machine's own Tahoe driver relinked, WhateverGreen/WhateverXe kept loading) and `test` (its own AMD/Intel driver NMXGPU + NMXAccel). The window server is started by a gate once the display is ready (`kit/system/bringup/ws-gate.sh`); **"on macOS 27.2 a window server that finds an accelerator without display pipe capabilities picks the software compositor with no destination and the session dies"** (`install-igpu.sh` header); the gate sets CoreDisplay's `useIOP_on<vendor>` (`useIOP_onNVIDIA`, `useIOP_onIG` for Intel) and withholds `MetalPluginName` until the pipe is armed |
| Limits (README, Beta 6) | one tested PC; no Wi-Fi except RTL8922AE, no Bluetooth; Books/Journal/Maps/Reminders/Voice Memos broken; Spotlight search broken; SIP lowered; Apple updates must not be installed (a new build starts without the kit's files); **every installer refuses any build but 26B123** - the build Mac is already on 26B131 |

## 2. Our stack against macOS 27, piece by piece

### 2.1 Kernel extensions

Undefined symbols of the rc018b builds (`nm -u`) against the 27.2 KDK x86_64 kernel and the five families above:

| kext | imports | unresolved on 27.2 | note |
|---|---|---|---|
| IntelXe | 460 | 2: `IOService::_RESERVEDIOService0/1` | see below |
| IntelXeFB | 407 | 4: the same two + `IOFramebuffer::_RESERVEDIOFramebuffer1/2` | see below |
| NMXAccel | 894 | 0 | |
| NMXAGDC | 355 | 0 | |
| HybridPM | 317 | the two `_RESERVEDIOService*` + Lilu's own API | Lilu resolves at load |

The `_RESERVED*` names are **not a macOS 27 change**: those slots have been used since 10.9 (IOService) and 10.13
(IOFramebuffer); MacKernelSDK's headers declare them "unused" below that deployment target
(`IOKit/IOService.h` 496-501, `IOKit/graphics/IOFramebuffer.h` 411-437), and the 26.7.1 kernel/IOGraphics do not
export them either. The link's vtable patching resolves them by slot on Tahoe today; it does on 27 the same way.

Families, 26.7.1 KDK (25G241) against 27.2 KDK (26B123), x86_64 slices:

| family | 26.7.1 | 27.2 | exported symbols | vtables (size of every `__ZTV*`) |
|---|---|---|---|---|
| IOAcceleratorFamily2 | 487.4.4 | 491 | 2970 = 2970, none added or removed | 124, **all the same size** |
| IOGraphicsFamily | 600 | 600 (rebuilt) | 1207, identical | 55, all the same |
| AppleGraphicsDeviceControl | 8.1.12 | 8.1.12 (rebuilt) | 98, identical | 5, all the same |
| IOPCIFamily | | | 5 removed (`isInitializing`, `busyStateChange`, `pauseTimerHandler`, two trace calls), 9 added (`lookupCapability`, `getWorkLoop` overrides, WC device memory); none used by IntelXe | 23, all the same |
| IOSurface | | | 5 removed (none used), 77 added | 53; only `IOSurfaceRoot::MetaClass` grew |
| kernel | xnu-12377.161 | xnu-13432.41 | 144 removed / 753 added; none of the removed is imported by our kexts | 306; IOService, IOUserClient, IOMemoryDescriptor, OSObject unchanged; 8 others differ (`OSMetaClassBase`, `IOUserClient2022`, `IOPerfControlClient`, four MetaClass vtables), none subclassed by us |

Consequences:

* NMXAccel's 26 build (`nullmoth/kexts/NVRM/accel/gen_tahoe_fwd.py` → `tahoe_fwd.h`, generated from 26's
  IOAcceleratorFamily2) matches 27.2's vtables. [`DESIGN-os-update-guard.md`](DESIGN-os-update-guard.md) §1 predicted
  "either fails to link or links with wrong slots" for 26 → 27: for 27.2 that row is answered, it links with the same
  slots. (An in-place 26 → 27 update does not arise on a PC: Liberator has to report an Apple silicon board before
  Software Update lists macOS 27 at all, CHANGELOG Beta 5/6.)
* The families must be **in the boot KC**, which Apple does not build for Intel; Liberator's does (its `force` list).
* HybridPM: its Lilu configuration stops at `KernelVersion::Tahoe` (`kernel/HybridPM/HybridPM.cpp` 292-300), so it
  needs Liberator's `-lilubetaall` or a raised maximum once Lilu names Darwin 27. Its XCPM request-writer pattern was
  scanned in both kernels: exactly one match, at `_xcpm_enable_pstate_ctrs+0x1190` on 26.7.1 and **+0x1150 on 27.2.1**;
  `_xcpm_enable_pstate_ctrs`, `_mp_rendezvous_no_intrs`, `_cpu_number` are exported. Not run.
* IntelXe's GuC/HuC load, memory and PCI paths use only KPIs present on 27. The KDK families are what Liberator's KC
  contains; a KC built differently would need the same check again.

### 2.2 The Metal plugin (`NVMTLDriver.bundle`)

The plugin links Foundation, Metal, IOSurface, IOKit, CoreFoundation, libobjc, libSystem (`dyld_info -linked_dylibs`;
min OS 15.0, SDK 26.5). The x86_64 dyld cache of 27.2.1 was extracted with Apple's `/usr/lib/dsc_extractor.bundle`
(Metal 383.1, against 373.2 in SDK 26.5):

* **Imports:** all 412 (`dyld_info -imports`, including the weak MTL4 ones) are exported by the 27 x86_64 libraries.
* **Dynamic lookups:** `VTRegisterVideoEncoderWithInfo`, `VTRegisterVideoDecoderWithInfo`,
  `VTRegisterSupplementalVideoDecoderIfAvailable`, `sandbox_check` present; classes `MTLIOAccelTexture`,
  `MTLIOAccelResourcePool`, `MTLIOAccelPooledResource`, `MTLCompiler`, `MTLArchitecture`, `MTL4ComputePipelineDescriptor`
  exported; the hard-coded paths of the GL lowering (`NVMTLGL.m` 9-10: `GPUCompiler.framework/Versions/32023/Libraries/
  libLLVM.dylib`, `AppleMetalOpenGLRenderer.bundle/.../libGLDPlugin32023.dylib`) and `MTLCompiler.framework` (versions
  32023 and 32024) are in the cache with `oglCodeGenServiceInitialize` and
  `oglCodeGenServiceGenerateIRWithPluginDataAndPluginReturnData`; `CoreDisplay.framework/.../default.metallib` is on the
  system volume. (`MTLCompilerReleaseReply` is looked up in the vendor compiler plugin, not in Apple's.)
* **Plugin discovery:** the strings `MetalPluginName`, `MetalPluginClassName`, `IOAccelerator` are in the x86_64 Metal.
* **Objective-C, at run time** (an x86_64 test program under Rosetta on the build Mac, i.e. the same Metal binary an
  Intel 27 would run): `MTLIOAccelDevice` exists with 89 methods, `initWithAcceleratorPort:` among them, superclass
  `_MTLDevice` (714 methods). Apple's own device on 27 is `AGXG13XDevice : AGXG13XFamilyDevice : IOGPUMetalDevice :
  _MTLDevice`: **no Apple driver uses `MTLIOAccelDevice` any more**; it is kept, but nothing guarantees it in 28.
* **Protocol coverage:** `MTLDevice` has 138 required methods and `MTLDeviceSPI` 439 on 27; every one is implemented
  by `NVMTLDevice` or a superclass. Five `NVMTLDevice` methods have no counterpart in 27's protocols or base classes
  (`getTimestampFrequency`, `gpuCoreCount`, `load`, `receive:`, `tileSizeWithTextureType:pixelFormat:sampleCount:`):
  dead overrides, harmless.
* **New in 27** (SDK 26.5 → 27.2 headers; `MTL4*`/tensor additions aside), not implemented by our object classes:
  `MTLTexture.minLOD`, `MTLComputePipelineState.forwardProgressUsage` and
  `recommendedPersistentThreadgroupsPerGridForThreadsPerThreadgroup:`, the tensor copies with a plane
  (`copyFromTensor:...sourcePlane:...` in blit/MTL4 compute encoders). Only an app built for 27's new API sends them; it
  would get "unrecognized selector". Cheap to add (stubs or the forwarding in `NVMTLForward.m`).
* **Process identity:** the plugin chooses WindowServer behaviour by `getprogname()` in about ten places
  (`NVMTLEventSync.m` 209, 371, 497, 507, 730; `NVMTLDevice.m` 447, 479, 534, 563, 596). Under Liberator, WindowServer
  is an arm64 guest inside the interpreter host; whether `getprogname()` there returns `WindowServer` is **unknown**
  (Beta 6 says privacy prompts now name the guest program, which suggests the identity is carried). First thing to log.
* Not checkable here: behaviour. Liberator runs NullMoth's own NVIDIA Metal plugin (the code ours derives from) on 27,
  which says the x86_64 Metal plugin path works there; ours has diverged (MTL4, ICBs, VideoToolbox in-process).

### 2.3 The rest of user space

All against the 27.2.1 x86_64 cache, imports from our own libraries excluded:

| binary | system imports | unresolved |
|---|---|---|
| `libvulkan_intel.dylib` (Mesa ANV) | 331 | 0 |
| `libnvmtl_translate.dylib`, `nvmtl-air-dis` | 59, 20 | 0 |
| `libintelxevenc.dylib`, `libintelxeav1dec.dylib` | 170, 129 | 0 |
| `libcglzink.dylib` (x86_64) | 85 | 0 |
| IntelXe Manager (x86_64 slice) | 1439 | 0 (673 Swift/SwiftUI/Charts symbols are re-exports the extracted files do not list; all found with `dlsym` in an x86_64 process under Rosetta) |

FFmpeg's `libavcodec`/`libavutil` were not in the kits on hand and were not checked (they import only libSystem-level
symbols).

### 2.4 Install and boot path

| Piece | Tahoe today | macOS 27 |
|---|---|---|
| `IntelXe.kext` | OpenCore `Kernel > Add` | the same, into Liberator's boot KC |
| IntelXeFB, NMXAccel, NMXAGDC | `/Library/Extensions`, AuxKC linked by `release/install.sh` (168-169: `kmutil create -n aux --volume-root / ... -B/-S` the running KCs) | `kmutil` on 27 is arm64-only (interpreted at best). Link the AuxKC **from Tahoe** against the 27 volume's KCs, as Liberator's own installers do, and let its `auxkcload` load it. One AuxKC per system: it must hold whatever else Liberator puts there |
| Liberator's graphics path | n/a | it would pick `test` for a B580-only PC: NMXGPU must not claim 8086:E20B/E20C. Needs a "foreign GPU driver" choice from Liberator (lay-down, KCs, system package, no GPU package) |
| WindowServer start | launchd | Liberator's gate; it needs a display pipe on the accelerator (NMXAccel has one, nullmoth 3.x) and `useIOP_onIG` set in `/Library/Preferences/com.apple.CoreDisplay` (key present in 27's x86_64 CoreDisplay; on Tahoe we never set it) |
| `install.sh` version gate | `macos_support()` (88-95): 26.7 ok, 15 ok | answers `no` for 27; the app's `supportByMajor` likewise (`app/Sources/SelfTest.swift` 305, 373) |
| boot-args | `amfi_get_out_of_my_way=0x1`, ours | Liberator's set (above) plus ours; `-lilubetaall` for HybridPM |
| EFI rules (`efi-rules.json`) | SMBIOS, quirks for 26 | SMBIOS becomes an Apple silicon model (`Mac15,14`), `SecureBootModel Disabled`, csr 0xFFF: a separate rule set, owned by Liberator's flow |
| Wi-Fi on the test machine (BE202, patched AirportItlwm) | works | none: capped at 26.99 |
| System-volume copy of the plugin (Safari) | `ssv-install.sh` | Liberator already writes the 27 system volume; a copy there would have to join its `sys_added` list or be lost at each kit update |

## 3. What needs rebuilding, what may break

* **No rebuild is needed to link.** Rebuilding with the 27.2 SDK is not required (and the CLT 26.5 SDK keeps the
  15.0 deployment target).
* **Small source changes (ours):** HybridPM's maximum kernel version; plugin stubs for 27's new selectors; an opt-in
  "golden gate" mode in `install.sh` (link the AuxKC for a named 27 volume from Tahoe, `useIOP_onIG`, no
  `ssv-install.sh`), the Manager's version gate; log `getprogname()` and the process image path at plugin load.
* **May break, in order of likelihood:**
  1. WindowServer bring-up under the interpreter: our plugin's WindowServer-only paths (`getprogname`), IOSurface/
     IOAccel user-client calls made from interpreted code (they go through native x86_64 IOKit, so probably fine),
     timing (an interpreted WindowServer is slower; the plugin's present pacing assumes native timing).
  2. CoreDisplay/IOPresentment on 27 without `useIOP_onIG`, or with it but without the pipe capabilities 27 wants
     (Liberator: software compositor "with no destination", session dies).
  3. The AuxKC: our kexts plus Liberator's, against its exact boot KC; any kit update relinks.
  4. GuC/HuC/DMC load, interrupts, MSI: same kernel KPIs, but a different platform driver (`A2XACPIPlatform` instead of
     AppleACPIPlatform) under IntelXe.kext's PCI and ACPI paths (ASPM, `_DSM`, SSDT-ARCOFF).
  5. Metal 27 behaviour changes behind unchanged selectors (none known; Liberator's NVIDIA plugin works).
* **Will not work:** Wi-Fi/BT on the test machine; Apple updates beyond the kit's build; anything that needs Apple's
  arm64-only daemons Liberator has not fixed yet (Spotlight results).

## 4. Step plan

| # | Step | Where | Effort |
|---|---|---|---|
| 0 | This research | build Mac | done |
| 1 | Host-only: HybridPM range, plugin stubs for 27's selectors, a Rosetta test that loads `NVMTLDriver.bundle` into an x86_64 process on the build Mac and checks class registration and protocol coverage against 27's Metal (no GPU; catches the next Metal change early), `install.sh --golden-gate <volume>` dry run | build Mac | 1-2 days |
| 2 | Ask NullMoth for a "foreign GPU driver" choice in Liberator (or run its lay-down/KC/system installers alone, which they support by hand: `sudo bash install-system.sh --system ... --data ...`) | - | their time |
| 3 | macOS 27.2 (26B123) on new volumes of the SN550 beside Tahoe; USB stick keeps the proven EFI for F8 recovery. First boot framebuffer-only: IntelXe + IntelXeFB, no NMXAccel (Liberator's own staging: software compositor on the framebuffer) | test machine | 1 day + downloads (~92 GB free needed) |
| 4 | NMXAccel + plugin: `useIOP_onIG`, the gate, `getprogname` log, Metal smoke tests (`mtl_smoke`, `mtl_props`), then the desktop | test machine, night runs | 3-5 days |
| 5 | Apple GL, VideoToolbox, zink, the Manager on 27; sleep/wake; a regression list against Tahoe | test machine | 1-2 weeks |
| 6 | Packaging: a 27 package only after Liberator's kit follows Apple's builds | - | open |

Total to an accelerated 27 desktop on the B580: about 2 days of our changes plus 1-2 weeks of test time, if Liberator's
base boots the test machine (Z790 board, hybrid Intel CPU, B580 as the only display GPU: not a configuration Liberator has run). Feature parity:
open-ended.

## 5. Recommendation

macOS 27 on PCs exists only as Liberator's beta, pinned to one Apple build, with SIP and code signing off and an
interpreter under every Apple program. The driver side is in good shape (it links, the accelerator family did not
move), so the cost of trying is mostly test-machine time. Keep Tahoe 26.7.x the supported target. Do steps 1-2 now
(cheap, and step 1's Rosetta test is useful for Tahoe too); do 3-5 when Liberator supports a non-NVIDIA discrete GPU
or when a user asks. Watch two things for macOS 28: whether `MTLIOAccelDevice` and the x86_64 IOAcceleratorFamily2
survive (no Apple driver uses either on 27), and whether the KDK keeps x86_64 kexts at all.

## 6. How this was checked (reproducible on the build Mac)

* `dsc_extractor.bundle` (`dyld_shared_cache_extract_dylibs_progress`) on the Rosetta cryptex cache → per-image files;
  `nm -gUj` for exports, `dyld_info -imports` / `-linked_dylibs` / `-objc` for our binaries.
* KDKs 25G241 (26.7.1) and 26B123 (27.2) from dortania/KdkSupportPkg, expanded with `pkgutil --expand-full` (no
  scripts run); vtable sizes from `nm -n -m` (distance from each `__ZTV*` to the next symbol in its section).
* An x86_64 Objective-C probe (`class_copyMethodList`, `protocol_copyMethodDescriptionList` over adopted protocols)
  run with `arch -x86_64`; the Manager's Swift imports checked with `dlsym` in the same way.
* Liberator read at `5a067c1`; nothing executed from it.
