#include "art.h"
#include "log.h"
#include <mutex.h>

#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#include "stb_image.h"

/* Standard 16-colour ANSI palette as RGB. */
static const u8 PAL[16][3] = {
  {  0,  0,  0}, {170,  0,  0}, {  0,170,  0}, {170, 85,  0},
  {  0,  0,170}, {170,  0,170}, {  0,170,170}, {170,170,170},
  { 85, 85, 85}, {255, 85, 85}, { 85,255, 85}, {255,255, 85},
  { 85, 85,255}, {255, 85,255}, { 85,255,255}, {255,255,255}
};

static const int BAYER[4][4] = {
  { -8,  0, -6,  2 },
  {  4, -4,  6, -2 },
  { -5,  3, -7,  1 },
  {  7, -1,  5, -3 }
};

static u8 xfer[ART_MAX_BYTES];
static int in_flight, channel, discard;
static u32 total_size, got;

static u8 cur_small[ART_COLS_SMALL * ART_ROWS_SMALL];
static u8 cur_big[ART_COLS_BIG * ART_ROWS_BIG];
static u8 pend_small[ART_COLS_SMALL * ART_ROWS_SMALL];
static u8 pend_big[ART_COLS_BIG * ART_ROWS_BIG];
static int cur_valid, pend_valid, pend_clear;
static s64 pend_us;

static u32 rx_images, rx_bytes, dropped;
static int active, flip_rows = 1;
static mutex_t art_mu;
static int mu_ok;

static u32 be32(const u8 *p) {
  return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}

static int clamp8(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }

static u8 nearest(int r, int g, int b) {
  int best = 0, bd = 1 << 30;
  for (int i = 0; i < 16; i++) {
    int dr = r - PAL[i][0], dg = g - PAL[i][1], db = b - PAL[i][2];
    int dd = dr * dr + dg * dg + db * db;
    if (dd < bd) { bd = dd; best = i; }
  }
  return (u8)best;
}

/* Box-filter the source into a cols x rows grid of palette indices.
   flip_rows inverts the vertical mapping (observed inverted on hardware). */
static void resample(const u8 *px, int w, int h, int cols, int rows, u8 *out) {
  for (int cy = 0; cy < rows; cy++) {
    int sy = flip_rows ? (rows - 1 - cy) : cy;
    int y0 = sy * h / rows, y1 = (sy + 1) * h / rows;
    if (y1 <= y0) y1 = y0 + 1;
    if (y1 > h) y1 = h;
    for (int cx = 0; cx < cols; cx++) {
      int x0 = cx * w / cols, x1 = (cx + 1) * w / cols;
      if (x1 <= x0) x1 = x0 + 1;
      if (x1 > w) x1 = w;
      u32 sr = 0, sg = 0, sb = 0, cnt = 0;
      for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
          const u8 *q = px + (y * w + x) * 3;
          sr += q[0]; sg += q[1]; sb += q[2]; cnt++;
        }
      }
      if (!cnt) cnt = 1;
      int d = BAYER[cy & 3][cx & 3];
      out[cy * cols + cx] = nearest(clamp8((int)(sr / cnt) + d),
                                    clamp8((int)(sg / cnt) + d),
                                    clamp8((int)(sb / cnt) + d));
    }
  }
}

/* Net thread, outside the mutex: decode once, produce both grids. */
static int decode_image(const u8 *buf, u32 len, u8 *small, u8 *big) {
  int w = 0, h = 0, n = 0;
  unsigned char *px = stbi_load_from_memory(buf, (int)len, &w, &h, &n, 3);
  if (!px) return -1;
  if (w < 1 || h < 1) { stbi_image_free(px); return -1; }
  resample(px, w, h, ART_COLS_SMALL, ART_ROWS_SMALL, small);
  resample(px, w, h, ART_COLS_BIG, ART_ROWS_BIG, big);
  stbi_image_free(px);
  return 0;
}

void art_init(void) {
  if (!mu_ok) { LWP_MutexInit(&art_mu, false); mu_ok = 1; }
  art_reset();
}

void art_set_flip(int flip) {
  LWP_MutexLock(art_mu);
  flip_rows = flip ? 1 : 0;
  cur_valid = 0; pend_valid = 0;      /* force a fresh decode of the next image */
  LWP_MutexUnlock(art_mu);
  log_printf("art: vertical flip = %d", flip_rows);
}

void art_reset(void) {
  if (!mu_ok) return;
  LWP_MutexLock(art_mu);
  in_flight = 0; channel = 0; discard = 0; total_size = 0; got = 0;
  cur_valid = 0; pend_valid = 0; pend_clear = 0; pend_us = 0;
  rx_images = 0; rx_bytes = 0; dropped = 0; active = 0;
  memset(cur_small, 0, sizeof cur_small);
  memset(cur_big, 0, sizeof cur_big);
  LWP_MutexUnlock(art_mu);
}

void art_stream_start(void) {
  if (!mu_ok) return;
  LWP_MutexLock(art_mu);
  active = 1;
  LWP_MutexUnlock(art_mu);
  log_printf("art: stream start (%dx%d / %dx%d cells, %dx%d px requested)",
             ART_COLS_SMALL, ART_ROWS_SMALL, ART_COLS_BIG, ART_ROWS_BIG,
             ART_REQ_PX, ART_REQ_PX);
}

void art_stream_end(void) {
  if (!mu_ok) return;
  LWP_MutexLock(art_mu);
  active = 0; in_flight = 0; cur_valid = 0; pend_valid = 0;
  LWP_MutexUnlock(art_mu);
  log_printf("art: stream end");
}

void art_clear_pending(void) {
  if (!mu_ok) return;
  LWP_MutexLock(art_mu);
  in_flight = 0; pend_valid = 0;
  LWP_MutexUnlock(art_mu);
}

int art_active(void) {
  if (!mu_ok) return 0;
  LWP_MutexLock(art_mu);
  int a = active;
  LWP_MutexUnlock(art_mu);
  return a;
}

int art_palette_luma(int idx) {
  if (idx < 0 || idx > 15) return 0;
  return (PAL[idx][0] * 30 + PAL[idx][1] * 59 + PAL[idx][2] * 11) / 100;
}

int art_message(int type, s64 local_us, const u8 *p, u32 len) {
  if (!mu_ok) return 0;
  if (len < 1 || len > 65518) return -1;
  u8 flags = p[0];
  if (flags & 0xFC) return -1;
  if ((flags & 3) == 3) return -1;
  int ch = type - 8;

  int do_decode = 0, too_big = 0;
  u32 dlen = 0, big = 0;
  s64 dus = 0;

  LWP_MutexLock(art_mu);
  if (flags & 2) {                          /* announce */
    if (len != 13 || in_flight) { LWP_MutexUnlock(art_mu); return -1; }
    total_size = be32(p + 9);
    channel = ch;
    got = 0;
    pend_us = local_us;
    pend_valid = 0;
    discard = (total_size > ART_MAX_BYTES);
    if (total_size == 0) {
      pend_clear = 1; pend_valid = 1; in_flight = 0;
    } else {
      pend_clear = 0; in_flight = 1;
    }
  } else if (flags & 1) {                   /* cancel */
    if (len != 1) { LWP_MutexUnlock(art_mu); return -1; }
    in_flight = 0; pend_valid = 0;
  } else {                                  /* part */
    if (!in_flight || ch != channel) { LWP_MutexUnlock(art_mu); return -1; }
    u32 n = len - 1;
    if (got + n > total_size) { LWP_MutexUnlock(art_mu); return -1; }
    if (!discard) memcpy(xfer + got, p + 1, n);
    got += n;
    rx_bytes += n;
    if (got == total_size) {
      in_flight = 0;
      if (!discard) { do_decode = 1; dlen = got; dus = pend_us; }
      else { dropped++; too_big = 1; big = total_size; }
    }
  }
  LWP_MutexUnlock(art_mu);

  if (do_decode) {
    u8 sm[ART_COLS_SMALL * ART_ROWS_SMALL];
    u8 bg[ART_COLS_BIG * ART_ROWS_BIG];
    if (decode_image(xfer, dlen, sm, bg) == 0) {
      LWP_MutexLock(art_mu);
      memcpy(pend_small, sm, sizeof sm);
      memcpy(pend_big, bg, sizeof bg);
      pend_valid = 1; pend_clear = 0; pend_us = dus;
      rx_images++;
      LWP_MutexUnlock(art_mu);
      log_printf("art: image ready (%lu B), due in %lld ms",
                 (unsigned long)dlen, (long long)((dus - now_us()) / 1000));
    } else {
      LWP_MutexLock(art_mu); dropped++; LWP_MutexUnlock(art_mu);
      log_printf("art: decode failed (%lu B)", (unsigned long)dlen);
    }
  }
  if (too_big)
    log_printf("art: image too large (%lu B), discarded", (unsigned long)big);
  return 0;
}

void art_tick(void) {
  if (!mu_ok) return;
  s64 now = now_us();
  int promoted = 0, cleared = 0;
  LWP_MutexLock(art_mu);
  if (pend_valid && now >= pend_us) {
    if (pend_clear) { cur_valid = 0; cleared = 1; }
    else {
      memcpy(cur_small, pend_small, sizeof cur_small);
      memcpy(cur_big, pend_big, sizeof cur_big);
      cur_valid = 1; promoted = 1;
    }
    pend_valid = 0;
  }
  LWP_MutexUnlock(art_mu);
  if (promoted) log_printf("art: displayed");
  if (cleared)  log_printf("art: cleared");
}

void art_get(art_view_t *out) {
  if (!mu_ok) { memset(out, 0, sizeof *out); return; }
  LWP_MutexLock(art_mu);
  out->valid = cur_valid;
  memcpy(out->small, cur_small, sizeof cur_small);
  memcpy(out->big, cur_big, sizeof cur_big);
  out->rx_images = rx_images;
  out->rx_bytes = rx_bytes;
  out->dropped = dropped;
  LWP_MutexUnlock(art_mu);
}