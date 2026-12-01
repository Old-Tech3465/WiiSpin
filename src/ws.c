#include "ws.h"
#include "crypto.h"
#include "b64.h"
#include "sha1.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>

#ifndef INADDR_NONE
#define INADDR_NONE 0xffffffffUL
#endif

#define GUID "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
#define WS_CONNECT_TIMEOUT_MS 5000
#define WS_IO_TIMEOUT_MS      5000

static u8 tx[WS_MAX_MSG + 14];   /* net thread only */

static int send_all(ws_client *w, const u8 *p, u32 n) {
  s64 deadline = now_us() + (s64)WS_IO_TIMEOUT_MS * 1000;
  while (n) {
    if (w->cancel && *w->cancel) { w->closed = 1; return -1; }
    int s = send(w->fd, p, n, 0);
    if (s > 0) {
      p += s; n -= (u32)s;
      continue;
    }
    if (s < 0 && errno == EINTR) continue;
    if (s < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      if (now_us() >= deadline) { w->closed = 1; return -1; }
      struct pollfd pf; pf.fd = w->fd; pf.events = POLLOUT; pf.revents = 0;
      int rc = poll(&pf, 1, 100);
      if (rc < 0 && errno == EINTR) continue;
      if (rc < 0 || (rc > 0 && (pf.revents & (POLLERR | POLLHUP | POLLNVAL)))) {
        w->closed = 1;
        return -1;
      }
      continue;
    }
    w->closed = 1;
    return -1;
  }
  return 0;
}

static int fail(ws_client *w) { w->closed = 1; return -1; }

static int ci_find(const char *hay, const char *needle) {
  int nl = strlen(needle);
  for (int i = 0; hay[i]; i++) {
    int k = 0;
    while (k < nl && hay[i+k]) {
      char a = hay[i+k], b = needle[k];
      if (a >= 'A' && a <= 'Z') a += 32;
      if (b >= 'A' && b <= 'Z') b += 32;
      if (a != b) break;
      k++;
    }
    if (k == nl) return i;
  }
  return -1;
}

static int ws_ctrl(ws_client *w) {
  if (w->opcode == 9) {           /* ping -> pong */
    u8 hdr[6]; u8 mask[4]; rand_bytes(mask, 4);
    hdr[0] = 0x8A; hdr[1] = 0x80 | (u8)w->pay_len;
    memcpy(hdr + 2, mask, 4);
    if (send_all(w, hdr, 6) < 0) return -1;
    for (u32 i = 0; i < w->pay_len; i++) tx[i] = w->ctrl[i] ^ mask[i & 3];
    return send_all(w, tx, (u32)w->pay_len);
  }
  if (w->opcode == 8) {           /* close: echo best-effort */
    u8 hdr[6] = {0x88, 0x80, 0, 0, 0, 0};
    send_all(w, hdr, 6);
    w->closed = 1;
    return -1;
  }
  return 0;                       /* pong: ignore */
}

static int ws_feed(ws_client *w, const u8 *p, u32 n) {
  for (u32 i = 0; i < n; i++) {
    u8 b = p[i];
    switch (w->state) {
    case 0:
      if (b & 0x70) return fail(w);
      w->fin = b & 0x80; w->opcode = b & 0x0F;
      w->state = 1;
      break;
    case 1: {
      if (b & 0x80) return fail(w);            /* server frames must be unmasked */
      u64 l = b & 0x7F;
      if (w->opcode >= 8) {
        if (l > 125 || !w->fin) return fail(w);
        w->pay_len = l; w->pay_got = 0; w->state = 3;
        if (l == 0) { if (ws_ctrl(w) < 0) return -1; w->state = 0; }
      } else if (l == 126) { w->len_need = 2; w->len_bytes = 0; w->state = 2; }
      else if (l == 127)   { w->len_need = 8; w->len_bytes = 0; w->state = 2; }
      else { w->pay_len = l; w->pay_got = 0; w->state = 3; }
      break;
    }
    case 2:
      w->len_buf[w->len_bytes++] = b;
      if (w->len_bytes == w->len_need) {
        u64 l = 0;
        for (int k = 0; k < w->len_need; k++) l = (l << 8) | w->len_buf[k];
        w->pay_len = l; w->pay_got = 0; w->state = 3;
      }
      break;
    case 3:
      if (w->opcode >= 8) w->ctrl[w->pay_got] = b;
      else {
        if (w->msg_len >= WS_MAX_MSG) return fail(w);
        w->msg[w->msg_len++] = b;
      }
      w->pay_got++;
      if (w->pay_got == w->pay_len) {
        if (w->opcode >= 8) {
          if (ws_ctrl(w) < 0) return -1;
        } else {
          int op = w->opcode ? w->opcode : w->frag_opcode;
          if (w->opcode == 0 && !w->in_fragment) return fail(w);
          if (w->opcode == 1 || w->opcode == 2) {
            if (w->in_fragment) return fail(w);
            w->frag_opcode = w->opcode;
          }
          if (w->fin) {
            w->in_fragment = 0;
            w->msg[w->msg_len] = 0;
            if (op == 1 && w->on_text) w->on_text(w->ctx, (char*)w->msg, w->msg_len);
            else if (op == 2 && w->on_binary) w->on_binary(w->ctx, w->msg, w->msg_len);
            else return fail(w);
            w->msg_len = 0;
            if (w->closed) return -1;
          } else w->in_fragment = 1;
        }
        w->state = 0;
      }
      break;
    }
  }
  return 0;
}

static int ws_send_frame(ws_client *w, int opcode, const u8 *data, u32 len) {
  LWP_MutexLock(w->send_mu);
  int rc = -1;
  if (w->closed) goto out;
  u8 hdr[14]; u32 hl = 0;
  hdr[hl++] = 0x80 | (u8)opcode;
  if (len < 126) hdr[hl++] = 0x80 | (u8)len;
  else if (len < 65536) {
    hdr[hl++] = 0x80 | 126; hdr[hl++] = (u8)(len >> 8); hdr[hl++] = (u8)len;
  } else {
    hdr[hl++] = 0x80 | 127;
    for (int i = 7; i >= 0; i--) hdr[hl++] = (u8)((u64)len >> (8 * i));
  }
  u8 mask[4]; rand_bytes(mask, 4);
  memcpy(hdr + hl, mask, 4); hl += 4;
  if (send_all(w, hdr, hl) < 0) goto out;
  u32 off = 0;
  while (off < len) {
    u32 chunk = len - off; if (chunk > 4096) chunk = 4096;
    for (u32 k = 0; k < chunk; k++) tx[k] = data[off + k] ^ mask[(off + k) & 3];
    if (send_all(w, tx, chunk) < 0) goto out;
    off += chunk;
  }
  rc = 0;
out:
  LWP_MutexUnlock(w->send_mu);
  return rc;
}

int ws_send_text(ws_client *w, const char *s) { return ws_send_frame(w, 1, (const u8*)s, strlen(s)); }
int ws_send_binary(ws_client *w, const u8 *d, u32 n) { return ws_send_frame(w, 2, d, n); }

int ws_poll(ws_client *w, int timeout_ms) {
  if (w->closed) return -1;
  int first = 1;
  for (int iter = 0; iter < 64; iter++) {
    struct pollfd pf; pf.fd = w->fd; pf.events = POLLIN; pf.revents = 0;
    int rc = poll(&pf, 1, first ? timeout_ms : 0);
    first = 0;
    if (rc < 0 && errno == EINTR) continue;
    if (rc < 0) return fail(w);
    if (rc == 0) break;
    if (pf.revents & (POLLERR | POLLHUP | POLLNVAL)) return fail(w);
    int n = recv(w->fd, w->rx, sizeof w->rx, 0);
    if (n < 0 && errno == EINTR) continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
    if (n <= 0) return fail(w);
    if (ws_feed(w, w->rx, (u32)n) < 0) return -1;
  }
  return 0;
}

void ws_close(ws_client *w) {
  if (w->fd >= 0) { shutdown(w->fd, SHUT_RDWR); close(w->fd); w->fd = -1; }
  w->closed = 1;
}

int ws_connect(ws_client *w, const char *url) {
  w->fd = -1; w->closed = 1;
  w->state = w->msg_len = w->in_fragment = w->frag_opcode = 0;
  if (strncmp(url, "ws://", 5)) return -1;   /* spec mandates plain ws:// (Noise inside) */
  const char *h = url + 5, *slash = strchr(h, '/'), *colon = strchr(h, ':');
  if (colon && slash && colon > slash) colon = NULL;
  int hlen = (int)((slash ? slash : h + strlen(h)) - h);
  if (colon) hlen = (int)(colon - h);
  if (hlen <= 0 || hlen >= (int)sizeof w->host) return -1;
  memcpy(w->host, h, hlen); w->host[hlen] = 0;
  w->port = 80;
  if (colon) {
    const char *p = colon + 1;
    const char *end = slash ? slash : h + strlen(h);
    if (p == end) return -1;
    int port = 0;
    for (; p < end; p++) {
      if (*p < '0' || *p > '9') return -1;
      int digit = *p - '0';
      if (port > (65535 - digit) / 10) return -1;
      port = port * 10 + digit;
    }
    if (port == 0) return -1;
    w->port = port;
  }
  const char *path = slash ? slash : "/";
  size_t path_len = strlen(path);
  if (path_len >= sizeof w->path) return -1;
  memcpy(w->path, path, path_len + 1);

  u32 addr = inet_addr(w->host);
  if (addr == INADDR_NONE) {
    struct hostent *he = gethostbyname(w->host);   /* numeric IPs skip this */
    if (!he || !he->h_addr_list[0]) return -1;
    memcpy(&addr, he->h_addr_list[0], 4);
  }
  struct sockaddr_in sa; memset(&sa, 0, sizeof sa);
  sa.sin_family = AF_INET; sa.sin_port = htons((u16)w->port);
  memcpy(&sa.sin_addr, &addr, 4);

  w->fd = socket(AF_INET, SOCK_STREAM, 0);
  if (w->fd < 0) return -1;

  /* Bounded, cancellable connect: a dead host must not freeze the player. */
  int fl = fcntl(w->fd, F_GETFL, 0);
  if (fl < 0 || fcntl(w->fd, F_SETFL, fl | O_NONBLOCK) < 0) { ws_close(w); return -1; }
  int crc = connect(w->fd, (struct sockaddr*)&sa, sizeof sa);
  if (crc < 0) {
    if (errno != EINPROGRESS && errno != EWOULDBLOCK && errno != EAGAIN) {
      ws_close(w); return -1;
    }
    s64 cdeadline = now_us() + (s64)WS_CONNECT_TIMEOUT_MS * 1000;
    int done = 0;
    while (now_us() < cdeadline) {
      if (w->cancel && *w->cancel) { ws_close(w); return -1; }
      struct pollfd pf; pf.fd = w->fd; pf.events = POLLOUT; pf.revents = 0;
      int pr = poll(&pf, 1, 100);
      if (pr < 0 && errno == EINTR) continue;
      if (pr < 0) { ws_close(w); return -1; }
      if (pr == 0) continue;
      int err = -1; socklen_t el = sizeof err;
      if (getsockopt(w->fd, SOL_SOCKET, SO_ERROR, &err, &el) < 0 || err != 0) {
        ws_close(w); return -1;
      }
      done = 1; break;
    }
    if (!done) { ws_close(w); return -1; }
  }
  w->closed = 0;

  u8 keyraw[16]; char key[25];
  rand_bytes(keyraw, 16); b64std_encode(keyraw, 16, key);
  int n = snprintf((char*)tx, sizeof tx,
    "GET %s HTTP/1.1\r\nHost: %s:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
    "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n",
    w->path, w->host, w->port, key);
  if (send_all(w, (u8*)tx, n) < 0) { ws_close(w); return -1; }

  /* read HTTP response headers */
  u32 got = 0; s64 deadline = now_us() + 10000000;
  int hdr_end = -1;
  while (now_us() < deadline && got < sizeof w->rx - 1) {
    if (w->cancel && *w->cancel) { ws_close(w); return -1; }
    struct pollfd pf; pf.fd = w->fd; pf.events = POLLIN; pf.revents = 0;
    int pr = poll(&pf, 1, 100);
    if (pr < 0 && errno == EINTR) continue;
    if (pr < 0) break;
    if (pr == 0) continue;
    if (pf.revents & (POLLERR | POLLHUP | POLLNVAL)) break;
    if (!(pf.revents & POLLIN)) continue;
    int r = recv(w->fd, w->rx + got, sizeof w->rx - 1 - got, 0);
    if (r < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
      continue;
    if (r <= 0) break;
    got += r; w->rx[got] = 0;
    char *e = strstr((char*)w->rx, "\r\n\r\n");
    if (e) { hdr_end = (int)(e - (char*)w->rx) + 4; break; }
  }
  if (hdr_end < 0) { ws_close(w); return -1; }
  char *status_end = strstr((char*)w->rx, "\r\n");
  if (!status_end ||
      strncmp((char*)w->rx, "HTTP/1.1 101 ", 13) != 0) {
    ws_close(w); return -1;
  }

  /* verify Sec-WebSocket-Accept */
  int pos = ci_find((char*)w->rx, "sec-websocket-accept:");
  if (pos < 0 || pos + 21 > hdr_end) { ws_close(w); return -1; }
  char *v = (char*)w->rx + pos + 21;
  while (*v == ' ') v++;
  char *ve = strstr(v, "\r\n");
  if (!ve || ve > (char*)w->rx + hdr_end) { ws_close(w); return -1; }
  *ve = 0;
  SHA1_CTX sc; u8 digest[20]; char expect[32];
  sha1_init(&sc);
  sha1_update(&sc, (BYTE*)key, strlen(key));
  sha1_update(&sc, (BYTE*)GUID, strlen(GUID));
  sha1_final(&sc, digest);
  b64std_encode(digest, 20, expect);
  int ok = !strcmp(v, expect);
  *ve = '\r';
  if (!ok) { ws_close(w); return -1; }

  if (got > (u32)hdr_end && ws_feed(w, w->rx + hdr_end, got - hdr_end) < 0) { ws_close(w); return -1; }
  return 0;
}