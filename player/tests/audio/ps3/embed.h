/* embed.h - the streams embedded in the RPCS3 test program (made by ../embed_media.c) */
#ifndef EMBED_H
#define EMBED_H
typedef struct {
	const char *name;
	int codec;                           /* MP_ACODEC_* */
	const unsigned char *extra;          /* OpusHead / AudioSpecificConfig (extra_len 0 for ADTS) */
	int extra_len;
	int adts;
	const unsigned char *data;           /* the packets, one after the other */
	const int *lens;
	int n;
	int rate, channels;                  /* what the container says */
} emb_stream;
extern const emb_stream emb_streams[];
extern const int emb_nstreams;
#endif
