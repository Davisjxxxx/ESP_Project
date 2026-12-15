// The picture book: pages and tiles from /sdcard/tiles, or the built-in set if there is no card.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "ui.h"

bool tiles_start(void);     // create the loader task and read the card for the first time
void tiles_reload(void);    // read the card again in the background; posts EV_BOOK_READY when done
bool tiles_ready(void);     // a freshly read book is waiting
void tiles_show(void);      // put the newest book on screen: the card's if it is ready, else the built-in one
void tiles_say(int index);    // speak tile page * 6 + slot
bool tiles_add_photo(const uint8_t *jpeg, size_t size);  // save as a "My photos" tile; false if full or no card
