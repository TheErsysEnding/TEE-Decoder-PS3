/* render_soft.c - TEE Media Player PS3: the renderer's Mac backend (src/render/rinternal.h): a float software
   rasterizer that evaluates every pixel with the same arithmetic as the RSX's fragment programs (src/render/rshade.h)
   and writes PNG screenshots - how the design is checked before the console.

   The display: a float RGBA framebuffer (premultiplied, alpha 1) of 1920 x 1080 pixels, or the size set by
   mp_soft_set_display / the environment's MP_SIM_DISPLAY ("1280x720") before mp_render_init; the refresh rate is
   60000 / 1001. No real display: at the end of every mp_r_end the frame counts as shown through the simulator's hook
   mp_sim_frame_done() (plat_mac.h: it advances the virtual clock by one refresh period, or waits for the next period
   on the real clock, and returns when the frame goes on screen); without plat_mac.c (the renderer's own tests) a weak
   default only reads mp_time_us(). As on the PS3, mp_r_end returns when the previous frame went on screen.

   A quad's pixels are those whose centres lie inside it (and inside its batch's clip); its attributes are
   interpolated at the centre from its corners (they are affine: exact), the program's function of rshade.h gives the
   premultiplied colour, blended "source over". Textures: bilinear, texel centres at +0.5, clamped to the edge (as the
   RSX's CLAMP_TO_EDGE with unnormalised coordinates); RGBA8 stored premultiplied in 8 bits (rs_premul8, as the RSX's).

   The finished frame's list is kept and rasterized when its pixels are asked for (mp_r_screenshot, mp_soft_frame), so
   that a simulator run that takes few screenshots is fast; MP_SIM_RASTER=eager rasterizes every frame in mp_r_end. */
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "../../core/mp_plat.h"
#include "../../render/rinternal.h"

typedef struct soft_tex {
	int w, h, format;
	uint8_t *px;                          /* RGBA8: 4 bytes premultiplied; A8 / SDF8: 1 byte */
	int64_t freed;                        /* -1 alive; else the frame being built when the core freed it */
} soft_tex;

#define MAX_PENDING MP_RB_MAX_TEX

static struct {
	int want_w, want_h;
	int ok, w, h;
	float *fb;                            /* w * h * 4 */
	mp_rvtx *vtx[2];
	int cur;                              /* the vertex buffer handed out by the last mp_rb_begin */
	int64_t building;                     /* the frame being built */
	/* the last finished frame */
	int have, rastered, eager;
	const mp_rvtx *f_vtx;
	mp_rbatch f_batch[MP_RB_MAX_BATCHES];
	const soft_tex *f_tex[MP_RB_MAX_BATCHES];
	int f_nbatches;
	mp_video_planes f_video[MP_RB_MAX_VIDEO];
	int f_nvideo;
	uint32_t f_clear;
	int64_t shown;                        /* when the last finished frame went on screen (0: none yet) */
	long fill[MP_PROG_COUNT];             /* pixels each program shaded in the frame rasterized last */
	/* textures the core has freed, released once no kept frame can draw them */
	soft_tex *pending[MAX_PENDING];
	int npending;
	struct { void *base; uint32_t size; int used; } mem[MP_RB_MAX_MEM];
} S;

void mp_soft_set_display(int w, int h)
{
	S.want_w = w;
	S.want_h = h;
}

int mp_rb_init(int *w, int *h, double *hz)
{
	const char *e = getenv("MP_SIM_DISPLAY"), *r = getenv("MP_SIM_RASTER");
	int dw = 1920, dh = 1080;

	if (S.want_w > 0 && S.want_h > 0) {
		dw = S.want_w;
		dh = S.want_h;
	} else if (e) {
		int a = 0, b = 0;

		if (sscanf(e, "%dx%d", &a, &b) == 2) {
			dw = a;
			dh = b;
		}
	}
	if (dw < 16 || dh < 16 || dw > 4096 || dh > 4096) {
		mp_log("render_soft: display size %d x %d not possible", dw, dh);
		return -1;
	}
	S.fb = calloc((size_t)dw * (size_t)dh * 4, sizeof(float));
	S.vtx[0] = calloc((size_t)MP_RB_MAX_QUADS * 4, sizeof(mp_rvtx));
	S.vtx[1] = calloc((size_t)MP_RB_MAX_QUADS * 4, sizeof(mp_rvtx));
	if (!S.fb || !S.vtx[0] || !S.vtx[1]) {
		free(S.fb);
		free(S.vtx[0]);
		free(S.vtx[1]);
		S.fb = NULL;
		S.vtx[0] = S.vtx[1] = NULL;
		return -1;
	}
	S.w = dw;
	S.h = dh;
	S.cur = 0;
	S.have = S.rastered = 0;
	S.npending = 0;
	S.shown = 0;
	S.eager = r && !strcmp(r, "eager");
	memset(S.mem, 0, sizeof(S.mem));
	S.ok = 1;
	*w = dw;
	*h = dh;
	*hz = 60000.0 / 1001.0;
	return 0;
}

/* textures freed while a frame before `kept` was built: no kept frame draws them any more (a texture freed while
   frame F was built may be drawn by F, which is kept - and rasterized on demand - until frame F + 1 ends) */
static void release_pending(int all, int64_t kept)
{
	int i, n = 0;

	for (i = 0; i < S.npending; i++) {
		soft_tex *t = S.pending[i];

		if (all || t->freed < kept) {
			free(t->px);
			free(t);
		} else
			S.pending[n++] = t;
	}
	S.npending = n;
}

void mp_rb_shutdown(void)
{
	if (!S.ok)
		return;
	release_pending(1, 0);
	free(S.fb);
	free(S.vtx[0]);
	free(S.vtx[1]);
	S.fb = NULL;
	S.vtx[0] = S.vtx[1] = NULL;
	S.have = 0;
	S.ok = 0;
	S.want_w = S.want_h = 0;
}

mp_rvtx *mp_rb_begin(int64_t frame)
{
	S.building = frame;
	return S.vtx[S.cur];
}

static void raster(void);

/* the simulator's frame hook (src/plat/mac/plat_mac.c, leaf 1.5, overrides this weak default) */
int64_t mp_sim_frame_done(void);

__attribute__((weak)) int64_t mp_sim_frame_done(void)
{
	return mp_time_us();
}

int64_t mp_rb_end(const mp_rframe *f)
{
	int64_t prev;
	int i;

	S.f_vtx = f->vtx;
	S.f_nbatches = f->nbatches;
	memcpy(S.f_batch, f->batch, sizeof(mp_rbatch) * (size_t)f->nbatches);
	for (i = 0; i < f->nbatches; i++)
		S.f_tex[i] = f->batch[i].tex ? (const soft_tex *)f->batch[i].tex->be : NULL;
	S.f_nvideo = f->nvideo;
	memcpy(S.f_video, f->video, sizeof(mp_video_planes) * (size_t)f->nvideo);
	S.f_clear = f->clear;
	S.have = 1;
	S.rastered = 0;
	S.cur ^= 1;
	S.building = f->frame + 1;
	release_pending(0, f->frame);
	if (S.eager)
		raster();
	prev = S.shown ? S.shown : mp_time_us();
	S.shown = mp_sim_frame_done();
	return prev;
}

/* ---- textures ---------------------------------------------------------------------------------------------------- */
void *mp_rb_tex_create(int w, int h, int format, const void *pixels)
{
	const uint8_t *src = pixels;
	const size_t n = (size_t)w * (size_t)h;
	soft_tex *t = calloc(1, sizeof(*t));
	size_t i;

	if (!t)
		return NULL;
	t->w = w;
	t->h = h;
	t->format = format;
	t->freed = -1;
	t->px = malloc(format == MP_TEX_RGBA8 ? n * 4 : n);
	if (!t->px) {
		free(t);
		return NULL;
	}
	if (format == MP_TEX_RGBA8) {
		for (i = 0; i < n; i++) {
			const uint8_t a = src[4 * i + 3];

			t->px[4 * i + 0] = rs_premul8(src[4 * i + 0], a);
			t->px[4 * i + 1] = rs_premul8(src[4 * i + 1], a);
			t->px[4 * i + 2] = rs_premul8(src[4 * i + 2], a);
			t->px[4 * i + 3] = a;
		}
	} else
		memcpy(t->px, src, n);
	return t;
}

void mp_rb_tex_free(void *be)
{
	soft_tex *t = be;

	if (!t)
		return;
	t->freed = S.building;
	if (S.npending < MAX_PENDING)
		S.pending[S.npending++] = t;
	else {                                            /* (cannot happen: at most MP_RB_MAX_TEX textures) */
		free(t->px);
		free(t);
	}
}

/* ---- video memory: the Mac reads the planes where they are ------------------------------------------------------- */
int mp_rb_register_memory(void *base, uint32_t size)
{
	int i;

	for (i = 0; i < MP_RB_MAX_MEM; i++)
		if (!S.mem[i].used) {
			S.mem[i].base = base;
			S.mem[i].size = size;
			S.mem[i].used = 1;
			return i;
		}
	return -1;
}

void mp_rb_unregister_memory(int id)
{
	if (id >= 0 && id < MP_RB_MAX_MEM)
		S.mem[id].used = 0;
}

/* ---- sampling ---------------------------------------------------------------------------------------------------- */
static int clampi(int v, int lo, int hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

/* bilinear at texel coordinates (u, v) of a one-byte plane (rows `pitch` bytes apart), clamped to the edge */
static float sample1(const uint8_t *p, int pitch, int w, int h, float u, float v)
{
	const float x = u - 0.5f, y = v - 0.5f, fx0 = floorf(x), fy0 = floorf(y);
	const float fx = x - fx0, fy = y - fy0;
	const int x0 = clampi((int)fx0, 0, w - 1), x1 = clampi((int)fx0 + 1, 0, w - 1);
	const int y0 = clampi((int)fy0, 0, h - 1), y1 = clampi((int)fy0 + 1, 0, h - 1);
	const uint8_t *r0 = p + (size_t)y0 * (size_t)pitch, *r1 = p + (size_t)y1 * (size_t)pitch;
	const float a = (float)r0[x0] + ((float)r0[x1] - (float)r0[x0]) * fx;
	const float b = (float)r1[x0] + ((float)r1[x1] - (float)r1[x0]) * fx;

	return (a + (b - a) * fy) * (1.0f / 255.0f);
}

static void sample4(const soft_tex *t, float u, float v, float out[4])
{
	const float x = u - 0.5f, y = v - 0.5f, fx0 = floorf(x), fy0 = floorf(y);
	const float fx = x - fx0, fy = y - fy0;
	const int x0 = clampi((int)fx0, 0, t->w - 1), x1 = clampi((int)fx0 + 1, 0, t->w - 1);
	const int y0 = clampi((int)fy0, 0, t->h - 1), y1 = clampi((int)fy0 + 1, 0, t->h - 1);
	const uint8_t *a0 = t->px + 4 * ((size_t)y0 * (size_t)t->w + (size_t)x0);
	const uint8_t *a1 = t->px + 4 * ((size_t)y0 * (size_t)t->w + (size_t)x1);
	const uint8_t *b0 = t->px + 4 * ((size_t)y1 * (size_t)t->w + (size_t)x0);
	const uint8_t *b1 = t->px + 4 * ((size_t)y1 * (size_t)t->w + (size_t)x1);
	int c;

	for (c = 0; c < 4; c++) {
		const float a = (float)a0[c] + ((float)a1[c] - (float)a0[c]) * fx;
		const float b = (float)b0[c] + ((float)b1[c] - (float)b0[c]) * fx;

		out[c] = (a + (b - a) * fy) * (1.0f / 255.0f);
	}
}

/* ---- rasterizing ------------------------------------------------------------------------------------------------- */
#define NATTR 20

/* t0 .. t4 as one row of 20 floats (they follow each other in mp_rvtx without a gap) */
static float *attr(mp_rvtx *v)
{
	return (float *)(void *)((char *)v + offsetof(mp_rvtx, t0));
}

static const float *cattr(const mp_rvtx *v)
{
	return (const float *)(const void *)((const char *)v + offsetof(mp_rvtx, t0));
}

typedef char attr_row_check[offsetof(mp_rvtx, t4) + sizeof(float[4]) - offsetof(mp_rvtx, t0) == NATTR * sizeof(float) ?
                            1 : -1];

static void clear_fb(uint32_t c)
{
	const float r = (float)(c >> 24) / 255.0f, g = (float)(c >> 16 & 255u) / 255.0f, b = (float)(c >> 8 & 255u) / 255.0f;
	const size_t n = (size_t)S.w * (size_t)S.h;
	size_t i;

	for (i = 0; i < n; i++) {
		S.fb[4 * i + 0] = r;
		S.fb[4 * i + 1] = g;
		S.fb[4 * i + 2] = b;
		S.fb[4 * i + 3] = 1.0f;
	}
}

static void draw_quad(const mp_rbatch *b, const soft_tex *tex, const mp_rvtx *q)
{
	const float X0 = q[0].x, Y0 = q[0].y, X1 = q[2].x, Y1 = q[2].y;
	const float *a0 = cattr(&q[0]), *ax = cattr(&q[1]), *ay = cattr(&q[3]);
	float gx[NATTR], gy[NATTR];
	int x0, y0, x1, y1, i, j, k;
	const mp_video_planes *vp = b->prog == MP_PROG_YUV && b->video >= 0 && b->video < S.f_nvideo ? &S.f_video[b->video]
	                                                                                             : NULL;

	if (!(X1 > X0) || !(Y1 > Y0))
		return;
	if (b->prog == MP_PROG_YUV && !vp)
		return;
	if ((b->prog == MP_PROG_RGBA || b->prog == MP_PROG_A8 || b->prog == MP_PROG_SDF) && !tex)
		return;
	/* the pixels whose centres are inside, and inside the clip and the display */
	x0 = (int)ceilf(X0 - 0.5f);
	x1 = (int)ceilf(X1 - 0.5f);
	y0 = (int)ceilf(Y0 - 0.5f);
	y1 = (int)ceilf(Y1 - 0.5f);
	x0 = clampi(x0, b->clip.x0 > 0 ? b->clip.x0 : 0, S.w);
	y0 = clampi(y0, b->clip.y0 > 0 ? b->clip.y0 : 0, S.h);
	x1 = clampi(x1, x0, b->clip.x1 < S.w ? b->clip.x1 : S.w);
	y1 = clampi(y1, y0, b->clip.y1 < S.h ? b->clip.y1 : S.h);
	for (k = 0; k < NATTR; k++) {
		gx[k] = (ax[k] - a0[k]) / (X1 - X0);
		gy[k] = (ay[k] - a0[k]) / (Y1 - Y0);
	}
	S.fill[b->prog] += (long)(x1 - x0) * (long)(y1 - y0);
	for (j = y0; j < y1; j++) {
		const float dy = ((float)j + 0.5f) - Y0;
		float *d = S.fb + 4 * ((size_t)j * (size_t)S.w + (size_t)x0);

		for (i = x0; i < x1; i++, d += 4) {
			const float dx = ((float)i + 0.5f) - X0;
			mp_rvtx v;
			float *va = attr(&v), out[4], tx[4];

			for (k = 0; k < NATTR; k++)
				va[k] = a0[k] + dx * gx[k] + dy * gy[k];
			switch (b->prog) {
			case MP_PROG_FILL:
				rs_prog_fill(&v, out);
				break;
			case MP_PROG_SHAPE:
				rs_prog_shape(&v, out);
				break;
			case MP_PROG_RGBA:
				sample4(tex, v.t0[0], v.t0[1], tx);
				rs_prog_rgba(&v, tx, out);
				break;
			case MP_PROG_A8:
				rs_prog_a8(&v, sample1(tex->px, tex->w, tex->w, tex->h, v.t0[0], v.t0[1]), out);
				break;
			case MP_PROG_SDF:
				rs_prog_sdf(&v, sample1(tex->px, tex->w, tex->w, tex->h, v.t0[0], v.t0[1]), out);
				break;
			default: {                                /* MP_PROG_YUV */
				const int cw = (vp->width + 1) / 2, ch = (vp->height + 1) / 2;

				rs_prog_yuv(&v, sample1(vp->y, vp->stride_y, vp->width, vp->height, v.t0[0], v.t0[1]),
				            sample1(vp->u, vp->stride_c, cw, ch, v.t0[2], v.t0[3]),
				            sample1(vp->v, vp->stride_c, cw, ch, v.t0[2], v.t0[3]), out);
				break;
			}
			}
			rs_blend(d, out);
		}
	}
}

static void raster(void)
{
	int i, n;

	if (!S.have || S.rastered)
		return;
	memset(S.fill, 0, sizeof(S.fill));
	clear_fb(S.f_clear);
	for (i = 0; i < S.f_nbatches; i++) {
		const mp_rbatch *b = &S.f_batch[i];

		if (b->prog < 0 || b->prog >= MP_PROG_COUNT)
			continue;
		for (n = 0; n < b->count; n++)
			draw_quad(b, S.f_tex[i], S.f_vtx + 4 * (size_t)(b->first + n));
	}
	S.rastered = 1;
}

void mp_soft_fill(long px[MP_PROG_COUNT])
{
	raster();
	memcpy(px, S.fill, sizeof(S.fill));
}

const float *mp_soft_frame(int *w, int *h)
{
	if (!S.ok)
		return NULL;
	raster();
	if (w)
		*w = S.w;
	if (h)
		*h = S.h;
	return S.fb;
}

/* ---- PNG --------------------------------------------------------------------------------------------------------- */
static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static int chunk(FILE *f, const char *type, const uint8_t *data, uint32_t len)
{
	uint8_t hdr[8], crc[4];
	uLong c = crc32(0L, Z_NULL, 0);

	put32(hdr, len);
	memcpy(hdr + 4, type, 4);
	c = crc32(c, (const Bytef *)type, 4);
	if (len)
		c = crc32(c, data, len);
	put32(crc, (uint32_t)c);
	return fwrite(hdr, 1, 8, f) == 8 && (!len || fwrite(data, 1, len, f) == len) && fwrite(crc, 1, 4, f) == 4 ? 0 : -1;
}

/* the frame as 8-bit RGB (rounded) into a PNG file */
int mp_rb_screenshot(const char *path)
{
	static const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
	const size_t row = 1 + 3 * (size_t)S.w, raw_len = row * (size_t)S.h;
	uint8_t ihdr[13], *raw, *z;
	uLongf zlen;
	FILE *f;
	int x, y, rc = -1;

	if (!S.ok || !S.have)
		return -1;
	raster();
	raw = malloc(raw_len);
	zlen = compressBound((uLong)raw_len);
	z = malloc(zlen);
	if (!raw || !z)
		goto out;
	for (y = 0; y < S.h; y++) {
		uint8_t *r = raw + (size_t)y * row;
		const float *s = S.fb + 4 * (size_t)y * (size_t)S.w;

		r[0] = 0;                                     /* filter: none */
		for (x = 0; x < S.w; x++)
			for (int c = 0; c < 3; c++) {
				const float v = s[4 * x + c];

				r[1 + 3 * x + c] = (uint8_t)(v <= 0.0f ? 0 : v >= 1.0f ? 255 : (int)(v * 255.0f + 0.5f));
			}
	}
	if (compress2(z, &zlen, raw, (uLong)raw_len, 6) != Z_OK)
		goto out;
	put32(ihdr, (uint32_t)S.w);
	put32(ihdr + 4, (uint32_t)S.h);
	ihdr[8] = 8;                                      /* bits */
	ihdr[9] = 2;                                      /* RGB */
	ihdr[10] = ihdr[11] = ihdr[12] = 0;
	f = fopen(path, "wb");
	if (!f)
		goto out;
	rc = fwrite(sig, 1, 8, f) == 8 && chunk(f, "IHDR", ihdr, 13) == 0 && chunk(f, "IDAT", z, (uint32_t)zlen) == 0 &&
	             chunk(f, "IEND", NULL, 0) == 0 ? 0 : -1;
	if (fclose(f) != 0)
		rc = -1;
out:
	free(raw);
	free(z);
	return rc;
}
