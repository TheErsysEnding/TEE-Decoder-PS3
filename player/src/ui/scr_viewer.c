/* scr_viewer.c - TEE Media Player PS3: the picture viewer (leaf 2.7) - the gallery's "Bilder" like a phone's.

   The picture fills the display at its aspect, dark around it: decoded at the display's size by the viewer's worker
   (ui_pics.c), its thumbnail stretched as the placeholder until then (a spinner after 150 ms); the folder's pictures
   next to it are decoded ahead. Keys:
     left / right      the previous / next picture of the folder (a slide; at the ends the error sound and a nudge)
     R1 / L1, OK       zoom in / out in steps of 1.5 up to the picture's own pixels (OK: in, at the most back to the
                       fitted picture). Once the zoom has settled the part in view is decoded again at the size it
                       needs - a window of the picture (mp_image_load_region), a little larger than the display -
                       and drawn over the fitted picture, which shows magnified meanwhile
     d-pad, stick      pan while zoomed (the stick analog); a small map shows where the view is
     triangle          the info panel: name, format, size W x H and megapixels, file size, date, folder
     START             the slideshow: every 5 s the next picture with a calm crossfade of 1 s (pictures that cannot
                       be shown are skipped, after the last the first again); any key stops it
     SELECT            the music player (while music plays, its mini bar shows at the bottom)
     BACK              closes the info panel; else back to the gallery with the focus on this picture
   The name, the place ("3 / 12") and the clock at the top, the hints at the bottom: they fade after 3 s without a key
   (as the player's display), none in the slideshow. They sit on scrims: a dark plateau where the text is (SCRIM_A:
   a white picture under it shows at 30 % - white text 7.9:1, UI_TEXT2 4.1:1) with a soft edge towards the middle.
   A picture that cannot be shown shows the reason - the library's look at its header ("Bild zu groß (9000 x 9000)")
   or the decode's. The viewer's toasts (the slideshow's) end when it goes; the test playlist looks at it through
   scr_viewer_peek. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui.h"

#define T_SLIDE      320000
#define T_ZOOM       260000
#define T_PAN        180000
#define T_SPIN       150000               /* the spinner after this long without the picture */
#define T_SHOW       5000000              /* the slideshow: a picture this long ... */
#define T_XFADE      1000000              /* ... then the crossfade */
#define T_SKIP       1200000              /* the slideshow on a picture that cannot be shown: on after this */
#define T_SETTLE     150000               /* the zoom and the view still this long: the part in view is decoded */
#define T_INFO       220000
#define ZOOM_STEP    1.5f
#define PAN_STEP     240.0f               /* units a press of the d-pad */
#define STICK_SPEED  1500.0f              /* units a second, the stick pushed fully */
#define SLIDE_GAP    96.0f
#define MARGIN_DIV   10                   /* the window decoded: the display and a tenth of it on every side */
#define BG           0x05070CFFu
#define MAP_W        288.0f
#define MAP_H        176.0f
#define INFO_W       600.0f
#define SCRIM_A      0.70f                /* the chrome's scrims where its text is (black, this opaque) */
#define SCRIM_TOP    164.0f               /* the top's plateau: the name, the place, the clock, the zoom chip's text */
#define SCRIM_FALL   180.0f               /* the soft edge towards the middle */
#define SCRIM_BANDS  8

typedef struct {
	char path[512];
	char name[MP_NAME_MAX];
	char rel[384];
	int64_t size, mtime;
	int w, h;                             /* the size as displayed (the library's look; 0 if not looked at yet) */
	char format[16];
	int known, playable;                  /* the library looked at it; it can be shown */
	char why[96];                         /* the library's reason when not */
} vw_item;

static struct {
	vw_item *it;
	int n, cur;
	int leaving_back;
	int64_t t_cur;                        /* when the current picture became the current one */
	int slide_from, slide_dir, last_dir;
	int64_t slide_t0;
	ui_tween zoom, vx, vy;                /* the zoom (1: fitted), the view's centre (0 .. 1 of the picture) */
	int64_t t_still;                      /* the last zoom or pan */
	ui_view_ask reg, reg_old;             /* the window in view and the one before (drawn until the new is there) */
	int have_reg, have_reg_old;
	int64_t last_input;
	ui_tween chrome;
	int info;
	ui_tween info_a;
	int show, xfade, show_next;
	int64_t show_t, xfade_t0;
	int64_t nudge_t0;
	int nudge_dir;
	char toast[96];                       /* the viewer's last toast (ended when it goes) */
} V;

/* ---- the pictures --------------------------------------------------------------------------------------------- */
void scr_viewer_open(const mp_lib_item *items, int n, int first)
{
	int i, k = 0;

	free(V.it);
	memset(&V, 0, sizeof(V));
	for (i = 0; i < n; i++)
		k += !items[i].is_dir;
	if (!k || !(V.it = calloc((size_t)k, sizeof(vw_item)))) {
		mp_log("ui: viewer: %s", k ? "no memory for the folder's pictures" : "no picture in the folder");
		return;
	}
	for (i = 0; i < n; i++) {
		const mp_lib_item *s = &items[i];
		vw_item *d;

		if (s->is_dir)
			continue;
		if (i == first)
			V.cur = V.n;
		d = &V.it[V.n++];
		ui_copy(d->path, (int)sizeof(d->path), s->path);
		ui_copy(d->name, (int)sizeof(d->name), s->name);
		ui_copy(d->rel, (int)sizeof(d->rel), s->rel);
		d->size = s->size;
		d->mtime = s->mtime;
		d->known = s->probed;
		d->playable = !s->probed || s->playable;
		if (s->probed && s->width > 0 && s->height > 0) {
			d->w = s->width;
			d->h = s->height;
		}
		ui_copy(d->format, (int)sizeof(d->format), s->probed ? s->info.format : "");
		ui_copy(d->why, (int)sizeof(d->why), s->probed && !s->playable ? s->info.reason : "");
	}
}

static void ask_thumb(const vw_item *it, ui_view_ask *a)
{
	memset(a, 0, sizeof(*a));
	a->kind = UI_VP_THUMB;
	a->path = it->path;
	a->size = it->size;
	a->mtime = it->mtime;
	a->w = it->w;
	a->h = it->h;
}

static void ask_fit(const vw_item *it, ui_view_ask *a)
{
	memset(a, 0, sizeof(*a));
	a->kind = UI_VP_FIT;
	a->path = it->path;
	a->size = it->size;
	a->mtime = it->mtime;
	a->w = ui_f.disp_w;
	a->h = ui_f.disp_h;
}

static int fit_state(const vw_item *it, ui_view_pic *p)
{
	ui_view_ask a;

	ask_fit(it, &a);
	return ui_view_get(&a, p);
}

/* 1 when the picture can be shown as far as one knows (the library's look, the decode) */
static int showable(const vw_item *it)
{
	ui_view_pic p;

	if (it->known && !it->playable)
		return 0;
	return fit_state(it, &p) != UI_PIC_FAILED;
}

/* the size as displayed: the library's, else the decode's (a picture not looked at yet) */
static int pic_size(const vw_item *it, int *w, int *h)
{
	ui_view_pic p;

	if (it->w > 0 && it->h > 0) {
		*w = it->w;
		*h = it->h;
		return 1;
	}
	if (fit_state(it, &p) == UI_PIC_READY && p.src_w > 0 && p.src_h > 0) {
		*w = p.src_w;
		*h = p.src_h;
		return 1;
	}
	return 0;
}

/* the picture fitted into the canvas (units) */
static void fit_size(int w, int h, float *fw, float *fh)
{
	if ((float)w * UI_H >= (float)h * UI_W) {
		*fw = UI_W;
		*fh = UI_W * (float)h / (float)w;
	} else {
		*fh = UI_H;
		*fw = UI_H * (float)w / (float)h;
	}
}

/* the most zoom: the picture's own pixels (1: a picture no larger than the display) */
static float zoom_max(const vw_item *it)
{
	int w, h;
	float fw, fh, z;

	if (!showable(it) || !pic_size(it, &w, &h))
		return 1.0f;
	fit_size(w, h, &fw, &fh);
	z = (float)w / (fw * ui_f.px);
	return z > 1.0f ? z : 1.0f;
}

/* the view's centre kept where the picture covers the display (centred along a side it does not fill) */
static float clamp_view(float v, float extent, float half)
{
	const float k = half / extent;

	return k >= 0.5f ? 0.5f : ui_clampf(v, k, 1.0f - k);
}

static void pic_extent(const vw_item *it, float z, float *pw, float *ph)
{
	int w = 16, h = 9;
	float fw, fh;

	pic_size(it, &w, &h);
	fit_size(w, h, &fw, &fh);
	*pw = fw * z;
	*ph = fh * z;
}

static int zoomed(void)
{
	return V.zoom.to > 1.001f;
}

static int zoom_pct(const vw_item *it, float z)
{
	int w, h;
	float fw, fh;

	if (!pic_size(it, &w, &h))
		return 0;
	fit_size(w, h, &fw, &fh);
	return (int)(100.0f * fw * ui_f.px * z / (float)w + 0.5f);
}

/* ---- the frame's asks ------------------------------------------------------------------------------------------ */
/* the next picture of the slideshow that can be shown (-1: none but the current) */
static int show_next_of(int from)
{
	int k, i;

	for (k = 1; k < V.n; k++) {
		i = (from + k) % V.n;
		if (showable(&V.it[i]))
			return i;
	}
	return -1;
}

/* the window to decode for the view: the picture scaled to the zoom's display pixels, the display and a margin;
   0 when the fitted picture has the pixels already */
static int region_for_view(const vw_item *it, ui_view_ask *a)
{
	const float z = V.zoom.to, px = ui_f.px;
	const int dw = ui_f.disp_w, dh = ui_f.disp_h, mx = dw / MARGIN_DIV, my = dh / MARGIN_DIV;
	int w, h, sw, sh, x0, y0, x1, y1;
	float fw, fh, cx, cy;

	if (z <= 1.001f || !pic_size(it, &w, &h))
		return 0;
	fit_size(w, h, &fw, &fh);
	sw = (int)(fw * px * z + 0.5f);
	if (sw > w)
		sw = w;
	/* (the fitted decode has min(w, display) pixels across: within 12 % of that the magnified one is as good) */
	if ((float)sw <= fw * px * 1.12f)
		return 0;
	sh = (int)((int64_t)sw * h / w);
	if (sh < 1)
		sh = 1;
	if (sh > h)
		sh = h;
	cx = clamp_view(V.vx.to, fw * z, UI_W * 0.5f) * (float)sw;
	cy = clamp_view(V.vy.to, fh * z, UI_H * 0.5f) * (float)sh;
	x0 = (int)floorf(cx - (float)dw * 0.5f) - mx;
	y0 = (int)floorf(cy - (float)dh * 0.5f) - my;
	x1 = (int)ceilf(cx + (float)dw * 0.5f) + mx;
	y1 = (int)ceilf(cy + (float)dh * 0.5f) + my;
	x0 = x0 < 0 ? 0 : x0;
	y0 = y0 < 0 ? 0 : y0;
	x1 = x1 > sw ? sw : x1;
	y1 = y1 > sh ? sh : y1;
	if (x1 - x0 < 1 || y1 - y0 < 1)
		return 0;
	memset(a, 0, sizeof(*a));
	a->kind = UI_VP_REGION;
	a->path = it->path;
	a->size = it->size;
	a->mtime = it->mtime;
	a->sw = sw;
	a->sh = sh;
	a->x = x0;
	a->y = y0;
	a->rw = x1 - x0;
	a->rh = y1 - y0;
	return 1;
}

/* 1 when the window a covers the display's view of the picture at its scale */
static int region_covers(const ui_view_ask *a, const vw_item *it)
{
	const int dw = ui_f.disp_w, dh = ui_f.disp_h;
	int w, h;
	float fw, fh, cx, cy, vx0, vy0, vx1, vy1;

	if (!pic_size(it, &w, &h))
		return 0;
	fit_size(w, h, &fw, &fh);
	if (a->sw != (int)fminf(fw * ui_f.px * V.zoom.to + 0.5f, (float)w))
		return 0;
	cx = clamp_view(V.vx.to, fw * V.zoom.to, UI_W * 0.5f) * (float)a->sw;
	cy = clamp_view(V.vy.to, fh * V.zoom.to, UI_H * 0.5f) * (float)a->sh;
	vx0 = fmaxf(0.0f, cx - (float)dw * 0.5f);
	vy0 = fmaxf(0.0f, cy - (float)dh * 0.5f);
	vx1 = fminf((float)a->sw, cx + (float)dw * 0.5f);
	vy1 = fminf((float)a->sh, cy + (float)dh * 0.5f);
	return vx0 >= (float)a->x - 0.5f && vy0 >= (float)a->y - 0.5f && vx1 <= (float)(a->x + a->rw) + 0.5f &&
	       vy1 <= (float)(a->y + a->rh) + 0.5f;
}

static void want(void)
{
	ui_view_ask a[12];
	int na = 0, k;
	const vw_item *it;

	if (V.n <= 0) {
		ui_view_want(NULL, 0);
		return;
	}
	it = &V.it[V.cur];
	if (!(it->known && !it->playable)) {
		if (!V.show && it->w > 0)
			ask_thumb(it, &a[na++]);
		ask_fit(it, &a[na++]);
		if (V.have_reg)
			a[na++] = V.reg;
		if (V.have_reg_old)
			a[na++] = V.reg_old;
	}
	/* the slideshow's next; the neighbours, the one in the direction moved last first */
	if (V.show && V.show_next >= 0 && V.show_next != V.cur)
		ask_fit(&V.it[V.show_next], &a[na++]);
	for (k = 0; k < 2; k++) {
		const int i = V.cur + (k == 0 ? V.last_dir : -V.last_dir);

		if (i >= 0 && i < V.n && i != V.cur && !(V.it[i].known && !V.it[i].playable))
			ask_fit(&V.it[i], &a[na++]);
	}
	if (!V.show)
		for (k = 0; k < 2; k++) {
			const int i = V.cur + (k == 0 ? V.last_dir : -V.last_dir);

			if (i >= 0 && i < V.n && i != V.cur && V.it[i].w > 0 && !(V.it[i].known && !V.it[i].playable))
				ask_thumb(&V.it[i], &a[na++]);
		}
	ui_view_want(a, na);
}

/* ---- the screen's life ------------------------------------------------------------------------------------------ */
static void reset_view(void)
{
	ui_tween_set(&V.zoom, 1.0f);
	ui_tween_set(&V.vx, 0.5f);
	ui_tween_set(&V.vy, 0.5f);
	V.have_reg = V.have_reg_old = 0;
}

static void enter(int dir)
{
	V.leaving_back = 0;
	if (dir < 0)                          /* (back from the music player: as it was) */
		return;
	V.t_cur = ui_f.now;
	V.last_input = ui_f.now;
	V.last_dir = 1;
	V.slide_t0 = 0;
	V.show = V.xfade = 0;
	V.info = 0;
	ui_tween_set(&V.info_a, 0.0f);
	ui_tween_set(&V.chrome, 1.0f);
	reset_view();
	if (V.n > 0)
		mp_log("ui: viewer: %d picture%s, showing %d \"%s\"", V.n, V.n == 1 ? "" : "s", V.cur + 1, V.it[V.cur].name);
	want();
}

static void leave(int dir)
{
	V.leaving_back = dir < 0;
	if (V.show) {
		V.show = V.xfade = 0;
		mp_log("ui: viewer: slideshow off (the screen goes)");
	}
	ui_toast_end(V.toast);                /* ("Diashow läuft" does not stay on the gallery) */
	V.toast[0] = 0;
}

static void gone(void)
{
	if (!V.leaving_back)
		return;                           /* (a screen over it: its pictures stay) */
	ui_view_want(NULL, 0);
	free(V.it);
	V.it = NULL;
	V.n = 0;
}

/* ---- keys -------------------------------------------------------------------------------------------------------- */
static void nudge(int d)
{
	V.nudge_t0 = ui_f.now;
	V.nudge_dir = d;
}

static void log_current(const char *why)
{
	mp_log("ui: viewer: %d/%d \"%s\" (%s)", V.cur + 1, V.n, V.it[V.cur].name, why);
}

static void go(int d)
{
	const int ni = V.cur + d;

	if (ni < 0 || ni >= V.n) {
		nudge(d);
		ui_sound(MP_SND_ERROR, d < 0 ? "viewer: the first picture" : "viewer: the last picture");
		return;
	}
	V.slide_from = V.cur;
	V.slide_dir = d;
	V.slide_t0 = ui_f.now;
	V.cur = ni;
	V.last_dir = d;
	V.t_cur = ui_f.now;
	reset_view();
	ui_sound(MP_SND_MOVE, d < 0 ? "viewer: previous" : "viewer: next");
	log_current(d < 0 ? "previous" : "next");
}

static void zoom_set(float z, const char *why)
{
	const vw_item *it = &V.it[V.cur];
	float pw, ph;

	ui_tween_to(&V.zoom, z, T_ZOOM);
	pic_extent(it, z, &pw, &ph);
	ui_tween_to(&V.vx, clamp_view(V.vx.to, pw, UI_W * 0.5f), T_ZOOM);
	ui_tween_to(&V.vy, clamp_view(V.vy.to, ph, UI_H * 0.5f), T_ZOOM);
	V.t_still = ui_f.now;
	mp_log("ui: viewer: zoom %d%% (%s)", zoom_pct(it, z), why);
}

static void zoom_in(int cycle, int repeat)
{
	const vw_item *it = &V.it[V.cur];
	const float zmax = zoom_max(it), zt = V.zoom.to;
	float z;

	if (zmax <= 1.001f) {
		nudge(1);
		if (!repeat)
			ui_sound(MP_SND_ERROR, "viewer: no zoom - the picture is no larger than the display");
		return;
	}
	if (zt >= zmax * 0.999f) {
		if (cycle) {
			zoom_set(1.0f, "back to the fitted picture");
			ui_sound(MP_SND_TOGGLE, "viewer: fitted");
		} else {
			nudge(1);
			if (!repeat)
				ui_sound(MP_SND_ERROR, "viewer: zoom at its most");
		}
		return;
	}
	z = zt * ZOOM_STEP;
	if (z > zmax || zmax / z < 1.15f)
		z = zmax;
	zoom_set(z, "in");
	if (!repeat)
		ui_sound(MP_SND_MOVE, "viewer: zoom in");
}

static void zoom_out(int repeat)
{
	const float zt = V.zoom.to;
	float z;

	if (zt <= 1.001f) {
		nudge(-1);
		if (!repeat)
			ui_sound(MP_SND_ERROR, "viewer: fitted already");
		return;
	}
	z = zt / ZOOM_STEP;
	if (z < 1.15f)
		z = 1.0f;
	zoom_set(z, "out");
	if (!repeat)
		ui_sound(MP_SND_MOVE, "viewer: zoom out");
}

static void pan(int dx, int dy, int repeat)
{
	const vw_item *it = &V.it[V.cur];
	float pw, ph, nx, ny;

	pic_extent(it, V.zoom.to, &pw, &ph);
	nx = clamp_view(V.vx.to + (float)dx * PAN_STEP / pw, pw, UI_W * 0.5f);
	ny = clamp_view(V.vy.to + (float)dy * PAN_STEP / ph, ph, UI_H * 0.5f);
	if (fabsf(nx - V.vx.to) < 1e-5f && fabsf(ny - V.vy.to) < 1e-5f) {
		nudge(dx ? dx : dy);
		if (!repeat)
			ui_sound(MP_SND_ERROR, "viewer: the picture's edge");
		return;
	}
	ui_tween_to(&V.vx, nx, T_PAN);
	ui_tween_to(&V.vy, ny, T_PAN);
	V.t_still = ui_f.now;
	if (!repeat)
		ui_sound(MP_SND_MOVE, "viewer: pan");
}

static void slideshow(int on, const char *why)
{
	if (on) {
		V.show_next = show_next_of(V.cur);
		if (V.show_next < 0) {
			ui_sound(MP_SND_ERROR, "viewer: no other picture for a slideshow");
			return;
		}
		V.show = 1;
		V.xfade = 0;
		V.show_t = 0;
		V.info = 0;
		ui_tween_to(&V.info_a, 0.0f, T_INFO);
		reset_view();
		ui_sound(MP_SND_TOGGLE, "viewer: slideshow on");
		ui_copy(V.toast, (int)sizeof(V.toast), ui_s(S_SLIDESHOW_ON));
		ui_toast(UI_TOAST_INFO, V.toast);
		mp_log("ui: viewer: slideshow on (%s)", why);
	} else {
		V.show = V.xfade = 0;
		ui_sound(MP_SND_TOGGLE, "viewer: slideshow off");
		ui_copy(V.toast, (int)sizeof(V.toast), ui_s(S_SLIDESHOW_OFF));
		ui_toast(UI_TOAST_INFO, V.toast);
		mp_log("ui: viewer: slideshow off (%s)", why);
	}
}

static void back(void)
{
	if (V.n > 0)
		scr_gallery_focus(V.it[V.cur].name);
	ui_sound(MP_SND_BACK, "viewer: back to the gallery");
	ui_nav_pop("back");
}

/* a direction key the stick made (pushed past 0.6): while zoomed the stick pans by itself */
static int from_stick(void)
{
	float sx = 0.0f, sy = 0.0f;

	mp_input_stick(&sx, &sy);
	return fabsf(sx) > 0.35f || fabsf(sy) > 0.35f;
}

static void key(const ui_key *k)
{
	if (V.n <= 0) {
		if (k->key == MP_KEY_BACK && !k->repeat)
			back();
		return;
	}
	if (V.show) {                         /* the slideshow: any key stops it (BACK goes back as well) */
		if (k->repeat)
			return;
		if (k->key == MP_KEY_BACK) {
			V.show = V.xfade = 0;
			mp_log("ui: viewer: slideshow off (BACK)");
			back();
			return;
		}
		slideshow(0, "a key");
		V.last_input = ui_f.now;
		return;
	}
	V.last_input = ui_f.now;
	switch (k->key) {
	case MP_KEY_LEFT:
	case MP_KEY_RIGHT: {
		const int d = k->key == MP_KEY_LEFT ? -1 : 1;

		if (zoomed()) {
			if (!from_stick())
				pan(d, 0, k->repeat);
		} else if (!V.slide_t0 || ui_f.now - V.slide_t0 >= T_SLIDE / 3 || !k->repeat)
			go(d);
		break;
	}
	case MP_KEY_UP:
	case MP_KEY_DOWN:
		if (zoomed() && !from_stick())
			pan(0, k->key == MP_KEY_UP ? -1 : 1, k->repeat);
		break;
	case MP_KEY_R1:
		zoom_in(0, k->repeat);
		break;
	case MP_KEY_L1:
		zoom_out(k->repeat);
		break;
	case MP_KEY_OK:
		if (!k->repeat)
			zoom_in(1, 0);
		break;
	case MP_KEY_OPTIONS:
		if (!k->repeat) {
			V.info = !V.info;
			ui_tween_to(&V.info_a, V.info ? 1.0f : 0.0f, T_INFO);
			ui_sound(MP_SND_TOGGLE, V.info ? "viewer: info on" : "viewer: info off");
		}
		break;
	case MP_KEY_PLAY:
		if (!k->repeat)
			slideshow(1, "START");
		break;
	case MP_KEY_SELECT:
		if (!k->repeat && ui_music_active()) {
			ui_sound(MP_SND_SELECT, "viewer: the music player");
			ui_nav_push(&scr_music, "select");
		}
		break;
	case MP_KEY_BACK:
		if (k->repeat)
			break;
		if (V.info) {
			V.info = 0;
			ui_tween_to(&V.info_a, 0.0f, T_INFO);
			ui_sound(MP_SND_BACK, "viewer: info off");
		} else
			back();
		break;
	default:
		break;
	}
}

/* ---- update ------------------------------------------------------------------------------------------------------ */
static void update_slideshow(void)
{
	const vw_item *it = &V.it[V.cur];
	ui_view_pic p;

	if (V.xfade) {
		if (ui_f.now - V.xfade_t0 < T_XFADE)
			return;
		V.slide_from = V.cur;
		V.cur = V.show_next;
		V.last_dir = 1;
		V.xfade = 0;
		V.t_cur = V.show_t = ui_f.now;
		V.show_next = show_next_of(V.cur);
		log_current("the slideshow");
		return;
	}
	if (!showable(it)) {                  /* (one that cannot be shown: on after a moment) */
		if (ui_f.now - V.t_cur >= T_SKIP && V.show_next >= 0) {
			V.cur = V.show_next;
			V.t_cur = ui_f.now;
			V.show_t = 0;
			V.show_next = show_next_of(V.cur);
			log_current("the slideshow skips one that cannot be shown");
		}
		return;
	}
	if (fit_state(it, &p) != UI_PIC_READY)
		return;
	if (!V.show_t)
		V.show_t = ui_f.now;              /* (its time counts from when it is there) */
	if (V.show_next < 0 || V.show_next == V.cur)
		V.show_next = show_next_of(V.cur);
	if (V.show_next < 0 || ui_f.now - V.show_t < T_SHOW)
		return;
	if (fit_state(&V.it[V.show_next], &p) == UI_PIC_READY) {
		V.xfade = 1;
		V.xfade_t0 = ui_f.now;
		mp_log("ui: viewer: slideshow: crossfade to %d/%d \"%s\"", V.show_next + 1, V.n, V.it[V.show_next].name);
	} else if (fit_state(&V.it[V.show_next], &p) == UI_PIC_FAILED)
		V.show_next = show_next_of(V.show_next);
}

static void update_regions(void)
{
	const vw_item *it = &V.it[V.cur];
	ui_view_ask a;
	ui_view_pic p;

	if (!zoomed()) {
		V.have_reg = V.have_reg_old = 0;
		return;
	}
	/* the window there: the one before is no longer needed */
	if (V.have_reg && ui_view_get(&V.reg, &p) == UI_PIC_READY && p.fade >= 1.0f)
		V.have_reg_old = 0;
	if (ui_tween_busy(&V.zoom) || ui_tween_busy(&V.vx) || ui_tween_busy(&V.vy) || ui_f.now - V.t_still < T_SETTLE)
		return;
	if (V.have_reg && region_covers(&V.reg, it))
		return;
	if (!region_for_view(it, &a)) {
		V.have_reg = V.have_reg_old = 0;
		return;
	}
	if (V.have_reg && ui_view_get(&V.reg, &p) == UI_PIC_READY) {
		V.reg_old = V.reg;                /* (drawn until the new one is there) */
		V.have_reg_old = 1;
	}
	V.reg = a;
	V.have_reg = 1;
	mp_log("ui: viewer: region %d,%d %d x %d of %d x %d for \"%s\"", a.x, a.y, a.rw, a.rh, a.sw, a.sh, it->name);
}

static void update(void)
{
	float sx = 0.0f, sy = 0.0f;

	if (V.n <= 0)
		return;
	if (V.slide_t0 && ui_f.now - V.slide_t0 >= T_SLIDE)
		V.slide_t0 = 0;
	/* the stick pans while zoomed */
	mp_input_stick(&sx, &sy);
	if (zoomed() && !V.show && (fabsf(sx) > 0.12f || fabsf(sy) > 0.12f)) {
		const vw_item *it = &V.it[V.cur];
		float pw, ph;

		pic_extent(it, V.zoom.to, &pw, &ph);
		ui_tween_set(&V.vx, clamp_view(ui_tween_get(&V.vx) + sx * STICK_SPEED * ui_f.dt / pw, pw, UI_W * 0.5f));
		ui_tween_set(&V.vy, clamp_view(ui_tween_get(&V.vy) + sy * STICK_SPEED * ui_f.dt / ph, ph, UI_H * 0.5f));
		V.t_still = V.last_input = ui_f.now;
	}
	if (V.show)
		update_slideshow();
	update_regions();
	want();
	/* the chrome: shown on a key, gone after 3 s without one (not while the info panel is open, never in a
	   slideshow) */
	if (V.show)
		ui_tween_to(&V.chrome, 0.0f, UI_T_OSD_OUT);
	else if (V.info || ui_f.now - V.last_input < UI_T_OSD_HOLD)
		ui_tween_to(&V.chrome, 1.0f, UI_T_OSD_IN);
	else
		ui_tween_to(&V.chrome, 0.0f, UI_T_OSD_OUT);
}

/* ---- drawing ----------------------------------------------------------------------------------------------------- */
static void draw_refused(const vw_item *it, float dx, float alpha)
{
	const float cx = UI_W * 0.5f + dx, cy = 500.0f;
	char why[160], max[48], line[96];
	ui_view_pic p;
	const char *src = it->why[0] ? it->why : fit_state(it, &p) == UI_PIC_FAILED ? p.why : NULL;
	/* a picture too large: right below the reason the largest size of its kind that shows (TEE, 3 Dec) */
	const int has_max = ui_reason_max(why, (int)sizeof(why), max, (int)sizeof(max), src);

	if (has_max)
		snprintf(line, sizeof(line), ui_s(S_PIC_MAX_FMT), max);
	else
		ui_copy(line, (int)sizeof(line), ui_s(S_PIC_CANNOT));
	ui_alpha_push(alpha);
	ui_circle(cx, cy - 60.0f, 92.0f, 0.0f, 0xFFFFFF0Au);
	ui_stroke(cx - 92.0f, cy - 152.0f, 184.0f, 184.0f, 92.0f, 2.0f, 0xFFFFFF14u);
	ui_icon_mid(MP_ICON_WARNING, cx, cy - 60.0f, 96.0f, UI_WARNING);
	ui_text_mid(UI_TY_HEADING, cx, cy + 96.0f, 1500.0f, MP_ALIGN_CENTER, UI_TEXT, why);
	ui_text_mid(UI_TY_BODY, cx, cy + 156.0f, 1500.0f, MP_ALIGN_CENTER, UI_TEXT2, line);
	ui_alpha_pop();
}

/* the picture i: its fitted place moved by dx, the zoom and the view (with_view) or fitted, at alpha */
static void draw_picture(int i, float dx, float alpha, int with_view)
{
	const vw_item *it = &V.it[i];
	ui_view_ask ta, fa;
	ui_view_pic tp, fp;
	int w, h;
	float fw, fh, z = 1.0f, vx = 0.5f, vy = 0.5f, pw, ph, x0, y0;

	if (!showable(it)) {
		draw_refused(it, dx, alpha);
		return;
	}
	if (!pic_size(it, &w, &h))
		return;                           /* (nothing known yet: the spinner) */
	fit_size(w, h, &fw, &fh);
	if (with_view) {
		z = ui_tween_get(&V.zoom);
		vx = clamp_view(ui_tween_get(&V.vx), fw * z, UI_W * 0.5f);
		vy = clamp_view(ui_tween_get(&V.vy), fh * z, UI_H * 0.5f);
	}
	pw = fw * z;
	ph = fh * z;
	x0 = UI_W * 0.5f + dx - vx * pw;
	y0 = UI_H * 0.5f - vy * ph;
	ask_thumb(it, &ta);
	ask_fit(it, &fa);
	ui_view_get(&fa, &fp);
	if (fp.state != UI_PIC_READY || fp.fade < 1.0f)
		if (it->w > 0 && ui_view_get(&ta, &tp) == UI_PIC_READY)
			ui_view_draw(&ta, x0, y0, pw, ph, ui_alpha(0xFFFFFFFFu, alpha * (fp.state == UI_PIC_READY ? 1.0f : tp.fade)));
	if (fp.state == UI_PIC_READY)
		ui_view_draw(&fa, x0, y0, pw, ph, ui_alpha(0xFFFFFFFFu, alpha * fp.fade));
	/* the zoom's windows over it, sharper */
	if (with_view && z > 1.001f) {
		int k;

		for (k = 0; k < 2; k++) {
			const ui_view_ask *ra = k == 0 ? &V.reg_old : &V.reg;
			ui_view_pic rp;

			if (!(k == 0 ? V.have_reg_old : V.have_reg) || ui_view_get(ra, &rp) != UI_PIC_READY)
				continue;
			ui_view_draw(ra, x0 + pw * (float)ra->x / (float)ra->sw, y0 + ph * (float)ra->y / (float)ra->sh,
			             pw * (float)ra->rw / (float)ra->sw, ph * (float)ra->rh / (float)ra->sh,
			             ui_alpha(0xFFFFFFFFu, alpha * (k == 0 ? 1.0f : rp.fade)));
		}
	}
}

/* the map of the zoomed picture: where the view is */
static void draw_map(float a)
{
	const vw_item *it = &V.it[V.cur];
	const float z = ui_tween_get(&V.zoom), hint_cy = ui_music_active() ? UI_MINIBAR_CY : UI_SAFE_B - 20.0f;
	ui_view_ask fa;
	ui_view_pic fp;
	int w, h;
	float fw, fh, mw, mh, mx, my, vx, vy, rw, rh;

	if (z <= 1.001f || !pic_size(it, &w, &h))
		return;
	fit_size(w, h, &fw, &fh);
	if ((float)w * MAP_H >= (float)h * MAP_W) {
		mw = MAP_W;
		mh = MAP_W * (float)h / (float)w;
	} else {
		mh = MAP_H;
		mw = MAP_H * (float)w / (float)h;
	}
	mx = UI_SAFE_R - mw;
	my = hint_cy - 44.0f - mh;
	vx = clamp_view(ui_tween_get(&V.vx), fw * z, UI_W * 0.5f);
	vy = clamp_view(ui_tween_get(&V.vy), fh * z, UI_H * 0.5f);
	rw = fminf(1.0f, UI_W / (fw * z)) * mw;
	rh = fminf(1.0f, UI_H / (fh * z)) * mh;
	ui_alpha_push(a);
	ui_soft(mx + 6.0f, my + 10.0f, mw - 12.0f, mh, 12.0f, 24.0f, 0x00000099u);
	ui_fill(mx - 6.0f, my - 6.0f, mw + 12.0f, mh + 12.0f, 14.0f, 0x0B1020E6u);
	ask_fit(it, &fa);
	if (ui_view_get(&fa, &fp) == UI_PIC_READY)
		ui_view_draw(&fa, mx, my, mw, mh, 0xFFFFFFB3u);
	ui_stroke(mx + vx * mw - rw * 0.5f - 2.0f, my + vy * mh - rh * 0.5f - 2.0f, rw + 4.0f, rh + 4.0f, 4.0f, 3.0f,
	          ui_accent_at(0.25f));
	ui_alpha_pop();
}

static void draw_info(void)
{
	const float e = ui_ease_out_cubic(ui_tween_get(&V.info_a));
	const vw_item *it = &V.it[V.cur];
	const float x = UI_SAFE_R - INFO_W + (1.0f - e) * 64.0f, y = 176.0f;
	char v[6][160];
	int lab[6], nr = 0, r, w = 0, hh = 0;
	float lift, h;
	ui_view_pic fp;

	if (e <= 0.002f)
		return;
	/* the name takes one line or two; the rows follow it and the panel ends after them */
	lift = ui_text_wrap(UI_TY_HEADING, 0.0f, 0.0f, INFO_W - 2.0f * UI_PAD, 48.0f, 2, UI_TEXT, it->name, 0) <= 1 ? 48.0f :
	       0.0f;
	h = 600.0f - lift;
	if (!pic_size(it, &w, &hh))
		w = hh = 0;
	lab[nr] = S_FORMAT;
	ui_copy(v[nr], (int)sizeof(v[nr]), it->format[0] ? it->format : fit_state(it, &fp) == UI_PIC_READY ? fp.format :
	        "\xE2\x80\x93");
	nr++;
	lab[nr] = S_RESOLUTION;
	if (w > 0 && hh > 0) {
		const int64_t mp10 = ((int64_t)w * hh + 50000) / 100000;
		char m[32];

		snprintf(m, sizeof(m), "%lld%s%lld", (long long)(mp10 / 10), ui_lang() == UI_LANG_DE ? "," : ".",
		         (long long)(mp10 % 10));
		snprintf(v[nr], sizeof(v[nr]), "%d \xC3\x97 %d  \xC2\xB7  ", w, hh);
		snprintf(v[nr] + strlen(v[nr]), sizeof(v[nr]) - strlen(v[nr]), ui_s(S_MEGAPIXELS_FMT), m);
	} else
		snprintf(v[nr], sizeof(v[nr]), "\xE2\x80\x93");
	nr++;
	lab[nr] = S_SIZE;
	ui_fmt_size(v[nr], (int)sizeof(v[nr]), it->size);
	nr++;
	lab[nr] = S_MODIFIED;
	ui_fmt_date(v[nr], (int)sizeof(v[nr]), it->mtime);
	nr++;
	lab[nr] = S_FOLDER;
	{
		const char *slash = strrchr(it->rel, '/');

		if (slash) {
			snprintf(v[nr], sizeof(v[nr]), "%s \xE2\x80\xBA %.*s", ui_s(S_GAL_PICTURES), (int)(slash - it->rel),
			         it->rel);
		} else
			snprintf(v[nr], sizeof(v[nr]), "%s", ui_s(S_GAL_PICTURES));
	}
	nr++;
	ui_alpha_push(e);
	ui_soft(x + 12.0f, y + 18.0f, INFO_W - 24.0f, h, UI_R_PANEL, 48.0f, 0x000000A6u);
	ui_fill(x, y, INFO_W, h, UI_R_PANEL, UI_SURFACE_HI);
	ui_stroke(x, y, INFO_W, h, UI_R_PANEL, UI_LINE_W, UI_SURFACE_LINE);
	ui_accent_pill(x + UI_PAD, y + 28.0f, 64.0f, 6.0f, 0.0f, 1.0f, 1.0f);
	ui_text_mid(UI_TY_CAPTION, x + UI_PAD, y + 66.0f, INFO_W - 2.0f * UI_PAD, MP_ALIGN_LEFT, UI_MUTED, ui_s(S_PIC_INFO));
	ui_text_wrap(UI_TY_HEADING, x + UI_PAD, y + 124.0f, INFO_W - 2.0f * UI_PAD, 48.0f, 2, UI_TEXT, it->name, 1);
	for (r = 0; r < nr; r++) {
		const float ry = y + 222.0f - lift + (float)r * 74.0f;

		ui_text_mid(UI_TY_CAPTION, x + UI_PAD, ry, INFO_W - 2.0f * UI_PAD, MP_ALIGN_LEFT, UI_MUTED, ui_s(lab[r]));
		ui_text_mid(UI_TY_BODY, x + UI_PAD, ry + 34.0f, INFO_W - 2.0f * UI_PAD, MP_ALIGN_LEFT, UI_TEXT, v[r]);
	}
	ui_alpha_pop();
}

/* a scrim's soft edge, s 0 .. 1 from the plateau towards the middle: (1 - s)^2.5 (1 + 2.5 s) - flat where the
   plateau ends and where it reaches 0, 0.40 halfway */
static float scrim_fall(float s)
{
	const float r = 1.0f - s;

	return r * r * sqrtf(r) * (1.0f + 2.5f * s);
}

/* y on the display's pixel rows: the bands' shared edges must not blend twice (a light line) */
static float px_row(float y)
{
	return ui_f.px > 0.0f ? roundf(y * ui_f.px) / ui_f.px : y;
}

/* a scrim: SCRIM_A x a over the plateau y0 .. y1, its soft edge SCRIM_FALL long below it (dir +1) or above it (-1),
   in SCRIM_BANDS gradients */
static void draw_scrim(float y0, float y1, int dir, float a)
{
	int i;

	y0 = px_row(y0);
	y1 = px_row(y1);
	ui_fill(0.0f, y0, UI_W, y1 - y0, 0.0f, ui_alpha(0x000000FFu, SCRIM_A * a));
	for (i = 0; i < SCRIM_BANDS; i++) {
		const float s0 = (float)i / (float)SCRIM_BANDS, s1 = (float)(i + 1) / (float)SCRIM_BANDS;
		const uint32_t c0 = ui_alpha(0x000000FFu, SCRIM_A * a * scrim_fall(s0));
		const uint32_t c1 = ui_alpha(0x000000FFu, SCRIM_A * a * scrim_fall(s1));

		if (dir > 0) {
			const float ya = px_row(y1 + s0 * SCRIM_FALL), yb = px_row(y1 + s1 * SCRIM_FALL);

			ui_fill_v(0.0f, ya, UI_W, yb - ya, 0.0f, c0, c1);
		} else {
			const float ya = px_row(y0 - s1 * SCRIM_FALL), yb = px_row(y0 - s0 * SCRIM_FALL);

			ui_fill_v(0.0f, ya, UI_W, yb - ya, 0.0f, c1, c0);
		}
	}
}

static void draw_chrome(float a)
{
	const vw_item *it = &V.it[V.cur];
	const int music = ui_music_active();
	const float hint_cy = music ? UI_MINIBAR_CY : UI_SAFE_B - 20.0f;
	char name[MP_NAME_MAX], sub[160];
	ui_hint hh[6];
	int nh = 0, w, h;
	ui_view_pic fp;

	if (a <= 0.002f)
		return;
	/* the scrims: plateaus under the text - the name, the place and the clock (the zoom chip at the plateau's end);
	   the hints, or the music's mini bar and the hints beside it */
	draw_scrim(0.0f, SCRIM_TOP, +1, a);
	draw_scrim(music ? UI_MINIBAR_CY - UI_MINIBAR_H * 0.5f - 8.0f : hint_cy - 32.0f, UI_H, -1, a);
	ui_alpha_push(a);
	ui_strip_ext(name, (int)sizeof(name), it->name);
	ui_text_mid(UI_TY_HEADING, UI_SAFE_X, 96.0f, 1240.0f, MP_ALIGN_LEFT, UI_TEXT, name);
	snprintf(sub, sizeof(sub), "%d / %d", V.cur + 1, V.n);
	if (it->format[0] || fit_state(it, &fp) == UI_PIC_READY) {
		snprintf(sub + strlen(sub), sizeof(sub) - strlen(sub), "  \xC2\xB7  %s", it->format[0] ? it->format : fp.format);
		if (pic_size(it, &w, &h))
			snprintf(sub + strlen(sub), sizeof(sub) - strlen(sub), "  \xC2\xB7  %d \xC3\x97 %d", w, h);
	}
	ui_text_mid(UI_TY_CAPTION, UI_SAFE_X, 146.0f, 1240.0f, MP_ALIGN_LEFT, UI_TEXT2, sub);
	ui_clock(UI_SAFE_R, 96.0f, UI_TY_HEADING, UI_TEXT2);
	if (V.zoom.to > 1.001f) {
		char zc[24];
		float cw;

		snprintf(zc, sizeof(zc), "%d\xC2\xA0%%", zoom_pct(it, V.zoom.to));
		cw = ui_chip(0, 0, zc, 0, 0, 0);
		ui_chip(UI_SAFE_R - cw, 152.0f, zc, ui_alpha(UI_TEAL, 0.28f), UI_TEXT, 1);
	}
	ui_alpha_pop();
	if (music)
		ui_minibar(UI_SAFE_X, UI_MINIBAR_CY - UI_MINIBAR_H * 0.5f, UI_MINIBAR_W, 0.0f, a);
	if (zoomed()) {
		hh[nh].key = UI_HINT_DPAD;
		hh[nh++].label = ui_s(S_PAN);
	} else if (V.n > 1) {
		hh[nh].key = UI_HINT_LR;
		hh[nh++].label = ui_s(S_BROWSE);
	}
	if (zoom_max(it) > 1.001f) {
		hh[nh].key = UI_HINT_L1R1;
		hh[nh++].label = ui_s(S_ZOOM);
	}
	hh[nh].key = MP_KEY_OPTIONS;
	hh[nh++].label = ui_s(S_PIC_INFO);
	if (V.n > 1) {
		hh[nh].key = MP_KEY_PLAY;
		hh[nh++].label = ui_s(S_SLIDESHOW);
	}
	hh[nh].key = MP_KEY_BACK;
	hh[nh++].label = ui_s(S_BACK);
	ui_hints(hh, nh, UI_SAFE_R, hint_cy, a * (1.0f - ui_toast_alpha()));
}

static void draw(void)
{
	const vw_item *it;
	float nudge_x = 0.0f;
	ui_view_pic fp;

	ui_fill(0.0f, 0.0f, UI_W, UI_H, 0.0f, BG);
	if (V.n <= 0) {
		ui_text_mid(UI_TY_HEADING, UI_W * 0.5f, UI_H * 0.5f, 1400.0f, MP_ALIGN_CENTER, UI_TEXT2, ui_s(S_EMPTY));
		return;
	}
	it = &V.it[V.cur];
	if (V.nudge_t0 && ui_f.now - V.nudge_t0 < 260000) {
		const float p = (float)(ui_f.now - V.nudge_t0) / 260000.0f;

		nudge_x = (float)V.nudge_dir * 14.0f * sinf(3.14159265f * p) * (1.0f - p);
	}
	if (V.slide_t0 && V.slide_from >= 0 && V.slide_from < V.n) {
		const float e = ui_ease_out_cubic(ui_phase(V.slide_t0, T_SLIDE)), d = (float)V.slide_dir * (UI_W + SLIDE_GAP);

		draw_picture(V.slide_from, -d * e, 1.0f, 0);
		draw_picture(V.cur, d * (1.0f - e), 1.0f, 1);
	} else if (V.xfade && V.show_next >= 0) {
		draw_picture(V.cur, 0.0f, 1.0f, 0);
		draw_picture(V.show_next, 0.0f, ui_ease_in_out_cubic(ui_phase(V.xfade_t0, T_XFADE)), 0);
	} else
		draw_picture(V.cur, nudge_x, 1.0f, 1);
	/* loading: the spinner once it takes a moment */
	if (showable(it) && fit_state(it, &fp) != UI_PIC_READY && ui_f.now - V.t_cur >= T_SPIN && !V.xfade)
		ui_spinner(UI_W * 0.5f, UI_H * 0.5f, 26.0f, 0x0B1020D9u);
	draw_chrome(ui_tween_get(&V.chrome));
	if (zoomed() || ui_tween_busy(&V.zoom))
		draw_map(ui_tween_get(&V.chrome));
	draw_info();
	/* the slideshow: its time to the next picture, a thin accent line at the bottom */
	if (V.show && V.show_t) {
		const float p = V.xfade ? 1.0f : ui_clampf((float)(ui_f.now - V.show_t) / (float)T_SHOW, 0.0f, 1.0f);

		ui_fill(0.0f, UI_H - 6.0f, UI_W, 6.0f, 0.0f, 0xFFFFFF14u);
		ui_accent_h(0.0f, UI_H - 6.0f, UI_W * p, 6.0f, 0.0f, p, 0.9f);
	}
}

static void state(char *b, int len)
{
	const vw_item *it;
	char what[200];
	int n = 0;
	ui_view_pic fp, tp;
	ui_view_ask ta;

	if (V.n <= 0) {
		snprintf(b, (size_t)len, "empty");
		return;
	}
	it = &V.it[V.cur];
	fit_state(it, &fp);
	ask_thumb(it, &ta);
	if (!showable(it)) {
		snprintf(what, sizeof(what), "refused \"%s\"", it->why[0] ? it->why : fp.why);
	} else if (fp.state == UI_PIC_READY) {
		n = snprintf(what, sizeof(what), "shown %s %dx%d zoom=%d%%", fp.format, fp.src_w, fp.src_h,
		             zoom_pct(it, V.zoom.to));
		if (zoomed() && n > 0 && n < (int)sizeof(what)) {
			ui_view_pic rp;
			const int rs = V.have_reg ? ui_view_get(&V.reg, &rp) : UI_PIC_NONE;

			/* sharp: the window in view decoded at the zoom's size; sharpening: it is being decoded; magnified:
			   the fitted picture enlarged (it has the pixels already, or the window is not asked for yet) */
			snprintf(what + n, sizeof(what) - (size_t)n, " at %.2f,%.2f %s", V.vx.to, V.vy.to,
			         rs == UI_PIC_READY ? "sharp" : V.have_reg ? "sharpening" : "magnified");
		}
	} else if (it->w > 0 && ui_view_get(&ta, &tp) == UI_PIC_READY)
		snprintf(what, sizeof(what), "placeholder");
	else
		snprintf(what, sizeof(what), "loading");
	snprintf(b, (size_t)len, "\"%s\" (%d/%d) %s%s%s%s", it->name, V.cur + 1, V.n, what, V.info ? " info" : "",
	         V.show ? " slideshow" : "", ui_music_active() ? " music" : "");
}

int scr_viewer_peek(ui_viewer_peek *p)
{
	const vw_item *it;
	ui_view_pic fp;

	memset(p, 0, sizeof(*p));
	if (V.n <= 0 || !V.it)
		return 0;
	it = &V.it[V.cur];
	p->cur = V.cur;
	p->n = V.n;
	ui_copy(p->name, (int)sizeof(p->name), it->name);
	fit_state(it, &fp);
	if (!showable(it)) {
		p->state = UI_PIC_FAILED;
		ui_copy(p->why, (int)sizeof(p->why), it->why[0] ? it->why : fp.why);
	} else
		p->state = fp.state == UI_PIC_READY ? UI_PIC_READY : UI_PIC_LOADING;
	p->zoom_pct = zoom_pct(it, V.zoom.to);
	p->slideshow = V.show;
	p->info = V.info;
	return 1;
}

const ui_screen scr_viewer = { "viewer", 1, enter, leave, gone, key, update, draw, state };
