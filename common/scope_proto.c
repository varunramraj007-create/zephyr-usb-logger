/* scope_proto.c - encode/decode for the frame and status layouts in scope_proto.h. */
#include "scope_proto.h"

void scope_header_encode(const struct scope_header *hdr, uint8_t *out)
{
	scope_put_le16(&out[0], SCOPE_PROTO_MAGIC);
	out[2] = SCOPE_PROTO_VERSION;
	out[3] = hdr->flags;
	scope_put_le32(&out[4], hdr->seq);
	scope_put_le32(&out[8], hdr->sample_index);
	scope_put_le16(&out[12], hdr->sample_count);
	scope_put_le16(&out[14], 0u);
}

enum scope_decode_result scope_header_decode(const uint8_t *buf, size_t len,
                                             struct scope_header *hdr)
{
	if (buf == NULL || len < SCOPE_HEADER_BYTES) {
		return SCOPE_DECODE_SHORT;
	}
	if (scope_get_le16(&buf[0]) != SCOPE_PROTO_MAGIC) {
		return SCOPE_DECODE_BAD_MAGIC;
	}
	if (buf[2] != SCOPE_PROTO_VERSION) {
		return SCOPE_DECODE_BAD_VERSION;
	}

	uint16_t count = scope_get_le16(&buf[12]);

	if (count > SCOPE_SAMPLES_PER_FRAME) {
		return SCOPE_DECODE_BAD_COUNT;
	}
	if (len < SCOPE_HEADER_BYTES + 2u * (size_t)count) {
		return SCOPE_DECODE_SHORT;
	}
	hdr->flags = buf[3];
	hdr->seq = scope_get_le32(&buf[4]);
	hdr->sample_index = scope_get_le32(&buf[8]);
	hdr->sample_count = count;
	return SCOPE_DECODE_OK;
}

uint16_t scope_frame_sample(const uint8_t *frame, uint16_t i)
{
	return scope_get_le16(&frame[SCOPE_HEADER_BYTES + 2u * (size_t)i]);
}

void scope_status_encode(const struct scope_status *st, uint8_t *out)
{
	out[0] = st->running;
	out[1] = st->proto_version;
	scope_put_le16(&out[2], st->samples_per_frame);
	scope_put_le32(&out[4], st->rate_hz);
	scope_put_le32(&out[8], st->frames_sent);
	scope_put_le32(&out[12], st->frames_dropped);
	scope_put_le32(&out[16], st->adc_overruns);
	scope_put_le32(&out[20], st->siggen_hz);
}

bool scope_status_decode(const uint8_t *buf, size_t len, struct scope_status *st)
{
	if (buf == NULL || len < SCOPE_STATUS_BYTES) {
		return false;
	}
	st->running = buf[0];
	st->proto_version = buf[1];
	st->samples_per_frame = scope_get_le16(&buf[2]);
	st->rate_hz = scope_get_le32(&buf[4]);
	st->frames_sent = scope_get_le32(&buf[8]);
	st->frames_dropped = scope_get_le32(&buf[12]);
	st->adc_overruns = scope_get_le32(&buf[16]);
	st->siggen_hz = scope_get_le32(&buf[20]);
	return true;
}

bool scope_rate_valid(uint32_t rate_hz)
{
	return rate_hz >= SCOPE_RATE_MIN_HZ && rate_hz <= SCOPE_RATE_MAX_HZ;
}

bool scope_siggen_valid(uint32_t hz)
{
	return hz == 0u || (hz >= SCOPE_SIGGEN_MIN_HZ && hz <= SCOPE_SIGGEN_MAX_HZ);
}

const char *scope_decode_result_str(enum scope_decode_result r)
{
	switch (r) {
	case SCOPE_DECODE_OK:          return "ok";
	case SCOPE_DECODE_SHORT:       return "short frame";
	case SCOPE_DECODE_BAD_MAGIC:   return "bad magic";
	case SCOPE_DECODE_BAD_VERSION: return "protocol version mismatch";
	case SCOPE_DECODE_BAD_COUNT:   return "bad sample count";
	}
	return "unknown";
}
