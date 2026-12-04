/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_sei.c; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - PPU side: SEI messages, decoded picture hash (D.2.19, D.3.19) */
#include "hevc_sei.h"

#include <string.h>

#include "md5.h"

/* sei_message() (7.3.5): payloadType and payloadSize as sums of bytes, the last byte < 0xFF */
static int sei_varlen(hevc_br *b, uint32_t *v)
{
	uint32_t sum = 0, byte;

	do {
		if (hevc_br_left(b) < 8)
			return -1;
		byte = hevc_br_u(b, 8);
		sum += byte;
		if (sum > 0x7FFFFFFF)
			return -1;
	} while (byte == 0xFF);
	*v = sum;
	return 0;
}

int hevc_sei_parse(hevc_br *b, int suffix, int chroma_format_idc, hevc_pic_hash *hash, hevc_err *err)
{
	do {
		uint32_t type, size;
		size_t end;

		if (sei_varlen(b, &type) || sei_varlen(b, &size))
			return hevc_fail(err, HEVC_E_BITSTREAM, "SEI: truncated message header");
		if ((uint64_t)size * 8 > hevc_br_left(b))
			return hevc_fail(err, HEVC_E_BITSTREAM, "SEI: payload of %u bytes beyond the NAL unit", size);
		end = b->pos + (size_t)size * 8;
		if (suffix && type == 132) {
			/* decoded_picture_hash( payloadSize ) (D.2.19) */
			const int ncomp = chroma_format_idc == 0 ? 1 : 3;
			const uint32_t ht = hevc_br_u(b, 8);
			const size_t need = 8 + (size_t)ncomp * (ht == HEVC_HASH_MD5 ? 128 : ht == HEVC_HASH_CRC ? 16 : 32);

			if (ht <= HEVC_HASH_CHECKSUM && (size_t)size * 8 >= need) {
				hash->type = (int)ht;
				hash->ncomp = ncomp;
				for (int c = 0; c < ncomp; c++) {
					if (ht == HEVC_HASH_MD5)
						for (int i = 0; i < 16; i++)
							hash->md5[c][i] = (uint8_t)hevc_br_u(b, 8);
					else
						hash->value[c] = hevc_br_u(b, ht == HEVC_HASH_CRC ? 16 : 32);
				}
				hash->count++;
			} else if (ht <= HEVC_HASH_CHECKSUM)
				return hevc_fail(err, HEVC_E_BITSTREAM, "SEI: decoded picture hash of %u bytes", size);
			/* hash_type > 2 is reserved: ignored */
		}
		b->pos = end;                        /* skip the payload (and any payload extension) */
	} while (hevc_br_more_rbsp_data(b));
	return hevc_br_trailing_bits(b, err, "SEI");
}

void hevc_plane_md5(const uint8_t *p, int stride, int w, int h, uint8_t digest[16])
{
	hevc_md5 m;

	hevc_md5_init(&m);
	for (int y = 0; y < h; y++)
		hevc_md5_update(&m, p + (size_t)y * stride, (size_t)w);
	hevc_md5_final(&m, digest);
}

/* D.3.19 CRC: the bits of pictureData MSB first through crc = ((crc << 1) + bit) ^ (msb * 0x1021), then 16 zero
   bits (the two zero bytes appended to pictureData) */
static uint32_t plane_crc(const uint8_t *p, int stride, int w, int h)
{
	uint32_t crc = 0xFFFF;

	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			const unsigned v = p[(size_t)y * stride + x];

			for (int bit = 0; bit < 8; bit++) {
				const uint32_t msb = (crc >> 15) & 1;

				crc = (((crc << 1) + ((v >> (7 - bit)) & 1)) & 0xFFFF) ^ (msb * 0x1021);
			}
		}
	for (int bit = 0; bit < 16; bit++) {
		const uint32_t msb = (crc >> 15) & 1;

		crc = ((crc << 1) & 0xFFFF) ^ (msb * 0x1021);
	}
	return crc;
}

/* D.3.19 checksum: sum of ( sample ^ xorMask ), xorMask = ( x & 0xFF ) ^ ( y & 0xFF ) ^ ( x >> 8 ) ^ ( y >> 8 ) */
static uint32_t plane_checksum(const uint8_t *p, int stride, int w, int h)
{
	uint32_t sum = 0;

	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			const uint32_t mask = (uint32_t)((x & 0xFF) ^ (y & 0xFF) ^ (x >> 8) ^ (y >> 8));

			sum += (p[(size_t)y * stride + x] & 0xFFu) ^ mask;
		}
	return sum;
}

int hevc_pic_hash_check(const hevc_pic_hash *h, const hevc_pic *pic)
{
	for (int c = 0; c < h->ncomp; c++) {
		/* compWidth / compHeight: pic_width_in_luma_samples / SubWidthC (4:2:0) */
		const int w = c ? pic->w / 2 : pic->w, ht = c ? pic->h / 2 : pic->h;

		if (h->type == HEVC_HASH_MD5) {
			uint8_t d[16];

			hevc_plane_md5(pic->plane[c], pic->stride[c], w, ht, d);
			if (memcmp(d, h->md5[c], 16))
				return 1 + c;
		} else if (h->type == HEVC_HASH_CRC) {
			if (plane_crc(pic->plane[c], pic->stride[c], w, ht) != h->value[c])
				return 1 + c;
		} else if (plane_checksum(pic->plane[c], pic->stride[c], w, ht) != h->value[c])
			return 1 + c;
	}
	return 0;
}
