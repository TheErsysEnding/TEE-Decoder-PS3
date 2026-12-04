/* vorbisenc.c - mkaudio.sh's Ogg Vorbis encoder: libvorbis (the reference encoder, as oggenc and most Vorbis files
   in the wild use it; Homebrew's libvorbisenc / libogg, never downloaded) with its comments, deterministic (a fixed
   serial number, no time in the stream).
   Usage: vorbisenc RATE CHANNELS KBPS IN.f32 OUT.ogg [KEY=VALUE ...]
     IN.f32: raw float32 little-endian, interleaved (ffmpeg -f f32le); channels in Vorbis order (1 - 8).
     KBPS > 0: average bit rate (libvorbis' managed ABR); when libvorbis has no mode for that rate at that sample rate
     and channel count, the VBR quality that comes closest (said on stderr). KBPS < 0: VBR quality -KBPS / 10.
   Exit 0, else 1 with the reason on stderr. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vorbis/vorbisenc.h>

#define CHUNK 1024

static int write_page(FILE *f, const ogg_page *pg)
{
	return fwrite(pg->header, 1, (size_t)pg->header_len, f) == (size_t)pg->header_len &&
	       fwrite(pg->body, 1, (size_t)pg->body_len, f) == (size_t)pg->body_len ? 0 : -1;
}

/* the quality whose nominal rate comes closest to kbps (libvorbis' own table of the mode) */
static int init_closest(vorbis_info *vi, int ch, long rate, int kbps)
{
	float best_q = 0.4f, best_d = 1e9f;

	for (int qi = -1; qi <= 10; qi++) {
		vorbis_info t;
		float d;

		vorbis_info_init(&t);
		if (vorbis_encode_init_vbr(&t, ch, rate, qi / 10.0f) == 0) {
			d = (float)t.bitrate_nominal / 1000.0f - (float)kbps;
			if (d < 0)
				d = -d;
			if (d < best_d) {
				best_d = d;
				best_q = qi / 10.0f;
			}
		}
		vorbis_info_clear(&t);
	}
	fprintf(stderr, "vorbisenc: no ABR mode for %d kbit/s at %ld Hz, %d ch: VBR quality %.1f\n", kbps, rate, ch,
	        (double)best_q);
	vorbis_info_clear(vi);                  /* (the refused ABR set-up left it half made) */
	vorbis_info_init(vi);
	return vorbis_encode_init_vbr(vi, ch, rate, best_q);
}

int main(int argc, char **argv)
{
	vorbis_info vi;
	vorbis_comment vc;
	vorbis_dsp_state vd;
	vorbis_block vb;
	ogg_stream_state os;
	ogg_page pg;
	ogg_packet hd, hc, hs, op;
	FILE *in, *out;
	long rate;
	int ch, kbps, eos = 0;
	float buf[CHUNK * 8];

	if (argc < 6) {
		fprintf(stderr, "usage: vorbisenc RATE CHANNELS KBPS IN.f32 OUT.ogg [KEY=VALUE ...]\n");
		return 1;
	}
	rate = atol(argv[1]);
	ch = atoi(argv[2]);
	kbps = atoi(argv[3]);
	if (ch < 1 || ch > 8 || rate < 8000 || rate > 192000) {
		fprintf(stderr, "vorbisenc: %d channels at %ld Hz?\n", ch, rate);
		return 1;
	}
	in = fopen(argv[4], "rb");
	out = fopen(argv[5], "wb");
	if (!in || !out) {
		fprintf(stderr, "vorbisenc: cannot open %s or %s\n", argv[4], argv[5]);
		return 1;
	}
	vorbis_info_init(&vi);
	if (kbps > 0 ? vorbis_encode_init(&vi, ch, rate, -1, kbps * 1000L, -1) != 0 && init_closest(&vi, ch, rate, kbps) != 0 :
	    vorbis_encode_init_vbr(&vi, ch, rate, -kbps / 10.0f) != 0) {
		fprintf(stderr, "vorbisenc: libvorbis refused %ld Hz, %d ch, %d\n", rate, ch, kbps);
		return 1;
	}
	vorbis_comment_init(&vc);
	for (int i = 6; i < argc; i++) {
		char *eq = strchr(argv[i], '=');

		if (!eq) {
			fprintf(stderr, "vorbisenc: comment %s without '='\n", argv[i]);
			return 1;
		}
		*eq = 0;
		vorbis_comment_add_tag(&vc, argv[i], eq + 1);
	}
	vorbis_analysis_init(&vd, &vi);
	vorbis_block_init(&vd, &vb);
	ogg_stream_init(&os, 0x54454556);       /* (fixed: the same file every run) */
	vorbis_analysis_headerout(&vd, &vc, &hd, &hc, &hs);
	ogg_stream_packetin(&os, &hd);
	ogg_stream_packetin(&os, &hc);
	ogg_stream_packetin(&os, &hs);
	while (ogg_stream_flush(&os, &pg))      /* (the headers on pages of their own, as the spec wants) */
		if (write_page(out, &pg) < 0)
			return 1;
	while (!eos) {
		const size_t got = fread(buf, sizeof(float) * (size_t)ch, CHUNK, in);

		if (got == 0) {
			vorbis_analysis_wrote(&vd, 0);
		} else {
			float **a = vorbis_analysis_buffer(&vd, (int)got);

			for (size_t i = 0; i < got; i++)
				for (int c = 0; c < ch; c++) {
					const unsigned char *b = (const unsigned char *)&buf[i * (size_t)ch + (size_t)c];
					union { unsigned int u; float f; } v;   /* (little-endian bytes: this Mac's order) */

					v.u = (unsigned int)b[0] | (unsigned int)b[1] << 8 | (unsigned int)b[2] << 16 |
					      (unsigned int)b[3] << 24;
					a[c][i] = v.f;
				}
			vorbis_analysis_wrote(&vd, (int)got);
		}
		while (vorbis_analysis_blockout(&vd, &vb) == 1) {
			vorbis_analysis(&vb, NULL);
			vorbis_bitrate_addblock(&vb);
			while (vorbis_bitrate_flushpacket(&vd, &op)) {
				ogg_stream_packetin(&os, &op);
				while (!eos && ogg_stream_pageout(&os, &pg)) {
					if (write_page(out, &pg) < 0)
						return 1;
					eos = ogg_page_eos(&pg);
				}
			}
		}
	}
	fprintf(stderr, "vorbisenc: %ld Hz %d ch, nominal %ld bit/s, block sizes %d / %d\n", rate, ch, vi.bitrate_nominal,
	        (int)vorbis_info_blocksize(&vi, 0), (int)vorbis_info_blocksize(&vi, 1));
	ogg_stream_clear(&os);
	vorbis_block_clear(&vb);
	vorbis_dsp_clear(&vd);
	vorbis_comment_clear(&vc);
	vorbis_info_clear(&vi);
	fclose(in);
	return fclose(out) == 0 ? 0 : 1;
}
