// SPDX-License-Identifier: MIT
// Pure helpers for Xe2 integrated (Lunar Lake) system-memory Flat CCS: eligibility, VM_BIND compression validation,
// and XY_CTRL_SURF_COPY_BLT command encoding matching Linux drivers/gpu/drm/xe/{xe_bo.c,xe_migrate.c,xe_vm.c}.
// Header-only so tests/flatccs_test.cpp exercises the exact same logic on the host.
#pragma once
#include <stdint.h>

// Mirror DRM_XE_GEM_CPU_CACHING_{WB,WC} so this header stays standalone in host unit tests (static_asserted in xe_core.cpp).
static constexpr uint16_t kXeCpuCachingWb = 1;
static constexpr uint16_t kXeCpuCachingWc = 2;

// Linux xe_migrate.c MAX_CCS_LIMITED_TRANSFER: XE_PAGE_SIZE * (FIELD_MAX(XE2_CCS_SIZE_MASK) + 1) = 4096 * 1024 = 4 MiB.
static constexpr uint32_t kXeCcsMaxChunkBytes = 4u << 20;
// Direct CCS source size for one max chunk: 4 MiB / 512 = 8 KiB; 16 KiB keeps generous 4-page alignment.
static constexpr uint32_t kXeCcsZeroBufBytes = 16u << 10;
// Rotating VA windows in gMigVm [7 TB, 8 TB) for async multi-slot sysCcsClear: 16 slots x 64 GiB = 1 TB.
// Each 64 GiB stride is a multiple of 1 GiB (PDP entry), so concurrent slots own completely disjoint PD/PT subtrees.
static constexpr uint32_t kXeCcsSlotCount = 16u;
static constexpr uint64_t kXeCcsSlotStride = 1ull << 36;

static inline uint64_t xeCcsSlotVa(uint64_t baseVa, uint32_t idx) {
	return baseVa + (uint64_t)(idx % kXeCcsSlotCount) * kXeCcsSlotStride;
}

static inline bool xeCcsSlotFits(uint64_t boSize) {
	return boSize > 0 && boSize <= kXeCcsSlotStride;
}
// Linux instructions/xe_mi_commands.h: MI_FLUSH_DW_CCS = REG_BIT(16).
static constexpr uint32_t kXeMiFlushDwCcs = 1u << 16;
// Linux instructions/xe_gpu_commands.h: XY_CTRL_SURF_COPY_BLT = (2 << 29) | (0x48 << 22) | 3.
static constexpr uint32_t kXeXyCtrlSurfCopyBlt = (2u << 29) | (0x48u << 22) | 3u;
static constexpr uint32_t kXeCcsSrcAccessShift = 21;
static constexpr uint32_t kXeCcsDstAccessShift = 20;
static constexpr uint32_t kXe2CcsSizeShift = 9;
static constexpr uint32_t kXe2CcsMocsShift = 28;

// Linux xe_bo.c xe_bo_needs_ccs_pages (integrated Xe2+): only WC user BOs without NO_COMPRESSION need system Flat CCS
// metadata clearing on creation (on LNL, XE_CACHE_WB_COMPRESSION is invalid so WB BOs can never bind compressed).
static inline bool xeSysBoNeedsCcsClear(bool sysFlatCcsCap, bool biosFlatCcsOn, bool enableKnob, bool isVram,
	bool noComp, uint16_t cpuCaching) {
	if (!sysFlatCcsCap || !biosFlatCcsOn || !enableKnob) return false;
	if (isVram || noComp) return false;
	return cpuCaching == kXeCpuCachingWc;
}

// Linux xe_vm.c xe_vm_bind_ioctl_validate_bo + LNL safety guard:
//  - non-compressed PAT is allowed unless the BO is marked compOnly (shared 4_TILED_LNL_CCS backing);
//  - NO_COMPRESSION BO may never use a compressed PAT;
//  - on discrete GPUs (hasVram), preserve existing BMG behavior untouched;
//  - on integrated GPUs (!hasVram, LNL), a compressed PAT requires that the BO's system-memory Flat CCS was cleared
//    at creation (prevents reading/writing stale hidden CCS metadata when BIOS/knob/self-test disabled Flat CCS).
static inline bool xeVmBindCompCheck(bool hasVram, bool boVram, bool boNoComp, bool boCcsCleared, bool patComp,
	bool boCompOnly = false) {
	if (!patComp) return !boCompOnly;
	if (boNoComp) return false;
	if (hasVram || boVram) return true;
	return boCcsCleared;
}

// LNL shared IOSurface Tile4 + Flat-CCS (I915_FORMAT_MOD_4_TILED_LNL_CCS) gating:
// requires integrated Xe2 (!hasVram), BIOS Flat-CCS enabled, boot self-test passed, both sys_flat_ccs and
// surfvram_ccs knobs enabled, the requesting client opted in (excludes Vulkan WSI / older NVMTL), and a
// CCS-capable WindowServer reader registered.
static inline bool xeSurfVramCcsAllowed(bool hasVram, bool biosFlatCcsOn, bool sysCcsOk, int sysFlatCcs,
	int surfVramCcs, bool clientCcsCap, bool readerCcsCap) {
	if (hasVram || !biosFlatCcsOn || !sysCcsOk) return false;
	if (sysFlatCcs <= 0 || surfVramCcs <= 0) return false;
	return clientCcsCap && readerCcsCap;
}

// Whether live iGPU private Flat-CCS is enabled for apps (LNL unified memory, BIOS Flat-CCS on,
// boot self-test passed, and debug.intelxe.sys_flat_ccs >= 2; mode 1 remains explicit opt-in only).
static inline bool xeIgpuPrivateCcsAllowed(bool hasVram, bool biosFlatCcsOn, bool sysCcsOk, int sysFlatCcs) {
	return !hasVram && biosFlatCcsOn && sysCcsOk && sysFlatCcs >= 2;
}

// Xe2 UNIFIED_COMPRESSION_FORMAT (Bspec 63919 / xe2.xml) for XY_BLOCK_COPY_BLT DW14 Destination Compression Format
// on compressed Tile4 page-on (decompression on page-off is format-independent per Bspec 58797).
static inline uint32_t xe2UnifiedCompFormat(uint32_t cpp) {
	if (cpp == 4u) return 2u;   // CMF_R8_G8_B8_A8
	if (cpp == 8u) return 7u;   // CMF_R16_G16_B16_A16
	return 0u;
}

// Linux xe_migrate.c emit_copy_ccs (GRAPHICS_VERx100 >= 2000): emits 5 dwords of XY_CTRL_SURF_COPY_BLT.
// srcIndirect / dstIndirect: true -> INDIRECT access (0, main surface VA mapped with compressed PAT 12);
// false -> DIRECT access (1, raw CCS bytes VA, e.g. zeroed source buffer for CCS clear).
// Returns 5 on success, 0 if sizeBytes is invalid (0, unaligned to 4 KiB, or > 4 MiB) or addresses exceed 48-bit VA.
static inline uint32_t xeEmitCopyCcsXe2(uint32_t *dw, uint64_t dstVa, bool dstIndirect, uint64_t srcVa,
	bool srcIndirect, uint32_t sizeBytes, uint8_t mocsUcIndex) {
	if (!dw || !sizeBytes || (sizeBytes & 0xfffu) || sizeBytes > kXeCcsMaxChunkBytes) return 0;
	if ((dstVa & 0xfffu) || (srcVa & 0xffu)) return 0;
	if ((dstVa >> 48) || (srcVa >> 48)) return 0;
	const uint32_t numPages = sizeBytes >> 12;   // 1..1024
	const uint32_t mocs = (uint32_t)(mocsUcIndex & 0xfu) << kXe2CcsMocsShift;
	dw[0] = kXeXyCtrlSurfCopyBlt |
		((srcIndirect ? 0u : 1u) << kXeCcsSrcAccessShift) |
		((dstIndirect ? 0u : 1u) << kXeCcsDstAccessShift) |
		((numPages - 1u) << kXe2CcsSizeShift);
	dw[1] = (uint32_t)srcVa;
	dw[2] = (uint32_t)(srcVa >> 32) | mocs;
	dw[3] = (uint32_t)dstVa;
	dw[4] = (uint32_t)(dstVa >> 32) | mocs;
	return 5;
}
