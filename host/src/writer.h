/*
 * writer.h - saves a stream to disk.
 *
 *   .csv  one row per sample: sample_index,time_s,adc_code,volts
 *         (lost frames show up as jumps in sample_index)
 *   .bin  the raw protocol frames back to back, SCOPE_FRAME_BYTES each;
 *         compact, lossless and self-describing (every frame has a header)
 *
 * sample_index is extended from the wire's 32 bits to 64, so a recording
 * longer than 2^32 samples (12 h at 100 kHz) keeps counting correctly.
 */
#ifndef WRITER_H
#define WRITER_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "scope_proto.h"

#define SCOPE_VREF_VOLTS 3.3 /* Blue Pill VDDA: full scale of the 12-bit ADC */

enum scope_format {
	SCOPE_FMT_CSV,
	SCOPE_FMT_BIN,
};

struct scope_writer {
	FILE *f;
	bool owns_file;
	enum scope_format fmt;
	uint32_t rate_hz;
	uint64_t rows;        /* samples (csv) or frames (bin) written */
	uint64_t index_base;  /* high part of the 64-bit sample index   */
	uint32_t last_index;
	bool have_index;
	bool failed;          /* a write failed; reported by close      */
};

/* Picks the format from the file extension; returns 0 or -1. */
int scope_format_from_path(const char *path, enum scope_format *fmt);

/* Creates/truncates path. Returns 0, or -1 with errno set. */
int scope_writer_open(struct scope_writer *w, const char *path, uint32_t rate_hz);

/* Writes to an already open stream (stdout, tests); close() won't fclose it. */
void scope_writer_attach(struct scope_writer *w, FILE *f, enum scope_format fmt,
                         uint32_t rate_hz);

/* Appends one validated frame. Returns 0 or -1. */
int scope_writer_frame(struct scope_writer *w, const struct scope_header *hdr,
                       const uint8_t *frame);

/* Flushes (and closes if owned). Returns -1 if any write failed. */
int scope_writer_close(struct scope_writer *w);

#endif /* WRITER_H */
