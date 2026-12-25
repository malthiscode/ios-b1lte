/*
 * SPDX-License-Identifier: MIT-0
 *
 * libhakios-video.dylib: the Galaxy S10's hardware video decoder (/dev/hakios-mfc: drivers/board/s10_mfc.c, boot-arg
 * s10_mfc=2, or 3 for HEVC too) as one more decoder of VideoToolbox, in videocodecd, where iOS 27 decodes for every
 * program. Registered as hardware accelerated, which puts it before the software decoders; those stay behind it.
 *
 * From Scion-Project/hackios-xnu-kernel: tools/ios27/video/mfc27.c (iOS 27, MIT-0) and userland/src/mfc_decoder.c (HEVC,
 * the copying way, MIT). How long a shown picture must be held was found by danstronics/ios27-s9plus-exynos. The layout
 * of the private class is as those have it, checked in 24B119's H264SW.videocodec (base class version 1, decoder class
 * version 3, the same places filled).
 *
 * Software decodes instead when the device is not there, is another session's, has failed or refuses the stream, all of
 * which is found before the first picture: VideoToolbox is told that there is no such decoder and asks the next. A
 * failure after it ends the session; the program's next one goes to software if the block has failed for good, or if
 * it gave no picture at all (`given_up`).
 */
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>
#include <IOSurface/IOSurfaceRef.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "../../include/board/mfc.h"
#include "video_units.h"

#define DEVICE                  "/dev/hakios-mfc"
#define NO_DECODER              (-12906)        /* kVTCouldNotFindVideoDecoderErr */
#define BAD_DATA                (-12909)        /* kVTVideoDecoderBadDataErr */
#define MALFUNCTION             (-12911)        /* kVTVideoDecoderMalfunctionErr */
#define ASYNCHRONOUS            1u              /* kVTDecodeInfo_Asynchronous */
#define DROPPED                 2u              /* kVTDecodeInfo_FrameDropped */
#define WAITING_MAX             64
#define SLOTS                   32
#define REFUSED_MAX             8               /* units refused in a row, without one picture: the stream is not for the block */
/*
 * Pictures kept after they were given out. The pool does not see that the program still has one to show and would give its
 * surface out again: on the S9+, with 6 kept, YouTube showed a later picture early, one in three.
 */
#define KEPT                    20
#define KEPT_LARGE              10              /* above 1080p */

#define say(...)                dprintf(2, "hakios: video: " __VA_ARGS__)

static CFTypeID (*VTVideoDecoderGetClassID_)(void);
static void *(*VTVideoDecoderGetCMBaseObject_)(void *);
static OSStatus (*VTDecoderSessionSetPixelBufferAttributes_)(void *, CFDictionaryRef);
static CVPixelBufferPoolRef (*VTDecoderSessionGetPixelBufferPool_)(void *);
static OSStatus (*VTDecoderSessionEmitDecodedFrame_)(void *, void *, OSStatus, uint32_t, CVImageBufferRef);
static OSStatus (*VTRegisterVideoDecoderWithInfo_)(uint32_t, CFDictionaryRef, OSStatus (*)(uint32_t, CFAllocatorRef, void **));
static OSStatus (*CMDerivedObjectCreate_)(CFAllocatorRef, const void *, CFTypeID, void **);
static void *(*CMBaseObjectGetDerivedStorage_)(void *);

struct decoder {
	int fd;                                 /* -1 until the session starts */
	bool hevc;
	void *session;
	int length_size;
	uint8_t *sets;                          /* the parameter sets, Annex B */
	size_t sets_bytes;
	uint32_t width, height;
	bool direct;                            /* decoded into the pool's surfaces; otherwise the kernel copies */
	uint32_t rows;                          /* direct: the rows of luma such a surface has */
	bool drained, failed;
	CVPixelBufferRef slot[SLOTS];           /* direct: what the block still reads */
	CVPixelBufferRef kept[KEPT];
	unsigned kept_at;
	CVPixelBufferRef spare;                 /* of the pool, nothing in it yet */
	CFTypeRef matrix, primaries, transfer;
	uint32_t next_tag;
	void *waiting[WAITING_MAX];             /* VideoToolbox's name for each picture not given back yet, by tag */
	bool is_waiting[WAITING_MAX];
	uint32_t units, shown, dropped, refused;
};

static bool given_up[2];                        /* H.264, HEVC: the block took a stream and gave no picture of it */

static struct decoder *
storage(void *object)
{
	return CMBaseObjectGetDerivedStorage_(VTVideoDecoderGetCMBaseObject_(object));
}

static void
let_go(CVPixelBufferRef *image)
{
	CVPixelBufferRelease(*image);           /* (NULL is allowed) */
	*image = NULL;
}

static void
slots_let_go(struct decoder *d, uint32_t but)
{
	for (unsigned i = 0; i < SLOTS; i++) {
		if (!(but & 1u << i)) {
			let_go(&d->slot[i]);
		}
	}
}

/* the kernel's instance, new, for the parameter sets */
static bool
block_open(struct decoder *d)
{
	struct hakios_mfc_open o = { .codec = d->hevc ? HAKIOS_MFC_HEVC : HAKIOS_MFC_H264, .header = (uintptr_t)d->sets,
		.header_bytes = (uint32_t)d->sets_bytes, .flags = d->direct ? HAKIOS_MFC_ZERO_COPY : 0 };

	slots_let_go(d, 0);
	if (ioctl(d->fd, HAKIOS_MFC_OPEN, &o) != 0) {
		say("the block refuses a %ux%u stream (errno %d)\n", d->width, d->height, errno);
		return false;
	}
	if (o.width != d->width || o.height != d->height) {
		say("the block sees %ux%u in a stream of %ux%u\n", o.width, o.height, d->width, d->height);
		return false;
	}
	d->direct = (o.flags & HAKIOS_MFC_ZERO_COPY) != 0 && o.rows >= d->height;
	d->rows = o.rows;
	d->drained = false;
	return true;
}

static void
put(CFMutableDictionaryRef to, CFStringRef key, uint32_t value)
{
	CFNumberRef n = CFNumberCreate(NULL, kCFNumberSInt32Type, &value);

	CFDictionarySetValue(to, key, n);
	CFRelease(n);
}

static CFMutableDictionaryRef
dictionary(void)
{
	return CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
}

static CFTypeRef
extension(CMVideoFormatDescriptionRef format, CFStringRef key)
{
	CFTypeRef value = CMFormatDescriptionGetExtension(format, key);

	return value != NULL ? CFRetain(value) : NULL;
}

static OSStatus
start(void *object, void *session, CMVideoFormatDescriptionRef format)
{
	struct decoder *d = storage(object);
	OSStatus (*get)(CMFormatDescriptionRef, size_t, const uint8_t **, size_t *, size_t *, int *) =
	    d->hevc ? CMVideoFormatDescriptionGetHEVCParameterSetAtIndex : CMVideoFormatDescriptionGetH264ParameterSetAtIndex;
	CMVideoDimensions size = CMVideoFormatDescriptionGetDimensions(format);
	const char *codec = d->hevc ? "HEVC" : "H.264", *why;
	const uint8_t *set;
	size_t count = 0, bytes;

	d->session = session;
	d->width = (uint32_t)size.width;
	d->height = (uint32_t)size.height;
	if (get(format, 0, NULL, NULL, &count, &d->length_size) != noErr || count == 0 || d->length_size < 1 || d->length_size > 4) {
		return NO_DECODER;
	}
	for (size_t i = 0; i < count; i++) {
		if (get(format, i, &set, &bytes, NULL, NULL) != noErr || (d->sets = reallocf(d->sets, d->sets_bytes + 4 + bytes)) == NULL) {
			return NO_DECODER;
		}
		memcpy(d->sets + d->sets_bytes, (const uint8_t[4]){ 0, 0, 0, 1 }, 4);
		memcpy(d->sets + d->sets_bytes + 4, set, bytes);
		d->sets_bytes += 4 + bytes;
	}
	if ((why = video_left_to_software(d->hevc, d->sets, d->sets_bytes, d->width, d->height)) != NULL) {
		say("a %s stream of %ux%u is software's: %s\n", codec, d->width, d->height, why);
		return NO_DECODER;
	}
	if ((d->fd = open(DEVICE, O_RDWR)) < 0) {
		say("a %s stream of %ux%u is software's: %s\n", codec, d->width, d->height,
		    errno == EBUSY ? "another has the block" : strerror(errno));
		return NO_DECODER;
	}
	d->direct = true;
	if (!block_open(d)) {
		close(d->fd);                   /* (now: VideoToolbox may keep this object, and the next session wants the block) */
		d->fd = -1;
		return NO_DECODER;
	}
	d->matrix = extension(format, kCMFormatDescriptionExtension_YCbCrMatrix);
	d->primaries = extension(format, kCMFormatDescriptionExtension_ColorPrimaries);
	d->transfer = extension(format, kCMFormatDescriptionExtension_TransferFunction);

	CFMutableDictionaryRef wanted = dictionary(), surface = dictionary();

	put(wanted, kCVPixelBufferPixelFormatTypeKey, CMFormatDescriptionGetExtension(format, kCMFormatDescriptionExtension_FullRangeVideo) ==
	    kCFBooleanTrue ? kCVPixelFormatType_420YpCbCr8BiPlanarFullRange : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange);
	put(wanted, kCVPixelBufferWidthKey, d->width);
	put(wanted, kCVPixelBufferHeightKey, d->height);
	CFDictionarySetValue(wanted, kCVPixelBufferIOSurfacePropertiesKey, surface);
	put(wanted, kCVPixelBufferBytesPerRowAlignmentKey, 64);
	if (d->direct) {
		put(wanted, kCVPixelBufferPlaneAlignmentKey, 256);
		put(wanted, kCVPixelBufferExtendedPixelsBottomKey, d->rows - d->height);        /* what the block writes past the picture */
	}
	OSStatus status = VTDecoderSessionSetPixelBufferAttributes_(session, wanted);

	CFRelease(surface);
	CFRelease(wanted);
	say("a %s session of %ux%u on the block (%d)\n", codec, d->width, d->height, (int)status);
	if (status != noErr) {
		close(d->fd);
		d->fd = -1;
		return NO_DECODER;
	}
	return noErr;
}

/* a picture back to VideoToolbox, or none: dropped. Each is given back once */
static void
give_back(struct decoder *d, uint32_t tag, OSStatus status, CVPixelBufferRef image)
{
	uint32_t i = tag % WAITING_MAX, most = d->width * d->height > 1920 * 1088 ? KEPT_LARGE : KEPT;

	if (!d->is_waiting[i]) {
		return;
	}
	d->is_waiting[i] = false;
	if (image == NULL) {
		d->dropped++;
		VTDecoderSessionEmitDecodedFrame_(d->session, d->waiting[i], status, status == noErr ? DROPPED : 0, NULL);
		return;
	}
	if (d->matrix != NULL) {
		CVBufferSetAttachment(image, kCVImageBufferYCbCrMatrixKey, d->matrix, kCVAttachmentMode_ShouldPropagate);
	}
	if (d->primaries != NULL) {
		CVBufferSetAttachment(image, kCVImageBufferColorPrimariesKey, d->primaries, kCVAttachmentMode_ShouldPropagate);
	}
	if (d->transfer != NULL) {
		CVBufferSetAttachment(image, kCVImageBufferTransferFunctionKey, d->transfer, kCVAttachmentMode_ShouldPropagate);
	}
	d->shown++;
	VTDecoderSessionEmitDecodedFrame_(d->session, d->waiting[i], noErr, 0, image);
	let_go(&d->kept[d->kept_at]);
	d->kept[d->kept_at] = CVPixelBufferRetain(image);
	d->kept_at = (d->kept_at + 1) % most;
}

/* one unit to the block, or none: a step of the drain. noErr, BAD_DATA (this unit only) or MALFUNCTION (the session is over) */
static OSStatus
decode_unit(struct decoder *d, const uint8_t *stream, size_t bytes, uint32_t tag, bool *finished)
{
	struct hakios_mfc_decode r = { .stream = (uintptr_t)stream, .bytes = (uint32_t)bytes, .tag = tag };
	CVPixelBufferPoolRef pool;
	CVPixelBufferRef image = d->spare;
	bool direct = d->direct;
	int error = 0;

	d->spare = NULL;
	if (image == NULL && ((pool = VTDecoderSessionGetPixelBufferPool_(d->session)) == NULL ||
	    CVPixelBufferPoolCreatePixelBuffer(NULL, pool, &image) != kCVReturnSuccess)) {
		say("the pool gives no picture\n");
		return MALFUNCTION;
	}
	if (direct) {
		IOSurfaceRef surface = CVPixelBufferGetIOSurface(image);

		r.surface = surface != NULL ? IOSurfaceGetID(surface) : 0;
	} else {
		if (CVPixelBufferGetPlaneCount(image) != 2 || CVPixelBufferLockBaseAddress(image, 0) != kCVReturnSuccess) {
			CVPixelBufferRelease(image);
			return MALFUNCTION;
		}
		r.y = (uintptr_t)CVPixelBufferGetBaseAddressOfPlane(image, 0);
		r.uv = (uintptr_t)CVPixelBufferGetBaseAddressOfPlane(image, 1);
		r.y_stride = (uint32_t)CVPixelBufferGetBytesPerRowOfPlane(image, 0);
		r.uv_stride = (uint32_t)CVPixelBufferGetBytesPerRowOfPlane(image, 1);
		r.room_width = (uint32_t)CVPixelBufferGetWidth(image);
		r.room_height = (uint32_t)CVPixelBufferGetHeight(image);
	}
	if (ioctl(d->fd, HAKIOS_MFC_DECODE, &r) != 0) {
		error = errno;
	}
	if (!direct) {
		CVPixelBufferUnlockBaseAddress(image, 0);
	}
	if (error == ENXIO && direct && d->shown == 0) {
		say("the pool's surfaces are not of the block's shape: the kernel copies\n");
		d->direct = false;
		d->spare = image;
		return block_open(d) ? decode_unit(d, stream, bytes, tag, finished) : MALFUNCTION;
	}
	if (error != 0) {
		d->spare = image;
		if ((error == EBADMSG || error == EFBIG) && (d->shown != 0 || ++d->refused < REFUSED_MAX)) {
			return BAD_DATA;
		}
		say("a unit fails (errno %d): the session is over\n", error);
		return MALFUNCTION;
	}
	if (finished != NULL) {
		*finished = r.finished != 0;
	}
	if (!direct) {
		if (r.shown) {
			give_back(d, r.shown_tag, noErr, image);
			CVPixelBufferRelease(image);
		} else {
			d->spare = image;
		}
		return noErr;
	}
	if (r.slot >= 0 && r.slot < SLOTS) {
		let_go(&d->slot[r.slot]);
		d->slot[r.slot] = image;
	} else {
		d->spare = image;
	}
	if (r.shown && r.shown_slot >= 0 && r.shown_slot < SLOTS) {
		give_back(d, r.shown_tag, noErr, d->slot[r.shown_slot]);
	}
	slots_let_go(d, r.used);
	return noErr;
}

static OSStatus
decode(void *object, void *frame, CMSampleBufferRef sample, uint32_t flags, uint32_t *info)
{
	struct decoder *d = storage(object);
	CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample);
	size_t total = block != NULL ? CMBlockBufferGetDataLength(block) : 0, bytes = 0;
	uint8_t *source = malloc(total + 1), *stream = malloc(video_room(total, d->length_size) + 1);
	uint32_t tag = d->next_tag++;
	OSStatus status = noErr;
	bool sync = false;

	(void)flags;
	if (info != NULL) {
		*info = ASYNCHRONOUS;
	}
	if (d->is_waiting[tag % WAITING_MAX]) {
		give_back(d, tag, noErr, NULL);         /* the block never showed it, 64 pictures on */
	}
	d->waiting[tag % WAITING_MAX] = frame;
	d->is_waiting[tag % WAITING_MAX] = true;
	d->units++;
	if (source != NULL && stream != NULL && total != 0 && CMBlockBufferCopyDataBytes(block, 0, total, source) == kCMBlockBufferNoErr) {
		bytes = video_annexb(d->hevc, d->length_size, source, total, stream, &sync);
	}
	if (d->failed) {
		status = MALFUNCTION;
	} else if (bytes == 0) {
		status = BAD_DATA;
	} else if (d->drained && !sync) {
		give_back(d, tag, noErr, NULL);         /* what it refers to went with the drained instance */
	} else if (d->drained && !block_open(d)) {
		status = MALFUNCTION;
	} else {
		status = decode_unit(d, stream, bytes, tag, NULL);
	}
	if (status == MALFUNCTION && !d->failed) {
		d->failed = true;
		given_up[d->hevc] |= d->shown == 0;
	}
	if (status != noErr) {
		/* (a unit that was refused is a dropped picture; the ones after it are the firmware's to conceal) */
		give_back(d, tag, status == BAD_DATA ? noErr : status, NULL);
	}
	free(source);
	free(stream);
	return noErr;
}

/*
 * As a rule nothing waits: each picture comes from the call that decoded it. AVPlayer asks this after a film's first
 * picture, and a drain ends the firmware's instance: every picture until the next sync one would be lost.
 */
static OSStatus
finish(void *object)
{
	struct decoder *d = storage(object);
	bool any = false, finished = false;

	for (unsigned i = 0; i < WAITING_MAX; i++) {
		any |= d->is_waiting[i];
	}
	if (!any) {
		return noErr;
	}
	for (unsigned i = 0; !d->drained && !d->failed && !finished && i < WAITING_MAX; i++) {
		if (decode_unit(d, NULL, 0, 0, &finished) != noErr) {
			break;
		}
	}
	d->drained = true;
	slots_let_go(d, 0);
	for (uint32_t i = 0; i < WAITING_MAX; i++) {
		give_back(d, i, noErr, NULL);
	}
	return noErr;
}

static Boolean
can_accept(void *object, CMFormatDescriptionRef format)
{
	(void)object, (void)format;
	return false;                           /* another format is another session */
}

static OSStatus
copy_supported(void *object, CFDictionaryRef *out)
{
	(void)object;
	*out = dictionary();
	return noErr;
}

static void
finalize(void *base)
{
	struct decoder *d = CMBaseObjectGetDerivedStorage_(base);

	if (d->fd >= 0) {
		say("the session ends: %u units, %u pictures, %u dropped%s\n", d->units, d->shown, d->dropped, d->failed ? ", failed" : "");
		close(d->fd);                   /* first: the kernel lets go of the surfaces */
	}
	slots_let_go(d, 0);
	for (unsigned i = 0; i < KEPT; i++) {
		let_go(&d->kept[i]);
	}
	let_go(&d->spare);
	free(d->sets);
	for (unsigned i = 0; i < 3; i++) {
		CFTypeRef value = (CFTypeRef[]){ d->matrix, d->primaries, d->transfer }[i];

		if (value != NULL) {
			CFRelease(value);
		}
	}
}

static const struct {
	uint64_t version;
	size_t storage;
	void *equal, *invalidate;
	void (*finalize)(void *);
	void *copy_description, *copy_property, *set_property, *barrier, *protocol;
} base_class = { .version = 1, .storage = sizeof(struct decoder), .finalize = finalize };

static const struct {
	uint64_t version;
	OSStatus (*start)(void *, void *, CMVideoFormatDescriptionRef);
	OSStatus (*decode)(void *, void *, CMSampleBufferRef, uint32_t, uint32_t *);
	OSStatus (*copy_supported)(void *, CFDictionaryRef *);
	void *set_properties, *copy_serializable;
	Boolean (*can_accept)(void *, CMFormatDescriptionRef);
	OSStatus (*finish)(void *);
	void *later[4];
} decoder_class = { .version = 3, .start = start, .decode = decode, .copy_supported = copy_supported, .can_accept = can_accept, .finish = finish };

static const struct { void *zero; const void *base, *derived; } class = { NULL, &base_class, &decoder_class };

static OSStatus
create(uint32_t codec, CFAllocatorRef allocator, void **out)
{
	bool hevc = codec == 'hvc1';
	void *object = NULL;
	OSStatus status;

	if (given_up[hevc]) {
		return NO_DECODER;
	}
	if ((status = CMDerivedObjectCreate_(allocator, &class, VTVideoDecoderGetClassID_(), &object)) != noErr) {
		return status;
	}
	struct decoder *d = CMBaseObjectGetDerivedStorage_(object);

	memset(d, 0, sizeof(*d));
	d->fd = -1;
	d->hevc = hevc;
	*out = object;
	return noErr;
}

__attribute__((constructor))
static void
video_register(void)
{
	static const struct { uint32_t codec; CFStringRef id, name; } codecs[] = {
		{ 'avc1', CFSTR("com.hakios.videodecoder.avc.mfc"), CFSTR("H.264 (Exynos MFC)") },
		{ 'hvc1', CFSTR("com.hakios.videodecoder.hevc.mfc"), CFSTR("HEVC (Exynos MFC)") },
	};
	void *vt, *cm;

	if (access(DEVICE, F_OK) != 0) {
		return;                         /* s10_mfc= is not 2 or 3: video as it was */
	}
	vt = dlopen("/System/Library/Frameworks/VideoToolbox.framework/VideoToolbox", RTLD_NOW);
	cm = dlopen("/System/Library/Frameworks/CoreMedia.framework/CoreMedia", RTLD_NOW);
#define LOOK(from, name) (name##_ = (__typeof__(name##_))dlsym(from, #name))
	if (vt == NULL || cm == NULL || !LOOK(vt, VTVideoDecoderGetClassID) || !LOOK(vt, VTVideoDecoderGetCMBaseObject) ||
	    !LOOK(vt, VTDecoderSessionSetPixelBufferAttributes) || !LOOK(vt, VTDecoderSessionGetPixelBufferPool) ||
	    !LOOK(vt, VTDecoderSessionEmitDecodedFrame) || !LOOK(vt, VTRegisterVideoDecoderWithInfo) || !LOOK(cm, CMDerivedObjectCreate) ||
	    !LOOK(cm, CMBaseObjectGetDerivedStorage)) {
		say("VideoToolbox is not as expected: nothing registered, video in software\n");
		return;
	}
#undef LOOK
	for (unsigned i = 0; i < 2; i++) {
		const void *keys[] = { CFSTR("DecoderID"), CFSTR("DecoderName"), CFSTR("VTIsHardwareAccelerated") };
		const void *values[] = { codecs[i].id, codecs[i].name, kCFBooleanTrue };
		CFDictionaryRef about = CFDictionaryCreate(NULL, keys, values, 3, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

		say("%s registered (%d)\n", i ? "HEVC" : "H.264", (int)VTRegisterVideoDecoderWithInfo_(codecs[i].codec, about, create));
		CFRelease(about);
	}
}
