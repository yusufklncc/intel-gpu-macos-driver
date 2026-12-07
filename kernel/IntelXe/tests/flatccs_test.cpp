// SPDX-License-Identifier: MIT
// Host unit tests for kernel/IntelXe/xe_flatccs.h (LNL M4 system-memory flat CCS eligibility, VM_BIND validation,
// and Xe2 XY_CTRL_SURF_COPY_BLT dword encoding against Linux drivers/gpu/drm/xe).
#include <stdio.h>
#include <stdint.h>
#include "../xe_flatccs.h"

static int gPass, gFail;

static void check(bool ok, const char *name) {
	if (ok) {
		gPass++;
	} else {
		gFail++;
		fprintf(stderr, "FAIL: %s\n", name);
	}
}

int main() {
	// 1. xeSysBoNeedsCcsClear: exhaustive combinations
	for (int cap = 0; cap <= 1; cap++)
		for (int bios = 0; bios <= 1; bios++)
			for (int knob = 0; knob <= 1; knob++)
				for (int vram = 0; vram <= 1; vram++)
					for (int noComp = 0; noComp <= 1; noComp++)
						for (uint16_t caching = 0; caching <= 3; caching++) {
							const bool got = xeSysBoNeedsCcsClear(cap != 0, bios != 0, knob != 0, vram != 0, noComp != 0, caching);
							const bool expect = cap && bios && knob && !vram && !noComp && (caching == kXeCpuCachingWc);
							check(got == expect, "xeSysBoNeedsCcsClear truth table");
						}

	// Spot-check key real-world scenarios:
	// LNL WC compressible BO -> MUST clear
	check(xeSysBoNeedsCcsClear(true, true, true, false, false, kXeCpuCachingWc), "LNL WC compressible clears");
	// LNL WB BO -> NEVER clears (XE_CACHE_WB_COMPRESSION invalid on LNL)
	check(!xeSysBoNeedsCcsClear(true, true, true, false, false, kXeCpuCachingWb), "LNL WB skipped");
	// LNL surfvram / NO_COMPRESSION BO -> NEVER clears
	check(!xeSysBoNeedsCcsClear(true, true, true, false, true, kXeCpuCachingWc), "LNL noComp skipped");
	// LNL BIOS XE2_FLAT_CCS_ENABLE=0 -> NEVER clears
	check(!xeSysBoNeedsCcsClear(true, false, true, false, false, kXeCpuCachingWc), "LNL BIOS disabled skipped");
	// LNL kill switch off -> NEVER clears
	check(!xeSysBoNeedsCcsClear(true, true, false, false, false, kXeCpuCachingWc), "LNL knob off skipped");
	// BMG dGPU -> NEVER uses sys flat-CCS clear (sysFlatCcsCap=false, or isVram=true)
	check(!xeSysBoNeedsCcsClear(false, true, true, true, false, kXeCpuCachingWc), "BMG VRAM skipped");

	// 2. xeVmBindCompCheck: BMG unchanged, LNL requires ccsCleared, compOnly requires patComp
	for (int hasVram = 0; hasVram <= 1; hasVram++)
		for (int boVram = 0; boVram <= 1; boVram++)
			for (int noComp = 0; noComp <= 1; noComp++)
				for (int ccsCleared = 0; ccsCleared <= 1; ccsCleared++)
					for (int patComp = 0; patComp <= 1; patComp++)
						for (int compOnly = 0; compOnly <= 1; compOnly++) {
							const bool got = xeVmBindCompCheck(hasVram != 0, boVram != 0, noComp != 0, ccsCleared != 0, patComp != 0, compOnly != 0);
							bool expect = true;
							if (!patComp) {
								expect = !compOnly;
							} else {
								if (noComp) expect = false;
								else if (!hasVram && !boVram) expect = (ccsCleared != 0);
							}
							check(got == expect, "xeVmBindCompCheck truth table");
						}

	// 2b. xeSurfVramCcsAllowed: exhaustive combinations (LNL shared Tile4+Flat-CCS)
	for (int hasVram = 0; hasVram <= 1; hasVram++)
		for (int bios = 0; bios <= 1; bios++)
			for (int ok = 0; ok <= 1; ok++)
				for (int sfc = 0; sfc <= 2; sfc++)
					for (int svccs = 0; svccs <= 1; svccs++)
						for (int ccap = 0; ccap <= 1; ccap++)
							for (int rcap = 0; rcap <= 1; rcap++) {
								const bool got = xeSurfVramCcsAllowed(hasVram != 0, bios != 0, ok != 0, sfc, svccs, ccap != 0, rcap != 0);
								const bool expect = !hasVram && bios && ok && sfc > 0 && svccs > 0 && ccap && rcap;
								check(got == expect, "xeSurfVramCcsAllowed truth table");
							}
	// BMG dGPU must never allow shared sys Flat-CCS
	check(!xeSurfVramCcsAllowed(true, true, true, 2, 1, true, true), "BMG never allows LNL shared CCS");
	// Vulkan WSI / older NVMTL without client opt-in must never get LNL shared CCS
	check(!xeSurfVramCcsAllowed(false, true, true, 2, 1, false, true), "non-opt-in client stays uncompressed");
	// Old WindowServer without CCS reader opt-in must never cause creators to produce LNL_CCS
	check(!xeSurfVramCcsAllowed(false, true, true, 2, 1, true, false), "no CCS WindowServer reader stays uncompressed");
	// Valid LNL shared Flat-CCS
	check(xeSurfVramCcsAllowed(false, true, true, 2, 1, true, true), "LNL shared CCS allowed when all gates pass");

	// 2c. xe2UnifiedCompFormat (Bspec 63919 / xe2.xml UNIFIED_COMPRESSION_FORMAT)
	check(xe2UnifiedCompFormat(4u) == 2u, "32bpp -> CMF_R8_G8_B8_A8 (2)");
	check(xe2UnifiedCompFormat(8u) == 7u, "64bpp -> CMF_R16_G16_B16_A16 (7)");
	check(xe2UnifiedCompFormat(1u) == 0u, "other cpp -> 0");

	// 3. xeEmitCopyCcsXe2: exact Linux xe_migrate.c:1042-1066 dword verification
	{
		// Single 4 KB page: direct zero src (kCcsZeroVa = 6 TB) -> indirect dst (kCcsClearVa = 7 TB), mocs uc=3
		uint32_t dw[5] = {};
		const uint64_t srcVa = 6ull << 40;
		const uint64_t dstVa = 7ull << 40;
		const uint32_t n = xeEmitCopyCcsXe2(dw, dstVa, true, srcVa, false, 4096, 3);
		check(n == 5, "emit 4KB returns 5 dwords");
		// dw0: (2<<29)|(0x48<<22)|3 | (1<<21 direct src) | (0<<20 indirect dst) | ((1-1)<<9)
		check(dw[0] == ((2u << 29) | (0x48u << 22) | 3u | (1u << 21)), "4KB dw0 exact");
		check(dw[1] == 0u, "4KB dw1 src lo");
		check(dw[2] == ((uint32_t)(srcVa >> 32) | (3u << 28)), "4KB dw2 src hi + mocs");
		check(dw[3] == 0u, "4KB dw3 dst lo");
		check(dw[4] == ((uint32_t)(dstVa >> 32) | (3u << 28)), "4KB dw4 dst hi + mocs");
	}
	{
		// Max 4 MiB chunk (1024 pages -> field = 1023 = 0x3ff in bits [18:9]) with non-zero low/high addresses
		uint32_t dw[5] = {};
		const uint64_t srcVa = 0x0000060000001000ull;
		const uint64_t dstVa = 0x0000070012345000ull;
		const uint32_t n = xeEmitCopyCcsXe2(dw, dstVa, true, srcVa, false, kXeCcsMaxChunkBytes, 3);
		check(n == 5, "emit 4MiB returns 5 dwords");
		check(dw[0] == ((2u << 29) | (0x48u << 22) | 3u | (1u << 21) | (1023u << 9)), "4MiB dw0 exact");
		check(dw[1] == 0x00001000u, "4MiB dw1 src lo");
		check(dw[2] == (0x00000600u | (3u << 28)), "4MiB dw2 src hi + mocs");
		check(dw[3] == 0x12345000u, "4MiB dw3 dst lo");
		check(dw[4] == (0x00000700u | (3u << 28)), "4MiB dw4 dst hi + mocs");
	}
	{
		// Indirect src -> Direct dst (reverse direction, e.g. CCS save)
		uint32_t dw[5] = {};
		const uint32_t n = xeEmitCopyCcsXe2(dw, 0x200000ull, false, 0x400000ull, true, 65536, 3);
		check(n == 5, "emit indirect->direct returns 5");
		check(dw[0] == ((2u << 29) | (0x48u << 22) | 3u | (1u << 20) | (15u << 9)), "indirect->direct dw0 exact");
	}
	{
		// Invalid inputs rejected cleanly
		uint32_t dw[5] = {};
		check(xeEmitCopyCcsXe2(nullptr, 0x1000, true, 0x1000, false, 4096, 3) == 0, "null dw rejected");
		check(xeEmitCopyCcsXe2(dw, 0x1000, true, 0x1000, false, 0, 3) == 0, "zero size rejected");
		check(xeEmitCopyCcsXe2(dw, 0x1000, true, 0x1000, false, 4097, 3) == 0, "unaligned size rejected");
		check(xeEmitCopyCcsXe2(dw, 0x1000, true, 0x1000, false, kXeCcsMaxChunkBytes + 4096, 3) == 0, ">4MiB rejected");
		check(xeEmitCopyCcsXe2(dw, 0x1800, true, 0x1000, false, 4096, 3) == 0, "unaligned dst rejected");
		check(xeEmitCopyCcsXe2(dw, 0x1000, true, 0x1080, false, 4096, 3) == 0, "unaligned src rejected");
		check(xeEmitCopyCcsXe2(dw, 1ull << 48, true, 0x1000, false, 4096, 3) == 0, ">48b dst rejected");
		check(xeEmitCopyCcsXe2(dw, 0x1000, true, 1ull << 48, false, 4096, 3) == 0, ">48b src rejected");
	}
	{
		// Async multi-slot VA window invariants ([7 TB, 8 TB), 16 x 64 GiB, disjoint 1 GiB PDP subtrees)
		const uint64_t base = 7ull << 40;
		check(kXeCcsSlotCount == 16u, "slot count 16");
		check(kXeCcsSlotStride == (1ull << 36), "slot stride 64 GiB");
		check((kXeCcsSlotStride & ((1ull << 30) - 1)) == 0, "slot stride 1 GiB PDP aligned");
		check((uint64_t)kXeCcsSlotCount * kXeCcsSlotStride == (1ull << 40), "16 slots span exactly 1 TB");
		check(!xeCcsSlotFits(0), "0 bytes rejected");
		check(xeCcsSlotFits(4096), "4 KiB fits");
		check(xeCcsSlotFits(kXeCcsSlotStride), "64 GiB fits");
		check(!xeCcsSlotFits(kXeCcsSlotStride + 4096), ">64 GiB rejected");
		for (uint32_t i = 0; i < kXeCcsSlotCount; i++) {
			const uint64_t va = xeCcsSlotVa(base, i);
			check(va >= base && va + kXeCcsSlotStride <= (8ull << 40), "slot inside [7TB, 8TB)");
			check((va >> 48) == 0, "slot VA within 48-bit");
			uint32_t dw[5] = {};
			check(xeEmitCopyCcsXe2(dw, va, true, 6ull << 40, false, kXeCcsMaxChunkBytes, 3) == 5, "slot emit ok");
			if (i > 0) check(va == xeCcsSlotVa(base, i - 1) + kXeCcsSlotStride, "slots strictly disjoint");
		}
		check(xeCcsSlotVa(base, kXeCcsSlotCount) == base, "slot index wraps cleanly");
	}
	{
		// Exhaustive truth table for xeIgpuPrivateCcsAllowed (live private Flat-CCS query for sandboxed apps)
		for (int hv = 0; hv <= 1; hv++)
		for (int bc = 0; bc <= 1; bc++)
		for (int ok = 0; ok <= 1; ok++)
		for (int sf = -1; sf <= 2; sf++) {
			const bool got = xeIgpuPrivateCcsAllowed(hv != 0, bc != 0, ok != 0, sf);
			const bool want = !hv && bc && ok && sf >= 2;
			check(got == want, "xeIgpuPrivateCcsAllowed truth table");
		}
	}

	printf("flatccs_test: %d passed, %d failed\n", gPass, gFail);
	return gFail ? 1 : 0;
}
