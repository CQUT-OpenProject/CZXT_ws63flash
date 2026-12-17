#ifndef WS63_SHA256_MIN_H
#define WS63_SHA256_MIN_H

#include <stddef.h>
#include <stdint.h>

struct ws63_sha256_ctx {
	uint32_t state[8];
	uint64_t bitlen;
	uint8_t buffer[64];
	size_t buflen;
};

void ws63_sha256_init(struct ws63_sha256_ctx *ctx);
void ws63_sha256_update(const void *data, size_t len, struct ws63_sha256_ctx *ctx);
void ws63_sha256_final(struct ws63_sha256_ctx *ctx, void *digest32);

#endif /* WS63_SHA256_MIN_H */

