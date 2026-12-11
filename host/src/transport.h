/*
 * transport.h - how scopectl talks to a device, real or simulated.
 *
 * Two implementations: transport_usb.c (libusb, the real Blue Pill) and
 * transport_sim.c (a thread that synthesises frames, for tests and demos).
 *
 * Streaming order: stream_begin() (receive side ready), then start() (device
 * begins sampling). Shutdown: stop(), then stream_end(). Frames are delivered
 * to the sink from the transport's own thread; the sink must not block.
 */
#ifndef TRANSPORT_H
#define TRANSPORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "scope_proto.h"

/* Returns false if the frame could not be accepted (consumer too slow). */
typedef bool (*scope_frame_sink)(void *ctx, const uint8_t *data, size_t len);

struct scope_transport;

struct scope_transport_ops {
	int (*get_status)(struct scope_transport *t, struct scope_status *st);
	int (*set_rate)(struct scope_transport *t, uint32_t rate_hz);
	int (*set_siggen)(struct scope_transport *t, uint32_t hz); /* 0 = off */
	int (*start)(struct scope_transport *t);
	int (*stop)(struct scope_transport *t);
	int (*stream_begin)(struct scope_transport *t, scope_frame_sink sink, void *ctx);
	void (*stream_end)(struct scope_transport *t);
	/* True once the stream has died (device unplugged, fatal USB error). */
	bool (*stream_failed)(struct scope_transport *t);
	void (*close)(struct scope_transport *t);
};

#define SCOPE_TRANSPORT_ERROR_LEN 160

/* Every implementation embeds this as its first member. All ops return 0 on
 * success or -1 with a human-readable reason in error[]. */
struct scope_transport {
	const struct scope_transport_ops *ops;
	const char *name;
	char error[SCOPE_TRANSPORT_ERROR_LEN];
};

struct scope_sim_config {
	double signal_hz;    /* frequency of the synthetic sine wave           */
	uint32_t drop_every; /* 0 = never; else drop one frame in every N      */
	bool realtime;       /* pace frames like real hardware                 */
	uint32_t max_frames; /* 0 = unlimited; else stop after N seqs          */
};

struct scope_transport *scope_sim_open(const struct scope_sim_config *cfg);

/* Opens the first device with the scopectl VID:PID. On failure returns NULL
 * and writes the reason to err. */
struct scope_transport *scope_usb_open(char *err, size_t errlen);

#endif /* TRANSPORT_H */
