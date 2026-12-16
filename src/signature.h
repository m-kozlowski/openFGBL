#ifndef OPENFGBL_SIGNATURE_H
#define OPENFGBL_SIGNATURE_H

#include <stdbool.h>
#include <stdint.h>

bool openfgbl_verify_signature(const uint8_t digest[32], const uint8_t signature[512]);

#endif
