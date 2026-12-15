// Owns the state machine. One task, one queue: every decision is made here, in order.
// Slow work (camera, network, sound, video) runs in other tasks that only report back with events.
#include <string.h>
#include "app.h"
#include "assets.h"
#include "audio.h"
#include "bsp/esp-bsp.h"
#include "viewfinder.h"
#include "clip.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#ifndef SIMULATOR
#include "esp_system.h"
#endif
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "fsm.h"
#include "img.h"
#include "net.h"
#include "nvs_flash.h"
#include "tiles.h"
#include "ui.h"

static const char *TAG = "app";
#define UPLOAD_LIMIT_MS 20000
#define QUEST_RETRY_MS 10000
#define DIM_AFTER_MS 90000
#define CARD_PATIENCE_MS 1500

#ifdef SIMULATOR
#define assets_start sim_assets
#define assets_end (sim_assets + sim_assets_size)
#else
extern const uint8_t assets_start[], assets_end[];
#endif

static QueueHandle_t s_events;
static state_t s_state = AAC_PICTURE_BOOK;
static uint32_t s_next_tag = 1, s_audio_tag, s_upload_tag, s_quest_tag;
static bool s_silent;  // the last sound could not be played; tick() stands in for its EV_AUDIO_DONE
static bool s_camera_ok, s_quest_on = true, s_quest_ready, s_quest_loading, s_quest_used;
static int64_t s_upload_since, s_quest_retry_at;
static int64_t s_sample_at;  // one extra memory sample after a workload has started
static int s_attempt = 1;
static enum { TEACH_PRAISE, TEACH_LESSON, TEACH_DONE } s_teach;
static bool s_has_clip;
static const uint8_t *s_clip_wav;
static size_t s_clip_size;
static uint32_t s_clip_reps[3][2];
static uint32_t s_ring_id, s_chime_tag;
static int64_t s_ring_until, s_chime_at;

void app_post(event_t type, int value, uint32_t tag)
{
    const app_event_t e = {type, value, tag};
    xQueueSend(s_events, &e, portMAX_DELAY);
}

// Touch callbacks run while the display is locked, so they must never wait: a full queue drops the tap.
static void post_touch(event_t type, int value)
{
    const app_event_t e = {type, value, 0};
    xQueueSend(s_events, &e, 0);
}

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }
static bool quest_live(void) { return s_quest_on && s_quest_ready && net_connected(); }

static bool play(const uint8_t *wav, size_t size)
{
    s_audio_tag = s_next_tag++;
    return audio_play(wav, size, s_audio_tag);
}

static void show_quest_card(void)
{
    const quest_t *q = net_quest();
    if (quest_live()) ui_set_quest(q->word, q->id, false);
    else ui_set_quest(NULL, NULL, net_connected() && !s_quest_on);
}

// ---------------------------------------------------------------- Teacher

static void teach(const clip_audio_t *audio, const uint32_t reps[3][2])
{
    const quest_t *q = net_quest();
    lesson_view_t view = {.word = q->word, .syllables = reps ? q->syllables : q->word,
                          .mouth = audio->mouth, .mouth_count = audio->mouth_count,
                          .hands = audio->hands, .hand_count = audio->hand_count};
    if (reps) memcpy(view.reps, reps, sizeof view.reps);
    const bool clip = reps && s_has_clip;
    const bool playing = play(clip ? s_clip_wav : audio->wav, clip ? s_clip_size : audio->size);
    ui_teacher_start(&view, clip);
    if (clip) clip_start();
    s_silent = !playing;  // never app_post() here: this is the task that empties the queue
}

static void start_lesson(void)
{
    s_teach = TEACH_LESSON;
    s_quest_used = true;
    clip_stop();
    teach(&net_quest()->lesson, s_has_clip ? s_clip_reps : net_quest()->reps);
    s_sample_at = now_ms() + 500;
}

// ---------------------------------------------------------------- Entering and leaving states

static void leave(state_t state)
{
    audio_stop();
    if (state == CAMERA_VIEWFINDER) viewfinder_pause();
    if (state == SNAP_TO_SHOW_OFFLINE) viewfinder_release();
    if (state == TEACHER_3X_PLAYBACK) clip_stop();
    // FREEZE_AND_UPLOAD_WIFI: the network task copies the frame and releases it itself.
}

static void enter(state_t state, event_t cause)
{
    const quest_t *q = net_quest();
    switch (state) {
    case CAMERA_VIEWFINDER:
        if (s_quest_used) {  // lesson was taught: move on to a new word
            s_quest_used = s_quest_ready = false;
            s_attempt = 1;
        }
        show_quest_card();
        ui_show(state);
        if (!s_camera_ok) ui_notice("Camera is resting.\nTap Talk.");
        viewfinder_live();
        if (quest_live()) {
            if (cause == EV_RESULT_RETRY) { s_attempt++; play(q->retry.wav, q->retry.size); }
            else if (cause == EV_TAB_CAMERA) play(q->prompt.wav, q->prompt.size);
        }
        break;
    case SNAP_TO_SHOW_OFFLINE: {
        static uint16_t *shown;
        const uint8_t *jpeg;
        size_t size;
        uint16_t *photo = viewfinder_frozen(&jpeg, &size) ? img_cover(jpeg, size, SNAP_W, SNAP_H) : NULL;
        if (photo) {
            ui_snap_photo(photo);  // the screen has let go of the previous one
            free(shown);
            shown = photo;
        }
        ui_show(state);
        s_sample_at = now_ms() + 100;
        break;
    }
    case FREEZE_AND_UPLOAD_WIFI:
        ui_show(state);
        s_upload_tag = s_next_tag++;
        s_upload_since = now_ms();
        net_validate(s_upload_tag, s_attempt);
        s_sample_at = s_upload_since + 100;
        break;
    case TEACHER_3X_PLAYBACK:
        s_has_clip = clip_open(q->id, &s_clip_wav, &s_clip_size, s_clip_reps);
        s_teach = TEACH_PRAISE;
        teach(cause == EV_RESULT_FOUND ? &q->praise : &q->practice, NULL);
        ui_show(state);
        break;
    default:
        ui_show(state);
        break;
    }
}

// ---------------------------------------------------------------- Events

// Bring-up aid: bytes of stack each task has never touched. Trim or grow the sizes from real numbers.
static void log_stacks(void)
{
    static const char *const names[] = {"main", "audio", "view", "net", "tiles", "clip", "lvgl", "cam_task"};
    char line[144] = "";
    for (size_t i = 0, n = 0; i < sizeof names / sizeof names[0]; i++) {
        const TaskHandle_t task = xTaskGetHandle(names[i]);
        if (task && n < sizeof line) n += snprintf(line + n, sizeof line - n, " %s %u", names[i], (unsigned)uxTaskGetStackHighWaterMark(task));
    }
    ESP_LOGI(TAG, "stack bytes never used:%s", line);
}

static void log_resources(const char *where, const char *next)
{
    ESP_LOGI(TAG, "%s%s%s | free KB: PSRAM %u, internal %u (lowest ever %u, largest DMA block %u)",
             where, next ? " -> " : "", next ? next : "",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_DMA) / 1024));
    log_stacks();
}

// Only the main task controls playback. Never take over a live lesson or the camera.
static void end_ring(unsigned phase)
{
    if (!s_ring_until) return;
    if (s_chime_tag) audio_stop();
    s_chime_tag = 0;
    s_ring_until = 0;
    ui_locator(false);
    net_locator_reply(s_ring_id, phase);
    ESP_LOGI(TAG, "locator: %s", phase == LOC_FAILED ? "speaker unavailable" : "stopped");
}

static void locator_tick(void)
{
    if (!s_ring_until) return;
    const int64_t now = now_ms();
    if (now >= s_ring_until) {
        end_ring(LOC_STOPPED);
        return;
    }
    if (now < s_chime_at || s_chime_tag || audio_position_ms() >= 0 ||
        s_state == FREEZE_AND_UPLOAD_WIFI || (s_state == TEACHER_3X_PLAYBACK && s_teach != TEACH_DONE)) return;
    if (!s_chime_at) {
        ui_locator(true);
        ESP_LOGI(TAG, "locator: starting");
    }
    s_chime_at = now + 2000;
    s_chime_tag = s_next_tag++;
    if (!audio_chime(s_chime_tag)) end_ring(LOC_FAILED);
}

static void handle(const app_event_t *e)
{
    if (e->type == EV_LOCATE) {
        if (e->tag == s_ring_id) return;
        end_ring(LOC_STOPPED);
        s_ring_id = e->tag;
        if (s_ring_id) {
            s_chime_at = 0;
            s_ring_until = now_ms() + e->value;
            net_locator_reply(s_ring_id, LOC_IDLE);
        } else {
            net_locator_reply(0, LOC_IDLE);
        }
        return;
    }
    if (s_ring_until && e->type <= EV_SILENCE) {
        end_ring(LOC_STOPPED);
        // BOOT silences the chime without taking a picture. Talk and tiles still work.
        if (e->type == EV_SHUTTER || e->type == EV_SILENCE) return;
    }
    if (e->type == EV_AUDIO_DONE && s_chime_tag && e->tag == s_chime_tag) {
        s_chime_tag = 0;
        if (e->value) end_ring(LOC_FAILED);
        else {
            net_locator_reply(s_ring_id, LOC_PLAYED);
            ESP_LOGI(TAG, "locator: chime played");
        }
        return;
    }
    // Answers to questions nobody is asking any more.
    if (e->type == EV_AUDIO_DONE && e->tag != s_audio_tag) return;
    if (e->type >= EV_RESULT_FOUND && e->type <= EV_RESULT_PRACTICE && e->tag != s_upload_tag) return;
    if ((e->type == EV_QUEST_READY || e->type == EV_QUEST_FAILED) && e->tag != s_quest_tag) return;

    const state_t next = fsm_next(s_state, e->type, quest_live());
    if (next != s_state) {
        log_resources(fsm_name(s_state), fsm_name(next));
        s_sample_at = 0;
        leave(s_state);
        s_state = next;
        enter(next, e->type);
        return;
    }

    const quest_t *q = net_quest();
    const uint8_t *wav, *jpeg;
    size_t size;
    switch (e->type) {
    case EV_TILE:
        if (s_state == AAC_PICTURE_BOOK) {
            static unsigned taps;
            tiles_say(e->value);
            // Count taps for the I2C stress check without recording which tiles were used.
            if (++taps % 10 == 1) ESP_LOGI(TAG, "Talk tile taps: %u", taps);
        }
        break;
    case EV_SHUTTER:
        if (s_state == CAMERA_VIEWFINDER) { audio_stop(); viewfinder_freeze(); }
        break;
    case EV_FROZEN:  // the child left before the frame arrived
        viewfinder_release();
        break;
    case EV_WANT:
        if (s_state == SNAP_TO_SHOW_OFFLINE && asset_sound("i_want_this", &wav, &size)) play(wav, size);
        break;
    case EV_SAVE_TILE:
        if (s_state == SNAP_TO_SHOW_OFFLINE && viewfinder_frozen(&jpeg, &size)) {
            const bool saved = tiles_add_photo(jpeg, size);
            ui_snap_saved(saved);
            if (saved) tiles_reload();
        }
        break;
    case EV_QUEST_HEAR:
        if (s_state == CAMERA_VIEWFINDER && quest_live()) play(q->prompt.wav, q->prompt.size);
        break;
    case EV_QUEST_TOGGLE:
        if (s_state != CAMERA_VIEWFINDER) break;
        s_quest_on = !s_quest_on;
        audio_stop();
        show_quest_card();
        if (quest_live()) play(q->prompt.wav, q->prompt.size);
        break;
    case EV_REPLAY:
        if (s_state == TEACHER_3X_PLAYBACK && s_teach == TEACH_DONE) start_lesson();
        break;
    case EV_AUDIO_DONE:
        if (s_state != TEACHER_3X_PLAYBACK) break;
        if (s_teach == TEACH_PRAISE) start_lesson();
        else if (s_teach == TEACH_LESSON) { s_teach = TEACH_DONE; ui_teacher_done(); }
        break;
    case EV_QUEST_READY:
        s_quest_loading = false;
        s_quest_ready = true;
        log_resources("quest downloaded", NULL);
        if (s_state == CAMERA_VIEWFINDER) {
            show_quest_card();
            if (quest_live() && !s_ring_until) play(q->prompt.wav, q->prompt.size);
        }
        break;
    case EV_QUEST_FAILED:
        s_quest_loading = false;
        s_quest_retry_at = now_ms() + QUEST_RETRY_MS;
        break;
    case EV_BOOK_READY:
        tiles_show();
        break;
    case EV_CAMERA_FAILED:
        s_camera_ok = false;
        ui_notice("Camera is resting.\nTap Talk.");
        break;
    default:
        break;
    }
}

// Things that are checked rather than announced.
static void tick(void)
{
    if (s_silent) {
        s_silent = false;
        handle(&(app_event_t){.type = EV_AUDIO_DONE, .tag = s_audio_tag});
    }

    static uint32_t presses;
    const uint32_t now_presses = bsp_user_button_get_press_count();
    if (now_presses != presses) {
        presses = now_presses;
        handle(&(app_event_t){.type = EV_SHUTTER});
    }

    static bool was_connected;
    if (net_connected() != was_connected) {
        was_connected = !was_connected;
        if (s_state == CAMERA_VIEWFINDER) show_quest_card();
    }

    // Keep one quest loaded. The download reuses the quest memory, so never start it while a quest is in use.
    const bool idle = s_state == AAC_PICTURE_BOOK || s_state == CAMERA_VIEWFINDER;
    if (idle && s_quest_used) { s_quest_used = s_quest_ready = false; s_attempt = 1; }
    if (idle && s_quest_on && !s_quest_ready && !s_quest_loading && net_connected() && now_ms() >= s_quest_retry_at) {
        s_quest_loading = true;
        s_quest_tag = s_next_tag++;
        net_load_quest(s_quest_tag);
    }

    if (s_state == FREEZE_AND_UPLOAD_WIFI && now_ms() - s_upload_since > UPLOAD_LIMIT_MS)
        handle(&(app_event_t){.type = EV_RESULT_PRACTICE, .tag = s_upload_tag});

    if (s_sample_at && now_ms() >= s_sample_at) {
        s_sample_at = 0;
        if (s_state == TEACHER_3X_PLAYBACK) {
            if (s_teach == TEACH_LESSON) log_resources(s_has_clip ? "teacher clip" : "cartoon lesson", NULL);
        } else {
            log_resources(fsm_name(s_state), NULL);
        }
    }

    locator_tick();
    static bool dimmed;
    static int64_t next_check;
    if (now_ms() >= next_check) {
        next_check = now_ms() + (dimmed ? 100 : 2000);  // quick to wake, lazy to dim
        const bool quiet = ui_idle_ms() > DIM_AFTER_MS && s_state != TEACHER_3X_PLAYBACK;
        if (quiet != dimmed) {
            dimmed = quiet;
            bsp_display_brightness_set(dimmed ? 10 : CONFIG_BSP_LCD_BRIGHTNESS);
        }
    }
}

void app_main(void)
{
#ifndef SIMULATOR
    ESP_LOGI(TAG, "reset reason (esp_reset_reason_t): %d", (int)esp_reset_reason());
#endif
    s_events = xQueueCreate(16, sizeof(app_event_t));
    const esp_err_t nvs = nvs_flash_init();
    if (nvs != ESP_OK) ESP_LOGW(TAG, "settings: %s", esp_err_to_name(nvs));

    // Talking comes first: screen, picture book and speaker, before the camera or Wi-Fi.
    if (!bsp_display_start() || !assets_init(assets_start, assets_end - assets_start)) {
        ESP_LOGE(TAG, "display or built-in pictures failed");
        return;
    }
    if (!audio_start()) ESP_LOGE(TAG, "no speaker");
    if (bsp_sdcard_mount() != ESP_OK) ESP_LOGW(TAG, "no microSD card; using the built-in picture book");
    bsp_user_button_init();
    ui_init(post_touch, audio_position_ms);
    if (!tiles_start()) ESP_LOGE(TAG, "no tile loader");
    for (int i = 0; i < CARD_PATIENCE_MS / 10 && !tiles_ready(); i++) vTaskDelay(pdMS_TO_TICKS(10));
    tiles_show();  // the built-in book if the card is slow; the card's pages then replace it when ready
    bsp_display_show();
    ESP_LOGI(TAG, "ready to talk at %d ms", (int)now_ms());

    s_camera_ok = viewfinder_start();
    net_start();

    for (app_event_t e;;) {
        if (xQueueReceive(s_events, &e, pdMS_TO_TICKS(50)) == pdTRUE) handle(&e);
        tick();
    }
}
