#ifndef WS63_YMODEM_H
#define WS63_YMODEM_H

#include "platform/compat.h"
#include "protocol/crc16.h"
#include "platform/serial.h"

#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>


#define YMODEM_C_TIMEOUT_MS 5000u
#define YMODEM_ACK_TIMEOUT_MS 1500u
#define YMODEM_XMIT_TIMEOUT_MS 10000u

#define SOH 0x01
#define STX 0x02
#define EOT 0x04
#define ACK 0x06
#define NAK 0x15
#define CAN 0x18
#define YMODEM_C 'C'

static inline int ymodem_wait_ack(ws63_port_t *port, int *timed_out)
{
	uint64_t deadline = ws63_deadline_after_ms(ws63_now_ms(), YMODEM_ACK_TIMEOUT_MS);
	uint8_t cc;
	*timed_out = 0;

	while (ws63_now_ms() < deadline) {
		int ret = uart_read(port, &cc, 1);
		if (ret < 0)
			return ret;
		if (ret == 0)
			continue;
		if (cc == ACK)
			return 0;
		if (cc == NAK)
			return -EAGAIN;
		if (cc == CAN)
			return -ECANCELED;
	}
	*timed_out = 1;
	return -EAGAIN;
}

static inline int ymodem_blk_timed_xmit(ws63_port_t *port, const uint8_t *blk, size_t len)
{
	uint64_t overall = ws63_deadline_after_ms(ws63_now_ms(), YMODEM_XMIT_TIMEOUT_MS);
	int ret;
	for (;;) {
		int timed_out = 0;
		if (ws63_now_ms() >= overall)
			return -ETIMEDOUT;
		ret = uart_write_all(port, blk, len);
		if (ret < 0)
			return ret;
		ret = ymodem_wait_ack(port, &timed_out);
		if (ret == 0)
			return 0;
		if (ret != -EAGAIN)
			return ret;
		if (ws63_now_ms() >= overall)
			return -ETIMEDOUT;
	}
}

static inline int ymodem_xfer(ws63_port_t *port, FILE *f, const char *fn,
			      uint64_t len, int verbose)
{
	uint8_t blkbuf[1029];
	uint8_t cc;
	size_t total_blk, i_blk;
	size_t last_blk;
	size_t wrote_bytes = 0;
	size_t fn_len;
	uint64_t deadline;
	int ret;

	if (!port || !f || !fn || len == 0 || len > UINT32_MAX)
		return -EINVAL;
	total_blk = (len + 1023u) / 1024u;
	last_blk = len % 1024u;
	if (last_blk == 0)
		last_blk = 1024u;

	if (verbose)
		fprintf(stderr, "< ");
	deadline = ws63_deadline_after_ms(ws63_now_ms(), YMODEM_C_TIMEOUT_MS);
	for (;;) {
		if (ws63_now_ms() >= deadline) {
			fprintf(stderr, "\nTimed out waiting for YMODEM receiver\n");
			return -ETIMEDOUT;
		}
		ret = uart_read(port, &cc, 1);
		if (ret < 0)
			return ret;
		if (ret > 0 && cc == YMODEM_C)
			break;
		if (verbose && ret > 0 && isprint(cc))
			fputc(cc, stderr);
	}
	if (verbose)
		fprintf(stderr, "\n");

	fprintf(stderr, "Xfer %s (0x%llx B, %llu BLK) 0%%", fn,
	       (unsigned long long)len, (unsigned long long)total_blk);
	fflush(stderr);

	/* Block 0: file name, NUL, hex size in the remaining 128 bytes. */
	memset(blkbuf, 0, sizeof(blkbuf));
	blkbuf[0] = SOH;
	blkbuf[1] = 0x00;
	blkbuf[2] = 0xff;
	fn_len = strlen(fn);
	if (fn_len > 116u)
		fn_len = 116u;
	memcpy(blkbuf + 3, fn, fn_len);
	blkbuf[3 + fn_len] = 0;
	snprintf((char *)blkbuf + 3 + fn_len + 1u, 128u - fn_len - 1u,
		 "0x%llx", (unsigned long long)len);
	ws63_store_be16(blkbuf + 131, crc16_xmodem(blkbuf + 3, 128));
	ret = ymodem_blk_timed_xmit(port, blkbuf, 133);
	if (ret < 0) {
		fprintf(stderr, "\nYMODEM header transfer failed: %s\n", strerror(-ret));
		return ret;
	}

	i_blk = 1;
	while (i_blk <= total_blk) {
		size_t rlen = (i_blk == total_blk) ? last_blk : 1024u;
		size_t got;
		memset(blkbuf, 0, sizeof(blkbuf));
		blkbuf[0] = STX;
		blkbuf[1] = (uint8_t)(i_blk & 0xffu);
		blkbuf[2] = (uint8_t)(0xffu - blkbuf[1]);

		got = fread(blkbuf + 3, 1, rlen, f);
		if (got != rlen) {
			fprintf(stderr, "\nInput ended early: wanted 0x%llx bytes, got 0x%llx\n",
				(unsigned long long)rlen, (unsigned long long)got);
			return -EIO;
		}
		ws63_store_be16(blkbuf + 1027, crc16_xmodem(blkbuf + 3, 1024));
		ret = ymodem_blk_timed_xmit(port, blkbuf, 1029);
		if (ret < 0) {
			fprintf(stderr, "\nYMODEM block %llu failed: %s\n",
				(unsigned long long)i_blk, strerror(-ret));
			return ret;
		}
		wrote_bytes += rlen;
		fprintf(stderr, "\rXfer %s (0x%llx B, %llu BLK) %llu%%", fn,
		       (unsigned long long)len, (unsigned long long)total_blk,
		       (unsigned long long)((uint64_t)wrote_bytes * 100u / len));
		fflush(stderr);
		++i_blk;
	}

	/* EOT, retransmitted on NAK/timeout until the receiver acknowledges it. */
	{
		uint8_t eot = EOT;
		uint64_t overall = ws63_deadline_after_ms(ws63_now_ms(), YMODEM_XMIT_TIMEOUT_MS);
		for (;;) {
			int timed_out = 0;
			if (ws63_now_ms() >= overall)
				return -ETIMEDOUT;
			ret = uart_write_all(port, &eot, 1);
			if (ret < 0)
				return ret;
			ret = ymodem_wait_ack(port, &timed_out);
			if (ret == 0)
				break;
			if (ret != -EAGAIN)
				return ret;
			if (ws63_now_ms() >= overall)
				return -ETIMEDOUT;
		}
	}

	/* Zero-length YMODEM header ends the batch. */
	memset(blkbuf, 0, sizeof(blkbuf));
	blkbuf[0] = SOH;
	blkbuf[1] = 0x00;
	blkbuf[2] = 0xff;
	ws63_store_be16(blkbuf + 131, crc16_xmodem(blkbuf + 3, 128));
	ret = ymodem_blk_timed_xmit(port, blkbuf, 133);
	if (ret < 0)
		return ret;

	fputc('\n', stderr);
	return 0;
}

#endif /* WS63_YMODEM_H */
