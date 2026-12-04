/* scr_player.c - TEE Media Player PS3: the player (ARCHITECTURE.md screen 4) over mp_player.h.

   The picture fills the screen at its aspect ratio (black bars). The on-screen display comes on any key and always
   while paused, seeking or at the end: the title and the clock at the top; at the bottom the chips ("VP9", "2560 x
   1440", "60 FPS", "OPUS"), the times, the progress bar (position, buffered, the seek target while seeking) and the
   hints; it fades in in 200 ms and out in 300 ms after 3 s without a key. Keys: left / right seek 10 s, L1 / R1
   60 s (presses add up; the seek goes out 450 ms after the last), OK / START pause, triangle the statistics overlay
   (the decoder's line, picture, decode rate, dropped pictures, A/V offset, buffer, sound), BACK stops and returns to
   the browser. At the end "Ende" and back after 2 s; an error: a toast with the warning icon and back.

   The player is opened once the screen has come in (mp_player_open returns at once; the decoders start in its
   threads - the spinner shows meanwhile), paused the moment BACK is pressed (silence at once) and closed when the
   screen has gone (its last picture stays on screen while it fades). The worker's probes wait while it plays.
   V0.0.2: there is one sound stream - music playing (ui_music.c) is stopped as the screen comes in; the library looks
   at nothing while a video plays (mp_library_hold) and the file is no longer new (mp_library_opened). A file that
   turns out to be sound only shows its generated cover with the title instead of a picture.
   Leaf 2.7: no picture is decoded while a video plays - the gallery's thumbnails and the viewer's decodes stop as the
   screen comes in (ui_pics_hold) and the player opens once they have stopped (at most T_PICS_WAIT later). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui.h"

#define T_SEEK_COMMIT 450000
#define T_PICS_WAIT   3000000             /* the pictures' decodes stopping: the player opens after this anyway */
#define T_END_BACK    2000000
#define T_STATS       500000
#define BAR_X         UI_SAFE_X
#define BAR_W         (UI_SAFE_R - UI_SAFE_X)
#define BAR_Y         856.0f

static char fpath[UI_PATH], title[MP_NAME_MAX];
static ui_probe probe;
static int has_probe;
static mp_player *pl;
static int opened, closing, back_sent, failed;
static mp_player_status st;
static mp_video_planes pic;
static int have_pic, last_state;
static ui_tween osd, spin, paused_a, end_a;
static int64_t last_input, end_t0, stats_t;
static int64_t entered;                   /* when the screen came in (the pictures' decodes stopping) */
static int stats_on;
static int seeking, seek_sent;
static int64_t seek_target, seek_t, seek_sent_t;
static int64_t nudge_t0;
static char statline[512];
static int64_t pictures;                  /* pictures mp_player_frame handed out since the open (the test log) */
static char fail_why[256];                /* why the file could not be played (the test log), "" if it could */

static const char *state_name(int s)
{
	static const char *const n[] = { "opening", "playing", "paused", "buffering", "seeking", "ended", "failed" };

	return s >= 0 && s <= MP_PLAYER_FAILED ? n[s] : "?";
}

void scr_player_file(const char *path, const char *name, const ui_probe *pr)
{
	char *dot;

	snprintf(fpath, sizeof(fpath), "%s", path);
	snprintf(title, sizeof(title), "%s", name);
	dot = strrchr(title, '.');
	if (dot && dot != title)
		*dot = 0;
	has_probe = pr != NULL;
	if (pr)
		probe = *pr;
}

void scr_player_shutdown(void)
{
	if (pl) {
		mp_log("ui: player: closing %s (the app ends)", fpath);
		mp_player_close(pl);
		pl = NULL;
	}
	have_pic = 0;
}

static void enter(int dir)
{
	(void)dir;
	pl = NULL;
	opened = closing = back_sent = failed = 0;
	have_pic = 0;
	memset(&st, 0, sizeof(st));
	st.state = MP_PLAYER_OPENING;
	last_state = -1;
	last_input = ui_f.now;
	ui_tween_set(&osd, 1.0f);
	ui_tween_set(&spin, 0.0f);
	ui_tween_set(&paused_a, 0.0f);
	ui_tween_set(&end_a, 0.0f);
	stats_on = ui_set.stats;
	seeking = seek_sent = 0;
	end_t0 = 0;
	stats_t = 0;
	statline[0] = 0;
	pictures = 0;
	fail_why[0] = 0;
	ui_worker_hold(1);
	ui_music_stop("a video starts");
	mp_library_hold(1);
	ui_pics_hold(1, "a video starts");
	entered = ui_f.now;
}

static void leave(int dir)
{
	(void)dir;
	closing = 1;
	if (pl)
		mp_player_pause(pl, 1);           /* silence at once; the picture stays while the screen fades */
}

static void gone(void)
{
	if (pl) {
		mp_watch("mp_player_close");
		mp_player_close(pl);
		pl = NULL;
	}
	have_pic = 0;
	ui_worker_hold(0);
	mp_library_hold(0);
	ui_pics_hold(0, "the video ended");
	scr_browser_played(fpath, failed);
}

static void back(const char *why, int sound)
{
	if (back_sent)
		return;
	back_sent = 1;
	if (sound >= 0)
		ui_sound(sound, why);
	ui_nav_pop(why);
}

/* ---- keys --------------------------------------------------------------------------------------------------------- */
static void seek(int64_t delta)
{
	const int64_t base = seeking ? seek_target : st.position_us;
	int64_t t = base + delta;

	if (t < 0)
		t = 0;
	if (st.duration_us > 0 && t > st.duration_us - 1000000)
		t = st.duration_us - 1000000 > 0 ? st.duration_us - 1000000 : 0;
	if (t == base) {
		nudge_t0 = ui_f.now;
		return;
	}
	seek_target = t;
	seeking = 1;
	seek_sent = 0;
	seek_t = ui_f.now;
	ui_sound(MP_SND_MOVE, delta > 0 ? "seek forward" : "seek back");
}

int scr_player_peek(mp_player_status *s, int64_t *shown, const char **failure)
{
	*failure = fail_why[0] ? fail_why : NULL;
	if (!pl || closing)
		return 0;
	mp_player_status_get(pl, s);
	*shown = pictures;
	return 1;
}

static void key(const ui_key *k)
{
	last_input = ui_f.now;
	if (!pl || closing) {
		if (k->key == MP_KEY_BACK && !k->repeat)
			back("player back", MP_SND_BACK);
		return;
	}
	switch (k->key) {
	case MP_KEY_OK:
	case MP_KEY_PLAY:
		if (k->repeat || st.state == MP_PLAYER_ENDED)
			break;
		ui_sound(MP_SND_TOGGLE, st.state == MP_PLAYER_PAUSED ? "resume" : "pause");
		mp_player_toggle_pause(pl);
		break;
	case MP_KEY_LEFT: seek(-10000000); break;
	case MP_KEY_RIGHT: seek(10000000); break;
	case MP_KEY_L1: seek(-60000000); break;
	case MP_KEY_R1: seek(60000000); break;
	case MP_KEY_OPTIONS:
		if (k->repeat)
			break;
		stats_on = !stats_on;
		ui_sound(MP_SND_TOGGLE, stats_on ? "statistics on" : "statistics off");
		break;
	case MP_KEY_BACK:
		if (!k->repeat)
			back("player stop", MP_SND_BACK);
		break;
	default:
		break;
	}
}

/* ---- update ------------------------------------------------------------------------------------------------------- */
static void update(void)
{
	int show;

	if (!opened && !closing && ui_nav_in() >= 1.0f && !ui_pics_idle()) {
		if (ui_f.now - entered < T_PICS_WAIT)
			return;                           /* (the pictures' decodes are stopping: the memory is the player's) */
		mp_log("ui: player: the pictures' decodes did not stop within %d ms - opening anyway", T_PICS_WAIT / 1000);
	}
	if (!opened && !closing && ui_nav_in() >= 1.0f) {
		char err[256], why[256];

		opened = 1;
		err[0] = 0;
		mp_watch("mp_player_open");
		pl = mp_player_open(fpath, err, (int)sizeof(err));
		mp_watch("update");
		mp_log("ui: player: open %s: %s%s", fpath, pl ? "ok" : "failed: ", pl ? "" : err);
		mp_library_opened(fpath);
		if (!pl) {
			failed = 1;
			ui_reason(why, (int)sizeof(why), err[0] ? err : NULL);
			snprintf(fail_why, sizeof(fail_why), "%s", why);
			ui_sound(MP_SND_ERROR, "player: cannot open");
			ui_toast(UI_TOAST_ERROR, why);
			back("the file cannot be played", -1);
			return;
		}
	}
	if (pl && !closing) {
		mp_player_status_get(pl, &st);
		if (st.state != last_state) {
			mp_log("ui: player: %s", state_name(st.state));
			last_state = st.state;
		}
		if (st.state == MP_PLAYER_FAILED && !failed) {
			char why[256], msg[320];

			failed = 1;
			ui_reason(why, (int)sizeof(why), mp_player_error(pl));
			snprintf(fail_why, sizeof(fail_why), "%s", why);
			if (ui_lang() == UI_LANG_EN && why[0] >= 'A' && why[0] <= 'Z' && !(why[1] >= 'A' && why[1] <= 'Z'))
				why[0] = (char)(why[0] + 32);   /* (in the middle of a sentence; not an acronym) */
			snprintf(msg, sizeof(msg), "%s \xE2\x80\x93 %s", ui_s(S_ERROR_PLAY), why);
			ui_sound(MP_SND_ERROR, "playback failed");
			ui_toast(UI_TOAST_ERROR, msg);
			back("playback failed", -1);
		}
		if (st.state == MP_PLAYER_ENDED) {
			if (!end_t0)
				end_t0 = ui_f.now;
			else if (ui_f.now - end_t0 >= T_END_BACK)
				back("the end", MP_SND_BACK);
		} else
			end_t0 = 0;
		if (seeking && !seek_sent && ui_f.now - seek_t >= T_SEEK_COMMIT) {
			mp_log("ui: player: seek to %.1f s", (double)seek_target / 1e6);
			mp_player_seek(pl, seek_target, 0);
			seek_sent = 1;
			seek_sent_t = ui_f.now;
		}
		if (seek_sent && st.state != MP_PLAYER_SEEKING &&
		    (llabs(st.position_us - seek_target) < 1500000 || ui_f.now - seek_sent_t > 3000000))
			seeking = seek_sent = 0;
		if (stats_on && ui_f.now - stats_t >= T_STATS) {
			stats_t = ui_f.now;
			mp_player_stats(pl, statline, (int)sizeof(statline));
		}
	}
	show = !pl || st.state == MP_PLAYER_PAUSED || st.state == MP_PLAYER_ENDED || st.state == MP_PLAYER_OPENING ||
	       seeking || ui_f.now - last_input < UI_T_OSD_HOLD;
	ui_tween_to(&osd, show ? 1.0f : 0.0f, show ? UI_T_OSD_IN : UI_T_OSD_OUT);
	ui_tween_to(&spin, (!pl && !closing) || st.state == MP_PLAYER_OPENING || st.state == MP_PLAYER_BUFFERING ||
	                   st.state == MP_PLAYER_SEEKING || seek_sent ? 1.0f : 0.0f, UI_T_OSD_IN);
	ui_tween_to(&paused_a, st.state == MP_PLAYER_PAUSED && !seeking ? 1.0f : 0.0f, UI_T_OSD_IN);
	ui_tween_to(&end_a, st.state == MP_PLAYER_ENDED ? 1.0f : 0.0f, UI_T_SCREEN);
}

/* ---- drawing ------------------------------------------------------------------------------------------------------- */
static void upper(char *s)
{
	for (; *s; s++)
		if (*s >= 'a' && *s <= 'z')
			*s = (char)(*s - 32);
}

static void draw_picture(void)
{
	float w, h, k;

	if (pl && !closing) {
		const mp_vframe *f;

		mp_watch("mp_player_frame");
		f = mp_player_frame(pl, ui_display_time());
		mp_watch("draw");

		if (f) {
			pic = f->planes;
			have_pic = 1;
			pictures++;
		}
	}
	if (pl && !closing && st.sound_only) {   /* (sound only: the title's cover, its name and its artist) */
		const char *t = st.title[0] ? st.title : title;

		ui_cover(UI_W * 0.5f - 200.0f, 220.0f, 400.0f, 32.0f, t, 1.0f);
		ui_text_mid(UI_TY_HEADING, UI_W * 0.5f, 700.0f, 1400.0f, MP_ALIGN_CENTER, UI_TEXT, t);
		if (st.artist[0])
			ui_text_mid(UI_TY_BODY, UI_W * 0.5f, 752.0f, 1400.0f, MP_ALIGN_CENTER, UI_TEXT2, st.artist);
		return;
	}
	if (!have_pic || pic.width <= 0 || pic.height <= 0)
		return;
	k = UI_W / (float)pic.width < UI_H / (float)pic.height ? UI_W / (float)pic.width : UI_H / (float)pic.height;
	w = (float)pic.width * k;
	h = (float)pic.height * k;
	ui_video((UI_W - w) * 0.5f, (UI_H - h) * 0.5f, w, h, &pic);
}

static void chips_row(float y)
{
	char c[6][48];
	const mp_track *v = st.video, *a = st.audio;
	float x = UI_SAFE_X;
	int n = 0, i;

	if (v && v->codec_name[0])
		snprintf(c[n++], 48, "%s", v->codec_name);
	else if (has_probe && probe.info.vcodec[0])
		snprintf(c[n++], 48, "%s", probe.info.vcodec);
	if (st.width > 0 && st.height > 0)
		snprintf(c[n++], 48, "%d \xC3\x97 %d", st.width, st.height);
	if (st.fps > 0.0)
		ui_fmt_fps(c[n++], 48, st.fps);
	if (a && a->codec_name[0])
		snprintf(c[n++], 48, "%s", a->codec_name);
	if (st.format && st.format[0])
		snprintf(c[n++], 48, "%s", st.format);
	for (i = 0; i < n; i++) {
		upper(c[i]);
		x += ui_chip(x, y, c[i], i == 0 ? ui_alpha(UI_TEAL, 0.28f) : 0xFFFFFF1Fu, UI_TEXT, 1) + 12.0f;
	}
	if (st.audio_note[0]) {
		char why[160];

		ui_reason(why, (int)sizeof(why), st.audio_note);
		ui_icon_mid(MP_ICON_SOUND_OFF, x + 20.0f, y, 36.0f, UI_TEXT2);
		ui_text_mid(UI_TY_CAPTION, x + 48.0f, y, UI_SAFE_R - x - 48.0f, MP_ALIGN_LEFT, UI_TEXT2, why);
	}
}

static void draw_bar(void)
{
	const int64_t dur = st.duration_us;
	const float pos = dur > 0 ? ui_clampf((float)((double)st.position_us / (double)dur), 0.0f, 1.0f) : 0.0f;
	const float buf = dur > 0 ? ui_clampf((float)((double)(st.position_us + st.buffered_us) / (double)dur), 0.0f,
	                                      1.0f) : 0.0f;
	const float h = 8.0f, kx = BAR_X + BAR_W * pos;
	char t[32], d[32];

	ui_fmt_time(t, (int)sizeof(t), st.position_us);
	ui_text_mid(UI_TY_BODY, BAR_X, BAR_Y + 52.0f, 0.0f, MP_ALIGN_LEFT, UI_TEXT, t);
	if (dur > 0) {
		ui_fmt_time(d, (int)sizeof(d), dur);
		ui_text_mid(UI_TY_BODY, UI_SAFE_R, BAR_Y + 52.0f, 0.0f, MP_ALIGN_RIGHT, UI_TEXT2, d);
	}
	ui_fill(BAR_X, BAR_Y, BAR_W, h, h * 0.5f, UI_TRACK);
	if (dur <= 0)
		return;
	if (buf > pos)
		ui_fill(BAR_X, BAR_Y, BAR_W * buf, h, h * 0.5f, 0xFFFFFF33u);
	ui_accent_pill(BAR_X, BAR_Y, h + (BAR_W - h) * pos, h, 0.0f, pos, 1.0f);
	if (seeking) {
		const float tf = ui_clampf((float)((double)seek_target / (double)dur), 0.0f, 1.0f), tx = BAR_X + BAR_W * tf;
		const float bh = 44.0f, by = BAR_Y - 20.0f - bh;
		float bw, bx;

		ui_fmt_time(t, (int)sizeof(t), seek_target);
		bw = ui_text_w(UI_TY_BODY, t) + 40.0f;
		bx = ui_clampf(tx - bw * 0.5f, BAR_X, UI_SAFE_R - bw);   /* (the bubble stays inside the bar's ends) */
		ui_circle(kx, BAR_Y + h * 0.5f, 8.0f, 0.0f, ui_alpha(UI_TEXT, 0.6f));
		ui_circle(tx, BAR_Y + h * 0.5f, 20.0f, 12.0f, ui_alpha(UI_VIOLET, 0.5f));
		ui_circle(tx, BAR_Y + h * 0.5f, 12.0f, 0.0f, ui_accent_at(tf));
		ui_circle(tx, BAR_Y + h * 0.5f, 6.0f, 0.0f, UI_TEXT);
		ui_soft(bx, by + 6.0f, bw, bh, bh * 0.5f, 16.0f, 0x00000080u);
		ui_fill(bx, by, bw, bh, bh * 0.5f, UI_SURFACE_HI);
		ui_stroke(bx, by, bw, bh, bh * 0.5f, 2.0f, ui_alpha(ui_accent_at(tf), 0.8f));
		ui_text_mid(UI_TY_BODY, bx + bw * 0.5f, by + bh * 0.5f, 0.0f, MP_ALIGN_CENTER, UI_TEXT, t);
	} else {
		float nx = 0.0f;

		if (nudge_t0 && ui_f.now - nudge_t0 < 260000) {
			const float p = (float)(ui_f.now - nudge_t0) / 260000.0f;

			nx = 8.0f * sinf(3.14159265f * p) * (1.0f - p);
		}
		ui_circle(kx + nx, BAR_Y + h * 0.5f + 2.0f, 14.0f, 8.0f, 0x00000066u);
		ui_circle(kx + nx, BAR_Y + h * 0.5f, 12.0f, 0.0f, UI_TEXT);
	}
}

static void draw_osd(float a)
{
	ui_hint h[5];

	if (!(a > 0.004f))
		return;
	ui_alpha_push(a);
	ui_fill_v(0.0f, 0.0f, UI_W, 280.0f, 0.0f, 0x000000B3u, 0x00000000u);
	ui_fill_v(0.0f, 600.0f, UI_W, UI_H - 600.0f, 0.0f, 0x00000000u, 0x000000E0u);
	ui_text_mid(UI_TY_HEADING, UI_SAFE_X, 104.0f, 1400.0f, MP_ALIGN_LEFT, UI_TEXT, title);
	ui_clock(UI_SAFE_R, 104.0f, UI_TY_HEADING, UI_TEXT2);
	chips_row(BAR_Y - 112.0f);
	if (!pl || st.state == MP_PLAYER_OPENING) {
		ui_alpha_pop();                   /* (no times and keys before the first picture) */
		return;
	}
	draw_bar();
	h[0].key = MP_KEY_OK;
	h[0].label = ui_s(st.state == MP_PLAYER_PAUSED ? S_PLAY : S_CTL_START);
	h[1].key = UI_HINT_LR;
	h[1].label = "10 s";
	h[2].key = UI_HINT_L1R1;
	h[2].label = "60 s";
	h[3].key = MP_KEY_OPTIONS;
	h[3].label = ui_s(S_STATS);
	h[4].key = MP_KEY_BACK;
	h[4].label = ui_s(S_BACK);
	ui_hints(h, 5, UI_SAFE_R, UI_SAFE_B - 20.0f, 1.0f);
	ui_alpha_pop();
}

/* the decoder's line closer, so that it fits the panel's values (the console, 3 Dec: "VP9 0.4.12 | 2 + 4 SPEs |
   75.1 fps | 13 Bilder" was cut): " | " -> " · ", "2 + 4" -> "2+4" */
static void compact_line(char *b, int n)
{
	char out[200];
	int i = 0, o = 0;

	while (b[i] && o < (int)sizeof(out) - 5) {   /* (room for the 4 bytes of " · " and the end) */
		if (!strncmp(b + i, " | ", 3)) {
			memcpy(out + o, " \xC2\xB7 ", 4);
			o += 4;
			i += 3;
		} else if (!strncmp(b + i, " + ", 3) && i > 0 && b[i - 1] >= '0' && b[i - 1] <= '9' && b[i + 3] >= '0' &&
		           b[i + 3] <= '9') {
			out[o++] = '+';
			i += 3;
		} else
			out[o++] = b[i++];
	}
	out[o] = 0;
	snprintf(b, (size_t)n, "%s", out);
}

static void draw_stats(float alpha)
{
	/* compact (TEE, 3 Dec 2026: "das Decoder-Feld etwas kleiner"): 20-unit numbers, 27-unit lines, values up to 540
	   units (44 characters: the decoder's line, compact_line's) - about 70 % of the first version's height and 80 %
	   of its width */
	const float x = UI_SAFE_X, y = 160.0f, lh = 27.0f, lw = 162.0f, pad_x = 20.0f, pad_y = 14.0f, vmax = 540.0f;
	static const int labels[6] = { S_ST_DECODER, S_ST_PICTURE, S_ST_DECODED, S_ST_DROPPED, S_ST_AV, S_ST_SOUND };
	char v[6][200], f1[40], f2[40];
	const char *nl;
	float w = 0.0f, ty;
	int i;

	if (!stats_on || !(alpha > 0.004f))
		return;
	nl = strchr(statline, '\n');
	snprintf(v[0], sizeof(v[0]), "%.*s", nl ? (int)(nl - statline) : (int)strlen(statline), statline);
	if (!v[0][0])
		snprintf(v[0], sizeof(v[0]), "-");
	compact_line(v[0], (int)sizeof(v[0]));
	ui_fmt_fps(f1, (int)sizeof(f1), st.fps);
	snprintf(v[1], sizeof(v[1]), "%d \xC3\x97 %d \xC2\xB7 %s \xC2\xB7 %s", st.width, st.height, f1,
	         st.format ? st.format : "-");
	ui_fmt_fps(v[2], (int)sizeof(v[2]), st.decode_fps);
	snprintf(v[3], sizeof(v[3]), "%d", st.dropped);
	snprintf(f1, sizeof(f1), "%+d ms", (int)(st.av_offset_us / 1000));
	snprintf(f2, sizeof(f2), "%.1f s", (double)st.buffered_us / 1e6);
	if (ui_lang() == UI_LANG_DE) {
		char *c = strchr(f2, '.');

		if (c)
			*c = ',';
	}
	snprintf(v[4], sizeof(v[4]), "%s \xC2\xB7 %s %s", f1, ui_s(S_ST_BUFFER), f2);
	if (st.audio && st.audio->codec_name[0])
		snprintf(v[5], sizeof(v[5]), "%s \xC2\xB7 %d Hz \xC2\xB7 %d ch", st.audio->codec_name,
		         st.audio->sample_rate, st.audio->channels);
	else if (st.audio_note[0])
		ui_reason(v[5], (int)sizeof(v[5]), st.audio_note);
	else
		snprintf(v[5], sizeof(v[5]), "%s", ui_s(S_ST_NONE));
	for (i = 0; i < 6; i++) {
		const float tw = ui_text_w(UI_TY_MONO_S, v[i]);

		if (tw > w)
			w = tw;
	}
	w = pad_x + lw + (w > vmax ? vmax : w) + pad_x + 2.0f;
	ui_alpha_push(alpha);
	ui_fill(x, y, w, 2.0f * pad_y + 6.0f * lh, 18.0f, 0x0A0F1CC7u);
	ui_stroke(x, y, w, 2.0f * pad_y + 6.0f * lh, 18.0f, UI_LINE_W, 0xFFFFFF14u);
	for (i = 0, ty = y + pad_y + lh * 0.5f; i < 6; i++, ty += lh) {
		ui_text_mid(UI_TY_MONO_S, x + pad_x, ty, 0.0f, MP_ALIGN_LEFT, UI_MUTED, ui_s(labels[i]));
		ui_text_mid(UI_TY_MONO_S, x + pad_x + lw, ty, vmax, MP_ALIGN_LEFT, UI_TEXT, v[i]);
	}
	ui_alpha_pop();
}

static void draw(void)
{
	const float s = ui_tween_get(&spin), pa = ui_tween_get(&paused_a), ea = ui_tween_get(&end_a);

	ui_fill(0.0f, 0.0f, UI_W, UI_H, 0.0f, 0x000000FFu);
	draw_picture();
	if (ea > 0.004f) {
		ui_fill(0.0f, 0.0f, UI_W, UI_H, 0.0f, ui_alpha(0x000000FFu, 0.55f * ea));
		ui_alpha_push(ea);
		ui_text_mid(UI_TY_DISPLAY, UI_W * 0.5f, 500.0f, 0.0f, MP_ALIGN_CENTER, UI_TEXT, ui_s(S_END));
		ui_accent_pill(UI_W * 0.5f - 120.0f * ea, 568.0f, 240.0f * ea, 4.0f, 0.5f - 0.5f * ea, 0.5f + 0.5f * ea, 1.0f);
		ui_alpha_pop();
	}
	draw_osd(ui_tween_get(&osd) * (1.0f - ea));
	draw_stats(1.0f - ea);
	if (pa > 0.004f) {
		ui_alpha_push(pa);
		ui_circle(UI_W * 0.5f, UI_H * 0.5f, 72.0f, 0.0f, 0x0A0F1CB3u);
		ui_stroke(UI_W * 0.5f - 72.0f, UI_H * 0.5f - 72.0f, 144.0f, 144.0f, 72.0f, 2.0f, 0xFFFFFF26u);
		ui_icon_mid(MP_ICON_PAUSE, UI_W * 0.5f, UI_H * 0.5f, 72.0f, UI_TEXT);
		ui_alpha_pop();
	}
	if (s > 0.004f) {
		const int what = !pl || st.state == MP_PLAYER_OPENING ? S_OPENING : st.state == MP_PLAYER_BUFFERING ? S_BUFFERING
		                 : -1;

		ui_alpha_push(s);
		ui_spinner(UI_W * 0.5f, UI_H * 0.5f, 34.0f, 0x0E1424FFu);
		if (what >= 0)
			ui_text_mid(UI_TY_CAPTION, UI_W * 0.5f, UI_H * 0.5f + 104.0f, 0.0f, MP_ALIGN_CENTER, UI_TEXT2, ui_s(what));
		ui_alpha_pop();
	}
}

static void state(char *b, int n)
{
	char sk[48] = "";

	if (seeking) {
		char t[32];

		ui_fmt_time(t, (int)sizeof(t), seek_target);
		snprintf(sk, sizeof(sk), " seek=%s%s", t, seek_sent ? " sent" : "");
	}
	snprintf(b, (size_t)n, "file=\"%s\" %s osd=%s stats=%s%s%s", title, !pl ? (failed ? "failed" : "opening")
	                                                                        : state_name(st.state),
	         ui_tween_get(&osd) > 0.5f ? "on" : "off", stats_on ? "on" : "off", sk, have_pic ? " picture" : "");
}

const ui_screen scr_player = { "player", 1, enter, leave, gone, key, update, draw, state };
