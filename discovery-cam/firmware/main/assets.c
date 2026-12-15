#include "assets.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char name[24];
    uint16_t kind, w, h, reserved;
    uint32_t offset, size;
} entry_t;
_Static_assert(sizeof(entry_t) == 40, "must match tools/make_assets.py");
enum { KIND_RGB565 = 1, KIND_RGB565A8 = 2, KIND_WAV = 3 };

static const uint8_t *s_blob;
static const entry_t *s_entries;
static uint32_t s_count;
static lv_image_dsc_t *s_images;

bool assets_init(const uint8_t *blob, size_t size)
{
    if (size < 16 || memcmp(blob, "DCA1", 4)) return false;
    memcpy(&s_count, blob + 4, 4);
    if (s_count > 512 || 16 + s_count * sizeof(entry_t) > size) return false;
    s_blob = blob;
    s_entries = (const entry_t *)(blob + 16);
    s_images = calloc(s_count, sizeof(*s_images));
    if (!s_images) return false;
    for (uint32_t i = 0; i < s_count; i++) {
        const entry_t *e = &s_entries[i];
        if (e->offset > size || e->size > size - e->offset) return false;
        if (e->kind == KIND_WAV) continue;
        s_images[i] = (lv_image_dsc_t){
            .header = {.magic = LV_IMAGE_HEADER_MAGIC, .w = e->w, .h = e->h, .stride = e->w * 2,
                       .cf = e->kind == KIND_RGB565 ? LV_COLOR_FORMAT_RGB565 : LV_COLOR_FORMAT_RGB565A8},
            .data_size = e->size,
            .data = blob + e->offset,
        };
    }
    return true;
}

static int find(const char *name, bool prefix)
{
    const size_t len = prefix ? strlen(name) : sizeof(s_entries[0].name);
    for (uint32_t i = 0; i < s_count; i++)
        if (!strncmp(s_entries[i].name, name, len)) return (int)i;
    return -1;
}

const lv_image_dsc_t *asset_image(const char *name)
{
    const int i = find(name, false);
    return i >= 0 && s_entries[i].kind != KIND_WAV ? &s_images[i] : NULL;
}

bool asset_sound(const char *name, const uint8_t **wav, size_t *size)
{
    const int i = find(name, false);
    if (i < 0 || s_entries[i].kind != KIND_WAV) return false;
    *wav = s_blob + s_entries[i].offset;
    *size = s_entries[i].size;
    return true;
}

bool asset_tile(int page, int slot, const char **label, const lv_image_dsc_t **image)
{
    char prefix[32];
    snprintf(prefix, sizeof prefix, "tile%d%d:", page + 1, slot + 1);
    const int i = find(prefix, true);
    if (i < 0) return false;
    *label = s_entries[i].name + strlen(prefix);
    *image = &s_images[i];
    return true;
}
