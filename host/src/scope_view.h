/*
 * scope_view.h - a text-mode oscilloscope screen for `scopectl live`.
 *
 * Pure functions (no terminal I/O) so they are unit-tested: find a trigger
 * point so a periodic signal stands still, and draw samples into a
 * width x height character grid. Each column shows the min..max envelope of
 * the samples that fall into it, like a real scope's peak-detect mode.
 */
#ifndef SCOPE_VIEW_H
#define SCOPE_VIEW_H

#include <stddef.h>
#include <stdint.h>

#define SCOPE_VIEW_NO_TRIGGER ((size_t)-1)

/* First i in (from, to) where s[i-1] < level <= s[i] (a rising edge), or
 * SCOPE_VIEW_NO_TRIGGER. */
size_t scope_view_find_trigger(const uint16_t *s, size_t n, uint16_t level,
                               size_t from, size_t to);

/* Bytes needed by scope_view_render(): height lines of width + '\n', + NUL. */
size_t scope_view_buffer_size(unsigned width, unsigned height);

/* Draws n samples (0..SCOPE_ADC_MAX) into out. Returns 0, or -1 if any
 * argument is unusable (n == 0, width/height < 2, out too small). */
int scope_view_render(const uint16_t *s, size_t n, unsigned width, unsigned height,
                      char *out, size_t out_size);

#endif /* SCOPE_VIEW_H */
