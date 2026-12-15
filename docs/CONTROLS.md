# Controls

Up to four controllers, XInput or DualSense, plus the keyboard as player 1. `src/input/raw2_input.c` replaces xboxrecomp's controller code; the game sees the result as USB gamepads.

A controller takes the lowest free port when it first appears, keeps it while plugged in, and gets it back after being unplugged unless another controller took it. With the keyboard on, player 1 is the keyboard and the first controller together, unless `keyboard_own_port=1`.

## DualSense

DualSense and DualSense Edge work over USB or Bluetooth, with rumble. Cross, Circle, Square and Triangle are A, B, X and Y; L1 is Black, R1 is White, Create is Back and Options is Start. The PS, touchpad and mute buttons do nothing unless `[controller]` uses them (`guide`, `touchpad`, `misc1`).

If a program such as DS4Windows also shows the controller as an Xbox one, it can turn up as two players. Set `dualsense=0` to use only the Xbox one.

## raw2.ini

Written beside `game_files` on the first run. Changes apply on the next start.

- `[controls]`: `keyboard`, `keyboard_own_port`, `controllers` (1 to 4), `dualsense`, `rumble` (0 to 100)
- `[keyboard]`: up to four keys per Xbox control, for example `a=Z, Space`. Mouse buttons are `mouse1` to `mouse5`, `none` means no key
- `[controller]`: which button does what, sticks and deadzones, the same for every controller

Default keys: Z X C V are A B X Y, WASD the left stick, IJKL the right stick, arrows the D-pad, Enter Start, Backspace Back, 1 and 3 the triggers, Q White, E Black, Shift and Ctrl the stick clicks.

## Test program

- `raw2_input_test` shows what each player is pressing. Triggers drive the rumble motors
- `raw2_input_test --check <dir>` runs the automatic checks with made-up controllers (also `ctest -C Release`)

## Not checked yet

The game does not boot far enough to read a controller, so none of this has been tried in it. The toolkit plugs its USB gamepads in once, so the game keeps seeing a controller that has been unplugged, with nothing pressed.

# Disc security record

The game checks for its original disc at startup and stops without it. If `game_files/SS.bin` exists (2048 bytes, from a rip of your own original disc), `src/disc_record.c` hands it to that check. Without it nothing changes. It has only been tested with made-up bytes, which the game rejects.

`RAW2_DRIVE_LOG=1` prints every device request the game makes.
