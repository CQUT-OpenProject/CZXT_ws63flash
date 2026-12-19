#ifndef WS63_DEFS_H
#define WS63_DEFS_H

#include "platform/compat.h"

#include <stddef.h>
#include <stdint.h>

struct wobj {
	char *name;
	uint64_t length;
	uint64_t addr;
};

/*
 * WS63 ROM/loader frame:
 *   EF BE AD DE | size LE16 | type | ~type | payload | CRC16/XMODEM LE16
 * size covers the complete frame including the trailing CRC.
 */
#define WS63_FRAME_MAGIC 0xdeadbeefu
#define WS63_FRAME_HEADER_SIZE 8u
#define WS63_FRAME_TRAILER_SIZE 2u
#define WS63_FRAME_MAX_SIZE 2048u

struct cmddef {
	uint8_t cmd;
	size_t len;
	uint8_t dat[1024];
};

enum WS63_CMDTOKEN {
	CMD_HANDSHAKE = 0,
	CMD_SETBAUDR,
	CMD_DOWNLOADI,
	CMD_RST,
	CMD_END,
};

static const struct cmddef WS63E_FLASHINFO[CMD_END] = {
	{ 0xf0, 8, { 0x00, 0xc2, 0x01, 0x00, 0x08, 0x01, 0x00, 0x00 } },
	{ 0x5a, 8, { 0x00, 0x10, 0x0e, 0x00, 0x08, 0x01, 0x00, 0x00 } },
	{ 0xd2, 14, { 0x00, 0x00, 0x00, 0x00,
		      0x00, 0x00, 0x00, 0x00,
		      0xff, 0xff, 0xff, 0xff,
		      0x00, 0xff } },
	{ 0x87, 2, { 0x00, 0x00 } }
};

#endif /* WS63_DEFS_H */
