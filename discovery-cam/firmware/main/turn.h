// Which way up the device is being held, worked out from gravity. Pure C, PC-tested.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// How the motion chip sits on this board. An axis is 1, 2 or 3 for x, y or z; negative means reversed.
// Learned on the setup screen, never assumed, because Waveshare does not document it.
typedef struct {
    int8_t up;     // points at the top edge of the upright device; 0 = not set up yet
    int8_t right;  // points at its right edge
} mount_t;

// The axis gravity is clearly lined up with, or 0 if the device is tilted between two.
int gravity_axis(const float g[3]);
// Turn of the screen, in quarter turns: 0 upright, 1 device turned clockwise, 2 upside down, 3 anticlockwise.
// -1 when lying flat or between two sides: keep whatever is on the screen.
int gravity_turn(mount_t mount, const float g[3]);

// Ignores brief movements: a new side must hold for TURN_SETTLE_MS before it counts.
#define TURN_SETTLE_MS 500
typedef struct {
    int turn, next;
    int64_t since;
} turner_t;
int turner_update(turner_t *t, int seen, int64_t now_ms);
