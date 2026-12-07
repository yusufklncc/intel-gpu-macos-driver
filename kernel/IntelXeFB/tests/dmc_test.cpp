// SPDX-License-Identifier: MIT
// Host unit tests for kernel/IntelXeFB/IntelXeDmc.h:
//   - Synthetic DMC package validation (good + corrupted CSS, pkg, v3 hdr, out-of-range MMIO/payload)
//   - Real firmware/xe2lpd_dmc.bin parse & load plan verification (when path passed as argv[1])
//   - Xe2_LPD unused power well shutdown order (child before parent, PW_1/PW_A untouched)
//   - Xe2_LPD eDP PSR1 configuration calculator (2880x1800 @ 120Hz/60Hz OLED + edge cases)
#include "../IntelXeDmc.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace intelxedmc;

static int gChecks = 0, gFails = 0;

static void check(bool cond, const char *msg) {
	gChecks++;
	if (!cond) {
		fprintf(stderr, "FAIL: %s\n", msg);
		gFails++;
	}
}

static void put32(std::vector<uint8_t> &v, size_t off, uint32_t val) {
	v[off + 0] = (uint8_t)(val & 0xffu);
	v[off + 1] = (uint8_t)((val >> 8) & 0xffu);
	v[off + 2] = (uint8_t)((val >> 16) & 0xffu);
	v[off + 3] = (uint8_t)((val >> 24) & 0xffu);
}

static std::vector<uint8_t> makeSyntheticBlob(uint32_t mainWords, uint32_t mainStart, uint32_t mainMmioReg,
                                              uint32_t pipeAWords, uint32_t pipeAStart, uint32_t pipeAEvtReg) {
	const size_t pkgOff = 128;
	const size_t pkgBytes = 16 + 32 * 12; // 400
	const size_t mainHdrOff = pkgOff + pkgBytes;
	const size_t mainPayOff = mainHdrOff + 256;
	const size_t pipeAHdrOff = mainPayOff + mainWords * 4;
	const size_t pipeAPayOff = pipeAHdrOff + 256;
	const size_t total = pipeAPayOff + pipeAWords * 4;

	std::vector<uint8_t> b(total, 0);
	// CSS header
	put32(b, 0x00, 0x09u);
	put32(b, 0x04, 32u); // 128 bytes
	put32(b, 0x14, 0x20250908u);
	put32(b, 0x58, (2u << 16) | 29u);
	// Package header v2
	b[pkgOff + 0] = (uint8_t)(pkgBytes / 4);
	b[pkgOff + 1] = 2u;
	put32(b, pkgOff + 12, 2u);
	// Entry 0: main DMC (id=0, **), offset 0
	b[pkgOff + 16 + 1] = 0;
	b[pkgOff + 16 + 2] = '*';
	b[pkgOff + 16 + 3] = '*';
	put32(b, pkgOff + 16 + 4, 0u);
	// Entry 1: pipe A DMC (id=1, **)
	b[pkgOff + 16 + 12 + 1] = 1;
	b[pkgOff + 16 + 12 + 2] = '*';
	b[pkgOff + 16 + 12 + 3] = '*';
	put32(b, pkgOff + 16 + 12 + 4, (uint32_t)((pipeAHdrOff - mainHdrOff) / 4));

	// Main DMC v3 header
	put32(b, mainHdrOff + 0, 0x40403E3Eu);
	b[mainHdrOff + 4] = 64u; // 256 / 4
	b[mainHdrOff + 5] = 3u;
	put32(b, mainHdrOff + 12, mainWords);
	put32(b, mainHdrOff + 20, mainStart);
	put32(b, mainHdrOff + 92, 2u);
	put32(b, mainHdrOff + 96, mainMmioReg);
	put32(b, mainHdrOff + 100, 0x8F034u); // Main EVT_CTL_0 (should stay enabled!)
	put32(b, mainHdrOff + 96 + 80, 0x00086FC0u);
	put32(b, mainHdrOff + 100 + 80, 0xC003B400u);
	for (uint32_t i = 0; i < mainWords; i++) put32(b, mainPayOff + 4 * i, 0xA0000000u + i);

	// Pipe A DMC v3 header
	put32(b, pipeAHdrOff + 0, 0x40403E3Eu);
	b[pipeAHdrOff + 4] = 64u;
	b[pipeAHdrOff + 5] = 3u;
	put32(b, pipeAHdrOff + 12, pipeAWords);
	put32(b, pipeAHdrOff + 20, pipeAStart);
	put32(b, pipeAHdrOff + 92, 2u);
	put32(b, pipeAHdrOff + 96, 0x5F074u);
	put32(b, pipeAHdrOff + 100, pipeAEvtReg); // Pipe A EVT_CTL (must be disabled by mmioWriteVal!)
	put32(b, pipeAHdrOff + 96 + 80, 0x00097FC0u);
	put32(b, pipeAHdrOff + 100 + 80, 0xC0033100u);
	for (uint32_t i = 0; i < pipeAWords; i++) put32(b, pipeAPayOff + 4 * i, 0xB0000000u + i);

	return b;
}

static void testSyntheticDmc() {
	auto blob = makeSyntheticBlob(16, 0x80000u, 0x8F074u, 8, 0x90000u, 0x5F040u);
	Firmware fw{};
	check(parse(blob.data(), (uint32_t)blob.size(), '*', '*', &fw) == kOk, "synthetic valid parse");
	check((fw.version >> 16) == 2u && (fw.version & 0xffffu) == 29u, "synthetic version 2.29");
	check(fw.part[0].present && fw.part[0].words == 16 && fw.part[0].startMmio == 0x80000u, "main part decoded");
	check(fw.part[1].present && fw.part[1].words == 8 && fw.part[1].startMmio == 0x90000u, "pipe A part decoded");
	check(!fw.part[2].present && !fw.part[3].present, "unused parts absent");

	// Check load plan: 2 parts * 16 event disables (32) + 24 payload words + 4 MMIO writes = 60 writes
	std::vector<std::pair<uint32_t, uint32_t>> writes;
	const uint32_t n = emitLoadWrites(fw, [&](uint32_t reg, uint32_t val) { writes.push_back({reg, val}); });
	check(n == 60u && writes.size() == 60u, "load plan write count = 60");
	check(writes[0].first == 0x8F034u && writes[0].second == kDmcEvtDisabled, "first write disables Main EVT_CTL_0");
	check(writes[1].first == 0x8F004u && writes[1].second == 0u, "second write zeroes Main EVT_HTP_0");
	check(writes[32].first == 0x80000u && writes[32].second == 0xA0000000u, "payload upload starts at 0x80000");
	// Last 4 writes are MMIO init list: Main 0x8F034 stays 0xC003B400, Pipe A 0x5F040 becomes kDmcEvtDisabled!
	check(writes[56].first == 0x8F074u && writes[56].second == 0x00086FC0u, "Main SSP written");
	check(writes[57].first == 0x8F034u && writes[57].second == 0xC003B400u, "Main EVT_CTL_0 kept enabled for DC5/DC6");
	check(writes[58].first == 0x5F074u && writes[58].second == 0x00097FC0u, "Pipe A SSP written");
	check(writes[59].first == 0x5F040u && writes[59].second == kDmcEvtDisabled, "Pipe A EVT_CTL forced disabled");

	// Negative tests
	check(parse(blob.data(), 64, '*', '*', &fw) == kErrShort, "reject truncated file");
	{ auto bad = blob; put32(bad, 0x00, 0x10u); check(parse(bad.data(), (uint32_t)bad.size(), '*', '*', &fw) == kErrCss, "reject bad CSS module_type"); }
	{ auto bad = blob; bad[129] = 1u; check(parse(bad.data(), (uint32_t)bad.size(), '*', '*', &fw) == kErrPkg, "reject pkg ver != 2"); }
	{ auto bad = makeSyntheticBlob(16, 0x80000u, 0x70000u, 8, 0x90000u, 0x5F040u); check(parse(bad.data(), (uint32_t)bad.size(), '*', '*', &fw) == kErrRange, "reject out-of-range Main MMIO"); }
	{ auto bad = makeSyntheticBlob(16, 0x80000u, 0x8F074u, 8, 0x90000u, 0x8F040u); check(parse(bad.data(), (uint32_t)bad.size(), '*', '*', &fw) == kErrRange, "reject out-of-range Pipe MMIO"); }
	{ auto bad = makeSyntheticBlob(16, 0x40000u, 0x8F074u, 8, 0x90000u, 0x5F040u); check(parse(bad.data(), (uint32_t)bad.size(), '*', '*', &fw) == kErrRange, "reject out-of-range startMmio"); }
	{ auto bad = blob; put32(bad, 128 + 400 + 12, kMaxWordsDisplay20 + 1u); check(parse(bad.data(), (uint32_t)bad.size(), '*', '*', &fw) == kErrSize, "reject oversized payload"); }
}

static void testPowerWells() {
	// Strict child-before-parent: PW_D(8) -> PW_C(7) -> PW_B(6) -> PW_2(1)
	check(kUnusedPwOrder[0] == kPwIdxPwD && kUnusedPwOrder[1] == kPwIdxPwC &&
	      kUnusedPwOrder[2] == kPwIdxPwB && kUnusedPwOrder[3] == kPwIdxPw2, "unused PW child-before-parent order");
	uint32_t ctl2 = 0x0000fc0fu; // real BIOS boot state on H3C MegaBook 14
	for (uint32_t idx : kUnusedPwOrder) {
		ctl2 &= ~(pwReqBit(idx) | pwStateBit(idx));
	}
	// Only PW_1 (bits 1:0 = 0x3) and PW_A (bits 11:10 = 0xc00) remain!
	check(ctl2 == (pwReqBit(kPwIdxPw1) | pwStateBit(kPwIdxPw1) | pwReqBit(kPwIdxPwA) | pwStateBit(kPwIdxPwA)),
	      "clearing unused wells leaves only PW_1 + PW_A");
	check((ctl2 & (pwReqBit(kPwIdxPw2) | pwStateBit(kPwIdxPw2))) == 0u, "PW_2 cleared (unblocks DC5/DC6)");
}

static void testPsr1() {
	// Real H3C MegaBook 14 EDO 2880x1800@120Hz OLED: DPCD 0002=0xC4 (TPS3), 0070=0x01, 0071=0x00 (330 us)
	// vdisplay=1800, vtotal=1920, htotal=3254, pclk=749720 kHz
	{
		auto c1 = computePsr1Config(0xC4, 0x01, 0x00, 1800, 1920, 3254, 749720, 1, false);
		check(c1.valid && c1.linkStandby, "PSR1 mode 1 (link-standby) valid on 2880x1800@120Hz");
		check(c1.setupTimeUs == 330u && c1.entrySetupFrames == 0u, "setup 330us fits in 119-line vblank -> 0 setup frames");
		check(c1.dpcdEnPre == (kDpPsrCrcVerification | kDpPsrMainLinkActive), "mode 1 DPCD pre");
		check(c1.dpcdEnCfg == (kDpPsrEnable | kDpPsrCrcVerification | kDpPsrMainLinkActive), "mode 1 DPCD enable");
		check((c1.psrCtl & kPsrEnable) && (c1.psrCtl & kPsrLinkStandby) && (c1.psrCtl & kPsrTp1Tp3), "mode 1 CTL bits");
		check(c1.psrDebug == 0x0E000000u, "PSR_DEBUG leaves DISP_REG_WRITE unmasked");
	}
	{
		auto c2 = computePsr1Config(0xC4, 0x01, 0x00, 1800, 1920, 3254, 749720, 2, false);
		check(c2.valid && !c2.linkStandby, "PSR1 mode 2 (link-off) valid on 2880x1800@120Hz");
		check((c2.dpcdEnCfg & kDpPsrMainLinkActive) == 0u, "mode 2 DPCD link-off");
		check((c2.psrCtl & kPsrLinkStandby) == 0u, "mode 2 CTL link-off");
	}
	// Tight vblank case -> Display 20.00 sets entrySetupFrames = 1 + DP_PSR_FRAME_CAPTURE
	{
		auto ct = computePsr1Config(0x84, 0x01, 0x00, 1800, 1840, 3254, 749720, 2, true);
		check(ct.valid && ct.entrySetupFrames == 1u, "tight vblank sets entrySetupFrames=1");
		check((ct.dpcdEnCfg & kDpPsrFrameCapture) != 0u, "tight vblank sets DP_PSR_FRAME_CAPTURE");
		check(((ct.psrCtl >> kPsrEntrySetupShift) & 3u) == 1u, "tight vblank sets LNL_EDP_PSR_ENTRY_SETUP_FRAMES(1)");
		check((ct.psrCtl & kPsrTp1Tp3) == 0u, "no TPS3 when DPCD 0002 bit 6 = 0");
	}
	// Unsupported panel or bad mode -> invalid
	check(!computePsr1Config(0xC4, 0x00, 0x00, 1800, 1920, 3254, 749720, 1).valid, "reject panel without PSR");
	check(!computePsr1Config(0xC4, 0x01, 0x0E, 1800, 1920, 3254, 749720, 1).valid, "reject reserved setup time code 7");
	check(!computePsr1Config(0xC4, 0x01, 0x00, 1800, 1920, 3254, 749720, 0).valid, "reject mode 0");
	check(strcmp(psrStatusName(0x40000000u), "SRDENT") == 0, "status decode SRDENT");
	check(strcmp(psrStatusName(0x00000000u), "IDLE") == 0, "status decode IDLE");
}

static void testRealBlob(const char *path) {
	FILE *f = fopen(path, "rb");
	check(f != nullptr, "open real xe2lpd_dmc.bin");
	if (!f) return;
	fseek(f, 0, SEEK_END);
	const long sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	std::vector<uint8_t> buf((size_t)sz);
	check(fread(buf.data(), 1, buf.size(), f) == buf.size(), "read real xe2lpd_dmc.bin");
	fclose(f);

	Firmware fw{};
	const int err = parse(buf.data(), (uint32_t)buf.size(), '*', '*', &fw);
	check(err == kOk, "parse real xe2lpd_dmc.bin == kOk");
	check((fw.version >> 16) == 2u && (fw.version & 0xffffu) >= 20u, "real DMC version >= 2.20");
	check(fw.part[0].present && fw.part[1].present && fw.part[2].present && fw.part[3].present, "real DMC has Main + Pipe A/B/C");

	uint32_t mainEvtEnabled = 0, pipeEvtEnabled = 0;
	const uint32_t totalWrites = emitLoadWrites(fw, [&](uint32_t reg, uint32_t val) {
		if (isDmcEvtCtlReg(0, reg) && (val & (1u << 31))) mainEvtEnabled++;
		for (uint32_t id = 1; id < kMaxDmcIds; id++) {
			if (isDmcEvtCtlReg(id, reg) && (val & (1u << 31))) pipeEvtEnabled++;
		}
	});
	check(totalWrites > 10000u, "real DMC emits full payload + init writes");
	check(mainEvtEnabled >= 1u, "real Main DMC keeps DC5/DC6 event handler enabled");
	check(pipeEvtEnabled == 0u, "real Pipe A/B/C DMCs keep all event handlers disabled");
	printf("dmc_test: real %s v%u.%u -> %u total MMIO writes (main events=%u, pipe events=%u)\n",
	       path, fw.version >> 16, fw.version & 0xffffu, totalWrites, mainEvtEnabled, pipeEvtEnabled);
}

static void testDc9AndXe2LpdHelpers() {
	// DC9 & disable-all-events sequence
	check(kDcStateEnDc9 == 0x8u, "DC_STATE_EN_DC9 is bit 3");
	uint32_t evtCtlWrites = 0, evtHtpWrites = 0;
	const uint32_t nDis = emitDisableEvents([&](uint32_t reg, uint32_t val) {
		if (val == kDmcEvtDisabled) evtCtlWrites++;
		else if (val == 0u) evtHtpWrites++;
		(void)reg;
	});
	check(nDis == kMaxDmcIds * kDmcEvtCount * 2u, "emitDisableEvents covers all 5 DMCs x 8 handlers");
	check(evtCtlWrites == kMaxDmcIds * kDmcEvtCount, "all 40 EVT_CTL written with kDmcEvtDisabled");
	check(evtHtpWrites == kMaxDmcIds * kDmcEvtCount, "all 40 EVT_HTP zeroed");

	// Xe2_LPD PICA port index remap (matches live H3C MegaBook 14 dump!)
	check(xe2lpdPortIdx(0) == 7, "PORT_A -> PICA idx 7");
	check(xe2lpdPortIdx(1) == 8, "PORT_B -> PICA idx 8");
	check(xe2lpdPortIdx(3) == 3, "PORT_TC1 -> PICA idx 3");
	check(xe2lpdPortIdx(6) == 6, "PORT_TC4 -> PICA idx 6");
	check(xe2lpdPortBufCtl1(0) == 0x16FA00u, "PORT_BUF_CTL1_A_LNL == 0x16FA00");
	check(xe2lpdPortClockCtl(0) == 0x16FA60u, "PORT_CLOCK_CTL_A_LNL == 0x16FA60");
	check(xe2lpdAuxCtl(0) == 0x16FA10u, "AUX_A_LNL == 0x16FA10");
	check(xe2lpdPortBufCtl1(1) == 0x16FC00u, "PORT_BUF_CTL1_B_LNL == 0x16FC00");
	check(xe2lpdPortBufCtl1(3) == 0x16F200u, "PORT_BUF_CTL1_TC1 == 0x16F200");

	// Pipe A..C DSC base offsets (matches live Pipe A 0x78000/0x78070/0x78170 dump!)
	check(dscPipeBase(0) == 0x78000u, "Pipe A DSC base == 0x78000");
	check(dscPipeBase(1) == 0x78200u, "Pipe B DSC base == 0x78200");
	check(dscPipeBase(2) == 0x78400u, "Pipe C DSC base == 0x78400");

	// eDP 1.4+ DPCD 0x0010 link rate decoding (live panel: 0x78, 0x69 -> 540000 kHz HBR2)
	check(edpRateKhzFromDpcd(0x78u, 0x69u) == 540000u, "eDP DPCD 78 69 -> 540000 kHz HBR2");
	check(edpRateKhzFromDpcd(0xBCu, 0x34u) == 270000u, "eDP DPCD bc 34 -> 270000 kHz HBR1");
	check(edpRateKhzFromDpcd(0xA4u, 0x1Fu) == 162000u, "eDP DPCD a4 1f -> 162000 kHz RBR");

	// CDCLK bypass ctl on Xe2_LPD (live CDCLK_CTL = 0x02380000 -> 0x00380000)
	check(cdclkBypassCtl(0x02380000u) == 0x00380000u, "CDCLK_CTL bypass clears bit 25 and keeps pipe=none");
}

int main(int argc, char **argv) {
	testSyntheticDmc();
	testPowerWells();
	testPsr1();
	testDc9AndXe2LpdHelpers();
	if (argc > 1) testRealBlob(argv[1]);
	printf("dmc_test: %d checks, %d failed\n", gChecks, gFails);
	return gFails ? 1 : 0;
}
