/* test_rate.c - sample rate -> TIM3 prescaler/reload. */
#include <errno.h>
#include <zephyr/ztest.h>

#include "rate.h"
#include "scope_proto.h"

#define TIM_CLK 72000000u /* TIM3 on the Blue Pill: APB1 36 MHz x2 */

ZTEST_SUITE(rate, NULL, NULL, NULL, NULL, NULL);

ZTEST(rate, test_default_rate_is_exact)
{
	struct timer_div d;

	zassert_ok(timer_div_for_rate(TIM_CLK, 20000, &d));
	zassert_equal(d.psc, 0);
	zassert_equal(d.arr, 3599);
	zassert_equal(d.actual_hz, 20000);
}

ZTEST(rate, test_low_rate_needs_prescaler)
{
	struct timer_div d;

	zassert_ok(timer_div_for_rate(TIM_CLK, SCOPE_RATE_MIN_HZ, &d));
	zassert_true(d.psc > 0, "720000 ticks cannot fit a 16-bit period");
	zassert_equal(d.actual_hz, SCOPE_RATE_MIN_HZ);
}

ZTEST(rate, test_max_rate)
{
	struct timer_div d;

	zassert_ok(timer_div_for_rate(TIM_CLK, SCOPE_RATE_MAX_HZ, &d));
	zassert_equal(d.psc, 0);
	zassert_equal(d.arr, 719);
	zassert_equal(d.actual_hz, SCOPE_RATE_MAX_HZ);
}

ZTEST(rate, test_whole_range_within_0p1_percent)
{
	for (uint32_t rate = SCOPE_RATE_MIN_HZ; rate <= SCOPE_RATE_MAX_HZ; rate += 97) {
		struct timer_div d;

		zassert_ok(timer_div_for_rate(TIM_CLK, rate, &d), "rate %u", rate);
		zassert_true(d.arr >= 1, "rate %u", rate);

		uint32_t err = d.actual_hz > rate ? d.actual_hz - rate : rate - d.actual_hz;

		zassert_true(err * 1000u <= rate, "rate %u -> %u", rate, d.actual_hz);
	}
}

ZTEST(rate, test_rejects_impossible_rates)
{
	struct timer_div d;

	zassert_equal(timer_div_for_rate(TIM_CLK, 0, &d), -EINVAL);
	zassert_equal(timer_div_for_rate(0, 1000, &d), -EINVAL);
	zassert_equal(timer_div_for_rate(TIM_CLK, TIM_CLK, &d), -EINVAL); /* 1 tick */
}

ZTEST(rate, test_one_hz_uses_large_prescaler)
{
	/* far below the protocol minimum, but the divider maths must still be
	 * right: 72 MHz = 1099 x 65514 ticks */
	struct timer_div d;

	zassert_ok(timer_div_for_rate(TIM_CLK, 1, &d));
	zassert_equal(d.psc, 1098);
	zassert_equal(d.actual_hz, 1);
}
