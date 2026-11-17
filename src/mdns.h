#ifndef MDNS_H
#define MDNS_H
#include "common.h"

typedef struct {
  char host[64];      /* dotted IPv4 */
  int  port;
  char path[128];     /* from TXT, defaults to /sendspin */
  char name[64];      /* from TXT, friendly server name */
} mdns_result_t;

/* Discover _sendspin-server._tcp.local.
   No bind() and no multicast join: the socket is implicitly bound by sendto(),
   and queries go to (1) hint_host by unicast, (2) the mDNS multicast group,
   (3) a paced /24 unicast sweep. hint_host may be NULL or "".
   Returns 0 on success, -1 on timeout. */
int mdns_find_sendspin(mdns_result_t *r, int timeout_ms, const char *hint_host);
#endif