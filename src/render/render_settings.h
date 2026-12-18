/* User settings, stored as an INI file the player can edit. */
#pragma once

enum class WindowMode { Windowed, Borderless };
enum class ScaleFilter { Smooth, Sharp, Nearest };
enum class Aspect { Original, Wide, Fill };   /* 4:3, 16:9 (stretched), whole window */

struct RenderSettings {
    WindowMode  mode = WindowMode::Windowed;
    int         width = 1280, height = 960;   /* windowed client size */
    bool        vsync = true;
    int         frame_limit = 0;              /* fps, 0 = off */
    int         internal_scale = 3;           /* 1..6 times the title's 640x480 */
    Aspect      aspect = Aspect::Original;
    ScaleFilter filter = ScaleFilter::Smooth;
    bool        show_fps = true;
    int         sharpen_wrestlers = 0;        /* 0..100 */
    int         sharpen_arena = 0;
    int         sharpen_hud = 0;
    bool        texture_dump = false;
    bool        texture_replace = true;

    void clamp();
    /* Missing files and bad values leave the defaults in place. */
    void load(const char *path);
    bool save(const char *path) const;
};
