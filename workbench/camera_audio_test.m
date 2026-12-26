/*
 * A capture session's microphone that does not start must not end the session (components/camera/src/inject_capture.c,
 * itself included here with a BWAudioSourceNode of the test's). On a Mac only: it needs the Objective-C runtime.
 */
#include "../components/camera/src/inject_capture.c"
#import <Foundation/Foundation.h>

OSStatus hakios_camera_device_create(CFAllocatorRef allocator, CFDictionaryRef options, void **out) { return 0; }
void FigCapturePreloadShaders(void) {}
void hakios_camera_rotate_init(void) {}
void hakios_camera_preview_frame(double aspect, double x, double y) {}
bool hakios_register_h264_encoder(void) { return false; }

static long failure;            /* what the node's start gives: 0 it starts, -1 it fails without an error */

@interface BWAudioSourceNode : NSObject {
	bool _silenceFramesFillingDisabled;
}
- (BOOL)start:(NSError **)error;
- (bool)unfilled;
@end
@implementation BWAudioSourceNode
- (BOOL)start:(NSError **)error
{
	if (failure > 0 && error != NULL) {
		*error = [NSError errorWithDomain:NSOSStatusErrorDomain code:failure userInfo:nil];
	}
	return failure == 0;
}
- (bool)unfilled { return _silenceFramesFillingDisabled; }
@end

int
main(void)
{
	static const long codes[] = { 0, 'nope', '!pri', '!pri', 560557684, -1 };
	int failed = 0;
	IMP was = NULL;

	@autoreleasepool {
		if (!replace("BWAudioSourceNode", "start:", method_getTypeEncoding(class_getInstanceMethod([BWAudioSourceNode class],
		    @selector(start:)))[0] == 'B' ? "B@:^@" : "c@:^@", (IMP)audio_source_start, &was)) {
			return 1;
		}
		original_audio_start = (start_fn)was;
		for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
			for (int given = 0; given < 2; given++) {
				BWAudioSourceNode *node = [BWAudioSourceNode new];
				NSError *error = nil;

				failure = codes[i];
				if (![node start:given ? &error : NULL] || error != nil || ![node unfilled]) {
					printf("FAIL: error %ld, error %s\n", codes[i], given ? "asked for" : "not asked for");
					failed++;
				}
			}
		}
	}
	printf("camera_audio_test: %zu starts, %d failed\n", 2 * sizeof(codes) / sizeof(codes[0]), failed);
	return failed != 0;
}
