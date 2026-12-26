/*
 * The Galaxy S10 video decoder's sums (s10_mfc.c), apart from the kernel so that they are tested on a host
 * (workbench/s10_mfc_calc_test.c). Sizes as Samsung's mfc_macros.h has them, page table entries as its exynos-iommu.h
 * (LineageOS android_kernel_samsung_exynos9820, GPL-2.0: read as data, nothing copied).
 */
#ifndef HAKIOS_S10_MFC_CALC_H
#define HAKIOS_S10_MFC_CALC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MFC_ROUND(x, a)         (((x) + (uint32_t)(a) - 1) & ~((uint32_t)(a) - 1))

/* the motion vectors kept of a picture */
static inline uint32_t
mfc_mv_bytes(bool hevc, uint32_t width, uint32_t height)
{
	uint32_t bytes = hevc ? ((width + 63) / 64) * ((height + 63) / 64) * 256 + 512 :
	    ((width + 15) / 16) * MFC_ROUND((height + 15) / 16, 2) * 64 + 1024;

	return MFC_ROUND(bytes, 16);
}

/*
 * A picture's rows of memory: 64 bytes, as the GPU wants a linear image's (the firmware: 16), and its two planes with
 * Samsung's 256 spare bytes each, without which the Galaxy S9+'s firmware refuses them (INIT_BUFFERS, error 0x39). `rows`:
 * the luma rows a surface must have for both planes to fit, a multiple of 16 so that the second starts on 256 bytes.
 */
struct mfc_picture {
	uint32_t stride, plane0, plane1, rows;
};

static inline struct mfc_picture
mfc_picture_layout(bool hevc, uint32_t width, uint32_t height, uint32_t least0, uint32_t least1)
{
	uint32_t rows = MFC_ROUND(height, 16);
	struct mfc_picture p = { .stride = MFC_ROUND(width, 64) };

	p.plane0 = p.stride * (hevc ? rows : MFC_ROUND(rows, 32));
	p.plane1 = p.stride * (rows / 2 + 16);
	p.plane0 = MFC_ROUND((p.plane0 > least0 ? p.plane0 : least0) + 256, 256);
	p.plane1 = MFC_ROUND((p.plane1 > least1 ? p.plane1 : least1) + 256, 256);
	rows = (p.plane0 + p.stride - 1) / p.stride;
	if (rows < 2 * ((p.plane1 + p.stride - 1) / p.stride)) {
		rows = 2 * ((p.plane1 + p.stride - 1) / p.stride);
	}
	p.rows = MFC_ROUND(rows, 16);
	return p;
}

/* the block's rate for a load, as mfc_qos_table of the phone's device tree has it (without its larger burst settings) */
static inline uint32_t
mfc_rate_khz(uint64_t macroblocks_a_second)
{
	return macroblocks_a_second < 255325 ? 134000 : macroblocks_a_second < 1099667 ? 267000 : macroblocks_a_second < 1706525 ? 400000 : 666000;
}

/* SysMMU v7: 36-bit addresses, 4 bits to the right; the low bits say what the entry is */
static inline uint32_t mfc_pte_section(uint64_t pa) { return (uint32_t)(pa >> 4) | 2; }        /* 1 MB, first level */
static inline uint32_t mfc_pte_table(uint64_t pa) { return (uint32_t)(pa >> 4) | 1; }          /* a second-level table */
static inline uint32_t mfc_pte_page(uint64_t pa) { return (uint32_t)(pa >> 4) | 2; }           /* 4 KB, second level */

/* the next start code (00 00 01) at or after `at`, or `bytes` */
static inline size_t
mfc_start_code(const uint8_t *s, size_t bytes, size_t at)
{
	for (; at + 3 <= bytes; at++) {
		if (s[at] == 0 && s[at + 1] == 0 && s[at + 2] == 1) {
			return at;
		}
	}
	return bytes;
}

/*
 * Where the access unit that starts at `at` ends (Annex B). After a unit's first slice, what starts the next: a first
 * slice (its first header bit is set: first_mb_in_slice 0, first_slice_segment_in_pic_flag 1), or parameter sets, SEI or
 * a delimiter. A zero byte before the start code goes with the next unit.
 */
static inline size_t
mfc_unit_end(bool hevc, const uint8_t *s, size_t bytes, size_t at)
{
	bool slice = false;
	size_t nal;

	for (nal = mfc_start_code(s, bytes, at); nal + 3 < bytes; nal = mfc_start_code(s, bytes, nal + 3)) {
		uint8_t type = hevc ? (s[nal + 3] >> 1) & 0x3F : s[nal + 3] & 0x1F;
		bool vcl = hevc ? type < 32 : type >= 1 && type <= 5;
		size_t header = nal + (hevc ? 5 : 4);
		bool first = vcl && header < bytes && (s[header] & 0x80) != 0;
		bool before = hevc ? (type >= 32 && type <= 35) || type == 39 : type >= 6 && type <= 9;

		if (slice && (first || before)) {
			return nal > at && s[nal - 1] == 0 ? nal - 1 : nal;
		}
		slice |= vcl;
	}
	return bytes;
}

#endif /* HAKIOS_S10_MFC_CALC_H */
