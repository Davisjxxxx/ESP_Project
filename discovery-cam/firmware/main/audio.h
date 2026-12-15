#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool audio_start(void);
// Plays a WAV held in memory, replacing anything already playing. The buffer must stay valid until
// EV_AUDIO_DONE arrives with this tag or audio_stop() returns. Main task only.
bool audio_play(const uint8_t *wav, size_t size, uint32_t tag);
bool audio_chime(uint32_t tag);   // short, ramped locator tone at normal playback volume
void audio_stop(void);    // returns once the buffer is no longer in use
int audio_position_ms(void);  // what the speaker is playing right now, or -1
