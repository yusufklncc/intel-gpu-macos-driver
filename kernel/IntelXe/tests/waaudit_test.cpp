// SPDX-License-Identifier: MIT
// waaudit_test: offline check of xe_waaudit.h (debug.intelxe.wa_skip, debug.intelxe.default_lrc).
// c++ -std=c++17 -Wall -Wextra -Werror -I.. -o waaudit_test waaudit_test.cpp && ./waaudit_test
//   1. the rule decisions against xe_rtp.c's semantics for a device with standalone media, written out here from the
//      Linux rules (xe_wa_oob.rules:35-36 for Wa_14019789679 plus xe_lrc.c:2576's render check; xe_hw_engine.c:326-338
//      for xe_rtp_cfeg_wmtp_disabled), over every IP version 12.00-35.11 and media 12.00-35.03, both GTs, all classes
//   2. the SVG instruction stream against Linux's table re-encoded from xe_gfxpipe_commands.h's numbers (opcode and
//      sub-opcode per instruction, xe_lrc.c's num_dw), walked as the command streamer parses it (3D length field + 2),
//      the DRAWING_RECTANGLE -> _FAST replacement on graphics >= 20 only, zero payload, no write past room
//   3. the default-LRC patch: exactly the listed dwords change, the masked CONTEXT_CONTROL enables INHIBIT_SYN_CTX_SWITCH
//      (bit 3) and disables ENGINE_CTX_RESTORE_INHIBIT (bit 0), the empty image's value enables both
//   4. the wa_skip bits are distinct and kXeWaSkipAll covers them
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <initializer_list>
#include "xe_waaudit.h"

static int fails, checks;
#define EQ(a, b) do { checks++; const unsigned long long x_ = (unsigned long long)(a), y_ = (unsigned long long)(b); if (x_ != y_) { \
	fails++; printf("FAIL %s:%d: %s = 0x%llx, want 0x%llx\n", __FILE__, __LINE__, #a, x_, y_); } } while (0)

// xe_rtp.c rule_match_item, written out again for the test (not the header's helpers)
static bool gfxItem(uint32_t gfx, bool mediaGt, uint32_t lo, uint32_t hi) { return !mediaGt && gfx >= lo && gfx <= hi; }

static void testRules() {
	for (uint32_t gfx = 1200; gfx <= 3511; gfx++)
		for (uint32_t media = 1200; media <= 3503; media += 101)
			for (int mg = 0; mg < 2; mg++)
				for (uint16_t cls = 0; cls <= 5; cls++) {
					const bool mediaGt = mg;
					const XeRtpIp ip{gfx, media, mediaGt};
					// 14019789679  GRAPHICS_VERSION(1255)
					//              GRAPHICS_VERSION_RANGE(1270, 2004)       + class RENDER (xe_lrc.c:2576)
					const bool want = (gfxItem(gfx, mediaGt, 1255, 1255) || gfxItem(gfx, mediaGt, 1270, 2004)) && cls == 0;
					if (xeWa14019789679(ip, cls) != want) EQ(xeWa14019789679(ip, cls), want);
					for (uint32_t fuse : {0u, 1u << 20, 0xffffffffu, 0xffefffffu}) {
						const bool w = gfx >= 2000 && !mediaGt && (cls == 0 || cls == 4) && (fuse & 1u << 20);
						if (xeWmtpLrc(ip, cls, fuse) != w) EQ(xeWmtpLrc(ip, cls, fuse), w);
					}
				}
	checks++;
	// BMG: graphics 20.01, media 13.01
	EQ(xeWa14019789679({2001, 1301, false}, 0), 1);
	EQ(xeWa14019789679({2001, 1301, false}, 4), 0);
	EQ(xeWa14019789679({2001, 1301, true}, 0), 0);
	EQ(xeWa14019789679({3000, 3000, false}, 0), 0);   // Xe3: not in the rule
	EQ(xeWa14019789679({2004, 2000, false}, 0), 1);   // LNL
	EQ(xeWmtpLrc({2001, 1301, false}, 0, 1u << 20), 1);
	EQ(xeWmtpLrc({2001, 1301, false}, 1, 1u << 20), 0);   // copy: not render/compute
	EQ(xeWmtpLrc({2001, 1301, false}, 4, 0), 0);
	EQ(xeWmtpLrc({1274, 1300, false}, 0, 1u << 20), 0);   // graphics < 20
	// 16023588340  GRAPHICS_VERSION(2001), FUNC(xe_rtp_match_not_sriov_vf)
	for (uint32_t gfx = 1200; gfx <= 3511; gfx++)
		for (int mg = 0; mg < 2; mg++)
			if (xeWa16023588340({gfx, 1301, mg != 0}) != (gfx == 2001 && !mg)) EQ(xeWa16023588340({gfx, 1301, mg != 0}), gfx == 2001 && !mg);
	EQ(kXeGamreqstrmCtrl, 0x4194u); EQ(kXeCgDisCntlbus, 1u << 6);   // regs/xe_gt_regs.h:92-94
	EQ(kXeCsChicken1, 0x580u);   // CS_CHICKEN1(base) (base) + 0x580
	EQ(kXeCsChicken1WmtpVal, 0x00060002u);   // PREEMPT_GPGPU_LEVEL_MASK (1,1)<<1 = 6 << 16 | THREAD_GROUP (0,1)<<1 = 2
}

// xe_gfxpipe_commands.h, numbers as written there; xe_lrc.c xe_hpg_svg_state's num_dw
struct Ref { const char *name; uint32_t op, sub, numDw; };
static const Ref kRef[] = {
	{"CONSTANT_VS", 0, 0x15, 11}, {"CONSTANT_HS", 0, 0x19, 11}, {"CONSTANT_DS", 0, 0x1A, 11}, {"CONSTANT_GS", 0, 0x16, 11},
	{"VERTEX_ELEMENTS", 0, 0x9, 69}, {"VF_COMPONENT_PACKING", 0, 0x55, 5}, {"VF_SGVS", 0, 0x4A, 2},
	{"VF_SGVS_2", 0, 0x56, 3}, {"VS", 0, 0x10, 9}, {"BINDING_TABLE_POINTERS_VS", 0, 0x26, 2},
	{"SAMPLER_STATE_POINTERS_VS", 0, 0x2B, 2}, {"URB_ALLOC_VS", 0, 0x58, 3}, {"STREAMOUT", 0, 0x1E, 5},
	{"SO_BUFFER_INDEX_0", 0, 0x60, 8}, {"SO_BUFFER_INDEX_1", 0, 0x61, 8}, {"SO_BUFFER_INDEX_2", 0, 0x62, 8},
	{"SO_BUFFER_INDEX_3", 0, 0x63, 8}, {"CLIP", 0, 0x12, 4}, {"PRIMITIVE_REPLICATION", 0, 0x6C, 6},
	{"CLIP_MESH", 0, 0x81, 2}, {"SF", 0, 0x13, 4}, {"SCISSOR_STATE_POINTERS", 0, 0xF, 2},
	{"VIEWPORT_STATE_POINTERS_SF_CLIP", 0, 0x21, 2}, {"RASTER", 0, 0x50, 5}, {"TBIMR_TILE_PASS_INFO", 0, 0x6E, 4},
	{"WM_HZ_OP", 0, 0x52, 6}, {"MULTISAMPLE", 0, 0xD, 2}, {"HS", 0, 0x1B, 9}, {"BINDING_TABLE_POINTERS_HS", 0, 0x27, 2},
	{"SAMPLER_STATE_POINTERS_HS", 0, 0x2C, 2}, {"URB_ALLOC_HS", 0, 0x59, 3}, {"TASK_CONTROL", 0, 0x7C, 3},
	{"TASK_SHADER", 0, 0x7D, 7}, {"TASK_SHADER_DATA", 0, 0x7E, 10}, {"URB_ALLOC_TASK", 0, 0x80, 3}, {"TE", 0, 0x1C, 5},
	{"TASK_REDISTRIB", 0, 0x79, 2}, {"DS", 0, 0x1D, 11}, {"BINDING_TABLE_POINTERS_DS", 0, 0x28, 2},
	{"SAMPLER_STATE_POINTERS_DS", 0, 0x2D, 2}, {"URB_ALLOC_DS", 0, 0x5A, 3}, {"GS", 0, 0x11, 10},
	{"BINDING_TABLE_POINTERS_GS", 0, 0x29, 2}, {"SAMPLER_STATE_POINTERS_GS", 0, 0x2E, 2}, {"URB_ALLOC_GS", 0, 0x5B, 3},
	{"MESH_CONTROL", 0, 0x77, 3}, {"MESH_SHADER_DATA", 0, 0x7B, 10}, {"URB_ALLOC_MESH", 0, 0x7F, 3},
	{"MESH_SHADER", 0, 0x7A, 8}, {"DRAWING_RECTANGLE", 1, 0x0, 4},
};

static void testSvg() {
	constexpr uint32_t nRef = sizeof kRef / sizeof kRef[0];
	EQ(kXeSvgCount, nRef);
	uint32_t total = 0;
	for (const Ref &r : kRef) total += r.numDw;
	EQ(xeSvgStateDwords(), total);
	for (uint32_t gfx : {1255u, 1270u, 2001u, 2004u}) {
		uint32_t buf[1024];
		for (uint32_t i = 0; i < 1024; i++) buf[i] = 0xdeadbeefu;
		const uint32_t n = xeSvgStateEmit(buf, total, gfx);
		EQ(n, total);
		EQ(buf[total], 0xdeadbeefu);   // nothing past room
		// walk the stream as the command streamer does: GFXPIPE (31:29 = 3), 3D pipeline (28:27 = 3), length 7:0 + 2
		uint32_t at = 0, k = 0;
		while (at < n && k < nRef) {
			const uint32_t h = buf[at];
			EQ(h >> 29, 3u);
			EQ(h >> 27 & 3, 3u);
			uint32_t op = kRef[k].op, sub = kRef[k].sub;
			if (gfx >= 2000 && op == 1 && sub == 0) op = 0;   // 3DSTATE_DRAWING_RECTANGLE_FAST = GFXPIPE_3D_CMD(0x0, 0x0)
			EQ(h >> 24 & 7, op);
			EQ(h >> 16 & 0xff, sub);
			EQ(h & 0xffff, kRef[k].numDw - 2);
			const uint32_t len = (h & 0xff) + 2;
			for (uint32_t j = 1; j < len; j++) EQ(buf[at + j], 0u);
			at += len;
			k++;
		}
		EQ(at, n);
		EQ(k, nRef);
		EQ(xeSvgStateEmit(buf, total - 1, gfx), 0u);   // too small: nothing
	}
}

static void testDefaultLrc() {
	srand(7);
	for (int round = 0; round < 1000; round++) {
		uint32_t g[0x3000 / 4], r[0x3000 / 4];
		for (uint32_t i = 0; i < 0x3000 / 4; i++) g[i] = (uint32_t)rand() * 2654435761u;
		memcpy(r, g, sizeof g);
		xeLrcFromDefault(r);
		const uint32_t changed[] = {kXeCtxContextControl, kXeCtxRingHead, kXeCtxBbPerCtxPtr, kXeCtxCsIndirectCtx,
			kXeCtxTimestamp, kXeCtxTimestampUdw};
		for (uint32_t i = 0; i < 0x3000 / 4; i++) {
			bool listed = false;
			for (uint32_t c : changed) listed = listed || c == i;
			if (!listed && r[i] != g[i]) EQ(r[i], g[i]);
		}
		checks++;
		EQ(r[kXeCtxRingHead], 0u);
		EQ(r[kXeCtxTimestamp], 0u);
		EQ(r[kXeCtxTimestampUdw], 0u);
		EQ(r[kXeCtxBbPerCtxPtr], 0u);
		EQ(r[kXeCtxCsIndirectCtx], 0u);
	}
	// regs/xe_lrc_layout.h indices (dword after the PPHWSP)
	EQ(kXeCtxContextControl, 0x03u); EQ(kXeCtxRingHead, 0x05u); EQ(kXeCtxBbPerCtxPtr, 0x13u);
	EQ(kXeCtxCsIndirectCtx, 0x15u); EQ(kXeCtxTimestamp, 0x23u); EQ(kXeCtxTimestampUdw, 0x25u);
	// masked: mask 31:16, value 15:0. regs/xe_engine_regs.h: CTX_CTRL_INHIBIT_SYN_CTX_SWITCH REG_BIT(3),
	// CTX_CTRL_ENGINE_CTX_RESTORE_INHIBIT REG_BIT(0) (catnight: waaudit c8b906a had them swapped)
	EQ(kXeCtxCtrlInhibitSyn, 8u); EQ(kXeCtxCtrlRestoreInhibit, 1u);
	auto apply = [](uint32_t reg, uint32_t m) { return (reg & ~(m >> 16)) | (m & m >> 16 & 0xffff); };
	for (uint32_t before : {0u, 0x9u, 0xffffu, 0x8u, 0x1u}) {
		EQ(apply(before, kXeCtxCtrlFromDefault) & 9u, 8u);   // restore enabled, synchronous switch inhibited
		EQ(apply(before, kXeCtxCtrlEmpty) & 9u, 9u);         // both, as Linux's empty LRC (set_context_control)
	}
}

static void testBits() {
	EQ(kXeWaSkipSvgState & kXeWaSkipWmtpLrc, 0u);
	EQ(kXeWaSkipSvgState & kXeWaSkipL2VramSuspend, 0u);
	EQ(kXeWaSkipWmtpLrc & kXeWaSkipL2VramSuspend, 0u);
	EQ(kXeWaSkipAll, kXeWaSkipSvgState | kXeWaSkipWmtpLrc | kXeWaSkipL2VramSuspend);
	EQ(kXeWaSkipL2VramSuspend, 4u);
	EQ(kXeWaSkipSvgState, 1u);
	EQ(kXeWaSkipWmtpLrc, 2u);
}

int main() {
	testRules();
	testSvg();
	testDefaultLrc();
	testBits();
	printf("waaudit_test: %d checks, %d failed\n", checks, fails);
	return fails ? 1 : 0;
}
