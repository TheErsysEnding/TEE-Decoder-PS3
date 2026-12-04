/* The test: loads the streams from /dev_hdd0/tmp/teevp9/streams, parses every frame on the SPUs (and the first ones
   on the PPU), checks every frame's records against the Mac's reference and logs the timings. Runs on a thread of
   its own; the main thread keeps the screen and the pad going. */
#ifndef TEST_H
#define TEST_H

void test_thread(void *arg);
int  test_done(void);        /* 1 once the test has finished (or failed) */
int  test_autoquit(void);    /* 1 if the stream folder holds a file AUTOQUIT (RPCS3 runs) */
void test_cancel(void);      /* asks it to stop after the current step */

#endif
