#ifndef OPENFGBL_BLE_NCP_H
#define OPENFGBL_BLE_NCP_H

#include <stdbool.h>
#include <stdint.h>

/* The radio can deliver writes between a command and its response.
 * The receiver only queues bytes. It must not issue another command. */
typedef bool (*BleReceive)(const uint8_t *data, uint8_t length);

bool ble_ncp_start(BleReceive receive);
void ble_ncp_stop(void);
bool ble_ncp_poll(void);
bool ble_ncp_connected(void);
bool ble_ncp_subscribed(void);
bool ble_ncp_notify(const uint8_t *data, uint16_t length);

#endif
