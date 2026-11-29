// SPDX-License-Identifier: MIT
// The Adaptive-Sync (VRR) window: FLIPLINE (the shortest frame: a flip pushed earlier waits for it) and VMAX (the
// longest: a frame with no push ends there and the panel repeats it), in lines, for the frame a flip ends.
// Kernel (IntelXeFB.cpp) and host test (tests/vrrwindow_test.cpp) share it; no kernel headers.
//
// Linux keeps the window fixed while the VRR timing generator runs: flipline = vmin and vmax = the panel's lowest
// rate (intel_vrr.c intel_vrr_compute_vrr_timings), and any change of flipline/vmin/vmax goes through intel_vrr_disable
// / intel_vrr_enable around the new timings (intel_display.c vrr_params_changed, intel_crtc_vrr_disabling/_enabling).
// Every flip is followed by a push (intel_crtc.c intel_pipe_update_end -> intel_vrr_send_push), so a new frame reaches
// the panel at the first decision line past vmin: it is never held longer than the panel's shortest frame.
//
// Until 0.1.8 the flip path programmed CoreDisplay's per-transaction window into the live registers (FLIPLINE =
// vmin + its shortest extension), and with no window the cadence pacer rewrote FLIPLINE to 95 % of the learned cadence
// at every frame start, starting from the idle frame (vmax) after a pause. Either can hold a ready frame back for up
// to vmax (20.8 ms at 48 Hz), and WindowServer waits for each flip to land before it presents the next (NMXAccel's
// isTransactionComplete): Variable measured 4-49 fps on the B580 where a fixed 180 Hz gives 180.
// debug.intelxefb_vrr_window picks the behaviour in a Variable mode.
#pragma once
#include <stdint.h>

namespace intelxevrr {

// debug.intelxefb_vrr_window
enum Policy : int {
	kFixed = 0,     // default: Linux's window, [vmin, vmax] while VRR runs; CoreDisplay's window only counted, no pacer
	kMaxOnly = 1,   // FLIPLINE stays vmin; CoreDisplay's longest frame becomes VMAX (repeats come sooner, never a hold)
	kLive = 2,      // until 0.1.8: CoreDisplay's window into FLIPLINE and VMAX, the cadence pacer without one
};

struct Window { uint32_t fl, vm; };

// Does the cadence pacer (vrrPace) shape the window? In a Variable mode only with kLive; in a fixed mode with VRR
// forced on (debug.intelxefb_vrr=1, what the pacer was made for) as before.
inline bool pacerRuns(int policy, bool variableMode) { return !variableMode || policy >= kLive; }

// What CoreDisplay asked for this flip, in lines past vmin (NMXScanout version 2: vrrFlags bit 0, vrrMinExt/MaxExt).
struct Request { bool valid; uint32_t minExt, maxExt; };

// The window the flip path programs before its push. vmin/vmax: the mode's (fVrrVmin/fVrrVmax); cur: the window now;
// pacing: the pacer keeps its own window when no request comes (gVrrPaceLo != 0 and pacerRuns).
inline Window flipWindow(int policy, bool variableMode, uint32_t vmin, uint32_t vmax, Request req, bool pacing, Window cur)
{
	const Window full = { vmin, vmax };
	if (variableMode && policy <= kFixed) return full;
	if (variableMode && policy == kMaxOnly) {
		if (!req.valid) return full;
		uint64_t vm = (uint64_t)vmin + req.maxExt;
		if (vm > vmax) vm = vmax;
		return { vmin, (uint32_t)vm };
	}
	// kLive, or a fixed mode with VRR forced on: as until 0.1.8
	if (req.valid) {
		uint64_t fl = (uint64_t)vmin + req.minExt, vm = (uint64_t)vmin + req.maxExt;
		if (fl > vmax) fl = vmax;
		if (vm > vmax) vm = vmax;
		if (vm < fl) vm = fl;
		return { (uint32_t)fl, (uint32_t)vm };
	}
	return pacing ? cur : full;
}

// When a flip armed at `armLine` lines into a frame (the push right behind it) reaches the panel: at the first
// decision line past FLIPLINE, at once when the frame is already past it; never later than VMAX (a frame always ends
// there). Lines from the start of that frame (where FRMTMSTMP was taken).
inline uint32_t flipLandsAt(Window w, uint32_t armLine)
{
	uint32_t at = armLine > w.fl ? armLine : w.fl;
	return at < w.vm ? at : w.vm;
}

}  // namespace intelxevrr
