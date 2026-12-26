/*
 * components/video/encode_h264.c on a Mac: the kernel is played by a real encoder, whose units are given as the block's are
 * (Annex B, a delimiter and the parameter sets before them), and what the library makes of them must decode to the pictures.
 */
#import <Foundation/Foundation.h>
#import <VideoToolbox/VideoToolbox.h>
#include <sys/ioctl.h>

#define PICTURES 40
#define WIDE    640
#define HIGH    360

static int fake_ioctl(int fd, unsigned long what, void *data);
#define ioctl           fake_ioctl
#define open(path, how) dup(0)
#include "../components/video/encode_h264.c"
#undef open

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "video_encoder_test: line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static NSMutableArray *units;                   /* Annex B, by picture */
static NSMutableData *header;
static NSMutableArray *samples;
static int asked, dies_at = -1, dropped;

static int
fake_ioctl(int fd, unsigned long what, void *data)
{
	CHECK(fd >= 0);
	if (what == HAKIOS_MFC_ENCODE_OPEN) {
		struct hakios_mfc_encode_open *o = data;

		CHECK(o->width == WIDE && o->height == HIGH && o->fps == 60 && o->bitrate == 3000000 && o->gop == 20 && o->profile == 2);
		CHECK(o->signal == (1u << 31 | 1u << 24 | 1u << 16 | 1u << 8 | 1));
		memcpy((void *)(uintptr_t)o->header, header.bytes, header.length);
		o->header_bytes = (uint32_t)header.length;
		return 0;
	}
	CHECK(what == HAKIOS_MFC_ENCODE);
	struct hakios_mfc_encode *f = data;

	if (asked == dies_at) {
		errno = EIO;
		return -1;
	}
	CHECK(*(uint8_t *)(uintptr_t)f->y == 40 + 4 * asked && f->y_stride >= WIDE && (asked == 7) == f->force_idr);
	NSData *unit = units[asked];
	CHECK(unit.length <= f->room);
	memcpy((void *)(uintptr_t)f->out, unit.bytes, unit.length);
	f->bytes = (uint32_t)unit.length;
	f->type = asked++ % 20 == 0 ? 1 : 2;
	return 0;
}

static CFTypeID class_id(void) { return 0; }
static void *same(void *object) { return object; }
static OSStatus set_attributes(void *session, CFDictionaryRef wanted) { (void)session, (void)wanted; return noErr; }

static OSStatus
make_format(void *session, uint32_t codec, int32_t width, int32_t height, CFDictionaryRef extensions, CMFormatDescriptionRef *out)
{
	(void)session;
	return CMVideoFormatDescriptionCreate(NULL, codec, width, height, extensions, out);
}

static OSStatus
emit(void *session, void *frame, OSStatus status, uint32_t flags, CMSampleBufferRef sample)
{
	(void)session, (void)frame;
	CHECK(status == noErr);
	if (sample != NULL) {
		CHECK(flags == 0);
		[samples addObject:(__bridge id)sample];
	} else {
		dropped++;
	}
	return noErr;
}

static CVPixelBufferRef
picture(int n)
{
	CVPixelBufferRef image;

	CHECK(CVPixelBufferCreate(NULL, WIDE, HIGH, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, NULL, &image) == 0);
	CVPixelBufferLockBaseAddress(image, 0);
	memset(CVPixelBufferGetBaseAddressOfPlane(image, 0), 40 + 4 * n, CVPixelBufferGetBytesPerRowOfPlane(image, 0) * HIGH);
	memset(CVPixelBufferGetBaseAddressOfPlane(image, 1), 128, CVPixelBufferGetBytesPerRowOfPlane(image, 1) * HIGH / 2);
	CVPixelBufferUnlockBaseAddress(image, 0);
	return image;
}

static struct enc *
session(void)
{
	struct enc *e = calloc(1, sizeof(*e));

	asked = dropped = 0;
	samples = [NSMutableArray array];
	e->fd = dup(0);
	e->properties = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	CHECK(set_property(e, CFSTR("ExpectedFrameRate"), (__bridge CFTypeRef)@60) == noErr);
	CHECK(set_property(e, CFSTR("AverageBitRate"), (__bridge CFTypeRef)@3000000) == noErr);
	CHECK(set_property(e, CFSTR("MaxKeyFrameInterval"), (__bridge CFTypeRef)@20) == noErr);
	CHECK(set_property(e, CFSTR("NoSuchThing"), (__bridge CFTypeRef)@1) == NOT_SUPPORTED);
	return e;
}

static OSStatus
encode(struct enc *e, int n)
{
	CVPixelBufferRef image = picture(n);
	OSStatus status = encode_frame(e, NULL, image, CMTimeMake(n, 60), CMTimeMake(1, 60),
	    n == 7 ? (__bridge CFDictionaryRef)@{ @"ForceKeyFrame": @YES } : NULL, NULL);

	CVPixelBufferRelease(image);
	return status;
}

int
main(void)
{
	static const uint8_t start_code[] = { 0, 0, 0, 1 }, delimiter[] = { 0, 0, 0, 1, 9, 0x10 };
	VTCompressionSessionRef real;
	VTDecompressionSessionRef decoder;
	__block int right = 0;
	struct enc *e;

	GetClassID = class_id;
	GetCMBaseObject = DerivedStorage = same;
	SetPixelBufferAttributes = set_attributes;
	CreateFormat = make_format;
	Emit = emit;
	units = [NSMutableArray array];
	header = [NSMutableData data];
	CHECK(VTCompressionSessionCreate(NULL, WIDE, HIGH, 'avc1', NULL, NULL, NULL, NULL, NULL, &real) == 0);
	VTSessionSetProperty(real, kVTCompressionPropertyKey_MaxKeyFrameInterval, (__bridge CFTypeRef)@20);
	VTSessionSetProperty(real, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse);
	for (int n = 0; n < PICTURES; n++) {
		CVPixelBufferRef image = picture(n);

		CHECK(VTCompressionSessionEncodeFrameWithOutputHandler(real, image, CMTimeMake(n, 60), kCMTimeInvalid, NULL, NULL,
		    ^(OSStatus status, VTEncodeInfoFlags flags, CMSampleBufferRef sample) {
			CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample);
			size_t bytes = CMBlockBufferGetDataLength(block);
			uint8_t *in = malloc(bytes), *out = malloc(video_room(bytes, 4));
			bool sync;

			(void)flags;
			CHECK(status == 0 && CMBlockBufferCopyDataBytes(block, 0, bytes, in) == 0);
			if (header.length == 0) {
				for (size_t i = 0; i < 2; i++) {
					const uint8_t *set;
					size_t set_bytes;

					CHECK(CMVideoFormatDescriptionGetH264ParameterSetAtIndex(CMSampleBufferGetFormatDescription(sample), i, &set, &set_bytes,
					    NULL, NULL) == 0);
					[header appendBytes:start_code length:4];
					[header appendBytes:set length:set_bytes];
				}
			}
			NSMutableData *unit = [NSMutableData dataWithBytes:delimiter length:6];
			[unit appendData:header];
			[unit appendBytes:out length:video_annexb(false, 4, in, bytes, out, &sync)];
			[units addObject:unit];
			free(in);
			free(out);
		}) == 0);
		CHECK(VTCompressionSessionCompleteFrames(real, kCMTimeInvalid) == 0);
		CVPixelBufferRelease(image);
	}
	CHECK(units.count == PICTURES);

	e = session();
	CHECK(start_session(e, NULL, (CMVideoDimensions){ 3840, 2160 }) == COULD_NOT_FIND);
	CHECK(start_session(e, NULL, (CMVideoDimensions){ 1080, 1920 }) == noErr);
	CHECK(start_session(e, NULL, (CMVideoDimensions){ WIDE, HIGH }) == noErr);
	for (int n = 0; n < PICTURES; n++) {
		CHECK(encode(e, n) == noErr);
	}
	CHECK(samples.count == PICTURES && dropped == 0);
	CHECK(VTDecompressionSessionCreate(NULL, e->format, NULL, (__bridge CFDictionaryRef)@{
		(id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange) }, NULL, &decoder) == 0);
	for (int n = 0; n < PICTURES; n++) {
		CMSampleBufferRef sample = (__bridge CMSampleBufferRef)samples[n];
		CFArrayRef list = CMSampleBufferGetSampleAttachmentsArray(sample, false);
		bool later = list != NULL && CFDictionaryGetValue(CFArrayGetValueAtIndex(list, 0), kCMSampleAttachmentKey_NotSync) == kCFBooleanTrue;

		CHECK(later == (n % 20 != 0) && CMTimeCompare(CMSampleBufferGetPresentationTimeStamp(sample), CMTimeMake(n, 60)) == 0);
		CHECK(VTDecompressionSessionDecodeFrameWithOutputHandler(decoder, sample, 0, NULL,
		    ^(OSStatus status, VTDecodeInfoFlags flags, CVImageBufferRef image, CMTime at, CMTime duration) {
			(void)flags, (void)at, (void)duration;
			CHECK(status == 0 && image != NULL);
			CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
			right += abs(((uint8_t *)CVPixelBufferGetBaseAddressOfPlane(image, 0))[WIDE / 2] - (40 + 4 * n)) <= 2;
			CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
		}) == 0);
	}
	VTDecompressionSessionWaitForAsynchronousFrames(decoder);
	CHECK(right == PICTURES);
	finalize(e);

	/* the block fails for good: each later picture is refused, and nothing is asked of it again */
	e = session();
	dies_at = 5;
	CHECK(start_session(e, NULL, (CMVideoDimensions){ WIDE, HIGH }) == noErr);
	for (int n = 0; n < 10; n++) {
		CHECK(encode(e, n) == (n < 5 ? noErr : MALFUNCTION));
	}
	CHECK(asked == 5 && samples.count == 5);
	finalize(e);

	/* cut short, empty, larger than the room */
	uint8_t out[16];
	CHECK(video_lengths(start_code, 4, out, sizeof(out), true) == 0 && video_lengths(start_code, 0, out, sizeof(out), true) == 0);
	CHECK(video_lengths((const uint8_t[]){ 0, 0, 1, 0x65, 1, 2, 3 }, 7, out, 7, true) == 0);
	CHECK(video_lengths((const uint8_t[]){ 0, 0, 1, 0x65, 1, 2, 3 }, 7, out, 8, true) == 8 && out[3] == 4 && out[4] == 0x65);
	puts("video_encoder_test: passed");
	return 0;
}
