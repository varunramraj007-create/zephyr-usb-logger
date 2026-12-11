/*
 * scope_proto.h - the wire format shared by the firmware and the Linux tool.
 *
 * Every bulk IN transfer carries exactly one frame of SCOPE_FRAME_BYTES:
 *
 *   offset size field
 *   0      2    magic          0x5343 ("SC"), little-endian
 *   2      1    version        SCOPE_PROTO_VERSION
 *   3      1    flags          SCOPE_FLAG_* (events since the previous frame)
 *   4      4    seq            frame counter; counts dropped frames too, so a
 *                              gap in seq on the host is exactly the number
 *                              of frames lost anywhere on the way
 *   8      4    sample_index   index of the first sample since START
 *   12     2    sample_count   number of valid samples in this frame
 *   14     2    reserved       0
 *   16     2*N  samples        12-bit ADC codes, uint16 little-endian
 *
 * All multi-byte fields are little-endian regardless of the CPU, so the
 * encode/decode functions below are the only place that knows the layout.
 */
#ifndef SCOPE_PROTO_H
#define SCOPE_PROTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SCOPE_PROTO_MAGIC   0x5343u
#define SCOPE_PROTO_VERSION 1u

/* USB identity, shared by firmware and host. 1209:0001 is the pid.codes
 * test ID: use your own before distributing hardware. */
#define SCOPE_USB_VID 0x1209
#define SCOPE_USB_PID 0x0001

#define SCOPE_HEADER_BYTES       16u
#define SCOPE_SAMPLES_PER_FRAME  248u
#define SCOPE_FRAME_BYTES        (SCOPE_HEADER_BYTES + 2u * SCOPE_SAMPLES_PER_FRAME)

/* A frame is a whole number of full-speed bulk packets, so the host's
 * transfer completes on length and never needs a zero-length packet. */
#define SCOPE_USB_PACKET_BYTES 64u
_Static_assert(SCOPE_FRAME_BYTES % SCOPE_USB_PACKET_BYTES == 0,
               "frame must be a multiple of the bulk packet size");

#define SCOPE_ADC_MAX 4095u

/* Flags report events that happened since the previous frame was built. */
#define SCOPE_FLAG_ADC_OVERRUN 0x01u /* DMA overwrote a half-buffer unread     */
#define SCOPE_FLAG_DEV_DROPPED 0x02u /* device discarded frames (USB too slow) */

/* Sample-rate limits, enforced by the firmware and checked by the tool. */
#define SCOPE_RATE_MIN_HZ     100u
#define SCOPE_RATE_MAX_HZ     100000u
#define SCOPE_RATE_DEFAULT_HZ 20000u

/* Vendor control requests (bmRequestType: vendor, recipient interface). */
enum scope_request {
	SCOPE_REQ_SET_RATE   = 0x01, /* OUT, 4-byte LE rate in Hz */
	SCOPE_REQ_START      = 0x02, /* no data stage             */
	SCOPE_REQ_STOP       = 0x03, /* no data stage             */
	SCOPE_REQ_GET_STATUS = 0x04, /* IN, SCOPE_STATUS_BYTES    */
	SCOPE_REQ_SET_SIGGEN = 0x05, /* OUT, 4-byte LE Hz, 0 = off */
};

/* Built-in test signal: a 50% square wave on PA8 (TIM1 CH1). */
#define SCOPE_SIGGEN_MIN_HZ     20u
#define SCOPE_SIGGEN_MAX_HZ     20000u
#define SCOPE_SIGGEN_DEFAULT_HZ 1000u

#define SCOPE_STATUS_BYTES 24u

struct scope_status {
	uint8_t running;          /* 1 while sampling                       */
	uint8_t proto_version;    /* SCOPE_PROTO_VERSION of the firmware     */
	uint16_t samples_per_frame;
	uint32_t rate_hz;
	uint32_t frames_sent;     /* frames handed to USB since START        */
	uint32_t frames_dropped;  /* frames discarded on the device          */
	uint32_t adc_overruns;    /* half-buffers lost before they were read */
	uint32_t siggen_hz;       /* test signal frequency, 0 = off          */
};

struct scope_header {
	uint8_t flags;
	uint32_t seq;
	uint32_t sample_index;
	uint16_t sample_count;
};

enum scope_decode_result {
	SCOPE_DECODE_OK = 0,
	SCOPE_DECODE_SHORT,       /* fewer bytes than the header + samples  */
	SCOPE_DECODE_BAD_MAGIC,
	SCOPE_DECODE_BAD_VERSION,
	SCOPE_DECODE_BAD_COUNT,   /* sample_count > SCOPE_SAMPLES_PER_FRAME */
};

/* Writes the 16-byte header into out[0..15]. */
void scope_header_encode(const struct scope_header *hdr, uint8_t *out);

/* Validates and parses a received frame of len bytes. */
enum scope_decode_result scope_header_decode(const uint8_t *buf, size_t len,
                                             struct scope_header *hdr);

/* Reads sample i from a validated frame. */
uint16_t scope_frame_sample(const uint8_t *frame, uint16_t i);

void scope_status_encode(const struct scope_status *st, uint8_t *out);
bool scope_status_decode(const uint8_t *buf, size_t len, struct scope_status *st);

bool scope_rate_valid(uint32_t rate_hz);

/* 0 (off) or within [SCOPE_SIGGEN_MIN_HZ, SCOPE_SIGGEN_MAX_HZ]. */
bool scope_siggen_valid(uint32_t hz);

const char *scope_decode_result_str(enum scope_decode_result r);

/* Little-endian helpers, also used by the firmware's control handler. */
static inline void scope_put_le16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static inline void scope_put_le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static inline uint16_t scope_get_le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

static inline uint32_t scope_get_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

#ifdef __cplusplus
}
#endif

#endif /* SCOPE_PROTO_H */
