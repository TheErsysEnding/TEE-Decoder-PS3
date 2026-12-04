/* ui_nav.c - TEE Media Player PS3: the screens' stack and the frame.

   Navigation: start -> home (replaced); home -> browser -> player, home -> settings, home -> info (pushed; BACK pops);
   V0.0.2: home -> gallery -> player / music, home -> music (the mini bar), browser -> music (a sound file);
   leaf 2.7: gallery -> viewer (a picture) -> music (SELECT while music plays).
   A change takes UI_T_SCREEN (280 ms): the screen leaving fades out and slides 40 units against the direction of
   travel, the one coming fades in from 40 units in the direction of travel (deeper: from the right; back: from the
   left). A change asked for while one runs ends the running one at once.

   Over the screens: toasts (a warning or a note at the bottom, 4 s; a screen that goes ends its own with
   ui_toast_end - one raised by someone else since, the library's news, stays) and the quit dialog of the home screen
   ("TEE Media Player beenden?" Ja / Nein); ui_quit fades the app out (300 ms).

   The frame (ui_frame_*, called by mp_main): input -> update -> draw -> (mp_r_end) -> end (screenshots, the pacing
   of the player's pictures). Every navigation, every change of what a screen shows ("view") and every sound goes to
   the log: the tests read them. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "mp_image_more.h"
#include "ui.h"

#define STACK      8
#define MAX_KEYS   32
#define T_DIALOG_IN  200000
#define T_DIALOG_OUT 160000
#define T_TOAST_IN   220000
#define T_TOAST_OUT  300000
#define T_QUIT       300000

static struct {
	const ui_screen *stack[STACK];
	int depth;
	const ui_screen *from;                /* the screen leaving (NULL: none) */
	int dir;
	int64_t t0;
	/* the toast */
	char toast[256];
	int toast_kind, toast_on;
	int64_t toast_t0;
	/* the dialog */
	int dlg_on, dlg_closing, dlg_focus;   /* focus 0: Ja, 1: Nein */
	int64_t dlg_t0;
	ui_tween dlg_x;
	/* the end */
	int quitting;
	int64_t quit_t0;
	/* the frame */
	ui_key keys[MAX_KEYS];
	int nkeys;
	int64_t prev_flip, period;
	char view[384];
} N;

/* ---- the stack ------------------------------------------------------------------------------------------------- */
static void finish_transition(void)
{
	const ui_screen *f = N.from;

	N.from = NULL;
	if (f && f->gone)
		f->gone();
}

const ui_screen *ui_nav_top(void)
{
	return N.depth > 0 ? N.stack[N.depth - 1] : NULL;
}

int ui_nav_busy(void)
{
	return N.from != NULL;
}

int ui_nav_has(const ui_screen *s)
{
	int i;

	for (i = 0; i < N.depth; i++)
		if (N.stack[i] == s)
			return 1;
	return 0;
}

float ui_nav_in(void)
{
	return N.from ? ui_phase(N.t0, UI_T_SCREEN) : 1.0f;
}

static void begin(const ui_screen *from, const ui_screen *to, int dir, const char *why)
{
	mp_log("ui: screen %s -> %s (%s)", from ? from->name : "-", to ? to->name : "-", why ? why : "");
	N.from = from;
	N.dir = dir;
	N.t0 = ui_f.now;
	if (from && from->leave)
		from->leave(dir);
	if (to && to->enter)
		to->enter(dir);
}

void ui_nav_push(const ui_screen *s, const char *why)
{
	const ui_screen *top;

	finish_transition();
	if (N.depth >= STACK) {
		mp_log("ui: the screen stack is full - %s not opened", s->name);
		return;
	}
	top = ui_nav_top();
	N.stack[N.depth++] = s;
	begin(top, s, +1, why);
}

void ui_nav_pop(const char *why)
{
	const ui_screen *top;

	finish_transition();
	if (N.depth <= 1)
		return;
	top = ui_nav_top();
	N.depth--;
	begin(top, ui_nav_top(), -1, why);
}

void ui_nav_replace(const ui_screen *s, const char *why)
{
	const ui_screen *top;

	finish_transition();
	top = ui_nav_top();
	if (N.depth == 0)
		N.depth = 1;
	N.stack[N.depth - 1] = s;
	begin(top, s, +1, why);
}

const char *ui_screen_name(void)
{
	const ui_screen *t = ui_nav_top();

	return N.dlg_on && !N.dlg_closing ? "dialog" : t ? t->name : "-";
}

/* ---- the toast ---------------------------------------------------------------------------------------------------- */
void ui_toast(int kind, const char *text)
{
	snprintf(N.toast, sizeof(N.toast), "%s", text ? text : "");
	N.toast_kind = kind;
	N.toast_on = 1;
	N.toast_t0 = ui_f.now;
	mp_log("ui: toast %s: %s", kind == UI_TOAST_ERROR ? "error" : kind == UI_TOAST_NEWS ? "news" : "note", N.toast);
}

float ui_toast_alpha(void)
{
	const int64_t age = ui_f.now - N.toast_t0;

	if (!N.toast_on || age >= UI_T_TOAST + T_TOAST_OUT)
		return 0.0f;
	if (age < T_TOAST_IN)
		return ui_ease_out_cubic((float)age / (float)T_TOAST_IN);
	return age < UI_T_TOAST ? 1.0f : 1.0f - ui_clampf((float)(age - UI_T_TOAST) / (float)T_TOAST_OUT, 0.0f, 1.0f);
}

/* the toast with this text fades out now (from where it is) - only while it is the one up: a toast someone else
   raised since (the library's news) stays */
void ui_toast_end(const char *text)
{
	const int64_t age = ui_f.now - N.toast_t0;
	float a;

	if (!text || !text[0] || !N.toast_on || age >= UI_T_TOAST)
		return;                           /* (none up, or it fades out already) */
	if (strcmp(N.toast, text)) {
		mp_log("ui: toast kept: %s (not \"%s\")", N.toast, text);
		return;
	}
	a = ui_toast_alpha();
	N.toast_t0 = ui_f.now - UI_T_TOAST - (int64_t)((1.0f - a) * (float)T_TOAST_OUT);
	mp_log("ui: toast ended: %s", N.toast);
}

static void draw_toast(void)
{
	const int64_t age = ui_f.now - N.toast_t0;
	float a, e, w, x, y, h = 64.0f, tw;
	const int icon = N.toast_kind == UI_TOAST_ERROR ? MP_ICON_WARNING : N.toast_kind == UI_TOAST_NEWS ? MP_ICON_GALLERY :
	                 MP_ICON_INFO;
	const uint32_t ic = N.toast_kind == UI_TOAST_ERROR ? UI_WARNING : UI_TEAL;

	if (!N.toast_on)
		return;
	if (age >= UI_T_TOAST + T_TOAST_OUT) {
		N.toast_on = 0;
		return;
	}
	e = ui_ease_out_cubic((float)age / (float)T_TOAST_IN);
	a = ui_toast_alpha();
	tw = ui_text_w(UI_TY_BODY, N.toast);
	if (tw > 1500.0f)
		tw = 1500.0f;
	/* a pill at the bottom, where the hints are (they make way while it shows); above the music's mini bar when
	   that is there (home, the gallery) */
	w = 20.0f + 40.0f + 16.0f + tw + 32.0f;
	x = (UI_W - w) * 0.5f;
	y = UI_SAFE_B - h + 16.0f * (1.0f - e);
	if (ui_music_active() && (ui_nav_top() == &scr_home || ui_nav_top() == &scr_gallery || ui_nav_top() == &scr_viewer))
		y = UI_MINIBAR_CY - UI_MINIBAR_H * 0.5f - 20.0f - h + 16.0f * (1.0f - e);
	ui_alpha_push(a);
	ui_soft(x + 8.0f, y + 10.0f, w - 16.0f, h, h * 0.5f, 28.0f, 0x00000080u);
	ui_fill(x, y, w, h, h * 0.5f, UI_SURFACE_HI);
	ui_stroke(x, y, w, h, h * 0.5f, UI_LINE_W, ui_alpha(ic, 0.45f));
	ui_icon_mid(icon, x + 20.0f + 20.0f, y + h * 0.5f, 40.0f, ic);
	ui_text_mid(UI_TY_BODY, x + 20.0f + 40.0f + 16.0f, y + h * 0.5f, 1500.0f, MP_ALIGN_LEFT, UI_TEXT, N.toast);
	ui_alpha_pop();
}

/* ---- the quit dialog ---------------------------------------------------------------------------------------------- */
#define DLG_W 760.0f
#define DLG_H 344.0f
#define BTN_W 272.0f
#define BTN_H 72.0f
#define BTN_GAP 24.0f

static float btn_x(int i)
{
	return (UI_W - (2.0f * BTN_W + BTN_GAP)) * 0.5f + (float)i * (BTN_W + BTN_GAP);
}

void ui_dialog_quit(void)
{
	N.dlg_on = 1;
	N.dlg_closing = 0;
	N.dlg_focus = 0;                      /* "Ja", as the console's own "quit the game?" */
	N.dlg_t0 = ui_f.now;
	ui_tween_set(&N.dlg_x, btn_x(0));
	mp_log("ui: dialog quit opened");
}

static void dialog_close(void)
{
	N.dlg_closing = 1;
	N.dlg_t0 = ui_f.now;
}

static void dialog_key(const ui_key *k)
{
	if (N.dlg_closing)
		return;
	switch (k->key) {
	case MP_KEY_LEFT:
	case MP_KEY_RIGHT: {
		const int f = k->key == MP_KEY_LEFT ? 0 : 1;

		if (f != N.dlg_focus) {
			N.dlg_focus = f;
			ui_tween_to(&N.dlg_x, btn_x(f), UI_T_FOCUS);
			ui_sound(MP_SND_MOVE, "dialog focus");
		}
		break;
	}
	case MP_KEY_OK:
		if (N.dlg_focus == 0) {
			ui_sound(MP_SND_SELECT, "dialog yes");
			dialog_close();
			ui_quit("the user's choice");
		} else {
			ui_sound(MP_SND_BACK, "dialog no");
			dialog_close();
		}
		break;
	case MP_KEY_BACK:
		ui_sound(MP_SND_BACK, "dialog back");
		dialog_close();
		break;
	default:
		break;
	}
}

static void draw_dialog(void)
{
	float a, e, s, x, y, cx, cy;
	int i;

	if (!N.dlg_on)
		return;
	if (N.dlg_closing) {
		a = 1.0f - ui_phase(N.dlg_t0, T_DIALOG_OUT);
		if (a <= 0.0f) {
			N.dlg_on = 0;
			return;
		}
		e = a;
	} else {
		e = ui_ease_out_cubic(ui_phase(N.dlg_t0, T_DIALOG_IN));
		a = e;
	}
	s = 0.96f + 0.04f * e;
	cx = UI_W * 0.5f;
	cy = UI_H * 0.5f;
	ui_fill(0.0f, 0.0f, UI_W, UI_H, 0.0f, ui_alpha(UI_DIM, a));
	ui_alpha_push(a);
	x = cx - DLG_W * 0.5f * s;
	y = cy - DLG_H * 0.5f * s;
	ui_soft(x + 16.0f, y + 24.0f, DLG_W * s - 32.0f, DLG_H * s, UI_R_CARD, 64.0f, 0x00000099u);
	ui_fill(x, y, DLG_W * s, DLG_H * s, UI_R_CARD, UI_SURFACE_HI | 0xFFu);
	ui_stroke(x, y, DLG_W * s, DLG_H * s, UI_R_CARD, UI_LINE_W, 0xFFFFFF14u);
	/* the content at its final size (the card's scale is only its arrival) */
	y = cy - DLG_H * 0.5f;
	ui_text_mid(UI_TY_HEADING, cx, y + 104.0f, DLG_W - 2.0f * UI_PAD, MP_ALIGN_CENTER, UI_TEXT, ui_s(S_QUIT_Q));
	ui_text_mid(UI_TY_CAPTION, cx, y + 160.0f, DLG_W - 2.0f * UI_PAD, MP_ALIGN_CENTER, UI_TEXT2, ui_s(S_QUIT_SUB));
	for (i = 0; i < 2; i++)
		ui_fill(btn_x(i), y + DLG_H - UI_PAD - BTN_H, BTN_W, BTN_H, BTN_H * 0.5f, UI_CHIP_FILL);
	{
		const float hx = ui_tween_get(&N.dlg_x), by = y + DLG_H - UI_PAD - BTN_H;

		ui_soft(hx, by + 4.0f, BTN_W, BTN_H, BTN_H * 0.5f, 24.0f, ui_alpha(UI_VIOLET, 0.45f));
		ui_fill_v(hx, by, BTN_W, BTN_H, BTN_H * 0.5f, UI_TEAL, UI_VIOLET);
		for (i = 0; i < 2; i++) {
			const float f = 1.0f - ui_clampf(fabsf(hx - btn_x(i)) / (BTN_W + BTN_GAP), 0.0f, 1.0f);

			ui_text_mid(UI_TY_BODY, btn_x(i) + BTN_W * 0.5f, by + BTN_H * 0.5f, BTN_W - 32.0f, MP_ALIGN_CENTER,
			            f > 0.5f ? ui_mix(UI_TEXT2, 0x0B1020FFu, (f - 0.5f) * 2.0f) : UI_TEXT2,
			            ui_s(i == 0 ? S_YES : S_NO));
		}
	}
	ui_alpha_pop();
}

/* ---- the end ------------------------------------------------------------------------------------------------------ */
void ui_quit(const char *why)
{
	if (N.quitting)
		return;
	N.quitting = 1;
	N.quit_t0 = ui_f.now;
	mp_log("ui: quit (%s)", why ? why : "");
}

int ui_should_quit(void)
{
	if (mp_quit_requested() || mp_test_script_done())
		return 1;
	return N.quitting && ui_f.now - N.quit_t0 >= T_QUIT;
}

/* ---- the frame ---------------------------------------------------------------------------------------------------- */
int ui_init(void)
{
	int rc = 0;

	memset(&N, 0, sizeof(N));
	ui_gfx_frame(mp_time_us());
	if (mp_font_init() != 0) {
		mp_log("ui: mp_font_init failed - text may be missing");
		rc = -1;
	}
	if (ui_gfx_init() != 0)
		rc = -1;
	ui_settings_load();
	ui_test_init();
	if (ui_worker_start() != 0)
		mp_log("ui: no worker thread - folders cannot be listed");
	/* (pictures are decoded by ui_pics.c's workers only: the module counts and logs a decode on this thread) */
	mp_image_guard_thread();
	if (ui_pics_start() != 0)
		mp_log("ui: no picture workers - no thumbnails, no viewer");
	{
		const double hz = mp_r_refresh_hz();

		N.period = hz > 1.0 ? (int64_t)(1000000.0 / hz + 0.5) : 16683;
	}
	mp_log("ui: TEE Media Player PS3 V%s, display %d x %d at %.2f Hz", UI_VERSION, ui_f.disp_w, ui_f.disp_h,
	       mp_r_refresh_hz());
	N.depth = 1;
	N.stack[0] = &scr_start;
	begin(NULL, &scr_start, +1, "the app starts");
	return rc;
}

void ui_frame_input(void)
{
	mp_input_event ev[64];
	float sx = 0.0f, sy = 0.0f;
	const int n = mp_input_poll(ev, 64);

	mp_input_stick(&sx, &sy);
	N.nkeys = mp_input_repeat(ev, n, sx, sy, mp_time_us(), N.keys, MAX_KEYS);
	ui_test_input(N.keys, &N.nkeys, MAX_KEYS);
}

static void log_view(void)
{
	const ui_screen *t = ui_nav_top();
	char v[sizeof(N.view)];

	if (!t)
		return;
	if (N.dlg_on && !N.dlg_closing)
		snprintf(v, sizeof(v), "dialog quit focus=%s over %s", N.dlg_focus ? "no" : "yes", t->name);
	else {
		char s[sizeof(N.view) - 32];

		s[0] = 0;
		if (t->state)
			t->state(s, (int)sizeof(s));
		snprintf(v, sizeof(v), "%s%s%s", t->name, s[0] ? " " : "", s);
	}
	if (strcmp(v, N.view)) {
		memcpy(N.view, v, sizeof(v));
		mp_log("ui: view %s", v);
	}
}

void ui_frame_update(void)
{
	const ui_screen *t;
	int i;

	ui_gfx_frame(mp_time_us());
	ui_f.paused_anim = mp_overlay_active();
	for (i = 0; i < N.nkeys; i++) {
		if (N.quitting)
			break;
		if (N.dlg_on && !N.dlg_closing)
			dialog_key(&N.keys[i]);
		else if ((t = ui_nav_top()) != NULL && t->key)
			t->key(&N.keys[i]);
	}
	N.nkeys = 0;
	if (N.from && ui_f.now - N.t0 >= UI_T_SCREEN)
		finish_transition();
	ui_music_update();                    /* (the music plays on behind every screen) */
	ui_lib_update();                      /* (the library's counts, the note for new files) */
	if ((t = ui_nav_top()) != NULL && t->update)
		t->update();
	ui_pics_update();                     /* (after the screens' lists: the textures of what came) */
	log_view();
	ui_test_update();
}

uint32_t ui_frame_clear(void)
{
	const ui_screen *t = ui_nav_top();

	return t && t->opaque && !N.from ? 0x000000FFu : UI_BG_TOP;
}

static void draw_screen(const ui_screen *s, float alpha, float dx)
{
	if (!s || !s->draw || !(alpha > 0.002f))
		return;
	ui_f.tx = dx;
	ui_f.ty = 0.0f;
	ui_alpha_push(alpha);
	s->draw();
	ui_alpha_pop();
	ui_f.tx = 0.0f;
}

void ui_frame_draw(void)
{
	const ui_screen *t = ui_nav_top();

	if (!t)
		return;
	if (N.from) {
		const float p = ui_phase(N.t0, UI_T_SCREEN), e = ui_ease_out_cubic(p);
		const float out = 1.0f - ui_smoothstep(0.0f, 0.65f, p), in = ui_smoothstep(0.15f, 1.0f, p);

		if (!t->opaque || !N.from->opaque)
			ui_background(ui_f.now);
		draw_screen(N.from, out, -(float)N.dir * UI_SLIDE * e);
		draw_screen(t, in, (float)N.dir * UI_SLIDE * (1.0f - e));
	} else {
		if (!t->opaque)
			ui_background(ui_f.now);
		draw_screen(t, 1.0f, 0.0f);
	}
	draw_toast();
	draw_dialog();
	if (N.quitting)
		ui_fill(0.0f, 0.0f, UI_W, UI_H, 0.0f, ui_alpha(0x000000FFu, ui_phase(N.quit_t0, T_QUIT)));
}

void ui_frame_end(int64_t prev_flip_us)
{
	char path[1024];

	N.prev_flip = prev_flip_us;
	ui_f.frame++;
	if (mp_test_shot_request(path, (int)sizeof(path))) {
		const int rc = mp_r_screenshot(path);

		mp_log("ui: shot %s of %s%s", path, N.view, rc ? " - failed" : "");
	}
}

int64_t ui_display_time(void)
{
	/* the frame being built goes on screen one refresh after the frame handed over last, which itself goes on screen
	   one refresh after the flip mp_r_end reported */
	if (N.prev_flip <= 0)
		return ui_f.now + N.period;
	return N.prev_flip + 2 * N.period;
}

void ui_shutdown(void)
{
	finish_transition();
	scr_player_shutdown();
	ui_music_shutdown();
	ui_worker_stop();
	ui_pics_stop();
	ui_gfx_shutdown();
	mp_font_shutdown();
	mp_log("ui: shut down after %lld frames", (long long)ui_f.frame);
}
