/* test_framer.c - DMA blocks -> frames: packing, drops, overruns, flush. */
#include <zephyr/ztest.h>

#include "framer.h"

#define SLOTS 4
#define N SCOPE_SAMPLES_PER_FRAME

static uint8_t storage[SLOTS][SCOPE_FRAME_BYTES];
static struct framer f;
static uint16_t block[N];

static void *setup(void)
{
	for (uint16_t i = 0; i < N; i++) {
		block[i] = (uint16_t)(i * 16u); /* 0..3952, inside 12 bits */
	}
	return NULL;
}

static void before(void *fixture)
{
	ARG_UNUSED(fixture);
	zassert_true(framer_init(&f, storage, SLOTS));
}

/* Pops the next frame and decodes its header. */
static struct scope_header pop(void)
{
	struct scope_header hdr = { 0 };
	const uint8_t *frame = framer_peek(&f);

	zassert_not_null(frame);
	zassert_equal(scope_header_decode(frame, SCOPE_FRAME_BYTES, &hdr), SCOPE_DECODE_OK);
	framer_release(&f);
	return hdr;
}

ZTEST_SUITE(framer, NULL, setup, before, NULL, NULL);

ZTEST(framer, test_block_becomes_valid_frame)
{
	zassert_true(framer_push_block(&f, block, N, 0));

	const uint8_t *frame = framer_peek(&f);
	struct scope_header hdr;

	zassert_not_null(frame);
	zassert_equal(scope_header_decode(frame, SCOPE_FRAME_BYTES, &hdr), SCOPE_DECODE_OK);
	zassert_equal(hdr.seq, 0);
	zassert_equal(hdr.sample_index, 0);
	zassert_equal(hdr.sample_count, N);
	zassert_equal(hdr.flags, 0);
	for (uint16_t i = 0; i < N; i++) {
		zassert_equal(scope_frame_sample(frame, i), block[i], "sample %u", i);
	}
	framer_release(&f);
	zassert_is_null(framer_peek(&f));
}

ZTEST(framer, test_seq_and_index_advance)
{
	for (uint32_t i = 0; i < 3; i++) {
		zassert_true(framer_push_block(&f, block, N, 0));
		struct scope_header hdr = pop();

		zassert_equal(hdr.seq, i);
		zassert_equal(hdr.sample_index, i * N);
	}
	zassert_equal(atomic_load(&f.frames_built), 3);
}

ZTEST(framer, test_full_ring_drops_and_flags_next_frame)
{
	for (int i = 0; i < SLOTS; i++) {
		zassert_true(framer_push_block(&f, block, N, 0));
	}
	zassert_false(framer_push_block(&f, block, N, 0)); /* seq 4 dropped */
	zassert_equal(atomic_load(&f.frames_dropped), 1);

	for (int i = 0; i < SLOTS; i++) {
		(void)pop();
	}
	zassert_true(framer_push_block(&f, block, N, 0));
	struct scope_header hdr = pop();

	zassert_equal(hdr.seq, 5, "the dropped frame leaves a gap");
	zassert_equal(hdr.sample_index, 5 * N);
	zassert_equal(hdr.flags, SCOPE_FLAG_DEV_DROPPED);

	zassert_true(framer_push_block(&f, block, N, 0));
	zassert_equal(pop().flags, 0, "flag is reported once");
}

ZTEST(framer, test_dma_overrun_skips_lost_blocks)
{
	zassert_true(framer_push_block(&f, block, N, 0));
	zassert_true(framer_push_block(&f, block, N, 2)); /* two blocks overwritten */
	(void)pop();

	struct scope_header hdr = pop();

	zassert_equal(hdr.seq, 3);
	zassert_equal(hdr.sample_index, 3 * N);
	zassert_equal(hdr.flags, SCOPE_FLAG_ADC_OVERRUN);
	zassert_equal(atomic_load(&f.adc_overruns), 2);
}

ZTEST(framer, test_short_block_zeroes_tail)
{
	zassert_true(framer_push_block(&f, block, 10, 0));

	const uint8_t *frame = framer_peek(&f);
	struct scope_header hdr;

	zassert_equal(scope_header_decode(frame, SCOPE_FRAME_BYTES, &hdr), SCOPE_DECODE_OK);
	zassert_equal(hdr.sample_count, 10);
	for (uint32_t i = SCOPE_HEADER_BYTES + 20u; i < SCOPE_FRAME_BYTES; i++) {
		zassert_equal(frame[i], 0, "byte %u", i);
	}
	framer_release(&f);
}

ZTEST(framer, test_oversized_block_is_clamped)
{
	static uint16_t big[N + 8];

	zassert_true(framer_push_block(&f, big, N + 8, 0));
	zassert_equal(pop().sample_count, N);
}

ZTEST(framer, test_flush_and_reset)
{
	zassert_true(framer_push_block(&f, block, N, 0));
	zassert_true(framer_push_block(&f, block, N, 0));
	framer_flush(&f);
	zassert_is_null(framer_peek(&f));

	framer_reset_producer(&f);
	zassert_true(framer_push_block(&f, block, N, 0));
	zassert_equal(pop().seq, 0);
	zassert_equal(atomic_load(&f.frames_built), 1);
}
