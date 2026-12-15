#include "bytes.h"

bool fenix_utf8_valid(FenixBytes bytes)
{
    size_t offset = 0;
    while (offset < bytes.size) {
        unsigned first = bytes.data[offset++];
        if (first < 0x80) {
            continue;
        }
        if (first < 0xc2 || first > 0xf4) {
            return false;
        }
        size_t remaining = first < 0xe0 ? 1u : first < 0xf0 ? 2u : 3u;
        if (remaining > bytes.size - offset) {
            return false;
        }
        unsigned next = bytes.data[offset];
        if ((first == 0xe0 && next < 0xa0) || (first == 0xed && next > 0x9f) ||
            (first == 0xf0 && next < 0x90) || (first == 0xf4 && next > 0x8f)) {
            return false;
        }
        while (remaining--) {
            if ((bytes.data[offset++] & 0xc0) != 0x80) {
                return false;
            }
        }
    }
    return true;
}

uint32_t fenix_utf8_next(FenixBytes *text)
{
    if (!text->size) { return 0; }
    unsigned start = *text->data++;
    --text->size;
    if (start < 0x80) { return start; }
    size_t remaining = start < 0xe0 ? 1u : start < 0xf0 ? 2u : 3u;
    if (start < 0xc2 || start > 0xf4 || text->size < remaining ||
        !fenix_utf8_valid((FenixBytes){text->data - 1, remaining + 1})) { return '?'; }
    uint32_t result = start & (0x7fu >> (remaining + 1));
    while (remaining--) {
        result = (result << 6) | (*text->data++ & 0x3f);
        --text->size;
    }
    return result;
}

uint64_t fenix_url_key(FenixBytes bytes)
{
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    for (size_t i = 0; i < bytes.size; ++i) {
        hash = (hash ^ bytes.data[i]) * UINT64_C(0x100000001b3);
    }
    return hash;
}
