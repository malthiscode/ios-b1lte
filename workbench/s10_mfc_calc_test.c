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

	assert(mfc_pte_section(0xC7200000ull) == 0x0C720002);
	assert(mfc_pte_page(0x9FFFFF000ull) == 0x9FFFFF02);                     /* above 4 GB */
	assert(mfc_pte_table(0xC7300400ull) == 0x0C730041);
	puts("s10_mfc_calc_test: passed");
	return 0;
}
