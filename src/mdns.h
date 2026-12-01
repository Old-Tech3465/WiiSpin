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

/* Called from the discovery worker during waits. Must only read thread-safe
 * control state; input and UI work stay on the main thread.
 * Return 0 = keep searching, 1 = cancel (HOME), 2 = skip to fallback (A). */
typedef int (*mdns_poll_cb)(void);

/* Discover a Sendspin server.
 * Stage 1: mDNS query for the service.
 * Stage 2: bounded WebSocket probes - IPv4 hint first, then the Wii's local
 * subnet, starting with its /24. Only the local subnet is scanned.
 * Every wait honours timeout_ms and the cancel/skip callback. */
int mdns_find_sendspin(mdns_result_t *r, int timeout_ms,
                       const char *hint_host, const char *local_ip,
                       const char *netmask, mdns_poll_cb cb);
#endif