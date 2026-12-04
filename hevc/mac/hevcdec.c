/* TEE HEVC - Mac test driver of the reference decoder.
 *
 *   hevcdec [-headers|-parse] [-hash] [-md5 FILE] [-rec DIR] [-rhash FILE] [-v] stream.hevc
 *
 *   -headers  parameter sets and slice headers only (POC, RPS, DPB and output order still run; pictures stay grey)
 *   -parse    the entropy side only (slice data, motion, BS, records), no reconstruction / loop filters / hash
 *   -hash     check each decoded picture against its decoded picture hash SEI (a mismatch is status=ERROR)
 *   -md5 FILE one line per output picture: the MD5 (32 lowercase hex digits) of the cropped picture laid out as
 *             ffmpeg's rawvideo yuv420p frame (Y rows of w bytes, then U and V rows of (w + 1) / 2 bytes, (h + 1) / 2
 *             rows each), i.e. the hash column of ffmpeg's framemd5
 *   -rec DIR  the record stream of each decoded picture into DIR/rec_<decode#>.bin
 *   -rhash FILE  one line per decoded picture in decoding order: the FNV-1a 64 of its record stream (16 lowercase hex
 *             digits), then its record bytes and its POC ("<hash> <bytes> <poc>"); the stage-1 test's reference
 *   -v        per picture lines on stderr (PIC, OUT, SKIP, DISCARD, GENERATED); with -headers also the dump of every
 *             SPS / PPS / slice segment header syntax element on stdout ("@ <structure>", "<bit> <name> = <value>")
 *
 * The last stdout line: HEVCDEC decoded=<n> output=<n> hash_checked=<n> hash_mismatch=<n> bins=<n> records=<bytes>
 * status=<OK|ERROR> <text>; the exit code is 0 only with status=OK. File I/O of the decoder lives here only. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "hevc_bits.h"
#include "hevc_dec.h"
#include "hevc_dpb.h"
#include "hevc_ejob.h"
#include "hevc_sei.h"
#include "md5.h"

/* set by the weak stand-ins of stubs.c (hevcdec); stubs.c defines it, so this definition is weak and only takes
   effect in hevcdec-full, which links without stubs.c (an undefined weak reference does not link on macOS) */
unsigned hevc_stub_used __attribute__((weak)) = 0;

typedef struct {
	FILE *md5;
	unsigned outputs;
} out_ctx;

static void on_output(void *user, const hevc_out_pic *p)
{
	out_ctx *o = user;
	hevc_md5 m;
	uint8_t dig[16];

	o->outputs++;
	if (!o->md5)
		return;
	hevc_md5_init(&m);
	for (int y = 0; y < p->h; y++)
		hevc_md5_update(&m, p->plane[0] + (size_t)y * p->stride[0], (size_t)p->w);
	for (int c = 1; c < 3; c++)
		for (int y = 0; y < (p->h + 1) / 2; y++)
			hevc_md5_update(&m, p->plane[c] + (size_t)y * p->stride[c], (size_t)(p->w + 1) / 2);
	hevc_md5_final(&m, dig);
	for (int i = 0; i < 16; i++)
		fprintf(o->md5, "%02x", dig[i]);
	fputc('\n', o->md5);
}

static void tr_begin(void *user, const char *title)
{
	(void)user;
	printf("@ %s\n", title);
}

static void tr_element(void *user, uint32_t bitpos, const char *name, int nidx, const int *idx, int64_t value)
{
	(void)user;
	printf("%u %s", bitpos, name);
	for (int i = 0; i < nidx; i++)
		printf("[%d]", idx[i]);
	printf(" = %lld\n", (long long)value);
}

static void on_log(void *user, const char *line)
{
	(void)user;
	fprintf(stderr, "%s\n", line);
}

/* -rhash: per decoded picture the FNV-1a 64 of its records */
static void on_pic_done(void *user, const hevc_pic_info *pi)
{
	FILE *f = user;

	fprintf(f, "%016llx %zu %d\n", (unsigned long long)hevc_fnv1a64(pi->rec, pi->rec_size), pi->rec_size, pi->poc);
}

static int write_records(void *user, const char *dir, uint32_t decode_index, const uint8_t *rec, size_t size)
{
	char path[4096];
	FILE *f;
	size_t n;

	(void)user;
	snprintf(path, sizeof(path), "%s/rec_%u.bin", dir, decode_index);
	f = fopen(path, "wb");
	if (!f) {
		fprintf(stderr, "hevcdec: cannot write %s: %s\n", path, strerror(errno));
		return HEVC_E_STATE;
	}
	n = fwrite(rec, 1, size, f);
	if (fclose(f) != 0 || n != size) {
		fprintf(stderr, "hevcdec: write error on %s\n", path);
		return HEVC_E_STATE;
	}
	return HEVC_OK;
}

static const char *code_name(int code)
{
	switch (code) {
	case HEVC_E_BITSTREAM: return "HEVC_E_BITSTREAM";
	case HEVC_E_UNSUPPORTED: return "HEVC_E_UNSUPPORTED";
	case HEVC_E_MEMORY: return "HEVC_E_MEMORY";
	case HEVC_E_STATE: return "HEVC_E_STATE";
	default: return "HEVC_E_?";
	}
}

static int usage(void)
{
	fprintf(stderr, "usage: hevcdec [-headers|-parse] [-hash] [-md5 FILE] [-rec DIR] [-rhash FILE] [-v] stream.hevc\n");
	return 2;
}

int main(int argc, char **argv)
{
	hevc_dec_opts opts;
	const char *md5_path = NULL, *in_path = NULL, *rhash_path = NULL;
	FILE *rhash = NULL;
	static const hevc_trace trace = { tr_begin, tr_element, NULL };
	hevc_err err = { 0, { 0 } };
	hevc_dec_stats st;
	out_ctx oc = { NULL, 0 };
	hevc_dec *dec;
	FILE *in;
	uint8_t *buf;
	size_t cap = (size_t)1 << 23, len = 0, pos = 0;
	int eof = 0, ret = 0, mismatch_error;
	char text[400];

	memset(&opts, 0, sizeof(opts));
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-headers"))
			opts.headers_only = 1;
		else if (!strcmp(argv[i], "-parse"))
			opts.parse_only = 1;
		else if (!strcmp(argv[i], "-hash"))
			opts.check_hash = 1;
		else if (!strcmp(argv[i], "-v"))
			opts.verbose = 1;
		else if (!strcmp(argv[i], "-md5") && i + 1 < argc)
			md5_path = argv[++i];
		else if (!strcmp(argv[i], "-rec") && i + 1 < argc)
			opts.record_dir = argv[++i];
		else if (!strcmp(argv[i], "-rhash") && i + 1 < argc)
			rhash_path = argv[++i];
		else if (argv[i][0] == '-' || in_path)
			return usage();
		else
			in_path = argv[i];
	}
	if (!in_path || (opts.headers_only && opts.parse_only) || (rhash_path && opts.headers_only))
		return usage();
	if (opts.record_dir && mkdir(opts.record_dir, 0755) != 0 && errno != EEXIST) {
		fprintf(stderr, "hevcdec: cannot create %s: %s\n", opts.record_dir, strerror(errno));
		return 1;
	}
	in = fopen(in_path, "rb");
	if (!in) {
		fprintf(stderr, "hevcdec: cannot open %s: %s\n", in_path, strerror(errno));
		return 1;
	}
	if (rhash_path) {
		rhash = fopen(rhash_path, "w");
		if (!rhash) {
			fprintf(stderr, "hevcdec: cannot write %s: %s\n", rhash_path, strerror(errno));
			return 1;
		}
	}
	if (md5_path) {
		oc.md5 = fopen(md5_path, "w");
		if (!oc.md5) {
			fprintf(stderr, "hevcdec: cannot write %s: %s\n", md5_path, strerror(errno));
			return 1;
		}
	}
	setvbuf(stdout, NULL, _IOFBF, 1 << 20);
	buf = malloc(cap);
	dec = hevc_dec_open(&opts, on_output, &oc, &err);
	if (!buf || !dec) {
		fprintf(stderr, "hevcdec: %s\n", buf ? err.msg : "out of memory");
		return 1;
	}
	if (opts.verbose)
		hevc_dec_set_log(dec, on_log, NULL);
	if (opts.verbose && opts.headers_only)
		hevc_dec_set_trace(dec, &trace);
	if (opts.record_dir)
		hevc_dec_set_rec_writer(dec, write_records, NULL);
	if (rhash)
		hevc_dec_set_pic_done(dec, on_pic_done, rhash);

	/* Annex B: NAL units are handed over as soon as the start code after them (or the end of the file) is in buf */
	for (;;) {
		size_t s, e, next;

		if (hevc_annexb_next(buf + pos, len - pos, eof, &s, &e, &next)) {
			ret = hevc_dec_nal(dec, buf + pos + s, e - s);
			pos += next;
			if (ret)
				break;
			continue;
		}
		pos += next;
		if (eof)
			break;
		memmove(buf, buf + pos, len - pos);
		len -= pos;
		pos = 0;
		if (len == cap) {
			uint8_t *nb = realloc(buf, cap * 2);

			if (!nb) {
				fprintf(stderr, "hevcdec: out of memory (NAL unit above %zu bytes)\n", cap);
				return 1;
			}
			buf = nb;
			cap *= 2;
		}
		{
			const size_t got = fread(buf + len, 1, cap - len, in);

			len += got;
			if (got == 0) {
				if (ferror(in)) {
					fprintf(stderr, "hevcdec: read error on %s\n", in_path);
					return 1;
				}
				eof = 1;
			}
		}
	}
	if (!ret)
		ret = hevc_dec_flush(dec);
	hevc_dec_get_stats(dec, &st);
	mismatch_error = opts.check_hash && st.hash_mismatch > 0;
	if (ret)
		snprintf(text, sizeof(text), "%s %s", code_name(ret), hevc_dec_error(dec)->msg);
	else if (mismatch_error)
		snprintf(text, sizeof(text), "picture hash mismatch in %u of %u checked pictures", st.hash_mismatch,
		         st.hash_checked);
	else
		snprintf(text, sizeof(text), "%s", opts.headers_only ? "headers" : opts.parse_only ? "parsed" : "decoded");
	if (hevc_stub_used)
		fprintf(stderr, "STAND-IN USED %x\n", hevc_stub_used);
	printf("HEVCDEC decoded=%u output=%u hash_checked=%u hash_mismatch=%u bins=%llu records=%llu status=%s %s\n",
	       st.pictures_decoded, st.pictures_output, st.hash_checked, st.hash_mismatch,
	       (unsigned long long)(st.bins_ctx + st.bins_bypass + st.bins_term), (unsigned long long)st.record_bytes,
	       ret || mismatch_error ? "ERROR" : "OK", text);
	fflush(stdout);
	hevc_dec_close(dec);
	free(buf);
	fclose(in);
	if (oc.md5 && fclose(oc.md5) != 0) {
		fprintf(stderr, "hevcdec: write error on %s\n", md5_path);
		return 1;
	}
	if (rhash && fclose(rhash) != 0) {
		fprintf(stderr, "hevcdec: write error on %s\n", rhash_path);
		return 1;
	}
	return ret || mismatch_error ? 1 : 0;
}
