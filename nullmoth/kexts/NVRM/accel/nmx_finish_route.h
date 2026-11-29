/*
 * NMXAccel (kexts/NVRM/accel, PolyForm Noncommercial 1.0.0 with the rest of this directory): where IntelXeFB's flip
 * completion (nmxFlipDone) finishes its frame, for debug.nmxaccel_finish_direct (presentcost). Plain data, so the rule
 * can be checked off the machine (tests/nmx_finish_route_test.cpp).
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 *
 * A frame on the panel completes its transaction (nmxFinish -> signalTransactionInterrupt), after which WindowServer may
 * present the next one. Until presentcost that always ran on the present worker: nmxFlipDone, on IntelXeFB's VBL thread,
 * only handed it over (thread_call_enter), and the worker's wake-up was a fixed cost of every frame between the vblank
 * and the next present (the "finish" stage of debug.nmxaccel_present_us). Direct (knob 1), the VBL thread finishes the
 * frame itself, but only where nothing can make it wait:
 *  - the flip is on the panel (status 0), not late, aborted or stopped (those may come from IntelXe.kext's work loop
 *    under its display lock: powerEvent, or IntelXeFB's stop), and it is a flip to a slot (kind 2), not a home after a
 *    copied frame (a frame that took the copy path may be followed by another copied one, which would copy on this thread
 *    if the family presented it from inside signalTransactionInterrupt);
 *  - no frame is queued behind it: with one, the worker stays busy and a present from inside signalTransactionInterrupt
 *    would wait up to a refresh and a quarter for it, on the thread that times vblanks. The check and the worker's
 *    release are under one hold of gNmxAsLock, so no frame can queue between them.
 * Everything else goes to the worker as before.
 */
#pragma once

enum NmxFinishRoute { kNmxFinIgnore = 0, kNmxFinWorker = 1, kNmxFinDirect = 2 };

// mine: the completion is for the flip in flight (its cookie); status: IntelXeFB's (0 on the panel, -1 late, -2 aborted,
// -3 stopped); kind: 2 flip, 3 home; queued: a frame waits behind it; knob: debug.nmxaccel_finish_direct
static inline NmxFinishRoute nmxFinishRoute(bool mine, int status, int kind, bool queued, int knob)
{
    if (!mine) return kNmxFinIgnore;   // stale: the lost-completion guard finished it already
    if (knob == 1 && status == 0 && kind == 2 && !queued) return kNmxFinDirect;
    return kNmxFinWorker;
}
