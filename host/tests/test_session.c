/*
 * test_session.c - whole scopectl runs (record, bench, live) against the
 * simulated device: options are parsed exactly as on the command line, the
 * session runs for a fraction of a second, and the exit code and output
 * files are checked.
 */
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>

#include "cli.h"
#include "scope_proto.h"
#include "session.h"
#include "test_util.h"
#include "transport.h"

#define SHORT_RUN "0.3"

static char csv_path[64];
static char bin_path[64];

/* Session output (summary, progress, the live screen) goes to /dev/null so
 * the test log stays readable; CHECK failures are reported afterwards. */
static int run_quiet(struct scope_transport *t, const struct scope_options *o)
{
	int null_fd = open("/dev/null", O_WRONLY);
	int out = dup(STDOUT_FILENO);
	int err = dup(STDERR_FILENO);

	fflush(stdout);
	fflush(stderr);
	dup2(null_fd, STDOUT_FILENO);
	dup2(null_fd, STDERR_FILENO);
	int rc = scope_session_run(t, o);

	fflush(stdout);
	fflush(stderr);
	dup2(out, STDOUT_FILENO);
	dup2(err, STDERR_FILENO);
	close(out);
	close(err);
	close(null_fd);
	return rc;
}

/* Parses argv like main() does and runs it on a fresh simulator. */
static int run_cmd(uint32_t drop_every, int argc, char *argv[])
{
	struct scope_options o;
	char err[160];

	if (scope_cli_parse(argc, argv, &o, err, sizeof(err)) != 0) {
		fprintf(stderr, "  parse failed: %s\n", err);
		return -1;
	}
	struct scope_sim_config cfg = {
		.signal_hz = 1000.0, .drop_every = drop_every, .realtime = true,
	};
	struct scope_transport *t = scope_sim_open(&cfg);

	if (t == NULL) {
		return -1;
	}
	int rc = run_quiet(t, &o);

	t->ops->close(t);
	return rc;
}

#define RUN_CMD(drop, ...)                                                   \
	({                                                                   \
		char *argv_[] = { "scopectl", __VA_ARGS__ };                 \
		run_cmd((drop), (int)(sizeof(argv_) / sizeof(argv_[0])), argv_); \
	})

static long file_size(const char *path)
{
	FILE *f = fopen(path, "rb");
	long n;

	if (f == NULL) {
		return -1;
	}
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fclose(f);
	return n;
}

static void test_bench_passes_without_loss(void)
{
	CHECK_EQ_U(RUN_CMD(0, "--rate", "50000", "bench", "--seconds", SHORT_RUN),
		   SCOPE_EXIT_OK);
}

static void test_bench_fails_on_device_drops(void)
{
	CHECK_EQ_U(RUN_CMD(10, "bench", "--seconds", SHORT_RUN), SCOPE_EXIT_DATA_LOSS);
}

static void test_record_csv(void)
{
	char line[128];

	CHECK_EQ_U(RUN_CMD(0, "record", "--seconds", SHORT_RUN, "--out", csv_path),
		   SCOPE_EXIT_OK);
	FILE *f = fopen(csv_path, "r");

	CHECK(f != NULL);
	if (f == NULL) {
		return;
	}
	CHECK(fgets(line, sizeof(line), f) != NULL);
	CHECK(strcmp(line, "sample_index,time_s,adc_code,volts\n") == 0);
	CHECK(fgets(line, sizeof(line), f) != NULL);
	CHECK(strncmp(line, "0,0.000000,", 11) == 0); /* starts at sample 0 */

	size_t rows = 0;

	while (fgets(line, sizeof(line), f) != NULL) {
		rows++;
	}
	fclose(f);
	/* 0.3 s at 20 kHz is ~6000 samples; allow for timing slack */
	CHECK(rows > 3000);
	CHECK(rows < 12000);
}

static void test_record_bin_is_whole_frames(void)
{
	CHECK_EQ_U(RUN_CMD(0, "--rate", "100000", "record", "--seconds", SHORT_RUN,
			   "--out", bin_path),
		   SCOPE_EXIT_OK);
	long n = file_size(bin_path);

	CHECK(n > 0);
	CHECK_EQ_U((unsigned long)n % SCOPE_FRAME_BYTES, 0);
}

static void test_record_to_unwritable_path_fails(void)
{
	CHECK_EQ_U(RUN_CMD(0, "record", "--seconds", SHORT_RUN, "--out",
			   "/nonexistent-dir/run.csv"),
		   SCOPE_EXIT_ERROR);
}

static void test_live_runs_and_stops(void)
{
	CHECK_EQ_U(RUN_CMD(0, "--rate", "50000", "live", "--seconds", SHORT_RUN,
			   "--width", "40", "--height", "8", "--window", "200"),
		   SCOPE_EXIT_OK);
}

static void test_rate_is_applied_to_device(void)
{
	struct scope_sim_config cfg = { .signal_hz = 1000.0, .realtime = true };
	struct scope_transport *t = scope_sim_open(&cfg);
	struct scope_options o;
	struct scope_status st;
	char err[160];
	char *argv[] = { "scopectl", "--rate", "12345", "bench", "--seconds", "0.1" };

	CHECK(t != NULL);
	if (t == NULL) {
		return;
	}
	CHECK(scope_cli_parse(6, argv, &o, err, sizeof(err)) == 0);
	CHECK_EQ_U(run_quiet(t, &o), SCOPE_EXIT_OK);
	CHECK(t->ops->get_status(t, &st) == 0);
	CHECK_EQ_U(st.rate_hz, 12345);
	CHECK_EQ_U(st.running, 0); /* the session always stops the device */
	t->ops->close(t);
}

int main(void)
{
	snprintf(csv_path, sizeof(csv_path), "/tmp/test_session_%d.csv", (int)getpid());
	snprintf(bin_path, sizeof(bin_path), "/tmp/test_session_%d.bin", (int)getpid());

	RUN(test_bench_passes_without_loss);
	RUN(test_bench_fails_on_device_drops);
	RUN(test_record_csv);
	RUN(test_record_bin_is_whole_frames);
	RUN(test_record_to_unwritable_path_fails);
	RUN(test_live_runs_and_stops);
	RUN(test_rate_is_applied_to_device);

	remove(csv_path);
	remove(bin_path);
	return TEST_SUMMARY();
}
