/* ui.h - TEE Media Player PS3: the UI's own interface (src/ui), used by its files, by src/app's mp_main and by the
   UI's tests. Not a contract between the parts: the parts' contracts are src/core/mp_*.h.

   The UI is one thread (the platform's main thread, which runs mp_main): every frame it takes the key presses
   (mp_input_poll and the stick, with auto-repeat), updates the screens and their animations by mp_time_us, draws the
   frame's list (mp_render.h, mp_font.h) and, on the player screen, asks mp_player_frame for the picture. What is slow
   runs elsewhere: listing folders and probing files in the worker thread (ui_worker.c, low priority, one job at a
   time), saving the settings there too; the decoders in the player's threads.

   Files: ui_theme.h (the design system), ui_anim.c (tweens, springs), ui_gfx.c (drawing with the screen transition's
   offset, text, icons, the UI's own glyphs, the accent gradient), ui_widgets.c (cards, rows, chips, switches, sliders,
   bars, the spinner, hints, the header), ui_text.c (German and English strings, numbers, sizes, times, dates, the
   decoders' reasons), ui_settings.c (settings.cfg), ui_input.c (mp_input_repeat), ui_worker.c (folders and probes),
   ui_nav.c (the screen stack, transitions, toasts, the dialog, the frame), scr_*.c (the screens).
   V0.0.2: ui_lib.c (the library's live view: counts, the note "2 neue Videos"), ui_music.c (the music session that
   plays on behind the screens, its mini bar, the generated covers), scr_gallery.c (Videos / Musik / Bilder),
   scr_music.c (the music player); leaf 2.7: ui_pics.c (the gallery's thumbnails and the viewer's pictures: two worker
   threads decode, the drawing thread makes the textures), scr_viewer.c (the picture viewer). */
#ifndef MP_UI_H
#define MP_UI_H
#include <stddef.h>
#include <stdint.h>

#include "mp_assets.h"
#include "mp_audio.h"
#include "mp_demux.h"
#include "mp_font.h"
#include "mp_icons_more.h"                /* (assets/gen) the V0.0.2 icons beyond mp_assets.h: MP_ICON_GALLERY ... */
#include "mp_library.h"
#include "mp_plat.h"
#include "mp_player.h"
#include "mp_render.h"
#include "ui_theme.h"

#define UI_VERSION   MP_APP_VERSION     /* (mp_plat.h: the one place the version is written) */
/* the note's sound when new files arrive */
#define UI_SND_NEWS  MP_SND_NOTIFY
#define UI_PATH      1024                 /* a path's bytes with the NUL */

/* ==== the frame (ui_gfx.c) ========================================================================================= */
typedef struct {
	int64_t now;                          /* mp_time_us at the frame's start */
	float dt;                             /* seconds since the frame before (0 .. 0.1) */
	int64_t frame;                        /* frames since ui_init */
	int disp_w, disp_h;                   /* the display's pixels */
	float px;                             /* display pixels a unit */
	float tx, ty;                         /* the offset of the screen being drawn (its transition) */
	int paused_anim;                      /* the XMB is over the app: ambient animations stand still */
} ui_frame_t;
extern ui_frame_t ui_f;

/* ==== animation (ui_anim.c) ======================================================================================== */
float ui_clampf(float v, float lo, float hi);
float ui_lerp(float a, float b, float t);
float ui_ease_out_cubic(float t);         /* t 0 .. 1 (clamped) */
float ui_ease_in_out_cubic(float t);
float ui_smoothstep(float e0, float e1, float x);
/* the progress (0 .. 1, clamped) of a window that starts at t0 and lasts dur, at ui_f.now */
float ui_phase(int64_t t0, int64_t dur);

/* a value that moves to a target in `dur` with an ease-out cubic, from where it is when told */
typedef struct {
	float from, to;
	int64_t t0, dur;
} ui_tween;
void  ui_tween_set(ui_tween *tw, float v);              /* there at once */
void  ui_tween_to(ui_tween *tw, float to, int64_t dur); /* from its value now (nothing when already heading there) */
float ui_tween_get(const ui_tween *tw);
int   ui_tween_busy(const ui_tween *tw);

/* a damped spring (the focus scale): x follows target; omega, zeta: ui_theme.h */
typedef struct {
	float x, v;
} ui_spring;
void  ui_spring_set(ui_spring *s, float x);
void  ui_spring_step(ui_spring *s, float target, float dt);
int   ui_spring_busy(const ui_spring *s, float target);

/* ==== colours ====================================================================================================== */
uint32_t ui_alpha(uint32_t c, float a);   /* the colour with its alpha times a */
uint32_t ui_mix(uint32_t a, uint32_t b, float t);   /* a -> b, every channel */
uint32_t ui_accent_at(float t);           /* the accent gradient teal (0) -> violet (1) */

/* ==== drawing (ui_gfx.c): canvas units, offset by ui_f.tx / ty ======================================================== */
int   ui_gfx_init(void);                  /* textures: icons, the UI's glyphs, the accent gradient; 0 on success */
void  ui_gfx_shutdown(void);
void  ui_gfx_frame(int64_t now);          /* the frame's time, the display */
void  ui_fill(float x, float y, float w, float h, float r, uint32_t c);
void  ui_fill_v(float x, float y, float w, float h, float r, uint32_t top, uint32_t bottom);
void  ui_soft(float x, float y, float w, float h, float r, float soft, uint32_t c);
void  ui_stroke(float x, float y, float w, float h, float r, float stroke, uint32_t c);
void  ui_circle(float cx, float cy, float r, float soft, uint32_t c);
void  ui_glow(float cx, float cy, uint32_t c);   /* the background's large soft glow (a texture: cheap to fill) */
void  ui_triangle(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t c);
/* the accent gradient left (teal) to right (violet) across a sharp rectangle; u0 .. u1 the part of the gradient */
void  ui_accent_h(float x, float y, float w, float h, float u0, float u1, float alpha);
/* a bar with round ends (h / 2) in the accent gradient from u0 (left) to u1 (right) */
void  ui_accent_pill(float x, float y, float w, float h, float u0, float u1, float alpha);
void  ui_video(float x, float y, float w, float h, const mp_video_planes *p);   /* a decoded picture into the rect */
/* an RGBA texture's part (u0, v0) - (u1, v1) (0 .. 1) into the rect, times tint (leaf 2.7: thumbnails, pictures) */
void  ui_image(const mp_tex *t, float x, float y, float w, float h, float u0, float v0, float u1, float v1, uint32_t tint);
void  ui_clip_push(float x, float y, float w, float h);
void  ui_clip_pop(void);
void  ui_alpha_push(float a);
void  ui_alpha_pop(void);

/* text: ty = UI_TY_*; baselines; returns the x after the text */
float ui_text_w(int ty, const char *s);
float ui_text_w_sized(int font, float size, float tracking, const char *s);
float ui_text(int ty, float x, float baseline, uint32_t c, const char *s);
float ui_text_sized(int font, float size, float tracking, float x, float baseline, uint32_t c, const char *s);
float ui_cap(int font, float size);       /* the height of the capitals */
/* one line whose capitals are centred on cy, cut with an ellipsis to maxw (maxw <= 0: no limit); align MP_ALIGN_* at x
   (left: x is the left edge, centre: the middle, right: the right edge); returns the width drawn */
float ui_text_mid(int ty, float x, float cy, float maxw, int align, uint32_t c, const char *s);
float ui_text_mid_sized(int font, float size, float tracking, float x, float cy, float maxw, int align, uint32_t c,
                        const char *s);
/* lines of at most maxw, broken at spaces (else anywhere), at most maxlines (the last cut with an ellipsis), baseline
   of the first at `baseline`, then every lh; draw 0: only counts. Returns the lines. */
int   ui_text_wrap(int ty, float x, float baseline, float maxw, float lh, int maxlines, uint32_t c, const char *s,
                   int draw);

/* the icon atlas (mp_assets.h, and mp_icons_more.h's ids up to MP_ICON_ALL_COUNT): the cell's top left and its size
   (the art fills units 2 - 22 of 24: an icon of 48 shows 40 units of art) */
void  ui_icon(int id, float x, float y, float size, uint32_t c);
void  ui_icon_mid(int id, float cx, float cy, float size, uint32_t c);   /* centred */

/* the UI's own SDF glyphs (made at the start): the pad's symbols, chevrons */
enum { UI_G_CROSS = 0, UI_G_CIRCLE, UI_G_TRIANGLE, UI_G_SQUARE, UI_G_CHEV_R, UI_G_CHEV_L, UI_G_CHEV_U, UI_G_CHEV_D,
       UI_G_COUNT };
void  ui_glyph(int g, float cx, float cy, float size, uint32_t c);

/* ==== widgets (ui_widgets.c) ======================================================================================= */
void  ui_background(int64_t now);         /* the gradient and the two drifting glows */
void  ui_surface(float x, float y, float w, float h, float r);   /* shadow, surface, inner line */
/* a card at focus f (0 .. 1, the spring's progress): its shadow, glow, accent ring and surface; the rectangle is the
   card as drawn (the caller scales it) */
void  ui_card(float x, float y, float w, float h, float f);
/* the focused list row's tint and accent bar, at alpha a */
void  ui_row_focus(float x, float y, float w, float h, float a);
/* a chip (badge text in a pill) with its left edge at x, centred on cy; returns its width */
float ui_chip(float x, float cy, const char *s, uint32_t fill, uint32_t c, int draw);
/* a switch: 72 x 40, its left edge at x, centred on cy; on 0 .. 1 (animated) */
void  ui_switch(float x, float cy, float on, float focus);
/* a slider: track w, value 0 .. 1 */
void  ui_slider(float x, float cy, float w, float value, float focus);
/* the spinner: an accent arc turning on a disc of colour `disc` (the arc's tail fades into it) */
void  ui_spinner(float cx, float cy, float r, uint32_t disc);
/* the pad's buttons as the hints draw them: MP_KEY_OK, MP_KEY_BACK, MP_KEY_OPTIONS, MP_KEY_EXTRA, MP_KEY_L1 ... */
float ui_pad_key(int key, float x, float cy, float size, uint32_t c, int draw);
/* hints at the bottom right: pairs of a key (MP_KEY_*, or UI_HINT_LR / UI_HINT_UD / UI_HINT_L1R1 / UI_HINT_DPAD: all
   four directions) and its label */
enum { UI_HINT_LR = 100, UI_HINT_UD, UI_HINT_L1R1, UI_HINT_DPAD };
typedef struct {
	int key;
	const char *label;
} ui_hint;
void  ui_hints(const ui_hint *h, int n, float right, float cy, float alpha);
/* a small chip (20-unit bold text in a 32-unit pill) for the gallery's tiles; returns its width */
float ui_chip_s(float x, float cy, const char *s, uint32_t fill, uint32_t c, int draw);
/* the "NEU" badge (accent pill), its left edge at x, centred on cy; returns its width */
float ui_badge_new(float x, float cy, float alpha);
/* the header: a title at the left (title type), the clock at the right */
void  ui_header(const char *title);
void  ui_clock(float right, float cy, int ty, uint32_t c);
/* 1 when cross confirms: the hints show the pad's symbols the way the console is set */
int   ui_enter_is_cross(void);

/* ==== strings and formats (ui_text.c) ============================================================================== */
enum { UI_LANG_DE = 0, UI_LANG_EN = 1, UI_LANG_COUNT };
enum {
	S_APP_NAME = 0, S_APP_FULL, S_VERSION_FMT, S_SETTINGS, S_SETTINGS_SUB, S_INFO, S_INFO_SUB, S_MEDIA,
	S_USB_FMT, S_HDD, S_FREE_FMT, S_FREE_OF_FMT, S_NO_VOLUME, S_NO_VOLUME_SUB, S_SIZE_UNKNOWN,
	S_OPEN, S_PLAY, S_BACK, S_QUIT, S_PAGE, S_SELECT, S_CHANGE, S_SCROLL, S_CARD, S_SEEK, S_STATS,
	S_FOLDER, S_ENTRIES_1, S_ENTRIES_FMT, S_FILE, S_VIDEO, S_SIZE, S_MODIFIED, S_DURATION, S_FORMAT,
	S_LOADING, S_EMPTY, S_EMPTY_SUB, S_NO_MEDIA, S_NO_MEDIA_SUB, S_NOT_PLAYABLE, S_NOT_MEDIA, S_CANNOT_READ,
	S_VOLUME_GONE, S_NO_SOUND_NOTE, S_PLAYS_WITHOUT_SOUND, S_NOT_PLAYABLE_SHORT, S_CONTENTS, S_EMPTY_SHORT, S_MORE_FMT,
	S_QUIT_SUB,
	S_QUIT_Q, S_YES, S_NO,
	S_END, S_PAUSED, S_BUFFERING, S_OPENING, S_SEEKING, S_ERROR_PLAY,
	S_ST_DECODER, S_ST_PICTURE, S_ST_DECODED, S_ST_DROPPED, S_ST_AV, S_ST_BUFFER, S_ST_SOUND, S_ST_NONE,
	S_SET_SOUNDS, S_SET_SOUNDS_D, S_SET_VOLUME, S_SET_VOLUME_D, S_SET_STATS, S_SET_STATS_D, S_SET_ALL,
	S_SET_ALL_D, S_SET_LANG, S_SET_LANG_D, S_ON, S_OFF, S_LANG_NAME,
	S_INFO_APP_D, S_INFO_DECODERS, S_INFO_FORMATS, S_INFO_FORMATS_D, S_INFO_CONTROLS, S_INFO_CREDITS,
	S_CTL_OK, S_CTL_BACK, S_CTL_OPTIONS, S_CTL_LR, S_CTL_L1R1, S_CTL_START, S_CTL_UD,
	S_CR_FONTS, S_CR_FONTS_D, S_CR_OPUS, S_CR_OPUS_D, S_CR_FAAD, S_CR_FAAD_D, S_CR_APP, S_CR_APP_D,
	S_CR_SINGLE, S_CR_SINGLE_D,
	/* V0.0.2: the gallery, the music player */
	S_GALLERY, S_GAL_VIDEOS, S_GAL_MUSIC, S_GAL_PICTURES, S_GAL_SCANNING, S_GAL_NO_NEW, S_GAL_NEW_FMT, S_NEW_BADGE,
	S_N_VIDEO_1, S_N_VIDEO_FMT, S_N_TRACK_1, S_N_TRACK_FMT, S_N_PICTURE_1, S_N_PICTURE_FMT,
	S_NEWS_VIDEO_1, S_NEWS_VIDEO_FMT, S_NEWS_TRACK_1, S_NEWS_TRACK_FMT, S_NEWS_PICTURE_1, S_NEWS_PICTURE_FMT, S_AND,
	S_FILES_1, S_FILES_FMT, S_EMPTY_VIDEOS, S_EMPTY_MUSIC, S_EMPTY_PICTURES, S_EMPTY_HINT_FMT, S_EMPTY_FOLDER_SUB,
	S_TABS, S_MORE_ITEMS_FMT, S_ALL_FMT,
	S_MUSIC, S_UP_NEXT, S_SHUFFLE, S_REPEAT, S_REPEAT_ONE, S_TRACK, S_OF_FMT, S_QUEUE_END, S_UNKNOWN_ARTIST, S_PAUSE,
	S_RESUME, S_NOW_PLAYING, S_STEREO, S_MONO, S_CTL_TRIANGLE_SQUARE,
	/* leaf 2.7: the picture viewer */
	S_VIEW, S_BROWSE, S_ZOOM, S_PAN, S_SLIDESHOW, S_SLIDESHOW_ON, S_SLIDESHOW_OFF, S_PIC_INFO, S_RESOLUTION,
	S_MEGAPIXELS_FMT, S_PIC_CANNOT,
	/* V0.0.2 (TEE, 3 Dec): a picture too large names the largest size allowed */
	S_PIC_MAX_FMT,
	S_COUNT
};
const char *ui_s(int id);
int   ui_lang(void);
void  ui_lang_set(int lang);
/* sizes (1024-based, one decimal below 100), times "1:58:03" / "4:07", dates, frame rates, "12 Einträge" */
void  ui_fmt_size(char *b, int n, int64_t bytes);
void  ui_fmt_time(char *b, int n, int64_t us);
void  ui_fmt_date(char *b, int n, int64_t unix_s);
void  ui_fmt_fps(char *b, int n, double fps);
void  ui_fmt_entries(char *b, int n, int count);
/* a reason of the demuxer or the player (German, e.g. "H.264 wird noch nicht unterstützt") in the UI's language,
   first letter capitalised */
void  ui_reason(char *b, int n, const char *de);
/* (V0.0.2) the picture module's "Bild zu groß (W x H; höchstens MW x MH)": the reason without its largest size into
   head (as ui_reason puts it: "Bild zu groß (W × H)") and that size into max ("MW × MH"); 1 when the reason names
   one, else 0 (head: the whole reason, max "") */
int   ui_reason_max(char *head, int hn, char *max, int mn, const char *de);
/* the label of a volume in the UI's language */
void  ui_volume_label(char *b, int n, const mp_volume *v);
/* "12 Videos" / "1 Titel" / "5 Bilder" (kind MP_LIB_*) */
void  ui_fmt_count(char *b, int n, int kind, int count);
/* "12 Videos · 48 Titel · 5 Bilder" */
void  ui_fmt_counts(char *b, int n, const int count[MP_LIB_KINDS]);
/* the note for new files: "2 neue Videos", "2 neue Videos und 1 neuer Titel", ...; 0 when nothing is new */
int   ui_fmt_news(char *b, int n, const int added[MP_LIB_KINDS]);
/* src into dst (n bytes), cut at a code point's start when it does not fit */
void  ui_copy(char *dst, int n, const char *src);
/* a file's name without its extension */
void  ui_strip_ext(char *dst, int n, const char *name);

/* ==== settings (ui_settings.c) ===================================================================================== */
typedef struct {
	int sounds;                           /* 0 / 1 */
	int sound_volume;                     /* 0 .. 100 (%) */
	int stats;                            /* the statistics overlay when playback starts */
	int all_files;                        /* the browser lists every file */
	int lang;                             /* UI_LANG_* */
	/* V0.0.2: the music player's modes, kept as the user left them */
	int shuffle;                          /* 0 / 1 */
	int repeat;                           /* UI_REPEAT_* */
} ui_settings;
enum { UI_REPEAT_OFF = 0, UI_REPEAT_ALL, UI_REPEAT_ONE };
extern ui_settings ui_set;
void  ui_settings_defaults(ui_settings *s);
int   ui_settings_load(void);             /* from mp_data_dir()/settings.cfg; 0 read, 1 absent (defaults), < 0 broken */
void  ui_settings_changed(void);          /* applies (volume, language) and has them saved by the worker */
int   ui_settings_format(const ui_settings *s, char *buf, int len);  /* the file's text; its length */
int   ui_settings_parse(ui_settings *s, const char *text, int len);  /* 0 when it was a settings file */
void  ui_sound(int id, const char *why);  /* plays a UI sound (when switched on) and logs it */

/* ==== input (ui_input.c) =========================================================================================== */
typedef struct {
	int key;                              /* MP_KEY_* */
	int repeat;                           /* 1: an auto-repeat of a held key */
} ui_key;
/* this frame's key presses from mp_input_poll's events and the stick (a direction when pushed past 0.6), with the
   auto-repeat of held direction keys and L1 / R1: the first after 400 ms, then every 80 ms, faster the longer it is
   held (40 ms after about 1.3 s); returns how many (<= max) */
int   mp_input_repeat(const mp_input_event *ev, int nev, float stick_x, float stick_y, int64_t now, ui_key *out,
                      int max);
void  mp_input_repeat_reset(void);        /* forgets held keys (a screen change that should not carry a repeat over) */

/* ==== the worker (ui_worker.c): folders, probes, the settings file ================================================ */
enum { UI_KIND_DIR = 0, UI_KIND_VIDEO, UI_KIND_AUDIO, UI_KIND_OTHER };
typedef struct {
	uint32_t name;                        /* offset into the listing's pool (UTF-8, NUL-terminated) */
	uint8_t kind;                         /* UI_KIND_* */
	uint8_t hidden;                       /* a system folder: shown with "all files" only */
	int64_t size, mtime;
} ui_entry;
#define UI_LIST_MAX  2048
#define UI_LIST_POOL (96 * 1024)
typedef struct {
	char path[UI_PATH];
	int status;                           /* 0: listed; < 0: the folder cannot be read */
	int n;                                /* entries: folders first, then files, each by name (natural order) */
	int truncated;                        /* the folder has more than UI_LIST_MAX entries */
	ui_entry e[UI_LIST_MAX];
	char pool[UI_LIST_POOL];
} ui_listing;
/* the natural order of names: numbers by value ("Folge 2" before "Folge 10"), case and accents folded */
int   ui_natural_cmp(const char *a, const char *b);
int   ui_worker_start(void);
void  ui_worker_stop(void);               /* finishes the job in hand and a pending settings save */
void  ui_worker_hold(int on);             /* 1: no probes (playback runs) */
/* asks for a folder's listing; returns a ticket > 0 */
int   ui_list_request(const char *path);
/* the listing of the ticket once done (the UI's until ui_list_release), NULL while it is being made */
ui_listing *ui_list_take(int ticket);
void  ui_list_release(ui_listing *l);
typedef struct {
	int done;                             /* 1: the result is there */
	int ok;                               /* mp_demux_probe returned 0 (files) / the folder was read */
	mp_probe_info info;
	int count;                            /* folders: the entries the browser shows without "all files" */
	int count_all;                        /* folders: every entry (> UI_LIST_MAX: more than that) */
	int nnames;                           /* folders: the first entries the browser shows (natural order) */
	char names[4][64];
	uint8_t name_kind[4];                 /* their UI_KIND_* */
	int ms;                               /* how long it took */
} ui_probe;
/* the cached result for a path (1, copied) or 0 (not yet: asked for when wanted) */
int   ui_probe_get(const char *path, ui_probe *out);
/* the probes wanted now, the most wanted first (the focused item, then its neighbours); replaces the last list */
void  ui_probe_want(const char *const *paths, const int *is_dir, int n);
void  ui_worker_save(const char *path, const char *text, int len);   /* writes the file in the worker */

/* ==== navigation, overlays, the frame (ui_nav.c) ================================================================== */
typedef struct ui_screen {
	const char *name;
	int opaque;                           /* 1: covers the whole canvas (no background behind it once it is in) */
	void (*enter)(int dir);               /* dir +1: deeper (pushed), -1: back (the one above was popped) */
	void (*leave)(int dir);               /* going away (its transition out starts) */
	void (*gone)(void);                   /* its transition out has finished */
	void (*key)(const ui_key *k);
	void (*update)(void);
	void (*draw)(void);
	void (*state)(char *buf, int len);    /* what it shows, one line for the log */
} ui_screen;
extern const ui_screen scr_start, scr_home, scr_browser, scr_player, scr_settings, scr_info, scr_gallery, scr_music,
                       scr_viewer;

void  ui_nav_push(const ui_screen *s, const char *why);
void  ui_nav_pop(const char *why);
void  ui_nav_replace(const ui_screen *s, const char *why);
const ui_screen *ui_nav_top(void);
int   ui_nav_busy(void);                  /* a transition runs */
int   ui_nav_has(const ui_screen *s);     /* 1: the screen is in the stack (on top or under another) */
float ui_nav_in(void);                    /* the top screen's arrival 0 .. 1 (1: in) */
enum { UI_TOAST_ERROR = 0, UI_TOAST_INFO, UI_TOAST_NEWS /* new files: the gallery's icon */ };
void  ui_toast(int kind, const char *text);
float ui_toast_alpha(void);               /* a toast's presence 0 .. 1 (the hints make way for it) */
/* a screen that goes ends its own toast: it fades out now if it is still the one up (another's stays) */
void  ui_toast_end(const char *text);
void  ui_dialog_quit(void);               /* "TEE Media Player beenden?" Ja / Nein */
void  ui_quit(const char *why);           /* ends the app after a short fade */

/* screens' entries */
void  scr_browser_volume(const mp_volume *v);       /* before pushing the browser: its volume */
void  scr_player_file(const char *path, const char *name, const ui_probe *probe);   /* before pushing the player */
void  scr_browser_played(const char *path, int failed);   /* the player reports back */
void  scr_player_shutdown(void);         /* closes a player still open (the app ends) */
/* for the test playlist's log: the open player's status and the pictures handed out since its open (1), or 0 while
   none is open or it is closing; *failure: why the file could not be played (kept until the next file), else NULL */
int   scr_player_peek(mp_player_status *s, int64_t *shown, const char **failure);

/* ==== the library's live view (ui_lib.c) ============================================================================= */
/* once a frame (ui_frame_update): the library's generation; when it changed, the counts and the newest files are read
   again (at most every UI_LIB_READ_US) and the news become the note "2 neue Videos" (not while a video plays) */
#define UI_LIB_READ_US 250000
void  ui_lib_update(void);
uint32_t ui_lib_seq(void);                /* changes whenever the library's content changed: the screens re-read */
const mp_lib_stats *ui_lib_stats(int kind);
int   ui_lib_ready(void);                 /* the first full look is done */
/* the newest new files over all kinds (newest first), for the home screen's gallery card; returns how many */
int   ui_lib_newest(const mp_lib_item **out, int max);
/* the colours of a file's calm tile: a pair of the palette chosen by the name, muted (gallery) or full (covers) */
void  ui_tint(const char *seed, int full, uint32_t *top, uint32_t *bottom);

/* ==== music (ui_music.c): the session that plays on behind every screen but the video player ======================== */
#define UI_QUEUE_MAX 1024
typedef struct {
	char path[512];
	char file[128];                       /* the file's name without its extension: the title when there is no tag */
	char title[96], artist[96], album[96];
	char codec[32];
	int64_t duration_us;                  /* 0 if unknown */
} ui_track;
/* the queue's own buffer (UI_QUEUE_MAX titles; NULL without memory): fill it and start with q NULL */
ui_track *ui_music_queue(void);
/* replaces the queue with q[0 .. n) (copied; NULL: ui_music_queue() was filled) and plays its title `first`; source
   names it ("Nachtfahrt") */
void  ui_music_start(const ui_track *q, int n, int first, const char *source);
/* a title of the library for the queue */
void  ui_track_of(ui_track *t, const mp_lib_item *it);
int   ui_music_active(void);              /* a title is loaded: playing, paused or opening (the mini bar shows) */
int   ui_music_paused(void);
void  ui_music_toggle(const char *why);   /* pause / resume; a stopped queue starts again where it stands */
void  ui_music_next(const char *why);     /* the next title of the play order (wraps) */
void  ui_music_prev(const char *why);     /* back to the title's start after 3 s, else the title before */
void  ui_music_seek(int64_t delta);       /* relative, presses add up (sent 450 ms after the last) */
void  ui_music_shuffle_toggle(void);
void  ui_music_repeat_cycle(void);        /* off -> all -> one -> off */
void  ui_music_stop(const char *why);     /* closes the player (a video starts, the app ends); the queue stays */
void  ui_music_update(void);              /* once a frame */
void  ui_music_shutdown(void);
int   ui_music_shuffle(void);
int   ui_music_repeat(void);
const ui_track *ui_music_current(void);   /* NULL without a queue */
const ui_track *ui_music_upcoming(int k); /* the k-th title after the current one in the play order, NULL past the end */
int   ui_music_index(int *count);         /* the current title's place in the play order (0 ..), the queue's size */
const char *ui_music_source(void);
const char *ui_music_title_of(const ui_track *t);   /* the tag's title, else the file's name */
/* the session's state: MP_PLAYER_* of the title (MP_PLAYER_ENDED when the queue stopped at its end), its position
   (the seek target while seeking), its duration, the status (sound track, tags) */
int   ui_music_state(void);
int64_t ui_music_position(void);
int64_t ui_music_duration(void);
int   ui_music_seeking(void);
const mp_player_status *ui_music_status(void);
/* the generated cover: a rounded square in the colours of the seed (the title) with the note icon */
void  ui_cover(float x, float y, float size, float radius, const char *seed, float alpha);
/* the mini bar on home and in the gallery (while music plays): w x UI_MINIBAR_H, focus 0 .. 1 (home's DOWN) */
#define UI_MINIBAR_H 72.0f
#define UI_MINIBAR_W 680.0f
#define UI_MINIBAR_CY 980.0f              /* its centre, and the hints' with it on those screens */
void  ui_minibar(float x, float y, float w, float focus, float alpha);

/* ==== pictures (ui_pics.c, leaf 2.7): the gallery's thumbnails and the viewer's pictures ========================== */
/* Two worker threads (MP_PRIO_LOW) decode with src/image (mp_image.h): one the gallery's thumbnails, one the viewer's
   pictures; the UI thread - the drawing thread - only asks, makes the textures (a few MB a frame at most: a large
   picture as bands of rows) and draws them. Never a decode or a file read on the UI thread (the module's guard counts
   any). While a video plays every decode stops at once and none starts (ui_pics_hold). */
#define UI_TILE_W   ((UI_SAFE_R - UI_SAFE_X - 4.0f * 24.0f) / 5.0f)   /* the gallery's cards: five a row (326.4) */
#define UI_TILE_H   184.0f
#define UI_TILE_R   20.0f
int   ui_pics_start(void);                /* 0 on success */
void  ui_pics_stop(void);                 /* waits for the workers, frees every texture */
void  ui_pics_update(void);               /* once a frame (ui_frame_update): textures, ageing, the workers' lists */
void  ui_pics_hold(int on, const char *why);   /* 1: a video plays - decodes stop at once, none starts */
int   ui_pics_idle(void);                 /* no decode running (the player opens once this is so) */
/* the thumbnail's size (mp_image_thumb) for a picture of w x h displayed: its card's cut needs no more than that */
int   ui_thumb_size(int w, int h);
enum { UI_PIC_NONE = 0, UI_PIC_LOADING, UI_PIC_READY, UI_PIC_FAILED };
typedef struct {
	const char *path;
	int64_t size, mtime;                  /* the file as the library lists it (a changed file is made again) */
	int w, h;                             /* the picture's size as displayed (the library's mp_image_info) */
} ui_thumb_ask;
typedef struct {
	int state;                            /* UI_PIC_* */
	const mp_tex *tex;                    /* READY: the card's picture - cut to the card's shape, corners rounded */
	float fade;                           /* 0 .. 1: since the texture came (the card fades it in) */
	char why[96];                         /* FAILED: the reason (German, as the module gives it) */
} ui_thumb_view;
/* the cards in view and next to it, the most wanted first (replaces the last list; the gallery once a frame) */
void  ui_thumbs_want(const ui_thumb_ask *a, int n);
void  ui_thumbs_release(void);            /* the gallery went away: every thumbnail and its texture goes */
int   ui_thumb_get(const char *path, int64_t size, int64_t mtime, ui_thumb_view *v);   /* the state */
enum { UI_VP_THUMB = 0, UI_VP_FIT, UI_VP_REGION };
typedef struct {
	int kind;                             /* UI_VP_* */
	const char *path;
	int64_t size, mtime;
	int w, h;                             /* THUMB: the picture's size (ui_thumb_size); FIT: the box it fits into */
	int sw, sh, x, y, rw, rh;             /* REGION: the window x, y, rw x rh of the picture scaled to sw x sh */
} ui_view_ask;
typedef struct {
	int state;                            /* UI_PIC_* */
	int w, h;                             /* the pixels decoded */
	int src_w, src_h;                     /* the picture's own size (displayed) */
	char format[8];
	float fade;                           /* 0 .. 1 since its textures came */
	char why[96];                         /* FAILED: the reason (German) */
} ui_view_pic;
/* the viewer's pictures, the most wanted first (replaces the last list; a running decode no longer wanted stops) */
void  ui_view_want(const ui_view_ask *a, int n);
int   ui_view_get(const ui_view_ask *a, ui_view_pic *v);
/* the whole decoded picture a (READY) into the rect - its textures' bands; the renderer clips */
void  ui_view_draw(const ui_view_ask *a, float x, float y, float w, float h, uint32_t tint);
typedef struct {
	int thumb_tex, thumb_tex_max;         /* the thumbnails' textures now, the most at once */
	int thumb_tex_cap;                    /* ... and their bound (TH_TEX) */
	int view_tex, view_tex_max;           /* the viewer's (bands) */
	int tex_max;                          /* both at once, the most */
	int thumbs_made, thumbs_cached, thumbs_failed, view_decodes;
	int64_t view_bytes_max;               /* the viewer's textures' bytes at once, the most */
	int upload_us_max;                    /* the longest frame's texture making (us) */
	/* since the last ui_pics_mark (the test playlist's VIEW entries): the most textures at once (all, the viewer's),
	   the viewer's bytes at once, the longest frame's texture making; the viewer's decodes - fitted, a zoom's window
	   (mp_image_load_region) - their count, time in all and longest */
	struct {
		int tex_max, view_tex_max, upload_us_max;
		int64_t view_bytes_max;
		int fit_n, fit_ms_max, region_n, region_ms_max;
		int64_t fit_ms_sum, region_ms_sum;
	} win;
} ui_pics_stats;
void  ui_pics_get_stats(ui_pics_stats *s);
void  ui_pics_mark(void);                 /* starts the figures' window (win) again */

/* screens' entries (V0.0.2) */
void  scr_gallery_tab(int kind);          /* before pushing the gallery: its tab (MP_LIB_*), -1: as it was */
/* leaf 2.7: the viewer ends on a picture - the gallery's focus goes to it (by name) */
void  scr_gallery_focus(const char *name);
/* before pushing the viewer: the folder's pictures (the library's items; copied - folders are left out) and the one
   to show */
void  scr_viewer_open(const mp_lib_item *items, int n, int first);
/* the test playlist's look at the viewer (ui_test.c: VIEW) */
typedef struct {
	int cur, n;                           /* the picture shown (0-based) of the list's n */
	char name[MP_NAME_MAX];
	int state;                            /* UI_PIC_READY: shown; UI_PIC_FAILED: refused (why); else loading */
	char why[96];
	int zoom_pct;                         /* 100: the picture's own pixels */
	int slideshow, info;
} ui_viewer_peek;
int   scr_viewer_peek(ui_viewer_peek *p); /* 0: the viewer has no picture */
int   scr_gallery_peek(int *kind, char *rel, int rlen, char *focus, int flen);   /* the test log */

/* the test playlist (ui_test.c; mp_test_playlist) */
void  ui_test_init(void);
void  ui_test_input(ui_key *keys, int *n, int max);   /* appends the entry's keys due this frame */
void  ui_test_update(void);               /* after the screens' update: opens the next entry, logs, ends the app */

/* the frame (mp_main, the tests) */
int   ui_init(void);                      /* 0 on success */
void  ui_frame_input(void);               /* mp_input_poll, the stick, the keys to the screens */
void  ui_frame_update(void);
uint32_t ui_frame_clear(void);            /* the colour mp_r_begin clears to */
void  ui_frame_draw(void);                /* between mp_r_begin and mp_r_end */
void  ui_frame_end(int64_t prev_flip_us); /* after mp_r_end: its return value (the player's pacing) */
int   ui_should_quit(void);
void  ui_shutdown(void);
const char *ui_screen_name(void);         /* the top screen's name (tests) */
int64_t ui_display_time(void);            /* when the frame being built goes on screen (the player's pictures) */

#endif
