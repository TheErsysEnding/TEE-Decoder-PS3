/* ui_widgets.c - TEE Media Player PS3: the design system's pieces (ARCHITECTURE.md "Design system"): the background
   with its drifting glows, surfaces, cards with their focus (scale, accent ring, glow), the focused list row, chips,
   switches, sliders, the spinner, the pad's buttons for the hints, the header with the clock. The screens build
   from these, so that the same thing looks the same everywhere. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ui.h"

#define PI_F 3.14159265f

/* ---- the background --------------------------------------------------------------------------------------------- */
void ui_background(int64_t now)
{
	static int64_t frozen;
	float t;
	const uint32_t teal = ui_alpha(UI_TEAL, UI_GLOW_ALPHA), violet = ui_alpha(UI_VIOLET, UI_GLOW_ALPHA);
	const float tx = ui_f.tx, ty = ui_f.ty;

	if (!ui_f.paused_anim)
		frozen = now;
	t = (float)(frozen % UI_GLOW_CYCLE_US) / (float)UI_GLOW_CYCLE_US * 2.0f * PI_F;
	ui_f.tx = ui_f.ty = 0.0f;             /* (the background never slides with a screen) */
	ui_fill_v(0.0f, 0.0f, UI_W, UI_H, 0.0f, UI_BG_TOP, UI_BG_BOTTOM);
	/* two slow figures of eight, a third of a cycle apart */
	ui_glow(400.0f + 150.0f * sinf(t), 240.0f + 70.0f * sinf(2.0f * t), teal);
	ui_glow(1520.0f + 160.0f * sinf(t + 2.1f), 840.0f + 80.0f * sinf(2.0f * t + 4.2f), violet);
	ui_f.tx = tx;
	ui_f.ty = ty;
}

/* ---- surfaces and cards ------------------------------------------------------------------------------------------- */
void ui_surface(float x, float y, float w, float h, float r)
{
	ui_soft(x + 8.0f, y + UI_SHADOW_DY, w - 16.0f, h, r, UI_SHADOW_SOFT, UI_SHADOW);
	ui_fill(x, y, w, h, r, UI_SURFACE);
	ui_stroke(x, y, w, h, r, UI_LINE_W, UI_SURFACE_LINE);
}

void ui_card(float x, float y, float w, float h, float f)
{
	const float r = UI_R_CARD;

	f = ui_clampf(f, 0.0f, 1.0f);
	ui_soft(x + 8.0f, y + UI_SHADOW_DY, w - 16.0f, h, r, UI_SHADOW_SOFT, UI_SHADOW);
	if (f > 0.004f) {
		/* the glow: the accent's two ends above and below, soft 24, together about half strong */
		ui_soft(x - 2.0f, y - 6.0f, w + 4.0f, h + 4.0f, r + 2.0f, UI_FOCUS_GLOW, ui_alpha(UI_TEAL, 0.38f * f));
		ui_soft(x - 2.0f, y + 2.0f, w + 4.0f, h + 4.0f, r + 2.0f, UI_FOCUS_GLOW, ui_alpha(UI_VIOLET, 0.38f * f));
		/* the ring: the gradient under an opaque body 4 units smaller */
		ui_fill_v(x, y, w, h, r, ui_alpha(UI_TEAL, f), ui_alpha(UI_VIOLET, f));
		ui_fill(x + UI_FOCUS_RING, y + UI_FOCUS_RING, w - 2.0f * UI_FOCUS_RING, h - 2.0f * UI_FOCUS_RING,
		        r - UI_FOCUS_RING, ui_mix(UI_SURFACE, UI_SURFACE_FOCUS, f));
	} else
		ui_fill(x, y, w, h, r, UI_SURFACE);
	if (f < 0.996f)
		ui_stroke(x, y, w, h, r, UI_LINE_W, ui_alpha(UI_SURFACE_LINE, 1.0f - f));
}

void ui_row_focus(float x, float y, float w, float h, float a)
{
	if (!(a > 0.004f))
		return;
	ui_fill_v(x, y, w, h, UI_R_ROW, ui_alpha(UI_TEAL, UI_ROW_TINT_A * a), ui_alpha(UI_VIOLET, UI_ROW_TINT_A * a));
	ui_fill_v(x, y + 18.0f, UI_ACCENT_BAR, h - 36.0f, UI_ACCENT_BAR * 0.5f, ui_alpha(UI_TEAL, a),
	          ui_alpha(UI_VIOLET, a));
}

/* ---- chips -------------------------------------------------------------------------------------------------------- */
float ui_chip(float x, float cy, const char *s, uint32_t fill, uint32_t c, int draw)
{
	const ui_type *t = &ui_types[UI_TY_BADGE];
	const float tw = ui_text_w(UI_TY_BADGE, s) - t->tracking, w = tw + 32.0f;

	if (draw && s && *s) {
		ui_fill(x, cy - UI_CHIP_H * 0.5f, w, UI_CHIP_H, UI_CHIP_H * 0.5f, fill);
		ui_text_mid(UI_TY_BADGE, x + 16.0f, cy, 0.0f, MP_ALIGN_LEFT, c, s);
	}
	return w;
}

/* the gallery's small chips: 20-unit bold text (+1.2 tracking) in a 32-unit pill */
float ui_chip_s(float x, float cy, const char *s, uint32_t fill, uint32_t c, int draw)
{
	const float tr = 1.2f, size = 20.0f, h = 32.0f;
	const float tw = ui_text_w_sized(MP_FONT_BOLD, size, tr, s) - tr, w = tw + 24.0f;

	if (!s || !*s)
		return 0.0f;
	if (draw) {
		ui_fill(x, cy - h * 0.5f, w, h, h * 0.5f, fill);
		ui_text_mid_sized(MP_FONT_BOLD, size, tr, x + 12.0f, cy, 0.0f, MP_ALIGN_LEFT, c, s);
	}
	return w;
}

/* "NEU": dark text on the accent gradient, a pill like the chips */
float ui_badge_new(float x, float cy, float alpha)
{
	const char *s = ui_s(S_NEW_BADGE);
	const float tr = 1.5f, size = 20.0f, h = 32.0f;
	const float tw = ui_text_w_sized(MP_FONT_BOLD, size, tr, s) - tr, w = tw + 24.0f;

	if (!(alpha > 0.004f))
		return w;
	ui_alpha_push(alpha);
	ui_soft(x, cy - h * 0.5f + 3.0f, w, h, h * 0.5f, 10.0f, 0x00000059u);
	ui_accent_pill(x, cy - h * 0.5f, w, h, 0.0f, 1.0f, 1.0f);
	ui_text_mid_sized(MP_FONT_BOLD, size, tr, x + 12.0f, cy, 0.0f, MP_ALIGN_LEFT, 0x0B1020FFu, s);
	ui_alpha_pop();
	return w;
}

/* ---- switch and slider -------------------------------------------------------------------------------------------- */
void ui_switch(float x, float cy, float on, float focus)
{
	const float w = 72.0f, h = 40.0f, y = cy - h * 0.5f;
	const float kx = x + 20.0f + 32.0f * ui_ease_in_out_cubic(on);

	on = ui_clampf(on, 0.0f, 1.0f);
	ui_fill(x, y, w, h, h * 0.5f, ui_alpha(UI_TRACK, 1.0f - on * 0.5f));
	if (on > 0.004f)
		ui_accent_pill(x, y, w, h, 0.0f, 1.0f, on);
	if (focus > 0.004f)
		ui_circle(kx, cy, 22.0f, 10.0f, ui_alpha(0xFFFFFFFFu, 0.16f * focus));
	ui_circle(kx, cy + 2.0f, 16.0f, 6.0f, 0x00000059u);
	ui_circle(kx, cy, 16.0f, 0.0f, ui_mix(UI_TEXT2, UI_TEXT, 0.5f + 0.5f * on));
}

void ui_slider(float x, float cy, float w, float value, float focus)
{
	const float h = 8.0f, kx = x + w * ui_clampf(value, 0.0f, 1.0f);

	ui_fill(x, cy - h * 0.5f, w, h, h * 0.5f, UI_TRACK);
	if (kx - x > 0.5f)
		ui_accent_pill(x, cy - h * 0.5f, kx - x, h, 0.0f, value, 1.0f);
	if (focus > 0.004f)
		ui_circle(kx, cy, 24.0f, 12.0f, ui_alpha(ui_accent_at(value), 0.45f * focus));
	ui_circle(kx, cy + 2.0f, 14.0f, 6.0f, 0x00000059u);
	ui_circle(kx, cy, 14.0f, 0.0f, UI_TEXT);
}

/* ---- the spinner -------------------------------------------------------------------------------------------------- */
/* an arc of 300 degrees turning once in 1.1 s: overlapping dots (round ends, no seams), the head teal, the body
   violet, the tail fading into the disc behind it */
void ui_spinner(float cx, float cy, float r, uint32_t disc)
{
	const float sw = r * 0.2f, span = 300.0f / 180.0f * PI_F;
	const float head = (float)(ui_f.now % 1100000) / 1100000.0f * 2.0f * PI_F;
	const int n = (int)ceilf(r * span / (sw * 0.34f));
	int i;

	ui_circle(cx, cy + 4.0f, r + 18.0f, 16.0f, 0x00000066u);
	ui_circle(cx, cy, r + 18.0f, 0.0f, disc);
	for (i = 0; i <= n; i++) {
		const float f = (float)i / (float)n;               /* 0 the tail .. 1 the head */
		const float a = head - span * (1.0f - f) - PI_F * 0.5f;
		const uint32_t c = ui_mix(disc | 255u, ui_accent_at(1.0f - f), ui_smoothstep(0.0f, 0.7f, f));

		ui_circle(cx + r * cosf(a), cy + r * sinf(a), sw * 0.5f, 0.0f, c);
	}
}

/* ---- the pad's buttons -------------------------------------------------------------------------------------------- */
/* The console's own setting decides whether cross or circle confirms; the platform knows it (mp_plat.h). */
int ui_enter_is_cross(void)
{
	return mp_input_enter_cross() != 0;
}

/* a key's look in the hints: face buttons a disc with the symbol, shoulder keys and START a small label */
float ui_pad_key(int key, float x, float cy, float size, uint32_t c, int draw)
{
	const float r = size * 0.5f;
	const uint32_t disc = ui_alpha(0xFFFFFFFFu, 0.10f * (float)(c & 255u) / 255.0f);
	const char *label = NULL;
	int g = -1;

	switch (key) {
	case MP_KEY_OK: g = ui_enter_is_cross() ? UI_G_CROSS : UI_G_CIRCLE; break;
	case MP_KEY_BACK: g = ui_enter_is_cross() ? UI_G_CIRCLE : UI_G_CROSS; break;
	case MP_KEY_OPTIONS: g = UI_G_TRIANGLE; break;
	case MP_KEY_EXTRA: g = UI_G_SQUARE; break;
	case MP_KEY_L1: label = "L1"; break;
	case MP_KEY_R1: label = "R1"; break;
	case MP_KEY_L2: label = "L2"; break;
	case MP_KEY_R2: label = "R2"; break;
	case MP_KEY_PLAY: label = "START"; break;
	case MP_KEY_SELECT: label = "SELECT"; break;
	default: break;
	}
	if (g >= 0) {
		if (draw) {
			ui_circle(x + r, cy, r, 0.0f, disc);
			ui_glyph(g, x + r, cy, size * 0.9f, c);
		}
		return size;
	}
	if (label) {
		const float tw = ui_text_w(UI_TY_BADGE, label) - ui_types[UI_TY_BADGE].tracking;
		const float w = tw + 24.0f > size * 1.4f ? tw + 24.0f : size * 1.4f;

		if (draw) {
			ui_fill(x, cy - r, w, size, 10.0f, disc);
			ui_stroke(x, cy - r, w, size, 10.0f, 2.0f, ui_alpha(c, 0.35f));
			ui_text_mid(UI_TY_BADGE, x + (w - tw) * 0.5f, cy, 0.0f, MP_ALIGN_LEFT, c, label);
		}
		return w;
	}
	if (key == UI_HINT_LR || key == UI_HINT_UD) {
		const float w = size * 1.5f;

		if (draw) {
			const float s = size * 0.2f, mx = x + w * 0.5f;

			ui_fill(x, cy - r, w, size, r, disc);
			if (key == UI_HINT_LR) {
				ui_triangle(mx - s * 0.6f, cy - s, mx - s * 0.6f, cy + s, mx - s * 2.0f, cy, c);
				ui_triangle(mx + s * 0.6f, cy - s, mx + s * 0.6f, cy + s, mx + s * 2.0f, cy, c);
			} else {
				/* an up triangle on the left, a down triangle on the right, the same size as the left / right pair */
				ui_triangle(mx - s * 2.0f, cy + s * 0.7f, mx - s * 0.4f, cy + s * 0.7f, mx - s * 1.2f, cy - s * 0.7f, c);
				ui_triangle(mx + s * 0.4f, cy - s * 0.7f, mx + s * 2.0f, cy - s * 0.7f, mx + s * 1.2f, cy + s * 0.7f, c);
			}
		}
		return w;
	}
	if (key == UI_HINT_DPAD) {
		const float w = size * 1.5f;

		if (draw) {
			/* the left / right pair as UI_HINT_LR, between them a smaller up and down */
			const float s = size * 0.2f, mx = x + w * 0.5f, u = s * 0.62f;

			ui_fill(x, cy - r, w, size, r, disc);
			ui_triangle(mx - s * 1.0f, cy - s, mx - s * 1.0f, cy + s, mx - s * 2.4f, cy, c);
			ui_triangle(mx + s * 1.0f, cy - s, mx + s * 1.0f, cy + s, mx + s * 2.4f, cy, c);
			ui_triangle(mx - u, cy - s * 0.3f, mx + u, cy - s * 0.3f, mx, cy - s * 0.3f - u * 1.6f, c);
			ui_triangle(mx - u, cy + s * 0.3f, mx, cy + s * 0.3f + u * 1.6f, mx + u, cy + s * 0.3f, c);
		}
		return w;
	}
	if (key == UI_HINT_L1R1) {
		const float a = ui_pad_key(MP_KEY_L1, x, cy, size, c, draw);

		return a + 8.0f + ui_pad_key(MP_KEY_R1, x + a + 8.0f, cy, size, c, draw);
	}
	return 0.0f;
}

void ui_hints(const ui_hint *h, int n, float right, float cy, float alpha)
{
	const float ks = 36.0f, gap = 12.0f, space = 40.0f;
	uint32_t kc, lc;
	float w = 0.0f, x;
	int i;

	alpha *= 1.0f - ui_toast_alpha();
	if (!(alpha > 0.004f))
		return;
	kc = ui_alpha(UI_TEXT2, alpha);
	lc = ui_alpha(UI_TEXT2, alpha);
	for (i = 0; i < n; i++)
		w += ui_pad_key(h[i].key, 0.0f, 0.0f, ks, kc, 0) + gap + ui_text_w(UI_TY_CAPTION, h[i].label) +
		     (i + 1 < n ? space : 0.0f);
	x = right - w;
	for (i = 0; i < n; i++) {
		x += ui_pad_key(h[i].key, x, cy, ks, kc, 1) + gap;
		x += ui_text_mid(UI_TY_CAPTION, x, cy, 0.0f, MP_ALIGN_LEFT, lc, h[i].label) + space;
	}
}

/* ---- the header --------------------------------------------------------------------------------------------------- */
void ui_clock(float right, float cy, int ty, uint32_t c)
{
	int h = 0, m = 0;
	char b[16];

	if (mp_clock_local(&h, &m) != 0)
		return;
	snprintf(b, sizeof(b), "%02d:%02d", h, m);
	ui_text_mid(ty, right, cy, 0.0f, MP_ALIGN_RIGHT, c, b);
}

void ui_header(const char *title)
{
	ui_text_mid(UI_TY_TITLE, UI_SAFE_X, 104.0f, 1200.0f, MP_ALIGN_LEFT, UI_TEXT, title);
	ui_clock(UI_SAFE_R, 104.0f, UI_TY_HEADING, UI_TEXT2);
}
