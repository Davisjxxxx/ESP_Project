// The whole mode state machine. Pure C with no ESP-IDF calls, so it is unit-tested on a PC.
#pragma once
#include <stdbool.h>

typedef enum {
    AAC_PICTURE_BOOK,
    CAMERA_VIEWFINDER,
    SNAP_TO_SHOW_OFFLINE,
    FREEZE_AND_UPLOAD_WIFI,
    TEACHER_3X_PLAYBACK,
    STATE_COUNT
} state_t;

typedef enum {
    // Touch and button
    EV_TAB_TALK,      // always available: talking never waits for anything else
    EV_TAB_CAMERA,
    EV_BACK,
    EV_NEXT,
    EV_REPLAY,
    EV_SHUTTER,
    EV_TILE,          // value = page * 6 + slot
    EV_WANT,
    EV_SAVE_TILE,
    EV_QUEST_HEAR,
    EV_QUEST_TOGGLE,
    EV_SILENCE,
    // Background tasks
    EV_FROZEN,        // the camera is holding a frame
    EV_CAMERA_FAILED,
    EV_BOOK_READY,
    EV_QUEST_READY,
    EV_QUEST_FAILED,
    EV_RESULT_FOUND,
    EV_RESULT_RETRY,
    EV_RESULT_PRACTICE,
    EV_AUDIO_DONE,
    EV_LOCATE,         // tag = request id, value = remaining milliseconds
    EVENT_COUNT
} event_t;

// quest_live: a full quest pack is in memory, Wi-Fi is up, and quests are switched on.
state_t fsm_next(state_t state, event_t event, bool quest_live);
const char *fsm_name(state_t state);
