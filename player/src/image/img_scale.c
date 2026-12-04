/* img_scale.c - TEE Media Player PS3, the picture module: the box filter, the fit and the EXIF orientation.

   The box filter is an area average in integers. On a line of the picture a source pixel is dw units long and an
   output pixel sw units, so output pixel x covers [x sw, (x + 1) sw) and source pixel i [i dw, (i + 1) dw); a source
   pixel's weight in an output pixel is their overlap / sw, kept as 16-bit fixed point. The weights of one output
   pixel are rounded cumulatively (each the difference of the rounded running sums) so that they add up to exactly
   65536 - nothing is lost or gained, a flat area stays exactly flat. The same down the columns. A source row is
   summed across first (32 bits: at most 255 x 65536), then added into the rows being summed (64 bits, at most
   255 x 2^32); an output pixel is (sum + 2^31) >> 32 - no division, no floating point, the same result on every
   platform. The rows arrive top to bottom and are let go at once: a decoder hands them over as it makes them, so a
   picture never exists at full size in RGBA.

   Pictures with alpha are averaged with the alpha as weight (colour x alpha summed, divided by the summed alpha), so
   that the colour of transparent pixels does not bleed into their visible neighbours; the alpha itself is the plain
   area average. When the size does not change, the rows are only converted to RGBA (the colour of transparent pixels
   kept as the file has it).

   A window (leaf 2.7, the viewer's zoom): only the output pixels of a rectangle of the scaled picture are made and
   stored (out is the window's size). A source row that falls on no output row of the window is not summed at all,
   and img_scaler_window_done tells the decoder when the rest of the picture is not needed; a window's pixels are the
   same as those of the whole picture scaled (the same taps, weights and rounding). */
#include <string.h>

#include "img_int.h"

#define ONE  65536u                      /* a weight of 1 */

struct img_scaler {
	int sw, sh, dw, dh, comp;
	int wx, wy, ww, wh;                  /* the window of the output made: columns wx .. wx + ww - 1, rows wy .. */
	int ch;                              /* the sums kept per output pixel: comp (with alpha: alpha first) */
	int identity;                        /* the same size: rows only converted */
	uint8_t *out;                        /* ww x wh RGBA */
	int j;                               /* source rows taken */
	int y;                               /* the output row being summed */
	uint64_t *acc0, *acc1;               /* ww x ch: the output row y, and y + 1 */
	uint32_t *hrow;                      /* ww x ch: the sums across of the current source row */
	int32_t *hx0, *hn, *hoff;            /* ww: an output pixel's first source column, its taps, its first weight */
	uint32_t *hw;                        /* the weights across */
	int32_t *vy;                         /* sh: the output row a source row begins in */
	uint32_t *vwa, *vwb;                 /* sh: its weight there and in the next row (0: none) */
	int32_t *vlast;                      /* dh: an output row's last source row */
};

/* the weights across of ww output pixels: at most two taps a source pixel (sw + dw in all), and at most
   (sw - 1) / dw + 2 an output pixel */
static size_t taps_bound(int sw, int dw, int ww)
{
	const size_t all = (size_t)sw + (size_t)dw, each = (size_t)ww * ((size_t)(sw - 1) / (size_t)dw + 2);

	return each < all ? each : all;
}

/* the one block behind a scaler: the struct and its arrays (uint64 ones first, for their alignment) */
static size_t block_bytes(int sw, int sh, int dw, int dh, int comp, int ww, int identity)
{
	size_t n = (sizeof(img_scaler) + 15) & ~(size_t)15;

	if (identity)
		return n;
	n += 2 * (size_t)ww * (size_t)comp * sizeof(uint64_t);         /* acc0, acc1 */
	n += (size_t)ww * (size_t)comp * sizeof(uint32_t);             /* hrow */
	n += 3 * (size_t)ww * sizeof(int32_t);                         /* hx0, hn, hoff */
	n += taps_bound(sw, dw, ww) * sizeof(uint32_t);                /* hw */
	n += 3 * (size_t)sh * sizeof(int32_t);                         /* vy, vwa, vwb */
	n += (size_t)dh * sizeof(int32_t);                             /* vlast */
	return n;
}

int64_t img_scaler_bytes(int sw, int sh, int dw, int dh, int comp)
{
	return img_mem_footprint(block_bytes(sw, sh, dw, dh, comp, dw, sw == dw && sh == dh));
}

int64_t img_scaler_win_bytes(int sw, int sh, int dw, int dh, int comp, int ww)
{
	return img_mem_footprint(block_bytes(sw, sh, dw, dh, comp, ww < dw ? ww : dw, sw == dw && sh == dh));
}

/* output pixel (row) x of a line of s source pixels made d long covers the source pixels first .. last */
static void span(int x, int s, int d, int *first, int *last)
{
	*first = (int)((int64_t)x * s / d);
	*last = (int)(((int64_t)(x + 1) * s - 1) / d);
}

/* the weight of source pixel i in output pixel x, given the running sum of the overlaps before it (cum, updated)
   and the rounded running weight (prev, updated): the weights of one output pixel add up to exactly ONE */
static uint32_t weight(int x, int i, int s, int d, int64_t *cum, uint32_t *prev)
{
	const int64_t a = (int64_t)x * s, b = (int64_t)(x + 1) * s;
	const int64_t lo = (int64_t)i * d > a ? (int64_t)i * d : a;
	const int64_t hi = (int64_t)(i + 1) * d < b ? (int64_t)(i + 1) * d : b;
	uint32_t now, w;

	*cum += hi - lo;
	now = (uint32_t)((*cum * ONE + s / 2) / s);
	w = now - *prev;
	*prev = now;
	return w;
}

img_scaler *img_scaler_new(int sw, int sh, int dw, int dh, int comp, uint8_t *out)
{
	return img_scaler_new_win(sw, sh, dw, dh, comp, out, 0, 0, dw, dh);
}

img_scaler *img_scaler_new_win(int sw, int sh, int dw, int dh, int comp, uint8_t *out, int wx, int wy, int ww, int wh)
{
	const int identity = sw == dw && sh == dh;
	img_scaler *s;
	uint8_t *p;
	int x, y, i, off;

	if (sw < 1 || sh < 1 || dw < 1 || dh < 1 || dw > sw || dh > sh || sw > IMG_MAX_SIDE || sh > IMG_MAX_SIDE ||
	    comp < 1 || comp > 4 || !out || wx < 0 || wy < 0 || ww < 1 || wh < 1 || wx + ww > dw || wy + wh > dh)
		return NULL;
	p = (uint8_t *)img_alloc(block_bytes(sw, sh, dw, dh, comp, ww, identity));
	if (!p)
		return NULL;
	s = (img_scaler *)p;
	memset(s, 0, sizeof(*s));
	s->sw = sw;
	s->sh = sh;
	s->dw = dw;
	s->dh = dh;
	s->wx = wx;
	s->wy = wy;
	s->ww = ww;
	s->wh = wh;
	s->comp = comp;
	s->ch = comp;
	s->identity = identity;
	s->out = out;
	if (identity)
		return s;
	p += (sizeof(img_scaler) + 15) & ~(size_t)15;
	s->acc0 = (uint64_t *)p;            p += (size_t)ww * comp * sizeof(uint64_t);
	s->acc1 = (uint64_t *)p;            p += (size_t)ww * comp * sizeof(uint64_t);
	s->hrow = (uint32_t *)p;            p += (size_t)ww * comp * sizeof(uint32_t);
	s->hx0 = (int32_t *)p;              p += (size_t)ww * sizeof(int32_t);
	s->hn = (int32_t *)p;               p += (size_t)ww * sizeof(int32_t);
	s->hoff = (int32_t *)p;             p += (size_t)ww * sizeof(int32_t);
	s->hw = (uint32_t *)p;              p += taps_bound(sw, dw, ww) * sizeof(uint32_t);
	s->vy = (int32_t *)p;               p += (size_t)sh * sizeof(int32_t);
	s->vwa = (uint32_t *)p;             p += (size_t)sh * sizeof(uint32_t);
	s->vwb = (uint32_t *)p;             p += (size_t)sh * sizeof(uint32_t);
	s->vlast = (int32_t *)p;
	memset(s->acc0, 0, 2 * (size_t)ww * comp * sizeof(uint64_t));

	/* across: the window's output pixels' taps */
	off = 0;
	for (x = 0; x < ww; x++) {
		int64_t cum = 0;
		uint32_t prev = 0;
		int first, last;

		span(wx + x, sw, dw, &first, &last);
		s->hx0[x] = first;
		s->hn[x] = last - first + 1;
		s->hoff[x] = off;
		for (i = first; i <= last; i++)
			s->hw[off++] = weight(wx + x, i, sw, dw, &cum, &prev);
	}
	/* down: every source row's output row(s) - a row on the border of two output rows has a weight in both */
	for (y = 0; y < sh; y++) {
		s->vy[y] = -1;
		s->vwa[y] = s->vwb[y] = 0;
	}
	for (y = 0; y < dh; y++) {
		int64_t cum = 0;
		uint32_t prev = 0;
		int first, last;

		span(y, sh, dh, &first, &last);
		for (i = first; i <= last; i++) {
			const uint32_t w = weight(y, i, sh, dh, &cum, &prev);

			if (s->vy[i] < 0) {
				s->vy[i] = y;
				s->vwa[i] = w;
			} else {
				s->vwb[i] = w;
			}
		}
		s->vlast[y] = last;
	}
	return s;
}

void img_scaler_free(img_scaler *s)
{
	img_free(s);
}

int img_scaler_rows_done(const img_scaler *s)
{
	return s->identity ? s->j : s->y;
}

int img_scaler_window_done(const img_scaler *s)
{
	return (s->identity ? s->j : s->y) >= s->wy + s->wh;
}

int img_scaler_wants(const img_scaler *s)
{
	const int j = s->j;

	if (j >= s->sh)
		return 0;
	if (s->identity)
		return j >= s->wy && j < s->wy + s->wh;
	return (s->y >= s->wy && s->y < s->wy + s->wh) ||
	       (s->vwb[j] && s->y + 1 >= s->wy && s->y + 1 < s->wy + s->wh);
}

/* the window's part of a source row (identity: the window's columns) made RGBA */
static void convert_row(const img_scaler *s, const uint8_t *src, uint8_t *d)
{
	const int n = s->ww;
	int x;

	src += (size_t)s->wx * (size_t)s->comp;
	switch (s->comp) {
	case 1:
		for (x = 0; x < n; x++, d += 4) {
			d[0] = d[1] = d[2] = src[x];
			d[3] = 255;
		}
		break;
	case 2:
		for (x = 0; x < n; x++, d += 4, src += 2) {
			d[0] = d[1] = d[2] = src[0];
			d[3] = src[1];
		}
		break;
	case 3:
		for (x = 0; x < n; x++, d += 4, src += 3) {
			d[0] = src[0];
			d[1] = src[1];
			d[2] = src[2];
			d[3] = 255;
		}
		break;
	default:
		memcpy(d, src, (size_t)n * 4);
		break;
	}
}

/* the sums across of one source row into hrow (with alpha: alpha, then colour x alpha) */
static void across(img_scaler *s, const uint8_t *row)
{
	const int dw = s->ww;
	uint32_t *h = s->hrow;
	int x, k;

	switch (s->comp) {
	case 1:
		for (x = 0; x < dw; x++) {
			const uint8_t *p = row + s->hx0[x];
			const uint32_t *w = s->hw + s->hoff[x];
			uint32_t v = 0;

			for (k = 0; k < s->hn[x]; k++)
				v += w[k] * p[k];
			h[x] = v;
		}
		break;
	case 3:
		for (x = 0; x < dw; x++, h += 3) {
			const uint8_t *p = row + 3 * s->hx0[x];
			const uint32_t *w = s->hw + s->hoff[x];
			uint32_t r = 0, g = 0, b = 0;

			for (k = 0; k < s->hn[x]; k++, p += 3) {
				r += w[k] * p[0];
				g += w[k] * p[1];
				b += w[k] * p[2];
			}
			h[0] = r;
			h[1] = g;
			h[2] = b;
		}
		break;
	case 2:
		for (x = 0; x < dw; x++, h += 2) {
			const uint8_t *p = row + 2 * s->hx0[x];
			const uint32_t *w = s->hw + s->hoff[x];
			uint32_t a = 0, c = 0;

			for (k = 0; k < s->hn[x]; k++, p += 2) {
				const uint32_t wa = w[k] * p[1];

				a += wa;
				c += wa * p[0];
			}
			h[0] = a;
			h[1] = c;
		}
		break;
	default:
		for (x = 0; x < dw; x++, h += 4) {
			const uint8_t *p = row + 4 * s->hx0[x];
			const uint32_t *w = s->hw + s->hoff[x];
			uint32_t a = 0, r = 0, g = 0, b = 0;

			for (k = 0; k < s->hn[x]; k++, p += 4) {
				const uint32_t wa = w[k] * p[3];

				a += wa;
				r += wa * p[0];
				g += wa * p[1];
				b += wa * p[2];
			}
			h[0] = a;
			h[1] = r;
			h[2] = g;
			h[3] = b;
		}
		break;
	}
}

static void add_into(uint64_t *acc, const uint32_t *h, uint32_t w, int n)
{
	int i;

	for (i = 0; i < n; i++)
		acc[i] += (uint64_t)w * h[i];
}

#define HALF ((uint64_t)1 << 31)

static uint8_t quot(uint64_t c, uint64_t a)          /* the alpha-weighted colour, rounded */
{
	const uint64_t q = a ? (c + a / 2) / a : 0;

	return (uint8_t)(q > 255 ? 255 : q);
}

static void emit(img_scaler *s, const uint64_t *acc)
{
	uint8_t *d = s->out + (size_t)(s->y - s->wy) * s->ww * 4;
	const int n = s->ww;
	int x;

	switch (s->comp) {
	case 1:
		for (x = 0; x < n; x++, d += 4) {
			d[0] = d[1] = d[2] = (uint8_t)((acc[x] + HALF) >> 32);
			d[3] = 255;
		}
		break;
	case 3:
		for (x = 0; x < n; x++, d += 4, acc += 3) {
			d[0] = (uint8_t)((acc[0] + HALF) >> 32);
			d[1] = (uint8_t)((acc[1] + HALF) >> 32);
			d[2] = (uint8_t)((acc[2] + HALF) >> 32);
			d[3] = 255;
		}
		break;
	case 2:
		for (x = 0; x < n; x++, d += 4, acc += 2) {
			d[0] = d[1] = d[2] = quot(acc[1], acc[0]);
			d[3] = (uint8_t)((acc[0] + HALF) >> 32);
		}
		break;
	default:
		for (x = 0; x < n; x++, d += 4, acc += 4) {
			d[0] = quot(acc[1], acc[0]);
			d[1] = quot(acc[2], acc[0]);
			d[2] = quot(acc[3], acc[0]);
			d[3] = (uint8_t)((acc[0] + HALF) >> 32);
		}
		break;
	}
}

void img_scaler_row(img_scaler *s, const uint8_t *row)
{
	const int n = s->ww * s->ch;
	int j, in0, in1;

	if (s->j >= s->sh)
		return;
	if (s->identity) {
		if (s->j >= s->wy && s->j < s->wy + s->wh && row)
			convert_row(s, row, s->out + (size_t)(s->j - s->wy) * s->ww * 4);
		s->j++;
		return;
	}
	j = s->j++;
	/* (a row on no output row of the window - row may be NULL then - is only counted) */
	in0 = s->y >= s->wy && s->y < s->wy + s->wh;
	in1 = s->vwb[j] && s->y + 1 >= s->wy && s->y + 1 < s->wy + s->wh;
	if ((in0 || in1) && row) {
		across(s, row);
		if (in0)
			add_into(s->acc0, s->hrow, s->vwa[j], n);
		if (in1)
			add_into(s->acc1, s->hrow, s->vwb[j], n);
	}
	if (j == s->vlast[s->y]) {
		uint64_t *t = s->acc0;

		if (in0)
			emit(s, s->acc0);
		s->acc0 = s->acc1;
		s->acc1 = t;
		memset(s->acc1, 0, (size_t)n * sizeof(uint64_t));
		s->y++;
	}
}

/* ---- the fit ---------------------------------------------------------------------------------------------------- */

void img_fit(int w, int h, int max_w, int max_h, int *ow, int *oh)
{
	int64_t tw, th;

	if (max_w < 1)
		max_w = 1;
	if (max_h < 1)
		max_h = 1;
	if (w <= max_w && h <= max_h) {
		*ow = w;
		*oh = h;
		return;
	}
	if ((int64_t)w * max_h >= (int64_t)h * max_w) {  /* wider than the box: its width limits */
		tw = max_w;
		th = ((int64_t)h * max_w * 2 + w) / (2 * (int64_t)w);
	} else {
		th = max_h;
		tw = ((int64_t)w * max_h * 2 + h) / (2 * (int64_t)h);
	}
	*ow = (int)(tw < 1 ? 1 : tw > w ? w : tw);
	*oh = (int)(th < 1 ? 1 : th > h ? h : th);
}

/* ---- the orientation ----------------------------------------------------------------------------------------- */

static void px_swap(uint8_t *a, uint8_t *b)
{
	uint8_t t[4];

	memcpy(t, a, 4);
	memcpy(a, b, 4);
	memcpy(b, t, 4);
}

uint8_t *img_orient(uint8_t *rgba, int w, int h, int o, int *ow, int *oh)
{
	const size_t stride = (size_t)w * 4;
	uint8_t *d;
	int x, y;

	*ow = w;
	*oh = h;
	if (o < 2 || o > 8)
		return rgba;
	if (o == 2 || o == 3) {              /* each row mirrored (3: and the rows turned over) */
		for (y = 0; y < h; y++) {
			uint8_t *r = rgba + (size_t)y * stride;

			for (x = 0; x < w / 2; x++)
				px_swap(r + 4 * x, r + 4 * (w - 1 - x));
		}
	}
	if (o == 3 || o == 4) {              /* the rows turned over */
		for (y = 0; y < h / 2; y++) {
			uint8_t *a = rgba + (size_t)y * stride, *b = rgba + (size_t)(h - 1 - y) * stride;

			for (x = 0; x < w; x++)
				px_swap(a + 4 * x, b + 4 * x);
		}
	}
	if (o <= 4)
		return rgba;
	/* 5 - 8: rows become columns; the result is h wide and w high. Stored pixel (x, y) goes to
	   5 (transpose) (y, x); 6 (90 clockwise) (h-1-y, x); 7 (transverse) (h-1-y, w-1-x); 8 (90 anticlockwise)
	   (y, w-1-x). */
	d = (uint8_t *)img_alloc(stride * (size_t)h);
	if (!d)
		return NULL;
	for (y = 0; y < h; y++) {
		const uint8_t *src = rgba + (size_t)y * stride;
		const int X = (o == 5 || o == 8) ? y : h - 1 - y;

		for (x = 0; x < w; x++) {
			const int Y = (o == 5 || o == 6) ? x : w - 1 - x;

			memcpy(d + ((size_t)Y * h + X) * 4, src + 4 * x, 4);
		}
	}
	img_free(rgba);
	*ow = h;
	*oh = w;
	return d;
}
