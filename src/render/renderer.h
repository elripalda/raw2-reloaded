/*
 * Direct3D 11 renderer for WWE RAW 2 Recompiled.
 *
 * RAW 2 links the XDK's Direct3D 8 statically, so its frames only exist as NV2A
 * pushbuffer commands. xboxrecomp's executor decodes those and hands them to an
 * Nv2aBackend (nv2a_backend.h). This is that back end. It knows nothing about
 * guest memory: whoever drives it (the game, or tests/render) supplies texture
 * pixels through Raw2RenderConfig.
 *
 * All Nv2aBackend calls must come from one thread. The window and device are
 * created on the first call, on that thread, and messages are pumped in flip().
 */
#pragma once

#include <stdint.h>
#include "nv2a_backend.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What a draw belongs to, for per-layer sharpening. */
typedef enum {
    RAW2_LAYER_NONE, RAW2_LAYER_WRESTLERS, RAW2_LAYER_ARENA, RAW2_LAYER_HUD
} Raw2Layer;

typedef struct {
    /* Level 0 as 0xAARRGGBB, width*height entries. 0 = unsupported. */
    int      (*decode_texture)(const Nv2aTexture *tex, uint32_t *argb_out);
    /* Changes whenever the texture's source data does. Asked at most once per
     * texture per frame. NULL: textures are assumed never to change. */
    uint64_t (*hash_texture)(const Nv2aTexture *tex);
    /* The player closed the window. */
    void     (*on_close)(void);
    /* Every window message while the settings menu is closed, for the keyboard.
     * WM_KILLFOCUS also when the menu opens. May be NULL. */
    void     (*on_message)(unsigned msg, uintptr_t wparam, intptr_t lparam);
    const char *settings_path;   /* INI; created on first change */
    const char *replace_dir;     /* HD textures: <id>.png or <id>.dds */
    const char *dump_dir;        /* dumped textures: <id>.png */
    int      hidden;             /* tests: never show the window */
} Raw2RenderConfig;

void raw2_render_configure(const Raw2RenderConfig *config);
const Nv2aBackend *raw2_render_backend(void);

/* Tags the draws that follow. TODO(phase 5): the game side has to work out
 * which draws are wrestlers, arena and HUD; until it does, everything is
 * RAW2_LAYER_NONE and is never sharpened. */
void raw2_render_set_layer(Raw2Layer layer);

void raw2_render_shutdown(void);

#ifdef __cplusplus
}
#endif
