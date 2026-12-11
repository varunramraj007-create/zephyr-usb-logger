/* framer.c - see framer.h. */
#include "framer.h"

bool framer_init(struct framer *f, void *storage, uint32_t slots)
{
	if (!spsc_ring_init(&f->ring, storage, SCOPE_FRAME_BYTES, slots)) {
		return false;
	}
	atomic_init(&f->frames_built, 0u);
	atomic_init(&f->frames_dropped, 0u);
	atomic_init(&f->adc_overruns, 0u);
	framer_reset_producer(f);
	return true;
}

void framer_reset_producer(struct framer *f)
{
	f->seq = 0u;
	f->sample_index = 0u;
	f->pending_flags = 0u;
	atomic_store_explicit(&f->frames_built, 0u, memory_order_relaxed);
	atomic_store_explicit(&f->frames_dropped, 0u, memory_order_relaxed);
	atomic_store_explicit(&f->adc_overruns, 0u, memory_order_relaxed);
}

static void counter_add(_Atomic uint32_t *c, uint32_t v)
{
	/* single writer: a relaxed load+store is enough and avoids an
	 * LDREX/STREX loop in the interrupt handler */
	atomic_store_explicit(c, atomic_load_explicit(c, memory_order_relaxed) + v,
			      memory_order_relaxed);
}

bool framer_push_block(struct framer *f, const uint16_t *samples, uint16_t n,
                       uint32_t lost_blocks)
{
	if (n > SCOPE_SAMPLES_PER_FRAME) {
		n = SCOPE_SAMPLES_PER_FRAME;
	}
	if (lost_blocks > 0u) {
		/* those blocks never became frames: skip their seq numbers and
		 * sample indices so the host sees an exact gap */
		f->seq += lost_blocks;
		f->sample_index += lost_blocks * n;
		f->pending_flags |= SCOPE_FLAG_ADC_OVERRUN;
		counter_add(&f->adc_overruns, lost_blocks);
	}

	uint8_t *slot = spsc_ring_reserve(&f->ring);
	bool queued = slot != NULL;

	if (queued) {
		struct scope_header hdr = {
			.flags = f->pending_flags,
			.seq = f->seq,
			.sample_index = f->sample_index,
			.sample_count = n,
		};

		scope_header_encode(&hdr, slot);
		for (uint16_t i = 0; i < n; i++) {
			scope_put_le16(&slot[SCOPE_HEADER_BYTES + 2u * i], samples[i]);
		}
		/* unused tail of a short frame is zeroed: no stale data on the wire */
		for (uint32_t i = SCOPE_HEADER_BYTES + 2u * n; i < SCOPE_FRAME_BYTES; i++) {
			slot[i] = 0u;
		}
		spsc_ring_commit(&f->ring);
		f->pending_flags = 0u;
		counter_add(&f->frames_built, 1u);
	} else {
		f->pending_flags |= SCOPE_FLAG_DEV_DROPPED;
		counter_add(&f->frames_dropped, 1u);
	}
	f->seq++;
	f->sample_index += n;
	return queued;
}

const uint8_t *framer_peek(struct framer *f)
{
	return spsc_ring_peek(&f->ring);
}

void framer_release(struct framer *f)
{
	spsc_ring_release(&f->ring);
}

void framer_flush(struct framer *f)
{
	spsc_ring_drain(&f->ring);
}
