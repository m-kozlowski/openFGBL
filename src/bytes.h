#ifndef OPENFGBL_BYTES_H
#define OPENFGBL_BYTES_H

#include <stdbool.h>
#include <stdint.h>

static inline uint16_t get_u16(const uint8_t *data)
{
    return (uint16_t)data[0] | (uint16_t)((uint16_t)data[1] << 8);
}

static inline uint32_t get_u32(const uint8_t *data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
           ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
}

static inline bool bytes_equal(const uint8_t *data, const void *expected, unsigned size)
{
    const uint8_t *other = expected;
    for (unsigned i = 0; i < size; i++) {
        if (data[i] != other[i]) return false;
    }
    return true;
}

#endif
