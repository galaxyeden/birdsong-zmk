/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 */

#include <zephyr/device.h>
#include <zephyr/init.h>

#include <zephyr/usb/usbd.h>
#include <zephyr/usb/class/hid.h>

#include <zmk/event_manager.h>
#include <zmk/events/usb_conn_state_changed.h>
#include <zmk/keymap.h>
#include <zmk/usb.h>
#include <zmk/usb_hid.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

BUILD_ASSERT(DT_HAS_CHOSEN(zmk_usb_hid_device), "A zmk,usb-hid-device chosen node must be declared");
BUILD_ASSERT(!IS_ENABLED(CONFIG_CDC_ACM_SERIAL_INITIALIZE_AT_BOOT),
             "ZMK manages USB, disable CONFIG_CDC_ACM_SERIAL_INITIALIZE_AT_BOOT");

#define DT_HID_CHOSEN DT_CHOSEN(zmk_usb_hid_device)
#define ZMK_USB_HID_DEV DEVICE_DT_GET(DT_PARENT(DT_HID_CHOSEN)),

// define USB device that will be used

USBD_DEVICE_DEFINE(zmk_usbd, ZMK_USB_HID_DEV, CONFIG_ZMK_USB_VID, CONFIG_ZMK_USB_PID);
USBD_DESC_MANUFACTURER_DEFINE(zmk_usbd_mfr, CONFIG_ZMK_USB_MANUFACTURER_STRING);
USBD_DESC_PRODUCT_DEFINE(zmk_usbd_product, CONFIG_ZMK_USB_PRODUCT_STRING);
USBD_DESC_LANG_DEFINE(zmk_usbd_lang);
IF_ENABLED(CONFIG_HWINFO, (USBD_DESC_SERIAL_NUMBER_DEFINE(zmk_usbd_sn)));

USBD_DESC_CONFIG_DEFINE(fs_cfg_desc, "full speed config");
USBD_DESC_CONFIG_DEFINE(hs_cfg_desc, "high speed config");

static const uint8_t usb_attributes = (IS_ENABLED(CONFIG_ZMK_USB_SELF_POWERED) ?
USB_SCD_SELF_POWERED : 0) |
(IS_ENABLED(CONFIG_ZMK_USB_REMOTE_WAKEUP) ?
USB_SCD_REMOTE_WAKEUP : 0);

USBD_CONFIGURATION_DEFINE(zmk_usbd_fs_cfg, usb_attributes, CONFIG_ZMK_USB_MAX_POWER, &fs_cfg_desc);
#if USBD_SUPPORTS_HIGH_SPEED
USBD_CONFIGURATION_DEFINE(zmk_usbd_hs_cfg, usb_attributes, CONFIG_ZMK_USB_MAX_POWER, &hs_cfg_desc);
#endif

static void raise_usb_status_changed_event(struct k_work *_work) {
    raise_zmk_usb_conn_state_changed(
        (struct zmk_usb_conn_state_changed){.conn_state = zmk_usb_get_conn_state()});
}

K_WORK_DEFINE(usb_status_notifier_work, raise_usb_status_changed_event);

struct usbd_context *zmk_usb_get_context(void) { return &zmk_usbd; }

enum zmk_usb_status zmk_usb_get_status(void) { return usb_status; }

enum zmk_usb_conn_state zmk_usb_get_conn_state(void) {
    LOG_DBG("state: %d", usb_status);
    switch (usb_status) {
        case ZMK_USB_STATUS_CONFIGURED:
        case ZMK_USB_STATUS_SUSPENDED:
            return ZMK_USB_CONN_HID;
        case ZMK_USB_STATUS_DISCONNECTED:
            return ZMK_USB_CONN_NONE;
        default:
            return ZMK_USB_CONN_POWERED;
    }
}

bool zmk_usb_is_hid_ready(void) {
    return zmk_usb_get_conn_state() == ZMK_USB_CONN_HID && is_configured;
}

void usb_status_cb(enum usb_dc_status_code status, const uint8_t *params) {
    // Start-of-frame events are too frequent and noisy to notify, and they're
    // not used within ZMK
    if (status == USB_DC_SOF) {
        return;
    }

#if IS_ENABLED(CONFIG_ZMK_USB_BOOT)
    if (status == USB_DC_RESET) {
        zmk_usb_hid_set_protocol(HID_PROTOCOL_REPORT);
    }
#endif
    usb_status = status;
    if (zmk_usb_get_conn_state() == ZMK_USB_CONN_HID) {
        is_configured |= usb_status == USB_DC_CONFIGURED;
    } else {
        is_configured = false;
    }
    k_work_submit(&usb_status_notifier_work);
};

static int zmk_usb_init(void) {
    int usb_enable_ret;

    usb_enable_ret = usb_enable(usb_status_cb);

    if (usb_enable_ret != 0) {
        LOG_ERR("Unable to enable USB");
        return -EINVAL;
    }

    return 0;
}

SYS_INIT(zmk_usb_init, APPLICATION, CONFIG_ZMK_USB_INIT_PRIORITY);
