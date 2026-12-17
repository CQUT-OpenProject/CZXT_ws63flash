#ifndef WS63_FWPKG_H
#define WS63_FWPKG_H

#include "compat.h"
#include "ymodem.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_PARTITION_CNT 255
#define FWPKG_HEADER_SIZE 12u
#define FWPKG_BIN_INFO_SIZE 52u
#define FWPKG_MAGIC 0xefbeaddfu
#define WS63_FLASH_ERASE_ALIGN 0x1000u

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

static inline struct fwpkg_header *fwpkg_read_header(FILE *f)
{
	uint8_t raw[FWPKG_HEADER_SIZE];
	uint8_t *all = NULL;
	size_t all_len;
	uint16_t calc;
	struct fwpkg_header *header;

	if (!f || ws63_fseek64(f, 0, SEEK_SET) != 0) {
		errno = EIO;
		return NULL;
	}
	if (fread(raw, 1, sizeof(raw), f) != sizeof(raw)) {
		fprintf(stderr, "Bad fwpkg: truncated header\n");
		return NULL;
	}

	header = (struct fwpkg_header *)calloc(1, sizeof(*header));
	if (!header)
		return NULL;
	fwpkg_parse_header(raw, header);

	if (header->mgc != FWPKG_MAGIC) {
		fprintf(stderr, "Bad fwpkg file, invalid magic number\n");
		free(header);
		return NULL;
	}
	if (header->cnt == 0 || header->cnt > MAX_PARTITION_CNT) {
		fprintf(stderr, "Bad fwpkg file, invalid image count %u\n",
			(unsigned)header->cnt);
		free(header);
		return NULL;
	}

	all_len = FWPKG_HEADER_SIZE + (size_t)header->cnt * FWPKG_BIN_INFO_SIZE;
	all = (uint8_t *)malloc(all_len);
	if (!all) {
		free(header);
		return NULL;
	}
	if (ws63_fseek64(f, 0, SEEK_SET) != 0 ||
	    fread(all, 1, all_len, f) != all_len) {
		fprintf(stderr, "Bad fwpkg file, truncated image table\n");
		free(all);
		free(header);
		return NULL;
	}
	calc = crc16_xmodem(all + 6, all_len - 6u);
	if (calc != header->crc) {
		fprintf(stderr,
			"Bad fwpkg file, header CRC mismatch (got 0x%04x, expected 0x%04x)\n",
			(unsigned)calc, (unsigned)header->crc);
		free(all);
		free(header);
		return NULL;
	}
	free(all);
	return header;
}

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

static inline struct fwpkg_bin_info *fwpkg_read_bin_infos(FILE *f,
						   struct fwpkg_header *header)
{
	struct fwpkg_bin_info *bins;
	uint8_t raw[FWPKG_BIN_INFO_SIZE];
	int64_t file_size;
	uint32_t table_end;
	uint16_t i;

	if (!f || !header)
		return NULL;
	if (ws63_fseek64(f, 0, SEEK_END) != 0)
		return NULL;
	file_size = ws63_ftell64(f);
	table_end = (uint32_t)(FWPKG_HEADER_SIZE +
			       (size_t)header->cnt * FWPKG_BIN_INFO_SIZE);
	if (file_size < (int64_t)table_end) {
		fprintf(stderr, "Bad fwpkg file, header exceeds file size\n");
		return NULL;
	}
	if ((uint64_t)file_size > UINT32_MAX) {
		fprintf(stderr, "Bad fwpkg file, file is larger than 4 GiB\n");
		return NULL;
	}
	if (header->len != (uint32_t)file_size) {
		fprintf(stderr,
			"Bad fwpkg file, header length 0x%08x does not match file size 0x%08llx\n",
			(unsigned)header->len, (unsigned long long)file_size);
		return NULL;
	}
	if (ws63_fseek64(f, FWPKG_HEADER_SIZE, SEEK_SET) != 0)
		return NULL;

	bins = (struct fwpkg_bin_info *)calloc(header->cnt, sizeof(*bins));
	if (!bins)
		return NULL;

	for (i = 0; i < header->cnt; ++i) {
		struct fwpkg_bin_info *bin = &bins[i];
		uint64_t end;
		if (fread(raw, 1, sizeof(raw), f) != sizeof(raw)) {
			fprintf(stderr, "Bad fwpkg file, truncated image entry %u\n",
				(unsigned)i);
			goto fail;
		}
		fwpkg_parse_bin_info(raw, bin);
		if (bin->name[0] == '\0') {
			fprintf(stderr, "Bad fwpkg entry %u: empty image name\n",
				(unsigned)i);
			goto fail;
		}
		if (bin->offset < table_end) {
			fprintf(stderr,
				"Bad fwpkg entry '%s': payload overlaps header table\n",
				bin->name);
			goto fail;
		}
		end = (uint64_t)bin->offset + bin->length;
		if (end > (uint64_t)file_size) {
			fprintf(stderr,
				"Bad fwpkg entry '%s': payload exceeds file size\n",
				bin->name);
			goto fail;
		}
		for (int j = 0; j < i; j++) {
			if (strcmp(bins[j].name, bin->name) == 0) {
				fprintf(stderr, "Duplicate image name: %s\n", bin->name);
				goto fail;
			}
		}
		/* Validate the entire table before any image can be written. */
		if (bin->type_2 == 1) {
			uint32_t erase_size;
			int ret = fwpkg_erase_size_for_bin(bin, &erase_size);
			if (ret < 0) {
				fprintf(stderr, "Bad fwpkg entry '%s': invalid flash range "
					"or burn_size 0x%08x: %s\n", bin->name,
					(unsigned)bin->burn_size, strerror(-ret));
				goto fail;
			}
		}
	}
	return bins;

fail:
	free(bins);
	return NULL;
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
