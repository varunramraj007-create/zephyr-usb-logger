/* stats.c - see stats.h. */
#include "stats.h"

#include <string.h>

/* A forward jump of 2^31 frames or more is treated as the sequence going
 * backwards (device reset), not as two billion lost frames. */
#define SEQ_BACKWARDS_THRESHOLD 0x80000000u

void scope_stats_init(struct scope_stats *s)
{
	memset(s, 0, sizeof(*s));
}

uint32_t scope_stats_on_frame(struct scope_stats *s, const struct scope_header *hdr)
{
	uint32_t lost = 0;

	if (s->have_seq) {
		uint32_t gap = hdr->seq - s->next_seq; /* wraps correctly at 2^32 */

		if (gap >= SEQ_BACKWARDS_THRESHOLD) {
			s->seq_resyncs++;
		} else if (gap > 0) {
			lost = gap;
			s->lost_frames += gap;
			s->gap_events++;
		}
	}
	s->have_seq = true;
	s->next_seq = hdr->seq + 1u;
	s->frames++;
	s->samples += hdr->sample_count;
	if (hdr->flags & SCOPE_FLAG_ADC_OVERRUN) {
		s->adc_overrun_flags++;
	}
	if (hdr->flags & SCOPE_FLAG_DEV_DROPPED) {
		s->dev_dropped_flags++;
	}
	return lost;
}

void scope_stats_on_bad_frame(struct scope_stats *s)
{
	s->bad_frames++;
}

double scope_stats_loss_ratio(const struct scope_stats *s)
{
	uint64_t total = s->frames + s->lost_frames;

	return total == 0 ? 0.0 : (double)s->lost_frames / (double)total;
}
