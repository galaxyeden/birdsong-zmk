/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdbool.h>

#include <zephyr/usb/usbd.h>

#include <zmk/keys.h>
#include <zmk/hid.h>

enum zmk_usb_conn_state {
    ZMK_USB_CONN_NONE,
    ZMK_USB_CONN_POWERED,
    ZMK_USB_CONN_HID,
};

enum zmk_usb_status {
    // No VBUS, or not yet seen by the host.
    ZMK_USB_STATUS_DISCONNECTED,
    // Powered/reset by a host, but not configured.
    ZMK_USB_STATUS_POWERED,
    ZMK_USB_STATUS_CONFIGURED,
    // Configured, then suspended by the host.
    ZMK_USB_STATUS_SUSPENDED,
};

enum zmk_usb_status zmk_usb_get_status(void);
enum zmk_usb_conn_state zmk_usb_get_conn_state(void);

// The USB device context owned by ZMK, for modules that need to interact with the USB device.
struct usbd_context *zmk_usb_get_context(void);

static inline bool zmk_usb_is_powered(void) {
    return zmk_usb_get_conn_state() != ZMK_USB_CONN_NONE;
}
bool zmk_usb_is_hid_ready(void);
