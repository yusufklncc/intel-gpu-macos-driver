// SPDX-License-Identifier: MIT
// catpatch: the GPGPU preemption level of render contexts (debug.intelxe.gpgpu_preempt, default 0 = unchanged), and the
// reading of that level back from a saved context image for the CAT-fault diagnostics (debug.intelxe.ctxpreempt, the
// CAT dump). The pure parts, so that tests/preempt_test.cpp builds them on the host; the knob, the ring commands and the
// image reads are in xe_core.cpp (jobPre, xeCtxPreemptString, engineDumpBody).
//
// Linux (v7.4-rc1 drivers/gpu/drm/xe, read 29 Nov 2026):
//  - regs/xe_engine_regs.h:212-217: CS_CHICKEN1(base) = base + 0x580, masked; PREEMPT_GPGPU_LEVEL(hi, lo) =
//    hi << 2 | lo << 1: MID_THREAD (0, 0), THREAD_GROUP (0, 1), COMMAND (1, 0), the mask (1, 1).
//  - regs/xe_lrc_layout.h:40: CTX_CS_CHICKEN1 = 0x12e + 1, the value dword of CS_CHICKEN1 in a saved render context
//    image (its LRI offset dword at 0x12e).
//  - xe_gt_types.h:44-53 and xe_gt_debugfs.c:518-575: the per-GT debugfs knob gpgpu_preemption_level, "default",
//    "mid-thread", "thread-group", "command"; mid-thread refused when the WMTP fuse is set (has_wmtp_disabled, from
//    XEHP_FUSE4 0x9114 bit 20 CFEG_WMTP_DISABLE, xe_gt.c); it applies to LRCs created afterwards.
//  - xe_lrc.c:1509-1537 xe_lrc_set_gpgpu_preemption_level and xe_lrc.c:1658-1659: for graphics 20+ render LRCs, the
//    level goes into the new LRC's CTX_CS_CHICKEN1 (copied from the default LRC), nothing for "default".
//  - xe_wa.c:345-351 FtrPerCtxtPreemptionGranularityControl (render, graphics 20+ since 6a8789e948c1, Aug 2026):
//    FF_SLICE_CS_CHICKEN1 FFSC_PERCTX_PREEMPT_CTRL, so the context's CS_CHICKEN1 decides; IntelXe sets it too
//    (IntelXe::engineExtras).
//  - xe_hw_engine.c:326-338, 361-368 DISABLE_WMTP_ON_UNSUPPORTED_HW: thread-group level on render and compute when the
//    fuse is set; since waaudit (catnight) IntelXe writes it in the ring prologue of a new render/compute queue
//    (xe_waaudit.h xeWmtpLrc, debug.intelxe.wa_skip bit 1 leaves it out); a non-zero gpgpu_preempt overrides it per batch.
// IntelXe's context images start empty with ENGINE_CTX_RESTORE_INHIBIT (xe_core.cpp queueCreate; Linux copies the
// recorded default LRC, xe_lrc.c:1557-1563), so there is no CS_CHICKEN1 dword to write before the context's first save.
// The level is therefore set by an MI_LOAD_REGISTER_IMM in the ring (privileged) before every render batch while the knob
// is non-zero, after the invalidating PIPE_CONTROL (command streamer stalled), not once per LRC: it applies to the
// contexts that exist when the knob is written as well as to new ones, it wins over a UMD's own write in an earlier
// batch (Mesa ANV writes thread-group in its first batch: genX_init_state.c init_common_queue_state), and it can be
// switched between levels at run time for an A/B. 0 writes nothing: a context keeps the level it last had.
#pragma once
#include <stdint.h>
#include "xe_waaudit.h"   // kXeCtxContextControl

static constexpr uint32_t kXeCsChicken1Rcs = 0x2000 + 0x580;   // CS_CHICKEN1(RENDER_RING_BASE)
static constexpr uint32_t kXePreemptMask = 3u << 1;             // PREEMPT_GPGPU_LEVEL_MASK
static constexpr uint32_t kXeCtxCsChicken1 = 0x12e + 1;         // CTX_CS_CHICKEN1 (dword index in the register page)
// CTX_CONTEXT_CONTROL: kXeCtxContextControl in xe_waaudit.h (catnight: one definition for both)
static constexpr uint32_t kXeFuse4 = 0x9114, kXeCfegWmtpDisable = 1u << 20;   // XEHP_FUSE4, CFEG_WMTP_DISABLE

// The knob: 0 default (nothing written), 1 mid-thread, 2 thread-group, 3 command (enum xe_gpgpu_preempt_level).
enum : int { kXeGpgpuDefault = 0, kXeGpgpuMidThread = 1, kXeGpgpuThreadGroup = 2, kXeGpgpuCommand = 3 };

// The level field (bits 2:1) for knob value v; ~0u for 0 and invalid values.
static inline uint32_t xeGpgpuLevelBits(int v) {
	switch (v) {
		case kXeGpgpuMidThread: return 0;            // PREEMPT_GPGPU_LEVEL(0, 0)
		case kXeGpgpuThreadGroup: return 1u << 1;    // PREEMPT_GPGPU_LEVEL(0, 1)
		case kXeGpgpuCommand: return 1u << 2;        // PREEMPT_GPGPU_LEVEL(1, 0)
		default: return ~0u;
	}
}

// Whether the knob may take v (xe_gt_debugfs.c gpgpu_preemption_level_write: an unknown name is refused, mid-thread
// too when the fuse disables WMTP).
static inline bool xeGpgpuKnobOk(int v, bool wmtpFused) {
	if (v < kXeGpgpuDefault || v > kXeGpgpuCommand) return false;
	return !(v == kXeGpgpuMidThread && wmtpFused);
}

// The masked write of the level (REG_MASKED_FIELD(PREEMPT_GPGPU_LEVEL_MASK, bits): mask in 31:16, value in 15:0).
static inline uint32_t xeGpgpuMaskedValue(uint32_t bits) { return kXePreemptMask << 16 | (bits & kXePreemptMask); }

// MI_LOAD_REGISTER_IMM of CS_CHICKEN1 on the render engine with knob value v at dw[n]: 3 dwords, none for 0.
static inline uint32_t xeGpgpuLri(uint32_t *dw, uint32_t n, int v) {
	const uint32_t bits = xeGpgpuLevelBits(v);
	if (bits == ~0u) return n;
	dw[n++] = 0x22u << 23 | (2 * 1 + 1 - 2);   // MI_LOAD_REGISTER_IMM | MI_LRI_NUM_REGS(1)
	dw[n++] = kXeCsChicken1Rcs;
	dw[n++] = xeGpgpuMaskedValue(bits);
	return n;
}

// A saved render context image's CS_CHICKEN1 (regs: the register page, at least kXeCtxCsChicken1 + 1 dwords): the
// level as a knob value 1-3, 0 when the slot does not hold CS_CHICKEN1 (an image never saved: the empty LRC has no LRI
// there; or another layout), 4 for the reserved encoding (both bits).
static inline int xeCtxGpgpuLevel(const uint32_t *regs) {
	if ((regs[kXeCtxCsChicken1 - 1] & 0x3ffffu) != kXeCsChicken1Rcs) return 0;
	switch (regs[kXeCtxCsChicken1] & kXePreemptMask) {
		case 0: return kXeGpgpuMidThread;
		case 1u << 1: return kXeGpgpuThreadGroup;
		case 1u << 2: return kXeGpgpuCommand;
		default: return 4;
	}
}

static inline const char *xeGpgpuName(int v) {
	switch (v) {
		case kXeGpgpuDefault: return "default";
		case kXeGpgpuMidThread: return "mid-thread";
		case kXeGpgpuThreadGroup: return "thread-group";
		case kXeGpgpuCommand: return "command";
		default: return "reserved";
	}
}
