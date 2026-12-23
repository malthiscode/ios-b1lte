/* SPDX-License-Identifier: MIT */
/* mmtest on the Linux host: no StarbiteMali, so starbite-drm's calls all answer "no device" (the phone build links
 * the real starbite-drm instead; tools/ios27/metal2/mk-mmtest.sh). --backend fake and --reference work here. */
#include <errno.h>

#include "xf86drm.h"

int
drmOpenWithType(const char *name, const char *busid, int type)
{
   (void)name, (void)busid, (void)type;
   errno = ENODEV;
   return -1;
}

int
drmIoctl(int fd, unsigned long request, void *arg)
{
   (void)fd, (void)request, (void)arg;
   errno = ENODEV;
   return -1;
}

int
drmCloseBufferHandle(int fd, uint32_t handle)
{
   (void)fd, (void)handle;
   errno = ENODEV;
   return -1;
}

int
starbite_drm_import_host(int fd, void *addr, uint64_t size, uint32_t *handle)
{
   (void)fd, (void)addr, (void)size, (void)handle;
   errno = ENODEV;
   return -1;
}

int
starbite_drm_surface(int fd, struct starbite_drm_surface *surface)
{
   (void)fd, (void)surface;
   errno = ENODEV;
   return -1;
}

int
drmSyncobjCreate(int fd, uint32_t flags, uint32_t *handle)
{
   (void)fd, (void)flags, (void)handle;
   errno = ENODEV;
   return -1;
}

int
drmSyncobjDestroy(int fd, uint32_t handle)
{
   (void)fd, (void)handle;
   errno = ENODEV;
   return -1;
}

int
drmSyncobjWait(int fd, uint32_t *handles, unsigned num_handles, int64_t timeout_nsec, unsigned flags,
               uint32_t *first_signaled)
{
   (void)fd, (void)handles, (void)num_handles, (void)timeout_nsec, (void)flags, (void)first_signaled;
   errno = ENODEV;
   return -1;
}

/* hakios-drm's cache maintenance (the phone's shim); on the host the caller's own clean stands */
int hakios_drm_submit_many(const uint64_t (*chains)[2], uint32_t count, const uint32_t *handles, uint32_t handle_count,
                           uint32_t out_sync);
int
hakios_drm_submit_many(const uint64_t (*chains)[2], uint32_t count, const uint32_t *handles, uint32_t handle_count,
                       uint32_t out_sync)
{
   (void)chains, (void)count, (void)handles, (void)handle_count, (void)out_sync;
   return ENOSYS;
}

int hakios_drm_cache_clean(const void *address, uint64_t size);
int
hakios_drm_cache_clean(const void *address, uint64_t size)
{
   (void)address, (void)size;
   return -1;
}

int
drmPrimeFDToHandle(int fd, int prime_fd, uint32_t *handle)
{
   (void)fd, (void)prime_fd, (void)handle;
   errno = ENODEV;
   return -1;
}
