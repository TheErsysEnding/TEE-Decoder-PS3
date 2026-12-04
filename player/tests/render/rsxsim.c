/* rsxsim.c - reads back the renderer's RSX programs as cgcomp -a assembled them and runs them (Mac only).

   rsxsim <dir of .fpo / .vpo> <dir of .fpasm / .vpasm>
     1. every source line is linted: a known opcode with the suffix R (fp32), at most one input register (f[...]) and
        one constant block (c[n]) an instruction, no H registers - what cgcomp would drop or the RSX cannot do;
     2. every .fpo / .vpo is decoded: its instructions must be exactly the source's (count, opcode, mask), fp32
        throughout, no branch / condition / scale bits, the END / LAST bit on the last one, the constants inline;
     3. every fragment program is EXECUTED here (a float32 interpreter of the decoded microcode: swizzles, masks,
        negate / abs, _SAT, inline constants, TEX through the texture units) on 200000 random inputs each and must give
        what its function of src/render/rshade.h gives (the Mac backend's arithmetic) within 2e-6; the vertex program
        is executed too: position = attrib 0 * posScale + posOffset, texcoord n = attrib 8 + n.
   Prints one line a program and "RSXSIM OK" when everything holds, else "RSXSIM FAILED" (exit 1).

   The microcode's layout: PSL1GHT tools/cgcomp/include/nvfx_shader.h (fragment), nv40_vertprog.h (vertex), the
   containers as cgcomp's main.cpp writes them; cross-checked with RPCS3's RSXFragmentProgram.h / RSXVertexProgram.h and
   with TEE VP9's RSX research (n2_fpo_run.c, whose decoder read programs that ran on the console). A fragment
   instruction is four big-endian words whose 16-bit halves are swapped; vertex instructions are plain words. */
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rshade.h"

static int errors;

static void fail(const char *prog, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static void fail(const char *prog, const char *fmt, ...)
{
	va_list ap;

	printf("  %s: ", prog);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	printf("\n");
	errors++;
}

static uint8_t *load(const char *path, long *len)
{
	FILE *f = fopen(path, "rb");
	uint8_t *b;

	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	*len = ftell(f);
	fseek(f, 0, SEEK_SET);
	b = malloc((size_t)*len + 1);
	if (!b || fread(b, 1, (size_t)*len, f) != (size_t)*len) {
		fclose(f);
		free(b);
		return NULL;
	}
	b[*len] = 0;
	fclose(f);
	return b;
}

static uint32_t be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint32_t be16(const uint8_t *p)
{
	return (uint32_t)p[0] << 8 | p[1];
}

static float f32(uint32_t u)
{
	float f;

	memcpy(&f, &u, 4);
	return f;
}

/* ---- the sources ---------------------------------------------------------------------------------------------- */
typedef struct {
	char op[16];                          /* the mnemonic without suffixes */
	int sat;
	char mask[8];
} sline;

/* the instruction lines of a source (after the header, up to END); lints them */
static int read_source(const char *path, const char *prog, int vertex, sline *out, int max)
{
	static const char *const fp_ops[] = { "MOV", "MUL", "ADD", "MAD", "DP2", "DP3", "DP4", "MIN", "MAX", "RSQ", "RCP",
	                                      "FLR", "FRC", "TEX", NULL };
	static const char *const vp_ops[] = { "MOV", "MUL", "ADD", "MAD", NULL };
	long len;
	char *src = (char *)load(path, &len), *line, *save = NULL;
	int n = 0, started = 0;

	if (!src) {
		fail(prog, "cannot read the source %s", path);
		return -1;
	}
	for (line = strtok_r(src, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		char *p = line, *semi, mn[32];
		int k = 0, i, inputs = 0, consts = 0, known = 0;
		char first_in[16] = "", first_c[16] = "";

		while (*p == ' ' || *p == '\t')
			p++;
		if (!*p || *p == '#')
			continue;
		if (!started) {
			if (!strncmp(p, "!!ARB", 5))
				started = 1;
			continue;
		}
		if (!strncmp(p, "OPTION", 6) || !strncmp(p, "OUTPUT", 6))
			continue;
		if (!strncmp(p, "END", 3))
			break;
		while (isalnum((unsigned char)p[k]) || p[k] == '_')
			k++;
		if (k >= (int)sizeof(mn)) {
			fail(prog, "a line starts with a word too long: %s", line);
			continue;
		}
		memcpy(mn, p, (size_t)k);
		mn[k] = 0;
		semi = strchr(p, ';');
		if (!semi) {
			fail(prog, "no ';' at the end of: %s", line);
			continue;
		}
		if (strchr(p, ' ') && (strstr(p, " ,") || semi[-1] == ' '))
			fail(prog, "a space before ',' or ';' (cgcomp reads it as a swizzle letter): %s", line);
		/* the mnemonic: OP, optional R (H / X refused), optional _SAT */
		if (n >= max) {
			fail(prog, "too many instructions");
			break;
		}
		memset(&out[n], 0, sizeof(out[n]));
		for (i = 0; (vertex ? vp_ops : fp_ops)[i]; i++) {
			const char *o = (vertex ? vp_ops : fp_ops)[i];
			const size_t ol = strlen(o);

			if (!strncmp(mn, o, ol)) {
				const char *r = mn + ol;

				known = 1;
				strcpy(out[n].op, o);
				if (!vertex && strcmp(o, "TEX")) {
					if (*r != 'R')
						fail(prog, "not an fp32 (R) instruction: %s", line);
					else
						r++;
				}
				if (!strcmp(r, "_SAT"))
					out[n].sat = 1;
				else if (*r)
					fail(prog, "unknown suffix: %s", line);
				break;
			}
		}
		if (!known)
			fail(prog, "an opcode cgcomp does not assemble or this test does not model: %s", line);
		/* the destination's mask */
		{
			const char *d = p + k, *dot;

			while (*d == ' ')
				d++;
			dot = d;
			while (*dot && *dot != ',' && *dot != '.')
				dot++;
			if (*dot == '.') {
				int m = 0;

				dot++;
				while (m < 4 && strchr("xyzw", dot[m]))
					m++;
				memcpy(out[n].mask, dot, (size_t)m);
			} else
				strcpy(out[n].mask, "xyzw");
		}
		/* inputs and constants */
		for (i = 0; p + i < semi; i++) {
			if (!vertex && p[i] == 'f' && p[i + 1] == '[') {
				char nm[16] = "";
				int j = 0;

				while (p[i + 2 + j] && p[i + 2 + j] != ']' && j < 15) {
					nm[j] = p[i + 2 + j];
					j++;
				}
				if (!inputs++)
					strcpy(first_in, nm);
				else if (strcmp(first_in, nm))
					fail(prog, "two input registers in one instruction: %s", line);
			}
			if (p[i] == 'c' && p[i + 1] == '[' && (i == 0 || !isalnum((unsigned char)p[i - 1]))) {
				char nm[16] = "";
				int j = 0;

				while (p[i + 2 + j] && p[i + 2 + j] != ']' && j < 15) {
					nm[j] = p[i + 2 + j];
					j++;
				}
				if (!consts++)
					strcpy(first_c, nm);
				else if (strcmp(first_c, nm))
					fail(prog, "two constant blocks in one instruction: %s", line);
			}
			if (!vertex && p[i] == 'H' && isdigit((unsigned char)p[i + 1]) && (i == 0 || !isalnum((unsigned char)p[i - 1])))
				fail(prog, "an fp16 (H) register: %s", line);
		}
		n++;
	}
	free(src);
	if (!started)
		fail(prog, "no !!ARB header in %s", path);
	return n;
}

/* ---- fragment programs: decoding ------------------------------------------------------------------------------ */
enum { F_MOV = 0x01, F_MUL = 0x02, F_ADD = 0x03, F_MAD = 0x04, F_DP3 = 0x05, F_DP4 = 0x06, F_MIN = 0x08, F_MAX = 0x09,
       F_FRC = 0x10, F_FLR = 0x11, F_TEX = 0x17, F_RCP = 0x1A, F_RSQ = 0x1B, F_DP2 = 0x38 };

typedef struct {
	int type, idx, swz[4], neg, abs;
} fsrc;

typedef struct {
	int op, dst, mask, sat, in_idx, unit, nsrc;
	fsrc s[3];
	int has_const;
	float c[4];
} finsn;

typedef struct {
	int n, num_regs;
	uint32_t control, tc, tc2d, tc3d;
	finsn in[128];
} fprog;

static const char *fname(int op)
{
	switch (op) {
	case F_MOV: return "MOV";
	case F_MUL: return "MUL";
	case F_ADD: return "ADD";
	case F_MAD: return "MAD";
	case F_DP2: return "DP2";
	case F_DP3: return "DP3";
	case F_DP4: return "DP4";
	case F_MIN: return "MIN";
	case F_MAX: return "MAX";
	case F_FRC: return "FRC";
	case F_FLR: return "FLR";
	case F_TEX: return "TEX";
	case F_RCP: return "RCP";
	case F_RSQ: return "RSQ";
	default: return NULL;
	}
}

static int fnsrc(int op)
{
	return op == F_MAD ? 3 : (op == F_MOV || op == F_FRC || op == F_FLR || op == F_TEX || op == F_RCP || op == F_RSQ) ? 1 : 2;
}

static uint32_t unswap(uint32_t w)
{
	return (w & 0xFFFFu) << 16 | w >> 16;
}

static int fp_load(const char *path, const char *prog, fprog *p)
{
	long len;
	uint8_t *d = load(path, &len);
	uint32_t uoff;
	int slots, slot = 0, k, i, e0 = errors;

	memset(p, 0, sizeof(*p));
	if (!d || len < 36 || d[0] != 'F' || d[1] != 'P') {
		fail(prog, "%s is not a fragment program container", path);
		free(d);
		return -1;
	}
	p->num_regs = (int)be16(d + 4);
	slots = (int)be16(d + 10);
	uoff = be32(d + 20);
	p->control = be32(d + 24);
	p->tc = be16(d + 28);
	p->tc2d = be16(d + 30);
	p->tc3d = be16(d + 32);
	if ((long)uoff + 16L * slots != len) {
		fail(prog, "container size %ld does not match its code", (long)len);
		free(d);
		return -1;
	}
	if (!(p->control & 0x40))
		fail(prog, "the result is not fp32 (control bit 0x40)");
	if (p->tc2d || p->tc3d)
		fail(prog, "texture coordinates declared 2D / 3D (z and w would not arrive)");
	while (slot < slots) {
		uint32_t w[4];
		finsn *in = &p->in[p->n];
		int end;

		if (p->n >= 128) {
			fail(prog, "too many instructions");
			break;
		}
		for (i = 0; i < 4; i++)
			w[i] = unswap(be32(d + uoff + 16 * slot + 4 * i));
		end = (int)(w[0] & 1);
		in->dst = (int)(w[0] >> 1 & 0x3F);
		in->mask = (int)(w[0] >> 9 & 0xF);
		in->in_idx = (int)(w[0] >> 13 & 0xF);
		in->unit = (int)(w[0] >> 17 & 0xF);
		in->op = (int)(w[0] >> 24 & 0x3F);
		in->sat = (int)(w[0] >> 31 & 1);
		if (w[0] >> 30 & 1)
			fail(prog, "instruction %ld writes no register", (long)p->n);
		if (!fname(in->op))
			fail(prog, "instruction %ld: an opcode outside the modelled set", (long)p->n);
		if (w[0] >> 7 & 1)
			fail(prog, "instruction %ld: fp16 destination", (long)p->n);
		if (w[0] >> 8 & 1)
			fail(prog, "instruction %ld: condition code write", (long)p->n);
		if (w[0] >> 21 & 1)
			fail(prog, "instruction %ld: texture expand bit", (long)p->n);
		if (w[0] >> 22 & 3)
			fail(prog, "instruction %ld: precision is not fp32", (long)p->n);
		if ((w[1] >> 18 & 7) != 7 || (w[1] >> 21 & 0xFF) != 0xE4)
			fail(prog, "instruction %ld: conditional execution", (long)p->n);
		if (w[2] >> 31 & 1)
			fail(prog, "instruction %ld: a branch", (long)p->n);
		if (w[2] >> 28 & 7)
			fail(prog, "instruction %ld: a result scale", (long)p->n);
		if (w[2] >> 19 & 0x1FF)
			fail(prog, "instruction %ld: source precision modifiers", (long)p->n);
		if (w[3] >> 30 & 1)
			fail(prog, "instruction %ld: an indexed input", (long)p->n);
		in->nsrc = fnsrc(in->op);
		for (k = 0; k < in->nsrc; k++) {
			const uint32_t s = w[k + 1];
			fsrc *r = &in->s[k];

			r->type = (int)(s & 3);
			r->idx = (int)(s >> 2 & 0x3F);
			for (i = 0; i < 4; i++)
				r->swz[i] = (int)(s >> (9 + 2 * i) & 3);
			r->neg = (int)(s >> 17 & 1);
			r->abs = (int)(k == 0 ? s >> 29 & 1 : s >> 18 & 1);
			if (r->type == 3)
				fail(prog, "instruction %ld: source type 3", (long)p->n);
			if (s >> 8 & 1)
				fail(prog, "instruction %ld: fp16 source", (long)p->n);
			if (r->type == 2)
				in->has_const = 1;
		}
		slot++;
		if (in->has_const) {
			if (slot >= slots) {
				fail(prog, "the constant block after the last instruction is missing");
				break;
			}
			for (i = 0; i < 4; i++)
				in->c[i] = f32(unswap(be32(d + uoff + 16 * slot + 4 * i)));
			slot++;
		}
		p->n++;
		if (end)
			break;
	}
	if (slot != slots)
		fail(prog, "%ld slots after the END bit", (long)slots - slot);
	if (!p->n)
		fail(prog, "no instructions");
	free(d);
	return errors == e0 ? 0 : -1;
}

/* ---- fragment programs: running --------------------------------------------------------------------------------- */
typedef void (*tex_fn)(int unit, float u, float v, float out[4], void *ctx);

static float sat1(float v)
{
	return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

static void fp_run(const fprog *p, float inputs[16][4], tex_fn tex, void *ctx, float out[4])
{
	float R[64][4];
	int i, k, c;

	memset(R, 0, sizeof(R));
	for (i = 0; i < p->n; i++) {
		const finsn *in = &p->in[i];
		float s[3][4], res[4];

		for (k = 0; k < in->nsrc; k++) {
			const fsrc *r = &in->s[k];
			const float *raw = r->type == 0 ? R[r->idx] : (r->type == 1 ? inputs[in->in_idx] : in->c);

			for (c = 0; c < 4; c++) {
				float v = raw[r->swz[c]];

				if (r->abs)
					v = fabsf(v);
				s[k][c] = r->neg ? -v : v;
			}
		}
		switch (in->op) {
		case F_MOV: for (c = 0; c < 4; c++) res[c] = s[0][c]; break;
		case F_MUL: for (c = 0; c < 4; c++) res[c] = s[0][c] * s[1][c]; break;
		case F_ADD: for (c = 0; c < 4; c++) res[c] = s[0][c] + s[1][c]; break;
		case F_MAD: for (c = 0; c < 4; c++) { const float m = s[0][c] * s[1][c]; res[c] = m + s[2][c]; } break;
		case F_MIN: for (c = 0; c < 4; c++) res[c] = s[0][c] < s[1][c] ? s[0][c] : s[1][c]; break;
		case F_MAX: for (c = 0; c < 4; c++) res[c] = s[0][c] > s[1][c] ? s[0][c] : s[1][c]; break;
		case F_FLR: for (c = 0; c < 4; c++) res[c] = floorf(s[0][c]); break;
		case F_FRC: for (c = 0; c < 4; c++) res[c] = s[0][c] - floorf(s[0][c]); break;
		case F_DP2: { const float a = s[0][0] * s[1][0], b = s[0][1] * s[1][1]; res[0] = a + b; } goto scalar;
		case F_DP3: { const float a = s[0][0] * s[1][0], b = s[0][1] * s[1][1], d = s[0][2] * s[1][2]; res[0] = (a + b) + d; }
			goto scalar;
		case F_DP4: {
			const float a = s[0][0] * s[1][0], b = s[0][1] * s[1][1], d = s[0][2] * s[1][2], e = s[0][3] * s[1][3];

			res[0] = ((a + b) + d) + e;
			goto scalar;
		}
		case F_RCP: res[0] = 1.0f / s[0][0]; goto scalar;
		case F_RSQ: res[0] = 1.0f / sqrtf(fabsf(s[0][0])); goto scalar;
		scalar:
			res[1] = res[2] = res[3] = res[0];
			break;
		case F_TEX: tex(in->unit, s[0][0], s[0][1], res, ctx); break;
		default: memset(res, 0, sizeof(res)); break;
		}
		for (c = 0; c < 4; c++)
			if (in->mask >> c & 1)
				R[in->dst][c] = in->sat ? sat1(res[c]) : res[c];
	}
	memcpy(out, R[0], 4 * sizeof(float));
}

/* ---- vertex programs --------------------------------------------------------------------------------------------- */
typedef struct {
	int vec_op, sca_op, vec_result, dst_tmp, dst_out, mask, in_idx, const_idx, last;
	struct { int type, idx, swz[4], neg, abs; } s[3];
} vinsn;

typedef struct {
	int n;
	vinsn in[32];
	uint32_t input_mask, output_mask;
	int const_start, scale_idx, offset_idx;
} vprog;

static int vp_load(const char *path, const char *prog, vprog *p)
{
	long len;
	uint8_t *d = load(path, &len);
	uint32_t uoff, coff;
	int nins, ncon, i, k, e0 = errors;

	memset(p, 0, sizeof(*p));
	p->scale_idx = p->offset_idx = -1;
	if (!d || len < 36 || d[0] != 'V' || d[1] != 'P') {
		fail(prog, "%s is not a vertex program container", path);
		free(d);
		return -1;
	}
	ncon = (int)be16(d + 8);
	nins = (int)be16(d + 10);
	coff = be32(d + 16);
	uoff = be32(d + 20);
	p->input_mask = be32(d + 24);
	p->output_mask = be32(d + 28);
	p->const_start = (int)be16(d + 32);
	if ((long)uoff + 16L * nins != len || nins > 32 || (long)coff + 28L * ncon > len) {
		fail(prog, "unexpected container size %ld", (long)len);
		free(d);
		return -1;
	}
	for (i = 0; i < ncon; i++) {
		const uint8_t *c = d + coff + 28 * i;
		const uint32_t name = be32(c);

		if (name && name < (uint32_t)len) {
			if (!strcmp((const char *)d + name, "posScale"))
				p->scale_idx = (int)be32(c + 4);
			if (!strcmp((const char *)d + name, "posOffset"))
				p->offset_idx = (int)be32(c + 4);
		}
	}
	for (i = 0; i < nins; i++) {
		vinsn *in = &p->in[i];
		uint32_t w[4], s[3];

		for (k = 0; k < 4; k++)
			w[k] = be32(d + uoff + 16 * i + 4 * k);
		in->vec_result = (int)(w[0] >> 30 & 1);
		in->dst_tmp = (int)(w[0] >> 15 & 0x3F);
		in->sca_op = (int)(w[1] >> 27 & 0x1F);
		in->vec_op = (int)(w[1] >> 22 & 0x1F);
		in->const_idx = (int)(w[1] >> 12 & 0x3FF);
		in->in_idx = (int)(w[1] >> 8 & 0xF);
		in->dst_out = (int)(w[3] >> 2 & 0x1F);
		for (k = 0; k < 4; k++)
			if (w[3] >> (16 - k) & 1)
				in->mask |= 1 << k;
		in->last = (int)(w[3] & 1);
		s[0] = (w[1] & 0xFF) << 9 | w[2] >> 23;
		s[1] = w[2] >> 6 & 0x1FFFF;
		s[2] = (w[2] & 0x3F) << 11 | w[3] >> 21;
		for (k = 0; k < 3; k++) {
			in->s[k].type = (int)(s[k] & 3);
			in->s[k].idx = (int)(s[k] >> 2 & 0x3F);
			in->s[k].swz[3] = (int)(s[k] >> 8 & 3);
			in->s[k].swz[2] = (int)(s[k] >> 10 & 3);
			in->s[k].swz[1] = (int)(s[k] >> 12 & 3);
			in->s[k].swz[0] = (int)(s[k] >> 14 & 3);
			in->s[k].neg = (int)(s[k] >> 16 & 1);
			in->s[k].abs = (int)(w[0] >> (21 + k) & 1);
		}
		if (in->sca_op != 0 || in->vec_op < 1 || in->vec_op > 4)
			fail(prog, "instruction %ld: an opcode outside MOV MUL ADD MAD", (long)i);
		if ((w[0] >> 10 & 7) != 7 || (w[0] >> 13 & 1) || (w[0] >> 26 & 1) || (w[0] >> 27 & 1) || (w[3] >> 1 & 1))
			fail(prog, "instruction %ld: condition / saturate / indexed addressing", (long)i);
		if (in->last != (i == nins - 1))
			fail(prog, "instruction %ld: the LAST bit", (long)i);
		p->n++;
	}
	free(d);
	return errors == e0 ? 0 : -1;
}

/* plain float arithmetic; out[n]: the result registers (0 = position, 7 + n = texcoord n) */
static void vp_run(const vprog *p, float vin[16][4], float cst[512][4], float out[32][4])
{
	static const int used[5][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 1, 1, 0 }, { 1, 0, 1 }, { 1, 1, 1 } };
	float T[64][4];
	int i, k, c;

	memset(T, 0, sizeof(T));
	memset(out, 0, 32 * 4 * sizeof(float));
	for (i = 0; i < p->n; i++) {
		const vinsn *in = &p->in[i];
		float s[3][4], res[4];

		const int op = in->vec_op >= 1 && in->vec_op <= 4 ? in->vec_op : 0;

		for (k = 0; k < 3; k++) {
			const float *raw = in->s[k].type == 1 ? T[in->s[k].idx]
			                 : in->s[k].type == 2 ? vin[in->in_idx]
			                                      : cst[in->const_idx & 511];

			if (!used[op][k])
				continue;
			for (c = 0; c < 4; c++) {
				float v = raw[in->s[k].swz[c]];

				if (in->s[k].abs)
					v = fabsf(v);
				s[k][c] = in->s[k].neg ? -v : v;
			}
		}
		for (c = 0; c < 4; c++)
			switch (in->vec_op) {
			case 1: res[c] = s[0][c]; break;
			case 2: res[c] = s[0][c] * s[1][c]; break;
			case 3: res[c] = s[0][c] + s[2][c]; break;
			default: res[c] = s[0][c] * s[1][c] + s[2][c]; break;
			}
		for (c = 0; c < 4; c++)
			if (in->mask >> c & 1) {
				if (in->vec_result)
					out[in->dst_out & 31][c] = res[c];
				else
					T[in->dst_tmp][c] = res[c];
			}
	}
}

/* ---- the comparison with rshade.h ------------------------------------------------------------------------------ */
static uint64_t rng = 0x2545F4914F6CDD1Dull;

static double urand(void)
{
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return (double)(rng >> 11) / 9007199254740992.0;
}

static float range(double a, double b)
{
	return (float)(a + (b - a) * urand());
}

typedef struct {
	float t[3][4];                        /* what texture units 0, 1, 2 return */
	float at[3][2];                       /* where they were sampled */
	int used[3];
} texctx;

static void tex_cb(int unit, float u, float v, float out[4], void *ctx)
{
	texctx *t = ctx;

	if (unit < 0 || unit > 2) {
		memset(out, 0, 4 * sizeof(float));
		return;
	}
	memcpy(out, t->t[unit], 4 * sizeof(float));
	t->at[unit][0] = u;
	t->at[unit][1] = v;
	t->used[unit]++;
}

enum { P_FILL, P_SHAPE, P_RGBA, P_A8, P_SDF, P_YUV, P_N };
static const char *const pnames[P_N] = { "fill", "shape", "rgba", "a8", "sdf", "yuv" };

static void random_vertex(int prog, mp_rvtx *v, texctx *tc)
{
	int i, k;

	memset(v, 0, sizeof(*v));
	memset(tc, 0, sizeof(*tc));
	for (i = 0; i < 4; i++) {
		v->t3[i] = range(0, 1);
		v->t4[i] = range(0, 1);
	}
	for (k = 0; k < 3; k++)
		for (i = 0; i < 4; i++)
			tc->t[k][i] = range(0, 1);
	switch (prog) {
	case P_FILL:
		v->t0[2] = range(-0.5, 1.5);
		v->t0[0] = range(-500, 500);
		v->t0[1] = range(-500, 500);
		break;
	case P_SHAPE: {
		const int kind = (int)(urand() * 4);          /* 0 rounded rectangle, 1 circle, 2 triangle, 3 stroke */

		v->t1[0] = range(0.5, 400);
		v->t1[1] = range(0.5, 400);
		v->t1[2] = kind == 1 ? (v->t1[0] < v->t1[1] ? v->t1[0] : v->t1[1]) : range(0, 1) * (v->t1[0] < v->t1[1] ? v->t1[0] : v->t1[1]);
		v->t1[3] = 1.0f / range(1, 400);
		v->t0[0] = range(-1.3, 1.3) * (v->t1[0] + 10);
		v->t0[1] = range(-1.3, 1.3) * (v->t1[1] + 10);
		v->t0[2] = range(-0.3, 1.3);
		v->t2[0] = v->t2[1] = v->t2[2] = -RS_BIG;
		v->t2[3] = RS_BIG;
		if (kind == 2) {
			v->t1[0] = v->t1[1] = RS_BIG;
			v->t1[2] = 0.0f;
			v->t1[3] = 1.0f;
			v->t0[0] = range(0, 1920);
			v->t0[1] = range(0, 1080);
			v->t2[0] = range(-60, 60);
			v->t2[1] = range(-60, 60);
			v->t2[2] = range(-60, 60);
		}
		if (kind == 3)
			v->t2[3] = range(0.25, 30);
		break;
	}
	case P_RGBA:
	case P_A8:
		v->t0[0] = range(0, 1024);
		v->t0[1] = range(0, 1024);
		break;
	case P_SDF:
		v->t0[0] = range(0, 1024);
		v->t0[1] = range(0, 1024);
		v->t1[0] = range(0, 120);
		v->t1[1] = range(-80, 80);
		break;
	default: /* P_YUV */
		v->t0[0] = range(0, 4096);
		v->t0[1] = range(0, 2160);
		v->t0[2] = v->t0[0] * 0.5f;
		v->t0[3] = v->t0[1] * 0.5f;
		for (i = 0; i < 4; i++) {
			v->t1[i] = range(-2.5, 2.5);
			v->t2[i] = range(-2.5, 2.5);
			v->t4[i] = range(-2.5, 2.5);
		}
		v->t3[0] = v->t3[1] = v->t3[2] = v->t3[3] = range(0, 1);
		break;
	}
}

static void reference(int prog, const mp_rvtx *v, const texctx *tc, float out[4])
{
	switch (prog) {
	case P_FILL: rs_prog_fill(v, out); break;
	case P_SHAPE: rs_prog_shape(v, out); break;
	case P_RGBA: rs_prog_rgba(v, tc->t[0], out); break;
	case P_A8: rs_prog_a8(v, tc->t[0][0], out); break;
	case P_SDF: rs_prog_sdf(v, tc->t[0][0], out); break;
	default: rs_prog_yuv(v, tc->t[0][0], tc->t[1][0], tc->t[2][0], out); break;
	}
}

#define TRIALS 200000

static void compare(int prog, const fprog *fp)
{
	double worst = 0.0;
	int t, c, bad = 0;

	for (t = 0; t < TRIALS; t++) {
		mp_rvtx v;
		texctx tc;
		float in[16][4], got[4], want[4];

		random_vertex(prog, &v, &tc);
		if (prog == P_A8 || prog == P_SDF || prog == P_YUV)   /* (B8 remapped into all four channels) */
			for (c = 0; c < 3; c++)
				tc.t[c][1] = tc.t[c][2] = tc.t[c][3] = tc.t[c][0];
		memset(in, 0, sizeof(in));
		memcpy(in[4], v.t0, sizeof(v.t0));
		memcpy(in[5], v.t1, sizeof(v.t1));
		memcpy(in[6], v.t2, sizeof(v.t2));
		memcpy(in[7], v.t3, sizeof(v.t3));
		memcpy(in[8], v.t4, sizeof(v.t4));
		for (c = 9; c < 16; c++)                      /* (inputs no program reads: junk) */
			in[c][0] = in[c][1] = in[c][2] = in[c][3] = 777.0f;
		in[0][0] = in[1][0] = in[2][0] = in[3][0] = 555.0f;
		fp_run(fp, in, tex_cb, &tc, got);
		reference(prog, &v, &tc, want);
		for (c = 0; c < 4; c++) {
			const double e = fabs((double)got[c] - (double)want[c]);

			if (!(e <= 2e-6)) {
				if (bad < 3)
					printf("  %s: trial %d channel %d: program %.9g, rshade.h %.9g\n", pnames[prog], t, c, (double)got[c],
					       (double)want[c]);
				bad++;
			}
			if (e > worst || e != e)
				worst = e != e ? 1e30 : e;
		}
		/* the texture units the program must use, at the coordinates it must use */
		if (prog == P_RGBA || prog == P_A8 || prog == P_SDF) {
			if (tc.used[0] != 1 || tc.used[1] || tc.used[2] || tc.at[0][0] != v.t0[0] || tc.at[0][1] != v.t0[1])
				bad++;
		} else if (prog == P_YUV) {
			if (tc.used[0] != 1 || tc.used[1] != 1 || tc.used[2] != 1 || tc.at[0][0] != v.t0[0] || tc.at[0][1] != v.t0[1] ||
			    tc.at[1][0] != v.t0[2] || tc.at[1][1] != v.t0[3] || tc.at[2][0] != v.t0[2] || tc.at[2][1] != v.t0[3])
				bad++;
		} else if (tc.used[0] || tc.used[1] || tc.used[2])
			bad++;
	}
	if (bad) {
		printf("  %s: %d of %d trials differ from rshade.h (worst %.3g)\n", pnames[prog], bad, TRIALS, worst);
		errors++;
	} else
		printf("  %s: %d random inputs as rshade.h (worst difference %.3g)\n", pnames[prog], TRIALS, worst);
}

static void check_vp(const char *bin, const char *srcdir)
{
	char path[1024];
	sline lines[64];
	vprog vp;
	int n, e0 = errors, t, c, k;

	snprintf(path, sizeof(path), "%s/quad.vpasm", srcdir);
	n = read_source(path, "quad.vpasm", 1, lines, 64);
	snprintf(path, sizeof(path), "%s/quad.vpo", bin);
	if (vp_load(path, "quad.vpo", &vp) != 0)
		return;
	if (vp.n != n)
		fail("quad.vpo", "%ld instructions, the source has another number", (long)vp.n);
	for (k = 0; k < vp.n && k < n; k++) {
		static const char *const ops[5] = { "?", "MOV", "MUL", "ADD", "MAD" };

		if (vp.in[k].vec_op >= 1 && vp.in[k].vec_op <= 4 && strcmp(ops[vp.in[k].vec_op], lines[k].op))
			fail("quad.vpo", "instruction %ld is not the source's", (long)k);
	}
	/* inputs 0 and 8 .. 12; outputs position and texcoords 0 .. 4 (cgcomp: bit 14 + n) */
	if ((vp.input_mask & 0x1F01u) != 0x1F01u)
		fail("quad.vpo", "input mask 0x%lx misses an attribute", (long)vp.input_mask);
	if ((vp.output_mask & (0x1Fu << 14)) != (0x1Fu << 14))
		fail("quad.vpo", "output mask 0x%lx misses a texture coordinate", (long)vp.output_mask);
	if (vp.scale_idx < 0 || vp.offset_idx < 0)
		fail("quad.vpo", "no posScale / posOffset constant");
	for (t = 0; t < 10000 && errors == e0; t++) {
		static float cst[512][4], vin[16][4], out[32][4];
		const float sc[4] = { 1.0f / 2048.0f, 1.0f / 2048.0f, 0.0f, 0.0f }, of[4] = { -1.0f, -1.0f, 0.0f, 1.0f };

		memset(cst, 0, sizeof(cst));
		memcpy(cst[vp.const_start + vp.scale_idx], sc, sizeof(sc));
		memcpy(cst[vp.const_start + vp.offset_idx], of, sizeof(of));
		for (k = 0; k < 16; k++)
			for (c = 0; c < 4; c++)
				vin[k][c] = range(-3000, 3000);
		vp_run(&vp, vin, cst, out);
		for (c = 0; c < 2; c++) {
			/* the viewport (scale = offset = 2048) must give the pixel position back */
			const float win = out[0][c] * 2048.0f + 2048.0f;

			if (fabsf(win - vin[0][c]) > 1e-3f * (1.0f + fabsf(vin[0][c]) / 1000.0f))
				fail("quad.vpo", "position %ld does not come back through the viewport", (long)c);
		}
		if (out[0][2] != 0.0f || out[0][3] != 1.0f)
			fail("quad.vpo", "position z / w not (0, 1)");
		for (k = 0; k < 5; k++)
			for (c = 0; c < 4; c++)
				if (out[7 + k][c] != vin[8 + k][c])
					fail("quad.vpo", "texcoord %ld is not its attribute", (long)k);
	}
	if (errors == e0)
		printf("  quad: %d instructions as the source, input mask 0x%04x, output mask 0x%06x, 10000 vertices through it\n",
		       vp.n, (unsigned)vp.input_mask, (unsigned)vp.output_mask);
}

int main(int argc, char **argv)
{
	int p;

	if (argc != 3) {
		fprintf(stderr, "usage: rsxsim <dir of .fpo/.vpo> <dir of .fpasm/.vpasm>\n");
		return 2;
	}
	for (p = 0; p < P_N; p++) {
		char path[1024], nm[64];
		sline lines[128];
		fprog fp;
		int n, k, e0 = errors;

		snprintf(nm, sizeof(nm), "%s.fpasm", pnames[p]);
		snprintf(path, sizeof(path), "%s/%s.fpasm", argv[2], pnames[p]);
		n = read_source(path, nm, 0, lines, 128);
		snprintf(path, sizeof(path), "%s/%s.fpo", argv[1], pnames[p]);
		if (fp_load(path, nm, &fp) != 0 || n < 0) {
			printf("  %s: not checked further\n", pnames[p]);
			continue;
		}
		if (fp.n != n)
			fail(nm, "the program has %ld instructions, its source another number (cgcomp dropped a line?)", (long)fp.n);
		for (k = 0; k < fp.n && k < n; k++) {
			const char *o = fname(fp.in[k].op);
			char m[5] = "";
			int c;

			for (c = 0; c < 4; c++)
				if (fp.in[k].mask >> c & 1)
					strncat(m, &"xyzw"[c], 1);
			if (!o || strcmp(o, lines[k].op) || fp.in[k].sat != lines[k].sat ||
			    (fp.in[k].dst != 0 && strcmp(m, lines[k].mask)))
				fail(nm, "instruction %ld is not the source's (opcode, _SAT or mask)", (long)k);
		}
		if (errors != e0) {
			printf("  %s: not run (decoding failed)\n", pnames[p]);
			continue;
		}
		compare(p, &fp);
		if (errors == e0)
			printf("  %s: %d instructions as the source, %d registers, control 0x%08x, texcoords 0x%02x\n", pnames[p], fp.n,
			       fp.num_regs, (unsigned)fp.control, (unsigned)fp.tc);
	}
	check_vp(argv[1], argv[2]);
	if (errors) {
		printf("RSXSIM FAILED (%d problems)\n", errors);
		return 1;
	}
	printf("RSXSIM OK\n");
	return 0;
}
