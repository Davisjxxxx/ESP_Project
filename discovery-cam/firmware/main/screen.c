#include "screen.h"
#include <stdint.h>
#include "bsp/esp-bsp.h"
#include "img.h"
#include "lvgl.h"
#include "lvgl_private.h"  // flush_cb, to wrap the board package's own
#include "ui.h"

static lv_display_flush_cb_t s_to_panel;
static uint16_t *s_turned;

// LVGL has drawn the whole screen as the child sees it. Turn it to the way the panel scans, in small blocks:
// walking down whole columns of PSRAM would miss the cache on every pixel.
static void turn_frame(const uint16_t *in, uint16_t *out, lv_display_rotation_t turn)
{
    enum { W = SCREEN_W, H = SCREEN_H, B = 16 };
    for (int by = 0; by < H; by += B)
        for (int bx = 0; bx < W; bx += B)
            for (int y = by; y < by + B; y++)
                for (int x = bx; x < bx + B; x++)
                    out[y * W + x] = turn == LV_DISPLAY_ROTATION_90    ? in[x * H + (H - 1 - y)]
                                     : turn == LV_DISPLAY_ROTATION_270 ? in[(W - 1 - x) * H + y]
                                                                       : in[(H - 1 - y) * W + (W - 1 - x)];
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    const lv_display_rotation_t turn = lv_display_get_rotation(display);
    if (turn == LV_DISPLAY_ROTATION_0) {
        s_to_panel(display, area, pixels);
        return;
    }
    const lv_area_t panel = {0, 0, SCREEN_W - 1, SCREEN_H - 1};
    turn_frame((const uint16_t *)pixels, s_turned, turn);
    s_to_panel(display, &panel, (uint8_t *)s_turned);
}

bool screen_start(void)
{
    s_turned = img_alloc(SCREEN_W, SCREEN_H);
    if (!s_turned) return false;
    bsp_display_lock(0);
    lv_display_t *display = lv_display_get_default();
    s_to_panel = display->flush_cb;
    lv_display_set_flush_cb(display, flush);
    bsp_display_unlock();
    return true;
}
