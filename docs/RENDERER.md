# Direct3D 11 renderer

RAW 2 links the XDK's Direct3D 8 statically, so its frames only exist as NV2A pushbuffer commands. xboxrecomp's pushbuffer executor decodes those and hands them to an `Nv2aBackend`. `src/render` is that back end.

| File | Does |
|---|---|
| `renderer.h` | Public interface |
| `scene.cpp` | NV2A state, clears and triangles into render targets 1 to 6 times the title's size |
| `textures.cpp` | Texture cache, dump, PNG/DDS replacement |
| `present.cpp` | Window, swap chain, sharpening, scaling, overlay, frame limit |
| `render_settings.cpp` | `raw2.ini` |
| `game_glue.c` | Connects it to the game. Off unless the environment variable `RAW2_RENDERER=d3d11` is set |

Keys: F1 opens the settings, Alt+Enter switches between a window and borderless fullscreen.

## Test program

- `raw2_render_test` opens a demo scene
- `raw2_render_test --check <dir>` runs the automatic checks (also `ctest -C Release`)
- `raw2_render_test --shots <dir>` writes screenshots

`RAW2_RENDER_DEBUG=1` prints Direct3D debug messages, `RAW2_RENDER_WARP=1` uses the software device.

## Not done yet

- Nothing has been drawn from the real game: it does not boot far enough.
- Nothing tells the renderer which draws are wrestlers, arena or HUD, so the sharpening sliders have no effect in the game until it calls `raw2_render_set_layer`.
- The executor passes on texture stage 0 and the vertex colour only. Multi-texture and register-combiner effects need `Nv2aBatch` extended.
- The depth format is assumed to be 24-bit, and constant-alpha blending uses the constant's colour.
- 16:9 stretches the picture. Real widescreen needs the game's camera and HUD changed.
- Rendered pictures are not copied back to guest memory, for a title that reads its frame buffer.
- A lost device (driver update, GPU reset) is reported, not recovered.
