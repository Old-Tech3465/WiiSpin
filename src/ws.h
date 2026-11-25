/* ws.h */
#ifndef WS_H
#define WS_H

#include "common.h"
#include <mutex.h>

#define WS_MAX_MSG (128 * 1024)

typedef struct {
  int fd, closed;
  char host[128], path[256]; int port;
  u8 rx[8192];
  u8 msg[WS_MAX_MSG + 1]; u32 msg_len; int frag_opcode, in_fragment;
  int state, fin, opcode, len_need, len_bytes; u64 pay_len, pay_got;
  u8 len_buf[8], ctrl[125];
  mutex_t send_mu;
  volatile int *cancel;   /* optional: *cancel != 0 aborts connect/header waits */
  void (*on_text)(void *, const char *, u32);
  void (*on_binary)(void *, const u8 *, u32);
  void *ctx;
} ws_client;

int  ws_connect(ws_client *w, const char *url);   /* bounded; 0 ok */
int  ws_send_text(ws_client *w, const char *s);
int  ws_send_binary(ws_client *w, const u8 *d, u32 n);
int  ws_poll(ws_client *w, int timeout_ms);       /* 0 ok, -1 closed/error */
void ws_close(ws_client *w);
#endif