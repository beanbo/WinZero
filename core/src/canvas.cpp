#include "winzero/canvas.h"
#include "telemetry_hook.h"

#include <algorithm>
#include <cmath>
#include <bit>
#if defined(_M_X64)
#include <intrin.h>
#include <emmintrin.h>
#endif

namespace wz {

namespace {

inline void Solid(uint32_t* dst,size_t count,uint32_t rgb) {
#if defined(_M_X64)
    __stosd(reinterpret_cast<unsigned long*>(dst),rgb,count);
#else
    std::fill_n(dst,count,rgb);
#endif
}

inline uint32_t BlendRgb(uint32_t dst, uint32_t src, float a) {
    if (a >= 0.999f) return src;
    if (a <= 0.001f) return dst;
    int ia = (int)(a * 256.0f + 0.5f);
    uint32_t rb = ((((src & 0xff00ff) * ia) + ((dst & 0xff00ff) * (256 - ia))) >> 8) & 0xff00ff;
    uint32_t g = ((((src & 0x00ff00) * ia) + ((dst & 0x00ff00) * (256 - ia))) >> 8) & 0x00ff00;
    return rb | g;
}

inline float RoundRectSdf(float px, float py, float cx, float cy, float hx, float hy, float r) {
    float qx = std::fabs(px - cx) - (hx - r);
    float qy = std::fabs(py - cy) - (hy - r);
    float ox = std::max(qx, 0.0f);
    float oy = std::max(qy, 0.0f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
}

// Minimal IDWriteTextRenderer targeting IDWriteBitmapRenderTarget (zero Direct2D / zero GPU)
class BitmapDWriteRenderer final : public IDWriteTextRenderer {
public:
    IDWriteBitmapRenderTarget* brt;
    IDWriteRenderingParams* params;
    COLORREF color;

    BitmapDWriteRenderer(IDWriteBitmapRenderTarget* b, IDWriteRenderingParams* p, uint32_t rgb)
        : brt(b), params(p), color(RGB((rgb >> 16) & 0xff, (rgb >> 8) & 0xff, rgb & 0xff)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** obj) noexcept override {
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IDWritePixelSnapping) || iid == __uuidof(IDWriteTextRenderer)) {
            *obj = this;
            return S_OK;
        }
        *obj = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() noexcept override { return 1; }
    ULONG STDMETHODCALLTYPE Release() noexcept override { return 1; }

    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*, BOOL* isDisabled) noexcept override {
        *isDisabled = FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*, DWRITE_MATRIX* m) noexcept override {
        return brt->GetCurrentTransform(m);
    }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*, FLOAT* ppd) noexcept override {
        *ppd = brt->GetPixelsPerDip();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawGlyphRun(void*, FLOAT baselineX, FLOAT baselineY, DWRITE_MEASURING_MODE mode,
                                           DWRITE_GLYPH_RUN const* run, DWRITE_GLYPH_RUN_DESCRIPTION const*,
                                           IUnknown*) noexcept override {
        return brt->DrawGlyphRun(baselineX, baselineY, mode, run, params, color, nullptr);
    }
    HRESULT Decoration(float x, float y, float offset, float width, float thickness, DWRITE_READING_DIRECTION dir) {
        const float scale = brt->GetPixelsPerDip();
        if (dir == DWRITE_READING_DIRECTION_RIGHT_TO_LEFT) x -= width;
        LONG top = (LONG)std::lround((y+offset)*scale);
        RECT rect{(LONG)std::floor(x*scale),top,(LONG)std::ceil((x+width)*scale),
                  top+std::max(1L,std::lround(thickness*scale))};
        HDC dc = brt->GetMemoryDC();
        auto old = SetDCBrushColor(dc,color);
        int ok = ::FillRect(dc,&rect,(HBRUSH)GetStockObject(DC_BRUSH));
        SetDCBrushColor(dc,old);
        return ok ? S_OK : E_FAIL;
    }
    HRESULT STDMETHODCALLTYPE DrawUnderline(void*, FLOAT x, FLOAT y, DWRITE_UNDERLINE const* u, IUnknown*) noexcept override {
        return Decoration(x,y,u->offset,u->width,u->thickness,u->readingDirection);
    }
    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void*, FLOAT x, FLOAT y, DWRITE_STRIKETHROUGH const* u, IUnknown*) noexcept override {
        return Decoration(x,y,u->offset,u->width,u->thickness,u->readingDirection);
    }
    HRESULT STDMETHODCALLTYPE DrawInlineObject(void* ctx, FLOAT ox, FLOAT oy, IDWriteInlineObject* obj,
                                               BOOL isSideways, BOOL isRightToLeft, IUnknown* eff) noexcept override {
        return obj ? obj->Draw(ctx, this, ox, oy, isSideways, isRightToLeft, eff) : S_OK;
    }
};

}  // namespace

thread_local Canvas* Canvas::active_ = nullptr;

Canvas::Canvas() = default;

Canvas::~Canvas() {
    if (active_==this) active_ = previous_;
    ReleaseFormats();
    if (brt_) brt_->Release();
    if (params_) params_->Release();
    if (interop_) interop_->Release();
    if (fac_) fac_->Release();
}

void Canvas::ReleaseFormats() {
    for (auto& entry : layouts_) entry.layout->Release();
    layouts_.clear();
    for (auto& [_, fmt] : formats_) {
        if (fmt) fmt->Release();
    }
    formats_.clear();
}

bool Canvas::Init() {
    if (fac_) return interop_ && params_;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&fac_))) {
        return false;
    }
    if (FAILED(fac_->GetGdiInterop(&interop_))) {
        return false;
    }
    return SUCCEEDED(fac_->CreateRenderingParams(&params_));
}

void Canvas::SetFontLocale(const std::wstring& uiFontFamily, const std::wstring& localeName) {
    if (uiFont_ == uiFontFamily && locale_ == localeName) return;
    uiFont_ = uiFontFamily.empty() ? L"Segoe UI" : uiFontFamily;
    locale_ = localeName.empty() ? L"en-US" : localeName;
    ReleaseFormats();
}

bool Canvas::Resize(int widthPx, int heightPx, float dpiScale) {
    if (widthPx <= 0 || heightPx <= 0 || widthPx > 32768 || heightPx > 32768 ||
        (uint64_t)widthPx * heightPx > 128u*1024*1024 || !std::isfinite(dpiScale) || dpiScale <= 0 || !Init())
        return false;
    if (w_ == widthPx && h_ == heightPx && scale_ == dpiScale && bits_) return true;
    IDWriteBitmapRenderTarget* next = nullptr;
    if (FAILED(interop_->CreateBitmapRenderTarget(nullptr, widthPx, heightPx, &next)) || !next) return false;
    HDC dc = next->GetMemoryDC();
    DIBSECTION ds{};
    if (FAILED(next->SetPixelsPerDip(dpiScale)) || !dc ||
        GetObjectW(GetCurrentObject(dc, OBJ_BITMAP), sizeof(ds), &ds) != sizeof(ds) ||
        !ds.dsBm.bmBits || ds.dsBm.bmBitsPixel != 32 || ds.dsBm.bmWidth != widthPx ||
        ds.dsBm.bmHeight != heightPx || ds.dsBm.bmWidthBytes < widthPx*4 || ds.dsBm.bmWidthBytes % 4) {
        next->Release();
        return false;
    }
    auto bits = static_cast<uint32_t*>(ds.dsBm.bmBits);
    ptrdiff_t pitch = ds.dsBm.bmWidthBytes / 4;
    auto last = (heightPx - 1) * pitch;
    bits[0] = bits[last] = 0;
    if (!SetPixelV(dc, 0, 0, RGB(1, 2, 3)) || !GdiFlush() ||
        ((bits[0] & 0xffffff) != 0x010203 && (bits[last] & 0xffffff) != 0x010203)) {
        next->Release();
        return false;
    }
    bool top = (bits[0] & 0xffffff) == 0x010203;
    bits[0] = bits[last] = 0;
    if (brt_) brt_->Release();
    brt_ = next;
    memDc_ = dc;
    bits_ = bits;
    row0_ = top ? bits : bits + last;
    stride_ = top ? pitch : -pitch;
    w_ = widthPx;
    h_ = heightPx;
    scale_ = dpiScale;
    clips_.clear();
    return true;
}

size_t Canvas::ContentPixels() const {
    if (!bits_ || !w_ || !h_) return 0;
    size_t n=0;
    const auto background=row0_[0]&0xffffff;
    for (int y=0;y<h_;++y) {
        const auto* row=row0_+y*stride_;
        int x=0;
#if defined(_M_X64)
        // Count all three colour bytes. Alpha and row padding are not content.
        auto equal=_mm_setzero_si128();
        for (;x<=w_-4;x+=4) {
            auto pixels=_mm_loadu_si128(reinterpret_cast<const __m128i*>(row+x));
            auto colour=_mm_and_si128(pixels,_mm_set1_epi32(0xffffff));
            equal=_mm_sub_epi32(equal,_mm_cmpeq_epi32(colour,_mm_set1_epi32(background)));
        }
        equal=_mm_add_epi32(equal,_mm_srli_si128(equal,8));
        equal=_mm_add_epi32(equal,_mm_srli_si128(equal,4));
        n+=x-_mm_cvtsi128_si32(equal);
#endif
        for (;x<w_;++x) n+=(row[x]&0xffffff)!=background;
    }
    return n;
}

void Canvas::ClipHit(float& l,float& t,float& r,float& b) {
    auto c = active_;
    if (!c || c->clips_.empty()) return;
    auto bounds = c->clips_.back();
    l = std::max(l,bounds.l/c->scale_);
    r = std::min(r,bounds.r/c->scale_);
    t = std::max(t,bounds.t/c->scale_);
    b = std::min(b,bounds.b/c->scale_);
}

void Canvas::Begin() {
    if (active_ != this) { previous_ = active_; active_ = this; }
    clips_.clear();
    if (memDc_) {
        SelectClipRgn(memDc_, nullptr);
        GdiFlush();
    }
}

void Canvas::End() {
    if (active_==this) active_ = previous_;
    previous_ = nullptr;
    clips_.clear();
    if (memDc_) {
        SelectClipRgn(memDc_, nullptr);
        GdiFlush();
    }
}

bool Canvas::Present(HDC targetDc, int widthPx, int heightPx) {
    if (memDc_ && targetDc) {
        return BitBlt(targetDc, 0, 0, std::min(w_, widthPx), std::min(h_, heightPx), memDc_, 0, 0, SRCCOPY) != FALSE;
    }
    return false;
}

void Canvas::PushClip(float l, float t, float r, float b) {
    int x0 = (int)std::floor(l * scale_);
    int y0 = (int)std::floor(t * scale_);
    int x1 = (int)std::ceil(r * scale_);
    int y1 = (int)std::ceil(b * scale_);
    ClipPx(x0, y0, x1, y1);
    ClipRect next{x0,y0,x1,y1};
    bool same = !clips_.empty() && clips_.back()==next;
    clips_.push_back(next);
    if (same) return;
    if (memDc_) {
        HRGN rgn = (x1 > x0 && y1 > y0) ? CreateRectRgn(x0, y0, x1, y1) : CreateRectRgn(0, 0, 0, 0);
        SelectClipRgn(memDc_, rgn);
        DeleteObject(rgn);
    }
}

void Canvas::PopClip() {
    if (clips_.empty()) return;
    auto prev = clips_.back();
    clips_.pop_back();
    if (!clips_.empty() && prev == clips_.back()) return;
    if (memDc_) {
        if (clips_.empty()) {
            SelectClipRgn(memDc_, nullptr);
        } else {
            const auto& c = clips_.back();
            HRGN rgn = (c.r > c.l && c.b > c.t) ? CreateRectRgn(c.l, c.t, c.r, c.b) : CreateRectRgn(0, 0, 0, 0);
            SelectClipRgn(memDc_, rgn);
            DeleteObject(rgn);
        }
    }
}

void Canvas::ClipPx(int& x0, int& y0, int& x1, int& y1) const {
    x0 = std::max(x0, 0);
    y0 = std::max(y0, 0);
    x1 = std::min(x1, w_);
    y1 = std::min(y1, h_);
    if (!clips_.empty()) {
        const auto& c = clips_.back();
        x0 = std::max(x0, c.l);
        y0 = std::max(y0, c.t);
        x1 = std::min(x1, c.r);
        y1 = std::min(y1, c.b);
    }
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
}

void Canvas::Clear(uint32_t rgb) {
    if (!bits_) return;
    if (!clips_.empty()) { FillRect(0,0,WidthDip(),HeightDip(),rgb); return; }
    if (std::abs(stride_)==w_) Solid(bits_,(size_t)w_*h_,rgb);
    else for (int y=0;y<h_;++y) Solid(Row(y),w_,rgb);
}

void Canvas::FillRect(float l, float t, float r, float b, uint32_t rgb, float alpha) {
    if (!bits_ || alpha <= 0.001f) return;
    int x0 = (int)std::lround(l * scale_);
    int y0 = (int)std::lround(t * scale_);
    int x1 = (int)std::lround(r * scale_);
    int y1 = (int)std::lround(b * scale_);
    ClipPx(x0, y0, x1, y1);
    if (alpha >= 0.999f) {
        for (int y = y0; y < y1; y++) {
            uint32_t* p = Row(y);
            if (x1>x0) Solid(p+x0,(size_t)(x1-x0),rgb);
        }
    } else {
        for (int y = y0; y < y1; y++) {
            uint32_t* p = Row(y);
            for (int x = x0; x < x1; x++) p[x] = BlendRgb(p[x], rgb, alpha);
        }
    }
}

void Canvas::RoundRectPx(float l, float t, float r, float b, float rad, uint32_t rgb, float alpha, float strokeW) {
    if (!bits_ || r <= l || b <= t || alpha <= 0.001f) return;
    float cx = (l + r) * 0.5f;
    float cy = (t + b) * 0.5f;
    float hx = (r - l) * 0.5f;
    float hy = (b - t) * 0.5f;
    rad = std::clamp(rad, 0.0f, std::min(hx, hy));

    auto drawBand = [&](float bl, float bt, float br, float bb, auto sdf) {
        int x0 = (int)std::floor(bl);
        int y0 = (int)std::floor(bt);
        int x1 = (int)std::ceil(br);
        int y1 = (int)std::ceil(bb);
        ClipPx(x0, y0, x1, y1);
        for (int y = y0; y < y1; y++) {
            uint32_t* p = Row(y);
            float py = y + 0.5f;
            for (int x = x0; x < x1; x++) {
                if (strokeW>0 && py>t+rad+strokeW+1 && py<b-rad-strokeW-1 &&
                    x>l+strokeW+1 && x<r-strokeW-1) {
                    x = (int)std::ceil(r-strokeW-1)-1;
                    continue;
                }
                float a = sdf(x + 0.5f, py) * alpha;
                if (a <= 0.0f) continue;
                p[x] = BlendRgb(p[x], rgb, a > 1.0f ? 1.0f : a);
            }
        }
    };

    if (strokeW <= 0.0f) {
        // Fast solid interior span; SDF AA only on top/bottom/side rounded bands
        int iy0 = (int)std::ceil(t + rad);
        int iy1 = (int)std::floor(b - rad);
        int ix0 = (int)std::ceil(l);
        int ix1 = (int)std::floor(r);
        if (iy0>=iy1 || ix0>=ix1) {
            drawBand(l,t,r,b,[&](float x,float y) {
                return std::clamp(0.5f-RoundRectSdf(x,y,cx,cy,hx,hy,rad),0.0f,1.0f);
            });
            return;
        }
        int cx0 = ix0, cy0 = iy0, cx1 = ix1, cy1 = iy1;
        ClipPx(cx0, cy0, cx1, cy1);
        if (alpha >= 0.999f) {
            for (int y = cy0; y < cy1; y++) {
                uint32_t* p = Row(y);
                for (int x = cx0; x < cx1; x++) p[x] = rgb;
            }
        } else {
            for (int y = cy0; y < cy1; y++) {
                uint32_t* p = Row(y);
                for (int x = cx0; x < cx1; x++) p[x] = BlendRgb(p[x], rgb, alpha);
            }
        }
        auto sdf = [&](float px, float py) {
            return std::clamp(0.5f - RoundRectSdf(px, py, cx, cy, hx, hy, rad), 0.0f, 1.0f);
        };
        drawBand(l, t, r, (float)iy0, sdf);
        drawBand(l, (float)iy1, r, b, sdf);
        if (ix0 > l) drawBand(l, (float)iy0, (float)ix0, (float)iy1, sdf);
        if (ix1 < r) drawBand((float)ix1, (float)iy0, r, (float)iy1, sdf);
    } else {
        drawBand(l, t, r, b, [&](float px, float py) {
            float d = RoundRectSdf(px, py, cx, cy, hx, hy, rad);
            float outer = std::clamp(0.5f - d, 0.0f, 1.0f);
            float inner = std::clamp(0.5f - (d + strokeW), 0.0f, 1.0f);
            return outer - inner;
        });
    }
}

void Canvas::FillRoundRect(float l, float t, float r, float b, float radius, uint32_t rgb, float alpha) {
    RoundRectPx(l * scale_, t * scale_, r * scale_, b * scale_, radius * scale_, rgb, alpha, 0.0f);
}

void Canvas::StrokeRoundRect(float l, float t, float r, float b, float radius, float strokeW, uint32_t rgb, float alpha) {
    if (strokeW<=0) return;
    RoundRectPx(l * scale_, t * scale_, r * scale_, b * scale_, radius * scale_, rgb, alpha, strokeW * scale_);
}

void Canvas::FillCircle(float cx, float cy, float radius, uint32_t rgb, float alpha) {
    if (!bits_ || alpha <= 0.001f) return;
    cx *= scale_;
    cy *= scale_;
    radius *= scale_;
    int x0 = (int)std::floor(cx - radius) - 1;
    int y0 = (int)std::floor(cy - radius) - 1;
    int x1 = (int)std::ceil(cx + radius) + 1;
    int y1 = (int)std::ceil(cy + radius) + 1;
    ClipPx(x0, y0, x1, y1);
    for (int y = y0; y < y1; y++) {
        uint32_t* p = Row(y);
        float py = y + 0.5f;
        for (int x = x0; x < x1; x++) {
            float a = std::clamp(0.5f - (std::hypot(x + 0.5f - cx, py - cy) - radius), 0.0f, 1.0f) * alpha;
            if (a > 0.0f) p[x] = BlendRgb(p[x], rgb, a);
        }
    }
}

void Canvas::StrokeCircle(float cx, float cy, float radius, float strokeW, uint32_t rgb, float alpha) {
    if (!bits_ || alpha <= 0.001f || strokeW <= 0.0f) return;
    cx *= scale_;
    cy *= scale_;
    radius *= scale_;
    float hw = strokeW * scale_ * 0.5f;
    float outerR = radius + hw;
    int x0 = (int)std::floor(cx - outerR) - 1;
    int y0 = (int)std::floor(cy - outerR) - 1;
    int x1 = (int)std::ceil(cx + outerR) + 1;
    int y1 = (int)std::ceil(cy + outerR) + 1;
    ClipPx(x0, y0, x1, y1);
    for (int y = y0; y < y1; y++) {
        uint32_t* p = Row(y);
        float py = y + 0.5f;
        for (int x = x0; x < x1; x++) {
            float dist = std::fabs(std::hypot(x + 0.5f - cx, py - cy) - radius) - hw;
            float a = std::clamp(0.5f - dist, 0.0f, 1.0f) * alpha;
            if (a > 0.0f) p[x] = BlendRgb(p[x], rgb, a);
        }
    }
}

void Canvas::Line(float x0, float y0, float x1, float y1, float widthDip, uint32_t rgb, float alpha) {
    if (!bits_ || alpha <= 0.001f) return;
    x0 *= scale_;
    y0 *= scale_;
    x1 *= scale_;
    y1 *= scale_;
    float hw = widthDip * scale_ * 0.5f;
    float dx = x1 - x0;
    float dy = y1 - y0;
    float len2 = dx * dx + dy * dy;
    int lx0 = (int)std::floor(std::min(x0, x1) - hw) - 1;
    int ly0 = (int)std::floor(std::min(y0, y1) - hw) - 1;
    int lx1 = (int)std::ceil(std::max(x0, x1) + hw) + 1;
    int ly1 = (int)std::ceil(std::max(y0, y1) + hw) + 1;
    ClipPx(lx0, ly0, lx1, ly1);
    for (int y = ly0; y < ly1; y++) {
        uint32_t* p = Row(y);
        float py = y + 0.5f;
        for (int x = lx0; x < lx1; x++) {
            float tt = len2 > 0.0f ? std::clamp(((x + 0.5f - x0) * dx + (py - y0) * dy) / len2, 0.0f, 1.0f) : 0.0f;
            float ex = (x + 0.5f) - (x0 + tt * dx);
            float ey = py - (y0 + tt * dy);
            float a = std::clamp(0.5f - (std::sqrt(ex * ex + ey * ey) - hw), 0.0f, 1.0f) * alpha;
            if (a > 0.0f) p[x] = BlendRgb(p[x], rgb, a);
        }
    }
}

IDWriteTextFormat* Canvas::GetFormat(float sizeDip, bool bold, Align align, bool wrap, bool mono) {
    uint64_t key = ((uint64_t)std::bit_cast<uint32_t>(sizeDip) << 16) |
                   ((uint64_t)bold << 8) | ((uint64_t)(int)align << 4) | ((uint64_t)wrap << 2) | (uint64_t)mono;
    auto it = formats_.find(key);
    if (it != formats_.end()) return it->second;
    if (!fac_) return nullptr;

    IDWriteTextFormat* fmt = nullptr;
    const wchar_t* family = uiFont_.c_str();
    if (mono) {
        IDWriteFontCollection* fonts = nullptr;
        if (SUCCEEDED(fac_->GetSystemFontCollection(&fonts))) {
            for (auto name : {L"Cascadia Mono", L"Consolas", L"Courier New"}) {
                UINT32 index{};
                BOOL found{};
                if (SUCCEEDED(fonts->FindFamilyName(name,&index,&found)) && found) { family=name; break; }
            }
            fonts->Release();
        }
    }
    DWRITE_FONT_WEIGHT wt = bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL;
    if (FAILED(fac_->CreateTextFormat(family, nullptr, wt, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      sizeDip, locale_.c_str(), &fmt))) {
        fac_->CreateTextFormat(L"Segoe UI", nullptr, wt, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               sizeDip, locale_.c_str(), &fmt);
    }
    if (fmt) {
        fmt->SetTextAlignment(align == Align::Center
                                  ? DWRITE_TEXT_ALIGNMENT_CENTER
                                  : (align == Align::Right ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING));
        fmt->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if (!wrap) {
            DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            IDWriteInlineObject* ell = nullptr;
            fac_->CreateEllipsisTrimmingSign(fmt, &ell);
            fmt->SetTrimming(&tr, ell);
            if (ell) ell->Release();
        }
        if (formats_.size()>=128) ReleaseFormats();
        formats_[key] = fmt;
    }
    return fmt;
}

IDWriteTextLayout* Canvas::Layout(const std::wstring& text,float w,float h,Style style,bool cache) {
    if (!Init() || text.empty() || w<=0 || h<=0 || style.size<=0) return nullptr;
    cache = cache && text.size()<=2048;
    if (cache) {
        for (auto it=layouts_.begin(); it!=layouts_.end(); ++it) {
            if (it->width==w && it->height==h && it->style==style && it->text==text) {
                layouts_.splice(layouts_.begin(),layouts_,it);
                it->layout->AddRef();
                if (detail::g_inspector_active.load(std::memory_order_relaxed)) detail::RecordLayoutLookup(true);
                return it->layout;
            }
        }
    }
    ++misses_;
    if (detail::g_inspector_active.load(std::memory_order_relaxed)) detail::RecordLayoutLookup(false);
    auto* fmt = GetFormat(style.size,style.weight==DWRITE_FONT_WEIGHT_BOLD,style.align,style.wrap,style.mono);
    IDWriteTextLayout* layout = nullptr;
    if (!fmt || FAILED(fac_->CreateTextLayout(text.c_str(),(UINT32)text.size(),fmt,w,h,&layout))) return nullptr;
    DWRITE_TEXT_RANGE range{0,(UINT32)text.size()};
    layout->SetFontWeight(style.weight,range);
    if (style.italic) layout->SetFontStyle(DWRITE_FONT_STYLE_ITALIC,range);
    if (style.underline) layout->SetUnderline(TRUE,range);
    if (style.strike) layout->SetStrikethrough(TRUE,range);
    if (cache) {
        if (layouts_.size()==256) { layouts_.back().layout->Release(); layouts_.pop_back(); }
        layouts_.push_front({text,w,h,style,layout});
        layout->AddRef();
    }
    return layout;
}

void Canvas::DrawTextW(const std::wstring& text, float x, float y, float maxW, float maxH,
                       float sizeDip, uint32_t rgb, bool bold, Align align, bool wrap, bool mono) {
    if (!fac_ || !brt_ || text.empty() || maxW <= 1.0f || maxH <= 1.0f) return;
    Style style{sizeDip,bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL,false,false,false,wrap,mono,align};
    if (auto* layout = Layout(text,maxW,maxH,style)) {
        PushClip(x - 1.0f, y - 1.0f, x + maxW + 1.0f, y + maxH + 2.0f);
        if (!clips_.empty() && clips_.back().r > clips_.back().l && clips_.back().b > clips_.back().t) {
            BitmapDWriteRenderer r(brt_, params_, rgb);
            layout->Draw(nullptr, &r, x, y);
        }
        PopClip();
        layout->Release();
    }
}

void Canvas::DrawTextUtf8(const std::string& text, float x, float y, float maxW, float maxH,
                          float sizeDip, uint32_t rgb, bool bold, Align align, bool wrap, bool mono) {
    DrawTextW(Utf8ToWide(text), x, y, maxW, maxH, sizeDip, rgb, bold, align, wrap, mono);
}

void Canvas::DrawTextLayout(IDWriteTextLayout* layout, float x, float y, uint32_t rgb) {
    if (!brt_ || !layout) return;
    BitmapDWriteRenderer r(brt_, params_, rgb);
    layout->Draw(nullptr, &r, x, y);
}

float Canvas::MeasureTextHeightUtf8(const std::string& text, float maxW, float sizeDip, bool bold, bool mono) {
    if (!fac_ || text.empty() || maxW <= 1.0f) return sizeDip * 1.3f;
    float h = sizeDip * 1.3f;
    Style style{sizeDip,bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL,false,false,false,true,mono};
    if (auto* layout = Layout(Utf8ToWide(text),maxW,4000,style)) {
        DWRITE_TEXT_METRICS m{};
        if (SUCCEEDED(layout->GetMetrics(&m))) h = m.height;
        layout->Release();
    }
    return h;
}

float Canvas::MeasureTextWidthUtf8(const std::string& text, float sizeDip, bool bold, bool mono) {
    if (!fac_ || text.empty()) return 0.0f;
    float width = 0.0f;
    Style style{sizeDip,bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL,false,false,false,false,mono};
    if (auto* layout = Layout(Utf8ToWide(text),4000,sizeDip*2,style)) {
        DWRITE_TEXT_METRICS m{};
        if (SUCCEEDED(layout->GetMetrics(&m))) width = m.widthIncludingTrailingWhitespace;
        layout->Release();
    }
    return width;
}

void Canvas::DrawImage(const RgbaImage& img, float l, float t, float r, float b) {
    if (!bits_ || img.Empty()) return;
    int x0 = (int)std::lround(l * scale_);
    int y0 = (int)std::lround(t * scale_);
    int x1 = (int)std::lround(r * scale_);
    int y1 = (int)std::lround(b * scale_);
    int dw = x1 - x0;
    int dh = y1 - y0;
    if (dw <= 0 || dh <= 0) return;
    int cx0 = x0, cy0 = y0, cx1 = x1, cy1 = y1;
    ClipPx(cx0, cy0, cx1, cy1);
    if (cx0 >= cx1 || cy0 >= cy1) return;

    if (img.opaque && img.w==dw && img.h==dh) {
        for (int y=cy0;y<cy1;++y)
            memcpy(Row(y)+cx0,img.bgra.data()+((size_t)(y-y0)*dw+cx0-x0)*4,(size_t)(cx1-cx0)*4);
        return;
    }
    for (int y = cy0; y < cy1; y++) {
        int sy = std::min(img.h - 1, (int)(((y - y0) + 0.5f) * img.h / (float)dh));
        const uint8_t* srow = img.bgra.data() + (size_t)sy * img.w * 4;
        uint32_t* drow = Row(y);
        for (int x = cx0; x < cx1; x++) {
            int sx = std::min(img.w - 1, (int)(((x - x0) + 0.5f) * img.w / (float)dw));
            const uint8_t* sp = srow + (size_t)sx * 4;
            uint32_t a = sp[3];
            uint32_t srcRgb = ((uint32_t)sp[2] << 16) | ((uint32_t)sp[1] << 8) | (uint32_t)sp[0];
            if (a == 255) {
                drow[x] = srcRgb;
            } else if (a > 0) {
                uint32_t d = drow[x];
                auto channel = [&](unsigned shift) {
                    unsigned src = (srcRgb >> shift) & 255;
                    if (!img.premultiplied) src = (src*a+127)/255;
                    unsigned dst = (d>>shift)&255;
                    return std::min(255u,src+(dst*(255-a)+127)/255) << shift;
                };
                drow[x] = channel(0)|channel(8)|channel(16);
            }
        }
    }
}

void Canvas::DrawRoundedImage(const RgbaImage& img,float l,float t,float r,float b,float radius) {
    if (r<=l || b<=t || img.Empty()) return;
    radius = std::clamp(radius,0.f,.5f*std::min(r-l,b-t));
    if (radius==0) { DrawImage(img,l,t,r,b); return; }
    for (int y=std::max(0,(int)std::floor(t*scale_)); y<std::min(h_,(int)std::ceil(b*scale_)); ++y) {
        float py=(y+.5f)/scale_;
        float dy=std::max({t+radius-py,py-(b-radius),0.f});
        float dx=radius-std::sqrt(std::max(0.f,radius*radius-dy*dy));
        PushClip(l+dx,y/scale_,r-dx,(y+1)/scale_);
        DrawImage(img,l,t,r,b);
        PopClip();
    }
}

void Canvas::DrawIcon(wchar_t glyph,const std::wstring& fallback,float x,float y,float size,uint32_t color) {
    if (!fac_ || size<=0) return;
    IDWriteFontCollection* fonts=nullptr;
    IDWriteTextFormat* fmt=nullptr;
    IDWriteTextLayout* layout=nullptr;
    if (SUCCEEDED(fac_->GetSystemFontCollection(&fonts))) {
        for (auto name : {L"Segoe Fluent Icons",L"Segoe MDL2 Assets"}) {
            UINT32 index{};
            BOOL found{};
            if (FAILED(fonts->FindFamilyName(name,&index,&found)) || !found) continue;
            IDWriteFontFamily* family=nullptr;
            IDWriteFont* font=nullptr;
            BOOL present=FALSE;
            if (SUCCEEDED(fonts->GetFontFamily(index,&family))) {
                if (SUCCEEDED(family->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_NORMAL,DWRITE_FONT_STRETCH_NORMAL,
                                                           DWRITE_FONT_STYLE_NORMAL,&font))) {
                    font->HasCharacter(glyph,&present);
                    font->Release();
                }
                family->Release();
            }
            if (present && SUCCEEDED(fac_->CreateTextFormat(name,fonts,DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,size,locale_.c_str(),&fmt))) break;
        }
        fonts->Release();
    }
    if (fmt) {
        fac_->CreateTextLayout(&glyph,1,fmt,size*2,size*2,&layout);
        fmt->Release();
    }
    if (layout) { DrawTextLayout(layout,x,y,color); layout->Release(); }
    else DrawTextW(fallback,x,y,size*2,size*2,size,color);
}

void Canvas::DrawQr(const QrMatrix& qr, float l, float t, float sizeDip, uint32_t bgRgb, uint32_t fgRgb) {
    FillRoundRect(l, t, l + sizeDip, t + sizeDip, 10.0f, bgRgb);
    if (qr.size <= 0) return;
    const float pad = 10.0f;
    float inner = sizeDip - pad * 2.0f;
    float cell = inner / (float)qr.size;
    float cellPx = std::max(1.0f, std::floor(cell * scale_));
    float totalDip = (cellPx * qr.size) / scale_;
    float ox = l + (sizeDip - totalDip) * 0.5f;
    float oy = t + (sizeDip - totalDip) * 0.5f;
    float cDip = cellPx / scale_;
    for (int y = 0; y < qr.size; y++) {
        for (int x = 0; x < qr.size; x++) {
            if (qr.At(x, y)) {
                FillRect(ox + x * cDip, oy + y * cDip, ox + (x + 1) * cDip, oy + (y + 1) * cDip, fgRgb);
            }
        }
    }
}

void Canvas::Gradient(float l,float t,float r,float b,uint32_t top,uint32_t bottom) {
    if (b<=t) return;
    int start = (int)std::lround(t*scale_), end = (int)std::lround(b*scale_);
    for (int i=std::max(0,start); i<std::min(h_,end); ++i) {
        auto color = BlendRgb(top,bottom,(float)(i-start)/std::max(1,end-start-1));
        FillRect(l,i/scale_,r,(i+1)/scale_,color);
    }
}

RECT Canvas::ScrollPixels(int delta) {
    if (!bits_ || delta>=h_ || delta<=-h_) return {0,0,w_,h_};
    if (!delta) return {};
    GdiFlush();
    int move = std::abs(delta);
    if (std::abs(stride_)==w_) {
        auto shift = (delta>0)==(stride_>0) ? move*w_ : -move*w_;
        memmove(bits_+std::max(shift,0),bits_+std::max(-shift,0),(size_t)(h_-move)*w_*4);
    } else {
        for (int i=0;i<h_-move;++i) {
            int y = delta>0 ? h_-1-i : i;
            memmove(Row(y),Row(y-delta),(size_t)w_*4);
        }
    }
    return delta>0 ? RECT{0,0,w_,delta} : RECT{0,h_+delta,w_,h_};
}

RECT ScrollFrame::Update(Canvas& c,FrameKey key,double deltaDip,bool force) {
    moved_=0;
    bool full = force || key_!=key || width_!=c.WidthPx() || height_!=c.HeightPx() || scale_!=c.Scale();
    key_=key; width_=c.WidthPx(); height_=c.HeightPx(); scale_=c.Scale();
    if (full || !std::isfinite(deltaDip) || std::abs(deltaDip*scale_)>=height_) {
        remainder_ = 0;
        return {0,0,width_,height_};
    }
    double pixels = deltaDip*scale_+remainder_;
    int delta = (int)std::lround(pixels);
    remainder_ = pixels-delta;
    moved_=delta;
    return c.ScrollPixels(delta);
}

const std::vector<RECT>& ScrollFrame::Damage(Canvas& c,FrameKey key,double deltaDip,RECT overlay,bool force) {
    damage_.clear();
    RECT bounds{0,0,c.WidthPx(),c.HeightPx()};
    auto add = [&](RECT region) {
        RECT clipped{};
        if (!IntersectRect(&clipped,&bounds,&region)) return;
        for (size_t i=0;i<damage_.size();) {
            RECT intersection{};
            if (!IntersectRect(&intersection,&damage_[i],&clipped)) { ++i; continue; }
            UnionRect(&clipped,&clipped,&damage_[i]);
            damage_.erase(damage_.begin()+i);
            i=0;
        }
        damage_.push_back(clipped);
    };
    add(Update(c,key,deltaDip,force));
    OffsetRect(&overlay_,0,moved_);
    add(overlay_);
    add(overlay);
    overlay_=overlay;
    return damage_;
}

}  // namespace wz
