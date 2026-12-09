---
title: Bluetooth Configuration
sidebar_label: Bluetooth
---

See the [bluetooth feature page](../features/bluetooth.md) for more details on the general Bluetooth functionality in ZMK.

See [Configuration Overview](index.md) for instructions on how to change these settings.

## Kconfig

| Option                                 | Type | Description                                                                                                                                                                                                        | Default |
| -------------------------------------- | ---- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | ------- |
| `CONFIG_ZMK_BLE_EXPERIMENTAL_CONN`     | bool | Enables a combination of settings that are planned to be default in future versions of ZMK to improve connection stability. Currently this only disables 2M PHY support.                                           | n       |
| `CONFIG_ZMK_BLE_EXPERIMENTAL_SEC`      | bool | Enables a combination of settings that are planned to be officially supported in the future. This includes enabling BT Secure Connection passkey entry, and allows overwrite of keys from previously paired hosts. | n       |
| `CONFIG_ZMK_BLE_EXPERIMENTAL_FEATURES` | bool | Aggregate config that enables both `CONFIG_ZMK_BLE_EXPERIMENTAL_CONN` and `CONFIG_ZMK_BLE_EXPERIMENTAL_SEC`.                                                                                                       | n       |
| `CONFIG_ZMK_BLE_PASSKEY_ENTRY`         | bool | Enable passkey entry during pairing for enhanced security. (Note: After enabling this, you will need to re-pair all previously paired hosts.)                                                                      | n       |
| `CONFIG_ZMK_BLE_ADV_FAST_TIMEOUT`      | int  | Seconds to send Bluetooth advertisements at a fast rate. Set to `0` to disable slow advertising. | 30      |
| `CONFIG_ZMK_BLE_ADV_SLOW_INT_MIN`      | int  | Slow advertising minimum interval, in 0.625 ms units.                                                                                                                                                              | 512    |
| `CONFIG_ZMK_BLE_ADV_SLOW_INT_MAX`      | int  | Slow advertising maximum interval, in 0.625 ms units.                                                                                                                                                              | 1024    |
| `CONFIG_ZMK_BLE_NRF53_NET_WATCHDOG`    | bool | Reboot nRF5340 when CPUNET reports a crash. The CPUNET firmware needs CONFIG_BT_HCI_VS_FATAL_ERROR enabled.   | y       |
| `CONFIG_BT_GATT_ENFORCE_SUBSCRIPTION`  | bool | Low level setting for GATT subscriptions. Set to `n` to work around an annoying Windows bug with battery notifications.                                                                                            | y       |
| `CONFIG_BT_DEVICE_APPEARANCE`          | int  | Bluetooth device [appearance value](https://bluetooth.com/specifications/assigned-numbers) (should be converted from hexadecimal to decimal).                                                                      | 961     |
