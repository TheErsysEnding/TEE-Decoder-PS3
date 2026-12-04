/* vdec_hevc.c - TEE Media Player PS3: the HEVC backend of mp_video.h over TEE HEVC (hevc/baustein/tee_hevc, used as
   it is; README.md "Driving it from TEE Vanced's player"), leaf 1.6. The PS3 build links the block with its PSL1GHT
   platform; the Mac simulator with its Mac platform (hevc/mac/th_plat_mac.c: the SPU programs as worker processes).

   - open: thevc_default (all six SPEs, 1 + 5 at the start, the split following the load), max_width / max_height =
     the size class of the track; MP4 / MKV samples (nal_length_size > 0) with the track's hvcC record, Annex B tracks
     without (their parameter sets come with the first access unit - the track's extradata is not an hvcC then).
     thevc_probe looks at the parameter sets first, so that a stream the decoder refuses says why before its SPEs
     start. The picture buffers by vdec_plan (V0.0.2, more lead up to 1440p - the README: "every buffer more lets one
     more picture run ahead when the app has the memory"; vdec.c has the steps and their memory): up to 1080p 24 (the
     block's most; 80 + 21 MB), else the default 16 (53 + 21 MB); up to 1600 lines 20 (113 + 28 MB), else 16 (90 + 28),
     else the default 12 (68 + 28 MB); 4K the default 10 (125 + 43 MB), as V0.0.1. On the PS3 a step above the
     default is taken only while VDEC_RESERVE bytes stay free beside it (a block of that size held while the picture
     block is made and thevc_open allocates: lv2 also takes the SPU groups' contexts from that memory, at the open and
     at every switch of an SPE's program - the README wants a few MB left free); a step whose picture block cannot be
     made costs no SPE start, one whose thevc_open fails costs one (it starts the SPEs before it allocates). On the Mac
     the decoder keeps its pictures in the memory it shares with its workers: the steps without a reserve.
   - feed: a sample whole (hvcC); an Annex B access unit in pieces of at most a quarter of the decoder's input when
     it is large (any split is allowed there, every piece with the access unit's pts) - "not now" keeps the place.
   - pictures in output order with their own pts; a held picture keeps its buffer (the player holds at most 3).
   - the decoder keeps its parameter sets across thevc_flush (hevc_dec_reset): after a seek the stream goes on from
     an IRAP access unit without them. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mp_plat.h"
#include "playback_int.h"
#include "tee_hevc.h"

#define SLOTS 8                           /* pictures handed out at a time (the player holds at most 3) */
#if MP_PLAT_PS3
#define HV_PS3 1                          /* the picture block and the reserve: the PS3's */
#else
#define HV_PS3 0
#endif

int vdec_hevc_test_piece;

typedef struct {
	thevc *d;
	thevc_config c;
	int annexb;
	uint32_t piece;                       /* Annex B: the largest piece fed at once */
	/* the access unit being fed in pieces (Annex B) */
	const uint8_t *cur;
	int cur_size, cur_off;
	int64_t cur_pts;
	thevc_picture slot[SLOTS];
	int used[SLOTS];
	int refused;                          /* samples the decoder refused (logged, dropped) */
	size_t memory;
} hv;

static void hv_log(const char *line)
{
	mp_log("tee_hevc: %s", line);
}

/* "12.3": bytes in MB (2^20) to a tenth, rounded up - integers only (these lines are written in the player's reader
   thread: newlib keeps a thread's %f state after the thread ends) */
static const char *mb_text(char *buf, size_t n, size_t bytes)
{
	const unsigned long long t = ((unsigned long long)bytes * 10 + ((1ull << 20) - 1)) >> 20;

	snprintf(buf, n, "%llu.%llu", t / 10, t % 10);
	return buf;
}

/* the picture buffers of the largest size a configuration has (thevc_config.pictures, 0: the block's default) */
static int hv_pictures(const thevc_config *c)
{
	const long long area = (long long)((c->max_width + 63) & ~63) * (long long)((c->max_height + 63) & ~63);

	return c->pictures ? c->pictures : area <= 1920LL * 1088LL ? 16 : area <= 2560LL * 1600LL ? 12 : 10;
}

static void *hv_open(const mp_track *t, int max_w, int max_h, char *err, int errlen)
{
	hv *h = calloc(1, sizeof(*h));
	thevc_info info;
	int plan[VDEC_STEPS], n, i, def;
	size_t pics = 0, beside = 0;
	char e[256], a[24], b[24], c[24];

	if (!h) {
		snprintf(err, (size_t)errlen, "zu wenig Speicher");
		return NULL;
	}
	e[0] = 0;
	h->annexb = !(t->nal_length_size > 0 && t->extradata && t->extradata_len > 0);
	memset(&info, 0, sizeof(info));
	if (t->extradata && t->extradata_len > 0 &&
	    thevc_probe(t->extradata, (size_t)t->extradata_len, !h->annexb, &info) == 1 && !info.supported) {
		snprintf(err, (size_t)errlen, "HEVC: %s", info.why[0] ? info.why : "wird nicht unterstützt");
		free(h);
		return NULL;
	}
	n = vdec_plan(MP_VCODEC_HEVC, max_w, max_h, plan);
	thevc_default(&h->c);
	h->c.max_width = max_w;
	h->c.max_height = max_h;
	def = hv_pictures(&h->c);
	for (i = 0; i < n && !h->d; i++) {
		const int last = i == n - 1;
		void *reserve = NULL;

		thevc_default(&h->c);
		h->c.max_width = max_w;
		h->c.max_height = max_h;
		h->c.log = hv_log;
		if (!h->annexb) {
			h->c.hvcc = t->extradata;
			h->c.hvcc_size = (size_t)t->extradata_len;
		}
		if (plan[i] > 0)
			h->c.pictures = plan[i];
		pics = thevc_picture_memory_size(&h->c);
		beside = thevc_memory_size(&h->c) - pics;
		if (!last && vdec_test_refuse_step()) {
			mp_log("vdec: HEVC set-up with %d pictures refused (a test) - the next", hv_pictures(&h->c));
			continue;
		}
#if MP_PLAT_PS3
		if (!last) {
			vdec_picture_block_fit(pics);
			reserve = mp_big_alloc(VDEC_RESERVE);
			if (!reserve) {
				mp_log("vdec: HEVC set-up with %d pictures (%s + %s MB): not even %u MB free - the next",
				       hv_pictures(&h->c), mb_text(a, sizeof(a), pics), mb_text(b, sizeof(b), beside),
				       (unsigned)(VDEC_RESERVE >> 20));
				continue;
			}
		}
		h->c.picture_memory = vdec_picture_block(pics, &h->c.picture_memory_bytes);
		if (!h->c.picture_memory && !last) {
			mp_big_free(reserve);
			mp_log("vdec: HEVC set-up with %d pictures: no picture block of %s MB beside %u MB free - the next",
			       hv_pictures(&h->c), mb_text(a, sizeof(a), pics), (unsigned)(VDEC_RESERVE >> 20));
			continue;
		}
#endif
		h->memory = thevc_memory_size(&h->c) + (h->c.picture_memory ? h->c.picture_memory_bytes : 0);
		h->d = thevc_open(&h->c, e, (int)sizeof(e));
		if (!h->d) {
			vdec_picture_block_release(h->c.picture_memory);
			mp_log("vdec: thevc_open (%d x %d, %d pictures, %s + %s MB%s): %s", max_w, max_h, hv_pictures(&h->c),
			       mb_text(a, sizeof(a), pics), mb_text(b, sizeof(b), beside), reserve ? ", with the reserve held" : "",
			       e);
			mp_big_free(reserve);
			continue;
		}
		mp_big_free(reserve);
		mp_log("vdec: HEVC set-up for %d x %d: %d pictures (step %d of %d; V0.0.1: %d): %s MB = pictures %s MB + %s MB "
		       "beside them; %u MB %s", max_w, max_h, hv_pictures(&h->c), i + 1, n, def, mb_text(c, sizeof(c), pics + beside),
		       mb_text(a, sizeof(a), pics), mb_text(b, sizeof(b), beside), (unsigned)(VDEC_RESERVE >> 20),
		       !HV_PS3 ? "not held (the Mac)" : last ? "not held (V0.0.1's set-up)" : "stayed free beside it");
	}
	if (!h->d) {
		snprintf(err, (size_t)errlen, "HEVC-Decoder: %s", e[0] ? e : "zu wenig Speicher");
		free(h);
		return NULL;
	}
	{
		const uint32_t in = h->c.input_bytes ? h->c.input_bytes : (max_w * max_h > 2560 * 1600 ? 6u << 20 : 4u << 20);

		h->piece = vdec_hevc_test_piece > 0 ? (uint32_t)vdec_hevc_test_piece : in / 4;
	}
	mp_log("vdec: TEE HEVC %s for %d x %d, %s, %s MB (%s of them pictures%s)", TEE_HEVC_VERSION, max_w, max_h,
	       h->annexb ? "Annex B" : "hvcC samples", mb_text(a, sizeof(a), h->memory), mb_text(b, sizeof(b), pics),
	       h->c.picture_memory ? ", the block kept between decoders" : "");
	return h;
}

static int hv_fail_or_drop(hv *h, int size)
{
	if (thevc_error(h->d))
		return -2;
	if (h->refused++ < 8)
		mp_log("vdec: TEE HEVC refused a %s of %d bytes - dropped", h->annexb ? "piece" : "sample", size);
	return 0;
}

static int hv_feed(void *hp, const uint8_t *data, int size, int64_t pts, int key)
{
	hv *h = hp;
	int r;

	(void)key;
	if (!h->annexb || (uint32_t)size <= h->piece) {
		r = thevc_feed(h->d, data, (size_t)size, pts);
		return r == 1 ? 0 : r == 0 ? 1 : hv_fail_or_drop(h, size);
	}
	/* a large Annex B access unit: in pieces, the place kept across "not now" */
	if (h->cur != data || h->cur_size != size || h->cur_pts != pts) {
		h->cur = data;
		h->cur_size = size;
		h->cur_pts = pts;
		h->cur_off = 0;
	}
	while (h->cur_off < size) {
		const int n = size - h->cur_off < (int)h->piece ? size - h->cur_off : (int)h->piece;

		r = thevc_feed(h->d, data + h->cur_off, (size_t)n, pts);
		if (r == 0)
			return 1;
		if (r < 0) {
			h->cur = NULL;
			return hv_fail_or_drop(h, n);
		}
		h->cur_off += n;
	}
	h->cur = NULL;
	return 0;
}

static void hv_end(void *hp)
{
	thevc_end_of_stream(((hv *)hp)->d);
}

static int hv_get(void *hp, mp_vframe *f)
{
	hv *h = hp;
	thevc_picture pic;
	int r, s;

	for (s = 0; s < SLOTS && h->used[s]; s++)
		;
	if (s == SLOTS)
		return 0;                        /* (the player holds at most 3: cannot happen) */
	r = thevc_get_picture(h->d, &pic);
	if (r != 1)
		return r == 0 ? 0 : thevc_error(h->d) ? -2 : -1;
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
	f->key = -1;                          /* (vdec.c: from the key packets fed) */
	f->priv[0] = &h->slot[s];
	return 1;
}

static void hv_release(void *hp, const mp_vframe *f)
{
	hv *h = hp;
	thevc_picture *pic = f->priv[0];
	const int s = pic ? (int)(pic - h->slot) : -1;

	if (s < 0 || s >= SLOTS || !h->used[s])
		return;
	thevc_release_picture(h->d, pic);
	h->used[s] = 0;
}

static int hv_flush(void *hp)
{
	hv *h = hp;

	memset(h->used, 0, sizeof(h->used));  /* (every picture was released: the player's rule) */
	h->cur = NULL;
	return thevc_flush(h->d) == 0 ? 0 : -1;
}

static void hv_memory(void *hp, void **base, size_t *size)
{
	thevc_picture_memory(((hv *)hp)->d, base, size);
}

static const char *hv_error(void *hp)
{
	return thevc_error(((hv *)hp)->d);
}

static void hv_info(void *hp, vdec_info *i)
{
	hv *h = hp;
	thevc_stats s;

	memset(&s, 0, sizeof(s));
	thevc_get_stats(h->d, &s);
	snprintf(i->name, sizeof(i->name), "HEVC %s", TEE_HEVC_VERSION);
	i->entropy = s.entropy_spes;
	i->pixel = s.spes - s.entropy_spes;
	i->fps = s.fps;
	i->buffers = hv_pictures(&h->c);
	i->skipped = 0;                       /* (thevc_stats.skipped: pictures before the first IRAP - not dropped) */
	i->memory = s.memory ? s.memory : h->memory;
}

static void hv_close(void *hp)
{
	hv *h = hp;
	thevc_stats s;

	memset(&s, 0, sizeof(s));
	thevc_get_stats(h->d, &s);
	mp_log("vdec: TEE HEVC closes: %d pictures out, %d decoded, %.1f fps, %d SPE switches%s%s", s.pictures, s.decoded,
	       s.fps, s.switches, thevc_error(h->d) ? ", stopped: " : "", thevc_error(h->d) ? thevc_error(h->d) : "");
	thevc_close(h->d);
	vdec_picture_block_release(h->c.picture_memory);
	free(h);
}

const vdec_ops vdec_hevc_ops = {
	"HEVC", hv_open, hv_feed, hv_end, hv_get, hv_release, hv_flush, NULL, hv_memory, hv_error, hv_info, hv_close
};
