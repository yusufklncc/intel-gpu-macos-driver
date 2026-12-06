// SPDX-License-Identifier: MIT
// preempt_test: offline check of catpatch's GPGPU preemption level (xe_preempt.h) against Linux xe (v7.4-rc1) and Mesa's
// genxml, no GPU needed.
//   1. the registers and the image slot: CS_CHICKEN1(RENDER_RING_BASE), PREEMPT_GPGPU_LEVEL(hi, lo) and its mask,
//      CTX_CS_CHICKEN1, XEHP_FUSE4 CFEG_WMTP_DISABLE, as Linux defines them (transcribed below with file:line)
//   2. the knob: Linux's four names (xe_gt_types.h enum xe_gpgpu_preempt_level) map to the same level bits as
//      xe_lrc_set_gpgpu_preemption_level; out-of-range values and mid-thread with the WMTP fuse set are refused
//      (gpgpu_preemption_level_write)
//   3. the masked write equals REG_MASKED_FIELD(PREEMPT_GPGPU_LEVEL_MASK, bits) and Mesa ANV's own CS_CHICKEN1 write for
//      thread-group (genxml/xe2.xml: field bits 2:1, mask bits 18:17)
//   4. the LRI: MI_LOAD_REGISTER_IMM with one register (lrc.h's macros), CS_CHICKEN1, the value; nothing for 0
//   5. reading a saved image back: each level, the mask half ignored, the reserved encoding, a slot that does not name
//      CS_CHICKEN1 (an image never saved)
// c++ -std=c++17 -Wall -Wextra -I.. -o preempt_test preempt_test.cpp && ./preempt_test
#include <initializer_list>
#include <stdio.h>
#include <string.h>
#include "lrc.h"
#include "xe_preempt.h"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); \
	printf("\n"); } } while (0)

// Linux v7.4-rc1 drivers/gpu/drm/xe, transcribed:
#define RENDER_RING_BASE 0x02000                                  // regs/xe_engine_regs.h:18
#define CS_CHICKEN1(base) ((base) + 0x580)                        // regs/xe_engine_regs.h:212 (XE_REG_OPTION_MASKED)
#define PREEMPT_GPGPU_LEVEL(hi, lo) (((hi) << 2) | ((lo) << 1))   // regs/xe_engine_regs.h:213
#define PREEMPT_GPGPU_MID_THREAD_LEVEL PREEMPT_GPGPU_LEVEL(0, 0)  // :214
#define PREEMPT_GPGPU_THREAD_GROUP_LEVEL PREEMPT_GPGPU_LEVEL(0, 1)   // :215
#define PREEMPT_GPGPU_COMMAND_LEVEL PREEMPT_GPGPU_LEVEL(1, 0)     // :216
#define PREEMPT_GPGPU_LEVEL_MASK PREEMPT_GPGPU_LEVEL(1, 1)        // :217
#define CTX_CS_CHICKEN1 (0x12e + 1)                               // regs/xe_lrc_layout.h:40
#define XEHP_FUSE4 0x9114                                         // regs/xe_gt_regs.h:260
#define CFEG_WMTP_DISABLE (1u << 20)                              // regs/xe_gt_regs.h:261
// The masked-register convention (mask in the upper half), as include/drm/intel/reg_bits.h REG_MASKED_FIELD builds it.
#define REG_MASKED_FIELD(mask, value) ((uint32_t)(mask) << 16 | (uint32_t)(value))
enum xe_gpgpu_preempt_level { XE_GPGPU_PREEMPT_DEFAULT = 0, XE_GPGPU_PREEMPT_MID_THREAD, XE_GPGPU_PREEMPT_THREAD_GROUP,
	XE_GPGPU_PREEMPT_COMMAND };                                   // xe_gt_types.h:50-53

// xe_lrc_set_gpgpu_preemption_level (xe_lrc.c:1509-1537), on a context image's dword
static bool lxSetLevel(uint32_t *val, int level) {
	uint32_t level_bits;
	if (level == XE_GPGPU_PREEMPT_DEFAULT) return false;
	switch (level) {
		case XE_GPGPU_PREEMPT_MID_THREAD: level_bits = PREEMPT_GPGPU_MID_THREAD_LEVEL; break;
		case XE_GPGPU_PREEMPT_THREAD_GROUP: level_bits = PREEMPT_GPGPU_THREAD_GROUP_LEVEL; break;
		case XE_GPGPU_PREEMPT_COMMAND: level_bits = PREEMPT_GPGPU_COMMAND_LEVEL; break;
		default: return false;
	}
	*val &= ~PREEMPT_GPGPU_LEVEL_MASK;
	*val |= REG_MASKED_FIELD(PREEMPT_GPGPU_LEVEL_MASK, level_bits);
	return true;
}

int main() {
	// 1
	CHECK(kXeCsChicken1Rcs == CS_CHICKEN1(RENDER_RING_BASE), "CS_CHICKEN1 0x%x", kXeCsChicken1Rcs);
	CHECK(kXePreemptMask == PREEMPT_GPGPU_LEVEL_MASK, "mask 0x%x", kXePreemptMask);
	CHECK(kXeCtxCsChicken1 == CTX_CS_CHICKEN1, "slot 0x%x", kXeCtxCsChicken1);
	CHECK(kXeCtxContextControl == CTX_CONTEXT_CONTROL, "CONTEXT_CONTROL slot");
	CHECK(kXeFuse4 == XEHP_FUSE4 && kXeCfegWmtpDisable == CFEG_WMTP_DISABLE, "fuse");
	// 2
	const uint32_t lx[4] = {~0u, PREEMPT_GPGPU_MID_THREAD_LEVEL, PREEMPT_GPGPU_THREAD_GROUP_LEVEL, PREEMPT_GPGPU_COMMAND_LEVEL};
	for (int v = 0; v <= 3; v++) {
		CHECK(xeGpgpuLevelBits(v) == lx[v], "level bits of %d: 0x%x", v, xeGpgpuLevelBits(v));
		CHECK(xeGpgpuKnobOk(v, false), "knob %d refused", v);
		CHECK(xeGpgpuKnobOk(v, true) == (v != 1), "knob %d with the fuse", v);
	}
	for (int v : {-1, 4, 5, 100}) {
		CHECK(!xeGpgpuKnobOk(v, false) && xeGpgpuLevelBits(v) == ~0u, "knob %d accepted", v);
	}
	CHECK(!strcmp(xeGpgpuName(0), "default") && !strcmp(xeGpgpuName(1), "mid-thread") &&
		!strcmp(xeGpgpuName(2), "thread-group") && !strcmp(xeGpgpuName(3), "command"), "names (xe_gt_debugfs.c:518-523)");
	// 3: the value Linux puts in the image slot (from a slot holding the other levels or garbage) has the same low half
	// and the mask; what the LRI writes is exactly REG_MASKED_FIELD
	for (int v = 1; v <= 3; v++) {
		for (uint32_t before : {0u, 0x2u, 0x4u, 0x6u, 0x00060000u, 0x04000400u}) {
			uint32_t val = before;
			CHECK(lxSetLevel(&val, v), "linux refused %d", v);
			CHECK((val & 0xffffu & kXePreemptMask) == (xeGpgpuMaskedValue(xeGpgpuLevelBits(v)) & 0xffffu),
				"level %d from 0x%x: linux 0x%x", v, before, val);
			CHECK((val >> 16 & kXePreemptMask) == kXePreemptMask, "linux mask %d", v);
		}
		CHECK(xeGpgpuMaskedValue(xeGpgpuLevelBits(v)) == REG_MASKED_FIELD(PREEMPT_GPGPU_LEVEL_MASK, lx[v]), "masked %d", v);
	}
	uint32_t untouched = 0x1234;
	CHECK(!lxSetLevel(&untouched, 0) && untouched == 0x1234, "default writes nothing (linux)");
	// Mesa genxml/xe2.xml:2112-2120: "Media And GPGPU Pre-emption Control" bits 2:1 (Thread Group = 1), its mask 18:17
	const uint32_t anvTg = 1u << 1 | 0x3u << 17;
	CHECK(xeGpgpuMaskedValue(xeGpgpuLevelBits(2)) == anvTg, "thread-group 0x%x vs ANV 0x%x",
		xeGpgpuMaskedValue(xeGpgpuLevelBits(2)), anvTg);
	CHECK(xeGpgpuMaskedValue(xeGpgpuLevelBits(3)) == (2u << 1 | 0x3u << 17), "command vs genxml value 2");
	CHECK(xeGpgpuMaskedValue(xeGpgpuLevelBits(1)) == (0x3u << 17), "mid-thread vs genxml value 0");
	// 4
	uint32_t dw[8];
	memset(dw, 0xee, sizeof dw);
	CHECK(xeGpgpuLri(dw, 2, 0) == 2 && dw[2] == 0xeeeeeeeeu, "knob 0 emitted something");
	for (int v = 1; v <= 3; v++) {
		const uint32_t n = xeGpgpuLri(dw, 1, v);
		CHECK(n == 4, "LRI length %u", n);
		CHECK(dw[1] == (MI_LOAD_REGISTER_IMM | MI_LRI_NUM_REGS(1)), "LRI header 0x%x", dw[1]);
		CHECK(dw[2] == CS_CHICKEN1(RENDER_RING_BASE), "LRI register 0x%x", dw[2]);
		CHECK(dw[3] == REG_MASKED_FIELD(PREEMPT_GPGPU_LEVEL_MASK, lx[v]), "LRI value 0x%x", dw[3]);
	}
	CHECK(xeGpgpuLri(dw, 0, 7) == 0, "invalid knob emitted");
	// 5
	uint32_t regs[0x140];
	memset(regs, 0, sizeof regs);
	CHECK(xeCtxGpgpuLevel(regs) == 0, "empty image (no LRI offset in the slot)");
	regs[CTX_CS_CHICKEN1 - 1] = CS_CHICKEN1(RENDER_RING_BASE);
	for (int v = 1; v <= 3; v++) {
		regs[CTX_CS_CHICKEN1] = lx[v];
		CHECK(xeCtxGpgpuLevel(regs) == v, "decode %d", v);
		regs[CTX_CS_CHICKEN1] = REG_MASKED_FIELD(PREEMPT_GPGPU_LEVEL_MASK, lx[v]) | 1u << 10 | 1u << 26;   // another field
		CHECK(xeCtxGpgpuLevel(regs) == v, "decode %d with the mask half and another field", v);
	}
	regs[CTX_CS_CHICKEN1] = PREEMPT_GPGPU_LEVEL_MASK;
	CHECK(xeCtxGpgpuLevel(regs) == 4 && !strcmp(xeGpgpuName(4), "reserved"), "reserved encoding");
	regs[CTX_CS_CHICKEN1 - 1] = 0x2584;
	regs[CTX_CS_CHICKEN1] = 0;
	CHECK(xeCtxGpgpuLevel(regs) == 0, "slot naming another register");
	printf("%s: %d checks, %d failures\n", fails ? "FAIL" : "PASS", checks, fails);
	return fails ? 1 : 0;
}
