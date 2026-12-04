/* scr_settings.c - TEE Media Player PS3: the settings (ARCHITECTURE.md screen 5): the UI's sounds on / off and their
   volume, the statistics overlay at the start of playback, all files in the browser, the language (Deutsch /
   English). The list on the left, on the right a card that says what the focused setting does. Up / down move, left /
   right (and OK) change - at once, saved in the background (settings.cfg in the app's folder). */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ui.h"

#define LIST_X  UI_SAFE_X
#define LIST_Y  184.0f
#define LIST_W  1000.0f
#define CARD_X  1144.0f
#define CARD_W  (UI_SAFE_R - CARD_X)
#define NROWS   5
#define CARD_H  (NROWS * UI_ROW_PITCH - UI_ROW_GAP)
#define SLIDER_W 240.0f

enum { R_SOUNDS = 0, R_VOLUME, R_STATS, R_ALL, R_LANG };

static int focus;
static ui_tween hl, sw[NROWS], vol, desc_in;
static int64_t nudge_t0;
static int nudge_dir;

static const int row_label[NROWS] = { S_SET_SOUNDS, S_SET_VOLUME, S_SET_STATS, S_SET_ALL, S_SET_LANG };
static const int row_desc[NROWS] = { S_SET_SOUNDS_D, S_SET_VOLUME_D, S_SET_STATS_D, S_SET_ALL_D, S_SET_LANG_D };

static int switch_value(int r)
{
	return r == R_SOUNDS ? ui_set.sounds : r == R_STATS ? ui_set.stats : r == R_ALL ? ui_set.all_files : 0;
}

static void sync_anim(int animate)
{
	int r;

	for (r = 0; r < NROWS; r++) {
		if (animate)
			ui_tween_to(&sw[r], (float)switch_value(r), UI_T_FOCUS);
		else
			ui_tween_set(&sw[r], (float)switch_value(r));
	}
	if (animate)
		ui_tween_to(&vol, (float)ui_set.sound_volume / 100.0f, UI_T_FOCUS);
	else
		ui_tween_set(&vol, (float)ui_set.sound_volume / 100.0f);
}

static void enter(int dir)
{
	if (dir > 0)
		focus = 0;
	ui_tween_set(&hl, (float)focus);
	ui_tween_set(&desc_in, 1.0f);
	sync_anim(0);
}

static void set_switch(int r, int v)
{
	int *p = r == R_SOUNDS ? &ui_set.sounds : r == R_STATS ? &ui_set.stats : &ui_set.all_files;

	if (*p == v)
		return;
	*p = v;
	ui_settings_changed();
	sync_anim(1);
	ui_sound(MP_SND_TOGGLE, r == R_SOUNDS ? (v ? "sounds on" : "sounds off") : r == R_STATS ?
	         (v ? "statistics on" : "statistics off") : (v ? "all files on" : "all files off"));
}

static void change(int d)                 /* d: -1 left, +1 right, 0 OK */
{
	switch (focus) {
	case R_SOUNDS:
	case R_STATS:
	case R_ALL:
		set_switch(focus, d == 0 ? !switch_value(focus) : d > 0);
		break;
	case R_VOLUME: {
		const int v = ui_set.sound_volume + (d < 0 ? -10 : d > 0 ? 10 : 0);
		const int nv = v < 0 ? 0 : v > 100 ? 100 : v;

		if (d == 0 || nv == ui_set.sound_volume)
			break;
		ui_set.sound_volume = nv;
		ui_settings_changed();
		sync_anim(1);
		ui_sound(MP_SND_MOVE, "sound volume");   /* (at the new volume: hear what it is) */
		break;
	}
	case R_LANG:
		ui_set.lang = ui_set.lang == UI_LANG_DE ? UI_LANG_EN : UI_LANG_DE;
		ui_settings_changed();
		ui_tween_set(&desc_in, 0.0f);
		ui_tween_to(&desc_in, 1.0f, UI_T_SCREEN);
		ui_sound(MP_SND_TOGGLE, ui_set.lang == UI_LANG_EN ? "language English" : "language Deutsch");
		break;
	default:
		break;
	}
}

static void move(int d)
{
	const int f = focus + d;

	if (f < 0 || f >= NROWS) {
		nudge_t0 = ui_f.now;
		nudge_dir = d;
		return;
	}
	focus = f;
	ui_tween_to(&hl, (float)f, UI_T_FOCUS);
	ui_tween_set(&desc_in, 0.0f);
	ui_tween_to(&desc_in, 1.0f, UI_T_SCREEN);
	ui_sound(MP_SND_MOVE, "settings focus");
}

static void key(const ui_key *k)
{
	switch (k->key) {
	case MP_KEY_UP: move(-1); break;
	case MP_KEY_DOWN: move(+1); break;
	case MP_KEY_LEFT: change(-1); break;
	case MP_KEY_RIGHT: change(+1); break;
	case MP_KEY_OK:
		if (!k->repeat)
			change(0);
		break;
	case MP_KEY_BACK:
		if (!k->repeat) {
			ui_sound(MP_SND_BACK, "settings back");
			ui_nav_pop("back");
		}
		break;
	default:
		break;
	}
}

static int row_icon(int r)
{
	switch (r) {
	case R_SOUNDS: return ui_set.sounds ? MP_ICON_SOUND_ON : MP_ICON_SOUND_OFF;
	case R_VOLUME: return MP_ICON_SOUND_ON;
	case R_STATS: return MP_ICON_CHIP;
	case R_ALL: return MP_ICON_FILE_OTHER;
	default: return -1;
	}
}

static void lang_icon(float cx, float cy, float size, uint32_t c)
{
	const float s = size * 0.78f;

	ui_stroke(cx - s * 0.5f, cy - s * 0.5f, s, s, s * 0.22f, 3.0f * size / 48.0f, c);
	ui_text_mid_sized(MP_FONT_BOLD, size * 0.36f, 0.5f, cx, cy, 0.0f, MP_ALIGN_CENTER, c,
	                  ui_set.lang == UI_LANG_EN ? "EN" : "DE");
}

static void value_text(int r, char *b, int n)
{
	if (r == R_VOLUME)
		snprintf(b, (size_t)n, "%d\xC2\xA0%%", ui_set.sound_volume);
	else if (r == R_LANG)
		snprintf(b, (size_t)n, "%s", ui_s(S_LANG_NAME));
	else
		snprintf(b, (size_t)n, "%s", ui_s(switch_value(r) ? S_ON : S_OFF));
}

static void draw_row(int r, float y, float f)
{
	const float right = LIST_X + LIST_W - 32.0f, cy = y + UI_ROW_H * 0.5f;
	const uint32_t tc = ui_mix(UI_TEXT2, UI_TEXT, f);
	const int dim = r == R_VOLUME && !ui_set.sounds;
	char v[48];

	ui_alpha_push(dim ? 0.45f : 1.0f);
	if (row_icon(r) >= 0)
		ui_icon(row_icon(r), LIST_X + 24.0f, y + 20.0f, UI_ICON_LIST, tc);
	else
		lang_icon(LIST_X + 48.0f, cy, UI_ICON_LIST, tc);
	ui_text_mid(UI_TY_BODY, LIST_X + 96.0f, cy, 520.0f, MP_ALIGN_LEFT, tc, ui_s(row_label[r]));
	value_text(r, v, (int)sizeof(v));
	switch (r) {
	case R_SOUNDS:
	case R_STATS:
	case R_ALL:
		ui_switch(right - 72.0f, cy, ui_tween_get(&sw[r]), f);
		ui_text_mid(UI_TY_CAPTION, right - 72.0f - 20.0f, cy, 0.0f, MP_ALIGN_RIGHT, ui_mix(UI_MUTED, UI_TEXT2, f), v);
		break;
	case R_VOLUME:
		ui_text_mid(UI_TY_CAPTION, right, cy, 0.0f, MP_ALIGN_RIGHT, ui_mix(UI_MUTED, UI_TEXT2, f), v);
		ui_slider(right - 88.0f - SLIDER_W, cy, SLIDER_W, ui_tween_get(&vol), f);
		break;
	default: {
		const float w = ui_text_w(UI_TY_BODY, v);

		ui_glyph(UI_G_CHEV_R, right - 12.0f, cy, 28.0f, ui_mix(UI_MUTED, UI_TEXT2, f));
		ui_text_mid(UI_TY_BODY, right - 36.0f, cy, 0.0f, MP_ALIGN_RIGHT, tc, v);
		ui_glyph(UI_G_CHEV_L, right - 36.0f - w - 24.0f, cy, 28.0f, ui_mix(UI_MUTED, UI_TEXT2, f));
		break;
	}
	}
	ui_alpha_pop();
}

static void draw_card(void)
{
	const float x = CARD_X + UI_PAD, w = CARD_W - 2.0f * UI_PAD, k = ui_ease_out_cubic(ui_tween_get(&desc_in));
	char v[48];
	float y;
	int n;

	ui_surface(CARD_X, LIST_Y, CARD_W, CARD_H, UI_R_CARD);
	ui_alpha_push(0.25f + 0.75f * k);
	ui_fill_v(x, LIST_Y + UI_PAD, 112.0f, 112.0f, 28.0f, ui_alpha(UI_TEAL, 0.22f), ui_alpha(UI_VIOLET, 0.26f));
	if (row_icon(focus) >= 0)
		ui_icon_mid(row_icon(focus), x + 56.0f, LIST_Y + UI_PAD + 56.0f, 64.0f, UI_TEXT);
	else
		lang_icon(x + 56.0f, LIST_Y + UI_PAD + 56.0f, 64.0f, UI_TEXT);
	y = LIST_Y + UI_PAD + 112.0f + 56.0f + 6.0f * (1.0f - k);
	ui_text_mid(UI_TY_HEADING, x, y, w, MP_ALIGN_LEFT, UI_TEXT, ui_s(row_label[focus]));
	n = ui_text_wrap(UI_TY_CAPTION, x, y + 64.0f, w, 38.0f, 5, UI_TEXT2, ui_s(row_desc[focus]), 1);
	value_text(focus, v, (int)sizeof(v));
	ui_chip(x, y + 64.0f + (float)(n - 1) * 38.0f + 56.0f, v, ui_alpha(UI_TEAL, 0.22f), UI_TEXT, 1);
	ui_alpha_pop();
}

static void draw(void)
{
	const float h = ui_tween_get(&hl);
	ui_hint hints[3];
	float nudge = 0.0f;
	int r;

	if (nudge_t0 && ui_f.now - nudge_t0 < 260000) {
		const float t = (float)(ui_f.now - nudge_t0) / 260000.0f;

		nudge = (float)nudge_dir * 10.0f * sinf(3.14159265f * t) * (1.0f - t);
	}
	ui_header(ui_s(S_SETTINGS));
	ui_row_focus(LIST_X, LIST_Y + h * UI_ROW_PITCH + nudge, LIST_W, UI_ROW_H, 1.0f);
	for (r = 0; r < NROWS; r++) {
		const float f = ui_clampf(1.0f - fabsf((float)r - h), 0.0f, 1.0f);
		float y = LIST_Y + (float)r * UI_ROW_PITCH;

		if (r == focus)
			y += nudge;
		draw_row(r, y, f);
	}
	draw_card();
	hints[0].key = UI_HINT_LR;
	hints[0].label = ui_s(S_CHANGE);
	hints[1].key = UI_HINT_UD;
	hints[1].label = ui_s(S_SELECT);
	hints[2].key = MP_KEY_BACK;
	hints[2].label = ui_s(S_BACK);
	ui_hints(hints, 3, UI_SAFE_R, UI_SAFE_B - 20.0f, 1.0f);
}

static void state(char *b, int n)
{
	snprintf(b, (size_t)n, "focus=\"%s\" sounds=%d volume=%d stats=%d all_files=%d language=%s",
	         ui_s(row_label[focus]), ui_set.sounds, ui_set.sound_volume, ui_set.stats, ui_set.all_files,
	         ui_set.lang == UI_LANG_EN ? "en" : "de");
}

const ui_screen scr_settings = { "settings", 0, enter, NULL, NULL, key, NULL, draw, state };
