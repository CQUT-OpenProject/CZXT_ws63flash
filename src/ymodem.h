#ifndef WS63_YMODEM_H
#define WS63_YMODEM_H

#include "compat.h"
#include "serial.h"

#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static const unsigned short crc16_tbl[256]= {
	0x0000,0x1021,0x2042,0x3063,0x4084,0x50a5,0x60c6,0x70e7,
	0x8108,0x9129,0xa14a,0xb16b,0xc18c,0xd1ad,0xe1ce,0xf1ef,
	0x1231,0x0210,0x3273,0x2252,0x52b5,0x4294,0x72f7,0x62d6,
	0x9339,0x8318,0xb37b,0xa35a,0xd3bd,0xc39c,0xf3ff,0xe3de,
	0x2462,0x3443,0x0420,0x1401,0x64e6,0x74c7,0x44a4,0x5485,
	0xa56a,0xb54b,0x8528,0x9509,0xe5ee,0xf5cf,0xc5ac,0xd58d,
	0x3653,0x2672,0x1611,0x0630,0x76d7,0x66f6,0x5695,0x46b4,
	0xb75b,0xa77a,0x9719,0x8738,0xf7df,0xe7fe,0xd79d,0xc7bc,
	0x48c4,0x58e5,0x6886,0x78a7,0x0840,0x1861,0x2802,0x3823,
	0xc9cc,0xd9ed,0xe98e,0xf9af,0x8948,0x9969,0xa90a,0xb92b,
	0x5af5,0x4ad4,0x7ab7,0x6a96,0x1a71,0x0a50,0x3a33,0x2a12,
	0xdbfd,0xcbdc,0xfbbf,0xeb9e,0x9b79,0x8b58,0xbb3b,0xab1a,
	0x6ca6,0x7c87,0x4ce4,0x5cc5,0x2c22,0x3c03,0x0c60,0x1c41,
	0xedae,0xfd8f,0xcdec,0xddcd,0xad2a,0xbd0b,0x8d68,0x9d49,
	0x7e97,0x6eb6,0x5ed5,0x4ef4,0x3e13,0x2e32,0x1e51,0x0e70,
	0xff9f,0xefbe,0xdfdd,0xcffc,0xbf1b,0xaf3a,0x9f59,0x8f78,
	0x9188,0x81a9,0xb1ca,0xa1eb,0xd10c,0xc12d,0xf14e,0xe16f,
	0x1080,0x00a1,0x30c2,0x20e3,0x5004,0x4025,0x7046,0x6067,
	0x83b9,0x9398,0xa3fb,0xb3da,0xc33d,0xd31c,0xe37f,0xf35e,
	0x02b1,0x1290,0x22f3,0x32d2,0x4235,0x5214,0x6277,0x7256,
	0xb5ea,0xa5cb,0x95a8,0x8589,0xf56e,0xe54f,0xd52c,0xc50d,
	0x34e2,0x24c3,0x14a0,0x0481,0x7466,0x6447,0x5424,0x4405,
	0xa7db,0xb7fa,0x8799,0x97b8,0xe75f,0xf77e,0xc71d,0xd73c,
	0x26d3,0x36f2,0x0691,0x16b0,0x6657,0x7676,0x4615,0x5634,
	0xd94c,0xc96d,0xf90e,0xe92f,0x99c8,0x89e9,0xb98a,0xa9ab,
	0x5844,0x4865,0x7806,0x6827,0x18c0,0x08e1,0x3882,0x28a3,
	0xcb7d,0xdb5c,0xeb3f,0xfb1e,0x8bf9,0x9bd8,0xabbb,0xbb9a,
	0x4a75,0x5a54,0x6a37,0x7a16,0x0af1,0x1ad0,0x2ab3,0x3a92,
	0xfd2e,0xed0f,0xdd6c,0xcd4d,0xbdaa,0xad8b,0x9de8,0x8dc9,
	0x7c26,0x6c07,0x5c64,0x4c45,0x3ca2,0x2c83,0x1ce0,0x0cc1,
	0xef1f,0xff3e,0xcf5d,0xdf7c,0xaf9b,0xbfba,0x8fd9,0x9ff8,
	0x6e17,0x7e36,0x4e55,0x5e74,0x2e93,0x3eb2,0x0ed1,0x1ef0
};

static inline uint16_t crc16_xmodem(const void *ptr, size_t len)
{
	const uint8_t *buf = (const uint8_t *)ptr;
	uint16_t crc = 0;
	size_t counter;
	for (counter = 0; counter < len; ++counter)
		crc = (uint16_t)((crc << 8) ^ crc16_tbl[((crc >> 8) ^ buf[counter]) & 0xffu]);
	return crc;
}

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
