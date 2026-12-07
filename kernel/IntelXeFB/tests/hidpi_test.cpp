// SPDX-License-Identifier: MIT
// hidpi_test: offline check of IntelXeFBHidpi.h (issue #10), no GPU needed: which scaled (HiDPI) timings progCheck takes
// on the 2560x1440 test monitor, a 3840x2160 panel and a 3440x1440 one, the limit's tag that hidpi.sh reads, and the
// hardware cursor's descriptor against the conversion buffer.
// c++ -std=c++17 -Wall -Wextra -Wconversion -Wsign-conversion -Werror -I.. -o hidpi_test hidpi_test.cpp && ./hidpi_test
#include <stdio.h>
#include <string.h>
#include "IntelXeFBHidpi.h"

using namespace intelxehidpi;

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); \
	printf("\n"); } } while (0)

static void testLimit()
{
	CHECK(kMaxW == 5120 && kMaxH == 2880, "the limit is 5120x2880, got %ux%u", kMaxW, kMaxH);
	CHECK(kMaxBytes == 5120ull * 4 * 2880, "5120x2880x4 (rows already 64-byte aligned): %llu", (unsigned long long)kMaxBytes);
	CHECK(kMaxBytes >> 20 == 56, "56 MiB a surface, got %llu", (unsigned long long)(kMaxBytes >> 20));
	CHECK(!strcmp(kMaxTag, "intelxefb-hidpi-max=5120x2880"), "tag: %s", kMaxTag);
	CHECK(!strcmp(kMaxTag + kMaxTagPrefix, "5120x2880"), "property value: %s", kMaxTag + kMaxTagPrefix);
	// within the plane's source limit on display 11-29 (icl_sdr_plane_max_width 5120, icl_plane_max_height 4320), above
	// the pipe scaler's source width on display 14 (4096): the reason the old limit no longer applies
	CHECK(kMaxW <= 5120 && kMaxH <= 4320 && kMaxW > 4096, "between the scaler's and the plane's source limits");
	// and far inside the accelerator's: textures/IOSurfaces 16384, IOPresentment planes 8192
	CHECK(kMaxW <= 8192 && kMaxH <= 8192, "within the IOPresentment plane capability");
}

struct T { uint32_t sw, sh, aw, ah; bool ok; const char *what; };

static void testScaledCheck()
{
	const T ts[] = {
		// the 2560x1440 test monitor: hidpi.sh's five sizes (unchanged), and the 5K backing of "looks like 2560x1440"
		{ 4096, 2304, 2560, 1440, true, "hk: looks like 2048x1152 (the largest through 0.1.8)" },
		{ 3840, 2160, 2560, 1440, true, "hk: looks like 1920x1080" },
		{ 3412, 1920, 2560, 1440, true, "hk: looks like 1706x960" },
		{ 3200, 1800, 2560, 1440, true, "hk: looks like 1600x900" },
		{ 2560, 1440 * 2, 2560, 1440, true, "hk: 2560x2880 (vertical only, factor 2)" },
		{ 5120, 2880, 2560, 1440, true, "hk: looks like 2560x1440, the 5K backing (factor 2)" },
		// 4K panel (issue #10)
		{ 5120, 2880, 3840, 2160, true, "4K: looks like 2560x1440" },
		{ 4800, 2700, 3840, 2160, true, "4K: looks like 2400x1350" },
		{ 3840 + 2, 2160 + 2, 3840, 2160, true, "4K: just above the panel" },
		{ 5760, 3240, 3840, 2160, false, "4K: looks like 2880x1620 stays out" },
		{ 6144, 3456, 3840, 2160, false, "4K: looks like 3072x1728 stays out" },
		{ 7680, 4320, 3840, 2160, false, "4K: looks like 3840x2160 stays out" },
		// 3440x1440: 2/3 fits, the wider ones do not
		{ 4584, 1920, 3440, 1440, true, "3440x1440: looks like 2292x960" },
		{ 5160, 2160, 3440, 1440, false, "3440x1440: looks like 2580x1080 is wider than 5120" },
		// one axis over
		{ 5122, 2880, 3840, 2160, false, "width over" },
		{ 5120, 2882, 3840, 2160, false, "height over" },
		// the factor: 3 or more refused
		{ 5120, 2880, 1706, 960, false, "factor 3.0" },
		{ 3840, 2160, 1920, 1080, true, "1080p panel: 3840x2160 (factor 2)" },
		{ 5118, 2878, 1920, 1080, true, "1080p panel: factor 2.67" },
		// upscaled and degenerate
		{ 1920, 1080, 2560, 1440, false, "smaller than the raster" },
		{ 2560, 0, 2560, 1440, false, "no height" },
		{ 0, 0, 2560, 1440, false, "nothing" },
		{ 5120, 2880, 0, 0, false, "no active size" },
	};
	for (const T &t : ts) {
		const char *why = scaledCheck(t.sw, t.sh, t.aw, t.ah);
		CHECK((why == nullptr) == t.ok, "%s: %ux%u on %ux%u -> %s", t.what, t.sw, t.sh, t.aw, t.ah, why ? why : "accepted");
	}
	CHECK(!strcmp(scaledCheck(5760, 3240, 3840, 2160), "scaled size above the HiDPI limit"), "reason for a size over the limit");
	CHECK(!strcmp(scaledCheck(5120, 2880, 1706, 960), "downscale of 3 or more"), "reason for factor 3");
	CHECK(!strcmp(scaledCheck(1920, 1080, 2560, 1440), "upscaled timing"), "reason for an upscale");
	// hidpi.sh's sizes (2x each "looks like") on the test monitor: what 0.1.8 took is still taken
	const uint32_t hk[][2] = { { 2048, 1152 }, { 1920, 1080 }, { 1706, 960 }, { 1600, 900 }, { 1280, 720 } };
	for (auto &l : hk) CHECK(!scaledCheck(2 * l[0], 2 * l[1], 2560, 1440), "hk default size %ux%u", l[0], l[1]);
}

static void testCursor()
{
	// the descriptor the framebuffer gives IOFramebuffer: 256 panel pixels in the mode's coordinates, capped
	CHECK(cursorDescDim(256, 2560, 2560) == 256, "native: 256");
	CHECK(cursorDescDim(256, 1920, 2560) == 192, "a GPU-scaled smaller mode: 192 (as before)");
	CHECK(cursorDescDim(256, 4096, 2560) == 409, "4096 on 2560: 409 (as before)");
	CHECK(cursorDescDim(256, 5120, 2560) == 512, "5120 on 2560: 512");
	CHECK(cursorDescDim(256, 5120, 3840) == 341, "5120 on 3840: 341");
	CHECK(cursorDescDim(256, 7679, 2560) == kCursorSrcMax, "a factor near 3: capped at %u", kCursorSrcMax);
	CHECK(cursorDescDim(256, 2560, 0) == 256, "no panel size: the plane's");
	// what convertCursorImage writes: cursorWidth x cursorHeight 32-bit pixels, cursorWidth = the descriptor halved while
	// the image still fits (IOFramebuffer.cpp); the worst case over every image up to the descriptor fits the buffer
	for (uint32_t space = 1280; space <= 3 * 2560; space += 7) {
		const uint32_t d = cursorDescDim(256, space, 2560);
		uint64_t worst = 0;
		for (uint32_t x = 1; x <= d; x++) {
			uint32_t w = d;
			while ((w >> 1) >= x) w >>= 1;
			if ((uint64_t)w * d * 4 > worst) worst = (uint64_t)w * d * 4;
		}
		CHECK(worst <= kCursorSrcBytes, "mode width %u: descriptor %u, up to %llu bytes into %llu", space, d,
		      (unsigned long long)worst, (unsigned long long)kCursorSrcBytes);
	}
	CHECK(kCursorSrcBytes == 1024 * 1024, "the conversion buffer is 1 MB");
}

int main()
{
	testLimit();
	testScaledCheck();
	testCursor();
	printf("hidpi_test: %d checks, %d failed\n", checks, fails);
	return fails ? 1 : 0;
}
