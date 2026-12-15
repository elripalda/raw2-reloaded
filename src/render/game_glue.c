#include "game_glue.h"
#include "renderer.h"
#include "input/raw2_input.h"

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "d3d/d3d8_swizzle.h"
#include "xbox_memory_layout.h"

/* Hash the texture's guest bytes, so the renderer only decodes it again when
 * the title has changed them. */
static uint64_t hash_texture(const Nv2aTexture *t)
{
    uint32_t block = d3d8_format_dxt_block_bytes(t->color);
    uint64_t size = block ? (uint64_t)((t->width + 3) / 4) * ((t->height + 3) / 4) * block
                  : d3d8_format_is_swizzled(t->color) ? (uint64_t)t->width * t->height
                  : (uint64_t)t->pitch * t->height;
    uint32_t phys = t->offset & 0x7FFFFFFF;          /* RAM, or the contiguous window */
    uint64_t h = 14695981039346656037ull, word, i;
    const uint8_t *p;

    if (t->offset < 0x10000 || (uint64_t)phys + size > 64u * 1024 * 1024)
        return 0;
    p = (const uint8_t *)(xbox_GetMemoryOffset() + (uintptr_t)t->offset);
    for (i = 0; i + 8 <= size; i += 8) {
        memcpy(&word, p + i, 8);
        h = (h ^ word) * 1099511628211ull;
        h ^= h >> 32;
    }
    return h;
}

static void on_close(void) { raw2_input_stop_rumble(); ExitProcess(0); }

int raw2_render_install(const char *game_dir)
{
    static char ini[MAX_PATH], hd[MAX_PATH], dump[MAX_PATH];
    const char *want = getenv("RAW2_RENDERER");
    Raw2RenderConfig cfg = {0};

    /* TODO(phase 2): make this the default once the title boots and its frames
     * have been checked against the toolkit's software rasteriser. */
    if (!want || _stricmp(want, "d3d11") != 0)
        return 0;
    snprintf(ini, sizeof ini, "%s\\..\\raw2.ini", game_dir);
    snprintf(hd, sizeof hd, "%s\\..\\mods\\textures", game_dir);
    snprintf(dump, sizeof dump, "%s\\..\\dump\\textures", game_dir);
    cfg.decode_texture = nv2a_backend_decode_texture;
    cfg.hash_texture = hash_texture;
    cfg.on_close = on_close;
    cfg.on_message = raw2_input_window_message;
    cfg.settings_path = ini;
    cfg.replace_dir = hd;
    cfg.dump_dir = dump;
    raw2_render_configure(&cfg);

    _putenv_s("RECOMP_PB_EXEC", "1");            /* decode the title's pushbuffer */
    _putenv_s("RECOMP_STRIP_ALT_WINDING", "1");  /* strips wind one way, so culling works */
    nv2a_backend_register(raw2_render_backend());
    fprintf(stderr, "[RENDER] Direct3D 11 renderer selected\n");
    return 1;
}
