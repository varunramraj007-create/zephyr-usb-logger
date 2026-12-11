/*
 * cli.h - scopectl's command line, parsed into a plain struct (no I/O, no
 * globals, unit-tested).
 *
 *   scopectl [options] <command> [arg]
 */
#ifndef CLI_H
#define CLI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

enum scope_cmd {
	SCOPE_CMD_HELP,
	SCOPE_CMD_VERSION,
	SCOPE_CMD_STATUS,
	SCOPE_CMD_START,
	SCOPE_CMD_STOP,
	SCOPE_CMD_SIGGEN,
	SCOPE_CMD_RECORD,
	SCOPE_CMD_LIVE,
	SCOPE_CMD_BENCH,
};

#define SCOPE_CLI_MAX_SECONDS     86400.0
#define SCOPE_CLI_BENCH_SECONDS   10.0
#define SCOPE_CLI_DEFAULT_WIDTH   100u
#define SCOPE_CLI_DEFAULT_HEIGHT  20u
#define SCOPE_CLI_DEFAULT_WINDOW  1000u

struct scope_options {
	enum scope_cmd cmd;
	uint32_t rate_hz;
	double seconds;         /* 0 = until Ctrl+C (record, live) */
	const char *out_path;   /* record: .csv or .bin             */
	uint32_t siggen_hz;     /* siggen command argument          */
	unsigned width;         /* live view columns                */
	unsigned height;        /* live view rows                   */
	unsigned window;        /* live view: samples on screen     */
	bool sim;               /* use the simulated device         */
	double sim_signal_hz;
	uint32_t sim_drop_every;
};

/* Returns 0, or -1 with a one-line reason in err. */
int scope_cli_parse(int argc, char *const argv[], struct scope_options *o,
                    char *err, size_t errlen);

void scope_cli_usage(FILE *f, const char *prog);

#endif /* CLI_H */
