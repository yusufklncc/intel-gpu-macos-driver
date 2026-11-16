// SPDX-License-Identifier: MIT
// edidhpd_test: offline check of IntelXeEdidHpd.h (EDID re-detection on a DP hotplug), with the real EDID parser and mode
// table builder (IntelXeEdid.cpp), no GPU needed. A made-up 2560x1440 monitor shaped like the Odyssey G5: a 165 Hz
// detailed timing in the base block (the firmware's), a CTA block, and a DisplayID block whose 180 Hz Type I timing is
// the same raster at a higher clock. Its standby EDID is the same without the DisplayID block.
// c++ -std=c++17 -Wall -Wextra -I.. -o edidhpd_test edidhpd_test.cpp ../IntelXeEdid.cpp && ./edidhpd_test
#include <stdio.h>
#include <string.h>
#include "IntelXeEdid.h"
#include "IntelXeEdidHpd.h"

using namespace intelxehpd;

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); \
	printf("\n"); } } while (0)
#define EQ(a, b) CHECK((long long)(a) == (long long)(b), "%s = %lld, want %lld", #a, (long long)(a), (long long)(b))

// the raster: 2560x1440, htotal 2640 (h sync 48/32), vtotal 1481 (v sync 3/5)
enum { kW = 2560, kH = 1440, kHT = 2640, kVT = 1481, kHso = 48, kHsw = 32, kVso = 3, kVsw = 5 };
static const uint32_t kClk165 = 64511;   // 10 kHz: 645.11 MHz = 164.998 Hz on the raster
static const uint32_t kClk180 = 70377;   // 703.77 MHz = 179.9995 Hz

static void dtd(uint8_t *d, uint32_t clk10k)
{
	const uint32_t hb = kHT - kW, vb = kVT - kH;
	d[0] = (uint8_t)clk10k; d[1] = (uint8_t)(clk10k >> 8);
	d[2] = (uint8_t)kW; d[3] = (uint8_t)hb; d[4] = (uint8_t)((kW >> 8) << 4 | (hb >> 8));
	d[5] = (uint8_t)kH; d[6] = (uint8_t)vb; d[7] = (uint8_t)((kH >> 8) << 4 | (vb >> 8));
	d[8] = kHso; d[9] = kHsw; d[10] = (uint8_t)((kVso & 15) << 4 | (kVsw & 15)); d[11] = 0;
	d[12] = 0x50; d[13] = 0x2E; d[14] = 0x21;   // 597 x 336 mm
	d[17] = 0x18 | 0x02;                        // digital separate sync, h-, v+
}

static void blockSumTest(uint8_t *b) { blockSum(b); }

// base + CTA + DisplayID (384 bytes): what the G5 serves when it is awake
static uint32_t makeEdid(uint8_t *e)
{
	memset(e, 0, 384);
	static const uint8_t hdr[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };
	memcpy(e, hdr, 8);
	e[8] = 0x4C; e[9] = 0x2D;   // "SAM"
	e[10] = 0x01; e[16] = 1; e[17] = 34;
	e[18] = 1; e[19] = 4;       // EDID 1.4
	e[20] = 0xA5;               // digital, 8 bpc, DisplayPort
	e[21] = 60; e[22] = 34; e[23] = 120;
	e[24] = 0x03;               // preferred timing is native, continuous frequency
	for (int i = 38; i < 54; i++) e[i] = 0x01;   // no standard timings
	dtd(e + 54, kClk165);
	uint8_t *r = e + 72;        // range limits only: 48-180 Hz, 30-267 kHz, 710 MHz
	r[3] = 0xFD; r[4] = 0x08; r[5] = 48; r[6] = 180; r[7] = 30; r[8] = 267 - 255; r[9] = 71; r[10] = 0x01;
	r[11] = 0x0A; for (int i = 12; i < 18; i++) r[i] = 0x20;
	uint8_t *n = e + 90;        // monitor name
	n[3] = 0xFC; memcpy(n + 5, "Odyssey G5\n  ", 13);
	uint8_t *dm = e + 108; dm[3] = 0x10;   // dummy
	e[126] = 2;
	blockSumTest(e);
	uint8_t *c = e + 128;       // CTA-861 rev 3, no data blocks, no DTDs
	c[0] = 0x02; c[1] = 0x03; c[2] = 0x04; c[3] = 0x00;
	blockSumTest(c);
	uint8_t *x = e + 256;       // DisplayID 1.3: one Type I timing, 2560x1440 at 180 Hz on the same raster
	x[0] = 0x70; x[1] = 0x13; x[2] = 23; x[3] = 0x00; x[4] = 0;
	uint8_t *t = x + 5;
	t[0] = 0x03; t[1] = 0x00; t[2] = 20;
	uint8_t *dsc = t + 3;
	auto w16 = [](uint8_t *q, uint32_t v) { q[0] = (uint8_t)v; q[1] = (uint8_t)(v >> 8); };
	const uint32_t cc = kClk180 - 1;
	dsc[0] = (uint8_t)cc; dsc[1] = (uint8_t)(cc >> 8); dsc[2] = (uint8_t)(cc >> 16);
	dsc[3] = 0x04;              // 16:9, not preferred
	w16(dsc + 4, kW - 1); w16(dsc + 6, kHT - kW - 1); w16(dsc + 8, kHso - 1); w16(dsc + 10, kHsw - 1);
	w16(dsc + 12, kH - 1); w16(dsc + 14, kVT - kH - 1); w16(dsc + 16, (kVso - 1) | 0x8000); w16(dsc + 18, kVsw - 1);
	uint8_t sum = 0;
	for (int i = 1; i < 5 + 23; i++) sum = (uint8_t)(sum + x[i]);
	x[5 + 23] = (uint8_t)(0x100 - sum);
	blockSumTest(x);
	return 384;
}

static bool blockOk(const uint8_t *b) { uint8_t s = 0; for (int i = 0; i < 128; i++) s = (uint8_t)(s + b[i]); return s == 0; }

static int buildModes(const uint8_t *e, uint32_t len, intelxeedid::Result *res, intelxeedid::DriverMode *out)
{
	if (!intelxeedid::parse(e, len, res)) return -1;
	static intelxeedid::Mode valid[intelxeedid::kMaxModes];
	intelxeedid::Sink sk = {};
	sk.maxDotclk = 1305600; sk.linkRate = 810000; sk.lanes = 4; sk.bpp = 24; sk.displayVer = 14;
	int nv = 0;
	for (int i = 0; i < res->count; i++) {
		const intelxeedid::Mode &m = res->modes[i];
		int st = intelxeedid::modeValid(m, sk);
		for (int j = 0; st == intelxeedid::kOk && j < nv; j++) if (intelxeedid::sameTimings(valid[j], m)) st = intelxeedid::kDuplicate;
		if (st == intelxeedid::kOk) valid[nv++] = m;
	}
	intelxeedid::sort(valid, nv);
	intelxeedid::Panel pn = {};
	pn.width = kW; pn.height = kH; pn.htotal = kHT; pn.vtotal = kVT; pn.pclkHz = (uint64_t)kClk165 * 10000;
	pn.hsyncStart = kW + kHso; pn.hsyncEnd = kW + kHso + kHsw; pn.vsyncStart = kH + kVso; pn.vsyncEnd = kH + kVso + kVsw;
	pn.vrr = false; pn.scaling = true; pn.rates = true; pn.commonRates = false; pn.maxVtotal = 8192; pn.edid = res;
	return intelxeedid::buildDriverModes(valid, nv, pn, out, intelxeedid::kMaxDriverModes);
}

static int find180(const intelxeedid::DriverMode *m, int n)
{
	for (int i = 0; i < n; i++) if (m[i].w == kW && m[i].h == kH && m[i].pclkKhz == kClk180 * 10) return i;
	return -1;
}

static void testStrip()
{
	uint8_t e[512], s[512], s2[512];
	const uint32_t len = makeEdid(e);
	CHECK(blockOk(e) && blockOk(e + 128) && blockOk(e + 256), "the made-up EDID's checksums");
	CHECK(hasDisplayIdBlock(e, len), "DisplayID block present");
	const uint32_t sl = edidStripDisplayId(e, len, s, sizeof s);
	EQ(sl, 256);
	EQ(s[126], 1);
	CHECK(blockOk(s) && blockOk(s + 128), "checksums after the strip");
	CHECK(!memcmp(s + 128, e + 128, 128), "the CTA block is kept");
	CHECK(!hasDisplayIdBlock(s, sl), "no DisplayID block after the strip");
	CHECK(!memcmp(s, e, 126), "the base block is the same up to its extension count");
	EQ(edidStripDisplayId(s, sl, s2, sizeof s2), 256);
	CHECK(edidSame(s, sl, s2, 256), "stripping twice changes nothing");
	EQ(edidStripDisplayId(e, len, s, 255), 0);   // no room
	EQ(edidStripDisplayId(e, 100, s, sizeof s), 0);   // no base block
	CHECK(edidSame(e, len, e, len) && !edidSame(e, len, s, sl) && !edidSame(e, 256, s, 256), "edidSame");
}

static void testVerdict()
{
	EQ(verdict(false, true, true, false), kReadFailed);
	EQ(verdict(true, false, true, false), kReadFailed);
	EQ(verdict(true, true, false, false), kUnstable);
	EQ(verdict(true, true, false, true), kUnstable);
	EQ(verdict(true, true, true, true), kSame);
	EQ(verdict(true, true, true, false), kChanged);
	CHECK(edidComplete(3, 384) && !edidComplete(3, 256) && !edidComplete(1, 0) && edidComplete(1, 128), "edidComplete");
	EQ(retriesFor(1u << 25), 5);   // TC2: the G5's port
	EQ(retriesFor(1u << 16), 1);   // DDI A
	EQ(retriesFor(0), 0);
}

static void testModes()
{
	static uint8_t e[512], s[512];
	static intelxeedid::Result rf, rs;
	static intelxeedid::DriverMode mf[intelxeedid::kMaxDriverModes], ms[intelxeedid::kMaxDriverModes];
	const uint32_t len = makeEdid(e), sl = edidStripDisplayId(e, len, s, sizeof s);
	const int nf = buildModes(e, len, &rf, mf), ns = buildModes(s, sl, &rs, ms);
	CHECK(nf > 0 && ns > 0, "mode lists %d %d", nf, ns);
	CHECK(rf.hasDisplayId && !rs.hasDisplayId, "parse: DisplayID %d / %d", rf.hasDisplayId, rs.hasDisplayId);
	EQ(rf.blocks, 3); EQ(rs.blocks, 2);
	const int i180 = find180(mf, nf);
	CHECK(i180 >= 0, "the awake EDID gives the 180 Hz entry (%d modes)", nf);
	CHECK(find180(ms, ns) < 0, "the standby EDID has no 180 Hz entry");
	const uint64_t fw = (uint64_t)kClk165 * 10000, p180 = (uint64_t)kClk180 * 10000;
	if (i180 >= 0) {
		EQ(mf[i180].vt, kVT);
		CHECK(mf[i180].milliHz > 179900 && mf[i180].milliHz < 180100, "180 Hz entry at %u mHz", mf[i180].milliHz);
		// running at 180 Hz, the EDID unchanged: the same entry
		MapResult m = mapMode(mf, nf, kW, kH, kVT, p180, fw);
		CHECK(m.exact && m.index == i180, "180 Hz maps onto itself (%d %d)", m.index, (int)m.exact);
		// running at 180 Hz, the standby EDID arrives: the firmware's timing at the same size, to be programmed
		m = mapMode(ms, ns, kW, kH, kVT, p180, fw);
		CHECK(!m.exact && m.index >= 0 && ms[m.index].why == intelxeedid::kWhyFirmware && ms[m.index].w == kW && ms[m.index].pclkKhz == 0,
		      "180 Hz without DisplayID -> the firmware's entry (%d %d)", m.index, (int)m.exact);
		// running at the firmware's 165 Hz: in both lists, exactly
		m = mapMode(ms, ns, kW, kH, kVT, fw, fw);
		CHECK(m.exact && ms[m.index].why == intelxeedid::kWhyFirmware, "165 Hz in the standby list");
		m = mapMode(mf, nf, kW, kH, kVT, fw, fw);
		CHECK(m.exact && mf[m.index].why == intelxeedid::kWhyFirmware, "165 Hz in the awake list");
	}
	// a size neither list has: not mapped (the driver keeps the running timing as an extra entry)
	MapResult m = mapMode(ms, ns, 1234, 567, kVT, fw, fw);
	EQ(m.index, -1);
	// a scaled size at the firmware's rate is kept in both lists (sizes come from the base and CTA blocks too)
	for (int i = 0; i < ns; i++)
		if (ms[i].w != kW) {
			MapResult k = mapMode(mf, nf, ms[i].w, ms[i].h, ms[i].vt, modePclkHz(ms[i], fw), fw);
			CHECK(k.exact, "scaled %ux%u at %u mHz in the awake list too", ms[i].w, ms[i].h, ms[i].milliHz);
		}
	printf("awake EDID: %d driver modes, standby EDID: %d\n", nf, ns);
}

// The monitor was off at start: no AUX, no EDID, the fixed table (fallbackDriverModes). At the late detection the first
// EDID is a change (nothing in use), and the running firmware timing maps exactly onto the EDID's list.
static void testLateAux()
{
	EQ(auxIndexForDdiSelect(5), 3);   // DDI select 5 = TC2 -> kAuxCtl[3] = USBC2 (the G5's port)
	EQ(auxIndexForDdiSelect(1), 0); EQ(auxIndexForDdiSelect(2), 1); EQ(auxIndexForDdiSelect(4), 2); EQ(auxIndexForDdiSelect(7), 5);
	EQ(auxIndexForDdiSelect(0), -1); EQ(auxIndexForDdiSelect(3), -1); EQ(auxIndexForDdiSelect(8), -1);
	EQ(hpdPinForDdiSelect(5), 1u << 25);   // the panel pin 0x02000000 of the B580 log
	EQ(hpdPinForDdiSelect(1), 1u << 16); EQ(hpdPinForDdiSelect(2), 1u << 17); EQ(hpdPinForDdiSelect(3), 0);
	static uint8_t e[512];
	const uint32_t len = makeEdid(e);
	EQ(verdict(true, true, edidSame(e, len, e, len), edidSame(e, len, e, 0)), kChanged);   // nothing in use before
	static intelxeedid::Result rf;
	static intelxeedid::DriverMode fixed[intelxeedid::kMaxDriverModes], mf[intelxeedid::kMaxDriverModes];
	intelxeedid::Panel pn = {};
	pn.width = kW; pn.height = kH; pn.htotal = kHT; pn.vtotal = kVT; pn.pclkHz = (uint64_t)kClk165 * 10000;
	pn.hsyncStart = kW + kHso; pn.hsyncEnd = kW + kHso + kHsw; pn.vsyncStart = kH + kVso; pn.vsyncEnd = kH + kVso + kVsw;
	pn.scaling = true; pn.rates = true; pn.maxVtotal = 8192;
	const int nfix = intelxeedid::fallbackDriverModes(pn, fixed, intelxeedid::kMaxDriverModes);
	EQ(nfix, 25);   // the "fixed table: 25 modes" of the B580 log
	int cur = -1;
	for (int i = 0; i < nfix; i++) if (fixed[i].why == intelxeedid::kWhyFirmware && fixed[i].w == kW && fixed[i].h == kH) { cur = i; break; }
	CHECK(cur >= 0, "the fixed table has the firmware's timing");
	const int nf = buildModes(e, len, &rf, mf);
	const uint64_t fw = (uint64_t)kClk165 * 10000;
	if (cur >= 0) {
		const MapResult m = mapMode(mf, nf, fixed[cur].w, fixed[cur].h, fixed[cur].vt, modePclkHz(fixed[cur], fw), fw);
		CHECK(m.exact && mf[m.index].why == intelxeedid::kWhyFirmware, "fixed-table firmware mode -> the EDID list's (%d %d)", m.index, (int)m.exact);
	}
	CHECK(find180(mf, nf) >= 0, "the 180 Hz entry after the late EDID");
}

int main()
{
	testLateAux();
	testStrip();
	testVerdict();
	testModes();
	printf("%d checks, %d failures\n", checks, fails);
	return fails ? 1 : 0;
}
