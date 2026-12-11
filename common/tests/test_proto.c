/* test_proto.c - wire format: round trips, byte order and rejection of bad frames. */
#include "scope_proto.h"
#include "test_util.h"

static void make_frame(uint8_t *buf, uint32_t seq, uint16_t count)
{
	struct scope_header hdr = {
		.flags = SCOPE_FLAG_DEV_DROPPED,
		.seq = seq,
		.sample_index = seq * SCOPE_SAMPLES_PER_FRAME,
		.sample_count = count,
	};

	memset(buf, 0, SCOPE_FRAME_BYTES);
	scope_header_encode(&hdr, buf);
	/* count may be deliberately invalid (> a frame); never write past buf */
	for (uint16_t i = 0; i < count && i < SCOPE_SAMPLES_PER_FRAME; i++) {
		scope_put_le16(&buf[SCOPE_HEADER_BYTES + 2u * i], (uint16_t)(i * 16u));
	}
}

static void test_header_round_trip(void)
{
	uint8_t buf[SCOPE_FRAME_BYTES];
	struct scope_header out;

	make_frame(buf, 0xA1B2C3D4u, SCOPE_SAMPLES_PER_FRAME);
	CHECK_EQ_U(scope_header_decode(buf, sizeof(buf), &out), SCOPE_DECODE_OK);
	CHECK_EQ_U(out.flags, SCOPE_FLAG_DEV_DROPPED);
	CHECK_EQ_U(out.seq, 0xA1B2C3D4u);
	CHECK_EQ_U(out.sample_index, 0xA1B2C3D4u * SCOPE_SAMPLES_PER_FRAME);
	CHECK_EQ_U(out.sample_count, SCOPE_SAMPLES_PER_FRAME);
	CHECK_EQ_U(scope_frame_sample(buf, 0), 0);
	CHECK_EQ_U(scope_frame_sample(buf, 247), 247u * 16u);
}

static void test_header_is_little_endian(void)
{
	uint8_t buf[SCOPE_FRAME_BYTES];

	make_frame(buf, 0x04030201u, 0x0102);
	CHECK_EQ_U(buf[0], 0x43); /* magic 0x5343, low byte first */
	CHECK_EQ_U(buf[1], 0x53);
	CHECK_EQ_U(buf[2], SCOPE_PROTO_VERSION);
	CHECK_EQ_U(buf[4], 0x01); /* seq */
	CHECK_EQ_U(buf[7], 0x04);
	CHECK_EQ_U(buf[12], 0x02); /* sample_count */
	CHECK_EQ_U(buf[13], 0x01);
	CHECK_EQ_U(buf[14], 0);    /* reserved */
	CHECK_EQ_U(buf[15], 0);
}

static void test_decode_rejects_bad_frames(void)
{
	uint8_t buf[SCOPE_FRAME_BYTES];
	struct scope_header out;

	make_frame(buf, 1, 10);
	CHECK_EQ_U(scope_header_decode(buf, SCOPE_HEADER_BYTES - 1, &out), SCOPE_DECODE_SHORT);
	/* header fits but the 10 samples do not */
	CHECK_EQ_U(scope_header_decode(buf, SCOPE_HEADER_BYTES + 19, &out), SCOPE_DECODE_SHORT);
	CHECK_EQ_U(scope_header_decode(buf, SCOPE_HEADER_BYTES + 20, &out), SCOPE_DECODE_OK);

	make_frame(buf, 1, 10);
	buf[0] ^= 0xFF;
	CHECK_EQ_U(scope_header_decode(buf, sizeof(buf), &out), SCOPE_DECODE_BAD_MAGIC);

	make_frame(buf, 1, 10);
	buf[2] = SCOPE_PROTO_VERSION + 1;
	CHECK_EQ_U(scope_header_decode(buf, sizeof(buf), &out), SCOPE_DECODE_BAD_VERSION);

	make_frame(buf, 1, 10);
	scope_put_le16(&buf[12], SCOPE_SAMPLES_PER_FRAME + 1);
	CHECK_EQ_U(scope_header_decode(buf, sizeof(buf), &out), SCOPE_DECODE_BAD_COUNT);
}

static void test_decode_null_is_short(void)
{
	struct scope_header out;

	CHECK_EQ_U(scope_header_decode(NULL, 0, &out), SCOPE_DECODE_SHORT);
}

static void test_status_round_trip(void)
{
	uint8_t buf[SCOPE_STATUS_BYTES];
	struct scope_status in = {
		.running = 1,
		.proto_version = SCOPE_PROTO_VERSION,
		.samples_per_frame = SCOPE_SAMPLES_PER_FRAME,
		.rate_hz = 50000,
		.frames_sent = 123456,
		.frames_dropped = 7,
		.adc_overruns = 0xFFFFFFFFu,
		.siggen_hz = 1000,
	};
	struct scope_status out;

	scope_status_encode(&in, buf);
	CHECK(scope_status_decode(buf, sizeof(buf), &out));
	CHECK_EQ_U(out.running, 1);
	CHECK_EQ_U(out.proto_version, SCOPE_PROTO_VERSION);
	CHECK_EQ_U(out.samples_per_frame, SCOPE_SAMPLES_PER_FRAME);
	CHECK_EQ_U(out.rate_hz, 50000);
	CHECK_EQ_U(out.frames_sent, 123456);
	CHECK_EQ_U(out.frames_dropped, 7);
	CHECK_EQ_U(out.adc_overruns, 0xFFFFFFFFu);
	CHECK_EQ_U(out.siggen_hz, 1000);
	CHECK(!scope_status_decode(buf, sizeof(buf) - 1, &out));
}

static void test_siggen_limits(void)
{
	CHECK(scope_siggen_valid(0)); /* off */
	CHECK(!scope_siggen_valid(SCOPE_SIGGEN_MIN_HZ - 1));
	CHECK(scope_siggen_valid(SCOPE_SIGGEN_MIN_HZ));
	CHECK(scope_siggen_valid(SCOPE_SIGGEN_MAX_HZ));
	CHECK(!scope_siggen_valid(SCOPE_SIGGEN_MAX_HZ + 1));
}

static void test_rate_limits(void)
{
	CHECK(!scope_rate_valid(0));
	CHECK(!scope_rate_valid(SCOPE_RATE_MIN_HZ - 1));
	CHECK(scope_rate_valid(SCOPE_RATE_MIN_HZ));
	CHECK(scope_rate_valid(SCOPE_RATE_DEFAULT_HZ));
	CHECK(scope_rate_valid(SCOPE_RATE_MAX_HZ));
	CHECK(!scope_rate_valid(SCOPE_RATE_MAX_HZ + 1));
}

static void test_result_strings(void)
{
	CHECK(strcmp(scope_decode_result_str(SCOPE_DECODE_OK), "ok") == 0);
	CHECK(strcmp(scope_decode_result_str(SCOPE_DECODE_BAD_MAGIC), "bad magic") == 0);
	CHECK(strcmp(scope_decode_result_str((enum scope_decode_result)99), "unknown") == 0);
}

int main(void)
{
	RUN(test_header_round_trip);
	RUN(test_header_is_little_endian);
	RUN(test_decode_rejects_bad_frames);
	RUN(test_decode_null_is_short);
	RUN(test_status_round_trip);
	RUN(test_rate_limits);
	RUN(test_siggen_limits);
	RUN(test_result_strings);
	return TEST_SUMMARY();
}
