/* scr_browser.c - TEE Media Player PS3: the browser (ARCHITECTURE.md screen 3). The breadcrumbs of the path at the
   top; on the left the list (folders first, then media files by name - with the setting "all files" every file), on
   the right the info card of the focused item: its icon, name, size and date, and for media the probe's chips (format,
   video codec, size, frame rate, sound, duration) or why it cannot be played. OK opens a folder or plays a file, BACK
   goes up (at the volume's top: home), L1 / R1 page; held keys repeat.

   The listing comes from the worker (ui_list_request); while it is made the old list stays (a spinner shows when it
   takes long), then the new one slides in from the direction of travel while the old one leaves. Probes are asked for
   the focused item first and then its neighbours; the rows and the info card show what the cache has. Going up
   focuses the folder one came from. V0.0.2: a file the quick look calls sound only opens the music player, the
   folder's sound files (those the player decodes, by their names) the queue. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ui.h"

#define LIST_X   UI_SAFE_X
#define LIST_Y   184.0f
#define LIST_W   1000.0f
#define ROWS     8
#define CARD_X   1144.0f
#define CARD_W   (UI_SAFE_R - CARD_X)
#define CARD_H   (ROWS * UI_ROW_PITCH - UI_ROW_GAP)
#define TILE_H   232.0f
#define NWANT    12
#define T_SPIN   150000                   /* a listing this slow shows the spinner */

typedef struct {
	ui_listing *l;
	char dir[UI_PATH];                    /* the folder it lists */
	int view[UI_LIST_MAX];                /* the entries shown (indices into l->e) */
	int n;
	int focus;
	ui_tween hl, scroll;                  /* the highlight's row, the first row shown (both animated) */
} panel;

static mp_volume vol;
static char vlabel[96];
static char path[UI_PATH];                /* the folder shown */
static char want_path[UI_PATH];           /* the folder being listed */
static char want_focus[MP_NAME_MAX];      /* the name to focus in it */
static int ticket, want_dir;
static int64_t want_t0;
static panel P[2];
static int cur;                           /* P[cur] shown, P[cur ^ 1] leaving */
static int64_t ct0;                       /* the content's transition */
static int cdir;
static int64_t info_t0;                   /* when the focus changed: the info card's content comes in */
static int64_t nudge_t0;
static int nudge_dir;
static int popped, wants_dirty;

/* ---- the entries -------------------------------------------------------------------------------------------------- */
static const ui_entry *entry(const panel *p, int i)
{
	return p->l && i >= 0 && i < p->n ? &p->l->e[p->view[i]] : NULL;
}

static const char *ename(const panel *p, const ui_entry *e)
{
	return p->l->pool + e->name;
}

static void join(char *b, int n, const char *dir, const char *name)
{
	const size_t l = strlen(dir);

	if (snprintf(b, (size_t)n, "%s%s%s", dir, l && dir[l - 1] == '/' ? "" : "/", name) >= n)
		mp_log("ui: a path longer than %d bytes was cut: %s/...", n - 1, dir);
}

static int shown(const ui_entry *e)
{
	if (ui_set.all_files)
		return 1;
	return (e->kind == UI_KIND_DIR && !e->hidden) || e->kind == UI_KIND_VIDEO || e->kind == UI_KIND_AUDIO;
}

static void build_view(panel *p)
{
	int i;

	p->n = 0;
	if (!p->l)
		return;
	for (i = 0; i < p->l->n; i++)
		if (shown(&p->l->e[i]))
			p->view[p->n++] = i;
	if (p->focus >= p->n)
		p->focus = p->n > 0 ? p->n - 1 : 0;
}

static void release_panel(panel *p)
{
	if (p->l)
		ui_list_release(p->l);
	p->l = NULL;
	p->n = 0;
	p->focus = 0;
}

static float scroll_target(const panel *p, float cur_scroll)
{
	float s = cur_scroll;
	const float maxs = p->n > ROWS ? (float)(p->n - ROWS) : 0.0f;

	/* the focus stays a row away from the edges where the list allows */
	if ((float)p->focus < s + 1.0f)
		s = (float)p->focus - 1.0f;
	if ((float)p->focus > s + (float)ROWS - 2.0f)
		s = (float)p->focus - (float)ROWS + 2.0f;
	return ui_clampf(s, 0.0f, maxs);
}

/* ---- listing ------------------------------------------------------------------------------------------------------ */
static void request(const char *dir_path, int dir, const char *focus_name)
{
	snprintf(want_path, sizeof(want_path), "%s", dir_path);
	snprintf(want_focus, sizeof(want_focus), "%s", focus_name ? focus_name : "");
	want_dir = dir;
	want_t0 = ui_f.now;
	ticket = ui_list_request(want_path);
	if (!ticket)
		ui_toast(UI_TOAST_ERROR, ui_s(S_CANNOT_READ));
}

static void arrived(ui_listing *l)
{
	panel *np = &P[cur ^ 1];
	int i;

	ticket = 0;
	if (l->status < 0) {
		const int root = !strcmp(want_path, vol.path);

		ui_list_release(l);
		ui_sound(MP_SND_ERROR, root ? "volume gone" : "folder unreadable");
		ui_toast(UI_TOAST_ERROR, ui_s(root ? S_VOLUME_GONE : S_CANNOT_READ));
		if (root || !P[cur].l)
			ui_nav_pop("the folder cannot be read");
		return;
	}
	release_panel(np);
	np->l = l;
	snprintf(np->dir, sizeof(np->dir), "%s", want_path);
	np->focus = 0;
	build_view(np);
	for (i = 0; want_focus[0] && i < np->n; i++)
		if (!strcmp(ename(np, entry(np, i)), want_focus)) {
			np->focus = i;
			break;
		}
	ui_tween_set(&np->scroll, scroll_target(np, (float)np->focus - (float)ROWS * 0.5f + 1.0f));
	ui_tween_set(&np->hl, (float)np->focus);
	snprintf(path, sizeof(path), "%s", want_path);
	cdir = want_dir ? want_dir : +1;
	/* (the first listing comes in with the screen itself - unless the screen is in already) */
	ct0 = P[cur].l || ui_nav_in() >= 1.0f ? ui_f.now : 0;
	cur ^= 1;
	info_t0 = ui_f.now;
	wants_dirty = 1;
}

/* ---- the screen's life -------------------------------------------------------------------------------------------- */
void scr_browser_volume(const mp_volume *v)
{
	vol = *v;
	ui_volume_label(vlabel, (int)sizeof(vlabel), v);
}

void scr_browser_played(const char *p, int failed)
{
	mp_log("ui: browser: back from %s%s", p, failed ? " (failed)" : "");
}

static void enter(int dir)
{
	popped = 0;
	if (dir > 0) {
		release_panel(&P[0]);
		release_panel(&P[1]);
		cur = 0;
		ct0 = 0;
		path[0] = 0;
		ui_volume_label(vlabel, (int)sizeof(vlabel), &vol);
		request(vol.path, 0, NULL);
	} else {
		build_view(&P[cur]);
		wants_dirty = 1;
	}
}

static void leave(int dir)
{
	popped = dir < 0;
}

static void gone(void)
{
	if (popped) {
		release_panel(&P[0]);
		release_panel(&P[1]);
		ticket = 0;
	}
}

/* ---- keys --------------------------------------------------------------------------------------------------------- */
static void move(int d)
{
	panel *p = &P[cur];
	int f = p->focus + d;

	if (!p->n)
		return;
	if (f < 0)
		f = 0;
	if (f > p->n - 1)
		f = p->n - 1;
	if (f == p->focus) {
		nudge_t0 = ui_f.now;
		nudge_dir = d < 0 ? -1 : 1;
		return;
	}
	p->focus = f;
	ui_tween_to(&p->hl, (float)f, UI_T_FOCUS);
	ui_tween_to(&p->scroll, scroll_target(p, p->scroll.to), d > 1 || d < -1 ? UI_T_SCREEN : UI_T_FOCUS + 40000);
	info_t0 = ui_f.now;
	wants_dirty = 1;
	ui_sound(MP_SND_MOVE, d > 1 || d < -1 ? "browser page" : "browser focus");
}

static void up(void)
{
	char parent[UI_PATH], *slash;

	if (!strcmp(path, vol.path) || !path[0]) {
		ui_sound(MP_SND_BACK, "browser back to home");
		ui_nav_pop("back");
		return;
	}
	snprintf(parent, sizeof(parent), "%s", path);
	slash = strrchr(parent, '/');
	if (!slash || slash == parent) {
		ui_sound(MP_SND_BACK, "browser back to home");
		ui_nav_pop("back");
		return;
	}
	*slash = 0;
	ui_sound(MP_SND_BACK, "browser up");
	request(parent, -1, slash + 1);
}

/* a sound file: the music player, with the folder's sound files the player decodes as the queue (the one chosen
   whatever its name) - their titles from the quick looks made so far, else their names */
static void play_music(const panel *p, const ui_entry *chosen)
{
	static const char *const ok_ext[] = { "opus", "ogg", "oga", "m4a", "aac", "wav", "mka", NULL };
	ui_track *q = ui_music_queue();
	const char *slash = strrchr(p->dir, '/');
	int i, nq = 0, first = 0;

	if (!q)
		return;
	for (i = 0; i < p->n && nq < UI_QUEUE_MAX; i++) {
		const ui_entry *e = entry(p, i);
		const char *name = ename(p, e), *dot = strrchr(name, '.');
		char full[UI_PATH], ext[8];
		ui_probe pr;
		int k, ok = e == chosen;

		if (!ok && e->kind == UI_KIND_AUDIO && dot && strlen(dot + 1) < sizeof(ext)) {
			for (k = 0; dot[1 + k]; k++)
				ext[k] = (char)(dot[1 + k] >= 'A' && dot[1 + k] <= 'Z' ? dot[1 + k] + 32 : dot[1 + k]);
			ext[k] = 0;
			for (k = 0; ok_ext[k] && !ok; k++)
				ok = !strcmp(ext, ok_ext[k]);
		}
		if (!ok)
			continue;
		join(full, (int)sizeof(full), p->dir, name);
		if (e != chosen && ui_probe_get(full, &pr) && (!pr.ok || !pr.info.playable))
			continue;
		if (e == chosen)
			first = nq;
		memset(&q[nq], 0, sizeof(q[nq]));
		ui_copy(q[nq].path, (int)sizeof(q[nq].path), full);
		ui_strip_ext(q[nq].file, (int)sizeof(q[nq].file), name);
		if (ui_probe_get(full, &pr) && pr.ok) {
			ui_copy(q[nq].title, (int)sizeof(q[nq].title), pr.info.title);
			ui_copy(q[nq].artist, (int)sizeof(q[nq].artist), pr.info.artist);
			ui_copy(q[nq].album, (int)sizeof(q[nq].album), pr.info.album);
			ui_copy(q[nq].codec, (int)sizeof(q[nq].codec), pr.info.acodec);
			q[nq].duration_us = pr.info.duration_us;
		}
		nq++;
	}
	if (!nq)
		return;
	ui_sound(MP_SND_PLAY, "browser: music");
	ui_music_start(NULL, nq, first, slash && slash[1] ? slash + 1 : vlabel);
	ui_nav_push(&scr_music, "ok");
}

static void open_focused(void)
{
	panel *p = &P[cur];
	const ui_entry *e = entry(p, p->focus);
	char full[UI_PATH];
	ui_probe pr;
	int have;

	if (!e)
		return;
	join(full, (int)sizeof(full), p->dir, ename(p, e));
	if (e->kind == UI_KIND_DIR) {
		ui_sound(MP_SND_SELECT, "browser open folder");
		request(full, +1, NULL);
		return;
	}
	have = ui_probe_get(full, &pr);
	if (have && (!pr.ok || !pr.info.playable)) {
		char why[160];

		ui_reason(why, (int)sizeof(why), pr.info.reason[0] ? pr.info.reason : NULL);
		if (!pr.ok && !pr.info.format[0] && e->kind == UI_KIND_OTHER)
			snprintf(why, sizeof(why), "%s", ui_s(S_NOT_MEDIA));
		ui_sound(MP_SND_ERROR, "browser: not playable");
		ui_toast(UI_TOAST_ERROR, why);
		return;
	}
	if (have && pr.ok && pr.info.playable && !pr.info.vcodec[0] && !pr.info.has_video) {
		play_music(p, e);
		return;
	}
	ui_sound(MP_SND_PLAY, "browser play");
	scr_player_file(full, ename(p, e), have ? &pr : NULL);
	ui_nav_push(&scr_player, "ok");
}

static void key(const ui_key *k)
{
	if (ticket && k->key != MP_KEY_BACK)
		return;                           /* (a listing is on its way) */
	switch (k->key) {
	case MP_KEY_UP: move(-1); break;
	case MP_KEY_DOWN: move(+1); break;
	case MP_KEY_L1: move(-ROWS); break;
	case MP_KEY_R1: move(+ROWS); break;
	case MP_KEY_OK:
		if (!k->repeat)
			open_focused();
		break;
	case MP_KEY_BACK:
		if (!k->repeat) {
			if (ticket) {                 /* (BACK while a folder opens: stay where we are) */
				ticket = 0;
				ui_sound(MP_SND_BACK, "browser: opening cancelled");
				if (!P[cur].l)
					ui_nav_pop("back");
			} else
				up();
		}
		break;
	default:
		break;
	}
}

/* ---- update -------------------------------------------------------------------------------------------------------- */
static void update(void)
{
	panel *p;

	if (ticket) {
		ui_listing *l = ui_list_take(ticket);

		if (l)
			arrived(l);
	}
	p = &P[cur];
	if (ct0 && ui_f.now - ct0 >= UI_T_SCREEN) {
		release_panel(&P[cur ^ 1]);       /* the old list has left */
		ct0 = 0;
	}
	if (wants_dirty && p->l) {
		static char paths[NWANT][UI_PATH];
		const char *pp[NWANT];
		int dirs[NWANT], n = 0, d;

		for (d = 0; n < NWANT && d <= ROWS; d++) {
			int s;

			for (s = 0; s < (d ? 2 : 1) && n < NWANT; s++) {
				const ui_entry *e = entry(p, p->focus + (s ? -d : d));

				if (!e)
					continue;
				join(paths[n], UI_PATH, p->dir, ename(p, e));
				pp[n] = paths[n];
				dirs[n] = e->kind == UI_KIND_DIR;
				n++;
			}
		}
		ui_probe_want(pp, dirs, n);
		wants_dirty = 0;
	}
}

/* ---- drawing ------------------------------------------------------------------------------------------------------- */
static int entry_icon(const ui_entry *e)
{
	return e->kind == UI_KIND_DIR ? MP_ICON_FOLDER : e->kind == UI_KIND_VIDEO ? MP_ICON_FILE_VIDEO
	       : e->kind == UI_KIND_AUDIO ? MP_ICON_FILE_AUDIO : MP_ICON_FILE_OTHER;
}

static void upper(char *s)
{
	for (; *s; s++)
		if (*s >= 'a' && *s <= 'z')
			*s = (char)(*s - 32);
}

static void draw_crumbs(void)
{
	const char *segs[24];
	int lens[24], n = 0, i, first = 1;
	const size_t vl = strlen(vol.path);
	/* (the path below the volume; nothing while the first listing is on its way) */
	const char *s = !strncmp(path, vol.path, vl) ? path + vl : "";
	float x = UI_SAFE_X, maxx = UI_SAFE_R - 200.0f;
	char seg[MP_NAME_MAX];

	/* the segments after the volume's path */
	while (*s && n < 24) {
		const char *e;

		while (*s == '/')
			s++;
		if (!*s)
			break;
		e = strchr(s, '/');
		segs[n] = s;
		lens[n] = e ? (int)(e - s) : (int)strlen(s);
		n++;
		s += lens[n - 1];
	}
	ui_icon_mid(vol.kind == MP_VOL_HDD ? MP_ICON_HDD : MP_ICON_USB, x + 20.0f, 104.0f, 48.0f,
	            n ? UI_TEXT2 : UI_TEXT);
	x += 56.0f;
	x += ui_text_mid(UI_TY_HEADING, x, 104.0f, 360.0f, MP_ALIGN_LEFT, n ? UI_TEXT2 : UI_TEXT, vlabel);
	/* too long: the first segments go behind an ellipsis */
	{
		float w = 0.0f;
		int k;

		for (k = n - 1; k >= 0; k--) {
			snprintf(seg, sizeof(seg), "%.*s", lens[k], segs[k]);
			w += 48.0f + ui_text_w(UI_TY_HEADING, seg);
			if (x + w > maxx)
				break;
		}
		first = k + 1;
		if (first > 0) {
			ui_glyph(UI_G_CHEV_R, x + 24.0f, 104.0f, 28.0f, UI_MUTED);
			x += 48.0f;
			x += ui_text_mid(UI_TY_HEADING, x, 104.0f, 0.0f, MP_ALIGN_LEFT, UI_TEXT2, "\xE2\x80\xA6");
		}
	}
	for (i = first; i < n; i++) {
		snprintf(seg, sizeof(seg), "%.*s", lens[i], segs[i]);
		ui_glyph(UI_G_CHEV_R, x + 24.0f, 104.0f, 28.0f, UI_MUTED);
		x += 48.0f;
		x += ui_text_mid(UI_TY_HEADING, x, 104.0f, maxx - x, MP_ALIGN_LEFT, i == n - 1 ? UI_TEXT : UI_TEXT2, seg);
	}
	ui_clock(UI_SAFE_R, 104.0f, UI_TY_HEADING, UI_TEXT2);
}

static void row_meta(const panel *p, const ui_entry *e, char *b, int n, int *unplayable)
{
	char full[UI_PATH];
	ui_probe pr;

	*unplayable = 0;
	b[0] = 0;
	join(full, (int)sizeof(full), p->dir, ename(p, e));
	if (e->kind == UI_KIND_DIR) {
		if (ui_probe_get(full, &pr) && pr.ok)
			ui_fmt_entries(b, n, ui_set.all_files ? pr.count_all : pr.count);
		return;
	}
	if (ui_probe_get(full, &pr)) {
		*unplayable = !pr.ok || !pr.info.playable;
		if (!*unplayable && pr.info.duration_us > 0) {
			ui_fmt_time(b, n, pr.info.duration_us);
			return;
		}
	}
	ui_fmt_size(b, n, e->size);
}

static void draw_list(const panel *p, float alpha, float dx)
{
	const float sc = ui_tween_get(&p->scroll), hl = ui_tween_get(&p->hl);
	int r, first, last;
	float nudge = 0.0f;

	if (!p->l || !(alpha > 0.004f))
		return;
	if (nudge_t0 && ui_f.now - nudge_t0 < 260000 && p == &P[cur]) {
		const float t = (float)(ui_f.now - nudge_t0) / 260000.0f;

		nudge = (float)nudge_dir * 10.0f * sinf(3.14159265f * t) * (1.0f - t);
	}
	ui_f.tx += dx;
	ui_alpha_push(alpha);
	ui_clip_push(LIST_X - 24.0f, LIST_Y - 8.0f, LIST_W + 48.0f, CARD_H + 16.0f);
	ui_row_focus(LIST_X, LIST_Y + (hl - sc) * UI_ROW_PITCH + nudge, LIST_W, UI_ROW_H, 1.0f);
	first = (int)floorf(sc);
	last = (int)ceilf(sc) + ROWS;
	for (r = first; r <= last && r < p->n; r++) {
		const ui_entry *e = entry(p, r);
		const float y = LIST_Y + ((float)r - sc) * UI_ROW_PITCH + (r == p->focus ? nudge : 0.0f);
		const float f = ui_clampf(1.0f - fabsf((float)r - hl), 0.0f, 1.0f);
		char meta[48];
		int bad;
		float mw;

		if (!e)
			continue;
		row_meta(p, e, meta, (int)sizeof(meta), &bad);
		ui_icon(entry_icon(e), LIST_X + 24.0f, y + 20.0f, UI_ICON_LIST,
		        bad ? UI_MUTED : ui_mix(UI_TEXT2, UI_TEXT, f));
		mw = ui_text_mid(UI_TY_CAPTION, LIST_X + LIST_W - 28.0f, y + UI_ROW_H * 0.5f, 0.0f, MP_ALIGN_RIGHT,
		                 bad ? UI_MUTED : ui_mix(UI_MUTED, UI_TEXT2, f), meta);
		ui_text_mid(UI_TY_BODY, LIST_X + 96.0f, y + UI_ROW_H * 0.5f, LIST_W - 96.0f - 28.0f - mw - 32.0f,
		            MP_ALIGN_LEFT, bad ? ui_mix(UI_MUTED, UI_TEXT2, f) : ui_mix(UI_TEXT2, UI_TEXT, f), ename(p, e));
	}
	ui_clip_pop();
	/* the scroll bar */
	if (p->n > ROWS) {
		const float th = CARD_H * (float)ROWS / (float)p->n, ty = LIST_Y + (CARD_H - th) * sc / (float)(p->n - ROWS);

		ui_fill(LIST_X + LIST_W + 16.0f, LIST_Y, 4.0f, CARD_H, 2.0f, 0xFFFFFF0Fu);
		ui_fill(LIST_X + LIST_W + 16.0f, ty, 4.0f, th, 2.0f, 0xFFFFFF40u);
	}
	ui_alpha_pop();
	ui_f.tx -= dx;
}

/* one chip after the other, wrapping; returns the y after them */
static float chips(const char *const *c, int n, float x, float y, float maxx)
{
	float cx = x;
	int i;

	for (i = 0; i < n; i++) {
		const float w = ui_chip(0.0f, 0.0f, c[i], 0, 0, 0);

		if (cx > x && cx + w > maxx) {
			cx = x;
			y += UI_CHIP_H + 12.0f;
		}
		ui_chip(cx, y + UI_CHIP_H * 0.5f, c[i], i == 0 ? ui_alpha(UI_TEAL, 0.22f) : UI_CHIP_FILL,
		        i == 0 ? UI_TEXT : UI_TEXT2, 1);
		cx += w + 12.0f;
	}
	return y + UI_CHIP_H;
}

/* a box with an icon, a title in body and a wrapped caption below it; returns its height */
static float note_box(float x, float y, float w, int icon, uint32_t tint, const char *title, const char *text)
{
	const float pad = 24.0f, tx = x + pad + 40.0f + 20.0f, tw = w - (tx - x) - pad;
	const int lines = text && *text ? ui_text_wrap(UI_TY_CAPTION, tx, 0.0f, tw, 36.0f, 3, 0, text, 0) : 0;
	const float h = 2.0f * pad + (lines ? 72.0f + (float)(lines - 1) * 36.0f : 36.0f);

	ui_fill(x, y, w, h, 16.0f, ui_alpha(tint, 0.10f));
	ui_stroke(x, y, w, h, 16.0f, 2.0f, ui_alpha(tint, 0.28f));
	ui_icon_mid(icon, x + pad + 20.0f, y + pad + 18.0f, 40.0f, tint);
	ui_text_mid(UI_TY_BODY, tx, y + pad + 18.0f, tw, MP_ALIGN_LEFT, UI_TEXT, title);
	if (lines)
		ui_text_wrap(UI_TY_CAPTION, tx, y + pad + 64.0f, tw, 36.0f, 3, UI_TEXT2, text, 1);
	return h;
}

static int same_ci(const char *a, const char *b)
{
	for (; *a && *b; a++, b++)
		if ((*a | 0x20) != (*b | 0x20))
			return 0;
	return !*a && !*b;
}

/* the media's chips: codec, size, frame rate, sound, duration, container */
static float media_chips(const mp_probe_info *in, float x, float y, float w)
{
	const char *c[8];
	char fmt[24], vc[40], sz[40], fps[32], ac[40], dur[32];
	int n = 0;

	snprintf(vc, sizeof(vc), "%s", in->vcodec);
	upper(vc);
	c[n++] = vc;
	if (in->width > 0 && in->height > 0) {
		snprintf(sz, sizeof(sz), "%d \xC3\x97 %d", in->width, in->height);
		c[n++] = sz;
	}
	if (in->fps_num > 0 && in->fps_den > 0) {
		ui_fmt_fps(fps, (int)sizeof(fps), (double)in->fps_num / (double)in->fps_den);
		upper(fps);
		c[n++] = fps;
	}
	if (in->acodec[0] && !in->reason[0]) {
		snprintf(ac, sizeof(ac), "%s", in->acodec);
		upper(ac);
		c[n++] = ac;
	}
	if (in->duration_us > 0) {
		ui_fmt_time(dur, (int)sizeof(dur), in->duration_us);
		c[n++] = dur;
	}
	snprintf(fmt, sizeof(fmt), "%s", in->format);
	upper(fmt);
	if (fmt[0] && !same_ci(fmt, vc))
		c[n++] = fmt;
	return chips(c, n, x, y, x + w);
}

/* a folder's first entries, as the browser will list them */
static void folder_preview(const ui_probe *pr, float x, float y, float w)
{
	char b[64];
	int i, shown_n = ui_set.all_files ? pr->count_all : pr->count;

	y = y + 8.0f;
	ui_text_mid(UI_TY_BADGE, x, y, 0.0f, MP_ALIGN_LEFT, UI_MUTED, ui_s(S_CONTENTS));
	y += 40.0f;
	if (!shown_n) {
		ui_text_mid(UI_TY_CAPTION, x, y + 4.0f, w, MP_ALIGN_LEFT, UI_TEXT2,
		            ui_s(pr->count_all > 0 ? S_NO_MEDIA : S_EMPTY));
		return;
	}
	for (i = 0; i < pr->nnames; i++) {
		const int k = pr->name_kind[i];

		ui_icon_mid(k == UI_KIND_DIR ? MP_ICON_FOLDER : k == UI_KIND_AUDIO ? MP_ICON_FILE_AUDIO : MP_ICON_FILE_VIDEO,
		            x + 16.0f, y + 4.0f, 32.0f, UI_TEXT2);
		ui_text_mid(UI_TY_CAPTION, x + 48.0f, y + 4.0f, w - 48.0f, MP_ALIGN_LEFT, UI_TEXT2, pr->names[i]);
		y += 44.0f;
	}
	if (pr->count > pr->nnames && !ui_set.all_files) {
		snprintf(b, sizeof(b), ui_s(S_MORE_FMT), pr->count - pr->nnames);
		ui_text_mid(UI_TY_CAPTION, x + 48.0f, y + 4.0f, w - 48.0f, MP_ALIGN_LEFT, UI_MUTED, b);
	}
}

static void draw_info(const panel *p, float alpha)
{
	const ui_entry *e = entry(p, p->focus);
	const float x = CARD_X + UI_PAD, w = CARD_W - 2.0f * UI_PAD, ty = LIST_Y + UI_PAD;
	const float k = ui_ease_out_cubic(ui_phase(info_t0, 220000));
	char full[UI_PATH], b[64], b2[64];
	ui_probe pr;
	int have, lines, playable;
	float y;

	if (!e || !(alpha > 0.004f))
		return;
	join(full, (int)sizeof(full), p->dir, ename(p, e));
	have = ui_probe_get(full, &pr);
	playable = e->kind == UI_KIND_DIR || (have && pr.ok && pr.info.playable);
	ui_alpha_push(alpha * (0.35f + 0.65f * k));
	/* the tile: the item's icon on the accent (media) or a quiet surface */
	if (e->kind == UI_KIND_VIDEO || e->kind == UI_KIND_AUDIO)
		ui_fill_v(x, ty, w, TILE_H, UI_R_ROW, ui_alpha(UI_TEAL, have && !playable ? 0.07f : 0.20f),
		          ui_alpha(UI_VIOLET, have && !playable ? 0.07f : 0.24f));
	else
		ui_fill(x, ty, w, TILE_H, UI_R_ROW, 0xFFFFFF0Au);
	ui_icon_mid(entry_icon(e), x + w * 0.5f, ty + TILE_H * 0.5f + 8.0f * (1.0f - k), 128.0f,
	            have && !playable ? UI_MUTED : UI_TEXT);
	/* the name, two lines at most */
	y = ty + TILE_H + 32.0f + ui_cap(MP_FONT_REGULAR, 40.0f);
	lines = ui_text_wrap(UI_TY_HEADING, x, y, w, 50.0f, 2, UI_TEXT, ename(p, e), 1);
	y += (float)(lines - 1) * 50.0f + 48.0f;
	/* size or content, date */
	if (e->kind == UI_KIND_DIR) {
		if (have && pr.ok)
			ui_fmt_entries(b, (int)sizeof(b), ui_set.all_files ? pr.count_all : pr.count);
		else
			snprintf(b, sizeof(b), "%s", ui_s(S_LOADING));
		ui_text_mid(UI_TY_CAPTION, x, y, 0.0f, MP_ALIGN_LEFT, UI_MUTED, ui_s(S_FOLDER));
		ui_text_mid(UI_TY_CAPTION, x + 168.0f, y, w - 168.0f, MP_ALIGN_LEFT, UI_TEXT2, b);
	} else {
		ui_fmt_size(b, (int)sizeof(b), e->size);
		ui_text_mid(UI_TY_CAPTION, x, y, 0.0f, MP_ALIGN_LEFT, UI_MUTED, ui_s(S_SIZE));
		ui_text_mid(UI_TY_CAPTION, x + 168.0f, y, w - 168.0f, MP_ALIGN_LEFT, UI_TEXT2, b);
	}
	y += 40.0f;
	ui_fmt_date(b2, (int)sizeof(b2), e->mtime);
	ui_text_mid(UI_TY_CAPTION, x, y, 0.0f, MP_ALIGN_LEFT, UI_MUTED, ui_s(S_MODIFIED));
	ui_text_mid(UI_TY_CAPTION, x + 168.0f, y, w - 168.0f, MP_ALIGN_LEFT, UI_TEXT2, b2);
	y += 40.0f;
	if (e->kind == UI_KIND_DIR) {
		if (have && pr.ok)
			folder_preview(&pr, x, y, w);
	} else if (!have) {
		/* media: the probe's chips, or why not */
		ui_spinner(x + 22.0f, y + 40.0f, 14.0f, 0x182238FFu);
		ui_text_mid(UI_TY_CAPTION, x + 64.0f, y + 40.0f, 0.0f, MP_ALIGN_LEFT, UI_TEXT2, ui_s(S_LOADING));
	} else if (pr.ok && pr.info.playable) {
		y = media_chips(&pr.info, x, y + 8.0f, w) + 24.0f;
		if (pr.info.reason[0]) {          /* plays, but without its sound */
			char why[160];

			ui_reason(why, (int)sizeof(why), pr.info.reason);
			note_box(x, y, w, MP_ICON_SOUND_OFF, UI_TEXT2, ui_s(S_PLAYS_WITHOUT_SOUND), why);
		}
	} else if (!pr.ok && !pr.info.format[0] && e->kind == UI_KIND_OTHER) {
		/* not a video at all: said calmly, not as a warning */
		note_box(x, y + 8.0f, w, MP_ICON_INFO, UI_TEXT2, ui_s(S_NOT_MEDIA), NULL);
	} else {
		char why[160];

		ui_reason(why, (int)sizeof(why), pr.info.reason[0] ? pr.info.reason : NULL);
		note_box(x, y + 8.0f, w, MP_ICON_WARNING, UI_WARNING, ui_s(S_NOT_PLAYABLE_SHORT), why);
	}
	ui_alpha_pop();
}

static void draw_empty(const panel *p, float alpha)
{
	const int none = p->l && p->l->n == 0;
	const float cx = (UI_SAFE_X + UI_SAFE_R) * 0.5f, cy = LIST_Y + CARD_H * 0.5f - 40.0f;

	ui_alpha_push(alpha);
	ui_circle(cx, cy - 40.0f, 88.0f, 0.0f, 0xFFFFFF0Au);
	ui_icon_mid(MP_ICON_FOLDER, cx, cy - 40.0f, 96.0f, UI_MUTED);
	ui_text_mid(UI_TY_HEADING, cx, cy + 112.0f, 1200.0f, MP_ALIGN_CENTER, UI_TEXT2,
	            ui_s(none ? S_EMPTY : S_NO_MEDIA));
	ui_text_mid(UI_TY_CAPTION, cx, cy + 168.0f, 1200.0f, MP_ALIGN_CENTER, UI_MUTED,
	            ui_s(none ? S_EMPTY_SUB : S_NO_MEDIA_SUB));
	ui_alpha_pop();
}

static void draw_panel(const panel *p, float alpha, float dx)
{
	if (!p->l || !(alpha > 0.004f))
		return;
	if (p->n == 0) {
		ui_f.tx += dx;
		draw_empty(p, alpha);
		ui_f.tx -= dx;
		return;
	}
	draw_list(p, alpha, dx);
	ui_f.tx += dx * 0.5f;
	draw_info(p, alpha);
	ui_f.tx -= dx * 0.5f;
}

static void draw(void)
{
	const panel *p = &P[cur], *o = &P[cur ^ 1];
	ui_hint h[3];
	int nh = 0;

	draw_crumbs();
	if ((p->l && p->n > 0) || (ct0 && o->l && o->n > 0))
		ui_surface(CARD_X, LIST_Y, CARD_W, CARD_H, UI_R_CARD);
	if (ct0) {
		const float t = ui_phase(ct0, UI_T_SCREEN), e = ui_ease_out_cubic(t);

		draw_panel(o, 1.0f - ui_smoothstep(0.0f, 0.6f, t), -(float)cdir * UI_SLIDE * e);
		draw_panel(p, ui_smoothstep(0.15f, 1.0f, t), (float)cdir * UI_SLIDE * (1.0f - e));
	} else
		draw_panel(p, 1.0f, 0.0f);
	if (ticket && ui_f.now - want_t0 > T_SPIN)
		ui_spinner(LIST_X + LIST_W * 0.5f, LIST_Y + CARD_H * 0.5f, 28.0f, 0x141C30FFu);
	if (p->n > 0) {
		const ui_entry *e = entry(p, p->focus);
		char full[UI_PATH];
		ui_probe pr;
		int bad = 0;

		if (e && e->kind != UI_KIND_DIR) {
			join(full, (int)sizeof(full), p->dir, ename(p, e));
			bad = ui_probe_get(full, &pr) && (!pr.ok || !pr.info.playable);
		}
		if (e && !bad) {
			h[nh].key = MP_KEY_OK;
			h[nh++].label = ui_s(e->kind == UI_KIND_DIR ? S_OPEN : S_PLAY);
		}
		if (p->n > ROWS) {
			h[nh].key = UI_HINT_L1R1;
			h[nh++].label = ui_s(S_PAGE);
		}
	}
	h[nh].key = MP_KEY_BACK;
	h[nh++].label = ui_s(S_BACK);
	ui_hints(h, nh, UI_SAFE_R, UI_SAFE_B - 20.0f, 1.0f);
}

static void state(char *b, int n)
{
	const panel *p = &P[cur];
	const ui_entry *e = entry(p, p->focus);

	if (ticket) {
		snprintf(b, (size_t)n, "path=%s loading %s", path[0] ? path : "-", want_path);
		return;
	}
	if (!e) {
		snprintf(b, (size_t)n, "path=%s %s", path, p->l && p->l->n ? "no media" : "empty");
		return;
	}
	{
		char full[UI_PATH], what[192];
		ui_probe pr;

		join(full, (int)sizeof(full), p->dir, ename(p, e));
		if (e->kind == UI_KIND_DIR)
			snprintf(what, sizeof(what), "folder");
		else if (!ui_probe_get(full, &pr))
			snprintf(what, sizeof(what), "probing");
		else if (pr.ok && pr.info.playable)
			snprintf(what, sizeof(what), "playable %s %s%s%s", pr.info.format, pr.info.vcodec,
			         pr.info.reason[0] ? " note: " : "", pr.info.reason);
		else
			snprintf(what, sizeof(what), "not playable: %s", pr.info.reason);
		snprintf(b, (size_t)n, "path=%s focus=\"%s\" (%d/%d) %s", path, ename(p, e), p->focus + 1, p->n, what);
	}
}

const ui_screen scr_browser = { "browser", 0, enter, leave, gone, key, update, draw, state };
