#include "firmware/fwpkg.h"

#include <stdio.h>
#include <stdlib.h>

struct fwpkg_header *fwpkg_read_header(FILE *f)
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

struct fwpkg_bin_info *fwpkg_read_bin_infos(FILE *f,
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
