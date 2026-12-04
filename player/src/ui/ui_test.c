/* ui_test.c - TEE Media Player PS3: the test playlist. When the platform names one (mp_test_playlist: the console's
   flag PLAY -> /dev_hdd0/tmp/teemp/playlist.txt, the simulator's MP_SIM_PLAYLIST), the UI plays its entries one after
   the other through its real screens, so that a console run needs no hand on the pad: from the home screen (or the
   browser) the player screen opens with the entry's file; the entry's keys are pressed at their times (they reach the
   screens the way the pad's do); BACK when the entry's time is up; the player's state is logged every second and a
   result line closes each entry; after the last the app ends ("the test playlist is done").

   The file: one entry a line; "#" starts a comment; blank lines are skipped.
     <path> [<seconds>] [<KEY>@<time> ...] [SHOT@<time> ...]
   <path>: absolute, in double quotes when it has spaces. <seconds>: how long the entry plays before BACK; none or 0:
   until the file's end (the player shows "Ende" and goes back by itself), at most MAX_ENTRY_S. KEY: OK, BACK, LEFT,
   RIGHT, UP, DOWN, L1, R1, TRIANGLE, SQUARE, START; <time>: seconds (decimals allowed) after the player screen was
   asked for. SHOT@<time>: a screenshot of that moment (mp_test_shot_now). A key falls due only while the player
   screen is on top (else it is logged as skipped - never a BACK on the home screen, which would ask to quit).
   The entry PROBE <path> [<seconds>] opens the file's container in a thread of its own, with the demuxer's trace on
   (mp_demux_trace: its first PROBE_TRACE steps into the log), and reads up to 300 packets; the UI waits up to
   <seconds> (default 20) on the home screen - a probe that does not come back is logged as stuck and left behind (the
   UI goes on and the app can end), so that a file the demuxer stands still on shows where without freezing the app.
   The entry HOME <seconds> [<KEY>@<time> ...] [SHOT@<time> ...] instead stays on the home screen that long: its
   keys go to whatever screen is on top (to look at the settings, the info screen or the gallery - they must lead back
   to the home screen, the browser or the gallery, which ends the entry after <seconds>), its screenshots are taken
   there. A screenshot costs the UI thread a frame or more, so the performance entries take none.
   V0.0.2: the entry MUSIC <path> [<seconds>] [<KEY>@<time> ...] [SHOT@<time> ...] plays a sound file through the
   music player: the queue is its folder's titles when the library knows the file (mp_library_find, the folder as
   the gallery lists it), else the file alone; its keys go to whatever screen is on top (the music player, or home and
   the gallery behind it - START pauses there); after <seconds> (none or 0: until the queue has ended, at most
   MAX_ENTRY_S) the music stops and BACK leaves the music player. Every second a line, at the end a result line.
   KEEP among its words (MUSIC <path> <seconds> KEEP ...): the music plays on after the entry - the next entries run
   with it (a VIEW's slideshow with music: the VIEW lines give its position, so a stall shows); a video or the
   playlist's end stops it.
   Leaf 2.7: the entry VIEW <path> [<seconds>] [<KEY>@<time> ...] [SHOT@<time> ...] opens the picture viewer on a
   picture the way the gallery would: the list is its folder's pictures as the library lists that folder (up to
   VIEW_LIST_MAX, the gallery's order - TEE's own pictures elsewhere in bilder/ do not change it) when the file lies in
   bilder/ and the library knows it, else the picture alone; it waits for the library's first look (at most
   LIB_WAIT_US) and pushes the viewer over the screen on top (home, the browser, the gallery). The times of its keys
   and shots count from that push; the keys go to whatever screen is on top (the viewer; the music player SELECT
   opens) - never a BACK on the home screen. After <seconds> (none or 0: VIEW_DEFAULT_S, at most MAX_ENTRY_S) BACK, one
   at a time, until the home screen is on top. The entry fails when its own picture cannot be read as a file (the
   picture module's "Datei ..." reasons: a path that is not there) - it ends at once and the playlist goes on; a
   picture of the list that is refused (too large, broken) is counted, not a failure. Every second a line, at the end
   a result line with the picture module's figures of the entry (ui_pics_mark / ui_pics_get_stats).

   The log (mp_log), read by the console scripts:
     test: playlist <file>: <n> entries
     test: entry <i>/<n> <path> (<seconds> s, <k> actions)
     test: key <KEY> at <t> s           test: shot at <t> s
     test: t=<t> <state> pos=<s> buf=<s> pictures=<n> dec=<fps> dropped=<n> av=<ms>        (every second)
     test: result <i>/<n> <name>: <state> after <t> s, pos <s> of <s>, pictures <n>, dropped <n> (<m> after the
           first 3 s of playing), decode <fps> (min <fps>), A/V max <ms>[, error: <text>]
     test: playlist done: <n> entries, <k> failed
     test: t=<t> music <state> pos=<s> title="<title>" <i>/<n>                                (MUSIC, every second)
     test: result <i>/<n> MUSIC <name>: <how> after <t> s, <k> titles heard, last "<title>" (<state>, pos <s> of
           <s>)[, error: <text>]
     test: entry <i>/<n> VIEW <path> (<seconds> s, <k> actions)
     test: VIEW: <n> pictures (<the folder's / the file alone>), showing <i> "<name>"
     test: t=<t> view <i>/<n> "<name>" ready|loading|refused "<why>" zoom=<pct>% [slideshow] [info]
           [(the <screen> screen on top)] ui=<fps>[ music=<s>[ paused]]                         (VIEW, every second)
     test: result <i>/<n> VIEW <name>: <how> after <t> s, pictures <k> shown, <r> refused, of <n>; fit decodes <d>
           (average <ms> ms, longest <ms> ms), zoom decodes <d> (average <ms> ms, longest <ms> ms); the most
           textures at once <k> (the viewer's <k>, <kb> KB), the longest frame's textures <us> us; UI <fps> fps,
           longest frame <ms> ms[, error: <text>]
     (<how>: stopped by the playlist, left by a key, failed) */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui.h"

#define MAX_ENTRIES  64
#define MAX_ACTS     32                 /* (24 until the console's ui run of 3 Dec skipped a line of 25) */
#define MAX_ENTRY_S  1200                 /* an entry's longest run (a file that never ends: BACK then) */
#define LIST_MAX     65536                /* the playlist file's largest size */
#define T_IDLE       1000000              /* the home screen / browser stays this long before the next entry */
#define T_SAMPLE     1000000
#define T_DROP_BASE  3000000              /* "dropped after the start": counted from this long after the first
                                             playing sample */
#define SHOT_KEY     (-1)
#define PROBE_TRACE  3000                 /* the demuxer's steps a PROBE logs */
#define VIEW_DEFAULT_S 20                 /* a VIEW without seconds */
#define VIEW_LIST_MAX  512                /* the pictures of a VIEW's folder, at most */
#define LIB_WAIT_US    10000000           /* a VIEW waits this long at most for the library's first look */
#define BACK_EVERY     300000             /* VIEW's end: a BACK at most this often ... */
#define BACKS_MAX      16                 /* ... and at most this many */
#define HOME_WAIT_US   15000000           /* ... and this long, else the entry ends where it is */

typedef struct {
	int key;                              /* MP_KEY_* or SHOT_KEY */
	int64_t t;                            /* us after the open */
	int done;
} act;

enum { K_PLAY = 0, K_HOME, K_PROBE, K_MUSIC, K_VIEW };

typedef struct {
	int kind;                             /* K_* */
	char path[UI_PATH];
	int seconds;                          /* 0: to the end */
	int keep;                             /* MUSIC ... KEEP: the music plays on after the entry (V0.0.2) */
	int nacts;
	act acts[MAX_ACTS];
} entry;

enum { T_OFF = 0, T_WAIT, T_PLAY, T_HOME, T_PROBE, T_MUSIC, T_MUSIC_END, T_VIEW_WAIT, T_VIEW, T_VIEW_END, T_DONE };

/* a PROBE's thread and what it found (each its own: a stuck one is left behind) */
typedef struct {
	char path[UI_PATH];
	volatile int done;
	int64_t open_ms, total_ms;
	char msg[256];
} probe_job;

static struct {
	int state;
	entry *e;
	int n, cur, failed;
	int64_t idle_t0;                      /* since when the home screen / browser is idle (0: not idle) */
	int64_t t_open, next_sample;
	int back_sent, saw_player;
	/* the entry's figures */
	mp_player_status last;
	int64_t last_pictures;
	int have_last;
	char error[256];
	int64_t first_play;                   /* the first sample in PLAYING (0: none yet) */
	int drop_base, drop_base_set;
	double dec_sum, dec_min;
	int dec_n;
	int64_t av_max;
	/* the UI's frames: counted from the entry's start, the longest gap between two (screenshots make long ones) */
	int64_t frame0, frame_t, frame_max, sample_frame, sample_t;
	probe_job *probe;
	/* MUSIC */
	char music_last[512];                 /* the title playing (its path), to count the titles heard */
	int music_titles, music_played;
	int64_t music_end_t;
	/* VIEW */
	int view_first, view_n;               /* the entry's own picture in the viewer's list, the list's length */
	int view_shown, view_refused, view_left;
	unsigned char view_flags[VIEW_LIST_MAX];   /* a picture's: 1 shown, 2 refused */
	int backs;
	int64_t back_t, view_end_t;
} T;

static const struct {
	const char *name;
	int key;
} keys[] = {
	{ "OK", MP_KEY_OK }, { "BACK", MP_KEY_BACK }, { "LEFT", MP_KEY_LEFT }, { "RIGHT", MP_KEY_RIGHT },
	{ "UP", MP_KEY_UP }, { "DOWN", MP_KEY_DOWN }, { "L1", MP_KEY_L1 }, { "R1", MP_KEY_R1 },
	{ "TRIANGLE", MP_KEY_OPTIONS }, { "SQUARE", MP_KEY_EXTRA }, { "START", MP_KEY_PLAY }, { "SHOT", SHOT_KEY },
};

static const char *key_name(int k)
{
	size_t i;

	for (i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
		if (keys[i].key == k)
			return keys[i].name;
	return "?";
}

static const char *state_name(int s)
{
	static const char *const n[] = { "opening", "playing", "paused", "buffering", "seeking", "ended", "failed" };

	return s >= 0 && s < (int)(sizeof(n) / sizeof(n[0])) ? n[s] : "?";
}

static double sec(int64_t us)
{
	return (double)us / 1e6;
}

/* ---- the file ------------------------------------------------------------------------------------------------------ */
/* the next token of a line: a word, or a quoted string; returns its length (0: the line's end) and moves *p on */
static int token(const char **p, char *out, int max)
{
	const char *s = *p;
	int n = 0;

	while (*s == ' ' || *s == '\t')
		s++;
	if (!*s || *s == '#') {
		*p = s;
		return 0;
	}
	if (*s == '"') {
		s++;
		while (*s && *s != '"') {
			if (n < max - 1)
				out[n++] = *s;
			s++;
		}
		if (*s == '"')
			s++;
	} else {
		while (*s && *s != ' ' && *s != '\t') {
			if (n < max - 1)
				out[n++] = *s;
			s++;
		}
	}
	out[n] = 0;
	*p = s;
	return n > 0 ? n : 1;
}

static int parse_act(const char *t, act *a)
{
	const char *at = strchr(t, '@');
	char name[16], *end;
	double v;
	size_t i, n;

	if (!at || at == t || (n = (size_t)(at - t)) >= sizeof(name))
		return -1;
	memcpy(name, t, n);
	name[n] = 0;
	v = strtod(at + 1, &end);
	if (end == at + 1 || *end || !(v >= 0.0) || v > (double)MAX_ENTRY_S)
		return -1;
	for (i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
		if (!strcmp(keys[i].name, name)) {
			a->key = keys[i].key;
			a->t = (int64_t)(v * 1e6 + 0.5);
			a->done = 0;
			return 0;
		}
	return -1;
}

static int parse_line(const char *line, int no, entry *e)
{
	char t[UI_PATH];
	const char *p = line;
	int n;

	memset(e, 0, sizeof(*e));
	if (!token(&p, t, (int)sizeof(t)))
		return 1;                         /* blank or a comment */
	if (!strcmp(t, "PROBE")) {
		e->kind = K_PROBE;
		e->seconds = 20;
		if (!token(&p, t, (int)sizeof(t)) || t[0] != '/') {
			mp_log("test: playlist line %d: PROBE without an absolute path - skipped", no);
			return -1;
		}
	} else if (!strcmp(t, "MUSIC")) {
		e->kind = K_MUSIC;
		if (!token(&p, t, (int)sizeof(t)) || t[0] != '/') {
			mp_log("test: playlist line %d: MUSIC without an absolute path - skipped", no);
			return -1;
		}
	} else if (!strcmp(t, "VIEW")) {
		e->kind = K_VIEW;
		if (!token(&p, t, (int)sizeof(t)) || t[0] != '/') {
			mp_log("test: playlist line %d: VIEW without an absolute path - skipped", no);
			return -1;
		}
	} else if (!strcmp(t, "HOME"))
		e->kind = K_HOME;
	else if (t[0] != '/') {
		mp_log("test: playlist line %d: \"%s\" is not an absolute path - skipped", no, t);
		return -1;
	}
	snprintf(e->path, sizeof(e->path), "%s", t);
	while ((n = token(&p, t, (int)sizeof(t))) > 0) {
		char *end;
		const long v = strtol(t, &end, 10);

		if (!*end && end != t) {
			if (v < 0 || v > MAX_ENTRY_S) {
				mp_log("test: playlist line %d: %ld seconds - skipped", no, v);
				return -1;
			}
			e->seconds = (int)v;
		} else if (e->kind == K_MUSIC && !strcmp(t, "KEEP"))
			e->keep = 1;
		else if (e->nacts < MAX_ACTS && parse_act(t, &e->acts[e->nacts]) == 0)
			e->nacts++;
		else {
			mp_log("test: playlist line %d: \"%s\" not understood (or more than %d actions) - skipped", no, t,
			       MAX_ACTS);
			return -1;
		}
	}
	return 0;
}

void ui_test_init(void)
{
	const char *list = mp_test_playlist();
	char *buf, *line, *next;
	int64_t len;
	int no = 0;

	memset(&T, 0, sizeof(T));
	if (!list)
		return;
	buf = malloc(LIST_MAX + 1);
	T.e = calloc(MAX_ENTRIES, sizeof(entry));
	if (!buf || !T.e) {
		mp_log("test: no memory for the playlist - the app runs as usual");
		free(buf);
		free(T.e);
		T.e = NULL;
		return;
	}
	len = mp_load_file(list, buf, LIST_MAX);
	if (len < 0) {
		mp_log("test: playlist %s: %s - the app runs as usual", list,
		       len == -1 ? "absent" : len == -3 ? "larger than 64 KB" : "a read error");
		free(buf);
		free(T.e);
		T.e = NULL;
		return;
	}
	buf[len] = 0;
	for (line = buf; line && *line; line = next) {
		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		if (strchr(line, '\r'))
			*strchr(line, '\r') = 0;
		no++;
		if (T.n >= MAX_ENTRIES) {
			mp_log("test: playlist: more than %d entries - the rest skipped", MAX_ENTRIES);
			break;
		}
		if (parse_line(line, no, &T.e[T.n]) == 0)
			T.n++;
	}
	free(buf);
	mp_log("test: playlist %s: %d entries", list, T.n);
	T.state = T_WAIT;
}

/* ---- PROBE --------------------------------------------------------------------------------------------------------- */
static void probe_main(void *arg)
{
	probe_job *j = arg;
	char err[256];
	mp_packet pk;
	mp_demux *d;
	const int64_t t0 = mp_time_us();
	int n = 0, r = 1;

	err[0] = 0;
	mp_demux_trace(PROBE_TRACE);
	d = mp_demux_open(j->path, err, (int)sizeof(err));
	j->open_ms = (mp_time_us() - t0) / 1000;
	mp_demux_trace(0);
	if (!d)
		snprintf(j->msg, sizeof(j->msg), "open failed: %s", err[0] ? err : "?");
	else {
		while (n < 300 && (r = mp_demux_read(d, &pk)) == 1)
			n++;
		snprintf(j->msg, sizeof(j->msg), "%s, %d tracks, %d packets read (%s)", mp_demux_format(d), mp_demux_ntracks(d),
		         n, r == 1 ? "stopped at 300" : r == 0 ? "the end" : "a read error");
		mp_demux_close(d);
	}
	j->total_ms = (mp_time_us() - t0) / 1000;
	__sync_synchronize();
	j->done = 1;
}

/* ---- a frame ------------------------------------------------------------------------------------------------------ */
static int player_on_top(void)
{
	return ui_nav_top() == &scr_player;
}

static int idle_screen(void)
{
	const ui_screen *t = ui_nav_top();

	return t && (t == &scr_home || t == &scr_browser || t == &scr_gallery) && !ui_nav_busy();
}

/* ---- MUSIC ------------------------------------------------------------------------------------------------------- */
static const char *music_state_name(void)
{
	static const char *const n[] = { "opening", "playing", "paused", "buffering", "seeking", "ended", "failed" };
	const int s = ui_music_state();

	if (!ui_music_active())
		return s == MP_PLAYER_ENDED ? "ended" : "stopped";
	return s >= 0 && s <= MP_PLAYER_FAILED ? n[s] : "?";
}

/* the queue of a MUSIC entry: the file's folder as the gallery lists it when the library knows the file, else the
   file alone; returns its size (the entry's file at *first) */
static int music_queue(const char *path, int *first, char *source, int slen)
{
	ui_track *q = ui_music_queue();
	mp_lib_item it, *items = NULL;
	int nq = 0, i, n, kind;

	*first = 0;
	if (!q)
		return 0;
	if (mp_library_find(path, &it) && !it.is_dir && (items = malloc(sizeof(mp_lib_item) * 256)) != NULL) {
		char rel[384];
		const char *slash = strrchr(it.rel, '/');

		kind = mp_library_kind_of(it.name, MP_LIB_AUDIO);
		snprintf(rel, sizeof(rel), "%.*s", slash ? (int)(slash - it.rel) : 0, it.rel);
		n = mp_library_list(kind < 0 ? MP_LIB_AUDIO : kind, rel, items, 256);
		for (i = 0; i < n && i < 256; i++) {
			if (items[i].is_dir || !items[i].probed || (!items[i].playable && strcmp(items[i].path, path)))
				continue;
			if (!strcmp(items[i].path, path))
				*first = nq;
			ui_track_of(&q[nq++], &items[i]);
		}
		ui_copy(source, slen, rel[0] ? (strrchr(rel, '/') ? strrchr(rel, '/') + 1 : rel) : "Musik");
		free(items);
		if (nq)
			return nq;
	}
	memset(&q[0], 0, sizeof(q[0]));
	ui_copy(q[0].path, (int)sizeof(q[0].path), path);
	{
		const char *b = strrchr(path, '/');

		ui_strip_ext(q[0].file, (int)sizeof(q[0].file), b ? b + 1 : path);
	}
	ui_copy(source, slen, "Test");
	return 1;
}

static void music_sample(void)
{
	const ui_track *t = ui_music_current();
	int count, idx;

	if (t && ui_music_active() && strcmp(t->path, T.music_last)) {
		ui_copy(T.music_last, (int)sizeof(T.music_last), t->path);
		T.music_titles++;
	}
	if (ui_music_active() && ui_music_state() == MP_PLAYER_PLAYING)
		T.music_played = 1;
	if (ui_f.now < T.next_sample)
		return;
	T.next_sample = ui_f.now + T_SAMPLE;
	idx = ui_music_index(&count);
	mp_log("test: t=%.1f music %s pos=%.2f title=\"%s\" %d/%d", sec(ui_f.now - T.t_open), music_state_name(),
	       sec(ui_music_position()), ui_music_title_of(t), idx + 1, count);
}

static void music_result(void)
{
	const entry *e = &T.e[T.cur];
	const char *name = strrchr(e->path, '/');
	const ui_track *t = ui_music_current();

	name = name ? name + 1 : e->path;
	if (!T.music_played)
		T.failed++;
	mp_log("test: result %d/%d MUSIC %s: %s after %.1f s, %d titles heard, last \"%s\" (%s, pos %.2f of %.2f)%s",
	       T.cur + 1, T.n, name, !T.music_played ? "failed" : ui_music_state() == MP_PLAYER_ENDED && !ui_music_active() ?
	       "the queue ended" : "stopped by the playlist", sec(ui_f.now - T.t_open), T.music_titles, ui_music_title_of(t),
	       music_state_name(), sec(ui_music_position()), sec(ui_music_duration()),
	       !T.music_played ? ", error: no title played" : "");
}

/* VIEW's end: BACK until the home screen is on top - one at a time, each once the screens stand still */
static void view_back(ui_key *k, int *n, int max)
{
	const ui_screen *top = ui_nav_top();

	if (!top || top == &scr_home || ui_nav_busy() || *n >= max || T.backs >= BACKS_MAX ||
	    (T.back_t && ui_f.now - T.back_t < BACK_EVERY) || !strcmp(ui_screen_name(), "dialog"))
		return;
	k[*n].key = MP_KEY_BACK;
	k[*n].repeat = 0;
	(*n)++;
	T.backs++;
	T.back_t = ui_f.now;
	mp_log("test: key BACK at %.1f s (%s; the %s screen on top)", sec(ui_f.now - T.t_open),
	       T.error[0] ? "the entry failed" : T.view_left ? "the viewer was left" : "the entry's time is up", top->name);
}

void ui_test_input(ui_key *k, int *n, int max)
{
	entry *e;
	int64_t t;
	int i;

	if (T.state == T_VIEW_END) {
		view_back(k, n, max);
		return;
	}
	if (T.state != T_PLAY && T.state != T_HOME && T.state != T_MUSIC && T.state != T_VIEW)
		return;
	e = &T.e[T.cur];
	t = ui_f.now - T.t_open;
	for (i = 0; i < e->nacts; i++) {
		act *a = &e->acts[i];

		if (a->done || t < a->t)
			continue;
		a->done = 1;
		if (a->key == SHOT_KEY) {
			mp_test_shot_now();
			mp_log("test: shot at %.1f s", sec(t));
		} else if (T.state == T_PLAY && !player_on_top())
			mp_log("test: key %s at %.1f s skipped: the player screen is gone", key_name(a->key), sec(t));
		else if (T.state == T_VIEW && a->key == MP_KEY_BACK && ui_nav_top() == &scr_home)
			mp_log("test: key BACK at %.1f s skipped: the home screen is on top (it would ask to quit)", sec(t));
		else if (*n < max) {
			k[*n].key = a->key;
			k[*n].repeat = 0;
			(*n)++;
			mp_log("test: key %s at %.1f s", key_name(a->key), sec(t));
		}
	}
	if (T.state == T_HOME || T.state == T_MUSIC || T.state == T_VIEW)
		return;
	if (!T.back_sent && player_on_top() &&
	    ((e->seconds > 0 && t >= (int64_t)e->seconds * 1000000) || t >= (int64_t)MAX_ENTRY_S * 1000000) && *n < max) {
		T.back_sent = 1;
		k[*n].key = MP_KEY_BACK;
		k[*n].repeat = 0;
		(*n)++;
		mp_log("test: key BACK at %.1f s (%s)", sec(t), e->seconds > 0 ? "the entry's time is up" : "the time limit");
	}
}

/* the UI's frame rate since the last call (the per-second lines) */
static double ui_fps(void)
{
	const int64_t f = (int64_t)ui_f.frame - T.sample_frame, dt = ui_f.now - T.sample_t;
	const double r = T.sample_t && dt > 0 ? (double)f * 1e6 / (double)dt : 0.0;

	T.sample_frame = (int64_t)ui_f.frame;
	T.sample_t = ui_f.now;
	return r;
}

/* once a frame: the longest gap between two frames of the entry */
static void frame_tick(void)
{
	if (T.frame_t && ui_f.now - T.frame_t > T.frame_max)
		T.frame_max = ui_f.now - T.frame_t;
	T.frame_t = ui_f.now;
}

/* "UI <fps> fps, longest frame <ms> ms" over the entry */
static void ui_figures(char *b, int n)
{
	const int64_t dt = ui_f.now - T.t_open;

	snprintf(b, (size_t)n, "UI %.1f fps, longest frame %lld ms",
	         dt > 0 ? (double)((int64_t)ui_f.frame - T.frame0) * 1e6 / (double)dt : 0.0,
	         (long long)(T.frame_max / 1000));
}

/* the player screen's failure, once it has one */
static void failure(void)
{
	mp_player_status s;
	int64_t shown;
	const char *why = NULL;

	scr_player_peek(&s, &shown, &why);
	if (why && !T.error[0])
		snprintf(T.error, sizeof(T.error), "%s", why);
}

static void sample(void)
{
	mp_player_status s;
	int64_t shown, t;
	const char *why;

	if (!scr_player_peek(&s, &shown, &why))
		return;
	T.last = s;
	T.last_pictures = shown;
	T.have_last = 1;
	if (ui_f.now < T.next_sample)
		return;
	T.next_sample = ui_f.now + T_SAMPLE;
	t = ui_f.now - T.t_open;
	mp_log("test: t=%.1f %s pos=%.2f buf=%.2f pictures=%lld dec=%.1f dropped=%d av=%+lld ms ui=%.1f", sec(t),
	       state_name(s.state), sec(s.position_us), sec(s.buffered_us), (long long)shown, s.decode_fps, s.dropped,
	       (long long)(s.av_offset_us / 1000), ui_fps());
	if (s.state != MP_PLAYER_PLAYING)
		return;
	if (!T.first_play)
		T.first_play = ui_f.now;
	if (!T.drop_base_set && ui_f.now - T.first_play >= T_DROP_BASE) {
		T.drop_base = s.dropped;
		T.drop_base_set = 1;
	}
	if (ui_f.now - T.first_play >= 2 * T_SAMPLE && s.decode_fps > 0.0) {
		if (!T.dec_n || s.decode_fps < T.dec_min)
			T.dec_min = s.decode_fps;
		T.dec_sum += s.decode_fps;
		T.dec_n++;
	}
	if (llabs(s.av_offset_us) > T.av_max)
		T.av_max = llabs(s.av_offset_us);
}

static void result(void)
{
	const entry *e = &T.e[T.cur];
	const char *name = strrchr(e->path, '/');
	const mp_player_status *s = &T.last;
	const char *how;
	char fig[96];

	failure();
	name = name ? name + 1 : e->path;
	if (T.error[0] || !T.have_last)
		T.failed++;
	if (!T.have_last) {
		mp_log("test: result %d/%d %s: failed after %.1f s, not opened: %s", T.cur + 1, T.n, name,
		       sec(ui_f.now - T.t_open), T.error[0] ? T.error : "(no reason given)");
		return;
	}
	how = T.error[0] ? "failed" : s->state == MP_PLAYER_ENDED ? "ended" : T.back_sent ? "stopped by the playlist" :
	      "stopped by a key";
	ui_figures(fig, (int)sizeof(fig));
	mp_log("test: result %d/%d %s: %s after %.1f s (last %s), pos %.2f of %.2f, pictures %lld, dropped %d (%d after "
	       "the first 3 s of playing), decode %.1f (min %.1f), A/V max %lld ms, %s%s%s",
	       T.cur + 1, T.n, name, how, sec(ui_f.now - T.t_open), state_name(s->state), sec(s->position_us),
	       sec(s->duration_us), (long long)T.last_pictures, s->dropped,
	       T.drop_base_set ? s->dropped - T.drop_base : 0, T.dec_n ? T.dec_sum / T.dec_n : 0.0,
	       T.dec_n ? T.dec_min : 0.0, (long long)(T.av_max / 1000), fig, T.error[0] ? ", error: " : "", T.error);
}

/* ---- VIEW -------------------------------------------------------------------------------------------------------- */
/* the viewer pushed on the entry's picture: its folder's pictures as the library lists them (the file in bilder/
   and known), else the picture alone */
static void view_open(const entry *e)
{
	const char *pics = mp_library_folder(MP_LIB_PICTURES), *base = strrchr(e->path, '/');
	const size_t plen = pics ? strlen(pics) : 0;
	mp_lib_item it, *items = NULL;
	char folder[384];
	int n = 0, first = 0, i, known, k;

	known = mp_library_find(e->path, &it);
	if (known && it.is_dir) {
		snprintf(T.error, sizeof(T.error), "a folder, not a picture");
		return;
	}
	folder[0] = 0;
	if (known && plen && !strncmp(e->path, pics, plen) && e->path[plen] == '/' &&
	    (items = malloc(sizeof(mp_lib_item) * VIEW_LIST_MAX)) != NULL) {
		const char *slash = strrchr(it.rel, '/');

		snprintf(folder, sizeof(folder), "%.*s", slash ? (int)(slash - it.rel) : 0, it.rel);
		n = mp_library_list(MP_LIB_PICTURES, folder, items, VIEW_LIST_MAX);
		if (n > VIEW_LIST_MAX)
			n = VIEW_LIST_MAX;
		for (first = -1, i = 0; i < n; i++)
			if (!strcmp(items[i].path, e->path)) {
				first = i;
				break;
			}
		if (first < 0)
			n = 0;
	}
	if (n <= 0) {                         /* the picture alone */
		if (!items && !(items = malloc(sizeof(mp_lib_item)))) {
			snprintf(T.error, sizeof(T.error), "no memory for the viewer's list");
			return;
		}
		if (known)
			items[0] = it;
		else {
			memset(&items[0], 0, sizeof(items[0]));
			ui_copy(items[0].path, (int)sizeof(items[0].path), e->path);
			ui_copy(items[0].name, (int)sizeof(items[0].name), base ? base + 1 : e->path);
			ui_copy(items[0].rel, (int)sizeof(items[0].rel), base ? base + 1 : e->path);
		}
		n = 1;
		first = 0;
		folder[0] = 0;
	}
	if (known)
		mp_library_opened(e->path);       /* (as the gallery does) */
	/* the viewer's own list leaves the folders out: the entry's picture's place in it */
	for (T.view_first = T.view_n = 0, k = 0; k < n; k++)
		if (!items[k].is_dir) {
			if (k < first)
				T.view_first++;
			T.view_n++;
		}
	scr_viewer_open(items, n, first);
	free(items);
	ui_pics_mark();
	T.t_open = ui_f.now;
	T.next_sample = ui_f.now + T_SAMPLE;
	T.frame0 = (int64_t)ui_f.frame;
	T.frame_t = T.frame_max = 0;
	T.sample_frame = (int64_t)ui_f.frame;
	T.sample_t = ui_f.now;
	mp_log("test: VIEW: %d picture%s (%s), showing %d \"%s\"", T.view_n, T.view_n == 1 ? "" : "s",
	       T.view_n > 1 || folder[0] ? "the folder's, as the library lists it" : "the file alone", T.view_first + 1,
	       base ? base + 1 : e->path);
	ui_nav_push(&scr_viewer, "test playlist");
	T.state = T_VIEW;
}

static const char *view_state(const ui_viewer_peek *p, char *b, int n)
{
	if (p->state == UI_PIC_READY)
		return "ready";
	if (p->state != UI_PIC_FAILED)
		return "loading";
	snprintf(b, (size_t)n, "refused \"%s\"", p->why[0] ? p->why : "?");
	return b;
}

/* once a frame: the pictures shown and refused, the entry's own picture's failure, the line every second */
static void view_sample(void)
{
	ui_viewer_peek p;
	const int in = ui_nav_has(&scr_viewer) && scr_viewer_peek(&p);

	if (in && p.cur >= 0 && p.cur < VIEW_LIST_MAX) {
		unsigned char *f = &T.view_flags[p.cur];

		if (p.state == UI_PIC_READY && !(*f & 1)) {
			*f |= 1;
			T.view_shown++;
		} else if (p.state == UI_PIC_FAILED && !(*f & 2)) {
			*f |= 2;
			T.view_refused++;
			mp_log("test: VIEW: %d/%d \"%s\" refused: %s", p.cur + 1, p.n, p.name, p.why);
		}
		/* the entry's own picture cannot be read as a file (a path that is not there): the entry fails */
		if (p.cur == T.view_first && p.state == UI_PIC_FAILED && !strncmp(p.why, "Datei", 5) && !T.error[0])
			snprintf(T.error, sizeof(T.error), "%s", p.why);
	}
	if (ui_f.now < T.next_sample)
		return;
	T.next_sample = ui_f.now + T_SAMPLE;
	if (in) {
		const ui_screen *top = ui_nav_top();
		char st[160], on[64], mus[48];

		on[0] = 0;
		if (top != &scr_viewer)
			snprintf(on, sizeof(on), " (the %s screen on top)", top ? top->name : "-");
		mus[0] = 0;
		if (ui_music_active())
			snprintf(mus, sizeof(mus), " music=%.2f%s", sec(ui_music_position()), ui_music_paused() ? " paused" : "");
		mp_log("test: t=%.1f view %d/%d \"%s\" %s zoom=%d%%%s%s%s ui=%.1f%s", sec(ui_f.now - T.t_open), p.cur + 1,
		       p.n, p.name, view_state(&p, st, (int)sizeof(st)), p.zoom_pct, p.slideshow ? " slideshow" : "",
		       p.info ? " info" : "", on, ui_fps(), mus);
	} else
		mp_log("test: t=%.1f view: the viewer is gone (the %s screen on top) ui=%.1f", sec(ui_f.now - T.t_open),
		       ui_nav_top() ? ui_nav_top()->name : "-", ui_fps());
}

static void view_end(const char *why)
{
	mp_log("test: VIEW: the end after %.1f s (%s) - BACK until the home screen", sec(ui_f.now - T.t_open), why);
	T.state = T_VIEW_END;
	T.view_end_t = ui_f.now;
	T.backs = 0;
	T.back_t = 0;
}

static void view_result(void)
{
	const entry *e = &T.e[T.cur];
	const char *name = strrchr(e->path, '/');
	ui_pics_stats ps;
	char fig[96];

	name = name ? name + 1 : e->path;
	ui_pics_get_stats(&ps);
	ui_figures(fig, (int)sizeof(fig));
	if (T.error[0])
		T.failed++;
	mp_log("test: result %d/%d VIEW %s: %s after %.1f s, pictures %d shown, %d refused, of %d; fit decodes %d (average "
	       "%lld ms, longest %d ms), zoom decodes %d (average %lld ms, longest %d ms); the most textures at once %d (the "
	       "viewer's %d, %lld KB), the longest frame's textures %d us; %s%s%s", T.cur + 1, T.n, name,
	       T.error[0] ? "failed" : T.view_left ? "left by a key" : "stopped by the playlist", sec(ui_f.now - T.t_open),
	       T.view_shown, T.view_refused, T.view_n, ps.win.fit_n,
	       (long long)(ps.win.fit_n ? ps.win.fit_ms_sum / ps.win.fit_n : 0), ps.win.fit_ms_max, ps.win.region_n,
	       (long long)(ps.win.region_n ? ps.win.region_ms_sum / ps.win.region_n : 0), ps.win.region_ms_max,
	       ps.win.tex_max, ps.win.view_tex_max, (long long)(ps.win.view_bytes_max / 1024), ps.win.upload_us_max, fig,
	       T.error[0] ? ", error: " : "", T.error);
}

void ui_test_update(void)
{
	entry *e;

	if (T.state == T_PLAY || T.state == T_HOME || T.state == T_MUSIC || T.state == T_VIEW || T.state == T_VIEW_END)
		frame_tick();
	switch (T.state) {
	case T_WAIT:
		if (!idle_screen()) {
			T.idle_t0 = 0;
			break;
		}
		if (!T.idle_t0) {
			T.idle_t0 = ui_f.now;
			break;
		}
		if (ui_f.now - T.idle_t0 < T_IDLE)
			break;
		if (T.cur >= T.n) {
			mp_log("test: playlist done: %d entries, %d failed", T.n, T.failed);
			T.state = T_DONE;
			ui_quit("the test playlist is done");
			break;
		}
		e = &T.e[T.cur];
		if (e->kind == K_PROBE) {
			probe_job *j = calloc(1, sizeof(*j));

			T.t_open = ui_f.now;
			mp_log("test: entry %d/%d PROBE %s (up to %d s)", T.cur + 1, T.n, e->path, e->seconds);
			if (j) {
				snprintf(j->path, sizeof(j->path), "%s", e->path);
				if (!mp_thread_start(probe_main, j, MP_PRIO_LOW, 256 * 1024, "test-probe")) {
					free(j);
					j = NULL;
				}
			}
			if (!j) {
				mp_log("test: result %d/%d PROBE: no thread for it", T.cur + 1, T.n);
				T.failed++;
				T.cur++;
				T.idle_t0 = 0;
				break;
			}
			T.probe = j;
			T.state = T_PROBE;
			break;
		}
		T.frame0 = (int64_t)ui_f.frame;
		T.frame_t = T.frame_max = 0;
		T.sample_frame = (int64_t)ui_f.frame;
		T.sample_t = ui_f.now;
		if (e->kind == K_HOME) {
			T.t_open = ui_f.now;
			mp_log("test: entry %d/%d HOME (%d s, %d actions)", T.cur + 1, T.n, e->seconds, e->nacts);
			T.state = T_HOME;
			break;
		}
		if (e->kind == K_MUSIC) {
			char src[128];
			int first, nq;

			T.t_open = ui_f.now;
			T.next_sample = ui_f.now + T_SAMPLE;
			T.music_last[0] = 0;
			T.music_titles = T.music_played = 0;
			nq = music_queue(e->path, &first, src, (int)sizeof(src));
			mp_log("test: entry %d/%d MUSIC %s (%d s%s, a queue of %d, %d actions)", T.cur + 1, T.n, e->path, e->seconds,
			       e->seconds ? "" : ": to the queue's end", nq, e->nacts);
			ui_music_start(NULL, nq, first, src);
			ui_nav_push(&scr_music, "test playlist");
			T.state = T_MUSIC;
			break;
		}
		if (e->kind == K_VIEW) {
			T.t_open = ui_f.now;
			T.error[0] = 0;
			T.view_first = T.view_n = T.view_shown = T.view_refused = T.view_left = 0;
			memset(T.view_flags, 0, sizeof(T.view_flags));
			mp_log("test: entry %d/%d VIEW %s (%d s, %d actions)", T.cur + 1, T.n, e->path,
			       e->seconds ? e->seconds : VIEW_DEFAULT_S, e->nacts);
			T.state = T_VIEW_WAIT;
			break;
		}
		{
			const char *name = strrchr(e->path, '/');

			memset(&T.last, 0, sizeof(T.last));
			T.have_last = T.back_sent = T.saw_player = 0;
			T.error[0] = 0;
			T.first_play = 0;
			T.drop_base = T.drop_base_set = 0;
			T.dec_sum = T.dec_min = 0.0;
			T.dec_n = 0;
			T.av_max = 0;
			T.last_pictures = 0;
			T.t_open = ui_f.now;
			T.next_sample = ui_f.now + T_SAMPLE;
			mp_log("test: entry %d/%d %s (%d s%s, %d actions)", T.cur + 1, T.n, e->path, e->seconds,
			       e->seconds ? "" : ": to the end", e->nacts);
			scr_player_file(e->path, name ? name + 1 : e->path, NULL);
			ui_nav_push(&scr_player, "test playlist");
			T.state = T_PLAY;
		}
		break;
	case T_PLAY:
		if (player_on_top()) {
			T.saw_player = 1;
			sample();
			failure();
			break;
		}
		if (!T.saw_player || ui_nav_busy())
			break;
		result();
		T.cur++;
		T.idle_t0 = 0;
		T.state = T_WAIT;
		break;
	case T_PROBE: {
		probe_job *j = T.probe;
		const char *name = strrchr(T.e[T.cur].path, '/');

		name = name ? name + 1 : T.e[T.cur].path;
		if (j->done) {
			__sync_synchronize();
			mp_log("test: result %d/%d PROBE %s: open %lld ms, all %lld ms: %s", T.cur + 1, T.n, name,
			       (long long)j->open_ms, (long long)j->total_ms, j->msg);
			free(j);
		} else if (ui_f.now - T.t_open >= (int64_t)T.e[T.cur].seconds * 1000000) {
			mp_log("test: result %d/%d PROBE %s: STUCK - not back after %d s (the demuxer's steps above show where; the "
			       "thread is left behind)", T.cur + 1, T.n, name, T.e[T.cur].seconds);
			T.failed++;
		} else
			break;
		T.probe = NULL;
		T.cur++;
		T.idle_t0 = 0;
		T.state = T_WAIT;
		break;
	}
	case T_MUSIC: {
		const int secs = T.e[T.cur].seconds;
		const int64_t t = ui_f.now - T.t_open;

		music_sample();
		/* the end: the entry's time, the queue's own end (seconds 0), or the time limit */
		if ((secs > 0 && t >= (int64_t)secs * 1000000) || t >= (int64_t)MAX_ENTRY_S * 1000000 ||
		    (secs == 0 && !ui_music_active() && t > 2000000)) {
			music_result();
			if (T.e[T.cur].keep)
				mp_log("test: MUSIC: the music plays on (KEEP) - the next entries with it");
			else
				ui_music_stop("the entry's end");
			if (ui_nav_top() == &scr_music && !ui_nav_busy())
				ui_nav_pop("the test playlist");
			T.music_end_t = ui_f.now;
			T.state = T_MUSIC_END;
		}
		break;
	}
	case T_VIEW_WAIT: {
		mp_lib_stats st;

		/* the library's first look first (the folder's list), at most LIB_WAIT_US */
		mp_library_stats(MP_LIB_PICTURES, &st);
		if (st.scanning && ui_f.now - T.t_open < LIB_WAIT_US)
			break;
		if (st.scanning)
			mp_log("test: VIEW: the library's first look is not done after %d s - on without it",
			       (int)(LIB_WAIT_US / 1000000));
		view_open(&T.e[T.cur]);
		if (T.state != T_VIEW) {          /* (not opened: a folder, no memory) */
			view_result();
			T.cur++;
			T.idle_t0 = 0;
			T.state = T_WAIT;
		}
		break;
	}
	case T_VIEW: {
		const int secs = T.e[T.cur].seconds ? T.e[T.cur].seconds : VIEW_DEFAULT_S;
		const int64_t t = ui_f.now - T.t_open;

		view_sample();
		if (T.error[0])
			view_end("its picture cannot be read: the entry fails");
		else if (!ui_nav_has(&scr_viewer) && !ui_nav_busy()) {
			T.view_left = 1;
			view_end("the viewer was left by a key");
		} else if (t >= (int64_t)secs * 1000000 || t >= (int64_t)MAX_ENTRY_S * 1000000)
			view_end("the entry's time is up");
		break;
	}
	case T_VIEW_END:
		if (ui_nav_has(&scr_viewer))
			view_sample();
		if (ui_nav_top() == &scr_home && !ui_nav_busy()) {
			view_result();
		} else if (T.backs >= BACKS_MAX || ui_f.now - T.view_end_t >= HOME_WAIT_US) {
			if (!T.error[0])
				snprintf(T.error, sizeof(T.error), "not back on the home screen (the %s screen on top)",
				         ui_nav_top() ? ui_nav_top()->name : "-");
			view_result();
		} else
			break;
		T.cur++;
		T.idle_t0 = 0;
		T.state = T_WAIT;
		break;
	case T_MUSIC_END:
		/* back where the entry began (the music player left) before the next */
		if (ui_nav_top() == &scr_music && !ui_nav_busy() && ui_f.now - T.music_end_t > 500000)
			ui_nav_pop("the test playlist");
		if (!idle_screen())
			break;
		T.cur++;
		T.idle_t0 = 0;
		T.state = T_WAIT;
		break;
	case T_HOME:
		if (ui_f.now - T.t_open < (int64_t)T.e[T.cur].seconds * 1000000 || !idle_screen())
			break;
		{
			char fig[96];

			ui_figures(fig, (int)sizeof(fig));
			mp_log("test: result %d/%d HOME: %.1f s, back on the %s screen, %s", T.cur + 1, T.n,
			       sec(ui_f.now - T.t_open), ui_nav_top() ? ui_nav_top()->name : "?", fig);
		}
		T.cur++;
		T.idle_t0 = 0;
		T.state = T_WAIT;
		break;
	default:
		break;
	}
}
