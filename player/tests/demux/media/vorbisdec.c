/* vorbisdec.c - mkaudio.sh's Vorbis reference decoder: libvorbis (the reference implementation, through vorbisfile;
   Homebrew's, never downloaded) decodes an Ogg Vorbis file to raw float32 little-endian, interleaved, its trimming
   the stream's granule positions (as ffmpeg's), the channels in ffmpeg's order (Vorbis I 4.3.9's orders for 3, 5 - 8
   channels taken to WAVE's: ffmpeg's ff_vorbis_channel_layout_offsets) - beside ffmpeg's own decode (<name>.ref) the
   second oracle of player/tests/audio/test_adec.c: ffmpeg's native Vorbis decoder does not decode streams of ffmpeg's
   native Vorbis encoder the way libvorbis does.
   Usage: vorbisdec IN.ogg OUT.f32. Exit 0, else 1 with the reason on stderr. */
#include <stdio.h>
#include <string.h>
#include <vorbis/vorbisfile.h>

/* output channel i of ffmpeg's order is Vorbis channel off[ch - 1][i] */
static const int off[8][8] = {
	{ 0 }, { 0, 1 }, { 0, 2, 1 }, { 0, 1, 2, 3 }, { 0, 2, 1, 3, 4 }, { 0, 2, 1, 5, 3, 4 }, { 0, 2, 1, 6, 5, 3, 4 },
	{ 0, 2, 1, 7, 5, 6, 3, 4 },
};

int main(int argc, char **argv)
{
	OggVorbis_File vf;
	FILE *out;
	int sec, ch = 0;

	if (argc != 3) {
		fprintf(stderr, "usage: vorbisdec IN.ogg OUT.f32\n");
		return 1;
	}
	if (ov_fopen(argv[1], &vf) != 0) {
		fprintf(stderr, "vorbisdec: %s: not Ogg Vorbis\n", argv[1]);
		return 1;
	}
	out = fopen(argv[2], "wb");
	if (!out) {
		fprintf(stderr, "vorbisdec: cannot write %s\n", argv[2]);
		return 1;
	}
	for (;;) {
		float **pcm;
		const long n = ov_read_float(&vf, &pcm, 4096, &sec);
		const vorbis_info *vi = ov_info(&vf, -1);

		if (n == OV_HOLE)
			continue;
		if (n < 0) {
			fprintf(stderr, "vorbisdec: %s: decode error %ld\n", argv[1], n);
			return 1;
		}
		if (n == 0)
			break;
		if (!vi || vi->channels < 1 || vi->channels > 8 || (ch && vi->channels != ch)) {
			fprintf(stderr, "vorbisdec: %s: %d channels\n", argv[1], vi ? vi->channels : 0);
			return 1;
		}
		ch = vi->channels;
		for (long i = 0; i < n; i++)
			for (int c = 0; c < ch; c++) {
				const float v = pcm[off[ch - 1][c]][i];
				unsigned char b[4];
				unsigned int u;

				memcpy(&u, &v, 4);
				b[0] = (unsigned char)u;           /* (little-endian, whatever the host's order) */
				b[1] = (unsigned char)(u >> 8);
				b[2] = (unsigned char)(u >> 16);
				b[3] = (unsigned char)(u >> 24);
				if (fwrite(b, 1, 4, out) != 4)
					return 1;
			}
	}
	ov_clear(&vf);
	return fclose(out) == 0 ? 0 : 1;
}
