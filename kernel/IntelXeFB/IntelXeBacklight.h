// SPDX-License-Identifier: MIT
// Pure-C++ eDP AUX backlight protocol planning & conversion for IntelXeFB (Lunar Lake Display 20.00 / Xe2_LPD).
// Header-only and IOKit-free so every protocol detection, IEEE-754 binary16 DisplayID luminance parse, and
// perceptual/linear brightness conversion is unit-tested on the host (tests/backlight_test.cpp).
//
// Supports two AUX protocols (matching Linux drivers/gpu/drm/i915/display/intel_dp_aux_backlight.c):
//   1. Intel eDP HDR TCON AUX Nits (DPCD 0x340..0x344, 0x354..0x355) — used by Lunar Lake OLED panels
//      (e.g. EDO EE00QBA62.A: cap1=0x57 bit4=NITS_CAP, ctrl=0x10 AUX_ENABLE, 0x354/0x355 = 507 nits).
//   2. Standard VESA eDP 1.2–1.4b AUX Backlight (DPCD 0x701..0x702, 0x720..0x724) — fallback for non-HDR eDP panels.
//
// Zero floating-point / SSE instructions (100% kernel-safe integer arithmetic).
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace xebl {

// DPCD addresses
constexpr uint32_t kDpcdSourceOui         = 0x300;   // Intel Source OUI { 0x00, 0xAA, 0x01 } (must rewrite after PPS0 power-off!)
constexpr uint8_t  kIntelSourceOui[3]     = { 0x00, 0xAA, 0x01 };
constexpr uint32_t kDpcdIntelHdrCap0      = 0x340;
constexpr uint32_t kDpcdIntelHdrCap1      = 0x341;
constexpr uint32_t kDpcdIntelHdrCap2      = 0x342;
constexpr uint32_t kDpcdIntelHdrCtrl      = 0x344;
constexpr uint32_t kDpcdIntelNitsLsb      = 0x354;   // 2-byte little-endian nits (0x354 LSB, 0x355 MSB)

constexpr uint8_t  kIntelCap1Nits         = 1u << 4; // INTEL_EDP_HDR_TCON_BRIGHTNESS_NITS_CAP
constexpr uint8_t  kIntelCtrlAuxEnable    = 1u << 4; // INTEL_EDP_HDR_TCON_BRIGHTNESS_AUX_ENABLE

constexpr uint32_t kDpcdEdpCap1           = 0x701;
constexpr uint32_t kDpcdEdpBlCap          = 0x702;
constexpr uint32_t kDpcdEdpDispCtrl       = 0x720;
constexpr uint32_t kDpcdEdpBlModeSet      = 0x721;
constexpr uint32_t kDpcdEdpBlMsb          = 0x722;
constexpr uint32_t kDpcdEdpBlLsb          = 0x723;
constexpr uint32_t kDpcdEdpPwmBitCount    = 0x724;

constexpr uint8_t  kEdpCap1TconBl         = 1u << 0; // DP_EDP_TCON_BACKLIGHT_ADJUSTMENT_CAP
constexpr uint8_t  kEdpBlCapAuxSet        = 1u << 1; // DP_EDP_BACKLIGHT_BRIGHTNESS_AUX_SET_CAP
constexpr uint8_t  kEdpBlCap16Bit         = 1u << 2; // DP_EDP_BACKLIGHT_BRIGHTNESS_BYTE_COUNT (1 = 16-bit)
constexpr uint8_t  kEdpDispCtrlBlEnable   = 1u << 0; // DP_EDP_BACKLIGHT_ENABLE
constexpr uint8_t  kEdpBlModeMask         = 0x03u;
constexpr uint8_t  kEdpBlModeDpcd         = 0x02u;   // DP_EDP_BACKLIGHT_CONTROL_MODE_DPCD

constexpr uint32_t kUiMax                 = 1024u;   // macOS IODisplayParameters "brightness" range [0, 1024]
constexpr uint32_t kLinMax                = 65536u;  // macOS IODisplayParameters "linear-brightness" 16.16 range [0, 65536]

enum Mode : uint8_t {
	kModeNone         = 0,
	kModeIntelHdrNits = 1,
	kModeVesaAux      = 2,
};

struct ProbeInput {
	bool isLnl;
	bool hasAux;
	uint8_t intelCap0;
	uint8_t intelCap1;
	uint8_t intelCap2;
	uint8_t intelCtrl;
	uint16_t intelBootNits;
	uint8_t edpCap1;
	uint8_t edpBlCap;
	uint8_t edpPwmBits;
	uint16_t vesaBootRaw;
	uint16_t edidMinNits;   // 0 if unknown
	uint16_t edidMaxNits;   // 0 if unknown
};

struct Plan {
	Mode mode;
	uint16_t hwMin;         // minimum non-zero hardware level (e.g. 10 nits, or 1 for VESA)
	uint16_t hwMax;         // maximum hardware level (e.g. 507 nits, or 0xFFFF / 0xFF for VESA)
	uint16_t hwCur;         // initial hardware level (0..hwMax)
	uint8_t vesaBytes;      // 1 or 2 (VESA mode only)
	uint8_t vesaShift;      // left shift if pwmBits < 8*vesaBytes (VESA mode only)
};

// Pure-integer IEEE-754 binary16 (half-precision float) -> rounded uint16_t (clamped to [0, 65535]).
// Used to decode DisplayID 2.0 Display Parameters Data Block (tag 0x21) luminance values without FPU/SSE.
static inline uint16_t f16ToU16(uint16_t h)
{
	if (h & 0x8000u) return 0;   // negative -> 0
	const uint32_t exp = (h >> 10) & 0x1Fu;
	const uint32_t mant = h & 0x03FFu;
	if (exp == 0 || exp == 31u) return 0;   // zero / subnormal (< 6e-5) / inf / NaN
	const int32_t shift = (int32_t)exp - 25;   // value = (1024 + mant) * 2^(exp - 15 - 10)
	const uint32_t sig = 1024u + mant;
	if (shift >= 0) {
		if (shift >= 16) return 65535u;
		const uint32_t v = sig << shift;
		return v > 65535u ? 65535u : (uint16_t)v;
	}
	const uint32_t rshift = (uint32_t)(-shift);
	if (rshift >= 31u) return 0;
	return (uint16_t)(sig >> rshift);   // floor: 507.5 nits -> 507 (matches GOP 0x01fb, never exceeds rated max)
}

// Parse DisplayID 2.0 Display Parameters Data Block (tag 0x21, len >= 27) from EDID extension blocks.
// Extracts max luminance (full-frame, bytes 21..22) and min luminance (bytes 25..26).
static inline bool parseDisplayIdLuminance(const uint8_t *edid, uint32_t edidLen, uint16_t *minNits, uint16_t *maxNits)
{
	if (!edid || edidLen < 256u || !minNits || !maxNits) return false;
	*minNits = 0;
	*maxNits = 0;
	for (uint32_t blk = 1; (blk + 1u) * 128u <= edidLen; blk++) {
		const uint8_t *ext = edid + blk * 128u;
		if (ext[0] != 0x70u) continue;   // DisplayID extension tag
		const uint8_t ver = ext[1];
		if ((ver & 0xF0u) != 0x20u) continue;   // DisplayID 2.x
		uint32_t sectionLen = ext[2];
		if (sectionLen > 121u) sectionLen = 121u;
		uint32_t pos = 5u;
		const uint32_t end = 5u + sectionLen;
		while (pos + 3u <= end) {
			const uint8_t tag = ext[pos];
			const uint8_t dlen = ext[pos + 2u];
			if (pos + 3u + dlen > end) break;
			if (tag == 0x21u && dlen >= 27u) {
				const uint8_t *d = ext + pos + 3u;
				const uint16_t rawMax = (uint16_t)((uint32_t)d[21] | ((uint32_t)d[22] << 8));
				const uint16_t rawMin = (uint16_t)((uint32_t)d[25] | ((uint32_t)d[26] << 8));
				const uint16_t mx = f16ToU16(rawMax);
				const uint16_t mn = f16ToU16(rawMin);
				if (mx >= 50u && mx <= 10000u) {
					*maxNits = mx;
					*minNits = (mn > 0 && mn < mx) ? mn : 10u;
					return true;
				}
			}
			pos += 3u + dlen;
		}
	}
	return false;
}

static inline Plan computePlan(const ProbeInput &in)
{
	Plan p = {};
	if (!in.isLnl || !in.hasAux) return p;

	// Priority 1: Intel eDP HDR TCON AUX Nits protocol (0x340..0x355).
	if ((in.intelCap1 & kIntelCap1Nits) && ((in.intelCtrl & kIntelCtrlAuxEnable) || (in.intelCap2 & 0x01u))) {
		p.mode = kModeIntelHdrNits;
		uint16_t mx = in.edidMaxNits;
		if (mx < 50u || mx > 4000u) mx = (in.intelBootNits >= 50u && in.intelBootNits <= 4000u) ? in.intelBootNits : 400u;
		if (in.intelBootNits > mx && in.intelBootNits <= 4000u) mx = in.intelBootNits;
		uint16_t mn = (in.edidMinNits >= 1u && in.edidMinNits < mx / 2u) ? in.edidMinNits : 10u;
		if (mn >= mx) mn = 1u;
		p.hwMin = mn;
		p.hwMax = mx;
		p.hwCur = (in.intelBootNits > 0 && in.intelBootNits <= mx) ? in.intelBootNits : mx;
		return p;
	}

	// Priority 2: Standard VESA eDP AUX backlight (0x720..0x724).
	if ((in.edpCap1 & kEdpCap1TconBl) && (in.edpBlCap & kEdpBlCapAuxSet)) {
		p.mode = kModeVesaAux;
		const bool is16 = (in.edpBlCap & kEdpBlCap16Bit) != 0;
		p.vesaBytes = is16 ? 2u : 1u;
		uint8_t bits = in.edpPwmBits;
		const uint8_t maxBits = is16 ? 16u : 8u;
		if (bits == 0 || bits > maxBits) bits = maxBits;
		p.vesaShift = (uint8_t)(maxBits - bits);
		p.hwMax = (uint16_t)((1u << bits) - 1u);
		p.hwMin = (p.hwMax >= 100u) ? (uint16_t)(p.hwMax / 100u) : 1u;
		uint16_t cur = (uint16_t)(in.vesaBootRaw >> p.vesaShift);
		if (cur > p.hwMax) cur = p.hwMax;
		p.hwCur = cur ? cur : p.hwMax;
		return p;
	}

	return p;
}

// Pure-integer perceptual gamma 2.2 LUT: round((i / 64.0)^2.2 * 65536) for i in [0..64].
// macOS 26 CoreDisplay drives built-in non-Apple panels by sending uniform 16-step values
// (multiples of 4096 = 65536/16) to "linear-brightness". Applying x^2.2 in integer math
// gives perceptually uniform steps on OLED panels (11 -> 15 -> ... -> 118 -> ... -> 507 nits)
// while keeping the panel strictly inside its EDID-rated [hwMin, hwMax] range.
static constexpr uint32_t kGamma22Lut[65] = {
	    0u,     7u,    32u,    78u,   147u,   240u,   359u,   504u,
	  676u,   875u,  1104u,  1361u,  1648u,  1966u,  2314u,  2693u,
	 3104u,  3547u,  4022u,  4530u,  5072u,  5646u,  6255u,  6897u,
	 7574u,  8286u,  9033u,  9815u, 10632u, 11486u, 12375u, 13301u,
	14263u, 15262u, 16298u, 17371u, 18482u, 19630u, 20817u, 22041u,
	23303u, 24604u, 25944u, 27322u, 28740u, 30196u, 31692u, 33228u,
	34803u, 36418u, 38073u, 39768u, 41504u, 43280u, 45097u, 46955u,
	48854u, 50794u, 52775u, 54797u, 56861u, 58967u, 61115u, 63304u,
	65536u,
};

// Map perceptual slider x in [0..kLinMax] -> linear fraction y in [0..kLinMax] via x^2.2.
static inline uint32_t gamma22Forward(uint32_t x)
{
	if (x == 0) return 0;
	if (x >= kLinMax) return kLinMax;
	const uint32_t idx = x >> 10;       // 0..63 (each bucket = 1024)
	const uint32_t rem = x & 1023u;
	const uint32_t y0 = kGamma22Lut[idx];
	const uint32_t y1 = kGamma22Lut[idx + 1u];
	return y0 + ((y1 - y0) * rem + 512u) / 1024u;
}

// Inverse of gamma22Forward: linear fraction y in [0..kLinMax] -> perceptual x in [0..kLinMax].
static inline uint32_t gamma22Inverse(uint32_t y)
{
	if (y == 0) return 0;
	if (y >= kLinMax) return kLinMax;
	uint32_t lo = 0, hi = 63u;
	while (lo < hi) {
		const uint32_t mid = lo + (hi - lo + 1u) / 2u;
		if (kGamma22Lut[mid] <= y) lo = mid;
		else hi = mid - 1u;
	}
	const uint32_t y0 = kGamma22Lut[lo];
	const uint32_t y1 = kGamma22Lut[lo + 1u];
	const uint32_t dy = y1 - y0;
	const uint32_t frac = dy ? ((y - y0) * 1024u + dy / 2u) / dy : 0u;
	const uint32_t x = (lo << 10) + frac;
	return x > kLinMax ? kLinMax : x;
}

// Pure linear [0..kLinMax] -> hardware level [0, hwMin..hwMax] (A/B fallback when bl_gamma=0).
static inline uint16_t linearToHw(const Plan &p, uint32_t lin)
{
	if (p.mode == kModeNone || p.hwMax == 0) return 0;
	if (lin == 0) return 0;
	if (lin >= kLinMax) return p.hwMax;
	const uint64_t span = (uint64_t)(p.hwMax - p.hwMin);
	const uint64_t hw = (uint64_t)p.hwMin + (span * lin + kLinMax / 2u) / kLinMax;
	return hw > p.hwMax ? p.hwMax : (uint16_t)hw;
}

// Perceptual gamma-2.2 slider [0..kLinMax] -> hardware level [0, hwMin..hwMax].
static inline uint16_t perceptualToHw(const Plan &p, uint32_t slider)
{
	if (p.mode == kModeNone || p.hwMax == 0) return 0;
	if (slider == 0) return 0;
	if (slider >= kLinMax) return p.hwMax;
	const uint32_t lin = gamma22Forward(slider);
	const uint64_t span = (uint64_t)(p.hwMax - p.hwMin);
	const uint64_t hw = (uint64_t)p.hwMin + (span * lin + kLinMax / 2u) / kLinMax;
	return hw > p.hwMax ? p.hwMax : (uint16_t)hw;
}

// Perceptual macOS "brightness" slider [0..kUiMax] -> hardware level [0, hwMin..hwMax].
static inline uint16_t uiToHw(const Plan &p, uint32_t ui)
{
	if (p.mode == kModeNone || p.hwMax == 0 || ui == 0) return 0;
	if (ui >= kUiMax) return p.hwMax;
	return perceptualToHw(p, ui << 6);
}

static inline uint32_t hwToLinear(const Plan &p, uint16_t hw)
{
	if (p.mode == kModeNone || p.hwMax == 0 || hw == 0) return 0;
	if (hw >= p.hwMax) return kLinMax;
	if (hw <= p.hwMin) return 1u;
	const uint64_t span = (uint64_t)(p.hwMax - p.hwMin);
	uint32_t lin = (uint32_t)(((uint64_t)(hw - p.hwMin) * kLinMax + span / 2u) / span);
	if (lin == 0) lin = 1u;
	if (lin > kLinMax) lin = kLinMax;
	return lin;
}

static inline uint32_t hwToPerceptual(const Plan &p, uint16_t hw)
{
	if (p.mode == kModeNone || p.hwMax == 0 || hw == 0) return 0;
	if (hw >= p.hwMax) return kLinMax;
	if (hw <= p.hwMin) return 1u;
	uint32_t x = gamma22Inverse(hwToLinear(p, hw));
	if (x == 0) x = 1u;
	if (x > kLinMax) x = kLinMax;
	return x;
}

static inline uint32_t hwToUi(const Plan &p, uint16_t hw)
{
	if (p.mode == kModeNone || p.hwMax == 0 || hw == 0) return 0;
	if (hw >= p.hwMax) return kUiMax;
	if (hw <= p.hwMin) return 1u;
	uint32_t ui = (hwToPerceptual(p, hw) + 32u) >> 6;
	if (ui == 0) ui = 1u;
	if (ui > kUiMax) ui = kUiMax;
	return ui;
}

// Encode hardware level into the 2-byte DPCD payload (little-endian for Intel HDR nits, big-endian for VESA AUX).
static inline uint32_t encodePayload(const Plan &p, uint16_t hw, uint8_t out[2])
{
	if (p.mode == kModeIntelHdrNits) {
		out[0] = (uint8_t)(hw & 0xFFu);
		out[1] = (uint8_t)((hw >> 8) & 0xFFu);
		return 2u;
	}
	if (p.mode == kModeVesaAux) {
		const uint16_t raw = (uint16_t)(hw << p.vesaShift);
		if (p.vesaBytes == 2u) {
			out[0] = (uint8_t)((raw >> 8) & 0xFFu);
			out[1] = (uint8_t)(raw & 0xFFu);
			return 2u;
		}
		out[0] = (uint8_t)(raw & 0xFFu);
		out[1] = 0;
		return 1u;
	}
	out[0] = out[1] = 0;
	return 0;
}

static inline const char *modeName(Mode m)
{
	switch (m) {
	case kModeIntelHdrNits: return "intel-hdr-nits";
	case kModeVesaAux:      return "vesa-aux";
	default:                return "none";
	}
}

}   // namespace xebl
