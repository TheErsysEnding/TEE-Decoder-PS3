/* common.c - TEE Media Player PS3 asset tools: shared helpers (see common.h). */
#include "common.h"

#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

void die(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	fputs("error: ", stderr);
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
	exit(1);
}

void *xmalloc(size_t n)
{
	void *p = malloc(n ? n : 1);
	if (!p)
		die("out of memory (%zu bytes)", n);
	return p;
}

void *xcalloc(size_t n, size_t size)
{
	void *p = calloc(n ? n : 1, size ? size : 1);
	if (!p)
		die("out of memory (%zu x %zu bytes)", n, size);
	return p;
}

FILE *xfopen(const char *path, const char *mode)
{
	FILE *f = fopen(path, mode);
	if (!f)
		die("cannot open %s", path);
	return f;
}

void xfclose(FILE *f, const char *path)
{
	if (ferror(f) | fclose(f))
		die("cannot write %s", path);
}

/* ---- PNG ------------------------------------------------------------------------------------------------------- */

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static uint32_t get32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void png_chunk(FILE *f, const char *type, const uint8_t *data, uint32_t len)
{
	uint8_t hdr[8];
	put32(hdr, len);
	memcpy(hdr + 4, type, 4);
	uLong crc = crc32(0L, (const Bytef *)type, 4);
	if (len)
		crc = crc32(crc, data, len);
	uint8_t tail[4];
	put32(tail, (uint32_t)crc);
	fwrite(hdr, 1, 8, f);
	if (len)
		fwrite(data, 1, len, f);
	fwrite(tail, 1, 4, f);
}

static int paeth(int a, int b, int c)
{
	int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
	if (pa <= pb && pa <= pc)
		return a;
	return pb <= pc ? b : c;
}

void png_write(const char *path, const uint8_t *px, int w, int h, int channels)
{
	if (w <= 0 || h <= 0 || (channels != 3 && channels != 4))
		die("png_write %s: bad image %d x %d x %d", path, w, h, channels);
	size_t row = (size_t)w * channels;
	size_t rawlen = (row + 1) * (size_t)h;
	uint8_t *raw = xmalloc(rawlen);
	uint8_t *cand = xmalloc(row * 5);
	for (int y = 0; y < h; y++) {
		const uint8_t *cur = px + row * y, *prev = y ? px + row * (y - 1) : NULL;
		long best_sum = -1;
		int best = 0;
		for (int ft = 0; ft < 5; ft++) {
			uint8_t *o = cand + row * ft;
			long sum = 0;
			for (size_t i = 0; i < row; i++) {
				int a = i >= (size_t)channels ? cur[i - channels] : 0;
				int b = prev ? prev[i] : 0;
				int c = (prev && i >= (size_t)channels) ? prev[i - channels] : 0;
				int pred = ft == 0 ? 0 : ft == 1 ? a : ft == 2 ? b : ft == 3 ? (a + b) / 2 : paeth(a, b, c);
				uint8_t v = (uint8_t)(cur[i] - pred);
				o[i] = v;
				sum += v < 128 ? v : 256 - v;
			}
			if (best_sum < 0 || sum < best_sum) {
				best_sum = sum;
				best = ft;
			}
		}
		raw[(row + 1) * y] = (uint8_t)best;
		memcpy(raw + (row + 1) * y + 1, cand + row * best, row);
	}
	free(cand);

	z_stream zs;
	memset(&zs, 0, sizeof zs);
	if (deflateInit2(&zs, 6, Z_DEFLATED, 15, 9, Z_DEFAULT_STRATEGY) != Z_OK)
		die("deflateInit2");
	uLong cap = deflateBound(&zs, (uLong)rawlen);
	uint8_t *z = xmalloc(cap);
	zs.next_in = raw;
	zs.avail_in = (uInt)rawlen;
	zs.next_out = z;
	zs.avail_out = (uInt)cap;
	if (deflate(&zs, Z_FINISH) != Z_STREAM_END)
		die("deflate %s", path);
	uLong zlen = zs.total_out;
	deflateEnd(&zs);
	free(raw);

	FILE *f = xfopen(path, "wb");
	static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
	fwrite(sig, 1, 8, f);
	uint8_t ihdr[13];
	put32(ihdr, (uint32_t)w);
	put32(ihdr + 4, (uint32_t)h);
	ihdr[8] = 8;                                  /* bit depth */
	ihdr[9] = channels == 4 ? 6 : 2;              /* colour type RGBA / RGB */
	ihdr[10] = 0;                                 /* deflate */
	ihdr[11] = 0;                                 /* adaptive filtering */
	ihdr[12] = 0;                                 /* no interlace */
	png_chunk(f, "IHDR", ihdr, 13);
	png_chunk(f, "IDAT", z, (uint32_t)zlen);
	png_chunk(f, "IEND", NULL, 0);
	xfclose(f, path);
	free(z);
}

uint8_t *png_read_rgba(const char *path, int *pw, int *ph)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		fprintf(stderr, "png_read %s: cannot open\n", path);
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t *buf = xmalloc((size_t)(n > 0 ? n : 1));
	if (n < 8 || fread(buf, 1, (size_t)n, f) != (size_t)n) {
		fclose(f);
		free(buf);
		fprintf(stderr, "png_read %s: cannot read\n", path);
		return NULL;
	}
	fclose(f);
	static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
	uint8_t *zdat = NULL, *out = NULL, *raw = NULL;
	size_t zlen = 0;
	int w = 0, h = 0, ch = 0;
	const char *err = NULL;
	if (memcmp(buf, sig, 8)) {
		err = "no PNG signature";
		goto done;
	}
	for (long p = 8; p + 12 <= n;) {
		uint32_t len = get32(buf + p);
		if ((long)len > n - p - 12) {
			err = "chunk beyond the end";
			goto done;
		}
		const uint8_t *type = buf + p + 4, *data = buf + p + 8;
		if ((uint32_t)crc32(crc32(0L, type, 4), data, len) != get32(data + len)) {
			err = "chunk CRC";
			goto done;
		}
		if (!memcmp(type, "IHDR", 4) && len == 13) {
			w = (int)get32(data);
			h = (int)get32(data + 4);
			if (data[8] != 8 || (data[9] != 2 && data[9] != 6) || data[12] != 0) {
				err = "not 8-bit RGB / RGBA, not interlaced";
				goto done;
			}
			ch = data[9] == 6 ? 4 : 3;
		} else if (!memcmp(type, "IDAT", 4)) {
			uint8_t *nz = realloc(zdat, zlen + len + 1);
			if (!nz)
				die("out of memory");
			zdat = nz;
			memcpy(zdat + zlen, data, len);
			zlen += len;
		} else if (!memcmp(type, "IEND", 4)) {
			break;
		}
		p += 12 + (long)len;
	}
	if (w <= 0 || h <= 0 || !ch || !zdat) {
		err = "no IHDR / IDAT";
		goto done;
	}
	{
		size_t row = (size_t)w * ch;
		uLongf rawlen = (uLongf)((row + 1) * (size_t)h);
		raw = xmalloc(rawlen);
		uLongf got = rawlen;
		if (uncompress(raw, &got, zdat, (uLong)zlen) != Z_OK || got != rawlen) {
			err = "IDAT does not inflate to the image's size";
			goto done;
		}
		uint8_t *img = xmalloc(row * (size_t)h);
		for (int y = 0; y < h; y++) {
			const uint8_t *src = raw + (row + 1) * y + 1;
			uint8_t *cur = img + row * y, *prev = y ? img + row * (y - 1) : NULL;
			int ft = raw[(row + 1) * y];
			if (ft > 4) {
				free(img);
				err = "bad filter type";
				goto done;
			}
			for (size_t i = 0; i < row; i++) {
				int a = i >= (size_t)ch ? cur[i - ch] : 0;
				int b = prev ? prev[i] : 0;
				int c = (prev && i >= (size_t)ch) ? prev[i - ch] : 0;
				int pred = ft == 0 ? 0 : ft == 1 ? a : ft == 2 ? b : ft == 3 ? (a + b) / 2 : paeth(a, b, c);
				cur[i] = (uint8_t)(src[i] + pred);
			}
		}
		out = xmalloc((size_t)w * h * 4);
		for (size_t i = 0; i < (size_t)w * h; i++) {
			out[i * 4 + 0] = img[i * ch + 0];
			out[i * 4 + 1] = img[i * ch + 1];
			out[i * 4 + 2] = img[i * ch + 2];
			out[i * 4 + 3] = ch == 4 ? img[i * ch + 3] : 255;
		}
		free(img);
		*pw = w;
		*ph = h;
	}
done:
	if (err)
		fprintf(stderr, "png_read %s: %s\n", path, err);
	free(buf);
	free(zdat);
	free(raw);
	return out;
}

/* ---- signed distance from a mask ----------------------------------------------------------------------------- */

#define DFAR 1e18

/* the lower envelope of the parabolas (x - q)^2 + f[q] over the q with a finite f, evaluated at the sample columns
   xs[0 .. nx-1] (ascending) */
static void envelope(const double *f, int n, const int *xs, int nx, double *d, int *v, double *z)
{
	int k = -1;
	for (int q = 0; q < n; q++) {
		if (f[q] >= DFAR)
			continue;
		if (k < 0) {
			k = 0;
			v[0] = q;
			z[0] = -DFAR;
			z[1] = DFAR;
			continue;
		}
		int p = v[k];
		double s = ((f[q] + (double)q * q) - (f[p] + (double)p * p)) / (2.0 * (q - p));
		while (s <= z[k]) {     /* z[0] = -FAR ends this at k = 0 at the latest */
			k--;
			p = v[k];
			s = ((f[q] + (double)q * q) - (f[p] + (double)p * p)) / (2.0 * (q - p));
		}
		k++;
		v[k] = q;
		z[k] = s;
		z[k + 1] = DFAR;
	}
	if (k < 0) {
		for (int i = 0; i < nx; i++)
			d[i] = DFAR;
		return;
	}
	int j = 0;
	for (int i = 0; i < nx; i++) {
		double x = xs[i];
		while (z[j + 1] < x)
			j++;
		d[i] = (x - v[j]) * (x - v[j]) + f[v[j]];
	}
}

void mask_sdf(const uint8_t *mask, int w, int h, int x0, int y0, int step, int nx, int ny, float *out)
{
	/* 1) for every column and every sample row: the vertical distance to the nearest inside and outside pixel */
	double *gin = xmalloc(sizeof(double) * (size_t)w * ny), *gout = xmalloc(sizeof(double) * (size_t)w * ny);
	for (int x = 0; x < w; x++) {
		long last_in = -(1L << 40), last_out = -(1L << 40);
		int j = 0;
		for (int y = 0; y < h && j < ny; y++) {
			if (mask[(size_t)y * w + x])
				last_in = y;
			else
				last_out = y;
			if (y == y0 + j * step) {
				gin[(size_t)j * w + x] = (double)(y - last_in);
				gout[(size_t)j * w + x] = (double)(y - last_out);
				j++;
			}
		}
		long next_in = 1L << 40, next_out = 1L << 40;
		j = ny - 1;
		for (int y = h - 1; y >= 0 && j >= 0; y--) {
			if (mask[(size_t)y * w + x])
				next_in = y;
			else
				next_out = y;
			if (y == y0 + j * step) {
				double a = (double)(next_in - y), b = (double)(next_out - y);
				double *pi = &gin[(size_t)j * w + x], *po = &gout[(size_t)j * w + x];
				if (a < *pi)
					*pi = a;
				if (b < *po)
					*po = b;
				j--;
			}
		}
	}
	/* 2) along each sample row: the exact 2D squared distance at the sample columns */
	double *f = xmalloc(sizeof(double) * w), *din = xmalloc(sizeof(double) * nx), *dout = xmalloc(sizeof(double) * nx);
	double *z = xmalloc(sizeof(double) * (w + 1));
	int *v = xmalloc(sizeof(int) * w), *xs = xmalloc(sizeof(int) * nx);
	for (int i = 0; i < nx; i++)
		xs[i] = x0 + i * step;
	for (int j = 0; j < ny; j++) {
		for (int x = 0; x < w; x++) {
			double g = gin[(size_t)j * w + x];
			f[x] = g >= (double)(1L << 39) ? DFAR : g * g;
		}
		envelope(f, w, xs, nx, din, v, z);
		for (int x = 0; x < w; x++) {
			double g = gout[(size_t)j * w + x];
			f[x] = g >= (double)(1L << 39) ? DFAR : g * g;
		}
		envelope(f, w, xs, nx, dout, v, z);
		int y = y0 + j * step;
		for (int i = 0; i < nx; i++) {
			int inside = mask[(size_t)y * w + xs[i]] != 0;
			double d2 = inside ? dout[i] : din[i];
			double d = d2 >= DFAR ? 1e9 : sqrt(d2) - 0.5;
			out[(size_t)j * nx + i] = (float)(inside ? d : -d);
		}
	}
	free(gin);
	free(gout);
	free(f);
	free(din);
	free(dout);
	free(z);
	free(v);
	free(xs);
}

uint8_t sdf_byte(double dist, double spread)
{
	double v = 128.0 + dist * 127.0 / spread;
	if (v < 0.0)
		v = 0.0;
	if (v > 255.0)
		v = 255.0;
	return (uint8_t)floor(v + 0.5);
}

/* ---- C output ------------------------------------------------------------------------------------------------ */

void c_bytes(FILE *f, const uint8_t *p, size_t n, int per_line)
{
	for (size_t i = 0; i < n; i++) {
		if (i % per_line == 0)
			fputc('\t', f);
		fprintf(f, "%u,", p[i]);
		if (i % per_line == (size_t)per_line - 1 || i == n - 1)
			fputc('\n', f);
	}
}

void c_i16(FILE *f, const int16_t *p, size_t n, int per_line)
{
	for (size_t i = 0; i < n; i++) {
		if (i % per_line == 0)
			fputc('\t', f);
		fprintf(f, "%d,", p[i]);
		if (i % per_line == (size_t)per_line - 1 || i == n - 1)
			fputc('\n', f);
	}
}
