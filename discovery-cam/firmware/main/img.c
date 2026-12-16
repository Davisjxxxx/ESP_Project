#include <stdbool.h>
#include "img.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_jpeg_dec.h"
#include "esp_jpeg_enc.h"
#include "esp_log.h"
#include "lvgl.h"
#include "media.h"
#include "src/libs/lodepng/lodepng.h"

static const char *TAG = "img";
#define MAX_PNG_PIXELS (256 * 1024)  // decoding a PNG takes about 8 bytes per pixel for a moment

uint16_t *img_alloc(int w, int h)
{
    return heap_caps_aligned_calloc(16, 1, (size_t)w * h * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

// The decoder scales first and turns last, so it needs the size before turning.
bool img_jpeg_into(const uint8_t *jpeg, size_t size, int w, int h, int turn, uint16_t *out)
{
    const int scaled_w = turn & 1 ? h : w, scaled_h = turn & 1 ? w : h;
    int jw, jh;
    if (!jpeg_size(jpeg, size, &jw, &jh)) return false;
    jpeg_dec_config_t config = DEFAULT_JPEG_DEC_CONFIG();
    config.output_type = JPEG_PIXEL_FORMAT_RGB565_LE;
    config.rotate = (jpeg_rotate_t)turn;  // JPEG_ROTATE_0D to 270D are 0 to 3, clockwise
    if (jw != scaled_w || jh != scaled_h) config.scale = (jpeg_resolution_t){.width = scaled_w, .height = scaled_h};
    jpeg_dec_handle_t decoder = NULL;
    if (jpeg_dec_open(&config, &decoder) != JPEG_ERR_OK) return false;
    jpeg_dec_io_t io = {.inbuf = (uint8_t *)jpeg, .inbuf_len = (int)size, .outbuf = (uint8_t *)out};
    jpeg_dec_header_info_t header;
    int needed = 0;
    jpeg_error_t err = jpeg_dec_parse_header(decoder, &io, &header);
    if (err == JPEG_ERR_OK) err = jpeg_dec_get_outbuf_len(decoder, &needed);
    if (err == JPEG_ERR_OK && needed != w * h * 2) err = JPEG_ERR_INVALID_PARAM;  // never write past `out`
    if (err == JPEG_ERR_OK) err = jpeg_dec_process(decoder, &io);
    jpeg_dec_close(decoder);
    return err == JPEG_ERR_OK;
}

static uint16_t *cover_jpeg(const uint8_t *file, size_t size, int w, int h, int turn)
{
    int jw, jh;
    if (!jpeg_size(file, size, &jw, &jh)) {
        ESP_LOGW(TAG, "progressive or damaged JPEG; re-save it or use tools/make_tiles.py");
        return NULL;
    }
    // Scale so the picture just covers w x h. The decoder wants multiples of 8 and at most 8x shrink.
    const int need_w = turn & 1 ? h : w, need_h = turn & 1 ? w : h;
    const float k = (float)need_w / jw > (float)need_h / jh ? (float)need_w / jw : (float)need_h / jh;
    int sw = ((int)(jw * k + 7.99f)) & ~7, sh = ((int)(jh * k + 7.99f)) & ~7;
    if (sw < (jw + 7) / 8) sw = ((jw + 7) / 8 + 7) & ~7;
    if (sh < (jh + 7) / 8) sh = ((jh + 7) / 8 + 7) & ~7;
    if (sw > jw || sh > jh || (size_t)sw * sh > MAX_PNG_PIXELS) return NULL;  // tiny or enormous picture
    if (turn & 1) { const int t = sw; sw = sh; sh = t; }
    uint16_t *px = img_alloc(sw, sh);
    if (!px || !img_jpeg_into(file, size, sw, sh, turn, px)) { free(px); return NULL; }
    const int left = (sw - w) / 2, top = (sh - h) / 2;
    for (int y = 0; y < h; y++) memmove(px + y * w, px + (top + y) * sw + left, w * 2);
    return px;
}

static uint16_t *cover_png(const uint8_t *file, size_t size, int w, int h)
{
    uint32_t pw, ph;
    if (!png_size(file, size, &pw, &ph) || (uint64_t)pw * ph > MAX_PNG_PIXELS) {
        ESP_LOGW(TAG, "PNG too large; use tools/make_tiles.py to shrink it");
        return NULL;
    }
    // LVGL's copy of lodepng hands back an lv_draw_buf_t, not raw pixels, whatever its prototype says.
    lv_draw_buf_t *decoded = NULL;
    unsigned rw, rh;
    uint16_t *px = img_alloc(w, h);
    if (px && lodepng_decode32((unsigned char **)&decoded, &rw, &rh, file, size) == 0 && decoded) {
        const uint8_t *rgba = decoded->data;
        const float k = (float)rw / w < (float)rh / h ? (float)rw / w : (float)rh / h;
        const float x0 = (rw - w * k) / 2, y0 = (rh - h * k) / 2;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                const uint8_t *p = rgba + 4 * ((unsigned)(y0 + (y + 0.5f) * k) * rw + (unsigned)(x0 + (x + 0.5f) * k));
                const unsigned a = p[3];  // transparent areas become white
                const unsigned r = (p[0] * a + 255 * (255 - a)) / 255, g = (p[1] * a + 255 * (255 - a)) / 255,
                               b = (p[2] * a + 255 * (255 - a)) / 255;
                px[y * w + x] = (r >> 3) << 11 | (g >> 2) << 5 | b >> 3;
            }
        }
    } else {
        free(px);
        px = NULL;
    }
    if (decoded) lv_draw_buf_destroy(decoded);
    return px;
}

uint16_t *img_cover(const uint8_t *file, size_t size, int w, int h, int turn)
{
    if (size < 4) return NULL;
    return file[0] == 0xFF ? cover_jpeg(file, size, w, h, turn) : cover_png(file, size, w, h);
}

uint8_t *img_to_jpeg(const uint16_t *pixels, int w, int h, size_t *size)
{
    const int raw = w * h * 2;  // no JPEG at this quality comes near the size of the pixels
    uint8_t *out = heap_caps_malloc(raw, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!out) return NULL;
    jpeg_enc_config_t config = DEFAULT_JPEG_ENC_CONFIG();
    config.width = w;
    config.height = h;
    config.src_type = JPEG_PIXEL_FORMAT_RGB565_LE;
    config.subsampling = JPEG_SUBSAMPLE_420;
    config.quality = 90;
    jpeg_enc_handle_t encoder = NULL;
    int made = 0;
    jpeg_error_t err = jpeg_enc_open(&config, &encoder);
    if (err == JPEG_ERR_OK) {
        err = jpeg_enc_process(encoder, (const uint8_t *)pixels, raw, out, raw, &made);
        jpeg_enc_close(encoder);
    }
    if (err != JPEG_ERR_OK || made <= 0) { free(out); return NULL; }
    *size = made;
    return out;
}

uint8_t *file_load(const char *path, size_t max, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t *data = NULL;
    if (fseek(f, 0, SEEK_END) == 0) {
        const long n = ftell(f);
        if (n > 0 && (size_t)n <= max) {
            rewind(f);
            data = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (data && fread(data, 1, n, f) == (size_t)n) *size = n;
            else { free(data); data = NULL; }
        }
    }
    fclose(f);
    return data;
}
