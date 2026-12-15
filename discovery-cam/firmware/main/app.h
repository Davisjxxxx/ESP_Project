// Shared by every module. Events: Every background task reports to main.c through app_post().
#pragma once
#include <stdint.h>
#include "fsm.h"

#ifndef SD_ROOT
#define SD_ROOT "/sdcard"  // the PC simulator points this at a folder
#endif

typedef struct {
    event_t type;
    int value;      // tile index for EV_TILE
    uint32_t tag;   // identifies which request this answers; stale answers are ignored
} app_event_t;

void app_post(event_t type, int value, uint32_t tag);  // blocks until queued; never call from the main task
