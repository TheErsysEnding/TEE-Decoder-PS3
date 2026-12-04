/* TEE HEVC - unit test of the CABAC engine (hevc_cabac.c) against a literal, clause-by-clause reference engine.
 *
 *  1. context initialisation (9.3.2.2): for every initType and SliceQpY (and clipped values outside 0..51) every context
 *     variable equals the spec's formula evaluated here, with pStateIdx 0..62 and valMps 0..1; initType per slice type
 *  2. random data, random operation sequences: DecodeDecision with random context indices (random initType / QP),
 *     DecodeBypass, multi-bin bypass, DecodeTerminate, re-initialisation at a later byte after a terminate bin 1 (as at
 *     a substream entry point or after PCM samples): the production engine and the reference agree on every bin, on
 *     every context state and on the bit position (bits read into ivlOffset) after every terminate bin
 *  3. round trip: a reference CABAC encoder (the arithmetic coder 9.3.4.3 decodes; encoding as in H.264 9.3.4.2 and the
 *     HM: EncodeDecision, EncodeBypass, EncodeTerminate with EncodeFlush) writes random bins in several substreams with
 *     byte_alignment() between them; both decoders return the bins written, and at each terminate bin 1 the last bit
 *     read is the flush's final 1 bit, followed by zero bits to the byte boundary, in the substream's last byte - the
 *     end-of-substream rule hevc_ctu.c checks
 * Prints CABAC TESTS PASS when everything agrees. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hevc.h"
#include "hevc_cabac.h"

static int failures;
#define CHECK(cond, ...)                                                                                              \
	do {                                                                                                          \
		if (!(cond)) {                                                                                        \
			if (failures++ < 20) {                                                                        \
				printf("FAIL %s:%d: ", __FILE__, __LINE__);                                           \
				printf(__VA_ARGS__);                                                                  \
				printf("\n");                                                                         \
			}                                                                                             \
		}                                                                                                     \
	} while (0)

/* ---- deterministic random numbers (xorshift64*) -------------------------------------------------------------------- */
static uint64_t rng_state = 0x9E3779B97F4A7C15ull;

static uint32_t rnd(void)
{
	rng_state ^= rng_state >> 12;
	rng_state ^= rng_state << 25;
	rng_state ^= rng_state >> 27;
	return (uint32_t)((rng_state * 0x2545F4914F6CDD1Dull) >> 32);
}

static uint32_t rnd_n(uint32_t n)
{
	return n ? rnd() % n : 0;
}

/* ---- the reference: context variables and arithmetic decoder exactly as written in the spec ---------------------------- */
typedef struct {
	int pStateIdx, valMps;
} ref_ctx;

/* 9.3.2.2 */
static void ref_init_context(ref_ctx *c, int initValue, int SliceQpY)
{
	const int slopeIdx = initValue >> 4;
	const int offsetIdx = initValue & 15;
	const int m = slopeIdx * 5 - 45;
	const int n = (offsetIdx << 3) - 16;
	const int qp = SliceQpY < 0 ? 0 : SliceQpY > 51 ? 51 : SliceQpY;           /* Clip3(0, 51, SliceQpY) */
	const int prod = m * qp;
	/* ">>" of the spec: arithmetic right shift (two's complement), written out as floor division */
	const int shifted = prod >= 0 ? prod / 16 : -((-prod + 15) / 16);
	int preCtxState = shifted + n;

	preCtxState = preCtxState < 1 ? 1 : preCtxState > 126 ? 126 : preCtxState; /* Clip3(1, 126, ...) */
	c->valMps = preCtxState <= 63 ? 0 : 1;
	c->pStateIdx = c->valMps ? (preCtxState - 64) : (63 - preCtxState);
}

typedef struct {
	const uint8_t *data;
	uint32_t len;                            /* bytes; read_bits past the end returns 0 bits */
	uint32_t bitpos;                         /* the bitstream pointer (bits read since the start of data) */
	uint32_t ivlCurrRange, ivlOffset;
} ref_engine;

static uint32_t read_bits(ref_engine *e, int n)
{
	uint32_t v = 0;

	for (int i = 0; i < n; i++) {
		const uint32_t p = e->bitpos++;
		const uint32_t b = p >> 3 < e->len ? (uint32_t)(e->data[p >> 3] >> (7 - (p & 7))) & 1 : 0;

		v = v << 1 | b;
	}
	return v;
}

/* 9.3.2.5: returns -1 for the forbidden ivlOffset 510 / 511 */
static int ref_start(ref_engine *e, const uint8_t *data, uint32_t len, uint32_t bitpos)
{
	e->data = data;
	e->len = len;
	e->bitpos = bitpos;
	e->ivlCurrRange = 510;
	e->ivlOffset = read_bits(e, 9);
	return e->ivlOffset == 510 || e->ivlOffset == 511 ? -1 : 0;
}

/* 9.3.4.3.3 RenormD */
static void ref_renorm(ref_engine *e)
{
	while (e->ivlCurrRange < 256) {
		e->ivlCurrRange = e->ivlCurrRange << 1;
		e->ivlOffset = e->ivlOffset << 1;
		e->ivlOffset = e->ivlOffset | read_bits(e, 1);
	}
}

/* 9.3.4.3.2 DecodeDecision */
static int ref_decision(ref_engine *e, ref_ctx *c)
{
	const int qRangeIdx = (e->ivlCurrRange >> 6) & 3;
	const uint32_t ivlLpsRange = hevc_cabac_range_tab_lps[c->pStateIdx][qRangeIdx];
	int binVal;

	e->ivlCurrRange = e->ivlCurrRange - ivlLpsRange;
	if (e->ivlOffset >= e->ivlCurrRange) {
		binVal = !c->valMps;
		e->ivlOffset = e->ivlOffset - e->ivlCurrRange;
		e->ivlCurrRange = ivlLpsRange;
		if (c->pStateIdx == 0)
			c->valMps = 1 - c->valMps;
		c->pStateIdx = hevc_cabac_trans_idx_lps[c->pStateIdx];
	} else {
		binVal = c->valMps;
		c->pStateIdx = hevc_cabac_trans_idx_mps[c->pStateIdx];
	}
	ref_renorm(e);
	return binVal;
}

/* 9.3.4.3.4 DecodeBypass */
static int ref_bypass(ref_engine *e)
{
	e->ivlOffset = e->ivlOffset << 1;
	e->ivlOffset = e->ivlOffset | read_bits(e, 1);
	if (e->ivlOffset >= e->ivlCurrRange) {
		e->ivlOffset = e->ivlOffset - e->ivlCurrRange;
		return 1;
	}
	return 0;
}

/* 9.3.4.3.5 DecodeTerminate */
static int ref_terminate(ref_engine *e)
{
	e->ivlCurrRange = e->ivlCurrRange - 2;
	if (e->ivlOffset >= e->ivlCurrRange)
		return 1;                        /* no renormalisation, the CABAC parsing process is finished */
	ref_renorm(e);
	return 0;
}

/* ---- 1. context initialisation ------------------------------------------------------------------------------------- */
static void test_init(void)
{
	uint8_t ctx[HEVC_CTX_ALLOC];
	long checked = 0;

	CHECK(hevc_cabac_init_type(HEVC_SLICE_I, 0) == 0 && hevc_cabac_init_type(HEVC_SLICE_I, 1) == 0, "initType I");
	CHECK(hevc_cabac_init_type(HEVC_SLICE_P, 0) == 1 && hevc_cabac_init_type(HEVC_SLICE_P, 1) == 2, "initType P");
	CHECK(hevc_cabac_init_type(HEVC_SLICE_B, 0) == 2 && hevc_cabac_init_type(HEVC_SLICE_B, 1) == 1, "initType B");
	for (int t = 0; t < 3; t++)
		for (int qp = -12; qp <= 63; qp++) {
			hevc_cabac_init_contexts(ctx, t, qp);
			for (int i = 0; i < HEVC_CTX_N; i++) {
				ref_ctx r;
				const int iv = hevc_cabac_init_value(t, i);

				CHECK(iv >= 0 && iv <= 255, "initValue of ctx %d initType %d", i, t);
				ref_init_context(&r, iv, qp);
				CHECK((ctx[i] >> 1) == r.pStateIdx && (ctx[i] & 1) == r.valMps,
				      "init ctx %d initType %d QP %d: state %d/%d, reference %d/%d", i, t, qp, ctx[i] >> 1,
				      ctx[i] & 1, r.pStateIdx, r.valMps);
				CHECK(r.pStateIdx >= 0 && r.pStateIdx <= 62 && (r.valMps == 0 || r.valMps == 1),
				      "init ctx %d initType %d QP %d out of range: %d/%d", i, t, qp, r.pStateIdx, r.valMps);
				CHECK((ctx[i] >> 1) <= 62, "production state %d", ctx[i]);
				checked++;
			}
			for (int i = HEVC_CTX_N; i < HEVC_CTX_ALLOC; i++)
				CHECK(ctx[i] == 0, "padding context %d", i);
		}
	/* the engine tables follow the spec's tables */
	hevc_cabac_tables();
	for (int s = 0; s < 128; s++) {
		const int p = s >> 1, m = s & 1;

		for (int q = 0; q < 4; q++)
			CHECK(hevc_cabac_lps[s][q] == (uint32_t)hevc_cabac_range_tab_lps[p][q] << 23, "lps table %d %d", s, q);
		CHECK(hevc_cabac_next[s][1] == (hevc_cabac_trans_idx_mps[p] << 1 | m), "next MPS %d", s);
		CHECK(hevc_cabac_next[s][0] == (hevc_cabac_trans_idx_lps[p] << 1 | (p == 0 ? 1 - m : m)), "next LPS %d", s);
	}
	printf("context initialisation: %ld context values checked (3 initTypes, SliceQpY -12..63)\n", checked);
}

/* ---- 2. random data, random operations ------------------------------------------------------------------------------ */
static long n_dec, n_byp, n_term, n_restart;

static void compare_ctx(const uint8_t *ctx, const ref_ctx *rc, int i, const char *where)
{
	CHECK((ctx[i] >> 1) == rc[i].pStateIdx && (ctx[i] & 1) == rc[i].valMps, "%s: context %d state %d/%d, reference %d/%d",
	      where, i, ctx[i] >> 1, ctx[i] & 1, rc[i].pStateIdx, rc[i].valMps);
}

static void test_random(int streams)
{
	static uint8_t buf[8192];

	for (int it = 0; it < streams && failures == 0; it++) {
		const uint32_t len = 1 + rnd_n(it % 7 == 0 ? 8 : it % 3 == 0 ? 600 : sizeof(buf));
		const int init_type = (int)rnd_n(3), qp = (int)rnd_n(52);
		const int bias = (int)rnd_n(4);   /* 0: random bytes, 1: mostly zero, 2: mostly 0xFF, 3: sparse bits */
		uint8_t ctx[HEVC_CTX_ALLOC];
		ref_ctx rc[HEVC_CTX_N];
		hevc_cabac c;
		ref_engine r;
		uint32_t base = 0;
		int ops, ok_p, ok_r;

		for (uint32_t i = 0; i < len; i++) {
			uint32_t b = rnd() & 0xFF;

			if (bias == 1)
				b = rnd_n(8) == 0 ? b : 0;
			else if (bias == 2)
				b = rnd_n(8) == 0 ? b : 0xFF;
			else if (bias == 3)
				b = 1u << rnd_n(8) & (rnd_n(2) ? 0xFF : 0);
			buf[i] = (uint8_t)b;
		}
		hevc_cabac_init_contexts(ctx, init_type, qp);
		for (int i = 0; i < HEVC_CTX_N; i++)
			ref_init_context(&rc[i], hevc_cabac_init_value(init_type, i), qp);
		memset(&c, 0, sizeof(c));
		ok_p = hevc_cabac_start(&c, buf, len);
		ok_r = ref_start(&r, buf, len, 0);
		CHECK(ok_p == ok_r, "start: production %d, reference %d", ok_p, ok_r);
		if (ok_r < 0)
			continue;
		ops = 1 + (int)rnd_n(it % 5 == 0 ? 100 : 20000);
		for (int op = 0; op < ops && failures == 0; op++) {
			const uint32_t kind = rnd_n(100);

			if (kind < 70) {                                   /* DecodeDecision */
				const int i = (int)rnd_n(HEVC_CTX_N);
				const int bp = hevc_cabac_decision(&c, &ctx[i]), br = ref_decision(&r, &rc[i]);

				CHECK(bp == br, "stream %d op %d: decision bin %d, reference %d", it, op, bp, br);
				compare_ctx(ctx, rc, i, "decision");
				n_dec++;
			} else if (kind < 88) {                            /* DecodeBypass */
				const int bp = hevc_cabac_bypass(&c), br = ref_bypass(&r);

				CHECK(bp == br, "stream %d op %d: bypass bin %d, reference %d", it, op, bp, br);
				n_byp++;
			} else if (kind < 98) {                            /* n bypass bins at once */
				const int nb = (int)rnd_n(33);
				const uint32_t vp = hevc_cabac_bypass_bits(&c, nb);
				uint32_t vr = 0;

				for (int j = 0; j < nb; j++)
					vr = vr << 1 | (uint32_t)ref_bypass(&r);
				CHECK(vp == vr, "stream %d op %d: %d bypass bins %08x, reference %08x", it, op, nb, vp, vr);
				n_byp += nb;
			} else {                                           /* DecodeTerminate */
				const int bp = hevc_cabac_terminate(&c), br = ref_terminate(&r);

				CHECK(bp == br, "stream %d op %d: terminate bin %d, reference %d", it, op, bp, br);
				n_term++;
				if (bp == 1 && br == 1) {
					/* the bits read into ivlOffset agree; restart at a later byte (substream / after PCM) */
					const uint32_t pos = base * 8 + hevc_cabac_bitpos(&c);

					CHECK(pos == r.bitpos, "stream %d op %d: bit position %u, reference %u", it, op, pos,
					      r.bitpos);
					base = (r.bitpos + 7) / 8 + rnd_n(40);
					if (base >= len)
						break;
					ok_p = hevc_cabac_start(&c, buf + base, len - base);
					ok_r = ref_start(&r, buf, len, base * 8);
					CHECK(ok_p == ok_r, "restart: production %d, reference %d", ok_p, ok_r);
					if (ok_r < 0)
						break;
					n_restart++;
				}
			}
			if (failures == 0 && (op & 255) == 0)
				CHECK(base * 8 + hevc_cabac_bitpos(&c) == r.bitpos, "stream %d op %d: position %u, reference %u",
				      it, op, base * 8 + hevc_cabac_bitpos(&c), r.bitpos);
		}
		CHECK(c.n_ctx + c.n_byp + c.n_term > 0 || ops == 0, "bin counters");
	}
	printf("random streams: %ld decisions, %ld bypass bins, %ld terminate bins, %ld restarts agree\n", n_dec, n_byp,
	       n_term, n_restart);
}

/* ---- 3. round trip through a reference encoder ------------------------------------------------------------------- */
typedef struct {
	uint8_t *out;
	uint32_t cap, bits;                      /* bits written */
	uint32_t low, range;
	int first_bit, outstanding;
} ref_encoder;

static void put_raw(ref_encoder *e, int b)
{
	if (e->bits < e->cap * 8) {
		if (b)
			e->out[e->bits >> 3] |= (uint8_t)(0x80 >> (e->bits & 7));
		else
			e->out[e->bits >> 3] &= (uint8_t)~(0x80 >> (e->bits & 7));
	}
	e->bits++;
}

static void put_bit(ref_encoder *e, int b)
{
	if (e->first_bit)
		e->first_bit = 0;
	else
		put_raw(e, b);
	while (e->outstanding > 0) {
		put_raw(e, 1 - b);
		e->outstanding--;
	}
}

static void enc_init(ref_encoder *e)
{
	e->low = 0;
	e->range = 510;
	e->first_bit = 1;
	e->outstanding = 0;
}

static void enc_renorm(ref_encoder *e)
{
	while (e->range < 256) {
		if (e->low < 256) {
			put_bit(e, 0);
		} else if (e->low >= 512) {
			e->low -= 512;
			put_bit(e, 1);
		} else {
			e->low -= 256;
			e->outstanding++;
		}
		e->range <<= 1;
		e->low <<= 1;
	}
}

static void enc_decision(ref_encoder *e, ref_ctx *c, int bin)
{
	const uint32_t lps = hevc_cabac_range_tab_lps[c->pStateIdx][(e->range >> 6) & 3];

	e->range -= lps;
	if (bin != c->valMps) {
		e->low += e->range;
		e->range = lps;
		if (c->pStateIdx == 0)
			c->valMps = 1 - c->valMps;
		c->pStateIdx = hevc_cabac_trans_idx_lps[c->pStateIdx];
	} else {
		c->pStateIdx = hevc_cabac_trans_idx_mps[c->pStateIdx];
	}
	enc_renorm(e);
}

static void enc_bypass(ref_encoder *e, int bin)
{
	e->low <<= 1;
	if (bin)
		e->low += e->range;
	if (e->low >= 1024) {
		put_bit(e, 1);
		e->low -= 1024;
	} else if (e->low < 512) {
		put_bit(e, 0);
	} else {
		e->low -= 512;
		e->outstanding++;
	}
}

static void enc_terminate(ref_encoder *e, int bin)
{
	e->range -= 2;
	if (bin) {
		e->low += e->range;
		/* EncodeFlush: the last bit written is 1 (rbsp_stop_one_bit / alignment_bit_equal_to_one) */
		e->range = 2;
		enc_renorm(e);
		put_bit(e, (e->low >> 9) & 1);
		put_raw(e, (e->low >> 8) & 1);
		put_raw(e, 1);
	} else {
		enc_renorm(e);
	}
}

typedef struct {
	uint8_t kind, ctx, bin;                  /* kind 0 decision, 1 bypass, 2 terminate */
} op_t;

static void test_roundtrip(int streams)
{
	static uint8_t buf[65536];
	static op_t ops[40000];
	static uint32_t sub_end[64];
	long bins = 0, subs = 0;

	for (int it = 0; it < streams && failures == 0; it++) {
		const int init_type = (int)rnd_n(3), qp = (int)rnd_n(52), nsub = 1 + (int)rnd_n(6);
		ref_ctx ec[HEVC_CTX_N], dc[HEVC_CTX_N];
		uint8_t ctx[HEVC_CTX_ALLOC];
		ref_encoder e;
		int nops = 0, sub_ops[64];

		memset(buf, 0, sizeof(buf));
		memset(&e, 0, sizeof(e));
		e.out = buf;
		e.cap = sizeof(buf);
		for (int i = 0; i < HEVC_CTX_N; i++)
			ref_init_context(&ec[i], hevc_cabac_init_value(init_type, i), qp);
		/* skewed bins (mostly the MPS of a context) give long renormalisation runs and outstanding bits */
		for (int k = 0; k < nsub; k++) {
			const int n = (int)rnd_n(it % 4 == 0 ? 50 : 4000);

			enc_init(&e);
			for (int j = 0; j < n && nops < 39000; j++) {
				op_t *o = &ops[nops++];
				const uint32_t kind = rnd_n(100);

				if (kind < 75) {
					o->kind = 0;
					o->ctx = (uint8_t)rnd_n(HEVC_CTX_N);
					o->bin = (uint8_t)(rnd_n(10) < 8 ? ec[o->ctx].valMps : rnd_n(2));
					enc_decision(&e, &ec[o->ctx], o->bin);
				} else if (kind < 98) {
					o->kind = 1;
					o->bin = (uint8_t)rnd_n(2);
					enc_bypass(&e, o->bin);
				} else {
					o->kind = 2;
					o->bin = 0;
					enc_terminate(&e, 0);
				}
			}
			ops[nops].kind = 2;                  /* end_of_subset_one_bit / end_of_slice_segment_flag */
			ops[nops].bin = 1;
			nops++;
			enc_terminate(&e, 1);
			while (e.bits & 7)                   /* byte_alignment(): alignment_bit_equal_to_zero */
				put_raw(&e, 0);
			sub_end[k] = e.bits >> 3;
			sub_ops[k] = nops;
		}
		/* decode the substreams with both engines */
		hevc_cabac_init_contexts(ctx, init_type, qp);
		for (int i = 0; i < HEVC_CTX_N; i++)
			ref_init_context(&dc[i], hevc_cabac_init_value(init_type, i), qp);
		{
			int o = 0;

			for (int k = 0; k < nsub && failures == 0; k++) {
				const uint32_t start = k ? sub_end[k - 1] : 0, len = sub_end[k] - start;
				hevc_cabac c;
				ref_engine r;

				memset(&c, 0, sizeof(c));
				CHECK(hevc_cabac_start(&c, buf + start, len) == 0, "round trip start");
				CHECK(ref_start(&r, buf + start, len, 0) == 0, "round trip reference start");
				for (; o < sub_ops[k] && failures == 0; o++) {
					const op_t *p = &ops[o];
					int bp, br;

					if (p->kind == 0) {
						bp = hevc_cabac_decision(&c, &ctx[p->ctx]);
						br = ref_decision(&r, &dc[p->ctx]);
						compare_ctx(ctx, dc, p->ctx, "round trip");
					} else if (p->kind == 1) {
						bp = hevc_cabac_bypass(&c);
						br = ref_bypass(&r);
					} else {
						bp = hevc_cabac_terminate(&c);
						br = ref_terminate(&r);
					}
					CHECK(bp == p->bin && br == p->bin, "round trip %d op %d kind %d: bin %d, decoded %d / %d", it,
					      o, p->kind, p->bin, bp, br);
					bins++;
				}
				/* after the terminate bin 1: the last bit read is the flush's 1, then zeros to the byte end,
				   and that byte is the last one of the substream */
				{
					const uint32_t pos = hevc_cabac_bitpos(&c), b = (pos - 1) >> 3;

					CHECK(pos == r.bitpos, "round trip %d substream %d: position %u, reference %u", it, k, pos,
					      r.bitpos);
					CHECK(b + 1 == len, "round trip %d substream %d: last bit read in byte %u of %u", it, k, b,
					      len);
					CHECK(((unsigned)buf[start + b] << ((pos - 1) & 7) & 0xFF) == 0x80,
					      "round trip %d substream %d: stop pattern %02x at bit %u", it, k, buf[start + b],
					      (pos - 1) & 7);
				}
				subs++;
			}
		}
	}
	printf("round trip: %ld bins in %ld substreams decoded as encoded, every substream ends at its last byte\n", bins,
	       subs);
}

int main(void)
{
	test_init();
	test_random(3000);
	test_roundtrip(400);
	if (failures) {
		printf("%d failures\n", failures);
		return 1;
	}
	printf("CABAC TESTS PASS\n");
	return 0;
}
