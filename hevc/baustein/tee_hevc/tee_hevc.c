/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/ps3/source/tee_hevc.c; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - see tee_hevc.h. The decoder's PPU side: hevc/common's hevc_dec with pictures in flight (hevc_dec.h,
   hevc_dec_set_async) and the scheduler of the SPU programs spu_entropy (hevc_ejob.h) and spu_pixel (hevc_pjob.h):

     thevc_feed (the app's thread)  -> bytes in the input ring
     the decoder's thread           -> NAL units -> hevc_dec (headers, POC, RPS, DPB, output order), its hooks queue
                                       the jobs: per slice segment an entropy job, per picture one pixel job or one per
                                       band of CTB rows; the jobs to the SPEs; finished pictures -> hevc_dec ->
                                       the output queue
     thevc_get_picture / _release   <- the app's display thread

   The three talk through single-writer rings (one side writes an index, the other reads it) and thp_wake, as TEE
   VP9's tee_vp9.c; there is no lock. Everything else is the decoder thread's alone.

   Dependencies (never violated - the dispatch checks them, the SPU programs wait only for what is already running):
     - entropy: a picture's slice segments one after the other (each starts where the one before ended in the
       records and takes its boundary state, hevc_ejob.h), on the SPE that ran the one before when it is free; a
       picture's first slice segment once its records have room (reserved in decoding order: a younger picture takes
       room only while the most one picture may need stays free for the oldest), every slice segment once its
       collocated picture's TMVP motion is complete - or (leaf 1.5.2, entropy progress lines) once every slice job of
       the collocated picture is sent and the one not answered yet runs at the head of its SPE's queue: the job then
       follows that picture's line CTB row by CTB row (hevc_ejob.h: col_prog_ea; config col_wait 1: the old rule). A
       job whose wait gave up (HEVC_ERES_TIMEOUT, the SPU's time limit) runs again once the collocated picture's
       entropy work is done. Several pictures at a time on the entropy SPEs. A slice segment whose records outgrow the
       room its picture's slice data suggested runs again once the room is records_per_picture.
     - pixel: once the picture's entropy work is done. A job that reads a reference picture still being made gets its
       progress line (hevc_pjob.h: the SPU program polls it before each reference window) - only when all of that
       picture's pixel jobs are sent and those not done yet run on an SPE (at the head of its queue): what a running
       job waits for is always running. Bands (thevc_config.bands): the job of a band follows the one above it
       (above_prog_ea) once that one runs; the picture's own progress line is then written by this thread as its bands
       finish in order (a band's own line may run ahead of the band above, so it is no line for others). The SPU
       program waits on the band above's line before each of its rows, and that line ends at the band above's last
       row: when a band is done this thread sets its line to "all done", so that the rows after the first of a band of
       several rows go on (they wait for the band above to be done - its last row runs beside the band's first).
     - a pixel job whose progress wait gave up (HEVC_PRES_TIMEOUT: the SPU's spin limit) makes its picture run again
       as one whole job once all its jobs answered and its references are complete - the same samples again, so
       whoever followed its progress line read nothing wrong.
   Buffers: a picture buffer (planes, TMVP motion, the pixel and the entropy progress line) is counted: hevc_dec's
   hold (DPB slot, output order), the pictures in flight that read it (reference, collocated), the output queue and
   the app. It is reused only at 0. (leaf 1.5.2) The picture block is carved by the stream's own size: slots of one
   buffer of that size each, as many as fit (at most MAX_PICS), so a stream smaller than max_width x max_height gets
   more buffers (DPBs up to 16). When the size changes (an IRAP picture of another SPS) the block is carved anew; the
   slots of the new size that overlap buffers of the old size still held (in flight, waiting for output, the app's)
   come free as those are given back - the new picture waits for a slot (W_BUFFERS) until the old pictures of the
   DPB it empties are out (hevc_dec_peek_picture / hevc_dec_holds_for_output tell which stay held). Records, slice
   data and jobs come from pools allocated in thevc_open; the next NAL unit is parsed only when what it may need is
   there (a picture buffer, a slot for a picture in flight, room for its slice data, an entropy job) - so hevc_dec
   never meets a full pool. A picture whose next one cannot be parsed yet is ended at once (hevc_dec_end_picture: its
   pixel work need not wait for the next one's buffer), so is a picture at the end of an MP4 / MKV sample.
   SPEs (leaf 1.5.2): each SPE runs the entropy or the pixel program; with fixed_split 0 the split follows the
   stream's load. (leaf 1.5.5) Only the steady state decides: the SPE time a picture needs of each program is kept per
   kind of picture (inter, intra: running means of the entropy work and of the pixel time with its waits for
   reference rows - the pixel side as it runs when it is the slower), the mix weighted by the share of intra
   pictures; the first SPLIT_SKIP inter pictures (an IDR's first P / B pictures) are not counted, and no look comes
   before SPLIT_MIN inter pictures (an intra-only stream: SPLIT_MIN intra pictures). Every SPLIT_EVERY decoded
   pictures: when a split one SPE away promises at least SPLIT_GAIN more pictures a second, it is tried - only after
   SPLIT_WIN pictures of one kind (no intra picture among inter ones), whose work rate of the side the trial gives an
   SPE to (its SPEs' work over the wall time) is kept; after the switch and SPLIT_SETTLE pictures, the same rate over
   SPLIT_WIN pictures of the same kind decides: at least SPLIT_KEEP % of the one before keeps the trial, else the split
   goes back and no trial of that kind follows for SPLIT_LOCK pictures (a flush during a trial puts the split before it
   back). While a side is the limit, its work rate is the pictures a second times its work a picture: the same for a
   harder or an easier passage, more only when that side gets more done (leaf 1.5.6; 1.5.5 compared all SPEs' use,
   which a passage with more pixel work raises while the entropy side alone sets the pace). (leaf 1.5.6) Before the
   model: when the busy shares of the last two looks show one side saturated (SAT_BUSY %) and the other with room
   (ROOM_BUSY %), one SPE of the side with room swings - it follows the pictures that wait between the sides
   (swing_step) - a fractional split for a stream between 1 + 5 and 2 + 4; that is a trial too, judged the same way. An SPE that changes its program gets
   no new jobs, then is stopped (thp_spe_stop) and started with the other program (thp_spe_start); "tee_hevc split"
   lines say why, how long it took and how the trial ended (a swinging SPE's switches are counted, not logged).
   No busy waiting: the thread waits in thp_wait (an SPE's answer, a wake-up of another thread, a time limit). An SPE
   that does not answer within timeout_ms stops the decoder with an error (thevc_close terminates it); a job's error
   stops it too, the picture named. Then every progress line of the pictures in flight is set to "complete", so that
   no SPU program waits for rows that will not come.

   Only thp_plat.h is used from the system: the same file builds for the PS3 (thp_plat_ps3.c) and for the Mac
   (hevc/mac/th_plat_mac.c: the SPEs as worker processes). No floating point in the decoder thread's log lines (TEE
   VP9's lesson: PSL1GHT's newlib keeps the per-thread memory of %f conversions after the thread ends).

   THP_COMMON: hevc_bits.c hevc_ps.c hevc_sh.c hevc_sei.c hevc_dpb.c hevc_dec.c md5.c hevc_avail.c hevc_cabac.c
   THP_COMMON: hevc_ctu.c hevc_mv.c hevc_bs.c hevc_recon.c hevc_intra.c hevc_tr.c hevc_inter.c hevc_dbk.c hevc_sao.c */
#include "tee_hevc.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hevc_bits.h"
#include "hevc_dec.h"
#include "hevc_dpb.h"
#include "hevc_ejob.h"
#include "hevc_pjob.h"
#include "hevc_ps.h"
#include "hevc_px.h"
#include "thp_plat.h"

/* the SPU programs' ELF images */
#if defined(THEVC_IMAGES_APP)                /* the test application: bin2o's arrays of build/spu (its Makefile) */
#include <ppu-types.h>                       /* (u8, u32 of bin2o's headers) */
#include "spu_entropy_bin.h"
#include "spu_pixel_bin.h"
#define IMAGE_ENTROPY ((const void *)spu_entropy_bin)
#define IMAGE_PIXEL   ((const void *)spu_pixel_bin)
#elif defined(THEVC_IMAGES_NONE)             /* the Mac: the workers have the programs (th_plat_mac.c) */
#define IMAGE_ENTROPY ((const void *)"spu_entropy")
#define IMAGE_PIXEL   ((const void *)"spu_pixel")
#else                                        /* the building block: thevc_spu_images.c */
extern const uint8_t thevc_spu_entropy[], thevc_spu_pixel[];
#define IMAGE_ENTROPY ((const void *)thevc_spu_entropy)
#define IMAGE_PIXEL   ((const void *)thevc_spu_pixel)
#endif

#define MAX_PICS      24                     /* picture buffers of one size */
#define NBUF          (2 * MAX_PICS)         /* buffer entries: the current size's, an earlier size's still held */
#define MAX_FLIGHT    16                     /* pictures in flight */
#define SPLIT_EVERY   16                     /* decoded pictures between two looks at the split (fixed_split 0) */
#define SPLIT_SKIP    16                     /* (leaf 1.5.5) the first inter pictures, not counted in the load */
#define SPLIT_MIN     48                     /* inter pictures before the first look (SPLIT_SKIP of them not counted) */
#define SPLIT_GAIN    110                    /* % a split must promise over the current one before it is tried */
#define SPLIT_WIN     32                     /* pictures whose SPE use a trial compares (none of them intra) */
#define SPLIT_SETTLE  16                     /* pictures after a switch before its window starts */
#define SPLIT_KEEP    103                    /* % of the SPE use before that keeps a trial */
#define SPLIT_LOCK    1024                   /* pictures without a trial of that kind after its verdict */
#define SAT_BUSY      95                     /* (leaf 1.5.6) % busy: a side is saturated ... */
#define ROOM_BUSY     90                     /* ... and the other has room: one SPE swings (a trial) */
#define REC_LEARN     8                      /* pictures of a kind before the records' room follows what they took */
#define MAX_EJOBS     64                     /* slice segments parsed and not done */
#define OUTQ          64                     /* pictures for the app (each holds a buffer: >= 2 x MAX_PICS, so that
                                                the stale ones of before a flush leave room) */
#define RELQ          64
#define INQ           1024                   /* fed pieces not parsed */
#define POOL_BLOCKS   (MAX_FLIGHT * 2 + MAX_EJOBS + 8)
#define RETRY_JOB     1023                   /* the job index of a picture's whole-picture repeat */
#define ANSWER_DIED   THP_ANSWER(0xFFFF, 0xEE)   /* (th_plat_mac.c: a worker that died) */
#define NO_PROG       0x7FFFFFFFu            /* a progress line that lets every wait through */

enum { JS_NONE = 0, JS_QUEUED, JS_RUNNING, JS_DONE, JS_FAILED };
enum { W_INPUT, W_BUFFERS, W_FLIGHT, W_POOLS, W_BUSY, W_PPU, W_N };

/* ---- pools of byte ranges (records, slice data): blocks in use, places found beside them ------------------------- */
typedef struct {
	uint8_t *base;
	uint32_t cap, next;                      /* next: where the newest block ended (the ring's order) */
	uint32_t off[POOL_BLOCKS], len[POOL_BLOCKS];
	int used[POOL_BLOCKS];
	uint32_t inuse;
} pool_t;

/* a place for need bytes (128-byte multiples) beside the blocks in use: behind the newest first, then from the start,
   then behind any other block. The block's number or -1 */
static int pool_alloc(pool_t *p, uint32_t need, uint32_t *at)
{
	uint32_t cand[POOL_BLOCKS + 2];
	int nc = 0, b = -1;

	need = (need + 127) & ~127u;
	if (!need || need > p->cap)
		return -1;
	for (int i = 0; i < POOL_BLOCKS && b < 0; i++)
		if (!p->used[i])
			b = i;
	if (b < 0)
		return -1;
	cand[nc++] = p->next;
	cand[nc++] = 0;
	for (int i = 0; i < POOL_BLOCKS; i++)
		if (p->used[i])
			cand[nc++] = p->off[i] + p->len[i];
	for (int c = 0; c < nc; c++) {
		const uint32_t s = cand[c];
		int ok = s + need <= p->cap && s + need > s;

		for (int i = 0; i < POOL_BLOCKS && ok; i++)
			if (p->used[i] && s < p->off[i] + p->len[i] && p->off[i] < s + need)
				ok = 0;
		if (ok) {
			p->used[b] = 1;
			p->off[b] = s;
			p->len[b] = need;
			p->next = s + need;
			p->inuse += need;
			*at = s;
			return b;
		}
	}
	return -1;
}

static void pool_free(pool_t *p, int b)
{
	if (b < 0 || !p->used[b])
		return;
	p->used[b] = 0;
	p->inuse -= p->len[b];
}

/* the block shrinks to len (or grows in place when the room behind it is free): 0, or -1 (it stays as it was) */
static int pool_resize(pool_t *p, int b, uint32_t len)
{
	len = (len + 127) & ~127u;
	if (!len)
		len = 128;
	if (len > p->len[b]) {
		const uint32_t s = p->off[b];

		if (s + len > p->cap)
			return -1;
		for (int i = 0; i < POOL_BLOCKS; i++)
			if (i != b && p->used[i] && s < p->off[i] + p->len[i] && p->off[i] < s + len)
				return -1;
	}
	p->inuse = p->inuse - p->len[b] + len;
	p->len[b] = len;
	if (p->off[b] + len > p->next || p->next == p->off[b] + p->len[b])
		p->next = p->off[b] + len;
	return 0;
}

static void pool_reset(pool_t *p)
{
	memset(p->used, 0, sizeof(p->used));
	p->next = 0;
	p->inuse = 0;
}

/* ---- the decoder's state ---------------------------------------------------------------------------------------- */
typedef struct {
	uint8_t *mem;                            /* planes (hevc_px.h layout for the stream's size); NULL: no slot */
	hevc_colmv *col;                         /* TMVP motion */
	hevc_pprog *prog;                        /* the picture's progress line (pixel) */
	hevc_eprog *eprog;                       /* (leaf 1.5.2) its entropy progress line (TMVP motion) */
	uint32_t off, bytes;                     /* its place in the picture block */
	uint32_t lay;                            /* the carving it belongs to (d->lay_gen: the current one) */
	int slot;                                /* its slot in that carving */
	int refs;                                /* holders (see the top); 0: free */
	int dec;                                 /* hevc_dec holds it (pic_get .. pic_put) */
	int making;                              /* the flight that makes it (-1: complete or none) */
	int64_t pts;
	int poc, w, h;
	uint32_t decode_index;
	int sy, sc;                              /* strides */
	int gen;
} pbuf;

typedef struct {
	hevc_ejob *job;
	hevc_eres *res;
	int used;
	int flight;
	int slice_idx;
	uint32_t seg_addr;
	int data_blk;                            /* its slice data in the slice pool */
	uint32_t data_len;
	int spe;                                 /* the SPE it was sent to, -1 */
} ejob_t;

typedef struct {
	int used;
	uint32_t seq;                            /* decoding order since thevc_open */
	uint32_t pic_seq;                        /* for the entropy program's boundary state (never reused) */
	uint32_t decode_index;
	int poc;
	int64_t pts;
	int buf;
	unsigned slice_types;                    /* bit 0 B, 1 P, 2 I */
	int nal_type;
	int pic_w, pic_h, pic_w_ctb, pic_h_ctb, log2_ctb, pic_size_ctb;
	uint64_t t_first;                        /* its first job sent (thp_ticks) */
	/* entropy */
	int eq[MAX_EJOBS], eq_head, eq_n;        /* its slice jobs not sent yet, in order */
	int nslices;                             /* handed over by hevc_dec */
	int px_have;                             /* the pixel hook came: nslices is final */
	int e_out;                               /* its slice job out on an SPE (ejob), -1 */
	int e_spe;                               /* the SPE that ran its last slice job */
	int e_done;
	uint32_t next_ctb;                       /* where the next slice segment starts */
	uint32_t data_bytes;                     /* its slice data */
	int col_buf;                             /* the collocated picture (held until its entropy is done), -1 */
	int col_flight;                          /* ... its flight while that one's entropy was not done, -1 */
	uint32_t col_seq;
	int col_retry;                           /* (leaf 1.5.2) a job's wait on the collocated picture's line gave up: its
	                                            slices go only once that picture's entropy is done */
	int rec_blk;                             /* its records in the records pool, -1 */
	uint32_t rec_off, rec_cap, rec_len;
	int grow;                                /* its records outgrew their room: more room, then its slice again */
	int ent_done;
	uint64_t e_work, p_work;                 /* (leaf 1.5.2) its jobs' ticks without their waits for other pictures */
	/* pixel */
	int nref, ref_buf[HEVC_MAX_DPB];         /* reference pictures (held) */
	int slot_buf[HEVC_MAX_DPB];              /* the buffer behind each DPB slot of its pixel job, -1 */
	int banded, njobs, j_next, j_done, j_out;
	uint8_t *jst;                            /* JS_* per job */
	uint8_t *jspe;                           /* the SPE of each job */
	uint32_t *jseq;                          /* the seq of each job */
	int band_rows;
	uint32_t *rowoff;                        /* [pic_h_ctb + 1] the CTB rows in its records */
	uint32_t *boff;                          /* [njobs] where each band's records are in the records pool */
	int bands_ready;                         /* the band records laid out (16-byte aligned) */
	int rows_done;                           /* the bands done in order from the top */
	int retry, retry_out, retry_done;
	uint32_t retry_seq;
	int retry_spe;
	hevc_pjob *pj;                           /* [jobs_max + 1]: the bands, then the whole-picture job */
	hevc_pres *pr;
	hevc_pprog *rowprog;                     /* the bands' own progress lines */
	hevc_pslice *pslices;
	hevc_pinter *pinter;
	hevc_scaling *scaling;
	uint8_t *carry;
	uint8_t *bnd;
	uint64_t e_ticks, p_ticks;
} flight_t;

typedef struct {
	int kind;                                /* 0 entropy, 1 pixel, -1 none (its program did not start again) */
	int drain;                               /* (leaf 1.5.2) it changes its program: no new jobs until it has none */
	int q[2], qn;                            /* jobs sent, oldest first: entropy: ejob index; pixel: flight << 10 | job */
	uint64_t t_head;                         /* when the oldest job came to the head */
	uint64_t busy_from, busy;                /* ticks with a job */
	uint64_t spu_ticks;                      /* its program's own count (decrementer ticks) */
	uint32_t jobs;
	uint64_t kind_from, ent_time;            /* since when it runs its program; ticks it ran the entropy program */
	uint64_t t_started;                      /* its program started (a switch): the first answer's latency is logged */
	uint64_t t_first_send;
	int first_pending;                       /* 1: started by a switch, its first job not sent / answered yet */
	int swing;                               /* (leaf 1.5.6) it swings between the programs (one SPE at most) */
	uint32_t sw_jobs;                        /* jobs answered since its last switch */
} spe_t;

typedef struct {
	uint32_t off, size;
	int64_t pts;
} inchunk;

typedef struct {
	int buf, gen, index, poc, w, h;
	int64_t pts;
	uint32_t decode_index;
	const uint8_t *y, *u, *v;                /* the cropped picture's planes */
} outpic;

struct thevc {
	thevc_config c;
	char err[200];
	volatile int failed, hung;
	void *thread;
	volatile int cmd_close, cmd_flush, flush_ack, eos, drained;
	volatile int gen;
	int stopping;                            /* an error, a flush or the close: no picture goes out any more */
	int nspe, queue, pqueue, nflight, npics, bands, band_rows, ref_wait, col_wait;
	int mw, mh;                              /* the largest size (max rounded up to 64) */
	int jobs_max;                            /* pixel jobs a picture may have (CTB 16 rows) */
	double mhz;
	int prog_e, prog_p;
	uint32_t eprog_limit;                    /* the entropy program's limit of a wait on a progress line (ticks) */

	/* memory */
	uint8_t *pic_mem;
	size_t pic_bytes, buf_bytes;             /* the picture block; a buffer of the largest size */
	int pic_own;
	uint8_t *fl_mem, *ej_mem;
	size_t fl_bytes, mem_total;
	pbuf buf[NBUF];
	/* (leaf 1.5.2) the carving of the picture block: lay_n slots of lay_bytes for pictures of lay_w x lay_h */
	int lay_w, lay_h, lay_n;
	uint32_t lay_bytes, lay_base, lay_gen;
	int lay_changes;
	flight_t fl[MAX_FLIGHT];
	ejob_t ej[MAX_EJOBS];
	pool_t rec, slc;
	uint32_t rec_pp;                         /* the most one picture's records may take */
	double rec_k[2];                         /* (leaf 1.5.2) record bytes per byte of rec_base, the most of the last
	                                            pictures (not intra / intra), and how many pictures taught it */
	int rec_n[2];
	spe_t spe[THP_MAX_SPES];
	/* (leaf 1.5.2) the split: the SPEs' programs (spe[].kind), the load seen */
	int fixed_split, switch_every, split_start_e, split_try;
	int switches, switch_dir;
	uint32_t split_pics, split_last;         /* decoded pictures; at the last forced switch */
	uint32_t split_next;                     /* decoded pictures at the next look at the split */
	/* (leaf 1.5.5) the load per kind of picture (0 inter, 1 intra): running means of a picture's entropy work, pixel
	   work and pixel time with its waits for other pictures' rows (SPU ticks) */
	struct {
		double e, p, pb;
		uint32_t n;
	} load[2];
	/* the last SPLIT_WIN decoded pictures: their work, when they were complete, whether intra (the SPEs' use) */
	double win_ework[SPLIT_WIN], win_pwork[SPLIT_WIN];
	uint64_t win_t[SPLIT_WIN];
	uint8_t win_intra[SPLIT_WIN];
	int win_n, win_at;
	uint32_t inter_seen;                     /* inter pictures decoded (the first SPLIT_SKIP not in the load) */
	int split_state;                         /* SPLIT_IDLE, SPLIT_TRIAL */
	double trial_before;                     /* the SPEs' use before a trial (0 .. 1) */
	int trial_side;                          /* (leaf 1.5.6) the side the trial gives an SPE to: 0 entropy, 1 pixel */
	double trial_rate;                       /* that side's work before it, SPEs' worth (work ticks / wall ticks) */
	uint64_t swing_ticks, swing_max;         /* the swinging SPE's switches: their time, the longest */
	int trial_kind;                          /* its window's pictures: 0 inter, 1 intra (an intra-only stream) */
	int trial_from;                          /* the entropy SPEs before it */
	uint32_t trial_at;                       /* decoded pictures when it began (its settling counts from here) */
	int trials, trials_kept;
	int trial_swing;                         /* (leaf 1.5.6) the trial is a swinging SPE, not a split one SPE away */
	uint32_t lock_up, lock_down, lock_swing; /* no trial of that kind before this many decoded pictures */
	int swing_k, swing_base;                 /* the swinging SPE (-1 none) and the program it goes back to */
	uint32_t swing_switches;                 /* its switches (counted in switches too) */
	uint32_t swing_sw0;                      /* ... when its trial began */
	uint64_t swing_t0, swing_ent0;           /* when its trial began; its entropy ticks then */
	uint64_t look_busy[2][THP_MAX_SPES];     /* the SPEs' busy ticks at the last two looks (their shares between) */
	uint64_t look_t[2];
	int look_sw[2], look_n;                  /* switches at those looks; looks kept (0 .. 2) */
	int swing_allowed;                       /* thevc_config.swing >= 0 */
	uint64_t switch_ticks;

	/* hevc_dec */
	hevc_dec *dec;
	hevc_err derr;
	int cur_flight;                          /* the picture hevc_dec hands over now, -1 */
	int64_t cur_pts;
	uint32_t seq, pic_seq, fl_seq;
	int started;                             /* pictures begun since open / flush */
	int stop_input;                          /* max_pictures reached: nothing more parsed */
	int flushed_dec;                         /* hevc_dec_flush done (the end of the stream) */
	uint8_t *hvcc;
	size_t hvcc_size;
	int nal_len_size;                        /* length-prefixed samples (hvcC): 1, 2 or 4; 0: Annex B */
	unsigned held;                           /* why parsing stopped (1 << W_*) */
	char why[120];                           /* what a hook of hevc_dec refused (its text for the error) */

	/* the input: pieces in a byte ring, oldest first */
	uint8_t *inbuf;
	uint32_t in_cap, ring_w;                 /* ring_w: the feeder's */
	inchunk inq[INQ];
	volatile uint32_t in_w;                  /* the feeder's: pieces fed */
	volatile uint32_t in_done;               /* the decoder's: pieces whose bytes are free again */
	uint32_t in_pos;                         /* the decoder's: bytes of piece in_done read */
	int fed_any;
	/* Annex B: the NAL unit being put together */
	uint8_t *nal;
	uint32_t nal_cap, nal_len, zeros;
	int in_nal, have_nal;
	int64_t nal_pts, next_pts;

	/* the output: pictures for the app */
	outpic outq[OUTQ];
	volatile uint32_t out_w, out_r;          /* the decoder writes, the app reads */
	struct {
		int buf, gen;
	} relq[RELQ];
	volatile uint32_t rel_w, rel_r;          /* the app writes, the decoder reads */
	int pic_index;
	int app_holds;                           /* pictures in the output queue or with the app */
	volatile int size_w, size_h;

	/* statistics (since open / flush; the decoder thread writes, anyone reads) */
	volatile int st_pictures, st_decoded, st_retries, st_hash_checked, st_hash_mismatch, st_rec_grows;
	volatile int st_eretries, st_follows;
	volatile double st_e_ticks, st_p_ticks;
	volatile double st_t[W_N];
	volatile double st_px_refs, st_px_rows, st_px_rec, st_e_prog;
	volatile uint64_t st_t0, st_t1;          /* the first feed, the last picture decoded (thp_ticks) */
	uint64_t t_end;
	int flushes;
	int pending_end;                         /* (leaf 1.5.2) a picture's end to give hevc_dec (hevc_dec_end_picture) */
	int hook_moved;                          /* the pixel hook ran outside parse_step's own count: work to send */
};

static void fail(thevc *d, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static void fail(thevc *d, const char *fmt, ...)
{
	va_list ap;

	if (d->failed)
		return;
	va_start(ap, fmt);
	vsnprintf(d->err, sizeof(d->err), fmt, ap);
	va_end(ap);
	thp_sync();
	d->failed = 1;
	thp_log("TEE HEVC stops: %s", d->err);
}

static const char *code_name(int code)
{
	switch (code) {
	case HEVC_E_BITSTREAM: return "bitstream";
	case HEVC_E_UNSUPPORTED: return "unsupported";
	case HEVC_E_MEMORY: return "memory";
	case HEVC_E_STATE: return "state";
	default: return "error";
	}
}

static const char *kind_name(int kind)
{
	return kind == 0 ? "entropy" : kind == 1 ? "pixel" : "none";
}

/* bytes as MB with one decimal, integers only (see the top) */
static const char *mb_text(char buf[24], unsigned long long bytes)
{
	const unsigned long long t = (bytes * 10 + (1u << 19)) >> 20;

	snprintf(buf, 24, "%llu.%llu", t / 10, t % 10);
	return buf;
}

/* ---- configuration and memory -------------------------------------------------------------------------------- */
void thevc_default(thevc_config *c)
{
	memset(c, 0, sizeof(*c));
	c->entropy_spes = 1;                     /* (leaf 1.5.2: the split follows the load from there) */
	c->pixel_spes = 5;
	c->max_width = 1920;
	c->max_height = 1080;
}

static int r64(int v)
{
	return (v + 63) & ~63;
}

static int big4k(const thevc_config *c)
{
	return (size_t)r64(c->max_width) * (size_t)r64(c->max_height) > 2560u * 1600u;
}

static int cfg_pictures(const thevc_config *c)
{
	const int n = c->pictures ? c->pictures :
	              (size_t)r64(c->max_width) * (size_t)r64(c->max_height) <= 1920u * 1088u ? 16 : big4k(c) ? 10 : 12;

	return n < 6 ? 6 : n > MAX_PICS ? MAX_PICS : n;
}

static int cfg_flight(const thevc_config *c)
{
	const int n = c->flight ? c->flight : 8;   /* (leaf 1.5.2: 8 at 4K too - five pixel SPEs and the entropy one) */

	return n < 2 ? 2 : n > MAX_FLIGHT ? MAX_FLIGHT : n;
}

static uint32_t cfg_input(const thevc_config *c)
{
	return c->input_bytes ? (c->input_bytes + 127) & ~127u : big4k(c) ? 6u << 20 : 4u << 20;
}

static uint32_t cfg_slices(const thevc_config *c)
{
	return c->slice_bytes ? (c->slice_bytes + 127) & ~127u : big4k(c) ? 6u << 20 : 3u << 20;
}

static uint32_t cfg_rec_pp(const thevc_config *c)
{
	const size_t area = (size_t)r64(c->max_width) * (size_t)r64(c->max_height);
	size_t v = c->records_per_picture ? c->records_per_picture : area * 3 / 2;

	if (!c->records_per_picture) {
		if (v < (2u << 20))
			v = 2u << 20;
		if (v > (8u << 20))
			v = 8u << 20;
	}
	return (uint32_t)((v + 127) & ~(size_t)127);
}

static uint32_t cfg_records(const thevc_config *c)
{
	const uint32_t pp = cfg_rec_pp(c);
	size_t v = c->records_bytes ? c->records_bytes : (size_t)pp * 3;

	if (v < pp)
		v = pp;
	return (uint32_t)((v + 127) & ~(size_t)127);
}

static size_t a128(size_t v)
{
	return (v + 127) & ~(size_t)127;
}

/* a picture buffer of a w x h picture: the planes, the TMVP motion, the pixel and the entropy progress line */
static size_t col_bytes(int w, int h)
{
	return a128((size_t)((w + 15) / 16) * (size_t)((h + 15) / 16) * sizeof(hevc_colmv));
}

static size_t buf_size(int w, int h)
{
	return a128(hevc_px_pic_bytes(w, h)) + col_bytes(w, h) + sizeof(hevc_pprog) + sizeof(hevc_eprog);
}

static int jobs_max_of(int mh)
{
	return (mh + 15) / 16;                   /* CTB rows at CTB 16 */
}

/* one flight's memory: the pixel jobs and their results (the bands and the whole one), the bands' progress lines, the
   slice tables, the scaling factors, the carry area, the entropy boundary state, the row and band tables */
static size_t flight_size(int mw, int mh)
{
	const int jm = jobs_max_of(mh);

	return a128(sizeof(hevc_pjob) * (size_t)(jm + 1)) + a128(sizeof(hevc_pres) * (size_t)(jm + 1)) +
	       a128(sizeof(hevc_pprog) * (size_t)jm) + a128(sizeof(hevc_pslice) * HEVC_MAX_SLICES) +
	       a128(sizeof(hevc_pinter) * HEVC_MAX_SLICES) + a128(sizeof(hevc_scaling)) +
	       a128(HEVC_PCARRY_BYTES(mw, (mw + 15) / 16)) + a128(HEVC_EJOB_BND_BYTES) + a128(4 * (size_t)(jm + 1)) * 3 +
	       a128((size_t)(jm + 1) * 2);
}

size_t thevc_picture_memory_size(const thevc_config *c)
{
	const size_t n = (size_t)cfg_pictures(c) * buf_size(r64(c->max_width), r64(c->max_height));

	return (n + 0xFFFFF) & ~(size_t)0xFFFFF;
}

size_t thevc_memory_size(const thevc_config *c)
{
	const int mw = r64(c->max_width), mh = r64(c->max_height);
	size_t n = c->picture_memory ? 0 : thevc_picture_memory_size(c);

	n += cfg_records(c) + cfg_slices(c);
	n += cfg_input(c) + cfg_input(c) / 2;    /* the ring, the NAL unit being put together */
	n += flight_size(mw, mh) * (size_t)cfg_flight(c);
	n += (a128(sizeof(hevc_ejob)) + a128(sizeof(hevc_eres))) * MAX_EJOBS;
	n += a128(sizeof(thevc)) + (c->hvcc ? c->hvcc_size : 0);
	return n;
}

/* ---- buffers ------------------------------------------------------------------------------------------------------ */
static void buf_ref(thevc *d, int b)
{
	if (b >= 0 && b < NBUF)
		d->buf[b].refs++;
}

static void buf_unref(thevc *d, int b)
{
	if (b < 0 || b >= NBUF)
		return;
	if (d->buf[b].refs <= 0) {
		fail(d, "picture buffer %d given back once too often", b);
		return;
	}
	if (--d->buf[b].refs == 0 && d->buf[b].lay != d->lay_gen)
		d->buf[b].mem = NULL;                /* (a buffer of an earlier carving: its entry is free, its room too) */
}

static void *handle_of(int b)
{
	return (void *)(uintptr_t)(b + 1);
}

static int buf_of(const thevc *d, const void *h)
{
	const uintptr_t v = (uintptr_t)h;

	(void)d;
	return v >= 1 && v <= (uintptr_t)NBUF ? (int)v - 1 : -1;
}

/* ---- (leaf 1.5.2) the carving of the picture block ------------------------------------------------------------------
   The current carving: lay_n slots of lay_bytes from lay_base on. A slot is taken while a buffer entry of the current
   carving with that slot is held, blocked while a held buffer of an earlier carving overlaps it. A new carving starts
   at 0 or right behind a buffer still held - where most of its slots are free now (the lowest such place) -, so that
   pictures of the old size the app or the output queue still hold block as few slots of the new size as they can. */
static int lay_count(const thevc *d, uint32_t base, uint32_t bytes)
{
	const size_t n = bytes && base < d->pic_bytes ? (d->pic_bytes - base) / bytes : 0;

	return n > MAX_PICS ? MAX_PICS : (int)n;
}

/* slot k of carving gen (slots of bytes from base) is free: no held buffer in it (a buffer marked in going counts as
   given back) */
static int slot_free(const thevc *d, uint32_t gen, uint32_t base, uint32_t bytes, int k, const uint8_t *going)
{
	const uint64_t lo = (uint64_t)base + (uint64_t)k * bytes, hi = lo + bytes;

	for (int b = 0; b < NBUF; b++) {
		const pbuf *p = &d->buf[b];

		if (p->refs <= 0 || (going && going[b]))
			continue;
		if (p->lay == gen && gen == d->lay_gen) {
			if (p->slot == k)
				return 0;
		} else if ((uint64_t)p->off < hi && lo < (uint64_t)p->off + p->bytes)
			return 0;
	}
	return 1;
}

static int entry_free(const thevc *d)
{
	for (int b = 0; b < NBUF; b++)
		if (d->buf[b].refs == 0)
			return b;
	return -1;
}

/* free slots of the current carving (pictures of its size can start) */
static int bufs_free(const thevc *d)
{
	int n = 0;

	if (entry_free(d) < 0)
		return 0;
	for (int k = 0; k < d->lay_n; k++)
		n += slot_free(d, d->lay_gen, d->lay_base, d->lay_bytes, k, NULL);
	return n;
}

/* a new carving for slots of bytes: its start (*base) and its free slots now */
static int carve_best(const thevc *d, uint32_t bytes, const uint8_t *going, uint32_t *base)
{
	int best = -1;

	*base = 0;
	for (int c = -1; c < NBUF; c++) {
		uint32_t at = 0;
		int n, fr = 0;

		if (c >= 0) {
			const pbuf *p = &d->buf[c];

			if (p->refs <= 0 || (going && going[c]))
				continue;
			at = (uint32_t)a128((size_t)p->off + p->bytes);
		}
		n = lay_count(d, at, bytes);
		for (int k = 0; k < n; k++)
			fr += slot_free(d, d->lay_gen + 1, at, bytes, k, going);
		if (fr > best || (fr == best && at < *base)) {
			best = fr;
			*base = at;
		}
	}
	return best;
}

/* a carving for w x h pictures would have a free slot now, every buffer marked in going counted as given back */
static int carve_room(const thevc *d, int w, int h, const uint8_t *going)
{
	uint32_t base;

	return entry_free(d) >= 0 && carve_best(d, (uint32_t)buf_size(w, h), going, &base) > 0;
}

/* the block carved for w x h pictures (the free entries of the carving before forget their slots) */
static void carve(thevc *d, int w, int h)
{
	const uint32_t bytes = (uint32_t)buf_size(w, h);
	uint32_t base;
	int fr = carve_best(d, bytes, NULL, &base);

	d->lay_gen++;
	d->lay_w = w;
	d->lay_h = h;
	d->lay_bytes = bytes;
	d->lay_base = base;
	d->lay_n = lay_count(d, base, bytes);
	d->lay_changes++;
	for (int b = 0; b < NBUF; b++)
		if (d->buf[b].refs == 0)
			d->buf[b].mem = NULL;
	thp_log("tee_hevc: picture buffers for %dx%d: %d of %u bytes from byte %u of the block of %u (%d of the largest "
	        "size), %d free now", w, h, d->lay_n, (unsigned)bytes, (unsigned)base, (unsigned)d->pic_bytes, d->npics, fr);
}

static void prog_set(hevc_pprog *p, uint32_t rows_y, uint32_t rows_c, uint32_t row, uint32_t col, uint32_t seq)
{
	p->seq = seq;
	p->ctb_row = row;
	p->ctb_col = col;
	p->rows_c = rows_c;
	p->rows_y = rows_y;
	thp_sync();
}

/* (leaf 1.5.2) a picture's entropy progress line (hevc_ejob.h) */
static void eprog_set(hevc_eprog *p, uint32_t rows)
{
	p->seq = 0;
	p->rows = rows;
	thp_sync();
}

/* ---- hevc_dec's hooks ---------------------------------------------------------------------------------------- */
static int on_pic_get(void *user, int w, int h, int grey, uint32_t decode_index, int poc, hevc_pic *pic, void **handle)
{
	thevc *d = user;
	pbuf *p;
	int b;

	if (grey) {
		/* an unavailable picture (8.3.3): no buffer - only the RASL pictures hevc_dec skips may refer to it */
		memset(pic, 0, sizeof(*pic));
		*handle = (void *)(uintptr_t)(0x10000 + (decode_index & 0xFFFF));
		return 0;
	}
	if (w > d->mw || h > d->mh || w < 8 || h < 8) {
		snprintf(d->why, sizeof(d->why), "a picture of %dx%d: the decoder is set up for %dx%d (thevc_config.max_width / "
		         "max_height)", w, h, d->c.max_width, d->c.max_height);
		return HEVC_E_UNSUPPORTED;
	}
	if (w != d->lay_w || h != d->lay_h)
		carve(d, w, h);                      /* (a new size: nal_room saw to a free slot of it) */
	{
		int k;

		for (k = 0; k < d->lay_n && !slot_free(d, d->lay_gen, d->lay_base, d->lay_bytes, k, NULL); k++)
			;
		b = entry_free(d);
		if (k == d->lay_n || b < 0) {
			snprintf(d->why, sizeof(d->why), "no free picture buffer of %d for %dx%d", d->lay_n, w, h);
			return HEVC_E_MEMORY;
		}
		p = &d->buf[b];
		p->lay = d->lay_gen;
		p->slot = k;
		p->off = d->lay_base + (uint32_t)k * d->lay_bytes;
		p->bytes = d->lay_bytes;
		p->mem = d->pic_mem + p->off;
		p->col = (hevc_colmv *)(p->mem + a128(hevc_px_pic_bytes(w, h)));
		p->prog = (hevc_pprog *)((uint8_t *)p->col + col_bytes(w, h));
		p->eprog = (hevc_eprog *)(p->prog + 1);
	}
	p->refs = 1;                             /* hevc_dec's */
	p->dec = 1;
	p->making = -1;
	p->pts = d->cur_pts;
	p->poc = poc;
	p->w = w;
	p->h = h;
	p->decode_index = decode_index;
	p->sy = hevc_px_stride(w);
	p->sc = hevc_px_stride(w / 2);
	pic->w = w;
	pic->h = h;
	pic->stride[0] = p->sy;
	pic->stride[1] = pic->stride[2] = p->sc;
	pic->plane[0] = p->mem;
	pic->plane[1] = p->mem + (size_t)p->sy * h;
	pic->plane[2] = pic->plane[1] + (size_t)p->sc * (h / 2);
	pic->col = p->col;
	pic->col_w = (w + 15) / 16;
	prog_set(p->prog, 0, 0, 0, 0, 0);        /* (nobody reads them: the buffer was free) */
	eprog_set(p->eprog, 0);
	*handle = handle_of(b);
	return 0;
}

static void on_pic_put(void *user, void *handle)
{
	thevc *d = user;
	const int b = buf_of(d, handle);

	if (b >= 0) {
		d->buf[b].dec = 0;
		buf_unref(d, b);
	}
}

static int flight_free_count(const thevc *d)
{
	int n = 0;

	for (int i = 0; i < d->nflight; i++)
		n += !d->fl[i].used;
	return n;
}

static int ejob_free_count(const thevc *d)
{
	int n = 0;

	for (int i = 0; i < MAX_EJOBS; i++)
		n += !d->ej[i].used;
	return n;
}

/* a new picture in flight (its first slice segment) */
static int flight_new(thevc *d, const hevc_entropy_job *ej, hevc_err *err)
{
	const hevc_sps *s = ej->sps;
	const int b = buf_of(d, ej->cur_handle);
	flight_t *f = NULL;
	int i;

	for (i = 0; i < d->nflight; i++)
		if (!d->fl[i].used) {
			f = &d->fl[i];
			break;
		}
	if (!f || b < 0)
		return hevc_fail(err, HEVC_E_STATE, "picture POC %d: no slot for a picture in flight / no buffer", ej->cur_poc);
	if (s->log2_ctb < 4 || s->log2_ctb > 6 || s->pic_w > d->mw || s->pic_h > d->mh)
		return hevc_fail(err, HEVC_E_UNSUPPORTED, "picture %dx%d (CTB %d): the decoder is set up for %dx%d", s->pic_w,
		                 s->pic_h, s->ctb_size, d->c.max_width, d->c.max_height);
	if (s->max_dec_pic_buffering + 2 > d->lay_n)
		return hevc_fail(err, HEVC_E_UNSUPPORTED, "the stream's DPB holds %d pictures: %d picture buffers of %dx%d are "
		                 "too few (thevc_config.pictures: a block for more)", s->max_dec_pic_buffering, d->lay_n, s->pic_w,
		                 s->pic_h);
	{
		/* (the flight's buffers stay, the rest starts anew) */
		hevc_pjob *pj = f->pj;
		hevc_pres *pr = f->pr;
		hevc_pprog *rp = f->rowprog;
		hevc_pslice *ps = f->pslices;
		hevc_pinter *pi = f->pinter;
		hevc_scaling *sc = f->scaling;
		uint8_t *carry = f->carry, *bnd = f->bnd, *jst = f->jst, *jspe = f->jspe;
		uint32_t *ro = f->rowoff, *bo = f->boff, *js = f->jseq;

		memset(f, 0, sizeof(*f));
		f->pj = pj;
		f->pr = pr;
		f->rowprog = rp;
		f->pslices = ps;
		f->pinter = pi;
		f->scaling = sc;
		f->carry = carry;
		f->bnd = bnd;
		f->jst = jst;
		f->jspe = jspe;
		f->rowoff = ro;
		f->boff = bo;
		f->jseq = js;
	}
	f->used = 1;
	f->seq = ++d->fl_seq;
	f->pic_seq = ++d->pic_seq;
	f->decode_index = ej->decode_index;
	f->poc = ej->cur_poc;
	f->buf = b;
	f->pts = d->buf[b].pts;
	f->nal_type = ej->nal_type;
	f->pic_w = s->pic_w;
	f->pic_h = s->pic_h;
	f->pic_w_ctb = s->pic_w_ctb;
	f->pic_h_ctb = s->pic_h_ctb;
	f->log2_ctb = s->log2_ctb;
	f->pic_size_ctb = s->pic_size_ctb;
	f->e_out = -1;
	f->e_spe = -1;
	f->col_buf = -1;
	f->col_flight = -1;
	f->rec_blk = -1;
	for (int k = 0; k < HEVC_MAX_DPB; k++)
		f->slot_buf[k] = -1;
	f->retry_spe = -1;
	d->buf[b].making = (int)(f - d->fl);
	buf_ref(d, b);                           /* (the flight's own hold until it is complete) */
	d->cur_flight = (int)(f - d->fl);
	d->started++;
	if (d->size_w != s->pic_w - s->conf_left - s->conf_right || d->size_h != s->pic_h - s->conf_top - s->conf_bottom) {
		d->size_w = s->pic_w - s->conf_left - s->conf_right;
		d->size_h = s->pic_h - s->conf_top - s->conf_bottom;
	}
	return 0;
}

/* the entropy hook: one slice segment's job, queued */
static int on_slice(void *user, const hevc_entropy_job *ej, hevc_err *err)
{
	thevc *d = user;
	const uint32_t dma = (uint32_t)((ej->size + 15) & ~(size_t)15);
	hevc_entropy_job copy;
	hevc_recw dummy;
	hevc_ejob_mem m;
	flight_t *f;
	ejob_t *e = NULL;
	uint32_t at;
	int r, k, blk;

	if (ej->slice_idx == 0 && (r = flight_new(d, ej, err)))
		return r;
	if (d->cur_flight < 0)
		return hevc_fail(err, HEVC_E_STATE, "slice segment without its picture");
	f = &d->fl[d->cur_flight];
	if (f->buf != buf_of(d, ej->cur_handle) || ej->slice_idx != f->nslices)
		return hevc_fail(err, HEVC_E_STATE, "slice segment %d of picture POC %d out of order", ej->slice_idx, f->poc);
	if (f->eq_n >= MAX_EJOBS)
		return hevc_fail(err, HEVC_E_STATE, "picture POC %d: too many slice segments waiting", f->poc);
	for (k = 0; k < MAX_EJOBS; k++)
		if (!d->ej[k].used) {
			e = &d->ej[k];
			break;
		}
	if (!e || ej->size == 0 || ej->size > 0x7FFFFFF0u)
		return hevc_fail(err, HEVC_E_STATE, "slice segment of %zu bytes: no entropy job free", ej->size);
	blk = pool_alloc(&d->slc, dma, &at);
	if (blk < 0)
		return hevc_fail(err, HEVC_E_STATE, "no room for %u bytes of slice data", dma);
	memcpy(d->slc.base + at, ej->data, ej->size);
	memset(d->slc.base + at + ej->size, 0, dma - ej->size);
	/* the collocated picture (the same for all slice segments of a picture - 7.4.7.1: a stream that names another stops,
	   its motion would be read before it is written): held until its entropy work is done */
	if (ej->col_pic && f->col_buf >= 0 && buf_of(d, ej->col_handle) != f->col_buf) {
		pool_free(&d->slc, blk);
		return hevc_fail(err, HEVC_E_BITSTREAM, "picture POC %d: its slice segments name different collocated pictures",
		                 f->poc);
	}
	if (ej->col_pic && f->col_buf < 0) {
		const int cb = buf_of(d, ej->col_handle);

		if (cb < 0 || !d->buf[cb].col)
			return hevc_fail(err, HEVC_E_BITSTREAM, "picture POC %d: its collocated picture has no motion", f->poc);
		f->col_buf = cb;
		buf_ref(d, cb);
		if (d->buf[cb].making >= 0 && !d->fl[d->buf[cb].making].ent_done) {
			f->col_flight = d->buf[cb].making;
			f->col_seq = d->fl[f->col_flight].seq;
		}
	}
	copy = *ej;
	hevc_recw_init(&dummy, (uint8_t *)e->res, 16);   /* (the records' place comes when the job is sent) */
	copy.rec = &dummy;
	memset(&m, 0, sizeof(m));
	m.pic_seq = f->pic_seq;
	m.data_ea = thp_ea64(d->slc.base + at);
	m.data_dma = dma;
	m.rec_ea = thp_ea64(e->res);
	m.col_ea = ej->col_pic ? thp_ea64(ej->col_pic->col) : 0;
	m.cur_col_ea = thp_ea64(ej->cur->col);
	m.bnd_ea = thp_ea64(f->bnd);
	m.result_ea = thp_ea64(e->res);
	if ((r = hevc_ejob_prepare(e->job, &copy, &m, err)) < 0) {
		pool_free(&d->slc, blk);
		return r;
	}
	e->used = 1;
	e->flight = d->cur_flight;
	e->slice_idx = ej->slice_idx;
	e->seg_addr = (uint32_t)ej->sh->segment_addr;
	e->data_blk = blk;
	e->data_len = dma;
	e->spe = -1;
	f->eq[(f->eq_head + f->eq_n) % MAX_EJOBS] = k;
	f->eq_n++;
	f->nslices++;
	f->data_bytes += (uint32_t)ej->size;
	f->slice_types |= ej->sh->type == HEVC_SLICE_I ? 4u : ej->sh->type == HEVC_SLICE_P ? 2u : 1u;
	return 0;
}

static uint64_t ea_of(const void *p)
{
	return thp_ea64(p);
}

static void entropy_complete_check(thevc *d, flight_t *f);

/* the pixel hook: the picture's pixel jobs, queued behind its entropy work */
static int on_pixels(void *user, const hevc_pixel_job *pj, hevc_err *err)
{
	thevc *d = user;
	flight_t *f;
	hevc_pjob_mem m;
	hevc_pixel_job copy;
	hevc_pic *dpb[HEVC_MAX_DPB];
	int r, b;

	if (d->cur_flight < 0)
		return hevc_fail(err, HEVC_E_STATE, "pixel side of a picture that is not in flight");
	f = &d->fl[d->cur_flight];
	b = buf_of(d, pj->cur_handle);
	if (b != f->buf || pj->nslices != f->nslices)
		return hevc_fail(err, HEVC_E_STATE, "picture POC %d: its pixel side does not match its slice segments", f->poc);
	/* the reference pictures its slices name (held until its pixel work is done) */
	memset(dpb, 0, sizeof(dpb));
	for (int i = 0; i < pj->nslices; i++)
		for (int x = 0; x < 2; x++)
			for (int k = 0; k < pj->slices[i].num_ref[x]; k++) {
				const int s = pj->slices[i].ref_slot[x][k];
				int rb, have = 0;

				if (s < 0 || s >= HEVC_MAX_DPB || !pj->dpb[s] || !pj->dpb_handle)
					return hevc_fail(err, HEVC_E_BITSTREAM, "picture POC %d: a reference picture is missing", f->poc);
				rb = buf_of(d, pj->dpb_handle[s]);
				if (rb < 0 || rb == b)
					return hevc_fail(err, HEVC_E_BITSTREAM, "picture POC %d: reference POC %d has no picture", f->poc,
					                 (int)pj->slices[i].ref_poc[x][k]);
				dpb[s] = pj->dpb[s];
				f->slot_buf[s] = rb;
				for (int q = 0; q < f->nref; q++)
					have |= f->ref_buf[q] == rb;
				if (!have) {
					f->ref_buf[f->nref++] = rb;
					buf_ref(d, rb);
				}
			}
	copy = *pj;
	copy.dpb = dpb;
	memset(&m, 0, sizeof(m));
	m.rec_ea = thp_ea64(f->pr);              /* (the records' place comes when the job is sent) */
	m.slices = f->pslices;
	m.inter = f->pinter;
	m.slices_ea = thp_ea64(f->pslices);
	m.inter_ea = thp_ea64(f->pinter);
	m.scaling = f->scaling;
	m.scaling_ea = thp_ea64(f->scaling);
	m.carry_ea = thp_ea64(f->carry);
	m.result_ea = thp_ea64(&f->pr[d->jobs_max]);
	m.cur_prog_ea = thp_ea64(d->buf[b].prog);
	m.ea = ea_of;
	if ((r = hevc_pjob_prepare(&f->pj[d->jobs_max], &copy, &m, err)) < 0)
		return r;
	/* (not at CtbSizeY 16: there the pixel program asks for the carry of CTB cx + 1 - columns up to CTB cx + 3, whose
	   deblocked rows the band above writes at CTB cx + 4 - once the band above has done CTB cx + 3 only: bands of CTB
	   16 race. Its whole-picture jobs are exact) */
	f->banded = (d->bands == 1 || (d->bands == 2 && f->slice_types == 4u)) && f->log2_ctb >= 5;
	f->band_rows = d->band_rows < 1 ? 1 : d->band_rows;
	f->njobs = f->banded ? (f->pic_h_ctb + f->band_rows - 1) / f->band_rows : 1;
	if (f->njobs > d->jobs_max)
		f->njobs = d->jobs_max;
	if (f->njobs < 2)
		f->banded = 0, f->njobs = 1;
	memset(f->jst, 0, (size_t)d->jobs_max + 1);
	f->px_have = 1;
	d->hook_moved = 1;
	entropy_complete_check(d, f);
	return 0;
}

/* a picture comes out of hevc_dec (complete, in output order): into the output queue for the app */
static void on_out(void *user, const hevc_out_pic *o)
{
	thevc *d = user;
	const int b = buf_of(d, o->handle);
	outpic *q;

	if (b < 0)
		return;
	if (d->out_w - d->out_r >= OUTQ) {
		fail(d, "the output queue is full");
		return;
	}
	buf_ref(d, b);                           /* (the app's, until it releases it) */
	d->app_holds++;
	q = &d->outq[d->out_w % OUTQ];
	q->buf = b;
	q->gen = d->gen;
	q->index = d->pic_index++;
	q->poc = o->poc;
	q->w = o->w;
	q->h = o->h;
	q->pts = d->buf[b].pts;
	q->decode_index = o->decode_index;
	q->y = o->plane[0];
	q->u = o->plane[1];
	q->v = o->plane[2];
	thp_sync();
	d->out_w++;
	d->st_pictures++;
	thp_sync();
}

/* ---- the entropy stage ------------------------------------------------------------------------------------------ */
/* (leaf 1.5.2) the base of the records' room: its slice data and its size (headers and BS maps grow with the area) */
static double rec_base(const flight_t *f)
{
	return (double)f->data_bytes + (double)f->pic_w * (double)f->pic_h / 32.0;
}

static uint32_t rec_need(const thevc *d, const flight_t *f)
{
	/* all its slice segments known: the room their records may need (coefficients take up to ~16 record bytes a
	   slice data byte; the CU / TU headers and BS maps about a quarter byte a luma sample), else the most. (leaf
	   1.5.2) Once REC_LEARN pictures of its kind (intra / not) are done, 1.5 times what the most expensive of them
	   took per byte of rec_base (slowly forgotten) - at 4K 50 Mbit/s about 2 MB instead of 5.5, so that the records
	   pool holds more pictures in flight; a picture that needs more runs its slice segment again with the most room
	   (HEVC_ERES_REC_FULL, as before) */
	const int intra = f->slice_types == 4u;
	size_t n;

	if (!f->px_have)
		return d->rec_pp;
	n = (size_t)f->data_bytes * 16 + (size_t)f->pic_w * (size_t)f->pic_h / 4 + 65536;
	if (d->rec_n[intra] >= REC_LEARN) {
		const double l = d->rec_k[intra] * 1.5 * rec_base(f) + 65536.0;

		if (l < (double)n)
			n = (size_t)l;
	}
	if (f->banded)
		n = n * 2 + 16 * (size_t)f->njobs;   /* (the bands' copy behind the records) */
	return n > d->rec_pp ? d->rec_pp : (uint32_t)n;
}

static int spe_room(const thevc *d, int k)
{
	/* (leaf 1.5.6) a swinging SPE holds one entropy job at a time: it can turn to the pixel side after that job */
	return d->spe[k].qn < (d->spe[k].kind ? d->pqueue : d->spe[k].swing ? 1 : d->queue);
}

static void spe_push(thevc *d, int k, int job)
{
	spe_t *s = &d->spe[k];
	const uint64_t now = thp_ticks();

	if (s->qn == 0) {
		s->t_head = now;
		s->busy_from = now;
	}
	if (s->first_pending && !s->t_first_send)
		s->t_first_send = now;               /* (the first job after a switch: its answer's latency is logged) */
	s->q[s->qn++] = job;
}

/* the job's address into the SPE's mailbox */
static int spe_send(thevc *d, int k, const void *job, uint32_t seq)
{
	(void)seq;
	if (thp_spe_send(k, thp_ea(job)) != 0) {
		fail(d, "SPE %d did not take a job", k);
		d->hung = 1;
		return -1;
	}
	return 0;
}

static int rec_grow(thevc *d, flight_t *f);

/* keep_room: f is not the oldest picture that needs room for its records - it may take room only when the most one
   picture may need is still free behind it, so that the oldest one always finds its room (its pixel work, and so
   the room the younger ones hold, may depend on it - never the other way round). follow: its collocated picture's
   entropy work still runs - the job follows that picture's progress line */
static int send_entropy(thevc *d, int k, flight_t *f, int keep_room, int follow)
{
	const int e = f->eq[f->eq_head];
	ejob_t *x = &d->ej[e];
	hevc_ejob *j = x->job;

	if (x->seg_addr != f->next_ctb) {
		fail(d, "picture POC %d: slice segment %d starts at CTB %u, the one before ended at CTB %u", f->poc,
		     x->slice_idx, x->seg_addr, f->next_ctb);
		return -1;
	}
	if (f->rec_blk < 0) {
		uint32_t at;
		const uint32_t need = rec_need(d, f), next0 = d->rec.next;
		const int blk = pool_alloc(&d->rec, need, &at);

		if (blk < 0)
			return 0;                        /* (no room now) */
		if (keep_room) {
			uint32_t t;
			const uint32_t next1 = d->rec.next;
			const int tb = pool_alloc(&d->rec, d->rec_pp, &t);

			if (tb < 0) {
				pool_free(&d->rec, blk);
				d->rec.next = next0;
				return 0;
			}
			pool_free(&d->rec, tb);
			d->rec.next = next1;
		}
		f->rec_blk = blk;
		f->rec_off = at;
		f->rec_cap = d->rec.len[blk];
		f->rec_len = 0;
	}
	f->eq_head = (f->eq_head + 1) % MAX_EJOBS;
	f->eq_n--;
	j->seq = ++d->seq;
	j->rec_ea = thp_ea64(d->rec.base + f->rec_off);
	j->rec_pos = f->rec_len;
	j->rec_cap = f->rec_cap & ~15u;
	/* (leaf 1.5.2) the progress lines: its own; the collocated picture's while that one is still being decoded */
	j->cur_prog_ea = thp_ea64(d->buf[f->buf].eprog);
	j->col_prog_ea = follow && j->prm.tmvp && f->col_buf >= 0 ? thp_ea64(d->buf[f->col_buf].eprog) : 0;
	j->prog_limit = d->eprog_limit;
	d->st_follows += j->col_prog_ea != 0;
	memset(x->res, 0, sizeof(*x->res));
	x->spe = k;
	f->e_out = e;
	f->e_spe = k;
	if (!f->t_first)
		f->t_first = thp_ticks();
	spe_push(d, k, e);
	thp_sync();
	return spe_send(d, k, j, j->seq) ? -1 : 1;
}

/* picture f's next slice segment may go: its collocated picture's TMVP motion is complete (1, *follow 0), or (progress
   lines) every slice job of that picture is sent and the one not answered yet runs at the head of its SPE's queue
   (1, *follow 1: the job follows its line); else 0 */
static int col_ready(const thevc *d, const flight_t *f, int *follow)
{
	const flight_t *c;
	const ejob_t *x;
	const spe_t *s;

	*follow = 0;
	if (f->col_flight < 0)
		return 1;
	c = &d->fl[f->col_flight];
	if (!c->used || c->seq != f->col_seq || c->ent_done)
		return 1;
	if (d->col_wait || f->col_retry || !c->px_have || c->eq_n || c->e_out < 0 || c->grow)
		return 0;
	x = &d->ej[c->e_out];
	if (x->spe < 0)
		return 0;
	s = &d->spe[x->spe];
	if (s->qn == 0 || s->q[0] != c->e_out)
		return 0;
	*follow = 1;
	return 1;
}

/* the entropy SPEs' next jobs: 1 when one went out */
static int dispatch_entropy(thevc *d)
{
	int moved = 0;

	for (int level = 0; level < d->queue; level++)
	for (int k = 0; k < d->nspe; k++) {
		unsigned skip = 0;                   /* (pictures without room for their records now) */

		if (d->spe[k].kind != 0 || d->spe[k].drain)
			continue;
		while (d->spe[k].qn == level && spe_room(d, k) && !d->failed) {
			flight_t *best = NULL, *head = NULL;
			int best_follow = 0;

			/* the oldest picture with a slice segment to send; the next slice segment of a picture whose last one
			   this SPE ran comes first (its boundary state is still in the SPE's local store) */
			for (int i = 0; i < d->nflight; i++) {
				flight_t *f = &d->fl[i];
				int follow;

				if (f->used && f->rec_blk < 0 && !f->ent_done && (!head || f->seq < head->seq))
					head = f;
				if (!f->used || f->eq_n == 0 || f->e_out >= 0 || f->ent_done || (skip >> i & 1))
					continue;
				if (f->grow) {
					if (!rec_grow(d, f)) {
						d->held |= 1u << W_POOLS;
						continue;
					}
					f->grow = 0;
				}
				if (!col_ready(d, f, &follow))
					continue;            /* (any slice segment: the first may be intra, a later one use TMVP) */
				if (best && best->e_done > 0 && best->e_spe == k)
					continue;
				if ((f->e_done > 0 && f->e_spe == k) || !best || f->seq < best->seq) {
					best = f;
					best_follow = follow;
				}
			}
			if (!best)
				break;
			{
				const int r = send_entropy(d, k, best, best->rec_blk < 0 && best != head, best_follow);

				if (r < 0)
					return moved;
				if (r == 0) {
					d->held |= 1u << W_POOLS;   /* (no room for its records now: another picture may go) */
					skip |= 1u << (best - d->fl);
					continue;
				}
				moved = 1;
			}
		}
	}
	return moved;
}

/* ---- the pixel stage -------------------------------------------------------------------------------------------- */
/* a band's records 16-byte aligned behind the picture's records in its block (the pixel program starts a job's
   records on a quadword); 1 done, 0 no room (the picture then runs as one job) */
static int bands_layout(thevc *d, flight_t *f)
{
	hevc_err e = { 0, { 0 } };
	const uint8_t *rec = d->rec.base + f->rec_off;
	uint32_t pos = (f->rec_len + 15) & ~15u, need = pos;
	int r;

	if ((r = hevc_rec_row_offsets(rec, f->rec_len, f->log2_ctb, f->pic_w_ctb, f->pic_h_ctb, f->rowoff, &e))) {
		fail(d, "picture POC %d (decode %u): %s", f->poc, f->decode_index, e.msg);
		return 0;
	}
	for (int j = 0; j < f->njobs; j++) {
		const int r0 = j * f->band_rows, r1 = r0 + f->band_rows > f->pic_h_ctb ? f->pic_h_ctb : r0 + f->band_rows;

		need += ((f->rowoff[r1] - f->rowoff[r0]) + 15) & ~15u;
	}
	if (need > f->rec_cap) {
		const uint32_t old = d->rec.len[f->rec_blk], next0 = d->rec.next;
		int waiting = 0;

		if (pool_resize(&d->rec, f->rec_blk, need) != 0)
			return 0;
		/* (the room the oldest picture without its records' room needs stays free) */
		for (int i = 0; i < d->nflight; i++)
			waiting |= d->fl[i].used && d->fl[i].rec_blk < 0 && !d->fl[i].ent_done;
		if (waiting) {
			uint32_t t;
			const uint32_t next1 = d->rec.next;
			const int tb = pool_alloc(&d->rec, d->rec_pp, &t);

			if (tb < 0) {
				pool_resize(&d->rec, f->rec_blk, old);
				d->rec.next = next0;
				return 0;
			}
			pool_free(&d->rec, tb);
			d->rec.next = next1;
		}
		f->rec_cap = d->rec.len[f->rec_blk];
	}
	for (int j = 0; j < f->njobs; j++) {
		const int r0 = j * f->band_rows, r1 = r0 + f->band_rows > f->pic_h_ctb ? f->pic_h_ctb : r0 + f->band_rows;
		const uint32_t n = f->rowoff[r1] - f->rowoff[r0];

		f->boff[j] = f->rec_off + pos;
		memcpy(d->rec.base + f->rec_off + pos, rec + f->rowoff[r0], n);
		pos += (n + 15) & ~15u;
	}
	f->bands_ready = 1;
	return 1;
}

/* the picture's entropy work is done when every slice segment of it (all handed over) answered */
static void entropy_complete_check(thevc *d, flight_t *f)
{
	if (f->ent_done || !f->px_have || f->e_done != f->nslices || f->e_out >= 0 || f->eq_n)
		return;
	if (f->next_ctb != (uint32_t)f->pic_size_ctb) {
		fail(d, "picture POC %d (decode %u): its slice segments end at CTB %u of %d", f->poc, f->decode_index,
		     f->next_ctb, f->pic_size_ctb);
		return;
	}
	f->ent_done = 1;
	if (f->col_buf >= 0) {
		buf_unref(d, f->col_buf);
		f->col_buf = -1;
	}
	{
		/* (leaf 1.5.2) what its records took per byte of rec_base: the most, slowly forgotten (1/64 a picture) */
		const int intra = f->slice_types == 4u;
		const double k = (double)f->rec_len / rec_base(f);

		d->rec_k[intra] = k > d->rec_k[intra] || !d->rec_n[intra] ? k : d->rec_k[intra] - (d->rec_k[intra] - k) / 64.0;
		d->rec_n[intra]++;
	}
	if (f->banded && !bands_layout(d, f))
		f->banded = 0, f->njobs = 1;         /* (no room for the bands' copy: one job) */
	if (!f->banded)
		pool_resize(&d->rec, f->rec_blk, f->rec_len);   /* (the rest is free again) */
}

/* a reference picture b may be read by a job sent now: complete, or (progress lines) all its pixel jobs out and the
   ones not done running at the head of their SPE's queue */
static int ref_usable(const thevc *d, int b, int *prog)
{
	const flight_t *r;

	*prog = 0;
	if (d->buf[b].making < 0)
		return 1;
	if (d->ref_wait)
		return 0;
	r = &d->fl[d->buf[b].making];
	if (!r->ent_done || r->retry)
		return 0;
	if (r->j_next < r->njobs)
		return 0;
	for (int j = 0; j < r->njobs; j++)
		if (r->jst[j] == JS_QUEUED)
			return 0;
	*prog = 1;
	return 1;
}

static int refs_usable(const thevc *d, const flight_t *f)
{
	for (int q = 0; q < f->nref; q++) {
		int prog;

		if (!ref_usable(d, f->ref_buf[q], &prog))
			return 0;
	}
	return 1;
}

static void pjob_patch_refs(thevc *d, flight_t *f, hevc_pjob *j, int all_complete)
{
	for (int s = 0; s < HEVC_MAX_DPB; s++) {
		const int rb = f->slot_buf[s];

		j->ref[s].prog_ea = 0;
		if (rb >= 0 && !all_complete && d->buf[rb].making >= 0)
			j->ref[s].prog_ea = thp_ea64(d->buf[rb].prog);
	}
}

/* job jx of picture f to pixel SPE k (jx RETRY_JOB: the whole picture again) */
static int send_pixel(thevc *d, int k, flight_t *f, int jx)
{
	const hevc_pjob *t = &f->pj[d->jobs_max];
	hevc_pjob *j;
	hevc_pres *res;
	const int fi = (int)(f - d->fl);

	if (jx == RETRY_JOB || !f->banded) {
		j = &f->pj[d->jobs_max];
		res = &f->pr[d->jobs_max];
		/* (t is the template: the whole-picture job itself) */
		j->rec_ea = thp_ea64(d->rec.base + f->rec_off);
		j->rec_off = 0;
		j->rec_size = f->rec_len;
		j->rec_dma = (f->rec_len + 15) & ~15u;
		j->row0 = 0;
		j->row1 = (uint16_t)f->pic_h_ctb;
		j->cur_prog_ea = thp_ea64(d->buf[f->buf].prog);
		j->above_prog_ea = 0;
		j->result_ea = thp_ea64(res);
		pjob_patch_refs(d, f, j, jx == RETRY_JOB);
	} else {
		const int r0 = jx * f->band_rows;
		const int r1 = r0 + f->band_rows > f->pic_h_ctb ? f->pic_h_ctb : r0 + f->band_rows;

		j = &f->pj[jx];
		res = &f->pr[jx];
		*j = *t;
		j->rec_ea = thp_ea64(d->rec.base + f->boff[jx]);
		j->rec_off = 0;
		j->rec_size = f->rowoff[r1] - f->rowoff[r0];
		j->rec_dma = (j->rec_size + 15) & ~15u;
		j->row0 = (uint16_t)r0;
		j->row1 = (uint16_t)r1;
		prog_set(&f->rowprog[jx], 0, 0, 0, 0, 0);
		j->cur_prog_ea = thp_ea64(&f->rowprog[jx]);
		j->above_prog_ea = jx > 0 && f->jst[jx - 1] != JS_DONE ? thp_ea64(&f->rowprog[jx - 1]) : 0;
		j->result_ea = thp_ea64(res);
		pjob_patch_refs(d, f, j, 0);
	}
	j->seq = ++d->seq;
	j->pic_seq = f->decode_index;
	memset(res, 0, sizeof(*res));
	if (jx == RETRY_JOB) {
		f->retry_out = 1;
		f->retry_seq = j->seq;
		f->retry_spe = k;
	} else {
		f->jst[jx] = d->spe[k].qn == 0 ? JS_RUNNING : JS_QUEUED;
		f->jspe[jx] = (uint8_t)k;
		f->jseq[jx] = j->seq;
		f->j_next = jx + 1;
	}
	f->j_out++;
	if (!f->t_first)
		f->t_first = thp_ticks();
	spe_push(d, k, fi << 10 | jx);
	thp_sync();
	return spe_send(d, k, j, j->seq) ? -1 : 1;
}

/* the picture's next pixel job that may go out now: its index, RETRY_JOB, or -1 */
static int pixel_next(const thevc *d, const flight_t *f)
{
	if (!f->used || !f->ent_done || !f->px_have)
		return -1;
	if (f->retry) {
		if (f->retry_out || f->j_out > 0)
			return -1;
		for (int q = 0; q < f->nref; q++)
			if (d->buf[f->ref_buf[q]].making >= 0)
				return -1;
		return RETRY_JOB;
	}
	if (f->j_next >= f->njobs)
		return -1;
	if (!refs_usable(d, f))
		return -1;
	if (f->banded && f->j_next > 0 && f->jst[f->j_next - 1] == JS_QUEUED)
		return -1;                           /* (the band above must run: what a job waits for runs) */
	return f->j_next;
}

/* the pixel SPEs' next jobs, the idle SPEs first (then a second job behind a running one): 1 when one went out */
static int dispatch_pixel(thevc *d)
{
	int moved = 0;

	for (int level = 0; level < d->pqueue; level++)
		for (int k = 0; k < d->nspe && !d->failed; k++) {
			flight_t *best = NULL;
			int bj = -1;

			if (d->spe[k].kind != 1 || d->spe[k].drain || d->spe[k].qn != level)
				continue;
			for (int i = 0; i < d->nflight; i++) {
				const int j = pixel_next(d, &d->fl[i]);

				if (j >= 0 && (!best || d->fl[i].seq < best->seq)) {
					best = &d->fl[i];
					bj = j;
				}
			}
			if (!best)
				return moved;
			if (send_pixel(d, k, best, bj) < 0)
				return moved;
			moved = 1;
		}
	return moved;
}

/* the picture's buffer: its progress line as its bands finished in order from the top */
static void bands_progress(thevc *d, flight_t *f)
{
	int j = f->rows_done;

	while (j < f->njobs && f->jst[j] == JS_DONE)
		j++;
	if (j == f->rows_done || f->retry)
		return;
	f->rows_done = j;
	{
		const int r1 = j * f->band_rows >= f->pic_h_ctb ? f->pic_h_ctb : j * f->band_rows;
		const int last = r1 >= f->pic_h_ctb, s = 1 << f->log2_ctb;

		prog_set(d->buf[f->buf].prog, last ? (uint32_t)f->pic_h : (uint32_t)(r1 * s - 5),
		         last ? (uint32_t)f->pic_h / 2 : (uint32_t)(r1 * s / 2 - 3), (uint32_t)(r1 - 1), (uint32_t)f->pic_w_ctb,
		         d->seq);
	}
}

/* every SPU wait on picture f's lines ends (an error, a flush, the end) */
static void flight_unblock(thevc *d, flight_t *f)
{
	prog_set(d->buf[f->buf].prog, NO_PROG, NO_PROG, NO_PROG, NO_PROG, 0);
	eprog_set(d->buf[f->buf].eprog, HEVC_EPROG_ALL);
	for (int j = 0; j < d->jobs_max; j++)
		prog_set(&f->rowprog[j], NO_PROG, NO_PROG, NO_PROG, NO_PROG, 0);
}

static void flight_release(thevc *d, flight_t *f)
{
	for (int q = 0; q < f->nref; q++)
		buf_unref(d, f->ref_buf[q]);
	f->nref = 0;
	if (f->col_buf >= 0)
		buf_unref(d, f->col_buf);
	f->col_buf = -1;
	pool_free(&d->rec, f->rec_blk);
	f->rec_blk = -1;
	while (f->eq_n) {
		ejob_t *x = &d->ej[f->eq[f->eq_head]];

		pool_free(&d->slc, x->data_blk);
		x->used = 0;
		f->eq_head = (f->eq_head + 1) % MAX_EJOBS;
		f->eq_n--;
	}
	if (d->buf[f->buf].making == (int)(f - d->fl))
		d->buf[f->buf].making = -1;
	buf_unref(d, f->buf);
	if (d->cur_flight == (int)(f - d->fl))
		d->cur_flight = -1;
	f->used = 0;
}

static void picture_complete(thevc *d, flight_t *f)
{
	const int b = f->buf;
	int r;

	if (d->stopping) {
		/* (an error, a flush, the close: its references may have been let through unfinished) */
		flight_release(d, f);
		return;
	}
	d->st_decoded++;
	d->st_e_ticks += (double)f->e_ticks;
	d->st_p_ticks += (double)f->p_ticks;
	d->st_t1 = thp_ticks();
	{
		/* (leaf 1.5.2, 1.5.5) the load for the split, per kind of picture, and the window of the last pictures */
		const int intra = f->slice_types == 4u;
		const double a = d->load[intra].n < 32 ? 1.0 / (d->load[intra].n + 1) : 1.0 / 32;

		if (intra || ++d->inter_seen > SPLIT_SKIP) {
			/* (the first inter pictures - an IDR's first P / B pictures - are not the stream's steady state) */
			d->load[intra].e += ((double)f->e_work - d->load[intra].e) * a;
			d->load[intra].p += ((double)f->p_work - d->load[intra].p) * a;
			d->load[intra].pb += ((double)f->p_ticks - d->load[intra].pb) * a;
			d->load[intra].n++;
		}
		d->win_ework[d->win_at] = (double)f->e_work;
		d->win_pwork[d->win_at] = (double)f->p_work;
		d->win_t[d->win_at] = d->st_t1;
		d->win_intra[d->win_at] = (uint8_t)intra;
		d->win_at = (d->win_at + 1) % SPLIT_WIN;
		if (d->win_n < SPLIT_WIN)
			d->win_n++;
		d->split_pics++;
	}
	if (d->buf[b].making == (int)(f - d->fl))
		d->buf[b].making = -1;
	buf_ref(d, b);                           /* (for the call below: hevc_dec may give its hold back in it) */
	flight_release(d, f);
	r = hevc_dec_pic_done(d->dec, handle_of(b), 0, NULL);
	buf_unref(d, b);
	if (r)
		fail(d, "%s: %s", code_name(r), hevc_dec_error(d->dec)->msg);
}

/* ---- answers ---------------------------------------------------------------------------------------------------- */
/* a picture's records outgrew the room its slice data suggested: the most one picture may take, in place or in a new
   block (the records so far copied there); 1, else 0 */
static int rec_grow(thevc *d, flight_t *f)
{
	uint32_t at;
	int nb;

	if (pool_resize(&d->rec, f->rec_blk, d->rec_pp) == 0) {
		f->rec_cap = d->rec.len[f->rec_blk];
		return 1;
	}
	nb = pool_alloc(&d->rec, d->rec_pp, &at);
	if (nb < 0)
		return 0;
	memcpy(d->rec.base + at, d->rec.base + f->rec_off, f->rec_len);
	pool_free(&d->rec, f->rec_blk);
	f->rec_blk = nb;
	f->rec_off = at;
	f->rec_cap = d->rec.len[nb];
	return 1;
}

static void entropy_answer(thevc *d, int k, int e, uint32_t word)
{
	ejob_t *x = &d->ej[e];
	flight_t *f = &d->fl[x->flight];
	const hevc_eres *r = x->res;
	const hevc_ejob *j = x->job;
	char msg[sizeof(r->msg) + 1];

	memcpy(msg, r->msg, sizeof(r->msg));
	msg[sizeof(r->msg)] = 0;
	if (r->magic != HEVC_ERES_MAGIC || r->seq != j->seq || THP_ANSWER_STATUS(word) != r->status) {
		fail(d, "entropy job %u of picture POC %d: no result (answer %06x, magic %08x, seq %u)", j->seq, f->poc,
		     (unsigned)word, r->magic, r->seq);
		return;
	}
	d->spe[k].spu_ticks += r->ticks_total;
	d->st_e_prog += (double)r->ticks_wait_prog;
	if (r->status == HEVC_ERES_TIMEOUT && j->col_prog_ea) {
		/* (leaf 1.5.2) its wait for the collocated picture's rows gave up: the slice segment again, at the same place,
		   once that picture's entropy work is done (the job keeps nothing: its motion rows are the same again) */
		f->eq_head = (f->eq_head + MAX_EJOBS - 1) % MAX_EJOBS;
		f->eq[f->eq_head] = e;
		f->eq_n++;
		f->e_out = -1;
		x->spe = -1;
		f->col_retry = 1;
		d->st_eretries++;
		thp_log("tee_hevc: picture POC %d (decode %u): entropy job %u (slice %d) gave up waiting (%s): it runs again "
		        "once its collocated picture's entropy is done", f->poc, f->decode_index, j->seq, x->slice_idx, msg);
		return;
	}
	if (r->status == HEVC_ERES_REC_FULL && f->rec_cap < d->rec_pp) {
		/* the slice segment again once its room is the most one picture may take (now or when room comes free),
		   at the same place (the window state comes from the boundary state again: a job that failed keeps none) */
		f->eq_head = (f->eq_head + MAX_EJOBS - 1) % MAX_EJOBS;
		f->eq[f->eq_head] = e;
		f->eq_n++;
		f->e_out = -1;
		x->spe = -1;
		f->grow = 1;
		d->st_rec_grows++;
		return;
	}
	if (r->status != HEVC_ERES_OK) {
		if (r->status == HEVC_ERES_REC_FULL)
			fail(d, "picture POC %d (decode %u): its records do not fit %u bytes (thevc_config.records_per_picture)",
			     f->poc, f->decode_index, f->rec_cap);
		else
			fail(d, "picture POC %d (decode %u): %s: %s", f->poc, f->decode_index,
			     r->status == HEVC_ERES_PARSE ? code_name(r->code < 0 ? r->code : HEVC_E_BITSTREAM) : "entropy job",
			     msg);
		return;
	}
	if (r->rec_bytes > f->rec_cap - f->rec_len || r->num_ctb == 0 ||
	    x->seg_addr + r->num_ctb > (uint32_t)f->pic_size_ctb) {
		fail(d, "picture POC %d: entropy job %u: %u record bytes at %u of %u, %u CTBs from %u", f->poc, j->seq,
		     r->rec_bytes, f->rec_len, f->rec_cap, r->num_ctb, x->seg_addr);
		return;
	}
	f->rec_len += r->rec_bytes;
	f->next_ctb = x->seg_addr + r->num_ctb;
	f->e_ticks += r->ticks_total;
	f->e_work += r->ticks_total - (r->ticks_wait_prog < r->ticks_total ? r->ticks_wait_prog : r->ticks_total);
	pool_free(&d->slc, x->data_blk);
	x->used = 0;
	f->e_out = -1;
	f->e_done++;
	entropy_complete_check(d, f);
}

static void pixel_answer(thevc *d, int k, int job, uint32_t word)
{
	flight_t *f = &d->fl[job >> 10];
	const int jx = job & 1023;
	const hevc_pres *r = jx == RETRY_JOB || !f->banded ? &f->pr[d->jobs_max] : &f->pr[jx];
	const uint32_t seq = jx == RETRY_JOB ? f->retry_seq : f->jseq[jx];
	char msg[sizeof(r->msg) + 1];

	memcpy(msg, r->msg, sizeof(r->msg));
	msg[sizeof(r->msg)] = 0;
	f->j_out--;
	if (r->magic != HEVC_PRES_MAGIC || r->seq != seq || THP_ANSWER_STATUS(word) != r->status) {
		fail(d, "pixel job %u of picture POC %d: no result (answer %06x, magic %08x, seq %u)", seq, f->poc,
		     (unsigned)word, r->magic, r->seq);
		return;
	}
	d->spe[k].spu_ticks += r->ticks_total;
	f->p_ticks += r->ticks_total;
	{
		/* (leaf 1.5.2) its work for the split: without its waits for reference rows and the band above (their DMA
		   waits go too: the pixel program counts them together) */
		const uint32_t w = r->ticks_wait_ref + r->ticks_wait_carry;

		f->p_work += r->ticks_total - (w < r->ticks_total ? w : r->ticks_total);
	}
	d->st_px_refs += (double)r->ticks_wait_ref;
	d->st_px_rows += (double)r->ticks_wait_carry;
	d->st_px_rec += (double)r->ticks_wait_rec;
	if (r->status == HEVC_PRES_TIMEOUT && jx != RETRY_JOB) {
		/* a progress wait gave up: the picture again as one job once everything it waits for is complete */
		if (jx < f->njobs)
			f->jst[jx] = JS_FAILED;
		if (!f->retry) {
			f->retry = 1;
			d->st_retries++;
			thp_log("tee_hevc: picture POC %d (decode %u): pixel job %d gave up waiting (%s): it runs again", f->poc,
			        f->decode_index, jx, msg);
		}
		return;
	}
	if (r->status != HEVC_PRES_OK) {
		fail(d, "picture POC %d (decode %u): pixel job: %s", f->poc, f->decode_index, msg);
		return;
	}
	if (jx == RETRY_JOB) {
		f->retry_done = 1;
		picture_complete(d, f);
		return;
	}
	f->jst[jx] = JS_DONE;
	f->j_done++;
	if (f->banded) {
		/* the band below waits on this band's line before each of its own rows (the SPU program's above_wait):
		   past this band's last row only "all done" lets it through */
		prog_set(&f->rowprog[jx], NO_PROG, NO_PROG, NO_PROG, NO_PROG, seq);
		bands_progress(d, f);
	}
	if (!f->retry && f->j_done == f->njobs)
		picture_complete(d, f);
}

static void on_answer(thevc *d, const thp_event *ev)
{
	spe_t *s;
	int job;

	if (ev->spe < 0 || ev->spe >= d->nspe) {
		fail(d, "an answer of no SPE of the decoder (%d)", ev->spe);
		return;
	}
	s = &d->spe[ev->spe];
	if (ev->word == ANSWER_DIED) {
		fail(d, "SPE %d (%s) died", ev->spe, kind_name(s->kind));
		d->hung = 1;
		return;
	}
	if (s->qn == 0) {
		fail(d, "an unexpected answer 0x%06x from SPE %d", (unsigned)ev->word, ev->spe);
		return;
	}
	job = s->q[0];
	{
		const uint32_t seq = s->kind == 0 ? d->ej[job].job->seq :
		                     (job & 1023) == RETRY_JOB ? d->fl[job >> 10].retry_seq : d->fl[job >> 10].jseq[job & 1023];

		if (THP_ANSWER_SEQ(ev->word) != (seq & 0xFFFFu)) {
			fail(d, "SPE %d answered job %u, its job is %u", ev->spe, (unsigned)THP_ANSWER_SEQ(ev->word),
			     (unsigned)(seq & 0xFFFF));
			return;
		}
	}
	s->q[0] = s->q[1];
	s->qn--;
	s->jobs++;
	s->sw_jobs++;
	{
		const uint64_t now = thp_ticks();

		if (s->qn == 0)
			s->busy += now - s->busy_from;
		s->t_head = now;
		if (s->first_pending && s->t_first_send) {
			/* (leaf 1.5.2) the first answer after a switch: its latency beyond the job's own time is the program's
			   start (its tables) - the switch's cost the stop and start times do not show */
			const uint64_t spu = (uint64_t)ev->data1;

			s->first_pending = 0;
			thp_log("tee_hevc split: SPE %d's first %s job after its switch answered %llu us after it was sent, %llu us "
			        "of it its own time", ev->spe, kind_name(s->kind),
			        (unsigned long long)((double)(now - s->t_first_send) / d->mhz),
			        (unsigned long long)((double)spu / d->mhz));
		}
	}
	if (s->kind == 0)
		entropy_answer(d, ev->spe, job, ev->word);
	else {
		/* the next job of this SPE runs now */
		if (s->qn > 0 && (s->q[0] & 1023) != RETRY_JOB) {
			flight_t *g = &d->fl[s->q[0] >> 10];

			if ((s->q[0] & 1023) < g->njobs && g->jst[s->q[0] & 1023] == JS_QUEUED)
				g->jst[s->q[0] & 1023] = JS_RUNNING;
		}
		pixel_answer(d, ev->spe, job, ev->word);
	}
}

static int outstanding(const thevc *d)
{
	int n = 0;

	for (int k = 0; k < d->nspe; k++)
		n += d->spe[k].qn;
	return n;
}

/* ---- (leaf 1.5.2) the split: which program each SPE runs --------------------------------------------------------- */
/* the ticks SPE s ran the entropy program since the first feed, up to now */
static uint64_t ent_ticks(const thevc *d, const spe_t *s, uint64_t now)
{
	const uint64_t from = s->kind_from > d->st_t0 ? s->kind_from : d->st_t0;

	return s->ent_time + (s->kind == 0 && d->st_t0 && now > from ? now - from : 0);
}

static int spes_of(const thevc *d, int kind, int with_drain)
{
	int n = 0;

	for (int k = 0; k < d->nspe; k++)
		n += d->spe[k].kind == kind && (with_drain || !d->spe[k].drain);
	return n;
}

/* ms with one decimal of SPU ticks, integers only (see the top) */
static const char *ms_text(char buf[24], const thevc *d, double ticks)
{
	const unsigned long long t = (unsigned long long)(ticks / (d->mhz * 100.0) + 0.5);

	snprintf(buf, 24, "%llu.%llu", t / 10, t % 10);
	return buf;
}

/* an SPE of kind from (the one with the fewest jobs) changes its program once it has no job left; why: for the log */
static void switch_begin(thevc *d, int from, const char *why)
{
	int k = -1;

	for (int i = 0; i < d->nspe; i++)
		if (d->spe[i].kind == from && !d->spe[i].drain && (k < 0 || d->spe[i].qn < d->spe[k].qn))
			k = i;
	if (k < 0)
		return;
	d->spe[k].drain = 1;
	thp_log("tee_hevc split: SPE %d %s -> %s (%s; %d + %d -> %d + %d)", k, from ? "pixel" : "entropy",
	        from ? "entropy" : "pixel", why, spes_of(d, 0, 1), spes_of(d, 1, 1), spes_of(d, 0, 1) + (from ? 1 : -1),
	        spes_of(d, 1, 1) + (from ? -1 : 1));
}

/* SPE k has no job left: stopped, started with the other program */
static void switch_do(thevc *d, int k)
{
	spe_t *s = &d->spe[k];
	const int to = s->kind ^ 1;
	const uint64_t t0 = thp_ticks();
	uint64_t t1, t2;
	int st = 0, r;

	r = thp_spe_stop(k, THP_STOP_WAIT_US, &st);
	t1 = thp_ticks();
	s->drain = 0;
	s->ent_time = ent_ticks(d, s, t0);
	if (r < 0) {
		s->kind = -1;
		thp_log("tee_hevc split: SPE %d could not be stopped: it is out", k);
	} else if (thp_spe_start(k, to ? d->prog_p : d->prog_e, NULL) == 0) {
		s->kind = to;
	} else if (thp_spe_start(k, to ? d->prog_e : d->prog_p, NULL) == 0) {
		thp_log("tee_hevc split: SPE %d: the %s program did not start, the %s program again", k, to ? "pixel" : "entropy",
		        to ? "entropy" : "pixel");
	} else {
		s->kind = -1;
		thp_log("tee_hevc split: SPE %d: no program started again: it is out", k);
	}
	t2 = thp_ticks();
	s->kind_from = t2;
	s->first_pending = s->kind >= 0 && !s->swing;
	s->t_first_send = 0;
	s->t_head = t2;
	s->sw_jobs = 0;
	d->switches++;
	d->switch_ticks += t2 - t0;
	if (s->swing) {
		d->swing_switches++;                 /* (a swinging SPE's switches: counted, not logged one by one) */
		d->swing_ticks += t2 - t0;
		if (t2 - t0 > d->swing_max)
			d->swing_max = t2 - t0;
	}
	else
		thp_log("tee_hevc split: SPE %d runs the %s program after %llu us (stop %llu us%s, start %llu us): %d + %d", k,
		        kind_name(s->kind), (unsigned long long)((double)(t2 - t0) / d->mhz),
		        (unsigned long long)((double)(t1 - t0) / d->mhz), r == 1 ? ", terminated" : "",
		        (unsigned long long)((double)(t2 - t1) / d->mhz), spes_of(d, 0, 1), spes_of(d, 1, 1));
	if (!spes_of(d, 0, 1) || !spes_of(d, 1, 1))
		fail(d, "SPE %d did not start again: no %s SPE left", k, spes_of(d, 0, 1) ? "pixel" : "entropy");
}

/* (leaf 1.5.5) the steady state's load of a picture: entropy work *e, pixel time with its waits *p (SPU ticks), the share
   of intra pictures *fi; 0 while there is not enough of it (SPLIT_MIN inter pictures - the first SPLIT_SKIP of them
   left out -, or SPLIT_MIN intra ones of an intra-only stream) */
static int split_load(const thevc *d, double *e, double *p, double *fi)
{
	const uint32_t ni = d->load[0].n, nI = d->load[1].n;

	if (ni >= SPLIT_MIN - SPLIT_SKIP) {
		*fi = (double)nI / (double)(ni + nI);
		*e = (1.0 - *fi) * d->load[0].e + (nI ? *fi * d->load[1].e : 0);
		*p = (1.0 - *fi) * d->load[0].pb + (nI ? *fi * d->load[1].pb : 0);
	} else if (!d->inter_seen && nI >= SPLIT_MIN) {
		*fi = 1.0;
		*e = d->load[1].e;
		*p = d->load[1].pb;
	} else
		return 0;
	return *e > 0 && *p > 0;
}

/* the predicted pictures a second of e entropy SPEs of n: e * P against (n - e) * E (both sides' rates times E * P) */
static double split_rate(int e, int n, double le, double lp)
{
	const double a = (double)e * lp, b = (double)(n - e) * le;

	return a < b ? a : b;
}

/* the SPEs' use in the window of the last SPLIT_WIN decoded pictures: their work over the wall time from the first of
   them complete to the last and the SPEs (0 .. 1), *kind its pictures' kind (0 inter, 1 intra), rate[0] / rate[1] the
   entropy / the pixel work over that wall time (SPEs' worth: 0.98 = one SPE working 98 % of it); -1 while the window
   is not full or mixes intra and inter pictures (an intra picture's work is many inter pictures': a window with one is
   no measure of the split). (leaf 1.5.6) A trial is judged by the work rate of the side it gives an SPE to: while
   that side is the limit its work rate is the pictures a second times its work a picture - the same for a harder
   or an easier passage of the stream, more only when the side gets more done */
static double split_use(const thevc *d, int *kind, double rate[2])
{
	uint64_t t0 = ~(uint64_t)0, t1 = 0;
	double we = 0, wp = 0;
	int n = 0, first = 0, intra = 0;

	if (d->win_n < SPLIT_WIN)
		return -1;
	for (int i = 0; i < SPLIT_WIN; i++) {
		intra += d->win_intra[i];
		if (d->win_t[i] < t0) {
			t0 = d->win_t[i];
			first = i;
		}
		if (d->win_t[i] > t1)
			t1 = d->win_t[i];
	}
	if (intra && intra < SPLIT_WIN)
		return -1;
	for (int i = 0; i < SPLIT_WIN; i++)
		if (i != first) {
			we += d->win_ework[i];           /* (the first one's work was done before its time) */
			wp += d->win_pwork[i];
		}
	for (int k = 0; k < d->nspe; k++)
		n += d->spe[k].kind >= 0;
	if (t1 <= t0 || !n)
		return -1;
	*kind = intra ? 1 : 0;
	rate[0] = we / (double)(t1 - t0);
	rate[1] = wp / (double)(t1 - t0);
	return (we + wp) / ((double)(t1 - t0) * (double)n);
}

/* a rate as text with two decimals (no floating point in the log's format: see the top) */
static const char *rate_text(char buf[24], double v)
{
	const unsigned long long t = (unsigned long long)(v * 100.0 + 0.5);

	snprintf(buf, 24, "%llu.%02llu", t / 100, t % 100);
	return buf;
}

enum { SPLIT_IDLE = 0, SPLIT_TRIAL };

/* (leaf 1.5.6) a pixel job could go out now */
static int pixel_ready_any(const thevc *d)
{
	for (int i = 0; i < d->nflight; i++)
		if (pixel_next(d, &d->fl[i]) >= 0)
			return 1;
	return 0;
}

/* pictures whose entropy work is done and whose pixel work has not started */
static int pixel_backlog(const thevc *d)
{
	int n = 0;

	for (int i = 0; i < d->nflight; i++) {
		const flight_t *f = &d->fl[i];

		n += f->used && f->ent_done && f->px_have && f->j_next == 0 && f->j_out == 0 && !f->retry;
	}
	return n;
}

/* a slice segment an entropy SPE could take now */
static int entropy_waiting(const thevc *d)
{
	for (int i = 0; i < d->nflight; i++) {
		const flight_t *f = &d->fl[i];
		int follow;

		if (f->used && f->eq_n > 0 && f->e_out < 0 && !f->ent_done && !f->grow && col_ready(d, f, &follow))
			return 1;
	}
	return 0;
}

/* (leaf 1.5.6) the swinging SPE follows the pictures that wait between the two sides (their entropy work done, their
   pixel work not begun): as a pixel SPE that has finished its job it turns to entropy whenever at most one picture
   waits (the other pixel SPEs keep up) and a slice segment waits for an entropy SPE; as an entropy SPE it stays there
   job after job until two pictures wait (then it finishes its job and turns back), or until no slice segment waits
   while a pixel job could go out. Console 2 Dec 08:22: turning to entropy only when no pixel job at all could go out,
   forest_4k30_50M's swinging SPE did entropy work 6 % of its time - too little to relieve one entropy SPE that a
   picture keeps busy 41 ms against the pixel side's 177 ms (about 13 % would balance them). It changes after a job of
   its program (or 2 ms without one), and holds one entropy job at a time (spe_room), so it can turn after that job */
static void swing_step(thevc *d)
{
	spe_t *s;
	int go = 0, wait;

	if (d->swing_k < 0)
		return;
	s = &d->spe[d->swing_k];
	if (s->drain || s->kind < 0)
		return;
	if (!s->sw_jobs && thp_ticks() - s->kind_from < (uint64_t)(2000.0 * d->mhz))
		return;
	wait = pixel_backlog(d);
	if (s->kind == 1)
		go = s->qn == 0 && wait <= 1 && entropy_waiting(d);
	else
		go = wait >= 2 || (s->qn == 0 && !entropy_waiting(d) && pixel_ready_any(d));
	if (!go)
		return;
	s->drain = 1;
	if (s->qn == 0)
		switch_do(d, d->swing_k);
}

/* the swinging SPE stops: back to the program it started from (a switch that is logged) */
static void swing_stop(thevc *d, const char *why)
{
	spe_t *s;

	if (d->swing_k < 0)
		return;
	s = &d->spe[d->swing_k];
	s->swing = 0;
	if (s->kind == d->swing_base)
		s->drain = 0;                        /* (it was to leave its program: it stays) */
	else if (s->kind >= 0)
		s->drain = 1;                        /* (back once its jobs are done) */
	thp_log("tee_hevc split: SPE %d stops swinging (%s; %u switches, %s now)", d->swing_k, why, d->swing_switches,
	        s->kind == d->swing_base || s->kind < 0 ? kind_name(s->kind) : "back to its program");
	d->swing_k = -1;
}

/* (leaf 1.5.6) the busy shares of the entropy and of the pixel SPEs (their means) from two looks ago to now; 0 while
   there is no such interval or an SPE switched in it. The looks' snapshots move on */
static int look_shares(thevc *d, double *be, double *bp)
{
	const uint64_t now = thp_ticks();
	uint64_t b[THP_MAX_SPES];
	int ok = 0;

	for (int k = 0; k < d->nspe; k++)
		b[k] = d->spe[k].busy + (d->spe[k].qn ? now - d->spe[k].busy_from : 0);
	if (d->look_n == 2 && d->look_sw[0] == d->switches && now > d->look_t[0]) {
		double se = 0, sp = 0;
		int ne = 0, np = 0;

		for (int k = 0; k < d->nspe; k++) {
			const double sh = (double)(b[k] - d->look_busy[0][k]) / (double)(now - d->look_t[0]);

			if (d->spe[k].kind == 0)
				se += sh, ne++;
			else if (d->spe[k].kind == 1)
				sp += sh, np++;
		}
		if (ne && np) {
			*be = se / ne;
			*bp = sp / np;
			ok = 1;
		}
	}
	if (d->look_n == 2) {
		memcpy(d->look_busy[0], d->look_busy[1], sizeof(d->look_busy[0]));
		d->look_t[0] = d->look_t[1];
		d->look_sw[0] = d->look_sw[1];
	} else
		d->look_n++;
	memcpy(d->look_busy[d->look_n - 1], b, sizeof(d->look_busy[0]));
	d->look_t[d->look_n - 1] = now;
	d->look_sw[d->look_n - 1] = d->switches;
	return ok;
}

/* the SPEs that wait to change their program and have no job left change it; the swinging SPE takes its side; every
   SPLIT_EVERY decoded pictures a look at the split (fixed_split 0): a side saturated while the other has room starts a
   trial of a swinging SPE (leaf 1.5.6), else the steady state's model may propose a split one SPE away; the SPEs'
   measured use decides every trial. Or a forced switch (switch_every) */
static void split_step(thevc *d)
{
	int ne, np, best, have;
	double le, lp, fi, cur, bestv, use, be = 0, bp = 0, rate[2] = { 0, 0 };
	int kind = 0;
	char e[24], p[24], ra[24], rb[24], why[320];

	for (int k = 0; k < d->nspe; k++)
		if (d->spe[k].drain && d->spe[k].qn == 0 && !d->failed)
			switch_do(d, k);
	if ((d->fixed_split && !d->switch_every) || d->stopping || d->failed)
		return;
	swing_step(d);
	for (int k = 0; k < d->nspe; k++)
		if (d->spe[k].drain)
			return;                          /* (one switch at a time) */
	ne = spes_of(d, 0, 0);
	np = spes_of(d, 1, 0);
	if (d->switch_every > 0) {
		if (d->split_pics - d->split_last < (uint32_t)d->switch_every)
			return;
		d->split_last = d->split_pics;
		/* forced: one SPE more of entropy, then back (the switches' cost) */
		if (ne > d->split_start_e && ne > 1)
			switch_begin(d, 0, "forced (switch_every)");
		else if (np > 1)
			switch_begin(d, 1, "forced (switch_every)");
		return;
	}
	if (d->split_state == SPLIT_TRIAL) {
		/* the trial's window: SPLIT_WIN pictures of one kind, after it settled */
		if (d->split_pics < d->trial_at + SPLIT_SETTLE + SPLIT_WIN)
			return;
		use = split_use(d, &kind, rate);
		if (use < 0 || kind != d->trial_kind) {
			d->trial_at = d->split_pics - SPLIT_SETTLE;   /* (an intra picture in it: SPLIT_WIN more) */
			return;
		}
		d->split_state = SPLIT_IDLE;
		d->split_next = d->split_pics + 2 * SPLIT_EVERY;
		{
			/* (leaf 1.5.6) the verdict: the work rate of the side the trial gave an SPE to */
			const int keep = rate[d->trial_side] * 100.0 >= d->trial_rate * SPLIT_KEEP;
			const char *side = d->trial_side ? "pixel" : "entropy";

			if (d->trial_swing) {
				const uint64_t now = thp_ticks();
				const spe_t *s = &d->spe[d->swing_k];
				const double ent = now > d->swing_t0 ? (double)(ent_ticks(d, s, now) - d->swing_ent0) /
				                                       (double)(now - d->swing_t0) : 0;
				const uint32_t nsw = d->swing_switches - d->swing_sw0;

				d->lock_swing = d->split_pics + SPLIT_LOCK;
				snprintf(why, sizeof(why), "the %s work came to %s SPEs, %s before; the SPEs worked %d %% of the time, "
				         "%d %% before; %u switches, %llu us each on average, the longest %llu us; the entropy program "
				         "%d %% of its time", side, rate_text(ra, rate[d->trial_side]), rate_text(rb, d->trial_rate),
				         (int)(use * 100.0 + 0.5), (int)(d->trial_before * 100.0 + 0.5), nsw,
				         (unsigned long long)(nsw ? (double)d->swing_ticks / nsw / d->mhz : 0),
				         (unsigned long long)((double)d->swing_max / d->mhz), (int)(ent * 100.0 + 0.5));
				if (keep) {
					d->trials_kept++;
					thp_log("tee_hevc split: the swinging SPE %d is kept: %s", d->swing_k, why);
					return;
				}
				snprintf(why + strlen(why), sizeof(why) - strlen(why), "; the trial undone, no swinging for %d pictures",
				         SPLIT_LOCK);
				swing_stop(d, why);
				return;
			}
			snprintf(why, sizeof(why), "the %s work came to %s SPEs, %s before; the SPEs worked %d %% of the time, %d %% "
			         "before", side, rate_text(ra, rate[d->trial_side]), rate_text(rb, d->trial_rate),
			         (int)(use * 100.0 + 0.5), (int)(d->trial_before * 100.0 + 0.5));
			if (keep) {
				d->trials_kept++;
				if (ne > d->trial_from)
					d->lock_down = d->split_pics + SPLIT_LOCK;   /* (not straight back) */
				else
					d->lock_up = d->split_pics + SPLIT_LOCK;
				thp_log("tee_hevc split: the trial of %d + %d is kept: %s", ne, np, why);
				return;
			}
			if (ne > d->trial_from)
				d->lock_up = d->split_pics + SPLIT_LOCK;         /* (not this one again soon) */
			else
				d->lock_down = d->split_pics + SPLIT_LOCK;
			d->split_next = d->split_pics + SPLIT_EVERY;
			snprintf(why + strlen(why), sizeof(why) - strlen(why), "; the trial undone, not again for %d pictures",
			         SPLIT_LOCK);
			switch_begin(d, ne > d->trial_from ? 0 : 1, why);
			return;
		}
	}
	if (d->split_pics < d->split_next)
		return;
	d->split_next = d->split_pics + SPLIT_EVERY;
	have = look_shares(d, &be, &bp);
#ifdef THEVC_SPLIT_DEBUG
	thp_log("tee_hevc split debug: picture %u, busy entropy %d %%, pixel %d %% (%s)", d->split_pics, (int)(be * 100.0),
	        (int)(bp * 100.0), have ? "measured" : "none");
#endif
	if (!split_load(d, &le, &lp, &fi) || d->swing_k >= 0)
		return;                              /* (a swinging SPE balances the two sides by itself) */
	if ((use = split_use(d, &kind, rate)) < 0)
		return;                              /* (a window of SPLIT_WIN pictures of one kind first) */
	if (d->swing_allowed && d->split_pics >= d->lock_swing &&
	    (d->split_try == 2 || (have && !d->split_try && ((be * 100.0 >= SAT_BUSY && bp * 100.0 <= ROOM_BUSY && np > 1) ||
	                                                     (bp * 100.0 >= SAT_BUSY && be * 100.0 <= ROOM_BUSY && ne > 1))))) {
		/* (leaf 1.5.6) one side saturated, the other with room: one SPE of the side with room swings */
		int from = have && be < bp ? 0 : 1, k = -1;   /* (the side with room; split_try 2 without shares: pixel) */

		if ((from == 0 ? ne : np) < 2)
			from ^= 1;

		for (int i = 0; i < d->nspe; i++)
			if (d->spe[i].kind == from && (k < 0 || d->spe[i].qn < d->spe[k].qn))
				k = i;
		if (k < 0 || (from == 0 ? ne : np) < 2)
			return;
		d->trials++;
		d->trial_swing = 1;
		d->split_state = SPLIT_TRIAL;
		d->trial_before = use;
		d->trial_side = from ^ 1;            /* (the swinging SPE comes from the side with room, for the other) */
		d->trial_rate = rate[from ^ 1];
		d->swing_ticks = d->swing_max = 0;
		d->trial_kind = kind;
		d->trial_from = ne;
		d->trial_at = d->split_pics;
		d->swing_k = k;
		d->swing_base = from;
		d->swing_sw0 = d->swing_switches;
		d->swing_t0 = thp_ticks();
		d->swing_ent0 = ent_ticks(d, &d->spe[k], d->swing_t0);
		d->spe[k].swing = 1;
		d->spe[k].sw_jobs = 1;
		if (have)
			thp_log("tee_hevc split: SPE %d swings between the programs (a trial%s: the entropy SPEs were busy %d %% of "
			        "the time, the pixel SPEs %d %%; inter pictures need %s ms entropy, %s ms pixel with its waits; the "
			        "%s work comes to %s SPEs, the SPEs worked %d %% of the time)", k,
			        d->split_try == 2 ? " (split_try)" : "", (int)(be * 100.0 + 0.5), (int)(bp * 100.0 + 0.5),
			        ms_text(e, d, le), ms_text(p, d, lp), from ? "entropy" : "pixel", rate_text(ra, d->trial_rate),
			        (int)(use * 100.0 + 0.5));
		else
			thp_log("tee_hevc split: SPE %d swings between the programs (a trial (split_try); the %s work comes to %s "
			        "SPEs, the SPEs worked %d %% of the time)", k, from ? "entropy" : "pixel",
			        rate_text(ra, d->trial_rate), (int)(use * 100.0 + 0.5));
		return;
	}
	cur = split_rate(ne, ne + np, le, lp);
	best = ne;
	bestv = cur;
	for (int k = ne - 1; k <= ne + 1; k += 2)
		if (k >= 1 && k < ne + np && (k > ne ? d->split_pics >= d->lock_up : d->split_pics >= d->lock_down) &&
		    split_rate(k, ne + np, le, lp) > bestv) {
			best = k;
			bestv = split_rate(k, ne + np, le, lp);
		}
	if (d->split_try != 1 && (best == ne || bestv * 100.0 < cur * SPLIT_GAIN))
		return;
	if (best == ne) {
		/* (split_try 1: one SPE away, whatever the load says - back toward the start, else onward) */
		const int up = np > 1 && d->split_pics >= d->lock_up, down = ne > 1 && d->split_pics >= d->lock_down;

		best = down && ne > d->split_start_e ? ne - 1 : up ? ne + 1 : down ? ne - 1 : ne;
		if (best == ne)
			return;
	}
	if (best < 1 || best >= ne + np)
		return;
	d->trials++;
	d->trial_swing = 0;
	d->split_state = SPLIT_TRIAL;
	d->trial_before = use;
	d->trial_side = best > ne ? 0 : 1;
	d->trial_rate = rate[d->trial_side];
	d->trial_kind = kind;
	d->trial_from = ne;
	d->trial_at = d->split_pics;
	snprintf(why, sizeof(why), "a trial%s: inter pictures need %s ms entropy, %s ms pixel with its waits, %d.%d %% "
	         "intra; the SPEs worked %d %% of the time", d->split_try ? " (split_try)" : "", ms_text(e, d, le),
	         ms_text(p, d, lp), (int)(fi * 100.0), (int)(fi * 1000.0) % 10, (int)(use * 100.0 + 0.5));
	switch_begin(d, best > ne ? 1 : 0, why);
}

/* ---- the input ---------------------------------------------------------------------------------------------- */
static uint32_t ring_room(const thevc *d, uint32_t w, uint32_t n, uint32_t first_live, int any_live)
{
	if (!any_live)
		return n <= d->in_cap ? 0 : 0xFFFFFFFFu;
	if (w > first_live) {
		if (w + n <= d->in_cap)
			return w;
		return n < first_live ? 0 : 0xFFFFFFFFu;
	}
	return w + n < first_live ? w : 0xFFFFFFFFu;
}

/* a sample of length-prefixed NAL units: every length inside it */
static int sample_ok(const thevc *d, const uint8_t *p, size_t n)
{
	size_t pos = 0;

	while (pos < n) {
		size_t len = 0;

		if (n - pos < (size_t)d->nal_len_size)
			return 0;
		for (int i = 0; i < d->nal_len_size; i++)
			len = len << 8 | p[pos + (size_t)i];
		pos += (size_t)d->nal_len_size;
		if (len < 2 || len > n - pos)
			return 0;
		pos += len;
	}
	return 1;
}

int thevc_feed(thevc *d, const void *data, size_t size, int64_t pts)
{
	uint32_t done, nlive, w, at;
	const uint32_t padded = (uint32_t)((size + 127) & ~(size_t)127);

	if (!d || d->failed || !data || size == 0 || size > d->in_cap / 2)
		return -1;
	if (d->nal_len_size && !sample_ok(d, data, size))
		return -1;
	done = d->in_done;
	nlive = d->in_w - done;
	if (nlive >= INQ)
		return 0;
	w = nlive ? d->ring_w : 0;
	at = ring_room(d, w, padded, nlive ? d->inq[done % INQ].off : 0, nlive != 0);
	if (at == 0xFFFFFFFFu)
		return 0;
	memcpy(d->inbuf + at, data, size);
	d->inq[d->in_w % INQ].off = at;
	d->inq[d->in_w % INQ].size = (uint32_t)size;
	d->inq[d->in_w % INQ].pts = pts;
	d->ring_w = at + padded;
	if (!d->fed_any) {
		d->fed_any = 1;
		d->st_t0 = thp_ticks();
	}
	thp_sync();
	d->in_w++;
	thp_sync();
	thp_wake();
	return 1;
}

void thevc_end_of_stream(thevc *d)
{
	if (!d)
		return;
	d->eos = 1;
	thp_sync();
	thp_wake();
}

/* (leaf 1.5.2) a new picture of a size other than the carving's (the first slice segment nal, hevc_dec's peek np):
   1 when its buffer will be there - no picture of the old size in flight any more, and a slot of the new size free
   once the pictures hevc_dec gives back at it are gone (those it only holds; not those it will output) */
static int carve_ready(thevc *d, const hevc_next_pic *np)
{
	uint8_t going[NBUF];

	for (int i = 0; i < d->nflight; i++)
		if (d->fl[i].used)
			return 0;                        /* (the old size's pictures in flight first) */
	memset(going, 0, sizeof(going));
	for (int b = 0; b < NBUF; b++) {
		const pbuf *p = &d->buf[b];

		going[b] = np->new_cvs && p->refs == 1 && p->dec && p->making < 0 &&
		           (np->no_output_of_prior || !hevc_dec_holds_for_output(d->dec, handle_of(b)));
	}
	return carve_room(d, np->w, np->h, going);
}

/* what a NAL unit may need is there (hevc_dec's hooks then find it): 1, else 0 (d->held says why) */
static int nal_room(thevc *d, const uint8_t *nal, size_t size)
{
	int type, vcl;

	if (size < 2 || (((nal[0] & 1) << 5) | (nal[1] >> 3)))
		return 1;                            /* (other layers: hevc_dec skips them) */
	type = (nal[0] >> 1) & 63;
	vcl = type <= HEVC_NAL_CRA && (type <= HEVC_NAL_RASL_R || type >= HEVC_NAL_BLA_W_LP);
	if (!vcl)
		return 1;
	if (size > 2 && (nal[2] & 0x80)) {
		/* a new picture: a buffer, a slot for a picture in flight. While it cannot start, the picture before it is
		   ended (its pixel work does not wait for this one) */
		hevc_next_pic np;
		const int known = hevc_dec_peek_picture(d->dec, nal, size, &np);

		if (flight_free_count(d) == 0) {
			d->held |= 1u << W_FLIGHT;
			d->pending_end = 1;
			return 0;
		}
		if (known && (np.w != d->lay_w || np.h != d->lay_h) && np.w <= d->mw && np.h <= d->mh) {
			/* another size: the block carved anew for it (on_pic_get) */
			if (d->lay_w && !carve_ready(d, &np)) {
				d->held |= 1u << W_BUFFERS;
				d->pending_end = 1;
				return 0;
			}
		} else if (d->lay_w && bufs_free(d) == 0) {
			d->held |= 1u << W_BUFFERS;
			d->pending_end = 1;
			return 0;
		}
	}
	if (ejob_free_count(d) == 0) {
		d->held |= 1u << W_POOLS;
		d->pending_end = size > 2 && (nal[2] & 0x80);
		return 0;
	}
	if (size + 16 > d->slc.cap) {
		fail(d, "a slice segment of %u bytes: the slice data pool has %u (thevc_config.slice_bytes)", (unsigned)size,
		     d->slc.cap);
		return 0;
	}
	{
		uint32_t at;
		const int b = pool_alloc(&d->slc, (uint32_t)size + 16, &at);

		if (b < 0) {
			d->held |= 1u << W_POOLS;
			d->pending_end = size > 2 && (nal[2] & 0x80);
			return 0;
		}
		pool_free(&d->slc, b);
	}
	return 1;
}

/* one NAL unit to hevc_dec: 1 taken, 0 not now (no room), -1 the decoder stopped */
static int nal_take(thevc *d, const uint8_t *nal, size_t size, int64_t pts)
{
	int r;

	if (d->stop_input)
		return 1;
	if (size >= 3 && !(((nal[0] & 1) << 5) | (nal[1] >> 3))) {
		const int type = (nal[0] >> 1) & 63;
		const int vcl = type <= HEVC_NAL_CRA && (type <= HEVC_NAL_RASL_R || type >= HEVC_NAL_BLA_W_LP);

		if (vcl && (nal[2] & 0x80) && d->c.max_pictures && d->started >= d->c.max_pictures) {
			/* max_pictures: the picture before ends (an access unit delimiter), nothing more is parsed */
			static const uint8_t aud[3] = { HEVC_NAL_AUD << 1, 1, 0x50 };

			r = hevc_dec_nal(d->dec, aud, sizeof(aud));
			d->stop_input = 1;
			if (r) {
				fail(d, "%s: %s", code_name(r), hevc_dec_error(d->dec)->msg);
				return -1;
			}
			return 1;
		}
	}
	if (!nal_room(d, nal, size)) {
		if (d->pending_end) {
			/* (leaf 1.5.2) the picture before this one is complete: its end now, not when this one can start */
			d->pending_end = 0;
			d->why[0] = 0;
			if ((r = hevc_dec_end_picture(d->dec))) {
				fail(d, "%s: %s%s%s", code_name(r), hevc_dec_error(d->dec)->msg, d->why[0] ? ": " : "", d->why);
				return -1;
			}
		}
		return 0;
	}
	d->cur_pts = pts;
	d->why[0] = 0;
	r = hevc_dec_nal(d->dec, nal, size);
	if (r) {
		fail(d, "%s: %s%s%s", code_name(r), hevc_dec_error(d->dec)->msg, d->why[0] ? ": " : "", d->why);
		return -1;
	}
	return 1;
}

/* Annex B: the NAL unit put together goes to hevc_dec; 1 taken, 0 not now, -1 stopped */
static int annexb_pending(thevc *d)
{
	const int r = nal_take(d, d->nal, d->nal_len, d->nal_pts);

	if (r <= 0)
		return r;
	d->have_nal = 0;
	d->nal_len = 0;
	d->nal_pts = d->next_pts;                /* (the NAL unit after it began at the start code that ended it) */
	return 1;
}

/* the next step of the input: 1 something moved, 0 nothing to do now */
static int parse_step(thevc *d)
{
	int eos;
	uint32_t in_w;

	if (d->stop_input || d->flushed_dec)
		return 0;
	/* the feeder's indices, then what they point to (it wrote the pieces, then in_w, then eos) */
	eos = d->eos;
	thp_sync();
	in_w = d->in_w;
	thp_sync();
	if (d->nal_len_size) {
		/* samples: the NAL units of the oldest piece, behind their lengths */
		while (d->in_done != in_w) {
			const inchunk *c = &d->inq[d->in_done % INQ];
			const uint8_t *p = d->inbuf + c->off;
			size_t len = 0;
			int r;

			if (d->in_pos >= c->size) {
				d->in_pos = 0;
				thp_sync();
				d->in_done++;
				continue;
			}
			for (int i = 0; i < d->nal_len_size; i++)
				len = len << 8 | p[d->in_pos + (uint32_t)i];
			r = nal_take(d, p + d->in_pos + d->nal_len_size, len, c->pts);
			if (r <= 0)
				return 0;
			d->in_pos += (uint32_t)(d->nal_len_size + len);
			if (d->in_pos >= c->size && !d->stop_input && (r = hevc_dec_end_picture(d->dec))) {
				/* (leaf 1.5.2: the sample - an access unit - is complete, so is its picture: its end now) */
				fail(d, "%s: %s%s%s", code_name(r), hevc_dec_error(d->dec)->msg, d->why[0] ? ": " : "", d->why);
				return 0;
			}
			return 1;
		}
	} else {
		/* Annex B: the bytes go into the NAL unit being put together, up to the start code after it */
		if (d->have_nal)
			return annexb_pending(d) > 0;
		while (d->in_done != in_w) {
			const inchunk *c = &d->inq[d->in_done % INQ];
			const uint8_t *p = d->inbuf + c->off;
			uint32_t i = d->in_pos;

			while (i < c->size) {
				const uint8_t b = p[i];

				if (b == 0) {
					d->zeros++;
					i++;
					continue;
				}
				if (b == 1 && d->zeros >= 2) {
					/* a start code (its zeros, and the trailing zeros before them, belong to no NAL unit) */
					i++;
					d->zeros = 0;
					if (d->in_nal && d->nal_len > 0) {
						d->have_nal = 1;
						d->next_pts = c->pts;
						d->in_pos = i;
						if (d->in_pos >= c->size) {
							d->in_pos = 0;
							thp_sync();
							d->in_done++;
						}
						return annexb_pending(d) > 0;
					}
					d->in_nal = 1;
					d->nal_len = 0;
					d->nal_pts = c->pts;
					continue;
				}
				if (!d->in_nal) {
					d->zeros = 0;            /* (bytes before the first start code) */
					i++;
					continue;
				}
				/* the zero bytes before it belong to the NAL unit, then the run of non-zero bytes from here */
				{
					uint32_t e = i + 1;

					while (e < c->size && p[e] != 0)
						e++;
					if (d->nal_len + d->zeros + (e - i) > d->nal_cap) {
						fail(d, "a NAL unit larger than %u bytes (half of thevc_config.input_bytes)", d->nal_cap);
						return 0;
					}
					for (; d->zeros; d->zeros--)
						d->nal[d->nal_len++] = 0;
					memcpy(d->nal + d->nal_len, p + i, e - i);
					d->nal_len += e - i;
					i = e;
				}
			}
			d->in_pos = 0;
			thp_sync();
			d->in_done++;
		}
		if (eos && d->in_done == in_w && d->in_nal && d->nal_len > 0) {
			/* the end of the stream ends the last NAL unit (its trailing zeros are not part of it) */
			d->have_nal = 1;
			d->in_nal = 0;
			d->zeros = 0;
			return annexb_pending(d) > 0;
		}
	}
	if (eos && d->in_done == in_w && !d->have_nal && !d->flushed_dec) {
		const int r = hevc_dec_flush(d->dec);

		d->flushed_dec = 1;
		if (r)
			fail(d, "%s: %s", code_name(r), hevc_dec_error(d->dec)->msg);
		return 1;
	}
	if (d->in_done == in_w && !eos && !d->have_nal)
		d->held |= 1u << W_INPUT;
	return 0;
}

/* ---- the decoder's thread ------------------------------------------------------------------------------------ */
/* the pictures the app gave back */
static int take_releases(thevc *d)
{
	int moved = 0;

	while (d->rel_r != d->rel_w) {
		int b, g;

		thp_sync();                          /* (the entry after the index that says it is there) */
		b = d->relq[d->rel_r % RELQ].buf;
		g = d->relq[d->rel_r % RELQ].gen;
		thp_sync();
		d->rel_r++;
		if (g == d->gen) {
			buf_unref(d, b);
			d->app_holds--;
		}
		moved = 1;
	}
	return moved;
}

/* everything that can go on without waiting: releases, jobs to the SPEs, the next NAL unit, answers that came */
static void advance(thevc *d)
{
	for (;;) {
		int moved = take_releases(d);

		if (!d->failed && !d->cmd_flush && !d->cmd_close) {
			split_step(d);
			moved |= dispatch_entropy(d);
			moved |= dispatch_pixel(d);
			d->hook_moved = 0;
			if (parse_step(d) || d->hook_moved) {
				moved = 1;
				dispatch_entropy(d);         /* (the SPEs first: the parsing goes on afterwards) */
				dispatch_pixel(d);
			}
		}
		if (outstanding(d)) {
			thp_event ev;
			int r;

			while ((r = thp_wait(1, &ev)) == THP_EV_SPE || r == THP_EV_WAKE)
				if (r == THP_EV_SPE) {
					on_answer(d, &ev);
					moved = 1;
				}
		}
		if (!moved)
			break;
	}
}

/* after an error, for a flush or the close: every SPU wait on a line of a picture in flight ends */
static void unblock_all(thevc *d)
{
	for (int i = 0; i < d->nflight; i++)
		if (d->fl[i].used)
			flight_unblock(d, &d->fl[i]);
}

static int drained_now(thevc *d)
{
	int inc = 0, wait = 0;

	if (!(d->flushed_dec || d->stop_input) || d->failed)
		return 0;
	for (int i = 0; i < d->nflight; i++)
		if (d->fl[i].used)
			return 0;
	hevc_dec_pending(d->dec, &inc, &wait);
	return wait == 0 && outstanding(d) == 0;
}

/* a flush: everything fed and not handed out is gone; the next picture is an IRAP picture */
static void restart(thevc *d)
{
	for (int i = 0; i < d->nflight; i++)
		if (d->fl[i].used)
			flight_release(d, &d->fl[i]);
	for (int k = 0; k < MAX_EJOBS; k++)
		d->ej[k].used = 0;
	hevc_dec_reset(d->dec);
	for (int b = 0; b < NBUF; b++) {
		d->buf[b].refs = 0;                  /* (the app released every picture first: tee_hevc.h) */
		d->buf[b].dec = 0;
		d->buf[b].making = -1;
		if (d->buf[b].lay != d->lay_gen)
			d->buf[b].mem = NULL;
	}
	for (int k = 0; k < d->nspe; k++)
		if (d->spe[k].drain && d->spe[k].qn == 0)
			d->spe[k].drain = 0;             /* (a switch not begun yet: the load is measured anew) */
	if (d->swing_k >= 0)
		swing_stop(d, "a flush");             /* (leaf 1.5.6: the load is measured anew) */
	else if (d->split_state == SPLIT_TRIAL && spes_of(d, 0, 1) != d->trial_from)
		switch_begin(d, spes_of(d, 0, 1) > d->trial_from ? 0 : 1, "a flush during a trial: the split before it");
	d->pending_end = 0;
	pool_reset(&d->rec);
	pool_reset(&d->slc);
	d->in_done = d->in_w;
	d->in_pos = 0;
	d->have_nal = d->in_nal = 0;
	d->nal_len = d->zeros = 0;
	d->cur_flight = -1;
	d->started = 0;
	d->stop_input = 0;
	d->flushed_dec = 0;
	d->drained = 0;
	d->pic_index = 0;
	d->app_holds = 0;
	d->gen++;                                /* pictures of before are not the app's any more */
	d->st_pictures = d->st_decoded = d->st_retries = d->st_eretries = d->st_follows = 0;
	d->st_e_ticks = d->st_p_ticks = 0;
	d->st_px_refs = d->st_px_rows = d->st_px_rec = d->st_e_prog = 0;
	for (int k = 0; k < W_N; k++)
		d->st_t[k] = 0;
	for (int k = 0; k < d->nspe; k++) {
		d->spe[k].busy = d->spe[k].spu_ticks = 0;
		d->spe[k].jobs = 0;
		d->spe[k].ent_time = 0;
		d->spe[k].kind_from = thp_ticks();
	}
	d->switches = 0;
	d->switch_ticks = 0;
	d->split_pics = d->split_last = d->split_next = 0;
	d->rec_k[0] = d->rec_k[1] = 0;
	d->rec_n[0] = d->rec_n[1] = 0;
	memset(d->load, 0, sizeof(d->load));
	d->win_n = d->win_at = 0;
	d->inter_seen = 0;
	d->split_state = SPLIT_IDLE;
	d->trials = d->trials_kept = 0;
	d->trial_swing = 0;
	d->lock_up = d->lock_down = d->lock_swing = 0;
	d->look_n = 0;
	d->swing_switches = 0;
	d->fed_any = 0;
	d->st_t0 = d->st_t1 = 0;
	thp_sync();
}

/* after a time limit: what every SPE holds and where every picture in flight stands, for the log */
static void state_dump(thevc *d)
{
	for (int k = 0; k < d->nspe; k++) {
		const spe_t *s = &d->spe[k];
		char q[96] = "";
		int n = 0;

		for (int i = 0; i < s->qn; i++) {
			const int j = s->q[i];

			if (s->kind == 0)
				n += snprintf(q + n, sizeof(q) - (size_t)n, " ejob %d (POC %d slice %d)", j, d->fl[d->ej[j].flight].poc,
				              d->ej[j].slice_idx);
			else
				n += snprintf(q + n, sizeof(q) - (size_t)n, " POC %d job %d", d->fl[j >> 10].poc, j & 1023);
		}
		thp_log("tee_hevc state: SPE %d (%s%s) %d jobs:%s", k, kind_name(s->kind), s->drain ? ", switching" : "", s->qn, q);
	}
	for (int i = 0; i < d->nflight; i++) {
		const flight_t *f = &d->fl[i];
		char js[64] = "";

		if (!f->used)
			continue;
		for (int j = 0; j < f->njobs && j < 60; j++)
			js[j] = (char)('0' + f->jst[j]);
		thp_log("tee_hevc state: flight %d POC %d (decode %u) slices %d/%d sent %d ent_done %d px %d banded %d jobs "
		        "%d next %d done %d out %d [%s] retry %d/%d refs %d rec %u/%u row prog %u/%u entropy rows %u/%d col "
		        "flight %d%s", i, f->poc, f->decode_index, f->e_done, f->nslices, f->eq_n, f->ent_done, f->px_have,
		        f->banded, f->njobs, f->j_next, f->j_done, f->j_out, js, f->retry, f->retry_out, f->nref, f->rec_len,
		        f->rec_cap, d->buf[f->buf].prog->rows_y, (unsigned)f->pic_h, d->buf[f->buf].eprog->rows, f->pic_h_ctb,
		        f->col_flight, f->col_retry ? " (col retry)" : "");
	}
}

static void decoder_thread(void *arg)
{
	thevc *d = arg;
	const uint64_t limit = (uint64_t)(d->c.timeout_ms > 0 ? d->c.timeout_ms : 10000) * 1000u * (uint64_t)d->mhz;
	int unblocked = 0;

	d->t_end = 0;
	for (;;) {
		thp_event ev;
		uint64_t t0;
		unsigned why;
		int out, r;

		d->held = 0;
		advance(d);
		out = outstanding(d);
		if ((d->failed || (d->cmd_flush && !d->flush_ack) || d->cmd_close) && !unblocked) {
			d->stopping = 1;
			unblock_all(d);
			unblocked = 1;
		}
		if (!out) {
			if (d->cmd_close)
				break;
			if (d->cmd_flush && !d->flush_ack) {
				restart(d);
				unblocked = 0;
				d->stopping = 0;
				d->flushes++;
				d->flush_ack = 1;
				thp_sync();
				continue;
			}
			if (!d->drained && drained_now(d)) {
				d->drained = 1;              /* (the pictures in the output queue are still the app's to fetch) */
				thp_sync();
			}
		}
		if (d->hung && d->cmd_close)
			break;
		if (!out && !d->failed && (d->held & 1u << W_BUFFERS) && !d->app_holds && flight_free_count(d) == d->nflight) {
			/* nothing runs, the app holds no picture, and still no buffer is free: the DPB has them all */
			fail(d, "no picture buffer comes free: the stream needs more than %d of %dx%d (thevc_config.pictures)",
			     d->lay_n, d->lay_w, d->lay_h);
			continue;
		}
		if (!out && !d->failed)
			for (int i = 0; i < d->nflight; i++)
				if (d->fl[i].used && d->fl[i].grow) {
					/* nothing runs that could give room back: its records do not fit */
					fail(d, "picture POC %d (decode %u): its records need more than %u bytes and the records pool (%u "
					     "bytes) has no more room (thevc_config.records_bytes)", d->fl[i].poc, d->fl[i].decode_index,
					     d->fl[i].rec_cap, d->rec.cap);
					break;
				}
		why = (out ? 1u << W_BUSY : 0) | (d->failed || d->drained ? 0 : d->held);
		t0 = thp_ticks();
		if (d->t_end)
			d->st_t[W_PPU] += (double)(t0 - d->t_end);
		r = thp_wait(100000, &ev);
		d->t_end = thp_ticks();
		for (int k = 0; why; k++, why >>= 1)
			if (why & 1)
				d->st_t[k] += (double)(d->t_end - t0);
		if (r == THP_EV_SPE)
			on_answer(d, &ev);
		else if (r < 0 && !d->hung) {
			fail(d, "the event queue failed");
			d->hung = 1;
		}
		if (out && !d->hung) {
			const uint64_t now = thp_ticks();

			for (int k = 0; k < d->nspe; k++)
				if (d->spe[k].qn && now > d->spe[k].t_head && now - d->spe[k].t_head > limit) {
					fail(d, "SPE %d (%s) did not answer within %d ms (%d jobs out)", k,
					     kind_name(d->spe[k].kind), d->c.timeout_ms > 0 ? d->c.timeout_ms : 10000, out);
					state_dump(d);
					d->hung = 1;
					break;
				}
		}
	}
}

/* ---- open, close, flush -------------------------------------------------------------------------------------- */
/* the NAL units of an hvcC record (ISO/IEC 14496-15 8.3.3.1): the length field's size (1, 2, 4), or -1 */
static int hvcc_walk(const uint8_t *p, size_t n, int (*fn)(void *user, const uint8_t *nal, size_t size), void *user)
{
	size_t pos = 23;
	int len_size, arrays;

	if (!p || n < 23 || p[0] > 1)
		return -1;
	len_size = (p[21] & 3) + 1;
	if (len_size == 3)
		return -1;
	arrays = p[22];
	for (int a = 0; a < arrays; a++) {
		int nalus;

		if (n - pos < 3)
			return -1;
		nalus = p[pos + 1] << 8 | p[pos + 2];
		pos += 3;
		for (int i = 0; i < nalus; i++) {
			size_t len;

			if (n - pos < 2)
				return -1;
			len = (size_t)p[pos] << 8 | p[pos + 1];
			pos += 2;
			if (len > n - pos)
				return -1;
			if (fn && len >= 2 && fn(user, p + pos, len) != 0)
				return -1;
			pos += len;
		}
	}
	return len_size;
}

static int hvcc_nal(void *user, const uint8_t *nal, size_t size)
{
	thevc *d = user;
	const int r = hevc_dec_nal(d->dec, nal, size);

	if (r)
		snprintf(d->err, sizeof(d->err), "the hvcC record's NAL unit (type %d): %.150s", (nal[0] >> 1) & 63,
		         hevc_dec_error(d->dec)->msg);
	return r;
}

static void free_all(thevc *d)
{
	if (d->dec)
		hevc_dec_close(d->dec);
	thp_free(d->rec.base);
	thp_free(d->slc.base);
	thp_free(d->inbuf);
	thp_free(d->nal);
	thp_free(d->fl_mem);
	thp_free(d->ej_mem);
	if (d->pic_own)
		thp_free(d->pic_mem);
	free(d->hvcc);
	free(d);
}

thevc *thevc_open(const thevc_config *c, char *err, int errlen)
{
	thevc *d = NULL;
	const thevc_config *cc = c;
	int ok = 1, plat_up = 0;

#define OPEN_FAIL(...) do { if (err && errlen > 0) snprintf(err, (size_t)errlen, __VA_ARGS__); \
                            if (d) { if (plat_up) { thp_spes_stop_all(THP_STOP_WAIT_US); thp_shutdown(); } \
                                     free_all(d); } return NULL; } while (0)
	if (!c || c->entropy_spes < 1 || c->pixel_spes < 1 || c->entropy_spes + c->pixel_spes > THP_MAX_SPES ||
	    c->max_width < 16 || c->max_height < 16 || c->max_width > HEVC_MAX_W || c->max_height > HEVC_MAX_H ||
	    c->bands < 0 || c->bands > 2 || c->queue < 0 || c->queue > 2 || c->pixel_queue < 0 || c->pixel_queue > 2 ||
	    c->band_rows < 0 ||
	    (c->hvcc && c->hvcc_size < 23))
		OPEN_FAIL("the configuration is not one the decoder takes (SPEs %d + %d, at most %d; %d x %d up to %d x %d)",
		          c ? c->entropy_spes : 0, c ? c->pixel_spes : 0, THP_MAX_SPES, c ? c->max_width : 0,
		          c ? c->max_height : 0, HEVC_MAX_W, HEVC_MAX_H);
	d = calloc(1, sizeof(*d));
	if (!d)
		OPEN_FAIL("no memory");
	d->c = *cc;
	d->c.hvcc = NULL;
	if (c->hvcc) {
		d->hvcc = malloc(c->hvcc_size);
		if (!d->hvcc)
			OPEN_FAIL("no memory");
		memcpy(d->hvcc, c->hvcc, c->hvcc_size);
		d->hvcc_size = c->hvcc_size;
		d->nal_len_size = hvcc_walk(d->hvcc, d->hvcc_size, NULL, NULL);
		if (d->nal_len_size < 0)
			OPEN_FAIL("the hvcC record is not one (HEVCDecoderConfigurationRecord)");
	}
	d->nspe = 0;
	d->queue = c->queue ? c->queue : 2;
	/* (leaf 1.5.2) a pixel job is long (tens to hundreds of ms): one at a time by default - a job queued behind another
	   would wait while an SPE that finished idles, and pictures that follow it could not start before it runs */
	d->pqueue = c->pixel_queue ? c->pixel_queue : 1;
	d->npics = cfg_pictures(c);
	d->nflight = cfg_flight(c);
	d->bands = c->bands;
	d->band_rows = c->band_rows ? c->band_rows : 1;
	d->ref_wait = c->ref_wait;
	d->col_wait = c->col_wait;
	d->fixed_split = c->fixed_split;
	d->switch_every = c->switch_every > 0 ? c->switch_every : 0;
	d->split_start_e = c->entropy_spes;
	d->split_try = c->split_try;
	d->swing_allowed = c->swing >= 0;
	d->swing_k = -1;
	d->mw = r64(c->max_width);
	d->mh = r64(c->max_height);
	d->jobs_max = jobs_max_of(d->mh);
	d->cur_flight = -1;
	d->in_cap = cfg_input(c);
	d->nal_cap = d->in_cap / 2 + 64;
	d->rec_pp = cfg_rec_pp(c);
	d->rec.cap = cfg_records(c);
	d->slc.cap = cfg_slices(c);
	d->buf_bytes = buf_size(d->mw, d->mh);
	d->pic_bytes = thevc_picture_memory_size(c);
	d->fl_bytes = flight_size(d->mw, d->mh);
	thp_set_log(c->log);
	/* the SPEs first (lv2 takes their contexts from the same user memory), then the memory */
	if (thp_init() != 0) {
		thp_shutdown();
		OPEN_FAIL("the event queue did not come");
	}
	plat_up = 1;
	if ((d->prog_e = thp_program_add(IMAGE_ENTROPY, "spu_entropy")) < 0 ||
	    (d->prog_p = thp_program_add(IMAGE_PIXEL, "spu_pixel")) < 0)
		OPEN_FAIL("the SPU programs did not load");
	for (int k = 0; k < c->entropy_spes + c->pixel_spes; k++) {
		if (thp_spe_start(k, k < c->entropy_spes ? d->prog_e : d->prog_p, NULL) != 0) {
			d->nspe = k;
			OPEN_FAIL("SPE %d (%s) did not start", k, k < c->entropy_spes ? "entropy" : "pixel");
		}
		d->spe[k].kind = k >= c->entropy_spes;
		d->spe[k].kind_from = thp_ticks();
		d->nspe = k + 1;
	}
	d->mhz = thp_tick_mhz();
	/* the entropy program's limit of a wait on a progress line (its decrementer runs at the timebase: 79.8 MHz on the
	   PS3; the Mac's stand-in counts reads) */
	{
		const double t = c->col_wait_ticks ? (double)c->col_wait_ticks : 2.0e6 * d->mhz;

		d->eprog_limit = t >= 4.0e9 ? 0xF0000000u : (uint32_t)t;
	}
	if (c->picture_memory) {
		if (((uintptr_t)c->picture_memory & 0xFFFFF) || c->picture_memory_bytes < d->pic_bytes)
			OPEN_FAIL("the picture memory must be 1 MB aligned and hold %u bytes", (unsigned)d->pic_bytes);
		d->pic_mem = c->picture_memory;
	} else {
		d->pic_mem = thp_alloc(d->pic_bytes, 1 << 20);
		d->pic_own = 1;
	}
	ok &= d->pic_mem != NULL;
	ok &= (d->rec.base = thp_alloc(d->rec.cap, 128)) != NULL;
	ok &= (d->slc.base = thp_alloc(d->slc.cap, 128)) != NULL;
	ok &= (d->inbuf = thp_alloc(d->in_cap, 128)) != NULL;
	ok &= (d->nal = thp_alloc(d->nal_cap, 128)) != NULL;
	ok &= (d->fl_mem = thp_alloc(d->fl_bytes * (size_t)d->nflight, 128)) != NULL;
	ok &= (d->ej_mem = thp_alloc((a128(sizeof(hevc_ejob)) + a128(sizeof(hevc_eres))) * MAX_EJOBS, 128)) != NULL;
	if (!ok)
		OPEN_FAIL("no memory: the decoder needs %u MB (%u MB of it pictures)", (unsigned)(thevc_memory_size(c) >> 20),
		          (unsigned)(d->pic_bytes >> 20));
	d->mem_total = thevc_memory_size(c);
	/* the picture buffers: carved by the first picture's size (on_pic_get) */
	for (int b = 0; b < NBUF; b++) {
		d->buf[b].making = -1;
		d->buf[b].slot = -1;
	}
	/* the flights */
	for (int i = 0; i < d->nflight; i++) {
		uint8_t *p = d->fl_mem + (size_t)i * d->fl_bytes;
		flight_t *f = &d->fl[i];
		const int jm = d->jobs_max;

		f->pj = (hevc_pjob *)p;
		p += a128(sizeof(hevc_pjob) * (size_t)(jm + 1));
		f->pr = (hevc_pres *)p;
		p += a128(sizeof(hevc_pres) * (size_t)(jm + 1));
		f->rowprog = (hevc_pprog *)p;
		p += a128(sizeof(hevc_pprog) * (size_t)jm);
		f->pslices = (hevc_pslice *)p;
		p += a128(sizeof(hevc_pslice) * HEVC_MAX_SLICES);
		f->pinter = (hevc_pinter *)p;
		p += a128(sizeof(hevc_pinter) * HEVC_MAX_SLICES);
		f->scaling = (hevc_scaling *)p;
		p += a128(sizeof(hevc_scaling));
		f->carry = p;
		p += a128(HEVC_PCARRY_BYTES(d->mw, (d->mw + 15) / 16));
		f->bnd = p;
		p += a128(HEVC_EJOB_BND_BYTES);
		f->rowoff = (uint32_t *)p;
		p += a128(4 * (size_t)(jm + 1));
		f->boff = (uint32_t *)p;
		p += a128(4 * (size_t)(jm + 1));
		f->jseq = (uint32_t *)p;
		p += a128(4 * (size_t)(jm + 1));
		f->jst = p;
		f->jspe = p + jm + 1;
		memset(f->bnd, 0, HEVC_EJOB_BND_BYTES);
		memset(f->rowprog, 0, sizeof(hevc_pprog) * (size_t)jm);
	}
	for (int k = 0; k < MAX_EJOBS; k++) {
		uint8_t *p = d->ej_mem + (size_t)k * (a128(sizeof(hevc_ejob)) + a128(sizeof(hevc_eres)));

		d->ej[k].job = (hevc_ejob *)p;
		d->ej[k].res = (hevc_eres *)(p + a128(sizeof(hevc_ejob)));
	}
	/* the PPU side of hevc/common, with pictures in flight */
	{
		hevc_dec_opts o;
		hevc_dec_pool pool;

		memset(&o, 0, sizeof(o));
		o.entropy_slice = on_slice;
		o.entropy_user = d;
		o.check_hash = c->check_hash;
		d->dec = hevc_dec_open(&o, on_out, d, &d->derr);
		if (!d->dec)
			OPEN_FAIL("no memory for the decoder's state");
		hevc_dec_set_pixel(d->dec, on_pixels, d);
		pool.pic_get = on_pic_get;
		pool.pic_put = on_pic_put;
		hevc_dec_set_async(d->dec, &pool, d);
		if (hevc_dec_reserve(d->dec, d->nal_cap) != 0 || hevc_dec_error(d->dec)->code)
			OPEN_FAIL("the decoder: %s", hevc_dec_error(d->dec)->msg);
	}
	if (d->hvcc && hvcc_walk(d->hvcc, d->hvcc_size, hvcc_nal, d) < 0)
		OPEN_FAIL("%s", d->err[0] ? d->err : "the hvcC record's parameter sets");
	d->err[0] = 0;
	d->thread = thp_thread_start(decoder_thread, d, 1000, 256 * 1024, "teehevc");
	if (!d->thread)
		OPEN_FAIL("the decoder's thread did not start");
#undef OPEN_FAIL
	{
		char m_pic[24], m_rec[24], m_slc[24], m_in[24], m_fl[24], m_tot[24], m_pp[24];

		thp_log("tee_hevc %s: %d entropy + %d pixel SPEs (%d / %d jobs each at a time; %s), up to %d x %d, %s; %d "
		        "pictures in flight, %s, references %s, collocated pictures %s", TEE_HEVC_VERSION, c->entropy_spes,
		        c->pixel_spes, d->queue, d->pqueue,
		        d->switch_every ? "an SPE switches its program every few pictures (switch_every)" :
		        d->fixed_split ? "the split stays" : "the split follows the load", c->max_width, c->max_height,
		        d->nal_len_size ? "length-prefixed samples (hvcC)" : "Annex B", d->nflight,
		        d->bands == 0 ? "whole pictures" : d->bands == 1 ? "every picture in bands" : "intra pictures in bands",
		        d->ref_wait ? "complete" : "followed by their progress lines",
		        d->col_wait ? "complete" : "followed by their entropy progress lines");
		thp_log("tee_hevc memory: %llu bytes (%s MB): pictures %d x %llu (%s MB%s; smaller pictures: as many as fit, at "
		        "most %d), records %s MB (a picture at most %s MB), slice data %s MB, input %s MB + %u, flights %d x %llu "
		        "(%s MB), entropy jobs %d", (unsigned long long)
		        d->mem_total, mb_text(m_tot, d->mem_total), d->npics, (unsigned long long)d->buf_bytes,
		        mb_text(m_pic, d->pic_bytes), d->pic_own ? "" : ", the app's block", MAX_PICS, mb_text(m_rec, d->rec.cap),
		        mb_text(m_pp, d->rec_pp), mb_text(m_slc, d->slc.cap), mb_text(m_in, d->in_cap), (unsigned)d->nal_cap,
		        d->nflight, (unsigned long long)d->fl_bytes, mb_text(m_fl, d->fl_bytes * (size_t)d->nflight), MAX_EJOBS);
	}
	return d;
}

static void waits_line(const thevc *d)
{
	char t[W_N][24];
	static const char *const name[W_N] = { "input", "buffers", "flight", "pools", "busy", "ppu" };
	char line[400];
	int n = 0;

	for (int k = 0; k < W_N; k++) {
		const unsigned long long ms = (unsigned long long)(d->st_t[k] / (d->mhz * 1000.0) + 0.5);

		snprintf(t[k], sizeof(t[k]), "%llu", ms);
		n += snprintf(line + n, sizeof(line) - (size_t)n, "%s%s %s ms", k ? ", " : "", name[k], t[k]);
	}
	thp_log("tee_hevc waits: %s - %d pictures decoded, %d out, %d retries, %d entropy jobs followed a collocated "
	        "picture's rows (%d ran again), %d records grown, %d flushes", line, d->st_decoded, d->st_pictures,
	        d->st_retries, d->st_follows, d->st_eretries, d->st_rec_grows, d->flushes);
	{
		/* (leaf 1.5.2) the split: the programs now, the switches, the entropy SPEs on average (tenths) */
		const uint64_t now = thp_ticks(), wall = d->st_t0 && now > d->st_t0 ? now - d->st_t0 : 0;
		uint64_t ent = 0;
		char kinds[THP_MAX_SPES + 1];
		unsigned long long tenths;

		for (int k = 0; k < d->nspe; k++) {
			ent += ent_ticks(d, &d->spe[k], now);
			kinds[k] = d->spe[k].kind == 0 ? 'E' : d->spe[k].kind == 1 ? 'P' : '-';
		}
		kinds[d->nspe] = 0;
		tenths = wall ? (unsigned long long)((double)ent * 10.0 / (double)wall + 0.5) : 0;
		thp_log("tee_hevc split: SPEs %s at the end, %d switches (%llu us; %u of a swinging SPE), entropy SPEs on average "
		        "%llu.%llu, %d carvings of the picture block", kinds, d->switches,
		        (unsigned long long)((double)d->switch_ticks / d->mhz), d->swing_switches, tenths / 10, tenths % 10,
		        d->lay_changes);
	}
}

void thevc_close(thevc *d)
{
	if (!d)
		return;
	d->cmd_close = 1;
	thp_sync();
	thp_wake();
	thp_thread_join(d->thread);
	waits_line(d);
	thp_spes_stop_all(THP_STOP_WAIT_US);
	thp_shutdown();
	free_all(d);
}

int thevc_flush(thevc *d)
{
	int waited = 0;

	if (!d || d->failed)
		return -1;
	d->flush_ack = 0;
	d->cmd_flush = 1;
	thp_sync();
	thp_wake();
	while (!d->flush_ack && !d->failed && waited < 30000) {
		thp_sleep_us(1000);
		waited++;
		if (!(waited & 15))
			thp_wake();
	}
	if (!d->flush_ack) {
		if (!d->failed)
			fail(d, "a flush did not finish");
		return -1;
	}
	d->ring_w = 0;
	d->eos = 0;
	thp_sync();
	d->cmd_flush = 0;
	thp_sync();
	thp_wake();
	return 0;
}

/* ---- pictures (the app's display thread) --------------------------------------------------------------------- */
int thevc_get_picture(thevc *d, thevc_picture *pic)
{
	if (!d || !pic)
		return -1;
	while (d->out_r != d->out_w) {
		const outpic *o = &d->outq[d->out_r % OUTQ];
		const pbuf *b;

		thp_sync();
		if (o->gen != d->gen) {
			d->out_r++;                      /* (from before a flush) */
			continue;
		}
		b = &d->buf[o->buf];
		pic->y = o->y;                       /* (hevc_dec's output: cropped to the conformance window) */
		pic->u = o->u;
		pic->v = o->v;
		pic->stride_y = b->sy;
		pic->stride_c = b->sc;
		pic->width = o->w;
		pic->height = o->h;
		pic->pts = o->pts;
		pic->poc = o->poc;
		pic->index = o->index;
		pic->decode_index = o->decode_index;
		pic->offset_y = (uint32_t)(pic->y - d->pic_mem);
		pic->offset_u = (uint32_t)(pic->u - d->pic_mem);
		pic->offset_v = (uint32_t)(pic->v - d->pic_mem);
		pic->out_ = o->buf;
		pic->gen_ = o->gen;
		thp_sync();
		d->out_r++;
		thp_sync();
		thp_wake();
		return 1;
	}
	return d->failed || d->drained ? -1 : 0;
}

void thevc_release_picture(thevc *d, const thevc_picture *pic)
{
	if (!d || !pic || pic->gen_ != d->gen || d->rel_w - d->rel_r >= RELQ)
		return;
	d->relq[d->rel_w % RELQ].buf = pic->out_;
	d->relq[d->rel_w % RELQ].gen = pic->gen_;
	thp_sync();
	d->rel_w++;
	thp_sync();
	thp_wake();
}

void thevc_copy_i420(const thevc_picture *pic, uint8_t *dst)
{
	const int cw = (pic->width + 1) / 2, ch = (pic->height + 1) / 2;

	for (int y = 0; y < pic->height; y++, dst += pic->width)
		memcpy(dst, pic->y + (size_t)y * pic->stride_y, (size_t)pic->width);
	for (int y = 0; y < ch; y++, dst += cw)
		memcpy(dst, pic->u + (size_t)y * pic->stride_c, (size_t)cw);
	for (int y = 0; y < ch; y++, dst += cw)
		memcpy(dst, pic->v + (size_t)y * pic->stride_c, (size_t)cw);
}

const char *thevc_error(const thevc *d)
{
	return !d ? "no decoder" : d->failed ? d->err : NULL;
}

void thevc_picture_memory(const thevc *d, void **base, size_t *size)
{
	if (base)
		*base = d ? d->pic_mem : NULL;
	if (size)
		*size = d ? d->pic_bytes : 0;
}

int thevc_size(const thevc *d, int *width, int *height)
{
	if (!d || !d->size_w)
		return 0;
	if (width)
		*width = d->size_w;
	if (height)
		*height = d->size_h;
	return 1;
}

void thevc_get_stats(const thevc *d, thevc_stats *s)
{
	const double ms = d->mhz * 1000.0;
	const uint64_t now = thp_ticks();
	const double wall = d->st_t0 ? (double)(now - d->st_t0) : 0;

	memset(s, 0, sizeof(*s));
	s->pictures = d->st_pictures;
	s->decoded = d->st_decoded;
	s->retries = d->st_retries;
	{
		hevc_dec_stats ds;

		hevc_dec_get_stats(d->dec, &ds);
		s->skipped = (int)ds.pictures_skipped;
		s->hash_checked = (int)ds.hash_checked;
		s->hash_mismatch = (int)ds.hash_mismatch;
	}
	if (d->st_t1 > d->st_t0 && d->st_t0)
		s->fps = d->st_decoded / ((double)(d->st_t1 - d->st_t0) / (ms * 1000.0));
	if (d->st_decoded) {
		s->entropy_ms = d->st_e_ticks / ms / d->st_decoded;
		s->pixel_ms = d->st_p_ticks / ms / d->st_decoded;
	}
	s->spes = d->nspe;
	s->entropy_spes = 0;
	{
		double ent = 0;

		for (int k = 0; k < d->nspe && k < 6; k++) {
			const spe_t *p = &d->spe[k];
			const double busy = (double)p->busy + (p->qn ? (double)(now - p->busy_from) : 0);

			s->spe_busy[k] = wall > 0 ? busy / wall : 0;
			s->spe_work[k] = wall > 0 ? (double)p->spu_ticks / wall : 0;
			s->spe_kind[k] = p->kind;
			s->entropy_spes += p->kind == 0;
			ent += (double)ent_ticks(d, p, now);
		}
		s->entropy_spes_mean = wall > 0 ? ent / wall : 0;
	}
	s->switches = d->switches;
	s->split_trials = d->trials;
	s->split_kept = d->trials_kept;
	s->swing_switches = (int)d->swing_switches;
	s->switch_ms = (double)d->switch_ticks / ms;
	s->entropy_retries = d->st_eretries;
	s->entropy_follows = d->st_follows;
	s->rec_grows = d->st_rec_grows;
	s->e_wait_col_ms = d->st_e_prog / ms;
	s->wait_input_ms = d->st_t[W_INPUT] / ms;
	s->wait_buffers_ms = d->st_t[W_BUFFERS] / ms;
	s->wait_flight_ms = d->st_t[W_FLIGHT] / ms;
	s->wait_pools_ms = d->st_t[W_POOLS] / ms;
	s->busy_ms = d->st_t[W_BUSY] / ms;
	s->ppu_ms = d->st_t[W_PPU] / ms;
	s->px_wait_refs_ms = d->st_px_refs / ms;
	s->px_wait_rows_ms = d->st_px_rows / ms;
	s->px_wait_rec_ms = d->st_px_rec / ms;
	s->memory = d->mem_total;
}

/* ---- probe ---------------------------------------------------------------------------------------------------- */
typedef struct {
	thevc_info *info;
	int sps_seen;
	hevc_rbsp rbsp;
	hevc_sps *sps;
	hevc_pps *pps;
	int bad;
} probe_ctx;

static int probe_nal(void *user, const uint8_t *nal, size_t size)
{
	probe_ctx *p = user;
	hevc_err e = { 0, { 0 } }, unsup = { 0, { 0 } };
	hevc_br b;
	const int type = size >= 2 ? (nal[0] >> 1) & 63 : -1;
	thevc_info *in = p->info;

	if ((type != HEVC_NAL_SPS || p->sps_seen) && (type != HEVC_NAL_PPS || in->pps_seen || !p->sps_seen))
		return 0;
	if (hevc_rbsp_extract(&p->rbsp, nal, size, &e) != 0) {
		p->bad = 1;
		return 0;
	}
	hevc_br_init(&b, p->rbsp.buf, p->rbsp.size, NULL, 16);
	if (type == HEVC_NAL_SPS) {
		const hevc_sps *s = p->sps;

		if (hevc_sps_parse(&b, p->sps, &unsup, &e) != 0) {
			p->bad = 1;
			return 0;
		}
		p->sps_seen = 1;
		in->coded_width = s->pic_w;
		in->coded_height = s->pic_h;
		in->width = s->pic_w - s->conf_left - s->conf_right;
		in->height = s->pic_h - s->conf_top - s->conf_bottom;
		in->profile_idc = s->profile_idc;
		in->level_idc = s->level_idc;
		in->bit_depth = s->bit_depth;
		in->chroma_format_idc = s->chroma_format_idc;
		in->ctb_size = s->ctb_size;
		in->dpb_size = s->max_dec_pic_buffering;
		in->supported = !unsup.code;
		if (unsup.code)
			snprintf(in->why, sizeof(in->why), "%.110s", unsup.msg);
	} else {
		if (hevc_pps_parse(&b, p->pps, &unsup, &e) != 0)
			return 0;
		in->pps_seen = 1;
		in->tiles = p->pps->tiles;
		in->wpp = p->pps->entropy_sync;
		if (unsup.code && in->supported) {
			in->supported = 0;
			snprintf(in->why, sizeof(in->why), "%.110s", unsup.msg);
		}
	}
	return 0;
}

int thevc_probe(const void *data, size_t size, int hvcc, thevc_info *info)
{
	probe_ctx p;
	thevc_info tmp;
	int ret;

	if (!info)
		info = &tmp;
	memset(info, 0, sizeof(*info));
	if (!data || size < 4)
		return -1;
	memset(&p, 0, sizeof(p));
	p.info = info;
	p.sps = malloc(sizeof(hevc_sps));
	p.pps = malloc(sizeof(hevc_pps));
	if (!p.sps || !p.pps) {
		free(p.sps);
		free(p.pps);
		return -1;
	}
	if (hvcc) {
		if (hvcc_walk(data, size, probe_nal, &p) < 0)
			p.bad = 1;
	} else {
		const uint8_t *b = data;
		size_t pos = 0;

		for (;;) {
			size_t s, e, next;

			if (!hevc_annexb_next(b + pos, size - pos, 1, &s, &e, &next))
				break;
			probe_nal(&p, b + pos + s, e - s);
			pos += next;
			if (p.sps_seen && info->pps_seen)
				break;
		}
	}
	hevc_rbsp_free(&p.rbsp);
	free(p.sps);
	free(p.pps);
	ret = p.sps_seen ? 1 : p.bad ? -1 : 0;
	if (ret == 1 && info->supported && info->tiles) {
		info->supported = 0;
		snprintf(info->why, sizeof(info->why), "tiles");
	}
	return ret;
}
