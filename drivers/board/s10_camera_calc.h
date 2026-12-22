/*
 * The Galaxy S10 camera's sums (s10_camera.c), apart so that a host program can try them (workbench/s10_camera_calc_test.c):
 * the sensor's table file, the exposure's limits, a line of 16-bit pixels packed as RAW10.
 */
#ifndef HAKIOS_S10_CAMERA_CALC_H
#define HAKIOS_S10_CAMERA_CALC_H

#include <stdbool.h>
#include <stdint.h>
#ifndef KERNEL
#include <string.h>
#endif

#define CAM_FRAME_LINES 0x62C0u         /* mode 5's frame_length_lines: 30 a second */
#define CAM_MARGIN      0x30u
#define CAM_GAIN_UNITY  0x20u
#define CAM_GAIN_MAX    0x200u

/* Samsung's table entries: { register, value, 1 or 2 bytes }, or these */
#define CAM_BURST       0xF0000001u     /* { _, register, _ }, then ... */
#define CAM_BURST_DATA  0xF0000002u     /* ... { _, 16-bit value, _ } each */
#define CAM_DELAY       0xF0000003u     /* { _, microseconds, _ } */
#define CAM_TABLES      3               /* Reset_TnP, Global, the mode */

struct cam_table {
	const uint32_t *entries;        /* three words each */
	uint32_t        count;
};

/*
 * fw/camera-s5k2l4.s10 (components/camera/tools/s10_camtables.py): "S10CAM01", three counts of entries, then the entries,
 * all 32-bit little-endian words. False for anything the writer below could not send as it is.
 */
static inline bool
cam_tables(const uint8_t *file, uint64_t size, struct cam_table to[CAM_TABLES])
{
	const uint32_t *words = (const uint32_t *)(const void *)file;
	uint64_t at = 5;

	if (file == NULL || size < 20 || ((uintptr_t)file & 3) != 0 || memcmp(file, "S10CAM01", 8) != 0) {
		return false;
	}
	for (unsigned t = 0; t < CAM_TABLES; t++) {
		uint32_t before = 0;

		to[t].count = words[2 + t];
		to[t].entries = words + at;
		if (to[t].count == 0 || (at + (uint64_t)to[t].count * 3) * 4 > size) {
			return false;
		}
		for (uint32_t i = 0; i < to[t].count; i++) {
			const uint32_t *e = to[t].entries + i * 3;

			if (e[0] == CAM_BURST_DATA ? before != CAM_BURST && before != CAM_BURST_DATA :
			    e[0] == CAM_DELAY ? e[1] > 100000 :
			    e[0] != CAM_BURST && (e[0] > 0xffff || e[2] < 1 || e[2] > 2)) {
				return false;
			}
			before = e[0];
		}
		at += (uint64_t)to[t].count * 3;
	}
	return true;
}

/* an exposure asked for, made one the sensor takes: the frame as long as it needs, 30 a second at the most */
static inline void
cam_exposure_limits(uint32_t *lines, uint32_t *gain, uint32_t *frame)
{
	*gain = *gain < CAM_GAIN_UNITY ? CAM_GAIN_UNITY : *gain > CAM_GAIN_MAX ? CAM_GAIN_MAX : *gain;
	*lines = *lines < 1 ? 1 : *lines > 0xffff - CAM_MARGIN ? 0xffff - CAM_MARGIN : *lines;
	*frame = *frame < *lines + CAM_MARGIN ? *lines + CAM_MARGIN : *frame;
	*frame = *frame < CAM_FRAME_LINES ? CAM_FRAME_LINES : *frame > 0xffff ? 0xffff : *frame;
}

/* 10 bits in 16 -> MIPI RAW10: four pixels' high bytes, then their low pairs; `width' a multiple of four */
static inline void
cam_pack(uint8_t *to, const uint16_t *from, uint32_t width)
{
	for (uint32_t x = 0; x < width; x += 4, from += 4, to += 5) {
		uint64_t four = *(const uint64_t *)(const void *)from;     /* (a line begins on 8 bytes: one load for the four) */

		to[0] = (uint8_t)(four >> 2);
		to[1] = (uint8_t)(four >> 18);
		to[2] = (uint8_t)(four >> 34);
		to[3] = (uint8_t)(four >> 50);
		to[4] = (uint8_t)((four & 3) | (four >> 14 & 0xc) | (four >> 28 & 0x30) | (four >> 42 & 0xc0));
	}
}

#endif /* HAKIOS_S10_CAMERA_CALC_H */
