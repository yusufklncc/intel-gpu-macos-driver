// SPDX-License-Identifier: MIT
// vrrpace: the Adaptive-Sync words of a display-pipe transaction's completion, as Apple's drivers fill them
// (debug.nmxaccel_vrr_txn). Kernel (nvrm-accel.cpp, NVDisplayPipe::isTransactionComplete) and host test
// (tests/nmx_vrr_txn_test.cpp) share it; no kernel headers.
//
// IOAccelDisplayPipe::sendNotification (KDK 26.7.1 IOAcceleratorFamily2) sends a completed transaction to WindowServer
// as eleven 64-bit async words starting at the transaction's +0x158: word 2 (+0x168) the processed time, word 3
// (+0x170) the completion time (completeTransaction stores mach_absolute_time() there only if it is still 0), words 4-7
// (+0x178 .. +0x190) nothing the family writes, word 8 the type (1). The macOS 27 user side passes words 4-7 on
// (IOAccelerator's notify callback, IOPresentment's kIOPresentmentEventTransactionPerformed [8]-[11]) and CoreDisplay's
// TransactionPerformed handler reads them exactly as it reads a VRR time stamp ([8] the frame start, [10] the earliest
// next frame, [11] the latest): Display::SetVBLInfo(frame start, earliest - start), then SkyLight's perform callback,
// whose present time is word 3. With the words left 0 every completion sets CoreDisplay's VBL info to (0, 0), and
// MPGetNextWakeupTime falls back to IOFramebuffer's shared-page vblTime/vblDelta.
//   debug.nmxaccel_vrr_txn 0 (default): as before, nothing written
//   1: words 4, 6, 7 = the last VRR time stamp IntelXeFB gave for the head (frame start, earliest, latest next frame)
//   2: as 1, and word 3 = that frame start (the frame the flip landed on) instead of the time of the completion
#pragma once
#include <stdint.h>
#include <string.h>

namespace nmxvrr {

constexpr unsigned kTxnCompletion = 0x170, kTxnFrameStart = 0x178, kTxnEarliest = 0x188, kTxnLatest = 0x190;
constexpr unsigned kTxnNeed = 0x198;   // bytes of the transaction these words lie in

struct Stamp { uint64_t start, earliest, latest; };

// Write the words of `mode` into a completing transaction `txn` (at least kTxnNeed bytes). The stamp must be newer than
// maxAge (mach units) at `now`: a stamp from before the panel went idle says nothing about this frame. Returns whether
// anything was written.
inline bool fill(uint8_t *txn, const Stamp &s, int mode, uint64_t now, uint64_t maxAge)
{
	if (mode <= 0 || !txn || !s.start || s.earliest < s.start || s.latest < s.earliest) return false;
	if (now > s.start && now - s.start > maxAge) return false;
	memcpy(txn + kTxnFrameStart, &s.start, 8);
	memcpy(txn + kTxnEarliest, &s.earliest, 8);
	memcpy(txn + kTxnLatest, &s.latest, 8);
	if (mode >= 2) memcpy(txn + kTxnCompletion, &s.start, 8);
	return true;
}

// IntelXeFB's stamp call (nmxVrrStamp, n words): n >= 6 with word 5 bit 0 = for the accelerator only (debug.intelxefb_vrr_stamp
// 3: CoreDisplay gets no stamp event, the transactions still carry the frame's times).
constexpr uint64_t kStampRememberOnly = 1;
inline bool reportToPipe(const uint64_t *info, unsigned n) { return !(n >= 6 && (info[5] & kStampRememberOnly)); }

}  // namespace nmxvrr
