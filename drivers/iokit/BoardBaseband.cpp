/*
 * What iOS' own telephony (CommCenter) looks for in the kernel, so that it finds the Galaxy S10's modem (boot argument s10_cell=1;
 * 2: and iOS is given this phone's own IMEI, once its modem said it; without it nothing here is made and iOS starts as before). For a Qualcomm modem CommCenter wants, each by its class name:
 *
 *   /baseband in the device tree          there is a modem: MobileGestalt's HasBaseband, and with it Settings' and SpringBoard's
 *   baseband-chipset of /product          its name, "mav20"; that CommCenter speaks QMI to it does not come from here but from the
 *                                         phone's model, which components/cellular/inject_commcenter.c sees to
 *   AppleBaseband                         its power and reset
 *   AppleBasebandPCIControl               its link; under it AppleBasebandPCIInterface, qmux1 and qmux2, the two pipes of messages
 *   ...PCITrace, ...PCIPDPManagerBase, AppleIPAppender, ApplePPM   there, and doing nothing
 *
 * What it writes to a pipe is answered by drivers/iokit/s10_cp_qmi.h from what the modem last said of the SIM and of the network. No byte of a message
 * is logged (iOS may send a PIN in one, and an answer holds the IMEI), only which question it was, once each while the modem is on and
 * once each while it is off, and at the end of each how many times. What was written, and what was answered, is wiped once it is through.
 * The other half is components/cellular: CommCenter's job in launchd, and a modem that needs no firmware from iOS.
 *
 * The classes, their selectors, the messages 0xe3ff8000 and 0xe3ff8001 and ApplePPM's one reader are from guacamole's
 * iokit/Kernel/arm/SweetABP.cpp and AppleIPAppender (ios-guacamole), after ios-sweet and ios-redfin; "mav20" with this identity is
 * from hakios-alioth27's notes. Under the licence below:
 *
 * Copyright (c) 2026 Corey Cusick
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files
 * (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge,
 * publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do
 * so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE
 * FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <libkern/c++/OSData.h>
#include "MiniDrivers.h"

extern "C" {
#include <kern/thread_call.h>
#include <pexpert/pexpert.h>
#include <sys/proc.h>
#include "../../bsd/dev/board/s10_cp_share.h"
#include "../../bsd/dev/board/s10_cp_give.h"
#include "s10_cp_qmi.h"
uint32_t hakios_s10_sim(void);          /* bsd/dev/board/s10_cp.c */
bool hakios_s10_imei(char to[16]);
bool hakios_s10_service(struct hakios_cp_service *to);
bool hakios_s10_card(struct hakios_cp_card *to);
bool hakios_s10_pin(const uint8_t *digits, uint32_t n);
uint32_t hakios_s10_pin_result(void);
extern void loader_log_line(const char *line);   /* osfmk/arm64/loader_return.c */
}

/* The same line to the loader's log and the kernel's (board/log.h's way). IOLog's own console path has been
 * seen to carry nothing any more once the USB serial's port had been closed and opened again, while this one
 * goes on (the s10_cp: lines of the same capture); what this driver says belongs here */
static void __printflike(1, 2)
cell_say(const char *format, ...)
{
	char line[400];
	va_list list;

	va_start(list, format);
	vsnprintf(line, sizeof(line), format, list);
	va_end(list);
	loader_log_line(line);
	printf("%s", line);
}

#define FRAME_ROOM      16384u          /* the longest frame taken from CommCenter */
#define FRAMES          64u             /* answers waiting for a read */
#define READS           32u
#define PIPE_CLIENTS    32u
#define SIM_EVERY       1000u           /* ms between two looks at the SIM's state */
#define BB_RESET        0xe3ff8000u     /* to AppleBaseband's clients: it was reset; it is alive */
#define BB_ALIVE        0xe3ff8001u
#define BB_START_MS     1500u           /* the time it is said to take: at once is too early for CommCenter's other parts */

static IOService *baseband;
static IOLock *lock;                    /* `pipes`, `asked` */
static class AppleBasebandPCIUserClient *pipes[PIPE_CLIENTS];
static struct { uint8_t service; uint16_t what; uint32_t times; } asked[256];
static uint32_t asked_n;
static thread_call_t sim_call, reset_call, alive_call;
static uint32_t in_reset;
static OSNumber *no_budgets;
static bool with_imei;                  /* s10_cell=2 */

static bool
is_commcenter(void)
{
	char name[32] = "";

	proc_selfname(name, (int)sizeof(name));
	return strcmp(name, "CommCenter") == 0;
}

/* ---- the services: their names are what is looked for ---- */

#define SERVICE(name) \
	class name : public IOService { OSDeclareDefaultStructors(name); }; \
	OSDefineMetaClassAndStructors(name, IOService)

SERVICE(HakiosBasebandNub);
SERVICE(AppleBaseband);
SERVICE(AppleBasebandPCIControl);
SERVICE(AppleBasebandPCIInterface);
SERVICE(AppleBasebandPCITrace);
SERVICE(AppleBasebandPCIPDPManagerBase);
SERVICE(AppleIPAppender);

/*
 * The power budget's manager. CommCenter stops without "CPMSSupported"; audiomxd with it asks for budgets that nothing here
 * grants and stops at its first haptic: so only CommCenter sees 1, the others 0.
 */
class ApplePPM : public IOService
{
	OSDeclareDefaultStructors(ApplePPM);
	OSPtr<OSDictionary> dictionaryWithProperties(void) const APPLE_KEXT_OVERRIDE;
	OSObject *getProperty(const OSSymbol *key) const APPLE_KEXT_OVERRIDE;
	bool serializeProperties(OSSerialize *s) const APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(ApplePPM, IOService);

OSObject *
ApplePPM::getProperty(const OSSymbol *key) const
{
	return key != NULL && key->isEqualTo("CPMSSupported") && !is_commcenter() ? no_budgets : IOService::getProperty(key);
}

OSPtr<OSDictionary>
ApplePPM::dictionaryWithProperties(void) const
{
	OSPtr<OSDictionary> d = IOService::dictionaryWithProperties();

	if (d && !is_commcenter()) {
		d->setObject("CPMSSupported", no_budgets);
	}
	return d;
}

bool
ApplePPM::serializeProperties(OSSerialize *s) const
{
	OSPtr<OSDictionary> d = dictionaryWithProperties();
	const bool done = d && d->serialize(s);

	OSSafeReleaseNULL(d);
	return done;
}

/* ---- a client that is told yes, with zeros; the others are made from it ---- */

class HakiosBasebandClient : public IOUserClient
{
	OSDeclareDefaultStructors(HakiosBasebandClient);
	uint32_t told;                  /* a bit for each selector already logged */
public:
	IOReturn clientClose(void) APPLE_KEXT_OVERRIDE;
	IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *a, IOExternalMethodDispatch *dispatch, OSObject *target,
	    void *reference) APPLE_KEXT_OVERRIDE;
	virtual IOReturn asks(uint32_t selector, IOExternalMethodArguments *a);
};
OSDefineMetaClassAndStructors(HakiosBasebandClient, IOUserClient);

IOReturn
HakiosBasebandClient::clientClose(void)
{
	terminate();
	return kIOReturnSuccess;
}

IOReturn
HakiosBasebandClient::externalMethod(uint32_t selector, IOExternalMethodArguments *a, __unused IOExternalMethodDispatch *dispatch,
    __unused OSObject *target, __unused void *reference)
{
	const uint32_t bit = 1u << (selector < 31 ? selector : 31);
	IOReturn r;

	for (uint32_t i = 0; i < a->scalarOutputCount; i++) {
		a->scalarOutput[i] = 0;
	}
	if (a->structureOutput != NULL) {
		bzero(a->structureOutput, a->structureOutputSize);
	}
	r = asks(selector, a);
	if ((told & bit) == 0) {
		told |= bit;
		cell_say("s10_cell: %s: selector %u: 0x%x\n", getProvider() != NULL ? getProvider()->getName() : "?", selector, r);
	}
	return r;
}

IOReturn
HakiosBasebandClient::asks(uint32_t selector, IOExternalMethodArguments *a)
{
	/* shortcut: a call that wants its answer later never gets one and its port is not given back; a few for each start of CommCenter */
	IOMemoryDescriptor *md = a->structureOutputDescriptor;

	if (selector > 3 && OSDynamicCast(AppleBasebandPCIControl, getProvider()) != NULL) {
		return kIOReturnUnsupported;    /* open, close, read the modem's log, tune it: guacamole's knows these only */
	}
	if (md != NULL && md->prepare() == kIOReturnSuccess) {
		static const uint8_t zeros[256] = { 0 };

		for (IOByteCount at = 0, left; (left = md->getLength() - at) != 0; at += left < sizeof(zeros) ? left : sizeof(zeros)) {
			(void)md->writeBytes(at, zeros, left < sizeof(zeros) ? left : sizeof(zeros));
		}
		md->complete();
	}
	return kIOReturnSuccess;
}

/* ---- AppleBaseband: power and reset, of nothing: the modem is started and stopped by kern.hakios.cp alone ---- */

class AppleBasebandUserClient : public HakiosBasebandClient
{
	OSDeclareDefaultStructors(AppleBasebandUserClient);
	IOReturn asks(uint32_t selector, IOExternalMethodArguments *a) APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(AppleBasebandUserClient, HakiosBasebandClient);

static void
say_message(thread_call_param_t what, __unused thread_call_param_t q)
{
	const uint32_t message = (uint32_t)(uintptr_t)what;

	in_reset = message == BB_RESET;
	(void)baseband->messageClients(message, NULL, 0);
}

static void
say_later(thread_call_t call, uint32_t ms)
{
	uint64_t deadline;

	clock_interval_to_deadline(ms, kMillisecondScale, &deadline);
	thread_call_enter_delayed(call, deadline);
}

IOReturn
AppleBasebandUserClient::asks(uint32_t selector, IOExternalMethodArguments *a)
{
	static uint64_t manager, state;
	const uint64_t in = a->scalarInputCount > 0 ? a->scalarInput[0] : 0;
	uint64_t out = 0;

	switch (selector) {
	case 0x00:                      /* reset, power on: without "it was reset" after them CommCenter asks again for ever */
	case 0x01:
		say_later(reset_call, 10);
		break;
	case 0x03:
		out = in_reset;
		break;
	case 0x0b:                      /* its supply is on; its diagnostics are ready */
	case 0x10:
		out = 1;
		break;
	case 0x16:
		manager = in;
		if (in == 1) {
			in_reset = 1;
			say_later(alive_call, BB_START_MS);
		}
		break;
	case 0x17:
		out = manager;
		break;
	case 0x1a:
		out = state;
		break;
	case 0x1b:
		state = in;
		break;
	default:
		break;
	}
	if (a->scalarOutputCount > 0) {
		a->scalarOutput[0] = out;
	}
	return kIOReturnSuccess;
}

/* ---- a pipe: each client is a connection of its own ---- */

struct frame {
	uint32_t n;
	uint8_t b[QMI_ROOM];
};

struct pending {
	OSAsyncReference64 reference;
	mach_vm_address_t at;
	uint32_t room;
};

class AppleBasebandPCIUserClient : public HakiosBasebandClient
{
	OSDeclareDefaultStructors(AppleBasebandPCIUserClient);
	task_t owner;
	IOLock *own;                    /* what follows */
	bool opened;
	struct qmi_talk talk;
	struct frame *frames;           /* a ring of FRAMES */
	uint32_t first, frames_n;
	struct pending reads[READS];
	uint32_t reads_n;
	thread_call_t give_call;

	void queue(const uint8_t *b, uint32_t n);
	void give(void);
	void giveLater(void);
	void end(bool send);
	IOReturn writes(IOExternalMethodArguments *a);
	IOReturn readsNow(IOExternalMethodArguments *a);
	static void giveCall(thread_call_param_t me, thread_call_param_t unused);
	IOReturn asks(uint32_t selector, IOExternalMethodArguments *a) APPLE_KEXT_OVERRIDE;
public:
	bool simChanged(uint32_t sim);
	bool started(void);
	void look(uint32_t sim, uint32_t pin, const struct hakios_cp_service *net);
	void reset_bsp_sent(void);
	bool initWithTask(task_t task, void *security, UInt32 type) APPLE_KEXT_OVERRIDE;
	void free(void) APPLE_KEXT_OVERRIDE;
	IOReturn clientClose(void) APPLE_KEXT_OVERRIDE;
	IOReturn clientDied(void) APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(AppleBasebandPCIUserClient, HakiosBasebandClient);

bool
AppleBasebandPCIUserClient::initWithTask(task_t task, void *security, UInt32 type)
{
	if (!is_commcenter() || !HakiosBasebandClient::initWithTask(task, security, type)) {
		return false;
	}
	owner = task;
	own = IOLockAlloc();
	frames = (struct frame *)IOMallocData(FRAMES * sizeof(*frames));
	give_call = thread_call_allocate(&AppleBasebandPCIUserClient::giveCall, this);
	return own != NULL && frames != NULL && give_call != NULL;
}

void
AppleBasebandPCIUserClient::free(void)
{
	if (give_call != NULL) {
		thread_call_free(give_call);
	}
	if (frames != NULL) {
		IOFreeData(frames, FRAMES * sizeof(*frames));
	}
	if (own != NULL) {
		IOLockFree(own);
	}
	HakiosBasebandClient::free();
}

/* The answers go after the write that asked has returned, as a modem's do */
void
AppleBasebandPCIUserClient::giveCall(thread_call_param_t me, __unused thread_call_param_t unused)
{
	AppleBasebandPCIUserClient *c = (AppleBasebandPCIUserClient *)me;

	c->give();
	c->release();
}

void
AppleBasebandPCIUserClient::giveLater(void)
{
	retain();
	if (thread_call_enter(give_call)) {     /* it was waiting already, with its own reference */
		release();
	}
}

/* `own` is held */
void
AppleBasebandPCIUserClient::queue(const uint8_t *b, uint32_t n)
{
	struct frame *f = &frames[(first + frames_n) % FRAMES];

	if (!opened || n == 0 || n > QMI_ROOM) {
		return;
	}
	if (frames_n == FRAMES) {
		cell_say("s10_cell: an answer is lost: CommCenter does not read\n");
		return;
	}
	memcpy(f->b, b, n);
	f->n = n;
	frames_n++;
	IOLockWakeup(own, &frames_n, false);
}

void
AppleBasebandPCIUserClient::give(void)
{
	for (;;) {
		struct pending p;
		struct frame f;
		IOMemoryDescriptor *md;
		io_user_reference_t n = 0;
		IOReturn r;

		IOLockLock(own);
		if (frames_n == 0 || reads_n == 0) {
			IOLockUnlock(own);
			return;
		}
		p = reads[0];
		memmove(reads, reads + 1, --reads_n * sizeof(reads[0]));
		f = frames[first];
		(void)memset_s(&frames[first], sizeof(f), 0, sizeof(f));
		first = (first + 1) % FRAMES;
		frames_n--;
		IOLockUnlock(own);

		md = f.n > p.room ? NULL : IOMemoryDescriptor::withAddressRange(p.at, f.n, kIODirectionIn, owner);
		r = md != NULL ? md->prepare() : kIOReturnNoSpace;
		if (r == kIOReturnSuccess) {
			n = md->writeBytes(0, f.b, f.n);
			md->complete();
			r = n == f.n ? kIOReturnSuccess : kIOReturnVMError;
		}
		(void)memset_s(&f, sizeof(f), 0, sizeof(f));    /* it may hold the IMEI */
		OSSafeReleaseNULL(md);
		(void)sendAsyncResult64(p.reference, r, &n, 1);
		releaseAsyncReference64(p.reference);
	}
}

/* No read stays: ended with "aborted", or only forgotten when the program is gone */
void
AppleBasebandPCIUserClient::end(bool send)
{
	struct pending p[READS];
	uint32_t n;

	IOLockLock(own);
	n = reads_n;
	memcpy(p, reads, n * sizeof(p[0]));
	reads_n = 0;
	IOLockUnlock(own);
	for (uint32_t i = 0; i < n; i++) {
		io_user_reference_t none = 0;

		if (send) {
			(void)sendAsyncResult64(p[i].reference, kIOReturnAborted, &none, 1);
		}
		releaseAsyncReference64(p[i].reference);
	}
}

/* the list holds a reference */
static void
pipe_list(AppleBasebandPCIUserClient *c, bool add)
{
	bool done = false;

	IOLockLock(lock);
	for (uint32_t i = 0; i < PIPE_CLIENTS; i++) {
		if (pipes[i] == (add ? NULL : c)) {
			pipes[i] = add ? c : NULL;
			done = true;
			break;
		}
	}
	if (done && add) {
		c->retain();
	}
	IOLockUnlock(lock);
	if (done && !add) {
		c->release();
	}
}

IOReturn
AppleBasebandPCIUserClient::clientClose(void)
{
	pipe_list(this, false);
	IOLockLock(own);
	opened = false;
	IOLockUnlock(own);
	end(true);
	return HakiosBasebandClient::clientClose();
}

IOReturn
AppleBasebandPCIUserClient::clientDied(void)
{
	pipe_list(this, false);
	IOLockLock(own);
	opened = false;
	IOLockUnlock(own);
	end(false);
	return HakiosBasebandClient::clientDied();
}

static void
log_once(uint8_t service, uint16_t what, bool good)
{
	uint32_t i = 0;
	bool first;

	IOLockLock(lock);
	while (i < asked_n && (asked[i].service != service || asked[i].what != what)) {
		i++;
	}
	first = i == asked_n && asked_n < sizeof(asked) / sizeof(asked[0]);
	if (first) {
		asked[asked_n++] = { service, what, 0 };
	}
	if (i < asked_n) {
		asked[i].times++;
	}
	IOLockUnlock(lock);
	if (first) {
		cell_say("s10_cell: iOS asks %02x %04x: %s\n", service, what, good ? "answered" : "not supported");
	}
}

/* The modem was turned on or off: how often each was asked until now, eight to a line, and the count begins again. `lock` is held */
static void
log_counts(bool was_on)
{
	char line[160];
	int n = 0;

	for (uint32_t i = 0; i < asked_n; i++) {
		n += scnprintf(line + n, sizeof(line) - (size_t)n, " %02x %04x x%u,", asked[i].service, asked[i].what, asked[i].times);
		if (i % 8 == 7 || i + 1 == asked_n) {
			cell_say("s10_cell: asked while the modem was %s:%s\n", was_on ? "on" : "off", line);
			n = 0;
		}
	}
	asked_n = 0;
}

/* how often iOS asked this one since the modem came on (log_counts() begins the count again) */
static uint32_t
ask_times(uint8_t service, uint16_t what)
{
	uint32_t times = 0;

	IOLockLock(lock);
	for (uint32_t i = 0; i < asked_n; i++) {
		if (asked[i].service == service && asked[i].what == what) {
			times = asked[i].times;
			break;
		}
	}
	IOLockUnlock(lock);
	return times;
}

IOReturn
AppleBasebandPCIUserClient::writes(IOExternalMethodArguments *a)
{
	const bool async = a->asyncWakePort != MACH_PORT_NULL;
	IOMemoryDescriptor *md = NULL;
	uint8_t answer[QMI_ROOM], service = 0, *f;
	IOReturn r = kIOReturnSuccess;
	uint16_t what = 0;
	uint32_t n, out;
	bool good = false;

	if (async) {
		if (a->scalarInputCount < 2 || a->scalarInput[1] == 0 || a->scalarInput[1] > FRAME_ROOM) {
			return kIOReturnBadArgument;
		}
		n = (uint32_t)a->scalarInput[1];
		if ((md = IOMemoryDescriptor::withAddressRange(a->scalarInput[0], n, kIODirectionOut, owner)) == NULL) {
			return kIOReturnNoMemory;
		}
	} else if (a->structureInputDescriptor != NULL) {
		md = a->structureInputDescriptor;
		md->retain();
		if (md->getLength() > FRAME_ROOM) {
			md->release();
			return kIOReturnBadArgument;
		}
		n = (uint32_t)md->getLength();
	} else {
		n = a->structureInputSize;
	}
	if (n == 0 || (f = (uint8_t *)IOMallocData(n)) == NULL) {
		OSSafeReleaseNULL(md);
		return n == 0 ? kIOReturnBadArgument : kIOReturnNoMemory;
	}
	if (md == NULL) {
		memcpy(f, a->structureInput, n);
	} else if ((r = md->prepare()) == kIOReturnSuccess) {
		r = md->readBytes(0, f, n) == n ? kIOReturnSuccess : kIOReturnVMError;
		md->complete();
	}
	OSSafeReleaseNULL(md);
	if (r == kIOReturnSuccess) {
		char imei[16] = "";
		const bool known = with_imei && hakios_s10_imei(imei);
		struct hakios_cp_service net = {};
		struct hakios_cp_card card = {};
		const bool card_ok = hakios_s10_card(&card);
		const struct qmi_phone phone = { hakios_s10_sim(), known ? imei : NULL, hakios_s10_service(&net) ? &net : NULL,
		    hakios_s10_pin, card_ok ? &card : NULL };

		IOLockLock(own);
		out = qmi_answer(&talk, f, n, answer, &phone, &service, &what, &good);
		queue(answer, out);
		IOLockUnlock(own);
		(void)memset_s(imei, sizeof(imei), 0, sizeof(imei));
		(void)memset_s(answer, sizeof(answer), 0, sizeof(answer));
		(void)memset_s(&net, sizeof(net), 0, sizeof(net));
		(void)memset_s(&card, sizeof(card), 0, sizeof(card));
		if (out != 0 || good) {         /* good alone: a PIN, answered once the SIM said what became of it */
			log_once(service, what, good);
			giveLater();
		}
	}
	(void)memset_s(f, n, 0, n);             /* a PIN may have been in it */
	IOFreeData(f, n);
	if (r == kIOReturnSuccess && async) {
		io_user_reference_t written = n;

		(void)sendAsyncResult64(a->asyncReference, kIOReturnSuccess, &written, 1);
		releaseAsyncReference64(a->asyncReference);
	}
	return r;
}

/* a read that waits, 2 s at most */
IOReturn
AppleBasebandPCIUserClient::readsNow(IOExternalMethodArguments *a)
{
	IOReturn r = kIOReturnTimeout;
	struct frame f = { 0 };
	uint64_t deadline;

	IOLockLock(own);
	if (frames_n == 0) {
		clock_interval_to_deadline(2000, kMillisecondScale, &deadline);
		(void)IOLockSleepDeadline(own, &frames_n, deadline, THREAD_ABORTSAFE);
	}
	if (frames_n != 0) {
		f = frames[first];
		(void)memset_s(&frames[first], sizeof(f), 0, sizeof(f));
		first = (first + 1) % FRAMES;
		frames_n--;
		r = kIOReturnSuccess;
	}
	IOLockUnlock(own);
	if (a->structureOutputDescriptor != NULL) {
		IOMemoryDescriptor *md = a->structureOutputDescriptor;

		if (r == kIOReturnSuccess && f.n > md->getLength()) {
			r = kIOReturnNoSpace;
		} else if (r == kIOReturnSuccess && (r = md->prepare()) == kIOReturnSuccess) {
			r = md->writeBytes(0, f.b, f.n) == f.n ? kIOReturnSuccess : kIOReturnVMError;
			md->complete();
		}
		a->structureOutputDescriptorSize = r == kIOReturnSuccess ? f.n : 0;
	} else {
		if (r == kIOReturnSuccess && (a->structureOutput == NULL || f.n > a->structureOutputSize)) {
			r = kIOReturnNoSpace;
		}
		if (r == kIOReturnSuccess) {
			memcpy(a->structureOutput, f.b, f.n);
		}
		a->structureOutputSize = r == kIOReturnSuccess ? f.n : 0;
	}
	(void)memset_s(&f, sizeof(f), 0, sizeof(f));
	return r;
}

IOReturn
AppleBasebandPCIUserClient::asks(uint32_t selector, IOExternalMethodArguments *a)
{
	const bool async = a->asyncWakePort != MACH_PORT_NULL;
	io_user_reference_t none = 0;
	bool fresh;

	switch (selector) {
	case 0:                         /* open */
		IOLockLock(own);
		fresh = !opened;
		if (fresh) {
			opened = true;
			first = frames_n = 0;
			memset(&talk, 0, sizeof(talk));
		}
		IOLockUnlock(own);
		if (fresh) {
			pipe_list(this, true);
		}
		return kIOReturnSuccess;
	case 1:                         /* close */
		pipe_list(this, false);
		IOLockLock(own);
		opened = false;
		IOLockUnlock(own);
		end(true);
		return kIOReturnSuccess;
	case 2:
		return writes(a);
	case 3:
		if (!async) {
			return readsNow(a);
		}
		if (a->scalarInputCount < 2) {
			return kIOReturnBadArgument;
		}
		IOLockLock(own);
		if (!opened || reads_n == READS) {
			IOLockUnlock(own);
			return kIOReturnNoResources;
		}
		bcopy(a->asyncReference, reads[reads_n].reference, sizeof(OSAsyncReference64));
		reads[reads_n].at = a->scalarInput[0];
		reads[reads_n++].room = (uint32_t)a->scalarInput[1];
		IOLockUnlock(own);
		giveLater();
		return kIOReturnSuccess;
	case 6:                         /* stop the reads, start: done at once */
		end(true);
		OS_FALLTHROUGH;
	case 7:
		if (async) {
			(void)sendAsyncResult64(a->asyncReference, kIOReturnSuccess, &none, 1);
			releaseAsyncReference64(a->asyncReference);
		}
		return kIOReturnSuccess;
	default:
		return kIOReturnUnsupported;
	}
}

/* true: this connection has a client that wanted to hear it */
bool
AppleBasebandPCIUserClient::simChanged(uint32_t sim)
{
	uint8_t b[QMI_ROOM];
	uint32_t n;

	IOLockLock(own);
	n = opened ? qmi_sim_changed(&talk, b, sim) : 0;
	queue(b, n);
	IOLockUnlock(own);
	giveLater();
	return n != 0;
}

/* the modem's numbers are known: true: this connection had asked before that, and is told to start afresh */
bool
AppleBasebandPCIUserClient::started(void)
{
	uint8_t b[QMI_ROOM];
	uint32_t n;

	IOLockLock(own);
	n = opened ? qmi_started(&talk, b) : 0;
	queue(b, n);
	IOLockUnlock(own);
	giveLater();
	return n != 0;
}

/* the PIN's question answered, if one waits and its end is known; then the network and its signal, where they are not what was told last */
void
AppleBasebandPCIUserClient::look(uint32_t sim, uint32_t pin, const struct hakios_cp_service *net)
{
	uint8_t b[QMI_ROOM];
	uint32_t n, told = 0;

	IOLockLock(own);
	if (opened) {
		n = qmi_pin_told(&talk, b, sim, pin);
		queue(b, n);
		told |= n != 0 ? 1 : 0;
		n = qmi_net_changed(&talk, b, net);
		queue(b, n);
		told |= n != 0 ? 2 : 0;
		n = qmi_signal_changed(&talk, b, net);
		queue(b, n);
		told |= n != 0 ? 4 : 0;
		if (sim != QMI_NO_MODEM) {
			n = qmi_activation(&talk, b, sim);
			queue(b, n);
			told |= n != 0 ? 8 : 0;
		}
	}
	IOLockUnlock(own);
	(void)memset_s(b, sizeof(b), 0, sizeof(b));
	if ((told & 8) != 0) {
		cell_say("s10_cell: iOS is told the SIM is provisioned (BSP 0xb00c, %s)\n", (uint8_t)(sim >> 8) == 0 || (uint8_t)(sim >> 8) == 0x82 || (uint8_t)(sim >> 8) == 0x83 ? "open" : "locked");
	}
	if ((told & 1) != 0) {
		cell_say("s10_cell: iOS is told what became of the PIN: %s\n", pin == CP_PIN_RIGHT ? "right" : pin == CP_PIN_WRONG ? "wrong" : "not known, or not sent");
	}
	if ((told & 2) != 0) {                  /* the modem's states; not which network */
		cell_say("s10_cell: iOS is told the registration: radio %x %x, state %u %u, a network's code: %s\n", net != NULL ? net->kind[0] : 0,
		    net != NULL ? net->kind[1] : 0, net != NULL ? net->state[0] : 0, net != NULL ? net->state[1] : 0,
		    net != NULL && net->code[0] != 0 ? "yes" : "no");
	}
	if (told != 0) {
		giveLater();
	}
}

void
AppleBasebandPCIUserClient::reset_bsp_sent(void)
{
	talk.bsp_sent = false;
}

/* every second: whoever wants to hear of the SIM is told when its state is another, and who asked for the IMEI too early, when it is known */
static void
look_at_sim(__unused thread_call_param_t p, __unused thread_call_param_t q)
{
	static uint32_t last = QMI_NO_MODEM;
	static bool last_known;
	static uint32_t last_open;
	static uint32_t hold_n;             /* looks in a row the open state was held while the card was being read */
	const uint32_t was = last;
	uint32_t sim = hakios_s10_sim();
	char imei[16] = "";
	const bool known = with_imei && hakios_s10_imei(imei);
	uint32_t pin = hakios_s10_pin_result();
	struct hakios_cp_service net = {};
	const bool there = hakios_s10_service(&net);
	struct hakios_cp_card card = {};
	const bool card_ok = hakios_s10_card(&card);
	uint32_t told = 0, afresh = 0, open = 0;
	uint64_t deadline;

	(void)memset_s(imei, sizeof(imei), 0, sizeof(imei));
	/*
	 * The card's files take a moment to be read after the SIM opens, and CommCenter reads them at once, as soon as it is
	 * told the SIM is open (boot-hw99: it asked before the read was over, was told "not ready", and never again): hold
	 * the state of the moment before for a few looks, so the open state, the PIN's result and the BSP all arrive together
	 * with the card's own bytes.
	 */
	if (!card_ok && sim != QMI_NO_MODEM && (sim & 0xFF) == 0 && was != QMI_NO_MODEM && (was & 0xFF) != 0) {
		if (hold_n < 5) {
			hold_n++;
			sim = was;
			pin = CP_PIN_NONE;
		}
	} else {
		hold_n = 0;
	}
	/* SIM goes from locked (key != 0) to open (key == 0): re-send BSP so
	 * CommCenter sees "provisioned" instead of "not provisioned". */
	const bool sim_just_opened = was != QMI_NO_MODEM && (was & 0xFF) != 0 && (sim & 0xFF) == 0;
	IOLockLock(lock);
	for (uint32_t i = 0; i < PIPE_CLIENTS; i++) {
		if (pipes[i] != NULL) {
			if (sim_just_opened)
				pipes[i]->reset_bsp_sent();
			pipes[i]->look(sim, pin, there ? &net : NULL);
		}
	}
	IOLockUnlock(lock);
	(void)memset_s(&net, sizeof(net), 0, sizeof(net));
	/* count open pipes first: when CommCenter opens its first pipe after the modem, resend the current SIM state */
	IOLockLock(lock);
	for (uint32_t i = 0; i < PIPE_CLIENTS; i++) {
		if (pipes[i] != NULL)
			open++;
	}
	IOLockUnlock(lock);
	const bool pipes_new = open > 0 && last_open == 0;

	if (sim != last || known != last_known || pipes_new) {
		IOLockLock(lock);
		if ((sim == QMI_NO_MODEM) != (was == QMI_NO_MODEM)) {
			log_counts(was != QMI_NO_MODEM);
		}
		for (uint32_t i = 0; i < PIPE_CLIENTS; i++) {
			if (pipes[i] != NULL) {
				told += (sim != was || pipes_new) && pipes[i]->simChanged(sim);
				afresh += known && (!last_known || pipes_new) && pipes[i]->started();
			}
		}
		IOLockUnlock(lock);
		if (sim == QMI_NO_MODEM) {
			cell_say("s10_cell: the modem is off: told to %u of %u connections\n", told, open);
		} else if (sim != was || pipes_new) {
			cell_say("s10_cell: SIM state %x %x: told to %u of %u connections%s\n", sim >> 8 & 0xFF, sim & 0xFF, told, open, pipes_new ? " (resent: pipes just opened)" : "");
		}
		if (known && (!last_known || pipes_new)) {
			cell_say("s10_cell: IMEI known: %u of %u connections start afresh to ask for it\n", afresh, open);
		}
		last = sim;
		last_known = known;
	}
	last_open = open;
	{
		static uint32_t looks;
		static bool last_card;

		if (card_ok != last_card) {
			unsigned read = 0;

			for (unsigned i = 0; i < CP_EF_COUNT; i++) {
				read += card.ef[i].known != 0;
			}
			if (card_ok) {
				cell_say("s10_cell: SIM's real files read: %u/%u, operator %s, IMSI %s, ICCID %s\n", read, CP_EF_COUNT,
				    card.code[0] != 0 ? "read" : "NOT read", card.imsi_n != 0 ? "read" : "NOT read",
				    card.iccid_raw_n != 0 ? "read" : "NOT read");
			} else {
				cell_say("s10_cell: SIM's real files not ready\n");
			}
			last_card = card_ok;
		}
		(void)memset_s(&card, sizeof(card), 0, sizeof(card));
		if ((looks++ % 30) == 0) {
			struct hakios_cp_service hb = {};
			const bool hb_net = hakios_s10_service(&hb);

			cell_say("s10_cell: heartbeat: sim %s, reg %u %u code %s, card %s, uim reads x%u attrs x%u records x%u, looked %u\n",
			    sim == QMI_NO_MODEM ? "off" : "on", hb_net ? hb.state[0] : 0, hb_net ? hb.state[1] : 0,
			    hb_net && hb.code[0] != 0 ? "yes" : "no", card_ok ? "ready" : "not ready",
			    ask_times(QMI_UIM, 0x20), ask_times(QMI_UIM, 0x24), ask_times(QMI_UIM, 0x21), looks);
			(void)memset_s(&hb, sizeof(hb), 0, sizeof(hb));
		}
	}
	clock_interval_to_deadline(SIM_EVERY, kMillisecondScale, &deadline);
	thread_call_enter_delayed(sim_call, deadline);
}

/* ---- the start ---- */

static IOService *
publish(IOService *parent, const char *name, const char *client, const char *protocol = NULL, uint32_t index = 0)
{
	OSObject *made = OSMetaClass::allocClassWithName(name);
	IOService *s = OSDynamicCast(IOService, made);

	if (s == NULL || !s->init()) {
		OSSafeReleaseNULL(made);
		cell_say("s10_cell: no %s\n", name);
		return NULL;
	}
	if (client != NULL) {
		s->setProperty(kIOUserClientClassKey, client);
	}
	if (protocol != NULL) {
		s->setProperty("ABPInterfaceProtocol", protocol);
		s->setProperty("ABPInterfaceIndex", (unsigned long long)index, 32);
	}
	if (strcmp(name, "AppleBasebandPCIControl") == 0) {
		s->setProperty("bootstage", 2ULL, 32);          /* 2: up */
	} else if (strcmp(name, "ApplePPM") == 0) {
		s->setProperty("CPMSSupported", 1ULL, 32);
		s->setProperty("CPMSThermalOnlyDevice", 0ULL, 32);
	}
	if (!s->attach(parent)) {
		s->release();
		return NULL;
	}
	if (!s->start(parent)) {
		s->detach(parent);
		s->release();
		return NULL;
	}
	if (strcmp(name, "HakiosBasebandNub") != 0) {
		s->registerService();
	}
	return s;                       /* its reference is kept: these stay until the phone stops */
}

static void
data(IORegistryEntry *e, const char *key, const void *bytes, uint32_t n)
{
	OSData *d = OSData::withBytes(bytes, n);

	if (d != NULL) {
		e->setProperty(key, d);
		d->release();
	}
}

/* before launchd, from the platform's start: what reads the device tree reads it once */
void
BoardBasebandStart(IOService *platform)
{
	static const uint32_t config[10] = { 0xfa, 0x1f4, 0, 0x3e8, 0x64, 0x64, 0, 0, 0, 0x64 };        /* times in ms, an iPhone's */
	static const uint32_t three = 3, two = 2, zero = 0;
	IORegistryEntry *root, *product;
	IOService *nub, *control;
	uint32_t on = 0;

	if (!PE_parse_boot_argn("s10_cell", &on, sizeof(on)) || on == 0) {
		return;
	}
	with_imei = on >= 2;
	lock = IOLockAlloc();
	sim_call = thread_call_allocate(look_at_sim, NULL);
	reset_call = thread_call_allocate(say_message, (thread_call_param_t)(uintptr_t)BB_RESET);
	alive_call = thread_call_allocate(say_message, (thread_call_param_t)(uintptr_t)BB_ALIVE);
	no_budgets = OSNumber::withNumber(0ULL, 32);
	root = IORegistryEntry::fromPath("/", gIODTPlane);
	product = IORegistryEntry::fromPath("/product", gIODTPlane);
	nub = lock != NULL && sim_call != NULL && reset_call != NULL && alive_call != NULL && no_budgets != NULL && root != NULL && product != NULL ?
	    publish(platform, "HakiosBasebandNub", NULL) : NULL;
	baseband = nub != NULL ? publish(nub, "AppleBaseband", "AppleBasebandUserClient") : NULL;
	if (baseband == NULL) {
		OSSafeReleaseNULL(root);
		OSSafeReleaseNULL(product);
		cell_say("s10_cell: not started: iOS sees no modem\n");
		return;
	}
	nub->setName("baseband");
	data(nub, "compatible", "baseband,n41", sizeof("baseband,n41"));
	data(nub, "device_type", "baseband", sizeof("baseband"));
	data(nub, "config", config, sizeof(config));
	data(nub, "class", &three, sizeof(three));
	data(nub, "supports-cpms-via-spmi", &zero, sizeof(zero));
	data(nub, "smc-thermal-report-version", &two, sizeof(two));
	(void)nub->attachToParent(root, gIODTPlane);
	nub->registerService();
	data(product, "baseband-chipset", "mav20", sizeof("mav20"));
	root->release();
	product->release();

	publish(platform, "ApplePPM", "HakiosBasebandClient");
	publish(platform, "AppleIPAppender", "HakiosBasebandClient");
	if ((control = publish(platform, "AppleBasebandPCIControl", "HakiosBasebandClient")) != NULL) {
		publish(control, "AppleBasebandPCIInterface", "AppleBasebandPCIUserClient", "qmux1", 4);
		publish(control, "AppleBasebandPCIInterface", "AppleBasebandPCIUserClient", "qmux2", 5);
		publish(control, "AppleBasebandPCITrace", "HakiosBasebandClient");
		publish(control, "AppleBasebandPCIPDPManagerBase", "HakiosBasebandClient");
	}
	thread_call_enter(sim_call);
	cell_say("s10_cell: iOS is shown a modem; of it, the SIM's state, the network and its signal%s\n", with_imei ? ", and its IMEI" : "");
}
