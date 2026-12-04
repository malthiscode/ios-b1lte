/*
 * B2L: HID event services for the iOS userland (backboardd's HID event
 * system).
 *
 * backboardd watches for IOService objects with HIDServiceSupport = true,
 * opens them with IOServiceOpen type 'esuc' (IOHIDEventServiceUserClient,
 * compiled here from IOHIDFamily-1915.140.3, the version the iOS 16.7
 * userland ships) and reads serialized IOHIDEvents from the user client's
 * shared queue. This file has the minimal IOHIDEventService base class and
 * two services:
 *
 *   B2LHIDButtons  consumer-control keys (power, volume, home)
 *   B2LHIDTouch    the built-in touch screen (digitizer collections)
 *
 * Hardware drivers feed them through the C entry points b2l_hid_key()
 * and b2l_hid_touch(). Boot-arg b2lhidtest=N (seconds) presses Home
 * every N seconds, to test the event path without input hardware.
 */
#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <IOKit/IOService.h>
#include <IOKit/IOTimerEventSource.h>
#include <libkern/c++/OSArray.h>
#include <pexpert/pexpert.h>
#include <sys/sysctl.h>   /* B1L-0468 */

#include "IOHIDEventService.h"
#include "IOHIDEventServiceUserClient.h"
#include "IOHIDEvent.h"
#include "IOHIDKeys.h"
#include "IOHIDPrivateKeys.h"
#include "IOHIDUsageTables.h"

extern "C" uint64_t mach_absolute_time(void);

/* One open client: the user client and its event callback. */
class IOHIDEventServiceClient : public OSObject {
	OSDeclareDefaultStructors(IOHIDEventServiceClient);
public:
	bool                       initClient() { return OSObject::init(); }
	IOService                 *client;
	void                      *context;
	IOHIDEventService::Action  action;
};
OSDefineMetaClassAndStructors(IOHIDEventServiceClient, OSObject);

#define super IOService
OSDefineMetaClassAndStructors(IOHIDEventService, IOService);

bool
IOHIDEventService::start(IOService *provider)
{
	if (!super::start(provider)) {
		return false;
	}
	_clientLock = IOLockAlloc();
	_clients = OSArray::withCapacity(2);
	_hidWorkLoop = IOWorkLoop::workLoop();
	if (!_clientLock || !_clients || !_hidWorkLoop) {
		return false;
	}
	_hidGate = IOCommandGate::commandGate(this);
	if (!_hidGate || _hidWorkLoop->addEventSource(_hidGate) != kIOReturnSuccess) {
		return false;
	}

	OSString *transport = getTransport();
	OSString *product = getProduct();
	setProperty(kIOHIDTransportKey, transport);
	setProperty(kIOHIDProductKey, product);
	setProperty(kIOHIDManufacturerKey, "Samsung");
	setProperty(kIOHIDVendorIDKey, getVendorID(), 32);
	setProperty(kIOHIDProductIDKey, getProductID(), 32);
	setProperty(kIOHIDLocationIDKey, (unsigned long long)getProductID(), 32);
	setProperty(kIOHIDReportIntervalKey, getReportInterval(), 32);
	setProperty(kIOHIDPrimaryUsagePageKey, getPrimaryUsagePage(), 32);
	setProperty(kIOHIDPrimaryUsageKey, getPrimaryUsage(), 32);
	setProperty(kIOHIDBuiltInKey, kOSBooleanTrue);
	OSSafeReleaseNULL(transport);
	OSSafeReleaseNULL(product);

	OSDictionary *pair = OSDictionary::withCapacity(2);
	OSArray *pairs = OSArray::withCapacity(1);
	OSNumber *page = OSNumber::withNumber(getPrimaryUsagePage(), 32);
	OSNumber *usage = OSNumber::withNumber(getPrimaryUsage(), 32);
	if (pair && pairs && page && usage) {
		pair->setObject(kIOHIDDeviceUsagePageKey, page);
		pair->setObject(kIOHIDDeviceUsageKey, usage);
		pairs->setObject(pair);
		setProperty(kIOHIDDeviceUsagePairsKey, pairs);
	}
	OSSafeReleaseNULL(pair);
	OSSafeReleaseNULL(pairs);
	OSSafeReleaseNULL(page);
	OSSafeReleaseNULL(usage);

	/* What IOHIDFamily's "IOHIDEventServiceUserClient" personality merges in. */
	setProperty("HIDServiceSupport", kOSBooleanTrue);
	setProperty("IOUserClientClass", "IOHIDEventServiceUserClient");
	return true;
}

void
IOHIDEventService::free(void)
{
	if (_hidGate && _hidWorkLoop) {
		_hidWorkLoop->removeEventSource(_hidGate);
	}
	OSSafeReleaseNULL(_hidGate);
	OSSafeReleaseNULL(_hidWorkLoop);
	OSSafeReleaseNULL(_clients);
	if (_clientLock) {
		IOLockFree(_clientLock);
		_clientLock = NULL;
	}
	super::free();
}

bool
IOHIDEventService::open(IOService *client, IOOptionBits options, void *context, Action action)
{
	IOHIDEventServiceClient *data = OSTypeAlloc(IOHIDEventServiceClient);
	bool ok = false;

	if (data && data->initClient()) {
		data->client = client;
		data->context = context;
		data->action = action;
		ok = super::open(client, options, data);
	}
	OSSafeReleaseNULL(data);
	IOLog("B2L HID: %s open by %s -> %d\n", getName(), client ? client->getName() : "?", ok);
	return ok;
}

void
IOHIDEventService::close(IOService *forClient, IOOptionBits options)
{
	super::close(forClient, options);
}

bool
IOHIDEventService::handleOpen(IOService *client, IOOptionBits options __unused, void *argument)
{
	IOHIDEventServiceClient *data = OSDynamicCast(IOHIDEventServiceClient, (OSObject *)argument);
	bool ok = false;

	if (!data) {
		return false;
	}
	IOLockLock(_clientLock);
	if (!handleIsOpenLocked(client)) {
		/* Copy on write: dispatchEvent iterates a snapshot without the lock. */
		OSArray *next = OSArray::withArray(_clients, _clients->getCount() + 1);
		if (next && next->setObject(data)) {
			_clients->release();
			_clients = next;
			ok = true;
		} else {
			OSSafeReleaseNULL(next);
		}
	}
	IOLockUnlock(_clientLock);
	return ok;
}

void
IOHIDEventService::handleClose(IOService *client, IOOptionBits options __unused)
{
	IOLockLock(_clientLock);
	OSArray *next = OSArray::withCapacity(_clients->getCount());
	if (next) {
		for (unsigned int i = 0; i < _clients->getCount(); i++) {
			IOHIDEventServiceClient *data = (IOHIDEventServiceClient *)_clients->getObject(i);
			if (data->client != client) {
				next->setObject(data);
			}
		}
		_clients->release();
		_clients = next;
	}
	IOLockUnlock(_clientLock);
}

bool
IOHIDEventService::handleIsOpenLocked(const IOService *client) const
{
	for (unsigned int i = 0; i < _clients->getCount(); i++) {
		IOHIDEventServiceClient *data = (IOHIDEventServiceClient *)_clients->getObject(i);
		if (client == NULL || data->client == client) {
			return true;
		}
	}
	return false;
}

bool
IOHIDEventService::handleIsOpen(const IOService *client) const
{
	IOLockLock(_clientLock);
	bool open = handleIsOpenLocked(client);
	IOLockUnlock(_clientLock);
	return open;
}

void
IOHIDEventService::dispatchEvent(IOHIDEvent *event, IOOptionBits options)
{
	OSArray *clients;

	event->setSenderID(getRegistryEntryID());
	IOLockLock(_clientLock);
	clients = _clients;
	clients->retain();
	IOLockUnlock(_clientLock);

	for (unsigned int i = 0; i < clients->getCount(); i++) {
		IOHIDEventServiceClient *data = (IOHIDEventServiceClient *)clients->getObject(i);
		if (data->action) {
			(*data->action)(data->client, this, data->context, event, options);
		}
	}
	clients->release();
}

IOHIDEvent *
IOHIDEventService::copyEvent(IOHIDEventType type __unused, IOHIDEvent *matching __unused, IOOptionBits options __unused)
{
	return NULL;
}

IOHIDEvent *
IOHIDEventService::copyMatchingEvent(OSDictionary *matching __unused)
{
	return NULL;
}

IOReturn
IOHIDEventService::setElementValue(UInt32 usagePage __unused, UInt32 usage __unused, UInt32 value __unused)
{
	return kIOReturnUnsupported;
}

IOReturn
IOHIDEventService::setProperties(OSObject *properties)
{
	/* The event system pushes its settings here; nothing to configure. */
	return OSDynamicCast(OSDictionary, properties) ? kIOReturnSuccess : kIOReturnBadArgument;
}

UInt32
IOHIDEventService::getPrimaryUsagePage()
{
	return 0;
}

UInt32
IOHIDEventService::getPrimaryUsage()
{
	return 0;
}

OSString *
IOHIDEventService::getTransport()
{
	return OSString::withCString("SPU");
}

OSString *
IOHIDEventService::getProduct()
{
	return OSString::withCString(getName());
}

UInt32
IOHIDEventService::getVendorID()
{
	return 0x05ac;
}

UInt32
IOHIDEventService::getProductID()
{
	return 0;
}

UInt32
IOHIDEventService::getReportInterval()
{
	return 10000;	/* us */
}

IOReturn
IOHIDEventService::newUserClient(task_t owningTask, void *securityID, UInt32 type,
    OSDictionary *properties, IOUserClient **handler)
{
	IOUserClient *client;

	if (type != kIOHIDEventServiceUserClientType) {
		IOLog("B2L HID: %s user client type 0x%x unsupported\n", getName(), (unsigned)type);
		return super::newUserClient(owningTask, securityID, type, properties, handler);
	}
	client = OSTypeAlloc(IOHIDEventServiceUserClient);
	if (!client) {
		return kIOReturnNoMemory;
	}
	if (!client->initWithTask(owningTask, securityID, type)) {
		client->release();
		IOLog("B2L HID: %s user client init refused\n", getName());
		return kIOReturnBadArgument;
	}
	if (!client->attach(this)) {
		client->release();
		return kIOReturnUnsupported;
	}
	if (!client->start(this)) {
		client->detach(this);
		client->release();
		return kIOReturnUnsupported;
	}
	*handler = client;
	return kIOReturnSuccess;
}

/*
 * Buttons. iOS takes the side/volume/home buttons as consumer-control
 * keyboard events (AppleM68Buttons publishes the same usage pair).
 */
class B2LHIDButtons : public IOHIDEventService {
	OSDeclareDefaultStructors(B2LHIDButtons);
public:
	virtual bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	void key(UInt32 usage, bool down);
protected:
	virtual UInt32 getPrimaryUsagePage() APPLE_KEXT_OVERRIDE { return kHIDPage_Consumer; }
	virtual UInt32 getPrimaryUsage() APPLE_KEXT_OVERRIDE { return kHIDUsage_Csmr_ConsumerControl; }
	virtual UInt32 getProductID() APPLE_KEXT_OVERRIDE { return 1; }
private:
	static void testFired(OSObject *owner, IOTimerEventSource *sender);
	IOTimerEventSource *fTest;
	UInt32 fTestSecs;
	UInt32 fTestCount;
};
OSDefineMetaClassAndStructors(B2LHIDButtons, IOHIDEventService);

/*
 * Touch screen: digitizer collection events with finger children,
 * coordinates normalized to 0..1 like IOHIDEventDriver produces for
 * absolute digitizers.
 */
#define B2L_TOUCH_FINGERS 10
class B2LHIDTouch : public IOHIDEventService {
	OSDeclareDefaultStructors(B2LHIDTouch);
public:
	virtual bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	void touch(int finger, bool down, int x, int y);
protected:
	virtual UInt32 getPrimaryUsagePage() APPLE_KEXT_OVERRIDE { return kHIDPage_Digitizer; }
	virtual UInt32 getPrimaryUsage() APPLE_KEXT_OVERRIDE { return kHIDUsage_Dig_TouchScreen; }
	virtual UInt32 getProductID() APPLE_KEXT_OVERRIDE { return 2; }
private:
	IOLock *fLock;
	bool fDown[B2L_TOUCH_FINGERS];
	IOFixed fX[B2L_TOUCH_FINGERS];
	IOFixed fY[B2L_TOUCH_FINGERS];
	UInt32 fEdge[B2L_TOUCH_FINGERS];	/* B1L-0165: edge flags fixed at touch-down */
};
OSDefineMetaClassAndStructors(B2LHIDTouch, IOHIDEventService);

/*
 * B1L-0165: Apple's touch firmware marks a touch that starts at a screen edge in the digitizer event mask
 * (FromEdgeTip, plus the swipe direction in bits 24-27); UIKit reads it into UITouch._edgeType/_edgeAim
 * (_UIEventHIDTouchEdgeTypeForHIDEvent) and SpringBoard's home/app-switcher gesture needs it.
 * Band: 3 % of the 0..4095 range (~90 px on the 3040 px panel).
 */
#define B2L_EDGE_BAND 123
static UInt32
b2l_touch_edge(int x, int y)
{
	if (y >= 4095 - B2L_EDGE_BAND) {
		return kIOHIDDigitizerEventFromEdgeTip | kIOHIDDigitizerEventSwipeUp;
	}
	if (y <= B2L_EDGE_BAND) {
		return kIOHIDDigitizerEventFromEdgeTip | kIOHIDDigitizerEventSwipeDown;
	}
	if (x <= B2L_EDGE_BAND) {
		return kIOHIDDigitizerEventFromEdgeTip | kIOHIDDigitizerEventSwipeRight;
	}
	if (x >= 4095 - B2L_EDGE_BAND) {
		return kIOHIDDigitizerEventFromEdgeTip | kIOHIDDigitizerEventSwipeLeft;
	}
	return 0;
}

static B2LHIDButtons *gB2LButtons;
static B2LHIDTouch *gB2LTouch;

#if XNU_TARGET_OS_OSX
/*
 * B1L-0467: the touch screen as a trackpad on macOS. WindowServer has no use for a touch screen; what it reads is a
 * pointer. Logic taken from Guacamole's SweetHIDPointer::pad (xnu/macos27/0017 + 0018, MIT, Corey Cusick), set for the
 * S10's portrait 1440x3040 panel: one finger slides the pointer by how far it moves (1.5x), a tap clicks, tap then
 * touch again and slide drags, two fingers scroll, a two-finger tap is a right click, three fingers hold the button
 * and slide (windows by their title bar). The digitizer's own events are no longer sent on macOS.
 */
class B2LHIDPointer : public IOHIDEventService {
	OSDeclareDefaultStructors(B2LHIDPointer);
public:
	virtual bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	void pad(int count, const IOFixed *nx, const IOFixed *ny);
	void point(IOFixed nx, IOFixed ny, bool down, bool was);
protected:
	virtual UInt32 getPrimaryUsagePage() APPLE_KEXT_OVERRIDE { return kHIDPage_GenericDesktop; }
	virtual UInt32 getPrimaryUsage() APPLE_KEXT_OVERRIDE { return kHIDUsage_GD_Mouse; }
	virtual UInt32 getProductID() APPLE_KEXT_OVERRIDE { return 5; }
private:
	int fCount, fMaxCount;          /* fingers now, most fingers in this gesture */
	int64_t fLastX, fLastY;         /* screen points << 8 of the tracked point */
	int64_t fMoved;                 /* travel in this gesture, points << 8 */
	int64_t fRemX, fRemY;           /* sub-point remainders << 8 */
	uint64_t fStart, fLastTapEnd;
	bool fScrolled, fDragging, fDrag3;
	uint32_t fButtons;
	void buttons(uint32_t b);
	void send(IOHIDEvent *event);
};
OSDefineMetaClassAndStructors(B2LHIDPointer, IOHIDEventService);
static B2LHIDPointer *gB2LPointer;

/*
 * B1L-0468: sysctl kern.b2l_touch_trackpad: 1 trackpad (default), 0 absolute pointer (Guacamole's first mode: the
 * pointer goes under the finger, button 1 down while it touches; press sent after a move-only event, release where
 * the finger last was). Switchable while running (console: sysctl kern.b2l_touch_trackpad=0).
 */
static unsigned int gB2LTouchTrackpad = 1;
SYSCTL_UINT(_kern, OID_AUTO, b2l_touch_trackpad, CTLFLAG_RW | CTLFLAG_KERN | CTLFLAG_LOCKED, &gB2LTouchTrackpad, 0,
    "B1L-0468: 1 touch screen as a trackpad, 0 as an absolute pointer");

void
B2LHIDPointer::point(IOFixed nx, IOFixed ny, bool down, bool was)
{
	const IOFixed one = 0x10000;
	IOFixed x = nx < 0 ? 0 : (nx > one ? one : nx);
	IOFixed y = ny < 0 ? 0 : (ny > one ? one : ny);
	if (down && !was) {
		send(IOHIDEvent::absolutePointerEvent(mach_absolute_time(), x, y, 0, 0, 0));
	}
	send(IOHIDEvent::absolutePointerEvent(mach_absolute_time(), x, y, 0, down ? 1 : 0, was ? 1 : 0));
	fButtons = down ? 1 : 0;
	static unsigned said;
	if (down != was && said++ < 20) {
		IOLog("B2L HID: pointer %s at %d/1000, %d/1000\n", down ? "down" : "up", (int)(((int64_t)x * 1000) >> 16),
		    (int)(((int64_t)y * 1000) >> 16));
	}
}

/* the panel in points: 1440x3040 pixels at 2x */
#define B2L_PAD_W 720
#define B2L_PAD_H 1520

bool
B2LHIDPointer::start(IOService *provider)
{
	if (!IOHIDEventService::start(provider)) {
		return false;
	}
	setProperty(kIOHIDProductKey, "B2L touch trackpad");
	setProperty("HIDPointerAccelerationType", "HIDMouseAcceleration");
	gB2LPointer = this;
	registerService();
	IOLog("B2L HID: touch trackpad registered (%dx%d points)\n", B2L_PAD_W, B2L_PAD_H);
	return true;
}

void
B2LHIDPointer::send(IOHIDEvent *event)
{
	static unsigned sent;
	if (event && (sent < 12 || sent % 200 == 0)) {   /* B1L-0469: does anyone take the pointer's events? */
		IOLog("B2L HID: pointer event %u (type %u) to %u client(s)\n", sent, (unsigned)event->getType(),
		    _clients ? _clients->getCount() : 0);
	}
	sent++;
	if (event) {
		dispatchEvent(event);
		event->release();
	}
}

void
B2LHIDPointer::buttons(uint32_t b)
{
	send(IOHIDEvent::relativePointerEvent(mach_absolute_time(), 0, 0, 0, b, fButtons));
	fButtons = b;
}

void
B2LHIDPointer::pad(int count, const IOFixed *nx, const IOFixed *ny)
{
	const uint64_t now = mach_absolute_time();
	uint64_t ns;
	int64_t sx = 0, sy = 0;
	int n = count >= 3 ? 3 : count;
	for (int i = 0; i < n; i++) {
		sx += ((int64_t)nx[i] * B2L_PAD_W) >> 8;
		sy += ((int64_t)ny[i] * B2L_PAD_H) >> 8;
	}
	if (n > 1) {
		sx /= n;
		sy /= n;
	}

	if (fCount == 0 && count > 0) {
		/* a gesture starts; a touch soon after a one-finger tap holds the button (tap-and-drag) */
		fStart = now;
		fMaxCount = count;
		fMoved = 0;
		fScrolled = false;
		fDrag3 = false;
		absolutetime_to_nanoseconds(now - fLastTapEnd, &ns);
		if (count == 1 && fLastTapEnd != 0 && ns < 300 * NSEC_PER_MSEC) {
			fDragging = true;
			buttons(1);
		} else if (count >= 3) {
			fDrag3 = true;
			buttons(1);
		}
		fLastX = sx;
		fLastY = sy;
	} else if (count > 0 && count != fCount) {
		/* fingers added or lifted: deltas restart here, no jump */
		fMaxCount = count > fMaxCount ? count : fMaxCount;
		fLastX = sx;
		fLastY = sy;
		if (count >= 3 && !fDrag3 && !fDragging) {
			fDrag3 = true;
			buttons(1);
		} else if (count < 3 && fDrag3) {
			fDrag3 = false;
			fScrolled = true;
			buttons(0);
		}
	} else if (count > 0) {
		int64_t dx = sx - fLastX, dy = sy - fLastY;
		fLastX = sx;
		fLastY = sy;
		fMoved += (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
		if (count == 1 || fDrag3) {
			fRemX += dx * 3 / 2;
			fRemY += dy * 3 / 2;
			SInt32 mx = (SInt32)(fRemX / 256), my = (SInt32)(fRemY / 256);
			fRemX -= (int64_t)mx * 256;
			fRemY -= (int64_t)my * 256;
			if (mx || my) {
				send(IOHIDEvent::relativePointerEvent(now, mx, my, 0, fButtons, fButtons));
			}
		} else if (count == 2 && (dx || dy) && fMoved > (8 << 8)) {
			/* content follows the fingers: one line per 10 points */
			fScrolled = true;
			send(IOHIDEvent::scrollEventWithFixed(now, (IOFixed)(dx * 256 / 10), (IOFixed)(dy * 256 / 10), 0));
		}
	}

	if (fCount > 0 && count == 0) {
		/* the gesture ends: short and still is a tap */
		absolutetime_to_nanoseconds(now - fStart, &ns);
		bool tap = ns < 250 * NSEC_PER_MSEC && fMoved < (12 << 8) && !fScrolled;
		if (fDrag3 || fDragging) {
			buttons(0);
			fDrag3 = fDragging = false;
			fLastTapEnd = 0;
		} else if (tap && fMaxCount == 1) {
			buttons(1);
			buttons(0);
			fLastTapEnd = now;
		} else if (tap && fMaxCount == 2) {
			buttons(2);
			buttons(0);
			fLastTapEnd = 0;
		} else {
			fLastTapEnd = 0;
		}
		fRemX = fRemY = 0;
		static unsigned said;
		if (said++ < 20) {
			IOLog("B2L HID: trackpad gesture of %d finger(s), %s\n", fMaxCount, tap ? "tap" : "slide");
		}
	}
	fCount = count;
}
#endif

bool
B2LHIDButtons::start(IOService *provider)
{
	if (!IOHIDEventService::start(provider)) {
		return false;
	}

	gB2LButtons = this;
	registerService();
	IOLog("B2L HID: buttons registered (physical GPIO)\n");
	return true;
}

void
B2LHIDButtons::key(UInt32 usage, bool down)
{
	IOHIDEvent *event = IOHIDEvent::keyboardEvent(mach_absolute_time(), kHIDPage_Consumer, usage, down);

	if (event) {
		IOLog("B2L HID: key 0x%x %s (%u clients)\n", (unsigned)usage, down ? "down" : "up",
		    _clients ? _clients->getCount() : 0);
		dispatchEvent(event);
		event->release();
	}
}

void
B2LHIDButtons::testFired(OSObject *owner, IOTimerEventSource *sender)
{
	B2LHIDButtons *self = (B2LHIDButtons *)owner;

	/*
	 * Home (Menu) press, then the release 100 ms later; Setup's "Hello"
	 * screen waits for it. Even counts press, odd counts release.
	 */
	bool press = (self->fTestCount & 1) == 0;
	self->key(kHIDUsage_Csmr_Menu, press);
	if (++self->fTestCount < 60) {
		sender->setTimeoutMS(press ? 100 : self->fTestSecs * 1000);
	}
}

bool
B2LHIDTouch::start(IOService *provider)
{
	fLock = IOLockAlloc();
	if (!fLock || !IOHIDEventService::start(provider)) {
		return false;
	}
	/* The digitizer covers the main display (backboardd maps it 1:1). */
	setProperty("DisplayIntegrated", kOSBooleanTrue);
	setProperty("SurfaceWidth", (unsigned long long)(68 << 16), 32);	/* mm, 16.16 */
	setProperty("SurfaceHeight", (unsigned long long)(151 << 16), 32);
	gB2LTouch = this;
	registerService();
	IOLog("B2L HID: touch registered\n");
	return true;
}

void
B2LHIDTouch::touch(int finger, bool down, int x, int y)
{
	uint64_t now = mach_absolute_time();
	IOHIDEvent *collection;
	bool any = false;

	if (finger < 0 || finger >= B2L_TOUCH_FINGERS) {
		return;
	}
	x = x < 0 ? 0 : (x > 4095 ? 4095 : x);
	y = y < 0 ? 0 : (y > 4095 ? 4095 : y);

	IOLockLock(fLock);
	bool was = fDown[finger];
	IOFixed nx = (IOFixed)(((int64_t)x << 16) / 4095);
	IOFixed ny = (IOFixed)(((int64_t)y << 16) / 4095);
	bool moved = down && (nx != fX[finger] || ny != fY[finger]);
	if (was == down && !moved) {
		IOLockUnlock(fLock);
		return;
	}
	if (!was && down) {
		fEdge[finger] = b2l_touch_edge(x, y);
	}

	collection = IOHIDEvent::digitizerEvent(now, 0, kIOHIDDigitizerTransducerTypeHand, false, 0, 0, 0);
	if (!collection) {
		IOLockUnlock(fLock);
		return;
	}
	collection->setIntegerValue(kIOHIDEventFieldDigitizerCollection, TRUE);

	UInt32 cmask = 0;
	for (int i = 0; i < B2L_TOUCH_FINGERS; i++) {
		bool d = (i == finger) ? down : fDown[i];
		if (i != finger && !d) {
			continue;
		}
		IOFixed fx = (i == finger && down) ? nx : fX[i];
		IOFixed fy = (i == finger && down) ? ny : fY[i];
		IOHIDEvent *child = IOHIDEvent::digitizerEvent(now, (UInt32)i + 2, kIOHIDDigitizerTransducerTypeFinger,
		    d, d ? 1 : 0, fx, fy);
		if (!child) {
			continue;
		}
		UInt32 mask = 0;
		if (i == finger) {
			if (was != down) {
				mask |= kIOHIDDigitizerEventTouch | kIOHIDDigitizerEventRange;
			}
			if (moved) {
				mask |= kIOHIDDigitizerEventPosition;
			}
			if (!was && down) {
				mask |= kIOHIDDigitizerEventIdentity;
			}
		}
		child->setIntegerValue(kIOHIDEventFieldDigitizerIndex, i);
		child->setIntegerValue(kIOHIDEventFieldDigitizerIdentity, i + 2);
		child->setIntegerValue(kIOHIDEventFieldDigitizerTouch, d);
		mask |= fEdge[i];	/* B1L-0165 */
		child->setIntegerValue(kIOHIDEventFieldDigitizerEventMask, mask);
		collection->appendChild(child);
		child->release();
		cmask |= mask;
		any |= d;
	}
	fDown[finger] = down;
	if (!down) {
		fEdge[finger] = 0;
	}
	if (down) {
		fX[finger] = nx;
		fY[finger] = ny;
	}
#if XNU_TARGET_OS_OSX
	/* B1L-0467: the fingers down after this event, for the trackpad */
	int padCount = 0;
	IOFixed padX[3] = { 0, 0, 0 }, padY[3] = { 0, 0, 0 };
	for (int i = 0; i < B2L_TOUCH_FINGERS; i++) {
		if (fDown[i]) {
			if (padCount < 3) {
				padX[padCount] = fX[i];
				padY[padCount] = fY[i];
			}
			padCount++;
		}
	}
#endif
	collection->setFixedValue(kIOHIDEventFieldDigitizerX, nx);
	collection->setFixedValue(kIOHIDEventFieldDigitizerY, ny);
	collection->setIntegerValue(kIOHIDEventFieldDigitizerRange, any);
	collection->setIntegerValue(kIOHIDEventFieldDigitizerTouch, any);
	collection->setIntegerValue(kIOHIDEventFieldDigitizerEventMask, cmask);
	collection->setIntegerValue(kIOHIDEventFieldDigitizerButtonMask, any ? 1 : 0);
	IOLockUnlock(fLock);

	if (was != down) {
		uint64_t ns=0;absolutetime_to_nanoseconds(now,&ns);
		IOLog("B2L HID: touch %d %s at %d,%d edge=0x%x t_us=%llu\n", finger, down ? "down" : "up", x, y,
		    (unsigned)(cmask & 0x0f003800), ns/1000);
	}
#if XNU_TARGET_OS_OSX
	if (gB2LPointer && !gB2LTouchTrackpad) {
		if (finger == 0) {
			gB2LPointer->point(fX[0], fY[0], down, was);   /* B1L-0468: fX keeps the last position at a lift */
		}
	} else if (gB2LPointer) {
		gB2LPointer->pad(padCount, padX, padY);   /* B1L-0467: the pointer only; the digitizer stays quiet */
	} else {
		dispatchEvent(collection);
	}
#else
	dispatchEvent(collection);
#endif
	uint64_t dispatchNS=0;
	absolutetime_to_nanoseconds(mach_absolute_time()-now,&dispatchNS);
	if(dispatchNS>=50000000){
		static unsigned slowSamples;
		if(__atomic_fetch_add(&slowSamples,1,__ATOMIC_RELAXED)<16)
			IOLog("B2L HID: slow touch dispatch us=%llu sender=0x%llx\n",dispatchNS/1000,getRegistryEntryID());
	}
	collection->release();
}

/* key: 0 power (side button), 1 volume up, 2 volume down, 3 home */
extern "C" void
b2l_hid_key(int key, int down)
{
	static const UInt32 usages[] = {
		kHIDUsage_Csmr_Power, kHIDUsage_Csmr_VolumeIncrement,
		kHIDUsage_Csmr_VolumeDecrement, kHIDUsage_Csmr_Menu,
	};

	if (gB2LButtons && key >= 0 && key < (int)(sizeof(usages) / sizeof(usages[0]))) {
		gB2LButtons->key(usages[key], down != 0);
	}
}

#if XNU_TARGET_OS_OSX
extern "C" void b2l_hidsys_touch(int down, int x, int y);      /* B2LHIDSystem.cpp (B1L-0417) */
#endif

extern "C" void
b2l_hid_touch(int finger, int down, int x, int y)
{
	if (gB2LTouch) {
		gB2LTouch->touch(finger, down != 0, x, y);
	}
#if XNU_TARGET_OS_OSX
	if (finger == 0) {
		b2l_hidsys_touch(down, x, y);
	}
#endif
}
