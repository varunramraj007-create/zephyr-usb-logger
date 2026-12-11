/* test_stats.c - sequence-gap accounting, including 32-bit wrap and restarts. */
#include "stats.h"
#include "test_util.h"

static struct scope_header hdr(uint32_t seq, uint8_t flags)
{
	struct scope_header h = {
		.flags = flags,
		.seq = seq,
		.sample_index = seq * SCOPE_SAMPLES_PER_FRAME,
		.sample_count = SCOPE_SAMPLES_PER_FRAME,
	};
	return h;
}

static void test_first_frame_sets_baseline(void)
{
	struct scope_stats s;
	struct scope_header h = hdr(1000, 0);

	scope_stats_init(&s);
	CHECK_EQ_U(scope_stats_on_frame(&s, &h), 0);
	CHECK_EQ_U(s.frames, 1);
	CHECK_EQ_U(s.samples, SCOPE_SAMPLES_PER_FRAME);
	CHECK_EQ_U(s.lost_frames, 0);
}

static void test_consecutive_frames_lose_nothing(void)
{
	struct scope_stats s;

	scope_stats_init(&s);
	for (uint32_t i = 0; i < 100; i++) {
		struct scope_header h = hdr(i, 0);

		CHECK_EQ_U(scope_stats_on_frame(&s, &h), 0);
	}
	CHECK_EQ_U(s.frames, 100);
	CHECK_EQ_U(s.lost_frames, 0);
	CHECK_EQ_U(s.gap_events, 0);
}

static void test_gap_counts_exact_loss(void)
{
	struct scope_stats s;
	struct scope_header a = hdr(10, 0);
	struct scope_header b = hdr(14, SCOPE_FLAG_DEV_DROPPED); /* 11,12,13 lost */
	struct scope_header c = hdr(15, 0);
	struct scope_header d = hdr(20, 0);                      /* 16..19 lost */

	scope_stats_init(&s);
	scope_stats_on_frame(&s, &a);
	CHECK_EQ_U(scope_stats_on_frame(&s, &b), 3);
	CHECK_EQ_U(scope_stats_on_frame(&s, &c), 0);
	CHECK_EQ_U(scope_stats_on_frame(&s, &d), 4);
	CHECK_EQ_U(s.lost_frames, 7);
	CHECK_EQ_U(s.gap_events, 2);
	CHECK_EQ_U(s.dev_dropped_flags, 1);
}

static void test_seq_wraps_at_32_bits(void)
{
	struct scope_stats s;
	struct scope_header a = hdr(0xFFFFFFFEu, 0);
	struct scope_header b = hdr(0xFFFFFFFFu, 0);
	struct scope_header c = hdr(0, 0);
	struct scope_header d = hdr(2, 0); /* 1 lost */

	scope_stats_init(&s);
	scope_stats_on_frame(&s, &a);
	CHECK_EQ_U(scope_stats_on_frame(&s, &b), 0);
	CHECK_EQ_U(scope_stats_on_frame(&s, &c), 0);
	CHECK_EQ_U(scope_stats_on_frame(&s, &d), 1);
	CHECK_EQ_U(s.seq_resyncs, 0);
}

static void test_backwards_jump_is_resync_not_loss(void)
{
	struct scope_stats s;
	struct scope_header a = hdr(500, 0);
	struct scope_header b = hdr(0, 0); /* device restarted */
	struct scope_header c = hdr(1, 0);

	scope_stats_init(&s);
	scope_stats_on_frame(&s, &a);
	CHECK_EQ_U(scope_stats_on_frame(&s, &b), 0);
	CHECK_EQ_U(scope_stats_on_frame(&s, &c), 0);
	CHECK_EQ_U(s.seq_resyncs, 1);
	CHECK_EQ_U(s.lost_frames, 0);
}

static void test_flags_and_bad_frames(void)
{
	struct scope_stats s;
	struct scope_header a = hdr(0, SCOPE_FLAG_ADC_OVERRUN);
	struct scope_header b = hdr(1, SCOPE_FLAG_ADC_OVERRUN | SCOPE_FLAG_DEV_DROPPED);

	scope_stats_init(&s);
	scope_stats_on_frame(&s, &a);
	scope_stats_on_frame(&s, &b);
	scope_stats_on_bad_frame(&s);
	CHECK_EQ_U(s.adc_overrun_flags, 2);
	CHECK_EQ_U(s.dev_dropped_flags, 1);
	CHECK_EQ_U(s.bad_frames, 1);
	CHECK_EQ_U(s.frames, 2);
}

static void test_loss_ratio(void)
{
	struct scope_stats s;
	struct scope_header a = hdr(0, 0);
	struct scope_header b = hdr(4, 0); /* 3 lost, 2 received */

	scope_stats_init(&s);
	CHECK(scope_stats_loss_ratio(&s) == 0.0);
	scope_stats_on_frame(&s, &a);
	scope_stats_on_frame(&s, &b);
	CHECK(scope_stats_loss_ratio(&s) > 0.599 && scope_stats_loss_ratio(&s) < 0.601);
}

int main(void)
{
	RUN(test_first_frame_sets_baseline);
	RUN(test_consecutive_frames_lose_nothing);
	RUN(test_gap_counts_exact_loss);
	RUN(test_seq_wraps_at_32_bits);
	RUN(test_backwards_jump_is_resync_not_loss);
	RUN(test_flags_and_bad_frames);
	RUN(test_loss_ratio);
	return TEST_SUMMARY();
}
