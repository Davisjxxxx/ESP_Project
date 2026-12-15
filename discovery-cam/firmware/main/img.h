// Decode JPEG or PNG to RGB565, scaled and centre-cropped to exactly fill w x h. Result is in PSRAM; free() it.
#pragma once
#include <stddef.h>
#include <stdint.h>

uint16_t *img_alloc(int w, int h);
// `out` must come from img_alloc(w, h). Exact-size or whole-image scaling only: no crop, no extra memory.
bool img_jpeg_into(const uint8_t *jpeg, size_t size, int w, int h, uint16_t *out);
uint16_t *img_cover(const uint8_t *file, size_t size, int w, int h);
// Read a whole file into PSRAM. NULL if missing, empty or larger than max.
uint8_t *file_load(const char *path, size_t max, size_t *size);
