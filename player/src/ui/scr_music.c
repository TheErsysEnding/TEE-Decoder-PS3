/* scr_music.c - TEE Media Player PS3: the music player (V0.0.2) over the music session of ui_music.c.

   On the left the title's generated cover (its colours from the title, the note), large; it settles a little smaller
   while the music is paused. On the right the title, the artist and the album (the tags, else the file's name), the
   sound's chips (codec, rate, channels, the place in the queue), the progress with its times (the seek target while
   seeking), and the transport: shuffle, previous, play / pause, next, repeat (off / all / one) - shuffle and repeat
   lit in the accent when on. Below, the next titles of the play order. The cover's colour glows softly behind it all.

   Keys: OK / START play and pause, left / right seek 10 s, L1 / R1 the previous / next title, triangle shuffle,
   square repeat, BACK back - the music plays on (the mini bar on home and in the gallery). At the queue's end (repeat
   off) the first title waits: OK starts it again. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ui.h"

#define COVER_X   144.0f
#define COVER_Y   184.0f
#define COVER_S   560.0f
#define INFO_X    824.0f
#define INFO_W    (UI_SAFE_R - INFO_X)
#define BAR_Y     568.0f
#define TRANS_Y   684.0f
#define NEXT_Y    832.0f

static ui_tween cover_k, pulse[5];
static int last_paused = -1;
static int64_t nudge_t0;

static void enter(int dir)
{
	int i;

	(void)dir;
	ui_tween_set(&cover_k, ui_music_paused() ? 0.0f : 1.0f);
	for (i = 0; i < 5; i++)
		ui_tween_set(&pulse[i], 0.0f);
	last_paused = -1;
}

/* a transport button lights up a moment when its key is pressed */
static void press(int b)
{
	ui_tween_set(&pulse[b], 1.0f);
	ui_tween_to(&pulse[b], 0.0f, 420000);
}

static void key(const ui_key *k)
{
	switch (k->key) {
	case MP_KEY_OK:
	case MP_KEY_PLAY:
		if (k->repeat)
			break;
		press(2);
		ui_music_toggle(k->key == MP_KEY_OK ? "OK in the music player" : "START in the music player");
		break;
	case MP_KEY_LEFT:
	case MP_KEY_RIGHT:
		if (ui_music_active() && ui_music_state() != MP_PLAYER_OPENING)
			ui_music_seek(k->key == MP_KEY_LEFT ? -10000000 : 10000000);
		else
			nudge_t0 = ui_f.now;
		break;
	case MP_KEY_L1:                       /* (one title a press: a held key does not open and close players in a row) */
		if (k->repeat)
			break;
		press(1);
		ui_music_prev("L1");
		break;
	case MP_KEY_R1:
		if (k->repeat)
			break;
		press(3);
		ui_music_next("R1");
		break;
	case MP_KEY_OPTIONS:
		if (k->repeat)
			break;
		press(0);
		ui_music_shuffle_toggle();
		break;
	case MP_KEY_EXTRA:
		if (k->repeat)
			break;
		press(4);
		ui_music_repeat_cycle();
		break;
	case MP_KEY_BACK:
		if (!k->repeat) {
			ui_sound(MP_SND_BACK, "music player back");
			ui_nav_pop("back");
		}
		break;
	default:
		break;
	}
}

static void update(void)
{
	const int paused = !ui_music_active() || ui_music_paused();

	if (paused != last_paused) {
		ui_tween_to(&cover_k, paused ? 0.0f : 1.0f, UI_T_SCREEN + 120000);
		last_paused = paused;
	}
}

/* ---- drawing ------------------------------------------------------------------------------------------------------- */
static void upper(char *s)
{
	for (; *s; s++)
		if (*s >= 'a' && *s <= 'z')
			*s = (char)(*s - 32);
}

static void draw_bar(void)
{
	const int64_t dur = ui_music_duration(), pos = ui_music_position();
	const float p = dur > 0 ? ui_clampf((float)((double)pos / (double)dur), 0.0f, 1.0f) : 0.0f;
	const float x = INFO_X, w = INFO_W, h = 8.0f, kx = x + w * p;
	char a[32], b[32];

	ui_fill(x, BAR_Y, w, h, h * 0.5f, UI_TRACK);
	if (p > 0.0f)
		ui_accent_pill(x, BAR_Y, h + (w - h) * p, h, 0.0f, p, 1.0f);
	if (ui_music_seeking()) {
		ui_circle(kx, BAR_Y + h * 0.5f, 22.0f, 12.0f, ui_alpha(UI_VIOLET, 0.5f));
		ui_circle(kx, BAR_Y + h * 0.5f, 13.0f, 0.0f, ui_accent_at(p));
		ui_circle(kx, BAR_Y + h * 0.5f, 6.0f, 0.0f, UI_TEXT);
	} else if (ui_music_active()) {
		ui_circle(kx, BAR_Y + h * 0.5f + 2.0f, 14.0f, 8.0f, 0x00000066u);
		ui_circle(kx, BAR_Y + h * 0.5f, 12.0f, 0.0f, UI_TEXT);
	}
	ui_fmt_time(a, (int)sizeof(a), pos);
	ui_text_mid(UI_TY_CAPTION, x, BAR_Y + 48.0f, 0.0f, MP_ALIGN_LEFT, ui_music_seeking() ? UI_TEXT : UI_TEXT2, a);
	if (dur > 0) {
		ui_fmt_time(b, (int)sizeof(b), dur);
		ui_text_mid(UI_TY_CAPTION, x + w, BAR_Y + 48.0f, 0.0f, MP_ALIGN_RIGHT, UI_TEXT2, b);
	}
}

/* a round button: icon, lit (an accent ring and tint) when `on`, a flash when pressed */
static void button(float cx, float cy, float r, int icon, float isize, int on, float flash)
{
	if (on) {
		ui_circle(cx, cy, r, 0.0f, ui_alpha(UI_TEAL, 0.16f));
		ui_stroke(cx - r, cy - r, 2.0f * r, 2.0f * r, r, 2.0f, ui_alpha(UI_TEAL, 0.55f));
	} else
		ui_circle(cx, cy, r, 0.0f, 0xFFFFFF0Du);
	if (flash > 0.004f)
		ui_circle(cx, cy, r + 10.0f * flash, 12.0f, ui_alpha(UI_TEXT, 0.22f * flash));
	ui_icon_mid(icon, cx, cy, isize, on ? ui_accent_at(0.15f) : UI_TEXT);
}

static void draw_transport(void)
{
	const float cx = INFO_X + INFO_W * 0.5f, cy = TRANS_Y;
	const int paused = !ui_music_active() || ui_music_paused();
	const int rep = ui_music_repeat();
	const float big = 64.0f;

	button(cx - 360.0f, cy, 40.0f, MP_ICON_SHUFFLE, 40.0f, ui_music_shuffle(), ui_tween_get(&pulse[0]));
	button(cx - 190.0f, cy, 46.0f, MP_ICON_PREV, 40.0f, 0, ui_tween_get(&pulse[1]));
	/* play / pause: the accent's disc */
	{
		const float fl = ui_tween_get(&pulse[2]);

		ui_soft(cx - big, cy - big + 10.0f, 2.0f * big, 2.0f * big, big, 28.0f, ui_alpha(UI_VIOLET, 0.40f));
		ui_fill_v(cx - big, cy - big, 2.0f * big, 2.0f * big, big, UI_TEAL, UI_VIOLET);
		if (fl > 0.004f)
			ui_circle(cx, cy, big + 12.0f * fl, 14.0f, ui_alpha(UI_TEXT, 0.25f * fl));
		ui_icon_mid(paused ? MP_ICON_PLAY : MP_ICON_PAUSE, cx + (paused ? 4.0f : 0.0f), cy, 60.0f, 0x0B1020FFu);
	}
	button(cx + 190.0f, cy, 46.0f, MP_ICON_NEXT, 40.0f, 0, ui_tween_get(&pulse[3]));
	button(cx + 360.0f, cy, 40.0f, rep == UI_REPEAT_ONE ? MP_ICON_REPEAT_ONE : MP_ICON_REPEAT, 40.0f, rep != UI_REPEAT_OFF,
	       ui_tween_get(&pulse[4]));
	/* the modes in words under their buttons */
	ui_text_mid_sized(MP_FONT_BOLD, 18.0f, 1.2f, cx - 360.0f, cy + 64.0f, 0.0f, MP_ALIGN_CENTER,
	                  ui_music_shuffle() ? ui_accent_at(0.15f) : UI_MUTED, ui_s(S_SHUFFLE));
	ui_text_mid_sized(MP_FONT_BOLD, 18.0f, 1.2f, cx + 360.0f, cy + 64.0f, 0.0f, MP_ALIGN_CENTER,
	                  rep ? ui_accent_at(0.15f) : UI_MUTED, ui_s(rep == UI_REPEAT_ONE ? S_REPEAT_ONE : S_REPEAT));
}

static void draw_next(void)
{
	const float y = NEXT_Y, w = (UI_SAFE_R - UI_SAFE_X - 2.0f * 24.0f) / 3.0f;
	int k;

	ui_text_mid(UI_TY_BADGE, UI_SAFE_X, y - 26.0f, 0.0f, MP_ALIGN_LEFT, UI_MUTED, ui_s(S_UP_NEXT));
	for (k = 0; k < 3; k++) {
		const ui_track *t = ui_music_upcoming(k);
		const float x = UI_SAFE_X + (float)k * (w + 24.0f);
		char d[32];
		float dw = 0.0f;

		if (!t) {
			if (k == 0) {
				ui_text_mid(UI_TY_CAPTION, x, y + 40.0f, w, MP_ALIGN_LEFT, UI_MUTED, ui_s(S_QUEUE_END));
			}
			break;
		}
		ui_fill(x, y, w, 80.0f, 20.0f, 0xFFFFFF0Au);
		ui_cover(x + 8.0f, y + 8.0f, 64.0f, 14.0f, ui_music_title_of(t), 1.0f);
		if (t->duration_us > 0) {
			ui_fmt_time(d, (int)sizeof(d), t->duration_us);
			dw = ui_text_mid(UI_TY_CAPTION, x + w - 20.0f, y + 40.0f, 0.0f, MP_ALIGN_RIGHT, UI_MUTED, d) + 16.0f;
		}
		ui_text_mid(UI_TY_BODY, x + 88.0f, y + 26.0f, w - 88.0f - 20.0f - dw, MP_ALIGN_LEFT, UI_TEXT,
		            ui_music_title_of(t));
		ui_text_mid(UI_TY_CAPTION, x + 88.0f, y + 58.0f, w - 88.0f - 20.0f - dw, MP_ALIGN_LEFT, UI_TEXT2,
		            t->artist[0] ? t->artist : ui_s(S_UNKNOWN_ARTIST));
	}
}

static void draw(void)
{
	const ui_track *t = ui_music_current();
	const float k = ui_ease_in_out_cubic(ui_tween_get(&cover_k));
	const float cs = COVER_S * (0.92f + 0.08f * k);
	const mp_player_status *st = ui_music_status();
	ui_hint h[6];
	char top[256], v[48];
	float y;
	int idx, count, lines;

	if (!t) {
		ui_header(ui_s(S_MUSIC));
		ui_text_mid(UI_TY_HEADING, UI_W * 0.5f, 540.0f, 1200.0f, MP_ALIGN_CENTER, UI_TEXT2, ui_s(S_EMPTY_MUSIC));
		h[0].key = MP_KEY_BACK;
		h[0].label = ui_s(S_BACK);
		ui_hints(h, 1, UI_SAFE_R, UI_SAFE_B - 20.0f, 1.0f);
		return;
	}
	/* the cover's colour, softly behind everything */
	{
		uint32_t a, b;

		ui_tint(ui_music_title_of(t), 1, &a, &b);
		ui_glow(COVER_X + COVER_S * 0.5f, COVER_Y + COVER_S * 0.5f, ui_alpha(ui_mix(a, b, 0.5f), 0.12f + 0.04f * k));
	}
	/* the header: where the queue comes from, and the clock */
	idx = ui_music_index(&count);
	snprintf(top, sizeof(top), "%s", ui_s(S_MUSIC));
	ui_text_mid(UI_TY_TITLE, UI_SAFE_X, 104.0f, 0.0f, MP_ALIGN_LEFT, UI_TEXT, top);
	{
		const float tw = ui_text_w(UI_TY_TITLE, top);
		char src[200];

		snprintf(src, sizeof(src), "%s \xC2\xB7 ", ui_music_source());
		snprintf(v, sizeof(v), ui_s(S_OF_FMT), idx + 1, count);
		ui_text_mid(UI_TY_BODY, UI_SAFE_X + tw + 28.0f, 108.0f, 0.0f, MP_ALIGN_LEFT, UI_TEXT2, src);
		ui_text_mid(UI_TY_BODY, UI_SAFE_X + tw + 28.0f + ui_text_w(UI_TY_BODY, src), 108.0f, 0.0f, MP_ALIGN_LEFT, UI_MUTED, v);
	}
	ui_clock(UI_SAFE_R, 104.0f, UI_TY_HEADING, UI_TEXT2);
	/* the cover */
	ui_cover(COVER_X + (COVER_S - cs) * 0.5f, COVER_Y + (COVER_S - cs) * 0.5f, cs, 36.0f, ui_music_title_of(t), 1.0f);
	/* the title (two lines at most), the artist, the album */
	y = COVER_Y + 36.0f + ui_cap(MP_FONT_LIGHT, 72.0f);
	lines = ui_text_wrap(UI_TY_DISPLAY, INFO_X, y, INFO_W, 84.0f, 2, UI_TEXT, ui_music_title_of(t), 1);
	y += (float)(lines - 1) * 84.0f + 64.0f;
	ui_text_mid(UI_TY_HEADING, INFO_X, y, INFO_W, MP_ALIGN_LEFT, ui_accent_at(0.12f),
	            t->artist[0] ? t->artist : ui_s(S_UNKNOWN_ARTIST));
	y += 56.0f;
	if (t->album[0])
		ui_text_mid(UI_TY_BODY, INFO_X, y, INFO_W, MP_ALIGN_LEFT, UI_TEXT2, t->album);
	/* the sound's chips */
	{
		char c[4][48];
		const char *cc[4];
		float cx = INFO_X;
		int nc = 0, i;
		const mp_track *a = ui_music_active() ? st->audio : NULL;

		if (a && a->codec_name[0])
			ui_copy(c[nc], 48, a->codec_name);
		else
			ui_copy(c[nc], 48, t->codec);
		upper(c[nc]);
		if (c[nc][0])
			nc++;
		if (a && a->sample_rate > 0) {
			if (a->sample_rate % 1000)
				snprintf(c[nc++], 48, "%d,%d KHZ", a->sample_rate / 1000, a->sample_rate % 1000 / 100);
			else
				snprintf(c[nc++], 48, "%d KHZ", a->sample_rate / 1000);
			if (ui_lang() == UI_LANG_EN && strchr(c[nc - 1], ','))
				*strchr(c[nc - 1], ',') = '.';
		}
		if (a && a->channels > 0) {
			snprintf(c[nc], 48, "%s", ui_s(a->channels == 1 ? S_MONO : S_STEREO));
			upper(c[nc++]);
		}
		for (i = 0; i < nc; i++) {
			cc[i] = c[i];
			cx += ui_chip(cx, BAR_Y - 64.0f, cc[i], i == 0 ? ui_alpha(UI_TEAL, 0.22f) : UI_CHIP_FILL,
			              i == 0 ? UI_TEXT : UI_TEXT2, 1) + 12.0f;
		}
		if (ui_music_state() == MP_PLAYER_OPENING && ui_music_active()) {
			ui_spinner(cx + 24.0f, BAR_Y - 64.0f, 12.0f, 0x141C30FFu);
		}
	}
	draw_bar();
	draw_transport();
	draw_next();
	/* the hints */
	h[0].key = MP_KEY_OK;
	h[0].label = ui_s(ui_music_active() && !ui_music_paused() ? S_PAUSE : S_PLAY);
	h[1].key = UI_HINT_LR;
	h[1].label = "10 s";
	h[2].key = UI_HINT_L1R1;
	h[2].label = ui_s(S_TRACK);
	h[3].key = MP_KEY_OPTIONS;
	h[3].label = ui_s(S_SHUFFLE);
	h[4].key = MP_KEY_EXTRA;
	h[4].label = ui_s(S_REPEAT);
	h[5].key = MP_KEY_BACK;
	h[5].label = ui_s(S_BACK);
	ui_hints(h, 6, UI_SAFE_R, UI_SAFE_B - 20.0f, 1.0f);
	(void)nudge_t0;
}

static void state(char *b, int len)
{
	static const char *const sn[] = { "opening", "playing", "paused", "buffering", "seeking", "ended", "failed" };
	const ui_track *t = ui_music_current();
	const int s = ui_music_state();
	int idx, count;
	char p[32];

	if (!t) {
		snprintf(b, (size_t)len, "no queue");
		return;
	}
	idx = ui_music_index(&count);
	ui_fmt_time(p, (int)sizeof(p), ui_music_position());
	snprintf(b, (size_t)len, "title=\"%s\" artist=\"%s\" %s%s pos=%s shuffle=%s repeat=%s n=%d/%d", ui_music_title_of(t),
	         t->artist, ui_music_active() ? (s >= 0 && s <= MP_PLAYER_FAILED ? sn[s] : "?") : "stopped",
	         ui_music_seeking() ? " seeking" : "", p, ui_music_shuffle() ? "on" : "off",
	         ui_music_repeat() == UI_REPEAT_ONE ? "one" : ui_music_repeat() ? "all" : "off", idx + 1, count);
}

const ui_screen scr_music = { "music", 0, enter, NULL, NULL, key, update, draw, state };
