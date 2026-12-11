/*
 * main.c - wires the pieces together:
 *
 *   DMA ISR --on_block()--> framer (ring of frames) --TX thread--> USB bulk IN
 *   USB vendor requests --> scope (control logic) --> acq, siggen
 *
 * After setup, main() only drives the status LED: blinking while sampling.
 */
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "acq_stm32.h"
#include "framer.h"
#include "scope.h"
#include "siggen.h"
#include "usb_scope.h"

LOG_MODULE_REGISTER(main, LOG_LEVEL_INF);

/* 8 x 512 B = 4 KiB = 40 ms of buffering at 50 kHz if USB stalls. */
#define FRAME_SLOTS     8
#define LED_PERIOD_MS   250

static uint8_t frame_storage[FRAME_SLOTS][SCOPE_FRAME_BYTES] __aligned(4);
static struct framer framer;
static struct scope scope;
static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);

K_MUTEX_DEFINE(scope_lock);

/* DMA interrupt context. */
static void on_block(void *ctx, const uint16_t *samples, uint16_t n, uint32_t lost_blocks)
{
	ARG_UNUSED(ctx);
	(void)framer_push_block(&framer, samples, n, lost_blocks);
	usb_scope_kick();
}

static void scope_mutex_lock(void *ctx)
{
	ARG_UNUSED(ctx);
	k_mutex_lock(&scope_lock, K_FOREVER);
}

static void scope_mutex_unlock(void *ctx)
{
	ARG_UNUSED(ctx);
	k_mutex_unlock(&scope_lock);
}

static int setup(void)
{
	const struct scope_hw hw = {
		.acq_start = acq_stm32_start,
		.acq_stop = acq_stm32_stop,
		.siggen_set = siggen_set,
		.flush = usb_scope_flush,
		.lock = scope_mutex_lock,
		.unlock = scope_mutex_unlock,
		.ctx = NULL,
		.timer_clk_hz = acq_stm32_timer_clk_hz(),
	};
	int err;

	if (!framer_init(&framer, frame_storage, FRAME_SLOTS)) {
		return -EINVAL;
	}
	err = scope_init(&scope, &hw, &framer);
	if (err != 0) {
		LOG_ERR("default rate unreachable (%d)", err);
		return err;
	}
	err = acq_stm32_init(on_block, NULL);
	if (err != 0) {
		LOG_ERR("ADC/DMA setup failed (%d)", err);
		return err;
	}
	if (siggen_init() != 0 || scope_set_siggen(&scope, SCOPE_SIGGEN_DEFAULT_HZ) != 0) {
		LOG_WRN("test signal unavailable"); /* not fatal: sampling still works */
	}
	return usb_scope_init(&scope, &framer);
}

int main(void)
{
	int err = setup();

	if (err != 0) {
		LOG_ERR("startup failed (%d)", err);
		return err;
	}
	LOG_INF("ready: %u Hz default, test signal %u Hz on PA8",
		SCOPE_RATE_DEFAULT_HZ, SCOPE_SIGGEN_DEFAULT_HZ);

	if (!gpio_is_ready_dt(&led) || gpio_pin_configure_dt(&led, GPIO_OUTPUT_INACTIVE) != 0) {
		return 0; /* no LED: nothing left for main to do */
	}
	for (;;) {
		struct scope_status st;

		scope_get_status(&scope, &st);
		if (st.running) {
			gpio_pin_toggle_dt(&led);
		} else {
			gpio_pin_set_dt(&led, 0);
		}
		k_msleep(LED_PERIOD_MS);
	}
}
