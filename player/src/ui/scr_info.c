/* scr_info.c - TEE Media Player PS3: the info screen (ARCHITECTURE.md screen 6): the app and its version, the
   decoders' versions (TEE VP9 and TEE HEVC from their building blocks' headers; libopus and FAAD2 as
   player/third_party/ORIGIN.md builds them; V0.0.2: minimp3, dr_flac, stb_vorbis, stb_image), the formats, the
   controls, and the credits - Lato and Source Code Pro (SIL Open Font License 1.1; the full text is OFL.txt next to the
   EBOOT), libopus (BSD), FAAD2 (GPL, with the notice its licence asks for), the single-file libraries (CC0 / public
   domain or MIT / MIT-0), the app itself (GPL 3.0). Three cards; left / right move the focus between them, up / down
   scroll the focused one when its text is longer than the card. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ui.h"
#include "../../../hevc/baustein/tee_hevc/tee_hevc.h"
#include "../../../vp9/baustein/tee_vp9/tee_vp9.h"

#define OPUS_VERSION  "1.5.2"             /* player/third_party/ORIGIN.md */
#define FAAD2_VERSION "2.11.2"
#define TOP     184.0f
#define CW      560.0f
#define GAP     24.0f
#define CH      768.0f
#define NCARD   3

static int focus;
static ui_tween ring[NCARD], scroll[NCARD];
static float content_h[NCARD];
static int64_t nudge_t0;
static int nudge_dir;

static float card_x(int i)
{
	return UI_SAFE_X + (float)i * (CW + GAP);
}

/* a section's label, in capitals as the browser's (ASCII letters; the labels have no others) */
static float section(float x, float y, const char *s, int draw)
{
	char b[64];
	int i;

	for (i = 0; s[i] && i < (int)sizeof(b) - 1; i++)
		b[i] = (char)(s[i] >= 'a' && s[i] <= 'z' ? s[i] - 32 : s[i]);
	b[i] = 0;
	if (draw)
		ui_text_mid(UI_TY_BADGE, x, y + 12.0f, 0.0f, MP_ALIGN_LEFT, UI_MUTED, b);
	return y + 40.0f;
}

static float pair(float x, float y, float w, const char *left, const char *right, int chip, int draw)
{
	if (draw) {
		ui_text_mid(UI_TY_BODY, x, y + 22.0f, w * 0.55f, MP_ALIGN_LEFT, UI_TEXT, left);
		if (chip) {
			const float cw = ui_chip(0.0f, 0.0f, right, 0, 0, 0);

			ui_chip(x + w - cw, y + 22.0f, right, ui_alpha(UI_TEAL, 0.22f), UI_TEXT, 1);
		} else
			ui_text_mid(UI_TY_CAPTION, x + w, y + 22.0f, w * 0.45f, MP_ALIGN_RIGHT, UI_TEXT2, right);
	}
	return y + 52.0f;
}

/* the cards' contents from (x, y), width w; returns the height used */
static float card_app(float x, float y, float w, int draw)
{
	const float y0 = y;
	char v[48], vv[112];
	int lines;

	if (draw) {
		ui_fill_v(x, y, 96.0f, 96.0f, 24.0f, UI_TEAL, UI_VIOLET);
		ui_icon_mid(MP_ICON_PLAY, x + 48.0f + 3.0f, y + 48.0f, 56.0f, 0x0B1020FFu);
		ui_text_mid(UI_TY_HEADING, x + 96.0f + 24.0f, y + 30.0f, w - 120.0f, MP_ALIGN_LEFT, UI_TEXT, ui_s(S_APP_NAME));
		snprintf(v, sizeof(v), ui_s(S_VERSION_FMT), UI_VERSION);
		snprintf(vv, sizeof(vv), "PlayStation 3 \xC2\xB7 %s", v);
		ui_text_mid(UI_TY_CAPTION, x + 96.0f + 24.0f, y + 72.0f, w - 120.0f, MP_ALIGN_LEFT, UI_TEXT2, vv);
	}
	y += 96.0f + 32.0f + ui_cap(MP_FONT_REGULAR, 26.0f);
	lines = ui_text_wrap(UI_TY_CAPTION, x, y, w, 38.0f, 4, UI_TEXT2, ui_s(S_INFO_APP_D), draw);
	y += (float)(lines - 1) * 38.0f + 32.0f;
	y = section(x, y, ui_s(S_INFO_DECODERS), draw);
	y = pair(x, y, w, "TEE VP9", TEE_VP9_VERSION, 1, draw);
	y = pair(x, y, w, "TEE HEVC", TEE_HEVC_VERSION, 1, draw);
	snprintf(vv, sizeof(vv), "libopus %s", OPUS_VERSION);
	y = pair(x, y, w, "Opus", vv, 0, draw);
	snprintf(vv, sizeof(vv), "FAAD2 %s", FAAD2_VERSION);
	y = pair(x, y, w, "AAC", vv, 0, draw);
	/* V0.0.2: the sound files' and the pictures' (player/third_party/ORIGIN.md) */
	y = pair(x, y, w, "MP3", "minimp3", 0, draw);
	y = pair(x, y, w, "FLAC", "dr_flac", 0, draw);
	y = pair(x, y, w, "Vorbis", "stb_vorbis", 0, draw);
	y = pair(x, y, w, ui_lang() == UI_LANG_EN ? "Pictures" : "Bilder", "stb_image 2.34", 0, draw);
	y += 16.0f;
	y = section(x, y, ui_s(S_INFO_FORMATS), draw);
	lines = ui_text_wrap(UI_TY_CAPTION, x, y + 12.0f, w, 38.0f, 4, UI_TEXT2, ui_s(S_INFO_FORMATS_D), draw);
	y += 12.0f + (float)(lines - 1) * 38.0f + 12.0f;
	return y - y0;
}

static float card_controls(float x, float y, float w, int draw)
{
	static const int keys[7] = { MP_KEY_OK, MP_KEY_BACK, MP_KEY_OPTIONS, UI_HINT_LR, UI_HINT_L1R1, MP_KEY_PLAY,
		                         UI_HINT_UD };
	static const int text[7] = { S_CTL_OK, S_CTL_BACK, S_CTL_OPTIONS, S_CTL_LR, S_CTL_L1R1, S_CTL_START,
		                         S_CTL_UD };
	const float y0 = y;
	int i;

	if (draw)
		ui_text_mid(UI_TY_HEADING, x, y + 24.0f, w, MP_ALIGN_LEFT, UI_TEXT, ui_s(S_INFO_CONTROLS));
	y += 80.0f;
	for (i = 0; i < 7; i++) {
		if (draw) {
			ui_pad_key(keys[i], x, y + 28.0f, 44.0f, UI_TEXT, 1);
			ui_text_mid(UI_TY_BODY, x + 152.0f, y + 28.0f, w - 152.0f, MP_ALIGN_LEFT, UI_TEXT2, ui_s(text[i]));
			if (i < 6)
				ui_fill(x, y + 68.0f, w, 2.0f, 1.0f, 0xFFFFFF0Au);
		}
		y += 80.0f;
	}
	return y - y0;
}

static float card_credits(float x, float y, float w, int draw)
{
	static const int title[5] = { S_CR_FONTS, S_CR_OPUS, S_CR_FAAD, S_CR_SINGLE, S_CR_APP };
	static const int desc[5] = { S_CR_FONTS_D, S_CR_OPUS_D, S_CR_FAAD_D, S_CR_SINGLE_D, S_CR_APP_D };
	const float y0 = y;
	int i, lines;

	if (draw)
		ui_text_mid(UI_TY_HEADING, x, y + 24.0f, w, MP_ALIGN_LEFT, UI_TEXT, ui_s(S_INFO_CREDITS));
	y += 80.0f;
	for (i = 0; i < 5; i++) {
		if (draw)
			ui_text_mid(UI_TY_BODY, x, y + 16.0f, w, MP_ALIGN_LEFT, UI_TEXT, ui_s(title[i]));
		y += 48.0f + ui_cap(MP_FONT_REGULAR, 26.0f) * 0.5f;
		lines = ui_text_wrap(UI_TY_CAPTION, x, y, w, 36.0f, 5, UI_TEXT2, ui_s(desc[i]), draw);
		y += (float)(lines - 1) * 36.0f + 40.0f;
	}
	return y - y0;
}

static float card_content(int i, float x, float y, float w, int draw)
{
	return i == 0 ? card_app(x, y, w, draw) : i == 1 ? card_controls(x, y, w, draw) : card_credits(x, y, w, draw);
}

static float max_scroll(int i)
{
	const float room = CH - 2.0f * UI_PAD;

	return content_h[i] > room ? content_h[i] - room : 0.0f;
}

static void enter(int dir)
{
	int i;

	if (dir > 0)
		focus = 0;
	for (i = 0; i < NCARD; i++) {
		ui_tween_set(&ring[i], i == focus ? 1.0f : 0.0f);
		ui_tween_set(&scroll[i], 0.0f);
		content_h[i] = card_content(i, 0.0f, 0.0f, CW - 2.0f * UI_PAD, 0);
	}
}

static void key(const ui_key *k)
{
	switch (k->key) {
	case MP_KEY_LEFT:
	case MP_KEY_RIGHT: {
		const int f = focus + (k->key == MP_KEY_LEFT ? -1 : 1);

		if (f < 0 || f >= NCARD) {
			nudge_t0 = ui_f.now;
			nudge_dir = k->key == MP_KEY_LEFT ? -1 : 1;
			break;
		}
		ui_tween_to(&ring[focus], 0.0f, UI_T_FOCUS);
		focus = f;
		ui_tween_to(&ring[focus], 1.0f, UI_T_FOCUS);
		ui_sound(MP_SND_MOVE, "info focus");
		break;
	}
	case MP_KEY_UP:
	case MP_KEY_DOWN: {
		const float s = scroll[focus].to + (k->key == MP_KEY_UP ? -96.0f : 96.0f);
		const float t = ui_clampf(s, 0.0f, max_scroll(focus));

		if (t != scroll[focus].to) {
			ui_tween_to(&scroll[focus], t, UI_T_SCREEN);
			ui_sound(MP_SND_MOVE, "info scroll");
		}
		break;
	}
	case MP_KEY_BACK:
		if (!k->repeat) {
			ui_sound(MP_SND_BACK, "info back");
			ui_nav_pop("back");
		}
		break;
	default:
		break;
	}
}

static void draw(void)
{
	ui_hint h[3];
	int i, nh = 0;

	ui_header(ui_s(S_INFO));
	for (i = 0; i < NCARD; i++) {
		float x = card_x(i);
		const float f = ui_tween_get(&ring[i]), sc = ui_tween_get(&scroll[i]);

		if (i == focus && nudge_t0 && ui_f.now - nudge_t0 < 260000) {
			const float t = (float)(ui_f.now - nudge_t0) / 260000.0f;

			x += (float)nudge_dir * 10.0f * sinf(3.14159265f * t) * (1.0f - t);
		}
		ui_card(x, TOP, CW, CH, f);
		ui_clip_push(x + 8.0f, TOP + 8.0f, CW - 16.0f, CH - 16.0f);
		content_h[i] = card_content(i, x + UI_PAD, TOP + UI_PAD - sc, CW - 2.0f * UI_PAD, 1);
		ui_clip_pop();
		if (max_scroll(i) > 0.0f) {          /* a thin bar: there is more */
			const float room = CH - 2.0f * UI_PAD, th = room * room / content_h[i];
			const float ty = TOP + UI_PAD + (room - th) * sc / max_scroll(i);

			ui_fill(x + CW - 12.0f, ty, 4.0f, th, 2.0f, ui_alpha(0xFFFFFFFFu, 0.15f + 0.2f * f));
		}
	}
	h[nh].key = UI_HINT_LR;
	h[nh++].label = ui_s(S_CARD);
	if (max_scroll(focus) > 0.0f) {
		h[nh].key = UI_HINT_UD;
		h[nh++].label = ui_s(S_SCROLL);
	}
	h[nh].key = MP_KEY_BACK;
	h[nh++].label = ui_s(S_BACK);
	ui_hints(h, nh, UI_SAFE_R, UI_SAFE_B - 20.0f, 1.0f);
}

static void state(char *b, int n)
{
	static const char *const names[NCARD] = { "app", "controls", "licences" };

	snprintf(b, (size_t)n, "focus=%s vp9=%s hevc=%s", names[focus], TEE_VP9_VERSION, TEE_HEVC_VERSION);
}

const ui_screen scr_info = { "info", 0, enter, NULL, NULL, key, NULL, draw, state };
