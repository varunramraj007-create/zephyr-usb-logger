/*
 * stream.h - the hand-off between the transport thread and the main thread.
 *
 * scope_stream_push() is the transport's sink (producer side, never blocks);
 * scope_stream_poll() runs on the main thread (consumer side), decodes each
 * frame, updates the stats and hands valid frames to a callback.
 */
#ifndef STREAM_H
#define STREAM_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "scope_proto.h"
#include "spsc_ring.h"
#include "stats.h"

struct scope_stream {
	struct spsc_ring ring;
	uint8_t *storage;
	/* Pushes rejected because the ring was full. For a real-time producer
	 * (USB) each one is a frame lost on this host, which then also shows
	 * up as a seq gap in stats; this counter says where it was lost. A
	 * producer that retries (the simulator's back-pressure mode) can be
	 * rejected many times without losing anything. */
	_Atomic uint64_t ring_full_rejects;
	struct scope_stats stats; /* consumer-owned */
};

typedef void (*scope_frame_fn)(void *ctx, const struct scope_header *hdr,
                               const uint8_t *frame);

/* capacity_frames must be a power of two >= 2. Returns 0 or -1. */
int scope_stream_init(struct scope_stream *s, uint32_t capacity_frames);
void scope_stream_free(struct scope_stream *s);

/* Producer. Signature matches scope_frame_sink; ctx is the scope_stream. */
bool scope_stream_push(void *ctx, const uint8_t *data, size_t len);

/* Consumer. Processes every queued frame; returns how many were taken. */
size_t scope_stream_poll(struct scope_stream *s, scope_frame_fn fn, void *ctx);

#endif /* STREAM_H */
