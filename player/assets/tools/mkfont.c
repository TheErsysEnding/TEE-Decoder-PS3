/* mkfont.c - TEE Media Player PS3 asset tool (Mac): renders a TrueType face into a signed-distance-field (SDF) glyph
   atlas and writes it as C source in the format of player/src/core/mp_font.h (mp_font_data).

     mkfont <font.ttf> <symbol> <name> <base_px> <spread_px> <embolden_x> <embolden_y> <out.c>
         embolden_x / _y: FT_Outline_EmboldenXY strength in thousandths of an em (0 0 = as drawn)
     mkfont --table <out.c>          writes mp_fonts.c (the table of the four faces)

   Every glyph of the player's character set (mp_font.h) is made from the face's own outlines:
     - the face's glyph where it has one;
     - otherwise composed the way the font composes its own accented letters: the base letter and the font's accent
       glyph (its ".case" form over capitals and ascenders), placed at the anchor the font's own composites use for that
       base (learned from them), or at the centre of the base's ink near its top / foot; plus a few letters built from
       the font's parts (Đ = Ð, the barred letters, Ĳ ĳ ŉ Ŀ ŀ, ĸ from k, ſ from f, Ŋ ŋ with the descender of j) -
       Lato 1.105 covers only Western and Polish Latin Extended-A;
     - arrows, the play triangles and the U+FFFD box drawn from the face's measured stems.
   The SDF comes from FreeType's own "sdf" renderer. Each glyph is checked against the exact Euclidean distance
   transform of its outline rasterized at K x the base size (common.c mask_sdf); where FreeType's field deviates by
   more than MAX_DEV pixels (its renderer is not exact for overlapping contours) or a glyph is made by clipping, the
   exact transform is the result. Kerning comes from the face's 'kern' table (FT_Get_Kerning); a composed letter
   kerns like its base. The output is the same for the same input on every run. */
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GLYPH_H
#include FT_OUTLINE_H
#include FT_BBOX_H
#include FT_MODULE_H
#include FT_SFNT_NAMES_H
#include FT_TRUETYPE_IDS_H
#include FT_ADVANCES_H

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "common.h"

#define K 15                  /* exact transform: mask pixels a base pixel (odd: texel centres are pixel centres) */
#define FU 16                 /* outline coordinates: 1/16 font unit */
#define MAX_DEV 0.25          /* base px: FreeType's field may differ this much from the exact one in the band */
#define MAXG 512
#define MIN_KERN_EM 0.004     /* kerning pairs smaller than this (in em) are left out: < 0.5 px at 120 px */

/* ---- outlines in font units x FU, y up --------------------------------------------------------------------------- */

typedef struct {
	int np, nc, capp, capc;
	FT_Vector *p;
	unsigned char *t;
	unsigned short *c;
} olx;

static void ol_free(olx *o)
{
	free(o->p);
	free(o->t);
	free(o->c);
	memset(o, 0, sizeof *o);
}

static void ol_reserve(olx *o, int np, int nc)
{
	if (np > 65000 || nc > 65000)
		die("outline too large");
	if (np > o->capp) {
		o->capp = np + 64;
		o->p = realloc(o->p, sizeof(FT_Vector) * o->capp);
		o->t = realloc(o->t, (size_t)o->capp);
		if (!o->p || !o->t)
			die("out of memory");
	}
	if (nc > o->capc) {
		o->capc = nc + 16;
		o->c = realloc(o->c, sizeof(unsigned short) * o->capc);
		if (!o->c)
			die("out of memory");
	}
}

static void ol_append(olx *d, const olx *s, long dx, long dy)
{
	ol_reserve(d, d->np + s->np, d->nc + s->nc);
	for (int i = 0; i < s->np; i++) {
		d->p[d->np + i].x = s->p[i].x + dx;
		d->p[d->np + i].y = s->p[i].y + dy;
		d->t[d->np + i] = s->t[i];
	}
	for (int i = 0; i < s->nc; i++)
		d->c[d->nc + i] = (unsigned short)(s->c[i] + d->np);
	d->np += s->np;
	d->nc += s->nc;
}

static void ol_copy(olx *d, const olx *s)
{
	memset(d, 0, sizeof *d);
	ol_append(d, s, 0, 0);
}

/* x' = a x + b y + e, y' = c x + d y + f */
static void ol_xform(olx *o, double a, double b, double c, double d, double e, double f)
{
	for (int i = 0; i < o->np; i++) {
		double x = (double)o->p[i].x, y = (double)o->p[i].y;
		o->p[i].x = lround(a * x + b * y + e);
		o->p[i].y = lround(c * x + d * y + f);
	}
}

static FT_Outline ol_view(const olx *o)
{
	FT_Outline v;
	v.n_points = (unsigned short)o->np;
	v.n_contours = (unsigned short)o->nc;
	v.points = o->p;
	v.tags = o->t;
	v.contours = o->c;
	v.flags = FT_OUTLINE_NONE;
	return v;
}

typedef struct { double x0, y0, x1, y1; } box;

static box ol_bbox(const olx *o)
{
	box b = { 0, 0, 0, 0 };
	if (!o->np)
		return b;
	FT_Outline v = ol_view(o);
	FT_BBox bb;
	FT_Outline_Get_BBox(&v, &bb);
	b.x0 = (double)bb.xMin;
	b.y0 = (double)bb.yMin;
	b.x1 = (double)bb.xMax;
	b.y1 = (double)bb.yMax;
	return b;
}

/* one closed contour of on-curve points (xy pairs, font units x FU) */
static void ol_poly(olx *o, const double *xy, int n)
{
	ol_reserve(o, o->np + n, o->nc + 1);
	for (int i = 0; i < n; i++) {
		o->p[o->np + i].x = lround(xy[2 * i]);
		o->p[o->np + i].y = lround(xy[2 * i + 1]);
		o->t[o->np + i] = FT_CURVE_TAG_ON;
	}
	o->np += n;
	o->c[o->nc++] = (unsigned short)(o->np - 1);
}

/* a convex polygon (xy, n vertices, any orientation) with its corners rounded to radius r, as one contour in the
   TrueType orientation (clockwise, y up) - or counter-clockwise when hole != 0 */
static void ol_round_poly(olx *o, const double *xy, int n, double r, int hole)
{
	double area = 0;
	for (int i = 0; i < n; i++) {
		int j = (i + 1) % n;
		area += xy[2 * i] * xy[2 * j + 1] - xy[2 * j] * xy[2 * i + 1];
	}
	int ccw = area > 0;
	enum { SEG = 12 };
	double *out = xmalloc(sizeof(double) * 2 * n * (SEG + 1));
	int m = 0;
	for (int k = 0; k < n; k++) {
		/* walk counter-clockwise */
		int i = ccw ? k : n - 1 - k;
		int ip = ccw ? (i + n - 1) % n : (i + 1) % n, in = ccw ? (i + 1) % n : (i + n - 1) % n;
		double vx = xy[2 * i], vy = xy[2 * i + 1];
		double ax = xy[2 * ip] - vx, ay = xy[2 * ip + 1] - vy, bx = xy[2 * in] - vx, by = xy[2 * in + 1] - vy;
		double la = hypot(ax, ay), lb = hypot(bx, by);
		ax /= la, ay /= la, bx /= lb, by /= lb;
		double cosang = ax * bx + ay * by, ang = acos(fmax(-1.0, fmin(1.0, cosang)));
		if (r <= 0 || ang > 3.1) {
			out[2 * m] = vx, out[2 * m + 1] = vy, m++;
			continue;
		}
		double dist = r / sin(ang / 2);            /* vertex -> arc centre along the bisector */
		double hx = ax + bx, hy = ay + by, hl = hypot(hx, hy);
		double cx = vx + hx / hl * dist, cy = vy + hy / hl * dist;
		double t = r / tan(ang / 2);               /* vertex -> tangent points */
		double p0x = vx + ax * t, p0y = vy + ay * t, p1x = vx + bx * t, p1y = vy + by * t;
		double a0 = atan2(p0y - cy, p0x - cx), a1 = atan2(p1y - cy, p1x - cx);
		while (a1 < a0)
			a1 += 2 * M_PI;
		if (a1 - a0 > M_PI)
			a1 -= 2 * M_PI;
		for (int s = 0; s <= SEG; s++) {
			double a = a0 + (a1 - a0) * s / SEG;
			out[2 * m] = cx + r * cos(a), out[2 * m + 1] = cy + r * sin(a), m++;
		}
	}
	/* out is counter-clockwise; TrueType outer contours are clockwise */
	if (!hole) {
		for (int i = 0; i < m / 2; i++) {
			double tx = out[2 * i], ty = out[2 * i + 1];
			out[2 * i] = out[2 * (m - 1 - i)], out[2 * i + 1] = out[2 * (m - 1 - i) + 1];
			out[2 * (m - 1 - i)] = tx, out[2 * (m - 1 - i) + 1] = ty;
		}
	}
	ol_poly(o, out, m);
	free(out);
}

/* ---- the face ------------------------------------------------------------------------------------------------------ */

typedef struct {
	FT_Library lib;
	FT_Face face;
	const char *path;
	int upem, base, spread;
	double emb_x, emb_y;          /* font units x FU */
	double em;                    /* font units x FU an em */
	int mono;
	/* measured on the (emboldened) outlines, font units x FU */
	double cap, xh, asc, stem, bar_w, bar_y;
	FT_UInt acc_lc[16], acc_uc[16];
	long anchor_top[4096];        /* by glyph index: the x the font's composites centre a top accent on; LONG_MIN = none */
	int anchor_sym[4096];         /* learned from a symmetric accent (not grave / acute) */
} face_ctx;

static FT_UInt gidx(face_ctx *X, uint32_t cp)
{
	return FT_Get_Char_Index(X->face, cp);
}

static FT_UInt gname(face_ctx *X, const char *name)
{
	if (!FT_HAS_GLYPH_NAMES(X->face))
		return 0;
	return FT_Get_Name_Index(X->face, name);
}

/* the glyph's outline in font units x FU (emboldened if the face is), and its advance */
static void load(face_ctx *X, FT_UInt gi, olx *o, long *adv)
{
	if (FT_Load_Glyph(X->face, gi, FT_LOAD_NO_SCALE))
		die("%s: cannot load glyph %u", X->path, gi);
	FT_GlyphSlot s = X->face->glyph;
	if (s->format != FT_GLYPH_FORMAT_OUTLINE)
		die("%s: glyph %u is not an outline", X->path, gi);
	memset(o, 0, sizeof *o);
	ol_reserve(o, s->outline.n_points, s->outline.n_contours);
	for (int i = 0; i < s->outline.n_points; i++) {
		o->p[i].x = s->outline.points[i].x * FU;
		o->p[i].y = s->outline.points[i].y * FU;
		o->t[i] = s->outline.tags[i];
	}
	for (int i = 0; i < s->outline.n_contours; i++)
		o->c[i] = s->outline.contours[i];
	o->np = s->outline.n_points;
	o->nc = s->outline.n_contours;
	if (o->np && (X->emb_x > 0 || X->emb_y > 0)) {
		FT_Outline v = ol_view(o);
		FT_Outline_EmboldenXY(&v, (FT_Pos)lround(X->emb_x), (FT_Pos)lround(X->emb_y));
	}
	if (adv) {
		FT_Fixed a;
		if (FT_Get_Advance(X->face, gi, FT_LOAD_NO_SCALE, &a))
			die("%s: no advance for glyph %u", X->path, gi);
		*adv = (long)a * FU + lround(X->emb_x);
	}
}

/* ---- probes: an outline rasterized coarsely, for measuring stems and bars --------------------------------------------- */

#define PRB (2 * FU)          /* font units x FU a probe pixel */

typedef struct {
	long x0, y0;              /* the probe's bottom left, probe pixels */
	int w, h;
	uint8_t *m;               /* row 0 = top */
} probe;

static void probe_make(face_ctx *X, const olx *o, probe *pr)
{
	box b = ol_bbox(o);
	pr->x0 = (long)floor(b.x0 / PRB) - 2;
	pr->y0 = (long)floor(b.y0 / PRB) - 2;
	pr->w = (int)((long)ceil(b.x1 / PRB) - pr->x0 + 2);
	pr->h = (int)((long)ceil(b.y1 / PRB) - pr->y0 + 2);
	pr->m = xcalloc((size_t)pr->w * pr->h, 1);
	olx t;
	ol_copy(&t, o);
	ol_xform(&t, 64.0 / PRB, 0, 0, 64.0 / PRB, -64.0 * pr->x0, -64.0 * pr->y0);
	FT_Outline v = ol_view(&t);
	FT_Bitmap bm;
	memset(&bm, 0, sizeof bm);
	bm.rows = (unsigned)pr->h;
	bm.width = (unsigned)pr->w;
	bm.pitch = pr->w;
	bm.buffer = pr->m;
	bm.num_grays = 256;
	bm.pixel_mode = FT_PIXEL_MODE_GRAY;
	if (FT_Outline_Get_Bitmap(X->lib, &v, &bm))
		die("probe raster");
	for (size_t i = 0; i < (size_t)pr->w * pr->h; i++)
		pr->m[i] = pr->m[i] >= 128;
	ol_free(&t);
}

static int probe_at(const probe *pr, int px, int py)    /* probe pixel, y up */
{
	if (px < 0 || py < 0 || px >= pr->w || py >= pr->h)
		return 0;
	return pr->m[(size_t)(pr->h - 1 - py) * pr->w + px];
}

/* the ink runs of the row at height y: pairs (x0, x1), font units x FU; returns how many */
static int probe_row(const probe *pr, double y, double *runs, int max)
{
	int py = (int)floor(y / PRB) - (int)pr->y0, n = 0;
	for (int x = 0; x < pr->w && n < max;) {
		if (!probe_at(pr, x, py)) {
			x++;
			continue;
		}
		int s = x;
		while (x < pr->w && probe_at(pr, x, py))
			x++;
		runs[2 * n] = (double)(s + pr->x0) * PRB;
		runs[2 * n + 1] = (double)(x + pr->x0) * PRB;
		n++;
	}
	return n;
}

/* the vertical ink run at column x nearest to height y: (y0, y1), font units x FU; 0 if the column is empty */
static int probe_col(const probe *pr, double x, double y, double *y0, double *y1)
{
	int px = (int)floor(x / PRB) - (int)pr->x0, py = (int)floor(y / PRB) - (int)pr->y0;
	int best = -1, bs = 0, be = 0;
	for (int yy = 0; yy < pr->h;) {
		if (!probe_at(pr, px, yy)) {
			yy++;
			continue;
		}
		int s = yy;
		while (yy < pr->h && probe_at(pr, px, yy))
			yy++;
		int d = py < s ? s - py : py >= yy ? py - yy + 1 : 0;
		if (best < 0 || d < best)
			best = d, bs = s, be = yy;
	}
	if (best < 0)
		return 0;
	*y0 = (double)(bs + pr->y0) * PRB;
	*y1 = (double)(be + pr->y0) * PRB;
	return 1;
}

/* the horizontal extent of all ink between heights ya and yb: (x0, x1); 0 if none */
static int ink_extent(face_ctx *X, const olx *o, double ya, double yb, double *x0, double *x1)
{
	probe pr;
	probe_make(X, o, &pr);
	int found = 0;
	for (double y = ya; y <= yb; y += PRB) {
		double runs[64];
		int n = probe_row(&pr, y, runs, 32);
		if (!n)
			continue;
		if (!found || runs[0] < *x0)
			*x0 = runs[0];
		if (!found || runs[2 * n - 1] > *x1)
			*x1 = runs[2 * n - 1];
		found = 1;
	}
	free(pr.m);
	return found;
}

/* the run at height y: index 0 = leftmost, -1 = rightmost */
static int run_at(face_ctx *X, const olx *o, double y, int which, double *x0, double *x1)
{
	probe pr;
	probe_make(X, o, &pr);
	double runs[64];
	int n = probe_row(&pr, y, runs, 32);
	free(pr.m);
	if (!n)
		return 0;
	int i = which < 0 ? n - 1 : which < n ? which : n - 1;
	*x0 = runs[2 * i];
	*x1 = runs[2 * i + 1];
	return 1;
}

static int col_at(face_ctx *X, const olx *o, double x, double y, double *y0, double *y1)
{
	probe pr;
	probe_make(X, o, &pr);
	int r = probe_col(&pr, x, y, y0, y1);
	free(pr.m);
	return r;
}

/* ---- accents --------------------------------------------------------------------------------------------------- */

enum { A_GRAVE, A_ACUTE, A_CIRC, A_CARON, A_BREVE, A_DOT, A_RING, A_TILDE, A_DIER, A_MACRON, A_DACUTE,
       A_SALT, A_TCOMMA, A_OGONEK, A_CEDILLA, A_COMMA, A_COUNT };
static const struct { uint32_t cp; const char *lc, *uc; } acc_def[A_COUNT] = {
	[A_GRAVE] = { 0x0060, "grave", "grave.case" },
	[A_ACUTE] = { 0x00B4, "acute", "acute.case" },
	[A_CIRC] = { 0x02C6, "circumflex", "circumflex.case" },
	[A_CARON] = { 0x02C7, "caron", "caron.case" },
	[A_BREVE] = { 0x02D8, "breve", "breve.case" },
	[A_DOT] = { 0x02D9, "dotaccent", "dotaccent.case" },
	[A_RING] = { 0x02DA, "ring", "ring.case" },
	[A_TILDE] = { 0x02DC, "tilde", "tilde.case" },
	[A_DIER] = { 0x00A8, "dieresis", "dieresis.case" },
	[A_MACRON] = { 0x00AF, "macron", "macron.case" },
	[A_DACUTE] = { 0x02DD, "hungarumlaut", "hungarumlaut.case" },
	[A_SALT] = { 0, "caron.salt", "caron.salt" },
	[A_TCOMMA] = { 0, "undercommaaccent", NULL },
	[A_OGONEK] = { 0x02DB, "ogonek", NULL },
	[A_CEDILLA] = { 0x00B8, "cedilla", NULL },
	[A_COMMA] = { 0, "undercommaaccent", NULL },
};

static void find_accents(face_ctx *X)
{
	for (int a = 0; a < A_COUNT; a++) {
		FT_UInt lc = acc_def[a].cp ? gidx(X, acc_def[a].cp) : 0;
		if (!lc)
			lc = gname(X, acc_def[a].lc);
		FT_UInt uc = acc_def[a].uc ? gname(X, acc_def[a].uc) : 0;
		X->acc_lc[a] = lc;
		X->acc_uc[a] = uc ? uc : lc;
	}
}

/* learns the top-accent anchor of every base glyph from the font's composites (base + accent at an offset): the
   font centres the accent's advance box on the anchor */
static void learn_anchors(face_ctx *X)
{
	for (int i = 0; i < 4096; i++)
		X->anchor_top[i] = LONG_MIN, X->anchor_sym[i] = 0;
	for (FT_UInt gi = 0; gi < (FT_UInt)X->face->num_glyphs && gi < 4096; gi++) {
		if (FT_Load_Glyph(X->face, gi, FT_LOAD_NO_SCALE | FT_LOAD_NO_RECURSE))
			continue;
		FT_GlyphSlot s = X->face->glyph;
		if (s->format != FT_GLYPH_FORMAT_COMPOSITE || s->num_subglyphs != 2)
			continue;
		FT_Int b, a, bx, by, ax, ay;
		FT_UInt fb, fa;
		FT_Matrix m;
		if (FT_Get_SubGlyph_Info(s, 0, &b, &fb, &bx, &by, &m) || FT_Get_SubGlyph_Info(s, 1, &a, &fa, &ax, &ay, &m))
			continue;
		if (!(fb & FT_SUBGLYPH_FLAG_ARGS_ARE_XY_VALUES) || !(fa & FT_SUBGLYPH_FLAG_ARGS_ARE_XY_VALUES) || bx || by)
			continue;
		if (b < 0 || b >= 4096)
			continue;
		int kind = -1;
		for (int k = 0; k <= A_DACUTE; k++)
			if ((FT_UInt)a == X->acc_lc[k] || (FT_UInt)a == X->acc_uc[k])
				kind = k;
		if (kind < 0)
			continue;
		FT_Fixed adv;
		FT_Get_Advance(X->face, (FT_UInt)a, FT_LOAD_NO_SCALE, &adv);
		int sym = kind != A_GRAVE && kind != A_ACUTE;
		if (X->anchor_top[b] == LONG_MIN || (sym && !X->anchor_sym[b])) {
			/* the emboldened outlines moved right by half the strength: so do the anchors */
			X->anchor_top[b] = ((long)ax + (long)adv / 2) * FU + lround(X->emb_x / 2);
			X->anchor_sym[b] = sym;
		}
	}
}

/* ---- recipes: how a glyph is made ----------------------------------------------------------------------------------- */

typedef struct {
	olx ol;
	int keep;                 /* 1: only the part inside `kbox` counts */
	box kbox;
	int ncut;                 /* parts inside these boxes are removed */
	box cut[4];
} layer;

typedef struct {
	int nl;
	layer l[3];
	long adv;                 /* font units x FU */
	FT_UInt kl, kr;           /* the glyphs whose kerning this one uses on its left / right side (0: none) */
	char src;                 /* 'n' the face's own, 'c' composed, 's' drawn */
} recipe;

static void rc_free(recipe *r)
{
	for (int i = 0; i < r->nl; i++)
		ol_free(&r->l[i].ol);
	memset(r, 0, sizeof *r);
}

static layer *rc_layer(recipe *r)
{
	if (r->nl >= 3)
		die("too many layers");
	layer *l = &r->l[r->nl++];
	memset(l, 0, sizeof *l);
	return l;
}

static int is_upper_base(uint32_t cp)
{
	return (cp >= 'A' && cp <= 'Z') || (cp >= 0xC0 && cp <= 0xDE);
}

/* the x a top accent is centred on, for a base without a learned anchor: the centre of the ink near its top */
static double top_anchor(face_ctx *X, FT_UInt gi, const olx *b, uint32_t base_cp, int over_ascender)
{
	if (!over_ascender && gi < 4096 && X->anchor_top[gi] != LONG_MIN)
		return (double)X->anchor_top[gi];
	box bb = ol_bbox(b);
	double ya, yb, x0 = 0, x1 = 0;
	if (over_ascender) {
		ya = X->xh + 0.35 * (bb.y1 - X->xh);
		yb = bb.y1 - 0.08 * (bb.y1 - X->xh);
	} else if (is_upper_base(base_cp)) {
		ya = 0.74 * bb.y1;
		yb = 0.96 * bb.y1;
	} else {
		ya = 0.62 * X->xh;
		yb = 0.92 * X->xh;
	}
	if (!ink_extent(X, b, ya, yb, &x0, &x1))
		return (bb.x0 + bb.x1) / 2;
	return (x0 + x1) / 2;
}

/* the x a bottom accent is centred on: the centre of the ink near the baseline (the stem for t) */
static double bottom_anchor(face_ctx *X, const olx *b, uint32_t base_cp)
{
	double x0 = 0, x1 = 0;
	if (base_cp == 't' && run_at(X, b, 0.5 * X->xh, 0, &x0, &x1))
		return (x0 + x1) / 2;
	box bb = ol_bbox(b);
	if (!ink_extent(X, b, 0.02 * X->em, 0.10 * X->em, &x0, &x1))
		return (bb.x0 + bb.x1) / 2;
	return (x0 + x1) / 2;
}

/* base + accent: the one-layer recipe of a composed letter */
static void compose(face_ctx *X, recipe *r, uint32_t base_cp, FT_UInt base_gi, const olx *base_ol, long base_adv,
                    int acc)
{
	olx b;
	if (base_ol)
		ol_copy(&b, base_ol);
	else
		load(X, base_gi, &b, &base_adv);
	box bb = ol_bbox(&b);
	int upper = is_upper_base(base_cp);
	int tall = bb.y1 > X->xh * 1.2;                  /* capitals and ascenders take the .case accents */
	int over_asc = tall && !upper;                   /* a lowercase ascender: the accent goes over the stem, raised */
	FT_UInt agi = (tall && acc <= A_DACUTE) ? X->acc_uc[acc] : X->acc_lc[acc];
	if (!agi)
		die("%s: no accent %d for U+%04X", X->path, acc, base_cp);
	olx a;
	long aadv;
	load(X, agi, &a, &aadv);
	box ab = ol_bbox(&a);
	double dx = 0, dy = 0;
	layer *l = rc_layer(r);
	if (acc <= A_DACUTE) {
		double ax = top_anchor(X, base_gi, &b, base_cp, over_asc);
		dx = ax - (double)(aadv - lround(X->emb_x)) / 2 - X->emb_x / 2;
		if (over_asc && bb.y1 > X->cap)
			dy = bb.y1 - X->cap;
	} else if (acc == A_SALT) {
		/* the apostrophe-like caron right of the stem's top (ď ľ ť Ľ) */
		double x0 = 0, x1 = 0, ys = upper ? 0.80 * X->cap : bb.y1 - 0.12 * (bb.y1 - X->xh);
		if (!run_at(X, &b, ys, upper ? 0 : -1, &x0, &x1))
			die("salt: no stem");
		dx = x1 + 0.028 * X->em - ab.x0;
		dy = (upper ? X->cap : X->asc) - ab.y1;
		double right = ab.x1 + dx + 0.045 * X->em;
		if (right > base_adv)
			base_adv = lround(right);
	} else if (acc == A_TCOMMA) {
		/* ģ: the comma below turned over and set above */
		ol_xform(&a, -1, 0, 0, -1, 0, 0);
		ab = ol_bbox(&a);
		double ax = top_anchor(X, base_gi, &b, base_cp, 0);
		olx acute;
		load(X, X->acc_lc[A_ACUTE], &acute, NULL);
		box cb = ol_bbox(&acute);
		ol_free(&acute);
		dx = ax - (ab.x0 + ab.x1) / 2;
		dy = cb.y0 - ab.y0;
	} else if (acc == A_OGONEK) {
		double x0 = 0, x1 = 0, xmax;
		if (base_cp == 'u' && run_at(X, &b, 0.5 * X->xh, -1, &x0, &x1))
			xmax = x1 + 0.055 * X->em;                   /* like the font's ą: hanging from the right stem */
		else if (base_cp == 'U')
			xmax = (bb.x0 + bb.x1) / 2 + 0.26 * (bb.x1 - bb.x0);
		else if (run_at(X, &b, 0.3 * X->xh, 0, &x0, &x1))
			xmax = x1 + 0.03 * X->em;                    /* Į į: from the stem */
		else
			xmax = bb.x1;
		dx = xmax - ab.x1;
	} else {                                          /* cedilla, comma below */
		double ax = bottom_anchor(X, &b, base_cp);
		dx = ax - (ab.x0 + ab.x1) / 2;
	}
	ol_append(&l->ol, &b, 0, 0);
	ol_append(&l->ol, &a, lround(dx), lround(dy));
	r->adv = base_adv;
	r->src = 'c';
	ol_free(&a);
	ol_free(&b);
}

/* a bar (rectangle) added to a base: Ħ ħ Ŧ ŧ đ */
static void add_bar(layer *l, double x0, double x1, double yc, double th)
{
	double xy[8] = { x0, yc - th / 2, x0, yc + th / 2, x1, yc + th / 2, x1, yc - th / 2 };
	ol_poly(&l->ol, xy, 4);
}

static void barred(face_ctx *X, recipe *r, uint32_t cp)
{
	uint32_t base = cp == 0x126 ? 'H' : cp == 0x127 ? 'h' : cp == 0x166 ? 'T' : cp == 0x167 ? 't' : 'd';
	FT_UInt gi = gidx(X, base);
	olx b;
	long adv;
	load(X, gi, &b, &adv);
	box bb = ol_bbox(&b);
	layer *l = rc_layer(r);
	ol_append(&l->ol, &b, 0, 0);
	double s0 = 0, s1 = 0, y0 = 0, y1 = 0;
	if (cp == 0x126) {                                /* Ħ: a bar through the upper counter, over both stems */
		double l0 = 0, l1 = 0, r0 = 0, r1 = 0;
		if (!run_at(X, &b, 0.85 * X->cap, 0, &l0, &l1) || !run_at(X, &b, 0.85 * X->cap, -1, &r0, &r1) ||
		    !col_at(X, &b, (l1 + r0) / 2, 0.5 * X->cap, &y0, &y1))
			die("Ħ: no stems / crossbar in H");
		double ext = fmin(0.55 * (l1 - l0), l0 - 0.012 * X->em);
		add_bar(l, l0 - ext, r1 + ext, y1 + 0.5 * (X->cap - y1), y1 - y0);
	} else if (cp == 0x166) {                         /* Ŧ: a bar across the stem, half way up */
		olx h;
		long hadv;
		load(X, gidx(X, 'H'), &h, &hadv);
		double h0 = 0, h1 = 0, hr0 = 0, hr1 = 0;
		if (!run_at(X, &b, 0.4 * X->cap, 0, &s0, &s1) || !run_at(X, &h, 0.85 * X->cap, 0, &h0, &h1) ||
		    !run_at(X, &h, 0.85 * X->cap, -1, &hr0, &hr1) || !col_at(X, &h, (h1 + hr0) / 2, 0.5 * X->cap, &y0, &y1))
			die("Ŧ: no stem in T / crossbar in H");
		ol_free(&h);
		double half = 0.20 * X->em;
		add_bar(l, (s0 + s1) / 2 - half, (s0 + s1) / 2 + half, 0.47 * X->cap, y1 - y0);
	} else if (cp == 0x167) {                         /* ŧ: a second bar under the crossbar */
		if (!col_at(X, &b, bb.x0 + 0.02 * X->em, X->xh, &y0, &y1))
			die("ŧ: no crossbar");
		/* the crossbar's extent: from its first run's start to its last run's end */
		double c0 = 0, c1 = 0, x0 = 0, x1 = 0;
		if (!run_at(X, &b, (y0 + y1) / 2, 0, &c0, &c1) || !run_at(X, &b, (y0 + y1) / 2, -1, &x0, &x1))
			die("ŧ: no crossbar");
		add_bar(l, c0, x1, 0.48 * X->xh, y1 - y0);
	} else {                                          /* ħ đ: a bar across the ascender */
		if (!run_at(X, &b, X->xh + 0.55 * (X->asc - X->xh), cp == 0x127 ? 0 : -1, &s0, &s1))
			die("ħ / đ: no ascender");
		olx t;
		long tadv;
		load(X, gidx(X, 't'), &t, &tadv);
		box tb = ol_bbox(&t);
		if (!col_at(X, &t, tb.x0 + 0.02 * X->em, X->xh, &y0, &y1))
			die("ħ: no crossbar in t");
		ol_free(&t);
		double w = s1 - s0, ext = 0.85 * w;
		double x0 = s0 - ext, x1 = s1 + ext;
		if (cp == 0x127 && x0 < 0.02 * X->em)
			x0 = 0.02 * X->em;
		if (x1 + 0.04 * X->em > adv)
			adv = lround(x1 + 0.04 * X->em);
		add_bar(l, x0, x1, X->xh + 0.52 * (X->asc - X->xh), y1 - y0);
	}
	r->adv = adv;
	r->kl = r->kr = gi;
	r->src = 'c';
	ol_free(&b);
}

/* the dotless j: j without its dot (the contour wholly above the x-height) */
static void dotless_j(face_ctx *X, olx *out, long *adv)
{
	olx j;
	load(X, gidx(X, 'j'), &j, adv);
	memset(out, 0, sizeof *out);
	for (int c = 0; c < j.nc; c++) {
		int s = c ? j.c[c - 1] + 1 : 0, e = j.c[c];
		double ymin = 1e30;
		for (int i = s; i <= e; i++)
			ymin = fmin(ymin, (double)j.p[i].y);
		if (ymin > 0.9 * X->xh)
			continue;
		olx one;
		memset(&one, 0, sizeof one);
		ol_reserve(&one, e - s + 1, 1);
		for (int i = s; i <= e; i++)
			one.p[i - s] = j.p[i], one.t[i - s] = j.t[i];
		one.np = e - s + 1;
		one.c[0] = (unsigned short)(e - s);
		one.nc = 1;
		ol_append(out, &one, 0, 0);
		ol_free(&one);
	}
	ol_free(&j);
}

/* two glyphs side by side: Ĳ ĳ ŉ */
static void pair(face_ctx *X, recipe *r, uint32_t a, uint32_t b, double step)
{
	olx oa, ob;
	long aa, ab;
	load(X, gidx(X, a), &oa, &aa);
	load(X, gidx(X, b), &ob, &ab);
	layer *l = rc_layer(r);
	long dx = lround(step * (double)(aa - lround(X->emb_x)));
	ol_append(&l->ol, &oa, 0, 0);
	ol_append(&l->ol, &ob, dx, 0);
	r->adv = dx + ab;
	r->kl = gidx(X, a);
	r->kr = gidx(X, b);
	r->src = 'c';
	ol_free(&oa);
	ol_free(&ob);
}

/* Ŀ ŀ: L / l and the middle dot right of the stem */
static void ldot(face_ctx *X, recipe *r, uint32_t cp)
{
	int upper = cp == 0x13F;
	FT_UInt gi = gidx(X, upper ? 'L' : 'l');
	olx b, d;
	long adv, dadv;
	load(X, gi, &b, &adv);
	load(X, gidx(X, 0xB7), &d, &dadv);
	box db = ol_bbox(&d);
	double s0 = 0, s1 = 0;
	run_at(X, &b, upper ? 0.6 * X->cap : 0.6 * X->xh, 0, &s0, &s1);
	double dx = s1 + (upper ? 0.07 : 0.06) * X->em - db.x0;
	double dy = upper ? 0.5 * X->cap - (db.y0 + db.y1) / 2 : 0;
	layer *l = rc_layer(r);
	ol_append(&l->ol, &b, 0, 0);
	ol_append(&l->ol, &d, lround(dx), lround(dy));
	if (!upper)
		adv = lround(db.x1 + dx + ((double)dadv - db.x1));
	r->adv = adv;
	r->kl = gi;
	r->kr = upper ? gi : gidx(X, 0xB7);
	r->src = 'c';
	ol_free(&b);
	ol_free(&d);
}

/* Ŋ ŋ: N / n whose right stem goes on into the descender of j */
static void eng(face_ctx *X, recipe *r, uint32_t cp)
{
	int upper = cp == 0x14A;
	FT_UInt gi = gidx(X, upper ? 'N' : 'n');
	olx b, j;
	long adv, jadv;
	load(X, gi, &b, &adv);
	dotless_j(X, &j, &jadv);
	double s0 = 0, s1 = 0, j0 = 0, j1 = 0;
	run_at(X, &b, upper ? 0.6 * X->cap : 0.5 * X->xh, -1, &s0, &s1);
	run_at(X, &j, 0.5 * X->xh, -1, &j0, &j1);
	/* the hook scaled to the stem's width, its stem on the base's stem */
	double sx = (s1 - s0) / (j1 - j0);
	ol_xform(&j, sx, 0, 0, 1, (s0 + s1) / 2 - sx * (j0 + j1) / 2, 0);
	layer *l = rc_layer(r);
	ol_append(&l->ol, &b, 0, 0);
	layer *h = rc_layer(r);
	ol_append(&h->ol, &j, 0, 0);
	h->keep = 1;
	h->kbox = (box){ -1e9, -1e9, 1e9, 0.05 * X->xh };
	r->adv = adv;
	r->kl = r->kr = gi;
	r->src = 'c';
	ol_free(&b);
	ol_free(&j);
}

/* ĸ: k cut at the top of its arm */
static void kra(face_ctx *X, recipe *r)
{
	FT_UInt gi = gidx(X, 'k');
	olx b;
	long adv;
	load(X, gi, &b, &adv);
	box bb = ol_bbox(&b);
	double y0 = 0, y1 = 0;
	if (!col_at(X, &b, bb.x1 - 0.03 * X->em, X->xh, &y0, &y1))
		die("ĸ: no arm");
	layer *l = rc_layer(r);
	ol_append(&l->ol, &b, 0, 0);
	l->keep = 1;
	l->kbox = (box){ -1e9, -1e9, 1e9, y1 };
	r->adv = adv;
	r->kl = r->kr = gi;
	r->src = 'c';
	ol_free(&b);
}

/* ſ: f without the crossbar */
static void long_s(face_ctx *X, recipe *r)
{
	FT_UInt gi = gidx(X, 'f');
	olx b;
	long adv;
	load(X, gi, &b, &adv);
	box bb = ol_bbox(&b);
	double y0 = 0, y1 = 0, s0 = 0, s1 = 0;
	if (!col_at(X, &b, bb.x0 + 0.015 * X->em, X->xh, &y0, &y1) || !run_at(X, &b, 0.4 * X->xh, 0, &s0, &s1))
		die("ſ: no crossbar / stem");
	layer *l = rc_layer(r);
	ol_append(&l->ol, &b, 0, 0);
	double m = 0.01 * X->em;
	l->ncut = 2;
	l->cut[0] = (box){ -1e9, y0 - m, s0, y1 + m };
	l->cut[1] = (box){ s1, y0 - m, 1e9, y1 + m };
	r->adv = adv;
	r->kl = r->kr = gi;
	r->src = 'c';
	ol_free(&b);
}

/* ---- drawn glyphs: arrows, triangles, the U+FFFD box ----------------------------------------------------------------- */

static void arrow(face_ctx *X, recipe *r, uint32_t cp)
{
	double w = X->bar_w, sb = 0.07 * X->em, len = 0.72 * X->em, arm = 0.29 * X->em;
	double q = sqrt(0.5);
	/* a right-pointing arrow along +x with its axis at y = 0, outer tip at x = len */
	double tip = len - w / sqrt(2.0);
	double ex = tip - arm * q, ey = arm * q;         /* the arm's end, on the centre line */
	double nx = q * w / 2, ny = q * w / 2;           /* half the stroke, normal to the upper arm (direction (-q, q)) */
	double head[12] = {
		len, 0,                                   /* outer tip */
		ex + nx, ey + ny,                         /* upper arm, outer side of its end */
		ex - nx, ey - ny,                         /* upper arm, inner side */
		tip - w / sqrt(2.0), 0,                   /* inner corner */
		ex - nx, -ey + ny,                        /* lower arm, inner side */
		ex + nx, -ey - ny,                        /* lower arm, outer side */
	};
	double shaft[8] = { 0, -w / 2, 0, w / 2, tip, w / 2, tip, -w / 2 };
	int horizontal = cp == 0x2190 || cp == 0x2192;
	int flip = cp == 0x2190 || cp == 0x2193;
	layer *l = rc_layer(r);
	double *parts[2] = { head, shaft };
	int counts[2] = { 6, 4 };
	double hw = arm * q + w;                          /* half the head's height */
	for (int p = 0; p < 2; p++) {
		double xy[12];
		for (int i = 0; i < counts[p]; i++) {
			double x = parts[p][2 * i], y = parts[p][2 * i + 1];
			if (flip)
				x = len - x;
			double ox, oy;
			if (horizontal)
				ox = sb + x, oy = X->bar_y + y;
			else
				ox = sb + hw + y, oy = x;                 /* up: along +y from the baseline to the cap height */
			xy[2 * i] = ox, xy[2 * i + 1] = oy;
		}
		if (!horizontal) {
			double s = X->cap / len;                     /* vertical arrows span baseline .. cap height */
			for (int i = 0; i < counts[p]; i++)
				xy[2 * i + 1] *= s;
		}
		/* TrueType orientation: clockwise */
		double a = 0;
		for (int i = 0; i < counts[p]; i++) {
			int j = (i + 1) % counts[p];
			a += xy[2 * i] * xy[2 * j + 1] - xy[2 * j] * xy[2 * i + 1];
		}
		if (a > 0)
			for (int i = 0; i < counts[p] / 2; i++)
				for (int k = 0; k < 2; k++) {
					double t = xy[2 * i + k];
					xy[2 * i + k] = xy[2 * (counts[p] - 1 - i) + k];
					xy[2 * (counts[p] - 1 - i) + k] = t;
				}
		layer *dst = p == 0 ? l : rc_layer(r);
		ol_poly(&dst->ol, xy, counts[p]);
	}
	r->adv = lround(horizontal ? len + 2 * sb : 2 * hw + 2 * sb);
	r->src = 's';
}

static void triangle(face_ctx *X, recipe *r, uint32_t cp)
{
	double h = X->cap, w = 0.86 * h, sb = 0.08 * X->em, rad = 0.025 * X->em;
	double xy[6];
	if (cp == 0x25B6) {
		double t[6] = { sb, 0, sb, h, sb + w, h / 2 };
		memcpy(xy, t, sizeof t);
	} else {
		double t[6] = { sb + w, 0, sb + w, h, sb, h / 2 };
		memcpy(xy, t, sizeof t);
	}
	layer *l = rc_layer(r);
	ol_round_poly(&l->ol, xy, 3, rad, 0);
	r->adv = lround(w + 2 * sb);
	r->src = 's';
}

static void replacement_box(face_ctx *X, recipe *r)
{
	double digit = 0;
	{
		olx z;
		long a;
		load(X, gidx(X, '0'), &z, &a);
		digit = (double)a;
		ol_free(&z);
	}
	double sb = X->mono ? 0.06 * X->em : 0.07 * X->em;
	double bw = X->mono ? digit - 2 * sb : 0.64 * X->em;
	double y0 = -0.05 * X->em, y1 = X->cap + 0.06 * X->em, rad = 0.10 * X->em, th = 0.75 * X->stem;
	layer *l = rc_layer(r);
	double outer[8] = { sb, y0, sb, y1, sb + bw, y1, sb + bw, y0 };
	double inner[8] = { sb + th, y0 + th, sb + th, y1 - th, sb + bw - th, y1 - th, sb + bw - th, y0 + th };
	ol_round_poly(&l->ol, outer, 4, rad, 0);
	ol_round_poly(&l->ol, inner, 4, rad - th, 1);
	/* the face's question mark, smaller, in the middle */
	olx q;
	long qa;
	load(X, gidx(X, '?'), &q, &qa);
	box qb = ol_bbox(&q);
	double s = 0.58;
	ol_xform(&q, s, 0, 0, s, sb + bw / 2 - s * (qb.x0 + qb.x1) / 2, (y0 + y1) / 2 - s * (qb.y0 + qb.y1) / 2);
	ol_append(&l->ol, &q, 0, 0);
	ol_free(&q);
	r->adv = X->mono ? lround(digit) : lround(bw + 2 * sb);
	r->src = 's';
}

/* ---- the recipe of a code point ------------------------------------------------------------------------------------ */

static const struct { uint16_t cp; char base; uint8_t acc; } decomp[] = {
	{ 0x100, 'A', A_MACRON }, { 0x101, 'a', A_MACRON }, { 0x102, 'A', A_BREVE }, { 0x103, 'a', A_BREVE },
	{ 0x104, 'A', A_OGONEK }, { 0x105, 'a', A_OGONEK }, { 0x106, 'C', A_ACUTE }, { 0x107, 'c', A_ACUTE },
	{ 0x108, 'C', A_CIRC }, { 0x109, 'c', A_CIRC }, { 0x10A, 'C', A_DOT }, { 0x10B, 'c', A_DOT },
	{ 0x10C, 'C', A_CARON }, { 0x10D, 'c', A_CARON }, { 0x10E, 'D', A_CARON }, { 0x10F, 'd', A_SALT },
	{ 0x112, 'E', A_MACRON }, { 0x113, 'e', A_MACRON }, { 0x114, 'E', A_BREVE }, { 0x115, 'e', A_BREVE },
	{ 0x116, 'E', A_DOT }, { 0x117, 'e', A_DOT }, { 0x118, 'E', A_OGONEK }, { 0x119, 'e', A_OGONEK },
	{ 0x11A, 'E', A_CARON }, { 0x11B, 'e', A_CARON }, { 0x11C, 'G', A_CIRC }, { 0x11D, 'g', A_CIRC },
	{ 0x11E, 'G', A_BREVE }, { 0x11F, 'g', A_BREVE }, { 0x120, 'G', A_DOT }, { 0x121, 'g', A_DOT },
	{ 0x122, 'G', A_COMMA }, { 0x123, 'g', A_TCOMMA }, { 0x124, 'H', A_CIRC }, { 0x125, 'h', A_CIRC },
	{ 0x128, 'I', A_TILDE }, { 0x129, 'i', A_TILDE }, { 0x12A, 'I', A_MACRON }, { 0x12B, 'i', A_MACRON },
	{ 0x12C, 'I', A_BREVE }, { 0x12D, 'i', A_BREVE }, { 0x12E, 'I', A_OGONEK }, { 0x12F, 'i', A_OGONEK },
	{ 0x130, 'I', A_DOT }, { 0x134, 'J', A_CIRC }, { 0x135, 'j', A_CIRC }, { 0x136, 'K', A_COMMA },
	{ 0x137, 'k', A_COMMA }, { 0x139, 'L', A_ACUTE }, { 0x13A, 'l', A_ACUTE }, { 0x13B, 'L', A_COMMA },
	{ 0x13C, 'l', A_COMMA }, { 0x13D, 'L', A_SALT }, { 0x13E, 'l', A_SALT }, { 0x143, 'N', A_ACUTE },
	{ 0x144, 'n', A_ACUTE }, { 0x145, 'N', A_COMMA }, { 0x146, 'n', A_COMMA }, { 0x147, 'N', A_CARON },
	{ 0x148, 'n', A_CARON }, { 0x14C, 'O', A_MACRON }, { 0x14D, 'o', A_MACRON }, { 0x14E, 'O', A_BREVE },
	{ 0x14F, 'o', A_BREVE }, { 0x150, 'O', A_DACUTE }, { 0x151, 'o', A_DACUTE }, { 0x154, 'R', A_ACUTE },
	{ 0x155, 'r', A_ACUTE }, { 0x156, 'R', A_COMMA }, { 0x157, 'r', A_COMMA }, { 0x158, 'R', A_CARON },
	{ 0x159, 'r', A_CARON }, { 0x15A, 'S', A_ACUTE }, { 0x15B, 's', A_ACUTE }, { 0x15C, 'S', A_CIRC },
	{ 0x15D, 's', A_CIRC }, { 0x15E, 'S', A_CEDILLA }, { 0x15F, 's', A_CEDILLA }, { 0x160, 'S', A_CARON },
	{ 0x161, 's', A_CARON }, { 0x162, 'T', A_CEDILLA }, { 0x163, 't', A_CEDILLA }, { 0x164, 'T', A_CARON },
	{ 0x165, 't', A_SALT }, { 0x168, 'U', A_TILDE }, { 0x169, 'u', A_TILDE }, { 0x16A, 'U', A_MACRON },
	{ 0x16B, 'u', A_MACRON }, { 0x16C, 'U', A_BREVE }, { 0x16D, 'u', A_BREVE }, { 0x16E, 'U', A_RING },
	{ 0x16F, 'u', A_RING }, { 0x170, 'U', A_DACUTE }, { 0x171, 'u', A_DACUTE }, { 0x172, 'U', A_OGONEK },
	{ 0x173, 'u', A_OGONEK }, { 0x174, 'W', A_CIRC }, { 0x175, 'w', A_CIRC }, { 0x176, 'Y', A_CIRC },
	{ 0x177, 'y', A_CIRC }, { 0x178, 'Y', A_DIER }, { 0x179, 'Z', A_ACUTE }, { 0x17A, 'z', A_ACUTE },
	{ 0x17B, 'Z', A_DOT }, { 0x17C, 'z', A_DOT }, { 0x17D, 'Z', A_CARON }, { 0x17E, 'z', A_CARON },
};

static void make_recipe(face_ctx *X, uint32_t cp, recipe *r)
{
	memset(r, 0, sizeof *r);
	FT_UInt gi = gidx(X, cp);
	if (gi) {
		layer *l = rc_layer(r);
		load(X, gi, &l->ol, &r->adv);
		r->kl = r->kr = gi;
		r->src = 'n';
		return;
	}
	for (size_t i = 0; i < sizeof decomp / sizeof decomp[0]; i++) {
		if (decomp[i].cp != cp)
			continue;
		uint32_t bc = (uint32_t)decomp[i].base;
		int acc = decomp[i].acc;
		FT_UInt bgi;
		olx bo;
		long badv;
		if ((bc == 'i' && acc != A_OGONEK) || bc == 'j') {
			/* the dotless forms carry the accents of i and j */
			if (bc == 'i') {
				bgi = gidx(X, 0x131);
				if (!bgi)
					die("%s: no dotless i", X->path);
				load(X, bgi, &bo, &badv);
			} else {
				bgi = 0;
				dotless_j(X, &bo, &badv);
			}
		} else {
			bgi = gidx(X, bc);
			load(X, bgi, &bo, &badv);
		}
		compose(X, r, bc, bgi, &bo, badv, acc);
		/* a composed letter kerns like its base letter - but not on the right of the apostrophe-like caron */
		r->kl = gidx(X, bc);
		r->kr = acc == A_SALT ? 0 : r->kl;
		ol_free(&bo);
		return;
	}
	switch (cp) {
	case 0x110: {                                     /* Đ looks like Ð */
		FT_UInt e = gidx(X, 0xD0);
		if (!e)
			break;
		layer *l = rc_layer(r);
		load(X, e, &l->ol, &r->adv);
		r->kl = r->kr = e;
		r->src = 'c';
		return;
	}
	case 0x111: case 0x126: case 0x127: case 0x166: case 0x167:
		barred(X, r, cp);
		return;
	case 0x132:
		pair(X, r, 'I', 'J', 0.97);
		return;
	case 0x133:
		pair(X, r, 'i', 'j', 0.97);
		return;
	case 0x149:
		pair(X, r, 0x2019, 'n', 0.92);
		return;
	case 0x138:
		kra(X, r);
		return;
	case 0x13F: case 0x140:
		ldot(X, r, cp);
		return;
	case 0x14A: case 0x14B:
		eng(X, r, cp);
		return;
	case 0x17F:
		long_s(X, r);
		return;
	case 0x2190: case 0x2191: case 0x2192: case 0x2193:
		arrow(X, r, cp);
		return;
	case 0x25B6: case 0x25C0:
		triangle(X, r, cp);
		return;
	case 0xFFFD:
		replacement_box(X, r);
		return;
	}
	die("%s: no way to make U+%04X", X->path, cp);
}

/* ---- rendering ----------------------------------------------------------------------------------------------------- */

typedef struct {
	uint32_t cp;
	int w, h, left, top;      /* the cell: texels, base px (top: above the baseline) */
	long adv64;
	uint8_t *sdf;
	FT_UInt kl, kr;
	int x, y, dup;
	char src, how;            /* how: 'F' FreeType's sdf renderer, 'E' the exact transform, '-' empty */
	double dev;               /* FreeType's largest deviation from the exact field (base px), -1 if not compared */
} glyph;

/* the layers rasterized into a mask of the cell at K x, then the exact transform: distances in base px */
static void exact_field(face_ctx *X, const recipe *r, int left, int top, int w, int h, float *dist)
{
	int mw = w * K, mh = h * K, bottom = top - h;
	uint8_t *mask = xcalloc((size_t)mw * mh, 1), *tmp = xmalloc((size_t)mw * mh);
	double s = (double)X->base / (X->upem * FU);      /* font units x FU -> base px */
	for (int li = 0; li < r->nl; li++) {
		const layer *l = &r->l[li];
		if (!l->ol.np)
			continue;
		olx t;
		ol_copy(&t, &l->ol);
		ol_xform(&t, s * K * 64, 0, 0, s * K * 64, -(double)left * K * 64, -(double)bottom * K * 64);
		FT_Outline v = ol_view(&t);
		FT_Bitmap bm;
		memset(&bm, 0, sizeof bm);
		memset(tmp, 0, (size_t)mw * mh);
		bm.rows = (unsigned)mh;
		bm.width = (unsigned)mw;
		bm.pitch = mw;
		bm.buffer = tmp;
		bm.num_grays = 256;
		bm.pixel_mode = FT_PIXEL_MODE_GRAY;
		if (FT_Outline_Get_Bitmap(X->lib, &v, &bm))
			die("raster");
		ol_free(&t);
		for (int yy = 0; yy < mh; yy++) {
			double yc = ((double)(mh - yy) - 0.5) / (K * s) + (double)bottom / s;   /* font units x FU */
			for (int xx = 0; xx < mw; xx++) {
				if (tmp[(size_t)yy * mw + xx] < 128)
					continue;
				double xc = ((double)xx + 0.5) / (K * s) + (double)left / s;
				if (l->keep && (xc < l->kbox.x0 || xc > l->kbox.x1 || yc < l->kbox.y0 || yc > l->kbox.y1))
					continue;
				int cut = 0;
				for (int c = 0; c < l->ncut; c++)
					if (xc >= l->cut[c].x0 && xc <= l->cut[c].x1 && yc >= l->cut[c].y0 && yc <= l->cut[c].y1)
						cut = 1;
				if (!cut)
					mask[(size_t)yy * mw + xx] = 1;
			}
		}
	}
	mask_sdf(mask, mw, mh, K / 2, K / 2, K, w, h, dist);
	for (int i = 0; i < w * h; i++)
		dist[i] /= K;
	free(mask);
	free(tmp);
}

static void render(face_ctx *X, const recipe *r, glyph *g)
{
	g->adv64 = lround((double)r->adv * X->base * 64 / (X->upem * FU));
	g->kl = r->kl;
	g->kr = r->kr;
	g->src = r->src;
	g->dev = -1;
	int np = 0, clipped = 0;
	for (int i = 0; i < r->nl; i++)
		np += r->l[i].ol.np, clipped |= r->l[i].keep || r->l[i].ncut;
	if (!np) {
		g->how = '-';
		return;
	}
	double s = (double)X->base / (X->upem * FU);
	if (r->nl == 1 && !clipped) {
		/* FreeType's sdf renderer on the outline at the base size */
		FT_Glyph fg;
		if (FT_Load_Glyph(X->face, 0, FT_LOAD_NO_SCALE) || FT_Get_Glyph(X->face->glyph, &fg) ||
		    fg->format != FT_GLYPH_FORMAT_OUTLINE)
			die("FT_Get_Glyph");
		FT_OutlineGlyph og = (FT_OutlineGlyph)fg;
		FT_Outline_Done(X->lib, &og->outline);
		const olx *o = &r->l[0].ol;
		if (FT_Outline_New(X->lib, (FT_UInt)o->np, (FT_Int)o->nc, &og->outline))
			die("FT_Outline_New");
		for (int i = 0; i < o->np; i++) {
			og->outline.points[i].x = lround((double)o->p[i].x * s * 64);
			og->outline.points[i].y = lround((double)o->p[i].y * s * 64);
			og->outline.tags[i] = o->t[i];
		}
		for (int i = 0; i < o->nc; i++)
			og->outline.contours[i] = o->c[i];
		og->outline.flags = FT_OUTLINE_NONE;
		if (FT_Glyph_To_Bitmap(&fg, FT_RENDER_MODE_SDF, NULL, 1))
			die("U+%04X: FreeType's sdf renderer failed", g->cp);
		FT_BitmapGlyph bg = (FT_BitmapGlyph)fg;
		if (bg->bitmap.pitch != (int)bg->bitmap.width || bg->bitmap.pixel_mode != FT_PIXEL_MODE_GRAY)
			die("U+%04X: unexpected sdf bitmap layout", g->cp);
		g->w = (int)bg->bitmap.width;
		g->h = (int)bg->bitmap.rows;
		g->left = bg->left;
		g->top = bg->top;
		float *ex = xmalloc(sizeof(float) * g->w * g->h);
		exact_field(X, r, g->left, g->top, g->w, g->h, ex);
		double dev = 0;
		int sign_errors = 0;
		for (int y = 0; y < g->h; y++)
			for (int x = 0; x < g->w; x++) {
				double v = bg->bitmap.buffer[y * bg->bitmap.pitch + x];
				double dft = (v - 128.0) * X->spread / 128.0, dex = ex[y * g->w + x];
				if (fabs(dex) > X->spread - 0.5)
					continue;
				dev = fmax(dev, fabs(dft - dex));
				if ((dft > 0.3 && dex < -0.3) || (dft < -0.3 && dex > 0.3))
					sign_errors++;
			}
		g->dev = dev;
		g->sdf = xmalloc((size_t)g->w * g->h);
		if (dev <= MAX_DEV && !sign_errors) {
			g->how = 'F';
			/* FreeType stores 128 * (d / spread + 1); the player's format 128 + d * 127 / spread */
			for (int y = 0; y < g->h; y++)
				for (int x = 0; x < g->w; x++) {
					double v = bg->bitmap.buffer[y * bg->bitmap.pitch + x];
					g->sdf[y * g->w + x] = sdf_byte((v - 128.0) * X->spread / 128.0, X->spread);
				}
		} else {
			g->how = 'E';
			for (int i = 0; i < g->w * g->h; i++)
				g->sdf[i] = sdf_byte(ex[i], X->spread);
		}
		free(ex);
		FT_Done_Glyph(fg);
		return;
	}
	/* clipped or several layers: the exact transform on a cell around the ink */
	box u = { 1e30, 1e30, -1e30, -1e30 };
	for (int i = 0; i < r->nl; i++) {
		const layer *l = &r->l[i];
		if (!l->ol.np)
			continue;
		box b = ol_bbox(&l->ol);
		if (l->keep) {
			b.x0 = fmax(b.x0, l->kbox.x0), b.y0 = fmax(b.y0, l->kbox.y0);
			b.x1 = fmin(b.x1, l->kbox.x1), b.y1 = fmin(b.y1, l->kbox.y1);
		}
		u.x0 = fmin(u.x0, b.x0), u.y0 = fmin(u.y0, b.y0), u.x1 = fmax(u.x1, b.x1), u.y1 = fmax(u.y1, b.y1);
	}
	g->left = (int)floor(u.x0 * s) - X->spread;
	int right = (int)ceil(u.x1 * s) + X->spread;
	int bottom = (int)floor(u.y0 * s) - X->spread;
	g->top = (int)ceil(u.y1 * s) + X->spread;
	g->w = right - g->left;
	g->h = g->top - bottom;
	float *ex = xmalloc(sizeof(float) * g->w * g->h);
	exact_field(X, r, g->left, g->top, g->w, g->h, ex);
	g->sdf = xmalloc((size_t)g->w * g->h);
	for (int i = 0; i < g->w * g->h; i++)
		g->sdf[i] = sdf_byte(ex[i], X->spread);
	free(ex);
	g->how = 'E';
}

/* ---- the atlas: skyline packing -------------------------------------------------------------------------------------- */

typedef struct { int x, y, w; } seg;

/* packs the cells (with a gap of one texel) into width W; returns the height used, or -1 if a cell does not fit */
static int pack(glyph *gs, const int *order, int n, int W, int place)
{
	seg sk[MAXG * 2 + 4];
	int ns = 1, H = 0;
	sk[0] = (seg){ 0, 0, W };
	for (int oi = 0; oi < n; oi++) {
		glyph *g = &gs[order[oi]];
		int w = g->w + 1, h = g->h + 1;
		int best = -1, by = INT_MAX, bx = 0;
		for (int i = 0; i < ns; i++) {
			if (sk[i].x + w > W)
				break;
			int y = 0, left = w, j = i;
			while (left > 0 && j < ns) {
				if (sk[j].y > y)
					y = sk[j].y;
				left -= sk[j].w;
				j++;
			}
			if (left > 0)
				continue;
			if (y + h < by || (y + h == by && sk[i].x < bx))
				best = i, by = y + h, bx = sk[i].x;
		}
		if (best < 0)
			return -1;
		int x = sk[best].x, y = by - h;
		if (place)
			g->x = x, g->y = y;
		if (by > H)
			H = by;
		/* the new segment replaces what it covers */
		seg nsk[MAXG * 2 + 4];
		int m = 0;
		for (int i = 0; i < ns; i++) {
			int s0 = sk[i].x, s1 = sk[i].x + sk[i].w;
			if (s1 <= x || s0 >= x + w) {
				nsk[m++] = sk[i];
				continue;
			}
			if (s0 < x)
				nsk[m++] = (seg){ s0, sk[i].y, x - s0 };
			if (s0 <= x && s1 > x)
				nsk[m++] = (seg){ x, by, w };
			if (s1 > x + w)
				nsk[m++] = (seg){ x + w, sk[i].y, s1 - (x + w) };
		}
		if (x == 0 && (m == 0 || nsk[0].x != 0))
			die("skyline");
		/* merge neighbours of the same height */
		ns = 0;
		for (int i = 0; i < m; i++) {
			if (ns && sk[ns - 1].y == nsk[i].y && sk[ns - 1].x + sk[ns - 1].w == nsk[i].x)
				sk[ns - 1].w += nsk[i].w;
			else
				sk[ns++] = nsk[i];
		}
	}
	return H;
}

static glyph *g_sort;
static int cmp_cells(const void *a, const void *b)
{
	const glyph *p = &g_sort[*(const int *)a], *q = &g_sort[*(const int *)b];
	if (p->h != q->h)
		return q->h - p->h;
	if (p->w != q->w)
		return q->w - p->w;
	return p->cp < q->cp ? -1 : 1;
}

/* ---- output -------------------------------------------------------------------------------------------------------- */

static const char *sfnt_string(FT_Face f, int id, char *buf, size_t n)
{
	FT_UInt cnt = FT_Get_Sfnt_Name_Count(f);
	buf[0] = 0;
	for (FT_UInt i = 0; i < cnt; i++) {
		FT_SfntName sn;
		if (FT_Get_Sfnt_Name(f, i, &sn) || sn.name_id != id || sn.platform_id != TT_PLATFORM_MICROSOFT ||
		    sn.language_id != 0x409)
			continue;
		size_t k = 0;
		for (FT_UInt j = 0; j + 1 < sn.string_len && k + 1 < n; j += 2) {
			unsigned c = (unsigned)sn.string[j] << 8 | sn.string[j + 1];
			if (c == 0x2018 || c == 0x2019)
				c = '\'';
			else if (c == 0xA9) {
				if (k + 4 < n)
					memcpy(buf + k, "(c)", 3), k += 3;
				continue;
			}
			if (c < 0x20 || c > 0x7E || c == '*')
				c = ' ';
			buf[k++] = (char)c;
		}
		buf[k] = 0;
		return buf;
	}
	return buf;
}

/* wraps text into comment lines of at most `width` characters */
static void comment_wrap(FILE *f, const char *text, int width)
{
	const char *p = text;
	while (*p) {
		int n = (int)strlen(p);
		if (n > width) {
			n = width;
			while (n > 0 && p[n] != ' ')
				n--;
			if (!n)
				n = width;
		}
		fprintf(f, "   %.*s\n", n, p);
		p += n;
		while (*p == ' ')
			p++;
	}
}

static void write_table(const char *path)
{
	FILE *f = xfopen(path, "w");
	fputs("/* mp_fonts.c - generated by player/assets/tools/mkfont - do not edit; remake with\n"
	      "   player/assets/tools/build_assets.sh. The faces compiled in (mp_font.h); their data and licences:\n"
	      "   mp_font_regular.c, mp_font_light.c, mp_font_bold.c, mp_font_mono.c. */\n"
	      "#include \"mp_font.h\"\n\n"
	      "extern const mp_font_data mp_font_regular, mp_font_light, mp_font_bold, mp_font_mono;\n\n"
	      "const mp_font_data *const mp_fonts[MP_FONT_COUNT] = {\n"
	      "\t[MP_FONT_REGULAR] = &mp_font_regular,\n"
	      "\t[MP_FONT_LIGHT] = &mp_font_light,\n"
	      "\t[MP_FONT_BOLD] = &mp_font_bold,\n"
	      "\t[MP_FONT_MONO] = &mp_font_mono,\n"
	      "};\n", f);
	xfclose(f, path);
}

static int charset(uint32_t *cp)
{
	int n = 0;
	for (uint32_t c = 0x20; c <= 0x7E; c++)
		cp[n++] = c;
	for (uint32_t c = 0xA0; c <= 0x17F; c++)
		cp[n++] = c;
	static const uint32_t extra[] = { 0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2026, 0x20AC,
	                                  0x2190, 0x2191, 0x2192, 0x2193, 0x25B6, 0x25C0, 0xFFFD };
	for (size_t i = 0; i < sizeof extra / sizeof extra[0]; i++)
		cp[n++] = extra[i];
	return n;
}

int main(int argc, char **argv)
{
	if (argc == 3 && !strcmp(argv[1], "--table")) {
		write_table(argv[2]);
		return 0;
	}
	if (argc != 9)
		die("usage: mkfont <font.ttf> <symbol> <name> <base_px> <spread_px> <embolden_x> <embolden_y> <out.c>\n"
		    "       mkfont --table <out.c>");
	face_ctx *X = xcalloc(1, sizeof *X);
	X->path = argv[1];
	const char *sym = argv[2], *name = argv[3], *out = argv[8];
	X->base = atoi(argv[4]);
	X->spread = atoi(argv[5]);
	if (X->base < 16 || X->base > 128 || X->spread < 2 || X->spread > 32)
		die("bad base size / spread");
	if (FT_Init_FreeType(&X->lib))
		die("FT_Init_FreeType");
	FT_Int spread = X->spread;
	FT_Bool overlaps = 0;          /* FreeType's default; its "overlaps" mode breaks nested contours (©, ®) */
	if (FT_Property_Set(X->lib, "sdf", "spread", &spread) || FT_Property_Set(X->lib, "sdf", "overlaps", &overlaps))
		die("this FreeType has no sdf renderer");
	if (FT_New_Face(X->lib, X->path, 0, &X->face))
		die("cannot open %s", X->path);
	X->upem = X->face->units_per_EM;
	X->em = (double)X->upem * FU;
	X->emb_x = atof(argv[6]) / 1000.0 * X->em;
	X->emb_y = atof(argv[7]) / 1000.0 * X->em;
	X->mono = FT_IS_FIXED_WIDTH(X->face) != 0;
	find_accents(X);
	learn_anchors(X);

	/* measures */
	{
		olx o;
		long a;
		load(X, gidx(X, 'H'), &o, &a);
		X->cap = ol_bbox(&o).y1;
		ol_free(&o);
		load(X, gidx(X, 'x'), &o, &a);
		X->xh = ol_bbox(&o).y1;
		ol_free(&o);
		load(X, gidx(X, 'l'), &o, &a);
		X->asc = ol_bbox(&o).y1;
		double s0 = 0, s1 = 0;
		if (!run_at(X, &o, 0.5 * X->xh, 0, &s0, &s1))
			die("no stem in l");
		X->stem = s1 - s0;
		ol_free(&o);
		load(X, gidx(X, '-'), &o, &a);
		box hb = ol_bbox(&o);
		double y0 = 0, y1 = 0;
		if (!col_at(X, &o, (hb.x0 + hb.x1) / 2, (hb.y0 + hb.y1) / 2, &y0, &y1))
			die("no hyphen");
		X->bar_w = y1 - y0;
		X->bar_y = (y0 + y1) / 2;
		ol_free(&o);
	}

	uint32_t cps[MAXG];
	int n = charset(cps);
	glyph *gs = xcalloc((size_t)n, sizeof(glyph));
	int nf = 0, ne = 0, nn = 0, nc = 0, nsy = 0;
	double maxdev = 0;
	for (int i = 0; i < n; i++) {
		recipe r;
		make_recipe(X, cps[i], &r);
		gs[i].cp = cps[i];
		render(X, &r, &gs[i]);
		rc_free(&r);
		gs[i].dup = -1;
		nf += gs[i].how == 'F';
		ne += gs[i].how == 'E';
		nn += gs[i].src == 'n';
		nc += gs[i].src == 'c';
		nsy += gs[i].src == 's';
		if (gs[i].dev > maxdev && gs[i].how == 'F')
			maxdev = gs[i].dev;
		if (getenv("MKFONT_VERBOSE"))
			fprintf(stderr, "U+%04X %c %c dev %.3f cell %dx%d at (%d,%d) adv %.2f\n", gs[i].cp, gs[i].src, gs[i].how,
			        gs[i].dev, gs[i].w, gs[i].h, gs[i].left, gs[i].top, gs[i].adv64 / 64.0);
	}
	/* identical cells are stored once */
	for (int i = 0; i < n; i++) {
		if (!gs[i].sdf)
			continue;
		for (int j = 0; j < i; j++)
			if (gs[j].sdf && gs[j].dup < 0 && gs[j].w == gs[i].w && gs[j].h == gs[i].h &&
			    !memcmp(gs[j].sdf, gs[i].sdf, (size_t)gs[i].w * gs[i].h)) {
				gs[i].dup = j;
				break;
			}
	}
	int *order = xmalloc(sizeof(int) * n), no = 0;
	for (int i = 0; i < n; i++)
		if (gs[i].sdf && gs[i].dup < 0)
			order[no++] = i;
	g_sort = gs;
	qsort(order, (size_t)no, sizeof(int), cmp_cells);
	int bestW = 0, bestH = 0;
	for (int W = 256; W <= 1024; W += 64) {
		int H = pack(gs, order, no, W, 0);
		if (H < 0)
			continue;
		H = (H + 3) & ~3;
		if (H > 1024)
			continue;
		if (!bestW || (long)W * H < (long)bestW * bestH)
			bestW = W, bestH = H;
	}
	if (!bestW)
		die("the glyphs do not fit a 1024 x 1024 atlas");
	pack(gs, order, no, bestW, 1);
	uint8_t *atlas = xcalloc((size_t)bestW * bestH, 1);
	for (int i = 0; i < n; i++) {
		glyph *g = &gs[i];
		if (!g->sdf)
			continue;
		if (g->dup >= 0) {
			g->x = gs[g->dup].x;
			g->y = gs[g->dup].y;
			continue;
		}
		for (int y = 0; y < g->h; y++)
			memcpy(atlas + (size_t)(g->y + y) * bestW + g->x, g->sdf + (size_t)y * g->w, (size_t)g->w);
	}

	/* kerning */
	typedef struct { uint32_t l, r; int adj; } kp;
	kp *kern = xmalloc(sizeof(kp) * (size_t)n * n);
	int nk = 0;
	long kmin = lround(MIN_KERN_EM * X->upem);
	if (FT_HAS_KERNING(X->face)) {
		for (int i = 0; i < n; i++) {
			if (!gs[i].kl && !gs[i].kr)
				continue;
			for (int j = 0; j < n; j++) {
				if (!gs[i].kr || !gs[j].kl)
					continue;
				FT_Vector kv;
				if (FT_Get_Kerning(X->face, gs[i].kr, gs[j].kl, FT_KERNING_UNSCALED, &kv) || labs(kv.x) < kmin)
					continue;
				kern[nk].l = gs[i].cp;
				kern[nk].r = gs[j].cp;
				kern[nk].adj = (int)lround((double)kv.x * X->base * 64 / X->upem);
				nk++;
			}
		}
	}

	/* the C source */
	char copyright[1024], version[256], tmp[2048];
	sfnt_string(X->face, TT_NAME_ID_COPYRIGHT, copyright, sizeof copyright);
	sfnt_string(X->face, TT_NAME_ID_VERSION_STRING, version, sizeof version);
	const char *fname = strrchr(X->path, '/') ? strrchr(X->path, '/') + 1 : X->path;
	int asc = (int)lround((double)X->face->ascender * X->base / X->upem);
	int desc = (int)lround(-(double)X->face->descender * X->base / X->upem);
	int lh = (int)lround((double)X->face->height * X->base / X->upem);
	int gap = lh - asc - desc > 0 ? lh - asc - desc : 0;
	FILE *f = xfopen(out, "w");
	const char *base = strrchr(out, '/') ? strrchr(out, '/') + 1 : out;
	fprintf(f, "/* %s - generated by player/assets/tools/mkfont - do not edit; remake with\n"
	           "   player/assets/tools/build_assets.sh.\n\n", base);
	snprintf(tmp, sizeof tmp,
	         "%s (%s, %s): the signed-distance-field atlas of the player's character set (mp_font.h) at %d px an em, "
	         "spread %d px%s. %d glyphs: %d of the font, %d composed from its letters and accents, %d drawn from its "
	         "measured stems; %d fields from FreeType's sdf renderer (within %.2f px of the exact distance), %d from "
	         "the exact distance transform of the outline at %dx. %d kerning pairs from the font's 'kern' table.",
	         name, fname, version, X->base, X->spread,
	         X->emb_x > 0 ? " - emboldened with FT_Outline_EmboldenXY" : "", n, nn, nc, nsy, nf, maxdev, ne, K, nk);
	comment_wrap(f, tmp, 114);
	fputs("\n", f);
	snprintf(tmp, sizeof tmp,
	         "Font Software: %s This file is a converted form of the font - a Modified Version in the terms of the SIL "
	         "Open Font License 1.1 - and is licensed under that license (player/assets/fonts/OFL.txt), not under the "
	         "project's license.", copyright);
	comment_wrap(f, tmp, 114);
	fputs("*/\n#include \"mp_font.h\"\n\n", f);
	fprintf(f, "extern const mp_font_data mp_font_%s;\n\n", sym);
	fprintf(f, "static const uint8_t atlas[%d * %d] = {\n", bestW, bestH);
	c_bytes(f, atlas, (size_t)bestW * bestH, 40);
	fputs("};\n\n", f);
	fprintf(f, "static const mp_glyph glyphs[%d] = {\n\t/* cp, x, y, w, h, left, top, advance (1/64 px) */\n", n);
	for (int i = 0; i < n; i++) {
		glyph *g = &gs[i];
		fprintf(f, "\t{ 0x%04X, %d, %d, %d, %d, %d, %d, %ld },\n", g->cp, g->sdf ? g->x : 0, g->sdf ? g->y : 0,
		        g->sdf ? g->w : 0, g->sdf ? g->h : 0, g->sdf ? g->left : 0, g->sdf ? g->top : 0, g->adv64);
	}
	fputs("};\n\n", f);
	if (nk) {
		fprintf(f, "static const mp_kern kern[%d] = {\n", nk);
		for (int i = 0; i < nk; i++)
			fprintf(f, "%s{ 0x%04X, 0x%04X, %d },%s", i % 4 ? " " : "\t", kern[i].l, kern[i].r, kern[i].adj,
			        i % 4 == 3 || i == nk - 1 ? "\n" : "");
		fputs("};\n\n", f);
	}
	fprintf(f, "const mp_font_data mp_font_%s = {\n"
	           "\t.name = \"%s\",\n"
	           "\t.base_size = %d,\n"
	           "\t.spread = %d,\n"
	           "\t.ascent = %d,\n"
	           "\t.descent = %d,\n"
	           "\t.line_gap = %d,\n"
	           "\t.atlas_w = %d,\n"
	           "\t.atlas_h = %d,\n"
	           "\t.atlas = atlas,\n"
	           "\t.nglyphs = %d,\n"
	           "\t.glyphs = glyphs,\n"
	           "\t.nkern = %d,\n"
	           "\t.kern = %s,\n"
	           "};\n",
	        sym, name, X->base, X->spread, asc, desc, gap, bestW, bestH, n, nk, nk ? "kern" : "0");
	xfclose(f, out);
	printf("%s: %s %d px spread %d: %d glyphs (%d font, %d composed, %d drawn; %d sdf, %d exact, max dev %.3f px), "
	       "%d cells, atlas %d x %d, %d kerning pairs; ascent %d descent %d gap %d\n",
	       base, name, X->base, X->spread, n, nn, nc, nsy, nf, ne, maxdev, no, bestW, bestH, nk, asc, desc, gap);
	return 0;
}
