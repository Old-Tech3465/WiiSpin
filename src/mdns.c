#include "mdns.h"
#include "log.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <strings.h>
#include <errno.h>

#ifndef INADDR_NONE
#define INADDR_NONE 0xffffffffUL
#endif

#define MDNS_ADDR "224.0.0.251"
#define MDNS_PORT 5353
#define SVC       "_sendspin-server._tcp.local"
#define QUERY_ID  0x1234
#define SPIN_PORT 8927          /* spec-recommended Sendspin server port */
#define BATCH     6             /* concurrent TCP probes (lwIP conn limit) */
#define HINT_TIMEOUT_US 1500000 /* bounded hint probe: a dead host must not hang */

typedef struct {
  char instance[256], target[256];
  int  port;
  char path[128], name[64];
  u32  addr;
  int  have_ptr, have_srv, have_a;
} ctx_t;

/* ---------- DNS helpers ---------- */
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
  q[5] = 1;
  int off = put_name(q, cap, 12, name);
  if (off < 0 || off + 4 > cap) return -1;
  q[off++] = 0; q[off++] = (u8)qtype;
  q[off++] = 0; q[off++] = 1;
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

static void fill_from_ctx(mdns_result_t *r, const ctx_t *c) {
  const u8 *a = (const u8*)&c->addr;
  snprintf(r->host, sizeof r->host, "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
  r->port = c->port;
  snprintf(r->path, sizeof r->path, "%s", c->path[0] ? c->path : "/sendspin");
  snprintf(r->name, sizeof r->name, "%s", c->name[0] ? c->name : r->host);
  r->via_mdns = 1;
}

/* ---------- stage 1: mDNS over UDP ---------- */
static int try_mdns(mdns_result_t *r, int budget_ms, u32 hint, u32 local,
                    mdns_poll_cb cb) {
  ctx_t c;
  memset(&c, 0, sizeof c);
  int s = socket(AF_INET, SOCK_DGRAM, 0);
  if (s < 0) { log_printf("mdns: UDP socket failed errno=%d", errno); return MDNS_NOTFOUND; }

  struct sockaddr_in la;
  memset(&la, 0, sizeof la);
  la.sin_family = AF_INET;
  la.sin_addr.s_addr = local ? local : htonl(INADDR_ANY);
  la.sin_port = 0;
  if (bind(s, (struct sockaddr*)&la, sizeof la) < 0)
    log_printf("mdns: bind failed errno=%d (continuing)", errno);

  struct sockaddr_in dst;
  memset(&dst, 0, sizeof dst);
  dst.sin_family = AF_INET;
  dst.sin_port = htons(MDNS_PORT);
  dst.sin_addr.s_addr = hint ? hint : inet_addr(MDNS_ADDR);

  u8 q[512];
  int qlen = build_query(q, sizeof q, SVC, 12);
  if (qlen < 0) { close(s); return MDNS_NOTFOUND; }

  int sent_ok = 0;
  if (connect(s, (struct sockaddr*)&dst, sizeof dst) == 0) {
    if (send(s, q, qlen, 0) == qlen) sent_ok = 1;
    else log_printf("mdns: connected send failed errno=%d", errno);
  } else {
    log_printf("mdns: UDP connect failed errno=%d", errno);
  }

  struct sockaddr_in mc;
  memset(&mc, 0, sizeof mc);
  mc.sin_family = AF_INET;
  mc.sin_port = htons(MDNS_PORT);
  mc.sin_addr.s_addr = inet_addr(MDNS_ADDR);
  if (sendto(s, q, qlen, 0, (struct sockaddr*)&mc, sizeof mc) == qlen) sent_ok = 1;
  else if (!sent_ok) log_printf("mdns: sendto failed errno=%d", errno);

  if (!sent_ok) {
    log_printf("mdns: UDP unavailable, switching to TCP discovery");
    close(s);
    return MDNS_NOTFOUND;
  }

  log_printf("mdns: query sent, listening %d ms", budget_ms);
  s64 deadline = now_us() + (s64)budget_ms * 1000;
  int rc = MDNS_NOTFOUND;
  while (now_us() < deadline) {
    int cbr = cb ? cb() : 0;
    if (cbr == 1) { close(s); return MDNS_CANCEL; }
    if (cbr == 2) { close(s); return MDNS_SKIP; }
    struct pollfd pf;
    pf.fd = s; pf.events = POLLIN; pf.revents = 0;
    if (poll(&pf, 1, 100) <= 0 || !(pf.revents & POLLIN)) continue;
    u8 pkt[1500];
    struct sockaddr_in from;
    socklen_t fl = sizeof from;
    int n = recvfrom(s, pkt, sizeof pkt, 0, (struct sockaddr*)&from, &fl);
    if (n < 12) continue;
    const u8 *fa = (const u8*)&from.sin_addr;
    log_printf("mdns: reply %d B from %u.%u.%u.%u", n, fa[0], fa[1], fa[2], fa[3]);
    parse_response(pkt, n, &c);
    if (c.have_srv && c.have_a && c.port > 0) {
      fill_from_ctx(r, &c);
      log_printf("mdns: %s -> %s:%d%s", r->name, r->host, r->port, r->path);
      rc = MDNS_OK;
      break;
    }
  }
  close(s);
  if (rc == MDNS_NOTFOUND)
    log_printf("mdns: no answer (ptr=%d srv=%d a=%d)", c.have_ptr, c.have_srv, c.have_a);
  return rc;
}

/* ---------- stage 2: TCP probe of port 8927 ---------- */
static int nb_socket(void) {
  int s = socket(AF_INET, SOCK_STREAM, 0);
  if (s < 0) return -1;
  int fl = fcntl(s, F_GETFL, 0);
  if (fl < 0 || fcntl(s, F_SETFL, fl | O_NONBLOCK) < 0) {
    close(s);
    return -1;
  }
  return s;
}

static void addr_in(struct sockaddr_in *sa, u32 addr, int port) {
  memset(sa, 0, sizeof *sa);
  sa->sin_family = AF_INET;
  sa->sin_port = htons((u16)port);
  sa->sin_addr.s_addr = addr;
}

/* Bounded, cancellable hint probe (was a blocking connect() that hung on a
 * dead host). Returns 0 found, -1 not, MDNS_CANCEL or MDNS_SKIP. */
static int tcp_probe_hint(u32 addr, int port, s64 deadline, mdns_poll_cb cb) {
  int s = nb_socket();
  if (s < 0) return -1;
  struct sockaddr_in sa;
  addr_in(&sa, addr, port);
  int rc = connect(s, (struct sockaddr*)&sa, sizeof sa);
  if (rc == 0) { close(s); return 0; }
  if (errno != EINPROGRESS && errno != EWOULDBLOCK && errno != EAGAIN) {
    close(s);
    return -1;
  }
  while (now_us() < deadline) {
    int cbr = cb ? cb() : 0;
    if (cbr == 1) { close(s); return MDNS_CANCEL; }
    if (cbr == 2) { close(s); return MDNS_SKIP; }
    struct pollfd pf;
    pf.fd = s; pf.events = POLLOUT; pf.revents = 0;
    int pr = poll(&pf, 1, 100);
    if (pr > 0) {
      int err = -1; socklen_t el = sizeof err;
      getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &el);
      close(s);
      return err == 0 ? 0 : -1;
    }
  }
  close(s);
  return -1;
}

static void fill_from_tcp(mdns_result_t *r, u32 addr) {
  const u8 *a = (const u8*)&addr;
  snprintf(r->host, sizeof r->host, "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
  r->port = SPIN_PORT;
  snprintf(r->path, sizeof r->path, "/sendspin");
  snprintf(r->name, sizeof r->name, "Sendspin @ %.52s", r->host);
  r->via_mdns = 0;
  log_printf("tcp discovery: %s:%d%s (port/path assumed)", r->host, r->port, r->path);
}

static int tcp_discover(mdns_result_t *r, s64 deadline, u32 hint, u32 local,
                        mdns_poll_cb cb) {
  if (hint) {
    s64 hd = now_us() + HINT_TIMEOUT_US;
    if (hd > deadline) hd = deadline;
    int rc = tcp_probe_hint(hint, SPIN_PORT, hd, cb);
    if (rc == 0) { fill_from_tcp(r, hint); return MDNS_OK; }
    if (rc == MDNS_CANCEL || rc == MDNS_SKIP) return rc;
    log_printf("tcp discovery: hint host not listening on %d", SPIN_PORT);
  }
  if (!local) {
    log_printf("tcp discovery: no local IP, cannot sweep");
    return MDNS_NOTFOUND;
  }
  const u8 *lb = (const u8*)&local;
  int self_last = lb[3];
  log_printf("tcp discovery: sweeping %u.%u.%u.1-254 port %d", lb[0], lb[1], lb[2], SPIN_PORT);
  int host = 1;
  while (host <= 254 && now_us() < deadline) {
    int cbr = cb ? cb() : 0;
    if (cbr == 1) return MDNS_CANCEL;
    if (cbr == 2) return MDNS_SKIP;
    int socks[BATCH];
    u32 addrs[BATCH];
    int n = 0;
    for (; n < BATCH && host <= 254; host++) {
      if (host == self_last) continue;
      u32 a = local;
      ((u8*)&a)[3] = (u8)host;
      if (a == hint) continue;
      int s = nb_socket();
      if (s < 0) continue;
      struct sockaddr_in sa;
      addr_in(&sa, a, SPIN_PORT);
      int rc = connect(s, (struct sockaddr*)&sa, sizeof sa);
      if (rc == 0) {
        close(s);
        for (int k = 0; k < n; k++) close(socks[k]);
        fill_from_tcp(r, a);
        return MDNS_OK;
      }
      if (errno == EINPROGRESS || errno == EWOULDBLOCK || errno == EAGAIN) {
        socks[n] = s;
        addrs[n] = a;
        n++;
      } else {
        close(s);
      }
    }
    if (n == 0) continue;
    struct pollfd pf[BATCH];
    for (int k = 0; k < n; k++) {
      pf[k].fd = socks[k];
      pf[k].events = POLLOUT;
      pf[k].revents = 0;
    }
    poll(pf, n, 150);
    int found = -1;
    for (int k = 0; k < n; k++) {
      int err = -1;
      socklen_t el = sizeof err;
      if (getsockopt(socks[k], SOL_SOCKET, SO_ERROR, &err, &el) == 0 && err == 0)
        found = k;
      close(socks[k]);
    }
    if (found >= 0) {
      fill_from_tcp(r, addrs[found]);
      return MDNS_OK;
    }
  }
  log_printf("tcp discovery: nothing listening on port %d", SPIN_PORT);
  return MDNS_NOTFOUND;
}

int mdns_find_sendspin(mdns_result_t *r, int timeout_ms,
                       const char *hint_host, const char *local_ip,
                       mdns_poll_cb cb) {
  memset(r, 0, sizeof *r);
  u32 hint = 0, local = 0;
  if (hint_host && hint_host[0]) {
    hint = inet_addr(hint_host);
    if (hint == INADDR_NONE) hint = 0;
  }
  if (local_ip && local_ip[0]) {
    local = inet_addr(local_ip);
    if (local == INADDR_NONE) local = 0;
  }
  s64 deadline = now_us() + (s64)timeout_ms * 1000;
  int rc = try_mdns(r, 1200, hint, local, cb);
  if (rc != MDNS_NOTFOUND) return rc;   /* OK, CANCEL or SKIP */
  return tcp_discover(r, deadline, hint, local, cb);
}