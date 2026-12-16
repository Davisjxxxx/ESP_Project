// Wi-Fi plus one worker task that does every network call. Nothing here ever blocks the screen.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "media.h"

typedef struct {
    const uint8_t *wav;
    size_t size;
    const cue_t *mouth, *hands;
    size_t mouth_count, hand_count;
} clip_audio_t;

typedef struct {
    char id[32], word[32], syllables[40];
    clip_audio_t prompt, praise, retry, practice, lesson;
    uint32_t reps[3][2];
} quest_t;

bool net_start(void);      // false if no Wi-Fi details were flashed; the device then stays offline
bool net_connected(void);
enum { LOC_IDLE, LOC_PLAYED, LOC_STOPPED, LOC_FAILED };
void net_locator_reply(uint32_t id, unsigned phase);
// Downloads a whole quest into memory, then posts EV_QUEST_READY or EV_QUEST_FAILED with this tag.
// It overwrites net_quest(), so call it only when the current quest is finished with.
void net_load_quest(uint32_t tag);
const quest_t *net_quest(void);
// Uploads the frozen photo, calls viewfinder_release() as soon as it is sent, then posts EV_RESULT_* with this tag.
void net_validate(uint32_t tag, int attempt);
void net_abandon_photo(void);  // the child has left: stop sending, so the camera is free again at once
