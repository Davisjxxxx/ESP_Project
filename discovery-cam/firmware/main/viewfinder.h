#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The camera has exactly one frame buffer. While anyone holds that frame, the driver has nowhere to
// write, so camera DMA stops by itself. That is the whole "freeze" mechanism: no teardown, no copy.
bool viewfinder_start(void);
void viewfinder_live(void);      // run the viewfinder
void viewfinder_pause(void);     // stop the viewfinder; releases nothing
void viewfinder_freeze(void);    // hold the next frame, then post EV_FROZEN
// Only valid between EV_FROZEN and viewfinder_release().
bool viewfinder_frozen(const uint8_t **jpeg, size_t *size);
void viewfinder_release(void);   // the one current holder calls this exactly once
