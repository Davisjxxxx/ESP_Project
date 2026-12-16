// Choices made on the setup screen. Kept apart from the Wi-Fi details, so ./flash.sh --wifi does not erase them.
// Main task only; other tasks are handed the values they need.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "turn.h"

#define FOCUS_NONE -1  // the lens cannot move, or nobody has looked yet

typedef struct {
    uint8_t version;
    uint8_t seen;            // the setup screen has been shown once
    uint8_t rotate;          // turn the screen with the device
    uint8_t mirror, flip;    // camera picture: left-right, top-bottom
    mount_t mount;
    int16_t focus;           // lens position 0-1023, or FOCUS_NONE
} prefs_t;

extern prefs_t g_prefs;
void prefs_load(void);
bool prefs_save(void);
