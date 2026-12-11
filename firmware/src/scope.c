/* scope.c - see scope.h. */
#include "scope.h"

#include <errno.h>

static void lock(struct scope *s)
{
	if (s->hw.lock != NULL) {
		s->hw.lock(s->hw.ctx);
	}
}

static void unlock(struct scope *s)
{
	if (s->hw.unlock != NULL) {
		s->hw.unlock(s->hw.ctx);
	}
}

int scope_init(struct scope *s, const struct scope_hw *hw, struct framer *f)
{
	s->hw = *hw;
	s->framer = f;
	s->siggen_hz = 0u;
	s->running = false;
	atomic_init(&s->frames_sent, 0u);
	return timer_div_for_rate(hw->timer_clk_hz, SCOPE_RATE_DEFAULT_HZ, &s->div);
}

int scope_set_rate(struct scope *s, uint32_t rate_hz)
{
	struct timer_div div;
	int err = 0;

	if (!scope_rate_valid(rate_hz) ||
	    timer_div_for_rate(s->hw.timer_clk_hz, rate_hz, &div) != 0) {
		return -EINVAL;
	}
	lock(s);
	if (s->running) {
		err = -EBUSY;
	} else {
		s->div = div;
	}
	unlock(s);
	return err;
}

static void stop_locked(struct scope *s)
{
	if (s->running) {
		s->hw.acq_stop(s->hw.ctx);
		s->running = false;
	}
}

int scope_start(struct scope *s)
{
	int err;

	lock(s);
	/* Order matters: the producer (DMA ISR) must be stopped before the
	 * queue is flushed and the framer reset, or a stale frame could slip
	 * in with an old sequence number. */
	stop_locked(s);
	s->hw.flush(s->hw.ctx);
	framer_reset_producer(s->framer);
	atomic_store_explicit(&s->frames_sent, 0u, memory_order_relaxed);
	err = s->hw.acq_start(s->hw.ctx, &s->div);
	s->running = (err == 0);
	unlock(s);
	return err;
}

void scope_stop(struct scope *s)
{
	lock(s);
	stop_locked(s);
	unlock(s);
}

int scope_set_siggen(struct scope *s, uint32_t hz)
{
	int err;

	if (!scope_siggen_valid(hz)) {
		return -EINVAL;
	}
	lock(s);
	err = s->hw.siggen_set(s->hw.ctx, hz);
	if (err == 0) {
		s->siggen_hz = hz;
	}
	unlock(s);
	return err;
}

void scope_note_frame_sent(struct scope *s)
{
	atomic_fetch_add_explicit(&s->frames_sent, 1u, memory_order_relaxed);
}

void scope_get_status(struct scope *s, struct scope_status *st)
{
	lock(s);
	st->running = s->running ? 1u : 0u;
	st->proto_version = SCOPE_PROTO_VERSION;
	st->samples_per_frame = SCOPE_SAMPLES_PER_FRAME;
	st->rate_hz = s->div.actual_hz;
	st->frames_sent = atomic_load_explicit(&s->frames_sent, memory_order_relaxed);
	st->frames_dropped = atomic_load_explicit(&s->framer->frames_dropped,
						  memory_order_relaxed);
	st->adc_overruns = atomic_load_explicit(&s->framer->adc_overruns,
						memory_order_relaxed);
	st->siggen_hz = s->siggen_hz;
	unlock(s);
}
