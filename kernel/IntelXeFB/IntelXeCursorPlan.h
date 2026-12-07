// SPDX-License-Identifier: MIT
// Pure DDB & watermark planning helpers for IntelXeFB's hardware cursor plane (Display 14 BMG + Display 20.00 Xe2_LPD LNL).
// Header-only and IOKit-free so it can be unit-tested on the host (kernel/IntelXeFB/tests/cursor_test.cpp).
#pragma once
#include <stdint.h>

namespace intelxecursor {

constexpr uint32_t kCurDim = 256;
constexpr uint32_t kCurBytes = kCurDim * kCurDim * 4;   // 256 KiB (256x256 ARGB8888)
constexpr uint32_t kCurPages = kCurBytes / 0x1000u;     // 64 x 4 KiB pages
constexpr uint32_t kCurDdbBlocks = 32;                  // skl_cursor_allocation: 32 blocks (16 KiB)
constexpr uint32_t kCurWmEn = 1u << 31;

struct DdbPlan {
	bool ok;
	bool shrinkPlane;
	uint32_t curStart;          // inclusive DDB block start for cursor ([curStart .. curStart + kCurDdbBlocks - 1])
	uint32_t curBufCfg;         // CUR_BUF_CFG value: ((curStart + kCurDdbBlocks - 1) << 16) | curStart
	uint32_t newPlaneBufCfg;    // PLANE_BUF_CFG1 value (unchanged unless shrinkPlane == true)
};

// Extract the required DDB block count from an enabled PLANE_WM register (bits 11:0 when bit 31 is set, else 0).
static inline uint32_t wmBlocks(uint32_t wmReg)
{
	return (wmReg & kCurWmEn) ? (wmReg & 0xFFFu) : 0u;
}

// Plan cursor DDB placement inside the pipe's existing DBUF bank.
// - BMG (!isLnl): identical to legacy behavior — right after plane 1 inside the first 1024-block DBUF slice.
// - LNL (isLnl, Display 20.00 Xe2_LPD): GOP often assigns the entire 2048-block MBUS bank (0..2047) to plane 1.
//   If room already exists in the same 2048-block bank after plane 1, use it directly; otherwise carve 32 blocks
//   off the top of plane 1 (same bank, zero MBUS-crossing risk) provided plane 1 retains generous margin over its
//   level-0 and SAGV watermarks.
static inline DdbPlan planDdb(bool isLnl, uint32_t planeBufCfg, uint32_t curBufCfg,
                              uint32_t planeWm0Reg, uint32_t planeWmSagvReg)
{
	DdbPlan p = { false, false, 0, 0, planeBufCfg };
	if (curBufCfg != 0) return p;   // firmware or another owner already holds cursor DDB

	const uint32_t start = planeBufCfg & 0xFFFu;
	const uint32_t end = (planeBufCfg >> 16) & 0xFFFu;
	if (end < start) return p;

	if (!isLnl) {
		if (end + 1u + kCurDdbBlocks > 1024u) return p;
		p.ok = true;
		p.curStart = end + 1u;
		p.curBufCfg = ((p.curStart + kCurDdbBlocks - 1u) << 16) | p.curStart;
		return p;
	}

	// Xe2_LPD (Display 20.00): stay strictly inside plane 1's 2048-block MBUS bank (S0+S1 = 0..2047, S2+S3 = 2048..4095).
	const uint32_t bankEnd = ((end / 2048u) + 1u) * 2048u;
	if (end + 1u + kCurDdbBlocks <= bankEnd) {
		p.ok = true;
		p.curStart = end + 1u;
		p.curBufCfg = ((p.curStart + kCurDdbBlocks - 1u) << 16) | p.curStart;
		return p;
	}

	// Carve kCurDdbBlocks from the top of plane 1's allocation if plane 1 still has ample headroom over its WMs.
	const uint32_t planeBlocks = end - start + 1u;
	const uint32_t wm0 = wmBlocks(planeWm0Reg);
	const uint32_t wmSagv = wmBlocks(planeWmSagvReg);
	const uint32_t maxWm = wmSagv > wm0 ? wmSagv : wm0;
	const uint32_t minRemain = (maxWm + 64u) > 256u ? (maxWm + 64u) : 256u;
	if (planeBlocks < kCurDdbBlocks + minRemain) return p;

	const uint32_t newEnd = end - kCurDdbBlocks;
	p.ok = true;
	p.shrinkPlane = true;
	p.curStart = newEnd + 1u;
	p.curBufCfg = ((p.curStart + kCurDdbBlocks - 1u) << 16) | p.curStart;
	p.newPlaneBufCfg = (newEnd << 16) | start;
	return p;
}

// Level-0 cursor watermark: 4 lines, 16 blocks (holds 8 lines of a 256x256 32bpp cursor at 2 blocks/line).
static inline uint32_t curWm0Val()
{
	return kCurWmEn | (4u << 14) | 16u;
}

// Display 20.00 (Xe2_LPD) SAGV cursor watermark: 8 lines, 24 blocks (<= 32-block DDB, >2x typical ~22 us SAGV).
static inline uint32_t curWmSagvVal()
{
	return kCurWmEn | (8u << 14) | 24u;
}

// Clamp IOHardwareCursorDescriptor width/height so convertCursorImage can never overflow the 256x256 fCurSrc buffer
// even in HiDPI modes where the logical coordinate space exceeds the native panel dimensions.
static inline uint32_t clampCursorDescDim(uint32_t spaceDim, uint32_t panelDim)
{
	if (!panelDim) return kCurDim;
	uint32_t d = (uint32_t)(((uint64_t)kCurDim * spaceDim) / panelDim);
	if (d == 0) d = 1;
	if (d > kCurDim) d = kCurDim;
	return d;
}

}   // namespace intelxecursor
