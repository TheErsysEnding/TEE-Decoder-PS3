/* mp_video.h - TEE Media Player PS3: the video decoders behind one interface (src/playback/vdec_*.c):
     VP9  -> TEE VP9's building block tee_vp9 (vp9/baustein/tee_vp9: 2 entropy + 4 pixel SPEs, SPEs alone - no RSX),
     HEVC -> TEE HEVC's building block tee_hevc (hevc/baustein/tee_hevc: the six SPEs split by the load; Annex B or
             MP4 / MKV samples with the track's hvcC).
   Both use all six SPEs: one decoder at a time. On the Mac (the simulator) HEVC runs tee_hevc with its Mac platform
   (the SPU programs as worker processes) and VP9 runs a stand-in (ffmpeg decoding to raw frames through a pipe) that
   keeps the same interface and timing behaviour (pictures out in presentation order, a bounded number in flight). */
#ifndef MP_VIDEO_H
#define MP_VIDEO_H
#include <stddef.h>
#include <stdint.h>
#include "mp_demux.h"
#include "mp_render.h"

typedef struct {
	mp_video_planes planes;               /* what mp_r_video draws */
	int64_t pts_us;                       /* the time stamp fed with its packet */
	int key;                              /* a key frame (VP9) / IRAP picture (HEVC), if known */
	int index;                            /* 0, 1, 2 ... since open / flush */
	void *priv[2];                        /* the decoder's own (for release) */
} mp_vframe;

typedef struct mp_vdec mp_vdec;
/* a decoder for the track (VP9 or HEVC); max_w / max_h the largest picture it must hold (the track's size rounded up
   to 1920 x 1080 / 2560 x 1440 / 3840 x 2160). NULL with the reason in err (e.g. "Main10 wird nicht unterstützt",
   "zu wenig Speicher"). */
mp_vdec *mp_vdec_open(const mp_track *t, int max_w, int max_h, char *err, int errlen);
/* one packet (decoding order, as the demuxer gives them): 0 taken, 1 not now (the decoder's input is full: try again
   after taking pictures), < 0 the decoder failed (mp_vdec_error) */
int  mp_vdec_feed(mp_vdec *d, const mp_packet *p);
void mp_vdec_end_of_stream(mp_vdec *d);
/* the next picture in presentation order: 1 = one (keep it until released), 0 = none ready yet, -1 = the end (after
   end_of_stream, every picture handed out), < -1 = failed */
int  mp_vdec_get(mp_vdec *d, mp_vframe *f);
void mp_vdec_release(mp_vdec *d, const mp_vframe *f);
/* seek: call with no picture held and nothing being fed; afterwards feed from a key frame */
int  mp_vdec_flush(mp_vdec *d);
/* VP9: pictures with pts < pts_us after a seek are decoded but not handed out (tvp9_skip_before); HEVC: the same in
   the adapter (pictures before pts_us released at once) */
void mp_vdec_skip_before(mp_vdec *d, int64_t pts_us);
/* the decoder's picture memory, for mp_r_register_memory (NULL / 0 if the pictures are copied) */
void mp_vdec_picture_memory(mp_vdec *d, void **base, size_t *size);
const char *mp_vdec_error(const mp_vdec *d);
/* one line for the statistics overlay, e.g. "HEVC 0.2.3 | 1 + 5 SPEs | 58.2 fps | Puffer 4/12" */
void mp_vdec_stats_line(const mp_vdec *d, char *buf, int len);
void mp_vdec_close(mp_vdec *d);

#endif
