#include "signature.h"
#include "openfgbl/public_keys.h"

#include <bearssl_rsa.h>

bool openfgbl_verify_signature(const uint8_t digest[32], const uint8_t signature[512])
{
    for (unsigned i = 0; i < openfgbl_public_keys.count; i++) {
        const OpenFgblPublicKey *key = &openfgbl_public_keys.keys[i];
        /* BearSSL shares its key type with decoders. Verification only reads it. */
        br_rsa_public_key pk = {
            .n = (unsigned char *)key->modulus, .nlen = sizeof(key->modulus),
            .e = (unsigned char *)key->exponent, .elen = sizeof(key->exponent),
        };
        if (br_rsa_i31_pss_vrfy(signature, 512, &br_sha256_vtable, &br_sha256_vtable, digest, 32, &pk))
            return true;
    }
    return false;
}
