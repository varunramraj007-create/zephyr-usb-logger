/* siggen.c - see siggen.h. Uses Zephyr's PWM driver on the board's pwm1 node. */
#include "siggen.h"

#include <errno.h>
#include <zephyr/device.h>
#include <zephyr/drivers/pwm.h>

#include "scope_proto.h"

#define PWM_NODE    DT_NODELABEL(pwm1)
#define PWM_CHANNEL 1u /* TIM1 CH1 = PA8 */

static const struct device *const pwm = DEVICE_DT_GET(PWM_NODE);

int siggen_init(void)
{
	return device_is_ready(pwm) ? 0 : -ENODEV;
}

int siggen_set(void *ctx, uint32_t hz)
{
	(void)ctx;
	if (!scope_siggen_valid(hz)) {
		return -EINVAL;
	}
	if (hz == 0u) {
		/* a zero period turns the channel off */
		return pwm_set(pwm, PWM_CHANNEL, 0u, 0u, PWM_POLARITY_NORMAL);
	}

	uint32_t period_ns = (uint32_t)(NSEC_PER_SEC / hz);

	return pwm_set(pwm, PWM_CHANNEL, period_ns, period_ns / 2u, PWM_POLARITY_NORMAL);
}
