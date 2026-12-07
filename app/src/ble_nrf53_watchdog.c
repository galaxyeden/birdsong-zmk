/*
 * Copyright (c) 2026 The ZMK Contributors
 * Watchdog to handle crash of nRF5340 CPUNET
 *
 * SPDX-License-Identifier: MIT
 */

#include <zephyr/bluetooth/hci.h>
#include <zephyr/bluetooth/hci_vs.h>
#include <zephyr/init.h>
#include <zephyr/logging/log.h>
#include <zephyr/logging/log_ctrl.h>
#include <zephyr/net_buf.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/reboot.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

static void log_ctrl_assert(struct net_buf_simple *buf) {
    if (buf->len < sizeof(uint32_t) + 1) {
        LOG_ERR("Network core controller assert, rebooting");
        return;
    }

    uint32_t line = sys_get_le32(&buf->data[buf->len - sizeof(uint32_t)]);
    int name_len = buf->len - sizeof(uint32_t) - 1;

    LOG_ERR("Network core controller assert at %.*s:%u, rebooting", name_len, buf->data, line);
}

static bool net_watchdog_evt(struct net_buf_simple *buf) {
    if (buf->len < sizeof(struct bt_hci_evt_vs)) {
        return false;
    }

    struct bt_hci_evt_vs *evt = net_buf_simple_pull_mem(buf, sizeof(*evt));

    switch (evt->subevent) {
    case BT_HCI_EVT_VS_ERROR_DATA_TYPE_STACK_FRAME:
        LOG_ERR("Network core fault, rebooting");
        break;
    case BT_HCI_EVT_VS_ERROR_DATA_TYPE_CTRL_ASSERT:
        log_ctrl_assert(buf);
        break;
    default:
        return false;
    }

    LOG_PANIC();
    sys_reboot(SYS_REBOOT_COLD);
    return true;
}

static int net_watchdog_init(void) { return bt_hci_register_vnd_evt_cb(net_watchdog_evt); }

SYS_INIT(net_watchdog_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
