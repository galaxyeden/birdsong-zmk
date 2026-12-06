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
#define ZMK_USB_UDC_DEV DEVICE_DT_GET(DT_NODELABEL(zephyr_udc0))

// define USB device that will be used

USBD_DEVICE_DEFINE(zmk_usbd, ZMK_USB_UDC_DEV, CONFIG_ZMK_USB_VID, CONFIG_ZMK_USB_PID);
USBD_DESC_MANUFACTURER_DEFINE(zmk_usbd_mfr, CONFIG_ZMK_USB_MANUFACTURER_STRING);
USBD_DESC_PRODUCT_DEFINE(zmk_usbd_product, CONFIG_ZMK_USB_PRODUCT_STRING);
USBD_DESC_LANG_DEFINE(zmk_usbd_lang);
IF_ENABLED(CONFIG_HWINFO, (USBD_DESC_SERIAL_NUMBER_DEFINE(zmk_usbd_serial)));

USBD_DESC_CONFIG_DEFINE(fs_cfg_desc, "full speed config");

USBD_CONFIGURATION_DEFINE(zmk_usbd_fs_cfg, USB_ATTRIBUTES, CONFIG_ZMK_USB_MAX_POWER, &fs_cfg_desc);

#if IS_ENABLED(CONFIG_USBD_MAX_SPEED_HIGH)
USBD_DESC_CONFIG_DEFINE(hs_cfg_desc, "high speed config");
USBD_CONFIGURATION_DEFINE(zmk_usbd_hs_cfg, USB_ATTRIBUTES, CONFIG_ZMK_USB_MAX_POWER, &hs_cfg_desc);
#endif // IS_ENABLED(CONFIG_USBD_MAX_SPEED_HIGH)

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

static void set_usb_status(enum zmk_usb_status status) {
    if (status == usb_status) {
        return;
    };
    usb_status = status;
    k_work_submit(&usb_status_notifier_work);
}

#if HID_MODE_KEYBOARD
    if (status == USB_DC_RESET) {
        zmk_usb_hid_set_protocol(HID_PROTOCOL_REPORT);
    }
#endif // HID_MODE_KEYBOARD
    usb_status = status;
    if (zmk_usb_get_conn_state() == ZMK_USB_CONN_HID) {
        is_configured |= usb_status == USB_DC_CONFIGURED;
    } else {
        is_configured = false;
    }
    k_work_submit(&usb_status_notifier_work);
};

static void zmk_usbd_msg_cb(struct usbd_context *const ctx, const struct usbd_msg *msg) {
    LOG_DBG("USB msg: %s", usbd_msg_type_string(msg->type));

    switch (msg->type) {
        case USBD_MSG_VBUS_READY:
            if (usbd_can_detect_vbus(ctx)) {
                int ret = usbd_enable(ctx);
                if (ret < 0 && ret != -EALREADY) {
                    LOG_ERR("failed to enable USB device, error %d", ret);
                }
            }
            set_usb_status(ZMK_USB_STATUS_POWERED);
            break;
        case USBD_MSG_VBUS_REMOVED:
            if (usbd_can_detect_vbus(ctx)) {
                int ret = usbd_disable(ctx);
                if (ret < 0 && ret != -EALREADY) {
                    LOG_ERR("failed to disable USB device, error %d", ret);
                }
            }
            set_usb_status(ZMK_USB_STATUS_DISCONNECTED);
            break;
        case USBD_MSG_RESET:
            set_usb_status(ZMK_USB_STATUS_POWERED);
            break;
        case USBD_MSG_CONFIGURATION:
            set_usb_status(msg->status ? ZMK_USB_STATUS_CONFIGURED : ZMK_USB_STATUS_POWERED);
            break;
        case USBD_MSG_SUSPEND:
            if (usb_status == ZMK_USB_STATUS_CONFIGURED) {
                set_usb_status(ZMK_USB_STATUS_SUSPENDED);
            }
            break;
        case USBD_MSG_RESUME:
            if (usb_status == ZMK_USB_STATUS_SUSPENDED) {
                set_usb_status(ZMK_USB_STATUS_CONFIGURED);
            }
            break;
        case USBD_MSG_UDC_ERROR:
        case USBD_MSG_STACK_ERROR:
            LOG_ERR("USB error: %s (%d)", usbd_msg_type_string(msg->type), msg->status);
            break;
        default:
            // possibly want to include a debug log here depending on noise of unhandled messages?
            break;
    }
}

static int add_configuration(const enum usbd_speed speed, struct usbd_config_node *config) {
    int ret = usbd_add_configuration(&zmk_usbd, speed, config);
    if (ret < 0) {
        LOG_ERR("unable to add configuration, error %d", ret);
        return ret;
    }

    // register all USB classes to allow for shell, logging, studio, etc shared with HID)
    ret = usbd_register_all_classes(&zmk_usbd, speed, 1, NULL);
    if (ret < 0) {
        LOG_ERR("unable to register classes, error %d", ret);
        return ret;
    }

    if (IS_ENABLED(CONFIG_USBD_CDC_ACM_CLASS)) {
        ret = usbd_device_set_code_triple(&zmk_usbd, speed, USB_BCC_MISCELLANEOUS, 0x02, 0x01);
    } else {
        ret = usbd_device_set_code_triple(&zmk_usbd, speed, 0, 0, 0);
    }

    return ret;
}

static int zmk_usb_init(void) {
    int ret;

    ret = usbd_add_descriptor(&zmk_usbd, &zmk_usbd_lang);
    if (ret < 0) {
        LOG_ERR("unable to add language to descriptor, error %d", ret);
        return ret;
    }
    ret = usbd_add_descriptor(&zmk_usbd, &zmk_usbd_mfr);
    if (ret < 0) {
        LOG_ERR("unable to add manufacturer to descriptor, error %d", ret);
        return ret;
    }
    ret = usbd_add_descriptor(&zmk_usbd, &zmk_usbd_product);
    if (ret < 0) {
        LOG_ERR("unable to add product to descriptor, error %d", ret);
        return ret;
    }

#if IS_ENABLED(CONFIG_HWINFO)
    ret = usbd_add_descriptor(&zmk_usbd, &zmk_usbd_serial);
    if (ret < 0) {
        LOG_ERR("unable to add serial number to descriptor, error %d", ret);
        return ret;
    }
#endif // IS_ENABLED(CONFIG_HWINFO)

#if IS_ENABLED(CONFIG_USBD_MAX_SPEED_HIGH)
    if (usbd_caps_speed(&zmk_usbd) == USBD_SPEED_HS) {
        ret = add_configuration(USBD_SPEED_HS, &zmk_usbd_hs_cfg);
        if (ret < 0) {
            LOG_ERR("unable to add high speed config, error %d", ret);
            return ret;
        }
    }
#endif // IS_ENABLED(CONFIG_USBD_MAX_SPEED_HIGH)

    ret = add_configuration(USBD_SPEED_FS, &zmk_usbd_fs_cfg);
    if (ret < 0) {
        LOG_ERR("unable to add full speed config, error %d", ret);
        return ret;
    }
    ret = usbd_msg_register_cb(&zmk_usbd, zmk_usbd_msg_cb);
    if (ret < 0) {
        LOG_ERR("unable to register USB message callback, error %d", ret);
        return ret;
    }
    ret = usbd_init(&zmk_usbd);
    if (ret < 0) {
        LOG_ERR("failed to initialize USB device, error %d", ret);
        return ret;
    }

    // this step is needed when VBUS detection isn't possible – it may be worth disabling this to test VBUS
    // detection in QA
    if (!usbd_can_detect_vbus(&zmk_usbd)) {
        ret = usbd_enable(&zmk_usbd);
        if (ret < 0) {
            LOG_ERR("failed to enable USB device, error %d", ret);
            return ret;
        }
    }

    return ret;
}

SYS_INIT(zmk_usb_init, APPLICATION, CONFIG_ZMK_USB_INIT_PRIORITY);
