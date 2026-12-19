/*
  ws63sign - Hisense WS63 Machine Code Signing Tool
  Copyright (C) 2025 Gong Zhile

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.
*/

#include "crypto/ws63sign.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

static void usage(FILE *out)
{
	fprintf(out,
		"Usage: ws63flash sign [OPTIONS] INPUT\n"
		"Experimental metadata header only. No vendor ECC signature.\n\n"
		"  -o, --out FILE    output file (default: a.signed; '-' means stdout)\n"
		"  -h, --help        show this help\n"
		"      --version     show version\n\n"
		"INPUT may be '-' for stdin. Input and output are always binary.\n");
}

static int parse_out_option(const char *arg, const char **out_path,
			    int argc, char **argv, int *index)
{
	const char *value;
	if (strcmp(arg, "-o") == 0 || strcmp(arg, "--out") == 0) {
		if (*index + 1 >= argc) {
			fprintf(stderr, "ws63flash sign: %s requires a file name\n", arg);
			return -1;
		}
		value = argv[++(*index)];
	} else {
		value = arg + 6; /* --out=FILE */
	}
	if (!*value) {
		fprintf(stderr, "ws63flash sign: empty output file name\n");
		return -1;
	}
	*out_path = value;
	return 0;
}

int sign_main(int argc, char **argv)
{
	const char *in_path = NULL;
	const char *out_path = NULL;
	const char *display_out;
	FILE *in = NULL;
	FILE *work_out = NULL;
	FILE *final_out = NULL;
	struct ws63sign_ctx ctx;
	uint8_t buffer[16384];
	uint8_t zeros[16] = { 0 };
	size_t padding = 0, got;
	int result = 1;
	int i;

	ws63_binary_stdio();

	for (i = 1; i < argc; ++i) {
		const char *arg = argv[i];
		if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0 ||
		    strcmp(arg, "-?") == 0) {
			usage(stdout);
			return 0;
		}
		if (strcmp(arg, "--version") == 0) {
			printf("ws63flash %s\n", WS63_VERSION);
			return 0;
		}
		if (strcmp(arg, "-o") == 0 || strcmp(arg, "--out") == 0 ||
		    strncmp(arg, "--out=", 6) == 0) {
			if (parse_out_option(arg, &out_path, argc, argv, &i) != 0)
				return 1;
			continue;
		}
		if (strcmp(arg, "--") == 0) {
			if (++i >= argc) {
				fprintf(stderr, "ws63flash sign: missing input file\n");
				return 1;
			}
			if (in_path) {
				fprintf(stderr, "ws63flash sign: multiple input files\n");
				return 1;
			}
			in_path = argv[i];
			if (++i != argc) {
				fprintf(stderr, "ws63flash sign: too many input files\n");
				return 1;
			}
			break;
		}
		if (arg[0] == '-' && arg[1] != '\0') {
			fprintf(stderr, "ws63flash sign: unknown option '%s'\n", arg);
			usage(stderr);
			return 1;
		}
		if (in_path) {
			fprintf(stderr, "ws63flash sign: multiple input files\n");
			return 1;
		}
		in_path = arg;
	}

	if (!in_path) {
		usage(stderr);
		return 1;
	}
	if (!out_path)
		out_path = "a.signed";
	display_out = out_path;

	if (strcmp(in_path, "-") == 0) {
		in = stdin;
	} else {
		in = fopen(in_path, "rb");
		if (!in) {
			fprintf(stderr, "ws63flash sign: cannot open input '%s': %s\n",
				in_path, strerror(errno));
			return 1;
		}
	}

	if (strcmp(out_path, "-") == 0) {
		final_out = stdout;
		work_out = ws63_tmpfile();
	} else {
		if (ws63_same_file(in_path, out_path)) {
			fprintf(stderr,
				"ws63flash sign: refusing to overwrite the input file in place\n");
			goto cleanup;
		}
		work_out = fopen(out_path, "wb");
	}
	if (!work_out) {
		fprintf(stderr, "ws63flash sign: cannot open output '%s': %s\n",
			display_out, strerror(errno));
		goto cleanup;
	}

	ws63sign_init(&ctx);
	if (ws63_fwrite_all(ctx.buf, sizeof(ctx.buf), work_out) != 0) {
		fprintf(stderr, "ws63flash sign: write failed\n");
		goto cleanup;
	}
	while ((got = fread(buffer, 1, sizeof(buffer), in)) > 0) {
		if (ws63sign_feed(&ctx, buffer, got) != 0) {
			fprintf(stderr, "ws63flash sign: input is too large\n");
			goto cleanup;
		}
		if (ws63_fwrite_all(buffer, got, work_out) != 0) {
			fprintf(stderr, "ws63flash sign: write failed\n");
			goto cleanup;
		}
	}
	if (ferror(in)) {
		fprintf(stderr, "ws63flash sign: read failed\n");
		goto cleanup;
	}
	if (ws63sign_finalize(&ctx, &padding) != 0) {
		fprintf(stderr, "ws63flash sign: input is too large\n");
		goto cleanup;
	}
	if (padding != 0 && ws63_fwrite_all(zeros, padding, work_out) != 0) {
		fprintf(stderr, "ws63flash sign: write failed\n");
		goto cleanup;
	}
	if (ws63_fseek64(work_out, 0, SEEK_SET) != 0 ||
	    ws63_fwrite_all(ctx.buf, sizeof(ctx.buf), work_out) != 0) {
		fprintf(stderr, "ws63flash sign: cannot finalize output header\n");
		goto cleanup;
	}

	if (final_out) {
		if (fflush(work_out) != 0 ||
		    ws63_fseek64(work_out, 0, SEEK_SET) != 0) {
			fprintf(stderr, "ws63flash sign: cannot rewind temporary output\n");
			goto cleanup;
		}
		while ((got = fread(buffer, 1, sizeof(buffer), work_out)) > 0) {
			if (ws63_fwrite_all(buffer, got, final_out) != 0) {
				fprintf(stderr, "ws63flash sign: stdout write failed\n");
				goto cleanup;
			}
		}
		if (ferror(work_out) || fflush(final_out) != 0) {
			fprintf(stderr, "ws63flash sign: output write failed\n");
			goto cleanup;
		}
	} else if (fflush(work_out) != 0) {
		fprintf(stderr, "ws63flash sign: output write failed\n");
		goto cleanup;
	}

	result = 0;

cleanup:
	if (work_out && fclose(work_out) != 0 && result == 0) {
		fprintf(stderr, "ws63flash sign: closing output failed\n");
		result = 1;
	}
	if (in && in != stdin)
		fclose(in);
	return result;
}
