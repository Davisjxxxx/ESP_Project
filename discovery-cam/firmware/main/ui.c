#include "ui.h"
#include <stdatomic.h>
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
#define C_SLATE lv_color_hex(0x475569)
#define BAR_H 56        // the tab bar, upright
#define WIDE_BAR_H 48   // and sideways, where it covers only the left half
#define PICTURE_LEAD_MS 30  // the screen takes about this long to show a change, so ask early

static void (*s_post)(event_t, int);
static int (*s_audio_ms)(void);

static atomic_int s_turn;
static bool s_wide;  // the screen is 480x320 instead of 320x480
static lv_obj_t *s_bar, *s_tab[2], *s_screen[STATE_COUNT];
static lv_obj_t *s_silence, *s_battery;
static lv_obj_t *s_pager, *s_dots;
static lv_obj_t *s_quest_card, *s_hint, *s_quest_word, *s_close, *s_play, *s_frame, *s_view, *s_notice, *s_shutter;
static lv_obj_t *s_busy, *s_busy_text;
static lv_obj_t *s_photo, *s_save, *s_save_text, *s_back, *s_want;
static lv_obj_t *s_setup_view, *s_setup_text, *s_setup_up, *s_setup_rotate, *s_setup_footer;
static lv_obj_t *s_talk, *s_face, *s_mouth, *s_hand, *s_clip, *s_stars[3], *s_word, *s_again, *s_next;
static lv_image_dsc_t s_view_dsc, s_photo_dsc, s_clip_dsc;
static lesson_view_t s_lesson;
static lv_timer_t *s_lesson_timer;
static bool s_lesson_clip;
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

static void place(lv_obj_t *o, int x, int y, int w, int h)
{
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
}

// The biggest font in which the text fits on one line.
static void fit_text(lv_obj_t *label, int width, const lv_font_t *biggest)
{
    static const lv_font_t *const fonts[] = {&lv_font_montserrat_48, &lv_font_montserrat_32, &lv_font_montserrat_24,
                                             &lv_font_montserrat_20};
    size_t i = 0;
    while (fonts[i] != biggest) i++;
    for (; i + 1 < sizeof fonts / sizeof fonts[0]; i++) {
        lv_point_t size;
        lv_text_get_size(&size, lv_label_get_text(label), fonts[i], 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (size.x <= width) break;
    }
    lv_obj_set_style_text_font(label, fonts[i], 0);
}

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
    const bool resized = d->data == NULL || d->header.w != w || d->header.h != h;
    frame_dsc(d, w, h, pixels);
    if (resized) lv_image_set_src(obj, d);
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
        text(s_tab[i], names[i], &lv_font_montserrat_20, C_INK);
        clickable(s_tab[i], i ? EV_TAB_CAMERA : EV_TAB_TALK, 0);
    }
}

static void arrange_bar(void)
{
    if (s_wide) {
        place(s_bar, 0, 0, 240, WIDE_BAR_H);
        place(s_tab[0], 2, 2, 104, 44);
        place(s_tab[1], 108, 2, 130, 44);
    } else {
        place(s_bar, 0, 0, SCREEN_W, BAR_H);
        for (int i = 0; i < 2; i++) place(s_tab[i], 4 + i * 158, 4, 154, BAR_H - 8);
    }
    for (int i = 0; i < 2; i++) {
        lv_obj_set_pos(lv_obj_get_child(s_tab[i], 0), s_wide ? 4 : 10, s_wide ? 2 : 4);
        lv_obj_align(lv_obj_get_child(s_tab[i], 1), LV_ALIGN_LEFT_MID, s_wide ? 46 : 56, 0);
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
    s_pager = box(s, 0, 0, 0, 0, C_BG, 0);
    lv_obj_set_clickable(s_pager, true);
    lv_obj_add_event_cb(s_pager, on_swipe, LV_EVENT_GESTURE, NULL);
    lv_obj_set_gesture_bubble(s_pager, false);
    s_dots = box(s, 0, 0, 0, 0, C_BG, 0);
}

// Tiles keep their reading order: two across when upright, three across sideways.
static void arrange_book(void)
{
    const int across = s_wide ? 3 : 2, pitch = s_wide ? 135 : 134, top = s_wide ? 1 : 3;
    const int width = s_wide ? SCREEN_H : SCREEN_W, height = s_wide ? 272 : 404;
    place(s_pager, 0, s_wide ? WIDE_BAR_H : 0, width, height);
    if (s_wide) place(s_dots, 240, 14, 240, 20);
    else place(s_dots, 0, 404, SCREEN_W, 20);
    const int pages = (int)lv_obj_get_child_count(s_pager);
    for (int p = 0; p < pages; p++) {
        lv_obj_t *page = lv_obj_get_child(s_pager, p);
        lv_obj_set_size(page, width, height);
        for (int i = 0; i < (int)lv_obj_get_child_count(page); i++)
            lv_obj_set_pos(lv_obj_get_child(page, i), 4 + i % across * 158, top + i / across * pitch);
        lv_obj_set_pos(lv_obj_get_child(s_dots, p), (s_wide ? 100 : SCREEN_W / 2) - pages * 10 + p * 20 + 4, 4);
    }
}

void ui_set_book(const book_t *book)
{
    LOCK();
    lv_obj_clean(s_pager);
    lv_obj_clean(s_dots);
    for (int p = 0; p < book->pages; p++) {
        lv_obj_t *page = box(s_pager, 0, 0, 0, 0, C_BG, 0);
        for (int i = 0; i < book->counts[p]; i++) {
            const tile_t *t = &book->tiles[p][i];
            lv_obj_t *tile = box(page, 0, 0, 154, 130, lv_color_white(), 12);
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
        box(s_dots, 0, 0, 12, 12, C_GREY, 6);
    }
    arrange_book();
    if (book->pages) show_page(s_page);
    UNLOCK();
}

// ---------------------------------------------------------------- Tab 2: viewfinder

static void build_viewfinder(lv_obj_t *s)
{
    s_quest_card = box(s, 0, 0, 0, 0, lv_color_white(), 14);
    s_hint = picture(s_quest_card, NULL, 4, 2);
    s_quest_word = text(s_quest_card, "", &lv_font_montserrat_32, C_INK);
    s_close = box(s_quest_card, 0, 0, 48, 48, C_GREY, 24);
    lv_obj_center(text(s_close, LV_SYMBOL_CLOSE, &lv_font_montserrat_20, C_INK));
    clickable(s_quest_card, EV_QUEST_HEAR, 0);
    clickable(s_close, EV_QUEST_TOGGLE, 0);

    s_play = button(s, 0, 0, 200, 66, C_GREEN, LV_SYMBOL_PLAY " Play", &lv_font_montserrat_32, EV_QUEST_TOGGLE);

    s_frame = box(s, 0, 0, 0, 0, lv_color_hex(0x222222), 0);
    s_notice = text(s_frame, "", &lv_font_montserrat_24, lv_color_white());
    s_view = picture(s_frame, NULL, 0, 0);
    visible(s_view, false);
    s_busy = box(s_frame, 0, 0, 200, 68, C_INK, 18);
    lv_obj_set_style_bg_opa(s_busy, LV_OPA_80, 0);
    s_busy_text = text(s_busy, "", &lv_font_montserrat_32, lv_color_white());
    lv_obj_center(s_busy_text);

    s_shutter = box(s, 0, 0, 80, 80, lv_color_hex(0xDC2626), 40);
    lv_obj_set_style_border_width(s_shutter, 6, 0);
    lv_obj_set_style_border_color(s_shutter, C_INK, 0);
    lv_obj_set_ext_click_area(s_shutter, 30);
    clickable(s_shutter, EV_SHUTTER, 0);
}

// The sensor sees a wide picture when the device is upright and a tall one when it is on its side.
static void arrange_viewfinder(void)
{
    if (s_wide) {
        place(s_quest_card, 4, 52, 232, 140);
        place(s_quest_word, 4, 97, 224, 38);
        lv_obj_set_pos(s_close, 180, 4);
        lv_obj_set_pos(s_play, 20, 90);
        place(s_frame, 240, 0, VIEW_H, VIEW_W);
        lv_obj_set_pos(s_busy, 20, 126);
        lv_obj_set_pos(s_shutter, 80, 216);
    } else {
        place(s_quest_card, 4, 2, 312, 92);
        place(s_quest_word, 98, 27, 164, 38);
        lv_obj_set_pos(s_close, 264, 22);
        lv_obj_set_pos(s_play, 60, 14);
        place(s_frame, 0, 98, VIEW_W, VIEW_H);
        lv_obj_set_pos(s_busy, 60, 86);
        lv_obj_set_pos(s_shutter, 120, 342);
    }
    lv_obj_set_width(s_notice, s_wide ? 220 : 280);
    lv_obj_center(s_notice);
    fit_text(s_quest_word, s_wide ? 220 : 160, &lv_font_montserrat_32);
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
        fit_text(s_quest_word, s_wide ? 220 : 160, &lv_font_montserrat_32);
    }
    UNLOCK();
}

void ui_view_frame(const uint16_t *pixels, int turn)
{
    LOCK();
    if (turn == atomic_load(&s_turn)) {
        visible(s_view, true);
        visible(s_setup_view, true);
        set_frame(s_view, &s_view_dsc, s_wide ? VIEW_H : VIEW_W, s_wide ? VIEW_W : VIEW_H, pixels);
        if (!lv_obj_is_hidden(s_screen[GROWN_UP_SETUP])) lv_image_set_src(s_setup_view, &s_view_dsc);
    }
    UNLOCK();
}

static void busy(const char *value)
{
    visible(s_busy, value != NULL);
    visible(s_shutter, value == NULL);
    if (value) lv_label_set_text(s_busy_text, value);
}

void ui_hold_still(void)
{
    LOCK();
    busy("Hold still");
    UNLOCK();
}

void ui_notice(const char *value)
{
    LOCK();
    visible(s_view, false);
    busy(NULL);
    lv_label_set_text(s_notice, value);
    UNLOCK();
}

// ---------------------------------------------------------------- Tab 2: snap-to-show

static void build_snap(lv_obj_t *s)
{
    s_photo = picture(s, NULL, 0, 0);
    s_save = box(s, 0, 0, 56, 56, lv_color_white(), 28);
    lv_obj_set_style_bg_opa(s_save, LV_OPA_80, 0);
    picture(s_save, asset_image("icon_star"), 8, 8);
    clickable(s_save, EV_SAVE_TILE, 0);
    s_save_text = text(s, "", &lv_font_montserrat_20, lv_color_white());
    lv_obj_set_style_bg_color(s_save_text, C_INK, 0);
    lv_obj_set_style_bg_opa(s_save_text, LV_OPA_80, 0);
    lv_obj_set_style_pad_all(s_save_text, 8, 0);
    lv_obj_set_style_radius(s_save_text, 10, 0);
    s_back = button(s, 0, 0, 0, 0, C_SLATE, LV_SYMBOL_LEFT "\nBack", &lv_font_montserrat_24, EV_BACK);
    s_want = button(s, 0, 0, 0, 0, C_GREEN, "I want this!", &lv_font_montserrat_32, EV_WANT);
}

void ui_photo_size(int *w, int *h)
{
    LOCK();
    *w = s_wide ? 240 : 320;
    *h = s_wide ? 320 : 368;
    UNLOCK();
}

static void arrange_snap(void)
{
    if (s_wide) {
        lv_obj_set_pos(s_save, 176, 8);
        lv_obj_set_pos(s_save_text, 8, 14);
        place(s_want, 246, 6, 228, 190);
        place(s_back, 246, 202, 228, 112);
    } else {
        lv_obj_set_pos(s_save, 256, 8);
        lv_obj_set_pos(s_save_text, 60, 14);
        place(s_back, 4, 374, 96, 102);
        place(s_want, 104, 374, 212, 102);
    }
}

void ui_snap_photo(const uint16_t *pixels, int w, int h)
{
    LOCK();
    set_frame(s_photo, &s_photo_dsc, w, h, pixels);
    visible(s_photo, true);
    UNLOCK();
}

void ui_snap_saved(save_state_t state)
{
    static const char *const words[] = {"Saving...", "Saved to Talk", "Could not save"};
    LOCK();
    visible(s_save, state == SAVE_FAILED);
    visible(s_save_text, true);
    lv_label_set_text(s_save_text, words[state]);
    UNLOCK();
}

// ---------------------------------------------------------------- Tab 2: teacher

static void build_teacher(lv_obj_t *s)
{
    s_face = box(s, 0, 0, SCREEN_W, 300, lv_color_hex(0xE8F4FF), 0);
    picture(s_face, asset_image("face"), 0, 0);
    s_mouth = picture(s_face, asset_image("mouth_X"), MOUTH_X, MOUTH_Y);
    s_hand = picture(s_face, NULL, 0, 0);
    s_clip = picture(s, NULL, 0, 0);
    s_word = text(s, "", &lv_font_montserrat_48, C_INK);
    s_talk = box(s, 4, 4, 52, 48, lv_color_white(), 14);
    picture(s_talk, asset_image("icon_talk"), 6, 4);
    clickable(s_talk, EV_TAB_TALK, 0);
    for (int i = 0; i < 3; i++) {
        s_stars[i] = box(s, 0, 0, 36, 36, C_GREY, 18);
        lv_obj_set_style_border_width(s_stars[i], 3, 0);
        lv_obj_set_style_border_color(s_stars[i], C_INK, 0);
    }
    s_again = button(s, 0, 0, 152, 64, C_BLUE, LV_SYMBOL_REFRESH " Again", &lv_font_montserrat_24, EV_REPLAY);
    s_next = button(s, 0, 0, 152, 64, C_GREEN, "Next " LV_SYMBOL_RIGHT, &lv_font_montserrat_24, EV_NEXT);
}

static void arrange_teacher(void)
{
    if (s_wide) {  // controls on the left, under the Talk button; the teacher on the right
        lv_obj_set_pos(s_face, 160, 10);
        lv_obj_set_pos(s_clip, 216, 4);
        for (int i = 0; i < 3; i++) lv_obj_set_pos(s_stars[i], 12 + i * 50, 64);
        lv_obj_set_pos(s_word, 0, 118);
        lv_obj_set_pos(s_again, 4, 180);
        lv_obj_set_pos(s_next, 4, 250);
    } else {
        lv_obj_set_pos(s_face, 0, BAR_H);
        lv_obj_set_pos(s_clip, 0, 0);
        for (int i = 0; i < 3; i++) lv_obj_set_pos(s_stars[i], 98 + i * 46, 10);
        lv_obj_set_pos(s_word, 0, 358);
        lv_obj_set_pos(s_again, 4, 412);
        lv_obj_set_pos(s_next, 164, 412);
    }
    lv_obj_set_width(s_word, s_wide ? 160 : SCREEN_W);
    fit_text(s_word, s_wide ? 154 : 312, &lv_font_montserrat_48);
}

void ui_clip_size(int *w, int *h)
{
    LOCK();
    *w = s_wide ? 208 : SCREEN_W;  // sideways, the upright film is shrunk to fit
    *h = s_wide ? 312 : SCREEN_H;
    UNLOCK();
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
        fit_text(s_word, s_wide ? 154 : 312, &lv_font_montserrat_48);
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
    s_lesson_clip = clip;
    visible(s_face, true);
    visible(s_word, !clip || s_wide);
    lv_label_set_text(s_word, lesson->syllables);
    fit_text(s_word, s_wide ? 154 : 312, &lv_font_montserrat_48);
    visible(s_again, false);
    visible(s_next, false);
    lv_timer_resume(s_lesson_timer);
    UNLOCK();
}

void ui_clip_frame(const uint16_t *pixels, int w, int h)
{
    LOCK();
    if (s_wide == (w != SCREEN_W)) {  // else the screen turned while this frame was being decoded
        visible(s_clip, true);
        visible(s_face, false);  // sideways, the film does not cover it
        set_frame(s_clip, &s_clip_dsc, w, h, pixels);
    }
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

// ---------------------------------------------------------------- Setup, for grown-ups. Always drawn upright.

static void build_setup(lv_obj_t *s)
{
    box(s, 0, 0, VIEW_W, VIEW_H, lv_color_hex(0x222222), 0);
    s_setup_view = picture(s, NULL, 0, 0);
    s_setup_text = text(s, "", &lv_font_montserrat_20, C_INK);
    lv_label_set_long_mode(s_setup_text, LV_LABEL_LONG_MODE_WRAP);
    place(s_setup_text, 6, 244, 308, 72);
    const lv_font_t *font = &lv_font_montserrat_20;
    button(s, 4, 318, 154, 46, C_BLUE, "Flip picture", font, EV_SETUP_FLIP);
    button(s, 162, 318, 154, 46, C_BLUE, "Mirror it", font, EV_SETUP_MIRROR);
    s_setup_up = button(s, 4, 368, 154, 46, C_GREEN, "", font, EV_SETUP_UP);
    s_setup_rotate = button(s, 162, 368, 154, 46, C_SLATE, "", font, EV_SETUP_ROTATE);
    button(s, 4, 418, 154, 46, C_SLATE, "Set focus", font, EV_SETUP_FOCUS);
    button(s, 162, 418, 154, 46, C_INK, "Done", font, EV_TAB_TALK);
    s_setup_footer = text(s, "", &lv_font_montserrat_14, C_INK);
    place(s_setup_footer, 0, 464, SCREEN_W, 16);
}

void ui_setup_message(const char *value)
{
    LOCK();
    lv_label_set_text(s_setup_text, value);
    UNLOCK();
}

void ui_setup_status(bool rotates, bool waiting_for_side, const char *footer)
{
    LOCK();
    lv_label_set_text(lv_obj_get_child(s_setup_up, 0), waiting_for_side ? "On its side" : "This way up");
    lv_label_set_text(lv_obj_get_child(s_setup_rotate, 0), rotates ? "Turning: on" : "Turning: off");
    lv_label_set_text(s_setup_footer, footer);
    UNLOCK();
}

// ---------------------------------------------------------------- Shared

// Every position that depends on how the device is held is set here and nowhere else.
static void arrange(void)
{
    for (int i = 0; i < STATE_COUNT; i++) {
        if (!s_screen[i]) continue;
        const bool under_bar = !s_wide && (i == AAC_PICTURE_BOOK || i == CAMERA_VIEWFINDER);
        const int top = under_bar ? BAR_H : 0;
        place(s_screen[i], 0, top, s_wide ? SCREEN_H : SCREEN_W, (s_wide ? SCREEN_W : SCREEN_H) - top);
    }
    arrange_bar();
    arrange_book();
    arrange_viewfinder();
    arrange_snap();
    arrange_teacher();
    lv_obj_set_pos(s_silence, s_wide ? 96 : 16, s_wide ? 106 : 186);
    lv_obj_set_pos(s_battery, s_wide ? 400 : 240, s_wide ? 12 : 456);
}

int ui_turned(void) { return atomic_load(&s_turn); }

void ui_turn(int turn)
{
    LOCK();
    if (turn != atomic_load(&s_turn)) {
        lv_indev_reset(NULL, NULL);  // a finger already down must not press whatever lands under it
        atomic_store(&s_turn, turn);
        s_wide = turn & 1;
        lv_display_set_rotation(lv_display_get_default(), (lv_display_rotation_t)turn);
        arrange();
        // These were drawn for the old direction. Each comes back with its next picture.
        visible(s_view, false);
        visible(s_photo, false);
        visible(s_clip, false);
        visible(s_word, !s_lesson_clip || s_wide);
    }
    UNLOCK();
}

void ui_low_battery(int percent)
{
    LOCK();
    visible(s_battery, percent >= 0);
    if (percent >= 0) lv_label_set_text_fmt(s_battery, LV_SYMBOL_BATTERY_1 " %d%%", percent);
    UNLOCK();
}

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
    busy(state == FREEZE_AND_UPLOAD_WIFI ? "Looking..." : NULL);
    visible(s_setup_view, false);
    if (state == SNAP_TO_SHOW_OFFLINE) {
        visible(s_save, true);
        visible(s_save_text, false);
    }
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
        [SNAP_TO_SHOW_OFFLINE] = build_snap, [TEACHER_3X_PLAYBACK] = build_teacher, [GROWN_UP_SETUP] = build_setup};
    for (int i = 0; i < STATE_COUNT; i++) {
        if (!build[i]) continue;
        s_screen[i] = box(root, 0, 0, 0, 0, C_BG, 0);
        build[i](s_screen[i]);
    }
    lv_obj_move_foreground(s_bar);  // sideways, the screens reach up behind it
    s_battery = text(root, "", &lv_font_montserrat_20, lv_color_hex(0xB91C1C));
    visible(s_battery, false);
    s_silence = button(root, 0, 0, 288, 108, C_BLUE, LV_SYMBOL_MUTE "  Stop sound",
                       &lv_font_montserrat_24, EV_SILENCE);
    visible(s_silence, false);
    s_lesson_timer = lv_timer_create(lesson_tick, 20, NULL);
    lv_timer_pause(s_lesson_timer);
    arrange();
    ui_set_quest(NULL, NULL, false);
    ui_show(AAC_PICTURE_BOOK);
    UNLOCK();
}
