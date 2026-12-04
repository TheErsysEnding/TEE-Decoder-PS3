/* test_adec.c - G1: the player's sound decoders (src/audio/adec.c) against ffmpeg on the streams mkmedia.sh makes.
     Opus: equal to ffmpeg's libopus decode (16-bit, soft-clipped by libopus) within 16-bit resolution - every sample
       within 1 LSB (as TEE's Opus block was verified in TEE-VP9-SPU-TEST: rounding to 16 bit is 0.5 LSB, libopus's
       soft clipping beyond full scale and floating-point order between two builds of libopus the rest); the 5.1
       stream compared after an independent ITU down-mix of ffmpeg's six channels.
     AAC against ffmpeg's own float decoder (a different implementation), after the best alignment (faad2 drops the
       first frame, ffmpeg trims by the container) - three criteria, by what the stream allows:
       LC (PNS off): the 16-bit accuracy criterion of MPEG audio conformance testing (as in ISO/IEC 11172-4;
         MPEG-4's 14496-26 follows it): the RMS of the difference at most 2^-15 / sqrt(12) of full scale and no sample
         off by more than 2^-14. Two correct float
         decoders meet it by far (measured 2026-12-02: faad2 vs ffmpeg 133.9 - 134.4 dB SNR, RMS difference ~2e-8).
       LC with PNS: no common waveform exists - PNS is random noise by design (faad2, ffmpeg and Apple's decoder all
         differ from each other by ~26 dB SNR on this stream). Criterion: per channel, every third-octave band
         (125 Hz - 16 kHz) holding at least 0.1 % of the channel's energy within 1 dB of ffmpeg's, and 95 % of the
         2048-frame segments within 1.5 dB.
       HE-AAC v2 (parametric stereo): faad2's PS differs from ffmpeg's and Apple's (which agree at 113 dB SNR and to
         0.00 dB in every band): ~10 dB SNR, the right channel up to 2.1 dB low in the 500 - 800 Hz bands (measured
         2026-12-02; faad2's own command-line decoder gives the same samples as adec - faad2's, not the integration's;
         reported as a risk). Criterion: bands within 2.5 dB, segments as above, and the side / mid energy ratio
         within 1 dB of ffmpeg's - what still separates a working PS decoder from none (mono: no side energy), a gain
         off by 1.5 dB or more, a wrong rate or frame.
       HE-AAC v1 (SBR): SNR >= 45 dB plus the band criterion (faad2's SBR measured 53.6 dB against ffmpeg; ffmpeg
         and Apple agree at 84 dB) - still far above what a wrong gain (1 % gives 40 dB), channel, rate or frame
         alignment would give.
   Besides: pre-skip and decoder-delay frames counted by mp_adec_skipped, Opus and AAC after mp_adec_reset (a seek),
   AAC from an AudioSpecificConfig, from ADTS with and without the header as extradata and from raw frames with a
   made-up configuration (bit-exact to each other), broken packets, refused streams, and negative controls (a
   one-sample shift, gains of 1.001 / 1.01 / 1.25 must fail their comparisons).
   Leaf 2.5 - MP3 / MP2 (minimp3), FLAC (dr_flac), Vorbis (stb_vorbis) - on mkaudio.sh's files through the demuxer,
   played as the player's sound thread plays them (play_packets: frames at pkt pts + mp_adec_skipped, the priming
   before time 0 dropped, the end trim of a shortened last packet), against ffmpeg's decode with ffmpeg's own trimming
   (LAME's delay and padding, Ogg's granules, Matroska's CodecDelay / DiscardPadding): the same length to the frame,
   no lag, and
     MP3 / MP2 against ffmpeg's mp3float / mp2float: the 16-bit conformance criterion above (ISO/IEC 11172-4);
     FLAC against ffmpeg's flac: bit-exact (5.1: the reference down-mixed, within 2e-6);
     Vorbis against ffmpeg's vorbis decoder and against libvorbis (the reference decoder, mkaudio.sh's .lvref): SNR
       at least VORBIS_SNR_DB, no sample off by more than VORBIS_MAX - the two streams of ffmpeg's own Vorbis
       encoder against libvorbis only (ffmpeg's decoder decodes them 24 dB away from libvorbis, ours 140 dB near it);
     the stream whose modes mkaudio.sh set by hand (snd_vorbis_ogg_modes.ogg) against libvorbis only: ffmpeg's
       decoder refuses many of its packets ("Insufficient output buffer");
     FLAC in blocks of 8192 refused while mp_audio.h's MP_ADEC_MAX_FRAMES is below that.
   Their seeks (a reset: MP3's frames without their bit reservoir skipped, then the straight decode's samples once
   the filter bank has run 1152 frames; FLAC's at once; Vorbis' from the second packet), 300 broken packets each,
   the refusals of mp_adec_open, and negative controls (a frame early, gains of 1.001 / 1.0000002). Usage: test_adec
   <media folder>; the last line is "ADEC OK" only when everything holds. */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../src/audio/audio_int.h"
#include "../../src/core/mp_demux.h"
#include "media.h"
#include "plat_stub.h"

#define OPUS_MAX_LSB    1.0
#define CONF_RMS        (1.0 / 32768.0 / 3.4641016151377544)   /* 2^-15 / sqrt(12) */
#define CONF_MAX        (1.0 / 16384.0)                        /* 2^-14 */
#define HEAAC_SNR_DB    45.0
#define BAND_DB         1.0
#define BAND_PS_DB      2.5
#define SIDE_MID_DB     1.0
#define SEG_DB          1.5
#define SEG_SHARE       0.95
#define VORBIS_SNR_DB   100.0
#define VORBIS_MAX      1e-4

enum { CRIT_CONFORM = 0, CRIT_ENERGY, CRIT_SNR_ENERGY };

static int failures;

static void check(int ok, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void check(int ok, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	printf("%s ", ok ? "  ok  " : "  FAIL");
	vprintf(fmt, ap);
	printf("\n");
	va_end(ap);
	if (!ok)
		failures++;
}

/* ffmpeg's channel order of a layout name (as faad2's positions) */
static int layout_positions(const char *layout, int ch, unsigned char *pos)
{
	static const unsigned char l51[6] = { MP_POS_FL, MP_POS_FR, MP_POS_FC, MP_POS_LFE, MP_POS_BL, MP_POS_BR };
	static const unsigned char l51s[6] = { MP_POS_FL, MP_POS_FR, MP_POS_FC, MP_POS_LFE, MP_POS_SL, MP_POS_SR };
	static const unsigned char l21[3] = { MP_POS_FL, MP_POS_FR, MP_POS_LFE };

	if (ch == 3 && !strcmp(layout, "2.1")) {
		memcpy(pos, l21, 3);
		return 0;
	}
	if (ch == 6 && !strcmp(layout, "5.1")) {
		memcpy(pos, l51, 6);
		return 0;
	}
	if (ch == 6 && !strcmp(layout, "5.1(side)")) {
		memcpy(pos, l51s, 6);
		return 0;
	}
	return -1;
}

/* the reference down-mixed by the ITU-R BS.775 matrix, written out here on its own (not adec's table):
   L = FL + 0.7071 C + 0.7071 Ls, R = FR + 0.7071 C + 0.7071 Rs, LFE dropped, both divided by the larger sum of their
   gains when it is above 1 (5.1: 1 + 2 x 0.7071; 2.1: FL, FR as they are) */
static float *ref_downmix(const float *ref, long frames, int ch, const unsigned char *pos)
{
	const double h = sqrt(0.5);
	float *out = malloc((size_t)frames * 2 * sizeof(float));
	double gl = 0, gr = 0, k;
	long i;
	int c;

	for (c = 0; c < ch; c++) {
		switch (pos[c]) {
		case MP_POS_FL: gl += 1; break;
		case MP_POS_FR: gr += 1; break;
		case MP_POS_FC: gl += h; gr += h; break;
		case MP_POS_BL: case MP_POS_SL: gl += h; break;
		case MP_POS_BR: case MP_POS_SR: gr += h; break;
		default: break;
		}
	}
	k = 1.0 / (gl > gr ? (gl > 1 ? gl : 1) : (gr > 1 ? gr : 1));
	for (i = 0; i < frames; i++) {
		double l = 0, r = 0;

		for (c = 0; c < ch; c++) {
			const double x = ref[i * ch + c];

			switch (pos[c]) {
			case MP_POS_FL: l += x; break;
			case MP_POS_FR: r += x; break;
			case MP_POS_FC: l += h * x; r += h * x; break;
			case MP_POS_BL: case MP_POS_SL: l += h * x; break;
			case MP_POS_BR: case MP_POS_SR: r += h * x; break;
			default: break;
			}
		}
		out[2 * i] = (float)(l * k);
		out[2 * i + 1] = (float)(r * k);
	}
	return out;
}

typedef struct {
	float *pcm;
	long frames;
	int ch, rate;
	int first_skipped;
	long skipped_total;
	int bad;
} decoded;

static int decode_all(mp_adec *d, const media *m, int from, int to, decoded *o)
{
	static float buf[MP_ADEC_MAX_FRAMES * 2];
	long cap = 1 << 20;
	int i;

	memset(o, 0, sizeof(*o));
	o->ch = mp_adec_channels(d);
	o->rate = mp_adec_rate(d);
	o->pcm = malloc((size_t)cap * o->ch * sizeof(float));
	for (i = from; i < to; i++) {
		const int n = mp_adec_decode(d, m->pkt[i], m->len[i], buf, MP_ADEC_MAX_FRAMES);

		if (i == from)
			o->first_skipped = mp_adec_skipped(d);
		o->skipped_total += mp_adec_skipped(d);
		if (n < 0) {
			o->bad++;
			continue;
		}
		if (o->frames + n > cap) {
			cap *= 2;
			o->pcm = realloc(o->pcm, (size_t)cap * o->ch * sizeof(float));
		}
		memcpy(o->pcm + o->frames * o->ch, buf, (size_t)n * o->ch * sizeof(float));
		o->frames += n;
	}
	return 0;
}

/* Opus: the largest difference in 16-bit LSB over the reference's length; *rms too */
static double lsb_diff(const float *a, const float *ref, long frames, int ch, double *rms, long *where)
{
	double worst = 0, sum = 0;
	long i;

	*where = -1;
	for (i = 0; i < frames * ch; i++) {
		const double e = fabs((double)a[i] * 32768.0 - (double)ref[i] * 32768.0);

		sum += e * e;
		if (e > worst) {
			worst = e;
			*where = i / ch;
		}
	}
	*rms = frames > 0 ? sqrt(sum / (double)(frames * ch)) : 0;
	return worst;
}

/* the lag of b against a (b[i + lag] ~ a[i]) in -maxlag .. maxlag by correlation over a stretch in the middle */
static int best_lag(const float *a, long na, const float *b, long nb, int ch, int maxlag)
{
	const long len = 16384, at = (na < nb ? na : nb) / 2 - len / 2;
	double best = -1e300;
	int lag, bl = 0;

	if (at < maxlag)
		return 0;
	for (lag = -maxlag; lag <= maxlag; lag++) {
		double s = 0;
		long i;

		if (at + lag < 0 || at + lag + len > nb)
			continue;
		for (i = 0; i < len * ch; i += ch)
			s += (double)a[(at) * ch + i] * b[(at + lag) * ch + i];
		if (s > best) {
			best = s;
			bl = lag;
		}
	}
	return bl;
}

/* the SNR (dB) of a against the reference b at lag, skipping `edge` frames at both ends of the overlap */
static double snr_db(const float *a, long na, const float *b, long nb, int ch, int lag, long edge, double gain,
                     double *maxerr, double *rmserr)
{
	long i0 = 0, i1 = na, i, cnt = 0;
	double s = 0, e = 0;

	if (lag < 0)
		i0 = -lag;
	if (i1 + lag > nb)
		i1 = nb - lag;
	i0 += edge;
	i1 -= edge;
	*maxerr = 0;
	for (i = i0; i < i1; i++) {
		int c;

		for (c = 0; c < ch; c++) {
			const double r = b[(i + lag) * ch + c], d = gain * a[i * ch + c] - r;

			s += r * r;
			e += d * d;
			cnt++;
			if (fabs(d) > *maxerr)
				*maxerr = fabs(d);
		}
	}
	*rmserr = cnt ? sqrt(e / cnt) : 0;
	if (i1 <= i0)
		return -1e9;
	return e > 0 ? 10.0 * log10(s / e) : 300.0;
}

static const char *base_name(const char *p)
{
	const char *s = strrchr(p, '/');

	return s ? s + 1 : p;
}

static int test_opus(const char *path, int planted_shift)
{
	media m;
	mp_adec *d;
	decoded o;
	float *ref, *cmp;
	long rf, where;
	double worst, rms;
	int want_ch, ok, preskip;
	unsigned char pos[8];

	if (media_load(path, &m) != 0) {
		check(0, "%s: not read", base_name(path));
		return -1;
	}
	d = mp_adec_open(MP_ACODEC_OPUS, m.extra, m.extra_len, 0, 0);
	if (!d) {
		check(0, "%s: mp_adec_open refused it", base_name(path));
		media_free(&m);
		return -1;
	}
	want_ch = m.channels > 2 ? 2 : m.channels;
	preskip = m.extra[10] | m.extra[11] << 8;
	decode_all(d, &m, 0, m.n, &o);
	ref = ref_load(path, &m, &rf);
	if (!ref) {
		check(0, "%s: no reference", base_name(path));
		return -1;
	}
	cmp = ref;
	if (m.channels > 2) {
		if (layout_positions(m.layout, m.channels, pos) != 0) {
			check(0, "%s: layout %s unknown to the test", base_name(path), m.layout);
			return -1;
		}
		cmp = ref_downmix(ref, rf, m.channels, pos);
	}
	if (planted_shift)
		memmove(o.pcm, o.pcm + o.ch, (size_t)(o.frames - 1) * o.ch * sizeof(float));
	worst = o.frames >= rf ? lsb_diff(o.pcm, cmp, rf, o.ch, &rms, &where) : 1e9;
	if (planted_shift) {
		/* the negative control: must not pass */
		check(worst > OPUS_MAX_LSB, "negative control: %s shifted by one sample differs by %.1f LSB (must exceed %.1f)",
		      base_name(path), worst, OPUS_MAX_LSB);
	} else {
		ok = mp_adec_rate(d) == 48000 && o.ch == want_ch && o.bad == 0 && o.frames >= rf &&
		     o.frames - rf <= 2880 && worst <= OPUS_MAX_LSB && o.first_skipped == preskip;
		check(ok, "%-18s Opus %d ch -> %d ch, %d packets, %ld frames (ffmpeg %ld), pre-skip %d (skipped %d): "
		      "max %.3f LSB (at frame %ld), RMS %.4f LSB", base_name(path), m.channels, o.ch, m.n, o.frames, rf,
		      preskip, o.first_skipped, worst, where, rms);
	}
	if (cmp != ref)
		free(cmp);
	free(ref);
	free(o.pcm);
	mp_adec_close(d);
	media_free(&m);
	return 0;
}

/* third-octave band energies (RBJ band-pass, 1/3 octave) of channel c over frames i0..i1 of x (ch channels) */
static void band_energies(const float *x, int ch, int c, long i0, long i1, int rate, double *e, int *nb)
{
	int k, n = 0;

	for (k = -9; k <= 12; k++) {
		const double fc = 1000.0 * pow(2.0, k / 3.0), w0 = 2 * M_PI * fc / rate;
		double alpha, b0, b2, a0, a1, a2, x1 = 0, x2 = 0, y1 = 0, y2 = 0, sum = 0;
		long i;

		if (fc > 0.45 * rate)
			break;
		alpha = sin(w0) * sinh(log(2.0) / 2.0 * (1.0 / 3.0) * w0 / sin(w0));
		b0 = alpha;
		b2 = -alpha;
		a0 = 1 + alpha;
		a1 = -2 * cos(w0);
		a2 = 1 - alpha;
		for (i = i0; i < i1; i++) {
			const double in = x[i * ch + c], y = (b0 * in + b2 * x2 - a1 * y1 - a2 * y2) / a0;

			x2 = x1;
			x1 = in;
			y2 = y1;
			y1 = y;
			if (i >= i0 + 4096)
				sum += y * y;
		}
		e[n++] = sum;
	}
	*nb = n;
}

/* the energy criterion: worst band deviation (dB) over the channels, share of segments within SEG_DB */
static void energy_compare(const float *a, const float *b, int ch, int lag, long na, long nb, int rate, double gain,
                           double *worst_band, double *seg_share)
{
	long i0 = 4096, i1 = na - 4096, i, segs = 0, good = 0;
	double ea[24], eb[24], tot = 0, avg;
	int c, k, n;
	float *g = NULL;

	if (lag < 0)
		i0 -= lag;
	if (i1 + lag > nb - 4096)
		i1 = nb - 4096 - lag;
	*worst_band = 0;
	if (gain != 1.0) {
		g = malloc((size_t)na * ch * sizeof(float));
		for (i = 0; i < na * ch; i++)
			g[i] = (float)(a[i] * gain);
		a = g;
	}
	for (c = 0; c < ch; c++) {
		double sa = 0;

		band_energies(a, ch, c, i0, i1, rate, ea, &n);
		band_energies(b + (long)lag * ch, ch, c, i0, i1, rate, eb, &n);
		for (k = 0; k < n; k++)
			sa += eb[k];
		for (k = 0; k < n; k++)
			if (eb[k] >= 1e-3 * sa) {
				const double d = fabs(10.0 * log10((ea[k] + 1e-30) / (eb[k] + 1e-30)));
				if (d > *worst_band)
					*worst_band = d;
			}
	}
	for (i = i0; i < i1; i++)
		for (c = 0; c < ch; c++)
			tot += (double)b[(i + lag) * ch + c] * b[(i + lag) * ch + c];
	avg = tot / (double)(i1 - i0) * 2048.0;
	for (i = i0; i + 2048 <= i1; i += 2048) {
		double sa = 0, sb = 0;
		long j;

		for (j = i; j < i + 2048; j++)
			for (c = 0; c < ch; c++) {
				sa += (double)a[j * ch + c] * a[j * ch + c];
				sb += (double)b[(j + lag) * ch + c] * b[(j + lag) * ch + c];
			}
		if (sb < 1e-5 * avg)
			continue;
		segs++;
		good += fabs(10.0 * log10((sa + 1e-30) / sb)) <= SEG_DB;
	}
	*seg_share = segs ? (double)good / segs : 0;
	free(g);
}

/* 10 log10 of (side energy / mid energy) over the aligned frames, stereo */
static double side_mid_db(const float *x, long i0, long i1)
{
	double m = 0, sd = 0;
	long i;

	for (i = i0; i < i1; i++) {
		const double l = x[2 * i], r = x[2 * i + 1];

		m += (l + r) * (l + r);
		sd += (l - r) * (l - r);
	}
	return 10.0 * log10((sd + 1e-30) / (m + 1e-30));
}

static int crit_of(const char *name)
{
	if (strstr(name, "_pns") || !strncmp(name, "he2_", 4))
		return CRIT_ENERGY;
	if (!strncmp(name, "he_", 3))
		return CRIT_SNR_ENERGY;
	return CRIT_CONFORM;
}

static int test_aac(const char *path, double gain_fault)
{
	media m;
	mp_adec *d;
	decoded o;
	float *ref, *cmp;
	long rf;
	double snr, maxerr, rmserr = 0, band = 0, share = 1;
	const int crit = crit_of(base_name(path)), ps = !strncmp(base_name(path), "he2_", 4);
	double sm_mine = 0, sm_ref = 0;
	int want_ch, lag, ok, valid, mono_fault = 0;
	unsigned char pos[8];

	if (media_load(path, &m) != 0) {
		check(0, "%s: not read", base_name(path));
		return -1;
	}
	d = mp_adec_open(MP_ACODEC_AAC, m.adts ? NULL : m.extra, m.adts ? 0 : m.extra_len, m.rate, m.channels);
	if (!d) {
		check(0, "%s: mp_adec_open refused it", base_name(path));
		media_free(&m);
		return -1;
	}
	want_ch = m.channels > 2 ? 2 : m.channels;
	decode_all(d, &m, 0, m.n, &o);
	ref = ref_load(path, &m, &rf);
	if (!ref) {
		check(0, "%s: no reference", base_name(path));
		return -1;
	}
	cmp = ref;
	if (m.channels > 2) {
		if (layout_positions(m.layout, m.channels, pos) != 0) {
			check(0, "%s: layout %s unknown to the test", base_name(path), m.layout);
			return -1;
		}
		cmp = ref_downmix(ref, rf, m.channels, pos);
	}
	if (gain_fault < 0 && o.ch == 2) {   /* planted: no parametric stereo (both channels their mean) */
		long i;

		for (i = 0; i < o.frames; i++)
			o.pcm[2 * i] = o.pcm[2 * i + 1] = 0.5f * (o.pcm[2 * i] + o.pcm[2 * i + 1]);
		gain_fault = 1.0;
		mono_fault = 1;
	}
	valid = o.ch == want_ch && o.frames > 3 * 8192 && labs(o.frames - rf) <= 4096;
	lag = valid ? best_lag(o.pcm, o.frames, cmp, rf, o.ch, 4096) : 0;
	snr = valid ? snr_db(o.pcm, o.frames, cmp, rf, o.ch, lag, 4096, gain_fault, &maxerr, &rmserr) : -1e9;
	if (valid && crit != CRIT_CONFORM)
		energy_compare(o.pcm, cmp, o.ch, lag, o.frames, rf, m.rate, gain_fault, &band, &share);
	if (valid && ps && o.ch == 2) {
		const long i0 = 8192 + (lag < 0 ? -lag : 0), i1 = (o.frames < rf - lag ? o.frames : rf - lag) - 8192;
		sm_mine = side_mid_db(o.pcm, i0, i1);
		sm_ref = side_mid_db(cmp + (long)lag * 2, i0, i1);
	}
	switch (crit) {
	case CRIT_CONFORM:
		ok = valid && rmserr <= CONF_RMS && maxerr <= CONF_MAX;
		break;
	case CRIT_SNR_ENERGY:
		ok = valid && snr >= HEAAC_SNR_DB && band <= BAND_DB && share >= SEG_SHARE;
		break;
	default:
		ok = valid && band <= (ps ? BAND_PS_DB : BAND_DB) && share >= SEG_SHARE &&
		     (!ps || fabs(sm_mine - sm_ref) <= SIDE_MID_DB);
		break;
	}
	if (gain_fault != 1.0 || mono_fault) {
		if (mono_fault)
			check(!ok, "negative control: %s without its parametric stereo (both channels their mean): must fail",
			      base_name(path));
		else
			check(!ok, "negative control: %s with a gain of %.3f: must fail its criterion (%s)", base_name(path),
			      gain_fault, crit == CRIT_CONFORM ? "conformance RMS / max" : crit == CRIT_SNR_ENERGY ?
			      "SNR, bands, segments" : "bands, segments");
		printf("         (SNR %.1f dB, RMS error %.2e, max %.2e, worst band %.2f dB, segments within %.1f dB %.1f %%%s)\n",
		       snr, rmserr, maxerr, band, SEG_DB, 100 * share,
		       !ps ? "" : fabs(sm_mine - sm_ref) <= SIDE_MID_DB ? ", side/mid within 1 dB" : ", side/mid off");
		if (ps)
			printf("         (side / mid energy: %.2f dB, ffmpeg %.2f dB)\n", sm_mine, sm_ref);
	} else {
		ok = ok && mp_adec_rate(d) == m.rate && o.bad == 0 && o.first_skipped > 0;
		if (crit == CRIT_CONFORM)
			check(ok, "%-18s AAC %s %d Hz %d ch -> %d ch, %d packets, %ld frames (ffmpeg %ld), lag %d, skipped %d: "
			      "RMS error %.2e (limit %.2e), max %.2e (limit %.2e), SNR %.1f dB", base_name(path),
			      m.adts ? "ADTS" : "ASC ", m.rate, m.channels, o.ch, m.n, o.frames, rf, lag, o.first_skipped, rmserr,
			      CONF_RMS, maxerr, CONF_MAX, snr);
		else
			check(ok, "%-18s AAC %s %d Hz %d ch -> %d ch, %d packets, %ld frames (ffmpeg %ld), lag %d, skipped %d: "
			      "bands within %.2f dB (limit %.1f), segments within %.1f dB %.1f %% (limit %.0f %%)%s, SNR %.1f dB%s",
			      base_name(path), m.adts ? "ADTS" : "ASC ", m.rate, m.channels, o.ch, m.n, o.frames, rf, lag,
			      o.first_skipped, band, ps ? BAND_PS_DB : BAND_DB, SEG_DB, 100 * share, 100 * SEG_SHARE,
			      ps ? (fabs(sm_mine - sm_ref) <= SIDE_MID_DB ? ", side/mid as ffmpeg's within 1 dB" : ", SIDE/MID OFF") : "",
			      snr, crit == CRIT_SNR_ENERGY ? " (limit 45)" : " (no common waveform)");
		if (ps)
			printf("         (side / mid energy: %.2f dB, ffmpeg %.2f dB)\n", sm_mine, sm_ref);
	}
	if (cmp != ref)
		free(cmp);
	free(ref);
	free(o.pcm);
	mp_adec_close(d);
	media_free(&m);
	return 0;
}

/* a seek: reset, then from `back` packets before packet `at`; the output from `at` on against the straight decode */
static void test_reset(const char *path, int codec)
{
	media m;
	mp_adec *d;
	decoded a, b;
	static float buf[MP_ADEC_MAX_FRAMES * 2];
	long *start, off = 0;
	int i, at, back, n, got_frames_ok = 1;
	double early = 0, mid = 0, late = 0;
	long run_in = 0;

	if (media_load(path, &m) != 0)
		return;
	d = mp_adec_open(codec, m.adts ? NULL : m.extra, m.adts ? 0 : m.extra_len, m.rate, m.channels);
	if (!d) {
		check(0, "%s: reset test: not opened", base_name(path));
		media_free(&m);
		return;
	}
	/* the straight decode, with each packet's first frame */
	start = calloc((size_t)m.n + 1, sizeof(long));
	memset(&a, 0, sizeof(a));
	a.ch = mp_adec_channels(d);
	a.pcm = malloc((size_t)(m.n + 1) * MP_ADEC_MAX_FRAMES * a.ch * sizeof(float));
	for (i = 0; i < m.n; i++) {
		start[i] = off;
		n = mp_adec_decode(d, m.pkt[i], m.len[i], buf, MP_ADEC_MAX_FRAMES);
		if (n > 0) {
			memcpy(a.pcm + off * a.ch, buf, (size_t)n * a.ch * sizeof(float));
			off += n;
		}
	}
	start[m.n] = off;
	at = m.n / 2;
	if (codec == MP_ACODEC_OPUS) {
		/* 80 ms of run-in before the target (WebM's SeekPreRoll), dropped by the decoder */
		for (back = 0, run_in = 0; at - back > 0 && run_in < 3840; back++)
			run_in += start[at - back] - start[at - back - 1];
	} else
		back = 1;                        /* AAC: one packet before (its output is the decoder's delay) */
	mp_adec_reset(d);
	memset(&b, 0, sizeof(b));
	for (i = at - back; i < at + 50 && i < m.n; i++) {
		n = mp_adec_decode(d, m.pkt[i], m.len[i], buf, MP_ADEC_MAX_FRAMES);
		if (i < at) {
			got_frames_ok &= n == 0;
			b.skipped_total += mp_adec_skipped(d);
			continue;
		}
		got_frames_ok &= n == start[i + 1] - start[i];
		if (n > 0) {
			int k;
			for (k = 0; k < n * a.ch; k++) {
				const double e = fabs((double)buf[k] - a.pcm[start[i] * a.ch + k]);

				if (i - at < 5) {
					if (e > early)
						early = e;
				} else if (i - at < 25) {
					if (e > mid)
						mid = e;
				} else if (e > late)
					late = e;
			}
		}
	}
	if (codec == MP_ACODEC_OPUS)
		/* (the decoder converges, it is not bit-equal at once: RFC 7845 asks for these 80 ms and no more - the
		    criteria of the block's own test) */
		check(got_frames_ok && b.skipped_total == run_in && early < 0.1 && late < 1e-3,
		      "%-18s seek: reset, %d packets (%ld frames) of run-in dropped (skipped %ld), then every packet's length; "
		      "largest difference to the straight decode %.1e in packets 0-4 (limit 0.1), %.1e in 5-24, %.1e in 25-49 "
		      "(limit 1e-3)", base_name(path), back, run_in, b.skipped_total, early, mid, late);
	else
		/* (LC without PNS: the packet before the target restores the overlap - the same samples as the straight decode) */
		check(got_frames_ok && b.skipped_total > 0 && early < 1e-6 && mid < 1e-6 && late < 1e-6,
		      "%-18s seek: reset, the packet before the target gives no frames (skipped %ld), then every packet's "
		      "length; largest difference to the straight decode %.1e / %.1e / %.1e (limit 1e-6)",
		      base_name(path), b.skipped_total, early, mid, late);
	free(start);
	free(a.pcm);
	mp_adec_close(d);
	media_free(&m);
}

/* AAC opened three ways must give the same samples */
static void test_aac_paths(const char *mp4path, const char *adtspath)
{
	media m;
	mp_adec *d1, *d2;
	decoded a, b;
	int same;

	if (media_load(mp4path, &m) == 0) {
		d1 = mp_adec_open(MP_ACODEC_AAC, m.extra, m.extra_len, m.rate, m.channels);
		d2 = mp_adec_open(MP_ACODEC_AAC, NULL, 0, m.rate, m.channels);   /* raw frames, a made-up config */
		if (d1 && d2) {
			decode_all(d1, &m, 0, m.n, &a);
			decode_all(d2, &m, 0, m.n, &b);
			same = a.frames == b.frames && a.ch == b.ch && a.frames > 0 &&
			       !memcmp(a.pcm, b.pcm, (size_t)a.frames * a.ch * sizeof(float));
			check(same, "%-18s raw frames without AudioSpecificConfig (made from %d Hz, %d ch) = with it: "
			      "%ld frames bit-exact", base_name(mp4path), m.rate, m.channels, a.frames);
			free(a.pcm);
			free(b.pcm);
		} else
			check(0, "%s: not opened without extradata", base_name(mp4path));
		mp_adec_close(d1);
		mp_adec_close(d2);
		media_free(&m);
	}
	if (media_load(adtspath, &m) == 0) {
		d1 = mp_adec_open(MP_ACODEC_AAC, NULL, 0, m.rate, m.channels);
		d2 = mp_adec_open(MP_ACODEC_AAC, m.pkt[0], 7, 0, 0);            /* the ADTS header as extradata */
		if (d1 && d2) {
			decode_all(d1, &m, 0, m.n, &a);
			decode_all(d2, &m, 0, m.n, &b);
			same = a.frames == b.frames && a.ch == b.ch && a.frames > 0 &&
			       !memcmp(a.pcm, b.pcm, (size_t)a.frames * a.ch * sizeof(float)) &&
			       mp_adec_rate(d1) == mp_adec_rate(d2);
			check(same, "%-18s ADTS with its header as extradata = without: %ld frames bit-exact, %d Hz",
			      base_name(adtspath), a.frames, mp_adec_rate(d2));
			free(a.pcm);
			free(b.pcm);
		} else
			check(0, "%s: ADTS header as extradata refused", base_name(adtspath));
		mp_adec_close(d1);
		mp_adec_close(d2);
		media_free(&m);
	}
}

/* broken packets: never a crash or a count beyond the buffer; afterwards good packets decode again */
static void test_broken(const char *opus_path, const char *aac_path)
{
	const char *paths[2] = { opus_path, aac_path };
	static float buf[MP_ADEC_MAX_FRAMES * 2];
	static uint8_t junk[2000];
	uint32_t seed = 12345;
	int t;

	for (t = 0; t < 2; t++) {
		media m;
		mp_adec *d;
		int i, k, neg = 0, sane = 1, after = 0;

		if (media_load(paths[t], &m) != 0)
			continue;
		d = mp_adec_open(m.codec, m.adts ? NULL : m.extra, m.adts ? 0 : m.extra_len, m.rate, m.channels);
		if (!d) {
			check(0, "%s: not opened", base_name(paths[t]));
			continue;
		}
		for (i = 0; i < 20; i++)
			mp_adec_decode(d, m.pkt[i], m.len[i], buf, MP_ADEC_MAX_FRAMES);
		for (i = 0; i < 200; i++) {
			int len, n;

			seed = seed * 1103515245u + 12345u;
			len = 1 + (int)(seed >> 16) % 1500;
			for (k = 0; k < len; k++) {
				seed = seed * 1103515245u + 12345u;
				junk[k] = (uint8_t)(seed >> 24);
			}
			if (i % 3 == 0 && m.codec == MP_ACODEC_AAC && m.adts) {   /* a valid-looking ADTS header on junk */
				memcpy(junk, m.pkt[30], 7);
			}
			n = mp_adec_decode(d, junk, len, buf, MP_ADEC_MAX_FRAMES);
			neg += n < 0;
			sane &= n <= MP_ADEC_MAX_FRAMES;
		}
		mp_adec_reset(d);
		for (i = 40; i < 80; i++)
			after += mp_adec_decode(d, m.pkt[i], m.len[i], buf, MP_ADEC_MAX_FRAMES) > 0;
		check(sane && after >= 30, "%-18s 200 broken packets: %d refused, none beyond the buffer; after a reset %d of "
		      "40 good packets decode", base_name(paths[t]), neg, after);
		mp_adec_close(d);
		media_free(&m);
	}
}

static void test_refusals(void)
{
	static const uint8_t ambi[23] = { 'O', 'p', 'u', 's', 'H', 'e', 'a', 'd', 1, 4, 0x38, 1, 0x80, 0xBB, 0, 0, 0, 0,
	                                  2, 4, 0, 0, 1 };
	static const uint8_t bad_asc[2] = { 0xFF, 0xFF };
	static const uint8_t notopus[19] = "NotAnOpusHeadAtAll";
	mp_adec *a = mp_adec_open(MP_ACODEC_OPUS, ambi, sizeof(ambi), 48000, 4);
	mp_adec *b = mp_adec_open(MP_ACODEC_AAC, bad_asc, sizeof(bad_asc), 48000, 2);
	mp_adec *c = mp_adec_open(MP_ACODEC_OTHER, NULL, 0, 48000, 2);
	mp_adec *e = mp_adec_open(MP_ACODEC_OPUS, notopus, sizeof(notopus), 48000, 6);
	mp_adec *f = mp_adec_open(MP_ACODEC_OPUS, NULL, 0, 48000, 2);   /* no OpusHead, stereo: taken without pre-skip */

	check(!a && !b && !c && !e && f && mp_adec_channels(f) == 2,
	      "refused: Opus mapping family 2 (%s), an AudioSpecificConfig of object type 31 + escape (%s), another codec "
	      "(%s), 6-channel Opus without OpusHead (%s); taken: stereo Opus without OpusHead (%s)",
	      a ? "TAKEN" : "yes", b ? "TAKEN" : "yes", c ? "TAKEN" : "yes", e ? "TAKEN" : "yes", f ? "yes" : "REFUSED");
	mp_adec_close(a);
	mp_adec_close(b);
	mp_adec_close(c);
	mp_adec_close(e);
	mp_adec_close(f);
}

static void downmix_table(void)
{
	/* adec's gains for faad2's 5.1 order (C, L, R, Ls, Rs, LFE) against the matrix written out */
	static const unsigned char pos[6] = { MP_POS_FC, MP_POS_FL, MP_POS_FR, MP_POS_BL, MP_POS_BR, MP_POS_LFE };
	const double h = sqrt(0.5), k = 1.0 / (1.0 + 2.0 * h);
	const double wl[6] = { h * k, k, 0, h * k, 0, 0 }, wr[6] = { h * k, 0, k, 0, h * k, 0 };
	float gl[6], gr[6];
	double worst = 0;
	int i;

	mp_downmix_gains(6, pos, gl, gr);
	for (i = 0; i < 6; i++) {
		if (fabs(gl[i] - wl[i]) > worst)
			worst = fabs(gl[i] - wl[i]);
		if (fabs(gr[i] - wr[i]) > worst)
			worst = fabs(gr[i] - wr[i]);
	}
	check(worst < 1e-6, "down-mix gains for C L R Ls Rs LFE: L %.4f %.4f %.4f %.4f %.4f %.4f, R %.4f %.4f %.4f %.4f "
	      "%.4f %.4f (ITU-R BS.775, sum 1)", gl[0], gl[1], gl[2], gl[3], gl[4], gl[5], gr[0], gr[1], gr[2], gr[3],
	      gr[4], gr[5]);
}

/* ---- PCM (V0.0.2): every format against its arithmetic written out ----------------------------------------------- */
/* The expected float of every sample is computed here on its own: the integer as a double divided by 2^(bits - 1)
   (u8: minus 128, over 128) - exact in double - then rounded once to float; float 32 the same bits; float 64 the double
   rounded to float. ffmpeg's conversion (libswresample) gives exactly these (the same correctly rounded values). */
static uint32_t prng = 20261203u;
static uint32_t rnd32(void)
{
	prng = prng * 1664525u + 1013904223u;
	return prng ^ (prng >> 15);
}

static void put_be(uint8_t *p, int bytes, int be, uint64_t v)
{
	int k;

	for (k = 0; k < bytes; k++)
		p[be ? k : bytes - 1 - k] = (uint8_t)(v >> (8 * (bytes - 1 - k)));
}

/* sample s of a test signal in the format (bits, fl): its coded value and its expected float */
static void pcm_sample(int bits, int fl, long s, uint64_t *code, double *want, int *nan)
{
	static const double specials[] = { 0.0, -0.0, 1.0, -1.0, 0.5, 3.75, -7.5, 1e-40, -1e-300, 1e300, 1.0 / 3.0 };
	*nan = 0;
	if (!fl) {
		const int64_t lo = bits == 8 ? 0 : -((int64_t)1 << (bits - 1)), hi = bits == 8 ? 255 : ((int64_t)1 << (bits - 1)) - 1;
		int64_t v;

		if (s < 4)
			v = s == 0 ? lo : s == 1 ? hi : s == 2 ? (bits == 8 ? 128 : 0) : (bits == 8 ? 127 : -1);
		else
			v = lo + (int64_t)(((uint64_t)rnd32() << 32 | rnd32()) % (uint64_t)(hi - lo + 1));
		*code = (uint64_t)v & (bits == 64 ? ~0ull : ((uint64_t)1 << bits) - 1);
		*want = bits == 8 ? (double)(v - 128) / 128.0 : (double)v / (double)((uint64_t)1 << (bits - 1));
		*want = (float)*want;
		return;
	}
	if (bits == 32) {
		float f;
		uint32_t u;

		if (s < (long)(sizeof(specials) / sizeof(*specials)))
			f = (float)specials[s];
		else if (s == 20)
			f = 1.0f / 0.0f;
		else if (s == 21)
			f = 0.0f / 0.0f;
		else
			f = ((float)(rnd32() & 0xFFFFFF) / 8388608.0f - 1.0f) * 1.2f;
		memcpy(&u, &f, 4);
		*code = u;
		*want = f;
		*nan = f != f;
	} else {
		double x;
		uint64_t u;

		if (s < (long)(sizeof(specials) / sizeof(*specials)))
			x = specials[s];
		else if (s == 20)
			x = -1.0 / 0.0;
		else if (s == 21)
			x = 0.0 / 0.0;
		else
			x = ((double)(rnd32() & 0xFFFFFF) / 8388608.0 - 1.0) * 1.2 + (double)rnd32() * 1e-17;
		memcpy(&u, &x, 8);
		*code = u;
		*want = (float)x;
		*nan = x != x;
	}
}

/* every format, 1 / 2 / 6 channels (6: the usual 5.1 order, down-mixed - against the ITU matrix written out), and a
   4-channel stream with a channel mask (FL FR FC BC: not the usual quad) */
static void test_pcm_formats(void)
{
	static const int fmt[][3] = { { 8, 0, 0 }, { 16, 0, 0 }, { 16, 0, 1 }, { 24, 0, 0 }, { 24, 0, 1 }, { 32, 0, 0 },
	                              { 32, 0, 1 }, { 32, 1, 0 }, { 32, 1, 1 }, { 64, 1, 0 }, { 64, 1, 1 } };
	static float out[MP_ADEC_MAX_FRAMES * 2];
	const long frames = 9000;
	size_t f;
	int c;

	for (f = 0; f < sizeof(fmt) / sizeof(*fmt); f++) {
		const int bits = fmt[f][0], fl = fmt[f][1], be = fmt[f][2], bytes = bits / 8;
		int ok = 1;
		double worst6 = 0;

		for (c = 0; c < 4 && ok; c++) {
			static const unsigned char p51[6] = { MP_POS_FL, MP_POS_FR, MP_POS_FC, MP_POS_LFE, MP_POS_BL, MP_POS_BR };
			static const unsigned char p40[4] = { MP_POS_FL, MP_POS_FR, MP_POS_FC, MP_POS_BC };
			const int ch = c == 0 ? 1 : c == 1 ? 2 : c == 2 ? 6 : 4;
			const uint8_t extra[7] = { (uint8_t)bits, (uint8_t)fl, (uint8_t)be, 0x07, 0x01, 0, 0 };   /* mask 0x107 */
			uint8_t *pk = malloc((size_t)frames * ch * bytes + 1);
			double *want = malloc((size_t)frames * ch * sizeof(double));
			int *isnan_ = malloc((size_t)frames * ch * sizeof(int));
			mp_adec *d = mp_adec_open(MP_ACODEC_PCM, extra, ch == 4 ? 7 : 3, 44100, ch);
			long i, at = 0;

			for (i = 0; i < frames * ch; i++) {
				uint64_t code;

				pcm_sample(bits, fl, i, &code, &want[i], &isnan_[i]);
				put_be(pk + i * bytes, bytes, be, code);
			}
			if (!d || mp_adec_rate(d) != 44100 || mp_adec_channels(d) != (ch > 2 ? 2 : ch)) {
				ok = 0;
			}
			while (ok && at < frames) {
				/* packets of 4096 frames; the last with a partial frame behind it (left out) - one byte, where a
				   frame has more than one */
				const long n = frames - at < 4096 ? frames - at : 4096;
				const int len = (int)(n * ch * bytes) + (n < 4096 && ch * bytes > 1 ? 1 : 0);
				const int got = mp_adec_decode(d, pk + at * ch * bytes, len, out, MP_ADEC_MAX_FRAMES);

				if (got != n || mp_adec_skipped(d) != 0) {
					ok = 0;
					break;
				}
				for (i = 0; i < n; i++) {
					if (ch <= 2) {
						int k;

						for (k = 0; k < ch; k++) {
							const double w = want[(at + i) * ch + k];
							const float g = out[i * ch + k];

							if (isnan_[(at + i) * ch + k] ? g == g : memcmp(&g, &(float){ (float)w }, 4) != 0)
								ok = 0;
						}
					} else {
						/* the down-mix: L = FL + h C + h (side / back L) [+ 0.5 BC], R likewise, over 1 + 2h (or the
						   larger gain sum) - LFE out */
						const double h = sqrt(0.5);
						const unsigned char *pos = ch == 6 ? p51 : p40;
						double l = 0, r = 0, sl = 0, sr = 0;
						int k;

						for (k = 0; k < ch; k++) {
							const double x = want[(at + i) * ch + k];
							double gl = 0, gr = 0;

							if (isnan_[(at + i) * ch + k])
								continue;
							switch (pos[k]) {
							case MP_POS_FL: gl = 1; break;
							case MP_POS_FR: gr = 1; break;
							case MP_POS_FC: gl = gr = h; break;
							case MP_POS_BL: gl = h; break;
							case MP_POS_BR: gr = h; break;
							case MP_POS_BC: gl = gr = 0.5; break;
							default: break;
							}
							l += gl * x;
							r += gr * x;
							sl += gl;
							sr += gr;
						}
						{
							const double kk = sl > sr ? sl : sr, scale = kk > 1 ? kk : 1;
							int anynan = 0;

							for (k = 0; k < ch; k++)
								anynan |= isnan_[(at + i) * ch + k];
							if (!anynan) {
								const double el = fabs(out[2 * i] - l / scale), er = fabs(out[2 * i + 1] - r / scale);
								const double tol = 1e-6 * (1 + fabs(l) + fabs(r));

								if (el > worst6)
									worst6 = el;
								if (er > worst6)
									worst6 = er;
								if (el > tol || er > tol)
									ok = 0;
							}
						}
					}
				}
				at += n;
			}
			mp_adec_close(d);
			free(pk);
			free(want);
			free(isnan_);
		}
		check(ok, "PCM %s%d %s: 9000 frames mono / stereo bit-exact to the conversion written out, 5.1 and 4.0 (channel "
		      "mask) down-mixed within float rounding (worst %.1e), a partial frame left out", fl ? "float " :
		      bits == 8 ? "unsigned " : "signed ", bits, bits == 8 ? "" : be ? "big-endian" : "little-endian", worst6);
	}
	{
		static const uint8_t b12[3] = { 12, 0, 0 }, f16[3] = { 16, 1, 0 }, s16[3] = { 16, 0, 0 };
		static uint8_t big[(MP_ADEC_MAX_FRAMES + 240) * 4];   /* (16-bit stereo: 240 frames over the limit) */
		mp_adec *a = mp_adec_open(MP_ACODEC_PCM, b12, 3, 48000, 2), *b = mp_adec_open(MP_ACODEC_PCM, f16, 3, 48000, 2);
		mp_adec *c9 = mp_adec_open(MP_ACODEC_PCM, s16, 3, 48000, 9), *e = mp_adec_open(MP_ACODEC_PCM, s16, 2, 48000, 2);
		mp_adec *n = mp_adec_open(MP_ACODEC_PCM, NULL, 0, 48000, 2), *g = mp_adec_open(MP_ACODEC_PCM, s16, 3, 48000, 2);
		const int over = g ? mp_adec_decode(g, big, (int)sizeof(big), out, MP_ADEC_MAX_FRAMES) : 0;
		/* an output that is not word-aligned (the PPU would stop on the float stores): refused, before any store */
		const int odd = g ? mp_adec_decode(g, big, 8, (float *)(void *)((char *)out + 2), MP_ADEC_MAX_FRAMES) : 0;
		const int fine = g ? mp_adec_decode(g, big, 8, out, MP_ADEC_MAX_FRAMES) : 0;

		check(!a && !b && !c9 && !e && !n && g && over < 0 && odd < 0 && fine == 2,
		      "PCM refused: 12 bit, float 16 bit, 9 channels, a 2-byte extradata, none; a packet of %d frames > "
		      "MP_ADEC_MAX_FRAMES (%d) refused (%d); an output 2 bytes off word alignment refused (%d), the same packet "
		      "into the aligned one: %d frames", MP_ADEC_MAX_FRAMES + 240, MP_ADEC_MAX_FRAMES, over, odd, fine);
		mp_adec_close(a);
		mp_adec_close(b);
		mp_adec_close(c9);
		mp_adec_close(e);
		mp_adec_close(n);
		mp_adec_close(g);
	}
}

/* ---- the sound files of mkaudio.sh, through the demuxer (V0.0.2) --------------------------------------------------- */
enum { K_PCM, K_OPUS, K_AAC, K_AAC_PNS, K_UNPLAYABLE, K_MP3, K_FLAC, K_VORBIS, K_VORBIS_FF, K_VORBIS_LV, K_FLAC8192 };
static const struct { const char *name; int kind; } snd_files[] = {
	{ "snd_aac_adts_032k_mono44.aac", K_AAC }, { "snd_aac_adts_064k_st48_pns.aac", K_AAC_PNS },
	{ "snd_aac_adts_128k_st44.aac", K_AAC }, { "snd_aac_adts_256k_st48.aac", K_AAC },
	{ "snd_aac_adts_320k_st44.aac", K_AAC }, { "snd_aac_adts_crc_mono48.aac", K_AAC },
	{ "snd_aac_m4a_032k_mono48.m4a", K_AAC }, { "snd_aac_m4a_064k_st44.m4a", K_AAC },
	{ "snd_aac_m4a_128k_st48_at.m4a", K_AAC }, { "snd_aac_m4a_256k_st44_at.m4a", K_AAC },
	{ "snd_aac_m4a_320k_st48.m4a", K_AAC }, { "snd_aac_mka_128k_st44.mka", K_AAC },
	{ "snd_opus_ogg_032k_mono48.opus", K_OPUS }, { "snd_opus_ogg_064k_st44.opus", K_OPUS },
	{ "snd_opus_ogg_128k_st48.opus", K_OPUS }, { "snd_opus_ogg_256k_mono44.opus", K_OPUS },
	{ "snd_opus_ogg_320k_st48.opus", K_OPUS }, { "snd_opus_ogg_pages_st48.opus", K_OPUS },
	{ "snd_opus_ogg_51_48.opus", K_OPUS }, { "snd_opus_webm_032k_mono44.webm", K_OPUS },
	{ "snd_opus_webm_064k_st48.webm", K_OPUS }, { "snd_opus_webm_128k_st44.webm", K_OPUS },
	{ "snd_opus_webm_256k_st48.webm", K_OPUS }, { "snd_opus_webm_320k_st44.webm", K_OPUS },
	{ "snd_opus_mka_032k_mono48.mka", K_OPUS }, { "snd_opus_mka_064k_st44.mka", K_OPUS },
	{ "snd_opus_mka_128k_st48.mka", K_OPUS }, { "snd_opus_mka_256k_mono44.mka", K_OPUS },
	{ "snd_opus_mka_320k_st48.mka", K_OPUS }, { "snd_opus_mka_levels.mka", K_OPUS },
	{ "snd_wav_u8_mono44.wav", K_PCM }, { "snd_wav_s16_st44.wav", K_PCM }, { "snd_wav_s16_mono48.wav", K_PCM },
	{ "snd_wav_s24_st48.wav", K_PCM }, { "snd_wav_s24_st96.wav", K_PCM }, { "snd_wav_s32_mono96.wav", K_PCM },
	{ "snd_wav_f32_st44.wav", K_PCM }, { "snd_wav_f32_st96.wav", K_PCM }, { "snd_wav_f64_mono48.wav", K_PCM },
	{ "snd_wav_s16_rf64_st48.wav", K_PCM }, { "snd_wav_s24_51_48.wav", K_PCM }, { "snd_wav_s16_id3_st44.wav", K_PCM },
	{ "snd_pcm_mka_s16be_st48.mka", K_PCM }, { "snd_pcm_mka_s24_st96.mka", K_PCM },
	{ "snd_pcm_mka_f32_st44.mka", K_PCM }, { "snd_pcm_mka_u8_mono48.mka", K_PCM },
	{ "snd_vorbis_ogg_st44.ogg", K_VORBIS_FF }, { "snd_mp3_mka_128k_st44.mka", K_MP3 },
	/* the review's cases (leaf 2.2 G7): ADTS of 4 raw data blocks a frame with CRC (one packet a block: the frames of
	   snd_aac_adts_128k_st44.aac, its reference); 2 blocks without CRC (the track refused); channel configuration 0
	   with its PCE (2.1); behind ID3v2.4 tags; Ogg Opus with audio on the OpusTags page, behind a 3 MB picture; two
	   links of one serial (the first link: the file it was made from); Vorbis behind a 3 MB picture (refused);
	   Matroska PCM without rate / channels (8000 Hz mono) */
	{ "snd_aac_adts_blocks_crc_st44.aac", K_AAC }, { "snd_aac_adts_blocks_st44.aac", K_UNPLAYABLE },
	{ "snd_aac_adts_pce_21_48.aac", K_AAC }, { "snd_aac_adts_id3v24_st48.aac", K_AAC },
	{ "snd_opus_ogg_shared_st48.opus", K_OPUS }, { "snd_opus_ogg_bigtags_st48.opus", K_OPUS },
	{ "snd_opus_ogg_chain_same.opus", K_OPUS }, { "snd_vorbis_ogg_bigtags_st44.ogg", K_VORBIS_FF },
	{ "snd_pcm_mka_nodef_mono8.mka", K_PCM },
	/* leaf 2.5: MP3 (CBR 32 - 320, VBR with Xing / VBRI, no tag, junk in front, MP2, in Matroska), FLAC (16 / 24 bit,
	   44.1 - 96 kHz, mono - 5.1, behind ID3v2, in Matroska; blocks of 8192: K_FLAC8192), Vorbis (32 - 320 kbit/s, 5.1,
	   WebM) */
	{ "snd_mp3_128k_st44.mp3", K_MP3 }, { "snd_mp3_032k_mono22.mp3", K_MP3 }, { "snd_mp3_064k_mono44.mp3", K_MP3 },
	{ "snd_mp3_256k_st48.mp3", K_MP3 }, { "snd_mp3_320k_st44.mp3", K_MP3 }, { "snd_mp3_vbr_v2_st44.mp3", K_MP3 },
	{ "snd_mp3_vbr_q4_st48.mp3", K_MP3 }, { "snd_mp3_notag_st44.mp3", K_MP3 }, { "snd_mp3_vbri_st44.mp3", K_MP3 },
	{ "snd_mp3_junk_st48.mp3", K_MP3 }, { "snd_mp2_192k_st48.mp2", K_MP3 },
	{ "snd_flac_st44.flac", K_FLAC }, { "snd_flac_16_st48_seek.flac", K_FLAC }, { "snd_flac_24_st96.flac", K_FLAC },
	{ "snd_flac_24_st48_seek.flac", K_FLAC }, { "snd_flac_16_mono44.flac", K_FLAC }, { "snd_flac_16_51_48.flac", K_FLAC },
	{ "snd_flac_16_st44_id3.flac", K_FLAC }, { "snd_flac_24_st96_ff.flac", K_FLAC8192 },
	{ "snd_flac_mka_st48.mka", K_FLAC },
	{ "snd_vorbis_ogg_032k_mono44.ogg", K_VORBIS }, { "snd_vorbis_ogg_064k_st44.ogg", K_VORBIS },
	{ "snd_vorbis_ogg_128k_st48.ogg", K_VORBIS }, { "snd_vorbis_ogg_256k_st44.ogg", K_VORBIS },
	{ "snd_vorbis_ogg_320k_st48.ogg", K_VORBIS }, { "snd_vorbis_ogg_51_48.ogg", K_VORBIS },
	{ "snd_vorbis_webm_128k_st44.webm", K_VORBIS },
	/* the Vorbis stream with its modes set by hand (the demuxer's sample counts): ffmpeg's decoder refuses many of its
	   packets - libvorbis is the only reference (its .lvref) */
	{ "snd_vorbis_ogg_modes.ogg", K_VORBIS_LV },
};
/* the files whose reference (.ref / .info) is another's: a chain of two links of one serial plays its first link */
static const char *snd_ref_of(const char *name)
{
	return !strcmp(name, "snd_opus_ogg_chain_same.opus") ? "snd_opus_ogg_032k_mono48.opus" : NULL;
}

/* the file's sound as the player gets it: the demuxer's best sound track, every packet through mp_adec */
static mp_adec *decode_file(const char *path, decoded *o, int *codec, int *nch, char *err, int errlen)
{
	static float buf[MP_ADEC_MAX_FRAMES * 2];
	mp_demux *dm = mp_demux_open(path, err, errlen);
	const mp_track *t;
	mp_adec *d;
	mp_packet p;
	long cap = 1 << 20;
	int a, i, first = 1;

	memset(o, 0, sizeof(*o));
	*codec = 0;
	if (!dm)
		return NULL;
	a = mp_demux_best(dm, MP_TRACK_AUDIO);
	for (i = 0; a < 0 && i < mp_demux_ntracks(dm); i++)
		if (mp_demux_track(dm, i)->type == MP_TRACK_AUDIO)
			a = i;
	if (a < 0) {
		snprintf(err, (size_t)errlen, "no sound track");
		mp_demux_close(dm);
		return NULL;
	}
	t = mp_demux_track(dm, a);
	*codec = t->codec;
	*nch = t->channels;
	d = mp_adec_open(t->codec, t->extradata, t->extradata_len, t->sample_rate, t->channels);
	if (!d) {
		snprintf(err, (size_t)errlen, "mp_adec_open refused it (%s)", t->codec_name);
		mp_demux_close(dm);
		return NULL;
	}
	for (i = 0; i < mp_demux_ntracks(dm); i++)
		mp_demux_enable(dm, i, i == a);
	o->ch = mp_adec_channels(d);
	o->rate = mp_adec_rate(d);
	o->pcm = malloc((size_t)cap * o->ch * sizeof(float));
	while (mp_demux_read(dm, &p) == 1) {
		int n;

		if (p.track != a)
			continue;
		n = mp_adec_decode(d, p.data, p.size, buf, MP_ADEC_MAX_FRAMES);
		if (first)
			o->first_skipped = mp_adec_skipped(d);
		first = 0;
		o->skipped_total += mp_adec_skipped(d);
		if (n < 0) {
			o->bad++;
			continue;
		}
		if (o->frames + n > cap) {
			cap *= 2;
			o->pcm = realloc(o->pcm, (size_t)cap * o->ch * sizeof(float));
		}
		memcpy(o->pcm + o->frames * o->ch, buf, (size_t)n * o->ch * sizeof(float));
		o->frames += n;
	}
	mp_demux_close(dm);
	return d;
}

/* ---- MP3 / FLAC / Vorbis (leaf 2.5): through the demuxer, played as the player plays them ------------------------ */
/* The packets of a file's sound track - the one the player chooses (mp_demux_best) - in memory */
typedef struct {
	int n, cap;
	uint8_t **data;
	int *len;
	int64_t *pts, *dur;
	int codec, rate, channels, extra_len;
	uint8_t *extra;
	char codec_name[16];
} pkts;

static void pkts_free(pkts *k)
{
	int i;

	for (i = 0; i < k->n; i++)
		free(k->data[i]);
	free(k->data);
	free(k->len);
	free(k->pts);
	free(k->dur);
	free(k->extra);
	memset(k, 0, sizeof(*k));
}

static int pkts_load(const char *path, pkts *k, char *err, int errlen)
{
	mp_demux *dm = mp_demux_open(path, err, errlen);
	const mp_track *t;
	mp_packet p;
	int a, i;

	memset(k, 0, sizeof(*k));
	if (!dm)
		return -1;
	a = mp_demux_best(dm, MP_TRACK_AUDIO);
	if (a < 0) {
		snprintf(err, (size_t)errlen, "no sound track the player takes");
		mp_demux_close(dm);
		return -1;
	}
	t = mp_demux_track(dm, a);
	k->codec = t->codec;
	k->rate = t->sample_rate;
	k->channels = t->channels;
	snprintf(k->codec_name, sizeof(k->codec_name), "%s", t->codec_name);
	if (t->extradata && t->extradata_len > 0) {
		k->extra = malloc((size_t)t->extradata_len);
		memcpy(k->extra, t->extradata, (size_t)t->extradata_len);
		k->extra_len = t->extradata_len;
	}
	for (i = 0; i < mp_demux_ntracks(dm); i++)
		mp_demux_enable(dm, i, i == a);
	while (mp_demux_read(dm, &p) == 1) {
		if (p.track != a)
			continue;
		if (k->n == k->cap) {
			k->cap = k->cap ? 2 * k->cap : 1024;
			k->data = realloc(k->data, (size_t)k->cap * sizeof(*k->data));
			k->len = realloc(k->len, (size_t)k->cap * sizeof(*k->len));
			k->pts = realloc(k->pts, (size_t)k->cap * sizeof(*k->pts));
			k->dur = realloc(k->dur, (size_t)k->cap * sizeof(*k->dur));
		}
		k->data[k->n] = malloc((size_t)p.size);
		memcpy(k->data[k->n], p.data, (size_t)p.size);
		k->len[k->n] = p.size;
		k->pts[k->n] = p.pts_us;
		k->dur[k->n] = p.duration_us;
		k->n++;
	}
	mp_demux_close(dm);
	return 0;
}

static int64_t us_frames(int64_t frames, int rate)
{
	return (int64_t)llround((double)frames * 1e6 / (double)rate);
}

typedef struct {
	long breaks;                         /* packets whose first frame is more than a frame from where the last ended */
	long trimmed;                        /* packets the end trim shortened */
	long dropped;                        /* frames dropped before time 0 */
	long ceil_drop;                      /* packets where player.c's rounding of the drop takes one frame more */
	int64_t first_t;                     /* the time of the first frame played (us) */
} play_info;

/* The player's sound path (src/playback/player.c, its sound thread) on the packets from `from` on: each packet
   decoded, its frames at pkt pts + mp_adec_skipped; the end trim where a packet's duration is shorter than what it
   decoded to and the durations are exact (the last packet that was not shorter decoded to exactly its duration, the
   next packet starts where the shorter duration ends); frames before time 0 dropped (the priming: LAME's delay,
   Matroska's CodecDelay, Ogg's first granule) - to the nearest frame: the pts are whole us, a frame boundary lies within
   half a us of them (player.c's ceil(x - 1e-9) takes one frame too many when the pts was rounded up: counted in
   ceil_drop). The frames played go to o, one after the other; a packet that does not start where the last one ended
   (within tol_us: a frame, Matroska's time stamps in whole ms a ms more) is a break. */
static void play_packets(mp_adec *d, const pkts *k, int from, decoded *o, play_info *pi, int64_t tol_us)
{
	static float buf[MP_ADEC_MAX_FRAMES * 2];
	const int rate = mp_adec_rate(d), ch = mp_adec_channels(d);
	long cap = 1 << 20;
	int64_t next_pts = INT64_MIN;
	int i, exact = 0;

	memset(o, 0, sizeof(*o));
	memset(pi, 0, sizeof(*pi));
	pi->first_t = INT64_MIN;
	o->ch = ch;
	o->rate = rate;
	o->pcm = malloc((size_t)cap * (size_t)ch * sizeof(float));
	for (i = from; i < k->n; i++) {
		const int n = mp_adec_decode(d, k->data[i], k->len[i], buf, MP_ADEC_MAX_FRAMES);
		const int skipped = mp_adec_skipped(d);
		const int64_t queued_next = i + 1 < k->n ? k->pts[i + 1] : INT64_MIN;
		int64_t pts;
		int end, off = 0;

		if (i == from)
			o->first_skipped = skipped;
		o->skipped_total += skipped;
		if (n < 0)
			o->bad++;
		if (n <= 0)
			continue;
		pts = k->pts[i] != INT64_MIN ? k->pts[i] + us_frames(skipped, rate) : next_pts;
		if (pts == INT64_MIN)
			pts = 0;
		end = n;
		if (k->dur[i] > 0) {
			const int64_t full = (int64_t)n + skipped, want = llround((double)k->dur[i] * rate / 1e6);

			if (want >= full) {
				exact = want == full;
			} else if (exact && (queued_next == INT64_MIN || k->pts[i] == INT64_MIN ||
			                     queued_next - k->pts[i] < (k->dur[i] + us_frames(full, rate)) / 2)) {
				end = want > skipped ? (int)(want - skipped) : 0;
				pi->trimmed++;
			}
		}
		next_pts = pts + us_frames(end, rate);
		if (pts < 0) {
			const double x = (double)(0 - pts) * rate / 1e6;
			const int64_t kk = (int64_t)ceil(x - rate * 0.5e-6 - 1e-9), kp = (int64_t)ceil(x - 1e-9);

			if (kp != kk && kk < end)
				pi->ceil_drop++;
			if (kk >= end) {
				pi->dropped += end;
				continue;
			}
			off = kk > 0 ? (int)kk : 0;
			pi->dropped += off;
		}
		if (end <= off)
			continue;
		if (pi->first_t == INT64_MIN)
			pi->first_t = pts + us_frames(off, rate);
		else if (llabs(pts + us_frames(off, rate) - (pi->first_t + us_frames(o->frames, rate))) > tol_us)
			pi->breaks++;
		while (o->frames + (end - off) > cap)
			cap *= 2;
		o->pcm = realloc(o->pcm, (size_t)cap * (size_t)ch * sizeof(float));
		memcpy(o->pcm + o->frames * ch, buf + (size_t)off * (size_t)ch, (size_t)(end - off) * (size_t)ch * sizeof(float));
		o->frames += end - off;
	}
}

/* libvorbis's decode of a Vorbis file (mkaudio.sh: <base>.lvref, f32, ffmpeg's channel order, the granules'
   trimming): frames x channels, NULL */
static float *lvref_load(const char *path, int channels, long *frames)
{
	char rp[1100];
	const char *dot = strrchr(path, '.');
	uint8_t *d;
	long size, n, i;
	float *out;

	if (!dot || channels <= 0)
		return NULL;
	snprintf(rp, sizeof(rp), "%.*s.lvref", (int)(dot - path), path);
	d = file_load(rp, &size);
	if (!d)
		return NULL;
	n = size / 4;
	out = malloc((size_t)(n > 0 ? n : 1) * sizeof(float));
	for (i = 0; out && i < n; i++) {
		const uint32_t v = (uint32_t)d[4 * i] | (uint32_t)d[4 * i + 1] << 8 | (uint32_t)d[4 * i + 2] << 16 |
		                   (uint32_t)d[4 * i + 3] << 24;

		memcpy(&out[i], &v, 4);
	}
	free(d);
	*frames = n / channels;
	return out;
}

/* a file of leaf 2.5's codecs: played (play_packets) against ffmpeg's decode (.ref, its own trimming applied) - the
   same length and no lag, then MP3 by the conformance criterion, FLAC bit-exact, Vorbis by SNR and largest error -
   Vorbis against libvorbis's decode as well (.lvref, the reference decoder): K_VORBIS_FF, a stream of ffmpeg's native
   encoder, against libvorbis's only (ffmpeg's native decoder differs from libvorbis on those: its SNR is shown).
   gain: a planted fault for the negative controls (1: none; a shift of one frame when < 0) */
static int played_compare(const char *dir, const char *name, int kind, double gain, int quiet)
{
	char path[1200], err[160] = "";
	media info;
	pkts k;
	decoded o;
	play_info pi;
	float *ref = NULL, *cmp = NULL;
	long rf = 0, i;
	unsigned char pos[8];
	mp_adec *d = NULL;
	int ok = 0, lag = 0, want_ch, start_ok;
	double worst = 0, maxerr = 0, rmserr = 0, snr = 0;
	const char *what = kind == K_MP3 ? "MP3" : kind == K_FLAC ? "FLAC" : "Vorbis";
	const int mkv = strstr(name, ".mka") || strstr(name, ".webm"), vorbis = kind == K_VORBIS || kind == K_VORBIS_FF;
	const int lvonly = kind == K_VORBIS_LV;   /* (libvorbis's decode is the reference: no ffmpeg one) */
	float *lv = NULL, *lvc = NULL;
	long lf = 0;
	int lv_lag = 0;
	double lv_snr = 0, lv_max = 0, lv_rms = 0, lv_ff = 0, d1, d2;

	memset(&o, 0, sizeof(o));
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	if (pkts_load(path, &k, err, sizeof(err)) != 0) {
		check(0, "%-32s not read: %s", name, err);
		return 0;
	}
	if (info_load(path, &info) != 0 ||
	    !(ref = lvonly ? lvref_load(path, info.channels, &rf) : ref_load(path, &info, &rf))) {
		check(0, "%-32s no reference (%s / .info)", name, lvonly ? ".lvref" : ".ref");
		goto out;
	}
	d = mp_adec_open(k.codec, k.extra, k.extra_len, k.rate, k.channels);
	if (!d) {
		check(0, "%-32s %s: mp_adec_open refused it", name, k.codec_name);
		goto out;
	}
	play_packets(d, &k, 0, &o, &pi, (mkv ? 1000 : 0) + 1000000 / k.rate + 1);
	if (gain < 0 && o.frames > 1) {
		memmove(o.pcm, o.pcm + o.ch, (size_t)(o.frames - 1) * (size_t)o.ch * sizeof(float));
		o.frames--;
	} else if (gain != 1.0) {
		for (i = 0; i < o.frames * o.ch; i++)
			o.pcm[i] = (float)(o.pcm[i] * gain);
	}
	cmp = ref;
	if (info.channels > 2) {
		if (layout_positions(info.layout, info.channels, pos) != 0) {
			check(0, "%-32s layout %s unknown to the test", name, info.layout);
			goto out;
		}
		cmp = ref_downmix(ref, rf, info.channels, pos);
	}
	want_ch = info.channels > 2 ? 2 : info.channels;
	/* the first frame played at time 0 (a Matroska file's blocks start where its first block is: any time) */
	start_ok = mkv ? pi.first_t >= 0 : llabs(pi.first_t) <= 1000000 / o.rate + 1;
	if (o.frames > 3 * 8192 && rf > 3 * 8192)
		lag = best_lag(o.pcm, o.frames, cmp, rf, o.ch, 2304);
	if (o.frames == rf)
		snr = snr_db(o.pcm, o.frames, cmp, rf, o.ch, 0, 0, 1.0, &maxerr, &rmserr);
	ok = k.codec == (kind == K_MP3 ? MP_ACODEC_MP3 : kind == K_FLAC ? MP_ACODEC_FLAC : MP_ACODEC_VORBIS) &&
	     o.bad == 0 && pi.breaks == 0 && start_ok && o.frames == rf && lag == 0 && o.rate == info.rate &&
	     o.ch == want_ch;
	if (vorbis) {
		lv = lvref_load(path, info.channels, &lf);
		lvc = lv && info.channels > 2 ? ref_downmix(lv, lf, info.channels, pos) : lv;
		if (lvc && o.frames > 3 * 8192 && lf > 3 * 8192)
			lv_lag = best_lag(o.pcm, o.frames, lvc, lf, o.ch, 2304);
		if (lvc && o.frames == lf) {
			lv_snr = snr_db(o.pcm, o.frames, lvc, lf, o.ch, 0, 0, 1.0, &lv_max, &lv_rms);
			if (lf == rf)
				lv_ff = snr_db(lvc, lf, cmp, rf, o.ch, 0, 0, 1.0, &d1, &d2);   /* (libvorbis against ffmpeg) */
		}
	}
	if (kind == K_FLAC) {
		for (i = 0; o.frames == rf && i < rf * o.ch; i++)
			if (fabs((double)o.pcm[i] - cmp[i]) > worst)
				worst = fabs((double)o.pcm[i] - cmp[i]);
		ok = ok && (info.channels > 2 ? worst <= 2e-6 : worst == 0);
		if (!quiet)
			check(ok, "%-32s FLAC %d Hz %d ch -> %d ch: %ld frames (ffmpeg %ld), lag %d, largest difference %.2e%s",
			      name, o.rate, info.channels, o.ch, o.frames, rf, lag, worst,
			      info.channels > 2 ? " (5.1 down-mixed: limit 2e-6)" : " (bit-exact)");
	} else if (kind == K_MP3) {
		ok = ok && rmserr <= CONF_RMS && maxerr <= CONF_MAX;
		if (!quiet)
			check(ok, "%-32s %s %d Hz %d ch: %ld frames (ffmpeg %ld), lag %d, %ld dropped before 0, %ld trimmed: RMS "
			      "error %.2e (limit %.2e), max %.2e (limit %.2e), SNR %.1f dB", name, k.codec_name, o.rate, o.ch,
			      o.frames, rf, lag, pi.dropped, pi.trimmed, rmserr, CONF_RMS, maxerr, CONF_MAX, snr);
	} else if (lvonly) {
		ok = ok && snr >= VORBIS_SNR_DB && maxerr <= VORBIS_MAX;
		if (!quiet)
			check(ok, "%-32s Vorbis, its modes set by hand, %d Hz %d ch: %ld frames (libvorbis %ld), lag %d, %ld "
			      "trimmed: SNR %.1f dB against libvorbis (limit %.0f), max %.2e (limit %.0e) - ffmpeg's decoder "
			      "refuses many of its packets: no reference", name, o.rate, o.ch, o.frames, rf, lag, pi.trimmed, snr,
			      VORBIS_SNR_DB, maxerr, VORBIS_MAX);
	} else {
		/* (the WebM file has no .lvref: its Ogg twin's time line starts 128 samples earlier - ffmpeg decodes its
		   libvorbis packets as libvorbis does, as the Ogg files show) */
		const int lv_ok = mkv ? !lv : lvc && o.frames == lf && lv_lag == 0 && lv_snr >= VORBIS_SNR_DB && lv_max <= VORBIS_MAX;

		if (kind == K_VORBIS)
			ok = ok && snr >= VORBIS_SNR_DB && maxerr <= VORBIS_MAX && lv_ok;
		else
			ok = k.codec == MP_ACODEC_VORBIS && o.bad == 0 && pi.breaks == 0 && start_ok && o.rate == info.rate &&
			     o.ch == want_ch && lv_ok;
		if (!quiet && kind == K_VORBIS && mkv)
			check(ok, "%-32s Vorbis %d Hz %d ch -> %d ch: %ld frames (ffmpeg %ld), lag %d, %ld trimmed: SNR %.1f dB "
			      "against ffmpeg (limit %.0f), max %.2e (limit %.0e) - libvorbis's packets in WebM", name, o.rate,
			      info.channels, o.ch, o.frames, rf, lag, pi.trimmed, snr, VORBIS_SNR_DB, maxerr, VORBIS_MAX);
		else if (!quiet && kind == K_VORBIS)
			check(ok, "%-32s Vorbis %d Hz %d ch -> %d ch: %ld frames (ffmpeg %ld, libvorbis %ld), lag %d / %d, %ld "
			      "trimmed: SNR %.1f dB against ffmpeg, %.1f against libvorbis (limit %.0f), max %.2e / %.2e (limit "
			      "%.0e)", name, o.rate, info.channels, o.ch, o.frames, rf, lf, lag, lv_lag, pi.trimmed, snr, lv_snr,
			      VORBIS_SNR_DB, maxerr, lv_max, VORBIS_MAX);
		else if (!quiet)
			check(ok, "%-32s Vorbis of ffmpeg's encoder %d Hz %d ch: %ld frames (libvorbis %ld), lag %d, %ld trimmed: "
			      "SNR %.1f dB against libvorbis (limit %.0f), max %.2e (limit %.0e); ffmpeg's decoder %.1f dB from "
			      "it, libvorbis's own %.1f dB from ffmpeg's", name, o.rate, o.ch, o.frames, lf, lv_lag, pi.trimmed,
			      lv_snr, VORBIS_SNR_DB, lv_max, VORBIS_MAX, snr, lv_ff);
	}
	if (!quiet && (pi.breaks || !start_ok || o.bad))
		printf("      (%s: %ld breaks in the time line, first frame at %lld us, %d broken packets)\n", what, pi.breaks,
		       (long long)pi.first_t, o.bad);
	if (!quiet && pi.ceil_drop)
		printf("      (player.c's ceil() would drop one frame more in %ld packet(s): the pts rounded up to the us)\n",
		       pi.ceil_drop);
out:
	if (cmp != ref)
		free(cmp);
	free(ref);
	if (lvc != lv)
		free(lvc);
	free(lv);
	free(o.pcm);
	mp_adec_close(d);
	pkts_free(&k);
	return ok;
}

static void test_played_file(const char *dir, const char *name, int kind)
{
	if (kind == K_FLAC8192) {
		/* blocks of 8192 samples: played once mp_audio.h's MP_ADEC_MAX_FRAMES takes them, else the probe says why */
		char path[1200], err[160] = "";
		mp_demux *dm;
		mp_probe_info pi;
		int best, pr;

		if (MP_ADEC_MAX_FRAMES >= 8192) {
			played_compare(dir, name, K_FLAC, 1.0, 0);
			return;
		}
		snprintf(path, sizeof(path), "%s/%s", dir, name);
		dm = mp_demux_open(path, err, sizeof(err));
		best = dm ? mp_demux_best(dm, MP_TRACK_AUDIO) : -2;
		pr = mp_demux_probe(path, &pi);
		check(dm && best < 0 && pr == 0 && !pi.playable && strstr(pi.reason, "8192"),
		      "%-32s FLAC in blocks of 8192 (MP_ADEC_MAX_FRAMES %d): its track refused (best %d): \"%s\"", name,
		      MP_ADEC_MAX_FRAMES, best, pr == 0 ? pi.reason : err);
		mp_demux_close(dm);
		return;
	}
	played_compare(dir, name, kind, 1.0, 0);
}

/* a seek: reset at packet `at`, then from there on against the straight decode (each packet's frames). MP3: packets
   whose bit reservoir reaches back before the reset give no frames (skipped), the first with frames lacks its overlap
   (the decoder's filter bank starts empty), from the next on the same samples. FLAC: every frame stands alone - the same
   samples at once. Vorbis: the first packet gives none (its overlap partner is missing), from the next on the same
   samples (less what mp_adec_skipped says the first lacks). */
static void test_reset_played(const char *dir, const char *name)
{
	static float buf[MP_ADEC_MAX_FRAMES * 2];
	char path[1200], err[160] = "";
	pkts k;
	mp_adec *d;
	float *all;
	long *start, off = 0;
	int i, n, at, ch, quiet_n = 0, lens_ok = 1;
	long skipped = 0, sound = 0;
	double first = 0, rest = 0;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	if (pkts_load(path, &k, err, sizeof(err)) != 0) {
		check(0, "%s: reset test: not read (%s)", name, err);
		return;
	}
	d = mp_adec_open(k.codec, k.extra, k.extra_len, k.rate, k.channels);
	if (!d) {
		check(0, "%s: reset test: not opened", name);
		pkts_free(&k);
		return;
	}
	ch = mp_adec_channels(d);
	start = calloc((size_t)k.n + 1, sizeof(long));
	all = malloc((size_t)(k.n + 1) * MP_ADEC_MAX_FRAMES * (size_t)ch * sizeof(float));
	for (i = 0; i < k.n; i++) {
		start[i] = off;
		n = mp_adec_decode(d, k.data[i], k.len[i], buf, MP_ADEC_MAX_FRAMES);
		if (n > 0) {
			memcpy(all + off * ch, buf, (size_t)n * (size_t)ch * sizeof(float));
			off += n;
		}
	}
	start[k.n] = off;
	at = k.n / 2;
	mp_adec_reset(d);
	for (i = at; i < at + 40 && i < k.n; i++) {
		const long len = start[i + 1] - start[i];
		int s, j;

		n = mp_adec_decode(d, k.data[i], k.len[i], buf, MP_ADEC_MAX_FRAMES);
		s = mp_adec_skipped(d);
		skipped += s;
		if (!sound && n <= 0) {
			quiet_n++;
			continue;
		}
		/* the frames given: the straight decode's of this packet from `s` on (what the decoder skipped at its start) */
		if (n != len - s || n < 0) {
			lens_ok = 0;
			continue;
		}
		/* (MP3: the filter bank starts empty - the first frame's samples, and in MPEG-2 / 2.5 the next frame's too,
		   whose synthesis takes over the first one's: the first 1152 frames of sound; Vorbis: its first packet with
		   frames; FLAC: none) */
		for (j = 0; j < n * ch; j++) {
			const double e = fabs((double)buf[j] - all[(start[i] + s) * ch + j]);
			const long f = sound + j / ch;

			if (k.codec == MP_ACODEC_MP3 ? f < 1152 : sound == 0) {
				if (e > first)
					first = e;
			} else if (e > rest)
				rest = e;
		}
		sound += n;
	}
	if (k.codec == MP_ACODEC_FLAC)
		check(lens_ok && quiet_n == 0 && skipped == 0 && first == 0 && rest == 0, "%-32s seek: reset at packet %d, every "
		      "frame at once its straight decode's samples (largest difference %.1e / %.1e)", name, at, first, rest);
	else if (k.codec == MP_ACODEC_VORBIS)
		check(lens_ok && quiet_n == 1 && first <= 1e-6 && rest <= 1e-6, "%-32s seek: reset at packet %d, the first "
		      "gives no frames, then every packet its length (%ld skipped); largest difference to the straight decode "
		      "%.1e, then %.1e (limit 1e-6)", name, at, skipped, first, rest);
	else
		check(lens_ok && quiet_n <= 4 && rest <= 1e-6, "%-32s seek: reset at packet %d, %d packet(s) without their bit "
		      "reservoir give no frames (%ld skipped), then every packet its length; largest difference to the straight "
		      "decode %.1e in the first 1152 frames of sound (the filter bank starts empty), %.1e after them (limit "
		      "1e-6)", name, at, quiet_n, skipped, first, rest);
	free(start);
	free(all);
	mp_adec_close(d);
	pkts_free(&k);
}

/* broken packets into the MP3, FLAC and Vorbis decoders: 300 of random bytes, a third behind a real packet's header
   (MP3: its 4 header bytes; FLAC: the frame header up to its CRC-8; Vorbis: the first byte, its mode), packets cut
   short, and a good packet given less room than its frames: never a count beyond the room, afterwards (a reset) good
   packets decode again */
static void test_broken_played(const char *dir, const char *name)
{
	static float buf[MP_ADEC_MAX_FRAMES * 2];
	static uint8_t junk[20000];
	char path[1200], err[160] = "";
	uint32_t seed = 20261203u;
	pkts k;
	mp_adec *d;
	int i, j, neg = 0, sane = 1, after = 0, room, base, cnt;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	if (pkts_load(path, &k, err, sizeof(err)) != 0 || k.n < 40) {
		check(0, "%s: broken-packet test: not read (%s)", name, err);
		pkts_free(&k);
		return;
	}
	d = mp_adec_open(k.codec, k.extra, k.extra_len, k.rate, k.channels);
	if (!d) {
		check(0, "%s: broken-packet test: not opened", name);
		pkts_free(&k);
		return;
	}
	for (i = 0; i < 20; i++)
		mp_adec_decode(d, k.data[i], k.len[i], buf, MP_ADEC_MAX_FRAMES);
	for (i = 0; i < 300; i++) {
		const int src = 10 + i % (k.n - 10);
		int len, n, hdr = 0;

		seed = seed * 1103515245u + 12345u;
		len = 1 + (int)((seed >> 8) % (i % 10 == 9 ? 20000u : 2000u));
		for (j = 0; j < len; j++) {
			seed = seed * 1103515245u + 12345u;
			junk[j] = (uint8_t)(seed >> 24);
		}
		if (i % 3 == 0) {
			/* a real packet's header, the rest junk */
			hdr = k.codec == MP_ACODEC_MP3 ? 4 : k.codec == MP_ACODEC_FLAC ? 16 : 1;
			if (hdr > k.len[src])
				hdr = k.len[src];
			memcpy(junk, k.data[src], (size_t)hdr);
			if (len < hdr)
				len = hdr;
		} else if (i % 3 == 1) {
			/* a real packet cut short, or with a byte changed */
			len = k.len[src] > 1 ? 1 + (int)(seed % (uint32_t)k.len[src]) : 1;
			memcpy(junk, k.data[src], (size_t)len);
			if (i % 2)
				junk[(seed >> 4) % (uint32_t)len] ^= (uint8_t)(1 + (seed >> 12) % 255);
		}
		room = i % 7 == 0 ? 1 + (int)(seed % 1500u) : MP_ADEC_MAX_FRAMES;
		n = mp_adec_decode(d, junk, len, buf, room);
		neg += n < 0;
		sane &= n <= room;
	}
	/* a good packet with too little room: refused, not written beyond it */
	buf[100 * 2] = 12345.0f;
	{
		const int n = mp_adec_decode(d, k.data[k.n / 2], k.len[k.n / 2], buf, 100);

		sane &= n <= 100 && buf[100 * 2] == 12345.0f;
	}
	/* then good packets again (MP3: up to 4 without their bit reservoir; Vorbis: the first without its overlap) */
	mp_adec_reset(d);
	base = k.n > 100 ? 40 : k.n / 3;
	cnt = k.n - base < 40 ? k.n - base : 40;
	for (i = base; i < base + cnt; i++)
		after += mp_adec_decode(d, k.data[i], k.len[i], buf, MP_ADEC_MAX_FRAMES) > 0;
	check(sane && after >= cnt - 5, "%-32s 300 broken packets (random, behind a real header, cut, changed; some with "
	      "little room): %d refused, none beyond its room; after a reset %d of %d good packets decode", name, neg, after,
	      cnt);
	mp_adec_close(d);
	pkts_free(&k);
}

/* what mp_adec_open must refuse of MP3 / FLAC / Vorbis, and the extradata forms it takes */
static void test_refusals_played(void)
{
	static const uint8_t si[34] = { 0x10, 0x00, 0x10, 0x00, 0, 0, 0, 0, 0, 0, 0x0A, 0xC4, 0x42, 0xF0, 0, 0, 0, 0 };
	uint8_t fl42[42], fl38[38], v[64];
	mp_adec *a[12];
	int i, refused_ok, taken_ok;

	memcpy(fl42, "fLaC\x80\x00\x00\x22", 8);
	memcpy(fl42 + 8, si, 34);
	memcpy(fl38, "\x80\x00\x00\x22", 4);
	memcpy(fl38 + 4, si, 34);
	memset(v, 0, sizeof(v));
	v[0] = 2;                                  /* (Xiph lacing of three "headers" that are not Vorbis') */
	v[1] = 30;
	v[2] = 7;
	a[0] = mp_adec_open(MP_ACODEC_MP3, NULL, 0, 96000, 2);      /* MPEG audio has no 96 kHz */
	a[1] = mp_adec_open(MP_ACODEC_FLAC, NULL, 0, 44100, 2);     /* no STREAMINFO */
	a[2] = mp_adec_open(MP_ACODEC_FLAC, si, 33, 44100, 2);      /* a STREAMINFO cut short */
	a[3] = mp_adec_open(MP_ACODEC_VORBIS, NULL, 0, 44100, 2);   /* no headers */
	a[4] = mp_adec_open(MP_ACODEC_VORBIS, v, sizeof(v), 44100, 2);
	a[5] = mp_adec_open(MP_ACODEC_VORBIS, v, 2, 44100, 2);
	a[6] = mp_adec_open(MP_ACODEC_MP3, NULL, 0, 44100, 2);      /* taken: stereo */
	a[7] = mp_adec_open(MP_ACODEC_MP3, NULL, 0, 22050, 1);      /* taken: MPEG-2 mono */
	a[8] = mp_adec_open(MP_ACODEC_FLAC, si, 34, 0, 0);          /* taken: the STREAMINFO alone (Ogg FLAC, MP4) */
	a[9] = mp_adec_open(MP_ACODEC_FLAC, fl42, 42, 0, 0);        /* taken: "fLaC" and the block (Matroska's whole) */
	a[10] = mp_adec_open(MP_ACODEC_FLAC, fl38, 38, 0, 0);       /* taken: the block with its header */
	a[11] = NULL;
	refused_ok = !a[0] && !a[1] && !a[2] && !a[3] && !a[4] && !a[5];
	taken_ok = a[6] && mp_adec_channels(a[6]) == 2 && a[7] && mp_adec_channels(a[7]) == 1 && mp_adec_rate(a[7]) == 22050;
	for (i = 8; i <= 10; i++)
		taken_ok = taken_ok && a[i] && mp_adec_rate(a[i]) == 44100 && mp_adec_channels(a[i]) == 2;
	check(refused_ok && taken_ok, "refused: MP3 at 96 kHz, FLAC without (or with a cut) STREAMINFO, Vorbis without its "
	      "three headers (or with others) - %s; taken: MP3 stereo / MPEG-2 mono, FLAC's STREAMINFO alone, with its block "
	      "header, behind \"fLaC\" (44100 Hz, stereo) - %s", refused_ok ? "yes" : "NOT ALL", taken_ok ? "yes" : "NOT ALL");
	for (i = 0; i < 11; i++)
		mp_adec_close(a[i]);
}

static void test_sound_file(const char *dir, const char *name, int kind, const char *refname)
{
	char path[1200], rpath[1200], err[160] = "";
	media info;
	decoded o;
	float *ref = NULL, *cmp = NULL;
	long rf = 0;
	int codec, nch = 0;
	unsigned char pos[8];
	mp_adec *d;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	snprintf(rpath, sizeof(rpath), "%s/%s", dir, refname ? refname : name);
	if (kind == K_UNPLAYABLE) {
		/* the track refused: the player chooses no sound track, the probe says why */
		mp_demux *dm = mp_demux_open(path, err, sizeof(err));
		mp_probe_info pi;
		const int best = dm ? mp_demux_best(dm, MP_TRACK_AUDIO) : -2, pr = mp_demux_probe(path, &pi);

		check(dm && best < 0 && pr == 0 && !pi.playable && pi.reason[0], "%-32s opened, its sound track refused "
		      "(best %d): \"%s\"", name, best, pr == 0 ? pi.reason : err);
		mp_demux_close(dm);
		return;
	}
	if (kind == K_MP3 || kind == K_FLAC || kind == K_VORBIS || kind == K_VORBIS_FF || kind == K_VORBIS_LV ||
	    kind == K_FLAC8192) {
		test_played_file(dir, name, kind);
		return;
	}
	d = decode_file(path, &o, &codec, &nch, err, sizeof(err));
	if (!d) {
		check(0, "%-32s not decoded: %s", name, err);
		return;
	}
	if (info_load(rpath, &info) != 0 || !(ref = ref_load(rpath, &info, &rf))) {
		check(0, "%-32s no reference (%s .ref / .info)", name, refname ? refname : name);
		goto out;
	}
	cmp = ref;
	if (info.channels > 2) {
		if (layout_positions(info.layout, info.channels, pos) != 0) {
			check(0, "%-32s layout %s unknown to the test", name, info.layout);
			goto out;
		}
		cmp = ref_downmix(ref, rf, info.channels, pos);
	}
	if (kind == K_PCM) {
		/* bit for bit (mono / stereo: the same arithmetic as ffmpeg's); 5.1: the down-mix's float rounding */
		double worst = 0;
		long i;

		for (i = 0; o.frames == rf && i < rf * o.ch; i++)
			if (fabs((double)o.pcm[i] - cmp[i]) > worst)
				worst = fabs((double)o.pcm[i] - cmp[i]);
		check(codec == MP_ACODEC_PCM && o.bad == 0 && o.frames == rf && o.rate == info.rate &&
		      o.ch == (info.channels > 2 ? 2 : info.channels) && (info.channels > 2 ? worst <= 2e-6 : worst == 0),
		      "%-32s PCM %d Hz %d ch -> %d ch: %ld frames (ffmpeg %ld), largest difference %.2e%s", name, o.rate,
		      info.channels, o.ch, o.frames, rf, worst, info.channels > 2 ? " (5.1 down-mixed: limit 2e-6)" :
		      " (bit-exact)");
	} else if (kind == K_OPUS) {
		long where = -1;
		double rms = 0, worst = o.frames >= rf ? lsb_diff(o.pcm, cmp, rf, o.ch, &rms, &where) : 1e9;

		check(codec == MP_ACODEC_OPUS && o.rate == 48000 && o.bad == 0 && o.frames >= rf && o.frames - rf <= 5760 &&
		      worst <= OPUS_MAX_LSB && o.ch == (info.channels > 2 ? 2 : info.channels),
		      "%-32s Opus %d ch -> %d ch: %ld frames (ffmpeg %ld), pre-skip %d dropped: max %.3f LSB (at %ld), RMS %.4f",
		      name, info.channels, o.ch, o.frames, rf, o.first_skipped, worst, where, rms);
	} else {
		const int crit = kind == K_AAC_PNS ? CRIT_ENERGY : CRIT_CONFORM;
		const int valid = o.ch == (info.channels > 2 ? 2 : info.channels) && o.frames > 3 * 8192 &&
		                  labs(o.frames - rf) <= 4096;
		const int lag = valid ? best_lag(o.pcm, o.frames, cmp, rf, o.ch, 4096) : 0;
		double maxerr = 0, rmserr = 0, band = 0, share = 1;
		const double snr = valid ? snr_db(o.pcm, o.frames, cmp, rf, o.ch, lag, 4096, 1.0, &maxerr, &rmserr) : -1e9;
		int ok;

		if (valid && crit == CRIT_ENERGY)
			energy_compare(o.pcm, cmp, o.ch, lag, o.frames, rf, info.rate, 1.0, &band, &share);
		ok = codec == MP_ACODEC_AAC && valid && o.bad == 0 && o.rate == info.rate &&
		     (crit == CRIT_CONFORM ? rmserr <= CONF_RMS && maxerr <= CONF_MAX : band <= BAND_DB && share >= SEG_SHARE);
		if (crit == CRIT_CONFORM)
			check(ok, "%-32s AAC %d Hz %d ch -> %d ch: %ld frames (ffmpeg %ld), lag %d: RMS error %.2e (limit %.2e), "
			      "max %.2e (limit %.2e), SNR %.1f dB", name, info.rate, info.channels, o.ch, o.frames, rf, lag, rmserr,
			      CONF_RMS, maxerr, CONF_MAX, snr);
		else
			check(ok, "%-32s AAC with PNS %d Hz %d ch: %ld frames (ffmpeg %ld), lag %d: bands within %.2f dB (limit "
			      "%.1f), segments within %.1f dB %.1f %% (limit %.0f %%), SNR %.1f dB (no common waveform)", name,
			      info.rate, info.channels, o.frames, rf, lag, band, BAND_DB, SEG_DB, 100 * share, 100 * SEG_SHARE, snr);
	}
out:
	if (cmp != ref)
		free(cmp);
	free(ref);
	free(o.pcm);
	mp_adec_close(d);
}

/* the file-level comparisons must catch a fault: PCM one sample off, Opus a gain of 1.001 */
static void sound_file_controls(const char *dir)
{
	char path[1200], err[160];
	media info;
	decoded o;
	float *ref;
	long rf, i, where;
	int codec, nch;
	mp_adec *d;
	double worst = 0, rms;

	snprintf(path, sizeof(path), "%s/snd_wav_s24_st48.wav", dir);
	d = decode_file(path, &o, &codec, &nch, err, sizeof(err));
	if (d && info_load(path, &info) == 0 && (ref = ref_load(path, &info, &rf))) {
		o.pcm[1000 * o.ch] = nextafterf(o.pcm[1000 * o.ch], 2.0f);   /* one sample, one float step */
		for (i = 0; i < rf * o.ch && o.frames == rf; i++)
			if (fabs((double)o.pcm[i] - ref[i]) > worst)
				worst = fabs((double)o.pcm[i] - ref[i]);
		check(worst > 0, "negative control: snd_wav_s24_st48.wav with one sample a float step off is not bit-exact "
		      "(%.2e)", worst);
		free(ref);
	} else
		check(0, "negative control: snd_wav_s24_st48.wav not decoded (%s)", err);
	if (d) {
		mp_adec_close(d);
		free(o.pcm);
	}
	snprintf(path, sizeof(path), "%s/snd_opus_ogg_128k_st48.opus", dir);
	d = decode_file(path, &o, &codec, &nch, err, sizeof(err));
	if (d && info_load(path, &info) == 0 && (ref = ref_load(path, &info, &rf))) {
		for (i = 0; i < o.frames * o.ch; i++)
			o.pcm[i] *= 1.001f;
		worst = o.frames >= rf ? lsb_diff(o.pcm, ref, rf, o.ch, &rms, &where) : 1e9;
		check(worst > OPUS_MAX_LSB, "negative control: snd_opus_ogg_128k_st48.opus with a gain of 1.001 differs by "
		      "%.1f LSB (must exceed %.1f)", worst, OPUS_MAX_LSB);
		free(ref);
	} else
		check(0, "negative control: snd_opus_ogg_128k_st48.opus not decoded (%s)", err);
	if (d) {
		mp_adec_close(d);
		free(o.pcm);
	}
}

int main(int argc, char **argv)
{
	static const char *opus[] = { "op_st128_20", "op_st256_10", "op_st64_60", "op_st48_40", "op_st96_20_loud",
	                              "op_mo24_20", "op_mo32_60", "op_mo64_10", "op_51_256_20" };
	static const char *aac[] = { "aac_st44_128.aac", "aac_st48_192.m4a", "aac_mo44_64.m4a", "aac_mo48_48.aac",
	                             "aac_51_48_384.m4a", "aac_51_44_320.aac", "aac_st48_160_pns.m4a", "he_st44_64.m4a",
	                             "he2_st48_32.m4a" };
	char p[1024];
	size_t i;

	if (argc != 2) {
		fprintf(stderr, "usage: test_adec <media folder>\n");
		return 2;
	}
	stub_log_quiet = 1;
	printf("Opus (TEE's Opus block over libopus 1.5.2; family 1 through libopus's multistream decoder) against "
	       "ffmpeg's libopus decode, 16-bit:\n");
	for (i = 0; i < sizeof(opus) / sizeof(*opus); i++) {
		snprintf(p, sizeof(p), "%s/%s.opus", argv[1], opus[i]);
		test_opus(p, 0);
	}
	printf("AAC (faad2 2.11.2) against ffmpeg's aac decoder (float); limits: conformance RMS %.2e / max %.2e, HE-AAC "
	       "SNR %.0f dB, bands %.1f dB, segments %.1f dB for %.0f %%:\n", CONF_RMS, CONF_MAX, HEAAC_SNR_DB, BAND_DB, SEG_DB,
	       100 * SEG_SHARE);
	for (i = 0; i < sizeof(aac) / sizeof(*aac); i++) {
		snprintf(p, sizeof(p), "%s/%s", argv[1], aac[i]);
		test_aac(p, 1.0);
	}
	printf("Seeks, configurations, broken input:\n");
	snprintf(p, sizeof(p), "%s/op_st128_20.opus", argv[1]);
	test_reset(p, MP_ACODEC_OPUS);
	snprintf(p, sizeof(p), "%s/op_51_256_20.opus", argv[1]);
	test_reset(p, MP_ACODEC_OPUS);
	snprintf(p, sizeof(p), "%s/aac_st48_192.m4a", argv[1]);
	test_reset(p, MP_ACODEC_AAC);
	snprintf(p, sizeof(p), "%s/aac_st44_128.aac", argv[1]);
	test_reset(p, MP_ACODEC_AAC);
	{
		char q[1024];

		snprintf(p, sizeof(p), "%s/aac_st48_192.m4a", argv[1]);
		snprintf(q, sizeof(q), "%s/aac_st44_128.aac", argv[1]);
		test_aac_paths(p, q);
		snprintf(p, sizeof(p), "%s/op_st64_60.opus", argv[1]);
		snprintf(q, sizeof(q), "%s/aac_51_44_320.aac", argv[1]);
		test_broken(p, q);
	}
	test_refusals();
	downmix_table();
	printf("PCM (V0.0.2) in every format against the conversion written out:\n");
	test_pcm_formats();
	printf("The sound files of tools/media/mkaudio.sh through the demuxer (V0.0.2): PCM bit-exact to ffmpeg's float "
	       "conversion, Opus within %.0f LSB of ffmpeg's libopus decode, AAC by the criteria above:\n", OPUS_MAX_LSB);
	for (i = 0; i < sizeof(snd_files) / sizeof(*snd_files); i++)
		test_sound_file(argv[1], snd_files[i].name, snd_files[i].kind, snd_ref_of(snd_files[i].name));
	printf("MP3 / FLAC / Vorbis (leaf 2.5): seeks, broken packets, refusals:\n");
	{
		static const char *rs[] = { "snd_mp3_vbr_v2_st44.mp3", "snd_mp3_032k_mono22.mp3", "snd_mp2_192k_st48.mp2",
		                            "snd_flac_16_st48_seek.flac", "snd_flac_16_51_48.flac", "snd_vorbis_ogg_128k_st48.ogg",
		                            "snd_vorbis_ogg_51_48.ogg", "snd_vorbis_webm_128k_st44.webm" };
		static const char *bk[] = { "snd_mp3_vbr_v2_st44.mp3", "snd_mp3_032k_mono22.mp3", "snd_mp2_192k_st48.mp2",
		                            "snd_flac_24_st96.flac", "snd_flac_16_51_48.flac", "snd_vorbis_ogg_064k_st44.ogg",
		                            "snd_vorbis_ogg_51_48.ogg" };

		for (i = 0; i < sizeof(rs) / sizeof(*rs); i++)
			test_reset_played(argv[1], rs[i]);
		for (i = 0; i < sizeof(bk) / sizeof(*bk); i++)
			test_broken_played(argv[1], bk[i]);
		test_refusals_played();
	}
	printf("Negative controls (planted faults the comparisons must catch):\n");
	sound_file_controls(argv[1]);
	check(!played_compare(argv[1], "snd_mp3_vbr_v2_st44.mp3", K_MP3, -1.0, 1), "negative control: "
	      "snd_mp3_vbr_v2_st44.mp3 one frame early (a frame of LAME's delay too many dropped) fails");
	check(!played_compare(argv[1], "snd_mp3_vbr_v2_st44.mp3", K_MP3, 1.001, 1), "negative control: "
	      "snd_mp3_vbr_v2_st44.mp3 with a gain of 1.001 fails the conformance criterion");
	check(!played_compare(argv[1], "snd_flac_24_st48_seek.flac", K_FLAC, 1.0000002, 1), "negative control: "
	      "snd_flac_24_st48_seek.flac with a gain of 1.0000002 (a float step or two) is not bit-exact");
	check(!played_compare(argv[1], "snd_vorbis_ogg_128k_st48.ogg", K_VORBIS, 1.001, 1), "negative control: "
	      "snd_vorbis_ogg_128k_st48.ogg with a gain of 1.001 fails the SNR limit");
	check(!played_compare(argv[1], "snd_vorbis_ogg_128k_st48.ogg", K_VORBIS, -1.0, 1), "negative control: "
	      "snd_vorbis_ogg_128k_st48.ogg one frame early fails");
	snprintf(p, sizeof(p), "%s/op_st128_20.opus", argv[1]);
	test_opus(p, 1);
	snprintf(p, sizeof(p), "%s/aac_st48_192.m4a", argv[1]);
	test_aac(p, 1.001);
	snprintf(p, sizeof(p), "%s/he_st44_64.m4a", argv[1]);
	test_aac(p, 1.01);
	snprintf(p, sizeof(p), "%s/aac_st48_160_pns.m4a", argv[1]);
	test_aac(p, 1.25);
	snprintf(p, sizeof(p), "%s/he2_st48_32.m4a", argv[1]);
	test_aac(p, 1.25);
	test_aac(p, -1.0);
	if (failures) {
		printf("ADEC FAILED (%d checks)\n", failures);
		return 1;
	}
	printf("ADEC OK\n");
	return 0;
}
