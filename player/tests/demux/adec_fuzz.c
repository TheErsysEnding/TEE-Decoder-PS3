/* adec_fuzz.c - fuzz_demux.mjs's decoder stage (leaf 2.5 G5): a broken file read by the demuxer as the player reads it
   and every packet of its sound track decoded by mp_adec (src/audio/adec.c with minimp3, dr_flac and stb_vorbis built
   with AddressSanitizer and UndefinedBehaviorSanitizer by build.sh adec) - never a crash, a hang, a memory error or a
   count beyond the room the call gave.
     adec_fuzz FILE
   The file is broken by plat_file.c on reading (DMX_FUZZ, as for dmx_dump fuzz). Reads every packet (at most 20000) of
   the sound track the player takes (mp_demux_best), each decoded with the whole room (MP_ADEC_MAX_FRAMES), every
   13th with a room of 64 frames; then a seek to the middle, mp_adec_reset and 60 more packets; the output buffer's
   guard words checked after every call. Prints "adec open=<0|1> codec=<n> packets=<n> frames=<n> refused=<n>
   bad=0" and exits 0; a count beyond the room or a guard word changed: "bad=<n>", exit 3. DMX_PLANT=adec plants an
   overflow into a decoded buffer (the negative control: ASan must catch it). */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mp_demux.h"
#include "mp_audio.h"

#define GUARD 64                            /* floats behind the room */
#define GUARD_V 1234.5f

static float out[(MP_ADEC_MAX_FRAMES * 2 + GUARD) * 1];
static int bad;
static int64_t frames;

static void decode(mp_adec *a, const mp_packet *p, int room)
{
	const int ch = mp_adec_channels(a);
	int n, i;

	for (i = 0; i < GUARD; i++)
		out[room * ch + i] = GUARD_V;
	n = mp_adec_decode(a, p->data, p->size, out, room);
	if (n > room)
		bad++;
	for (i = 0; i < GUARD; i++)
		if (out[room * ch + i] != GUARD_V)
			bad++;
	if (n > 0) {
		volatile float s = 0;

		for (i = 0; i < n * ch; i += 61)
			s += out[i];
		(void)s;
		frames += n;
	}
}

int main(int argc, char **argv)
{
	char err[160];
	mp_demux *d;
	mp_adec *a = NULL;
	mp_packet p;
	int t = -1, n = 0, refused = 0, codec = 0;

	if (argc != 2) {
		fprintf(stderr, "usage: adec_fuzz FILE\n");
		return 2;
	}
	if (getenv("DMX_PLANT") && !strcmp(getenv("DMX_PLANT"), "adec")) {
		float *x = malloc(16 * sizeof(float));

		x[16 + (getenv("DMX_PLANT_X") != NULL)] = 1.0f;   /* (a heap overflow ASan must report) */
		free(x);
	}
	d = mp_demux_open(argv[1], err, sizeof(err));
	if (d) {
		t = mp_demux_best(d, MP_TRACK_AUDIO);
		for (int i = 0; i < mp_demux_ntracks(d); i++)
			mp_demux_enable(d, i, i == t);
		if (t >= 0) {
			const mp_track *tr = mp_demux_track(d, t);

			codec = tr->codec;
			a = mp_adec_open(tr->codec, tr->extradata, tr->extradata_len, tr->sample_rate, tr->channels);
			refused = a == NULL;
		}
		if (a) {
			int64_t dur = mp_demux_duration_us(d);

			while (n < 20000 && mp_demux_read(d, &p) == 1) {
				if (p.track == t)
					decode(a, &p, n % 13 == 12 ? 64 : MP_ADEC_MAX_FRAMES);
				n++;
			}
			if (mp_demux_seek(d, dur > 0 ? dur / 2 : 2000000) == 0) {
				mp_adec_reset(a);
				for (int k = 0; k < 60 && mp_demux_read(d, &p) == 1; k++)
					if (p.track == t)
						decode(a, &p, MP_ADEC_MAX_FRAMES);
			}
			mp_adec_close(a);
		}
		mp_demux_close(d);
	}
	printf("adec open=%d codec=%d packets=%d frames=%" PRId64 " refused=%d bad=%d\n", d != NULL, codec, n, frames,
	       refused, bad);
	return bad ? 3 : 0;
}
