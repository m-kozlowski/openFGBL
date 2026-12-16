#ifndef OPENFGBL_BLE_RANDOM_H
#define OPENFGBL_BLE_RANDOM_H

#include <stdbool.h>
#include <stdint.h>

/* Fill one ephemeral secret from the hardware RNG. On failure, clear
 * the output and abort the handshake. */
bool ble_random(uint8_t out[32]);

#endif
