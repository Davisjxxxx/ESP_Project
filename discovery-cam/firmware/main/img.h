// Pictures in and out. Everything on screen is RGB565 in PSRAM; free() what these return.
// `turn` is clockwise quarter turns. w and h are always the size after turning.
#pragma once
#include <stddef.h>
#include <stdint.h>

uint16_t *img_alloc(int w, int h);
// `out` must come from img_alloc(w, h). Exact-size or whole-image scaling only: no crop, no extra memory.
bool img_jpeg_into(const uint8_t *jpeg, size_t size, int w, int h, int turn, uint16_t *out);
// JPEG or PNG, scaled and centre-cropped to exactly fill w x h. PNGs are never turned.
uint16_t *img_cover(const uint8_t *file, size_t size, int w, int h, int turn);
// w and h must be multiples of 8, and `pixels` must come from img_alloc or img_cover.
uint8_t *img_to_jpeg(const uint16_t *pixels, int w, int h, size_t *size);
// Read a whole file into PSRAM. NULL if missing, empty or larger than max.
uint8_t *file_load(const char *path, size_t max, size_t *size);
