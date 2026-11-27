/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 */

#include <string.h>

#include <zephyr/device.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <zephyr/drivers/usb/usb_buf.h>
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

#define ZMK_USB_HID_NODE DT_CHOSEN(zmk_usb_hid_device)

BUILD_ASSERT(DT_NODE_HAS_STATUS_OKAY(ZMK_USB_HID_NODE),
             "ZMK USB HID requires an enabled zmk,usb-hid-device chosen node");

#define ZMK_USB_HID_PROTOCOL_IDX DT_ENUM_IDX_OR(ZMK_USB_HID_NODE, protocol_code, 0)

// protocol-code enum indices: 0 = none, 1 = keyboard, 2 = mouse
BUILD_ASSERT(ZMK_USB_HID_PROTOCOL_IDX != 2, "ZMK does not support the boot mouse protocol");
BUILD_ASSERT(IS_ENABLED(CONFIG_ZMK_USB_BOOT) == (ZMK_USB_HID_PROTOCOL_IDX == 1),
             "CONFIG_ZMK_USB_BOOT requires protocol-code = \"keyboard\" on the zmk,usb-hid-device node, "
             "and that property requires CONFIG_ZMK_USB_BOOT");

#define ZMK_USB_HID_REPORT_SIZE DT_PROP(ZMK_USB_HID_NODE, in_report_size)

BUILD_ASSERT(sizeof(struct zmk_hid_keyboard_report) <= ZMK_USB_HID_REPORT_SIZE,
             "zmk,usb-hid-device in-report-size is too small for the keyboard report");
BUILD_ASSERT(sizeof(struct zmk_hid_consumer_report) <= ZMK_USB_HID_REPORT_SIZE,
             "zmk,usb-hid-device in-report-size is too small for the consumer report");
#if IS_ENABLED(CONFIG_ZMK_POINTING)
BUILD_ASSERT(sizeof(struct zmk_hid_mouse_report) <= ZMK_USB_HID_REPORT_SIZE,
             "zmk,usb-hid-device in-report-size is too small for the mouse report");
#endif

static const struct device *const hid_dev = DEVICE_DT_GET(ZMK_USB_HID_NODE);

// Reports are copied into this buffer so the transfer isn't affected by later HID state changes,
// and so the buffer meets the UDC alignment requirements.
UDC_STATIC_BUF_DEFINE(report_buf, ZMK_USB_HID_REPORT_SIZE);

// Taken while report_buf is in use by a transfer.
static K_SEM_DEFINE(hid_sem, 1, 1);

static void input_report_done_cb(const struct device *dev, const uint8_t *const report) {
    k_sem_give(&hid_sem);
}

static void iface_ready_cb(const struct device *dev, const bool ready) {
    LOG_DBG("HID interface %s", ready ? "ready" : "not ready");
    if (!ready) {
        // Any in-flight transfer is cancelled when the interface is disabled.
        k_sem_give(&hid_sem);
    }
}

#if IS_ENABLED(CONFIG_ZMK_USB_BOOT)
static uint8_t hid_protocol = HID_PROTOCOL_REPORT;

static void set_proto_cb(const struct device *dev, const uint8_t protocol) {
    hid_protocol = protocol;
}

void zmk_usb_hid_set_protocol(uint8_t protocol) { hid_protocol = protocol; }
#endif /* IS_ENABLED(CONFIG_ZMK_USB_BOOT) */

static uint8_t *get_keyboard_report(size_t *len) {
#if IS_ENABLED(CONFIG_ZMK_USB_BOOT)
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
        switch (id) {
        case ZMK_HID_REPORT_ID_KEYBOARD: {
            size_t size;
            uint8_t *report = get_keyboard_report(&size);
            return copy_report(buf, len, report, size);
        }
        case ZMK_HID_REPORT_ID_CONSUMER: {
            struct zmk_hid_consumer_report *report = zmk_hid_get_consumer_report();
            return copy_report(buf, len, report, sizeof(*report));
        }
        default:
            LOG_ERR("Invalid report ID %d requested", id);
            return -EINVAL;
        }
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
        switch (id) {
#if IS_ENABLED(CONFIG_ZMK_HID_INDICATORS)
        case ZMK_HID_REPORT_ID_LEDS:
            if (len != sizeof(struct zmk_hid_led_report)) {
                LOG_ERR("LED set report is malformed: length=%d", len);
                return -EINVAL;
            } else {
                const struct zmk_hid_led_report *report = (const struct zmk_hid_led_report *)buf;
                struct zmk_endpoint_instance endpoint = {
                    .transport = ZMK_TRANSPORT_USB,
                };
                struct zmk_hid_led_report_body body = report->body;
                zmk_hid_indicators_process_report(&body, endpoint);
            }
            break;
#endif // IS_ENABLED(CONFIG_ZMK_HID_INDICATORS)
        default:
            LOG_ERR("Invalid report ID %d requested", id);
            return -EINVAL;
        }
        break;
    default:
        LOG_ERR("Unsupported report type %d requested", type);
        return -ENOTSUP;
    }

    return 0;
}

static const struct hid_device_ops ops = {
    .iface_ready = iface_ready_cb,
#if IS_ENABLED(CONFIG_ZMK_USB_BOOT)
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
        LOG_WRN("Previous HID report still in progress");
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
#if IS_ENABLED(CONFIG_ZMK_USB_BOOT)
    if (hid_protocol == HID_PROTOCOL_BOOT) {
        return -ENOTSUP;
    }
#endif /* IS_ENABLED(CONFIG_ZMK_USB_BOOT) */

    struct zmk_hid_consumer_report *report = zmk_hid_get_consumer_report();
    return zmk_usb_hid_send_report((uint8_t *)report, sizeof(*report));
}

#if IS_ENABLED(CONFIG_ZMK_POINTING)
int zmk_usb_hid_send_mouse_report() {
#if IS_ENABLED(CONFIG_ZMK_USB_BOOT)
    if (hid_protocol == HID_PROTOCOL_BOOT) {
        return -ENOTSUP;
    }
#endif /* IS_ENABLED(CONFIG_ZMK_USB_BOOT) */

    struct zmk_hid_mouse_report *report = zmk_hid_get_mouse_report();
    return zmk_usb_hid_send_report((uint8_t *)report, sizeof(*report));
}
#endif // IS_ENABLED(CONFIG_ZMK_POINTING)

static int zmk_usb_hid_init(void) {
    if (!device_is_ready(hid_dev)) {
        LOG_ERR("USB HID device is not ready");
        return -ENODEV;
    }

    int err = hid_device_register(hid_dev, zmk_hid_report_desc, sizeof(zmk_hid_report_desc), &ops);
    if (err) {
        LOG_ERR("Failed to register USB HID device (%d)", err);
        return err;
    }

    return 0;
}

// Must run before zmk_usb_init(), as HID devices have to be registered before usbd_init().
BUILD_ASSERT(CONFIG_ZMK_USB_HID_INIT_PRIORITY < CONFIG_ZMK_USB_INIT_PRIORITY,
             "USB HID must be initialized before the USB device");

SYS_INIT(zmk_usb_hid_init, APPLICATION, CONFIG_ZMK_USB_HID_INIT_PRIORITY);
