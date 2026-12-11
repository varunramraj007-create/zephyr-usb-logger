/*
 * framer.h - turns DMA half-buffers into protocol frames, inside the ISR.
 *
 * Producer (DMA interrupt): framer_push_block() packs one block of samples
 * into a free ring slot with a header, or counts it as dropped when the ring
 * is full because USB is not keeping up. Either way the sequence number
 * advances, so the host sees every lost frame as a gap.
 *
 * Consumer (USB thread): framer_peek() / framer_release().
 *
 * Pure C (common/ protocol + ring), no Zephyr: unit-tested on native_sim.
 */
#ifndef FRAMER_H
#define FRAMER_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "scope_proto.h"
#include "spsc_ring.h"

struct framer {
	struct spsc_ring ring;
	/* producer-only state */
	uint32_t seq;
	uint32_t sample_index;
	uint8_t pending_flags; /* reported in the next frame actually built */
	/* written by the producer, read by anyone */
	_Atomic uint32_t frames_built;
	_Atomic uint32_t frames_dropped;
	_Atomic uint32_t adc_overruns;
};

/* storage: slots * SCOPE_FRAME_BYTES bytes; slots a power of two >= 2. */
bool framer_init(struct framer *f, void *storage, uint32_t slots);

/*
 * Resets the producer side (seq, sample index, flags, counters). Call only
 * while the producer is stopped; the consumer side is flushed separately.
 */
void framer_reset_producer(struct framer *f);

/*
 * Producer. samples: n <= SCOPE_SAMPLES_PER_FRAME ADC codes. lost_blocks:
 * how many earlier blocks the DMA overwrote before they could be read (0
 * normally); they are accounted as lost frames of n samples each.
 * Returns false if this block was dropped because the ring was full.
 */
bool framer_push_block(struct framer *f, const uint16_t *samples, uint16_t n,
                       uint32_t lost_blocks);

/* Consumer: oldest complete frame (SCOPE_FRAME_BYTES), or NULL. */
const uint8_t *framer_peek(struct framer *f);
void framer_release(struct framer *f);
/* Consumer: discard all queued frames. */
void framer_flush(struct framer *f);

#endif /* FRAMER_H */
