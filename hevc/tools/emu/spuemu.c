/* spuemu - TEE HEVC: the SPU entropy program (a compiled SPU ELF) on one dumped picture in a C port of TEE VP9's SPU
 * emulator (copies in this folder: spusim.py of leaf 2.3.1, p1emu.py of leaf 2.3.3, fullemu3.py of leaf 3.3).
 *
 * The timing model is TEE VP9's, instruction for instruction (p1emu.run_loop / fullemu3.run_loop): in-order issue;
 * two instructions issue in one cycle when the first is an even-pipe instruction at an address = 0 mod 8, the second
 * an odd-pipe one at the next address, neither waits on an operand and the second does not read the first's result;
 * latencies FX2 2, FX3 4, BO 4, FP7 7, SHUF 4, LS 6 (channels too), branches 1; a taken branch without a matching hint
 * (or a hinted branch not taken) costs 18 cycles, a hint closer than 11 cycles to its branch the rest of those 11.
 * Not modelled: instruction fetch, DMA timing (every DMA is complete when issued, every tag wait returns at once).
 * The cycles of an instruction (for the profile) are the cycles from its issue to the next issue, as fullemu3's prof.
 * hevc/tools/emu/entemu.py runs the same jobs in TEE's Python model; emu_entropy.mjs selftest compares the two.
 *
 * Main memory is modelled (sparse pages): the dump's blocks are loaded, every PUT writes, every GET reads; a DMA must
 * keep the MFC's rules (size, alignment) and lie inside one of the dump's regions. The program runs from main() (its
 * start-up: clearing the local store, the tables) to its mailbox read; every read of the inbound mailbox hands it the
 * next job (its blocks loaded into main memory first), the read after the last job ends the run. A job's cycles are
 * those from its mailbox read to the next one (the console's ticks_total and a little more: the answer, the loop).
 *
 * Then the outputs against the dump's expectation (the Mac model's): the picture's records, its TMVP motion, the bins.
 *
 *   spuemu ELF.dis ELF.nm ELF.bin DUMP.hejd OUT.json [--prof FILE] [--out FILE] [--max-steps N] [--trace N FILE]
 *     ELF.dis: spu-objdump -d of the ELF, ELF.nm: spu-nm -S of the ELF
 *     --prof FILE: per instruction address "addr cycles count penalty stall" (hex addr, decimal), job cycles only
 *     --out FILE: what the program wrote: the picture's records (as many bytes as its answers count), then its TMVP
 *       motion (the dump's size), then per job the result words that do not depend on time (hevc_eres bytes 16 .. 55:
 *       num_ctb, rec_bytes, ctus, cus, tus, coded_sb, bins, ctu_rec_max) - the outputs a later program must repeat
 *     --trace N FILE: the first N instructions from main's start, each "pc register" (the destination after it)
 * Exit 0 when the outputs are equal and nothing went wrong, 1 otherwise; 2 for a usage or input error. */
#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define LS_SIZE   262144u
#define LS_MASK   (LS_SIZE - 1)
#define NINS      (LS_SIZE / 4)
#define STOP_PC   0x3FF80u
#define JOB_EA    0x0F000000u                /* the jobs' addresses as the mailbox carries them (32 bits) */
#define BR_PENALTY 18
#define HINT_MIN  11
#define M32       0xFFFFFFFFu

typedef unsigned __int128 u128;

static void die(const char *fmt, ...) __attribute__((noreturn, format(printf, 1, 2)));
static void die(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	fprintf(stderr, "spuemu: ");
	vfprintf(stderr, fmt, ap);
	fprintf(stderr, "\n");
	va_end(ap);
	exit(2);
}

/* ---- the instruction set: mnemonics, pipes, latencies (spusim.py's sets, p1emu.py's additions) ----------------- */
#define OPS(X) \
	X(a) X(ah) X(ai) X(ahi) X(sf) X(sfh) X(sfi) X(sfhi) X(and) X(andc) X(andi) X(andhi) X(andbi) X(or) X(orc) X(ori) \
	X(orhi) X(orbi) X(xor) X(xori) X(xorhi) X(xorbi) X(nand) X(nor) X(eqv) X(selb) X(ceq) X(ceqh) X(ceqb) X(ceqi) \
	X(ceqhi) X(ceqbi) X(cgt) X(cgth) X(cgtb) X(cgti) X(cgthi) X(cgtbi) X(clgt) X(clgth) X(clgtb) X(clgti) X(clgthi) \
	X(clgtbi) X(il) X(ilh) X(ilhu) X(ila) X(iohl) X(xsbh) X(xshw) X(xswd) X(addx) X(cg) X(cgx) X(sfx) X(bg) X(bgx) \
	X(nop) X(clz) \
	X(shl) X(shlh) X(shli) X(shlhi) X(rot) X(roth) X(roti) X(rothi) X(rotm) X(rothm) X(rotmi) X(rothmi) X(rotma) \
	X(rotmah) X(rotmai) X(rotmahi) \
	X(cntb) X(absdb) X(avgb) X(sumb) \
	X(mpy) X(mpyu) X(mpyi) X(mpyui) X(mpya) X(mpyh) X(mpys) X(mpyhh) X(mpyhha) X(mpyhhu) X(mpyhhau) \
	X(shufb) X(shlqbi) X(shlqbii) X(shlqby) X(shlqbyi) X(shlqbybi) X(rotqbi) X(rotqbii) X(rotqby) X(rotqbyi) \
	X(rotqbybi) X(rotqmbi) X(rotqmbii) X(rotqmby) X(rotqmbyi) X(rotqmbybi) X(cbd) X(cbx) X(chd) X(chx) X(cwd) X(cwx) \
	X(cdd) X(cdx) X(fsm) X(fsmb) X(fsmh) X(fsmbi) X(gb) X(gbb) X(gbh) X(orx) \
	X(lqd) X(lqx) X(lqa) X(lqr) X(stqd) X(stqx) X(stqa) X(stqr) X(rdch) X(wrch) X(rchcnt) \
	X(br) X(bra) X(brsl) X(brasl) X(bi) X(bisl) X(brz) X(brnz) X(brhz) X(brhnz) X(biz) X(binz) X(bihz) X(bihnz) \
	X(hbr) X(hbra) X(hbrr) X(hbrp) X(lnop) X(stop) X(sync) X(dsync) X(heq) X(heqi)

#define ENUM_OP(n) OP_##n,
enum { OP_NONE = 0, OPS(ENUM_OP) OP_COUNT };
#define NAME_OP(n) #n,
static const char *const op_names[] = { "?", OPS(NAME_OP) };

static const char *const set_fx2 = " a ah ai ahi sf sfh sfi sfhi and andc andi andhi andbi or orc ori orhi orbi xor xori "
	"xorhi xorbi nand nor eqv selb ceq ceqh ceqb ceqi ceqhi ceqbi cgt cgth cgtb cgti cgthi cgtbi clgt clgth clgtb "
	"clgti clgthi clgtbi il ilh ilhu ila iohl xsbh xshw xswd addx cg cgx sfx bg bgx nop clz ";
static const char *const set_fx3 = " shl shlh shli shlhi rot roth roti rothi rotm rothm rotmi rothmi rotma rotmah rotmai "
	"rotmahi ";
static const char *const set_bo = " cntb absdb avgb sumb ";
static const char *const set_fp7 = " mpy mpyu mpyi mpyui mpya mpyh mpys mpyhh mpyhha mpyhhu mpyhhau ";
static const char *const set_shuf = " shufb shlqbi shlqbii shlqby shlqbyi shlqbybi rotqbi rotqbii rotqby rotqbyi "
	"rotqbybi rotqmbi rotqmbii rotqmby rotqmbyi rotqmbybi cbd cbx chd chx cwd cwx cdd cdx fsm fsmb fsmh fsmbi gb gbb "
	"gbh orx ";
static const char *const set_lsi = " lqd lqx lqa lqr stqd stqx stqa stqr rdch wrch rchcnt ";
static const char *const set_bri = " br bra brsl brasl bi bisl brz brnz brhz brhnz biz binz bihz bihnz hbr hbra hbrr "
	"hbrp lnop stop sync dsync heq heqi ";

static int in_set(const char *set, const char *m)
{
	char k[40];

	snprintf(k, sizeof(k), " %s ", m);
	return strstr(set, k) != NULL;
}

enum { PIPE_E = 0, PIPE_O = 1 };
enum { K_NONE = 0, K_BRANCH = 1, K_HINT = 2 };

typedef struct {
	uint16_t op;
	uint8_t valid, pipe, lat, kind;
	uint8_t nops;
	char ot[4];                              /* operand types: r register, c channel, a address, m memory, i immediate */
	int32_t ov[4];                           /* value: register / channel / address / offset / immediate */
	uint8_t ob[4];                           /* base register of an 'm' operand */
	uint8_t nd, ns, d, s[4];                 /* the timing model's destination and sources (spusim.regs) */
	uint32_t addr;
} ins_t;

static ins_t prog[NINS];

static int op_lookup(const char *m)
{
	for (int i = 1; i < OP_COUNT; i++)
		if (!strcmp(op_names[i], m))
			return i;
	return OP_NONE;
}

/* spusim.SPU.regs with p1emu.Emu.regs's overrides */
static void set_regs(ins_t *I, const char *m)
{
	int nd = 0, ns = 0;
	uint8_t d = 0, s[4] = { 0, 0, 0, 0 };
#define R(k) ((uint8_t)I->ov[k])
#define SRC(x) (ns < 4 ? (void)(s[ns++] = (uint8_t)(x)) : (void)0)
	const int o = I->op;

	if (o == OP_wrch) {
		SRC(R(1));
	} else if (o == OP_rdch || o == OP_rchcnt) {
		d = R(0), nd = 1;
	} else if (o == OP_heq) {
		SRC(R(1)), SRC(R(2));
	} else if (o == OP_heqi) {
		SRC(R(1));
	} else if (o == OP_addx || o == OP_sfx) {
		d = R(0), nd = 1;
		SRC(R(1)), SRC(R(2)), SRC(R(0));
	} else if (o == OP_stqd) {
		SRC(R(0)), SRC(I->ob[1]);
	} else if (o == OP_stqx) {
		SRC(R(0)), SRC(R(1)), SRC(R(2));
	} else if (o == OP_stqr || o == OP_stqa) {
		SRC(R(0));
	} else if (o == OP_lqd || o == OP_cbd || o == OP_chd || o == OP_cwd || o == OP_cdd) {
		d = R(0), nd = 1;
		SRC(I->ob[1]);
	} else if (o == OP_lqr || o == OP_lqa || o == OP_il || o == OP_ilh || o == OP_ilhu || o == OP_ila || o == OP_fsmbi) {
		d = R(0), nd = 1;
	} else if (o == OP_iohl) {
		d = R(0), nd = 1;
		SRC(R(0));
	} else if (o == OP_br || o == OP_bra || o == OP_hbrr || o == OP_hbra || o == OP_hbrp || o == OP_lnop ||
	           o == OP_stop || o == OP_sync || o == OP_dsync || o == OP_nop) {
		/* nothing */
	} else if (o == OP_brsl || o == OP_brasl) {
		d = R(0), nd = 1;
	} else if (o == OP_brz || o == OP_brnz || o == OP_brhz || o == OP_brhnz || o == OP_bi) {
		SRC(R(0));
	} else if (o == OP_bisl) {
		d = R(0), nd = 1;
		SRC(R(1));
	} else if (o == OP_biz || o == OP_binz || o == OP_bihz || o == OP_bihnz) {
		SRC(R(0)), SRC(R(1));
	} else if (o == OP_hbr) {
		SRC(R(1));
	} else if (o == OP_mpyhha || o == OP_mpyhhau || o == OP_cgx || o == OP_bgx) {
		d = R(0), nd = 1;
		for (int k = 1; k < I->nops; k++)
			if (I->ot[k] == 'r')
				SRC(R(k));
		SRC(R(0));
	} else {
		d = R(0), nd = 1;
		for (int k = 1; k < I->nops; k++)
			if (I->ot[k] == 'r')
				SRC(R(k));
	}
	(void)m;
#undef R
#undef SRC
	I->nd = (uint8_t)nd;
	I->d = d;
	I->ns = (uint8_t)ns;
	memcpy(I->s, s, sizeof(s));
}

/* one line of spu-objdump -d (spusim.parse_dis) */
static void parse_line(char *line)
{
	char *p = line, *q, *mn, *rest;
	unsigned long addr;
	ins_t *I;
	int op;

	while (*p == ' ')
		p++;
	if (!isxdigit((unsigned char)*p))
		return;
	addr = strtoul(p, &q, 16);
	if (q == p || q[0] != ':' || q[1] != '\t')
		return;
	p = q + 2;
	/* 11 characters of hex bytes, then " \t" */
	if (strlen(p) < 13 || p[11] != ' ' || p[12] != '\t')
		return;
	for (int i = 0; i < 11; i++)
		if (!(isxdigit((unsigned char)p[i]) || p[i] == ' '))
			return;
	p += 13;
	mn = p;
	while (*p && !isspace((unsigned char)*p))
		p++;
	if (*p)
		*p++ = 0;
	while (*p && isspace((unsigned char)*p))
		p++;
	rest = p;
	if ((q = strchr(rest, '#')))
		*q = 0;
	for (q = rest + strlen(rest); q > rest && isspace((unsigned char)q[-1]);)
		*--q = 0;
	if (addr >= LS_SIZE || (addr & 3))
		die("instruction address %lx", addr);
	I = &prog[addr >> 2];
	memset(I, 0, sizeof(*I));
	I->addr = (uint32_t)addr;
	op = op_lookup(mn);
	I->op = (uint16_t)op;
	I->valid = 1;
	if (op == OP_NONE) {
		I->valid = 2;                        /* known to objdump, not to the model: an error when reached */
		return;
	}
	if (in_set(set_fx2, mn))
		I->pipe = PIPE_E, I->lat = 2;
	else if (in_set(set_fx3, mn) || in_set(set_bo, mn))
		I->pipe = PIPE_E, I->lat = 4;
	else if (in_set(set_fp7, mn))
		I->pipe = PIPE_E, I->lat = 7;
	else if (in_set(set_shuf, mn))
		I->pipe = PIPE_O, I->lat = 4;
	else if (in_set(set_lsi, mn))
		I->pipe = PIPE_O, I->lat = 6;
	else if (in_set(set_bri, mn))
		I->pipe = PIPE_O, I->lat = 1;
	else
		die("%s: no pipe", mn);
	if (op == OP_hbr || op == OP_hbra || op == OP_hbrr)
		I->kind = K_HINT;
	else if (op == OP_br || op == OP_bra || op == OP_brsl || op == OP_brasl || op == OP_bi || op == OP_bisl ||
	         op == OP_brz || op == OP_brnz || op == OP_brhz || op == OP_brhnz || op == OP_biz || op == OP_binz ||
	         op == OP_bihz || op == OP_bihnz)
		I->kind = K_BRANCH;
	/* the operands */
	if (*rest) {
		char *tok = rest;

		for (;;) {
			char *comma = strchr(tok, ','), *t = tok;
			int k = I->nops;

			if (comma)
				*comma = 0;
			while (*t == ' ')
				t++;
			if (k >= 4)
				die("too many operands at %lx", addr);
			if (!strncmp(t, "$ch", 3)) {
				I->ot[k] = 'c';
				I->ov[k] = atoi(t + 3);
			} else if (t[0] == '$') {
				I->ot[k] = 'r';
				I->ov[k] = atoi(t + 1);
				if (I->ov[k] < 0 || I->ov[k] > 127)
					die("register %s at %lx", t, addr);
			} else if (strchr(t, '<')) {
				I->ot[k] = 'a';
				I->ov[k] = (int32_t)strtol(t, NULL, 16);
			} else if (strchr(t, '(')) {
				char *par = strchr(t, '(');

				I->ot[k] = 'm';
				I->ov[k] = (int32_t)strtol(t, NULL, 10);
				if (par[1] != '$')
					die("memory operand %s at %lx", t, addr);
				I->ob[k] = (uint8_t)atoi(par + 2);
			} else {
				char *e;
				long v = strtol(t, &e, 10);

				if (*e == 0 && e != t) {
					I->ot[k] = 'i';
					I->ov[k] = (int32_t)v;
				} else {
					v = strtol(t, &e, 16);
					if (*e || e == t)
						die("operand '%s' at %lx", t, addr);
					I->ot[k] = 'a';
					I->ov[k] = (int32_t)v;
				}
			}
			I->nops++;
			if (!comma)
				break;
			tok = comma + 1;
		}
	}
	set_regs(I, mn);
}

static void load_dis(const char *path)
{
	FILE *f = fopen(path, "r");
	char line[1024];

	if (!f)
		die("cannot open %s", path);
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\n")] = 0;
		parse_line(line);
	}
	fclose(f);
}

/* ---- symbols (spu-nm -S) ------------------------------------------------------------------------------------------ */
typedef struct {
	uint32_t addr, size;
	char name[96];
	char type;
} sym_t;

static sym_t *syms;
static int nsyms;
static sym_t **funcs;                          /* text symbols with a size, by address */
static int nfuncs;
static int32_t *func_of;                       /* [NINS] index into funcs, -1 */
static int32_t *func_start;                    /* [NINS] the function starting there, -1 */

static int cmp_sym(const void *a, const void *b)
{
	const sym_t *x = *(sym_t *const *)a, *y = *(sym_t *const *)b;

	return x->addr < y->addr ? -1 : x->addr > y->addr ? 1 : 0;
}

static void load_nm(const char *path)
{
	FILE *f = fopen(path, "r");
	char line[512];
	int cap = 1024;

	if (!f)
		die("cannot open %s", path);
	syms = calloc((size_t)cap, sizeof(*syms));
	while (fgets(line, sizeof(line), f)) {
		char a[64], b[64], c[64], d[128];
		const int n = sscanf(line, "%63s %63s %63s %127s", a, b, c, d);
		sym_t *s;

		if (nsyms == cap) {
			cap *= 2;
			syms = realloc(syms, (size_t)cap * sizeof(*syms));
		}
		s = &syms[nsyms];
		memset(s, 0, sizeof(*s));
		if (n == 4) {
			s->addr = (uint32_t)strtoul(a, NULL, 16);
			s->size = (uint32_t)strtoul(b, NULL, 16);
			s->type = c[0];
			snprintf(s->name, sizeof(s->name), "%s", d);
		} else if (n == 3) {
			s->addr = (uint32_t)strtoul(a, NULL, 16);
			s->type = b[0];
			snprintf(s->name, sizeof(s->name), "%s", c);
		} else {
			continue;
		}
		nsyms++;
	}
	fclose(f);
	funcs = calloc((size_t)nsyms + 1, sizeof(*funcs));
	for (int i = 0; i < nsyms; i++)
		if (syms[i].size && syms[i].addr < 0x30000 && strchr("tTwW", syms[i].type))
			funcs[nfuncs++] = &syms[i];
	qsort(funcs, (size_t)nfuncs, sizeof(*funcs), cmp_sym);
	func_of = malloc(sizeof(int32_t) * NINS);
	func_start = malloc(sizeof(int32_t) * NINS);
	for (uint32_t i = 0; i < NINS; i++)
		func_of[i] = func_start[i] = -1;
	for (int k = 0; k < nfuncs; k++) {
		const uint32_t a = funcs[k]->addr, e = a + funcs[k]->size;

		func_start[a >> 2] = k;
		for (uint32_t x = a; x < e && x < LS_SIZE; x += 4)
			func_of[x >> 2] = k;
	}
}

static const sym_t *sym_find(const char *name)
{
	for (int i = 0; i < nsyms; i++)
		if (!strcmp(syms[i].name, name))
			return &syms[i];
	return NULL;
}

/* ---- the local store and the registers ---------------------------------------------------------------------------- */
typedef struct {
	uint32_t w[4];                           /* w[0]: the preferred slot (the register's bytes 0 .. 3, big-endian) */
} q_t;

static uint8_t ls[LS_SIZE];
static q_t R[128];
static uint64_t ready[128];

static inline q_t lq(uint32_t a)
{
	q_t v;
	const uint8_t *p;

	a &= LS_MASK & ~15u;
	p = ls + a;
	for (int i = 0; i < 4; i++)
		v.w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
	return v;
}

static inline void sq(uint32_t a, q_t v)
{
	uint8_t *p;

	a &= LS_MASK & ~15u;
	p = ls + a;
	for (int i = 0; i < 4; i++) {
		p[4 * i] = (uint8_t)(v.w[i] >> 24);
		p[4 * i + 1] = (uint8_t)(v.w[i] >> 16);
		p[4 * i + 2] = (uint8_t)(v.w[i] >> 8);
		p[4 * i + 3] = (uint8_t)v.w[i];
	}
}

static inline uint8_t qb(const q_t *v, int i)
{
	return (uint8_t)(v->w[i >> 2] >> (24 - 8 * (i & 3)));
}

static inline void qsetb(q_t *v, int i, uint8_t b)
{
	const int sh = 24 - 8 * (i & 3);

	v->w[i >> 2] = (v->w[i >> 2] & ~(0xFFu << sh)) | (uint32_t)b << sh;
}

static inline uint16_t qh(const q_t *v, int i)
{
	return (uint16_t)(v->w[i >> 1] >> (16 * (1 - (i & 1))));
}

static inline void qseth(q_t *v, int i, uint16_t h)
{
	const int sh = 16 * (1 - (i & 1));

	v->w[i >> 1] = (v->w[i >> 1] & ~(0xFFFFu << sh)) | (uint32_t)h << sh;
}

static inline u128 q2u(q_t v)
{
	return (u128)v.w[0] << 96 | (u128)v.w[1] << 64 | (u128)v.w[2] << 32 | v.w[3];
}

static inline q_t u2q(u128 x)
{
	q_t v;

	v.w[0] = (uint32_t)(x >> 96);
	v.w[1] = (uint32_t)(x >> 64);
	v.w[2] = (uint32_t)(x >> 32);
	v.w[3] = (uint32_t)x;
	return v;
}

static inline q_t splat(uint32_t x)
{
	q_t v = { { x, x, x, x } };

	return v;
}

static inline int32_t sext(uint32_t v, int bits)
{
	v &= (bits == 32) ? M32 : ((1u << bits) - 1);
	return bits == 32 ? (int32_t)v : (v >> (bits - 1)) ? (int32_t)(v - (1u << bits)) : (int32_t)v;
}

/* ---- main memory: sparse pages ------------------------------------------------------------------------------------ */
#define PAGE 4096u
#define HSIZE (1u << 18)
typedef struct {
	uint64_t pg;
	uint8_t *p;
} hpage;
static hpage htab[HSIZE];
static uint32_t hused;

static uint8_t *page_get(uint64_t pg, int create)
{
	uint32_t h = (uint32_t)((pg * 0x9E3779B97F4A7C15ull) >> 46) & (HSIZE - 1);

	for (;;) {
		if (htab[h].p && htab[h].pg == pg)
			return htab[h].p;
		if (!htab[h].p) {
			if (!create)
				return NULL;
			if (++hused > HSIZE / 2)
				die("main memory model full");
			htab[h].pg = pg;
			htab[h].p = calloc(1, PAGE);
			return htab[h].p;
		}
		h = (h + 1) & (HSIZE - 1);
	}
}

static void mm_read(uint64_t ea, uint8_t *dst, uint32_t n)
{
	for (uint32_t o = 0; o < n;) {
		const uint64_t a = ea + o, pg = a / PAGE;
		const uint32_t off = (uint32_t)(a % PAGE), k = n - o < PAGE - off ? n - o : PAGE - off;
		const uint8_t *p = page_get(pg, 0);

		if (p)
			memcpy(dst + o, p + off, k);
		else
			memset(dst + o, 0, k);
		o += k;
	}
}

static void mm_write(uint64_t ea, const uint8_t *src, uint32_t n)
{
	for (uint32_t o = 0; o < n;) {
		const uint64_t a = ea + o, pg = a / PAGE;
		const uint32_t off = (uint32_t)(a % PAGE), k = n - o < PAGE - off ? n - o : PAGE - off;

		memcpy(page_get(pg, 1) + off, src + o, k);
		o += k;
	}
}

/* ---- the dump ---------------------------------------------------------------------------------------------------- */
typedef struct {
	uint64_t ea, size;
	uint32_t kind;
} region_t;
typedef struct {
	uint64_t ea;
	uint32_t size, kind;
	const uint8_t *bytes;
} block_t;
typedef struct {
	uint64_t ea;                             /* the job's address in the Mac simulation */
	uint32_t nb;
	block_t *b;
} job_t;

static region_t *regions;
static uint32_t nregions;
static job_t *jobs;
static uint32_t njobs;
static struct {
	uint32_t decode_index, slice_types, nslices, pic_w, pic_h, log2_ctb, pic_size_ctb;
	int32_t poc;
	uint64_t bins_ctx, bins_bypass, bins_term;
	uint64_t rec_ea, col_ea;
	uint32_t rec_bytes, col_bytes;
	const uint8_t *rec, *col;
	char stream[64];
} expect;
static uint8_t *dump_data;

static uint32_t rd32(const uint8_t **p)
{
	uint32_t v;

	memcpy(&v, *p, 4);
	*p += 4;
	return v;
}

static uint64_t rd64(const uint8_t **p)
{
	uint64_t v;

	memcpy(&v, *p, 8);
	*p += 8;
	return v;
}

static void load_dump(const char *path)
{
	FILE *f = fopen(path, "rb");
	long n;
	const uint8_t *p, *end;

	if (!f)
		die("cannot open %s", path);
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	dump_data = malloc((size_t)n);
	if (!dump_data || fread(dump_data, 1, (size_t)n, f) != (size_t)n)
		die("cannot read %s", path);
	fclose(f);
	p = dump_data;
	end = p + n;
	if (n < 16 || memcmp(p, "HEJD", 4))
		die("%s: not a job dump", path);
	p += 4;
	if (rd32(&p) != 1)
		die("%s: dump version", path);
	njobs = rd32(&p);
	nregions = rd32(&p);
	regions = calloc(nregions + 1, sizeof(*regions));
	jobs = calloc(njobs + 1, sizeof(*jobs));
	for (uint32_t i = 0; i < nregions; i++) {
		regions[i].ea = rd64(&p);
		regions[i].size = rd64(&p);
		regions[i].kind = rd32(&p);
		rd32(&p);
	}
	for (uint32_t j = 0; j < njobs; j++) {
		jobs[j].ea = rd64(&p);
		jobs[j].nb = rd32(&p);
		rd32(&p);
		jobs[j].b = calloc(jobs[j].nb + 1, sizeof(block_t));
		for (uint32_t k = 0; k < jobs[j].nb; k++) {
			block_t *b = &jobs[j].b[k];

			b->ea = rd64(&p);
			b->size = rd32(&p);
			b->kind = rd32(&p);
			b->bytes = p;
			p += b->size;
			if (p > end)
				die("%s: truncated", path);
		}
	}
	expect.decode_index = rd32(&p);
	expect.poc = (int32_t)rd32(&p);
	expect.slice_types = rd32(&p);
	expect.nslices = rd32(&p);
	expect.pic_w = rd32(&p);
	expect.pic_h = rd32(&p);
	expect.log2_ctb = rd32(&p);
	expect.pic_size_ctb = rd32(&p);
	expect.bins_ctx = rd64(&p);
	expect.bins_bypass = rd64(&p);
	expect.bins_term = rd64(&p);
	expect.rec_ea = rd64(&p);
	expect.rec_bytes = rd32(&p);
	expect.rec = p;
	p += expect.rec_bytes;
	expect.col_ea = rd64(&p);
	expect.col_bytes = rd32(&p);
	expect.col = p;
	p += expect.col_bytes;
	if (p + 64 > end)
		die("%s: truncated", path);
	memcpy(expect.stream, p, 63);
	if (njobs == 0)
		die("%s: no jobs", path);
}

/* the region holding [ea, ea + n): the job's own (relocated to JOB_EA) or one of the dump's */
static const region_t *region_of(uint64_t ea, uint32_t n)
{
	static region_t jobr;

	for (uint32_t i = 0; i < nregions; i++)
		if (regions[i].kind != 1 && ea >= regions[i].ea && ea + n <= regions[i].ea + regions[i].size)
			return &regions[i];
	for (uint32_t i = 0; i < nregions; i++)
		if (regions[i].kind == 1) {
			jobr = regions[i];
			jobr.ea = JOB_EA;
			if (ea >= jobr.ea && ea + n <= jobr.ea + jobr.size)
				return &jobr;
		}
	return NULL;
}

/* ---- the run ------------------------------------------------------------------------------------------------------ */
static uint32_t ch[128];
static uint64_t cycles;                        /* the issue cycle of the instruction executing (cpu.cycles) */
static uint32_t dec_base;
static uint64_t dec_t0;
static uint32_t tagmask;
static uint32_t mbox_reads;
static uint64_t job_t0[64], job_t1[64];
static int in_job;
static int done;
static uint64_t mfc_bad, n_get, n_put, b_get, b_put;
static char bad_text[512];
static uint32_t answers[64][2], nanswers;
static uint32_t out_mbox;
static uint8_t res_words[64][384];

static void bad(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void bad(const char *fmt, ...)
{
	va_list ap;

	mfc_bad++;
	if (!bad_text[0]) {
		va_start(ap, fmt);
		vsnprintf(bad_text, sizeof(bad_text), fmt, ap);
		va_end(ap);
	}
}

/* the MFC's rules for one transfer (CBEA; p1emu.Emu.check) and the regions */
static int dma_ok(const char *what, uint32_t lsa, uint64_t ea, uint32_t size)
{
	const int ok = size <= 16384 && ((size == 1 || size == 2 || size == 4 || size == 8) ?
	               (lsa % size == 0 && (lsa & 15) == (ea & 15)) : (size % 16 == 0 && size && lsa % 16 == 0 && ea % 16 == 0));

	if (!ok) {
		bad("%s ls %05x ea %llx size %u: against the MFC's rules", what, lsa, (unsigned long long)ea, size);
		return 0;
	}
	if (!region_of(ea, size)) {
		bad("%s ls %05x ea %llx size %u: outside the job's main memory", what, lsa, (unsigned long long)ea, size);
		return 0;
	}
	return 1;
}

static void dma_one(int get, uint32_t lsa, uint64_t ea, uint32_t size)
{
	if (!dma_ok(get ? "get" : "put", lsa, ea, size))
		return;
	if (lsa + size > LS_SIZE) {
		bad("DMA past the local store's end");
		return;
	}
	if (get) {
		n_get++;
		b_get += size;
		mm_read(ea, ls + lsa, size);
	} else {
		n_put++;
		b_put += size;
		mm_write(ea, ls + lsa, size);
	}
}

static void mfc_cmd(uint32_t cmd)
{
	uint32_t lsa = ch[16] & LS_MASK;
	const uint32_t eah = ch[17], eal = ch[18], size = ch[19], tag = ch[20], op = cmd & 0xFFFF;

	if (tag > 31)
		bad("tag %u", tag);
	if (op == 0x40 || op == 0x41 || op == 0x42) {
		dma_one(1, lsa, (uint64_t)eah << 32 | eal, size);
	} else if (op == 0x20 || op == 0x21 || op == 0x22) {
		dma_one(0, lsa, (uint64_t)eah << 32 | eal, size);
	} else if (op == 0x44 || op == 0x45 || op == 0x46 || op == 0x24 || op == 0x25 || op == 0x26) {
		const uint32_t la = eal & LS_MASK & ~7u;

		if (eal % 8 || size % 8 || size > 16384 || size == 0)
			bad("DMA list at %x of %u bytes", eal, size);
		for (uint32_t i = 0; i < size / 8; i++) {
			const uint8_t *e = ls + ((la + 8 * i) & LS_MASK);
			const uint32_t e0 = (uint32_t)e[0] << 24 | (uint32_t)e[1] << 16 | (uint32_t)e[2] << 8 | e[3];
			const uint32_t e1 = (uint32_t)e[4] << 24 | (uint32_t)e[5] << 16 | (uint32_t)e[6] << 8 | e[7];
			const uint32_t n = e0 & 0x7FFF;

			if (e0 >> 31)
				bad("DMA list element with stall-and-notify");
			dma_one(op & 0x40 ? 1 : 0, lsa, (uint64_t)eah << 32 | e1, n);
			lsa = (lsa + n) & LS_MASK;
		}
	} else {
		die("MFC command %#x not modelled", cmd);
	}
}

/* a job's blocks into main memory (the job relocated to JOB_EA) */
static void job_load(uint32_t j)
{
	for (uint32_t k = 0; k < jobs[j].nb; k++) {
		const block_t *b = &jobs[j].b[k];

		mm_write(b->kind == 1 ? JOB_EA : b->ea, b->bytes, b->size);
	}
}

static uint64_t result_ea(void)
{
	/* the dump's result region (HEJD_RESULT) */
	for (uint32_t i = 0; i < nregions; i++)
		if (regions[i].kind == 2)
			return regions[i].ea;
	die("the dump has no result region");
}

static uint32_t chan_read(int c)
{
	switch (c) {
	case 8:
		return (uint32_t)(dec_base - (uint32_t)((cycles - dec_t0) / 40)) & M32;
	case 24:
		return tagmask;
	case 29:
		if (mbox_reads > 0 && mbox_reads <= njobs) {
			job_t1[mbox_reads - 1] = cycles;
			mm_read(result_ea(), res_words[mbox_reads - 1], 384);
		}
		mbox_reads++;
		if (mbox_reads > njobs) {
			in_job = 0;
			done = 1;
			return 0;
		}
		job_load(mbox_reads - 1);
		job_t0[mbox_reads - 1] = cycles;
		in_job = 1;
		return JOB_EA;
	default:
		die("rdch $ch%d not modelled", c);
	}
}

static void chan_write(int c, uint32_t v)
{
	ch[c & 127] = v;
	switch (c) {
	case 21:
		mfc_cmd(v);
		break;
	case 7:
		dec_base = v;
		dec_t0 = cycles;
		break;
	case 22:
		tagmask = v;
		break;
	case 28:
		out_mbox = v;
		break;
	case 30:
		if (nanswers < 64) {
			answers[nanswers][0] = v;
			answers[nanswers][1] = out_mbox;
			nanswers++;
		}
		break;
	default:
		break;
	}
}

/* ---- the instructions ------------------------------------------------------------------------------------------- */
#define RT (I->ov[0])
#define RA (I->ov[1])
#define RB (I->ov[2])
#define RC (I->ov[3])
#define IMM2 (I->ov[2])
#define PREF(r) (R[(r)].w[0])

/* executes I; returns the next pc; *taken / *target for branches */
static uint32_t execute(const ins_t *I, int *taken, uint32_t *target)
{
	const uint32_t npc = I->addr + 4;
	q_t v, a, b, c;
	int o = I->op;

	*taken = 0;
	*target = 0;
	switch (o) {
	case OP_nop: case OP_lnop: case OP_hbrp: case OP_hbr: case OP_hbra: case OP_hbrr: case OP_sync: case OP_dsync:
		break;
	/* ---- loads and stores */
	case OP_lqd:
		R[RT] = lq(PREF(I->ob[1]) + (uint32_t)I->ov[1]);
		break;
	case OP_lqx:
		R[RT] = lq(PREF(RA) + PREF(RB));
		break;
	case OP_lqr: case OP_lqa:
		R[RT] = lq((uint32_t)I->ov[1]);
		break;
	case OP_stqd:
		sq(PREF(I->ob[1]) + (uint32_t)I->ov[1], R[RT]);
		break;
	case OP_stqx:
		sq(PREF(RA) + PREF(RB), R[RT]);
		break;
	case OP_stqr: case OP_stqa:
		sq((uint32_t)I->ov[1], R[RT]);
		break;
	/* ---- immediates */
	case OP_il:
		R[RT] = splat((uint32_t)sext((uint32_t)I->ov[1], 16));
		break;
	case OP_ilh:
		R[RT] = splat(((uint32_t)I->ov[1] & 0xFFFF) * 0x10001u);
		break;
	case OP_ilhu:
		R[RT] = splat(((uint32_t)I->ov[1] & 0xFFFF) << 16);
		break;
	case OP_ila:
		R[RT] = splat((uint32_t)I->ov[1] & 0x3FFFF);
		break;
	case OP_iohl:
		for (int i = 0; i < 4; i++)
			R[RT].w[i] |= (uint32_t)I->ov[1] & 0xFFFF;
		break;
	case OP_fsm: case OP_fsmh: case OP_fsmb: case OP_fsmbi: {
		const uint32_t m = o == OP_fsmbi ? (uint32_t)I->ov[1] : PREF(RA);

		if (o == OP_fsm)
			for (int i = 0; i < 4; i++)
				v.w[i] = (m >> (3 - i)) & 1 ? M32 : 0;
		else if (o == OP_fsmh)
			for (int i = 0; i < 8; i++)
				qseth(&v, i, (m >> (7 - i)) & 1 ? 0xFFFF : 0);
		else
			for (int i = 0; i < 16; i++)
				qsetb(&v, i, (m >> (15 - i)) & 1 ? 0xFF : 0);
		R[RT] = v;
		break;
	}
	/* ---- word arithmetic and logic */
	case OP_a: case OP_sf: case OP_and: case OP_or: case OP_xor: case OP_andc: case OP_orc: case OP_nand: case OP_nor:
	case OP_eqv: case OP_ceq: case OP_cgt: case OP_clgt:
		a = R[RA], b = R[RB];
		for (int i = 0; i < 4; i++) {
			const uint32_t x = a.w[i], y = b.w[i];
			uint32_t r = 0;

			switch (o) {
			case OP_a: r = x + y; break;
			case OP_sf: r = y - x; break;
			case OP_and: r = x & y; break;
			case OP_or: r = x | y; break;
			case OP_xor: r = x ^ y; break;
			case OP_andc: r = x & ~y; break;
			case OP_orc: r = x | ~y; break;
			case OP_nand: r = ~(x & y); break;
			case OP_nor: r = ~(x | y); break;
			case OP_eqv: r = ~(x ^ y); break;
			case OP_ceq: r = x == y ? M32 : 0; break;
			case OP_cgt: r = (int32_t)x > (int32_t)y ? M32 : 0; break;
			case OP_clgt: r = x > y ? M32 : 0; break;
			}
			v.w[i] = r;
		}
		R[RT] = v;
		break;
	case OP_ai: case OP_sfi: case OP_andi: case OP_ori: case OP_xori: case OP_ceqi: case OP_cgti: case OP_clgti: {
		const uint32_t y = (uint32_t)sext((uint32_t)IMM2, 10);

		a = R[RA];
		for (int i = 0; i < 4; i++) {
			const uint32_t x = a.w[i];
			uint32_t r = 0;

			switch (o) {
			case OP_ai: r = x + y; break;
			case OP_sfi: r = y - x; break;
			case OP_andi: r = x & y; break;
			case OP_ori: r = x | y; break;
			case OP_xori: r = x ^ y; break;
			case OP_ceqi: r = x == y ? M32 : 0; break;
			case OP_cgti: r = (int32_t)x > (int32_t)y ? M32 : 0; break;
			case OP_clgti: r = x > y ? M32 : 0; break;
			}
			v.w[i] = r;
		}
		R[RT] = v;
		break;
	}
	/* ---- halfwords */
	case OP_ah: case OP_sfh: case OP_ceqh: case OP_cgth: case OP_clgth: case OP_ahi: case OP_sfhi: case OP_andhi:
	case OP_orhi: case OP_xorhi: case OP_ceqhi: case OP_cgthi: case OP_clgthi: {
		const int imm = o == OP_ahi || o == OP_sfhi || o == OP_andhi || o == OP_orhi || o == OP_xorhi || o == OP_ceqhi ||
		                o == OP_cgthi || o == OP_clgthi;
		const uint16_t yi = (uint16_t)sext((uint32_t)IMM2, 10);

		a = R[RA];
		if (!imm)
			b = R[RB];
		for (int i = 0; i < 8; i++) {
			const uint16_t x = qh(&a, i), y = imm ? yi : qh(&b, i);
			uint16_t r = 0;

			switch (o) {
			case OP_ah: case OP_ahi: r = (uint16_t)(x + y); break;
			case OP_sfh: case OP_sfhi: r = (uint16_t)(y - x); break;
			case OP_andhi: r = x & y; break;
			case OP_orhi: r = x | y; break;
			case OP_xorhi: r = x ^ y; break;
			case OP_ceqh: case OP_ceqhi: r = x == y ? 0xFFFF : 0; break;
			case OP_cgth: case OP_cgthi: r = (int16_t)x > (int16_t)y ? 0xFFFF : 0; break;
			case OP_clgth: case OP_clgthi: r = x > y ? 0xFFFF : 0; break;
			}
			qseth(&v, i, r);
		}
		R[RT] = v;
		break;
	}
	/* ---- bytes */
	case OP_ceqb: case OP_cgtb: case OP_clgtb: case OP_ceqbi: case OP_cgtbi: case OP_clgtbi: case OP_andbi: case OP_orbi:
	case OP_xorbi: {
		const int imm = o != OP_ceqb && o != OP_cgtb && o != OP_clgtb;
		const uint8_t yi = (uint8_t)(IMM2 & 0xFF);

		a = R[RA];
		if (!imm)
			b = R[RB];
		for (int i = 0; i < 16; i++) {
			const uint8_t x = qb(&a, i), y = imm ? yi : qb(&b, i);
			uint8_t r = 0;

			switch (o) {
			case OP_ceqb: case OP_ceqbi: r = x == y ? 0xFF : 0; break;
			case OP_cgtb: case OP_cgtbi: r = (int8_t)x > (int8_t)y ? 0xFF : 0; break;
			case OP_clgtb: case OP_clgtbi: r = x > y ? 0xFF : 0; break;
			case OP_andbi: r = x & y; break;
			case OP_orbi: r = x | y; break;
			case OP_xorbi: r = x ^ y; break;
			}
			qsetb(&v, i, r);
		}
		R[RT] = v;
		break;
	}
	case OP_selb:
		a = R[RA], b = R[RB], c = R[RC];
		for (int i = 0; i < 4; i++)
			v.w[i] = (a.w[i] & ~c.w[i]) | (b.w[i] & c.w[i]);
		R[RT] = v;
		break;
	case OP_shufb: {
		uint8_t ab[32];

		a = R[RA], b = R[RB], c = R[RC];
		for (int i = 0; i < 16; i++) {
			ab[i] = qb(&a, i);
			ab[16 + i] = qb(&b, i);
		}
		for (int i = 0; i < 16; i++) {
			const uint8_t k = qb(&c, i);

			qsetb(&v, i, k >= 0xE0 ? 0x80 : k >= 0xC0 ? 0xFF : k >= 0x80 ? 0x00 : ab[k & 31]);
		}
		R[RT] = v;
		break;
	}
	/* ---- quadword rotates and shifts */
	case OP_rotqby: case OP_rotqbyi: case OP_shlqby: case OP_shlqbyi: case OP_rotqmby: case OP_rotqmbyi: case OP_rotqbybi:
	case OP_shlqbybi: case OP_rotqmbybi: {
		const u128 x = q2u(R[RA]);
		uint32_t n = (o == OP_rotqbyi || o == OP_shlqbyi || o == OP_rotqmbyi) ? (uint32_t)IMM2 : PREF(RB);

		if (o == OP_rotqbybi || o == OP_shlqbybi || o == OP_rotqmbybi)
			n >>= 3;
		if (o == OP_rotqby || o == OP_rotqbyi || o == OP_rotqbybi) {
			n &= 15;
			R[RT] = u2q(n ? (x << (8 * n)) | (x >> (128 - 8 * n)) : x);
		} else if (o == OP_shlqby || o == OP_shlqbyi || o == OP_shlqbybi) {
			n &= 31;
			R[RT] = u2q(n >= 16 ? 0 : x << (8 * n));
		} else {
			n = (0u - n) & 31;
			R[RT] = u2q(n >= 16 ? 0 : x >> (8 * n));
		}
		break;
	}
	case OP_rotqbi: case OP_rotqbii: case OP_shlqbi: case OP_shlqbii: case OP_rotqmbi: case OP_rotqmbii: {
		const u128 x = q2u(R[RA]);
		uint32_t n = (o == OP_rotqbii || o == OP_shlqbii || o == OP_rotqmbii) ? (uint32_t)IMM2 : PREF(RB);

		if (o == OP_rotqbi || o == OP_rotqbii) {
			n &= 7;
			R[RT] = u2q(n ? (x << n) | (x >> (128 - n)) : x);
		} else if (o == OP_shlqbi || o == OP_shlqbii) {
			R[RT] = u2q(x << (n & 7));
		} else {
			R[RT] = u2q(x >> ((0u - n) & 7));
		}
		break;
	}
	case OP_cbd: case OP_chd: case OP_cwd: case OP_cdd: case OP_cbx: case OP_chx: case OP_cwx: case OP_cdx: {
		const uint32_t ea = (o == OP_cbd || o == OP_chd || o == OP_cwd || o == OP_cdd) ?
		                    PREF(I->ob[1]) + (uint32_t)I->ov[1] : PREF(RA) + PREF(RB);
		uint8_t pat[16];

		for (int i = 0; i < 16; i++)
			pat[i] = (uint8_t)(0x10 + i);
		if (o == OP_cbd || o == OP_cbx) {
			pat[ea & 15] = 3;
		} else if (o == OP_chd || o == OP_chx) {
			pat[ea & 14] = 2;
			pat[(ea & 14) + 1] = 3;
		} else if (o == OP_cwd || o == OP_cwx) {
			for (int i = 0; i < 4; i++)
				pat[(ea & 12) + i] = (uint8_t)i;
		} else {
			for (int i = 0; i < 8; i++)
				pat[(ea & 8) + i] = (uint8_t)i;
		}
		for (int i = 0; i < 16; i++)
			qsetb(&v, i, pat[i]);
		R[RT] = v;
		break;
	}
	/* ---- word shifts and rotates */
	case OP_shli: case OP_shl: case OP_rotmi: case OP_rotm: case OP_rotmai: case OP_rotma: case OP_roti: case OP_rot: {
		const int imm = o == OP_shli || o == OP_rotmi || o == OP_rotmai || o == OP_roti;

		a = R[RA];
		if (!imm)
			b = R[RB];
		for (int i = 0; i < 4; i++) {
			const uint32_t x = a.w[i];
			uint32_t n = imm ? (uint32_t)IMM2 : b.w[i], r;

			if (o == OP_shli || o == OP_shl) {
				n &= 63;
				r = n >= 32 ? 0 : x << n;
			} else if (o == OP_rotmi || o == OP_rotm) {
				n = (0u - n) & 63;
				r = n >= 32 ? 0 : x >> n;
			} else if (o == OP_rotmai || o == OP_rotma) {
				n = (0u - n) & 63;
				r = (uint32_t)((int32_t)x >> (n > 31 ? 31 : n));
			} else {
				n &= 31;
				r = n ? (x << n) | (x >> (32 - n)) : x;
			}
			v.w[i] = r;
		}
		R[RT] = v;
		break;
	}
	case OP_shlhi: case OP_shlh: case OP_rothmi: case OP_rothm: case OP_rotmahi: case OP_rotmah: case OP_rothi: case OP_roth: {
		const int imm = o == OP_shlhi || o == OP_rothmi || o == OP_rotmahi || o == OP_rothi;

		a = R[RA];
		if (!imm)
			b = R[RB];
		for (int i = 0; i < 8; i++) {
			const uint16_t x = qh(&a, i);
			uint32_t n = imm ? (uint32_t)IMM2 : qh(&b, i), r;

			if (o == OP_shlhi || o == OP_shlh) {
				n &= 31;
				r = n >= 16 ? 0 : (uint32_t)x << n;
			} else if (o == OP_rothmi || o == OP_rothm) {
				n = (0u - n) & 31;
				r = n >= 16 ? 0 : (uint32_t)x >> n;
			} else if (o == OP_rotmahi || o == OP_rotmah) {
				n = (0u - n) & 31;
				r = (uint32_t)((int16_t)x >> (n > 15 ? 15 : n));
			} else {
				n &= 15;
				r = n ? ((uint32_t)x << n) | ((uint32_t)x >> (16 - n)) : x;
			}
			qseth(&v, i, (uint16_t)r);
		}
		R[RT] = v;
		break;
	}
	/* ---- multiplies */
	case OP_mpy: case OP_mpyu: case OP_mpya: case OP_mpyh: case OP_mpys: case OP_mpyhh: case OP_mpyhha: case OP_mpyhhu:
	case OP_mpyhhau: case OP_mpyi: case OP_mpyui: {
		const int imm = o == OP_mpyi || o == OP_mpyui;
		const uint32_t yi = (uint32_t)sext((uint32_t)IMM2, 10) & 0xFFFF;

		a = R[RA];
		if (!imm)
			b = R[RB];
		if (o == OP_mpya)
			c = R[RC];
		else if (o == OP_mpyhha || o == OP_mpyhhau)
			c = R[RT];
		for (int i = 0; i < 4; i++) {
			const uint32_t x = a.w[i], y = imm ? yi : b.w[i];
			int64_t p;

			switch (o) {
			case OP_mpy: case OP_mpya: case OP_mpyi:
				p = (int64_t)(int16_t)x * (int16_t)y;
				break;
			case OP_mpyu: case OP_mpyui:
				p = (int64_t)(x & 0xFFFF) * (y & 0xFFFF);
				break;
			case OP_mpyh:
				p = (int64_t)(((uint64_t)(x >> 16) * (y & 0xFFFF)) << 16);
				break;
			case OP_mpys:
				p = ((int64_t)(int16_t)x * (int16_t)y) >> 16;
				break;
			case OP_mpyhh: case OP_mpyhha:
				p = (int64_t)(int16_t)(x >> 16) * (int16_t)(y >> 16);
				break;
			default:
				p = (int64_t)(x >> 16) * (y >> 16);
				break;
			}
			if (o == OP_mpya || o == OP_mpyhha || o == OP_mpyhhau)
				p += c.w[i];
			v.w[i] = (uint32_t)p;
		}
		R[RT] = v;
		break;
	}
	/* ---- other */
	case OP_clz:
		a = R[RA];
		for (int i = 0; i < 4; i++)
			v.w[i] = a.w[i] ? (uint32_t)__builtin_clz(a.w[i]) : 32;
		R[RT] = v;
		break;
	case OP_cntb:
		a = R[RA];
		for (int i = 0; i < 16; i++)
			qsetb(&v, i, (uint8_t)__builtin_popcount(qb(&a, i)));
		R[RT] = v;
		break;
	case OP_avgb: case OP_absdb:
		a = R[RA], b = R[RB];
		for (int i = 0; i < 16; i++) {
			const int x = qb(&a, i), y = qb(&b, i);

			qsetb(&v, i, (uint8_t)(o == OP_avgb ? (x + y + 1) >> 1 : x > y ? x - y : y - x));
		}
		R[RT] = v;
		break;
	case OP_sumb:
		a = R[RA], b = R[RB];
		for (int k = 0; k < 4; k++) {
			uint32_t sa = 0, sb = 0;

			for (int j = 0; j < 4; j++) {
				sa += qb(&a, 4 * k + j);
				sb += qb(&b, 4 * k + j);
			}
			v.w[k] = (sb & 0xFFFF) << 16 | (sa & 0xFFFF);
		}
		R[RT] = v;
		break;
	case OP_xsbh:
		a = R[RA];
		for (int i = 0; i < 8; i++)
			qseth(&v, i, (uint16_t)(int16_t)(int8_t)(qh(&a, i) & 0xFF));
		R[RT] = v;
		break;
	case OP_xshw:
		a = R[RA];
		for (int i = 0; i < 4; i++)
			v.w[i] = (uint32_t)(int32_t)(int16_t)(a.w[i] & 0xFFFF);
		R[RT] = v;
		break;
	case OP_xswd:
		a = R[RA];
		v.w[0] = a.w[1] >> 31 ? M32 : 0;
		v.w[1] = a.w[1];
		v.w[2] = a.w[3] >> 31 ? M32 : 0;
		v.w[3] = a.w[3];
		R[RT] = v;
		break;
	case OP_gb: case OP_gbh: case OP_gbb: {
		uint32_t x = 0;

		a = R[RA];
		if (o == OP_gb)
			for (int i = 0; i < 4; i++)
				x = x << 1 | (a.w[i] & 1);
		else if (o == OP_gbh)
			for (int i = 0; i < 8; i++)
				x = x << 1 | (qh(&a, i) & 1);
		else
			for (int i = 0; i < 16; i++)
				x = x << 1 | (qb(&a, i) & 1);
		v.w[0] = x;
		v.w[1] = v.w[2] = v.w[3] = 0;
		R[RT] = v;
		break;
	}
	case OP_orx:
		a = R[RA];
		v.w[0] = a.w[0] | a.w[1] | a.w[2] | a.w[3];
		v.w[1] = v.w[2] = v.w[3] = 0;
		R[RT] = v;
		break;
	case OP_cg: case OP_addx: case OP_bg: case OP_sfx: case OP_cgx: case OP_bgx: {
		const q_t t = R[RT];

		a = R[RA], b = R[RB];
		for (int i = 0; i < 4; i++) {
			const uint64_t x = a.w[i], y = b.w[i], ci = t.w[i] & 1;
			uint32_t r = 0;

			switch (o) {
			case OP_cg: r = (uint32_t)((x + y) >> 32); break;
			case OP_addx: r = (uint32_t)(x + y + ci); break;
			case OP_bg: r = y >= x ? 1 : 0; break;
			case OP_sfx: r = (uint32_t)(y + (~x & M32) + ci); break;
			case OP_cgx: r = (uint32_t)((x + y + ci) >> 32); break;
			case OP_bgx: r = ci ? (y >= x) : (y > x); break;
			}
			v.w[i] = r;
		}
		R[RT] = v;
		break;
	}
	/* ---- branches */
	case OP_br:
		*taken = 1, *target = (uint32_t)I->ov[0];
		break;
	case OP_bra:
		*taken = 1, *target = (uint32_t)I->ov[0] & LS_MASK;
		break;
	case OP_brsl: case OP_brasl:
		v.w[0] = npc;
		v.w[1] = v.w[2] = v.w[3] = 0;
		R[RT] = v;
		*taken = 1, *target = (uint32_t)I->ov[1] & LS_MASK;
		break;
	case OP_brz: case OP_brnz: case OP_brhz: case OP_brhnz: {
		uint32_t x = PREF(RT);

		if (o == OP_brhz || o == OP_brhnz)
			x &= 0xFFFF;
		if ((o == OP_brz || o == OP_brhz) == (x == 0))
			*taken = 1, *target = (uint32_t)I->ov[1];
		break;
	}
	case OP_bi:
		*taken = 1, *target = PREF(RT) & (LS_SIZE - 4);
		break;
	case OP_bisl:
		*target = PREF(RA) & (LS_SIZE - 4);
		v.w[0] = npc;
		v.w[1] = v.w[2] = v.w[3] = 0;
		R[RT] = v;
		*taken = 1;
		break;
	case OP_biz: case OP_binz: case OP_bihz: case OP_bihnz: {
		uint32_t x = PREF(RT);

		if (o == OP_bihz || o == OP_bihnz)
			x &= 0xFFFF;
		if ((o == OP_biz || o == OP_bihz) == (x == 0))
			*taken = 1, *target = PREF(RA) & (LS_SIZE - 4);
		break;
	}
	case OP_heq:
		if (PREF(RA) == PREF(RB))
			die("halt (heq) at %x", I->addr);
		break;
	case OP_heqi:
		if (PREF(RA) == (uint32_t)sext((uint32_t)IMM2, 10))
			die("halt (heqi) at %x", I->addr);
		break;
	case OP_stop:
		die("stop at %x", I->addr);
	/* ---- channels */
	case OP_wrch:
		chan_write(I->ov[0], PREF(I->ov[1]));
		break;
	case OP_rdch:
		v.w[0] = chan_read(I->ov[1]);
		v.w[1] = v.w[2] = v.w[3] = 0;
		R[RT] = v;
		break;
	case OP_rchcnt:
		v.w[0] = I->ov[1] == 21 ? 16 : 1;
		v.w[1] = v.w[2] = v.w[3] = 0;
		R[RT] = v;
		break;
	default:
		die("not emulated: %s at %x", op_names[o], I->addr);
	}
	return *taken ? *target : npc;
}

/* ---- the profile ------------------------------------------------------------------------------------------------- */
static uint64_t *prof_cyc, *prof_cnt, *prof_pen, *prof_stall, *fcalls;
static uint64_t n_count, n_dual, n_penalty, n_stall;
static FILE *trace_f;                          /* --trace N FILE: pc and the destination register of the first N */
static uint64_t trace_n;

static void run(uint32_t pc, uint64_t max_steps)
{
	uint64_t t_next = 0, t = 0, steps = 0, lt = 0, hint_t = 0, lastt = 0;
	const ins_t *last = NULL;
	uint32_t hint_b = 0, hint_tgt = 0, lastpc = 0;
	int have_hint = 0, have_lastpc = 0;

	while (pc != STOP_PC && !done) {
		const ins_t *I;
		uint64_t rdy = 0;
		int paired = 0, taken;
		uint32_t target, npc;

		if (pc >= LS_SIZE || (pc & 3))
			die("pc %x", pc);
		I = &prog[pc >> 2];
		if (I->valid != 1)
			die(I->valid ? "instruction at %x not in the model" : "no instruction at %x", pc);
		if (++steps > max_steps)
			die("more than %llu steps", (unsigned long long)max_steps);
		for (int k = 0; k < I->ns; k++)
			if (ready[I->s[k]] > rdy)
				rdy = ready[I->s[k]];
		t = t_next > rdy ? t_next : rdy;
		if (last && (last->addr & 7) == 0 && last->addr + 4 == pc && last->pipe == PIPE_E && I->pipe == PIPE_O &&
		    t_next == lt + 1 && rdy <= lt) {
			int dep = 0;

			for (int k = 0; k < I->ns; k++)
				if (last->nd && I->s[k] == last->d)
					dep = 1;
			if (!dep) {
				t = lt;
				paired = 1;
			}
		}
		if (in_job) {
			if (!paired) {
				n_stall += t - t_next;
				prof_stall[pc >> 2] += t - t_next;
			}
			n_count++;
			n_dual += (uint64_t)paired;
			prof_cnt[pc >> 2]++;
			if (func_start[pc >> 2] >= 0)
				fcalls[func_start[pc >> 2]]++;
		}
		cycles = t;
		npc = execute(I, &taken, &target);
		if (trace_f) {
			const q_t z = { { 0, 0, 0, 0 } }, *dv = I->nd ? &R[I->d] : &z;

			fprintf(trace_f, "%x %08x%08x%08x%08x\n", pc, dv->w[0], dv->w[1], dv->w[2], dv->w[3]);
			if (--trace_n == 0) {
				fclose(trace_f);
				exit(0);
			}
		}
		if (I->nd)
			ready[I->d] = t + I->lat;
		t_next = t + 1;
		last = I;
		lt = t;
		if (I->kind == K_HINT) {
			hint_b = (uint32_t)I->ov[0];
			hint_tgt = I->op == OP_hbr ? PREF(I->ov[1]) & (LS_SIZE - 4) : (uint32_t)I->ov[1];
			hint_t = t;
			have_hint = 1;
		} else if (I->kind == K_BRANCH) {
			const int hinted = have_hint && hint_b == I->addr;
			uint64_t pen;

			if (taken) {
				if (hinted && hint_tgt == target) {
					const uint64_t d = t - hint_t;

					pen = d >= HINT_MIN ? 0 : HINT_MIN - d;
				} else {
					pen = BR_PENALTY;
				}
			} else {
				pen = hinted ? BR_PENALTY : 0;
			}
			if (in_job) {
				n_penalty += pen;
				prof_pen[pc >> 2] += pen;
			}
			t_next = t + 1 + pen;
			last = NULL;
		}
		if (have_lastpc && in_job)
			prof_cyc[lastpc >> 2] += t - lastt;
		lastpc = pc;
		lastt = t;
		have_lastpc = 1;
		pc = npc;
	}
	cycles = t_next;
}

/* ---- the outputs against the expectation -------------------------------------------------------------------------- */
static uint32_t be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void json_str(FILE *f, const char *s)
{
	fputc('"', f);
	for (; *s; s++) {
		if (*s == '"' || *s == '\\')
			fprintf(f, "\\%c", *s);
		else if ((unsigned char)*s < 32)
			fprintf(f, "\\u%04x", (unsigned char)*s);
		else
			fputc(*s, f);
	}
	fputc('"', f);
}

int main(int argc, char **argv)
{
	const char *prof_path = NULL, *out_path = NULL;
	uint64_t max_steps = 40000000000ull;
	const sym_t *s_main;
	uint8_t *buf;
	char why[600] = "";
	int equal = 1;
	uint64_t bins[3] = { 0, 0, 0 }, rec_total = 0;
	FILE *f;
	struct timespec t0, t1;

	if (argc < 6)
		die("usage: spuemu ELF.dis ELF.nm ELF DUMP.hejd OUT.json [--prof FILE] [--out FILE] [--max-steps N] "
		    "[--trace N FILE]");
	for (int i = 6; i < argc; i++) {
		if (!strcmp(argv[i], "--prof") && i + 1 < argc)
			prof_path = argv[++i];
		else if (!strcmp(argv[i], "--out") && i + 1 < argc)
			out_path = argv[++i];
		else if (!strcmp(argv[i], "--max-steps") && i + 1 < argc)
			max_steps = strtoull(argv[++i], NULL, 10);
		else if (!strcmp(argv[i], "--trace") && i + 2 < argc) {
			trace_n = strtoull(argv[++i], NULL, 10);
			if (!(trace_f = fopen(argv[++i], "w")))
				die("cannot write %s", argv[i]);
		}
		else
			die("unknown option %s", argv[i]);
	}
	load_dis(argv[1]);
	load_nm(argv[2]);
	/* the ELF's PT_LOAD segments into the local store */
	{
		FILE *e = fopen(argv[3], "rb");
		long n;
		uint8_t *d;
		uint32_t phoff;
		uint16_t phent, phnum;

		if (!e)
			die("cannot open %s", argv[3]);
		fseek(e, 0, SEEK_END);
		n = ftell(e);
		fseek(e, 0, SEEK_SET);
		d = malloc((size_t)n);
		if (!d || fread(d, 1, (size_t)n, e) != (size_t)n)
			die("cannot read %s", argv[3]);
		fclose(e);
		if (n < 52 || memcmp(d, "\177ELF", 4) || d[4] != 1 || d[5] != 2)
			die("%s: not a 32-bit big-endian ELF", argv[3]);
		phoff = be32(d + 28);
		phent = (uint16_t)(d[42] << 8 | d[43]);
		phnum = (uint16_t)(d[44] << 8 | d[45]);
		for (int i = 0; i < phnum; i++) {
			const uint8_t *ph = d + phoff + (uint32_t)i * phent;
			const uint32_t type = be32(ph), off = be32(ph + 4), va = be32(ph + 8), fsz = be32(ph + 16);

			if (type == 1) {
				if (va + fsz > LS_SIZE || off + fsz > (uint32_t)n)
					die("%s: segment outside the local store", argv[3]);
				memcpy(ls + va, d + off, fsz);
			}
		}
		free(d);
	}
	load_dump(argv[4]);
	prof_cyc = calloc(NINS, sizeof(uint64_t));
	prof_cnt = calloc(NINS, sizeof(uint64_t));
	prof_pen = calloc(NINS, sizeof(uint64_t));
	prof_stall = calloc(NINS, sizeof(uint64_t));
	fcalls = calloc((size_t)nfuncs + 1, sizeof(uint64_t));
	s_main = sym_find("main");
	if (!s_main)
		die("no main");
	R[0] = (q_t){ { STOP_PC, 0, 0, 0 } };
	R[1] = (q_t){ { 0x3FFF0, 0, 0, 0 } };
	clock_gettime(CLOCK_MONOTONIC, &t0);
	run(s_main->addr, max_steps);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	if (!done)
		die("the program ended before its last job (%u mailbox reads)", mbox_reads);

	/* the outputs: every job answered OK, the records, the TMVP motion, the bins */
	for (uint32_t j = 0; j < njobs; j++) {
		const uint8_t *r = res_words[j];
		const uint32_t status = be32(r + 8);

		if (be32(r) != 0x48455253u) {
			equal = 0;
			snprintf(why, sizeof(why), "job %u: no result (magic %08x)", j, be32(r));
			break;
		}
		if (status != 0) {
			equal = 0;
			snprintf(why, sizeof(why), "job %u: status %u code %d: %.150s", j, status, (int32_t)be32(r + 12),
			         (const char *)r + 128);
			break;
		}
		rec_total += be32(r + 20);
		bins[0] += be32(r + 40);
		bins[1] += be32(r + 44);
		bins[2] += be32(r + 48);
	}
	buf = malloc(expect.rec_bytes > expect.col_bytes ? expect.rec_bytes + 16 : expect.col_bytes + 16);
	if (equal && rec_total != expect.rec_bytes) {
		equal = 0;
		snprintf(why, sizeof(why), "%llu record bytes, the Mac model %u", (unsigned long long)rec_total, expect.rec_bytes);
	}
	if (equal) {
		mm_read(expect.rec_ea, buf, expect.rec_bytes);
		if (memcmp(buf, expect.rec, expect.rec_bytes)) {
			uint32_t k = 0;

			while (buf[k] == expect.rec[k])
				k++;
			equal = 0;
			snprintf(why, sizeof(why), "records differ at byte %u of %u", k, expect.rec_bytes);
		}
	}
	if (equal) {
		mm_read(expect.col_ea, buf, expect.col_bytes);
		if (memcmp(buf, expect.col, expect.col_bytes)) {
			uint32_t k = 0;

			while (buf[k] == expect.col[k])
				k++;
			equal = 0;
			snprintf(why, sizeof(why), "TMVP motion differs in 16x16 block %u", k / 16);
		}
	}
	if (equal && (bins[0] != expect.bins_ctx || bins[1] != expect.bins_bypass || bins[2] != expect.bins_term)) {
		equal = 0;
		snprintf(why, sizeof(why), "bins %llu / %llu / %llu, the Mac model %llu / %llu / %llu",
		         (unsigned long long)bins[0], (unsigned long long)bins[1], (unsigned long long)bins[2],
		         (unsigned long long)expect.bins_ctx, (unsigned long long)expect.bins_bypass,
		         (unsigned long long)expect.bins_term);
	}
	if (equal && mfc_bad) {
		equal = 0;
		snprintf(why, sizeof(why), "%llu MFC violations: %s", (unsigned long long)mfc_bad, bad_text);
	}
	if (equal && nanswers != njobs) {
		equal = 0;
		snprintf(why, sizeof(why), "%u answers for %u jobs", nanswers, njobs);
	}
	/* the report */
	f = fopen(argv[5], "w");
	if (!f)
		die("cannot write %s", argv[5]);
	{
		uint64_t total = 0;

		for (uint32_t j = 0; j < njobs; j++)
			total += job_t1[j] - job_t0[j];
		fprintf(f, "{\n \"stream\": ");
		json_str(f, expect.stream);
		fprintf(f, ",\n \"decode_index\": %u, \"poc\": %d, \"slice_types\": %u, \"pic_w\": %u, \"pic_h\": %u, "
		        "\"log2_ctb\": %u, \"pic_size_ctb\": %u,\n", expect.decode_index, expect.poc, expect.slice_types,
		        expect.pic_w, expect.pic_h, expect.log2_ctb, expect.pic_size_ctb);
		fprintf(f, " \"elf\": ");
		json_str(f, argv[3]);
		fprintf(f, ",\n \"equal\": %s, \"why\": ", equal ? "true" : "false");
		json_str(f, equal ? "equal" : why);
		fprintf(f, ",\n \"cycles\": %llu, \"instructions\": %llu, \"dual\": %llu, \"penalty\": %llu, \"stall\": %llu,\n",
		        (unsigned long long)total, (unsigned long long)n_count, (unsigned long long)n_dual,
		        (unsigned long long)n_penalty, (unsigned long long)n_stall);
		fprintf(f, " \"bins_ctx\": %llu, \"bins_bypass\": %llu, \"bins_term\": %llu, \"rec_bytes\": %llu, "
		        "\"num_ctb\": %u,\n", (unsigned long long)bins[0], (unsigned long long)bins[1],
		        (unsigned long long)bins[2], (unsigned long long)rec_total, be32(res_words[0] + 16));
		fprintf(f, " \"gets\": %llu, \"get_bytes\": %llu, \"puts\": %llu, \"put_bytes\": %llu, \"mfc_bad\": %llu,\n",
		        (unsigned long long)n_get, (unsigned long long)b_get, (unsigned long long)n_put,
		        (unsigned long long)b_put, (unsigned long long)mfc_bad);
		fprintf(f, " \"seconds\": %.2f,\n \"jobs\": [", (double)(t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) * 1e-9);
		for (uint32_t j = 0; j < njobs; j++) {
			const uint8_t *r = res_words[j];

			fprintf(f, "%s{\"cycles\": %llu, \"num_ctb\": %u, \"rec_bytes\": %u, \"bins\": %u, \"ticks_total\": %u, "
			        "\"ctu_rec_max\": %u, \"stack_low\": %u, \"cus\": %u, \"tus\": %u, \"coded_sb\": %u}", j ? ", " : "",
			        (unsigned long long)(job_t1[j] - job_t0[j]), be32(r + 16), be32(r + 20),
			        be32(r + 40) + be32(r + 44) + be32(r + 48), be32(r + 56), be32(r + 52), be32(r + 88), be32(r + 28),
			        be32(r + 32), be32(r + 36));
		}
		fprintf(f, "],\n \"functions\": {");
		{
			int first = 1;

			for (int k = 0; k < nfuncs; k++) {
				uint64_t cyc = 0, cnt = 0, pen = 0, st = 0;

				for (uint32_t a = funcs[k]->addr; a < funcs[k]->addr + funcs[k]->size && a < LS_SIZE; a += 4) {
					cyc += prof_cyc[a >> 2];
					cnt += prof_cnt[a >> 2];
					pen += prof_pen[a >> 2];
					st += prof_stall[a >> 2];
				}
				if (!cnt)
					continue;
				fprintf(f, "%s\n  ", first ? "" : ",");
				json_str(f, funcs[k]->name);
				fprintf(f, ": [%llu, %llu, %llu, %llu, %llu]", (unsigned long long)cyc, (unsigned long long)cnt,
				        (unsigned long long)pen, (unsigned long long)st, (unsigned long long)fcalls[k]);
				first = 0;
			}
		}
		fprintf(f, "\n }\n}\n");
	}
	fclose(f);
	if (out_path) {
		/* the program's outputs: its records, its TMVP motion, the time-free words of every job's result */
		FILE *o = fopen(out_path, "wb");
		uint8_t *ob = malloc(rec_total + expect.col_bytes + 16);

		if (!o || !ob)
			die("cannot write %s", out_path);
		mm_read(expect.rec_ea, ob, (uint32_t)rec_total);
		mm_read(expect.col_ea, ob + rec_total, expect.col_bytes);
		if (fwrite(ob, 1, rec_total + expect.col_bytes, o) != rec_total + expect.col_bytes)
			die("cannot write %s", out_path);
		for (uint32_t j = 0; j < njobs; j++)
			if (fwrite(res_words[j] + 16, 1, 40, o) != 40)
				die("cannot write %s", out_path);
		fclose(o);
		free(ob);
	}
	if (prof_path) {
		FILE *p = fopen(prof_path, "w");

		if (!p)
			die("cannot write %s", prof_path);
		for (uint32_t i = 0; i < NINS; i++)
			if (prof_cnt[i] || prof_cyc[i])
				fprintf(p, "%x %llu %llu %llu %llu\n", i * 4, (unsigned long long)prof_cyc[i],
				        (unsigned long long)prof_cnt[i], (unsigned long long)prof_pen[i],
				        (unsigned long long)prof_stall[i]);
		fclose(p);
	}
	printf("%s %u (POC %d): %llu cycles, %llu instructions (%llu dual), penalties %llu, stalls %llu; %s%s; %.1f s\n",
	       expect.stream, expect.decode_index, expect.poc, (unsigned long long)(job_t1[njobs - 1] - job_t0[0]),
	       (unsigned long long)n_count, (unsigned long long)n_dual, (unsigned long long)n_penalty,
	       (unsigned long long)n_stall, equal ? "outputs equal" : "OUTPUTS DIFFER: ", equal ? "" : why,
	       (double)(t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) * 1e-9);
	return equal ? 0 : 1;
}
