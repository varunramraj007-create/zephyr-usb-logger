/* spsc_ring.c - see spsc_ring.h for the contract. */
#include "spsc_ring.h"

/*
 * Memory ordering, in one sentence per side:
 *  - the producer writes the slot, then publishes it with a release store of
 *    head; the consumer's acquire load of head therefore sees the slot data.
 *  - the consumer finishes with the slot, then frees it with a release store
 *    of tail; the producer's acquire load of tail therefore never reuses a
 *    slot the consumer is still reading.
 * Each side loads its own index relaxed, because only it ever writes it.
 */

static inline uint8_t *slot_at(const struct spsc_ring *r, uint32_t index)
{
	return r->storage + (size_t)(index & (r->capacity - 1u)) * r->slot_size;
}

bool spsc_ring_init(struct spsc_ring *r, void *storage, size_t slot_size, uint32_t capacity)
{
	if (r == NULL || storage == NULL || slot_size == 0u || capacity < 2u ||
	    (capacity & (capacity - 1u)) != 0u) {
		return false;
	}
	r->storage = storage;
	r->slot_size = slot_size;
	r->capacity = capacity;
	atomic_init(&r->head, 0u);
	atomic_init(&r->tail, 0u);
	return true;
}

void *spsc_ring_reserve(struct spsc_ring *r)
{
	uint32_t head = atomic_load_explicit(&r->head, memory_order_relaxed);
	uint32_t tail = atomic_load_explicit(&r->tail, memory_order_acquire);

	if ((uint32_t)(head - tail) >= r->capacity) {
		return NULL;
	}
	return slot_at(r, head);
}

void spsc_ring_commit(struct spsc_ring *r)
{
	uint32_t head = atomic_load_explicit(&r->head, memory_order_relaxed);

	atomic_store_explicit(&r->head, head + 1u, memory_order_release);
}

const void *spsc_ring_peek(struct spsc_ring *r)
{
	uint32_t tail = atomic_load_explicit(&r->tail, memory_order_relaxed);
	uint32_t head = atomic_load_explicit(&r->head, memory_order_acquire);

	if (head == tail) {
		return NULL;
	}
	return slot_at(r, tail);
}

void spsc_ring_release(struct spsc_ring *r)
{
	uint32_t tail = atomic_load_explicit(&r->tail, memory_order_relaxed);

	atomic_store_explicit(&r->tail, tail + 1u, memory_order_release);
}

uint32_t spsc_ring_count(struct spsc_ring *r)
{
	uint32_t tail = atomic_load_explicit(&r->tail, memory_order_acquire);
	uint32_t head = atomic_load_explicit(&r->head, memory_order_acquire);

	return head - tail;
}

void spsc_ring_drain(struct spsc_ring *r)
{
	uint32_t head = atomic_load_explicit(&r->head, memory_order_acquire);

	atomic_store_explicit(&r->tail, head, memory_order_release);
}
