/*
 * rate.h - turn a requested sample rate into timer prescaler/reload values.
 *
 * The ADC is triggered by a timer update event, so the sample rate is
 *   timer_clk / ((psc + 1) * (arr + 1))
 * with 16-bit psc and arr. Not every rate is exactly reachable; actual_hz
 * reports what the hardware will really do (rounded to the nearest Hz), and
 * that is the rate the firmware reports to the host.
 *
 * Pure C, no Zephyr or hardware dependencies: unit-tested on native_sim.
 */
#ifndef RATE_H
#define RATE_H

#include <stdint.h>

struct timer_div {
	uint16_t psc;       /* prescaler register value (divide by psc + 1) */
	uint16_t arr;       /* auto-reload register value (period arr + 1)  */
	uint32_t actual_hz; /* resulting rate, rounded to the nearest Hz     */
};

/* Returns 0, or -EINVAL if rate_hz is 0 or unreachable from timer_clk_hz. */
int timer_div_for_rate(uint32_t timer_clk_hz, uint32_t rate_hz, struct timer_div *out);

#endif /* RATE_H */
