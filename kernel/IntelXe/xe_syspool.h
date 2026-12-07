// SPDX-License-Identifier: MIT
// Wired + pre-DMA-mapped system-memory BO pool for integrated Xe GPUs (LNL, !hasVram), analogous to Linux ttm_pool.
// Header-only and IOKit-free so all LRU/expiry/budget invariants are unit-tested on the host (tests/syspool_test.cpp).
//
// Invariant:
//   - Only clean GPU-only system BOs (!cpuTouched, retainCount == 1, size in [kMinBytes, kMaxBytes]) enter the pool.
//   - Every entry already passed flushRange() on birth and had no CPU writes since, so no dirty CPU cache lines exist;
//     the caller zeroes recycled entries via non-temporal streaming stores (movnti + sfence) before handing them to any
//     client (zero cross-process data leak, zero XNU wire/unwire, zero IODMACommand map/unmap, zero clflush storm).
//   - Discrete GPUs (BMG) never touch this pool.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace xesyspool {

constexpr uint32_t kMaxSlots = 64u;
constexpr uint64_t kMaxBytes = 256ull << 20;   // 256 MiB cap (<0.8% of 32 GiB LPDDR5X)
constexpr uint64_t kMinBytes = 64ull << 10;    // 64 KiB
constexpr uint64_t kMaxOneBytes = 64ull << 20; // 64 MiB
constexpr uint64_t kIdleNs = 8000000000ull;    // 8 s idle expiry

template <typename Payload>
struct Entry {
	uint64_t size;
	uint64_t usedNs;
	Payload payload;
};

template <typename Payload>
struct Table {
	Entry<Payload> slots[kMaxSlots];
	uint32_t count;
	uint64_t bytes;
	uint32_t maxSlots;
	uint64_t maxBytes;
	uint64_t idleNs;
	uint64_t hits, misses, parked, evicted, drained;
	uint64_t hitBytes, missBytes;
};

template <typename Payload>
static inline void init(Table<Payload> *t)
{
	memset(t, 0, sizeof(*t));
	t->maxSlots = kMaxSlots;
	t->maxBytes = kMaxBytes;
	t->idleNs = kIdleNs;
}

static inline bool eligibleSize(uint64_t size)
{
	return size >= kMinBytes && size <= kMaxOneBytes && (size & 0xFFFull) == 0;
}

template <typename Payload>
static inline void removeAt(Table<Payload> *t, uint32_t idx,
                            Entry<Payload> *dead, uint32_t *nd, uint32_t maxDead)
{
	Entry<Payload> e = t->slots[idx];
	t->bytes = (t->bytes >= e.size) ? (t->bytes - e.size) : 0;
	t->count--;
	if (idx < t->count) t->slots[idx] = t->slots[t->count];
	memset(&t->slots[t->count], 0, sizeof(t->slots[t->count]));
	if (dead && nd && *nd < maxDead) dead[(*nd)++] = e;
}

template <typename Payload>
static inline void sweep(Table<Payload> *t, uint64_t nowNs,
                         Entry<Payload> *dead, uint32_t *nd, uint32_t maxDead)
{
	uint32_t i = 0;
	while (i < t->count) {
		if (nowNs > t->slots[i].usedNs && (nowNs - t->slots[i].usedNs) > t->idleNs) {
			if (dead && nd && *nd >= maxDead) break;
			removeAt(t, i, dead, nd, maxDead);
			t->evicted++;
			continue;
		}
		i++;
	}
}

// LIFO exact-size pop (keeps hot buffers warm); sweeps expired non-matching entries in the same pass.
template <typename Payload>
static inline bool take(Table<Payload> *t, uint64_t size, uint64_t nowNs,
                        Entry<Payload> *out, Entry<Payload> *dead, uint32_t *nd, uint32_t maxDead)
{
	int best = -1;
	uint32_t i = 0;
	while (i < t->count) {
		Entry<Payload> *e = &t->slots[i];
		const bool match = (e->size == size);
		if (!match && nowNs > e->usedNs && (nowNs - e->usedNs) > t->idleNs) {
			if (!dead || !nd || *nd < maxDead) {
				if (best == (int)(t->count - 1)) best = (int)i;
				removeAt(t, i, dead, nd, maxDead);
				t->evicted++;
				continue;
			}
		}
		if (match && (best < 0 || e->usedNs >= t->slots[best].usedNs)) best = (int)i;
		i++;
	}
	if (best >= 0) {
		*out = t->slots[best];
		t->bytes = (t->bytes >= out->size) ? (t->bytes - out->size) : 0;
		t->count--;
		if ((uint32_t)best < t->count) t->slots[best] = t->slots[t->count];
		memset(&t->slots[t->count], 0, sizeof(t->slots[t->count]));
		t->hits++;
		t->hitBytes += size;
		return true;
	}
	t->misses++;
	t->missBytes += size;
	return false;
}

template <typename Payload>
static inline bool put(Table<Payload> *t, uint64_t size, const Payload &payload, uint64_t nowNs,
                       Entry<Payload> *dead, uint32_t *nd, uint32_t maxDead)
{
	sweep(t, nowNs, dead, nd, maxDead);
	if (!eligibleSize(size) || !t->maxSlots || size > t->maxBytes) return false;
	while (t->count >= t->maxSlots || t->bytes + size > t->maxBytes) {
		if (!t->count || (dead && nd && *nd >= maxDead)) return false;
		uint32_t lru = 0;
		for (uint32_t i = 1; i < t->count; i++)
			if (t->slots[i].usedNs < t->slots[lru].usedNs) lru = i;
		removeAt(t, lru, dead, nd, maxDead);
		t->evicted++;
	}
	Entry<Payload> &slot = t->slots[t->count++];
	slot.size = size;
	slot.usedNs = nowNs;
	slot.payload = payload;
	t->bytes += size;
	t->parked++;
	return true;
}

template <typename Payload>
static inline uint32_t drainAll(Table<Payload> *t, Entry<Payload> *dead, uint32_t *nd, uint32_t maxDead)
{
	uint32_t removed = 0;
	while (t->count) {
		if (dead && nd && *nd >= maxDead) break;
		removeAt(t, t->count - 1, dead, nd, maxDead);
		t->drained++;
		removed++;
	}
	return removed;
}

}   // namespace xesyspool
