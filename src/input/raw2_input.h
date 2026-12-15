#pragma once
/*
 * Controllers and keyboard for WWE RAW 2 Recompiled.
 *
 * Takes the place of xboxrecomp's xinput_device.c: raw2_input.c defines the
 * same xbox_Input* functions, so the toolkit's USB gamepads (which is what the
 * title's own driver talks to) read their state from here.
 *
 * Ports: a controller takes the lowest free port when it first appears. When it
 * comes back it gets its old port again unless someone else took it meanwhile.
 * The keyboard plays as player 1, together with the first controller, or on a
 * port of its own.
 *
 * Controllers 0 to 3 are XInput's, 4 to 7 are DualSense (dualsense.h).
 */
#include <stdint.h>
#include "xinput_xbox.h"
#include "input_map.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RAW2_CONTROLLERS 8

typedef struct {
    int keyboard;              /* the keyboard plays as player 1 */
    int keyboard_own_port;     /* controllers then start at port 2 */
    int ports;                 /* controllers the title sees plugged in, 1 to 4 */
    int dualsense;             /* read DualSense controllers directly */
    int rumble;                /* percent, 0 to 100 */
    InputBindings keys;
    InputPadMap   pad;         /* buttons, sticks and deadzones, for every controller */
} Raw2InputSettings;

void raw2_input_defaults(Raw2InputSettings *s);
/* [controls], [keyboard] and [controller] of raw2.ini. Missing or bad entries
 * keep what *s holds. */
void raw2_input_load(Raw2InputSettings *s, const char *ini);
/* Adds whichever of those sections the file does not have yet. */
int  raw2_input_write_missing(const Raw2InputSettings *s, const char *ini);

void raw2_input_configure(const Raw2InputSettings *s);

/* Where controllers come from: XInput and DualSense unless a test says otherwise. Both
 * return 0 on success. clock_ms counts milliseconds. NULL restores the real ones. */
typedef struct {
    int      (*get)(int index, InputRaw *out);
    int      (*set)(int index, uint16_t left, uint16_t right);
    uint64_t (*clock_ms)(void);
} Raw2PadSource;
void raw2_input_set_source(const Raw2PadSource *source);

/* Hand over every message of the game's window, for the keyboard. */
void raw2_input_window_message(unsigned msg, uintptr_t wparam, intptr_t lparam);

/* The controller (0 to 7) on a port, or -1, and what to call it. */
int  raw2_input_controller_on_port(int port);
const char *raw2_input_controller_name(int controller, char *buf, int size);

/* Before the title starts: reads raw2.ini and plugs the pads in. */
void raw2_input_install(const char *game_dir);
void raw2_input_stop_rumble(void);
void raw2_input_shutdown(void);          /* before the process ends */

#ifdef __cplusplus
}
#endif
