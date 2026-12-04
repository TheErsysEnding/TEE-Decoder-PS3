/* scr_start.c - TEE Media Player PS3: the start (ARCHITECTURE.md screen 1, about 1.6 s): "TEE" and "Media Player"
   fade and scale in, an accent line sweeps between them, the startup sound plays; then the home screen. Any key goes
   on at once. */
#include <stdio.h>

#include "ui.h"

#define WORD_SIZE   152.0f                /* the word mark: Lato Light, widely tracked */
#define WORD_TRACK  28.0f
#define LINE_W      344.0f

static int64_t t0;
static int done;

static void go_home(const char *why)
{
	if (done)
		return;
	done = 1;
	ui_nav_replace(&scr_home, why);
}

static void enter(int dir)
{
	(void)dir;
	t0 = ui_f.now;
	done = 0;
	ui_sound(MP_SND_STARTUP, "the app starts");
}

static void key(const ui_key *k)
{
	if (!k->repeat)
		go_home("a key");
}

static void update(void)
{
	if (ui_f.now - t0 >= UI_T_START)
		go_home("start done");
}

static void draw(void)
{
	const float a1 = ui_ease_out_cubic(ui_phase(t0, 650000));
	const float a2 = ui_ease_in_out_cubic(ui_phase(t0 + 250000, 700000));
	const float a3 = ui_ease_out_cubic(ui_phase(t0 + 450000, 550000));
	const float a4 = ui_ease_out_cubic(ui_phase(t0 + 750000, 500000));
	const float cx = UI_W * 0.5f;
	char v[32];

	/* "TEE": scales from 94 % and fades in */
	if (a1 > 0.0f) {
		const float s = 0.94f + 0.06f * a1, size = WORD_SIZE * s, tr = WORD_TRACK * s;
		/* (the tracking after the last letter is not part of the word: it is centred without it) */
		const float w = ui_text_w_sized(MP_FONT_LIGHT, size, tr, "TEE") - tr;

		ui_text_mid_sized(MP_FONT_LIGHT, size, tr, cx - w * 0.5f, 456.0f, 0.0f, MP_ALIGN_LEFT, ui_alpha(UI_TEXT, a1),
		                  "TEE");
	}
	/* the accent line sweeps open from the middle, a light running along it */
	if (a2 > 0.0f) {
		const float w = LINE_W * a2, x = cx - w * 0.5f;

		ui_soft(x - 8.0f, 556.0f - 10.0f, w + 16.0f, 24.0f, 12.0f, 24.0f, ui_alpha(UI_TEAL, 0.35f * a2));
		ui_accent_pill(x, 552.0f, w, 4.0f, 0.5f - 0.5f * a2, 0.5f + 0.5f * a2, 1.0f);
		if (a2 < 1.0f)
			ui_circle(x + w, 554.0f, 6.0f, 8.0f, ui_alpha(0xFFFFFFFFu, 0.8f * (1.0f - a2)));
	}
	/* "Media Player" rises 16 units into place */
	if (a3 > 0.0f)
		ui_text_mid(UI_TY_TITLE, cx, 640.0f + 16.0f * (1.0f - a3), 0.0f, MP_ALIGN_CENTER, ui_alpha(UI_TEXT2, a3),
		            "Media Player");
	if (a4 > 0.0f) {
		snprintf(v, sizeof(v), "PLAYSTATION 3  \xC2\xB7  V%s", UI_VERSION);
		ui_text_mid(UI_TY_BADGE, cx, UI_SAFE_B - 24.0f, 0.0f, MP_ALIGN_CENTER, ui_alpha(UI_MUTED, a4), v);
	}
}

static void state(char *b, int n)
{
	snprintf(b, (size_t)n, "%s", ui_f.now - t0 < 650000 ? "intro" : "title");
}

const ui_screen scr_start = { "start", 0, enter, NULL, NULL, key, update, draw, state };
