#include "viewfinder.h"
#include <stdatomic.h>
#include "app.h"
#include "bsp/esp-bsp.h"
#include "esp_camera.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "img.h"
#include "ui.h"

static const char *TAG = "cam";
enum { PAUSED, LIVE, FREEZE };
static atomic_int s_mode = PAUSED;
static _Atomic(camera_fb_t *) s_held;
static TaskHandle_t s_task;
static uint16_t *s_view[2];

// Waveshare tested 20 MHz, but with raw pixels, not JPEG. If no picture arrives, drop to 10 MHz by itself.
// Never use 16 MHz: this driver treats exactly that value as a request for a different DMA mode.
#define CLOCK_FAST 20000000
#define CLOCK_SAFE 10000000

static esp_err_t sensor_init(int clock_hz)
{
    const camera_config_t config = {
        .pin_pwdn = -1, .pin_reset = -1, .pin_xclk = BSP_CAMERA_XCLK,
        .pin_sccb_sda = -1, .pin_sccb_scl = -1, .sccb_i2c_port = BSP_I2C_NUM,  // shares the board's I2C bus
        .pin_d7 = BSP_CAMERA_D7, .pin_d6 = BSP_CAMERA_D6, .pin_d5 = BSP_CAMERA_D5, .pin_d4 = BSP_CAMERA_D4,
        .pin_d3 = BSP_CAMERA_D3, .pin_d2 = BSP_CAMERA_D2, .pin_d1 = BSP_CAMERA_D1, .pin_d0 = BSP_CAMERA_D0,
        .pin_vsync = BSP_CAMERA_VSYNC, .pin_href = BSP_CAMERA_HREF, .pin_pclk = BSP_CAMERA_PCLK,
        .xclk_freq_hz = clock_hz, .ledc_timer = LEDC_TIMER_0, .ledc_channel = LEDC_CHANNEL_0,
        // JPEG from the sensor, not RGB: about 40 KB per VGA frame instead of 614 KB, which is what keeps
        // PSRAM bandwidth free for the display and Wi-Fi. The upload is this same JPEG, untouched.
        .pixel_format = PIXFORMAT_JPEG, .frame_size = FRAMESIZE_VGA, .jpeg_quality = 12,
        .fb_count = 1, .fb_location = CAMERA_FB_IN_PSRAM, .grab_mode = CAMERA_GRAB_WHEN_EMPTY,
    };
    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK) return err;
    sensor_t *sensor = esp_camera_sensor_get();
    if (sensor && sensor->set_vflip) sensor->set_vflip(sensor, 1);  // how the module is mounted on this board
    return ESP_OK;
}

static void view_task(void *arg)
{
    (void)arg;
    bool stale = true, dead = false;
    int back = 0, misses = 0, clock = CLOCK_FAST;
    while (true) {
        if (dead || atomic_load(&s_mode) == PAUSED || atomic_load(&s_held)) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            stale = true;
            continue;
        }
        camera_fb_t *frame = esp_camera_fb_get();
        if (!frame) {
            if (atomic_load(&s_mode) == PAUSED) continue;  // child already left Camera; do not touch shared I2C now
            if (clock == CLOCK_FAST) {  // one miss already means about 8 s without a picture
                clock = CLOCK_SAFE;
                esp_camera_deinit();     // safe: nobody holds the frame here
                const esp_err_t err = sensor_init(clock);
                ESP_LOGW(TAG, "no picture at 20 MHz, trying 10 MHz: %s", esp_err_to_name(err));
                if (err != ESP_OK) {
                    dead = true;
                    app_post(EV_CAMERA_FAILED, 0, 0);
                    continue;
                }
            } else if (++misses == 2) {
                app_post(EV_CAMERA_FAILED, 0, 0);
            }
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (stale) {  // captured before the pause
            stale = false;
            esp_camera_fb_return(frame);
            continue;
        }
        const bool drawn = img_jpeg_into(frame->buf, frame->len, VIEW_W, VIEW_H, s_view[back]);
        int expected = FREEZE;
        if (atomic_load(&s_mode) != PAUSED && drawn) {
            misses = 0;
            ui_view_frame(s_view[back]);
            back ^= 1;
            if (atomic_compare_exchange_strong(&s_mode, &expected, PAUSED)) {
                atomic_store(&s_held, frame);
                app_post(EV_FROZEN, 0, 0);
                continue;
            }
        }
        esp_camera_fb_return(frame);
        vTaskDelay(1);
    }
}

bool viewfinder_start(void)
{
    s_view[0] = img_alloc(VIEW_W, VIEW_H);
    s_view[1] = img_alloc(VIEW_W, VIEW_H);
    if (!s_view[0] || !s_view[1]) return false;
    const esp_err_t err = sensor_init(CLOCK_FAST);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "camera: %s", esp_err_to_name(err));
        return false;
    }
    return xTaskCreatePinnedToCore(view_task, "view", 8192, NULL, 4, &s_task, 1) == pdPASS;
}

static void set_mode(int mode)
{
    if (!s_task) return;
    atomic_store(&s_mode, mode);
    xTaskNotifyGive(s_task);
}

void viewfinder_live(void) { set_mode(LIVE); }
void viewfinder_pause(void) { set_mode(PAUSED); }

void viewfinder_freeze(void)
{
    int expected = LIVE;  // a second press while freezing does nothing
    atomic_compare_exchange_strong(&s_mode, &expected, FREEZE);
}

bool viewfinder_frozen(const uint8_t **jpeg, size_t *size)
{
    camera_fb_t *frame = atomic_load(&s_held);
    if (!frame) return false;
    *jpeg = frame->buf;
    *size = frame->len;
    return true;
}

void viewfinder_release(void)
{
    camera_fb_t *frame = atomic_exchange(&s_held, NULL);
    if (!frame) return;
    esp_camera_fb_return(frame);
    xTaskNotifyGive(s_task);
}
