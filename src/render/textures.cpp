/* Texture cache, plus dumping and HD replacement.
 *
 * A texture's id is a hash of its decoded pixels and its size, so it does not
 * depend on where the title happened to load it. */
#include "render_internal.h"

#include <windows.h>
#include <mmsystem.h>   /* MAKEFOURCC */
#include <wincodec.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <tuple>

struct CachedTexture {
    ComPtr<ID3D11ShaderResourceView> srv;   /* null: format not supported */
    uint64_t source_hash = 0, checked = 0;
    bool replace = false, dump = false;     /* the settings it was made under */
};

static std::map<std::tuple<uint32_t, uint32_t, uint32_t, uint32_t, uint32_t>, CachedTexture> s_cache;
static std::set<std::string> s_dumped;

static ComPtr<IWICImagingFactory> wic()
{
    ComPtr<IWICImagingFactory> f;
    hr_ok(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)), "WIC");
    return f;
}

static std::wstring wide(const std::string &s)
{
    int n = MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n : 1, L'\0');
    if (n > 0) MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, w.data(), n);
    w.resize(wcslen(w.c_str()));
    return w;
}

bool image_save_png(const std::string &path, const Image &img)
{
    auto f = wic();
    ComPtr<IWICStream> st;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> fr;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (!f || img.argb.empty()) return false;
    return hr_ok(f->CreateStream(&st), "png stream")
        && hr_ok(st->InitializeFromFilename(wide(path).c_str(), GENERIC_WRITE), path.c_str())
        && hr_ok(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc), "png encoder")
        && hr_ok(enc->Initialize(st.Get(), WICBitmapEncoderNoCache), "png init")
        && hr_ok(enc->CreateNewFrame(&fr, nullptr), "png frame")
        && hr_ok(fr->Initialize(nullptr), "png frame init")
        && hr_ok(fr->SetSize(img.width, img.height), "png size")
        && hr_ok(fr->SetPixelFormat(&fmt), "png format")
        && IsEqualGUID(fmt, GUID_WICPixelFormat32bppBGRA)
        && hr_ok(fr->WritePixels(img.height, img.width * 4, img.width * img.height * 4,
                                 (BYTE *)img.argb.data()), "png pixels")
        && hr_ok(fr->Commit(), "png commit") && hr_ok(enc->Commit(), "png commit");
}

bool image_load(const std::string &path, Image &out)
{
    auto f = wic();
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> fr;
    ComPtr<IWICFormatConverter> conv;
    UINT w = 0, h = 0;
    if (!f || !hr_ok(f->CreateDecoderFromFilename(wide(path).c_str(), nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnDemand, &dec), path.c_str())
        || !hr_ok(dec->GetFrame(0, &fr), "image frame") || !hr_ok(f->CreateFormatConverter(&conv), "image converter")
        || !hr_ok(conv->Initialize(fr.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                   nullptr, 0, WICBitmapPaletteTypeCustom), "image convert")
        || !hr_ok(conv->GetSize(&w, &h), "image size"))
        return false;
    if (!w || !h || w > 16384 || h > 16384) return false;
    out.width = w; out.height = h;
    out.argb.resize((size_t)w * h);
    return hr_ok(conv->CopyPixels(nullptr, w * 4, w * h * 4, (BYTE *)out.argb.data()), "image pixels");
}

bool image_readback(ID3D11Texture2D *src, Image &out)
{
    D3D11_TEXTURE2D_DESC d;
    ComPtr<ID3D11Texture2D> st;
    D3D11_MAPPED_SUBRESOURCE m;
    src->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = d.MiscFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (!hr_ok(g_r.dev->CreateTexture2D(&d, nullptr, &st), "staging texture")) return false;
    g_r.ctx->CopyResource(st.Get(), src);
    if (!hr_ok(g_r.ctx->Map(st.Get(), 0, D3D11_MAP_READ, 0, &m), "read back")) return false;
    out.width = d.Width; out.height = d.Height;
    out.argb.resize((size_t)d.Width * d.Height);
    for (UINT y = 0; y < d.Height; y++)
        memcpy(&out.argb[(size_t)y * d.Width], (char *)m.pData + (size_t)y * m.RowPitch, d.Width * 4);
    g_r.ctx->Unmap(st.Get(), 0);
    return true;
}

/* Mips are generated rather than read from the title: the executor decodes
 * level 0 only, and it keeps minified textures from shimmering. */
static ComPtr<ID3D11ShaderResourceView> make_texture(const Image &img, bool mips)
{
    ComPtr<ID3D11Texture2D> tex;
    ComPtr<ID3D11ShaderResourceView> srv;
    CD3D11_TEXTURE2D_DESC d(DXGI_FORMAT_B8G8R8A8_UNORM, img.width, img.height, 1, mips ? 0 : 1,
                            D3D11_BIND_SHADER_RESOURCE | (mips ? D3D11_BIND_RENDER_TARGET : 0));
    if (mips) d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    if (!hr_ok(g_r.dev->CreateTexture2D(&d, nullptr, &tex), "texture")) return nullptr;
    g_r.ctx->UpdateSubresource(tex.Get(), 0, nullptr, img.argb.data(), img.width * 4, 0);
    if (!hr_ok(g_r.dev->CreateShaderResourceView(tex.Get(), nullptr, &srv), "texture view")) return nullptr;
    if (mips) g_r.ctx->GenerateMips(srv.Get());
    return srv;
}

/* DDS: BC1/2/3/7 and 32-bit BGRA/RGBA, with the file's own mips. */
static ComPtr<ID3D11ShaderResourceView> load_dds(const std::string &path)
{
    std::vector<uint8_t> f;
    FILE *fp = nullptr;
    if (fopen_s(&fp, path.c_str(), "rb") || !fp) return nullptr;
    fseek(fp, 0, SEEK_END);
    long len = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (len > 0 && len < (1 << 29)) f.resize((size_t)len);
    bool got = !f.empty() && fread(f.data(), 1, f.size(), fp) == f.size();
    fclose(fp);
    auto bad = [&](const char *why) {
        fprintf(stderr, "[RENDER] %s: %s\n", path.c_str(), why);
        return nullptr;
    };
    if (!got || f.size() < 128 || memcmp(f.data(), "DDS ", 4)) return bad("not a DDS file");
    auto u32 = [&](size_t o) { uint32_t v; memcpy(&v, &f[o], 4); return v; };
    uint32_t h = u32(12), w = u32(16), mips = std::max(u32(28), 1u), pf = u32(80), cc = u32(84);
    size_t pos = 128;
    DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
    if (pf & 4) {
        if (cc == MAKEFOURCC('D', 'X', 'T', '1')) fmt = DXGI_FORMAT_BC1_UNORM;
        if (cc == MAKEFOURCC('D', 'X', 'T', '3')) fmt = DXGI_FORMAT_BC2_UNORM;
        if (cc == MAKEFOURCC('D', 'X', 'T', '5')) fmt = DXGI_FORMAT_BC3_UNORM;
        if (cc == MAKEFOURCC('D', 'X', '1', '0') && f.size() >= 148) {
            pos = 148;
            switch (u32(128)) {      /* sRGB views would be linearised: the title works in gamma space */
            case 71: case 72: fmt = DXGI_FORMAT_BC1_UNORM; break;
            case 74: case 75: fmt = DXGI_FORMAT_BC2_UNORM; break;
            case 77: case 78: fmt = DXGI_FORMAT_BC3_UNORM; break;
            case 98: case 99: fmt = DXGI_FORMAT_BC7_UNORM; break;
            case 28: case 29: fmt = DXGI_FORMAT_R8G8B8A8_UNORM; break;
            case 87: case 91: fmt = DXGI_FORMAT_B8G8R8A8_UNORM; break;
            }
        }
    } else if (u32(88) == 32) {
        if (u32(92) == 0x00FF0000) fmt = DXGI_FORMAT_B8G8R8A8_UNORM;
        if (u32(92) == 0x000000FF) fmt = DXGI_FORMAT_R8G8B8A8_UNORM;
    }
    if (fmt == DXGI_FORMAT_UNKNOWN) return bad("unsupported DDS format (use BC1, BC2, BC3, BC7 or 32-bit)");
    if (!w || !h || w > 16384 || h > 16384 || mips > 15) return bad("bad DDS size");
    bool bc = fmt != DXGI_FORMAT_B8G8R8A8_UNORM && fmt != DXGI_FORMAT_R8G8B8A8_UNORM;
    if (bc && (w % 4 || h % 4)) return bad("compressed DDS sizes must be multiples of 4");
    std::vector<D3D11_SUBRESOURCE_DATA> sub;
    for (uint32_t i = 0; i < mips && (i == 0 || (w >> i) || (h >> i)); i++) {
        size_t mw = std::max(w >> i, 1u), mh = std::max(h >> i, 1u);
        size_t row = bc ? (mw + 3) / 4 * (fmt == DXGI_FORMAT_BC1_UNORM ? 8 : 16) : mw * 4;
        size_t size = row * (bc ? (mh + 3) / 4 : mh);
        if (size > f.size() - pos) return bad("DDS file is cut short");
        sub.push_back({&f[0] + pos, (UINT)row, 0});
        pos += size;
    }
    ComPtr<ID3D11Texture2D> tex;
    ComPtr<ID3D11ShaderResourceView> srv;
    CD3D11_TEXTURE2D_DESC d(fmt, w, h, 1, (UINT)sub.size(), D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE);
    if (!hr_ok(g_r.dev->CreateTexture2D(&d, sub.data(), &tex), path.c_str())
        || !hr_ok(g_r.dev->CreateShaderResourceView(tex.Get(), nullptr, &srv), "dds view"))
        return nullptr;
    return srv;
}

static std::string texture_id(const Image &img)
{
    uint64_t h = 14695981039346656037ull;                /* FNV-1a over whole pixels */
    for (uint32_t p : img.argb) h = (h ^ p) * 1099511628211ull;
    char b[64];
    snprintf(b, sizeof b, "%ux%u_%016llX", img.width, img.height, (unsigned long long)h);
    return b;
}

static bool exists(const std::string &p) { return GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

static void make_dirs(std::string p)
{
    for (size_t i = 3; i <= p.size(); i++)
        if (i == p.size() || p[i] == '\\' || p[i] == '/') CreateDirectoryA(p.substr(0, i).c_str(), nullptr);
}

ID3D11ShaderResourceView *texture_get(const Nv2aTexture *t)
{
    if (!t->width || !t->height || t->width > 4096 || t->height > 4096 || !g_r.cfg.decode_texture)
        return nullptr;
    CachedTexture &c = s_cache[{t->offset, t->width, t->height, t->pitch, t->color}];
    bool fresh = c.checked != 0 && c.replace == g_r.settings.texture_replace
              && c.dump == g_r.settings.texture_dump;
    if (fresh && c.checked == g_r.frame) return c.srv.Get();
    uint64_t hash = g_r.cfg.hash_texture ? g_r.cfg.hash_texture(t) : 0;
    c.checked = g_r.frame;
    if (fresh && hash == c.source_hash) return c.srv.Get();

    c.source_hash = hash;
    c.replace = g_r.settings.texture_replace;
    c.dump = g_r.settings.texture_dump;
    c.srv.Reset();
    Image img;
    img.width = t->width; img.height = t->height;
    img.argb.resize((size_t)t->width * t->height);
    if (!g_r.cfg.decode_texture(t, img.argb.data())) {
        fprintf(stderr, "[RENDER] texture format 0x%02X is not supported\n", t->color);
        return nullptr;
    }
    std::string id = texture_id(img);
    if (c.dump && !g_r.dump_dir.empty() && s_dumped.insert(id).second) {
        std::string path = g_r.dump_dir + "\\" + id + ".png";
        make_dirs(g_r.dump_dir);
        if (!exists(path)) image_save_png(path, img);
    }
    if (c.replace && !g_r.replace_dir.empty()) {
        std::string base = g_r.replace_dir + "\\" + id;
        Image hd;
        if (exists(base + ".dds")) c.srv = load_dds(base + ".dds");
        else if (exists(base + ".png") && image_load(base + ".png", hd)) c.srv = make_texture(hd, true);
    }
    if (!c.srv) c.srv = make_texture(img, t->levels > 1);
    return c.srv.Get();
}

void textures_end_frame()
{
    for (auto it = s_cache.begin(); it != s_cache.end();)
        it = g_r.frame - it->second.checked > 600 ? s_cache.erase(it) : std::next(it);
}

void textures_clear() { s_cache.clear(); s_dumped.clear(); }
