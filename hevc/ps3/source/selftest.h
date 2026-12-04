/* TEE HEVC SPU Test - the self-test of the platform layer (thp_plat.h) with the trivial SPU program spu_echo: the
   timebase and the waits; then 1, 2, ... 6 SPEs started one by one, on each count many jobs whose every answer is
   checked (the data each job's SPE copied and transformed, the result it put, the answer word, the order, its
   decrementer against the PPU's timebase) with the round trip of a job and the SPEs' parallelism measured; then an
   SPE stopped and started again while the others run, answers left in the queue at a stop, the stop of all, the
   platform shut down and opened again. With the flag file SELFTEST_TERM also the stop of a program that does not
   end (terminate). Logs "SELFTEST ..." lines, at the end "SELFTEST OK" or "SELFTEST FAILED: ...".

   dir: the folder with the flag files; cancel: != 0 stops it after the current step. Returns the run's outcome
   (RUN_OK, RUN_CHECKS_FAILED, RUN_INCOMPLETE, RUN_CANCELLED of log.h). Leaves the platform shut down. */
#ifndef SELFTEST_H
#define SELFTEST_H

int selftest_run(const char *dir, const volatile int *cancel);

#endif
