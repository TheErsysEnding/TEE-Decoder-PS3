/* fake_player.c - the UI's test double of mp_player.h (leaves 1.7 and 2.4), linked into the UI's tests and the
   simulator runs of its gates only - never into the player's own builds while player/src/playback has the real engine
   (leaf 1.6 / 2.3).

   It behaves like the engine as mp_player.h describes it, without decoders: mp_player_open takes the file's quick look
   from the library when the library knows the file (mp_library_find: the gallery's files, with their tags), else
   probes it with the real demuxer (mp_demux_probe), and refuses what the look calls unplayable with its reason; then
   OPENING for a while, PLAYING on mp_time_us's clock (so the simulator's virtual clock drives it), PAUSED, SEEKING (a
   while, then playing from the target), ENDED at the duration, FAILED on request. The pictures are synthetic and move:
   a dusk sky with a sun and drifting lights, 640 pixels wide at the file's aspect ratio, made when a new one is due
   (the file's frame rate), three buffers in turn (a picture stays unchanged for two more display frames after it was
   handed out). V0.0.2: a file without a video codec (music) plays as sound only - status.sound_only, no video track,
   mp_player_frame always NULL - and the status carries the look's tags (title, artist, album). It makes no sound
   itself (the UI's sound gate hears only the UI's sounds).

   The environment of a test run:
     FAKE_PLAYER_OPEN_MS=n     how long OPENING lasts (default 500)
     FAKE_PLAYER_SEEK_MS=n     how long a seek lasts (default 300)
     FAKE_PLAYER_FAIL=text:ms  a file whose path contains text fails ms after it started playing
     FAKE_PLAYER_DURATION_S=s  the duration when the probe has none (default 60)
     FAKE_PLAYER_STATIC=1      the first picture only, handed out again (the perf gate: no picture-making cost) */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mp_demux.h"
#include "mp_library.h"
#include "mp_plat.h"
#include "mp_player.h"

#define PIC_W 640
#define NBUF  3

struct mp_player {
	char path[1024];
	mp_probe_info info;
	mp_track vt, at;
	int has_audio, sound_only;
	int state, paused_before;
	int64_t open_until, seek_until, seek_to, fail_at;
	int64_t pos, anchor;                  /* the position at the anchor time (playing: it runs from there) */
	int64_t dur;
	double fps;
	int w, h;
	uint8_t *buf[NBUF];
	int cur, still;
	int64_t last_index;
	int frames;
	mp_vframe vf;
	char error[128];
};

static int64_t env_ms(const char *name, int64_t def)
{
	const char *v = getenv(name);

	return v && *v ? (int64_t)atoll(v) : def;
}

static int64_t position(const mp_player *p, int64_t now)
{
	int64_t t = p->pos;

	if (p->state == MP_PLAYER_PLAYING)
		t += now - p->anchor;
	if (t > p->dur)
		t = p->dur;
	return t < 0 ? 0 : t;
}

mp_player *mp_player_open(const char *path, char *err, int errlen)
{
	mp_player *p;
	const char *fail = getenv("FAKE_PLAYER_FAIL");
	int i;

	if (err && errlen > 0)
		err[0] = 0;
	p = calloc(1, sizeof(*p));
	if (!p)
		return NULL;
	snprintf(p->path, sizeof(p->path), "%s", path);
	{
		mp_lib_item it;
		int ok;

		if (mp_library_find(path, &it) && it.probed && !it.is_dir) {
			p->info = it.info;
			ok = 1;
		} else
			ok = mp_demux_probe(path, &p->info) == 0;
		if (!ok || !p->info.playable) {
			if (err && errlen > 0)
				snprintf(err, (size_t)errlen, "%s", p->info.reason[0] ? p->info.reason : "Datei kann nicht geöffnet werden");
			free(p);
			return NULL;
		}
	}
	/* no video codec named (V0.0.1's quick look leaves has_video 0 for videos too): sound only */
	p->sound_only = !p->info.vcodec[0] && !p->info.has_video;
	p->fps = p->info.fps_num > 0 && p->info.fps_den > 0 ? (double)p->info.fps_num / (double)p->info.fps_den : 30.0;
	p->dur = p->info.duration_us > 0 ? p->info.duration_us : env_ms("FAKE_PLAYER_DURATION_S", 60) * 1000000;
	if (p->sound_only) {
		p->has_audio = 1;
		p->at.type = MP_TRACK_AUDIO;
		p->at.index = 0;
		snprintf(p->at.codec_name, sizeof(p->at.codec_name), "%s", p->info.acodec);
		p->at.sample_rate = p->info.audio_rate > 0 ? p->info.audio_rate : 48000;
		p->at.channels = p->info.audio_channels > 0 ? p->info.audio_channels : 2;
		p->state = MP_PLAYER_OPENING;
		p->open_until = mp_time_us() + env_ms("FAKE_PLAYER_OPEN_MS", 500) * 1000;
		p->last_index = -1;
		if (fail && *fail) {
			const char *colon = strrchr(fail, ':');
			char what[256];

			snprintf(what, sizeof(what), "%.*s", colon ? (int)(colon - fail) : (int)strlen(fail), fail);
			if (what[0] && strstr(path, what))
				p->fail_at = p->open_until + (colon ? atoll(colon + 1) : 2000) * 1000;
		}
		mp_log("fake player: open %s (sound only: %s %s, %.1f s, \"%s\" / \"%s\")", path, p->info.format,
		       p->info.acodec, (double)p->dur / 1e6, p->info.title, p->info.artist);
		return p;
	}
	p->w = PIC_W;
	p->h = p->info.width > 0 && p->info.height > 0 ? (int)((double)PIC_W * p->info.height / p->info.width + 0.5) : 360;
	p->h &= ~1;
	if (p->h < 16)
		p->h = 16;
	for (i = 0; i < NBUF; i++)
		if (!(p->buf[i] = malloc((size_t)p->w * (size_t)p->h * 3 / 2))) {
			mp_player_close(p);
			if (err && errlen > 0)
				snprintf(err, (size_t)errlen, "zu wenig Speicher");
			return NULL;
		}
	p->vt.type = MP_TRACK_VIDEO;
	snprintf(p->vt.codec_name, sizeof(p->vt.codec_name), "%s", p->info.vcodec);
	p->vt.width = p->info.width;
	p->vt.height = p->info.height;
	p->vt.fps_num = p->info.fps_num;
	p->vt.fps_den = p->info.fps_den;
	p->has_audio = p->info.acodec[0] && !p->info.reason[0];
	p->at.type = MP_TRACK_AUDIO;
	p->at.index = 1;
	snprintf(p->at.codec_name, sizeof(p->at.codec_name), "%s", p->info.acodec);
	p->at.sample_rate = 48000;
	p->at.channels = 2;
	p->state = MP_PLAYER_OPENING;
	p->open_until = mp_time_us() + env_ms("FAKE_PLAYER_OPEN_MS", 500) * 1000;
	p->last_index = -1;
	p->still = getenv("FAKE_PLAYER_STATIC") && atoi(getenv("FAKE_PLAYER_STATIC")) != 0;
	p->fail_at = 0;
	if (fail && *fail) {
		const char *colon = strrchr(fail, ':');
		char what[256];

		snprintf(what, sizeof(what), "%.*s", colon ? (int)(colon - fail) : (int)strlen(fail), fail);
		if (what[0] && strstr(path, what))
			p->fail_at = p->open_until + (colon ? atoll(colon + 1) : 2000) * 1000;
	}
	mp_log("fake player: open %s (%s %s %dx%d %.3f fps, %.1f s, picture %dx%d)", path, p->info.format,
	       p->info.vcodec, p->info.width, p->info.height, p->fps, (double)p->dur / 1e6, p->w, p->h);
	return p;
}

/* the state's own moves, at time `now` */
static void advance(mp_player *p, int64_t now)
{
	if (p->state == MP_PLAYER_FAILED)
		return;
	if (p->fail_at && now >= p->fail_at) {
		p->pos = position(p, now);
		p->state = MP_PLAYER_FAILED;
		snprintf(p->error, sizeof(p->error), "Lesefehler der Datei");
		mp_log("fake player: failed (as asked) at %.1f s", (double)p->pos / 1e6);
		return;
	}
	if (p->state == MP_PLAYER_OPENING && now >= p->open_until) {
		p->state = MP_PLAYER_PLAYING;
		p->pos = 0;
		p->anchor = now;
	}
	if (p->state == MP_PLAYER_SEEKING && now >= p->seek_until) {
		p->pos = p->seek_to;
		p->anchor = now;
		p->state = p->paused_before ? MP_PLAYER_PAUSED : MP_PLAYER_PLAYING;
	}
	if (p->state == MP_PLAYER_PLAYING && position(p, now) >= p->dur) {
		p->pos = p->dur;
		p->state = MP_PLAYER_ENDED;
	}
}

/* a dusk sky, a sun, drifting lights: moving, smooth, recognisable at a glance */
static void make_picture(mp_player *p, uint8_t *y, double t)
{
	const int w = p->w, h = p->h, cw = w / 2, ch = h / 2;
	uint8_t *u = y + w * h, *v = u + cw * ch;
	const double horizon = 0.64, sx = 0.5 + 0.18 * sin(t * 0.21), sy = 0.52 + 0.03 * sin(t * 0.13);
	double lx[5], ly[5];
	int i, j, k;

	for (k = 0; k < 5; k++) {
		lx[k] = fmod(0.1 + 0.23 * k + t * (0.012 + 0.006 * k), 1.2) - 0.1;
		ly[k] = 0.15 + 0.1 * k + 0.03 * sin(t * 0.5 + k);
	}
	for (j = 0; j < h; j++) {
		const double fy = (double)j / h;

		for (i = 0; i < w; i++) {
			const double fx = (double)i / w;
			double Y, dx, dy, d;

			if (fy < horizon)
				Y = 34.0 + 120.0 * pow(fy / horizon, 2.2);
			else
				Y = 30.0 + 18.0 * exp(-(fy - horizon) * 30.0);
			dx = (fx - sx) * (double)w / h;
			dy = fy - sy;
			d = sqrt(dx * dx + dy * dy);
			if (fy < horizon)
				Y += 140.0 * exp(-d * d * 260.0) + 50.0 * exp(-d * 6.0);
			for (k = 0; k < 5; k++) {
				const double ex = (fx - lx[k]) * (double)w / h, ey = fy - ly[k];

				Y += 26.0 * exp(-(ex * ex + ey * ey) * 900.0);
			}
			Y = Y < 16.0 ? 16.0 : Y > 235.0 ? 235.0 : Y;
			y[j * w + i] = (uint8_t)Y;
		}
	}
	for (j = 0; j < ch; j++) {
		const double fy = (double)j / ch;

		for (i = 0; i < cw; i++) {
			const double fx = (double)i / cw, warm = fy < horizon ? pow(fy / horizon, 3.0) : 0.3;
			const double U = 142.0 - 52.0 * warm + 6.0 * sin(fx * 3.0 + t * 0.1);
			const double V = 120.0 + 58.0 * warm + 4.0 * cos(fx * 2.0 - t * 0.07);

			u[j * cw + i] = (uint8_t)U;
			v[j * cw + i] = (uint8_t)V;
		}
	}
}

const mp_vframe *mp_player_frame(mp_player *p, int64_t display_time_us)
{
	int64_t idx;

	if (!p)
		return NULL;
	advance(p, mp_time_us());
	if (p->sound_only || p->state == MP_PLAYER_OPENING || p->state == MP_PLAYER_FAILED)
		return NULL;
	if (p->state == MP_PLAYER_SEEKING && p->last_index >= 0)
		return NULL;                      /* (the last picture stays while the seek runs) */
	idx = (int64_t)((double)position(p, display_time_us) * p->fps / 1e6);
	if (idx == p->last_index)
		return NULL;
	p->last_index = idx;
	if (!(p->still && p->frames > 0)) {   /* (FAKE_PLAYER_STATIC: the first picture, again and again) */
		p->cur = (p->cur + 1) % NBUF;
		make_picture(p, p->buf[p->cur], (double)idx / p->fps);
	}
	memset(&p->vf, 0, sizeof(p->vf));
	p->vf.planes.y = p->buf[p->cur];
	p->vf.planes.u = p->buf[p->cur] + p->w * p->h;
	p->vf.planes.v = p->vf.planes.u + (p->w / 2) * (p->h / 2);
	p->vf.planes.stride_y = p->w;
	p->vf.planes.stride_c = p->w / 2;
	p->vf.planes.width = p->w;
	p->vf.planes.height = p->h;
	p->vf.pts_us = (int64_t)((double)idx * 1e6 / p->fps);
	p->vf.index = p->frames++;
	return &p->vf;
}

void mp_player_status_get(mp_player *p, mp_player_status *s)
{
	const int64_t now = mp_time_us();

	memset(s, 0, sizeof(*s));
	if (!p)
		return;
	advance(p, now);
	s->state = p->state;
	s->position_us = p->state == MP_PLAYER_SEEKING ? p->seek_to : position(p, now);
	s->duration_us = p->dur;
	s->buffered_us = p->state == MP_PLAYER_OPENING ? 0 : 2400000;
	if (s->position_us + s->buffered_us > p->dur)
		s->buffered_us = p->dur - s->position_us;
	s->video = p->sound_only ? NULL : &p->vt;
	s->audio = p->has_audio ? &p->at : NULL;
	s->format = p->info.format;
	s->width = p->sound_only ? 0 : p->info.width;
	s->height = p->sound_only ? 0 : p->info.height;
	s->fps = !p->sound_only && p->info.fps_num > 0 && p->info.fps_den > 0 ? p->fps : 0.0;
	s->decode_fps = !p->sound_only && p->state == MP_PLAYER_PLAYING ? p->fps * 1.05 : 0.0;
	s->dropped = 0;
	s->av_offset_us = p->sound_only ? 0 : 4000;
	if (p->info.reason[0])
		snprintf(s->audio_note, sizeof(s->audio_note), "%s", p->info.reason);
	snprintf(s->title, sizeof(s->title), "%s", p->info.title);
	snprintf(s->artist, sizeof(s->artist), "%s", p->info.artist);
	snprintf(s->album, sizeof(s->album), "%s", p->info.album);
	s->sound_only = p->sound_only;
}

void mp_player_pause(mp_player *p, int on)
{
	const int64_t now = mp_time_us();

	if (!p)
		return;
	advance(p, now);
	if (on && p->state == MP_PLAYER_PLAYING) {
		p->pos = position(p, now);
		p->state = MP_PLAYER_PAUSED;
	} else if (!on && p->state == MP_PLAYER_PAUSED) {
		p->anchor = now;
		p->state = MP_PLAYER_PLAYING;
	} else if (p->state == MP_PLAYER_SEEKING)
		p->paused_before = on;
}

void mp_player_toggle_pause(mp_player *p)
{
	if (p)
		mp_player_pause(p, p->state == MP_PLAYER_PLAYING || (p->state == MP_PLAYER_SEEKING && !p->paused_before));
}

void mp_player_seek(mp_player *p, int64_t us, int relative)
{
	const int64_t now = mp_time_us();
	int64_t t;

	if (!p || p->state == MP_PLAYER_FAILED || p->state == MP_PLAYER_OPENING)
		return;
	advance(p, now);
	t = relative ? position(p, now) + us : us;
	if (t < 0)
		t = 0;
	if (t > p->dur)
		t = p->dur;
	if (p->state != MP_PLAYER_SEEKING)
		p->paused_before = p->state == MP_PLAYER_PAUSED;
	p->pos = t;
	p->seek_to = t;
	p->state = MP_PLAYER_SEEKING;
	p->seek_until = now + env_ms("FAKE_PLAYER_SEEK_MS", 300) * 1000;
	mp_log("fake player: seek to %.1f s", (double)t / 1e6);
}

const char *mp_player_error(const mp_player *p)
{
	return p && p->error[0] ? p->error : "";
}

void mp_player_stats(mp_player *p, char *buf, int len)
{
	if (!p || !buf || len <= 0)
		return;
	if (p->sound_only)
		snprintf(buf, (size_t)len, "%s Testdouble | Ton allein | %d Hz", p->at.codec_name, p->at.sample_rate);
	else
		snprintf(buf, (size_t)len, "%s Testdouble | 0 SPEs | %.1f fps | Bild %d", p->vt.codec_name,
		         p->state == MP_PLAYER_PLAYING ? p->fps * 1.05 : 0.0, p->frames);
}

/* (V0.0.2) the real player gives back its kept picture block here; the test double keeps none */
void mp_player_give_back_memory(void)
{
}

void mp_player_close(mp_player *p)
{
	int i;

	if (!p)
		return;
	for (i = 0; i < NBUF; i++)
		free(p->buf[i]);
	mp_log("fake player: closed %s after %d pictures", p->path, p->frames);
	free(p);
}
