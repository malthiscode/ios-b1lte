/*
 * drmSyncobjWait's answers, as Vulkan's runtime reads them (vk_drm_syncobj.c: "err && errno == ETIME" is "not done yet",
 * anything else loses the device). On the Mac, with the kernel's answer made up:
 *   cc -I<mesa>/include -I<mesa>/include/drm-uapi -Igpu/mesa/hakios-drm gpu/mesa/hakios-drm/wait_test.c \
 *       -framework IOKit -framework CoreFoundation -o /tmp/wait_test && /tmp/wait_test
 */
#include <IOKit/IOKitLib.h>
static kern_return_t answer;
#define IOConnectCallStructMethod(...) answer
#include "hakios.drm.c"
#undef IOConnectCallStructMethod
#include <assert.h>
#include <stdio.h>

int
main(void)
{
	uint32_t handle;

	opened = PANFROST;
	assert(drmSyncobjCreate(0, 0, &handle) == 0);
	*syncobj(handle) = 7;
	errno = 0;
	answer = kIOReturnTimeout;
	assert(drmSyncobjWait(0, &handle, 1, 0, 0, NULL) == -ETIME && errno == ETIME);
	answer = kIOReturnNotFound;
	assert(drmSyncobjWait(0, &handle, 1, 0, 0, NULL) == -ENOENT && errno == ENOENT);
	answer = 0;
	assert(drmSyncobjWait(0, &handle, 1, 0, 0, NULL) == 0);
	puts("wait_test: ok");
	return 0;
}
