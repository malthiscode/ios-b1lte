/*
 * The preview's quarter turn. CMCapture turns and scales each picture of the camera with VideoToolbox, whose rotation has
 * Apple's scaler (AppleM2ScalerCSCDriver) or, here, nothing quick. The plain case -- 4:2:0 in 8 bits, one size to another
 * not much smaller -- is done by camera_turn.h instead, on every core. VideoToolbox itself says which of the eight ways a
 * turn is: the first picture of each kind is a test picture turned by both, and a kind that matches none stays its.
 *
 * After camera_rotate.c of ios27-s9plus-exynos (danstronics, https://github.com/danstronics/ios27-s9plus-exynos,
 * patches/0003, tools/ios27/camera; MIT License, the Scion contributors).
 */
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CGGeometry.h>
#include <CoreVideo/CoreVideo.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <mach/mach_time.h>
#include <math.h>
#include <objc/runtime.h>
#include <pthread.h>
#include <stdio.h>
#include "camera_turn.h"

void hakios_camera_say(const char *format, ...) __attribute__((format(printf, 1, 2)));
#define say hakios_camera_say

typedef int (*rotate_fn)(id, SEL, void *, CVPixelBufferRef, CGRect, CVPixelBufferRef, CGRect, BOOL);
static rotate_fn original_rotate;

enum { PIECES = 8, MOST = 2240 };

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

/* the picture turned into its rectangle, black around it */
static bool
turn(CVPixelBufferRef src, CGRect sr, CVPixelBufferRef dst, CGRect dr, int way, bool video)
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
		uint8_t *d = CVPixelBufferGetBaseAddressOfPlane(dst, n);
		size_t stride = CVPixelBufferGetBytesPerRowOfPlane(dst, n), w0 = CVPixelBufferGetWidth(dst), h0 = CVPixelBufferGetHeightOfPlane(dst, n);
		uint32_t x = (uint32_t)dr.origin.x, y = (uint32_t)dr.origin.y >> n, w = (uint32_t)dr.size.width, h = (uint32_t)dr.size.height >> n;
		int black = n ? 128 : video ? 16 : 0;

		for (size_t r = 0; r < h0; r++) {
			if (r < y || r >= y + h) {
				memset(d + r * stride, black, w0);
			} else {
				memset(d + r * stride, black, x);
				memset(d + r * stride + x + w, black, w0 - x - w);
			}
		}
		j.p[n] = (struct r_plane){ CVPixelBufferGetBaseAddressOfPlane(src, n), CVPixelBufferGetBytesPerRowOfPlane(src, n),
			(uint32_t)CVPixelBufferGetWidth(src) >> n, (uint32_t)CVPixelBufferGetHeight(src) >> n, d + y * stride + x, stride, w >> n, h,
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
like(CVPixelBufferRef pb)
{
	const void *key = kCVPixelBufferIOSurfacePropertiesKey;
	CFDictionaryRef empty = CFDictionaryCreate(NULL, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	const void *value = empty;
	CFDictionaryRef a = CFDictionaryCreate(NULL, &key, &value, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	CVPixelBufferRef out = NULL;

	CVPixelBufferCreate(NULL, CVPixelBufferGetWidth(pb), CVPixelBufferGetHeight(pb), CVPixelBufferGetPixelFormatType(pb), a, &out);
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

/* the mean difference of two pictures inside the rectangle, a plane (around it VideoToolbox may leave the colours at 0) */
static void
apart(CVPixelBufferRef a, CVPixelBufferRef b, CGRect dr, double e[2])
{
	CVPixelBufferLockBaseAddress(a, kCVPixelBufferLock_ReadOnly);
	CVPixelBufferLockBaseAddress(b, kCVPixelBufferLock_ReadOnly);
	for (int n = 0; n < 2; n++) {
		const uint8_t *p = CVPixelBufferGetBaseAddressOfPlane(a, n), *q = CVPixelBufferGetBaseAddressOfPlane(b, n);
		size_t ps = CVPixelBufferGetBytesPerRowOfPlane(a, n), qs = CVPixelBufferGetBytesPerRowOfPlane(b, n), k = 0;
		uint64_t sum = 0;

		for (size_t y = (size_t)dr.origin.y >> n; y < (size_t)(dr.origin.y + dr.size.height) >> n; y += 7) {
			for (size_t x = (size_t)dr.origin.x; x < (size_t)(dr.origin.x + dr.size.width); x += 5, k++) {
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
find_way(id self, SEL sel, void *session, CVPixelBufferRef src, CGRect sr, CVPixelBufferRef dst, CGRect dr, BOOL black, bool video)
{
	CVPixelBufferRef s = like(src), d = like(dst), m = like(dst);
	double least[2] = { 1e9, 1e9 }, theirs = 0, ours = 0;
	int best = -1, r = -1;

	if (s != NULL && d != NULL && m != NULL) {
		draw_test(s);
		uint64_t t = mach_absolute_time();
		r = original_rotate(self, sel, session, s, sr, d, dr, black);
		theirs = ms_since(t);
		for (int way = 0; r == 0 && way < 8; way++) {
			double e[2];

			t = mach_absolute_time();
			if (!turn(s, sr, m, dr, way, video)) {
				continue;
			}
			ours = ms_since(t);
			apart(d, m, dr, e);
			if (e[0] + e[1] < least[0] + least[1]) {
				least[0] = e[0], least[1] = e[1], best = way;
			}
		}
	}
	bool same = best >= 0 && least[0] < 1.5 && least[1] < 1.5;

	say("the preview's turn, %zux%zu to %.0fx%.0f: VideoToolbox's (%d, %.1f ms) is way %d (ours %.1f ms), %.2f and %.2f from it: %s",
	    CVPixelBufferGetWidth(src), CVPixelBufferGetHeight(src), dr.size.width, dr.size.height, r, theirs, best, ours, least[0], least[1],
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

/* whether camera_turn.h can do it: whole even rectangles inside their pictures, not much smaller than their source */
static bool
plain(CVPixelBufferRef src, CGRect sr, CVPixelBufferRef dst, CGRect dr, BOOL black)
{
	uint32_t sf = CVPixelBufferGetPixelFormatType(src);
	size_t w0 = CVPixelBufferGetWidth(src), h0 = CVPixelBufferGetHeight(src), dw = CVPixelBufferGetWidth(dst), dh = CVPixelBufferGetHeight(dst);
	CGFloat sw = sr.size.width, sh = sr.size.height, w = dr.size.width, h = dr.size.height;

	/* (first the comparisons a NaN fails: BWPixelTransferNode's crop rect was one) */
	if (!(sr.origin.x >= 0 && sr.origin.y >= 0 && sw >= 64 && sh >= 64 && sr.origin.x + sw <= w0 && sr.origin.y + sh <= h0 && dr.origin.x >= 0 &&
	    dr.origin.y >= 0 && w >= 64 && h >= 64 && dr.origin.x + w <= dw && dr.origin.y + h <= dh)) {
		return false;
	}
	uint32_t x = (uint32_t)dr.origin.x, y = (uint32_t)dr.origin.y, iw = (uint32_t)w, ih = (uint32_t)h;
	return (sf == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange || sf == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange) &&
	    CVPixelBufferGetPixelFormatType(dst) == sf && dr.origin.x == x && dr.origin.y == y && w == iw && h == ih &&
	    ((x | y | iw | ih | w0 | h0) & 1) == 0 && w0 <= MOST && h0 <= MOST && w <= MOST && h <= MOST && fmax(sw, sh) < TURN_SMALLER * fmax(w, h) &&
	    fmin(sw, sh) < TURN_SMALLER * fmin(w, h) && (black || (w == dw && h == dh));
}

struct kind {
	uint32_t rotation, flip_x, flip_y, sw, sh, format, dw, dh, dx, dy;
	float part[4];
};

static int
rotate(id self, SEL sel, void *session, CVPixelBufferRef src, CGRect sr, CVPixelBufferRef dst, CGRect dr, BOOL black)
{
	enum { KINDS = 12 };
	static struct { struct kind k; int way; } known[KINDS];
	static unsigned have, turned;
	static double sum;
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	int way = -1;

	if (session != NULL && src != NULL && dst != NULL && plain(src, sr, dst, dr, black)) {
		uint32_t format = CVPixelBufferGetPixelFormatType(src);
		bool video = format == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
		struct kind k = { property(session, CFSTR("Rotation")), property(session, CFSTR("FlipHorizontalOrientation")),
			property(session, CFSTR("FlipVerticalOrientation")), (uint32_t)CVPixelBufferGetWidth(src), (uint32_t)CVPixelBufferGetHeight(src),
			format, (uint32_t)dr.size.width, (uint32_t)dr.size.height, (uint32_t)dr.origin.x, (uint32_t)dr.origin.y,
			{ (float)sr.origin.x, (float)sr.origin.y, (float)sr.size.width, (float)sr.size.height } };
		uint64_t t = mach_absolute_time();
		unsigned i = 0;

		pthread_mutex_lock(&lock);
		while (i < have && memcmp(&known[i].k, &k, sizeof(k)) != 0) {
			i++;
		}
		if (i == have && have < KINDS) {
			known[i].k = k;
			known[i].way = find_way(self, sel, session, src, sr, dst, dr, black, video);
			have++;
			t = mach_absolute_time();
		}
		way = i < have ? known[i].way : -1;
		pthread_mutex_unlock(&lock);
		if (way >= 0 && turn(src, sr, dst, dr, way, video)) {
			CVBufferPropagateAttachments(src, dst);
			pthread_mutex_lock(&lock);
			sum += ms_since(t);
			if (++turned % 300 == 0) {
				say("the preview's turn: %.1f ms a picture (%u so far)", sum / 300, turned);
				sum = 0;
			}
			pthread_mutex_unlock(&lock);
			return 0;
		}
	}
	static volatile unsigned others;

	uint64_t t = mach_absolute_time();
	int r = original_rotate(self, sel, session, src, sr, dst, dr, black);

	if (src != NULL && dst != NULL && __atomic_fetch_add(&others, 1, __ATOMIC_RELAXED) % 300 == 0) {
		say("a turn of VideoToolbox's: %zux%zu %08x, %.0fx%.0f of it, to %.0fx%.0f of %zux%zu %08x: %d, %.1f ms", CVPixelBufferGetWidth(src),
		    CVPixelBufferGetHeight(src), CVPixelBufferGetPixelFormatType(src), sr.size.width, sr.size.height, dr.size.width, dr.size.height,
		    CVPixelBufferGetWidth(dst), CVPixelBufferGetHeight(dst), CVPixelBufferGetPixelFormatType(dst), r, ms_since(t));
	}
	return r;
}

void
hakios_camera_rotate_init(void)
{
	Class cls = objc_getClass("BWPixelBufferTransferRenderer");
	Method m = cls != Nil ? class_getInstanceMethod(cls, sel_registerName("doPixelRotationTransferWithSession:sourceBuffer:sourceRect:"
	    "destinationBuffer:destinationRect:blackFillUnalignedEdges:")) : NULL;

	if (m == NULL || method_getNumberOfArguments(m) != 8) {
		say("no rotation of CMCapture's to replace: the preview's turn stays VideoToolbox's");
		return;
	}
	original_rotate = (rotate_fn)method_getImplementation(m);
	method_setImplementation(m, (IMP)rotate);
}
