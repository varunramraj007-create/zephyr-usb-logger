/*
 * siggen.h - built-in test signal: 50% square wave on PA8 (TIM1 CH1 PWM).
 * Jumper PA8 to PA0 and the logger measures its own known signal.
 */
#ifndef SIGGEN_H
#define SIGGEN_H

#include <stdint.h>

/* Returns 0 or -ENODEV if the PWM device is not ready. */
int siggen_init(void);

/* scope_hw hook: hz within the protocol limits, or 0 to turn it off. */
int siggen_set(void *ctx, uint32_t hz);

#endif /* SIGGEN_H */
