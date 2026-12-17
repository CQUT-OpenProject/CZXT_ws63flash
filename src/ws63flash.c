/*
  ws63flash - Hisense WS63 Flash Tool
  Copyright (C) 2024-2025 Gong Zhile

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.
*/

#include "baud.h"
#include "commands.h"
#include "fwpkg.h"
#include "ws63_io.h"
#include "serial.h"
#include "ws63defs.h"
#include "ymodem.h"

#include "blob/ws63_loaderboot_signed.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RESET_SCAN_TIMEOUT_MS 15000u
#define HANDSHAKE_INTERVAL_MS 10u
#define LOADER_DONE_ACK_TIMEOUT_MS 30000u
#define RESET_ACK_TIMEOUT_MS 5000u
#define MAX_FLASH_ARGS (MAX_PARTITION_CNT + 3)

struct range {
	uint32_t start, length, erase;
	uint64_t end;
	char name[256];
};
struct cli_args {
	int dry, json, allow, chip, retries, timeout, count, reserved_count, written;
	uint64_t bytes;
	uint32_t capacity;
	const char *loader;
	struct range images[MAX_PARTITION_CNT], reserved[MAX_PARTITION_CNT];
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

struct help_topic {
	const char *name, *syntax, *description;
};

static const struct help_topic topics[] = {
    {"help", "[COMMAND]", "Show all commands or one command's usage."},
    {"list", "[--json]", "List visible serial ports and available USB identifiers."},
    {"probe", "PORT [--loader FILE]",
     "Test ROM handshake. With a trusted loader, run it in RAM and reset.\nNo flash commands are "
     "sent. --late-baud requires --loader."},
    {"flash", "PORT PACKAGE [IMAGE...]",
     "Load loaderBoot and flash selected image names. Omitting names selects all flash "
     "images.\nExample: ws63flash flash --dry-run app.fwpkg ws63-liteos-app-sign.bin"},
    {"write", "PORT LOADER [BIN@ADDR...]",
     "Write raw files at hexadecimal addresses. Erase lengths round up to 4 KiB."},
    {"erase", "PORT --allow-chip-erase",
     "Erase the entire flash, including settings and logs. Protected ranges forbid this."},
    {"info", "PACKAGE [--json]",
     "Validate the package table and show addresses, erase sizes and SHA-256 hashes."},
    {"extract", "PACKAGE [IMAGE] --out DIR",
     "Extract one named image or all images. Existing files are never replaced."},
    {"build", "LOADER [BIN@ADDR...] [--out PACKAGE]",
     "Build a package with hexadecimal addresses. Default output is binary stdout."},
    {"inject", "PACKAGE BIN@ADDR... [--out NEW_PACKAGE]",
     "Append images to a new package. Default output is binary stdout."},
    {"sign", "INPUT [--out FILE]",
     "Generate an experimental metadata header without vendor ECC signing.\nDefault output: "
     "a.signed. Use - for stdin or stdout."},
};

static void usage(FILE *out)
{
	fprintf(out, "Usage: ws63flash COMMAND [OPTIONS]\n\n");
	for (size_t i = 0; i < sizeof topics / sizeof topics[0]; i++)
		fprintf(out, "  %-9s %s\n", topics[i].name, topics[i].syntax);
	fprintf(out,
		"\nRun ws63flash help COMMAND for details. Use --version to show the version.\n");
}

static int help(const char *name)
{
	if (!name) {
		usage(stdout);
		return 0;
	}
	for (size_t i = 0; i < sizeof topics / sizeof topics[0]; i++) {
		const struct help_topic *t = &topics[i];
		if (strcmp(name, t->name))
			continue;
		printf("Usage: ws63flash %s %s\n%s\n", name, t->syntax, t->description);
		int writes =
		    !strcmp(name, "flash") || !strcmp(name, "write") || !strcmp(name, "erase");
		if (writes || !strcmp(name, "probe"))
			puts("Serial: -b/--baud RATE (115200), --late-baud, -v/--verbose, --json\n"
			     "ROM handshake: --timeout SEC (1..3600, default 15), --retries N "
			     "(0..10, default 0)");
		if (writes)
			puts("Offline: --dry-run omits PORT and checks the plan without serial "
			     "access.\n"
			     "Protection: --layout FILE (size=HEX, protect=HEX:HEX), --protect "
			     "START:LENGTH (hex, repeatable).\n"
			     "Whole-chip erase requires --allow-chip-erase, including package "
			     "requests.");
		return 0;
	}
	fprintf(stderr, "Unknown command '%s'. Run ws63flash help for a list.\n", name);
	return 1;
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
	if (errno != 0 || end == text || *end != '\0' || value <= 0 || value > 4000000)
		return -1;
	*baud = (int)value;
	return 0;
}

static int protect(struct cli_args *a, const char *s)
{
	const char *sep = strchr(s, ':');
	char buf[16];
	uint32_t start, size;
	if (!sep || sep - s >= 15 || a->reserved_count >= MAX_PARTITION_CNT)
		return -1;
	memcpy(buf, s, sep - s);
	buf[sep - s] = 0;
	if (parse_u32_hex(buf, &start) || parse_u32_hex(sep + 1, &size) || !size ||
	    (uint64_t)start + size > 0x100000000ULL)
		return -1;
	struct range *r = &a->reserved[a->reserved_count++];
	r->start = start;
	r->end = (uint64_t)start + size;
	return 0;
}

static int layout(struct cli_args *a, const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		perror(path);
		return -1;
	}
	char line[128];
	int rc = -1;
	while (!feof(f)) {
		int c;
		size_t len = 0;
		while ((c = fgetc(f)) != EOF && c != '\n') {
			if (!c || len >= sizeof line - 1)
				goto done;
			line[len++] = (char)c;
		}
		if (ferror(f))
			goto done;
		line[len] = 0;
		if (len && line[len - 1] == '\r')
			line[--len] = 0;
		if (!*line || *line == '#')
			continue;
		if (!strncmp(line, "size=", 5) && !a->capacity) {
			if (parse_u32_hex(line + 5, &a->capacity) || !a->capacity)
				goto done;
		} else if (strncmp(line, "protect=", 8) || protect(a, line + 8))
			goto done;
	}
	if (!ferror(f) && a->capacity)
		rc = 0;
done:
	fclose(f);
	return rc;
}

static int plan_image(struct cli_args *a, const char *name, uint32_t addr, uint32_t len,
		      uint32_t erase)
{
	uint64_t end = (uint64_t)addr + len;
	if (erase == UINT32_MAX) {
		if (!a->allow || a->reserved_count || a->count) {
			fprintf(stderr, "Chip erase requires --allow-chip-erase, no protected "
					"regions and first position\n");
			return 1;
		}
		a->chip = 1;
	} else if (erase) {
		if (addr % WS63_FLASH_ERASE_ALIGN) {
			fprintf(stderr, "Unaligned erase address: %s\n", name);
			return 1;
		}
		if (erase > len)
			end = (uint64_t)addr + erase;
	}
	if (end > 0x100000000ULL || (a->capacity && end > a->capacity)) {
		fprintf(stderr, "Outside flash capacity: %s\n", name);
		return 1;
	}
	for (int i = 0; i < a->reserved_count + a->count; i++) {
		const struct range *r =
		    i < a->reserved_count ? &a->reserved[i] : &a->images[i - a->reserved_count];
		if (addr < r->end && end > r->start) {
			fprintf(stderr, "%s intersects %s range\n", name,
				i < a->reserved_count ? "protected" : "another image");
			return 1;
		}
	}
	struct range *r = &a->images[a->count++];
	r->start = addr;
	r->end = end;
	r->length = len;
	r->erase = erase;
	snprintf(r->name, sizeof r->name, "%s", name);
	fprintf(stderr, "%s address=0x%08x write=%u erase=0x%x%s\n", name, addr, len, erase,
		erase == UINT32_MAX ? " CHIP" : "");
	return 0;
}

static int open_device(ws63_port_t *port, const struct cli_args *a)
{
	if (a->dry)
		return 0;
	int rc = uart_open(port, a->pos[0], 115200);
	if (rc < 0) {
		fprintf(stderr, "Cannot open %s: %s\n", a->pos[0], strerror(-rc));
		return 1;
	}
	return 0;
}

static int parse_cli(int argc, char **argv, struct cli_args *args)
{
	int i;
	memset(args, 0, sizeof(*args));
	args->verb = argv[0][0];
	args->baud = 115200;
	args->timeout = RESET_SCAN_TIMEOUT_MS;

	for (i = 1; i < argc; ++i) {
		char *arg = argv[i];
		if (!strcmp(arg, "--dry-run")) {
			args->dry = 1;
			continue;
		}
		if (!strcmp(arg, "--allow-chip-erase")) {
			args->allow = 1;
			continue;
		}
		if (!strcmp(arg, "--json")) {
			args->json = 1;
			continue;
		}
		if (!strcmp(arg, "--loader") && i + 1 < argc && !args->loader) {
			args->loader = argv[++i];
			continue;
		}
		if (!strcmp(arg, "--protect") || !strcmp(arg, "--layout")) {
			if (++i >= argc || (!strcmp(arg, "--layout") ? layout(args, argv[i])
								     : protect(args, argv[i]))) {
				fprintf(stderr, "Invalid %s\n", arg);
				return -1;
			}
			continue;
		}
		if (!strcmp(arg, "--timeout") || !strcmp(arg, "--retries")) {
			int v;
			if (++i >= argc) {
				fprintf(stderr, "Missing %s argument\n", arg);
				return -1;
			}
			if (!strcmp(argv[i], "0"))
				v = 0;
			else if (parse_baud(argv[i], &v)) {
				fprintf(stderr, "Invalid %s\n", arg);
				return -1;
			}
			if (!strcmp(arg, "--timeout") && v > 0 && v <= 3600)
				args->timeout = v * 1000;
			else if (!strcmp(arg, "--retries") && v <= 10)
				args->retries = v;
			else {
				fprintf(stderr, "Out of range: %s\n", arg);
				return -1;
			}
			continue;
		}

		if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0 ||
		    strcmp(arg, "-?") == 0) {
			usage(stdout);
			exit(0);
		}
		if (strcmp(arg, "--version") == 0) {
			printf("%s\n", "ws63flash " WS63_VERSION);
			exit(0);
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
	if ((args->loader && args->verb != 'p') ||
	    (args->verb == 'p' && (n != 1 || args->dry || (!args->loader && args->late_baud))) ||
	    (args->verb == 'f' && (n < 2 || n > MAX_PARTITION_CNT + 2)) ||
	    (args->verb == 'w' && (n < 2 || n > MAX_PARTITION_CNT + 1)) ||
	    (args->verb == 'e' && (n != 1))) {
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
	struct cmddef cmd = WS63E_FLASHINFO[CMD_HANDSHAKE];
	int ret;

	fprintf(stderr, "Waiting for device reset...\n");
	fflush(stderr);
	if (!args->late_baud && args->baud != 115200)
		ws63_store_le32(cmd.dat, (uint32_t)args->baud);

	/* H3863 has no BOOT button: keep handshake frames arriving every 10 ms
	 * while the user presses RST. */
	for (int attempt = 0; attempt <= args->retries; attempt++) {
		ret = ws63_wait_ack_repeating(port, &cmd, HANDSHAKE_INTERVAL_MS, args->timeout,
					      args->verbose);
		if (ret != -ETIMEDOUT)
			break;
	}
	if (ret < 0)
		return ret;
	if (!args->late_baud && args->baud != 115200) {
		ret = uart_open(port, NULL, args->baud);
		if (ret < 0)
			return ret;
	}
	fprintf(stderr, "ROM acknowledged handshake.\n");
	fflush(stderr);
	return 0;
}
static int switch_late_baud(ws63_port_t *port, const struct cli_args *args)
{
	struct cmddef cmd = WS63E_FLASHINFO[CMD_SETBAUDR];
	int ret;

	if (!args->late_baud || args->baud == 115200)
		return 0;
	ws63_store_le32(cmd.dat, (uint32_t)args->baud);
	fprintf(stderr, "Switching baud to %d... ", args->baud);
	fflush(stderr);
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
	fprintf(stderr, "%d\n", args->baud);
	fflush(stderr);
	return 0;
}

static int start_loader_session(ws63_port_t *port, FILE *loader_stream, uint64_t offset,
				const char *name, uint32_t length, const struct cli_args *args)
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

static int download_image(ws63_port_t *port, FILE *stream, uint64_t offset, const char *name,
			  uint32_t length, uint32_t addr, uint32_t erase_size,
			  const struct cli_args *args)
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
		fprintf(stderr, "Warning: reset ACK timed out; device may already have reset\n");
		return 0;
	}
	return ret;
}

static FILE *embedded_loader_stream(void)
{
	FILE *f = ws63_tmpfile();
	if (!f)
		return NULL;
	if (ws63_fwrite_all(ws63_loaderboot_signed_bin, ws63_loaderboot_signed_len, f) != 0) {
		fclose(f);
		return NULL;
	}
	if (fflush(f) != 0 || ws63_fseek64(f, 0, SEEK_SET) != 0) {
		fclose(f);
		return NULL;
	}
	return f;
}

static int verb_flash(ws63_port_t *port, struct cli_args *args)
{
	FILE *fw = NULL;
	struct fwpkg_header *header = NULL;
	struct fwpkg_bin_info *bins = NULL;
	int loader_index = -1, next = 0;
	int ret = -1;
	int i;

	fw = fopen(args->pos[1], "rb");
	if (!fw) {
		fprintf(stderr, "ws63flash: cannot open fwpkg '%s': %s\n", args->pos[1],
			strerror(errno));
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
			fprintf(stderr, "ws63flash: image '%s' not found in fwpkg\n", args->pos[i]);
			goto cleanup;
		}
	}

	fprintf(stderr, "+-+-------------------------------+----------+----------+-+\n");
	fprintf(stderr, "|F|BIN NAME                       |LENGTH    |BURN ADDR |T|\n");
	fprintf(stderr, "+-+-------------------------------+----------+----------+-+\n");
	for (i = 0; i < header->cnt; ++i) {
		char flag = ' ';
		if (bins[i].type_2 == 0)
			flag = '!';
		else if (bins[i].type_2 == 1 && name_selected(args, bins[i].name))
			flag = '*';
		fprintf(stderr, "|%c|%-31s|0x%08x|0x%08x|%u|\n", flag, bins[i].name,
			(unsigned)bins[i].length, (unsigned)bins[i].burn_addr,
			(unsigned)bins[i].type_2);
	}
	fprintf(stderr, "+-+-------------------------------+----------+----------+-+\n");
	fflush(stderr);

	for (i = 0; i < header->cnt; i++) {
		struct fwpkg_bin_info *b = &bins[i];
		uint32_t erase;
		if (b->type_2 == 1 && name_selected(args, b->name)) {
			if (fwpkg_erase_size_for_bin(b, &erase) ||
			    plan_image(args, b->name, b->burn_addr, b->length, erase))
				goto cleanup;
		}
	}
	ret = open_device(port, args);
	if (ret || args->dry)
		goto cleanup;
	ret = start_loader_session(port, fw, bins[loader_index].offset, bins[loader_index].name,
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
		erase_size = args->images[next++].erase;
		ret = download_image(port, fw, bin->offset, bin->name, bin->length, bin->burn_addr,
				     erase_size, args);
		if (ret >= 0) {
			args->written++;
			args->bytes += bin->length;
		}
		if (ret < 0) {
			fprintf(stderr, "ws63flash: image '%s' failed: %s\n", bin->name,
				strerror(-ret));
			ret = 1;
			goto cleanup;
		}
	}

	fprintf(stderr, "Done. Resetting device...\n");
	fflush(stderr);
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

static int prepare_raw_images(struct cli_args *args, struct raw_image *images, int *image_count_out)
{
	int i;
	int count = args->pos_count - 1;
	if (count < 1 || count > MAX_PARTITION_CNT)
		return -1;
	for (i = 0; i < count; ++i) {
		char *arg = args->pos[i + 1];
		char *sep = strchr(arg, '@');
		uint64_t size64 = 0;
		uint64_t aligned = 0;
		int ret;
		memset(&images[i], 0, sizeof(images[i]));
		images[i].path = arg;
		if (i > 0) {
			if (!sep || sep == arg || sep[1] == '\0') {
				fprintf(stderr,
					"ws63flash: address needed for '%s' (use BIN@ADDR)\n", arg);
				return -1;
			}
			*sep = '\0';
			if (parse_u32_hex(sep + 1, &images[i].addr) != 0) {
				fprintf(stderr, "ws63flash: invalid address '%s'\n", sep + 1);
				return -1;
			}
		}

		ret = ws63_file_size(images[i].path, &size64);
		if (ret != 0) {
			fprintf(stderr, "ws63flash: cannot stat '%s': %s\n", images[i].path,
				strerror(-ret));
			return -1;
		}
		if (size64 == 0 || size64 > UINT32_MAX) {
			fprintf(stderr, "ws63flash: invalid image size for '%s'\n", images[i].path);
			return -1;
		}
		images[i].name = ws63_basename(images[i].path);
		images[i].length = (uint32_t)size64;
		if (i > 0) {
			aligned = ws63_align_up_u64(size64, WS63_FLASH_ERASE_ALIGN);
			if (aligned == UINT64_MAX || aligned > UINT32_MAX ||
			    fwpkg_check_flash_range(images[i].addr, (uint32_t)aligned) != 0) {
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

	fprintf(stderr, "+-+-------------------------------+----------+----------+-+\n");
	fprintf(stderr, "|F|BIN NAME                       |LENGTH    |BURN ADDR |T|\n");
	fprintf(stderr, "+-+-------------------------------+----------+----------+-+\n");
	for (i = 0; i < count; ++i) {
		fprintf(stderr, "|%c|%-31s|0x%08x|0x%08x|%d|\n", i == 0 ? '!' : '*', images[i].name,
			(unsigned)images[i].length, (unsigned)images[i].addr, i == 0 ? 0 : 1);
	}
	fprintf(stderr, "+-+-------------------------------+----------+----------+-+\n");
	fflush(stderr);

	for (i = 1; i < count; i++) {
		uint32_t erase;
		if (fwpkg_erase_size_for_length(images[i].length, &erase) ||
		    plan_image(args, images[i].name, images[i].addr, images[i].length, erase))
			return 1;
	}
	if (open_device(port, args))
		return 1;
	if (args->dry)
		return 0;
	loader = fopen(images[0].path, "rb");
	if (!loader) {
		fprintf(stderr, "ws63flash: cannot open '%s': %s\n", images[0].path,
			strerror(errno));
		return 1;
	}
	ret = start_loader_session(port, loader, 0, images[0].name, images[0].length, args);
	fclose(loader);
	if (ret < 0) {
		report_error("loaderBoot transfer failed", ret);
		return 1;
	}

	for (i = 1; i < count; ++i) {
		uint32_t erase_size = 0;
		FILE *in;
		erase_size = args->images[i - 1].erase;
		in = fopen(images[i].path, "rb");
		if (!in) {
			fprintf(stderr, "ws63flash: cannot open '%s': %s\n", images[i].path,
				strerror(errno));
			return 1;
		}
		ret = download_image(port, in, 0, images[i].name, images[i].length, images[i].addr,
				     erase_size, args);
		fclose(in);
		if (ret >= 0) {
			args->written++;
			args->bytes += images[i].length;
		}
		if (ret < 0) {
			fprintf(stderr, "ws63flash: image '%s' failed: %s\n", images[i].name,
				strerror(-ret));
			return 1;
		}
	}

	fprintf(stderr, "Done. Resetting device...\n");
	fflush(stderr);
	ret = reset_device(port, args->verbose);
	if (ret < 0)
		return report_error("reset command failed", ret);
	return 0;
}

static int verb_erase(ws63_port_t *port, struct cli_args *args)
{
	FILE *loader = NULL;
	struct cmddef cmd = WS63E_FLASHINFO[CMD_DOWNLOADI];
	int ret;

	if (plan_image(args, "chip", 0, 0, UINT32_MAX) || open_device(port, args))
		return 1;
	if (args->dry)
		return 0;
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

	fprintf(stderr, "Erasing flash...\n");
	fflush(stderr);
	/* Defaults: length=0, erase_size=0xFFFFFFFF (whole-chip erase). */
	ret = ws63_send_cmddef(port, &cmd, args->verbose);
	if (ret >= 0)
		ret = ws63_wait_ack(port, args->verbose, WS63_WAIT_ERASE_ACK_MS);
	if (ret < 0) {
		report_error("whole-chip erase failed", ret);
		return 1;
	}

	fprintf(stderr, "Done. Resetting device...\n");
	fflush(stderr);
	ret = reset_device(port, args->verbose);
	if (ret < 0)
		return report_error("reset command failed", ret);
	return 0;
}

static int probe(ws63_port_t *port, const struct cli_args *a)
{
	int rc;
	if (!a->loader) {
		if (open_device(port, a))
			return 1;
		rc = handshake_device(port, a);
	} else {
		uint64_t size;
		if (ws63_file_size(a->loader, &size) || !size || size > UINT32_MAX) {
			fprintf(stderr, "Invalid loader\n");
			return 1;
		}
		FILE *f = fopen(a->loader, "rb");
		if (!f) {
			perror(a->loader);
			return 1;
		}
		if (open_device(port, a)) {
			fclose(f);
			return 1;
		}
		rc = start_loader_session(port, f, 0, ws63_basename(a->loader), (uint32_t)size, a);
		fclose(f);
		if (rc >= 0)
			rc = reset_device(port, a->verbose);
	}
	if (rc < 0)
		return report_error("probe failed", rc);
	fprintf(stderr, "Probe complete\n");
	return 0;
}

static void result(const struct cli_args *a, int rc, uint64_t start)
{
	printf("{\"success\":%s,\"dry_run\":%s,\"baud\":%d,\"verified\":false,\"images_written\":%"
	       "d,\"bytes_written\":%llu,\"duration_ms\":%llu,\"chip_erase_planned\":%s,\"plan\":[",
	       rc ? "false" : "true", a->dry ? "true" : "false", a->baud, a->written,
	       (unsigned long long)a->bytes, (unsigned long long)(ws63_now_ms() - start),
	       a->chip ? "true" : "false");
	for (int i = 0; i < a->count; i++) {
		const struct range *r = &a->images[i];
		if (i)
			putchar(',');
		printf("{\"name\":");
		json_string(r->name);
		printf(",\"address\":%u,\"length\":%u,\"erase_size\":%u}", r->start, r->length,
		       r->erase);
	}
	puts("]}");
}

int main(int argc, char **argv)
{
	struct cli_args args;
	ws63_port_t port;
	int ret = 1;
	uint64_t start = ws63_now_ms();
	ws63_binary_stdio();
	if (argc == 1 || (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))))
		return help(NULL);
	if (argc == 2 && !strcmp(argv[1], "--version")) {
		puts("ws63flash " WS63_VERSION);
		return 0;
	}
	{
		const char *cmd = argv[1];
		if (!strcmp(cmd, "help")) {
			if (argc == 3 && (!strcmp(argv[2], "--help") || !strcmp(argv[2], "-h")))
				return help("help");
			if (argc > 3) {
				fprintf(stderr, "Usage: ws63flash help [COMMAND]\n");
				return 1;
			}
			return help(argc == 3 ? argv[2] : NULL);
		}
		if (argc == 3 && cmd[0] != '-' &&
		    (!strcmp(argv[2], "--help") || !strcmp(argv[2], "-h")))
			return help(cmd);
		if (!strcmp(cmd, "sign"))
			return sign_main(argc - 1, argv + 1);
		if (!strcmp(cmd, "build") || !strcmp(cmd, "inject")) {
			return fwpkg_main(argc - 1, argv + 1);
		}
		if (!strcmp(cmd, "info") || !strcmp(cmd, "extract"))
			return inspect_main(argc - 1, argv + 1, !strcmp(cmd, "extract"));
		if (!strcmp(cmd, "list")) {
			if (argc == 2 || (argc == 3 && !strcmp(argv[2], "--json")))
				return list_ports(argc == 3);
			usage(stderr);
			return 1;
		}
		if (strcmp(cmd, "flash") && strcmp(cmd, "write") && strcmp(cmd, "erase") &&
		    strcmp(cmd, "probe")) {
			fprintf(stderr, "Unknown command '%s'. Run ws63flash help.\n", cmd);
			return 1;
		}
	}
	if (parse_cli(argc - 1, argv + 1, &args))
		return 1;
	if (args.dry) {
		if (args.pos_count >= MAX_FLASH_ARGS)
			return 1;
		memmove(args.pos + 1, args.pos, args.pos_count * sizeof(*args.pos));
		args.pos[0] = NULL;
		args.pos_count++;
	}
	if (validate_cli(&args))
		goto done;
	uart_port_init(&port);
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
		ret = probe(&port, &args);
		break;
	}
	uart_close(&port);
done:
	if (args.json)
		result(&args, ret, start);
	return ret;
}
