#ifndef LOG_H
#define LOG_H
#include "common.h"

#define LOG_PATH  "sd:/apps/sendspin-wii/log.txt"
#define LOG_PATH1 "sd:/apps/sendspin-wii/log.1.txt"

/* IRQ-safe event codes: the audio interrupt only stores numbers, never printf. */
#define LEV_ANCHOR   1   /* x=target_us y=now_us z=queued_bytes */
#define LEV_LATE     2   /* x=late_chunk_# y=frames_skipped z=ms_late */
#define LEV_STARVE   3   /* x=underrun_frames y=gap_frames */

void log_open(void);
void log_close(void);
void log_printf(const char *fmt, ...);          /* threads only (uses newlib) */
void log_event(u8 code, s64 x, s64 y, s32 z);   /* IRQ-safe: no stdio, no malloc */
void log_pump(void);                            /* main thread: format + flush */
void log_flush(void);
#endif