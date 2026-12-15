#pragma once
#include <d3d11_1.h>
#include <dxgi1_5.h>
#include <wrl/client.h>
#include <cstdint>
#include <string>
#include <vector>

#include "render_settings.h"
#include "renderer.h"

using Microsoft::WRL::ComPtr;

struct Image { uint32_t width = 0, height = 0; std::vector<uint32_t> argb; };

struct Surface {                       /* one guest colour surface */
    uint32_t w = 0, h = 0;             /* real guest pixels */
    uint32_t aa_x = 1, aa_y = 1;
    uint32_t tw = 0, th = 0;           /* texture size: logical * scale */
    uint64_t last_used = 0;
    ComPtr<ID3D11Texture2D> color, layer;
    ComPtr<ID3D11RenderTargetView> color_rtv, layer_rtv;
    ComPtr<ID3D11ShaderResourceView> color_srv, layer_srv;
};

struct Renderer {
    Raw2RenderConfig cfg{};
    std::string settings_path, replace_dir, dump_dir;
    RenderSettings settings;
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    HWND hwnd = nullptr;
    uint64_t frame = 1;
    Raw2Layer layer = RAW2_LAYER_NONE;
    bool failed = false;
};
extern Renderer g_r;

bool hr_ok(HRESULT hr, const char *what);
ComPtr<ID3DBlob> compile_shader(const char *src, const char *entry, const char *target);

/* scene.cpp: NV2A draws into internal render targets */
bool     scene_init();
void     scene_shutdown();
void     scene_clear(const Nv2aSurface *, const Nv2aRenderState *, uint32_t flags,
                     uint32_t argb, uint32_t zstencil);
void     scene_draw(const Nv2aSurface *, const Nv2aBatch *);
Surface *scene_finished();             /* the surface the last batch drew into */
void     scene_end_frame();

/* textures.cpp: decode cache, dump, replacement */
ID3D11ShaderResourceView *texture_get(const Nv2aTexture *);
void     textures_end_frame();
void     textures_clear();
bool     image_save_png(const std::string &path, const Image &);
bool     image_load(const std::string &path, Image &);   /* any format WIC reads */
bool     image_readback(ID3D11Texture2D *, Image &);

/* present.cpp: window, swap chain, scaling, overlay */
bool     present_init();
void     present_shutdown();
void     present_frame(Surface *);

/* For the test program: the next presented frame, as shown. */
void     present_request_capture(Image *out);
struct PresentStats { double fps; uint32_t width, height; bool borderless, tearing; };
PresentStats present_stats();
