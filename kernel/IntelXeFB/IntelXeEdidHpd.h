// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Yusuf İhsan Kılınç
// IntelXeEdidHpd: the pure parts of IntelXeFB's EDID re-detection on a DisplayPort hotplug (edidhpd), header only, no
// allocation, no kernel or libc calls, so the same code builds into IntelXeFB.kext and the host test
// (tests/edidhpd_test.cpp).
//
// What Linux does (7.4 sources): a long HPD pulse on a DP port goes to the full detection (intel_dp.c intel_dp_hpd_pulse
// returns IRQ_NONE for it; intel_hotplug.c i915_digport_work_func queues i915_hotplug_work_func), which runs
// intel_ddi.c intel_ddi_hotplug -> intel_hotplug.c intel_encoder_hotplug -> drm_helper_probe_detect -> intel_dp.c
// intel_dp_detect: the DPCD caps again (intel_dp_detect_dpcd), the link state (intel_dp_check_link_state, retrain if
// channel EQ is lost) and the EDID again (intel_dp_set_edid -> drm_edid_connector_update, whose
// _drm_edid_connector_property_update bumps the connector's epoch counter when the EDID bytes differ, drm_edid_eq).
// A changed epoch counter is INTEL_HOTPLUG_CHANGED and userspace gets the hotplug uevent
// (drm_kms_helper_connector_hotplug_event), which re-reads the mode list. An unchanged one on a Type-C port is retried
// up to 5 times, 1 s apart (intel_ddi_hotplug: hotplug_retries < 5 for TC, 1 otherwise; HPD_RETRY_DELAY 1000 ms), each
// retry a full detection again.
#ifndef INTELXEEDIDHPD_H
#define INTELXEEDIDHPD_H

#include <stdint.h>
#include "IntelXeEdid.h"

namespace intelxehpd {

// drm_edid_eq: the same length and the same bytes
inline bool edidSame(const uint8_t *a, uint32_t al, const uint8_t *b, uint32_t bl)
{
	if (al != bl) return false;
	for (uint32_t i = 0; i < al; i++) if (a[i] != b[i]) return false;
	return true;
}

// Every block the base block announces was read (readEdidInto truncates at the first unreadable block and fixes the
// count; a re-detection must not take such a read for a new EDID).
inline bool edidComplete(uint32_t announcedBlocks, uint32_t len) { return len >= 128 && len == 128u * announcedBlocks; }

inline void blockSum(uint8_t *blk)
{
	uint8_t s = 0;
	for (int i = 0; i < 127; i++) s = (uint8_t)(s + blk[i]);
	blk[127] = (uint8_t)(0x100 - s);
}

// Test knob (debug.intelxefb_edid_test_drop_displayid): the EDID without its DisplayID extension blocks (tag 0x70), as
// the Odyssey G5 serves it from its standby (no DisplayID: no 180 Hz timing). The base block's extension count and
// checksum follow. Returns the new length (0 if out is too small or the EDID has no base block).
inline uint32_t edidStripDisplayId(const uint8_t *in, uint32_t len, uint8_t *out, uint32_t outMax)
{
	if (len < 128) return 0;
	uint32_t need = 0;
	for (uint32_t b = 0; b * 128 + 128 <= len; b++) if (!b || in[b * 128] != 0x70) need += 128;
	if (need > outMax) return 0;   // out untouched
	uint32_t n = 0;
	for (uint32_t b = 0; b * 128 + 128 <= len; b++) {
		if (b && in[b * 128] == 0x70) continue;
		for (uint32_t i = 0; i < 128; i++) out[n + i] = in[b * 128 + i];
		n += 128;
	}
	out[126] = (uint8_t)(n / 128 - 1);
	blockSum(out);
	return n;
}

inline bool hasDisplayIdBlock(const uint8_t *e, uint32_t len)
{
	for (uint32_t b = 1; b * 128 + 128 <= len; b++) if (e[b * 128] == 0x70) return true;
	return false;
}

// The two reads after the settle time and the EDID in use: act only on two complete, identical reads that differ from
// it. A sink still waking may answer with fewer blocks or different bytes; then the old mode list stays.
enum Verdict { kReadFailed = 0, kUnstable, kSame, kChanged };
inline Verdict verdict(bool read1, bool read2, bool same12, bool sameAsCurrent)
{
	if (!read1 || !read2) return kReadFailed;
	if (!same12) return kUnstable;
	return sameAsCurrent ? kSame : kChanged;
}
inline const char *verdictName(int v)
{
	switch (v) {
	case kReadFailed: return "read failed";
	case kUnstable:   return "two reads differ (sink not settled)";
	case kSame:       return "unchanged";
	case kChanged:    return "changed";
	default:          return "?";
	}
}

// The AUX channel of the DDI that feeds the pipe, from TRANS_DDI_FUNC_CTL's DDI select (bits 30:27, 1 + enum port):
// an index into IntelXeFB's kAuxCtl (A, B, USBC1-4), -1 for a port BMG has not. Select 5 (TC2) is USBC2, index 3.
inline int auxIndexForDdiSelect(uint32_t sel)
{
	return sel == 1 ? 0 : sel == 2 ? 1 : (sel >= 4 && sel <= 7) ? (int)sel - 2 : -1;
}
// The panel's HPD pin for the same select (encoder->hpd_pin, hpd_mtp): DDI A/B -> SDE 16/17, TC1-4 -> SDE 24-27
inline uint32_t hpdPinForDdiSelect(uint32_t sel)
{
	return sel == 1 ? 1u << 16 : sel == 2 ? 1u << 17 : (sel >= 4 && sel <= 7) ? 1u << (24 + sel - 4) : 0;
}

// Detection retries after a long pulse: intel_ddi_hotplug retries an unchanged detection up to 5 times on a Type-C port
// (the B580's DP outputs are TC ports in DP mode: SDE pins 27:24), once on a combo port (DDI A/B, pins 17:16).
inline int retriesFor(uint32_t hpdPin) { return (hpdPin & (0xFu << 24)) ? 5 : (hpdPin ? 1 : 0); }

// The running mode in a rebuilt mode list. A driver mode is (size, vertical total, pixel clock: pclkKhz, or the
// firmware's clock when 0). Exact: the same entry exists (its new index). Else the firmware's timing at the same size,
// which the caller programs (M/N and vertical total back to the firmware's, no plane change): needsProgram. Else -1:
// the caller keeps the running timing as an extra entry.
struct MapResult { int index; bool exact; };
inline uint64_t modePclkHz(const intelxeedid::DriverMode &d, uint64_t fwPclkHz)
{
	return d.pclkKhz ? (uint64_t)d.pclkKhz * 1000 : fwPclkHz;
}
inline MapResult mapMode(const intelxeedid::DriverMode *m, int n, uint32_t w, uint32_t h, uint32_t vt, uint64_t pclkHz,
                         uint64_t fwPclkHz)
{
	for (int i = 0; i < n; i++)
		if (m[i].w == w && m[i].h == h && m[i].vt == vt && modePclkHz(m[i], fwPclkHz) == pclkHz) return { i, true };
	for (int i = 0; i < n; i++)
		if (m[i].w == w && m[i].h == h && m[i].why == intelxeedid::kWhyFirmware) return { i, false };
	return { -1, false };
}

}  // namespace intelxehpd

#endif
