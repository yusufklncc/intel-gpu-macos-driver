# Linux xe workarounds and tunings on BMG, audited against IntelXe / IntelXeFB (waaudit, 2026-12-04)

> Design note with its date: it records the audit and the state of that day, not the current status. Branch `waaudit`
> (from `rc018c`), untested on hardware on that day (build and host tests only). **Status: shipped in 0.1.8**, which
> ran on the B580 on 6-7 Dec.

Scope: every hardware workaround (WA) and tuning that Linux xe applies to the Arc B580. The B580 is BMG-G21: graphics IP
20.01 (Xe2_HPG), media 13.01 (Xe2_LPM, standalone media GT), display 14.01 (Xe2_HPD).

The audit was prompted by Wa_22019338487 (the GGTT write counter). A previous check had found it missing on BMG's
primary GT. It is implemented on branch `ggttwa` (3f73292), which `rc018c` does not contain.

The rare GuC `MEMORY_CAT_ERROR` type 1 on a render context (DESIGN-cat-fault.md; fixed in 0.1.8 by command-level GPGPU
preemption) is why this audit looks hardest at items that touch the render/compute engines, the GuC, memory and caches.

## Sources

- **Linux:** `~/hackintosh/dl/linux-xe` (git, `v7.3-19016-gabf8c33470f7`, 2026-10-30, the v7.4 merge window), in
  `drivers/gpu/drm/xe/`. Line numbers below are from this tree.
  - Display: `~/hackintosh/work/uapi/linux/drivers/gpu/drm/i915/display/` (same commit).
- **Newer Linux:** torvalds/linux master `007722b8211f` (2026-12-03). These files were fetched and diffed:
  - `xe_wa.c`, `xe_wa_oob.rules`, `xe_device_wa_oob.rules`, `xe_tuning.c`, `xe_guc_ads.c`, `xe_guc.c`,
    `xe_hw_engine.c`, `xe_reg_whitelist.c`, `xe_lrc.c`, `xe_mocs.c`, `xe_gt.c`, `xe_pat.c`
  - `intel_display_wa.[ch]`
  - Also checked: the 54 xe commits since 2026-10-30.
- **Rule matching:** `tools/waaudit/xe_rtp_match.py <xe dir>` evaluates every RTP table and OOB rule with xe_rtp.c's
  semantics for a device with standalone media:
  - `GRAPHICS_*` items match only on the primary GT;
  - `MEDIA_*` items match only on the media GT (`xe_rtp.c` `rule_match_item`).
  - It reports what matches BMG per GT and engine class. The tables below were checked against its output, so no entry
    was skipped.

## 1. GT, engine and LRC workarounds (`xe_wa.c`)

"P" = primary GT, "M" = media GT. Our line numbers are on branch `waaudit`.

| id | Linux (file:line, rule) | what | IntelXe |
|---|---|---|---|
| 16021867713 | xe_wa.c:151 gt_was, MEDIA 1300-3002, VIDEO_DECODE, FOREACH_ENGINE | VDBOX_CGCTL3F1C MFXPIPE_CLKGATE_DIS | present, IntelXe.cpp:3602 (M) |
| 14019449301 | xe_wa.c:157 gt_was, MEDIA 1301-2000, VIDEO_DECODE | VDBOX_CGCTL3F08 CG3DDISHRS_CLKGATE_DIS | present, IntelXe.cpp:3603 |
| 16028005424 | xe_wa.c:162 gt_was, GFX 3000-3005 OR MEDIA 1301-3500 | GUC_INTR_CHICKEN DISABLE_SIGNALING_ENGINES (M only on BMG) | present, IntelXe.cpp:3624 |
| 16025250150 | xe_wa.c:255 gt_was, GFX 2001 | LSN_VC_REG2 weights = 1; LSC_CHICKEN_BIT_0_UDW L3_128B_256B_WRT_DIS | present, IntelXe.cpp:3231-3232 |
| FtrPerCtxtPreemptionGranularityControl | xe_wa.c:345 engine_was, GFX >= 2000, RENDER | FF_SLICE_CS_CHICKEN1 FFSC_PERCTX_PREEMPT_CTRL | present, IntelXe.cpp:2997 (+ GuC list) |
| 18032247524 | xe_wa.c:352, GFX 2001-2004, first render/compute | LSC_CHICKEN_BIT_0 SEQUENTIAL_ACCESS_UPGRADE_DISABLE | present, IntelXe.cpp:3233 |
| 16018712365 | xe_wa.c:357, same | LSC_CHICKEN_BIT_0_UDW XE2_ALLOC_DPA_STARVE_FIX_DIS | present, IntelXe.cpp:3232 |
| 14020338487 | xe_wa.c:362, same | ROW_CHICKEN3 XE2_EUPEND_CHK_FLUSH_DIS | present, IntelXe.cpp:3234 |
| 14018471104 | xe_wa.c:367, same | LSC_CHICKEN_BIT_0_UDW ENABLE_SMP_LD_RENDER_SURFACE_CONTROL | present, IntelXe.cpp:3232 |
| 16021639441 | xe_wa.c:377, GFX 2001-2004 OR MEDIA 1301-2000, all engines | CSFE_CHICKEN1 GHWSP_CSB_REPORT_DIS, PPHWSP_CSB_AND_TIMESTAMP_REPORT_DIS | present, IntelXe.cpp:3218 (P), 3599 (M) |
| 14021402888 | xe_wa.c:385, GFX 2001-3005, RENDER | HALF_SLICE_CHICKEN7 CLEAR_OPTIMIZATION_DISABLE | present, IntelXe.cpp:3235 |
| 13012615864 | xe_wa.c:389, GFX 2001-3005, first r/c | TDL_TSL_CHICKEN RES_CHK_SPR_DIS | present, IntelXe.cpp:3236 |
| 18041344222 | xe_wa.c:394, GFX 2001-3000, first r/c, discontiguous DSS groups | TDL_CHICKEN EUSTALL_PERF_SAMPLING_DISABLE | present (conditional), IntelXe.cpp:3247; not applicable on the B580 (DSS 0xfffff, contiguous: rb7p report) |
| 18034896535, 16021540221 | xe_wa.c:537, GFX 2001-2004, first r/c | ROW_CHICKEN4 DISABLE_TDL_PUSH | present, IntelXe.cpp:3237 |
| 16018737384 | xe_wa.c:549, GFX 2001-2999, first r/c | ROW_CHICKEN EARLY_EOT_DIS | present, IntelXe.cpp:3238 |
| 14019811474 | xe_wa.c:554, GFX 2001, first r/c | LSC_CHICKEN_BIT_0 WR_REQ_CHAINING_DIS | present, IntelXe.cpp:3233 |
| 14021821874, 14022954250 | xe_wa.c:559, GFX 2001-2002, first r/c | TDL_TSL_CHICKEN STK_ID_RESTRICT | present, IntelXe.cpp:3236 |
| 16023105232 (engine) | xe_wa.c:583, MEDIA 1301-3000 OR GFX 2001-3001, all engines (master: 1301-3002 / 2001-3005, same for BMG) | RING_PSMI_CTL RC_SEMA_IDLE_MSG_DISABLE | present, IntelXe.cpp:3219 (P), 3600 (M) |
| 14019877138 | xe_wa.c:656 lrc_was, GFX 1255-2004, RENDER | XEHP_PSS_CHICKEN FD_END_COLLECT | present, xe_core.cpp queueCreate LRI (context prologue) |
| 14019386621 | xe_wa.c:660 lrc_was, GFX 2001-2004, RENDER | VF_SCRATCHPAD XE2_VFG_TED_CREDIT_INTERFACE_DISABLE | present, same LRI |
| 14019988906 | xe_wa.c:664 | XEHP_PSS_CHICKEN FLSH_IGNORES_PSD | present, same LRI |
| 18033852989 | xe_wa.c:668 | XEHP_COMMON_SLICE_CHICKEN1 DISABLE_BOTTOM_CLIP_RECTANGLE_TEST | present, same LRI |
| 15016589081 | xe_wa.c:672 | CHICKEN_RASTER_1 DIS_CLIP_NEGATIVE_BOUNDING_BOX | present, same LRI |
| 14021567978 | xe_wa.c:736, GFX >= 2001, RENDER | CHICKEN_RASTER_2 TBIMR_FAST_CLIP | present, same LRI |
| 14020756599 | xe_wa.c:758, GFX 2001, RENDER (the 2004 / MEDIA_ANY_GT(2000) entry at :741 does not match) | WM_CHICKEN3 HIZ_PLANE_COMPRESSION_DIS | present, same LRI |
| 14021490052 | xe_wa.c:762, GFX 2001, RENDER | FF_MODE DIS_MESH_(PARTIAL_)AUTOSTRIP; VFLSKPD DIS_(PARTIAL_)AUTOSTRIP | present, same LRI (FF_MODE as one RMW-derived value, `gFfMode`, xe_core.cpp:1925) |
| 22021007897 | xe_wa.c:771, GFX 2001-2002, RENDER | XEHP_COMMON_SLICE_CHICKEN4 SBE_PUSH_CONSTANT_BEHIND_FIX_ENABLE | present, same LRI |

Every register offset, bit and masked/MCR flag above was checked against `regs/xe_gt_regs.h` / `xe_engine_regs.h` /
`xe_guc_regs.h`. They all match, including the LSN_VC_REG2 field mask 0xfffff000 → 0x11111000.

There is one mechanism difference. Linux reads MCR registers through `xe_gt_mcr_unicast_read_any` (steered to a
non-terminated instance) before a read-modify-write. IntelXe reads with the default steering. On the B580 (full G21
die, DSS 0xfffff) every instance exists, so the values are the same.

## 2. Tunings (`xe_tuning.c`), engine default state (`xe_hw_engine.c`), whitelist

| item | Linux | IntelXe |
|---|---|---|
| Tuning: L3 cache | xe_tuning.c:37, GFX 2001-3499: XEHP_L3SQCREG5 PWM timer 0x7f | present, IntelXe.cpp:3240 |
| Tuning: Compression Overfetch | :47, flat CCS: CCCHKNREG1 clr ENCOMPPERFFIX, set L3CMPCTRL | present, :3241 |
| Tuning: compressible partial write overfetch | :58 L3SQCREG3 COMPPWOVERFETCHEN | present, :3242 |
| Tuning: L2 Overfetch Compressible Only | :66 L3SQCREG2 COMPMEMRD256BOVRFETCHEN | present, :3243 |
| Tuning: Stateless compression control | :78 (P) / :83 (M, MEDIA >= 1301) STATELESS_COMPRESSION_CTRL format 0 | present, :3244 (P), :3625 (M) |
| media L3 / overfetch tunings | :42, :52, :62, :72: MEDIA >= 2000 | not applicable (media 13.01) |
| Tuning: Disable NULL query for Anyhit | :123, first render/compute (master: RENDER; the same engine on BMG) | present, :3239 + GuC list :2519 |
| Tuning: vs hit max value | :176 lrc, GFX 2001 RENDER: FF_MODE VS_HIT_MAX_VALUE 0x3f | present, xe_core.cpp:1925 + LRI |
| engine_sr RING_CMD_CCTL / HWSTAM / GFX_MODE / Priority_Mem_Read / Enable CCS | xe_hw_engine.c:414-458 | present, IntelXe.cpp:3214-3223 (CMD_CCTL write UC 3, read WB 4 on compute, as `ring_cmd_cctl_val`) |
| RCU_MODE_FIXED_SLICE_CCS_MODE + CCS_MODE | xe_hw_engine.c:460 + xe_gt.c:690-692, xe_gt_ccs_mode.c: with more than 1 CCS, fixed-slice mode, every cslice on CCS0, CCS1 hidden from userspace | **missing on purpose.** The B580 fuses CCS_EN 0x3. This was decided in rb7p (`docs/reports/b580-rb7p-idledly-20261103.md`): it removes CCS1 from the uAPI and needs a user decision. Not changed here. |
| MSI-X GFX_MODE bit | xe_hw_engine.c:465 | not applicable (MSI) |
| lrc_setup DISABLE_WMTP_ON_UNSUPPORTED_HW | xe_hw_engine.c:361-367, FOREACH_ENGINE (so base + 0x580), only if XEHP_FUSE4 bit 20 | **was missing; added (wa_skip bit 1).** rb7p left it out as "address unclear": `xe_rtp.c:262-264` adds mmio_base for FOREACH_ENGINE entries, so it is CS_CHICKEN1(base). |
| BLIT_CCTL, GSCCS idle msg | xe_hw_engine.c:347, 432 | not applicable (12.00-12.74 / media 13.00) |
| whitelist 14024997852 + OA | xe_reg_whitelist.c:93, 137-152 | present, IntelXe.cpp:2968ff (`engineNonpriv`) |

**MOCS** (`xe_mocs.c:528-539`, BMG case :607-614: 16 entries, uc 3, wb 4, unused → 4, `HAS_GLOBAL_MOCS` only on
graphics >= 20): IntelXe.cpp:1800 programs `{0x00c, 0x10c, 0x130, 0x13c, 0x100}` + 11 × 0x100 on both GTs. Identical.

**PAT** (`xe_pat.c:155-187`, 28 entries for graphics 2001 (Wa_16023588340), ATS, PTA): IntelXe.cpp:1787. Identical.

## 3. OOB workarounds (`xe_wa_oob.rules`, `xe_device_wa_oob.rules`) and where Linux uses them

| id | rule (file:line) | used at | IntelXe |
|---|---|---|---|
| 14019821291 | oob:15 MEDIA 1300-2000 | xe_ttm_stolen_mgr.c:151: GSC PSMI carve-out of the DSM | not applicable to IntelXe: it never allocates from the DSM (`vramUsableEnd` stops below CCS/GSM/DSM). XeProbe reports it (xe_memregion.h). |
| 14018094691 | oob:21 GFX 2001-2002 | xe_gsc.c:269-285, only around the GSC firmware upload | not applicable: BMG has no GSC firmware (xe_uc_fw.c:143-147) |
| 18024947630 | oob:23 GFX 2001 | xe_guc_ads.c:331, KLV 0x9005 GAM_PFQ_SHADOW_TAIL_POLLING | present, IntelXe.cpp:2665 |
| 16022287689 | oob:26 GFX 2001 | xe_guc_ads.c:334, KLV 0x9007 DISABLE_MTP_DURING_ASYNC_COMPUTE | present, :2665 |
| 14022293748, 22019794406 | oob:29-30 GFX 2001-3005 | xe_guc_ads.c:354, KLV 0x9009 BACK_TO_BACK_RCS_ENGINE_RESET | present, :2665 |
| 22019338487 | oob:32 GFX 2001, not VF | xe_ggtt.c:184-215, 432-434: a dummy GMD_ID write every 1100 GGTT entry writes. Also xe_guc_pc.c:737/858/989/1071: MERT frequency caps, active only until the end of probe. | **missing in rc018c.** Implemented on branch `ggttwa` (3f73292, `debug.intelxe.ggtt_wa`, default on); merge it. The caps do not apply after probe (see that commit). xe_guc_pc.c:878 `raise_unslice` at GuC load uses min(2133, RP0): load speed only, not implemented. |
| 16023588340 | oob:34 GFX 2001, not VF | xe_gt.c:111-148 enable (init, resume, reset) / **disable (suspend, xe_gt.c:1039)**; xe_device.c:1221/1274 L2 flush; xe_pat.c:637; display FBC off | enable: present (xe_core.cpp:1913; IntelXe.cpp:2220, 2383, 3396). L2 flush: xe_l2flush.h. **Suspend half was missing; added (wa_skip bit 2).** |
| 14019789679 | oob:35-36 GFX 1255, 1270-2004 | xe_lrc.c:2557-2579 (`xe_lrc_emit_hwe_state_instructions`), from xe_gt.c:376 `emit_wa_job` while the default render LRC is recorded | **was missing; added (wa_skip bit 0)**, see §6 |
| 16023105232 | oob:47-48 | xe_hw_engine.c:603-670 adjust_idledly, xe_guc_ads.c:874 RING_IDLEDLY in the GuC list | present (rb7p), IntelXe.cpp `adjustIdledly`, ADS list |
| 16026508708 | oob:49-50 GFX 1200-3005 / MEDIA 1300-3002 | xe_guc_ads.c:358, KLV 0x900b, fw >= 70.44 | present on both GuCs (fw 70.72.1), :2665/:2667 |
| 14020001231 | oob:51-52, needs psmi (configfs) | KLV | not applicable (psmi off) |
| 14025515070 | oob:56 MEDIA 1301-3000 | xe_guc_ads.c:373, KLV 0x900e (fw >= 70.53); xe_guc.c:803 indirect ring state (BMG has none) | present on the media GuC, :2667 |
| 14020316580 | oob:65 MEDIA 1301 | xe_gt_idle.c:152: no VDN0/VDN2 power gating | present, IntelXe.cpp:3640 |
| 14025883347 | oob:67 MEDIA 1301-3500 | xe_guc.c:953-995: idle flow off, wait for SRAM before a GuC reset | present, IntelXe.cpp:2429-2435 |
| 14025941587 | oob:76-77 | xe_hw_engine.c adjust_idledly (5 µs minimum), ADS | present (rb7p) |
| 14022085890 | device oob:5 SUBPLATFORM(BMG, G21) | xe_guc_pc.c:898: SLPC min 1200 MHz (both GTs) | present, xe_platform.h:85, IntelXe.cpp media PC |
| 22019338487_display | device oob:4 LNL | - | not applicable |

## 4. GuC: WA KLVs, init flags, feature KLVs

- **`guc_waklv_init`** (xe_guc_ads.c:319-415) for BMG gives 0x9005, 0x9007, 0x9009, 0x900b on the primary GuC and
  0x900b, 0x900e on the media GuC. Ours (IntelXe.cpp:2665-2667) is the same.
  - The others do not apply: 16021333562 (≤ 1274 / media 1300), 14022866841 (30.00 A0), 13011645652 (≥ 2004),
    16026007364 (media 30.00), 22022079272, 16029897822 and 16030224309 (Xe3p).
  - `GUC_FEATURE_KLV_DISABLE_MULTI_QUEUE` is sent only when configfs `enable_multi_queue` is off. It is on by default
    (xe_configfs.c:328), so it is not sent.
- **`guc_ctl_wa_flags`** (xe_guc.c:200-237): BMG gets only `GUC_WA_DUAL_QUEUE` (CCS present, graphics >= 12.70) on the
  primary GT, and nothing on the media GT. Ours: `params[GUC_CTL_WA] = 1u << 11` (IntelXe.cpp:2711, BIT(11) per
  xe_guc_fwif.h:53) and 0 on media. Same.
- **`guc_ctl_feature_flags`** (:90-116): `LITE_RESTORE | ENABLE_SLPC`. L2FLUSH_OPT is graphics >= 35 iGPU only;
  MAIN_GAMCTRL_QUEUES is Xe3p only. Ours (:2708-2710) is the same.
- **Opt-in `EXT_CAT_ERR_TYPE`:** sent (tlblite).

## 5. Newer Linux (master 007722b8, 2026-12-03) against our tree

The WA-relevant diffs in xe since abf8c33 are:

- `557c7b434378` widens the 16023105232 engine entry. No change for BMG.
- `ddef200c67d4` moves the Anyhit tuning to `ENGINE_CLASS(RENDER)`. That is the same engine on BMG.
- `badac1974e09` (CTX_CS_INDIRECT_CTX_OFFSET only for graphics < 20) does not apply to BMG.
- `a17c5ed0dc71` moves tile workarounds after PCODE init. Its only tile WA is Wa_22010954014 (DG2).

`xe_device_wa_oob.rules`, `xe_guc_ads.c`, `xe_reg_whitelist.c`, `xe_mocs.c` and `intel_display_wa.[ch]` are unchanged.
Nothing new for BMG.

## 6. What this branch adds

| change | knob (default) | Linux |
|---|---|---|
| **Wa_14019789679.** The golden render context's recording job carries the 50 SVG 3DSTATE instructions (322 dwords; zero payload; `3DSTATE_DRAWING_RECTANGLE_FAST` on Xe2) as inline commands after the job's invalidating PIPE_CONTROL. So the saved golden image (the GuC's engine-reset image, and the default image below) has their headers. Code: xe_waaudit.h `xeSvgStateEmit`, xe_core.cpp `recordGolden`. | `debug.intelxe.wa_skip` bit 0 clear = on (read at bring-up); boot-arg `intelxe_wa_skip=N` | on |
| **Default LRC.** A new render context's image is a copy of the recorded golden render image (PPHWSP zero; ring, PPGTT, ASID set as before; RING_HEAD, CTX_TIMESTAMP(_UDW), BB_PER_CTX_PTR, INDIRECT_CTX zero). CONTEXT_CONTROL has the engine-state restore enabled, so the first switch-in restores the golden state instead of inheriting the previous context's. Without this, Wa_14019789679 does not reach user contexts. Code: xe_core.cpp `queueCreate`, xe_waaudit.h `xeLrcFromDefault`. | `debug.intelxe.default_lrc` = **0 (off)**; 1 = Linux; boot-arg `-intelxe_default_lrc` | always (xe_lrc.c:1557) |
| **lrc_setup DISABLE_WMTP_ON_UNSUPPORTED_HW.** If XEHP_FUSE4 bit 20 is set: LRI CS_CHICKEN1(base) = 0x00060002 (GPGPU preemption at thread-group level) in render and compute context prologues. FUSE4 is now read into `gFuse4` and shown in `debug.intelxe.stats`. | `wa_skip` bit 1 clear = on (read at each queue creation) | on |
| **Wa_16023588340, suspend half.** XE2_GAMREQSTRM_CTRL CG_DIS_CNTLBUS is cleared in `gpuSuspend` after the GuC soft reset (xe_gt_suspend → xe_gt_disable_host_l2_vram). Resume sets it again as before. | `wa_skip` bit 2 clear = on | on |
| **Wa_22021048059 (display).** The second pipe's power well: CLKGATE_DIS_DSSDSC 0x46548 bit 25 + 2·pipe is cleared after the well comes on and set before IntelXeFB drops it (hsw_power_well_post_enable / pre_disable). Code: IntelXeFB.cpp `dssPipeGating`, IntelXeDisplayPlan.h `dssGatingBit`. | `debug.intelxefb_wa_skip` bit 0 clear = on; boot-arg `intelxefb_wa_skip=N` | on |
| **Display state log.** At IntelXeFB start, read only: 0x46548, CHICKEN_MISC_2, DC_STATE_EN and PIPE_CHICKEN of the GOP pipe ("display WA state:"). These are needed to decide the display items left open in §7. | - | - |

`debug.intelxe.stats` ("LRCs:" line) shows:

- how many render contexts were made from the golden image;
- whether the golden image exists, and the CONTEXT_CONTROL the hardware saved into it;
- `wa_skip` and FUSE4.

The bring-up log names the SVG priming and the saved CONTEXT_CONTROL. `wa_skip` and `default_lrc` are in
`debug.intelxe.dump`; `intelxefb_wa_skip` is in the report collector.

**Why default_lrc is off.** It changes the first switch-in of every render context (WindowServer included). The golden
image was recorded and handed to the GuC since rb5, but no context has ever been restored from it except after an
engine reset. Linux does this on every context, so it is the correct end state. But a wrong field in our golden image
would break all rendering at once, and it has not run on the card. The night test turns it on; it should become the
default after a clean run.

**Deviation from Linux, on purpose.** Linux keeps the CONTEXT_CONTROL the hardware saved in the golden image. Here it
is written with the restore enabled, and the saved value is logged so a night run can confirm they agree. The SVG
payload is zero; Linux leaves whatever its batch buffer held, and its suballocator does not clear it.

## 7. Display (IntelXeFB, display 14.01)

BMG as Linux sees it:

- display 14.01 = `xe2_hpd_display` (intel_display_device.c:1526);
- fake `PCH_MTL` (intel_pch.c:57-58);
- C20 PHYs only, with no Type-C/FIA on dGFX;
- power wells `xelpdp_power_wells_main` (power_map.c:1467-1508, selected at :1915).

| id | Linux | IntelXeFB |
|---|---|---|
| 22021048059 | wa.c:160 ver 14-35; power_well.c:245-264 | **added** for pipe B's well (`dssPipeGating`). Pipe A's well is the GOP's: its value is logged, not changed. |
| 16023588340 (GT WA, display side) | FBC off (fbc.c:1611); L2 flush before each commit (xe_display.c:444 → xe_device.c:1274) and frontbuffer flush | partial. IntelXeFB flushes L2 after its own CPU writes (`l2Flush`, IntelXeFB.cpp:3164). There is no flush before an NMXAccel flip's PLANE_SURF write. Whether the GPU's end-of-job flush already covers scan-out is not established. Open. |
| 15018326506, 16011863758, wa_18038517565, 14022269668, 14019417088 | FBC | not applicable (no FBC) |
| 14020863754 | audio.c:434/571, 1401 | not applicable (no audio) |
| CHICKEN_TRANS DSC/FEC `_WA` bits, FECSTALL_DIS | display.c:506-515, 582-584 | present, IntelXeLink.cpp:150, 747-755 |
| WA #1153 / #1605353570 / underrun recovery off (PIPE_CHICKEN 7, 15, 30) | display.c:723-757 | present for a new pipe (IntelXeLink.cpp:1349). Pipe A re-enable writes the GOP snapshot as-is (IntelXeLink.cpp:814). Its value is now logged; open. |
| CHICKEN_MISC_2 (1401 init step 9) | power.c:1889-1891: `intel_de_rmw(CHICKEN_MISC_2, BMG_DARB_HALF_BLK_END_BURST, 1)` clears bit 27 and sets bit 0 (de.h rmw order: clear, set) | inherited from the GOP and restored after sleep (IntelXeFB.cpp core list). Linux's intent (clearing a bit named after BMG) is unclear, so it is not applied. Its value is logged. |
| HOLD_PHY_PG1_LATCH / CLKREQ (DC_STATE_EN 20/21) | power.c:1865-1867, ver 14 | inherited; logged |
| Wa_15015413771 (one CDCLK 652.8 MHz) | cdclk.c:1554, ≥ 1401 | present (inherited, IntelXeDisplayPlan.h:208) |
| WaWmMemoryReadLatency, Wa_1408961008 family | skl_watermark.c:3181, 1371-1387 | present for plane 1 (IntelXeDisplayPlan.h:343, 474). The cursor writes WM level 0 only. |
| PSR/Panel Replay WAs (14015401596, 14015648006, 14013475917), DSB 16024917128, port sync 16024710867 | | not applicable (no eDP/PSR, DSB or port sync) |

## 8. Missing items that could relate to the CAT fault, ranked

1. **Wa_14019789679 + the default LRC (now `debug.intelxe.default_lrc`, off).** This is the only gap in this audit
   that is about state moving between contexts on the render engine, which is the condition the fault needs: two
   apps on RCS.
   - Until now every render context started with the engine-state restore inhibited, so its first run inherits
     whatever the previous context (another process) left in the engine.
   - The SVG state is never restored on any switch, because no image here has those instruction headers. That state
     includes:
     - 3DSTATE_CONSTANT_* (push-constant buffer addresses);
     - SO_BUFFER (stream-out addresses);
     - VS/HS/DS/GS/TASK/MESH shader state (kernel pointers);
     - URB allocations;
     - binding-table and sampler pointers;
     - MESH_CONTROL. Linux names this one: it "can easily cause GPU hangs if unintentionally inherited".
   - A context that does not emit one of these itself runs with the other process's value.
   - The faulting context ran a GPGPU walker. Most SVG state does not apply to a walker, but the first-switch-in
     inheritance covers all engine state.
   - Test plan:
     - `default_lrc=1` (and `wa_skip` bit 0 on and off) with the 16 Nov reproducer: Geekbench 7 OpenCL with Safari
       open, and churnmtl.
     - Also any rendering corruption seen only with two GPU apps.
2. **Wa_22019338487 (branch `ggttwa`).** It orders the CPU's GGTT entry writes, which this driver makes for every
   queue's LRC/ring slot. A new queue in another app, or a slot reused while the GuC fetches the context, is the
   window. A CAT error from a GGTT walk fits "type 1 with no PPGTT fault". It belongs in the same night run.
3. **CCS mode** (fixed-slice RCU_MODE + CCS_MODE, CCS1 hidden): Linux's default with 2 CCS; not done here (rb7p
   decision).
   - The render and compute engines share one reset domain and the GuC's DUAL_QUEUE scheduling.
   - Here both CCS run in load-balance mode, which Linux never uses on BMG.
   - It is not a WA, but it is a difference in exactly the engines involved.
   - An A/B would need a knob that hides CCS1 and programs the fixed-slice mode.
4. **DISABLE_WMTP LRI (added, on).** It matters only if the B580 fuses CFEG_WMTP_DISABLE. FUSE4 is now in
   `debug.intelxe.stats`; check it.
   - If the bit is set, mid-thread preemption of a GPGPU context on RCS/CCS (which the GuC does to switch between the
     two apps) would run on hardware that does not support it, unless the context asks for thread-group level.
   - ANV writes thread-group level itself (rb7p note), so this ranks low.
5. **MCR reads without steering** (a mechanism difference, §1). Harmless on a full G21 die; it would matter on a
   B570 (18 Xe cores) if a read-modify-write lands on a fused-off DSS.
6. **Wa_16023588340 suspend half (added).** It only affects system sleep and has no relation to the fault.

Everything else that applies to BMG is present and matches bit for bit: all 27 xe_wa.c entries that match BMG, 8 tunings, the engine
default state, the whitelist, MOCS, PAT, the GuC KLVs and flags, and the OOB rules apart from 22019338487.

## 9. Tests

- `kernel/IntelXe/tests/waaudit_test.cpp` checks:
  - the rule decisions (14019789679, 16023588340, the WMTP fuse) over every graphics/media IP 12.00-35.11, both GTs,
    all classes, against the rules written out from Linux;
  - the SVG stream, walked as the command streamer parses it, against the opcodes re-encoded from
    `xe_gfxpipe_commands.h`;
  - the default-LRC patch: only the listed dwords change, plus the masked CONTEXT_CONTROL semantics;
  - the knob bits.
- `kernel/IntelXeFB/tests/plan_test.cpp`: `dssGatingBit`.
- All kernel host tests pass (25 programs).
- The kexts build with no new warnings.
- `tools/waaudit/xe_rtp_match.py` reproduces the BMG match list from any xe tree.

## 10. Night test (hk)

1. Boot with defaults:
   - log "golden context class 0: recorded (Wa_14019789679: SVG state)" and the saved CONTEXT_CONTROL (low half: bit 0
     ENGINE_CTX_RESTORE_INHIBIT, bit 3 INHIBIT_SYN_CTX_SWITCH; informational, `default_lrc` writes its own value:
     bit 3 set, bit 0 clear; catnight fixed the swapped bits of c8b906a);
   - IntelXeFB "display WA state:" values;
   - FUSE4 in `debug.intelxe.stats`.
2. `sysctl debug.intelxe.default_lrc=1`, then start WindowServer clients (new contexts):
   - the desktop, Safari, a Metal app;
   - `debug.intelxe.stats` "render contexts from the golden image" grows.
   - Any corruption or hang: set it back to 0 (affects only new contexts).
3. The CAT reproducer (Geekbench 7 OpenCL ×N with Safari, churnmtl) with `default_lrc` 0 against 1, and with `ggttwa`
   merged, `ggtt_wa` 0 against 1.
4. System sleep and wake: log "CG_DIS_CNTLBUS cleared"; rendering after the wake.
5. A second monitor, if one is connected: pipe B on and off; the log shows DSS gating enabled, then disabled.
