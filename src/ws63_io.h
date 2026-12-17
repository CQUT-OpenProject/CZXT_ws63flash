#ifndef WS63_IO_H
#define WS63_IO_H

#include "compat.h"
#include "serial.h"
#include "ws63defs.h"
#include "ymodem.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define WS63_ACK_TYPE 0xE1u
#define WS63_ACK_SUCCESS 0x5Au
#define WS63_ACK_FAILURE 0xA5u
#define WS63_ACK_SUCCESS_DETAIL 0xA5u
#define WS63_WAIT_ACK_DEFAULT_MS 5000u
#define WS63_WAIT_ERASE_ACK_MS 180000u
#define WS63_WAIT_FINAL_ACK_MS 30000u

struct ws63_rx_frame {
	uint8_t type;
	size_t payload_len;
	uint8_t payload[WS63_FRAME_MAX_SIZE - WS63_FRAME_HEADER_SIZE -
		      WS63_FRAME_TRAILER_SIZE];
};

static inline size_t ws63_encode_frame(void *out, size_t out_cap, uint8_t type,
				       const void *payload, size_t payload_len)
{
	uint8_t *buf = (uint8_t *)out;
	size_t total;
	uint16_t crc;

	if (!out || payload_len > sizeof(((struct cmddef *)0)->dat))
		return 0;
	total = WS63_FRAME_HEADER_SIZE + payload_len + WS63_FRAME_TRAILER_SIZE;
	if (total > out_cap || total > WS63_FRAME_MAX_SIZE)
		return 0;

	ws63_store_le32(buf, WS63_FRAME_MAGIC);
	ws63_store_le16(buf + 4, (uint16_t)total);
	buf[6] = type;
	buf[7] = (uint8_t)~type;
	if (payload_len != 0)
		memcpy(buf + WS63_FRAME_HEADER_SIZE, payload, payload_len);
	crc = crc16_xmodem(buf, total - WS63_FRAME_TRAILER_SIZE);
	ws63_store_le16(buf + total - WS63_FRAME_TRAILER_SIZE, crc);
	return total;
}

static inline int ws63_decode_frame(const uint8_t *buf, size_t len,
				    struct ws63_rx_frame *frame)
{
	uint16_t size;
	uint16_t expected_crc;
	uint16_t actual_crc;
	size_t payload_len;

	if (!buf || !frame || len < WS63_FRAME_HEADER_SIZE +
					    WS63_FRAME_TRAILER_SIZE)
		return -EBADMSG;
	if (ws63_load_le32(buf) != WS63_FRAME_MAGIC)
		return -EBADMSG;
	size = ws63_load_le16(buf + 4);
	if (size < WS63_FRAME_HEADER_SIZE + WS63_FRAME_TRAILER_SIZE ||
	    size > WS63_FRAME_MAX_SIZE || (size_t)size != len)
		return -EBADMSG;
	if (buf[7] != (uint8_t)~buf[6])
		return -EBADMSG;
	expected_crc = ws63_load_le16(buf + size - 2u);
	actual_crc = crc16_xmodem(buf, size - 2u);
	if (actual_crc != expected_crc)
		return -EBADMSG;

	payload_len = (size_t)size - WS63_FRAME_HEADER_SIZE -
		      WS63_FRAME_TRAILER_SIZE;
	frame->type = buf[6];
	frame->payload_len = payload_len;
	if (payload_len != 0)
		memcpy(frame->payload, buf + WS63_FRAME_HEADER_SIZE, payload_len);
	return 0;
}

static inline void ws63_print_serial_log(const uint8_t *buf, size_t len,
					 int verbose)
{
	size_t i;
	if (verbose < 1)
		return;
	for (i = 0; i < len; ++i) {
		if (buf[i] == '\n' || buf[i] == '\r' || buf[i] == '\t' ||
		    (buf[i] >= 0x20u && buf[i] <= 0x7eu))
			fputc(buf[i], stdout);
		else if (verbose > 1)
			printf("\\x%02x", (unsigned)buf[i]);
	}
	fflush(stdout);
}

static inline int ws63_send_cmddef(ws63_port_t *port,
				   const struct cmddef *cmddef, int verbose)
{
	uint8_t buf[WS63_FRAME_MAX_SIZE];
	size_t total;
	int ret;

	if (!port || !cmddef)
		return -EINVAL;
	total = ws63_encode_frame(buf, sizeof(buf), cmddef->cmd,
				  cmddef->dat, cmddef->len);
	if (total == 0)
		return -EMSGSIZE;
	ret = uart_write_all(port, buf, total);
	if (ret < 0)
		return ret;
	if (verbose > 1) {
		size_t i;
		printf("> ");
		for (i = 0; i < total; ++i)
			printf("%02x ", buf[i]);
		putchar('\n');
		fflush(stdout);
	}
	return 0;
}

/*
 * Read one validated SEBOOT frame. Bytes outside a frame are treated as device
 * log text and ignored (shown only in verbose mode). Bad headers or bad CRC
 * discard one byte and resynchronize instead of accepting a corrupt frame.
 */
static inline int ws63_wait_frame(ws63_port_t *port, int expected_type,
				  uint32_t timeout_ms,
				  struct ws63_rx_frame *out, int verbose)
{
	static const uint8_t magic[4] = { 0xef, 0xbe, 0xad, 0xde };
	uint8_t buf[WS63_FRAME_MAX_SIZE];
	size_t have = 0;
	uint64_t deadline = ws63_deadline_after_ms(ws63_now_ms(), timeout_ms);

	if (!port || !out)
		return -EINVAL;

	for (;;) {
		int ret;
		uint64_t now;

		for (;;) {
			const uint8_t *found;
			size_t offset;
			uint16_t frame_size;

			if (have < sizeof(magic))
				break;
			found = (const uint8_t *)ws63_memmem(buf, have, magic,
							     sizeof(magic));
			if (!found) {
				size_t keep = sizeof(magic) - 1u;
				size_t discard = have - keep;
				ws63_print_serial_log(buf, discard, verbose);
				memmove(buf, buf + discard, keep);
				have = keep;
				break;
			}
			offset = (size_t)(found - buf);
			if (offset != 0) {
				ws63_print_serial_log(buf, offset, verbose);
				memmove(buf, buf + offset, have - offset);
				have -= offset;
			}
			if (have < WS63_FRAME_HEADER_SIZE)
				break;
			frame_size = ws63_load_le16(buf + 4);
			if (frame_size < WS63_FRAME_HEADER_SIZE +
					  WS63_FRAME_TRAILER_SIZE ||
			    frame_size > WS63_FRAME_MAX_SIZE) {
				memmove(buf, buf + 1, --have);
				continue;
			}
			if (have < frame_size)
				break;
			ret = ws63_decode_frame(buf, frame_size, out);
			if (ret == 0) {
				memmove(buf, buf + frame_size, have - frame_size);
				have -= frame_size;
				if (expected_type < 0 || out->type == expected_type)
					return 0;
				if (verbose > 1)
					fprintf(stderr,
						"Warning: ignored unexpected frame type 0x%02x\n",
						(unsigned)out->type);
				continue;
			}
			memmove(buf, buf + 1, --have);
		}

		now = ws63_now_ms();
		if (now >= deadline)
			return -ETIMEDOUT;
		if (have == sizeof(buf)) {
			memmove(buf, buf + 1, --have);
			continue;
		}
		ret = uart_read(port, buf + have, 1);
		if (ret < 0)
			return ret;
		if (ret > 0)
			have += (size_t)ret;
	}
}

static inline uint64_t ws63_remaining_ms(uint64_t deadline)
{
	uint64_t now = ws63_now_ms();
	return now >= deadline ? 0 : deadline - now;
}

/*
 * Validate a bootloader ACK. Normal loader_ack() frames carry result followed
 * by ~result. The ROM/loader handshake ACK helper uses 0x00 as its second byte
 * (encryption flag), so 0x5A 0x00 is accepted as well. The CRC already covers
 * both payload bytes.
 */
static inline int ws63_wait_ack(ws63_port_t *port, int verbose,
				uint32_t timeout_ms)
{
	struct ws63_rx_frame frame;
	int ret = ws63_wait_frame(port, WS63_ACK_TYPE, timeout_ms, &frame,
				  verbose);
	if (ret < 0)
		return ret;
	if (frame.payload_len != 2)
		return -EPROTO;
	if (frame.payload[0] == WS63_ACK_FAILURE)
		return -EIO;
	if (frame.payload[0] != WS63_ACK_SUCCESS)
		return -EPROTO;
	if (frame.payload[1] != WS63_ACK_SUCCESS_DETAIL &&
	    frame.payload[1] != 0x00u)
		return -EPROTO;
	return 0;
}

#endif /* WS63_IO_H */
