// SPDX-License-Identifier: MIT
// ggttwa: Wa_22019338487, the GGTT write-ordering workaround, as pure parts so that tests/ggttwa_test.cpp builds them on
// the host: which GT gets the dummy write and how often, and the counter.
//
// Linux (drivers/gpu/drm/xe, dl/linux-xe) xe_wa_oob.rules:31-33: 22019338487 applies to MEDIA_VERSION(2000) (LNL's
// media GT), GRAPHICS_VERSION(2001) (BMG-G21's primary GT, not as an SR-IOV VF) and MEDIA_VERSION(3000) at media steps
// A0..B0 (not as a VF); not graphics 20.02 (xe_pci.c:179, added with the BMG-G31 ids: xe_platform.cpp bmg). With it,
// xe_ggtt_init_early picks xelpg_pt_wa_ops (xe_ggtt.c:432-434), whose ggtt_set_pte is xe_ggtt_set_pte_and_flush
// (:247-251, :352-356): every CPU write of a GGTT entry is followed by ggtt_update_access_counter (:184-215), under
// ggtt->lock:
//     if ((++ggtt->access_count % max_gtt_writes) == 0) { xe_mmio_write32(&affected_gt->mmio, GMD_ID, 0x0); access_count = 0; }
// with the primary GT and 1100 writes when the primary GT has the WA (a discrete part), else the media GT and 63 (an
// integrated one). "GMD_ID is a RO register, a dummy write forces gunit to wait for completion of prior GTT writes
// before letting this through." GMD_ID is 0xd8c in the GT's MMIO space (regs/xe_gt_regs.h:38); the media GT's space
// starts at MEDIA_GT_GSI_OFFSET 0x380000.
//
// IntelXe keeps one counter for the one GGTT, as Linux keeps one per xe_ggtt: IntelXe's own entries (ggttMap,
// ggttMapVram, ggttClear) and IntelXeFB's (its scan-out slots, cursor, home surface, pipe B, the firmware surface at
// resume, through "intelxeGgttPteWriter") all count.
#pragma once
#include <stdint.h>

static constexpr uint32_t kXeGgttWaGmdId = 0xd8c;            // GMD_ID, regs/xe_gt_regs.h:38
static constexpr uint32_t kXeGgttWaMediaGt = 0x380000;       // MEDIA_GT_GSI_OFFSET
static constexpr uint32_t kXeGgttWaPrimaryEvery = 1100;      // xe_ggtt.c:192 (primary GT, discrete)
static constexpr uint32_t kXeGgttWaMediaEvery = 63;          // xe_ggtt.c:198 (media GT, integrated)

// every: dummy write after every `every` entry writes, 0 = the workaround does not apply. gtBase: the GT whose GMD_ID
// takes it (0 primary, kXeGgttWaMediaGt media).
struct XeGgttWaRule { uint32_t every, gtBase; };

// From the GMD_ID values read at bring-up (verx100 = ARCH * 100 + RELEASE; mediaRevid = REVID 5:0, steps 4 apart: A0 0,
// B0 4, xe_step_gmdid_get). The primary GT wins when both would apply (ggtt_update_access_counter checks it first).
static inline XeGgttWaRule xeGgttWaRule(uint32_t gfxVerx100, uint32_t mediaVerx100, uint32_t mediaRevid, bool mediaGt,
                                        bool sriovVf) {
	if (gfxVerx100 == 2001 && !sriovVf) return { kXeGgttWaPrimaryEvery, 0 };
	if (mediaGt && (mediaVerx100 == 2000 || (mediaVerx100 == 3000 && mediaRevid < 4 && !sriovVf)))
		return { kXeGgttWaMediaEvery, kXeGgttWaMediaGt };
	return { 0, 0 };
}

// The shared counter (the caller holds the lock that serializes the entry writes with it).
struct XeGgttWaCount {
	uint32_t count;      // ggtt->access_count
	uint64_t writes;     // every CPU entry write counted here (on or off)
	uint64_t dummies;    // dummy GMD_ID writes made
};

// One CPU write of a GGTT entry, just made. true: the dummy GMD_ID write is due now. every 0 (the workaround off, or the
// knob at 0): no dummy write and the count is left as it is, so turning the knob back on resumes the same cycle.
static inline bool xeGgttWaTick(XeGgttWaCount *c, uint32_t every) {
	c->writes++;
	if (!every) return false;
	if (++c->count % every == 0) {
		c->count = 0;
		c->dummies++;
		return true;
	}
	return false;
}
