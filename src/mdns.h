#ifndef MDNS_H
#define MDNS_H
#include "common.h"

typedef struct {
  char host[64];      /* dotted IPv4 */
  int  port;
  char path[128];     /* from TXT, defaults to /sendspin */
  char name[64];      /* from TXT, friendly server name */
} mdns_result_t;

/* Legacy-unicast mDNS query for _sendspin-server._tcp.local.
   No multicast join needed. Returns 0 on success, -1 on timeout. */
int mdns_find_sendspin(mdns_result_t *r, int timeout_ms);
#endif