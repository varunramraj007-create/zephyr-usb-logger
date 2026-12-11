/*
 * test_scope.c - control logic against fake hardware: call ordering, rate
 * rules, error paths and status reporting.
 */
#include <errno.h>
#include <string.h>
#include <zephyr/ztest.h>

#include "scope.h"

#define TIM_CLK 72000000u

/* ---- fake hardware: records every call into a log string ---------------- */
struct fake {
	char log[256];
	int acq_start_err;
	int siggen_err;
	struct timer_div last_div;
	uint32_t last_siggen;
	int lock_depth;
	int max_lock_depth;
};

static struct fake fk;
static struct framer fr;
static uint8_t fr_storage[4][SCOPE_FRAME_BYTES];
static struct scope sc;

static void log_call(const char *what)
{
	strncat(fk.log, what, sizeof(fk.log) - strlen(fk.log) - 1);
	strncat(fk.log, ";", sizeof(fk.log) - strlen(fk.log) - 1);
}

static int fake_acq_start(void *ctx, const struct timer_div *div)
{
	ARG_UNUSED(ctx);
	zassert_equal(fk.lock_depth, 1, "hardware touched without the lock");
	fk.last_div = *div;
	log_call("start");
	return fk.acq_start_err;
}

static void fake_acq_stop(void *ctx)
{
	ARG_UNUSED(ctx);
	log_call("stop");
}

static int fake_siggen(void *ctx, uint32_t hz)
{
	ARG_UNUSED(ctx);
	fk.last_siggen = hz;
	log_call("siggen");
	return fk.siggen_err;
}

static void fake_flush(void *ctx)
{
	ARG_UNUSED(ctx);
	log_call("flush");
}

static void fake_lock(void *ctx)
{
	ARG_UNUSED(ctx);
	fk.lock_depth++;
	fk.max_lock_depth = MAX(fk.max_lock_depth, fk.lock_depth);
}

static void fake_unlock(void *ctx)
{
	ARG_UNUSED(ctx);
	fk.lock_depth--;
}

static const struct scope_hw hw = {
	.acq_start = fake_acq_start,
	.acq_stop = fake_acq_stop,
	.siggen_set = fake_siggen,
	.flush = fake_flush,
	.lock = fake_lock,
	.unlock = fake_unlock,
	.timer_clk_hz = TIM_CLK,
};

static void before(void *fixture)
{
	ARG_UNUSED(fixture);
	memset(&fk, 0, sizeof(fk));
	zassert_true(framer_init(&fr, fr_storage, 4));
	zassert_ok(scope_init(&sc, &hw, &fr));
}

static void after(void *fixture)
{
	ARG_UNUSED(fixture);
	zassert_equal(fk.lock_depth, 0, "lock/unlock unbalanced");
	zassert_true(fk.max_lock_depth <= 1, "lock taken recursively");
}

ZTEST_SUITE(scope, NULL, NULL, before, after, NULL);

ZTEST(scope, test_defaults)
{
	struct scope_status st;

	scope_get_status(&sc, &st);
	zassert_equal(st.running, 0);
	zassert_equal(st.rate_hz, SCOPE_RATE_DEFAULT_HZ);
	zassert_equal(st.proto_version, SCOPE_PROTO_VERSION);
	zassert_equal(st.samples_per_frame, SCOPE_SAMPLES_PER_FRAME);
	zassert_equal(st.siggen_hz, 0);
}

ZTEST(scope, test_start_flushes_then_starts)
{
	zassert_ok(scope_start(&sc));
	zassert_str_equal(fk.log, "flush;start;");
	zassert_equal(fk.last_div.arr, 3599); /* 20 kHz default */

	struct scope_status st;

	scope_get_status(&sc, &st);
	zassert_equal(st.running, 1);
}

ZTEST(scope, test_restart_stops_before_flushing)
{
	zassert_ok(scope_start(&sc));
	zassert_ok(scope_start(&sc));
	zassert_str_equal(fk.log, "flush;start;stop;flush;start;");
}

ZTEST(scope, test_set_rate_rules)
{
	zassert_equal(scope_set_rate(&sc, SCOPE_RATE_MIN_HZ - 1), -EINVAL);
	zassert_equal(scope_set_rate(&sc, SCOPE_RATE_MAX_HZ + 1), -EINVAL);
	zassert_ok(scope_set_rate(&sc, 50000));

	struct scope_status st;

	scope_get_status(&sc, &st);
	zassert_equal(st.rate_hz, 50000);

	zassert_ok(scope_start(&sc));
	zassert_equal(fk.last_div.arr, 1439);
	zassert_equal(scope_set_rate(&sc, 1000), -EBUSY, "no rate change while running");
}

ZTEST(scope, test_stop_is_idempotent)
{
	scope_stop(&sc); /* not running: no hardware call */
	zassert_ok(scope_start(&sc));
	scope_stop(&sc);
	scope_stop(&sc);
	zassert_str_equal(fk.log, "flush;start;stop;");
}

ZTEST(scope, test_failed_start_leaves_stopped)
{
	fk.acq_start_err = -EIO;
	zassert_equal(scope_start(&sc), -EIO);

	struct scope_status st;

	scope_get_status(&sc, &st);
	zassert_equal(st.running, 0);
	scope_stop(&sc);
	zassert_str_equal(fk.log, "flush;start;", "nothing to stop after a failed start");
}

ZTEST(scope, test_siggen)
{
	zassert_equal(scope_set_siggen(&sc, SCOPE_SIGGEN_MAX_HZ + 1), -EINVAL);
	zassert_str_equal(fk.log, "", "invalid value never reaches the hardware");
	zassert_ok(scope_set_siggen(&sc, 1000));
	zassert_equal(fk.last_siggen, 1000);

	fk.siggen_err = -EIO;
	zassert_equal(scope_set_siggen(&sc, 2000), -EIO);

	struct scope_status st;

	scope_get_status(&sc, &st);
	zassert_equal(st.siggen_hz, 1000, "failed change keeps the old value");
	zassert_ok((fk.siggen_err = 0, scope_set_siggen(&sc, 0)));
	scope_get_status(&sc, &st);
	zassert_equal(st.siggen_hz, 0);
}

ZTEST(scope, test_status_counts_reset_on_start)
{
	static const uint16_t blk[SCOPE_SAMPLES_PER_FRAME];

	zassert_ok(scope_start(&sc));
	for (int i = 0; i < 6; i++) { /* 4 slots: 2 dropped */
		(void)framer_push_block(&fr, blk, SCOPE_SAMPLES_PER_FRAME, 0);
	}
	scope_note_frame_sent(&sc);
	scope_note_frame_sent(&sc);

	struct scope_status st;

	scope_get_status(&sc, &st);
	zassert_equal(st.frames_sent, 2);
	zassert_equal(st.frames_dropped, 2);

	zassert_ok(scope_start(&sc));
	scope_get_status(&sc, &st);
	zassert_equal(st.frames_sent, 0);
	zassert_equal(st.frames_dropped, 0);
}
