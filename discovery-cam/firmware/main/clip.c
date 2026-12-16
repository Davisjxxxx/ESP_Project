#include "clip.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "app.h"
#include "audio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "img.h"
#include "media.h"
#include "ui.h"

static const char *TAG = "clip";
#define FPS 12  // must match tools/make_clips.sh
#define STREAM_BYTES (96 * 1024)
#define READ_BYTES (16 * 1024)
#define MAX_WAV_BYTES (1024 * 1024)

static TaskHandle_t s_task;
static SemaphoreHandle_t s_idle;
static atomic_bool s_stop;
static char s_path[64];
static uint8_t *s_stream, *s_wav;
static uint16_t *s_frame[2];
static int s_back;  // the frame the screen is NOT showing; remembered between clips so a replay never draws over it

static void play(FILE *file)
{
    size_t have = 0, resume = 0;
    int number = 0, shown = 0;
    while (!atomic_load(&s_stop)) {
        const size_t length = mjpeg_frame(s_stream, have, &resume);
        if (!length) {
            const size_t room = STREAM_BYTES - have;
            const size_t n = room ? fread(s_stream + have, 1, room < READ_BYTES ? room : READ_BYTES, file) : 0;
            if (!n) break;  // end of file, or one frame is bigger than the buffer
            have += n;
            continue;
        }
        const int due = number++ * 1000 / FPS;
        int now = audio_position_ms();
        while (now >= 0 && now < due && !atomic_load(&s_stop)) {
            vTaskDelay(pdMS_TO_TICKS(due - now < 10 ? due - now : 10) + 1);
            now = audio_position_ms();
        }
        if (now < 0) break;                  // the sound ended
        int w, h;
        ui_clip_size(&w, &h);
        if (now < due + 1000 / FPS &&        // late frames are skipped, so video never falls behind the sound
            img_jpeg_into(s_stream, length, w, h, 0, s_frame[s_back])) {
            ui_clip_frame(s_frame[s_back], w, h);
            s_back ^= 1;
            shown++;
        }
        have -= length;
        memmove(s_stream, s_stream + length, have);
    }
    ESP_LOGI(TAG, "showed %d of %d frames", shown, number);
}

static void clip_task(void *arg)
{
    (void)arg;
    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        FILE *file = fopen(s_path, "rb");
        if (file) {
            play(file);
            fclose(file);
        }
        xSemaphoreGive(s_idle);
    }
}

// Big buffers are claimed on the first clip and kept, so they can never fragment memory later.
static bool ready(void)
{
    if (s_task) return true;
    if (!s_stream) s_stream = heap_caps_malloc(STREAM_BYTES, MALLOC_CAP_SPIRAM);
    for (int i = 0; i < 2; i++)
        if (!s_frame[i]) s_frame[i] = img_alloc(SCREEN_W, SCREEN_H);
    if (!s_idle && (s_idle = xSemaphoreCreateBinary())) xSemaphoreGive(s_idle);
    return s_stream && s_frame[0] && s_frame[1] && s_idle &&
           xTaskCreatePinnedToCoreWithCaps(clip_task, "clip", 8192, NULL, 4, &s_task, 1, MALLOC_CAP_SPIRAM) == pdPASS;
}

bool clip_open(const char *word_id, const uint8_t **wav, size_t *size, uint32_t reps[3][2])
{
    struct stat st;
    snprintf(s_path, sizeof s_path, SD_ROOT "/clips/%s.mjpeg", word_id);
    if (stat(s_path, &st) != 0 || !ready()) return false;
    char path[64];
    snprintf(path, sizeof path, SD_ROOT "/clips/%s.wav", word_id);
    free(s_wav);
    s_wav = file_load(path, MAX_WAV_BYTES, size);
    wav_t info;
    if (!s_wav || !wav_parse(s_wav, *size, &info)) {
        free(s_wav);
        s_wav = NULL;
        return false;
    }
    *wav = s_wav;

    // "start end start end start end" in ms. Without the file, fill the stars in equal thirds.
    const uint32_t total = (uint32_t)((uint64_t)info.bytes * 1000 / (2 * info.channels * info.rate));
    for (int i = 0; i < 3; i++) { reps[i][0] = total * i / 3; reps[i][1] = total * (i + 1) / 3; }
    snprintf(path, sizeof path, SD_ROOT "/clips/%s.reps", word_id);
    FILE *f = fopen(path, "r");
    if (f) {
        unsigned v[6];
        if (fscanf(f, "%u %u %u %u %u %u", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 6)
            for (int i = 0; i < 6; i++) reps[i / 2][i % 2] = v[i];
        fclose(f);
    }
    return true;
}

void clip_start(void)
{
    clip_stop();
    xSemaphoreTake(s_idle, portMAX_DELAY);
    xTaskNotifyGive(s_task);
}

void clip_stop(void)
{
    if (!s_task) return;
    atomic_store(&s_stop, true);
    xSemaphoreTake(s_idle, portMAX_DELAY);
    atomic_store(&s_stop, false);
    xSemaphoreGive(s_idle);
}
