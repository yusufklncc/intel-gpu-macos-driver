// SPDX-License-Identifier: MIT
// catdiag (diagnostic build, 17 Nov): the event timeline the CAT-fault dump prints (xe_core.cpp diagTimeline), the pure
// parts, so that tests/catdiag_test.cpp builds them on the host.
//
// After tlblite (0.1.8) a GuC MEMORY_CAT_ERROR (type 0x1) on a Geekbench OpenCL render context is rare (3 in 30 runs,
// Safari's WebKit GPU process running work on the render engine too), and the dumps show no HEAVY invalidation near it:
// the last PPGTT invalidation 3-641 ms before, page tables equal to their shadow, the fault register not valid. This
// records what else the driver did around the error, each event a fixed-size record in a ring:
//  - every TLB invalidation (PPGTT range or full, GGTT; LITE/HEAVY, FLUSH_CACHE; issue time, and the time the primary
//    GuC answered it: XeDiagTlbDone), as uptrdiag v4 (9523feb, not merged) did;
//  - GGTT invalidations through MMIO (no GuC);
//  - SLPC min/max requests, with what asked for them (display boost lease or dispadapt step, slpc_boost, knobs, bring-up);
//  - copy-engine clears (MEM_SET) of fresh VRAM, BOs freed with their clear still pending, and that VRAM going back;
//  - GuC schedule enable/disable, context register/deregister and policy H2Gs, their G2H answers, and the CAT and
//    context-reset G2Hs.
// Writers: one atomic increment, a compare-and-swap that claims the record's sequence word, plain stores, and the sequence
// word written last (seqlock style); they never wait, fault or allocate, from any context (the G2H reader and the H2G
// writer included). A writer that finds its slot claimed by another one a whole ring ahead (preempted mid-write) drops
// its record (counted) rather than wait. The reader (the dump) copies a record and keeps it only when its sequence word
// is the same before and after.
#pragma once
#include <stdint.h>

struct XeDiagEv {
	uint64_t ns;           // when (nowNs)
	uint64_t a, b, x;      // per kind (xe_core.cpp diagPrint)
	uint32_t c, d, e;
	int32_t pid;           // the issuing process (0: a kernel thread)
	uint16_t kind, flags;
	uint32_t seq;          // ring index + 1 once written; kXeDiagBusy while being written, 0 never written
};
static constexpr uint32_t kXeDiagBusy = ~0u;

// A ring of 2^k records. next counts every record ever put; record i lives at ev[i & mask].
struct XeDiagRing {
	uint32_t next;
	uint32_t mask;
	XeDiagEv *ev;
	uint32_t dropped;      // records not written: their slot was being written by another writer
};

static inline void xeDiagPut(XeDiagRing &r, const XeDiagEv &v) {
	const uint32_t i = __atomic_fetch_add(&r.next, 1u, __ATOMIC_RELAXED);
	XeDiagEv &d = r.ev[i & r.mask];
	uint32_t old = __atomic_load_n(&d.seq, __ATOMIC_RELAXED);
	if (old == kXeDiagBusy ||
		!__atomic_compare_exchange_n(&d.seq, &old, kXeDiagBusy, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
		__atomic_fetch_add(&r.dropped, 1u, __ATOMIC_RELAXED);
		return;
	}
	__atomic_thread_fence(__ATOMIC_RELEASE);
	d.ns = v.ns;
	d.a = v.a;
	d.b = v.b;
	d.x = v.x;
	d.c = v.c;
	d.d = v.d;
	d.e = v.e;
	d.pid = v.pid;
	d.kind = v.kind;
	d.flags = v.flags;
	__atomic_store_n(&d.seq, i + 1, __ATOMIC_RELEASE);
}

// Record i, if it is still in the ring and was not being rewritten while copied.
static inline bool xeDiagGet(const XeDiagRing &r, uint32_t i, XeDiagEv *o) {
	const XeDiagEv &d = r.ev[i & r.mask];
	const uint32_t s = __atomic_load_n(&d.seq, __ATOMIC_ACQUIRE);
	if (s != i + 1) return false;
	o->ns = d.ns;
	o->a = d.a;
	o->b = d.b;
	o->x = d.x;
	o->c = d.c;
	o->d = d.d;
	o->e = d.e;
	o->pid = d.pid;
	o->kind = d.kind;
	o->flags = d.flags;
	__atomic_thread_fence(__ATOMIC_ACQUIRE);
	o->seq = s;
	return __atomic_load_n(&d.seq, __ATOMIC_RELAXED) == s;
}

static inline uint32_t xeDiagHead(const XeDiagRing &r) { return __atomic_load_n(&r.next, __ATOMIC_ACQUIRE); }
static inline uint32_t xeDiagOldest(const XeDiagRing &r, uint32_t head) {
	return head > r.mask + 1 ? head - (r.mask + 1) : 0;
}

// The first index of [oldest, head) from which on the records are at or after lo: walks back from the newest and
// stops at the first record before lo (or one no longer readable). Records are put in time order up to the few
// microseconds two CPUs can race by, which only moves the edge of the window.
static inline uint32_t xeDiagFrom(const XeDiagRing &r, uint32_t head, uint64_t lo) {
	const uint32_t old = xeDiagOldest(r, head);
	uint32_t i = head;
	XeDiagEv e;
	while (i > old && xeDiagGet(r, i - 1, &e) && e.ns >= lo) i--;
	return i;
}

// The index of the n-th newest record of [oldest, head) that match(e) accepts, or head when there is none; with fewer
// than n matching, the oldest matching one.
template <typename M> static inline uint32_t xeDiagLastN(const XeDiagRing &r, uint32_t head, uint32_t n, M match) {
	const uint32_t old = xeDiagOldest(r, head);
	uint32_t at = head, found = 0;
	XeDiagEv e;
	for (uint32_t i = head; i > old && found < n; i--)
		if (xeDiagGet(r, i - 1, &e) && match(e)) {
			at = i - 1;
			found++;
		}
	return at;
}

// A merge of up to kXeDiagMaxRings rings over [from[k], to[k]) each, in time order (ties: the lower ring first).
static constexpr uint32_t kXeDiagMaxRings = 5;   // catpatch: 5 (direct-submission ring); WAS 4
struct XeDiagMerge {
	const XeDiagRing *r[kXeDiagMaxRings];
	uint32_t i[kXeDiagMaxRings], to[kXeDiagMaxRings];
	XeDiagEv cur[kXeDiagMaxRings];
	bool have[kXeDiagMaxRings];
	uint32_t n;
};
static inline void xeDiagMergeAdvance(XeDiagMerge &m, uint32_t k) {
	m.have[k] = false;
	while (m.i[k] != m.to[k] && (int32_t)(m.to[k] - m.i[k]) > 0) {
		if (xeDiagGet(*m.r[k], m.i[k]++, &m.cur[k])) {
			m.have[k] = true;
			return;
		}
	}
}
static inline void xeDiagMergeInit(XeDiagMerge &m, const XeDiagRing *const *rings, const uint32_t *from,
	const uint32_t *to, uint32_t n) {
	m.n = n > kXeDiagMaxRings ? kXeDiagMaxRings : n;
	for (uint32_t k = 0; k < m.n; k++) {
		m.r[k] = rings[k];
		m.i[k] = from[k];
		m.to[k] = to[k];
		xeDiagMergeAdvance(m, k);
	}
}
// The next record in time order and its ring; false when all are done.
static inline bool xeDiagMergeNext(XeDiagMerge &m, XeDiagEv *e, uint32_t *ring) {
	int best = -1;
	for (uint32_t k = 0; k < m.n; k++)
		if (m.have[k] && (best < 0 || m.cur[k].ns < m.cur[best].ns)) best = (int)k;
	if (best < 0) return false;
	*e = m.cur[best];
	*ring = (uint32_t)best;
	xeDiagMergeAdvance(m, (uint32_t)best);
	return true;
}

// TLB_INVALIDATION_DONE times by seqno (the primary GuC's G2H reader, the only writer). A DONE for seqno s completes
// every invalidation up to s (xe_tlb_inval_done_handler: they complete in order), so each of (prev, s] gets its time;
// at most the table's size of them.
struct XeDiagTlbDone { uint32_t seq; uint64_t ns; };
static inline void xeDiagTlbDoneMark(XeDiagTlbDone *t, uint32_t size, uint32_t prev, uint32_t done, uint64_t ns) {
	uint32_t k = done - prev;
	if ((int32_t)k <= 0) return;
	if (k > size) k = size;
	for (uint32_t s = done - k + 1;; s++) {
		XeDiagTlbDone &d = t[s & (size - 1)];
		__atomic_store_n(&d.seq, 0u, __ATOMIC_RELAXED);
		__atomic_thread_fence(__ATOMIC_RELEASE);
		__atomic_store_n(&d.ns, ns, __ATOMIC_RELAXED);
		__atomic_store_n(&d.seq, s, __ATOMIC_RELEASE);
		if (s == done) break;
	}
}
// When seqno s was answered; 0: not (yet), or no longer in the table.
static inline uint64_t xeDiagTlbDoneAt(const XeDiagTlbDone *t, uint32_t size, uint32_t s) {
	const XeDiagTlbDone &d = t[s & (size - 1)];
	if (__atomic_load_n(&d.seq, __ATOMIC_ACQUIRE) != s) return 0;
	const uint64_t ns = __atomic_load_n(&d.ns, __ATOMIC_RELAXED);
	__atomic_thread_fence(__ATOMIC_ACQUIRE);
	return __atomic_load_n(&d.seq, __ATOMIC_RELAXED) == s ? ns : 0;
}

// The GuC TLB_INVALIDATION operation dword (xe_guc_tlb_inval.c MAKE_INVAL_OP: type in bits 7:0, mode in 11:8, HEAVY 0
// and LITE 1, FLUSH_CACHE bit 31), as the timeline prints it: "PPGTT-FULL HEAVY+FLUSH".
static inline const char *xeDiagTlbType(uint32_t op) {
	switch (op & 0xff) {
		case 0: return "PPGTT-FULL";
		case 1: return "PPGTT";
		case 3: return "GGTT";
		default: return "type?";
	}
}
static inline const char *xeDiagTlbMode(uint32_t op) {
	const uint32_t mode = op >> 8 & 0xf;
	const bool flush = (op >> 31) != 0;
	if (mode == 0) return flush ? "HEAVY+FLUSH" : "HEAVY";
	if (mode == 1) return flush ? "LITE+FLUSH" : "LITE";
	return flush ? "mode?+FLUSH" : "mode?";
}

// t relative to ref in microseconds, rounded toward zero (negative: before the reference).
static inline int64_t xeDiagRelUs(uint64_t t, uint64_t ref) {
	return t >= ref ? (int64_t)((t - ref) / 1000) : -(int64_t)((ref - t) / 1000);
}
