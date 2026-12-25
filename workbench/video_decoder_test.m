/*
 * components/video/inject_video.c on a Mac: real H.264 samples through the library, with VideoToolbox's side and the
 * kernel's played here. Each sample must be given back once, with its own picture, whatever the kernel answers.
 */
#import <Foundation/Foundation.h>
#import <VideoToolbox/VideoToolbox.h>
#include <sys/ioctl.h>

#define SAMPLES 100
#define WIDE    640
#define HIGH    368
#define ROWS    448

static int fake_ioctl(int fd, unsigned long what, void *data);
#define ioctl           fake_ioctl
#define open(path, how) (opens_fail ? (errno = EBUSY, -1) : dup(0))
static bool opens_fail;
#include "../components/video/inject_video.c"
#undef open

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "video_decoder_test: %s: line %d: %s\n", now, __LINE__, #x); exit(1); } } while (0)

static const char *now = "start";
static enum { DIRECT, COPIES, WRONG_SURFACE, REFUSES_OPEN, REFUSES_ALL, REFUSES_ONE, DIES, DELAYS } kernel;
static uint32_t held_tag;
static bool holding;
static int answers[SAMPLES], pictures, dropped, errors, opened;
static CVPixelBufferPoolRef pool;
static IOSurfaceID reading[4];                  /* the surfaces the "block" still refers to */

static int
fail(int with)
{
	errno = with;
	return -1;
}

static int
fake_ioctl(int fd, unsigned long what, void *data)
{
	struct hakios_mfc_decode *d = data;
	IOSurfaceRef surface;

	CHECK(fd >= 0);
	if (what == HAKIOS_MFC_OPEN) {
		struct hakios_mfc_open *o = data;

		opened++;
		memset(reading, 0, sizeof(reading));
		o->width = WIDE, o->height = HIGH, o->stride = WIDE, o->rows = ROWS;
		o->flags = kernel == COPIES ? 0 : o->flags;
		return kernel == REFUSES_OPEN ? fail(EIO) : 0;
	}
	CHECK(what == HAKIOS_MFC_DECODE);
	d->slot = d->shown_slot = -1;
	if (d->bytes == 0) {
		d->finished = !holding;
		d->shown = holding, d->shown_tag = held_tag, d->shown_slot = holding ? 3 : -1;
		holding = false;
		return 0;
	}
	if (kernel == REFUSES_ALL || (kernel == REFUSES_ONE && d->tag == 5)) {
		return fail(EBADMSG);
	}
	if (kernel == DIES && d->tag == 5) {
		return fail(EIO);
	}
	if (d->surface == 0) {
		CHECK(d->y != 0 && d->uv != 0 && d->room_width == WIDE && d->room_height == HIGH && d->y_stride % 64 == 0);
		memset((void *)(uintptr_t)d->y, (int)d->tag + 1, WIDE);
		d->shown = 1, d->shown_tag = d->tag;
		return 0;
	}
	if (kernel == WRONG_SURFACE) {
		return fail(ENXIO);
	}
	surface = IOSurfaceLookup(d->surface);
	CHECK(surface != NULL && IOSurfaceGetPlaneCount(surface) == 2);
	/* the shape s10_mfc.c's slot_surface() wants */
	size_t gap = (size_t)((char *)IOSurfaceGetBaseAddressOfPlane(surface, 1) - (char *)IOSurfaceGetBaseAddressOfPlane(surface, 0));

	CHECK(IOSurfaceGetBytesPerRowOfPlane(surface, 0) == WIDE && IOSurfaceGetBytesPerRowOfPlane(surface, 1) == WIDE);
	CHECK(gap >= WIDE * ROWS && gap % 256 == 0 && IOSurfaceGetAllocSize(surface) >= gap + WIDE * ROWS / 2);
	/* (CoreVideo keeps something of its own before the first plane) */
	CHECK(((char *)IOSurfaceGetBaseAddressOfPlane(surface, 0) - (char *)IOSurfaceGetBaseAddress(surface)) % 256 == 0);
	if (d->tag == 0) {
		printf("video_decoder_test: the first plane is %td bytes into its surface, the second %zu after it\n",
		    (char *)IOSurfaceGetBaseAddressOfPlane(surface, 0) - (char *)IOSurfaceGetBaseAddress(surface), gap);
	}
	for (unsigned i = 0; i < 4; i++) {
		CHECK(reading[i] != d->surface);        /* never one that is still referred to */
	}
	memset(IOSurfaceGetBaseAddressOfPlane(surface, 0), (int)d->tag + 1, WIDE);
	CFRelease(surface);
	d->slot = d->tag % (holding ? 3 : 4);     /* (slot 3 has the picture held back) */
	reading[d->slot] = d->surface;
	d->used = 0xF;
	if (kernel == DELAYS && d->tag == 3) {
		held_tag = 3, holding = true;           /* held back until the drain */
		return 0;
	}
	d->shown = 1, d->shown_tag = d->tag, d->shown_slot = d->slot;
	return 0;
}

static CFTypeID class_id(void) { return 0; }
static void *same(void *object) { return object; }
static CVPixelBufferPoolRef get_pool(void *session) { (void)session; return pool; }

static OSStatus
set_attributes(void *session, CFDictionaryRef wanted)
{
	(void)session;
	return CVPixelBufferPoolCreate(NULL, NULL, wanted, &pool);
}

static OSStatus
emit(void *session, void *frame, OSStatus status, uint32_t flags, CVImageBufferRef image)
{
	uintptr_t i = (uintptr_t)frame - 1;

	(void)session;
	CHECK(i < SAMPLES && answers[i]++ == 0);
	if (image != NULL) {
		CHECK(status == noErr && flags == 0);
		CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
		CHECK(*(uint8_t *)CVPixelBufferGetBaseAddressOfPlane(image, 0) == (uint8_t)(i + 1));
		CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
		pictures++;
	} else {
		*(status == noErr ? &dropped : &errors) += 1;
	}
	return noErr;
}

static OSStatus
object_create(CFAllocatorRef allocator, const void *vtable, CFTypeID id, void **out)
{
	(void)allocator, (void)vtable, (void)id;
	*out = malloc(base_class.storage);
	memset(*out, 0xA5, base_class.storage);
	return noErr;
}

static OSStatus
session(const char *name, int how, NSArray *samples)
{
	CMFormatDescriptionRef format = CMSampleBufferGetFormatDescription((__bridge CMSampleBufferRef)samples[0]);
	void *object;
	OSStatus status;

	now = name;
	kernel = how;
	memset(answers, 0, sizeof(answers));
	pictures = dropped = errors = opened = 0;
	holding = false;
	if ((status = create('avc1', NULL, &object)) != noErr) {
		return status;
	}
	status = start(object, NULL, format);
	for (uintptr_t i = 0; status == noErr && i < SAMPLES; i++) {
		uint32_t info = 0;

		CHECK(decode(object, (void *)(i + 1), (__bridge CMSampleBufferRef)samples[i], 0, &info) == noErr && info == ASYNCHRONOUS);
		if (i == 0 || i == 10) {
			CHECK(finish(object) == noErr);         /* as AVPlayer does */
		}
	}
	if (status == noErr) {
		finish(object);
		for (unsigned i = 0; i < SAMPLES; i++) {
			CHECK(answers[i] == 1);
		}
	}
	finalize(object);
	free(object);
	CVPixelBufferPoolRelease(pool);
	pool = NULL;
	return status;
}

int
main(void)
{
	NSMutableArray *samples = [NSMutableArray array];
	VTCompressionSessionRef encoder;

	VTVideoDecoderGetClassID_ = class_id;
	VTVideoDecoderGetCMBaseObject_ = CMBaseObjectGetDerivedStorage_ = same;
	VTDecoderSessionSetPixelBufferAttributes_ = set_attributes;
	VTDecoderSessionGetPixelBufferPool_ = get_pool;
	VTDecoderSessionEmitDecodedFrame_ = emit;
	CMDerivedObjectCreate_ = object_create;
	CHECK(VTCompressionSessionCreate(NULL, WIDE, HIGH, 'avc1', NULL, NULL, NULL, NULL, NULL, &encoder) == 0);
	VTSessionSetProperty(encoder, kVTCompressionPropertyKey_MaxKeyFrameInterval, (__bridge CFTypeRef)@25);
	for (int n = 0; n < SAMPLES; n++) {
		CVPixelBufferRef image;

		CHECK(CVPixelBufferCreate(NULL, WIDE, HIGH, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, NULL, &image) == 0);
		CHECK(VTCompressionSessionEncodeFrameWithOutputHandler(encoder, image, CMTimeMake(n, 30), kCMTimeInvalid, NULL, NULL,
		    ^(OSStatus status, VTEncodeInfoFlags flags, CMSampleBufferRef sample) {
			(void)flags;
			CHECK(status == 0);
			@synchronized (samples) {
				[samples addObject:(__bridge id)sample];
			}
		}) == 0);
		CVPixelBufferRelease(image);
	}
	CHECK(VTCompressionSessionCompleteFrames(encoder, kCMTimeInvalid) == 0 && samples.count == SAMPLES);

	CHECK(session("into the surfaces", DIRECT, samples) == noErr && pictures == SAMPLES && opened == 1);
	CHECK(session("copies", COPIES, samples) == noErr && pictures == SAMPLES);
	CHECK(session("surfaces that will not do", WRONG_SURFACE, samples) == noErr && pictures == SAMPLES && opened == 2);
	CHECK(session("one refused unit", REFUSES_ONE, samples) == noErr && pictures == SAMPLES - 1 && dropped == 1);
	CHECK(session("a picture held back", DELAYS, samples) == noErr && opened == 2 && pictures > SAMPLES / 2 && errors == 0);
	CHECK(session("the block dies", DIES, samples) == noErr && pictures == 5 && errors == SAMPLES - 5);
	CHECK(session("the block refuses the stream", REFUSES_OPEN, samples) == NO_DECODER);
	opens_fail = true;
	CHECK(session("another has the block", DIRECT, samples) == NO_DECODER);
	opens_fail = false;
	CHECK(session("after those, it is asked again", DIRECT, samples) == noErr && pictures == SAMPLES);
	CHECK(session("every unit refused", REFUSES_ALL, samples) == noErr && pictures == 0);
	CHECK(session("... and software from then on", DIRECT, samples) == NO_DECODER);
	puts("video_decoder_test: passed");
	return 0;
}
