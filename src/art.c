#include "art.h"
#include "log.h"
#include <mutex.h>
#include <cache.h>

#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#include "stb_image.h"

/* 16-colour ANSI palette, kept only for the retro text fallbacks. */
static const u8 PAL[16][3] = {
  {  0,  0,  0}, {170,  0,  0}, {  0,170,  0}, {170, 85,  0},
  {  0,  0,170}, {170,  0,170}, {  0,170,170}, {170,170,170},
  { 85, 85, 85}, {255, 85, 85}, { 85,255, 85}, {255,255, 85},
  { 85, 85,255}, {255, 85,255}, { 85,255,255}, {255,255,255}
};

/* Ordered dither, scaled per channel bit depth. */
static const int BAYER[4][4] = {
  { -8,  0, -6,  2 },
  {  4, -4,  6, -2 },
  { -5,  3, -7,  1 },
  {  7, -1,  5, -3 }
};

static u8 xfer[ART_MAX_BYTES];
static u8 img_cur[ART_SRC_MAX * ART_SRC_MAX * 3];
static u8 img_pend[ART_SRC_MAX * ART_SRC_MAX * 3];
static int cur_w, cur_h, pend_w, pend_h;
static int cur_valid, pend_valid, pend_clear;
static s64 pend_us;
static u8 cur_avg[3], pend_avg[3];
static u8 cur_cell[ART_CELL_COLS * ART_CELL_ROWS];
static u8 pend_cell[ART_CELL_COLS * ART_CELL_ROWS];

static int in_flight, channel, discard;
static u32 total_size, got;
static u32 rx_images, rx_bytes, dropped;
static int active;

static int mode = ART_MODE_PIXELS;
static int dither_on = 1;
static int frame_on = 1;

static void *fb_ptr;
static int fb_stride, fb_w, fb_h, fb_bpp;

static mutex_t art_mu;
static int mu_ok;

static u32 be32(const u8 *p) {
  return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}
static int clamp8(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }

static u8 nearest_pal(int r, int g, int b) {
  int best = 0, bd = 1 << 30;
  for (int i = 0; i < 16; i++) {
    int dr = r - PAL[i][0], dg = g - PAL[i][1], db = b - PAL[i][2];
    int dd = dr * dr + dg * dg + db * db;
    if (dd < bd) { bd = dd; best = i; }
  }
  return (u8)best;
}

/* Box-filter average of a source rectangle. */
static void box_avg(const u8 *src, int sw, int sh,
                    int x0, int x1, int y0, int y1,
                    int *r, int *g, int *b) {
  if (x1 <= x0) x1 = x0 + 1;
  if (y1 <= y0) y1 = y0 + 1;
  if (x1 > sw) x1 = sw;
  if (y1 > sh) y1 = sh;
  u32 sr = 0, sg = 0, sb = 0, n = 0;
  for (int y = y0; y < y1; y++) {
    const u8 *row = src + (size_t)y * sw * 3;
    for (int x = x0; x < x1; x++) {
      const u8 *q = row + x * 3;
      sr += q[0]; sg += q[1]; sb += q[2]; n++;
    }
  }
  if (!n) n = 1;
  *r = (int)(sr / n); *g = (int)(sg / n); *b = (int)(sb / n);
}

/* Decode to RGB888 (downscaled if the server sent something oversized),
   then derive the average colour and the retro fallback grid. */
static int decode_image(const u8 *buf, u32 len, u8 *dst, int *dw, int *dh,
                        u8 avg[3], u8 *cells) {
  int w = 0, h = 0, n = 0;
  unsigned char *px = stbi_load_from_memory(buf, (int)len, &w, &h, &n, 3);
  if (!px) return -1;
  if (w < 1 || h < 1) { stbi_image_free(px); return -1; }

  int tw = w, th = h;
  if (tw > ART_SRC_MAX || th > ART_SRC_MAX) {
    /* preserve aspect while fitting inside ART_SRC_MAX */
    if (tw >= th) { th = (int)((s64)th * ART_SRC_MAX / tw); tw = ART_SRC_MAX; }
    else          { tw = (int)((s64)tw * ART_SRC_MAX / th); th = ART_SRC_MAX; }
    if (th < 1) th = 1;
    if (tw < 1) tw = 1;
  }

  u32 ar = 0, ag = 0, ab = 0, an = 0;
  for (int j = 0; j < th; j++) {
    int y0 = (int)((s64)j * h / th), y1 = (int)((s64)(j + 1) * h / th);
    for (int i = 0; i < tw; i++) {
      int x0 = (int)((s64)i * w / tw), x1 = (int)((s64)(i + 1) * w / tw);
      int r, g, b;
      box_avg(px, w, h, x0, x1, y0, y1, &r, &g, &b);
      u8 *o = dst + ((size_t)j * tw + i) * 3;
      o[0] = (u8)r; o[1] = (u8)g; o[2] = (u8)b;
      ar += (u32)r; ag += (u32)g; ab += (u32)b; an++;
    }
  }
  stbi_load_from_memory(0, 0, 0, 0, 0, 0); /* no-op guard, never called */
  stbi_image_free(px);

  if (!an) an = 1;
  avg[0] = (u8)(ar / an); avg[1] = (u8)(ag / an); avg[2] = (u8)(ab / an);

  for (int cy = 0; cy < ART_CELL_ROWS; cy++) {
    int y0 = cy * th / ART_CELL_ROWS, y1 = (cy + 1) * th / ART_CELL_ROWS;
    for (int cx = 0; cx < ART_CELL_COLS; cx++) {
      int x0 = cx * tw / ART_CELL_COLS, x1 = (cx + 1) * tw / ART_CELL_COLS;
      int r, g, b;
      box_avg(dst, tw, th, x0, x1, y0, y1, &r, &g, &b);
      int d = BAYER[cy & 3][cx & 3];
      cells[cy * ART_CELL_COLS + cx] =
        nearest_pal(clamp8(r + d), clamp8(g + d), clamp8(b + d));
    }
  }
  *dw = tw; *dh = th;
  return 0;
}

void art_init(void) {
  if (!mu_ok) { LWP_MutexInit(&art_mu, false); mu_ok = 1; }
  art_reset();
}

void art_reset(void) {
  if (!mu_ok) return;
  LWP_MutexLock(art_mu);
  in_flight = 0; channel = 0; discard = 0; total_size = 0; got = 0;
  cur_valid = 0; pend_valid = 0; pend_clear = 0; pend_us = 0;
  cur_w = cur_h = pend_w = pend_h = 0;
  rx_images = 0; rx_bytes = 0; dropped = 0; active = 0;
  LWP_MutexUnlock(art_mu);
}

void art_stream_start(void) {
  if (!mu_ok) return;
  LWP_MutexLock(art_mu);
  active = 1;
  LWP_MutexUnlock(art_mu);
  log_printf("art: stream start (%dx%d px requested, mode=%d)",
             ART_REQ_PX, ART_REQ_PX, mode);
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

void art_bind_framebuffer(void *fb, int stride_bytes, int width, int height,
                          int bytes_per_pixel) {
  fb_ptr = fb; fb_stride = stride_bytes;
  fb_w = width; fb_h = height; fb_bpp = bytes_per_pixel;
  log_printf("art: framebuffer %dx%d stride=%d bpp=%d (pixels %s)",
             width, height, stride_bytes, bytes_per_pixel,
             bytes_per_pixel == 2 ? "available" : "UNAVAILABLE");
}

void art_set_mode(int m) {
  if (m < ART_MODE_OFF || m > ART_MODE_ASCII) m = ART_MODE_PIXELS;
  if (m == ART_MODE_PIXELS && fb_bpp != 2) m = ART_MODE_ANSI;
  mode = m;
  log_printf("art: mode=%d", mode);
}
int  art_get_mode(void)        { return mode; }
void art_set_dither(int on)    { dither_on = on ? 1 : 0; }
int  art_get_dither(void)      { return dither_on; }
void art_set_frame(int on)     { frame_on = on ? 1 : 0; }
int  art_get_frame(void)       { return frame_on; }
int  art_pixels_available(void){ return fb_ptr && fb_bpp == 2; }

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
  if (flags & 2) {                            /* announce */
    if (len != 13 || in_flight) { LWP_MutexUnlock(art_mu); return -1; }
    total_size = be32(p + 9);
    channel = ch; got = 0; pend_us = local_us; pend_valid = 0;
    discard = (total_size > ART_MAX_BYTES);
    if (total_size == 0) { pend_clear = 1; pend_valid = 1; in_flight = 0; }
    else { pend_clear = 0; in_flight = 1; }
  } else if (flags & 1) {                     /* cancel */
    if (len != 1) { LWP_MutexUnlock(art_mu); return -1; }
    in_flight = 0; pend_valid = 0;
  } else {                                    /* part */
    if (!in_flight || ch != channel) { LWP_MutexUnlock(art_mu); return -1; }
    u32 n = len - 1;
    if (got + n > total_size) { LWP_MutexUnlock(art_mu); return -1; }
    if (!discard) memcpy(xfer + got, p + 1, n);
    got += n; rx_bytes += n;
    if (got == total_size) {
      in_flight = 0;
      if (!discard) { do_decode = 1; dlen = got; dus = pend_us; }
      else { dropped++; too_big = 1; big = total_size; }
    }
  }
  LWP_MutexUnlock(art_mu);

  if (do_decode) {
    int dw = 0, dh = 0;
    u8 avg[3];
    u8 cells[ART_CELL_COLS * ART_CELL_ROWS];
    if (decode_image(xfer, dlen, img_pend, &dw, &dh, avg, cells) == 0) {
      LWP_MutexLock(art_mu);
      pend_w = dw; pend_h = dh;
      memcpy(pend_avg, avg, 3);
      memcpy(pend_cell, cells, sizeof cells);
      pend_valid = 1; pend_clear = 0; pend_us = dus;
      rx_images++;
      LWP_MutexUnlock(art_mu);
      log_printf("art: decoded %dx%d from %lu B, due in %lld ms",
                 dw, dh, (unsigned long)dlen,
                 (long long)((dus - now_us()) / 1000));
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
      memcpy(img_cur, img_pend, (size_t)pend_w * pend_h * 3);
      cur_w = pend_w; cur_h = pend_h;
      memcpy(cur_avg, pend_avg, 3);
      memcpy(cur_cell, pend_cell, sizeof cur_cell);
      cur_valid = 1; promoted = 1;
    }
    pend_valid = 0;
  }
  LWP_MutexUnlock(art_mu);
  if (promoted) log_printf("art: displayed %dx%d", cur_w, cur_h);
  if (cleared)  log_printf("art: cleared");
}

void art_get(art_view_t *out) {
  if (!mu_ok) { memset(out, 0, sizeof *out); return; }
  LWP_MutexLock(art_mu);
  out->valid = cur_valid;
  out->src_w = cur_w; out->src_h = cur_h;
  out->avg_r = cur_avg[0]; out->avg_g = cur_avg[1]; out->avg_b = cur_avg[2];
  memcpy(out->cell, cur_cell, sizeof cur_cell);
  out->rx_images = rx_images; out->rx_bytes = rx_bytes; out->dropped = dropped;
  LWP_MutexUnlock(art_mu);
}

/* ---------- RGB565 pixel blit ---------- */

static inline void put565(int x, int y, int r, int g, int b) {
  if (x < 0 || y < 0 || x >= fb_w || y >= fb_h) return;
  u16 v = (u16)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
  u8 *row = (u8*)fb_ptr + (size_t)y * fb_stride;
  ((u16*)row)[x] = v;
}

static inline void fill565(int x, int y, int w, int h, int r, int g, int b) {
  for (int j = y; j < y + h; j++)
    for (int i = x; i < x + w; i++)
      put565(i, j, r, g, b);
}

int art_draw_pixels(int x, int y, int size) {
  if (!art_pixels_available() || mode != ART_MODE_PIXELS) return 0;
  if (size < 8) return 0;

  u8 avg[3];
  int sw, sh, valid;
  LWP_MutexLock(art_mu);
  valid = cur_valid; sw = cur_w; sh = cur_h;
  memcpy(avg, cur_avg, 3);
  LWP_MutexUnlock(art_mu);

  int shadow = 5;
  if (frame_on) {
    /* solid shadow derived from the cover, then a 2px derived frame */
    fill565(x + shadow, y + shadow, size + 4, size + 4,
            avg[0] / 9, avg[1] / 9, avg[2] / 9);
    int fr = clamp8(avg[0] / 2 + 96);
    int fg = clamp8(avg[1] / 2 + 96);
    int fb = clamp8(avg[2] / 2 + 96);
    fill565(x - 2, y - 2, size + 4, size + 4, fr, fg, fb);
  }

  if (!valid || sw < 1 || sh < 1) {
    fill565(x, y, size, size, 18, 20, 26);
    DCFlushRange(fb_ptr, (size_t)fb_stride * fb_h);
    return 1;
  }

  /* fit source inside the square, centred, letterboxed */
  int dw = size, dh = size;
  if (sw > sh) dh = (int)((s64)size * sh / sw);
  else if (sh > sw) dw = (int)((s64)size * sw / sh);
  if (dw < 1) dw = 1;
  if (dh < 1) dh = 1;
  int ox = x + (size - dw) / 2;
  int oy = y + (size - dh) / 2;
  fill565(x, y, size, size, 0, 0, 0);

  LWP_MutexLock(art_mu);
  for (int j = 0; j < dh; j++) {
    int y0 = (int)((s64)j * sh / dh);
    int y1 = (int)((s64)(j + 1) * sh / dh);
    if (y1 <= y0) y1 = y0 + 1;
    if (y1 > sh) y1 = sh;
    for (int i = 0; i < dw; i++) {
      int x0 = (int)((s64)i * sw / dw);
      int x1 = (int)((s64)(i + 1) * sw / dw);
      if (x1 <= x0) x1 = x0 + 1;
      if (x1 > sw) x1 = sw;
      u32 sr = 0, sg = 0, sb = 0, n = 0;
      for (int yy = y0; yy < y1; yy++) {
        const u8 *row = img_cur + (size_t)yy * sw * 3;
        for (int xx = x0; xx < x1; xx++) {
          const u8 *q = row + xx * 3;
          sr += q[0]; sg += q[1]; sb += q[2]; n++;
        }
      }
      if (!n) n = 1;
      int r = (int)(sr / n), g = (int)(sg / n), b = (int)(sb / n);
      if (dither_on) {
        int d = BAYER[(oy + j) & 3][(ox + i) & 3];
        r = clamp8(r + d);            /* 5-bit channels */
        g = clamp8(g + d / 2);        /* 6-bit channel */
        b = clamp8(b + d);
      }
      put565(ox + i, oy + j, r, g, b);
    }
  }
  LWP_MutexUnlock(art_mu);

  DCFlushRange(fb_ptr, (size_t)fb_stride * fb_h);
  return 1;
}