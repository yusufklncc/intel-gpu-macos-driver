// SPDX-License-Identifier: MIT
// Host unit tests for Display 14 (BMG) and Display 20.00 (LNL) hardware cursor DDB/WM planning.
#include "../IntelXeCursorPlan.h"
#include <cstdio>
#include <cstdlib>

using namespace intelxecursor;

static int gFails = 0;
#define CHECK(cond, msg) do { \
	if (!(cond)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, msg); gFails++; } \
} while (0)

int main()
{
	// 1. BMG (isLnl=false): room in 1024-block slice -> unchanged plane 1, cursor right after.
	{
		const uint32_t pbuf = (900u << 16) | 0u;
		DdbPlan d = planDdb(false, pbuf, 0, 0x80008031u, 0);
		CHECK(d.ok, "BMG with room should succeed");
		CHECK(!d.shrinkPlane, "BMG should never shrink plane 1");
		CHECK(d.curStart == 901u, "BMG cursor starts at end+1");
		CHECK(d.curBufCfg == ((932u << 16) | 901u), "BMG CUR_BUF_CFG");
		CHECK(d.newPlaneBufCfg == pbuf, "BMG plane DDB unchanged");
	}

	// 2. BMG (isLnl=false): full 1024-block slice -> must fail cleanly as before.
	{
		DdbPlan d = planDdb(false, (1023u << 16) | 0u, 0, 0x80008031u, 0);
		CHECK(!d.ok, "BMG full 1024 slice must refuse");
	}

	// 3. LNL (isLnl=true): live H3C MegaBook 14 GOP state (PLANE_BUF_CFG_1A = 0x07ff0000, WM0=49, SAGV=121).
	{
		const uint32_t pbuf = 0x07ff0000u;   // 0..2047
		DdbPlan d = planDdb(true, pbuf, 0, 0x80008031u, 0x80014079u);
		CHECK(d.ok, "LNL live 0..2047 should succeed via carve-out");
		CHECK(d.shrinkPlane, "LNL full bank must shrink plane 1");
		CHECK(d.newPlaneBufCfg == 0x07df0000u, "LNL plane 1 shrunk to 0..2015");
		CHECK(d.curStart == 2016u, "LNL cursor starts at 2016");
		CHECK(d.curBufCfg == 0x07ff07e0u, "LNL cursor gets 2016..2047");
		// Verify zero overlap and strictly inside bank 0..2047
		const uint32_t pEnd = (d.newPlaneBufCfg >> 16) & 0xFFFu;
		const uint32_t cStart = d.curBufCfg & 0xFFFu;
		const uint32_t cEnd = (d.curBufCfg >> 16) & 0xFFFu;
		CHECK(pEnd + 1u == cStart, "plane and cursor adjacent with zero overlap");
		CHECK(cEnd == 2047u, "cursor stays inside 0..2047 bank");
	}

	// 4. LNL (isLnl=true): plane 1 already leaves room in bank -> no shrink.
	{
		const uint32_t pbuf = (1999u << 16) | 0u;
		DdbPlan d = planDdb(true, pbuf, 0, 0x80008031u, 0x80014079u);
		CHECK(d.ok, "LNL with headroom succeeds");
		CHECK(!d.shrinkPlane, "LNL with headroom does not shrink plane 1");
		CHECK(d.curStart == 2000u, "LNL cursor starts at 2000");
		CHECK(d.curBufCfg == ((2031u << 16) | 2000u), "LNL cursor 2000..2031");
	}

	// 5. LNL (isLnl=true): plane 1 in second bank (2048..4095) full -> carves 4064..4095.
	{
		const uint32_t pbuf = (4095u << 16) | 2048u;
		DdbPlan d = planDdb(true, pbuf, 0, 0x80008031u, 0x80014079u);
		CHECK(d.ok && d.shrinkPlane, "LNL bank 1 carve-out succeeds");
		CHECK(d.newPlaneBufCfg == ((4063u << 16) | 2048u), "LNL bank 1 plane 2048..4063");
		CHECK(d.curBufCfg == ((4095u << 16) | 4064u), "LNL bank 1 cursor 4064..4095");
	}

	// 6. LNL (isLnl=true): plane 1 too small relative to SAGV WM -> must refuse safely.
	{
		const uint32_t pbuf = (2047u << 16) | 1850u;   // only 198 blocks
		DdbPlan d = planDdb(true, pbuf, 0, 0x80008031u, 0x80014079u);
		CHECK(!d.ok, "LNL tight plane DDB must refuse");
	}

	// 7. Existing cursor DDB non-zero -> must refuse on both BMG and LNL.
	{
		CHECK(!planDdb(false, 0x03000000u, 0x03500330u, 0, 0).ok, "BMG busy cursor DDB refused");
		CHECK(!planDdb(true,  0x07ff0000u, 0x07ff07e0u, 0, 0).ok, "LNL busy cursor DDB refused");
	}

	// 8. Watermark values fit inside kCurDdbBlocks (32).
	{
		const uint32_t w0 = curWm0Val(), ws = curWmSagvVal();
		CHECK((w0 & kCurWmEn) && (w0 & 0xFFFu) <= kCurDdbBlocks, "WM0 enabled and <= 32 blocks");
		CHECK((ws & kCurWmEn) && (ws & 0xFFFu) <= kCurDdbBlocks, "WM_SAGV enabled and <= 32 blocks");
		CHECK((ws & 0xFFFu) >= (w0 & 0xFFFu), "WM_SAGV >= WM0");
	}

	// 9. HiDPI cursor descriptor dimension clamping (never exceeds kCurDim = 256).
	{
		CHECK(clampCursorDescDim(2880, 2880) == 256, "1:1 native panel -> 256");
		CHECK(clampCursorDescDim(3360, 2880) == 256, "HiDPI scaled > native clamped to 256");
		CHECK(clampCursorDescDim(1440, 2880) == 128, "Half space -> 128");
		CHECK(clampCursorDescDim(0, 2880) == 1, "Zero space clamped to 1");
	}

	if (gFails) {
		fprintf(stderr, "cursor_test: %d failure(s)\n", gFails);
		return 1;
	}
	printf("cursor_test: ALL PASS\n");
	return 0;
}
