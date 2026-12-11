/*
 * acq_stm32.c - TIM3 -> ADC1 -> DMA1 channel 1 on the STM32F103, using the
 * STM32Cube LL headers directly. Zephyr's own ADC and DMA drivers are kept
 * out of the build so this file owns the peripherals and the DMA interrupt.
 */
#include "acq_stm32.h"

#include <errno.h>
#include <zephyr/devicetree.h>
#include <zephyr/irq.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#include <stm32_ll_adc.h>
#include <stm32_ll_bus.h>
#include <stm32_ll_dma.h>
#include <stm32_ll_gpio.h>
#include <stm32_ll_rcc.h>
#include <stm32_ll_tim.h>

#include "scope_proto.h"

BUILD_ASSERT(!IS_ENABLED(CONFIG_DMA_STM32), "Zephyr's DMA driver would claim DMA1 ch1");
BUILD_ASSERT(!IS_ENABLED(CONFIG_ADC_STM32), "Zephyr's ADC driver would claim ADC1");

/* ---- clocks, from the board devicetree -------------------------------- */
#define RCC_NODE  DT_NODELABEL(rcc)
#define HCLK_HZ   (DT_PROP(RCC_NODE, clock_frequency) / DT_PROP(RCC_NODE, ahb_prescaler))
#define APB1_PRE  DT_PROP(RCC_NODE, apb1_prescaler)
#define APB2_PRE  DT_PROP(RCC_NODE, apb2_prescaler)
/* STM32 rule: timer clock = APB clock, doubled when the APB prescaler > 1 */
#define TIM3_CLK_HZ (APB1_PRE == 1 ? HCLK_HZ : (HCLK_HZ / APB1_PRE) * 2)

#define ADC_PRESCALER 6u
#define ADC_CLK_HZ    ((HCLK_HZ / APB2_PRE) / ADC_PRESCALER)
BUILD_ASSERT(ADC_CLK_HZ <= 14000000, "STM32F1 ADC clock limit is 14 MHz");

/* 28.5 sampling cycles + 12.5 conversion cycles = 41 ADC clocks per sample */
#define ADC_CYCLES_PER_SAMPLE 41u
BUILD_ASSERT((uint64_t)SCOPE_RATE_MAX_HZ * ADC_CYCLES_PER_SAMPLE < ADC_CLK_HZ,
	     "ADC conversion is too slow for SCOPE_RATE_MAX_HZ");

/* ---- DMA interrupt, from the devicetree (DMA1 channel 1 = index 0) ---- */
#define DMA_NODE     DT_NODELABEL(dma1)
#define DMA_CH1_IRQ  DT_IRQ_BY_IDX(DMA_NODE, 0, irq)
#define DMA_IRQ_PRIO 0 /* highest: a late interrupt costs samples */
BUILD_ASSERT(DMA_CH1_IRQ == DMA1_Channel1_IRQn, "devicetree/CMSIS IRQ mismatch");

#define BLOCK              SCOPE_SAMPLES_PER_FRAME
#define ADC_STAB_US        2u    /* tSTAB is 1 us max (datasheet) */
#define CAL_TIMEOUT_US     1000u

static uint16_t dma_buf[2 * BLOCK] __aligned(4);
static acq_block_cb block_cb;
static void *block_ctx;
static atomic_t dma_errors;

uint32_t acq_stm32_timer_clk_hz(void)
{
	return TIM3_CLK_HZ;
}

uint32_t acq_stm32_dma_errors(void)
{
	return (uint32_t)atomic_get(&dma_errors);
}

static void dma1_ch1_isr(const void *arg)
{
	ARG_UNUSED(arg);

	/* read the flags once and clear exactly those, so a flag that sets
	 * between the read and the clear is not lost */
	bool ht = LL_DMA_IsActiveFlag_HT1(DMA1) != 0u;
	bool tc = LL_DMA_IsActiveFlag_TC1(DMA1) != 0u;
	bool te = LL_DMA_IsActiveFlag_TE1(DMA1) != 0u;

	if (ht) {
		LL_DMA_ClearFlag_HT1(DMA1);
	}
	if (tc) {
		LL_DMA_ClearFlag_TC1(DMA1);
	}
	/*
	 * Known limits, to be checked on hardware (docs/HARDWARE_CHECKLIST.md):
	 *  - TE only happens on a bus error, i.e. a bad DMA address. Both
	 *    addresses are fixed (ADC1->DR, a static buffer), so it should never
	 *    fire; if it does, the F1 has disabled the channel and sampling
	 *    stays stopped until the next START. It is counted, not recovered.
	 *  - A late ISR is detected only when both halves completed (ht && tc).
	 *    A delay longer than a whole buffer period would go unflagged; at
	 *    priority 0 with a 496-sample buffer (~5 ms at 100 kHz) that needs a >5 ms
	 *    interrupt lock, which nothing in this firmware takes.
	 */
	if (te) {
		LL_DMA_ClearFlag_TE1(DMA1);
		atomic_inc(&dma_errors);
		return;
	}

	if (ht && tc) {
		/* Both halves finished before we ran: the first half is
		 * already being overwritten, the second is still intact. */
		block_cb(block_ctx, &dma_buf[BLOCK], BLOCK, 1u);
	} else if (ht) {
		block_cb(block_ctx, &dma_buf[0], BLOCK, 0u);
	} else if (tc) {
		block_cb(block_ctx, &dma_buf[BLOCK], BLOCK, 0u);
	}
}

static void adc_configure(void)
{
	if (LL_ADC_IsEnabled(ADC1)) {
		LL_ADC_Disable(ADC1);
	}
	LL_ADC_SetDataAlignment(ADC1, LL_ADC_DATA_ALIGN_RIGHT);
	LL_ADC_SetSequencersScanMode(ADC1, LL_ADC_SEQ_SCAN_DISABLE);
	LL_ADC_REG_SetTriggerSource(ADC1, LL_ADC_REG_TRIG_EXT_TIM3_TRGO);
	LL_ADC_REG_SetContinuousMode(ADC1, LL_ADC_REG_CONV_SINGLE);
	LL_ADC_REG_SetDMATransfer(ADC1, LL_ADC_REG_DMA_TRANSFER_UNLIMITED);
	LL_ADC_REG_SetSequencerLength(ADC1, LL_ADC_REG_SEQ_SCAN_DISABLE);
	LL_ADC_REG_SetSequencerRanks(ADC1, LL_ADC_REG_RANK_1, LL_ADC_CHANNEL_0);
	LL_ADC_SetChannelSamplingTime(ADC1, LL_ADC_CHANNEL_0, LL_ADC_SAMPLINGTIME_28CYCLES_5);
}

static int adc_power_up_and_calibrate(void)
{
	LL_ADC_Enable(ADC1);
	k_busy_wait(ADC_STAB_US); /* also covers the 2 ADC clocks needed before CAL */
	LL_ADC_StartCalibration(ADC1);
	for (uint32_t waited = 0; LL_ADC_IsCalibrationOnGoing(ADC1) != 0u; waited++) {
		if (waited >= CAL_TIMEOUT_US) {
			return -ETIMEDOUT;
		}
		k_busy_wait(1);
	}
	return 0;
}

int acq_stm32_init(acq_block_cb cb, void *ctx)
{
	if (cb == NULL) {
		return -EINVAL;
	}
	block_cb = cb;
	block_ctx = ctx;

	LL_APB2_GRP1_EnableClock(LL_APB2_GRP1_PERIPH_GPIOA | LL_APB2_GRP1_PERIPH_ADC1);
	LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_TIM3);
	LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_DMA1);
	LL_RCC_SetADCClockSource(LL_RCC_ADC_CLKSRC_PCLK2_DIV_6);
	LL_GPIO_SetPinMode(GPIOA, LL_GPIO_PIN_0, LL_GPIO_MODE_ANALOG);

	LL_TIM_SetCounterMode(TIM3, LL_TIM_COUNTERMODE_UP);
	LL_TIM_SetTriggerOutput(TIM3, LL_TIM_TRGO_UPDATE);

	adc_configure();
	int err = adc_power_up_and_calibrate();

	if (err != 0) {
		return err;
	}
	IRQ_CONNECT(DMA_CH1_IRQ, DMA_IRQ_PRIO, dma1_ch1_isr, NULL, 0);
	irq_enable(DMA_CH1_IRQ);
	return 0;
}

static void dma_configure(void)
{
	LL_DMA_ConfigTransfer(DMA1, LL_DMA_CHANNEL_1,
			      LL_DMA_DIRECTION_PERIPH_TO_MEMORY | LL_DMA_MODE_CIRCULAR |
			      LL_DMA_PERIPH_NOINCREMENT | LL_DMA_MEMORY_INCREMENT |
			      LL_DMA_PDATAALIGN_HALFWORD | LL_DMA_MDATAALIGN_HALFWORD |
			      LL_DMA_PRIORITY_HIGH);
	LL_DMA_ConfigAddresses(DMA1, LL_DMA_CHANNEL_1,
			       LL_ADC_DMA_GetRegAddr(ADC1, LL_ADC_DMA_REG_REGULAR_DATA),
			       (uint32_t)(uintptr_t)dma_buf, LL_DMA_DIRECTION_PERIPH_TO_MEMORY);
	LL_DMA_SetDataLength(DMA1, LL_DMA_CHANNEL_1, ARRAY_SIZE(dma_buf));
	LL_DMA_ClearFlag_GI1(DMA1);
	LL_DMA_EnableIT_HT(DMA1, LL_DMA_CHANNEL_1);
	LL_DMA_EnableIT_TC(DMA1, LL_DMA_CHANNEL_1);
	LL_DMA_EnableIT_TE(DMA1, LL_DMA_CHANNEL_1);
}

int acq_stm32_start(void *ctx, const struct timer_div *div)
{
	ARG_UNUSED(ctx);
	acq_stm32_stop(NULL);
	dma_configure();

	LL_TIM_SetPrescaler(TIM3, div->psc);
	LL_TIM_SetAutoReload(TIM3, div->arr);
	LL_TIM_SetCounter(TIM3, 0);
	/* load the prescaler now; its TRGO is harmless because the ADC's
	 * external trigger is still disarmed */
	LL_TIM_GenerateEvent_UPDATE(TIM3);
	LL_TIM_ClearFlag_UPDATE(TIM3);

	/* drop any conversion result left over from the previous run, or the
	 * DMA would take it as the first sample */
	(void)LL_ADC_REG_ReadConversionData12(ADC1);

	LL_DMA_EnableChannel(DMA1, LL_DMA_CHANNEL_1);
	LL_ADC_REG_StartConversionExtTrig(ADC1, LL_ADC_REG_TRIG_EXT_RISING);
	LL_TIM_EnableCounter(TIM3);
	return 0;
}

void acq_stm32_stop(void *ctx)
{
	ARG_UNUSED(ctx);
	LL_TIM_DisableCounter(TIM3);
	LL_ADC_REG_StopConversionExtTrig(ADC1);
	LL_DMA_DisableChannel(DMA1, LL_DMA_CHANNEL_1);
	LL_DMA_ClearFlag_GI1(DMA1);
	NVIC_ClearPendingIRQ(DMA_CH1_IRQ);
}
