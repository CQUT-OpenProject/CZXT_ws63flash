/*
  ws63flash - Hisense WS63 Flash Tool
  Copyright (C) 2024-2025 Gong Zhile

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.
*/

#include "baud.h"
#include "fwpkg.h"
#include "ws63_io.h"
#include "serial.h"
#include "ws63defs.h"
#include "ws63sign.h"
#include "ymodem.h"

#include "blob/ws63_loaderboot_signed.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RESET_SCAN_TIMEOUT_MS 15000u
#define HANDSHAKE_ACK_TIMEOUT_MS 500u
#define LOADER_DONE_ACK_TIMEOUT_MS 30000u
#define RESET_ACK_TIMEOUT_MS 5000u
#define PROGRAM_FLASH_ADDR 0x230000u
#define MAX_FLASH_ARGS (MAX_PARTITION_CNT + 3)

struct cli_args {
	char verb;
	int verbose;
	int baud;
	int late_baud;
	char *pos[MAX_FLASH_ARGS];
	int pos_count;
};

struct raw_image {
	char *path;
	const char *name;
	uint32_t addr;
	uint32_t length;
};

static void usage(FILE *out)
{
	fprintf(out,
		"Usage:\n"
		"  ws63flash --flash PORT FWPKG [BIN...]\n"
		"  ws63flash --write PORT LOADERBOOT [BIN@ADDR...]\n"
		"  ws63flash --write-program PORT BIN\n"
		"  ws63flash --erase PORT\n\n"
		"Options:\n"
		"  -f, --flash              flash an fwpkg file\n"
		"  -w, --write              flash raw binaries at explicit addresses\n"
		"      --write-program      sign and flash a raw machine-code binary\n"
		"  -e, --erase              erase the whole flash\n"
		"  -b, --baud BAUDRATE      target flash baud rate (default: 115200)\n"
		"      --late-baud          switch baud after loaderBoot is running\n"
		"  -v, --verbose            show device log/interaction details (repeatable)\n"
		"  -h, --help               show this help\n"
		"      --version            show version\n\n"
		"All file I/O is binary; on Windows COM3 is opened as \\\\.\\COM3.\n");
}

static int parse_u32_hex(const char *text, uint32_t *value)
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

static int parse_baud(const char *text, int *baud)
{
	char *end = NULL;
	long value;
	if (!text || *text == '\0')
		return -1;
	errno = 0;
	value = strtol(text, &end, 10);
	if (errno != 0 || end == text || *end != '\0' || value <= 0 ||
	    value > 4000000)
		return -1;
	*baud = (int)value;
	return 0;
}

static int parse_cli(int argc, char **argv, struct cli_args *args)
{
	int i;
	memset(args, 0, sizeof(*args));
	args->baud = 115200;

	for (i = 1; i < argc; ++i) {
		char *arg = argv[i];
		if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0 ||
		    strcmp(arg, "-?") == 0) {
			usage(stdout);
			exit(0);
		}
		if (strcmp(arg, "--version") == 0) {
			printf("%s\n", PACKAGE_STRING);
			exit(0);
		}
		if (strcmp(arg, "--flash") == 0 || strcmp(arg, "-f") == 0) {
			if (args->verb) {
				fprintf(stderr, "ws63flash: choose only one action\n");
				return -1;
			}
			args->verb = 'f';
			continue;
		}
		if (strcmp(arg, "--write") == 0 || strcmp(arg, "-w") == 0) {
			if (args->verb) {
				fprintf(stderr, "ws63flash: choose only one action\n");
				return -1;
			}
			args->verb = 'w';
			continue;
		}
		if (strcmp(arg, "--erase") == 0 || strcmp(arg, "-e") == 0) {
			if (args->verb) {
				fprintf(stderr, "ws63flash: choose only one action\n");
				return -1;
			}
			args->verb = 'e';
			continue;
		}
		if (strcmp(arg, "--write-program") == 0) {
			if (args->verb) {
				fprintf(stderr, "ws63flash: choose only one action\n");
				return -1;
			}
			args->verb = 'p';
			continue;
		}
		if (strcmp(arg, "--late-baud") == 0) {
			args->late_baud = 1;
			continue;
		}
		if (strcmp(arg, "--verbose") == 0 || strcmp(arg, "-v") == 0) {
			args->verbose++;
			continue;
		}
		if (arg[0] == '-' && arg[1] == 'v' && arg[2] != '\0') {
			size_t j;
			for (j = 1; arg[j] != '\0'; ++j) {
				if (arg[j] != 'v') {
					fprintf(stderr, "ws63flash: unknown option '%s'\n", arg);
					return -1;
				}
				args->verbose++;
			}
			continue;
		}
		if (strcmp(arg, "--baud") == 0 || strcmp(arg, "-b") == 0) {
			if (i + 1 >= argc) {
				fprintf(stderr, "ws63flash: %s requires a baud rate\n", arg);
				return -1;
			}
			if (parse_baud(argv[++i], &args->baud) != 0) {
				fprintf(stderr, "ws63flash: invalid baud rate '%s'\n", argv[i]);
				return -1;
			}
			continue;
		}
		if (strncmp(arg, "--baud=", 7) == 0) {
			if (parse_baud(arg + 7, &args->baud) != 0) {
				fprintf(stderr, "ws63flash: invalid baud rate '%s'\n", arg + 7);
				return -1;
			}
			continue;
		}
		if (arg[0] == '-' && arg[1] == 'b' && arg[2] != '\0') {
			if (parse_baud(arg + 2, &args->baud) != 0) {
				fprintf(stderr, "ws63flash: invalid baud rate '%s'\n", arg + 2);
				return -1;
			}
			continue;
		}
		if (strcmp(arg, "--") == 0) {
			while (++i < argc) {
				if (args->pos_count >= MAX_FLASH_ARGS) {
					fprintf(stderr, "ws63flash: too many arguments\n");
					return -1;
				}
				args->pos[args->pos_count++] = argv[i];
			}
			break;
		}
		if (arg[0] == '-' && arg[1] != '\0') {
			fprintf(stderr, "ws63flash: unknown option '%s'\n", arg);
			return -1;
		}
		if (args->pos_count >= MAX_FLASH_ARGS) {
			fprintf(stderr, "ws63flash: too many arguments\n");
			return -1;
		}
		args->pos[args->pos_count++] = arg;
	}
	return 0;
}

static int validate_cli(const struct cli_args *args)
{
	int n = args->pos_count;
	if (!args->verb) {
		usage(stderr);
		return -1;
	}
	if (!uart_baud_supported(args->baud)) {
		fprintf(stderr, "ws63flash: baud %d is not supported on this platform\n",
			args->baud);
		fprintf(stderr, "Available baud rates: ");
		uart_print_bauds(stderr);
		return -1;
	}
	if ((args->verb == 'f' && (n < 2 || n > MAX_PARTITION_CNT + 2)) ||
	    (args->verb == 'w' && (n < 2 || n > MAX_PARTITION_CNT + 1)) ||
	    (args->verb == 'e' && (n < 1 || n > 2)) ||
	    (args->verb == 'p' && n != 2)) {
		fprintf(stderr, "ws63flash: wrong number of arguments for selected action\n");
		usage(stderr);
		return -1;
	}
	return 0;
}

static int report_error(const char *what, int ret)
{
	fprintf(stderr, "%s: %s\n", what, strerror(ret < 0 ? -ret : ret));
	return 1;
}

static int name_selected(const struct cli_args *args, const char *name)
{
	int i;
	if (args->pos_count <= 2)
		return 1;
	for (i = 2; i < args->pos_count; ++i) {
		if (strcmp(args->pos[i], name) == 0)
			return 1;
	}
	return 0;
}

static int handshake_device(ws63_port_t *port, const struct cli_args *args)
{
	uint64_t deadline = ws63_deadline_after_ms(ws63_now_ms(),
						   RESET_SCAN_TIMEOUT_MS);
	printf("Waiting for device reset...\n");
	fflush(stdout);

	while (ws63_now_ms() < deadline) {
		struct cmddef cmd = WS63E_FLASHINFO[CMD_HANDSHAKE];
		int ret;
		if (!args->late_baud && args->baud != 115200)
			ws63_store_le32(cmd.dat, (uint32_t)args->baud);
		ret = ws63_send_cmddef(port, &cmd, args->verbose);
		if (ret < 0)
			return ret;
		ret = ws63_wait_ack(port, args->verbose,
				    HANDSHAKE_ACK_TIMEOUT_MS);
		if (ret == 0) {
			if (!args->late_baud && args->baud != 115200) {
				ret = uart_open(port, NULL, args->baud);
				if (ret < 0)
					return ret;
			}
			printf("Establishing ymodem session...\n");
			fflush(stdout);
			return 0;
		}
		if (ret != -ETIMEDOUT)
			return ret;
	}
	return -ETIMEDOUT;
}

static int switch_late_baud(ws63_port_t *port, const struct cli_args *args)
{
	struct cmddef cmd = WS63E_FLASHINFO[CMD_SETBAUDR];
	int ret;

	if (!args->late_baud || args->baud == 115200)
		return 0;
	ws63_store_le32(cmd.dat, (uint32_t)args->baud);
	printf("Switching baud to %d... ", args->baud);
	fflush(stdout);
	ret = ws63_send_cmddef(port, &cmd, args->verbose);
	if (ret < 0)
		return ret;
	/* Bootloader ACKs at the old baud, switches, then ACKs at the new baud. */
	ret = ws63_wait_ack(port, args->verbose, WS63_WAIT_ACK_DEFAULT_MS);
	if (ret < 0)
		return ret;
	ret = uart_open(port, NULL, args->baud);
	if (ret < 0)
		return ret;
	ret = ws63_wait_ack(port, args->verbose, WS63_WAIT_ACK_DEFAULT_MS);
	if (ret < 0)
		return ret;
	printf("%d\n", args->baud);
	fflush(stdout);
	return 0;
}

static int start_loader_session(ws63_port_t *port, FILE *loader_stream,
				uint64_t offset, const char *name,
				uint32_t length, const struct cli_args *args)
{
	int ret = handshake_device(port, args);
	if (ret < 0)
		return ret;
	if (ws63_fseek64(loader_stream, offset, SEEK_SET) != 0)
		return -EIO;
	ret = ymodem_xfer(port, loader_stream, name, length, args->verbose);
	if (ret < 0)
		return ret;
	ret = ws63_wait_ack(port, args->verbose, LOADER_DONE_ACK_TIMEOUT_MS);
	if (ret < 0)
		return ret;
	return switch_late_baud(port, args);
}

static int download_image(ws63_port_t *port, FILE *stream, uint64_t offset,
			  const char *name, uint32_t length, uint32_t addr,
			  uint32_t erase_size, const struct cli_args *args)
{
	struct cmddef cmd = WS63E_FLASHINFO[CMD_DOWNLOADI];
	int ret;

	if (erase_size != 0 && erase_size != UINT32_MAX &&
	    fwpkg_check_flash_range(addr, erase_size) != 0)
		return -EOVERFLOW;
	if ((uint64_t)addr + length > (uint64_t)UINT32_MAX + 1u)
		return -EOVERFLOW;
	ws63_store_le32(cmd.dat, addr);
	ws63_store_le32(cmd.dat + 4, length);
	ws63_store_le32(cmd.dat + 8, erase_size);

	ret = ws63_send_cmddef(port, &cmd, args->verbose);
	if (ret < 0)
		return ret;
	/* This ACK is emitted only after erase completes. */
	ret = ws63_wait_ack(port, args->verbose, WS63_WAIT_ERASE_ACK_MS);
	if (ret < 0)
		return ret;
	if (ws63_fseek64(stream, offset, SEEK_SET) != 0)
		return -EIO;
	ret = ymodem_xfer(port, stream, name, length, args->verbose);
	if (ret < 0)
		return ret;
	/* The command loop ACKs the image after YMODEM closes. */
	return ws63_wait_ack(port, args->verbose, WS63_WAIT_FINAL_ACK_MS);
}

static int reset_device(ws63_port_t *port, int verbose)
{
	struct cmddef cmd = WS63E_FLASHINFO[CMD_RST];
	int ret = ws63_send_cmddef(port, &cmd, verbose);
	if (ret < 0)
		return ret;
	ret = ws63_wait_ack(port, verbose, RESET_ACK_TIMEOUT_MS);
	if (ret == -ETIMEDOUT) {
		fprintf(stderr,
			"Warning: reset ACK timed out; device may already have reset\n");
		return 0;
	}
	return ret;
}

static FILE *embedded_loader_stream(void)
{
	FILE *f = ws63_tmpfile();
	if (!f)
		return NULL;
	if (ws63_fwrite_all(ws63_loaderboot_signed_bin,
			    ws63_loaderboot_signed_len, f) != 0) {
		fclose(f);
		return NULL;
	}
	if (fflush(f) != 0 || ws63_fseek64(f, 0, SEEK_SET) != 0) {
		fclose(f);
		return NULL;
	}
	return f;
}

static int verb_flash(ws63_port_t *port, const struct cli_args *args)
{
	FILE *fw = NULL;
	struct fwpkg_header *header = NULL;
	struct fwpkg_bin_info *bins = NULL;
	int loader_index = -1;
	int ret = -1;
	int i;

	fw = fopen(args->pos[1], "rb");
	if (!fw) {
		fprintf(stderr, "ws63flash: cannot open fwpkg '%s': %s\n",
			args->pos[1], strerror(errno));
		return 1;
	}
	header = fwpkg_read_header(fw);
	if (!header)
		goto cleanup;
	bins = fwpkg_read_bin_infos(fw, header);
	if (!bins)
		goto cleanup;

	for (i = 0; i < header->cnt; ++i) {
		if (bins[i].type_2 == 0) {
			if (loader_index >= 0) {
				fprintf(stderr,
					"ws63flash: fwpkg contains multiple loaderBoot images\n");
				goto cleanup;
			}
			loader_index = i;
		}
	}
	if (loader_index < 0) {
		fprintf(stderr, "ws63flash: required loaderboot not found in fwpkg\n");
		goto cleanup;
	}
	for (i = 2; i < args->pos_count; ++i) {
		int found = 0;
		int j;
		for (j = 0; j < header->cnt; ++j) {
			if (strcmp(args->pos[i], bins[j].name) == 0) {
				found = 1;
				break;
			}
		}
		if (!found) {
			fprintf(stderr, "ws63flash: image '%s' not found in fwpkg\n",
				args->pos[i]);
			goto cleanup;
		}
	}

	printf("+-+-------------------------------+----------+----------+-+\n");
	printf("|F|BIN NAME                       |LENGTH    |BURN ADDR |T|\n");
	printf("+-+-------------------------------+----------+----------+-+\n");
	for (i = 0; i < header->cnt; ++i) {
		char flag = ' ';
		if (bins[i].type_2 == 0)
			flag = '!';
		else if (bins[i].type_2 == 1 && name_selected(args, bins[i].name))
			flag = '*';
		printf("|%c|%-31s|0x%08x|0x%08x|%u|\n", flag, bins[i].name,
		       (unsigned)bins[i].length, (unsigned)bins[i].burn_addr,
		       (unsigned)bins[i].type_2);
	}
	printf("+-+-------------------------------+----------+----------+-+\n");
	fflush(stdout);

	ret = start_loader_session(port, fw, bins[loader_index].offset,
				   bins[loader_index].name,
				   bins[loader_index].length, args);
	if (ret < 0) {
		report_error("loaderBoot transfer failed", ret);
		ret = 1;
		goto cleanup;
	}

	for (i = 0; i < header->cnt; ++i) {
		struct fwpkg_bin_info *bin = &bins[i];
		uint32_t erase_size = 0;
		if (bin->type_2 != 1 || !name_selected(args, bin->name))
			continue;
		if (fwpkg_erase_size_for_bin(bin, &erase_size) != 0) {
			fprintf(stderr,
				"ws63flash: invalid erase metadata for image '%s'\n",
				bin->name);
			ret = 1;
			goto cleanup;
		}
		ret = download_image(port, fw, bin->offset, bin->name,
				     bin->length, bin->burn_addr, erase_size, args);
		if (ret < 0) {
			fprintf(stderr, "ws63flash: image '%s' failed: %s\n",
				bin->name, strerror(-ret));
			ret = 1;
			goto cleanup;
		}
	}

	printf("Done. Resetting device...\n");
	fflush(stdout);
	ret = reset_device(port, args->verbose);
	if (ret < 0) {
		report_error("reset command failed", ret);
		ret = 1;
	} else {
		ret = 0;
	}

cleanup:
	free(bins);
	free(header);
	if (fw)
		fclose(fw);
	return ret < 0 ? 1 : ret;
}

static int prepare_raw_images(struct cli_args *args, struct raw_image *images,
			      int *image_count_out)
{
	int i;
	int count = args->pos_count - 1;
	if (count < 1 || count > MAX_PARTITION_CNT)
		return -1;
	for (i = 0; i < count; ++i) {
		char *arg = args->pos[i + 1];
		char *sep = strchr(arg, '@');
		uint64_t size64;
		uint64_t aligned = 0;
		int ret;
		memset(&images[i], 0, sizeof(images[i]));
		images[i].path = arg;
		if (i > 0) {
			if (!sep || sep == arg || sep[1] == '\0') {
				fprintf(stderr,
					"ws63flash: address needed for '%s' (use BIN@ADDR)\n",
					arg);
				return -1;
			}
			*sep = '\0';
			if (parse_u32_hex(sep + 1, &images[i].addr) != 0) {
				fprintf(stderr, "ws63flash: invalid address '%s'\n",
					sep + 1);
				return -1;
			}
		}

		ret = ws63_file_size(images[i].path, &size64);
		if (ret != 0) {
			fprintf(stderr, "ws63flash: cannot stat '%s': %s\n",
				images[i].path, strerror(-ret));
			return -1;
		}
		if (size64 == 0 || size64 > UINT32_MAX) {
			fprintf(stderr, "ws63flash: invalid image size for '%s'\n",
				images[i].path);
			return -1;
		}
		images[i].name = ws63_basename(images[i].path);
		images[i].length = (uint32_t)size64;
		if (i > 0) {
			aligned = ws63_align_up_u64(size64, WS63_FLASH_ERASE_ALIGN);
			if (aligned == UINT64_MAX || aligned > UINT32_MAX ||
			    fwpkg_check_flash_range(images[i].addr,
						    (uint32_t)aligned) != 0) {
				fprintf(stderr, "ws63flash: flash range for '%s' overflows\n",
					images[i].name);
				return -1;
			}
		}
	}
	*image_count_out = count;
	return 0;
}

static int verb_write(ws63_port_t *port, struct cli_args *args)
{
	struct raw_image images[MAX_PARTITION_CNT];
	FILE *loader = NULL;
	int count = 0;
	int ret = -1;
	int i;

	if (prepare_raw_images(args, images, &count) != 0)
		return 1;

	printf("+-+-------------------------------+----------+----------+-+\n");
	printf("|F|BIN NAME                       |LENGTH    |BURN ADDR |T|\n");
	printf("+-+-------------------------------+----------+----------+-+\n");
	for (i = 0; i < count; ++i) {
		printf("|%c|%-31s|0x%08x|0x%08x|%d|\n", i == 0 ? '!' : '*',
		       images[i].name, (unsigned)images[i].length,
		       (unsigned)images[i].addr, i == 0 ? 0 : 1);
	}
	printf("+-+-------------------------------+----------+----------+-+\n");
	fflush(stdout);

	loader = fopen(images[0].path, "rb");
	if (!loader) {
		fprintf(stderr, "ws63flash: cannot open '%s': %s\n",
			images[0].path, strerror(errno));
		return 1;
	}
	ret = start_loader_session(port, loader, 0, images[0].name,
				   images[0].length, args);
	fclose(loader);
	if (ret < 0) {
		report_error("loaderBoot transfer failed", ret);
		return 1;
	}

	for (i = 1; i < count; ++i) {
		uint32_t erase_size = 0;
		FILE *in;
		if (fwpkg_erase_size_for_length(images[i].length, &erase_size) != 0) {
			fprintf(stderr, "ws63flash: invalid erase range for '%s'\n",
				images[i].name);
			return 1;
		}
		in = fopen(images[i].path, "rb");
		if (!in) {
			fprintf(stderr, "ws63flash: cannot open '%s': %s\n",
				images[i].path, strerror(errno));
			return 1;
		}
		ret = download_image(port, in, 0, images[i].name,
				     images[i].length, images[i].addr,
				     erase_size, args);
		fclose(in);
		if (ret < 0) {
			fprintf(stderr, "ws63flash: image '%s' failed: %s\n",
				images[i].name, strerror(-ret));
			return 1;
		}
	}

	printf("Done. Resetting device...\n");
	fflush(stdout);
	ret = reset_device(port, args->verbose);
	if (ret < 0)
		return report_error("reset command failed", ret);
	return 0;
}

static int verb_erase(ws63_port_t *port, const struct cli_args *args)
{
	FILE *loader = NULL;
	struct cmddef cmd = WS63E_FLASHINFO[CMD_DOWNLOADI];
	int ret;

	loader = embedded_loader_stream();
	if (!loader) {
		fprintf(stderr, "ws63flash: cannot create temporary loader stream\n");
		return 1;
	}
	ret = start_loader_session(port, loader, 0, "root_loaderboot_sign.bin",
				   ws63_loaderboot_signed_len, args);
	fclose(loader);
	if (ret < 0) {
		report_error("loaderBoot transfer failed", ret);
		return 1;
	}

	printf("Erasing flash...\n");
	fflush(stdout);
	/* Defaults: length=0, erase_size=0xFFFFFFFF (whole-chip erase). */
	ret = ws63_send_cmddef(port, &cmd, args->verbose);
	if (ret >= 0)
		ret = ws63_wait_ack(port, args->verbose, WS63_WAIT_ERASE_ACK_MS);
	if (ret < 0) {
		report_error("whole-chip erase failed", ret);
		return 1;
	}

	printf("Done. Resetting device...\n");
	fflush(stdout);
	ret = reset_device(port, args->verbose);
	if (ret < 0)
		return report_error("reset command failed", ret);
	return 0;
}

static int create_signed_program(const char *path, FILE **program_out,
				 uint32_t *total_len_out)
{
	FILE *in = NULL;
	FILE *out = NULL;
	struct ws63sign_ctx ctx;
	uint8_t buffer[16384];
	uint8_t zeros[16] = { 0 };
	uint64_t size64;
	size_t padding = 0;
	size_t got;
	int ret;

	ret = ws63_file_size(path, &size64);
	if (ret != 0) {
		fprintf(stderr, "ws63flash: cannot stat '%s': %s\n", path,
			strerror(-ret));
		return -1;
	}
	if (size64 > (uint64_t)UINT32_MAX - WS63SIGN_HEADER_SIZE - 15u) {
		fprintf(stderr, "ws63flash: input binary is too large to sign\n");
		return -1;
	}
	in = fopen(path, "rb");
	if (!in) {
		fprintf(stderr, "ws63flash: cannot open '%s': %s\n", path,
			strerror(errno));
		return -1;
	}
	out = ws63_tmpfile();
	if (!out) {
		fprintf(stderr, "ws63flash: cannot create temporary signed stream\n");
		fclose(in);
		return -1;
	}

	ws63sign_init(&ctx);
	if (ws63_fwrite_all(ctx.buf, sizeof(ctx.buf), out) != 0) {
		fprintf(stderr, "ws63flash: temporary write failed\n");
		goto fail;
	}
	while ((got = fread(buffer, 1, sizeof(buffer), in)) > 0) {
		if (ws63sign_feed(&ctx, buffer, got) != 0 ||
		    ws63_fwrite_all(buffer, got, out) != 0) {
			fprintf(stderr, "ws63flash: failed to sign input binary\n");
			goto fail;
		}
	}
	if (ferror(in)) {
		fprintf(stderr, "ws63flash: failed to read input binary\n");
		goto fail;
	}
	if (ws63sign_finalize(&ctx, &padding) != 0) {
		fprintf(stderr, "ws63flash: failed to finalize signature header\n");
		goto fail;
	}
	if (padding != 0 && ws63_fwrite_all(zeros, padding, out) != 0) {
		fprintf(stderr, "ws63flash: temporary write failed\n");
		goto fail;
	}
	if (ws63_fseek64(out, 0, SEEK_SET) != 0 ||
	    ws63_fwrite_all(ctx.buf, sizeof(ctx.buf), out) != 0 ||
	    fflush(out) != 0 || ws63_fseek64(out, 0, SEEK_SET) != 0) {
		fprintf(stderr, "ws63flash: failed to finalize temporary program\n");
		goto fail;
	}
	if (ctx.len + WS63SIGN_HEADER_SIZE > UINT32_MAX) {
		fprintf(stderr, "ws63flash: signed program is too large\n");
		goto fail;
	}
	*total_len_out = (uint32_t)(ctx.len + WS63SIGN_HEADER_SIZE);
	*program_out = out;
	fclose(in);
	return 0;

fail:
	fclose(in);
	if (out)
		fclose(out);
	return -1;
}

static int verb_write_program(ws63_port_t *port, const struct cli_args *args)
{
	FILE *loader = NULL;
	FILE *program = NULL;
	uint32_t program_len = 0;
	uint32_t erase_size = 0;
	int ret;

	if (create_signed_program(args->pos[1], &program, &program_len) != 0)
		return 1;
	loader = embedded_loader_stream();
	if (!loader) {
		fprintf(stderr, "ws63flash: cannot create temporary loader stream\n");
		fclose(program);
		return 1;
	}
	ret = start_loader_session(port, loader, 0, "root_loaderboot_sign.bin",
				   ws63_loaderboot_signed_len, args);
	fclose(loader);
	if (ret < 0) {
		report_error("loaderBoot transfer failed", ret);
		fclose(program);
		return 1;
	}
	if (fwpkg_erase_size_for_length(program_len, &erase_size) != 0) {
		fprintf(stderr, "ws63flash: invalid signed program size\n");
		fclose(program);
		return 1;
	}
	ret = download_image(port, program, 0, "ws63flash_prog", program_len,
			     PROGRAM_FLASH_ADDR, erase_size, args);
	fclose(program);
	if (ret < 0) {
		fprintf(stderr, "ws63flash: program flash failed: %s\n",
			strerror(-ret));
		return 1;
	}

	printf("Done. Resetting device...\n");
	fflush(stdout);
	ret = reset_device(port, args->verbose);
	if (ret < 0)
		return report_error("reset command failed", ret);
	return 0;
}

int main(int argc, char **argv)
{
	struct cli_args args;
	ws63_port_t port;
	int ret;

	ws63_binary_stdio();
	if (parse_cli(argc, argv, &args) != 0)
		return 1;
	if (validate_cli(&args) != 0)
		return 1;

	uart_port_init(&port);
	ret = uart_open(&port, args.pos[0], 115200);
	if (ret < 0) {
		fprintf(stderr, "ws63flash: cannot open serial port '%s': %s\n",
			args.pos[0], strerror(-ret));
		return 1;
	}

	switch (args.verb) {
	case 'f':
		ret = verb_flash(&port, &args);
		break;
	case 'w':
		ret = verb_write(&port, &args);
		break;
	case 'e':
		ret = verb_erase(&port, &args);
		break;
	case 'p':
		ret = verb_write_program(&port, &args);
		break;
	default:
		ret = 1;
		break;
	}
	uart_close(&port);
	return ret;
}
