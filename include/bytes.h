#ifndef FENIX_BYTES_H
#define FENIX_BYTES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const uint8_t *data;
    size_t size;
} FenixBytes;

static inline uint16_t fenix_le16(const uint8_t *data)
{
    return (uint16_t)(data[0] | (unsigned)data[1] << 8);
}

static inline uint32_t fenix_le32(const uint8_t *data)
{
    return fenix_le16(data) | (uint32_t)fenix_le16(data + 2) << 16;
}

static inline uint64_t fenix_le64(const uint8_t *data)
{
    return fenix_le32(data) | (uint64_t)fenix_le32(data + 4) << 32;
}

static inline void fenix_write_le(uint8_t *data, uint64_t value, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        data[i] = (uint8_t)value;
        value >>= 8;
    }
}

static inline bool fenix_take(FenixBytes *input, size_t count, FenixBytes *output)
{
    if (count > input->size) {
        return false;
    }
    *output = (FenixBytes){input->data, count};
    if (count) {
        input->data += count;
    }
    input->size -= count;
    return true;
}

bool fenix_utf8_valid(FenixBytes bytes);
uint32_t fenix_utf8_next(FenixBytes *text);
uint64_t fenix_url_key(FenixBytes bytes);

#endif
