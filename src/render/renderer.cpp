#include "render_internal.h"

#include <d3dcompiler.h>
#include <objbase.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

Renderer g_r;

bool hr_ok(HRESULT hr, const char *what)
{
    if (SUCCEEDED(hr)) return true;
    fprintf(stderr, "[RENDER] %s failed: 0x%08lX\n", what, (unsigned long)hr);
    return false;
}

ComPtr<ID3DBlob> compile_shader(const char *src, const char *entry, const char *target)
{
    ComPtr<ID3DBlob> code, err;
    HRESULT hr = D3DCompile(src, strlen(src), entry, nullptr, nullptr, entry, target,
                            D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_ENABLE_STRICTNESS,
                            0, &code, &err);
    if (FAILED(hr)) {
        fprintf(stderr, "[RENDER] shader %s: %s\n", entry,
                err ? (const char *)err->GetBufferPointer() : "unknown error");
        return nullptr;
    }
    return code;
}

static bool create_device()
{
    static const D3D_FEATURE_LEVEL want[] = {D3D_FEATURE_LEVEL_11_0};
    const char *warp = getenv("RAW2_RENDER_WARP");      /* software device, for tests */
    const char *debug = getenv("RAW2_RENDER_DEBUG");
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_DRIVER_TYPE type = warp && *warp == '1' ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE;
    HRESULT hr = E_FAIL;

    if (debug && *debug == '1') {
        hr = D3D11CreateDevice(nullptr, type, nullptr, flags | D3D11_CREATE_DEVICE_DEBUG,
                               want, 1, D3D11_SDK_VERSION, &g_r.dev, nullptr, &g_r.ctx);
        if (FAILED(hr)) fprintf(stderr, "[RENDER] no D3D11 debug layer on this PC\n");
    }
    if (FAILED(hr))
        hr = D3D11CreateDevice(nullptr, type, nullptr, flags, want, 1, D3D11_SDK_VERSION,
                               &g_r.dev, nullptr, &g_r.ctx);
    return hr_ok(hr, "D3D11CreateDevice");
}

static bool ensure_ready()
{
    if (g_r.dev) return true;
    if (g_r.failed) return false;
    if (!g_r.settings_path.empty()) g_r.settings.load(g_r.settings_path.c_str());
    (void)CoInitializeEx(nullptr, COINIT_MULTITHREADED);   /* WIC, for PNG files */
    if (create_device() && scene_init() && present_init()) return true;
    raw2_render_shutdown();
    g_r.failed = true;                                     /* say so once, then draw nothing */
    fprintf(stderr, "[RENDER] Direct3D 11 renderer unavailable\n");
    return false;
}

static void be_clear(const Nv2aSurface *s, const Nv2aRenderState *rs, uint32_t flags,
                     uint32_t argb, uint32_t zstencil)
{
    if (ensure_ready()) scene_clear(s, rs, flags, argb, zstencil);
}

static void be_draw(const Nv2aSurface *s, const Nv2aBatch *b)
{
    if (ensure_ready()) scene_draw(s, b);
}

/* RAW2_RENDER_DEBUG=1: what the D3D11 debug layer has to say, on stderr. */
static void print_debug_messages()
{
    ComPtr<ID3D11InfoQueue> q;
    if (FAILED(g_r.dev.As(&q))) return;
    for (UINT64 i = 0, n = q->GetNumStoredMessages(); i < n; i++) {
        SIZE_T len = 0;
        if (FAILED(q->GetMessage(i, nullptr, &len)) || !len) continue;
        std::vector<char> buf(len);
        auto *m = (D3D11_MESSAGE *)buf.data();
        if (SUCCEEDED(q->GetMessage(i, m, &len)) && m->Severity <= D3D11_MESSAGE_SEVERITY_WARNING)
            fprintf(stderr, "[D3D11] %s\n", m->pDescription);
    }
    q->ClearStoredMessages();
}

static void be_flip(void)
{
    if (!ensure_ready()) return;
    print_debug_messages();
    present_frame(scene_finished());
    scene_end_frame();
    textures_end_frame();
    g_r.frame++;
}

extern "C" void raw2_render_configure(const Raw2RenderConfig *c)
{
    g_r.cfg = *c;
    g_r.settings_path = c->settings_path ? c->settings_path : "";
    g_r.replace_dir   = c->replace_dir ? c->replace_dir : "";
    g_r.dump_dir      = c->dump_dir ? c->dump_dir : "";
}

extern "C" const Nv2aBackend *raw2_render_backend(void)
{
    static const Nv2aBackend backend = {be_clear, be_draw, be_flip};
    return &backend;
}

extern "C" void raw2_render_set_layer(Raw2Layer layer) { g_r.layer = layer; }

extern "C" void raw2_render_shutdown(void)
{
    present_shutdown();
    textures_clear();
    scene_shutdown();
    g_r.ctx.Reset();
    g_r.dev.Reset();
    g_r.failed = false;
}
