/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <zmk/keys.h>
#include <zmk/hid.h>

#include <zephyr/usb/usbd.h>

#define USB_ATTRIBUTES                                                                         \
((IS_ENABLED(CONFIG_ZMK_USB_SELF_POWERED) ? USB_SCD_SELF_POWERED : 0) |                        \
(IS_ENABLED(CONFIG_ZMK_USB_REMOTE_WAKEUP) ? USB_SCD_REMOTE_WAKEUP : 0))

enum zmk_usb_conn_state {
    ZMK_USB_CONN_NONE,
    ZMK_USB_CONN_POWERED,
    ZMK_USB_CONN_HID,
};

enum zmk_usb_status {
    ZMK_USB_STATUS_DISCONNECTED,
    ZMK_USB_STATUS_POWERED,
    ZMK_USB_STATUS_CONFIGURED,
    ZMK_USB_STATUS_SUSPENDED,
};

enum zmk_usb_conn_state zmk_usb_get_conn_state(void);
enum zmk_usb_status zmk_usb_get_status(void);

static inline bool zmk_usb_is_powered(void) {
    return zmk_usb_get_conn_state() != ZMK_USB_CONN_NONE;
}

struct usbd_context *zmk_usb_get_context(void);

bool zmk_usb_is_hid_ready(void);

