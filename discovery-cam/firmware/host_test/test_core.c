// Runs on a PC: the state machine and every parser that touches outside data.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fsm.h"
#include "media.h"

static void test_fsm(void)
{
    // Talking is reachable from everywhere, whatever is going on.
    for (int s = 0; s < STATE_COUNT; s++)
        for (int q = 0; q < 2; q++) assert(fsm_next(s, EV_TAB_TALK, q) == AAC_PICTURE_BOOK);

    // At home: snap, upload, learn, next.
    state_t s = fsm_next(AAC_PICTURE_BOOK, EV_TAB_CAMERA, true);
    assert(s == CAMERA_VIEWFINDER);
    assert(fsm_next(s, EV_SHUTTER, true) == CAMERA_VIEWFINDER);  // waits for the frame, not the press
    s = fsm_next(s, EV_FROZEN, true);
    assert(s == FREEZE_AND_UPLOAD_WIFI);
    assert(fsm_next(s, EV_RESULT_RETRY, true) == CAMERA_VIEWFINDER);
    assert(fsm_next(s, EV_RESULT_PRACTICE, true) == TEACHER_3X_PLAYBACK);
    assert(fsm_next(s, EV_RESULT_PRACTICE, false) == TEACHER_3X_PLAYBACK);  // Wi-Fi lost mid-upload
    s = fsm_next(s, EV_RESULT_FOUND, true);
    assert(s == TEACHER_3X_PLAYBACK);
    assert(fsm_next(s, EV_REPLAY, true) == TEACHER_3X_PLAYBACK);
    assert(fsm_next(s, EV_NEXT, true) == CAMERA_VIEWFINDER);

    // Away from home: snap, show, back.
    s = fsm_next(CAMERA_VIEWFINDER, EV_FROZEN, false);
    assert(s == SNAP_TO_SHOW_OFFLINE);
    assert(fsm_next(s, EV_WANT, false) == SNAP_TO_SHOW_OFFLINE);
    assert(fsm_next(s, EV_BACK, false) == CAMERA_VIEWFINDER);

    // Late results from background tasks never yank the child out of the picture book.
    for (int e = EV_FROZEN; e < EVENT_COUNT; e++)
        for (int q = 0; q < 2; q++) assert(fsm_next(AAC_PICTURE_BOOK, e, q) == AAC_PICTURE_BOOK);

    // Button mashing: no event can produce an invalid state.
    srand(1);
    s = AAC_PICTURE_BOOK;
    for (int i = 0; i < 1000000; i++) { s = fsm_next(s, rand() % EVENT_COUNT, rand() & 1); assert(s < STATE_COUNT); }
}

static void test_wav(void)
{
    uint8_t w[60] = "RIFF....WAVEfmt ";
    w[16] = 16; w[20] = 1; w[22] = 1; w[24] = 0x80; w[25] = 0x3E; w[34] = 16;  // 16 kHz mono
    memcpy(w + 36, "data", 4);
    w[40] = 16;
    wav_t out;
    assert(wav_parse(w, 60, &out) && out.rate == 16000 && out.channels == 1 && out.bytes == 16 && out.pcm == w + 44);
    assert(wav_parse(w, 50, &out) && out.bytes == 6);  // file cut short
    w[40] = 0xFF; w[41] = 0xFF; w[42] = 0xFF; w[43] = 0xFF;
    assert(wav_parse(w, 60, &out) && out.bytes == 16);  // bogus length is clamped
    w[34] = 24;
    assert(!wav_parse(w, 60, &out));
    assert(!wav_parse(w, 20, &out));
    w[34] = 16; w[16] = 0xF0; w[17] = 0xFF; w[18] = 0xFF; w[19] = 0xFF;
    assert(!wav_parse(w, 60, &out));  // chunk size overflow
}

static void test_cues(void)
{
    cue_t c[CUE_MAX];
    assert(cues_parse("0X 231A 319C 1875X", c, CUE_MAX) == 4 && c[1].ms == 231 && !strcmp(c[1].value, "A"));
    assert(cues_at(c, 4, 0) == 0 && cues_at(c, 4, 230) == 0 && cues_at(c, 4, 231) == 1 && cues_at(c, 4, 99999) == 3);
    assert(cues_parse("0- 235sh 468round", c, CUE_MAX) == 3 && !strcmp(c[2].value, "round"));
    assert(cues_parse("", c, CUE_MAX) == 0 && cues_at(c, 0, 5) == -1);
    assert(cues_parse("0X 10toolongvalue", c, CUE_MAX) == 1);
    assert(cues_parse("5A 5B", c, CUE_MAX) == 1);      // time must move forward
    assert(cues_parse("0X 1A 2B", c, 2) == 2);         // respects the limit
    assert(cues_parse("garbage", c, CUE_MAX) == 0);
}

static void test_images(void)
{
    const uint8_t jpg[] = {0xFF, 0xD8, 0xFF, 0xE0, 0, 4, 1, 2, 0xFF, 0xC0, 0, 17, 8, 1, 0xE0, 2, 0x80, 3, 1, 0, 0, 0};
    int w = 0, h = 0;
    assert(jpeg_size(jpg, sizeof jpg, &w, &h) && w == 640 && h == 480);
    uint8_t bad[sizeof jpg];
    memcpy(bad, jpg, sizeof jpg);
    bad[9] = 0xC2;
    assert(!jpeg_size(bad, sizeof bad, &w, &h));  // progressive
    bad[4] = 0xFF; bad[5] = 0xFF;
    assert(!jpeg_size(bad, sizeof bad, &w, &h));  // segment runs past the end
    for (size_t n = 0; n < sizeof jpg; n++) jpeg_size(jpg, n, &w, &h);

    uint8_t png[33] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 0, 152, 0, 0, 0, 104};
    uint32_t pw, ph;
    assert(png_size(png, 33, &pw, &ph) && pw == 152 && ph == 104);
    assert(!png_size(png, 32, &pw, &ph));
}

static void test_mjpeg(void)
{
    const uint8_t two[] = {0xFF, 0xD8, 9, 0xFF, 0, 0xFF, 0xD9, 0xFF, 0xD8, 7, 0xFF, 0xD9};
    size_t resume = 0;
    for (size_t n = 1; n < 7; n++) assert(mjpeg_frame(two, n, &resume) == 0);  // arrives a byte at a time
    assert(mjpeg_frame(two, 7, &resume) == 7 && resume == 0);
    assert(mjpeg_frame(two + 7, 5, &resume) == 5);
    assert(mjpeg_frame(two, 0, &resume) == 0);
}

static void test_labels(void)
{
    char out[12];
    label_from_filename("2_All done.png", out, sizeof out); assert(!strcmp(out, "All done"));
    label_from_filename("All_done.wav", out, sizeof out);   assert(!strcmp(out, "All done"));
    label_from_filename("7up.png", out, sizeof out);        assert(!strcmp(out, "7up"));
    label_from_filename("1_Grandma and Grandpa.png", out, sizeof out); assert(!strcmp(out, "Grandma and"));
    label_from_filename("", out, sizeof out);               assert(!strcmp(out, ""));
}

int main(void)
{
    test_fsm(); test_wav(); test_cues(); test_images(); test_mjpeg(); test_labels();
    puts("core tests passed");
}
