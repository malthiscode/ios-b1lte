/*
 * CPU scanout bridge for the S10+ firmware-provided framebuffer. Physical
 * range, width, height and stride come from the loader/PE console, not A5.
 * AppleCLCD matches the samsung,beyond2lte-display arm-io nub.
 *
 * iOS 26.6.2 IOMobileFramebuffer client contract inspected locally:
 *   3 default IOSurface port; 4 swap id; 5 swap record (0x588 bytes)
 *   record +0x98 swap id, +0x9c surface IDs, +0xac source rects,
 *   +0x10c destination rects, +0x14c updated-layer mask, +0x150 disabled-layer mask (four layers).
 *   6 wait; 7 display id; 8 dimensions; 18 main; 28 dot pitch;
 *   72 notification control. Unsupported selectors return Unsupported.
 *
 * BGRA layers are copied without resizing. A 60 Hz software timer supplies
 * notification type 5, not hardware scanout synchronization. After the first
 * accepted copy only console drawing is suppressed; persistent logging and
 * panic drawing remain active. GPU acceleration is not provided.
 */
#include "B2LSurface.h"
#include "B2LPerf.h"
#include "B2LBlit.h"

#if defined(B2L)
#include <IOKit/IOService.h>
extern "C" void proc_selfname(char *buf, int size);
#include <arm64/b2l_diag.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/system.h>
#include <pexpert/pexpert.h>
#include <kern/clock.h>
#include <sys/proc.h>
#include <arm64/b2l_early.h>
#include "B2LPanel.h"   /* B1L-0371: DCS to the panel, brightness step 3 */
extern "C" void b2l_prof_start(void);   /* B1L-0113: osfmk/arm64/b2l_prof.c */

enum {
	kB2LFBGetLayerDefaultSurface  = 3,
	kB2LFBSwapBegin               = 4,
	kB2LFBSwapEnd                 = 5,
	kB2LFBSwapWait                = 6,
	kB2LFBGetID                   = 7,
	kB2LFBGetDisplaySize          = 8,
	kB2LFBIsMainDisplay           = 18,
	kB2LFBGetDotPitch             = 28,
	kB2LFBNotifications           = 72,
	kB2LFBFrameInfoDescriptor     = 74,
	kB2LFBSetContrast             = 84,
	kB2LFBSelectDisplay           = 88,
};

#define B2L_FB_SWAP_REC_SIZE          0x588
#define B2L_FB_LAYERS                 4
#define B2L_FB_NOTIFY_TYPES           8
#define B2L_FB_NOTIFY_VSYNC           5
#define B2L_FB_VSYNC_US               16667
#define B2L_FB_DOT_PITCH              522     /* S10+ panel; geometry still comes from GOP */
#define B2L_FB_FORMAT_BGRA            0x42475241
/* B1L-0429: macOS WindowServer's surface is '&BGA' (0x26424741, guacamole 0010): plain linear BGRA here */
#if XNU_TARGET_OS_OSX
#define B2L_FB_IS_BGRA(f)             ((f) == B2L_FB_FORMAT_BGRA || (f) == 0x26424741u)
#else
#define B2L_FB_IS_BGRA(f)             ((f) == B2L_FB_FORMAT_BGRA)
#endif

class IOMobileFramebuffer : public IOService {
	OSDeclareDefaultStructors(IOMobileFramebuffer);
};

OSDefineMetaClassAndStructors(IOMobileFramebuffer, IOService);

class IOMobileFramebufferUserClient;

class AppleCLCD : public IOMobileFramebuffer {
	OSDeclareDefaultStructors(AppleCLCD);

	IOWorkLoop         *fWorkLoop;
	IOTimerEventSource *fVsync;
	uint64_t            fVsyncCount;

	static void vsyncFired(OSObject *owner, IOTimerEventSource *sender);

public:
	uint64_t      fPhys;
	uint32_t      fWidth, fHeight, fRowBytes;
	/* Size reported to userland. b2l_fb_lw/b2l_fb_lh select a smaller CPU
	 * canvas that swap() scales to the panel; otherwise it is the panel. */
	uint32_t      fLogicalW, fLogicalH;
	bool          fScaled;
	uintptr_t     fPixels;          /* kernel mapping of the panel memory */
	IOMemoryMap  *fMap;
	B2LSurface *fSurface;         /* the panel memory as an IOSurface */
	B2LSurface *fClientSurface;   /* B1L-0097: the default surface handed out: ordinary memory, never the panel's */
	IOLock       *fLock;            /* swaps and client list */
	OSArray      *fClients;
	uint32_t      fSwapID;
	bool          fConsolePaused;

	bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	void addClient(IOMobileFramebufferUserClient *client);
	void removeClient(IOMobileFramebufferUserClient *client);
	void swap(const uint8_t *rec);
	IOReturn setProperties(OSObject *properties) APPLE_KEXT_OVERRIDE;
};

OSDefineMetaClassAndStructors(AppleCLCD, IOMobileFramebuffer);

/* B1L-0363 (brightness, step 2: logged only): what iOS 26 sets on the display service */
IOReturn
AppleCLCD::setProperties(OSObject *properties)
{
	static unsigned logged;
	OSDictionary *d = OSDynamicCast(OSDictionary, properties);
	if (d && logged < 60) {
		OSSerialize *s = OSSerialize::withCapacity(512);
		if (s && d->serialize(s)) {
			char name[32], text[300];
			proc_selfname(name, sizeof(name));
			strlcpy(text, s->text(), sizeof(text));
			for (char *c = text; *c; c++) if (*c == '\n' || *c == '\t') *c = ' ';
			logged++;
			b2l_diag_record("B2L BL: %s setProperties on AppleCLCD %s\n", name, text);
		}
		OSSafeReleaseNULL(s);
	}
	return kIOReturnSuccess;
}

class IOMobileFramebufferUserClient : public IOUserClient {
	OSDeclareDefaultStructors(IOMobileFramebufferUserClient);

public:
	AppleCLCD          *fFB;
	task_t              fTask;
	mach_port_t         fPort;
	io_user_reference_t fFunc[B2L_FB_NOTIFY_TYPES];
	io_user_reference_t fRefcon[B2L_FB_NOTIFY_TYPES];

	bool initWithTask(task_t owningTask, void *securityID, UInt32 type) APPLE_KEXT_OVERRIDE;
	bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	IOReturn clientClose(void) APPLE_KEXT_OVERRIDE;
	IOReturn registerNotificationPort(mach_port_t port, UInt32 type,
	    io_user_reference_t refCon) APPLE_KEXT_OVERRIDE;
	IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
	    IOExternalMethodDispatch *dispatch, OSObject *target,
	    void *reference) APPLE_KEXT_OVERRIDE;
	void notify(uint32_t type, const uint64_t *values, uint32_t count);
};

OSDefineMetaClassAndStructors(IOMobileFramebufferUserClient, IOUserClient);

static uint32_t b2l_fb_shown_id;   /* B1L-0455 */
#if XNU_TARGET_OS_OSX
#include <sys/sysctl.h>
/* B1L-0472: draw the pointer layer over layer 0 (off by default; console: sysctl kern.b2l_fb_cursor=1) */
static unsigned int gB2LFbCursor = 0;
SYSCTL_UINT(_kern, OID_AUTO, b2l_fb_cursor, CTLFLAG_RW | CTLFLAG_KERN | CTLFLAG_LOCKED, &gB2LFbCursor, 0,
    "B1L-0472: 1 compose the pointer layer over layer 0");
#endif
/* B1L-0096: the zero-copy display, below */
static void b2l_zc_init(uint64_t panel);
static bool b2l_zc_show(uint64_t phys, uint32_t bytesPerRow);
static void b2l_zc_hold(B2LSurface *s);   /* B1L-0483 */
static void b2l_zc_note_shown(uint32_t id);   /* B1L-0486 */
static void b2l_zc_swap_wait(void);   /* B1L-0488 */
static unsigned b2l_fb_vsync_notes;   /* B1L-0484: vsync notifications handed to clients (enabled or not) */
/* B1L-0432: the row pitch the pixels really have. macOS WindowServer's '&BGA' frames carry a surface bytesPerRow of
 * width*4 but one plane padded wider (5888 for 1440), which the GPU writes at (guacamole macos27/0017 sweet_fb_bpr). */
static inline uint32_t
b2l_fb_bpr(const B2LSurface *s)
{
#if XNU_TARGET_OS_OSX
	if (s->planeCount == 1 && s->planes[0].bytesPerRow >= s->width * s->bytesPerElement) {
		return s->planes[0].bytesPerRow;
	}
#endif
	return s->bytesPerRow;
}
static bool b2l_zc_active(void);
bool HakiosMaliDrawn(B2LSurface *surface, uint64_t milliseconds);

/* B1L-0479: frames not shown because their GPU job had not finished in 100 ms */
static unsigned b2l_fb_undrawn;
static void
b2l_fb_note_undrawn(void)
{
	unsigned n = __atomic_add_fetch(&b2l_fb_undrawn, 1, __ATOMIC_RELAXED);
	if (n <= 8 || (n & 63) == 0) {
		IOLog("B2L FB: B1L-0479 frame %u not shown: its GPU job was not done in 100 ms\n", n);
	}
}

/* B1L-0361 (brightness, step 2 of the brief: requests logged, nothing sent to the panel). As ios-pipa 0154 (MIT,
 * SweetFramebuffer.cpp): an AppleARMBacklight under AppleCLCD, backlight-control true, IODisplayParameters
 * brightness {0, 255, value}; CoreBrightness sets "brightness" (0..255) and "FadePeriod" (s, 16.16).
 * Boot-arg b2l_backlight=0 leaves it out. */
class AppleARMBacklight : public IOService {
	OSDeclareDefaultStructors(AppleARMBacklight);
	uint32_t fLogged;
public:
	void publish(uint32_t value);
	IOReturn setProperties(OSObject *properties) APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(AppleARMBacklight, IOService);

/* B1L-0366: iOS 26's BrightnessControl.framework (BCAppleBacklightBrtControl initWithService:, 23G90) reads
 * IODisplayParameters brightness{min,max}, BrightnessMilliNits{min,max,value} and BrightnessMicroAmps{min,max};
 * a missing one is a NULL number: backboardd's SIGSEGV in 0361. Nits range: shortcut: 2..500 nits, a guess
 * until the S6E3HA9's table is read (step 3). */
static void
b2l_bl_range(OSDictionary *parameters, const char *key, uint64_t lo, uint64_t hi, uint64_t now)
{
	OSDictionary *d = OSDictionary::withCapacity(3);
	OSNumber *a = OSNumber::withNumber(lo, 32), *b = OSNumber::withNumber(hi, 32), *c = OSNumber::withNumber(now, 32);
	if (d && a && b && c) {
		d->setObject("min", a);
		d->setObject("max", b);
		d->setObject("value", c);
		parameters->setObject(key, d);
	}
	OSSafeReleaseNULL(a); OSSafeReleaseNULL(b); OSSafeReleaseNULL(c); OSSafeReleaseNULL(d);
}

void
AppleARMBacklight::publish(uint32_t value)
{
	OSDictionary *parameters = OSDictionary::withCapacity(3);
	if (parameters) {
		b2l_bl_range(parameters, "brightness", 0, 255, value);
		b2l_bl_range(parameters, "BrightnessMilliNits", 1000, 1060000, 1000 + (uint64_t)value * 1059000 / 255);   /* d94ap user-accessible-max-nits 1060 */
		b2l_bl_range(parameters, "BrightnessMicroAmps", 0, 1000, (uint64_t)value * 1000 / 255);
		setProperty("IODisplayParameters", parameters);
	}
	OSSafeReleaseNULL(parameters);
}

/* logged only (brief step 2): every property iOS sets, 80 lines at most */
IOReturn
AppleARMBacklight::setProperties(OSObject *properties)
{
	OSDictionary *d = OSDynamicCast(OSDictionary, properties);
	if (!d) return kIOReturnBadArgument;
	/* B1L-0372 (step 4): the wish goes to the panel thread (B2LPanel.h); the NVRAM value, sent at boot, is the
	 * brightness iOS kept from before the reboot and only counts until a live brightness-nits comes */
	OSNumber *nits = OSDynamicCast(OSNumber, d->getObject("brightness-nits"));
	OSNumber *kept = OSDynamicCast(OSNumber, d->getObject("DisplayBrightnessNitsNVRAM"));
	if (nits) b2l_panel_request(nits->unsigned32BitValue(), false);
	if (kept) b2l_panel_request(kept->unsigned32BitValue(), true);
	if (!nits && fLogged < 80) {   /* B1L-0372: the panel thread logs the nits, not this */
		OSSerialize *s = OSSerialize::withCapacity(512);
		if (s && d->serialize(s)) {
			char name[32], text[300];
			proc_selfname(name, sizeof(name));
			strlcpy(text, s->text(), sizeof(text));
			for (char *c = text; *c; c++) if (*c == '\n' || *c == '\t') *c = ' ';
			fLogged++;
			b2l_diag_record("B2L BL: %s sets %s\n", name, text);
		}
		OSSafeReleaseNULL(s);
	}
	return kIOReturnSuccess;
}

bool
AppleCLCD::start(IOService *provider)
{
	PE_Video video;

	if (!IOService::start(provider)) {
		return false;
	}
	PE_current_console(&video);
	uint64_t mapped_bytes=0;
    if(!b2l_early_range(&fPhys,&mapped_bytes))return false;
	fWidth = (uint32_t)video.v_width;
	fHeight = (uint32_t)video.v_height;
	fRowBytes = (uint32_t)video.v_rowBytes;
	if (fPhys == 0 || fWidth == 0 || fHeight == 0 || fWidth>8192 || fHeight>8192 || fRowBytes < fWidth * 4 || (uint64_t)fRowBytes*fHeight>mapped_bytes) {
		IOLog("B2L FB: no boot framebuffer\n");
		return false;
	}
	fLogicalW = fWidth;
	fLogicalH = fHeight;
	fScaled = false;
	uint32_t lw = 0, lh = 0;
	if (PE_parse_boot_argn("b2l_fb_lw", &lw, sizeof(lw)) &&
	    PE_parse_boot_argn("b2l_fb_lh", &lh, sizeof(lh))) {
		/* At most 2x downscaling, and never larger than the panel. */
		if (lw >= fWidth / 2 && lw <= fWidth && lh >= fHeight / 2 && lh <= fHeight) {
			fLogicalW = lw;
			fLogicalH = lh;
			fScaled = lw != fWidth || lh != fHeight;
		} else {
			IOLog("B2L FB: ignoring logical size %ux%u for %ux%u panel\n", lw, lh, fWidth, fHeight);
		}
	}
	fLock = IOLockAlloc();
	fClients = OSArray::withCapacity(4);
	/* The default surface must have the presented size: a mismatch leaves
	 * every swap layer empty. Scaled, it is the panel's top-left part. */
	fSurface = b2l_surface_create_physical(fPhys, fLogicalW, fLogicalH, fRowBytes, B2L_FB_FORMAT_BGRA);
	fPixels = fSurface != NULL ? fSurface->kernelAddress() : 0;
	if (fSurface != NULL && !fScaled) {   /* B1L-0096 */
		b2l_zc_init(fPhys);
		b2l_surface_set_scanout_shape(fWidth, fHeight, fRowBytes, b2l_zc_active());
	}
	/* B1L-0097: backboardd drew into the panel memory itself when given it as the default surface -- every element seen
	 * appearing one after the other. It gets ordinary memory of the same shape, shown like any other surface. */
	fClientSurface = fSurface != NULL ? b2l_surface_create_memory(fLogicalW, fLogicalH, fRowBytes, B2L_FB_FORMAT_BGRA,
	    b2l_zc_active()) : NULL;
	IOLog("B2L FB: default surface for clients: %s (id %u, scan-out %#llx)\n",
	    fClientSurface != NULL ? "its own memory" : "the panel memory",
	    fClientSurface != NULL ? fClientSurface->id : (fSurface != NULL ? fSurface->id : 0),
	    fClientSurface != NULL ? (unsigned long long)fClientSurface->scanoutPhys : 0ULL);
	fWorkLoop = IOWorkLoop::workLoop();
	if (fLock == NULL || fClients == NULL || fPixels == 0 || fWorkLoop == NULL) {
		IOLog("B2L FB: setup failed\n");
		OSSafeReleaseNULL(fSurface);    /* stays published: also held by the table */
		OSSafeReleaseNULL(fWorkLoop);
		return false;
	}
	fVsync = IOTimerEventSource::timerEventSource(this, &AppleCLCD::vsyncFired);
	if (fVsync == NULL || fWorkLoop->addEventSource(fVsync) != kIOReturnSuccess) {
		IOLog("B2L FB: no vsync timer\n");
		return false;
	}
	fVsync->setTimeoutUS(B2L_FB_VSYNC_US);

	setProperty(kIOUserClientClassKey, "IOMobileFramebufferUserClient");
	setProperty("external", false);
#if XNU_TARGET_OS_OSX
	/* B1L-0431: macOS CoreDisplay takes the display's modes from TimingElements/ColorElements and its clock from
	 * IOMFBDisplayRefresh (2^-32 s units); without them WindowServer composes nothing (Language Chooser up, no
	 * swap). One fixed 60 Hz mode at the logical size; from hakios MiniIOMobileFramebuffer publishRefresh/publishModes
	 * as written in guacamole xnu/patches/0154. */
	{
		const uint32_t hz = 60;
		uint64_t ticks = 0;
		nanoseconds_to_absolutetime(NSEC_PER_SEC / hz, &ticks);
		const uint64_t interval = (1ULL << 32) / hz;
		OSDictionary *refresh = OSDictionary::withCapacity(4), *timing = OSDictionary::withCapacity(8);
		OSDictionary *horiz = OSDictionary::withCapacity(4), *vert = OSDictionary::withCapacity(4);
		OSDictionary *color = OSDictionary::withCapacity(8);
		OSArray *timings = OSArray::withCapacity(1), *colors = OSArray::withCapacity(1);
		if (refresh && timing && horiz && vert && color && timings && colors) {
			auto num = [](OSDictionary *d, const char *k, uint64_t v) {
				OSNumber *n = OSNumber::withNumber(v, 64);
				if (n) { d->setObject(k, n); n->release(); }
			};
			num(refresh, "displayMinRefreshInterval", interval);
			num(refresh, "displayMaxRefreshInterval", interval);
			num(refresh, "displayRefreshStep", interval);
			num(refresh, "displayRefreshStepMachTime", ticks);
			setProperty("IOMFBDisplayRefresh", refresh);
			num(color, "ID", 1); num(color, "PixelEncoding", 0); num(color, "Depth", 8);
			num(color, "Colorimetry", 1); num(color, "EOTF", 1); num(color, "DynamicRange", 0); num(color, "Score", 1);
			color->setObject("IsVirtual", kOSBooleanFalse);
			colors->setObject(color);
			num(horiz, "Active", fLogicalW); num(horiz, "Total", fLogicalW);
			num(horiz, "SyncRate", (uint64_t)hz << 16); num(horiz, "PreciseSyncRate", (uint64_t)hz << 16);
			num(vert, "Active", fLogicalH); num(vert, "Total", fLogicalH);
			num(vert, "SyncRate", (uint64_t)hz << 16); num(vert, "PreciseSyncRate", (uint64_t)hz << 16);
			num(timing, "ID", 1); num(timing, "Score", 1);
			timing->setObject("IsVirtual", kOSBooleanFalse);
			timing->setObject("IsOverscanned", kOSBooleanFalse);
			timing->setObject("HorizontalAttributes", horiz);
			timing->setObject("VerticalAttributes", vert);
			timing->setObject("ColorModes", colors);
			timings->setObject(timing);
			setProperty("TimingElements", timings);
			setProperty("ColorElements", colors);
			IOLog("B2L FB: B1L-0431 IOMFBDisplayRefresh %u Hz, one %ux%u mode\n", hz, fLogicalW, fLogicalH);
		}
		OSSafeReleaseNULL(refresh); OSSafeReleaseNULL(timing); OSSafeReleaseNULL(horiz); OSSafeReleaseNULL(vert);
		OSSafeReleaseNULL(color); OSSafeReleaseNULL(timings); OSSafeReleaseNULL(colors);
	}
#endif
#if XNU_TARGET_OS_OSX
	/* B1L-0432: VideoToolbox reads these as dictionaries (guacamole 0256: a number aborts mediaserverd per video) */
	{
		OSDictionary *align = OSDictionary::withCapacity(1), *stride = OSDictionary::withCapacity(1);
		OSNumber *n64 = OSNumber::withNumber(64ULL, 32);
		if (align != NULL && stride != NULL && n64 != NULL) {
			align->setObject("PlaneBaseAlignmentLinear", n64);
			stride->setObject("StrideLinearHorizontal", n64);
			setProperty("DisplayPipePlaneBaseAlignment", align);
			setProperty("DisplayPipeStrideRequirements", stride);
		}
		OSSafeReleaseNULL(align); OSSafeReleaseNULL(stride); OSSafeReleaseNULL(n64);
	}
#else
	setProperty("DisplayPipePlaneBaseAlignment", 64ULL, 32);
#endif
	{
		/* B1L-0363: iOS 26's QuartzCore matches the display by backlight-control (0361: a separate AppleARMBacklight
		 * crashed backboardd). Boot-arg b2l_clcd_backlight=0 leaves it out. */
		int on = 0;   /* B1L-0365: off by default, iOS crawls with it (0363/0364) */
		PE_parse_boot_argn("b2l_clcd_backlight", &on, sizeof(on));
		if (on) setProperty("backlight-control", true);
		b2l_diag_record("B2L BL: AppleCLCD backlight-control %s\n", on ? "set (requests logged only)" : "off");
	}
	registerService();
	b2l_prof_start();   /* B1L-0113: backboardd sampler */
	{
		int on = 1;   /* B1L-0370: back, with backlight-calibration-parameters (0368's SIGSEGV: calibration missing) */
		PE_parse_boot_argn("b2l_backlight", &on, sizeof(on));
		AppleARMBacklight *bl = on ? OSTypeAlloc(AppleARMBacklight) : NULL;
		bool ok = bl && bl->init() && bl->attach(this);
		if (ok) {
			bl->setProperty("backlight-control", true);
			/* B1L-0368: CoreBrightness's slider curve (DisplaySliderToLogicalBrightness read a NULL table: 0366's
			 * SIGSEGV); BrightnessControl reads backlight-marketing-table as u32 16.16 nits. Values of
			 * DeviceTree.d94ap 23G90 /backlight (101 points, 1..2175 nits), as the iPhone's driver publishes. */
			static const uint32_t b2l_bl_table[101] = {
				65536, 70778, 76677, 82575, 88473, 95027, 101580, 108134, 115343, 123207,
				130416, 138936, 148111, 160563, 177602, 199229, 228065, 265420, 313262, 377487,
				466616, 584581, 732037, 906362, 1106247, 1329070, 1573519, 1836974, 2119434, 2418278,
				2732851, 3061841, 3403284, 3755868, 4118937, 4489871, 4868014, 5252055, 5640683, 6031933,
				6424494, 6817710, 7209615, 7598243, 7983595, 8363048, 8735293, 9099673, 9454878, 9798287,
				10158080, 11047403, 11970805, 12930252, 13927710, 14964490, 16041246, 17160601, 18325176, 19533004,
				20789329, 22096117, 23452057, 24862392, 26327777, 27850833, 29431562, 31075860, 32785694, 34561720,
				36406558, 38324142, 40317747, 42389340, 44540887, 46777630, 49102192, 51517194, 54027223, 56635555,
				59347435, 62163517, 65091665, 68133191, 71295303, 74580623, 77995048, 81542512, 85230223, 89060802,
				93042769, 97181368, 101481840, 105950740, 110594621, 115420692, 120434851, 125646929, 131063480, 136691056,
				142540800
			};
			bl->setProperty("backlight-marketing-table", (void *)b2l_bl_table, sizeof(b2l_bl_table));
			/* B1L-0370: -[CBBacklightNode getBacklightCalibration:] (CoreBrightness 23G90) reads this dictionary,
			 * 16.16 integers; without it Display.m takes defaults and reads a NULL slider table (0366, 0368 SIGSEGV).
			 * Luminances from DeviceTree.d94ap /backlight (LmaxProduct 2175, LmidProduct 155, LminProduct 1 nits).
			 * shortcut: the currents (20 / 2 / 25 mA, 108.75 nits per mA) are made up, as nothing drives the panel
			 * from them yet; to be replaced if CoreBrightness's levels look wrong. */
			{
				static const struct { const char *key; uint32_t v; } cal[] = {
					{ "lMaxProduct", 2175u << 16 }, { "lMidProduct", 155u << 16 }, { "lMinProduct", 1u << 16 },
					{ "lMaxPanel", 2175u << 16 }, { "lMidPanel", 155u << 16 }, { "lMinPanel", 1u << 16 },
					{ "current-for-max-backlight", 20u << 16 }, { "current-for-mid-backlight", 2u << 16 },
					{ "hardware-max-current-limit", 25u << 16 }, { "milliAmps2NitsScaleFactor", (108u << 16) | 0xc000 },
				};
				OSDictionary *d = OSDictionary::withCapacity(10);
				for (unsigned k = 0; d && k < sizeof(cal) / sizeof(cal[0]); k++) {
					OSNumber *n = OSNumber::withNumber(cal[k].v, 32);
					if (n) { d->setObject(cal[k].key, n); n->release(); }
				}
				if (d) { bl->setProperty("backlight-calibration-parameters", d); d->release(); }
			}
			bl->publish(128);
			bl->registerService();
			b2l_panel_start();
		}
		b2l_diag_record("B2L BL: AppleARMBacklight %s\n", !on ? "off (b2l_backlight=0)" : ok ? "published (requests logged only)" : "FAILED");
		OSSafeReleaseNULL(bl);
	}
	IOLog("B2L FB: AppleCLCD %ux%u stride %u at 0x%llx, default surface %u, logical %ux%u%s\n",
	    fWidth, fHeight, fRowBytes, fPhys, fSurface->id, fLogicalW, fLogicalH,
	    fScaled ? " (scaled)" : "");
	return true;
}

void
AppleCLCD::vsyncFired(OSObject *owner, IOTimerEventSource *sender)
{
	AppleCLCD *fb = (AppleCLCD *)owner;
	uint64_t now = mach_absolute_time();
	uint64_t count = ++fb->fVsyncCount;
	uint64_t values[6] = {
		(uint32_t)count, (uint32_t)(count >> 32),
		(uint32_t)now, (uint32_t)(now >> 32),
		0, 0,
	};

	IOLockLock(fb->fLock);
	for (unsigned int i = 0; i < fb->fClients->getCount(); i++) {
		IOMobileFramebufferUserClient *client =
		    (IOMobileFramebufferUserClient *)fb->fClients->getObject(i);
		client->notify(B2L_FB_NOTIFY_VSYNC, values, 6);
		b2l_fb_vsync_notes++;   /* B1L-0484 */
	}
	IOLockUnlock(fb->fLock);
	sender->setTimeoutUS(B2L_FB_VSYNC_US);
}

void
AppleCLCD::addClient(IOMobileFramebufferUserClient *client)
{
	IOLockLock(fLock);
	fClients->setObject(client);
	IOLockUnlock(fLock);
}

void
AppleCLCD::removeClient(IOMobileFramebufferUserClient *client)
{
	IOLockLock(fLock);
	unsigned int i = fClients->getNextIndexOfObject(client, 0);
	if (i != (unsigned int)-1) {
		fClients->removeObject(i);
	}
	IOLockUnlock(fLock);
}

static uint32_t
get32(const uint8_t *p, uint32_t off)
{
	uint32_t v;
	memcpy(&v, p + off, 4);
	return v;
}

static uint32_t b2l_fb_swaps_logged;

/* Copy each enabled layer's surface into the panel memory, scaling the
 * logical canvas to the panel when a smaller logical size is selected. */
void
AppleCLCD::swap(const uint8_t *rec)
{
	/* kern_SwapSetLayer stores client+0x164/+0x168; kern_SwapEnd sends
	 * client+0x18. client+0x194 (wire+0x17c) is unrelated and cleared by
	 * SwapBegin. Reading it silently discarded every native CPU frame. */
	uint32_t mask = get32(rec, 0x14c);
	uint32_t disabled = get32(rec, 0x150);
	/* B1L-0364 (brightness, logged only): IOMobileFramebufferSwapSetBrightness (23G90, IOMobileFramebuffer 0x229499388's
	 * implementation) sets client+0x372 = 1 and the level, a double, at client+0x396; the record is client+0x18, so
	 * flag +0x35a and double +0x37e. Logged when it changes, 200 lines at most. */
	{
		static uint64_t last;
		static unsigned lines;
		uint64_t bits = (uint64_t)get32(rec, 0x37c) >> 16 | (uint64_t)get32(rec, 0x380) << 16 | (uint64_t)(get32(rec, 0x384) & 0xffff) << 48;
		if (rec[0x35a] && bits != last && lines < 200) {
			lines++;
			last = bits;
			/* the double as thousandths, integers only (no FP in the kernel): positive values below 2^20 */
			int e = (int)((bits >> 52) & 0x7ff) - 1075;
			uint64_t m = (bits & ((1ULL << 52) - 1)) | (1ULL << 52), milli = 0;
			if ((bits >> 52) & 0x7ff) milli = e >= 0 ? ~0ULL : (e > -64 ? (m * 1000) >> -e : 0);
			b2l_diag_record("B2L BL: swap %u brightness %llu.%03llu%s (raw %016llx)\n", get32(rec, 0x98),
			    milli / 1000, milli % 1000, bits >> 63 ? " negative" : "", (unsigned long long)bits);
		}
	}
	static unsigned records;
	if (__atomic_fetch_add(&records, 1, __ATOMIC_RELAXED) < 32) {
		b2l_diag_record("B2L FB RECORD: swap=%u updated=0x%x disabled=0x%x ids=%u,%u,%u,%u\n",
		    get32(rec, 0x98), mask, disabled, get32(rec, 0x9c),
		    get32(rec, 0xa0), get32(rec, 0xa4), get32(rec, 0xa8));
	}

	/* B1L-0348: zero-copy wanted the updated mask to be exactly one bit; QuartzCore also marks layers it clears
	 * (no surface), and only the last layer drawn counts when it covers the panel */
	uint32_t ids[B2L_FB_LAYERS], first = 0;
	for (uint32_t i = 0; i < B2L_FB_LAYERS; i++) {
		ids[i] = get32(rec, 0x9c + 4 * i);
	}
#if XNU_TARGET_OS_OSX
	/* B1L-0471: macOS WindowServer shows the pointer as layer 1 (a 128x128 surface) and then only swaps the layer
	 * that changed. A frame of layer 0 went to the display zero-copy and the pointer, copied once into the panel
	 * memory, was never seen again. While a layer above 0 is shown, the frame is composed in the panel memory:
	 * layer 0 copied, then the upper layers drawn over it with their alpha.
	 * B1L-0472: 0471 did this from boot and the phone froze ~3 min in (surface lookups and GPU waits under fLock).
	 * Now the surfaces are taken and waited for before fLock, as the old path does, and the whole thing is off
	 * unless sysctl kern.b2l_fb_cursor=1 (console), so a mistake costs a reboot, not a boot.
	 * shortcut: no zero-copy while the pointer is shown (a full copy of layer 0 per frame). */
	{
		static uint32_t lid[B2L_FB_LAYERS];
		static int32_t lr[B2L_FB_LAYERS][6];      /* sx, sy, dx, dy, w, h */
		static bool composing;
		static unsigned said;
		bool upper = false;

		for (uint32_t i = 0; i < B2L_FB_LAYERS; i++) {
			const uint8_t *a = rec + 0xac + 16 * i, *b = rec + 0x10c + 16 * i;
			if (disabled & (1u << i)) {
				lid[i] = 0;
			} else if ((mask & (1u << i)) && ids[i] != 0) {
				lid[i] = ids[i];
				lr[i][0] = (int32_t)get32(a, 0); lr[i][1] = (int32_t)get32(a, 4);
				lr[i][2] = (int32_t)get32(b, 0); lr[i][3] = (int32_t)get32(b, 4);
				lr[i][4] = (int32_t)get32(b, 8); lr[i][5] = (int32_t)get32(b, 12);
			}
			if (i > 0 && lid[i] != 0) {
				upper = true;
			}
		}
		if (!gB2LFbCursor || fScaled) {
			upper = false;
		}
		B2LSurface *sf[B2L_FB_LAYERS] = {};
		bool undrawn = false;
		if ((upper || composing) && lid[0] != 0) {
			for (uint32_t i = 0; i < B2L_FB_LAYERS; i++) {
				if (lid[i] != 0 && (i == 0 || upper)) {
					sf[i] = b2l_surface_copy(lid[i]);
					if (sf[i] != NULL && !(sf[i]->kernelAddress() && sf[i]->memory && sf[i]->bytesPerElement == 4 &&
					    B2L_FB_IS_BGRA(sf[i]->pixelFormat))) {
						OSSafeReleaseNULL(sf[i]);
					}
					if (sf[i] != NULL && !HakiosMaliDrawn(sf[i], 100)) {
						undrawn = true;   /* B1L-0479: the screen keeps the previous frame rather than a half-drawn one */
					}
				}
			}
		}
		if (undrawn) {
			for (uint32_t i = 0; i < B2L_FB_LAYERS; i++) {
				OSSafeReleaseNULL(sf[i]);
			}
			b2l_fb_note_undrawn();
			return;
		}
		if (sf[0] != NULL) {
			B2LSurface *base = sf[0];
			int32_t w0 = lr[0][4] > 0 ? lr[0][4] : (int32_t)base->width, h0 = lr[0][5] > 0 ? lr[0][5] : (int32_t)base->height;
			int ok0 = 0;

			if (b2l_zc_show(fPhys, fRowBytes)) {
				b2l_zc_hold(NULL);   /* B1L-0483 */
				b2l_zc_note_shown(0);   /* B1L-0486: the panel memory: copies, nothing busy */
			}
			IOLockLock(fLock);
			uint64_t pbytes = (uint64_t)fRowBytes * fHeight;
			ok0 = b2l_blit((void *)fPixels, pbytes, fWidth, fHeight, fRowBytes, (const void *)base->kernelAddress(),
			    base->memory->getLength(), base->width, base->height, b2l_fb_bpr(base), base->offset,
			    lr[0][0], lr[0][1], lr[0][2], lr[0][3], w0, h0);
			for (uint32_t i = 1; i < B2L_FB_LAYERS; i++) {
				B2LSurface *o = sf[i];
				if (o == NULL) {
					continue;
				}
				int32_t w = lr[i][4] > 0 ? lr[i][4] : (int32_t)o->width, h = lr[i][5] > 0 ? lr[i][5] : (int32_t)o->height;
				int ok = b2l_blend((void *)fPixels, pbytes, fWidth, fHeight, fRowBytes, (const void *)o->kernelAddress(),
				    o->memory->getLength(), o->width, o->height, b2l_fb_bpr(o), o->offset, lr[i][0], lr[i][1],
				    lr[i][2], lr[i][3], w, h);
				if (said < 12) {
					said++;
					IOLog("B2L FB: B1L-0472 layer 0 %s, layer %u surface %u %ux%u drawn at %d,%d %dx%d%s\n",
					    ok0 ? "copied" : "REFUSED", i, lid[i], o->width, o->height, lr[i][2], lr[i][3], w, h,
					    ok ? "" : " (refused)");
				}
			}
			__asm__ volatile("dsb sy":::"memory");
			IOLockUnlock(fLock);
			for (uint32_t i = 0; i < B2L_FB_LAYERS; i++) {
				if (sf[i] != NULL) {
					sf[i]->cpuUsed();
					sf[i]->release();
				}
			}
			b2l_fb_shown_id = lid[0];
			composing = upper;
			return;
		}
		for (uint32_t i = 0; i < B2L_FB_LAYERS; i++) {
			OSSafeReleaseNULL(sf[i]);
		}
		composing = false;
	}
#endif
	int top = b2l_top_layer(mask, disabled, ids, B2L_FB_LAYERS);
	bool covered = false;
	B2LSurface *last = top >= 0 && !fScaled ? b2l_surface_copy(ids[top]) : NULL;
	if (last != NULL) {
		const uint8_t *a = rec + 0xac + 16 * top, *b = rec + 0x10c + 16 * top;
		uint64_t phys = last == fSurface ? fPhys : last->scanoutPhys;

		covered = B2L_FB_IS_BGRA(last->pixelFormat) && last->bytesPerElement == 4 &&
		    last->elementWidth == 1 && last->elementHeight == 1 &&   /* (what the copy below takes) */
		    b2l_covers(fWidth, fHeight, fRowBytes, last->width, last->height, b2l_fb_bpr(last),
		    (int32_t)get32(a, 0), (int32_t)get32(a, 4), (int32_t)get32(b, 0), (int32_t)get32(b, 4),
		    (int32_t)get32(b, 8), (int32_t)get32(b, 12));
		static unsigned copied;
		if (!covered || phys == 0) {
			unsigned n = __atomic_fetch_add(&copied, 1, __ATOMIC_RELAXED);
			if (n < 8 || (n & 255) == 0) {
				IOLog("B2L FB: B1L-0348 copy %u: updated %#x disabled %#x ids %u,%u,%u,%u top %d %ux%u bpr %u "
				    "phys %#llx a %d,%d %ux%u b %d,%d %dx%d\n", n, mask, disabled, ids[0], ids[1], ids[2], ids[3],
				    top, last->width, last->height, b2l_fb_bpr(last), (unsigned long long)phys,
				    (int32_t)get32(a, 0), (int32_t)get32(a, 4), get32(a, 8), get32(a, 12),
				    (int32_t)get32(b, 0), (int32_t)get32(b, 4), (int32_t)get32(b, 8), (int32_t)get32(b, 12));
			}
		}
		if (covered) {
			first = (uint32_t)top;
		}
		last->release();
	}
	for (uint32_t layer = first; layer < B2L_FB_LAYERS; layer++) {
		uint32_t id = ids[layer];
		const uint8_t *a = rec + 0xac + 16 * layer;
		const uint8_t *b = rec + 0x10c + 16 * layer;
		int32_t sx = (int32_t)get32(a, 0), sy = (int32_t)get32(a, 4);
		int32_t dx = (int32_t)get32(b, 0), dy = (int32_t)get32(b, 4);
		int32_t w = (int32_t)get32(b, 8), h = (int32_t)get32(b, 12);

		if (!(mask & (1u << layer)) || (disabled & (1u << layer)) || id == 0) {
			continue;
		}
#if XNU_TARGET_OS_OSX
		/* B1L-0443: macOS puts its 128x128 cursor in layer 1 at x=10; memcpy to the panel (device memory) at that
		 * unaligned place panicked (Unaligned kernel data abort, 0442). shortcut: no cursor drawn, until the blit
		 * copies device memory aligned. */
		if (layer != 0) {
			continue;
		}
#endif
		B2LSurface *s = b2l_surface_copy(id);
		if (b2l_fb_swaps_logged < 16) {
			b2l_fb_swaps_logged++;
			IOLog("B2L FB: swap %u layer %u surface %u %ux%u fmt 0x%x bpr %u a %d,%d %ux%u b %d,%d %dx%d\n",
			    get32(rec, 0x98), layer, id, s ? s->width : 0, s ? s->height : 0,
			    s ? s->pixelFormat : 0, s ? s->bytesPerRow : 0, sx, sy, get32(a, 8),
			    get32(a, 12), dx, dy, w, h);
		}
		if (s == NULL) {
			continue;
		}
		if ((int)layer == top) {
			b2l_fb_shown_id = id;   /* B1L-0455: the USB console's "shot" takes this surface (cached), not the panel */
		}
		/* B1L-0096: what the GPU draws into it, finished before it is shown (nothing waited for it until now:
		 * frames were shown half drawn) */
		if (!HakiosMaliDrawn(s, 100)) {
			b2l_fb_note_undrawn();   /* B1L-0479: not shown half drawn; the previous frame stays */
			s->release();
			continue;
		}
		{
			uint64_t phys = s == fSurface ? fPhys : s->scanoutPhys;
			if (phys != 0 && covered && (int)layer == top && b2l_zc_show(phys, b2l_fb_bpr(s))) {
				b2l_zc_hold(s == fSurface ? NULL : s);   /* B1L-0483 */
				b2l_zc_note_shown(s->id);   /* B1L-0486 */
				if (!fConsolePaused) {
					b2l_early_gui_present();
					fConsolePaused = true;
					IOLog("B2L FB: first frame shown by the display itself (zero-copy)\n");
				}
				s->release();
				continue;
			}
		}
		if (s == fSurface) {
			OSSafeReleaseNULL(s);
			continue;
		}
		if (b2l_zc_show(fPhys, fRowBytes)) {   /* a copy goes to the panel memory: the display reads that again */
			b2l_zc_hold(NULL);
			b2l_zc_note_shown(0);   /* B1L-0486: the panel memory: copies, nothing busy */
		}
		uintptr_t src = s->kernelAddress();
        if(src && s->memory && s->bytesPerElement==4 && s->elementWidth==1 && s->elementHeight==1 &&
            B2L_FB_IS_BGRA(s->pixelFormat)) {
            if(w<=0||h<=0){w=(int32_t)s->width;h=(int32_t)s->height;}
            IOLockLock(fLock);
            uint64_t b2l_t0 = mach_absolute_time();   /* B1L-0095: what the copy to the panel costs */
            int shown=fScaled?
                b2l_blit_scaled((void*)fPixels,(uint64_t)fRowBytes*fHeight,fWidth,fHeight,fRowBytes,
                (const void*)src,s->memory->getLength(),s->width,s->height,b2l_fb_bpr(s),s->offset,
                fLogicalW,fLogicalH,sx,sy,dx,dy,w,h):
                b2l_blit((void*)fPixels,(uint64_t)fRowBytes*fHeight,fWidth,fHeight,fRowBytes,
                (const void*)src,s->memory->getLength(),s->width,s->height,b2l_fb_bpr(s),s->offset,
                sx,sy,dx,dy,w,h);
            if(shown&&!fConsolePaused){b2l_early_gui_present();fConsolePaused=true;IOLog("B2L FB: first IOSurface frame copied to physical scanout\n");}
            __asm__ volatile("dsb sy":::"memory");
            b2l_perf_note(B2L_PERF_BLIT, mach_absolute_time() - b2l_t0, (uint64_t)fRowBytes * (uint64_t)fHeight);
            s->cpuUsed();   /* B1L-0351: its lines are in the caches now */
            IOLockUnlock(fLock);
        }

		s->release();
	}
}

/* B1L-0444: the console's "sshot ID" (redwood_dwc3.c). shortcut: the surface's reference is kept (never released) so
 * its memory stays while the shot is sent; diagnostic only. */
extern "C" int
b2l_surface_shot_info(uint32_t id, uintptr_t *base, uint32_t *width, uint32_t *height, uint32_t *rowbytes)
{
	B2LSurface *s = b2l_surface_copy(id);
	if (s == NULL) {
		return 0;
	}
	uintptr_t a = s->kernelAddress();
	if (a == 0 || s->bytesPerElement != 4) {
		s->release();
		return 0;
	}
	*base = a + s->offset;
	*width = s->width;
	*height = s->height;
	*rowbytes = b2l_fb_bpr(s);
	return 1;
}

/* B1L-0095: B2LPerf.h */
static struct { uint64_t count, abs, bytes; } b2l_perf[B2L_PERF_KINDS];
static struct { uint64_t count, abs; } b2l_calls[B2L_CALL_KINDS][128];   /* B1L-0102 */

extern "C" void
b2l_perf_call(int kind, uint32_t selector, uint64_t absolute_time)
{
	if (kind < 0 || kind >= B2L_CALL_KINDS) {
		return;
	}
	selector &= 127;
	__atomic_fetch_add(&b2l_calls[kind][selector].count, 1, __ATOMIC_RELAXED);
	__atomic_fetch_add(&b2l_calls[kind][selector].abs, absolute_time, __ATOMIC_RELAXED);
}

static void
b2l_perf_calls_say(void)
{
	static const char *const name[B2L_CALL_KINDS] = { "mali", "surf", "fb" };
	struct { int k; unsigned s; uint64_t n, ms; } top[8];
	memset(top, 0, sizeof(top));
	for (int k = 0; k < B2L_CALL_KINDS; k++) {
		for (unsigned sel = 0; sel < 128; sel++) {
			uint64_t n = __atomic_exchange_n(&b2l_calls[k][sel].count, 0, __ATOMIC_RELAXED);
			uint64_t abs = __atomic_exchange_n(&b2l_calls[k][sel].abs, 0, __ATOMIC_RELAXED), ns;
			if (n == 0) {
				continue;
			}
			absolutetime_to_nanoseconds(abs, &ns);
			unsigned at = 8;
			while (at > 0 && top[at - 1].ms < ns / 1000000) at--;
			if (at >= 8) continue;
			memmove(&top[at + 1], &top[at], (7 - at) * sizeof(top[0]));
			top[at].k = k; top[at].s = sel; top[at].n = n; top[at].ms = ns / 1000000;
		}
	}
	char line[400];
	int at = snprintf(line, sizeof(line), "B2L PERF CALLS:");
	for (int i = 0; i < 8 && top[i].n && at < (int)sizeof(line) - 48; i++) {
		at += snprintf(line + at, sizeof(line) - at, "%s %s %u: %llu x %llu ms", i ? " |" : "", name[top[i].k],
		    top[i].s, top[i].n, top[i].ms);
	}
	IOLog("%s\n", line);
}
static uint64_t b2l_perf_since;
static IOSimpleLock *b2l_perf_lock;

extern "C" void
b2l_perf_note(int kind, uint64_t absolute_time, uint64_t bytes)
{
	if (kind < 0 || kind >= B2L_PERF_KINDS) {
		return;
	}
	if (b2l_perf_lock == NULL) {
		IOSimpleLock *l = IOSimpleLockAlloc();
		if (!OSCompareAndSwapPtr(NULL, l, (void * volatile *)&b2l_perf_lock)) {
			IOSimpleLockFree(l);
		}
	}
	uint64_t now = mach_absolute_time(), ns, o[B2L_PERF_KINDS][3];
	bool say = false;
	IOSimpleLockLock(b2l_perf_lock);
	b2l_perf[kind].count++;
	b2l_perf[kind].abs += absolute_time;
	b2l_perf[kind].bytes += bytes;
	if (b2l_perf_since == 0) {
		b2l_perf_since = now;
	}
	absolutetime_to_nanoseconds(now - b2l_perf_since, &ns);
	static int b2l_perf_on = -1;   /* B1L-0110: said only with boot-arg b2l_perf=1 */
	if (b2l_perf_on < 0) {
		/* B1L-0296: on unless b2l_perf=0 -- the driver calls' time (B2L PERF CALLS) is what backboardd's render
		 * thread spends most of its kernel time in (0295: mach_msg2_trap, 94868 samples); two lines each 10 s */
		uint32_t v = 1;
		b2l_perf_on = !PE_parse_boot_argn("b2l_perf", &v, sizeof(v)) || v != 0;
	}
	if (ns >= 10ull * NSEC_PER_SEC && b2l_perf_on) {
		for (int k = 0; k < B2L_PERF_KINDS; k++) {
			absolutetime_to_nanoseconds(b2l_perf[k].abs, &o[k][1]);
			o[k][0] = b2l_perf[k].count;
			o[k][2] = b2l_perf[k].bytes;
		}
		bzero(b2l_perf, sizeof(b2l_perf));
		b2l_perf_since = now;
		say = true;
	}
	IOSimpleLockUnlock(b2l_perf_lock);
	if (say) {
		IOLog("B2L PERF: %llu s: blit %llu x, %llu ms, %llu MB | flush %llu x, %llu ms, %llu MB | submit %llu x, %llu ms"
		    " | flip %llu x, %llu ms\n",
		    ns / NSEC_PER_SEC, o[0][0], o[0][1] / 1000000, o[0][2] >> 20, o[1][0], o[1][1] / 1000000, o[1][2] >> 20,
		    o[2][0], o[2][1] / 1000000, o[3][0], o[3][1] / 1000000);
		b2l_perf_calls_say();   /* B1L-0102 */
	}
}

/*
 * B1L-0096: THE DISPLAY SHOWS THE GPU'S SURFACE ITSELF -- no copy by the processor. The Exynos 9820's display (DECON-F
 * at 0x19030000, command mode with the panel's TE as hardware trigger, left running by the bootloader) reads its
 * picture through one of six DMA channels (IDMA blocks at 0x19071000 + 0x1000 * n), whose IDMA_IN_BASE_ADDR_Y (+0x40)
 * holds the picture's physical address: 0xCA000000, the panel memory, at boot. A swap of a surface the display can
 * read (the panel memory itself, or one of backboardd's contiguous surfaces, B2LSurface.cpp) writes that address and
 * asks DECON to take it at the next frame (SHADOW_REG_UPDATE_REQ +0x60: global and window bits, which clear once
 * taken), and waits for that -- double buffering, at the panel's pace. Register layout from Samsung's dpu20/cal_9820
 * (LineageOS android_kernel_samsung_exynos9820, regs-dpp.h and regs-decon.h). Nothing is assumed about which channel:
 * the one holding the panel memory's address is found, and every register is said in the log once. A request DECON
 * does not take within 50 ms turns this off for good and the copy is used again. Boot-arg b2l_fb_zc=0: off.
 */
static volatile uint32_t *b2l_zc_decon, *b2l_zc_dma;
static IOMemoryMap *b2l_zc_decon_map, *b2l_zc_dma_map;
static volatile uint32_t *b2l_zc_base;   /* B1L-0097: the base register found holding the panel memory */
static uint64_t b2l_zc_base_pa;
static bool b2l_zc_on;
static uint64_t b2l_zc_panel, b2l_zc_shown;
static uint32_t b2l_zc_src_size, b2l_zc_shown_bpr, b2l_zc_panel_bpr;   /* B1L-0098: IDMA_SRC_SIZE (width = row length in pixels) */
static unsigned b2l_zc_flips;
static unsigned b2l_zc_late;
/* B1L-0484 (diagnostic): why triple buffering did not show in 0483 -- one line every 10 s */
static struct { uint64_t since, wait_abs; unsigned flips, async, waited, panel, distinct; uint64_t phys[8];
	unsigned sw_calls, sw_waits, sw_deferred; uint64_t sw_abs; } b2l_zc_diag;   /* sw_*: B1L-0488 */
/* B1L-0488: THE PANEL WAIT MOVES FROM SwapEnd TO SwapWait, as Apple's IOMobileFramebuffer has it. 0487: 450 flips in
 * 10 s waited 4834 ms in the swap, on backboardd's display thread. QuartzCore calls SwapWait (selector 6) itself, in
 * IOMFBDisplay::can_update_ -> swap_wait, before it starts the next frame -- this kernel answered it at once. Now a
 * flip writes the address and returns; the next SwapWait waits for the panel to take it, so the work between the end
 * of one frame and the start of the next runs meanwhile, and nothing draws into the surface still on screen. If a
 * SwapEnd comes while a flip is still owed to SwapWait (QuartzCore did not ask), the swap waits again, for good.
 * Boot-arg b2l_zc_swapwait=0: off. */
static int b2l_zc_swapwait = 1;
static volatile bool b2l_zc_sw_pending;
static bool b2l_zc_sw_off;
/* B1L-0483: with three scan-out surfaces or more, a flip does not wait for the panel to take it: the surfaces on
 * screen and pending are held "in use" (b2l_zc_hold) so backboardd draws into the third. Boot-arg b2l_zc_async=0: off. */
static int b2l_zc_async = 1;   /* B1L-0487: back to 1 (three surfaces); 2 = also with two buffers, the Metal driver waiting (0486: icons blinked) */
static B2LSurface *b2l_zc_held[2];   /* [0] on screen (or leaving it), [1] the last flip; NULL: the panel's memory */
static unsigned b2l_zc_async_flips;
static void
b2l_zc_hold(B2LSurface *s)
{
	if (s == b2l_zc_held[1]) {
		return;
	}
	/* the flip to b2l_zc_held[1] was taken before this one was written (b2l_zc_show waits for it): [0] is off screen */
	if (b2l_zc_held[0] != NULL) {
		b2l_surface_display_use(b2l_zc_held[0], -1);
		b2l_zc_held[0]->release();
	}
	b2l_zc_held[0] = b2l_zc_held[1];
	if (s != NULL) {
		s->retain();
		b2l_surface_display_use(s, 1);
	}
	b2l_zc_held[1] = s;
}
static bool
b2l_zc_async_now(void)
{
	return b2l_zc_async && b2l_zc_flips >= 8 && (b2l_surface_scanout_surfaces() >= 3 || b2l_zc_async == 2);
}
/* B1L-0486: WITH TWO BUFFERS, THE WAIT MOVES TO THE GPU. backboardd has one scan-out surface of its own and the
 * panel's (0484): it draws the next frame into the one leaving the screen. A flip no longer waits for the panel to
 * take it; instead the surface it replaces is "busy" until DECON has taken the new address, and the Metal driver waits
 * for that at -commit, before any GPU work into that surface is submitted -- so backboardd encodes the next frame
 * meanwhile instead of sleeping in the swap. kern.hakios.zc_busy reads the busy surface's id, 0 once the panel took it. */
static volatile uint32_t b2l_zc_busy_id, b2l_zc_shown_id;
static unsigned b2l_zc_busy_reads, b2l_zc_busy_hits;
static void
b2l_zc_note_shown(uint32_t id)
{
	if (id == b2l_zc_shown_id) {
		return;
	}
	b2l_zc_busy_id = (id != 0 && b2l_zc_async_now()) ? b2l_zc_shown_id : 0;
	b2l_zc_shown_id = id;
}
/* B1L-0479: flips the panel took more than 20 ms to take */
/* B1L-0113: read by the backboardd sampler (osfmk/arm64/b2l_prof.c) */
static unsigned b2l_fb_swaps;
extern "C" unsigned b2l_fb_swap_count(void) { return __atomic_load_n(&b2l_fb_swaps, __ATOMIC_RELAXED); }
extern "C" unsigned b2l_fb_zc_flip_count(void) { return __atomic_load_n(&b2l_zc_flips, __ATOMIC_RELAXED); }

#define B2L_DPP_PA              0x19020000ULL
#define B2L_DECON_PA            0x19030000ULL
#define B2L_DMA_PA              0x19070000ULL
#define B2L_DECON_UPDATE_REQ    (0x0060 / 4)
#define B2L_DECON_UPDATE_BITS   ((1u << 31) | 0x3fu)
#define B2L_IDMA(ch, off)       (b2l_zc_dma[(0x1000 * ((ch) + 1) + (off)) / 4])

static volatile uint32_t *
b2l_zc_map(uint64_t pa, uint32_t size, IOMemoryMap **out)
{
	IOMemoryDescriptor *md = IOMemoryDescriptor::withPhysicalAddress(pa, size, kIODirectionInOut);
	if (md == NULL) {
		return NULL;
	}
	*out = md->map(kIOMapInhibitCache);
	md->release();
	return *out != NULL ? (volatile uint32_t *)(*out)->getVirtualAddress() : NULL;
}

static void
b2l_zc_init(uint64_t panel)
{
	uint32_t want = 1;
	PE_parse_boot_argn("b2l_fb_zc", &want, sizeof(want));
	PE_parse_boot_argn("b2l_zc_async", &b2l_zc_async, sizeof(b2l_zc_async));   /* B1L-0483 */
	PE_parse_boot_argn("b2l_zc_swapwait", &b2l_zc_swapwait, sizeof(b2l_zc_swapwait));   /* B1L-0488 */
	b2l_zc_panel = panel;
	b2l_zc_decon = b2l_zc_map(B2L_DECON_PA, 0x10000, &b2l_zc_decon_map);
	b2l_zc_dma = b2l_zc_map(B2L_DMA_PA, 0x8000, &b2l_zc_dma_map);
	if (b2l_zc_decon == NULL || b2l_zc_dma == NULL) {
		IOLog("B2L ZC: the display's registers could not be mapped: copy\n");
		return;
	}
	IOLog("B2L ZC: DECON 0x00 %08x %08x %08x %08x | 0x60 %08x | 0x70 %08x | 0x214 %08x 0x218 %08x 0x230 %08x\n",
	    b2l_zc_decon[0], b2l_zc_decon[1], b2l_zc_decon[2], b2l_zc_decon[3], b2l_zc_decon[0x60 / 4],
	    b2l_zc_decon[0x70 / 4], b2l_zc_decon[0x214 / 4], b2l_zc_decon[0x218 / 4], b2l_zc_decon[0x230 / 4]);
	for (int w = 0; w < 6; w++) {
		IOLog("B2L ZC: window %d control %08x %08x start %08x end %08x\n", w,
		    b2l_zc_decon[(0x1000 + 0x30 * w) / 4], b2l_zc_decon[(0x1004 + 0x30 * w) / 4],
		    b2l_zc_decon[(0x1008 + 0x30 * w) / 4], b2l_zc_decon[(0x100c + 0x30 * w) / 4]);
	}
	/* B1L-0097: the IDMA blocks at 0x19071000.. read 0 at B1L-0096 -- they are not the ones scanning out here. The
	 * panel memory's address is looked for in the whole of the display's register space instead: DPP 0x19020000,
	 * DECON 0x19030000, DMA 0x19070000 (each 32 KiB), and every place holding it is said. */
	{
		static const struct { uint64_t pa; const char *name; } area[] = {
			{ B2L_DPP_PA, "DPP" }, { B2L_DECON_PA, "DECON" }, { B2L_DMA_PA, "DMA" },
		};
		int hits = 0;
		for (unsigned a = 0; a < sizeof(area) / sizeof(area[0]); a++) {
			IOMemoryMap *m = NULL;
			volatile uint32_t *r = b2l_zc_map(area[a].pa, 0x8000, &m);
			if (r == NULL) {
				continue;
			}
			unsigned live = 0;
			for (uint32_t off = 0; off < 0x8000; off += 4) {
				uint32_t v = r[off / 4];
				live += v != 0;
				if (v == (uint32_t)panel && hits < 16) {
					hits++;
					IOLog("B2L ZC: the panel memory's address %#x is at %s+%#x (%#llx)\n", v, area[a].name, off,
					    (unsigned long long)(area[a].pa + off));
					if (b2l_zc_base == NULL && (off & 0xfff) == 0x40 && area[a].pa != B2L_DECON_PA) {
						b2l_zc_base = &r[off / 4];
						b2l_zc_base_pa = area[a].pa + off;
						m->retain();
					}
				}
			}
			IOLog("B2L ZC: %s %#llx: %u of 8192 words not zero\n", area[a].name, (unsigned long long)area[a].pa, live);
			m->release();
		}
		if (b2l_zc_base == NULL) {
			IOLog("B2L ZC: no IDMA base register holds the panel memory %#llx (%d places hold it): copy\n",
			    (unsigned long long)panel, hits);
			return;
		}
	}
	b2l_zc_shown = panel;
	b2l_zc_src_size = b2l_zc_base[(0x10 - 0x40) / 4];   /* IDMA_SRC_SIZE: height << 16 | width */
	b2l_zc_panel_bpr = (b2l_zc_src_size & 0xffff) * 4;
	b2l_zc_shown_bpr = b2l_zc_panel_bpr;
	IOLog("B2L ZC: IDMA src size %08x offset %08x img %08x in_con %08x enable %08x\n", b2l_zc_src_size,
	    b2l_zc_base[(0x14 - 0x40) / 4], b2l_zc_base[(0x18 - 0x40) / 4], b2l_zc_base[(0x08 - 0x40) / 4],
	    b2l_zc_base[(0x00 - 0x40) / 4]);
	b2l_zc_on = want != 0 && (b2l_zc_src_size & 0xffff) != 0;
	IOLog("B2L ZC: the panel memory is read through the base register at %#llx; zero-copy display %s\n",
	    (unsigned long long)b2l_zc_base_pa, b2l_zc_on ? "ON" : "off (b2l_fb_zc=0)");
}

static bool
b2l_zc_active(void)
{
	return b2l_zc_on;
}

/* B1L-0378: what the display reads now -- its DMA channel's base address and row length (IDMA_SRC_SIZE's width, in
 * pixels of 4 bytes) -- for the USB console's screenshot (bsd/dev/b2l_usb_tools.c). 0 when zero-copy was never set up. */
/* B1L-0455: the surface last put on top, for the USB console's "shot"; 0 before the first */
extern "C" uint32_t b2l_fb_shown_surface(void);
extern "C" uint32_t
b2l_fb_shown_surface(void)
{
	return b2l_fb_shown_id;
}

extern "C" int b2l_fb_scanout(uint64_t *pa, uint32_t *bytes_per_row);
extern "C" int
b2l_fb_scanout(uint64_t *pa, uint32_t *bytes_per_row)
{
	if (b2l_zc_base == NULL) {
		return 0;
	}
	*pa = *b2l_zc_base;
	*bytes_per_row = (b2l_zc_base[(0x10 - 0x40) / 4] & 0xffffu) * 4;
	return *pa != 0;
}

/* the display reads `phys` from the next frame on; false (and zero-copy off for good) when DECON did not take it */
static bool
b2l_zc_show(uint64_t phys, uint32_t bytesPerRow)
{
	if (!b2l_zc_on || phys == 0 || phys >= 0x100000000ULL) {
		return false;
	}
	if (phys == b2l_zc_shown && bytesPerRow == b2l_zc_shown_bpr) {
		return true;
	}
	uint64_t t0 = mach_absolute_time();
	uint32_t req;
	if (b2l_zc_sw_pending) {   /* B1L-0488: no SwapWait since the last flip: back to waiting in the swap */
		b2l_zc_sw_pending = false;
		if (!b2l_zc_sw_off) {
			b2l_zc_sw_off = true;
			IOLog("B2L ZC: B1L-0488 a swap came before SwapWait took the last flip (%u flips): the swap waits again\n",
			    b2l_zc_flips);
		}
	}
	/* B1L-0110: ONE FRAME AHEAD, as Android's and Metal's swap chains are. A flip no longer waits for the panel to
	 * take it: the address is written, the update asked for, and the caller goes on drawing the next frame. What is
	 * waited for is the PREVIOUS flip, if the panel has not taken it yet, before writing over its registers -- so at
	 * most one flip is in flight. The first eight are still waited for and checked (the B1L-0096 safety). */
	for (int i = 0; ((req = b2l_zc_decon[B2L_DECON_UPDATE_REQ]) & B2L_DECON_UPDATE_BITS) != 0 && i < 50; i++) {
		IOSleep(1);
	}
	if ((req & B2L_DECON_UPDATE_BITS) == 0) {
		/* B1L-0098: the row length, in pixels, is the source width of IDMA_SRC_SIZE (backboardd's rows are 5888
		 * bytes where the panel's are 5760); the image (IDMA_IMG_SIZE) stays the panel's */
		b2l_zc_base[(0x10 - 0x40) / 4] = (b2l_zc_src_size & 0xffff0000u) | (bytesPerRow / 4);
		*b2l_zc_base = (uint32_t)phys;
		__asm__ volatile("dsb sy" ::: "memory");
		b2l_zc_decon[B2L_DECON_UPDATE_REQ] = b2l_zc_decon[B2L_DECON_UPDATE_REQ] | B2L_DECON_UPDATE_BITS;
		__asm__ volatile("dsb sy" ::: "memory");
		/* B1L-0479: every flip waits for the panel to take it (about one refresh) before the caller hands the
		 * previous buffer back to backboardd: with only two buffers, not waiting let it draw into the one still on
		 * screen (tearing). Only the first eight can turn zero-copy off. */
		if (b2l_zc_async_now()) {
			/* B1L-0483: the next flip waits for this one instead (above); backboardd draws into a third buffer */
			if ((++b2l_zc_async_flips & 1023) == 1) {
				IOLog("B2L ZC: B1L-0483 %u flips without waiting for the panel (%d scan-out surfaces)\n",
				    b2l_zc_async_flips, b2l_surface_scanout_surfaces());
			}
			b2l_zc_diag.async++;
			req = 0;
		} else if (b2l_zc_swapwait && !b2l_zc_sw_off && b2l_zc_flips >= 8) {
			b2l_zc_sw_pending = true;   /* B1L-0488: SwapWait waits for it */
			b2l_zc_diag.sw_deferred++;
			req = 0;
		} else {
			uint64_t w0 = mach_absolute_time();
			for (int i = 0; ((req = b2l_zc_decon[B2L_DECON_UPDATE_REQ]) & B2L_DECON_UPDATE_BITS) != 0 &&
			    i < (b2l_zc_flips < 8 ? 200 : 80); i++) {
				delay_for_interval(250, NSEC_PER_USEC);   /* 50 ms for the first eight, then 20 ms (over one refresh) */
			}
			b2l_zc_diag.waited++;
			b2l_zc_diag.wait_abs += mach_absolute_time() - w0;
		}
		if (b2l_zc_flips >= 8 && (req & B2L_DECON_UPDATE_BITS) != 0) {
			if ((++b2l_zc_late & 63) == 1) {
				IOLog("B2L ZC: B1L-0479 %u flips not taken within 20 ms (of %u)\n", b2l_zc_late, b2l_zc_flips);
			}
			req = 0;   /* late, not refused: the next flip waits for it */
		}
	}
	if (b2l_zc_flips < 8 || (req & B2L_DECON_UPDATE_BITS) != 0) {
		IOLog("B2L ZC: flip %u to %#llx (%u bytes a row): update request now %08x, base %08x, shadow base %08x, "
		    "shadow src size %08x\n", b2l_zc_flips, (unsigned long long)phys, bytesPerRow, req, *b2l_zc_base,
		    b2l_zc_base[0x800 / 4], b2l_zc_base[(0x800 + 0x10 - 0x40) / 4]);
	}
	if ((req & B2L_DECON_UPDATE_BITS) != 0) {
		/* not taken: back to the panel memory, and the copy from now on */
		*b2l_zc_base = (uint32_t)b2l_zc_panel;
		b2l_zc_base[(0x10 - 0x40) / 4] = b2l_zc_src_size;
		b2l_zc_decon[B2L_DECON_UPDATE_REQ] = b2l_zc_decon[B2L_DECON_UPDATE_REQ] | B2L_DECON_UPDATE_BITS;
		b2l_zc_on = false;
		b2l_zc_shown = b2l_zc_panel;
		IOLog("B2L ZC: DECON did not take the new address within 50 ms: zero-copy OFF, copy from now on\n");
		return false;
	}
	b2l_zc_flips++;
	{   /* B1L-0484 */
		uint64_t now = mach_absolute_time(), ns, wait_ns;
		unsigned k;
		b2l_zc_diag.flips++;
		if (phys == b2l_zc_panel) {
			b2l_zc_diag.panel++;
		}
		for (k = 0; k < b2l_zc_diag.distinct && b2l_zc_diag.phys[k] != phys; k++) {
		}
		if (k == b2l_zc_diag.distinct && k < 8) {
			b2l_zc_diag.phys[b2l_zc_diag.distinct++] = phys;
		}
		if (b2l_zc_diag.since == 0) {
			b2l_zc_diag.since = now;
		}
		absolutetime_to_nanoseconds(now - b2l_zc_diag.since, &ns);
		if (ns >= 10ull * NSEC_PER_SEC) {
			absolutetime_to_nanoseconds(b2l_zc_diag.wait_abs, &wait_ns);
			uint64_t sw_ns;
			absolutetime_to_nanoseconds(b2l_zc_diag.sw_abs, &sw_ns);
			IOLog("B2L ZC: B1L-0484 10 s: %u flips (%u without waiting, %u waited %llu ms in all, %u to the panel "
			    "memory), %u distinct addresses, %d scan-out surfaces, async %s, %u vsync notes; busy reads %u "
			    "(still shown %u); B1L-0488 SwapWait %u calls, %u waited %llu ms, %u flips left to it%s\n",
			    b2l_zc_diag.flips, b2l_zc_diag.async, b2l_zc_diag.waited, (unsigned long long)(wait_ns / 1000000),
			    b2l_zc_diag.panel, b2l_zc_diag.distinct, b2l_surface_scanout_surfaces(),
			    b2l_zc_async_now() ? "on" : "off", b2l_fb_vsync_notes, b2l_zc_busy_reads, b2l_zc_busy_hits,
			    b2l_zc_diag.sw_calls, b2l_zc_diag.sw_waits, (unsigned long long)(sw_ns / 1000000), b2l_zc_diag.sw_deferred,
			    b2l_zc_sw_off ? " (off)" : "");
			b2l_zc_busy_reads = b2l_zc_busy_hits = 0;
			memset(&b2l_zc_diag, 0, sizeof(b2l_zc_diag));
			b2l_zc_diag.since = now;
			b2l_fb_vsync_notes = 0;
		}
	}
	b2l_zc_shown = phys;
	b2l_zc_shown_bpr = bytesPerRow;
	b2l_perf_note(B2L_PERF_FLIP, mach_absolute_time() - t0, 0);
	return true;
}

/* B1L-0096: the GPU's job drawing a surface waited for before the display shows it (B2LMaliService.cpp) */
bool HakiosMaliDrawn(B2LSurface *surface, uint64_t milliseconds);

bool
IOMobileFramebufferUserClient::initWithTask(task_t owningTask, void *securityID, UInt32 type)
{
    b2l_diag_record("B2L FB OPEN: pid=%d type=%u\n",proc_selfpid(),type);
	if (!IOUserClient::initWithTask(owningTask, securityID, type)) {
		return false;
	}
	setProperty(kIOUserClientDefaultLockingKey,kOSBooleanTrue);
	fTask = owningTask;
	return true;
}

bool
IOMobileFramebufferUserClient::start(IOService *provider)
{
	fFB = OSDynamicCast(AppleCLCD, provider);
	if (fFB == NULL || !IOUserClient::start(provider)) {
		return false;
	}
	fFB->addClient(this);
	return true;
}

IOReturn
IOMobileFramebufferUserClient::clientClose(void)
{
	if (fFB != NULL) {
		fFB->removeClient(this);
		IOLockLock(fFB->fLock);
		mach_port_t old = fPort;
		fPort = MACH_PORT_NULL;
		IOLockUnlock(fFB->fLock);
		if (old != MACH_PORT_NULL) {
			releaseNotificationPort(old);
		}
	}
	terminate();
	return kIOReturnSuccess;
}

IOReturn
IOMobileFramebufferUserClient::registerNotificationPort(mach_port_t port, __unused UInt32 type,
    __unused io_user_reference_t refCon)
{
	mach_port_t old;
	IOLockLock(fFB->fLock);
	old = fPort;
	fPort = port;
	IOLockUnlock(fFB->fLock);
	if (old != MACH_PORT_NULL) {
		releaseNotificationPort(old);
	}
	return kIOReturnSuccess;
}

/* Called with the framebuffer lock held. */
void
IOMobileFramebufferUserClient::notify(uint32_t type, const uint64_t *values, uint32_t count)
{
	OSAsyncReference64 ref;

	if (type >= B2L_FB_NOTIFY_TYPES || fFunc[type] == 0 || fPort == MACH_PORT_NULL) {
		return;
	}
	bzero(ref, sizeof(ref));
	setAsyncReference64(ref, fPort, (mach_vm_address_t)fFunc[type], fRefcon[type], fTask);
	sendAsyncResult64WithOptions(ref, kIOReturnSuccess, (io_user_reference_t *)values, count,
	    kIOUserNotifyOptionCanDrop);
}

static uint64_t b2l_fb_logged;        /* selectors already logged (< 64) */

IOReturn
IOMobileFramebufferUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments *args,
    __unused IOExternalMethodDispatch *dispatch, __unused OSObject *target,
    __unused void *reference)
{
	B2LCallTimer b2l_timer(B2L_CALL_FB, selector);   /* B1L-0102 */
    if (args == NULL) return kIOReturnBadArgument;
    static unsigned samples;
    if(__atomic_fetch_add(&samples,1,__ATOMIC_RELAXED)<64)
        b2l_diag_record("B2L FB CALL: pid=%d selector=%u scalar_in=%u struct_in=%llu struct_out=%llu\n",
            proc_selfpid(),selector,args?args->scalarInputCount:0,
            args?(uint64_t)args->structureInputSize:0,args?(uint64_t)args->structureOutputSize:0);

	IOReturn ret = kIOReturnSuccess;
	uint64_t out[2] = { 0, 0 };
	uint32_t outCount = 0;

	/* 0058: preserve unknown block/parameter failures while capturing their ABI.
	 * No profile data is fabricated from the requested output length. */
	if (selector == 68 || selector == 79 || selector == kB2LFBSetContrast) {
		static unsigned detailSamples;
		if (__atomic_fetch_add(&detailSamples, 1, __ATOMIC_RELAXED) < 24) {
			uint64_t values[3] = { 0, 0, 0 }, input = 0;
			if (args->scalarInput != NULL) {
				for (unsigned i = 0; i < args->scalarInputCount && i < 3; ++i)
					values[i] = args->scalarInput[i];
			}
			if (args->structureInputDescriptor == NULL && args->structureInput != NULL)
				memcpy(&input, args->structureInput,
				    args->structureInputSize < sizeof(input) ? args->structureInputSize : sizeof(input));
			b2l_diag_record("B2L FB DETAIL: pid=%d selector=%u values=0x%llx,0x%llx,0x%llx input=0x%llx\n",
			    proc_selfpid(), selector, values[0], values[1], values[2], input);
		}
	}

	switch (selector) {
	/* Native wrappers: 0x2294bf384 (74), 0x2294c00d4 (84),
	 * 0x2294c1adc (88), pristine iOS 26.6.2 cache, unslid addresses. */
	case kB2LFBFrameInfoDescriptor: {
		if (args->scalarInputCount != 1 || args->scalarInput == NULL ||
		    args->structureInputSize != 0 || args->structureInputDescriptor != NULL) {
			return kIOReturnBadArgument;
		}
		if (args->scalarInput[0] != 0) return kIOReturnBadArgument;
		if (args->structureOutputDescriptor != NULL) return kIOReturnUnsupported;
		if (args->scalarOutputCount != 2 || args->scalarOutput == NULL ||
		    args->structureOutputSize != 64 || args->structureOutput == NULL) {
			return kIOReturnNoSpace;
		}
		/* Fixed CPU scanout has no frame-info profiles. Native enumeration
		 * at 0x2294bde68 accepts descriptor count zero without reading a name. */
		bzero(args->structureOutput, 64);
		args->structureOutputSize = 64;
		outCount = 2; /* count = 0, selected index = 0 */
		break;
	}
	case kB2LFBSetContrast: {
		uint32_t contrastBits;
		if (args->scalarInputCount != 0 || args->structureInputDescriptor != NULL ||
		    args->structureInput == NULL || args->structureInputSize != sizeof(contrastBits) ||
		    args->scalarOutputCount != 0 || args->structureOutputSize != 0 ||
		    args->structureOutputDescriptor != NULL) {
			return kIOReturnBadArgument;
		}
		memcpy(&contrastBits, args->structureInput, sizeof(contrastBits));
		/* Identity contrast needs no pixel transform; other values are unsupported. */
		if (contrastBits != 0x3f800000U) ret = kIOReturnUnsupported;
		break;
	}
	case kB2LFBSelectDisplay:
		if (args->scalarInputCount != 1 || args->scalarInput == NULL ||
		    args->structureInputSize != 0 || args->structureInputDescriptor != NULL ||
		    args->scalarOutputCount != 0 || args->structureOutputSize != 0 ||
		    args->structureOutputDescriptor != NULL) {
			return kIOReturnBadArgument;
		}
		/* This service exposes only logical display type 0 (primary). */
		if (args->scalarInput[0] != 0) ret = kIOReturnUnsupported;
		break;
	case kB2LFBGetLayerDefaultSurface:
		out[0] = b2l_surface_port_in_task(fFB->fClientSurface != NULL ? fFB->fClientSurface : fFB->fSurface, fTask);
		outCount = 1;
		break;
	case kB2LFBSwapBegin:
		IOLockLock(fFB->fLock);
		out[0] = ++fFB->fSwapID;
		IOLockUnlock(fFB->fLock);
		outCount = 1;
		break;
	case kB2LFBSwapEnd: {
		uint8_t rec[B2L_FB_SWAP_REC_SIZE];
		/* B1L-0442: macOS 27's record is 0x6e0 bytes (kern_SwapBegin bzero); its first 0x588 bytes are laid out as
		 * iOS 26's (kern_SwapSetLayer: ids +0x9c, rects +0xac, masks +0x14c). iOS 27 (24B119) sends a longer record
		 * too: with != 0x588 every SwapEnd failed (e00002c2) and nothing showed. Both read the first 0x588 bytes. */
		if (args->structureInputDescriptor != NULL ||
		    args->structureInput == NULL || args->structureInputSize < B2L_FB_SWAP_REC_SIZE) {
			ret = kIOReturnBadArgument;
			break;
		}
		static bool b2l_rec_size_said;
		if (!b2l_rec_size_said) {
			b2l_rec_size_said = true;
			IOLog("B2L FB: SwapEnd record 0x%llx bytes\n", (uint64_t)args->structureInputSize);
		}
		memcpy(rec, args->structureInput, sizeof(rec));
		__atomic_add_fetch(&b2l_fb_swaps, 1, __ATOMIC_RELAXED);   /* B1L-0113 */
		fFB->swap(rec);
		break;
	}
	case kB2LFBGetID:
		out[0] = 0;
		outCount = 1;
		break;
	case kB2LFBGetDisplaySize:
		out[0] = fFB->fLogicalW;
		out[1] = fFB->fLogicalH;
		outCount = 2;
		break;
	case kB2LFBIsMainDisplay:
		out[0] = 1;
		outCount = 1;
		break;
	case kB2LFBGetDotPitch:
		out[0] = B2L_FB_DOT_PITCH;
		outCount = 1;
		break;
	case kB2LFBNotifications:
		if (args->scalarInputCount >= 3 && args->scalarInput && args->scalarInput[2] < B2L_FB_NOTIFY_TYPES) {
			uint32_t type = (uint32_t)args->scalarInput[2];
			IOLockLock(fFB->fLock);
			fFunc[type] = args->scalarInput[0];
			fRefcon[type] = args->scalarInput[1];
			IOLockUnlock(fFB->fLock);
			char name[32];
			proc_selfname(name, sizeof(name));
			IOLog("B2L FB: %s notifications type %u %s\n", name, type,
			    args->scalarInput[0] ? "on" : "off");
		}
		break;
	case kB2LFBSwapWait:
		b2l_zc_swap_wait();   /* B1L-0488 */
		break;
    default:
#if XNU_TARGET_OS_OSX
	/* B1L-0419: macOS WindowServer stops its display setup when selectors 15, 22, 29, 33, 57, 83 are refused and
	 * never swaps. Same idea as ios-guacamole's IOHIDSystem stand-in: accept, zero the outputs, log (below). */
	{
		for (uint32_t i = 0; args->scalarOutput != NULL && i < args->scalarOutputCount; i++) {
			args->scalarOutput[i] = 0;
		}
		if (args->structureOutput != NULL && args->structureOutputSize != 0) {
			bzero(args->structureOutput, args->structureOutputSize);
		}
		outCount = args->scalarOutputCount < 2 ? args->scalarOutputCount : 2;
		ret = kIOReturnSuccess;
	}
#else
	ret = kIOReturnUnsupported;
#endif
	break;
	}

    if(outCount && (args->scalarOutputCount<outCount || !args->scalarOutput))return kIOReturnNoSpace;
    for(uint32_t i=0;i<outCount;++i)args->scalarOutput[i]=out[i];
    args->scalarOutputCount=outCount;

	if (args->structureOutputDescriptor == NULL && args->structureOutput != NULL) {
		bzero(args->structureOutput, args->structureOutputSize);
	}
	if (selector >= 64 || !(b2l_fb_logged & (1ULL << selector))) {
		if (selector < 64) {
			b2l_fb_logged |= 1ULL << selector;
		}
		char name[32];
		proc_selfname(name, sizeof(name));
		IOLog("B2L FB: %s sel %u in %u/%u out %u/%u -> 0x%x\n", name, selector,
		    args->scalarInputCount, args->structureInputSize,
		    args->scalarOutputCount, args->structureOutputSize, ret);
	}
	return ret;
}
#endif /* B2L */

/* B1L-0486: see b2l_zc_note_shown */
extern "C" uint32_t
b2l_fb_zc_busy(void)   /* kern.hakios.zc_busy, b2l_mali_core.c */
{
	uint32_t v = b2l_zc_busy_id;
	b2l_zc_busy_reads++;
	if (v != 0 && (b2l_zc_decon == NULL || (b2l_zc_decon[B2L_DECON_UPDATE_REQ] & B2L_DECON_UPDATE_BITS) == 0)) {
		b2l_zc_busy_id = 0;   /* the panel took the newer frame: the old surface is free */
		v = 0;
	}
	if (v != 0) {
		b2l_zc_busy_hits++;
	}
	return v;
}

/* B1L-0488: see b2l_zc_swapwait. Waits (20 ms at most, as the swap did) for the panel to take the flip left to it. */
static void
b2l_zc_swap_wait(void)
{
	b2l_zc_diag.sw_calls++;
	if (!b2l_zc_sw_pending || b2l_zc_decon == NULL) {
		return;
	}
	uint64_t w0 = mach_absolute_time();
	for (int i = 0; (b2l_zc_decon[B2L_DECON_UPDATE_REQ] & B2L_DECON_UPDATE_BITS) != 0 && i < 80; i++) {
		delay_for_interval(250, NSEC_PER_USEC);
	}
	b2l_zc_sw_pending = false;
	b2l_zc_diag.sw_waits++;
	b2l_zc_diag.sw_abs += mach_absolute_time() - w0;
}
