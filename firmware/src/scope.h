/*
 * scope.h - the device's control logic: rate, start/stop, test signal, status.
 *
 * All hardware sits behind the function pointers in struct scope_hw, so this
 * file is pure C and its ordering rules are unit-tested on native_sim with
 * fakes. On the board, main.c wires in acq_stm32 (TIM3+ADC1+DMA1), siggen
 * (TIM1 PWM) and usb_scope (flushes frames still queued for USB).
 *
 * Called from the USB stack thread (vendor requests) and main (status for
 * the LED); the optional lock/unlock hooks serialise them.
 */
#ifndef SCOPE_H
#define SCOPE_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "framer.h"
#include "rate.h"
#include "scope_proto.h"

struct scope_hw {
	/* Starts timer-triggered sampling at div; 0 or negative errno. */
	int (*acq_start)(void *ctx, const struct timer_div *div);
	/* Stops sampling; after it returns, no more framer_push_block() calls. */
	void (*acq_stop)(void *ctx);
	/* Sets the test signal, 0 = off; 0 or negative errno. */
	int (*siggen_set)(void *ctx, uint32_t hz);
	/* Discards frames queued for (or in flight to) the host. */
	void (*flush)(void *ctx);
	void (*lock)(void *ctx);   /* optional */
	void (*unlock)(void *ctx); /* optional */
	void *ctx;
	uint32_t timer_clk_hz;
};

struct scope {
	struct scope_hw hw;
	struct framer *framer;
	struct timer_div div;   /* for the current rate */
	uint32_t siggen_hz;
	bool running;
	_Atomic uint32_t frames_sent;
};

/* Sets the default rate; returns 0 or -EINVAL if it is unreachable. */
int scope_init(struct scope *s, const struct scope_hw *hw, struct framer *f);

/* -EINVAL for an out-of-range rate, -EBUSY while running. */
int scope_set_rate(struct scope *s, uint32_t rate_hz);

/* (Re)starts from seq 0: stop, flush, reset the framer, start sampling. */
int scope_start(struct scope *s);

/* Idempotent. */
void scope_stop(struct scope *s);

/* -EINVAL for an out-of-range frequency (0 = off is valid). */
int scope_set_siggen(struct scope *s, uint32_t hz);

/* Called by the USB layer each time a frame has been handed to the host. */
void scope_note_frame_sent(struct scope *s);

void scope_get_status(struct scope *s, struct scope_status *st);

#endif /* SCOPE_H */
