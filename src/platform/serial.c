#include "platform/serial.h"
#include "platform/baud.h"

#include <ctype.h>
#include <limits.h>

void uart_port_init(ws63_port_t *port)
{
	memset(port, 0, sizeof(*port));
#ifdef _WIN32
	port->handle = INVALID_HANDLE_VALUE;
#else
	port->fd = -1;
#endif
}

int uart_baud_supported(int baud)
{
	size_t i;
	if (baud <= 0)
		return 0;
	for (i = 0; i < AVAIL_BAUD_N; ++i) {
		if (avail_baud_tbl[i] == baud)
			return 1;
	}
#if defined(_WIN32)
	/* Win32 DCB accepts arbitrary numeric baud rates. */
	return baud <= 4000000;
#elif defined(__APPLE__) && defined(HAVE_DECL_IOSSIOSPEED) && HAVE_DECL_IOSSIOSPEED
	return 1;
#else
	return 0;
#endif
}

void uart_print_bauds(FILE *stream)
{
	size_t i;
	for (i = 0; i < AVAIL_BAUD_N; ++i)
		fprintf(stream, "%s%d", i ? " " : "", avail_baud_tbl[i]);
	fputc('\n', stream);
}

#ifdef _WIN32

static int win32_configure_port(ws63_port_t *port, int baud)
{
	DCB dcb;
	COMMTIMEOUTS timeouts;

	memset(&dcb, 0, sizeof(dcb));
	dcb.DCBlength = sizeof(dcb);
	if (!GetCommState(port->handle, &dcb))
		return -EIO;

	dcb.BaudRate = (DWORD)baud;
	dcb.ByteSize = 8;
	dcb.Parity = NOPARITY;
	dcb.StopBits = ONESTOPBIT;
	dcb.fBinary = TRUE;
	dcb.fParity = FALSE;
	dcb.fOutxCtsFlow = FALSE;
	dcb.fOutxDsrFlow = FALSE;
	dcb.fDtrControl = DTR_CONTROL_DISABLE;
	dcb.fDsrSensitivity = FALSE;
	dcb.fOutX = FALSE;
	dcb.fInX = FALSE;
	dcb.fErrorChar = FALSE;
	dcb.fNull = FALSE;
	dcb.fRtsControl = RTS_CONTROL_DISABLE;
	dcb.fAbortOnError = FALSE;

	if (!SetCommState(port->handle, &dcb))
		return -EIO;

	memset(&timeouts, 0, sizeof(timeouts));
	/* Return available bytes immediately; otherwise poll every 10 ms. */
	timeouts.ReadIntervalTimeout = MAXDWORD;
	timeouts.ReadTotalTimeoutMultiplier = MAXDWORD;
	timeouts.ReadTotalTimeoutConstant = 10;
	timeouts.WriteTotalTimeoutMultiplier = 0;
	timeouts.WriteTotalTimeoutConstant = 5000;
	if (!SetCommTimeouts(port->handle, &timeouts))
		return -EIO;

	return 0;
}

int uart_open(ws63_port_t *port, const char *ttydev, int baud)
{
	char winpath[512];

	if (baud <= 0)
		return -EINVAL;

	if (!port->is_open) {
		if (!ttydev || !*ttydev)
			return -EINVAL;
		if (strncmp(ttydev, "\\\\.\\", 4) == 0)
			snprintf(winpath, sizeof(winpath), "%s", ttydev);
		else
			snprintf(winpath, sizeof(winpath), "\\\\.\\%s", ttydev);
		port->handle = CreateFileA(winpath, GENERIC_READ | GENERIC_WRITE,
					   0, NULL, OPEN_EXISTING, 0, NULL);
		if (port->handle == INVALID_HANDLE_VALUE)
			return -EIO;
		port->is_open = 1;
	}

	if (win32_configure_port(port, baud) != 0) {
		uart_close(port);
		return -EIO;
	}
	port->baud = baud;
	return 0;
}

int uart_read(ws63_port_t *port, void *buf, size_t len)
{
	DWORD got = 0;
	if (!port->is_open)
		return -EBADF;
	if (len == 0)
		return 0;
	if (!ReadFile(port->handle, buf, (DWORD)len, &got, NULL))
		return -EIO;
	return (int)got;
}

int uart_write_all(ws63_port_t *port, const void *buf, size_t len)
{
	const uint8_t *p = (const uint8_t *)buf;
	size_t sent = 0;
	if (!port->is_open)
		return -EBADF;
	while (sent < len) {
		DWORD wrote = 0;
		DWORD chunk = (DWORD)((len - sent) > 65536u ? 65536u : (len - sent));
		if (!WriteFile(port->handle, p + sent, chunk, &wrote, NULL))
			return -EIO;
		if (wrote == 0)
			return -EIO;
		sent += wrote;
	}
	return 0;
}

void uart_close(ws63_port_t *port)
{
	if (port->is_open && port->handle != INVALID_HANDLE_VALUE)
		CloseHandle(port->handle);
	port->handle = INVALID_HANDLE_VALUE;
	port->is_open = 0;
	port->baud = 0;
}

#else /* POSIX */

#include <fcntl.h>
#include <termios.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <strings.h>
#if defined(__APPLE__) && defined(HAVE_DECL_IOSSIOSPEED) && HAVE_DECL_IOSSIOSPEED
#include <IOKit/serial/ioss.h>
#endif

static int posix_speed_for_baud(int baud, speed_t *speed_out)
{
	switch (baud) {
#ifdef B115200
	case 115200: *speed_out = B115200; return 1;
#endif
#ifdef B230400
	case 230400: *speed_out = B230400; return 1;
#endif
#ifdef B460800
	case 460800: *speed_out = B460800; return 1;
#endif
#ifdef B500000
	case 500000: *speed_out = B500000; return 1;
#endif
#ifdef B576000
	case 576000: *speed_out = B576000; return 1;
#endif
#ifdef B921600
	case 921600: *speed_out = B921600; return 1;
#endif
#ifdef B1000000
	case 1000000: *speed_out = B1000000; return 1;
#endif
#ifdef B1152000
	case 1152000: *speed_out = B1152000; return 1;
#endif
#ifdef B1500000
	case 1500000: *speed_out = B1500000; return 1;
#endif
#ifdef B2000000
	case 2000000: *speed_out = B2000000; return 1;
#endif
	default: return 0;
	}
}

int uart_open(ws63_port_t *port, const char *ttydev, int baud)
{
	struct termios tty;
	speed_t speed = B115200;
	int found = 0;
#ifdef __CYGWIN__
	char cygpath[32];
#endif

	if (baud <= 0)
		return -EINVAL;

	if (!port->is_open) {
		const char *open_path = ttydev;
		if (!open_path || !*open_path)
			return -EINVAL;
#ifdef __CYGWIN__
		if (strncasecmp(open_path, "COM", 3) == 0) {
			int num = atoi(open_path + 3);
			if (num <= 0)
				return -EINVAL;
			snprintf(cygpath, sizeof(cygpath), "/dev/ttyS%d", num - 1);
			open_path = cygpath;
		}
#endif
		port->fd = open(open_path, O_RDWR | O_NOCTTY);
		if (port->fd < 0)
			return -errno;
		port->is_open = 1;
	}

	if (tcgetattr(port->fd, &tty) < 0) {
		int err = errno;
		uart_close(port);
		return -err;
	}

	found = posix_speed_for_baud(baud, &speed);
#if !(defined(__APPLE__) && defined(HAVE_DECL_IOSSIOSPEED) && HAVE_DECL_IOSSIOSPEED)
	if (!found) {
		uart_close(port);
		return -EINVAL;
	}
#endif

	cfsetospeed(&tty, speed);
	cfsetispeed(&tty, speed);

	tty.c_iflag &= ~(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL |
			 IXON | IXOFF | IXANY);
	tty.c_oflag &= ~OPOST;
	tty.c_lflag &= ~(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
	tty.c_cflag &= ~(CSIZE | PARENB | PARODD | CSTOPB);
#ifdef CRTSCTS
	tty.c_cflag &= ~CRTSCTS;
#endif
	tty.c_cflag |= CS8 | CLOCAL | CREAD;
	tty.c_cc[VMIN] = 0;
	tty.c_cc[VTIME] = 0;

	if (tcsetattr(port->fd, TCSANOW, &tty) < 0) {
		int err = errno;
		uart_close(port);
		return -err;
	}

#if defined(__APPLE__) && defined(HAVE_DECL_IOSSIOSPEED) && HAVE_DECL_IOSSIOSPEED
	if (!found) {
		speed_t custom = (speed_t)baud;
		if (ioctl(port->fd, IOSSIOSPEED, &custom) < 0) {
			int err = errno;
			uart_close(port);
			return -err;
		}
	}
#endif

	port->baud = baud;
	return 0;
}

int uart_read(ws63_port_t *port, void *buf, size_t len)
{
	fd_set fds;
	struct timeval timeout;
	int ready;
	ssize_t ret;

	if (!port->is_open)
		return -EBADF;
	if (len == 0)
		return 0;

	for (;;) {
		FD_ZERO(&fds);
		FD_SET(port->fd, &fds);
		timeout.tv_sec = 0;
		timeout.tv_usec = 10000;
		ready = select(port->fd + 1, &fds, NULL, NULL, &timeout);
		if (ready >= 0)
			break;
		if (errno != EINTR)
			return -errno;
	}
	if (ready == 0)
		return 0;

	do {
		ret = read(port->fd, buf, len);
	} while (ret < 0 && errno == EINTR);
	if (ret < 0)
		return -errno;
	return (int)ret;
}

int uart_write_all(ws63_port_t *port, const void *buf, size_t len)
{
	const uint8_t *p = (const uint8_t *)buf;
	size_t sent = 0;
	if (!port->is_open)
		return -EBADF;
	while (sent < len) {
		ssize_t wrote;
		do {
			wrote = write(port->fd, p + sent, len - sent);
		} while (wrote < 0 && errno == EINTR);
		if (wrote < 0)
			return -errno;
		if (wrote == 0)
			return -EIO;
		sent += (size_t)wrote;
	}
	return 0;
}

void uart_close(ws63_port_t *port)
{
	if (port->is_open && port->fd >= 0)
		close(port->fd);
	port->fd = -1;
	port->is_open = 0;
	port->baud = 0;
}

#endif /* _WIN32 */
