#ifndef OPENFGBL_REGION_H
#define OPENFGBL_REGION_H

#include <stdbool.h>
#include <stdint.h>
#include <bearssl_hash.h>

typedef struct {
    br_sha256_context hash;
    uint16_t crc;
    bool require_signature;
    bool bad_signature;
} OpenFgblRegionCheck;

void openfgbl_region_begin(OpenFgblRegionCheck *region, uint32_t base);
/* The last chunk must contain the eight-byte header, 512-byte signature and two-byte CRC. */
void openfgbl_region_update(OpenFgblRegionCheck *region, const uint8_t *data, uint32_t size, bool last);

#endif
