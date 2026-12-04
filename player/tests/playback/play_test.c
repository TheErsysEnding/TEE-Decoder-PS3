/* play_test.c - leaf 1.6, gate G1 (V0.0.2: leaf 2.3's G1 too): one test medium through the playback engine
   (src/playback/player.c with its decoders: tee_hevc on its Mac platform, the VP9 stand-in) in the Mac simulator,
   frame by frame as the UI drives it.

     play_test MEDIUM REFS OUT MODE [--negative]
       MODE full      from the start to the end with a pause in the middle
            seeks     20 seeks forward and back: absolute, relative, a second seek before the first landed, one while
                      paused - each followed by a stretch of playing
            realtime  4 s on the real clock (MP_SIM_REALTIME), a pause, a seek, 2 s more
            lag       from the start to the end, the frames waiting for the sound only: a decoder below real time lets
                      the pictures fall behind (no clock check, the sound heard against its clock only)
            late      (a medium whose sound starts at 2 s or later) the sound held back from the open
                      (mp_player_test_hold); at 2.5 s the pictures held back too until the system clock stands for
                      the late picture; then the sound let out - the gate opens with the system clock standing and the
                      sound leads (the review's finding 2); then the pictures again, on to the end (no clock check:
                      the sound starts behind the picture on screen)
            refuse    the medium is not playable: mp_player_open must say why (the probe's reason) - with the sound
                      device open (V0.0.2: a refusal must not come from a missing device)
            (V0.0.2, a medium the player plays as sound only - refs.sh's <name>.sound: no picture it decodes, a sound
            it decodes; the checks "sound only" below)
            sound     from the start to the end with a pause in the middle
            sndseeks  10 seeks: absolute (the middle, the start, just before the end, past the end), relative, a
                      second one before the first landed, one while paused - each followed by a stretch of playing
            sndreal   the real clock: 4 s, a pause, a seek, 2 s more (or to the end)
            queue     (play_test A REFS OUT queue B: two sound-only media) the UI's music queue: A from the start to
                      its end, closed, then B opened and played to its end - the checks "queue" below
       --negative     after the checks pass: every checker run again on planted faults, each must fail (sound only:
                      the sound 6.5 ms late, 50 ms of it missing, its channels swapped for 50 ms where ffmpeg's
                      differ, the clock jumping 30 ms, a picture handed out, sound_only 0, the first sound 21 ms
                      late, ENDED 6 frames early, a wrong title; where the length is checked: a frame more, a frame
                      less written, a frame fewer handed to the device, the clock at the end a sample later; queue:
                      a frame more written for A, a frame fewer handed to the device for B, a sample more heard after
                      B's last, A's clock at the end a sample later)

   The clock: the simulator's virtual clock (plat_mac.h), advanced one refresh period (1001 / 60 ms) a frame; before
   each frame the test waits (real time) until the engine can decide that frame without waiting for a decoder
   (mp_player_test_ready) - so the Mac's speed does not decide what is shown; "realtime" drives the real clock.
   The sound goes to the simulated 48 kHz device and from there into a WAV file (MP_SIM_WAV): what the console would
   have played, sample n at the device's time t0 + n / 48 kHz.

   What is checked (the references: refs.sh - ffmpeg / ffprobe):
     order     the pictures that come out are in presentation order (pts rising) between seeks;
     pictures  every picture is one of the reference's (pts), the MD5 of the first picture, of the first after every
               seek and pause, of the last and of every 15th equals ffmpeg's;
     counted   from a stretch's first picture to its last, every reference picture was shown or counted as dropped
               (mp_player_status.dropped): shown + dropped == reference pictures;
     stable    a picture handed out keeps its content while it is the one to draw and one frame after (a sparse hash of
               its planes, checked every frame) - none is given back to the decoder while on screen;
     clock     while the sound leads, the picture on screen is within one frame of the sound's clock
               (mp_astream_clock_us at the display time); without sound the same against the system clock; and the
               sound leads whenever it plays (let out, sound queued): the system clock not for more than 12 frames
               (on the real clock up to 1 % of the frames, none two frames off: the Mac's own scheduling);
     heard     the sound really played (the WAV) around a frame's display time, cross-correlated with ffmpeg's decode
               around the time of the picture on screen: the sound heard is within one frame of the picture and
               within 2 ms of what the sound's clock said (this checks the time stamps of the PCM: Opus pre-skip and
               its 80 ms run-in after a seek, AAC's first frame, the priming dropped; where the correlation at the
               clock's place lies within 0.02 of the best, the sound counts as heard there - a periodic sound fading
               out peaks a period apart about as well, see lag_near);
     state     never "the system clock stands for a late picture" while the sound leads, never BUFFERING while the
               sound's clock goes on; on the virtual clock (full, seeks) no BUFFERING and no picture standing (one
               the reference shows for less than a second) for 1.5 s: a sound that stops for good hands the clock to
               the system within about a second (the review's finding 1); "dropped" never goes down;
     pause     no new picture while paused, the sound's clock stands (at most one block and the latency later -
               25 ms; on the real clock also as late as the pause was asked after its frame's display time);
     seek      the first picture after a seek is the reference's first at or after the target (within one frame
               after it), its MD5 ffmpeg's; a target after the last picture ends the file;
     end       ENDED after the last picture of the reference; nothing held after close (the vdec log), the picture
               memory registered with the renderer from the UI thread and unregistered at close;
     threads   no stall: every frame decided within 120 s of real time;
     tags      (V0.0.2, every mode) the status's title / artist / album are ffmpeg's (refs.sh's <name>.tags: the
               format's tags, Ogg's comments; the player's title falls back to the container's, which ffmpeg also
               calls "title"), after the player's own rules: control characters as spaces, the spaces at both ends
               off, at most 127 bytes cut at a character's start; sound_only 0 with a picture.
   Sound only (V0.0.2; the virtual clock, unless sndreal):
     status    every frame: sound_only 1, video NULL, size 0, mp_player_frame NULL, no video decoder (the test view),
               no picture held; no renderer registration at all;
     states    OPENING, then PLAYING; PAUSED only while paused; SEEKING only from a seek to its landing; ENDED at the
               end; never FAILED; never BUFFERING while the sound's clock goes on, nor for 1.5 s;
     clock     in every stretch of playing the sound's clock goes on with the display time (each frame within 1 ms
               of a refresh period; the real clock: 3 ms) and the status's position is the clock now (1 ms);
     landing   the start and every seek: the first sound heard is the target's (the file's start: its time 0) - the
               clock when the sound is first heard, against the moment the stream's first sample came out of the
               device (the first sample of the WAV after the silence before it), within 2 ms (a container's rounding
               of the time stamps: WebM's whole milliseconds; and the resampler's delay for a rate other than
               48 kHz) - Opus's 80 ms run-in or AAC's first frame lost show; one exception: AAC whose first packet
               lies at the start (ADTS - no container states the encoder's delay, so ffmpeg plays the first frame
               and faad2 gives none for it) lands at the second frame's start when the target lies in the first;
               a seek into the sound's last 50 ms or past its end: ENDED within a few frames;
     pause     the clock stands while paused (25 ms: a block's fade and the latency; "sndreal" also as late as the
               pause was asked after its frame's display time), and goes on from there;
     heard     every 200 ms of playing, the sound heard around the display time (the WAV, 100 ms within the
               stretch: not its first frame, not past its last) cross-correlated with ffmpeg's decode around the time
               the clock says: within 2 ms (correlation 0.8 and more; at least half of the windows conclusive; the
               clock's place as good as the best within 0.02 counts, as above);
     equal     every stretch of playing whole: the WAV against ffmpeg's decode, aligned once by the clock (not at
               the stretch's first frame; a resampled sound to 1/8 frame, each window then within +-1/2 frame of
               that), window by window (10 ms, both channels): correlation 0.9 and more
               wherever ffmpeg's sound is not silent (the stretch's first and last 20 ms - a fade - left out) - a
               gap, a glitch, a wrong channel or rate shows (HE-AAC v2: 100 ms windows 0.6 and the 10 ms levels
               within 4 dB, after a seek gaps only - see eq_min; HE-AAC after a seek: the band below 2.4 kHz, under
               SBR's crossover - see eq_low);
     end       ENDED once the last sample is heard: nothing queued then, nothing heard after it, the last sound heard
               at most 3 frames before, and the clock at the end of ffmpeg's decode (60 ms: a last packet ffmpeg plays
               whole where the player trims it to the container's shorter duration - Matroska's AAC - and a duration
               the container rounds - WebM's whole milliseconds; to the sample where the container states it exactly:
               "length");
     length    (the end trim, RFC 7845 4.4: a container that states the sound's end to the sample - Ogg, its last
               granule -, in a "sound" run: from the start to the end, no seek) the frames the player wrote into its
               stream, the frames the stream took (no silence put in, none dropped) and handed to the device, and the
               clock at the end are ffmpeg's decode - which trims the end as the container says - to the sample
               (refs.sh's .alen: its frames at the sound's own rate): no encoder padding played after the last sample.
               Not where ffmpeg's time line has a gap - its decode with the time stamps honoured (.aref) is not its
               plain decode (.alen) at 48 kHz: a page lost, whose gap the stream fills by its own rules (astream.c) -
               "its length not checked" then.
   Queue (two sound-only titles one after the other, as the UI's music player plays an album: the player of A closed
   once A ended, then B's opened; every frame sound only):
     length    each title as "length" above: written, taken, handed to the device, the clock at its end - ffmpeg's
               decode of each to the sample;
     heard     in the WAV, each title's sound from its first sample heard to its last (A's: before B's open; B's:
               after it) as long as ffmpeg's decode from its first sample that is not silent to its last, to the sample,
               its first and last 20 ms equal to ffmpeg's there (correlation 0.9) - nothing of A heard after its last
               sample (no encoder padding) until B's first. */
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "audio_int.h"                    /* (mp_audio_device_stats: the simulated device's blocks - read only) */
#include "md5.h"
#include "mp_audio.h"
#include "mp_demux.h"
#include "mp_plat.h"
#include "mp_player.h"
#include "mp_render.h"
#include "playback_int.h"
#include "plat_mac.h"

#define PERIOD_US       16683
#define READY_LIMIT_US  120000000LL
#define HEARD_N         4800              /* samples a correlation window (100 ms) */
#define HEARD_L         1920              /* the lags searched: +-40 ms */
#define HEARD_MIN_CORR  0.80
#define HEARD_TIE       0.02              /* the clock's place within this of the best correlation: heard there */
#define MAXREC          400000

/* ---- the renderer's part the engine uses (from the UI thread only) ------------------------------------------------- */
static pthread_t ui_thread;
static int reg_calls, unreg_calls, reg_wrong_thread, reg_live;

int mp_r_register_memory(void *base, uint32_t size)
{
	(void)base;
	(void)size;
	if (!pthread_equal(pthread_self(), ui_thread))
		reg_wrong_thread++;
	reg_calls++;
	reg_live++;
	return reg_calls;
}

void mp_r_unregister_memory(int id)
{
	(void)id;
	if (!pthread_equal(pthread_self(), ui_thread))
		reg_wrong_thread++;
	unreg_calls++;
	reg_live--;
}

/* ---- references ------------------------------------------------------------------------------------------------ */
typedef struct {
	int64_t pts;
	char md5[33];
} vref;

static vref *refs;
static int nrefs, annexb, partial;
static float *aref;                       /* 48 kHz stereo, sample 0 = the file's time aref_start_us */
static int64_t naref, aref_start_us;
static int fps_num, fps_den;
static int sndmode;                       /* (V0.0.2) the medium plays as sound only: no picture references */
static char exp_tag[3][256];              /* title, artist, album as ffmpeg reads them (refs.sh's .tags) */
static int have_tags;
static int snd_rate;                      /* (sound only) the sound's rate (refs.sh's .sound) */
static char snd_codec[16], snd_profile[16];   /* (sound only) "opus", "aac", "pcm_..."; AAC's "LC", "HE-AAC", ... */
static int64_t snd_first_us = INT64_MIN;  /* (sound only) its first packet's time after the start (INT64_MIN: none) */
static int64_t alen = -1;                 /* (sound only) ffmpeg's decode: its frames at the sound's own rate (refs.sh's
                                             .alen), -1 if none */
static int exact_end;                     /* (sound only) the container states the sound's end to the sample (Ogg: its
                                             last granule): "length" applies */
static int len_run;                       /* a run from the start to the end without a seek ("sound") */
static const char *const tag_names[3] = { "title", "artist", "album" };

/* ffmpeg's decoded frames of a medium (refs.sh's <name>.alen), -1 if none */
static int64_t read_alen(const char *dir, const char *name)
{
	char path[2048];
	long long n = -1;
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s.alen", dir, name);
	if (!(f = fopen(path, "r")))
		return -1;
	if (fscanf(f, "%lld", &n) != 1)
		n = -1;
	fclose(f);
	return n;
}

/* a reference sound (refs.sh's <name>.aref: 48 kHz stereo float), malloc'd; *n its frames (0: none) */
static float *read_aref(const char *dir, const char *name, int64_t *n)
{
	char path[2048];
	float *a = NULL;
	long sz;
	FILE *f;

	*n = 0;
	snprintf(path, sizeof(path), "%s/%s.aref", dir, name);
	if (!(f = fopen(path, "rb")))
		return NULL;
	fseek(f, 0, SEEK_END);
	sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (sz >= 8 && (a = malloc((size_t)sz)) && fread(a, 8, (size_t)(sz / 8), f) == (size_t)(sz / 8))
		*n = sz / 8;
	fclose(f);
	return a;
}

static void load_tags(const char *dir, const char *name)
{
	char path[2048], line[1024];
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s.tags", dir, name);
	if (!(f = fopen(path, "r")))
		return;
	while (fgets(line, sizeof(line), f)) {
		int k;

		line[strcspn(line, "\n")] = 0;
		for (k = 0; k < 3; k++) {
			const size_t n = strlen(tag_names[k]);

			if (!strncmp(line, tag_names[k], n) && line[n] == '=')
				snprintf(exp_tag[k], sizeof(exp_tag[k]), "%s", line + n + 1);
		}
	}
	fclose(f);
	have_tags = 1;
}

static int load_refs(const char *dir, const char *name)
{
	char path[2048], line[256];
	FILE *f;
	int cap = 0;

	load_tags(dir, name);
	snprintf(path, sizeof(path), "%s/%s.sound", dir, name);
	if (sndmode) {                        /* "<codec> <rate> <channels> <duration_us> <profile> <first_us>" */
		char codec[64], prof[64] = "-", first[64] = "-";
		int ch = 0;
		long long dur = 0;

		if (!(f = fopen(path, "r")))
			return -1;
		if (fscanf(f, "%63s %d %d %lld %63s %63s", codec, &snd_rate, &ch, &dur, prof, first) < 2)
			snd_rate = 0;
		fclose(f);
		snprintf(snd_codec, sizeof(snd_codec), "%s", codec);
		snprintf(snd_profile, sizeof(snd_profile), "%s", prof);
		if (strcmp(first, "-"))
			snd_first_us = atoll(first);
		alen = read_alen(dir, name);
		goto sound;
	}
	snprintf(path, sizeof(path), "%s/%s.vref", dir, name);
	if (!(f = fopen(path, "r")))
		return -1;
	while (fgets(line, sizeof(line), f)) {
		long long a;
		char m[64];

		if (!strncmp(line, "#annexb", 7)) {
			annexb = 1;
			continue;
		}
		if (!strncmp(line, "#partial", 8)) {
			partial = 1;
			continue;
		}
		if (sscanf(line, "%lld %63s", &a, m) != 2 || strlen(m) != 32)
			continue;
		if (nrefs == cap) {
			cap = cap ? cap * 2 : 1024;
			refs = realloc(refs, sizeof(*refs) * (size_t)cap);
		}
		refs[nrefs].pts = a;
		memcpy(refs[nrefs].md5, m, 33);
		nrefs++;
	}
	fclose(f);
sound:
	snprintf(path, sizeof(path), "%s/%s.ainfo", dir, name);
	if ((f = fopen(path, "r"))) {
		long long st = 0, idx = 0;

		if (fscanf(f, "%lld %lld", &idx, &st) == 2)
			aref_start_us = st;
		fclose(f);
	}
	snprintf(path, sizeof(path), "%s/%s.aref", dir, name);
	if ((f = fopen(path, "rb"))) {
		long sz;

		fseek(f, 0, SEEK_END);
		sz = ftell(f);
		fseek(f, 0, SEEK_SET);
		naref = sz / 8;
		aref = malloc((size_t)sz);
		if (!aref || fread(aref, 8, (size_t)naref, f) != (size_t)naref)
			naref = 0;
		fclose(f);
	}
	if (sndmode)
		return naref > 0 ? 0 : -1;
	return nrefs > 0 ? 0 : -1;
}

/* the reference picture of a pts (Annex B: of a place), -1 if none */
static int ref_of(int64_t pts)
{
	int lo = 0, hi = nrefs - 1;

	if (annexb) {
		const int64_t i = fps_num > 0 ? (int64_t)llround((double)pts * fps_num / (1e6 * fps_den)) : -1;

		return i >= 0 && i < nrefs ? (int)i : -1;
	}
	while (lo < hi) {
		const int mid = (lo + hi) / 2;

		if (refs[mid].pts < pts)
			lo = mid + 1;
		else
			hi = mid;
	}
	if (lo > 0 && llabs(refs[lo - 1].pts - pts) < llabs(refs[lo].pts - pts))
		lo--;
	return nrefs && llabs(refs[lo].pts - pts) <= 500 ? lo : -1;
}

static int64_t ref_pts(int i)
{
	return annexb ? (int64_t)llround(i * 1e6 * fps_den / fps_num) : refs[i].pts;
}

/* the first reference picture at or after t, nrefs if none */
static int ref_at_or_after(int64_t t)
{
	int i;

	for (i = 0; i < nrefs; i++)
		if (ref_pts(i) >= t - (annexb ? 1 : 0))
			return i;
	return nrefs;
}

static int64_t ref_dur(int i)
{
	if (i + 1 < nrefs)
		return ref_pts(i + 1) - ref_pts(i);
	if (i > 0)
		return ref_pts(i) - ref_pts(i - 1);
	return 33367;
}

/* ---- the record of a run -------------------------------------------------------------------------------------------- */
typedef struct {
	int64_t t;                            /* the display time */
	int64_t pts;                          /* the picture to draw (INT64_MIN: none) */
	int newpic, still, state, clock, seg, first_of_seg;
	int64_t clock_us, aclock_us, sel_us, queued_us;
	int gate, sys_stand;
	int dropped;
	int checkpoint;                       /* a "heard" check here */
	int md5_ok;                           /* -1 not checked, 0 bad, 1 good */
	/* V0.0.2 */
	int64_t now;                          /* mp_time_us at the status */
	int64_t pos_us;                       /* the status's position */
	int picture;                          /* (sound only) mp_player_frame returned a picture */
	int status_bad;                       /* the status / test view not as the mode wants: SB_* bits */
} frec;
enum { SB_SOUND_ONLY = 1, SB_VIDEO = 2, SB_SIZE = 4, SB_DECODER = 8, SB_HELD = 16, SB_VIEW = 32 };

typedef struct {
	int64_t target;                       /* INT64_MIN: the open */
	int rec0;                             /* its first record */
	int paused;                           /* asked while paused */
	int expect_end;                       /* no reference picture at or after the target */
} segm;

static frec *rec;
static int nrec;
static segm segs[64];
static int nsegs;
static char failmsg[1024];
static int failures;
static int64_t pauses_checked, pause_clock_max;

static void failf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void failf(const char *fmt, ...)
{
	va_list ap;
	char b[512];

	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	if (!failures)
		snprintf(failmsg, sizeof(failmsg), "%s", b);
	failures++;
	printf("  FAIL %s\n", b);
}

/* ---- pictures on screen: their content must stay ------------------------------------------------------------------- */
typedef struct {
	mp_video_planes pl;
	int64_t pts;
	uint32_t hash;
	int age;                              /* frames since it stopped being the one to draw (-1: it is) */
	int valid;
} onscreen;

static onscreen cur, old;

static uint32_t sparse_hash(const mp_video_planes *pl)
{
	uint32_t h = 2166136261u;
	int i;

	for (i = 0; i < 97; i++) {
		const int x = (int)((uint32_t)i * 2654435761u % (uint32_t)pl->width);
		const int y = (int)((uint32_t)i * 40503u % (uint32_t)pl->height);
		const int cx = x / 2, cy = y / 2;

		h = (h ^ pl->y[(size_t)y * (size_t)pl->stride_y + (size_t)x]) * 16777619u;
		h = (h ^ pl->u[(size_t)cy * (size_t)pl->stride_c + (size_t)cx]) * 16777619u;
		h = (h ^ pl->v[(size_t)cy * (size_t)pl->stride_c + (size_t)cx]) * 16777619u;
	}
	return h;
}

static int stable_failures;

/* before a call: the picture returned last (the UI draws it until the next one comes - mp_player.h) and the one
   before it (drawn by the frame before the last, which may still be on its way to the screen until this call -
   mp_render.h) must be as they were handed out */
static void stable_before(void)
{
	if (cur.valid && sparse_hash(&cur.pl) != cur.hash && stable_failures++ < 5)
		failf("stable: the picture %.3f s changed while it is the one to draw", (double)cur.pts / 1e6);
	if (old.valid && sparse_hash(&old.pl) != old.hash && stable_failures++ < 5)
		failf("stable: the picture %.3f s changed before the frame that drew it last was on screen",
		      (double)old.pts / 1e6);
	old.valid = 0;                        /* (from this call on it may go back to the decoder) */
}

/* after a call: a new picture becomes the one to draw, the one before it the old one */
static void stable_after(const mp_vframe *f)
{
	if (f && (!cur.valid || f->planes.y != cur.pl.y || f->pts_us != cur.pts)) {
		old = cur;
		cur.valid = 1;
		cur.pl = f->planes;
		cur.pts = f->pts_us;
		cur.hash = sparse_hash(&f->planes);
	}
}

static int md5_of(const mp_video_planes *pl, char hex[33])
{
	hevc_md5 m;
	uint8_t d[16];
	int y, k;
	const int cw = (pl->width + 1) / 2, ch = (pl->height + 1) / 2;

	hevc_md5_init(&m);
	for (y = 0; y < pl->height; y++)
		hevc_md5_update(&m, pl->y + (size_t)y * (size_t)pl->stride_y, (size_t)pl->width);
	for (y = 0; y < ch; y++)
		hevc_md5_update(&m, pl->u + (size_t)y * (size_t)pl->stride_c, (size_t)cw);
	for (y = 0; y < ch; y++)
		hevc_md5_update(&m, pl->v + (size_t)y * (size_t)pl->stride_c, (size_t)cw);
	hevc_md5_final(&m, d);
	for (k = 0; k < 16; k++)
		snprintf(hex + 2 * k, 3, "%02x", d[k]);
	return 0;
}

/* ---- driving the engine ------------------------------------------------------------------------------------------ */
static mp_player *P;
static int realtime, md5_every = 15;
static int lagmode;                       /* "lag": the pictures fall behind on purpose (only the sound is waited for) */
static int latemode;                      /* "late": the scripted late sound (mp_player_test_hold) */
static int sound_only;                    /* the frames wait for the sound only (lag; the late scenario's holds) */
static int64_t last_due, t_dev0;
static int newpics_in_seg;

static int64_t display_time(void)
{
	if (!realtime)
		return mp_time_us() + PERIOD_US;
	return last_due ? last_due + PERIOD_US : mp_time_us() + PERIOD_US;
}

static void real_sleep_us(long us)
{
	struct timespec ts = { 0, us * 1000 };

	nanosleep(&ts, NULL);
}

static int want_md5;
static char got_tag[3][128];              /* (V0.0.2) the status's tags (the first frame's) */
static int got_tags, tags_changed;

/* one display frame; returns the state after it, -1 on a stall */
static int frame(int checkpoint)
{
	const int64_t t = display_time();
	const mp_vframe *f;
	mp_player_status st;
	mp_player_test_view v;
	frec *r;

	if (!realtime) {
		const int64_t w0 = mp_time_us(), r0 = (int64_t)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000;

		(void)w0;
		if (lagmode)
			real_sleep_us(1000);          /* (a little time for the decoder - far less than a frame's) */
		while (sound_only ? !mp_player_test_sound_ready(P) : !mp_player_test_ready(P, t)) {
			if ((int64_t)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000 - r0 > READY_LIMIT_US) {
				failf("threads: the frame at %.3f s was not decidable within %lld s", (double)t / 1e6,
				      READY_LIMIT_US / 1000000);
				return -1;
			}
			real_sleep_us(300);
		}
	}
	stable_before();
	f = mp_player_frame(P, t);
	mp_player_test_view_get(P, t, &v);
	mp_player_status_get(P, &st);
	stable_after(f);
	if (nrec == MAXREC)
		return -1;
	r = &rec[nrec++];
	memset(r, 0, sizeof(*r));
	r->t = t;
	r->pts = f ? f->pts_us : INT64_MIN;
	r->still = v.still;
	r->state = st.state;
	r->clock = v.clock;
	r->clock_us = v.clock_us;
	r->aclock_us = v.audio_clock_us;
	r->sel_us = v.select_clock_us;
	r->queued_us = v.audio_queued_us;
	r->gate = v.gate_open;
	r->sys_stand = v.sys_stand;
	r->dropped = st.dropped;
	r->seg = nsegs - 1;
	r->checkpoint = checkpoint;
	r->md5_ok = -1;
	r->now = mp_time_us();
	r->pos_us = st.position_us;
	if (sndmode) {                        /* sound only: no picture, no video, no size, no decoder, nothing held */
		r->picture = f != NULL;
		r->status_bad = (st.sound_only != 1 ? SB_SOUND_ONLY : 0) | (st.video ? SB_VIDEO : 0) |
		                (st.width || st.height ? SB_SIZE : 0) | (v.has_decoder ? SB_DECODER : 0) |
		                (v.held ? SB_HELD : 0) | (!v.sound_only ? SB_VIEW : 0);
	} else
		r->status_bad = st.sound_only || v.sound_only ? SB_SOUND_ONLY : 0;
	{                                     /* the tags: the same in every frame */
		const char *const t3[3] = { st.title, st.artist, st.album };
		int k;

		for (k = 0; k < 3; k++) {
			if (!got_tags)
				snprintf(got_tag[k], sizeof(got_tag[k]), "%s", t3[k]);
			else if (strcmp(got_tag[k], t3[k]))
				tags_changed++;
		}
		got_tags = 1;
	}
	if (f && !v.still && (nrec == 1 || rec[nrec - 2].pts != r->pts || rec[nrec - 2].still)) {
		r->newpic = 1;
		r->first_of_seg = newpics_in_seg++ == 0;
		if (r->first_of_seg || want_md5 || newpics_in_seg % md5_every == 0) {
			char hex[33];
			const int i = ref_of(r->pts);

			md5_of(&f->planes, hex);
			r->md5_ok = i >= 0 && !strcmp(hex, refs[i].md5);
			want_md5 = 0;
		}
	}
	if (v.held > 3)
		failf("held: the player holds %d decoder pictures", v.held);
	if (realtime)
		last_due = mp_sim_frame_done();
	else {
		/* the virtual clock one period on; then the simulated device must have filled every block due by then
		   (audio_out.c: block n plays at t0 + n x 256 / 48 kHz and is filled once the clock + its lead reaches
		   that) - it polls the clock every millisecond of real time and would lag a fast test */
		const int64_t now = mp_sim_frame_done(), lead = mp_audio_device_latency_us();
		int64_t due = 0;
		const int64_t r0 = (int64_t)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000;
		mp_audio_dev_stats ds;

		while (t_dev0 + due * 256 * 1000000 / MP_AUDIO_RATE <= now + lead)
			due++;
		for (;;) {
			mp_audio_device_stats(&ds);
			if (ds.blocks >= due)
				break;
			if ((int64_t)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000 - r0 > 2000000) {
				failf("threads: the simulated sound device did not fill block %lld within 2 s", (long long)due);
				break;
			}
			real_sleep_us(100);
		}
	}
	return st.state;
}

/* (the real clock) how late a pause was asked - its call returned - after the display time of the frame before it
   (that frame's record: the clock c0 the pause checks start from); the sound played on meanwhile, so the clock stands
   that much later. 0 on the virtual clock: it stands between frames (3 Dec 2026: pbsnd_opus_st.webm "sndreal" while
   other work loaded the Mac - the pause 6.5 ms late, the clock then 20 ms on as the device played out its blocks) */
static int64_t pause_late_us(const frec *l)
{
	const int64_t d = realtime ? mp_time_us() - l->t : 0;

	return d > 0 ? d : 0;
}

static void new_segment(int64_t target, int paused)
{
	segm *s = &segs[nsegs < 63 ? nsegs++ : 63];
	const int i = target == INT64_MIN ? 0 : ref_at_or_after(target);

	s->target = target;
	s->rec0 = nrec;
	s->paused = paused;
	s->expect_end = target != INT64_MIN && i >= nrefs;
	if (sndmode)                          /* (sound only: within the last 50 ms of ffmpeg's decode - a few frames at most) */
		s->expect_end = target != INT64_MIN && target >= aref_start_us + naref * 1000000 / 48000 - 50000;
	newpics_in_seg = 0;
}

/* frames until the state leaves OPENING / SEEKING (and a picture is there) - given up after `max` frames and 120 s of
   real time both: frames that need no decoded picture (paused, a seek's still) go on without waiting for the decoder,
   so `max` alone is a few seconds of real time, too short for the Mac's HEVC model decoding 4K from a key frame up to
   the target on a busy Mac (2 Dec 2026: a paused seek in fmp4_hevc4k_aac.mp4, 207 pictures to the target) */
static int run_until_landed(int max)
{
	const int64_t r0 = (int64_t)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000;
	int k, s = 0;

	for (k = 0;; k++) {
		if (k >= max) {
			if ((int64_t)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000 - r0 > 120000000)
				break;
			real_sleep_us(1000);          /* (beyond max: a frame a millisecond - the records stay few) */
		}
		s = frame(0);
		if (s < 0)
			return -1;
		if (s == MP_PLAYER_FAILED || s == MP_PLAYER_ENDED)
			return s;
		if (s != MP_PLAYER_OPENING && s != MP_PLAYER_SEEKING && newpics_in_seg > 0)
			return s;
	}
	failf("seek: no picture after %d frames and 120 s", k);
	return -1;
}

static int run_frames(int n, int checkpoint_at)
{
	int k, s = 0;

	for (k = 0; k < n; k++) {
		s = frame(k == checkpoint_at);
		if (s < 0 || s == MP_PLAYER_FAILED || s == MP_PLAYER_ENDED)
			return s;
	}
	return s;
}

/* ---- the checks over the record ------------------------------------------------------------------------------------ */
typedef struct {
	int order, counted, pictures, md5, clock, landing;
	int64_t clock_max;
	int md5_checked;
	int clock_over1, clock_frames;        /* frames a frame or more off the clock / frames looked at */
	int lead;                             /* stretches where the sound played and did not lead */
	int stand;                            /* frames where the system clock stood while the sound led */
	int buf_playing;                      /* frames BUFFERING while the sound's clock went on */
	int buf_long;                         /* stretches BUFFERING longer than 1.5 s (virtual clock) */
	int standstill;                       /* stretches of 1.5 s with the picture standing, playing (virtual clock) */
	int dropped_back;                     /* frames where "dropped" went down */
} verdict;

/* on the real clock the Mac's own scheduling may delay the simulated sound device a moment (then the sound's clock
   read for the coming display time is a little optimistic): there a few frames, at most 1 %, may be a frame off -
   none two frames off. The virtual clock allows none. */
static int clock_slack(int frames);

static void check_record(verdict *vd, int quiet)
{
	int s;

	memset(vd, 0, sizeof(*vd));
	for (s = 0; s < nsegs; s++) {
		const int r0 = segs[s].rec0, r1 = s + 1 < nsegs ? segs[s + 1].rec0 : nrec;
		int64_t last = INT64_MIN, first = INT64_MIN;
		int n = 0, d0 = -1, d1 = 0, i, landed = 0;

		for (i = r0; i < r1; i++) {
			const frec *r = &rec[i];
			const int beyond = partial && r->pts > ref_pts(nrefs - 1) + ref_dur(nrefs - 1);

			if (!r->newpic)
				continue;
			if (beyond) {                /* (a broken medium past ffmpeg's last picture: only the order is judged) */
				if (last != INT64_MIN && r->pts <= last)
					vd->order++;
				last = r->pts;
				continue;
			}
			if (r->first_of_seg && !landed) {
				landed = 1;
				d0 = i > 0 ? rec[i - 1].dropped : 0;
				/* the landing: the reference's first picture at or after the target */
				if (segs[s].target != INT64_MIN && !(partial && segs[s].target > ref_pts(nrefs - 1))) {
					const int want = ref_at_or_after(segs[s].target);

					if (want >= nrefs || ref_of(r->pts) != want) {
						vd->landing++;
						if (!quiet)
							failf("seek: to %.3f s landed at %.3f s, the first picture at or after it is %.3f s",
							      (double)segs[s].target / 1e6, (double)r->pts / 1e6,
							      want < nrefs ? (double)ref_pts(want) / 1e6 : -1.0);
					}
				} else if (ref_of(r->pts) != 0 && !partial) {
					vd->landing++;
					if (!quiet)
						failf("start: the first picture is %.3f s, the reference's %.3f s", (double)r->pts / 1e6,
						      (double)ref_pts(0) / 1e6);
				}
			}
			if (ref_of(r->pts) < 0) {
				vd->pictures++;
				if (!quiet && vd->pictures < 4)
					failf("pictures: %.6f s is no picture of the reference", (double)r->pts / 1e6);
			}
			if (r->md5_ok == 0) {
				vd->md5++;
				if (!quiet && vd->md5 < 4)
					failf("pictures: the MD5 of %.6f s differs from ffmpeg's", (double)r->pts / 1e6);
			}
			if (r->md5_ok >= 0)
				vd->md5_checked++;
			if (last != INT64_MIN && r->pts <= last) {
				vd->order++;
				if (!quiet && vd->order < 4)
					failf("order: %.6f s after %.6f s", (double)r->pts / 1e6, (double)last / 1e6);
			}
			if (first == INT64_MIN)
				first = r->pts;
			last = r->pts;
			n++;
			d1 = r->dropped;
		}
		if (segs[s].expect_end && n > 0 && !partial) {
			vd->landing++;
			if (!quiet)
				failf("seek: to %.3f s (after the last picture) showed %d pictures", (double)segs[s].target / 1e6, n);
		}
		if (!segs[s].expect_end && n == 0 && r1 - r0 > 0 && !partial) {
			vd->landing++;
			if (!quiet)
				failf("seek: to %.3f s showed no picture", (double)segs[s].target / 1e6);
		}
		/* counted: every reference picture between the first and the last shown was shown or counted dropped */
		if (n > 1 && d0 >= 0) {
			const int a = ref_of(first), b = ref_of(last);

			if (a >= 0 && b >= a && (b - a + 1) != n + (d1 - d0)) {
				vd->counted++;
				if (!quiet)
					failf("counted: %.3f .. %.3f s has %d reference pictures, %d shown + %d dropped", (double)first / 1e6,
					      (double)last / 1e6, b - a + 1, n, d1 - d0);
			}
		}
	}
	/* the sound leads whenever it plays: let out, sound queued, playing - not the system clock for long */
	{
		int i, run = 0;

		for (i = 0; i < nrec; i++) {
			const frec *r = &rec[i];

			if (r->state == MP_PLAYER_PLAYING && r->gate && r->queued_us > 100000 && r->clock == MP_CLK_SYSTEM)
				run++;
			else
				run = 0;
			if (run == 12) {
				vd->lead++;
				if (!quiet && vd->lead < 4)
					failf("clock: the sound plays (%lld ms queued) but the system clock leads, from %.3f s on",
					      (long long)(r->queued_us / 1000), (double)rec[i - 11].t / 1e6);
			}
		}
	}
	/* the state: never "the system clock stands" while the sound leads (the status would say BUFFERING over a
	   playing film), never BUFFERING while the sound's clock goes on, never BUFFERING for long on the virtual clock
	   (the test waits for the decoders there: only a sound that runs dry for good may stall, and the system clock
	   must take over within about a second) */
	{
		int i, run = 0;

		for (i = 0; i < nrec; i++) {
			const frec *r = &rec[i];

			if (r->clock == MP_CLK_AUDIO && r->sys_stand) {
				vd->stand++;
				if (!quiet && vd->stand < 4)
					failf("state: at %.3f s the system clock stands although the sound leads", (double)r->t / 1e6);
			}
			if (i > 0 && r->state == MP_PLAYER_BUFFERING && r->clock == MP_CLK_AUDIO && rec[i - 1].clock == MP_CLK_AUDIO &&
			    r->aclock_us != INT64_MIN && rec[i - 1].aclock_us != INT64_MIN &&
			    r->aclock_us - rec[i - 1].aclock_us >= PERIOD_US / 2) {
				vd->buf_playing++;
				if (!quiet && vd->buf_playing < 4)
					failf("state: BUFFERING at %.3f s while the sound's clock goes on (%.3f -> %.3f s)",
					      (double)r->t / 1e6, (double)rec[i - 1].aclock_us / 1e6, (double)r->aclock_us / 1e6);
			}
			run = r->state == MP_PLAYER_BUFFERING ? run + 1 : 0;
			if (!realtime && !lagmode && !latemode && run == 90) {
				vd->buf_long++;
				if (!quiet && vd->buf_long < 4)
					failf("state: BUFFERING for 1.5 s from %.3f s on", (double)rec[i - 89].t / 1e6);
			}
			if (i > 0 && r->dropped < rec[i - 1].dropped) {
				vd->dropped_back++;
				if (!quiet && vd->dropped_back < 4)
					failf("dropped: the count went down from %d to %d at %.3f s", rec[i - 1].dropped, r->dropped,
					      (double)r->t / 1e6);
			}
		}
	}
	/* the picture stands for 1.5 s while playing (virtual clock: the test waits for the decoders - only the clock can
	   keep a picture on screen that long, and it must not stand still for long) */
	if (!realtime && !lagmode && !latemode) {
		int i, run = 0;

		for (i = 0; i < nrec; i++) {
			const frec *r = &rec[i];
			const int playing = (r->state == MP_PLAYER_PLAYING || r->state == MP_PLAYER_BUFFERING) && !r->still &&
			                    r->pts != INT64_MIN;
			const int ri = playing ? ref_of(r->pts) : -1;
			const int short_pic = ri >= 0 && ri + 1 < nrefs && ref_pts(ri + 1) - ref_pts(ri) < 1000000;

			run = playing && short_pic && i > 0 && rec[i - 1].pts == r->pts && !rec[i - 1].still ? run + 1 : 0;
			if (run == 90) {
				vd->standstill++;
				if (!quiet && vd->standstill < 4)
					failf("state: the picture %.3f s stands for 1.5 s from %.3f s on (state %d, clock %d)",
					      (double)r->pts / 1e6, (double)rec[i - 89].t / 1e6, r->state, r->clock);
			}
		}
	}
	/* the clock: the picture on screen against the clock that leads (not with pictures behind on purpose) */
	if (!lagmode && !latemode) {
		int i, prevseg = -1, since = 0;

		for (i = 0; i < nrec; i++) {
			const frec *r = &rec[i];
			int64_t c, off;
			const int ri = r->pts != INT64_MIN ? ref_of(r->pts) : -1;

			if (r->seg != prevseg) {
				prevseg = r->seg;
				since = 0;
			}
			if (r->newpic)
				since++;
			if (r->pts == INT64_MIN || r->still || r->state != MP_PLAYER_PLAYING || since < 2 || ri < 0 ||
			    ri == nrefs - 1)
				continue;                /* (after the last picture the clock runs on past it) */
			c = r->clock == MP_CLK_AUDIO ? r->aclock_us : r->clock == MP_CLK_SYSTEM ? r->clock_us : INT64_MIN;
			if (c == INT64_MIN)
				continue;
			off = r->pts - c;
			vd->clock_frames++;
			if (llabs(off) > vd->clock_max)
				vd->clock_max = llabs(off);
			if (llabs(off) >= ref_dur(ri))
				vd->clock_over1++;
			if (llabs(off) >= 2 * ref_dur(ri) || (llabs(off) >= ref_dur(ri) && vd->clock_over1 > clock_slack(nrec))) {
				vd->clock++;
				if (!quiet && vd->clock < 4)
					failf("clock: the picture %.3f s on screen at the %s clock's %.3f s (%+lld us, a frame is %lld us; "
					      "%d frames a frame off so far)", (double)r->pts / 1e6,
					      r->clock == MP_CLK_AUDIO ? "sound's" : "system", (double)c / 1e6, (long long)off,
					      (long long)ref_dur(ri), vd->clock_over1);
			}
		}
	}
}

static int clock_slack(int frames)
{
	if (!realtime)
		return 0;
	return frames / 100 > 5 ? frames / 100 : 5;
}

/* ---- the sound heard ------------------------------------------------------------------------------------------------ */
static float *wav;
static int64_t nwav;
static int verbose;                       /* PLAYTEST_VERBOSE=1: every sound check printed, the WAV kept, a check every
                                             100 ms */

static int load_wav(const char *path)
{
	FILE *f = fopen(path, "rb");
	long sz;
	uint8_t h[58];
	int64_t i;

	if (!f)
		return -1;
	fseek(f, 0, SEEK_END);
	sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (sz < 58 || fread(h, 1, 58, f) != 58 || memcmp(h, "RIFF", 4) || memcmp(h + 50, "data", 4)) {
		fclose(f);
		return -1;
	}
	nwav = (sz - 58) / 8;
	wav = malloc((size_t)nwav * 8);
	if (!wav || fread(wav, 8, (size_t)nwav, f) != (size_t)nwav) {
		fclose(f);
		return -1;
	}
	fclose(f);
	for (i = 0; i < 2 * nwav; i++) {      /* (little-endian floats; the Mac is little-endian too) */
		uint32_t u;

		memcpy(&u, &wav[i], 4);
		(void)u;
	}
	return 0;
}

/* the second difference of the mono mix at i (stereo interleaved) */
static double d2(const float *x, int64_t n, int64_t i)
{
	double a, b, c;

	if (i < 2 || i >= n)
		return 0.0;
	a = x[2 * i] + x[2 * i + 1];
	b = x[2 * i - 2] + x[2 * i - 1];
	c = x[2 * i - 4] + x[2 * i - 3];
	return a - 2 * b + c;
}

/* the lag (samples) at which the reference around r0 matches the WAV at w0 best; *corr its normalised correlation */
static double lagc[2 * HEARD_L + 1];     /* the last lag search's correlation at every lag (+-HEARD_L) */

static int best_lag(int64_t w0, int64_t r0, double *corr, int shift)
{
	static double a[HEARD_N], b[HEARD_N + 2 * HEARD_L];
	double ea = 0, best = -2;
	int j, lag, at = 0;

	for (j = 0; j < HEARD_N; j++) {
		a[j] = d2(wav, nwav, w0 + j + shift);
		ea += a[j] * a[j];
	}
	for (j = 0; j < HEARD_N + 2 * HEARD_L; j++)
		b[j] = d2(aref, naref, r0 - HEARD_L + j);
	for (lag = -HEARD_L; lag <= HEARD_L; lag++) {
		double s = 0, eb = 0, c;

		for (j = 0; j < HEARD_N; j++) {
			const double y = b[j + lag + HEARD_L];

			s += a[j] * y;
			eb += y * y;
		}
		c = ea > 0 && eb > 0 ? s / sqrt(ea * eb) : 0;
		lagc[lag + HEARD_L] = c;
		if (c > best) {
			best = c;
			at = lag;
		}
	}
	*corr = best;
	return at;
}

/* the best lag within 2 ms of `center` among those the last best_lag / best_lag_raw (+-HEARD_L) tried; *corr its
   correlation (-2: none there). The heard checks take the sound as heard at the clock's place when its correlation
   there lies within HEARD_TIE of the best: a periodic sound fading out (mkmedia.sh's ends: a tone of 18.6 ms) has
   peaks a period apart within a hundredth of each other, the louder side of the window winning - while a sound
   heard more than 2 ms off its clock peaks sharply there and correlates far worse at the clock's place */
static int lag_near(int center, double *corr)
{
	const int lo = center - 96 < -HEARD_L ? -HEARD_L : center - 96, hi = center + 96 > HEARD_L ? HEARD_L : center + 96;
	double best = -2;
	int lag, at = center;

	for (lag = lo; lag <= hi; lag++)
		if (lagc[lag + HEARD_L] > best) {
			best = lagc[lag + HEARD_L];
			at = lag;
		}
	*corr = best;
	return at;
}

typedef struct {
	int checked, bad, inconclusive;
	double worst_av_ms, worst_clock_ms;
} heard_v;

static void check_heard(heard_v *hv, int shift, int quiet)
{
	int i;

	memset(hv, 0, sizeof(*hv));
	for (i = 0; i < nrec; i++) {
		const frec *r = &rec[i];
		int64_t w0, r0;
		double corr, heard_off, clock_off;
		int lag, ri;

		if (!r->checkpoint || r->pts == INT64_MIN || r->clock != MP_CLK_AUDIO || r->aclock_us == INT64_MIN)
			continue;
		ri = ref_of(r->pts);
		w0 = (int64_t)floor((double)(r->t - t_dev0) * 48000.0 / 1e6);
		r0 = (int64_t)floor((double)(r->pts - aref_start_us) * 48000.0 / 1e6);
		if (w0 < 2 || w0 + HEARD_N + shift + 2 >= nwav || r0 - HEARD_L < 2 || r0 + HEARD_N + HEARD_L >= naref || ri < 0) {
			hv->inconclusive++;
			continue;
		}
		lag = best_lag(w0, r0, &corr, shift);
		if (corr < HEARD_MIN_CORR) {
			hv->inconclusive++;
			if (!quiet)
				printf("  heard: at %.3f s the correlation is %.2f - not counted\n", (double)r->t / 1e6, corr);
			continue;
		}
		hv->checked++;
		clock_off = (double)(r->aclock_us - r->pts) / 1000.0; /* ms: what the sound's clock said */
		{
			double cn;
			const int near = lag_near((int)lround(clock_off * 48.0), &cn);

			if (corr - cn <= HEARD_TIE)
				lag = near;              /* (the clock's place as good as the best: heard there) */
		}
		heard_off = lag / 48.0;                              /* ms: the sound heard belongs to pts + this */
		if (verbose && !quiet)
			printf("  heard: at %.3f s picture %.3f s: heard %+.2f ms, clock %+.2f ms, correlation %.3f\n",
			       (double)r->t / 1e6, (double)r->pts / 1e6, heard_off, clock_off, corr);
		if (fabs(heard_off) > fabs(hv->worst_av_ms))
			hv->worst_av_ms = heard_off;
		if (fabs(heard_off - clock_off) > fabs(hv->worst_clock_ms))
			hv->worst_clock_ms = heard_off - clock_off;
		if ((!lagmode && !latemode && fabs(heard_off) * 1000.0 >= (double)ref_dur(ri)) || fabs(heard_off - clock_off) > 2.0) {
			hv->bad++;
			if (!quiet && hv->bad < 4)
				failf("heard: at %.3f s (picture %.3f s) the sound heard is that of %+.2f ms, its clock said %+.2f ms "
				      "(correlation %.3f)", (double)r->t / 1e6, (double)r->pts / 1e6, heard_off, clock_off, corr);
		}
	}
}

/* ---- the tags (V0.0.2) --------------------------------------------------------------------------------------------- */
/* ffmpeg's tag after the player's rules: control characters as spaces, the spaces at both ends off */
static void tag_norm(char *dst, size_t n, const char *src)
{
	size_t a = 0, b = strlen(src), k;

	while (a < b && ((unsigned char)src[a] <= 0x20 || src[a] == 0x7F))
		a++;
	while (b > a && ((unsigned char)src[b - 1] <= 0x20 || src[b - 1] == 0x7F))
		b--;
	k = b - a < n - 1 ? b - a : n - 1;
	memcpy(dst, src + a, k);
	dst[k] = 0;
	for (a = 0; a < k; a++)
		if ((unsigned char)dst[a] < 0x20 || dst[a] == 0x7F)
			dst[a] = ' ';
}

/* the status's tags against ffmpeg's: equal - or, for a tag longer than 95 bytes (the demuxer may cut it), the
   status's a non-empty start of it; mismatches */
static int tags_check(char got[3][128], int quiet)
{
	int k, bad = 0;

	if (!have_tags)
		return 0;
	for (k = 0; k < 3; k++) {
		char e[256], g[128];
		int ok;

		tag_norm(e, sizeof(e), exp_tag[k]);
		tag_norm(g, sizeof(g), got[k]);
		if (strcmp(g, got[k]))
			ok = 0;                          /* (spaces at an end or a control character left in) */
		else if (strlen(e) <= 95)
			ok = !strcmp(e, g);
		else
			ok = g[0] && !strncmp(e, g, strlen(g)) && ((unsigned char)e[strlen(g)] & 0xC0) != 0x80;
		if (!ok) {
			bad++;
			if (!quiet)
				failf("tags: the %s is \"%s\", ffmpeg's \"%s\"", tag_names[k], got[k], e);
		}
	}
	if (tags_changed) {
		bad++;
		if (!quiet)
			failf("tags: they changed %d times during the run", tags_changed);
	}
	return bad;
}

/* ---- sound only (V0.0.2) ------------------------------------------------------------------------------------------- */
typedef struct {
	int status, pictures, states, clock, position, landing, end;
	int64_t clock_dev;                    /* the clock's largest step off the display time's within a stretch, us */
	int stretches, landings;
	int heard_tried, heard_checked, heard_bad;
	double heard_worst_ms;
	int windows, windows_bad;
	double worst_corr, worst_db;
	int64_t land_worst;                   /* the largest landing offset, us */
	int64_t end_off;                      /* the clock at the end minus ffmpeg's end, us */
	int length, length_checked;           /* "length": faults / checked */
	int length_gap;                       /* "length" not checked: ffmpeg's time line has a gap */
} sverdict;

static int64_t rs_delay_us;               /* the resampler's run-in before a stream's first sample (0 at 48 kHz) */
static int64_t ended_at = -1;             /* (sound only) the first record ENDED */
static mp_player_test_view end_view;      /* the player's view at the end of the run (before its close) */
static mp_astream_stats end_st;           /* its stream's counters then */
static int end_view_ok;

/* "length": a title's frames written by the player, taken by its stream and handed to the device, and its clock at
   the end (pos_end), against ffmpeg's decode (want frames at rate) - 0 if all of them are ffmpeg's to the sample, else
   1 (and the failure told unless quiet) */
static int length_check(const char *what, int64_t want, int rate, const mp_player_test_view *v,
                        const mp_astream_stats *st, int64_t pos_end, int quiet)
{
	const int64_t want_end = (int64_t)llround((double)want * 1e6 / rate);
	/* (the clock: within half a sample of ffmpeg's end - 10 us at 48 kHz; the frames handed to the device: 48 kHz,
	   counted only for a sound at 48 kHz - the resampler's count is not ffmpeg's) */
	const int64_t tol = (int64_t)floor(0.5e6 / rate);

	if (v->audio_written == want && st->frames_in == want && st->silence_frames == 0 && st->dropped_frames == 0 &&
	    (rate != MP_AUDIO_RATE || st->frames_out == st->frames_in) && llabs(pos_end - want_end) <= tol)
		return 0;
	if (!quiet)
		failf("length: %s: ffmpeg's decode %lld frames (its end %.6f s); the player wrote %lld, its stream took %lld "
		      "(%lld of them silence, %lld dropped) and handed %lld to the device, the clock at the end %.6f s (%+lld "
		      "us)", what, (long long)want, (double)want_end / 1e6, (long long)v->audio_written,
		      (long long)st->frames_in, (long long)st->silence_frames, (long long)st->dropped_frames,
		      (long long)st->frames_out, (double)pos_end / 1e6, (long long)(pos_end - want_end));
	return 1;
}

static int64_t widx(int64_t t)            /* the WAV frame heard at t */
{
	return (int64_t)floor((double)(t - t_dev0) * 48000.0 / 1e6);
}

static int64_t ridx(int64_t ft)           /* the reference's frame of the file's time ft */
{
	return (int64_t)floor((double)(ft - aref_start_us) * 48000.0 / 1e6);
}

static int playing_rec(const frec *r)
{
	return r->state == MP_PLAYER_PLAYING && r->clock == MP_CLK_AUDIO && r->aclock_us != INT64_MIN && r->gate;
}

static int wav_zero(int64_t i)
{
	return i >= 0 && i < nwav && wav[2 * i] == 0.0f && wav[2 * i + 1] == 0.0f;
}

static int ref_zero(int64_t i)
{
	return i < 0 || i >= naref || (aref[2 * i] == 0.0f && aref[2 * i + 1] == 0.0f);
}

/* (sound only) the lag (frames, within +-lmax) at which ffmpeg's decode around r0 matches the WAV at w0 best - the
   raw samples of both channels, n frames; *corr its normalised correlation. Raw, not the second difference V0.0.1's
   pictures use: above HE-AAC's SBR crossover each decoder synthesises the high band with phases of its own, so a
   high-pass correlation of it peaks at arbitrary lags there */
static int best_lag_raw(int64_t w0, int64_t r0, int n, int lmax, double *corr)
{
	double ea = 0, best = -2;
	int j, lag, at = 0;

	for (j = 0; j < 2 * n; j++)
		ea += (double)wav[2 * w0 + j] * wav[2 * w0 + j];
	for (lag = -lmax; lag <= lmax; lag++) {
		double s = 0, eb = 0, c;

		for (j = 0; j < 2 * n; j++) {
			const double y = aref[2 * (r0 + lag) + j];

			s += wav[2 * w0 + j] * y;
			eb += y * y;
		}
		c = ea > 0 && eb > 0 ? s / sqrt(ea * eb) : 0;
		if (lmax <= HEARD_L)
			lagc[lag + HEARD_L] = c;
		if (c > best) {
			best = c;
			at = lag;
		}
	}
	*corr = best;
	return at;
}

/* the WAV's n frames from w against ffmpeg's decode at r + x (x in frames, a fraction too: ffmpeg's decode interpolated
   by a windowed sinc - Hann, 16 frames - whose taps are computed once), both channels: returns the sum of their
   products, *eb the sum of ffmpeg's squares */
static double ref_dot(int64_t w, int64_t r, double x, int n, double *eb)
{
	const double fl = floor(x), fr = x - fl;
	const int64_t base = r + (int64_t)fl;
	double c[16], s = 0, e = 0;
	int j, k;

	for (k = 0; k < 16; k++) {
		const double d = (double)(k - 7) - fr;

		c[k] = fr < 1e-9 ? (k == 7 ? 1.0 : 0.0) : (sin(M_PI * d) / (M_PI * d)) * (0.5 + 0.5 * cos(M_PI * d / 8.5));
	}
	for (j = 0; j < n; j++) {
		double y0 = 0, y1 = 0;

		for (k = 0; k < 16; k++) {
			const int64_t i = base + j + k - 7;

			if (i >= 0 && i < naref) {
				y0 += aref[2 * i] * c[k];
				y1 += aref[2 * i + 1] * c[k];
			}
		}
		s += wav[2 * (w + j)] * y0 + wav[2 * (w + j) + 1] * y1;
		e += y0 * y0 + y1 * y1;
	}
	*eb = e;
	return s;
}

/* (a resampled sound) the lag of the last best_lag_raw (w0, r0, n frames, +-lmax) to 1/8 frame: every integer lag that
   is a local maximum of its correlations (lagc) within 0.15 of their best, refined from -7/8 to +7/8 of a frame
   (ffmpeg's decode interpolated); *corr the best one's correlation. The player resamples from the target after a seek,
   ffmpeg from the file's start, so their 48 kHz frames may lie a fraction of a frame apart - and a sound whose energy
   lies high correlates at the integer lags next to such a fraction worse than one period of its high tone off
   (pbsnd_aac_st44.m4a after a seek to 9.5 s, its chirp at 15 kHz: a period of 3.2 frames; 3 Dec 2026: the true lag
   +0.75 correlates 0.9997, the integer +1 next to it 0.970, the +4 a period off 0.979 - the integer search took +4,
   and its windows at a noise burst fell to 0.89) */
static double frac_lag(int64_t w0, int64_t r0, int n, int lmax, int lag, double *corr)
{
	double ea = 0, best = *corr, at = lag;
	const double top = lagc[lag + HEARD_L];
	int l, q, j;

	for (j = 0; j < 2 * n; j++)
		ea += (double)wav[2 * w0 + j] * wav[2 * w0 + j];
	for (l = -lmax; l <= lmax; l++) {
		const double c = lagc[l + HEARD_L];

		if (c < top - 0.15 || (l > -lmax && lagc[l - 1 + HEARD_L] > c) || (l < lmax && lagc[l + 1 + HEARD_L] > c))
			continue;
		for (q = -7; q <= 7; q++) {
			const double x = l + q / 8.0;
			double s, eb, cf;

			if (!q || r0 + l - 9 < 0 || r0 + l + n + 9 >= naref)
				continue;
			s = ref_dot(w0, r0, x, n, &eb);
			cf = ea > 0 && eb > 0 ? s / sqrt(ea * eb) : 0;
			if (cf > best) {
				best = cf;
				at = x;
			}
		}
	}
	*corr = best;
	return at;
}

/* the equal check's windows: 10 ms and a correlation of 0.9 at the least. HE-AAC v2 apart: parametric stereo makes
   the two channels from the mono core with a decorrelator each decoder builds its own way (and SBR adds its noise
   floor from a table position of its own), so faad2's waveform is not ffmpeg's - correct streams correlate
   0.49 .. 0.93 in 10 ms windows, 0.78 .. 0.97 in 100 ms ones - while the levels agree: there 100 ms windows
   correlate 0.6 at the least (swapped channels where ffmpeg's two differ: 0.5 and less) and every 10 ms window's
   level (both channels) lies within 4 dB of ffmpeg's (2.6 dB at most seen; a gap, a click, a muted channel lie far
   off) - the negative control on pbsnd_aac_he2.m4a. After a seek not even that: SBR's envelopes and PS's parameters
   come as differences to the frames before, which a decoder that starts anew lacks (ffmpeg's own decoder after
   "-ss" is off its decode from the start by as much: 100 ms windows down to 0.75, 10 ms levels 15 dB, "illegal
   icc"), so there only a gap is one: a 10 ms window 30 dB or more below ffmpeg's */
static int eq_ps(void)
{
	return !strcmp(snd_profile, "HE-AACv2");
}

static double eq_min(void)
{
	return eq_ps() ? 0.6 : 0.9;
}

/* HE-AAC (v1) after a seek: the windows compare the band below 2.4 kHz. Above SBR's crossover each decoder synthesises
   the high band with the sines and the noise floor of indexes that run on from frame to frame (faad2's after
   NeAACDecPostSeekReset from wherever the decoder was - how far it got before the seek's flush is the threads'
   timing), so after a seek its phases there are not those of ffmpeg's decode from the file's start: where the high
   band carries much of the sound a 10 ms window falls below 0.9 although every sample below the crossover is right
   (G1, 3 Dec 2026: pbsnd_aac_he44.m4a after its seek to 7.626 s, 0.79 .. 0.84 for 30 ms - the chirp at 11.5 kHz,
   from SBR, a fifth of the sound while the 220 Hz tone stood at its low; the same run had passed before). The core
   below the crossover decodes the same in both after the run-in (the filter below keeps up to 1.7 kHz and stops
   from 3.4 kHz), so a gap, a glitch, a swapped channel, a wrong place still show there. Before any seek both
   decoders run from the file's start alike: the whole band, as for every other sound */
static int eq_low(int a)
{
	return !strcmp(snd_profile, "HE-AAC") && segs[rec[a].seg].target != INT64_MIN;
}

#define LOW_TAPS 95                       /* a windowed-sinc low-pass at 2.4 kHz (48 kHz, Hamming) */
static double low_h[LOW_TAPS];

/* the low band of x (frames, stereo) at frame i, channel ch: 0 outside it */
static double low_at(const float *x, int64_t n, int64_t i, int ch)
{
	double s = 0;
	int k;

	if (low_h[LOW_TAPS / 2] == 0) {
		double sum = 0;

		for (k = 0; k < LOW_TAPS; k++) {
			const double m = k - LOW_TAPS / 2, fc = 2400.0 / 48000.0;

			low_h[k] = (m == 0 ? 2 * fc : sin(2 * M_PI * fc * m) / (M_PI * m)) *
			           (0.54 - 0.46 * cos(2 * M_PI * k / (LOW_TAPS - 1)));
			sum += low_h[k];
		}
		for (k = 0; k < LOW_TAPS; k++)
			low_h[k] /= sum;
	}
	for (k = 0; k < LOW_TAPS; k++) {
		const int64_t j = i + k - LOW_TAPS / 2;

		if (j >= 0 && j < n)
			s += low_h[k] * x[2 * j + ch];
	}
	return s;
}

#define EQ_PS_DB      4.0                 /* (HE-AAC v2) a 10 ms window's level against ffmpeg's, at most */
#define EQ_PS_GAP_DB  30.0                /* (HE-AAC v2 after a seek) a 10 ms window below ffmpeg's, at most */

/* a stretch [a, b] of playing whole against ffmpeg's decode (the virtual clock): aligned once - the clock at its
   first conclusive record, refined by the best lag there - then window by window. A sound the player resamples
   (not 48 kHz) restarts its resampler at the target after a seek, so its 48 kHz frames may lie up to half a frame
   off ffmpeg's (which resampled the file from its start): there each window is compared at the best of the offsets
   -1/2 .. +1/2 frame (ffmpeg's decode interpolated) - a gap, a glitch, a wrong channel still show */
static void equal_stretch(sverdict *sv, int a, int b, int quiet)
{
	const int win = eq_ps() ? 4800 : 480;  /* (frames a window) */
	const int ps_seek = eq_ps() && segs[rec[a].seg].target != INT64_MIN;   /* (HE-AAC v2 after a seek: gaps only) */
	const int low = eq_low(a);              /* (HE-AAC after a seek: the band below SBR's crossover) */
	int64_t off = 0, w, w_start, w_end;
	int k, aligned = 0;

	/* (the clock's offset, refined within 2 ms - a container's rounding; not by the stretch's first record: the sound
	   starts or goes on at the device's next block, which may lie after its display time, so its clock may stand) */
	for (k = a + 1; k <= b && !aligned; k++) {
		const int64_t w0 = widx(rec[k].t) + 960, r0 = ridx(rec[k].aclock_us) + 960;
		double corr, lagf;
		int lag;

		if (w0 < 2 || w0 + HEARD_N + 2 >= nwav || r0 - 96 < 2 || r0 + HEARD_N + 96 >= naref)
			continue;
		lag = best_lag_raw(w0, r0, HEARD_N, 96, &corr);
		lagf = lag;
		if (snd_rate > 0 && snd_rate != 48000) {   /* (resampled: the lag to 1/8 frame - the windows then search
			                                         +-1/2 frame around the integer next to it) */
			lagf = frac_lag(w0, r0, HEARD_N, 96, lag, &corr);
			lag = (int)lround(lagf);
		}
		if (corr < HEARD_MIN_CORR)
			continue;
		off = r0 + lag - w0;
		aligned = 1;
		if (verbose && !quiet)
			printf("  equal: the stretch %.3f .. %.3f s aligned at its record %d: ffmpeg's %.3f s, lag %+.3f, "
			       "correlation %.4f\n", (double)rec[a].t / 1e6, (double)rec[b].t / 1e6, k - a,
			       (double)rec[k].aclock_us / 1e6, lagf, corr);
	}
	if (!aligned)
		return;                          /* (no sound in it to align by: the heard checks count that) */
	w_start = widx(rec[a].t) + 960;       /* (20 ms in: past the fade-in at a start, a landing, a resume) */
	w_end = widx(rec[b].t) - 960;         /* (20 ms before its end: a pause fades out) */
	for (w = w_start; !ps_seek && w + win <= w_end; w += 480) {
		const int64_t r = w + off;
		double sxy = 0, sxx = 0, syy = 0, corr;
		int j;

		if (r < 0 || r + win > naref || w + win > nwav)
			continue;
		for (j = 0; j < 2 * win; j++) {
			const double x = low ? low_at(wav, nwav, w + j / 2, j & 1) : wav[2 * w + j];
			const double y = low ? low_at(aref, naref, r + j / 2, j & 1) : aref[2 * r + j];

			sxy += x * y;
			sxx += x * x;
			syy += y * y;
		}
		if (sqrt(syy / (2.0 * win)) < 0.003)   /* (ffmpeg's sound is silent here: nothing to compare) */
			continue;
		corr = sxx > 0 ? sxy / sqrt(sxx * syy) : 0;
		/* (resampled: the sub-frame offset - the low band does without: half a frame turns 2.4 kHz by 0.16 rad) */
		if (!low && snd_rate > 0 && snd_rate != 48000 && corr < 0.999) {
			int q;

			for (q = -4; q <= 4; q++) {
				double fy, fyy, c;

				if (!q)
					continue;
				fy = ref_dot(w, r, q / 8.0, win, &fyy);
				c = sxx > 0 && fyy > 0 ? fy / sqrt(sxx * fyy) : 0;
				if (c > corr)
					corr = c;
			}
		}
		sv->windows++;
		if (verbose && !quiet && corr < 0.95)
			printf("  equal: at %.3f s ffmpeg's %.3f s: correlation %.3f%s (ffmpeg's level %.4f)\n",
			       (double)(t_dev0 + w * 1000000 / 48000) / 1e6, (double)(aref_start_us + r * 1000000 / 48000) / 1e6, corr,
			       low ? " below 2.4 kHz" : "", sqrt(syy / (2.0 * win)));
		if (corr < sv->worst_corr || sv->windows == 1)
			sv->worst_corr = corr;
		if (corr < eq_min()) {
			sv->windows_bad++;
			if (!quiet && sv->windows_bad < 4)
				failf("equal: the sound heard at %.3f s is not ffmpeg's of %.3f s (correlation %.3f over %d ms%s, %.2f "
				      "wanted)", (double)(t_dev0 + w * 1000000 / 48000) / 1e6,
				      (double)(aref_start_us + r * 1000000 / 48000) / 1e6, corr, win / 48,
				      low ? " below 2.4 kHz" : "", eq_min());
		}
	}
	if (!eq_ps())
		return;
	for (w = w_start; w + 480 <= w_end; w += 480) {   /* (HE-AAC v2: the levels, 10 ms) */
		const int64_t r = w + off;
		double sxx = 0, syy = 0, db;
		int j;

		if (r < 0 || r + 480 > naref || w + 480 > nwav)
			continue;
		for (j = 0; j < 960; j++) {
			sxx += (double)wav[2 * w + j] * wav[2 * w + j];
			syy += (double)aref[2 * r + j] * aref[2 * r + j];
		}
		if (sqrt(syy / 960.0) < 0.003)
			continue;
		db = sxx > 0 ? 10.0 * log10(sxx / syy) : -99.0;
		sv->windows++;
		if (!ps_seek && fabs(db) > fabs(sv->worst_db))
			sv->worst_db = db;
		if (verbose && !quiet && fabs(db) > 1.5)
			printf("  equal: at %.3f s ffmpeg's %.3f s: the level %+.1f dB off ffmpeg's%s\n",
			       (double)(t_dev0 + w * 1000000 / 48000) / 1e6, (double)(aref_start_us + r * 1000000 / 48000) / 1e6, db,
			       ps_seek ? " (after a seek)" : "");
		if (ps_seek ? db < -EQ_PS_GAP_DB : fabs(db) > EQ_PS_DB) {
			sv->windows_bad++;
			if (!quiet && sv->windows_bad < 4)
				failf("equal: the sound heard at %.3f s is %+.1f dB off ffmpeg's of %.3f s (10 ms, %s%.0f dB at most)",
				      (double)(t_dev0 + w * 1000000 / 48000) / 1e6, db,
				      (double)(aref_start_us + r * 1000000 / 48000) / 1e6, ps_seek ? "after a seek -" : "",
				      ps_seek ? EQ_PS_GAP_DB : EQ_PS_DB);
		}
	}
}

/* the first sound of a segment (its first playing record j): it is the target's - the clock at j against the moment
   the stream's first frame came out of the device (the WAV's first frame after the silence before it) */
static void landing_check(sverdict *sv, int j, int64_t target, int quiet)
{
	/* (2 ms: the stream's time stamps may step by a container's rounding before the frame j - WebM's Opus blocks lie
	   on whole milliseconds, so the clock steps 1 ms at the second packet when the block times are rounded up) */
	const int64_t w1 = widx(rec[j].t), tol = (realtime ? 3000 : 2000) + 42;
	int64_t i, run = 0, tb, ft0, ri, first, cexp, d;

	for (i = w1; i >= 0 && i > w1 - 10 * 48000; i--) {
		if (wav_zero(i)) {
			if (++run >= 256)
				break;
		} else
			run = 0;
	}
	sv->landings++;
	if (run < 256) {
		sv->landing++;
		if (!quiet)
			failf("landing: no silence before the sound heard at %.3f s (the stream's start not found)",
			      (double)rec[j].t / 1e6);
		return;
	}
	for (tb = i + 256; tb < w1 && wav_zero(tb); tb++)
		;
	/* the file's time of the first sound: the target (the start: 0, or where the sound begins), or the first not
	   silent frame of ffmpeg's decode after it */
	ft0 = target > 0 ? target : 0;
	if (aref_start_us > ft0)
		ft0 = aref_start_us;
	/* (AAC whose first packet lies at the start, not before it - ADTS: no container states the encoder's delay, so
	   ffmpeg plays the first frame, while faad2 gives no sound for the first frame it decodes (adec.c: "the decoder's
	   delay") - the sound starts with the second frame there: a landing in the first frame lands at its end; with
	   MP4's edit list or Matroska's time stamps the first packet lies before the start and both drop it) */
	if (!strcmp(snd_codec, "aac") && snd_first_us != INT64_MIN && snd_first_us >= 0 && snd_rate > 0) {
		const int64_t f1 = aref_start_us + snd_first_us +
		                   (strncmp(snd_profile, "HE-AAC", 6) ? 1024 : 2048) * (int64_t)1000000 / snd_rate;

		if (ft0 < f1)
			ft0 = f1;
	}
	ri = ridx(ft0);
	if (ri < 0)
		ri = 0;
	first = ft0;
	if (ref_zero(ri)) {
		while (ri < naref && ref_zero(ri))
			ri++;
		first = aref_start_us + ri * 1000000 / 48000;
	}
	cexp = first + (rec[j].t - (t_dev0 + tb * 1000000 / 48000)) - rs_delay_us;
	d = rec[j].aclock_us - cexp;
	if (llabs(d) > llabs(sv->land_worst))
		sv->land_worst = d;
	if (llabs(d) > tol) {
		sv->landing++;
		if (!quiet)
			failf("landing: the first sound after %s %.3f s is that of %.3f s (%+lld us; the clock %.3f s at %.3f s, the "
			      "stream out at %.3f s)", target == INT64_MIN ? "the start" : "the seek to", (double)ft0 / 1e6,
			      (double)(ft0 + d) / 1e6, (long long)d, (double)rec[j].aclock_us / 1e6, (double)rec[j].t / 1e6,
			      (double)(t_dev0 + tb * 1000000 / 48000) / 1e6);
	}
}

static void check_sound(sverdict *sv, int quiet)
{
	const int64_t tol = realtime ? 3000 : 1000;
	int i, s, run = 0;

	memset(sv, 0, sizeof(*sv));
	/* the status, every frame */
	for (i = 0; i < nrec; i++) {
		const frec *r = &rec[i];

		if (r->picture) {
			sv->pictures++;
			if (!quiet && sv->pictures < 4)
				failf("status: mp_player_frame returned a picture at %.3f s (sound only)", (double)r->t / 1e6);
		}
		if (r->status_bad) {
			sv->status++;
			if (!quiet && sv->status < 4)
				failf("status: at %.3f s not as sound only (%s%s%s%s%s%s)", (double)r->t / 1e6,
				      r->status_bad & SB_SOUND_ONLY ? "sound_only not 1 " : "", r->status_bad & SB_VIDEO ? "video " : "",
				      r->status_bad & SB_SIZE ? "a size " : "", r->status_bad & SB_DECODER ? "a decoder " : "",
				      r->status_bad & SB_HELD ? "pictures held " : "", r->status_bad & SB_VIEW ? "the test view" : "");
		}
		/* states: never FAILED; OPENING only before anything played; SEEKING only in a seek's segment before its
		   landing; never BUFFERING while the clock goes on, nor long (the virtual clock) */
		if (r->state == MP_PLAYER_FAILED || (r->state == MP_PLAYER_OPENING && r->seg > 0) ||
		    (r->state == MP_PLAYER_SEEKING && segs[r->seg].target == INT64_MIN)) {
			sv->states++;
			if (!quiet && sv->states < 4)
				failf("states: state %d at %.3f s (segment %d)", r->state, (double)r->t / 1e6, r->seg);
		}
		if (i > 0 && r->state == MP_PLAYER_BUFFERING && r->aclock_us != INT64_MIN && rec[i - 1].aclock_us != INT64_MIN &&
		    r->aclock_us - rec[i - 1].aclock_us >= PERIOD_US / 2) {
			sv->states++;
			if (!quiet && sv->states < 4)
				failf("states: BUFFERING at %.3f s while the sound's clock goes on", (double)r->t / 1e6);
		}
		run = r->state == MP_PLAYER_BUFFERING ? run + 1 : 0;
		if (!realtime && run == 90) {
			sv->states++;
			if (!quiet && sv->states < 4)
				failf("states: BUFFERING for 1.5 s from %.3f s on", (double)rec[i - 89].t / 1e6);
		}
	}
	/* the stretches of playing: the clock with the display time, the position, the sound equal to ffmpeg's */
	for (i = 0; i < nrec;) {
		int a, b, k;

		if (!playing_rec(&rec[i])) {
			i++;
			continue;
		}
		a = i;
		while (i + 1 < nrec && playing_rec(&rec[i + 1]) && rec[i + 1].seg == rec[a].seg)
			i++;
		b = i++;
		sv->stretches++;
		/* (left out: a stretch's first frame - the sound starts or goes on at the device's next block, which may lie
		   after the display time, so the clock read for it may not move yet - and a frame whose display time lies
		   past the last sound queued: the clock stands at the sound's end there) */
		for (k = a + 2; k <= b; k++) {
			const int64_t dev = llabs((rec[k].aclock_us - rec[k - 1].aclock_us) - (rec[k].t - rec[k - 1].t));

			if (rec[k].queued_us < rec[k].t - rec[k].now + 2000)
				continue;

			if (dev > sv->clock_dev)
				sv->clock_dev = dev;
			if (dev > tol) {
				sv->clock++;
				if (!quiet && sv->clock < 4)
					failf("clock: from %.3f to %.3f s the sound's clock went from %.6f to %.6f s (%+lld us off the display "
					      "time)", (double)rec[k - 1].t / 1e6, (double)rec[k].t / 1e6, (double)rec[k - 1].aclock_us / 1e6,
					      (double)rec[k].aclock_us / 1e6,
					      (long long)((rec[k].aclock_us - rec[k - 1].aclock_us) - (rec[k].t - rec[k - 1].t)));
			}
		}
		for (k = a + 1; k <= b; k++) {
			const int64_t want = rec[k].aclock_us - (rec[k].t - rec[k].now);

			if (rec[k].queued_us < rec[k].t - rec[k].now + 2000)
				continue;
			if (llabs(rec[k].pos_us - want) > tol) {
				sv->position++;
				if (!quiet && sv->position < 4)
					failf("position: %.6f s at %.3f s, the sound heard then %.6f s", (double)rec[k].pos_us / 1e6,
					      (double)rec[k].now / 1e6, (double)want / 1e6);
			}
		}
		if (!realtime && naref > 0 && nwav > 0)
			equal_stretch(sv, a, b, quiet);
	}
	/* the landing of every segment: its first stretch's first sound */
	for (s = 0; s < nsegs; s++) {
		const int r0 = segs[s].rec0, r1 = s + 1 < nsegs ? segs[s + 1].rec0 : nrec;
		int j = -1, ended = 0, played = 0;

		for (i = r0; i < r1; i++) {
			if (rec[i].state == MP_PLAYER_ENDED)
				ended = 1;
			else if (playing_rec(&rec[i]))
				played++;
			if (j < 0 && playing_rec(&rec[i]))
				j = i;
		}
		if (segs[s].expect_end) {        /* (a target in the last 50 ms of the sound or after it: ENDED, at once) */
			if (played > 4 || !ended) {
				sv->landing++;
				if (!quiet)
					failf("landing: the seek to %.3f s (the end) %s", (double)segs[s].target / 1e6,
					      !ended ? "did not end" : "played on");
			}
			continue;
		}
		if (j < 0) {
			if (r1 - r0 > 0 && !ended) {
				sv->landing++;
				if (!quiet)
					failf("landing: %s %.3f s: no sound heard (%d frames)", segs[s].target == INT64_MIN ? "the start" :
					      "the seek to", segs[s].target == INT64_MIN ? 0.0 : (double)segs[s].target / 1e6, r1 - r0);
			}
			continue;
		}
		if (nwav > 0)
			landing_check(sv, j, segs[s].target, quiet);
	}
	/* heard: the checkpoints - the sound heard around the display time against ffmpeg's at the clock */
	for (i = 0; i < nrec; i++) {
		const frec *r = &rec[i];
		int64_t w0, r0;
		double corr, off;
		int lag, a, b;

		if (!r->checkpoint || !playing_rec(r))
			continue;
		/* (within its stretch of playing: not its first record - the clock may stand there, see equal_stretch - and
		   the window of 100 ms not past its last: a pause's fade, a seek) */
		for (a = i; a > 0 && playing_rec(&rec[a - 1]) && rec[a - 1].seg == r->seg; a--)
			;
		for (b = i; b + 1 < nrec && playing_rec(&rec[b + 1]) && rec[b + 1].seg == r->seg; b++)
			;
		if (a == i || r->t + (int64_t)HEARD_N * 1000000 / 48000 > rec[b].t)
			continue;
		sv->heard_tried++;
		w0 = widx(r->t);
		r0 = ridx(r->aclock_us);
		if (w0 < 2 || w0 + HEARD_N + 2 >= nwav || r0 - HEARD_L < 2 || r0 + HEARD_N + HEARD_L >= naref)
			continue;
		lag = best_lag_raw(w0, r0, HEARD_N, HEARD_L, &corr);
		if (corr < HEARD_MIN_CORR)
			continue;
		sv->heard_checked++;
		{
			double cn;
			const int near = lag_near(0, &cn);

			if (corr - cn <= HEARD_TIE)
				lag = near;              /* (the clock's place as good as the best: heard there - see lag_near) */
		}
		off = lag / 48.0;
		if (verbose && !quiet)
			printf("  heard: at %.3f s the clock %.3f s: heard %+.2f ms off it, correlation %.3f\n", (double)r->t / 1e6,
			       (double)r->aclock_us / 1e6, off, corr);
		if (fabs(off) > fabs(sv->heard_worst_ms))
			sv->heard_worst_ms = off;
		if (fabs(off) > 2.0) {
			sv->heard_bad++;
			if (!quiet && sv->heard_bad < 4)
				failf("heard: at %.3f s the sound heard is that of %+.2f ms off the clock's %.3f s (correlation %.3f)",
				      (double)r->t / 1e6, off, (double)r->aclock_us / 1e6, corr);
		}
	}
	/* the end: ENDED once the last sample is heard - nothing queued then, nothing heard after it, the last sound at
	   most 3 frames before it (and the reference's own silence at its end), the clock at the end of ffmpeg's */
	if (ended_at >= 0 && ended_at < nrec) {
		const frec *e = &rec[ended_at];
		const int64_t ref_end = aref_start_us + naref * 1000000 / 48000;
		int64_t wl = nwav - 1, rl = naref - 1, t_last, tail;

		while (wl >= 0 && wav_zero(wl))
			wl--;
		while (rl >= 0 && ref_zero(rl))
			rl--;
		t_last = t_dev0 + (wl + 1) * 1000000 / 48000;
		tail = (naref - 1 - rl) * 1000000 / 48000;
		sv->end_off = e->pos_us - ref_end;
		if (e->queued_us > 0 || t_last > e->t || e->t - t_last > 3 * PERIOD_US + tail + (realtime ? 20000 : 0) ||
		    llabs(sv->end_off) > 60000) {
			sv->end++;
			if (!quiet)
				failf("end: ENDED at %.3f s with %lld us queued, the last sound heard at %.3f s, the clock at %.3f s, "
				      "ffmpeg's end %.3f s", (double)e->t / 1e6, (long long)e->queued_us, (double)t_last / 1e6,
				      (double)e->pos_us / 1e6, (double)ref_end / 1e6);
		}
	} else if (ended_at < -1) {
		/* (the scenario did not run to the end) */
	}
	/* the length: where the container states the sound's end to the sample, in a run from the start to the end - and
	   ffmpeg's time line has no gap (its decode with the time stamps honoured is its plain decode: a lost page's gap
	   the stream fills by its own rules, astream.c) */
	if (exact_end && len_run && alen > 0 && snd_rate > 0 &&
	    llabs(naref - (snd_rate == MP_AUDIO_RATE ? alen : llround((double)alen * MP_AUDIO_RATE / snd_rate))) > 1) {
		sv->length_gap = 1;
	} else if (exact_end && len_run && alen > 0 && snd_rate > 0) {
		sv->length_checked = 1;
		if (!end_view_ok || ended_at < 0 || ended_at >= nrec) {
			sv->length++;
			if (!quiet)
				failf("length: no end to measure it at");
		} else
			sv->length += length_check("the title", alen, snd_rate, &end_view, &end_st, rec[ended_at].pos_us, quiet);
	}
}

/* ---- the scenarios ------------------------------------------------------------------------------------------------ */
static int64_t duration_us;
static int can_seek;

static int run_full(void)
{
	int s, k, paused_done = 0;
	const int64_t limit = (duration_us > 0 ? duration_us : 20000000) / PERIOD_US + 1200;
	const int64_t pause_at = duration_us > 0 ? duration_us * 2 / 5 : 3000000;
	int64_t frames = 0, last_cp = 0;

	new_segment(INT64_MIN, 0);
	s = run_until_landed(6000);
	if (s < 0)
		return -1;
	while (s != MP_PLAYER_ENDED && s != MP_PLAYER_FAILED && frames++ < limit) {
		const frec *l = nrec ? &rec[nrec - 1] : NULL;
		int cp = 0;

		if (l && l->clock == MP_CLK_AUDIO && l->t - last_cp >= (verbose ? 100000 : 400000) && l->pts > 1000000) {
			cp = 1;
			last_cp = l->t;
		}
		if (!paused_done && l && l->pts != INT64_MIN && l->pts >= pause_at && l->state == MP_PLAYER_PLAYING) {
			/* the pause: 40 frames standing */
			const int64_t pts0 = l->pts, c0 = l->aclock_us;
			int64_t cmax = 0, late;

			mp_player_pause(P, 1);
			late = pause_late_us(l);
			for (k = 0; k < 40; k++) {
				s = frame(0);
				if (s != MP_PLAYER_PAUSED)
					failf("pause: the state is %d while paused", s);
				if (rec[nrec - 1].pts != pts0)
					failf("pause: a new picture (%.3f s) while paused", (double)rec[nrec - 1].pts / 1e6);
				if (c0 != INT64_MIN && rec[nrec - 1].aclock_us != INT64_MIN && rec[nrec - 1].aclock_us - c0 > cmax)
					cmax = rec[nrec - 1].aclock_us - c0;
			}
			if (cmax > 25000 + late)
				failf("pause: the sound's clock went on by %lld us while paused (25 ms and the %lld us the pause was "
				      "asked after the display time of the frame before it)", (long long)cmax, (long long)late);
			pause_clock_max = cmax;
			pauses_checked++;
			mp_player_pause(P, 0);
			paused_done = 1;
			want_md5 = 1;
			last_cp = rec[nrec - 1].t;
			continue;
		}
		s = frame(cp);
		if (s < 0)
			return -1;
	}
	if (s != MP_PLAYER_ENDED && !(partial && s == MP_PLAYER_FAILED))
		failf("end: the state is %d after %lld frames, not ENDED", s, (long long)frames);
	/* the last picture shown is the reference's last */
	for (k = nrec - 1; k >= 0 && !rec[k].newpic; k--)
		;
	if (k >= 0 && !partial && ref_of(rec[k].pts) != nrefs - 1)
		failf("end: the last picture is %.3f s, the reference's last %.3f s", (double)rec[k].pts / 1e6,
		      (double)ref_pts(nrefs - 1) / 1e6);
	if (k >= 0 && rec[k].md5_ok < 0) {
		/* (the MD5 of the last picture: it is still the one on screen) */
	}
	if (!paused_done && !partial)
		failf("pause: never paused (the file ended before %.3f s)", (double)pause_at / 1e6);
	return 0;
}

/* the pictures fall behind on purpose: frames go on as soon as the sound is there (a decoder below real time);
   from the start to the end */
static int run_lag(void)
{
	int s;
	const int64_t limit = (duration_us > 0 ? duration_us : 20000000) / PERIOD_US + 3600;
	int64_t frames = 0, last_cp = 0;

	new_segment(INT64_MIN, 0);
	s = run_until_landed(6000);
	if (s < 0)
		return -1;
	while (s != MP_PLAYER_ENDED && s != MP_PLAYER_FAILED && frames++ < limit) {
		const frec *l = nrec ? &rec[nrec - 1] : NULL;
		int cp = 0;

		if (l && l->clock == MP_CLK_AUDIO && l->t - last_cp >= 400000) {
			cp = 1;
			last_cp = l->t;
		}
		s = frame(cp);
		if (s < 0)
			return -1;
	}
	if (s != MP_PLAYER_ENDED)
		failf("end: the state is %d after %lld frames, not ENDED", s, (long long)frames);
	return 0;
}

/* the late sound (the review's finding 2): see "late" at the top */
#define LATE_AT_US 2500000
static int run_late(void)
{
	int s, k, i, hit = 0;
	const int64_t limit = (duration_us > 0 ? duration_us : 20000000) / PERIOD_US + 1200;
	int64_t frames = 0, last_cp = 0;

	mp_player_test_hold(P, 0, 1);
	new_segment(INT64_MIN, 0);
	s = run_until_landed(6000);
	if (s < 0)
		return -1;
	while (s != MP_PLAYER_ENDED && s != MP_PLAYER_FAILED && rec[nrec - 1].pts < LATE_AT_US && frames++ < limit)
		s = frame(0);
	if (s < 0 || rec[nrec - 1].pts < LATE_AT_US) {
		failf("late: the picture did not reach %.3f s", LATE_AT_US / 1e6);
		return -1;
	}
	if (rec[nrec - 1].gate || rec[nrec - 1].clock != MP_CLK_SYSTEM)
		failf("late: the sound was let out before its time (its packets are held back)");
	/* the pictures held back: the system clock stands for the late picture */
	mp_player_test_hold(P, 1, 1);
	sound_only = 1;
	for (k = 0; k < 60 && s >= 0 && !rec[nrec - 1].sys_stand; k++)
		s = frame(0);
	if (s < 0 || !rec[nrec - 1].sys_stand) {
		failf("late: the system clock did not stand for the late picture");
		mp_player_test_hold(P, 0, 0);
		return -1;
	}
	/* the sound let out (it starts behind the clock): it must lead within 2 s */
	mp_player_test_hold(P, 1, 0);
	for (k = 0; k < 120 && s >= 0 && rec[nrec - 1].clock != MP_CLK_AUDIO; k++)
		s = frame(0);
	for (k = 0; k < 30 && s >= 0; k++)    /* (a moment of the sound leading while the pictures are held still) */
		s = frame(0);
	for (i = 1; i < nrec; i++)            /* the scenario came about: the sound took over a standing system clock */
		if (rec[i].clock == MP_CLK_AUDIO && rec[i - 1].clock == MP_CLK_SYSTEM && rec[i - 1].sys_stand)
			hit++;
	if (!hit)
		failf("late: the sound never took over while the system clock stood (the scenario did not come about)");
	/* the pictures again, on to the end */
	mp_player_test_hold(P, 0, 0);
	sound_only = 0;
	while (s >= 0 && s != MP_PLAYER_ENDED && s != MP_PLAYER_FAILED && frames++ < limit) {
		const frec *l = &rec[nrec - 1];
		int cp = 0;

		if (l->clock == MP_CLK_AUDIO && l->t - last_cp >= 400000) {
			cp = 1;
			last_cp = l->t;
		}
		s = frame(cp);
	}
	if (s != MP_PLAYER_ENDED)
		failf("end: the state is %d after %lld frames, not ENDED", s, (long long)frames);
	return s < 0 ? -1 : 0;
}

static uint32_t rng = 12345;

static uint32_t rnd(void)
{
	rng = rng * 1664525u + 1013904223u;
	return rng >> 8;
}

static int run_seeks(void)
{
	int i, s;
	const int64_t d = duration_us > 0 ? duration_us : ref_pts(nrefs - 1);

	new_segment(INT64_MIN, 0);
	if (run_until_landed(6000) < 0)
		return -1;
	run_frames(20, -1);
	if (!can_seek) {                      /* no index: a seek is ignored, playing goes on undisturbed */
		const int r0 = nrec;
		int k;

		mp_player_seek(P, d / 2, 0);
		mp_player_seek(P, 2000000, 1);
		s = run_frames(90, 60);
		for (k = r0; k < nrec; k++)
			if (rec[k].state == MP_PLAYER_SEEKING || rec[k].state == MP_PLAYER_OPENING) {
				failf("seek: a file without an index went to state %d", rec[k].state);
				break;
			}
		printf("  not seekable: the seeks were ignored, %d frames played on\n", nrec - r0);
		return s < 0 ? -1 : 0;
	}
	for (i = 0; i < 20; i++) {
		int64_t target;
		const int kind = i % 5;
		mp_player_status st;

		mp_player_status_get(P, &st);
		switch (i) {
		case 0: target = d / 2; break;
		case 5: target = 0; break;
		case 10: target = ref_pts(nrefs - 1) - 1000; break;                  /* (just before the last picture) */
		case 15: target = d + 5000000; break;                                 /* (clamped to the duration) */
		default: target = (int64_t)(rnd() % 1000) * d / 1000; break;
		}
		if (kind == 1) {                  /* relative, from where it is */
			const int64_t delta = (int64_t)(rnd() % 6000000) - 3000000;

			target = st.position_us + delta;
			if (target < 0)
				target = 0;
			if (target > d)
				target = d;
			mp_player_seek(P, delta, 1);
			/* (the engine computes the target from its position: the same as here unless it moved meanwhile) */
		} else if (kind == 3) {           /* a second seek before the first landed: only the second counts */
			mp_player_seek(P, (int64_t)(rnd() % 1000) * d / 1000, 0);
			run_frames(2, -1);
			mp_player_seek(P, target, 0);
		} else if (kind == 4) {           /* while paused: lands paused, goes on after */
			mp_player_pause(P, 1);
			run_frames(3, -1);
			mp_player_seek(P, target, 0);
		} else
			mp_player_seek(P, target, 0);
		if (target > d)
			target = d;
		new_segment(target, kind == 4);
		s = run_until_landed(6000);
		if (s < 0)
			return -1;
		if (kind == 4) {
			if (s != MP_PLAYER_PAUSED && s != MP_PLAYER_ENDED)
				failf("seek: a seek while paused landed in state %d, not PAUSED", s);
			run_frames(5, -1);
			mp_player_pause(P, 0);
		}
		if (s == MP_PLAYER_ENDED)
			continue;
		run_frames(40, 30);
	}
	return 0;
}

static int run_realtime(void)
{
	int s;

	new_segment(INT64_MIN, 0);
	if (run_until_landed(600) < 0)
		return -1;
	s = run_frames(240, 180);
	if (s == MP_PLAYER_PLAYING) {
		mp_player_pause(P, 1);
		run_frames(30, -1);
		mp_player_pause(P, 0);
		want_md5 = 1;
		run_frames(60, 50);
		mp_player_seek(P, duration_us / 3, 0);
		new_segment(duration_us / 3, 0);
		if (run_until_landed(600) < 0)
			return -1;
		run_frames(120, 100);
	}
	return 0;
}

/* ---- the sound-only scenarios (V0.0.2) ----------------------------------------------------------------------------- */
/* frames until the state leaves OPENING / SEEKING - given up after `max` frames and 120 s of real time both */
static int run_until_settled(int max)
{
	const int64_t r0 = (int64_t)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000;
	int k, s = 0;

	for (k = 0;; k++) {
		if (k >= max) {
			if ((int64_t)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000 - r0 > 120000000)
				break;
			real_sleep_us(1000);
		}
		s = frame(0);
		if (s < 0)
			return -1;
		if (s != MP_PLAYER_OPENING && s != MP_PLAYER_SEEKING)
			return s;
	}
	failf("landing: still opening / seeking after %d frames and 120 s", k);
	return -1;
}

/* n frames, a heard check every 12 (200 ms); stops at the end */
static int run_frames_cp(int n)
{
	int k, s = 0;

	for (k = 0; k < n; k++) {
		s = frame(k % 12 == 6);
		if (s < 0 || s == MP_PLAYER_FAILED || s == MP_PLAYER_ENDED)
			return s;
	}
	return s;
}

/* the pause: 40 frames standing (the clock moves at most 25 ms: a block's fade and the latency), then on - the
   clock goes on from where it stood */
static void snd_pause(int frames)
{
	const frec *l = &rec[nrec - 1];
	const int64_t c0 = l->aclock_us;
	int64_t cmax = 0, late;
	int k, s = 0;

	mp_player_pause(P, 1);
	late = pause_late_us(l);
	for (k = 0; k < frames; k++) {
		s = frame(0);
		if (s != MP_PLAYER_PAUSED)
			failf("pause: the state is %d while paused", s);
		if (c0 != INT64_MIN && rec[nrec - 1].aclock_us != INT64_MIN && llabs(rec[nrec - 1].aclock_us - c0) > cmax)
			cmax = llabs(rec[nrec - 1].aclock_us - c0);
		/* (from the 4th frame on the position stands: the blocks the device had filled ahead and the block that fades
		   out are heard first - up to 3 blocks and the fade, 21 ms) */
		if (rec[nrec - 1].pos_us != rec[nrec - 2].pos_us && k > 2)
			failf("pause: the position moved while paused (%.6f -> %.6f s)", (double)rec[nrec - 2].pos_us / 1e6,
			      (double)rec[nrec - 1].pos_us / 1e6);
	}
	if (cmax > 25000 + late)
		failf("pause: the sound's clock went on by %lld us while paused (25 ms and the %lld us the pause was asked "
		      "after the display time of the frame before it)", (long long)cmax, (long long)late);
	pause_clock_max = cmax;
	pauses_checked++;
	mp_player_pause(P, 0);
	for (k = 0; k < 30; k++) {            /* the clock goes on from where it stood */
		s = frame(0);
		if (s < 0 || s == MP_PLAYER_ENDED)
			return;
		if (playing_rec(&rec[nrec - 1])) {
			const int64_t d = rec[nrec - 1].aclock_us - (rec[nrec - 1 - (k + 1)].aclock_us);

			if (d < -1000 || d > 2 * PERIOD_US + 25000)
				failf("pause: after it the sound goes on at %.6f s, it stood at %.6f s", (double)rec[nrec - 1].aclock_us / 1e6,
				      (double)rec[nrec - 1 - (k + 1)].aclock_us / 1e6);
			return;
		}
	}
	failf("pause: no sound 30 frames after the pause ended");
}

/* a seek in a sound-only run: asked, a new segment, the sound held back while the reader works and 3 frames more
   (so that the WAV has the silence before the new sound the landing check looks for - the device fills blocks only as
   the virtual clock goes on), then let out; frames until it has landed. Returns the state. */
static int snd_seek(int64_t us, int relative, int paused, int64_t *target_out)
{
	mp_player_status st;
	int64_t target;
	int k, s;

	mp_player_status_get(P, &st);
	target = relative ? st.position_us + us : us;
	if (target < 0)
		target = 0;
	if (duration_us > 0 && target > duration_us)
		target = duration_us;
	mp_player_test_hold(P, 0, 1);
	mp_player_seek(P, us, relative);
	new_segment(target, paused);
	for (k = 0; k < 3; k++)
		if ((s = frame(0)) < 0)
			break;
	mp_player_test_hold(P, 0, 0);
	s = run_until_settled(6000);
	if (target_out)
		*target_out = target;
	return s;
}

static int run_sound(void)
{
	int s, paused_done = 0;
	const int64_t limit = (duration_us > 0 ? duration_us : 20000000) / PERIOD_US + 1200;
	const int64_t pause_at = duration_us > 0 ? duration_us * 2 / 5 : 3000000;
	int64_t frames = 0, last_cp = 0;

	new_segment(INT64_MIN, 0);
	s = run_until_settled(6000);
	if (s < 0)
		return -1;
	while (s != MP_PLAYER_ENDED && s != MP_PLAYER_FAILED && frames++ < limit) {
		const frec *l = &rec[nrec - 1];
		int cp = 0;

		if (playing_rec(l) && l->t - last_cp >= (verbose ? 100000 : 200000)) {
			cp = 1;
			last_cp = l->t;
		}
		if (!paused_done && playing_rec(l) && l->aclock_us >= pause_at && duration_us >= 1000000) {
			snd_pause(40);
			paused_done = 1;
			s = rec[nrec - 1].state;
			continue;
		}
		s = frame(cp);
		if (s < 0)
			return -1;
	}
	if (s != MP_PLAYER_ENDED)
		failf("end: the state is %d after %lld frames, not ENDED", s, (long long)frames);
	else {
		int k;

		for (k = nrec - 1; k > 0 && rec[k - 1].state == MP_PLAYER_ENDED; k--)
			;
		ended_at = k;
	}
	if (!paused_done && duration_us >= 1000000)
		failf("pause: never paused (the sound ended before %.3f s)", (double)pause_at / 1e6);
	return 0;
}

static int run_sndseeks(void)
{
	int i, s;
	const int64_t d = duration_us > 0 ? duration_us : aref_start_us + naref * 1000000 / 48000;

	new_segment(INT64_MIN, 0);
	if (run_until_settled(6000) < 0)
		return -1;
	run_frames_cp(30);
	if (!can_seek) {                      /* no index: a seek is ignored, playing goes on undisturbed */
		const int r0 = nrec;
		int k;

		mp_player_seek(P, d / 2, 0);
		mp_player_seek(P, 2000000, 1);
		s = run_frames_cp(90);
		for (k = r0; k < nrec; k++)
			if (rec[k].state == MP_PLAYER_SEEKING || rec[k].state == MP_PLAYER_OPENING) {
				failf("seek: a file without an index went to state %d", rec[k].state);
				break;
			}
		printf("  not seekable: the seeks were ignored, %d frames played on\n", nrec - r0);
		return s < 0 ? -1 : 0;
	}
	for (i = 0; i < 10; i++) {
		int64_t target = 0, us;
		const int kind = i % 5;

		switch (i) {
		case 0: us = d / 2; break;
		case 5: us = 0; break;
		case 8: us = d > 600000 ? d - 500000 : d / 2; break;   /* (just before the end: the end comes) */
		case 9: us = d + 5000000; break;                        /* (past the end: clamped, ENDED) */
		default: us = (int64_t)(rnd() % 900) * d / 1000; break;
		}
		if (kind == 1) {                  /* relative, from where it is */
			us = (int64_t)(rnd() % 6000000) - 3000000;
			s = snd_seek(us, 1, 0, &target);
		} else if (kind == 3) {           /* a second seek before the first landed: only the second counts */
			mp_player_test_hold(P, 0, 1);
			mp_player_seek(P, (int64_t)(rnd() % 1000) * d / 1000, 0);
			frame(0);
			frame(0);
			s = snd_seek(us, 0, 0, &target);
		} else if (kind == 4) {           /* while paused: lands paused, goes on after */
			mp_player_pause(P, 1);
			frame(0);
			frame(0);
			frame(0);
			s = snd_seek(us, 0, 1, &target);
			if (s != MP_PLAYER_PAUSED && s != MP_PLAYER_ENDED)
				failf("seek: a seek while paused landed in state %d, not PAUSED", s);
			if (s >= 0) {
				int k;

				for (k = 0; k < 5; k++)
					s = frame(0);
				if (s == MP_PLAYER_PAUSED && rec[nrec - 1].pos_us != target)
					failf("seek: paused at the target %.6f s the position is %.6f s", (double)target / 1e6,
					      (double)rec[nrec - 1].pos_us / 1e6);
			}
			mp_player_pause(P, 0);
		} else
			s = snd_seek(us, 0, 0, &target);
		if (s < 0)
			return -1;
		if (segs[nsegs - 1].expect_end && s != MP_PLAYER_ENDED) {   /* (the sound's last few ms, then ENDED) */
			int k;

			for (k = 0; k < 30 && s >= 0 && s != MP_PLAYER_ENDED; k++)
				s = frame(0);
		}
		if (segs[nsegs - 1].expect_end != (s == MP_PLAYER_ENDED) && kind != 4)
			failf("seek: to %.3f s: %s", (double)target / 1e6, s == MP_PLAYER_ENDED ? "ENDED before the sound's end" :
			      "not ENDED at the sound's end");
		if (s == MP_PLAYER_ENDED)
			continue;
		run_frames_cp(48);
	}
	return 0;
}

static int run_sndreal(void)
{
	int s;

	new_segment(INT64_MIN, 0);
	if (run_until_settled(600) < 0)
		return -1;
	s = run_frames_cp(240);
	if (s == MP_PLAYER_PLAYING) {
		snd_pause(30);
		s = run_frames_cp(60);
	}
	if (s == MP_PLAYER_PLAYING && can_seek) {
		s = snd_seek(duration_us / 3, 0, 0, NULL);
		if (s >= 0 && s != MP_PLAYER_ENDED)
			s = run_frames_cp(120);
	}
	return s < 0 ? -1 : 0;
}

/* ---- main ---------------------------------------------------------------------------------------------------------- */
static const char *base_name(const char *p)
{
	const char *s = strrchr(p, '/');

	return s ? s + 1 : p;
}

/* ffmpeg's two channels around the file's time ft (100 ms) differ: their correlation below 0.5 */
static int lr_differ(int64_t ft)
{
	const int64_t r0 = ridx(ft);
	double sxy = 0, sxx = 0, syy = 0;
	int j;

	if (r0 < 0 || r0 + 4800 > naref)
		return 0;
	for (j = 0; j < 4800; j++) {
		const double x = aref[2 * (r0 + j)], y = aref[2 * (r0 + j) + 1];

		sxy += x * y;
		sxx += x * x;
		syy += y * y;
	}
	return sxx > 0 && syy > 0 && sxy / sqrt(sxx * syy) < 0.5;
}

/* the sound-only verdicts after a run, the negative control on planted faults, the result line's figures */
static void sound_tail(const char *wavpath, int negative, sverdict *sv)
{
	if (naref <= 0 || load_wav(wavpath) != 0) {
		failf("heard: no WAV %s or no reference sound", wavpath);
		memset(sv, 0, sizeof(*sv));
		return;
	}
	check_sound(sv, 0);
	if (duration_us >= 1000000) {         /* (a shorter sound: too short for 100 ms windows and a 40 ms lag each side) */
		const int want = !strcmp(getenv("PLAYTEST_MODE") ? getenv("PLAYTEST_MODE") : "", "sound") && duration_us >= 2000000 ? 3 : 1;

		if (sv->heard_checked < want || sv->heard_checked * 2 < sv->heard_tried)
			failf("heard: only %d of %d sound checks were conclusive (%d wanted, and half)", sv->heard_checked,
			      sv->heard_tried, want);
		if (!realtime && sv->windows < 10)
			failf("equal: only %d windows of the sound compared with ffmpeg's", sv->windows);
	}
	if (sv->stretches < 1)
		failf("clock: no stretch of playing");
	if (!negative || failures)
		return;
	{
		int caught = 0, planted = 0, j, a = -1, b = -1, i;
		sverdict nv;

		for (i = 0; i < nrec;) {          /* the longest stretch */
			int s0;

			if (!playing_rec(&rec[i])) {
				i++;
				continue;
			}
			s0 = i;
			while (i + 1 < nrec && playing_rec(&rec[i + 1]) && rec[i + 1].seg == rec[s0].seg)
				i++;
			if (a < 0 || i - s0 > b - a) {
				a = s0;
				b = i;
			}
			i++;
		}
		if (a >= 0 && b - a >= 40) {
			const int mid = (a + b) / 2;
			float keep[2 * 2400];
			const int64_t w = widx(rec[mid].t);

			planted++;                    /* the sound 6.5 ms late (Opus's pre-skip forgotten) */
			for (j = 0; j < nrec; j++)
				if (rec[j].aclock_us != INT64_MIN)
					rec[j].aclock_us -= 6500;
			check_sound(&nv, 1);
			caught += nv.heard_bad > 0;
			printf("  planted: the sound 6.5 ms late - %s\n", nv.heard_bad > 0 ? "caught" : "MISSED");
			for (j = 0; j < nrec; j++)
				if (rec[j].aclock_us != INT64_MIN)
					rec[j].aclock_us += 6500;
			if (w > 0 && w + 2400 < nwav) {
				planted++;                /* a gap of 50 ms in the sound heard */
				memcpy(keep, wav + 2 * w, sizeof(keep));
				memset(wav + 2 * w, 0, sizeof(keep));
				check_sound(&nv, 1);
				caught += nv.windows_bad > 0;
				printf("  planted: 50 ms of the sound missing%s - %s\n", eq_low(a) ? " (a stretch after a seek: the band "
				       "below 2.4 kHz compared)" : "", nv.windows_bad > 0 ? "caught" : "MISSED");
				memcpy(wav + 2 * w, keep, sizeof(keep));
			}
			if (w > 0 && w + 2400 < nwav && lr_differ(rec[mid].aclock_us)) {
				planted++;                /* the two channels swapped for 50 ms (where ffmpeg's differ) */
				for (j = 0; j < 2400; j++) {
					const float x = wav[2 * (w + j)];

					wav[2 * (w + j)] = wav[2 * (w + j) + 1];
					wav[2 * (w + j) + 1] = x;
				}
				check_sound(&nv, 1);
				caught += nv.windows_bad > 0;
				printf("  planted: the channels swapped for 50 ms%s - %s\n", eq_low(a) ? " (below 2.4 kHz)" : "",
				       nv.windows_bad > 0 ? "caught" : "MISSED");
				for (j = 0; j < 2400; j++) {
					const float x = wav[2 * (w + j)];

					wav[2 * (w + j)] = wav[2 * (w + j) + 1];
					wav[2 * (w + j) + 1] = x;
				}
			}
			planted++;                    /* the clock jumps 30 ms in a stretch */
			for (j = mid; j <= b; j++)
				rec[j].aclock_us += 30000;
			check_sound(&nv, 1);
			caught += nv.clock > 0;
			printf("  planted: the clock jumping 30 ms - %s\n", nv.clock > 0 ? "caught" : "MISSED");
			for (j = mid; j <= b; j++)
				rec[j].aclock_us -= 30000;
			planted++;                    /* a picture handed out */
			rec[mid].picture = 1;
			check_sound(&nv, 1);
			caught += nv.pictures > 0;
			printf("  planted: a picture handed out - %s\n", nv.pictures > 0 ? "caught" : "MISSED");
			rec[mid].picture = 0;
			planted++;                    /* the status not sound only */
			rec[mid].status_bad = SB_SOUND_ONLY;
			check_sound(&nv, 1);
			caught += nv.status > 0;
			printf("  planted: sound_only 0 in a frame - %s\n", nv.status > 0 ? "caught" : "MISSED");
			rec[mid].status_bad = 0;
		}
		{                                 /* the first sound 21 ms after the start's (AAC's first frame lost) */
			int s0 = -1, s1;

			for (j = 0; j < nrec && s0 < 0; j++)
				if (playing_rec(&rec[j]))
					s0 = j;
			if (s0 >= 0) {
				for (s1 = s0; s1 + 1 < nrec && playing_rec(&rec[s1 + 1]) && rec[s1 + 1].seg == rec[s0].seg; s1++)
					;
				planted++;
				for (j = s0; j <= s1; j++)
					rec[j].aclock_us += 21000;
				check_sound(&nv, 1);
				caught += nv.landing > 0;
				printf("  planted: the first sound 21 ms late - %s\n", nv.landing > 0 ? "caught" : "MISSED");
				for (j = s0; j <= s1; j++)
					rec[j].aclock_us -= 21000;
			}
		}
		if (ended_at >= 6) {
			planted++;                    /* ENDED 6 frames early */
			ended_at -= 6;
			check_sound(&nv, 1);
			caught += nv.end > 0;
			printf("  planted: ENDED 6 frames before the last sound - %s\n", nv.end > 0 ? "caught" : "MISSED");
			ended_at += 6;
		}
		if (sv->length_checked && !sv->length) {   /* the length, to the sample */
			const mp_player_test_view kv = end_view;
			const mp_astream_stats ks = end_st;
			const int64_t kp = rec[ended_at].pos_us, sample = (int64_t)ceil(1e6 / snd_rate);

			planted++;                    /* a frame more: written, taken, handed out, the clock a sample later */
			end_view.audio_written++;
			end_st.frames_in++;
			end_st.frames_out++;
			rec[ended_at].pos_us += sample;
			check_sound(&nv, 1);
			caught += nv.length > 0;
			printf("  planted: a frame more at the end - %s\n", nv.length > 0 ? "caught" : "MISSED");
			end_view = kv;
			end_st = ks;
			rec[ended_at].pos_us = kp;
			planted++;                    /* a frame less written */
			end_view.audio_written--;
			check_sound(&nv, 1);
			caught += nv.length > 0;
			printf("  planted: a frame less written - %s\n", nv.length > 0 ? "caught" : "MISSED");
			end_view = kv;
			planted++;                    /* a frame fewer handed to the device */
			end_st.frames_out--;
			check_sound(&nv, 1);
			caught += nv.length > 0;
			printf("  planted: a frame fewer handed to the device - %s\n", nv.length > 0 ? "caught" : "MISSED");
			end_st = ks;
			planted++;                    /* the clock at the end a sample later */
			rec[ended_at].pos_us += sample;
			check_sound(&nv, 1);
			caught += nv.length > 0;
			printf("  planted: the clock at the end a sample (%lld us) later - %s\n", (long long)sample,
			       nv.length > 0 ? "caught" : "MISSED");
			rec[ended_at].pos_us = kp;
		}
		if (have_tags) {
			char keep[128];

			planted++;                    /* a wrong title */
			memcpy(keep, got_tag[0], sizeof(keep));
			snprintf(got_tag[0], sizeof(got_tag[0]), "%s?", keep);
			caught += tags_check(got_tag, 1) > 0;
			printf("  planted: a wrong title - %s\n", strcmp(got_tag[0], keep) && tags_check(got_tag, 1) ? "caught" :
			       "MISSED");
			memcpy(got_tag[0], keep, sizeof(keep));
		}
		check_sound(&nv, 1);
		if (nv.status || nv.pictures || nv.states || nv.clock || nv.position || nv.landing || nv.end || nv.heard_bad ||
		    nv.windows_bad || nv.length || tags_check(got_tag, 1))
			failf("negative: the record did not come back as it was");
		printf("  negative control: %d of %d planted faults caught\n", caught, planted);
		if (caught != planted || planted < 7)
			failf("negative: %d of %d planted faults caught", caught, planted);
	}
}

/* ---- the queue: two titles one after the other (the UI's music player) ------------------------------------------- */
typedef struct {
	const char *name;
	int rate;                             /* the sound's (its .sound) */
	int64_t alen;                         /* ffmpeg's decode: frames at that rate (its .alen) */
	const float *ref;                     /* ffmpeg's decode, 48 kHz stereo (its .aref) */
	int64_t nref;
	int ended;                            /* ENDED reached */
	int64_t pos_end;                      /* the status position then */
	mp_player_test_view v;                /* the player's view then (before its close) */
	mp_astream_stats st;                  /* its stream's counters then */
	int64_t w_lo, w_hi;                   /* its part of the WAV: [w_lo, w_hi), w_hi -1: to the WAV's end */
	int64_t heard_first, heard_last;      /* (the check) its first and last sample heard in the WAV, -1 if none */
} qtitle;

static qtitle qt[2];

static int snd_rate_of(const char *dir, const char *name)
{
	char path[2048], codec[64];
	int rate = 0;
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s.sound", dir, name);
	if (!(f = fopen(path, "r")))
		return 0;
	if (fscanf(f, "%63s %d", codec, &rate) != 2)
		rate = 0;
	fclose(f);
	return rate;
}

/* the open title (P) from its start to its end: the frames until ENDED; its view and stream counters then */
static int queue_play(qtitle *q)
{
	int64_t frames = 0;
	int s;

	new_segment(INT64_MIN, 0);
	s = run_until_settled(6000);
	while (s >= 0 && s != MP_PLAYER_ENDED && s != MP_PLAYER_FAILED && frames++ < 60000000 / PERIOD_US)
		s = frame(0);
	q->ended = s == MP_PLAYER_ENDED;
	q->pos_end = nrec > 0 ? rec[nrec - 1].pos_us : INT64_MIN;
	mp_player_test_view_get(P, mp_time_us(), &q->v);
	if (q->v.stream)
		mp_astream_stats_get(q->v.stream, &q->st);
	return s;
}

/* A (open in P) to its end, closed; B opened and played to its end (left open: main closes it) */
static int run_queue(const char *next, const char *refdir)
{
	char err[256];
	int s;

	s = queue_play(&qt[0]);
	if (s < 0)
		return -1;
	if (!qt[0].ended)
		failf("queue: A (%s) did not end (state %d)", qt[0].name, s);
	qt[0].w_lo = 0;
	mp_player_close(P);
	/* (every sample of A was heard by now - ENDED; B's first is mixed once its stream is let out after its open, into
	   a block that plays later) */
	qt[0].w_hi = qt[1].w_lo = widx(mp_time_us());
	qt[1].w_hi = -1;
	P = mp_player_open(next, err, (int)sizeof(err));
	if (!P) {
		failf("queue: mp_player_open(%s): %s", next, err);
		return -1;
	}
	s = queue_play(&qt[1]);
	if (s < 0)
		return -1;
	if (!qt[1].ended)
		failf("queue: B (%s) did not end (state %d)", qt[1].name, s);
	(void)refdir;
	return 0;
}

static int ref_zero_of(const float *r, int64_t n, int64_t i)
{
	return i < 0 || i >= n || (r[2 * i] == 0.0f && r[2 * i + 1] == 0.0f);
}

/* the normalised correlation of n frames of the WAV from w and of a reference from r (both channels) */
static double corr_at(int64_t w, const float *ref, int64_t r, int n)
{
	double sxy = 0, sxx = 0, syy = 0;
	int j, c;

	for (j = 0; j < n; j++)
		for (c = 0; c < 2; c++) {
			const double x = wav[2 * (w + j) + c], y = ref[2 * (r + j) + c];

			sxy += x * y;
			sxx += x * x;
			syy += y * y;
		}
	return sxx > 0 && syy > 0 ? sxy / sqrt(sxx * syy) : 0.0;
}

/* a title's sound in its part of the WAV: from its first sample heard to its last as long as ffmpeg's decode from
   its first sample that is not silent to its last; its first and last 20 ms (after the stream's fade-in block, 256
   frames) equal to ffmpeg's there. 0 or 1 fault */
static int queue_heard(qtitle *q, const char *what, int quiet)
{
	const int64_t hi = q->w_hi < 0 || q->w_hi > nwav ? nwav : q->w_hi;
	const int win = 960, fade = 256;
	int64_t wf, wl, rf, rl;
	double c0 = 0, c1 = 0;

	q->heard_first = q->heard_last = -1;
	for (wf = q->w_lo; wf < hi && wav_zero(wf); wf++)
		;
	for (wl = hi - 1; wl >= wf && wav_zero(wl); wl--)
		;
	for (rf = 0; rf < q->nref && ref_zero_of(q->ref, q->nref, rf); rf++)
		;
	for (rl = q->nref - 1; rl >= rf && ref_zero_of(q->ref, q->nref, rl); rl--)
		;
	if (wf >= hi || rf >= q->nref) {
		if (!quiet)
			failf("queue: %s: %s", what, wf >= hi ? "nothing heard" : "ffmpeg's decode is silent");
		return 1;
	}
	q->heard_first = wf;
	q->heard_last = wl;
	if (wl - wf != rl - rf) {
		if (!quiet)
			failf("queue: %s: heard %lld frames from its first sound to its last, ffmpeg's %lld (%+lld)", what,
			      (long long)(wl - wf + 1), (long long)(rl - rf + 1), (long long)((wl - wf) - (rl - rf)));
		return 1;
	}
	if (rl - rf + 1 >= fade + 2 * win) {
		c0 = corr_at(wf + fade, q->ref, rf + fade, win);
		c1 = corr_at(wl + 1 - win, q->ref, rl + 1 - win, win);
	}
	if (c0 < 0.9 || c1 < 0.9) {
		if (!quiet)
			failf("queue: %s: its first / last 20 ms heard against ffmpeg's: correlation %.3f / %.3f", what, c0, c1);
		return 1;
	}
	return 0;
}

/* the queue's checks: every frame sound only, each title's length (written, taken, handed out, the clock at its end)
   and its sound heard ffmpeg's decode to the sample. The faults (told unless quiet) */
static int queue_check(int quiet)
{
	int bad = 0, i, k;

	for (i = 0; i < nrec; i++)
		if (rec[i].status_bad || rec[i].picture || rec[i].state == MP_PLAYER_FAILED) {
			bad++;
			if (!quiet)
				failf("queue: at %.3f s the status is not sound only (%#x), a picture handed out or FAILED",
				      (double)rec[i].t / 1e6, (unsigned)rec[i].status_bad);
			break;
		}
	for (k = 0; k < 2; k++) {
		qtitle *q = &qt[k];
		char what[300];

		snprintf(what, sizeof(what), "%s (%s)", k ? "B" : "A", q->name);
		if (!q->ended || q->alen <= 0 || q->rate <= 0 || !q->ref) {
			bad++;
			if (!quiet)
				failf("queue: %s: %s", what, !q->ended ? "no end" : "no reference (refs.sh's .alen / .sound / .aref)");
			continue;
		}
		if (q->rate == MP_AUDIO_RATE && q->nref != q->alen) {
			bad++;                        /* (the sample-exact comparison needs ffmpeg's plain decode) */
			if (!quiet)
				failf("queue: %s: ffmpeg's reference sound has %lld frames, its plain decode %lld", what,
				      (long long)q->nref, (long long)q->alen);
			continue;
		}
		bad += length_check(what, q->alen, q->rate, &q->v, &q->st, q->pos_end, quiet);
		bad += queue_heard(q, what, quiet);
	}
	return bad;
}

static void queue_tail(const char *wavpath, int negative)
{
	int caught = 0, planted = 0;

	if (load_wav(wavpath) != 0) {
		failf("queue: no WAV %s", wavpath);
		return;
	}
	if (queue_check(0) || !negative)
		return;
	{
		const qtitle k0 = qt[0], k1 = qt[1];

		planted++;                        /* A: a frame more written (a packet played past its duration) */
		qt[0].v.audio_written++;
		caught += queue_check(1) > 0;
		printf("  planted: a frame more written for A - %s\n", queue_check(1) > 0 ? "caught" : "MISSED");
		qt[0] = k0;
		planted++;                        /* B: a frame fewer handed to the device */
		qt[1].st.frames_out--;
		caught += queue_check(1) > 0;
		printf("  planted: a frame fewer of B handed to the device - %s\n", queue_check(1) > 0 ? "caught" : "MISSED");
		qt[1] = k1;
		if (k1.heard_last >= 0 && k1.heard_last + 1 < nwav) {
			const int64_t j = k1.heard_last + 1;
			const float l = wav[2 * j], r = wav[2 * j + 1];

			planted++;                    /* B: a sample more heard after its last (a padding sample) */
			wav[2 * j] = wav[2 * (j - 1)];
			wav[2 * j + 1] = wav[2 * (j - 1) + 1];
			caught += queue_check(1) > 0;
			printf("  planted: a sample of B heard after its last - %s\n", queue_check(1) > 0 ? "caught" : "MISSED");
			wav[2 * j] = l;
			wav[2 * j + 1] = r;
			qt[1] = k1;
		}
		planted++;                        /* A: the clock at its end a sample later */
		qt[0].pos_end += (int64_t)ceil(1e6 / (k0.rate > 0 ? k0.rate : MP_AUDIO_RATE));
		caught += queue_check(1) > 0;
		printf("  planted: A's clock at its end a sample later - %s\n", queue_check(1) > 0 ? "caught" : "MISSED");
		qt[0] = k0;
		if (queue_check(1))
			failf("negative: the record did not come back as it was");
		printf("  negative control: %d of %d planted faults caught\n", caught, planted);
		if (caught != planted || planted < 4)
			failf("negative: %d of %d planted faults caught", caught, planted);
	}
}

int main(int argc, char **argv)
{
	const char *media, *refdir, *outdir, *mode, *name, *next = NULL;
	char wavpath[2048], logpath[2048], err[256];
	int negative = 0, queuemode;
	verdict vd;
	heard_v hv;
	sverdict sv;
	mp_demux *dmx;
	int rc = 0, i, best;

	if (argc < 5) {
		fprintf(stderr, "usage: play_test MEDIUM REFS OUT full|seeks|realtime|lag|late|refuse|sound|sndseeks|sndreal "
		        "[--negative]\n       play_test MEDIUM REFS OUT queue NEXT [--negative]\n");
		return 2;
	}
	media = argv[1];
	refdir = argv[2];
	outdir = argv[3];
	mode = argv[4];
	name = base_name(media);
	for (i = 5; i < argc; i++) {
		if (!strcmp(argv[i], "--negative"))
			negative = 1;
		else if (!next)
			next = argv[i];
	}
	queuemode = !strcmp(mode, "queue");
	if (queuemode && !next) {
		fprintf(stderr, "play_test: queue needs the next title\n");
		return 2;
	}
	verbose = getenv("PLAYTEST_VERBOSE") && !strcmp(getenv("PLAYTEST_VERBOSE"), "1");
	rec = calloc(MAXREC, sizeof(*rec));
	sndmode = !strcmp(mode, "sound") || !strcmp(mode, "sndseeks") || !strcmp(mode, "sndreal") || queuemode;
	len_run = !strcmp(mode, "sound");
	realtime = !strcmp(mode, "realtime") || !strcmp(mode, "sndreal");
	lagmode = !strcmp(mode, "lag");
	latemode = !strcmp(mode, "late");
	sound_only = lagmode;
	setenv("PLAYTEST_MODE", mode, 1);
	snprintf(wavpath, sizeof(wavpath), "%s/%s.%s.wav", outdir, name, mode);
	snprintf(logpath, sizeof(logpath), "%s/%s.%s.log", outdir, name, mode);
	setenv("MP_SIM_WAV", wavpath, 1);
	setenv("MP_SIM_LOG", logpath, 1);
	setenv("MP_SIM_VOLUMES", "", 1);
	if (realtime)
		setenv("MP_SIM_REALTIME", "1", 1);
	else
		unsetenv("MP_SIM_REALTIME");
	ui_thread = pthread_self();
	if (mp_sim_init(argc, argv) != 0) {
		printf("PLAYTEST %s %s FAIL: the simulator did not start\n", name, mode);
		return 1;
	}

	if (!strcmp(mode, "refuse")) {       /* (with the sound device: a refusal must not come from a missing device) */
		mp_probe_info info;
		mp_player *p;

		err[0] = 0;
		mp_demux_probe(media, &info);
		if (mp_audio_init() != 0) {
			printf("PLAYTEST %s refuse FAIL: no sound device\n", name);
			mp_sim_finish("FAILED", 1);
			return 1;
		}
		p = mp_player_open(media, err, (int)sizeof(err));
		if (p) {
			mp_player_close(p);
			printf("PLAYTEST %s refuse FAIL: mp_player_open took a file the probe calls unplayable (%s)\n", name,
			       info.reason);
			rc = 1;
		} else if (!err[0] || (info.reason[0] && strcmp(err, info.reason))) {
			printf("PLAYTEST %s refuse FAIL: the reason \"%s\", the probe's \"%s\"\n", name, err, info.reason);
			rc = 1;
		} else
			printf("PLAYTEST %s refuse OK: \"%s\"\n", name, err);
		mp_audio_shutdown();
		mp_sim_finish(rc ? "FAILED" : "OK", rc);
		return rc;
	}

	if (load_refs(refdir, name) != 0) {
		printf("PLAYTEST %s %s FAIL: no reference in %s (refs.sh)\n", name, mode, refdir);
		mp_sim_finish("FAILED", 1);
		return 1;
	}
	dmx = mp_demux_open(media, err, (int)sizeof(err));
	if (!dmx) {
		printf("PLAYTEST %s %s FAIL: the demuxer: %s\n", name, mode, err);
		mp_sim_finish("FAILED", 1);
		return 1;
	}
	best = mp_demux_best(dmx, MP_TRACK_VIDEO);
	if (best >= 0) {
		const mp_track *vt = mp_demux_track(dmx, best);

		fps_num = vt->fps_num > 0 ? vt->fps_num : 30000;
		fps_den = vt->fps_num > 0 ? vt->fps_den : 1001;
	} else {
		fps_num = 30000;
		fps_den = 1001;
	}
	duration_us = mp_demux_duration_us(dmx);
	can_seek = mp_demux_can_seek(dmx);
	exact_end = sndmode && !strcmp(mp_demux_format(dmx), "Ogg");
	if (duration_us <= 0 && nrefs)
		duration_us = ref_pts(nrefs - 1) + ref_dur(nrefs - 1);
	if (duration_us <= 0 && sndmode && naref)
		duration_us = aref_start_us + naref * 1000000 / 48000;
	mp_demux_close(dmx);
	if (sndmode && snd_rate > 0 && snd_rate != MP_AUDIO_RATE) {   /* the resampler's run-in (astream.c) */
		mp_rs *rs = mp_rs_new(snd_rate, 2);

		if (rs) {
			rs_delay_us = (int64_t)llround(mp_rs_delay_in(rs) * 1e6 / snd_rate);
			mp_rs_free(rs);
		}
	}

	t_dev0 = mp_time_us() + mp_audio_device_latency_us();   /* (audio_out.c: block 0 plays at open + its lead) */
	if (mp_audio_init() != 0) {
		printf("PLAYTEST %s %s FAIL: no sound device\n", name, mode);
		mp_sim_finish("FAILED", 1);
		return 1;
	}
	P = mp_player_open(media, err, (int)sizeof(err));
	if (!P) {
		printf("PLAYTEST %s %s FAIL: mp_player_open: %s\n", name, mode, err);
		mp_audio_shutdown();
		mp_sim_finish("FAILED", 1);
		return 1;
	}
	if (!strcmp(mode, "full"))
		rc = run_full();
	else if (!strcmp(mode, "seeks"))
		rc = run_seeks();
	else if (lagmode)
		rc = run_lag();
	else if (latemode)
		rc = run_late();
	else if (!strcmp(mode, "sound"))
		rc = run_sound();
	else if (!strcmp(mode, "sndseeks"))
		rc = run_sndseeks();
	else if (!strcmp(mode, "sndreal"))
		rc = run_sndreal();
	else if (queuemode) {
		qt[0].name = name;
		qt[0].rate = snd_rate;
		qt[0].alen = alen;
		qt[0].ref = aref;
		qt[0].nref = naref;
		qt[1].name = base_name(next);
		qt[1].rate = snd_rate_of(refdir, qt[1].name);
		qt[1].alen = read_alen(refdir, qt[1].name);
		qt[1].ref = read_aref(refdir, qt[1].name, &qt[1].nref);
		rc = run_queue(next, refdir);
	} else
		rc = run_realtime();
	{
		mp_player_test_view v;

		mp_player_test_view_get(P, mp_time_us(), &v);
		if (!sndmode && !v.mem_registered && !partial)
			failf("memory: the decoder's pictures were never registered with the renderer");
		end_view = v;                     /* (the length: the counters at the end, before the close) */
		if (v.stream)
			mp_astream_stats_get(v.stream, &end_st);
		end_view_ok = 1;
	}
	mp_player_close(P);
	mp_audio_shutdown();
	if (reg_wrong_thread)
		failf("memory: %d renderer calls from another thread than the UI's", reg_wrong_thread);
	if (reg_live != 0)
		failf("memory: %d registrations not undone at close", reg_live);
	if (sndmode && reg_calls)
		failf("memory: %d registrations with the renderer - sound only has no picture memory", reg_calls);
	(void)rc;

	{                                     /* the record, for a look afterwards */
		char fp[2100];
		FILE *ff;

		snprintf(fp, sizeof(fp), "%s/%s.%s.frames", outdir, name, mode);
		if ((ff = fopen(fp, "w"))) {
			for (i = 0; i < nrec; i++)
				fprintf(ff, "%d t=%lld pts=%lld new=%d still=%d state=%d clk=%d clock=%lld aclock=%lld sel=%lld dropped=%d "
				        "seg=%d gate=%d stand=%d pos=%lld queued=%lld bad=%d\n", i, (long long)rec[i].t,
				        (long long)rec[i].pts, rec[i].newpic, rec[i].still, rec[i].state, rec[i].clock,
				        (long long)rec[i].clock_us, (long long)rec[i].aclock_us, (long long)rec[i].sel_us, rec[i].dropped,
				        rec[i].seg, rec[i].gate, rec[i].sys_stand, (long long)rec[i].pos_us, (long long)rec[i].queued_us,
				        rec[i].status_bad);
			fclose(ff);
		}
	}
	if (queuemode)
		;                                 /* (two titles: each one's tags are its own runs') */
	else if (got_tags)
		tags_check(got_tag, 0);
	else
		failf("tags: no frame");
	{                                     /* the log: nothing held at close */
		FILE *f = fopen(logpath, "r");
		char line[1024];

		while (f && fgets(line, sizeof(line), f))
			if (strstr(line, "still held"))
				failf("held: %s", line);
		if (f)
			fclose(f);
	}
	if (queuemode) {
		queue_tail(wavpath, negative);
		if (!failures)
			printf("PLAYTEST %s queue OK: two titles one after the other, each ffmpeg's decode to the sample - A %s "
			       "%lld frames, B %s %lld frames (written, taken by the stream, handed to the device, the clock at the "
			       "end, heard in the WAV), %.2f ms of silence between them\n", name, qt[0].name, (long long)qt[0].alen,
			       qt[1].name, (long long)qt[1].alen, qt[0].heard_last >= 0 && qt[1].heard_first >= 0 ?
			       (double)(qt[1].heard_first - qt[0].heard_last - 1) / 48.0 : -1.0);
		else
			printf("PLAYTEST %s queue FAIL: %s (%d faults)\n", name, failmsg, failures);
		if (!verbose)
			unlink(wavpath);
		mp_sim_finish(failures ? "FAILED" : "OK", failures ? 1 : 0);
		return failures ? 1 : 0;
	}
	if (sndmode) {
		char db_text[64], end_text[96];

		memset(&sv, 0, sizeof(sv));
		sound_tail(wavpath, negative, &sv);
		snprintf(db_text, sizeof(db_text), " over 100 ms from the start on, the level within %.1f dB over 10 ms there", fabs(sv.worst_db));
		snprintf(end_text, sizeof(end_text), "%s%s", ended_at >= 0 ? "the end" : "no end in this mode",
		         sv.length_checked ? " - its length ffmpeg's decode to the sample" :
		         sv.length_gap ? " - its length not checked (a gap in ffmpeg's time line)" : "");
		if (!failures)
			printf("PLAYTEST %s %s OK: sound only, %d frames, %d stretches (the clock within %lld us of the display "
			       "time), %d landings (at most %+lld us), %d of %d sound checks (heard at most %+.2f ms off the clock), %d "
			       "windows equal to ffmpeg's (correlation at least %.3f%s), %s, tags \"%s\" / \"%s\" / \"%s\"\n", name, mode,
			       nrec, sv.stretches, (long long)sv.clock_dev, sv.landings, (long long)sv.land_worst, sv.heard_checked,
			       sv.heard_tried, sv.heard_worst_ms, sv.windows, sv.worst_corr, eq_ps() ? db_text : "",
			       end_text, got_tag[0], got_tag[1], got_tag[2]);
		else
			printf("PLAYTEST %s %s FAIL: %s (%d faults)\n", name, mode, failmsg, failures);
		if (!verbose)
			unlink(wavpath);
		mp_sim_finish(failures ? "FAILED" : "OK", failures ? 1 : 0);
		return failures ? 1 : 0;
	}
	for (i = 0; i < nrec; i++)            /* (a picture's medium never as sound only) */
		if (rec[i].status_bad) {
			failf("status: sound_only at %.3f s for a medium with a picture", (double)rec[i].t / 1e6);
			break;
		}
	check_record(&vd, 0);
	memset(&hv, 0, sizeof(hv));
	if (naref > 0 && load_wav(wavpath) == 0)
		check_heard(&hv, 0, 0);
	else if (naref > 0)
		failf("heard: no WAV %s", wavpath);
	{                                     /* (full: one every 0.4 s from 1 s on; a short file has fewer) */
		const int want = realtime || lagmode || latemode || !can_seek ? 1 : !strcmp(mode, "full") ? (duration_us >= 4000000 ? 3 : 1) : 4;

		if (naref > 0 && hv.checked < want)
			failf("heard: only %d sound checks were conclusive (%d not, %d wanted)", hv.checked, hv.inconclusive,
			      want);
	}
	if (vd.md5_checked < 2)
		failf("pictures: only %d MD5s checked", vd.md5_checked);

	/* the negative control: every checker on planted faults */
	if (negative && !failures) {
		int caught = 0, planted = 0, j, a = -1, b = -1;
		verdict nv;
		heard_v nh;

		for (j = 0; j < nrec && b < 0; j++) {   /* two pictures of one stretch, 6 or more apart */
			int k, n = 0;

			if (!rec[j].newpic || rec[j].first_of_seg)
				continue;
			for (k = j + 1; k < nrec && rec[k].seg == rec[j].seg; k++)
				if (rec[k].newpic && ++n >= 6) {
					a = j;
					b = k;
					break;
				}
		}
		if (a >= 0 && b >= 0) {
			int64_t t = rec[a].pts;

			planted++;                    /* order: two pictures swapped */
			rec[a].pts = rec[b].pts;
			rec[b].pts = t;
			check_record(&nv, 1);
			caught += nv.order > 0;
			printf("  planted: two pictures swapped - %s\n", nv.order > 0 ? "caught" : "MISSED");
			rec[b].pts = rec[a].pts;
			rec[a].pts = t;
			planted++;                    /* counted: a picture lost without being counted */
			rec[b].newpic = 0;
			check_record(&nv, 1);
			caught += nv.counted > 0;
			printf("  planted: a picture lost, not counted - %s\n", nv.counted > 0 ? "caught" : "MISSED");
			rec[b].newpic = 1;
			planted++;                    /* pictures: an MD5 that differs */
			j = rec[a].md5_ok;
			rec[a].md5_ok = 0;
			check_record(&nv, 1);
			caught += nv.md5 > 0;
			printf("  planted: an MD5 that differs - %s\n", nv.md5 > 0 ? "caught" : "MISSED");
			rec[a].md5_ok = j;
			planted++;                    /* clock: the pictures 1.6 frames early (beyond the frame's tolerance wherever
			                                 the offsets lay within the half frame each side) */
			{
				const int64_t sh = ref_dur(ref_of(rec[a].pts)) * 16 / 10;

				for (j = 0; j < nrec; j++)
					if (rec[j].pts != INT64_MIN) {
						rec[j].clock_us -= sh;
						if (rec[j].aclock_us != INT64_MIN)
							rec[j].aclock_us -= sh;
					}
				check_record(&nv, 1);
				caught += nv.clock > 0;
				printf("  planted: the pictures %lld us (1.6 frames) early against the clock - %s\n", (long long)sh,
				       nv.clock > 0 ? "caught" : "MISSED");
				for (j = 0; j < nrec; j++)
					if (rec[j].pts != INT64_MIN) {
						rec[j].clock_us += sh;
						if (rec[j].aclock_us != INT64_MIN)
							rec[j].aclock_us += sh;
					}
			}
			planted++;                    /* the start / a landing one picture late */
			rec[a].pts = ref_pts(ref_of(rec[a].pts) + 1);
			check_record(&nv, 1);
			caught += nv.landing > 0 || nv.order > 0;
			printf("  planted: a picture one frame later - %s\n", nv.landing > 0 || nv.order > 0 ? "caught" : "MISSED");
			rec[a].pts = t;
			if (naref > 0 && b + 12 < nrec) {   /* the sound plays, the system clock leads for 12 frames */
				frec keep[12];

				planted++;
				memcpy(keep, &rec[b], sizeof(keep));
				for (j = b; j < b + 12; j++) {
					rec[j].state = MP_PLAYER_PLAYING;
					rec[j].gate = 1;
					rec[j].queued_us = 500000;
					rec[j].clock = MP_CLK_SYSTEM;
				}
				check_record(&nv, 1);
				caught += nv.lead > 0;
				printf("  planted: the sound plays and the system clock leads - %s\n", nv.lead > 0 ? "caught" : "MISSED");
				memcpy(&rec[b], keep, sizeof(keep));
			}
		}
		if (naref > 0 && hv.checked) {
			planted++;                    /* heard: the sound 6.5 ms late (Opus's pre-skip forgotten) */
			check_heard(&nh, -312, 1);
			caught += nh.bad > 0;
			printf("  planted: the sound 6.5 ms late - %s\n", nh.bad > 0 ? "caught" : "MISSED");
			planted++;                    /* heard: the sound 80 ms early (the run-in after a seek forgotten) */
			check_heard(&nh, 3840, 1);
			caught += nh.bad > 0 || nh.checked == 0;
			printf("  planted: the sound 80 ms early - %s\n", nh.bad > 0 || nh.checked == 0 ? "caught" : "MISSED");
		}
		check_record(&nv, 1);
		if (nv.order || nv.counted || nv.md5 || nv.clock || nv.landing || nv.lead || nv.stand || nv.buf_playing ||
		    nv.buf_long || nv.standstill || nv.dropped_back)
			failf("negative: the record did not come back as it was");
		printf("  negative control: %d of %d planted faults caught\n", caught, planted);
		if (caught != planted || planted < 5)
			failf("negative: %d of %d planted faults caught", caught, planted);
	}

	for (i = 0, rc = 0; i < nrec; i++)
		rc += rec[i].newpic;
	if (!failures)
		printf("PLAYTEST %s %s OK: %d pictures shown in %d frames, %d dropped, %d stretches, %d MD5s equal, picture vs "
		       "clock at most %lld us (%d of %d frames a frame off), %d sound checks (heard at most %+.2f ms off the "
		       "picture, %+.2f ms off its clock)%s\n", name, mode, rc, nrec, nrec ? rec[nrec - 1].dropped : 0, nsegs,
		       vd.md5_checked, (long long)vd.clock_max, vd.clock_over1, vd.clock_frames, hv.checked, hv.worst_av_ms,
		       hv.worst_clock_ms, partial ? " - the reference is partial (a broken medium)" : "");
	else
		printf("PLAYTEST %s %s FAIL: %s (%d faults)\n", name, mode, failmsg, failures);
	if (!verbose)
		unlink(wavpath);
	mp_sim_finish(failures ? "FAILED" : "OK", failures ? 1 : 0);
	return failures ? 1 : 0;
}
