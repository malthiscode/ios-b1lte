/*
 * In-process CoreMotion.framework fusion/compass fix for apps (linked into libhakios-statusbar.dylib, which
 * etc/inject.conf inserts into applications). Apps using CMMotionManager (Measure/Level, Compass, games,
 * sensors_probe) run CLDeviceMotion and CLCompass inside their own process rather than through locationd;
 * patching CoreMotion.framework when it is loaded routes them away from non-existent iPhone12,1 SPU fusion
 * services to the legacy raw-HID services backed by inject.c.
 */
#include <dlfcn.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "coremotion_fix.h"

extern const void *_dyld_get_shared_cache_range(size_t *length);
#define CM_CACHE_BASE 0x180000000UL

static void
cm_say(const char *format, ...)
{
	char line[300];
	va_list ap;
	int fd;

	va_start(ap, format);
	vsnprintf(line, sizeof(line), format, ap);
	va_end(ap);
	fd = open("/dev/console", O_WRONLY | O_NOCTTY);
	if (fd >= 0) {
		write(fd, line, strlen(line));
		close(fd);
	}
}

static void
cm_image_added(const struct mach_header *mh, intptr_t vmaddr_slide)
{
	static int patched;
	size_t cache_len = 0;
	const void *cache;
	Dl_info info;

	(void)vmaddr_slide;
	if (patched) {
		return;
	}
	if (!dladdr(mh, &info) || info.dli_fname == NULL ||
	    strstr(info.dli_fname, "CoreMotion.framework/CoreMotion") == NULL) {
		return;
	}
	patched = 1;
	cache = _dyld_get_shared_cache_range(&cache_len);
	if (cache != NULL && cache_len > 0x29000000UL) {
		coremotion_fusion_fix((uintptr_t)cache - CM_CACHE_BASE, cm_say);
	}
}

__attribute__((constructor))
static void
cm_fusion_init(void)
{
	_dyld_register_func_for_add_image(cm_image_added);
}
