/* compare.c - an RPCS3 frame (24-bit BMP, read back from the RSX's display buffer by render_rsx.c) against the Mac's
   (8-bit RGB PNG of render_soft.c). Mac only (zlib).

   compare <mac.png> <rpcs3.bmp> [--plant-shift | --plant-dark]
   Prints one line: the mean absolute difference over all pixels and over the pixels away from edges, in 8-bit levels
   (0..255, the three channels averaged), the share of non-edge pixels more than 8 levels apart (mean of the three),
   and the verdict.
   Edge pixels: where the Mac frame's channel sum changes by more than 72 (24 levels a channel) to the right or below,
   both pixels, grown by one pixel all round - there the two rasterizers may decide a pixel centre on an edge
   differently and their filters weight differently; everywhere else they compute the same arithmetic
   (src/render/rshade.h) and differ only by 8-bit blending.
   Limits: RPCS3 draws with the Mac's GPU through Vulkan (fp32 shading, bilinear weights of a few bits) into an 8-bit
   target that rounds after every blend - up to half a level a layer, and the busiest scene stacks 4 - 6 translucent
   layers; the Mac keeps float. So: all pixels <= 0.6 levels, non-edge <= 0.6 levels, non-edge pixels beyond 8
   levels <= 0.01 %. Exit 0 when within, 1 when not, 2 on unreadable files.
   Negative controls (the verdict must be "differs"): --plant-shift moves the RPCS3 frame right by 2 pixels first,
   --plant-dark makes it 1.5 levels darker (every second value 1 level, every other 2). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

static uint8_t *slurp(const char *path, long *len)
{
	FILE *f = fopen(path, "rb");
	uint8_t *b = NULL;

	if (!f)
		return NULL;
	if (fseek(f, 0, SEEK_END) == 0 && (*len = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0 && (b = malloc((size_t)*len)) &&
	    fread(b, 1, (size_t)*len, f) != (size_t)*len) {
		free(b);
		b = NULL;
	}
	fclose(f);
	return b;
}

static uint32_t be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint32_t le32(const uint8_t *p)
{
	return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}

static int paeth(int a, int b, int c)
{
	const int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);

	return pa <= pb && pa <= pc ? a : (pb <= pc ? b : c);
}

/* 8-bit RGB, not interlaced (what render_soft.c writes) -> rgb (w * h * 3) */
static uint8_t *read_png(const char *path, int *w, int *h)
{
	long len, pos = 8;
	uint8_t *d = slurp(path, &len), *z = NULL, *raw = NULL, *rgb = NULL;
	size_t zlen = 0;
	uLongf rawlen;
	int x, y;

	*w = *h = 0;
	if (!d || len < 8 || memcmp(d, "\x89PNG\r\n\x1a\n", 8))
		goto out;
	while (pos + 12 <= len) {
		const uint32_t n = be32(d + pos);
		const uint8_t *t = d + pos + 4, *c = d + pos + 8;

		if (pos + 12 + (long)n > len)
			goto out;
		if (!memcmp(t, "IHDR", 4)) {
			*w = (int)be32(c);
			*h = (int)be32(c + 4);
			if (c[8] != 8 || c[9] != 2 || c[12] != 0)
				goto out;
		} else if (!memcmp(t, "IDAT", 4)) {
			uint8_t *nz = realloc(z, zlen + n);

			if (!nz)
				goto out;
			z = nz;
			memcpy(z + zlen, c, n);
			zlen += n;
		}
		pos += 12 + (long)n;
	}
	if (*w <= 0 || *h <= 0 || *w > 8192 || *h > 8192)
		goto out;
	rawlen = (uLongf)(3 * *w + 1) * (uLongf)*h;
	raw = malloc(rawlen);
	rgb = malloc((size_t)*w * (size_t)*h * 3);
	if (!raw || !rgb || uncompress(raw, &rawlen, z, (uLong)zlen) != Z_OK || rawlen != (uLongf)(3 * *w + 1) * (uLongf)*h) {
		free(rgb);
		rgb = NULL;
		goto out;
	}
	for (y = 0; y < *h; y++) {
		const uint8_t *in = raw + (size_t)y * (size_t)(3 * *w + 1);
		uint8_t *o = rgb + (size_t)y * (size_t)(3 * *w);
		const uint8_t *up = y ? o - 3 * *w : NULL;

		for (x = 0; x < 3 * *w; x++) {
			const int a = x >= 3 ? o[x - 3] : 0, b = up ? up[x] : 0, cc = x >= 3 && up ? up[x - 3] : 0;
			int v = in[1 + x];

			switch (in[0]) {
			case 1: v += a; break;
			case 2: v += b; break;
			case 3: v += (a + b) >> 1; break;
			case 4: v += paeth(a, b, cc); break;
			default: break;
			}
			o[x] = (uint8_t)v;
		}
	}
out:
	free(d);
	free(z);
	free(raw);
	return rgb;
}

/* 24-bit BMP (bottom-up or top-down) -> rgb */
static uint8_t *read_bmp(const char *path, int *w, int *h)
{
	long len;
	uint8_t *d = slurp(path, &len), *rgb = NULL;
	uint32_t off;
	int32_t hh;
	int x, y, row;

	*w = *h = 0;
	if (!d || len < 54 || d[0] != 'B' || d[1] != 'M' || d[28] != 24)
		goto out;
	off = le32(d + 10);
	*w = (int)le32(d + 18);
	hh = (int32_t)le32(d + 22);
	*h = hh < 0 ? -hh : hh;
	row = (*w * 3 + 3) & ~3;
	if (*w <= 0 || *h <= 0 || *w > 8192 || *h > 8192 || (long)off + (long)row * *h > len)
		goto out;
	rgb = malloc((size_t)*w * (size_t)*h * 3);
	if (!rgb)
		goto out;
	for (y = 0; y < *h; y++) {
		const uint8_t *s = d + off + (size_t)row * (size_t)(hh > 0 ? *h - 1 - y : y);
		uint8_t *o = rgb + (size_t)y * (size_t)(3 * *w);

		for (x = 0; x < *w; x++) {
			o[3 * x + 0] = s[3 * x + 2];
			o[3 * x + 1] = s[3 * x + 1];
			o[3 * x + 2] = s[3 * x + 0];
		}
	}
out:
	free(d);
	return rgb;
}

int main(int argc, char **argv)
{
	int w, h, w2, h2, x, y, i, plant_shift = 0, plant_dark = 0;
	uint8_t *a, *b, *edge, *grown;
	double s_all = 0, s_in = 0, mad_all, mad_in, far_share;
	long n_in = 0, far = 0;

	if (argc < 3) {
		fprintf(stderr, "usage: compare mac.png rpcs3.bmp [--plant-shift | --plant-dark]\n");
		return 2;
	}
	for (i = 3; i < argc; i++) {
		plant_shift |= !strcmp(argv[i], "--plant-shift");
		plant_dark |= !strcmp(argv[i], "--plant-dark");
	}
	a = read_png(argv[1], &w, &h);
	b = read_bmp(argv[2], &w2, &h2);
	if (!a || !b) {
		printf("compare: cannot read %s\n", !a ? argv[1] : argv[2]);
		return 2;
	}
	if (w != w2 || h != h2) {
		printf("compare: sizes differ: %dx%d / %dx%d\n", w, h, w2, h2);
		return 1;
	}
	if (plant_shift)
		for (y = 0; y < h; y++)
			memmove(b + (size_t)y * 3 * w + 6, b + (size_t)y * 3 * w, (size_t)(3 * w - 6));
	if (plant_dark)
		for (i = 0; i < 3 * w * h; i++)
			b[i] = (uint8_t)(b[i] > 1 + (i & 1) ? b[i] - (1 + (i & 1)) : 0);
	edge = calloc((size_t)w * (size_t)h, 1);
	grown = calloc((size_t)w * (size_t)h, 1);
	if (!edge || !grown)
		return 2;
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			const uint8_t *p = a + 3 * ((size_t)y * w + x);
			const int v = p[0] + p[1] + p[2];

			if (x + 1 < w) {
				const int r = p[3] + p[4] + p[5];

				if (abs(v - r) > 72)
					edge[y * w + x] = edge[y * w + x + 1] = 1;
			}
			if (y + 1 < h) {
				const uint8_t *q = p + 3 * w;
				const int d = q[0] + q[1] + q[2];

				if (abs(v - d) > 72)
					edge[y * w + x] = edge[(y + 1) * w + x] = 1;
			}
		}
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++)
			if (edge[y * w + x]) {
				int dx, dy;

				for (dy = -1; dy <= 1; dy++)
					for (dx = -1; dx <= 1; dx++)
						if (y + dy >= 0 && y + dy < h && x + dx >= 0 && x + dx < w)
							grown[(y + dy) * w + x + dx] = 1;
			}
	for (i = 0; i < w * h; i++) {
		const int d = abs(a[3 * i] - b[3 * i]) + abs(a[3 * i + 1] - b[3 * i + 1]) + abs(a[3 * i + 2] - b[3 * i + 2]);

		s_all += d;
		if (!grown[i]) {
			s_in += d;
			n_in++;
			far += d > 24;
		}
	}
	mad_all = s_all / (3.0 * w * h);
	mad_in = n_in ? s_in / (3.0 * (double)n_in) : 0.0;
	far_share = n_in ? 100.0 * (double)far / (double)n_in : 0.0;
	{
		const int ok = mad_all <= 0.6 && mad_in <= 0.6 && far_share <= 0.01;

		printf("%dx%d: mean |difference| %.3f levels (all pixels), %.3f (%ld non-edge pixels, %.1f %%), non-edge beyond 8 "
		       "levels %.4f %% -> %s\n", w, h, mad_all, mad_in, n_in, 100.0 * (double)n_in / ((double)w * h), far_share,
		       ok ? "within" : "differs");
		return ok ? 0 : 1;
	}
}
