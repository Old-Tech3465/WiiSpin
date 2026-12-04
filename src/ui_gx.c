#include "ui_gx.h"

#include <malloc.h>
#include <math.h>
#include <ogc/cache.h>
#include <ogc/system.h>
#include <string.h>

#include "ui.h"

#define GX_FIFO_SIZE (256 * 1024)
#define ART_SIZE 64
/* Crisp thumbnail for the Now Playing card. RGBA8 so the rounded corners
 * carry real alpha; 128*128*4 = 64 KB static, no heap involved. */
#define THUMB_SIZE 128
/* Corner radius in texture space. The display scales 128 -> 108 with a
 * 12 px radius, so ~15 texels keeps the round edge just outside the frame. */
#define THUMB_RADIUS 15
#define UI_WIDTH 640
#define UI_HEIGHT 480
#define GRAD_BANDS 32

static u8 gx_fifo[GX_FIFO_SIZE] ATTRIBUTE_ALIGN(32);
static u16 gx_art[ART_SIZE * ART_SIZE] ATTRIBUTE_ALIGN(32);
static u8 gx_thumb[THUMB_SIZE * THUMB_SIZE * 4] ATTRIBUTE_ALIGN(32);
static void* gx_xfb;
static sys_fontheader* gx_font;
static GXTexObj gx_font_tex, gx_art_tex, gx_thumb_tex;
static int gx_width, gx_height, gx_ready;
/* EFB dimensions: GX_SetScissor works in EFB pixels, the UI draws in 640x480.
 */
static int gx_fb_w = 640, gx_fb_h = 480;
static int gx_art_ready;

/* Cached glyph metrics: index is the raw ASCII byte, values are already
 * substituted for anything the font cannot show. */
static s16 gx_adv[128], gx_sx[128], gx_sy[128];
static int gx_cell_h = 16;

/* Pipeline latch: GX state is only re-sent when it actually changes. */
#define PIPE_NONE 0
#define PIPE_FLAT 1
#define PIPE_TEX 2
static int gx_pipe = PIPE_NONE;

static void gx_color(u32 rgba) { GX_Color1u32(rgba); }

static void gx_vertex(s16 x, s16 y, u32 rgba, s16 s, s16 t) {
  GX_Position2s16(x, y);
  gx_color(rgba);
  GX_TexCoord2s16(s, t);
}

static void gx_flat_pipeline(void) {
  if (gx_pipe == PIPE_FLAT) return;
  GX_SetNumTexGens(0);
  GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLOR0A0);
  GX_SetTevOp(GX_TEVSTAGE0, GX_PASSCLR);
  gx_pipe = PIPE_FLAT;
}

static void gx_tex_pipeline(GXTexObj* texture) {
  if (gx_pipe != PIPE_TEX) {
    GX_SetNumTexGens(1);
    GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0);
    GX_SetTevOp(GX_TEVSTAGE0, GX_MODULATE);
    gx_pipe = PIPE_TEX;
  }
  GX_LoadTexObj(texture, GX_TEXMAP0);
}

static void gx_emit_span(int x, int y, int w, int h, u32 rgba) {
  gx_vertex((s16)x, (s16)y, rgba, 0, 0);
  gx_vertex((s16)(x + w), (s16)y, rgba, 0, 0);
  gx_vertex((s16)(x + w), (s16)(y + h), rgba, 0, 0);
  gx_vertex((s16)x, (s16)(y + h), rgba, 0, 0);
}

static void gx_textured_quad(GXTexObj* texture, int x, int y, int width,
                             int height, int tex_width, int tex_height) {
  gx_tex_pipeline(texture);
  GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
  gx_vertex((s16)x, (s16)y, 0xFFFFFFFF, 0, 0);
  gx_vertex((s16)(x + width), (s16)y, 0xFFFFFFFF, (s16)tex_width, 0);
  gx_vertex((s16)(x + width), (s16)(y + height), 0xFFFFFFFF, (s16)tex_width,
            (s16)tex_height);
  gx_vertex((s16)x, (s16)(y + height), 0xFFFFFFFF, 0, (s16)tex_height);
  GX_End();
}

static int glyph_char(unsigned char c) {
  if (c < gx_font->first_char || c > 126) c = '?';
  return c;
}

static unsigned char gx_next_glyph(const unsigned char** text) {
  unsigned char c = **text;
  if (c < 0x80) {
    (*text)++;
    return c;
  }
  int bytes = (c & 0xE0) == 0xC0   ? 2
              : (c & 0xF0) == 0xE0 ? 3
              : (c & 0xF8) == 0xF0 ? 4
                                   : 1;
  if (bytes == 1) {
    (*text)++;
    return '?';
  }
  for (int i = 1; i < bytes; i++) {
    if (!(*text)[i] || (((*text)[i] & 0xC0) != 0x80)) {
      (*text)++;
      return '?';
    }
  }
  *text += bytes;
  return '?';
}

static void gx_cache_font(void) {
  void* sheet;
  int x, y, advance;
  gx_cell_h = gx_font->cell_height > 0 ? gx_font->cell_height : 16;
  for (int c = 0; c < 128; c++) {
    SYS_GetFontTexture(glyph_char((unsigned char)c), &sheet, &x, &y, &advance);
    gx_adv[c] = (s16)advance;
    gx_sx[c] = (s16)x;
    gx_sy[c] = (s16)y;
  }
}

int ui_gx_init(GXRModeObj* mode, void* xfb) {
  Mtx model;
  Mtx44 projection;
  void* texels;
  u32 texture_size, font_size;
  if (!mode || !xfb) return -1;
  if (gx_ready) return 0;
  gx_width = UI_WIDTH;
  gx_height = UI_HEIGHT;
  gx_xfb = xfb;
  GX_Init(MEM_K0_TO_K1(gx_fifo), sizeof gx_fifo);
  gx_pipe = PIPE_NONE;
  GX_SetCopyClear((GXColor){0, 0, 0, 255}, GX_MAX_Z24);
  GX_SetViewport(0, 0, mode->fbWidth, mode->efbHeight, 0, 1);
  gx_fb_w = mode->fbWidth;
  gx_fb_h = mode->efbHeight;
  GX_SetScissor(0, 0, mode->fbWidth, mode->efbHeight);
  GX_SetDispCopySrc(0, 0, mode->fbWidth, mode->efbHeight);
  GX_SetDispCopyDst(mode->fbWidth, mode->xfbHeight);
  GX_SetDispCopyYScale(GX_GetYScaleFactor(mode->efbHeight, mode->xfbHeight));
  GX_SetCopyFilter(mode->aa, mode->sample_pattern, GX_TRUE, mode->vfilter);
  GX_SetPixelFmt(GX_PF_RGB8_Z24, GX_ZC_LINEAR);
  GX_SetCullMode(GX_CULL_NONE);
  GX_SetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE);
  GX_SetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_CLEAR);
  GX_SetColorUpdate(GX_TRUE);
  GX_SetAlphaUpdate(GX_TRUE);
  GX_ClearVtxDesc();
  GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
  GX_SetVtxDesc(GX_VA_CLR0, GX_DIRECT);
  GX_SetVtxDesc(GX_VA_TEX0, GX_DIRECT);
  GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XY, GX_S16, 0);
  GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
  GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, GX_S16, 0);
  GX_SetTexCoordScaleManually(GX_TEXCOORD0, GX_TRUE, 1, 1);
  GX_SetNumChans(1);
  GX_SetChanCtrl(GX_COLOR0A0, GX_DISABLE, GX_SRC_VTX, GX_SRC_VTX, GX_LIGHTNULL,
                 GX_DF_NONE, GX_AF_NONE);
  GX_SetNumTevStages(1);
  guMtxIdentity(model);
  GX_LoadPosMtxImm(model, GX_PNMTX0);
  GX_SetCurrentMtx(GX_PNMTX0);
  guOrtho(projection, 0, gx_height, 0, gx_width, 0, 1);
  GX_LoadProjectionMtx(projection, GX_ORTHOGRAPHIC);
  font_size =
      SYS_GetFontEncoding() == 0 ? SYS_FONTSIZE_ANSI : SYS_FONTSIZE_SJIS;
  gx_font = memalign(32, font_size);
  if (!gx_font) {
    gx_ready = 0;
    return -1;
  }
  if (!SYS_InitFont(gx_font)) {
    free(gx_font);
    gx_font = NULL;
    return -1;
  }
  int sx, sy, advance;
  SYS_GetFontTexture('?', &texels, &sx, &sy, &advance);
  if (!texels) {
    free(gx_font);
    gx_font = NULL;
    return -1;
  }
  gx_cache_font();
  GX_InitTexObj(&gx_font_tex, texels, gx_font->sheet_width,
                gx_font->sheet_height, gx_font->sheet_format, GX_CLAMP,
                GX_CLAMP, GX_FALSE);
  GX_InitTexObjLOD(&gx_font_tex, GX_LINEAR, GX_LINEAR, 0.0f, 0.0f, 0.0f,
                   GX_TRUE, GX_TRUE, GX_ANISO_1);
  texture_size =
      GX_GetTexBufferSize(gx_font->sheet_width, gx_font->sheet_height,
                          gx_font->sheet_format, GX_FALSE, 0);
  DCStoreRange(texels, texture_size);
  GX_InvalidateTexAll();
  GX_LoadTexObj(&gx_font_tex, GX_TEXMAP0);
  GX_InitTexObj(&gx_art_tex, gx_art, ART_SIZE, ART_SIZE, GX_TF_RGB565, GX_CLAMP,
                GX_CLAMP, GX_FALSE);
  GX_InitTexObjLOD(&gx_art_tex, GX_LINEAR, GX_LINEAR, 0.0f, 0.0f, 0.0f, GX_TRUE,
                   GX_TRUE, GX_ANISO_1);
  GX_InitTexObj(&gx_thumb_tex, gx_thumb, THUMB_SIZE, THUMB_SIZE, GX_TF_RGBA8,
                GX_CLAMP, GX_CLAMP, GX_FALSE);
  GX_InitTexObjLOD(&gx_thumb_tex, GX_LINEAR, GX_LINEAR, 0.0f, 0.0f, 0.0f,
                   GX_TRUE, GX_TRUE, GX_ANISO_1);
  gx_ready = 1;
  return 0;
}

int ui_gx_ready(void) { return gx_ready; }

void ui_gx_clip(int x, int y, int width, int height) {
  if (!gx_ready) return;
  if (x < 0) {
    width += x;
    x = 0;
  }
  if (y < 0) {
    height += y;
    y = 0;
  }
  if (width <= 0 || height <= 0) {
    GX_SetScissor(0, 0, 1, 1);
    return;
  }
  int sx = (int)((s64)x * gx_fb_w / gx_width);
  int sy = (int)((s64)y * gx_fb_h / gx_height);
  int sw = (int)((s64)width * gx_fb_w / gx_width);
  int sh = (int)((s64)height * gx_fb_h / gx_height);
  if (sx + sw > gx_fb_w) sw = gx_fb_w - sx;
  if (sy + sh > gx_fb_h) sh = gx_fb_h - sy;
  if (sw < 1) sw = 1;
  if (sh < 1) sh = 1;
  GX_SetScissor((u32)sx, (u32)sy, (u32)sw, (u32)sh);
}

void ui_gx_clip_reset(void) {
  if (!gx_ready) return;
  GX_SetScissor(0, 0, (u32)gx_fb_w, (u32)gx_fb_h);
}

void ui_gx_fill(int x, int y, int width, int height, u32 rgba) {
  if (!gx_ready || width <= 0 || height <= 0) return;
  gx_flat_pipeline();
  GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
  gx_emit_span(x, y, width, height, rgba);
  GX_End();
}

/* Horizontal inset of one scanline of a rounded rectangle. */
static int gx_row_inset(int row, int height, int radius) {
  int dy = 0;
  if (row < radius)
    dy = radius - row;
  else if (row >= height - radius)
    dy = row - (height - radius - 1);
  if (dy <= 0) return 0;
  int dx = 0;
  while (dx < radius && (dx + 1) * (dx + 1) + dy * dy <= radius * radius) dx++;
  return radius - dx;
}

static int gx_clamp_radius(int w, int h, int r) {
  if (r < 0) r = 0;
  if (r > w / 2) r = w / 2;
  if (r > h / 2) r = h / 2;
  return r;
}

void ui_gx_round_rect(int x, int y, int width, int height, int radius,
                      u32 rgba) {
  if (!gx_ready || width <= 0 || height <= 0) return;
  radius = gx_clamp_radius(width, height, radius);
  int mid = height - 2 * radius;
  int spans = 2 * radius + (mid > 0 ? 1 : 0);
  gx_flat_pipeline();
  GX_Begin(GX_QUADS, GX_VTXFMT0, (u16)(spans * 4));
  for (int row = 0; row < radius; row++) {
    int ins = gx_row_inset(row, height, radius);
    gx_emit_span(x + ins, y + row, width - ins * 2, 1, rgba);
  }
  if (mid > 0) gx_emit_span(x, y + radius, width, mid, rgba);
  for (int row = height - radius; row < height; row++) {
    int ins = gx_row_inset(row, height, radius);
    gx_emit_span(x + ins, y + row, width - ins * 2, 1, rgba);
  }
  GX_End();
}

static u32 gx_lerp(u32 a, u32 b, int t, int n) {
  if (n <= 0) return a;
  if (t < 0) t = 0;
  if (t > n) t = n;
  u32 out = 0;
  for (int shift = 0; shift < 32; shift += 8) {
    int ca = (int)((a >> shift) & 0xFF);
    int cb = (int)((b >> shift) & 0xFF);
    u32 c = (u32)(ca + (cb - ca) * t / n) & 0xFF;
    out |= c << shift;
  }
  return out;
}

void ui_gx_round_gradient(int x, int y, int width, int height, int radius,
                          u32 top, u32 bottom) {
  if (!gx_ready || width <= 0 || height <= 0) return;
  radius = gx_clamp_radius(width, height, radius);
  int mid = height - 2 * radius;
  int bands = 0;
  if (mid > 0) bands = mid < GRAD_BANDS ? mid : GRAD_BANDS;
  int spans = 2 * radius + bands;
  gx_flat_pipeline();
  GX_Begin(GX_QUADS, GX_VTXFMT0, (u16)(spans * 4));
  for (int row = 0; row < radius; row++) {
    int ins = gx_row_inset(row, height, radius);
    gx_emit_span(x + ins, y + row, width - ins * 2, 1,
                 gx_lerp(top, bottom, row, height - 1));
  }
  for (int b = 0; b < bands; b++) {
    int y0 = radius + mid * b / bands;
    int y1 = radius + mid * (b + 1) / bands;
    gx_emit_span(x, y + y0, width, y1 - y0,
                 gx_lerp(top, bottom, (y0 + y1) / 2, height - 1));
  }
  for (int row = height - radius; row < height; row++) {
    int ins = gx_row_inset(row, height, radius);
    gx_emit_span(x + ins, y + row, width - ins * 2, 1,
                 gx_lerp(top, bottom, row, height - 1));
  }
  GX_End();
}

void ui_gx_circle(int x, int y, int radius, u32 rgba) {
  if (!gx_ready || radius <= 0) return;
  gx_flat_pipeline();
  GX_Begin(GX_QUADS, GX_VTXFMT0, (u16)((2 * radius + 1) * 4));
  for (int dy = -radius; dy <= radius; dy++) {
    int dx = 0;
    while ((dx + 1) * (dx + 1) + dy * dy <= radius * radius) dx++;
    gx_emit_span(x - dx, y + dy, dx * 2 + 1, 1, rgba);
  }
  GX_End();
}

/* Rounded-corner alpha for the thumbnail, computed in texture space.
 * Two-pixel falloff keeps the edge smooth under LINEAR filtering. */
static int gx_thumb_alpha(int x, int y, int size, int r) {
  int dx = 0, dy = 0;
  if (r <= 0) return 255;
  if (x < r)
    dx = r - x;
  else if (x >= size - r)
    dx = x - (size - r) + 1;
  if (y < r)
    dy = r - y;
  else if (y >= size - r)
    dy = y - (size - r) + 1;
  if (dx <= 0 && dy <= 0) return 255;
  int outer = r + 1;
  int dist2 = dx * dx + dy * dy;
  if (dist2 >= outer * outer) return 0;
  int dist = (int)(sqrtf((float)dist2) + 0.5f);
  int alpha = (outer - dist) * 255 / 2;
  if (alpha < 0) return 0;
  if (alpha > 255) return 255;
  return alpha;
}

void ui_gx_set_art(const u32* pixels, int width, int height) {
  static u32 source[ART_SIZE * ART_SIZE] ATTRIBUTE_ALIGN(32);
  if (!gx_ready || !pixels || width <= 0 || height <= 0) {
    gx_art_ready = 0;
    return;
  }
  for (int y = 0; y < ART_SIZE; y++) {
    int sy = (int)((s64)y * height / ART_SIZE);
    for (int x = 0; x < ART_SIZE; x++) {
      int sx = (int)((s64)x * width / ART_SIZE);
      source[y * ART_SIZE + x] = pixels[(height - 1 - sy) * width + sx];
    }
  }
  for (int y = 0; y < ART_SIZE; y++) {
    for (int x = 0; x < ART_SIZE; x++) {
      u32 r = 0, g = 0, b = 0, samples = 0;
      for (int dy = -2; dy <= 2; dy++) {
        int sy = y + dy;
        if (sy < 0) sy = 0;
        if (sy >= ART_SIZE) sy = ART_SIZE - 1;
        for (int dx = -2; dx <= 2; dx++) {
          int sx = x + dx;
          if (sx < 0) sx = 0;
          if (sx >= ART_SIZE) sx = ART_SIZE - 1;
          u32 p = source[sy * ART_SIZE + sx];
          r += (p >> 24) & 0xFF;
          g += (p >> 16) & 0xFF;
          b += (p >> 8) & 0xFF;
          samples++;
        }
      }
      r /= samples;
      g /= samples;
      b /= samples;
      u16 rgb565 = (u16)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
      int tx = x & 3, ty = y & 3;
      int tile = ((y >> 2) * (ART_SIZE >> 2) + (x >> 2)) * 16;
      gx_art[tile + ty * 4 + tx] = rgb565;
    }
  }
  /* Crisp thumbnail: same vertical flip as the blurred background so the two
   * layers always agree, sampled from the full-resolution decode. RGBA8
   * tiles store AR pairs in the first half and GB pairs in the second. */
  for (int y = 0; y < THUMB_SIZE; y++) {
    int sy = (int)((s64)y * height / THUMB_SIZE);
    for (int x = 0; x < THUMB_SIZE; x++) {
      int sx = (int)((s64)x * width / THUMB_SIZE);
      u32 p = pixels[(height - 1 - sy) * width + sx];
      int a = gx_thumb_alpha(x, y, THUMB_SIZE, THUMB_RADIUS);
      a = a * (int)(p & 0xFF) / 255; /* honour source alpha too */
      int tile = ((y >> 2) * (THUMB_SIZE >> 2) + (x >> 2)) * 64;
      int i = (y & 3) * 4 + (x & 3);
      gx_thumb[tile + i * 2 + 0] = (u8)a;
      gx_thumb[tile + i * 2 + 1] = (u8)((p >> 24) & 0xFF);
      gx_thumb[tile + 32 + i * 2 + 0] = (u8)((p >> 16) & 0xFF);
      gx_thumb[tile + 32 + i * 2 + 1] = (u8)((p >> 8) & 0xFF);
    }
  }
  DCStoreRange(gx_art, sizeof gx_art);
  DCStoreRange(gx_thumb, sizeof gx_thumb);
  GX_InvalidateTexAll();
  gx_art_ready = 1;
}

void ui_gx_clear_art(void) { gx_art_ready = 0; }

int ui_gx_art_ready(void) { return gx_art_ready; }

int ui_gx_art_thumb(int x, int y, int size) {
  if (!gx_ready || !gx_art_ready || size <= 0) return 0;
  gx_textured_quad(&gx_thumb_tex, x, y, size, size, THUMB_SIZE, THUMB_SIZE);
  return 1;
}

void ui_gx_begin(int theme) {
  (void)theme; /* accent is applied by the widgets, the base stays black */
  if (!gx_ready) return;
  if (gx_art_ready)
    gx_textured_quad(&gx_art_tex, 0, 0, gx_width, gx_height, ART_SIZE,
                     ART_SIZE);
  else
    ui_gx_fill(0, 0, gx_width, gx_height, 0x000000FF);
  ui_gx_fill(0, 0, gx_width, gx_height, 0x00000070);
}

void ui_gx_text(int x, int y, int size, u32 rgba, const char* text) {
  int count = 0, cursor_x = x;
  if (!gx_ready || !text || size <= 0) return;
  const unsigned char* p = (const unsigned char*)text;
  while (*p) {
    unsigned char c = gx_next_glyph(&p);
    if (c != '\n' && c != '\r') count++;
  }
  if (!count) return;
  gx_tex_pipeline(&gx_font_tex);
  GX_Begin(GX_QUADS, GX_VTXFMT0, (u16)(count * 4));
  p = (const unsigned char*)text;
  while (*p) {
    unsigned char c = gx_next_glyph(&p);
    if (c == '\n' || c == '\r') continue;
    c = (unsigned char)glyph_char(c);
    int advance = gx_adv[c];
    int scaled_advance = advance * size / gx_cell_h;
    if (cursor_x < gx_width && cursor_x + scaled_advance > 0) {
      int sx = gx_sx[c], sy = gx_sy[c];
      gx_vertex((s16)cursor_x, (s16)y, rgba, (s16)sx, (s16)sy);
      gx_vertex((s16)(cursor_x + scaled_advance), (s16)y, rgba,
                (s16)(sx + advance), (s16)sy);
      gx_vertex((s16)(cursor_x + scaled_advance), (s16)(y + size), rgba,
                (s16)(sx + advance), (s16)(sy + gx_cell_h));
      gx_vertex((s16)cursor_x, (s16)(y + size), rgba, (s16)sx,
                (s16)(sy + gx_cell_h));
    } else {
      gx_vertex(0, 0, rgba, 0, 0);
      gx_vertex(0, 0, rgba, 0, 0);
      gx_vertex(0, 0, rgba, 0, 0);
      gx_vertex(0, 0, rgba, 0, 0);
    }
    cursor_x += scaled_advance;
  }
  GX_End();
}

int ui_gx_text_width(int size, const char* text) {
  int width = 0;
  if (!gx_ready || !text || size <= 0) return 0;
  const unsigned char* p = (const unsigned char*)text;
  while (*p) {
    unsigned char c = gx_next_glyph(&p);
    if (c != '\n' && c != '\r')
      width += gx_adv[glyph_char(c)] * size / gx_cell_h;
  }
  return width;
}

void ui_gx_pointer_transform(int x, int y, f32 deg) {
  if (!gx_ready) return;
  f32 rad = deg * 3.14159265f / 180.0f;
  f32 c = cosf(rad), s = sinf(rad);
  Mtx m;
  guMtxIdentity(m);
  /* y-down screen: [c -s; s c] reads as clockwise for positive deg. */
  m[0][0] = c;
  m[0][1] = -s;
  m[0][3] = (f32)x;
  m[1][0] = s;
  m[1][1] = c;
  m[1][3] = (f32)y;
  m[2][2] = 1.0f;
  GX_LoadPosMtxImm(m, GX_PNMTX0);
}

void ui_gx_pointer_reset(void) {
  if (!gx_ready) return;
  Mtx m;
  guMtxIdentity(m);
  GX_LoadPosMtxImm(m, GX_PNMTX0);
}

void ui_gx_end(void) {
  if (!gx_ready) return;
  GX_DrawDone();
  GX_CopyDisp(gx_xfb, GX_TRUE);
  GX_Flush();
}