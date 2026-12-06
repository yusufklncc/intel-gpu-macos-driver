// SPDX-License-Identifier: MIT
// The VBL clock under VRR (debug.intelxefb_vrr_vbl): when IntelXeFB's VBL thread calls the VBL clients while the
// Adaptive-Sync timing generator runs, and what it counts about those calls for debug.intelxefb_pacing.
// Kernel (IntelXeFB.cpp vblFireVrr) and host test (tests/vrrvbl_test.cpp) share it; no kernel headers.
//
// The clients take no time stamp from the driver: IOFramebuffer::handleVBL stamps the shared page's vblTime with the
// time of the call, and IOAccelDisplayPipe::signalVBLInterrupt (IOAcceleratorFamily2, KDK 26.7.1) stamps its own with
// the time of the call and hands CoreDisplay "this vblank, and the next one a period later", the period being
// IOFBCurrentPixelCount / IOFBCurrentPixelClock read at the last mode change (displayModeDidChange). So the phase of
// the calls is the vblank phase WindowServer believes in.
//
// Modes (all times on the display's microsecond counter, TIMESTAMP_CTR / FRMTMSTMP):
//   0 per frame      a call at each frame the panel starts (Linux: vblank events only at real vblanks; with VRR they
//                    come at the variable frame starts, drm_vblank.c drm_crtc_send_vblank_event stamps the event with
//                    the last vblank's count and time)
//   1 fixed tick     a call every tick (the panel's shortest frame), on a free-running grid that never looks at the
//                    frames: a flip's frame can start anywhere between two calls (up to a tick off the hardware)
//   2 frame + tick   a call at each frame, and a tick whenever none came for a tick (two calls can be very close)
//   3 frame-locked   (vrrpace candidate) the tick grid is re-anchored at each frame start: a frame start gets a call
//                    unless one went out less than half a tick before it, and an idle panel gets the steady tick
//                    counted from its last frame start (plus a grace so a frame due at the tick wins over the tick)
#pragma once
#include <stdint.h>
#include <stddef.h>
#ifndef KERNEL
#include <stdio.h>   // snprintf (the kext has the kernel's)
#endif

namespace intelxevbl {

enum Mode : uint32_t { kPerFrame = 0, kTick = 1, kFrameOrTick = 2, kFrameLocked = 3, kModes = 4 };

// a tick may go out this early (timer slop; the same 100 us vblFireVrr always allowed)
constexpr uint32_t kEarlyUs = 100;
// mode 3: a tick waits this long past the frame start the tick predicts, so the frame's own call goes first
constexpr uint32_t kGraceUs = 300;
// ages of the last frame start above this are not counted (the 7 Dec capture read 70 s: a frame start from before VRR)
constexpr uint32_t kAgeMaxUs = 1000000;

static inline int32_t since(uint32_t now, uint32_t then) { return (int32_t)(now - then); }   // counter wraps at 2^32

// The VBL thread's clock (fFlipLock / VBL thread only).
struct Clock {
	uint32_t lastCbUs;    // modes 1/2: the grid point of the last call (mode 2: its time); mode 3: unused
	uint32_t nextUs;      // mode 3: the next tick
	uint32_t lastCallUs;  // when the clients were last called (any mode)
	bool called;          // lastCallUs is valid
};

// Counters for debug.intelxefb_pacing (written on the VBL thread only; read without a lock, diagnostics).
enum { kIvBuckets = 6 };
static inline int ivBucket(uint32_t us)   // client call intervals: <2, 2-5, 5-6, 6-12, 12-25, >= 25 ms
{
	return us < 2000 ? 0 : us < 5000 ? 1 : us < 6000 ? 2 : us < 12000 ? 3 : us < 25000 ? 4 : 5;
}
static inline const char *ivBucketName(int i)
{
	static const char *const n[kIvBuckets] = { "<2", "2-5", "5-6", "6-12", "12-25", ">=25" };
	return i >= 0 && i < kIvBuckets ? n[i] : "?";
}

// events per second on the display's microsecond counter: the last complete second and the busiest one
struct PerSecond {
	uint32_t startUs, cur, last, best;
	bool on;
	void add(uint32_t now) {
		if (!on) { on = true; startUs = now; cur = 0; }
		else if ((uint32_t)(now - startUs) >= 1000000u) {
			const uint32_t gone = (uint32_t)(now - startUs) / 1000000u;
			last = gone == 1 ? cur : 0;                 // a second (or more) with nothing in it ended last
			if (cur > best) best = cur;
			startUs += gone * 1000000u; cur = 0;
		}
		cur++;
	}
};

struct Stats {
	uint32_t fromFrame, fromTick, frameSkipped;   // calls at a frame start, calls at a tick, frame starts given none
	uint32_t ivN, ivMin, ivMax; uint64_t ivSum;   // intervals between calls (us)
	uint32_t iv[kIvBuckets];
	uint32_t ageN, ageMax; uint64_t ageSum;       // at each call: us since the last frame start (FRMTMSTMP)
	uint32_t ageHalf;                             // calls more than half a tick after the last frame start
	uint32_t ageStale;                            // calls with no frame start in the last second (not in the ages)
	PerSecond calls, frames, flips;
	void call(uint32_t now, uint32_t lastCallUs, bool hadLast, uint32_t ageUs, uint32_t tick, bool fromHw) {
		(fromHw ? fromFrame : fromTick)++;
		if (hadLast) {
			const uint32_t d = now - lastCallUs;
			if (!ivN || d < ivMin) ivMin = d;
			if (d > ivMax) ivMax = d;
			ivN++; ivSum += d; iv[ivBucket(d)]++;
		}
		if (ageUs <= kAgeMaxUs) {   // a frame start older than a second is no vblank phase (VRR just came on, a stall)
			ageN++; ageSum += ageUs; if (ageUs > ageMax) ageMax = ageUs;
			if (ageUs > tick / 2) ageHalf++;
		} else ageStale++;
		calls.add(now);
	}
	uint32_t ivAvg() const { return ivN ? (uint32_t)(ivSum / ivN) : 0; }
	uint32_t ageAvg() const { return ageN ? (uint32_t)(ageSum / ageN) : 0; }
};

// One run of the VBL thread under VRR: call the clients now? now = TIMESTAMP_CTR, hw = a frame started since the last
// run, frameUs = the last frame start (FRMTMSTMP), tick = the tick in us (debug.intelxefb_vrr_tick_us or vmin).
inline bool decide(uint32_t mode, Clock &c, uint32_t now, bool hw, uint32_t frameUs, uint32_t tick, bool *fromHw)
{
	bool cb = false, f = false;
	switch (mode) {
	case kPerFrame:
		cb = f = hw;
		if (cb) c.lastCbUs = now;
		break;
	case kTick: {
		const bool due = since(now, c.lastCbUs) >= (int32_t)tick - (int32_t)kEarlyUs;
		cb = due; f = false;
		if (cb) { c.lastCbUs += tick; if (since(now, c.lastCbUs) > (int32_t)tick) c.lastCbUs = now; }
		break;
	}
	default: {   // kFrameOrTick, and any larger value (vblFireVrr always read those as 2)
		const bool due = since(now, c.lastCbUs) >= (int32_t)tick - (int32_t)kEarlyUs;
		cb = hw || due; f = hw;
		if (cb) c.lastCbUs = now;
		break;
	}
	case kFrameLocked:
		if (hw) {
			// the grid follows the hardware: the next tick is a tick after this frame start (and the grace)
			c.nextUs = frameUs + tick + kGraceUs;
			cb = f = !c.called || since(now, c.lastCallUs) >= (int32_t)(tick / 2);
		} else if (since(now, c.nextUs) >= -(int32_t)kEarlyUs) {
			cb = true;
			c.nextUs += tick;
			if (since(now, c.nextUs) > 0) c.nextUs = now + tick;   // fell behind (a long stall): start over from now
		}
		break;
	}
	if (fromHw) *fromHw = f;
	return cb;
}

// The clients were just called (after decide said so): count it and remember when.
inline void called(Clock &c, Stats &s, uint32_t now, uint32_t frameUs, uint32_t tick, bool fromHw)
{
	const int32_t age = since(now, frameUs);
	s.call(now, c.lastCallUs, c.called, age > 0 ? (uint32_t)age : 0, tick, fromHw);
	c.lastCallUs = now; c.called = true;
}

// When the next tick is due (for the timer's wake-up), or false when the mode has none (0: frames only).
inline bool nextTick(uint32_t mode, const Clock &c, uint32_t tick, uint32_t *atUs)
{
	switch (mode) {
	case kPerFrame: return false;
	case kFrameLocked: *atUs = c.nextUs; return true;
	default: *atUs = c.lastCbUs + tick; return true;
	}
}

// Start (VRR switched on): the grid begins now.
inline void reset(Clock &c, uint32_t now, uint32_t tick)
{
	c.lastCbUs = now; c.nextUs = now + tick; c.lastCallUs = now; c.called = false;
}

// debug.intelxefb_vrr_stamp: which frames get a VRR time stamp (IOAccelDisplayPipe::reportVRRStampInfo).
// What happens to one (KDK 26.7.1 IOAcceleratorFamily2, macOS 27 x86_64 IOAccelerator / IOPresentment / CoreDisplay /
// SkyLight): report_vrr_timestamp_gated sends it to user space as notification type 4 (async args 4, 6, 7 = fields 0-2,
// 9 and 10 = fields 3 and 4); IOPresentment's VRR block forwards fields 0-2 only (kIOPresentmentEventUpdateVRRTimeStamps:
// [8] frame start, [10] earliest next, [11] latest next); CoreDisplay sets its VBL info to (frame start, earliest - start)
// (Display::SetVBLInfo, what MPGetNextWakeupTime schedules WindowServer by) and calls SkyLight's VRR callback, which
// SkyLight registers with the same display_present_handler as transaction completions: an event with present time 0 and
// a present id CoreDisplay never writes in that branch. So fields 3 and 4 are never read, and each stamp also passes
// through WindowServer's present matching.
//   0 none           no stamps: CoreDisplay keeps its VBL info from transaction completions and IOFramebuffer
//   1 every frame    a stamp at each frame start, before the completion of the flip that latched there (until vrrpace)
//   2 flip frames    a stamp only for a frame a flip landed on, after that flip's completion (one stamp per flip)
//   3 accel only     as 1, but marked for NMXAccel only (6 words, word 5 bit 0): it keeps them for the transaction
//                    completions (debug.nmxaccel_vrr_txn, nmx_vrr_txn.h) and reports none to the display pipe; an
//                    NMXAccel without vrrpace ignores the mark and reports them (= mode 1)
// debug.intelxefb_vrr_stamp_late=1 moves mode 1's stamp after the completion (it changed nothing on the B580, 7 Dec).
enum StampMode : int { kStampNone = 0, kStampFrame = 1, kStampFlip = 2, kStampAccelOnly = 3 };
// Before the flip completion of this VBL run: send the stamp of a frame that just started now?
inline bool stampEarly(int mode, int late, bool hw) { return (mode == kStampFrame || mode == kStampAccelOnly) && hw && !late; }
// Does the display pipe (CoreDisplay) see the stamp, or only NMXAccel?
inline bool stampToPipe(int mode) { return mode != kStampAccelOnly; }
// After it: send it now? landed = this run completed a flip (it latched at this frame start).
inline bool stampAfter(int mode, int late, bool hw, bool landed)
{
	if (!hw) return false;
	if (mode == kStampFrame || mode == kStampAccelOnly) return late != 0;
	return mode == kStampFlip && landed;
}

static inline const char *modeName(uint32_t mode)
{
	switch (mode) {
	case kPerFrame:    return "per frame";
	case kTick:        return "fixed tick";
	case kFrameLocked: return "frame-locked tick";
	default:           return "frame + tick";
	}
}

// What the display pipe hands CoreDisplay with each VBL call as the next vblank: the call's time plus
// IOFBCurrentPixelCount / IOFBCurrentPixelClock (IOAccelDisplayPipe::displayModeDidChange), in us; 0 if unknown.
static inline uint32_t pipePeriodUs(uint64_t pixelCount, uint64_t pixelClock)
{
	if (!pixelCount || !pixelClock || pixelCount > (~0ull / 1000000ull)) return 0;
	const uint64_t us = pixelCount * 1000000ull / pixelClock;
	return us > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)us;
}

// The lines debug.intelxefb_pacing adds under VRR. Returns the length written (at most n - 1).
struct Report {
	uint32_t mode, tickUs, vminUs, vmaxUs;
	uint32_t pipePeriodUs;        // pipePeriodUs() of the framebuffer's properties now
	uint32_t stamps, stampsLate;  // VRR time stamps sent to the display pipe, those sent after the flip's completion
	int stampLate;                // debug.intelxefb_vrr_stamp_late
	int stampMode;                // debug.intelxefb_vrr_stamp
	uint32_t stampsSkipped;       // frame starts that got no stamp (modes 0 and 2)
	const Stats *s;
};
static inline int format(char *b, size_t n, const Report &r)
{
	if (!n) return 0;
	b[0] = 0;
	size_t at = 0;
	auto put = [&](int v) { if (v > 0) at += (size_t)v; if (at >= n) at = n - 1; };
	const Stats &s = *r.s;
	put(snprintf(b + at, n - at, "vrr vbl: mode %u (%s), tick %u us, frames %u-%u us; calls %u at a frame start, %u at a tick, "
	       "frame starts without a call %u\n", r.mode, modeName(r.mode), r.tickUs, r.vminUs, r.vmaxUs, s.fromFrame, s.fromTick, s.frameSkipped));
	put(snprintf(b + at, n - at, "vrr vbl intervals: %u, avg %u us, min %u us, max %u us;", s.ivN, s.ivAvg(), s.ivN ? s.ivMin : 0, s.ivMax));
	for (int i = 0; i < kIvBuckets; i++) put(snprintf(b + at, n - at, " %s ms %u", ivBucketName(i), s.iv[i]));
	put(snprintf(b + at, n - at, "\nvrr vbl age (call - last frame start): avg %u us, max %u us, %u calls more than half a tick after it, "
	       "%u with none in the last second\n", s.ageAvg(), s.ageMax, s.ageHalf, s.ageStale));
	put(snprintf(b + at, n - at, "per second (last / busiest): vbl calls %u / %u, panel frames %u / %u, flips %u / %u\n",
	       s.calls.last, s.calls.best, s.frames.last, s.frames.best, s.flips.last, s.flips.best));
	put(snprintf(b + at, n - at, "display pipe's next-vblank period (IOFBCurrentPixelCount / IOFBCurrentPixelClock): %u us; "
	       "vrr stamps %u (%u after the flip's completion, stamp_late %d), stamp mode %d, frame starts without a stamp %u",
	       r.pipePeriodUs, r.stamps, r.stampsLate, r.stampLate, r.stampMode, r.stampsSkipped));
	return (int)at;
}

}  // namespace intelxevbl
