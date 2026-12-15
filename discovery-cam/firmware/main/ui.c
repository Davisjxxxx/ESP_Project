#include "ui.h"
#include <stdio.h>
#include <string.h>
#include "assets.h"
#include "cue_table.h"

#if defined(ESP_PLATFORM) || defined(SIMULATOR)
#include "bsp/esp-bsp.h"
#define LOCK() bsp_display_lock(0)
#define UNLOCK() bsp_display_unlock()
#else
#define LOCK()
#define UNLOCK()
#endif

#define C_BG lv_color_hex(0xF7F7F2)
#define C_INK lv_color_hex(0x14213D)
#define C_BLUE lv_color_hex(0x1D4ED8)
#define C_GREEN lv_color_hex(0x15803D)
#define C_GREY lv_color_hex(0xD9DCE3)
#define C_GOLD lv_color_hex(0xF5B700)
#define BAR_H 56
#define PICTURE_LEAD_MS 30  // the screen takes about this long to show a change, so ask early

static void (*s_post)(event_t, int);
static int (*s_audio_ms)(void);

static lv_obj_t *s_bar, *s_tab[2], *s_screen[STATE_COUNT];
static lv_obj_t *s_silence;
static lv_obj_t *s_pager, *s_dots;
static lv_obj_t *s_quest_card, *s_hint, *s_quest_word, *s_play, *s_view, *s_notice, *s_shutter, *s_busy;
static lv_obj_t *s_photo, *s_save, *s_save_text;
static lv_obj_t *s_face, *s_mouth, *s_hand, *s_clip, *s_stars[3], *s_word, *s_again, *s_next;
static lv_image_dsc_t s_view_dsc, s_photo_dsc, s_clip_dsc;
static lesson_view_t s_lesson;
static lv_timer_t *s_lesson_timer;
static int s_last_mouth, s_last_hand, s_last_rep;

static void on_click(lv_event_t *e)
{
    const intptr_t packed = (intptr_t)lv_event_get_user_data(e);
    s_post((event_t)(packed >> 8), packed & 0xFF);
}

static void clickable(lv_obj_t *obj, event_t event, int value)
{
    lv_obj_set_clickable(obj, true);
    // Fires on release however long the press was: some children press slowly. Swipes are filtered in on_swipe.
    lv_obj_add_event_cb(obj, on_click, LV_EVENT_CLICKED, (void *)(((intptr_t)event << 8) | value));
    lv_obj_set_style_transform_scale(obj, 245, LV_STATE_PRESSED);
    lv_obj_set_style_opa(obj, LV_OPA_80, LV_STATE_PRESSED);
}

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, lv_color_t color, int radius)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, color, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    return o;
}

static lv_obj_t *text(lv_obj_t *parent, const char *value, const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *o = lv_label_create(parent);
    lv_label_set_text(o, value);
    lv_obj_set_style_text_font(o, font, 0);
    lv_obj_set_style_text_color(o, color, 0);
    lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, 0);
    return o;
}

static lv_obj_t *picture(lv_obj_t *parent, const lv_image_dsc_t *image, int x, int y)
{
    lv_obj_t *o = lv_image_create(parent);
    if (image) lv_image_set_src(o, image);
    lv_obj_set_pos(o, x, y);
    return o;
}

static lv_obj_t *button(lv_obj_t *parent, int x, int y, int w, int h, lv_color_t color, const char *value,
                        const lv_font_t *font, event_t event)
{
    lv_obj_t *o = box(parent, x, y, w, h, color, 18);
    lv_obj_center(text(o, value, font, lv_color_white()));
    clickable(o, event, 0);
    return o;
}

static void visible(lv_obj_t *o, bool show) { lv_obj_set_hidden(o, !show); }

static void frame_dsc(lv_image_dsc_t *d, int w, int h, const uint16_t *pixels)
{
    *d = (lv_image_dsc_t){
        .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565, .w = w, .h = h, .stride = w * 2},
        .data_size = (uint32_t)(w * h * 2),
        .data = (const uint8_t *)pixels,
    };
}

static void set_frame(lv_obj_t *obj, lv_image_dsc_t *d, int w, int h, const uint16_t *pixels)
{
    const bool first = d->data == NULL;
    frame_dsc(d, w, h, pixels);
    if (first) lv_image_set_src(obj, d);
    lv_obj_invalidate(obj);
}

// ---------------------------------------------------------------- Tab bar

static void build_bar(lv_obj_t *root)
{
    s_bar = box(root, 0, 0, SCREEN_W, BAR_H, lv_color_white(), 0);
    static const char *const icons[2] = {"icon_talk", "icon_camera"}, *const names[2] = {"Talk", "Camera"};
    for (int i = 0; i < 2; i++) {
        s_tab[i] = box(s_bar, 4 + i * 158, 4, 154, BAR_H - 8, C_GREY, 14);
        picture(s_tab[i], asset_image(icons[i]), 10, 4);
        lv_obj_t *label = text(s_tab[i], names[i], &lv_font_montserrat_20, C_INK);
        lv_obj_align(label, LV_ALIGN_LEFT_MID, 56, 0);
        clickable(s_tab[i], i ? EV_TAB_CAMERA : EV_TAB_TALK, 0);
    }
}

// ---------------------------------------------------------------- Tab 1: picture book

static int s_page;

static void show_page(int page)
{
    const int pages = (int)lv_obj_get_child_count(s_pager);
    s_page = page < 0 ? 0 : page >= pages ? pages - 1 : page;
    for (int i = 0; i < pages; i++) {
        visible(lv_obj_get_child(s_pager, i), i == s_page);
        lv_obj_set_style_bg_color(lv_obj_get_child(s_dots, i), i == s_page ? C_BLUE : C_GREY, 0);
    }
}

// One swipe turns exactly one page. Drag-scrolling could skip pages and redraws the whole screen constantly.
static void on_swipe(lv_event_t *e)
{
    (void)e;
    lv_indev_t *touch = lv_indev_active();
    const lv_dir_t dir = lv_indev_get_gesture_dir(touch);
    if (dir != LV_DIR_LEFT && dir != LV_DIR_RIGHT) return;
    lv_indev_wait_release(touch);  // the tile under the finger must not speak
    show_page(s_page + (dir == LV_DIR_LEFT ? 1 : -1));
}

static void build_book(lv_obj_t *s)
{
    s_pager = box(s, 0, 0, SCREEN_W, 404, C_BG, 0);
    lv_obj_set_clickable(s_pager, true);
    lv_obj_add_event_cb(s_pager, on_swipe, LV_EVENT_GESTURE, NULL);
    lv_obj_set_gesture_bubble(s_pager, false);
    s_dots = box(s, 0, 404, SCREEN_W, 20, C_BG, 0);
}

void ui_set_book(const book_t *book)
{
    LOCK();
    lv_obj_clean(s_pager);
    lv_obj_clean(s_dots);
    for (int p = 0; p < book->pages; p++) {
        lv_obj_t *page = box(s_pager, 0, 0, SCREEN_W, 404, C_BG, 0);
        for (int i = 0; i < book->counts[p]; i++) {
            const tile_t *t = &book->tiles[p][i];
            lv_obj_t *tile = box(page, 4 + (i % 2) * 158, 3 + (i / 2) * 134, 154, 130, lv_color_white(), 12);
            lv_obj_set_style_border_width(tile, 2, 0);
            lv_obj_set_style_border_color(tile, C_INK, 0);
            lv_obj_set_style_clip_corner(tile, true, 0);
            picture(tile, &t->image, -1, -2);
            lv_obj_t *label = text(tile, t->label, &lv_font_montserrat_20, C_INK);
            lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
            lv_obj_set_size(label, 146, 22);
            lv_obj_align(label, LV_ALIGN_BOTTOM_MID, 0, -1);
            clickable(tile, EV_TILE, p * TILES_PER_PAGE + i);
        }
        box(s_dots, SCREEN_W / 2 - book->pages * 10 + p * 20 + 4, 4, 12, 12, C_GREY, 6);
    }
    if (book->pages) show_page(s_page);
    UNLOCK();
}

// ---------------------------------------------------------------- Tab 2: viewfinder

static void build_viewfinder(lv_obj_t *s)
{
    s_quest_card = box(s, 4, 2, 312, 92, lv_color_white(), 14);
    s_hint = picture(s_quest_card, NULL, 4, 2);
    s_quest_word = text(s_quest_card, "", &lv_font_montserrat_32, C_INK);
    lv_label_set_long_mode(s_quest_word, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(s_quest_word, 164, 38);
    lv_obj_align(s_quest_word, LV_ALIGN_LEFT_MID, 98, 0);
    lv_obj_t *close = box(s_quest_card, 264, 22, 48, 48, C_GREY, 24);
    lv_obj_center(text(close, LV_SYMBOL_CLOSE, &lv_font_montserrat_20, C_INK));
    clickable(s_quest_card, EV_QUEST_HEAR, 0);
    clickable(close, EV_QUEST_TOGGLE, 0);

    s_play = button(s, 60, 14, 200, 66, C_GREEN, LV_SYMBOL_PLAY " Play", &lv_font_montserrat_32, EV_QUEST_TOGGLE);

    lv_obj_t *frame = box(s, 0, 98, VIEW_W, VIEW_H, lv_color_hex(0x222222), 0);
    s_notice = text(frame, "", &lv_font_montserrat_24, lv_color_white());
    lv_obj_set_width(s_notice, 280);
    lv_obj_center(s_notice);
    s_view = picture(frame, NULL, 0, 0);
    visible(s_view, false);
    s_busy = box(frame, 60, 86, 200, 68, C_INK, 18);
    lv_obj_set_style_bg_opa(s_busy, LV_OPA_80, 0);
    lv_obj_center(text(s_busy, "Looking...", &lv_font_montserrat_32, lv_color_white()));

    s_shutter = box(s, 120, 342, 80, 80, lv_color_hex(0xDC2626), 40);
    lv_obj_set_style_border_width(s_shutter, 6, 0);
    lv_obj_set_style_border_color(s_shutter, C_INK, 0);
    lv_obj_set_ext_click_area(s_shutter, 30);
    clickable(s_shutter, EV_SHUTTER, 0);
}

void ui_set_quest(const char *word, const char *quest_id, bool can_play)
{
    LOCK();
    visible(s_quest_card, word != NULL);
    visible(s_play, word == NULL && can_play);
    if (word) {
        char name[40];
        snprintf(name, sizeof name, "hint_%.24s", quest_id);
        const lv_image_dsc_t *hint = asset_image(name);
        visible(s_hint, hint != NULL);
        if (hint) lv_image_set_src(s_hint, hint);
        lv_label_set_text(s_quest_word, word);
        lv_obj_set_style_text_font(s_quest_word, strlen(word) > 8 ? &lv_font_montserrat_24 : &lv_font_montserrat_32, 0);
    }
    UNLOCK();
}

void ui_view_frame(const uint16_t *pixels)
{
    LOCK();
    visible(s_view, true);
    set_frame(s_view, &s_view_dsc, VIEW_W, VIEW_H, pixels);
    UNLOCK();
}

void ui_notice(const char *value)
{
    LOCK();
    visible(s_view, false);
    lv_label_set_text(s_notice, value);
    UNLOCK();
}

// ---------------------------------------------------------------- Tab 2: snap-to-show

static void build_snap(lv_obj_t *s)
{
    s_photo = picture(s, NULL, 0, 0);
    s_save = box(s, 256, 8, 56, 56, lv_color_white(), 28);
    lv_obj_set_style_bg_opa(s_save, LV_OPA_80, 0);
    picture(s_save, asset_image("icon_star"), 8, 8);
    clickable(s_save, EV_SAVE_TILE, 0);
    s_save_text = text(s, "", &lv_font_montserrat_20, lv_color_white());
    lv_obj_set_style_bg_color(s_save_text, C_INK, 0);
    lv_obj_set_style_bg_opa(s_save_text, LV_OPA_80, 0);
    lv_obj_set_style_pad_all(s_save_text, 8, 0);
    lv_obj_set_style_radius(s_save_text, 10, 0);
    lv_obj_align(s_save_text, LV_ALIGN_TOP_MID, -20, 14);
    button(s, 4, 374, 96, 102, lv_color_hex(0x475569), LV_SYMBOL_LEFT "\nBack", &lv_font_montserrat_24, EV_BACK);
    button(s, 104, 374, 212, 102, C_GREEN, "I want this!", &lv_font_montserrat_32, EV_WANT);
}

void ui_snap_photo(const uint16_t *pixels)
{
    LOCK();
    set_frame(s_photo, &s_photo_dsc, SNAP_W, SNAP_H, pixels);
    visible(s_save, true);
    visible(s_save_text, false);
    UNLOCK();
}

void ui_snap_saved(bool ok)
{
    LOCK();
    visible(s_save, !ok);
    visible(s_save_text, true);
    lv_label_set_text(s_save_text, ok ? "Saved to Talk" : "Could not save");
    UNLOCK();
}

// ---------------------------------------------------------------- Tab 2: teacher

static void build_teacher(lv_obj_t *s)
{
    s_face = box(s, 0, BAR_H, SCREEN_W, 300, lv_color_hex(0xE8F4FF), 0);
    picture(s_face, asset_image("face"), 0, 0);
    s_mouth = picture(s_face, asset_image("mouth_X"), MOUTH_X, MOUTH_Y);
    s_hand = picture(s_face, NULL, 0, 0);
    s_clip = picture(s, NULL, 0, 0);
    s_word = text(s, "", &lv_font_montserrat_48, C_INK);
    lv_obj_set_width(s_word, SCREEN_W);
    lv_obj_set_pos(s_word, 0, 358);

    lv_obj_t *talk = box(s, 4, 4, 52, 48, lv_color_white(), 14);
    picture(talk, asset_image("icon_talk"), 6, 4);
    clickable(talk, EV_TAB_TALK, 0);
    for (int i = 0; i < 3; i++) {
        s_stars[i] = box(s, 98 + i * 46, 10, 36, 36, C_GREY, 18);
        lv_obj_set_style_border_width(s_stars[i], 3, 0);
        lv_obj_set_style_border_color(s_stars[i], C_INK, 0);
    }
    s_again = button(s, 4, 412, 154, 64, C_BLUE, LV_SYMBOL_REFRESH " Again", &lv_font_montserrat_24, EV_REPLAY);
    s_next = button(s, 162, 412, 154, 64, C_GREEN, "Next " LV_SYMBOL_RIGHT, &lv_font_montserrat_24, EV_NEXT);
}

static void set_hand(const char *id)
{
    for (size_t i = 0; i < sizeof HAND_CUES / sizeof HAND_CUES[0]; i++) {
        if (strcmp(HAND_CUES[i].id, id)) continue;
        char name[24];
        snprintf(name, sizeof name, "hand_%s", id);
        const lv_image_dsc_t *image = asset_image(name);
        if (!image) break;
        lv_image_set_src(s_hand, image);
        lv_obj_set_pos(s_hand, HAND_CUES[i].x, HAND_CUES[i].y);
        visible(s_hand, true);
        return;
    }
    visible(s_hand, false);
}

// The audio position is the only clock, so the picture cannot drift from the sound.
static void lesson_tick(lv_timer_t *timer)
{
    (void)timer;
    const int now = s_audio_ms();
    if (now < 0) return;
    const uint32_t ms = (uint32_t)now + PICTURE_LEAD_MS;

    const int mouth = cues_at(s_lesson.mouth, s_lesson.mouth_count, ms);
    if (mouth != s_last_mouth && mouth >= 0) {
        char name[16];
        snprintf(name, sizeof name, "mouth_%.7s", s_lesson.mouth[mouth].value);
        const lv_image_dsc_t *image = asset_image(name);
        if (image) lv_image_set_src(s_mouth, image);
        s_last_mouth = mouth;
    }
    const int hand = cues_at(s_lesson.hands, s_lesson.hand_count, ms);
    if (hand != s_last_hand && hand >= 0) {
        set_hand(s_lesson.hands[hand].value);
        s_last_hand = hand;
    }
    int rep = 0;
    while (rep < 3 && s_lesson.reps[rep][1] && ms >= s_lesson.reps[rep][1]) rep++;
    if (rep != s_last_rep) {
        for (int i = 0; i < 3; i++) lv_obj_set_style_bg_color(s_stars[i], i < rep ? C_GOLD : C_GREY, 0);
        lv_label_set_text(s_word, rep == 0 ? s_lesson.syllables : s_lesson.word);
        if (rep) visible(s_next, true);  // after hearing it once, a child who has had enough may move on
        s_last_rep = rep;
    }
}

void ui_teacher_start(const lesson_view_t *lesson, bool clip)
{
    LOCK();
    s_lesson = *lesson;
    s_last_mouth = s_last_hand = s_last_rep = -1;
    for (int i = 0; i < 3; i++) lv_obj_set_style_bg_color(s_stars[i], C_GREY, 0);
    lv_image_set_src(s_mouth, asset_image("mouth_X"));
    visible(s_hand, false);
    visible(s_clip, false);  // appears with its first frame, so the previous word's video never flashes up
    visible(s_word, !clip);
    lv_label_set_text(s_word, lesson->syllables);
    lv_obj_set_style_text_font(s_word, strlen(lesson->syllables) > 9 ? &lv_font_montserrat_32 : &lv_font_montserrat_48, 0);
    visible(s_again, false);
    visible(s_next, false);
    lv_timer_resume(s_lesson_timer);
    UNLOCK();
}

void ui_clip_frame(const uint16_t *pixels)
{
    LOCK();
    visible(s_clip, true);
    set_frame(s_clip, &s_clip_dsc, SCREEN_W, SCREEN_H, pixels);
    UNLOCK();
}

void ui_teacher_done(void)
{
    LOCK();
    lv_timer_pause(s_lesson_timer);
    for (int i = 0; i < 3; i++) lv_obj_set_style_bg_color(s_stars[i], C_GOLD, 0);
    lv_image_set_src(s_mouth, asset_image("mouth_X"));
    visible(s_hand, false);
    visible(s_again, true);
    visible(s_next, true);
    UNLOCK();
}

// ---------------------------------------------------------------- Shared

void ui_show(state_t state)
{
    LOCK();
    // The frozen photo stays on the viewfinder screen while it is being checked.
    const state_t shown = state == FREEZE_AND_UPLOAD_WIFI ? CAMERA_VIEWFINDER : state;
    for (int i = 0; i < STATE_COUNT; i++)
        if (s_screen[i]) visible(s_screen[i], i == (int)shown);
    visible(s_bar, shown == AAC_PICTURE_BOOK || shown == CAMERA_VIEWFINDER);
    for (int i = 0; i < 2; i++)
        lv_obj_set_style_bg_color(s_tab[i], (i == 1) == (shown == CAMERA_VIEWFINDER) ? C_GOLD : C_GREY, 0);
    visible(s_busy, state == FREEZE_AND_UPLOAD_WIFI);
    visible(s_shutter, state == CAMERA_VIEWFINDER);
    if (state != TEACHER_3X_PLAYBACK) {
        lv_timer_pause(s_lesson_timer);
        visible(s_clip, false);
    }
    UNLOCK();
}

void ui_locator(bool ringing)
{
    LOCK();
    visible(s_silence, ringing);
    if (ringing) lv_display_trigger_activity(lv_display_get_default());
    UNLOCK();
}

uint32_t ui_idle_ms(void)
{
    LOCK();
    const uint32_t ms = lv_display_get_inactive_time(NULL);
    UNLOCK();
    return ms;
}

void ui_init(void (*post)(event_t, int), int (*audio_ms)(void))
{
    LOCK();
    s_post = post;
    s_audio_ms = audio_ms;
    lv_obj_t *root = lv_screen_active();
    lv_obj_set_style_bg_color(root, C_BG, 0);
    lv_obj_set_scrollable(root, false);
    build_bar(root);
    static void (*const build[STATE_COUNT])(lv_obj_t *) = {
        [AAC_PICTURE_BOOK] = build_book, [CAMERA_VIEWFINDER] = build_viewfinder,
        [SNAP_TO_SHOW_OFFLINE] = build_snap, [TEACHER_3X_PLAYBACK] = build_teacher};
    for (int i = 0; i < STATE_COUNT; i++) {
        if (!build[i]) continue;
        const int top = i == AAC_PICTURE_BOOK || i == CAMERA_VIEWFINDER ? BAR_H : 0;
        s_screen[i] = box(root, 0, top, SCREEN_W, SCREEN_H - top, C_BG, 0);
        build[i](s_screen[i]);
    }
    s_silence = button(root, 16, 186, 288, 108, C_BLUE, LV_SYMBOL_MUTE "  Stop sound",
                       &lv_font_montserrat_24, EV_SILENCE);
    visible(s_silence, false);
    s_lesson_timer = lv_timer_create(lesson_tick, 20, NULL);
    lv_timer_pause(s_lesson_timer);
    ui_set_quest(NULL, NULL, false);
    ui_show(AAC_PICTURE_BOOK);
    UNLOCK();
}
