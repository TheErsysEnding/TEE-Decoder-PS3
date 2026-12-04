/* media.h - the sound tests' readers of their media (mkmedia.sh): Ogg Opus, ADTS, MP4 (one AAC track), the raw
   references and their .info lines. Plain C, byte by byte (no host byte order assumed). */
#ifndef MEDIA_H
#define MEDIA_H
#include <stdint.h>

typedef struct {
	int codec;                           /* MP_ACODEC_OPUS / MP_ACODEC_AAC */
	uint8_t *data;                       /* the whole file */
	long size;
	const uint8_t *extra;                /* OpusHead / AudioSpecificConfig, NULL for ADTS */
	int extra_len;
	int adts;                            /* 1: the packets are ADTS frames */
	int n;                               /* packets */
	const uint8_t **pkt;
	int *len;
	int rate, channels;                  /* from the .info (the reference's) */
	char layout[32];
	int ref_s16;                         /* the reference is s16 (else f32) */
} media;

int  media_load(const char *path, media *m);     /* 0 on success; also reads <base>.info */
int  info_load(const char *path, media *m);      /* only <base>.info (rate, channels, layout, format): 0, -1 */
void media_free(media *m);
/* the reference <base>.ref as float (s16 / 32768): frames x channels, interleaved; NULL if missing */
float *ref_load(const char *path, const media *m, long *frames);
uint8_t *file_load(const char *path, long *size);

#endif
