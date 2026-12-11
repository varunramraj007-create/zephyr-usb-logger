/* rate.c - see rate.h. */
#include "rate.h"

#include <errno.h>

#define TIMER_REG_MAX 65535u

static uint64_t div_round(uint64_t num, uint64_t den)
{
	return (num + den / 2u) / den;
}

int timer_div_for_rate(uint32_t timer_clk_hz, uint32_t rate_hz, struct timer_div *out)
{
	if (rate_hz == 0u || timer_clk_hz == 0u) {
		return -EINVAL;
	}

	/* total timer ticks per sample, split as (psc + 1) * (arr + 1) */
	uint64_t ticks = div_round(timer_clk_hz, rate_hz);

	if (ticks < 2u) { /* arr must be at least 1 */
		return -EINVAL;
	}

	/* smallest prescaler that lets the period fit in 16 bits keeps the
	 * finest frequency resolution */
	uint64_t psc = (ticks - 1u) / (TIMER_REG_MAX + 1u);
	uint64_t period = div_round(ticks, psc + 1u);

	if (psc > TIMER_REG_MAX || period < 2u || period > TIMER_REG_MAX + 1u) {
		return -EINVAL;
	}
	out->psc = (uint16_t)psc;
	out->arr = (uint16_t)(period - 1u);
	out->actual_hz = (uint32_t)div_round(timer_clk_hz, (psc + 1u) * period);
	return 0;
}
