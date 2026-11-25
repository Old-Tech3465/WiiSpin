#ifndef MDNS_H
#define MDNS_H

#include "common.h"

typedef struct {
  char host[64];
  int  port;
  char path[128];
  char name[64];
  int  via_mdns;    /* 1 = full mDNS answer, 0 = TCP probe (port/path assumed) */
} mdns_result_t;

/* Return codes. */
#define MDNS_OK        0
#define MDNS_NOTFOUND -1
#define MDNS_CANCEL   -2   /* poll callback returned 1 (HOME) */
#define MDNS_SKIP     -3   /* poll callback returned 2 (skip to fallback) */

/* Called every ~100 ms from inside discovery. Discovery runs on the MAIN
 * thread, so this may call WPAD_ScanPads() and draw UI.
 * Return 0 = keep searching, 1 = cancel (HOME), 2 = skip to fallback (A). */
typedef int (*mdns_poll_cb)(void);

/* Discover a Sendspin server.
 * Stage 1: mDNS (UDP, bound to local_ip, unicast hint + multicast).
 * Stage 2: TCP probe of port 8927 - hint first (bounded), then the local /24.
 * Every wait honours timeout_ms and the cancel/skip callback.
 * local_ip is the Wii's own address (from if_config); may be NULL. */
int mdns_find_sendspin(mdns_result_t *r, int timeout_ms,
                       const char *hint_host, const char *local_ip,
                       mdns_poll_cb cb);
#endif