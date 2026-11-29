// SPDX-License-Identifier: MIT
// IntelXeFB: which display modes the plane scales and which WindowServer scales on the GPU, as pure functions so the
// choice can be checked off the machine (tests/scale_test.cpp).
//
// Issue #10 (4K panel, 0.1.4-0.1.7): every failing mode was a driver mode smaller than the panel, run by the plane
// scaler (pipe scaler 0 bound to plane 1, programMode); every mode that held kept the plane at the panel's size (the
// panel's own mode, and the HiDPI modes, which are accelerator backed: WindowServer renders them and scales them on the
// GPU, b580-hidpi finding 1). IOPresentment is told the head is the panel's size with a 1:1 plane scaler (NMXAGDC
// nvrm-agdc-k5.h nvk5_fill_planescaler), and the plane-scaled modes were never run under WindowServer before the report
// (only with debug.intelxefb_mode, 28 Oct). With the knob on (boot-arg intelxefb_gpuscale=1 or NVRAM
// intelxefb-gpuscale=1, read at start) a driver mode of the panel's aspect that is smaller than the panel is reported
// accelerator backed, like the HiDPI modes: the plane stays at the panel's size, and a mode switch no longer changes the
// plane's size, stride or scaler. Modes of another aspect (1280x1024 on 16:9, "stretched") keep the plane scaler.
#pragma once
#include <stdint.h>

namespace intelxescale {

// Knob values (gGpuScale): 0 = the plane scales every driver mode smaller than the panel (as through 0.1.8), 1 = the
// GPU scales those of the panel's aspect.
enum { kPlaneScaler = 0, kGpuScaler = 1 };

// A driver mode WindowServer scales on the GPU (reported kDisplayModeAcceleratorBackedFlag; the plane runs the panel's
// size). Same size as the panel: nothing to scale, not flagged (as before).
static inline bool gpuScaled(int knob, uint32_t w, uint32_t h, uint32_t panelW, uint32_t panelH, bool stretched)
{
	if (knob != kGpuScaler || stretched || !w || !h || !panelW || !panelH) return false;
	if (w == panelW && h == panelH) return false;
	return w <= panelW && h <= panelH;   // upscaled only: a larger size would need the HiDPI home surface
}

// The size the plane scans out for a mode: the panel's for a CoreDisplay (programmable, HiDPI) timing and for a GPU-scaled
// driver mode, the mode's own size otherwise (the plane scaler stretches it to the panel).
struct PlaneSize { uint32_t w, h; };
static inline PlaneSize planeSize(bool prog, bool gpu, uint32_t w, uint32_t h, uint32_t panelW, uint32_t panelH)
{
	if (prog || gpu) return { panelW, panelH };
	return { w, h };
}

// The order programMode writes a plane size change in. Default (as through 0.1.8): the scaler is set up or detached
// first, then the plane is armed. The Linux order (icl_plane_update_arm programs the scaler before PLANE_CTL and
// PLANE_SURF, "so that we don't get a catastrophic underrun"; commit_pipe_post_planes / intel_update_crtc detach unused
// scalers only after the planes, intel_display.c) differs only when the scaler is detached: it comes after the arm.
// lateDetach picks it (debug.intelxefb_scaler_late_detach, or GPU scaling on). Steps for the caller, in order.
enum Step { kNoarm = 1, kScalerOn, kArm, kScalerOff };
static inline int programOrder(bool scaled, bool lateDetach, Step out[3])
{
	if (scaled) { out[0] = kNoarm; out[1] = kScalerOn; out[2] = kArm; }
	else if (lateDetach) { out[0] = kNoarm; out[1] = kArm; out[2] = kScalerOff; }
	else { out[0] = kNoarm; out[1] = kScalerOff; out[2] = kArm; }
	return 3;
}

// Whether programMode detaches the scaler after the plane arm: the knob (debug.intelxefb_scaler_late_detach 1, boot-arg
// intelxefb_scaler_late_detach=1), and always with GPU scaling on (intelxefb_gpuscale=1, which was built and host-tested
// with the Linux order). Off by default: the order of 0.1.7 and earlier.
static inline bool lateDetach(int knob, int gpuScale) { return knob == 1 || gpuScale == kGpuScaler; }

} // namespace intelxescale
