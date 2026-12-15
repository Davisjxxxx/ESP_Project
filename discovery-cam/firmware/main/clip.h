// Teacher videos: /sdcard/clips/<word>.mjpeg + .wav, with optional <word>.reps. Made by tools/make_clips.sh.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Loads the sound and finds the video. False if there is no usable clip for this word.
bool clip_open(const char *word_id, const uint8_t **wav, size_t *size, uint32_t reps[3][2]);
void clip_start(void);  // call straight after audio_play(); follows the audio clock and drops late frames
void clip_stop(void);   // returns once the player is idle
