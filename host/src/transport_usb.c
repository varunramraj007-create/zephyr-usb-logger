/*
 * transport_usb.c - the real device over libusb.
 *
 * Control requests are synchronous vendor transfers to our interface.
 * Streaming uses libusb's asynchronous API with several bulk IN transfers
 * queued at once, so the host controller always has a buffer ready and the
 * device never waits for us between frames. A dedicated thread runs the
 * libusb event loop; completed frames go straight to the sink.
 */
#include <errno.h>
#include <libusb.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "transport.h"

#define CONTROL_TIMEOUT_MS 1000u
#define NUM_TRANSFERS      8     /* 8 x 512 B queued = 4 KiB in flight */
#define EVENT_TIMEOUT_US   100000

struct usbt {
	struct scope_transport base;
	libusb_context *ctx;
	libusb_device_handle *h;
	uint8_t iface;
	uint8_t ep_in;
	struct libusb_transfer *xfers[NUM_TRANSFERS];
	uint8_t *bufs[NUM_TRANSFERS];
	atomic_int active;  /* transfers owned by libusb right now */
	atomic_bool streaming;
	atomic_bool failed;
	char stream_error[SCOPE_TRANSPORT_ERROR_LEN]; /* written by the event thread */
	pthread_t thread;
	bool thread_started;
	scope_frame_sink sink;
	void *sink_ctx;
};

static struct usbt *as_usb(struct scope_transport *t)
{
	return (struct usbt *)t;
}

static int fail_usb(struct scope_transport *t, const char *what, int lerr)
{
	if (lerr == LIBUSB_ERROR_PIPE) {
		snprintf(t->error, sizeof(t->error), "%s: the device rejected the request", what);
	} else {
		snprintf(t->error, sizeof(t->error), "%s: %s", what, libusb_strerror(lerr));
	}
	return -1;
}

static int vendor_out(struct usbt *u, uint8_t req, const uint8_t *data, uint16_t len,
                      const char *what)
{
	int r = libusb_control_transfer(u->h,
		LIBUSB_ENDPOINT_OUT | LIBUSB_REQUEST_TYPE_VENDOR | LIBUSB_RECIPIENT_INTERFACE,
		req, 0, u->iface, (unsigned char *)(uintptr_t)data, len, CONTROL_TIMEOUT_MS);

	return r < 0 ? fail_usb(&u->base, what, r) : 0;
}

static int vendor_out_u32(struct usbt *u, uint8_t req, uint32_t value, const char *what)
{
	uint8_t le[4];

	scope_put_le32(le, value);
	return vendor_out(u, req, le, sizeof(le), what);
}

static int usb_get_status(struct scope_transport *t, struct scope_status *st)
{
	struct usbt *u = as_usb(t);
	uint8_t raw[SCOPE_STATUS_BYTES];
	int r = libusb_control_transfer(u->h,
		LIBUSB_ENDPOINT_IN | LIBUSB_REQUEST_TYPE_VENDOR | LIBUSB_RECIPIENT_INTERFACE,
		SCOPE_REQ_GET_STATUS, 0, u->iface, raw, sizeof(raw), CONTROL_TIMEOUT_MS);

	if (r < 0) {
		return fail_usb(t, "get status", r);
	}
	if (!scope_status_decode(raw, (size_t)r, st)) {
		snprintf(t->error, sizeof(t->error), "get status: short reply (%d bytes)", r);
		return -1;
	}
	if (st->proto_version != SCOPE_PROTO_VERSION) {
		snprintf(t->error, sizeof(t->error),
			 "firmware speaks protocol v%u, this scopectl speaks v%u: update one of them",
			 st->proto_version, SCOPE_PROTO_VERSION);
		return -1;
	}
	return 0;
}

static int usb_set_rate(struct scope_transport *t, uint32_t rate_hz)
{
	return vendor_out_u32(as_usb(t), SCOPE_REQ_SET_RATE, rate_hz, "set rate");
}

static int usb_set_siggen(struct scope_transport *t, uint32_t hz)
{
	return vendor_out_u32(as_usb(t), SCOPE_REQ_SET_SIGGEN, hz, "set test signal");
}

static int usb_start(struct scope_transport *t)
{
	return vendor_out(as_usb(t), SCOPE_REQ_START, NULL, 0, "start");
}

static int usb_stop(struct scope_transport *t)
{
	return vendor_out(as_usb(t), SCOPE_REQ_STOP, NULL, 0, "stop");
}

/* ---- streaming ---------------------------------------------------------- */
static void mark_failed(struct usbt *u, const char *why)
{
	if (!atomic_load(&u->failed)) {
		snprintf(u->stream_error, sizeof(u->stream_error), "%s", why);
		atomic_store(&u->failed, true); /* publishes stream_error[] */
	}
}

static void LIBUSB_CALL on_transfer(struct libusb_transfer *x)
{
	struct usbt *u = x->user_data;

	switch (x->status) {
	case LIBUSB_TRANSFER_COMPLETED:
		(void)u->sink(u->sink_ctx, x->buffer, (size_t)x->actual_length);
		break;
	case LIBUSB_TRANSFER_CANCELLED:
		break;
	case LIBUSB_TRANSFER_NO_DEVICE:
		mark_failed(u, "device unplugged");
		break;
	default: /* ERROR, STALL, OVERFLOW, TIMED_OUT */
		mark_failed(u, libusb_error_name(x->status)); /* also names transfer statuses */
		break;
	}
	if (x->status != LIBUSB_TRANSFER_CANCELLED && atomic_load(&u->streaming) &&
	    !atomic_load(&u->failed)) {
		int r = libusb_submit_transfer(x);

		if (r == 0) {
			return; /* still owned by libusb */
		}
		mark_failed(u, libusb_strerror(r));
	}
	atomic_fetch_sub(&u->active, 1);
}

static void cancel_all(struct usbt *u)
{
	for (int i = 0; i < NUM_TRANSFERS; i++) {
		if (u->xfers[i] != NULL) {
			(void)libusb_cancel_transfer(u->xfers[i]); /* NOT_FOUND if idle */
		}
	}
}

/*
 * Callbacks run on this thread, so cancelling here cannot slip in between a
 * callback's "still streaming?" check and its resubmit: once this thread has
 * seen streaming == false and cancelled everything, no callback resubmits.
 */
static void *event_thread(void *arg)
{
	struct usbt *u = arg;
	struct timeval tv = { .tv_sec = 0, .tv_usec = EVENT_TIMEOUT_US };
	bool cancelled = false;

	while (atomic_load(&u->streaming) || atomic_load(&u->active) > 0) {
		if (!cancelled && !atomic_load(&u->streaming)) {
			cancel_all(u);
			cancelled = true;
		}
		libusb_handle_events_timeout_completed(u->ctx, &tv, NULL);
	}
	return NULL;
}

static void free_transfers(struct usbt *u)
{
	for (int i = 0; i < NUM_TRANSFERS; i++) {
		libusb_free_transfer(u->xfers[i]);
		free(u->bufs[i]);
		u->xfers[i] = NULL;
		u->bufs[i] = NULL;
	}
}

static int submit_all(struct usbt *u)
{
	for (int i = 0; i < NUM_TRANSFERS; i++) {
		u->xfers[i] = libusb_alloc_transfer(0);
		u->bufs[i] = malloc(SCOPE_FRAME_BYTES);
		if (u->xfers[i] == NULL || u->bufs[i] == NULL) {
			snprintf(u->base.error, sizeof(u->base.error), "out of memory");
			return -1;
		}
		libusb_fill_bulk_transfer(u->xfers[i], u->h, u->ep_in, u->bufs[i],
					  SCOPE_FRAME_BYTES, on_transfer, u, 0);
		int r = libusb_submit_transfer(u->xfers[i]);

		if (r != 0) {
			return fail_usb(&u->base, "submit bulk transfer", r);
		}
		atomic_fetch_add(&u->active, 1);
	}
	return 0;
}

static void usb_stream_end(struct scope_transport *t)
{
	struct usbt *u = as_usb(t);

	atomic_store(&u->streaming, false);
	if (u->thread_started) {
		pthread_join(u->thread, NULL); /* the thread cancels and reaps */
		u->thread_started = false;
	} else {
		/* no event thread (setup failed): cancel and reap here */
		cancel_all(u);
		while (atomic_load(&u->active) > 0) {
			libusb_handle_events(u->ctx);
		}
	}
	free_transfers(u);
}

static int usb_stream_begin(struct scope_transport *t, scope_frame_sink sink, void *ctx)
{
	struct usbt *u = as_usb(t);

	u->sink = sink;
	u->sink_ctx = ctx;
	atomic_store(&u->failed, false);
	atomic_store(&u->streaming, true);
	if (submit_all(u) != 0) {
		usb_stream_end(t);
		return -1;
	}
	if (pthread_create(&u->thread, NULL, event_thread, u) != 0) {
		snprintf(t->error, sizeof(t->error), "cannot start the USB event thread");
		usb_stream_end(t);
		return -1;
	}
	u->thread_started = true;
	return 0;
}

static bool usb_stream_failed(struct scope_transport *t)
{
	struct usbt *u = as_usb(t);

	if (!atomic_load(&u->failed)) {
		return false;
	}
	/* error[] belongs to the calling thread; copy the event thread's reason */
	snprintf(t->error, sizeof(t->error), "%s", u->stream_error);
	return true;
}

static void usb_close(struct scope_transport *t)
{
	struct usbt *u = as_usb(t);

	if (atomic_load(&u->streaming)) {
		usb_stream_end(t);
	}
	if (u->h != NULL) {
		libusb_release_interface(u->h, u->iface);
		libusb_close(u->h);
	}
	if (u->ctx != NULL) {
		libusb_exit(u->ctx);
	}
	free(u);
}

static const struct scope_transport_ops usb_ops = {
	.get_status = usb_get_status,
	.set_rate = usb_set_rate,
	.set_siggen = usb_set_siggen,
	.start = usb_start,
	.stop = usb_stop,
	.stream_begin = usb_stream_begin,
	.stream_end = usb_stream_end,
	.stream_failed = usb_stream_failed,
	.close = usb_close,
};

/* ---- opening ------------------------------------------------------------ */
/* Finds the vendor-class interface and its bulk IN endpoint. */
static int find_endpoint(struct usbt *u, char *err, size_t errlen)
{
	struct libusb_config_descriptor *cfg;
	int r = libusb_get_active_config_descriptor(libusb_get_device(u->h), &cfg);

	if (r != 0) {
		snprintf(err, errlen, "reading descriptors: %s", libusb_strerror(r));
		return -1;
	}
	for (int i = 0; i < cfg->bNumInterfaces; i++) {
		const struct libusb_interface_descriptor *id = &cfg->interface[i].altsetting[0];

		if (cfg->interface[i].num_altsetting < 1 ||
		    id->bInterfaceClass != LIBUSB_CLASS_VENDOR_SPEC) {
			continue;
		}
		for (int e = 0; e < id->bNumEndpoints; e++) {
			const struct libusb_endpoint_descriptor *ep = &id->endpoint[e];

			if ((ep->bEndpointAddress & LIBUSB_ENDPOINT_IN) &&
			    (ep->bmAttributes & 0x3) == LIBUSB_TRANSFER_TYPE_BULK) {
				u->iface = id->bInterfaceNumber;
				u->ep_in = ep->bEndpointAddress;
				libusb_free_config_descriptor(cfg);
				return 0;
			}
		}
	}
	libusb_free_config_descriptor(cfg);
	snprintf(err, errlen, "device has no vendor interface with a bulk IN endpoint");
	return -1;
}

static int open_device(struct usbt *u, char *err, size_t errlen)
{
	u->h = libusb_open_device_with_vid_pid(u->ctx, SCOPE_USB_VID, SCOPE_USB_PID);
	if (u->h == NULL) {
		snprintf(err, errlen,
			 "no device %04x:%04x found, or no permission to open it "
			 "(plugged in? udev rule installed? see host/udev/)",
			 SCOPE_USB_VID, SCOPE_USB_PID);
		return -1;
	}
	if (find_endpoint(u, err, errlen) != 0) {
		return -1;
	}
	(void)libusb_set_auto_detach_kernel_driver(u->h, 1);

	int r = libusb_claim_interface(u->h, u->iface);

	if (r != 0) {
		snprintf(err, errlen, "claiming interface %u: %s (is another scopectl running?)",
			 u->iface, libusb_strerror(r));
		return -1;
	}
	return 0;
}

static int init_libusb(libusb_context **ctx)
{
#if defined(LIBUSB_API_VERSION) && LIBUSB_API_VERSION >= 0x0100010A
	return libusb_init_context(ctx, NULL, 0);
#else
	return libusb_init(ctx);
#endif
}

struct scope_transport *scope_usb_open(char *err, size_t errlen)
{
	struct usbt *u = calloc(1, sizeof(*u));

	if (u == NULL) {
		snprintf(err, errlen, "out of memory");
		return NULL;
	}
	u->base.ops = &usb_ops;
	u->base.name = "usb";
	atomic_init(&u->active, 0);
	atomic_init(&u->streaming, false);
	atomic_init(&u->failed, false);

	int r = init_libusb(&u->ctx);

	if (r != 0) {
		snprintf(err, errlen, "libusb init: %s", libusb_strerror(r));
		u->ctx = NULL;
		usb_close(&u->base);
		return NULL;
	}
	if (open_device(u, err, errlen) != 0) {
		usb_close(&u->base);
		return NULL;
	}
	return &u->base;
}
