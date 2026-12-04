/* The TEE Decoder's log: /dev_hdd0/tmp/teedecoder/decoder-YYYYMMDD-HHMMSS.log, one file per start, every
   line flushed at once so a crash keeps what came before it (except in bulk mode: the per-picture lines after
   a run). Lines carry the console's local time and the time since start. (After TEE SPE Bench's bench_log.) */
#ifndef LOG_H
#define LOG_H

#define TEE_LOG_DIR  "/dev_hdd0/tmp/teedecoder"

int  log_open(void);
void log_close(void);
void log_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* bulk mode: lines are not flushed one by one (1 on, 0 off and flush) */
void log_bulk(int on);
/* "HH:MM:SS" of the console's local time */
void log_clock(char *buf, int len);

#endif
