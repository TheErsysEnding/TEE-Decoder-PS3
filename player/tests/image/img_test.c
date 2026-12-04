/* img_test.c - leaf 2.6, gate G2: the picture module (player/src/image) on the Mac, against ffmpeg and against the
   test charts, built with AddressSanitizer and UndefinedBehaviorSanitizer by run_mac.sh. Linked with the Mac
   platform (src/plat/mac/plat_mac.c) - the module's files go through mp_plat.h as on the console.

     img_test suite IMAGES OUT       every check below over mkimages.sh's pictures (IMAGES/images.tsv); OUT a work
                                     folder; the last line "SUITE checks=<n> failed=<n>"
     img_test decode FILE W H OUT    one mp_image_load into W x H: a line "OK w h sw sh format" (RGBA into OUT as PAM)
                                     or "ERR reason"
     img_test info FILE              mp_image_info: "INFO w h format" or "ERR rc"
     img_test md5 IMAGES OUT         the decodes of img_jobs.h (the RPCS3 run's list): INFO and JOB lines as
                                     ps3/image_ps3.c writes them (rpcs3_image.sh compares the two); the RGBA of the
                                     first decode into OUT and its MD5 (MD5CHECK: the script checks it with hashlib)
     img_test plant WHAT             a planted fault the suite's own checkers must catch (exits 0 only if caught):
                                     exact (one pixel off by 2), orient (6 checked as 8), psnr (a picture moved by a
                                     pixel), memory (an estimate below the peak), marker (a marker in another colour)
     img_test asan                   a heap overflow on purpose: the sanitizer must stop the program

   The suite, per picture of the list (as its "expect" column says):
     - mp_image_info: the size as displayed and the format (pictures the module can read), or < 0;
     - mp_image_load at full size (pictures up to 2.1 MP) and into 1920 x 1080, 256 x 256 and 97 x 333: the size the
       box allows (aspect kept, never enlarged, rounded half up: worked out here, independently), the size as
       displayed, the format; the pixels
         lossless (PNG / BMP / GIF): at full size exactly ffmpeg's decode (16-bit PNG: ffmpeg's 16-bit samples, top
           byte - what stb_image is documented to give; fully transparent pixels: alpha only); scaled within 1 of
           an exact area average (double precision, alpha as weight) of ffmpeg's decode;
         JPEG: ffmpeg's decode is its planes (its entropy decoding and IDCT, -noautorotate) made RGB here as JFIF
           and libjpeg do it - chroma centred, a halved axis interpolated linearly (libjpeg's "fancy upsampling"),
           other ratios (4:1:1) repeated, full-range BT.601 in double precision - and oriented by the test's own
           EXIF table: at full size over 40 dB against it and against libjpeg-turbo's djpeg (oriented the same
           way), bit-exact with stb_image's own whole-picture decode (stbi_load's way) but for stb_image's 4:2:2
           slip in the second-to-last column, and over 20 dB against ffmpeg's own RGBA (its EXIF orientation; its
           swscale does not interpolate chroma and misplaces it on odd sizes: 23 - 38 dB on the charts' 1-pixel
           colour detail, a sanity floor only); scaled over 40 dB against the area average of ffmpeg's decode;
         every picture: close to ffmpeg's area scaler (flags=area, premultiplied for alpha) run on the reference;
         the charts: against the area average of the chart itself (lossless: within 1; JPEG: the luma over 33 dB -
           chroma halving loses the charts' 1-pixel colour detail by design), the corner markers in their colours
           at their corners, and for EXIF orientations the right orientation better than all seven wrong ones by
           at least 6 dB;
       the memory: the module's measured peak at most its estimate (img_need_bytes), the estimate at most 1.25 x the
       peak + 4 MB; a refused decode never above its share's limit (the zlib bomb, the lying IDAT); pictures
       refused for memory decoded with the limits lifted to show that they really need more than the budget;
     - the shares: four threads decoding at once under a budget for two hold no more than the budget together;
     - the limits: under MP_IMAGE_MAX_PIXELS of mp_image.h and under the proposed limit;
     - the thumbnail cache (a data folder of its own): made, served from the cache with the same pixels, made again
       after the picture's time or size changed, after its cache file was damaged or cut, not taken from another
       picture's file, the oldest removed beyond the limit, stale temporary files removed, four threads at once,
       through a simulator volume path;
     - broken and foreign files: refused with the reason the list asks for; fuzzing (mutated files) without a crash;
     - leaf 2.7 (mp_image_more.h): mp_image_load_region - the whole window is mp_image_load's picture byte for byte,
       every window (inner, a column, a row, the last pixel, halves) of a zoom size and of the own size the same
       pixels as the whole's part, in every EXIF orientation, its peak within the estimate (worked out here from the
       window's corners), a display's window of the 64 MP photo within the budget; the hold - a decode running stops
       with "abgebrochen" (JPEG at once, a PNG after its inflate), new ones are refused, the header still reads, a
       hold that comes and goes still marks the decode; mp_image_thumb_why's reasons the decode's; mp_image_cover
       against the area average of the centred part, its corners transparent; the guard counting only its thread. */
#define _DARWIN_C_SOURCE
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include "img_int.h"
#include "img_jobs.h"
#include "img_md5.h"
#include "mp_image.h"
#include "plat_mac.h"

#define PROPOSED_MAX_PIXELS (64LL * 1000 * 1000)   /* the limit this leaf proposes for MP_IMAGE_MAX_PIXELS */
#define FULL_MAX_PIXELS     (2100 * 1000)          /* pictures decoded at full size too */
#define PSNR_JPEG           40.0
#define PSNR_AREA           33.0                   /* against ffmpeg's area scaler (see run_mac.sh) */
#define PSNR_FFRGBA         20.0                   /* JPEG against ffmpeg's own RGBA: a sanity floor (see above) */
#define LUMA_TRUTH          33.0                   /* JPEG charts: the luma against the chart's */
#define ORIENT_MARGIN       6.0
#define MARKER_TOL          48

static int n_checks, n_failed;
static const char *images_dir, *work_dir;

static void fail(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void fail(const char *fmt, ...)
{
	va_list ap;

	n_checks++;
	n_failed++;
	printf("FAIL ");
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	printf("\n");
	fflush(stdout);
}

static void pass(void)
{
	n_checks++;
}

#define CHECK(cond, ...) do { if (cond) pass(); else fail(__VA_ARGS__); } while (0)

/* ---- pictures as the tests hold them: RGBA, rows packed ----------------------------------------------------------- */
typedef struct {
	int w, h;
	uint8_t *px;
} pic;

static void pic_free(pic *p)
{
	free(p->px);
	p->px = NULL;
	p->w = p->h = 0;
}

static int read_line(FILE *f, char *buf, int len)
{
	int i = 0, c;

	while ((c = fgetc(f)) != EOF && c != '\n')
		if (i < len - 1)
			buf[i++] = (char)c;
	buf[i] = 0;
	return c == EOF && i == 0 ? -1 : 0;
}

/* a PAM picture (RGB_ALPHA, MAXVAL 255 or 65535: the top byte) from a stream */
static int read_pam(FILE *f, pic *p)
{
	char line[256];
	int w = 0, h = 0, depth = 0, maxval = 0;
	size_t n, i, bps;
	uint8_t *raw;

	memset(p, 0, sizeof(*p));
	if (read_line(f, line, sizeof(line)) != 0 || strcmp(line, "P7") != 0)
		return -1;
	for (;;) {
		if (read_line(f, line, sizeof(line)) != 0)
			return -1;
		if (!strcmp(line, "ENDHDR"))
			break;
		sscanf(line, "WIDTH %d", &w);
		sscanf(line, "HEIGHT %d", &h);
		sscanf(line, "DEPTH %d", &depth);
		sscanf(line, "MAXVAL %d", &maxval);
	}
	if (w < 1 || h < 1 || depth != 4 || (maxval != 255 && maxval != 65535))
		return -1;
	bps = maxval == 255 ? 1 : 2;
	n = (size_t)w * h * 4;
	if (!(raw = (uint8_t *)malloc(n * bps)) || fread(raw, 1, n * bps, f) != n * bps) {
		free(raw);
		return -1;
	}
	if (bps == 2) {
		for (i = 0; i < n; i++)
			raw[i] = raw[2 * i];         /* (big-endian: the top byte first) */
		raw = (uint8_t *)realloc(raw, n);
	}
	p->w = w;
	p->h = h;
	p->px = raw;
	return 0;
}

static void shell_quote(char *out, size_t len, const char *s)
{
	size_t j = 0;

	if (j < len - 1)
		out[j++] = '\'';
	for (; *s && j + 5 < len; s++) {
		if (*s == '\'') {
			memcpy(out + j, "'\\''", 4);
			j += 4;
		} else {
			out[j++] = *s;
		}
	}
	out[j++] = '\'';
	out[j] = 0;
}

/* ffmpeg's decode (EXIF orientation applied, as ffmpeg does by default), optionally filtered (-vf) */
static int ffmpeg_pic(const char *path, const char *vf, int sixteen, pic *p)
{
	char q[2048], cmd[4096];
	FILE *f;
	int rc;

	shell_quote(q, sizeof(q), path);
	snprintf(cmd, sizeof(cmd), "ffmpeg -nostdin -hide_banner -loglevel error -i %s %s%s%s -frames:v 1 -pix_fmt %s "
	         "-c:v pam -f image2pipe - 2>/dev/null", q, vf ? "-vf '" : "", vf ? vf : "", vf ? "'" : "",
	         sixteen ? "rgba64be" : "rgba");
	if (!(f = popen(cmd, "r")))
		return -1;
	rc = read_pam(f, p);
	pclose(f);
	return rc;
}

static void write_pam(const char *path, const uint8_t *px, int w, int h)
{
	FILE *f = fopen(path, "wb");

	if (!f)
		return;
	fprintf(f, "P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", w, h);
	fwrite(px, 1, (size_t)w * h * 4, f);
	fclose(f);
}

/* ---- the test's own reference code (written independently of src/image) -------------------------------------- */

/* the exact area average in double precision; alpha-weighted colour when aw */
static void box_ref(const pic *s, int dw, int dh, int aw, pic *d)
{
	const double fx = (double)s->w / dw, fy = (double)s->h / dh;
	double *acc = (double *)calloc((size_t)dw * dh * 5, sizeof(double));
	int x, y, X, Y, c;

	d->w = dw;
	d->h = dh;
	d->px = (uint8_t *)malloc((size_t)dw * dh * 4);
	/* each source pixel [x, x+1) x [y, y+1) spread over the output pixels it overlaps, with its overlap area */
	for (y = 0; y < s->h; y++) {
		const double y0 = y / fy, y1 = (y + 1) / fy;
		int Ya = (int)floor(y0), Yb = (int)ceil(y1) - 1;

		if (Yb >= dh)
			Yb = dh - 1;
		for (x = 0; x < s->w; x++) {
			const uint8_t *p = s->px + ((size_t)y * s->w + x) * 4;
			const double x0 = x / fx, x1 = (x + 1) / fx;
			int Xa = (int)floor(x0), Xb = (int)ceil(x1) - 1;

			if (Xb >= dw)
				Xb = dw - 1;
			for (Y = Ya; Y <= Yb; Y++) {
				const double oy = fmin(y1, Y + 1) - fmax(y0, Y);

				if (oy <= 0)
					continue;
				for (X = Xa; X <= Xb; X++) {
					const double ox = fmin(x1, X + 1) - fmax(x0, X);
					double *a = acc + ((size_t)Y * dw + X) * 5;
					double wgt;

					if (ox <= 0)
						continue;
					wgt = ox * oy;
					a[4] += wgt;
					a[3] += wgt * p[3];
					for (c = 0; c < 3; c++)
						a[c] += wgt * (aw ? p[3] : 1.0) * p[c];
				}
			}
		}
	}
	for (Y = 0; Y < dh; Y++)
		for (X = 0; X < dw; X++) {
			const double *a = acc + ((size_t)Y * dw + X) * 5;
			uint8_t *o = d->px + ((size_t)Y * dw + X) * 4;

			for (c = 0; c < 3; c++) {
				const double v = aw ? (a[3] > 0 ? a[c] / a[3] : 0) : a[c] / a[4];

				o[c] = (uint8_t)fmin(255, floor(v + 0.5));
			}
			o[3] = (uint8_t)fmin(255, floor(a[3] / a[4] + 0.5));
		}
	free(acc);
}

/* the displayed picture of a stored one under EXIF orientation o: displayed pixel (X, Y) of W x H comes from the
   stored pixel (written from the table of the EXIF standard: the 0th row / column of the stored picture is the
   displayed ... side) */
static void orient_ref(const pic *s, int o, pic *d)
{
	const int sw = s->w, sh = s->h;
	const int W = o >= 5 ? sh : sw, H = o >= 5 ? sw : sh;
	int X, Y;

	d->w = W;
	d->h = H;
	d->px = (uint8_t *)malloc((size_t)W * H * 4);
	for (Y = 0; Y < H; Y++)
		for (X = 0; X < W; X++) {
			int x, y;

			switch (o) {
			case 2: x = sw - 1 - X; y = Y; break;            /* row 0 top, column 0 right */
			case 3: x = sw - 1 - X; y = sh - 1 - Y; break;   /* row 0 bottom, column 0 right */
			case 4: x = X; y = sh - 1 - Y; break;            /* row 0 bottom, column 0 left */
			case 5: x = Y; y = X; break;                     /* row 0 left, column 0 top */
			case 6: x = Y; y = sh - 1 - X; break;            /* row 0 right, column 0 top */
			case 7: x = sw - 1 - Y; y = sh - 1 - X; break;   /* row 0 right, column 0 bottom */
			case 8: x = sw - 1 - Y; y = X; break;            /* row 0 left, column 0 bottom */
			default: x = X; y = Y; break;
			}
			memcpy(d->px + ((size_t)Y * W + X) * 4, s->px + ((size_t)y * sw + x) * 4, 4);
		}
}

static void fit_ref(int w, int h, int bw, int bh, int *ow, int *oh)
{
	double s;

	if (w <= bw && h <= bh) {
		*ow = w;
		*oh = h;
		return;
	}
	if ((double)w / h >= (double)bw / bh) {
		*ow = bw;
		s = (double)h * bw / w;
		*oh = (int)floor(s + 0.5);
	} else {
		*oh = bh;
		s = (double)w * bh / h;
		*ow = (int)floor(s + 0.5);
	}
	if (*ow < 1)
		*ow = 1;
	if (*oh < 1)
		*oh = 1;
}

/* a PNM picture (P5 gray / P6 RGB, MAXVAL 255) from a stream, as RGBA */
static int read_pnm(FILE *f, pic *p)
{
	char magic[3] = { 0, 0, 0 };
	int v[3], k = 0, c, ch;
	size_t i, n;
	uint8_t *raw;

	memset(p, 0, sizeof(*p));
	if (fread(magic, 1, 2, f) != 2 || magic[0] != 'P' || (magic[1] != '5' && magic[1] != '6'))
		return -1;
	ch = magic[1] == '6' ? 3 : 1;
	while (k < 3) {
		c = fgetc(f);
		if (c == EOF)
			return -1;
		if (c == '#') {
			while ((c = fgetc(f)) != EOF && c != '\n')
				;
			continue;
		}
		if (c >= '0' && c <= '9') {
			v[k] = c - '0';
			while ((c = fgetc(f)) >= '0' && c <= '9')
				v[k] = v[k] * 10 + c - '0';
			k++;
		}
	}
	if (v[0] < 1 || v[1] < 1 || v[2] != 255)
		return -1;
	n = (size_t)v[0] * v[1];
	if (!(raw = (uint8_t *)malloc(n * ch)) || fread(raw, 1, n * ch, f) != n * ch) {
		free(raw);
		return -1;
	}
	p->w = v[0];
	p->h = v[1];
	p->px = (uint8_t *)malloc(n * 4);
	for (i = 0; i < n; i++) {
		p->px[4 * i] = raw[i * ch];
		p->px[4 * i + 1] = raw[i * ch + (ch == 3 ? 1 : 0)];
		p->px[4 * i + 2] = raw[i * ch + (ch == 3 ? 2 : 0)];
		p->px[4 * i + 3] = 255;
	}
	free(raw);
	return 0;
}

/* one command's first output line */
static int first_line(const char *cmd, char *out, int len)
{
	FILE *f = popen(cmd, "r");
	int rc;

	if (!f)
		return -1;
	rc = read_line(f, out, len);
	pclose(f);
	return rc;
}

/* a chroma plane's value at luma pixel (x, y): centred chroma; a halved axis interpolated linearly between the two
   nearest samples (3/4 the nearer, 1/4 the farther; the edges repeat), other ratios repeated */
static double chroma_at(const uint8_t *c, int cw, int ch, int hs, int vs, int x, int y)
{
	int u0 = x / hs, v0 = y / vs, u1, v1;
	double fu = 0, fv = 0;

	if (hs == 2) {
		const double u = x / 2.0 - 0.25;

		u0 = (int)floor(u);
		fu = u - u0;
	}
	if (vs == 2) {
		const double v = y / 2.0 - 0.25;

		v0 = (int)floor(v);
		fv = v - v0;
	}
	u1 = u0 + 1;
	v1 = v0 + 1;
	u0 = u0 < 0 ? 0 : u0 >= cw ? cw - 1 : u0;
	u1 = u1 < 0 ? 0 : u1 >= cw ? cw - 1 : u1;
	v0 = v0 < 0 ? 0 : v0 >= ch ? ch - 1 : v0;
	v1 = v1 < 0 ? 0 : v1 >= ch ? ch - 1 : v1;
	return (1 - fu) * (1 - fv) * c[(size_t)v0 * cw + u0] + fu * (1 - fv) * c[(size_t)v0 * cw + u1] +
	       (1 - fu) * fv * c[(size_t)v1 * cw + u0] + fu * fv * c[(size_t)v1 * cw + u1];
}

static uint8_t clamp_round(double v)
{
	return v <= 0 ? 0 : v >= 255 ? 255 : (uint8_t)floor(v + 0.5);
}

/* ffmpeg's decode of a JPEG: its planes (native format, no rotation), made RGB here (JFIF / libjpeg's way, see the
   top) and turned as EXIF orientation o shows them */
static int jpeg_ref(const char *path, int o, pic *out)
{
	static const struct {
		const char *name;
		int hs, vs, kind;                /* kind 0 YCbCr, 1 gray, 2 planar G B R */
	} fmts[] = {
		{ "yuvj420p", 2, 2, 0 }, { "yuvj422p", 2, 1, 0 }, { "yuvj444p", 1, 1, 0 }, { "yuvj440p", 1, 2, 0 },
		{ "yuvj411p", 4, 1, 0 }, { "gray", 1, 1, 1 }, { "gbrp", 1, 1, 2 },
	};
	char q[2048], cmd[4096], line[256], pf[64];
	FILE *f;
	int w, h, k, cw, ch, x, y;
	size_t ysz, csz, want, got;
	uint8_t *raw;
	pic s;

	memset(out, 0, sizeof(*out));
	shell_quote(q, sizeof(q), path);
	snprintf(cmd, sizeof(cmd), "ffprobe -v error -select_streams v:0 -show_entries stream=width,height,pix_fmt -of "
	         "csv=p=0 %s 2>/dev/null", q);
	if (first_line(cmd, line, sizeof(line)) != 0 || sscanf(line, "%d,%d,%63s", &w, &h, pf) != 3 || w < 1 || h < 1)
		return -1;
	for (k = 0; k < (int)(sizeof(fmts) / sizeof(fmts[0])); k++)
		if (!strcmp(pf, fmts[k].name))
			break;
	if (k == (int)(sizeof(fmts) / sizeof(fmts[0]))) {
		printf("NOTE %s: ffmpeg's planes are %s (not read here)\n", path, pf);
		return -1;
	}
	cw = (w + fmts[k].hs - 1) / fmts[k].hs;
	ch = (h + fmts[k].vs - 1) / fmts[k].vs;
	ysz = (size_t)w * h;
	csz = fmts[k].kind == 1 ? 0 : fmts[k].kind == 2 ? ysz : (size_t)cw * ch;
	want = ysz + 2 * csz;
	snprintf(cmd, sizeof(cmd), "ffmpeg -nostdin -hide_banner -loglevel error -noautorotate -i %s -frames:v 1 -f rawvideo "
	         "-pix_fmt %s - 2>/dev/null", q, pf);
	if (!(raw = (uint8_t *)malloc(want + 1)) || !(f = popen(cmd, "r"))) {
		free(raw);
		return -1;
	}
	got = fread(raw, 1, want + 1, f);
	pclose(f);
	if (got != want) {
		free(raw);
		return -1;
	}
	s.w = w;
	s.h = h;
	s.px = (uint8_t *)malloc(ysz * 4);
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			const size_t i = (size_t)y * w + x;
			uint8_t *d = s.px + 4 * i;

			if (fmts[k].kind == 1) {
				d[0] = d[1] = d[2] = raw[i];
			} else if (fmts[k].kind == 2) {
				d[0] = raw[2 * ysz + i];
				d[1] = raw[i];
				d[2] = raw[ysz + i];
			} else {
				const double Y = raw[i];
				const double cb = chroma_at(raw + ysz, cw, ch, fmts[k].hs, fmts[k].vs, x, y) - 128.0;
				const double cr = chroma_at(raw + ysz + csz, cw, ch, fmts[k].hs, fmts[k].vs, x, y) - 128.0;

				d[0] = clamp_round(Y + 1.402 * cr);
				d[1] = clamp_round(Y - 0.344136 * cb - 0.714136 * cr);
				d[2] = clamp_round(Y + 1.772 * cb);
			}
			d[3] = 255;
		}
	free(raw);
	orient_ref(&s, o, out);
	pic_free(&s);
	return 0;
}

/* libjpeg-turbo's decode (djpeg: its accurate integer IDCT and fancy upsampling), turned by orientation o */
static int djpeg_ref(const char *path, int o, pic *out)
{
	char q[2048], cmd[4096];
	FILE *f;
	pic s;
	int rc;

	memset(out, 0, sizeof(*out));
	shell_quote(q, sizeof(q), path);
	snprintf(cmd, sizeof(cmd), "djpeg -dct int %s 2>/dev/null", q);
	if (!(f = popen(cmd, "r")))
		return -1;
	rc = read_pnm(f, &s);
	pclose(f);
	if (rc != 0)
		return -1;
	orient_ref(&s, o, out);
	pic_free(&s);
	return 0;
}

typedef struct {
	double psnr;
	int maxdiff;
	long ndiff;
} cmpres;

enum { CMP_RGB, CMP_VISIBLE, CMP_PREMUL };

/* RGB: colour only; VISIBLE: alpha always, colour where the reference is not fully transparent; PREMUL: colour x
   alpha / 255 and alpha */
static cmpres compare(const pic *a, const pic *b, int mode)
{
	cmpres r = { 0, 0, 0 };
	double se = 0;
	long n = 0;
	size_t i, np;
	int c;

	if (a->w != b->w || a->h != b->h) {
		r.psnr = -1;
		r.maxdiff = 256;
		return r;
	}
	np = (size_t)a->w * a->h;
	for (i = 0; i < np; i++) {
		const uint8_t *p = a->px + 4 * i, *q = b->px + 4 * i;

		for (c = 0; c < 4; c++) {
			int va = p[c], vb = q[c], d;

			if (c == 3 && mode == CMP_RGB)
				continue;
			if (c < 3 && mode == CMP_VISIBLE && q[3] == 0)
				continue;
			if (c < 3 && mode == CMP_PREMUL) {
				va = (p[c] * p[3] + 127) / 255;
				vb = (q[c] * q[3] + 127) / 255;
			}
			d = va > vb ? va - vb : vb - va;
			if (d > r.maxdiff)
				r.maxdiff = d;
			if (d)
				r.ndiff++;
			se += (double)d * d;
			n++;
		}
	}
	r.psnr = se == 0 ? 99.0 : 10.0 * log10(255.0 * 255.0 * n / se);
	return r;
}

/* the luma (BT.601 weights of R, G, B) only: PSNR, maxdiff rounded */
static cmpres compare_luma(const pic *a, const pic *b)
{
	cmpres r = { -1, 256, 0 };
	double se = 0, mx = 0;
	size_t i, np;

	if (a->w != b->w || a->h != b->h)
		return r;
	np = (size_t)a->w * a->h;
	for (i = 0; i < np; i++) {
		const uint8_t *p = a->px + 4 * i, *q = b->px + 4 * i;
		const double d = 0.299 * (p[0] - q[0]) + 0.587 * (p[1] - q[1]) + 0.114 * (p[2] - q[2]);

		se += d * d;
		if (fabs(d) > mx)
			mx = fabs(d);
		if (fabs(d) >= 0.5)
			r.ndiff++;
	}
	r.maxdiff = (int)floor(mx + 0.5);
	r.psnr = se == 0 ? 99.0 : 10.0 * log10(255.0 * 255.0 * np / se);
	return r;
}

/* ---- the list --------------------------------------------------------------------------------------------------- */
typedef struct {
	char name[96], fmt[8], truth[96], expect[16];
	long bytes;
	int w, h, orient, lossless;
} entry;

static entry *list;
static int nlist;

static int load_list(void)
{
	char path[1200], line[1024];
	FILE *f;

	snprintf(path, sizeof(path), "%s/images.tsv", images_dir);
	if (!(f = fopen(path, "r")))
		return -1;
	while (read_line(f, line, sizeof(line)) == 0) {
		entry e;
		char *fld[10], *s = line;
		int k = 0;

		if (!line[0])
			continue;
		memset(&e, 0, sizeof(e));
		while (k < 10) {
			fld[k++] = s;
			s = strchr(s, '\t');
			if (!s)
				break;
			*s++ = 0;
		}
		if (k < 10)
			continue;
		snprintf(e.name, sizeof(e.name), "%s", fld[0]);
		e.bytes = atol(fld[1]);
		snprintf(e.fmt, sizeof(e.fmt), "%s", fld[2]);
		e.w = atoi(fld[3]);
		e.h = atoi(fld[4]);
		e.orient = atoi(fld[5]);
		snprintf(e.truth, sizeof(e.truth), "%s", fld[6]);
		snprintf(e.expect, sizeof(e.expect), "%s", fld[7]);
		e.lossless = atoi(fld[8]);
		list = (entry *)realloc(list, (size_t)(nlist + 1) * sizeof(entry));
		list[nlist++] = e;
	}
	fclose(f);
	return nlist > 0 ? 0 : -1;
}

static void path_of(char *out, size_t len, const char *name)
{
	snprintf(out, len, "%s/%s", images_dir, name);
}

/* ---- one decode with its memory --------------------------------------------------------------------------------- */
typedef struct {
	int rc;
	mp_image img;
	char err[160];
	int64_t peak, need;
	int have_need;
} result;

static void load(const char *path, int bw, int bh, result *r)
{
	img_reader rd;
	img_hdr h;
	char why[160];
	int64_t live0;

	memset(r, 0, sizeof(*r));
	/* the estimate, as mp_image_load works it out */
	if (img_rd_open(&rd, path, IMG_READ_BLOCK) == 0) {
		if (img_probe(&rd, &h, why, sizeof(why)) == 0) {
			int ow = h.orient >= 5 ? h.h : h.w, oh = h.orient >= 5 ? h.w : h.h, tw, th;

			img_fit(ow, oh, bw, bh, &tw, &th);
			r->need = img_need_bytes(&h, h.orient >= 5 ? th : tw, h.orient >= 5 ? tw : th);
			r->have_need = 1;
		}
		img_rd_close(&rd);
	}
	img_mem_stats(&live0, NULL, NULL);
	img_mem_peak_reset();
	r->rc = mp_image_load(path, bw, bh, &r->img, r->err, sizeof(r->err));
	img_mem_stats(NULL, &r->peak, NULL);
	r->peak -= live0;
}

static int to_pic(const mp_image *m, pic *p)
{
	p->w = m->width;
	p->h = m->height;
	p->px = (uint8_t *)malloc((size_t)m->width * m->height * 4);
	if (!p->px)
		return -1;
	memcpy(p->px, m->rgba, (size_t)m->width * m->height * 4);
	return 0;
}

/* ---- the checks of one picture ------------------------------------------------------------------------------ */

static int has_alpha_ref(const pic *p)
{
	size_t i;

	for (i = 0; i < (size_t)p->w * p->h; i++)
		if (p->px[4 * i + 3] != 255)
			return 1;
	return 0;
}

static void check_memory(const char *what, const result *r)
{
	CHECK(r->have_need, "%s: no estimate", what);
	CHECK(r->peak <= r->need, "%s: peak %lld bytes above the estimate %lld", what, (long long)r->peak,
	      (long long)r->need);
	CHECK(r->need <= r->peak + r->peak / 4 + (4 << 20), "%s: estimate %lld far above the peak %lld", what,
	      (long long)r->need, (long long)r->peak);
}

/* the corner markers of a chart (its .chart file) at their corners of a picture as displayed */
static int check_markers(const char *what, const char *chart, const pic *o, int quiet)
{
	char path[1200], line[256];
	FILE *f;
	int W = 0, H = 0, bad = 0;

	snprintf(path, sizeof(path), "%s/%s.chart", images_dir, chart);
	if (!(f = fopen(path, "r")))
		return -1;
	while (read_line(f, line, sizeof(line)) == 0) {
		char name[8];
		int x, y, r, g, b, m;

		if (sscanf(line, "size %d %d", &W, &H) == 2)
			continue;
		if (sscanf(line, "marker %7s %d %d %d %d %d %d", name, &x, &y, &r, &g, &b, &m) != 7 || W <= 0)
			continue;
		{
			const double sx = (double)o->w / W, sy = (double)o->h / H;
			const int ms = (int)(m * (sx < sy ? sx : sy));
			const int cx = (int)(x * sx), cy = (int)(y * sy), rad = ms / 8;
			long sum[3] = { 0, 0, 0 }, n = 0;
			int dx, dy, c;

			if (ms < 8)
				continue;                /* (too small to tell after scaling) */
			for (dy = -rad; dy <= rad; dy++)
				for (dx = -rad; dx <= rad; dx++) {
					const int X = cx + dx, Y = cy + dy;

					if (X < 0 || Y < 0 || X >= o->w || Y >= o->h)
						continue;
					for (c = 0; c < 3; c++)
						sum[c] += o->px[((size_t)Y * o->w + X) * 4 + c];
					n++;
				}
			if (!n)
				continue;
			for (c = 0; c < 3; c++) {
				const int want = c == 0 ? r : c == 1 ? g : b, got = (int)(sum[c] / n);

				if (abs(got - want) > MARKER_TOL) {
					bad++;
					if (!quiet)
						fail("%s: marker %s at (%d, %d) is (%ld, %ld, %ld), not (%d, %d, %d)", what, name, cx, cy,
						     sum[0] / n, sum[1] / n, sum[2] / n, r, g, b);
					break;
				}
			}
			if (!quiet && c == 3)
				pass();
		}
	}
	fclose(f);
	return bad;
}

/* the references of one picture, made once for all its decodes */
typedef struct {
	int state;                           /* 0 not made yet, 1 made, -1 could not be made */
	int jpeg, alpha;
	pic ref;                             /* the reference decode as displayed: ffmpeg's (JPEG: its planes, see the top) */
	pic lj;                              /* JPEG: libjpeg-turbo's djpeg (pictures decoded at full size) */
	pic ffrgba;                          /* JPEG: ffmpeg's own RGBA (pictures decoded at full size) */
	char pam[1200];                      /* ref as a PAM file, the input of ffmpeg's area scaler */
} refset;

static int make_refs(const entry *e, const char *path, refset *R)
{
	if (R->state)
		return R->state;
	R->state = -1;
	R->jpeg = !strcmp(e->fmt, "JPEG");
	if (R->jpeg) {
		if (jpeg_ref(path, e->orient, &R->ref) != 0) {
			fail("%s: no ffmpeg planes", e->name);
			return -1;
		}
		if ((int64_t)e->w * e->h <= FULL_MAX_PIXELS) {
			if (djpeg_ref(path, e->orient, &R->lj) != 0)
				fail("%s: no djpeg decode", e->name);
			if (ffmpeg_pic(path, NULL, 0, &R->ffrgba) != 0)
				fail("%s: no ffmpeg RGBA", e->name);
		}
	} else if (ffmpeg_pic(path, NULL, !strcmp(e->fmt, "PNG") && strstr(e->name, "16_") != NULL, &R->ref) != 0) {
		fail("%s: no ffmpeg decode", e->name);
		return -1;
	}
	CHECK(R->ref.w == e->w && R->ref.h == e->h, "%s: ffmpeg's decode is %d x %d, the list says %d x %d", e->name,
	      R->ref.w, R->ref.h, e->w, e->h);
	R->alpha = has_alpha_ref(&R->ref);
	snprintf(R->pam, sizeof(R->pam), "%s/ref.pam", work_dir);
	write_pam(R->pam, R->ref.px, R->ref.w, R->ref.h);
	R->state = 1;
	return 1;
}

static void free_refs(refset *R)
{
	pic_free(&R->ref);
	pic_free(&R->lj);
	pic_free(&R->ffrgba);
	if (R->pam[0])
		unlink(R->pam);
	memset(R, 0, sizeof(*R));
}

/* pixels of one decode (our output o, displayed) against the references */
static void check_pixels(const entry *e, const refset *R, const char *what, const pic *o, int full)
{
	pic ref, area, truth, tref;
	int i;
	cmpres c;
	char vf[160];

	if (full) {
		if (e->lossless) {
			c = compare(o, &R->ref, CMP_VISIBLE);
			CHECK(c.maxdiff == 0, "%s: full size differs from ffmpeg's (max %d, %ld samples)", what, c.maxdiff,
			      c.ndiff);
		} else {
			cmpres l = { 99, 0, 0 }, f = { 99, 0, 0 };

			c = compare(o, &R->ref, CMP_RGB);
			CHECK(c.psnr >= PSNR_JPEG, "%s: full size %.2f dB against ffmpeg's decode (want %.0f)", what, c.psnr,
			      PSNR_JPEG);
			if (R->lj.px) {
				l = compare(o, &R->lj, CMP_RGB);
				CHECK(l.psnr >= PSNR_JPEG, "%s: full size %.2f dB against libjpeg-turbo's djpeg (want %.0f)", what,
				      l.psnr, PSNR_JPEG);
			}
			if (R->ffrgba.px) {
				f = compare(o, &R->ffrgba, CMP_RGB);
				CHECK(f.psnr >= PSNR_FFRGBA, "%s: full size %.2f dB against ffmpeg's own RGBA (want %.0f)", what,
				      f.psnr, PSNR_FFRGBA);
			}
			printf("JPEG %s ffmpeg=%.2f max=%d djpeg=%.2f max=%d ffrgba=%.2f\n", what, c.psnr, c.maxdiff, l.psnr,
			       l.maxdiff, f.psnr);
		}
	} else {
		box_ref(&R->ref, o->w, o->h, R->alpha, &ref);
		c = compare(o, &ref, R->alpha ? CMP_PREMUL : CMP_RGB);
		if (e->lossless)
			CHECK(c.maxdiff <= 1, "%s: scaled differs from the area average of ffmpeg's decode by %d", what, c.maxdiff);
		else
			CHECK(c.psnr >= PSNR_JPEG, "%s: scaled %.2f dB against the area average of ffmpeg's decode", what, c.psnr);
		pic_free(&ref);
		/* ffmpeg's own area scaler on the reference */
		if (R->alpha)
			snprintf(vf, sizeof(vf), "format=rgba,premultiply=inplace=1,scale=%d:%d:flags=area,unpremultiply=inplace=1",
			         o->w, o->h);
		else
			snprintf(vf, sizeof(vf), "format=gbrp,scale=%d:%d:flags=area+accurate_rnd+full_chroma_int", o->w, o->h);
		memset(&area, 0, sizeof(area));
		if (ffmpeg_pic(R->pam, vf, 0, &area) == 0) {
			c = compare(o, &area, R->alpha ? CMP_PREMUL : CMP_RGB);
			CHECK(c.psnr >= PSNR_AREA, "%s: %.2f dB against ffmpeg's area scaler (want %.0f)", what, c.psnr, PSNR_AREA);
			printf("AREA %s %.2f\n", what, c.psnr);
			pic_free(&area);
		} else {
			fail("%s: no ffmpeg area scale", what);
		}
	}
	/* the chart (or photo) this picture was made from */
	if (strcmp(e->truth, "-") != 0) {
		char tp[1200];

		path_of(tp, sizeof(tp), e->truth);
		memset(&truth, 0, sizeof(truth));
		if (ffmpeg_pic(tp, NULL, 0, &truth) != 0) {
			fail("%s: no truth %s", what, e->truth);
		} else {
			const int photo = !strncmp(e->name, "photo", 5);

			if (truth.w == o->w && truth.h == o->h)
				tref = truth, truth.px = NULL;
			else
				box_ref(&truth, o->w, o->h, 0, &tref);
			c = compare(o, &tref, CMP_RGB);
			if (e->lossless && !strcmp(e->fmt, "GIF")) {
				CHECK(c.psnr >= 30.0, "%s: %.2f dB against the chart (GIF's palette)", what, c.psnr);
			} else if (e->lossless) {
				CHECK(c.maxdiff <= 1, "%s: differs from the chart's area average by %d", what, c.maxdiff);
			} else if (photo) {
				CHECK(c.psnr >= 30.0, "%s: %.2f dB against the photo's source", what, c.psnr);
			} else {
				const cmpres l = compare_luma(o, &tref);

				CHECK(l.psnr >= LUMA_TRUTH, "%s: luma %.2f dB against the chart's (want %.0f)", what, l.psnr,
				      LUMA_TRUTH);
				printf("TRUTHLUMA %s %.2f\n", what, l.psnr);
			}
			/* (a JPEG chart's colours only for the record: its 1-pixel colour detail is lost to the chroma's
			   subsampling by design - the luma above and the decoders' agreement are its checks) */
			printf("%s %s %.2f\n", e->lossless || photo ? "TRUTH" : "TRUTHRGB", what, c.psnr);
			/* orientation: the right one must beat every wrong one clearly */
			if (e->orient > 1 || strstr(e->name, "exif")) {
				double best_wrong = -1;

				for (i = 1; i <= 8; i++) {
					pic wrong, back;

					/* the displayed truth, stored as orientation e->orient would store it, shown as i */
					if (i == e->orient || (e->orient <= 1 && i == 1))
						continue;
					orient_ref(&tref, 1, &back);
					{
						/* what a viewer applying orientation i to the stored picture would show */
						pic stored;
						int inv = e->orient;

						/* stored = the inverse of e->orient applied to the truth: for 1 - 4 and 5, 7 their own
						   inverse; 6 and 8 each other's */
						if (inv == 6)
							inv = 8;
						else if (inv == 8)
							inv = 6;
						orient_ref(&back, inv, &stored);
						orient_ref(&stored, i, &wrong);
						pic_free(&stored);
					}
					pic_free(&back);
					if (wrong.w == o->w && wrong.h == o->h) {
						c = compare(o, &wrong, CMP_RGB);
						if (c.psnr > best_wrong)
							best_wrong = c.psnr;
					}
					pic_free(&wrong);
				}
				c = compare(o, &tref, CMP_RGB);
				CHECK(best_wrong < c.psnr - ORIENT_MARGIN, "%s: orientation %d gives %.2f dB, a wrong one %.2f dB", what,
				      e->orient, c.psnr, best_wrong);
			}
			check_markers(what, e->truth, o, 0);
			pic_free(&tref);
			pic_free(&truth);
		}
	}
}

static int starts(const char *s, const char *p)
{
	return strncmp(s, p, strlen(p)) == 0;
}

/* the outcome the list asks for */
static void check_outcome(const entry *e, const char *what, const result *r, int64_t max_px)
{
	const char *ex = e->expect;

	if (!strcmp(ex, "ok")) {
		CHECK(r->rc == 0, "%s: refused (%s)", what, r->err);
	} else if (!strcmp(ex, "refuse")) {
		CHECK(r->rc != 0 && starts(r->err, "Bild zu groß"), "%s: not refused as too large (rc %d, \"%s\")", what, r->rc,
		      r->err);
	} else if (!strcmp(ex, "big")) {
		const int within = r->have_need && r->need <= img_budget() && (int64_t)e->w * e->h <= max_px;

		if (within)
			CHECK(r->rc == 0, "%s: within the limits but refused (%s)", what, r->err);
		else
			CHECK(r->rc != 0 && starts(r->err, "Bild zu groß"), "%s: beyond the limits but rc %d (%s)", what, r->rc,
			      r->err);
	} else if (!strcmp(ex, "broken")) {
		CHECK(r->rc != 0 && r->err[0], "%s: a broken file decoded", what);
	} else if (!strcmp(ex, "any")) {
		CHECK(r->rc == 0 || r->err[0], "%s: refused without a reason", what);
	} else if (!strcmp(ex, "empty")) {
		CHECK(r->rc != 0 && !strcmp(r->err, "Datei ist leer"), "%s: \"%s\" instead of \"Datei ist leer\"", what, r->err);
	} else if (!strcmp(ex, "nopic")) {
		CHECK(r->rc != 0 && !strcmp(r->err, "kein Bild"), "%s: \"%s\" instead of \"kein Bild\"", what, r->err);
	} else if (!strcmp(ex, "unsupported")) {
		CHECK(r->rc != 0 && strstr(r->err, "wird noch nicht unterstützt"), "%s: \"%s\" is not \"... wird noch nicht "
		      "unterstützt\"", what, r->err);
	} else {
		fail("%s: unknown expectation %s", what, ex);
	}
}

static int is_readable(const entry *e)
{
	return !strcmp(e->expect, "ok") || !strcmp(e->expect, "big") ||
	       (!strcmp(e->expect, "refuse") && e->w <= IMG_MAX_SIDE && e->h <= IMG_MAX_SIDE);
}

static void check_entry(const entry *e)
{
	static const int boxes[3][2] = { { 1920, 1080 }, { 256, 256 }, { 97, 333 } };
	char path[1200], what[200], fmt[16];
	int64_t max_px = img_max_pixels();
	int i, w, h, rc;
	result r;
	refset R;

	memset(&R, 0, sizeof(R));
	path_of(path, sizeof(path), e->name);
	/* the header (only the header: a file damaged after it has its size; one cut inside it has none) */
	rc = mp_image_info(path, &w, &h, fmt, sizeof(fmt));
	if (is_readable(e))
		CHECK(rc == 0 && w == e->w && h == e->h && !strcmp(fmt, e->fmt), "%s: info %d: %d x %d %s, the list says %d x "
		      "%d %s", e->name, rc, w, h, fmt, e->w, e->h, e->fmt);
	else if (!strcmp(e->name, "trunc_hdr.jpg"))
		CHECK(rc < 0, "%s: info of a file cut in its header gave %d", e->name, rc);
	else if (!strcmp(e->expect, "broken"))
		CHECK(rc < 0 || (w == e->w && h == e->h && !strcmp(fmt, e->fmt)), "%s: info %d: %d x %d %s - neither refused "
		      "nor the header's %d x %d %s", e->name, rc, w, h, fmt, e->w, e->h, e->fmt);
	else if (strcmp(e->expect, "any") != 0)
		CHECK(rc < 0, "%s: info of an unreadable file gave %d", e->name, rc);
	/* the decodes */
	for (i = -1; i < 3; i++) {
		int bw, bh, ew, eh, full = i < 0;

		if (full) {
			if ((int64_t)e->w * e->h > FULL_MAX_PIXELS)
				continue;
			bw = bh = IMG_MAX_SIDE;
		} else {
			bw = boxes[i][0];
			bh = boxes[i][1];
			if ((int64_t)e->w * e->h > 10000000 && i == 2)
				continue;                /* (the big ones: two boxes) */
		}
		snprintf(what, sizeof(what), "%s @%dx%d", e->name, bw, bh);
		load(path, bw, bh, &r);
		check_outcome(e, what, &r, max_px);
		if (r.rc != 0 && r.have_need)
			CHECK(r.peak <= img_share_limit(r.need), "%s: refused after taking %lld bytes (its share's limit %lld)",
			      what, (long long)r.peak, (long long)img_share_limit(r.need));
		if (r.rc != 0 && (!strcmp(e->name, "pngbomb.png") || !strcmp(e->name, "pngidatlie.png")))
			CHECK(!strcmp(r.err, "Bild ist beschädigt"), "%s: \"%s\" instead of \"Bild ist beschädigt\"", what, r.err);
		if (r.rc == 0) {
			pic o;

			fit_ref(e->w, e->h, bw, bh, &ew, &eh);
			CHECK(r.img.width == ew && r.img.height == eh, "%s: %d x %d, the box allows %d x %d", what, r.img.width,
			      r.img.height, ew, eh);
			CHECK(r.img.width <= bw && r.img.height <= bh, "%s: larger than the box", what);
			CHECK(r.img.src_width == e->w && r.img.src_height == e->h, "%s: source %d x %d, the list says %d x %d", what,
			      r.img.src_width, r.img.src_height, e->w, e->h);
			CHECK(!strcmp(r.img.format, e->fmt), "%s: format %s", what, r.img.format);
			check_memory(what, &r);
			printf("MEM %s peak=%lld need=%lld px=%lld\n", what, (long long)r.peak, (long long)r.need,
			       (long long)e->w * e->h);
			if (r.img.width == ew && r.img.height == eh && to_pic(&r.img, &o) == 0) {
				if (strcmp(e->expect, "any") != 0 && make_refs(e, path, &R) > 0)
					check_pixels(e, &R, what, &o, full);
				pic_free(&o);
			}
		}
		mp_image_free(&r.img);
		CHECK(r.img.rgba == NULL && r.img.width == 0, "%s: mp_image_free left the picture", what);
	}
	free_refs(&R);
}

/* JPEG: the streamed rows equal stb_image's own whole decode (stbi_load's way), oriented by the test - but for one
   column of 4:2:2 pictures: stb_image's stbi__resample_row_h_2 weights the second-to-last pixel of a row 3:1 towards
   the wrong chroma sample; the module corrects it (libjpeg's way), so there it must be nearer ffmpeg's decode */
static void check_stb_equal(const entry *e)
{
	char path[1200], what[200];
	FILE *f;
	uint8_t *data, *px;
	long n;
	int w, h, comp, slip = -1;
	result r;
	pic s, so;
	size_t i;

	if (strcmp(e->fmt, "JPEG") || strcmp(e->expect, "ok") || (int64_t)e->w * e->h > FULL_MAX_PIXELS)
		return;
	path_of(path, sizeof(path), e->name);
	snprintf(what, sizeof(what), "%s stb", e->name);
	{
		img_reader rd;
		img_hdr hh;
		char why[160];

		if (img_rd_open(&rd, path, IMG_INFO_BLOCK) == 0) {
			if (img_probe(&rd, &hh, why, sizeof(why)) == 0 && hh.ncomp == 3) {
				const int hm = hh.hs[0] > hh.hs[1] ? hh.hs[0] : hh.hs[1], vm = hh.vs[0] > hh.vs[1] ? hh.vs[0] : hh.vs[1];

				if (hm / hh.hs[1] == 2 && vm / hh.vs[1] == 1 && e->orient == 1)
					slip = 2 * ((hh.w + 1) / 2) - 2;   /* the column (stored = displayed for orientation 1) */
			}
			img_rd_close(&rd);
		}
	}
	if (!(f = fopen(path, "rb")))
		return;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	data = (uint8_t *)malloc((size_t)n);
	if (fread(data, 1, (size_t)n, f) != (size_t)n) {
		fclose(f);
		free(data);
		return;
	}
	fclose(f);
	px = img_stb_load_mem(data, (int)n, &w, &h, &comp);
	free(data);
	if (!px) {
		fail("%s: stb_image's own decode failed", what);
		return;
	}
	s.w = w;
	s.h = h;
	s.px = (uint8_t *)malloc((size_t)w * h * 4);
	for (i = 0; i < (size_t)w * h; i++) {
		const uint8_t *p = px + i * comp;

		s.px[4 * i] = p[0];
		s.px[4 * i + 1] = comp >= 3 ? p[1] : p[0];
		s.px[4 * i + 2] = comp >= 3 ? p[2] : p[0];
		s.px[4 * i + 3] = 255;
	}
	img_free(px);
	orient_ref(&s, e->orient, &so);
	pic_free(&s);
	load(path, IMG_MAX_SIDE, IMG_MAX_SIDE, &r);
	if (r.rc == 0) {
		pic o;
		cmpres c;

		to_pic(&r.img, &o);
		if (slip < 0) {
			c = compare(&o, &so, CMP_VISIBLE);
			CHECK(c.maxdiff == 0, "%s: the streamed decode differs from stb_image's own (max %d, %ld samples)", what,
			      c.maxdiff, c.ndiff);
		} else if (o.w == so.w && o.h == so.h) {
			pic ff;
			long other = 0;
			int ours = 0, stbs = 0, x, y, k;

			for (y = 0; y < o.h; y++)
				for (x = 0; x < o.w; x++)
					if (x != slip && memcmp(o.px + ((size_t)y * o.w + x) * 4, so.px + ((size_t)y * o.w + x) * 4, 4))
						other++;
			CHECK(other == 0, "%s: the streamed decode differs from stb_image's own in %ld pixels besides column %d",
			      what, other, slip);
			if (jpeg_ref(path, e->orient, &ff) == 0 && ff.w == o.w && ff.h == o.h) {
				for (y = 0; y < o.h; y++)
					for (k = 0; k < 3; k++) {
						const size_t at = ((size_t)y * o.w + slip) * 4 + k;
						const int d1 = abs(o.px[at] - ff.px[at]), d2 = abs(so.px[at] - ff.px[at]);

						ours = d1 > ours ? d1 : ours;
						stbs = d2 > stbs ? d2 : stbs;
					}
				CHECK(ours <= 3, "%s: column %d is %d off ffmpeg's decode (stb_image's own: %d)", what, slip, ours,
				      stbs);
				printf("SLIP %s column %d: ours %d off ffmpeg's decode, stb_image's %d\n", what, slip, ours, stbs);
			} else {
				fail("%s: no ffmpeg planes", what);
			}
			pic_free(&ff);
		} else {
			fail("%s: %d x %d, stb_image's %d x %d", what, o.w, o.h, so.w, so.h);
		}
		pic_free(&o);
	} else {
		fail("%s: refused (%s)", what, r.err);
	}
	mp_image_free(&r.img);
	pic_free(&so);
}

/* the pictures refused for memory need more than the budget: decoded with the limits lifted */
static void check_refusals_justified(void)
{
	int i;

	for (i = 0; i < nlist; i++) {
		const entry *e = &list[i];
		char path[1200], what[200];
		result r;

		if ((strcmp(e->expect, "refuse") && strcmp(e->expect, "big")) || e->w > IMG_MAX_SIDE || e->h > IMG_MAX_SIDE ||
		    !strcmp(e->name, "big16000.jpg") || !strcmp(e->name, "pngbig16000.png"))
			continue;
		path_of(path, sizeof(path), e->name);
		load(path, 1920, 1080, &r);
		mp_image_free(&r.img);
		if (!r.have_need || r.need <= IMG_BUDGET_BYTES)
			continue;                    /* (not refused for its memory) */
		snprintf(what, sizeof(what), "%s unlimited", e->name);
		img_set_budget(1LL << 40);
		img_set_max_pixels(1LL << 40);
		load(path, 1920, 1080, &r);
		img_set_budget(0);
		img_set_max_pixels(PROPOSED_MAX_PIXELS);
		CHECK(r.rc == 0, "%s: does not decode even without limits (%s)", what, r.err);
		if (r.rc == 0) {
			check_memory(what, &r);
			CHECK(r.peak > IMG_BUDGET_BYTES * 9 / 10, "%s: refused for %lld MB but its peak is %lld MB", what,
			      (long long)(r.need >> 20), (long long)(r.peak >> 20));
			printf("MEM %s peak=%lld need=%lld px=%lld\n", what, (long long)r.peak, (long long)r.need,
			       (long long)e->w * e->h);
		}
		mp_image_free(&r.img);
	}
}

/* ---- the limits -------------------------------------------------------------------------------------------- */
static void check_limits(void)
{
	char path[1200];
	result r;

	path_of(path, sizeof(path), "jpeg420_8000x8000.jpg");
	img_set_max_pixels(MP_IMAGE_MAX_PIXELS);
	load(path, 1920, 1080, &r);
	if ((int64_t)8000 * 8000 > MP_IMAGE_MAX_PIXELS)
		CHECK(r.rc != 0 && starts(r.err, "Bild zu groß"), "8000 x 8000 under MP_IMAGE_MAX_PIXELS %lld: rc %d (%s)",
		      (long long)MP_IMAGE_MAX_PIXELS, r.rc, r.err);
	else
		CHECK(r.rc == 0, "8000 x 8000 under MP_IMAGE_MAX_PIXELS: refused (%s)", r.err);
	mp_image_free(&r.img);
	img_set_max_pixels(PROPOSED_MAX_PIXELS);
	load(path, 1920, 1080, &r);
	CHECK(r.rc == 0 && r.need <= IMG_BUDGET_BYTES, "8000 x 8000 JPEG 4:2:0 under the proposed limit: rc %d (%s), "
	      "need %lld MB", r.rc, r.err, (long long)(r.need >> 20));
	printf("LIMIT jpeg420_8000x8000 need=%lld peak=%lld\n", (long long)r.need, (long long)r.peak);
	mp_image_free(&r.img);
}

/* ---- the thumbnail cache ------------------------------------------------------------------------------------- */

static int copy_file(const char *from, const char *to)
{
	FILE *a = fopen(from, "rb"), *b = fopen(to, "wb");
	char buf[65536];
	size_t n;
	int ok = a && b;

	while (ok && (n = fread(buf, 1, sizeof(buf), a)) > 0)
		ok = fwrite(buf, 1, n, b) == n;
	if (a)
		fclose(a);
	if (b)
		ok = fclose(b) == 0 && ok;
	return ok ? 0 : -1;
}

static int set_mtime(const char *path, long t)
{
	struct timeval tv[2];

	tv[0].tv_sec = tv[1].tv_sec = t;
	tv[0].tv_usec = tv[1].tv_usec = 0;
	return utimes(path, tv);
}

static int same_image(const mp_image *a, const mp_image *b)
{
	return a->width == b->width && a->height == b->height && a->src_width == b->src_width &&
	       a->src_height == b->src_height && !strcmp(a->format, b->format) && a->rgba && b->rgba &&
	       !memcmp(a->rgba, b->rgba, (size_t)a->width * a->height * 4);
}

static int count_files(const char *dir, const char *tail)
{
	mp_dirent e[4096];
	int n = mp_listdir(dir, e, 4096), i, k = 0;
	const size_t t = strlen(tail);

	for (i = 0; i < n; i++) {
		const size_t l = strlen(e[i].name);

		if (!e[i].is_dir && l >= t && !strcmp(e[i].name + l - t, tail))
			k++;
	}
	return k;
}

typedef struct {
	char paths[10][1200];
	mp_image ref[10];
	int bad;
} thread_job;

static void thumb_worker(void *arg)
{
	thread_job *j = (thread_job *)arg;
	int k;

	for (k = 0; k < 30; k++) {
		mp_image t;
		const int i = (k * 7 + 3) % 10;

		if (mp_image_thumb(j->paths[i], 200, &t) != 0 || !same_image(&t, &j->ref[i]))
			__atomic_add_fetch(&j->bad, 1, __ATOMIC_RELAXED);
		mp_image_free(&t);
	}
}

static void check_thumbs(void)
{
	static const char *src[10] = { "jpeg420_640x480.jpg", "png_rgba_640x480.png", "gif_640x480.gif",
		"bmp24_640x480.bmp", "exif_o6_II.jpg", "exif_o3_MM.jpg", "jpegprog420_640x480.jpg", "png_pal_640x480.png",
		"chart_1920x1080.png", "photo_12mp_o6.jpg" };
	char dir[1200], tdir[1200], p[1200], cf[1200], cf2[1200], s[1200];
	mp_image a, b, c;
	thread_job job;
	mp_thread *th[4];
	int i, hits0, made0, rem0, hits, made, rem;
	long t0 = 1700000000;

	snprintf(dir, sizeof(dir), "%s/thumbpics", work_dir);
	mkdir(dir, 0755);
	snprintf(tdir, sizeof(tdir), "%s/thumbs", mp_data_dir());
	/* copies of the pictures, so that the test may change them */
	for (i = 0; i < 10; i++) {
		path_of(s, sizeof(s), src[i]);
		snprintf(p, sizeof(p), "%s/%02d_%s", dir, i, src[i]);
		CHECK(copy_file(s, p) == 0, "thumbs: copy of %s", src[i]);
		set_mtime(p, t0 + i);
		snprintf(job.paths[i], sizeof(job.paths[i]), "%s", p);
	}
	/* a stale temporary file of a cut write: removed when the cache first counts its folder */
	mkdir(mp_data_dir(), 0755);
	mkdir(tdir, 0755);
	snprintf(s, sizeof(s), "%s/0123456789abcdef-200.tmb.tmp", tdir);
	{
		FILE *f = fopen(s, "wb");

		if (f) {
			fputs("cut short", f);
			fclose(f);
		}
	}
	img_thumb_set_cap(0);
	img_thumb_stats(&hits0, &made0, &rem0);
	/* made, then served from the cache with the same pixels as a load into the same box */
	for (i = 0; i < 10; i++) {
		const char *pp = job.paths[i];
		char err[128];

		CHECK(mp_image_thumb(pp, 200, &a) == 0, "thumbs: %s not made", src[i]);
		CHECK(mp_image_load(pp, 200, 200, &b, err, sizeof(err)) == 0 && same_image(&a, &b), "thumbs: %s differs from "
		      "mp_image_load into 200 x 200", src[i]);
		CHECK(a.width <= 200 && a.height <= 200, "thumbs: %s is %d x %d", src[i], a.width, a.height);
		mp_image_free(&b);
		CHECK(mp_image_thumb(pp, 200, &c) == 0 && same_image(&a, &c), "thumbs: %s from the cache differs", src[i]);
		job.ref[i] = a;
		mp_image_free(&c);
	}
	img_thumb_stats(&hits, &made, &rem);
	CHECK(made - made0 == 10 && hits - hits0 == 10, "thumbs: %d made and %d from the cache, want 10 and 10",
	      made - made0, hits - hits0);
	CHECK(access(s, F_OK) != 0, "thumbs: the stale temporary file is still there");
	CHECK(count_files(tdir, ".tmb") == 10, "thumbs: %d cache files, want 10", count_files(tdir, ".tmb"));

	/* the picture's time changed: made again */
	img_thumb_stats(&hits0, &made0, &rem0);
	set_mtime(job.paths[0], t0 + 100);
	CHECK(mp_image_thumb(job.paths[0], 200, &a) == 0 && same_image(&a, &job.ref[0]), "thumbs: after touch");
	mp_image_free(&a);
	img_thumb_stats(&hits, &made, &rem);
	CHECK(made - made0 == 1 && hits == hits0, "thumbs: a touched picture was not made again (%d made, %d hits)",
	      made - made0, hits - hits0);
	/* the picture replaced by another (size and time): the new picture's thumbnail */
	path_of(s, sizeof(s), "jpeg420_333x201.jpg");
	copy_file(s, job.paths[1]);
	set_mtime(job.paths[1], t0 + 1);     /* (the old time: only the size tells) */
	CHECK(mp_image_thumb(job.paths[1], 200, &a) == 0 && a.src_width == 333 && a.src_height == 201,
	      "thumbs: a replaced picture gave %d x %d", a.src_width, a.src_height);
	mp_image_free(&job.ref[1]);
	job.ref[1] = a;
	/* the cache file damaged (one pixel byte) or cut: made again, right */
	img_thumb_file(job.paths[2], 200, cf, sizeof(cf));
	{
		FILE *f = fopen(cf, "r+b");

		if (f) {
			fseek(f, -10, SEEK_END);
			fputc(0x5a ^ fgetc(f), f);
			fclose(f);
		}
	}
	img_thumb_stats(&hits0, &made0, &rem0);
	CHECK(mp_image_thumb(job.paths[2], 200, &a) == 0 && same_image(&a, &job.ref[2]), "thumbs: damaged cache file");
	mp_image_free(&a);
	img_thumb_stats(&hits, &made, &rem);
	CHECK(made - made0 == 1, "thumbs: a damaged cache file was used");
	img_thumb_file(job.paths[3], 200, cf, sizeof(cf));
	CHECK(truncate(cf, 100) == 0, "thumbs: truncate");
	img_thumb_stats(&hits0, &made0, &rem0);
	CHECK(mp_image_thumb(job.paths[3], 200, &a) == 0 && same_image(&a, &job.ref[3]), "thumbs: cut cache file");
	mp_image_free(&a);
	img_thumb_stats(&hits, &made, &rem);
	CHECK(made - made0 == 1, "thumbs: a cut cache file was used");
	/* another picture's cache file under this picture's name: not taken */
	img_thumb_file(job.paths[4], 200, cf, sizeof(cf));
	img_thumb_file(job.paths[5], 200, cf2, sizeof(cf2));
	copy_file(cf, cf2);
	img_thumb_stats(&hits0, &made0, &rem0);
	CHECK(mp_image_thumb(job.paths[5], 200, &a) == 0 && same_image(&a, &job.ref[5]), "thumbs: another's cache file");
	mp_image_free(&a);
	img_thumb_stats(&hits, &made, &rem);
	CHECK(made - made0 == 1, "thumbs: another picture's cache file was used");
	/* a size too large, a broken picture, a missing one: refused, nothing cached */
	CHECK(mp_image_thumb(job.paths[0], 0, &a) != 0 && mp_image_thumb(job.paths[0], 4096, &a) != 0,
	      "thumbs: sizes 0 / 4096 accepted");
	path_of(s, sizeof(s), "trunc50.jpg");
	CHECK(mp_image_thumb(s, 200, &a) != 0 && a.rgba == NULL, "thumbs: a broken picture gave a thumbnail");
	CHECK(mp_image_thumb("/no/such/picture.jpg", 200, &a) != 0, "thumbs: a missing picture gave a thumbnail");
	img_thumb_file(s, 200, cf, sizeof(cf));
	CHECK(access(cf, F_OK) != 0, "thumbs: a broken picture has a cache file");

	/* four threads at once over the ten pictures: every thumbnail right */
	job.bad = 0;
	for (i = 0; i < 4; i++)
		th[i] = mp_thread_start(thumb_worker, &job, MP_PRIO_LOW, 512 * 1024, "thumbs");
	for (i = 0; i < 4; i++)
		mp_thread_join(th[i]);
	CHECK(job.bad == 0, "thumbs: %d wrong thumbnails from four threads", job.bad);

	/* through a simulator volume path (/dev_usb000 ... mapped by plat_mac.c) */
	{
		char vp[256];

		snprintf(vp, sizeof(vp), "/dev_usb000/%02d_%s", 7, src[7]);
		CHECK(mp_image_thumb(vp, 200, &a) == 0 && same_image(&a, &job.ref[7]), "thumbs: through %s", vp);
		mp_image_free(&a);
	}

	/* the limit: 20 files; the two oldest go when a 21st comes */
	{
		char names[30][1200];
		int k, gone = 0, kept = 0;

		img_thumb_set_cap(20);
		/* empty the folder */
		{
			mp_dirent e[256];
			int n = mp_listdir(tdir, e, 256);

			for (k = 0; k < n; k++) {
				snprintf(s, sizeof(s), "%s/%s", tdir, e[k].name);
				unlink(s);
			}
		}
		for (k = 0; k < 21; k++) {
			path_of(s, sizeof(s), "chart_64x48.png");
			snprintf(p, sizeof(p), "%s/evict_%02d.png", dir, k);
			copy_file(s, p);
			snprintf(names[k], sizeof(names[k]), "%s", p);
			if (k < 20) {
				CHECK(mp_image_thumb(p, 64, &a) == 0, "thumbs: evict %d", k);
				mp_image_free(&a);
				img_thumb_file(p, 64, cf, sizeof(cf));
				set_mtime(cf, t0 + 1000 + k);   /* (written one after the other) */
			}
		}
		CHECK(count_files(tdir, ".tmb") == 20, "thumbs: %d files before the 21st", count_files(tdir, ".tmb"));
		CHECK(mp_image_thumb(names[20], 64, &a) == 0, "thumbs: the 21st");
		mp_image_free(&a);
		for (k = 0; k < 21; k++) {
			img_thumb_file(names[k], 64, cf, sizeof(cf));
			if (access(cf, F_OK) == 0)
				kept++;
			else if (k < 2)
				gone++;
		}
		CHECK(gone == 2 && kept == 19 && count_files(tdir, ".tmb") <= 20, "thumbs: after the 21st %d kept, %d of the "
		      "two oldest gone, %d files (want 19, 2, <= 20)", kept, gone, count_files(tdir, ".tmb"));
		img_thumb_set_cap(0);
	}
	for (i = 0; i < 10; i++)
		mp_image_free(&job.ref[i]);
}

/* ---- the decodes' shares: threads at once within the budget --------------------------------------------------- */
typedef struct {
	char path[1200];
	mp_image ref;
	int bad;
} share_job;

static void share_worker(void *arg)
{
	share_job *j = (share_job *)arg;
	char err[160];
	mp_image a;
	int k;

	for (k = 0; k < 4; k++) {
		if (mp_image_load(j->path, 256, 256, &a, err, sizeof(err)) != 0 || !same_image(&a, &j->ref))
			__atomic_add_fetch(&j->bad, 1, __ATOMIC_RELAXED);
		mp_image_free(&a);
	}
}

static void check_shares(void)
{
	share_job job;
	mp_thread *th[4];
	result r;
	int64_t live0, peak, budget;
	int i;

	memset(&job, 0, sizeof(job));
	path_of(job.path, sizeof(job.path), "jpeg420_1920x1080.jpg");
	load(job.path, 256, 256, &r);
	if (r.rc != 0 || !r.have_need) {
		fail("shares: the picture does not decode (%s)", r.err);
		mp_image_free(&r.img);
		return;
	}
	job.ref = r.img;
	budget = r.need * 2 + r.need / 2;    /* two decodes at once, never three */
	img_set_budget(budget);
	img_mem_stats(&live0, NULL, NULL);
	img_mem_peak_reset();
	for (i = 0; i < 4; i++)
		th[i] = mp_thread_start(share_worker, &job, MP_PRIO_LOW, 512 * 1024, "shares");
	for (i = 0; i < 4; i++)
		mp_thread_join(th[i]);
	img_mem_stats(NULL, &peak, NULL);
	img_set_budget(0);
	CHECK(job.bad == 0, "shares: %d of 16 decodes on four threads wrong or refused", job.bad);
	/* (besides the shares: each waiting thread's reader block and small change) */
	CHECK(peak - live0 <= budget + 4 * img_mem_footprint(IMG_READ_BLOCK) + (1 << 20), "shares: four threads held "
	      "%lld bytes at once, the budget is %lld", (long long)(peak - live0), (long long)budget);
	printf("SHARES need=%lld budget=%lld peak=%lld\n", (long long)r.need, (long long)budget,
	       (long long)(peak - live0));
	mp_image_free(&job.ref);
}

/* ---- broken files: mutations ------------------------------------------------------------------------------------ */
static uint32_t rng_state = 20261203u;

static uint32_t rnd(void)
{
	rng_state ^= rng_state << 13;
	rng_state ^= rng_state >> 17;
	rng_state ^= rng_state << 5;
	return rng_state;
}

static void check_fuzz(int rounds)
{
	static const char *seeds[] = { "jpeg420_333x201.jpg", "jpegprog420_640x480.jpg", "jpeg444_640x480.jpg",
		"exif_o6_MM.jpg", "jpegrst_640x480.jpg", "png_rgb_filters_640x480.png", "png_interlace_rgba_333x201.png",
		"png_paltrns_640x480.png", "png_rgb16_333x201.png", "gif_alpha_333x201.gif", "bmp24td_333x201.bmp",
		"bmp32_640x480.bmp", "bmp8_640x480.bmp", "png_gray1_333x201.png" };
	char src[1200], dst[1200];
	int s, k, crashes = 0, decoded = 0, refused = 0;

	snprintf(dst, sizeof(dst), "%s/fuzz.bin", work_dir);
	for (s = 0; s < (int)(sizeof(seeds) / sizeof(seeds[0])); s++) {
		FILE *f;
		uint8_t *d;
		long n;

		path_of(src, sizeof(src), seeds[s]);
		if (!(f = fopen(src, "rb")))
			continue;
		fseek(f, 0, SEEK_END);
		n = ftell(f);
		fseek(f, 0, SEEK_SET);
		d = (uint8_t *)malloc((size_t)n);
		if (fread(d, 1, (size_t)n, f) != (size_t)n)
			n = 0;
		fclose(f);
		for (k = 0; k < rounds && n > 16; k++) {
			uint8_t *m = (uint8_t *)malloc((size_t)n);
			long len = n, j, flips = 1 + rnd() % 8;
			mp_image img;
			char err[128];
			int w, h, rc;

			memcpy(m, d, (size_t)n);
			for (j = 0; j < flips; j++) {
				const long at = (long)(rnd() % (uint32_t)n);

				switch (rnd() % 4) {
				case 0: m[at] ^= (uint8_t)(1u << (rnd() % 8)); break;
				case 1: m[at] = (uint8_t)rnd(); break;
				case 2: m[at] = at < 64 ? 0xff : m[at]; break;
				default: len = at > 8 ? at : len; break;   /* cut */
				}
			}
			f = fopen(dst, "wb");
			fwrite(m, 1, (size_t)len, f);
			fclose(f);
			free(m);
			rc = mp_image_load(dst, 160, 120, &img, err, sizeof(err));
			if (rc == 0) {
				decoded++;
				if (img.width < 1 || img.width > 160 || img.height < 1 || img.height > 120)
					crashes++;
			} else {
				refused++;
				if (!err[0])
					crashes++;
			}
			mp_image_free(&img);
			mp_image_info(dst, &w, &h, err, sizeof(err));
		}
		free(d);
	}
	CHECK(crashes == 0, "fuzz: %d mutated files without a reason or with a bad size", crashes);
	printf("FUZZ %d decoded, %d refused, none crashed\n", decoded, refused);
}

/* ---- the module's live memory after everything: all given back ------------------------------------------------ */
static void check_leaks(void)
{
	int64_t live;

	img_mem_stats(&live, NULL, NULL);
	CHECK(live == 0, "the module still holds %lld bytes", (long long)live);
}

/* ---- leaf 2.7: regions, the hold, the guard, covers, the thumbnails' reasons ------------------------------------- */

/* the stored pixel of the displayed pixel (X, Y) under orientation o, the stored picture sw x sh - the EXIF table of
   orient_ref again, for the windows */
static void stored_of(int o, int sw, int sh, int X, int Y, int *x, int *y)
{
	switch (o) {
	case 2: *x = sw - 1 - X; *y = Y; break;
	case 3: *x = sw - 1 - X; *y = sh - 1 - Y; break;
	case 4: *x = X; *y = sh - 1 - Y; break;
	case 5: *x = Y; *y = X; break;
	case 6: *x = Y; *y = sh - 1 - X; break;
	case 7: *x = sw - 1 - Y; *y = sh - 1 - X; break;
	case 8: *x = sw - 1 - Y; *y = X; break;
	default: *x = X; *y = Y; break;
	}
}

/* the estimate of a region decode, worked out here: the displayed window's corners in the file's orientation */
static int64_t region_need(const char *path, int sw, int sh, int X, int Y, int W, int H)
{
	img_reader rd;
	img_hdr h;
	img_win w;
	char why[160];
	int xa, ya, xb, yb;
	int64_t need = -1;

	if (img_rd_open(&rd, path, IMG_READ_BLOCK) != 0)
		return -1;
	if (img_probe(&rd, &h, why, sizeof(why)) == 0) {
		w.dw = h.orient >= 5 ? sh : sw;
		w.dh = h.orient >= 5 ? sw : sh;
		stored_of(h.orient, w.dw, w.dh, X, Y, &xa, &ya);
		stored_of(h.orient, w.dw, w.dh, X + W - 1, Y + H - 1, &xb, &yb);
		w.wx = xa < xb ? xa : xb;
		w.wy = ya < yb ? ya : yb;
		w.ww = (xa < xb ? xb - xa : xa - xb) + 1;
		w.wh = (ya < yb ? yb - ya : ya - yb) + 1;
		need = img_need_win(&h, &w);
	}
	img_rd_close(&rd);
	return need;
}

/* the window x, y, w x h of a picture a (rows packed) equals b; shift moves the window across (the planted fault) */
static int same_window(const mp_image *a, int x, int y, const mp_image *b, int shift)
{
	int j;

	if (x + shift < 0 || x + shift + b->width > a->width || y + b->height > a->height)
		return 0;
	for (j = 0; j < b->height; j++)
		if (memcmp(a->rgba + ((size_t)(y + j) * a->width + (size_t)(x + shift)) * 4,
		           b->rgba + (size_t)j * b->width * 4, (size_t)b->width * 4))
			return 0;
	return 1;
}

static int n_regions;

/* the picture at sw x sh, whole (a region with the whole window) and in windows: each window the same pixels as the
   whole's part; the memory of each within its estimate. Returns the failures. */
static int check_region_size(const char *name, const char *path, int sw, int sh, int nwin, int shift)
{
	const int wins[6][4] = {
		{ sw / 4, sh / 3, sw / 2 > 0 ? sw / 2 : 1, sh / 3 > 0 ? sh / 3 : 1 },
		{ 0, 0, 1, sh },
		{ sw - 1, sh - 1, 1, 1 },
		{ 0, sh / 2, sw, 1 },
		{ sw / 2, 0, sw - sw / 2, sh },
		{ sw / 3, sh - (sh + 1) / 2, sw - sw / 3, (sh + 1) / 2 },
	};
	mp_image whole, part;
	char err[160];
	int k, bad = 0, before = n_failed;
	int64_t live0, peak, need;

	if (mp_image_load_region(path, sw, sh, 0, 0, sw, sh, &whole, err, sizeof(err)) != 0) {
		fail("region %s @%dx%d: the whole window fails: %s", name, sw, sh, err);
		return 1;
	}
	CHECK(whole.width == sw && whole.height == sh, "region %s: %d x %d instead of %d x %d", name, whole.width,
	      whole.height, sw, sh);
	for (k = 0; k < nwin && k < 6; k++) {
		const int x = wins[k][0], y = wins[k][1], w = wins[k][2], h = wins[k][3];

		if (x < 0 || y < 0 || w < 1 || h < 1 || x + w > sw || y + h > sh)
			continue;
		need = region_need(path, sw, sh, x, y, w, h);
		img_mem_stats(&live0, NULL, NULL);
		img_mem_peak_reset();
		if (mp_image_load_region(path, sw, sh, x, y, w, h, &part, err, sizeof(err)) != 0) {
			fail("region %s @%dx%d window %d,%d %dx%d: %s", name, sw, sh, x, y, w, h, err);
			continue;
		}
		img_mem_stats(NULL, &peak, NULL);
		peak -= live0;
		n_regions++;
		CHECK(part.width == w && part.height == h && part.src_width == whole.src_width &&
		      part.src_height == whole.src_height && !strcmp(part.format, whole.format),
		      "region %s @%dx%d window %d,%d %dx%d: %d x %d (%d x %d %s)", name, sw, sh, x, y, w, h, part.width,
		      part.height, part.src_width, part.src_height, part.format);
		if (part.width == w && part.height == h)
			CHECK(same_window(&whole, x, y, &part, shift), "region %s @%dx%d window %d,%d %dx%d: not the whole "
			      "picture's pixels there", name, sw, sh, x, y, w, h);
		CHECK(need > 0 && peak <= need, "region %s @%dx%d window %d,%d %dx%d: peak %lld above the estimate %lld",
		      name, sw, sh, x, y, w, h, (long long)peak, (long long)need);
		mp_image_free(&part);
	}
	mp_image_free(&whole);
	bad = n_failed - before;
	return bad;
}

static int check_region_entry(const entry *e, int shift)
{
	char path[1200];
	const int ow = e->w, oh = e->h;     /* (the list's size is the displayed one) */
	int tw, th, bad = 0;
	mp_image fit, whole;
	char err[160];

	path_of(path, sizeof(path), e->name);
	/* the fit (640 x 640): the region with the whole window is mp_image_load's picture, byte for byte */
	fit_ref(ow, oh, 640, 640, &tw, &th);
	if (mp_image_load(path, 640, 640, &fit, err, sizeof(err)) != 0) {
		fail("region %s: mp_image_load fails: %s", e->name, err);
		return 1;
	}
	if (mp_image_load_region(path, fit.width, fit.height, 0, 0, fit.width, fit.height, &whole, err, sizeof(err)) != 0) {
		fail("region %s: the fit's whole window fails: %s", e->name, err);
		mp_image_free(&fit);
		return 1;
	}
	CHECK(fit.width == tw && fit.height == th && same_window(&fit, 0, 0, &whole, 0), "region %s: the whole window "
	      "at %d x %d is not mp_image_load's picture", e->name, fit.width, fit.height);
	mp_image_free(&whole);
	/* a zoom: about twice the fit (an odd ratio), and the picture's own size for the small ones */
	bad += check_region_size(e->name, path, 2 * tw - 1 < ow ? 2 * tw - 1 : ow, 2 * th - 1 < oh ? 2 * th - 1 : oh,
	                         (int64_t)ow * oh <= FULL_MAX_PIXELS ? 6 : 2, shift);
	if ((int64_t)ow * oh <= FULL_MAX_PIXELS && (ow != fit.width || oh != fit.height))
		bad += check_region_size(e->name, path, ow, oh, 3, shift);
	mp_image_free(&fit);
	return bad;
}

/* the real clock (the simulator's mp_time_us is virtual) */
static int64_t real_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

typedef struct {
	char path[1200];
	int rc;
	char err[160];
	int64_t t_start, t_end;
	volatile int started;
} hold_job;

static void hold_worker(void *arg)
{
	hold_job *j = (hold_job *)arg;
	mp_image m;

	j->t_start = real_us();
	__atomic_store_n(&j->started, 1, __ATOMIC_RELEASE);
	j->rc = mp_image_load(j->path, 1920, 1080, &m, j->err, sizeof(j->err));
	j->t_end = real_us();
	if (j->rc == 0)
		mp_image_free(&m);
}

/* a decode of the picture into 1920 x 1080; the hold comes after the part `at` (of 100) of the decode's own time (0:
   none): returns the job */
static void hold_run(const char *name, int64_t at_us, int release_at_once, hold_job *j)
{
	mp_thread *th;

	memset(j, 0, sizeof(*j));
	path_of(j->path, sizeof(j->path), name);
	th = mp_thread_start(hold_worker, j, MP_PRIO_LOW, 512 * 1024, "hold");
	if (!th) {
		j->rc = -99;
		return;
	}
	while (!__atomic_load_n(&j->started, __ATOMIC_ACQUIRE))
		usleep(500);
	if (at_us > 0) {
		usleep((useconds_t)at_us);
		mp_image_hold(1);
		if (release_at_once)
			mp_image_hold(0);
	}
	mp_thread_join(th);
	mp_image_hold(0);
}

/* a decode running when the hold comes (a quarter into its own time): ended with "abgebrochen", stopped within
   limit_ms of the hold (and long before it would have finished when must_be_early); returns the time it took (ms) */
static int64_t check_hold_one(const char *name, int64_t limit_ms, int must_be_early, int release_at_once)
{
	hold_job j;
	int64_t full, at, stop;

	hold_run(name, 0, 0, &j);
	full = j.t_end - j.t_start;
	CHECK(j.rc == 0, "hold %s: the decode without a hold fails: %s", name, j.err);
	at = full / 4;
	hold_run(name, at, release_at_once, &j);
	stop = j.t_end - (j.t_start + at);
	CHECK(j.rc != 0 && !strcmp(j.err, "abgebrochen"), "hold %s%s: the decode ended with %d \"%s\", not \"abgebrochen\"",
	      name, release_at_once ? " (released at once)" : "", j.rc, j.err);
	CHECK(stop / 1000 <= limit_ms, "hold %s: the decode took %lld ms to stop (at most %lld)", name,
	      (long long)(stop / 1000), (long long)limit_ms);
	if (must_be_early)
		CHECK(stop <= full / 3, "hold %s: stopped %lld ms after the hold - the whole decode takes %lld ms", name,
		      (long long)(stop / 1000), (long long)(full / 1000));
	printf("HOLDRUN %s decode=%lld ms hold after %lld ms stopped in %lld ms%s\n", name, (long long)(full / 1000),
	       (long long)(at / 1000), (long long)(stop / 1000), release_at_once ? " (released at once)" : "");
	return stop / 1000;
}

static void check_leaf27(void)
{
	char path[1200], err[160], err2[160];
	mp_image a, b;
	int i, regions_bad = 0, nent = 0, rc;
	int64_t t_jpeg, t_png, t_prog;

	/* regions: every small picture the module reads, and the photos */
	for (i = 0; i < nlist; i++) {
		const entry *e = &list[i];

		if (!(!strcmp(e->expect, "ok") || !strcmp(e->name, "photo_12mp.jpg") || !strcmp(e->name, "photo_12mp_o6.jpg") ||
		      !strcmp(e->name, "jpegprog420_4000x3000.jpg") || !strcmp(e->name, "png_rgba_4000x3000.png")))
			continue;
		regions_bad += check_region_entry(e, 0);
		nent++;
	}
	/* the 64-megapixel photo at its own size, a display's window: within the budget, and far less than the whole */
	path_of(path, sizeof(path), "jpeg420_8000x8000.jpg");
	{
		int64_t live0, peak;
		const int64_t need = region_need(path, 8000, 8000, 3000, 4000, 1920, 1080);

		img_mem_stats(&live0, NULL, NULL);
		img_mem_peak_reset();
		rc = mp_image_load_region(path, 8000, 8000, 3000, 4000, 1920, 1080, &a, err, sizeof(err));
		img_mem_stats(NULL, &peak, NULL);
		peak -= live0;
		CHECK(rc == 0 && a.width == 1920 && a.height == 1080 && a.src_width == 8000, "region of 64 MP at its own "
		      "size: %d %s (%d x %d)", rc, err, a.width, a.height);
		CHECK(peak <= need && need <= img_budget(), "region of 64 MP: peak %lld, estimate %lld, budget %lld",
		      (long long)peak, (long long)need, (long long)img_budget());
		printf("REGION64 need=%lld peak=%lld\n", (long long)need, (long long)peak);
		mp_image_free(&a);
	}
	/* a window outside the picture, an enlarged size: refused with a reason */
	path_of(path, sizeof(path), "jpeg420_640x480.jpg");
	CHECK(mp_image_load_region(path, 640, 480, 600, 0, 41, 10, &a, err, sizeof(err)) != 0 && err[0] && !a.rgba,
	      "region: a window past the edge was not refused");
	CHECK(mp_image_load_region(path, 1280, 960, 0, 0, 10, 10, &a, err, sizeof(err)) != 0 && err[0],
	      "region: an enlarged size was not refused");
	printf("REGIONS %d pictures, %d windows, %d failures\n", nent, n_regions, regions_bad);

	/* the hold: decodes running stop; new ones are refused; the header still reads; lifted, all works again */
	t_jpeg = check_hold_one("jpeg420_8000x8000.jpg", 300, 1, 0);
	t_prog = check_hold_one("jpegprog420_6000x4000.jpg", 600, 0, 0);
	t_png = check_hold_one("png_rgba_4000x3000.png", 5000, 0, 0);
	check_hold_one("jpeg420_6000x4000.jpg", 5000, 0, 1);
	path_of(path, sizeof(path), "jpeg420_640x480.jpg");
	mp_image_hold(1);
	CHECK(mp_image_held(), "hold: not held");
	CHECK(mp_image_load(path, 256, 256, &a, err, sizeof(err)) != 0 && !strcmp(err, "abgebrochen"),
	      "hold: a new decode was not refused (%s)", err);
	CHECK(mp_image_thumb_why(path, 128, &a, err, sizeof(err)) < 0 && !strcmp(err, "abgebrochen"),
	      "hold: a thumbnail was not refused (%s)", err);
	CHECK(mp_image_load_region(path, 640, 480, 0, 0, 64, 64, &a, err, sizeof(err)) != 0 && !strcmp(err, "abgebrochen"),
	      "hold: a region was not refused (%s)", err);
	{
		int w, h;
		char fmt[16];

		CHECK(mp_image_info(path, &w, &h, fmt, sizeof(fmt)) == 0 && w == 640, "hold: the header no longer reads");
	}
	mp_image_hold(0);
	CHECK(!mp_image_held() && mp_image_load(path, 256, 256, &a, err, sizeof(err)) == 0, "hold lifted: no decode (%s)",
	      err);
	mp_image_free(&a);
	printf("HOLD jpeg64mp=%lld ms progressive=%lld ms png12mp=%lld ms\n", (long long)t_jpeg, (long long)t_prog,
	       (long long)t_png);

	/* the thumbnails' reasons: the same as a decode's; made, then from the cache with the same pixels */
	for (i = 0; i < nlist; i++) {
		const entry *e = &list[i];

		if (strcmp(e->expect, "broken") && strcmp(e->expect, "nopic") && strcmp(e->expect, "empty") &&
		    strcmp(e->expect, "unsupported") && strcmp(e->expect, "refuse"))
			continue;
		if (!strcmp(e->expect, "refuse") && (int64_t)e->w * e->h > 100 * 1000 * 1000)
			continue;
		path_of(path, sizeof(path), e->name);
		mp_image_load(path, 256, 256, &a, err, sizeof(err));
		rc = mp_image_thumb_why(path, 256, &b, err2, sizeof(err2));
		CHECK(rc < 0 && !b.rgba && !strcmp(err, err2) && err2[0], "thumb why %s: %d \"%s\", the decode says \"%s\"",
		      e->name, rc, err2, err);
		mp_image_free(&a);
	}
	path_of(path, sizeof(path), "nonexistent_picture.jpg");
	CHECK(mp_image_thumb_why(path, 256, &b, err2, sizeof(err2)) < 0 && !strcmp(err2, "Datei kann nicht geöffnet werden"),
	      "thumb why of a missing file: \"%s\"", err2);
	path_of(path, sizeof(path), "png_rgba_640x480.png");
	{
		int r1 = mp_image_thumb_why(path, 200, &a, err, sizeof(err)), r2 = mp_image_thumb_why(path, 200, &b, err2,
		                                                                                    sizeof(err2));

		CHECK(r1 >= 0 && r2 == 1 && same_image(&a, &b), "thumb why: %d then %d (the second from the cache, the same "
		      "pixels)", r1, r2);
		/* covers: a card 160 x 90 with corners of 12 */
		{
			mp_image c;
			pic src, crop, ref;
			int cw = a.width, ch = (a.width * 90 + 80) / 160, k, x, y, worst = 0;

			if (ch > a.height) {
				ch = a.height;
				cw = (a.height * 160 + 45) / 90;
			}
			rc = mp_image_cover(&a, 160, 90, 12, &c);
			CHECK(rc == 0 && c.width == 160 && c.height == 90, "cover: %d (%d x %d)", rc, c.width, c.height);
			if (rc == 0 && c.width == 160 && c.height == 90 && to_pic(&a, &src) == 0) {
				crop.w = cw;
				crop.h = ch;
				crop.px = (uint8_t *)malloc((size_t)cw * ch * 4);
				for (y = 0; y < ch; y++)
					memcpy(crop.px + (size_t)y * cw * 4, src.px + ((size_t)(y + (a.height - ch) / 2) * a.width +
					       (size_t)(a.width - cw) / 2) * 4, (size_t)cw * 4);
				box_ref(&crop, 160, 90, 1, &ref);
				/* inside the corners: the area average within 1; the corners' alpha falls to 0 at the very corner */
				for (y = 12; y < 90 - 12; y++)
					for (x = 12; x < 160 - 12; x++)
						for (k = 0; k < 4; k++) {
							const int d = abs((int)c.rgba[(y * 160 + x) * 4 + k] - (int)ref.px[(y * 160 + x) * 4 + k]);

							if (c.rgba[(y * 160 + x) * 4 + 3] && ref.px[(y * 160 + x) * 4 + 3] && d > worst)
								worst = d;
						}
				CHECK(worst <= 1, "cover: %d off the area average of the centred part", worst);
				CHECK(c.rgba[3] == 0 && c.rgba[(160 - 1) * 4 + 3] == 0 && c.rgba[((90 - 1) * 160) * 4 + 3] == 0 &&
				      c.rgba[(90 * 160 - 1) * 4 + 3] == 0, "cover: a corner pixel is not transparent");
				CHECK(c.rgba[(45 * 160 + 6) * 4 + 3] == ref.px[(45 * 160 + 6) * 4 + 3], "cover: the left edge's "
				      "middle changed by the corners");
				pic_free(&src);
				pic_free(&crop);
				pic_free(&ref);
			}
			mp_image_free(&c);
			/* a part smaller than the card: kept at its own size, corners scaled with it */
			rc = mp_image_cover(&a, 400, 300, 40, &c);
			CHECK(rc == 0 && c.width <= a.width && c.height <= a.height && c.width * 300 / c.height >= 399 - 3 &&
			      c.rgba[3] == 0, "cover larger than the picture: %d (%d x %d)", rc, c.width, c.height);
			mp_image_free(&c);
		}
		mp_image_free(&a);
		mp_image_free(&b);
	}
}

/* the guard: the thread named must not decode - its calls are counted; another thread's are not (run last: the name
   stays) */
static void guard_other(void *arg)
{
	char err[160];
	mp_image m;

	if (mp_image_load((const char *)arg, 64, 64, &m, err, sizeof(err)) == 0)
		mp_image_free(&m);
}

static void check_guard(void)
{
	char path[1200], err[160], fmt[16];
	mp_image m;
	mp_thread *th;
	int w, h, before;

	path_of(path, sizeof(path), "jpeg420_640x480.jpg");
	before = mp_image_guard_hits();
	CHECK(before == 0, "guard: %d hits before any thread was named", before);
	mp_image_guard_thread();
	mp_image_info(path, &w, &h, fmt, sizeof(fmt));
	CHECK(mp_image_guard_hits() == 1, "guard: mp_image_info on the named thread not counted (%d)",
	      mp_image_guard_hits());
	if (mp_image_load(path, 64, 64, &m, err, sizeof(err)) == 0)
		mp_image_free(&m);
	CHECK(mp_image_guard_hits() == 2, "guard: mp_image_load not counted (%d)", mp_image_guard_hits());
	th = mp_thread_start(guard_other, path, MP_PRIO_LOW, 512 * 1024, "guard");
	mp_thread_join(th);
	CHECK(mp_image_guard_hits() == 2, "guard: another thread's decode counted (%d)", mp_image_guard_hits());
	printf("GUARD hits=%d (2 planted on the named thread, 0 from another)\n", mp_image_guard_hits());
}

/* ---- planted faults: the checkers above must catch them ----------------------------------------------------- */
static int plant(const char *what)
{
	char path[1200];
	result r;
	pic o, ref;
	cmpres c;
	int caught = 0;

	if (!strcmp(what, "exact")) {
		path_of(path, sizeof(path), "png_rgb_filters_640x480.png");
		load(path, IMG_MAX_SIDE, IMG_MAX_SIDE, &r);
		if (r.rc || to_pic(&r.img, &o) || ffmpeg_pic(path, NULL, 0, &ref))
			return 2;
		o.px[4 * 1000 + 1] += 2;
		c = compare(&o, &ref, CMP_VISIBLE);
		caught = c.maxdiff != 0;
	} else if (!strcmp(what, "orient")) {
		/* a module that turned orientation 7 (transverse) without its flip: the result mirrored */
		path_of(path, sizeof(path), "exif_o7_II.jpg");
		load(path, IMG_MAX_SIDE, IMG_MAX_SIDE, &r);
		if (r.rc || to_pic(&r.img, &o) || jpeg_ref(path, 7, &ref))
			return 2;
		{
			pic t;

			c = compare(&o, &ref, CMP_RGB);
			if (!(c.psnr >= PSNR_JPEG))
				return 2;                /* (the unchanged decode must pass, or the plant proves nothing) */
			orient_ref(&o, 2, &t);
			c = compare(&t, &ref, CMP_RGB);
			caught = !(c.psnr >= PSNR_JPEG);
			pic_free(&t);
		}
	} else if (!strcmp(what, "psnr")) {
		path_of(path, sizeof(path), "jpeg420_640x480.jpg");
		load(path, IMG_MAX_SIDE, IMG_MAX_SIDE, &r);
		if (r.rc || to_pic(&r.img, &o) || jpeg_ref(path, 1, &ref))
			return 2;
		c = compare(&o, &ref, CMP_RGB);
		if (!(c.psnr >= PSNR_JPEG))
			return 2;                    /* (the unchanged decode must pass, or the plant proves nothing) */
		memmove(o.px + 4, o.px, (size_t)o.w * o.h * 4 - 4);   /* moved one pixel */
		c = compare(&o, &ref, CMP_RGB);
		caught = !(c.psnr >= PSNR_JPEG);
	} else if (!strcmp(what, "memory")) {
		path_of(path, sizeof(path), "jpeg420_1920x1080.jpg");
		load(path, 256, 256, &r);
		if (r.rc)
			return 2;
		r.need = r.peak - 1;
		n_failed = 0;
		check_memory("planted", &r);
		caught = n_failed > 0;
		memset(&o, 0, sizeof(o));
		memset(&ref, 0, sizeof(ref));
	} else if (!strcmp(what, "region")) {
		/* a module whose windows were a pixel off: the region check must see it */
		int k;

		for (k = 0; k < nlist && strcmp(list[k].name, "jpeg420_640x480.jpg"); k++)
			;
		if (k == nlist || check_region_entry(&list[k], 0) != 0)
			return 2;                    /* (the unchanged module must pass, or the plant proves nothing) */
		caught = check_region_entry(&list[k], 1) > 0;
		memset(&r, 0, sizeof(r));
		memset(&o, 0, sizeof(o));
		memset(&ref, 0, sizeof(ref));
	} else if (!strcmp(what, "marker")) {
		path_of(path, sizeof(path), "chart_640x480.png");
		load(path, IMG_MAX_SIDE, IMG_MAX_SIDE, &r);
		if (r.rc || to_pic(&r.img, &o))
			return 2;
		{
			pic t;

			orient_ref(&o, 2, &t);       /* mirrored: the markers swap sides */
			caught = check_markers("planted", "chart_640x480.png", &t, 1) > 0;
			pic_free(&t);
		}
		memset(&ref, 0, sizeof(ref));
	} else {
		return 2;
	}
	mp_image_free(&r.img);
	pic_free(&o);
	pic_free(&ref);
	printf("PLANT %s %s\n", what, caught ? "caught" : "NOT CAUGHT");
	return caught ? 0 : 1;
}

/* ---- the RPCS3 run's list on the Mac ------------------------------------------------------------------------- */
static int md5_mode(const char *out)
{
	static const char *in[3] = { "", "abc", "12345678901234567890123456789012345678901234567890123456789012345678901234567890" };
	static const char *want[3] = { "d41d8cd98f00b204e9800998ecf8427e", "900150983cd24fb0d6963f7d28e17f72",
	                               "57edf4a22be3c955ac49da2e2107b67a" };
	char md5[33];
	int i, k, ok = 1, wrote = 0;

	for (i = 0; i < 3; i++) {
		img_md5_hex((const uint8_t *)in[i], strlen(in[i]), md5);
		ok &= !strcmp(md5, want[i]);
	}
	printf("MD5SELF %s\n", ok ? "ok" : "WRONG");
	img_set_max_pixels(IMG_JOBS_MAX_PIXELS);
	for (i = 0; i < IMG_JOBS; i++) {
		char path[1200], fmt[16];
		int w = 0, h = 0, rc;

		for (k = 0; k < i; k++)
			if (!strcmp(img_jobs[k].name, img_jobs[i].name))
				break;
		if (k < i)
			continue;
		path_of(path, sizeof(path), img_jobs[i].name);
		rc = mp_image_info(path, &w, &h, fmt, sizeof(fmt));
		printf("INFO %s rc=%d size=%dx%d fmt=%s\n", img_jobs[i].name, rc, w, h, fmt[0] ? fmt : "-");
	}
	for (i = 0; i < IMG_JOBS; i++) {
		const img_job *j = &img_jobs[i];
		char path[1200], err[160];
		mp_image img;
		int rc;

		path_of(path, sizeof(path), j->name);
		rc = mp_image_load(path, j->bw ? j->bw : IMG_MAX_SIDE, j->bh ? j->bh : IMG_MAX_SIDE, &img, err, sizeof(err));
		if (rc == 0)
			img_md5_hex(img.rgba, (size_t)img.width * img.height * 4, md5);
		else
			snprintf(md5, sizeof(md5), "-");
		printf("JOB %s box=%dx%d rc=%d size=%dx%d src=%dx%d fmt=%s md5=%s why=%s\n", j->name, j->bw, j->bh, rc,
		       img.width, img.height, img.src_width, img.src_height, img.format[0] ? img.format : "-", md5,
		       rc ? err : "-");
		if (rc == 0 && !wrote) {
			FILE *f = fopen(out, "wb");

			if (f) {
				wrote = fwrite(img.rgba, 1, (size_t)img.width * img.height * 4, f) ==
				        (size_t)img.width * img.height * 4;
				fclose(f);
			}
			printf("MD5CHECK %s %s\n", j->name, md5);
		}
		mp_image_free(&img);
	}
	return ok && wrote ? 0 : 1;
}

/* ---- main ------------------------------------------------------------------------------------------------------- */
int main(int argc, char **argv)
{
	if (argc >= 2 && !strcmp(argv[1], "asan")) {
		volatile char *p = (char *)malloc(16);

		p[16] = 1;                       /* (one past the end: the sanitizer must stop here) */
		free((void *)p);
		printf("ASAN NOT ACTIVE\n");
		return 0;
	}
	if (mp_sim_init(argc, argv) != 0)
		return 2;
	if (argc == 6 && !strcmp(argv[1], "decode")) {
		mp_image img;
		char err[160];

		if (mp_image_load(argv[2], atoi(argv[3]), atoi(argv[4]), &img, err, sizeof(err)) != 0) {
			printf("ERR %s\n", err);
			return 1;
		}
		write_pam(argv[5], img.rgba, img.width, img.height);
		printf("OK %d %d %d %d %s\n", img.width, img.height, img.src_width, img.src_height, img.format);
		mp_image_free(&img);
		return 0;
	}
	if (argc == 3 && !strcmp(argv[1], "info")) {
		char fmt[16];
		int w, h, rc = mp_image_info(argv[2], &w, &h, fmt, sizeof(fmt));

		if (rc)
			printf("ERR %d\n", rc);
		else
			printf("INFO %d %d %s\n", w, h, fmt);
		return rc ? 1 : 0;
	}
	if (argc == 4 && !strcmp(argv[1], "md5")) {
		images_dir = argv[2];
		return md5_mode(argv[3]);
	}
	if (argc == 5 && !strcmp(argv[1], "plant")) {
		images_dir = argv[2];
		work_dir = argv[3];
		if (load_list() != 0)
			return 2;
		return plant(argv[4]);
	}
	if (argc == 4 && !strcmp(argv[1], "suite")) {
		int i;

		images_dir = argv[2];
		work_dir = argv[3];
		if (load_list() != 0) {
			printf("no list %s/images.tsv\n", images_dir);
			return 2;
		}
		img_set_max_pixels(PROPOSED_MAX_PIXELS);
		for (i = 0; i < nlist; i++) {
			check_entry(&list[i]);
			check_stb_equal(&list[i]);
		}
		check_refusals_justified();
		check_limits();
		check_shares();
		check_thumbs();
		check_fuzz(150);
		check_leaf27();
		check_guard();
		check_leaks();
		printf("SUITE checks=%d failed=%d pictures=%d\n", n_checks, n_failed, nlist);
		mp_sim_finish("OK", 0);
		return n_failed ? 1 : 0;
	}
	fprintf(stderr, "usage: img_test suite IMAGES OUT | decode FILE W H OUT.pam | info FILE | plant IMAGES OUT WHAT | "
	        "asan\n");
	return 2;
}
