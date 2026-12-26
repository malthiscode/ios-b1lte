/*
 * A plane of a picture turned (one of the eight ways) and scaled into a rectangle, between the four nearest: the lines of
 * the source that a line of the picture lies between are gathered turned (8 at a time, transposed), then blown up across
 * and blended down, as camera_isp.c's quick preview. way: bit 0 the axes swapped, bit 1 the source's x reversed, bit 2 its y.
 *
 * rot.inc of ios27-s9plus-exynos (danstronics, https://github.com/danstronics/ios27-s9plus-exynos, patches/0003,
 * tools/ios27/camera/rot.inc; MIT License, the Scion contributors), but for its lines, given back after each call here.
 */
#ifndef CAMERA_TURN_H
#define CAMERA_TURN_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

/* (eight pixels of the picture lie between sixteen of the source, all that one table look-up takes) */
#define TURN_SMALLER    1.95
struct r_cols { uint16_t base; uint8_t i0[8], i1[8], w0[8], w1[8]; };
static void
r_columns(struct r_cols *t, uint32_t out, uint32_t in, float from, float len)
{
	for (uint32_t g = 0; g < (out + 7) / 8; g++) {
		uint32_t c[8];
		for (uint32_t k = 0; k < 8; k++) {
			uint32_t x = g * 8 + k < out ? g * 8 + k : out - 1;
			float at = from + (x + 0.5f) * len / out - 0.5f, w;
			c[k] = at < 0 ? 0 : (uint32_t)at;
			c[k] = c[k] > in - 2 ? in - 2 : c[k];
			w = at - c[k];
			t[g].w1[k] = (uint8_t)((w < 0 ? 0 : w > 1 ? 1 : w) * 128 + 0.5f);
			t[g].w0[k] = (uint8_t)(128 - t[g].w1[k]);
		}
		t[g].base = (uint16_t)c[0];
		for (uint32_t k = 0; k < 8; k++) {
			t[g].i0[k] = (uint8_t)(c[k] - c[0]);
			t[g].i1[k] = (uint8_t)(c[k] - c[0] + 1);
		}
	}
}
static inline uint8x8_t
r_across(const uint8_t *line, const struct r_cols *t)
{
	uint8x16_t s = vld1q_u8(line + t->base);
	uint16x8_t v = vmull_u8(vqtbl1_u8(s, vld1_u8(t->i0)), vld1_u8(t->w0));
	return vrshrn_n_u16(vmlal_u8(v, vqtbl1_u8(s, vld1_u8(t->i1)), vld1_u8(t->w1)), 7);
}
/* eight turned lines, from turned line `first' (a multiple of 8), each `tw' long, 'n' planes interleaved in the source and
 * apart here: out[p][line * R_LINE] */
enum { R_LINE = 2304 };
static void
r_gather(uint8_t *out[2], const uint8_t *src, size_t stride, uint32_t w, uint32_t h, int n, int way, uint32_t first)
{
	uint32_t tw = way & 1 ? h : w, th = way & 1 ? w : h, lines = th - first < 8 ? th - first : 8;

	if (!(way & 1)) {
		for (uint32_t l = 0; l < lines; l++) {
			const uint8_t *s = src + (size_t)(way & 4 ? h - 1 - first - l : first + l) * stride;
			for (uint32_t x = 0; x < tw; x++) {
				uint32_t sx = way & 2 ? w - 1 - x : x;
				for (int p = 0; p < n; p++) {
					out[p][l * R_LINE + x] = s[sx * n + p];
				}
			}
		}
		return;
	}
	/* turned line L is the source's column L (or from its end), its x the source's line (or from the last) */
	uint32_t at = way & 2 ? w - first - lines : first;      /* the leftmost of the source's columns wanted */
	uint32_t x = 0;
	if (lines == 8) {
		for (; x + 8 <= tw; x += 8) {
			uint8x8_t v[2][8];
			for (int i = 0; i < 8; i++) {
				const uint8_t *s = src + (size_t)(way & 4 ? h - 1 - x - i : x + i) * stride + (size_t)at * n;
				if (n == 2) {
					uint8x8x2_t two = vld2_u8(s);
					v[0][i] = two.val[0];
					v[1][i] = two.val[1];
				} else {
					v[0][i] = vld1_u8(s);
				}
			}
			for (int p = 0; p < n; p++) {
				uint8x8_t *a = v[p];
				uint8x8x2_t t0 = vtrn_u8(a[0], a[1]), t1 = vtrn_u8(a[2], a[3]), t2 = vtrn_u8(a[4], a[5]), t3 = vtrn_u8(a[6], a[7]);
				uint16x4x2_t u0 = vtrn_u16(vreinterpret_u16_u8(t0.val[0]), vreinterpret_u16_u8(t1.val[0])),
				    u1 = vtrn_u16(vreinterpret_u16_u8(t0.val[1]), vreinterpret_u16_u8(t1.val[1])),
				    u2 = vtrn_u16(vreinterpret_u16_u8(t2.val[0]), vreinterpret_u16_u8(t3.val[0])),
				    u3 = vtrn_u16(vreinterpret_u16_u8(t2.val[1]), vreinterpret_u16_u8(t3.val[1]));
				uint32x2x2_t z0 = vtrn_u32(vreinterpret_u32_u16(u0.val[0]), vreinterpret_u32_u16(u2.val[0])),
				    z1 = vtrn_u32(vreinterpret_u32_u16(u1.val[0]), vreinterpret_u32_u16(u3.val[0])),
				    z2 = vtrn_u32(vreinterpret_u32_u16(u0.val[1]), vreinterpret_u32_u16(u2.val[1])),
				    z3 = vtrn_u32(vreinterpret_u32_u16(u1.val[1]), vreinterpret_u32_u16(u3.val[1]));
				uint32x2_t c[8] = { z0.val[0], z1.val[0], z2.val[0], z3.val[0], z0.val[1], z1.val[1], z2.val[1], z3.val[1] };
				for (int l = 0; l < 8; l++) {
					vst1_u8(out[p] + (way & 2 ? 7 - l : l) * R_LINE + x, vreinterpret_u8_u32(c[l]));
				}
			}
		}
	}
	for (; x < tw; x++) {
		const uint8_t *s = src + (size_t)(way & 4 ? h - 1 - x : x) * stride;
		for (uint32_t l = 0; l < lines; l++) {
			uint32_t sx = way & 2 ? w - 1 - first - l : first + l;
			for (int p = 0; p < n; p++) {
				out[p][l * R_LINE + x] = s[sx * n + p];
			}
		}
	}
}
struct r_plane {
	const uint8_t *src;
	size_t sstride;
	uint32_t w, h;          /* the source, at most R_LINE - 64 each way */
	uint8_t *dst;
	size_t dstride;
	uint32_t dw, dh;        /* the rectangle: the source's part scaled down by less than TURN_SMALLER */
	int n, way;             /* bytes a pixel (1, or 2 interleaved) */
	float sx, sy, sw, sh;   /* the part of the source shown */
};


/* lines from to to of the picture; false: no memory, nothing drawn */
static bool
r_rows(const struct r_plane *p, uint32_t from, uint32_t to)
{
	uint32_t tw = p->way & 1 ? p->h : p->w, th = p->way & 1 ? p->w : p->h, groups = (p->dw + 7) / 8;
	struct r_cols *t = malloc(sizeof(*t) * (R_LINE / 8));
	uint8_t *block = malloc(2 * 2 * 8 * R_LINE), *line = malloc(3 * (2 * R_LINE + 64));
	int64_t held[2] = { -1, -1 }, have[2] = { -1, -1 };

	if (t == NULL || block == NULL || line == NULL) {
		free(t), free(block), free(line);
		return false;
	}
	/* the part along the turned axes */
	float ax = p->way & 2 ? p->w - p->sx - p->sw : p->sx, ay = p->way & 4 ? p->h - p->sy - p->sh : p->sy;
	float fx = p->way & 1 ? ay : ax, lx = p->way & 1 ? p->sh : p->sw, fy = p->way & 1 ? ax : ay, ly = p->way & 1 ? p->sw : p->sh;

	r_columns(t, p->dw, tw, fx, lx);
	for (uint32_t y = from; y < to; y++) {
		float at = fy + (y + 0.5f) * ly / p->dh - 0.5f, f;
		uint32_t c = at < 0 ? 0 : (uint32_t)at, bytes = p->dw * p->n;
		uint8_t *L[2] = { line, line + 2 * R_LINE + 64 }, *o = line + 2 * (2 * R_LINE + 64);

		c = c > th - 2 ? th - 2 : c;
		f = at - c;
		uint32_t w = (uint32_t)((f < 0 ? 0 : f > 1 ? 1 : f) * 128 + 0.5f);
		for (uint32_t e = c; e <= c + 1; e++) {
			uint32_t b = e / 8, slot = b & 1;
			uint8_t *out[2] = { block + slot * 2 * 8 * R_LINE, block + (slot * 2 + 1) * 8 * R_LINE };

			if (held[e & 1] == e) {
				continue;
			}
			if (have[slot] != b) {
				r_gather(out, p->src, p->sstride, p->w, p->h, p->n, p->way, b * 8);
				have[slot] = b;
			}
			for (uint32_t g = 0; g < groups; g++) {
				if (p->n == 2) {
					uint8x8x2_t two = { { r_across(out[0] + (e & 7) * R_LINE, &t[g]), r_across(out[1] + (e & 7) * R_LINE, &t[g]) } };
					vst2_u8(L[e & 1] + 16 * g, two);
				} else {
					vst1_u8(L[e & 1] + 8 * g, r_across(out[0] + (e & 7) * R_LINE, &t[g]));
				}
			}
			held[e & 1] = e;
		}
		uint8x8_t w1 = vdup_n_u8((uint8_t)w), w0 = vdup_n_u8((uint8_t)(128 - w));
		const uint8_t *a = L[c & 1], *b = L[(c + 1) & 1];

		for (uint32_t x = 0; x < bytes; x += 16) {
			uint8x16_t m = vld1q_u8(a + x), q = vld1q_u8(b + x);
			vst1q_u8(o + x, vcombine_u8(vrshrn_n_u16(vmlal_u8(vmull_u8(vget_low_u8(m), w0), vget_low_u8(q), w1), 7),
			    vrshrn_n_u16(vmlal_u8(vmull_u8(vget_high_u8(m), w0), vget_high_u8(q), w1), 7)));
		}
		memcpy(p->dst + (size_t)y * p->dstride, o, bytes);
	}
	free(t), free(block), free(line);
	return true;
}

struct r_rect {
	uint32_t x, y, w, h;
};

/* one axis: a picture LENGTH long about AT of a surface of SIZE, moved inside, or its middle when it is longer; even numbers */
static void
r_axis(double length, double at, uint32_t size, uint32_t in, uint32_t *to, uint32_t *to_len, uint32_t *from, uint32_t *from_len)
{
	uint32_t whole = (uint32_t)(length / 2 + 0.5) * 2;

	if (whole >= size) {
		*to = 0;
		*to_len = size;
		*from_len = (uint32_t)(in * (size / length) / 2 + 0.5) * 2;
		*from_len = *from_len > in ? in : *from_len;
		*from = (in - *from_len) / 4 * 2;
	} else {
		double start = at * size - whole / 2.0, most = size - whole;

		*to = (uint32_t)((start < 0 ? 0 : start > most ? most : start) / 2) * 2;
		*to_len = whole;
		*from = 0;
		*from_len = in;
	}
}

/*
 * Where a picture of SW x SH (even), a quarter turned or not, goes on a surface of W x H of another shape, its own shape
 * kept: it fills the frame that ASPECT and the centre (CX, CY) give, and goes on around it as far as it reaches. They
 * are CMCapture's primary capture rect: the longer side over the shorter one, the centre along the longer and the
 * shorter side, 0 to 1; anything else is the picture's own shape in the middle. False: the shapes are the same.
 */
static bool
r_place(uint32_t sw, uint32_t sh, bool quarter, uint32_t w, uint32_t h, double aspect, double cx, double cy, struct r_rect *from,
    struct r_rect *to)
{
	double pw = quarter ? sh : sw, ph = quarter ? sw : sh, same = pw * h / (ph * w), fw = w, fh, scale;

	if (same > 0.99 && same < 1.01) {
		return false;
	}
	if (!(aspect >= 0.2 && aspect <= 5 && cx >= 0 && cx <= 1 && cy >= 0 && cy <= 1)) {
		aspect = pw > ph ? pw / ph : ph / pw;
		cx = cy = 0.5;
	} else if (aspect < 1) {        /* (told in the upright picture's terms) */
		double c = cx;

		aspect = 1 / aspect, cx = cy, cy = c;
	}
	fh = h > w ? fw * aspect : fw / aspect;
	if (fh > h) {
		fw *= h / fh;
		fh = h;
	}
	scale = fw / pw > fh / ph ? fw / pw : fh / ph;
	r_axis(pw * scale, h > w ? cy : cx, w, (uint32_t)pw, &to->x, &to->w, quarter ? &from->y : &from->x, quarter ? &from->h : &from->w);
	r_axis(ph * scale, h > w ? cx : cy, h, (uint32_t)ph, &to->y, &to->h, quarter ? &from->x : &from->y, quarter ? &from->w : &from->h);
	return true;
}

/* what of a plane of W x H, N bytes a pixel, is outside of the rectangle: VALUE */
static void
r_around(uint8_t *plane, size_t stride, uint32_t w, uint32_t h, int n, struct r_rect in, uint8_t value)
{
	for (uint32_t y = 0; y < h; y++, plane += stride) {
		if (y < in.y || y >= in.y + in.h) {
			memset(plane, value, (size_t)w * n);
		} else {
			memset(plane, value, (size_t)in.x * n);
			memset(plane + (size_t)(in.x + in.w) * n, value, (size_t)(w - in.x - in.w) * n);
		}
	}
}
#endif
