/* gpu.cpp - GPU drawing backend for the ROB RUN overlay.
 *
 * D3D11 owns the swap chain, DirectComposition presents its transparent surface,
 * and Direct2D/DirectWrite draw shapes and text. Projected character triangles
 * render to a reusable multisampled target; the resolved silhouette receives
 * a thin contour before composition below the 2D overlay.
 */
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "gpu.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <vector>
#include <list>
#include <string>
#include <unordered_map>
#include "ui/brand_image.h"
#include "ui/weapon_image.h"
#include "ui/cargo_image.h"
#include <algorithm>

#include <d3d11.h>
#include <dxgi1_3.h>
#include <dxgi1_5.h>
#include <d2d1_1.h>
#include <d2d1effects.h>
#include <d2d1helper.h>
#include <dwrite_3.h>
#include <dcomp.h>
#include <d3dcompiler.h>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "dcomp.lib")
#pragma comment(lib, "d3dcompiler.lib")

/* State. */

static HWND                     g_hwnd;
static int                      g_w, g_h, g_ready;

static ID3D11Device*            g_dev;
static ID3D11DeviceContext*     g_ctx;
static IDXGISwapChain1*         g_swap;
static HANDLE                  g_frame_event;
static UINT                    g_swap_flags;
static volatile LONG           g_frame_granted;
static IDCompositionDevice*     g_dcomp;
static IDCompositionTarget*     g_dtarget;
static IDCompositionVisual*     g_dvisual;

static ID2D1Factory1*           g_d2df;
static ID2D1Device*             g_d2ddev;
static ID2D1DeviceContext*      g_d2dc;
static ID2D1Bitmap1*            g_target;
static ID2D1Bitmap1*            g_brand_bitmap;
static ID2D1Bitmap1*            g_weapon_bitmap;
struct WEAPON_TINT {uint32_t rgb;uint64_t used;ID2D1Bitmap1* bitmap;};
static WEAPON_TINT g_weapon_tints[4];
static uint64_t g_weapon_tint_serial;
static ID2D1Bitmap1*            g_world_bitmap[2];
static ID3D11RenderTargetView*  g_rtv;
static ID3D11Texture2D*        g_frame_texture;
static ID3D11Texture2D*        g_back_buffer;

static IDWriteFactory5*         g_dwf;
static IDWriteFontCollection1*  g_fontcoll;
static IDWriteInMemoryFontFileLoader* g_fontloader;
static IDWriteTextFormat*       g_fmt;          /* borrowed from the bounded format cache */
static float                    g_fmt_px = 13.0f;
struct FONT_FORMAT { float px; IDWriteTextFormat* format; };
static FONT_FORMAT g_formats[32];
static unsigned g_format_count, g_format_replace;

struct TEXT_KEY {
    std::wstring text;
    float px;
    bool operator==(const TEXT_KEY& other) const { return px == other.px && text == other.text; }
};
struct TEXT_HASH {
    size_t operator()(const TEXT_KEY& key) const {
        return std::hash<std::wstring>()(key.text) ^ (std::hash<float>()(key.px) << 1);
    }
};
struct TEXT_LAYOUT {
    IDWriteTextLayout* layout;
    float width;
    std::list<TEXT_KEY>::iterator recent;
    mutable ID2D1Bitmap* bitmap=nullptr;
    mutable RGBA bitmap_color=0;
    mutable int bitmap_flags=0;
    mutable float bitmap_width=0,bitmap_height=0,padding=0;
};
static std::unordered_map<TEXT_KEY, TEXT_LAYOUT, TEXT_HASH> g_text_layouts;
static std::list<TEXT_KEY> g_text_recent;
static const size_t TEXT_LAYOUT_LIMIT = 1024;

static ID2D1SolidColorBrush*    g_brush;
static RGBA                     g_brush_col;
static int                      g_brush_valid;
static ID2D1LinearGradientBrush* g_fov_brush;
static ID2D1GradientStopCollection* g_fov_stops;
static RGBA g_fov_rgb;

static RGBA                     g_pen_col = 0xFFFFFFFFu;
static float                    g_pen_w   = 1.0f;
static int                      g_batch;        /* inside BeginDraw */

/* chams layer */
static ID3D11Texture2D*         g_chtex;
static ID3D11ShaderResourceView* g_chsrv;
static ID3D11SamplerState*      g_chsmp;
static ID3D11VertexShader*      g_vs;
static ID3D11PixelShader*       g_ps;
static ID3D11Buffer*            g_cb;
static ID3D11BlendState*        g_blend;
static ID3D11RasterizerState*   g_rast;
static ID3D11DepthStencilState* g_nodepth;
static int                      g_chw, g_chh;
static int                      g_ch_ok;
struct CHAM_VERTEX { float x,y,r,g,b,a; };
static std::vector<CHAM_VERTEX> g_mesh_vertices;
static ID3D11VertexShader* g_mesh_vs;
static ID3D11PixelShader* g_mesh_ps;
static ID3D11InputLayout* g_mesh_layout;
static ID3D11Buffer* g_mesh_buffer;
static unsigned g_mesh_buffer_bytes;
static ID3D11Texture2D* g_player_msaa;
static ID3D11RenderTargetView* g_player_rtv;
static int g_player_w,g_player_h;
static unsigned g_player_samples;

typedef struct { float texel[2]; float radius; float opacity; float col[4]; } CH_PARAMS;

/* Shaders. */

static const char* VS_SRC =
"struct VSOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };\n"
"VSOut main(uint id : SV_VertexID) {\n"
"    VSOut o;\n"
"    float2 p = float2((id == 2) ? 3.0 : -1.0, (id == 1) ? 3.0 : -1.0);\n"
"    o.pos = float4(p, 0.0, 1.0);\n"
"    o.uv  = float2((p.x + 1.0) * 0.5, 1.0 - (p.y + 1.0) * 0.5);\n"
"    return o;\n"
"}\n";

/* Draw the fill over an outline expanded by radius pixels. Twelve sample
 * directions approximate the border for small outline widths.
 */
static const char* PS_SRC =
"Texture2D tex : register(t0);\n"
"SamplerState smp : register(s0);\n"
"cbuffer P : register(b0) { float2 texel; float radius; float opacity; float4 col; };\n"
"float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_TARGET {\n"
"    float4 s = tex.Sample(smp, uv);\n"
"    if (radius <= 0.0) return s * opacity;\n"
"    float m = s.a, lo = s.a;\n"
"    float2 d = float2(texel.x * radius, texel.y * radius);\n"
"    [unroll] for (int i = 0; i < 12; i++) {\n"
"        float a = (float)i * 0.5235988;\n"
"        float2 o = float2(cos(a), sin(a)) * d;\n"
"        float n = tex.Sample(smp, uv + o).a;\n"
"        m = max(m, n); lo = min(lo, n);\n"
"    }\n"
"    float coverage = saturate(s.a * 2.5);\n"
"    float border = saturate(m * 2.5) * (1.0 - coverage) * col.a;\n"
"    float rim = saturate((s.a - lo) * 2.5) * 0.14;\n"
"    float3 fill = lerp(s.rgb, s.a.xxx, rim);\n"
"    return float4(fill + col.rgb * border * (1.0-s.a), s.a + border * (1.0-s.a)) * opacity;\n"
"}\n";

/* Helpers. */

static void release_target(void) {
    if (g_d2dc) g_d2dc->SetTarget(NULL);
    if (g_target) { g_target->Release(); g_target = NULL; }
    if (g_rtv) { g_rtv->Release(); g_rtv = NULL; }
    if (g_frame_texture) { g_frame_texture->Release(); g_frame_texture = NULL; }
    if (g_back_buffer) { g_back_buffer->Release(); g_back_buffer = NULL; }
}

/* Keep D2D's flush away from the compositor-owned surface. The final GPU copy
   stays ordered on the same immediate context, without a CPU readback/wait. */
static void copy_frame_to_backbuffer(void){
    if(!g_ctx||!g_back_buffer||!g_frame_texture)return;
    g_ctx->OMSetRenderTargets(0,NULL,NULL);
    g_ctx->CopyResource(g_back_buffer,g_frame_texture);
}

static void ensure_batch(void) {
    if (g_batch || !g_d2dc) return;
    g_d2dc->BeginDraw();
    g_d2dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    g_d2dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    g_d2dc->SetTransform(D2D1::Matrix3x2F::Identity());
    g_batch = 1;
}

static ID2D1SolidColorBrush* brush_for(RGBA c) {
    if (g_brush_valid && g_brush_col == c && g_brush) return g_brush;
    float r = ((c >> 16) & 0xFF) / 255.0f;
    float g = ((c >> 8) & 0xFF) / 255.0f;
    float b = (c & 0xFF) / 255.0f;
    float a = ((c >> 24) & 0xFF) / 255.0f;
    if (g_brush) {
        g_brush->SetColor(D2D1::ColorF(r, g, b, a));
    } else if (FAILED(g_d2dc->CreateSolidColorBrush(D2D1::ColorF(r, g, b, a), &g_brush))) {
        g_brush_valid = 0; return NULL;
    }
    g_brush_col = c; g_brush_valid = 1;
    return g_brush;
}

/* Text. */

static void font_from_resource(void) {
    HMODULE module=rr_own_module();
    HRSRC resource=FindResourceW(module,MAKEINTRESOURCEW(206),MAKEINTRESOURCEW(10));
    if(!resource)return;
    const void* bytes=LockResource(LoadResource(module,resource));
    DWORD size=SizeofResource(module,resource);
    if(!bytes||!size||FAILED(g_dwf->CreateInMemoryFontFileLoader(&g_fontloader)))return;
    if(FAILED(g_dwf->RegisterFontFileLoader(g_fontloader))){g_fontloader->Release();g_fontloader=NULL;return;}
    IDWriteFontFile* file = NULL;
    if(FAILED(g_fontloader->CreateInMemoryFontFileReference(g_dwf,bytes,size,nullptr,&file)))return;

    IDWriteFontSetBuilder1* b = NULL;
    IDWriteFontSet* set = NULL;
    if (SUCCEEDED(g_dwf->CreateFontSetBuilder(&b)) && b) {
        if (SUCCEEDED(b->AddFontFile(file)) && SUCCEEDED(b->CreateFontSet(&set)) && set)
            g_dwf->CreateFontCollectionFromFontSet(set, &g_fontcoll);
    }
    if (set) set->Release();
    if (b) b->Release();
    file->Release();
}

static int make_format(float px) {
    for (unsigned i = 0; i < g_format_count; ++i) {
        if (g_formats[i].px == px) {
            g_fmt = g_formats[i].format;
            g_fmt_px = g_formats[i].px;
            return 1;
        }
    }
    IDWriteTextFormat* format = NULL;
    const wchar_t* fam = L"Noto Sans";
    HRESULT hr = E_FAIL;
    if (g_fontcoll) {
        hr = g_dwf->CreateTextFormat(fam, g_fontcoll, DWRITE_FONT_WEIGHT_MEDIUM,
                                     DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                     px, L"en-us", &format);
    }
    if (FAILED(hr) || !format) {
        hr = g_dwf->CreateTextFormat(L"Segoe UI", NULL, DWRITE_FONT_WEIGHT_NORMAL,
                                     DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                     px, L"en-us", &format);
    }
    if (FAILED(hr) || !format) return 0;
    format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    unsigned slot = g_format_count < ARRAYSIZE(g_formats) ? g_format_count++ : g_format_replace++ % ARRAYSIZE(g_formats);
    if (g_formats[slot].format) g_formats[slot].format->Release();
    g_formats[slot] = { px, format };
    g_fmt = format;
    g_fmt_px = px;
    return 1;
}

void gpu_font(float px) {
    if (!isfinite(px)) return;
    if (px < 6.0f) px = 6.0f;
    if (px > 96.0f) px = 96.0f;
    if (g_fmt && fabsf(px - g_fmt_px) < 0.5f) return;
    make_format(px);
}

static const TEXT_LAYOUT* text_layout(const wchar_t* s, int n) {
    if (!g_dwf || !g_fmt || !s || n <= 0) return NULL;
    TEXT_KEY key = { std::wstring(s, (size_t)n), g_fmt_px };
    auto found = g_text_layouts.find(key);
    if (found != g_text_layouts.end()) {
        g_text_recent.splice(g_text_recent.begin(), g_text_recent, found->second.recent);
        return &found->second;
    }
    IDWriteTextLayout* lay = NULL;
    if (FAILED(g_dwf->CreateTextLayout(s, (UINT32)n, g_fmt, 4096.0f, 4096.0f, &lay)) || !lay) return NULL;
    DWRITE_TEXT_METRICS metrics = {};
    lay->GetMetrics(&metrics);
    if (g_text_layouts.size() >= TEXT_LAYOUT_LIMIT) {
        auto retired = g_text_layouts.find(g_text_recent.back());
        if(retired->second.bitmap)retired->second.bitmap->Release();
        retired->second.layout->Release();
        g_text_layouts.erase(retired);
        g_text_recent.pop_back();
    }
    g_text_recent.push_front(key);
    auto inserted = g_text_layouts.emplace(key, TEXT_LAYOUT{ lay, metrics.width, g_text_recent.begin() });
    return &inserted.first->second;
}

static void release_text(void) {
    for (auto& entry : g_text_layouts){if(entry.second.bitmap)entry.second.bitmap->Release();entry.second.layout->Release();}
    g_text_layouts.clear();
    g_text_recent.clear();
    g_fmt = NULL;
    for (unsigned i = 0; i < g_format_count; ++i) {
        g_formats[i].format->Release();
        g_formats[i] = {};
    }
    g_format_count = g_format_replace = 0;
}

static bool text_bitmap(const TEXT_LAYOUT* cached,RGBA color,int flags){
    int outlined=flags&RT_OUTLINE;
    if(cached->bitmap&&cached->bitmap_color==color&&cached->bitmap_flags==outlined)return true;
    DWRITE_TEXT_METRICS metrics={};DWRITE_OVERHANG_METRICS overhang={};
    cached->layout->GetMetrics(&metrics);cached->layout->GetOverhangMetrics(&overhang);
    float padding=2.f+ceilf(std::max(0.f,std::max(std::max(overhang.left,overhang.right),std::max(overhang.top,overhang.bottom))));
    float w=ceilf(cached->width+padding*2),h=ceilf(metrics.height+padding*2);
    if(w<1||h<1||w>2048||h>512)return false;
    ID2D1BitmapRenderTarget* target=nullptr;
    if(FAILED(g_d2dc->CreateCompatibleRenderTarget(D2D1::SizeF(w,h),&target)))return false;
    ID2D1SolidColorBrush* ink=nullptr;ID2D1Bitmap* image=nullptr;
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);target->BeginDraw();target->Clear(D2D1::ColorF(0,0));
    HRESULT hr=target->CreateSolidColorBrush(D2D1::ColorF(0.f,0.f,0.f,RA(color)/255.f*180.f/255.f),&ink);
    if(SUCCEEDED(hr)){
        if(outlined){const float ox[]={-.8f,.8f,0,0},oy[]={0,0,-.8f,.8f};
            for(int i=0;i<4;++i)target->DrawTextLayout(D2D1::Point2F(padding+ox[i],padding+oy[i]),cached->layout,ink);
        }
        ink->SetColor(D2D1::ColorF(((color>>16)&255)/255.f,((color>>8)&255)/255.f,(color&255)/255.f,RA(color)/255.f));
        target->DrawTextLayout(D2D1::Point2F(padding,padding),cached->layout,ink);ink->Release();
    }
    HRESULT ended=target->EndDraw();if(SUCCEEDED(hr)&&SUCCEEDED(ended))hr=target->GetBitmap(&image);else hr=E_FAIL;
    target->Release();if(FAILED(hr)||!image)return false;
    if(cached->bitmap)cached->bitmap->Release();cached->bitmap=image;cached->bitmap_color=color;cached->bitmap_flags=outlined;
    cached->bitmap_width=w;cached->bitmap_height=h;cached->padding=padding;return true;
}
static void text_run(float x, float y, const wchar_t* s, int n, RGBA c, int flags) {
    if (!g_d2dc) return;
    const TEXT_LAYOUT* cached = text_layout(s, n);
    if (!cached) return;
    IDWriteTextLayout* lay = cached->layout;
    float w = cached->width;
    ensure_batch();
    float dx = 0.0f;
    if (flags & RT_CENTER) dx = -w * 0.5f;
    else if (flags & RT_RIGHT) dx = -w;
    if(text_bitmap(cached,c,flags)){
        const auto destination=D2D1::RectF(x+dx-cached->padding,y-cached->padding,
            x+dx-cached->padding+cached->bitmap_width,y-cached->padding+cached->bitmap_height);
        g_d2dc->DrawBitmap(cached->bitmap,destination,1.f,D2D1_INTERPOLATION_MODE_LINEAR);return;
    }

    D2D1_RECT_F rc = D2D1::RectF(x + dx, y, x + dx + 4096.0f, y + g_fmt_px * 3.0f);
    if (flags & RT_OUTLINE) {
        RGBA halo = ((c>>24)*180/255)<<24;
        ID2D1SolidColorBrush* hb = brush_for(halo);
        if (hb) {
            static const float ox[4] = { -.8f, .8f, 0.0f, 0.0f };
            static const float oy[4] = { 0.0f, 0.0f, -.8f, .8f };
            for (int i = 0; i < 4; i++) {
                D2D1_RECT_F r2 = D2D1::RectF(rc.left + ox[i], rc.top + oy[i],
                                             rc.right + ox[i], rc.bottom + oy[i]);
                g_d2dc->DrawTextLayout(D2D1::Point2F(r2.left, r2.top), lay, hb,
                                       D2D1_DRAW_TEXT_OPTIONS_NONE);
            }
            g_brush_valid = 0;   /* brush cache: the halo brush may have replaced it */
        }
    }
    ID2D1SolidColorBrush* fb = brush_for(c);
    if (fb) g_d2dc->DrawTextLayout(D2D1_POINT_2F{rc.left, rc.top}, lay, fb,
                                   D2D1_DRAW_TEXT_OPTIONS_NONE);
}

void r_text_w(float x, float y, const wchar_t* s, int len, RGBA c, int flags) {
    text_run(x, y, s, len, c, flags);
}

void r_text(float x, float y, const char* utf8, RGBA c, int flags) {
    if (!utf8 || !*utf8) return;
    wchar_t buf[512];
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, buf, 512);
    if (n <= 0) return;
    text_run(x, y, buf, n - 1, c, flags);
}

float r_text_height(void) { return g_fmt_px * 1.30f; }

float r_text_width(const char* utf8) {
    if (!utf8 || !*utf8 || !g_dwf || !g_fmt) return 0.0f;
    wchar_t buf[512];
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, buf, 512);
    if (n <= 0) return 0.0f;
    const TEXT_LAYOUT* cached = text_layout(buf, n - 1);
    return cached ? cached->width : 0.0f;
}

/* Primitives. */

void r_panel(float x,float y,float w,float h,float radius,RGBA fill,RGBA border){
    if(!g_d2dc||w<=0||h<=0)return;ensure_batch();
    const auto shape=D2D1::RoundedRect(D2D1::RectF(x,y,x+w,y+h),radius,radius);
    if(auto* b=brush_for(fill))g_d2dc->FillRoundedRectangle(shape,b);
    if(auto* b=brush_for(border))g_d2dc->DrawRoundedRectangle(shape,b,1.f);
}
void r_brand(float x,float y,float w,float h){
    if(!g_d2dc||w<=0||h<=0)return;ensure_batch();
    if(!g_brand_bitmap){
        const auto& source=RobRunUI::Brand::Pixels();if(source.empty())return;
        std::vector<unsigned char> bgra(source.size());
        for(size_t i=0;i<source.size();i+=4){unsigned a=source[i+3];
            bgra[i]=(unsigned char)((source[i+2]*a+127)/255);
            bgra[i+1]=(unsigned char)((source[i+1]*a+127)/255);
            bgra[i+2]=(unsigned char)((source[i]*a+127)/255);bgra[i+3]=(unsigned char)a;}
        const auto properties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
        if(FAILED(g_d2dc->CreateBitmap(D2D1::SizeU(RobRunUI::Brand::Width,RobRunUI::Brand::Height),
             bgra.data(),RobRunUI::Brand::Width*4,&properties,&g_brand_bitmap)))return;
    }
    g_d2dc->DrawBitmap(g_brand_bitmap,D2D1::RectF(x,y,x+w,y+h),1.f,D2D1_INTERPOLATION_MODE_LINEAR);
}
static ID2D1Bitmap1* weapon_tint_bitmap(uint32_t rgb){
    if(!g_d2dc)return nullptr;
    if(!g_weapon_bitmap){
        const auto& source=RobRunUI::Weapon::Pixels();if(source.empty())return nullptr;
        std::vector<unsigned char> bgra(source.size());
        for(size_t i=0;i<source.size();i+=4){unsigned a=source[i+3];
            bgra[i]=(unsigned char)((source[i+2]*a+127)/255);
            bgra[i+1]=(unsigned char)((source[i+1]*a+127)/255);
            bgra[i+2]=(unsigned char)((source[i]*a+127)/255);bgra[i+3]=(unsigned char)a;}
        const auto properties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
        if(FAILED(g_d2dc->CreateBitmap(D2D1::SizeU(RR_WEAPON_ATLAS_WIDTH,RR_WEAPON_ATLAS_HEIGHT),
             bgra.data(),RR_WEAPON_ATLAS_WIDTH*4,&properties,&g_weapon_bitmap)))return nullptr;
    }
    if(rgb==0xFFFFFFu)return g_weapon_bitmap;
    ++g_weapon_tint_serial;WEAPON_TINT* slot=&g_weapon_tints[0];
    for(auto& entry:g_weapon_tints){
        if(entry.bitmap&&entry.rgb==rgb){entry.used=g_weapon_tint_serial;return entry.bitmap;}
        if(!entry.bitmap||(slot->bitmap&&entry.used<slot->used))slot=&entry;
    }
    const auto& source=RobRunUI::Weapon::Pixels();std::vector<unsigned char> bgra(source.size());
    unsigned red=(rgb>>16)&255,green=(rgb>>8)&255,blue=rgb&255;
    for(size_t i=0;i<source.size();i+=4){unsigned a=source[i+3];
        bgra[i]=(unsigned char)((source[i+2]*blue*a+32512)/65025);
        bgra[i+1]=(unsigned char)((source[i+1]*green*a+32512)/65025);
        bgra[i+2]=(unsigned char)((source[i]*red*a+32512)/65025);bgra[i+3]=(unsigned char)a;
    }
    const auto properties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
    ID2D1Bitmap1* bitmap=nullptr;
    if(FAILED(g_d2dc->CreateBitmap(D2D1::SizeU(RR_WEAPON_ATLAS_WIDTH,RR_WEAPON_ATLAS_HEIGHT),
       bgra.data(),RR_WEAPON_ATLAS_WIDTH*4,&properties,&bitmap)))return nullptr;
    if(slot->bitmap)slot->bitmap->Release();*slot={rgb,g_weapon_tint_serial,bitmap};return bitmap;
}
int r_weapon_icon(int icon,float x,float y,float w,float h,RGBA tint){
    if(!g_d2dc||icon<0||icon>=RR_WEAPON_ICON_COUNT||!isfinite(x)||!isfinite(y)||
       !isfinite(w)||!isfinite(h)||!isfinite(x+w)||!isfinite(y+h)||w<=0||h<=0||!RA(tint))return 0;
    auto* bitmap=weapon_tint_bitmap(tint&0xFFFFFFu);if(!bitmap)return 0;
    ensure_batch();
    const auto& sprite=rr_weapon_icons[icon];
    const auto source=D2D1::RectF((float)sprite.x,(float)sprite.y,(float)(sprite.x+sprite.w),(float)(sprite.y+sprite.h));
    /* Opacity is a draw parameter: no effect graph is rebuilt for every
       player's distance fade, and the caller's transform stays untouched. */
    const auto destination=D2D1::RectF(x,y,x+w,y+h);
    g_d2dc->DrawBitmap(bitmap,destination,RA(tint)/255.f,D2D1_INTERPOLATION_MODE_LINEAR,source);
    return 1;
}

void gpu_pen(RGBA c, float width) { g_pen_col = c; g_pen_w = width < 1.0f ? 1.0f : width; }
int r_world_icon(int cargo,int icon,float x,float y,float w,float h,float opacity){
    if(!g_d2dc||icon<0||icon>=(cargo?RR_CARGO_COUNT:RR_ITEM_COUNT)||w<=0||h<=0||!std::isfinite(x)||!std::isfinite(y)||!std::isfinite(w)||!std::isfinite(h))return 0;
    const int kind=cargo?0:1,aw=cargo?RR_CARGO_ATLAS_WIDTH:RR_ITEM_ATLAS_WIDTH,ah=cargo?RR_CARGO_ATLAS_HEIGHT:RR_ITEM_ATLAS_HEIGHT;
    if(!g_world_bitmap[kind]){const auto& pixels=cargo?RobRunUI::Cargo::Pixels():RobRunUI::Items::Pixels();if(pixels.empty())return 0;std::vector<unsigned char> bgra(pixels.size());
        for(size_t i=0;i<pixels.size();i+=4){unsigned a=pixels[i+3];bgra[i]=(unsigned char)((pixels[i+2]*a+127)/255);bgra[i+1]=(unsigned char)((pixels[i+1]*a+127)/255);bgra[i+2]=(unsigned char)((pixels[i]*a+127)/255);bgra[i+3]=(unsigned char)a;}
        const auto properties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
        if(FAILED(g_d2dc->CreateBitmap(D2D1::SizeU(aw,ah),bgra.data(),aw*4,&properties,&g_world_bitmap[kind])))return 0;
    }
    int sx,sy,sw,sh;if(cargo){const auto& v=rr_cargo_catalog[icon];sx=v.x;sy=v.y;sw=v.w;sh=v.h;}else{const auto& v=rr_item_catalog[icon];sx=v.x;sy=v.y;sw=v.w;sh=v.h;}
    const float scale=std::min(w/sw,h/sh),dw=sw*scale,dh=sh*scale;x+=(w-dw)*.5f;y+=(h-dh)*.5f;ensure_batch();
    g_d2dc->DrawBitmap(g_world_bitmap[kind],D2D1::RectF(x,y,x+dw,y+dh),std::clamp(opacity,0.f,1.f),D2D1_INTERPOLATION_MODE_LINEAR,D2D1::RectF(float(sx),float(sy),float(sx+sw),float(sy+sh)));return 1;
}

void r_line(float x1, float y1, float x2, float y2) {
    if (!g_d2dc) return;
    ensure_batch();
    ID2D1SolidColorBrush* b = brush_for(g_pen_col);
    if (b) g_d2dc->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), b, g_pen_w);
}

void r_line_c(float x1, float y1, float x2, float y2, RGBA c, float w) {
    if (!g_d2dc) return;
    ensure_batch();
    ID2D1SolidColorBrush* b = brush_for(c);
    if (b) g_d2dc->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), b, w < 1.0f ? 1.0f : w);
}

void r_rect(float x, float y, float w, float h, RGBA c, float stroke) {
    if (!g_d2dc || w <= 0.0f || h <= 0.0f) return;
    ensure_batch();
    ID2D1SolidColorBrush* b = brush_for(c);
    if (b) g_d2dc->DrawRectangle(D2D1::RectF(x, y, x + w, y + h), b,
                                 stroke < 1.0f ? 1.0f : stroke);
}

void r_fill(float x, float y, float w, float h, RGBA c) {
    if (!g_d2dc || w <= 0.0f || h <= 0.0f) return;
    ensure_batch();
    ID2D1SolidColorBrush* b = brush_for(c);
    if (b) g_d2dc->FillRectangle(D2D1::RectF(x, y, x + w, y + h), b);
}

void r_ellipse(float cx, float cy, float rx, float ry, RGBA c, float stroke) {
    if (!g_d2dc || rx <= 0.0f) return;
    ensure_batch();
    ID2D1SolidColorBrush* b = brush_for(c);
    if (b) g_d2dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry), b,
                               stroke < 1.0f ? 1.0f : stroke);
}

void r_fill_ellipse(float cx, float cy, float rx, float ry, RGBA c) {
    if (!g_d2dc || rx <= 0.0f) return;
    ensure_batch();
    ID2D1SolidColorBrush* b = brush_for(c);
    if (b) g_d2dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry), b);
}

static void release_fov_brush(void) {
    if(g_fov_brush){g_fov_brush->Release();g_fov_brush=NULL;}
    if(g_fov_stops){g_fov_stops->Release();g_fov_stops=NULL;}
}

void r_fov_circle(float cx,float cy,float radius,RGBA color) {
    if(!g_d2dc||!isfinite(cx)||!isfinite(cy)||!isfinite(radius)||radius<=0||!RA(color))return;
    ensure_batch();
    RGBA rgb=color&0xFFFFFFu;
    if(!g_fov_brush||g_fov_rgb!=rgb){
        release_fov_brush();
        float r=((color>>16)&255)/255.f,g=((color>>8)&255)/255.f,b=(color&255)/255.f;
        D2D1_GRADIENT_STOP stops[]={
            {0.f,D2D1::ColorF(r+(1-r)*.38f,g+(1-g)*.38f,b+(1-b)*.38f,.96f)},
            {.30f,D2D1::ColorF(r,g,b,.82f)},
            {.70f,D2D1::ColorF(r*.88f,g*.88f,b*.88f,.57f)},
            {1.f,D2D1::ColorF(r*.76f,g*.76f,b*.76f,.40f)}};
        if(FAILED(g_d2dc->CreateGradientStopCollection(stops,ARRAYSIZE(stops),D2D1_GAMMA_2_2,D2D1_EXTEND_MODE_CLAMP,&g_fov_stops))||
           FAILED(g_d2dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(
                D2D1::Point2F(cx,cy-radius),D2D1::Point2F(cx,cy+radius)),g_fov_stops,&g_fov_brush))){
            release_fov_brush();r_ellipse(cx,cy,radius,radius,color,1.f);return;
        }
        g_fov_rgb=rgb;
    }
    g_fov_brush->SetStartPoint(D2D1::Point2F(cx,cy-radius));
    g_fov_brush->SetEndPoint(D2D1::Point2F(cx,cy+radius));
    const auto circle=D2D1::Ellipse(D2D1::Point2F(cx,cy),radius,radius);
    const float alpha=RA(color)/255.f;
    /* Four cached-brush draws: no fill, per-frame allocation or tessellation.
       Every pass is centered on the actual acquisition radius. */
    static const float widths[]={5.5f,3.2f,1.8f,1.f};
    static const float opacity[]={.045f,.09f,.16f,1.f};
    for(int i=0;i<4;++i){
        g_fov_brush->SetOpacity(alpha*opacity[i]);
        g_d2dc->DrawEllipse(circle,g_fov_brush,widths[i]);
    }
}

static int mesh_resources(void) {
    if (g_mesh_vs && g_mesh_ps && g_mesh_layout) return 1;
    if (!g_dev) return 0;
    static const char* vs="struct I{float2 p:POSITION;float4 c:COLOR;};struct O{float4 p:SV_POSITION;float4 c:COLOR;};O main(I i){O o;o.p=float4(i.p,0,1);o.c=i.c;return o;}";
    static const char* ps="float4 main(float4 p:SV_POSITION,float4 c:COLOR):SV_TARGET{return c;}";
    ID3DBlob *vb=NULL,*pb=NULL,*error=NULL;
    if (FAILED(D3DCompile(vs,strlen(vs),NULL,NULL,NULL,"main","vs_5_0",0,0,&vb,&error))) { if(error)error->Release(); return 0; }
    if (FAILED(D3DCompile(ps,strlen(ps),NULL,NULL,NULL,"main","ps_5_0",0,0,&pb,&error))) { if(error)error->Release(); vb->Release(); return 0; }
    D3D11_INPUT_ELEMENT_DESC layout[2]={{"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
                                        {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,8,D3D11_INPUT_PER_VERTEX_DATA,0}};
    HRESULT a=g_dev->CreateVertexShader(vb->GetBufferPointer(),vb->GetBufferSize(),NULL,&g_mesh_vs);
    HRESULT b=g_dev->CreatePixelShader(pb->GetBufferPointer(),pb->GetBufferSize(),NULL,&g_mesh_ps);
    HRESULT c=g_dev->CreateInputLayout(layout,2,vb->GetBufferPointer(),vb->GetBufferSize(),&g_mesh_layout);
    vb->Release(); pb->Release();
    if (SUCCEEDED(a)&&SUCCEEDED(b)&&SUCCEEDED(c)) return 1;
    if(g_mesh_vs){g_mesh_vs->Release();g_mesh_vs=NULL;}
    if(g_mesh_ps){g_mesh_ps->Release();g_mesh_ps=NULL;}
    if(g_mesh_layout){g_mesh_layout->Release();g_mesh_layout=NULL;}
    return 0;
}

static int fill_triangles(const float* xy, int vertex_count, const unsigned short* indices, int triangle_count, RGBA color, int shaded, const RGBA* colors=NULL) {
    if (!xy || !indices || vertex_count<=0 || triangle_count<=0 || g_w<=0 || g_h<=0 || !mesh_resources()) return 0;
    float top=(float)g_h,bottom=0;
    if(shaded)for(int i=0;i<vertex_count;++i){float y=xy[i*2+1];if(isfinite(y)){top=fminf(top,y);bottom=fmaxf(bottom,y);}}
    float height=fmaxf(1.0f,bottom-top);
    int drawn=0;
    for (int i=0;i<triangle_count;++i) {
        int ia=indices[i*3],ib=indices[i*3+1],ic=indices[i*3+2];
        if (ia>=vertex_count || ib>=vertex_count || ic>=vertex_count) continue;
        float ax=xy[ia*2],ay=xy[ia*2+1], bx=xy[ib*2],by=xy[ib*2+1], cx=xy[ic*2],cy=xy[ic*2+1];
        if (!isfinite(ax)||!isfinite(ay)||!isfinite(bx)||!isfinite(by)||!isfinite(cx)||!isfinite(cy)) continue;
        if (fabsf(ax)>g_w*4.0f || fabsf(bx)>g_w*4.0f || fabsf(cx)>g_w*4.0f ||
            fabsf(ay)>g_h*4.0f || fabsf(by)>g_h*4.0f || fabsf(cy)>g_h*4.0f) continue;
        if (g_mesh_vertices.size()+3>1048576) break;
        const float x[]={ax,bx,cx},y[]={ay,by,cy};
        const int ids[]={ia,ib,ic};
        for(int v=0;v<3;++v){
            RGBA vertex_color=colors?colors[ids[v]]:color;
            float alpha=((vertex_color>>24)&255)/255.0f;
            float r=((vertex_color>>16)&255)/255.0f*alpha,g=((vertex_color>>8)&255)/255.0f*alpha,b=(vertex_color&255)/255.0f*alpha;
            float t=fmaxf(0.0f,fminf(1.0f,(bottom-y[v])/height));
            float light=shaded ? .82f+.30f*t*t*(3.0f-2.0f*t) : 1.0f;
            g_mesh_vertices.push_back({x[v]*2/g_w-1,1-y[v]*2/g_h,fminf(alpha,r*light),fminf(alpha,g*light),fminf(alpha,b*light),alpha});
        }
        ++drawn;
    }
    return drawn;
}
int r_fill_triangles(const float* xy,int n,const unsigned short* indices,int count,RGBA color){return fill_triangles(xy,n,indices,count,color,0);}
int r_fill_player_triangles(const float* xy,int n,const unsigned short* indices,int count,RGBA color){return fill_triangles(xy,n,indices,count,color,1);}
int r_fill_player_triangles_colors(const float* xy,int n,const unsigned short* indices,int count,const RGBA* colors){
    return colors?fill_triangles(xy,n,indices,count,0,1,colors):0;
}

static void release_player_target(void) {
    if(g_player_rtv){g_player_rtv->Release();g_player_rtv=NULL;}
    if(g_player_msaa){g_player_msaa->Release();g_player_msaa=NULL;}
    g_player_w=g_player_h=0;g_player_samples=0;
}

static int player_target(void) {
    if(g_player_rtv && g_player_w==g_w && g_player_h==g_h)return 1;
    release_player_target();
    gpu_chams_alloc(g_w,g_h);
    if(!g_ch_ok || !g_chtex || !g_chsrv)return 0;
    unsigned samples=1;
    for(unsigned candidate=4;candidate>=2;candidate/=2){
        UINT levels=0;
        if(SUCCEEDED(g_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_B8G8R8A8_UNORM,candidate,&levels)) && levels){samples=candidate;break;}
    }
    D3D11_TEXTURE2D_DESC desc={};desc.Width=g_w;desc.Height=g_h;
    desc.MipLevels=desc.ArraySize=1;desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count=samples;desc.Usage=D3D11_USAGE_DEFAULT;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    if(FAILED(g_dev->CreateTexture2D(&desc,NULL,&g_player_msaa)) ||
       FAILED(g_dev->CreateRenderTargetView(g_player_msaa,NULL,&g_player_rtv))){release_player_target();return 0;}
    g_player_w=g_w;g_player_h=g_h;g_player_samples=samples;return 1;
}

static void mesh_flush(int player) {
    if (g_mesh_vertices.empty() || !g_ctx || !g_dev || !g_rast || !g_nodepth || !g_blend) return;
    /* World labels/boxes can have opened Direct2D before this mesh pass.
       Finish that batch and restore the DX11 target instead of dropping it. */
    if(g_batch){g_d2dc->EndDraw();g_batch=0;}
    g_ctx->OMSetRenderTargets(1,&g_rtv,NULL);
    D3D11_VIEWPORT viewport={0,0,(float)g_w,(float)g_h,0,1};
    g_ctx->RSSetViewports(1,&viewport);
    unsigned bytes=(unsigned)(g_mesh_vertices.size()*sizeof(CHAM_VERTEX));
    if (!g_mesh_buffer || bytes>g_mesh_buffer_bytes) {
        if (g_mesh_buffer) { g_mesh_buffer->Release(); g_mesh_buffer=NULL; }
        g_mesh_buffer_bytes=(bytes+65535u)&~65535u;
        D3D11_BUFFER_DESC desc={}; desc.ByteWidth=g_mesh_buffer_bytes; desc.Usage=D3D11_USAGE_DYNAMIC;
        desc.BindFlags=D3D11_BIND_VERTEX_BUFFER; desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        if (FAILED(g_dev->CreateBuffer(&desc,NULL,&g_mesh_buffer))) { g_mesh_buffer_bytes=0; return; }
    }
    D3D11_MAPPED_SUBRESOURCE mapped={};
    if (FAILED(g_ctx->Map(g_mesh_buffer,0,D3D11_MAP_WRITE_DISCARD,0,&mapped))) return;
    memcpy(mapped.pData,g_mesh_vertices.data(),bytes); g_ctx->Unmap(g_mesh_buffer,0);
    int smooth=player && player_target();
    if(smooth){
        ID3D11ShaderResourceView* none=NULL;g_ctx->PSSetShaderResources(0,1,&none);
        const float clear[4]={0,0,0,0};g_ctx->ClearRenderTargetView(g_player_rtv,clear);
        g_ctx->OMSetRenderTargets(1,&g_player_rtv,NULL);
    }
    UINT stride=sizeof(CHAM_VERTEX),offset=0; float factor[4]={0,0,0,0};
    g_ctx->IASetInputLayout(g_mesh_layout); g_ctx->IASetVertexBuffers(0,1,&g_mesh_buffer,&stride,&offset);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetShader(g_mesh_vs,NULL,0); g_ctx->PSSetShader(g_mesh_ps,NULL,0);
    /* Write premultiplied pixels once: overlapping front/back triangles must
       not repeatedly increase opacity on a translucent silhouette. */
    g_ctx->RSSetState(g_rast); g_ctx->OMSetBlendState(NULL,factor,0xFFFFFFFF);
    g_ctx->OMSetDepthStencilState(g_nodepth,0); g_ctx->Draw((UINT)g_mesh_vertices.size(),0);
    g_mesh_vertices.clear();
    if(smooth){
        g_ctx->OMSetRenderTargets(1,&g_rtv,NULL);
        if(g_player_samples>1)g_ctx->ResolveSubresource(g_chtex,0,g_player_msaa,0,DXGI_FORMAT_B8G8R8A8_UNORM);
        else g_ctx->CopyResource(g_chtex,g_player_msaa);
        gpu_chams_draw(1,RARGB(150,9,13,18),1.0f);
    }
}
void gpu_mesh_flush(void){mesh_flush(0);}
void gpu_player_mesh_flush(void){mesh_flush(1);}

void r_polyline(const float* xy, int n, RGBA c, float w) {
    if (!g_d2dc || !xy || n < 2) return;
    ensure_batch();
    ID2D1SolidColorBrush* b = brush_for(c);
    if (!b) return;
    /* Direct2D draws the polyline as consecutive line segments with round caps. */
    for (int i = 0; i + 1 < n; i++)
        g_d2dc->DrawLine(D2D1::Point2F(xy[i * 2], xy[i * 2 + 1]),
                         D2D1::Point2F(xy[i * 2 + 2], xy[i * 2 + 3]), b, w < 1.0f ? 1.0f : w);
}

/* Chams. */

static int chams_resources(void) {
    ID3DBlob* vsb = NULL, *psb = NULL, *err = NULL;
    if (FAILED(D3DCompile(VS_SRC, strlen(VS_SRC), NULL, NULL, NULL, "main", "vs_5_0", 0, 0, &vsb, &err))) {
        if (err) err->Release();
        return 0;
    }
    if (FAILED(D3DCompile(PS_SRC, strlen(PS_SRC), NULL, NULL, NULL, "main", "ps_5_0", 0, 0, &psb, &err))) {
        if (err) err->Release();
        vsb->Release();
        return 0;
    }
    g_dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), NULL, &g_vs);
    g_dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), NULL, &g_ps);
    vsb->Release(); psb->Release();

    D3D11_BUFFER_DESC cbd = {0};
    cbd.ByteWidth = sizeof(CH_PARAMS);
    cbd.Usage = D3D11_USAGE_DYNAMIC;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    g_dev->CreateBuffer(&cbd, NULL, &g_cb);

    D3D11_SAMPLER_DESC sd = {0};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    g_dev->CreateSamplerState(&sd, &g_chsmp);

    D3D11_BLEND_DESC bd = {0};
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;             /* premultiplied */
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    g_dev->CreateBlendState(&bd, &g_blend);

    D3D11_RASTERIZER_DESC rd = {0};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.ScissorEnable = FALSE;
    rd.DepthClipEnable = TRUE;
    rd.MultisampleEnable = TRUE;
    g_dev->CreateRasterizerState(&rd, &g_rast);

    D3D11_DEPTH_STENCIL_DESC dd = {0};
    dd.DepthEnable = FALSE;
    g_dev->CreateDepthStencilState(&dd, &g_nodepth);

    return g_vs && g_ps && g_cb && g_chsmp && g_blend && g_rast && g_nodepth;
}

void gpu_chams_alloc(int w, int h) {
    if (!g_dev) return;
    if (g_chtex && g_chw == w && g_chh == h) return;
    if (g_chsrv) { g_chsrv->Release(); g_chsrv = NULL; }
    if (g_chtex) { g_chtex->Release(); g_chtex = NULL; }
    if (w <= 0 || h <= 0) return;

    D3D11_TEXTURE2D_DESC td = {0};
    td.Width = w; td.Height = h;
    td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(g_dev->CreateTexture2D(&td, NULL, &g_chtex))) { g_chtex = NULL; return; }
    g_dev->CreateShaderResourceView(g_chtex, NULL, &g_chsrv);
    g_chw = w; g_chh = h;

    if (!g_ch_ok) g_ch_ok = chams_resources();
}

void gpu_chams_upload(const uint32_t* px, int w, int h, int stride,
                      int x0, int y0, int x1, int y1) {
    if (!g_chtex || !px || !g_ctx) return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    if (x1 <= x0 || y1 <= y0) return;
    if (x1 > g_chw) x1 = g_chw;
    if (y1 > g_chh) y1 = g_chh;

    D3D11_BOX box = { (UINT)x0, (UINT)y0, 0, (UINT)x1, (UINT)y1, 1 };
    const uint8_t* src = (const uint8_t*)px + (size_t)y0 * stride + (size_t)x0 * 4;
    g_ctx->UpdateSubresource(g_chtex, 0, &box, src, (UINT)stride, 0);
}

void gpu_chams_draw(int outline_px, RGBA outline_col, float opacity) {
    if (!g_chtex || !g_chsrv || !g_ch_ok || g_batch) return;
    if (opacity <= 0.0f) return;

    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(g_ctx->Map(g_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        CH_PARAMS* p = (CH_PARAMS*)m.pData;
        p->texel[0] = 1.0f / (float)g_chw;
        p->texel[1] = 1.0f / (float)g_chh;
        p->radius = (float)(outline_px < 0 ? 0 : outline_px);
        p->opacity = opacity;
        p->col[0] = ((outline_col >> 16) & 0xFF) / 255.0f;
        p->col[1] = ((outline_col >> 8) & 0xFF) / 255.0f;
        p->col[2] = (outline_col & 0xFF) / 255.0f;
        p->col[3] = ((outline_col >> 24) & 0xFF) / 255.0f;
        g_ctx->Unmap(g_cb, 0);
    }

    ID3D11ShaderResourceView* srv = g_chsrv;
    ID3D11Buffer* cb = g_cb;
    ID3D11SamplerState* smp = g_chsmp;
    ID3D11BlendState* bl = g_blend;
    ID3D11RasterizerState* rs = g_rast;
    ID3D11DepthStencilState* ds = g_nodepth;

    g_ctx->IASetInputLayout(NULL);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetShader(g_vs, NULL, 0);
    g_ctx->PSSetShader(g_ps, NULL, 0);
    g_ctx->PSSetShaderResources(0, 1, &srv);
    g_ctx->PSSetSamplers(0, 1, &smp);
    g_ctx->PSSetConstantBuffers(0, 1, &cb);
    g_ctx->OMSetBlendState(bl, NULL, 0xFFFFFFFF);
    g_ctx->OMSetDepthStencilState(ds, 0);
    g_ctx->RSSetState(rs);
    g_ctx->Draw(3, 0);

    ID3D11ShaderResourceView* none=NULL;
    g_ctx->PSSetShaderResources(0,1,&none);

    g_ctx->OMSetBlendState(NULL, NULL, 0xFFFFFFFF);
    g_ctx->OMSetDepthStencilState(NULL, 0);
    g_ctx->RSSetState(NULL);
}

/* Init. */

static int create_swap(void) {
    IDXGIDevice* dxdev = NULL;
    if (FAILED(g_dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxdev))) return 0;
    /* Favor the small latency-sensitive overlay submissions under GPU load. */
    dxdev->SetGPUThreadPriority(7);
    IDXGIDevice1* low_latency=NULL;
    if(SUCCEEDED(dxdev->QueryInterface(__uuidof(IDXGIDevice1),(void**)&low_latency))){
        low_latency->SetMaximumFrameLatency(1);low_latency->Release();
    }
    IDXGIAdapter* adapter = NULL;
    dxdev->GetAdapter(&adapter);
    IDXGIFactory2* fac = NULL;
    adapter->GetParent(__uuidof(IDXGIFactory2), (void**)&fac);

    DXGI_SWAP_CHAIN_DESC1 sd = {0};
    sd.Width = g_w;
    sd.Height = g_h;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    sd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    sd.Scaling = DXGI_SCALING_STRETCH;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    IDXGIFactory5* variable_refresh=NULL;BOOL allow_tearing=FALSE;
    if(SUCCEEDED(fac->QueryInterface(__uuidof(IDXGIFactory5),(void**)&variable_refresh))){
        if(SUCCEEDED(variable_refresh->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,&allow_tearing,sizeof(allow_tearing)))&&allow_tearing)
            sd.Flags|=DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
        variable_refresh->Release();
    }

    HRESULT hr = fac->CreateSwapChainForComposition(g_dev, &sd, NULL, &g_swap);
    if(FAILED(hr)&&(sd.Flags&DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING)){
        sd.Flags&=~DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
        hr=fac->CreateSwapChainForComposition(g_dev,&sd,NULL,&g_swap);
    }
    if (FAILED(hr)) {
        sd.Flags = 0;
        hr = fac->CreateSwapChainForComposition(g_dev, &sd, NULL, &g_swap);
    }
    g_swap_flags = sd.Flags;
    if (SUCCEEDED(hr) && g_swap && sd.Flags) {
        IDXGISwapChain2* paced = NULL;
        if (SUCCEEDED(g_swap->QueryInterface(__uuidof(IDXGISwapChain2), (void**)&paced))) {
            if (SUCCEEDED(paced->SetMaximumFrameLatency(1)))
                g_frame_event = paced->GetFrameLatencyWaitableObject();
            paced->Release();
        }
    }
    fac->Release();
    adapter->Release();
    dxdev->Release();
    return SUCCEEDED(hr) && g_swap;
}

int gpu_init(HWND hwnd, int w, int h) {
    g_hwnd = hwnd; g_w = w; g_h = h;

    D3D_FEATURE_LEVEL lv[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                               D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, flags,
                                   lv, ARRAYSIZE(lv), D3D11_SDK_VERSION,
                                   &g_dev, NULL, &g_ctx);
    if (FAILED(hr)) return 0;

    if (!create_swap()) return 0;

    IDXGIDevice* dxdev = NULL;
    g_dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxdev);

    D2D1_FACTORY_OPTIONS fo = { D2D1_DEBUG_LEVEL_NONE };
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                 __uuidof(ID2D1Factory1), &fo, (void**)&g_d2df))) return 0;
    if (FAILED(g_d2df->CreateDevice(dxdev, &g_d2ddev))) return 0;
    if (FAILED(g_d2ddev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &g_d2dc))) return 0;
    g_d2dc->SetDpi(96.0f, 96.0f);

    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory5),
                                   (IUnknown**)&g_dwf))) return 0;
    font_from_resource();
    make_format(13.0f);

    if (FAILED(DCompositionCreateDevice(dxdev, __uuidof(IDCompositionDevice), (void**)&g_dcomp)))
        return 0;
    if (FAILED(g_dcomp->CreateTargetForHwnd(hwnd, TRUE, &g_dtarget))) return 0;
    if (FAILED(g_dcomp->CreateVisual(&g_dvisual))) return 0;
    g_dvisual->SetContent(g_swap);
    g_dtarget->SetRoot(g_dvisual);
    g_dcomp->Commit();

    if (dxdev) dxdev->Release();

    gpu_chams_alloc(w, h);
    g_ready = 1;
    return 1;
}

int gpu_ready(void) { return g_ready; }

void gpu_shutdown(void) {
    for(auto& entry:g_weapon_tints){if(entry.bitmap)entry.bitmap->Release();entry={};}g_weapon_tint_serial=0;
    if(g_weapon_bitmap){g_weapon_bitmap->Release();g_weapon_bitmap=NULL;}
    for(auto*& bitmap:g_world_bitmap)if(bitmap){bitmap->Release();bitmap=nullptr;}
    if(g_brand_bitmap){g_brand_bitmap->Release();g_brand_bitmap=NULL;}
    if (g_frame_event) { CloseHandle(g_frame_event); g_frame_event = NULL; }
    InterlockedExchange(&g_frame_granted, 0);
    release_target();
    release_player_target();
    if(g_chsrv){g_chsrv->Release();g_chsrv=NULL;}
    if(g_chtex){g_chtex->Release();g_chtex=NULL;}
    if(g_chsmp){g_chsmp->Release();g_chsmp=NULL;}
    if(g_vs){g_vs->Release();g_vs=NULL;}
    if(g_ps){g_ps->Release();g_ps=NULL;}
    if(g_cb){g_cb->Release();g_cb=NULL;}
    if(g_blend){g_blend->Release();g_blend=NULL;}
    if(g_rast){g_rast->Release();g_rast=NULL;}
    if(g_nodepth){g_nodepth->Release();g_nodepth=NULL;}
    g_ch_ok=0;g_chw=g_chh=0;
    if (g_mesh_buffer) { g_mesh_buffer->Release(); g_mesh_buffer=NULL; g_mesh_buffer_bytes=0; }
    if (g_mesh_layout) { g_mesh_layout->Release(); g_mesh_layout=NULL; }
    if (g_mesh_vs) { g_mesh_vs->Release(); g_mesh_vs=NULL; }
    if (g_mesh_ps) { g_mesh_ps->Release(); g_mesh_ps=NULL; }
    g_mesh_vertices.clear();
    if (g_brush) { g_brush->Release(); g_brush = NULL; }
    release_fov_brush();
    release_text();
    if (g_fontcoll) { g_fontcoll->Release(); g_fontcoll = NULL; }
    if (g_fontloader) { g_dwf->UnregisterFontFileLoader(g_fontloader);g_fontloader->Release();g_fontloader=NULL; }
    if (g_dwf) { g_dwf->Release(); g_dwf = NULL; }
    if (g_dvisual) { g_dvisual->Release(); g_dvisual = NULL; }
    if (g_dtarget) { g_dtarget->Release(); g_dtarget = NULL; }
    if (g_dcomp) { g_dcomp->Release(); g_dcomp = NULL; }
    if (g_d2dc) { g_d2dc->Release(); g_d2dc = NULL; }
    if (g_d2ddev) { g_d2ddev->Release(); g_d2ddev = NULL; }
    if (g_d2df) { g_d2df->Release(); g_d2df = NULL; }
    if (g_swap) { g_swap->Release(); g_swap = NULL; }
    if (g_ctx) { g_ctx->Release(); g_ctx = NULL; }
    if (g_dev) { g_dev->Release(); g_dev = NULL; }
    g_ready = 0;
}

void gpu_size(int w, int h) {
    if (!g_swap || w <= 0 || h <= 0) return;
    if (w == g_w && h == g_h) return;
    release_target();
    release_player_target();
    g_batch = 0;
    g_ctx->OMSetRenderTargets(0, NULL, NULL);
    if (FAILED(g_swap->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, g_swap_flags))) return;
    g_w = w; g_h = h;
    gpu_chams_alloc(w, h);
}

/* Frame. */

void gpu_begin(void) {
    if (!g_ready || !g_swap) return;
    if (g_batch) return;
    g_mesh_vertices.clear();

    /* Draw into a persistent private texture. Direct2D must not flush directly
       against a swap-chain buffer that DWM can still be composing. */
    if (!g_rtv || !g_target) {
        release_target();
        if (FAILED(g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&g_back_buffer)) || !g_back_buffer) return;
        D3D11_TEXTURE2D_DESC desc;g_back_buffer->GetDesc(&desc);
        desc.Usage=D3D11_USAGE_DEFAULT;desc.CPUAccessFlags=0;desc.MiscFlags=0;
        desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        HRESULT hr=g_dev->CreateTexture2D(&desc,NULL,&g_frame_texture);
        if(SUCCEEDED(hr))hr=g_dev->CreateRenderTargetView(g_frame_texture,NULL,&g_rtv);
        IDXGISurface* surf = NULL;
        if (SUCCEEDED(hr) && SUCCEEDED(g_frame_texture->QueryInterface(__uuidof(IDXGISurface), (void**)&surf)) && surf) {
            D2D1_BITMAP_PROPERTIES1 bp = {};
            bp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
            bp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
            bp.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
            hr = g_d2dc->CreateBitmapFromDxgiSurface(surf, &bp, &g_target);
            surf->Release();
        }
        if (FAILED(hr) || !g_rtv || !g_target) { release_target(); return; }
    }
    const float clear[4] = { 0, 0, 0, 0 };
    g_ctx->ClearRenderTargetView(g_rtv, clear);
    g_ctx->OMSetRenderTargets(1, &g_rtv, NULL);
    D3D11_VIEWPORT vp = { 0, 0, (float)g_w, (float)g_h, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
    g_d2dc->SetTarget(g_target);
}

int gpu_frame_ready(void) {
    return gpu_wait_frame(0);
}

int gpu_wait_frame(DWORD timeout_ms) {
    if (!g_frame_event) return 1;
    if (InterlockedCompareExchange(&g_frame_granted, 0, 0)) return 1;
    if (WaitForSingleObject(g_frame_event, timeout_ms) != WAIT_OBJECT_0) return 0;
    InterlockedExchange(&g_frame_granted, 1);
    return 1;
}

static volatile LONG present_us[4],present_max_us[4],present_samples,present_last_hr;
static LONGLONG present_clock(void){LARGE_INTEGER value;QueryPerformanceCounter(&value);return value.QuadPart;}
static void present_phase(int phase,LONGLONG started){
    static LONGLONG frequency; if(!frequency){LARGE_INTEGER value;QueryPerformanceFrequency(&value);frequency=value.QuadPart;}
    LONG elapsed=(LONG)((present_clock()-started)*1000000/frequency);
    InterlockedExchangeAdd(&present_us[phase],elapsed);LONG previous=present_max_us[phase];
    while(elapsed>previous){LONG seen=InterlockedCompareExchange(&present_max_us[phase],elapsed,previous);if(seen==previous)break;previous=seen;}
}
int gpu_present_perf(char* output,size_t capacity){
    LONG count=InterlockedExchange(&present_samples,0);LONG sums[4],maximum[4];
    for(int i=0;i<4;++i){sums[i]=InterlockedExchange(&present_us[i],0);maximum[i]=InterlockedExchange(&present_max_us[i],0);}
    return snprintf(output,capacity,"gpu submit_us avg/max enddraw=%ld/%ld detach=%ld/%ld copy=%ld/%ld present=%ld/%ld samples=%ld flags=0x%X hr=0x%lX",
        count?sums[0]/count:0,maximum[0],count?sums[1]/count:0,maximum[1],count?sums[2]/count:0,maximum[2],count?sums[3]/count:0,maximum[3],count,g_swap_flags,InterlockedCompareExchange(&present_last_hr,0,0));
}
int gpu_present(void) {
    if (!g_ready || !g_swap) return 0;
    LONGLONG phase=present_clock();
    if (g_batch) {
        g_d2dc->EndDraw();
        g_batch = 0;
    }
    present_phase(0,phase);phase=present_clock();
    g_d2dc->SetTarget(NULL);
    g_brush_valid = 0;
    present_phase(1,phase);phase=present_clock();
    copy_frame_to_backbuffer();
    present_phase(2,phase);phase=present_clock();
    /* DWM composes the transparent surface. Prefer the newest completed frame
     * instead of requiring each older camera sample to occupy a full VBlank.
     * Keep the one-frame waitable pacing and never block the message loop. */
    UINT flags=DXGI_PRESENT_DO_NOT_WAIT;
    if(g_swap_flags&DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING)flags|=DXGI_PRESENT_ALLOW_TEARING;
    DXGI_PRESENT_PARAMETERS parameters={0};
    HRESULT hr = g_swap->Present1(0,flags,&parameters);
    InterlockedExchange(&present_last_hr,(LONG)hr);
    present_phase(3,phase);InterlockedIncrement(&present_samples);
    InterlockedExchange(&g_frame_granted, 0);
    return SUCCEEDED(hr);
}
