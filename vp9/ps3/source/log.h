/* The test log: /dev_hdd0/tmp/teevp9/vp9-YYYYMMDD-HHMMSS.log, one file per start, every line flushed
   at once so a crash keeps what came before it. Lines carry the console's local time and the time since
   start. (After TEE SPE Bench's bench_log.) */
#ifndef LOG_H
#define LOG_H

#define TEE_LOG_DIR  "/dev_hdd0/tmp/teevp9"

int  log_open(void);
void log_close(void);
void log_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* "HH:MM:SS" of the console's local time */
void log_clock(char *buf, int len);

#endif
