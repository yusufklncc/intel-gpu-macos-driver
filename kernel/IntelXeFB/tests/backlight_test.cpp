// SPDX-License-Identifier: MIT
// Host unit tests for IntelXeBacklight.h (Lunar Lake eDP AUX OLED/LCD backlight planning & math).
#include "../IntelXeBacklight.h"
#include <cstdio>
#include <cstring>

using namespace xebl;

static int gChecks = 0, gFails = 0;
#define CHECK(cond, msg) do { \
	gChecks++; \
	if (!(cond)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, msg); gFails++; } \
} while (0)

int main()
{
	// 1. IEEE-754 binary16 decoding (exact values from H3C MegaBook 14 EDO OLED EE00QBA62.A EDID)
	CHECK(f16ToU16(0x5FEE) == 507u, "0x5fee floors to 507 nits (exact GOP match)");
	CHECK(f16ToU16(0x4900) == 10u, "0x4900 == 10.0 nits");
	CHECK(f16ToU16(0x0000) == 0u, "zero");
	CHECK(f16ToU16(0xFC00) == 0u, "-inf clamped to 0");
	CHECK(f16ToU16(0x7C00) == 0u, "+inf returns 0");
	CHECK(f16ToU16(0xBC00) == 0u, "negative returns 0");

	// 2. DisplayID 2.0 tag 0x21 luminance parsing on real EDO OLED block structure
	uint8_t edid[256];
	memset(edid, 0, sizeof(edid));
	edid[126] = 1;
	uint8_t *ext = edid + 128;
	ext[0] = 0x70;   // DisplayID
	ext[1] = 0x20;   // v2.0
	ext[2] = 32;     // section bytes
	ext[5] = 0x21;   // Display Parameters Data Block
	ext[6] = 0x00;
	ext[7] = 29;     // payload len
	// data[21:23] = 0x5FEE (507.5 nits), data[25:27] = 0x4900 (10.0 nits)
	ext[8 + 21] = 0xEE; ext[8 + 22] = 0x5F;
	ext[8 + 25] = 0x00; ext[8 + 26] = 0x49;
	uint16_t mn = 0, mx = 0;
	CHECK(parseDisplayIdLuminance(edid, sizeof(edid), &mn, &mx), "DisplayID 2.0 parsed");
	CHECK(mn == 10u && (mx == 508u || mx == 507u), "parsed min=10 max=507..508");

	// 3. Discrete BMG never enables eDP backlight
	ProbeInput bmg = {};
	bmg.isLnl = false; bmg.hasAux = true;
	bmg.intelCap1 = 0x57; bmg.intelCtrl = 0x10; bmg.intelBootNits = 507;
	CHECK(computePlan(bmg).mode == kModeNone, "BMG stays kModeNone");

	// 4. Real H3C MegaBook 14 LNL OLED probe values -> kModeIntelHdrNits
	ProbeInput lnl = {};
	lnl.isLnl = true; lnl.hasAux = true;
	lnl.intelCap0 = 0x01; lnl.intelCap1 = 0x57; lnl.intelCap2 = 0x01;
	lnl.intelCtrl = 0x10; lnl.intelBootNits = 507;
	lnl.edpCap1 = 0x81; lnl.edpBlCap = 0xA6;
	lnl.edidMinNits = mn; lnl.edidMaxNits = mx;
	Plan p = computePlan(lnl);
	CHECK(p.mode == kModeIntelHdrNits, "LNL OLED selects Intel HDR Nits");
	CHECK(p.hwMin == 10u && p.hwMax == mx && p.hwCur == 507u, "LNL OLED bounds & boot cur");

	// 5. Monotonic perceptual gamma-2.2 curve & round-trip checks
	CHECK(uiToHw(p, 0) == 0u, "ui=0 -> 0 nits");
	CHECK(uiToHw(p, 1) == 10u, "ui=1 -> minNits");
	CHECK(uiToHw(p, kUiMax) == p.hwMax, "ui=1024 -> maxNits");
	const uint16_t mid = uiToHw(p, 512);
	CHECK(mid >= 115u && mid <= 122u, "50% perceptual ui slider ~= 118 nits (x^2.2)");
	uint16_t prev = 0;
	for (uint32_t u = 0; u <= kUiMax; u++) {
		const uint16_t h = uiToHw(p, u);
		CHECK(h >= prev, "uiToHw monotonic");
		prev = h;
	}
	CHECK(perceptualToHw(p, 0) == 0u, "perceptual lin=0 -> 0 nits");
	CHECK(perceptualToHw(p, 4096) >= 10u && perceptualToHw(p, 4096) <= 13u, "step 1/16 ~= 11 nits (gentle OLED low end)");
	CHECK(perceptualToHw(p, 32768) >= 115u && perceptualToHw(p, 32768) <= 122u, "step 8/16 ~= 118 nits (perceptual 50%)");
	CHECK(perceptualToHw(p, 57344) >= 375u && perceptualToHw(p, 57344) <= 385u, "step 14/16 ~= 380 nits (visible high steps)");
	CHECK(perceptualToHw(p, kLinMax) == p.hwMax, "step 16/16 == maxNits");
	prev = 0;
	for (uint32_t l = 0; l <= kLinMax; l += 64u) {
		const uint16_t h = perceptualToHw(p, l);
		CHECK(h >= prev, "perceptualToHw monotonic");
		prev = h;
	}
	CHECK(hwToUi(p, 0) == 0u, "hw=0 -> ui=0");
	CHECK(hwToUi(p, p.hwMax) == kUiMax, "hw=max -> ui=1024");
	CHECK(hwToPerceptual(p, 0) == 0u, "hw=0 -> perceptual=0");
	CHECK(hwToPerceptual(p, p.hwMax) == kLinMax, "hw=max -> perceptual=65536");
	const uint32_t rtMid = hwToPerceptual(p, perceptualToHw(p, 32768));
	CHECK(rtMid >= 32400u && rtMid <= 33200u, "hwToPerceptual(perceptualToHw(32768)) round-trips cleanly");
	CHECK(hwToLinear(p, p.hwMax) == kLinMax, "hw=max -> linear=65536");
	CHECK(linearToHw(p, 32768) >= 250u && linearToHw(p, 32768) <= 265u, "raw linear 50% (32768) ~= 259 nits");

	// 6. Intel HDR Nits payload encoding (little-endian LSB, MSB)
	uint8_t buf[2] = {};
	CHECK(encodePayload(p, 507, buf) == 2u && buf[0] == 0xFB && buf[1] == 0x01, "507 nits -> FB 01");
	CHECK(encodePayload(p, 200, buf) == 2u && buf[0] == 0xC8 && buf[1] == 0x00, "200 nits -> C8 00");

	// 7. VESA eDP 16-bit fallback when Intel HDR cap absent
	ProbeInput vesa = {};
	vesa.isLnl = true; vesa.hasAux = true;
	vesa.edpCap1 = 0x81; vesa.edpBlCap = 0xA6; vesa.edpPwmBits = 12; vesa.vesaBootRaw = 0x8000;
	Plan vp = computePlan(vesa);
	CHECK(vp.mode == kModeVesaAux && vp.vesaBytes == 2u && vp.vesaShift == 4u, "VESA 12-in-16 plan");
	CHECK(vp.hwMax == 4095u && vp.hwCur == 2048u, "VESA boot cur shifted");
	CHECK(encodePayload(vp, 0x0ABC, buf) == 2u && buf[0] == 0xAB && buf[1] == 0xC0, "VESA big-endian shifted");

	printf("backlight_test: %d checks, %d failed\n", gChecks, gFails);
	return gFails ? 1 : 0;
}
