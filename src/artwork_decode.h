#ifndef ARTWORK_DECODE_H
#define ARTWORK_DECODE_H

#include "common.h"

#define ARTWORK_SOURCE_WIDTH 128
#define ARTWORK_SOURCE_HEIGHT 128
#define ARTWORK_PREVIEW_WIDTH 64
#define ARTWORK_PREVIEW_HEIGHT 64
#define ARTWORK_PREVIEW_PIXELS (ARTWORK_PREVIEW_WIDTH * ARTWORK_PREVIEW_HEIGHT)

int artwork_decode_preview(const u8 *data, size_t len, u32 *pixels,
                           size_t pixel_capacity);
const char *artwork_decode_error(void);

#endif
