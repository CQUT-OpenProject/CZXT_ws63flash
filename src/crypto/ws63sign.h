/*
  ws63sign - Hisense WS63 Machine Code Signing Tool
  Copyright (C) 2025  Gong Zhile

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.
*/

#ifndef WS63SIGN_H
#define WS63SIGN_H

#include "platform/compat.h"
#include "crypto/sha256_min.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define ROOTPUBK_KEY_AREA_IID 0x4b0f2d1eu
#define ROOTPUBK_STRUCT_VERSION 0x00010000u
#define ROOTPUBK_KEY_BRAINPOOL256 0x2a13c812u

#define CODEINFO_KEY_AREA_IID 0x4b0f2d2du
#define FLASH_NO_ENCRY_FLAG 0x3c7896e1u

#define WS63SIGN_HEADER_SIZE 0x300u
#define WS63SIGN_ROOT_OFFSET 0x000u
#define WS63SIGN_CODEINFO_OFFSET 0x100u

struct ws63sign_ctx {
	uint8_t buf[WS63SIGN_HEADER_SIZE];
	uint64_t len;
	struct ws63_sha256_ctx sha256_ctx;
};

static inline void ws63sign_put32(struct ws63sign_ctx *ctx, size_t offset,
				  uint32_t value)
{
	ws63_store_le32(ctx->buf + offset, value);
}

static inline void ws63sign_init(struct ws63sign_ctx *ctx)
{
	uint8_t *root;
	uint8_t *codei;

	memset(ctx, 0, sizeof(*ctx));
	ws63_sha256_init(&ctx->sha256_ctx);
	root = ctx->buf + WS63SIGN_ROOT_OFFSET;
	codei = ctx->buf + WS63SIGN_CODEINFO_OFFSET;

	ws63_store_le32(root + 0, ROOTPUBK_KEY_AREA_IID);
	ws63_store_le32(root + 4, ROOTPUBK_STRUCT_VERSION);
	ws63_store_le32(root + 8, 0x100u);
	ws63_store_le32(root + 12, 0x40u);
	ws63_store_le32(root + 16, 0x1u);
	ws63_store_le32(root + 20, 0x1u);
	ws63_store_le32(root + 24, ROOTPUBK_KEY_BRAINPOOL256);
	ws63_store_le32(root + 28, ROOTPUBK_KEY_BRAINPOOL256);
	ws63_store_le32(root + 32, 0x40u);

	ws63_store_le32(codei + 0, CODEINFO_KEY_AREA_IID);
	ws63_store_le32(codei + 4, ROOTPUBK_STRUCT_VERSION);
	ws63_store_le32(codei + 8, 0x200u);
	ws63_store_le32(codei + 12, 0x40u);
	/* code_len is at +36, hash at +40, code_enc_flag at +72. */
	ws63_store_le32(codei + 36, 0);
	ws63_store_le32(codei + 72, FLASH_NO_ENCRY_FLAG);
}

static inline int ws63sign_feed(struct ws63sign_ctx *ctx, const void *data,
				size_t len)
{
	if (!ctx || (len != 0 && !data) ||
	    ctx->len > (uint64_t)UINT32_MAX - 15u ||
	    (uint64_t)len > (uint64_t)UINT32_MAX - 15u - ctx->len)
		return -EOVERFLOW;
	ws63_sha256_update(data, len, &ctx->sha256_ctx);
	ctx->len += len;
	return 0;
}

static inline int ws63sign_finalize(struct ws63sign_ctx *ctx,
				    size_t *padding_out)
{
	static const uint8_t zeros[16] = { 0 };
	uint64_t aligned_len;
	size_t padding;
	uint8_t *codei;

	if (!ctx || !padding_out)
		return -EINVAL;
	if (ctx->len > UINT32_MAX - 15u)
		return -EOVERFLOW;
	aligned_len = ws63_align_up_u64(ctx->len, 16u);
	if (aligned_len == UINT64_MAX || aligned_len > UINT32_MAX)
		return -EOVERFLOW;
	padding = (size_t)(aligned_len - ctx->len);
	if (padding != 0)
		ws63_sha256_update(zeros, padding, &ctx->sha256_ctx);
	codei = ctx->buf + WS63SIGN_CODEINFO_OFFSET;
	ws63_sha256_final(&ctx->sha256_ctx, codei + 40);
	ws63_store_le32(codei + 36, (uint32_t)aligned_len);
	ctx->len = aligned_len;
	*padding_out = padding;
	return 0;
}

#endif /* WS63SIGN_H */
