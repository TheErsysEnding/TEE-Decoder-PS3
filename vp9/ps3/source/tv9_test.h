/* The building block's test (a file MODUL in the stream folder): every stream goes through tee_vp9.h the way a player
   uses it - blocks fed one by one, pictures fetched and released - instead of through the test application's own
   pipeline. Returns the number of streams with a difference or an error, -1 without streams. */
#ifndef TV9_TEST_H
#define TV9_TEST_H

/* quick: one timing pass, the default's. show (3.70): instead of the tests, timing passes with the pictures drawn onto
   the screen by the RSX (vshow.c) and without, and a check pass with them drawn;
   show & 2 (3.72): instead of the tests, the RSX part made to fail or to stand still in the middle of the first two
   streams (rsx_mc_test_inject), every picture that comes out checked */
int tv9_test_all(const char *dir, char (*names)[64], int n, int quick, int show);

/* (3.76) test.c: the user memory the application can still allocate */
unsigned tv9_user_memory_left(void);

/* (3.76) a file NORSX: the module test's passes with the RSX are left out */
extern int tv9_test_norsx;
extern int tv9_test_vanced;            /* (3.92) a file VANCED: the timing and pace passes with TEE Vanced's set-ups only */
/* (3.76) a file NOSTRIPS: with the RSX, the frame-shaped prediction surface instead of the cells */
extern int tv9_test_nostrips;
/* (3.76) a file ONLYRSX: only the passes with the RSX (its 38 MB at 4K are taken once and kept) */
extern int tv9_test_onlyrsx;

#endif
