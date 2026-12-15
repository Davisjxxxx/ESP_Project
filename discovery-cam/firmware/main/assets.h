// Read-only pictures and sounds linked into the firmware (assets.bin, built by tools/make_assets.py).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "lvgl.h"

bool assets_init(const uint8_t *blob, size_t size);
const lv_image_dsc_t *asset_image(const char *name);  // NULL if missing
bool asset_sound(const char *name, const uint8_t **wav, size_t *size);
// Default picture-book tile. Page and slot count from 0. Returns false past the last one.
bool asset_tile(int page, int slot, const char **label, const lv_image_dsc_t **image);
