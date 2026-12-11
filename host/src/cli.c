/* cli.c - see cli.h. */
#include "cli.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "scope_proto.h"
#include "writer.h"

#define VIEW_MIN_WIDTH   20u
#define VIEW_MAX_WIDTH   400u
#define VIEW_MIN_HEIGHT  5u
#define VIEW_MAX_HEIGHT  100u
#define VIEW_MIN_WINDOW  50u
#define VIEW_MAX_WINDOW  100000u
#define SIM_MAX_SIGNAL   50000.0

static const struct {
	const char *name;
	enum scope_cmd cmd;
} commands[] = {
	{ "help", SCOPE_CMD_HELP },     { "status", SCOPE_CMD_STATUS },
	{ "start", SCOPE_CMD_START },   { "stop", SCOPE_CMD_STOP },
	{ "siggen", SCOPE_CMD_SIGGEN }, { "record", SCOPE_CMD_RECORD },
	{ "live", SCOPE_CMD_LIVE },     { "bench", SCOPE_CMD_BENCH },
};

struct parse_state {
	int argc;
	char *const *argv;
	int i;
	char *err;
	size_t errlen;
	bool have_cmd;
	bool have_siggen_arg;
	bool seconds_set;
};

static int fail(struct parse_state *ps, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(ps->err, ps->errlen, fmt, ap);
	va_end(ap);
	return -1;
}

/* Digits only: rejects "", "-5", "+5", "12k" and values over UINT32_MAX. */
static bool parse_u32(const char *s, uint32_t *out)
{
	char *end;

	if (s[0] == '\0' || !isdigit((unsigned char)s[0])) {
		return false;
	}
	errno = 0;
	unsigned long long v = strtoull(s, &end, 10);

	if (errno != 0 || *end != '\0' || v > UINT32_MAX) {
		return false;
	}
	*out = (uint32_t)v;
	return true;
}

static bool parse_positive(const char *s, double max, double *out)
{
	char *end;

	errno = 0;
	double v = strtod(s, &end);

	if (s[0] == '\0' || *end != '\0' || errno != 0 || !isfinite(v) || v <= 0.0 || v > max) {
		return false;
	}
	*out = v;
	return true;
}

static int take_value(struct parse_state *ps, const char **val)
{
	if (ps->i + 1 >= ps->argc) {
		return fail(ps, "%s needs a value", ps->argv[ps->i]);
	}
	*val = ps->argv[++ps->i];
	return 0;
}

static int take_u32(struct parse_state *ps, uint32_t lo, uint32_t hi, uint32_t *out)
{
	const char *name = ps->argv[ps->i];
	const char *v = NULL;

	if (take_value(ps, &v) != 0) {
		return -1;
	}
	if (!parse_u32(v, out) || *out < lo || *out > hi) {
		return fail(ps, "%s must be a whole number from %u to %u", name, lo, hi);
	}
	return 0;
}

static int take_unsigned(struct parse_state *ps, unsigned lo, unsigned hi, unsigned *out)
{
	uint32_t v;

	if (take_u32(ps, lo, hi, &v) != 0) {
		return -1;
	}
	*out = (unsigned)v;
	return 0;
}

static int take_positive(struct parse_state *ps, double max, double *out)
{
	const char *name = ps->argv[ps->i];
	const char *v = NULL;

	if (take_value(ps, &v) != 0) {
		return -1;
	}
	if (!parse_positive(v, max, out)) {
		return fail(ps, "%s must be a number above 0 and at most %g", name, max);
	}
	return 0;
}

static int parse_option(struct parse_state *ps, struct scope_options *o)
{
	const char *a = ps->argv[ps->i];

	if (strcmp(a, "--rate") == 0) {
		return take_u32(ps, SCOPE_RATE_MIN_HZ, SCOPE_RATE_MAX_HZ, &o->rate_hz);
	}
	if (strcmp(a, "--seconds") == 0) {
		ps->seconds_set = true;
		return take_positive(ps, SCOPE_CLI_MAX_SECONDS, &o->seconds);
	}
	if (strcmp(a, "--out") == 0) {
		return take_value(ps, &o->out_path);
	}
	if (strcmp(a, "--width") == 0) {
		return take_unsigned(ps, VIEW_MIN_WIDTH, VIEW_MAX_WIDTH, &o->width);
	}
	if (strcmp(a, "--height") == 0) {
		return take_unsigned(ps, VIEW_MIN_HEIGHT, VIEW_MAX_HEIGHT, &o->height);
	}
	if (strcmp(a, "--window") == 0) {
		return take_unsigned(ps, VIEW_MIN_WINDOW, VIEW_MAX_WINDOW, &o->window);
	}
	if (strcmp(a, "--sim") == 0) {
		o->sim = true;
		return 0;
	}
	if (strcmp(a, "--sim-signal") == 0) {
		return take_positive(ps, SIM_MAX_SIGNAL, &o->sim_signal_hz);
	}
	if (strcmp(a, "--sim-drop-every") == 0) {
		return take_u32(ps, 2, UINT32_MAX, &o->sim_drop_every);
	}
	return fail(ps, "unknown option %s (try --help)", a);
}

static int parse_positional(struct parse_state *ps, struct scope_options *o)
{
	const char *a = ps->argv[ps->i];

	if (!ps->have_cmd) {
		for (size_t k = 0; k < sizeof(commands) / sizeof(commands[0]); k++) {
			if (strcmp(a, commands[k].name) == 0) {
				o->cmd = commands[k].cmd;
				ps->have_cmd = true;
				return 0;
			}
		}
		return fail(ps, "unknown command '%s' (try --help)", a);
	}
	if (o->cmd == SCOPE_CMD_SIGGEN && !ps->have_siggen_arg) {
		if (!parse_u32(a, &o->siggen_hz) || !scope_siggen_valid(o->siggen_hz)) {
			return fail(ps, "test signal frequency must be 0 (off) or %u..%u Hz",
				    SCOPE_SIGGEN_MIN_HZ, SCOPE_SIGGEN_MAX_HZ);
		}
		ps->have_siggen_arg = true;
		return 0;
	}
	return fail(ps, "unexpected argument '%s'", a);
}

static int validate(struct parse_state *ps, struct scope_options *o)
{
	enum scope_format fmt;

	if (!ps->have_cmd) {
		return fail(ps, "missing command (try --help)");
	}
	if (o->cmd == SCOPE_CMD_SIGGEN && !ps->have_siggen_arg) {
		return fail(ps, "siggen needs a frequency in Hz (0 = off)");
	}
	if (o->cmd == SCOPE_CMD_RECORD) {
		if (o->out_path == NULL) {
			return fail(ps, "record needs --out FILE.csv or --out FILE.bin");
		}
		if (scope_format_from_path(o->out_path, &fmt) != 0) {
			return fail(ps, "--out must end in .csv or .bin");
		}
	}
	if (o->cmd == SCOPE_CMD_BENCH && !ps->seconds_set) {
		o->seconds = SCOPE_CLI_BENCH_SECONDS;
	}
	return 0;
}

static void set_defaults(struct scope_options *o)
{
	memset(o, 0, sizeof(*o));
	o->cmd = SCOPE_CMD_HELP;
	o->rate_hz = SCOPE_RATE_DEFAULT_HZ;
	o->width = SCOPE_CLI_DEFAULT_WIDTH;
	o->height = SCOPE_CLI_DEFAULT_HEIGHT;
	o->window = SCOPE_CLI_DEFAULT_WINDOW;
	o->sim_signal_hz = 1000.0;
}

int scope_cli_parse(int argc, char *const argv[], struct scope_options *o,
                    char *err, size_t errlen)
{
	struct parse_state ps = { .argc = argc, .argv = argv, .err = err, .errlen = errlen };

	set_defaults(o);
	for (ps.i = 1; ps.i < argc; ps.i++) {
		const char *a = argv[ps.i];

		if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
			o->cmd = SCOPE_CMD_HELP;
			return 0;
		}
		if (strcmp(a, "--version") == 0) {
			o->cmd = SCOPE_CMD_VERSION;
			return 0;
		}
		int r = (a[0] == '-') ? parse_option(&ps, o) : parse_positional(&ps, o);

		if (r != 0) {
			return -1;
		}
	}
	return validate(&ps, o);
}

void scope_cli_usage(FILE *f, const char *prog)
{
	fprintf(f,
		"usage: %s [options] <command>\n"
		"\n"
		"commands:\n"
		"  status            show device state and counters\n"
		"  start | stop      start/stop sampling (no data is read)\n"
		"  siggen HZ         test signal on PA8: %u..%u Hz, 0 = off\n"
		"  record            stream to --out FILE.csv|FILE.bin\n"
		"  live              terminal oscilloscope\n"
		"  bench             measure throughput and loss (exit 0 only if nothing lost)\n"
		"\n"
		"options:\n"
		"  --rate HZ         sample rate %u..%u (default %u)\n"
		"  --seconds S       duration (record/live: default until Ctrl+C; bench: %g)\n"
		"  --out FILE        output file for record\n"
		"  --width N --height N --window SAMPLES   live view size\n"
		"  --sim             use a simulated device instead of USB\n"
		"  --sim-signal HZ   simulated sine frequency (default 1000)\n"
		"  --sim-drop-every N  simulate the device dropping 1 frame in N\n"
		"  -h, --help        this help;  --version  print the version\n",
		prog, SCOPE_SIGGEN_MIN_HZ, SCOPE_SIGGEN_MAX_HZ, SCOPE_RATE_MIN_HZ,
		SCOPE_RATE_MAX_HZ, SCOPE_RATE_DEFAULT_HZ, SCOPE_CLI_BENCH_SECONDS);
}
