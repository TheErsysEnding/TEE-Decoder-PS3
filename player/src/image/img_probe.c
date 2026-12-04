/* img_probe.c - TEE Media Player PS3, the picture module: a picture's header without decoding it.

   The format from the first bytes (JPEG, PNG, GIF, BMP; a few others named for the reason: WebP, HEIC, AVIF, TIFF,
   PSD, ICO, QOI). Then
     JPEG  the module's own walk over the marker segments up to the frame header (SOF0 / 1 / 2: size, components and
           their sampling, progressive; SOF3 / 5 - 7 / 9 - 15 named as not supported), the EXIF orientation from the
           first APP1 "Exif" segment on the way (TIFF in both byte orders, IFD0 tag 0x0112, values 1 - 8); stb_image's
           own header check must agree;
     PNG   IHDR (bit depth, colour type, interlacing) and stb_image's header check (the channels, tRNS);
     GIF / BMP  stb_image's header check.
   Every length and offset is checked against the bytes really there; a broken EXIF block only loses the
   orientation (1). Integers only, big-endian or little-endian read byte by byte. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "img_int.h"

#define JPEG_MAX_SEGMENTS 4096           /* a walk ends at the frame header long before; this stops garbage */

int img_fail(char *err, int errlen, const char *fmt, ...)
{
	va_list ap;

	if (err && errlen > 0) {
		va_start(ap, fmt);
		vsnprintf(err, (size_t)errlen, fmt, ap);
		va_end(ap);
	}
	return -1;
}

static unsigned rd16(const uint8_t *p, int le)
{
	return le ? (unsigned)p[0] | (unsigned)p[1] << 8 : (unsigned)p[0] << 8 | (unsigned)p[1];
}

static uint32_t rd32(const uint8_t *p, int le)
{
	return le ? (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24
	          : (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3];
}

/* ---- EXIF ------------------------------------------------------------------------------------------------------- */

int img_exif_orientation(const uint8_t *p, int n)
{
	const uint8_t *t;
	uint32_t tn, ifd, i, count;
	int le;

	if (!p || n < 6 + 8 || memcmp(p, "Exif\0", 5) != 0)
		return 1;
	t = p + 6;                           /* the TIFF header */
	tn = (uint32_t)(n - 6);
	if (t[0] == 'I' && t[1] == 'I')
		le = 1;
	else if (t[0] == 'M' && t[1] == 'M')
		le = 0;
	else
		return 1;
	if (rd16(t + 2, le) != 42)
		return 1;
	ifd = rd32(t + 4, le);
	if (ifd < 8 || ifd > tn - 2)
		return 1;
	count = rd16(t + ifd, le);
	for (i = 0; i < count; i++) {
		const uint32_t e = ifd + 2 + 12 * i;
		unsigned type, v;

		if (e > tn - 12)                 /* (an entry cut off: the end of what is there) */
			break;
		if (rd16(t + e, le) != 0x0112)
			continue;
		type = rd16(t + e + 2, le);
		if (rd32(t + e + 4, le) < 1)
			return 1;
		if (type == 3)                   /* SHORT, as the standard says */
			v = rd16(t + e + 8, le);
		else if (type == 4)              /* LONG (some writers) */
			v = (unsigned)rd32(t + e + 8, le);
		else if (type == 1)              /* BYTE */
			v = t[e + 8];
		else
			return 1;
		return v >= 1 && v <= 8 ? (int)v : 1;
	}
	return 1;
}

/* ---- JPEG ------------------------------------------------------------------------------------------------------- */

static const char *jpeg_sof_unsupported(int m)
{
	switch (m) {
	case 0xc3: case 0xc7: case 0xcb: case 0xcf: return "Verlustfreies JPEG";
	case 0xc5: case 0xc6: return "Hierarchisches JPEG";
	case 0xc9: case 0xca: case 0xcd: case 0xce: return "Arithmetisch codiertes JPEG";
	default: return NULL;
	}
}

static int probe_jpeg(img_reader *r, img_hdr *h, char *err, int errlen)
{
	uint8_t b[4], *exif;
	int seg, have_exif = 0;

	img_rd_seek(r, 2);
	for (seg = 0; seg < JPEG_MAX_SEGMENTS; seg++) {
		int c, m, len, i, hmax = 1, vmax = 1;
		uint8_t sof[6 + 3 * 4];

		/* the next marker: 0xFF (fill bytes allowed), its code; anything else between segments is skipped, as
		   stb_image does */
		do {
			if (img_rd_read(r, b, 1) != 1)
				goto ended;
		} while (b[0] != 0xff);
		do {
			if (img_rd_read(r, b, 1) != 1)
				goto ended;
		} while (b[0] == 0xff);
		m = b[0];
		if (m == 0x00 || m == 0x01 || (m >= 0xd0 && m <= 0xd8))
			continue;                    /* a stuffed byte or a marker without a length */
		if (m == 0xd9)                   /* EOI before a frame */
			return img_fail(err, errlen, "Bild ist beschädigt");
		if (img_rd_read(r, b, 2) != 2)
			goto ended;
		len = (int)rd16(b, 0);
		if (len < 2)
			return img_fail(err, errlen, "Bild ist beschädigt");
		if (m == 0xda)                   /* a scan before the frame header */
			return img_fail(err, errlen, "Bild ist beschädigt");
		if (jpeg_sof_unsupported(m))
			return img_fail(err, errlen, "%s wird noch nicht unterstützt", jpeg_sof_unsupported(m));
		if (m == 0xe1 && !have_exif && len >= 2 + 14) {
			const int n = len - 2;

			if (!(exif = (uint8_t *)img_alloc((size_t)n)))
				return img_fail(err, errlen, "zu wenig Speicher");
			if (img_rd_read(r, exif, n) == n && memcmp(exif, "Exif\0", 5) == 0) {
				h->orient = img_exif_orientation(exif, n);
				have_exif = 1;
			}
			img_free(exif);
			continue;                    /* (read whole: the reader stands after it) */
		}
		if (m != 0xc0 && m != 0xc1 && m != 0xc2) {
			img_rd_seek(r, img_rd_tell(r) + len - 2);
			continue;
		}
		/* the frame header */
		if (len < 8 || img_rd_read(r, sof, 6) != 6)
			return img_fail(err, errlen, "Bild ist beschädigt");
		if (sof[0] != 8)
			return img_fail(err, errlen, "JPEG mit %d Bit wird noch nicht unterstützt", sof[0]);
		h->h = (int)rd16(sof + 1, 0);
		h->w = (int)rd16(sof + 3, 0);
		c = sof[5];
		if (h->w == 0 || h->h == 0 || (c != 1 && c != 3 && c != 4) || len != 8 + 3 * c)
			return img_fail(err, errlen, "Bild ist beschädigt");
		if (img_rd_read(r, sof + 6, 3 * c) != 3 * c)
			return img_fail(err, errlen, "Bild ist beschädigt");
		for (i = 0; i < c; i++) {
			const int hv = sof[6 + 3 * i + 1];

			h->hs[i] = hv >> 4;
			h->vs[i] = hv & 15;
			if (h->hs[i] < 1 || h->hs[i] > 4 || h->vs[i] < 1 || h->vs[i] > 4)
				return img_fail(err, errlen, "Bild ist beschädigt");
			if (h->hs[i] > hmax)
				hmax = h->hs[i];
			if (h->vs[i] > vmax)
				vmax = h->vs[i];
		}
		for (i = 0; i < c; i++)
			if (hmax % h->hs[i] || vmax % h->vs[i])
				return img_fail(err, errlen, "Bild ist beschädigt");
		h->ncomp = c;
		h->comp = c >= 3 ? 3 : 1;
		h->progressive = m == 0xc2;
		h->depth = 8;
		if (h->w > IMG_MAX_SIDE || h->h > IMG_MAX_SIDE)    /* (the header whole: the largest of its kind is known) */
			return img_fail_large(err, errlen, h);
		return 0;
	}
ended:
	return img_fail(err, errlen, r->err ? "Datei kann nicht gelesen werden" : "Bild ist beschädigt");
}

/* ---- the others ------------------------------------------------------------------------------------------------- */

static const char *other_format(const uint8_t *p, int n)
{
	if (n >= 12 && !memcmp(p, "RIFF", 4) && !memcmp(p + 8, "WEBP", 4))
		return "WebP";
	if (n >= 12 && !memcmp(p + 4, "ftyp", 4)) {
		if (!memcmp(p + 8, "avif", 4) || !memcmp(p + 8, "avis", 4))
			return "AVIF";
		if (!memcmp(p + 8, "heic", 4) || !memcmp(p + 8, "heix", 4) || !memcmp(p + 8, "heim", 4) ||
		    !memcmp(p + 8, "heis", 4) || !memcmp(p + 8, "hevc", 4) || !memcmp(p + 8, "hevx", 4) ||
		    !memcmp(p + 8, "mif1", 4) || !memcmp(p + 8, "msf1", 4))
			return "HEIC";
	}
	if (n >= 4 && (!memcmp(p, "II*\0", 4) || !memcmp(p, "MM\0*", 4)))
		return "TIFF";
	if (n >= 4 && !memcmp(p, "8BPS", 4))
		return "PSD";
	if (n >= 4 && !memcmp(p, "qoif", 4))
		return "QOI";
	if (n >= 6 && p[0] == 0 && p[1] == 0 && (p[2] == 1 || p[2] == 2) && p[3] == 0 && (p[4] | p[5]) != 0)
		return "ICO";
	return NULL;
}

/* the size a PNG / GIF / BMP header claims (before stb_image, which calls more than 16384 a side corrupt): 0 when
   there is none to read */
static int claimed_size(const uint8_t *p, int n, int fmt, int *w, int *h)
{
	*w = *h = 0;
	if (fmt == IMG_PNG && n >= 24) {
		*w = (int)(rd32(p + 16, 0) & 0x7fffffff);
		*h = (int)(rd32(p + 20, 0) & 0x7fffffff);
	} else if (fmt == IMG_GIF && n >= 10) {
		*w = (int)rd16(p + 6, 1);
		*h = (int)rd16(p + 8, 1);
	} else if (fmt == IMG_BMP && n >= 26) {
		if (rd32(p + 14, 1) == 12) {     /* (the OS/2 header: 16-bit sizes) */
			*w = (int)rd16(p + 18, 1);
			*h = (int)rd16(p + 20, 1);
		} else {
			const int32_t bw = (int32_t)rd32(p + 18, 1), bh = (int32_t)rd32(p + 22, 1);

			*w = bw < 0 ? 0 : bw;
			*h = bh == INT32_MIN ? 0 : bh < 0 ? -bh : bh;   /* (negative: rows top-down) */
		}
	}
	return *w > 0 && *h > 0;
}

int img_probe(img_reader *r, img_hdr *h, char *err, int errlen)
{
	static const uint8_t png_sig[8] = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a };
	const uint8_t *p;
	const char *other;
	int n, rc = -1, w = 0, hh = 0, comp = 0, is16 = 0, cw, ch, fmt = IMG_NONE;

	memset(h, 0, sizeof(*h));
	h->orient = 1;
	h->file_size = r->size;
	if (r->size <= 0)
		return img_fail(err, errlen, "Datei ist leer");
	img_rd_seek(r, 0);
	n = img_rd_ensure(r, 64);
	if (r->err && n < 64 && n < r->size)
		return img_fail(err, errlen, "Datei kann nicht gelesen werden");
	p = r->buf + r->at;
	if (n >= 8 && !memcmp(p, png_sig, 8))
		fmt = IMG_PNG;
	else if (n >= 6 && (!memcmp(p, "GIF87a", 6) || !memcmp(p, "GIF89a", 6)))
		fmt = IMG_GIF;
	else if (n >= 2 && p[0] == 'B' && p[1] == 'M')
		fmt = IMG_BMP;
	if (fmt != IMG_NONE && claimed_size(p, n, fmt, &cw, &ch) && (cw > IMG_MAX_SIDE || ch > IMG_MAX_SIDE)) {
		/* (more than stb_image takes: refused before it; the largest of its kind from what the header says - a PNG's
		   IHDR, else the most bytes a pixel - so that the size named surely shows) */
		static const int png_comp[7] = { 1, 4, 3, 4, 2, 4, 4 };   /* gray, -, RGB, palette (alpha?), gray+a, -, RGBA */
		img_hdr t;

		memset(&t, 0, sizeof(t));
		t.fmt = fmt;
		t.name = fmt == IMG_PNG ? "PNG" : fmt == IMG_GIF ? "GIF" : "BMP";
		t.w = cw;
		t.h = ch;
		t.orient = 1;
		t.comp = 4;
		if (fmt == IMG_PNG) {
			const int known = n >= 29 && !memcmp(p + 12, "IHDR", 4) && p[25] <= 6;

			t.depth = known ? p[24] : 16;
			t.color = known ? p[25] : 6;
			t.interlace = known ? p[28] : 1;
			t.is16 = t.depth == 16;
			t.comp = png_comp[t.color];
		}
		img_rd_seek(r, 0);
		return img_fail_large(err, errlen, &t);
	}

	if (n >= 3 && p[0] == 0xff && p[1] == 0xd8 && p[2] == 0xff) {
		h->fmt = IMG_JPEG;
		h->name = "JPEG";
		rc = probe_jpeg(r, h, err, errlen);
		if (rc == 0) {
			img_rd_seek(r, 0);
			if (!img_stb_info(r, IMG_JPEG, &w, &hh, &comp, &is16) || w != h->w || hh != h->h)
				rc = img_fail(err, errlen, r->err ? "Datei kann nicht gelesen werden" : "Bild ist beschädigt");
		}
	} else if (n >= 8 && !memcmp(p, png_sig, 8)) {
		h->fmt = IMG_PNG;
		h->name = "PNG";
		/* IHDR is the first chunk: its bit depth, colour type and interlacing (stb_image checks them again); read
		   before stb_image moves the reader's buffer */
		if (n < 29 || memcmp(p + 12, "IHDR", 4) != 0) {
			rc = img_fail(err, errlen, "Bild ist beschädigt");
		} else {
			h->depth = p[24];
			h->color = p[25];
			h->interlace = p[28];
			rc = img_stb_info(r, IMG_PNG, &w, &hh, &comp, &is16) ? 0 :
			     img_fail(err, errlen, r->err ? "Datei kann nicht gelesen werden" : "Bild ist beschädigt");
		}
	} else if (n >= 6 && (!memcmp(p, "GIF87a", 6) || !memcmp(p, "GIF89a", 6))) {
		h->fmt = IMG_GIF;
		h->name = "GIF";
		rc = img_stb_info(r, IMG_GIF, &w, &hh, &comp, &is16) ? 0 :
		     img_fail(err, errlen, r->err ? "Datei kann nicht gelesen werden" : "Bild ist beschädigt");
	} else if (n >= 2 && p[0] == 'B' && p[1] == 'M') {
		h->fmt = IMG_BMP;
		h->name = "BMP";
		/* (read before stb_image moves the reader's buffer) */
		h->topdown = n >= 26 && rd32(p + 14, 1) >= 40 && (int32_t)rd32(p + 22, 1) < 0;
		rc = img_stb_info(r, IMG_BMP, &w, &hh, &comp, &is16) ? 0 :
		     img_fail(err, errlen, r->err ? "Datei kann nicht gelesen werden" : "Bild ist beschädigt");
	} else if ((other = other_format(p, n)) != NULL) {
		rc = img_fail(err, errlen, "%s wird noch nicht unterstützt", other);
	} else {
		rc = img_fail(err, errlen, "kein Bild");
	}
	img_rd_seek(r, 0);
	if (rc != 0)
		return rc;
	if (h->fmt != IMG_JPEG) {
		h->w = w;
		h->h = hh;
		h->comp = comp;
		h->is16 = is16;
		if (h->fmt == IMG_GIF)
			h->comp = 4;                 /* (stb_image's GIF is always RGBA) */
		if (h->fmt == IMG_PNG && (h->depth == 0 || h->color > 6))
			return img_fail(err, errlen, "Bild ist beschädigt");
	}
	if (h->w <= 0 || h->h <= 0 || h->comp < 1 || h->comp > 4)
		return img_fail(err, errlen, "Bild ist beschädigt");
	return 0;
}
