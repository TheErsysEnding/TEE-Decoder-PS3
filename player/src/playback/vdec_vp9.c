/* vdec_vp9.c - TEE Media Player PS3: the VP9 backend of mp_video.h on the PS3 over TEE VP9 (vp9/baustein/tee_vp9,
   used as it is; TEE-VP9-INTEGRATION.md), leaf 1.6. The SPEs alone: the player's build has no -DTV9_RSX (the RSX
   draws the UI; tvp9_config.rsx stays 0). On the Mac the VP9 backend is vdec_vp9_mac.c.

   The set-up by size (TEE-VP9-INTEGRATION.md "Memory", "4K key frames up to 1.9 MB"; MB = 2^20 bytes), the picture
   buffers by vdec_plan (V0.0.2: more lead up to 1440p - the steps and their memory are vdec.c's table):
     up to 1920 x 1080   tvp9_default with max 1920 x 1080: 2 + 4 SPEs, 5 tasks, 16 pictures (61 + 61 MB) while 16 MB
                         stay free beside them, else V0.0.1's 10 (38 + 61 MB)
     up to 2560 x 1440   tvp9_default: 2 + 4 SPEs, 5 tasks, 13 pictures (84 + 61 MB), else V0.0.1's 10 (65 + 61 MB)
                         - not the 16 tvp9_config.pictures takes at most (103 + 61 MB: in RPCS3 its open found no
                         room beside the reserve after other decoders, vdec.c)
     larger (4K)         3840 x 2160 (4096 x 2304 for the largest class), 7 pictures, 4 tasks (95 + 47 = 142 MB) - as
                         V0.0.1; key frames up to 1,945,600 bytes have the room they need in the 4-task pool (TEE's
                         limit for these set-ups): a larger one is fed all the same - the decoder stops with its reason
                         if its records do not fit (never garbage) - and logged.
   A step with more pictures than the block's default is taken only while VDEC_RESERVE bytes stay free beside it: a
   block of that size is held while the picture block is made and tvp9_open allocates (before its SPEs start - a step
   that does not fit costs no SPE start), then given back. Each step's memory goes to the log ("vdec: VP9 set-up ...")
   beside the decoder's own line ("tee_vp9 memory: ..."). The log lines of this backend format no floating point
   (they are written from the player's reader thread; newlib keeps a thread's %f state after the thread ends).
   Blocks are WebM / Matroska / MP4 / IVF frames as stored (superframes split inside); pictures come in the order fed,
   each with its block's pts. Hold at most 3 (the player does). After a seek the frames below the target that no
   frame refers to are not decoded (tvp9_skip_before(target)); during playback the player passes its clock and the
   decoder leaves such frames out below clock + 100 ms when it falls behind (TEE-VP9-INTEGRATION.md 0.3.2). */
#if MP_PLAT_PS3
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mp_plat.h"
#include "playback_int.h"
#include "tee_vp9.h"

#define SLOTS 8
#define KEY_LIMIT_4K 1945600              /* bytes: TEE's 4K key frame limit with 4 or 5 tasks */

typedef struct {
	tvp9 *d;
	tvp9_config c;
	tvp9_picture slot[SLOTS];
	int used[SLOTS];
	int refused, big_keys;
	size_t memory;
} v9;

static void v9_log(const char *line)
{
	mp_log("tee_vp9: %s", line);
}

/* "12.3": bytes in MB (2^20) to a tenth, rounded up - integers only */
static const char *mb_text(char *buf, size_t n, size_t bytes)
{
	const unsigned long long t = ((unsigned long long)bytes * 10 + ((1ull << 20) - 1)) >> 20;

	snprintf(buf, n, "%llu.%llu", t / 10, t % 10);
	return buf;
}

static void *v9_open(const mp_track *t, int max_w, int max_h, char *err, int errlen)
{
	v9 *h = calloc(1, sizeof(*h));
	int plan[VDEC_STEPS], n, i, def;
	char e[256], a[24], b[24], c[24];

	(void)t;
	if (!h) {
		snprintf(err, (size_t)errlen, "zu wenig Speicher");
		return NULL;
	}
	e[0] = 0;
	n = vdec_plan(MP_VCODEC_VP9, max_w, max_h, plan);
	tvp9_default(&h->c);
	def = h->c.pictures;
	for (i = 0; i < n && !h->d; i++) {
		const int last = i == n - 1;
		void *reserve = NULL;
		size_t pics, beside;

		tvp9_default(&h->c);
		h->c.log = v9_log;
		h->c.max_width = max_w;
		h->c.max_height = max_h;
		if (plan[i] > 0)
			h->c.pictures = plan[i];
		if (max_w * max_h > 2560 * 1472)
			h->c.tasks = 4;
		pics = tvp9_picture_memory_size(&h->c);
		beside = tvp9_memory_size(&h->c);
		if (!last) {
			if (vdec_test_refuse_step()) {
				mp_log("vdec: VP9 set-up with %d pictures refused (a test) - the next", h->c.pictures);
				continue;
			}
			vdec_picture_block_fit(pics);
			reserve = mp_big_alloc(VDEC_RESERVE);
			if (!reserve) {
				mp_log("vdec: VP9 set-up with %d pictures (%s + %s MB): not even %u MB free - the next",
				       h->c.pictures, mb_text(a, sizeof(a), pics), mb_text(b, sizeof(b), beside),
				       (unsigned)(VDEC_RESERVE >> 20));
				continue;
			}
		}
		h->c.picture_memory = vdec_picture_block(pics, &h->c.picture_memory_bytes);
		if (!h->c.picture_memory && !last) {
			mp_big_free(reserve);
			mp_log("vdec: VP9 set-up with %d pictures: no picture block of %s MB beside %u MB free - the next",
			       h->c.pictures, mb_text(a, sizeof(a), pics), (unsigned)(VDEC_RESERVE >> 20));
			continue;
		}
		h->d = tvp9_open(&h->c, e, (int)sizeof(e));
		mp_big_free(reserve);
		if (!h->d) {
			vdec_picture_block_release(h->c.picture_memory);
			mp_log("vdec: tvp9_open (%d x %d, %d pictures, %s + %s MB%s): %s", max_w, max_h, h->c.pictures,
			       mb_text(a, sizeof(a), pics), mb_text(b, sizeof(b), beside), last ? "" : ", with the reserve held", e);
			continue;
		}
		h->memory = pics + beside;
		mp_log("vdec: VP9 set-up for %d x %d: %d pictures (step %d of %d; V0.0.1: %d), %d tasks: %s MB = pictures %s MB "
		       "+ %s MB beside them; %u MB %s", max_w, max_h, h->c.pictures, i + 1, n,
		       max_w * max_h > 2560 * 1472 ? 7 : def, h->c.tasks ? h->c.tasks : 5, mb_text(c, sizeof(c), pics + beside),
		       mb_text(a, sizeof(a), pics), mb_text(b, sizeof(b), beside), (unsigned)(VDEC_RESERVE >> 20),
		       last ? "not held (V0.0.1's set-up)" : "stayed free beside it");
	}
	if (!h->d) {
		snprintf(err, (size_t)errlen, "VP9-Decoder: %s", e[0] ? e : "zu wenig Speicher");
		free(h);
		return NULL;
	}
	mp_log("vdec: TEE VP9 %s for %d x %d: %d + %d SPEs, %d pictures, %d tasks, %s MB (pictures %s MB)", TEE_VP9_VERSION,
	       max_w, max_h, h->c.entropy_spes, h->c.pixel_spes, h->c.pictures, h->c.tasks ? h->c.tasks : 5,
	       mb_text(a, sizeof(a), h->memory), mb_text(b, sizeof(b), tvp9_picture_memory_size(&h->c)));
	return h;
}

static int v9_feed(void *hp, const uint8_t *data, int size, int64_t pts, int key)
{
	v9 *h = hp;
	int r;

	if (key && size > KEY_LIMIT_4K && h->c.max_width * h->c.max_height > 2560 * 1472 && h->big_keys++ < 4)
		mp_log("vdec: a 4K key frame of %d bytes - above the 1,945,600 the 4-task set-up has room for", size);
	r = tvp9_feed(h->d, data, (size_t)size, pts);
	if (r == 1)
		return 0;
	if (r == 0)
		return 1;
	if (tvp9_error(h->d))
		return -2;
	if (h->refused++ < 8)
		mp_log("vdec: TEE VP9 refused a block of %d bytes - dropped", size);
	return 0;
}

static void v9_end(void *hp)
{
	tvp9_end_of_stream(((v9 *)hp)->d);
}

static int v9_get(void *hp, mp_vframe *f)
{
	v9 *h = hp;
	tvp9_picture pic;
	int r, s;

	for (s = 0; s < SLOTS && h->used[s]; s++)
		;
	if (s == SLOTS)
		return 0;
	r = tvp9_get_picture(h->d, &pic);
	if (r != 1)
		return r == 0 ? 0 : tvp9_error(h->d) ? -2 : -1;
	h->slot[s] = pic;
	h->used[s] = 1;
	f->planes.y = pic.y;
	f->planes.u = pic.u;
	f->planes.v = pic.v;
	f->planes.stride_y = pic.stride_y;
	f->planes.stride_c = pic.stride_c;
	f->planes.width = pic.width;
	f->planes.height = pic.height;
	f->pts_us = pic.pts;
	f->key = pic.key_frame;
	f->priv[0] = &h->slot[s];
	return 1;
}

static void v9_release(void *hp, const mp_vframe *f)
{
	v9 *h = hp;
	tvp9_picture *pic = f->priv[0];
	const int s = pic ? (int)(pic - h->slot) : -1;

	if (s < 0 || s >= SLOTS || !h->used[s])
		return;
	tvp9_release_picture(h->d, pic);
	h->used[s] = 0;
}

static int v9_flush(void *hp)
{
	v9 *h = hp;

	memset(h->used, 0, sizeof(h->used));
	return tvp9_flush(h->d) == 0 ? 0 : -1;
}

static void v9_skip(void *hp, int64_t pts)
{
	tvp9_skip_before(((v9 *)hp)->d, pts);
}

static void v9_memory(void *hp, void **base, size_t *size)
{
	tvp9_picture_memory(((v9 *)hp)->d, base, size);
}

static const char *v9_error(void *hp)
{
	return tvp9_error(((v9 *)hp)->d);
}

static void v9_info(void *hp, vdec_info *i)
{
	v9 *h = hp;
	tvp9_stats s;

	memset(&s, 0, sizeof(s));
	tvp9_get_stats(h->d, &s);
	snprintf(i->name, sizeof(i->name), "VP9 %s", TEE_VP9_VERSION);
	i->entropy = h->c.entropy_spes;
	i->pixel = h->c.pixel_spes;
	i->fps = s.fps;
	i->buffers = h->c.pictures;
	i->skipped = s.skipped;
	i->memory = h->memory;
}

static void v9_close(void *hp)
{
	v9 *h = hp;
	tvp9_stats s;

	memset(&s, 0, sizeof(s));
	tvp9_get_stats(h->d, &s);
	mp_log("vdec: TEE VP9 closes: %d frames, %d pictures, %d left out, %.1f fps (entropy %.2f ms, pixel %.2f ms a "
	       "frame), waits for buffers %.0f ms%s%s", s.frames, s.pictures, s.skipped, s.fps, s.entropy_ms, s.pixel_ms,
	       s.wait_buffers_ms, tvp9_error(h->d) ? ", stopped: " : "", tvp9_error(h->d) ? tvp9_error(h->d) : "");
	tvp9_close(h->d);
	vdec_picture_block_release(h->c.picture_memory);
	free(h);
}

const vdec_ops vdec_vp9_ops = {
	"VP9", v9_open, v9_feed, v9_end, v9_get, v9_release, v9_flush, v9_skip, v9_memory, v9_error, v9_info, v9_close
};

#else
typedef int vdec_vp9_ps3_only;            /* (the Mac's VP9 backend is vdec_vp9_mac.c) */
#endif
