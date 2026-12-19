#include "platform/compat.h"
#include "firmware/fwpkg.h"
#include "firmware/flash_plan.h"
#include "protocol/ws63_io.h"
#include "crypto/ws63sign.h"
#include "protocol/ymodem.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "CHECK failed at %s:%d: %s\n", \
			__FILE__, __LINE__, #cond); \
		return 1; \
	} \
} while (0)

/* ---- Minimal byte-stream UART stub for tests ---- */
static uint8_t rx_queue[65536];
static size_t rx_pos;
static size_t rx_len;

static uint8_t ymodem_expected[4096];
static size_t ymodem_expected_len;
static uint8_t ymodem_got[4096];
static size_t ymodem_got_len;
static int ymodem_header_count;
static int ymodem_data_blocks;
static int ymodem_nak_sent;
static int stub_write_error;
static uint8_t last_tx_packet[1029];
static size_t last_tx_len;
static int handshake_writes;
static int handshake_ack_after;

static void rx_reset(void)
{
	rx_pos = 0;
	rx_len = 0;
}

static void rx_push(const void *data, size_t len)
{
	if (rx_len + len > sizeof(rx_queue)) {
		fprintf(stderr, "test RX queue overflow\n");
		exit(2);
	}
	memcpy(rx_queue + rx_len, data, len);
	rx_len += len;
}

void uart_port_init(ws63_port_t *port)
{
	memset(port, 0, sizeof(*port));
	port->is_open = 0;
}

int uart_read(ws63_port_t *port, void *buf, size_t len)
{
	(void)port;
	if (rx_pos >= rx_len || len == 0)
		return 0;
	*(uint8_t *)buf = rx_queue[rx_pos++];
	return 1;
}

int uart_write_all(ws63_port_t *port, const void *buf, size_t len)
{
	const uint8_t *p = (const uint8_t *)buf;
	(void)port;
	if (stub_write_error)
		return -EIO;
	if (len > sizeof(last_tx_packet))
		return -EINVAL;
	memcpy(last_tx_packet, p, len);
	last_tx_len = len;

	if (len == 18 && p[0] == 0xef && p[1] == 0xbe &&
	    p[2] == 0xad && p[3] == 0xde && p[6] == 0xf0 && p[7] == 0x0f) {
		handshake_writes++;
		if (handshake_ack_after > 0 &&
		    handshake_writes >= handshake_ack_after) {
			uint8_t ack[16];
			uint8_t payload[2] = { 0x5a, 0x00 };
			size_t n = ws63_encode_frame(ack, sizeof(ack), 0xe1,
						     payload, 2);
			rx_push(ack, n);
		}
		return 0;
	}

	if (len == 1 && p[0] == EOT) {
		uint8_t reply[2] = { ACK, YMODEM_C };
		rx_push(reply, sizeof(reply));
		return 0;
	}
	if (len == 133 &&
	    (p[0] == SOH && p[1] == 0 && p[2] == 0xff)) {
		uint16_t crc = ws63_load_be16(p + 131);
		if (crc != crc16_xmodem(p + 3, 128))
			return -EIO;
		if (p[3] == '\0') {
			uint8_t ack = ACK;
			ymodem_header_count++;
			rx_push(&ack, 1);
			/* A bootloader ACK may immediately follow the YMODEM ACK. */
			{
				uint8_t frame[12], ok[] = { 0x5a, 0xa5 };
				size_t n = ws63_encode_frame(frame, sizeof(frame),
							    WS63_ACK_TYPE, ok, sizeof(ok));
				rx_push(frame, n);
			}
		} else {
			char expected_size[32];
			snprintf(expected_size, sizeof(expected_size), "0x%llx",
				 (unsigned long long)ymodem_expected_len);
			if (strcmp((const char *)p + 3, "test.bin") != 0 ||
			    strcmp((const char *)p + 3 + strlen("test.bin") + 1,
				   expected_size) != 0)
				return -EINVAL;
			{
				uint8_t ack = ACK;
				ymodem_header_count++;
				rx_push(&ack, 1);
			}
		}
		return 0;
	}
	if (len == 1029 && p[0] == STX && p[1] != 0 &&
	    (uint8_t)(p[1] + p[2]) == 0xff) {
		size_t i;
		uint16_t crc = ws63_load_be16(p + 1027);
		if (crc != crc16_xmodem(p + 3, 1024))
			return -EIO;
		if (p[1] == 1 && !ymodem_nak_sent) {
			uint8_t nak = NAK;
			ymodem_nak_sent = 1;
			rx_push(&nak, 1);
			return 0;
		}
		ymodem_data_blocks++;
		for (i = 0; i < 1024 && ymodem_got_len < sizeof(ymodem_got); ++i)
			ymodem_got[ymodem_got_len++] = p[3 + i];
		{
			uint8_t ack = ACK;
			rx_push(&ack, 1);
		}
		return 0;
	}
	return -EINVAL;
}

static int test_crc_and_frame(void)
{
	static const uint8_t magic[4] = { 0xef, 0xbe, 0xad, 0xde };
	uint8_t raw[64];
	uint8_t payload[2] = { 0x5a, 0xa5 };
	struct ws63_rx_frame frame;
	size_t n;

	CHECK(crc16_xmodem("123456789", 9) == 0x31c3);
	n = ws63_encode_frame(raw, sizeof(raw), 0xe1, payload, 2);
	CHECK(n == 12);
	CHECK(memcmp(raw, magic, 4) == 0);
	CHECK(ws63_load_le16(raw + 4) == 12);
	CHECK(raw[6] == 0xe1 && raw[7] == 0x1e);
	CHECK(ws63_load_le16(raw + 10) == crc16_xmodem(raw, 10));
	CHECK(ws63_decode_frame(raw, n, &frame) == 0);
	CHECK(frame.type == 0xe1 && frame.payload_len == 2);
	CHECK(memcmp(frame.payload, payload, 2) == 0);

	raw[9] ^= 1;
	CHECK(ws63_decode_frame(raw, n, &frame) != 0);
	raw[9] ^= 1;
	raw[7] ^= 1;
	CHECK(ws63_decode_frame(raw, n, &frame) != 0);

	/* BurnTool.exe 0x47ACDA, and whole erase reconstructed from
	 * 0x4E37D0 / 0x4161BC with an independently calculated CRC. */
	{
		static const uint8_t hello[] = {
			0xef, 0xbe, 0xad, 0xde, 0x12, 0, 0xf0, 0x0f,
			0, 0xc2, 1, 0, 8, 1, 0, 0, 0xe0, 0x64
		};
		static const uint8_t erase[] = {
			0xef, 0xbe, 0xad, 0xde, 0x18, 0, 0xd2, 0x2d,
			0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 0xff, 0xff,
			0, 0xff, 0xa2, 0xe6
		};
		const struct cmddef *cmd = &WS63E_FLASHINFO[CMD_HANDSHAKE];
		n = ws63_encode_frame(raw, sizeof(raw), cmd->cmd, cmd->dat, cmd->len);
		CHECK(n == sizeof(hello) && memcmp(raw, hello, n) == 0);
		cmd = &WS63E_FLASHINFO[CMD_DOWNLOADI];
		n = ws63_encode_frame(raw, sizeof(raw), cmd->cmd, cmd->dat, cmd->len);
		CHECK(n == sizeof(erase) && memcmp(raw, erase, n) == 0);
	}
	return 0;
}

static int test_flash_plan(void)
{
	struct flash_plan plan;
	char error[256];

	flash_plan_init(&plan);
	CHECK(flash_plan_add_reserved(&plan, 0x200800u, 0x100u) == 0);
	CHECK(flash_plan_add_reserved(&plan, 0xfffffff0u, 0x20u) == -EOVERFLOW);
	CHECK(flash_plan_add(&plan, "payload", "payload.bin", 64, 0x200000u, 0x780u,
			     0, 0, error, sizeof(error)) == 0);
	CHECK(plan.item_count == 1 && plan.items[0].end == 0x200780u);
	CHECK(flash_plan_add(&plan, "overlap", "overlap.bin", 128, 0x200000u, 1u,
			     0, 0, error, sizeof(error)) == -EEXIST);
	CHECK(flash_plan_add(&plan, "extra", "extra.bin", 128, 0x200800u, 1u,
			     0, 0, error, sizeof(error)) == -EEXIST);
	CHECK(strstr(error, "protected") != NULL);
	CHECK(flash_plan_add(&plan, "extra", "extra.bin", 128, 0x200400u, 1u,
			     0, 0, error, sizeof(error)) == -EEXIST);
	CHECK(strstr(error, "another image") != NULL);
	CHECK(flash_plan_add(&plan, "chip", NULL, 0, 0, 0, UINT32_MAX,
			     1, error, sizeof(error)) == -EACCES);
	CHECK(strstr(error, "first position") != NULL);

	flash_plan_init(&plan);
	CHECK(flash_plan_add(&plan, "chip", NULL, 0, 0, 0, UINT32_MAX,
			     0, error, sizeof(error)) == -EACCES);
	CHECK(flash_plan_add(&plan, "chip", NULL, 0, 0, 0, UINT32_MAX,
			     1, error, sizeof(error)) == 0);
	CHECK(plan.chip && plan.item_count == 1);
	return 0;
}

static int test_fwpkg_rules(void)
{
	struct fwpkg_header h;
	uint8_t raw[FWPKG_HEADER_SIZE];
	struct fwpkg_bin_info bin;
	uint32_t erase = 0;

	memset(&h, 0, sizeof(h));
	h.mgc = FWPKG_MAGIC;
	h.crc = 0x1234;
	h.cnt = 7;
	h.len = 0x11223344;
	fwpkg_store_header(&h, raw);
	CHECK(raw[0] == 0xdf && raw[1] == 0xad && raw[2] == 0xbe && raw[3] == 0xef);
	CHECK(raw[8] == 0x44 && raw[9] == 0x33 && raw[10] == 0x22 && raw[11] == 0x11);
	memset(&h, 0, sizeof(h));
	fwpkg_parse_header(raw, &h);
	CHECK(h.mgc == FWPKG_MAGIC && h.crc == 0x1234 && h.cnt == 7 &&
	      h.len == 0x11223344u);

	memset(&bin, 0, sizeof(bin));
	bin.type_2 = 1;
	bin.length = 0x780;
	bin.burn_addr = 0x200000;
	bin.burn_size = 0x780;
	CHECK(fwpkg_erase_size_for_bin(&bin, &erase) == 0 && erase == 0x1000);
	bin.length = 0x1000;
	bin.burn_size = 0x4000;
	CHECK(fwpkg_erase_size_for_bin(&bin, &erase) == 0 && erase == 0x4000);
	bin.burn_size = 0;
	CHECK(fwpkg_erase_size_for_bin(&bin, &erase) == 0 && erase == 0);
	bin.burn_size = UINT32_MAX;
	CHECK(fwpkg_erase_size_for_bin(&bin, &erase) == 0 && erase == UINT32_MAX);
	bin.burn_size = 0x400;
	CHECK(fwpkg_erase_size_for_bin(&bin, &erase) != 0);
	bin.burn_addr = 0;
	bin.burn_size = 0xf0ffffffu;
	CHECK(fwpkg_erase_size_for_bin(&bin, &erase) == -ENOTSUP);
	bin.burn_addr = 0xfffff001u;
	bin.burn_size = 0;
	CHECK(fwpkg_erase_size_for_bin(&bin, &erase) == -EOVERFLOW);
	bin.burn_size = UINT32_MAX;
	CHECK(fwpkg_erase_size_for_bin(&bin, &erase) == -EOVERFLOW);
	/* The payload fits, but rounding its erase range crosses 4 GiB. */
	bin.length = bin.burn_size = 1;
	CHECK(fwpkg_erase_size_for_bin(&bin, &erase) == -EOVERFLOW);
	bin.burn_addr = 0xfffff000u;
	CHECK(fwpkg_erase_size_for_bin(&bin, &erase) == 0 && erase == 4096);
	CHECK(fwpkg_erase_size_for_length(0x12dbc0, &erase) == 0 && erase == 0x12e000);
	CHECK(fwpkg_erase_size_for_length(0x1000, &erase) == 0 && erase == 0x1000);
	CHECK(fwpkg_erase_size_for_length(0, &erase) != 0);
	return 0;
}

static int test_package_preflight(void)
{
	struct fwpkg_header h = {0};
	struct fwpkg_bin_info bin = {0};
	uint8_t table[FWPKG_HEADER_SIZE + 2 * FWPKG_BIN_INFO_SIZE + 2] = {0};
	FILE *f = ws63_tmpfile();
	struct fwpkg_bin_info *bins;

	CHECK(f != NULL);
	h.cnt = 2;
	h.len = sizeof(table);
	bin.type_2 = 1;
	bin.offset = sizeof(table) - 2;
	bin.length = bin.burn_size = 1;
	strcpy(bin.name, "first");
	fwpkg_store_bin_info(&bin, table + FWPKG_HEADER_SIZE);
	strcpy(bin.name, "second");
	bin.offset++;
	bin.burn_addr = 0xfffff001u;
	fwpkg_store_bin_info(&bin, table + FWPKG_HEADER_SIZE + FWPKG_BIN_INFO_SIZE);
	CHECK(ws63_fwrite_all(table, sizeof(table), f) == 0);
	CHECK(fwpkg_read_bin_infos(f, &h) == NULL);
	bin.burn_addr--;
	fwpkg_store_bin_info(&bin, table + FWPKG_HEADER_SIZE + FWPKG_BIN_INFO_SIZE);
	rewind(f);
	CHECK(ws63_fwrite_all(table, sizeof(table), f) == 0);
	bins = fwpkg_read_bin_infos(f, &h);
	CHECK(bins != NULL);
	free(bins);
	fclose(f);
	return 0;
}

static int test_ack_stream(void)
{
	uint8_t raw[64];
	uint8_t good[2] = { 0x5a, 0xa5 };
	uint8_t rom[2] = { 0x5a, 0x00 };
	uint8_t bad[2] = { 0x00, 0x00 };
	uint8_t fail[2] = { 0xa5, 0x5a };
	uint8_t badcrc[12];
	ws63_port_t port;
	size_t n;

	uart_port_init(&port);
	rx_reset();
	rx_push("boot log\r\n", 10);
	n = ws63_encode_frame(raw, sizeof(raw), 0x12, good, 2);
	CHECK(n == 12);
	rx_push(raw, n);
	n = ws63_encode_frame(raw, sizeof(raw), 0xe1, good, 2);
	CHECK(n == 12);
	rx_push(raw, n);
	CHECK(ws63_wait_ack(&port, 0, 1000) == 0);

	/* The empty-detail handshake ACK is scoped to the ROM handshake. */
	rx_reset();
	n = ws63_encode_frame(raw, sizeof(raw), 0xe1, rom, 2);
	CHECK(n == 12);
	rx_push(raw, n);
	CHECK(ws63_wait_ack(&port, 0, 1000) == -EPROTO);
	CHECK(ws63_validate_ack_frame(&(struct ws63_rx_frame){
		.type = WS63_ACK_TYPE, .payload_len = 2, .payload = {0x5a, 0x00}},
		WS63_ACK_HANDSHAKE) == 0);

	rx_reset();
	n = ws63_encode_frame(raw, sizeof(raw), 0xe1, fail, 2);
	CHECK(n == 12);
	rx_push(raw, n);
	CHECK(ws63_wait_ack(&port, 0, 1000) == -EIO);

	rx_reset();
	n = ws63_encode_frame(raw, sizeof(raw), 0xe1, bad, 2);
	CHECK(n == 12);
	rx_push(raw, n);
	CHECK(ws63_wait_ack(&port, 0, 1000) == -EPROTO);

	/* Corrupt frame followed by a valid ACK must resynchronize. */
	rx_reset();
	n = ws63_encode_frame(raw, sizeof(raw), 0xe1, fail, 2);
	CHECK(n == 12);
	memcpy(badcrc, raw, n);
	badcrc[8] ^= 1;
	rx_push(badcrc, n);
	n = ws63_encode_frame(raw, sizeof(raw), 0xe1, good, 2);
	rx_push(raw, n);
	CHECK(ws63_wait_ack(&port, 0, 1000) == 0);

	/* Silence times out instead of succeeding. */
	rx_reset();
	CHECK(ws63_wait_ack(&port, 0, 2) == -ETIMEDOUT);
	return 0;
}

static int test_repeating_and_reader(void)
{
	struct cmddef cmd = WS63E_FLASHINFO[CMD_HANDSHAKE];
	struct ws63_frame_reader reader;
	struct ws63_rx_frame frame;
	ws63_port_t port;
	uint8_t ack[16];
	uint8_t payload[2] = { 0x5a, 0xa5 };
	size_t n;

	uart_port_init(&port);
	rx_reset();
	handshake_writes = 0;
	handshake_ack_after = 3;
	CHECK(ws63_wait_ack_repeating(&port, &cmd, 1u, 500u, 0) == 0);
	CHECK(handshake_writes >= 3);

	handshake_ack_after = 0;
	handshake_writes = 0;
	rx_reset();
	CHECK(ws63_wait_ack_repeating(&port, &cmd, 1u, 5u, 0) == -ETIMEDOUT);
	CHECK(handshake_writes >= 1);

	/* A timeout in the middle of a frame must not discard partial bytes. */
	rx_reset();
	n = ws63_encode_frame(ack, sizeof(ack), 0xe1, payload, 2);
	CHECK(n == 12);
	rx_push(ack, 6);
	ws63_frame_reader_init(&reader);
	CHECK(ws63_wait_frame_reader(&port, &reader, WS63_ACK_TYPE, 2u,
				     &frame, 0) == -ETIMEDOUT);
	CHECK(reader.have == 6);
	rx_push(ack + 6, n - 6);
	CHECK(ws63_wait_frame_reader(&port, &reader, WS63_ACK_TYPE, 100u,
				     &frame, 0) == 0);
	CHECK(frame.type == 0xe1 && frame.payload_len == 2);
	CHECK(memcmp(frame.payload, payload, 2) == 0);
	return 0;
}
static int test_ymodem(void)
{
	FILE *f;
	uint8_t packet_c[1] = { YMODEM_C };
	int ret;
	size_t i;
	ws63_port_t port;

	uart_port_init(&port);
	for (i = 0; i < sizeof(ymodem_expected); ++i)
		ymodem_expected[i] = (uint8_t)(i * 37u + 11u);
	ymodem_expected_len = 2050;
	f = ws63_tmpfile();
	CHECK(f != NULL);
	CHECK(ws63_fwrite_all(ymodem_expected, ymodem_expected_len, f) == 0);
	CHECK(fflush(f) == 0 && ws63_fseek64(f, 0, SEEK_SET) == 0);

	ymodem_got_len = 0;
	ymodem_header_count = 0;
	ymodem_data_blocks = 0;
	ymodem_nak_sent = 0;
	stub_write_error = 0;
	rx_reset();
	rx_push(packet_c, 1);
	ret = ymodem_xfer(&port, f, "test.bin", ymodem_expected_len, 0);
	fclose(f);
	CHECK(ret == 0);
	CHECK(ws63_wait_ack(&port, 0, 100u) == 0);
	CHECK(ymodem_header_count == 2);
	CHECK(ymodem_data_blocks == 3);
	CHECK(ymodem_got_len == 3072); /* padded YMODEM payload blocks */
	CHECK(memcmp(ymodem_got, ymodem_expected, ymodem_expected_len) == 0);
	for (i = ymodem_expected_len; i < ymodem_got_len; ++i)
		CHECK(ymodem_got[i] == 0);

	/* Write errors must propagate rather than loop forever. */
	f = ws63_tmpfile();
	CHECK(f != NULL);
	CHECK(ws63_fwrite_all("abc", 3, f) == 0);
	CHECK(fflush(f) == 0 && ws63_fseek64(f, 0, SEEK_SET) == 0);
	rx_reset();
	rx_push(packet_c, 1);
	stub_write_error = 1;
	ret = ymodem_xfer(&port, f, "x.bin", 3, 0);
	fclose(f);
	stub_write_error = 0;
	CHECK(ret == -EIO);
	return 0;
}

static int test_sha256_and_signer(void)
{
	const uint8_t expected_abc[32] = {
		0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,
		0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
		0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,
		0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad
	};
	struct ws63_sha256_ctx sha;
	uint8_t digest[32];
	struct ws63sign_ctx ctx;
	uint8_t data[37];
	uint32_t code_len;
	size_t padding;
	size_t last_length = 0;
	size_t i;
	const size_t lengths[] = { 0, 1, 15, 16, 17, 31, 37 };

	ws63_sha256_init(&sha);
	ws63_sha256_update("abc", 3, &sha);
	ws63_sha256_final(&sha, digest);
	CHECK(memcmp(digest, expected_abc, 32) == 0);

	for (i = 0; i < sizeof(lengths) / sizeof(lengths[0]); ++i) {
		size_t n = lengths[i];
		size_t j;
		uint8_t zeros[16] = { 0 };
		uint8_t expected_hash[32];
		size_t aligned = (n + 15u) & ~(size_t)15u;
		for (j = 0; j < n; ++j)
			data[j] = (uint8_t)(0xa0u + j);
		ws63sign_init(&ctx);
		CHECK(ws63sign_feed(&ctx, data, n) == 0);
		CHECK(ws63sign_finalize(&ctx, &padding) == 0);
		CHECK(padding == aligned - n);
		CHECK(ctx.len == aligned);
		code_len = ws63_load_le32(ctx.buf + 0x100 + 36);
		CHECK(code_len == aligned);
		CHECK(ws63_load_le32(ctx.buf + 0x100 + 72) == FLASH_NO_ENCRY_FLAG);

		ws63_sha256_init(&sha);
		ws63_sha256_update(data, n, &sha);
		if (padding != 0)
			ws63_sha256_update(zeros, padding, &sha);
		ws63_sha256_final(&sha, expected_hash);
		CHECK(memcmp(ctx.buf + 0x100 + 40, expected_hash, 32) == 0);
		last_length = n;
	}

	CHECK(last_length == 37);
	CHECK(ws63_load_le32(ctx.buf + 0) == ROOTPUBK_KEY_AREA_IID);
	CHECK(ws63_load_le32(ctx.buf + 8) == 0x100);
	CHECK(ws63_load_le32(ctx.buf + 0x100) == CODEINFO_KEY_AREA_IID);
	return 0;
}

int main(void)
{
	CHECK(test_crc_and_frame() == 0);
	CHECK(test_flash_plan() == 0);
	CHECK(test_fwpkg_rules() == 0);
	CHECK(test_package_preflight() == 0);
	CHECK(test_ack_stream() == 0);
	CHECK(test_repeating_and_reader() == 0);
	CHECK(test_ymodem() == 0);
	CHECK(test_sha256_and_signer() == 0);
	printf("all core tests passed\n");
	return 0;
}
