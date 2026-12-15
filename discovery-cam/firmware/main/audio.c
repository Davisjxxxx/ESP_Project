#include "audio.h"
#include <math.h>
#include <stdatomic.h>
#include "app.h"
#include "bsp/esp-bsp.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "media.h"

static const char *TAG = "audio";
// The board package queues 6 x 240 frames of sound ahead of the speaker.
#define QUEUED_FRAMES 1440
#define CHUNK_FRAMES 240

static TaskHandle_t s_task;
static SemaphoreHandle_t s_idle;     // available while no buffer is in use
static SemaphoreHandle_t s_started;  // given once the task knows whether it has the speaker
static bool s_have_speaker;
static atomic_bool s_stop;
static atomic_int s_position = -1;
static wav_t s_wav;
static uint32_t s_tag;

static void play_task(void *arg)
{
    (void)arg;
    uint32_t open_rate = 0;
    uint8_t open_channels = 0;
    // Claimed here, not in audio_start(): the board package only lets the task that claimed it play.
    s_have_speaker = bsp_audio_acquire(1000);
    const bool ok = s_have_speaker;
    xSemaphoreGive(s_started);
    if (!ok) vTaskDelete(NULL);
    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        const wav_t wav = s_wav;
        const uint32_t tag = s_tag;
        esp_err_t err = ESP_OK;
        if (wav.rate != open_rate || wav.channels != open_channels) {  // stays open between sounds to avoid clicks
            err = bsp_audio_open(wav.rate, wav.channels);
            open_rate = err == ESP_OK ? wav.rate : 0;
            open_channels = wav.channels;
        }
        const size_t frame = 2 * wav.channels;
        size_t sent = 0;
        while (err == ESP_OK && sent < wav.bytes && !atomic_load(&s_stop)) {
            const size_t left = wav.bytes - sent, chunk = CHUNK_FRAMES * frame;
            err = bsp_audio_write(wav.pcm + sent, left < chunk ? left : chunk);  // blocks at the speaker's pace
            sent += left < chunk ? left : chunk;
            const int32_t heard = (int32_t)(sent / frame) - QUEUED_FRAMES;
            atomic_store(&s_position, heard > 0 ? (int)((int64_t)heard * 1000 / wav.rate) : 0);
        }
        if (err == ESP_OK && !atomic_load(&s_stop)) bsp_audio_drain();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "playback failed: %s", esp_err_to_name(err));
            open_rate = 0;
        }
        const bool finished = !atomic_load(&s_stop);
        atomic_store(&s_position, -1);
        xSemaphoreGive(s_idle);
        if (finished) app_post(EV_AUDIO_DONE, err != ESP_OK, tag);  // notify after an error too
    }
}

bool audio_start(void)
{
    s_idle = xSemaphoreCreateBinary();
    s_started = xSemaphoreCreateBinary();
    if (!s_idle || !s_started || bsp_audio_init() != ESP_OK) return false;
    xSemaphoreGive(s_idle);
    TaskHandle_t task;
    if (xTaskCreatePinnedToCore(play_task, "audio", 4096, NULL, 15, &task, 1) != pdPASS) return false;
    xSemaphoreTake(s_started, portMAX_DELAY);  // about a second at worst; normally instant
    if (s_have_speaker) s_task = task;         // until this is set, play and stop do nothing
    return s_have_speaker;
}

void audio_stop(void)
{
    if (!s_task) return;
    atomic_store(&s_stop, true);
    xSemaphoreTake(s_idle, portMAX_DELAY);  // at most one 10 ms chunk away
    atomic_store(&s_stop, false);
    xSemaphoreGive(s_idle);
}

static bool play_pcm(wav_t sound, uint32_t tag)
{
    if (!s_task) return false;
    audio_stop();
    xSemaphoreTake(s_idle, portMAX_DELAY);
    s_wav = sound;
    s_tag = tag;
    atomic_store(&s_position, 0);
    xTaskNotifyGive(s_task);
    return true;
}

bool audio_play(const uint8_t *wav, size_t size, uint32_t tag)
{
    wav_t sound;
    if (!wav_parse(wav, size, &sound)) {
        ESP_LOGW(TAG, "not a 16-bit PCM WAV");
        return false;
    }
    return play_pcm(sound, tag);
}

bool audio_chime(uint32_t tag)
{
    // Three short notes with a 10 ms fade at each end. Keep the buffer for reuse.
    enum { RATE = 24000, NOTE = 3840, GAP = 1200, FADE = 240, COUNT = 3 * (NOTE + GAP) };
    static int16_t *tone;
    if (!s_task) return false;
    if (!tone) {
        tone = heap_caps_calloc(COUNT, sizeof *tone, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!tone) return false;
        const int hz[] = {880, 1320, 1760};
        for (int k = 0; k < 3; k++) {
            const float step = 6.2831853f * hz[k] / RATE;
            for (int i = 0; i < NOTE; i++) {
                const int edge = i < NOTE / 2 ? i : NOTE - 1 - i;
                const float gain = edge < FADE ? (float)edge / FADE : 1.0f;
                tone[k * (NOTE + GAP) + i] = (int16_t)(7600 * gain * sinf(step * i));
            }
        }
    }
    return play_pcm((wav_t){(const uint8_t *)tone, COUNT * sizeof *tone, RATE, 1}, tag);
}

int audio_position_ms(void) { return atomic_load(&s_position); }
