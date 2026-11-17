/* log.h */
#ifndef LOG_H
#define LOG_H
#include "common.h"

#define LOG_PATH  "sd:/apps/sendspin-wii/log.txt"
#define LOG_PATH1 "sd:/apps/sendspin-wii/log.1.txt"

void log_open(void);
void log_close(void);
void log_printf(const char *fmt, ...);      /* timestamped line, any thread */
void log_irq(const char *fmt, ...);         /* IRQ-safe: RAM ring only */
void log_pump(void);                        /* main thread: drain ring + fflush */
void log_flush(void);                       /* force to SD (errors/exit) */
#endif