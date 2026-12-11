/*
 * usb_scope.h - the USB side: a vendor-specific interface with one bulk IN
 * endpoint that streams frames, plus the vendor control requests from
 * scope_proto.h (SET_RATE, START, STOP, GET_STATUS, SET_SIGGEN).
 *
 * VID:PID 1209:0001 is the pid.codes test PID: fine for a personal project,
 * replace it before distributing devices.
 */
#ifndef USB_SCOPE_H
#define USB_SCOPE_H

#include "framer.h"
#include "scope.h"

/* Registers the class, enables the device and starts the TX thread. */
int usb_scope_init(struct scope *scope, struct framer *framer);

/* Wakes the TX thread; safe from interrupt context (the DMA ISR). */
void usb_scope_kick(void);

/* scope_hw flush hook: cancels in-flight transfers and empties the queue. */
void usb_scope_flush(void *ctx);

/* Frames currently queued in the USB stack (for the shell). */
int usb_scope_inflight(void);

#endif /* USB_SCOPE_H */
