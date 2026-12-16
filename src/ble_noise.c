#include "ble_noise.h"
#include "ble_random.h"

#include <bearssl_block.h>
#include <bearssl_ec.h>
#include <bearssl_kdf.h>
#include <string.h>

static void wipe(void *buffer, size_t size)
{
    volatile uint8_t *p = buffer;
    while (size--) *p++ = 0;
}

void ble_noise_clear(BleNoise *noise)
{
    wipe(noise, sizeof *noise);
}

static bool equal(const uint8_t *a, const uint8_t *b, size_t size)
{
    unsigned diff = 0;
    for (size_t i = 0; i < size; i++) diff |= a[i] ^ b[i];
    return diff == 0;
}

/* Noise uses the handshake hash as associated data, then empty AD for
 * transport. BearSSL computes a tag in both directions. Check it before
 * exposing decrypted bytes to a packet handler. */
static bool cipher(BleCipher *state, const uint8_t *hash, uint8_t *data, size_t length, bool send)
{
    if (state->nonce == UINT64_MAX) return false;
    uint8_t iv[12] = {0}, tag[BLE_TAG];
    for (unsigned i = 0; i < 8; i++) iv[4 + i] = (uint8_t)(state->nonce >> (8 * i));
    br_poly1305_ctmul_run(state->key, iv, data, length, hash, hash ? 32 : 0,
                          tag, br_chacha20_ct_run, send);
    if (send) memcpy(data + length, tag, BLE_TAG);
    else if (!equal(data + length, tag, BLE_TAG)) {
        wipe(data, length);
        return false;
    }
    state->nonce++;
    return true;
}

bool ble_noise_send(BleNoise *noise, uint8_t *data, size_t length)
{
    return cipher(&noise->tx, NULL, data, length, true);
}

bool ble_noise_receive(BleNoise *noise, uint8_t *data, size_t length)
{
    return cipher(&noise->rx, NULL, data, length, false);
}

static void mix_hash(BleNoise *noise, const void *bytes, size_t length)
{
    br_sha256_context sha;
    br_sha256_init(&sha);
    br_sha256_update(&sha, noise->hash, 32);
    if (length) br_sha256_update(&sha, bytes, length);
    br_sha256_out(&sha, noise->hash);
}

static void derive(const uint8_t salt[32], const uint8_t *input, uint8_t first[32], uint8_t second[32])
{
    br_hkdf_context hkdf;
    br_hkdf_init(&hkdf, &br_sha256_vtable, salt, 32);
    if (input) br_hkdf_inject(&hkdf, input, 32);
    br_hkdf_flip(&hkdf);
    br_hkdf_produce(&hkdf, NULL, 0, first, 32);
    br_hkdf_produce(&hkdf, NULL, 0, second, 32);
    wipe(&hkdf, sizeof hkdf);
}

static bool mix_dh(BleNoise *noise, const uint8_t peer[32])
{
    static const uint8_t zero[32] = {0};
    uint8_t shared[32];
    memcpy(shared, peer, 32);
    bool ok = br_ec_c25519_m31.mul(shared, 32, noise->secret, 32, BR_EC_curve25519) &&
              !equal(shared, zero, 32);
    if (ok) {
        derive(noise->chaining_key, shared, noise->chaining_key, noise->handshake.key);
        noise->handshake.nonce = 0;
    }
    wipe(shared, sizeof shared);
    return ok;
}

bool ble_noise_respond(BleNoise *noise, const uint8_t hello[BLE_HELLO], uint8_t reply[BLE_CHALLENGE])
{
    static const char name[] = "Noise_XN_25519_ChaChaPoly_SHA256";
    static const char prologue[] = "OpenFGBL BLE v1";
    _Static_assert(sizeof name - 1 == 32, "Noise protocol name must fill one hash");
    memcpy(noise->hash, name, 32);
    memcpy(noise->chaining_key, name, 32);
    mix_hash(noise, prologue, sizeof prologue - 1);

    /* -> e, empty payload. */
    mix_hash(noise, hello, BLE_HELLO);
    mix_hash(noise, NULL, 0);

    /* <- e, ee, authenticated empty payload. Both BearSSL operations
     * consume the same random scalar in BearSSL's big-endian order. */
    if (!ble_random(noise->secret) ||
        br_ec_c25519_m31.mulgen(reply, noise->secret, 32, BR_EC_curve25519) != 32) return false;
    mix_hash(noise, reply, 32);
    if (!mix_dh(noise, hello) || !cipher(&noise->handshake, noise->hash, reply + 32, 0, true))
        return false;
    mix_hash(noise, reply + 32, BLE_TAG);
    return true;
}

bool ble_noise_finish(BleNoise *noise, const uint8_t proof[BLE_PROOF], uint8_t host[32], bool *remember)
{
    /* -> s, se, one authenticated byte selecting the approval lifetime. Hash the original ciphertext. */
    uint8_t message[BLE_PROOF];
    memcpy(message, proof, sizeof message);
    if (!cipher(&noise->handshake, noise->hash, message, 32, false)) return false;
    mix_hash(noise, proof, 32 + BLE_TAG);
    if (!mix_dh(noise, message) ||
        !cipher(&noise->handshake, noise->hash, message + 32 + BLE_TAG, 1, false) ||
        message[48] > 1) return false;

    /* Split assigns the first key to the initiator's sending direction. */
    memcpy(host, message, 32);
    *remember = message[48] != 0;
    derive(noise->chaining_key, NULL, noise->rx.key, noise->tx.key);
    noise->rx.nonce = noise->tx.nonce = 0;
    wipe(noise->secret, sizeof noise->secret);
    wipe(noise->chaining_key, sizeof noise->chaining_key);
    wipe(&noise->handshake, sizeof noise->handshake);
    return true;
}
