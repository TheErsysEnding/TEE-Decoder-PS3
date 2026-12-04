/* stubs_weak.c - leaf 1.5's test stand-ins: a weak definition of everything the parts declare in player/src/core
   (but mp_plat.h, the platform's own), so that the PS3 build of the gate (tests/plat/ps3_build.sh) and the RPCS3
   platform test (tests/plat/rpcs3_plat.sh) link with whatever the other parts have so far. A real definition replaces
   its stand-in at link time (ps3_build.sh lists the stand-ins that were still needed). Each is harmless: the inits
   succeed, the opens fail (NULL), the queries say nothing, mp_main returns at once. Only these tests link this file -
   never the player's own builds. */
#include <stddef.h>

#include "mp_assets.h"
#include "mp_audio.h"
#include "mp_demux.h"
#include "mp_font.h"
#include "mp_plat.h"
#include "mp_player.h"
#include "mp_render.h"
#include "mp_video.h"

#define W __attribute__((weak))

/* ---- the app (src/app) ------------------------------------------------------------------------------------------- */
W int mp_main(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	mp_log("stub: mp_main (no src/app yet) returns at once");
	return 0;
}

/* ---- mp_render.h (src/render, plat/<x>/render_*.c) --------------------------------------------------------------- */
W int mp_render_init(void) { return 0; }
W void mp_render_shutdown(void) {}
W void mp_render_display_size(int *w, int *h) { if (w) *w = MP_CANVAS_W; if (h) *h = MP_CANVAS_H; }
W void mp_r_begin(uint32_t clear_rgba) { (void)clear_rgba; }
W int64_t mp_r_end(void) { return mp_time_us(); }
W double mp_r_refresh_hz(void) { return 60000.0 / 1001.0; }
W void mp_r_push_clip(mp_rect r) { (void)r; }
W void mp_r_pop_clip(void) {}
W void mp_r_push_opacity(float a) { (void)a; }
W void mp_r_pop_opacity(void) {}
W void mp_r_rect(mp_rect r, float radius, uint32_t top, uint32_t bottom) { (void)r; (void)radius; (void)top; (void)bottom; }
W void mp_r_rect_soft(mp_rect r, float radius, float soft, uint32_t rgba) { (void)r; (void)radius; (void)soft; (void)rgba; }
W void mp_r_rect_stroke(mp_rect r, float radius, float stroke, uint32_t rgba) { (void)r; (void)radius; (void)stroke; (void)rgba; }
W void mp_r_circle(float cx, float cy, float radius, float soft, uint32_t rgba)
{
	(void)cx; (void)cy; (void)radius; (void)soft; (void)rgba;
}
W void mp_r_triangle(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t rgba)
{
	(void)x0; (void)y0; (void)x1; (void)y1; (void)x2; (void)y2; (void)rgba;
}
W mp_tex *mp_tex_create(int w, int h, int format, const void *pixels) { (void)w; (void)h; (void)format; (void)pixels; return NULL; }
W void mp_tex_free(mp_tex *t) { (void)t; }
W void mp_r_image(mp_rect r, const mp_tex *t, float u0, float v0, float u1, float v1, uint32_t tint)
{
	(void)r; (void)t; (void)u0; (void)v0; (void)u1; (void)v1; (void)tint;
}
W void mp_r_sdf(mp_rect r, const mp_tex *t, float u0, float v0, float u1, float v1, uint32_t tint, float px_per_unit,
                float weight)
{
	(void)r; (void)t; (void)u0; (void)v0; (void)u1; (void)v1; (void)tint; (void)px_per_unit; (void)weight;
}
W int mp_r_register_memory(void *base, uint32_t size) { (void)base; (void)size; return -1; }
W void mp_r_unregister_memory(int id) { (void)id; }
W void mp_r_video(mp_rect r, const mp_video_planes *p) { (void)r; (void)p; }
W int mp_r_screenshot(const char *path) { (void)path; return -1; }

/* ---- mp_font.h (the text layer) and mp_assets.h (assets/gen) ----------------------------------------------------- */
W const mp_font_data *const mp_fonts[MP_FONT_COUNT] = { NULL };
W const mp_sound_data mp_sounds[MP_SND_COUNT] = { { NULL, 0, NULL } };
W const mp_icon_data mp_icons = { 0 };
W int mp_font_init(void) { return 0; }
W void mp_font_shutdown(void) {}
W float mp_text_width(int font, float size, const char *utf8) { (void)font; (void)size; (void)utf8; return 0.f; }
W float mp_text_ascent(int font, float size) { (void)font; return size * 0.8f; }
W float mp_text_line_height(int font, float size) { (void)font; return size * 1.2f; }
W float mp_text_draw(int font, float size, float x, float y, uint32_t rgba, const char *utf8)
{
	(void)font; (void)size; (void)y; (void)rgba; (void)utf8;
	return x;
}
W void mp_text_draw_in(int font, float size, mp_rect r, int align, uint32_t rgba, const char *utf8)
{
	(void)font; (void)size; (void)r; (void)align; (void)rgba; (void)utf8;
}
W float mp_text_draw_tracked(int font, float size, float tracking, float x, float y, uint32_t rgba, const char *utf8)
{
	(void)font; (void)size; (void)tracking; (void)y; (void)rgba; (void)utf8;
	return x;
}

/* ---- mp_audio.h (src/audio, plat/<x>/audio_out.c) ---------------------------------------------------------------- */
W int mp_audio_device_open(mp_audio_fill_fn fill, void *user) { (void)fill; (void)user; return -1; }
W void mp_audio_device_close(void) {}
W int mp_audio_device_latency_us(void) { return 0; }
W int mp_audio_init(void) { return 0; }
W void mp_audio_shutdown(void) {}
W void mp_sound_play(int id) { (void)id; }
W void mp_sound_volume(float v) { (void)v; }
W void mp_stream_volume(float v) { (void)v; }
W mp_astream *mp_astream_open(int rate, int channels) { (void)rate; (void)channels; return NULL; }
W int mp_astream_write(mp_astream *s, const float *pcm, int frames, int64_t pts_us)
{
	(void)s; (void)pcm; (void)frames; (void)pts_us;
	return 0;
}
W int mp_astream_room(const mp_astream *s) { (void)s; return 0; }
W int64_t mp_astream_queued_us(const mp_astream *s) { (void)s; return 0; }
W int64_t mp_astream_clock_us(const mp_astream *s, int64_t now) { (void)s; (void)now; return -1; }
W void mp_astream_pause(mp_astream *s, int on) { (void)s; (void)on; }
W void mp_astream_flush(mp_astream *s) { (void)s; }
W void mp_astream_close(mp_astream *s) { (void)s; }
W mp_adec *mp_adec_open(int codec, const uint8_t *extradata, int extralen, int sample_rate, int channels)
{
	(void)codec; (void)extradata; (void)extralen; (void)sample_rate; (void)channels;
	return NULL;
}
W int mp_adec_rate(const mp_adec *d) { (void)d; return MP_AUDIO_RATE; }
W int mp_adec_channels(const mp_adec *d) { (void)d; return 2; }
W int mp_adec_decode(mp_adec *d, const uint8_t *pkt, int len, float *out, int max_frames)
{
	(void)d; (void)pkt; (void)len; (void)out; (void)max_frames;
	return -1;
}
W void mp_adec_reset(mp_adec *d) { (void)d; }
W void mp_adec_close(mp_adec *d) { (void)d; }

/* ---- mp_demux.h (src/demux) ---------------------------------------------------------------------------------------- */
W mp_demux *mp_demux_open(const char *path, char *err, int errlen)
{
	(void)path;
	if (err && errlen > 0)
		err[0] = 0;
	return NULL;
}
W const char *mp_demux_format(const mp_demux *d) { (void)d; return ""; }
W int mp_demux_ntracks(const mp_demux *d) { (void)d; return 0; }
W const mp_track *mp_demux_track(const mp_demux *d, int i) { (void)d; (void)i; return NULL; }
W int mp_demux_best(const mp_demux *d, int type) { (void)d; (void)type; return -1; }
W int64_t mp_demux_duration_us(const mp_demux *d) { (void)d; return 0; }
W const char *mp_demux_title(const mp_demux *d) { (void)d; return ""; }
W void mp_demux_enable(mp_demux *d, int track, int on) { (void)d; (void)track; (void)on; }
W int mp_demux_read(mp_demux *d, mp_packet *p) { (void)d; (void)p; return 0; }
W int mp_demux_seek(mp_demux *d, int64_t pts_us) { (void)d; (void)pts_us; return -1; }
W int mp_demux_can_seek(const mp_demux *d) { (void)d; return 0; }
W const char *mp_demux_error(const mp_demux *d) { (void)d; return "no demuxer"; }
W void mp_demux_close(mp_demux *d) { (void)d; }
W int mp_demux_probe(const char *path, mp_probe_info *info) { (void)path; (void)info; return -1; }

/* ---- mp_video.h (src/playback/vdec_*) ------------------------------------------------------------------------------ */
W mp_vdec *mp_vdec_open(const mp_track *t, int max_w, int max_h, char *err, int errlen)
{
	(void)t; (void)max_w; (void)max_h;
	if (err && errlen > 0)
		err[0] = 0;
	return NULL;
}
W int mp_vdec_feed(mp_vdec *d, const mp_packet *p) { (void)d; (void)p; return -1; }
W void mp_vdec_end_of_stream(mp_vdec *d) { (void)d; }
W int mp_vdec_get(mp_vdec *d, mp_vframe *f) { (void)d; (void)f; return -1; }
W void mp_vdec_release(mp_vdec *d, const mp_vframe *f) { (void)d; (void)f; }
W int mp_vdec_flush(mp_vdec *d) { (void)d; return -1; }
W void mp_vdec_skip_before(mp_vdec *d, int64_t pts_us) { (void)d; (void)pts_us; }
W void mp_vdec_picture_memory(mp_vdec *d, void **base, size_t *size)
{
	(void)d;
	if (base)
		*base = NULL;
	if (size)
		*size = 0;
}
W const char *mp_vdec_error(const mp_vdec *d) { (void)d; return "no decoder"; }
W void mp_vdec_stats_line(const mp_vdec *d, char *buf, int len) { (void)d; if (buf && len > 0) buf[0] = 0; }
W void mp_vdec_close(mp_vdec *d) { (void)d; }

/* ---- mp_player.h (src/playback/player.c) --------------------------------------------------------------------------- */
W mp_player *mp_player_open(const char *path, char *err, int errlen)
{
	(void)path;
	if (err && errlen > 0)
		err[0] = 0;
	return NULL;
}
W const mp_vframe *mp_player_frame(mp_player *p, int64_t display_time_us) { (void)p; (void)display_time_us; return NULL; }
W void mp_player_status_get(mp_player *p, mp_player_status *s) { (void)p; (void)s; }
W void mp_player_pause(mp_player *p, int on) { (void)p; (void)on; }
W void mp_player_toggle_pause(mp_player *p) { (void)p; }
W void mp_player_seek(mp_player *p, int64_t us, int relative) { (void)p; (void)us; (void)relative; }
W const char *mp_player_error(const mp_player *p) { (void)p; return "no player"; }
W void mp_player_stats(mp_player *p, char *buf, int len) { (void)p; if (buf && len > 0) buf[0] = 0; }
W void mp_player_close(mp_player *p) { (void)p; }
W void mp_player_give_back_memory(void) { }
