// Every screen. Draws only; all decisions are made in main.c.
// Functions take the display lock themselves, so any task may call them.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "fsm.h"
#include "lvgl.h"
#include "media.h"

// Sizes with the device upright. ui_turn() swaps and rearranges everything for the other ways of holding it.
#define SCREEN_W 320
#define SCREEN_H 480
#define VIEW_W 320
#define VIEW_H 240
#define TILES_PER_PAGE 6
#define MAX_PAGES 5

typedef struct {
    char label[24];
    lv_image_dsc_t image;
    char sound[96];  // path on the SD card, or a flash asset name if it has no slash
} tile_t;

typedef struct {
    int pages;
    int counts[MAX_PAGES];
    tile_t tiles[MAX_PAGES][TILES_PER_PAGE];
} book_t;

typedef struct {
    const char *word, *syllables;
    uint32_t reps[3][2];  // start and end of each repetition, ms
    const cue_t *mouth, *hands;
    size_t mouth_count, hand_count;
} lesson_view_t;

void ui_init(void (*post)(event_t event, int value), int (*audio_ms)(void));
void ui_set_book(const book_t *book);
void ui_show(state_t state);
void ui_locator(bool ringing);
// Quarter turns as in turn.h. Safe at any time; a photo on screen must be drawn again at its new ui_photo_size().
void ui_turn(int turn);
int ui_turned(void);
// word == NULL shows plain camera mode. can_play shows the "Play" button.
void ui_set_quest(const char *word, const char *quest_id, bool can_play);
// The picture must stay valid until the next call returns. `turn` is the one it was drawn for: if the screen has
// turned since, the picture is quietly skipped.
void ui_view_frame(const uint16_t *pixels, int turn);
void ui_hold_still(void);                     // the shutter was pressed; the full-size photo takes a moment
void ui_photo_size(int *w, int *h);
void ui_snap_photo(const uint16_t *pixels, int w, int h);
typedef enum { SAVE_STARTED, SAVE_DONE, SAVE_FAILED } save_state_t;
void ui_snap_saved(save_state_t state);
void ui_teacher_start(const lesson_view_t *lesson, bool clip);  // lesson must stay valid until ui_show(other)
void ui_clip_size(int *w, int *h);            // multiples of 8
void ui_clip_frame(const uint16_t *pixels, int w, int h);
void ui_teacher_done(void);
uint32_t ui_idle_ms(void);                    // since the last touch
void ui_notice(const char *text);             // camera trouble, shown in the viewfinder area
void ui_low_battery(int percent);             // -1 hides it
void ui_setup_message(const char *text);
void ui_setup_status(bool rotates, bool waiting_for_side, const char *footer);
