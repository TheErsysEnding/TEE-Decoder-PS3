/* TEE HEVC SPU Test - spu_entropy: the entropy side of TEE's HEVC decoder on one SPE - CABAC, the CTU syntax, the
   motion vector derivation (merge, AMVP, TMVP) and the boundary strength of every CTB - for one slice segment per job
   (hevc/common/hevc_ejob.h). The parser is hevc/common's (hevc_ctu.c, hevc_mv.c, hevc_bs.c, hevc_cabac.c, included
   here) in its SPU build: the window maps of hevc_nb.h, quadword context variables, this file's DMA I/O.

   Started once per SPE and kept running (thp_plat.h): every word in its inbound mailbox is the address of a
   hevc_ejob; it fetches the job, decodes the slice segment, puts a hevc_eres and throws THP_ANSWER(seq, status)
   with data1 = ticks_total. The word 0 ends it: spu_thread_exit(the number of jobs taken).

   Local store:
     - slice data: a ring of 4 x 4 KB chunks filled by DMA two chunks ahead of the read position, one chunk behind it
       kept (the end checks and PCM look a few bytes back); a jump (another substream) asks from there on;
     - records: two CTU buffers of the largest CTU record each (HEVC_CTU_REC_MAX(6) + 32 bytes). A CTU's record is
       written whole into one buffer (its counts are patched at its end), then its whole quadwords leave by DMA to the
       picture's record buffer while the next CTU fills the other buffer; the rest (under 16 bytes) moves along. The
       first quadword of a job comes from main memory when the slice segment starts in the middle of one;
     - TMVP: per CTB the collocated picture's 16x16 motion of the CTB and the column right of it (fetched one CTB
       ahead), and the CTB's own 16x16 motion for later pictures (sent after it), two buffers each;
     - (leaf 1.5.2) the progress lines of hevc_ejob.h: this picture's line put after each CTB row once the row's
       TMVP motion is in main memory, the collocated picture's line polled before its motion of a CTB row is fetched
       while that picture is still being decoded (col_prog_ea), with a time limit (HEVC_ERES_TIMEOUT);
     - the window maps and line buffers of hevc_nb.h (up to 4096 luma samples wide), the boundary state of the picture
       through main memory (hevc_ejob.h), the context variables and their WPP storage;
     - code, tables, stack: build check hevc/tools/check_spu_entropy.mjs build (spu-size, the stack frames).
   Times: the decrementer (79.8 MHz on the PS3) from taking the job's address out of the mailbox to the result's DMA.
   The Mac simulation (hevc/mac/spu_entropy_sim.c) compiles this file with stand-in SPU headers and calls
   spe_take_job for each job; the code under __SPU__ alone (the mailbox loop, the stack scan, one 16-bit read) is the
   console's only. */
#include "spe_names.h"

#define HEVC_SPU        1
#define HEVC_NB_WINDOW  1
#define HEVC_NBW_CU_IPM 1                    /* (hevc_nb.h: IntraPredModeY of the current coding unit only) */

#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <stdarg.h>
#include <string.h>
#include <sys/spu_event.h>
#include <sys/spu_thread.h>

#include "thp_plat.h"
#include "hevc_ejob.h"
#include "spe_simd.h"

#define TAG_JOB      0                       /* the job, the result, the first record quadword */
#define TAG_RING     1                       /* + slot (4) */
#define TAG_REC      5                       /* + CTU buffer (2) */
#define TAG_COLIN    7                       /* + buffer (2) */
#define TAG_COLOUT   9                       /* + buffer (2) */
#define TAG_BND      11
#define TAG_PIN      12                      /* (leaf 1.5.2) the collocated picture's progress line in */
#define TAG_POUT     13                      /* this picture's progress line out */
#define PROG_BACKOFF 160                     /* decrementer ticks between two looks at a line (2 us at 79.8 MHz) */
#define DMA_MAX      16384

#define RING_CHUNK   4096
#define RING_SLOTS   4
#define RING_BYTES   (RING_CHUNK * RING_SLOTS)

#define CBUF_BYTES   ((HEVC_CTU_REC_MAX(6) + 32 + 127) & ~127)

static hevc_ejob job;
static hevc_eres res;
static hevc_err err;

static inline void wait_tags(uint32_t mask)
{
	mfc_write_tag_mask(mask);
	spu_mfcstat(MFC_TAG_UPDATE_ALL);
}

/* size bytes (a multiple of 16) between ls and ea in commands of at most 16 KB (not waited for) */
static void dma_big(int put, void *ls, uint64_t ea, uint32_t size, uint32_t tag)
{
	for (uint32_t off = 0, n; off < size; off += n) {
		n = size - off < DMA_MAX ? size - off : DMA_MAX;
		if (put)
			mfc_put((uint8_t *)ls + off, ea + off, n, tag, 0, 0);
		else
			mfc_get((uint8_t *)ls + off, ea + off, n, tag, 0, 0);
	}
}

/* ---- the error text (hevc_fail without the C library's printf: %d %u %x %s %c with 0 / width, z / l sizes) ---- */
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

int hevc_fail(hevc_err *e, int code, const char *fmt, ...)
{
	if (e && e->code == 0) {
		char *o = e->msg;
		const char *end = e->msg + sizeof(e->msg) - 1;
		va_list ap;

		e->code = code;
		va_start(ap, fmt);
		for (const char *f = fmt; *f; f++) {
			int zero = 0, width = 0, size = 0;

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
			if (*f == 'z' || *f == 'l') {
				size = *f;
				f++;
			}
			if (*f == 'd') {
				const long v = size == 'l' ? va_arg(ap, long) : size == 'z' ? (long)va_arg(ap, size_t) : va_arg(ap, int);

				fmt_num(&o, end, v < 0 ? 0ul - (unsigned long)v : (unsigned long)v, v < 0, 10, width, zero);
			} else if (*f == 'u' || *f == 'x') {
				const unsigned long v = size == 'l' ? va_arg(ap, unsigned long) :
				                        size == 'z' ? (unsigned long)va_arg(ap, size_t) : va_arg(ap, unsigned);

				fmt_num(&o, end, v, 0, *f == 'x' ? 16 : 10, width, zero);
			} else if (*f == 's') {
				for (const char *t = va_arg(ap, const char *); *t; t++)
					fmt_put(&o, end, *t);
			} else if (*f == 'c') {
				fmt_put(&o, end, (char)va_arg(ap, int));
			} else if (*f == '%') {
				fmt_put(&o, end, '%');
			} else {
				break;                       /* (no other conversion in the parser's texts) */
			}
		}
		*o = 0;
		va_end(ap);
	}
	return code;
}

/* ---- the slice data: the DMA ring ---------------------------------------------------------------------------- */
static uint8_t ring[RING_BYTES] __attribute__((aligned(128)));
static uint64_t src_ea;
static uint32_t src_size;                    /* bytes of slice data */
static uint32_t src_dma;                     /* bytes the program may read at src_ea (a multiple of 16) */
static uint32_t src_lo, src_hi;              /* [lo, hi): the chunk whose DMA is known to be done */
static uint32_t src_have, src_next;          /* chunks [have, next) are in the ring or on their way into it */
static uint32_t ticks_wait_data;

static void src_start(uint64_t ea, uint32_t size, uint32_t dma)
{
	wait_tags(((1u << RING_SLOTS) - 1) << TAG_RING);
	src_ea = ea;
	src_size = size;
	src_dma = dma;
	src_lo = src_hi = 0;
	src_have = src_next = 0;
}

/* pos's chunk into the ring (waited for), and up to two after it on their way; the chunk before it stays */
static __attribute__((noinline)) void src_need(uint32_t pos)
{
	const uint32_t c = pos / RING_CHUNK, t0 = spu_read_decrementer();

	if (c < src_have || c >= src_next) {         /* a jump (or the first read): from c on */
		wait_tags(((1u << RING_SLOTS) - 1) << TAG_RING);
		src_have = src_next = c;
	}
	while (src_next < c + RING_SLOTS - 1 && src_next * RING_CHUNK < src_dma) {
		const uint32_t off = src_next * RING_CHUNK, slot = src_next % RING_SLOTS;
		const uint32_t n = src_dma - off < RING_CHUNK ? src_dma - off : RING_CHUNK;

		if (src_next - src_have >= RING_SLOTS)
			src_have++;                          /* its slot is taken now */
		wait_tags(1u << (TAG_RING + slot));      /* (the slot's last DMA: done long ago) */
		mfc_get(ring + slot * RING_CHUNK, src_ea + off, n, TAG_RING + slot, 0, 0);
		src_next++;
	}
	wait_tags(1u << (TAG_RING + c % RING_SLOTS));
	src_lo = c * RING_CHUNK;
	src_hi = src_lo + RING_CHUNK < src_size ? src_lo + RING_CHUNK : src_size;
	ticks_wait_data += t0 - spu_read_decrementer();
}

/* a byte of the slice data (pos < src_size) */
static inline uint32_t spe_src_byte(uint32_t pos)
{
	if (__builtin_expect(pos - src_lo >= src_hi - src_lo, 0))
		src_need(pos);
	return ring[pos & (RING_BYTES - 1)];
}

/* the 16 bytes at pos (any position) inside the chunk that is there, as the SPU's register holds them (big-endian
   words) */
static inline __attribute__((always_inline)) vec_uint4 spe_fast128(uint32_t pos)
{
	const uint32_t i = pos & (RING_BYTES - 1), o = i & 15;
	const spe_u8 q0 = *(const spe_u8 *)(const void *)(ring + (i & ~15u));
	const spe_u8 q1 = *(const spe_u8 *)(const void *)(ring + ((i + 16) & (RING_BYTES - 16)));   /* (used when o > 0:
	                                                                       then inside the chunk) */

	/* (q0 shifted left by o bytes, q1 right by 16 - o - 16 bytes, nothing for o = 0 - shlqby, rotmqby, or: no mask
	   to make) */
	return spe_u32_of8(spe_shlq(q0, (int)o) | spe_shrq(q1, 16 - (int)o));
}

/* the engine's other reads (hevc_cabac.h): the next chunk, the substream's end (zeros past it); the new lim in
   spe_slow_lim. It takes the engine's words, not its address: an engine whose address went into a call would live in
   the stack frame (a load and a store per bin), not in registers.
   On the SPU it is called through spe_slow128_keep (below), which keeps every register but $3 and $4: a plain C call
   on the bin path - this one is taken about once per 4 KB of slice data and at the end of every substream - would
   make GCC hold the parser's values in the callee-saved registers $80 .. $127 and save and restore all of them in
   every function that refills. */
static uint32_t spe_slow_lim;
static __attribute__((noinline, used)) vec_uint4 spe_slow128(uint32_t pos, uint32_t end);

#ifdef __SPU__
static inline __attribute__((always_inline)) vec_uint4 spe_slow128_call(uint32_t pos, uint32_t end, uint32_t *lim)
{
	register vec_uint4 a __asm__("$3") = spu_promote(pos, 0);
	register uint32_t b __asm__("$4") = end;

	/* (linked through $75, not $0: GCC keeps a leaf function's return address in $0 and would not save it for an
	   asm that clobbers $lr) */
	__asm__ volatile("brsl\t$75,spe_slow128_keep" : "+r"(a), "+r"(b) : : "$75", "memory");
	*lim = spe_slow_lim;
	return a;
}
#define HEVC_CABAC_SLOW128(c)    spe_slow128_call((c)->pos, (c)->end, &(c)->lim)
#else
#define HEVC_CABAC_SLOW128(c)    ({ const vec_uint4 d_ = spe_slow128((c)->pos, (c)->end); (c)->lim = spe_slow_lim; d_; })
#endif
#define HEVC_SRC_BYTE(pos)       spe_src_byte(pos)
#define HEVC_CABAC_FAST128(pos)  spe_fast128(pos)

/* ---- the shared sources (SPU build) -------------------------------------------------------------------------- */
#include "hevc_cabac.c"
#include "hevc_mv.c"
#include "hevc_bs.c"
#include "hevc_ctu.c"

/* the 16 bytes at pos, zeros at and past end; lim: the end of the chunk there (or end) */
static __attribute__((noinline, used)) vec_uint4 spe_slow128(uint32_t pos, uint32_t end)
{
	/* spe_src_byte for each of the 16 bytes below end, at once: pos's chunk, then the next one when the bytes reach
	   into it (src_need keeps the chunk before), the bytes from the ring as spe_fast128 reads them, zeros at and past
	   end */
	spe_u8 d = spe_splat8(0);

	if (__builtin_expect(pos < end, 1)) {
		const uint32_t n = end - pos, last = pos + (n < 16 ? n : 16) - 1;

		if (pos - src_lo >= src_hi - src_lo)
			src_need(pos);
		if (last - src_lo >= src_hi - src_lo)
			src_need(last);
		d = spe_u8_of32(spe_fast128(pos)) & spe_maskb(n < 16 ? (0xFFFFu << (16 - n)) & 0xFFFFu : 0xFFFFu);
	}
	spe_slow_lim = src_hi < end ? src_hi : end;
	return spe_u32_of8(d);
}

#ifdef __SPU__
/* spe_slow128 for spe_slow128_call: entered by brsl $75; pos in $3, end in $4; the 16 bytes back in $3; $0, $2 and
   $5 .. $79 (the registers the ABI lets spe_slow128 change) kept, $75 restored before the return through it.
   Its frame of 1264 bytes: the back chain and the link slot of its callee (bytes 0 .. 31), $2, $5 .. $79 (32 ..
   1247), $0 (1248). Nothing is below the stack pointer in GCC's SPU code. */
#define SPE_SAVE(r, o)  "\tstqd\t$" #r "," #o "($1)\n"
#define SPE_LOAD(r, o)  "\tlqd\t$" #r "," #o "($1)\n"
#define SPE_REGS(X) X(2, 32) X(5, 48) X(6, 64) X(7, 80) X(8, 96) X(9, 112) X(10, 128) X(11, 144) X(12, 160) \
	X(13, 176) X(14, 192) X(15, 208) X(16, 224) X(17, 240) X(18, 256) X(19, 272) X(20, 288) X(21, 304) X(22, 320) \
	X(23, 336) X(24, 352) X(25, 368) X(26, 384) X(27, 400) X(28, 416) X(29, 432) X(30, 448) X(31, 464) X(32, 480) \
	X(33, 496) X(34, 512) X(35, 528) X(36, 544) X(37, 560) X(38, 576) X(39, 592) X(40, 608) X(41, 624) X(42, 640) \
	X(43, 656) X(44, 672) X(45, 688) X(46, 704) X(47, 720) X(48, 736) X(49, 752) X(50, 768) X(51, 784) X(52, 800) \
	X(53, 816) X(54, 832) X(55, 848) X(56, 864) X(57, 880) X(58, 896) X(59, 912) X(60, 928) X(61, 944) X(62, 960) \
	X(63, 976) X(64, 992) X(65, 1008) X(66, 1024) X(67, 1040) X(68, 1056) X(69, 1072) X(70, 1088) X(71, 1104) \
	X(72, 1120) X(73, 1136) X(74, 1152) X(75, 1168) X(76, 1184) X(77, 1200) X(78, 1216) X(79, 1232) X(0, 1248)
__asm__(
	"\t.text\n"
	"\t.align\t3\n"
	"\t.type\tspe_slow128_keep, @function\n"
	"spe_slow128_keep:\n"
	"\tstqd\t$1,-1264($1)\n"              /* the back chain */
	"\tai\t$1,$1,-511\n"                  /* (ai takes -512 .. 511: 511 + 511 + 242 = 1264) */
	"\tai\t$1,$1,-511\n"
	"\tai\t$1,$1,-242\n"
	SPE_REGS(SPE_SAVE)
	"\tbrsl\t$0,spe_slow128\n"
	"\tbrz\t$1,.+4\n"                   /* (never taken: the SPU hang rule after the hinted return, hevc_ctu.c) */
	SPE_REGS(SPE_LOAD)
	"\tai\t$1,$1,242\n"
	"\tai\t$1,$1,511\n"
	"\tai\t$1,$1,511\n"
	"\tbi\t$75\n"
	"\t.size\tspe_slow128_keep, .-spe_slow128_keep\n");
#undef SPE_SAVE
#undef SPE_LOAD
#undef SPE_REGS
#endif

/* ---- records: two CTU buffers ---------------------------------------------------------------------------------- */
static uint8_t cbuf[2][CBUF_BYTES] __attribute__((aligned(128)));
static int cb;                               /* the buffer the current CTU writes into */
static uint8_t *rec_wp;                      /* where the next CTU record starts */
static uint32_t out_ab;                      /* the record buffer position of cbuf[cb][0] (a multiple of 16) */
static uint32_t out_start, out_cap;
static uint64_t out_ea;
static int out_send, out_full;
static uint32_t ctu_limit, ctu_rec_max, ticks_wait_rec;

static void rec_start(void)
{
	const uint32_t lead = job.rec_pos & 15;

	wait_tags(3u << TAG_REC);
	out_ea = job.rec_ea;
	out_cap = job.rec_cap;
	out_start = job.rec_pos;
	out_send = !(job.flags & HEVC_EJOB_NO_REC);
	out_full = 0;
	out_ab = job.rec_pos & ~15u;
	cb = 0;
	ctu_limit = HEVC_CTU_REC_MAX(job.prm.log2_ctb);
	ctu_rec_max = 0;
	if (lead && out_send) {
		/* the slice segment starts in a quadword that holds the records before it */
		mfc_get(cbuf[0], out_ea + out_ab, 16, TAG_JOB, 0, 0);
		wait_tags(1u << TAG_JOB);
	}
	rec_wp = cbuf[0] + lead;
}

/* the CTU record ending at wp is complete: its whole quadwords out, the rest into the other buffer */
static int rec_ctu_end(uint8_t *ctu0, uint8_t *wp)
{
	uint8_t *buf = cbuf[cb];
	const uint32_t n = (uint32_t)(wp - buf), full = n & ~15u, bytes = (uint32_t)(wp - ctu0);
	const int other = cb ^ 1;
	uint32_t t0;

	{
		const uint32_t mx = ctu_rec_max;             /* (the maximum without a branch) */

		ctu_rec_max = mx + ((bytes - mx) & (0u - (uint32_t)(bytes > mx)));
	}
	if (__builtin_expect(bytes > ctu_limit, 0))  /* (cannot happen: HEVC_CTU_REC_MAX is the largest) */
		return hevc_fail(&err, HEVC_E_STATE, "CTU record of %u bytes, at most %u", bytes, ctu_limit);
	if (__builtin_expect(out_send & (n > out_cap - out_ab), 0)) {
		out_full = 1;
		return hevc_fail(&err, HEVC_E_MEMORY, "the records reach byte %u of a buffer of %u", out_ab + n, out_cap);
	}
	if (__builtin_expect(out_send & (full != 0), 1)) {
		if (__builtin_expect(full <= DMA_MAX, 1))
			mfc_put(buf, out_ea + out_ab, full, TAG_REC + cb, 0, 0);   /* (one command: the CTU's record) */
		else
			dma_big(1, buf, out_ea + out_ab, full, TAG_REC + cb);
	}
	t0 = spu_read_decrementer();
	wait_tags(1u << (TAG_REC + other));          /* the other buffer's last DMA */
	ticks_wait_rec += t0 - spu_read_decrementer();
	*(vec_uchar16 *)cbuf[other] = *(const vec_uchar16 *)(buf + full);
	out_ab += full;
	cb = other;
	rec_wp = cbuf[other] + (n - full);
	return 0;
}

/* the last quadword of the slice segment's records (bytes after them in it are not records); all sent */
static void rec_finish(void)
{
	const uint32_t n = (uint32_t)(rec_wp - cbuf[cb]);

	if (out_send && n && !out_full && 16 <= out_cap - out_ab)
		mfc_put(cbuf[cb], out_ea + out_ab, 16, TAG_REC + cb, 0, 0);
	wait_tags(3u << TAG_REC);
	res.rec_bytes = out_ab + n - out_start;
}

/* ---- TMVP: the collocated picture's motion in, this picture's out ------------------------------------------------- */
static hevc_colmv colin[2][HEVC_NBW_COLH * HEVC_NBW_COLW] __attribute__((aligned(128)));
static hevc_colmv colout[2][HEVC_NBW_COLO * HEVC_NBW_COLO] __attribute__((aligned(128)));
static mfc_list_element_t colist[2][HEVC_NBW_COLO] __attribute__((aligned(16)));   /* (col_end's DMA lists) */
static mfc_list_element_t colil[2][HEVC_NBW_COLH] __attribute__((aligned(16)));    /* (col_fetch's) */
static int col_cur, col_pf, co_cur;          /* col_pf: the CTB fetched into colin[col_cur ^ 1] (-1: none) */
static uint32_t ticks_wait_col;

/* (leaf 1.5.2) the progress lines (hevc_ejob.h) */
static hevc_eprog prog_in __attribute__((aligned(128)));
static hevc_eprog prog_out __attribute__((aligned(128)));
static uint32_t col_rows;                    /* the collocated picture's complete CTB rows last read (all: no line) */
static int prog_timeout;
static uint32_t ticks_wait_prog, prog_polls, prog_puts;

/* the collocated picture's line until its CTB rows [0, rows) are complete (block), or one look at it (!block):
   1 there, 0 not yet (!block), or the error after the time limit (the job then ends with HEVC_ERES_TIMEOUT) */
static __attribute__((noinline)) int col_rows_wait(uint32_t rows, int block)
{
	const uint32_t t0 = spu_read_decrementer(), limit = job.prog_limit ? job.prog_limit : HEVC_EPROG_LIMIT;
	int r = 1;

	for (;;) {
		mfc_get(&prog_in, job.col_prog_ea, sizeof(prog_in), TAG_PIN, 0, 0);
		wait_tags(1u << TAG_PIN);
		prog_polls++;
		col_rows = prog_in.rows;
		if (col_rows >= rows)
			break;
		if (!block) {
			r = 0;
			break;
		}
		if (t0 - spu_read_decrementer() > limit) {
			prog_timeout = 1;
			r = hevc_fail(&err, HEVC_E_STATE, "the collocated picture's TMVP motion did not reach CTB row %u (it has %u "
			              "rows)", rows - 1, col_rows);
			break;
		}
		/* (about 2 us before the next look: the line's get goes over the bus, the decrementer's channel does not) */
		for (const uint32_t t1 = spu_read_decrementer(); t1 - spu_read_decrementer() < PROG_BACKOFF;)
			;
	}
	ticks_wait_prog += t0 - spu_read_decrementer();
	return r;
}

/* the CTB row just completed: once its TMVP motion is in main memory, this picture's line says so */
static __attribute__((noinline)) void row_done(void)
{
	const uint32_t t0 = spu_read_decrementer();

	wait_tags(3u << TAG_COLOUT);
	prog_out.rows = (uint32_t)(hevc_nbw.y_ctb >> job.prm.log2_ctb) + 1;
	prog_out.seq = job.seq;
	mfc_put(&prog_out, job.cur_prog_ea, sizeof(prog_out), TAG_POUT, 0, 0);
	wait_tags(1u << TAG_POUT);
	prog_puts++;
	ticks_wait_col += t0 - spu_read_decrementer();
}

/* the collocated motion of the CTB in column cx, row cy */
static void col_fetch(int buf, int cx, int cy)
{
	const int l2 = job.prm.log2_ctb - 4, k = 1 << l2, cw = (int)job.col_w;
	const int c0 = cx << l2, r0 = cy << l2;
	const int nc = k + 1 < cw - c0 ? k + 1 : cw - c0;
	const int nr = k < (int)job.col_h - r0 ? k : (int)job.col_h - r0;
	/* (offsets in 32 bits: col_w <= 256, col_h <= 144 by job_check; no 64-bit multiply on the SPU) */
	uint64_t ea = job.col_ea + (((uint32_t)r0 * (uint32_t)cw + (uint32_t)c0) << 4);

	if (__builtin_expect(nc == HEVC_NBW_COLW && nr == HEVC_NBW_COLH, 1)) {
		/* whole rows: back to back in colin, one list command (its list is this buffer's, free with it) */
		mfc_list_element_t *const L = colil[buf];
		const uint32_t st = (uint32_t)cw << 4, a = (uint32_t)ea, n = HEVC_NBW_COLW * 16;

		_Static_assert(HEVC_NBW_COLH == 4 && sizeof(mfc_list_element_t) == 8, "colil: two quadwords");
#ifdef __SPU__
		*(vec_uint4 *)(void *)L = (vec_uint4){ n, a, n, a + st };
		*(vec_uint4 *)(void *)(L + 2) = (vec_uint4){ n, a + 2 * st, n, a + 3 * st };
#else
		for (int r = 0; r < HEVC_NBW_COLH; r++) {
			L[r].notify = 0;
			L[r].reserved = 0;
			L[r].size = n;
			L[r].eal = a + (uint32_t)r * st;
		}
#endif
		mfc_getl(colin[buf], ea, L, HEVC_NBW_COLH * 8, TAG_COLIN + buf, 0, 0);
		return;
	}
	for (int r = 0; r < nr; r++, ea += (uint32_t)cw << 4)
		mfc_get(&colin[buf][r * HEVC_NBW_COLW], ea, (uint32_t)nc * 16, TAG_COLIN + buf, 0, 0);
}

/* 0, or the error of a wait on the collocated picture's line that gave up */
static int col_begin(int ctb_addr)
{
	const int cx = hevc_nbw.cx, cy = hevc_nbw.y_ctb >> job.prm.log2_ctb;   /* (hevc_nb_ctb_begin set them) */
	const uint32_t t0 = spu_read_decrementer();

	if (col_pf != ctb_addr) {
		/* (the collocated picture's CTB row cy first, when it is still being decoded) */
		if (__builtin_expect(col_rows <= (uint32_t)cy, 0)) {
			const int r = col_rows_wait((uint32_t)cy + 1, 1);

			if (r < 0) {
				ticks_wait_col += t0 - spu_read_decrementer();
				return r;
			}
		}
		wait_tags(1u << (TAG_COLIN + (col_cur ^ 1)));
		col_fetch(col_cur ^ 1, cx, cy);
	}
	col_cur ^= 1;
	wait_tags(1u << (TAG_COLIN + col_cur));
	hevc_nbw.col = colin[col_cur];
	col_pf = -1;
	if (ctb_addr + 1 < (int)job.prm.pic_size_ctb) {
		/* the next CTB ahead (the buffer of the CTB before this one is free); the next row's first one only when the
		   collocated picture has that row (one look at its line) */
		if (cx + 1 < job.prm.pic_w_ctb) {
			col_fetch(col_cur ^ 1, cx + 1, cy);
			col_pf = ctb_addr + 1;
		} else if (__builtin_expect(col_rows > (uint32_t)cy + 1, 1) || col_rows_wait((uint32_t)cy + 2, 0) > 0) {
			col_fetch(col_cur ^ 1, 0, cy + 1);
			col_pf = ctb_addr + 1;
		}
	}
	ticks_wait_col += t0 - spu_read_decrementer();
	return 0;
}

/* the CTB's own 16x16 motion (hevc_mv_colmv_build's values) out to the current picture's array */
static void col_end(void)
{
	const hevc_nb *nb = &hevc_nbw;
	const int nc = hevc_mv_colmv_cols(nb, (int)job.col_w), nr = hevc_mv_colmv_rows(nb, (int)job.col_h);
	const int c0 = nb->x_ctb >> 4, r0 = nb->y_ctb >> 4;
	const uint32_t t0 = spu_read_decrementer();

	wait_tags(1u << (TAG_COLOUT + co_cur));      /* its DMA two CTBs ago */
	ticks_wait_col += t0 - spu_read_decrementer();
	if (job.prm.slice_type == HEVC_SLICE_I) {
		/* an I slice segment: every block intra, its entries 0 (hevc_mv_colmv_ctb's for an intra block) */
		spe_u8 *const o = (spe_u8 *)(void *)colout[co_cur];

		_Static_assert(sizeof(hevc_colmv) == 16 && HEVC_NBW_COLO == 4, "colout: 4 x 4 quadwords");
		o[0] = o[1] = o[2] = o[3] = o[4] = o[5] = o[6] = o[7] = spe_splat8(0);
		o[8] = o[9] = o[10] = o[11] = o[12] = o[13] = o[14] = o[15] = spe_splat8(0);
	} else {
		hevc_mv_colmv_ctb(nb, job.prm.cur_poc, (int)job.col_w, (int)job.col_h, colout[co_cur]);
	}
	{
		uint64_t ea = job.cur_col_ea + (((uint32_t)r0 * job.col_w + (uint32_t)c0) << 4);

		if (__builtin_expect(nc == HEVC_NBW_COLO, 1)) {
			/* whole rows: back to back in colout, one list command (its list is this buffer's, free with it) */
			mfc_list_element_t *const L = colist[co_cur];
			const uint32_t st = job.col_w << 4, a = (uint32_t)ea;

			_Static_assert(HEVC_NBW_COLO == 4 && sizeof(mfc_list_element_t) == 8, "colist: two quadwords");
#ifdef __SPU__
			/* (big-endian: an element's first word holds notify, reserved and the size, the second the address) */
			*(vec_uint4 *)(void *)L = (vec_uint4){ 64, a, 64, a + st };
			*(vec_uint4 *)(void *)(L + 2) = (vec_uint4){ 64, a + 2 * st, 64, a + 3 * st };
#else
			for (int r = 0; r < HEVC_NBW_COLO; r++) {
				L[r].notify = 0;
				L[r].reserved = 0;
				L[r].size = 64;
				L[r].eal = a + (uint32_t)r * st;
			}
#endif
			mfc_putl(colout[co_cur], ea, L, (uint32_t)nr * 8, TAG_COLOUT + co_cur, 0, 0);
		} else {
			for (int r = 0; r < nr; r++, ea += job.col_w << 4)
				mfc_put(&colout[co_cur][r * HEVC_NBW_COLO], ea, (uint32_t)nc * 16, TAG_COLOUT + co_cur, 0, 0);
		}
	}
	co_cur ^= 1;
}

/* ---- the parser's CTB hooks ------------------------------------------------------------------------------------ */
static uint8_t *ctu_start;

static int hevc_spu_ctb_begin(uint8_t **wp, int ctb_addr)
{
	if (job.prm.tmvp) {
		const int r = col_begin(ctb_addr);

		if (__builtin_expect(r < 0, 0))
			return r;
	}
	ctu_start = rec_wp;
	*wp = rec_wp;
	return 0;
}

static int hevc_spu_ctb_end(uint8_t **wp, int ctb_addr)
{
	int r;

	(void)ctb_addr;
	if ((r = rec_ctu_end(ctu_start, *wp)) < 0)
		return r;
	col_end();
	if (job.cur_prog_ea && hevc_nbw.cx == job.prm.pic_w_ctb - 1)
		row_done();                              /* (the CTB row's last CTB: the row is complete) */
	*wp = rec_wp;
	return 0;
}

/* ---- the picture's window boundary state (hevc_ejob.h) ---------------------------------------------------------- */
static uint32_t bnd_pic, bnd_slice, bnd_next;  /* what the window holds after the job before (bnd_ok) */
static int bnd_ok;
static uint32_t ticks_wait_bnd;

static void bnd_dma(int put)
{
	hevc_nb *nb = &hevc_nbw;
	const uint32_t n = job.prm.pic_w_ctb * (uint32_t)nb->n + (uint32_t)nb->n + 2;
	const uint32_t e = (n + 15) & ~15u;          /* line buffer entries (columns -1 .. the CTB beyond the picture) */
	const uint32_t t0 = spu_read_decrementer();

	dma_big(put, nb->lmvf, job.bnd_ea + HEVC_EJOB_BND_LMVF, e * 16, TAG_BND);
	dma_big(put, nb->lf4, job.bnd_ea + HEVC_EJOB_BND_LF4, e, TAG_BND);
	dma_big(put, nb->rmvf, job.bnd_ea + HEVC_EJOB_BND_RMVF, sizeof(nb->rmvf), TAG_BND);
	dma_big(put, nb->rf4, job.bnd_ea + HEVC_EJOB_BND_RF4, sizeof(nb->rf4), TAG_BND);
	wait_tags(1u << TAG_BND);
	ticks_wait_bnd += t0 - spu_read_decrementer();
}

_Static_assert(sizeof(hevc_nbw.lmvf) == 16 * HEVC_EJOB_LINE_N && sizeof(hevc_nbw.lf4) == HEVC_EJOB_LINE_N &&
               sizeof(hevc_nbw.rmvf) == 256 && sizeof(hevc_nbw.rf4) == 16, "boundary state layout");

/* ---- a job ------------------------------------------------------------------------------------------------------ */
static int job_bad(const char *why)
{
	hevc_fail(&err, HEVC_E_STATE, "bad job: %s", why);
	return HEVC_ERES_BAD_JOB;
}

static int job_check(void)
{
	const hevc_eprm *p = &job.prm;

	if (job.magic != HEVC_EJOB_MAGIC || job.version != HEVC_EJOB_VERSION)
		return job_bad("magic / version");
	if ((job.data_ea & 15) || (job.data_dma & 15) || job.data_dma < job.data_size || job.data_size == 0 ||
	    job.data_size > 0x7FFFFFF0u)
		return job_bad("slice data address / size");
	if ((job.rec_ea & 15) || (job.rec_cap & 15) || job.rec_pos > job.rec_cap || !job.rec_ea)
		return job_bad("record buffer");
	if ((job.bnd_ea & 127) || !job.bnd_ea || (job.cur_col_ea & 15) || !job.cur_col_ea ||
	    (p->tmvp && ((job.col_ea & 15) || !job.col_ea)))
		return job_bad("boundary state / TMVP addresses");
	if ((job.col_prog_ea & 127) || (job.cur_prog_ea & 127))
		return job_bad("progress lines");
	if (p->pic_w < 8 || p->pic_w > HEVC_MAX_W || p->pic_h < 8 || p->pic_h > HEVC_MAX_H || p->log2_ctb < 4 ||
	    p->log2_ctb > 6 || p->log2_min_cb < 3 || p->log2_min_cb > p->log2_ctb || p->log2_min_tb < 2 ||
	    p->log2_min_tb > p->log2_max_tb || p->log2_max_tb > 5 || p->log2_max_tb > p->log2_ctb ||
	    p->pic_w_ctb != (p->pic_w + (1 << p->log2_ctb) - 1) >> p->log2_ctb ||
	    p->pic_h_ctb != (p->pic_h + (1 << p->log2_ctb) - 1) >> p->log2_ctb ||
	    p->pic_size_ctb != (uint32_t)p->pic_w_ctb * p->pic_h_ctb || (p->pic_w_ctb << (p->log2_ctb - 4)) > HEVC_NBW_SAO)
		return job_bad("picture geometry");
	if (job.col_w != (uint32_t)(p->pic_w + 15) / 16 || job.col_h != (uint32_t)(p->pic_h + 15) / 16)
		return job_bad("TMVP array size");
	if (p->segment_addr >= p->pic_size_ctb || job.se.slice_addr_rs != p->segment_addr ||
	    job.slice_idx >= HEVC_MAX_SLICES || job.n_entry != p->num_entry_points || job.n_entry > HEVC_MAX_ENTRY ||
	    p->slice_type > HEVC_SLICE_I || p->slice_qp > 51 || p->init_type > 2 || p->num_ref_idx[0] > HEVC_MAX_REFS ||
	    p->num_ref_idx[1] > HEVC_MAX_REFS || (p->slice_type != HEVC_SLICE_I &&
	    (p->max_num_merge_cand < 1 || p->max_num_merge_cand > 5)) || p->diff_cu_qp_delta_depth > p->log2_ctb - 3)
		return job_bad("slice parameters");
	for (uint32_t i = 0; i < job.n_entry; i++)
		if (job.entry[i] <= (i ? job.entry[i - 1] : 0) || job.entry[i] >= job.data_size)
			return job_bad("entry points");
	return HEVC_ERES_OK;
}

static int run_job(void)
{
	hevc_ctu_out out;
	int status, r;

	if ((status = job_check()) != HEVC_ERES_OK) {
		bnd_ok = 0;
		return status;
	}
	ticks_wait_data = ticks_wait_rec = ticks_wait_col = ticks_wait_bnd = 0;
	ticks_wait_prog = prog_polls = prog_puts = 0;
	prog_timeout = 0;
	col_rows = job.col_prog_ea ? 0 : 0xFFFFFFFFu;    /* (no line: the collocated motion is complete) */
	if (job.flags & HEVC_EJOB_COLD) {
		memset(&hevc_nbw, 0x5A, sizeof(hevc_nbw)); /* a fresh SPE's window: garbage */
		bnd_ok = 0;
	}
	hevc_nbw_slice(&hevc_nbw, job.prm.pic_w, job.prm.pic_h, job.prm.log2_ctb, job.prm.pic_w_ctb, job.prm.log2_min_tb,
	               job.prm.log2_parallel_merge_level, job.prm.segment_addr, &job.se);
	hevc_nbw.col_on = job.prm.tmvp;
	hevc_nbw.col = colin[0];
	hevc_mv_colmv_slice(&hevc_nbw, job.prm.cur_poc);    /* (the TMVP motion's per-reference values) */
	src_start(job.data_ea, job.data_size, job.data_dma);
	rec_start();
	col_pf = -1;
	if (!(job.flags & HEVC_EJOB_FIRST) &&
	    !(bnd_ok && bnd_pic == job.pic_seq && bnd_slice + 1 == job.slice_idx && bnd_next == job.prm.segment_addr))
		bnd_dma(0);                              /* the window state of the slice segments before, from main memory */
	bnd_ok = 0;
	memset(&err, 0, sizeof(err));
	memset(&out, 0, sizeof(out));
	r = hevc_ctu_parse_window(&job.prm, &job.se, job.entry, job.data_size, (int)job.slice_idx, &out, &err);
	rec_finish();
	wait_tags(3u << TAG_COLIN | 3u << TAG_COLOUT | ((1u << RING_SLOTS) - 1) << TAG_RING | 1u << TAG_PIN |
	          1u << TAG_POUT);
	if (r == 0 && job.prm.segment_addr + out.num_ctb < job.prm.pic_size_ctb) {
		/* a slice segment follows in this picture: the window's state for it */
		hevc_nbw_keep_right(&hevc_nbw);
		bnd_dma(1);
		bnd_ok = 1;
		bnd_pic = job.pic_seq;
		bnd_slice = job.slice_idx;
		bnd_next = job.prm.segment_addr + out.num_ctb;
	}
	res.num_ctb = out.num_ctb;
	res.ctus = out.ctus;
	res.cus = out.cus;
	res.tus = out.tus;
	res.coded_sb = out.coded_sb;
	res.bins_ctx = out.bins_ctx;
	res.bins_bypass = out.bins_bypass;
	res.bins_term = out.bins_term;
	res.ctu_rec_max = ctu_rec_max;
	res.ticks_wait_data = ticks_wait_data;
	res.ticks_wait_rec = ticks_wait_rec;
	res.ticks_wait_col = ticks_wait_col;
	res.ticks_wait_bnd = ticks_wait_bnd;
	res.ticks_wait_prog = ticks_wait_prog;
	res.prog_polls = prog_polls;
	res.prog_puts = prog_puts;
	if (r < 0)
		return prog_timeout ? HEVC_ERES_TIMEOUT : out_full ? HEVC_ERES_REC_FULL : HEVC_ERES_PARSE;
	return HEVC_ERES_OK;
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

/* the stack has reached below stack_low when the cleared area under it holds anything but zeros there */
static void stack_scan(void)
{
	const vec_uint4 *p = (const vec_uint4 *)(((uintptr_t)_end + 15) & ~(uintptr_t)15);
	const vec_uint4 *lim = (const vec_uint4 *)(uintptr_t)stack_low;

	/* (eight quadwords a step while they are zeros below lim - one branch to mispredict per eight - then one by
	   one: the same first quadword that is not zeros, or lim) */
	while (p + 8 <= lim && !spu_extract(spu_orx(p[0] | p[1] | p[2] | p[3] | p[4] | p[5] | p[6] | p[7]), 0))
		p += 8;
	while (p < lim && !spu_extract(spu_orx(*p), 0))
		p++;
	stack_low = (uint32_t)(uintptr_t)p;
	res.stack_low = stack_low;
	res.ls_end = (uint32_t)(uintptr_t)_end;
}
#else
static void clear_local_store(void)          /* (the Mac simulation: statics start as zeros) */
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
	if (ea % 16 != 0) {                          /* a DMA from there would stop the SPU with an alignment exception */
		spu_thread_throw_event(THP_EVENT_PORT, THP_ANSWER(0, HEVC_ERES_BAD_ADDR), 0);
		t_done = spu_read_decrementer();
		return;
	}
	mfc_get(&job, ea, HEVC_EJOB_HEAD, TAG_JOB, 0, 0);
	wait_tags(1u << TAG_JOB);
	if (job.result_ea % 128 != 0 || job.result_ea == 0) {
		spu_thread_throw_event(THP_EVENT_PORT, THP_ANSWER(job.seq, HEVC_ERES_BAD_ADDR), 0);
		t_done = spu_read_decrementer();
		return;
	}
	if (job.n_entry && job.n_entry <= HEVC_MAX_ENTRY) {
		mfc_get(job.entry, ea + HEVC_EJOB_HEAD, (job.n_entry * 4 + 15) & ~15u, TAG_JOB, 0, 0);
		wait_tags(1u << TAG_JOB);
	}
	memset(&res, 0, sizeof(res));
	res.ticks_idle = t_done - start;
	status = (uint32_t)run_job();
	end = spu_read_decrementer();
	res.magic = HEVC_ERES_MAGIC;
	res.seq = job.seq;
	res.status = status;
	res.code = err.code;
	memcpy(res.msg, err.msg, sizeof(res.msg) - 1);
	res.ticks_total = start - end;               /* the decrementer counts down */
	res.ticks_answer = t_answer;
	res.jobs = jobs;
	stack_scan();
	mfc_put(&res, job.result_ea, sizeof(res), TAG_JOB, 0, 0);
	wait_tags(1u << TAG_JOB);                    /* everything of the job is in main memory before the answer */
	/* thrown, not sent: send_event would wait for lv2's reply in the inbound mailbox */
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
	/* on the console the decrementer only runs once written (TEE PS3 Live, 2026-11-04) */
	spu_write_decrementer(0xFFFFFFFFu);
	hevc_ctu_tables();
	t_done = spu_read_decrementer();
	for (;;) {
		const uint32_t ea = spu_read_in_mbox();

		if (ea == 0)
			break;                               /* the stop word */
		spe_take_job(ea, spu_read_decrementer());
	}
	spu_thread_exit((int)jobs);
	return 0;
}
