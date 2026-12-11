/*
 * test_stream_sim.c - end to end on the host: simulated device -> transport
 * thread -> lock-free ring -> decode -> stats. Also built under TSan.
 */
#include <time.h>

#include "stream.h"
#include "test_util.h"
#include "transport.h"

struct capture {
	uint64_t frames;
	uint32_t next_index; /* expected sample_index of the next frame */
	uint32_t index_jumps;
	uint16_t min;
	uint16_t max;
};

static void on_frame(void *ctx, const struct scope_header *hdr, const uint8_t *frame)
{
	struct capture *c = ctx;

	if (c->frames > 0 && hdr->sample_index != c->next_index) {
		c->index_jumps++;
	}
	c->next_index = hdr->sample_index + hdr->sample_count;
	for (uint16_t i = 0; i < hdr->sample_count; i++) {
		uint16_t v = scope_frame_sample(frame, i);

		c->min = v < c->min ? v : c->min;
		c->max = v > c->max ? v : c->max;
	}
	c->frames++;
}

static void sleep_ms(long ms)
{
	struct timespec ts = { .tv_sec = 0, .tv_nsec = ms * 1000000L };

	nanosleep(&ts, NULL);
}

/* Streams until `expected` frames have been accounted for (received or lost). */
static void run_sim(const struct scope_sim_config *cfg, uint64_t expected,
                    struct scope_stream *st, struct capture *cap,
                    struct scope_status *status)
{
	struct scope_transport *t = scope_sim_open(cfg);

	CHECK(t != NULL);
	if (t == NULL) {
		return;
	}
	CHECK(t->ops->set_rate(t, 20000) == 0);
	CHECK(t->ops->stream_begin(t, scope_stream_push, st) == 0);
	CHECK(t->ops->start(t) == 0);
	for (int waited = 0; waited < 10000; waited++) {
		scope_stream_poll(st, on_frame, cap);
		if (st->stats.frames + st->stats.lost_frames >= expected) {
			break;
		}
		sleep_ms(1);
	}
	CHECK(t->ops->stop(t) == 0);
	t->ops->stream_end(t);
	scope_stream_poll(st, on_frame, cap);
	CHECK(t->ops->get_status(t, status) == 0);
	CHECK(!t->ops->stream_failed(t));
	t->ops->close(t);
}

static void test_sim_streams_without_loss(void)
{
	struct scope_sim_config cfg = { .signal_hz = 1000, .max_frames = 1000 };
	struct scope_stream st;
	struct capture cap = { .min = UINT16_MAX };
	struct scope_status status;

	CHECK(scope_stream_init(&st, 64) == 0);
	run_sim(&cfg, 1000, &st, &cap, &status);
	CHECK_EQ_U(st.stats.frames, 1000);
	CHECK_EQ_U(st.stats.samples, 1000u * SCOPE_SAMPLES_PER_FRAME);
	CHECK_EQ_U(st.stats.lost_frames, 0);
	CHECK_EQ_U(st.stats.bad_frames, 0);
	CHECK_EQ_U(cap.index_jumps, 0);
	CHECK(cap.max <= SCOPE_ADC_MAX);
	CHECK(cap.max - cap.min > 3000); /* a real waveform, not a flat line */
	/* back-pressure mode: rejected pushes are retried, so rejects may be
	 * non-zero while nothing is lost (lost_frames == 0 above) */
	CHECK_EQ_U(status.rate_hz, 20000);
	CHECK_EQ_U(status.frames_sent, 1000);
	scope_stream_free(&st);
}

static void test_sim_drops_are_counted_exactly(void)
{
	/* one frame in every 10 dropped: seq 5, 15, ..., 995 -> 100 lost */
	struct scope_sim_config cfg = { .signal_hz = 50, .drop_every = 10, .max_frames = 1000 };
	struct scope_stream st;
	struct capture cap = { .min = UINT16_MAX };
	struct scope_status status;

	CHECK(scope_stream_init(&st, 64) == 0);
	run_sim(&cfg, 1000, &st, &cap, &status);
	CHECK_EQ_U(st.stats.frames, 900);
	CHECK_EQ_U(st.stats.lost_frames, 100);
	CHECK_EQ_U(st.stats.gap_events, 100);
	CHECK_EQ_U(st.stats.dev_dropped_flags, 100);
	CHECK_EQ_U(cap.index_jumps, 100);
	CHECK_EQ_U(status.frames_dropped, 100);
	CHECK_EQ_U(status.frames_sent, 900);
	scope_stream_free(&st);
}

static void test_full_ring_counts_host_overflow(void)
{
	struct scope_stream st;
	uint8_t frame[SCOPE_FRAME_BYTES] = { 0 };

	CHECK(scope_stream_init(&st, 4) == 0);
	for (int i = 0; i < 4; i++) {
		CHECK(scope_stream_push(&st, frame, sizeof(frame)));
	}
	CHECK(!scope_stream_push(&st, frame, sizeof(frame)));
	CHECK(!scope_stream_push(&st, frame, sizeof(frame)));
	CHECK_EQ_U(atomic_load(&st.ring_full_rejects), 2);
	scope_stream_free(&st);
}

static void test_bad_frames_are_rejected(void)
{
	struct scope_stream st;
	uint8_t junk[SCOPE_FRAME_BYTES + 64];
	struct capture cap = { .min = UINT16_MAX };

	memset(junk, 0xAB, sizeof(junk));
	CHECK(scope_stream_init(&st, 8) == 0);
	CHECK(scope_stream_push(&st, junk, SCOPE_FRAME_BYTES)); /* bad magic */
	CHECK(scope_stream_push(&st, junk, 3));                 /* too short */
	CHECK(scope_stream_push(&st, junk, sizeof(junk)));      /* too long  */
	CHECK_EQ_U(scope_stream_poll(&st, on_frame, &cap), 3);
	CHECK_EQ_U(st.stats.bad_frames, 3);
	CHECK_EQ_U(cap.frames, 0);
	scope_stream_free(&st);
}

/* A sink that sends STOP while a frame is being delivered, then refuses it:
 * the same race as a real STOP arriving mid-frame. */
struct stopping_sink {
	struct scope_transport *t;
	_Atomic int calls;
};

static bool stop_then_refuse(void *ctx, const uint8_t *data, size_t len)
{
	struct stopping_sink *ss = ctx;

	(void)data;
	(void)len;
	atomic_fetch_add(&ss->calls, 1);
	ss->t->ops->stop(ss->t);
	return false;
}

static void test_stop_mid_frame_is_not_a_drop(void)
{
	struct scope_sim_config cfg = { .signal_hz = 1000.0, .realtime = true };
	struct scope_transport *t = scope_sim_open(&cfg);
	struct stopping_sink ss = { .t = t };
	struct scope_status st;

	CHECK(t != NULL);
	if (t == NULL) {
		return;
	}
	atomic_init(&ss.calls, 0);
	CHECK(t->ops->stream_begin(t, stop_then_refuse, &ss) == 0);
	CHECK(t->ops->start(t) == 0);
	for (int i = 0; i < 200 && atomic_load(&ss.calls) == 0; i++) {
		sleep_ms(5);
	}
	t->ops->stream_end(t);
	CHECK(atomic_load(&ss.calls) >= 1);
	CHECK(t->ops->get_status(t, &st) == 0);
	CHECK_EQ_U(st.running, 0);
	CHECK_EQ_U(st.frames_dropped, 0);
	CHECK_EQ_U(st.frames_sent, 0);
	t->ops->close(t);
}

static void test_init_rejects_bad_capacity(void)
{
	struct scope_stream st;

	CHECK(scope_stream_init(&st, 3) != 0);
	CHECK(st.storage == NULL);
}

int main(void)
{
	RUN(test_sim_streams_without_loss);
	RUN(test_sim_drops_are_counted_exactly);
	RUN(test_full_ring_counts_host_overflow);
	RUN(test_bad_frames_are_rejected);
	RUN(test_stop_mid_frame_is_not_a_drop);
	RUN(test_init_rejects_bad_capacity);
	return TEST_SUMMARY();
}
