// Owns the state machine. One task, one queue: every decision is made here, in order.
// Slow work (camera, network, sound, video) runs in other tasks that only report back with events.
#include <stdlib.h>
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
#include "motion.h"
#include "net.h"
#include "nvs_flash.h"
#include "prefs.h"
#include "screen.h"
#include "tiles.h"
#include "ui.h"

static const char *TAG = "app";
#define UPLOAD_LIMIT_MS 25000
#define QUEST_RETRY_MS 10000
#define DIM_AFTER_MS 90000
#define CARD_PATIENCE_MS 1500
#define SETUP_HOLD_MS 3000        // BOOT held this long on the Talk page opens setup
#define SETUP_IDLE_MS 120000      // and it closes by itself, so a child is never stuck there
#define BATTERY_EVERY_MS 30000
#define BATTERY_LOW 20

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
static bool s_shooting;           // the shutter was pressed and the full-size photo is not here yet
static bool s_motion_ok, s_card;
static int s_first_axis;          // setup: which way is up, while waiting for the device to be put on its side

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

// ---------------------------------------------------------------- Setup screen

// Three lines of about 28 letters is all that fits.
static const char SETUP_HELP[] = "Upside down? Tap Flip.\nWords backwards? Tap Mirror.\nThen tap This way up.";

static void show_setup_status(void)
{
    char footer[80];
    bsp_battery_info_t b = {0};
    const bool known = bsp_battery_get_info(&b) == ESP_OK;
    if (known && b.connected) snprintf(footer, sizeof footer, "Battery %d%%%s", b.percentage, b.charging ? ", charging" : "");
    else snprintf(footer, sizeof footer, "No battery");
    const size_t n = strlen(footer);
    snprintf(footer + n, sizeof footer - n, "  |  Memory card: %s", s_card ? "yes" : "no");
    ui_setup_status(g_prefs.rotate && g_prefs.mount.up, s_first_axis != 0, footer);
}

// Two taps teach the device how the motion chip sits inside it: one upright, one on its side.
static void learn_direction(void)
{
    if (!s_motion_ok) { ui_setup_message("The motion chip does not answer, so the screen cannot turn."); return; }
    float g[3];
    motion_gravity(g);
    const int axis = gravity_axis(g);
    ESP_LOGI(TAG, "gravity %.2f %.2f %.2f, axis %d", (double)g[0], (double)g[1], (double)g[2], axis);
    if (!axis) {
        ui_setup_message("I am leaning too much. Hold me straight up, then tap again.");
    } else if (!s_first_axis) {
        s_first_axis = axis;
        ui_setup_message("Good. Now turn me right, like a steering wheel, onto my side. Tap again.");
    } else if (abs(axis) == abs(s_first_axis)) {
        ui_setup_message("Turn me further, until I stand on my side. Then tap again.");
    } else {
        // Turned to the right, the left edge is on top, so the right edge points the opposite way.
        g_prefs.mount = (mount_t){.up = (int8_t)s_first_axis, .right = (int8_t)-axis};
        g_prefs.rotate = 1;
        s_first_axis = 0;
        motion_set_mount(g_prefs.mount);
        prefs_save();
        ESP_LOGI(TAG, "direction learned: up %d, right %d", g_prefs.mount.up, g_prefs.mount.right);
        ui_setup_message("Done. The screen now turns with me.");
    }
}

static void setup_event(const app_event_t *e)
{
    switch (e->type) {
    case EV_SETUP_FLIP:  // half a turn is both axes at once
        g_prefs.flip = !g_prefs.flip;
        // fall through
    case EV_SETUP_MIRROR:
        g_prefs.mirror = !g_prefs.mirror;
        viewfinder_set_flips(g_prefs.mirror, g_prefs.flip);
        prefs_save();
        break;
    case EV_SETUP_UP:
        learn_direction();
        break;
    case EV_SETUP_ROTATE:
        if (!g_prefs.mount.up) { ui_setup_message("First stand me up and tap This way up."); break; }
        g_prefs.rotate = !g_prefs.rotate;
        prefs_save();
        break;
    case EV_SETUP_FOCUS:
        ui_setup_message("Rest me an arm's length from a book or toy. Looking for a focus motor...");
        viewfinder_find_focus();
        break;
    case EV_FOCUS_DONE:
        if (e->value == FOCUS_UNSTEADY) {
            ui_setup_message("Too much movement to tell. Rest me on something and try again.");
        } else {
            ui_setup_message(e->value == FOCUS_FIXED ? "No focus motor found. This camera's focus looks fixed."
                                                     : "Focus motor found, and set to the sharpest spot.");
            g_prefs.focus = (int16_t)e->value;
            prefs_save();
        }
        break;
    default:
        return;
    }
    show_setup_status();
}

// ---------------------------------------------------------------- Entering and leaving states

static void show_photo(void)
{
    static uint16_t *shown;
    photo_t photo;
    int w, h;
    ui_photo_size(&w, &h);
    uint16_t *picture = viewfinder_take_picture();  // normally ready; not if the screen turned or Wi-Fi just dropped
    if (!picture && viewfinder_frozen(&photo)) picture = img_cover(photo.jpeg, photo.size, w, h, photo.turn);
    if (!picture) return;
    ui_snap_photo(picture, w, h);  // the screen has let go of the previous one
    free(shown);
    shown = picture;
}

static void leave(state_t state)
{
    audio_stop();
    s_shooting = false;
    if (state == CAMERA_VIEWFINDER || state == GROWN_UP_SETUP) viewfinder_pause();
    if (state == FREEZE_AND_UPLOAD_WIFI) net_abandon_photo();
    if (state == GROWN_UP_SETUP && !g_prefs.seen) {
        g_prefs.seen = 1;
        prefs_save();
    }
    if (state == SNAP_TO_SHOW_OFFLINE) viewfinder_release();
    if (state == TEACHER_3X_PLAYBACK) clip_stop();
    // FREEZE_AND_UPLOAD_WIFI: the network task releases the photo itself, as soon as it stops sending.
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
    case SNAP_TO_SHOW_OFFLINE:
        show_photo();
        ui_show(state);
        s_sample_at = now_ms() + 100;
        break;
    case GROWN_UP_SETUP:
        s_first_axis = 0;
        ui_turn(0);
        ui_setup_message(s_camera_ok ? SETUP_HELP : "The camera does not answer.");
        show_setup_status();
        ui_show(state);
        viewfinder_live();
        break;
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
    static const char *const names[] = {"main", "audio", "view", "net", "tiles", "clip", "motion", "lvgl", "cam_task"};
    char line[160] = "";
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

    if (s_state == GROWN_UP_SETUP) setup_event(e);

    const quest_t *q = net_quest();
    const uint8_t *wav;
    size_t size;
    photo_t photo;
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
        if (s_state == CAMERA_VIEWFINDER && !s_shooting) {
            int w = 0, h = 0;
            if (!quest_live()) ui_photo_size(&w, &h);  // it will be shown big, so have that ready too
            audio_stop();
            s_shooting = viewfinder_freeze(w, h, ui_turned());
            if (s_shooting) ui_hold_still();
        }
        break;
    case EV_FROZEN:  // the child left before the frame arrived
        viewfinder_release();
        break;
    case EV_WANT:
        if (s_state == SNAP_TO_SHOW_OFFLINE && asset_sound("i_want_this", &wav, &size)) play(wav, size);
        break;
    case EV_SAVE_TILE:
        if (s_state == SNAP_TO_SHOW_OFFLINE && viewfinder_frozen(&photo))
            ui_snap_saved(tiles_save_photo(photo.jpeg, photo.size, photo.turn) ? SAVE_STARTED : SAVE_FAILED);
        break;
    case EV_PHOTO_SAVED:
        if (s_state == SNAP_TO_SHOW_OFFLINE) ui_snap_saved(e->value ? SAVE_DONE : SAVE_FAILED);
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
        s_shooting = false;
        s_camera_ok = false;
        ui_notice("Camera is resting.\nTap Talk.");
        break;
    default:
        break;
    }
}

// Turn the screen with the device, except where that would get in the way: during setup, while a photo is being
// taken or checked, or with turning switched off.
static void follow_gravity(void)
{
    if (s_shooting || s_state == FREEZE_AND_UPLOAD_WIFI) return;
    const int turn = g_prefs.rotate && s_state != GROWN_UP_SETUP ? motion_turn() : 0;
    if (turn == ui_turned()) return;
    ui_turn(turn);
    if (s_state == SNAP_TO_SHOW_OFFLINE) show_photo();
}

static void setup_tick(void)
{
    static int64_t held_since;
    bool down = false;
    const bool held = s_state == AAC_PICTURE_BOOK && bsp_button_get_pressed(BSP_BUTTON_ID_BOOT, &down) == ESP_OK && down;
    if (!held) held_since = 0;
    else if (!held_since) held_since = now_ms();
    else if (now_ms() - held_since >= SETUP_HOLD_MS) { held_since = 0; handle(&(app_event_t){.type = EV_SETUP}); }

    if (s_state == GROWN_UP_SETUP && ui_idle_ms() > SETUP_IDLE_MS) handle(&(app_event_t){.type = EV_TAB_TALK});
}

static void battery_tick(void)
{
    static int64_t next;
    if (now_ms() < next) return;
    next = now_ms() + BATTERY_EVERY_MS;
    bsp_battery_info_t b;
    if (bsp_battery_get_info(&b) != ESP_OK) return;
    ui_low_battery(b.connected && !b.vbus_present && b.percentage <= BATTERY_LOW ? b.percentage : -1);
}

// Things that are checked rather than announced.
static void tick(void)
{
    follow_gravity();
    setup_tick();
    battery_tick();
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
        // Neither touched nor moved: picking it up is enough to wake the screen.
        const bool quiet = ui_idle_ms() > DIM_AFTER_MS && motion_still_ms() > DIM_AFTER_MS && s_state != TEACHER_3X_PLAYBACK;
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
    prefs_load();

    // Talking comes first: screen, picture book and speaker, before the camera or Wi-Fi.
    if (!bsp_display_start() || !screen_start() || !assets_init(assets_start, assets_end - assets_start)) {
        ESP_LOGE(TAG, "display or built-in pictures failed");
        return;
    }
    if (!audio_start()) ESP_LOGE(TAG, "no speaker");
    s_card = bsp_sdcard_mount() == ESP_OK;
    if (!s_card) ESP_LOGW(TAG, "no microSD card; using the built-in picture book");
    bsp_user_button_init();
    ui_init(post_touch, audio_position_ms);
    if (!tiles_start()) ESP_LOGE(TAG, "no tile loader");
    for (int i = 0; i < CARD_PATIENCE_MS / 10 && !tiles_ready(); i++) vTaskDelay(pdMS_TO_TICKS(10));
    tiles_show();  // the built-in book if the card is slow; the card's pages then replace it when ready
    bsp_display_show();
    ESP_LOGI(TAG, "ready to talk at %d ms", (int)now_ms());

    motion_set_mount(g_prefs.mount);
    s_motion_ok = motion_start();
    s_camera_ok = viewfinder_start(g_prefs.mirror, g_prefs.flip, g_prefs.focus);
    net_start();
    if (!g_prefs.seen) handle(&(app_event_t){.type = EV_SETUP});  // once, for whoever just flashed it

    for (app_event_t e;;) {
        if (xQueueReceive(s_events, &e, pdMS_TO_TICKS(50)) == pdTRUE) handle(&e);
        tick();
    }
}
