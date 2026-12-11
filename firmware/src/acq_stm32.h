/*
 * acq_stm32.h - timer-triggered ADC sampling into a circular DMA buffer.
 *
 *   TIM3 update event --TRGO--> ADC1 conversion of PA0 --DMA1 ch1--> buffer
 *
 * The buffer holds two blocks of SCOPE_SAMPLES_PER_FRAME samples. The DMA
 * half-transfer and transfer-complete interrupts hand each finished half to
 * the block callback (in interrupt context) while the DMA fills the other.
 */
#ifndef ACQ_STM32_H
#define ACQ_STM32_H

#include <stdint.h>

#include "rate.h"

/* Runs in the DMA interrupt. lost_blocks > 0 means the DMA wrapped over
 * that many blocks before the interrupt could run (ISR latency too high). */
typedef void (*acq_block_cb)(void *ctx, const uint16_t *samples, uint16_t n,
                             uint32_t lost_blocks);

/* TIM3 input clock, derived from the board's devicetree clock settings. */
uint32_t acq_stm32_timer_clk_hz(void);

/* One-time setup: clocks, PA0 analog, ADC calibration, DMA interrupt. */
int acq_stm32_init(acq_block_cb cb, void *ctx);

/* scope_hw hooks. */
int acq_stm32_start(void *ctx, const struct timer_div *div);
void acq_stm32_stop(void *ctx);

/* DMA transfer errors seen since boot (should stay 0). */
uint32_t acq_stm32_dma_errors(void);

#endif /* ACQ_STM32_H */
