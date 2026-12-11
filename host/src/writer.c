/* writer.c - see writer.h. */
#include "writer.h"

#include <errno.h>
#include <inttypes.h>
#include <string.h>
#include <strings.h>

#define CSV_HEADER "sample_index,time_s,adc_code,volts\n"

int scope_format_from_path(const char *path, enum scope_format *fmt)
{
	const char *dot = strrchr(path, '.');
	const char *slash = strrchr(path, '/');

	if (dot == NULL || dot == path || (slash != NULL && dot < slash)) {
		return -1;
	}
	if (strcasecmp(dot, ".csv") == 0) {
		*fmt = SCOPE_FMT_CSV;
		return 0;
	}
	if (strcasecmp(dot, ".bin") == 0) {
		*fmt = SCOPE_FMT_BIN;
		return 0;
	}
	return -1;
}

static void writer_reset(struct scope_writer *w, FILE *f, enum scope_format fmt,
                         uint32_t rate_hz, bool owns)
{
	memset(w, 0, sizeof(*w));
	w->f = f;
	w->owns_file = owns;
	w->fmt = fmt;
	w->rate_hz = rate_hz;
	if (fmt == SCOPE_FMT_CSV && fputs(CSV_HEADER, f) == EOF) {
		w->failed = true;
	}
}

int scope_writer_open(struct scope_writer *w, const char *path, uint32_t rate_hz)
{
	enum scope_format fmt;

	if (scope_format_from_path(path, &fmt) != 0) {
		errno = EINVAL;
		return -1;
	}
	FILE *f = fopen(path, fmt == SCOPE_FMT_BIN ? "wb" : "w");

	if (f == NULL) {
		return -1;
	}
	writer_reset(w, f, fmt, rate_hz, true);
	return 0;
}

void scope_writer_attach(struct scope_writer *w, FILE *f, enum scope_format fmt,
                         uint32_t rate_hz)
{
	writer_reset(w, f, fmt, rate_hz, false);
}

static uint64_t extend_index(struct scope_writer *w, uint32_t idx)
{
	if (w->have_index && idx < w->last_index) {
		w->index_base += UINT64_C(1) << 32; /* the 32-bit counter wrapped */
	}
	w->have_index = true;
	w->last_index = idx;
	return w->index_base + idx;
}

static int write_csv(struct scope_writer *w, const struct scope_header *hdr,
                     const uint8_t *frame)
{
	uint64_t first = extend_index(w, hdr->sample_index);

	for (uint16_t i = 0; i < hdr->sample_count; i++) {
		uint64_t idx = first + i;
		uint16_t code = scope_frame_sample(frame, i);
		double t = (double)idx / (double)w->rate_hz;
		double volts = (double)code * SCOPE_VREF_VOLTS / (double)SCOPE_ADC_MAX;

		if (fprintf(w->f, "%" PRIu64 ",%.6f,%u,%.4f\n", idx, t, code, volts) < 0) {
			return -1;
		}
	}
	w->rows += hdr->sample_count;
	return 0;
}

int scope_writer_frame(struct scope_writer *w, const struct scope_header *hdr,
                       const uint8_t *frame)
{
	int err;

	if (w->fmt == SCOPE_FMT_CSV) {
		err = write_csv(w, hdr, frame);
	} else {
		(void)extend_index(w, hdr->sample_index);
		err = fwrite(frame, 1, SCOPE_FRAME_BYTES, w->f) == SCOPE_FRAME_BYTES ? 0 : -1;
		w->rows += (err == 0);
	}
	if (err != 0) {
		w->failed = true;
	}
	return err;
}

int scope_writer_close(struct scope_writer *w)
{
	bool failed = w->failed || fflush(w->f) != 0 || ferror(w->f);

	if (w->owns_file && fclose(w->f) != 0) {
		failed = true;
	}
	w->f = NULL;
	return failed ? -1 : 0;
}
