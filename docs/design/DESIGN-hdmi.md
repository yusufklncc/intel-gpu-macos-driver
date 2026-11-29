# Native HDMI output on Battlemage (Arc B580/B570): design

> Design note with its date (2026-11-29, branch `research27`). It records the plan and the state of that day, not the
> current status. Nothing here is implemented. Linux citations are `<file>:<line>` in
> `drivers/gpu/drm/i915/display/` at commit `abf8c33470f7` (v7.4 merge window; xe reuses this code for display 14.01)
> unless another path is given; the DRM helpers (`drm_scdc_helper.c`, `drm_dp_helper.c`, `drm_edid.c`,
> `drivers/video/hdmi.c`) are cited at the same commit.

## 0. Summary

* An Arc B570 user has a monitor on the card's HDMI connector. [`DESIGN-second-pipe.md`](DESIGN-second-pipe.md) left
  native HDMI (TMDS on the C20 PHY) out of scope; IntelXeFB and IntelXeLink speak DP 8b/10b only.
* What native HDMI needs on BMG: the C20 PLL in TMDS mode (one integer formula plus Linux's tables), the DDI and
  transcoder in HDMI mode (no link training), the AVI infoframe, SCDC scrambling above 340 MHz, EDID over GMBUS
  instead of AUX, and HDMI hotplug (long pulses only). Everything per pipe that the second-pipe work computes (timings,
  DDB, watermarks, DBUF/MBUS, PMDEMAND) is reused unchanged.
* **First question for the B570 user's card: is its HDMI connector native, or an on-board DP-to-HDMI protocol
  converter (PCON)?** With a PCON the connector is a DP branch device on a DP DDI and today's DP code applies (§10).
  A Linux probe-stick report answers it (§9).
* **The user's question (§10):** an active DP-to-HDMI converter on a DP port can be the second head today, as a DP SST
  sink, behind `-intelxefb_pipeb` (untested with any second monitor). Risks: no downstream TMDS limit check (a 4K60
  mode behind an HDMI 1.4 converter trains on DP and shows nothing), a stricter sink-count rule than Linux, a lit
  converter whose monitor is unplugged stays "connected", the converter left in DVI mode, full-range RGB only.
* **Effort:** about 15-20 working days for native HDMI on pipe A and B up to HDMI 2.0 (600 MHz TMDS), plus remote test
  rounds with the B570 user; 1 day for the converter fixes. HDMI 2.1 FRL, audio, HDCP, CEC, 4:2:0, deep colour: out.

## 1. Where we start

### 1.1 HDMI on pipe A (the monitor the GOP lit)

The GOP lights the HDMI output itself (TMDS). What IntelXeFB does with it today, by reading the code (not run):

| Step | Code | On an HDMI pipe A |
|---|---|---|
| adopt the GOP's pipe | `adoptFirmwareMode` (`IntelXeFB.cpp` 3986) | works: it checks plane format, tiling, GGTT, not the DDI mode. The pixel clock from link M/N is meaningless on HDMI, so it falls back to counting vblanks (250 ms) |
| EDID | `probeEdid` (4490-4517) | AUX only. The HDMI port has no AUX sink, so it tries **every** AUX channel: with a DP monitor on another port it takes *that* monitor's EDID for pipe A; alone, "no reply on any AUX channel" and the fixed mode table |
| display sleep | plane off (845-856) | works (the default; `debug.intelxefb_dpms=1` power-down would be refused) |
| system sleep, hotplug recovery, retrain, mode change of the output | IntelXeLink `kSave`/`kPowerDown`/`kRestore`/`kModeset` | refused: `identify` wants `TRANS_DDI_FUNC_CTL` mode DP SST (`IntelXeLink.cpp` 1046-1062). After S3 nothing relights the output: expected black screen |
| hotplug | `hpdWork` / `detectLocked` (2455-2485, 2544) | DPCD reads on an AUX channel that is not the monitor's |

### 1.2 HDMI as the second head

`connScan` (`IntelXeFB.cpp` 5043-5091) treats a live hotplug pin whose AUX channel does not answer as "no DP sink
(HDMI or nothing behind a converter): not driven".

### 1.3 What can be reused

* IntelXeLink (MIT, i915 notice): the C20 message bus, SRAM context read/write (`c20Readout` 514, `c20Program` 598,
  which already toggles the context as `intel_c20_pll_program` does), lane reset, powerdown, `pllEnable` 627, lane
  enables, D2D, DDI buffer enable/disable, `TRANS_CLK_SEL`, the transcoder/pipe/plane enables, `runNew` for an output
  nothing drives yet. Missing: the VDR `HDMI_RATE` field, mode select HDMI/DVI, port width for HDMI, the HDMI buffer
  translation, no-training enable order.
* IntelXeDisplayPlan.h: timings, PIPESRC/PIPE_MISC, DDB split, watermarks, DBUF/MBUS/DBOX, PMDEMAND (`ddiclk` = port
  clock, which for TMDS is the TMDS character rate), power well B. None of it is DP-specific except M/N and MSA.
* IntelXeEdid.cpp: base EDID, CTA-861 with the HDMI VSDB (`kHdmiIeeeOui` 0x000C03, HDMI VICs) and the 4:2:0 VDBs.
  Missing: the HDMI Forum VSDB (SCDC, max TMDS character rate) and the VCDB quantization bits.
* New code goes into a new MIT file beside IntelXeLink (e.g. `IntelXeHdmi.cpp`, with the i915/DRM notice), not into
  `IntelXeFB.cpp` (PolyForm Noncommercial, nullmoth-derived); IntelXeFB only calls it.

## 2. Which BMG ports can be HDMI, and how the VBT tells

* Ports: A and TC1-TC4 (`intel_display_device.c` 1384-1388, `xe2_hpd_display.port_mask`); all are C20 PHYs, none is a
  Type-C PHY on a dGPU. TC1-TC4 map to PHY_F..PHY_I (`intel_display.c` 1945-1946). **Any of the five can be HDMI**:
  Linux makes a port HDMI when its VBT child device says TMDS: `init_hdmi = supports_dvi || supports_hdmi`
  (`intel_ddi.c` 5295-5297), i.e. `DEVICE_TYPE_TMDS_DVI_SIGNALING` (bit 4) set, and HDMI unless
  `DEVICE_TYPE_NOT_HDMI_OUTPUT` (bit 11) (`intel_bios.c` 2707-2723; `intel_vbt_defs.h` 304-321: `DEVICE_TYPE_HDMI`
  0x60D2, `DEVICE_TYPE_DP` 0x68C6, `DEVICE_TYPE_DP_DUAL_MODE` 0x60D6).
* The VBT on a dGPU comes from firmware, the OpRegion, the SPI flash or the PCI option ROM
  (`intel_bios_get_vbt`, `intel_bios.c` 3277-3299). Besides the type, the child device carries the DDC pin, the AUX
  channel, the HDMI max TMDS clock (`intel_bios_hdmi_max_tmds_clock` 2754) and the HDMI level shift (2745).
* **We have no VBT parser.** Two ways, in order:
  1. Without the VBT, at run time: the GOP-lit pipe names its own port and mode (`TRANS_DDI_FUNC_CTL` port select
     30:27 and mode 26:24: HDMI 0, DVI 1, DP SST 2, `intel_display_regs.h` 2495-2507). For other ports: hotplug live
     and no AUX reply → try the port's GMBUS pin (§6) for an EDID; an EDID means a TMDS sink.
  2. Later, a small VBT reader from the PCI option ROM (`$VBT` header, BDB block 2 child devices: `dvo_port`,
     `device_type`, `ddc_pin`, `aux_channel`, `hdmi_max_data_rate`, level shift). About 1-2 days; worth it when a card
     has a port wired unusually. The probe stick already collects `i915_vbt` from Linux (`tools/report/collect-linux.sh`
     341), which gives the B570's VBT for testing the reader off the card.
* DDC pin per port. BMG uses PCH_MTL (`intel_pch.c` 57-58), so the GMBUS pin table is `gmbus_pins_mtp`
  (`intel_gmbus.c` 147-157: pins 1-5 `dpa`..`dpe`, 9-12 `tc1`..`tc4`), and VBT `ddc_pin` values map through
  `adlp_ddc_pin_map` (`intel_bios.c` 2289-2305: VBT 0x1 → pin 1 for DDI A, VBT 0x3.. → pin 9.. for TC1..). Linux's
  fallback without a VBT pin is `phy + 1` (`intel_hdmi.c` 2939-2942, 2990-2991), which for TC1 (PHY_F) is pin 6, not in
  the MTP table: on BMG Linux depends on the VBT for TC-port DDC. Our rule: **A → pin 1, TCn → pin 8 + n**, confirmed by
  an EDID header (an I2C read at 0x50 is harmless on a wrong pin: it NAKs).
* HPD: the same SDE pins as DP (`hpd_mtp`, `intel_hotplug_irq.c` 127-134), already decoded by IntelXeFB.

## 3. The C20 PLL in TMDS mode (`intel_cx0_phy.c`)

* `intel_c20pll_calc_state` (2656-2687): first the tables `mtl_c20_hdmi_tables` (1956-1967; TMDS 27, 74.25, 148.5,
  594 MHz, then FRL 3/6/8/10/12 Gbit/s), for HDMI otherwise `intel_c20_compute_hdmi_tmds_pll` (2379-2446), then
  `intel_c20_calc_vdr_params` (2551-2567).
* `intel_c20_compute_hdmi_tmds_pll`, valid for a port clock of 25.175-600 MHz, integer only:
  `datarate = clock_kHz * 1000 * 10`; `tx_clk_div = ilog2(9999 MHz / datarate)`;
  `vco_shift = ilog2(4999 MHz * 256 / datarate)`; `vco = (datarate << vco_shift) >> 8`;
  `multiplier = (vco << 28) / (38.4 MHz >> 4)`; `mpll_multiplier = 2 * (multiplier >> 32)`; fractional quotient and
  remainder = bits 31:16 and 15:0 of `multiplier`; `div_multiplier = min((vco * 16 + datarate / 2) / datarate, 255)`;
  `ana_freq_vco` from the VCO band (≤ 3.0 / 3.5 / 4.0 GHz → 3 / 2 / 1, else 0). Fixed fields: `tx[0] = 0xbe88`,
  `tx[1] = intel_c20_hdmi_tmds_tx_cgf_1()` (2356-2377: **BMG: `TX_MISC` 0**, DCC calibration range 8, DCC bypass,
  `TERM_CTL` 2), `tx[2] = 0`, `cmn = {0x0500, 0x0005, 0, 0}`, MPLLB words with `CAL_DAC_CODE_31`, `WORD_CLK_DIV`,
  `CP_PROP_20`, `CP_INT_6`, `V2I_2`, `CP_PROP_GS_30`, `CP_INT_GS_28`, `FRACEN | SSC_UP_SPREAD`, `MPLL_FRACN_DEN`,
  `HDMI_DIV_1`.
* VDR for TMDS: custom width 0, serdes rate 0 (not `IS_DP`, not `IS_HDMI_FRL`), `HDMI_RATE` 0 for 25.175-600 MHz
  (`intel_c20_get_hdmi_rate` 2512-2530). `intel_c20_program_vdr_params` (2591-2611) writes `HDMI_RATE` on both lanes
  only when not DP: IntelXeLink's `c20Program` has the comment "DP: no HDMI rate" there; this is the one PLL-side
  addition, plus `C20Pll.hdmiRate` in the readout.
* `intel_c20_pll_program` (2829-2911): read the context toggle, write the other context's TX/CMN/MPLLB, VDR, toggle.
  The MPLLB `CAL_DONE_BANK` clear on a DP↔HDMI protocol switch runs only for a Type-C port in legacy mode
  (`intel_c20_protocol_switch_valid` 2820-2827; `intel_tc_port_in_mode` needs a TC encoder, `intel_tc.c` 97-118):
  never on BMG.
* Enable, `intel_cx0pll_enable` (3172-3260): `PORT_CLOCK_CTL` via `intel_program_port_clock_ctl` (2923-2955: forward
  clock ungate, `DDI_CLOCK_SELECT_MAXPCLK` for TMDS, no SSC for HDMI, see the TODO at 2674), lane reset, P2 ready, PLL
  program, lane enables (HDMI uses 4 lanes: `pipe_config->lane_count = 4`, `intel_hdmi.c` 2430), `DDI_CLK_VALFREQ` =
  the port clock itself for TMDS (`intel_ddi_link_symbol_clock`, `intel_ddi.c` 1533-1542), PLL request, ack.
* Port clock = TMDS character rate = pixel clock at 8 bpc RGB (`intel_hdmi_tmds_clock`, `intel_hdmi.c` 1924-1937).
  Source limit 600 MHz on display ≥ 13 (`intel_hdmi_source_max_tmds_clock` 1824-1845), lowered by the VBT and by the
  sink (HDMI VSDB / HF-VSDB max TMDS).
* Signal levels: `mtl_c20_trans_hdmi` (`intel_ddi_buf_trans.c` 1094-1106, selected for HDMI at 1768-1769), default entry
  0 = {48, 0, 0}, written by the same `intel_cx0_phy_set_signal_levels` (480) IntelXeLink's `setSignalLevels` follows.
* Host test: Linux checks its own formula against the tables (`intel_cx0pll_verify_tables`, 3842-3873). Ours does the
  same off the GPU: the computed state at 27/74.25/148.5/594 MHz against the table entries word by word (where Linux
  documents they may differ, the table wins, as in `calc_state`), and a sweep of every CTA VIC clock through 600 MHz.

## 4. The DDI and transcoder in HDMI mode (`intel_ddi.c`)

Order, as `hsw_crtc_enable` (`intel_display.c` 1715) drives it for an HDMI encoder:

1. `intel_ddi_pre_enable` → `intel_ddi_pre_enable_hdmi` (3004-3025): (DP++ dual-mode TMDS output: only for a DP++
   adaptor, not a native port), PLL enable (§3), DDI IO power, `TRANS_CLK_SEL`, then `hsw_set_infoframes` (§5; it
   asserts the transcoder function is still off).
2. Pipe/transcoder: timings, PIPESRC, PIPE_MISC, linetime WM, chicken bits, planes' DDB/WM: as DP, **without** DATA/LINK
   M/N and MSA.
3. `intel_ddi_enable` (3533) → transcoder function (`TRANS_DDI_FUNC_CTL`, 579-590): mode select **HDMI** (0) for an HDMI
   sink, **DVI** (1) otherwise; BPC 8; sync polarities; `TRANS_DDI_HDMI_SCRAMBLING` and `TRANS_DDI_HIGH_TMDS_CHAR_RATE`
   when §7 applies; `TRANS_DDI_PORT_WIDTH(4)` on display ≥ 14. Then `intel_ddi_enable_hdmi` (3429-3531): **SCDC first**
   (`intel_hdmi_handle_sink_scrambling`, before the port runs), `mtl_ddi_enable_d2d` (2580), signal levels, lanes
   powered up, `XELPDP_PORT_BUF_CTL1` port width 4 (+ reversal), `DDI_BUF_CTL` with `DDI_PORT_WIDTH(4)`, buffer enable,
   then poll the sink's scrambler status (≤ 200 ms, `intel_hdmi_poll_for_scrambling_enable`, `intel_hdmi.c` 2737-2755).
   No idle pattern, no training, no DPCD.
4. Disable: `intel_ddi_disable_hdmi` (3614) (SCDC back to 1/10 and off) and `intel_ddi_post_disable_hdmi` (3214)
   (buffer, transcoder clock, PLL off, power).

For IntelXeLink this is a third action set beside `modeset` (1217) and `enableNew` (1387): the same register writes
minus training and M/N, plus the HDMI bits. The C20 readout of a GOP-lit HDMI output (mode 0/1 in
`TRANS_DDI_FUNC_CTL`) is the first thing to log: it shows exactly what the GOP programmed for the user's mode.

## 5. Infoframes (AVI)

* Registers per transcoder: `HSW_TVIDEO_DIP_CTL` 0x60200, AVI data 0x60220 (8 dwords, `VIDEO_DIP_DATA_SIZE` 32),
  GCP 0x60210; enables AVI bit 12, GCP bit 16 (`intel_display_regs.h` 720, 755-756, 2170-2217; transcoder B at
  + 0x1000).
* Writing one: `hsw_write_infoframe` (`intel_hdmi.c` 518-560): clear its enable bit, write the packed frame a dword at
  a time, **zero the rest of the buffer** (the hardware's ECC covers all of it), set the enable bit.
  `hsw_set_infoframes` (1253-1295) does this with the transcoder function off; GCP only when needed (deep colour /
  AV mute, `intel_hdmi_compute_gcp_infoframe` 1041), so not at 8 bpc.
* Contents: `intel_hdmi_compute_avi_infoframe` (726) → `drm_hdmi_avi_infoframe_from_display_mode` (`drm_edid.c`
  7549: VIC of the CTA mode, picture aspect), colorspace RGB, `drm_hdmi_avi_infoframe_quant_range` (7626-7670);
  packed with header 0x82/2/13 and checksum by `hdmi_avi_infoframe_pack` (`drivers/video/hdmi.c` 201, checksum 47).
  Host-testable byte for byte against those functions.
* Only for an HDMI sink (`has_infoframe = has_hdmi_sink`, `intel_hdmi.c` 2392-2393; `is_hdmi` from the CTA HDMI VSDB,
  `intel_has_hdmi_sink` 1847-1853). A DVI sink gets mode select DVI and no infoframes.
* **Quantization range.** Linux's "Broadcast RGB: auto" sends limited range for CTA modes other than VIC 1
  (`drm_default_rgb_quant_range`, `drm_edid.c` 6062; `intel_hdmi_limited_color_range`, `intel_hdmi.c` 2232) and
  compresses in the pipe CSC. The DP path here always sends full range (second-pipe design §2.2). For HDMI: full range
  with AVI Q = full when the sink's VCDB says the range is selectable (QS); for a CTA mode on a sink without QS (TVs),
  limited range through the pipe CSC, as Linux. The first phase may ship full range + AVI Q = full only and log the
  sink's QS bit; washed-out or crushed blacks on a TV are the symptom to ask about.

## 6. DDC/I2C over GMBUS (EDID, SCDC)

* Registers at the PCH display base 0xC0000 (`intel_gmbus.c` 924; `intel_display_regs.h` 1799):
  `GMBUS0` 0xC5100 (pin select, rate 100 kHz), `GMBUS1` 0xC5104 (SW_RDY 30, cycle WAIT/INDEX/STOP 27:25, byte count
  24:16, index 15:8, slave address 7:1, read 0), `GMBUS2` 0xC5108 (INUSE 15, HW_WAIT_PHASE 14, HW_RDY 11, SATOER = NAK
  10, ACTIVE 9), `GMBUS3` data, `GMBUS4` interrupt mask, `GMBUS5` 2-byte index (`intel_gmbus_regs.h` 28-80).
* Transfer (`do_gmbus_xfer`, `intel_gmbus.c` 666-790): GMBUS clock gating off for the transfer
  (`pch_gmbus_clock_gating` 234), `GMBUS0` = pin, an index read (0x50, offset) for EDID blocks, the E-DDC segment
  pointer (0x30) for blocks 2 and up (the same rule `readEdidInto` follows over AUX, `IntelXeFB.cpp` 4449-4456), reads
  in 4-byte chunks on HW_RDY (`gmbus_xfer_read_chunk` 472), a STOP cycle, wait idle; on NAK or timeout reset the
  controller (`intel_gmbus_reset` 219). Polled, no interrupt. The GPIO bit-bang fallback is left out.
* SCDC is I2C address 0x54 on the same pin (`drm_scdc_helper.c` 60).

## 7. HDMI 2.0: scrambling above 340 MHz (SCDC over DDC)

* When: the sink's HDMI Forum VSDB (OUI 0xC45DD8) says SCDC present, and then scrambling is supported (all HDMI 2.0
  sinks above 340 MHz), optionally below 340 MHz too (`LTE_340Mcsc_scramble`): `drm_parse_hdmi_forum_scds`
  (`drm_edid.c` 6313-6360; it also gives the max TMDS character rate, byte 5 × 5 MHz). The source enables scrambling
  and the 1/40 TMDS bit clock ratio when the port clock is above 340 MHz (`intel_hdmi.c` 2432-2440).
* How: SCDC `TMDS_CONFIG` 0x20: bit 1 = clock ratio 1/40, bit 0 = scrambling enable; `SCRAMBLER_STATUS` 0x21 bit 0
  (`drm_scdc.h` 40-46; `drm_scdc_set_high_tmds_clock_ratio` / `drm_scdc_set_scrambling`, `drm_scdc_helper.c` 221-300).
  Write them **before** the port is enabled (a sink drops scrambling if no scrambled clock arrives within 100 ms,
  `intel_hdmi.c` 2757-2773), then `TRANS_DDI_HDMI_SCRAMBLING | TRANS_DDI_HIGH_TMDS_CHAR_RATE`, then poll status.
* After a hotplug on a lit HDMI port: a sink that power-cycled has forgotten SCDC. Linux reads `TMDS_CONFIG` and, if it
  disagrees with the pipe's state, does a full modeset of that pipe (`intel_hdmi_reset_link`, `intel_ddi.c` 4811-4880,
  called for HDMI connectors from `intel_ddi_hotplug` 4890-4914). Same here.
* Which modes need it: 4K60 RGB 8 bpc (594 MHz), 1440p above ~85-90 Hz, 1080p above ~144 Hz. 1080p60 (148.5 MHz) and
  1440p60 (241.5 MHz CVT-RB) do not.

## 8. Hotplug and detection

* HDMI has long pulses only (no IRQ_HPD). Linux's detection is live status and an EDID over DDC
  (`intel_hdmi_detect`, `intel_hdmi.c` 2590-2620: display ≥ 11 checks `intel_digital_port_connected` first).
* In IntelXeFB: `hpdWork` already queues the second-pipe scan for every non-panel pin (2466). `connScan` gains a third
  result: live, no AUX, GMBUS EDID → TMDS sink (HDMI if the CTA HDMI VSDB is there, else DVI), with its max TMDS clock
  and SCDC caps. For pipe A on HDMI the long-pulse path re-reads the EDID over GMBUS (not AUX) and runs the SCDC check.

## 9. Step plan and effort

| # | Step | Effort |
|---|---|---|
| H0 | **Recon with the B570 user.** A probe-stick (Linux) report with the HDMI monitor on: VBT, `i915_display_info` (which DDI, HDMI or DP-with-PCON, port clock), the EDID. Plus a macOS report with today's driver: IntelXeFB's log of the adopted pipe. Decides native vs PCON and the port | 0.5 day ours |
| H1 | Read-only: decode the DDI mode; IntelXeLink and every DP action refuse an HDMI pipe A clearly; a C20 readout dump including `HDMI_RATE`; GMBUS (EDID, I2C read/write); `probeEdid` reads an HDMI pipe A over its pin and never takes another port's AUX EDID; the plan sysctl prints HDMI | 2-3 days |
| H2 | Pipe A across system sleep and DPMS power-down by **replaying the GOP's state** (as the DP path started): C20 context, `PORT_CLOCK_CTL`, `DDI_BUF_CTL`, `PORT_BUF_CTL1`, `TRANS_DDI_FUNC_CTL`, DIP control and AVI data, timings; SCDC rewritten if the GOP scrambled | 3-4 days |
| H3 | Computed TMDS output: §3 PLL with its host test, §4 enable/disable, §5 AVI with its host test, DVI mode, mode validity (≤ min(600 MHz, sink max TMDS)); mode changes on pipe A at the output | 4-6 days |
| H3b | Limited-range RGB through the pipe CSC for CTA modes on sinks without QS | 2 days |
| H4 | HDMI 2.0: HF-VSDB parsing (host-tested against `drm_edid.c` on recorded EDIDs), SCDC, scrambling bits, status poll, the hotplug link check | 2-3 days |
| H5 | HDMI as the second head: `connScan` result, `pipeBOn` with a TMDS output (`NewOutput` without M/N/training), unplug by live status + EDID | 2 days |

Total ≈ 15-20 working days, plus one remote round per step. Each step behind a knob, default off
(`-intelxefb_hdmi` / NVRAM `intelxefb-hdmi=1`), except H1's read-only decoding and EDID, which replace wrong behaviour.
Out of scope: HDMI 2.1 FRL (the FRL tables and `DIV18CLK` exist in Linux, but training is a separate protocol),
audio, HDCP, CEC, YCbCr 4:2:0 (4K120 on HDMI 2.0), 10/12 bpc, VRR on HDMI.

### 9.1 Testing without an HDMI monitor here

* Off the GPU (build Mac): the PLL formula against Linux's tables, the AVI packer, HF-VSDB/VCDB parsing on the B570
  user's EDID and recorded ones, the plan sysctl's arithmetic for an HDMI mode.
* On the B580 here (DP monitor): regressions only, and the GMBUS NAK/timeout path on an empty HDMI connector (a read
  must fail cleanly and release the bus). If the test monitor has an HDMI input, a cable from the B580's HDMI port to
  it is a real native sink (switch inputs) and makes H1-H4 testable here; check that before planning around remote
  rounds.
* With the B570 user: one kit per step, each read-only or behind its knob, with the knob removable from OpenCore's
  picker and the USB stick's EFI as the fallback. Data through IntelXe Manager's Report page (the XR- ID). H1 first
  (nothing written but I2C reads), then H2 (sleep/wake), H3 (a mode change), H4 only if the monitor needs > 340 MHz.

## 10. A DP-to-HDMI protocol converter on a DP port as the second head, today

**The code path** (knob `-intelxefb_pipeb`, default off, never run with a second monitor): a live hotplug pin →
`connScan` (`IntelXeFB.cpp` 5043-5091): AUX power, DPCD 0x000-0x00F (and the extended caps at 0x2200), and for a
branch device (`DOWNSTREAMPORT_PRESENT` bit 0) `SINK_COUNT` (0x200, `DP_GET_SINK_COUNT`): 0 → "not driven"; > 0 → the
EDID through the converter's I2C-over-AUX, the preferred mode → `pipeBOn` (5224) lights pipe B as DP SST (lowest
8b/10b rate and lane count that carry the mode, 24 bpp, full range) and connects head 1. Any pulse on another pin,
long or short (IRQ_HPD), queues a rescan (`hpdWork` 2466 → `pipeBWork` 5413).

**So yes: an active converter is driven exactly like a DP monitor and should work as the second head**, with the
first-run caveats of the second pipe itself. It is also the quickest way to a second HDMI screen: nothing new to build.
Risks, against Linux:

1. **No downstream limit.** IntelXeFB never reads the converter's DFP caps (DPCD 0x80-0x8F). Linux rejects modes above
   the converter's max TMDS clock or dot clock (`intel_dp_mode_valid_downstream`, `intel_dp.c` 1183-1216, from
   `intel_dp_update_dfp` 6160-6189), and `drm_dp_downstream_max_tmds_clock` assumes 300 MHz for an HDMI DFP without
   detailed caps and 165 MHz for DVI (`drm_dp_helper.c` 1345-1403). A 4K60 monitor's preferred mode (594 MHz) behind an
   HDMI 1.4 converter: the DP link trains, the converter cannot send it, the monitor shows nothing.
2. **Sink count rule stricter than Linux.** Linux trusts `SINK_COUNT` only on DPCD ≥ 1.1 branches without the
   `NO_SINK_COUNT` quirk (`drm_dp_read_sink_count_cap`, `drm_dp_helper.c` 1840-1849; CH7511 quirk at 2546) and, for
   detection, only when the downstream port reports HPD; otherwise it probes DDC (`intel_dp_detect_dpcd`, `intel_dp.c`
   6022-6075). Here a branch with `SINK_COUNT` 0 is never driven, even with a monitor behind it.
3. **Unplug behind a lit converter.** The converter keeps HPD up and signals the HDMI unplug with IRQ_HPD and
   `SINK_COUNT` 0. `connScan` skips the lit port (5059) and `pipeBWork` returns while the pin is live and the entry
   still says DP (5422): pipe B stays lit and head 1 connected with no monitor; a different monitor behind the same
   converter keeps the old EDID and mode. Linux re-reads the sink count on the short pulse (`intel_dp_short_pulse`
   5968).
4. **Converter left in DVI mode.** Linux writes `DP_PROTOCOL_CONVERTER_CONTROL_0` (0x3050) `HDMI_DVI_OUTPUT_CONFIG`
   for an HDMI sink on DPCD ≥ 1.3 converters (`intel_dp_configure_protocol_converter`, `intel_dp.c` 4410-4430); not done
   here, so many converters output DVI: no AVI infoframe, no audio, the range left to the sink.
5. **Full-range RGB only** (second-pipe design §2.2). A TV behind the converter that assumes limited range for CTA modes
   shows crushed blacks.
6. Converter timing quirks (slow AUX after power-up, a long first link training) are covered only by the 500 ms settle
   before a rescan (5416).

1-3 are small fixes (DFP caps and the TMDS filter in `connMode`, Linux's sink-count rule and DDC probe, re-reading
`SINK_COUNT` on a short pulse of the lit port): about a day, worth doing before asking the user to try a converter. A
converter on the *first* DP port (pipe A, lit by the GOP) already works as today's DP path; risks 1 and 3-5 apply there
too. Advice to the user meanwhile: an HDMI 2.0 converter with DPCD 1.4 (detailed caps) and a monitor at 1080p or
1440p60.
