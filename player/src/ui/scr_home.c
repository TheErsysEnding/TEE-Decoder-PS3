/* scr_home.c - TEE Media Player PS3: the home screen (ARCHITECTURE.md screen 2): the header (the app's name, its
   version, the clock) and a row of large cards - first (V0.0.2) "Galerie", wider: the media library's three kinds as
   tiles with their live counts, "12 Videos · 48 Titel · 5 Bilder" and the newest new files; then one card for every
   volume (USB 1 ..., Interne Festplatte) with its icon, label, free space and a bar of how full it is, then
   "Einstellungen" and "Info". Left / right move the focus (the card grows on a spring, gets the accent ring and glow),
   OK opens, BACK asks whether to quit. The volumes are asked for once a second (a stick put in or pulled out shows up;
   the focus stays on the card it was on). More cards than fit scroll sideways with the focus.

   While music plays, its mini bar sits at the bottom left: DOWN gives it the focus (UP back to the cards), OK there
   opens the music player, START pauses and resumes from anywhere on the screen. The library's counts change live
   (ui_lib_seq); the note "2 neue Videos" comes from ui_lib.c. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ui.h"

#define MAXV    8
#define MAXC    (MAXV + 4)
#define CW      288.0f
#define CW_GAL  480.0f                    /* the gallery's card: two volume cards and a gap wider */
#define CH      400.0f
#define GAP     24.0f
#define ROW_Y   344.0f
#define VIS_W   (UI_SAFE_R - UI_SAFE_X)

enum { C_GALLERY = 0, C_VOL, C_NOVOL, C_SETTINGS, C_INFO };

typedef struct {
	int kind;
	int vol;                              /* C_VOL: index into vols */
} card_t;

static mp_volume vols[MAXV];
static int nvols, have_vols;
static int64_t vols_t;
static card_t cards[MAXC];
static int ncards, focus;
static ui_spring spring[MAXC];
static ui_tween scroll;
static int64_t nudge_t0;
static int nudge_dir;
static char focus_id[80];                 /* the focused card's identity across volume changes */
static int bar_focus;                     /* 1: the music's mini bar has the focus */
static ui_tween bar_f;

static void card_id(const card_t *c, char *b, int n)
{
	if (c->kind == C_VOL)
		snprintf(b, (size_t)n, "vol:%s", vols[c->vol].path);
	else
		snprintf(b, (size_t)n, "%s", c->kind == C_GALLERY ? "gallery" : c->kind == C_SETTINGS ? "settings" :
		         c->kind == C_INFO ? "info" : "none");
}

static float card_w(int i)
{
	return i >= 0 && i < ncards && cards[i].kind == C_GALLERY ? CW_GAL : CW;
}

static int focusable(int i)
{
	return i >= 0 && i < ncards && cards[i].kind != C_NOVOL;
}

static float card_x(int i)
{
	/* a row narrower than the safe area stands in its middle; a wider one starts at its left and scrolls */
	float total = (float)(ncards - 1) * GAP, x;
	int k;

	for (k = 0; k < ncards; k++)
		total += card_w(k);
	x = UI_SAFE_X + (total < VIS_W ? (VIS_W - total) * 0.5f : 0.0f);
	for (k = 0; k < i; k++)
		x += card_w(k) + GAP;
	return x;
}

static void scroll_to_focus(int animate)
{
	const float x = card_x(focus), cur = scroll.to;
	float t = cur;

	if (x - t < UI_SAFE_X)
		t = x - UI_SAFE_X;
	if (x + card_w(focus) - t > UI_SAFE_R)
		t = x + card_w(focus) - UI_SAFE_R;
	if (t < 0.0f)
		t = 0.0f;
	if (animate)
		ui_tween_to(&scroll, t, UI_T_SCREEN);
	else
		ui_tween_set(&scroll, t);
}

static void build_cards(void)
{
	int i, n = 0;

	cards[n++].kind = C_GALLERY;
	for (i = 0; i < nvols && n < MAXC - 2; i++) {
		cards[n].kind = C_VOL;
		cards[n++].vol = i;
	}
	if (nvols == 0)
		cards[n++].kind = C_NOVOL;
	cards[n++].kind = C_SETTINGS;
	cards[n++].kind = C_INFO;
	ncards = n;
	/* the focus stays on the card it was on (by identity), else the first card that can have it */
	focus = -1;
	for (i = 0; i < ncards; i++) {
		char id[80];

		card_id(&cards[i], id, (int)sizeof(id));
		if (!strcmp(id, focus_id))
			focus = i;
	}
	if (focus < 0)
		for (i = 0; i < ncards && focus < 0; i++)
			if (focusable(i))
				focus = i;
	card_id(&cards[focus], focus_id, (int)sizeof(focus_id));
}

static int same_vols(const mp_volume *a, int na)
{
	int i;

	if (na != nvols)
		return 0;
	for (i = 0; i < na; i++)
		if (strcmp(a[i].path, vols[i].path) || strcmp(a[i].label, vols[i].label) || a[i].kind != vols[i].kind)
			return 0;
	return 1;
}

static void poll_volumes(int force)
{
	mp_volume v[MAXV];
	int n;

	if (!force && ui_f.now - vols_t < 1000000)
		return;
	vols_t = ui_f.now;
	n = mp_volumes(v, MAXV);
	if (n < 0)
		n = 0;
	if (!have_vols || !same_vols(v, n)) {
		int i;

		mp_log("ui: home: %d volume(s)", n);
		for (i = 0; i < n; i++)
			mp_log("ui: home: volume %s \"%s\"", v[i].path, v[i].label);
		memcpy(vols, v, sizeof(v[0]) * (size_t)n);
		nvols = n;
		have_vols = 1;
		build_cards();
		scroll_to_focus(1);
	} else
		memcpy(vols, v, sizeof(v[0]) * (size_t)n);   /* (the sizes may have come in) */
}

static void enter(int dir)
{
	int i;

	(void)dir;
	poll_volumes(1);
	for (i = 0; i < MAXC; i++)               /* (the focused card grows into its focus as the screen comes in) */
		ui_spring_set(&spring[i], 1.0f);
	scroll_to_focus(0);
	if (!ui_music_active())
		bar_focus = 0;
	ui_tween_set(&bar_f, bar_focus ? 1.0f : 0.0f);
}

static void set_bar_focus(int on)
{
	bar_focus = on;
	ui_tween_to(&bar_f, on ? 1.0f : 0.0f, UI_T_FOCUS);
	ui_sound(MP_SND_MOVE, on ? "home: the mini bar" : "home: the cards");
}

static void move(int d)
{
	int i = focus + d;

	while (i >= 0 && i < ncards && !focusable(i))
		i += d;
	if (i < 0 || i >= ncards) {
		nudge_t0 = ui_f.now;
		nudge_dir = d;
		return;
	}
	focus = i;
	card_id(&cards[focus], focus_id, (int)sizeof(focus_id));
	scroll_to_focus(1);
	ui_sound(MP_SND_MOVE, "home focus");
}

static void key(const ui_key *k)
{
	switch (k->key) {
	case MP_KEY_LEFT:
		if (!bar_focus)
			move(-1);
		break;
	case MP_KEY_RIGHT:
		if (!bar_focus)
			move(+1);
		break;
	case MP_KEY_DOWN:
		if (!bar_focus && ui_music_active())
			set_bar_focus(1);
		break;
	case MP_KEY_UP:
		if (bar_focus)
			set_bar_focus(0);
		break;
	case MP_KEY_PLAY:
		if (!k->repeat && ui_music_active())
			ui_music_toggle("START on home");
		break;
	case MP_KEY_OK:
		if (k->repeat)
			break;
		if (bar_focus) {
			if (ui_music_active()) {
				ui_sound(MP_SND_SELECT, "home: the music player");
				ui_nav_push(&scr_music, "ok");
			}
			break;
		}
		if (!focusable(focus))
			break;
		if (cards[focus].kind == C_GALLERY) {
			ui_sound(MP_SND_SELECT, "open the gallery");
			ui_nav_push(&scr_gallery, "ok");
		} else if (cards[focus].kind == C_VOL) {
			ui_sound(MP_SND_SELECT, "open a volume");
			scr_browser_volume(&vols[cards[focus].vol]);
			ui_nav_push(&scr_browser, "ok");
		} else if (cards[focus].kind == C_SETTINGS) {
			ui_sound(MP_SND_SELECT, "open the settings");
			ui_nav_push(&scr_settings, "ok");
		} else if (cards[focus].kind == C_INFO) {
			ui_sound(MP_SND_SELECT, "open the info");
			ui_nav_push(&scr_info, "ok");
		}
		break;
	case MP_KEY_BACK:
		if (k->repeat)
			break;
		ui_sound(MP_SND_BACK, "home back: quit?");
		ui_dialog_quit();
		break;
	default:
		break;
	}
}

static void update(void)
{
	int i;

	poll_volumes(0);
	if (bar_focus && !ui_music_active()) {   /* (the music ended: the focus back to the cards, quietly) */
		bar_focus = 0;
		ui_tween_to(&bar_f, 0.0f, UI_T_FOCUS);
	}
	for (i = 0; i < ncards; i++)
		ui_spring_step(&spring[i], i == focus && !bar_focus ? UI_FOCUS_SCALE : 1.0f, ui_f.dt);
}

static void card_text(const card_t *c, char *label, int ln, char *sub, int sn, float *used)
{
	*used = -1.0f;
	switch (c->kind) {
	case C_GALLERY: {
		int cnt[MP_LIB_KINDS], k;

		snprintf(label, (size_t)ln, "%s", ui_s(S_GALLERY));
		for (k = 0; k < MP_LIB_KINDS; k++)
			cnt[k] = ui_lib_stats(k)->files;
		if (!ui_lib_ready() && !cnt[0] && !cnt[1] && !cnt[2])
			snprintf(sub, (size_t)sn, "%s", ui_s(S_GAL_SCANNING));
		else
			ui_fmt_counts(sub, sn, cnt);
		break;
	}
	case C_VOL: {
		const mp_volume *v = &vols[c->vol];

		ui_volume_label(label, ln, v);
		if (v->total_bytes > 0) {
			char fr[32];

			ui_fmt_size(fr, (int)sizeof(fr), v->free_bytes);
			snprintf(sub, (size_t)sn, ui_s(S_FREE_FMT), fr);
			*used = 1.0f - (float)((double)v->free_bytes / (double)v->total_bytes);
		} else
			snprintf(sub, (size_t)sn, "%s", ui_s(S_SIZE_UNKNOWN));
		break;
	}
	case C_NOVOL:
		snprintf(label, (size_t)ln, "%s", ui_s(S_NO_VOLUME));
		snprintf(sub, (size_t)sn, "%s", ui_s(S_NO_VOLUME_SUB));
		break;
	case C_SETTINGS:
		snprintf(label, (size_t)ln, "%s", ui_s(S_SETTINGS));
		snprintf(sub, (size_t)sn, "%s", ui_s(S_SETTINGS_SUB));
		break;
	default:
		snprintf(label, (size_t)ln, "%s", ui_s(S_INFO));
		snprintf(sub, (size_t)sn, "%s", ui_s(S_INFO_SUB));
		break;
	}
}

static int card_icon(const card_t *c)
{
	if (c->kind == C_GALLERY)
		return MP_ICON_GALLERY;
	if (c->kind == C_VOL)
		return vols[c->vol].kind == MP_VOL_HDD ? MP_ICON_HDD : vols[c->vol].kind == MP_VOL_USB ? MP_ICON_USB
		                                                                                      : MP_ICON_FOLDER;
	if (c->kind == C_NOVOL)
		return MP_ICON_USB;
	return c->kind == C_SETTINGS ? MP_ICON_SETTINGS : MP_ICON_INFO;
}

/* a card's label: one line, or two broken at a space (the second line ends at cy) when it is too long */
static void draw_label(const char *label, float x, float cy, float maxw, float size, uint32_t c)
{
	char a[96];
	int i, cut = -1;

	if (ui_text_w_sized(MP_FONT_REGULAR, size, 0.0f, label) <= maxw) {
		ui_text_mid_sized(MP_FONT_REGULAR, size, 0.0f, x, cy, maxw, MP_ALIGN_LEFT, c, label);
		return;
	}
	/* the break (at a space) whose longer line is the shortest, the first line fitting */
	{
		float best = 1e9f;

		for (i = 0; label[i] && i < (int)sizeof(a) - 1; i++) {
			float w1, w2;

			if (label[i] != ' ')
				continue;
			memcpy(a, label, (size_t)i);
			a[i] = 0;
			w1 = ui_text_w_sized(MP_FONT_REGULAR, size, 0.0f, a);
			w2 = ui_text_w_sized(MP_FONT_REGULAR, size, 0.0f, label + i + 1);
			if (w1 <= maxw && (w1 > w2 ? w1 : w2) < best) {
				best = w1 > w2 ? w1 : w2;
				cut = i;
			}
		}
	}
	if (cut < 0) {
		/* one word too long for a line ("Einstellungen" on a narrow card): a little smaller, down to 3 / 4 */
		const float w = ui_text_w_sized(MP_FONT_REGULAR, size, 0.0f, label);
		const float k = w > maxw ? ui_clampf(maxw / w, 0.75f, 1.0f) : 1.0f;

		ui_text_mid_sized(MP_FONT_REGULAR, size * k, 0.0f, x, cy, maxw, MP_ALIGN_LEFT, c, label);
		return;
	}
	memcpy(a, label, (size_t)cut);
	a[cut] = 0;
	ui_text_mid_sized(MP_FONT_REGULAR, size, 0.0f, x, cy - size * 1.2f, maxw, MP_ALIGN_LEFT, c, a);
	ui_text_mid_sized(MP_FONT_REGULAR, size, 0.0f, x, cy, maxw, MP_ALIGN_LEFT, c, label + cut + 1);
}

/* the gallery's card: the three kinds as tiles with their counts, the label, the counts in words, the newest files */
static void draw_gallery(float x, float y, float s, float fc)
{
	static const int icon[MP_LIB_KINDS] = { MP_ICON_FILE_VIDEO, MP_ICON_MUSIC, MP_ICON_PICTURE };
	static const uint32_t tint[MP_LIB_KINDS][2] = { { 0x2DD4BF4Du, 0x0F766E33u }, { 0x8B7CFF4Du, 0x4338CA33u },
		                                            { 0xFB71854Du, 0xB4530933u } };
	const float tw = (CW_GAL - 64.0f - 32.0f) / 3.0f, th = 168.0f;
	const mp_lib_item *nw[3];
	char line[256], cnt[16];
	int k, nn, total_new = 0;

	for (k = 0; k < MP_LIB_KINDS; k++) {
		const mp_lib_stats *st = ui_lib_stats(k);
		const float tx = x + (32.0f + (float)k * (tw + 16.0f)) * s, ty = y + 32.0f * s;

		total_new += st->new_files;
		ui_fill_v(tx, ty, tw * s, th * s, 20.0f * s, tint[k][0], tint[k][1]);
		ui_stroke(tx, ty, tw * s, th * s, 20.0f * s, 1.5f, 0xFFFFFF14u);
		ui_icon_mid(icon[k], tx + tw * s * 0.5f, ty + 48.0f * s, 52.0f * s, ui_mix(UI_TEXT2, UI_TEXT, fc));
		if (st->scanning && !st->files)
			snprintf(cnt, sizeof(cnt), "\xE2\x80\xA6");
		else
			snprintf(cnt, sizeof(cnt), "%d", st->files);
		ui_text_mid_sized(MP_FONT_LIGHT, 52.0f * s, 0.0f, tx + tw * s * 0.5f, ty + 122.0f * s, tw * s - 8.0f,
		                  MP_ALIGN_CENTER, UI_TEXT, cnt);
		if (st->new_files > 0) {             /* something new of this kind: an accent dot */
			ui_circle(tx + tw * s - 16.0f * s, ty + 16.0f * s, 9.0f * s, 6.0f, ui_alpha(UI_TEAL, 0.6f));
			ui_circle(tx + tw * s - 16.0f * s, ty + 16.0f * s, 6.0f * s, 0.0f, ui_accent_at(0.15f));
		}
	}
	/* the newest new files under the counts */
	nn = ui_lib_newest(nw, 3);
	if (!ui_lib_ready())
		snprintf(line, sizeof(line), "%s", ui_s(S_GAL_SCANNING));
	else if (total_new > 0) {
		/* the count, then the newest names - when the new files are among the newest by date (a copy that kept an
		   old date is new all the same, only not named) */
		snprintf(line, sizeof(line), ui_s(S_GAL_NEW_FMT), total_new);
		if (nn > 0) {
			char names[200], one[96];
			int i;

			names[0] = 0;
			for (i = 0; i < nn; i++) {
				ui_strip_ext(one, (int)sizeof(one), nw[i]->name);
				snprintf(names + strlen(names), sizeof(names) - strlen(names), "%s%s", i ? ", " : "", one);
			}
			snprintf(line + strlen(line), sizeof(line) - strlen(line), " \xC2\xB7 %s", names);
		}
	} else
		snprintf(line, sizeof(line), "%s", ui_s(S_GAL_NO_NEW));
	if (total_new > 0 && ui_lib_ready()) {
		ui_circle(x + 40.0f * s, y + 356.0f * s, 6.0f * s, 0.0f, ui_accent_at(0.15f));
		ui_text_mid_sized(MP_FONT_REGULAR, 24.0f * s, 0.0f, x + 56.0f * s, y + 356.0f * s, (CW_GAL - 88.0f) * s,
		                  MP_ALIGN_LEFT, ui_mix(ui_accent_at(0.1f), UI_TEXT, 0.35f * fc), line);
	} else
		ui_text_mid_sized(MP_FONT_REGULAR, 24.0f * s, 0.0f, x + 32.0f * s, y + 356.0f * s, (CW_GAL - 64.0f) * s,
		                  MP_ALIGN_LEFT, UI_MUTED, line);
}

static void draw_card(int i)
{
	const card_t *c = &cards[i];
	const float s = spring[i].x, f = ui_clampf((s - 1.0f) / (UI_FOCUS_SCALE - 1.0f), 0.0f, 1.2f);
	const float fc = ui_clampf(f, 0.0f, 1.0f), CWi = card_w(i);
	float bx = card_x(i) - ui_tween_get(&scroll), by = ROW_Y, x, y, edge;
	char label[96], sub[96];
	float used;

	if (i == focus && nudge_t0 && ui_f.now - nudge_t0 < 260000) {
		const float p = (float)(ui_f.now - nudge_t0) / 260000.0f;

		bx += (float)nudge_dir * 12.0f * sinf(3.14159265f * p) * (1.0f - p);
	}
	/* cards running off the safe area fade */
	edge = 1.0f;
	if (bx < UI_SAFE_X - 1.0f)
		edge = ui_clampf(1.0f - (UI_SAFE_X - bx) / CWi, 0.0f, 1.0f);
	if (bx + CWi > UI_SAFE_R + 1.0f)
		edge = ui_clampf(1.0f - (bx + CWi - UI_SAFE_R) / CWi, 0.0f, 1.0f);
	if (edge <= 0.01f)
		return;
	card_text(c, label, (int)sizeof(label), sub, (int)sizeof(sub), &used);
	x = bx + CWi * 0.5f * (1.0f - s);
	y = by + CH * 0.5f * (1.0f - s);
	ui_alpha_push(edge * (c->kind == C_NOVOL ? 0.6f : 1.0f));
	ui_card(x, y, CWi * s, CH * s, fc);
	if (c->kind == C_GALLERY)
		draw_gallery(x, y, s, fc);
	else
		ui_icon(card_icon(c), x + 24.0f * s, y + 24.0f * s, UI_ICON_CARD * s, ui_mix(UI_TEXT2, UI_TEXT, fc));
	draw_label(label, x + 32.0f * s, y + 268.0f * s, (CWi - 64.0f) * s, 40.0f * s, ui_mix(UI_TEXT2, UI_TEXT, fc));
	ui_text_mid_sized(MP_FONT_REGULAR, 26.0f * s, 0.0f, x + 32.0f * s, y + 316.0f * s, (CWi - 64.0f) * s,
	                  MP_ALIGN_LEFT, ui_mix(UI_MUTED, UI_TEXT2, fc), sub);
	if (used >= 0.0f) {
		const float bw = (CWi - 64.0f) * s, bh = 8.0f * s, bxx = x + 32.0f * s, byy = y + 344.0f * s;
		const float u = ui_clampf(used, 0.0f, 1.0f);

		ui_fill(bxx, byy, bw, bh, bh * 0.5f, UI_TRACK);
		if (u > 0.0f)
			ui_accent_pill(bxx, byy, bh + (bw - bh) * u, bh, 0.0f, u, 0.55f + 0.45f * fc);
	}
	ui_alpha_pop();
}

static void draw(void)
{
	ui_hint h[3];
	char v[32];
	float x;
	int i, nh = 0;
	const int music = ui_music_active();

	x = ui_text_mid(UI_TY_TITLE, UI_SAFE_X, 104.0f, 0.0f, MP_ALIGN_LEFT, UI_TEXT, ui_s(S_APP_NAME));
	snprintf(v, sizeof(v), "V%s", UI_VERSION);
	ui_chip(UI_SAFE_X + x + 20.0f, 108.0f, v, UI_CHIP_FILL, UI_TEXT2, 1);
	ui_clock(UI_SAFE_R, 104.0f, UI_TY_HEADING, UI_TEXT2);
	for (i = 0; i < ncards; i++)
		if (i != focus)
			draw_card(i);
	if (focus >= 0)
		draw_card(focus);
	if (music)
		ui_minibar(UI_SAFE_X, UI_MINIBAR_CY - UI_MINIBAR_H * 0.5f, UI_MINIBAR_W, ui_tween_get(&bar_f), 1.0f);
	h[nh].key = MP_KEY_OK;
	h[nh++].label = ui_s(bar_focus ? S_MUSIC : S_OPEN);
	if (music && !bar_focus) {
		h[nh].key = UI_HINT_UD;
		h[nh++].label = ui_s(S_MUSIC);
	}
	h[nh].key = MP_KEY_BACK;
	h[nh++].label = ui_s(S_QUIT);
	ui_hints(h, nh, UI_SAFE_R, music ? UI_MINIBAR_CY : UI_SAFE_B - 20.0f, 1.0f);
}

static void state(char *b, int n)
{
	char label[96], sub[96];
	float used;

	if (focus < 0 || focus >= ncards) {
		snprintf(b, (size_t)n, "no cards");
		return;
	}
	card_text(&cards[focus], label, (int)sizeof(label), sub, (int)sizeof(sub), &used);
	{
		const mp_lib_stats *a = ui_lib_stats(MP_LIB_VIDEO), *m = ui_lib_stats(MP_LIB_AUDIO), *p = ui_lib_stats(MP_LIB_PICTURES);
		const ui_track *t = ui_music_current();

		snprintf(b, (size_t)n, "focus=\"%s\" (%d/%d, %d volume%s) gallery=%d/%d/%d new=%d%s%s%s%s", bar_focus ? "minibar" :
		         label, focus + 1, ncards, nvols, nvols == 1 ? "" : "s", a->files, m->files, p->files,
		         a->new_files + m->new_files + p->new_files, ui_music_active() ? " music=\"" : "",
		         ui_music_active() ? ui_music_title_of(t) : "", ui_music_active() ? "\"" : "",
		         ui_music_active() && ui_music_paused() ? " paused" : "");
	}
}

const ui_screen scr_home = { "home", 0, enter, NULL, NULL, key, update, draw, state };
