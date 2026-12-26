/*
 * The preview's quarter turn. CMCapture's Preview Scaler (-[BWPixelTransferNode renderSampleBuffer:forInput:]) turns and
 * scales each picture of the camera to the screen's size with VTPixelRotationSessionRotateImage, or ...RotateSubImage when
 * it is cropped: Apple's scaler (AppleM2ScalerCSCDriver) or, here, a compute pass that held the GPU some 800 ms a picture (hw44). The plain case
 * -- 4:2:0 in 8 bits, onto a whole picture not much smaller -- is done by camera_turn.h instead, on every core.
 * VideoToolbox itself says which of the eight ways a turn is: a small test picture is turned by both the first time, and
 * a turn that matches none stays its.
 *
 * The turning is after camera_rotate.c of ios27-s9plus-exynos (danstronics,
 * https://github.com/danstronics/ios27-s9plus-exynos, patches/0003, tools/ios27/camera; MIT License, the Scion
 * contributors), which replaces a method of CMCapture's that this preview does not come through.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CGGeometry.h>
#include <CoreVideo/CoreVideo.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <libkern/OSCacheControl.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <math.h>
#include <objc/runtime.h>
#include <pthread.h>
#include <ptrauth.h>
#include <stdio.h>
#include <sys/sysctl.h>
#include "camera_turn.h"

void hakios_camera_say(const char *format, ...) __attribute__((format(printf, 1, 2)));
#define say hakios_camera_say

typedef int (*rotate_fn)(void *, CVPixelBufferRef, CGRect, CVPixelBufferRef, CGRect);
typedef int (*rotate_whole_fn)(void *, CVPixelBufferRef, CVPixelBufferRef);
static rotate_fn original_rotate;
static rotate_whole_fn original_whole;

enum { PIECES = 8, MOST = 2240, MOST_ROWS = 4096 };

static double
ms_since(uint64_t t)
{
	static mach_timebase_info_data_t tb;

	if (tb.denom == 0) {
		mach_timebase_info(&tb);
	}
	return (double)(mach_absolute_time() - t) * tb.numer / tb.denom / 1e6;
}

struct job {
	struct r_plane p[2];
	volatile uint32_t failed;
};

static void
piece(void *context, size_t i)
{
	struct job *j = context;

	for (int n = 0; n < 2; n++) {
		uint32_t h = j->p[n].dh;

		if (!r_rows(&j->p[n], (uint32_t)(h * i / PIECES), (uint32_t)(h * (i + 1) / PIECES))) {
			__atomic_store_n(&j->failed, 1, __ATOMIC_RELAXED);
		}
	}
	__atomic_thread_fence(__ATOMIC_RELEASE);
}

/* a part of a picture turned into a part of another (even numbers) */
static bool
turn(CVPixelBufferRef src, CGRect sr, CVPixelBufferRef dst, CGRect dr, int way)
{
	struct job j = { .failed = 0 };

	if (CVPixelBufferLockBaseAddress(src, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) {
		return false;
	}
	if (CVPixelBufferLockBaseAddress(dst, 0) != kCVReturnSuccess) {
		CVPixelBufferUnlockBaseAddress(src, kCVPixelBufferLock_ReadOnly);
		return false;
	}
	for (int n = 0; n < 2; n++) {
		size_t stride = CVPixelBufferGetBytesPerRowOfPlane(dst, n);
		uint8_t *to = (uint8_t *)CVPixelBufferGetBaseAddressOfPlane(dst, n) + ((size_t)dr.origin.y >> n) * stride + (size_t)dr.origin.x;

		j.p[n] = (struct r_plane){ CVPixelBufferGetBaseAddressOfPlane(src, n), CVPixelBufferGetBytesPerRowOfPlane(src, n),
			(uint32_t)CVPixelBufferGetWidth(src) >> n, (uint32_t)CVPixelBufferGetHeight(src) >> n,
			to, stride, (uint32_t)dr.size.width >> n, (uint32_t)dr.size.height >> n,
			n + 1, way, (float)sr.origin.x / (n + 1), (float)sr.origin.y / (n + 1), (float)sr.size.width / (n + 1),
			(float)sr.size.height / (n + 1) };
	}
	dispatch_apply_f(PIECES, dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), &j, piece);
	__atomic_thread_fence(__ATOMIC_ACQUIRE);        /* (the pieces' writes before the next reader's: deliver() in camera_device.c) */
	CVPixelBufferUnlockBaseAddress(dst, 0);
	CVPixelBufferUnlockBaseAddress(src, kCVPixelBufferLock_ReadOnly);
	return j.failed == 0;
}

static CVPixelBufferRef
like(CVPixelBufferRef pb, size_t width, size_t height)
{
	const void *key = kCVPixelBufferIOSurfacePropertiesKey;
	CFDictionaryRef empty = CFDictionaryCreate(NULL, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	const void *value = empty;
	CFDictionaryRef a = CFDictionaryCreate(NULL, &key, &value, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	CVPixelBufferRef out = NULL;

	CVPixelBufferCreate(NULL, width, height, CVPixelBufferGetPixelFormatType(pb), a, &out);
	CFRelease(a);
	CFRelease(empty);
	if (out != NULL) {
		CVBufferPropagateAttachments(pb, out);
	}
	return out;
}

/* a picture with no symmetry */
static void
draw_test(CVPixelBufferRef s)
{
	CVPixelBufferLockBaseAddress(s, 0);
	for (int n = 0; n < 2; n++) {
		uint8_t *b = CVPixelBufferGetBaseAddressOfPlane(s, n);
		size_t stride = CVPixelBufferGetBytesPerRowOfPlane(s, n), w = CVPixelBufferGetWidth(s) >> n, h = CVPixelBufferGetHeight(s) >> n;

		for (size_t y = 0; y < h; y++) {
			for (size_t x = 0; x < w; x++) {
				double u = (double)x / w, v = (double)y / h;

				if (n == 0) {
					b[y * stride + x] = (uint8_t)(60 + 110 * u + 50 * v + 10 * sin(u * 19));
				} else {
					b[y * stride + 2 * x] = (uint8_t)(100 + 50 * u);
					b[y * stride + 2 * x + 1] = (uint8_t)(100 + 50 * v);
				}
			}
		}
	}
	CVPixelBufferUnlockBaseAddress(s, 0);
}

/* the mean difference of two pictures, a plane */
static void
apart(CVPixelBufferRef a, CVPixelBufferRef b, double e[2])
{
	CVPixelBufferLockBaseAddress(a, kCVPixelBufferLock_ReadOnly);
	CVPixelBufferLockBaseAddress(b, kCVPixelBufferLock_ReadOnly);
	for (int n = 0; n < 2; n++) {
		const uint8_t *p = CVPixelBufferGetBaseAddressOfPlane(a, n), *q = CVPixelBufferGetBaseAddressOfPlane(b, n);
		size_t ps = CVPixelBufferGetBytesPerRowOfPlane(a, n), qs = CVPixelBufferGetBytesPerRowOfPlane(b, n), k = 0;
		uint64_t sum = 0;

		for (size_t y = 0; y < CVPixelBufferGetHeightOfPlane(a, n); y += 7) {
			for (size_t x = 0; x < CVPixelBufferGetWidth(a); x += 5, k++) {
				sum += (uint64_t)abs(p[y * ps + x] - q[y * qs + x]);
			}
		}
		e[n] = (double)sum / k;
	}
	CVPixelBufferUnlockBaseAddress(b, kCVPixelBufferLock_ReadOnly);
	CVPixelBufferUnlockBaseAddress(a, kCVPixelBufferLock_ReadOnly);
}

/* VideoToolbox's own answer on the test picture against each of the eight ways: the one that matches, or -1 */
static int
find_way(void *session, CVPixelBufferRef src, CVPixelBufferRef dst)
{
	enum { W = 640, H = 480 };
	bool wide = CVPixelBufferGetWidth(dst) > CVPixelBufferGetHeight(dst);
	size_t dw = wide ? W : 432, dh = wide ? 432 : W;
	CGRect sr = CGRectMake(0, 0, W, H), dr = CGRectMake(0, 0, dw, dh);
	CVPixelBufferRef s = like(src, W, H), d = like(dst, dw, dh), m = like(dst, dw, dh);
	double least[2] = { 1e9, 1e9 }, theirs = 0, ours = 0;
	int best = -1, r = -1;

	if (s != NULL && d != NULL && m != NULL) {
		draw_test(s);
		uint64_t t = mach_absolute_time();
		r = original_rotate(session, s, sr, d, dr);
		theirs = ms_since(t);
		for (int way = 0; r == 0 && way < 8; way++) {
			double e[2];

			t = mach_absolute_time();
			if (!turn(s, sr, m, dr, way)) {
				continue;
			}
			ours = ms_since(t);
			apart(d, m, e);
			if (e[0] + e[1] < least[0] + least[1]) {
				least[0] = e[0], least[1] = e[1], best = way;
			}
		}
	}
	bool same = best >= 0 && least[0] < 1.5 && least[1] < 1.5;

	say("the preview's turn, %zux%zu to %zux%zu: tried on %dx%d, VideoToolbox's (%d, %.1f ms) is way %d (ours %.1f ms), %.2f and %.2f from it: %s",
	    CVPixelBufferGetWidth(src), CVPixelBufferGetHeight(src), CVPixelBufferGetWidth(dst), CVPixelBufferGetHeight(dst), W, H, r, theirs,
	    best, ours, least[0], least[1],
	    same ? "ours from here on" : "left to VideoToolbox");
	CVPixelBufferRelease(s);
	CVPixelBufferRelease(d);
	CVPixelBufferRelease(m);
	return same ? best : -1;
}

/* a property of the rotation session, as a number that tells its values apart */
static uint32_t
property(void *session, CFStringRef key)
{
	static int (*copy)(void *, CFStringRef, CFAllocatorRef, void *);
	CFTypeRef v = NULL;
	uint32_t r;

	if (copy == NULL) {
		copy = (int (*)(void *, CFStringRef, CFAllocatorRef, void *))dlsym(RTLD_DEFAULT, "VTSessionCopyProperty");
	}
	if (copy == NULL || copy(session, key, NULL, &v) != 0 || v == NULL) {
		return 77;
	}
	r = CFGetTypeID(v) == CFBooleanGetTypeID() ? CFBooleanGetValue(v) : (uint32_t)CFHash(v);
	CFRelease(v);
	return r;
}

/* whether camera_turn.h can do it: a part of a picture onto one of another, not much smaller */
static bool
plain(CVPixelBufferRef src, CGRect sr, CVPixelBufferRef dst, CGRect dr)
{
	uint32_t f = CVPixelBufferGetPixelFormatType(src);
	size_t w0 = CVPixelBufferGetWidth(src), h0 = CVPixelBufferGetHeight(src), w = CVPixelBufferGetWidth(dst), h = CVPixelBufferGetHeight(dst);
	CGFloat sw = sr.size.width, sh = sr.size.height;

	/* (first the comparisons a NaN fails: BWPixelTransferNode's crop rect was one) */
	return sr.origin.x >= 0 && sr.origin.y >= 0 && sw >= 64 && sh >= 64 && sr.origin.x + sw <= w0 && sr.origin.y + sh <= h0 &&
	    dr.origin.x >= 0 && dr.origin.y >= 0 && dr.size.width >= 64 && dr.size.height >= 64 && dr.origin.x + dr.size.width <= w &&
	    dr.origin.y + dr.size.height <= h && fmod(dr.origin.x, 2) == 0 && fmod(dr.origin.y, 2) == 0 && fmod(dr.size.width, 2) == 0 &&
	    fmod(dr.size.height, 2) == 0 &&
	    (f == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange || f == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange) &&
	    CVPixelBufferGetPixelFormatType(dst) == f && ((w0 | h0 | w | h) & 1) == 0 && w0 <= MOST && h0 <= MOST && w <= R_LINE && h <= MOST_ROWS &&
	    fmax(sw, sh) < TURN_SMALLER * fmin(dr.size.width, dr.size.height);
}

struct kind {
	uint32_t rotation, flip_x, flip_y;
};

/* the kernel's hw.camera_cpu_turn (boot-arg cam_turn), looked at for each picture: 0 leaves them all to VideoToolbox */
static bool
wanted(void)
{
	static volatile int before = -1;
	int on = 1;
	size_t size = sizeof(on);

	if (sysctlbyname("hw.camera_cpu_turn", &on, &size, NULL, 0) != 0) {
		on = 1;
	}
	if (__atomic_exchange_n(&before, on, __ATOMIC_RELAXED) != on) {
		say("the preview's turn: hw.camera_cpu_turn is %d", on);
	}
	return on != 0;
}

/* the way the session turns, of the eight, tried at its first picture: -1 when none of them is VideoToolbox's */
static int
way_of(void *session, CVPixelBufferRef src, CVPixelBufferRef dst)
{
	enum { KINDS = 16 };            /* (four rotations, two flips: all there are) */
	static struct { struct kind k; int way; } known[KINDS];
	static unsigned have;
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	struct kind k = { property(session, CFSTR("Rotation")), property(session, CFSTR("FlipHorizontalOrientation")),
		property(session, CFSTR("FlipVerticalOrientation")) };
	unsigned i = 0;
	int way;

	pthread_mutex_lock(&lock);
	while (i < have && memcmp(&known[i].k, &k, sizeof(k)) != 0) {
		i++;
	}
	if (i == have && have < KINDS) {
		known[i].k = k;
		known[i].way = find_way(session, src, dst);
		have++;
	}
	way = i < have ? known[i].way : -1;
	pthread_mutex_unlock(&lock);
	return way;
}

/* true: turned here; false: it is VideoToolbox's to do */
static bool
ours(void *session, CVPixelBufferRef src, CGRect sr, CVPixelBufferRef dst, CGRect dr)
{
	static unsigned turned;
	static double sum, age;
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	uint64_t t;

	if (wanted() && session != NULL && src != NULL && dst != NULL && plain(src, sr, dst, dr)) {
		int way = way_of(session, src, dst);

		t = mach_absolute_time();
		if (way >= 0 && turn(src, sr, dst, dr, way)) {
			CFTypeRef taken = CVBufferCopyAttachment(src, CFSTR("HakiosTaken"), NULL);
			int64_t when = 0;

			CVBufferPropagateAttachments(src, dst);
			if (taken != NULL) {
				CFNumberGetValue(taken, kCFNumberSInt64Type, &when);
				CFRelease(taken);
			}
			pthread_mutex_lock(&lock);
			sum += ms_since(t);
			age += when != 0 ? ms_since((uint64_t)when) : 0;
			if (++turned % 300 == 0) {
				say("the preview's turn: %.1f ms a picture, done %.0f ms after the sensor's frame (%u so far)", sum / 300, age / 300, turned);
				sum = age = 0;
			}
			pthread_mutex_unlock(&lock);
			return true;
		}
	}
	return false;
}

static void
say_theirs(CVPixelBufferRef src, CGRect sr, CVPixelBufferRef dst, CGRect dr, int r, uint64_t t)
{
	static volatile unsigned others;

	if (src != NULL && dst != NULL && __atomic_fetch_add(&others, 1, __ATOMIC_RELAXED) % 300 == 0) {
		say("a turn of VideoToolbox's: %zux%zu %08x, %.0fx%.0f of it, to %.0fx%.0f of %zux%zu %08x: %d, %.1f ms", CVPixelBufferGetWidth(src),
		    CVPixelBufferGetHeight(src), CVPixelBufferGetPixelFormatType(src), sr.size.width, sr.size.height, dr.size.width, dr.size.height,
		    CVPixelBufferGetWidth(dst), CVPixelBufferGetHeight(dst), CVPixelBufferGetPixelFormatType(dst), r, ms_since(t));
	}
}

static int
rotate(void *session, CVPixelBufferRef src, CGRect sr, CVPixelBufferRef dst, CGRect dr)
{
	uint64_t t = mach_absolute_time();
	int r = 0;

	if (!ours(session, src, sr, dst, dr)) {
		r = original_rotate(session, src, sr, dst, dr);
		say_theirs(src, sr, dst, dr, r, t);
	}
	return r;
}

static volatile double frame_aspect, frame_x, frame_y;

/* the preview's frame on its surface (CMCapture's primary capture rect), as the preview stitcher was told it */
void
hakios_camera_preview_frame(double aspect, double x, double y)
{
	frame_x = x;
	frame_y = y;
	frame_aspect = aspect;
}

/*
 * A picture for a surface of another shape: its place there, the rest of the surface made black. The preview's surface is
 * the whole screen's, and the stitcher, which is passed by, put the picture in the frame the app shows in it: turned onto
 * the whole surface, a 4:3 picture was 1.6 times too tall on a Galaxy S10 (hw47). False: the whole surface is its.
 */
static bool
placed(void *session, CVPixelBufferRef src, CGRect *sr, CVPixelBufferRef dst, CGRect *dr)
{
	static volatile uint64_t told;
	uint32_t f = CVPixelBufferGetPixelFormatType(dst), w = (uint32_t)CVPixelBufferGetWidth(dst), h = (uint32_t)CVPixelBufferGetHeight(dst);
	uint32_t sw = (uint32_t)CVPixelBufferGetWidth(src), sh = (uint32_t)CVPixelBufferGetHeight(src);
	struct r_rect from, to;
	int way;

	if ((f != kCVPixelFormatType_420YpCbCr8BiPlanarFullRange && f != kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange) || session == NULL ||
	    CVPixelBufferGetPixelFormatType(src) != f ||
	    sw < 64 || sh < 64 || w < 64 || h < 64 || ((sw | sh | w | h) & 1) != 0) {
		return false;
	}
	/* the way found by trying: the session's "Rotation", read as text, said no quarter turn where there was one (hw48) */
	way = way_of(session, src, dst);
	if (!r_place(sw, sh, way >= 0 ? way & 1 : (sw > sh) != (w > h), w, h, frame_aspect, frame_x, frame_y, &from, &to) ||
	    CVPixelBufferLockBaseAddress(dst, 0) != kCVReturnSuccess) {
		return false;
	}
	for (int n = 0; n < 2; n++) {
		r_around(CVPixelBufferGetBaseAddressOfPlane(dst, n), CVPixelBufferGetBytesPerRowOfPlane(dst, n), w >> n, h >> n, n + 1,
		    (struct r_rect){ to.x >> n, to.y >> n, to.w >> n, to.h >> n },
		    n == 1 ? 128 : f == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange ? 16 : 0);
	}
	CVPixelBufferUnlockBaseAddress(dst, 0);
	uint64_t now = (uint64_t)sw << 48 ^ (uint64_t)from.w << 36 ^ (uint64_t)to.w << 24 ^ (uint64_t)to.h << 12 ^ to.y;

	if (__atomic_exchange_n(&told, now, __ATOMIC_RELAXED) != now) {
		say("the preview's place: %ux%u of %ux%u to %ux%u at %u,%u of %ux%u (the app's frame %.3f about %.3f, %.3f; way %d)", from.w, from.h, sw,
		    sh, to.w, to.h, to.x, to.y, w, h, frame_aspect, frame_x, frame_y, way);
	}
	*sr = CGRectMake(from.x, from.y, from.w, from.h);
	*dr = CGRectMake(to.x, to.y, to.w, to.h);
	return true;
}

/* the whole of a picture onto the whole of another (VideoToolbox makes a clean aperture anew: one that has it is its) */
static int
rotate_whole(void *session, CVPixelBufferRef src, CVPixelBufferRef dst)
{
	uint64_t t = mach_absolute_time();
	CGRect sr = CGRectMake(0, 0, 0, 0), dr = sr;
	CFTypeRef aperture = NULL;
	bool part = false;
	int r = 0;

	if (src != NULL && dst != NULL) {
		sr = CGRectMake(0, 0, CVPixelBufferGetWidth(src), CVPixelBufferGetHeight(src));
		dr = CGRectMake(0, 0, CVPixelBufferGetWidth(dst), CVPixelBufferGetHeight(dst));
		aperture = CVBufferCopyAttachment(src, kCVImageBufferCleanApertureKey, NULL);
		part = aperture == NULL && original_rotate != NULL && placed(session, src, &sr, dst, &dr);
	}
	if (aperture != NULL || !ours(session, src, sr, dst, dr)) {
		r = part ? original_rotate(session, src, sr, dst, dr) : original_whole(session, src, dst);
		say_theirs(src, sr, dst, dr, r, t);
	}
	if (aperture != NULL) {
		CFRelease(aperture);
	}
	return r;
}

/* the code that a stub (adrp x16; add x16, x16; br x16; brk) at AT goes to, or 0 */
static uint64_t
stub_target(uint64_t at)
{
	const uint32_t *w = (const uint32_t *)(uintptr_t)at;
	int64_t pages;

	if ((w[0] & 0x9f00001f) != 0x90000010 || (w[1] & 0xffc003ff) != 0x91000210 || w[2] != 0xd61f0200) {
		return 0;
	}
	pages = (int64_t)((uint64_t)((w[0] >> 5 & 0x7ffff) << 2 | (w[0] >> 29 & 3)) << 43) >> 31;
	return (at & ~0xfffull) + (uint64_t)pages + (w[1] >> 10 & 0xfff);
}

/*
 * CMCapture is bound to VideoToolbox inside the shared cache, where __interpose does not reach: the stub its call goes
 * through is made to branch here (its 16 bytes are just what that takes, as components/island/inject_island.c does to a
 * function), and VideoToolbox's function stays whole, to be called. At the library's load: no other thread runs yet.
 */
static bool
take(uint64_t code, void *theirs, void *mine)
{
	enum { WORDS = 0x2c00 / 4 };    /* the method and what follows it: 24B119's calls are 0x12e8, 0x1410 and 0x1660 in */
	uint64_t want = (uint64_t)(uintptr_t)ptrauth_strip(theirs, ptrauth_key_function_pointer), stub = 0;
	uint64_t to = (uint64_t)(uintptr_t)ptrauth_strip(mine, ptrauth_key_function_pointer);
	uint32_t words[4] = { 0x58000050, 0xd61f0200, (uint32_t)to, (uint32_t)(to >> 32) };        /* ldr x16, #8; br x16 */

	for (unsigned i = 0; i < WORDS && stub == 0; i++) {
		uint32_t w = ((const uint32_t *)(uintptr_t)code)[i];

		if (w >> 26 == 0x25) {          /* bl */
			uint64_t at = code + 4 * i + (uint64_t)((int64_t)((uint64_t)w << 38) >> 36);

			stub = stub_target(at) == want ? at : 0;
		}
	}
	vm_address_t page = (vm_address_t)(stub & ~(uint64_t)(vm_page_size - 1));

	if (stub == 0 || (stub & (vm_page_size - 1)) > vm_page_size - sizeof(words) ||
	    vm_protect(mach_task_self(), page, vm_page_size, 0, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY) != KERN_SUCCESS) {
		return false;
	}
	memcpy((void *)(uintptr_t)stub, words, sizeof(words));
	vm_protect(mach_task_self(), page, vm_page_size, 0, VM_PROT_READ | VM_PROT_EXECUTE);
	sys_icache_invalidate((void *)(uintptr_t)stub, sizeof(words));
	return true;
}

void
hakios_camera_rotate_init(void)
{
	Class cls = objc_getClass("BWPixelTransferNode");
	Method m = cls != Nil ? class_getInstanceMethod(cls, sel_registerName("renderSampleBuffer:forInput:")) : NULL;
	bool part = false, whole = false;

	original_rotate = (rotate_fn)dlsym(RTLD_DEFAULT, "VTPixelRotationSessionRotateSubImage");
	original_whole = (rotate_whole_fn)dlsym(RTLD_DEFAULT, "VTPixelRotationSessionRotateImage");
	if (m != NULL && original_rotate != NULL && original_whole != NULL) {
		uint64_t code = (uint64_t)(uintptr_t)ptrauth_strip((void *)method_getImplementation(m), ptrauth_key_function_pointer);

		part = take(code, (void *)original_rotate, (void *)rotate);
		whole = take(code, (void *)original_whole, (void *)rotate_whole);
	}
	say("the preview's turn: whole pictures %s, parts %s", whole ? "come here" : "stay VideoToolbox's", part ? "come here" : "stay VideoToolbox's");
}
