/*
 * spsc_ring.h - lock-free single-producer / single-consumer ring of fixed-size slots.
 *
 * Used twice with the same code:
 *   firmware: producer = DMA interrupt, consumer = USB thread
 *   host:     producer = libusb event thread, consumer = writer/plot thread
 *
 * The producer reserves a slot, fills it in place and commits it; the
 * consumer peeks the oldest slot, uses it in place and releases it. No
 * copies, no locks. head and tail are free-running 32-bit counters, so the
 * fill level is simply head - tail (unsigned wrap-around is well defined).
 *
 * Exactly one thread/context may call the producer functions and exactly one
 * may call the consumer functions. spsc_ring_count() may be called by either.
 */
#ifndef SPSC_RING_H
#define SPSC_RING_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct spsc_ring {
	uint8_t *storage;
	size_t slot_size;
	uint32_t capacity;     /* power of two */
	/* Exactly 32 bits on every target, so the laptop tests exercise the
	 * same wrap-around as the Cortex-M3 (uint_fast32_t is 64-bit on x86-64). */
	_Atomic uint32_t head; /* next slot to write; owned by the producer */
	_Atomic uint32_t tail; /* next slot to read;  owned by the consumer */
};

/*
 * storage must hold capacity * slot_size bytes; capacity must be a power of
 * two >= 2 and slot_size > 0. Returns false (and leaves r unusable) otherwise.
 */
bool spsc_ring_init(struct spsc_ring *r, void *storage, size_t slot_size, uint32_t capacity);

/* Producer: returns the slot to fill, or NULL when the ring is full. */
void *spsc_ring_reserve(struct spsc_ring *r);
/* Producer: publishes the slot returned by the last spsc_ring_reserve(). */
void spsc_ring_commit(struct spsc_ring *r);

/* Consumer: returns the oldest committed slot, or NULL when empty. */
const void *spsc_ring_peek(struct spsc_ring *r);
/* Consumer: frees the slot returned by the last spsc_ring_peek(). */
void spsc_ring_release(struct spsc_ring *r);

/* Number of committed, unreleased slots. */
uint32_t spsc_ring_count(struct spsc_ring *r);

/* Consumer: discards everything committed so far (e.g. on STOP). */
void spsc_ring_drain(struct spsc_ring *r);

#ifdef __cplusplus
}
#endif

#endif /* SPSC_RING_H */
