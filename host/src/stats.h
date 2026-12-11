/*
 * stats.h - per-stream accounting: how much arrived, how much was lost and why.
 *
 * Loss is measured from the frame sequence number, which the firmware
 * increments for every frame it produces, including frames it had to drop.
 * So a gap in seq is the exact number of frames lost anywhere between the ADC
 * and this process (device queue full, USB error, host too slow).
 */
#ifndef STATS_H
#define STATS_H

#include <stdbool.h>
#include <stdint.h>

#include "scope_proto.h"

struct scope_stats {
	uint64_t frames;            /* valid frames received                   */
	uint64_t samples;           /* samples in those frames                 */
	uint64_t lost_frames;       /* frames missing according to seq         */
	uint64_t gap_events;        /* number of separate gaps                 */
	uint64_t bad_frames;        /* frames that failed to decode            */
	uint64_t seq_resyncs;       /* seq jumped backwards (device restarted) */
	uint64_t adc_overrun_flags; /* frames flagged SCOPE_FLAG_ADC_OVERRUN   */
	uint64_t dev_dropped_flags; /* frames flagged SCOPE_FLAG_DEV_DROPPED   */
	uint32_t next_seq;
	bool have_seq;
};

void scope_stats_init(struct scope_stats *s);

/* Accounts one valid frame; returns how many frames were lost just before it. */
uint32_t scope_stats_on_frame(struct scope_stats *s, const struct scope_header *hdr);

void scope_stats_on_bad_frame(struct scope_stats *s);

/* lost / (received + lost), 0.0 when nothing has been seen yet. */
double scope_stats_loss_ratio(const struct scope_stats *s);

#endif /* STATS_H */
