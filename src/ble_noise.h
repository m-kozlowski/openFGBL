#ifndef OPENFGBL_BLE_NOISE_H
#define OPENFGBL_BLE_NOISE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { BLE_TAG = 16, BLE_HELLO = 32, BLE_CHALLENGE = 48, BLE_PROOF = 65 };

typedef struct {
    uint8_t key[32];
    uint64_t nonce;
} BleCipher;

typedef struct {
    uint8_t secret[32], chaining_key[32], hash[32];
    BleCipher handshake, rx, tx;
} BleNoise;

/* Noise XN responder. Only a successful finish authenticates the host key.
 * A failed operation terminates the connection. Clear the state on close. */
bool ble_noise_respond(BleNoise *noise, const uint8_t hello[BLE_HELLO], uint8_t reply[BLE_CHALLENGE]);
bool ble_noise_finish(BleNoise *noise, const uint8_t proof[BLE_PROOF], uint8_t host[32], bool *remember);
void ble_noise_clear(BleNoise *noise);

/* The data buffer contains length bytes followed by a BLE_TAG-byte tag. */
bool ble_noise_send(BleNoise *noise, uint8_t *data, size_t length);
bool ble_noise_receive(BleNoise *noise, uint8_t *data, size_t length);

#endif
