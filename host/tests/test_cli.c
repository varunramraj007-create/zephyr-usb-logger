/* test_cli.c - argument parsing: defaults, every option, and every error path. */
#include "cli.h"
#include "scope_proto.h"
#include "test_util.h"

static char err[160];

#define PARSE(o, ...)                                                        \
	({                                                                   \
		char *argv_[] = { "scopectl", __VA_ARGS__ };                 \
		scope_cli_parse((int)(sizeof(argv_) / sizeof(argv_[0])), argv_, (o), \
				err, sizeof(err));                           \
	})

static void test_defaults(void)
{
	struct scope_options o;

	CHECK(PARSE(&o, "status") == 0);
	CHECK_EQ_U(o.cmd, SCOPE_CMD_STATUS);
	CHECK_EQ_U(o.rate_hz, SCOPE_RATE_DEFAULT_HZ);
	CHECK(o.seconds == 0.0);
	CHECK(!o.sim);
	CHECK_EQ_U(o.width, SCOPE_CLI_DEFAULT_WIDTH);
	CHECK_EQ_U(o.height, SCOPE_CLI_DEFAULT_HEIGHT);
	CHECK_EQ_U(o.window, SCOPE_CLI_DEFAULT_WINDOW);
}

static void test_record_with_options_anywhere(void)
{
	struct scope_options o;

	CHECK(PARSE(&o, "--rate", "50000", "record", "--out", "run.csv", "--seconds", "2.5") == 0);
	CHECK_EQ_U(o.cmd, SCOPE_CMD_RECORD);
	CHECK_EQ_U(o.rate_hz, 50000);
	CHECK(o.seconds == 2.5);
	CHECK(strcmp(o.out_path, "run.csv") == 0);
}

static void test_bench_defaults_to_ten_seconds(void)
{
	struct scope_options o;

	CHECK(PARSE(&o, "bench") == 0);
	CHECK(o.seconds == SCOPE_CLI_BENCH_SECONDS);
	CHECK(PARSE(&o, "bench", "--seconds", "60") == 0);
	CHECK(o.seconds == 60.0);
}

static void test_sim_options(void)
{
	struct scope_options o;

	CHECK(PARSE(&o, "--sim", "--sim-signal", "440", "--sim-drop-every", "50", "live") == 0);
	CHECK(o.sim);
	CHECK(o.sim_signal_hz == 440.0);
	CHECK_EQ_U(o.sim_drop_every, 50);
	CHECK_EQ_U(o.cmd, SCOPE_CMD_LIVE);
}

static void test_live_view_options(void)
{
	struct scope_options o;

	CHECK(PARSE(&o, "live", "--width", "120", "--height", "30", "--window", "5000") == 0);
	CHECK_EQ_U(o.width, 120);
	CHECK_EQ_U(o.height, 30);
	CHECK_EQ_U(o.window, 5000);
	CHECK(PARSE(&o, "live", "--width", "5") != 0);
	CHECK(PARSE(&o, "live", "--height", "1000") != 0);
	CHECK(PARSE(&o, "live", "--window", "10") != 0);
}

static void test_siggen_argument(void)
{
	struct scope_options o;

	CHECK(PARSE(&o, "siggen", "1000") == 0);
	CHECK_EQ_U(o.cmd, SCOPE_CMD_SIGGEN);
	CHECK_EQ_U(o.siggen_hz, 1000);
	CHECK(PARSE(&o, "siggen", "0") == 0); /* off */
	CHECK(PARSE(&o, "siggen") != 0);
	CHECK(strstr(err, "frequency") != NULL);
	CHECK(PARSE(&o, "siggen", "5") != 0);
	CHECK(PARSE(&o, "siggen", "abc") != 0);
}

static void test_help_and_version(void)
{
	struct scope_options o;

	CHECK(PARSE(&o, "--help") == 0 && o.cmd == SCOPE_CMD_HELP);
	CHECK(PARSE(&o, "-h") == 0 && o.cmd == SCOPE_CMD_HELP);
	CHECK(PARSE(&o, "help") == 0 && o.cmd == SCOPE_CMD_HELP);
	CHECK(PARSE(&o, "--version") == 0 && o.cmd == SCOPE_CMD_VERSION);
}

static void test_errors(void)
{
	struct scope_options o;
	char *only_prog[] = { "scopectl" };

	CHECK(scope_cli_parse(1, only_prog, &o, err, sizeof(err)) != 0);
	CHECK(strstr(err, "command") != NULL);
	CHECK(PARSE(&o, "explode") != 0);
	CHECK(strstr(err, "explode") != NULL);
	CHECK(PARSE(&o, "status", "--bogus") != 0);
	CHECK(PARSE(&o, "status", "--rate") != 0);           /* missing value */
	CHECK(strstr(err, "--rate") != NULL);
	CHECK(PARSE(&o, "status", "--rate", "12k") != 0);    /* not a number */
	CHECK(PARSE(&o, "status", "--rate", "-5") != 0);
	CHECK(PARSE(&o, "start", "--rate", "99") != 0);      /* below minimum */
	CHECK(PARSE(&o, "start", "--rate", "100001") != 0);  /* above maximum */
	CHECK(PARSE(&o, "record", "--seconds", "1") != 0);   /* no --out */
	CHECK(strstr(err, "--out") != NULL);
	CHECK(PARSE(&o, "record", "--out", "x.txt") != 0);   /* bad extension */
	CHECK(PARSE(&o, "live", "--seconds", "0") != 0);
	CHECK(PARSE(&o, "live", "--seconds", "nan") != 0);
	CHECK(PARSE(&o, "live", "--seconds", "1e9") != 0);
	CHECK(PARSE(&o, "status", "extra") != 0);            /* stray argument */
	CHECK(PARSE(&o, "--sim-signal", "0", "live") != 0);
}

int main(void)
{
	RUN(test_defaults);
	RUN(test_record_with_options_anywhere);
	RUN(test_bench_defaults_to_ten_seconds);
	RUN(test_sim_options);
	RUN(test_live_view_options);
	RUN(test_siggen_argument);
	RUN(test_help_and_version);
	RUN(test_errors);
	return TEST_SUMMARY();
}
