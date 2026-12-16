// Parsers for data that arrives from the network or the SD card. Pure C, bounds-checked, PC-tested.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const uint8_t *pcm;
    size_t bytes;
    uint32_t rate;
    uint8_t channels;
} wav_t;
bool wav_parse(const uint8_t *data, size_t len, wav_t *out);  // 16-bit PCM only

// "0X 120A 340C" or "0- 120sh 340open". Values longer than 7 characters are rejected.
#define CUE_MAX 96
typedef struct {
    uint32_t ms;
    char value[8];
} cue_t;
size_t cues_parse(const char *text, cue_t *out, size_t max);
// Index of the cue active at `ms`, or -1 before the first one.
int cues_at(const cue_t *cues, size_t count, uint32_t ms);

bool jpeg_size(const uint8_t *data, size_t len, int *w, int *h);  // false if not baseline
bool png_size(const uint8_t *data, size_t len, uint32_t *w, uint32_t *h);
// The camera's photos are never re-compressed, so "this way up" travels in a tag that every photo program reads.
// Write these bytes in place of the JPEG's first two. `turn` is clockwise quarter turns.
#define TURN_TAG_BYTES 38
void jpeg_turn_tag(int turn, uint8_t out[TURN_TAG_BYTES]);
// Length of the first complete JPEG in an MJPEG stream, or 0 if more data is needed.
// *resume remembers how far the search got, so each byte is examined once.
size_t mjpeg_frame(const uint8_t *data, size_t len, size_t *resume);

// "2_All done.png" -> "All done"
void label_from_filename(const char *name, char *out, size_t size);
