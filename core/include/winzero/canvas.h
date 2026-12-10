#pragma once

#include "winzero/platform.h"

#include <dwrite.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace wz {

// Lightweight premultiplied BGRA image buffer (populated by winzero::images or user code)
struct RgbaImage {
    int w = 0;
    int h = 0;
    std::vector<uint8_t> bgra;
    bool Empty() const { return w <= 0 || h <= 0 || bgra.size() < (size_t)w * h * 4; }
};

// Lightweight QR bitmap matrix (populated by winzero::net_lan or user code)
struct QrMatrix {
    int size = 0;
    std::vector<uint8_t> modules;  // size * size, 1 = dark, 0 = light
    bool At(int x, int y) const {
        return x >= 0 && y >= 0 && x < size && y < size && modules[(size_t)y * size + x] != 0;
    }
};

// DirectWrite -> GDI 32-bpp DIB Canvas (ZERO Direct2D, ZERO Direct3D, ZERO GPU device!)
// Delivers instant first frame (~15-55 ms) and ~2 ms CPU redraws with ClearType text & SDF AA shapes.
class Canvas {
public:
    enum class Align { Left = 0, Center = 1, Right = 2 };

    Canvas();
    ~Canvas();
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

    bool Init();
    void SetFontLocale(const std::wstring& uiFontFamily, const std::wstring& localeName);
    void Resize(int widthPx, int heightPx, float dpiScale);
    void Begin();
    void End();
    void Present(HDC targetDc, int widthPx, int heightPx);

    float Scale() const { return scale_; }
    int WidthPx() const { return w_; }
    int HeightPx() const { return h_; }
    float WidthDip() const { return w_ / scale_; }
    float HeightDip() const { return h_ / scale_; }
    HDC MemoryDc() const { return memDc_; }
    IDWriteFactory* DWriteFactory() const { return fac_; }

    // Clipping stack (in DIPs)
    void PushClip(float l, float t, float r, float b);
    void PopClip();

    // SDF anti-aliased 2D primitives (colors are 0xRRGGBB)
    void Clear(uint32_t rgb);
    void FillRect(float l, float t, float r, float b, uint32_t rgb, float alpha = 1.0f);
    void FillRoundRect(float l, float t, float r, float b, float radius, uint32_t rgb, float alpha = 1.0f);
    void StrokeRoundRect(float l, float t, float r, float b, float radius, float strokeW, uint32_t rgb, float alpha = 1.0f);
    void FillCircle(float cx, float cy, float radius, uint32_t rgb, float alpha = 1.0f);
    void StrokeCircle(float cx, float cy, float radius, float strokeW, uint32_t rgb, float alpha = 1.0f);
    void Line(float x0, float y0, float x1, float y1, float widthDip, uint32_t rgb, float alpha = 1.0f);

    // DirectWrite ClearType text (format objects are cached per style key)
    void DrawTextW(const std::wstring& text, float x, float y, float maxW, float maxH,
                   float sizeDip, uint32_t rgb, bool bold = false, Align align = Align::Left,
                   bool wrap = false, bool mono = false);
    void DrawTextUtf8(const std::string& text, float x, float y, float maxW, float maxH,
                      float sizeDip, uint32_t rgb, bool bold = false, Align align = Align::Left,
                      bool wrap = false, bool mono = false);
    void DrawTextLayout(IDWriteTextLayout* layout, float x, float y, uint32_t rgb);

    float MeasureTextHeightUtf8(const std::string& text, float maxW, float sizeDip, bool bold = false, bool mono = false);
    float MeasureTextWidthUtf8(const std::string& text, float sizeDip, bool bold = false, bool mono = false);

    // Premultiplied BGRA image blit (alpha-composited directly into DIB)
    void DrawImage(const RgbaImage& img, float l, float t, float r, float b);

    // Pixel-snapped QR code renderer
    void DrawQr(const QrMatrix& qr, float l, float t, float sizeDip,
                uint32_t bgRgb = 0xffffff, uint32_t fgRgb = 0x0b0e14);

private:
    struct ClipRect { int l, t, r, b; };

    IDWriteFactory* fac_ = nullptr;
    IDWriteGdiInterop* interop_ = nullptr;
    IDWriteBitmapRenderTarget* brt_ = nullptr;
    IDWriteRenderingParams* params_ = nullptr;
    HDC memDc_ = nullptr;
    uint32_t* bits_ = nullptr;
    uint32_t* row0_ = nullptr;
    ptrdiff_t stride_ = 0;
    int w_ = 0;
    int h_ = 0;
    float scale_ = 1.0f;
    std::wstring uiFont_ = L"Segoe UI";
    std::wstring locale_ = L"en-US";
    std::vector<ClipRect> clips_;
    std::unordered_map<uint64_t, IDWriteTextFormat*> formats_;

    inline uint32_t* Row(int y) { return row0_ + (ptrdiff_t)y * stride_; }
    void ClipPx(int& x0, int& y0, int& x1, int& y1) const;
    IDWriteTextFormat* GetFormat(float sizeDip, bool bold, Align align, bool wrap, bool mono);
    void RoundRectPx(float l, float t, float r, float b, float rad, uint32_t rgb, float alpha, float strokeW);
    void ReleaseFormats();
};

}  // namespace wz
