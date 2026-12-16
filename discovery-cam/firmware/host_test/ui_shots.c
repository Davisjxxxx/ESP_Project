// Draws the real UI code on a PC and saves each screen as an image. Usage: ui_shots assets.bin photo.rgb outdir
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "assets.h"
#include "ui.h"

static uint8_t s_fb[SCREEN_W * SCREEN_H * 2];
static uint32_t s_tick;
static int s_audio = -1, s_last_event = -1, s_last_value;
static lv_point_t s_touch;
static bool s_down, wide;

static uint32_t tick(void) { return s_tick; }
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *p) { (void)a; (void)p; lv_display_flush_ready(d); }
static void post(event_t e, int v) { s_last_event = e; s_last_value = v; }
static int audio_ms(void) { return s_audio; }
static void read_touch(lv_indev_t *i, lv_indev_data_t *d)
{
    (void)i;
    d->point = s_touch;
    d->state = s_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}
static void run(int ms) { for (; ms > 0; ms -= 10) { s_tick += 10; lv_timer_handler(); } }

static void shot(const char *dir, const char *name)
{
    run(60);
    lv_refr_now(NULL);
    char path[256];
    snprintf(path, sizeof path, "%s/%s.ppm", dir, name);
    FILE *f = fopen(path, "wb");
    fprintf(f, "P6\n%d %d\n255\n", wide ? SCREEN_H : SCREEN_W, wide ? SCREEN_W : SCREEN_H);
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) {
        const uint16_t c = s_fb[i * 2] | s_fb[i * 2 + 1] << 8;
        fputc((c >> 11) * 255 / 31, f); fputc((c >> 5 & 63) * 255 / 63, f); fputc((c & 31) * 255 / 31, f);
    }
    fclose(f);
}

static void tap(int x, int y, int event, int value)
{
    s_last_event = -1;
    s_touch = wide ? (lv_point_t){y, SCREEN_H - 1 - x} : (lv_point_t){x, y};
    s_down = true; run(80);
    s_down = false; run(80);
    if (s_last_event != event || s_last_value != value) {
        printf("tap %d,%d gave event %d value %d, wanted %d/%d\n", x, y, s_last_event, s_last_value, event, value);
        exit(1);
    }
}

static void tap_nothing(int x, int y)
{
    s_last_event = -1;
    s_touch = (lv_point_t){x, y};
    s_down = true; run(80);
    s_down = false; run(80);
    assert(s_last_event == -1);
}

static uint8_t *load(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    assert(f);
    fseek(f, 0, SEEK_END);
    *size = ftell(f);
    rewind(f);
    uint8_t *d = aligned_alloc(16, (*size + 15) & ~15u);
    assert(fread(d, 1, *size, f) == *size);
    fclose(f);
    return d;
}

static uint16_t *crop(const uint8_t *rgb, int sw, int sh, int w, int h)  // cover-fit a 640x480 RGB photo
{
    static uint16_t *kept[16];  // still on a screen somewhere until the end
    static int n;
    uint16_t *out = kept[n++] = malloc(w * h * 2);
    const double k = (double)sw / w < (double)sh / h ? (double)sw / w : (double)sh / h;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        const uint8_t *p = rgb + ((int)((sh - h * k) / 2 + y * k) * sw + (int)((sw - w * k) / 2 + x * k)) * 3;
        out[y * w + x] = (p[0] >> 3) << 11 | (p[1] >> 2) << 5 | p[2] >> 3;
    }
    return out;
}

int main(int argc, char **argv)
{
    assert(argc == 4);
    const char *dir = argv[3];
    size_t size;
    static const uint8_t *blob, *photo;
    blob = load(argv[1], &size);
    photo = load(argv[2], &(size_t){0});
    lv_init();
    lv_tick_set_cb(tick);
    lv_display_t *d = lv_display_create(SCREEN_W, SCREEN_H);
    lv_display_set_buffers(d, s_fb, NULL, sizeof s_fb, LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(d, flush);
    lv_indev_t *touch = lv_indev_create();
    lv_indev_set_type(touch, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(touch, read_touch);
    assert(assets_init(blob, size));

    static book_t book;
    const char *label;
    const lv_image_dsc_t *image;
    for (int p = 0; p < MAX_PAGES && asset_tile(p, 0, &label, &image); p++) {
        for (int i = 0; i < TILES_PER_PAGE && asset_tile(p, i, &label, &image); i++) {
            snprintf(book.tiles[p][i].label, sizeof book.tiles[p][i].label, "%s", label);
            book.tiles[p][i].image = *image;
            book.counts[p]++;
        }
        book.pages++;
    }
    assert(book.pages == 3 && book.counts[2] == 6);

    ui_init(post, audio_ms);
    ui_set_book(&book);
    shot(dir, "1_talk");
    tap(80, 120, EV_TILE, 0);
    tap(240, 400, EV_TILE, 5);
    tap(240, 25, EV_TAB_CAMERA, 0);
    // Swipe to page 2: must turn the page and must not speak a tile.
    s_last_event = -1;
    s_touch = (lv_point_t){280, 250}; s_down = true; run(30);
    for (int x = 280; x > 40; x -= 20) { s_touch.x = x; run(10); }
    s_down = false; run(600);
    assert(s_last_event == -1);
    shot(dir, "2_talk_page2");
    tap(80, 120, EV_TILE, 6);
    // A press that rests on a tile still speaks: some children press slowly.
    s_last_event = -1; s_touch = (lv_point_t){80, 120}; s_down = true; run(900); s_down = false; run(80);
    assert(s_last_event == EV_TILE);

    uint16_t *view = crop(photo, 640, 480, VIEW_W, VIEW_H), *snap = crop(photo, 640, 480, 320, 368);
    ui_show(CAMERA_VIEWFINDER);
    ui_view_frame(view, 0);
    shot(dir, "3_camera_offline");
    tap(160, 440, EV_SHUTTER, 0);
    ui_set_quest("banana", "banana", true);
    shot(dir, "4_quest");
    tap(120, 100, EV_QUEST_HEAR, 0);
    tap(290, 104, EV_QUEST_TOGGLE, 0);
    ui_show(FREEZE_AND_UPLOAD_WIFI);
    shot(dir, "5_checking");
    tap(80, 25, EV_TAB_TALK, 0);

    ui_show(SNAP_TO_SHOW_OFFLINE);
    ui_snap_photo(snap, 320, 368);
    shot(dir, "6_snap_to_show");
    tap(210, 430, EV_WANT, 0);
    tap(50, 430, EV_BACK, 0);
    tap(284, 36, EV_SAVE_TILE, 0);

    static cue_t mouth[CUE_MAX], hands[CUE_MAX];
    lesson_view_t l = {.word = "banana", .syllables = "ba-na-na", .reps = {{200, 1876}, {3876, 4587}, {6587, 7137}},
                       .mouth = mouth, .hands = hands};
    l.mouth_count = cues_parse("0X 231A 319C 408X 758B 847C 1068X 1418B 1551C 1875X 3898A 3963C 4028B 4092C 4254B 4351C 4587X 6604A 6654C 6704B 6754C 6879B 6954C 7137X", mouth, CUE_MAX);
    l.hand_count = cues_parse("0- 231b 408- 758n 1068- 1418n 1875- 3898b 4254n 4587- 6604b 6879n 7137-", hands, CUE_MAX);
    ui_show(TEACHER_3X_PLAYBACK);
    ui_teacher_start(&l, false);
    s_audio = 230;
    shot(dir, "7_teacher_b");
    s_audio = 850;
    shot(dir, "8_teacher_n");
    tap_nothing(240, 440);           // but not before it
    s_audio = 5000;
    shot(dir, "9_teacher_pause");
    tap(30, 28, EV_TAB_TALK, 0);
    tap(240, 440, EV_NEXT, 0);       // Next appears after the first repetition
    tap_nothing(80, 440);            // Again waits for the end
    ui_teacher_done();
    shot(dir, "10_teacher_done");
    tap(80, 440, EV_REPLAY, 0);
    tap(240, 440, EV_NEXT, 0);
    ui_teacher_start(&l, true);
    ui_clip_frame(crop(photo, 640, 480, SCREEN_W, SCREEN_H), SCREEN_W, SCREEN_H);
    s_audio = 2500;
    shot(dir, "11_clip");

    ui_show(GROWN_UP_SETUP);
    ui_view_frame(view, 0);
    ui_setup_message("Good. Now turn me right, like a steering wheel, onto my side. Tap again.");
    ui_setup_status(false, true, "Battery 100%, charging  |  Memory card: yes");
    shot(dir, "12_setup");
    tap(80, 340, EV_SETUP_FLIP, 0);
    tap(240, 340, EV_SETUP_MIRROR, 0);
    tap(80, 390, EV_SETUP_UP, 0);
    tap(240, 390, EV_SETUP_ROTATE, 0);
    tap(80, 440, EV_SETUP_FOCUS, 0);
    tap(240, 440, EV_TAB_TALK, 0);

    // On its side. LVGL is given the touch point as the panel reports it, so give it that.
    ui_show(AAC_PICTURE_BOOK);
    ui_turn(1);
    wide = true;
    shot(dir, "13_side_talk");
    tap(80, 110, EV_TILE, 6);        // page 2 is still open
    tap(400, 250, EV_TILE, 11);
    tap(170, 25, EV_TAB_CAMERA, 0);
    ui_show(CAMERA_VIEWFINDER);
    ui_set_quest("banana", "banana", true);
    ui_view_frame(view, 0);          // late frame for the old side: ignored
    ui_view_frame(crop(photo, 640, 480, 240, 320), 1);
    shot(dir, "17_side_camera");
    tap(120, 256, EV_SHUTTER, 0);
    tap(204, 80, EV_QUEST_TOGGLE, 0);
    ui_show(SNAP_TO_SHOW_OFFLINE);
    ui_snap_photo(crop(photo, 640, 480, 240, 320), 240, 320);
    shot(dir, "18_side_snap");
    tap(360, 100, EV_WANT, 0);
    tap(360, 260, EV_BACK, 0);
    ui_show(TEACHER_3X_PLAYBACK);
    ui_teacher_start(&l, true);
    ui_clip_frame(crop(photo, 640, 480, 208, 312), 208, 312);
    ui_clip_frame(crop(photo, 640, 480, SCREEN_W, SCREEN_H), SCREEN_W, SCREEN_H);  // late frame for the old side: ignored
    s_audio = 2500;
    shot(dir, "14_side_clip");
    static const char *const longest[] = {"tooth-brush", "re-frig-er-a-tor"};
    for (int i = 0; i < 2; i++) {
        l.syllables = longest[i];
        ui_teacher_start(&l, false);
        s_audio = 300;
        shot(dir, i ? "16_side_long_word" : "15_side_teacher");
    }
    puts("ui tests passed");
}
