#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The preview runs small and fast. The shutter switches the sensor to its full size for one photo, then back.
// 2560x1920 is the largest size the camera driver accepts: 97% of the sensor's 2592x1944.
#define PHOTO_W 2560
#define PHOTO_H 1920

// The camera has exactly one frame buffer. While anyone holds that frame, the driver has nowhere to
// write, so camera DMA stops by itself. That is the whole "freeze" mechanism: no teardown, no copy.
bool viewfinder_start(bool mirror, bool flip, int focus);
void viewfinder_live(void);      // run the viewfinder
void viewfinder_pause(void);     // stop the viewfinder; releases nothing
// Take a full-size photo and hold it, then post EV_FROZEN. `turn` is how the screen is turned right now.
// With w > 0 a screen-sized copy is prepared as well, so showing it never makes the main task wait.
bool viewfinder_freeze(int w, int h, int turn);

// Only valid between EV_FROZEN and viewfinder_release().
typedef struct {
    const uint8_t *jpeg;
    size_t size;
    int turn;  // clockwise quarter turns that make it upright
} photo_t;
bool viewfinder_frozen(photo_t *photo);
uint16_t *viewfinder_take_picture(void);  // the screen-sized copy, or NULL; the caller frees it
void viewfinder_release(void);            // the one current holder calls this exactly once

// Setup screen only.
void viewfinder_set_flips(bool mirror, bool flip);
// Tries every lens position, keeps the sharpest, then posts EV_FOCUS_DONE with it, or a reason below.
enum { FOCUS_FIXED = -1, FOCUS_UNSTEADY = -2 };
void viewfinder_find_focus(void);
