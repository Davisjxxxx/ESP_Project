// The motion chip: gravity decides which way up the screen is, the gyroscope says how shaky the hands are.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "turn.h"

bool motion_start(void);              // false if the chip does not answer; everything else still works
void motion_set_mount(mount_t mount);
int motion_turn(void);                // quarter turns, see turn.h
void motion_gravity(float g[3]);
float motion_shake(void);             // fastest turning, degrees per second, since the last call
uint32_t motion_still_ms(void);       // since the device was last picked up or moved
