/* vdec.c - TEE Media Player PS3: the video decoders behind one interface (mp_video.h), leaf 1.6; V0.0.2 (leaf 2.3):
   the set-ups' plan (more picture buffers up to 1440p) and the picture block's keeping, below.

   The backend comes from the track's codec: HEVC -> vdec_hevc.c (TEE HEVC; on the Mac with its Mac platform), VP9 ->
   vdec_vp9.c on the PS3 (TEE VP9, SPEs alone) or vdec_vp9_mac.c on the Mac (ffmpeg through pipes). What this layer
   adds to every backend:
     - the size a decoder is set up for (vdec_max_size: the classes of mp_video.h);
     - after a seek, the pictures whose pts lie before the target released at once (mp_vdec_skip_before) - TEE VP9
       leaves out only the frames no other frame refers to (tvp9_skip_before), the rest come out and go here;
     - the pictures' colour: VP9 from its key frames' color_space / color_range, HEVC by size (BT.601 up to 576
       lines, else BT.709; video range) - mp_track has no colour of the container yet;
     - the key flag of HEVC pictures (the pts of the key packets fed), the numbers since open / flush, the count of
       pictures handed out and not released (a seek and close want none);
     - the statistics line "HEVC 0.2.3 | 1 + 5 SPEs | 58.2 fps | 10 Bilder".
   Threads (as the building blocks): feed / end from one thread, get / release from one thread, flush / close while
   nothing is fed or held; skip_before and the clock hint any time. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mp_plat.h"
#include "playback_int.h"

#define KEYS 64                           /* pts of key packets remembered (HEVC: a picture's key flag) */

struct mp_vdec {
	const vdec_ops *ops;
	void *h;
	int codec;
	int width, height;                    /* the track's (0 if unknown) */
	int64_t skip_before;                  /* INT64_MIN: none */
	int held, index, seek_skipped;
	volatile int bt601, full_range;       /* the colour of the pictures (VP9: from its key frames) */
	mp_mutex *km;                         /* keys (fed by the feeding thread, read by the picture thread) */
	int64_t keys[KEYS];
	int key_n, key_w;
};

void vdec_log_line(const char *line)
{
	mp_log("vdec: %s", line);
}

/* ---- the picture block kept between decoders (playback_int.h) ---------------------------------------------------- */
/* its own pages (mp_big_alloc: on the PS3 outside the heap, given back to the system at once when freed). Kept for
   the next decoder while that one's need lies within SLACK of it; otherwise given back first and made anew in the
   size needed - so that neither a larger block after a smaller one needs both at once, nor a 4K block (HEVC: 125 MB)
   kept after its file leaves too little for the next decoder's own memory (2 Dec 2026, console: VP9 1440p after
   HEVC 4K found 65 + 62 MB no longer there). (V0.0.2) A decoder has the block from vdec_picture_block to
   vdec_picture_block_release: only then may it go back (a sound-only file gives it back - the music player needs
   none - and a set-up step gives back one that will not do before it takes its reserve; and a picture that finds no
   memory for its decode has it given back: mp_player_give_back_memory, called by the picture module on its worker
   thread). One lock guards it: the decoders open in their players' reader threads, a sound-only player gives the
   block back on the UI thread, the picture module's workers through mp_player_give_back_memory. The lock
   is made by the first call - mp_player_open makes sure of it (vdec_picture_block_ready, on the UI thread, before
   its threads start); a test that opens decoders itself does so from one thread. */
#define SLACK ((size_t)8 << 20)
#define MB_OF(b) ((unsigned)(((b) + ((size_t)1 << 20) - 1) >> 20))
static uint8_t *pic_block;
static size_t pic_size;
static int pic_used;                      /* a decoder has it */
static mp_mutex *pic_lock;

static void block_lock(void)
{
	if (!pic_lock)
		__atomic_store_n(&pic_lock, mp_mutex_new(), __ATOMIC_RELEASE);   /* (the UI thread, before any other) */
	if (pic_lock)
		mp_mutex_lock(pic_lock);
}

static void block_unlock(void)
{
	if (pic_lock)
		mp_mutex_unlock(pic_lock);
}

static size_t whole_mb(size_t n)
{
	const size_t mb = (size_t)1 << 20;

	return (n + mb - 1) & ~(mb - 1);
}

/* (lock held) */
static int block_fits(size_t need)
{
	return pic_block && pic_size >= need && pic_size - need <= SLACK;
}

/* (lock held) */
static void block_free(const char *why)
{
	if (!pic_block)
		return;
	mp_log("vdec: the picture block of %u MB goes back to the system (%s)", MB_OF(pic_size), why);
	mp_big_free(pic_block);
	pic_block = NULL;
	pic_size = 0;
}

void vdec_picture_block_ready(void)
{
	block_lock();
	block_unlock();
}

void vdec_picture_block_fit(size_t need)
{
	need = whole_mb(need);
	block_lock();
	if (pic_block && !pic_used && !block_fits(need))
		block_free(pic_size < need ? "too small for the next decoder" : "far larger than the next decoder needs");
	block_unlock();
}

void vdec_picture_block_trim(const char *why)
{
	if (!__atomic_load_n(&pic_lock, __ATOMIC_ACQUIRE))
		return;                           /* (no player yet: no block - and no lock made by two threads at once) */
	block_lock();
	if (pic_block && !pic_used)
		block_free(why);
	block_unlock();
}

void *vdec_picture_block(size_t need, size_t *size)
{
	void *b = NULL;

	need = whole_mb(need);
	*size = 0;
	block_lock();
	if (pic_used)
		mp_log("vdec: the picture block is another decoder's - this one allocates its own");
	else if (block_fits(need)) {
		pic_used = 1;
		*size = pic_size;
		b = pic_block;
	} else {
		if (pic_block)
			block_free(pic_size < need ? "too small" : "far larger than needed");
		pic_block = mp_big_alloc(need);
		if (!pic_block)
			mp_log("vdec: no memory for a picture block of %u MB", MB_OF(need));
		else {
			pic_size = need;
			pic_used = 1;
			*size = pic_size;
			b = pic_block;
			mp_log("vdec: picture block of %u MB at %p (kept for the decoders after this one)", MB_OF(pic_size), b);
		}
	}
	block_unlock();
	return b;
}

void vdec_picture_block_release(const void *block)
{
	if (!block)
		return;
	block_lock();
	if (block == pic_block)
		pic_used = 0;
	block_unlock();
}

/* ---- the set-ups (playback_int.h) ---------------------------------------------------------------------------------
   The picture buffers tried, the most first (the last: V0.0.1's set-up; 0 = the block's own default), and what each
   takes (MB = 2^20 bytes; the blocks' own sizes: tvp9_picture_memory_size / tvp9_memory_size, thevc_*):

     VP9 up to 1920 x 1080   16 (61 + 61 = 122 MB), 10 (38 + 61 = 99)
     VP9 up to 2560 x 1440   13 (84 + 61 = 145), 10 (65 + 61 = 126) - not the block's most, 16 (103 + 61 = 164):
                             in RPCS3 (3 Dec 2026, G4: a program with 203 MB free, after a VP9 and an HEVC file)
                             its tvp9_open found no 62 MB beside the 103 MB block and the 16 MB reserve - the heap
                             beside them is the earlier decoders', cut into pieces - and a failed open may leave the
                             heap larger for good (it never shrinks), which HEVC 4K's few MB cannot spare; 13 took its
                             place there. 13 fits on a fresh heap and after VP9 files; after HEVC files the heap's
                             free pieces (cut otherwise) may hold no 25 MB one, and the new memory it would take is
                             the block's and the reserve's then: 10 (G4's late_vp9_1440.webm, every run so far).
                             TEE Vanced plays Elden Ring with 12
     VP9 4K                  7, 4 tasks (95 + 47 = 142) - as V0.0.1
     HEVC up to 1920 x 1080  24 (80 + 21 = 101), 16 (53 + 21 = 74) - 24 is the block's most (MAX_PICS)
     HEVC up to 2560 x 1600  20 (113 + 28 = 141), 16 (90 + 28 = 118), 12 (68 + 28 = 96)
     HEVC 4K                 10 (125 + 43 = 168) - as V0.0.1

   The memory: the console has 198 MB free after the UI's start (2 Dec 2026). The decoders' memory beside the
   pictures comes from the heap, which never shrinks: after a VP9 file it holds VP9's 61 MB for good (the largest of
   these), and a decoder after it finds its own beside-memory in there. The picture block is pages of its own, given
   back when the next decoder needs another size. So the worst case of each set-up is the heap at 61 MB plus its block
   plus the player's few MB: VP9 1440p 13 leaves about 48 MB, HEVC 1440p 20 about 19 MB, HEVC 4K (as V0.0.1) about 7.
   A step is taken only when VDEC_RESERVE (16 MB) stay free beside it (the backends hold a block of that size through
   the decoder's open), else the next. */
int vdec_test_refuse;

int vdec_test_refuse_step(void)
{
	if (vdec_test_refuse <= 0)
		return 0;
	vdec_test_refuse--;
	return 1;
}

int vdec_plan(int codec, int max_w, int max_h, int *pictures)
{
	const long long area = (long long)max_w * (long long)max_h;
	int n = 0;

	if (codec == MP_VCODEC_VP9) {
		if (area <= 1920LL * 1088LL) {
			pictures[n++] = 16;
			pictures[n++] = 0;
		} else if (area <= 2560LL * 1472LL) {
			pictures[n++] = 13;
			pictures[n++] = 0;
		} else
			pictures[n++] = 7;
	} else {
		if (area <= 1920LL * 1088LL) {
			pictures[n++] = 24;
			pictures[n++] = 0;
		} else if (area <= 2560LL * 1600LL) {
			pictures[n++] = 20;
			pictures[n++] = 16;
			pictures[n++] = 0;
		} else
			pictures[n++] = 0;
	}
	return n;
}

/* ---- sizes ----------------------------------------------------------------------------------------------------- */
int vdec_max_size(const mp_track *t, int *max_w, int *max_h)
{
	static const int cls[4][2] = { { 1920, 1080 }, { 2560, 1440 }, { 3840, 2160 }, { 4096, 2304 } };
	int w = t ? t->width : 0, h = t ? t->height : 0, i;

	if (w <= 0 || h <= 0) {
		*max_w = 1920;
		*max_h = 1080;
		return 0;
	}
	for (i = 0; i < 4; i++) {
		if (w <= cls[i][0] && h <= cls[i][1]) {
			*max_w = cls[i][0];
			*max_h = cls[i][1];
			return 0;
		}
		if (h > w && w <= cls[i][1] && h <= cls[i][0]) {   /* portrait: the class turned */
			*max_w = cls[i][1];
			*max_h = cls[i][0];
			return 0;
		}
	}
	*max_w = 4096;
	*max_h = 2304;
	return -1;
}

/* ---- VP9 frame headers (VP9 bitstream specification 6.2: the uncompressed header; annex B: superframes) ---------- */
typedef struct {
	const uint8_t *p;
	int n, pos;                           /* bits */
} bits;

static unsigned bget(bits *b, int k)
{
	unsigned v = 0;

	while (k-- > 0) {
		unsigned x = 0;

		if (b->pos < b->n * 8)
			x = (unsigned)(b->p[b->pos >> 3] >> (7 - (b->pos & 7))) & 1u;
		b->pos++;
		v = v << 1 | x;
	}
	return v;
}

/* one frame's header: shows / key / profile / size / colour; 0, or -1 when it is no VP9 frame */
static int frame_header(const uint8_t *p, int n, vdec_vp9_info *v, int first)
{
	bits b = { p, n, 0 };
	int profile, show_existing, key, show;

	if (n < 1 || bget(&b, 2) != 2)
		return -1;
	profile = (int)bget(&b, 1);
	profile |= (int)bget(&b, 1) << 1;
	if (profile == 3)
		bget(&b, 1);
	show_existing = (int)bget(&b, 1);
	if (show_existing) {
		v->shows = 1;
		if (first)
			v->profile = profile;
		return 0;
	}
	key = bget(&b, 1) == 0;
	show = (int)bget(&b, 1);
	bget(&b, 1);                         /* error_resilient_mode */
	if (show)
		v->shows = 1;
	if (!first)
		return 0;
	v->profile = profile;
	v->key = key;
	if (key) {
		int cs, full = 0;

		if (bget(&b, 8) != 0x49 || bget(&b, 8) != 0x83 || bget(&b, 8) != 0x42)
			return -1;
		v->bit_depth = profile >= 2 ? (bget(&b, 1) ? 12 : 10) : 8;
		cs = (int)bget(&b, 3);
		if (cs != 7) {
			full = (int)bget(&b, 1);
			if (profile == 1 || profile == 3)
				bget(&b, 3);
		} else {
			full = 1;
			if (profile == 1 || profile == 3)
				bget(&b, 1);
		}
		v->color_space = cs;
		v->full_range = full;
		v->width = (int)bget(&b, 16) + 1;
		v->height = (int)bget(&b, 16) + 1;
		if (b.pos > b.n * 8)
			return -1;
	}
	return 0;
}

int vdec_vp9_parse(const uint8_t *p, int n, vdec_vp9_info *v)
{
	int sizes[8], frames = 1, i, off = 0;

	memset(v, 0, sizeof(*v));
	v->color_space = -1;
	v->full_range = -1;
	if (!p || n < 1)
		return -1;
	sizes[0] = n;
	{                                     /* a superframe index at the end: 110mmfff, the sizes, the marker again */
		const uint8_t m = p[n - 1];

		if ((m & 0xE0) == 0xC0) {
			const int k = (m & 7) + 1, mag = ((m >> 3) & 3) + 1, isz = 2 + mag * k;

			if (n >= isz && p[n - isz] == m) {
				int total = 0;

				for (i = 0; i < k; i++) {
					int s = 0, j;

					for (j = 0; j < mag; j++)
						s |= p[n - isz + 1 + i * mag + j] << (8 * j);
					sizes[i] = s;
					total += s;
				}
				if (total <= n - isz) {
					frames = k;
				} else {
					frames = 1;
					sizes[0] = n;
				}
			}
		}
	}
	v->frames = frames;
	for (i = 0; i < frames; i++) {
		if (sizes[i] <= 0 || off + sizes[i] > n)
			return i ? 0 : -1;
		if (frame_header(p + off, sizes[i], v, i == 0) < 0)
			return i ? 0 : -1;
		off += sizes[i];
	}
	return 0;
}

/* ---- the interface --------------------------------------------------------------------------------------------- */
mp_vdec *mp_vdec_open(const mp_track *t, int max_w, int max_h, char *err, int errlen)
{
	char e[256];
	const vdec_ops *ops;
	mp_vdec *d;

	if (!err || errlen <= 0) {
		err = e;
		errlen = (int)sizeof(e);
	}
	err[0] = 0;
	if (!t || t->type != MP_TRACK_VIDEO) {
		snprintf(err, (size_t)errlen, "keine Videospur");
		return NULL;
	}
	if (t->codec == MP_VCODEC_HEVC)
		ops = &vdec_hevc_ops;
	else if (t->codec == MP_VCODEC_VP9)
		ops = &vdec_vp9_ops;
	else {
		snprintf(err, (size_t)errlen, "%s wird noch nicht unterstützt", t->codec_name[0] ? t->codec_name : "Dieses Format");
		return NULL;
	}
	if (max_w <= 0 || max_h <= 0)
		vdec_max_size(t, &max_w, &max_h);
	d = calloc(1, sizeof(*d));
	if (!d || !(d->km = mp_mutex_new())) {
		free(d);
		snprintf(err, (size_t)errlen, "zu wenig Speicher");
		return NULL;
	}
	d->ops = ops;
	d->codec = t->codec;
	d->width = t->width;
	d->height = t->height;
	d->skip_before = INT64_MIN;
	d->bt601 = t->height > 0 && t->height <= 576 && t->width <= 1024;
	d->full_range = 0;
	d->h = ops->open(t, max_w, max_h, err, errlen);
	if (!d->h) {
		if (!err[0])
			snprintf(err, (size_t)errlen, "%s-Decoder startet nicht", ops->codec);
		mp_mutex_free(d->km);
		free(d);
		return NULL;
	}
	mp_log("vdec: %s decoder open for %d x %d (set up for %d x %d)", ops->codec, t->width, t->height, max_w, max_h);
	return d;
}

int mp_vdec_feed(mp_vdec *d, const mp_packet *p)
{
	if (!d || !p || !p->data || p->size <= 0)
		return d ? 0 : -1;
	if (d->codec == MP_VCODEC_VP9) {
		vdec_vp9_info v;

		if (vdec_vp9_parse(p->data, p->size, &v) == 0 && v.key && v.color_space >= 0) {
			const int h = v.height > 0 ? v.height : d->height;

			d->bt601 = v.color_space == 1 || v.color_space == 3 ||
			           (v.color_space == 0 && h > 0 && h <= 576 && v.width <= 1024);
			d->full_range = v.full_range > 0;
		}
	} else if (p->key && p->pts_us != INT64_MIN) {
		mp_mutex_lock(d->km);
		d->keys[d->key_w] = p->pts_us;
		d->key_w = (d->key_w + 1) % KEYS;
		if (d->key_n < KEYS)
			d->key_n++;
		mp_mutex_unlock(d->km);
	}
	return d->ops->feed(d->h, p->data, p->size, p->pts_us, p->key);
}

void mp_vdec_end_of_stream(mp_vdec *d)
{
	if (d)
		d->ops->end(d->h);
}

static int was_key(mp_vdec *d, int64_t pts)
{
	int i, k = 0;

	if (pts == INT64_MIN)
		return 0;
	mp_mutex_lock(d->km);
	for (i = 0; i < d->key_n && !k; i++)
		k = d->keys[i] == pts;
	mp_mutex_unlock(d->km);
	return k;
}

int mp_vdec_get(mp_vdec *d, mp_vframe *f)
{
	if (!d || !f)
		return -2;
	for (;;) {
		int r;

		memset(f, 0, sizeof(*f));
		f->key = -1;
		r = d->ops->get(d->h, f);
		if (r != 1)
			return r;
		d->held++;
		if (d->skip_before != INT64_MIN && f->pts_us != INT64_MIN && f->pts_us < d->skip_before) {
			d->ops->release(d->h, f);    /* (before the seek target: decoded, not shown) */
			d->held--;
			d->seek_skipped++;
			continue;
		}
		if (f->key < 0)
			f->key = was_key(d, f->pts_us);
		f->index = d->index++;
		f->planes.bt601 = d->bt601;
		f->planes.full_range = d->full_range;
		return 1;
	}
}

void mp_vdec_release(mp_vdec *d, const mp_vframe *f)
{
	if (!d || !f)
		return;
	d->ops->release(d->h, f);
	if (d->held > 0)
		d->held--;
}

int mp_vdec_flush(mp_vdec *d)
{
	int r;

	if (!d)
		return -1;
	if (d->held)
		mp_log("vdec: flush with %d picture(s) still held - the contract wants none", d->held);
	r = d->ops->flush(d->h);
	d->held = 0;
	d->index = 0;
	d->skip_before = INT64_MIN;
	mp_mutex_lock(d->km);
	d->key_n = d->key_w = 0;
	mp_mutex_unlock(d->km);
	return r;
}

void mp_vdec_skip_before(mp_vdec *d, int64_t pts_us)
{
	if (!d)
		return;
	d->skip_before = pts_us;
	if (d->ops->skip_hint)
		d->ops->skip_hint(d->h, pts_us);
}

void vdec_clock_hint(mp_vdec *d, int64_t clock_us)
{
	if (d && d->ops->skip_hint && clock_us != INT64_MIN)
		d->ops->skip_hint(d->h, clock_us + 100000);
}

int vdec_decoder_skipped(mp_vdec *d)
{
	vdec_info i;

	if (!d)
		return 0;
	memset(&i, 0, sizeof(i));
	d->ops->info(d->h, &i);
	return i.skipped;
}

int vdec_held(const mp_vdec *d)
{
	return d ? d->held : 0;
}

int vdec_seek_skipped(const mp_vdec *d)
{
	return d ? d->seek_skipped : 0;
}

void mp_vdec_picture_memory(mp_vdec *d, void **base, size_t *size)
{
	if (base)
		*base = NULL;
	if (size)
		*size = 0;
	if (d && base && size)
		d->ops->memory(d->h, base, size);
}

const char *mp_vdec_error(const mp_vdec *d)
{
	const char *e;

	if (!d)
		return "kein Decoder";
	e = d->ops->error(d->h);
	return e ? e : NULL;
}

void mp_vdec_stats_line(const mp_vdec *d, char *buf, int len)
{
	vdec_info i;

	if (!buf || len <= 0)
		return;
	buf[0] = 0;
	if (!d)
		return;
	memset(&i, 0, sizeof(i));
	d->ops->info(d->h, &i);
	if (i.entropy + i.pixel > 0)
		snprintf(buf, (size_t)len, "%s | %d + %d SPEs | %.1f fps | %d Bilder", i.name, i.entropy, i.pixel, i.fps,
		         i.buffers);
	else
		snprintf(buf, (size_t)len, "%s | %.1f fps | %d Bilder", i.name, i.fps, i.buffers);
}

void mp_vdec_close(mp_vdec *d)
{
	if (!d)
		return;
	if (d->held)
		mp_log("vdec: close with %d picture(s) still held", d->held);
	d->ops->close(d->h);
	mp_mutex_free(d->km);
	free(d);
}
