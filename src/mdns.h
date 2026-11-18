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

/* Discover a Sendspin server.
   Stage 1: mDNS (UDP, bound to local_ip, unicast hint + multicast).
   Stage 2: TCP probe of port 8927 - hint first, then the local /24.
   local_ip is the Wii's own address (from if_config); may be NULL.
   Returns 0 on success, -1 if nothing found. */
int mdns_find_sendspin(mdns_result_t *r, int timeout_ms,
                       const char *hint_host, const char *local_ip);
#endif