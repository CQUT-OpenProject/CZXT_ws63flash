#include "firmware/fwpkg.h"
#include "commands.h"
#include "crypto/sha256_min.h"
#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

void json_string(const char *s)
{
	putchar('"');
	while (*s) {
		unsigned char c = (unsigned char)*s++;
		if (c < 32 || c >= 127 || c == '"' || c == '\\')
			printf("\\u%04x", (unsigned)c);
		else
			putchar(c);
	}
	putchar('"');
}

struct usb_info {
	char vid[8], pid[8], serial[256], product[256];
};
#ifdef __linux__
static void attribute(const char *dir, const char *name, char *out, size_t len)
{
	char path[1024];
	snprintf(path, sizeof path, "%s/%s", dir, name);
	FILE *f = fopen(path, "r");
	if (f) {
		if (fgets(out, (int)len, f))
			out[strcspn(out, "\r\n")] = 0;
		fclose(f);
	}
}
static void usb_info(const char *path, struct usb_info *u)
{
	char dir[768];
	snprintf(dir, sizeof dir, "/sys/class/tty/%s/device", path + 5);
	for (int i = 0; i < 5; i++) {
		attribute(dir, "idVendor", u->vid, sizeof u->vid);
		if (*u->vid) {
			attribute(dir, "idProduct", u->pid, sizeof u->pid);
			attribute(dir, "serial", u->serial, sizeof u->serial);
			attribute(dir, "product", u->product, sizeof u->product);
			break;
		}
		strcat(dir, "/..");
	}
}
#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/serial/IOSerialKeys.h>
static void property(io_object_t obj, CFStringRef key, char *out, size_t len)
{
	CFTypeRef value = IORegistryEntrySearchCFProperty(
	    obj, kIOServicePlane, key, kCFAllocatorDefault,
	    kIORegistryIterateRecursively | kIORegistryIterateParents);
	if (!value)
		return;
	if (CFGetTypeID(value) == CFNumberGetTypeID()) {
		int n;
		if (CFNumberGetValue(value, kCFNumberIntType, &n))
			snprintf(out, len, "%04x", (unsigned)n);
	} else if (CFGetTypeID(value) == CFStringGetTypeID())
		CFStringGetCString(value, out, len, kCFStringEncodingUTF8);
	CFRelease(value);
}
static void usb_info(const char *path, struct usb_info *u)
{
	io_iterator_t it;
	if (IOServiceGetMatchingServices(0, IOServiceMatching(kIOSerialBSDServiceValue), &it) !=
	    KERN_SUCCESS)
		return;
	io_object_t obj;
	while ((obj = IOIteratorNext(it))) {
		char device[512] = {0};
		property(obj, CFSTR(kIOCalloutDeviceKey), device, sizeof device);
		if (!strcmp(path, device)) {
			property(obj, CFSTR("idVendor"), u->vid, sizeof u->vid);
			property(obj, CFSTR("idProduct"), u->pid, sizeof u->pid);
			property(obj, CFSTR("USB Serial Number"), u->serial, sizeof u->serial);
			property(obj, CFSTR("USB Product Name"), u->product, sizeof u->product);
		}
		IOObjectRelease(obj);
	}
	IOObjectRelease(it);
}
#elif defined(_WIN32)
#include <setupapi.h>
static void usb_info(const char *path, struct usb_info *u)
{
	HDEVINFO set = SetupDiGetClassDevsA(NULL, "USB", NULL, DIGCF_PRESENT | DIGCF_ALLCLASSES);
	if (set == INVALID_HANDLE_VALUE)
		return;
	SP_DEVINFO_DATA data = {0};
	data.cbSize = sizeof data;
	for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &data); i++) {
		HKEY key =
		    SetupDiOpenDevRegKey(set, &data, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
		if (key == INVALID_HANDLE_VALUE)
			continue;
		char port[64] = {0}, id[512];
		DWORD len = sizeof port - 1;
		LONG status = RegQueryValueExA(key, "PortName", NULL, NULL, (BYTE *)port, &len);
		RegCloseKey(key);
		if (status != ERROR_SUCCESS || strcmp(path, port))
			continue;
		SetupDiGetDeviceRegistryPropertyA(set, &data, SPDRP_FRIENDLYNAME, NULL,
						  (BYTE *)u->product, sizeof u->product - 1, NULL);
		if (SetupDiGetDeviceInstanceIdA(set, &data, id, sizeof id, NULL)) {
			unsigned v, p;
			if (sscanf(id, "USB\\VID_%4x&PID_%4x", &v, &p) == 2) {
				snprintf(u->vid, sizeof u->vid, "%04x", v);
				snprintf(u->pid, sizeof u->pid, "%04x", p);
			}
			char *serial = strrchr(id, '\\');
			if (serial && !strchr(serial, '&'))
				snprintf(u->serial, sizeof u->serial, "%s", serial + 1);
		}
		break;
	}
	SetupDiDestroyDeviceInfoList(set);
}
#else
static void usb_info(const char *path, struct usb_info *u)
{
	(void)path;
	(void)u;
}
#endif
static void port_entry(const char *path, int json, int *count)
{
	struct usb_info u = {0};
	usb_info(path, &u);
	if (json) {
		if ((*count)++)
			putchar(',');
		printf("{\"port\":");
		json_string(path);
		printf(",\"vid\":");
		json_string(u.vid);
		printf(",\"pid\":");
		json_string(u.pid);
		printf(",\"serial\":");
		json_string(u.serial);
		printf(",\"product\":");
		json_string(u.product);
		putchar('}');
	} else
		printf("%s\t%s:%s\t%s\t%s\n", path, u.vid, u.pid, u.product, u.serial);
}
int list_ports(int json)
{
	int count = 0;
	if (json)
		putchar('[');
#ifdef _WIN32
	for (int i = 1; i <= 4096; i++) {
		char port[16], target[1024];
		snprintf(port, sizeof port, "COM%d", i);
		if (QueryDosDeviceA(port, target, sizeof target))
			port_entry(port, json, &count);
	}
#else
	DIR *dir = opendir("/dev");
	if (!dir) {
		perror("/dev");
		return 1;
	}
	struct dirent *ent;
	while ((ent = readdir(dir))) {
		const char *s = ent->d_name;
		if (!strncmp(s, "cu.", 3) || !strncmp(s, "ttyUSB", 6) || !strncmp(s, "ttyACM", 6) ||
		    !strncmp(s, "ttyS", 4)) {
			char path[512];
			snprintf(path, sizeof path, "/dev/%s", s);
			port_entry(path, json, &count);
		}
	}
	closedir(dir);
#endif
	if (json)
		puts("]");
	return 0;
}

static int extract_one(FILE *fw, const struct fwpkg_bin_info *b, const char *dir)
{
	char path[4096];
	if (!*b->name || b->name[0] == '.' ||
	    strspn(b->name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") !=
		strlen(b->name)) {
		fprintf(stderr, "Unsafe image name\n");
		return 1;
	}
	int n = snprintf(path, sizeof path, "%s/%s", dir, b->name);
	if (n < 0 || (size_t)n >= sizeof path) {
		fprintf(stderr, "Output path too long\n");
		return 1;
	}
	FILE *out = fopen(path, "wbx");
	if (!out) {
		perror(path);
		return 1;
	}
	int rc = ws63_copy_exact(fw, out, b->offset, b->length);
	if (fclose(out) || rc) {
		remove(path);
		fprintf(stderr, "Cannot extract %s\n", path);
		return 1;
	}
	return 0;
}

static int describe(FILE *fw, const struct fwpkg_bin_info *b, int json)
{
	struct ws63_sha256_ctx ctx;
	unsigned char data[8192], hash[32];
	uint32_t erase = 0;
	if (b->type_2 == 1 && fwpkg_erase_size_for_bin(b, &erase))
		return 1;
	if (ws63_fseek64(fw, b->offset, SEEK_SET))
		return 1;
	ws63_sha256_init(&ctx);
	for (uint32_t left = b->length; left;) {
		size_t n = left > sizeof data ? sizeof data : left;
		if (fread(data, 1, n, fw) != n)
			return 1;
		ws63_sha256_update(data, n, &ctx);
		left -= (uint32_t)n;
	}
	ws63_sha256_final(&ctx, hash);
	if (json) {
		printf("{\"name\":");
		json_string(b->name);
		printf(",\"type\":%u,\"offset\":%u,\"length\":%u,\"address\":%u,\"burn_size\":%u,"
		       "\"erase_size\":%u,\"chip_erase\":%s,\"sha256\":\"",
		       b->type_2, b->offset, b->length, b->burn_addr, b->burn_size, erase,
		       erase == UINT32_MAX ? "true" : "false");
	} else
		printf("%s type=%u offset=%u length=%u address=0x%08x burn_size=0x%x erase=0x%x %s "
		       "sha256=",
		       b->name, b->type_2, b->offset, b->length, b->burn_addr, b->burn_size, erase,
		       erase == UINT32_MAX ? "CHIP" : "");
	for (int i = 0; i < 32; i++)
		printf("%02x", hash[i]);
	if (json)
		printf("\"}");
	else
		putchar('\n');
	return 0;
}

int inspect_main(int argc, char **argv, int extract)
{
	const char *path = NULL, *dir = NULL, *name = NULL;
	int json = 0, rc = 1, found = 0;
	for (int i = 1; i < argc; i++) {
		if (!extract && !strcmp(argv[i], "--json"))
			json = 1;
		else if (extract && !strcmp(argv[i], "--out") && i + 1 < argc && !dir)
			dir = argv[++i];
		else if (argv[i][0] == '-')
			goto usage;
		else if (!path)
			path = argv[i];
		else if (extract && !name)
			name = argv[i];
		else
			goto usage;
	}
	if (!path || (extract && (!dir || !*dir)))
		goto usage;
	FILE *fw = fopen(path, "rb");
	if (!fw) {
		perror(path);
		return 1;
	}
	struct fwpkg_header *h = fwpkg_read_header(fw);
	struct fwpkg_bin_info *bins = h ? fwpkg_read_bin_infos(fw, h) : NULL;
	if (!bins)
		goto done;
	if (extract) {
#ifdef _WIN32
		int err = _mkdir(dir);
#else
		int err = mkdir(dir, 0755);
#endif
		if (err && errno != EEXIST) {
			perror(dir);
			goto done;
		}
	} else
		printf(json ? "{\"size\":%u,\"crc\":%u,\"count\":%u,\"images\":["
			    : "size=%u crc=0x%04x images=%u\n",
		       h->len, h->crc, h->cnt);
	for (int i = 0; i < h->cnt; i++) {
		if (name && strcmp(name, bins[i].name))
			continue;
		found++;
		if (extract) {
			if (extract_one(fw, &bins[i], dir))
				goto done;
		} else {
			if (json && i)
				putchar(',');
			if (describe(fw, &bins[i], json)) {
				fprintf(stderr, "Image read failed\n");
				goto done;
			}
		}
	}
	if (!found) {
		fprintf(stderr, "No matching image\n");
		goto done;
	}
	if (json)
		puts("]}");
	rc = 0;
done:
	free(bins);
	free(h);
	fclose(fw);
	return rc;
usage:
	fprintf(stderr, "ws63flash info PACKAGE [--json] | extract PACKAGE [IMAGE] --out DIR\n");
	return 1;
}
