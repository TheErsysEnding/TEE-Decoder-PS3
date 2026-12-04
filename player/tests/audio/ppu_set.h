/* ppu_set.h - the streams the RPCS3 test program decodes on the PPU (their first packets, embedded by
   embed_media.c) and ppu_compare.c compares with the Mac's decode of the same packets */
#ifndef PPU_SET_H
#define PPU_SET_H
static const struct {
	const char *file;                    /* in the media folder (mkmedia.sh) */
	const char *name;                    /* the C name and the PPU's output file <name>.f32 */
	int packets;
} ppu_set[] = {
	{ "op_st128_20.opus", "op_st128", 100 },        /* Opus stereo (CELT), TEE's block */
	{ "op_mo24_20.opus", "op_mo24", 100 },          /* Opus mono (SILK) */
	{ "op_51_256_20.opus", "op_51", 50 },           /* Opus 5.1: multistream + down-mix */
	{ "aac_st44_128.aac", "aac_st44", 90 },         /* AAC LC, ADTS */
	{ "aac_51_48_384.m4a", "aac_51", 50 },          /* AAC LC 5.1, AudioSpecificConfig + down-mix */
	{ "he_st44_64.m4a", "he_st44", 40 },            /* HE-AAC (SBR) */
	{ "he2_st48_32.m4a", "he2_st48", 40 },          /* HE-AAC v2 (parametric stereo) */
};
#define PPU_SET_N ((int)(sizeof(ppu_set) / sizeof(ppu_set[0])))
#endif
