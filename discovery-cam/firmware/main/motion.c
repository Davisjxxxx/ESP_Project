#include "motion.h"
#include <math.h>
#include <stdatomic.h>
#include "bsp/esp-bsp.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "motion";
#define PERIOD_MS 25
#define MOVING_DPS 15

static atomic_int s_turn, s_mount, s_gravity[3];  // gravity in thousandths of g
static atomic_int s_peak;                         // tenths of a degree per second
static atomic_uint s_moved_at;
static bool s_running;

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

static void motion_task(void *arg)
{
    (void)arg;
    turner_t turner = {0};
    float smooth[3] = {0};
    bool first = true;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(PERIOD_MS));
        bsp_imu_data_t d;
        if (bsp_imu_get_data(&d) != ESP_OK) continue;  // not ready yet, or a busy bus: the next one will do

        const float dps = sqrtf(d.gyro_x * d.gyro_x + d.gyro_y * d.gyro_y + d.gyro_z * d.gyro_z);
        const int tenths = (int)(dps * 10);
        int peak = atomic_load(&s_peak);
        while (tenths > peak && !atomic_compare_exchange_weak(&s_peak, &peak, tenths)) {}
        if (dps > MOVING_DPS) atomic_store(&s_moved_at, (unsigned)now_ms());

        const float raw[3] = {d.accel_x, d.accel_y, d.accel_z};
        for (int i = 0; i < 3; i++) {
            smooth[i] = first ? raw[i] : smooth[i] + 0.2f * (raw[i] - smooth[i]);
            atomic_store(&s_gravity[i], (int)(smooth[i] * 1000));
        }
        first = false;
        const int packed = atomic_load(&s_mount);
        const mount_t mount = {.up = (int8_t)(packed & 0xFF), .right = (int8_t)(packed >> 8 & 0xFF)};
        atomic_store(&s_turn, turner_update(&turner, gravity_turn(mount, smooth), now_ms()));
    }
}

bool motion_start(void)
{
    // The chip's INT1 pin shares GPIO0 with the BOOT button. It stays switched off, so it cannot press the shutter.
    const esp_err_t err = bsp_imu_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "motion chip: %s; the screen will not turn", esp_err_to_name(err));
        return false;
    }
    atomic_store(&s_moved_at, (unsigned)now_ms());
    s_running = xTaskCreatePinnedToCore(motion_task, "motion", 4096, NULL, 3, NULL, 0) == pdPASS;
    return s_running;
}

void motion_set_mount(mount_t m) { atomic_store(&s_mount, (uint8_t)m.up | (uint8_t)m.right << 8); }
int motion_turn(void) { return atomic_load(&s_turn); }
void motion_gravity(float g[3]) { for (int i = 0; i < 3; i++) g[i] = atomic_load(&s_gravity[i]) / 1000.0f; }
float motion_shake(void) { return atomic_exchange(&s_peak, 0) / 10.0f; }
uint32_t motion_still_ms(void) { return s_running ? (unsigned)now_ms() - atomic_load(&s_moved_at) : UINT32_MAX; }
