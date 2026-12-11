/* session.c - see session.h. */
#include "session.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "scope_view.h"
#include "stream.h"
#include "writer.h"

#define RING_FRAMES       1024u /* 512 KiB: ~2.5 s of slack at 100 kHz */
#define POLL_SLEEP_MS     5
#define VIEW_REFRESH_S    0.1
#define PROGRESS_S        1.0
#define DRAIN_S           0.2   /* collect frames still in flight after STOP */
#define BYTES_PER_KB      1000.0

static volatile sig_atomic_t interrupted;

static void on_sigint(int sig)
{
	(void)sig;
	interrupted = 1;
}

struct session {
	const struct scope_options *o;
	struct scope_transport *t;
	struct scope_stream stream;
	struct scope_writer writer;
	bool writing;
	uint16_t *history; /* live: most recent samples, oldest first */
	size_t hist_len;
	size_t hist_cap;
	char *screen;
	size_t screen_size;
	uint32_t rate_hz;  /* actual rate reported by the device */
	double seconds;    /* measured streaming time */
};

static double now_s(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void sleep_ms(long ms)
{
	struct timespec ts = { .tv_sec = ms / 1000, .tv_nsec = (ms % 1000) * 1000000L };

	nanosleep(&ts, NULL);
}

static void append_history(struct session *s, const struct scope_header *hdr,
                           const uint8_t *frame)
{
	size_t n = hdr->sample_count;

	if (s->hist_len + n > s->hist_cap) {
		size_t keep = s->hist_cap - n;

		memmove(s->history, s->history + (s->hist_len - keep), keep * sizeof(uint16_t));
		s->hist_len = keep;
	}
	for (size_t i = 0; i < n; i++) {
		s->history[s->hist_len++] = scope_frame_sample(frame, (uint16_t)i);
	}
}

static void on_frame(void *ctx, const struct scope_header *hdr, const uint8_t *frame)
{
	struct session *s = ctx;

	if (s->writing) {
		(void)scope_writer_frame(&s->writer, hdr, frame); /* failure reported at close */
	}
	if (s->history != NULL) {
		append_history(s, hdr, frame);
	}
}

static void render_live(struct session *s, double elapsed)
{
	size_t n = s->hist_len;
	size_t win = s->o->window < n ? s->o->window : n;
	uint16_t lo = UINT16_MAX;
	uint16_t hi = 0;

	if (win < 2) {
		return;
	}
	for (size_t i = 0; i < n; i++) {
		lo = s->history[i] < lo ? s->history[i] : lo;
		hi = s->history[i] > hi ? s->history[i] : hi;
	}
	/* trigger on a rising edge through the middle of the signal, early
	 * enough that a full window follows it, so a periodic wave stands still */
	size_t trig = scope_view_find_trigger(s->history, n, (uint16_t)((lo + hi + 1) / 2),
					      0, n - win + 1);
	size_t start = trig != SCOPE_VIEW_NO_TRIGGER ? trig : n - win;
	const struct scope_stats *st = &s->stream.stats;

	scope_view_render(s->history + start, win, s->o->width, s->o->height,
			  s->screen, s->screen_size);
	printf("\033[H\033[J%u Hz | %.1f ms across | frames %llu | lost %llu | %.1f KB/s | %s\n",
	       s->rate_hz, 1000.0 * (double)win / s->rate_hz,
	       (unsigned long long)st->frames, (unsigned long long)st->lost_frames,
	       (double)st->frames * SCOPE_FRAME_BYTES / BYTES_PER_KB / elapsed,
	       trig != SCOPE_VIEW_NO_TRIGGER ? "triggered" : "free-run");
	fputs(s->screen, stdout);
	printf("3.3 V at the top, 0 V at the bottom. Ctrl+C to stop.\n");
	fflush(stdout);
}

static void print_progress(const struct session *s, double elapsed)
{
	const struct scope_stats *st = &s->stream.stats;

	fprintf(stderr, "\r%7.1f s  %llu samples  lost frames %llu   ", elapsed,
		(unsigned long long)st->samples, (unsigned long long)st->lost_frames);
}

/* Streams until the time limit, Ctrl+C or a transport failure. */
static int stream_loop(struct session *s)
{
	const bool live = s->o->cmd == SCOPE_CMD_LIVE;
	double t0 = now_s();
	double last_draw = 0.0;
	double last_progress = 0.0;
	int rc = 0;

	while (!interrupted) {
		scope_stream_poll(&s->stream, on_frame, s);

		double elapsed = now_s() - t0;

		if (s->t->ops->stream_failed(s->t)) {
			fprintf(stderr, "\nscopectl: stream failed: %s\n", s->t->error);
			rc = -1;
			break;
		}
		if (s->writing && s->writer.failed) {
			fprintf(stderr, "\nscopectl: writing %s failed, stopping\n", s->o->out_path);
			rc = -1;
			break;
		}
		if (s->o->seconds > 0.0 && elapsed >= s->o->seconds) {
			break;
		}
		if (live && elapsed - last_draw >= VIEW_REFRESH_S) {
			render_live(s, elapsed);
			last_draw = elapsed;
		} else if (!live && elapsed - last_progress >= PROGRESS_S) {
			print_progress(s, elapsed);
			last_progress = elapsed;
		}
		sleep_ms(POLL_SLEEP_MS);
	}
	s->seconds = now_s() - t0;
	return rc;
}

static void drain(struct session *s)
{
	double until = now_s() + DRAIN_S;

	while (now_s() < until && !s->t->ops->stream_failed(s->t)) {
		scope_stream_poll(&s->stream, on_frame, s);
		sleep_ms(POLL_SLEEP_MS);
	}
	s->t->ops->stream_end(s->t);
	scope_stream_poll(&s->stream, on_frame, s);
}

static bool nothing_lost(const struct session *s, const struct scope_status *dev)
{
	const struct scope_stats *st = &s->stream.stats;

	return st->lost_frames == 0 && st->bad_frames == 0 && dev->frames_dropped == 0 &&
	       dev->adc_overruns == 0 && atomic_load(&s->stream.ring_full_rejects) == 0;
}

static void print_summary(const struct session *s, const struct scope_status *dev,
                          bool have_dev)
{
	const struct scope_stats *st = &s->stream.stats;
	double secs = s->seconds > 0.0 ? s->seconds : 1e-9;

	fprintf(stderr, "\n");
	printf("duration     %.2f s\n", s->seconds);
	printf("frames       %llu received, %llu lost in %llu gaps, %llu bad\n",
	       (unsigned long long)st->frames, (unsigned long long)st->lost_frames,
	       (unsigned long long)st->gap_events, (unsigned long long)st->bad_frames);
	printf("samples      %llu (%.0f /s at %u Hz configured)\n",
	       (unsigned long long)st->samples, (double)st->samples / secs, s->rate_hz);
	printf("throughput   %.1f KB/s over USB\n",
	       (double)st->frames * SCOPE_FRAME_BYTES / BYTES_PER_KB / secs);
	if (have_dev) {
		printf("device       sent %u, dropped %u, ADC overruns %u\n",
		       dev->frames_sent, dev->frames_dropped, dev->adc_overruns);
	}
	printf("host         ring-full rejects %llu\n",
	       (unsigned long long)atomic_load(&s->stream.ring_full_rejects));
}

static int configure_device(struct session *s)
{
	struct scope_transport *t = s->t;
	struct scope_status st;

	(void)t->ops->stop(t); /* the rate can only change while stopped */
	if (t->ops->set_rate(t, s->o->rate_hz) != 0 || t->ops->get_status(t, &st) != 0) {
		fprintf(stderr, "scopectl: %s\n", t->error);
		return -1;
	}
	s->rate_hz = st.rate_hz;
	return 0;
}

static int open_outputs(struct session *s)
{
	if (scope_stream_init(&s->stream, RING_FRAMES) != 0) {
		fprintf(stderr, "scopectl: out of memory\n");
		return -1;
	}
	if (s->o->cmd == SCOPE_CMD_RECORD) {
		if (scope_writer_open(&s->writer, s->o->out_path, s->rate_hz) != 0) {
			perror(s->o->out_path);
			return -1;
		}
		s->writing = true;
	}
	if (s->o->cmd == SCOPE_CMD_LIVE) {
		s->hist_cap = 2u * s->o->window + SCOPE_SAMPLES_PER_FRAME;
		s->history = calloc(s->hist_cap, sizeof(uint16_t));
		s->screen_size = scope_view_buffer_size(s->o->width, s->o->height);
		s->screen = malloc(s->screen_size);
		if (s->history == NULL || s->screen == NULL) {
			fprintf(stderr, "scopectl: out of memory\n");
			return -1;
		}
		printf("\033[?25l"); /* hide the cursor while drawing */
	}
	return 0;
}

static int close_outputs(struct session *s)
{
	int rc = 0;

	if (s->writing && scope_writer_close(&s->writer) != 0) {
		fprintf(stderr, "scopectl: writing %s failed\n", s->o->out_path);
		rc = -1;
	}
	if (s->o->cmd == SCOPE_CMD_LIVE) {
		printf("\033[?25h"); /* cursor back */
	}
	free(s->history);
	free(s->screen);
	scope_stream_free(&s->stream);
	return rc;
}

/* Starts streaming, runs the loop, stops; returns 0 or -1. */
static int stream_run(struct session *s)
{
	struct scope_transport *t = s->t;
	struct sigaction sa = { .sa_handler = on_sigint };
	struct sigaction old_int;
	struct sigaction old_term;
	int rc = -1;

	/* Ctrl+C ends the run cleanly instead of killing the process */
	sigemptyset(&sa.sa_mask);
	sigaction(SIGINT, &sa, &old_int);
	sigaction(SIGTERM, &sa, &old_term);

	if (t->ops->stream_begin(t, scope_stream_push, &s->stream) != 0 || t->ops->start(t) != 0) {
		fprintf(stderr, "scopectl: %s\n", t->error);
		/* stream_end is safe to repeat: this covers start() failing
		 * after stream_begin() succeeded */
		t->ops->stream_end(t);
	} else {
		rc = stream_loop(s);
		if (t->ops->stop(t) != 0 && rc == 0) {
			fprintf(stderr, "scopectl: stop: %s\n", t->error);
		}
		drain(s);
	}
	sigaction(SIGINT, &old_int, NULL);
	sigaction(SIGTERM, &old_term, NULL);
	return rc;
}

int scope_session_run(struct scope_transport *t, const struct scope_options *o)
{
	struct session s = { .o = o, .t = t };
	struct scope_status dev = { 0 };
	int rc = SCOPE_EXIT_ERROR;

	interrupted = 0;
	if (configure_device(&s) == 0 && open_outputs(&s) == 0 && stream_run(&s) == 0) {
		bool have_dev = t->ops->get_status(t, &dev) == 0;

		print_summary(&s, &dev, have_dev);
		rc = SCOPE_EXIT_OK;
		if (o->cmd == SCOPE_CMD_BENCH) {
			bool ok = have_dev && nothing_lost(&s, &dev);

			printf("result       %s\n", ok ? "PASS: nothing lost" : "FAIL: data was lost");
			rc = ok ? SCOPE_EXIT_OK : SCOPE_EXIT_DATA_LOSS;
		}
	}
	if (close_outputs(&s) != 0) {
		rc = SCOPE_EXIT_ERROR;
	}
	return rc;
}
