/* Feature-test macros must be set before any system header. */
#if defined(__linux__) && !defined(_FILE_OFFSET_BITS)
#define _FILE_OFFSET_BITS 64
#endif
#if defined(__linux__) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE 1
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE 1
#endif
#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef WS63_COMPAT_H
#define WS63_COMPAT_H

#if defined(HAVE_CONFIG_H)
#include <config.h>
#endif

#ifndef PACKAGE_NAME
#define PACKAGE_NAME "ws63flash"
#endif
#ifndef PACKAGE_VERSION
#define PACKAGE_VERSION "0.3.1-portable"
#endif
#ifndef PACKAGE_STRING
#define PACKAGE_STRING PACKAGE_NAME " " PACKAGE_VERSION
#endif
#ifndef PACKAGE_BUGREPORT
#define PACKAGE_BUGREPORT "https://github.com/goodspeed34/ws63flash/issues"
#endif

#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef EPROTO
#define EPROTO EIO
#endif
#ifndef EBADMSG
#define EBADMSG EIO
#endif
#ifndef ECANCELED
#define ECANCELED EIO
#endif
#ifndef EOVERFLOW
#define EOVERFLOW EINVAL
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#include <sys/stat.h>
#else
#include <sys/stat.h>
#include <unistd.h>

#if defined(__APPLE__) && !defined(HAVE_DECL_IOSSIOSPEED)
#define HAVE_DECL_IOSSIOSPEED 1
#endif
#endif

/* Byte-oriented helpers: never depend on host endianness or alignment. */
static inline uint16_t ws63_load_le16(const void *ptr)
{
	const uint8_t *p = (const uint8_t *)ptr;
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t ws63_load_le32(const void *ptr)
{
	const uint8_t *p = (const uint8_t *)ptr;
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void ws63_store_le16(void *ptr, uint16_t value)
{
	uint8_t *p = (uint8_t *)ptr;
	p[0] = (uint8_t)(value & 0xffu);
	p[1] = (uint8_t)((value >> 8) & 0xffu);
}

static inline void ws63_store_le32(void *ptr, uint32_t value)
{
	uint8_t *p = (uint8_t *)ptr;
	p[0] = (uint8_t)(value & 0xffu);
	p[1] = (uint8_t)((value >> 8) & 0xffu);
	p[2] = (uint8_t)((value >> 16) & 0xffu);
	p[3] = (uint8_t)((value >> 24) & 0xffu);
}

static inline uint16_t ws63_load_be16(const void *ptr)
{
	const uint8_t *p = (const uint8_t *)ptr;
	return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline void ws63_store_be16(void *ptr, uint16_t value)
{
	uint8_t *p = (uint8_t *)ptr;
	p[0] = (uint8_t)((value >> 8) & 0xffu);
	p[1] = (uint8_t)(value & 0xffu);
}

static inline uint64_t ws63_align_up_u64(uint64_t value, uint64_t alignment)
{
	if (alignment == 0 || (alignment & (alignment - 1)) != 0)
		return UINT64_MAX;
	if (value > UINT64_MAX - (alignment - 1))
		return UINT64_MAX;
	return (value + alignment - 1) & ~(alignment - 1);
}

static inline uint64_t ws63_now_ms(void)
{
#ifdef _WIN32
	LARGE_INTEGER frequency, counter;
	QueryPerformanceFrequency(&frequency);
	QueryPerformanceCounter(&counter);
	return (uint64_t)((counter.QuadPart * 1000ULL) /
			  (uint64_t)frequency.QuadPart);
#elif defined(CLOCK_MONOTONIC)
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
		return (uint64_t)ts.tv_sec * 1000ULL +
		       (uint64_t)ts.tv_nsec / 1000000ULL;
	return 0;
#else
	return (uint64_t)time(NULL) * 1000ULL;
#endif
}

static inline void ws63_sleep_ms(unsigned int milliseconds)
{
#ifdef _WIN32
	Sleep(milliseconds);
#else
	struct timespec req;
	req.tv_sec = (time_t)(milliseconds / 1000u);
	req.tv_nsec = (long)((milliseconds % 1000u) * 1000000u);
	while (nanosleep(&req, &req) < 0 && errno == EINTR)
		;
#endif
}

static inline const char *ws63_basename(const char *path)
{
	const char *base = path;
	const char *p;
	if (!path)
		return "";
	for (p = path; *p; ++p) {
		if (*p == '/' || *p == '\\')
			base = p + 1;
	}
	return base;
}

static inline const void *ws63_memmem(const void *haystack, size_t haystack_len,
				      const void *needle, size_t needle_len)
{
	const uint8_t *h = (const uint8_t *)haystack;
	const uint8_t *n = (const uint8_t *)needle;
	size_t i;
	if (!haystack || !needle)
		return NULL;
	if (needle_len == 0)
		return haystack;
	if (haystack_len < needle_len)
		return NULL;
	for (i = 0; i <= haystack_len - needle_len; ++i) {
		if (h[i] == n[0] && memcmp(h + i, n, needle_len) == 0)
			return h + i;
	}
	return NULL;
}

static inline int ws63_same_file(const char *a, const char *b)
{
	if (!a || !b)
		return 0;
	if (strcmp(a, b) == 0)
		return 1;
#ifdef _WIN32
	{
		HANDLE ha = CreateFileA(a, 0, FILE_SHARE_READ | FILE_SHARE_WRITE |
					FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
					FILE_FLAG_BACKUP_SEMANTICS, NULL);
		HANDLE hb;
		BY_HANDLE_FILE_INFORMATION ia, ib;
		int same = 0;
		if (ha == INVALID_HANDLE_VALUE)
			return 0;
		hb = CreateFileA(b, 0, FILE_SHARE_READ | FILE_SHARE_WRITE |
				 FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
				 FILE_FLAG_BACKUP_SEMANTICS, NULL);
		if (hb != INVALID_HANDLE_VALUE) {
			if (GetFileInformationByHandle(ha, &ia) &&
			    GetFileInformationByHandle(hb, &ib)) {
				same = ia.dwVolumeSerialNumber == ib.dwVolumeSerialNumber &&
				       ia.nFileIndexHigh == ib.nFileIndexHigh &&
				       ia.nFileIndexLow == ib.nFileIndexLow;
			}
			CloseHandle(hb);
		}
		CloseHandle(ha);
		return same;
	}
#else
	{
		struct stat sa, sb;
		if (stat(a, &sa) != 0 || stat(b, &sb) != 0)
			return 0;
		return sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
	}
#endif
}

static inline int ws63_file_size(const char *path, uint64_t *size_out)
{
#ifdef _WIN32
	struct _stat64 st;
	if (_stat64(path, &st) != 0)
		return -errno;
	if ((st.st_mode & _S_IFREG) == 0 || st.st_size < 0)
		return -EINVAL;
	*size_out = (uint64_t)st.st_size;
#else
	struct stat st;
	if (stat(path, &st) != 0)
		return -errno;
	if (!S_ISREG(st.st_mode) || st.st_size < 0)
		return -EINVAL;
	*size_out = (uint64_t)st.st_size;
#endif
	return 0;
}

static inline void ws63_binary_stdio(void)
{
#ifdef _WIN32
	(void)_setmode(_fileno(stdin), _O_BINARY);
	(void)_setmode(_fileno(stdout), _O_BINARY);
	(void)_setmode(_fileno(stderr), _O_BINARY);
#endif
}

static inline FILE *ws63_tmpfile(void)
{
	FILE *f = NULL;
#ifdef _MSC_VER
	if (tmpfile_s(&f) != 0)
		return NULL;
#else
	f = tmpfile();
#endif
	if (!f)
		return NULL;
#ifdef _WIN32
	(void)_setmode(_fileno(f), _O_BINARY);
#endif
	return f;
}

static inline uint64_t ws63_deadline_after_ms(uint64_t now, uint64_t timeout_ms)
{
	if (now > UINT64_MAX - timeout_ms)
		return UINT64_MAX;
	return now + timeout_ms;
}

static inline int ws63_fseek64(FILE *stream, uint64_t offset, int whence)
{
#ifdef _WIN32
	return _fseeki64(stream, (__int64)offset, whence);
#elif defined(_FILE_OFFSET_BITS) && _FILE_OFFSET_BITS == 64
	return fseeko(stream, (off_t)offset, whence);
#else
	if (offset > (uint64_t)LONG_MAX && whence == SEEK_SET)
		return -1;
	return fseek(stream, (long)offset, whence);
#endif
}

static inline int64_t ws63_ftell64(FILE *stream)
{
#ifdef _WIN32
	return (int64_t)_ftelli64(stream);
#elif defined(_FILE_OFFSET_BITS) && _FILE_OFFSET_BITS == 64
	return (int64_t)ftello(stream);
#else
	return (int64_t)ftell(stream);
#endif
}

static inline int ws63_fwrite_all(const void *buf, size_t len, FILE *out)
{
	const uint8_t *p = (const uint8_t *)buf;
	while (len > 0) {
		size_t wrote = fwrite(p, 1, len, out);
		if (wrote == 0)
			return -EIO;
		p += wrote;
		len -= wrote;
	}
	return 0;
}

/* Copy exactly length bytes from a seekable input. EOF is an error. */
static inline int ws63_copy_exact(FILE *in, FILE *out, uint64_t offset,
				  uint64_t length)
{
	uint8_t buffer[16384];
	uint64_t remaining = length;
	if (!in || !out)
		return -EINVAL;
	if (ws63_fseek64(in, offset, SEEK_SET) != 0)
		return -EIO;
	while (remaining > 0) {
		size_t chunk = remaining > sizeof(buffer) ? sizeof(buffer) :
						       (size_t)remaining;
		size_t got = fread(buffer, 1, chunk, in);
		if (got != chunk)
			return -EIO;
		if (ws63_fwrite_all(buffer, got, out) != 0)
			return -EIO;
		remaining -= got;
	}
	return 0;
}

#endif /* WS63_COMPAT_H */

