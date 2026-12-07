// SPDX-License-Identifier: MIT
// IntelXeFB: the limits of the HiDPI (scaled) timings, as pure functions so they can be checked off the machine
// (tests/hidpi_test.cpp).
//
// A HiDPI mode is one of CoreDisplay's scaled timings (a display override's scale-resolutions entry, horizontalScaled
// above the active width). Since 9fcfb39 (0.1.3) it is reported accelerator backed: WindowServer draws the backing (twice
// the "looks like" size) and scales it to the panel on the GPU, and the plane scans out the panel's size 1:1
// (IntelXeFBScale.h planeSize; NMXAGDC's plane-scaler answer is 1:1, nvrm-agdc-k5.h nvk5_fill_planescaler). The display
// engine never reads the backing, so the display engine's limits do not bound it:
//   - the pipe scaler's source width, 4096 on display 14+ (BMG is display 14.01; Linux skl_scaler.c
//     skl_scaler_max_src_size: 4096 x 8192), which was the limit through 0.1.8 (4096x2304 at 16:9). It still bounds a
//     mode the plane scaler shrinks (IntelXeFB.cpp kScalerMaxW, the HiDPI home surface, the second pipe), not these;
//   - the plane's source size, 5120 x 4320 on display 11-29 (skl_universal_plane.c icl_sdr_plane_max_width,
//     icl_plane_max_height);
//   - the display clock (icl_plane_min_cdclk): the plane runs 1:1.
// What does bound it:
//   - memory: WindowServer keeps its framebuffer surfaces at the backing size (IntelXeFB's nvAllocVram: wired, physically
//     contiguous system memory, one range each). 5120x2880 is 56.25 MiB a surface, against 36 MiB at 4096x2304;
//   - the GPU's composite work at that size each refresh (1.56x the pixels of 4096x2304);
//   - the accelerator's limits, far above: Metal textures and IOSurfaces up to 16384 (nvrm-accel.cpp surface geometry,
//     NVMTLDevice.m), IOPresentment planes up to 8192x8192 (nvrm-accel.cpp DisplayPipeCapabilities);
//   - the downscale factor: below 3 (as through 0.1.8, a factor of 2 is what HiDPI is).
// So the backing goes up to 5120x2880: "looks like 2560x1440" on a 3840x2160 panel (issue #10), the backing Apple's own
// 5K displays run. It is also within the plane's source limit (5120 x 4320), should a frame ever be scanned out at
// that size. Larger ("looks like" 2880x1620 and 3072x1728 on 4K: 5760x3240, 6144x3456) would cost 71 and 81 MiB a
// surface, past the plane's source width; they stay out until 5120x2880 has been measured on the card.
#pragma once
#include <stdint.h>

#define INTELXEFB_HIDPI_MAX_W 5120
#define INTELXEFB_HIDPI_MAX_H 2880
#define INTELXEFB_HIDPI_STR2(x) #x
#define INTELXEFB_HIDPI_STR(x) INTELXEFB_HIDPI_STR2(x)

namespace intelxehidpi {

// The largest scaled (backing) size a HiDPI timing may have: IOFBScalerInfo's maxHorizontalPixels/maxVerticalPixels
// (CoreDisplay installs no larger scale-resolutions entry, IOGraphicsLib _IOFBInstallScaledResolution) and progCheck.
constexpr uint32_t kMaxW = INTELXEFB_HIDPI_MAX_W, kMaxH = INTELXEFB_HIDPI_MAX_H;
// Through 0.1.8 (the pipe scaler's source width): what hidpi.sh assumes for an IntelXeFB without kMaxTag.
constexpr uint32_t kOldMaxW = 4096, kOldMaxH = 2304;
// In the binary and as the property IntelXeFBHiDPIMax (the part after '='): hidpi.sh reads the installed kext's limit
// from it before the kext runs (the HiDPI sizes are written before the restart that loads it).
static const char kMaxTag[] = "intelxefb-hidpi-max=" INTELXEFB_HIDPI_STR(INTELXEFB_HIDPI_MAX_W) "x" INTELXEFB_HIDPI_STR(INTELXEFB_HIDPI_MAX_H);
constexpr unsigned kMaxTagPrefix = sizeof("intelxefb-hidpi-max=") - 1;

static inline uint64_t rowBytes(uint32_t w) { return ((uint64_t)w * 4 + 63) & ~63ull; }
// One 32-bit surface of the largest backing (WindowServer's framebuffer surfaces are this size each).
constexpr uint64_t kMaxBytes = (((uint64_t)kMaxW * 4 + 63) & ~63ull) * kMaxH;

// Why a scaled timing (sw x sh shown on an aw x ah raster) is refused, or nullptr. Only for a timing whose scaled size
// differs from its active size; insets and scaler flags are the caller's (progCheck).
static inline const char *scaledCheck(uint32_t sw, uint32_t sh, uint32_t aw, uint32_t ah)
{
	if (!aw || !ah) return "no active size";
	if (!sw || !sh || sw < aw || sh < ah) return "upscaled timing";
	if (sw > kMaxW || sh > kMaxH || rowBytes(sw) * sh > kMaxBytes) return "scaled size above the HiDPI limit";
	const uint64_t hs = ((uint64_t)sw << 16) / aw, vs = ((uint64_t)sh << 16) / ah;
	if (hs >= 0x30000 || vs >= 0x30000) return "downscale of 3 or more";
	return nullptr;
}

// The hardware cursor (a 256x256 plane, IntelXeFB.cpp kCurDim) takes an image in the mode's coordinates: a HiDPI mode's
// image is larger by the scale factor and is scaled down to the plane (cursorRender). The descriptor IOFramebuffer
// converts into (convertCursorImage writes cursorWidth x cursorHeight pixels, cursorWidth the descriptor's width halved
// while the image still fits) is capped at kCursorSrcMax, and the conversion buffer holds kCursorSrcMax^2 pixels.
// WAS (through 0.1.8): uncapped and a 256x256 buffer, so with 4096x2304 on 2560x1440 (a 409x409 descriptor) a large
// pointer image (above 204 x 102, an enlarged accessibility pointer) overran it.
constexpr uint32_t kCursorSrcMax = 512;
constexpr uint64_t kCursorSrcBytes = (uint64_t)kCursorSrcMax * kCursorSrcMax * 4;
static inline uint32_t cursorDescDim(uint32_t dim, uint32_t space, uint32_t panel)
{
	if (!panel) return dim;
	const uint64_t d = (uint64_t)dim * space / panel;
	return d > kCursorSrcMax ? kCursorSrcMax : (uint32_t)d;
}

} // namespace intelxehidpi
