/* Window, swap chain, sharpening, scaling to the window, overlay, frame limit. */
#include "render_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

static const char kShader[] = R"(
cbuffer Present : register(b0) {
    float2 g_src; float2 g_dst;     // sizes in pixels: rendered picture, area on screen
    float3 g_sharp; int g_filter;   // strengths 0..1 per layer; 0 smooth, 1 sharp, 2 nearest
};
Texture2D g_tex : register(t0);
Texture2D g_layer : register(t1);
SamplerState g_linear : register(s0);
SamplerState g_point : register(s1);
void vs_full(uint id : SV_VertexID, out float4 pos : SV_Position, out float2 uv : TEXCOORD) {
    uv = float2((id << 1) & 2, id & 2);
    pos = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}
// Contrast-adaptive sharpening after AMD FidelityFX CAS: less where a pixel
// already sits next to strong contrast, so edges do not ring.
float4 ps_sharpen(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target {
    int2 p = int2(pos.xy), m = int2(g_src) - 1;
    float3 e = g_tex.Load(int3(p, 0)).rgb;
    float s = saturate(dot(g_layer.Load(int3(p, 0)).rgb, g_sharp));
    if (s <= 0) return float4(e, 1);
    float3 b = g_tex.Load(int3(clamp(p + int2(0, -1), 0, m), 0)).rgb;
    float3 d = g_tex.Load(int3(clamp(p + int2(-1, 0), 0, m), 0)).rgb;
    float3 f = g_tex.Load(int3(clamp(p + int2(1, 0), 0, m), 0)).rgb;
    float3 h = g_tex.Load(int3(clamp(p + int2(0, 1), 0, m), 0)).rgb;
    float3 lo = min(e, min(min(b, d), min(f, h))), hi = max(e, max(max(b, d), max(f, h)));
    float3 w = sqrt(saturate(min(lo, 1 - hi) / max(hi, 1e-4))) * -0.2;
    return float4(lerp(e, saturate(((b + d + f + h) * w + e) / (1 + 4 * w)), s), 1);
}
float4 ps_scale(float4 pos : SV_Position, float2 uv : TEXCOORD) : SV_Target {
    if (g_filter == 2) return float4(g_tex.Sample(g_point, uv).rgb, 1);
    float2 ratio = g_src / g_dst;
    if (max(ratio.x, ratio.y) > 1) {                // shrinking: average everything under the pixel
        int2 n = clamp((int2)ceil(ratio), 1, 8);
        float3 sum = 0;
        for (int y = 0; y < n.y; y++)
            for (int x = 0; x < n.x; x++)
                sum += g_tex.SampleLevel(g_linear, uv + ((float2(x, y) + 0.5) / n - 0.5) / g_dst, 0).rgb;
        return float4(sum / (n.x * n.y), 1);
    }
    if (g_filter == 1) {                            // sharp bilinear: blend only across texel edges
        float2 t = uv * g_src, scale = max(floor(g_dst / g_src), 1), r = 0.5 - 0.5 / scale;
        float2 c = frac(t) - 0.5;
        uv = (floor(t) + (c - clamp(c, -r, r)) * scale + 0.5) / g_src;
    }
    return float4(g_tex.Sample(g_linear, uv).rgb, 1);
}
)";

struct PresentCB { float src[2], dst[2], sharp[3]; int filter; };

static struct {
    ComPtr<IDXGISwapChain1> chain;
    ComPtr<ID3D11RenderTargetView> back;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> sharpen, scale;
    ComPtr<ID3D11Buffer> cb;
    ComPtr<ID3D11SamplerState> linear, point;
    ComPtr<ID3D11Texture2D> post;
    ComPtr<ID3D11RenderTargetView> post_rtv;
    ComPtr<ID3D11ShaderResourceView> post_srv;
    uint32_t post_w = 0, post_h = 0, w = 0, h = 0;
    bool tearing = false, resized = false, menu = false, imgui = false;
    bool borderless = false, in_mode_change = false, toggle = false, dirty = false;
    HANDLE timer = nullptr;
    LONGLONG freq = 1, next = 0, fps_start = 0;
    int fps_frames = 0;
    double fps = 0;
    Image *capture = nullptr;
} P;

static LONGLONG now() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }

static LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (P.imgui && P.menu && ImGui_ImplWin32_WndProcHandler(h, m, w, l)) return 1;
    bool ours = (m == WM_SYSKEYDOWN && w == VK_RETURN) || (m == WM_KEYDOWN && w == VK_F1);
    if (g_r.cfg.on_message && !ours && (!P.menu || m == WM_KILLFOCUS)) g_r.cfg.on_message(m, w, l);
    switch (m) {
    case WM_SYSKEYDOWN:
        if (w == VK_RETURN && !(l & (1 << 30))) { P.toggle = true; return 0; }
        break;
    case WM_SYSCHAR:
        if (w == VK_RETURN) return 0;          /* no beep for Alt+Enter */
        break;
    case WM_KEYDOWN:
        if (w == VK_F1 && !(l & (1 << 30))) {
            P.menu = !P.menu;
            if (P.menu && g_r.cfg.on_message) g_r.cfg.on_message(WM_KILLFOCUS, 0, 0);
        }
        break;
    case WM_SIZE:
        if (w != SIZE_MINIMIZED) {
            P.resized = true;
            if (!P.borderless && !P.in_mode_change && w == SIZE_RESTORED && LOWORD(l) && HIWORD(l)) {
                g_r.settings.width = LOWORD(l);
                g_r.settings.height = HIWORD(l);
                P.dirty = true;
            }
        }
        return 0;
    case WM_CLOSE:
        if (g_r.cfg.on_close) g_r.cfg.on_close();
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static void apply_window_mode()
{
    bool want = g_r.settings.mode == WindowMode::Borderless;
    UINT show = g_r.cfg.hidden ? SWP_HIDEWINDOW : SWP_SHOWWINDOW;
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromWindow(g_r.hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    P.in_mode_change = true;
    P.borderless = want;
    if (want) {
        RECT r = mi.rcMonitor;
        SetWindowLongPtrW(g_r.hwnd, GWL_STYLE, WS_POPUP);
        SetWindowPos(g_r.hwnd, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_FRAMECHANGED | show);
    } else {
        RECT r = {0, 0, g_r.settings.width, g_r.settings.height}, a = mi.rcWork;
        SetWindowLongPtrW(g_r.hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW);
        AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, GetDpiForWindow(g_r.hwnd));
        int w = r.right - r.left, h = r.bottom - r.top;
        SetWindowPos(g_r.hwnd, HWND_NOTOPMOST, std::max(a.left, (a.left + a.right - w) / 2),
                     std::max(a.top, (a.top + a.bottom - h) / 2), w, h, SWP_FRAMECHANGED | show);
    }
    P.in_mode_change = false;
    P.resized = true;
}

static bool make_back_buffer()
{
    ComPtr<ID3D11Texture2D> t;
    RECT r;
    ID3D11RenderTargetView *none[2] = {};
    GetClientRect(g_r.hwnd, &r);
    if (r.right <= 0 || r.bottom <= 0) return P.back != nullptr;
    if (P.back && (uint32_t)r.right == P.w && (uint32_t)r.bottom == P.h) return true;
    g_r.ctx->OMSetRenderTargets(2, none, nullptr);
    P.back.Reset();
    if (!hr_ok(P.chain->ResizeBuffers(0, r.right, r.bottom, DXGI_FORMAT_UNKNOWN,
                                      P.tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0), "ResizeBuffers")
        || !hr_ok(P.chain->GetBuffer(0, IID_PPV_ARGS(&t)), "back buffer")
        || !hr_ok(g_r.dev->CreateRenderTargetView(t.Get(), nullptr, &P.back), "back buffer view"))
        return false;
    P.w = r.right; P.h = r.bottom;
    return true;
}

bool present_init()
{
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    ComPtr<IDXGIFactory5> factory5;
    BOOL tear = FALSE;
    LARGE_INTEGER f;

    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSEXW wc{sizeof wc};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"Raw2Render";
    RegisterClassExW(&wc);
    g_r.hwnd = CreateWindowExW(0, wc.lpszClassName, L"WWE RAW 2 Recompiled", WS_OVERLAPPEDWINDOW,
                               CW_USEDEFAULT, CW_USEDEFAULT, 640, 480, nullptr, nullptr, wc.hInstance, nullptr);
    if (!g_r.hwnd) return false;

    if (!hr_ok(g_r.dev.As(&dxgi), "IDXGIDevice") || !hr_ok(dxgi->GetAdapter(&adapter), "adapter")
        || !hr_ok(adapter->GetParent(IID_PPV_ARGS(&factory)), "DXGI factory"))
        return false;
    if (SUCCEEDED(factory.As(&factory5)))
        factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tear, sizeof tear);
    P.tearing = tear != FALSE;

    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sd.Scaling = DXGI_SCALING_STRETCH;
    sd.Flags = P.tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    if (!hr_ok(factory->CreateSwapChainForHwnd(g_r.dev.Get(), g_r.hwnd, &sd, nullptr, nullptr, &P.chain), "swap chain"))
        return false;
    /* DXGI's own Alt+Enter is exclusive fullscreen; ours is borderless. */
    factory->MakeWindowAssociation(g_r.hwnd, DXGI_MWA_NO_WINDOW_CHANGES | DXGI_MWA_NO_ALT_ENTER);
    apply_window_mode();
    if (!make_back_buffer()) return false;
    P.resized = false;

    auto vs = compile_shader(kShader, "vs_full", "vs_5_0");
    auto sh = compile_shader(kShader, "ps_sharpen", "ps_5_0");
    auto sc = compile_shader(kShader, "ps_scale", "ps_5_0");
    if (!vs || !sh || !sc) return false;
    CD3D11_BUFFER_DESC cb(sizeof(PresentCB), D3D11_BIND_CONSTANT_BUFFER);
    CD3D11_SAMPLER_DESC sm{CD3D11_DEFAULT()};
    auto *d = g_r.dev.Get();
    if (!hr_ok(d->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &P.vs), "present vs")
        || !hr_ok(d->CreatePixelShader(sh->GetBufferPointer(), sh->GetBufferSize(), nullptr, &P.sharpen), "sharpen ps")
        || !hr_ok(d->CreatePixelShader(sc->GetBufferPointer(), sc->GetBufferSize(), nullptr, &P.scale), "scale ps")
        || !hr_ok(d->CreateBuffer(&cb, nullptr, &P.cb), "present constants")
        || !hr_ok(d->CreateSamplerState(&sm, &P.linear), "linear sampler"))
        return false;
    sm.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    if (!hr_ok(d->CreateSamplerState(&sm, &P.point), "point sampler")) return false;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::StyleColorsDark();
    P.imgui = ImGui_ImplWin32_Init(g_r.hwnd) && ImGui_ImplDX11_Init(d, g_r.ctx.Get());

    P.timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    QueryPerformanceFrequency(&f);
    P.freq = f.QuadPart;
    P.fps_start = now();
    return P.imgui;
}

static void save_settings()
{
    P.dirty = false;
    if (!g_r.settings_path.empty() && !g_r.settings.save(g_r.settings_path.c_str()))
        fprintf(stderr, "[RENDER] could not write %s\n", g_r.settings_path.c_str());
}

void present_shutdown()
{
    if (P.dirty) save_settings();
    if (ImGui::GetCurrentContext()) {
        if (ImGui::GetIO().BackendRendererUserData) ImGui_ImplDX11_Shutdown();
        if (ImGui::GetIO().BackendPlatformUserData) ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
    }
    P.imgui = false;
    if (P.timer) CloseHandle(P.timer);
    P.chain.Reset();
    if (g_r.hwnd) DestroyWindow(g_r.hwnd);
    g_r.hwnd = nullptr;
    P = {};
}

static void overlay()
{
    RenderSettings &s = g_r.settings;
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    if (s.show_fps) {
        ImGui::SetNextWindowPos({8, 8});
        ImGui::SetNextWindowBgAlpha(0.5f);
        ImGui::Begin("fps", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize
                     | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing);
        ImGui::Text("%.0f FPS", P.fps);
        ImGui::End();
    }
    if (P.menu) {
        bool ch = false;
        int mode = (int)s.mode, aspect = (int)s.aspect, filter = (int)s.filter;
        ImGui::SetNextWindowPos({8, 48}, ImGuiCond_FirstUseEver);
        ImGui::Begin("Settings (F1)", &P.menu, ImGuiWindowFlags_AlwaysAutoResize);
        ImGui::PushItemWidth(220);
        if (ImGui::Combo("Window", &mode, "Windowed\0Borderless fullscreen\0")) P.toggle = true;
        char label[48];
        snprintf(label, sizeof label, "%dx (%dx%d)", s.internal_scale, 640 * s.internal_scale, 480 * s.internal_scale);
        ch |= ImGui::SliderInt("Render scale", &s.internal_scale, 1, 6, label);
        if (ImGui::Combo("Aspect", &aspect, "4:3\0" "16:9 (stretched)\0" "Fill window\0")) { s.aspect = (Aspect)aspect; ch = true; }
        if (ImGui::Combo("Scaling", &filter, "Smooth\0Sharp\0Nearest pixel\0")) { s.filter = (ScaleFilter)filter; ch = true; }
        ch |= ImGui::Checkbox("VSync", &s.vsync);
        ch |= ImGui::SliderInt("Frame limit", &s.frame_limit, 0, 240, s.frame_limit ? "%d fps" : "Off");
        ch |= ImGui::Checkbox("Show FPS", &s.show_fps);
        ImGui::SeparatorText("Sharpening");
        ch |= ImGui::SliderInt("Wrestlers", &s.sharpen_wrestlers, 0, 100, "%d%%");
        ch |= ImGui::SliderInt("Arena", &s.sharpen_arena, 0, 100, "%d%%");
        ch |= ImGui::SliderInt("HUD", &s.sharpen_hud, 0, 100, "%d%%");
        ImGui::SeparatorText("Textures");
        ch |= ImGui::Checkbox("Use HD textures", &s.texture_replace);
        ch |= ImGui::Checkbox("Dump textures", &s.texture_dump);
        ImGui::PopItemWidth();
        ImGui::End();
        if (ch) { s.clamp(); P.dirty = true; }
        if (P.dirty && !ImGui::IsAnyItemActive()) save_settings();
    }
    ImGui::Render();
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
}

static void fullscreen_pass(ID3D11PixelShader *ps, ID3D11RenderTargetView *rtv, const D3D11_VIEWPORT &vp,
                            ID3D11ShaderResourceView *a, ID3D11ShaderResourceView *b, const PresentCB &cb)
{
    auto *c = g_r.ctx.Get();
    ID3D11ShaderResourceView *srv[2] = {a, b}, *none[2] = {};
    ID3D11SamplerState *smp[2] = {P.linear.Get(), P.point.Get()};
    c->UpdateSubresource(P.cb.Get(), 0, nullptr, &cb, 0, 0);
    c->PSSetShaderResources(0, 2, none);
    c->OMSetRenderTargets(1, &rtv, nullptr);
    c->OMSetBlendState(nullptr, nullptr, ~0u);
    c->OMSetDepthStencilState(nullptr, 0);
    c->RSSetState(nullptr);
    c->RSSetViewports(1, &vp);
    c->IASetInputLayout(nullptr);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(P.vs.Get(), nullptr, 0);
    c->PSSetShader(ps, nullptr, 0);
    c->PSSetConstantBuffers(0, 1, P.cb.GetAddressOf());
    c->PSSetSamplers(0, 2, smp);
    c->PSSetShaderResources(0, 2, srv);
    c->Draw(3, 0);
    c->PSSetShaderResources(0, 2, none);
}

static bool ensure_post(const Surface *s)
{
    if (P.post && P.post_w == s->tw && P.post_h == s->th) return true;
    P.post.Reset(); P.post_rtv.Reset(); P.post_srv.Reset();
    CD3D11_TEXTURE2D_DESC d(DXGI_FORMAT_B8G8R8A8_UNORM, s->tw, s->th, 1, 1,
                            D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
    if (!hr_ok(g_r.dev->CreateTexture2D(&d, nullptr, &P.post), "sharpen target")
        || !hr_ok(g_r.dev->CreateRenderTargetView(P.post.Get(), nullptr, &P.post_rtv), "sharpen view")
        || !hr_ok(g_r.dev->CreateShaderResourceView(P.post.Get(), nullptr, &P.post_srv), "sharpen srv")) {
        P.post.Reset();
        return false;
    }
    P.post_w = s->tw; P.post_h = s->th;
    return true;
}

static void compose(Surface *s)
{
    static const float black[4] = {0, 0, 0, 1};
    const RenderSettings &set = g_r.settings;
    g_r.ctx->ClearRenderTargetView(P.back.Get(), black);
    if (!s) return;
    float want = set.aspect == Aspect::Original ? 4.0f / 3 : set.aspect == Aspect::Wide ? 16.0f / 9
                                                           : (float)P.w / P.h;
    float w = (float)P.w, h = (float)P.h;
    if (w / h > want) w = std::round(h * want); else h = std::round(w / want);
    D3D11_VIEWPORT out = {std::floor((P.w - w) / 2), std::floor((P.h - h) / 2), w, h, 0, 1};
    PresentCB cb = {{(float)s->tw, (float)s->th}, {w, h},
                    {set.sharpen_wrestlers / 100.0f, set.sharpen_arena / 100.0f, set.sharpen_hud / 100.0f},
                    (int)set.filter};
    ID3D11ShaderResourceView *src = s->color_srv.Get();
    if ((set.sharpen_wrestlers || set.sharpen_arena || set.sharpen_hud) && ensure_post(s)) {
        D3D11_VIEWPORT full = {0, 0, (float)s->tw, (float)s->th, 0, 1};
        fullscreen_pass(P.sharpen.Get(), P.post_rtv.Get(), full, src, s->layer_srv.Get(), cb);
        src = P.post_srv.Get();
    }
    fullscreen_pass(P.scale.Get(), P.back.Get(), out, src, nullptr, cb);
}

static void limit_frame_rate()
{
    LONGLONG t = now();
    if (!g_r.settings.frame_limit) { P.next = 0; return; }
    LONGLONG period = P.freq / g_r.settings.frame_limit;
    if (!P.next || t - P.next > period) P.next = t;      /* late: do not try to catch up */
    LONGLONG left = P.next - t, spin = P.freq / 1000;
    if (left > spin && P.timer) {
        LARGE_INTEGER due;
        due.QuadPart = -((left - spin) * 10000000 / P.freq);
        if (SetWaitableTimer(P.timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(P.timer, 1000);
    }
    while (now() < P.next) YieldProcessor();
    P.next += period;
}

void present_frame(Surface *s)
{
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (P.toggle) {
        P.toggle = false;
        g_r.settings.mode = P.borderless ? WindowMode::Windowed : WindowMode::Borderless;
        P.dirty = true;
    }
    if ((g_r.settings.mode == WindowMode::Borderless) != P.borderless) apply_window_mode();
    if (P.resized) { P.resized = false; if (!make_back_buffer()) return; }
    if (!P.back) return;

    compose(s);
    g_r.ctx->OMSetRenderTargets(1, P.back.GetAddressOf(), nullptr);
    overlay();
    if (P.capture) {
        ComPtr<ID3D11Texture2D> t;
        if (SUCCEEDED(P.chain->GetBuffer(0, IID_PPV_ARGS(&t)))) image_readback(t.Get(), *P.capture);
        P.capture = nullptr;
    }
    HRESULT hr = P.chain->Present(g_r.settings.vsync ? 1 : 0,
                                  !g_r.settings.vsync && P.tearing ? DXGI_PRESENT_ALLOW_TEARING : 0);
    if (hr == DXGI_STATUS_OCCLUDED) Sleep(5);
    else if (FAILED(hr)) {
        /* TODO: recreate the device instead of giving up (driver update, GPU reset). */
        static bool said;
        if (!said) hr_ok(hr, "Present");
        said = true;
    }
    limit_frame_rate();
    LONGLONG t = now();
    P.fps_frames++;
    if (t - P.fps_start >= P.freq / 2) {
        P.fps = (double)P.fps_frames * P.freq / (t - P.fps_start);
        P.fps_frames = 0;
        P.fps_start = t;
    }
}

void present_request_capture(Image *out) { P.capture = out; }
PresentStats present_stats() { return {P.fps, P.w, P.h, P.borderless, P.tearing}; }
