/* scr_gallery.c - TEE Media Player PS3: the gallery (V0.0.2) - the media library of mp_library.h shown like a phone's
   gallery: the header (Galerie, the clock), a row of three tabs - Videos, Musik, Bilder, each with its count - that
   L1 / R1 switch, a line with where one is (Videos › Serien › Staffel 1) and the folder's figures, then the content:

     Videos, Bilder   a grid of cards, five a row: a video a tile in its own calm tint with its sign, its length
                      and a "NEU" mark; a picture its thumbnail (leaf 2.7: ui_pics.c - made by a worker thread, the
                      cards in view first, the textures freed once far off screen), a picture that cannot be shown
                      the warning sign; the name and chips below (format, codec, resolution / size - or why it cannot
                      be played or shown); folders as cards with their number of files;
     Musik            rows: a generated cover, the title and the artist (the tags, else the file's name), the album,
                      the codec and the length; the title playing has its cover dancing; folders (albums) as rows.

   OK opens: a folder (BACK goes up, at the top home), a video in the player, a title in the music player (the folder's
   titles are the queue), a picture in the viewer (scr_viewer.c: the folder's pictures; BACK returns to this one). The
   empty kinds say where to put files; the library is watched live: when it changes (ui_lib_seq) the folder is read
   again and the focus stays on its item. While music plays: its mini bar at the bottom (START pauses, SELECT opens the
   music player).

   Each tab keeps its folder and focus while the app runs. The folder's items come from mp_library_list into one buffer
   of GAL_MAX items made at the first visit (a larger folder shows its first GAL_MAX and says how many more). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui.h"

#define GAL_MAX   2048
#define COLS      5
#define GAP_X     24.0f
#define TILE_W    ((UI_SAFE_R - UI_SAFE_X - (COLS - 1) * GAP_X) / COLS)   /* 326.4 */
#define TILE_H    184.0f
#define CAP_H     92.0f                   /* the caption under a tile: the name and the chips */
#define PITCH_Y   300.0f
#define GRID_Y    316.0f
#define VIEW_B    940.0f                  /* the content's lower edge (the mini bar and the hints below) */
#define GRID_ROWS 2                       /* rows fully in view */
#define LIST_ROWS 6
#define TAB_Y     168.0f
#define TAB_H     64.0f
#define CRUMB_Y   276.0f
#define T_CONTENT 280000

typedef struct {
	char rel[384];                        /* the folder shown ("": the kind's own) */
	char focus_name[MP_NAME_MAX];         /* the focused item, kept across re-reads */
	int focus;
	ui_tween scroll;                      /* the first row in view (rows) */
	ui_tween hl;                          /* the music list's highlight (rows) */
} tab_t;

static tab_t T[MP_LIB_KINDS];
static int kind;
static mp_lib_item *items;
static int n, total, have;
static uint32_t seq;
static ui_spring fsp[GAL_MAX];            /* the tiles' focus scale */
static int64_t ct0, nudge_t0;
static int cdir, nudge_dir;
static ui_tween tab_x;                    /* the tab highlight's position (tabs) */
static int leaving_back;                  /* the gallery goes back home (its thumbnails go once it has gone) */
static int thumbs_done, thumbs_seen;      /* the picture cards in view with their final face / in all (the log) */

static const int kind_icon[MP_LIB_KINDS] = { MP_ICON_FILE_VIDEO, MP_ICON_MUSIC, MP_ICON_PICTURE };
static const int kind_name[MP_LIB_KINDS] = { S_GAL_VIDEOS, S_GAL_MUSIC, S_GAL_PICTURES };
static const int empty_title[MP_LIB_KINDS] = { S_EMPTY_VIDEOS, S_EMPTY_MUSIC, S_EMPTY_PICTURES };

/* ---- reading -------------------------------------------------------------------------------------------------- */
static int is_grid(void)
{
	return kind != MP_LIB_AUDIO;
}

static int rows_of(int count)
{
	return is_grid() ? (count + COLS - 1) / COLS : count;
}

static float scroll_target(const tab_t *t, float cur)
{
	const int row = is_grid() ? t->focus / COLS : t->focus;
	const int vis = is_grid() ? GRID_ROWS : LIST_ROWS;
	const float maxs = rows_of(n) > vis ? (float)(rows_of(n) - vis) : 0.0f;
	float s = cur;

	if (is_grid()) {
		if ((float)row < s)
			s = (float)row;
		if ((float)row > s + (float)vis - 1.0f)
			s = (float)row - (float)vis + 1.0f;
	} else {
		/* the list: the focus a row away from the edges where it can */
		if ((float)row < s + 1.0f)
			s = (float)row - 1.0f;
		if ((float)row > s + (float)vis - 2.0f)
			s = (float)row - (float)vis + 2.0f;
	}
	return ui_clampf(s, 0.0f, maxs);
}

static void remember_focus(tab_t *t)
{
	if (t->focus >= 0 && t->focus < n)
		ui_copy(t->focus_name, (int)sizeof(t->focus_name), items[t->focus].name);
	else
		t->focus_name[0] = 0;
}

static void folder_path(char *b, int len, int k, const char *rel)
{
	snprintf(b, (size_t)len, "%s%s%s", mp_library_folder(k), rel[0] ? "/" : "", rel);
}

/* reads the shown folder again; the focus stays on its item (by name) */
static void read_folder(int animate)
{
	tab_t *t = &T[kind];
	int i, f = -1;

	if (!items && !(items = malloc(sizeof(mp_lib_item) * GAL_MAX))) {
		mp_log("ui: gallery: no memory for %d items", GAL_MAX);
		return;
	}
	/* a folder that went away: up to the nearest one still there */
	while (t->rel[0]) {
		char path[1024];
		mp_lib_item it;

		folder_path(path, (int)sizeof(path), kind, t->rel);
		if (mp_library_find(path, &it) && it.is_dir)
			break;
		{
			char *slash = strrchr(t->rel, '/');

			mp_log("ui: gallery: %s is gone - up", t->rel);
			if (slash)
				*slash = 0;
			else
				t->rel[0] = 0;
		}
	}
	total = mp_library_list(kind, t->rel, items, GAL_MAX);
	n = total < GAL_MAX ? total : GAL_MAX;
	have = 1;
	seq = ui_lib_seq();
	for (i = 0; t->focus_name[0] && i < n; i++)
		if (!strcmp(items[i].name, t->focus_name)) {
			f = i;
			break;
		}
	if (f < 0)
		f = t->focus < n ? t->focus : n - 1;
	if (f < 0)
		f = 0;
	if (f != t->focus && animate)
		ui_tween_to(&t->hl, (float)f, UI_T_FOCUS);
	t->focus = f;
	if (!animate)
		ui_tween_set(&t->hl, (float)f);
	remember_focus(t);
	if (animate)
		ui_tween_to(&t->scroll, scroll_target(t, t->scroll.to), UI_T_FOCUS + 40000);
	else
		ui_tween_set(&t->scroll, scroll_target(t, t->scroll.to));
	for (i = 0; i < n && i < GAL_MAX; i++)
		ui_spring_set(&fsp[i], i == f ? UI_FOCUS_SCALE : 1.0f);
}

static void content_change(int dir)
{
	ct0 = ui_f.now;
	cdir = dir;
}

/* a picture's card: its thumbnail's state - and when it cannot be shown, why (the library's look at its header, or
   the thumbnail's decode) */
static int picture_state(const mp_lib_item *it, ui_thumb_view *tv)
{
	memset(tv, 0, sizeof(*tv));
	if (it->probed && !it->playable) {
		ui_copy(tv->why, (int)sizeof(tv->why), it->info.reason[0] ? it->info.reason : "Bild ist beschädigt");
		tv->state = UI_PIC_FAILED;
		return tv->state;
	}
	if (!it->probed)
		return UI_PIC_NONE;
	return ui_thumb_get(it->path, it->size, it->mtime, tv);
}

/* the grid's rows in view (by the scroll's target): first .. last */
static void rows_in_view(int *first, int *last)
{
	const int r0 = (int)floorf(T[kind].scroll.to);

	*first = r0;
	*last = r0 + GRID_ROWS;               /* (the third row peeks in below the two) */
}

/* the thumbnails wanted: the focused card, the cards in view, the row below, the row above */
static void want_thumbs(void)
{
	ui_thumb_ask a[48];
	int na = 0, first, last, pass, r, c, done = 0, seen = 0;
	const int f = T[kind].focus;

	if (kind != MP_LIB_PICTURES || n <= 0) {
		ui_thumbs_want(NULL, 0);
		thumbs_done = thumbs_seen = 0;
		return;
	}
	rows_in_view(&first, &last);
	for (pass = 0; pass < 4; pass++) {
		const int ra = pass == 0 ? f / COLS : pass == 1 ? first : pass == 2 ? last + 1 : first - 1;
		const int rb = pass == 0 ? f / COLS : pass == 1 ? last : ra;

		for (r = ra; r <= rb; r++)
			for (c = 0; c < COLS; c++) {
				const int i = r * COLS + c;
				const mp_lib_item *it;

				if (i < 0 || i >= n || (pass == 0 && i != f) || (pass == 1 && i == f))
					continue;
				it = &items[i];
				if (it->is_dir || !it->probed || !it->playable || it->width <= 0 || na >= (int)(sizeof(a) / sizeof(a[0])))
					continue;
				a[na].path = it->path;
				a[na].size = it->size;
				a[na].mtime = it->mtime;
				a[na].w = it->width;
				a[na].h = it->height;
				na++;
			}
	}
	ui_thumbs_want(a, na);
	/* for the log: the picture cards in view and how many show their final face */
	for (r = first; r <= last; r++)
		for (c = 0; c < COLS; c++) {
			const int i = r * COLS + c;
			ui_thumb_view tv;
			int st;

			if (i < 0 || i >= n || items[i].is_dir)
				continue;
			seen++;
			st = picture_state(&items[i], &tv);
			done += st == UI_PIC_READY || st == UI_PIC_FAILED;
		}
	thumbs_done = done;
	thumbs_seen = seen;
}

/* ---- the screen's life -------------------------------------------------------------------------------------------- */
void scr_gallery_tab(int k)
{
	if (k >= 0 && k < MP_LIB_KINDS)
		kind = k;
}

void scr_gallery_focus(const char *name)
{
	if (name)
		ui_copy(T[kind].focus_name, (int)sizeof(T[kind].focus_name), name);
}

static void enter(int dir)
{
	(void)dir;
	leaving_back = 0;
	read_folder(0);
	ui_tween_set(&tab_x, (float)kind);
	ct0 = 0;
	mp_log("ui: gallery: %s \"%s\": %d item%s", kind == MP_LIB_VIDEO ? "videos" : kind == MP_LIB_AUDIO ? "music" :
	       "pictures", T[kind].rel, n, n == 1 ? "" : "s");
}

static void leave(int dir)
{
	leaving_back = dir < 0;
}

static void gone(void)
{
	if (leaving_back)
		ui_thumbs_release();              /* (home: every thumbnail texture goes; a screen over it keeps them) */
}

/* ---- keys ------------------------------------------------------------------------------------------------------- */
static void nudge(int d)
{
	nudge_t0 = ui_f.now;
	nudge_dir = d;
}

static void move_to(int f, int page)
{
	tab_t *t = &T[kind];

	if (f == t->focus)
		return;
	t->focus = f;
	remember_focus(t);
	ui_tween_to(&t->hl, (float)f, UI_T_FOCUS);
	ui_tween_to(&t->scroll, scroll_target(t, t->scroll.to), page ? UI_T_SCREEN : UI_T_FOCUS + 40000);
	ui_sound(MP_SND_MOVE, "gallery focus");
}

static void move(int key)
{
	const tab_t *t = &T[kind];
	int f = t->focus;

	if (n <= 0)
		return;
	if (is_grid()) {
		switch (key) {
		case MP_KEY_LEFT: f = f > 0 ? f - 1 : f; break;
		case MP_KEY_RIGHT: f = f + 1 < n ? f + 1 : f; break;
		case MP_KEY_UP: f = f >= COLS ? f - COLS : f; break;
		case MP_KEY_DOWN:
			/* down from the row above the last: the last row's item below, or its last one */
			if (f / COLS < (n - 1) / COLS)
				f = f + COLS < n ? f + COLS : n - 1;
			break;
		default: break;
		}
	} else {
		if (key == MP_KEY_UP && f > 0)
			f--;
		else if (key == MP_KEY_DOWN && f + 1 < n)
			f++;
	}
	if (f == t->focus) {
		nudge(key == MP_KEY_LEFT || key == MP_KEY_UP ? -1 : 1);
		return;
	}
	move_to(f, 0);
}

static void switch_tab(int d)
{
	const int k = kind + d;

	if (k < 0 || k >= MP_LIB_KINDS) {
		nudge(d);
		return;
	}
	kind = k;
	ui_tween_to(&tab_x, (float)k, UI_T_FOCUS);
	read_folder(0);
	content_change(d);
	ui_sound(MP_SND_MOVE, "gallery tab");
}

static void up(void)
{
	tab_t *t = &T[kind];
	char *slash;

	if (!t->rel[0]) {
		ui_sound(MP_SND_BACK, "gallery back to home");
		ui_nav_pop("back");
		return;
	}
	slash = strrchr(t->rel, '/');
	ui_copy(t->focus_name, (int)sizeof(t->focus_name), slash ? slash + 1 : t->rel);
	if (slash)
		*slash = 0;
	else
		t->rel[0] = 0;
	t->focus = 0;
	read_folder(0);
	content_change(-1);
	ui_sound(MP_SND_BACK, "gallery up");
}

static void open_music(const mp_lib_item *it)
{
	const ui_track *c = ui_music_current();
	ui_track *q;
	const char *src;
	int i, nq = 0, first = 0;

	if (ui_music_active() && c && !strcmp(c->path, it->path)) {
		ui_sound(MP_SND_SELECT, "gallery: the title playing");
		ui_nav_push(&scr_music, "ok");
		return;
	}
	if (!(q = ui_music_queue()))
		return;
	/* the queue: the folder's titles that can be played, in its order */
	for (i = 0; i < n && nq < UI_QUEUE_MAX; i++) {
		const mp_lib_item *x = &items[i];

		if (x->is_dir || !x->probed || !x->playable)
			continue;
		if (x == it)
			first = nq;
		ui_track_of(&q[nq++], x);
	}
	if (!nq)
		return;
	src = strrchr(T[kind].rel, '/');
	src = src ? src + 1 : T[kind].rel[0] ? T[kind].rel : ui_s(S_GAL_MUSIC);
	ui_sound(MP_SND_PLAY, "gallery: music");
	ui_music_start(NULL, nq, first, src);
	ui_nav_push(&scr_music, "ok");
}

static void open_focused(void)
{
	tab_t *t = &T[kind];
	const mp_lib_item *it = t->focus >= 0 && t->focus < n ? &items[t->focus] : NULL;

	if (!it)
		return;
	if (it->is_dir) {
		ui_copy(t->rel, (int)sizeof(t->rel), it->rel);
		t->focus = 0;
		t->focus_name[0] = 0;
		ui_tween_set(&t->scroll, 0.0f);
		read_folder(0);
		content_change(+1);
		ui_sound(MP_SND_SELECT, "gallery open folder");
		return;
	}
	if (kind == MP_LIB_PICTURES) {
		/* the viewer: the folder's pictures, this one first (one that cannot be shown says why there) */
		mp_library_opened(it->path);
		scr_viewer_open(items, n, t->focus);
		ui_sound(MP_SND_SELECT, "gallery: a picture");
		ui_nav_push(&scr_viewer, "ok");
		return;
	}
	if (it->probed && !it->playable) {
		char why[160];

		ui_reason(why, (int)sizeof(why), it->info.reason[0] ? it->info.reason : NULL);
		ui_sound(MP_SND_ERROR, "gallery: not playable");
		ui_toast(UI_TOAST_ERROR, why);
		return;
	}
	if (!it->probed) {                    /* (not looked at yet: a moment) */
		ui_sound(MP_SND_ERROR, "gallery: not looked at yet");
		ui_toast(UI_TOAST_INFO, ui_s(S_LOADING));
		return;
	}
	if (kind == MP_LIB_AUDIO) {
		open_music(it);
		return;
	}
	{
		ui_probe pr;

		memset(&pr, 0, sizeof(pr));
		pr.done = pr.ok = 1;
		pr.info = it->info;
		ui_sound(MP_SND_PLAY, "gallery play");
		scr_player_file(it->path, it->name, &pr);
		ui_nav_push(&scr_player, "ok");
	}
}

static void key(const ui_key *k)
{
	switch (k->key) {
	case MP_KEY_LEFT:
	case MP_KEY_RIGHT:
	case MP_KEY_UP:
	case MP_KEY_DOWN:
		move(k->key);
		break;
	case MP_KEY_L1:
	case MP_KEY_R1:
		if (!k->repeat)
			switch_tab(k->key == MP_KEY_L1 ? -1 : 1);
		break;
	case MP_KEY_OK:
		if (!k->repeat)
			open_focused();
		break;
	case MP_KEY_PLAY:
		if (!k->repeat && ui_music_active())
			ui_music_toggle("START in the gallery");
		break;
	case MP_KEY_SELECT:
		if (!k->repeat && ui_music_active()) {
			ui_sound(MP_SND_SELECT, "gallery: the music player");
			ui_nav_push(&scr_music, "select");
		}
		break;
	case MP_KEY_BACK:
		if (!k->repeat)
			up();
		break;
	default:
		break;
	}
}

static void update(void)
{
	int i;
	const tab_t *t = &T[kind];
	int first, last;

	if (!have || seq != ui_lib_seq())
		read_folder(1);
	/* the visible tiles' focus springs (those out of view rest where they are) */
	first = (int)floorf(ui_tween_get(&t->scroll)) * (is_grid() ? COLS : 1) - COLS;
	last = first + (GRID_ROWS + 3) * COLS + LIST_ROWS;
	for (i = first < 0 ? 0 : first; i < n && i <= last; i++)
		ui_spring_step(&fsp[i], i == t->focus ? UI_FOCUS_SCALE : 1.0f, ui_f.dt);
	want_thumbs();
}

/* ---- drawing ------------------------------------------------------------------------------------------------------- */
static void upper(char *s)
{
	for (; *s; s++)
		if (*s >= 'a' && *s <= 'z')
			*s = (char)(*s - 32);
}

static void ext_of(char *b, int len, const char *name)
{
	const char *dot = strrchr(name, '.');

	ui_copy(b, len, dot && dot[1] ? dot + 1 : "");
	upper(b);
}

/* a picture's format: the library's look at its header, else from its name ("JPEG" for .jpg) */
static void picture_format(char *b, int len, const mp_lib_item *it)
{
	if (it->probed && it->info.format[0]) {
		ui_copy(b, len, it->info.format);
		return;
	}
	ext_of(b, len, it->name);
	if (!strcmp(b, "JPG") || !strcmp(b, "JPE"))
		ui_copy(b, len, "JPEG");
}

/* a video's quality: "4K60", "1440p60", "1080p", ... */
static void quality(char *b, int len, const mp_probe_info *in)
{
	const double fps = in->fps_num > 0 && in->fps_den > 0 ? (double)in->fps_num / in->fps_den : 0.0;
	const int h = in->height < in->width ? in->height : in->width;
	char f[16] = "";

	if (in->width <= 0 || in->height <= 0) {
		b[0] = 0;
		return;
	}
	if (fps >= 47.0)
		snprintf(f, sizeof(f), "%d", (int)(fps + 0.5));
	if (h >= 2000)
		snprintf(b, (size_t)len, "4K%s", f);
	else if (h >= 1400)
		snprintf(b, (size_t)len, "1440p%s", f);
	else if (h >= 1000)
		snprintf(b, (size_t)len, "1080p%s", f);
	else if (h >= 700)
		snprintf(b, (size_t)len, "720p%s", f);
	else
		snprintf(b, (size_t)len, "%dp%s", h, f);
}

static void draw_tabs(void)
{
	const float hx = ui_tween_get(&tab_x);
	float x = UI_SAFE_X, xs[MP_LIB_KINDS + 1], ws[MP_LIB_KINDS];
	char lab[MP_LIB_KINDS][48], cnt[MP_LIB_KINDS][16];
	int k;

	/* the widths first: the highlight slides between the tabs */
	for (k = 0; k < MP_LIB_KINDS; k++) {
		const mp_lib_stats *st = ui_lib_stats(k);

		snprintf(lab[k], sizeof(lab[k]), "%s", ui_s(kind_name[k]));
		if (st->scanning)
			snprintf(cnt[k], sizeof(cnt[k]), "\xE2\x80\xA6");
		else
			snprintf(cnt[k], sizeof(cnt[k]), "%d", st->files);
		ws[k] = 28.0f + 40.0f + 14.0f + ui_text_w(UI_TY_BODY, lab[k]) + 14.0f + ui_chip_s(0, 0, cnt[k], 0, 0, 0) + 22.0f;
		xs[k] = x;
		x += ws[k] + 12.0f;
	}
	xs[MP_LIB_KINDS] = x;
	{
		const int a = (int)floorf(hx), b = a + 1 < MP_LIB_KINDS ? a + 1 : a;
		const float f = hx - (float)a, hxx = ui_lerp(xs[a], xs[b], f), hw = ui_lerp(ws[a], ws[b], f);

		ui_soft(hxx, TAB_Y + 6.0f, hw, TAB_H, TAB_H * 0.5f, 24.0f, 0x00000059u);
		ui_fill_v(hxx, TAB_Y, hw, TAB_H, TAB_H * 0.5f, ui_alpha(UI_TEAL, 0.30f), ui_alpha(UI_VIOLET, 0.34f));
		ui_stroke(hxx, TAB_Y, hw, TAB_H, TAB_H * 0.5f, UI_LINE_W, 0xFFFFFF29u);
	}
	for (k = 0; k < MP_LIB_KINDS; k++) {
		const float on = 1.0f - ui_clampf(fabsf(hx - (float)k), 0.0f, 1.0f);
		const uint32_t c = ui_mix(UI_TEXT2, UI_TEXT, on);
		const mp_lib_stats *st = ui_lib_stats(k);
		float tx = xs[k] + 28.0f;

		ui_icon_mid(kind_icon[k], tx + 20.0f, TAB_Y + TAB_H * 0.5f, 40.0f, c);
		tx += 40.0f + 14.0f;
		tx += ui_text_mid(UI_TY_BODY, tx, TAB_Y + TAB_H * 0.5f, 0.0f, MP_ALIGN_LEFT, c, lab[k]) + 14.0f;
		ui_chip_s(tx, TAB_Y + TAB_H * 0.5f, cnt[k], st->new_files > 0 ? ui_alpha(UI_TEAL, 0.30f + 0.2f * on) :
		          ui_alpha(0xFFFFFFFFu, 0.08f + 0.06f * on), c, 1);
		if (st->new_files > 0)                /* a dot: something new in there */
			ui_circle(xs[k] + ws[k] - 14.0f, TAB_Y + 14.0f, 6.0f, 0.0f, ui_accent_at(0.2f));
	}
	/* the shoulder keys at the ends of the row */
	ui_pad_key(MP_KEY_L1, x + 12.0f, TAB_Y + TAB_H * 0.5f, 34.0f, UI_MUTED, 1);
	ui_pad_key(MP_KEY_R1, x + 12.0f + ui_pad_key(MP_KEY_L1, 0, 0, 34.0f, 0, 0) + 8.0f, TAB_Y + TAB_H * 0.5f, 34.0f,
	           UI_MUTED, 1);
}

/* where one is: "Videos › Serien › Staffel 1", and on the right the folder's figures */
static void draw_crumbs(void)
{
	const tab_t *t = &T[kind];
	const mp_lib_stats *st = ui_lib_stats(kind);
	float x = UI_SAFE_X, maxx = UI_SAFE_R - 520.0f;
	char seg[MP_NAME_MAX], fig[128];
	const char *s = t->rel;
	int depth = 0;

	x += ui_text_mid(UI_TY_BODY, x, CRUMB_Y, 0.0f, MP_ALIGN_LEFT, t->rel[0] ? UI_TEXT2 : UI_TEXT, ui_s(kind_name[kind]));
	while (*s && x < maxx) {
		const char *e = strchr(s, '/');
		const int len = e ? (int)(e - s) : (int)strlen(s);

		snprintf(seg, sizeof(seg), "%.*s", len, s);
		ui_glyph(UI_G_CHEV_R, x + 22.0f, CRUMB_Y, 24.0f, UI_MUTED);
		x += 44.0f;
		x += ui_text_mid(UI_TY_BODY, x, CRUMB_Y, maxx - x, MP_ALIGN_LEFT, e ? UI_TEXT2 : UI_TEXT, seg);
		s = e ? e + 1 : s + len;
		depth++;
	}
	/* the figures: this folder's at its own level, the kind's at the top */
	if (!t->rel[0]) {
		char a[48], b[32];

		ui_fmt_count(a, (int)sizeof(a), kind, st->files);
		ui_fmt_size(b, (int)sizeof(b), st->bytes);
		snprintf(fig, sizeof(fig), ui_s(S_ALL_FMT), a, b);
		if (st->scanning)
			snprintf(fig, sizeof(fig), "%s", ui_s(S_GAL_SCANNING));
	} else {
		int files = 0, i;
		int64_t bytes = 0;
		char a[48], b[32];

		for (i = 0; i < n; i++)
			if (items[i].is_dir) {
				files += items[i].files;
				bytes += items[i].size;
			} else {
				files++;
				bytes += items[i].size;
			}
		snprintf(a, sizeof(a), "%s", ui_s(files == 1 ? S_FILES_1 : S_FILES_FMT));
		if (files != 1)
			snprintf(a, sizeof(a), ui_s(S_FILES_FMT), files);
		ui_fmt_size(b, (int)sizeof(b), bytes);
		snprintf(fig, sizeof(fig), ui_s(S_ALL_FMT), a, b);
	}
	ui_text_mid(UI_TY_CAPTION, UI_SAFE_R, CRUMB_Y, 480.0f, MP_ALIGN_RIGHT, UI_MUTED, fig);
	(void)depth;
}

/* behind a folder's tile: two sheets peeking out above it - an album (drawn before the tile's shadow and focus) */
static void tile_back(const mp_lib_item *it, float x, float y, float w, float s)
{
	uint32_t top, bottom;

	if (!it->is_dir)
		return;
	ui_tint(it->name, 0, &top, &bottom);
	ui_fill(x + 30.0f * s, y - 16.0f * s, w - 60.0f * s, 28.0f * s, 12.0f * s, ui_alpha(ui_mix(0x26314BFFu, top, 0.30f), 0.55f));
	ui_fill(x + 15.0f * s, y - 8.0f * s, w - 30.0f * s, 28.0f * s, 16.0f * s, ui_alpha(ui_mix(0x26314BFFu, top, 0.40f), 0.85f));
}

/* a tile's picture: the file's tint, its sign, its length, "NEU" */
static void tile_face(const mp_lib_item *it, float x, float y, float w, float h, float s, float f)
{
	uint32_t top, bottom;
	const int bad = it->probed && !it->playable && !it->is_dir;
	const float r = 20.0f * s;

	if (it->is_dir) {
		ui_tint(it->name, 0, &top, &bottom);
		ui_fill_v(x, y, w, h, r, ui_mix(0x222C45FFu, top, 0.45f), ui_mix(0x141C30FFu, bottom, 0.45f));
		ui_fill_v(x, y, w, h * 0.55f, r, 0xFFFFFF0Du, 0xFFFFFF00u);
		ui_icon_mid(MP_ICON_FOLDER, x + w * 0.5f, y + h * 0.5f - 6.0f * s, 104.0f * s, ui_mix(UI_TEXT2, UI_TEXT, f));
		{
			char c[16];

			snprintf(c, sizeof(c), "%d", it->files);
			ui_chip_s(x + w - 16.0f * s - ui_chip_s(0, 0, c, 0, 0, 0), y + h - 26.0f * s, c, 0x0000008Cu, UI_TEXT, 1);
		}
	} else {
		ui_tint(it->name, 0, &top, &bottom);
		ui_fill_v(x, y, w, h, r, bad ? 0x161D2EFFu : top, bad ? 0x111726FFu : bottom);
		/* a soft light in the upper part: depth without a picture */
		ui_fill_v(x, y, w, h * 0.55f, r, 0xFFFFFF0Du, 0xFFFFFF00u);
		if (kind == MP_LIB_VIDEO) {
			const float cr = 34.0f * s;

			ui_circle(x + w * 0.5f, y + h * 0.5f, cr, 0.0f, bad ? 0x0000004Du : 0x00000066u);
			ui_stroke(x + w * 0.5f - cr, y + h * 0.5f - cr, 2.0f * cr, 2.0f * cr, cr, 2.0f, 0xFFFFFF26u);
			ui_icon_mid(bad ? MP_ICON_WARNING : MP_ICON_PLAY, x + w * 0.5f + (bad ? 0.0f : 3.0f * s), y + h * 0.5f,
			            (bad ? 36.0f : 34.0f) * s, bad ? UI_WARNING : 0xFFFFFFE6u);
		} else {
			/* the picture's thumbnail (cut to the card, its corners rounded) fading in over its sign; a picture
			   that cannot be shown: the warning sign */
			ui_thumb_view tv;
			const int st = picture_state(it, &tv);

			if (st == UI_PIC_FAILED) {
				char head[160], max[48], line[96];
				/* a picture too large: the largest of its kind that shows, under the sign (TEE, 3 Dec: "darunter soll
				   direkt stehen wie groß es maximal sein darf"; the caption below keeps "Bild zu groß") */
				const int has_max = ui_reason_max(head, (int)sizeof(head), max, (int)sizeof(max), tv.why);

				ui_fill_v(x, y, w, h, r, 0x161D2EFFu, 0x111726FFu);
				ui_icon_mid(MP_ICON_WARNING, x + w * 0.5f, y + h * 0.5f - (has_max ? 20.0f * s : 0.0f), 56.0f * s,
				            ui_alpha(UI_WARNING, 0.85f));
				if (has_max) {
					snprintf(line, sizeof(line), ui_s(S_PIC_MAX_FMT), max);
					ui_text_mid_sized(MP_FONT_REGULAR, 22.0f * s, 0.0f, x + w * 0.5f, y + h * 0.5f + 34.0f * s,
					                  w - 24.0f * s, MP_ALIGN_CENTER, ui_mix(UI_MUTED, UI_TEXT2, f), line);
				}
			} else {
				if (st != UI_PIC_READY || tv.fade < 1.0f)
					ui_icon_mid(MP_ICON_PICTURE, x + w * 0.5f, y + h * 0.5f, 72.0f * s,
					            ui_alpha(0xFFFFFFC7u, st == UI_PIC_READY ? 1.0f - tv.fade : 1.0f));
				if (st == UI_PIC_READY) {
					/* (a picture's transparent parts show the card's ground) */
					ui_fill(x, y, w, h, r, ui_alpha(0x1B2338FFu, tv.fade));
					ui_image(tv.tex, x, y, w, h, 0.0f, 0.0f, 1.0f, 1.0f, ui_alpha(0xFFFFFFFFu, tv.fade));
				}
			}
		}
		/* the length (videos), the format (pictures) in the lower right corner */
		{
			char b[32];

			b[0] = 0;
			if (kind == MP_LIB_VIDEO && it->probed && it->info.duration_us > 0)
				ui_fmt_time(b, (int)sizeof(b), it->info.duration_us);
			if (b[0]) {
				const float bw = ui_text_w_sized(MP_FONT_BOLD, 20.0f * s, 0.6f, b) + 20.0f * s, bh = 30.0f * s;

				ui_fill(x + w - bw - 12.0f * s, y + h - bh - 12.0f * s, bw, bh, 8.0f * s, 0x000000A6u);
				ui_text_mid_sized(MP_FONT_BOLD, 20.0f * s, 0.6f, x + w - bw - 2.0f * s, y + h - bh * 0.5f - 12.0f * s,
				                  0.0f, MP_ALIGN_LEFT, UI_TEXT, b);
			}
		}
	}
	if (it->is_new)
		ui_badge_new(x + 12.0f * s, y + 12.0f * s + 16.0f, 1.0f);
}

/* the caption: the name, then the chips (format, codec, quality / size) or why the file cannot be played */
static void tile_caption(const mp_lib_item *it, float x, float y, float w, float f)
{
	const uint32_t tc = ui_mix(UI_TEXT2, UI_TEXT, f);
	char shown[MP_NAME_MAX];

	if (it->is_dir)
		ui_copy(shown, (int)sizeof(shown), it->name);
	else
		ui_strip_ext(shown, (int)sizeof(shown), it->name);
	ui_text_mid(UI_TY_BODY, x + 4.0f, y + 26.0f, w - 8.0f, MP_ALIGN_LEFT, tc, shown);
	y += 66.0f;
	if (it->is_dir) {
		char a[48], b[32], c[96];

		ui_fmt_count(a, (int)sizeof(a), kind, it->files);
		ui_fmt_size(b, (int)sizeof(b), it->size);
		snprintf(c, sizeof(c), ui_s(S_ALL_FMT), a, b);
		ui_text_mid(UI_TY_CAPTION, x + 4.0f, y, w - 8.0f, MP_ALIGN_LEFT, ui_mix(UI_MUTED, UI_TEXT2, f), c);
		return;
	}
	if (!it->probed && kind != MP_LIB_PICTURES) {   /* (pictures: their format from the name until looked at) */
		ui_text_mid(UI_TY_CAPTION, x + 4.0f, y, w - 8.0f, MP_ALIGN_LEFT, UI_MUTED, ui_s(S_LOADING));
		return;
	}
	{
		ui_thumb_view tv;
		const int bad = kind == MP_LIB_VIDEO ? !it->playable :
		                kind == MP_LIB_PICTURES && picture_state(it, &tv) == UI_PIC_FAILED;

		if (bad) {
			char why[160];

			if (kind == MP_LIB_VIDEO)
				ui_reason(why, (int)sizeof(why), it->info.reason[0] ? it->info.reason : NULL);
			else {
				char *paren, max[48];

				/* (the reason without the largest size - the tile shows that under its sign; too long for the card:
				   without its parenthesis - "Bild zu groß (9000 × 9000)" -> "Bild zu groß"; the viewer shows it
				   whole) */
				ui_reason_max(why, (int)sizeof(why), max, (int)sizeof(max), tv.why);
				if (ui_text_w(UI_TY_CAPTION, why) > w - 42.0f && (paren = strstr(why, " (")) != NULL && paren > why)
					*paren = 0;
			}
			ui_icon_mid(MP_ICON_WARNING, x + 16.0f, y, 28.0f, ui_alpha(UI_WARNING, 0.6f + 0.4f * f));
			ui_text_mid(UI_TY_CAPTION, x + 38.0f, y, w - 42.0f, MP_ALIGN_LEFT, ui_mix(UI_MUTED, UI_TEXT2, f), why);
			return;
		}
	}
	{
		const char *c[4];
		char fmt[24], vc[40], q[40], sz[32];
		float cx = x + 2.0f;
		int nc = 0, i;

		if (kind == MP_LIB_VIDEO) {
			ui_copy(fmt, (int)sizeof(fmt), it->info.format);
			upper(fmt);
			if (!fmt[0])
				ext_of(fmt, (int)sizeof(fmt), it->name);
			c[nc++] = fmt;
			ui_copy(vc, (int)sizeof(vc), it->info.vcodec);
			upper(vc);
			if (vc[0] && strcmp(vc, fmt))
				c[nc++] = vc;
			quality(q, (int)sizeof(q), &it->info);
			if (q[0])
				c[nc++] = q;
		} else {
			picture_format(fmt, (int)sizeof(fmt), it);
			c[nc++] = fmt;
			if (it->width > 0 && it->height > 0) {
				snprintf(q, sizeof(q), "%d \xC3\x97 %d", it->width, it->height);
				c[nc++] = q;
			}
			ui_fmt_size(sz, (int)sizeof(sz), it->size);
			upper(sz);
			c[nc++] = sz;
		}
		for (i = 0; i < nc; i++) {
			const float cw = ui_chip_s(0, 0, c[i], 0, 0, 0);

			if (cx + cw > x + w)
				break;
			ui_chip_s(cx, y, c[i], i == 0 ? ui_alpha(UI_TEAL, 0.16f + 0.14f * f) : ui_alpha(0xFFFFFFFFu, 0.07f + 0.05f * f),
			          ui_mix(UI_TEXT2, UI_TEXT, f), 1);
			cx += cw + 8.0f;
		}
	}
}

static float content_alpha(float *dx)
{
	if (!ct0) {
		*dx = 0.0f;
		return 1.0f;
	}
	{
		const float p = ui_phase(ct0, T_CONTENT), e = ui_ease_out_cubic(p);

		*dx = (float)cdir * UI_SLIDE * (1.0f - e);
		return ui_smoothstep(0.0f, 0.8f, p);
	}
}

/* a grid row's presence by its top y: a sliver at the lower edge stays away (it would read as a glitch), a row
   leaving at the top fades as it goes */
static float row_fade(float y)
{
	const float bottom = ui_smoothstep(VIEW_B - 24.0f, VIEW_B - 110.0f, y);
	const float top = ui_smoothstep(GRID_Y - PITCH_Y * 0.75f, GRID_Y - 20.0f, y);

	return bottom < top ? bottom : top;
}

static void draw_grid(void)
{
	const tab_t *t = &T[kind];
	const float sc = ui_tween_get(&t->scroll);
	int r, c, row0;
	float dx, a = content_alpha(&dx), nudge_x = 0.0f;

	if (nudge_t0 && ui_f.now - nudge_t0 < 260000) {
		const float p = (float)(ui_f.now - nudge_t0) / 260000.0f;

		nudge_x = (float)nudge_dir * 10.0f * sinf(3.14159265f * p) * (1.0f - p);
	}
	ui_f.tx += dx;
	ui_alpha_push(a);
	ui_clip_push(UI_SAFE_X - 40.0f, GRID_Y - 26.0f, UI_SAFE_R - UI_SAFE_X + 80.0f, VIEW_B - GRID_Y + 26.0f);
	row0 = (int)floorf(sc);
	/* the unfocused first, the focused last (its glow over its neighbours) */
	for (r = row0; r <= row0 + GRID_ROWS + 1; r++)
		for (c = 0; c < COLS; c++) {
			const int i = r * COLS + c;
			float x, y, s, f, w, h, fade;

			if (i >= n || i == t->focus)
				continue;
			y = GRID_Y + ((float)r - sc) * PITCH_Y;
			fade = row_fade(y);
			if (fade <= 0.004f)
				continue;
			s = fsp[i].x;
			f = ui_clampf((s - 1.0f) / (UI_FOCUS_SCALE - 1.0f), 0.0f, 1.0f);
			x = UI_SAFE_X + (float)c * (TILE_W + GAP_X);
			w = TILE_W * s;
			h = TILE_H * s;
			ui_alpha_push(fade);
			tile_back(&items[i], x + (TILE_W - w) * 0.5f, y + (TILE_H - h) * 0.5f, w, s);
			ui_soft(x + 8.0f, y + 12.0f, TILE_W - 16.0f, TILE_H, 20.0f, 32.0f, 0x00000066u);
			tile_face(&items[i], x + (TILE_W - w) * 0.5f, y + (TILE_H - h) * 0.5f, w, h, s, f);
			tile_caption(&items[i], x, y + TILE_H + 8.0f, TILE_W, f);
			ui_alpha_pop();
		}
	if (t->focus >= 0 && t->focus < n) {
		const int i = t->focus, rr = i / COLS, cc = i % COLS;
		const float s = fsp[i].x, f = ui_clampf((s - 1.0f) / (UI_FOCUS_SCALE - 1.0f), 0.0f, 1.0f);
		const float x = UI_SAFE_X + (float)cc * (TILE_W + GAP_X) + nudge_x, y = GRID_Y + ((float)rr - sc) * PITCH_Y;
		const float w = TILE_W * s, h = TILE_H * s, tx = x + (TILE_W - w) * 0.5f, ty = y + (TILE_H - h) * 0.5f;

		/* the focus: the card's glow and accent ring around the tile, as the home screen's cards */
		ui_alpha_push(row_fade(y));
		tile_back(&items[i], tx, ty - 6.0f * f, w, s);
		ui_soft(tx + 8.0f, ty + 16.0f, w - 16.0f, h, 22.0f, 40.0f, 0x00000080u);
		ui_soft(tx - 2.0f, ty - 6.0f, w + 4.0f, h + 4.0f, 24.0f, UI_FOCUS_GLOW, ui_alpha(UI_TEAL, 0.38f * f));
		ui_soft(tx - 2.0f, ty + 2.0f, w + 4.0f, h + 4.0f, 24.0f, UI_FOCUS_GLOW, ui_alpha(UI_VIOLET, 0.38f * f));
		ui_fill_v(tx - 5.0f, ty - 5.0f, w + 10.0f, h + 10.0f, 25.0f, ui_alpha(UI_TEAL, f), ui_alpha(UI_VIOLET, f));
		ui_fill(tx - 1.0f, ty - 1.0f, w + 2.0f, h + 2.0f, 21.0f, 0x0B1020FFu);
		tile_face(&items[i], tx, ty, w, h, s, f);
		tile_caption(&items[i], x, y + TILE_H + 8.0f + (h - TILE_H) * 0.5f, TILE_W, f);
		ui_alpha_pop();
	}
	ui_clip_pop();
	/* there is more: a thin bar on the right */
	if (rows_of(n) > GRID_ROWS) {
		const float vh = VIEW_B - GRID_Y - 20.0f, th = ui_clampf(vh * (float)GRID_ROWS / (float)rows_of(n), 28.0f, vh);
		const float ty = GRID_Y + (vh - th) * sc / (float)(rows_of(n) - GRID_ROWS);

		ui_fill(UI_SAFE_R + 24.0f, GRID_Y, 4.0f, vh, 2.0f, 0xFFFFFF0Fu);
		ui_fill(UI_SAFE_R + 24.0f, ty, 4.0f, th, 2.0f, 0xFFFFFF40u);
	}
	ui_alpha_pop();
	ui_f.tx -= dx;
}

/* the music list's rows */
static void draw_row(const mp_lib_item *it, float y, float f, int playing)
{
	const float x = UI_SAFE_X, w = UI_SAFE_R - UI_SAFE_X, cy = y + UI_ROW_H * 0.5f;
	const int bad = it->probed && !it->playable && !it->is_dir;
	const uint32_t tc = bad ? ui_mix(UI_MUTED, UI_TEXT2, f) : ui_mix(UI_TEXT2, UI_TEXT, f);
	char title[MP_NAME_MAX], sub[160];
	float right = x + w - 28.0f, tx = x + 24.0f + 64.0f + 24.0f;

	ui_alpha_push(bad ? 0.75f : 1.0f);
	if (it->is_dir) {
		uint32_t top, bottom;

		ui_tint(it->name, 1, &top, &bottom);
		ui_fill_v(x + 24.0f, y + 12.0f, 64.0f, 64.0f, 14.0f, ui_mix(0x1B2540FFu, top, 0.45f), ui_mix(0x141C30FFu, bottom, 0.45f));
		ui_icon_mid(MP_ICON_FOLDER, x + 56.0f, y + 44.0f, 40.0f, UI_TEXT);
		ui_copy(title, (int)sizeof(title), it->name);
		ui_fmt_count(sub, (int)sizeof(sub), MP_LIB_AUDIO, it->files);
	} else {
		const char *tt = it->probed && it->info.title[0] ? it->info.title : NULL;

		if (tt)
			ui_copy(title, (int)sizeof(title), tt);
		else
			ui_strip_ext(title, (int)sizeof(title), it->name);
		ui_cover(x + 24.0f, y + 12.0f, 64.0f, 14.0f, title, bad ? 0.45f : 1.0f);
		if (playing) {                       /* the title playing: its cover dances */
			int b;

			ui_fill(x + 24.0f, y + 12.0f, 64.0f, 64.0f, 14.0f, 0x000000A6u);
			for (b = 0; b < 3; b++) {
				const float t = (float)(ui_f.now % 4000000) / 1e6f;
				const float k = ui_music_paused() ? 0.3f : 0.35f + 0.65f * (0.5f + 0.5f * sinf(t * (6.0f + (float)b * 1.3f) +
				                                                                          (float)b * 1.7f));

				ui_fill(x + 24.0f + 18.0f + (float)b * 11.0f, y + 12.0f + 50.0f - 30.0f * k, 7.0f, 30.0f * k, 3.5f,
				        ui_accent_at(0.15f + 0.35f * (float)b));
			}
		}
		if (bad) {
			ui_reason(sub, (int)sizeof(sub), it->info.reason[0] ? it->info.reason : NULL);
		} else if (it->probed && it->info.artist[0])
			ui_copy(sub, (int)sizeof(sub), it->info.artist);
		else
			ui_copy(sub, (int)sizeof(sub), it->probed ? ui_s(S_UNKNOWN_ARTIST) : ui_s(S_LOADING));
	}
	/* the right: the length, the codec, "NEU" */
	if (!it->is_dir && it->probed && it->info.duration_us > 0) {
		char d[32];

		ui_fmt_time(d, (int)sizeof(d), it->info.duration_us);
		right -= ui_text_mid(UI_TY_BODY, right, cy, 0.0f, MP_ALIGN_RIGHT, ui_mix(UI_MUTED, UI_TEXT2, f), d) + 28.0f;
	}
	if (!it->is_dir && it->probed && it->info.acodec[0] && !bad) {
		char c[40];
		float cw;

		ui_copy(c, (int)sizeof(c), it->info.acodec);
		upper(c);
		cw = ui_chip_s(0, 0, c, 0, 0, 0);
		ui_chip_s(right - cw, cy, c, ui_alpha(0xFFFFFFFFu, 0.07f + 0.05f * f), ui_mix(UI_TEXT2, UI_TEXT, f), 1);
		right -= cw + 20.0f;
	}
	if (it->is_new) {
		const float bw = ui_badge_new(0, 0, 0.0f);

		ui_badge_new(right - bw, cy, 1.0f);
		right -= bw + 20.0f;
	}
	/* the album in its own column */
	if (!it->is_dir && it->probed && it->info.album[0] && !bad && right > x + 1180.0f)
		ui_text_mid(UI_TY_CAPTION, x + 980.0f, cy, right - (x + 980.0f) - 24.0f, MP_ALIGN_LEFT,
		            ui_mix(UI_MUTED, UI_TEXT2, f), it->info.album);
	ui_text_mid(UI_TY_BODY, tx, cy - 16.0f, (right < x + 960.0f ? right : x + 940.0f) - tx, MP_ALIGN_LEFT, tc, title);
	ui_text_mid(UI_TY_CAPTION, tx, cy + 20.0f, (right < x + 960.0f ? right : x + 940.0f) - tx, MP_ALIGN_LEFT,
	            bad ? ui_alpha(UI_WARNING, 0.85f) : ui_mix(UI_MUTED, UI_TEXT2, f), sub);
	ui_alpha_pop();
}

static void draw_list(void)
{
	const tab_t *t = &T[kind];
	const float sc = ui_tween_get(&t->scroll), hl = ui_tween_get(&t->hl);
	const ui_track *playing = ui_music_active() ? ui_music_current() : NULL;
	float dx, a = content_alpha(&dx), nudge_y = 0.0f;
	int r;

	if (nudge_t0 && ui_f.now - nudge_t0 < 260000) {
		const float p = (float)(ui_f.now - nudge_t0) / 260000.0f;

		nudge_y = (float)nudge_dir * 10.0f * sinf(3.14159265f * p) * (1.0f - p);
	}
	ui_f.tx += dx;
	ui_alpha_push(a);
	ui_clip_push(UI_SAFE_X - 24.0f, GRID_Y - 8.0f, UI_SAFE_R - UI_SAFE_X + 48.0f, VIEW_B - GRID_Y + 8.0f);
	ui_row_focus(UI_SAFE_X, GRID_Y + (hl - sc) * UI_ROW_PITCH + nudge_y, UI_SAFE_R - UI_SAFE_X, UI_ROW_H, 1.0f);
	for (r = (int)floorf(sc); r <= (int)ceilf(sc) + LIST_ROWS && r < n; r++) {
		const float y = GRID_Y + ((float)r - sc) * UI_ROW_PITCH + (r == t->focus ? nudge_y : 0.0f);
		const float f = ui_clampf(1.0f - fabsf((float)r - hl), 0.0f, 1.0f);
		const float fade = ui_clampf((VIEW_B - y) / (UI_ROW_H * 0.7f), 0.0f, 1.0f);

		if (r < 0 || fade <= 0.004f)
			continue;
		ui_alpha_push(fade);
		draw_row(&items[r], y, f, playing && !items[r].is_dir && !strcmp(playing->path, items[r].path));
		ui_alpha_pop();
	}
	ui_clip_pop();
	if (n > LIST_ROWS) {
		const float vh = LIST_ROWS * UI_ROW_PITCH - UI_ROW_GAP, th = ui_clampf(vh * (float)LIST_ROWS / (float)n, 28.0f, vh);
		const float ty = GRID_Y + (vh - th) * sc / (float)(n - LIST_ROWS);

		ui_fill(UI_SAFE_R + 24.0f, GRID_Y, 4.0f, vh, 2.0f, 0xFFFFFF0Fu);
		ui_fill(UI_SAFE_R + 24.0f, ty, 4.0f, th, 2.0f, 0xFFFFFF40u);
	}
	ui_alpha_pop();
	ui_f.tx -= dx;
}

static void draw_empty(void)
{
	const tab_t *t = &T[kind];
	const mp_lib_stats *st = ui_lib_stats(kind);
	const float cx = UI_W * 0.5f, cy = 560.0f;
	float dx, a = content_alpha(&dx);
	char hint[512];

	ui_f.tx += dx;
	ui_alpha_push(a);
	if (st->scanning && !t->rel[0]) {
		ui_spinner(cx, cy - 40.0f, 30.0f, 0x141C30FFu);
		ui_text_mid(UI_TY_BODY, cx, cy + 80.0f, 1200.0f, MP_ALIGN_CENTER, UI_TEXT2, ui_s(S_GAL_SCANNING));
	} else {
		ui_circle(cx, cy - 56.0f, 92.0f, 0.0f, 0xFFFFFF0Au);
		ui_stroke(cx - 92.0f, cy - 148.0f, 184.0f, 184.0f, 92.0f, 2.0f, 0xFFFFFF0Fu);
		ui_icon_mid(t->rel[0] ? MP_ICON_FOLDER : kind_icon[kind], cx, cy - 56.0f, 104.0f, UI_TEXT2);
		ui_text_mid(UI_TY_HEADING, cx, cy + 100.0f, 1400.0f, MP_ALIGN_CENTER, UI_TEXT,
		            ui_s(t->rel[0] ? S_EMPTY : empty_title[kind]));
		if (t->rel[0])
			snprintf(hint, sizeof(hint), "%s", ui_s(S_EMPTY_FOLDER_SUB));
		else
			snprintf(hint, sizeof(hint), ui_s(S_EMPTY_HINT_FMT), mp_library_folder(kind));
		ui_text_mid(UI_TY_BODY, cx, cy + 160.0f, 1500.0f, MP_ALIGN_CENTER, UI_TEXT2, hint);
	}
	ui_alpha_pop();
	ui_f.tx -= dx;
}

static void draw(void)
{
	ui_hint h[4];
	int nh = 0;
	const int music = ui_music_active();
	const float hint_cy = music ? UI_MINIBAR_CY : UI_SAFE_B - 20.0f;

	ui_header(ui_s(S_GALLERY));
	draw_tabs();
	draw_crumbs();
	if (n <= 0)
		draw_empty();
	else if (is_grid())
		draw_grid();
	else
		draw_list();
	if (total > n) {
		char b[96];

		snprintf(b, sizeof(b), ui_s(S_MORE_ITEMS_FMT), total - n);
		ui_text_mid(UI_TY_CAPTION, UI_W * 0.5f, VIEW_B - 4.0f, 0.0f, MP_ALIGN_CENTER, UI_MUTED, b);
	}
	if (music)
		ui_minibar(UI_SAFE_X, UI_MINIBAR_CY - UI_MINIBAR_H * 0.5f, UI_MINIBAR_W, 0.0f, 1.0f);
	if (n > 0) {
		const mp_lib_item *it = &items[T[kind].focus < n ? T[kind].focus : 0];

		h[nh].key = MP_KEY_OK;
		h[nh++].label = ui_s(it->is_dir ? S_OPEN : S_PLAY);
		if (kind == MP_LIB_PICTURES && !it->is_dir)
			h[nh - 1].label = ui_s(S_VIEW);
	}
	h[nh].key = UI_HINT_L1R1;
	h[nh++].label = ui_s(S_TABS);
	if (music) {
		h[nh].key = MP_KEY_SELECT;
		h[nh++].label = ui_s(S_MUSIC);
	}
	h[nh].key = MP_KEY_BACK;
	h[nh++].label = ui_s(S_BACK);
	ui_hints(h, nh, UI_SAFE_R, hint_cy, 1.0f);
}

static void state(char *b, int len)
{
	static const char *const kn[MP_LIB_KINDS] = { "videos", "music", "pictures" };
	const tab_t *t = &T[kind];

	if (n <= 0) {
		snprintf(b, (size_t)len, "tab=%s folder=\"%s\" %s", kn[kind], t->rel, ui_lib_stats(kind)->scanning ? "looking" :
		         "empty");
		return;
	}
	{
		const mp_lib_item *it = &items[t->focus];
		char what[160];

		if (it->is_dir)
			snprintf(what, sizeof(what), "folder %d files%s", it->files, it->is_new ? " new" : "");
		else if (kind == MP_LIB_PICTURES) {
			/* picture[ new] FORMAT [WxH] probing | thumb | loading | broken "reason" */
			char fmt[24], dim[32];
			ui_thumb_view tv;
			const int st = picture_state(it, &tv);

			picture_format(fmt, (int)sizeof(fmt), it);
			dim[0] = 0;
			if (it->probed && it->width > 0 && it->height > 0)
				snprintf(dim, sizeof(dim), " %dx%d", it->width, it->height);
			if (st == UI_PIC_FAILED)
				snprintf(what, sizeof(what), "picture%s %s%s broken \"%.96s\"", it->is_new ? " new" : "", fmt, dim,
				         tv.why);
			else
				snprintf(what, sizeof(what), "picture%s %s%s %s", it->is_new ? " new" : "", fmt, dim,
				         !it->probed ? "probing" : st == UI_PIC_READY ? "thumb" : "loading");
		} else if (!it->probed)
			snprintf(what, sizeof(what), "probing");
		else
			snprintf(what, sizeof(what), "%s%s %s%s%s", it->playable ? "playable" : "not playable",
			         it->is_new ? " new" : "", it->info.format, kind == MP_LIB_PICTURES ? "" : " ",
			         kind == MP_LIB_AUDIO ? it->info.acodec : kind == MP_LIB_VIDEO ? it->info.vcodec : "");
		char th[32] = "";

		if (kind == MP_LIB_PICTURES && thumbs_seen > 0)
			snprintf(th, sizeof(th), " thumbs=%d/%d", thumbs_done, thumbs_seen);
		snprintf(b, (size_t)len, "tab=%s folder=\"%s\" focus=\"%s\" (%d/%d) %s%s%s", kn[kind], t->rel, it->name,
		         t->focus + 1, n, what, th, ui_music_active() ? " music" : "");
	}
}

int scr_gallery_peek(int *k, char *rel, int rlen, char *focus, int flen)
{
	const tab_t *t = &T[kind];

	*k = kind;
	ui_copy(rel, rlen, t->rel);
	ui_copy(focus, flen, n > 0 && t->focus < n ? items[t->focus].name : "");
	return n;
}

const ui_screen scr_gallery = { "gallery", 0, enter, leave, gone, key, update, draw, state };
