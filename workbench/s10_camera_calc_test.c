/* The Galaxy S10 camera's sums (drivers/board/s10_camera_calc.h): the table file's checks, the exposure, RAW10. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../drivers/board/s10_camera_calc.h"

int
main(void)
{
	uint32_t file[5 + 5 * 3] = { 0, 0, 3, 1, 1,
		CAM_BURST, 0x6F12, 0, CAM_BURST_DATA, 0x1234, 0, CAM_DELAY, 3000, 0,
		0x0100, 1, 1, 0x0340, 0x62C0, 2 };
	const uint8_t *bytes = (const uint8_t *)file;
	struct cam_table t[CAM_TABLES];
	uint32_t lines = 0, gain = 0, frame = 0;

	memcpy(file, "S10CAM01", 8);
	assert(cam_tables(bytes, sizeof(file), t) && t[0].count == 3 && t[2].entries[1] == 0x62C0);
	assert(!cam_tables(bytes, sizeof(file) - 4, t));                /* cut short */
	assert(!cam_tables(NULL, 0, t));
	file[4] = 0x60000000;                                           /* a count past the end */
	assert(!cam_tables(bytes, sizeof(file), t));
	file[4] = 1;
	file[5] = 0x0102;                                               /* data with no address before it */
	file[7] = 2;
	assert(!cam_tables(bytes, sizeof(file), t));
	file[5] = CAM_BURST;
	file[16] = 3;                                                   /* a write of three bytes */
	assert(!cam_tables(bytes, sizeof(file), t));

	cam_exposure_limits(&lines, &gain, &frame);
	assert(lines == 1 && gain == CAM_GAIN_UNITY && frame == CAM_FRAME_LINES);
	lines = 30000, gain = 0x1000, frame = 0;
	cam_exposure_limits(&lines, &gain, &frame);
	assert(lines == 30000 && gain == CAM_GAIN_MAX && frame == 30000 + CAM_MARGIN);
	lines = ~0u, frame = ~0u;
	cam_exposure_limits(&lines, &gain, &frame);
	assert(frame == 0xffff && lines == frame - CAM_MARGIN);

	_Alignas(8) uint16_t pixels[8] = { 0x3ff, 0, 0x155, 0x2aa, 1, 2, 3, 0x100 };
	uint8_t packed[10];

	cam_pack(packed, pixels, 8);
	for (unsigned i = 0; i < 8; i++) {
		const uint8_t *p = packed + i / 4 * 5;

		assert((unsigned)(p[i % 4] << 2 | (p[4] >> (2 * (i % 4)) & 3)) == pixels[i]);
	}
	puts("s10_camera_calc_test: passed");
	return 0;
}
