// SPDX-License-Identifier: MIT
// Xe2_LPD (Display 20.00, Lunar Lake) DMC firmware loader, unused power-well shutdown,
// DC5/DC6 helpers, and eDP PSR1 configuration calculator.
//
// Pure C++17 header (no IOKit/kernel headers) so kernel/IntelXeFB/tests/dmc_test.cpp
// verifies every parser check, MMIO range bound, load plan, power-well mask, and PSR1
// timing calculation on the host against both synthetic blobs and real xe2lpd_dmc.bin.
//
// Register layouts and sequences follow Linux v6.14 drivers/gpu/drm/i915/display/
// (intel_dmc.c, intel_dmc_regs.h, intel_display_power_map.c, intel_display_power_well.c,
// intel_psr.c, intel_psr_regs.h — MIT).
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace intelxedmc {

// ---- Display 20.00 (Xe2_LPD) MMIO register offsets --------------------------------

static constexpr uint32_t kPwrWellCtl1         = 0x45400u; // HSW_PWR_WELL_CTL1 (BIOS)
static constexpr uint32_t kPwrWellCtl2         = 0x45404u; // HSW_PWR_WELL_CTL2 (Driver)
static constexpr uint32_t kDcStateSel          = 0x45500u;
static constexpr uint32_t kDcStateEn           = 0x45504u;
static constexpr uint32_t kDcStateDebug        = 0x45520u;
static constexpr uint32_t kGen9ClkgateDis0     = 0x46530u; // Wa_16015201720
static constexpr uint32_t kMtlPipedmcControl   = 0x45250u;
static constexpr uint32_t kSouthDspclkGateD    = 0xC2020u; // Wa_15013987218
static constexpr uint32_t kDmcSspBase          = 0x8F074u;
static constexpr uint32_t kDmcHtpSkl           = 0x8F004u;
static constexpr uint32_t kDg1DmcDebugDc5Count = 0x134154u; // Display >= 14 DC5 counter
static constexpr uint32_t kDg1DmcDebug3        = 0x13415Cu; // Display >= 14 DC3CO counter

// GEN9_CLKGATE_DIS_0 bits (Wa_16015201720: Display >= 14)
static constexpr uint32_t kMtlPipedmcGatingDisA = 1u << 15;
static constexpr uint32_t kMtlPipedmcGatingDisB = 1u << 14;
// SOUTH_DSPCLK_GATE_D bits (Wa_15013987218: Display 20.00)
static constexpr uint32_t kPchGmbusUnitClkgateDis = 1u << 31;

// DC_STATE_EN (0x45504) values
static constexpr uint32_t kDcStateDisable      = 0u;
static constexpr uint32_t kDcStateEnUptoDc5    = 1u << 0;
static constexpr uint32_t kDcStateEnUptoDc6    = 2u << 0;
static constexpr uint32_t kDcStateEnDc5Dc6Mask = 0x3u;
static constexpr uint32_t kDcStateEnDc9        = 1u << 3;
static constexpr uint32_t kDcStateEnDc3co      = 1u << 30;
static constexpr uint32_t kDcStateDc3coStatus  = 1u << 29;

// DC_STATE_DEBUG (0x45520) bits
static constexpr uint32_t kDcStateDebugMaskCores = 1u << 0;
static constexpr uint32_t kDcStateDebugMaskMemUp = 1u << 1;

// Power well indices in HSW_PWR_WELL_CTL2 (xelpdp_power_wells_main / xe2lpd_power_wells)
// Request bit = 2*idx + 1, State bit = 2*idx.
static constexpr uint32_t kPwIdxPw1 = 0u;  // PG1 (required by Pipe A + eDP)
static constexpr uint32_t kPwIdxPw2 = 1u;  // PG2 (Pipe B/C/D, TC1-4, VGA; MUST be off for DC5/DC6)
static constexpr uint32_t kPwIdxPwA = 5u;  // Pipe A + Panel Fitter A (required)
static constexpr uint32_t kPwIdxPwB = 6u;  // Pipe B (unused on single-pipe eDP)
static constexpr uint32_t kPwIdxPwC = 7u;  // Pipe C (unused on single-pipe eDP)
static constexpr uint32_t kPwIdxPwD = 8u;  // Pipe D (unused on single-pipe eDP)

static inline constexpr uint32_t pwReqBit(uint32_t idx)   { return 1u << (2u * idx + 1u); }
static inline constexpr uint32_t pwStateBit(uint32_t idx) { return 1u << (2u * idx); }

// Strict child-before-parent disable order for unused power wells on single-pipe Pipe A eDP.
static constexpr uint32_t kUnusedPwOrder[4] = { kPwIdxPwD, kPwIdxPwC, kPwIdxPwB, kPwIdxPw2 };

// ---- DMC firmware package format & validator (Linux intel_dmc.c) ------------------

static constexpr uint32_t kMaxDmcIds       = 5u;   // 0=Main, 1..4=Pipe A..D
static constexpr uint32_t kMaxMmioPerPart  = 20u;
static constexpr uint32_t kCssBytes        = 128u;
static constexpr uint32_t kPkgHdrBytes     = 16u;
static constexpr uint32_t kFwInfoBytes     = 12u;
static constexpr uint32_t kHdrBaseBytes    = 20u;
static constexpr uint32_t kHdrV3Bytes      = 256u;
static constexpr uint32_t kMaxWordsDisplay20 = 0x7000u / 4u; // 7168 dwords per DMC (Display >= 14)

static constexpr uint32_t kDmcEvtCount     = 8u;
static constexpr uint32_t kDmcEvtCtlOff    = 0x34u;
static constexpr uint32_t kDmcEvtHtpOff    = 0x04u;
static constexpr uint32_t kDmcEvtDisabled  = (3u << 16) | (0x01u << 8); // EDGE_0_1 + EVENT_ID_FALSE

enum ParseError : int {
	kOk = 0,
	kErrShort = 1,
	kErrCss = 2,
	kErrPkg = 3,
	kErrNoMain = 4,
	kErrHdr = 5,
	kErrRange = 6,
	kErrSize = 7,
};

static inline const char *errName(int e) {
	switch (e) {
	case kOk:        return "ok";
	case kErrShort:  return "truncated";
	case kErrCss:    return "bad CSS header";
	case kErrPkg:    return "bad package header";
	case kErrNoMain: return "no main DMC program";
	case kErrHdr:    return "bad DMC v3 header";
	case kErrRange:  return "MMIO address out of range";
	case kErrSize:   return "DMC payload exceeds limit";
	default:         return "unknown";
	}
}

struct Part {
	bool present = false;
	uint8_t id = 0;
	const uint8_t *payload = nullptr;
	uint32_t words = 0;
	uint32_t startMmio = 0;
	uint32_t mmioCount = 0;
	uint32_t mmioAddr[kMaxMmioPerPart] = {};
	uint32_t mmioData[kMaxMmioPerPart] = {};
};

struct Firmware {
	uint32_t version = 0;       // CSS+0x58: major = version >> 16, minor = version & 0xffff
	uint32_t date = 0;          // CSS+0x14: YYYYMMDD
	Part part[kMaxDmcIds] = {};
};

static inline uint32_t readU32(const uint8_t *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint32_t dmcRegBase(uint32_t id) {
	return id == 0u ? 0x8F000u : (0x5F000u + 0x400u * (id - 1u));
}

static inline bool isDmcEvtCtlReg(uint32_t id, uint32_t reg) {
	const uint32_t start = dmcRegBase(id) + kDmcEvtCtlOff;
	return reg >= start && reg < start + 4u * kDmcEvtCount;
}

static inline bool mmioAddrAllowed(uint32_t reg, uint32_t id) {
	if (id == 0u) return reg >= 0x8F000u && reg <= 0x8FFFFu;
	return reg >= 0x5F000u && reg <= 0x5FFFFu;
}

static inline bool programRangeAllowed(uint32_t startMmio, uint32_t words) {
	if (!words || words > kMaxWordsDisplay20) return false;
	if ((startMmio & 3u) != 0u) return false;
	const uint64_t end = (uint64_t)startMmio + (uint64_t)words * 4u;
	return startMmio >= 0x50000u && end <= 0xA0000u;
}

static inline int parse(const uint8_t *data, uint32_t size, char stepping, char substepping, Firmware *out) {
	if (!out) return kErrHdr;
	*out = Firmware{};
	if (!data || size < kCssBytes + kPkgHdrBytes) return kErrShort;

	// CSS header validation (Linux intel_dmc.c parse_dmc_fw_css)
	const uint32_t modType = readU32(data + 0x00);
	const uint32_t cssLen  = readU32(data + 0x04) * 4u;
	if (modType != 0x09u || cssLen != kCssBytes) return kErrCss;
	out->date    = readU32(data + 0x14);
	out->version = readU32(data + 0x58);

	// Package header v2 validation (32 entries max on Display >= 12)
	const uint32_t pkgOff = kCssBytes;
	const uint8_t pkgVer  = data[pkgOff + 1];
	if (pkgVer != 2u) return kErrPkg;
	constexpr uint32_t kMaxEnt = 32u;
	constexpr uint32_t kPkgBytes = kPkgHdrBytes + kMaxEnt * kFwInfoBytes; // 400 bytes
	if (size - pkgOff < kPkgBytes) return kErrShort;
	if ((uint32_t)data[pkgOff] * 4u != kPkgBytes) return kErrPkg;

	uint32_t numEnt = readU32(data + pkgOff + 12u);
	if (numEnt > kMaxEnt) numEnt = kMaxEnt;

	// Pass 1: find best matching entry per DMC id (specific stepping beats wildcard, as Linux does)
	uint32_t bestOff[kMaxDmcIds] = {};
	uint8_t bestScore[kMaxDmcIds] = {};
	for (uint32_t i = 0; i < numEnt; i++) {
		const uint8_t *e = data + pkgOff + kPkgHdrBytes + i * kFwInfoBytes;
		const uint8_t id = e[1];
		const char st = (char)e[2];
		const char ss = (char)e[3];
		if (id >= kMaxDmcIds) continue;

		uint8_t score = 0;
		if (st == stepping && ss == substepping && st != '*') score = 4;
		else if (st == stepping && ss == '*' && st != '*')    score = 3;
		else if (st == '*' && ss == substepping && ss != '*') score = 2;
		else if (st == '*' && ss == '*')                      score = 1;
		if (score > bestScore[id]) {
			bestScore[id] = score;
			bestOff[id] = readU32(e + 4u);
		}
	}

	// Pass 2: parse DMC v3 headers for matched parts
	for (uint32_t id = 0; id < kMaxDmcIds; id++) {
		if (!bestScore[id]) continue;
		const uint64_t hoff = (uint64_t)pkgOff + kPkgBytes + (uint64_t)bestOff[id] * 4u;
		if (hoff + kHdrV3Bytes > size) return kErrShort;
		const uint8_t *h = data + hoff;
		const uint32_t rem = (uint32_t)(size - hoff);
		if (readU32(h + 0) != 0x40403E3Eu) return kErrHdr;
		if (h[5] != 3u) return kErrHdr;
		if ((uint32_t)h[4] * 4u != kHdrV3Bytes) return kErrHdr;

		const uint32_t words     = readU32(h + 12u);
		const uint32_t startMmio = readU32(h + 20u);
		const uint32_t mc        = readU32(h + 92u); // 20 + 4 + 36 + 32
		if (mc > kMaxMmioPerPart) return kErrHdr;
		if (words > kMaxWordsDisplay20) return kErrSize;
		if (!programRangeAllowed(startMmio, words)) return kErrRange;
		if (rem - kHdrV3Bytes < words * 4u) return kErrShort;

		Part &p = out->part[id];
		p.present   = true;
		p.id        = (uint8_t)id;
		p.payload   = h + kHdrV3Bytes;
		p.words     = words;
		p.startMmio = startMmio;
		p.mmioCount = mc;

		const uint8_t *ma = h + 96u;
		const uint8_t *md = ma + 4u * kMaxMmioPerPart;
		for (uint32_t k = 0; k < mc; k++) {
			p.mmioAddr[k] = readU32(ma + 4u * k);
			p.mmioData[k] = readU32(md + 4u * k);
			if (!mmioAddrAllowed(p.mmioAddr[k], id)) return kErrRange;
		}
	}

	return out->part[0].present ? kOk : kErrNoMain;
}

// Compute the MMIO data value written for entry `k` of part `p`, matching Linux
// `dmc_mmiodata()` / `disable_dmc_evt()` on Display >= 14:
// - Main DMC (id == 0): keep firmware event handlers ENABLED (required for DC5/DC6!)
// - Pipe DMCs (id >= 1): keep event handlers DISABLED by default
static inline uint32_t mmioWriteVal(const Part &p, uint32_t k) {
	if (p.id != 0u && isDmcEvtCtlReg(p.id, p.mmioAddr[k])) return kDmcEvtDisabled;
	return p.mmioData[k];
}

// Emit the full register write sequence matching Linux `intel_dmc_load_program()`
// (caller wraps with Wa_16015201720 on GEN9_CLKGATE_DIS_0 and sets DC_STATE_DEBUG after).
// Returns total writes emitted.
template <typename WriteFn>
static inline uint32_t emitLoadWrites(const Firmware &fw, WriteFn &&wr) {
	uint32_t count = 0;
	// 1. Disable all 8 event handlers on all present DMCs first
	for (uint32_t id = 0; id < kMaxDmcIds; id++) {
		if (!fw.part[id].present) continue;
		const uint32_t base = dmcRegBase(id);
		for (uint32_t h = 0; h < kDmcEvtCount; h++) {
			wr(base + kDmcEvtCtlOff + 4u * h, kDmcEvtDisabled);
			wr(base + kDmcEvtHtpOff + 4u * h, 0u);
			count += 2u;
		}
	}
	// 2. Upload program RAM words for all present DMCs
	for (uint32_t id = 0; id < kMaxDmcIds; id++) {
		const Part &p = fw.part[id];
		if (!p.present) continue;
		for (uint32_t i = 0; i < p.words; i++) {
			wr(p.startMmio + 4u * i, readU32(p.payload + 4u * i));
			count++;
		}
	}
	// 3. Write each DMC's MMIO init list (Main events enabled, Pipe events disabled)
	for (uint32_t id = 0; id < kMaxDmcIds; id++) {
		const Part &p = fw.part[id];
		if (!p.present) continue;
		for (uint32_t k = 0; k < p.mmioCount; k++) {
			wr(p.mmioAddr[k], mmioWriteVal(p, k));
			count++;
		}
	}
	return count;
}

// Disable all 8 event handlers on all 5 DMCs (Main + Pipe A..D), matching Linux
// `intel_dmc_disable_program()` -> `disable_all_event_handlers()` before DC9.
template <typename WriteFn>
static inline uint32_t emitDisableEvents(WriteFn &&wr) {
	uint32_t count = 0;
	for (uint32_t id = 0; id < kMaxDmcIds; id++) {
		const uint32_t base = dmcRegBase(id);
		for (uint32_t h = 0; h < kDmcEvtCount; h++) {
			wr(base + kDmcEvtCtlOff + 4u * h, kDmcEvtDisabled);
			wr(base + kDmcEvtHtpOff + 4u * h, 0u);
			count += 2u;
		}
	}
	return count;
}

// ---- Xe2_LPD (Display 20.00) PICA port remap, DSC, eDP rate & CDCLK helpers -------

// __xe2lpd_port_idx(port) from Linux intel_cx0_phy_regs.h:
// PORT_A (0) -> 7 (0x16FA00), PORT_B (1) -> 8 (0x16FC00), PORT_TC1..4 (3..6) -> 3..6.
static inline constexpr int xe2lpdPortIdx(int port) {
	return port >= 3 ? port : (7 + port);
}

static inline constexpr uint32_t xe2lpdPortBufCtl1(int port) {
	return 0x16F200u + (uint32_t)(xe2lpdPortIdx(port) - 3) * 0x200u;
}

static inline constexpr uint32_t xe2lpdPortClockCtl(int port) {
	return xe2lpdPortBufCtl1(port) + 0x60u;
}

static inline constexpr uint32_t xe2lpdAuxCtl(int port) {
	return xe2lpdPortBufCtl1(port) + 0x10u;
}

// Pipe A..D DSC register block base (Linux intel_vdsc_regs.h: Pipe A = 0x78000, step 0x200).
// Within a pipe block: DSS_CTL1=+0x00, DSS_CTL2=+0x04, DSC0 RC_RANGE=+0x08..+0x24,
// DSC0 RC_BUF_THRESH=+0x54..+0x60, DSC0 PPS0..18=+0x70..+0xB8; DSC1 is +0x100.
static inline constexpr uint32_t dscPipeBase(int pipe) {
	return 0x78000u + (uint32_t)pipe * 0x200u;
}

// Decode VESA eDP 1.4+ DPCD 0x0010..0x001F link rate entry (little-endian 16-bit value
// in units of 200 kHz bit rate -> 10b symbol clock in kHz = raw * 20).
static inline constexpr uint32_t edpRateKhzFromDpcd(uint8_t lo, uint8_t hi) {
	return ((uint32_t)lo | ((uint32_t)hi << 8)) * 20u;
}

// Compute CDCLK_CTL bypass value on Xe2_LPD (clear MDCLK_SOURCE_SEL_CDCLK_PLL bit 25,
// keep CD2X_PIPE_NONE bits 21:19 = 7, matching Linux bxt_cdclk_uninit_hw).
static inline constexpr uint32_t cdclkBypassCtl(uint32_t savedCdclkCtl) {
	return (savedCdclkCtl & ~(1u << 25)) | (7u << 19);
}

// ---- eDP PSR1 registers & configuration calculator (Xe2_LPD / Display 20.00) ------

// Pipe A / Transcoder A PSR1 MMIO offsets
static constexpr uint32_t kEdpPsrCtlA    = 0x60800u;
static constexpr uint32_t kEdpPsrImrA    = 0x60814u;
static constexpr uint32_t kEdpPsrIirA    = 0x60818u;
static constexpr uint32_t kEdpPsrStatusA  = 0x60840u;
static constexpr uint32_t kEdpPsrPerfCntA = 0x60844u; // bits 23:0: cumulative ms in PSR sleep
static constexpr uint32_t kEdpPsrDebugA   = 0x60860u;

// EDP_PSR_CTL bits (Display 20.00)
static constexpr uint32_t kPsrEnable           = 1u << 31;
static constexpr uint32_t kPsrRestoreCtxMask   = 1u << 29; // SW must preserve
static constexpr uint32_t kPsrLinkStandby      = 1u << 27;
static constexpr uint32_t kPsrEntrySetupShift  = 16u;      // bits 17:16 on Display >= 20
static constexpr uint32_t kPsrTp1Tp3           = 1u << 11;
static constexpr uint32_t kPsrCrcEnable        = 1u << 10;
static constexpr uint32_t kPsrTp2Tp3Time500us  = 0u << 8;
static constexpr uint32_t kPsrTp2Tp3Time2500us = 2u << 8;
static constexpr uint32_t kPsrTp4Time0us       = 3u << 6;
static constexpr uint32_t kPsrTp1Time500us     = 0u << 4;
static constexpr uint32_t kPsrTp1Time2500us    = 2u << 4;
static constexpr uint32_t kPsrIdleFramesMask   = 0xFu;

// EDP_PSR_DEBUG bits (Display 20.00 eDP: mask HPD, MEMUP, LPSP; leave DISP_REG_WRITE unmasked!)
static constexpr uint32_t kPsrDebugMaskLpsp    = 1u << 27;
static constexpr uint32_t kPsrDebugMaskMemup   = 1u << 26;
static constexpr uint32_t kPsrDebugMaskHpd     = 1u << 25;
static constexpr uint32_t kPsrDebugEdpLnl      = kPsrDebugMaskLpsp | kPsrDebugMaskMemup | kPsrDebugMaskHpd;

// EDP_PSR_STATUS (0x60840) state field (bits 31:29)
static constexpr uint32_t kPsrStatusStateMask  = 0x7u << 29;

static inline const char *psrStatusName(uint32_t statusReg) {
	switch ((statusReg >> 29) & 0x7u) {
	case 0: return "IDLE";
	case 1: return "SRDONACK";
	case 2: return "SRDENT";
	case 3: return "BUFOFF";
	case 4: return "SRDOFFACK";
	case 5: return "AUX_SENDING";
	case 6: return "AUX_DONE";
	case 7: return "SRDENT_ON_EXIT";
	default: return "?";
	}
}

// VESA eDP DPCD registers for PSR1
static constexpr uint32_t kDpcdMaxLaneCount    = 0x0002u; // bit 6 = TPS3 supported
static constexpr uint32_t kDpcdAlpmCap         = 0x002Eu;
static constexpr uint32_t kDpcdPsrSupport      = 0x0070u; // >= 1 means PSR1 supported
static constexpr uint32_t kDpcdPsrCaps         = 0x0071u; // bit 0: link train req, bits 3:1: setup time
static constexpr uint32_t kDpcdPsrEnCfg        = 0x0170u;

// DP_PSR_EN_CFG (0x0170) bits
static constexpr uint8_t kDpPsrEnable          = 1u << 0;
static constexpr uint8_t kDpPsrMainLinkActive  = 1u << 1;
static constexpr uint8_t kDpPsrCrcVerification = 1u << 2;
static constexpr uint8_t kDpPsrFrameCapture    = 1u << 3;

struct Psr1Config {
	bool valid = false;
	bool linkStandby = false;
	uint8_t entrySetupFrames = 0;
	uint8_t idleFrames = 6;
	uint8_t dpcdEnPre = 0;     // written first (without DP_PSR_ENABLE)
	uint8_t dpcdEnCfg = 0;     // written second (with DP_PSR_ENABLE)
	uint32_t psrDebug = 0;     // EDP_PSR_DEBUG
	uint32_t psrCtl = 0;       // EDP_PSR_CTL (excluding preserved bit 29)
	uint32_t setupTimeUs = 0;
	uint32_t setupLines = 0;
};

// Decode VESA DPCD 0x0071 bits 3:1 setup time in microseconds (drm_dp_psr_setup_time).
// Returns -1 if reserved (7).
static inline int psrSetupTimeUs(uint8_t dpcdPsrCaps) {
	const uint32_t code = (dpcdPsrCaps >> 1) & 0x7u;
	if (code > 6u) return -1;
	return (int)(330u - 55u * code);
}

// Compute Xe2_LPD (Display 20.00) eDP PSR1 register & DPCD values.
// mode: 1 = PSR1 link-standby, 2 = PSR1 link-off (deepest, allows DC5/DC6 with screen on).
static inline Psr1Config computePsr1Config(uint8_t dpcd0002, uint8_t dpcd0070, uint8_t dpcd0071,
                                           uint32_t vdisplay, uint32_t vtotal, uint32_t htotal,
                                           uint32_t pclkKhz, int mode, bool safestTp = false) {
	Psr1Config c{};
	if ((mode != 1 && mode != 2) || (dpcd0070 & 0x07u) < 1u) return c;
	if (!vdisplay || vtotal <= vdisplay + 1u || !htotal || !pclkKhz) return c;

	const int setupUs = psrSetupTimeUs(dpcd0071);
	if (setupUs < 0) return c;

	// scanlines = ceil(setupUs * pclkKhz / (htotal * 1000))
	const uint64_t denom = (uint64_t)htotal * 1000ull;
	const uint64_t lines = ((uint64_t)setupUs * (uint64_t)pclkKhz + denom - 1ull) / denom;
	const uint32_t vblankLines = vtotal - vdisplay - 1u;

	c.setupTimeUs = (uint32_t)setupUs;
	c.setupLines  = (uint32_t)lines;
	c.entrySetupFrames = (lines > vblankLines) ? 1u : 0u; // Display >= 20 supports 1..3 setup frames
	c.linkStandby = (mode == 1);
	c.idleFrames  = 6u; // Linux minimum: covers HW off-by-one

	uint8_t dp = kDpPsrCrcVerification;
	if (c.linkStandby) dp |= kDpPsrMainLinkActive;
	if (c.entrySetupFrames > 0u) dp |= kDpPsrFrameCapture;
	c.dpcdEnPre = dp;
	c.dpcdEnCfg = (uint8_t)(dp | kDpPsrEnable);

	c.psrDebug = kPsrDebugEdpLnl;

	uint32_t ctl = kPsrEnable | kPsrCrcEnable | kPsrTp4Time0us | (c.idleFrames & kPsrIdleFramesMask);
	if (c.linkStandby) ctl |= kPsrLinkStandby;
	ctl |= ((uint32_t)(c.entrySetupFrames & 0x3u) << kPsrEntrySetupShift);
	if (dpcd0002 & (1u << 6)) ctl |= kPsrTp1Tp3; // DP_TPS3_SUPPORTED
	if (safestTp) ctl |= kPsrTp1Time2500us | kPsrTp2Tp3Time2500us;
	else          ctl |= kPsrTp1Time500us  | kPsrTp2Tp3Time500us;
	c.psrCtl = ctl;
	c.valid = true;
	return c;
}

} // namespace intelxedmc
