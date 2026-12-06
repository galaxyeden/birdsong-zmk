/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 */

#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/usb/usb_buf.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/usb/usbd.h>
#include <zephyr/usb/class/hid.h>
#include <zephyr/usb/class/usbd_hid.h>

#include <zmk/usb.h>
#include <zmk/usb_hid.h>
#include <zmk/hid.h>
#include <zmk/keymap.h>

#if IS_ENABLED(CONFIG_ZMK_POINTING_SMOOTH_SCROLLING)
#include <zmk/pointing/resolution_multipliers.h>
#endif // IS_ENABLED(CONFIG_ZMK_POINTING_SMOOTH_SCROLLING)

#if IS_ENABLED(CONFIG_ZMK_HID_INDICATORS)
#include <zmk/hid_indicators.h>
#endif // IS_ENABLED(CONFIG_ZMK_HID_INDICATORS)

#include <zmk/event_manager.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

BUILD_ASSERT(DT_HAS_CHOSEN(zmk_usb_hid_device), "A zmk,usb-hid-device chosen node must be declared");

BUILD_ASSERT(CONFIG_ZMK_USB_HID_INIT_PRIORITY < CONFIG_ZMK_USB_INIT_PRIORITY,
             "USB HID device init must run before USB init");

BUILD_ASSERT(HID_MODE_DT_INDEX != HID_MODE_MOUSE_VAL, "ZMK does not support the boot mouse protocol");

#define ZMK_USB_HID_REPORT_SIZE DT_PROP(DT_HID_CHOSEN, in_report_size)

BUILD_ASSERT(sizeof(struct zmk_hid_keyboard_report) <= ZMK_USB_HID_REPORT_SIZE,
             "zmk,usb-hid-device in-report-size is too small for the keyboard report");
BUILD_ASSERT(sizeof(struct zmk_hid_consumer_report) <= ZMK_USB_HID_REPORT_SIZE,
             "zmk,usb-hid-device in-report-size is too small for the consumer report");
#if IS_ENABLED(CONFIG_ZMK_POINTING)
BUILD_ASSERT(sizeof(struct zmk_hid_mouse_report) <= ZMK_USB_HID_REPORT_SIZE,
             "zmk,usb-hid-device in-report-size is too small for the mouse report");
#endif // IS_ENABLED(CONFIG_ZMK_POINTING)

static const struct device *const hid_dev = DEVICE_DT_GET(DT_HID_CHOSEN);

// reports are copied here so an in-flight transfer isn't changed by later HID state changes, and
// so the buffer meets the UDC alignment requirements
UDC_STATIC_BUF_DEFINE(report_buf, ZMK_USB_HID_REPORT_SIZE);

// taken while report_buf is in use by a transfer
static K_SEM_DEFINE(hid_sem, 1, 1);

static void input_report_done_cb(const struct device *dev, const uint8_t *const report) {
    k_sem_give(&hid_sem);
}

#if HID_MODE_KEYBOARD
static uint8_t hid_protocol = HID_PROTOCOL_REPORT;

static void set_proto_cb(const struct device *dev, const uint8_t protocol) {
    LOG_DBG("HID protocol set to %s", protocol == HID_PROTOCOL_BOOT ? "boot" : "report");
    hid_protocol = protocol;
}

static bool is_boot_protocol(void) { return hid_protocol == HID_PROTOCOL_BOOT; }
#else
static bool is_boot_protocol(void) { return false; }
#endif // HID_MODE_KEYBOARD

static void iface_ready_cb(const struct device *dev, const bool ready) {
    LOG_DBG("HID interface %s", ready ? "ready" : "not ready");
    if (ready) {
        // the HID class silently returns to report protocol whenever the interface is enabled
#if HID_MODE_KEYBOARD
        hid_protocol = HID_PROTOCOL_REPORT;
#endif
    } else {
        // in-flight transfers are cancelled when the interface is disabled
        k_sem_give(&hid_sem);
    }
}

static uint8_t *get_keyboard_report(size_t *len) {
#if HID_MODE_KEYBOARD
    if (hid_protocol != HID_PROTOCOL_REPORT) {
        zmk_hid_boot_report_t *boot_report = zmk_hid_get_boot_report();
        *len = sizeof(*boot_report);
        return (uint8_t *)boot_report;
    }
#endif
    struct zmk_hid_keyboard_report *report = zmk_hid_get_keyboard_report();
    *len = sizeof(*report);
    return (uint8_t *)report;
}

static int copy_report(uint8_t *const buf, const uint16_t len, const void *report, size_t size) {
    size = MIN(size, len);
    memcpy(buf, report, size);
    return size;
}

static int get_report_cb(const struct device *dev, const uint8_t type, const uint8_t id,
                         const uint16_t len, uint8_t *const buf) {
    switch (type) {
    case HID_REPORT_TYPE_FEATURE:
        switch (id) {
#if IS_ENABLED(CONFIG_ZMK_POINTING_SMOOTH_SCROLLING)
        case ZMK_HID_REPORT_ID_MOUSE: {
            struct zmk_hid_mouse_resolution_feature_report res_feature_report = {
                .report_id = ZMK_HID_REPORT_ID_MOUSE,
            };
            struct zmk_endpoint_instance endpoint = {
                .transport = ZMK_TRANSPORT_USB,
            };
            struct zmk_pointing_resolution_multipliers mult =
                zmk_pointing_resolution_multipliers_get_profile(endpoint);

            res_feature_report.body.wheel_res = mult.wheel;
            res_feature_report.body.hwheel_res = mult.hor_wheel;
            return copy_report(buf, len, &res_feature_report, sizeof(res_feature_report));
        }
#endif // IS_ENABLED(CONFIG_ZMK_POINTING_SMOOTH_SCROLLING)
        default:
            return -ENOTSUP;
        }
    case HID_REPORT_TYPE_INPUT:
        // boot protocol reports have no report ID, so hosts request ID 0
        if (id == ZMK_HID_REPORT_ID_KEYBOARD || (id == 0 && is_boot_protocol())) {
            size_t size;
            uint8_t *report = get_keyboard_report(&size);
            return copy_report(buf, len, report, size);
        }
        if (id == ZMK_HID_REPORT_ID_CONSUMER && !is_boot_protocol()) {
            struct zmk_hid_consumer_report *report = zmk_hid_get_consumer_report();
            return copy_report(buf, len, report, sizeof(*report));
        }
        LOG_ERR("Invalid report ID %d requested", id);
        return -EINVAL;
    default:
        /*
         * 7.2.1 of the HID v1.11 spec is unclear about handling requests for reports that do not
         * exist For requested reports that aren't input reports, return -ENOTSUP like the Zephyr
         * subsys does
         */
        LOG_ERR("Unsupported report type %d requested", type);
        return -ENOTSUP;
    }
}

#if IS_ENABLED(CONFIG_ZMK_HID_INDICATORS)
static void process_led_report(const struct zmk_hid_led_report_body *report_body) {
    struct zmk_endpoint_instance endpoint = {
        .transport = ZMK_TRANSPORT_USB,
    };
    struct zmk_hid_led_report_body body = *report_body;
    zmk_hid_indicators_process_report(&body, endpoint);
}
#endif // IS_ENABLED(CONFIG_ZMK_HID_INDICATORS)

static int set_report_cb(const struct device *dev, const uint8_t type, const uint8_t id,
                         const uint16_t len, const uint8_t *const buf) {
    switch (type) {
    case HID_REPORT_TYPE_FEATURE:
        switch (id) {
#if IS_ENABLED(CONFIG_ZMK_POINTING_SMOOTH_SCROLLING)
        case ZMK_HID_REPORT_ID_MOUSE: {
            if (len != sizeof(struct zmk_hid_mouse_resolution_feature_report)) {
                return -EINVAL;
            }

            const struct zmk_hid_mouse_resolution_feature_report *report =
                (const struct zmk_hid_mouse_resolution_feature_report *)buf;
            struct zmk_endpoint_instance endpoint = {
                .transport = ZMK_TRANSPORT_USB,
            };

            zmk_pointing_resolution_multipliers_process_report(&report->body, endpoint);
            break;
        }
#endif // IS_ENABLED(CONFIG_ZMK_POINTING_SMOOTH_SCROLLING)
        default:
            return -ENOTSUP;
        }
        break;

    case HID_REPORT_TYPE_OUTPUT:
#if IS_ENABLED(CONFIG_ZMK_HID_INDICATORS)
        // boot protocol LED reports are a single byte without a report ID
        if (id == 0 && is_boot_protocol()) {
            if (len != sizeof(struct zmk_hid_led_report_body)) {
                LOG_ERR("Boot LED set report is malformed: length=%d", len);
                return -EINVAL;
            }
            process_led_report((const struct zmk_hid_led_report_body *)buf);
            break;
        }

        if (id == ZMK_HID_REPORT_ID_LEDS) {
            if (len != sizeof(struct zmk_hid_led_report)) {
                LOG_ERR("LED set report is malformed: length=%d", len);
                return -EINVAL;
            }
            process_led_report(&((const struct zmk_hid_led_report *)buf)->body);
            break;
        }
#endif // IS_ENABLED(CONFIG_ZMK_HID_INDICATORS)
        LOG_ERR("Invalid report ID %d requested", id);
        return -EINVAL;
    default:
        LOG_ERR("Unsupported report type %d requested", type);
        return -ENOTSUP;
    }

    return 0;
}

static const struct hid_device_ops ops = {
    .iface_ready = iface_ready_cb,
#if HID_MODE_KEYBOARD
    .set_protocol = set_proto_cb,
#endif
    .input_report_done = input_report_done_cb,
    .get_report = get_report_cb,
    .set_report = set_report_cb,
};

static int zmk_usb_hid_send_report(const uint8_t *report, size_t len) {
    switch (zmk_usb_get_status()) {
    case ZMK_USB_STATUS_SUSPENDED:
        return usbd_wakeup_request(zmk_usb_get_context());
    case ZMK_USB_STATUS_CONFIGURED:
        break;
    default:
        return -ENODEV;
    }

    if (len > ZMK_USB_HID_REPORT_SIZE) {
        return -EMSGSIZE;
    }

    int err = k_sem_take(&hid_sem, K_MSEC(30));
    if (err) {
        LOG_WRN("previous HID report still in progress");
        return err;
    }

    memcpy(report_buf, report, len);
    err = hid_device_submit_report(hid_dev, len, report_buf);
    if (err) {
        k_sem_give(&hid_sem);
    }

    return err;
}

int zmk_usb_hid_send_keyboard_report(void) {
    size_t len;
    uint8_t *report = get_keyboard_report(&len);
    return zmk_usb_hid_send_report(report, len);
}

int zmk_usb_hid_send_consumer_report(void) {
#if HID_MODE_KEYBOARD
    if (hid_protocol == HID_PROTOCOL_BOOT) {
        return -ENOTSUP;
    }
#endif // HID_MODE_KEYBOARD

    struct zmk_hid_consumer_report *report = zmk_hid_get_consumer_report();
    return zmk_usb_hid_send_report((uint8_t *)report, sizeof(*report));
}

#if IS_ENABLED(CONFIG_ZMK_POINTING)
int zmk_usb_hid_send_mouse_report() {
#if HID_MODE_KEYBOARD
    if (hid_protocol == HID_PROTOCOL_BOOT) {
        return -ENOTSUP;
    }
#endif // HID_MODE_KEYBOARD

    struct zmk_hid_mouse_report *report = zmk_hid_get_mouse_report();
    return zmk_usb_hid_send_report((uint8_t *)report, sizeof(*report));
}
#endif // IS_ENABLED(CONFIG_ZMK_POINTING)

static int zmk_usb_hid_init(void) {
    if (!device_is_ready(hid_dev)) {
        LOG_ERR("USB HID device is not ready");
        return -ENODEV;
    }

    int ret = hid_device_register(hid_dev, zmk_hid_report_desc, sizeof(zmk_hid_report_desc), &ops);
    if (ret < 0) {
        LOG_ERR("unable to register USB HID device (%d)", ret);
        return ret;
    }

    return 0;
}

SYS_INIT(zmk_usb_hid_init, APPLICATION, CONFIG_ZMK_USB_HID_INIT_PRIORITY);
