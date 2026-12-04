/* TEE HEVC SPU Test - spu_pixel: the pixel side of TEE's HEVC decoder on one SPE - intra prediction, inter prediction
   from the reference pictures, scaling and inverse transforms, PCM and transquant bypass, deblocking and SAO - for the
   CTB rows of one picture per job (hevc/common/hevc_pjob.h), from the records the entropy side wrote (hevc_rec.h).
   Every sample equals the Mac model's (hevc_recon.c, hevc_inter.c, hevc_intra.c, hevc_tr.c, hevc_dbk.c, hevc_sao.c);
   the arithmetic is px_kern.h's.

   Started once per SPE and kept running (thp_plat.h): every word in its inbound mailbox is the address of a hevc_pjob;
   it fetches the job, decodes the rows, puts a hevc_pres and throws THP_ANSWER(seq, status) with data1 = ticks_total.
   The word 0 ends it: spu_thread_exit(the number of jobs taken).

   Per CTB (raster order), in the local store (hevc_pjob.h has the regions and why they need no more than this):
     1. the carry of the CTB row above (prefetched one CTB ahead): its unfiltered and deblocked bottom rows into the
        window, its side information into the 4x4 maps, its SAO parameters and slice into the CTB history;
     2. reconstruction: the CTU record walked coding unit by coding unit; intra prediction from the window's unfiltered
        samples, inter prediction from reference windows that are in the local store already (below), residuals on top;
        the 4x4 maps (QpY, flags) and the BS map of the record;
     3. deblocking of the region [x0 - 4, x0 + S - 4) x [y0 - 4, y0 + S - 4) (chroma - 2) in the window;
     4. the carry for the row below (if any) out to main memory;
     5. SAO of the region [x0 - 16, x0 + S - 16) x [y0 - 5, y0 + S - 5) (chroma: 16-aligned columns, rows - 3) from the
        window into an output buffer, written to the picture by one DMA list;
     6. the window, the maps and the history move one CTB to the left.
   Reference windows: a planner walks the records ahead of the reconstruction (up to the record ring's reach), takes the
   inter prediction units in batches, puts the windows of a batch that read the same reference picture into common
   boxes (as long as a box stays small), asks for every box with one DMA list per plane (rows above / below the picture
   repeat its first / last row; columns beyond its left / right edge are filled with the edge sample once the box is
   there) into a ring of 32 KB, and the reconstruction takes the batches in order.

   Local store: hevc/tools/check_spu_pixel.mjs build checks code + data + bss + the deepest stack.
   Times: the decrementer (79.8 MHz on the PS3) from taking the job's address out of the mailbox to the result's DMA.
   The Mac simulation (hevc/mac/spu_pixel_sim.c) compiles this file with stand-in SPU headers and calls spe_take_job for
   each job; the code under __SPU__ alone (the mailbox loop, the stack scan) is the console's only. */
#define HEVC_SPU 1

#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <stdarg.h>
#include <stddef.h>
#include <string.h>
#include <sys/spu_event.h>
#include <sys/spu_thread.h>

#include "thp_plat.h"
#include "hevc_pjob.h"
#include "hevc_rec.h"
#include "px_kern.h"
#include "px_vec.h"
#include "px_sao.h"
#include "px_dbk.h"
#define STRIP 32                             /* luma rows of a prediction unit predicted at a time (chroma 16) */
#include "px_mc.h"
#include "px_tr.h"
#include "px_ip.h"

/* ---- DMA ------------------------------------------------------------------------------------------------------- */
#define TAG_JOB    0                         /* the job, the result, the tables */
#define TAG_REC    1                         /* + ring slot (RNS) */
#define TAG_CIN    5                         /* + carry-in buffer (2) */
#define TAG_COUT   7                         /* + carry-out buffer (2) */
#define TAG_OUT    9                         /* the picture's write-back */
#define TAG_PROG   10                        /* progress lines */
#define TAG_SLICE  11                        /* a slice's inter prediction table */
#define TAG_REF    16                        /* + batch % 8: reference boxes */

static hevc_pjob job __attribute__((aligned(128)));
static hevc_pres res __attribute__((aligned(128)));

static inline void wait_tags(uint32_t mask)
{
	mfc_write_tag_mask(mask);
	spu_mfcstat(MFC_TAG_UPDATE_ALL);
}

#define TICKS() spu_read_decrementer()

/* ---- the error: the first one's code, format and arguments kept where it happens (no varargs: px_fail_n's frame is
   small, wherever it is called), its text (hevc_fail without the C library's printf: %d %u %x %s with 0 / width)
   made at the job's end (err_text) -------------------------------------------------------------------------------- */
static hevc_err err;
static int timeout;                          /* a progress wait gave up */
static struct {
	const char *fmt, *s;                     /* the format, the argument of its %s */
	int a[6];                                /* the arguments of its %d %u %x, in order */
} errf;

static __attribute__((noinline, cold)) int px_fail_n(int code, const char *fmt, const char *str, int a0, int a1, int a2,
                                                     int a3, int a4, int a5)
{
	if (err.code == 0) {
		err.code = code;
		errf.fmt = fmt;
		errf.s = str;
		errf.a[0] = a0;
		errf.a[1] = a1;
		errf.a[2] = a2;
		errf.a[3] = a3;
		errf.a[4] = a4;
		errf.a[5] = a5;
	}
	return code;
}

/* (the integer arguments after the format, up to 6, the rest 0) */
#define PXF_(c, f, a, b, d, e, g, h, ...) px_fail_n(c, f, NULL, (int)(a), (int)(b), (int)(d), (int)(e), (int)(g), (int)(h))
#define px_fail(c, ...) PXF_(c, __VA_ARGS__, 0, 0, 0, 0, 0, 0, 0)

static void fmt_put(char **o, const char *end, char c)
{
	if (*o < end)
		*(*o)++ = c;
}

static void fmt_num(char **o, const char *end, unsigned long v, int neg, unsigned base, int width, int zero)
{
	char d[24];
	int n = 0;

	do {
		d[n++] = "0123456789abcdef"[v % base];
		v /= base;
	} while (v && n < (int)sizeof(d));
	if (neg)
		fmt_put(o, end, '-');
	for (int i = n + neg; i < width; i++)
		fmt_put(o, end, zero ? '0' : ' ');
	while (n > 0)
		fmt_put(o, end, d[--n]);
}

/* the first error's text into err.msg */
static __attribute__((noinline, cold)) void err_text(void)
{
	char *o = err.msg;
	const char *end = err.msg + sizeof(res.msg) - 1;
	int k = 0;

	for (const char *f = errf.fmt; f && *f; f++) {
		int zero = 0, width = 0;

		if (*f != '%') {
			fmt_put(&o, end, *f);
			continue;
		}
		f++;
		if (*f == '0') {
			zero = 1;
			f++;
		}
		while (*f >= '0' && *f <= '9')
			width = width * 10 + *f++ - '0';
		if (*f == 'd') {
			const int v = k < 6 ? errf.a[k++] : 0;

			fmt_num(&o, end, v < 0 ? 0ul - (unsigned long)v : (unsigned long)v, v < 0, 10, width, zero);
		} else if (*f == 'u' || *f == 'x') {
			fmt_num(&o, end, (unsigned)(k < 6 ? errf.a[k++] : 0), 0, *f == 'x' ? 16 : 10, width, zero);
		} else if (*f == 's') {
			for (const char *t = errf.s ? errf.s : ""; *t; t++)
				fmt_put(&o, end, *t);
		} else {
			break;
		}
	}
	*o = 0;
}

#define RFAIL(...) px_fail(HEVC_E_STATE, __VA_ARGS__)

/* ---- the picture's geometry (the job) -------------------------------------------------------------------------- */
static int S, LS2, N4;                       /* CtbSizeY, its log2, 4x4 blocks per CTB side */
static int W, H, WCH, HCH, WCTB, HCTB;       /* luma size, chroma size, CTBs */
static int cx, cy, x0, y0, xc0, yc0, ctb_addr, last_col, last_row;
static int any_inter;                        /* the picture has P or B slices (the planner runs) */
static int ref_prog;                         /* a reference picture has a progress line (stage 3) */

/* ---- the records: a DMA ring, read forward ------------------------------------------------------------------- */
#define RCH   2048
#define RNS   4
#define RMASK (RCH * RNS - 1)
static uint8_t rring[RCH * RNS] __attribute__((aligned(128)));
static uint64_t r_ea;
static uint32_t r_size, r_dma;
static uint32_t r_next;                      /* chunks < r_next are asked for */
static uint32_t r_done;                      /* chunks < r_done have arrived */
static uint32_t r_keep;                      /* the first chunk still needed (the reconstruction's position) */
static uint32_t r_lo, r_hi;                  /* [r_lo, r_hi): the bytes at hand (r_keep * RCH, min(r_done * RCH, r_size)) */

static inline void rec_bounds(void)
{
	r_lo = r_keep * RCH;
	r_hi = r_done * RCH < r_size ? r_done * RCH : r_size;
}

static void rec_start(void)
{
	r_ea = job.rec_ea + job.rec_off;
	r_size = job.rec_size;
	r_dma = job.rec_dma;
	r_next = r_done = r_keep = 0;
	rec_bounds();
}

static void rec_issue(void)
{
	while (r_next < r_keep + RNS && r_next * RCH < r_dma) {
		const uint32_t off = r_next * RCH, n = r_dma - off < RCH ? r_dma - off : RCH;

		mfc_get(rring + (r_next % RNS) * RCH, r_ea + off, n, TAG_REC + r_next % RNS, 0, 0);
		res.dma_gets++;
		res.get_bytes += n;
		r_next++;
	}
}

/* [pos, pos + n) of the records in the ring: 0; -1 beyond the records; -2 beyond the ring's reach (only the planner,
   ahead of the reconstruction, gets it); -3 before the chunks kept (their slots may be refilled already) */
static __attribute__((noinline, cold)) int rec_need_slow(uint32_t pos, uint32_t n)
{
	uint32_t last;

	if (n == 0)
		return 0;
	if (pos + n > r_size || pos + n < pos)
		return -1;
	if (pos < r_keep * RCH)
		return -3;
	last = (pos + n - 1) / RCH;
	if (last >= r_keep + RNS)
		return -2;
	if (last >= r_done) {
		const uint32_t t0 = TICKS();
		uint32_t mask = 0;

		rec_issue();
		for (uint32_t c = r_done; c <= last; c++)
			mask |= 1u << (TAG_REC + c % RNS);
		wait_tags(mask);
		r_done = last + 1;
		rec_bounds();
		res.ticks_wait_rec += t0 - TICKS();
	}
	return 0;
}

static inline int rec_need(uint32_t pos, uint32_t n)
{
	/* the usual case: the bytes have arrived */
	if (__builtin_expect((pos >= r_lo) & (pos + n <= r_hi) & (pos + n >= pos), 1))   /* (bitwise: one branch) */
		return 0;
	return rec_need_slow(pos, n);
}

/* the reconstruction is at pos: older chunks may go */
static __attribute__((noinline, cold)) void rec_keep_slow(uint32_t pos)
{
	r_keep = pos / RCH;
	rec_bounds();
	rec_issue();
}

static inline void rec_keep(uint32_t pos)
{
	if (__builtin_expect(pos / RCH > r_keep, 0))
		rec_keep_slow(pos);
}

static inline uint32_t rb(uint32_t pos)
{
	return rring[pos & RMASK];
}

static inline uint32_t ru16(uint32_t pos)
{
	return rb(pos) << 8 | rb(pos + 1);
}

static inline int rs16(uint32_t pos)
{
	return (int16_t)ru16(pos);
}

/* the record bytes [pos, pos + 16) as a quadword, of which [pos, pos + n) are needed (1 <= n <= 16): the quadwords of
   the ring that hold those (the ring wraps), rotated */
static inline qb rq16(uint32_t pos, uint32_t n)
{
	const qb *r = (const qb *)rring;
	const qb a = r[(pos >> 4) & (RMASK >> 4)], b = r[((pos + n - 1) >> 4) & (RMASK >> 4)];

	return spu_shuffle(a, b, (qb)spu_add((qhu)px_iota, spu_splats((unsigned short)((pos & 15) * 0x0101u))));
}

/* ---- the slice table ---------------------------------------------------------------------------------------------- */
static hevc_pslice slc[HEVC_MAX_SLICES] __attribute__((aligned(16)));
static hevc_pinter pint[2] __attribute__((aligned(16)));   /* [0] the reconstruction's slice, [1] the planner's */
static int pint_of[2];

static __attribute__((noinline, cold)) const hevc_pinter *inter_load(int which, int slice)
{
	{
		if (pint_of[which ^ 1] == slice) {
			pint[which] = pint[which ^ 1];
		} else {
			const uint32_t t0 = TICKS();

			mfc_get(&pint[which], job.inter_ea + (uint32_t)slice * (uint32_t)sizeof(hevc_pinter), sizeof(hevc_pinter), TAG_SLICE,
			        0, 0);
			res.dma_gets++;
			res.get_bytes += sizeof(hevc_pinter);
			wait_tags(1u << TAG_SLICE);
			res.ticks_wait_ref += t0 - TICKS();
		}
		pint_of[which] = slice;
	}
	return &pint[which];
}

static inline const hevc_pinter *inter_of(int which, int slice)
{
	if (__builtin_expect(pint_of[which] == slice, 1))
		return &pint[which];
	return inter_load(which, slice);
}

/* ---- the scaling factors (scaling_list_enabled_flag) -------------------------------------------------------------- */
/* compact (made from hevc_scaling at the job's start, scal_make): its f4 and f8 whole, of f16 and of f32 (matrices 0
   and 3 only: intra / inter luma - 4:2:0 has no 32x32 chroma blocks, hevc.h) the 8x8 lists they are upsampled from
   (7.4.5: a factor for every 2 x 2 / 4 x 4 square, the DC one apart) and their DC factors - 1 KB of the local store */
#define SC_F4  0                             /* 6 x 16 */
#define SC_F8  96                            /* 6 x 64 */
#define SC_F16 480                           /* 6 x 64: m[2 i + .][2 j + .] = [8 i + j] */
#define SC_F32 864                           /* 2 x 64: m[4 i + .][4 j + .] = [8 i + j] */
#define SC_DC  992                           /* the DC factors of f16 (6), then of f32 (2) */
static uint8_t scal[1008] __attribute__((aligned(16)));

/* 8.6.3 (hevc_tr_factors): the factors of a transform block (in scal: SC_F4 / SC_F8 its m, SC_F16 / SC_F32 its 8x8
   list), NULL for 16 (and for bypass: unused); *dc its m[0][0] */
static inline const uint8_t *factors(int log2n, int cidx, int intra, int ts, int bypass, int *dc)
{
	const int id = (intra ? 0 : 3) + cidx;

	if (__builtin_expect(!job.scaling | (bypass != 0) | (ts & (log2n > 2)), 1))
		return NULL;
	{
		const int k = log2n == 5 ? (intra ? 0 : 1) : id;
		const uint8_t *m = log2n == 2 ? scal + SC_F4 + 16 * id : log2n == 3 ? scal + SC_F8 + 64 * id :
		                   log2n == 4 ? scal + SC_F16 + 64 * id : scal + SC_F32 + 64 * k;

		*dc = log2n <= 3 ? m[0] : scal[SC_DC + (log2n == 5 ? 6 + k : id)];
		return m;
	}
}

/* the factors of the 4x4 coefficient sub-block (xs, ys) of an n x n block (factors' m and dc) times ls as halfwords:
   rows 0 - 1 into *fa, rows 2 - 3 into *fb. m is 16-aligned (scal); the sub-block's entries picked by a shuffle a half -
   4x4: m itself; 8x8: rows 4 ys .. 4 ys + 3 of m, columns 4 xs ..; 16x16: the 8x8 list's entry for every 2 x 2
   square (rows 2 ys, 2 ys + 1 of the list); 32x32: the one entry 8 ys + xs - and the DC factor in lane 0 of a 16x16 /
   32x32 block's first sub-block (every product below 2^15: 255 x 72) */
static __attribute__((noinline, cold)) void scal_fill(qh *fa, qh *fb, const uint8_t *m, int dc, int log2n, int xs, int ys,
                                                     int ls)
{
	static const qb p8 = { 0x80, 0, 0x80, 1, 0x80, 2, 0x80, 3, 0x80, 8, 0x80, 9, 0x80, 10, 0x80, 11 };     /* (rows of 8) */
	static const qb p16 = { 0x80, 0, 0x80, 0, 0x80, 1, 0x80, 1, 0x80, 0, 0x80, 0, 0x80, 1, 0x80, 1 };    /* (a list row twice) */
	static const qb l0 = { 0xFF, 0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
	const qh l = spu_splats((short)ls);
	qb q0, q1, pa, pb;
	qh a, b;

	if (log2n == 2) {
		q0 = q1 = *(const qb *)m;
		pa = px_lo8;
		pb = px_hi8;
	} else if (log2n == 3) {
		q0 = *(const qb *)(m + 32 * ys);
		q1 = *(const qb *)(m + 32 * ys + 16);
		pa = pb = DBK_ADDB(p8, 4 * xs);        /* (0x80 + k: still a zero byte) */
	} else if (log2n == 4) {
		q0 = q1 = *(const qb *)(m + 16 * ys);
		pa = DBK_ADDB(p16, 2 * xs);
		pb = DBK_ADDB(p16, 8 + 2 * xs);
	} else {
		const int k = 8 * ys + xs;

		q0 = q1 = *(const qb *)(m + (k & ~15));
		pa = pb = (qb)spu_add(spu_splats((unsigned short)0x8000), spu_splats((unsigned short)(k & 15)));
	}
	a = (qh)spu_shuffle(q0, q0, pa);
	b = (qh)spu_shuffle(q1, q1, pb);
	if (log2n > 3 && (xs | ys) == 0)
		a = spu_sel(a, spu_splats((short)dc), (qhu)l0);
	*fa = tr_pk(spu_mule(a, l), spu_mulo(a, l));
	*fb = tr_pk(spu_mule(b, l), spu_mulo(b, l));
}

/* scal from hevc_scaling at job.scaling_ea, read into t (4 KB, 16-aligned, free) */
static __attribute__((noinline, cold)) void scal_make(uint8_t *t)
{
	const uint32_t o32 = offsetof(hevc_scaling, f32);

	mfc_get(t, job.scaling_ea, o32 + 1024, TAG_JOB, 0, 0);                         /* f4, f8, f16, f32[0] */
	mfc_get(t + o32 + 1024, job.scaling_ea + o32 + 3 * 1024, 1024, TAG_JOB, 0, 0);  /* f32[3] */
	res.dma_gets += 2;
	wait_tags(1u << TAG_JOB);
	memcpy(scal + SC_F4, t + offsetof(hevc_scaling, f4), 6 * 16 + 6 * 64);          /* (f8 follows f4) */
	for (int id = 0; id < 6; id++) {
		const uint8_t *f16 = t + offsetof(hevc_scaling, f16) + 256 * id;

		for (int i = 0; i < 8; i++)
			for (int j = 0; j < 8; j++)
				scal[SC_F16 + 64 * id + 8 * i + j] = f16[32 * i + 2 * j + (i == 0 && j == 0)];
		scal[SC_DC + id] = f16[0];
	}
	for (int k = 0; k < 2; k++) {
		const uint8_t *f32 = t + o32 + 1024 * k;

		for (int i = 0; i < 8; i++)
			for (int j = 0; j < 8; j++)
				scal[SC_F32 + 64 * k + 8 * i + j] = f32[128 * i + 4 * j + (i == 0 && j == 0)];
		scal[SC_DC + 6 + k] = f32[0];
	}
}

/* ---- the windows: the CTB with 32 columns to its left and 6 rows above it (chroma 32 / 4), unfiltered where the
   reconstruction and the deblocking of the CTB need it, deblocked where SAO reads it ----------------------------------- */
#define WYS   128                            /* luma row stride: columns x0 - 32 .. x0 + S + 32 (row -1 only) */
#define WYR   (64 + 6)                       /* (+ 1 row below: the vector SAO's reads of the last row's neighbours) */
#define WCS   80                             /* chroma: columns xc0 - 32 .. xc0 + S / 2 + 16 (row -1 only) */
#define WCR   (32 + 4)
#define WX    32                             /* the window column of x0 / xc0 */
#define WYY   6                              /* the window row of y0 */
#define WCY   4                              /* the window row of yc0 */
static uint8_t win_y[(WYR + 1) * WYS] __attribute__((aligned(128)));
static uint8_t win_c[2][(WCR + 1) * WCS] __attribute__((aligned(128)));
#define WY(xr, yr)    (win_y + ((yr) + WYY) * WYS + (xr) + WX)
#define WC(c, xr, yr) (win_c[c] + ((yr) + WCY) * WCS + (xr) + WX)

/* the 4x4 maps around the CTB: columns -16 .. 31 (16 of the CTBs to the left, the CTB, up to 8 of the CTB above
   right in the rows above), rows -2 .. 15 (the CTB row above's bottom two) */
#define FMS   48
#define FMX   16
#define FMR   18
#define FMY   2
static uint8_t fm_qp[FMR * FMS] __attribute__((aligned(16)));
static uint8_t fm_fl[FMR * FMS] __attribute__((aligned(16)));   /* HEVC_PFL_* */
static uint8_t fm_bv[FMR * FMS] __attribute__((aligned(16)));   /* BS of the vertical edge on the block's left */
static uint8_t fm_bh[FMR * FMS] __attribute__((aligned(16)));   /* BS of the horizontal edge on the block's top */
#define FMI(c4, r4) (((r4) + FMY) * FMS + (c4) + FMX)

/* SAO parameters and slice of the CTBs (cx - 4 .. cx) x (cy - 1 .. cy) */
typedef struct {
	uint8_t sao[18];                         /* 3 x { type, param, offset[4] } */
	uint8_t slice;
	uint8_t nofilt;                          /* the CTB has samples deblocking and SAO leave as they are */
	uint8_t pad[12];                         /* (32 bytes, aligned: quadword copies and loads) */
} __attribute__((aligned(16))) cinfo;
static cinfo hist[2][5];
#define HC(dr, dc) (&hist[(dr) + 1][(dc) + 4])

/* ---- the carry (hevc_pjob.h): in, two buffers (one CTB ahead) -------------------------------------------------- */
typedef struct {
	uint8_t y[6][96];                        /* the Y lines, columns [x0, x0 + S + 32) packed (S + 32 bytes a row) */
	uint8_t c[2][4][64];                     /* the C lines, columns [cl0, cl1) packed */
	uint8_t blk[2][HEVC_PCARRY_BLK];         /* blocks cx, cx + 1 */
	mfc_list_element_t list[16];
	int cl0, cl1, ctb;                       /* (the chroma span, the CTB it is for) */
} cin_buf;
static cin_buf cin[2] __attribute__((aligned(128)));
static int cin_cur;

/* out, two buffers */
typedef struct {
	uint8_t data[4 * 64 + 2 * 80 + 2 * 2 * 48 + 2 * 2 * 80 + HEVC_PCARRY_BLK];
	mfc_list_element_t list[24];
} cout_buf;
static cout_buf cout[2] __attribute__((aligned(128)));
static int cout_cur;

/* the SAO'd region going out (rows packed at the region's width) */
static uint8_t out_y[70 * 96] __attribute__((aligned(128)));
static uint8_t out_c[2][36 * 80] __attribute__((aligned(128)));
static mfc_list_element_t out_list[70 + 2 * 36 + 2] __attribute__((aligned(16)));   /* (+ le_rows' extra one) */
static int out_busy;

/* SAO's and the carry's 16-aligned chroma columns: [cb(c), cb(c + 1)) for CTB column c (deblocked), [cr(c), cr(c + 1))
   (unfiltered); the last CTB column's end is the plane's width rounded up */
static inline int cb_col(int c)
{
	const int v = ((c * S / 2 - 16) & ~15);

	return c <= 0 ? 0 : c >= WCTB ? ((WCH + 15) & ~15) : v < 0 ? 0 : v;
}

static inline int cr_col(int c)
{
	return c <= 0 ? 0 : c >= WCTB ? ((WCH + 15) & ~15) : ((c * S / 2) & ~15);
}

static uint64_t carry_y(int row, int x)
{
	return job.carry_ea + (HEVC_PCARRY_YOFF + (uint32_t)row * HEVC_PCARRY_YW(W) + (uint32_t)x);
}

static uint64_t carry_c(int c, int row, int x)
{
	return job.carry_ea + (HEVC_PCARRY_COFF(W) + (uint32_t)(c * 4 + row) * HEVC_PCARRY_CW(W) + (uint32_t)x);
}

static uint64_t carry_blk(int c)
{
	return job.carry_ea + (HEVC_PCARRY_BOFF(W) + (uint32_t)c * HEVC_PCARRY_BLK);
}

static inline void le_set(mfc_list_element_t *l, uint32_t size, uint64_t ea)
{
#ifdef __SPU__
	/* (big-endian: the first word holds notify, reserved and the size; the second the address's low word - one
	   doubleword store) */
	*(uint64_t *)l = (uint64_t)size << 32 | (uint32_t)ea;
#else
	l->notify = 0;
	l->reserved = 0;
	l->size = size;
	l->eal = (uint32_t)ea;
#endif
}

/* n list elements { size, ea + i st } at l (8-aligned): on the SPU two a quadword store from l's first 16-aligned element
   on (an odd count writes one element more, which the caller overwrites or leaves unused - within the 16-aligned
   area of the list); on the Mac (the stand-in's element layout) le_set */
static inline void le_rows(mfc_list_element_t *l, int n, uint32_t size, uint64_t ea, uint32_t st)
{
#ifdef __SPU__
	if (n > 0 && ((uintptr_t)l & 8)) {
		le_set(l, size, ea);
		l++;
		ea += st;
		n--;
	}
	{
		qwu v = spu_insert((uint32_t)ea + st, spu_insert((uint32_t)ea, spu_splats(size), 1), 3);
		const qwu step = spu_insert(2 * st, spu_insert(2 * st, spu_splats(0u), 1), 3);

		for (int i = 0; i < n; i += 2) {
			*(qwu *)&l[i] = v;
			v = spu_add(v, step);
		}
	}
#else
	for (int i = 0; i < n; i++, ea += st)
		le_set(&l[i], size, ea);
#endif
}

/* n bytes (a multiple of 16) from s to d, both 16-aligned, not overlapping: quadword copies. Up to K quadwords (the
   carry's rows; K a constant of the call site, at most 6) at once, no branch: every load before the stores (a store
   of bytes may change anything for the compiler: it would keep each load after the store before), the quadwords from
   n on loaded (any local store address reads) and stored to a scratch quadword; longer rows two quadwords a turn */
static qb qcpy_scratch;

static inline __attribute__((always_inline)) void qcpy(uint8_t *d, const uint8_t *s, int n, const int K)
{
	if (__builtin_expect(n <= 16 * K, 1)) {
		const uintptr_t sc = (uintptr_t)&qcpy_scratch, dd = (uintptr_t)d;
		qb v[6], *q[6];

		_Pragma("GCC unroll 6")
		for (int i = 0; i < K; i++)
			v[i] = ((const qb *)s)[i];
		_Pragma("GCC unroll 6")
		for (int i = 0; i < K; i++) {
			const uintptr_t m = (uintptr_t)-(intptr_t)(16 * i < n);   /* (quadword i to d + 16 i, else the scratch) */

			q[i] = (qb *)(((dd + 16 * (unsigned)i) & m) | (sc & ~m));
		}
		_Pragma("GCC unroll 6")
		for (int i = 0; i < K; i++)
			*q[i] = v[i];
		return;
	}
	{
		int i = 0;

		for (; i + 32 <= n; i += 32) {
			const qb a = *(const qb *)(s + i), b = *(const qb *)(s + i + 16);

			*(qb *)(d + i) = a;
			*(qb *)(d + i + 16) = b;
		}
		if (i < n)
			*(qb *)(d + i) = *(const qb *)(s + i);
	}
}

/* ask for the carry of CTB (c, r) (r > 0) into cin[b] */
static void cin_ask(int b, int c, int r)
{
	cin_buf *q = &cin[b];
	const int xa = c * S, xca = c * S / 2;
	int n = 0;

	(void)r;
	q->cl0 = xca & ~15;
	q->cl1 = (xca + S / 2 + 16 + 15) & ~15;
	q->ctb = c;
	for (int i = 0; i < 6; i++)
		le_set(&q->list[n++], (uint32_t)(S + 32), carry_y(i, xa));
	for (int p = 0; p < 2; p++)
		for (int i = 0; i < 4; i++)
			le_set(&q->list[n++], (uint32_t)(q->cl1 - q->cl0), carry_c(p, i, q->cl0));
	le_set(&q->list[n++], 2 * HEVC_PCARRY_BLK, carry_blk(c));
	/* the elements land one after the other: the packed rows of y, then of c, then the blocks */
	{
		uint8_t *ls = q->y[0];
		uint8_t *p = ls;

		/* (y rows are S + 32 bytes, c rows cl1 - cl0: pack them so; the copy-in reads them packed) */
		(void)p;
		mfc_getl(ls, job.carry_ea, q->list, (uint32_t)n * sizeof(mfc_list_element_t), TAG_CIN + b, 0, 0);
	}
	res.dma_gets++;
	res.get_bytes += 6u * (uint32_t)(S + 32) + 8u * (uint32_t)(q->cl1 - q->cl0) + 2 * HEVC_PCARRY_BLK;
	res.list_elems += (uint32_t)n;
}

/* the packed carry of CTB (cx, cy) into the window, the maps and the history */
static __attribute__((noinline)) void cin_take(int b)
{
	cin_buf *q = &cin[b];
	const uint8_t *p = q->y[0];
	const int yw = S + 32, cw = q->cl1 - q->cl0;
	const uint8_t *blk0, *blk1;

	{
		const uint32_t t0 = TICKS();

		wait_tags(1u << (TAG_CIN + b));
		res.ticks_wait_carry += t0 - TICKS();
	}
	/* (the packed rows and the window's rows are 16-aligned, their lengths multiples of 16: quadword copies) */
	for (int i = 0; i < 6; i++, p += yw)
		qcpy(WY(0, i - 6), p, yw, 6);               /* (S + 32) */
	/* chroma from xc0 on: the columns of the 16-aligned read left of it (CTB 16) are the window's already, deblocked */
	for (int c = 0; c < 2; c++)
		for (int i = 0; i < 4; i++, p += cw)
			if (__builtin_expect(xc0 == q->cl0, 1))
				qcpy(WC(c, 0, i - 4), p, cw, 3);    /* (S / 2 + 16 at most) */
			else
				memcpy(WC(c, 0, i - 4), p + (xc0 - q->cl0), (size_t)(q->cl1 - xc0));
	blk0 = p;
	blk1 = p + HEVC_PCARRY_BLK;
	/* the maps' rows -2, -1: columns 0 .. 15 from the block (beyond N4: not read), then the CTB above right's first
	   columns */
	for (int r = 0; r < 2; r++) {
		*(qb *)&fm_qp[FMI(0, r - 2)] = *(const qb *)(blk0 + HEVC_PCARRY_QP + 16 * r);
		*(qb *)&fm_fl[FMI(0, r - 2)] = *(const qb *)(blk0 + HEVC_PCARRY_FL + 16 * r);
		*(qb *)&fm_bv[FMI(0, r - 2)] = *(const qb *)(blk0 + HEVC_PCARRY_BSV + 16 * r);
		if (!last_col) {
			const int n = N4 < 8 ? N4 : 8;

			if (N4 == 16) {
				*(qb *)&fm_qp[FMI(16, r - 2)] = *(const qb *)(blk1 + HEVC_PCARRY_QP + 16 * r);
				*(qb *)&fm_fl[FMI(16, r - 2)] = *(const qb *)(blk1 + HEVC_PCARRY_FL + 16 * r);
				*(qb *)&fm_bv[FMI(16, r - 2)] = *(const qb *)(blk1 + HEVC_PCARRY_BSV + 16 * r);
			} else {
				memcpy(&fm_qp[FMI(N4, r - 2)], blk1 + HEVC_PCARRY_QP + 16 * r, (size_t)n);
				memcpy(&fm_fl[FMI(N4, r - 2)], blk1 + HEVC_PCARRY_FL + 16 * r, (size_t)n);
				memcpy(&fm_bv[FMI(N4, r - 2)], blk1 + HEVC_PCARRY_BSV + 16 * r, (size_t)n);
			}
		}
	}
	/* (the block's SAO, slice and flag bytes are cinfo's first 20) */
	((qb *)HC(-1, 0))[0] = *(const qb *)(blk0 + HEVC_PCARRY_SAO);
	((qb *)HC(-1, 0))[1] = *(const qb *)(blk0 + HEVC_PCARRY_SAO + 16);
}

/* the carry of CTB (cx, cy) for the row below: the window's bottom rows, the maps' bottom two rows, the history */
static void cout_put(void)
{
	cout_buf *q = &cout[cout_cur];
	uint8_t *p = q->data;
	mfc_list_element_t *l = q->list;
	int n = 0;
	uint32_t bytes = 0;

	wait_tags(1u << (TAG_COUT + cout_cur));            /* (its DMA two CTBs ago) */
	/* Y unfiltered rows y0 + S - 4 .. - 1, columns [x0, x0 + S) */
	for (int i = 0; i < 4; i++) {
		qcpy(p, WY(0, S - 4 + i), S, 4);
		le_set(&l[n++], (uint32_t)S, carry_y(2 + i, x0));
		p += S;
	}
	/* Y deblocked rows y0 + S - 6, - 5, columns [x0 - 16, x0 + S - 16) (the first CTB from 0, the last to its end) */
	{
		const int a = cx ? x0 - 16 : 0, e = last_col ? x0 + S : x0 + S - 16, w = e - a;

		if (w > 0)
			for (int i = 0; i < 2; i++) {
				qcpy(p, WY(a - x0, S - 6 + i), w, 5);       /* (S + 16 at most) */
				le_set(&l[n++], (uint32_t)w, carry_y(i, a));
				p += w;
			}
	}
	/* C unfiltered rows yc0 + S / 2 - 2, - 1 in [cr(cx), cr(cx + 1)); deblocked rows - 4, - 3 in [cb(cx), cb(cx + 1)) */
	for (int c = 0; c < 2; c++) {
		const int a = cr_col(cx), e = cr_col(cx + 1), w = e - a;

		if (w > 0)
			for (int i = 0; i < 2; i++) {
				if (S >= 32)
					qcpy(p, WC(c, a - xc0, S / 2 - 2 + i), w, 3);   /* (16-aligned for CTB 32 / 64; S / 2 + 16 at most) */
				else
					memcpy(p, WC(c, a - xc0, S / 2 - 2 + i), (size_t)w);
				le_set(&l[n++], (uint32_t)w, carry_c(c, 2 + i, a));
				p += w;
			}
	}
	for (int c = 0; c < 2; c++) {
		const int a = cb_col(cx), e = cb_col(cx + 1), w = e - a;

		if (w > 0)
			for (int i = 0; i < 2; i++) {
				if (S >= 32)
					qcpy(p, WC(c, a - xc0, S / 2 - 4 + i), w, 3);
				else
					memcpy(p, WC(c, a - xc0, S / 2 - 4 + i), (size_t)w);
				le_set(&l[n++], (uint32_t)w, carry_c(c, i, a));
				p += w;
			}
	}
	/* the block: SAO, slice, flag (cinfo's first 20 bytes, the rest 0), the maps' bottom rows (columns 0 .. 15: the
	   reader takes N4) */
	{
		static const qb k20 = { 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };

		((qb *)p)[0] = ((const qb *)HC(0, 0))[0];
		((qb *)p)[1] = spu_and(((const qb *)HC(0, 0))[1], k20);
		for (int r = 0; r < 2; r++) {
			*(qb *)(p + HEVC_PCARRY_QP + 16 * r) = *(const qb *)&fm_qp[FMI(0, N4 - 2 + r)];
			*(qb *)(p + HEVC_PCARRY_FL + 16 * r) = *(const qb *)&fm_fl[FMI(0, N4 - 2 + r)];
			*(qb *)(p + HEVC_PCARRY_BSV + 16 * r) = *(const qb *)&fm_bv[FMI(0, N4 - 2 + r)];
		}
	}
	le_set(&l[n++], HEVC_PCARRY_BLK, carry_blk(cx));
	p += HEVC_PCARRY_BLK;
	bytes = (uint32_t)(p - q->data);
	mfc_putl(q->data, job.carry_ea, l, (uint32_t)n * sizeof(mfc_list_element_t), TAG_COUT + cout_cur, 0, 0);
	res.dma_puts++;
	res.put_bytes += bytes;
	res.list_elems += (uint32_t)n;
	cout_cur ^= 1;
}

/* ---- the current slice ------------------------------------------------------------------------------------------- */
static int cur_slice;
static const hevc_pslice *csl;

/* ---- intra prediction: availability (6.4.1, constrained_intra_pred) and the neighbouring samples ----------------- */
static int log2_min_tb;
/* per CTB (read_ctu): the neighbouring CTBs available (picture, slice), the 4x4 rows / columns inside the picture */
static int ia_left, ia_up, ia_upleft, ia_upright, ia_rows, ia_cols;
static inline unsigned spread4(unsigned v)
{
	v &= 15;
	v = (v | v << 2) & 0x33;
	return (v | v << 1) & 0x55;
}

/* spread4 of 0 .. 15 and twice that (bytes): z-order of 4x4 blocks z4 = spread4(c4) | 2 spread4(r4) */
static const qb ia_sp = { 0, 1, 4, 5, 16, 17, 20, 21, 64, 65, 68, 69, 80, 81, 84, 85 };
static const qb ia_sp2 = { 0, 2, 8, 10, 32, 34, 40, 42, 128, 130, 136, 138, 160, 162, 168, 170 };
static const qb ia_rev = { 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 };

/* bit k: lane k of a byte mask */
static inline uint32_t ia_bits(qb m)
{
	return spu_extract(spu_gather(spu_shuffle(m, m, ia_rev)), 0);
}

/* 8.4.4.2.1 for one transform block of component cidx at (xr, yr) (CTB-relative, in that component's samples): the
   availability (6.4.1 with constrained_intra_pred) per 4x4 luma unit along the left column and the top row, in four
   segments - left of the block and above it: all or none (the neighbouring coding units come first in z-scan order);
   below left and above right: per unit, 16 units a vector (inside the CTB by the z-order of the minimum TBs - a unit
   comes first when its z-order of 4x4 blocks is below the one that ends the current block's minimum TB - outside it by
   CTB, slice and picture). *alp / *atp: bit k the left column's / top row's unit k; returns the corner's. */
static inline __attribute__((always_inline)) int ia_avail(int cidx, int xr, int yr, int log2n, uint32_t *alp, uint32_t *atp)
{
	const int sub = cidx ? 1 : 0, n = 1 << log2n, nu = n >> (2 - sub);   /* (n / unit: no divide) */
	const int xl = xr << sub, yl = yr << sub, c4 = xl >> 2, r4 = yl >> 2;            /* luma, 4x4 units */
	const int s2 = 2 * (log2_min_tb - 2);
	/* the last z4 of the current block's minimum TB */
	const unsigned zl = ((((spread4((unsigned)c4) | spread4((unsigned)r4) << 1) >> s2) + 1) << s2) - 1;
	const qb lanes = spu_cmpgt(spu_splats((unsigned char)nu), px_iota);
	const uint32_t full = (1u << nu) - 1;
	const int cip = job.constrained_intra_pred;
	uint32_t al, at;
	int a;

	/* (bitwise and by masks, no branch: ia_left .. ia_upright are 0 / 1; inside the CTB (c4 > 0 / r4 > 0) the z-order
	   decides, at its left / top edge the neighbouring CTB's flags) */
	const int pin = xl > 0, qin = yl > 0;

	/* the corner */
	a = (pin & qin) | (~pin & qin & ia_left) | (pin & ~qin & ia_up) | (~pin & ~qin & ia_upleft);
	if (__builtin_expect(a && cip, 0))
		a = (fm_fl[FMI((xl - 1) >> 2, (yl - 1) >> 2)] & HEVC_PFL_INTRA) != 0;
	/* the left column: units beside the block, then below left (4x4 rows r4 + nu + k of column c4 - 1) */
	{
		const qb rk = DBK_ADDB(px_iota, r4 + nu);
		const qb av = spu_and(lanes, spu_cmpgt(spu_splats((unsigned char)ia_rows), rk));
		const qb z = spu_or(spu_shuffle(ia_sp2, ia_sp2, rk), spu_splats((unsigned char)spread4((unsigned)c4 - 1)));
		const qb ain = spu_andc(av, spu_cmpgt(z, spu_splats((unsigned char)zl))), aout = spu_and(av, spu_splats((unsigned char)-ia_left));

		al = (full & (uint32_t)-((c4 > 0) | ia_left)) | ia_bits(spu_sel(aout, ain, spu_splats((unsigned char)-(c4 > 0)))) << nu;
	}
	/* the top row: units above the block, then above right (4x4 columns c4 + nu + k of row r4 - 1) */
	{
		const qb ck = DBK_ADDB(px_iota, c4 + nu);
		const qb inc = spu_cmpgt(spu_splats((unsigned char)N4), ck);
		const qb av = spu_and(lanes, spu_cmpgt(spu_splats((unsigned char)ia_cols), ck));
		const qb z = spu_or(spu_shuffle(ia_sp, ia_sp, ck), spu_splats((unsigned char)(spread4((unsigned)r4 - 1) << 1)));
		const qb ain = spu_and(av, spu_andc(inc, spu_cmpgt(z, spu_splats((unsigned char)zl))));
		const qb aout = spu_and(av, spu_or(spu_and(inc, spu_splats((unsigned char)-ia_up)),
		                                   spu_andc(spu_splats((unsigned char)-ia_upright), inc)));

		at = (full & (uint32_t)-((r4 > 0) | ia_up)) | ia_bits(spu_sel(aout, ain, spu_splats((unsigned char)-(r4 > 0)))) << nu;
	}
	if (__builtin_expect(cip, 0))
		for (int k = 0; k < 2 * nu; k++) {
			if ((al >> k) & 1 && !(fm_fl[FMI((xl - 1) >> 2, (yl + 4 * k) >> 2)] & HEVC_PFL_INTRA))
				al &= ~(1u << k);
			if ((at >> k) & 1 && !(fm_fl[FMI((xl + 4 * k) >> 2, (yl - 1) >> 2)] & HEVC_PFL_INTRA))
				at &= ~(1u << k);
		}
	*alp = al;
	*atp = at;
	return a;
}

/* the samples (the window, unfiltered): the top row whole (the window holds 32 columns beyond the CTB in its row above),
   the left column as far as the window's rows go (the units below the CTB are never available), the corner; then the
   substitution of the units not available, the filter, 8.4.4.2.4 - 8.4.4.2.6 */
static __attribute__((noinline)) void intra_gen(int cidx, int xr, int yr, int log2n, int mode, int a, uint32_t al, uint32_t at)
{
	px_iref p;
	const int sub = cidx ? 1 : 0, unit = 4 >> sub, n = 1 << log2n, nu = n >> (2 - sub);
	uint8_t *dst = cidx ? WC(cidx - 1, xr, yr) : WY(xr, yr);
	const int ds = cidx ? WCS : WYS, sc = S >> sub;

	ip_copya(p.top + 1, dst - ds, 2 * n);
	ip_column(p.left + 1, dst - 1, ds, sc - yr < 2 * n ? sc - yr : 2 * n);
	p.left[0] = p.top[0] = dst[-ds - 1];      /* (not available: substituted) */
	ip_subst(&p, al, at, a, unit, 2 * nu, log2n);
	if (cidx == 0)
		px_ip_filter_v(&p, log2n, mode, job.strong_intra_smoothing);
	px_ip_pred(dst, ds, &p, log2n, mode, cidx);
}

/* 8.4.4.2.1 - 8.4.4.2.6 for one transform block of component cidx at (xr, yr) (CTB-relative). 4x4 and 8x8 blocks with
   the usual availability (the corner, the left column's units a run from its top, the top row's a run from its left)
   in registers: T = top[0 .. 15], L = left[0 .. 15] (only the run's rows read) and the corner, the units beyond the
   runs substituted by the runs' last samples (8.4.4.2.2: the left column's from below take its first available sample
   in the process's order, the top row's its last), the [1 2 1] filter of luma 8x8 (8.4.4.2.3: not DC, the mode's
   distance from 10 and 26 above 7), ip_small_r; else intra_gen */
/* (*tk, *nt: the CU's ticks and blocks, added to res once a CU) */
/* (keep: a 4x4 block's prediction may stay in *pv for the residual's sum - 1 returned - instead of going to the window) */
static inline __attribute__((always_inline)) int intra_tb(int cidx, int xr, int yr, int log2n, int mode, uint32_t *tk,
                                                        uint32_t *nt, qb *pv, int keep)
{
	const int sub = cidx ? 1 : 0, n = 1 << log2n, nu = n >> (2 - sub);
	const uint32_t t0 = TICKS();
	uint32_t al, at;
	const int a = ia_avail(cidx, xr, yr, log2n, &al, &at);
	const int kl = __builtin_ctz(~al), kt = __builtin_ctz(~at);   /* (the runs from unit 0) */
	/* (bitwise: spu-gcc makes branches of the logical forms) */
	const int fast = (log2n <= 3) & (a != 0) & (kl != 0) & (kt != 0) & ((al >> kl) == 0) & ((at >> kt) == 0) &
	                 !job.constrained_intra_pred;

	if (__builtin_expect(fast, 1)) {
		/* (luma or chroma by masks: no branch) */
		const intptr_t mc = -(intptr_t)(cidx != 0);
		const int ds = (WCS & (int)mc) | (WYS & ~(int)mc);
		uint8_t *dst = (uint8_t *)(((uintptr_t)WC((cidx - 1) & 1, xr, yr) & (uintptr_t)mc) | ((uintptr_t)WY(xr, yr) & ~(uintptr_t)mc));
		/* (the samples of the runs: 1 .. 2n) */
		const int rl = (kl < 2 * nu ? kl : 2 * nu) << (2 - sub), rt = (kt < 2 * nu ? kt : 2 * nu) << (2 - sub);   /* (* u) */
		/* (the left column's rows to the window's last - those beyond the run are substituted) */
		qb T = px_ldu(dst - ds), L = ip_lcol(dst - 1, ds, (S >> sub) - yr < 2 * n ? (S >> sub) - yr : 2 * n, 2 * n);
		int c = dst[-ds - 1];

		T = spu_sel(T, spu_shuffle(T, T, spu_splats((unsigned char)(rt - 1))),
		            spu_cmpgt(px_iota, spu_splats((unsigned char)(rt - 1))));
		L = spu_sel(L, spu_shuffle(L, L, spu_splats((unsigned char)(rl - 1))),
		            spu_cmpgt(px_iota, spu_splats((unsigned char)(rl - 1))));
		if (cidx == 0 && n == 8 && mode != 1 && px_abs(mode - 26) > 7 && px_abs(mode - 10) > 7) {
			/* lanes 0 .. 14: (prev + 2 x + next + 2) >> 2 along the order (prev of lane 0: the corner), lane 15 kept */
			static const qb inc = { 0, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30 };
			static const qb l15 = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF };
			const qb cq = spu_splats((unsigned char)c);
			const int cf = (spu_extract(L, 0) + 2 * c + spu_extract(T, 0) + 2) >> 2;

			T = spu_sel(ip_121r(spu_shuffle(cq, T, inc), T, spu_rlqwbyte(T, 1)), T, l15);
			L = spu_sel(ip_121r(spu_shuffle(cq, L, inc), L, spu_rlqwbyte(L, 1)), L, l15);
			c = cf;
		}
		ip_small_v(pv, T, L, c, log2n, mode, cidx);
		if (keep & (log2n == 2)) {
			++*nt;
			*tk += t0 - TICKS();
			return 1;
		}
		ip_small_put(dst, ds, log2n, pv);
	} else
		intra_gen(cidx, xr, yr, log2n, mode, a, al, at);
	++*nt;
	*tk += t0 - TICKS();
	return 0;
}

/* ---- inter prediction: the reference boxes ---------------------------------------------------------------------- */
#define ARENA   32768
#define BOXL    8192                         /* the most luma bytes of a box */
#define BOXC    6144                         /* the most chroma bytes of a box (both planes) */
#define BATCH_B 16384                        /* the most arena bytes of a batch (one prediction unit's always go: at
                                                most 2 x (6816 + 4480 + 3 x 141 x 8) = 29.4 KB for a 64x64 one) */
#define PQN     128                          /* prediction units planned and not reconstructed yet, at most */
#define BQN     64                           /* boxes */
#define GQN     16                           /* batches */
static uint8_t arena[ARENA + 64] __attribute__((aligned(128)));   /* (+ 64: the filters' reads beyond a row) */
static uint32_t ar_head, ar_tail;            /* bytes allocated / released so far */

typedef struct {
	uint32_t ly, lc;                         /* local store of its luma / Cb rows (Cr at lc + cpl) */
	uint32_t cpl;                            /* bytes of a chroma plane */
	uint16_t ys, cs;                         /* row strides */
	int16_t lx0, ly0, lcx0, lcy0;            /* the picture positions of row 0, column 0 */
	uint16_t rows, crows;
	uint8_t tag, ready, fix;                 /* fix: bit 0 luma, bit 1 chroma columns beyond the picture */
	uint8_t pad;
} box_t;
static box_t boxes[BQN];
static uint32_t bq_head, bq_tail;

/* (the planner writes quadwords 0 and 1 whole - pos and mv as vector lanes: read them with pu_pos / pu_mv, never as
   scalars, which the Mac stand-in's register image would turn around) */
typedef struct {
	uint8_t x, y, w, h;                      /* the prediction unit in its CTB (luma) */
	uint8_t dir, ri0, ri1, len;              /* len: the bytes of its record */
	uint32_t pos_;                           /* its record's position (the reconstruction's check: the same bytes) */
	uint8_t box[2];
	uint8_t pad[2];
	int16_t mv_[2][2];                       /* (quadword 1) */
	uint32_t pad1[2];
	uint32_t ly[2], lc[2];                   /* local store of the luma / Cb window's first sample the filters read */
} __attribute__((aligned(16))) pu_t;
static pu_t pq[PQN];

static inline uint32_t pu_pos(const pu_t *u)
{
	return spu_extract(*(const qwu *)u, 2);
}

static inline qh pu_mvq(const pu_t *u)
{
	return ((const qh *)u)[1];
}
static uint32_t pq_head, pq_tail;

typedef struct {
	uint32_t ar_end, bq_end;                 /* the arena and box ring heads after the batch */
	uint32_t pq_end;                         /* the prediction unit ring head after it */
} batch_t;
static batch_t bat[GQN];
static uint32_t gq_head, gq_tail;

static uint32_t rpos;                        /* the reconstruction's record position */

/* the planner's walk through the records: a state machine that resumes where it stopped (also inside the prediction
   units of a coding unit: a batch takes prediction units, so one always fits the empty arena) */
enum { PW_CTU, PW_CU, PW_PU, PW_TUS, PW_BS, PW_DONE };
typedef struct {
	uint32_t pos;                            /* the next byte to walk */
	int state;                               /* PW_*: what is at pos */
	int ctb, cx, cy;                         /* the CTU being walked, its column and row */
	int ncu;                                 /* its coding units not walked whole yet */
	int slice;
	int x0, y0;
	int cu_xr, cu_yr, cu_part, cu_sh, cu_tree, pu_i;   /* PW_PU: the coding unit (its size 4 << cu_sh), its next
	                                            prediction unit */
	int pu_n;                                /* its prediction units */
} walk_t;
static walk_t pw;
static int ctb_first, ctb_end;               /* the job's CTUs */

/* The windows and boxes being planned as halfword vectors of their rectangles, lanes ax0, ax1, ay0, ay1 (luma
   [ax0, ax1) x [ay0, ay1)), cx0, cx1, cy0, cy1 (chroma): a box's union with a window is a lane-wise min / max, its
   numbers (box_ev) lane-wise arithmetic. The per-job constants (pl_init) by lane: pl_n the planes' sizes (W, W, H, H,
   WCH, WCH, HCH, HCH), pl_c the column bounds of box_cols (W - 1, 1, ., ., WCH - 1, 1, ., .), pl_a the 16-aligned
   widths (., align16(W), ., ., ., align16(WCH), ., .). */
static const qb pl_modd = { 0, 0, 0xFF, 0xFF, 0, 0, 0xFF, 0xFF, 0, 0, 0xFF, 0xFF, 0, 0, 0xFF, 0xFF };   /* lanes 1 3 5 7 */
static const qb pl_my = { 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF };     /* lanes 2 3 6 7 */
static const qb pl_mc = { 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };     /* lanes 4 .. 7 */
static const qb pl_swap = { 2, 3, 0, 1, 6, 7, 4, 5, 10, 11, 8, 9, 14, 15, 12, 13 };      /* lane 2k <-> 2k + 1 */
static const qb pl_odd = { 2, 3, 2, 3, 6, 7, 6, 7, 10, 11, 10, 11, 14, 15, 14, 15 };     /* lanes 2k, 2k + 1 <- 2k + 1 */
static const qb pl_l2 = { 4, 5, 4, 5, 4, 5, 4, 5, 12, 13, 12, 13, 12, 13, 12, 13 };      /* lanes 0 .. 3 <- 2, 4 .. 7 <- 6 */
/* the filters' reach where a fraction is not 0 (8.5.3.3.3: luma 3 / 4 samples, chroma 1 / 2), the fractions' masks */
static const qb pl_reach = { PX_BE16(-3), PX_BE16(4), PX_BE16(-3), PX_BE16(4), PX_BE16(-1), PX_BE16(2), PX_BE16(-1),
                             PX_BE16(2) };
static const qb pl_frac = { PX_BE16(3), PX_BE16(3), PX_BE16(3), PX_BE16(3), PX_BE16(7), PX_BE16(7), PX_BE16(7),
                            PX_BE16(7) };
/* box_cols: lanes 0 / 4 & ~15, lanes 1 / 5 + 15 & ~15, the rows' lanes as they are */
static const qb pl_r15 = { 0, 0, PX_BE16(15), 0, 0, 0, 0, 0, 0, PX_BE16(15), 0, 0, 0, 0 };
static const qb pl_m15 = { 0xFF, 0xF0, 0xFF, 0xF0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xF0, 0xFF, 0xF0, 0xFF, 0xFF, 0xFF, 0xFF };
static qh pl_n, pl_n1, pl_c, pl_a;           /* (pl_n1: pl_n - 1) */

static void pl_init(void)
{
	const qhu my = (qhu)pl_my, mc = (qhu)pl_mc, mo = (qhu)pl_modd;
	const qh wh = spu_sel(spu_splats((short)W), spu_splats((short)H), my);
	const qh whc = spu_sel(spu_splats((short)WCH), spu_splats((short)HCH), my);
	const qh c = spu_sel(spu_splats((short)(W - 1)), spu_splats((short)(WCH - 1)), mc);
	const qh a = spu_sel(spu_splats((short)((W + 15) & ~15)), spu_splats((short)((WCH + 15) & ~15)), mc);

	pl_n = spu_sel(wh, whc, mc);
	pl_n1 = spu_sub(pl_n, spu_splats((short)1));
	pl_c = spu_sel(c, spu_splats((short)1), mo);
	pl_a = a;
}

/* the windows of a prediction unit's list: px, py its position in the picture, w, h its size, (mvx, mvy) its motion
   (quarter samples); luma [xInt - 3, xInt + w + 4) with a fraction, else [xInt, xInt + w), chroma [xc - 1, xc + w / 2 +
   2) / [xc, xc + w / 2) (xc = px / 2 + (mvx >> 3)), the same for the rows; each moved next to the picture when it lies
   wholly outside it (every column / row beyond an edge holds the edge sample: the same content) */
static inline qh pl_win(int px, int py, int w, int h, int mvx, int mvy)
{
	const qhu my = (qhu)pl_my, mc = (qhu)pl_mc, mo = (qhu)pl_modd;
	qh p = spu_sel(spu_splats((short)px), spu_splats((short)py), my);
	qh s = spu_sel(spu_splats((short)w), spu_splats((short)h), my);
	const qh m = spu_sel(spu_splats((short)mvx), spu_splats((short)mvy), my);
	const qh mi = spu_sel(spu_rlmaska(m, -2), spu_rlmaska(m, -3), mc);
	const qh rc = spu_andc((qh)pl_reach, (qh)spu_cmpeq(spu_and(m, (qh)pl_frac), spu_splats((short)0)));
	qh v, sw, a, b, len;
	qhu hi, lo;

	p = spu_sel(p, spu_rlmaska(p, -1), mc);
	s = spu_and(spu_sel(s, spu_rlmaska(s, -1), mc), (qh)mo);
	v = spu_add(spu_add(p, s), spu_add(mi, rc));
	/* win_norm by lane pairs: hi (a >= n): [n, n + len); lo (b <= 0): [-len, 0) */
	sw = (qh)spu_shuffle((qb)v, (qb)v, pl_swap);
	a = spu_sel(v, sw, mo);
	b = spu_sel(sw, v, mo);
	len = spu_sub(b, a);
	hi = spu_cmpgt(a, pl_n1);
	lo = spu_andc(spu_cmpgt(spu_splats((short)1), b), hi);
	return spu_sel(spu_sel(v, spu_andc(spu_sub(spu_splats((short)0), len), (qh)mo), lo),
	               spu_add(pl_n, spu_and(len, (qh)mo)), hi);
}

/* the union of a box and a window: lanes ax0 ay0 cx0 cy0 the least, the others the greatest (the mask: even lanes
   a > b, odd ones a <= b - b where it is set) */
static inline qh pl_union(qh a, qh b)
{
	return spu_sel(a, b, spu_xor(spu_cmpgt(a, b), (qhu)pl_modd));
}

/* a box's numbers (box_eval of leaf 1.4.3): words ly (luma bytes), lc (chroma bytes, both planes), cost (its arena
   bytes: the rows and the DMA lists), mfc (its bytes and 128 for each list element: a row's fixed cost). The local
   store row of a plane [l0, l1) (box_cols): l0 = min(a, n - 1) & ~15, l1 = (max(b, 1) + 15) & ~15; a row's list
   elements: 1 + (l0 < 0) + (l1 > align16(n)) */
static inline qw pl_ev(qh bx)
{
	static const qb wpk = { 0, 1, 2, 3, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 };
	const qhu mo = (qhu)pl_modd, m0145 = (qhu)spu_nor(pl_my, pl_my);
	const qhu gt = spu_cmpgt(bx, pl_c);
	const qh lim = spu_sel(spu_sel(bx, pl_c, gt), spu_sel(pl_c, bx, gt), mo);           /* (min, max) */
	const qh c = spu_and(spu_add(spu_sel(bx, lim, m0145), (qh)pl_r15), (qh)pl_m15);     /* l0 l1 ay0 ay1 c0 c1 cy0 cy1 */
	const qh d = spu_sub((qh)spu_shuffle((qb)c, (qb)c, pl_odd), c);                      /* lanes 0 2 4 6: the sizes */
	const qh d2 = (qh)spu_shuffle((qb)d, (qb)d, pl_l2);                                  /* lanes 0 / 4: the rows */
	/* -1 per column part beyond the picture: lane 0 / 4 l0 < 0, lane 1 / 5 l1 > align16(n) */
	const qh e = (qh)spu_sel(spu_cmpgt(spu_splats((short)0), c), spu_cmpgt(c, pl_a), mo);
	const qh re = spu_sub(spu_sub(spu_splats((short)1), e), (qh)spu_shuffle((qb)e, (qb)e, pl_odd));   /* lanes 0 / 4 */
	const qw ar = spu_mule(d, d2), el = spu_mule(re, d2);   /* words 0 / 2: ly, lc / 2; ey, ec / 2 */
	const qw ar2 = spu_add(ar, (qw)spu_rlqwbyte((qb)ar, 8)), el2 = spu_add(el, (qw)spu_rlqwbyte((qb)el, 8));
	/* word 0: ly + lc / 2 (ar2), ey + ec / 2 (el2): the bytes ly + lc, the elements ey + ec */
	const qw bytes = spu_add(ar2, (qw)spu_rlqwbyte((qb)ar, 8)), nel = spu_add(el2, (qw)spu_rlqwbyte((qb)el, 8));
	const qw cost = spu_add(bytes, spu_and(spu_add(spu_sl(nel, 3), spu_splats(15)), spu_splats(~15)));
	const qw mfc = spu_add(bytes, spu_sl(nel, 7));
	const qw lc = spu_sl((qw)spu_rlqwbyte((qb)ar, 8), 1);
	/* [ly, lc, cost, mfc] */
	return (qw)spu_or(spu_or(spu_shuffle((qb)ar, (qb)lc, wpk), spu_rlmaskqwbyte(spu_shuffle((qb)lc, (qb)lc, wpk), -4)),
	                  spu_or(spu_rlmaskqwbyte(spu_shuffle((qb)cost, (qb)cost, wpk), -8),
	                         spu_rlmaskqwbyte(spu_shuffle((qb)mfc, (qb)mfc, wpk), -12)));
}

/* a plane's rows [r0, r0 + rows) x local store columns [l0, l1) of a box (row stride l1 - l0): the elements of one DMA
   list, rows beyond the picture repeating its first / last row, columns beyond it filled later (box_fix: the list reads
   the plane's first bytes there, so that the rows land at the box's stride) */
static int box_list(mfc_list_element_t *l, const hevc_pplane *pl, int r0, int rows, int l0, int l1, int n_w, int n_h)
{
	const int wa = (n_w + 15) & ~15;
	const int f0 = l0 > 0 ? l0 : 0, f1 = l1 < wa ? l1 : wa;
	int n = 0;

	if (__builtin_expect((f0 == l0) & (f1 == l1) & (r0 >= 0) & (r0 + rows <= n_h), 1)) {
		/* (the usual box: inside the picture - one element a row, no clipping) */
		const uint32_t size = (uint32_t)(l1 - l0), st = pl->stride;

		le_rows(l, rows, size, pl->ea + ((uint32_t)r0 * st + (uint32_t)l0), st);
		return rows;
	}
	for (int i = 0; i < rows; i++) {
		const int r = r0 + i < 0 ? 0 : r0 + i >= n_h ? n_h - 1 : r0 + i;

		if (f0 > l0)
			le_set(&l[n++], (uint32_t)(f0 - l0), pl->ea);
		le_set(&l[n++], (uint32_t)(f1 - f0), pl->ea + ((uint32_t)r * pl->stride + (uint32_t)f0));
		if (l1 > f1)
			le_set(&l[n++], (uint32_t)(l1 - f1), pl->ea);
	}
	return n;
}

/* the reference picture of a slot, as the job gives it */
static const hevc_pref *ref_of(int slot)
{
	return &job.ref[slot];
}

/* PART_MODE (Table 7-10): the prediction units of a coding unit of size s - x, y, w, h in quarters of s by part mode,
   the units' count */
static const uint8_t pu_tab[8][4][4] = {
	{ { 0, 0, 4, 4 } },                                          /* 2Nx2N */
	{ { 0, 0, 4, 2 }, { 0, 2, 4, 2 } },                          /* 2NxN */
	{ { 0, 0, 2, 4 }, { 2, 0, 2, 4 } },                          /* Nx2N */
	{ { 0, 0, 2, 2 }, { 2, 0, 2, 2 }, { 0, 2, 2, 2 }, { 2, 2, 2, 2 } },   /* NxN */
	{ { 0, 0, 4, 1 }, { 0, 1, 4, 3 } },                          /* 2NxnU */
	{ { 0, 0, 4, 3 }, { 0, 3, 4, 1 } },                          /* 2NxnD */
	{ { 0, 0, 1, 4 }, { 1, 0, 3, 4 } },                          /* nLx2N */
	{ { 0, 0, 3, 4 }, { 3, 0, 1, 4 } }                           /* nRx2N */
};

static inline int pu_count(int part)
{
	return part == HEVC_PART_2Nx2N ? 1 : part == HEVC_PART_NxN ? 4 : 2;
}

/* the walk skips a coefficient block / a transform tree: 0, or -1 / -2 as rec_need */
static int skip_coeffs(uint32_t *pp)
{
	uint32_t pos = *pp;
	int r, nsb;

	if ((r = rec_need(pos, 1)))
		return r;
	nsb = (int)rb(pos++);
	for (int i = 0; i < nsb; i++) {
		if ((r = rec_need(pos, 3)))
			return r;
		pos += 3 + 2 * (uint32_t)__builtin_popcount(ru16(pos + 1));
	}
	*pp = pos;
	return 0;
}

static int skip_tus(uint32_t *pp)
{
	uint32_t pos = *pp;
	int r, n;

	if ((r = rec_need(pos, 2)))
		return r;
	n = (int)ru16(pos);
	pos += 2;
	for (int t = 0; t < n; t++) {
		unsigned fl;

		if ((r = rec_need(pos, 2)))
			return r;
		fl = rb(pos + 1);
		pos += 2;
		for (int c = 0; c < 3; c++)
			if ((fl >> (5 - c)) & 1)
				if ((r = skip_coeffs(&pos)))
					return r;
	}
	*pp = pos;
	return 0;
}

#define PUB 16                               /* the most prediction units of a batch */
#define PWN (2 * PUB)
/* the batch being planned: its windows (rectangles, prediction unit, list, box) and boxes (rectangles, numbers,
   reference slot) */
static qh pwq[PWN];
static qwu pwm[PWN];                         /* (words: its prediction unit, list, slot, box) */
static qh pbq[PWN];
static qw pbe[PWN];
static uint8_t pb_slot[PWN];

/* the batch planned last, while its boxes find no room in the arena: kept as it is (its prediction units in pq from
   pq_head on, its windows and boxes in pwq / pbq; the rings had room for them when it was planned, and their tails
   only move on) until the reconstruction frees room - the walk is not made again for every coding unit */
static struct {
	int npu, nw, nb, ctb;
	uint32_t need;                           /* its boxes' arena bytes */
	walk_t w;                                /* the walk after it */
} pend;
static int pend_ok;

/* plans one batch of inter prediction units into pend (within one CTU, from the walk's position on, until the
   batch's boxes would take more than BATCH_B bytes): 1 when there is one, 0 when there is nothing to plan now (the
   walk at the job's end or at the ring's reach, or a ring of prediction units, boxes or batches full). A prediction
   unit the reconstruction would refuse (read_pus' checks: pu_fail) ends the walk (PW_DONE) before it: the
   reconstruction finds no plan for it and says what is wrong. */
static __attribute__((noinline)) int plan_walk(void)
{
	walk_t w = pw;
	int npu = 0, nw = 0, nb = 0, total = 0, r, batch_ctb = -1;
	const hevc_pinter *pi = NULL;
	/* the batch's last box of each reference slot (byte k: slot k's, 0xFF none) */
	qb last = spu_splats((unsigned char)0xFF);
	const qw lim0 = spu_insert(BOXC, spu_insert(BOXL, spu_splats(0x7FFFFFFF), 0), 1);

	if (w.state == PW_DONE)
		return 0;
	if (PQN - (pq_head - pq_tail) < 4 || BQN - (bq_head - bq_tail) < 8 || gq_head - gq_tail >= GQN)
		return 0;
	for (;;) {
		if (w.state == PW_DONE)
			break;
		if (w.state == PW_PU) {
			const int np = w.pu_n, i = w.pu_i, nw0 = nw, nb0 = nb, total0 = total;
			const qb last0 = last;
			uint32_t p = w.pos;
			unsigned dir, ri, len;
			pu_t *u;

			if (i >= np) {
				if (w.cu_tree)
					w.state = PW_TUS;
				else
					w.state = --w.ncu ? PW_CU : PW_BS;
				continue;
			}
			if (npu >= PUB || PQN - (pq_head - pq_tail) < (uint32_t)npu + 1 || nb + 2 > PWN ||
			    BQN - (bq_head - bq_tail) < (uint32_t)nb + 2)
				break;
			if (rec_need(p, 10) && (rec_need(p, 2) || rec_need(p, 2 + (rb(p) == 3 ? 8 : 4))))
				break;
			if (!pi)
				pi = inter_of(1, w.slice);
			dir = rb(p);
			len = 2 + 4 * ((dir & 1) + ((dir >> 1) & 1));
			{
				/* the record (dir, ri, the used lists' motion vectors) in one quadword; the prediction unit's first two
				   quadwords made in registers and stored whole */
				static const qb mvp[4] = {
					{ 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
					{ 2, 3, 4, 5, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
					{ 0x80, 0x80, 0x80, 0x80, 2, 3, 4, 5, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
					{ 2, 3, 4, 5, 6, 7, 8, 9, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 }
				};
				const qb rec = rq16(p, len);
				const qh mvq = (qh)spu_shuffle(rec, rec, mvp[dir & 3]);
				const uint8_t *g = pu_tab[w.cu_part & 7][i];
				const unsigned ux = (unsigned)(w.cu_xr + (g[0] << w.cu_sh)), uy = (unsigned)(w.cu_yr + (g[1] << w.cu_sh));
				const unsigned uw = (unsigned)g[2] << w.cu_sh, uh = (unsigned)g[3] << w.cu_sh;
				int slot[2];

				ri = spu_extract(rec, 1);
				/* (read_pus' checks: a direction, list 1 in B slices only, no 8x4 / 4x8 bi-prediction, the index of an
				   unused list 0) */
				if (dir < 1 || dir > 3 || ((dir & 2) && slc[w.slice].type != HEVC_SLICE_B) || (dir == 3 && uw + uh == 12) ||
				    (!(dir & 1) && (ri >> 4)) || (!(dir & 2) && (ri & 15))) {
					w.state = PW_DONE;
					break;
				}
				for (int l = 0; l < 2; l++) {
					const int rix = l ? (int)(ri & 15) : (int)(ri >> 4);

					slot[l] = -1;
					if ((dir & (1u << l)) && (rix >= pi->num_ref[l] || (slot[l] = pi->ref_slot[l][rix]) < 0 ||
					                          slot[l] >= HEVC_MAX_DPB || !ref_of(slot[l])->plane[0].ea)) {
						w.state = PW_DONE;
						goto batch;
					}
				}
				u = &pq[(pq_head + (uint32_t)npu) % PQN];
				((qwu *)u)[0] = spu_insert(p, spu_insert(dir << 24 | (ri >> 4) << 16 | (ri & 15) << 8 | len,
				                                         spu_promote(ux << 24 | uy << 16 | uw << 8 | uh, 0), 1), 2);
				((qh *)u)[1] = mvq;
				for (int l = 0; l < 2; l++) {
					if (!(dir & (1u << l)))
						continue;
					pwq[nw] = pl_win(w.x0 + (int)ux, w.y0 + (int)uy, (int)uw, (int)uh, spu_extract(mvq, 2 * l),
					                 spu_extract(mvq, 2 * l + 1));
					pwm[nw] = spu_insert((unsigned)slot[l], spu_insert((unsigned)l, spu_promote((unsigned)npu, 0), 1), 2);
					nw++;
				}
				p += len;
			}
			/* into boxes: the batch's last box of the same reference when it stays small with the window and costs
			   the MFC no more than a box of its own (motion is coherent: one try), else a new one; the arena bytes
			   counted, the prediction unit taken back when they pass the batch's bound */
			{
				qh sq[2];
				qw se[2];
				int sj[2], ns = 0;

				for (int k = nw0; k < nw; k++) {
					const int slot = (int)spu_extract(pwm[k], 2);
					const int j = spu_extract(last, slot);
					const qh own = pwq[k];
					const qw eo = pl_ev(own);
					int b = -1;

					if (j != 0xFF) {
						const qh t = pl_union(pbq[j], own);
						const qw et = pl_ev(t), ej = pbe[j];
						/* ly <= BOXL, lc <= BOXC, mfc <= its box's + its own */
						const qw lim = spu_sel(lim0, spu_add(ej, eo), (qwu)spu_rlmaskqwbyte(spu_splats(-1), -12));

						if (!spu_extract(spu_gather((qb)spu_cmpgt(et, lim)), 0)) {
							if (j < nb0 && !(ns == 1 && sj[0] == j)) {
								sq[ns] = pbq[j];
								se[ns] = ej;
								sj[ns++] = j;
							}
							total += spu_extract(et, 2) - spu_extract(ej, 2);
							pbq[j] = t;
							pbe[j] = et;
							b = j;
						}
					}
					if (b < 0) {
						pbq[nb] = own;
						pbe[nb] = eo;
						pb_slot[nb] = (uint8_t)slot;
						total += spu_extract(eo, 2);
						last = spu_insert((unsigned char)nb, last, slot);
						b = nb++;
					}
					pwm[k] = spu_insert((unsigned)b, pwm[k], 3);
				}
				if (npu > 0 && total > BATCH_B) {
					/* the batch ends before this prediction unit */
					for (int q = ns - 1; q >= 0; q--) {
						pbq[sj[q]] = sq[q];
						pbe[sj[q]] = se[q];
					}
					last = last0;
					nb = nb0;
					nw = nw0;
					total = total0;
					break;
				}
			}
			if (batch_ctb < 0)
				batch_ctb = w.ctb;
			npu++;
			w.pu_i++;
			w.pos = p;
			continue;
		}
		if (w.state == PW_CU) {
			unsigned b0, b1;
			int pred, part, size, xr, yr;

			if (rec_need(w.pos, 3))
				break;
			b0 = rb(w.pos);
			b1 = rb(w.pos + 1);
			pred = (int)(b0 >> 6);
			part = (int)((b0 >> 3) & 7);
			size = 1 << ((b1 & 3) + 3);
			xr = (int)(b1 >> 5) * 8;
			yr = (int)((b1 >> 2) & 7) * 8;
			if (pred == HEVC_PRED_INTRA) {
				if ((b0 >> 1) & 1) {
					w.pos += 3 + (uint32_t)(size * size * 3 / 2);          /* PCM */
					w.state = --w.ncu ? PW_CU : PW_BS;
				} else {
					w.pos += 3 + (part == HEVC_PART_NxN ? 4 : 1) + 1;     /* the modes, then the tree */
					w.state = PW_TUS;
				}
				continue;
			}
			/* an inter coding unit: its prediction units one by one (PW_PU) */
			w.cu_xr = xr;
			w.cu_yr = yr;
			w.cu_part = part;
			w.cu_sh = (int)(b1 & 3) + 1;
			w.cu_tree = (int)(b0 & 1);
			w.pu_i = 0;
			w.pu_n = pu_count(part);
			w.pos += 3;
			w.state = PW_PU;
			continue;
		}
		if (w.state == PW_TUS) {
			uint32_t p = w.pos;

			if ((r = skip_tus(&p))) {
				if (r == -1)
					w.state = PW_DONE;
				break;
			}
			w.pos = p;
			w.state = --w.ncu ? PW_CU : PW_BS;
			continue;
		}
		if (w.state == PW_CTU) {
			int slice, ncu;

			if (w.ctb >= ctb_end) {
				w.state = PW_DONE;
				break;
			}
			if (npu)
				break;                       /* a batch keeps to one CTU */
			if (rec_need(w.pos, HEVC_REC_CTU_HDR))
				break;
			slice = (int)rb(w.pos + 1);
			ncu = (int)rb(w.pos + 4);
			if (rb(w.pos) != HEVC_REC_CTU || slice >= (int)job.nslices || (int)ru16(w.pos + 2) != w.ctb || ncu < 1) {
				w.state = PW_DONE;           /* (the reconstruction will say what is wrong) */
				break;
			}
			w.slice = slice;
			w.ncu = ncu;
			w.x0 = w.cx << LS2;
			w.y0 = w.cy << LS2;
			w.pos += HEVC_REC_CTU_HDR;
			w.state = PW_CU;
			continue;
		}
		/* PW_BS */
		{
			const uint32_t n = (uint32_t)hevc_rec_bs_bytes(LS2);

			if (rec_need(w.pos, n))
				break;
			w.pos += n;
			w.ctb++;
			if (++w.cx == WCTB) {            /* (the CTB's column and row: no divide) */
				w.cx = 0;
				w.cy++;
			}
			w.state = PW_CTU;
		}
	}
batch:
	if (npu == 0) {
		pw = w;                              /* (the walk over coding units without inter prediction) */
		return 0;
	}
	pend.npu = npu;
	pend.nw = nw;
	pend.nb = nb;
	pend.ctb = batch_ctb;
	pend.w = w;
	pend.need = 0;
	for (int k = 0; k < nb; k++)
		pend.need += (uint32_t)spu_extract(pbe[k], 2);
	pend_ok = 1;
	return 1;
}

/* stage 3: until the rows [0, y1) and chroma rows [0, yc1) of a reference picture still being made are final (its
   progress line; a complete reference has none): 0, or the error after a timeout (px_fail says which) */
static hevc_pprog prog_ref __attribute__((aligned(128)));

static int ref_wait(const hevc_pref *rf, int y1, int yc1)
{
	const uint32_t t0 = TICKS();
	uint32_t spins = 0;

	if (!rf->prog_ea)
		return 0;
	for (;;) {
		mfc_get(&prog_ref, rf->prog_ea, sizeof(prog_ref), TAG_PROG, 0, 0);
		wait_tags(1u << TAG_PROG);
		res.dma_gets++;
		if ((int)prog_ref.rows_y >= y1 && (int)prog_ref.rows_c >= yc1)
			break;
		if (++spins > 4000000u) {
			res.ticks_wait_ref += t0 - TICKS();
			timeout = 1;
			return px_fail(HEVC_E_STATE, "a reference picture's rows did not reach %d", y1);
		}
	}
	res.ticks_wait_ref += t0 - TICKS();
	return 0;
}

/* the pending batch's boxes asked for when the arena has room for them: 1, else 0 (it stays pending; also after a
   reference's progress wait gave up - the reconstruction then fails with that error) */
static int plan_issue(void)
{
	const int npu = pend.npu, nw = pend.nw, nb = pend.nb;

	/* the batch's boxes: room in the arena, then their DMA */
	{
		const uint32_t need = pend.need;
		uint32_t at;

		if (ar_tail == ar_head)
			ar_head = ar_tail = 0;                   /* (empty: from the start) */
		at = ar_head;
		if (at % ARENA + need > ARENA)
			at = (at / ARENA + 1) * ARENA;           /* (no batch crosses the arena's end) */
		if (at + need - ar_tail > ARENA) {
#ifdef PX_DEBUG
			if (ar_tail == ar_head || need > ARENA)
				fprintf(stderr, "plan: batch of %d prediction units, %d boxes needs %u bytes (arena %u/%u)\n", npu, nb,
				        need, ar_tail, ar_head);
#endif
			return 0;                                /* no room now: the reconstruction frees some */
		}
		/* (stage 3: the rows the boxes read final in their references - the first / last row stand for those
		   above / below the picture) */
		if (__builtin_expect(ref_prog, 0))
			for (int k = 0; k < nb; k++) {
				const int ay1 = spu_extract(pbq[k], 3), cy1 = spu_extract(pbq[k], 7);

				if (timeout || ref_wait(ref_of(pb_slot[k]), ay1 < 1 ? 1 : ay1 > H ? H : ay1,
				                        cy1 < 1 ? 1 : cy1 > HCH ? HCH : cy1))
					return 0;
			}
		for (int k = 0; k < nb; k++) {
			const qh t = pbq[k];
			const int ax0 = spu_extract(t, 0), ax1 = spu_extract(t, 1), ay0 = spu_extract(t, 2), ay1 = spu_extract(t, 3);
			const int cx0 = spu_extract(t, 4), cx1 = spu_extract(t, 5), cy0 = spu_extract(t, 6), cy1 = spu_extract(t, 7);
			const int ly = spu_extract(pbe[k], 0), lc = spu_extract(pbe[k], 1);
			box_t *b = &boxes[(bq_head + (uint32_t)k) % BQN];
			const hevc_pref *rf = ref_of(pb_slot[k]);
			/* box_cols */
			const int l0 = (ax0 < W - 1 ? ax0 : W - 1) & ~15, l1 = ((ax1 > 1 ? ax1 : 1) + 15) & ~15;
			const int c0 = (cx0 < WCH - 1 ? cx0 : WCH - 1) & ~15, c1 = ((cx1 > 1 ? cx1 : 1) + 15) & ~15;
			int n;
			mfc_list_element_t *list;
			uint8_t *ls = arena + at % ARENA;

			b->ly = (uint32_t)(ls - arena);
			b->ys = (uint16_t)(l1 - l0);
			b->lx0 = (int16_t)l0;
			b->ly0 = (int16_t)ay0;
			b->rows = (uint16_t)(ay1 - ay0);
			b->lc = b->ly + (uint32_t)ly;
			b->cs = (uint16_t)(c1 - c0);
			b->lcx0 = (int16_t)c0;
			b->lcy0 = (int16_t)cy0;
			b->crows = (uint16_t)(cy1 - cy0);
			b->cpl = (uint32_t)b->cs * b->crows;
			b->tag = (uint8_t)(TAG_REF + gq_head % 8);
			b->ready = 0;
			b->fix = (uint8_t)((l0 < 0 || l1 > W ? 1 : 0) | (c0 < 0 || c1 > WCH ? 2 : 0));
			list = (mfc_list_element_t *)(ls + ly + lc);
			n = box_list(list, &rf->plane[0], ay0, b->rows, l0, l1, W, H);
			mfc_getl(ls, rf->plane[0].ea, list, (uint32_t)n * sizeof(*list), b->tag, 0, 0);
			res.list_elems += (uint32_t)n;
			list += n;
			for (int c = 0; c < 2; c++) {
				n = box_list(list, &rf->plane[1 + c], cy0, b->crows, c0, c1, WCH, HCH);
				mfc_getl(ls + ly + c * (int)b->cpl, rf->plane[1 + c].ea, list, (uint32_t)n * sizeof(*list), b->tag, 0,
				         0);
				res.list_elems += (uint32_t)n;
				list += n;
			}
			res.dma_gets += 3;
			res.get_bytes += (uint32_t)(ly + lc);
			res.boxes++;
			res.box_bytes += (uint32_t)(ly + lc);
			at += (uint32_t)(((uint8_t *)list - ls + 15) & ~15);
		}
		ar_head = at;
	}
	/* the prediction units' windows in their boxes */
	for (int k = 0; k < nw; k++) {
		const qh t = pwq[k];
		const qwu mt = pwm[k];
		pu_t *u = &pq[(pq_head + spu_extract(mt, 0)) % PQN];
		const uint32_t bi = (bq_head + spu_extract(mt, 3)) % BQN;
		const box_t *b = &boxes[bi];
		const int l = (int)spu_extract(mt, 1);

		u->box[l] = (uint8_t)bi;
		u->ly[l] = b->ly + (uint32_t)(PX_MUL16(spu_extract(t, 2) - b->ly0, b->ys) + (spu_extract(t, 0) - b->lx0));
		u->lc[l] = b->lc + (uint32_t)(PX_MUL16(spu_extract(t, 6) - b->lcy0, b->cs) + (spu_extract(t, 4) - b->lcx0));
	}
	pq_head += (uint32_t)npu;
	bq_head += (uint32_t)nb;
	bat[gq_head % GQN].ar_end = ar_head;
	bat[gq_head % GQN].bq_end = bq_head;
	bat[gq_head % GQN].pq_end = pq_head;
	gq_head++;
	pw = pend.w;
	pend_ok = 0;
	if (pend.ctb > ctb_addr)
		res.plan_ahead += (uint32_t)npu;
	return 1;
}

/* plans one batch and asks for its boxes: 1 when that was done, 0 when there is nothing to plan or no room now */
static int plan_batch(void)
{
	if (!pend_ok && !plan_walk())
		return 0;
	return plan_issue();
}

/* the reconstruction is at a CTU header or a coding unit the planner has not walked to: the planner comes along. Every
   prediction unit before it has been planned and taken (the reconstruction asks the planner for each), so what lies in
   between is intra coding units, transform trees of inter ones taken already, CTU headers and BS maps. (The ring must
   not keep chunks behind the reconstruction for a planner that lags behind it.) left: the coding units of the CTU from
   this one on, 0 at a CTU header. (A pending batch lies ahead of the reconstruction: its walk goes on after it.) */
static inline void plan_catch_up(int left)
{
	if (!any_inter || pend_ok || pw.state == PW_DONE || pw.pos >= rpos)
		return;
	pw.pos = rpos;
	pw.ctb = ctb_addr;
	pw.cx = cx;
	pw.cy = cy;
	pw.x0 = x0;
	pw.y0 = y0;
	if (left) {
		pw.state = PW_CU;
		pw.ncu = left;
		pw.slice = cur_slice;
	} else
		pw.state = PW_CTU;
}

/* plans as far as there is room */
static void plan_more(void)
{
	if (any_inter)
		while (plan_batch())
			;
}

/* the box's columns beyond the picture: the edge samples */
static void fix_rows(uint8_t *row, int rows, int stride, int x0, int n)
{
	/* columns x0 .. -1 take column 0, columns n .. x0 + stride - 1 column n - 1 (splat stores) */
	const int left = x0 < 0 ? -x0 : 0, right = x0 + stride > n ? x0 + stride - n : 0;

	for (int i = 0; i < rows; i++, row += stride) {
		if (left)
			ip_fill(row, left, row[left]);
		if (right)
			ip_fill(row + stride - right, right, row[stride - right - 1]);
	}
}

static void box_fix(const box_t *b)
{
	if (b->fix & 1)
		fix_rows(arena + b->ly, b->rows, b->ys, b->lx0, W);
	if (b->fix & 2)
		for (int c = 0; c < 2; c++)
			fix_rows(arena + b->lc + (uint32_t)c * b->cpl, b->crows, b->cs, b->lcx0, WCH);
	res.box_fixes += b->fix ? 1u : 0u;
}

static void box_wait(uint32_t bi)
{
	box_t *b = &boxes[bi];

	if (!b->ready) {
		const uint32_t t0 = TICKS();

		wait_tags(1u << b->tag);
		res.ticks_wait_ref += t0 - TICKS();
		box_fix(b);
		b->ready = 1;
	}
}

/* ---- the reconstruction of a CTU --------------------------------------------------------------------------------- */
static qb bsv_pat[4], bs_live;               /* (run_job: the BS map's patterns for CtbSizeY) */

static int16_t coef[32 * 32] __attribute__((aligned(16)));
/* (the residuals in coef's place: every inverse transform reads its input before it writes - in place) */
#define resid coef
static int16_t pred[2][PX_PS * STRIP] __attribute__((aligned(16)));

static struct {
	int xr, yr, log2, size;                  /* in the CTB */
	int pred, part, bypass, pcm, qp, qpc[2];
	uint8_t mode_y[4], mode_c;
} cu;


/* a coefficient block into coef: scaled (8.6.3) with factors m (NULL: 16), or the levels themselves (bypass).
   A coded sub-block a turn, with vectors: its significance mask spread to bytes (byte i: bit i), the exclusive prefix
   sums of those bits (the index of each coefficient's level in the record) by four byte shifts, the levels moved to
   their raster positions by one shuffle per 8 (the positions without a level 0); then the scaling as px_dequant does
   it, every case in the same words: level * m * levelScale (31 bits) + rounding, shifted right by bdShift - qP / 6
   (0 when that is negative), clipped to +-32768, shifted left by qP / 6 - bdShift (0 when negative), clipped to 16
   bits; the sub-block's 4 rows merged into coef (rows of n). */
static const qb rc_bit = { 1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128 };
static const qb rc_mbytes = { 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1 };     /* mask bits 0-7, 8-15 */
static const qb rc_lo2 = { 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7 };
static const qb rc_hi2 = { 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15 };
/* a sub-block row (4 halfwords: bytes 0-7 / 8-15 of the second operand) into the left / right half of a coef row */
static const qb rc_mrg[2][2] = {
	{ { 16, 17, 18, 19, 20, 21, 22, 23, 8, 9, 10, 11, 12, 13, 14, 15 },
	  { 24, 25, 26, 27, 28, 29, 30, 31, 8, 9, 10, 11, 12, 13, 14, 15 } },
	{ { 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23 },
	  { 0, 1, 2, 3, 4, 5, 6, 7, 24, 25, 26, 27, 28, 29, 30, 31 } }
};

/* 8 levels (halfwords) times their factors f, rounded and shifted as px_dequant (up: the left shift; 0 - the usual
   case - makes the clip to +-32768 before it the same as the final one) */
static inline __attribute__((always_inline)) qh rc_scale(qh lv, qh f, qw rnd, int dn, int up)
{
	const qw lo = spu_splats(-32768), hi = spu_splats(32768), hi1 = spu_splats(32767);
	qw e = spu_rlmaska(spu_mhhadd(lv, f, rnd), -dn), o = spu_rlmaska(spu_madd(lv, f, rnd), -dn);

	if (up) {
		e = spu_sel(e, hi, spu_cmpgt(e, hi));
		o = spu_sel(o, hi, spu_cmpgt(o, hi));
		e = spu_sel(e, lo, spu_cmpgt(lo, e));
		o = spu_sel(o, lo, spu_cmpgt(lo, o));
		e = spu_sl(e, up);
		o = spu_sl(o, up);
	}
	e = spu_sel(e, hi1, spu_cmpgt(e, hi1));
	o = spu_sel(o, hi1, spu_cmpgt(o, hi1));
	e = spu_sel(e, lo, spu_cmpgt(lo, e));
	o = spu_sel(o, lo, spu_cmpgt(lo, o));
	return (qh)spu_shuffle((qb)e, (qb)o, mc_pk);
}

/* read_coeffs found a sub-block out of place (its checks made once for the block) or the record ending: the first
   error in the order of leaf 1.4.3's checks - the positions of the sub-blocks before (upto of them, their records at
   hand: read before) checked again one by one, else the record's end */
static __attribute__((noinline, cold)) int rc_diag(int cidx, int sbw, uint32_t pos, int upto)
{
	uint32_t seen_lo = 0, seen_hi = 0;

	for (int i = 0; i < upto; i++) {
		const unsigned p = rb(pos), mask = ru16(pos + 1), xs = p & 7, ys = (p >> 3) & 7, bit = ys * 8 + xs;
		const uint32_t one = 1u << (bit & 31), seen = bit >> 5 ? seen_hi : seen_lo;

		if ((p & 0xC0) || xs >= (unsigned)sbw || ys >= (unsigned)sbw || (seen & one) || mask == 0)
			return RFAIL("CTB %d cIdx %d: sub-block position 0x%x", ctb_addr, cidx, p);
		if (bit >> 5)
			seen_hi |= one;
		else
			seen_lo |= one;
		pos += 3 + 2 * (unsigned)__builtin_popcount(mask);
	}
	return RFAIL("CTB %d: record ends in a coefficient block", ctb_addr);
}

static inline __attribute__((always_inline)) int read_coeffs(int cidx, int log2n, const uint8_t *m, int mdc, int qp, int *nzw,
                                                           int *nzh, int flat, int *dc)
{
	const int n = 1 << log2n, sbw = n >> 2;
	const int ls = px_level_scale[px_qmod6[qp]], sh = px_qdiv6[qp] - (log2n + 3);
	const int up = sh & ~(sh >> 31), dn = -sh & (sh >> 31);    /* (max(sh, 0), max(-sh, 0)) */
	const qw rnd = spu_splats((1 << dn) >> 1);
	const qh f16 = spu_splats((short)(16 * ls));
	const int bypass = cu.bypass;
	const qb k1 = spu_splats((unsigned char)1), k80 = spu_splats((unsigned char)0x80);
	uint32_t pos = rpos, seen_lo = 0, seen_hi = 0, cols = 1, rows = 1;
	int nsb;

	if (rec_need(pos, 1))
		return RFAIL("CTB %d: record ends in a coefficient block", ctb_addr);
	nsb = (int)rb(pos++);
	if (nsb < 1 || nsb > sbw * sbw)
		return RFAIL("CTB %d cIdx %d: %d coded sub-blocks", ctb_addr, cidx, nsb);
	/* (flat: a block whose one coefficient is the DC one makes a constant residual - its scaled value to *dc, no
	   coef) */
	if (flat && nsb == 1 && !rec_need(pos, 5)) {
		const qb h = rq16(pos, 5);

		if (spu_extract(h, 0) == 0 && spu_extract(h, 1) == 0 && spu_extract(h, 2) == 1) {
			const int level = (int16_t)(spu_extract(h, 3) << 8 | spu_extract(h, 4));
			const int prod = level * ((m ? mdc : 16) * ls);
			int t = (prod + ((1 << dn) >> 1)) >> dn;

			t = t < -32768 ? -32768 : t > 32768 ? 32768 : t;
			t *= 1 << up;
			*dc = t < -32768 ? -32768 : t > 32767 ? 32767 : t;
			*nzw = *nzh = 0;
			rpos = pos + 5;
			return 0;
		}
	}
	if (n > 4) {
		qh *c = (qh *)coef;
		const qh z = spu_splats((short)0);

		/* (eight quadwords a turn: a turn long enough for its branch's hint) */
		for (int i = 0; i < (n * n) >> 3; i += 8)
			_Pragma("GCC unroll 8")
			for (int k = 0; k < 8; k++)
				c[i + k] = z;
	}
	/* (the records' check once for the block when the most its sub-blocks can take is at hand, else each) */
	const int chk = !((pos >= r_lo) & (pos + 35u * (uint32_t)nsb <= r_hi));
	/* (the sub-blocks' positions checked once for the block - no branch each: bad the bits of p that must be 0 -
	   0xC0, the columns and rows from sbw on - and the zero masks; seen the positions, a repeated one making fewer
	   than nsb. A wrong position writes inside coef (rows and columns below 32), the block failing after) */
	const unsigned badp = 0xC0u | (unsigned)(7 & ~(sbw - 1)) * 9u;
	const uint32_t pos_sb = pos;
	unsigned bad = 0;

	for (int i = 0; i < nsb; i++) {
		unsigned p, mask, k;
		int xs, ys;
		qb h, r, s, l0, l1;
		qh a, b;

		if (__builtin_expect(chk, 0) && rec_need(pos, 3))
			return rc_diag(cidx, sbw, pos_sb, i);
		h = rq16(pos, 3);
		p = spu_extract(h, 0);
		mask = spu_extract((qhu)spu_rlqwbyte(h, 15), 1);   /* (bytes 1 - 2: halfword 1 of h rotated right by one) */
		xs = (int)(p & 7);
		ys = (int)((p >> 3) & 7);
		{
			const unsigned b6 = p & 63, hi = (unsigned)-(int)(b6 >> 5), one = 1u << (b6 & 31);

			seen_lo |= one & ~hi;
			seen_hi |= one & hi;
			bad |= (p & badp) | (mask == 0);
		}
		k = (unsigned)__builtin_popcount(mask);
		if (__builtin_expect(chk, 0) && rec_need(pos + 3, 2 * k))
			return rc_diag(cidx, sbw, pos_sb, i + 1);
		cols |= 1u << xs;                        /* (the sub-blocks' columns and rows: zero beyond them) */
		rows |= 1u << ys;
		/* rows 4 ys .. 4 ys + 3, columns 4 xs .. 4 xs + 3 (n > 4): half xs & 1 of the quadwords - loaded first (they
		   do not overlap: the stores after) */
		qb *const c = (qb *)((uint8_t *)coef + 2 * (((4 * ys) << log2n) + 4 * (xs & ~1)));
		const int st = n >> 3;                  /* (quadwords a row) */
		const qb c0 = c[0], c1 = c[st], c2 = c[2 * st], c3 = c[3 * st];

		/* byte i: bit i of the mask (0xFF / 0); the levels before position i (exclusive prefix sums) */
		r = spu_cmpeq(spu_and(spu_shuffle(h, h, rc_mbytes), rc_bit), rc_bit);
		s = spu_rlmaskqwbyte(spu_and(r, k1), -1);
		s = (qb)spu_add((qhu)s, (qhu)spu_rlmaskqwbyte(s, -1));
		s = (qb)spu_add((qhu)s, (qhu)spu_rlmaskqwbyte(s, -2));
		s = (qb)spu_add((qhu)s, (qhu)spu_rlmaskqwbyte(s, -4));
		s = (qb)spu_add((qhu)s, (qhu)spu_rlmaskqwbyte(s, -8));
		s = (qb)spu_add((qhu)s, (qhu)s);
		/* the levels (big-endian halfwords from pos + 3) at their positions */
		{
			/* (no branches: l0 the first 16 bytes or fewer, l1 the rest - l0's again when k <= 8) */
			const int m16 = (int)(2 * k) - 16, big = -(k > 8);

			l0 = rq16(pos + 3, (unsigned)(16 + (m16 & (m16 >> 31))));
			l1 = rq16(pos + 3 + (16 & big), (unsigned)((m16 & big) | (1 & ~big)));
		}
		a = (qh)spu_shuffle(l0, l1, spu_sel(k80, (qb)spu_add((qhu)spu_shuffle(s, s, rc_lo2), spu_splats((unsigned short)1)),
		                                    spu_shuffle(r, r, rc_lo2)));
		b = (qh)spu_shuffle(l0, l1, spu_sel(k80, (qb)spu_add((qhu)spu_shuffle(s, s, rc_hi2), spu_splats((unsigned short)1)),
		                                    spu_shuffle(r, r, rc_hi2)));
		pos += 3 + 2 * k;
		if (!bypass) {
			qh fa = f16, fb = f16;

			if (m)
				scal_fill(&fa, &fb, m, mdc, log2n, xs, ys, ls);
			if (__builtin_expect(up, 0)) {
				a = rc_scale(a, fa, rnd, dn, up);
				b = rc_scale(b, fb, rnd, dn, up);
			} else {
				a = rc_scale(a, fa, rnd, dn, 0);
				b = rc_scale(b, fb, rnd, dn, 0);
			}
		}
		if (__builtin_expect(n == 4, 0)) {     /* (4x4: mostly coef4's) */
			((qh *)coef)[0] = a;
			((qh *)coef)[1] = b;
		} else {
			c[0] = spu_shuffle(c0, (qb)a, rc_mrg[xs & 1][0]);
			c[st] = spu_shuffle(c1, (qb)a, rc_mrg[xs & 1][1]);
			c[2 * st] = spu_shuffle(c2, (qb)b, rc_mrg[xs & 1][0]);
			c[3 * st] = spu_shuffle(c3, (qb)b, rc_mrg[xs & 1][1]);
		}
	}
	if (__builtin_expect(bad | ((unsigned)(__builtin_popcount(seen_lo) + __builtin_popcount(seen_hi)) != (unsigned)nsb), 0))
		return rc_diag(cidx, sbw, pos_sb, nsb);
	rpos = pos;
	*nzw = 4 * (32 - __builtin_clz(cols));
	*nzh = 4 * (32 - __builtin_clz(rows));
	return 0;
}

/* ---- a 4x4 block's residual in registers ------------------------------------------------------------------------ */
/* mask bits 0-7 into lanes 0-7, 8-15 into lanes 8-15 from bytes 3 / 2 of a coefficient block's first quadword (n_sb,
   position, mask) */
static const qb rc_mbytes4 = { 3, 3, 3, 3, 3, 3, 3, 3, 2, 2, 2, 2, 2, 2, 2, 2 };

/* the one sub-block of a 4x4 coefficient block at rpos (read_coeffs' case n = 4 without bypass and scaling lists): its
   levels scaled (8.6.3, m = 16) into rows 0-1 (*a) and 2-3 (*b); 1 when the DC coefficient is its only one, else 0,
   rpos past it; -1 when its record is not at hand or not as expected (rpos as it was: read_coeffs reads it and says
   what is wrong) */
static inline __attribute__((always_inline)) int coef4(int qp, qh *a, qh *b)
{
	const uint32_t pos = rpos;
	const qb k1 = spu_splats((unsigned char)1), k80 = spu_splats((unsigned char)0x80);
	qb h, r, s, l0, l1;
	unsigned mask, k;

	if (__builtin_expect(!((pos >= r_lo) & (pos + 36u <= r_hi)), 0))
		return -1;
	h = rq16(pos, 4);
	mask = (unsigned)spu_extract(h, 2) << 8 | spu_extract(h, 3);
	{
		const unsigned nsb = spu_extract(h, 0), p = spu_extract(h, 1);

		if (__builtin_expect((nsb != 1) | (p != 0) | (mask == 0), 0))
			return -1;
	}
	k = (unsigned)__builtin_popcount(mask);
	/* (read_coeffs' sub-block: the mask's bits as bytes, their exclusive prefix sums, the levels shuffled to their
	   positions) */
	r = spu_cmpeq(spu_and(spu_shuffle(h, h, rc_mbytes4), rc_bit), rc_bit);
	s = spu_rlmaskqwbyte(spu_and(r, k1), -1);
	s = (qb)spu_add((qhu)s, (qhu)spu_rlmaskqwbyte(s, -1));
	s = (qb)spu_add((qhu)s, (qhu)spu_rlmaskqwbyte(s, -2));
	s = (qb)spu_add((qhu)s, (qhu)spu_rlmaskqwbyte(s, -4));
	s = (qb)spu_add((qhu)s, (qhu)spu_rlmaskqwbyte(s, -8));
	s = (qb)spu_add((qhu)s, (qhu)s);
	{
		const int m16 = (int)(2 * k) - 16, big = -(k > 8);

		l0 = rq16(pos + 4, (unsigned)(16 + (m16 & (m16 >> 31))));
		l1 = rq16(pos + 4 + (16 & big), (unsigned)((m16 & big) | (1 & ~big)));
	}
	*a = (qh)spu_shuffle(l0, l1, spu_sel(k80, (qb)spu_add((qhu)spu_shuffle(s, s, rc_lo2), spu_splats((unsigned short)1)),
	                                     spu_shuffle(r, r, rc_lo2)));
	*b = (qh)spu_shuffle(l0, l1, spu_sel(k80, (qb)spu_add((qhu)spu_shuffle(s, s, rc_hi2), spu_splats((unsigned short)1)),
	                                     spu_shuffle(r, r, rc_hi2)));
	{
		const int ls = px_level_scale[px_qmod6[qp]], sh = px_qdiv6[qp] - 5;
		const int up = sh & ~(sh >> 31), dn = -sh & (sh >> 31);
		const qw rnd = spu_splats((1 << dn) >> 1);
		const qh f16 = spu_splats((short)(16 * ls));

		if (__builtin_expect(up, 0)) {
			*a = rc_scale(*a, f16, rnd, dn, up);
			*b = rc_scale(*b, f16, rnd, dn, up);
		} else {
			*a = rc_scale(*a, f16, rnd, dn, 0);
			*b = rc_scale(*b, f16, rnd, dn, 0);
		}
	}
	rpos = pos + 4 + 2 * k;
	return mask == 1;
}

/* 8.6.7 for a 4x4 block at dst (row stride ds; its rows at byte 0, 4, 8 or 12 of a quadword): Clip1(pred + r) with
   pred the samples there (pv NULL) or *pv (the prediction in registers, rows packed: ip_small_v), r its rows 0-1
   (r01) and 2-3 (r23) - px_add's 4x4 case */
static inline __attribute__((always_inline)) void add4_store(uint8_t *dst, int ds, const qb *pv, qh r01, qh r23)
{
	const unsigned o = (unsigned)((uintptr_t)dst & 15);
	qb *q = (qb *)((uintptr_t)dst & ~(uintptr_t)15);
	const int qs = ds >> 4;
	const qb m0 = pa_m4[o >> 2][0], m1 = pa_m4[o >> 2][1];
	const qb a0 = q[0], a1 = q[qs], a2 = q[2 * qs], a3 = q[3 * qs];
	qh p0, p1;

	if (pv) {
		p0 = (qh)spu_shuffle(*pv, *pv, px_lo8);
		p1 = (qh)spu_shuffle(*pv, *pv, px_hi8);
	} else {
		const qb u = (qb)spu_add((qhu)pa_u4, spu_splats((unsigned short)o));

		p0 = (qh)spu_shuffle(a0, a1, u);
		p1 = (qh)spu_shuffle(a2, a3, u);
	}
	{
		const qh v0 = pa_clip(spu_add(p0, r01)), v1 = pa_clip(spu_add(p1, r23));

		q[0] = spu_shuffle(a0, (qb)v0, m0);
		q[qs] = spu_shuffle(a1, (qb)v0, m1);
		q[2 * qs] = spu_shuffle(a2, (qb)v1, m0);
		q[3 * qs] = spu_shuffle(a3, (qb)v1, m1);
	}
}

/* 8.6.2 + 8.6.7: the residual of a coded transform block of component cidx at (xr, yr) (CTB-relative); pv: a 4x4
   block's prediction still in registers (intra_tb), else NULL (the prediction is in the window) */
static inline __attribute__((always_inline)) int residual(int cidx, int xr, int yr, int log2n, int ts, uint32_t *tk,
                                                        uint32_t *nt, const qb *pv)
{
	const int intra = cu.pred == HEVC_PRED_INTRA;
	const int qps[3] = { cu.qp, cu.qpc[0], cu.qpc[1] };
	const int qp = qps[cidx];                    /* (no branch) */
	int mdc = 16;
	const uint8_t *m = factors(log2n, cidx, intra, ts, cu.bypass, &mdc);
	/* (both candidates computed, one chosen by a mask: no branch, no multiply) */
	const uintptr_t pm = (uintptr_t)-(intptr_t)(cidx != 0);
	uint8_t *dst = (uint8_t *)(((uintptr_t)WY(xr, yr) & ~pm) | ((uintptr_t)WC((cidx - 1) & 1, xr, yr) & pm));
	const int ds = (WYS & ~(int)pm) | (WCS & (int)pm);
	const uint32_t t0 = TICKS();
	const int flat = (cu.bypass == 0) & (ts == 0) & !(intra & (cidx == 0) & (log2n == 2));
	int nzw = 0, nzh = 0, r, dc = 0;

	if ((log2n == 2) & (cu.bypass == 0) & (ts == 0) & (m == NULL)) {
		/* (4x4: the levels, the transform and the sum in registers) */
		qh a, b;
		const int k = coef4(qp, &a, &b);

		if (__builtin_expect(k >= 0, 1)) {
			if (__builtin_expect(k & flat, 0)) {
				/* the DC coefficient alone (see below) */
				const int g = px_clip16((64 * spu_extract(a, 0) + 64) >> 7);

				a = b = spu_splats((short)((64 * g + 2048) >> 12));
			} else
				tr_4x4r(a, b, intra & (cidx == 0), &a, &b);
			add4_store(dst, ds, pv, a, b);
			++*nt;
			*tk += t0 - TICKS();
			return 0;
		}
	}
	if (__builtin_expect(pv != NULL, 0))
		ip_small_put(dst, ds, 2, pv);           /* (the general path adds onto the window) */
	if ((r = read_coeffs(cidx, log2n, m, mdc, qp, &nzw, &nzh, flat, &dc)))
		return r;
	if (flat && !nzw) {
		/* the DC coefficient alone: both stages of the DCT (row 0 of transMatrix is 64 throughout) give every
		   sample ((64 Clip16((64 dc + 64) >> 7) + 2048) >> 12 */
		const int g = px_clip16((64 * dc + 64) >> 7);

		px_add_dc(dst, ds, (64 * g + 2048) >> 12, log2n);
	} else {
		/* (bypass: the coefficients are the residuals; resid is coef: one call site of px_add, inlined) */
		if (cu.bypass)
			;
		else if (ts)
			px_tskip(resid, coef);
		else if (intra && cidx == 0 && log2n == 2)
			px_idst(resid, coef);
		else
			px_idct(resid, coef, log2n, nzw, nzh);
		px_add(dst, ds, resid, log2n);
	}
	++*nt;
	*tk += t0 - TICKS();
	return 0;
}

/* the transform tree of the coding unit */
static __attribute__((noinline)) int read_tus(void)
{
	const int intra = cu.pred == HEVC_PRED_INTRA;
	const int cb = cu.size;
	const unsigned total = (unsigned)(cb >> 2) * (unsigned)(cb >> 2);
	unsigned n_tu, run = 0;
	uint32_t tk_i = 0, n_i = 0, tk_r = 0, n_r = 0;
	int r;

	if (rec_need(rpos, 2))
		return RFAIL("CTB %d: record ends in a coding unit", ctb_addr);
	n_tu = ru16(rpos);
	rpos += 2;
	if (n_tu < 1 || n_tu > total)
		return RFAIL("CTB %d CU (%d,%d): %u transform units", ctb_addr, x0 + cu.xr, y0 + cu.yr, n_tu);
	/* (the checks of a transform unit's size and flags made by the coding unit's: bit log2 of lok its sizes from
	   log2_min_tb to log2_max_tb, at most the coding unit's (intra NxN: below it); tsok transform skip allowed) */
	const unsigned lok = ((2u << (job.log2_max_tb < cu.log2 - (intra & (cu.part == HEVC_PART_NxN)) ?
	                               job.log2_max_tb : cu.log2 - (intra & (cu.part == HEVC_PART_NxN)))) - 1) &
	                     ~((1u << job.log2_min_tb) - 1);
	const unsigned tsok = (job.transform_skip != 0) & (cu.bypass == 0);
	for (unsigned t = 0; t < n_tu; t++) {
		unsigned pos, fl;
		int xt, yt, log2, size, cbf[3], ts[3], blk3, chroma, log2c;

		rec_keep(rpos);                      /* (a transform unit's records fit the ring: a coding unit's may not) */
		if (rec_need(rpos, 2))
			return RFAIL("CTB %d: record ends in a transform unit", ctb_addr);
		pos = rb(rpos);
		fl = rb(rpos + 1);
		rpos += 2;
		xt = (int)(pos >> 4) * 4;
		yt = (int)(pos & 15) * 4;
		log2 = (int)(fl >> 6) + 2;
		size = 1 << log2;
		for (int c = 0; c < 3; c++) {
			cbf[c] = (int)(fl >> (5 - c)) & 1;
			ts[c] = (int)(fl >> (2 - c)) & 1;
		}
		blk3 = (log2 == 2) & ((xt & 4) != 0) & ((yt & 4) != 0);
		chroma = log2 > 2 || blk3;
		log2c = log2 > 2 ? log2 - 1 : 2;
		/* (bitwise: one branch; every operand 0 / 1 or a mask tested for nonzero. The position: inside the coding unit
		   (rx, ry below its size, unsigned) and the z-order run so far - aligned to the size then, as the run of
		   whole blocks before it is; the flags: chroma cbfs only with chroma blocks, a transform skip flag only with
		   its cbf, tsok and 4x4) */
		{
			const unsigned rx = (unsigned)(xt - cu.xr), ry = (unsigned)(yt - cu.yr);
			const unsigned tsa = (fl >> 3) & (unsigned)-(int)tsok & ((4u & (unsigned)-(log2 == 2)) |
			                                                         (3u & (unsigned)-(chroma & (log2c == 2))));

			if ((((lok >> log2) & 1) == 0) | ((rx | ry) & (unsigned)~(cb - 1)) | ((rx | ry) & (unsigned)(size - 1)) |
			    ((spread4(rx >> 2) | spread4(ry >> 2) << 1) != run) | ((chroma == 0) & ((fl >> 3) & 3)) | (fl & 7 & ~tsa))
				return RFAIL("CTB %d: transform unit at (%d,%d) size %d out of place", ctb_addr, x0 + xt, y0 + yt,
				             size);
		}
		{
			/* (the components in one loop: one call site of the prediction and of the residual, inlined) */
			const int xc = (log2 > 2 ? xt : xt - 4) >> 1, yc = (log2 > 2 ? yt : yt - 4) >> 1, nc = chroma ? 3 : 1;
			int mode = cu.mode_y[0];

			if (cu.part == HEVC_PART_NxN)
				mode = cu.mode_y[(xt - cu.xr >= cb / 2) + 2 * (yt - cu.yr >= cb / 2)];
			for (int c = 0; c < nc; c++) {
				/* (luma or chroma by a mask: no branch) */
				const int mc = -(c != 0);
				const int xx = (xc & mc) | (xt & ~mc), yy = (yc & mc) | (yt & ~mc), l2 = (log2c & mc) | (log2 & ~mc);
				qb pv[4];
				int kept = 0;

				if (intra)
					kept = intra_tb(c, xx, yy, l2, (cu.mode_c & mc) | (mode & ~mc), &tk_i, &n_i, pv, cbf[c]);
				if (cbf[c] && (r = residual(c, xx, yy, l2, ts[c], &tk_r, &n_r, kept ? pv : NULL)))
					return r;
			}
		}
		run += 1u << (2 * log2 - 4);         /* ((size / 4)^2) */
	}
	if (run != total)
		return RFAIL("CTB %d CU (%d,%d): transform units cover %u of %u", ctb_addr, x0 + cu.xr, y0 + cu.yr, run, total);
	res.intra_tbs += n_i;
	res.ticks_intra += tk_i;
	res.coded_tbs += n_r;
	res.ticks_resid += tk_r;
	return 0;
}

/* the prediction unit at rpos (partIdx i of the coding unit) has no plan or another one: the reconstruction's checks of
   leaf 1.4.3 on its record, in their order - what is wrong with it, else that the plan is missing or differs */
static __attribute__((noinline, cold)) int pu_fail(int i)
{
	const hevc_pinter *pi = inter_of(0, cur_slice);
	const int sh = cu.log2 - 2;
	const uint8_t *gq = pu_tab[cu.part & 7][i];
	const int g[4] = { gq[0] << sh, gq[1] << sh, gq[2] << sh, gq[3] << sh };
	uint32_t pos = rpos;
	unsigned dir, ri;
	int16_t mv[2][2];
	const pu_t *u;

	if (rec_need(pos, 2))
		return RFAIL("CTB %d: record ends in a prediction unit", ctb_addr);
	dir = rb(pos);
	ri = rb(pos + 1);
	pos += 2;
	if (dir < 1 || dir > 3 || ((dir & 2) && csl->type != HEVC_SLICE_B) || (dir == 3 && g[2] + g[3] == 12))
		return RFAIL("CTB %d: prediction unit at (%d,%d) with direction %u", ctb_addr, x0 + cu.xr + g[0],
		             y0 + cu.yr + g[1], dir);
	if (rec_need(pos, dir == 3 ? 8 : 4))
		return RFAIL("CTB %d: record ends in a prediction unit", ctb_addr);
	for (int l = 0; l < 2; l++) {
		const int rix = l ? (int)(ri & 15) : (int)(ri >> 4);
		int slot;

		mv[l][0] = mv[l][1] = 0;
		if (!(dir & (1u << l))) {
			if (rix)
				return RFAIL("CTB %d: reference index of an unused list", ctb_addr);
			continue;
		}
		if (rix >= pi->num_ref[l] || (slot = pi->ref_slot[l][rix]) < 0 || slot >= HEVC_MAX_DPB ||
		    !ref_of(slot)->plane[0].ea)
			return RFAIL("CTB %d: RefPicList%d[%d] is no usable reference picture", ctb_addr, l, rix);
		mv[l][0] = (int16_t)rs16(pos);
		mv[l][1] = (int16_t)rs16(pos + 2);
		pos += 4;
	}
	if (pq_tail == pq_head) {
#ifdef PX_DEBUG
		fprintf(stderr, "no plan: walk state %d pos %u ctb %d ncu %d; rpos %u; pq %u/%u bq %u/%u gq %u/%u "
		        "arena %u/%u r_keep %u r_done %u\n", pw.state, pw.pos, pw.ctb, pw.ncu, rpos, pq_tail, pq_head,
		        bq_tail, bq_head, gq_tail, gq_head, ar_tail, ar_head, r_keep, r_done);
#endif
		return RFAIL("CTB %d: no plan for the prediction unit at (%d,%d)", ctb_addr, x0 + cu.xr + g[0],
		             y0 + cu.yr + g[1]);
	}
	u = &pq[pq_tail % PQN];
	(void)u;
	return RFAIL("CTB %d: the plan of the prediction unit at (%d,%d) differs", ctb_addr, x0 + cu.xr + g[0],
	             y0 + cu.yr + g[1]);
}

/* the prediction units of an inter coding unit, from the planner's boxes: each the next one planned, its record
   the bytes at rpos (the planner walked them and checked them as pu_fail does) */
static __attribute__((noinline)) int read_pus(void)
{
	const hevc_pinter *pi = inter_of(0, cur_slice);
	const int np = pu_count(cu.part), sh = cu.log2 - 2;

	for (int i = 0; i < np; i++) {
		unsigned dir;
		const pu_t *u;
		uint32_t t0 = TICKS(), tw;
		px_wp wp[2];
		int mv[2][2];
		int bi;
		const uint8_t *gq = pu_tab[cu.part & 7][i];

		/* its plan (made now if the planner did not get here yet) */
		if (__builtin_expect(pq_tail == pq_head, 0))
			plan_more();
		u = &pq[pq_tail % PQN];
		if (__builtin_expect((pq_tail == pq_head) | (pu_pos(u) != rpos) | (u->x != cu.xr + (gq[0] << sh)) |
		                     (u->y != cu.yr + (gq[1] << sh)), 0))
			return pu_fail(i);
		rpos += u->len;
		dir = u->dir;
		bi = dir == 3;
		{
			const qh mvq = pu_mvq(u);

			mv[0][0] = spu_extract(mvq, 0);
			mv[0][1] = spu_extract(mvq, 1);
			mv[1][0] = spu_extract(mvq, 2);
			mv[1][1] = spu_extract(mvq, 3);
		}
		tw = TICKS();
		for (int l = 0; l < 2; l++)
			if (dir & (1u << l))
				box_wait(u->box[l]);
		t0 -= tw - TICKS();                                     /* (the waits are not prediction) */
		/* luma, then both chroma planes at once (c = 1: Cb and Cr - the same motion, the boxes' planes cpl apart,
		   one dispatch and the passes' setup for both: px_mc_p) */
		for (int c = 0; c < 2; c++) {
			const int sub = c, w = u->w >> sub, h = u->h >> sub, np = 1 + c;

			/* weights (8.5.3.3.4.3): wp[k] of plane k (chroma: Cb, Cr) */
			wp[0].mode = wp[1].mode = ((pi->wp != 0) << 1) + bi;
			if (__builtin_expect(pi->wp, 0))
				for (int k = 0; k < np; k++) {
					const int r0 = u->ri0, r1 = u->ri1, l0 = dir == 2 ? 1 : 0, cc = c + k;

					wp[k].log2wd = (cc ? pi->chroma_log2_wd : pi->luma_log2_wd) + 6;
					if (bi) {
						wp[k].w0 = cc ? pi->chroma_w[0][r0][cc - 1] : pi->luma_w[0][r0];
						wp[k].o0 = cc ? pi->chroma_o[0][r0][cc - 1] : pi->luma_o[0][r0];
						wp[k].w1 = cc ? pi->chroma_w[1][r1][cc - 1] : pi->luma_w[1][r1];
						wp[k].o1 = cc ? pi->chroma_o[1][r1][cc - 1] : pi->luma_o[1][r1];
					} else {
						const int rr = l0 ? r1 : r0;

						wp[k].w0 = cc ? pi->chroma_w[l0][rr][cc - 1] : pi->luma_w[l0][rr];
						wp[k].o0 = cc ? pi->chroma_o[l0][rr][cc - 1] : pi->luma_o[l0][rr];
						wp[k].w1 = wp[k].o1 = 0;
					}
				}
			else {
				/* default weights and whole-sample motion (8.5.3.3.3 gives p' = 64 sample - 8192): uni the reference
				   samples themselves ((64 s + 32) >> 6 = s), bi their rounded average ((64 s0 + 64 s1 + 64) >> 7 =
				   avgb) */
				const int fm = c ? 7 : 3, ok0 = !(dir & 1) || !((mv[0][0] | mv[0][1]) & fm);
				const int ok1 = !(dir & 2) || !((mv[1][0] | mv[1][1]) & fm);

				if (ok0 && ok1) {
					const box_t *b0 = &boxes[u->box[dir == 2]], *b1 = &boxes[u->box[dir != 1]];

					if (c == 0)
						mc_copy(WY(u->x, u->y), WYS, arena + u->ly[dir == 2], b0->ys, arena + u->ly[dir != 1], b1->ys, w,
						        h, bi);
					else
						mc_copy_n(WC(0, u->x >> 1, u->y >> 1), WCS, (int)sizeof(win_c[0]), arena + u->lc[dir == 2], b0->cs,
						          (int)b0->cpl, arena + u->lc[dir != 1], b1->cs, (int)b1->cpl, w, h, bi, 2);
					continue;
				}
			}
			/* in strips of STRIP luma rows (the filters' margin rows read again for each) */
			for (int sy = 0; sy < h; sy += STRIP >> sub) {
				const int sh = h - sy < STRIP >> sub ? h - sy : STRIP >> sub;

				for (int l = 0, k = 0; l < 2; l++) {
					const box_t *b;

					if (!(dir & (1u << l)))
						continue;
					b = &boxes[u->box[l]];
					if (c == 0)
						px_mc(arena + u->ly[l] + (uint32_t)PX_MUL16(sy, b->ys), b->ys, w, sh, mv[l][0] & 3, mv[l][1] & 3,
						      8, pred[k]);
					else
						px_mc_p(arena + u->lc[l] + (uint32_t)PX_MUL16(sy, b->cs), b->cs, w, sh, mv[l][0] & 7, mv[l][1] & 7, 4,
						        pred[k], 2, (int)b->cpl, (STRIP / 2) * PX_PS);
					k++;
				}
				if (c == 0)
					px_wpred(WY(u->x, u->y + sy), WYS, pred[0], pred[1], w, sh, &wp[0]);
				else
					for (int k = 0; k < 2; k++)
						px_wpred(WC(k, u->x >> 1, (u->y >> 1) + sy), WCS, pred[0] + k * (STRIP / 2) * PX_PS,
						         pred[1] + k * (STRIP / 2) * PX_PS, w, sh, &wp[k]);
			}
		}
		res.pus++;
		res.bi_pus += (uint32_t)bi;
		res.ticks_inter += t0 - TICKS();
		/* done with it; a batch's boxes go with its last prediction unit */
		pq_tail++;
		while (gq_tail != gq_head && bat[gq_tail % GQN].pq_end <= pq_tail) {
			ar_tail = bat[gq_tail % GQN].ar_end;
			bq_tail = bat[gq_tail % GQN].bq_end;
			gq_tail++;
		}
	}
	return 0;
}

/* PCM samples into the window */
static int read_pcm(void)
{
	const int s = cu.size;

	for (int c = 0; c < 3; c++) {
		const int n = c ? s >> 1 : s;
		const int xr = c ? cu.xr >> 1 : cu.xr, yr = c ? cu.yr >> 1 : cu.yr;

		for (int j = 0; j < n; j++) {
			uint8_t *d = c ? WC(c - 1, xr, yr + j) : WY(xr, yr + j);

			if (rec_need(rpos, (uint32_t)n))
				return RFAIL("CTB %d: record ends in PCM samples", ctb_addr);
			for (int i = 0; i < n; i++)
				d[i] = (uint8_t)rb(rpos + (uint32_t)i);
			rpos += (uint32_t)n;
		}
	}
	return 0;
}

/* bit log2CbSize - 3 of cu_ok[b0]: a coding unit record's first byte b0 is one a coding unit of that size may have with
   the job's flags (cu_ok_make: the checks of b0 against the size and the SPS / PPS, read_cu leaves only those of the
   position, QpY and the slice to itself) */
static uint8_t cu_ok[256];

static __attribute__((noinline)) void cu_ok_make(void)
{
	/* (made again only when the job's flags it depends on differ from the last job's) */
	static uint8_t last[12] = { 0xFF };
	const uint8_t now[12] = { job.log2_min_cb, job.log2_min_tb, job.log2_max_tb, job.pcm, job.log2_min_pcm,
	                          job.log2_max_pcm, job.amp, job.transquant_bypass, 0, 0, 0, 0 };

	if (!memcmp(last, now, sizeof(now)))
		return;
	memcpy(last, now, sizeof(now));
	for (int b0 = 0; b0 < 256; b0++) {
		const int pred = b0 >> 6, part = (b0 >> 3) & 7, bypass = (b0 >> 2) & 1, pcm = (b0 >> 1) & 1, tree = b0 & 1;
		unsigned v = 0;

		for (int l = 3; l <= 6; l++) {
			const int bad = (pred > HEVC_PRED_SKIP) | (l < job.log2_min_cb) | (bypass & (job.transquant_bypass == 0)) |
			                (pcm & ((pred != HEVC_PRED_INTRA) | (part != HEVC_PART_2Nx2N) | (job.pcm == 0) |
			                        (l < job.log2_min_pcm) | (l > job.log2_max_pcm) | (l > 5) | tree)) |
			                ((pred == HEVC_PRED_INTRA) & (pcm == 0) &
			                 ((tree == 0) | ((part != HEVC_PART_2Nx2N) & (part != HEVC_PART_NxN)) |
			                  ((part == HEVC_PART_NxN) & ((l != job.log2_min_cb) | (l <= job.log2_min_tb))))) |
			                ((pred == HEVC_PRED_INTER) &
			                 (((part == HEVC_PART_NxN) & ((l != job.log2_min_cb) | (l == 3))) |
			                  ((part >= HEVC_PART_2NxnU) & ((job.amp == 0) | (l == job.log2_min_cb))))) |
			                ((pred == HEVC_PRED_SKIP) & ((part != HEVC_PART_2Nx2N) | tree));

			v |= (unsigned)!bad << (l - 3);
		}
		cu_ok[b0] = (uint8_t)v;
	}
}

static int read_cu(unsigned *z_end, unsigned *units, int left)
{
	unsigned b0, b1, z;
	int r, nofilt, intra;

	plan_catch_up(left);
	rec_keep(rpos);
	if (any_inter)
		plan_more();
	if (rec_need(rpos, 3))
		return RFAIL("CTB %d: record ends in a coding unit", ctb_addr);
	b0 = rb(rpos);
	b1 = rb(rpos + 1);
	cu.qp = (int)rb(rpos + 2);
	rpos += 3;
	cu.pred = (int)(b0 >> 6);
	cu.part = (int)((b0 >> 3) & 7);
	cu.bypass = (int)((b0 >> 2) & 1);
	cu.pcm = (int)((b0 >> 1) & 1);
	cu.xr = (int)(b1 >> 5) * 8;
	cu.yr = (int)((b1 >> 2) & 7) * 8;
	cu.log2 = (int)(b1 & 3) + 3;
	cu.size = 1 << cu.log2;
	z = spread4((unsigned)cu.xr >> 3) | spread4((unsigned)cu.yr >> 3) << 1;
	/* (bitwise: one branch; every operand 0 / 1 or a mask tested for nonzero; b0 against the size: cu_ok) */
	if ((((cu_ok[b0] >> (cu.log2 - 3)) & 1) == 0) | (cu.log2 > LS2) | ((cu.xr | cu.yr) & (cu.size - 1)) |
	    (cu.xr + cu.size > S) | (cu.yr + cu.size > S) | (x0 + cu.xr + cu.size > W) | (y0 + cu.yr + cu.size > H) |
	    (z < *z_end) | (cu.qp > 51) | ((cu.pred != HEVC_PRED_INTRA) & (csl->type == HEVC_SLICE_I)))
		return RFAIL("CTB %d: coding unit at (%d,%d) size %d: header 0x%x 0x%x", ctb_addr, x0 + cu.xr, y0 + cu.yr,
		             cu.size, b0, b1);
	*z_end = z + (1u << (2 * cu.log2 - 6));    /* ((size / 8)^2) */
	*units += 1u << (2 * cu.log2 - 6);
	cu.qpc[0] = px_qpc_v[cu.qp + csl->cb_qp_offset + 12];
	cu.qpc[1] = px_qpc_v[cu.qp + csl->cr_qp_offset + 12];
	/* the 4x4 maps */
	nofilt = cu.bypass | (cu.pcm & (job.pcm_loop_filter_disabled != 0));
	intra = cu.pred == HEVC_PRED_INTRA;
	HC(0, 0)->nofilt |= (uint8_t)nofilt;
	{
		/* (the CU's columns of its rows: a lane mask, the rows merged) */
		const int a = cu.xr >> 2, n = cu.size >> 2;
		const qb m = spu_and(spu_cmpgt(spu_splats((unsigned char)(a + n)), px_iota),
		                     spu_cmpgt((qb)spu_add((qhu)px_iota, spu_splats((unsigned short)0x0101)), spu_splats((unsigned char)a)));
		const qb vq = spu_splats((unsigned char)cu.qp);
		const qb vf = spu_splats((unsigned char)((nofilt ? HEVC_PFL_NOFILT : 0) | (intra ? HEVC_PFL_INTRA : 0)));
		qb *pq = (qb *)&fm_qp[FMI(0, cu.yr >> 2)], *pf = (qb *)&fm_fl[FMI(0, cu.yr >> 2)];

		/* (two rows a turn: n is even) */
		for (int j = 0; j < n; j += 2) {
			const qb q0 = pq[j * (FMS / 16)], q1 = pq[(j + 1) * (FMS / 16)];
			const qb f0 = pf[j * (FMS / 16)], f1 = pf[(j + 1) * (FMS / 16)];

			pq[j * (FMS / 16)] = spu_sel(q0, vq, m);
			pq[(j + 1) * (FMS / 16)] = spu_sel(q1, vq, m);
			pf[j * (FMS / 16)] = spu_sel(f0, vf, m);
			pf[(j + 1) * (FMS / 16)] = spu_sel(f1, vf, m);
		}
	}
	res.cus++;
	if (cu.pcm) {
		res.pcm_cus++;
		return read_pcm();
	}
	if (intra) {
		const int n = cu.part == HEVC_PART_NxN ? 4 : 1;

		if (rec_need(rpos, (uint32_t)n + 1))
			return RFAIL("CTB %d: record ends in a coding unit", ctb_addr);
		for (int i = 0; i < n; i++)
			if ((cu.mode_y[i] = (uint8_t)rb(rpos++)) > 34)
				return RFAIL("CTB %d: IntraPredModeY %d", ctb_addr, cu.mode_y[i]);
		if ((cu.mode_c = (uint8_t)rb(rpos++)) > 34)
			return RFAIL("CTB %d: IntraPredModeC %d", ctb_addr, cu.mode_c);
		return read_tus();
	}
	if ((r = read_pus()))
		return r;
	if (b0 & 1)
		return read_tus();
	return 0;
}

/* the CTU record of CTB (cx, cy) */
static __attribute__((noinline)) int read_ctu(void)
{
	unsigned slice, n_cu, z_end = 0, units = 0, need;
	int r;

	plan_catch_up(0);
	rec_keep(rpos);
	if (rec_need(rpos, HEVC_REC_CTU_HDR))
		return RFAIL("CTU record %d missing or truncated", ctb_addr);
	slice = rb(rpos + 1);
	n_cu = rb(rpos + 4);
	if (rb(rpos) != HEVC_REC_CTU || (int)ru16(rpos + 2) != ctb_addr || rb(rpos + 5) || slice >= job.nslices ||
	    (int)slice < cur_slice || n_cu < 1 || n_cu > (unsigned)(N4 / 2) * (unsigned)(N4 / 2))
		return RFAIL("CTU record %d: marker 0x%x, address %u, slice %u, %u coding units", ctb_addr, rb(rpos),
		             ru16(rpos + 2), slice, n_cu);
	cur_slice = (int)slice;
	csl = &slc[slice];
	if ((uint32_t)ctb_addr < csl->slice_addr_rs)
		return RFAIL("CTB %d before SliceAddrRs %u of its slice", ctb_addr, csl->slice_addr_rs);
	{
		/* intra prediction's neighbouring CTBs: in the picture and in the slice (no tiles); 4x4 rows below the CTB's
		   top inside the CTB and the picture, 4x4 columns from its left inside the picture */
		const int sa = (int)csl->slice_addr_rs;

		ia_left = cx > 0 && ctb_addr - 1 >= sa;
		ia_up = cy > 0 && ctb_addr - WCTB >= sa;
		ia_upleft = cx > 0 && cy > 0 && ctb_addr - WCTB - 1 >= sa;
		ia_upright = cx + 1 < WCTB && cy > 0 && ctb_addr - WCTB + 1 >= sa;
		ia_rows = (H - y0) >> 2 < N4 ? (H - y0) >> 2 : N4;
		ia_cols = (W - x0) >> 2 < 255 ? (W - x0) >> 2 : 255;
	}
	*(qb *)HC(0, 0)->sao = rq16(rpos + 6, 16);
	HC(0, 0)->sao[16] = (uint8_t)rb(rpos + 22);
	HC(0, 0)->sao[17] = (uint8_t)rb(rpos + 23);
	HC(0, 0)->slice = (uint8_t)slice;
	HC(0, 0)->nofilt = 0;
	rpos += HEVC_REC_CTU_HDR;
	for (unsigned i = 0; i < n_cu; i++)
		if ((r = read_cu(&z_end, &units, (int)(n_cu - i))))
			return r;
	{
		const int w = W - x0 < S ? W - x0 : S, h = H - y0 < S ? H - y0 : S;

		need = (unsigned)(w >> 3) * (unsigned)(h >> 3);
	}
	if (units != need)
		return RFAIL("CTB %d: coding units cover %u of %u 8x8 blocks", ctb_addr, units, need);
	/* the BS map (hevc_rec.h: 2-bit values, 4 a byte, the first in bits 7..6): the vertical edges' into the rows of
	   fm_bv (edge column e's 4x4 rows from bsv_pat), the horizontal edges' into the even rows of fm_bh (the odd rows
	   0); a value 3 is an error */
	{
		const uint32_t nb = (uint32_t)hevc_rec_bs_bytes(LS2);   /* 4, 16 or 64 */
		const qb k55 = spu_splats((unsigned char)0x55), z = spu_splats((unsigned char)0);
		qb b[4], three;

		if (rec_need(rpos, nb))
			return RFAIL("CTB %d: record ends in the BS map", ctb_addr);
		b[0] = rq16(rpos, nb < 16 ? nb : 16);
		b[1] = b[2] = b[3] = b[0];
		if (nb == 64) {
			b[1] = rq16(rpos + 16, 16);
			b[2] = rq16(rpos + 32, 16);
			b[3] = rq16(rpos + 48, 16);
		}
		three = spu_and(spu_and(b[0], (qb)spu_rlmask((qhu)b[0], -1)), k55);
		for (int k = 1; k < 4; k++)
			three = spu_or(three, spu_and(spu_and(b[k], (qb)spu_rlmask((qhu)b[k], -1)), k55));
		if (nb < 16)
			three = spu_and(three, bs_live);
		if (dbk_any(three))
			return RFAIL("CTB %d: BS 3", ctb_addr);
		for (int j = 0; j < N4; j += 4) {
			const qb g = spu_shuffle(b[0], b[1], bsv_pat[j >> 2]);
			const qhu m = spu_splats((unsigned short)0x0300);

			*(qhu *)&fm_bv[FMI(0, j)] = spu_and(spu_rlmask((qhu)g, -6), m);
			*(qhu *)&fm_bv[FMI(0, j + 1)] = spu_and(spu_rlmask((qhu)g, -4), m);
			*(qhu *)&fm_bv[FMI(0, j + 2)] = spu_and(spu_rlmask((qhu)g, -2), m);
			*(qhu *)&fm_bv[FMI(0, j + 3)] = spu_and((qhu)g, m);
		}
		{
			static const qb hm = { 0x80, 0x20, 0x08, 0x02, 0x80, 0x20, 0x08, 0x02, 0x80, 0x20, 0x08, 0x02, 0x80, 0x20, 0x08, 0x02 };
			static const qb base = { 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3 };
			const qb lm = (qb)spu_rlmask((qhu)hm, -1), k1 = spu_splats((unsigned char)1), k2 = spu_splats((unsigned char)2);
			const int off = nb == 64 ? 0 : (int)nb / 2, step = N4 / 4;

			for (int e = 0; e < S / 8; e++) {
				const qb g = spu_shuffle(b[2], b[3], DBK_ADDB(base, off + e * step));

				*(qb *)&fm_bh[FMI(0, 2 * e)] = spu_or(spu_and(spu_cmpeq(spu_and(g, hm), hm), k2),
				                                     spu_and(spu_cmpeq(spu_and(g, lm), lm), k1));
				*(qb *)&fm_bh[FMI(0, 2 * e + 1)] = z;
			}
		}
		rpos += nb;
	}
	res.ctbs++;
	return 0;
}

/* ---- deblocking of the region [x0 - 4, x0 + S - 4) x [y0 - 4, y0 + S - 4) (chroma - 2) --------------------------- */
/* (px_dbk.h: 8 lines a turn; the per-segment parameters as vectors of 16 from the 4x4 maps) */
static const qb dbk_sh1 = { 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30 };  /* column c4 - 1 */

/* the luma vertical edges' parameters of 4x4 row r4, columns 0 .. 15: tC 0 outside the rows [lo, hi) */
static inline void dbk_vrow(int r4, int lo, int hi, qb *beta, qb *tc, qb *fl)
{
	const int i = FMI(0, r4);
	const qb qq = *(const qb *)&fm_qp[i], fq = *(const qb *)&fm_fl[i];
	const qb qp = spu_shuffle(*(const qb *)&fm_qp[i - 16], qq, dbk_sh1);
	const qb fp = spu_shuffle(*(const qb *)&fm_fl[i - 16], fq, dbk_sh1);
	const hevc_pslice *sl = &slc[HC(r4 < 0 ? -1 : 0, 0)->slice];

	dbk_par16(qq, qp, *(const qb *)&fm_bv[i], fq, fp, sl->beta_offset_div2, sl->tc_offset_div2, beta, tc, fl);
	if (4 * r4 < lo || 4 * r4 >= hi)
		*tc = spu_splats((unsigned char)0);
}

/* the chroma vertical edges' tC (Cb, Cr) of 4x4 row r4 (its luma BS and QpY), columns 0 .. 15 */
static inline void dbk_vrowc(int r4, qb *tcb, qb *tcr)
{
	const int i = FMI(0, r4);
	const qb qq = *(const qb *)&fm_qp[i];
	const qb qpl = spu_avg(qq, spu_shuffle(*(const qb *)&fm_qp[i - 16], qq, dbk_sh1));
	const qb bs = *(const qb *)&fm_bv[i];
	const int to = slc[HC(r4 < 0 ? -1 : 0, 0)->slice].tc_offset_div2;

	*tcb = dbk_tcc16(qpl, bs, job.pps_cb_qp_offset, to);
	*tcr = dbk_tcc16(qpl, bs, job.pps_cr_qp_offset, to);
}

/* the no-filter flags of 4x4 row r4 for vertical edges: bit 0 the block, bit 1 the one to its left */
static inline qb dbk_vflags(int r4)
{
	const int i = FMI(0, r4);
	const qb k1 = spu_splats((unsigned char)1), fq = *(const qb *)&fm_fl[i];

	return spu_or(spu_and(fq, k1), (qb)spu_sl((qhu)spu_and(spu_shuffle(*(const qb *)&fm_fl[i - 16], fq, dbk_sh1), k1), 1));
}

/* lanes x .. x + 7 inside [lo, hi) (halfword masks) */
static inline qhu dbk_lanes(int x, int lo, int hi)
{
	const qh l = spu_add((qh)spu_shuffle(px_iota, px_iota, px_lo8), spu_splats((short)x));

	return spu_and(spu_cmpgt(l, spu_splats((short)(lo - 1))), spu_cmpgt(spu_splats((short)hi), l));
}

static __attribute__((noinline)) void deblock(void)
{
	/* the region (CTB-relative): luma rows [ry0, ry1), columns [rx0, rx1); chroma [ryc0, ryc1), [rxc0, rxc1) */
	const int ry0 = cy ? -4 : 0, ry1 = last_row ? H - y0 : S - 4;
	const int rx0 = cx ? -4 : 0, rx1 = last_col ? W - x0 : S - 4;
	const int ryc0 = cy ? -2 : 0, ryc1 = last_row ? HCH - yc0 : S / 2 - 2;
	const int rxc0 = cx ? -2 : 0, rxc1 = last_col ? WCH - xc0 : S / 2 - 2;
	/* the edges inside the picture (not its left / top edge): luma x0 + 8 e, chroma xc0 + 8 e; rows the same */
	const int nev = (W - x0 < S ? W - x0 : S) >> 3, ncv = ((WCH - xc0 < S / 2 ? WCH - xc0 : S / 2) + 7) >> 3;
	const int neh = (H - y0 < S ? H - y0 : S) >> 3, nch = ((HCH - yc0 < S / 2 ? HCH - yc0 : S / 2) + 7) >> 3;
	const int e0 = cx ? 0 : 1, f0 = cy ? 0 : 1;
	const uint32_t t0 = TICKS();

	/* luma vertical edges: rows ya .. ya + 7 (two segments; the last turn of a CTB at the picture's bottom moved up
	   into the window, its first segment done already) */
	for (int ya = -4; ya < ry1; ya += 8) {
		const int yb = ya + 7 <= S ? ya : S - 8, lo = ya > ry0 ? ya : ry0;
		qb beta[2], tc[2], fl[2];

		uint32_t live;

		dbk_vrow(yb / 4, lo, ry1, &beta[0], &tc[0], &fl[0]);
		dbk_vrow(yb / 4 + 1, lo, ry1, &beta[1], &tc[1], &fl[1]);
		/* the edges with a segment to filter: bit 15 - c4 of the gathered lanes, edge e at c4 = 2 e (one branch an
		   edge filtered, none an edge left) */
		live = spu_extract(spu_gather(spu_cmpgt(spu_or(tc[0], tc[1]), spu_splats((unsigned char)0))), 0) & 0xAAAAu &
		       ((1u << (16 - 2 * e0)) - 1) & ~((1u << (16 - 2 * nev)) - 1);
		while (live) {
			const int e = (__builtin_clz(live) - 16) >> 1;
			const qb pat = dbk_patv(2 * e), t8 = spu_shuffle(tc[0], tc[1], pat);

			live &= ~(0x8000u >> (2 * e));
			{
				uint8_t *b = WY(8 * e - 4, yb);
				const dbk_vpat *pt = &dbk_vp[(e & 1) ^ 1];
				const qhu f8 = (qhu)spu_shuffle(fl[0], fl[1], pat);
				qh v[8];
				qb q[16];

				dbk_vload(b, WYS, pt, v, q);
				if (dbk_luma8(v, (qh)spu_shuffle(beta[0], beta[1], pat), (qh)t8,
				              spu_cmpeq(spu_and(f8, (unsigned short)2), (unsigned short)2),
				              spu_cmpeq(spu_and(f8, (unsigned short)1), (unsigned short)1)))
					dbk_vstore(b, WYS, pt, v, q);
			}
		}
	}
	/* chroma vertical edges (8x8 chroma grid, luma BS 2): chroma rows ya .. ya + 7, two segments (luma 4x4 rows
	   ya / 2, ya / 2 + 2; the lines' flags those of rows ya / 2 .. ya / 2 + 3) */
	if (ncv > e0)
		for (int ya = -4; ya < ryc1; ya += 8) {
			const int yb = ya + 7 <= S / 2 ? ya : S / 2 - 8, lo = ya > ryc0 ? ya : ryc0;
			const qhu rows = dbk_lanes(yb, lo, ryc1);
			qb tcb[2], tcr[2], fl[4];

			uint32_t live;

			dbk_vrowc(yb / 2, &tcb[0], &tcr[0]);
			dbk_vrowc(yb / 2 + 2, &tcb[1], &tcr[1]);
			/* the edges (4x4 column 4 e: bit 15 - 4 e) with a segment of either plane to filter */
			live = spu_extract(spu_gather(spu_cmpgt(spu_or(spu_or(tcb[0], tcb[1]), spu_or(tcr[0], tcr[1])),
			                                        spu_splats((unsigned char)0))), 0) & 0x8888u &
			       ((1u << (16 - 4 * e0)) - 1) & ~((1u << (16 - 4 * ncv)) - 1);
			if (!live)
				continue;
			for (int k = 0; k < 4; k++)
				fl[k] = dbk_vflags(yb / 2 + k);
			while (live) {
				const int e = (__builtin_clz(live) - 16) >> 2;
				const qb pat = dbk_patv(4 * e);
				const qb f = spu_sel(spu_shuffle(fl[0], fl[1], dbk_pat4a(4 * e)), spu_shuffle(fl[2], fl[3], dbk_pat4b(4 * e)),
				                     dbk_hi8);
				const qhu nop = spu_cmpeq(spu_and((qhu)f, (unsigned short)2), (unsigned short)2);
				const qhu noq = spu_cmpeq(spu_and((qhu)f, (unsigned short)1), (unsigned short)1);

				const qb tb8 = spu_and(spu_shuffle(tcb[0], tcb[1], pat), (qb)rows);
				const qb tr8 = spu_and(spu_shuffle(tcr[0], tcr[1], pat), (qb)rows);

				live &= ~(0x8000u >> (4 * e));
				for (int c = 0; c < 2; c++) {
					const qb t8 = c ? tr8 : tb8;

					if (dbk_any(t8)) {
						uint8_t *b = WC(c, 8 * e - 4, yb);
						const dbk_vpat *pt = &dbk_vp[(e & 1) ^ 1];
						qh v[8];
						qb q[16];

						dbk_vload(b, WCS, pt, v, q);
						dbk_chroma8(v, (qh)t8, nop, noq);
						dbk_vstore(b, WCS, pt, v, q);
					}
				}
			}
		}
	/* luma horizontal edges: columns xs .. xs + 7 (two segments) of the edge rows; the parameters of 4x4 columns
	   -16 .. 15 (the region's columns: tC 0 outside) */
	if (neh > f0) {
		const qb lanes0 = (qb)spu_add((qhu)px_iota, spu_splats((unsigned short)0x1010));
		const qb cm0 = spu_and(spu_cmpgt(px_iota, spu_splats((unsigned char)((rx0 >> 2) + 15))),
		                       spu_cmpgt(spu_splats((unsigned char)((rx1 >> 2) + 16)), px_iota));
		const qb cm1 = spu_and(spu_cmpgt(lanes0, spu_splats((unsigned char)((rx0 >> 2) + 15))),
		                       spu_cmpgt(spu_splats((unsigned char)((rx1 >> 2) + 16)), lanes0));

		for (int e = f0; e < neh; e++) {
			const int i = FMI(-16, 2 * e), ip = FMI(-16, 2 * e - 1);
			qb beta[2], tc[2], fl[2];

			for (int k = 0; k < 2; k++) {
				const hevc_pslice *sl = &slc[HC(0, k - 1)->slice];

				dbk_par16(*(const qb *)&fm_qp[i + 16 * k], *(const qb *)&fm_qp[ip + 16 * k], *(const qb *)&fm_bh[i + 16 * k],
				          *(const qb *)&fm_fl[i + 16 * k], *(const qb *)&fm_fl[ip + 16 * k], sl->beta_offset_div2,
				          sl->tc_offset_div2, &beta[k], &tc[k], &fl[k]);
			}
			uint32_t live;

			tc[0] = spu_and(tc[0], cm0);
			tc[1] = spu_and(tc[1], cm1);
			/* the halves (4x4 columns 2 p - 16, 2 p - 15: lanes L, L + 1 of the 32) with a segment to filter: bit 31 - L */
			{
				const qb z = spu_splats((unsigned char)0);
				const uint32_t m = spu_extract(spu_gather(spu_cmpgt(tc[0], z)), 0) << 16 |
				                   spu_extract(spu_gather(spu_cmpgt(tc[1], z)), 0);

				live = (m | m << 1) & 0xAAAAAAAAu;
			}
			while (live) {
				const int L = __builtin_clz(live), xs = 4 * (L - 16);
				const qb pat = dbk_path(xs >> 2), t8 = spu_shuffle(tc[0], tc[1], pat);

				live &= ~(0x80000000u >> L);
				{
					uint8_t *b = WY(xs, 8 * e - 4);
					const qhu f8 = (qhu)spu_shuffle(fl[0], fl[1], pat);
					qh v[8];
					qb q[8];

					dbk_hload(b, WYS, 8, v, q);
					if (dbk_luma8(v, (qh)spu_shuffle(beta[0], beta[1], pat), (qh)t8,
					              spu_cmpeq(spu_and(f8, (unsigned short)2), (unsigned short)2),
					              spu_cmpeq(spu_and(f8, (unsigned short)1), (unsigned short)1)))
						dbk_hstore(b, WYS, 1, 7, v, q);
				}
			}
		}
	}
	/* chroma horizontal edges: chroma columns xs .. xs + 7 (two segments: luma 4x4 columns xs / 2, xs / 2 + 2; the
	   columns' flags those of xs / 2 .. xs / 2 + 3) */
	for (int e = f0; e < nch; e++) {
		const int i = FMI(-16, 4 * e), ip = FMI(-16, 4 * e - 1);
		const qb k1 = spu_splats((unsigned char)1);
		qb tcb[2], tcr[2], fl[2];

		for (int k = 0; k < 2; k++) {
			const qb qpl = spu_avg(*(const qb *)&fm_qp[i + 16 * k], *(const qb *)&fm_qp[ip + 16 * k]);
			const qb bs = *(const qb *)&fm_bh[i + 16 * k];
			const int to = slc[HC(0, k - 1)->slice].tc_offset_div2;

			tcb[k] = dbk_tcc16(qpl, bs, job.pps_cb_qp_offset, to);
			tcr[k] = dbk_tcc16(qpl, bs, job.pps_cr_qp_offset, to);
			fl[k] = spu_or(spu_and(*(const qb *)&fm_fl[i + 16 * k], k1),
			               (qb)spu_sl((qhu)spu_and(*(const qb *)&fm_fl[ip + 16 * k], k1), 1));
		}
		for (int xs = -8; xs < rxc1; xs += 8) {
			const qb pat = dbk_patc(xs >> 1);
			const qhu cols = dbk_lanes(xs, rxc0, rxc1);
			const qb tb = spu_and(spu_shuffle(tcb[0], tcb[1], pat), (qb)cols);
			const qb tr = spu_and(spu_shuffle(tcr[0], tcr[1], pat), (qb)cols);

			/* (one branch for both planes: in most pictures neither is filtered) */
			if (dbk_any(spu_or(tb, tr))) {
				const qhu f = (qhu)spu_shuffle(fl[0], fl[1], dbk_path4(xs >> 1));
				const qhu nop = spu_cmpeq(spu_and(f, (unsigned short)2), (unsigned short)2);
				const qhu noq = spu_cmpeq(spu_and(f, (unsigned short)1), (unsigned short)1);

				for (int c = 0; c < 2; c++) {
					const qb t8 = c ? tr : tb;

					if (dbk_any(t8)) {
						uint8_t *b = WC(c, xs, 8 * e - 2);
						qh v[8];
						qb q[8];

						dbk_hload(b, WCS, 4, v + 2, q + 2);
						dbk_chroma8(v, (qh)t8, nop, noq);
						dbk_hstore(b, WCS, 1, 3, v + 2, q + 2);
					}
				}
			}
		}
	}
	res.ticks_dbk += t0 - TICKS();
}

/* ---- SAO of the region and its write-back ------------------------------------------------------------------------ */

/* may SAO's edge classification of a sample of the history CTB a use a sample of the history CTB b? (8.7.3.2) */
static int sao_cross(int ar, int ac, int br, int bc)
{
	const cinfo *a = HC(ar, ac), *b = HC(br, bc);
	const hevc_pslice *sa = &slc[a->slice], *sb = &slc[b->slice];
	const int aa = (cy + ar) * WCTB + cx + ac, ba = (cy + br) * WCTB + cx + bc;

	if (sa->slice_addr_rs == sb->slice_addr_rs)
		return 1;
	return (ba > aa ? sb : sa)->lf_across != 0;
}

/* component k (0 Y, 1 Cb, 2 Cr) of the region rows [r0, r1) x columns [a0, a1) (picture coordinates in the plane's
   samples) into out (row stride os, row 0 = r0, column 0 = a0): CTB by CTB (the region spans the CTB rows cy - 1, cy
   and up to 5 CTB columns), then the samples of pcm / transquant bypass coding units their deblocked values */
static void sao_comp(int k, int r0, int r1, int a0, int a1, uint8_t *out, int os)
{
	static const uint8_t none[16] __attribute__((aligned(16)));
	const int sub = k ? 1 : 0, l2 = LS2 - sub, pw = k ? WCH : W, ph = k ? HCH : H;
	const int px0 = k ? xc0 : x0, py0 = k ? yc0 : y0;
	sao_io io;

	io.w = k ? win_c[k - 1] : win_y;
	io.ws = k ? WCS : WYS;
	io.wx = px0 - WX;
	io.wy = py0 - (k ? WCY : WYY);
	io.o = out;
	io.os = os;
	io.ox = a0;
	io.oy = r0;
	io.pw = pw;
	io.ph = ph;
	for (int cr = r0 >> l2; cr <= (r1 - 1) >> l2; cr++) {
		const int ry0 = r0 > cr << l2 ? r0 : cr << l2, ry1 = r1 < (cr + 1) << l2 ? r1 : (cr + 1) << l2;
		const int dr = cr - cy;

		for (int cc = a0 >> l2; cc <= (a1 - 1) >> l2; cc++) {
			const int rx0 = a0 > cc << l2 ? a0 : cc << l2, rx1 = a1 < (cc + 1) << l2 ? a1 : (cc + 1) << l2;
			const int dc = cc - cx;
			const cinfo *ci = HC(dr, dc);
			const hevc_pslice *sl = &slc[ci->slice];
			const uint8_t *sao = job.sao && ((sl->sao >> sub) & 1) ? &ci->sao[6 * k] : none;
			const int bx0 = cc << l2, by0 = cr << l2;
			const int bx1 = (cc + 1) << l2 < pw ? (cc + 1) << l2 : pw, by1 = (cr + 1) << l2 < ph ? (cr + 1) << l2 : ph;
			uint8_t ok[3][3];
			int fix = (bx0 == 0) | (by0 == 0) | (bx1 == pw) | (by1 == ph), slices = 0;

			if (__builtin_expect((sao[0] == 2) & (job.nslices > 1), 0))
				for (int y = -1; y <= 1; y++)
					for (int x = -1; x <= 1; x++) {
						/* (the CTBs to the right of and below the current one: never read for samples SAO uses) */
						const int in = cr + y >= 0 && cc + x >= 0 && dr + y <= 0 && dc + x <= 0 && dc + x >= -4 &&
						               (dr + y < 0 || dc + x <= 0);

						ok[y + 1][x + 1] = (uint8_t)(x == 0 && y == 0 ? 1 : in ? sao_cross(dr, dc, dr + y, dc + x) : 0);
						slices |= !ok[y + 1][x + 1] && in;
					}
			/* (one slice: every neighbour inside the picture may be used - only the picture's border is fixed, by
			   rows and columns) */
			sao_rect(&io, rx0, rx1, ry0, ry1, sao, (const uint8_t (*)[3])ok, bx0, by0, bx1, by1, fix | slices, slices);
			if (__builtin_expect((ci->nofilt != 0) & (sao[0] != 0), 0)) {
				/* the samples of pcm / bypass coding units (4x4 luma, 2x2 chroma blocks): their deblocked values */
				for (int y = ry0; y < ry1; y++)
					for (int x = rx0; x < rx1; x++)
						if (fm_fl[FMI(((x << sub) - x0) >> 2, ((y << sub) - y0) >> 2)] & HEVC_PFL_NOFILT)
							out[(y - r0) * os + x - a0] = io.w[(y - io.wy) * io.ws + x - io.wx];
			}
		}
	}
}

static __attribute__((noinline)) void sao_out(void)
{
	const int ay0 = cy ? y0 - 5 : 0, ay1 = last_row ? H : y0 + S - 5;
	const int ax0 = cx ? x0 - 16 : 0, ax1 = last_col ? W : x0 + S - 16;
	const int ayc0 = cy ? yc0 - 3 : 0, ayc1 = last_row ? HCH : yc0 + S / 2 - 3;
	const int axc0 = cb_col(cx), axc1 = last_col ? WCH : cb_col(cx + 1);
	/* the rows go out at 16-aligned widths: the last CTB column's to the plane's width rounded up */
	const int wy = (last_col ? ((W + 15) & ~15) : ax1) - ax0, wc = (last_col ? ((WCH + 15) & ~15) : axc1) - axc0;
	int n = 0;
	uint32_t bytes = 0;
	const uint32_t t0 = TICKS();

	if (out_busy) {
		const uint32_t t1 = TICKS();

		wait_tags(1u << TAG_OUT);
		res.ticks_wait_out += t1 - TICKS();
		out_busy = 0;
	}
	if (wy > 0 && ay1 > ay0) {
		sao_comp(0, ay0, ay1, ax0, ax1, out_y, wy);
		le_rows(&out_list[n], ay1 - ay0, (uint32_t)wy, job.cur[0].ea + ((uint32_t)ay0 * job.cur[0].stride + (uint32_t)ax0),
		        job.cur[0].stride);
		n += ay1 - ay0;
		bytes += (uint32_t)(wy * (ay1 - ay0));
	}
	if (wc > 0 && ayc1 > ayc0)
		for (int c = 0; c < 2; c++) {
			sao_comp(1 + c, ayc0, ayc1, axc0, axc1, out_c[c], wc);
			le_rows(&out_list[n], ayc1 - ayc0, (uint32_t)wc,
			        job.cur[1 + c].ea + ((uint32_t)ayc0 * job.cur[1 + c].stride + (uint32_t)axc0), job.cur[1 + c].stride);
			n += ayc1 - ayc0;
			bytes += (uint32_t)(wc * (ayc1 - ayc0));
		}
	res.ticks_sao += t0 - TICKS();
	if (n && !(job.flags & HEVC_PJOB_NO_OUT)) {
		/* the rows of luma, then of Cb, then of Cr: out_y and out_c must be one after the other for one list */
		int k = 0;

		if (wy > 0 && ay1 > ay0) {
			mfc_putl(out_y, job.cur[0].ea, &out_list[k], (uint32_t)(ay1 - ay0) * sizeof(mfc_list_element_t), TAG_OUT, 0,
			         0);
			k += ay1 - ay0;
			res.dma_puts++;
		}
		if (wc > 0 && ayc1 > ayc0)
			for (int c = 0; c < 2; c++) {
				mfc_putl(out_c[c], job.cur[1 + c].ea, &out_list[k], (uint32_t)(ayc1 - ayc0) * sizeof(mfc_list_element_t),
				         TAG_OUT, 0, 0);
				k += ayc1 - ayc0;
				res.dma_puts++;
			}
		res.put_bytes += bytes;
		res.list_elems += (uint32_t)n;
		out_busy = 1;
	}
}

/* ---- moving one CTB to the right --------------------------------------------------------------------------------- */
/* 32 bytes from s to the aligned d (s > d: both quadwords read before the stores) */
static inline void mv32(uint8_t *d, const uint8_t *s)
{
	const qb a = px_ldu(s), b = px_ldu(s + 16);

	((qb *)d)[0] = a;
	((qb *)d)[1] = b;
}

static __attribute__((noinline)) void shift_left(void)
{
	/* (the rows' starts are aligned: quadword copies, the sources at S, S / 2, N4 bytes on - aligned too but for
	   chroma at CTB 16 and the maps below CTB 64; five rows a turn) */
	/* (five rows' quadwords loaded before their stores: a store of bytes may change anything for the compiler; a row's
	   source and destination overlap at CTB 16 - each row's loads come before its stores) */
	for (int r = 0; r < WYR; r += 5) {
		qb v[10];

		_Pragma("GCC unroll 5")
		for (int k = 0; k < 5; k++) {
			const qb *s = (const qb *)(win_y + (r + k) * WYS + S);

			v[2 * k] = s[0];
			v[2 * k + 1] = s[1];
		}
		_Pragma("GCC unroll 5")
		for (int k = 0; k < 5; k++) {
			qb *d = (qb *)(win_y + (r + k) * WYS);

			d[0] = v[2 * k];
			d[1] = v[2 * k + 1];
		}
	}
	if (S >= 32)
		for (int c = 0; c < 2; c++)
			for (int r = 0; r < WCR; r += 4) {
				qb v[8];

				_Pragma("GCC unroll 4")
				for (int k = 0; k < 4; k++) {
					const qb *s = (const qb *)(win_c[c] + (r + k) * WCS + S / 2);

					v[2 * k] = s[0];
					v[2 * k + 1] = s[1];
				}
				_Pragma("GCC unroll 4")
				for (int k = 0; k < 4; k++) {
					qb *d = (qb *)(win_c[c] + (r + k) * WCS);

					d[0] = v[2 * k];
					d[1] = v[2 * k + 1];
				}
			}
	else
		for (int c = 0; c < 2; c++)
			for (int r = 0; r < WCR; r++)
				mv32(win_c[c] + r * WCS, win_c[c] + r * WCS + S / 2);
	if (N4 == 16)
		/* (two rows a turn, the loads first; FMR is even) */
		for (int r = 0; r < FMR; r += 2) {
			const qb a0 = *(const qb *)&fm_qp[r * FMS + 16], b0 = *(const qb *)&fm_fl[r * FMS + 16];
			const qb c0 = *(const qb *)&fm_bv[r * FMS + 16], e0 = *(const qb *)&fm_bh[r * FMS + 16];
			const qb a1 = *(const qb *)&fm_qp[r * FMS + FMS + 16], b1 = *(const qb *)&fm_fl[r * FMS + FMS + 16];
			const qb c1 = *(const qb *)&fm_bv[r * FMS + FMS + 16], e1 = *(const qb *)&fm_bh[r * FMS + FMS + 16];

			*(qb *)&fm_qp[r * FMS] = a0;
			*(qb *)&fm_fl[r * FMS] = b0;
			*(qb *)&fm_bv[r * FMS] = c0;
			*(qb *)&fm_bh[r * FMS] = e0;
			*(qb *)&fm_qp[r * FMS + FMS] = a1;
			*(qb *)&fm_fl[r * FMS + FMS] = b1;
			*(qb *)&fm_bv[r * FMS + FMS] = c1;
			*(qb *)&fm_bh[r * FMS + FMS] = e1;
		}
	else
		for (int r = 0; r < FMR; r++) {
			*(qb *)&fm_qp[r * FMS] = px_ldu(&fm_qp[r * FMS + N4]);
			*(qb *)&fm_fl[r * FMS] = px_ldu(&fm_fl[r * FMS + N4]);
			*(qb *)&fm_bv[r * FMS] = px_ldu(&fm_bv[r * FMS + N4]);
			*(qb *)&fm_bh[r * FMS] = px_ldu(&fm_bh[r * FMS + N4]);
		}
	/* (the CTB info one to the left: each quadword read before any is written - h[i] takes h[i + 2]'s old value) */
	for (int r = 0; r < 2; r++) {
		qb *h = (qb *)&hist[r][0];
		qb v[8];

		_Pragma("GCC unroll 8")
		for (int i = 0; i < 8; i++)
			v[i] = h[i + 2];
		_Pragma("GCC unroll 8")
		for (int i = 0; i < 8; i++)
			h[i] = v[i];
	}
}

/* ---- progress ------------------------------------------------------------------------------------------------------ */
static hevc_pprog prog_out __attribute__((aligned(128)));
static hevc_pprog prog_in __attribute__((aligned(128)));

static void progress(int rows_y, int rows_c, int done_cols)
{
	if (!job.cur_prog_ea)
		return;
	wait_tags(1u << TAG_PROG | 3u << TAG_COUT | 1u << TAG_OUT);
	out_busy = 0;
	prog_out.rows_y = (uint32_t)rows_y;
	prog_out.rows_c = (uint32_t)rows_c;
	prog_out.ctb_row = (uint32_t)cy;
	prog_out.ctb_col = (uint32_t)done_cols;
	prog_out.seq = job.seq;
	mfc_put(&prog_out, job.cur_prog_ea, sizeof(prog_out), TAG_PROG, 0, 0);
	res.dma_puts++;
	res.put_bytes += sizeof(prog_out);
}


/* the rows above (stage 3): wait until the job above has done CTB column c of row r (or all its rows) */
static int above_wait(int r, int c)
{
	const uint32_t t0 = TICKS();
	uint32_t spins = 0;

	if (!job.above_prog_ea)
		return 0;
	for (;;) {
		mfc_get(&prog_in, job.above_prog_ea, sizeof(prog_in), TAG_PROG, 0, 0);
		wait_tags(1u << TAG_PROG);
		if ((int)prog_in.ctb_row > r || ((int)prog_in.ctb_row == r && (int)prog_in.ctb_col > c))
			break;
		if (++spins > 4000000u) {
			res.ticks_wait_carry += t0 - TICKS();
			timeout = 1;
			return px_fail(HEVC_E_STATE, "the rows above did not reach CTB (%d,%d)", c, r);
		}
	}
	res.ticks_wait_carry += t0 - TICKS();
	return 0;
}

/* ---- a job --------------------------------------------------------------------------------------------------------- */
static int job_bad(const char *why)
{
	px_fail_n(HEVC_E_STATE, "bad job: %s", why, 0, 0, 0, 0, 0, 0);
	return HEVC_PRES_BAD_JOB;
}

static int job_check(void)
{
	const hevc_pjob *j = &job;

	if (j->magic != HEVC_PJOB_MAGIC || j->version != HEVC_PJOB_VERSION)
		return job_bad("magic / version");
	if (j->log2_ctb < 4 || j->log2_ctb > 6 || j->log2_min_cb < 3 || j->log2_min_cb > j->log2_ctb || j->log2_min_tb < 2 ||
	    j->log2_min_tb > j->log2_max_tb || j->log2_max_tb > 5 || j->pic_w < 8 || j->pic_w > HEVC_MAX_W || j->pic_h < 8 ||
	    j->pic_h > HEVC_MAX_H || (j->pic_w & 7) || (j->pic_h & 7) ||
	    j->pic_w_ctb != (j->pic_w + (1 << j->log2_ctb) - 1) >> j->log2_ctb ||
	    j->pic_h_ctb != (j->pic_h + (1 << j->log2_ctb) - 1) >> j->log2_ctb || j->row0 >= j->row1 ||
	    j->row1 > j->pic_h_ctb)
		return job_bad("picture geometry");
	if ((j->rec_ea & 15) || (j->rec_off & 15) || (j->rec_dma & 15) || j->rec_dma < j->rec_size || !j->rec_ea)
		return job_bad("records");
	if (j->nslices < 1 || j->nslices > HEVC_MAX_SLICES || (j->slices_ea & 15) || (j->inter_ea & 15) || !j->slices_ea ||
	    !j->inter_ea || (j->scaling && ((j->scaling_ea & 15) || !j->scaling_ea)))
		return job_bad("slice table");
	if ((j->carry_ea & 127) || (j->pic_h_ctb > 1 && !j->carry_ea) || (j->cur_prog_ea & 127) || (j->above_prog_ea & 127))
		return job_bad("carry / progress addresses");
	for (int c = 0; c < 3; c++) {
		const int w = c ? j->pic_w / 2 : j->pic_w;

		if (!j->cur[c].ea || (j->cur[c].ea & 127) || (j->cur[c].stride & 127) ||
		    j->cur[c].stride < (uint32_t)((w + 15) & ~15))
			return job_bad("picture planes");
	}
	for (int s = 0; s < HEVC_MAX_DPB; s++)
		if (j->ref[s].plane[0].ea)
			for (int c = 0; c < 3; c++) {
				const int w = c ? j->pic_w / 2 : j->pic_w;

				if (!j->ref[s].plane[c].ea || (j->ref[s].plane[c].ea & 15) || (j->ref[s].plane[c].stride & 15) ||
				    j->ref[s].plane[c].stride < (uint32_t)((w + 15) & ~15) || (j->ref[s].prog_ea & 127))
					return job_bad("reference planes");
			}
	return HEVC_PRES_OK;
}

static int run_job(void)
{
	int status, r = 0;

	if ((status = job_check()) != HEVC_PRES_OK)
		return status;
	LS2 = job.log2_ctb;
	S = 1 << LS2;
	N4 = S >> 2;
	W = job.pic_w;
	H = job.pic_h;
	WCH = W >> 1;
	HCH = H >> 1;
	WCTB = job.pic_w_ctb;
	HCTB = job.pic_h_ctb;
	log2_min_tb = job.log2_min_tb;
	/* the BS map's gather patterns: bsv_pat[m] puts the byte of edge column e's 4x4 rows 4 m .. 4 m + 3 into the
	   high byte of halfword e (e < S / 8, the bytes N4 / 4 an edge column), the rest 0; bs_live: the map's bytes in
	   its first quadword */
	{
		uint8_t t[16] __attribute__((aligned(16)));
		const int nb = (int)hevc_rec_bs_bytes(LS2);

		for (int m = 0; m < 4; m++) {
			for (int i = 0; i < 16; i++)
				t[i] = (uint8_t)((i & 1) || (i >> 1) >= S / 8 || m >= N4 / 4 ? 0x80 : (i >> 1) * (N4 / 4) + m);
			bsv_pat[m] = *(const qb *)t;
		}
		for (int i = 0; i < 16; i++)
			t[i] = (uint8_t)(i < nb ? 0xFF : 0);
		bs_live = *(const qb *)t;
	}
	ctb_first = job.row0 * WCTB;
	ctb_end = job.row1 * WCTB;
	/* the tables */
	mfc_get(slc, job.slices_ea, (job.nslices * sizeof(hevc_pslice) + 15) & ~15u, TAG_JOB, 0, 0);
	res.dma_gets++;
	if (job.scaling)
		scal_make(arena);                    /* (the arena is empty at the job's start) */
	wait_tags(1u << TAG_JOB);
	any_inter = 0;
	for (uint32_t i = 0; i < job.nslices; i++) {
		any_inter |= slc[i].type != HEVC_SLICE_I;
		/* (the chroma QP offsets index px_qpc_v: -12 .. 12, 7.4.7.1) */
		if (slc[i].cb_qp_offset < -12 || slc[i].cb_qp_offset > 12 || slc[i].cr_qp_offset < -12 || slc[i].cr_qp_offset > 12)
			return job_bad("slice table");
	}
	pint_of[0] = pint_of[1] = -1;
	cu_ok_make();
	/* the planner and the records */
	rec_start();
	ar_head = ar_tail = 0;
	bq_head = bq_tail = pq_head = pq_tail = gq_head = gq_tail = 0;
	memset(&pw, 0, sizeof(pw));
	pend_ok = 0;
	pw.ctb = ctb_first;
	pw.cx = 0;
	pw.cy = job.row0;
	pw.ncu = -1;
	ref_prog = 0;
	for (int k = 0; k < HEVC_MAX_DPB; k++)
		ref_prog |= job.ref[k].plane[0].ea && job.ref[k].prog_ea;
	pl_init();
	rpos = 0;
	cur_slice = 0;
	csl = &slc[0];
	out_busy = 0;
	cin_cur = cout_cur = 0;
	timeout = 0;
	for (cy = job.row0; cy < job.row1 && !r; cy++) {
		last_row = cy == HCTB - 1;
		y0 = cy << LS2;
		yc0 = y0 >> 1;
		/* the carry of the row's first CTB: what this job wrote for this row is in main memory first */
		wait_tags(3u << TAG_COUT);
		if (cy > 0) {
			if ((r = above_wait(cy - 1, WCTB > 2 ? 2 : WCTB - 1)))
				break;
			cin_cur = 0;
			cin_ask(0, 0, cy);
		}
		for (cx = 0; cx < WCTB; cx++) {
			last_col = cx == WCTB - 1;
			x0 = cx << LS2;
			xc0 = x0 >> 1;
			ctb_addr = cy * WCTB + cx;
			if (cy > 0) {
				/* this CTB's carry, and the next one's asked for */
				cin_take(cin_cur);
				if (!last_col) {
					if ((r = above_wait(cy - 1, cx + 3 < WCTB ? cx + 3 : WCTB - 1)))
						break;
					cin_ask(cin_cur ^ 1, cx + 1, cy);
				}
				cin_cur ^= 1;
			}
			if ((r = read_ctu()))
				break;
			deblock();
			if (!last_row)
				cout_put();
			sao_out();
			if (job.cur_prog_ea)
				progress(cy ? y0 - 5 : 0, cy ? yc0 - 3 : 0, cx + 1);
			if (!last_col)
				shift_left();
		}
		if (!r && job.cur_prog_ea)
			progress(last_row ? H : y0 + S - 5, last_row ? HCH : yc0 + S / 2 - 3, WCTB);
	}
	/* everything of the job in main memory before the answer */
	wait_tags(0xFFFFFFFFu);
	if (!r && rpos != r_size)
		r = RFAIL("%u bytes of records, %u used", r_size, rpos);
	if (r)
		return timeout ? HEVC_PRES_TIMEOUT : HEVC_PRES_RECORDS;
	return HEVC_PRES_OK;
}

/* ---- the local store: cleared at the start (the console does not clear it), the stack's lowest point ---------- */
#ifdef __SPU__
extern char __bss_start[], _end[];
static uint32_t stack_low;

static __attribute__((noinline)) void clear_local_store(void)
{
	char *top = (char *)__builtin_frame_address(0) - 4096;

	memset(__bss_start, 0, (size_t)(_end - __bss_start));
	if (top > _end)
		memset(_end, 0, (size_t)(top - _end));
	stack_low = (uint32_t)(uintptr_t)top;
}

static void stack_scan(void)
{
	const vec_uint4 *p = (const vec_uint4 *)(((uintptr_t)_end + 15) & ~(uintptr_t)15);
	const vec_uint4 *lim = (const vec_uint4 *)(uintptr_t)stack_low;

	while (p < lim && !spu_extract(spu_orx(*p), 0))
		p++;
	stack_low = (uint32_t)(uintptr_t)p;
	res.stack_low = stack_low;
	res.ls_end = (uint32_t)(uintptr_t)_end;
}
#else
static void clear_local_store(void)
{
}

static void stack_scan(void)
{
}
#endif

/* ---- the program ------------------------------------------------------------------------------------------------ */
static uint32_t jobs, t_done, t_answer;

/* one job: its address ea out of the mailbox at decrementer start; the answer thrown */
static void spe_take_job(uint64_t ea, uint32_t start)
{
	uint32_t status, end;

	jobs++;
	if (ea % 128 != 0) {
		spu_thread_throw_event(THP_EVENT_PORT, THP_ANSWER(0, HEVC_PRES_BAD_ADDR), 0);
		t_done = spu_read_decrementer();
		return;
	}
	mfc_get(&job, ea, sizeof(job), TAG_JOB, 0, 0);
	wait_tags(1u << TAG_JOB);
	if (job.result_ea % 128 != 0 || job.result_ea == 0) {
		spu_thread_throw_event(THP_EVENT_PORT, THP_ANSWER(job.seq, HEVC_PRES_BAD_ADDR), 0);
		t_done = spu_read_decrementer();
		return;
	}
	memset(&res, 0, sizeof(res));
	memset(&err, 0, sizeof(err));
	res.ticks_idle = t_done - start;
	status = (uint32_t)run_job();
	if (err.code)
		err_text();
	end = spu_read_decrementer();
	res.magic = HEVC_PRES_MAGIC;
	res.seq = job.seq;
	res.status = status;
	res.code = err.code;
	memcpy(res.msg, err.msg, sizeof(res.msg) - 1);
	res.ticks_total = start - end;
	res.ticks_answer = t_answer;
	res.jobs = jobs;
	stack_scan();
	mfc_put(&res, job.result_ea, sizeof(res), TAG_JOB, 0, 0);
	wait_tags(1u << TAG_JOB);
	spu_thread_throw_event(THP_EVENT_PORT, THP_ANSWER(job.seq, status), res.ticks_total);
	t_done = spu_read_decrementer();
	t_answer = end - t_done;
}

int main(uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4)
{
	(void)arg1;
	(void)arg2;
	(void)arg3;
	(void)arg4;
	clear_local_store();
	spu_write_decrementer(0xFFFFFFFFu);
	t_done = spu_read_decrementer();
	for (;;) {
		const uint32_t ea = spu_read_in_mbox();

		if (ea == 0)
			break;
		spe_take_job(ea, spu_read_decrementer());
	}
	spu_thread_exit((int)jobs);
	return 0;
}
