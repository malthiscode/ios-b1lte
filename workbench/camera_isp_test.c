/*
 * Host tests of the cameras' picture processor (components/camera/src/camera_isp.c), as libhakios-media builds it: the
 * frames it takes and the photograph's rendering, which the capture device runs in pieces on dispatch's worker
 * threads. Its allocations are counted (malloc, calloc and free are this file's for it), and one of them can be
 * refused.
 *
 *   camera_isp_test                 the scenarios' names
 *   camera_isp_test SCENARIO        one scenario a process
 */
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static pthread_mutex_t counted_lock = PTHREAD_MUTEX_INITIALIZER;
static long outstanding;        /* the processor's allocations not given back */
static int allocations;         /* made (or refused) since the scenario began */
static int refuse;              /* the allocation (from 1) to refuse; 0: none */

static void *
counted(void *p, bool asked)
{
	pthread_mutex_lock(&counted_lock);
	allocations += asked;
	if (asked && allocations == refuse) {
		free(p);
		p = NULL;
	}
	outstanding += p != NULL;
	pthread_mutex_unlock(&counted_lock);
	return p;
}

static void *
counted_malloc(size_t n)
{
	return counted(malloc(n), true);
}

static void *
counted_calloc(size_t n, size_t size)
{
	return counted(calloc(n, size), true);
}

static void
counted_free(void *p)
{
	if (p != NULL) {
		pthread_mutex_lock(&counted_lock);
		outstanding--;
		pthread_mutex_unlock(&counted_lock);
	}
	free(p);
}

#include "neon_in_c.h"
#define malloc(n)       counted_malloc(n)
#define calloc(n, s)    counted_calloc(n, s)
#define free(p)         counted_free(p)
#include "../components/camera/src/camera_isp.c"
#include "../components/camera/src/camera_turn.h"
#undef malloc
#undef calloc
#undef free

static int failures, checks;

#define CHECK(cond, ...) do { \
	checks++; \
	if (!(cond)) { \
		failures++; \
		printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
		printf(__VA_ARGS__); \
		printf("\n"); \
	} \
} while (0)

/* a frame as the kernel's header describes one, its RAW10 lines a grey ramp, in a buffer of exactly its size */
struct frame {
	struct hakios_camera_frame f;
	uint8_t *raw;
};

static void
frame_make(struct frame *fr, uint32_t width, uint32_t height, uint32_t stride)
{
	memset(fr, 0, sizeof(*fr));
	fr->f.header_bytes = sizeof(fr->f);
	fr->f.format = 1;
	fr->f.width = width;
	fr->f.height = height;
	fr->f.stride = stride;
	fr->f.black = 64;
	fr->f.gain = fr->f.gain_unity = 256;
	fr->raw = malloc((size_t)stride * height);
	for (size_t i = 0; i < (size_t)stride * height; i++) {
		fr->raw[i] = (uint8_t)(40 + i % 151);
	}
}

/* a picture's planes, each in a buffer of exactly its size, filled with a mark nothing renders over by chance */
struct picture {
	uint32_t width, height;
	size_t y_stride, uv_stride;
	uint8_t *y, *uv;
};

static void
picture_make(struct picture *p, uint32_t width, uint32_t height)
{
	p->width = width;
	p->height = height;
	p->y_stride = width;
	p->uv_stride = ((size_t)width + 1) / 2 * 2;
	p->y = malloc(p->y_stride * height);
	p->uv = malloc(p->uv_stride * ((height + 1) / 2));
	memset(p->y, 0xa5, p->y_stride * height);
	memset(p->uv, 0xa5, p->uv_stride * ((height + 1) / 2));
}

static bool
picture_untouched(const struct picture *p)
{
	for (size_t i = 0; i < p->y_stride * p->height; i++) {
		if (p->y[i] != 0xa5) {
			return false;
		}
	}
	for (size_t i = 0; i < p->uv_stride * ((p->height + 1) / 2); i++) {
		if (p->uv[i] != 0xa5) {
			return false;
		}
	}
	return true;
}

static void
picture_free(struct picture *p)
{
	free(p->y);
	free(p->uv);
}

static struct isp isp;

static void
still(const struct frame *fr, struct picture *p, uint32_t first, uint32_t end)
{
	isp_render_still_nv12(&isp, &fr->f, fr->raw, p->y, p->y_stride, p->uv, p->uv_stride, p->width, p->height, first, end, false);
}

/* ---- scenarios ---------------------------------------------------------------------------------- */

/*
 * The frames the processor takes: RAW10 only, at least 4x4, and lines of at least five bytes for every four pixels,
 * the last group's whole. Everything a stride one byte shorter would have read past is refused, the widths one
 * more than a multiple of 4 among them, which need a group more than half the width's cells do.
 */
static void
scenario_frames_taken(void)
{
	struct hakios_camera_frame f = { .format = 1, .width = 4000, .height = 3000, .stride = 5008 };

	CHECK(isp_frame_readable(&f), "the kernel's 4000x3000 frame, 16-byte lines");
	f.format = 0;
	CHECK(!isp_frame_readable(&f), "format 0");
	f.format = 2;
	CHECK(!isp_frame_readable(&f), "format 2, lines too short for 16 bits a pixel");
	f.stride = 8000;
	CHECK(isp_frame_readable(&f), "format 2, 16 bits a pixel");
	f.format = 3;
	CHECK(!isp_frame_readable(&f), "format 3");
	f.stride = 5008;
	f.format = 1;
	for (uint32_t width = 1; width <= 4003; width += width < 40 ? 1 : 997) {
		uint32_t least = (width + 3) / 4 * 5;

		f.width = width;
		f.stride = least;
		CHECK(isp_frame_readable(&f) == (width >= 4), "width %u, stride %u", width, least);
		f.stride = least - 1;
		CHECK(!isp_frame_readable(&f), "width %u, stride %u (one short)", width, least - 1);
	}
	f.width = 4001;
	f.stride = ((4001 / 2 - 1) / 2) * 5 + 5;    /* (what cell() alone reads: unpack_line() reads one group further) */
	CHECK(!isp_frame_readable(&f), "width 4001, stride %u", f.stride);
	f.width = 4000;
	f.stride = 5000;
	for (uint32_t height = 0; height < 6; height++) {
		f.height = height;
		CHECK(isp_frame_readable(&f) == (height >= 4), "height %u", height);
	}
	f.height = 3000;
	f.width = 0;
	CHECK(!isp_frame_readable(&f), "no width");
	f.width = 0xffffffffu;
	f.stride = 0xffffffffu;
	CHECK(!isp_frame_readable(&f), "a width whose lines would not fit 32 bits");
}

/*
 * A refused frame is not read and nothing is drawn of it (the buffers are exactly the frame's and the picture's:
 * under the sanitizers a read past them fails the scenario); the smallest of every shape the processor takes,
 * odd widths and heights among them, at the least stride, is drawn whole, still and full, and every allocation
 * is given back.
 */
static void
scenario_odd_frames(void)
{
	static const uint32_t refused[][3] = {
		{ 4000, 3000, 4000 }, { 4001, 3000, 5000 }, { 4000, 1, 5008 }, { 4000, 3, 5008 }, { 3, 8, 5 }, { 64, 64, 79 },
	};
	struct frame fr;
	struct picture p;

	isp_init(&isp);
	for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
		frame_make(&fr, refused[i][0], refused[i][1], refused[i][2]);
		picture_make(&p, 64, 48);
		still(&fr, &p, 0, p.height);
		CHECK(picture_untouched(&p), "%ux%u, stride %u: drawn", refused[i][0], refused[i][1], refused[i][2]);
		picture_free(&p);
		picture_make(&p, refused[i][0] < 64 ? refused[i][0] : 64, refused[i][1] < 48 ? refused[i][1] : 48);
		isp_render_full_nv12(&isp, &fr.f, fr.raw, p.y, p.y_stride, p.uv, p.uv_stride, 0, p.height, false);
		CHECK(picture_untouched(&p), "%ux%u, stride %u: drawn in full", refused[i][0], refused[i][1], refused[i][2]);
		picture_free(&p);
		free(fr.raw);
	}
	for (uint32_t width = 4; width <= 13; width++) {
		for (uint32_t height = 4; height <= 7; height++) {
			frame_make(&fr, width, height, (width + 3) / 4 * 5);
			picture_make(&p, 2 * width + 1, 2 * height + 1);
			still(&fr, &p, 0, p.height);
			CHECK(!picture_untouched(&p), "%ux%u: not drawn", width, height);
			picture_free(&p);
			picture_make(&p, width, height);
			isp_render_full_nv12(&isp, &fr.f, fr.raw, p.y, p.y_stride, p.uv, p.uv_stride, 0, height, false);
			CHECK(!picture_untouched(&p), "%ux%u: not drawn in full", width, height);
			picture_free(&p);
			free(fr.raw);
		}
	}
	CHECK(outstanding == 0, "%ld allocations not given back", outstanding);
}

struct piece {
	const struct frame *fr;
	struct picture *p;
	uint32_t first, end;
};

static void *
piece(void *context)
{
	struct piece *pc = context;

	still(pc->fr, pc->p, pc->first, pc->end);
	return NULL;
}

/*
 * A photograph drawn in eight pieces, each on a thread of its own that then ends, as dispatch's workers come and
 * go: the same picture as drawn in one piece, and nothing of the processor's left allocated once each piece is
 * done -- the lines it works in were the thread's, kept when the thread ended, some 96 KB a thread at 4032.
 */
static void
scenario_still_in_pieces(void)
{
	struct frame fr;
	struct picture whole, pieces;
	pthread_t threads[8];
	struct piece pc[8];

	isp_init(&isp);
	isp.zoom = 1.5f;
	isp.turned = true;
	frame_make(&fr, 4032, 64, 5040);
	picture_make(&whole, 4032, 48);
	picture_make(&pieces, 4032, 48);
	still(&fr, &whole, 0, whole.height);
	CHECK(outstanding == 0, "%ld allocations not given back by a picture drawn whole", outstanding);
	for (int i = 0; i < 8; i++) {
		pc[i] = (struct piece){ &fr, &pieces, (uint32_t)i * 6, (uint32_t)i * 6 + 6 };
		CHECK(pthread_create(&threads[i], NULL, piece, &pc[i]) == 0, "thread %d", i);
	}
	for (int i = 0; i < 8; i++) {
		pthread_join(threads[i], NULL);
	}
	CHECK(outstanding == 0, "%ld allocations not given back once the pieces' threads ended", outstanding);
	CHECK(memcmp(whole.y, pieces.y, whole.y_stride * whole.height) == 0, "the pieces' luma is not the whole's");
	CHECK(memcmp(whole.uv, pieces.uv, whole.uv_stride * (whole.height / 2)) == 0, "the pieces' chroma is not the whole's");
	picture_free(&whole);
	picture_free(&pieces);
	free(fr.raw);
}

/* each of a render's allocations refused in turn: nothing drawn, nothing written through a null, nothing left allocated */
static void
scenario_no_memory(void)
{
	struct frame fr;
	struct picture p;
	int made;

	isp_init(&isp);
	frame_make(&fr, 64, 32, 80);
	picture_make(&p, 48, 32);
	allocations = 0;
	still(&fr, &p, 0, p.height);
	made = allocations;
	CHECK(made >= 1 && outstanding == 0, "a still: %d allocations, %ld not given back", made, outstanding);
	picture_free(&p);
	for (refuse = 1; refuse <= made; refuse++) {
		picture_make(&p, 48, 32);
		allocations = 0;
		still(&fr, &p, 0, p.height);
		CHECK(picture_untouched(&p), "a still, its allocation %d refused: drawn", refuse);
		CHECK(outstanding == 0, "a still, its allocation %d refused: %ld not given back", refuse, outstanding);
		picture_free(&p);
	}
	refuse = 0;
	picture_make(&p, 64, 32);
	allocations = 0;
	isp_render_full_nv12(&isp, &fr.f, fr.raw, p.y, p.y_stride, p.uv, p.uv_stride, 0, p.height, false);
	made = allocations;
	CHECK(made >= 1 && outstanding == 0, "in full: %d allocations, %ld not given back", made, outstanding);
	picture_free(&p);
	for (refuse = 1; refuse <= made; refuse++) {
		picture_make(&p, 64, 32);
		allocations = 0;
		isp_render_full_nv12(&isp, &fr.f, fr.raw, p.y, p.y_stride, p.uv, p.uv_stride, 0, p.height, false);
		CHECK(picture_untouched(&p), "in full, its allocation %d refused: drawn", refuse);
		CHECK(outstanding == 0, "in full, its allocation %d refused: %ld not given back", refuse, outstanding);
		picture_free(&p);
	}
	refuse = 0;
	free(fr.raw);
}

/* ---- several frames made one --------------------------------------------------------------------------------- */

#define MERGE_W         512
#define MERGE_H         384
#define MERGE_STRIDE    (MERGE_W / 4 * 5)

static float
gauss(void)
{
	float u = (float)(rand() + 1.0) / ((float)RAND_MAX + 2.0f), v = (float)rand() / (float)RAND_MAX;

	return sqrtf(-2 * logf(u)) * cosf(6.2831853f * v);
}

/* a scene of patches, seen from (dx, dy) cells further, a bright square of it at `square' cells from its left edge */
static float
scene(int x, int y, int dx, int dy, int square)
{
	int cx = x / 2 + dx, cy = y / 2 + dy;

	if (cx - dx >= square && cx - dx < square + 20 && cy - dy >= 100 && cy - dy < 120) {
		return 600;
	}
	return 100 + (float)(((cx + 64) / 9 * 7 + (cy + 64) / 11 * 13) % 17) * 8;
}

static void
scene_make(uint8_t *raw, int dx, int dy, int square, float noise)
{
	memset(raw, 0, MERGE_STRIDE * MERGE_H);
	for (int y = 0; y < MERGE_H; y++) {
		for (int x = 0; x < MERGE_W; x++) {
			int v = (int)lroundf(scene(x, y, dx, dy, square) + noise * gauss());

			v = v < 0 ? 0 : v > 1023 ? 1023 : v;
			raw[y * MERGE_STRIDE + x / 4 * 5 + x % 4] = (uint8_t)(v >> 2);
			raw[y * MERGE_STRIDE + x / 4 * 5 + 4] |= (uint8_t)((v & 3) << (x % 4 * 2));
		}
	}
}

/* the deviation from the first frame's scene without its noise, within the lines and columns given */
static double
off_scene(const struct hakios_camera_frame *f, const uint8_t *raw, int square, int x0, int x1, int y0, int y1)
{
	uint16_t line[MERGE_W];
	double sum = 0;

	for (int y = y0; y < y1; y++) {
		unpack_raw(f, raw, (uint32_t)y, line);
		for (int x = x0; x < x1; x++) {
			double d = line[x] - scene(x, y, 0, 0, square);

			sum += d * d;
		}
	}
	return sqrt(sum / ((x1 - x0) * (double)(y1 - y0)));
}

/*
 * Four frames of a hand that moves: the noise falls to near half, no edge is smeared, and what moved in the scene stays
 * where the first frame has it, without a ghost. A frame of another scene altogether changes nothing. Whatever allocation is
 * refused, the first frame stays as it was.
 */
static void
scenario_merge(void)
{
	static const int moved[4][3] = { { 0, 0, 40 }, { 3, -2, 70 }, { -7, 5, 100 }, { 21, 13, 130 } };
	const float noise = 20;
	struct hakios_camera_frame f = { .format = 1, .width = MERGE_W, .height = MERGE_H, .stride = MERGE_STRIDE, .bayer = 1, .black = 64 };
	uint8_t *raw[4], *first = malloc(MERGE_STRIDE * MERGE_H);
	double before, after;

	srand(1);
	for (int i = 0; i < 4; i++) {
		raw[i] = malloc(MERGE_STRIDE * MERGE_H);
		scene_make(raw[i], moved[i][0], moved[i][1], moved[i][2], noise);
	}
	memcpy(first, raw[0], MERGE_STRIDE * MERGE_H);
	allocations = 0;
	refuse = 0;
	before = off_scene(&f, raw[0], 40, 0, MERGE_W, 0, MERGE_H);
	CHECK(isp_merge(&f, raw, 4), "merged");
	after = off_scene(&f, raw[0], 40, 64, MERGE_W - 64, 32, MERGE_H - 32);
	CHECK(after < before * 0.65, "noise %.1f, merged %.1f", before, after);
	for (int i = 0; i < 4; i++) {
		double there = off_scene(&f, raw[0], 40, 2 * moved[i][2], 2 * moved[i][2] + 40, 200, 240);

		CHECK(there < before * 1.2, "where the square is in frame %d: %.1f off", i, there);
	}
	CHECK(outstanding == 0, "%ld allocations not given back", outstanding);

	int made = allocations;
	for (refuse = 1; refuse <= made; refuse++) {
		memcpy(raw[0], first, MERGE_STRIDE * MERGE_H);
		allocations = 0;
		CHECK(!isp_merge(&f, raw, 4), "its allocation %d refused: merged", refuse);
		CHECK(memcmp(raw[0], first, MERGE_STRIDE * MERGE_H) == 0 && outstanding == 0, "its allocation %d refused", refuse);
	}
	refuse = 0;

	memset(raw[1], 0xf0, MERGE_STRIDE * MERGE_H);
	CHECK(isp_merge(&f, raw, 2) && memcmp(raw[0], first, MERGE_STRIDE * MERGE_H) == 0, "a frame of something else changes nothing");
	CHECK(!isp_merge(&f, raw, 1) && !isp_merge(&f, raw, 5), "one frame, or too many");
	f.width = MERGE_W - 2;
	CHECK(!isp_merge(&f, raw, 2), "a width that is not whole groups");
	for (int i = 0; i < 4; i++) {
		free(raw[i]);
	}
	free(first);
}

/*
 * The preview: the same scene as RAW10 and in 16 bits gives the same picture by every way there is, and the quick one
 * (NEON) is within a few steps of the long one's, drawn whole or in the capture device's eight pieces, turned or not.
 */
static void
scenario_quick(void)
{
	enum { W = 504, H = 376, PW = 414, PH = 310 };
	struct frame ten, wide;
	struct picture slow, quick, other;

	frame_make(&ten, W, H, W / 4 * 5);
	frame_make(&wide, W, H, 2 * W);
	wide.f.format = 2;
	ten.f.bayer = wide.f.bayer = 1;
	for (int y = 0; y < H; y++) {
		for (int x = 0; x < W; x++) {
			double level = 300 + 200 * sin(x / 60.0) * cos(y / 50.0) + 100.0 * x / W;
			int red = !(y & 1) && (x & 1), blue = (y & 1) && !(x & 1);
			unsigned v = 64 + (unsigned)(level * (red ? 0.5 : blue ? 0.6 : 1));

			((uint16_t *)(void *)wide.raw)[y * W + x] = (uint16_t)v;
			uint8_t *g = ten.raw + (size_t)y * ten.f.stride + (size_t)(x / 4) * 5;
			g[x & 3] = (uint8_t)(v >> 2);
			g[4] = (uint8_t)((g[4] & ~(3 << 2 * (x & 3))) | (v & 3) << 2 * (x & 3));
		}
	}
	isp_init(&isp);
	isp.wb[0] = 1.9f, isp.wb[2] = 1.6f;
	isp_set_ccm(&isp, (const float[9]){ 1.5f, -0.4f, -0.1f, -0.2f, 1.4f, -0.2f, 0, -0.5f, 1.5f });
	isp.lsc.on = true;
	for (int c = 0; c < 3; c++) {
		for (int gy = 0; gy < LSC_H; gy++) {
			for (int gx = 0; gx < LSC_W; gx++) {
				isp.lsc.gain[c][gy][gx] = 1 + 0.01f * ((gx - 8) * (gx - 8) + (gy - 6) * (gy - 6)) + 0.05f * c;
			}
		}
	}
	picture_make(&slow, PW, PH), picture_make(&quick, PW, PH), picture_make(&other, PW, PH);
	for (int turned = 0; turned < 2; turned++) {
		isp.turned = turned;
		isp.zoom = turned ? 1.7f : 1;
		isp_reference = true;
		isp_render_nv12(&isp, &ten.f, ten.raw, slow.y, PW, slow.uv, PW, PW, PH, 0, PH, false);
		isp_reference = false;
		isp_render_nv12(&isp, &wide.f, wide.raw, quick.y, PW, quick.uv, PW, PW, PH, 0, PH, false);
		CHECK(render_nv12_quick(&isp, &wide.f, wide.raw, other.y, PW, other.uv, PW, PW, PH, 0, PH, false), "the quick way not taken");
		for (int i = 0; i < 8; i++) {
			isp_render_nv12(&isp, &ten.f, ten.raw, other.y, PW, other.uv, PW, PW, PH, (uint32_t)i * 39, i == 7 ? PH : ((uint32_t)i * 39 + 39) & ~1u, false);
		}
		CHECK(memcmp(other.y, quick.y, PW * PH) == 0 && memcmp(other.uv, quick.uv, PW * PH / 2) == 0, "RAW10 in pieces is another picture");
		int most[2] = { 0, 0 };
		for (int i = 0; i < PW * PH; i++) {
			most[0] = abs(slow.y[i] - quick.y[i]) > most[0] ? abs(slow.y[i] - quick.y[i]) : most[0];
			most[1] = i < PW * PH / 2 && abs(slow.uv[i] - quick.uv[i]) > most[1] ? abs(slow.uv[i] - quick.uv[i]) : most[1];
		}
		CHECK(most[0] <= 3 && most[1] <= 3, "luma %d steps from the long way's, chroma %d", most[0], most[1]);
	}
	/* (the ways the photographs and the levels take: 16 bits the same as ten) */
	struct isp_stats a, b;
	float la, lb;

	isp_measure(&isp, &ten.f, ten.raw, &a);
	isp_measure(&isp, &wide.f, wide.raw, &b);
	CHECK(memcmp(&a, &b, sizeof(a)) == 0, "other levels");
	CHECK(isp_sharpness(&ten.f, ten.raw, 0.2f, 0.2f, 0.8f, 0.8f, &la) == isp_sharpness(&wide.f, wide.raw, 0.2f, 0.2f, 0.8f, 0.8f, &lb) &&
	    la == lb, "another sharpness");
	still(&ten, &slow, 0, PH);
	still(&wide, &quick, 0, PH);
	CHECK(memcmp(slow.y, quick.y, PW * PH) == 0 && memcmp(slow.uv, quick.uv, PW * PH / 2) == 0, "another photograph");
	isp.zoom = 0.5f;
	isp_render_nv12(&isp, &ten.f, ten.raw, slow.y, 160, slow.uv, 160, 160, 120, 0, 120, false);
	isp_render_nv12(&isp, &wide.f, wide.raw, quick.y, 160, quick.uv, 160, 160, 120, 0, 120, false);
	CHECK(memcmp(slow.y, quick.y, 160 * 120) == 0, "another small picture");
	uint8_t *tens[2] = { ten.raw, malloc((size_t)W / 4 * 5 * H) }, *wides[2] = { wide.raw, malloc((size_t)2 * W * H) };
	memcpy(tens[1], ten.raw, (size_t)W / 4 * 5 * H), memcpy(wides[1], wide.raw, (size_t)2 * W * H);
	CHECK(isp_merge(&ten.f, tens, 2) && isp_merge(&wide.f, wides, 2), "not made one");
	still(&ten, &slow, 0, PH);
	still(&wide, &quick, 0, PH);
	CHECK(memcmp(slow.y, quick.y, PW * PH) == 0, "another photograph of two frames");
	CHECK(outstanding == 0, "%ld allocations not given back", outstanding);
	free(tens[1]), free(wides[1]);
	picture_free(&slow), picture_free(&quick), picture_free(&other);
	free(ten.raw), free(wide.raw);
}

/* a plane turned each of the eight ways, whole or a part of it, in pieces: each pixel the source's between its four nearest */
static void
scenario_turn(void)
{
	enum { W = 414, H = 310 };
	uint8_t *src = malloc(2 * W * H);

	for (int c = 0; c < 32; c++) {
		int way = c & 7, n = c & 8 ? 2 : 1;
		bool part = c & 16;
		uint32_t dw = way & 1 ? 208 : 276, dh = way & 1 ? 276 : 208, w = W;
		float sx = part ? 30.5f : 0, sy = part ? 20.25f : 0, sw = w - 2 * sx, sh = H - 2.5f * sy;
		uint8_t *dst = malloc((size_t)n * dw * dh);
		double most = 0;

		for (int i = 0; i < W * H; i++) {
			src[n * i] = (uint8_t)(20 + 150.0 * (i % W) / W + 60.0 * (i / W) / H);
			if (n == 2) {
				src[2 * i + 1] = (uint8_t)(128 + 100 * sin((i % W) / 40.0) * cos(i / W / 30.0));
			}
		}
		struct r_plane p = { src, (size_t)n * w, w, H, dst, (size_t)n * dw, dw, dh, n, way, sx, sy, sw, sh };
		for (uint32_t i = 0; i < 8; i++) {
			CHECK(r_rows(&p, dh * i / 8, dh * (i + 1) / 8), "no memory");
		}
		for (uint32_t y = 0; y < dh; y++) {
			for (uint32_t x = 0; x < dw; x++) {
				double u = (x + 0.5) / dw, v = (y + 0.5) / dh, t = u;

				if (way & 1) {
					u = v, v = t;
				}
				double px = sx + (way & 2 ? 1 - u : u) * sw - 0.5, py = sy + (way & 4 ? 1 - v : v) * sh - 0.5;
				px = px < 0 ? 0 : px > w - 1 ? w - 1 : px, py = py < 0 ? 0 : py > H - 1 ? H - 1 : py;
				uint32_t x0 = (uint32_t)px > w - 2 ? w - 2 : (uint32_t)px, y0 = (uint32_t)py > H - 2 ? H - 2 : (uint32_t)py;
				double fx = px - x0, fy = py - y0;

				for (int k = 0; k < n; k++) {
					const uint8_t *a = src + (size_t)n * (y0 * w + x0) + k, *b = a + (size_t)n * w;
					double want = (a[0] * (1 - fx) + a[n] * fx) * (1 - fy) + (b[0] * (1 - fx) + b[n] * fx) * fy;
					double d = fabs(want - dst[n * (y * dw + x) + (uint32_t)k]);

					most = d > most ? d : most;
				}
			}
		}
		CHECK(most < 2, "way %d, %d bytes a pixel, %s: %.1f steps off", way, n, part ? "a part" : "whole", most);
		free(dst);
	}
	free(src);
}

/* a picture on a surface of another shape: never stretched, inside of it, its frame filled, nothing left of the last one */
static void
scenario_place(void)
{
	static const struct { uint32_t sw, sh; bool quarter; uint32_t w, h; double aspect, cx, cy; struct r_rect to; uint32_t fw, fh; } cases[] = {
		{ 1654, 1240, true, 1242, 2688, 4 / 3.0, 0.45, 0.5, { 0, 380, 1242, 1656 }, 1654, 1240 },       /* Photo */
		{ 1654, 1240, true, 1242, 2688, 0, NAN, 0, { 0, 516, 1242, 1656 }, 1654, 1240 },                /* told nothing */
		{ 1654, 1240, true, 1242, 2688, 0.75, 0.5, 0.45, { 0, 380, 1242, 1656 }, 1654, 1240 },
		{ 1654, 1240, true, 1242, 2688, 1, 0.45, 0.5, { 0, 380, 1242, 1656 }, 1654, 1240 },             /* square */
		{ 1654, 1240, true, 1242, 2688, 16 / 9.0, 0.5, 0.5, { 0, 240, 1242, 2208 }, 1654, 930 },
		{ 1920, 1080, true, 1242, 2688, 16 / 9.0, 0.5, 0.5, { 0, 240, 1242, 2208 }, 1920, 1080 },       /* Video */
		{ 1920, 1080, true, 1242, 2688, 16 / 9.0, 0.1, 0.5, { 0, 0, 1242, 2208 }, 1920, 1080 },
		{ 1654, 1240, false, 2688, 1242, 4 / 3.0, 0.5, 0.5, { 516, 0, 1656, 1242 }, 1654, 1240 },
	};
	struct r_rect from, to;
	uint8_t plane[12 * 20], *p = plane;

	for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		typeof(&cases[0]) c = &cases[i];

		CHECK(r_place(c->sw, c->sh, c->quarter, c->w, c->h, c->aspect, c->cx, c->cy, &from, &to), "place %u: the whole surface", i);
		CHECK(memcmp(&to, &c->to, sizeof(to)) == 0, "place %u: to %ux%u at %u,%u", i, to.w, to.h, to.x, to.y);
		CHECK(from.w == c->fw && from.h == c->fh && from.x == (c->sw - from.w) / 4 * 2 && from.y == (c->sh - from.h) / 4 * 2,
		    "place %u: from %ux%u at %u,%u", i, from.w, from.h, from.x, from.y);
		double across = (double)to.w / (c->quarter ? from.h : from.w), down = (double)to.h / (c->quarter ? from.w : from.h);
		CHECK(fabs(across / down - 1) < 0.003, "place %u: stretched %.4f by %.4f", i, across, down);
	}
	CHECK(!r_place(1656, 1242, true, 1242, 1656, 4 / 3.0, 0.5, 0.5, &from, &to), "a surface of the picture's shape is all its");
	memset(plane, 7, sizeof(plane));
	r_around(p, 20, 9, 12, 2, (struct r_rect){ 2, 3, 5, 6 }, 128);
	for (uint32_t i = 0; i < sizeof(plane); i++) {
		uint32_t x = i % 20 / 2, y = i / 20;
		CHECK(plane[i] == (x >= 9 || (x >= 2 && x < 7 && y >= 3 && y < 9) ? 7 : 128), "around: %u,%u is %u", x, y, plane[i]);
	}
}

int
main(int argc, char **argv)
{
	static const struct { const char *name; void (*run)(void); } scenarios[] = {
		{ "frames_taken", scenario_frames_taken },
		{ "odd_frames", scenario_odd_frames },
		{ "still_in_pieces", scenario_still_in_pieces },
		{ "no_memory", scenario_no_memory },
		{ "merge", scenario_merge },
		{ "quick", scenario_quick },
		{ "turn", scenario_turn },
		{ "place", scenario_place },
	};

	if (argc < 2) {
		for (unsigned i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
			printf("%s\n", scenarios[i].name);
		}
		return 0;
	}
	for (unsigned i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
		if (strcmp(argv[1], scenarios[i].name) == 0) {
			scenarios[i].run();
			printf("camera_isp_test %s: %d checks, %d failed\n", argv[1], checks, failures);
			return failures ? 1 : 0;
		}
	}
	fprintf(stderr, "no scenario %s\n", argv[1]);
	return 2;
}
