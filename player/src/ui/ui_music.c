/* ui_music.c - TEE Media Player PS3: music (V0.0.2). A session of its own - one mp_player for sound only - that plays
   a queue of titles and plays on while the user goes back to the gallery or home; the music player screen
   (scr_music.c) and the mini bar (here, drawn by home and the gallery) show it.

   The queue: the titles of the folder the user started from (copied; at most UI_QUEUE_MAX), played in its order or -
   shuffled - in an order drawn by a small xorshift generator seeded from the queue (the same queue shuffles the same
   way: the tests' screenshots stay the same), the title started first. The rules:
     the end of a title   repeat one: the same again; else the next of the order; after the last: repeat all - the
                          first (shuffled anew); off - the queue stops at its first title (nothing plays; OK starts it)
     next (R1)            the next of the order, wrapping; previous (L1): the title's start when more than 3 s have
                          played, else the title before (wrapping)
     a title that fails   a note, then the next; three in a row: the session stops
   Shuffle and repeat are kept in the settings. Pause, seek (left / right 10 s: presses add up and go out 450 ms after
   the last, as the video player's) and the state come from the player; a video closes the session first (one sound
   stream: ui_music_stop from the player screen) - the queue stays, the mini bar goes.

   Once a frame (ui_music_update): the player's status; its picture call (mp_player_frame: always NULL for sound only,
   the engine's per-frame turn); the end and failures. Every change goes to the log ("ui: music: ..."): the tests
   follow the queue by it.

   Drawing: ui_cover (the generated cover: the title's colours, soft rings, the note) and ui_minibar. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui.h"

#define T_SEEK_COMMIT 450000
#define T_PREV_RESTART 3000000            /* previous: the title's start after this much played */
#define MAX_FAILS     3

static struct {
	ui_track *q;                          /* UI_QUEUE_MAX titles, allocated at the first start and kept */
	int n;
	int order[UI_QUEUE_MAX];              /* the play order: indices into q */
	int pos;                              /* the current title's place in the order */
	char source[128];
	mp_player *p;
	mp_player_status st;
	int stopped;                          /* the queue stopped (at its end, or a video): no player */
	int ended;                            /* ... at its end (the screen says so) */
	uint32_t shuffles;                    /* reshuffles so far (the generator's seed moves on) */
	int fails;
	int last_state;
	int seeking, seek_sent;
	int64_t seek_target, seek_t, seek_sent_t;
} M;

/* ---- the queue's order --------------------------------------------------------------------------------------------- */
static uint32_t xorshift(uint32_t *s)
{
	uint32_t x = *s;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	return *s = x;
}

/* the order: the queue as it is, or shuffled with q[first] first */
static void make_order(int first)
{
	int i;

	for (i = 0; i < M.n; i++)
		M.order[i] = i;
	M.pos = first >= 0 && first < M.n ? first : 0;
	if (!ui_set.shuffle || M.n < 2)
		return;
	{
		uint32_t s = 2166136261u ^ (M.shuffles * 0x9E3779B9u);
		const char *t = M.q[0].path;

		for (; *t; t++)
			s = (s ^ (unsigned char)*t) * 16777619u;
		s ^= (uint32_t)M.n * 0x85EBCA6Bu;
		if (!s)
			s = 0x2545F491u;
		M.order[0] = M.pos;
		M.order[M.pos] = 0;
		for (i = M.n - 1; i > 1; i--) {   /* Fisher-Yates over places 1 .. n - 1 */
			const int j = 1 + (int)(xorshift(&s) % (uint32_t)i);
			const int k = M.order[i];

			M.order[i] = M.order[j];
			M.order[j] = k;
		}
		M.pos = 0;
		M.shuffles++;
	}
}

static ui_track *cur(void)
{
	return M.n > 0 && M.pos >= 0 && M.pos < M.n ? &M.q[M.order[M.pos]] : NULL;
}

void ui_track_of(ui_track *t, const mp_lib_item *it)
{
	memset(t, 0, sizeof(*t));
	ui_copy(t->path, (int)sizeof(t->path), it->path);
	ui_strip_ext(t->file, (int)sizeof(t->file), it->name);
	if (it->probed) {
		ui_copy(t->title, (int)sizeof(t->title), it->info.title);
		ui_copy(t->artist, (int)sizeof(t->artist), it->info.artist);
		ui_copy(t->album, (int)sizeof(t->album), it->info.album);
		ui_copy(t->codec, (int)sizeof(t->codec), it->info.acodec);
		t->duration_us = it->info.duration_us;
	}
}

const char *ui_music_title_of(const ui_track *t)
{
	return !t ? "" : t->title[0] ? t->title : t->file;
}

/* ---- the player ---------------------------------------------------------------------------------------------------- */
static void close_player(void)
{
	if (M.p) {
		mp_watch("mp_player_close (music)");
		mp_player_close(M.p);
		mp_watch("update");
		M.p = NULL;
	}
	M.seeking = M.seek_sent = 0;
	memset(&M.st, 0, sizeof(M.st));
	M.last_state = -1;
}

static void stop_queue(int at_end)
{
	close_player();
	M.stopped = 1;
	M.ended = at_end;
}

static void play_pos(int pos, const char *why);

/* a title could not be played: a note, then the next (three in a row: the end) */
static void failed(const char *what)
{
	char why[256];
	const ui_track *t = cur();

	ui_reason(why, (int)sizeof(why), what && *what ? what : NULL);
	mp_log("ui: music: \"%s\" failed: %s", ui_music_title_of(t), why);
	ui_sound(MP_SND_ERROR, "music: a title failed");
	ui_toast(UI_TOAST_ERROR, why);
	if (++M.fails >= MAX_FAILS || M.n < 2) {
		mp_log("ui: music: %d titles failed in a row - stopped", M.fails);
		stop_queue(0);
		return;
	}
	play_pos((M.pos + 1) % M.n, "after a failure");
}

static void play_pos(int pos, const char *why)
{
	ui_track *t;
	char err[256];

	close_player();
	M.pos = pos;
	M.stopped = M.ended = 0;
	t = cur();
	if (!t)
		return;
	err[0] = 0;
	mp_watch("mp_player_open (music)");
	M.p = mp_player_open(t->path, err, (int)sizeof(err));
	mp_watch("update");
	mp_log("ui: music: play %d/%d \"%s\" (%s)%s%s", M.pos + 1, M.n, ui_music_title_of(t), why, M.p ? "" : " - failed: ",
	       M.p ? "" : err);
	mp_library_opened(t->path);
	if (!M.p) {
		failed(err);
		return;
	}
	M.st.state = MP_PLAYER_OPENING;
}

/* ---- the interface ----------------------------------------------------------------------------------------------- */
ui_track *ui_music_queue(void)
{
	if (!M.q && !(M.q = malloc(sizeof(ui_track) * UI_QUEUE_MAX)))
		mp_log("ui: music: no memory for a queue");
	return M.q;
}

void ui_music_start(const ui_track *q, int n, int first, const char *source)
{
	if (!ui_music_queue())
		return;
	if (n > UI_QUEUE_MAX)
		n = UI_QUEUE_MAX;
	if (n <= 0)
		return;
	close_player();
	if (q && q != M.q)
		memcpy(M.q, q, sizeof(ui_track) * (size_t)n);
	M.n = n;
	M.fails = 0;
	M.shuffles = 0;
	ui_copy(M.source, (int)sizeof(M.source), source ? source : "");
	make_order(first);
	mp_log("ui: music: a queue of %d title%s from \"%s\", shuffle %s, repeat %s", n, n == 1 ? "" : "s", M.source,
	       ui_set.shuffle ? "on" : "off", ui_set.repeat == UI_REPEAT_ONE ? "one" : ui_set.repeat ? "all" : "off");
	play_pos(M.pos, "started");
}

int ui_music_active(void)
{
	return M.p != NULL;
}

int ui_music_paused(void)
{
	return M.p && M.st.state == MP_PLAYER_PAUSED;
}

void ui_music_toggle(const char *why)
{
	if (M.p) {
		ui_sound(MP_SND_TOGGLE, M.st.state == MP_PLAYER_PAUSED ? "music resume" : "music pause");
		mp_player_toggle_pause(M.p);
		mp_log("ui: music: %s (%s)", M.st.state == MP_PLAYER_PAUSED ? "resume" : "pause", why ? why : "");
		return;
	}
	if (M.n > 0) {                         /* (the queue stood still: it starts where it stands) */
		ui_sound(MP_SND_PLAY, "music start again");
		M.fails = 0;
		play_pos(M.pos, why ? why : "start again");
	}
}

void ui_music_next(const char *why)
{
	if (M.n <= 0)
		return;
	ui_sound(MP_SND_MOVE, "music next");
	M.fails = 0;
	play_pos((M.pos + 1) % M.n, why ? why : "next");
}

void ui_music_prev(const char *why)
{
	if (M.n <= 0)
		return;
	ui_sound(MP_SND_MOVE, "music previous");
	M.fails = 0;
	if (M.p && M.st.state != MP_PLAYER_OPENING && M.st.position_us > T_PREV_RESTART) {
		mp_log("ui: music: back to the start of \"%s\"", ui_music_title_of(cur()));
		mp_player_seek(M.p, 0, 0);
		M.seeking = M.seek_sent = 0;
		return;
	}
	play_pos((M.pos + M.n - 1) % M.n, why ? why : "previous");
}

void ui_music_seek(int64_t delta)
{
	const int64_t dur = M.st.duration_us;
	int64_t base, t;

	if (!M.p || M.st.state == MP_PLAYER_OPENING || M.st.state == MP_PLAYER_ENDED)
		return;
	base = M.seeking ? M.seek_target : M.st.position_us;
	t = base + delta;
	if (t < 0)
		t = 0;
	if (dur > 0 && t > dur - 1000000)
		t = dur - 1000000 > 0 ? dur - 1000000 : 0;
	if (t == base)
		return;
	ui_sound(MP_SND_MOVE, delta > 0 ? "music seek forward" : "music seek back");
	M.seek_target = t;
	M.seeking = 1;
	M.seek_sent = 0;
	M.seek_t = ui_f.now;
}

void ui_music_shuffle_toggle(void)
{
	const ui_track *t = cur();
	const int was = t ? M.order[M.pos] : 0;

	ui_set.shuffle = !ui_set.shuffle;
	ui_settings_changed();
	ui_sound(MP_SND_TOGGLE, ui_set.shuffle ? "shuffle on" : "shuffle off");
	/* the order anew around the title playing (it keeps playing) */
	if (M.n > 0)
		make_order(was);
	mp_log("ui: music: shuffle %s", ui_set.shuffle ? "on" : "off");
}

void ui_music_repeat_cycle(void)
{
	ui_set.repeat = (ui_set.repeat + 1) % 3;
	ui_settings_changed();
	ui_sound(MP_SND_TOGGLE, ui_set.repeat == UI_REPEAT_ONE ? "repeat one" : ui_set.repeat ? "repeat all" : "repeat off");
	mp_log("ui: music: repeat %s", ui_set.repeat == UI_REPEAT_ONE ? "one" : ui_set.repeat ? "all" : "off");
}

void ui_music_stop(const char *why)
{
	if (!M.p)
		return;
	mp_log("ui: music: stopped (%s)", why ? why : "");
	stop_queue(0);
}

void ui_music_shutdown(void)
{
	close_player();
	free(M.q);
	memset(&M, 0, sizeof(M));
}

int ui_music_shuffle(void)
{
	return ui_set.shuffle;
}

int ui_music_repeat(void)
{
	return ui_set.repeat;
}

const ui_track *ui_music_current(void)
{
	return cur();
}

const ui_track *ui_music_upcoming(int k)
{
	int p;

	if (M.n <= 0 || k < 0)
		return NULL;
	p = M.pos + 1 + k;
	if (p >= M.n) {
		if (ui_set.repeat != UI_REPEAT_ALL)
			return NULL;
		p %= M.n;
		if (k >= M.n - 1)
			return NULL;
	}
	return &M.q[M.order[p]];
}

int ui_music_index(int *count)
{
	if (count)
		*count = M.n;
	return M.pos;
}

const char *ui_music_source(void)
{
	return M.source;
}

int ui_music_state(void)
{
	if (M.p)
		return M.st.state;
	return M.ended ? MP_PLAYER_ENDED : MP_PLAYER_PAUSED;
}

int64_t ui_music_position(void)
{
	if (!M.p)
		return 0;
	return M.seeking ? M.seek_target : M.st.position_us;
}

int64_t ui_music_duration(void)
{
	const ui_track *t = cur();

	if (M.p && M.st.duration_us > 0)
		return M.st.duration_us;
	return t ? t->duration_us : 0;
}

int ui_music_seeking(void)
{
	return M.p && M.seeking;
}

const mp_player_status *ui_music_status(void)
{
	return &M.st;
}

/* ---- once a frame -------------------------------------------------------------------------------------------------- */
static const char *state_name(int s)
{
	static const char *const n[] = { "opening", "playing", "paused", "buffering", "seeking", "ended", "failed" };

	return s >= 0 && s <= MP_PLAYER_FAILED ? n[s] : "?";
}

void ui_music_update(void)
{
	ui_track *t;

	if (!M.p)
		return;
	mp_player_status_get(M.p, &M.st);
	(void)mp_player_frame(M.p, ui_display_time());   /* (sound only: never a picture - the engine's turn) */
	t = cur();
	if (M.st.state != M.last_state) {
		mp_log("ui: music: %s \"%s\"", state_name(M.st.state), ui_music_title_of(t));
		M.last_state = M.st.state;
		if (M.st.state == MP_PLAYER_PLAYING)
			M.fails = 0;
	}
	/* the engine's tags for a title the library had none for */
	if (t && M.st.title[0] && !t->title[0]) {
		ui_copy(t->title, (int)sizeof(t->title), M.st.title);
		ui_copy(t->artist, (int)sizeof(t->artist), M.st.artist);
		ui_copy(t->album, (int)sizeof(t->album), M.st.album);
	}
	if (M.st.state == MP_PLAYER_FAILED) {
		const char *e = mp_player_error(M.p);
		char err[256];

		ui_copy(err, (int)sizeof(err), e ? e : "");
		failed(err);
		return;
	}
	if (M.st.state == MP_PLAYER_ENDED) {
		if (ui_set.repeat == UI_REPEAT_ONE)
			play_pos(M.pos, "repeat one");
		else if (M.pos + 1 < M.n)
			play_pos(M.pos + 1, "the end of the title");
		else if (ui_set.repeat == UI_REPEAT_ALL) {
			/* shuffled: a new order for the next round, not starting with the title just heard */
			const int keep = M.order[M.pos];

			if (ui_set.shuffle && M.n > 1)
				make_order((keep + 1 + (int)(M.shuffles % (uint32_t)(M.n - 1))) % M.n);
			play_pos(0, "repeat all");
		} else {
			mp_log("ui: music: the queue ended");
			stop_queue(1);
			M.pos = 0;
		}
		return;
	}
	if (M.seeking && !M.seek_sent && ui_f.now - M.seek_t >= T_SEEK_COMMIT) {
		mp_log("ui: music: seek to %.1f s", (double)M.seek_target / 1e6);
		mp_player_seek(M.p, M.seek_target, 0);
		M.seek_sent = 1;
		M.seek_sent_t = ui_f.now;
	}
	if (M.seek_sent && M.st.state != MP_PLAYER_SEEKING &&
	    (llabs(M.st.position_us - M.seek_target) < 1500000 || ui_f.now - M.seek_sent_t > 3000000))
		M.seeking = M.seek_sent = 0;
}

/* ---- drawing ------------------------------------------------------------------------------------------------------- */
void ui_cover(float x, float y, float size, float radius, const char *seed, float alpha)
{
	uint32_t top, bottom;
	const float cx = x + size * 0.5f, cy = y + size * 0.5f;

	if (!(alpha > 0.004f) || !(size > 1.0f))
		return;
	ui_tint(seed, 1, &top, &bottom);
	ui_alpha_push(alpha);
	if (size >= 160.0f)
		ui_soft(x + size * 0.04f, y + size * 0.05f, size * 0.92f, size, radius, size * 0.12f, 0x0000008Cu);
	ui_fill_v(x, y, size, size, radius, top, bottom);
	/* depth: a darker lower half, then soft rings around the middle (a record's grooves) */
	ui_fill_v(x, y + size * 0.45f, size, size * 0.55f, radius, 0x00000000u, 0x00000040u);
	if (size >= 96.0f) {
		ui_stroke(cx - size * 0.40f, cy - size * 0.40f, size * 0.80f, size * 0.80f, size * 0.40f, size * 0.006f + 1.0f,
		          0xFFFFFF14u);
		ui_stroke(cx - size * 0.29f, cy - size * 0.29f, size * 0.58f, size * 0.58f, size * 0.29f, size * 0.006f + 1.0f,
		          0xFFFFFF10u);
	}
	ui_stroke(x, y, size, size, radius, size >= 160.0f ? 2.0f : 1.0f, 0xFFFFFF1Fu);
	/* the note, with a soft shadow */
	ui_icon_mid(MP_ICON_MUSIC, cx + size * 0.012f, cy + size * 0.02f, size * 0.46f, 0x00000047u);
	ui_icon_mid(MP_ICON_MUSIC, cx, cy, size * 0.46f, 0xFFFFFFEBu);
	ui_alpha_pop();
}

/* three small bars that dance while the music plays and rest while it is paused */
static void eq_bars(float x, float cy, float h, uint32_t c, int moving)
{
	const float w = h * 0.2f, gap = h * 0.13f, t = (float)(ui_f.now % 4000000) / 1e6f;
	int i;

	for (i = 0; i < 3; i++) {
		const float ph = (float)i * 1.7f;
		const float k = moving ? 0.35f + 0.65f * (0.5f + 0.5f * sinf(t * (6.0f + (float)i * 1.3f) + ph)) : 0.32f;
		const float bh = h * k;

		ui_fill(x + (float)i * (w + gap), cy + h * 0.5f - bh, w, bh, w * 0.5f, c);
	}
}

void ui_minibar(float x, float y, float w, float focus, float alpha)
{
	const ui_track *t = cur();
	const float h = UI_MINIBAR_H, r = h * 0.5f, cs = h - 16.0f;
	const int64_t dur = ui_music_duration(), pos = ui_music_position();
	const float prog = dur > 0 ? ui_clampf((float)((double)pos / (double)dur), 0.0f, 1.0f) : 0.0f;
	const int paused = M.st.state == MP_PLAYER_PAUSED;
	const int moving = !paused && M.st.state == MP_PLAYER_PLAYING;
	const char *artist;
	float tx, right, kw;

	if (!M.p || !t || !(alpha > 0.004f))
		return;
	focus = ui_clampf(focus, 0.0f, 1.0f);
	artist = t->artist[0] ? t->artist : ui_s(S_UNKNOWN_ARTIST);
	ui_alpha_push(alpha);
	ui_soft(x + 12.0f, y + 12.0f, w - 24.0f, h, r, 32.0f, 0x00000080u);
	if (focus > 0.004f) {
		ui_soft(x - 2.0f, y - 4.0f, w + 4.0f, h + 6.0f, r + 2.0f, UI_FOCUS_GLOW, ui_alpha(UI_TEAL, 0.38f * focus));
		ui_soft(x - 2.0f, y + 2.0f, w + 4.0f, h + 4.0f, r + 2.0f, UI_FOCUS_GLOW, ui_alpha(UI_VIOLET, 0.38f * focus));
		ui_fill_v(x, y, w, h, r, ui_alpha(UI_TEAL, focus), ui_alpha(UI_VIOLET, focus));
		ui_fill(x + UI_FOCUS_RING, y + UI_FOCUS_RING, w - 2.0f * UI_FOCUS_RING, h - 2.0f * UI_FOCUS_RING,
		        r - UI_FOCUS_RING, ui_mix(0x1A2338FFu, UI_SURFACE_FOCUS, focus));
	} else {
		ui_fill(x, y, w, h, r, 0x1A2338FFu);
		ui_stroke(x, y, w, h, r, UI_LINE_W, 0xFFFFFF17u);
	}
	/* the cover, round; while the music plays its note gives way to the dancing bars */
	ui_cover(x + 8.0f, y + 8.0f, cs, cs * 0.5f, ui_music_title_of(t), 1.0f);
	if (moving) {
		ui_circle(x + 8.0f + cs * 0.5f, y + 8.0f + cs * 0.5f, cs * 0.5f, 0.0f, 0x00000099u);
		eq_bars(x + 8.0f + cs * 0.5f - 11.0f, y + h * 0.5f + 2.0f, 22.0f, 0xFFFFFFF2u, 1);
	}
	/* the right end: the pad's START and what it does */
	right = x + w - 24.0f;
	kw = ui_pad_key(MP_KEY_PLAY, 0.0f, 0.0f, 30.0f, UI_TEXT2, 0);
	ui_pad_key(MP_KEY_PLAY, right - kw, y + h * 0.5f, 30.0f, ui_mix(UI_TEXT2, UI_TEXT, focus), 1);
	right -= kw + 14.0f;
	ui_icon_mid(paused ? MP_ICON_PLAY : MP_ICON_PAUSE, right - 18.0f, y + h * 0.5f, 34.0f, UI_TEXT);
	right -= 36.0f + 22.0f;
	/* the title and the artist, a hairline of the progress under them */
	tx = x + 8.0f + cs + 18.0f;
	ui_text_mid_sized(MP_FONT_REGULAR, 28.0f, 0.0f, tx, y + 23.0f, right - tx, MP_ALIGN_LEFT, UI_TEXT,
	                  ui_music_title_of(t));
	ui_text_mid_sized(MP_FONT_REGULAR, 22.0f, 0.0f, tx, y + 47.0f, right - tx, MP_ALIGN_LEFT, UI_TEXT2, artist);
	{
		const float pw = right - tx, py = y + h - 11.0f;

		ui_fill(tx, py, pw, 3.0f, 1.5f, 0xFFFFFF1Au);
		if (prog > 0.0f)
			ui_accent_pill(tx, py, 3.0f + (pw - 3.0f) * prog, 3.0f, 0.0f, prog, 1.0f);
	}
	ui_alpha_pop();
}
