/*
 * main.c - scopectl: control and stream the Zephyr USB scope logger.
 *
 *   scopectl status
 *   scopectl siggen 1000
 *   scopectl --rate 50000 live
 *   scopectl --rate 20000 record --seconds 10 --out run.csv
 *   scopectl --rate 50000 bench --seconds 60
 *   scopectl --sim live          (no hardware needed)
 */
#include <stdio.h>

#include "cli.h"
#include "session.h"
#include "transport.h"

#define SCOPECTL_VERSION "1.0.0"

static int print_status(struct scope_transport *t)
{
	struct scope_status st;

	if (t->ops->get_status(t, &st) != 0) {
		fprintf(stderr, "scopectl: %s\n", t->error);
		return SCOPE_EXIT_ERROR;
	}
	printf("device         %s\n", t->name);
	printf("state          %s\n", st.running ? "sampling" : "idle");
	printf("sample rate    %u Hz\n", st.rate_hz);
	printf("test signal    %s", st.siggen_hz ? "" : "off\n");
	if (st.siggen_hz) {
		printf("%u Hz on PA8\n", st.siggen_hz);
	}
	printf("protocol       v%u, %u samples per frame\n", st.proto_version,
	       st.samples_per_frame);
	printf("since start    sent %u frames, dropped %u, ADC overruns %u\n",
	       st.frames_sent, st.frames_dropped, st.adc_overruns);
	return SCOPE_EXIT_OK;
}

static int checked(struct scope_transport *t, int r)
{
	if (r != 0) {
		fprintf(stderr, "scopectl: %s\n", t->error);
		return SCOPE_EXIT_ERROR;
	}
	return SCOPE_EXIT_OK;
}

static int run_command(struct scope_transport *t, const struct scope_options *o)
{
	switch (o->cmd) {
	case SCOPE_CMD_STATUS:
		return print_status(t);
	case SCOPE_CMD_START:
		(void)t->ops->stop(t); /* rate changes need a stopped device */
		if (checked(t, t->ops->set_rate(t, o->rate_hz)) != SCOPE_EXIT_OK) {
			return SCOPE_EXIT_ERROR;
		}
		return checked(t, t->ops->start(t));
	case SCOPE_CMD_STOP:
		return checked(t, t->ops->stop(t));
	case SCOPE_CMD_SIGGEN:
		return checked(t, t->ops->set_siggen(t, o->siggen_hz));
	case SCOPE_CMD_RECORD:
	case SCOPE_CMD_LIVE:
	case SCOPE_CMD_BENCH:
		return scope_session_run(t, o);
	default:
		return SCOPE_EXIT_USAGE; /* help/version never get here */
	}
}

static struct scope_transport *open_transport(const struct scope_options *o, char *err,
                                              size_t errlen)
{
	if (o->sim) {
		struct scope_sim_config cfg = {
			.signal_hz = o->sim_signal_hz,
			.drop_every = o->sim_drop_every,
			.realtime = true,
		};
		struct scope_transport *t = scope_sim_open(&cfg);

		if (t == NULL) {
			snprintf(err, errlen, "out of memory");
		}
		return t;
	}
	return scope_usb_open(err, errlen);
}

int main(int argc, char **argv)
{
	struct scope_options o;
	char err[SCOPE_TRANSPORT_ERROR_LEN];

	if (scope_cli_parse(argc, argv, &o, err, sizeof(err)) != 0) {
		fprintf(stderr, "scopectl: %s\n", err);
		return SCOPE_EXIT_USAGE;
	}
	if (o.cmd == SCOPE_CMD_HELP) {
		scope_cli_usage(stdout, "scopectl");
		return SCOPE_EXIT_OK;
	}
	if (o.cmd == SCOPE_CMD_VERSION) {
		printf("scopectl %s (protocol v%u)\n", SCOPECTL_VERSION, SCOPE_PROTO_VERSION);
		return SCOPE_EXIT_OK;
	}

	struct scope_transport *t = open_transport(&o, err, sizeof(err));

	if (t == NULL) {
		fprintf(stderr, "scopectl: %s\n", err);
		return SCOPE_EXIT_NO_DEVICE;
	}
	int rc = run_command(t, &o);

	t->ops->close(t);
	return rc;
}
