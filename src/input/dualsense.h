#pragma once
/*
 * DualSense and DualSense Edge controllers, over USB or Bluetooth, through SDL.
 * XInput does not see them.
 *
 * One thread owns SDL, because SDL only notices controllers coming and going on
 * the thread that started it. The functions below copy what it last read and
 * can be called from any thread.
 */
#include <stdint.h>
#include "input_map.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DUALSENSE_MAX 4

void dualsense_start(void);              /* does nothing when already running */
void dualsense_stop(void);               /* stops the motors too */

/* Both return 0 on success, 1 when no controller is in that slot. */
int  dualsense_get(int slot, InputRaw *out);
int  dualsense_set(int slot, uint16_t left, uint16_t right);

#ifdef __cplusplus
}
#endif
