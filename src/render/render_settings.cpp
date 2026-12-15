#include "render_settings.h"

#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static const char *const kModes[]   = {"windowed", "borderless"};
static const char *const kFilters[] = {"smooth", "sharp", "nearest"};
static const char *const kAspects[] = {"4:3", "16:9", "fill"};

static bool read(const char *path, const char *sec, const char *key, char (&buf)[64])
{
    return GetPrivateProfileStringA(sec, key, "", buf, sizeof buf, path) > 0;
}

static void read_int(const char *path, const char *sec, const char *key, int &out)
{
    char buf[64], *end;
    if (!read(path, sec, key, buf)) return;
    long v = strtol(buf, &end, 10);
    if (end != buf) out = (int)std::clamp(v, -1000000L, 1000000L);
}

static void read_bool(const char *path, const char *sec, const char *key, bool &out)
{
    int v = out ? 1 : 0;
    read_int(path, sec, key, v);
    out = v != 0;
}

template <class E, size_t N>
static void read_enum(const char *path, const char *sec, const char *key,
                      const char *const (&names)[N], E &out)
{
    char buf[64];
    if (!read(path, sec, key, buf)) return;
    for (size_t i = 0; i < N; i++)
        if (_stricmp(buf, names[i]) == 0) out = (E)i;
}

void RenderSettings::clamp()
{
    width  = std::clamp(width, 320, 16384);
    height = std::clamp(height, 240, 16384);
    frame_limit = frame_limit <= 0 ? 0 : std::clamp(frame_limit, 10, 1000);
    internal_scale = std::clamp(internal_scale, 1, 6);
    sharpen_wrestlers = std::clamp(sharpen_wrestlers, 0, 100);
    sharpen_arena     = std::clamp(sharpen_arena, 0, 100);
    sharpen_hud       = std::clamp(sharpen_hud, 0, 100);
}

void RenderSettings::load(const char *path)
{
    read_enum(path, "display", "mode", kModes, mode);
    read_int(path, "display", "width", width);
    read_int(path, "display", "height", height);
    read_bool(path, "display", "vsync", vsync);
    read_int(path, "display", "frame_limit", frame_limit);
    read_int(path, "display", "internal_scale", internal_scale);
    read_enum(path, "display", "aspect", kAspects, aspect);
    read_enum(path, "display", "filter", kFilters, filter);
    read_bool(path, "overlay", "show_fps", show_fps);
    read_int(path, "sharpening", "wrestlers", sharpen_wrestlers);
    read_int(path, "sharpening", "arena", sharpen_arena);
    read_int(path, "sharpening", "hud", sharpen_hud);
    read_bool(path, "textures", "dump", texture_dump);
    read_bool(path, "textures", "replace", texture_replace);
    clamp();
}

/* The sections other parts of the program keep in the same file. */
static std::string other_sections(const char *path)
{
    static const char *const ours[] = {"[display]", "[overlay]", "[sharpening]", "[textures]"};
    std::string out;
    char line[1024];
    bool keep = false;
    FILE *f = nullptr;
    if (fopen_s(&f, path, "rb") || !f) return out;
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '[') {
            keep = true;
            for (auto *s : ours) keep = keep && _strnicmp(line, s, strlen(s)) != 0;
            if (keep && out.size() && out.back() == '\n') out += "\r\n";
        }
        if (keep && line[0] != '\r' && line[0] != '\n') out += line;
    }
    fclose(f);
    return out;
}

bool RenderSettings::save(const char *path) const
{
    std::string others = other_sections(path);
    FILE *f = nullptr;
    if (fopen_s(&f, path, "wb") || !f) return false;
    fprintf(f,
        "; WWE RAW 2 Recompiled settings\r\n"
        "[display]\r\n"
        "; windowed or borderless (Alt+Enter switches)\r\nmode=%s\r\n"
        "width=%d\r\nheight=%d\r\nvsync=%d\r\n"
        "; frames per second, 0 = no limit\r\nframe_limit=%d\r\n"
        "; 1 to 6 times 640x480; 6 is 3840x2880\r\ninternal_scale=%d\r\n"
        "; 4:3, 16:9 (stretches the picture) or fill\r\naspect=%s\r\n"
        "; smooth, sharp or nearest\r\nfilter=%s\r\n"
        "\r\n[overlay]\r\nshow_fps=%d\r\n"
        "\r\n[sharpening]\r\n; 0 to 100\r\nwrestlers=%d\r\narena=%d\r\nhud=%d\r\n"
        "\r\n[textures]\r\ndump=%d\r\nreplace=%d\r\n",
        kModes[(int)mode], width, height, vsync, frame_limit, internal_scale,
        kAspects[(int)aspect], kFilters[(int)filter], show_fps,
        sharpen_wrestlers, sharpen_arena, sharpen_hud, texture_dump, texture_replace);
    if (!others.empty()) fprintf(f, "\r\n%s", others.c_str());
    bool ok = !ferror(f);
    return fclose(f) == 0 && ok;
}
