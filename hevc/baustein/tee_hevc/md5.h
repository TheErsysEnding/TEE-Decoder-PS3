/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/md5.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - MD5 message digest (RFC 1321), written from the RFC for the decoded picture hash SEI (D.3.19) and the
 * test driver's per-picture checksums. Byte oriented: the same results on little- and big-endian machines (PPU). */
#ifndef HEVC_MD5_H
#define HEVC_MD5_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
	uint32_t state[4];                       /* A, B, C, D */
	uint64_t bytes;                          /* message length so far */
	uint8_t block[64];                       /* partial block */
} hevc_md5;

void hevc_md5_init(hevc_md5 *m);
void hevc_md5_update(hevc_md5 *m, const void *data, size_t size);
void hevc_md5_final(hevc_md5 *m, uint8_t digest[16]);

#endif
