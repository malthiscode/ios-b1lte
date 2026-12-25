/*
 * The clips kern.hakios.mfc=3 and 4 decode on the Galaxy S10 (drivers/board/s10_mfc.c), made on a Mac by VideoToolbox:
 * DIR/test.264 and DIR/test.265 (Annex B) and the CRC-32 of each picture in the order shown, from the Mac's own decoder.
 * They are also the host's test of what the driver and libhakios-video make of a real stream: units, sets, samples.
 *
 *   s10_mfc_clips DIR [WIDTH HEIGHT PICTURES]
 */
#import <CoreMedia/CoreMedia.h>
#import <Foundation/Foundation.h>
#import <VideoToolbox/VideoToolbox.h>
#include <zlib.h>
#include "../components/video/video_units.h"
#include "../drivers/board/s10_mfc_calc.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "s10_mfc_clips: line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static void
draw(CVPixelBufferRef image, int n)
{
	CVPixelBufferLockBaseAddress(image, 0);
	for (int plane = 0; plane < 2; plane++) {
		uint8_t *at = CVPixelBufferGetBaseAddressOfPlane(image, plane);
		size_t stride = CVPixelBufferGetBytesPerRowOfPlane(image, plane), wide = CVPixelBufferGetWidth(image);

		for (size_t y = 0; y < CVPixelBufferGetHeightOfPlane(image, plane); y++) {
			for (size_t x = 0; x < wide; x++) {
				/* two gradients that slide against each other, and a square that crosses them */
				bool square = plane == 0 && x / 64 == (size_t)n % 12 && y / 64 == (size_t)n / 4 % 4;

				at[y * stride + x] = square ? 235 : 16 + (uint8_t)((x + 3 * n) / 4 + (y + 5 * n) / 3 * (plane + 1)) % 200;
			}
		}
	}
	CVPixelBufferUnlockBaseAddress(image, 0);
}

static void
clip(NSString *path, bool hevc, int width, int height, int pictures)
{
	NSMutableArray *samples = [NSMutableArray array];
	NSMutableDictionary *sums = [NSMutableDictionary dictionary];
	NSMutableData *stream = [NSMutableData data], *sets = [NSMutableData data];
	NSMutableString *list = [NSMutableString string];
	NSDictionary *nv12 = @{ (id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange) };
	VTCompressionSessionRef encoder;
	VTDecompressionSessionRef decoder;
	const uint8_t start[4] = { 0, 0, 0, 1 };

	CHECK(VTCompressionSessionCreate(NULL, width, height, hevc ? 'hvc1' : 'avc1', NULL, NULL, NULL, NULL, NULL, &encoder) == 0);
	VTSessionSetProperty(encoder, kVTCompressionPropertyKey_ProfileLevel, hevc ? kVTProfileLevel_HEVC_Main_AutoLevel : kVTProfileLevel_H264_High_AutoLevel);
	VTSessionSetProperty(encoder, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanTrue);
	VTSessionSetProperty(encoder, kVTCompressionPropertyKey_MaxKeyFrameInterval, (__bridge CFTypeRef)@30);
	for (int n = 0; n < pictures; n++) {
		CVPixelBufferRef image;

		CHECK(CVPixelBufferCreate(NULL, width, height, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, NULL, &image) == 0);
		draw(image, n);
		CHECK(VTCompressionSessionEncodeFrameWithOutputHandler(encoder, image, CMTimeMake(n, 30), kCMTimeInvalid, NULL, NULL,
		    ^(OSStatus status, VTEncodeInfoFlags flags, CMSampleBufferRef sample) {
			CHECK(status == 0 && sample != NULL && !(flags & kVTEncodeInfo_FrameDropped));
			@synchronized (samples) {
				[samples addObject:(__bridge id)sample];
			}
		}) == 0);
		CVPixelBufferRelease(image);
	}
	CHECK(VTCompressionSessionCompleteFrames(encoder, kCMTimeInvalid) == 0 && samples.count == (NSUInteger)pictures);

	CMFormatDescriptionRef format = CMSampleBufferGetFormatDescription((__bridge CMSampleBufferRef)samples[0]);
	size_t count = 0, bytes;
	const uint8_t *set;
	int length_size;

	for (size_t i = 0; i == 0 || i < count; i++) {
		CHECK((hevc ? CMVideoFormatDescriptionGetHEVCParameterSetAtIndex : CMVideoFormatDescriptionGetH264ParameterSetAtIndex)(format, i, &set,
		    &bytes, &count, &length_size) == 0);
		[sets appendBytes:start length:4];
		[sets appendBytes:set length:bytes];
	}
	/* the real sets are the block's; not for another size */
	const char *why = video_left_to_software(hevc, sets.bytes, sets.length, width, height);

	if (why != NULL) {
		fprintf(stderr, "s10_mfc_clips: %s\n", why);
	}
	CHECK(why == NULL && video_left_to_software(hevc, sets.bytes, sets.length, width + 2, height) != NULL);
	CHECK(video_left_to_software(!hevc, sets.bytes, sets.length, width, height) != NULL);

	[stream appendData:sets];
	CHECK(VTDecompressionSessionCreate(NULL, format, NULL, (__bridge CFDictionaryRef)nv12, NULL, &decoder) == 0);
	size_t ends[pictures];
	int unit = 0;

	for (id one in samples) {
		CMSampleBufferRef sample = (__bridge CMSampleBufferRef)one;
		CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample);
		size_t total = CMBlockBufferGetDataLength(block), made;
		NSMutableData *source = [NSMutableData dataWithLength:total], *out = [NSMutableData dataWithLength:video_room(total, length_size)];
		CFArrayRef notes = CMSampleBufferGetSampleAttachmentsArray(sample, false);
		bool not_sync = notes != NULL && CFDictionaryGetValue(CFArrayGetValueAtIndex(notes, 0), kCMSampleAttachmentKey_NotSync) == kCFBooleanTrue;
		bool sync;

		CHECK(CMBlockBufferCopyDataBytes(block, 0, total, source.mutableBytes) == 0);
		made = video_annexb(hevc, length_size, source.bytes, total, out.mutableBytes, &sync);
		CHECK(made != 0 && sync == !not_sync);
		CHECK(video_annexb(hevc, length_size, source.bytes, total - 1, out.mutableBytes, &sync) == 0);          /* cut short */
		(void)video_annexb(hevc, length_size, source.bytes, total, out.mutableBytes, &sync);
		[stream appendBytes:out.bytes length:made];
		ends[unit++] = stream.length;
		CHECK(VTDecompressionSessionDecodeFrameWithOutputHandler(decoder, sample, 0, NULL,
		    ^(OSStatus status, VTDecodeInfoFlags flags, CVImageBufferRef image, CMTime when, CMTime length) {
			uLong crc = 0;

			(void)flags, (void)length;
			CHECK(status == 0 && image != NULL);
			CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
			for (int plane = 0; plane < 2; plane++) {
				const uint8_t *at = CVPixelBufferGetBaseAddressOfPlane(image, plane);

				for (int y = 0; y < height / (plane + 1); y++) {
					crc = crc32(crc, at + y * CVPixelBufferGetBytesPerRowOfPlane(image, plane), width);
				}
			}
			CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
			@synchronized (sums) {
				sums[@(CMTimeConvertScale(when, 30, kCMTimeRoundingMethod_Default).value)] = @(crc);
			}
		}) == 0);
	}
	VTDecompressionSessionWaitForAsynchronousFrames(decoder);
	CHECK(sums.count == (NSUInteger)pictures);
	for (NSNumber *when in [sums.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
		[list appendFormat:@"%08lx\n", [sums[when] unsignedLongValue]];
	}
	/* the driver cuts the file where the samples ended */
	for (size_t at = 0, i = 0; at < stream.length; i++) {
		at = mfc_unit_end(hevc, stream.bytes, stream.length, at);
		CHECK(i < (size_t)pictures && at == ends[i]);
	}
	CHECK([stream writeToFile:path atomically:YES]);
	CHECK([list writeToFile:[path stringByAppendingString:@".crc"] atomically:YES encoding:NSASCIIStringEncoding error:NULL]);
	printf("s10_mfc_clips: %s: %dx%d, %d pictures, %zu bytes\n", path.UTF8String, width, height, pictures, (size_t)stream.length);
}

int
main(int argc, char **argv)
{
	@autoreleasepool {
		int width = argc == 5 ? atoi(argv[2]) : 1920, height = argc == 5 ? atoi(argv[3]) : 1080, pictures = argc == 5 ? atoi(argv[4]) : 60;

		if ((argc != 2 && argc != 5) || width < 64 || height < 64 || pictures < 1 || pictures > 1000) {
			fprintf(stderr, "usage: s10_mfc_clips DIR [WIDTH HEIGHT PICTURES]\n");
			return 2;
		}
		clip([@(argv[1]) stringByAppendingPathComponent:@"test.264"], false, width, height, pictures);
		clip([@(argv[1]) stringByAppendingPathComponent:@"test.265"], true, width, height, pictures);
	}
	return 0;
}
