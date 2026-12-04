/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_sei.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - PPU side: SEI messages (7.3.5 sei_message, D.2.1 sei_payload). Version 1 uses the decoded picture hash
 * (payloadType 132 in a suffix SEI NAL unit, D.2.19 / D.3.19) to check each decoded picture; every other message is
 * skipped by its payloadSize. */
#ifndef HEVC_SEI_H
#define HEVC_SEI_H

#include "hevc.h"
#include "hevc_bits.h"

enum { HEVC_HASH_MD5 = 0, HEVC_HASH_CRC = 1, HEVC_HASH_CHECKSUM = 2 };

typedef struct {
	int count;                               /* decoded picture hash messages seen for the picture */
	int type;                                /* hash_type of the last one */
	int ncomp;                               /* colour components hashed: 1 (monochrome) or 3 */
	uint8_t md5[3][16];                      /* picture_md5 */
	uint32_t value[3];                       /* picture_crc (16 bits) or picture_checksum */
} hevc_pic_hash;

/* sei_rbsp() after the NAL unit header. suffix: SUFFIX_SEI_NUT (the decoded picture hash is a suffix message);
   chroma_format_idc of the active SPS (number of hashed components). A decoded picture hash adds to *hash.
   HEVC_E_BITSTREAM for a malformed SEI RBSP (the caller may ignore it: SEI messages do not change decoding). */
int hevc_sei_parse(hevc_br *b, int suffix, int chroma_format_idc, hevc_pic_hash *hash, hevc_err *err);

/* D.3.19: compute the hash of type h->type over the decoded picture (pic_w x pic_h luma samples, not cropped;
   4:2:0 chroma) and compare. Returns 0 when equal, else 1 + the first differing component. */
int hevc_pic_hash_check(const hevc_pic_hash *h, const hevc_pic *pic);

/* the MD5 of one plane as D.3.19 arranges it (8-bit samples, row by row) */
void hevc_plane_md5(const uint8_t *p, int stride, int w, int h, uint8_t digest[16]);

#endif
