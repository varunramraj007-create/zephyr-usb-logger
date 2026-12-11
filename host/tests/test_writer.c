/* test_writer.c - CSV and binary output, gaps, 64-bit index extension, errors. */
#include <stdlib.h>

#include "test_util.h"
#include "writer.h"

static void make_frame(uint8_t *frame, struct scope_header *hdr, uint32_t seq,
                       uint32_t sample_index, uint16_t count)
{
	hdr->flags = 0;
	hdr->seq = seq;
	hdr->sample_index = sample_index;
	hdr->sample_count = count;
	memset(frame, 0, SCOPE_FRAME_BYTES);
	scope_header_encode(hdr, frame);
	for (uint16_t i = 0; i < count; i++) {
		scope_put_le16(&frame[SCOPE_HEADER_BYTES + 2u * i], (uint16_t)(i == 0 ? 4095 : i));
	}
}

static size_t count_lines(FILE *f)
{
	size_t n = 0;
	int c;

	rewind(f);
	while ((c = fgetc(f)) != EOF) {
		n += (c == '\n');
	}
	return n;
}

static void read_line(FILE *f, size_t which, char *buf, size_t len)
{
	rewind(f);
	for (size_t i = 0; i <= which; i++) {
		if (fgets(buf, (int)len, f) == NULL) {
			buf[0] = '\0';
			return;
		}
	}
}

static void test_format_from_path(void)
{
	enum scope_format fmt;

	CHECK(scope_format_from_path("run.csv", &fmt) == 0 && fmt == SCOPE_FMT_CSV);
	CHECK(scope_format_from_path("/tmp/a.b/run.bin", &fmt) == 0 && fmt == SCOPE_FMT_BIN);
	CHECK(scope_format_from_path("RUN.CSV", &fmt) == 0 && fmt == SCOPE_FMT_CSV);
	CHECK(scope_format_from_path("run.txt", &fmt) != 0);
	CHECK(scope_format_from_path("csv", &fmt) != 0);
	CHECK(scope_format_from_path("", &fmt) != 0);
}

static void test_csv_rows_and_values(void)
{
	FILE *f = tmpfile();
	struct scope_writer w;
	struct scope_header hdr;
	uint8_t frame[SCOPE_FRAME_BYTES];
	char line[128];

	CHECK(f != NULL);
	if (f == NULL) {
		return;
	}
	scope_writer_attach(&w, f, SCOPE_FMT_CSV, 20000);
	make_frame(frame, &hdr, 0, 0, 3);
	CHECK(scope_writer_frame(&w, &hdr, frame) == 0);
	make_frame(frame, &hdr, 2, 496, 3); /* frame 1 was lost: index jumps */
	CHECK(scope_writer_frame(&w, &hdr, frame) == 0);
	CHECK(scope_writer_close(&w) == 0);
	CHECK_EQ_U(w.rows, 6);

	CHECK_EQ_U(count_lines(f), 7); /* header + 6 samples */
	read_line(f, 0, line, sizeof(line));
	CHECK(strcmp(line, "sample_index,time_s,adc_code,volts\n") == 0);
	read_line(f, 1, line, sizeof(line));
	CHECK(strcmp(line, "0,0.000000,4095,3.3000\n") == 0);
	read_line(f, 4, line, sizeof(line));
	CHECK(strcmp(line, "496,0.024800,4095,3.3000\n") == 0);
	fclose(f);
}

static void test_bin_is_raw_frames(void)
{
	FILE *f = tmpfile();
	struct scope_writer w;
	struct scope_header hdr;
	uint8_t frame[SCOPE_FRAME_BYTES];
	uint8_t back[SCOPE_FRAME_BYTES];

	CHECK(f != NULL);
	if (f == NULL) {
		return;
	}
	scope_writer_attach(&w, f, SCOPE_FMT_BIN, 20000);
	for (uint32_t i = 0; i < 3; i++) {
		make_frame(frame, &hdr, i, i * SCOPE_SAMPLES_PER_FRAME, SCOPE_SAMPLES_PER_FRAME);
		CHECK(scope_writer_frame(&w, &hdr, frame) == 0);
	}
	CHECK(scope_writer_close(&w) == 0);
	CHECK_EQ_U(ftell(f), 3 * SCOPE_FRAME_BYTES);

	fseek(f, 2 * SCOPE_FRAME_BYTES, SEEK_SET);
	CHECK_EQ_U(fread(back, 1, sizeof(back), f), sizeof(back));
	CHECK(memcmp(back, frame, sizeof(back)) == 0);
	fclose(f);
}

static void test_index_extends_past_32_bits(void)
{
	FILE *f = tmpfile();
	struct scope_writer w;
	struct scope_header hdr;
	uint8_t frame[SCOPE_FRAME_BYTES];
	char line[128];

	CHECK(f != NULL);
	if (f == NULL) {
		return;
	}
	scope_writer_attach(&w, f, SCOPE_FMT_CSV, 100000);
	make_frame(frame, &hdr, 0, 0xFFFFFFF0u, 1);
	CHECK(scope_writer_frame(&w, &hdr, frame) == 0);
	make_frame(frame, &hdr, 1, 0x00000010u, 1); /* wrapped */
	CHECK(scope_writer_frame(&w, &hdr, frame) == 0);
	CHECK(scope_writer_close(&w) == 0);
	read_line(f, 2, line, sizeof(line));
	CHECK(strncmp(line, "4294967312,", 11) == 0); /* 2^32 + 16 */
	fclose(f);
}

static void test_open_reports_errors(void)
{
	struct scope_writer w;

	CHECK(scope_writer_open(&w, "/nonexistent-dir/x.csv", 20000) != 0);
	CHECK(scope_writer_open(&w, "x.txt", 20000) != 0);
}

static void test_write_failure_is_reported(void)
{
	/* /dev/full accepts the open, then every write fails with ENOSPC */
	struct scope_writer w;
	struct scope_header hdr;
	uint8_t frame[SCOPE_FRAME_BYTES];
	FILE *f = fopen("/dev/full", "w");

	if (f == NULL) {
		printf("  (skipped: no /dev/full)\n");
		return;
	}
	scope_writer_attach(&w, f, SCOPE_FMT_BIN, 20000);
	make_frame(frame, &hdr, 0, 0, SCOPE_SAMPLES_PER_FRAME);
	for (int i = 0; i < 64; i++) { /* exceed stdio's buffer */
		(void)scope_writer_frame(&w, &hdr, frame);
	}
	CHECK(scope_writer_close(&w) != 0);
	fclose(f);
}

int main(void)
{
	RUN(test_format_from_path);
	RUN(test_csv_rows_and_values);
	RUN(test_bin_is_raw_frames);
	RUN(test_index_extends_past_32_bits);
	RUN(test_open_reports_errors);
	RUN(test_write_failure_is_reported);
	return TEST_SUMMARY();
}
