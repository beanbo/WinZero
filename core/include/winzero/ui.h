#pragma once

#include "winzero/canvas.h"

#include <functional>
#include <string>
#include <vector>

namespace wz {

// Palette tokens (0xRRGGBB)
struct Theme {
    bool is_dark = true;
    uint32_t bg = 0x0b0e14;
    uint32_t surface = 0x121722;
    uint32_t surface2 = 0x192030;
    uint32_t surface_hover = 0x222c42;
    uint32_t border = 0x263147;
    uint32_t text = 0xe8eef8;
    uint32_t text2 = 0x94a3b8;
    uint32_t muted = 0x64748b;
    uint32_t accent = 0x38bdf8;
    uint32_t accent_bg = 0x102536;
    uint32_t accent_text = 0x0b0e14;
    uint32_t success = 0x10b981;
    uint32_t success_bg = 0x0f2c22;
    uint32_t warning = 0xf59e0b;
    uint32_t warning_bg = 0x2a2112;
    uint32_t danger = 0xef4444;
    uint32_t danger_bg = 0x2b1318;

    static Theme Dark();
    static Theme Light();
    static Theme HighContrast();
};

enum class ButtonStyle { Secondary = 0, Primary, Success, Danger, Ghost };

struct HitRegion {
    float l = 0.0f, t = 0.0f, r = 0.0f, b = 0.0f;
    std::string id;
    std::string tooltip;
    std::function<void()> on_click;
    std::string label;
    DWORD role = BS_PUSHBUTTON;
    bool checked = false;
};

// Lightweight immediate-mode UI helpers over wz::Canvas (hit-testing, widgets, toast, tooltip)
class UiContext {
public:
    explicit UiContext(const Theme& theme = Theme::Dark()) : theme_(theme) {}

    void SetTheme(const Theme& t) { theme_ = t; }
    const Theme& GetTheme() const { return theme_; }

    void BeginFrame(float widthDip, float heightDip);
    void BeginPartialFrame(const std::vector<RECT>& dirty, int movedPx, float scale);
    void AddHit(float l, float t, float r, float b, const std::string& id,
                std::function<void()> onClick, const std::string& tooltip = "");

    // Input dispatch (called by AppWindow)
    bool HandleMouseMove(float xDip, float yDip);  // returns true if hover state changed
    bool HandleMouseLeave();
    bool PointerDown(float x, float y);
    bool PointerUp(float x, float y);
    void CancelPress() { pressed_.clear(); }
    bool HandleKey(UINT key, bool reverse = false);
    const std::string& Focused() const { return focus_; }
    void DrawFocus(Canvas& c) const;
    void BeginModal() { hits_.clear(); hovered_id_.clear(); }
    bool HandleClick(float xDip, float yDip);      // returns true if a region handled the click

    bool IsHovered(const std::string& id) const { return !id.empty() && hovered_id_ == id; }
    bool HasHover() const { return !hovered_id_.empty(); }
    const std::string& HoveredId() const { return hovered_id_; }
    const std::string& HoveredTooltip() const { return hovered_tooltip_; }
    float MouseX() const { return mouse_x_; }
    float MouseY() const { return mouse_y_; }
    float WidthDip() const { return width_dip_; }
    float HeightDip() const { return height_dip_; }

    // Reusable crisp UI components
    void Card(Canvas& c, float x, float y, float w, float h, float radius = 10.0f) const;
    void Button(Canvas& c, const std::string& id, const std::string& label,
                float x, float y, float w, float h, std::function<void()> onClick,
                ButtonStyle style = ButtonStyle::Secondary, const std::string& tooltip = "");
    void TabButton(Canvas& c, const std::string& id, const std::string& label,
                   float x, float y, float w, float h, bool active, std::function<void()> onClick);
    void Toggle(Canvas& c, const std::string& id, const std::string& label,
                float x, float y, float w, bool value, std::function<void()> onToggle);
    float Pill(Canvas& c, const std::string& text, float x, float y, uint32_t bgRgb, uint32_t fgRgb, uint32_t borderRgb = 0) const;
    void ProgressBar(Canvas& c, float x, float y, float w, float h, float fraction, uint32_t fillRgb) const;

    // Overlays drawn after user OnPaint()
    void DrawToast(Canvas& c, const std::string& msg) const;
    void DrawTooltip(Canvas& c) const;

private:
    friend class AppWindow;
    void AddWidget(float l, float t, float r, float b, const std::string& id,
                   std::function<void()> onClick, const std::string& tooltip,
                   const std::string& label, DWORD role, bool checked);
    Theme theme_;
    std::vector<HitRegion> hits_;
    std::string focus_, pressed_;
    std::string hovered_id_;
    std::string hovered_tooltip_;
    float mouse_x_ = -1000.0f;
    float mouse_y_ = -1000.0f;
    float width_dip_ = 0.0f;
    float height_dip_ = 0.0f;
};

// Lightweight wrapper for embedding native Win32 EDIT controls inside a WinZero window.
// Handles DPI font scaling, dark/light WM_CTLCOLOREDIT styling, and UTF-8 get/set.
class NativeEditHost {
public:
    NativeEditHost() = default;
    ~NativeEditHost();
    NativeEditHost(const NativeEditHost&) = delete;
    NativeEditHost& operator=(const NativeEditHost&) = delete;

    void Init(HWND parent, HINSTANCE hInst, float dpiScale, const Theme& theme);
    HWND CreateEdit(int controlId, bool password = false, bool readOnly = false, bool multiline = false, const std::wstring& placeholder = {});
    void SetBoundsDip(HWND edit, float x, float y, float w, float h, bool visible = true);
    void SetVisible(HWND edit, bool visible);
    void UpdateDpiAndTheme(float dpiScale, const Theme& theme);
    void Destroy();

    std::string GetUtf8(HWND edit) const;
    void SetUtf8(HWND edit, const std::string& value) const;

    // Call from WM_CTLCOLOREDIT to apply themed colors cleanly
    LRESULT HandleCtlColorEdit(HDC hdc) const;

private:
    HWND parent_ = nullptr;
    HINSTANCE hInst_ = nullptr;
    HFONT font_ = nullptr;
    HBRUSH bgBrush_ = nullptr;
    float scale_ = 1.0f;
    Theme theme_ = Theme::Dark();
    std::vector<HWND> edits_;
};

}  // namespace wz
