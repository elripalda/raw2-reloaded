#pragma once
/* Connects the Direct3D 11 renderer to the recompiled game. Call before
 * xbox_MemoryLayoutInit: it turns on the toolkit's pushbuffer executor, which
 * reads its switches once. Returns 0 when the renderer is not selected. */
int raw2_render_install(const char *game_dir);
