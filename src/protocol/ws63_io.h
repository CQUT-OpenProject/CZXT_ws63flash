#ifndef WS63_IO_H
#define WS63_IO_H

#include "platform/compat.h"
#include "protocol/crc16.h"
#include "platform/serial.h"
#include "protocol/ws63defs.h"
#include "protocol/ymodem.h"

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

/* Persistent stream parser state. Keeping partial frames across calls avoids
 * losing an ACK when a polling interval expires mid-frame. */
struct ws63_frame_reader {
	uint8_t buf[WS63_FRAME_MAX_SIZE];
	size_t have;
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
			fputc(buf[i], stderr);
		else if (verbose > 1)
			fprintf(stderr, "\\x%02x", (unsigned)buf[i]);
	}
	fflush(stderr);
}

static inline void ws63_frame_reader_init(struct ws63_frame_reader *reader)
{
	if (reader) {
		reader->have = 0;
		memset(reader->buf, 0, sizeof(reader->buf));
	}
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
		fprintf(stderr, "> ");
		for (i = 0; i < total; ++i)
			fprintf(stderr, "%02x ", buf[i]);
		fputc('\n', stderr);
		fflush(stderr);
	}
	return 0;
}

/* Extract one complete frame from buffered stream bytes. Returns 1 if a frame
 * matching expected_type (or any frame when expected_type < 0) was produced,
 * 0 if more bytes are needed, or a negative error code. */
static inline int ws63_frame_reader_extract(struct ws63_frame_reader *reader,
					    int expected_type,
					    struct ws63_rx_frame *out,
					    int verbose)
{
	static const uint8_t magic[4] = { 0xef, 0xbe, 0xad, 0xde };

	if (!reader || !out)
		return -EINVAL;

	for (;;) {
		const uint8_t *found;
		size_t offset;
		uint16_t frame_size;
		int ret;

		if (reader->have < sizeof(magic))
			return 0;
		found = (const uint8_t *)ws63_memmem(reader->buf, reader->have,
						     magic, sizeof(magic));
		if (!found) {
			size_t keep = sizeof(magic) - 1u;
			size_t discard = reader->have - keep;
			ws63_print_serial_log(reader->buf, discard, verbose);
			memmove(reader->buf, reader->buf + discard, keep);
			reader->have = keep;
			return 0;
		}
		offset = (size_t)(found - reader->buf);
		if (offset != 0) {
			ws63_print_serial_log(reader->buf, offset, verbose);
			memmove(reader->buf, reader->buf + offset,
				reader->have - offset);
			reader->have -= offset;
		}
		if (reader->have < WS63_FRAME_HEADER_SIZE)
			return 0;
		frame_size = ws63_load_le16(reader->buf + 4);
		if (frame_size < WS63_FRAME_HEADER_SIZE +
				  WS63_FRAME_TRAILER_SIZE ||
		    frame_size > WS63_FRAME_MAX_SIZE) {
			memmove(reader->buf, reader->buf + 1, --reader->have);
			continue;
		}
		if (reader->have < frame_size)
			return 0;
		ret = ws63_decode_frame(reader->buf, frame_size, out);
		if (ret == 0) {
			memmove(reader->buf, reader->buf + frame_size,
				reader->have - frame_size);
			reader->have -= frame_size;
			if (expected_type < 0 || out->type == expected_type)
				return 1;
			if (verbose > 1)
				fprintf(stderr,
					"Warning: ignored unexpected frame type 0x%02x\n",
					(unsigned)out->type);
			continue;
		}
		memmove(reader->buf, reader->buf + 1, --reader->have);
	}
}

static inline int ws63_wait_frame_reader(ws63_port_t *port,
					 struct ws63_frame_reader *reader,
					 int expected_type, uint32_t timeout_ms,
					 struct ws63_rx_frame *out, int verbose)
{
	uint64_t deadline = ws63_deadline_after_ms(ws63_now_ms(), timeout_ms);

	if (!port || !reader || !out)
		return -EINVAL;

	for (;;) {
		int ret = ws63_frame_reader_extract(reader, expected_type, out,
						    verbose);
		if (ret > 0)
			return 0;
		if (ret < 0)
			return ret;
		if (ws63_now_ms() >= deadline)
			return -ETIMEDOUT;
		if (reader->have == sizeof(reader->buf)) {
			memmove(reader->buf, reader->buf + 1, --reader->have);
			continue;
		}
		ret = uart_read(port, reader->buf + reader->have, 1);
		if (ret < 0)
			return ret;
		if (ret > 0)
			reader->have += (size_t)ret;
	}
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
	struct ws63_frame_reader reader;
	ws63_frame_reader_init(&reader);
	return ws63_wait_frame_reader(port, &reader, expected_type, timeout_ms,
				      out, verbose);
}

enum ws63_ack_kind {
	WS63_ACK_BOOTLOADER,
	WS63_ACK_HANDSHAKE,
};

static inline int ws63_validate_ack_frame(const struct ws63_rx_frame *frame,
					  enum ws63_ack_kind kind)
{
	if (!frame || frame->payload_len != 2)
		return -EPROTO;
	if (frame->payload[0] == WS63_ACK_FAILURE)
		return -EIO;
	if (frame->payload[0] != WS63_ACK_SUCCESS)
		return -EPROTO;
	if (frame->payload[1] == WS63_ACK_SUCCESS_DETAIL)
		return 0;
	/*
	 * The ROM handshake helper represents its encryption flag as 0x00.
	 * Keep that tolerance scoped to the handshake instead of accepting it
	 * as a completed erase, image write, or reset acknowledgement.
	 */
	if (kind == WS63_ACK_HANDSHAKE && frame->payload[1] == 0x00u)
		return 0;
	return -EPROTO;
}

/* Validate a normal bootloader ACK: result followed by ~result. */
static inline int ws63_wait_ack(ws63_port_t *port, int verbose,
				uint32_t timeout_ms)
{
	struct ws63_rx_frame frame;
	struct ws63_frame_reader reader;
	int ret;

	ws63_frame_reader_init(&reader);
	ret = ws63_wait_frame_reader(port, &reader, WS63_ACK_TYPE, timeout_ms,
				     &frame, verbose);
	if (ret < 0)
		return ret;
	return ws63_validate_ack_frame(&frame, WS63_ACK_BOOTLOADER);
}

/*
 * Repeatedly transmit a command (normally the boot handshake) at a fixed
 * interval while continuously reading for an ACK. H3863 boards have only a
 * reset key, so the host must keep handshake frames arriving during the short
 * ROM boot window instead of leaving a 500 ms silent gap.
 */
static inline int ws63_wait_ack_repeating(ws63_port_t *port,
					  const struct cmddef *cmddef,
					  uint32_t interval_ms,
					  uint32_t timeout_ms, int verbose)
{
	struct ws63_frame_reader reader;
	struct ws63_rx_frame frame;
	uint8_t tx_buf[WS63_FRAME_MAX_SIZE];
	size_t tx_len;
	uint64_t deadline;
	uint64_t next_send;
	int logged_tx = 0;

	if (!port || !cmddef || interval_ms == 0)
		return -EINVAL;
	tx_len = ws63_encode_frame(tx_buf, sizeof(tx_buf), cmddef->cmd,
				   cmddef->dat, cmddef->len);
	if (tx_len == 0)
		return -EMSGSIZE;

	ws63_frame_reader_init(&reader);
	deadline = ws63_deadline_after_ms(ws63_now_ms(), timeout_ms);
	next_send = ws63_now_ms();

	for (;;) {
		uint64_t now = ws63_now_ms();
		uint64_t wait_until;
		uint32_t wait_ms;
		int ret;

		if (now >= deadline)
			return -ETIMEDOUT;
		if (now >= next_send) {
			ret = uart_write_all(port, tx_buf, tx_len);
			if (ret < 0)
				return ret;
			if (verbose > 1 && !logged_tx) {
				size_t i;
				fprintf(stderr, "> ");
				for (i = 0; i < tx_len; ++i)
					fprintf(stderr, "%02x ", tx_buf[i]);
				fputc('\n', stderr);
				fflush(stderr);
				logged_tx = 1;
			}
			next_send = ws63_deadline_after_ms(now, interval_ms);
		}
		now = ws63_now_ms();
		wait_until = next_send < deadline ? next_send : deadline;
		wait_ms = now >= wait_until ? 0u :
			  (uint32_t)(wait_until - now);
		if (wait_ms == 0)
			continue;
		ret = ws63_wait_frame_reader(port, &reader, WS63_ACK_TYPE,
					     wait_ms, &frame, verbose);
		if (ret == 0)
			return ws63_validate_ack_frame(&frame, WS63_ACK_HANDSHAKE);
		if (ret != -ETIMEDOUT)
			return ret;
	}
}

#endif /* WS63_IO_H */
