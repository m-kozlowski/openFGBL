#ifndef OPENFGBL_PUBLIC_KEYS_H
#define OPENFGBL_PUBLIC_KEYS_H

#include <stdint.h>

enum {
    OPENFGBL_REQUIRE_OTA0006_SIGNATURE = 1u << 0,
    OPENFGBL_REQUIRE_APCX_SIGNATURES = 1u << 1,
    OPENFGBL_DISALLOW_OTA0005_FGBL = 1u << 2,
    OPENFGBL_DISALLOW_OTA0006_FGBL = 1u << 3,
};

typedef struct {
    uint8_t modulus[512];
    uint8_t exponent[3];
    uint8_t sha256[32];
} OpenFgblPublicKey;

typedef struct {
    uint8_t count;
    OpenFgblPublicKey keys[2];
    uint8_t policy;
} OpenFgblPublicKeys;

_Static_assert(sizeof(OpenFgblPublicKey) == 547, "RSA public key layout");
_Static_assert(sizeof(OpenFgblPublicKeys) == 1096, "public key table layout");

extern const OpenFgblPublicKeys openfgbl_public_keys;

#endif
