/* img_cover.c - TEE Media Player PS3, the picture module (leaf 2.7): mp_image_cover - a thumbnail cut to a card's
   shape for the gallery's tiles (mp_image_more.h).

   The largest centred part of the picture with the card's aspect is taken (the rest falls off, as a phone's gallery
   fills its squares), scaled down to the card's pixels with the module's box filter (img_scale.c: an exact area
   average, the alpha as the colours' weight) - or kept at its own size when it is smaller (a panorama's height: the
   GPU stretches it) - and its corners are rounded: a pixel's alpha times the part of it inside the quarter circle,
   measured with 4 x 4 samples (integers only, as the whole module). The result is a new picture (img_alloc, freed by
   mp_image_free). */
#include <string.h>

#include "img_int.h"

/* the part (of 16) of the pixel (x, y) of a corner square inside the quarter circle of radius r around (r, r): 4 x 4
   samples at the pixel's sixteenths, in units of 1/8 pixel */
static int corner_cover(int x, int y, int r)
{
	const int64_t c = 8 * (int64_t)r, rr = c * c;
	int i, j, n = 0;

	for (j = 0; j < 4; j++)
		for (i = 0; i < 4; i++) {
			const int64_t dx = c - (8 * (int64_t)x + 2 * i + 1), dy = c - (8 * (int64_t)y + 2 * j + 1);

			if (dx <= 0 || dy <= 0 || dx * dx + dy * dy <= rr)
				n++;
		}
	return n;
}

static void round_corners(uint8_t *px, int w, int h, int r)
{
	int x, y;

	if (r > w / 2)
		r = w / 2;
	if (r > h / 2)
		r = h / 2;
	for (y = 0; y < r; y++)
		for (x = 0; x < r; x++) {
			const int k = corner_cover(x, y, r);
			const int xs[4] = { x, w - 1 - x, x, w - 1 - x }, ys[4] = { y, y, h - 1 - y, h - 1 - y };
			int c;

			if (k == 16)
				continue;
			for (c = 0; c < 4; c++) {
				uint8_t *a = px + ((size_t)ys[c] * (size_t)w + (size_t)xs[c]) * 4 + 3;

				*a = (uint8_t)((*a * k + 8) / 16);
			}
		}
}

int mp_image_cover(const mp_image *src, int w, int h, int radius, mp_image *out)
{
	int sw, sh, cw, ch, cx, cy, ow, oh, j;
	uint8_t *px;

	if (!out)
		return -1;
	memset(out, 0, sizeof(*out));
	if (!src || !src->rgba || src->width < 1 || src->height < 1 || w < 1 || h < 1 || w > IMG_MAX_SIDE ||
	    h > IMG_MAX_SIDE)
		return -1;
	sw = src->width;
	sh = src->height;
	/* the part with the aspect w : h (rounded to the nearest pixel, at least one) */
	if ((int64_t)sw * h > (int64_t)sh * w) {
		ch = sh;
		cw = (int)(((int64_t)sh * w + h / 2) / h);
	} else {
		cw = sw;
		ch = (int)(((int64_t)sw * h + w / 2) / w);
	}
	cw = cw < 1 ? 1 : cw > sw ? sw : cw;
	ch = ch < 1 ? 1 : ch > sh ? sh : ch;
	cx = (sw - cw) / 2;
	cy = (sh - ch) / 2;
	if (cw >= w && ch >= h) {
		ow = w;
		oh = h;
	} else {
		ow = cw;
		oh = ch;
	}
	px = (uint8_t *)img_alloc((size_t)ow * (size_t)oh * 4);
	if (!px)
		return -1;
	if (ow == cw && oh == ch) {
		for (j = 0; j < ch; j++)
			memcpy(px + (size_t)j * (size_t)cw * 4, src->rgba + ((size_t)(cy + j) * (size_t)sw + (size_t)cx) * 4,
			       (size_t)cw * 4);
	} else {
		img_scaler *s = img_scaler_new(cw, ch, ow, oh, 4, px);

		if (!s) {
			img_free(px);
			return -1;
		}
		for (j = 0; j < ch; j++)
			img_scaler_row(s, src->rgba + ((size_t)(cy + j) * (size_t)sw + (size_t)cx) * 4);
		j = img_scaler_rows_done(s);
		img_scaler_free(s);
		if (j != oh) {
			img_free(px);
			return -1;
		}
	}
	if (radius > 0)                      /* (the radius in the result's own pixels) */
		round_corners(px, ow, oh, ow == w ? radius : (int)(((int64_t)radius * ow + w / 2) / w));
	out->width = ow;
	out->height = oh;
	out->src_width = src->src_width;
	out->src_height = src->src_height;
	out->rgba = px;
	memcpy(out->format, src->format, sizeof(out->format));
	out->format[sizeof(out->format) - 1] = 0;
	return 0;
}
