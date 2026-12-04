/* play_ps3.c - leaf 1.6, gate G4 (V0.0.2: leaf 2.3's G4 too): the PS3 test program (mp_main) that plays test media
   through the playback engine (src/playback: player.c, TEE VP9 and TEE HEVC on the SPEs, the sound decoded on the PPU
   into the audio port) - in RPCS3 (tests/playback/rpcs3_play.sh), built by player/ps3/Makefile with the platform
   (src/plat/ps3: main.c, plat_ps3.c, audio_out.c), the containers, the sound, the engine and this file; no renderer
   (the stand-ins below).

   For each medium of its list (the folder /dev_hdd0/tmp/teemp/media, else <mp_data_dir()>/media - RPCS3 empties
   /dev_hdd0/tmp when it boots): opens it, runs display frames at 59.94 Hz on the real clock (mp_player_frame with
   the time the frame goes on screen) and logs
     PIC <name> <n> <pts> <md5>       the first 40 pictures and the first 10 after the seek: their MD5 (packed I420,
                                      as ffmpeg's framemd5)
     SEEK <name> <target> <pts>       after 40 pictures (V0.0.2: or at 3/5 of the file, when fewer were shown by
                                      then): a seek to the middle; the first picture after it
                                      (V0.0.2, sound only: after 1 s of sound heard; <pts> the position - the sound
                                      heard - when it is heard again)
     SOUND <name> clock=<us> gate=<0/1> queued=<us> ...   twice a second: the sound's clock, so that its advance shows
     END <name> <state> shown=<n> dropped=<n> order=<ok|BAD> held=<n> frames=<n> seconds=<s> error=<e> sound_only=<0/1>
         pictures=<n> decoder=<0/1> title=<the status's title>
                                      (pictures: the frames mp_player_frame returned a picture for; decoder: a video
                                      decoder was opened - sound only: neither)
   then closes it ("CLOSE <name>"). Last: "PLAYPS3 DONE files=<n> ended=<n>". The checks are the script's - also the
   decoders' set-up lines (vdec.c's plan: the picture buffers each set-up took, its memory) of the files with a
   picture: V0.0.2's larger set-ups at 1080p and 1440p must fit in the PS3's memory (the order of the list below
   says why it is that one). Before each open and after each
   close (V0.0.2):
     MEM <before|after> <name> system_free=<KB> heap=<KB> heap_free=<KB> heap_top=<KB>
                                      the system's free user memory (sys_memory_get_user_memory_size) and newlib's
                                      heap (mallinfo: its size taken from the system, the bytes free in it, the free
                                      top it could give back) - the decoders' memory beside their pictures is heap */
#include <malloc.h>
#include <ppu-lv2.h>
#include <stdio.h>
#include <string.h>

#include "md5.h"
#include "mp_audio.h"
#include "mp_plat.h"
#include "mp_player.h"
#include "mp_render.h"
#include "playback_int.h"

/* ---- no renderer: what main.c and the engine call --------------------------------------------------------------------- */
static int regs;

int mp_render_init(void)
{
	return 0;
}

void mp_render_shutdown(void)
{
}

void mp_render_display_size(int *w, int *h)
{
	if (w)
		*w = 1920;
	if (h)
		*h = 1080;
}

double mp_r_refresh_hz(void)
{
	return 60000.0 / 1001.0;
}

int mp_r_register_memory(void *base, uint32_t size)
{
	mp_log("PLAYPS3 register %u KB at %p", (unsigned)(size >> 10), base);
	return ++regs;
}

void mp_r_unregister_memory(int id)
{
	mp_log("PLAYPS3 unregister %d", id);
}

/* ---- the memory ------------------------------------------------------------------------------------------------ */
typedef struct {
	uint32_t total, avail;
} mem_info;

LV2_SYSCALL mem_user_size(mem_info *mi)  /* sys_memory_get_user_memory_size (352), as plat_ps3.c */
{
	lv2syscall1(352, (u64)(uintptr_t)mi);
	return_to_user_prog(s32);
}

static void mem_log(const char *when, const char *name)
{
	mem_info mi;
	const struct mallinfo h = mallinfo();

	if (mem_user_size(&mi) != 0)
		mi.avail = 0;
	mp_log("MEM %s %s system_free=%u heap=%u heap_free=%u heap_top=%u", when, name, (unsigned)(mi.avail >> 10),
	       (unsigned)h.arena >> 10, (unsigned)h.fordblks >> 10, (unsigned)h.keepcost >> 10);
}

/* ---- the test -------------------------------------------------------------------------------------------------- */
/* (V0.0.2) The order is the set-ups': newlib's heap, where the decoders' memory beside their pictures goes, gives
   back only a free top, and after a close a few bytes still in use split its free space - a decoder that cuts it up
   otherwise than the one before (HEVC's pieces, then VP9's 13.5 and 25 MB) may find no room for a piece and must take
   new memory, which the picture block and the 16 MB reserve hold then (3 Dec 2026, RPCS3: VP9 2560 x 1440 after the
   1080p files found no 25 MB beside them). So: VP9 2560 x 1440 first, on a fresh heap (the largest VP9 set-up), VP9
   854 x 480 (the 1080p set-up; its pieces fit where the first one's were), HEVC 2560 x 1440 and 1280 x 720 (1440p,
   1080p), then late_vp9_1440.webm (a copy of the first) after the HEVC files: VP9's largest set-up on a heap split by
   other decoders - its first step or V0.0.1's after a refusal for memory; then sound only: Opus in WebM and in Ogg */
static const char *const files[] = { "short_vp9_1440.webm", "short_vp9_opus.webm", "short_hevc_1440.mkv",
                                     "short_hevc_aac.mkv",  "late_vp9_1440.webm",  "short_snd.webm",
                                     "short_opus.opus" };

static void md5_hex(const mp_video_planes *pl, char hex[33])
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
}

static int play(const char *dir, const char *name)
{
	char path[1100], err[256], hex[33], title[64];
	mp_player *p;
	mp_player_status st;
	const int64_t period = 1001000 / 60;
	int64_t t, t0 = mp_time_us(), last_pts = INT64_MIN, last_sound = 0, seek_target = 0;
	int frames = 0, shown = 0, after_seek = -1, order_bad = 0, seeked = 0, state = 0, returned = 0, sound_only = -1;
	int decoder = 0, snd_wait = 0;
	const mp_vframe *last = NULL;
	int64_t last_y_pts = INT64_MIN;
	size_t k;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	mem_log("before", name);
	p = mp_player_open(path, err, (int)sizeof(err));
	if (!p) {
		mp_log("END %s OPENFAILED %s", name, err);
		return 0;
	}
	memset(&st, 0, sizeof(st));
	t = mp_time_us() + period;
	for (;;) {
		const mp_vframe *f;
		mp_player_test_view v;
		int64_t now;

		f = mp_player_frame(p, t);
		frames++;
		mp_player_test_view_get(p, t, &v);
		decoder |= v.has_decoder;
		if (f)
			returned++;
		if (f && (f != last || f->pts_us != last_y_pts)) {
			if (!v.still) {
				if (last_pts != INT64_MIN && f->pts_us <= last_pts && after_seek != 0)
					order_bad++;
				if (shown < 40 || (after_seek >= 0 && after_seek < 10)) {
					md5_hex(&f->planes, hex);
					mp_log("PIC %s %d %lld %s", name, shown, (long long)f->pts_us, hex);
				}
				if (after_seek == 0)
					mp_log("SEEK %s %lld %lld", name, (long long)(st.duration_us / 2), (long long)f->pts_us);
				if (after_seek >= 0)
					after_seek++;
				last_pts = f->pts_us;
				shown++;
			}
			last = f;
			last_y_pts = f->pts_us;
		}
		mp_player_status_get(p, &st);
		state = st.state;
		if (sound_only < 0 && state != MP_PLAYER_OPENING)
			sound_only = st.sound_only;
		if (snd_wait && state == MP_PLAYER_PLAYING) {   /* (sound only: the seek landed - the position heard) */
			mp_log("SEEK %s %lld %lld", name, (long long)seek_target, (long long)st.position_us);
			snd_wait = 0;
		}
		if (t - last_sound >= 500000) {
			last_sound = t;
			mp_log("SOUND %s clock=%lld gate=%d queued=%lld lead=%d done=%d state=%d shown=%d dropped=%d decode=%.1f",
			       name, (long long)(v.audio_clock_us == INT64_MIN ? -1 : v.audio_clock_us), v.gate_open,
			       (long long)v.audio_queued_us, v.clock, v.audio_done, st.state, shown, st.dropped, st.decode_fps);
		}
		/* (V0.0.2) a picture's file seeks after 40 pictures or, should RPCS3 show fewer by then (the first file
		   of a decoder waits for its SPU recompiler), at 3/5 of its length */
		if (!seeked && st.state == MP_PLAYER_PLAYING && st.duration_us > 0 &&
		    (st.sound_only ? st.position_us >= 1000000
		                   : shown >= 40 || st.position_us >= st.duration_us / 5 * 3)) {
			seek_target = st.duration_us / 2;
			mp_player_seek(p, seek_target, 0);
			seeked = 1;
			after_seek = 0;
			last_pts = INT64_MIN;
			snd_wait = st.sound_only;
		}
		if (st.state == MP_PLAYER_ENDED || st.state == MP_PLAYER_FAILED || mp_quit_requested())
			break;
		if (mp_time_us() - t0 > 300000000) {   /* (5 minutes: give up) */
			mp_log("PLAYPS3 %s: 5 minutes - stopped", name);
			break;
		}
		/* the next display frame: one refresh period later (as a display at 59.94 Hz) */
		t += period;
		now = mp_time_us();
		if (t - period > now)
			mp_sleep_us(t - period - now);
		else if (now > t)
			t = now + period;               /* (behind: the display drops frames) */
	}
	snprintf(title, sizeof(title), "%.63s", st.title[0] ? st.title : "-");
	for (k = 0; title[k]; k++)              /* (one word for the log's parser) */
		if (title[k] == ' ')
			title[k] = '_';
	{
		mp_player_test_view v;
		char stats[400];

		mp_player_test_view_get(p, mp_time_us(), &v);
		mp_player_stats(p, stats, (int)sizeof(stats));
		mp_log("STATS %s %s", name, stats);
		mp_log("END %s %s shown=%d dropped=%d order=%s held=%d frames=%d seconds=%.1f error=%s sound_only=%d pictures=%d "
		       "decoder=%d title=%s", name,
		       state == MP_PLAYER_ENDED ? "ENDED" : state == MP_PLAYER_FAILED ? "FAILED" : "STOPPED", shown, st.dropped,
		       order_bad ? "BAD" : "ok", v.held, frames, (double)(mp_time_us() - t0) / 1e6,
		       mp_player_error(p)[0] ? mp_player_error(p) : "-", sound_only, returned, decoder, title);
	}
	mp_player_close(p);
	mp_log("CLOSE %s", name);
	mem_log("after", name);
	return state == MP_PLAYER_ENDED;
}

int mp_main(int argc, char **argv)
{
	char dir[512];
	const char *cands[2];
	mp_dirent de[16];
	int i, ended = 0, n = 0;

	(void)argc;
	(void)argv;
	snprintf(dir, sizeof(dir), "%s/media", mp_data_dir());
	cands[0] = "/dev_hdd0/tmp/teemp/media";
	cands[1] = dir;
	for (i = 0; i < 2; i++)
		if (mp_listdir(cands[i], de, 16) > 0)
			break;
	if (i == 2) {
		mp_log("PLAYPS3 DONE files=0 ended=0 (no media in %s or %s)", cands[0], cands[1]);
		return 1;
	}
	mp_log("PLAYPS3 media from %s; TEE VP9 and TEE HEVC on the SPEs, the sound on the PPU", cands[i]);
	for (n = 0; n < (int)(sizeof(files) / sizeof(files[0])) && !mp_quit_requested(); n++)
		ended += play(cands[i], files[n]);
	mp_log("PLAYPS3 DONE files=%d ended=%d", n, ended);
	return ended == n ? 0 : 1;
}
