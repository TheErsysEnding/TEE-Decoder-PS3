/* dump_sounds.c - the UI's nav gate (leaf 1.7): writes the UI sounds compiled into the player (mp_sounds[] of
   assets/gen/mp_sounds.c) as raw 16-bit little-endian stereo files <dir>/<name>.s16, the references the gate finds in
   what the simulator played (MP_SIM_WAV). */
#include <stdio.h>

#include "mp_assets.h"

int main(int argc, char **argv)
{
	int i, k;

	if (argc != 2) {
		fprintf(stderr, "usage: dump_sounds <dir>\n");
		return 2;
	}
	for (i = 0; i < MP_SND_COUNT; i++) {
		const mp_sound_data *s = &mp_sounds[i];
		char path[1024];
		FILE *f;

		snprintf(path, sizeof(path), "%s/%s.s16", argv[1], s->name);
		if (!(f = fopen(path, "wb"))) {
			perror(path);
			return 1;
		}
		for (k = 0; k < 2 * s->frames; k++) {
			const unsigned v = (unsigned)(uint16_t)s->pcm[k];

			fputc((int)(v & 255u), f);
			fputc((int)(v >> 8), f);
		}
		fclose(f);
		printf("%s %d\n", s->name, s->frames);
	}
	return 0;
}
