/* The Galaxy S10 video decoder's sums (drivers/board/s10_mfc_calc.h): sizes, page table entries, a stream cut into units. */
#include <assert.h>
#include <stdio.h>
#include "../drivers/board/s10_mfc_calc.h"

int
main(void)
{
	/* SPS, PPS, IDR in two slices | delimiter, P | P, with a slice whose bytes hold no start code */
	static const uint8_t h264[] = {
		0, 0, 0, 1, 0x67, 1, 0, 0, 0, 1, 0x68, 2, 0, 0, 0, 1, 0x65, 0x88, 5, 0, 0, 1, 0x65, 0x40, 6,
		0, 0, 0, 1, 0x09, 0x10, 0, 0, 1, 0x41, 0x9a, 7, 0, 0, 0, 1, 0x41, 0x9b, 8 };
	/* VPS, IDR_W_RADL | TRAIL_R, its suffix SEI (40) | TRAIL_R */
	static const uint8_t hevc[] = {
		0, 0, 0, 1, 0x40, 1, 9, 0, 0, 1, 0x26, 1, 0x80, 5, 0, 0, 1, 0x02, 1, 0x80, 6, 0, 0, 1, 0x50, 1, 3,
		0, 0, 1, 0x02, 1, 0x80, 7 };

	assert(mfc_unit_end(false, h264, sizeof(h264), 0) == 25);
	assert(mfc_unit_end(false, h264, sizeof(h264), 25) == 37);
	assert(mfc_unit_end(false, h264, sizeof(h264), 37) == sizeof(h264));
	assert(mfc_unit_end(true, hevc, sizeof(hevc), 0) == 14);
	assert(mfc_unit_end(true, hevc, sizeof(hevc), 14) == 27);
	assert(mfc_unit_end(true, hevc, sizeof(hevc), 27) == sizeof(hevc));
	assert(mfc_unit_end(false, h264, 3, 0) == 3 && mfc_unit_end(false, h264, 0, 0) == 0);

	assert(mfc_mv_bytes(false, 1920, 1080) == 120 * 68 * 64 + 1024);
	assert(mfc_mv_bytes(false, 176, 144) == 11 * 10 * 64 + 1024);           /* 9 rows of macroblocks: 10 */
	assert(mfc_mv_bytes(true, 1920, 1080) == 30 * 17 * 256 + 512);

	/* 1080p, and a width that is not a multiple of 64: both planes fit the rows, the second starts on 256 bytes */
	for (uint32_t hevc = 0; hevc < 2; hevc++) {
		static const uint32_t size[][2] = { { 1920, 1080 }, { 854, 480 }, { 176, 144 }, { 1080, 1920 }, { 3840, 2160 } };

		for (unsigned i = 0; i < 5; i++) {
			struct mfc_picture p = mfc_picture_layout(hevc, size[i][0], size[i][1], 0, 0);

			assert(p.stride % 64 == 0 && p.stride >= size[i][0] && p.rows % 16 == 0 && p.stride * p.rows % 256 == 0);
			assert(p.plane0 >= p.stride * MFC_ROUND(size[i][1], 16) + 256 && p.plane0 <= p.stride * p.rows);
			assert(p.plane1 >= p.stride * MFC_ROUND(size[i][1], 16) / 2 + 256 && p.plane1 <= p.stride * (p.rows / 2));
			assert(p.stride * p.rows + p.plane1 <= 16u << 20);              /* a slot of the SysMMU's */
		}
	}
	assert(mfc_picture_layout(false, 176, 144, 1u << 20, 0).plane0 == (1u << 20) + 256);    /* the firmware wants more */

	assert(mfc_rate_khz(0) == 134000 && mfc_rate_khz(120 * 68 * 30) == 134000 && mfc_rate_khz(120 * 68 * 60) == 267000);
	assert(mfc_rate_khz(1099667) == 400000 && mfc_rate_khz(240 * 135 * 60) == 666000);

	/* what Samsung's macros give for 1080p, worked out by hand */
	assert(mfc_reference_bytes(1920, 1080).luma == 1920 * 1088 + 64 && mfc_reference_bytes(1920, 1080).chroma == 1920 * 544 + 64);
	assert(mfc_reference_bytes(1920, 1080).motion == MFC_ROUND(123 * 71 * 8 + 128 * 32 + 6656 * 127 / 8, 256));
	assert(mfc_h264_level(1280, 720, 30) == 31 && mfc_h264_level(1280, 720, 60) == 32 && mfc_h264_level(1920, 1080, 30) == 40);
	assert(mfc_h264_level(1920, 1080, 60) == 42 && mfc_h264_level(1920, 1080, 240) == 51);
	/* the picture before must not pass for this one */
	for (uint32_t w = 640, h = 360, n; w <= 1920; w += 1280, h += 720) {
		for (n = 1; n < 30; n++) {
			uint64_t sum = 0;

			for (uint32_t i = 0; i < w * h; i++) {
				int d = mfc_test_luma(n, w, h, i % w, i / w) - mfc_test_luma(n - 1, w, h, i % w, i / w);

				sum += (uint64_t)(d * d);
			}
			assert(sum * 100 / (w * h * 3 / 2) > 2 * MFC_TEST_FAR);
		}
	}
	assert(mfc_test_luma(0, 640, 360, 0, 90) == 220 && mfc_test_luma(1, 640, 360, 7, 90) != 220 && mfc_test_luma(1, 640, 360, 8, 90) == 220);

	assert(mfc_pte_section(0xC7200000ull) == 0x0C720002);
	assert(mfc_pte_page(0x9FFFFF000ull) == 0x9FFFFF02);                     /* above 4 GB */
	assert(mfc_pte_table(0xC7300400ull) == 0x0C730041);
	puts("s10_mfc_calc_test: passed");
	return 0;
}
