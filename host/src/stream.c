/* stream.c - see stream.h. */
#include "stream.h"

#include <stdlib.h>
#include <string.h>

/* Each ring slot: the received length, then up to one frame of bytes. */
struct slot {
	uint32_t len;
	uint8_t data[SCOPE_FRAME_BYTES];
};

int scope_stream_init(struct scope_stream *s, uint32_t capacity_frames)
{
	memset(s, 0, sizeof(*s));
	s->storage = calloc(capacity_frames, sizeof(struct slot));
	if (s->storage == NULL) {
		return -1;
	}
	if (!spsc_ring_init(&s->ring, s->storage, sizeof(struct slot), capacity_frames)) {
		free(s->storage);
		s->storage = NULL;
		return -1;
	}
	atomic_init(&s->ring_full_rejects, 0u);
	scope_stats_init(&s->stats);
	return 0;
}

void scope_stream_free(struct scope_stream *s)
{
	free(s->storage);
	s->storage = NULL;
}

bool scope_stream_push(void *ctx, const uint8_t *data, size_t len)
{
	struct scope_stream *s = ctx;
	struct slot *slot = spsc_ring_reserve(&s->ring);

	if (slot == NULL) {
		atomic_fetch_add_explicit(&s->ring_full_rejects, 1u, memory_order_relaxed);
		return false;
	}
	/* An oversized transfer keeps its true length so the consumer rejects
	 * it; only one frame's worth of bytes is ever copied. */
	slot->len = len > UINT32_MAX ? UINT32_MAX : (uint32_t)len;
	size_t copy = len < SCOPE_FRAME_BYTES ? len : SCOPE_FRAME_BYTES;

	memcpy(slot->data, data, copy);
	/* clear the rest so a short frame never carries an older frame's bytes */
	memset(slot->data + copy, 0, SCOPE_FRAME_BYTES - copy);
	spsc_ring_commit(&s->ring);
	return true;
}

size_t scope_stream_poll(struct scope_stream *s, scope_frame_fn fn, void *ctx)
{
	size_t taken = 0;
	const struct slot *slot;

	while ((slot = spsc_ring_peek(&s->ring)) != NULL) {
		struct scope_header hdr;
		enum scope_decode_result r = SCOPE_DECODE_SHORT;

		if (slot->len <= SCOPE_FRAME_BYTES) {
			r = scope_header_decode(slot->data, slot->len, &hdr);
		}
		if (r == SCOPE_DECODE_OK) {
			scope_stats_on_frame(&s->stats, &hdr);
			if (fn != NULL) {
				fn(ctx, &hdr, slot->data);
			}
		} else {
			scope_stats_on_bad_frame(&s->stats);
		}
		spsc_ring_release(&s->ring);
		taken++;
	}
	return taken;
}
