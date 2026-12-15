/*
 * Drives the renderer the way the NV2A executor will, with made-up scenes.
 *
 *   raw2_render_test --check           automatic checks, no visible window
 *   raw2_render_test --shots <dir>     checks nothing, writes screenshots
 *   raw2_render_test [--frames N]      opens the demo scene (F1 settings, Alt+Enter)
 */
#include "render_internal.h"

#include <mmsystem.h>   /* MAKEFOURCC */

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>

static int s_failed, s_run;
static bool s_quit;

static void check(bool ok, const char *what)
{
    s_run++;
    if (!ok) s_failed++;
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
}

/* ---- stand-in for guest memory: textures named by address --------------- */

enum { TEX_CHECK = 0x1000, TEX_FINE = 0x2000, TEX_SOLID = 0x3000, TEX_ALPHA = 0x4000 };
static uint32_t s_solid = 0xFF3366CC;

static int decode(const Nv2aTexture *t, uint32_t *out)
{
    for (uint32_t y = 0; y < t->height; y++)
        for (uint32_t x = 0; x < t->width; x++) {
            uint32_t &p = out[y * t->width + x];
            switch (t->offset) {
            case TEX_CHECK: p = ((x >> 3) ^ (y >> 3)) & 1 ? 0xFFB8B8C0 : 0xFF505868; break;
            case TEX_FINE:  p = ((x >> 1) + (y >> 1)) & 1 ? 0xFF8C8C8C : 0xFF707070; break;
            case TEX_SOLID: p = s_solid; break;
            case TEX_ALPHA: p = x < t->width / 2 ? 0x20FFFFFF : 0xE0FFFFFF; break;
            default: return 0;
            }
        }
    return 1;
}
static uint64_t hash(const Nv2aTexture *t) { return t->offset == TEX_SOLID ? s_solid : 1; }

static Nv2aTexture tex(uint32_t id, uint32_t size = 64, uint32_t filter = 0x02020000)
{
    Nv2aTexture t{};
    t.offset = id; t.width = t.height = size; t.addr_u = t.addr_v = 1; t.levels = 1; t.filter = filter;
    return t;
}

/* ---- drawing helpers ----------------------------------------------------- */

static const Nv2aBackend *be;
static const uint32_t FB = 0x80100000, ZB = 0x80400000;

static Nv2aSurface surf(uint32_t va = FB, uint32_t w = 640, uint32_t h = 480, uint32_t aa = 1)
{
    return {va, w * aa, h, w * aa * 4, 4, aa, 1};
}
static Nv2aRenderState state()
{
    Nv2aRenderState s{};
    s.color_mask = 0x01010101; s.depth_func = 0x203; s.zeta_va = ZB; s.depth_max = 16777215;
    s.stencil_func = 0x207; s.stencil_func_mask = s.stencil_write_mask = 0xFF;
    s.stencil_fail = s.stencil_zfail = s.stencil_zpass = 0x1E00;
    s.blend_src = 1; s.blend_eq = 0x8006;
    return s;
}
static void clear(uint32_t argb, const Nv2aSurface &s = surf(), uint32_t flags = 0xF3)
{
    Nv2aRenderState r = state();
    be->clear(&s, &r, flags, argb, 0xFFFFFF00);
}
static void tris(const std::vector<Nv2aVertex> &v, const Nv2aRenderState &r, const Nv2aTexture *t = nullptr,
                 const Nv2aSurface &s = surf())
{
    Nv2aBatch b = {v.data(), (uint32_t)v.size(), t, &r};
    be->draw(&s, &b);
}
/* Clockwise on screen. */
static void rect(float x0, float y0, float x1, float y1, float z, uint32_t c, const Nv2aRenderState &r = state(),
                 const Nv2aTexture *t = nullptr, float uv = 64, const Nv2aSurface &s = surf())
{
    tris({{x0, y0, z, 1, c, 0, 0}, {x1, y0, z, 1, c, uv, 0}, {x0, y1, z, 1, c, 0, uv},
          {x1, y0, z, 1, c, uv, 0}, {x1, y1, z, 1, c, uv, uv}, {x0, y1, z, 1, c, 0, uv}}, r, t, s);
}
static Image frame(const std::function<void()> &draw)
{
    Image img;
    draw();
    present_request_capture(&img);
    be->flip();
    return img;
}
static uint32_t px(const Image &i, double x, double y)     /* in 640x480 units */
{
    if (i.argb.empty()) return 0xDEADBEEF;
    uint32_t X = std::min((uint32_t)(x / 640 * i.width), i.width - 1), Y = std::min((uint32_t)(y / 480 * i.height), i.height - 1);
    return i.argb[(size_t)Y * i.width + X] & 0xFFFFFF;
}
static bool near_(uint32_t a, uint32_t b, int tol = 2)
{
    for (int s = 0; s < 24; s += 8)
        if (abs((int)((a >> s) & 255) - (int)((b >> s) & 255)) > tol) return false;
    return true;
}
static double now_s() { LARGE_INTEGER t, f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f); return (double)t.QuadPart / f.QuadPart; }

/* ---- demo scene ----------------------------------------------------------- */

static void poly3d(const float (&p)[4][3], const float (&uv)[4][2], uint32_t c, const Nv2aTexture &t)
{
    Nv2aVertex v[4];
    for (int i = 0; i < 4; i++) {
        float w = p[i][2];                                  /* camera at the origin, looking along +z */
        v[i] = {320 + p[i][0] / w * 480, 240 - p[i][1] / w * 480,
                (1000.0f / 999) * (1 - 1 / w) * 16777215, 1 / w, c, uv[i][0], uv[i][1]};
    }
    Nv2aRenderState r = state();
    r.depth_test_enable = r.depth_write = 1;
    tris({v[0], v[1], v[2], v[1], v[3], v[2]}, r, &t);
}

static void box(float x, float y, float z, float w, float h, float d, float a, uint32_t rgb)
{
    Nv2aTexture t = tex(TEX_FINE);
    float c = cosf(a), s = sinf(a), k[4][2] = {{-w, -d}, {w, -d}, {w, d}, {-w, d}};
    const float shade[4] = {1.0f, 0.75f, 0.55f, 0.85f};
    for (int i = 0; i < 4; i++) {
        float *A = k[i], *B = k[(i + 1) % 4];
        float p[4][3] = {{x + A[0] * c - A[1] * s, y + h, z + A[0] * s + A[1] * c}, {x + B[0] * c - B[1] * s, y + h, z + B[0] * s + B[1] * c},
                         {x + A[0] * c - A[1] * s, y - h, z + A[0] * s + A[1] * c}, {x + B[0] * c - B[1] * s, y - h, z + B[0] * s + B[1] * c}};
        float uv[4][2] = {{0, 0}, {64, 0}, {0, 64}, {64, 64}};
        uint32_t col = 0xFF000000;
        for (int b = 0; b < 24; b += 8) col |= (uint32_t)(((rgb >> b) & 255) * shade[i]) << b;
        poly3d(p, uv, col, t);
    }
}

static void demo(double time)
{
    clear(0xFF10131C);
    raw2_render_set_layer(RAW2_LAYER_ARENA);
    Nv2aTexture ck = tex(TEX_CHECK, 64);
    float f[4][3] = {{-9, -1.5f, 16}, {9, -1.5f, 16}, {-9, -1.5f, 2}, {9, -1.5f, 2}}, fu[4][2] = {{0, 0}, {512, 0}, {0, 512}, {512, 512}};
    poly3d(f, fu, 0xFFFFFFFF, ck);
    float wl[4][3] = {{-9, 5, 16}, {9, 5, 16}, {-9, -1.5f, 16}, {9, -1.5f, 16}};
    poly3d(wl, fu, 0xFF6070A0, ck);
    raw2_render_set_layer(RAW2_LAYER_WRESTLERS);
    float a = (float)time;
    for (int i = 0; i < 2; i++) {
        float x = i ? 1.3f : -1.3f;
        uint32_t c = i ? 0xE0A030 : 0x40C070;
        box(x, 0.2f, 6, 0.5f, 0.75f, 0.3f, a * (i ? -1 : 1), c);
        box(x, 1.3f, 6, 0.25f, 0.28f, 0.25f, a * (i ? -1 : 1), 0xE8C8A8);
        box(x, -1.0f, 6, 0.35f, 0.5f, 0.25f, a * (i ? -1 : 1), 0x5060C0);
    }
    raw2_render_set_layer(RAW2_LAYER_HUD);
    Nv2aRenderState r = state();
    r.blend_enable = 1; r.blend_src = 0x302; r.blend_dst = 0x303;
    for (int i = 0; i < 2; i++) {
        float x = i ? 370.0f : 30.0f, v = 0.5f + 0.45f * sinf(a * 0.7f + i);
        rect(x, 430, x + 240, 456, 0, 0xA0000000, r);
        rect(x + 4, 434, x + 4 + 232 * v, 452, 0, i ? 0xFFE0A030 : 0xFF40C070, r);
    }
    raw2_render_set_layer(RAW2_LAYER_NONE);
}

/* ---- checks ---------------------------------------------------------------- */

static void defaults()
{
    g_r.settings = RenderSettings();
    g_r.settings.width = 640; g_r.settings.height = 480;
    g_r.settings.aspect = Aspect::Fill;
    g_r.settings.vsync = false;
    g_r.settings.show_fps = false;
    g_r.settings.internal_scale = 1;
}

static void run_checks(const std::string &dir)
{
    RenderSettings &set = g_r.settings;
    Image i;

    frame([] { clear(0xFF204060); });
    check(g_r.dev && !g_r.failed, "renderer starts");
    if (!g_r.dev) return;
    defaults();
    auto resize = [&](int w, int h) {
        RECT r = {0, 0, w, h};
        AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, GetDpiForWindow(g_r.hwnd));
        SetWindowPos(g_r.hwnd, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
    };
    resize(640, 480);
    i = frame([] { clear(0xFF204060); });
    check(i.width == 640 && i.height == 480, "window resize reaches the swap chain");
    check(near_(px(i, 5, 5), 0x204060, 0) && near_(px(i, 635, 475), 0x204060, 0), "clear fills the picture");

    for (int s : {1, 3, 6}) {
        set.internal_scale = s;
        char m[96];
        i = frame([&] {
            clear(0xFF000000);
            rect(100, 100, 200, 200, 0, 0xFFFF0000);
            Surface *t = scene_finished();
            snprintf(m, sizeof m, "render scale %dx draws into %ux%u, shapes in place", s, t ? t->tw : 0, t ? t->th : 0);
            if (!t || t->tw != 640u * s || t->th != 480u * s) m[0] = '!';
        });
        check(m[0] != '!' && px(i, 101, 101) == 0xFF0000 && px(i, 198, 198) == 0xFF0000 && px(i, 98, 150) == 0 && px(i, 202, 150) == 0, m);
    }
    set.internal_scale = 2;

    i = frame([] {
        Nv2aRenderState r = state();
        clear(0xFF000000);
        r.depth_test_enable = r.depth_write = 1;
        rect(100, 100, 300, 300, 1000, 0xFF00FF00, r);
        rect(200, 200, 400, 400, 2000, 0xFFFF0000, r);
    });
    check(px(i, 250, 250) == 0x00FF00 && px(i, 350, 350) == 0xFF0000, "depth test keeps the nearer shape");

    i = frame([] {
        Nv2aRenderState r = state();
        clear(0xFF000000);
        r.depth_min = 500; r.depth_max = 1500;
        rect(0, 0, 320, 480, 1000, 0xFF00FF00, r);
        rect(320, 0, 640, 480, 2000, 0xFFFF0000, r);
    });
    check(px(i, 100, 100) == 0x00FF00 && px(i, 500, 100) == 0, "depth range clips");

    i = frame([] {
        Nv2aRenderState r = state();
        clear(0xFF0000FF);
        r.blend_enable = 1; r.blend_src = 0x302; r.blend_dst = 0x303;
        rect(0, 0, 320, 480, 0, 0x80FF0000, r);
        r.blend_src = r.blend_dst = 1;
        rect(320, 0, 640, 480, 0, 0xFF003000, r);
    });
    check(near_(px(i, 100, 100), 0x80007F) && near_(px(i, 500, 100), 0x0030FF), "alpha and additive blending");

    i = frame([] {
        Nv2aRenderState r = state();
        Nv2aTexture t = tex(TEX_ALPHA, 64, 0x01010000);
        clear(0xFF000000);
        r.alpha_test_enable = 1; r.alpha_func = 0x204; r.alpha_ref = 0x80;
        rect(0, 0, 640, 480, 0, 0xFFFFFFFF, r, &t);
    });
    check(px(i, 100, 100) == 0 && px(i, 500, 100) == 0xFFFFFF, "alpha test");

    i = frame([] {
        Nv2aRenderState r = state();
        clear(0xFF000000);
        r.stencil_enable = 1; r.stencil_ref = 1; r.stencil_zpass = 0x1E01; r.color_mask = 0;
        rect(100, 100, 200, 200, 0, 0xFFFFFFFF, r);
        r.stencil_func = 0x202; r.stencil_zpass = 0x1E00; r.color_mask = 0x01010101;
        rect(0, 0, 640, 480, 0, 0xFFFFFF00, r);
    });
    check(px(i, 150, 150) == 0xFFFF00 && px(i, 300, 300) == 0, "stencil confines a pass to marked pixels");

    i = frame([] {
        Nv2aRenderState r = state();
        clear(0xFF000000);
        r.color_mask = 0x00010000;
        rect(0, 0, 640, 480, 0, 0xFFFFFFFF, r);
    });
    check(px(i, 300, 300) == 0xFF0000, "colour write mask");

    i = frame([] {
        Nv2aRenderState r = state();
        clear(0xFF000000);
        r.cull_enable = 1; r.cull_face = 0x405; r.front_face = 0x900;
        rect(0, 0, 320, 480, 0, 0xFF00FF00, r);            /* clockwise: kept */
        r.front_face = 0x901;
        rect(320, 0, 640, 480, 0, 0xFFFF0000, r);          /* dropped */
    });
    check(px(i, 100, 100) == 0x00FF00 && px(i, 500, 100) == 0, "back-face culling");

    i = frame([] {
        Nv2aTexture t = tex(TEX_CHECK, 64, 0x01010000);
        clear(0xFF000000);
        rect(0, 0, 64, 64, 0, 0xFFFFFFFF, state(), &t);
    });
    check(px(i, 4, 4) == 0x505868 && px(i, 12, 4) == 0xB8B8C0 && px(i, 12, 12) == 0x505868, "textures land texel for texel");

    i = frame([] {                                         /* far half of a receding quad */
        Nv2aTexture t = tex(TEX_ALPHA, 64, 0x01010000);
        Nv2aRenderState r = state();
        clear(0xFF000000);
        r.alpha_test_enable = 1; r.alpha_func = 0x204; r.alpha_ref = 0x80;
        Nv2aVertex a = {0, 0, 0, 1, ~0u, 0, 0}, b = {640, 0, 0, 0.25f, ~0u, 64, 0}, c = {0, 480, 0, 1, ~0u, 0, 64}, d = {640, 480, 0, 0.25f, ~0u, 64, 64};
        tris({a, b, c, b, d, c}, r, &t);
    });
    check(px(i, 500, 100) == 0 && px(i, 530, 100) == 0xFFFFFF, "texture coordinates are perspective correct");

    i = frame([] {                                         /* render to texture, then use it */
        Nv2aSurface rt = surf(0x80700000, 128, 128);
        Nv2aRenderState r = state();
        Nv2aTexture t = tex(0x80700000, 128, 0x01010000);
        r.zeta_va = 0;
        clear(0xFF000000, rt);
        rect(0, 0, 64, 128, 0, 0xFFFF00FF, r, nullptr, 0, rt);
        clear(0xFF000000);
        rect(0, 0, 640, 480, 0, 0xFFFFFFFF, state(), &t, 128);
    });
    check(px(i, 100, 100) == 0xFF00FF && px(i, 500, 100) == 0, "render to texture");

    i = frame([] {
        Nv2aSurface a = surf(0x80800000, 640, 480, 2);
        clear(0xFF000000, a);
        rect(200, 100, 400, 200, 0, 0xFFFFFFFF, state(), nullptr, 0, a);
    });
    check(px(i, 150, 150) == 0xFFFFFF && px(i, 220, 150) == 0, "anti-aliased (double width) surface");

    i = frame([] { clear(0xFF00FF00); rect(0, 0, 10, 10, 0, 0xFFFFFFFF); clear(0xFFFF0000, surf(0x80900000)); });
    check(px(i, 300, 300) == 0x00FF00, "clearing the next buffer early does not show it");

    /* --- scaling filters: a hard edge in a 160x120 picture, enlarged ten times */
    set.internal_scale = 1;
    resize(1600, 1200);
    auto edge = [] {
        Nv2aSurface pic = surf(0x80A00000, 160, 120);
        clear(0xFF000000, pic);
        rect(80, 0, 160, 120, 0, 0xFFFFFFFF, state(), nullptr, 0, pic);
    };
    auto greys = [](const Image &m) { int n = 0; for (uint32_t x = 0; x < m.width; x++) { uint32_t g = m.argb[m.width * 10 + x] & 255; n += g > 4 && g < 251; } return n; };
    i = frame(edge);
    set.filter = ScaleFilter::Nearest; int g_near = greys(frame(edge));
    set.filter = ScaleFilter::Sharp;   int g_sharp = greys(frame(edge));
    set.filter = ScaleFilter::Smooth;  int g_smooth = greys(frame(edge));
    printf("      blended pixels across an edge at 10x: nearest %d, sharp %d, smooth %d\n", g_near, g_sharp, g_smooth);
    check(i.width == 1600 && g_near == 0 && g_sharp <= 2 && g_smooth >= 8, "nearest, sharp and smooth scaling differ as they should");

    resize(1280, 480);
    set.aspect = Aspect::Original;
    i = frame([] { clear(0xFFFFFFFF); });
    check(px(i, 10, 240) == 0 && px(i, 630, 240) == 0 && px(i, 320, 240) == 0xFFFFFF, "4:3 picture is centred with black bars");
    set.aspect = Aspect::Fill;
    i = frame([] { clear(0xFFFFFFFF); });
    check(px(i, 2, 240) == 0xFFFFFF, "fill covers the window");
    resize(640, 480);

    /* --- sharpening per layer */
    auto detail = [] {
        Nv2aTexture t = tex(TEX_FINE, 64, 0x01010000);
        clear(0xFF000000);
        raw2_render_set_layer(RAW2_LAYER_ARENA);
        rect(0, 0, 320, 480, 0, 0xFFFFFFFF, state(), &t, 320);
        raw2_render_set_layer(RAW2_LAYER_WRESTLERS);
        rect(320, 0, 640, 480, 0, 0xFFFFFFFF, state(), &t, 320);
        raw2_render_set_layer(RAW2_LAYER_NONE);
    };
    auto contrast = [](const Image &m, uint32_t x0) { int lo = 255, hi = 0; for (uint32_t x = x0; x < x0 + 64; x++) { int g = m.argb[m.width * 200 + x] & 255; lo = std::min(lo, g); hi = std::max(hi, g); } return hi - lo; };
    Image off = frame(detail);
    set.sharpen_wrestlers = 100;
    Image on = frame(detail);
    set.sharpen_wrestlers = 0;
    printf("      contrast off: arena %d, wrestlers %d; wrestlers at 100%%: arena %d, wrestlers %d\n",
           contrast(off, 100), contrast(off, 420), contrast(on, 100), contrast(on, 420));
    check(contrast(on, 420) > contrast(off, 420) && contrast(on, 100) == contrast(off, 100), "sharpening changes only its own layer");

    /* --- texture dump and replacement */
    Nv2aTexture so = tex(TEX_SOLID, 32);
    auto solid = [&] { clear(0xFF000000); rect(0, 0, 640, 480, 0, 0xFFFFFFFF, state(), &so, 32); };
    i = frame(solid);
    check(px(i, 300, 300) == 0x3366CC, "texture before replacement");
    s_solid = 0xFF112233;
    i = frame(solid);
    check(px(i, 300, 300) == 0x112233, "a texture changed by the game is picked up");
    set.texture_dump = true;
    frame(solid);
    set.texture_dump = false;
    WIN32_FIND_DATAA fd;
    HANDLE fh = FindFirstFileA((dir + "\\dump\\32x32_*.png").c_str(), &fd);
    bool dumped = fh != INVALID_HANDLE_VALUE;
    if (dumped) FindClose(fh);
    Image back;
    check(dumped && image_load(dir + "\\dump\\" + fd.cFileName, back) && back.width == 32 && (back.argb[0] & 0xFFFFFF) == 0x112233, "texture dump writes a readable PNG");
    if (dumped) {
        std::string id = std::string(fd.cFileName).substr(0, strlen(fd.cFileName) - 4), hd = dir + "\\hd\\" + id;
        Image big;
        big.width = big.height = 256;
        big.argb.assign(256 * 256, 0xFFFFAA00);
        CreateDirectoryA((dir + "\\hd").c_str(), nullptr);
        image_save_png(hd + ".png", big);
        set.texture_replace = false; frame(solid); set.texture_replace = true;
        i = frame(solid);
        check(px(i, 300, 300) == 0xFFAA00, "HD PNG replaces the texture");
        uint32_t dds[32 + 2] = {0x20534444, 124, 0x1007, 4, 4};
        dds[19] = 32; dds[20] = 4; dds[21] = MAKEFOURCC('D', 'X', 'T', '1'); dds[27] = 0x1000;
        dds[32] = 0x07E007E0;                              /* one BC1 block, pure green */
        FILE *f = nullptr;
        if (!fopen_s(&f, (hd + ".dds").c_str(), "wb") && f) { fwrite(dds, 1, sizeof dds, f); fclose(f); }
        set.texture_replace = false; frame(solid); set.texture_replace = true;
        i = frame(solid);
        check(px(i, 300, 300) == 0x00FF00, "HD DDS replaces the texture, ahead of the PNG");
        if (!fopen_s(&f, (hd + ".dds").c_str(), "wb") && f) { fwrite(dds, 1, 100, f); fclose(f); }
        set.texture_replace = false; frame(solid); set.texture_replace = true;
        i = frame(solid);
        check(px(i, 300, 300) == 0x112233, "a damaged DDS falls back to the original");
        DeleteFileA((hd + ".dds").c_str());
        DeleteFileA((hd + ".png").c_str());
        DeleteFileA((dir + "\\dump\\" + fd.cFileName).c_str());
    }

    /* --- frame limit, window modes, settings file */
    for (int limit : {60, 144}) {
        set.frame_limit = limit;
        frame(edge); frame(edge);
        double t0 = now_s();
        for (int n = 0; n < limit; n++) { edge(); be->flip(); }
        double got = limit / (now_s() - t0);
        char m[80];
        snprintf(m, sizeof m, "frame limit %d gives %.1f fps", limit, got);
        check(fabs(got - limit) < limit * 0.03, m);
    }
    set.frame_limit = 0;
    {
        double t0 = now_s();
        for (int n = 0; n < 300; n++) { edge(); be->flip(); }
        printf("      no limit, no vsync: %.0f fps\n", 300 / (now_s() - t0));
    }
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromWindow(g_r.hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    PostMessageW(g_r.hwnd, WM_SYSKEYDOWN, VK_RETURN, 1 << 29);
    frame(edge);
    i = frame(edge);
    PresentStats ps = present_stats();
    check(ps.borderless && (LONG)i.width == mi.rcMonitor.right - mi.rcMonitor.left && (LONG)i.height == mi.rcMonitor.bottom - mi.rcMonitor.top,
          "Alt+Enter goes borderless at the monitor's size");
    PostMessageW(g_r.hwnd, WM_SYSKEYDOWN, VK_RETURN, 1 << 29);
    frame(edge);
    i = frame(edge);
    check(!present_stats().borderless && i.width == 640 && i.height == 480, "Alt+Enter again restores the window");

    RenderSettings a, b;
    a.mode = WindowMode::Borderless; a.width = 1920; a.height = 1080; a.vsync = false; a.frame_limit = 90; a.internal_scale = 6;
    a.aspect = Aspect::Wide; a.filter = ScaleFilter::Nearest; a.show_fps = false; a.sharpen_wrestlers = 40; a.sharpen_arena = 20;
    a.sharpen_hud = 5; a.texture_dump = true; a.texture_replace = false;
    std::string ini = dir + "\\roundtrip.ini";
    bool saved = a.save(ini.c_str());
    b.load(ini.c_str());
    check(saved && b.mode == a.mode && b.width == 1920 && b.height == 1080 && !b.vsync && b.frame_limit == 90 && b.internal_scale == 6
          && b.aspect == a.aspect && b.filter == a.filter && !b.show_fps && b.sharpen_wrestlers == 40 && b.sharpen_arena == 20
          && b.sharpen_hud == 5 && b.texture_dump && !b.texture_replace, "settings survive a save and load");
    FILE *f = nullptr;
    if (!fopen_s(&f, ini.c_str(), "wb") && f) { fputs("[display]\r\ninternal_scale=99\r\nfilter=banana\r\nwidth=-5\r\nvsync=x\r\n", f); fclose(f); }
    RenderSettings c;
    c.load(ini.c_str());
    check(c.internal_scale == 6 && c.filter == ScaleFilter::Smooth && c.width == 320 && c.vsync, "bad settings are clamped or ignored");
    if (!fopen_s(&f, ini.c_str(), "wb") && f) { fputs("[keyboard]\r\na=Space\r\n[display]\r\nwidth=700\r\n[controls]\r\nrumble=30\r\n", f); fclose(f); }
    c.save(ini.c_str());
    c.save(ini.c_str());
    char kept[32] = {};
    GetPrivateProfileStringA("keyboard", "a", "", kept, sizeof kept, ini.c_str());
    check(!strcmp(kept, "Space") && GetPrivateProfileIntA("controls", "rumble", 0, ini.c_str()) == 30
          && GetPrivateProfileIntA("display", "width", 0, ini.c_str()) == 320, "saving keeps the controls' part of raw2.ini");
    DeleteFileA(ini.c_str());

    raw2_render_shutdown();
    i = frame([] { clear(0xFF123456); });
    check(i.width > 0 && (i.argb[(size_t)i.height / 2 * i.width + i.width / 2] & 0xFFFFFF) == 0x123456, "renderer restarts after a shutdown");
}

static void shots(const std::string &dir)
{
    frame([] { demo(0.6); });
    defaults();
    auto take = [&](const char *name, int w, int h) {
        RECT r = {0, 0, w, h};
        g_r.settings.mode = WindowMode::Windowed;
        AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, GetDpiForWindow(g_r.hwnd));
        SetWindowPos(g_r.hwnd, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
        Image i;
        for (int n = 0; n < 40; n++) i = frame([] { demo(0.6); });
        printf("%s: %ux%u %s\n", name, i.width, i.height, image_save_png(dir + "\\" + name, i) ? "written" : "FAILED");
    };
    g_r.settings.aspect = Aspect::Original;
    g_r.settings.frame_limit = 60;
    g_r.settings.show_fps = true;
    g_r.settings.filter = ScaleFilter::Nearest;
    take("1_original_640x480_nearest.png", 1280, 960);
    g_r.settings.internal_scale = 6;
    g_r.settings.filter = ScaleFilter::Smooth;
    take("2_6x_smooth.png", 1280, 960);
    PostMessageW(g_r.hwnd, WM_KEYDOWN, VK_F1, 0);
    g_r.settings.sharpen_wrestlers = 80;
    take("3_settings_menu.png", 1280, 960);
}

int main(int argc, char **argv)
{
    std::string mode, dir = ".";
    int frames = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--check") || !strcmp(argv[i], "--shots")) mode = argv[i];
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else dir = argv[i];
    }
    char full[MAX_PATH];
    if (GetFullPathNameA(dir.c_str(), sizeof full, full, nullptr)) dir = full;
    std::string ini = dir + "\\raw2.ini", hd = dir + "\\hd", dump = dir + "\\dump";
    Raw2RenderConfig cfg{};
    cfg.decode_texture = decode;
    cfg.hash_texture = hash;
    cfg.on_close = [] { s_quit = true; };
    cfg.settings_path = mode.empty() ? ini.c_str() : nullptr;
    cfg.replace_dir = hd.c_str();
    cfg.dump_dir = dump.c_str();
    cfg.hidden = !mode.empty();
    raw2_render_configure(&cfg);
    be = raw2_render_backend();

    if (mode == "--check") run_checks(dir);
    else if (mode == "--shots") shots(dir);
    else {
        double t0 = now_s();
        int n = 0;
        while (!s_quit && (!frames || n < frames)) { demo(now_s() - t0); be->flip(); n++; }
        PresentStats ps = present_stats();
        printf("%d frames, %.1f fps average, %ux%u, vsync %d, tearing support %d\n", n, n / (now_s() - t0), ps.width, ps.height, g_r.settings.vsync, ps.tearing);
    }
    raw2_render_shutdown();
    if (mode == "--check") printf("%d of %d checks passed\n", s_run - s_failed, s_run);
    return s_failed != 0;
}
