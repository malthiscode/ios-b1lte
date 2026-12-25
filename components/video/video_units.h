/*
 * What inject_video.c makes of a stream before the kernel sees it, apart so that a host tests it
 * (workbench/video_units_test.c): VideoToolbox's samples to Annex B, and which streams are the block's.
 */
#ifndef HAKIOS_VIDEO_UNITS_H
#define HAKIOS_VIDEO_UNITS_H

#include <string.h>
#include "mfc_stream.h"

/* the most bytes a sample of `bytes` becomes: a start code of 4 bytes for each length of `length_size` */
static inline size_t
video_room(size_t bytes, int length_size)
{
	return length_size == 4 ? bytes : bytes * 4;
}

/*
 * A sample's length-prefixed NAL units as Annex B at `out` (video_room() bytes); its size there, 0 when the sample is cut
 * short or empty. *sync: nothing before it is needed (H.264: an IDR slice; HEVC: a slice of types 16 to 21).
 */
static inline size_t
video_annexb(bool hevc, int length_size, const uint8_t *in, size_t bytes, uint8_t *out, bool *sync)
{
	size_t at = 0, to = 0;

	*sync = false;
	while (at < bytes) {
		size_t unit = 0;

		if (bytes - at < (size_t)length_size) {
			return 0;
		}
		for (int i = 0; i < length_size; i++) {
			unit = unit << 8 | in[at++];
		}
		if (unit > bytes - at) {
			return 0;
		}
		if (unit == 0) {
			continue;
		}
		uint32_t type = hevc ? (in[at] >> 1) & 0x3F : in[at] & 0x1F;

		*sync |= hevc ? type >= 16 && type <= 21 : type == 5;
		memcpy(out + to, (const uint8_t[4]){ 0, 0, 0, 1 }, 4);
		memcpy(out + to + 4, in + at, unit);
		to += unit + 4;
		at += unit;
	}
	return to;
}

/* why software is to decode the stream of these parameter sets, NULL when the block may */
static inline const char *
video_left_to_software(bool hevc, const uint8_t *sets, size_t bytes, uint32_t width, uint32_t height)
{
	struct mfc_stream_info s;

	if (mfc_stream_probe(hevc ? MFC_STREAM_HEVC : MFC_STREAM_H264, sets, bytes, &s) != 0) {
		return "its parameter sets are not understood";
	}
	if (s.depth_luma != 8 || s.depth_chroma != 8) {
		return "more than 8 bits";
	}
	if (s.chroma != 1) {
		return "not 4:2:0";
	}
	if (s.interlaced) {
		return "it may have fields";
	}
	if (s.width > MFC_STREAM_MAX_SIDE || s.height > MFC_STREAM_MAX_SIDE) {
		return "too large";
	}
	if (s.crop_left != 0 || s.crop_top != 0 || s.shown_width != width || s.shown_height != height || ((width | height) & 1) != 0) {
		return "its picture is not the format's";
	}
	return NULL;
}

#endif /* HAKIOS_VIDEO_UNITS_H */
