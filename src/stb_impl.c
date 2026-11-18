/* stb_image implementation unit. Public domain / MIT (nothings/stb).
   Memory-only, JPEG+PNG only - keeps the build small on the Wii. */
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#include "stb_image.h"