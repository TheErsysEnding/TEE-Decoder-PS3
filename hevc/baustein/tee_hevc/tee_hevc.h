/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/ps3/source/tee_hevc.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - an HEVC (H.265) decoder of its own on the PS3's SPEs, as a building block for apps. The interface follows
   TEE VP9's tee_vp9.h function by function (and so the TEE Decoder's, H.264), so that a player that drives one can
   drive the other.

   What it decodes: HEVC Main profile - 8 bit, 4:2:0 - with every Main tool except tiles and dependent slice segments,
   up to 4096 x 2304 (max_width / max_height say how large; 1920 x 1080 by default), as Annex B bytes (an elementary
   stream, a transport stream's payload) or as the samples of MP4 / MKV (length-prefixed NAL units with the parameter
   sets of the track's hvcC record). Not: Main10, 4:2:2 / 4:4:4 and the other range extensions, tiles, dependent slice
   segments, a picture larger than the configuration. Such a stream stops with an error (thevc_error says which), it
   never shows garbage. thevc_probe tells from the parameter sets whether the decoder takes a stream.

   How it works: the decoder's own PPU thread parses NAL units, parameter sets and slice headers and keeps the DPB
   (hevc/common's hevc_dec, run ahead of the SPEs: pictures in flight); every slice segment is a job for an entropy
   SPE (CABAC, CTU syntax, motion vectors -> records), every picture one job - or one job per band of CTB rows -
   for a pixel SPE (prediction, residuals, deblocking, SAO -> the picture). Entropy SPEs work on several pictures at a
   time (a picture follows its collocated picture's entropy work CTB row by CTB row: entropy progress lines); pixel
   SPEs follow the rows of reference pictures still being made (their progress lines). The pictures come out in output
   order, each once it is complete.

   Use - one decoder at a time:

     thevc_config c;
     thevc_default(&c);                                  all 6 SPEs, up to 1920 x 1080, Annex B
     c.max_width = 3840; c.max_height = 2160;            (4K: see Memory)
     c.hvcc = track_hvcc; c.hvcc_size = n;               (MP4 / MKV: the samples are length-prefixed)
     thevc *d = thevc_open(&c, err, sizeof(err));        the SPEs start (NULL: err says why)

     feeding thread:
       for every sample of the video track (MP4 / MKV, in decoding order), or any piece of an Annex B stream:
         while ((r = thevc_feed(d, data, size, pts)) == 0)
           sleep a millisecond;                          the input is full: the decoder is ahead
       thevc_end_of_stream(d);                           the rest comes out, then thevc_get_picture says -1

     display thread (60 times a second or whenever it wants one):
       if (thevc_get_picture(d, &pic) == 1) {            the next picture in output order
         draw pic.y / pic.u / pic.v ...                  its planes stay valid until it is released
         thevc_release_picture(d, &pic);
       }

     seek:  stop feeding, release every picture, thevc_flush(d), then feed from the new position: the decoder starts
            at the next IRAP picture (IDR, CRA, BLA; what comes before it is dropped, and so are the RASL pictures of a
            CRA picture it starts with). In MP4 / MKV feed from a sync sample.
     end:   thevc_close(d)                               the SPEs stop - always before the app ends

   Threads: thevc_feed and thevc_end_of_stream from one thread at a time; thevc_get_picture and thevc_release_picture
   from one thread at a time (the same or another). thevc_flush and thevc_close only while nothing is being fed. The
   decoder runs its own PPU thread (and the SPEs) in between.

   Samples and pictures: with an hvcC record every thevc_feed is one sample (an access unit: one picture's NAL units,
   each behind its length - the picture ends with its sample, its work starts at once); without one the bytes are an
   Annex B stream in any split (a NAL unit may begin in one piece and end in the next). A picture gets the pts of the
   piece its first slice segment began in. HEVC reorders: the pictures come out in output order (POC), each with its
   own pts.

   Pictures: the decoder writes them into its picture buffers (one memory block, thevc_picture_memory): draw them from
   there without a copy (pic.offset_y / _u / _v into the block) or copy them out (thevc_copy_i420). The planes are not
   packed: rows are stride bytes apart. Hold at most 3 at a time: a held picture keeps its buffer (after a size
   change it also keeps the buffers of the new size that lie where it lies, until it is released).

   SPEs: entropy_spes + pixel_spes SPU threads, 6 by default - all there are (a 7th froze the console). Sound that
   runs on an SPE (cellAdec) has no room beside the default. Each SPE runs the entropy or the pixel program: 1 + 5 at
   the start by default, then the split follows the stream's steady state (fixed_split 0): the SPE time an inter and
   an intra picture need of each program, measured over the stream from its 17th inter picture on and looked at once
   48 inter pictures are done (the first pictures and IRAP pictures do not decide); when a split one SPE away
   promises at least 10 % more pictures a second it is tried - one SPE finishes its jobs, stops and starts with the
   other program (thp_spe_stop / thp_spe_start) - and kept only when the side that got the SPE then gets at least 3 %
   more work done a second (32 pictures before, 32 after, none of them intra); else the split goes back and stays for
   1024 pictures. (0.2.2) When one side is saturated (its SPEs busy at least 95 % of the time) and the other has room
   (at most 90 %), one SPE of the side with room swings instead: it does the saturated side's work whenever at most one
   picture waits for the pixel side, and goes back when two wait - a split between 1 + 5 and 2 + 4 for a stream whose
   entropy is a little too much for one SPE - a trial judged the same way (swing). "tee_hevc split" log lines say why.
   One entropy SPE carries the lower bit rates; at 25 - 50 Mbit/s it can be the limit.

   Memory: thevc_memory_size(&config) bytes, allocated in thevc_open (after the SPEs started) and given back in
   thevc_close - nothing per picture. The log has a line "tee_hevc memory: ..." with the parts. A stream smaller than
   max_width x max_height gets the picture block carved by its own size: more buffers (at most 24), so DPBs up to 16;
   at a new size (an SPS change at an IRAP picture) the block is carved anew. At 4K the picture buffers limit the
   pictures in flight (a DPB of 6 leaves 4 of the default 10): every buffer more (pictures, 12.5 MB each) lets one
   more picture run ahead when the app has the memory (the module test takes 12 with 8 MB left free). */
#ifndef TEE_HEVC_H
#define TEE_HEVC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TEE_HEVC_VERSION "0.2.3"

typedef struct thevc thevc;

typedef struct {
	int entropy_spes;               /* 1 (default): the entropy SPEs at the start, 1 .. 5 */
	int pixel_spes;                 /* 5 (default): the pixel SPEs at the start, 1 .. 5; entropy + pixel at most 6 */
	int fixed_split;                /* 0 (default): the decoder moves SPEs between the two programs as the stream's load
	                                   asks (see SPEs above); 1: entropy_spes + pixel_spes for good */
	int max_width, max_height;      /* the largest stream it is set up for (default 1920 x 1080; at most 4096 x 2304) */
	int pictures;                   /* picture buffers of max_width x max_height in the picture block (0: 16 up to 1920 x
	                                   1088, 12 up to 2560 x 1600, else 10). A smaller stream gets as many buffers of its
	                                   own size as fit in the block (at most 24): its DPB (5 - 6 in YouTube-like streams,
	                                   up to 16), the pictures in flight and those the app holds; a stream whose DPB needs
	                                   more than those buffers - 2 is refused */
	int flight;                     /* pictures in flight: parsed and not complete (0: 8; 2 .. 16) */
	int bands;                      /* the pixel jobs: 0 every picture one job, one pixel SPE (default); 1 every picture in
	                                   bands of band_rows CTB rows, the bands on several pixel SPEs (WPP-like: a band
	                                   follows the one above it three CTBs behind); 2 intra pictures in bands, the others
	                                   whole. Streams with CtbSizeY 16 always whole (the pixel program's lag between
	                                   bands is one CTB short there) */
	int band_rows;                  /* CTB rows of a band (0: 1) */
	uint32_t input_bytes;           /* fed and not parsed yet (0: 4 MB, 4K 6 MB); a sample or piece may have half */
	void *picture_memory;           /* optional: the picture buffers' block, 1 MB aligned, at least
	                                   thevc_picture_memory_size(&config) bytes (e.g. one the app has mapped for the RSX);
	                                   NULL: the decoder allocates it (thevc_picture_memory says where) */
	size_t picture_memory_bytes;
	const void *hvcc;               /* MP4 / MKV: the track's HEVCDecoderConfigurationRecord (ISO/IEC 14496-15 8.3.3,
	                                   the hvcC box's payload; copied): every thevc_feed is a sample of length-prefixed
	                                   NAL units, the parameter sets come from it. NULL: Annex B */
	size_t hvcc_size;
	int check_hash;                 /* 1: every decoded picture hash SEI (D.3.19) is checked - an MD5 of the picture on the
	                                   PPU, slow at 4K: for tests (thevc_stats.hash_*) */
	void (*log)(const char *line);  /* optional: the decoder's log lines (any thread) */

	/* for tests and measurements; 0 = the default */
	int timeout_ms;                 /* an SPE that does not answer this long stops the decoder (10000) */
	int max_pictures;               /* decode at most this many pictures, then the end without the DPB's last output (the
	                                   pictures out so far are a prefix of the stream's output order) */
	int ref_wait;                   /* 1: a pixel job waits for its reference pictures to be complete; 0 (default): it
	                                   follows the rows of a reference still being made (progress lines) */
	int queue;                      /* jobs an entropy SPE holds at a time: 2 (default: one running, one waiting) or 1 */
	int pixel_queue;                /* jobs a pixel SPE holds at a time: 1 (default: a pixel job is long - a second one
	                                   would wait behind it while another SPE idles, and the pictures that follow it could
	                                   not start before it runs) or 2 */
	uint32_t slice_bytes;           /* slice data parsed and not yet done by the entropy SPEs (0: 3 MB, 4K 6 MB) */
	uint32_t records_bytes;         /* the records of the pictures between their entropy and pixel work (0: 3 x
	                                   records_per_picture) */
	uint32_t records_per_picture;   /* the most room the records of one picture may take (0: 1.5 bytes a luma sample, at
	                                   least 2 MB, at most 8 MB). A picture first gets the room its slice data suggest,
	                                   more when it needs it; one with more than this stops the decoder (thevc_error) */
	int col_wait;                   /* 1: a picture's entropy work waits until its collocated picture's is done; 0
	                                   (default): it follows that picture's CTB rows (entropy progress lines) */
	uint32_t col_wait_ticks;        /* the entropy program's limit for one wait on a progress line, SPU decrementer ticks
	                                   (0: 2 s); after it the slice segment runs again once the collocated picture's
	                                   entropy is done (thevc_stats.entropy_retries) */
	int switch_every;               /* an SPE switches its program every this many decoded pictures (one more entropy SPE,
	                                   then back): the switches' cost, "tee_hevc split" log lines (0: only as the load
	                                   asks, fixed_split 0) */
	int split_try;                  /* tests: every look at the split (fixed_split 0) tries, whatever the load says: 1 the
	                                   split one SPE away, 2 a swinging SPE; the SPEs' measured use still keeps or undoes
	                                   the trial */
	int swing;                      /* 0 (default): when one side is saturated (busy >= 95 %) and the other has room
	                                   (<= 90 %), one SPE of the side with room swings between the programs as the work
	                                   asks - a trial the SPEs' measured use keeps or undoes; -1: never (only splits one SPE
	                                   away that the load model proposes) */
} thevc_config;

typedef struct {
	const uint8_t *y, *u, *v;       /* the cropped picture's top left sample */
	int stride_y, stride_c;         /* bytes from one row to the next */
	int width, height;              /* the cropped size (conformance window); chroma (width + 1) / 2 x (height + 1) / 2 */
	int64_t pts;                    /* the time stamp fed with the picture's first slice segment */
	int poc;                        /* PicOrderCntVal */
	int index;                      /* 0, 1, 2 ... since thevc_open / thevc_flush */
	uint32_t decode_index;          /* the picture's number in decoding order */
	uint32_t offset_y, offset_u, offset_v;   /* y, u, v as byte offsets into the picture memory block */
	int out_, gen_;                 /* internal */
} thevc_picture;

void   thevc_default(thevc_config *c);
size_t thevc_picture_memory_size(const thevc_config *c);   /* whole megabytes */
size_t thevc_memory_size(const thevc_config *c);           /* everything the decoder allocates, the picture block too
                                                              unless the app gives it */

thevc *thevc_open(const thevc_config *c, char *err, int errlen);
void   thevc_close(thevc *d);

/* data: 1 taken (copied: the caller's buffer is free again at once), 0 the input is full - try again a little later,
   -1 never (empty, larger than half the input, a sample that is not length-prefixed NAL units, or the decoder
   stopped) */
int    thevc_feed(thevc *d, const void *data, size_t size, int64_t pts);
void   thevc_end_of_stream(thevc *d);

/* 1 the next picture, 0 none ready yet, -1 the end (after thevc_end_of_stream, every picture handed out) or an error
   (thevc_error) */
int    thevc_get_picture(thevc *d, thevc_picture *pic);
void   thevc_release_picture(thevc *d, const thevc_picture *pic);
/* the picture packed: Y (width x height), then U, then V ((width + 1) / 2 x (height + 1) / 2 each) */
void   thevc_copy_i420(const thevc_picture *pic, uint8_t *dst);

/* seek (see the top): everything fed and not handed out is dropped. 0 ok, -1 failed (thevc_error) */
int    thevc_flush(thevc *d);

const char *thevc_error(const thevc *d);       /* NULL while all is well */
void   thevc_picture_memory(const thevc *d, void **base, size_t *size);
int    thevc_size(const thevc *d, int *width, int *height);   /* the cropped picture size; 0 before the first picture */

/* what the parameter sets say, without a decoder: from Annex B bytes (hvcc 0) or an hvcC record (hvcc 1). 1 an SPS
   found (info filled; info->supported says whether the decoder takes it, info->why why not), 0 none, -1 not
   parseable */
typedef struct {
	int width, height;              /* cropped */
	int coded_width, coded_height;  /* pic_width / pic_height_in_luma_samples */
	int profile_idc, level_idc;     /* general_profile_idc (1 Main, 2 Main10, 4 RExt ...), general_level_idc (30 x
	                                   the level) */
	int bit_depth, chroma_format_idc;
	int ctb_size, dpb_size;         /* CtbSizeY, sps_max_dec_pic_buffering */
	int pps_seen, tiles, wpp;       /* a PPS came: tiles_enabled_flag, entropy_coding_sync_enabled_flag */
	int supported;
	char why[120];
} thevc_info;
int    thevc_probe(const void *data, size_t size, int hvcc, thevc_info *info);

/* what the decoder did, for an overlay or a log: all since thevc_open / thevc_flush */
typedef struct {
	int pictures;                   /* handed out */
	int decoded;                    /* decoded (their pixel work done) */
	int skipped;                    /* not decoded: before the first IRAP picture, RASL pictures of a CRA it starts with */
	int retries;                    /* pixel work run again after a progress wait of a pixel SPE gave up (a reference or
	                                   the band above took longer than the SPU's limit): the pictures stay exact */
	int hash_checked, hash_mismatch;   /* check_hash */
	double fps;                     /* pictures decoded a second from the first feed to the last picture decoded */
	double entropy_ms, pixel_ms;    /* the SPE time of a picture: its entropy jobs' sum, its pixel jobs' sum (mean) */
	int spes, entropy_spes;         /* SPEs; of them running the entropy program now */
	int spe_kind[6];                /* the program of each SPE now: 0 entropy, 1 pixel, -1 none */
	double spe_busy[6];             /* share of the wall time each SPE had a job (0 .. 1) */
	double spe_work[6];             /* share of the wall time each SPE worked (its program's own count) */
	int switches;                   /* SPEs that changed their program */
	int split_trials, split_kept;   /* (fixed_split 0) splits tried, and of them kept */
	int swing_switches;             /* (leaf 1.5.6) switches of a swinging SPE (counted in switches too) */
	double switch_ms;               /* the decoder thread's time in them (stops and starts) */
	double entropy_spes_mean;       /* entropy SPEs on average over the wall time */
	int rec_grows;                  /* slice segments run again with more room for their records (the room a picture
	                                   gets follows what the stream's pictures took: thevc_config.records_per_picture) */
	int entropy_follows;            /* entropy jobs that followed a collocated picture's rows (progress lines) */
	int entropy_retries;            /* ... run again after such a wait gave up */
	double e_wait_col_ms;           /* the entropy SPEs' waits for collocated rows (progress lines), summed */
	/* where the decoder's thread waited, ms (wall time; a wait may have several reasons): */
	double wait_input_ms;           /* nothing fed to parse */
	double wait_buffers_ms;         /* the next picture found no free picture buffer (the DPB, pictures in flight, those
	                                   the app holds or did not fetch) */
	double wait_flight_ms;          /* the next picture found the pictures in flight at their limit */
	double wait_pools_ms;           /* room for slice data, records or jobs */
	double busy_ms;                 /* waiting while an SPE had a job */
	double ppu_ms;                  /* its work between its waits */
	/* the pixel SPEs' own waits (summed over them), ms: */
	double px_wait_refs_ms;         /* reference rows (DMA and progress lines) */
	double px_wait_rows_ms;         /* the rows above (bands; DMA of the carry area) */
	double px_wait_rec_ms;          /* records */
	size_t memory;                  /* bytes allocated */
} thevc_stats;
void   thevc_get_stats(const thevc *d, thevc_stats *s);

#ifdef __cplusplus
}
#endif

#endif
