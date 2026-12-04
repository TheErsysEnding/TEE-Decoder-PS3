/* mkicons.c - TEE Media Player PS3 asset tool (Mac): draws the player's icons (mp_assets.h MP_ICON_*) from geometric
   shapes and writes them as one signed-distance-field atlas (mp_icon_data) in C.

     mkicons <out.c> <out_more.h>

   V0.0.2 adds icons beyond mp_assets.h's MP_ICON_COUNT (the gallery, music, picture, shuffle, repeat, repeat one,
   previous, next - proposed to the driver for mp_assets.h): they live in the same atlas, their cells in a second
   table mp_icons_more[] that out_more.h declares with their ids (MP_ICON_GALLERY = MP_ICON_COUNT, ...,
   MP_ICON_ALL_COUNT); the UI draws an id >= MP_ICON_COUNT from that table. Once mp_assets.h names them, NBASE below
   becomes the whole table and out_more.h is no longer written.

   Each icon is drawn on a 24-unit grid that spans its 96-texel cell (4 texels a unit); the art stays inside units
   2 .. 22, so the 8-texel spread around it fits the cell. One stroke width (STROKE), round caps and joins, rounded
   corners: outlines for the bodies, filled shapes for the details. The shapes are exact signed-distance primitives
   combined with min / max (which keeps their zero sets exact); each icon is rasterized from them at K x the cell's
   resolution and its field is the exact Euclidean distance transform of that mask (common.c mask_sdf). All original
   work of this project. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "common.h"
/* mp_assets.h's first comment holds a slash followed by an asterisk, which -Wcomment (part of -Wall) reports; until
   the header words it otherwise, its include is wrapped (clang and GCC both honour this pragma) */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcomment"
#include "mp_assets.h"
#pragma GCC diagnostic pop

#define CELL 96               /* texels a side */
#define SPREAD 8              /* texels */
#define UNIT (CELL / 24.0)    /* texels a grid unit */
#define K 15                  /* mask pixels a texel (odd: texel centres are mask pixel centres) */
#define COLS 6
#define ROWS 5

static const double STROKE = 1.75;   /* grid units */

/* ---- signed-distance primitives (grid units, y down; < 0 inside) ----------------------------------------------------- */

static double sd_circle(double x, double y, double cx, double cy, double r)
{
	return hypot(x - cx, y - cy) - r;
}

static double sd_rbox(double x, double y, double x0, double y0, double x1, double y1, double r)
{
	double hx = (x1 - x0) / 2 - r, hy = (y1 - y0) / 2 - r;
	double qx = fabs(x - (x0 + x1) / 2) - hx, qy = fabs(y - (y0 + y1) / 2) - hy;
	return hypot(fmax(qx, 0), fmax(qy, 0)) + fmin(fmax(qx, qy), 0) - r;
}

static double d_seg(double x, double y, double ax, double ay, double bx, double by)
{
	double px = x - ax, py = y - ay, ux = bx - ax, uy = by - ay;
	double h = (px * ux + py * uy) / (ux * ux + uy * uy);
	h = fmax(0, fmin(1, h));
	return hypot(px - ux * h, py - uy * h);
}

/* a round-capped stroke along a segment */
static double sd_line(double x, double y, double ax, double ay, double bx, double by, double w)
{
	return d_seg(x, y, ax, ay, bx, by) - w / 2;
}

/* a polygon (exact distance; sign by the even-odd rule), vertices xy[0..2n) */
static double sd_poly(double x, double y, const double *v, int n)
{
	double d = 1e30;
	int inside = 0;
	for (int i = 0, j = n - 1; i < n; j = i, i++) {
		double ax = v[2 * j], ay = v[2 * j + 1], bx = v[2 * i], by = v[2 * i + 1];
		d = fmin(d, d_seg(x, y, ax, ay, bx, by));
		if ((by > y) != (ay > y) && x < (ax - bx) * (y - by) / (ay - by) + bx)
			inside = !inside;
	}
	return inside ? -d : d;
}

/* a convex polygon with its corners rounded to r (the polygon given is the final outline's corner points): the
   polygon shrunk by r, then grown by r */
static double sd_rpoly(double x, double y, const double *v, int n, double r)
{
	/* shrink: move each edge inwards by r and intersect neighbouring edges */
	double s[32];
	double area = 0;
	for (int i = 0; i < n; i++) {
		int j = (i + 1) % n;
		area += v[2 * i] * v[2 * j + 1] - v[2 * j] * v[2 * i + 1];
	}
	double sign = area > 0 ? 1 : -1;     /* y down: area > 0 is clockwise on screen */
	for (int i = 0; i < n; i++) {
		int p = (i + n - 1) % n, q = (i + 1) % n;
		double e1x = v[2 * i] - v[2 * p], e1y = v[2 * i + 1] - v[2 * p + 1];
		double e2x = v[2 * q] - v[2 * i], e2y = v[2 * q + 1] - v[2 * i + 1];
		double l1 = hypot(e1x, e1y), l2 = hypot(e2x, e2y);
		/* inward normals */
		double n1x = -e1y / l1 * sign, n1y = e1x / l1 * sign, n2x = -e2y / l2 * sign, n2y = e2x / l2 * sign;
		/* the corner moves along the bisector by r / sin(half the interior angle) */
		double bx = n1x + n2x, by = n1y + n2y, bl = hypot(bx, by);
		double cosh = (n1x * bx + n1y * by) / bl;
		s[2 * i] = v[2 * i] + bx / bl * r / cosh;
		s[2 * i + 1] = v[2 * i + 1] + by / bl * r / cosh;
	}
	return sd_poly(x, y, s, n) - r;
}

/* an arc of radius r around (cx, cy) from angle a0 to a1 (degrees, 0 = right, 90 = down), round caps */
static double sd_arc(double x, double y, double cx, double cy, double r, double a0, double a1, double w)
{
	double a = atan2(y - cy, x - cx) * 180 / M_PI;
	double mid = (a0 + a1) / 2, half = (a1 - a0) / 2;
	double da = fmod(a - mid + 540.0, 360.0) - 180.0;
	if (fabs(da) <= half)
		return fabs(hypot(x - cx, y - cy) - r) - w / 2;
	double e0x = cx + r * cos(a0 * M_PI / 180), e0y = cy + r * sin(a0 * M_PI / 180);
	double e1x = cx + r * cos(a1 * M_PI / 180), e1y = cy + r * sin(a1 * M_PI / 180);
	return fmin(hypot(x - e0x, y - e0y), hypot(x - e1x, y - e1y)) - w / 2;
}

/* the ring of width w just inside a shape's edge (an outline) */
static double ring(double sd, double w)
{
	return fmax(sd, -sd - w);
}

#define U(a, b) fmin(a, b)

/* ---- the icons ----------------------------------------------------------------------------------------------------- */

static double icon_usb(double x, double y)
{
	double body = ring(sd_rbox(x, y, 6.0, 9.25, 18.0, 21.5, 3.0), STROKE);
	double plug = ring(sd_rbox(x, y, 8.5, 2.5, 15.5, 9.75, 1.25), STROKE);
	double pins = U(sd_rbox(x, y, 10.15, 4.8, 11.55, 6.4, 0.35), sd_rbox(x, y, 12.45, 4.8, 13.85, 6.4, 0.35));
	double led = sd_circle(x, y, 12, 16.8, 1.45);
	return U(U(body, plug), U(pins, led));
}

static double icon_hdd(double x, double y)
{
	double body = ring(sd_rbox(x, y, 2.5, 5.5, 21.5, 18.5, 3.0), STROKE);
	double slot = sd_line(x, y, 6.5, 12, 12.0, 12, STROKE);
	double led = sd_circle(x, y, 17.2, 12, 1.5);
	return U(body, U(slot, led));
}

static double icon_folder(double x, double y)
{
	double body = ring(sd_rbox(x, y, 2.5, 7.25, 21.5, 19.5, 2.75), STROKE);
	double tabv[8] = { 2.5, 4.5, 8.6, 4.5, 11.4, 8.4, 2.5, 8.4 };
	double tab = sd_rpoly(x, y, tabv, 4, 1.1);
	return U(body, tab);
}

/* the page of the file icons: an outline whose top right corner is folded down (a filled dog-ear) */
static double page(double x, double y)
{
	double box = sd_rbox(x, y, 4.75, 2.5, 19.25, 21.5, 2.5);
	/* cut the top right corner along the line (13.5, 2.5) - (19.25, 8.25) */
	double nx = sqrt(0.5), ny = -sqrt(0.5);           /* the cut's outward normal (up right) */
	double cut = (x - 13.5) * nx + (y - 2.5) * ny;
	double shape = fmax(box, cut);
	double outline = ring(shape, STROKE);
	double foldv[6] = { 13.5, 2.5, 13.5, 8.25, 19.25, 8.25 };
	double fold = sd_rpoly(x, y, foldv, 3, 0.45);
	/* the fold sits under the cut, a stroke's width apart: just the fold, its edge joined to the outline */
	return U(outline, fold);
}

static double icon_file_video(double x, double y)
{
	double tri[6] = { 9.6, 10.6, 9.6, 18.4, 16.4, 14.5 };
	return U(page(x, y), sd_rpoly(x, y, tri, 3, 0.9));
}

static double icon_file_audio(double x, double y)
{
	double head = sd_circle(x, y, 10.4, 17.0, 2.15);
	double stem = sd_line(x, y, 12.45, 17.0, 12.45, 10.2, STROKE * 0.85);
	double flag = sd_line(x, y, 12.45, 10.2, 15.6, 11.6, STROKE * 0.85);
	return U(page(x, y), U(head, U(stem, flag)));
}

static double icon_file_other(double x, double y)
{
	double l1 = sd_line(x, y, 8.6, 12.0, 15.4, 12.0, STROKE);
	double l2 = sd_line(x, y, 8.6, 15.25, 15.4, 15.25, STROKE);
	double l3 = sd_line(x, y, 8.6, 18.5, 12.6, 18.5, STROKE);
	return U(page(x, y), U(l1, U(l2, l3)));
}

static double icon_settings(double x, double y)
{
	double body = ring(sd_circle(x, y, 12, 12, 6.9), STROKE);
	double teeth = 1e30;
	for (int k = 0; k < 8; k++) {
		double a = k * M_PI / 4, c = cos(a), s = sin(a);
		/* the point in the tooth's frame: along the ray and across it */
		double u = (x - 12) * c + (y - 12) * s, v = -(x - 12) * s + (y - 12) * c;
		teeth = fmin(teeth, sd_rbox(u, v, 5.8, -1.65, 9.9, 1.65, 0.85));
	}
	double hub = ring(sd_circle(x, y, 12, 12, 3.1), STROKE);
	return U(U(body, teeth), hub);
}

static double icon_info(double x, double y)
{
	double circle = ring(sd_circle(x, y, 12, 12, 9.5), STROKE);
	double dot = sd_circle(x, y, 12, 7.9, 1.3);
	double stem = sd_line(x, y, 12, 11.2, 12, 16.6, STROKE * 1.05);
	return U(circle, U(dot, stem));
}

static double icon_play(double x, double y)
{
	double tri[6] = { 7.4, 3.6, 7.4, 20.4, 21.0, 12.0 };
	return sd_rpoly(x, y, tri, 3, 2.1);
}

static double icon_pause(double x, double y)
{
	return U(sd_rbox(x, y, 6.25, 4.5, 10.5, 19.5, 1.6), sd_rbox(x, y, 13.5, 4.5, 17.75, 19.5, 1.6));
}

static double icon_back(double x, double y)
{
	double w = STROKE * 1.1;
	double shaft = sd_line(x, y, 4.6, 12, 19.4, 12, w);
	double a = sd_line(x, y, 4.6, 12, 10.6, 6.0, w), b = sd_line(x, y, 4.6, 12, 10.6, 18.0, w);
	return U(shaft, U(a, b));
}

static double icon_forward(double x, double y)
{
	double t1[6] = { 2.6, 5.6, 2.6, 18.4, 12.2, 12.0 };
	double t2[6] = { 11.8, 5.6, 11.8, 18.4, 21.4, 12.0 };
	return U(sd_rpoly(x, y, t1, 3, 1.3), sd_rpoly(x, y, t2, 3, 1.3));
}

static double icon_rewind(double x, double y)
{
	return icon_forward(24 - x, y);
}

static double speaker(double x, double y)
{
	double box = sd_rbox(x, y, 2.6, 8.6, 8.2, 15.4, 1.3);
	double cone[8] = { 6.4, 8.9, 12.4, 4.2, 12.4, 19.8, 6.4, 15.1 };
	return U(box, sd_rpoly(x, y, cone, 4, 1.1));
}

static double icon_sound_on(double x, double y)
{
	double w1 = sd_arc(x, y, 12.4, 12, 4.2, -42, 42, STROKE);
	double w2 = sd_arc(x, y, 12.4, 12, 8.2, -48, 48, STROKE);
	return U(speaker(x, y), U(w1, w2));
}

static double icon_sound_off(double x, double y)
{
	double a = sd_line(x, y, 15.6, 9.1, 21.0, 14.9, STROKE), b = sd_line(x, y, 15.6, 14.9, 21.0, 9.1, STROKE);
	return U(speaker(x, y), U(a, b));
}

static double icon_check(double x, double y)
{
	double w = STROKE * 1.2;
	return U(sd_line(x, y, 4.6, 12.6, 9.6, 17.6, w), sd_line(x, y, 9.6, 17.6, 19.6, 6.6, w));
}

static double icon_warning(double x, double y)
{
	double tri[6] = { 12, 2.6, 21.9, 20.6, 2.1, 20.6 };
	double outline = ring(sd_rpoly(x, y, tri, 3, 2.2), STROKE);
	double stem = sd_line(x, y, 12, 9.4, 12, 13.9, STROKE * 1.05);
	double dot = sd_circle(x, y, 12, 17.0, 1.25);
	return U(outline, U(stem, dot));
}

static double icon_home(double x, double y)
{
	double house[10] = { 12, 2.9, 21.2, 10.6, 21.2, 20.8, 2.8, 20.8, 2.8, 10.6 };
	double outline = ring(sd_rpoly(x, y, house, 5, 1.9), STROKE);
	double door = sd_rbox(x, y, 9.75, 13.6, 14.25, 20.8, 1.2);
	return U(outline, door);
}

static double icon_chip(double x, double y)
{
	double body = ring(sd_rbox(x, y, 6.0, 6.0, 18.0, 18.0, 2.4), STROKE);
	double core = sd_rbox(x, y, 9.6, 9.6, 14.4, 14.4, 0.9);
	double pins = 1e30, pw = STROKE * 0.9;
	for (int i = 0; i < 3; i++) {
		double p = 8.9 + 3.1 * i;
		pins = fmin(pins, sd_line(x, y, p, 2.8, p, 6.5, pw));
		pins = fmin(pins, sd_line(x, y, p, 17.5, p, 21.2, pw));
		pins = fmin(pins, sd_line(x, y, 2.8, p, 6.5, p, pw));
		pins = fmin(pins, sd_line(x, y, 17.5, p, 21.2, p, pw));
	}
	return U(U(body, core), pins);
}

/* ---- V0.0.2: the gallery and the music player ------------------------------------------------------------------- */

/* a landscape inside a frame: two rounded peaks standing on the frame's inner bottom edge (their bases sink into the
   stroke, so they join it seamlessly), and a sun */
static double landscape(double x, double y, double x0, double y0, double x1, double y1, double s)
{
	/* (x0, y0) - (x1, y1): the frame's outer box; s: the scale of the details (1 = the picture icon's) */
	const double base = y1 - STROKE * 0.5;
	const double w = x1 - x0;
	double big[6] = { x0 + 0.13 * w, base, x0 + 0.40 * w, base - 7.4 * s, x0 + 0.67 * w, base };
	double small[6] = { x0 + 0.52 * w, base, x0 + 0.71 * w, base - 4.6 * s, x0 + 0.90 * w, base };
	const double peaks = U(sd_rpoly(x, y, big, 3, 0.9 * s), sd_rpoly(x, y, small, 3, 0.8 * s));
	/* (the peaks stay inside the frame: cut at its inner edge) */
	const double inner = sd_rbox(x, y, x0 + STROKE, y0 + STROKE, x1 - STROKE, y1 - STROKE, 1.0);
	const double sun = sd_circle(x, y, x0 + 0.72 * w, y0 + 0.34 * (y1 - y0), 1.65 * s);
	return U(fmax(peaks, inner - 0.4), sun);
}

static double icon_picture(double x, double y)
{
	const double frame = ring(sd_rbox(x, y, 2.5, 4.25, 21.5, 19.75, 2.75), STROKE);
	return U(frame, landscape(x, y, 2.5, 4.25, 21.5, 19.75, 1.0));
}

/* the gallery: the picture's frame in front, a second frame behind it (up and to the right), cut a gap away from the
   front one - a stack of pictures */
static double icon_gallery(double x, double y)
{
	const double fx0 = 2.5, fy0 = 7.5, fx1 = 17.5, fy1 = 20.5;
	const double front_box = sd_rbox(x, y, fx0, fy0, fx1, fy1, 2.5);
	const double front = U(ring(front_box, STROKE), landscape(x, y, fx0, fy0, fx1, fy1, 0.8));
	const double back = ring(sd_rbox(x, y, 6.5, 3.0, 21.5, 16.0, 2.5), STROKE);
	/* the back frame only where it is outside the front frame grown by a gap */
	return U(front, fmax(back, -(front_box - 1.35)));
}

/* two beamed eighth notes */
static double icon_music(double x, double y)
{
	const double r = 2.55, h1x = 6.9, h1y = 17.9, h2x = 16.3, h2y = 15.9;
	const double s1 = h1x + r - STROKE * 0.5, s2 = h2x + r - STROKE * 0.5;   /* the stems' centre lines */
	const double heads = U(sd_circle(x, y, h1x, h1y, r), sd_circle(x, y, h2x, h2y, r));
	const double stems = U(sd_line(x, y, s1, h1y - 0.5, s1, 6.2, STROKE), sd_line(x, y, s2, h2y - 0.5, s2, 4.2, STROKE));
	const double l = s1 - STROKE * 0.5, rr = s2 + STROKE * 0.5;
	double beam[8] = { l, 4.75, rr, 2.6, rr, 5.35, l, 7.5 };
	return U(heads, U(stems, sd_rpoly(x, y, beam, 4, 0.45)));
}

/* shuffle: one line rising to the top right, one falling to the bottom right (broken where they cross), each ending
   in a corner arrow */
static double icon_shuffle(double x, double y)
{
	const double up = sd_line(x, y, 4.2, 19.0, 18.6, 4.6, STROKE);
	const double a1 = U(sd_line(x, y, 18.6, 4.6, 13.4, 4.6, STROKE), sd_line(x, y, 18.6, 4.6, 18.6, 9.8, STROKE));
	const double down1 = sd_line(x, y, 4.2, 5.0, 9.4, 10.2, STROKE);
	const double down2 = sd_line(x, y, 13.4, 14.2, 18.6, 19.4, STROKE);
	const double a2 = U(sd_line(x, y, 18.6, 19.4, 13.4, 19.4, STROKE), sd_line(x, y, 18.6, 19.4, 18.6, 14.2, STROKE));
	return U(U(up, a1), U(U(down1, down2), a2));
}

/* repeat: a loop of two arrows - the upper one runs to the right, the lower one back to the left */
static double repeat_loop(double x, double y)
{
	const double upper = U(U(sd_line(x, y, 4.4, 13.2, 4.4, 10.4, STROKE), sd_arc(x, y, 7.8, 10.4, 3.4, 180, 270, STROKE)),
	                       sd_line(x, y, 7.8, 7.0, 18.6, 7.0, STROKE));
	const double head1 = U(sd_line(x, y, 18.6, 7.0, 15.6, 4.0, STROKE), sd_line(x, y, 18.6, 7.0, 15.6, 10.0, STROKE));
	const double lower = U(U(sd_line(x, y, 19.6, 10.8, 19.6, 13.6, STROKE), sd_arc(x, y, 16.2, 13.6, 3.4, 0, 90, STROKE)),
	                       sd_line(x, y, 16.2, 17.0, 5.4, 17.0, STROKE));
	const double head2 = U(sd_line(x, y, 5.4, 17.0, 8.4, 14.0, STROKE), sd_line(x, y, 5.4, 17.0, 8.4, 20.0, STROKE));
	return U(U(upper, head1), U(lower, head2));
}

static double icon_repeat(double x, double y)
{
	return repeat_loop(x, y);
}

/* repeat one: the loop with a small "1" in its middle */
static double icon_repeat_one(double x, double y)
{
	const double w = STROKE * 0.85;
	const double one = U(sd_line(x, y, 12.3, 9.7, 12.3, 14.3, w), sd_line(x, y, 12.3, 9.7, 10.7, 11.0, w));
	return U(repeat_loop(x, y), one);
}

/* previous / next: a bar and a triangle */
static double icon_next(double x, double y)
{
	double tri[6] = { 4.6, 4.8, 4.6, 19.2, 15.6, 12.0 };
	return U(sd_rpoly(x, y, tri, 3, 1.5), sd_rbox(x, y, 16.6, 4.8, 19.4, 19.2, 1.2));
}

static double icon_prev(double x, double y)
{
	return icon_next(24 - x, y);
}

typedef double (*icon_fn)(double x, double y);
static const struct { const char *name; icon_fn fn; } icons[] = {
	{ "MP_ICON_USB", icon_usb }, { "MP_ICON_HDD", icon_hdd }, { "MP_ICON_FOLDER", icon_folder },
	{ "MP_ICON_FILE_VIDEO", icon_file_video }, { "MP_ICON_FILE_AUDIO", icon_file_audio },
	{ "MP_ICON_FILE_OTHER", icon_file_other }, { "MP_ICON_SETTINGS", icon_settings }, { "MP_ICON_INFO", icon_info },
	{ "MP_ICON_PLAY", icon_play }, { "MP_ICON_PAUSE", icon_pause }, { "MP_ICON_BACK", icon_back },
	{ "MP_ICON_FORWARD", icon_forward }, { "MP_ICON_REWIND", icon_rewind }, { "MP_ICON_SOUND_ON", icon_sound_on },
	{ "MP_ICON_SOUND_OFF", icon_sound_off }, { "MP_ICON_CHECK", icon_check }, { "MP_ICON_WARNING", icon_warning },
	{ "MP_ICON_HOME", icon_home }, { "MP_ICON_CHIP", icon_chip },
	/* V0.0.2 - beyond mp_assets.h (mp_icons_more.h) */
	{ "MP_ICON_GALLERY", icon_gallery }, { "MP_ICON_MUSIC", icon_music }, { "MP_ICON_PICTURE", icon_picture },
	{ "MP_ICON_SHUFFLE", icon_shuffle }, { "MP_ICON_REPEAT", icon_repeat }, { "MP_ICON_REPEAT_ONE", icon_repeat_one },
	{ "MP_ICON_PREV", icon_prev }, { "MP_ICON_NEXT", icon_next },
};
#define NICONS ((int)(sizeof icons / sizeof icons[0]))
#define NBASE  MP_ICON_COUNT              /* the icons mp_assets.h names; the rest go to mp_icons_more */
_Static_assert(sizeof icons / sizeof icons[0] >= MP_ICON_COUNT, "an icon of mp_assets.h is not drawn here");

int main(int argc, char **argv)
{
	if (argc != 3)
		die("usage: mkicons <out.c> <out_more.h>");
	if (NICONS > COLS * ROWS)
		die("the atlas has %d cells for %d icons", COLS * ROWS, NICONS);
	const int W = COLS * CELL, H = ROWS * CELL, M = CELL * K;
	uint8_t *atlas = xcalloc((size_t)W * H, 1), *mask = xmalloc((size_t)M * M);
	float *dist = xmalloc(sizeof(float) * CELL * CELL);
	for (int i = 0; i < NICONS; i++) {
		for (int py = 0; py < M; py++) {
			double y = (py + 0.5) / (K * UNIT);
			for (int px = 0; px < M; px++) {
				double x = (px + 0.5) / (K * UNIT);
				mask[(size_t)py * M + px] = icons[i].fn(x, y) <= 0;
			}
		}
		/* the art must stay a spread away from the cell's edge */
		for (int py = 0; py < M; py++)
			for (int px = 0; px < M; px++)
				if (mask[(size_t)py * M + px] && (px < SPREAD * K || py < SPREAD * K || px >= M - SPREAD * K ||
				                                  py >= M - SPREAD * K))
					die("%s reaches into the cell's margin", icons[i].name);
		mask_sdf(mask, M, M, K / 2, K / 2, K, CELL, CELL, dist);
		int cx = (i % COLS) * CELL, cy = (i / COLS) * CELL;
		for (int y = 0; y < CELL; y++)
			for (int x = 0; x < CELL; x++)
				atlas[(size_t)(cy + y) * W + cx + x] = sdf_byte(dist[y * CELL + x] / K, SPREAD);
	}

	/* the header of the icons beyond mp_assets.h */
	FILE *h = xfopen(argv[2], "w");
	fprintf(h, "/* mp_icons_more.h - generated by player/assets/tools/mkicons - do not edit; remake with\n"
	           "   player/assets/tools/build_assets.sh.\n\n"
	           "   The icons of V0.0.2 beyond mp_assets.h's MP_ICON_COUNT (proposed for mp_assets.h): drawn into the same\n"
	           "   atlas as mp_icons, their cells in mp_icons_more[id - MP_ICON_COUNT]. */\n"
	           "#ifndef MP_ICONS_MORE_H\n#define MP_ICONS_MORE_H\n"
	           "/* mp_assets.h's first comment holds a slash followed by an asterisk (the path of the generated files), which\n"
	           "   -Wcomment (part of -Wall) reports; until the header words it otherwise, its include is wrapped (clang and GCC\n"
	           "   both honour this pragma) */\n"
	           "#pragma GCC diagnostic push\n"
	           "#pragma GCC diagnostic ignored \"-Wcomment\"\n"
	           "#include \"mp_assets.h\"\n"
	           "#pragma GCC diagnostic pop\n\n"
	           "enum {\n");
	for (int i = NBASE; i < NICONS; i++)
		fprintf(h, "\t%s%s,\n", icons[i].name, i == NBASE ? " = MP_ICON_COUNT" : "");
	fprintf(h, "\tMP_ICON_ALL_COUNT\n};\n\n"
	           "typedef struct {\n\tuint16_t x, y;                       /* the cell's top left texel in mp_icons.atlas */\n"
	           "} mp_icon_cell;\n"
	           "extern const mp_icon_cell mp_icons_more[MP_ICON_ALL_COUNT - MP_ICON_COUNT];\n\n#endif\n");
	xfclose(h, argv[2]);

	FILE *f = xfopen(argv[1], "w");
	fprintf(f, "/* mp_icons.c - generated by player/assets/tools/mkicons - do not edit; remake with\n"
	           "   player/assets/tools/build_assets.sh.\n\n"
	           "   The player's icons (mp_assets.h MP_ICON_*, and mp_icons_more.h's beyond them): one signed-distance-field\n"
	           "   atlas (128 = the edge, larger = inside, one step = spread / 127 texels), %d x %d texels in cells of %d; each\n"
	           "   icon drawn on a 24-unit grid across its cell, its art inside units 2 .. 22 (the cell less the spread on every\n"
	           "   side), so a cell drawn 48 units wide shows the art 40 units wide. Original work of this project, drawn from\n"
	           "   geometric shapes. */\n"
	           "#include \"mp_icons_more.h\"\n"
	           "\n"
	           "static const uint8_t atlas[%d * %d] = {\n", W, H, CELL, W, H);
	c_bytes(f, atlas, (size_t)W * H, 40);
	fprintf(f, "};\n\nconst mp_icon_data mp_icons = {\n"
	           "\t.atlas_w = %d,\n\t.atlas_h = %d,\n\t.atlas = atlas,\n\t.cell = %d,\n\t.spread = %d,\n\t.pos = {\n",
	        W, H, CELL, SPREAD);
	for (int i = 0; i < NBASE; i++)
		fprintf(f, "\t\t[%s] = { %d, %d },\n", icons[i].name, (i % COLS) * CELL, (i / COLS) * CELL);
	fputs("\t},\n};\n\nconst mp_icon_cell mp_icons_more[MP_ICON_ALL_COUNT - MP_ICON_COUNT] = {\n", f);
	for (int i = NBASE; i < NICONS; i++)
		fprintf(f, "\t[%s - MP_ICON_COUNT] = { %d, %d },\n", icons[i].name, (i % COLS) * CELL, (i / COLS) * CELL);
	fputs("};\n", f);
	xfclose(f, argv[1]);
	printf("mp_icons.c: %d icons (%d of mp_assets.h, %d in mp_icons_more.h), cell %d, spread %d, atlas %d x %d\n",
	       NICONS, NBASE, NICONS - NBASE, CELL, SPREAD, W, H);
	free(atlas);
	free(mask);
	free(dist);
	return 0;
}
