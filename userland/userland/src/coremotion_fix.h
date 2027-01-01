/*
 * CoreMotion's CLOrientationNotifier (the shared cache's copy, in backboardd and SpringBoard; locationd has its own,
 * inject_locationd.c) sends the sensor processor its configuration through the processor's HID driver interface, which it
 * opens from the orientation service's registry entry (openHidDriverInterface: IOHIDServiceClientGetRegistryID ->
 * IOServiceGetMatchingService -> IOCreatePlugInInterfaceForService). Our orientation service is the event server's own
 * (inject.c, motion_start): it has no registry entry, so there is no such interface here, and the notifier's pointer to it
 * stays NULL. Every caller but one looks before using it; the handler of the service's arrival does not -- it calls
 * sendConfiguration(), which calls through the NULL. That handler runs when the service shows up after the notifier has
 * started, which on an iPhone never happens (its sensor processor's services are there before any process) and here
 * did in about one boot of two: backboardd, SpringBoard and locationd dead at once, and with backboardd the display
 * controller's frame memory (27.11, hometl1/hometl2/fixA2).
 *
 * So sendConfiguration() is made to look as well, as CoreMotion's own CLSPUHIDDriverInterface does ("hidDriverInterface
 * NULL, unable to send command"): with no interface it returns without sending. Ten words of it are rewritten in place --
 * the 3 the call needs, once in w3 and stored from there instead of twice, leave room for the test:
 *     mov w8,#3; str x8,[sp,#0x40]; ldr x0,[x19,#0x180]; ldr x8,[x0]; ...; mov w1,#0x20; mov w3,#3; blraaz x8
 *  -> mov w3,#3; str x3,[sp,#0x40]; ldr x0,[x19,#0x180]; cbz x0,<its return>; ldr x8,[x0]; ...; mov w1,#0x20; blraaz x8
 * Every word is compared first: another build of the cache is left alone.
 */
#include <libkern/OSCacheControl.h>
#include <mach/mach.h>
#include <stdlib.h>
#include <string.h>

#define CM_SEND_CONFIGURATION_AT        0x1a8787f08UL   /* in CLOrientationNotifier::sendConfiguration(), unslid */

static inline void
coremotion_orientation_fix(uintptr_t cache_slide, void (*tell)(const char *format, ...))
{
	static const uint32_t was[10] = { 0x52800068, 0xf90023e8, 0xf940c260, 0xf9400008, 0xf9405108, 0x910137e2, 0x910137e4,
		0x910103e5, 0x52800401, 0x52800063 };
	static const uint32_t now[10] = { 0x52800063, 0xf90023e3, 0xf940c260, 0xb4000b60, 0xf9400008, 0xf9405108, 0x910137e2,
		0x910137e4, 0x910103e5, 0x52800401 };
	uint32_t *at = (uint32_t *)(CM_SEND_CONFIGURATION_AT + cache_slide);
	vm_address_t page = (vm_address_t)at & ~(vm_address_t)(vm_page_size - 1);
	vm_size_t len = (vm_size_t)((((uintptr_t)at + sizeof(was) + vm_page_size - 1) & ~(uintptr_t)(vm_page_size - 1)) - page);

	if (memcmp(at, now, sizeof(now)) == 0) {
		tell("hakios: CoreMotion in %s: CLOrientationNotifier::sendConfiguration was made to look already\n", getprogname());
		return;
	}
	if (memcmp(at, was, sizeof(was)) != 0) {
		tell("hakios: CoreMotion in %s: CLOrientationNotifier::sendConfiguration is not this build's (%#x): left alone\n", getprogname(), at[0]);
		return;
	}
	if (vm_protect(mach_task_self(), page, len, FALSE, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY) != KERN_SUCCESS) {
		tell("hakios: CoreMotion in %s: CLOrientationNotifier::sendConfiguration cannot be made writable\n", getprogname());
		return;
	}
	memcpy(at, now, sizeof(now));
	vm_protect(mach_task_self(), page, len, FALSE, VM_PROT_READ | VM_PROT_EXECUTE);
	sys_icache_invalidate(at, sizeof(now));
	tell("hakios: CoreMotion in %s: CLOrientationNotifier::sendConfiguration sends nothing without a driver interface\n", getprogname());
}

/*
 * CoreMotion.framework carries its own in-process copies of CLDeviceMotion and CLCompass (separate from locationd's,
 * which components/location/inject_locationd_gnss.c patches). Apps using CMMotionManager (Measure/Level, Compass,
 * games, sensors_probe) run CLDeviceMotion::enableSensorFusionWithMode and the CLCompass factory inside their own
 * process. Without these patches, CoreMotion sees the iPhone12,1 SPU capability bits and creates
 * CLSensorFusionService6AxisSPU / 9AxisSPU / CLCompass7, which wait forever for SPU packets that do not exist here
 * and leave CMDeviceMotion nil. Patching those seven branches routes in-process CoreMotion to
 * CLSensorFusionServiceLegacy / CLSensorFusionService9Axis / CLCompass6 using the raw HID services ({0xff00, 3/9/0xa}).
 * Every word is compared first: another build of the shared cache is left alone.
 */
static inline void
coremotion_fusion_fix(uintptr_t cache_slide, void (*tell)(const char *format, ...))
{
	static const struct {
		uintptr_t addr;
		uint32_t was, now;
	} patches[] = {
		{ 0x1a87744bcUL, 0x34000160u, 0x1400000bu },   /* legacycompass: cbz w0, +0x2c -> b +0x2c (CLCompass6) */
		{ 0x1a87623c0UL, 0x37202960u, 0x14000003u },   /* fusion6: tbnz w0, #4 -> b +0xc (CLSensorFusionServiceLegacy) */
		{ 0x1a8762420UL, 0x37281100u, 0xd503201fu },   /* fusion9: tbnz w0, #5 -> nop (CLSensorFusionService9Axis) */
		{ 0x1a876250cUL, 0x374812a0u, 0xd503201fu },   /* gyroonly1: tbnz w0, #9 -> nop */
		{ 0x1a874daf0UL, 0x374809e0u, 0xd503201fu },   /* gyroonly2: tbnz w0, #9 -> nop */
		{ 0x1a877a9a4UL, 0x37480d60u, 0xd503201fu },   /* gyroonly3: tbnz w0, #9 -> nop */
		{ 0x1a892a680UL, 0x37480b40u, 0xd503201fu },   /* gyroonly4: tbnz w0, #9 -> nop */
	};
	unsigned applied = 0, already = 0;

	for (size_t i = 0; i < sizeof(patches) / sizeof(patches[0]); i++) {
		uint32_t *at = (uint32_t *)(patches[i].addr + cache_slide);
		vm_address_t page = (vm_address_t)at & ~(vm_address_t)(vm_page_size - 1);

		if (*at == patches[i].now) {
			already++;
			continue;
		}
		if (*at != patches[i].was) {
			continue;
		}
		if (vm_protect(mach_task_self(), page, vm_page_size, FALSE,
		    VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY) != KERN_SUCCESS) {
			continue;
		}
		*at = patches[i].now;
		vm_protect(mach_task_self(), page, vm_page_size, FALSE, VM_PROT_READ | VM_PROT_EXECUTE);
		sys_icache_invalidate(at, sizeof(*at));
		applied++;
	}
	if (tell != NULL && (applied > 0 || already > 0)) {
		tell("hakios: CoreMotion in %s: legacy fusion/compass (%u applied, %u already, of %zu)\n",
		    getprogname(), applied, already, sizeof(patches) / sizeof(patches[0]));
	}
}
