/* scope_view.c - see scope_view.h. */
#include "scope_view.h"

#include <string.h>

#include "scope_proto.h"

size_t scope_view_find_trigger(const uint16_t *s, size_t n, uint16_t level,
                               size_t from, size_t to)
{
	if (to > n) {
		to = n;
	}
	for (size_t i = (from == 0 ? 1 : from + 1); i < to; i++) {
		if (s[i - 1] < level && s[i] >= level) {
			return i;
		}
	}
	return SCOPE_VIEW_NO_TRIGGER;
}

size_t scope_view_buffer_size(unsigned width, unsigned height)
{
	return ((size_t)width + 1u) * height + 1u;
}

/* Row 0 is the top of the screen (full scale), row height-1 is 0 V. */
static unsigned value_to_row(uint16_t v, unsigned height)
{
	if (v > SCOPE_ADC_MAX) {
		v = SCOPE_ADC_MAX;
	}
	unsigned from_bottom = (unsigned)(((uint32_t)v * (height - 1u) + SCOPE_ADC_MAX / 2u) /
					  SCOPE_ADC_MAX);

	return height - 1u - from_bottom;
}

static void column_range(const uint16_t *s, size_t n, unsigned col, unsigned width,
                         uint16_t *lo, uint16_t *hi)
{
	size_t start = (size_t)col * n / width;
	size_t end = ((size_t)col + 1u) * n / width;

	if (end <= start) {
		end = start + 1u; /* fewer samples than columns: repeat */
	}
	*lo = UINT16_MAX;
	*hi = 0;
	for (size_t i = start; i < end; i++) {
		*lo = s[i] < *lo ? s[i] : *lo;
		*hi = s[i] > *hi ? s[i] : *hi;
	}
}

int scope_view_render(const uint16_t *s, size_t n, unsigned width, unsigned height,
                      char *out, size_t out_size)
{
	if (s == NULL || out == NULL || n == 0 || width < 2 || height < 2 ||
	    out_size < scope_view_buffer_size(width, height)) {
		return -1;
	}
	for (unsigned r = 0; r < height; r++) {
		char *line = &out[(size_t)r * (width + 1u)];

		memset(line, ' ', width);
		line[width] = '\n';
	}
	out[(size_t)height * (width + 1u)] = '\0';

	for (unsigned c = 0; c < width; c++) {
		uint16_t lo;
		uint16_t hi;

		column_range(s, n, c, width, &lo, &hi);
		for (unsigned r = value_to_row(hi, height); r <= value_to_row(lo, height); r++) {
			out[(size_t)r * (width + 1u) + c] = '#';
		}
	}
	return 0;
}
