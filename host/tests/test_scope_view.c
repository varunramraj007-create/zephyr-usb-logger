/* test_scope_view.c - trigger search and the character-grid renderer. */
#include <stdlib.h>

#include "scope_proto.h"
#include "scope_view.h"
#include "test_util.h"

#define W 40
#define H 10

static char grid[(W + 1) * H + 1];

static char cell(unsigned col, unsigned row)
{
	return grid[row * (W + 1) + col];
}

static unsigned rows_marked_in_col(unsigned col)
{
	unsigned n = 0;

	for (unsigned r = 0; r < H; r++) {
		n += cell(col, r) == '#';
	}
	return n;
}

static void test_buffer_size(void)
{
	CHECK_EQ_U(scope_view_buffer_size(W, H), sizeof(grid));
}

static void test_flat_signal_is_one_row(void)
{
	uint16_t s[200];

	for (size_t i = 0; i < 200; i++) {
		s[i] = 2048;
	}
	CHECK(scope_view_render(s, 200, W, H, grid, sizeof(grid)) == 0);
	for (unsigned c = 0; c < W; c++) {
		CHECK_EQ_U(rows_marked_in_col(c), 1);
	}
	CHECK(cell(0, H / 2) == '#' || cell(0, H / 2 - 1) == '#');
	CHECK(grid[W] == '\n');
	CHECK(grid[sizeof(grid) - 1] == '\0');
}

static void test_full_scale_toggle_fills_columns(void)
{
	uint16_t s[2 * W];

	for (size_t i = 0; i < 2 * W; i++) {
		s[i] = (i % 2) ? SCOPE_ADC_MAX : 0;
	}
	CHECK(scope_view_render(s, 2 * W, W, H, grid, sizeof(grid)) == 0);
	for (unsigned c = 0; c < W; c++) {
		CHECK_EQ_U(rows_marked_in_col(c), H);
	}
}

static void test_ramp_goes_bottom_left_to_top_right(void)
{
	uint16_t s[W];

	for (size_t i = 0; i < W; i++) {
		s[i] = (uint16_t)(i * SCOPE_ADC_MAX / (W - 1));
	}
	CHECK(scope_view_render(s, W, W, H, grid, sizeof(grid)) == 0);
	CHECK(cell(0, H - 1) == '#');
	CHECK(cell(W - 1, 0) == '#');
	CHECK(cell(0, 0) == ' ');
}

static void test_fewer_samples_than_columns(void)
{
	uint16_t s[3] = { 0, 2048, 4095 };

	CHECK(scope_view_render(s, 3, W, H, grid, sizeof(grid)) == 0);
	for (unsigned c = 0; c < W; c++) {
		CHECK(rows_marked_in_col(c) >= 1);
	}
}

static void test_out_of_range_samples_are_clamped(void)
{
	uint16_t s[4] = { 65535, 65535, 65535, 65535 };

	CHECK(scope_view_render(s, 4, W, H, grid, sizeof(grid)) == 0);
	CHECK(cell(0, 0) == '#');
}

static void test_render_rejects_bad_arguments(void)
{
	uint16_t s[4] = { 0 };

	CHECK(scope_view_render(s, 0, W, H, grid, sizeof(grid)) != 0);
	CHECK(scope_view_render(s, 4, 1, H, grid, sizeof(grid)) != 0);
	CHECK(scope_view_render(s, 4, W, 1, grid, sizeof(grid)) != 0);
	CHECK(scope_view_render(s, 4, W, H, grid, sizeof(grid) - 1) != 0);
	CHECK(scope_view_render(NULL, 4, W, H, grid, sizeof(grid)) != 0);
}

static void test_trigger_finds_rising_edge(void)
{
	/* falling at 2->3, rising at 5->6 */
	uint16_t s[10] = { 3000, 3000, 3000, 100, 100, 100, 3000, 3000, 100, 3000 };

	CHECK_EQ_U(scope_view_find_trigger(s, 10, 2048, 0, 10), 6);
	CHECK_EQ_U(scope_view_find_trigger(s, 10, 2048, 7, 10), 9);
	CHECK_EQ_U(scope_view_find_trigger(s, 10, 2048, 0, 6), SCOPE_VIEW_NO_TRIGGER);
	CHECK_EQ_U(scope_view_find_trigger(s, 10, 2048, 0, 99), 6); /* to clamped to n */
}

static void test_trigger_none_on_flat_signal(void)
{
	uint16_t s[50];

	for (size_t i = 0; i < 50; i++) {
		s[i] = 1000;
	}
	CHECK_EQ_U(scope_view_find_trigger(s, 50, 2048, 0, 50), SCOPE_VIEW_NO_TRIGGER);
	CHECK_EQ_U(scope_view_find_trigger(s, 0, 2048, 0, 0), SCOPE_VIEW_NO_TRIGGER);
}

int main(void)
{
	RUN(test_buffer_size);
	RUN(test_flat_signal_is_one_row);
	RUN(test_full_scale_toggle_fills_columns);
	RUN(test_ramp_goes_bottom_left_to_top_right);
	RUN(test_fewer_samples_than_columns);
	RUN(test_out_of_range_samples_are_clamped);
	RUN(test_render_rejects_bad_arguments);
	RUN(test_trigger_finds_rising_edge);
	RUN(test_trigger_none_on_flat_signal);
	return TEST_SUMMARY();
}
