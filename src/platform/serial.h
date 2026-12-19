#ifndef WS63_SERIAL_H
#define WS63_SERIAL_H

#include "platform/compat.h"

#ifdef _WIN32
typedef struct ws63_port {
	HANDLE handle;
	int baud;
	int is_open;
} ws63_port_t;
#else
typedef struct ws63_port {
	int fd;
	int baud;
	int is_open;
} ws63_port_t;
#endif

void uart_port_init(ws63_port_t *port);
int uart_baud_supported(int baud);
void uart_print_bauds(FILE *stream);
int uart_open(ws63_port_t *port, const char *ttydev, int baud);
int uart_read(ws63_port_t *port, void *buf, size_t len);
int uart_write_all(ws63_port_t *port, const void *buf, size_t len);
void uart_close(ws63_port_t *port);

#endif /* WS63_SERIAL_H */
