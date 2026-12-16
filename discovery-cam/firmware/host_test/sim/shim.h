// Just enough of ESP-IDF, FreeRTOS and the Waveshare board package to run the real app code on a PC.
// Time runs SPEED times faster than real life, so a full lesson takes about a second.
#pragma once
#include <dirent.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lvgl.h"

#ifndef SPEED
#define SPEED 8
#endif

// esp_err, log, heap
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NVS_NO_FREE_PAGES 0x110d
#define ESP_ERR_NVS_NEW_VERSION_FOUND 0x1110
const char *esp_err_to_name(esp_err_t e);
void sim_log(const char *level, const char *tag, const char *format, ...) __attribute__((format(printf, 3, 4)));
#define ESP_LOGI(t, ...) sim_log("I", t, __VA_ARGS__)
#define ESP_LOGW(t, ...) sim_log("W", t, __VA_ARGS__)
#define ESP_LOGE(t, ...) sim_log("E", t, __VA_ARGS__)
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_INTERNAL 4
#define MALLOC_CAP_DMA 8
#define heap_caps_malloc(n, c) malloc(n)
#define heap_caps_calloc(a, b, c) calloc(a, b)
void *heap_caps_aligned_calloc(size_t align, size_t n, size_t size, int caps);
#define heap_caps_aligned_alloc(a, n, c) aligned_alloc(a, ((n) + (a) - 1) / (a) * (a))
#define heap_caps_get_free_size(c) ((size_t)0)
#define heap_caps_get_minimum_free_size(c) ((size_t)0)
#define heap_caps_get_largest_free_block(c) ((size_t)0)
bool esp_ptr_external_ram(const void *p);  // false for the built-in assets

// FreeRTOS
typedef struct sim_queue *QueueHandle_t, *SemaphoreHandle_t;
typedef struct sim_task *TaskHandle_t;
typedef uint32_t TickType_t;
#define portMAX_DELAY 0xFFFFFFFFu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define pdTRUE 1
#define pdPASS 1
QueueHandle_t xQueueCreate(int length, size_t size);
int xQueueSend(QueueHandle_t q, const void *item, TickType_t wait);
int xQueueReceive(QueueHandle_t q, void *item, TickType_t wait);
#define xSemaphoreCreateBinary() xQueueCreate(1, 0)
#define xSemaphoreTake(s, wait) xQueueReceive(s, NULL, wait)
#define xSemaphoreGive(s) xQueueSend(s, NULL, 0)
int xTaskCreatePinnedToCore(void (*f)(void *), const char *name, int stack, void *arg, int priority, TaskHandle_t *out, int core);
TaskHandle_t xTaskGetHandle(const char *name);
#define uxTaskGetStackHighWaterMark(t) ((unsigned)0)
#define xTaskCreatePinnedToCoreWithCaps(f, n, s, a, p, o, c, caps) xTaskCreatePinnedToCore(f, n, s, a, p, o, c)
uint32_t ulTaskNotifyTake(int clear, TickType_t wait);
void xTaskNotifyGive(TaskHandle_t t);
void vTaskDelay(TickType_t ticks);
void vTaskDelete(TaskHandle_t t);

// Timers
typedef struct sim_timer *esp_timer_handle_t;
typedef struct { void (*callback)(void *); const char *name; } esp_timer_create_args_t;
int64_t esp_timer_get_time(void);
esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out);
esp_err_t esp_timer_start_once(esp_timer_handle_t t, uint64_t us);
esp_err_t esp_timer_stop(esp_timer_handle_t t);

// NVS
typedef int nvs_handle_t;
enum { NVS_READONLY, NVS_READWRITE };
esp_err_t nvs_flash_init(void);
esp_err_t nvs_open(const char *space, int mode, nvs_handle_t *out);
esp_err_t nvs_get_str(nvs_handle_t h, const char *key, char *out, size_t *size);
void nvs_close(nvs_handle_t h);
esp_err_t nvs_flash_init_partition(const char *label);
esp_err_t nvs_flash_erase_partition(const char *label);
esp_err_t nvs_open_from_partition(const char *label, const char *space, int mode, nvs_handle_t *out);
esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *out, size_t *size);
esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *data, size_t size);
esp_err_t nvs_commit(nvs_handle_t h);

// Wi-Fi and events
typedef const char *esp_event_base_t;
extern const char WIFI_EVENT[], IP_EVENT[];
enum { WIFI_EVENT_STA_START, WIFI_EVENT_STA_DISCONNECTED, IP_EVENT_STA_GOT_IP, ESP_EVENT_ANY_ID };
enum { WIFI_PS_NONE, WIFI_PS_MIN_MODEM, WIFI_STORAGE_RAM, WIFI_IF_STA };
typedef struct { struct { uint8_t ssid[32], password[64]; } sta; } wifi_config_t;
esp_err_t esp_event_handler_register(esp_event_base_t base, int32_t id, void (*f)(void *, esp_event_base_t, int32_t, void *), void *arg);
esp_err_t esp_wifi_connect(void);
#define esp_wifi_set_ps(x) ((void)(x))
#define esp_wifi_set_storage(x) ((void)(x), ESP_OK)
#define esp_wifi_set_config(i, c) ((void)(c), ESP_OK)

// HTTP client
typedef struct { const char *url; int timeout_ms, buffer_size; } esp_http_client_config_t;
typedef struct sim_http *esp_http_client_handle_t;
enum { HTTP_METHOD_GET, HTTP_METHOD_POST };
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *c);
void esp_http_client_set_header(esp_http_client_handle_t h, const char *key, const char *value);
void esp_http_client_set_method(esp_http_client_handle_t h, int method);
esp_err_t esp_http_client_open(esp_http_client_handle_t h, int write_length);
esp_err_t esp_http_client_set_timeout_ms(esp_http_client_handle_t h, int ms);
int esp_http_client_write(esp_http_client_handle_t h, const char *data, int size);
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t h);
int esp_http_client_get_status_code(esp_http_client_handle_t h);
int esp_http_client_read(esp_http_client_handle_t h, char *out, int size);
void esp_http_client_cleanup(esp_http_client_handle_t h);

// Camera
typedef struct { uint8_t *buf; size_t len; } camera_fb_t;
typedef enum { FRAMESIZE_VGA, FRAMESIZE_QSXGA } framesize_t;
typedef struct sim_sensor {
    int (*set_vflip)(struct sim_sensor *, int);
    int (*set_hmirror)(struct sim_sensor *, int);
    int (*set_quality)(struct sim_sensor *, int);
    int (*set_framesize)(struct sim_sensor *, framesize_t);
    int (*set_reg)(struct sim_sensor *, int reg, int mask, int value);
    int (*get_reg)(struct sim_sensor *, int reg, int mask);
} sensor_t;
enum { PIXFORMAT_JPEG, CAMERA_FB_IN_PSRAM, CAMERA_GRAB_WHEN_EMPTY, LEDC_TIMER_0, LEDC_CHANNEL_0 };
typedef struct {
    int pin_pwdn, pin_reset, pin_xclk, pin_sccb_sda, pin_sccb_scl, sccb_i2c_port, pin_d7, pin_d6, pin_d5, pin_d4, pin_d3,
        pin_d2, pin_d1, pin_d0, pin_vsync, pin_href, pin_pclk, xclk_freq_hz, ledc_timer, ledc_channel, pixel_format,
        frame_size, jpeg_quality, fb_count, fb_location, grab_mode;
} camera_config_t;
enum { BSP_CAMERA_XCLK, BSP_I2C_NUM, BSP_CAMERA_D0, BSP_CAMERA_D1, BSP_CAMERA_D2, BSP_CAMERA_D3, BSP_CAMERA_D4,
       BSP_CAMERA_D5, BSP_CAMERA_D6, BSP_CAMERA_D7, BSP_CAMERA_VSYNC, BSP_CAMERA_HREF, BSP_CAMERA_PCLK };
esp_err_t esp_camera_init(const camera_config_t *c);
esp_err_t esp_camera_deinit(void);
sensor_t *esp_camera_sensor_get(void);
camera_fb_t *esp_camera_fb_get(void);
void esp_camera_fb_return(camera_fb_t *f);

// JPEG decoder
typedef enum { JPEG_ERR_OK = 0, JPEG_ERR_FAIL = -1, JPEG_ERR_INVALID_PARAM = -4 } jpeg_error_t;
enum { JPEG_PIXEL_FORMAT_RGB565_LE = 1 };
typedef struct { uint16_t width, height; } jpeg_resolution_t, jpeg_dec_header_info_t;
typedef enum { JPEG_ROTATE_0D, JPEG_ROTATE_90D, JPEG_ROTATE_180D, JPEG_ROTATE_270D } jpeg_rotate_t;
typedef struct { int output_type; jpeg_resolution_t scale; jpeg_rotate_t rotate; } jpeg_dec_config_t;
typedef struct { uint8_t *inbuf; int inbuf_len, inbuf_remain; uint8_t *outbuf; int out_size; } jpeg_dec_io_t;
typedef struct sim_jpeg *jpeg_dec_handle_t;
#define DEFAULT_JPEG_DEC_CONFIG() {0}
jpeg_error_t jpeg_dec_open(jpeg_dec_config_t *c, jpeg_dec_handle_t *out);
jpeg_error_t jpeg_dec_parse_header(jpeg_dec_handle_t d, jpeg_dec_io_t *io, jpeg_dec_header_info_t *info);
jpeg_error_t jpeg_dec_get_outbuf_len(jpeg_dec_handle_t d, int *len);
jpeg_error_t jpeg_dec_process(jpeg_dec_handle_t d, jpeg_dec_io_t *io);
jpeg_error_t jpeg_dec_close(jpeg_dec_handle_t d);

// JPEG encoder
enum { JPEG_SUBSAMPLE_420 = 2 };
typedef struct { int width, height, src_type, subsampling, quality; } jpeg_enc_config_t;
typedef struct sim_jpeg_enc *jpeg_enc_handle_t;
#define DEFAULT_JPEG_ENC_CONFIG() {0}
jpeg_error_t jpeg_enc_open(jpeg_enc_config_t *c, jpeg_enc_handle_t *out);
jpeg_error_t jpeg_enc_process(jpeg_enc_handle_t e, const uint8_t *in, int in_size, uint8_t *out, int out_size, int *made);
jpeg_error_t jpeg_enc_close(jpeg_enc_handle_t e);

// Waveshare board package
#define CONFIG_BSP_LCD_BRIGHTNESS 80
#define CONFIG_CAMERA_JPEG_MODE_FRAME_SIZE 1310720
lv_display_t *bsp_display_start(void);
bool bsp_display_lock(uint32_t ms);
void bsp_display_unlock(void);
esp_err_t bsp_display_show(void);
esp_err_t bsp_display_brightness_set(int percent);
esp_err_t bsp_sdcard_mount(void);
esp_err_t bsp_user_button_init(void);
uint32_t bsp_user_button_get_press_count(void);
typedef enum { BSP_BUTTON_ID_BOOT, BSP_BUTTON_ID_PWR } bsp_button_id_t;
esp_err_t bsp_button_get_pressed(bsp_button_id_t button, bool *pressed);
typedef struct { bool connected, charging, vbus_present; uint16_t voltage_mv; int percentage; } bsp_battery_info_t;
esp_err_t bsp_battery_get_info(bsp_battery_info_t *info);
typedef struct { float accel_x, accel_y, accel_z, gyro_x, gyro_y, gyro_z, temperature_c; } bsp_imu_data_t;
esp_err_t bsp_imu_init(void);
esp_err_t bsp_imu_get_data(bsp_imu_data_t *data);
esp_err_t bsp_wifi_init(void);
esp_err_t bsp_wifi_start(void);
esp_err_t bsp_audio_init(void);
bool bsp_audio_acquire(uint32_t ms);
esp_err_t bsp_audio_open(uint32_t rate, uint8_t channels);
esp_err_t bsp_audio_write(const void *data, size_t size);
esp_err_t bsp_audio_drain(void);

// Controls for the test itself. Environment: SIM_NO_SPEAKER=1 the speaker cannot be claimed;
// SIM_SLOW_CAMERA=1 the camera only works at a 10 MHz clock. SIM_BUSY_SCENE=1 a full-size photo overflows its
// buffer until it is compressed harder. SIM_FOCUS=1 the camera has a focus motor, sharpest at lens position 640.
extern uint8_t *sim_assets;
extern size_t sim_assets_size;
void sim_load_photo(const char *small, const char *full);  // 640x480 and 2560x1920
void sim_wifi(bool in_range);
void sim_touch(int x, int y, bool down);
void sim_press_button(void);
void sim_hold_button(bool down);
void sim_tilt(int turn, float lean);  // quarter turns clockwise; lean 0 = upright, 1 = flat on its back
void sim_shake(float dps);
void sim_battery(int percent);        // -1 = none connected
int sim_photo_flips(void);            // what the sensor was told: 1 = mirrored, 2 = flipped
int sim_frames_out(void);        // camera frames currently held by the app: must never exceed 1
uint32_t sim_frames_taken(void);  // camera frames delivered so far
uint64_t sim_audio_bytes(void);  // total sound sent to the speaker
uint16_t sim_panel(int x, int y);     // one pixel of it
void sim_screenshot(const char *path);  // exactly what the panel shows, whichever way it is held
