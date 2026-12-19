#ifndef WS63_BAUD_H
#define WS63_BAUD_H

#include "platform/compat.h"

static const int avail_baud_tbl[] = {
	115200, 230400, 460800, 500000, 576000, 921600,
	1000000, 1152000, 1500000, 2000000
};

/* BurnTool_H3863's WS63 profile defaults to 1,000,000 baud. */
#define WS63_DEFAULT_BAUD 1000000

#define AVAIL_BAUD_N (sizeof(avail_baud_tbl) / sizeof(avail_baud_tbl[0]))

#endif /* WS63_BAUD_H */
