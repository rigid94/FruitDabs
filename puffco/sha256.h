/* SHA-256 (FIPS 180-4). */
#ifndef PEAK_SHA256_H
#define PEAK_SHA256_H

#include <stddef.h>
#include <stdint.h>

typedef struct peak_sha256_ctx {
    uint32_t state[8];
    uint64_t total; /* bytes taken so far */
    uint8_t block[64];
    size_t fill;    /* bytes waiting in block */
} peak_sha256_ctx;

void peak_sha256_init(peak_sha256_ctx *c);
void peak_sha256_update(peak_sha256_ctx *c, const void *data, size_t len);
void peak_sha256_final(peak_sha256_ctx *c, uint8_t digest[32]);

/* All at once. */
void peak_sha256(const void *data, size_t len, uint8_t digest[32]);

#endif
