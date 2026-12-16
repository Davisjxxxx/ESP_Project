#include "fsm.h"

state_t fsm_next(state_t state, event_t event, bool quest_live)
{
    if (event == EV_TAB_TALK) return AAC_PICTURE_BOOK;

    switch (state) {
    case AAC_PICTURE_BOOK:
        if (event == EV_TAB_CAMERA) return CAMERA_VIEWFINDER;
        if (event == EV_SETUP) return GROWN_UP_SETUP;
        break;
    case CAMERA_VIEWFINDER:
        if (event == EV_FROZEN) return quest_live ? FREEZE_AND_UPLOAD_WIFI : SNAP_TO_SHOW_OFFLINE;
        break;
    case SNAP_TO_SHOW_OFFLINE:
        if (event == EV_BACK) return CAMERA_VIEWFINDER;
        break;
    case FREEZE_AND_UPLOAD_WIFI:
        if (event == EV_RESULT_FOUND || event == EV_RESULT_PRACTICE) return TEACHER_3X_PLAYBACK;
        if (event == EV_RESULT_RETRY) return CAMERA_VIEWFINDER;
        break;
    case TEACHER_3X_PLAYBACK:
        if (event == EV_NEXT) return CAMERA_VIEWFINDER;
        break;
    default:
        break;
    }
    return state;
}

const char *fsm_name(state_t state)
{
    static const char *const names[STATE_COUNT] = {
        "AAC_PICTURE_BOOK", "CAMERA_VIEWFINDER", "SNAP_TO_SHOW_OFFLINE", "FREEZE_AND_UPLOAD_WIFI", "TEACHER_3X_PLAYBACK",
        "GROWN_UP_SETUP"};
    return state < STATE_COUNT ? names[state] : "?";
}
