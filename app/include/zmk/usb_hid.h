/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdint.h>

#include <zephyr/devicetree.h>

#define DT_HID_CHOSEN DT_CHOSEN(zmk_usb_hid_device)
#define HID_IN_REPORT_SIZE DT_PROP(DT_HID_CHOSEN, in_report_size)

#define HID_MODE_DT_INDEX DT_ENUM_IDX_OR(DT_HID_CHOSEN, protocol_code, 0)
#define HID_MODE_NONE_VAL 0
#define HID_MODE_KEYBOARD_VAL 1
#define HID_MODE_MOUSE_VAL 2

#if HID_MODE_DT_INDEX == HID_MODE_KEYBOARD_VAL
#define HID_MODE_KEYBOARD true
#endif // HID_MODE_DT_INDEX == HID_MODE_KEYBOARD_VAL

int zmk_usb_hid_send_keyboard_report(void);
int zmk_usb_hid_send_consumer_report(void);

#if IS_ENABLED(CONFIG_ZMK_POINTING)
int zmk_usb_hid_send_mouse_report(void);
#endif // IS_ENABLED(CONFIG_ZMK_POINTING)
