/* NV2A batches -> Direct3D 11 draws, into render targets that are
 * settings.internal_scale times the size the title asked for. */
#include "render_internal.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>

static const char kShader[] = R"(
cbuffer Draw : register(b0) {
    float4 g_surf;      // surface width, height; texel -> uv scale
    float4 g_test;      // alpha function (0..7, -1 off), alpha ref, depth min, max
    float4 g_layer;     // layer weights; textured flag in w
};
Texture2D g_tex : register(t0);
SamplerState g_smp : register(s0);
struct VSIn  { float4 pos : POSITION; float4 col : COLOR; float2 uv : TEXCOORD; };
struct VSOut { float4 pos : SV_Position; float4 col : COLOR; float2 uv : TEXCOORD; };
VSOut vs_main(VSIn i) {
    VSOut o;
    float w = i.pos.w > 0 ? 1 / i.pos.w : 1;
    o.pos = float4(i.pos.x / g_surf.x * 2 - 1, 1 - i.pos.y / g_surf.y * 2,
                   i.pos.z / 16777215.0, 1) * w;
    o.col = i.col;
    o.uv = i.uv * g_surf.zw;
    return o;
}
struct PSOut { float4 color : SV_Target0; float4 layer : SV_Target1; };
PSOut ps_main(VSOut i) {
    PSOut o;
    if (i.pos.z < g_test.z || i.pos.z > g_test.w) discard;   // SET_CLIP_MIN/MAX clip, not clamp
    float4 c = i.col;
    if (g_layer.w > 0) c *= g_tex.Sample(g_smp, i.uv);
    if (g_test.x >= 0) {
        float a = round(saturate(c.a) * 255), r = g_test.y;
        int f = (int)g_test.x;
        bool keep = f == 0 ? false : f == 1 ? a < r  : f == 2 ? a == r : f == 3 ? a <= r :
                    f == 4 ? a > r : f == 5 ? a != r : f == 6 ? a >= r : true;
        if (!keep) discard;
    }
    o.color = c;
    o.layer = float4(g_layer.rgb, c.a);
    return o;
}
)";

struct DrawCB { float surf[4], test[4], layer[4]; };

struct Depth {
    uint32_t tw = 0, th = 0;
    uint64_t last_used = 0;
    ComPtr<ID3D11DepthStencilView> dsv;
};

static struct {
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> il;
    ComPtr<ID3D11Buffer> cb, vb;
    ComPtr<ID3D11RasterizerState> rast;
    UINT vb_size = 0;
    std::map<uint32_t, std::unique_ptr<Surface>> surfaces;       /* by color_va */
    std::map<uint64_t, Depth> depths;                            /* zeta_va and size */
    std::map<std::vector<uint32_t>, ComPtr<ID3D11BlendState>> blends;
    std::map<std::vector<uint32_t>, ComPtr<ID3D11DepthStencilState>> depth_states;
    std::map<uint32_t, ComPtr<ID3D11SamplerState>> samplers;
    Surface *last = nullptr;
    int scale = 0;
    std::vector<Nv2aVertex> culled;
} S;

bool scene_init()
{
    auto vs = compile_shader(kShader, "vs_main", "vs_5_0");
    auto ps = compile_shader(kShader, "ps_main", "ps_5_0");
    if (!vs || !ps) return false;
    static const D3D11_INPUT_ELEMENT_DESC il[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0,  D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR",    0, DXGI_FORMAT_B8G8R8A8_UNORM,     0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,       0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    static_assert(sizeof(Nv2aVertex) == 28, "vertex layout");
    CD3D11_BUFFER_DESC cb(sizeof(DrawCB), D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC,
                          D3D11_CPU_ACCESS_WRITE);
    CD3D11_RASTERIZER_DESC rd{CD3D11_DEFAULT()};
    rd.CullMode = D3D11_CULL_NONE;       /* culled on the CPU, as the NV2A does: see cull() */
    rd.DepthClipEnable = FALSE;
    return hr_ok(g_r.dev->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &S.vs), "vertex shader")
        && hr_ok(g_r.dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &S.ps), "pixel shader")
        && hr_ok(g_r.dev->CreateInputLayout(il, 3, vs->GetBufferPointer(), vs->GetBufferSize(), &S.il), "input layout")
        && hr_ok(g_r.dev->CreateBuffer(&cb, nullptr, &S.cb), "constant buffer")
        && hr_ok(g_r.dev->CreateRasterizerState(&rd, &S.rast), "rasterizer state");
}

void scene_shutdown() { S = {}; }
Surface *scene_finished() { return S.last; }

static bool make_target(uint32_t w, uint32_t h, ComPtr<ID3D11Texture2D> &tex,
                        ComPtr<ID3D11RenderTargetView> &rtv, ComPtr<ID3D11ShaderResourceView> &srv)
{
    static const float zero[4] = {};
    CD3D11_TEXTURE2D_DESC d(DXGI_FORMAT_B8G8R8A8_UNORM, w, h, 1, 1,
                            D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
    if (!hr_ok(g_r.dev->CreateTexture2D(&d, nullptr, &tex), "render target")
        || !hr_ok(g_r.dev->CreateRenderTargetView(tex.Get(), nullptr, &rtv), "render target view")
        || !hr_ok(g_r.dev->CreateShaderResourceView(tex.Get(), nullptr, &srv), "render target srv"))
        return false;
    g_r.ctx->ClearRenderTargetView(rtv.Get(), zero);
    return true;
}

/* The render target for a guest surface. The title's clip rectangle arrives as
 * the size, so a surface only ever grows; what it held is kept when it does. */
static Surface *get_surface(const Nv2aSurface *gs)
{
    if (!gs->width || !gs->height || gs->width > 4096 || gs->height > 4096) return nullptr;
    if (S.scale != g_r.settings.internal_scale) {
        S.surfaces.clear();
        S.depths.clear();
        S.last = nullptr;
        S.scale = g_r.settings.internal_scale;
    }
    auto &slot = S.surfaces[gs->color_va];
    uint32_t ax = gs->aa_sx == 2 ? 2 : 1, ay = gs->aa_sy == 2 ? 2 : 1;
    if (!slot || slot->aa_x != ax || slot->aa_y != ay
        || slot->w < gs->width || slot->h < gs->height) {
        auto n = std::make_unique<Surface>();
        bool keep = slot && slot->aa_x == ax && slot->aa_y == ay;
        n->aa_x = ax; n->aa_y = ay;
        n->w = keep ? std::max(slot->w, gs->width) : gs->width;
        n->h = keep ? std::max(slot->h, gs->height) : gs->height;
        /* A render target past 16384 texels does not exist in D3D11. */
        n->tw = std::min(n->w / ax * (uint32_t)S.scale, 16384u);
        n->th = std::min(n->h / ay * (uint32_t)S.scale, 16384u);
        if (!n->tw || !n->th
            || !make_target(n->tw, n->th, n->color, n->color_rtv, n->color_srv)
            || !make_target(n->tw, n->th, n->layer, n->layer_rtv, n->layer_srv)) {
            if (S.last == slot.get()) S.last = nullptr;
            S.surfaces.erase(gs->color_va);
            return nullptr;
        }
        if (keep) {
            g_r.ctx->CopySubresourceRegion(n->color.Get(), 0, 0, 0, 0, slot->color.Get(), 0, nullptr);
            g_r.ctx->CopySubresourceRegion(n->layer.Get(), 0, 0, 0, 0, slot->layer.Get(), 0, nullptr);
        }
        if (S.last == slot.get()) S.last = nullptr;
        slot = std::move(n);
    }
    slot->last_used = g_r.frame;
    return slot.get();
}

static ID3D11DepthStencilView *get_depth(uint32_t zeta_va, const Surface *s)
{
    if (!zeta_va) return nullptr;
    Depth &d = S.depths[((uint64_t)zeta_va << 32) | (s->tw << 16) | s->th];
    if (!d.dsv) {
        ComPtr<ID3D11Texture2D> tex;
        CD3D11_TEXTURE2D_DESC td(DXGI_FORMAT_D32_FLOAT_S8X24_UINT, s->tw, s->th, 1, 1,
                                 D3D11_BIND_DEPTH_STENCIL);
        if (!hr_ok(g_r.dev->CreateTexture2D(&td, nullptr, &tex), "depth buffer")
            || !hr_ok(g_r.dev->CreateDepthStencilView(tex.Get(), nullptr, &d.dsv), "depth view"))
            return nullptr;
        g_r.ctx->ClearDepthStencilView(d.dsv.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1, 0);
    }
    d.last_used = g_r.frame;
    return d.dsv.Get();
}

/* ---- render state -------------------------------------------------------- */

static D3D11_BLEND blend_factor(uint32_t f, bool alpha)
{
    switch (f) {
    case 0x0000: return D3D11_BLEND_ZERO;
    case 0x0001: return D3D11_BLEND_ONE;
    /* D3D11 takes no colour factors in the alpha equation. */
    case 0x0300: return alpha ? D3D11_BLEND_SRC_ALPHA      : D3D11_BLEND_SRC_COLOR;
    case 0x0301: return alpha ? D3D11_BLEND_INV_SRC_ALPHA  : D3D11_BLEND_INV_SRC_COLOR;
    case 0x0302: return D3D11_BLEND_SRC_ALPHA;
    case 0x0303: return D3D11_BLEND_INV_SRC_ALPHA;
    case 0x0304: return D3D11_BLEND_DEST_ALPHA;
    case 0x0305: return D3D11_BLEND_INV_DEST_ALPHA;
    case 0x0306: return alpha ? D3D11_BLEND_DEST_ALPHA     : D3D11_BLEND_DEST_COLOR;
    case 0x0307: return alpha ? D3D11_BLEND_INV_DEST_ALPHA : D3D11_BLEND_INV_DEST_COLOR;
    case 0x0308: return alpha ? D3D11_BLEND_ONE            : D3D11_BLEND_SRC_ALPHA_SAT;
    /* TODO: colour and alpha constants share D3D11's one blend factor, so
     * CONSTANT_ALPHA (0x8003/4) blends by the constant's colour. */
    case 0x8001: case 0x8003: return D3D11_BLEND_BLEND_FACTOR;
    case 0x8002: case 0x8004: return D3D11_BLEND_INV_BLEND_FACTOR;
    default:     return D3D11_BLEND_ONE;
    }
}

static D3D11_BLEND_OP blend_op(uint32_t e)
{
    switch (e) {
    case 0x8007: return D3D11_BLEND_OP_MIN;
    case 0x8008: return D3D11_BLEND_OP_MAX;
    case 0x800A: return D3D11_BLEND_OP_SUBTRACT;
    case 0x800B: return D3D11_BLEND_OP_REV_SUBTRACT;
    default:     return D3D11_BLEND_OP_ADD;
    }
}

static D3D11_COMPARISON_FUNC compare(uint32_t f)   /* GL_NEVER 0x200 .. GL_ALWAYS 0x207 */
{
    return f >= 0x200 && f <= 0x207 ? (D3D11_COMPARISON_FUNC)(f - 0x200 + 1)
                                    : D3D11_COMPARISON_ALWAYS;
}

static D3D11_STENCIL_OP stencil_op(uint32_t o)
{
    switch (o) {
    case 0x0000: return D3D11_STENCIL_OP_ZERO;
    case 0x1E01: return D3D11_STENCIL_OP_REPLACE;
    case 0x1E02: return D3D11_STENCIL_OP_INCR_SAT;
    case 0x1E03: return D3D11_STENCIL_OP_DECR_SAT;
    case 0x150A: return D3D11_STENCIL_OP_INVERT;
    case 0x8507: return D3D11_STENCIL_OP_INCR;
    case 0x8508: return D3D11_STENCIL_OP_DECR;
    default:     return D3D11_STENCIL_OP_KEEP;
    }
}

static ID3D11BlendState *blend_state(const Nv2aRenderState *r)
{
    std::vector<uint32_t> key = {r->blend_enable, r->blend_src, r->blend_dst, r->blend_eq, r->color_mask};
    auto &st = S.blends[key];
    if (!st) {
        CD3D11_BLEND_DESC d{CD3D11_DEFAULT()};
        auto &c = d.RenderTarget[0], &l = d.RenderTarget[1];
        d.IndependentBlendEnable = TRUE;
        c.BlendEnable    = r->blend_enable != 0;
        c.SrcBlend       = blend_factor(r->blend_src, false);
        c.DestBlend      = blend_factor(r->blend_dst, false);
        c.SrcBlendAlpha  = blend_factor(r->blend_src, true);
        c.DestBlendAlpha = blend_factor(r->blend_dst, true);
        c.BlendOp = c.BlendOpAlpha = blend_op(r->blend_eq);
        c.RenderTargetWriteMask = (UINT8)((r->color_mask & 0x00010000 ? D3D11_COLOR_WRITE_ENABLE_RED   : 0)
                                        | (r->color_mask & 0x00000100 ? D3D11_COLOR_WRITE_ENABLE_GREEN : 0)
                                        | (r->color_mask & 0x00000001 ? D3D11_COLOR_WRITE_ENABLE_BLUE  : 0)
                                        | (r->color_mask & 0x01000000 ? D3D11_COLOR_WRITE_ENABLE_ALPHA : 0));
        /* The layer a pixel belongs to follows how much of the draw covers it. */
        l = {r->blend_enable != 0, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD,
             D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD,
             (UINT8)(r->color_mask & 0x00010101 ? D3D11_COLOR_WRITE_ENABLE_ALL : 0)};
        hr_ok(g_r.dev->CreateBlendState(&d, &st), "blend state");
    }
    return st.Get();
}

static ID3D11DepthStencilState *depth_state(const Nv2aRenderState *r)
{
    std::vector<uint32_t> key = {r->depth_test_enable, r->depth_func, r->depth_write, r->stencil_enable,
        r->stencil_func, r->stencil_func_mask, r->stencil_write_mask, r->stencil_fail, r->stencil_zfail, r->stencil_zpass};
    auto &st = S.depth_states[key];
    if (!st) {
        CD3D11_DEPTH_STENCIL_DESC d{CD3D11_DEFAULT()};
        d.DepthEnable      = r->depth_test_enable != 0;      /* off also means no writes */
        d.DepthWriteMask   = r->depth_write ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
        d.DepthFunc        = compare(r->depth_func);
        d.StencilEnable    = r->stencil_enable != 0;
        d.StencilReadMask  = (UINT8)r->stencil_func_mask;
        d.StencilWriteMask = (UINT8)r->stencil_write_mask;
        d.FrontFace = {stencil_op(r->stencil_fail), stencil_op(r->stencil_zfail),
                       stencil_op(r->stencil_zpass), compare(r->stencil_func)};
        d.BackFace = d.FrontFace;
        hr_ok(g_r.dev->CreateDepthStencilState(&d, &st), "depth state");
    }
    return st.Get();
}

static ID3D11SamplerState *sampler(const Nv2aTexture *t)
{
    /* SET_TEXTURE_FILTER: MIN in bits 16-23, MAG in 24-27. 0 = never set. */
    uint32_t min = (t->filter >> 16) & 0xFF, mag = (t->filter >> 24) & 0xF;
    bool lmin = min != 1 && min != 3 && min != 5, lmag = mag != 1;
    bool mips = t->levels > 1 && min >= 3, lmip = min >= 5;
    uint32_t key = (t->addr_u & 7) | (t->addr_v & 7) << 3 | lmin << 6 | lmag << 7 | mips << 8 | lmip << 9;
    auto &st = S.samplers[key];
    if (!st) {
        auto wrap = [](uint32_t a) { return a == 1 ? D3D11_TEXTURE_ADDRESS_WRAP
                                          : a == 2 ? D3D11_TEXTURE_ADDRESS_MIRROR
                                          : a == 4 ? D3D11_TEXTURE_ADDRESS_BORDER
                                                   : D3D11_TEXTURE_ADDRESS_CLAMP; };
        CD3D11_SAMPLER_DESC d{CD3D11_DEFAULT()};
        d.Filter = D3D11_ENCODE_BASIC_FILTER((UINT)lmin, (UINT)lmag, (UINT)lmip, 0);
        d.AddressU = wrap(t->addr_u);
        d.AddressV = wrap(t->addr_v);
        if (!mips) d.MaxLOD = 0;
        hr_ok(g_r.dev->CreateSamplerState(&d, &st), "sampler");
    }
    return st.Get();
}

/* Drop the triangles the title culls. Decided from projected positions, as the
 * NV2A does; y points down, so a positive area is clockwise on screen. */
static const Nv2aVertex *cull(const Nv2aRenderState *r, const Nv2aVertex *v, uint32_t &count)
{
    if (!r->cull_enable) return v;
    S.culled.clear();
    for (uint32_t i = 0; i + 2 < count; i += 3) {
        const Nv2aVertex *t = v + i;
        float area = (t[1].x - t[0].x) * (t[2].y - t[0].y) - (t[2].x - t[0].x) * (t[1].y - t[0].y);
        bool front = (area > 0) == (r->front_face == 0x900);   /* GL_CW */
        bool drop = r->cull_face == 0x408 || (r->cull_face == 0x404 ? front : !front);
        if (!drop) S.culled.insert(S.culled.end(), t, t + 3);
    }
    count = (uint32_t)S.culled.size();
    return S.culled.data();
}

static bool upload(ID3D11Buffer *b, const void *data, size_t size)
{
    D3D11_MAPPED_SUBRESOURCE m;
    if (!hr_ok(g_r.ctx->Map(b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m), "Map")) return false;
    memcpy(m.pData, data, size);
    g_r.ctx->Unmap(b, 0);
    return true;
}

/* A texture that is a surface we rendered is read from the render target, so it
 * keeps the internal resolution. */
static ComPtr<ID3D11ShaderResourceView> texture_view(const Nv2aTexture *t, const Surface *target)
{
    auto it = S.surfaces.find(t->offset);
    if (it == S.surfaces.end() || !it->second) return texture_get(t);
    Surface *s = it->second.get();
    if (s != target) return s->color_srv;
    ComPtr<ID3D11Texture2D> tex;                     /* reading the target: use a copy */
    ComPtr<ID3D11ShaderResourceView> srv;
    CD3D11_TEXTURE2D_DESC d(DXGI_FORMAT_B8G8R8A8_UNORM, s->tw, s->th, 1, 1);
    if (!hr_ok(g_r.dev->CreateTexture2D(&d, nullptr, &tex), "feedback copy")) return nullptr;
    g_r.ctx->CopyResource(tex.Get(), s->color.Get());
    hr_ok(g_r.dev->CreateShaderResourceView(tex.Get(), nullptr, &srv), "feedback view");
    return srv;
}

void scene_draw(const Nv2aSurface *gs, const Nv2aBatch *b)
{
    const Nv2aRenderState *r = b->state;
    uint32_t count = b->count - b->count % 3;
    Surface *s = get_surface(gs);
    if (!s) return;
    S.last = s;
    const Nv2aVertex *v = cull(r, b->vertices, count);
    if (!count) return;

    UINT bytes = count * sizeof(Nv2aVertex);
    if (bytes > S.vb_size) {
        UINT size = std::max(bytes * 2, 1u << 20);
        CD3D11_BUFFER_DESC d(size, D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_DYNAMIC, D3D11_CPU_ACCESS_WRITE);
        S.vb.Reset();
        S.vb_size = 0;
        if (!hr_ok(g_r.dev->CreateBuffer(&d, nullptr, &S.vb), "vertex buffer")) return;
        S.vb_size = size;
    }

    ID3D11ShaderResourceView *none[1] = {};
    g_r.ctx->PSSetShaderResources(0, 1, none);       /* a target may have been bound as a texture */
    ComPtr<ID3D11ShaderResourceView> srv;
    if (b->texture) srv = texture_view(b->texture, s);

    DrawCB cb{};
    cb.surf[0] = (float)s->w;
    cb.surf[1] = (float)s->h;
    if (b->texture) {
        cb.surf[2] = 1.0f / (float)std::max(b->texture->width, 1u);
        cb.surf[3] = 1.0f / (float)std::max(b->texture->height, 1u);
    }
    cb.test[0] = r->alpha_test_enable ? (float)((r->alpha_func - 0x200) & 7) : -1.0f;
    cb.test[1] = (float)(r->alpha_ref & 0xFF);
    bool range = r->depth_max > r->depth_min;
    cb.test[2] = range ? r->depth_min / 16777215.0f : -1.0f;
    /* Not below the far plane by a rounding error. */
    cb.test[3] = range && r->depth_max < 16777214.0f ? r->depth_max / 16777215.0f : 2.0f;
    if (g_r.layer != RAW2_LAYER_NONE) cb.layer[g_r.layer - 1] = 1;
    cb.layer[3] = srv ? 1.0f : 0.0f;
    if (!upload(S.vb.Get(), v, bytes) || !upload(S.cb.Get(), &cb, sizeof cb)) return;

    UINT stride = sizeof(Nv2aVertex), offset = 0;
    float bf[4] = {((r->blend_color >> 16) & 0xFF) / 255.0f, ((r->blend_color >> 8) & 0xFF) / 255.0f,
                   (r->blend_color & 0xFF) / 255.0f, (r->blend_color >> 24) / 255.0f};
    ID3D11RenderTargetView *rtv[2] = {s->color_rtv.Get(), s->layer_rtv.Get()};
    CD3D11_VIEWPORT vp(0.0f, 0.0f, (float)s->tw, (float)s->th);
    auto *c = g_r.ctx.Get();
    c->OMSetRenderTargets(2, rtv, get_depth(r->zeta_va, s));
    c->OMSetBlendState(blend_state(r), bf, ~0u);
    c->OMSetDepthStencilState(depth_state(r), r->stencil_ref & 0xFF);
    c->RSSetViewports(1, &vp);
    c->RSSetState(S.rast.Get());
    c->IASetInputLayout(S.il.Get());
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->IASetVertexBuffers(0, 1, S.vb.GetAddressOf(), &stride, &offset);
    c->VSSetShader(S.vs.Get(), nullptr, 0);
    c->VSSetConstantBuffers(0, 1, S.cb.GetAddressOf());
    c->PSSetShader(S.ps.Get(), nullptr, 0);
    c->PSSetConstantBuffers(0, 1, S.cb.GetAddressOf());
    if (srv) {
        ID3D11SamplerState *smp = sampler(b->texture);
        c->PSSetShaderResources(0, 1, srv.GetAddressOf());
        c->PSSetSamplers(0, 1, &smp);
    }
    c->Draw(count, 0);
}

/* A clear is a rectangle drawn with everything set to overwrite, which gets
 * partial colour masks and clip rectangles smaller than the surface right. */
void scene_clear(const Nv2aSurface *gs, const Nv2aRenderState *rs, uint32_t flags,
                 uint32_t argb, uint32_t zstencil)
{
    float w = (float)gs->width, h = (float)gs->height, z = (float)(zstencil >> 8);
    Nv2aVertex q[6] = {{0, 0, z, 1, argb, 0, 0}, {w, 0, z, 1, argb, 0, 0}, {0, h, z, 1, argb, 0, 0},
                       {w, 0, z, 1, argb, 0, 0}, {w, h, z, 1, argb, 0, 0}, {0, h, z, 1, argb, 0, 0}};
    Nv2aRenderState st{};
    st.zeta_va = rs->zeta_va;
    /* CLEAR_SURFACE: Z 0x1, stencil 0x2, R 0x10, G 0x20, B 0x40, A 0x80 */
    st.color_mask = (flags & 0x10 ? 0x00010000u : 0) | (flags & 0x20 ? 0x100u : 0)
                  | (flags & 0x40 ? 1u : 0) | (flags & 0x80 ? 0x01000000u : 0);
    st.depth_test_enable = st.depth_write = flags & 1;
    st.depth_func = st.stencil_func = 0x207;
    st.stencil_enable = flags & 2;
    st.stencil_ref = zstencil & 0xFF;
    st.stencil_func_mask = st.stencil_write_mask = 0xFF;
    st.stencil_fail = st.stencil_zfail = st.stencil_zpass = 0x1E01;

    Nv2aBatch b = {q, 6, nullptr, &st};
    Raw2Layer layer = g_r.layer;
    Surface *drawn = S.last;
    g_r.layer = RAW2_LAYER_NONE;
    scene_draw(gs, &b);
    g_r.layer = layer;
    /* Clearing the next buffer before the flip must not present it. */
    for (auto &e : S.surfaces)
        if (drawn && e.second.get() == drawn) S.last = drawn;
}

void scene_end_frame()
{
    S.last = nullptr;
    for (auto it = S.surfaces.begin(); it != S.surfaces.end();)
        it = g_r.frame - it->second->last_used > 300 ? S.surfaces.erase(it) : std::next(it);
    for (auto it = S.depths.begin(); it != S.depths.end();)
        it = g_r.frame - it->second.last_used > 300 ? S.depths.erase(it) : std::next(it);
}
