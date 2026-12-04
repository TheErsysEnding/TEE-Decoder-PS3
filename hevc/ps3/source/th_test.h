/* TEE HEVC SPU Test - the module test: HEVC through the building block tee_hevc (tee_hevc.h) on all its SPEs - per
   stream a timed pass (pictures a second from the first piece fed to the last picture out, the SPEs' busy shares,
   where the time went, the memory) and an exact pass (every output picture's MD5 against the reference, as stage2.c
   checks it), one key=value summary line per stream.

   For every stream <name>.hevc in dir that has a reference - <name>.vt.framemd5 if there is one (the uploads put it
   there only for the streams where ffmpeg is out-voted, check_mac.mjs's rule), else <name>.framemd5 - in name order.
   Flags (files without a dot in dir): MODULE runs it (main.c); the decoder's set-up:
     (default)      the decoder's split: 1 entropy + 5 pixel SPEs at the start, then the split follows the stream's load
                    (thevc_config.fixed_split 0: from its steady state, tried and kept only when the SPEs work more;
                    when one side is saturated and the other has room, one SPE swings between the programs - leaf
                    1.5.6; "tee_hevc split" log lines)
     AUTO<e>x<p>    the same, starting with e entropy + p pixel SPEs
     SPLIT<e>x<p>   entropy x pixel SPEs for good (fixed_split 1; e + p <= 6)
     SWITCH<n>      an SPE switches its program every n decoded pictures, one more entropy SPE and back (switch_every:
                    the cost of a switch - its stop, start and first answer in the "tee_hevc split" lines)
     TRY            every look at the split tries the split one SPE away whatever the load predicts (split_try 1: the
                    trials and their verdicts - kept or undone by the SPEs' measured use - in every stream)
     TRYSWING       every look tries a swinging SPE (split_try 2: one SPE turns to whichever side has work for it)
     NOSWING        no swinging SPE (thevc_config.swing -1: only the splits one SPE away the load model proposes)
     COLWAIT        a picture's entropy waits until its collocated picture's is done (col_wait; default: it follows
                    that picture's CTB rows, the entropy progress lines)
     BANDS<0|1|2>   pixel jobs: 0 whole pictures (default), 1 every picture in CTB-row bands, 2 intra pictures in bands
     ROWS<n>        CTB rows of a band (1)
     FLIGHT<n>      pictures in flight (the decoder's default: 8)
     PICS<n>        picture buffers (default: as many as fit the memory left - 10 .. 13 at 3840 x 2160 with 8 MB
                    kept free: 12 in the console's app, 11 with LENGTH; the "MODULE memory" line has the budget; with
                    FIT the decoder's default for the size)
     QUEUE1         one job an entropy SPE at a time (default 2)
     PQUEUE2        two jobs a pixel SPE at a time (default 1)
     REFWAIT        pixel jobs wait for complete references (default: they follow their progress lines)
     FIT            open the decoder for each stream's own size (default: 3840 x 2160 for every stream - the same
                    allocations every time, so that the heap does not grow; a smaller stream's buffers are carved from
                    the picture block by its size)
     LENGTH         feed MP4-like samples: access units of length-prefixed NAL units, the first parameter sets in an
                    hvcC record (default: Annex B in pieces of 1 MB)
   and of the test: LIMIT<n> (at most n pictures a stream, thevc_config.max_pictures; the pictures out by then are a
   prefix of the stream's output order and are checked), HASHSEI (the exact pass checks every decoded picture hash
   SEI too), NOTIMED / NOEXACT (leave a pass out), PACED / PACED<ms> (the timed pass as a player plays: a display
   thread shows the pictures at the stream's frame rate after a start buffer of ms - 500 by default - and counts the
   late ones; th_test.c's paced pass defines it).

   Log lines (log.h prefixes the time; the decoder's own lines "tee_hevc ..." come between):
     MODULE start: ...                                   the set-up, the streams, the flags
     MODULE paced: ...                                   (PACED) the display's rules
     MODULE memory: ...                                  the memory budget: free after the test's buffers, the
                                                         picture buffers, what the decoder takes, what is kept free
     PIC <name> <out#> dec=<decode#> poc=<POC> md5=BAD <hex>, the reference's <hex>    (only for a picture that differs)
     MODULE <name> key=value ...                         one per stream (the keys: th_test.c's summary)
     MODULE DONE streams=<n> pictures=<n> mismatches=<n>
   Returns RUN_OK (every stream exact), RUN_CHECKS_FAILED, RUN_INCOMPLETE or RUN_CANCELLED (log.h); the decoder and
   its SPEs are closed. */
#ifndef TH_TEST_H
#define TH_TEST_H

int module_run(const char *dir, const volatile int *cancel);

#endif
