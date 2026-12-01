#include "ui_gx.h"
#include "ui.h"
#include <malloc.h>
#include <ogc/cache.h>
#include <ogc/system.h>
#include <string.h>

#define GX_FIFO_SIZE (256 * 1024)
#define ART_SIZE 64
#define UI_WIDTH 640
#define UI_HEIGHT 480

static u8 gx_fifo[GX_FIFO_SIZE] ATTRIBUTE_ALIGN(32);
static u16 gx_art[ART_SIZE * ART_SIZE] ATTRIBUTE_ALIGN(32);
static void *gx_xfb;
static sys_fontheader *gx_font;
static GXTexObj gx_font_tex, gx_art_tex;
static int gx_width, gx_height, gx_ready;
static int gx_art_ready;

static void gx_color(u32 rgba) {
  GX_Color1u32(rgba);
}

static void gx_vertex(s16 x, s16 y, u32 rgba, s16 s, s16 t) {
  GX_Position2s16(x, y);
  gx_color(rgba);
  GX_TexCoord2s16(s, t);
}

static void gx_flat_pipeline(void) {
  GX_SetNumTexGens(0);
  GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORDNULL, GX_TEXMAP_NULL, GX_COLOR0A0);
  GX_SetTevOp(GX_TEVSTAGE0, GX_PASSCLR);
}

static void gx_textured_quad(GXTexObj *texture, int x, int y, int width,
                             int height, int tex_width, int tex_height) {
  GX_SetNumTexGens(1);
  GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0);
  GX_SetTevOp(GX_TEVSTAGE0, GX_MODULATE);
  GX_LoadTexObj(texture, GX_TEXMAP0);
  GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
  gx_vertex((s16)x, (s16)y, 0xFFFFFFFF, 0, 0);
  gx_vertex((s16)(x + width), (s16)y, 0xFFFFFFFF, (s16)tex_width, 0);
  gx_vertex((s16)(x + width), (s16)(y + height), 0xFFFFFFFF,
            (s16)tex_width, (s16)tex_height);
  gx_vertex((s16)x, (s16)(y + height), 0xFFFFFFFF, 0, (s16)tex_height);
  GX_End();
}

static int glyph_char(unsigned char c) {
  if (c < gx_font->first_char || c > 126) c = '?';
  return c;
}

static unsigned char gx_next_glyph(const unsigned char **text) {
  unsigned char c = **text;
  if (c < 0x80) {
    (*text)++;
    return c;
  }

  int bytes = (c & 0xE0) == 0xC0 ? 2 :
              (c & 0xF0) == 0xE0 ? 3 :
              (c & 0xF8) == 0xF0 ? 4 : 1;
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

static int glyph_advance(unsigned char c) {
  void *sheet;
  int x, y, advance;
  SYS_GetFontTexture(glyph_char(c), &sheet, &x, &y, &advance);
  return advance;
}

int ui_gx_init(GXRModeObj *mode, void *xfb) {
  Mtx model;
  Mtx44 projection;
  void *texels;
  u32 texture_size, font_size;

  if (!mode || !xfb) return -1;
  if (gx_ready) return 0;

  gx_width = UI_WIDTH;
  gx_height = UI_HEIGHT;
  gx_xfb = xfb;

  GX_Init(MEM_K0_TO_K1(gx_fifo), sizeof gx_fifo);
  GX_SetCopyClear((GXColor){0, 0, 0, 255}, GX_MAX_Z24);
  GX_SetViewport(0, 0, mode->fbWidth, mode->efbHeight, 0, 1);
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

  font_size = SYS_GetFontEncoding() == 0 ? SYS_FONTSIZE_ANSI : SYS_FONTSIZE_SJIS;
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
  GX_InitTexObj(&gx_font_tex, texels, gx_font->sheet_width, gx_font->sheet_height,
                gx_font->sheet_format, GX_CLAMP, GX_CLAMP, GX_FALSE);
  GX_InitTexObjLOD(&gx_font_tex, GX_LINEAR, GX_LINEAR, 0.0f, 0.0f, 0.0f,
                   GX_TRUE, GX_TRUE, GX_ANISO_1);
  texture_size = GX_GetTexBufferSize(gx_font->sheet_width, gx_font->sheet_height,
                                     gx_font->sheet_format, GX_FALSE, 0);
  DCStoreRange(texels, texture_size);
  GX_InvalidateTexAll();
  GX_LoadTexObj(&gx_font_tex, GX_TEXMAP0);
  GX_InitTexObj(&gx_art_tex, gx_art, ART_SIZE, ART_SIZE, GX_TF_RGB565,
                GX_CLAMP, GX_CLAMP, GX_FALSE);
  GX_InitTexObjLOD(&gx_art_tex, GX_LINEAR, GX_LINEAR, 0.0f, 0.0f, 0.0f,
                   GX_TRUE, GX_TRUE, GX_ANISO_1);

  gx_ready = 1;
  return 0;
}

int ui_gx_ready(void) {
  return gx_ready;
}

void ui_gx_fill(int x, int y, int width, int height, u32 rgba) {
  int x2, y2;
  if (!gx_ready || width <= 0 || height <= 0) return;
  x2 = x + width;
  y2 = y + height;
  gx_flat_pipeline();
  GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
  gx_vertex((s16)x, (s16)y, rgba, 0, 0);
  gx_vertex((s16)x2, (s16)y, rgba, 0, 0);
  gx_vertex((s16)x2, (s16)y2, rgba, 0, 0);
  gx_vertex((s16)x, (s16)y2, rgba, 0, 0);
  GX_End();
}

void ui_gx_circle(int x, int y, int radius, u32 rgba) {
  if (!gx_ready || radius <= 0) return;
  for (int dy = -radius; dy <= radius; dy++) {
    int dx = 0;
    while ((dx + 1) * (dx + 1) + dy * dy <= radius * radius) dx++;
    ui_gx_fill(x - dx, y + dy, dx * 2 + 1, 1, rgba);
  }
}

void ui_gx_set_art(const u32 *pixels, int width, int height) {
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
  DCStoreRange(gx_art, sizeof gx_art);
  GX_InvalidateTexAll();
  gx_art_ready = 1;
}

void ui_gx_clear_art(void) {
  gx_art_ready = 0;
}

void ui_gx_begin(int theme) {
  u32 color;
  if (!gx_ready) return;

  switch (theme) {
  case UI_THEME_AMBER:
  case UI_THEME_BLUE:
  case UI_THEME_MONO:
  default:             color = 0x000000FF; break;
  }
  if (gx_art_ready)
    gx_textured_quad(&gx_art_tex, 0, 0, gx_width, gx_height, ART_SIZE, ART_SIZE);
  else
    ui_gx_fill(0, 0, gx_width, gx_height, color);
  ui_gx_fill(0, 0, gx_width, gx_height, 0x00000070);
}

void ui_gx_text(int x, int y, int size, u32 rgba, const char *text) {
  int count = 0, cursor_x = x;
  if (!gx_ready || !text || size <= 0) return;

  const unsigned char *p = (const unsigned char *)text;
  while (*p) {
    unsigned char c = gx_next_glyph(&p);
    if (c != '\n' && c != '\r') count++;
  }
  if (!count) return;

  GX_SetNumTexGens(1);
  GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0);
  GX_SetTevOp(GX_TEVSTAGE0, GX_MODULATE);
  GX_LoadTexObj(&gx_font_tex, GX_TEXMAP0);
  GX_Begin(GX_QUADS, GX_VTXFMT0, (u16)(count * 4));
  p = (const unsigned char *)text;
  while (*p) {
    unsigned char c = gx_next_glyph(&p);
    void *sheet;
    int sx, sy, advance;
    int scaled_advance;
    if (c == '\n' || c == '\r') continue;
    c = (unsigned char)glyph_char(c);
    SYS_GetFontTexture(c, &sheet, &sx, &sy, &advance);
    scaled_advance = advance * size / gx_font->cell_height;
    if (cursor_x < gx_width && cursor_x + scaled_advance > 0) {
      int x1 = cursor_x;
      int x2 = cursor_x + scaled_advance;
      int y1 = y;
      int y2 = y + size;
      int sx2 = sx + advance;
      int sy2 = sy + gx_font->cell_height;
      gx_vertex((s16)x1, (s16)y1, rgba, (s16)sx, (s16)sy);
      gx_vertex((s16)x2, (s16)y1, rgba, (s16)sx2, (s16)sy);
      gx_vertex((s16)x2, (s16)y2, rgba, (s16)sx2, (s16)sy2);
      gx_vertex((s16)x1, (s16)y2, rgba, (s16)sx, (s16)sy2);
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

int ui_gx_text_width(int size, const char *text) {
  int width = 0;
  if (!gx_ready || !text || size <= 0) return 0;
  const unsigned char *p = (const unsigned char *)text;
  while (*p) {
    unsigned char c = gx_next_glyph(&p);
    if (c != '\n' && c != '\r')
      width += glyph_advance(c) * size / gx_font->cell_height;
  }
  return width;
}

void ui_gx_end(void) {
  if (!gx_ready) return;
  GX_DrawDone();
  GX_CopyDisp(gx_xfb, GX_TRUE);
  GX_Flush();
}
