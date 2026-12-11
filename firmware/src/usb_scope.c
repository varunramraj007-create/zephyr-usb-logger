/* usb_scope.c - see usb_scope.h. Built on Zephyr's "device_next" USB stack. */
#include "usb_scope.h"

#include <errno.h>
#include <zephyr/drivers/usb/udc.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/usb/usbd.h>

LOG_MODULE_REGISTER(usb_scope, LOG_LEVEL_INF);

/* Two transfers queued in the controller: one on the wire, one ready, so
 * the bus never idles waiting for the thread to wake. */
#define TX_INFLIGHT_MAX   2
#define TX_STACK_SIZE     1024
#define TX_PRIORITY       2
#define USB_MAX_POWER_MA  100
#define SCOPE_EP_IN_ADDR  0x81 /* endpoint 1, IN */
#define SCOPE_NUM_ENDPOINTS 1

/* ---- descriptors --------------------------------------------------------- */
struct scope_usb_desc {
	struct usb_if_descriptor if0;
	struct usb_ep_descriptor if0_in_ep;
	struct usb_desc_header nil_desc;
};

/* The stack rewrites bInterfaceNumber and bEndpointAddress at registration,
 * so they are read back from here at runtime. */
static struct scope_usb_desc scope_desc = {
	.if0 = {
		.bLength = sizeof(struct usb_if_descriptor),
		.bDescriptorType = USB_DESC_INTERFACE,
		.bInterfaceNumber = 0,
		.bAlternateSetting = 0,
		.bNumEndpoints = SCOPE_NUM_ENDPOINTS,
		.bInterfaceClass = USB_BCC_VENDOR,
		.bInterfaceSubClass = 0,
		.bInterfaceProtocol = 0,
		.iInterface = 0,
	},
	.if0_in_ep = {
		.bLength = sizeof(struct usb_ep_descriptor),
		.bDescriptorType = USB_DESC_ENDPOINT,
		.bEndpointAddress = SCOPE_EP_IN_ADDR,
		.bmAttributes = USB_EP_TYPE_BULK,
		.wMaxPacketSize = sys_cpu_to_le16(SCOPE_USB_PACKET_BYTES),
		.bInterval = 0,
	},
	.nil_desc = { .bLength = 0, .bDescriptorType = 0 },
};

static const struct usb_desc_header *const scope_fs_desc[] = {
	(const struct usb_desc_header *)&scope_desc.if0,
	(const struct usb_desc_header *)&scope_desc.if0_in_ep,
	(const struct usb_desc_header *)&scope_desc.nil_desc,
};

/* ---- state --------------------------------------------------------------- */
static struct {
	struct scope *scope;
	struct framer *framer;
	struct usbd_class_data *c_data;
	atomic_t enabled;
	atomic_t inflight;
} us;

K_SEM_DEFINE(tx_kick, 0, 1);
/* Serialises the frame consumer: the TX thread vs. usb_scope_flush(). */
K_MUTEX_DEFINE(consumer_lock);

static uint8_t ep_in(void)
{
	return scope_desc.if0_in_ep.bEndpointAddress;
}

void usb_scope_kick(void)
{
	k_sem_give(&tx_kick);
}

int usb_scope_inflight(void)
{
	return (int)atomic_get(&us.inflight);
}

/* ---- streaming ----------------------------------------------------------- */
static int submit_frame(const uint8_t *frame)
{
	struct net_buf *buf = usbd_ep_buf_alloc(us.c_data, ep_in(), SCOPE_FRAME_BYTES);

	if (buf == NULL) {
		return -ENOMEM; /* pool busy: retry when a transfer completes */
	}
	net_buf_add_mem(buf, frame, SCOPE_FRAME_BYTES);
	atomic_inc(&us.inflight);

	int err = usbd_ep_enqueue(us.c_data, buf);

	if (err != 0) {
		atomic_dec(&us.inflight);
		net_buf_unref(buf);
	}
	return err;
}

/* Never below zero: after a re-enable resets the count, a late cancel
 * callback for a transfer from before the reset must not drive it negative
 * (a negative count would switch off the TX_INFLIGHT_MAX limit). */
static void inflight_dec(void)
{
	atomic_val_t v;

	do {
		v = atomic_get(&us.inflight);
		if (v <= 0) {
			return;
		}
	} while (!atomic_cas(&us.inflight, v, v - 1));
}

static void tx_thread(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	for (;;) {
		k_sem_take(&tx_kick, K_FOREVER);
		k_mutex_lock(&consumer_lock, K_FOREVER);
		while (atomic_get(&us.enabled) && atomic_get(&us.inflight) < TX_INFLIGHT_MAX) {
			const uint8_t *frame = framer_peek(us.framer);

			if (frame == NULL || submit_frame(frame) != 0) {
				break; /* nothing queued, or retry on the next kick */
			}
			framer_release(us.framer);
		}
		k_mutex_unlock(&consumer_lock);
	}
}

K_THREAD_DEFINE(scope_tx, TX_STACK_SIZE, tx_thread, NULL, NULL, NULL, TX_PRIORITY, 0, 0);

void usb_scope_flush(void *ctx)
{
	ARG_UNUSED(ctx);
	k_mutex_lock(&consumer_lock, K_FOREVER);
	if (atomic_get(&us.enabled)) {
		/* cancelled transfers come back through scope_request() with
		 * -ECONNABORTED, which keeps the in-flight count right */
		(void)usbd_ep_dequeue(usbd_class_get_ctx(us.c_data), ep_in());
	}
	framer_flush(us.framer);
	k_mutex_unlock(&consumer_lock);
}

/* ---- class callbacks (USB stack thread) -------------------------------- */
static int scope_request(struct usbd_class_data *const c_data, struct net_buf *buf, int err)
{
	ARG_UNUSED(c_data);
	const struct udc_buf_info *bi = udc_get_buf_info(buf);

	if (bi->ep == ep_in()) {
		inflight_dec();
		if (err == 0) {
			scope_note_frame_sent(us.scope);
		} else if (err != -ECONNABORTED) {
			LOG_WRN("bulk IN transfer failed (%d)", err);
		}
	}
	net_buf_unref(buf);
	usb_scope_kick();
	return 0;
}

static int data_stage_u32(const struct usb_setup_packet *setup, const struct net_buf *buf,
			  uint32_t *out)
{
	if (setup->wLength != sizeof(uint32_t)) {
		return -EINVAL;
	}
	if (buf == NULL) {
		return 1; /* setup stage: accept, the value arrives next */
	}
	if (buf->len != sizeof(uint32_t)) {
		return -EINVAL;
	}
	*out = sys_get_le32(buf->data);
	return 0;
}

static int scope_control_to_dev(struct usbd_class_data *const c_data,
				const struct usb_setup_packet *const setup,
				const struct net_buf *const buf)
{
	ARG_UNUSED(c_data);
	uint32_t value = 0;
	int ret;

	if (setup->RequestType.type != USB_REQTYPE_TYPE_VENDOR) {
		return -ENOTSUP;
	}
	switch (setup->bRequest) {
	case SCOPE_REQ_START:
		return setup->wLength != 0 ? -EINVAL : scope_start(us.scope);
	case SCOPE_REQ_STOP:
		if (setup->wLength != 0) {
			return -EINVAL;
		}
		scope_stop(us.scope);
		return 0;
	case SCOPE_REQ_SET_RATE:
		ret = data_stage_u32(setup, buf, &value);
		return ret != 0 ? MIN(ret, 0) : scope_set_rate(us.scope, value);
	case SCOPE_REQ_SET_SIGGEN:
		ret = data_stage_u32(setup, buf, &value);
		return ret != 0 ? MIN(ret, 0) : scope_set_siggen(us.scope, value);
	default:
		return -ENOTSUP;
	}
}

static struct net_buf *scope_control_to_host(struct usbd_class_data *const c_data,
					     const struct usb_setup_packet *const setup)
{
	if (setup->RequestType.type != USB_REQTYPE_TYPE_VENDOR ||
	    setup->bRequest != SCOPE_REQ_GET_STATUS) {
		return NULL; /* STALL */
	}

	struct scope_status st;
	uint8_t raw[SCOPE_STATUS_BYTES];
	uint16_t len = sizeof(raw);

	if (setup->wLength < sizeof(raw)) {
		return NULL; /* STALL: the host must ask for the whole status */
	}

	scope_get_status(us.scope, &st);
	scope_status_encode(&st, raw);

	struct net_buf *buf = usbd_ep_ctrl_data_in_alloc(usbd_class_get_ctx(c_data), len);

	if (buf != NULL) {
		net_buf_add_mem(buf, raw, len);
	}
	return buf;
}

static const void *scope_get_desc(struct usbd_class_data *const c_data,
				  const enum usbd_speed speed)
{
	ARG_UNUSED(c_data);
	ARG_UNUSED(speed); /* the F103 is full-speed only */
	return scope_fs_desc;
}

static void scope_enable(struct usbd_class_data *const c_data)
{
	ARG_UNUSED(c_data);
	/* the stack cancels and frees every transfer when it disables the
	 * interface, so nothing is in flight when it is enabled again */
	atomic_set(&us.inflight, 0);
	atomic_set(&us.enabled, 1);
	LOG_INF("host configured the device");
	usb_scope_kick();
}

static void scope_disable(struct usbd_class_data *const c_data)
{
	ARG_UNUSED(c_data);
	atomic_set(&us.enabled, 0);
	/* nobody is listening: stop sampling instead of counting drops */
	scope_stop(us.scope);
	LOG_INF("host disconnected or reset the device");
}

static int scope_class_init(struct usbd_class_data *const c_data)
{
	us.c_data = c_data;
	return 0;
}

static const struct usbd_class_api scope_api = {
	.request = scope_request,
	.control_to_dev = scope_control_to_dev,
	.control_to_host = scope_control_to_host,
	.get_desc = scope_get_desc,
	.enable = scope_enable,
	.disable = scope_disable,
	.init = scope_class_init,
};

USBD_DEFINE_CLASS(scope_fn, &scope_api, NULL, NULL);

/* ---- device -------------------------------------------------------------- */
USBD_DEVICE_DEFINE(scope_usbd, DEVICE_DT_GET(DT_NODELABEL(zephyr_udc0)),
		   SCOPE_USB_VID, SCOPE_USB_PID);
USBD_DESC_LANG_DEFINE(scope_lang);
USBD_DESC_MANUFACTURER_DEFINE(scope_mfr, "zephyr-usb-logger");
USBD_DESC_PRODUCT_DEFINE(scope_product, "USB Scope Logger");
USBD_DESC_SERIAL_NUMBER_DEFINE(scope_sn); /* the chip's unique ID, via hwinfo */
USBD_DESC_CONFIG_DEFINE(scope_fs_cfg_desc, "Full-Speed Configuration");
USBD_CONFIGURATION_DEFINE(scope_fs_config, 0, USB_MAX_POWER_MA, &scope_fs_cfg_desc);

static int add_descriptors(void)
{
	struct usbd_desc_node *const nodes[] = {
		&scope_lang, &scope_mfr, &scope_product, &scope_sn,
	};

	for (size_t i = 0; i < ARRAY_SIZE(nodes); i++) {
		int err = usbd_add_descriptor(&scope_usbd, nodes[i]);

		if (err != 0) {
			return err;
		}
	}
	return 0;
}

int usb_scope_init(struct scope *scope, struct framer *framer)
{
	us.scope = scope;
	us.framer = framer;

	int err = add_descriptors();

	if (err == 0) {
		err = usbd_add_configuration(&scope_usbd, USBD_SPEED_FS, &scope_fs_config);
	}
	if (err == 0) {
		err = usbd_register_class(&scope_usbd, "scope_fn", USBD_SPEED_FS, 1);
	}
	if (err == 0) {
		err = usbd_device_set_code_triple(&scope_usbd, USBD_SPEED_FS, 0, 0, 0);
	}
	if (err == 0) {
		err = usbd_init(&scope_usbd);
	}
	if (err == 0) {
		err = usbd_enable(&scope_usbd);
	}
	if (err != 0) {
		LOG_ERR("USB setup failed (%d)", err);
	}
	return err;
}
