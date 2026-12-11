/*
 * test_spsc_ring.c - ring semantics, wrap-around, and a two-thread stress test
 * (run it under ThreadSanitizer with `make tsan` to check the memory ordering).
 */
#include <pthread.h>
#include <stdint.h>

#include "spsc_ring.h"
#include "test_util.h"

static void test_init_rejects_bad_arguments(void)
{
	struct spsc_ring r;
	uint8_t store[64];

	CHECK(!spsc_ring_init(&r, store, 8, 0));
	CHECK(!spsc_ring_init(&r, store, 8, 1));
	CHECK(!spsc_ring_init(&r, store, 8, 6)); /* not a power of two */
	CHECK(!spsc_ring_init(&r, store, 0, 4));
	CHECK(!spsc_ring_init(&r, NULL, 8, 4));
	CHECK(spsc_ring_init(&r, store, 8, 8));
}

static void test_empty_and_full(void)
{
	struct spsc_ring r;
	uint32_t store[4];

	CHECK(spsc_ring_init(&r, store, sizeof(uint32_t), 4));
	CHECK(spsc_ring_peek(&r) == NULL);
	CHECK_EQ_U(spsc_ring_count(&r), 0);

	for (uint32_t i = 0; i < 4; i++) {
		uint32_t *slot = spsc_ring_reserve(&r);

		CHECK(slot != NULL);
		if (slot) {
			*slot = 100 + i;
			spsc_ring_commit(&r);
		}
	}
	CHECK_EQ_U(spsc_ring_count(&r), 4);
	CHECK(spsc_ring_reserve(&r) == NULL); /* full: all four slots in use */

	const uint32_t *first = spsc_ring_peek(&r);

	CHECK(first != NULL && *first == 100);
	spsc_ring_release(&r);
	CHECK(spsc_ring_reserve(&r) != NULL); /* one slot free again */
}

static void test_fifo_order_across_wrap(void)
{
	struct spsc_ring r;
	uint32_t store[4];
	uint32_t next_in = 0;
	uint32_t next_out = 0;

	CHECK(spsc_ring_init(&r, store, sizeof(uint32_t), 4));
	/* 3 in, 2 out, repeated: forces the indices to wrap many times */
	for (int round = 0; round < 1000; round++) {
		for (int k = 0; k < 3; k++) {
			uint32_t *slot = spsc_ring_reserve(&r);

			if (slot) {
				*slot = next_in++;
				spsc_ring_commit(&r);
			}
		}
		for (int k = 0; k < 2; k++) {
			const uint32_t *slot = spsc_ring_peek(&r);

			if (slot) {
				CHECK_EQ_U(*slot, next_out);
				next_out++;
				spsc_ring_release(&r);
			}
		}
	}
	CHECK_EQ_U(spsc_ring_count(&r), next_in - next_out);
}

static void test_counters_survive_uint32_wrap(void)
{
	struct spsc_ring r;
	uint32_t store[4];

	CHECK(spsc_ring_init(&r, store, sizeof(uint32_t), 4));
	/* start just below the 32-bit wrap point */
	atomic_store(&r.head, UINT32_MAX - 1);
	atomic_store(&r.tail, UINT32_MAX - 1);
	for (uint32_t i = 0; i < 3; i++) {
		uint32_t *slot = spsc_ring_reserve(&r);

		CHECK(slot != NULL);
		if (slot) {
			*slot = i;
			spsc_ring_commit(&r);
		}
	}
	CHECK_EQ_U(spsc_ring_count(&r), 3);
	for (uint32_t i = 0; i < 3; i++) {
		const uint32_t *slot = spsc_ring_peek(&r);

		CHECK(slot != NULL && *slot == i);
		spsc_ring_release(&r);
	}
	CHECK_EQ_U(spsc_ring_count(&r), 0);
}

static void test_drain(void)
{
	struct spsc_ring r;
	uint32_t store[8];

	CHECK(spsc_ring_init(&r, store, sizeof(uint32_t), 8));
	for (int i = 0; i < 5; i++) {
		CHECK(spsc_ring_reserve(&r) != NULL);
		spsc_ring_commit(&r);
	}
	spsc_ring_drain(&r);
	CHECK_EQ_U(spsc_ring_count(&r), 0);
	CHECK(spsc_ring_peek(&r) == NULL);
}

#define STRESS_ITEMS 2000000u

static void *stress_producer(void *arg)
{
	struct spsc_ring *r = arg;

	for (uint32_t i = 0; i < STRESS_ITEMS;) {
		uint64_t *slot = spsc_ring_reserve(r);

		if (!slot) {
			continue; /* full: spin */
		}
		slot[0] = i;
		slot[1] = ~(uint64_t)i; /* second word catches torn reads */
		spsc_ring_commit(r);
		i++;
	}
	return NULL;
}

static void test_two_thread_stress(void)
{
	static uint64_t store[16][2];
	struct spsc_ring r;
	pthread_t producer;
	uint32_t expected = 0;
	uint32_t errors = 0;

	CHECK(spsc_ring_init(&r, store, sizeof(store[0]), 16));
	CHECK(pthread_create(&producer, NULL, stress_producer, &r) == 0);
	while (expected < STRESS_ITEMS) {
		const uint64_t *slot = spsc_ring_peek(&r);

		if (!slot) {
			continue;
		}
		if (slot[0] != expected || slot[1] != ~(uint64_t)expected) {
			errors++;
		}
		expected++;
		spsc_ring_release(&r);
	}
	pthread_join(producer, NULL);
	CHECK_EQ_U(errors, 0);
	CHECK_EQ_U(spsc_ring_count(&r), 0);
}

int main(void)
{
	RUN(test_init_rejects_bad_arguments);
	RUN(test_empty_and_full);
	RUN(test_fifo_order_across_wrap);
	RUN(test_counters_survive_uint32_wrap);
	RUN(test_drain);
	RUN(test_two_thread_stress);
	return TEST_SUMMARY();
}
