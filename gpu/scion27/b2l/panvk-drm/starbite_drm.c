/*
 * B2L: the "starbite_drm.c" Scion's PanVK patches compile (mesa26-panvk-ios.patch, src/panfrost/lib/kmod/meson.build),
 * made of our hakios-drm for HakiosMali (gpu/mesa/hakios-drm/hakios.drm.c, copied beside this file by
 * gpu/scion27/b2l/mk-panvk-b2l.sh) and what PanVK and Vulkan's runtime take from libdrm that hakios-drm, written for
 * Gallium panfrost, has not:
 *   - MMAP_BO answered with the buffer's address in this process (the convention mesa26-panvk-ios.patch's
 *     pan_kmod_bo_mmap() follows): hakios_drm_map() once per handle, kept until GEM_CLOSE, unmapped before it (a map
 *     left in place holds the kernel's buffer, B1L-0317);
 *   - the sync-file and reset requests PanVK sends through drmIoctl, onto hakios-drm's sync objects (job numbers);
 *   - drmSyncobjSignal/TimelineSignal/TimelineWait/Transfer/Query, HandleToFD/FDToHandle, as Scion's starbite-drm
 *     answers them, on job numbers;
 *   - the device list (one platform device, nodes /dev/null) and starbite_drm_surface();
 *   - sbdrm_kernel_log() for Scion's starbite_diag.c, through kern.hakios.say.
 * HakiosMali needs nothing new for this: its jobs are already queued and numbered (0x40 SUBMIT gives the number,
 * 0x7d waits for it), which is what Scion's ASYNC, WAIT_IDLE and SUBMIT_SEQ/WAIT_SEQ give StarbiteMali.
 */
#define drmIoctl hakios_drmIoctl
#define drmCloseBufferHandle hakios_drmCloseBufferHandle
#define drmSyncobjTimelineWait hakios_none_timeline_wait
#define drmSyncobjTransfer hakios_none_transfer
#define drmSyncobjFDToHandle hakios_none_fd_to_handle
#define drmSyncobjHandleToFD hakios_none_handle_to_fd
#include "hakios.drm.c"
#undef drmIoctl
#undef drmCloseBufferHandle
#undef drmSyncobjTimelineWait
#undef drmSyncobjTransfer
#undef drmSyncobjFDToHandle
#undef drmSyncobjHandleToFD
/* (their prototypes went to the hakios_ names above; Mesa builds with -Werror=missing-prototypes) */
int drmIoctl(int fd, unsigned long request, void *arg);
int drmCloseBufferHandle(int fd, uint32_t handle);
int drmSyncobjTimelineWait(int fd, uint32_t *handles, uint64_t *points, unsigned count, int64_t timeout_nsec,
    unsigned flags, uint32_t *first_signaled);
int drmSyncobjTransfer(int fd, uint32_t dst_handle, uint64_t dst_point, uint32_t src_handle, uint64_t src_point,
    uint32_t flags);
int drmSyncobjFDToHandle(int fd, int obj_fd, uint32_t *handle);
int drmSyncobjHandleToFD(int fd, uint32_t handle, int *obj_fd);

#include <stdio.h>
#include <sys/ioccom.h>
#include <sys/mman.h>
#include <sys/sysctl.h>

#include "starbite_drm_private.h"

void
sbdrm_kernel_log(const char *text, size_t length)
{
	(void)sysctlbyname("kern.hakios.say", NULL, NULL, (void *)(uintptr_t)text, strnlen(text, length));
}

/* ---- MMAP_BO: the address, mapped once per handle -------------------------------------------------- */

#define B2L_HANDLES 4097u                       /* HakiosMali's handles are 1..4096 (MALI_BUFFERS) */
static void *b2l_maps[B2L_HANDLES];
static pthread_mutex_t b2l_map_lock = PTHREAD_MUTEX_INITIALIZER;

static int
b2l_mmap_bo(int fd, struct drm_panfrost_mmap_bo *request)
{
	void *at;

	if (request->handle == 0 || request->handle >= B2L_HANDLES) {
		return EINVAL;
	}
	pthread_mutex_lock(&b2l_map_lock);
	at = b2l_maps[request->handle];
	if (at == NULL) {
		at = hakios_drm_map(fd, request->handle, 0);
		if (at != MAP_FAILED) {
			b2l_maps[request->handle] = at;
		}
	}
	pthread_mutex_unlock(&b2l_map_lock);
	if (at == MAP_FAILED) {
		return ENOMEM;
	}
	request->offset = (uint64_t)(uintptr_t)at;
	return 0;
}

static void
b2l_unmap_bo(int fd, uint32_t handle)
{
	if (handle == 0 || handle >= B2L_HANDLES) {
		return;
	}
	pthread_mutex_lock(&b2l_map_lock);
	void *at = b2l_maps[handle];
	b2l_maps[handle] = NULL;
	pthread_mutex_unlock(&b2l_map_lock);
	if (at != NULL) {
		hakios_drm_unmap(fd, handle, at);
	}
}

int
drmIoctl(int fd, unsigned long request, void *arg)
{
	int error;

	if (request == DRM_IOCTL_PANFROST_MMAP_BO) {
		error = opened == PANFROST ? b2l_mmap_bo(fd, arg) : ENODEV;
		if (error != 0) {
			errno = error;
			return -1;
		}
		return 0;
	}
	if (request == DRM_IOCTL_GEM_CLOSE) {
		b2l_unmap_bo(fd, ((struct drm_gem_close *)arg)->handle);
	} else if (request == DRM_IOCTL_SYNCOBJ_HANDLE_TO_FD) {
		struct drm_syncobj_handle *h = arg;
		if (h->flags & DRM_SYNCOBJ_HANDLE_TO_FD_FLAGS_EXPORT_SYNC_FILE) {
			return drmSyncobjExportSyncFile(fd, h->handle, &h->fd);
		}
		errno = ENOSYS;
		return -1;
	} else if (request == DRM_IOCTL_SYNCOBJ_FD_TO_HANDLE) {
		struct drm_syncobj_handle *h = arg;
		if (h->flags & DRM_SYNCOBJ_FD_TO_HANDLE_FLAGS_IMPORT_SYNC_FILE) {
			return drmSyncobjImportSyncFile(fd, h->handle, h->fd);
		}
		errno = ENOSYS;
		return -1;
	} else if (request == DRM_IOCTL_SYNCOBJ_RESET) {
		struct drm_syncobj_array *a = arg;
		return drmSyncobjReset(fd, (const uint32_t *)(uintptr_t)a->handles, a->count_handles);
	} else if (request == DRM_IOCTL_SYNCOBJ_SIGNAL) {              /* (these four: PanVK's VkEvents, jm/panvk_vX_event.c) */
		struct drm_syncobj_array *a = arg;
		return drmSyncobjSignal(fd, (const uint32_t *)(uintptr_t)a->handles, a->count_handles);
	} else if (request == DRM_IOCTL_SYNCOBJ_CREATE) {
		struct drm_syncobj_create *c = arg;
		return drmSyncobjCreate(fd, c->flags, &c->handle);
	} else if (request == DRM_IOCTL_SYNCOBJ_DESTROY) {
		return drmSyncobjDestroy(fd, ((struct drm_syncobj_destroy *)arg)->handle);
	} else if (request == DRM_IOCTL_SYNCOBJ_WAIT) {
		struct drm_syncobj_wait *w = arg;
		error = drmSyncobjWait(fd, (uint32_t *)(uintptr_t)w->handles, w->count_handles, w->timeout_nsec, w->flags,
		    &w->first_signaled);
		if (error != 0) {
			errno = -error;
			return -1;
		}
		return 0;
	}
	return hakios_drmIoctl(fd, request, arg);
}

int
drmCloseBufferHandle(int fd, uint32_t handle)
{
	struct drm_gem_close request = { .handle = handle };

	return drmIoctl(fd, DRM_IOCTL_GEM_CLOSE, &request);
}

/* ---- sync objects beyond hakios-drm's (the fences are job numbers: 0 is done) ------------------------ */

static void
b2l_set_fences(const uint32_t *handles, uint32_t count, uint64_t seq)
{
	uint64_t *fence;

	pthread_mutex_lock(&lock);
	for (uint32_t i = 0; i < count; i++) {
		if ((fence = syncobj(handles[i])) != NULL) {
			*fence = seq;
		}
	}
	pthread_mutex_unlock(&lock);
}

static uint64_t
b2l_last_submitted(void)
{
	pthread_mutex_lock(&lock);
	uint64_t seq = submitted;
	pthread_mutex_unlock(&lock);
	return seq;
}

int
drmSyncobjSignal(int fd, const uint32_t *handles, uint32_t count)
{
	(void)fd;
	b2l_set_fences(handles, count, 0);
	return 0;
}

/* (timeline points are not followed, as in Scion's starbite-drm: drmGetCap says there are no timelines) */
int
drmSyncobjTimelineSignal(int fd, const uint32_t *handles, uint64_t *points, uint32_t count)
{
	(void)fd;
	(void)points;
	b2l_set_fences(handles, count, 0);
	return 0;
}

/* A point not followed: every job given so far (never earlier than the one meant). */
int
drmSyncobjTimelineWait(int fd, uint32_t *handles, uint64_t *points, unsigned count, int64_t timeout_nsec,
    unsigned flags, uint32_t *first_signaled)
{
	(void)fd;
	(void)handles;
	(void)points;
	(void)count;
	(void)flags;
	int error = wait_job(b2l_last_submitted(), timeout_nsec);
	if (error != 0) {
		return wait_result(error);
	}
	if (first_signaled != NULL) {
		*first_signaled = 0;
	}
	return 0;
}

int
drmSyncobjTransfer(int fd, uint32_t dst_handle, uint64_t dst_point, uint32_t src_handle, uint64_t src_point,
    uint32_t flags)
{
	uint64_t *src, *dst, seq;

	(void)fd;
	(void)flags;
	pthread_mutex_lock(&lock);
	src = syncobj(src_handle);
	dst = syncobj(dst_handle);
	if (src == NULL || dst == NULL) {
		pthread_mutex_unlock(&lock);
		errno = EINVAL;
		return -1;
	}
	seq = (dst_point != 0 || src_point != 0) ? submitted : *src;
	*dst = seq;
	pthread_mutex_unlock(&lock);
	return 0;
}

/* "Every point is reached" once every job given so far is done (Scion's starbite-drm: said early, memory is reused under the GPU). */
int
drmSyncobjQuery2(int fd, uint32_t *handles, uint64_t *points, uint32_t count, uint32_t flags)
{
	(void)fd;
	(void)handles;
	(void)flags;
	(void)wait_job(b2l_last_submitted(), INT64_MAX);
	for (uint32_t i = 0; i < count; i++) {
		points[i] = UINT64_MAX >> 1;
	}
	return 0;
}

int
drmSyncobjQuery(int fd, uint32_t *handles, uint64_t *points, uint32_t count)
{
	return drmSyncobjQuery2(fd, handles, points, count, 0);
}

int
drmSyncobjHandleToFD(int fd, uint32_t handle, int *obj_fd)
{
	return drmSyncobjExportSyncFile(fd, handle, obj_fd);
}

/* A sync object from a file not made here: every job given so far. */
int
drmSyncobjFDToHandle(int fd, int obj_fd, uint32_t *handle)
{
	(void)obj_fd;
	if (drmSyncobjCreate(fd, 0, handle) != 0) {
		return -1;
	}
	b2l_set_fences(handle, 1, b2l_last_submitted());
	return 0;
}

/* ---- IOSurfaces -------------------------------------------------------------------------------------- */

int
starbite_drm_surface(int fd, struct starbite_drm_surface *surface)
{
	struct hakios_drm_surface s = { .surface = surface->surface };

	if (hakios_drm_surface(fd, &s) != 0) {
		return -1;
	}
	surface->handle = s.handle;
	surface->size = s.size;
	surface->offset = s.offset;
	surface->row_bytes = s.row_bytes;
	surface->width = s.width;
	surface->height = s.height;
	surface->pixel_format = s.pixel_format;
	surface->planes = s.planes;
	surface->flags = 0;
	surface->pad = 0;
	return 0;
}

/* ---- devices (PanVK enumerates, then open()s a node and asks drmGetVersion): HakiosMali connected first ---- */

static char b2l_node[] = "/dev/null";
static char *b2l_nodes[DRM_NODE_MAX] = { b2l_node, b2l_node, b2l_node };
static char b2l_compatible_0[] = "arm,mali-bifrost";
static char *b2l_compatible[] = { b2l_compatible_0, NULL };
static drmPlatformBusInfo b2l_bus = { "/hakios/mali" };
static drmPlatformDeviceInfo b2l_info = { b2l_compatible };

static drmDevicePtr
b2l_device(void)
{
	if (opened != PANFROST) {
		int fd = drmOpenWithType("panfrost", NULL, DRM_NODE_RENDER);
		if (fd < 0) {
			return NULL;
		}
		close(fd);
	}
	drmDevicePtr d = calloc(1, sizeof(*d));
	if (d != NULL) {
		d->nodes = b2l_nodes;
		d->available_nodes = (1 << DRM_NODE_PRIMARY) | (1 << DRM_NODE_RENDER);
		d->bustype = DRM_BUS_PLATFORM;
		d->businfo.platform = &b2l_bus;
		d->deviceinfo.platform = &b2l_info;
	}
	return d;
}

int
drmGetDevices2(uint32_t flags, drmDevicePtr devices[], int max_devices)
{
	(void)flags;
	drmDevicePtr d = b2l_device();
	if (d == NULL) {
		return 0;               /* no HakiosMali: no device */
	}
	if (devices == NULL || max_devices <= 0) {
		free(d);
		return 1;
	}
	devices[0] = d;
	return 1;
}

void
drmFreeDevice(drmDevicePtr *device)
{
	if (device != NULL) {
		free(*device);
		*device = NULL;
	}
}

void
drmFreeDevices(drmDevicePtr devices[], int count)
{
	for (int i = 0; devices != NULL && i < count; i++) {
		drmFreeDevice(&devices[i]);
	}
}

int
drmGetDevice2(int fd, uint32_t flags, drmDevicePtr *device)
{
	(void)fd;
	(void)flags;
	*device = b2l_device();
	return *device != NULL ? 0 : -ENODEV;
}

int
drmDevicesEqual(drmDevicePtr a, drmDevicePtr b)
{
	return a != NULL && b != NULL;
}
