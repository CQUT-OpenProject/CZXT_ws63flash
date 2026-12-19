#ifndef WS63_FWPKG_H
#define WS63_FWPKG_H

#include "platform/compat.h"
#include "protocol/crc16.h"
#include "firmware/flash_layout.h"

#include <errno.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#define FWPKG_HEADER_SIZE 12u
#define FWPKG_BIN_INFO_SIZE 52u
#define FWPKG_MAGIC 0xefbeaddfu

struct fwpkg_header {
	uint32_t mgc;
	uint16_t crc;
	uint16_t cnt;
	uint32_t len;
};

struct fwpkg_bin_info {
	char name[32];
	uint32_t offset;
	uint32_t length;
	uint32_t burn_addr;
	uint32_t burn_size;
	uint32_t type_2;
};

static inline void fwpkg_parse_header(const uint8_t raw[FWPKG_HEADER_SIZE],
				      struct fwpkg_header *header)
{
	header->mgc = ws63_load_le32(raw);
	header->crc = ws63_load_le16(raw + 4);
	header->cnt = ws63_load_le16(raw + 6);
	header->len = ws63_load_le32(raw + 8);
}

static inline void fwpkg_store_header(const struct fwpkg_header *header,
				      uint8_t raw[FWPKG_HEADER_SIZE])
{
	ws63_store_le32(raw, header->mgc);
	ws63_store_le16(raw + 4, header->crc);
	ws63_store_le16(raw + 6, header->cnt);
	ws63_store_le32(raw + 8, header->len);
}

static inline void fwpkg_parse_bin_info(const uint8_t raw[FWPKG_BIN_INFO_SIZE],
					struct fwpkg_bin_info *bin)
{
	memset(bin, 0, sizeof(*bin));
	memcpy(bin->name, raw, 31);
	bin->name[31] = '\0';
	bin->offset = ws63_load_le32(raw + 32);
	bin->length = ws63_load_le32(raw + 36);
	bin->burn_addr = ws63_load_le32(raw + 40);
	bin->burn_size = ws63_load_le32(raw + 44);
	bin->type_2 = ws63_load_le32(raw + 48);
}

static inline void fwpkg_store_bin_info(const struct fwpkg_bin_info *bin,
					uint8_t raw[FWPKG_BIN_INFO_SIZE])
{
	memset(raw, 0, FWPKG_BIN_INFO_SIZE);
	memcpy(raw, bin->name, 31);
	ws63_store_le32(raw + 32, bin->offset);
	ws63_store_le32(raw + 36, bin->length);
	ws63_store_le32(raw + 40, bin->burn_addr);
	ws63_store_le32(raw + 44, bin->burn_size);
	ws63_store_le32(raw + 48, bin->type_2);
}

struct fwpkg_header *fwpkg_read_header(FILE *f);
struct fwpkg_bin_info *fwpkg_read_bin_infos(FILE *f,
					       struct fwpkg_header *header);

static inline int fwpkg_check_flash_range(uint32_t addr, uint32_t erase_size)
{
	if (erase_size == 0 || erase_size == UINT32_MAX)
		return 0;
	if ((uint64_t)addr + erase_size > (uint64_t)UINT32_MAX + 1u)
		return -EOVERFLOW;
	return 0;
}

/* Preserve the two known erase modes. Do not interpret undocumented
 * high values as ordinary lengths or pass them through to the device. */
static inline int fwpkg_erase_size_for_bin(const struct fwpkg_bin_info *bin,
					   uint32_t *erase_size_out)
{
	uint32_t erase_size;
	uint64_t aligned;

	if (!bin || !erase_size_out || bin->type_2 != 1 || bin->length == 0)
		return -EINVAL;
	if ((uint64_t)bin->burn_addr + bin->length > (uint64_t)UINT32_MAX + 1u)
		return -EOVERFLOW;
	erase_size = bin->burn_size;
	if (erase_size == 0) {
		*erase_size_out = 0;
		return 0;
	}
	if (erase_size == UINT32_MAX) {
		*erase_size_out = UINT32_MAX;
		return 0;
	}
	if (erase_size > 0xf0fffffeu)
		return -ENOTSUP;
	if (erase_size < bin->length)
		return -EINVAL;
	aligned = ws63_align_up_u64(erase_size, WS63_FLASH_ERASE_ALIGN);
	if (aligned > UINT32_MAX)
		return -EOVERFLOW;
	if (fwpkg_check_flash_range(bin->burn_addr, (uint32_t)aligned) != 0)
		return -EOVERFLOW;
	*erase_size_out = (uint32_t)aligned;
	return 0;
}

/* Used by raw --write images, which carry no burn_size metadata. */
static inline int fwpkg_erase_size_for_length(uint32_t length,
					      uint32_t *erase_size_out)
{
	uint64_t aligned;
	if (!erase_size_out || length == 0)
		return -EINVAL;
	aligned = ws63_align_up_u64(length, WS63_FLASH_ERASE_ALIGN);
	if (aligned > UINT32_MAX)
		return -EOVERFLOW;
	*erase_size_out = (uint32_t)aligned;
	return 0;
}

#endif /* WS63_FWPKG_H */
