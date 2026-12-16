#include "viewfinder.h"
#include <stdatomic.h>
#include <stdlib.h>
#include "app.h"
#include "bsp/esp-bsp.h"
#include "esp_camera.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "img.h"
#include "media.h"
#include "motion.h"
#include "ui.h"

static const char *TAG = "cam";
enum { PAUSED, LIVE, FREEZE, FOCUS };
static atomic_int s_mode = PAUSED;
static _Atomic(camera_fb_t *) s_held;
static _Atomic(uint16_t *) s_picture;  // screen-sized copy of the held photo
static atomic_int s_held_turn, s_shot_w, s_shot_h, s_shot_turn, s_flips, s_focus = FOCUS_FIXED;
static TaskHandle_t s_task;
static uint16_t *s_view[2];

// Camera task only.
static bool s_full;        // the sensor is at photo size
static int s_flips_now;    // what the sensor has been told
static int s_quality = 10; // JPEG quality for photos: lower is better and bigger

#define PREVIEW_QUALITY 12
#define SETTLE_FRAMES 2    // full-size frames thrown away while exposure catches up with the size change
#define LUCKY_FRAMES 4     // then up to this many chances to catch a steady moment
#define STEADY_DPS 4.0f    // what counts as steady at first; doubles with every chance used

// Waveshare tested 20 MHz, but with raw pixels, not JPEG. If no picture arrives, drop to 10 MHz by itself.
// Never use 16 MHz: this driver treats exactly that value as a request for a different DMA mode.
#define CLOCK_FAST 20000000
#define CLOCK_SAFE 10000000

static void apply_flips(sensor_t *sensor)
{
    const int want = atomic_load(&s_flips);
    if (want == s_flips_now) return;
    sensor->set_hmirror(sensor, want & 1);
    sensor->set_vflip(sensor, want >> 1);
    s_flips_now = want;
}

// The sensor drives the lens motor, if there is one, from a 10-bit number split over two registers.
static void move_lens(sensor_t *sensor, int position)
{
    sensor->set_reg(sensor, 0x3602, 0xF0, (position & 0x0F) << 4);
    sensor->set_reg(sensor, 0x3603, 0xBF, position >> 4);  // bit 7 is the motor's power-down switch
}

static esp_err_t sensor_init(int clock_hz)
{
    const camera_config_t config = {
        .pin_pwdn = -1, .pin_reset = -1, .pin_xclk = BSP_CAMERA_XCLK,
        .pin_sccb_sda = -1, .pin_sccb_scl = -1, .sccb_i2c_port = BSP_I2C_NUM,  // shares the board's I2C bus
        .pin_d7 = BSP_CAMERA_D7, .pin_d6 = BSP_CAMERA_D6, .pin_d5 = BSP_CAMERA_D5, .pin_d4 = BSP_CAMERA_D4,
        .pin_d3 = BSP_CAMERA_D3, .pin_d2 = BSP_CAMERA_D2, .pin_d1 = BSP_CAMERA_D1, .pin_d0 = BSP_CAMERA_D0,
        .pin_vsync = BSP_CAMERA_VSYNC, .pin_href = BSP_CAMERA_HREF, .pin_pclk = BSP_CAMERA_PCLK,
        .xclk_freq_hz = clock_hz, .ledc_timer = LEDC_TIMER_0, .ledc_channel = LEDC_CHANNEL_0,
        // JPEG from the sensor, not RGB: about 40 KB per preview frame instead of 614 KB, which is what keeps
        // PSRAM bandwidth free for the display and Wi-Fi. The one buffer is sized for a full photo (sdkconfig).
        .pixel_format = PIXFORMAT_JPEG, .frame_size = FRAMESIZE_VGA, .jpeg_quality = PREVIEW_QUALITY,
        .fb_count = 1, .fb_location = CAMERA_FB_IN_PSRAM, .grab_mode = CAMERA_GRAB_WHEN_EMPTY,
    };
    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK) return err;
    s_full = false;
    s_flips_now = 0;  // the driver's reset cleared both
    sensor_t *sensor = esp_camera_sensor_get();
    if (!sensor) return ESP_FAIL;
    apply_flips(sensor);
    const int focus = atomic_load(&s_focus);
    if (focus >= 0) move_lens(sensor, focus);
    return ESP_OK;
}

static void full_size(bool full)
{
    sensor_t *sensor = esp_camera_sensor_get();
    if (full == s_full || !sensor) return;
    sensor->set_quality(sensor, full ? s_quality : PREVIEW_QUALITY);
    if (sensor->set_framesize(sensor, full ? FRAMESIZE_QSXGA : FRAMESIZE_VGA) != 0) ESP_LOGE(TAG, "size change failed");
    s_full = full;  // also after a failure: the size of every frame is checked anyway
}

static bool is_photo_size(const camera_fb_t *frame)
{
    int w, h;
    return jpeg_size(frame->buf, frame->len, &w, &h) && w == PHOTO_W && h == PHOTO_H;
}

// One full-size frame, as steady as these hands will allow. NULL if the child left or nothing usable came.
static camera_fb_t *full_photo(void)
{
    const int64_t started = esp_timer_get_time();
    full_size(true);
    int good = 0, misses = 0;
    float limit = STEADY_DPS;
    motion_shake();
    while (atomic_load(&s_mode) == FREEZE && misses < 2) {
        camera_fb_t *frame = esp_camera_fb_get();
        if (!frame) {
            // 4 s without a frame. The likely reason is a scene so detailed that its JPEG overflows the buffer
            // ("FB-OVF" in the log), so compress harder, and keep doing so until the next restart.
            misses++;
            s_quality += 6;
            sensor_t *sensor = esp_camera_sensor_get();
            if (sensor) sensor->set_quality(sensor, s_quality);
            ESP_LOGW(TAG, "no full-size frame; trying quality %d", s_quality);
            continue;
        }
        const float shake = motion_shake();
        if (is_photo_size(frame) && ++good > SETTLE_FRAMES) {
            if (shake <= limit || good == SETTLE_FRAMES + LUCKY_FRAMES) {
                ESP_LOGI(TAG, "photo %dx%d, %u KB, quality %d, frame %d, shake %.1f deg/s, %d ms", PHOTO_W, PHOTO_H,
                         (unsigned)(frame->len / 1024), s_quality, good, (double)shake,
                         (int)((esp_timer_get_time() - started) / 1000));
                return frame;
            }
            limit *= 2;
        }
        esp_camera_fb_return(frame);
    }
    return NULL;
}

// Better a small photo than none.
static camera_fb_t *small_photo(void)
{
    full_size(false);
    for (int tries = 0; tries < 4 && atomic_load(&s_mode) == FREEZE; tries++) {
        camera_fb_t *frame = esp_camera_fb_get();
        if (!frame) return NULL;
        int w, h;
        if (tries > 0 && jpeg_size(frame->buf, frame->len, &w, &h) && w < PHOTO_W) {
            ESP_LOGW(TAG, "fell back to a %dx%d photo", w, h);
            return frame;
        }
        esp_camera_fb_return(frame);
    }
    return NULL;
}

static void shoot(void)
{
    const int w = atomic_load(&s_shot_w), h = atomic_load(&s_shot_h), turn = atomic_load(&s_shot_turn);
    camera_fb_t *frame = full_photo();
    if (!frame && atomic_load(&s_mode) == FREEZE) frame = small_photo();
    uint16_t *picture = frame && w ? img_cover(frame->buf, frame->len, w, h, turn) : NULL;

    int expected = FREEZE;
    if (frame && atomic_compare_exchange_strong(&s_mode, &expected, PAUSED)) {
        atomic_store(&s_held_turn, turn);
        free(atomic_exchange(&s_picture, picture));
        atomic_store(&s_held, frame);
        app_post(EV_FROZEN, 0, 0);
        full_size(false);  // the sensor idles while the frame is held, so this is a quiet moment for it
        return;
    }
    free(picture);
    if (frame) esp_camera_fb_return(frame);
    full_size(false);
    expected = FREEZE;
    if (atomic_compare_exchange_strong(&s_mode, &expected, LIVE)) app_post(EV_CAMERA_FAILED, 0, 0);
}

// A sharper picture makes a bigger JPEG, so the file size is a focus meter that costs nothing.
static size_t sharpness(sensor_t *sensor, int position)
{
    move_lens(sensor, position);
    size_t total = 0;
    for (int i = 0; i < 4; i++) {  // two frames for the lens to arrive, two to measure
        camera_fb_t *frame = esp_camera_fb_get();
        if (!frame) return 0;
        if (i >= 2) total += frame->len;
        esp_camera_fb_return(frame);
    }
    return total / 2;
}

static int find_focus(void)
{
    enum { STOPS = 9 };
    sensor_t *sensor = esp_camera_sensor_get();
    if (!sensor) return FOCUS_FIXED;
    full_size(false);
    motion_shake();
    const int was[2] = {sensor->get_reg(sensor, 0x3602, 0xFF), sensor->get_reg(sensor, 0x3603, 0xFF)};
    size_t size[STOPS], least = SIZE_MAX, most = 0;
    int best = 0;
    for (int i = 0; i < STOPS; i++) {
        size[i] = sharpness(sensor, i * 1023 / (STOPS - 1));
        if (size[i] > most) { most = size[i]; best = i; }
        if (size[i] < least) least = size[i];
        ESP_LOGI(TAG, "focus: lens %d gives %u bytes", i * 1023 / (STOPS - 1), (unsigned)size[i]);
    }
    // Go back to the sharpest and blurriest stops. A real lens repeats itself; a changing scene does not.
    int worst = 0;
    for (int i = 0; i < STOPS; i++) if (size[i] == least) worst = i;
    const size_t again_least = sharpness(sensor, worst * 1023 / (STOPS - 1));
    const size_t again_most = sharpness(sensor, best * 1023 / (STOPS - 1));
    const float shake = motion_shake();
    const size_t swing = most - least;
    const size_t drift = (size_t)(labs((long)again_most - (long)most) + labs((long)again_least - (long)least));
    ESP_LOGI(TAG, "focus: swing %u, drift %u, shake %.1f deg/s", (unsigned)swing, (unsigned)drift, (double)shake);
    const bool unsteady = !least || shake > 25 || (swing * 10 > most && drift * 2 > swing);
    if (!unsteady && swing * 10 > most) return best * 1023 / (STOPS - 1);  // the lens is already there
    sensor->set_reg(sensor, 0x3602, 0xFF, was[0]);
    sensor->set_reg(sensor, 0x3603, 0xFF, was[1]);
    return unsteady ? FOCUS_UNSTEADY : FOCUS_FIXED;  // under 10% difference: the lens did not move
}

static void view_task(void *arg)
{
    (void)arg;
    bool stale = true, dead = false;
    int back = 0, misses = 0, clock = CLOCK_FAST;
    while (true) {
        const int mode = atomic_load(&s_mode);
        if (dead || mode == PAUSED || atomic_load(&s_held)) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            stale = true;
            continue;
        }
        if (mode == FREEZE) {
            shoot();
            stale = true;
            continue;
        }
        if (mode == FOCUS) {
            const int found = find_focus();
            if (found != FOCUS_UNSTEADY) atomic_store(&s_focus, found);
            int expected = FOCUS;
            atomic_compare_exchange_strong(&s_mode, &expected, LIVE);
            app_post(EV_FOCUS_DONE, found, 0);
            continue;
        }
        full_size(false);  // in case a photo was abandoned half way
        sensor_t *sensor = esp_camera_sensor_get();
        if (sensor) apply_flips(sensor);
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
        if (stale) {  // captured before the pause, or at the photo size
            stale = is_photo_size(frame);
            esp_camera_fb_return(frame);
            continue;
        }
        // The sensor is fixed to the case, so when the screen turns, the picture has to turn the other way.
        const int turn = ui_turned();
        const bool wide = turn & 1;
        if (img_jpeg_into(frame->buf, frame->len, wide ? VIEW_H : VIEW_W, wide ? VIEW_W : VIEW_H, turn, s_view[back]) &&
            atomic_load(&s_mode) != PAUSED) {
            misses = 0;
            ui_view_frame(s_view[back], turn);
            back ^= 1;
        }
        esp_camera_fb_return(frame);
        vTaskDelay(1);
    }
}

bool viewfinder_start(bool mirror, bool flip, int focus)
{
    viewfinder_set_flips(mirror, flip);
    atomic_store(&s_focus, focus);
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
void viewfinder_set_flips(bool mirror, bool flip) { atomic_store(&s_flips, mirror | flip << 1); }

void viewfinder_find_focus(void)
{
    int expected = LIVE;
    atomic_compare_exchange_strong(&s_mode, &expected, FOCUS);
}

bool viewfinder_freeze(int w, int h, int turn)
{
    if (!s_task || atomic_load(&s_mode) != LIVE) return false;  // a second press while freezing does nothing
    atomic_store(&s_shot_w, w);
    atomic_store(&s_shot_h, h);
    atomic_store(&s_shot_turn, turn);
    int expected = LIVE;
    return atomic_compare_exchange_strong(&s_mode, &expected, FREEZE);
}

bool viewfinder_frozen(photo_t *photo)
{
    camera_fb_t *frame = atomic_load(&s_held);
    if (!frame) return false;
    *photo = (photo_t){.jpeg = frame->buf, .size = frame->len, .turn = atomic_load(&s_held_turn)};
    return true;
}

uint16_t *viewfinder_take_picture(void) { return atomic_exchange(&s_picture, NULL); }

void viewfinder_release(void)
{
    free(atomic_exchange(&s_picture, NULL));
    camera_fb_t *frame = atomic_exchange(&s_held, NULL);
    if (!frame) return;
    esp_camera_fb_return(frame);
    xTaskNotifyGive(s_task);
}
