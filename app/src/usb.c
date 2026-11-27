/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 */

#include <zephyr/device.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <zephyr/usb/usbd.h>
#include <zephyr/usb/class/hid.h>

#include <zmk/usb.h>
#include <zmk/event_manager.h>
#include <zmk/events/usb_conn_state_changed.h>

#if IS_ENABLED(CONFIG_ZMK_USB)
#include <zmk/usb_hid.h>
#endif

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

BUILD_ASSERT(!IS_ENABLED(CONFIG_CDC_ACM_SERIAL_INITIALIZE_AT_BOOT),
             "ZMK manages the USB device itself; disable CONFIG_CDC_ACM_SERIAL_INITIALIZE_AT_BOOT");

#if IS_ENABLED(CONFIG_ZMK_USB)
#define ZMK_USBD_VID CONFIG_ZMK_USB_VID
#define ZMK_USBD_PID CONFIG_ZMK_USB_PID
#define ZMK_USBD_MANUFACTURER CONFIG_ZMK_USB_MANUFACTURER_STRING
#define ZMK_USBD_PRODUCT CONFIG_ZMK_USB_PRODUCT_STRING
#define ZMK_USBD_MAX_POWER CONFIG_ZMK_USB_MAX_POWER
#define ZMK_USBD_SERIAL_NUMBER IS_ENABLED(CONFIG_ZMK_USB_SERIAL_NUMBER)
#define ZMK_USBD_ATTRIBUTES                                                                        \
    ((IS_ENABLED(CONFIG_ZMK_USB_SELF_POWERED) ? USB_SCD_SELF_POWERED : 0) |                        \
     (IS_ENABLED(CONFIG_ZMK_USB_REMOTE_WAKEUP) ? USB_SCD_REMOTE_WAKEUP : 0))
#else
// USB is only used for logging/Studio (e.g. on a split peripheral), there is no HID interface.
#define ZMK_USBD_VID 0x1D50
#define ZMK_USBD_PID 0x615E
#define ZMK_USBD_MANUFACTURER "ZMK Project"
#define ZMK_USBD_PRODUCT CONFIG_ZMK_KEYBOARD_NAME
#define ZMK_USBD_MAX_POWER 50
#define ZMK_USBD_SERIAL_NUMBER IS_ENABLED(CONFIG_HWINFO)
#define ZMK_USBD_ATTRIBUTES 0
#endif

USBD_DEVICE_DEFINE(zmk_usbd, DEVICE_DT_GET(DT_NODELABEL(zephyr_udc0)), ZMK_USBD_VID, ZMK_USBD_PID);

USBD_DESC_LANG_DEFINE(zmk_usbd_lang);
USBD_DESC_MANUFACTURER_DEFINE(zmk_usbd_mfr, ZMK_USBD_MANUFACTURER);
USBD_DESC_PRODUCT_DEFINE(zmk_usbd_product, ZMK_USBD_PRODUCT);
#if ZMK_USBD_SERIAL_NUMBER
USBD_DESC_SERIAL_NUMBER_DEFINE(zmk_usbd_sn);
#endif

USBD_CONFIGURATION_DEFINE(zmk_usbd_fs_config, ZMK_USBD_ATTRIBUTES, ZMK_USBD_MAX_POWER, NULL);
#if USBD_SUPPORTS_HIGH_SPEED
USBD_CONFIGURATION_DEFINE(zmk_usbd_hs_config, ZMK_USBD_ATTRIBUTES, ZMK_USBD_MAX_POWER, NULL);
#endif

static enum zmk_usb_status usb_status = ZMK_USB_STATUS_DISCONNECTED;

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

bool zmk_usb_is_hid_ready(void) { return usb_status == ZMK_USB_STATUS_CONFIGURED; }

static void set_status(enum zmk_usb_status status) {
    if (status == usb_status) {
        return;
    }

    usb_status = status;
    k_work_submit(&usb_status_notifier_work);
}

static void zmk_usbd_msg_cb(struct usbd_context *const ctx, const struct usbd_msg *msg) {
    LOG_DBG("USBD message: %s", usbd_msg_type_string(msg->type));

    switch (msg->type) {
    // Some controllers (e.g. STM32) report VBUS changes without advertising VBUS detection,
    // in which case the device stays enabled and only the status is tracked.
    case USBD_MSG_VBUS_READY:
        if (usbd_can_detect_vbus(ctx)) {
            int err = usbd_enable(ctx);
            if (err && err != -EALREADY) {
                LOG_ERR("Failed to enable USB device (%d)", err);
            }
        }
        set_status(ZMK_USB_STATUS_POWERED);
        break;
    case USBD_MSG_VBUS_REMOVED:
        if (usbd_can_detect_vbus(ctx)) {
            int err = usbd_disable(ctx);
            if (err && err != -EALREADY) {
                LOG_ERR("Failed to disable USB device (%d)", err);
            }
        }
        set_status(ZMK_USB_STATUS_DISCONNECTED);
        break;
    case USBD_MSG_RESET:
#if IS_ENABLED(CONFIG_ZMK_USB_BOOT)
        zmk_usb_hid_set_protocol(HID_PROTOCOL_REPORT);
#endif
        set_status(ZMK_USB_STATUS_POWERED);
        break;
    case USBD_MSG_CONFIGURATION:
        // The status value is the selected configuration, 0 means unconfigured.
        set_status(msg->status ? ZMK_USB_STATUS_CONFIGURED : ZMK_USB_STATUS_POWERED);
        break;
    case USBD_MSG_SUSPEND:
        if (usb_status == ZMK_USB_STATUS_CONFIGURED) {
            set_status(ZMK_USB_STATUS_SUSPENDED);
        }
        break;
    case USBD_MSG_RESUME:
        if (usb_status == ZMK_USB_STATUS_SUSPENDED) {
            set_status(ZMK_USB_STATUS_CONFIGURED);
        }
        break;
    case USBD_MSG_UDC_ERROR:
    case USBD_MSG_STACK_ERROR:
        LOG_ERR("USB device error: %s (%d)", usbd_msg_type_string(msg->type), msg->status);
        break;
    default:
        break;
    }
}

static int add_configuration(const enum usbd_speed speed, struct usbd_config_node *config) {
    int err = usbd_add_configuration(&zmk_usbd, speed, config);
    if (err) {
        LOG_ERR("Failed to add USB configuration (%d)", err);
        return err;
    }

    err = usbd_register_all_classes(&zmk_usbd, speed, 1, NULL);
    if (err) {
        LOG_ERR("Failed to register USB classes (%d)", err);
        return err;
    }

    // A CDC ACM interface (logging, Studio RPC, console) needs an IAD, which
    // requires the Miscellaneous device class code triple.
    if (IS_ENABLED(CONFIG_USBD_CDC_ACM_CLASS)) {
        err = usbd_device_set_code_triple(&zmk_usbd, speed, USB_BCC_MISCELLANEOUS, 0x02, 0x01);
    } else {
        err = usbd_device_set_code_triple(&zmk_usbd, speed, 0, 0, 0);
    }

    return err;
}

static int zmk_usb_init(void) {
    int err;

    err = usbd_add_descriptor(&zmk_usbd, &zmk_usbd_lang);
    if (!err) {
        err = usbd_add_descriptor(&zmk_usbd, &zmk_usbd_mfr);
    }
    if (!err) {
        err = usbd_add_descriptor(&zmk_usbd, &zmk_usbd_product);
    }
#if ZMK_USBD_SERIAL_NUMBER
    if (!err) {
        err = usbd_add_descriptor(&zmk_usbd, &zmk_usbd_sn);
    }
#endif
    if (err) {
        LOG_ERR("Failed to add USB descriptors (%d)", err);
        return err;
    }

#if USBD_SUPPORTS_HIGH_SPEED
    if (usbd_caps_speed(&zmk_usbd) == USBD_SPEED_HS) {
        err = add_configuration(USBD_SPEED_HS, &zmk_usbd_hs_config);
        if (err) {
            return err;
        }
    }
#endif

    err = add_configuration(USBD_SPEED_FS, &zmk_usbd_fs_config);
    if (err) {
        return err;
    }

    err = usbd_msg_register_cb(&zmk_usbd, zmk_usbd_msg_cb);
    if (err) {
        LOG_ERR("Failed to register USB message callback (%d)", err);
        return err;
    }

    err = usbd_init(&zmk_usbd);
    if (err) {
        LOG_ERR("Failed to initialize USB device (%d)", err);
        return err;
    }

    // Without VBUS detection, the device has to be enabled right away.
    // The status then only changes once a host resets the bus.
    if (!usbd_can_detect_vbus(&zmk_usbd)) {
        err = usbd_enable(&zmk_usbd);
        if (err) {
            LOG_ERR("Failed to enable USB device (%d)", err);
            return err;
        }
    }

    return 0;
}

SYS_INIT(zmk_usb_init, APPLICATION, CONFIG_ZMK_USB_INIT_PRIORITY);
