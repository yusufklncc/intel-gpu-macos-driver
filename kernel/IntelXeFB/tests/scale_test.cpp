// SPDX-License-Identifier: MIT
// scale_test: offline check of IntelXeFBScale.h (issue #10), no GPU needed: which driver modes the GPU scales with the
// knob on and off, the plane size setDisplayMode programs for each, and the order programMode writes a size change in
// (the default order, the late-detach order, and which one each knob setting picks).
// c++ -std=c++17 -Wall -Wextra -Wconversion -Wsign-conversion -Werror -I.. -o scale_test scale_test.cpp && ./scale_test
#include <stdio.h>
#include "IntelXeFBScale.h"

using namespace intelxescale;

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); \
	printf("\n"); } } while (0)

struct M { uint32_t w, h; bool stretched; };

static void testGpuScaled()
{
	// the reporter's LG 4K (IntelXeFBModes in XR-28489C11) and the test machine's 2560x1440 panel
	const M k4[] = { { 3840, 2160, false }, { 2560, 1440, false }, { 1920, 1080, false }, { 1600, 900, false },
	                 { 1280, 1024, true }, { 1280, 720, false }, { 640, 480, true } };
	for (const M &m : k4) {
		const bool native = m.w == 3840 && m.h == 2160;
		CHECK(!gpuScaled(kPlaneScaler, m.w, m.h, 3840, 2160, m.stretched), "knob off: %ux%u must stay on the plane scaler", m.w, m.h);
		CHECK(gpuScaled(kGpuScaler, m.w, m.h, 3840, 2160, m.stretched) == (!native && !m.stretched),
		      "knob on: %ux%u%s", m.w, m.h, m.stretched ? " (stretched)" : "");
	}
	CHECK(gpuScaled(kGpuScaler, 1920, 1080, 2560, 1440, false), "hk: 1920x1080 on 2560x1440 is GPU scaled");
	CHECK(!gpuScaled(kGpuScaler, 2560, 1440, 2560, 1440, false), "hk: the panel's own size is not flagged");
	CHECK(!gpuScaled(kGpuScaler, 5120, 2880, 2560, 1440, false), "larger than the panel: never (HiDPI home surface)");
	CHECK(!gpuScaled(kGpuScaler, 1920, 1080, 0, 0, false), "no panel size yet: not flagged");
	CHECK(!gpuScaled(2, 1920, 1080, 2560, 1440, false), "an unknown knob value is off");
}

static void testPlaneSize()
{
	PlaneSize p = planeSize(false, false, 2560, 1440, 3840, 2160);
	CHECK(p.w == 2560 && p.h == 1440, "plane-scaled driver mode keeps its size: %ux%u", p.w, p.h);
	p = planeSize(false, true, 2560, 1440, 3840, 2160);
	CHECK(p.w == 3840 && p.h == 2160, "GPU-scaled driver mode: panel size, got %ux%u", p.w, p.h);
	p = planeSize(true, false, 3840, 2160, 2560, 1440);
	CHECK(p.w == 2560 && p.h == 1440, "HiDPI timing: panel size, got %ux%u", p.w, p.h);
	p = planeSize(false, false, 3840, 2160, 3840, 2160);
	CHECK(p.w == 3840 && p.h == 2160, "native: panel size, got %ux%u", p.w, p.h);
	// with the knob on, every switch among the 4K panel's non-stretched modes keeps the plane at 3840x2160 (no programMode)
	const uint32_t sizes[][2] = { { 3840, 2160 }, { 2560, 1440 }, { 1920, 1080 }, { 1280, 720 } };
	for (auto &a : sizes) {
		const PlaneSize q = planeSize(false, gpuScaled(kGpuScaler, a[0], a[1], 3840, 2160, false), a[0], a[1], 3840, 2160);
		CHECK(q.w == 3840 && q.h == 2160, "knob on, %ux%u: plane %ux%u", a[0], a[1], q.w, q.h);
	}
}

static void testOrder()
{
	Step s[3];
	for (int late = 0; late <= 1; late++)
		CHECK(programOrder(true, late != 0, s) == 3 && s[0] == kNoarm && s[1] == kScalerOn && s[2] == kArm,
		      "scaled (late %d): noarm, scaler, then PLANE_CTL/PLANE_SURF (icl_plane_update_arm)", late);
	CHECK(programOrder(false, true, s) == 3 && s[0] == kNoarm && s[1] == kArm && s[2] == kScalerOff,
	      "native, late detach: the scaler is detached after the plane is armed (commit_pipe_post_planes)");
	CHECK(programOrder(false, false, s) == 3 && s[0] == kNoarm && s[1] == kScalerOff && s[2] == kArm,
	      "native, default: the scaler is detached before the plane is armed (0.1.7's order)");
	// which order programMode takes: the default (knob 0, gpuscale off) is the old one; the knob or GPU scaling picks Linux's
	CHECK(!lateDetach(0, kPlaneScaler), "default: detach before the arm");
	CHECK(lateDetach(1, kPlaneScaler), "debug.intelxefb_scaler_late_detach 1: after the arm");
	CHECK(lateDetach(0, kGpuScaler) && lateDetach(1, kGpuScaler), "intelxefb_gpuscale 1: always after the arm");
	CHECK(!lateDetach(2, kPlaneScaler) && !lateDetach(-1, kPlaneScaler), "an unknown knob value is the default");
	CHECK(!lateDetach(0, 2), "an unknown gpuscale value is the default");
	// the default path, end to end: knob 0 + gpuscale 0 gives the old order for a native mode
	CHECK(programOrder(false, lateDetach(0, kPlaneScaler), s) == 3 && s[1] == kScalerOff && s[2] == kArm,
	      "knob off, gpuscale off: old order");
	CHECK(programOrder(false, lateDetach(0, kGpuScaler), s) == 3 && s[1] == kArm && s[2] == kScalerOff,
	      "gpuscale on: Linux order");
}

int main()
{
	testGpuScaled();
	testPlaneSize();
	testOrder();
	printf("scale_test: %d checks, %d failed\n", checks, fails);
	return fails ? 1 : 0;
}
