/*
 * transport_sim.c - a pretend device: a thread that builds real protocol
 * frames from a synthetic sine wave. Used by the tests and by --sim, so the
 * whole tool can be exercised without a board.
 *
 * Non-realtime mode applies back-pressure (waits while the sink is full) so
 * tests are deterministic; realtime mode paces frames like the hardware and
 * drops them when the sink is full, exactly like the device would.
 */
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "transport.h"

#define SIM_AMPLITUDE   1800.0
#define SIM_MIDSCALE    2048.0
#define NSEC_PER_SEC_L  1000000000L

struct sim {
	struct scope_transport base;
	struct scope_sim_config cfg;
	pthread_t thread;
	bool thread_started;
	atomic_bool streaming;     /* receive side open */
	atomic_bool running;       /* "device" sampling */
	atomic_bool reset_pending; /* start() asks the thread to restart at seq 0 */
	scope_frame_sink sink;
	void *sink_ctx;
	_Atomic uint32_t rate_hz;
	_Atomic uint32_t siggen_hz;
	/* producer-thread-only state, like the firmware's framer */
	uint32_t seq;
	uint32_t sample_index;
	uint8_t pending_flags;
	atomic_uint frames_sent;
	atomic_uint frames_dropped;
};

static struct sim *as_sim(struct scope_transport *t)
{
	return (struct sim *)t;
}

static void build_frame(struct sim *s, uint8_t *frame)
{
	struct scope_header hdr = {
		.flags = s->pending_flags,
		.seq = s->seq,
		.sample_index = s->sample_index,
		.sample_count = SCOPE_SAMPLES_PER_FRAME,
	};
	const double w = 2.0 * M_PI * s->cfg.signal_hz / (double)atomic_load(&s->rate_hz);

	scope_header_encode(&hdr, frame);
	for (uint16_t i = 0; i < SCOPE_SAMPLES_PER_FRAME; i++) {
		double v = SIM_MIDSCALE + SIM_AMPLITUDE * sin(w * (double)(s->sample_index + i));

		scope_put_le16(&frame[SCOPE_HEADER_BYTES + 2u * i], (uint16_t)lround(v));
	}
}

static bool deliver(struct sim *s, const uint8_t *frame)
{
	while (atomic_load(&s->running)) {
		if (s->sink(s->sink_ctx, frame, SCOPE_FRAME_BYTES)) {
			return true;
		}
		if (s->cfg.realtime) {
			return false; /* like the device: no waiting */
		}
		sched_yield(); /* back-pressure for deterministic tests */
	}
	return false;
}

/* Produces one sequence number's worth: a frame, or a deliberate drop. */
static void produce_one(struct sim *s)
{
	uint8_t frame[SCOPE_FRAME_BYTES];
	uint32_t n = s->cfg.drop_every;
	bool drop = n > 0 && s->seq % n == n / 2;

	if (!drop) {
		build_frame(s, frame);
		drop = !deliver(s, frame);
		if (drop && !atomic_load(&s->running)) {
			return; /* STOP arrived mid-frame: discarded, like the device's
				 * flush on STOP, and not a drop */
		}
		if (!drop) {
			s->pending_flags = 0;
			atomic_fetch_add(&s->frames_sent, 1u);
		}
	}
	if (drop) {
		s->pending_flags |= SCOPE_FLAG_DEV_DROPPED;
		atomic_fetch_add(&s->frames_dropped, 1u);
	}
	s->seq++;
	s->sample_index += SCOPE_SAMPLES_PER_FRAME;
}

static void timespec_add_ns(struct timespec *ts, long ns)
{
	ts->tv_nsec += ns;
	while (ts->tv_nsec >= NSEC_PER_SEC_L) {
		ts->tv_nsec -= NSEC_PER_SEC_L;
		ts->tv_sec++;
	}
}

static void *sim_thread(void *arg)
{
	struct sim *s = arg;
	struct timespec next;
	const struct timespec idle = { .tv_sec = 0, .tv_nsec = 1000000L };

	clock_gettime(CLOCK_MONOTONIC, &next);
	while (atomic_load(&s->streaming)) {
		if (atomic_exchange(&s->reset_pending, false)) {
			s->seq = 0;
			s->sample_index = 0;
			s->pending_flags = 0;
			clock_gettime(CLOCK_MONOTONIC, &next);
		}

		bool done = s->cfg.max_frames > 0 && s->seq >= s->cfg.max_frames;

		if (!atomic_load(&s->running) || done) {
			nanosleep(&idle, NULL);
			clock_gettime(CLOCK_MONOTONIC, &next);
			continue;
		}
		produce_one(s);
		if (s->cfg.realtime) {
			long frame_ns = (long)((double)NSEC_PER_SEC_L * SCOPE_SAMPLES_PER_FRAME /
					       (double)atomic_load(&s->rate_hz));

			timespec_add_ns(&next, frame_ns);
			clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
		}
	}
	return NULL;
}

static int sim_get_status(struct scope_transport *t, struct scope_status *st)
{
	struct sim *s = as_sim(t);

	memset(st, 0, sizeof(*st));
	st->running = atomic_load(&s->running) ? 1u : 0u;
	st->proto_version = SCOPE_PROTO_VERSION;
	st->samples_per_frame = SCOPE_SAMPLES_PER_FRAME;
	st->rate_hz = atomic_load(&s->rate_hz);
	st->frames_sent = atomic_load(&s->frames_sent);
	st->frames_dropped = atomic_load(&s->frames_dropped);
	st->siggen_hz = atomic_load(&s->siggen_hz);
	return 0;
}

static int sim_set_rate(struct scope_transport *t, uint32_t rate_hz)
{
	struct sim *s = as_sim(t);

	if (!scope_rate_valid(rate_hz)) {
		snprintf(t->error, sizeof(t->error), "rate %u Hz out of range", rate_hz);
		return -1;
	}
	if (atomic_load(&s->running)) {
		snprintf(t->error, sizeof(t->error), "cannot change rate while running");
		return -1;
	}
	atomic_store(&s->rate_hz, rate_hz);
	return 0;
}

static int sim_set_siggen(struct scope_transport *t, uint32_t hz)
{
	if (!scope_siggen_valid(hz)) {
		snprintf(t->error, sizeof(t->error), "test signal %u Hz out of range", hz);
		return -1;
	}
	atomic_store(&as_sim(t)->siggen_hz, hz);
	return 0;
}

static int sim_start(struct scope_transport *t)
{
	struct sim *s = as_sim(t);

	/* the producer thread owns seq/sample_index; it applies the reset
	 * itself before building the next frame */
	atomic_store(&s->frames_sent, 0u);
	atomic_store(&s->frames_dropped, 0u);
	atomic_store(&s->reset_pending, true);
	atomic_store(&s->running, true);
	return 0;
}

static int sim_stop(struct scope_transport *t)
{
	atomic_store(&as_sim(t)->running, false);
	return 0;
}

static int sim_stream_begin(struct scope_transport *t, scope_frame_sink sink, void *ctx)
{
	struct sim *s = as_sim(t);

	s->sink = sink;
	s->sink_ctx = ctx;
	atomic_store(&s->streaming, true);
	if (pthread_create(&s->thread, NULL, sim_thread, s) != 0) {
		atomic_store(&s->streaming, false);
		snprintf(t->error, sizeof(t->error), "cannot start simulator thread");
		return -1;
	}
	s->thread_started = true;
	return 0;
}

static void sim_stream_end(struct scope_transport *t)
{
	struct sim *s = as_sim(t);

	atomic_store(&s->streaming, false);
	atomic_store(&s->running, false);
	if (s->thread_started) {
		pthread_join(s->thread, NULL);
		s->thread_started = false;
	}
}

static bool sim_stream_failed(struct scope_transport *t)
{
	(void)t;
	return false;
}

static void sim_close(struct scope_transport *t)
{
	sim_stream_end(t);
	free(t);
}

static const struct scope_transport_ops sim_ops = {
	.get_status = sim_get_status,
	.set_rate = sim_set_rate,
	.set_siggen = sim_set_siggen,
	.start = sim_start,
	.stop = sim_stop,
	.stream_begin = sim_stream_begin,
	.stream_end = sim_stream_end,
	.stream_failed = sim_stream_failed,
	.close = sim_close,
};

struct scope_transport *scope_sim_open(const struct scope_sim_config *cfg)
{
	struct sim *s = calloc(1, sizeof(*s));

	if (s == NULL) {
		return NULL;
	}
	s->base.ops = &sim_ops;
	s->base.name = "simulator";
	s->cfg = *cfg;
	atomic_init(&s->rate_hz, SCOPE_RATE_DEFAULT_HZ);
	atomic_init(&s->siggen_hz, SCOPE_SIGGEN_DEFAULT_HZ);
	atomic_init(&s->streaming, false);
	atomic_init(&s->running, false);
	atomic_init(&s->reset_pending, false);
	atomic_init(&s->frames_sent, 0u);
	atomic_init(&s->frames_dropped, 0u);
	return &s->base;
}
