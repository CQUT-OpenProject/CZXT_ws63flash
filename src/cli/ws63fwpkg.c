/*
  ws63fwpkg - Hisense WS63 Flash Firmware Manipulation Tool
  Copyright (C) 2024-2025 Gong Zhile

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.
*/

#include "firmware/fwpkg.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct add_file {
	char *path;
	uint32_t addr;
	uint32_t length;
	uint32_t burn_size;
	char name[32];
};

static void usage(FILE *out)
{
	fprintf(out,
		"Usage:\n"
		"  ws63flash build LOADERBOOT [BIN@ADDR...] [--out FWPKG]\n"
		"  ws63flash inject FWPKG [BIN@ADDR...] [--out FWPKG]\n\n"
		"Options:\n"
		"  -o, --out FILE       output file (default: stdout; '-' is stdout)\n"
		"  -h, --help           show this help\n"
		"      --version        show version\n\n"
		"All binary files are read and written in binary mode. New flash images\n"
		"have burn_size rounded up to a 4 KiB erase boundary.\n");
}

static int parse_hex_u32(const char *text, uint32_t *value)
{
	char *end = NULL;
	unsigned long long parsed;
	if (!text || *text == '\0')
		return -1;
	errno = 0;
	parsed = strtoull(text, &end, 16);
	if (errno != 0 || end == text || *end != '\0' || parsed > UINT32_MAX)
		return -1;
	*value = (uint32_t)parsed;
	return 0;
}

static int set_image_name(char name[32], const char *path)
{
	const char *base = ws63_basename(path);
	size_t len;
	if (!base || *base == '\0')
		return -1;
	len = strlen(base);
	if (len > 31u)
		len = 31u;
	memset(name, 0, 32);
	memcpy(name, base, len);
	return 0;
}

static int name_already_used(const struct fwpkg_bin_info *bins, size_t count,
			     const struct add_file *adds, size_t add_count,
			     const char *name)
{
	size_t i;
	for (i = 0; i < count; ++i) {
		if (strcmp(bins[i].name, name) == 0)
			return 1;
	}
	for (i = 0; i < add_count; ++i) {
		if (strcmp(adds[i].name, name) == 0)
			return 1;
	}
	return 0;
}

static int prepare_addition(char *argument, struct add_file *out)
{
	char *sep;
	uint64_t size64 = 0;
	uint64_t aligned;
	int ret;

	sep = strchr(argument, '@');
	if (!sep || sep == argument || sep[1] == '\0') {
		fprintf(stderr,
			"ws63flash: '%s' requires the form BIN@ADDRESS\n",
			argument);
		return -1;
	}
	*sep = '\0';
	if (parse_hex_u32(sep + 1, &out->addr) != 0) {
		fprintf(stderr, "ws63flash: invalid flash address '%s'\n", sep + 1);
		return -1;
	}
	ret = ws63_file_size(argument, &size64);
	if (ret != 0) {
		fprintf(stderr, "ws63flash: cannot stat '%s': %s\n", argument,
			strerror(-ret));
		return -1;
	}
	if (size64 == 0 || size64 > UINT32_MAX) {
		fprintf(stderr,
			"ws63flash: image '%s' must be between 1 byte and 4 GiB\n",
			argument);
		return -1;
	}
	aligned = ws63_align_up_u64(size64, WS63_FLASH_ERASE_ALIGN);
	if (aligned == UINT64_MAX || aligned > UINT32_MAX) {
		fprintf(stderr, "ws63flash: erase range for '%s' overflows\n", argument);
		return -1;
	}
	if (fwpkg_check_flash_range(out->addr, (uint32_t)aligned) != 0) {
		fprintf(stderr, "ws63flash: flash range for '%s' wraps 32-bit space\n",
			argument);
		return -1;
	}
	if (set_image_name(out->name, argument) != 0) {
		fprintf(stderr, "ws63flash: invalid image file name\n");
		return -1;
	}
	out->path = argument;
	out->length = (uint32_t)size64;
	out->burn_size = (uint32_t)aligned;
	return 0;
}

static int write_table(FILE *out, struct fwpkg_header header,
		       const struct fwpkg_bin_info *bins, size_t count)
{
	uint8_t raw[FWPKG_HEADER_SIZE +
		    MAX_PARTITION_CNT * FWPKG_BIN_INFO_SIZE];
	size_t table_len = FWPKG_HEADER_SIZE + count * FWPKG_BIN_INFO_SIZE;
	size_t i;

	if (!out || count == 0 || count > MAX_PARTITION_CNT)
		return -EINVAL;
	header.mgc = FWPKG_MAGIC;
	header.cnt = (uint16_t)count;
	header.crc = 0;
	fwpkg_store_header(&header, raw);
	for (i = 0; i < count; ++i)
		fwpkg_store_bin_info(&bins[i], raw + FWPKG_HEADER_SIZE +
					    i * FWPKG_BIN_INFO_SIZE);
	header.crc = crc16_xmodem(raw + 6, table_len - 6u);
	fwpkg_store_header(&header, raw);
	return ws63_fwrite_all(raw, table_len, out);
}

static int path_equals(const char *a, const char *b)
{
	return ws63_same_file(a, b);
}

struct output_file {
	FILE *stream;
	char *temp_path;
	int is_stdout;
};

static void output_remove_temp(struct output_file *out)
{
	if (out && out->temp_path) {
		remove(out->temp_path);
		free(out->temp_path);
		out->temp_path = NULL;
	}
}

static int open_output(const char *out_path, int is_stdout,
		       struct output_file *out)
{
	char *temp = NULL;
	size_t path_len;
	unsigned int attempt;
	FILE *stream = NULL;

	memset(out, 0, sizeof(*out));
	out->is_stdout = is_stdout;
	if (is_stdout) {
		out->stream = stdout;
		return 0;
	}
	if (!out_path || !*out_path)
		return -EINVAL;
	path_len = strlen(out_path);
	temp = (char *)malloc(path_len + 40u);
	if (!temp)
		return -ENOMEM;
	for (attempt = 0; attempt < 100u; ++attempt) {
		snprintf(temp, path_len + 40u, "%s.tmp-%lu-%u", out_path,
			 (unsigned long)ws63_now_ms(), attempt);
		stream = fopen(temp, "wbx");
		if (stream)
			break;
		if (errno != EEXIST)
			break;
	}
	if (!stream) {
		fprintf(stderr, "ws63flash: cannot create temporary output for '%s': %s\n",
			out_path, strerror(errno));
		free(temp);
		return -EIO;
	}
	out->stream = stream;
	out->temp_path = temp;
	return 0;
}

static int finish_output(struct output_file *out, const char *out_path,
			 const struct fwpkg_header *header,
			 const struct fwpkg_bin_info *bins, size_t count)
{
	FILE *stream = out->stream;

	if (fflush(stream) != 0) {
		fprintf(stderr, "ws63flash: output write failed\n");
		return -EIO;
	}
	if (out->is_stdout)
		return 0;
	if (fclose(stream) != 0) {
		out->stream = NULL;
		fprintf(stderr, "ws63flash: cannot close temporary output for '%s'\n",
			out_path);
		return -EIO;
	}
	out->stream = NULL;

	/* Re-parse the completed file before making it visible at out_path. */
	stream = fopen(out->temp_path, "rb");
	if (!stream)
		return -EIO;
	{
		struct fwpkg_header *parsed = fwpkg_read_header(stream);
		struct fwpkg_bin_info *parsed_bins = parsed ?
			fwpkg_read_bin_infos(stream, parsed) : NULL;
		int valid = parsed && parsed_bins &&
			    parsed->len == header->len && parsed->cnt == count &&
			    parsed->mgc == header->mgc &&
			    memcmp(parsed_bins, bins, count * sizeof(*bins)) == 0;
		free(parsed_bins);
		free(parsed);
		fclose(stream);
		if (!valid)
			return -EIO;
	}
#ifdef _WIN32
	if (!MoveFileExA(out->temp_path, out_path, MOVEFILE_REPLACE_EXISTING)) {
		fprintf(stderr, "ws63flash: cannot publish '%s': Windows error %lu\n",
			out_path, (unsigned long)GetLastError());
		return -EIO;
	}
#else
	if (rename(out->temp_path, out_path) != 0) {
		fprintf(stderr, "ws63flash: cannot publish '%s': %s\n", out_path,
			strerror(errno));
		return -EIO;
	}
#endif
	free(out->temp_path);
	out->temp_path = NULL;
	return 0;
}

static void close_output(struct output_file *out)
{
	if (out->stream && !out->is_stdout)
		fclose(out->stream);
	out->stream = NULL;
	output_remove_temp(out);
}

static int verb_build(char **args, int arg_count, const char *out_path,
		      int out_is_stdout)
{
	struct fwpkg_bin_info *bins = NULL;
	struct add_file *prepared = NULL;
	struct fwpkg_header header;
	struct output_file out = {0};
	uint64_t cursor;
	uint64_t size64 = 0;
	size_t i;
	int result = -1;

	if (arg_count < 1) {
		fprintf(stderr, "ws63flash: build requires LOADERBOOT\n");
		return -1;
	}
	if (arg_count > MAX_PARTITION_CNT) {
		fprintf(stderr, "ws63flash: too many images (maximum %u)\n",
			(unsigned)MAX_PARTITION_CNT);
		return -1;
	}
	bins = (struct fwpkg_bin_info *)calloc((size_t)arg_count, sizeof(*bins));
	prepared = (struct add_file *)calloc((size_t)arg_count,
					     sizeof(*prepared));
	if (!bins || !prepared) {
		fprintf(stderr, "ws63flash: out of memory\n");
		goto cleanup;
	}

	memset(&header, 0, sizeof(header));
	header.mgc = FWPKG_MAGIC;
	header.cnt = (uint16_t)arg_count;
	cursor = FWPKG_HEADER_SIZE +
		 (uint64_t)arg_count * FWPKG_BIN_INFO_SIZE;

	for (i = 0; i < (size_t)arg_count; ++i) {
		char *path = args[i];
		uint32_t addr = 0;
		uint32_t burn_size;
		if (i == 0) {
			int ret = ws63_file_size(path, &size64);
			if (ret != 0) {
				fprintf(stderr, "ws63flash: cannot stat '%s': %s\n",
					path, strerror(-ret));
				goto cleanup;
			}
			if (size64 == 0 || size64 > UINT32_MAX) {
				fprintf(stderr,
					"ws63flash: loader image '%s' has invalid size\n",
					path);
				goto cleanup;
			}
			prepared[i].path = path;
			prepared[i].length = (uint32_t)size64;
			prepared[i].burn_size = (uint32_t)size64;
			if (set_image_name(prepared[i].name, path) != 0) {
				fprintf(stderr, "ws63flash: invalid loader file name\n");
				goto cleanup;
			}
			burn_size = (uint32_t)size64;
		} else {
			if (prepare_addition(path, &prepared[i]) != 0)
				goto cleanup;
			addr = prepared[i].addr;
			burn_size = prepared[i].burn_size;
		}
		if (name_already_used(bins, i, prepared, i,
				      prepared[i].name)) {
			fprintf(stderr, "ws63flash: duplicate image name '%s'\n",
				prepared[i].name);
			goto cleanup;
		}
		if (cursor > UINT32_MAX - prepared[i].length) {
			fprintf(stderr, "ws63flash: package exceeds 4 GiB\n");
			goto cleanup;
		}
		memset(&bins[i], 0, sizeof(bins[i]));
		memcpy(bins[i].name, prepared[i].name, 32);
		bins[i].offset = (uint32_t)cursor;
		bins[i].length = prepared[i].length;
		bins[i].burn_addr = addr;
		bins[i].burn_size = burn_size;
		bins[i].type_2 = i == 0 ? 0u : 1u;
		cursor += prepared[i].length;
	}
	header.len = (uint32_t)cursor;

	if (!out_is_stdout) {
		for (i = 0; i < (size_t)arg_count; ++i) {
			if (path_equals(out_path, prepared[i].path)) {
				fprintf(stderr,
					"ws63flash: output must differ from every input file\n");
				goto cleanup;
			}
		}
	}
	memset(&out, 0, sizeof(out));
	if (open_output(out_path, out_is_stdout, &out) != 0)
		goto cleanup;

	if (write_table(out.stream, header, bins, (size_t)arg_count) != 0) {
		fprintf(stderr, "ws63flash: failed to write fwpkg table\n");
		goto cleanup;
	}
	for (i = 0; i < (size_t)arg_count; ++i) {
		FILE *in = fopen(prepared[i].path, "rb");
		int ret;
		if (!in) {
			fprintf(stderr, "ws63flash: cannot open '%s': %s\n",
				prepared[i].path, strerror(errno));
			goto cleanup;
		}
		ret = ws63_copy_exact(in, out.stream, 0, prepared[i].length);
		fclose(in);
		if (ret != 0) {
			fprintf(stderr,
				"ws63flash: failed to copy complete image '%s'\n",
				prepared[i].path);
			goto cleanup;
		}
	}
	if (finish_output(&out, out_path, &header, bins, (size_t)arg_count) != 0)
		goto cleanup;
	result = 0;

cleanup:
	close_output(&out);
	free(prepared);
	free(bins);
	return result;
}

static int verb_inject(char **args, int arg_count, const char *out_path,
		       int out_is_stdout)
{
	struct fwpkg_bin_info *old_bins = NULL;
	struct fwpkg_bin_info *new_bins = NULL;
	struct add_file *adds = NULL;
	struct fwpkg_header header;
	FILE *input = NULL;
	struct output_file out = {0};
	uint64_t old_size64;
	uint64_t old_payload_start;
	uint64_t shift64;
	uint64_t cursor;
	size_t add_count;
	size_t new_count;
	size_t i;
	int result = -1;

	if (arg_count < 2) {
		fprintf(stderr,
			"ws63flash: inject requires FWPKG and at least one BIN@ADDR\n");
		return -1;
	}
	add_count = (size_t)arg_count - 1u;
	input = fopen(args[0], "rb");
	if (!input) {
		fprintf(stderr, "ws63flash: cannot open fwpkg '%s': %s\n",
			args[0], strerror(errno));
		return -1;
	}
	{
		struct fwpkg_header *parsed = fwpkg_read_header(input);
		if (!parsed) {
			fclose(input);
			return -1;
		}
		header = *parsed;
		free(parsed);
		old_bins = fwpkg_read_bin_infos(input, &header);
		if (!old_bins) {
			fclose(input);
			return -1;
		}
	}
	new_count = (size_t)header.cnt + add_count;
	if (new_count > MAX_PARTITION_CNT) {
		fprintf(stderr, "ws63flash: resulting image count exceeds %u\n",
			(unsigned)MAX_PARTITION_CNT);
		goto cleanup;
	}
	if (ws63_fseek64(input, 0, SEEK_END) != 0)
		goto cleanup;
	old_size64 = (uint64_t)ws63_ftell64(input);
	if ((int64_t)old_size64 < 0 || old_size64 > UINT32_MAX) {
		fprintf(stderr, "ws63flash: invalid input file size\n");
		goto cleanup;
	}

	adds = (struct add_file *)calloc(add_count, sizeof(*adds));
	new_bins = (struct fwpkg_bin_info *)calloc(new_count, sizeof(*new_bins));
	if (!adds || !new_bins) {
		fprintf(stderr, "ws63flash: out of memory\n");
		goto cleanup;
	}
	for (i = 0; i < add_count; ++i) {
		if (prepare_addition(args[i + 1], &adds[i]) != 0)
			goto cleanup;
		if (name_already_used(old_bins, header.cnt, adds, i, adds[i].name)) {
			fprintf(stderr, "ws63flash: duplicate image name '%s'\n",
				adds[i].name);
			goto cleanup;
		}
	}

	old_payload_start = FWPKG_HEADER_SIZE +
			    (uint64_t)header.cnt * FWPKG_BIN_INFO_SIZE;
	shift64 = (uint64_t)add_count * FWPKG_BIN_INFO_SIZE;
	cursor = old_size64 + shift64;
	for (i = 0; i < (size_t)header.cnt; ++i) {
		if ((uint64_t)old_bins[i].offset + shift64 > UINT32_MAX ||
		    cursor > UINT32_MAX) {
			fprintf(stderr, "ws63flash: injected package exceeds 4 GiB\n");
			goto cleanup;
		}
		new_bins[i] = old_bins[i];
		new_bins[i].offset = (uint32_t)((uint64_t)old_bins[i].offset + shift64);
	}
	for (i = 0; i < add_count; ++i) {
		size_t index = (size_t)header.cnt + i;
		if (cursor > UINT32_MAX - adds[i].length) {
			fprintf(stderr, "ws63flash: injected package exceeds 4 GiB\n");
			goto cleanup;
		}
		memset(&new_bins[index], 0, sizeof(new_bins[index]));
		memcpy(new_bins[index].name, adds[i].name, 32);
		new_bins[index].offset = (uint32_t)cursor;
		new_bins[index].length = adds[i].length;
		new_bins[index].burn_addr = adds[i].addr;
		new_bins[index].burn_size = adds[i].burn_size;
		new_bins[index].type_2 = 1;
		cursor += adds[i].length;
	}
	if (cursor > UINT32_MAX) {
		fprintf(stderr, "ws63flash: injected package exceeds 4 GiB\n");
		goto cleanup;
	}
	header.cnt = (uint16_t)new_count;
	header.len = (uint32_t)cursor;

	if (!out_is_stdout) {
		if (path_equals(out_path, args[0])) {
			fprintf(stderr,
				"ws63flash: refusing to overwrite the input fwpkg in place\n");
			goto cleanup;
		}
		for (i = 0; i < add_count; ++i) {
			if (path_equals(out_path, adds[i].path)) {
				fprintf(stderr,
					"ws63flash: output must differ from every input file\n");
				goto cleanup;
			}
		}
	}
	memset(&out, 0, sizeof(out));
	if (open_output(out_path, out_is_stdout, &out) != 0)
		goto cleanup;

	if (write_table(out.stream, header, new_bins, new_count) != 0) {
		fprintf(stderr, "ws63flash: failed to write new fwpkg table\n");
		goto cleanup;
	}
	if (ws63_copy_exact(input, out.stream, old_payload_start,
			    old_size64 - old_payload_start) != 0) {
		fprintf(stderr, "ws63flash: failed to copy original payload area\n");
		goto cleanup;
	}
	for (i = 0; i < add_count; ++i) {
		FILE *in = fopen(adds[i].path, "rb");
		int ret;
		if (!in) {
			fprintf(stderr, "ws63flash: cannot open '%s': %s\n",
				adds[i].path, strerror(errno));
			goto cleanup;
		}
		ret = ws63_copy_exact(in, out.stream, 0, adds[i].length);
		fclose(in);
		if (ret != 0) {
			fprintf(stderr,
				"ws63flash: failed to copy complete image '%s'\n",
				adds[i].path);
			goto cleanup;
		}
	}
	if (finish_output(&out, out_path, &header, new_bins, new_count) != 0)
		goto cleanup;
	result = 0;

cleanup:
	close_output(&out);
	if (input)
		fclose(input);
	free(adds);
	free(new_bins);
	free(old_bins);
	return result;
}

int fwpkg_main(int argc, char **argv)
{
	const char verb = argv[0][0];
	const char *out_path = NULL;
	char **positionals;
	int pos_count = 0;
	int i;

	ws63_binary_stdio();
	positionals = (char **)calloc((size_t)argc, sizeof(*positionals));
	if (!positionals) {
		fprintf(stderr, "ws63flash: out of memory\n");
		return 1;
	}

	for (i = 1; i < argc; ++i) {
		char *arg = argv[i];
		if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0 ||
		    strcmp(arg, "-?") == 0) {
			usage(stdout);
			free(positionals);
			return 0;
		}
		if (strcmp(arg, "--version") == 0) {
			printf("ws63flash %s\n", WS63_VERSION);
			free(positionals);
			return 0;
		}
		if (strcmp(arg, "--out") == 0 || strcmp(arg, "-o") == 0) {
			if (i + 1 >= argc) {
				fprintf(stderr, "ws63flash: %s requires a file name\n", arg);
				free(positionals);
				return 1;
			}
			out_path = argv[++i];
			continue;
		}
		if (strncmp(arg, "--out=", 6) == 0) {
			out_path = arg + 6;
			if (!*out_path) {
				fprintf(stderr, "ws63flash: empty output file name\n");
				free(positionals);
				return 1;
			}
			continue;
		}
		if (strcmp(arg, "--") == 0) {
			while (++i < argc)
				positionals[pos_count++] = argv[i];
			break;
		}
		if (arg[0] == '-' && arg[1] != '\0') {
			fprintf(stderr, "ws63flash: unknown option '%s'\n", arg);
			usage(stderr);
			free(positionals);
			return 1;
		}
		positionals[pos_count++] = arg;
	}

	{
		int out_is_stdout = !out_path || strcmp(out_path, "-") == 0;
		const char *effective_out = out_is_stdout ? "-" : out_path;
		int ret;
		if (out_is_stdout)
			ws63_binary_stdio();
		if (verb == 'b')
			ret = verb_build(positionals, pos_count, effective_out,
					 out_is_stdout);
		else
			ret = verb_inject(positionals, pos_count, effective_out,
					  out_is_stdout);
		free(positionals);
		return ret == 0 ? 0 : 1;
	}
}
