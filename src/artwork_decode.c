#include "artwork_decode.h"

#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

static char decode_error[128];

const char *artwork_decode_error(void) {
  return decode_error[0] ? decode_error : "unknown image decode error";
}

int artwork_decode_preview(const u8 *data, size_t len, u32 *pixels,
                           size_t pixel_capacity) {
  int width = 0, height = 0, channels = 0;
  stbi_uc *rgba;

  decode_error[0] = 0;
  if (!data || !len || len > INT_MAX || !pixels ||
      pixel_capacity < ARTWORK_PREVIEW_PIXELS) {
    snprintf(decode_error, sizeof decode_error, "invalid image buffer");
    return -1;
  }
  if (!stbi_info_from_memory(data, (int)len, &width, &height, &channels)) {
    snprintf(decode_error, sizeof decode_error, "%s",
             stbi_failure_reason() ? stbi_failure_reason() : "invalid image");
    return -1;
  }
  if (width != ARTWORK_SOURCE_WIDTH || height != ARTWORK_SOURCE_HEIGHT) {
    snprintf(decode_error, sizeof decode_error,
             "unexpected dimensions %d x %d", width, height);
    return -1;
  }

  rgba = stbi_load_from_memory(data, (int)len, &width, &height, &channels, 4);
  if (!rgba) {
    snprintf(decode_error, sizeof decode_error, "%s",
             stbi_failure_reason() ? stbi_failure_reason() : "decode failed");
    return -1;
  }
  if (width != ARTWORK_SOURCE_WIDTH || height != ARTWORK_SOURCE_HEIGHT) {
    stbi_image_free(rgba);
    snprintf(decode_error, sizeof decode_error,
             "decoded dimensions %d x %d", width, height);
    return -1;
  }

  for (int y = 0; y < ARTWORK_PREVIEW_HEIGHT; y++) {
    for (int x = 0; x < ARTWORK_PREVIEW_WIDTH; x++) {
      unsigned r = 0, g = 0, b = 0, a = 0;
      for (int dy = 0; dy < 2; dy++) {
        for (int dx = 0; dx < 2; dx++) {
          size_t i = ((size_t)(y * 2 + dy) * ARTWORK_SOURCE_WIDTH +
                      (size_t)(x * 2 + dx)) * 4;
          r += rgba[i];
          g += rgba[i + 1];
          b += rgba[i + 2];
          a += rgba[i + 3];
        }
      }
      r /= 4;
      g /= 4;
      b /= 4;
      a /= 4;
      r = r * a / 255;
      g = g * a / 255;
      b = b * a / 255;
      pixels[y * ARTWORK_PREVIEW_WIDTH + x] =
          (r << 24) | (g << 16) | (b << 8) | 0xFF;
    }
  }

  stbi_image_free(rgba);
  return 0;
}
