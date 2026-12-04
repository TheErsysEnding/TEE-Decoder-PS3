/* img_decode.c - TEE Media Player PS3, the picture module's decoders: stb_image v2.34 (player/third_party, public
   domain / MIT; the pinned header that build_libs.sh checks by its sha256) compiled into this file, unchanged.

   Why its own copy instead of libstbimage.a: every allocation of stb_image must go through img_mem.c (big blocks
   from mp_big_alloc, so that a picture's memory goes back to the system when it is done - the PS3's heap never gives
   memory back), and the JPEG path needs stb_image's decoder state: after the entropy decoding the colour conversion
   runs row by row (stb_image's own loop, copied below from load_jpeg_image) straight into the scaler, so that a JPEG
   never exists as a full-size RGB picture - only its component planes (1.5 bytes a pixel for 4:2:0). The library's
   functions are static here (STB_IMAGE_STATIC); libstbimage.a stays linked but unused.

   PNG, BMP and GIF are decoded whole by stb_image with the file's own channel count (gray 1, gray + alpha 2, RGB 3,
   RGBA 4 - never more bytes than the picture has), then handed to the scaler row by row. The file comes through the
   module's reader (img_read.c) as stb_image's I/O callbacks.

   Leaf 2.7: a window (img_decode_win) - the scaler makes only its part, rows the window does not need are neither
   colour-converted nor summed, and the rows below it are not converted at all. The hold (mp_image_hold): the reader
   of a decode feeds stb_image what ends it at once - a JPEG "FF 00" pairs (all-ones bits, which no Huffman table
   codes: the entropy decoding fails at its next symbol; never an endless 0xFF run, which stb_image's marker search
   would read forever) and the file's end, the others the file's end (every chunk / block loop stops there) - and the
   row loops stop; stb_image's work in memory (a PNG's inflate) ends at its next allocation, which img_mem.c refuses
   while the hold is on. */
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "img_int.h"

/* the player's configuration of the single-file libraries first (no stdio, no SIMD, JPEG / PNG / BMP / GIF, at most
   16384 pixels a side), then this file's: no thread-local variables and no failure strings (nothing shared between
   threads decoding at once), no assert (a broken file must never stop the program - stb_image checks its input) */
#include "tp_config.h"
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_THREAD_LOCALS
#define STBI_NO_FAILURE_STRINGS
#define STBI_ASSERT(x) ((void)sizeof(x))
#define STBI_MALLOC(sz) img_alloc(sz)
#define STBI_REALLOC_SIZED(p, oldsz, newsz) img_realloc(p, newsz)
#define STBI_FREE(p) img_free(p)
/* stb_image's functions this module does not call are static and unused: not a warning in this file (for all of
   it - GCC reports the ones only declared at the file's end); and without failure strings one of its error calls is
   a statement without effect */
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-value"
#include "stb_image.h"
#pragma GCC diagnostic pop

#define SLACK (64 * 1024)                /* small blocks a decode makes besides the ones counted */

/* the hold reached the reader: from now on stb_image gets what ends it (see the top) */
static int held_now(img_reader *r)
{
	if (!r->aborted && r->abortable && img_held())
		r->aborted = 1;
	return r->aborted;
}

static int cb_read(void *user, char *data, int size)
{
	img_reader *r = (img_reader *)user;
	const int64_t at = img_rd_tell(r);
	int n, k;

	if (size <= 0)
		return 0;
	if (held_now(r)) {
		if (r->abortable != IMG_ABORT_JPEG)
			return 0;
		for (k = 0; k < size; k++, r->fill_at++)
			data[k] = (char)(r->fill_at & 1u ? 0x00 : 0xFF);
		return size;
	}
	n = img_rd_read(r, data, size);
	for (k = 0; k < r->patch_len; k++)
		if (r->patch_at + k >= at && r->patch_at + k < at + n)
			data[r->patch_at + k - at] = (char)r->patch[k];
	return n;
}

static void cb_skip(void *user, int n)
{
	img_reader *r = (img_reader *)user;

	if (!held_now(r))
		img_rd_seek(r, img_rd_tell(r) + n);
}

static int cb_eof(void *user)
{
	img_reader *r = (img_reader *)user;

	return held_now(r) || img_rd_eof(r);
}

static void start(stbi__context *s, img_reader *r)
{
	stbi_io_callbacks c;

	c.read = cb_read;
	c.skip = cb_skip;
	c.eof = cb_eof;
	img_rd_seek(r, 0);
	stbi__start_callbacks(s, &c, r);
}

int img_stb_info(img_reader *r, int fmt, int *w, int *h, int *comp, int *is16)
{
	stbi__context s;
	stbi_info_res res;
	int ok = 0;

	memset(&res, 0, sizeof(res));
	start(&s, r);
	switch (fmt) {
	case IMG_JPEG: ok = stbi__jpeg_info(&s, &res); break;
	case IMG_PNG: ok = stbi__png_info(&s, &res); break;
	case IMG_GIF: ok = stbi__gif_info(&s, &res); break;
	case IMG_BMP: ok = stbi__bmp_info(&s, &res); break;
	default: break;
	}
	if (ok && fmt == IMG_BMP && res.y < 0 && res.y != INT_MIN)
		res.y = -res.y;                  /* (rows top-down: stb_image's info leaves the height negative) */
	if (!ok || res.x <= 0 || res.y <= 0)
		return 0;
	*w = res.x;
	*h = res.y;
	*comp = res.comp;
	*is16 = res.is_16_bit;
	return 1;
}

/* ---- the reasons ------------------------------------------------------------------------------------------------- */

static uint8_t *failed(img_reader *r, int64_t fails_before, char *err, int errlen)
{
	int64_t fails;

	img_mem_stats(NULL, NULL, &fails);
	if (r->aborted || img_held())
		img_fail(err, errlen, IMG_ABORTED);
	else if (r->err)
		img_fail(err, errlen, "Datei kann nicht gelesen werden");
	else if (fails != fails_before)
		img_fail(err, errlen, "zu wenig Speicher");
	else
		img_fail(err, errlen, "Bild ist beschädigt");
	return NULL;
}

/* ---- JPEG, row by row ---------------------------------------------------------------------------------------------- */

/* chroma halved across (4:2:2): stb_image's stbi__resample_row_h_2 with its last pair corrected - stb_image weights
   the second-to-last pixel 3:1 towards the wrong neighbour (input[w-2]); libjpeg's h2v1 fancy upsampling (and the
   centred chroma of JFIF) gives 3 x input[w-1] + input[w-2] */
static stbi_uc *resample_row_h_2(stbi_uc *out, stbi_uc *in_near, stbi_uc *in_far, int w, int hs)
{
	stbi_uc *input = in_near;
	int i;

	(void)in_far;
	(void)hs;
	if (w == 1) {
		out[0] = out[1] = input[0];
		return out;
	}
	out[0] = input[0];
	out[1] = stbi__div4(input[0] * 3 + input[1] + 2);
	for (i = 1; i < w - 1; ++i) {
		const int n = 3 * input[i] + 2;

		out[i * 2 + 0] = stbi__div4(n + input[i - 1]);
		out[i * 2 + 1] = stbi__div4(n + input[i + 1]);
	}
	out[i * 2 + 0] = stbi__div4(input[w - 1] * 3 + input[w - 2] + 2);
	out[i * 2 + 1] = input[w - 1];
	return out;
}

/* stb_image's load_jpeg_image for req_comp 0 (RGB from 3 or 4 components, gray from 1), its rows handed to the
   scaler instead of being stored: the same code, the same pixels as stbi_load (the tests compare them) but for
   4:2:2's last pixel pair (resample_row_h_2 above) */
static int jpeg_rows(stbi__jpeg *z, img_scaler *sc, stbi_uc *row)
{
	stbi__context *s = z->s;
	const int n = s->img_n >= 3 ? 3 : 1;
	const int is_rgb = s->img_n == 3 && (z->rgb == 3 || (z->app14_color_transform == 0 && !z->jfif));
	const int decode_n = (s->img_n == 3 && n < 3 && !is_rgb) ? 1 : s->img_n;
	stbi__resample res_comp[4];
	stbi_uc *coutput[4] = { NULL, NULL, NULL, NULL };
	unsigned int i, j;
	int k;

	for (k = 0; k < decode_n; ++k) {
		stbi__resample *r = &res_comp[k];

		z->img_comp[k].linebuf = (stbi_uc *)stbi__malloc(s->img_x + 3);
		if (!z->img_comp[k].linebuf)
			return 0;
		r->hs = z->img_h_max / z->img_comp[k].h;
		r->vs = z->img_v_max / z->img_comp[k].v;
		r->ystep = r->vs >> 1;
		r->w_lores = (s->img_x + r->hs - 1) / r->hs;
		r->ypos = 0;
		r->line0 = r->line1 = z->img_comp[k].data;
		if (r->hs == 1 && r->vs == 1)
			r->resample = resample_row_1;
		else if (r->hs == 1 && r->vs == 2)
			r->resample = stbi__resample_row_v_2;
		else if (r->hs == 2 && r->vs == 1)
			r->resample = resample_row_h_2;
		else if (r->hs == 2 && r->vs == 2)
			r->resample = z->resample_row_hv_2_kernel;
		else
			r->resample = stbi__resample_row_generic;
	}
	for (j = 0; j < s->img_y && !img_scaler_window_done(sc); ++j) {
		stbi_uc *out = row;
		const int want = img_scaler_wants(sc);

		if (img_held())
			return 0;
		for (k = 0; k < decode_n; ++k) {
			stbi__resample *r = &res_comp[k];
			const int y_bot = r->ystep >= (r->vs >> 1);

			/* (a row the window does not need: only the resampler's position moves on) */
			if (want)
				coutput[k] = r->resample(z->img_comp[k].linebuf, y_bot ? r->line1 : r->line0,
				                         y_bot ? r->line0 : r->line1, r->w_lores, r->hs);
			if (++r->ystep >= r->vs) {
				r->ystep = 0;
				r->line0 = r->line1;
				if (++r->ypos < z->img_comp[k].y)
					r->line1 += z->img_comp[k].w2;
			}
		}
		if (!want) {
			img_scaler_row(sc, NULL);
			continue;
		}
		if (n >= 3) {
			stbi_uc *y = coutput[0];

			if (s->img_n == 3) {
				if (is_rgb) {
					for (i = 0; i < s->img_x; ++i) {
						out[0] = y[i];
						out[1] = coutput[1][i];
						out[2] = coutput[2][i];
						out[3] = 255;
						out += n;
					}
				} else {
					z->YCbCr_to_RGB_kernel(out, y, coutput[1], coutput[2], s->img_x, n);
				}
			} else if (s->img_n == 4) {
				if (z->app14_color_transform == 0) {             /* CMYK */
					for (i = 0; i < s->img_x; ++i) {
						const stbi_uc m = coutput[3][i];

						out[0] = stbi__blinn_8x8(coutput[0][i], m);
						out[1] = stbi__blinn_8x8(coutput[1][i], m);
						out[2] = stbi__blinn_8x8(coutput[2][i], m);
						out[3] = 255;
						out += n;
					}
				} else if (z->app14_color_transform == 2) {      /* YCCK */
					z->YCbCr_to_RGB_kernel(out, y, coutput[1], coutput[2], s->img_x, n);
					for (i = 0; i < s->img_x; ++i) {
						const stbi_uc m = coutput[3][i];

						out[0] = stbi__blinn_8x8(255 - out[0], m);
						out[1] = stbi__blinn_8x8(255 - out[1], m);
						out[2] = stbi__blinn_8x8(255 - out[2], m);
						out += n;
					}
				} else {                                         /* YCbCr + a fourth channel: ignored */
					z->YCbCr_to_RGB_kernel(out, y, coutput[1], coutput[2], s->img_x, n);
				}
			} else {
				for (i = 0; i < s->img_x; ++i) {
					out[0] = out[1] = out[2] = y[i];
					out[3] = 255;
					out += n;
				}
			}
		} else {
			const stbi_uc *y = coutput[0];

			for (i = 0; i < s->img_x; ++i)
				out[i] = y[i];
		}
		img_scaler_row(sc, row);
	}
	return 1;
}

static uint8_t *decode_jpeg(img_reader *r, const img_hdr *h, const img_win *w, char *err, int errlen)
{
	const size_t npix = (size_t)w->ww * (size_t)w->wh * 4;
	int64_t fails;
	stbi__context s;
	stbi__jpeg *z;
	stbi_uc *row = NULL;
	uint8_t *out = NULL;
	img_scaler *sc = NULL;
	int ok = 0;

	img_mem_stats(NULL, NULL, &fails);
	if (!(z = (stbi__jpeg *)stbi__malloc(sizeof(stbi__jpeg))))
		return failed(r, fails, err, errlen);
	memset(z, 0, sizeof(*z));
	start(&s, r);
	z->s = &s;
	stbi__setup_jpeg(z);
	s.img_n = 0;                         /* (stbi__cleanup_jpeg safe, as load_jpeg_image) */
	if (stbi__decode_jpeg_image(z) && (int)s.img_x == h->w && (int)s.img_y == h->h && s.img_n >= 1) {
		const int n = s.img_n >= 3 ? 3 : 1;

		/* the colour writers store a fourth byte after a pixel even when it has three: + 4 */
		if ((row = (stbi_uc *)img_alloc((size_t)n * s.img_x + 4)) != NULL &&
		    (out = (uint8_t *)img_alloc(npix)) != NULL &&
		    (sc = img_scaler_new_win(h->w, h->h, w->dw, w->dh, n, out, w->wx, w->wy, w->ww, w->wh)) != NULL)
			ok = jpeg_rows(z, sc, row) && img_scaler_window_done(sc);
	}
	stbi__cleanup_jpeg(z);
	img_free(z);
	img_scaler_free(sc);
	img_free(row);
	if (!ok) {
		img_free(out);
		return failed(r, fails, err, errlen);
	}
	return out;
}

/* ---- PNG, BMP, GIF: whole, then scaled ------------------------------------------------------------------------- */

static uint8_t *decode_whole(img_reader *r, const img_hdr *h, const img_win *w, char *err, int errlen)
{
	int64_t fails;
	stbi__context s;
	stbi_uc *data;
	uint8_t *out = NULL;
	img_scaler *sc = NULL;
	int x = 0, y = 0, comp = 0, j, ok = 0;

	img_mem_stats(NULL, NULL, &fails);
	if (h->fmt == IMG_BMP && h->topdown) {
		/* stb_image v2.34 refuses every top-down BMP (its size check compares the negative height unsigned): it is
		   shown the height positive - rows bottom-up - and its picture taken upside down */
		r->patch_at = 22;
		r->patch_len = 4;
		r->patch[0] = (uint8_t)h->h;
		r->patch[1] = (uint8_t)(h->h >> 8);
		r->patch[2] = (uint8_t)(h->h >> 16);
		r->patch[3] = (uint8_t)(h->h >> 24);
	}
	start(&s, r);
	data = stbi__load_and_postprocess_8bit(&s, &x, &y, &comp, 0);
	r->patch_len = 0;
	if (data && x == h->w && y == h->h && comp >= 1 && comp <= 4 &&
	    (out = (uint8_t *)img_alloc((size_t)w->ww * (size_t)w->wh * 4)) != NULL &&
	    (sc = img_scaler_new_win(x, y, w->dw, w->dh, comp, out, w->wx, w->wy, w->ww, w->wh)) != NULL) {
		const size_t stride = (size_t)x * (size_t)comp;

		for (j = 0; j < y && !img_scaler_window_done(sc) && !img_held(); j++)
			img_scaler_row(sc, img_scaler_wants(sc) ? data + (size_t)(h->topdown ? y - 1 - j : j) * stride : NULL);
		ok = img_scaler_window_done(sc) && !img_held();
	}
	img_scaler_free(sc);
	img_free(data);
	if (!ok) {
		img_free(out);
		return failed(r, fails, err, errlen);
	}
	return out;
}

uint8_t *img_decode_win(img_reader *r, const img_hdr *h, const img_win *w, char *err, int errlen)
{
	if (w->dw < 1 || w->dh < 1 || w->dw > h->w || w->dh > h->h || w->wx < 0 || w->wy < 0 || w->ww < 1 || w->wh < 1 ||
	    w->wx > w->dw - w->ww || w->wy > w->dh - w->wh) {
		img_fail(err, errlen, "Bild ist beschädigt");
		return NULL;
	}
	return h->fmt == IMG_JPEG ? decode_jpeg(r, h, w, err, errlen) : decode_whole(r, h, w, err, errlen);
}

uint8_t *img_decode(img_reader *r, const img_hdr *h, int dw, int dh, char *err, int errlen)
{
	img_win w;

	w.dw = w.ww = dw;
	w.dh = w.wh = dh;
	w.wx = w.wy = 0;
	return img_decode_win(r, h, &w, err, errlen);
}

/* ---- the memory a decode needs ----------------------------------------------------------------------------------- */

static int64_t fp(int64_t n)
{
	return n > 0 ? img_mem_footprint((size_t)n) : 0;
}

static int64_t max2(int64_t a, int64_t b)
{
	return a > b ? a : b;
}

static int64_t need_jpeg(const img_hdr *h, const img_win *win)
{
	const int64_t w = h->w, hh = h->h, n = h->comp;
	const int64_t out = fp((int64_t)win->ww * win->wh * 4);
	int64_t planes = 0, coeff = 0, lines = 0, stream, turn;
	int hmax = 1, vmax = 1, i;

	for (i = 0; i < h->ncomp; i++) {
		hmax = h->hs[i] > hmax ? h->hs[i] : hmax;
		vmax = h->vs[i] > vmax ? h->vs[i] : vmax;
	}
	for (i = 0; i < h->ncomp; i++) {
		const int64_t w2 = (w + 8 * hmax - 1) / (8 * hmax) * h->hs[i] * 8;
		const int64_t h2 = (hh + 8 * vmax - 1) / (8 * vmax) * h->vs[i] * 8;

		planes += fp(w2 * h2 + 15);
		if (h->progressive)
			coeff += fp(w2 * h2 * 2 + 15);
		lines += fp(w + 3);
	}
	stream = fp((int64_t)sizeof(stbi__jpeg)) + planes + coeff + lines + fp(n * w + 4) + out +
	         img_scaler_win_bytes(h->w, h->h, win->dw, win->dh, (int)n, win->ww);
	turn = out + (h->orient >= 5 ? out : 0);
	return max2(stream, turn);
}

static int64_t need_png(const img_hdr *h, const img_win *win)
{
	static const int xo[7] = { 0, 4, 0, 2, 0, 1, 0 }, yo[7] = { 0, 0, 4, 0, 2, 0, 1 };
	static const int xs[7] = { 8, 8, 4, 4, 2, 2, 1 }, ys[7] = { 8, 8, 8, 4, 4, 2, 2 };
	const int64_t w = h->w, hh = h->h, depth = h->depth, comp = h->comp;
	const int pal = h->color == 3;
	const int64_t img_n = pal ? 1 : ((h->color & 2) ? 3 : 1) + ((h->color & 4) ? 1 : 0);
	const int64_t bpc = depth == 16 ? 2 : 1;
	const int64_t out_n = pal ? 1 : comp;            /* the channels stb_image's unfiltering makes */
	const int64_t guess = (w * depth + 7) / 8 * hh * img_n + hh;
	const int64_t idata = fp(max2(2 * h->file_size, 4096));
	int64_t raw = guess, zout = guess, grow = 0, create, pass = 0, expand = 0, conv16 = 0, scale, need;
	int p;

	if (h->interlace) {
		raw = 0;
		for (p = 0; p < 7; p++) {
			const int64_t pw = (w - xo[p] + xs[p] - 1) / xs[p], ph = (hh - yo[p] + ys[p] - 1) / ys[p];

			if (pw > 0 && ph > 0) {
				raw += ((img_n * pw * depth + 7) / 8 + 1) * ph;
				pass = max2(pass, fp(pw * ph * out_n * bpc));
			}
		}
		while (zout < raw) {             /* stb_image's zlib buffer doubles from its guess */
			grow = fp(zout);
			zout *= 2;
		}
	}
	create = fp(zout) + fp(w * hh * out_n * bpc) + pass + fp(2 * ((img_n * w * depth + 7) / 8));
	if (pal)                             /* the palette expanded while the index picture and the data still live */
		expand = fp(zout) + fp(w * hh) + fp(w * hh * comp);
	if (bpc == 2)                        /* 16 bits made 8 */
		conv16 = fp(w * hh * comp * 2) + fp(w * hh * comp);
	scale = fp(w * hh * comp) + fp((int64_t)win->ww * win->wh * 4) +
	        img_scaler_win_bytes(h->w, h->h, win->dw, win->dh, (int)comp, win->ww);
	need = max2(idata + fp(zout) + grow, create);
	need = max2(need, expand);
	need = max2(need, conv16);
	return max2(need, scale);
}

int64_t img_need_win(const img_hdr *h, const img_win *win)
{
	const int64_t w = h->w, hh = h->h, out = fp((int64_t)win->ww * win->wh * 4);
	int64_t need;

	switch (h->fmt) {
	case IMG_JPEG:
		need = need_jpeg(h, win);
		break;
	case IMG_PNG:
		need = need_png(h, win);
		break;
	case IMG_GIF:
		need = fp((int64_t)sizeof(stbi__gif)) + fp(4 * w * hh);
		need = max2(need, fp(4 * w * hh) + out + img_scaler_win_bytes(h->w, h->h, win->dw, win->dh, 4, win->ww));
		break;
	default:                             /* BMP */
		need = fp(w * hh * h->comp) + out + img_scaler_win_bytes(h->w, h->h, win->dw, win->dh, h->comp, win->ww);
		break;
	}
	return need + fp(IMG_READ_BLOCK) + SLACK;
}

int64_t img_need_bytes(const img_hdr *h, int dw, int dh)
{
	img_win w;

	w.dw = w.ww = dw;
	w.dh = w.wh = dh;
	w.wx = w.wy = 0;
	return img_need_win(h, &w);
}

/* ---- for the tests --------------------------------------------------------------------------------------------- */

uint8_t *img_stb_load_mem(const uint8_t *data, int len, int *w, int *h, int *comp)
{
	stbi__context s;

	stbi__start_mem(&s, data, len);
	return stbi__load_and_postprocess_8bit(&s, w, h, comp, 0);
}
