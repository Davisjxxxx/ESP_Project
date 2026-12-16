// The picture book: pages and tiles from /sdcard/tiles, or the built-in set if there is no card.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "ui.h"

bool tiles_start(void);     // create the loader task and read the card for the first time; posts EV_BOOK_READY
bool tiles_ready(void);     // a freshly read book is waiting
void tiles_show(void);      // put the newest book on screen: the card's if it is ready, else the built-in one
void tiles_say(int index);    // speak tile page * 6 + slot
// Copies the photo and returns at once. Writes a "My photos" tile and the full-size original to the card, posts
// EV_PHOTO_SAVED (value 1 or 0), then reads the card again.
bool tiles_save_photo(const uint8_t *jpeg, size_t size, int turn);
