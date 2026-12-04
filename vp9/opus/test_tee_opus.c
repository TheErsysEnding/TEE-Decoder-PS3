/* test_tee_opus.c : the building block tee_opus on this machine - an "OPK2" packet file (tools/ogg_to_opk.py --head)
   decoded to stereo float (native byte order) in out.f32, then a seek, a lost packet and bad input tried.
   Usage: test_tee_opus in.opk2 out.f32 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tee_opus.h"

static uint32_t be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

int main(int argc, char **argv)
{
	static float pcm[TOPUS_MAX_FRAMES * 2], pcm2[TOPUS_MAX_FRAMES * 2];
	uint8_t *data;
	const uint8_t *head, *p, *end, **pk;
	uint32_t head_len, count, k, *len;
	long size, total = 0, frames_in_packets = 0, *start;
	float *all;
	char err[200];
	topus *d;
	FILE *f;
	int n, bad = 0;

	if (argc != 3)
		return 2;
	f = fopen(argv[1], "rb");
	if (!f)
		return 2;
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	fseek(f, 0, SEEK_SET);
	data = malloc((size_t)size);
	if (fread(data, 1, (size_t)size, f) != (size_t)size || memcmp(data, "OPK2", 4))
		return 2;
	fclose(f);
	head_len = be32(data + 4);
	head = data + 8;
	count = be32(head + head_len);
	p = head + head_len + 4;
	end = data + size;
	pk = malloc(count * sizeof(*pk));
	len = malloc(count * sizeof(*len));
	start = malloc((count + 1) * sizeof(*start));
	for (k = 0; k < count && p + 4 <= end; k++) {
		len[k] = be32(p);
		pk[k] = p + 4;
		p += 4 + len[k];
	}
	d = topus_open(head, head_len, err, sizeof(err));
	if (!d) {
		printf("topus_open: %s\n", err);
		return 1;
	}
	for (k = 0; k < count; k++)
		total += topus_packet_frames(pk[k], len[k]);
	all = malloc((size_t)total * 2 * sizeof(float));
	total = 0;
	for (k = 0; k < count; k++) {
		start[k] = total;
		frames_in_packets += topus_packet_frames(pk[k], len[k]);
		n = topus_decode(d, pk[k], len[k], pcm);
		if (n < 0) {
			printf("packet %u: not decoded\n", (unsigned)k);
			return 1;
		}
		memcpy(all + 2 * total, pcm, (size_t)n * 2 * sizeof(float));
		total += n;
	}
	start[count] = total;
	f = fopen(argv[2], "wb");
	fwrite(all, sizeof(float), (size_t)total * 2, f);
	fclose(f);
	printf("%u packets, %d channel(s), pre-skip %d: %ld frames out (the packets hold %ld = out + pre-skip: %s)\n", (unsigned)count,
	       topus_channels(d), topus_preskip(d), total, frames_in_packets, frames_in_packets == total + topus_preskip(d) ? "yes" : "NO");
	bad |= frames_in_packets != total + topus_preskip(d);

	/* a seek to the middle: decode from 80 ms before, the run-in dropped - the same samples as the first time */
	if (count > 400) {
		const uint32_t target = count / 2;
		uint32_t from = target;
		long run_in = 0, got = 0;
		double worst[3] = { 0, 0, 0 };  /* in the first 5 packets after the seek, the next 20, the 25 after those */

		while (from > 0 && run_in < TOPUS_SEEK_PREROLL) {
			from--;
			run_in += topus_packet_frames(pk[from], len[from]);
		}
		topus_reset(d, (int)run_in);
		for (k = from; k < target + 50; k++) {
			n = topus_decode(d, pk[k], len[k], pcm2);
			if (k < target) {
				bad |= n != 0;
				continue;
			}
			for (int i = 0; i < 2 * n; i++) {
				const double e = (double)pcm2[i] - all[2 * start[k] + i];
				const int w = k - target < 5 ? 0 : k - target < 25 ? 1 : 2;

				if (e > worst[w] || -e > worst[w])
					worst[w] = e < 0 ? -e : e;
			}
			bad |= n != (int)(start[k + 1] - start[k]);
			got += n;
		}
		/* (the decoder converges, it does not become bit-equal at once: RFC 7845 asks for these 80 ms and no more) */
		printf("seek to packet %u with %ld frames of run-in: %ld frames; the largest difference to the first pass: %.1e in the "
		       "first 5 packets, %.1e in the next 20, %.1e in the 25 after those (%s)\n", (unsigned)target, run_in, got, worst[0],
		       worst[1], worst[2], worst[0] < 0.1 && worst[2] < 1e-3 ? "fine" : "TOO LARGE");
		bad |= worst[0] >= 0.1 || worst[2] >= 1e-3;
	}
	/* a lost packet: its frames made up, the stream goes on */
	if (count > 100) {
		int lost = topus_packet_frames(pk[60], len[60]), made, next;

		topus_reset(d, topus_preskip(d));
		for (k = 0; k < 60; k++)
			topus_decode(d, pk[k], len[k], pcm2);
		made = topus_conceal(d, lost, pcm2);
		next = topus_decode(d, pk[61], len[61], pcm2);
		printf("packet 60 lost: %d frames made up for its %d, the next packet gives %d (%s)\n", made, lost, next,
		       made == lost && next == (int)(start[62] - start[61]) ? "fine" : "WRONG");
		bad |= made != lost || next != (int)(start[62] - start[61]);
	}
	/* input that is not Opus */
	{
		static const uint8_t junk[5] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }, nohead[19] = "NotAHead";
		uint8_t six[19];
		int r1 = topus_decode(d, junk, 1, pcm2), r2 = topus_decode(d, junk, 0, pcm2), r3 = topus_conceal(d, 100, pcm2);
		int r4 = topus_decode(d, pk[62], len[62], pcm2);
		topus *x = topus_open(nohead, sizeof(nohead), err, sizeof(err)), *y;

		memcpy(six, head, 19);
		six[9] = 6;
		six[18] = 1;
		y = topus_open(six, 19, err, sizeof(err));
		printf("bad input: a 1-byte packet %d, an empty one %d, 100 frames of concealment %d, then a good packet %d; no OpusHead "
		       "%s, 6 channels %s (\"%s\")\n", r1, r2, r3, r4, x ? "OPENED" : "refused", y ? "OPENED" : "refused", err);
		bad |= r2 != -1 || r3 != -1 || r4 <= 0 || x || y;
	}
	topus_close(d);
	printf("%s\n", bad ? "FAILED" : "all fine");
	return bad;
}
