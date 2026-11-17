#include "mdns.h"
#include "log.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <poll.h>
#include <unistd.h>
#include <strings.h>
#include <errno.h>

#ifndef INADDR_NONE
#define INADDR_NONE 0xffffffffUL
#endif

#define MDNS_ADDR "224.0.0.251"
#define MDNS_PORT 5353
#define SVC       "_sendspin-server._tcp.local"
#define QUERY_ID  0x1234      /* non-zero + ephemeral source port => legacy query */

typedef struct {
  char instance[256];
  char target[256];
  int  port;
  char path[128];
  char name[64];
  u32  addr;
  int  have_ptr, have_srv, have_a;
} ctx_t;

static int put_name(u8 *p, int cap, int off, const char *name) {
  const char *s = name;
  while (*s) {
    const char *dot = strchr(s, '.');
    int n = dot ? (int)(dot - s) : (int)strlen(s);
    if (n <= 0 || n > 63 || off + 1 + n >= cap) return -1;
    p[off++] = (u8)n;
    memcpy(p + off, s, n);
    off += n;
    s = dot ? dot + 1 : s + n;
  }
  if (off >= cap) return -1;
  p[off++] = 0;
  return off;
}

static int get_name(const u8 *pkt, int len, int off, char *out, int cap, int *next) {
  int o = off, pos = 0, jumps = 0, jumped = 0;
  out[0] = 0;
  for (;;) {
    if (o < 0 || o >= len) return -1;
    u8 l = pkt[o];
    if (l == 0) {
      o++;
      if (!jumped && next) *next = o;
      break;
    }
    if ((l & 0xC0) == 0xC0) {
      if (o + 1 >= len) return -1;
      int ptr = ((l & 0x3F) << 8) | pkt[o + 1];
      if (!jumped && next) *next = o + 2;
      jumped = 1;
      if (++jumps > 16 || ptr < 0 || ptr >= len) return -1;
      o = ptr;
      continue;
    }
    if (l > 63 || o + 1 + l > len) return -1;
    if (pos && pos < cap - 1) out[pos++] = '.';
    for (int i = 0; i < l && pos < cap - 1; i++) out[pos++] = (char)pkt[o + 1 + i];
    o += 1 + l;
  }
  out[pos < cap ? pos : cap - 1] = 0;
  return 0;
}

static int build_query(u8 *q, int cap, const char *name, int qtype) {
  if (cap < 512) return -1;
  memset(q, 0, 12);
  q[0] = (u8)(QUERY_ID >> 8); q[1] = (u8)QUERY_ID;
  q[2] = 0x00; q[3] = 0x00;
  q[5] = 1;                              /* QDCOUNT = 1 */
  int off = put_name(q, cap, 12, name);
  if (off < 0 || off + 4 > cap) return -1;
  q[off++] = 0; q[off++] = (u8)qtype;
  q[off++] = 0; q[off++] = 1;            /* QCLASS = IN, no QU bit (legacy) */
  return off;
}

static void txt_pair(ctx_t *c, const u8 *kv, int l) {
  if (l > 5 && !memcmp(kv, "path=", 5)) {
    int n = l - 5;
    if (n > (int)sizeof c->path - 1) n = (int)sizeof c->path - 1;
    memcpy(c->path, kv + 5, n);
    c->path[n] = 0;
  } else if (l > 5 && !memcmp(kv, "name=", 5)) {
    int n = l - 5;
    if (n > (int)sizeof c->name - 1) n = (int)sizeof c->name - 1;
    memcpy(c->name, kv + 5, n);
    c->name[n] = 0;
  }
}

static void parse_response(const u8 *pkt, int len, ctx_t *c) {
  if (len < 12) return;
  int qd = (pkt[4] << 8) | pkt[5];
  int an = (pkt[6] << 8) | pkt[7];
  int ns = (pkt[8] << 8) | pkt[9];
  int ar = (pkt[10] << 8) | pkt[11];
  int off = 12;
  char tmp[256];

  for (int i = 0; i < qd; i++) {
    int nx;
    if (get_name(pkt, len, off, tmp, sizeof tmp, &nx) < 0) return;
    off = nx + 4;
    if (off > len) return;
  }

  int total = an + ns + ar;
  for (int i = 0; i < total; i++) {
    char nm[256];
    int nx;
    if (get_name(pkt, len, off, nm, sizeof nm, &nx) < 0) return;
    off = nx;
    if (off + 10 > len) return;
    int type  = (pkt[off] << 8) | pkt[off + 1];
    int rdlen = (pkt[off + 8] << 8) | pkt[off + 9];
    off += 10;
    if (rdlen < 0 || off + rdlen > len) return;
    int rd = off;
    off += rdlen;

    if (type == 12 && !strcasecmp(nm, SVC)) {
      if (get_name(pkt, len, rd, c->instance, sizeof c->instance, NULL) == 0)
        c->have_ptr = 1;
    } else if (type == 33 && c->have_ptr && !strcasecmp(nm, c->instance)) {
      if (rdlen >= 7) {
        c->port = (pkt[rd + 4] << 8) | pkt[rd + 5];
        if (get_name(pkt, len, rd + 6, c->target, sizeof c->target, NULL) == 0)
          c->have_srv = 1;
      }
    } else if (type == 16 && c->have_ptr && !strcasecmp(nm, c->instance)) {
      int p = rd, end = rd + rdlen;
      while (p < end) {
        int l = pkt[p++];
        if (l == 0 || p + l > end) break;
        txt_pair(c, pkt + p, l);
        p += l;
      }
    } else if (type == 1 && rdlen == 4 && c->have_srv && !strcasecmp(nm, c->target)) {
      memcpy(&c->addr, pkt + rd, 4);
      c->have_a = 1;
    }
  }
}

/* One query to one destination. No bind anywhere: sendto() implicitly binds. */
static int send_query(int s, u32 dst_addr, const char *name, int qtype, int quiet) {
  u8 q[512];
  int n = build_query(q, sizeof q, name, qtype);
  if (n < 0) return -1;
  struct sockaddr_in dst;
  memset(&dst, 0, sizeof dst);
  dst.sin_family = AF_INET;
  dst.sin_port = htons(MDNS_PORT);
  dst.sin_addr.s_addr = dst_addr;
  int sent = sendto(s, q, n, 0, (struct sockaddr*)&dst, sizeof dst);
  if (sent < 0) {
    if (!quiet) {
      const u8 *a = (const u8*)&dst_addr;
      log_printf("mdns: sendto %u.%u.%u.%u failed errno=%d",
                 a[0], a[1], a[2], a[3], errno);
    }
    return -1;
  }
  return 0;
}

int mdns_find_sendspin(mdns_result_t *r, int timeout_ms, const char *hint_host) {
  memset(r, 0, sizeof *r);
  ctx_t c;
  memset(&c, 0, sizeof c);

  int s = socket(AF_INET, SOCK_DGRAM, 0);
  if (s < 0) { log_printf("mdns: socket failed errno=%d", errno); return -1; }

  u32 hint = 0;
  if (hint_host && hint_host[0]) {
    hint = inet_addr(hint_host);
    if (hint == INADDR_NONE) hint = 0;
  }
  u32 mcast = inet_addr(MDNS_ADDR);

  s64 start = now_us();
  s64 deadline = start + (s64)timeout_ms * 1000;
  s64 next_send = 0;
  int logged_port = 0, logged_reply = 0;
  int sweep_host = 1, sweep_started = 0;
  u32 local_addr = 0;
  int rc = -1;

  while (now_us() < deadline) {
    /* Stage 1+2: unicast to the hint, and multicast. Retry every 700 ms. */
    if (now_us() >= next_send) {
      int need_a = (c.have_srv && !c.have_a);
      const char *nm = need_a ? c.target : SVC;
      int qt = need_a ? 1 : 12;
      if (hint) send_query(s, hint, nm, qt, 0);
      send_query(s, mcast, nm, qt, 0);
      log_printf("mdns: query %s (%s) hint=%s", nm, need_a ? "A" : "PTR",
                 hint ? hint_host : "none");
      next_send = now_us() + 700000;

      if (!logged_port) {
        logged_port = 1;
        struct sockaddr_in me;
        socklen_t ml = sizeof me;
        if (getsockname(s, (struct sockaddr*)&me, &ml) == 0) {
          local_addr = me.sin_addr.s_addr;
          const u8 *a = (const u8*)&local_addr;
          log_printf("mdns: local %u.%u.%u.%u port %u (legacy needs != 5353)",
                     a[0], a[1], a[2], a[3], (unsigned)ntohs(me.sin_port));
        } else {
          log_printf("mdns: getsockname failed errno=%d", errno);
        }
      }
    }

    /* Stage 3: after 1.5 s with no answer, sweep the local /24 by unicast. */
    if (!sweep_started && !c.have_srv && now_us() - start > 1500000 && local_addr) {
      sweep_started = 1;
      sweep_host = 1;
      log_printf("mdns: no answer yet, sweeping local /24 by unicast");
    }
    if (sweep_started && sweep_host <= 254) {
      for (int k = 0; k < 32 && sweep_host <= 254; k++, sweep_host++) {
        u32 a = local_addr;
        ((u8*)&a)[3] = (u8)sweep_host;      /* network-order last octet */
        if (a == local_addr || a == hint) continue;
        send_query(s, a, SVC, 12, 1);
      }
    }

    struct pollfd pf;
    pf.fd = s; pf.events = POLLIN; pf.revents = 0;
    int pr = poll(&pf, 1, 60);
    if (pr <= 0 || !(pf.revents & POLLIN)) continue;

    u8 pkt[1500];
    struct sockaddr_in from;
    socklen_t fl = sizeof from;
    int n = recvfrom(s, pkt, sizeof pkt, 0, (struct sockaddr*)&from, &fl);
    if (n < 12) continue;
    if (!logged_reply) {
      logged_reply = 1;
      const u8 *fa = (const u8*)&from.sin_addr;
      log_printf("mdns: reply %d B from %u.%u.%u.%u", n, fa[0], fa[1], fa[2], fa[3]);
    }
    parse_response(pkt, n, &c);

    if (c.have_srv && c.have_a && c.port > 0) {
      const u8 *a = (const u8*)&c.addr;
      snprintf(r->host, sizeof r->host, "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
      r->port = c.port;
      snprintf(r->path, sizeof r->path, "%s", c.path[0] ? c.path : "/sendspin");
      if (c.name[0]) snprintf(r->name, sizeof r->name, "%s", c.name);
      else snprintf(r->name, sizeof r->name, "%s", r->host);
      log_printf("mdns: %s -> %s:%d%s", r->name, r->host, r->port, r->path);
      rc = 0;
      break;
    }
    /* got SRV but no A: ask for the address immediately */
    if (c.have_srv && !c.have_a) next_send = 0;
  }

  close(s);
  if (rc < 0)
    log_printf("mdns: no server in %d ms (ptr=%d srv=%d a=%d sweep=%d reply=%d)",
               timeout_ms, c.have_ptr, c.have_srv, c.have_a,
               sweep_started, logged_reply);
  return rc;
}