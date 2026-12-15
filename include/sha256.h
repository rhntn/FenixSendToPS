#ifndef FENIX_SHA256_H
#define FENIX_SHA256_H

#include "bytes.h"

typedef struct {
    uint32_t state[8];
    uint8_t partial[64];
    size_t used;
    uint64_t length;
} FenixSha256;

void fenix_sha256_init(FenixSha256 *hash);
void fenix_sha256_update(FenixSha256 *hash, FenixBytes bytes);
void fenix_sha256_finish(FenixSha256 *hash, uint8_t result[static 32]);

#endif
